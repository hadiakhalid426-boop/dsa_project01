// ======================= TIME-TRAVEL DEBUGGER - LOAD BALANCER TEMPLATE =======================

// What load balancer does:
//   1. Many clients can connect at the same time. Each one sends one string (the source code). 
//   2. Clients wait in a queue (first come, first served).
//   3. For each client, in order: make sure the server is running (start it with system() if not),
//      pass the string to the server, pass the server's reply back to the client.
//
// It does not read or understand the messages. It only moves bytes.
// The only messages it writes itself are errors ("server busy", "server failed to start").
//
// Two threads:
//   acceptor thread (acceptLoop) -> takes new clients and puts them in the queue. It never waits for the server.
//   main thread (dispatcherLoop) -> takes ONE client out of the queue and serves it completely, then the next.
//
// How the server is started:
//   system("./server 5001 &");
//   The "&" is required. Without it, system() waits until the server exits and the load balancer freezes.
//
//
// What the server program must do (the load balancer depends on this):
//   - it takes its port as the first argument, for example: ./server 5001
//   - it reads the string until the connection's write side is closed (recv returns 0)
//   - it sends its reply as [status: 1 byte][payload], then closes the connection 

#include <iostream>
#include <string>
#include <cstring>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <cerrno>
#include <thread>
#include <mutex>
#include <ctime>



#include <unistd.h>
#include <signal.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "helper.h"


using namespace std;


// ---- Constants ----
const char *SERVER_PATH = "./server";      // the program we start when the server is down

const int LISTEN_BACKLOG = 16;             // connections the OS holds until accept() takes them
const int MAX_PENDING_CLIENTS = 8;         // clients allowed to wait in our queue. More than this get "server busy".
const int STARTUP_MAX_ATTEMPTS = 50;       // after starting the server, how many times we try to connect
const int STARTUP_POLL_INTERVAL_MS = 100;  // wait between those tries (50 x 100 ms = 5 seconds in total)
const int CLIENT_TIMEOUT_SEC = 5;          // silent client is dropped after this
int lbPort = 5000;
string serverHost = "127.0.0.0";
int serverPort = 5001;


// ---- Queue: here it holds client sockets (int). ----
// Implement it yourself, do not use std::queue.
template <typename T>
class Queue
{
    struct Node
    {
        T data;
        Node *next;
    };
    Node *front, *rear;
    int count;


public:
    // Implement these functions:
    Queue()
    {
        front = nullptr;
        rear = nullptr;
        count = 0;
    }
    ~Queue()
    {
        Node *current = front;

        while (current != nullptr)
        {
            Node *nextNode = current->next;

            delete current;

            current = nextNode;
        }

        front = nullptr;
        rear = nullptr;
        count = 0;
    }
    void enqueue(const T &val)
    {
        Node *newNode = new Node;

        newNode->data = val;
        newNode->next = nullptr;

        if (rear == nullptr)
        {
            front = newNode;
            rear = newNode;
        }
        else
        {
            rear->next = newNode;
            rear = newNode;
        }

        count++;
    }
    T dequeue()
    {
        if (isEmpty())
        {
            return T();
        }

        Node *temp = front;

        T value = temp->data;

        front = front->next;

        if (front == nullptr)
        {
            rear = nullptr;
        }

        delete temp;
        count--;

        return value;
    }
    bool isEmpty()
    {
        return front == nullptr;
    }

    int size()
    {
        return count;
    }
};

struct ClientInfo
{
    int sock;           // the connected socket
    string address;     // the client's IP as text, e.g. "127.0.0.1"
    int port;           // the client's port
    time_t arrivedAt;   // when accept() returned
};

// The queue is used by two threads, so every use of it must be inside queueMutex.
Queue<ClientInfo> pendingClients;
mutex queueMutex;
volatile sig_atomic_t flag = 1;


// ---- Basic socket helpers ----



bool sendError(int sock, const string &message)
{

    // Reply format: [status: 1 byte][payload until close][checksum: 4 bytes].
    // For an error: send one byte with value 1, then the message text. 
    // Status 1 means error
    unsigned char status = 1;

    // Start calculating CRC-32
    uint32_t crc = 0xFFFFFFFFu;

    // Include status in checksum
    crc = crc32Update(crc, &status, 1);

    // Include error message in checksum
    crc = crc32Update(
        crc,
        (const unsigned char *)message.data(),
        message.size()
    );

    // Finish CRC calculation
    crc = crc ^ 0xFFFFFFFFu;

    // Send status byte
    if (!sendAll(sock, (const char *)&status, 1))
    {
        return false;
    }

    // Send error message
    if (!sendAll(sock, message.data(), message.size()))
    {
        return false;
    }

    // Convert checksum into 4 bytes
    unsigned char checksum[4];

    for (int i = 0; i < 4; i++)
    {
        checksum[i] = (crc >> (8 * i)) & 0xFF;
    }

    // Send checksum at the end
    if (!sendAll(sock, (const char *)checksum, 4))
    {
        return false;
    }

    return true;
}




int createListenSocket(int port)
{

    // Create a TCP socket with SOCK_CLOEXEC(flag).
    // set SO_REUSEADDR so we can restart the load balancer right away.
    // bind() to the port on any address, then listen(LISTEN_BACKLOG).
    // If bind or listen fails, print the error and exit, because without this socket we cannot work.
    // Step 1: Create socket
    // 1. Create TCP socket
    int listenSock = socket(AF_INET, SOCK_STREAM, 0);

    if (listenSock == -1)
    {
        perror("socket failed");
        exit(1);
    }

    // 2. Close socket when executing another program
    int flags = fcntl(listenSock, F_GETFD);

    if (flags == -1 ||
        fcntl(listenSock, F_SETFD, flags | FD_CLOEXEC) == -1)
    {
        perror("fcntl failed");
        close(listenSock);
        exit(1);
    }

    // 3. Allow address reuse
    int opt = 1;

    if (setsockopt(listenSock, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)) == -1)
    {
        perror("setsockopt failed");
        close(listenSock);
        exit(1);
    }

    // 4. Set address and port
    sockaddr_in address{};

    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(port);

    // 5. Bind socket to port
    if (::bind(listenSock, (sockaddr*)&address, sizeof(address)) == -1)
    {
        perror("bind failed");
        close(listenSock);
        exit(1);
    }

    // 6. Start listening
    if (listen(listenSock, LISTEN_BACKLOG) == -1)
    {
        perror("listen failed");
        close(listenSock);
        exit(1);
    }

    // 7. Return socket
    return listenSock;
}


int connectToServer(const char *host, int port)
{
    // 1. Create TCP socket
    int sock = socket(AF_INET, SOCK_STREAM, 0);

    if (sock == -1)
    {
        return -1;
    }

    // 2. Set close-on-exec for Mac
    int flags = fcntl(sock, F_GETFD);

    if (flags == -1 ||
        fcntl(sock, F_SETFD, flags | FD_CLOEXEC) == -1)
    {
        close(sock);
        return -1;
    }

    // 3. Prepare server address
    sockaddr_in address{};

    address.sin_family = AF_INET;
    address.sin_port = htons(port);

    if (inet_pton(AF_INET, host, &address.sin_addr) != 1)
    {
        close(sock);
        return -1;
    }

    // 4. Connect to server
    if (connect(sock, (sockaddr*)&address, sizeof(address)) == -1)
    {
        close(sock);
        return -1;
    }

    // 5. Return connected socket
    return sock;
}

// =============================================================================================
// PART 1: WAKING UP THE SERVER IF IT IS DOWN
// =============================================================================================


bool startServer(int port)
{

    // Build the command text: SERVER_PATH + " " + port as text + "&"
    //   Example: "./server 5001 &"
    // Call system() with it.
    // Return true if system() returned 0, otherwise false.
    string command = string(SERVER_PATH) + " " + to_string(port) + " &";

    int result = system(command.c_str());

    if (result == 0)
    {
        return true;
    }

    return false;
}

int connectToServerWithWakeup()
{


    // 1. Try connecting to existing server
    int serverSock = connectToServer(
        serverHost.c_str(), serverPort
    );

    if (serverSock != -1)
    {
        return serverSock;
    }

    // 2. Server is down, try starting it
    if (!startServer(serverPort))
    {
        return -1;
    }

    // 3. Wait for server to start
    for (int i = 0; i < STARTUP_MAX_ATTEMPTS; i++)
    {
        usleep(STARTUP_POLL_INTERVAL_MS * 1000);

        serverSock = connectToServer(
            serverHost.c_str(), serverPort
        );

        if (serverSock != -1)
        {
            return serverSock;
        }
    }

    // 4. Server failed to start
    return -1;
}

// =============================================================================================
// PART 2: PASSING THE STRING AND THE REPLY (one client, called by the main thread only)
// =============================================================================================


bool relayStream(int fromSock, int toSock)
{
    char buffer[IO_BUFFER_SIZE + 4];

    size_t held = 0;
    size_t totalBytes = 0;

    uint32_t crc = 0xFFFFFFFFu;

    while (true)
    {
        ssize_t received = recv(
            fromSock,
            buffer + held,
            IO_BUFFER_SIZE,
            0
        );

        if (received < 0)
        {
            if (errno == EINTR)
                continue;

            return false;
        }

        if (received == 0)
        {
            break;
        }

        size_t total = held + received;

        if (total > 4)
        {
            size_t bodySize = total - 4;

            crc = crc32Update(
                crc,
                (const unsigned char *)buffer,
                bodySize
            );

            if (!sendAll(toSock, buffer, bodySize))
            {
                return false;
            }

            totalBytes += bodySize;

            // Keep the last 4 bytes
            memmove(buffer, buffer + bodySize, 4);

            held = 4;
        }
        else
        {
            held = total;
        }
    }

    // Must contain a checksum and at least a status byte
    if (held != 4 || totalBytes == 0)
    {
        return false;
    }

    crc = crc ^ 0xFFFFFFFFu;

    // Reconstruct the received checksum
    uint32_t receivedCRC = 0;

    for (int i = 0; i < 4; i++)
    {
        receivedCRC |=
            (uint32_t)(unsigned char)buffer[i] << (8 * i);
    }

    if (crc != receivedCRC)
    {
        return false;
    }

    // Only forward checksum if it matches
    return sendAll(toSock, buffer, 4);
}


void closeAfterError(int sock)
{
    // we are done sending, but the client may still be uploading.
    // if we close() now, the connection resets and the client can lose our error message.
    // so read and throw away its remaining bytes first (2 seconds max).
    shutdown(sock, SHUT_WR);
    setSocketTimeout(sock, 1);

    char junk[4096];
    time_t start = time(nullptr);

    while (time(nullptr) - start < 2 && recv(sock, junk, sizeof(junk), 0) > 0)
    {
    }

    close(sock);
}

void relayOneClient(ClientInfo &c)
{
    int clientSock = c.sock;

    // 1. Connect to backend server (start it if it is down)
    int serverSock = connectToServerWithWakeup();

    if (serverSock == -1)
    {
        sendError(clientSock, "backend server failed to start");
        closeAfterError(clientSock);
        return;
    }

    // server may need time to run the program, so give it longer
    setSocketTimeout(serverSock, 30);

    // 2. Forward source from client to server
    if (!relayStream(clientSock, serverSock))
    {
        close(serverSock);
        sendError(clientSock, "upload failed or checksum mismatch");
        closeAfterError(clientSock);
        return;
    }

    // 3. Tell server that upload is complete
    shutdown(serverSock, SHUT_WR);

    // 4. Forward server's response to client
    // if the checksum is wrong, relayStream does not send the trailer,
    // so the client will reject the reply by itself
    if (!relayStream(serverSock, clientSock))
    {
        cout << "Reply from server was incomplete or corrupted" << endl;
    }

    // 5. Close both connections
    close(serverSock);
    close(clientSock);
}


// =============================================================================================
// PART 3: THE TWO THREADS
// =============================================================================================



void acceptLoop(int listenSock)
{
    while (flag)
    {
        sockaddr_in clientAddress{};
        socklen_t addressLength = sizeof(clientAddress);

        // 1. Accept incoming client
        int clientSock = accept(
            listenSock,
            (sockaddr*)&clientAddress,
            &addressLength
        );

        if (clientSock == -1)
        {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
            {
                usleep(10000);
                continue;
            }

            if (flag && errno != EINTR)
            {
                perror("accept failed");
            }

            continue;
        }

        // 2. Set close-on-exec, so ./server does not inherit this socket
        fcntl(clientSock, F_SETFD, FD_CLOEXEC);

        // On Mac the new socket copies O_NONBLOCK from listenSock, so turn it off
        int flags = fcntl(clientSock, F_GETFL);
        fcntl(clientSock, F_SETFL, flags & ~O_NONBLOCK);

        // A silent client must not block the dispatcher forever
        setSocketTimeout(clientSock, CLIENT_TIMEOUT_SEC);

        // 3. Store client information
        ClientInfo c;

        c.sock = clientSock;
        c.address = inet_ntoa(clientAddress.sin_addr);
        c.port = ntohs(clientAddress.sin_port);
        c.arrivedAt = time(nullptr);

        bool accepted = false;

        // 4. Check queue and enqueue
        {
            lock_guard<mutex> lock(queueMutex);

            if (pendingClients.size() < MAX_PENDING_CLIENTS)
            {
                pendingClients.enqueue(c);
                accepted = true;
            }
        }

        // 5. Reject client if queue is full
        if (!accepted)
        {
            sendError(clientSock, "server busy, try again later");
            closeAfterError(clientSock);
        }
    }
}


void dispatcherLoop()
{
    while (flag)
    {
        ClientInfo c;
        bool found = false;

        // 1. Take a client from the queue
        {
            lock_guard<mutex> lock(queueMutex);

            if (!pendingClients.isEmpty())
            {
                c = pendingClients.dequeue();
                found = true;
            }
        }

        // 2. If queue is empty, wait briefly
        if (!found)
        {
            usleep(10000);
            continue;
        }

        // 3. Check client's waiting time
        time_t currentTime = time(nullptr);

        if (difftime(currentTime, c.arrivedAt) > 30)
        {
            close(c.sock);
            continue;
        }

        // 4. Process the client
        relayOneClient(c);
    }
}


void handler(int sg) {
    (void)sg;
    flag = 0;
}


int main(int argc, char *argv[])
{
    // 1. Check command-line arguments
    if (argc != 3)
    {
        cout << "Usage: ./load_balancer <server_ip> <server_port>"
             << endl;

        return 1;
    }

    // 2. Store backend server information
    serverHost = argv[1];
    serverPort = atoi(argv[2]);

    if (serverPort <= 0 || serverPort > 65535)
    {
        cout << "Invalid server port" << endl;
        return 1;
    }

    // 3. Register signal handlers
    signal(SIGINT, handler);
    signal(SIGPIPE, SIG_IGN);

    // 4. Create listening socket
    int listenSock = createListenSocket(lbPort);

    // 5. Make listening socket non-blocking
    int flags = fcntl(listenSock, F_GETFL);

    if (flags == -1 ||
        fcntl(listenSock, F_SETFL,
              flags | O_NONBLOCK) == -1)
    {
        perror("fcntl failed");
        close(listenSock);
        return 1;
    }

    cout << "Load balancer listening on port "
         << lbPort << endl;

    cout << "Backend server: " << serverHost << ":" << serverPort << endl;
    // 6. Acceptor runs in its own thread, dispatcher runs here in the main thread
    thread acceptor(acceptLoop, listenSock);
    dispatcherLoop();

    // 7. Ctrl+C was pressed: wait for the acceptor to finish too
    acceptor.join();


    // 8. Close listening socket
    close(listenSock);

    // 9. Close remaining pending clients
    while (!pendingClients.isEmpty())
    {
        ClientInfo c = pendingClients.dequeue();
        close(c.sock);
    }

    cout << "Load balancer stopped" << endl;

    return 0;
}