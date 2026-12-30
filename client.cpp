// ======================= TIME-TRAVEL DEBUGGER - CLIENT TEMPLATE =======================

// The client never talks to the server directly. It only talks to the load balancer.
// The load balancer wakes the server up if it is down, so the client does not care.
// The first "start" may just take a bit longer.
//
// The network is used ONLY by "start". After the .tdbg file is downloaded,
// next / prv / jmp read that file on the local disk. They never contact the load balancer.
//
// How the pieces fit together:
//   main loop -> readCommand -> runCommand
//   start -> cmdStart()  -> requestDebugFile() (Part A) -> openTdbg() (Part B) -> shows step 1
//   next, prv, jmp -> moveBy() (Part D) -> readSnapshotAt() (Part B) -> printSnapshot() (Part E)

#include <iostream>
#include <string>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>
#include <signal.h>
#include <vector>
#include <sys/socket.h>

#include <fstream>
#include <sstream>
#include <cerrno>
#include <netinet/in.h>
#include <arpa/inet.h>

#include "helper.h"
using namespace std;

// ---- Constants ----
const char *PROGRAM_NAME = "ttdb";
const char *PROMPT = "ttdb> ";

const char *TDBG_FILE = "ttdb_last.tdbg"; // where the downloaded .tdbg is saved
const int MAX_JUMP = 1000000000;          // biggest n accepted by jmp
const int REPLY_TIMEOUT_SEC = 30;         // how long we wait for a reply
string LB_HOST = "127.0.0.1";
int LB_PORT = 5000;


// ---- Structs only the client needs ----
struct TdbgReader
{
    ssize_t file_index;
    TTDBHeader header;
    vector<int64_t> index;
};
struct DebugSession
{
    int active_flag;     // false until a "start" has worked
    TdbgReader reader;   // the .tdbg file stays open for the whole session
    int64_t currentStep; 
};

// =============================================================================================
// PART A: TALKING TO THE LOAD BALANCER
// =============================================================================================

// Holds back the last 4 bytes, because we only know they are
// the checksum when the stream ends.

class TrailerChecker
{
    unsigned char held[4];
    int heldCount;
    uint32_t crc;

public:
    TrailerChecker()
    {
        heldCount = 0;
        crc = 0xFFFFFFFFu;
    }

    // Give it one received byte. When it already holds 4 bytes, the oldest one
    // cannot be part of the checksum, so it comes out in "ready" and we return true.
    bool feed(unsigned char byte, unsigned char &ready)
    {
        if (heldCount < 4)
        {
            held[heldCount] = byte;
            heldCount++;
            return false;
        }

        ready = held[0];
        crc = crc32Update(crc, &ready, 1);

        // shift left and put the new byte at the end
        held[0] = held[1];
        held[1] = held[2];
        held[2] = held[3];
        held[3] = byte;

        return true;
    }

    // Call when the stream has ended: do the 4 held bytes match our checksum?
    bool verify()
    {
        if (heldCount < 4)
        {
            return false;
        }

        uint32_t received = 0;

        for (int i = 0; i < 4; i++)
        {
            received |= (uint32_t)held[i] << (8 * i);
        }

        return received == (crc ^ 0xFFFFFFFFu);
    }
};

int connectToHost(const char *host, int port)
{
    // 1. Create TCP socket
    int sock = socket(AF_INET, SOCK_STREAM, 0);

    if (sock == -1)
    {
        return -1;
    }

    // 2. Prepare the load balancer's address
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);

    if (inet_pton(AF_INET, host, &address.sin_addr) != 1)
    {
        close(sock);
        return -1;
    }

    // 3. Connect
    if (connect(sock, (sockaddr *)&address, sizeof(address)) == -1)
    {
        close(sock);
        return -1;
    }

    // 4. Do not wait forever for a reply
    setSocketTimeout(sock, REPLY_TIMEOUT_SEC);

    return sock;
}

bool uploadSource(int sock, const char *sourcePath)
{
    // Message: [status = 0][source code][checksum: 4 bytes]
    ifstream in(sourcePath, ios::binary);

    if (!in.is_open())
    {
        return false;
    }

    // 1. Status byte (it is part of the checksum too)
    unsigned char status = 0;
    uint32_t crc = crc32Update(0xFFFFFFFFu, &status, 1);

    if (!sendAll(sock, (const char *)&status, 1))
    {
        return false;
    }

    // 2. Send the file in chunks and update the checksum with each chunk
    char buffer[IO_BUFFER_SIZE];

    while (true)
    {
        in.read(buffer, IO_BUFFER_SIZE);
        streamsize bytesRead = in.gcount();

        if (bytesRead == 0)
        {
            break;
        }

        crc = crc32Update(crc, (const unsigned char *)buffer, bytesRead);

        if (!sendAll(sock, buffer, bytesRead))
        {
            return false;
        }
    }

    // 3. Send the checksum, lowest byte first (same order as server and LB)
    crc = crc ^ 0xFFFFFFFFu;
    unsigned char checksum[4];

    for (int i = 0; i < 4; i++)
    {
        checksum[i] = (crc >> (8 * i)) & 0xFF;
    }

    if (!sendAll(sock, (const char *)checksum, 4))
    {
        return false;
    }

    // 4. Tell the other side that the upload is finished
    return shutdown(sock, SHUT_WR) == 0;
}

bool receiveResponse(int sock, const char *outTdbgPath, string &outError)
{
    // Reply: [status][payload][checksum: 4 bytes]
    TrailerChecker checker;
    ofstream out;
    char buffer[IO_BUFFER_SIZE];
    int status = -1; // -1 means the status byte has not come yet

    while (true)
    {
        ssize_t received = recv(sock, buffer, IO_BUFFER_SIZE, 0);

        if (received < 0 && errno == EINTR)
        {
            continue;
        }

        if (received <= 0)
        {
            break; // finished, timed out or failed: verify() below will tell
        }

        for (ssize_t i = 0; i < received; i++)
        {
            unsigned char byte;

            if (!checker.feed(buffer[i], byte))
            {
                continue; // nothing ready yet
            }

            if (status == -1)
            {
                // the very first byte is the status
                status = byte;

                if (status == 0)
                {
                    out.open(outTdbgPath, ios::binary | ios::trunc);
                }
            }
            else if (status == 0)
            {
                out.put((char)byte); // payload is the .tdbg file
            }
            else
            {
                outError += (char)byte; // payload is an error message
            }
        }
    }

    // No reply at all, for example we waited too long in the queue
    if (status == -1)
    {
        outError = "no reply from load balancer";
        return false;
    }

    bool fileOk = true;

    if (status == 0)
    {
        out.close();
        fileOk = !out.fail();
    }

    if (!checker.verify())
    {
        remove(outTdbgPath);
        outError = "checksum mismatch, response corrupted";
        return false;
    }

    if (!fileOk)
    {
        remove(outTdbgPath);
        outError = "cannot save the .tdbg file";
        return false;
    }

    return status == 0;
}

bool requestDebugFile(const char *host, int port, const string &sourcePath,
                      const char *outTdbgPath, string &outError)
{
    // 1. Check the file before using the network
    ifstream test(sourcePath);

    if (!test.is_open())
    {
        outError = "cannot open source file: " + sourcePath;
        return false;
    }
    test.close();

    // 2. Connect to the load balancer
    int sock = connectToHost(host, port);

    if (sock == -1)
    {
        outError = "cannot connect to load balancer";
        return false;
    }

    // 3. Upload. Even if it fails we still read the reply,
    //    because the LB may have sent an error like "server busy".
    uploadSource(sock, sourcePath.c_str());

    // 4. Download the reply
    bool ok = receiveResponse(sock, outTdbgPath, outError);

    close(sock);
    return ok;
}

// =============================================================================================
// PART B: READING THE .tdbg FILE
// File layout (written by Phase 1):
//   header | snapshot 0 | snapshot 1 | ... | index (one 8 byte offset per snapshot)
// The index lets us jump straight to any step without reading the steps before it.
// =============================================================================================

bool openTdbg(const char *path, TdbgReader &r)
{
}
void closeTdbg(TdbgReader &r)
{
    // Free r.index and close the file.
}
Snapshot *readSnapshotAt(TdbgReader &r, int32_t step)
{
}

// =============================================================================================
// PART C: THE SESSION IN MEMORY
// There is one DebugSession variable, created in main() and passed to every command by reference.
// =============================================================================================

void initSession(DebugSession &s)
{
   
}
void closeSession(DebugSession &s)
{
    // If active, call closeTdbg(s.reader). Then set active = false.
    // Called when the user types quit and when the input ends.
}

// =============================================================================================
// PART D: THE COMMANDS
// =============================================================================================

void printSnapshot(int32_t step, int32_t totalSteps, const Snapshot &s); // defined in Part E

bool showCurrent(DebugSession &s)
{
    // Read the snapshot at s.currentStep, call printSnapshot, delete the snapshot.
    // If readSnapshotAt returns nullptr, print "damaged .tdbg file" and return false.
}
bool moveBy(DebugSession &s, int32_t delta)
{
}
bool cmdStart(DebugSession &s, const string &sourcePath)
{
    // 1. requestDebugFile with host and port, saving to TDBG_FILE.
    // 2. If it fails, print the error text and return false. Keep the old session as it was.
    // 3. Open the new file with openTdbg into a NEW local TdbgReader.
    //    If that fails, print "server sent a damaged .tdbg file", keep the old session, return false.
    // 4. Only now close the old reader (if s.active), then put the new reader into s,
    //    set s.currentStep = 0 and s.active = true.
    // 5. Show step 1 with showCurrent(s).
}
bool cmdNext(DebugSession &s) {}
bool cmdPrv(DebugSession &s) {}
bool cmdJmpNext(DebugSession &s, int32_t n) {}
bool cmdJmpPrv(DebugSession &s, int32_t n) { }

// =============================================================================================
// PART E: PRINTING
// =============================================================================================

void printSnapshot(int32_t step, int32_t totalSteps, const Snapshot &s)
{
}
void printHelp()
{
    // Print the commands
}

// =============================================================================================
// PART F: THE INFINITE LOOP
// =============================================================================================

bool runCommand(DebugSession &s, const string &line, bool &quitRequested)
{
    // 1. Split the line into words.
    // 2. If the first word is "ttdb", drop it.
    // 3. Match the first word:
    //      start      -> needs a path after it, then cmdStart
    //      next       -> no more words, then cmdNext
    //      prv        -> no more words, then cmdPrv
    //      jmp        -> second word "next" or "prv", third word a positive number ,
    //                    then cmdJmpNext or cmdJmpPrv
    //      help       -> printHelp
    //      quit, exit -> set quitRequested = true
    // 4. For anything else, or a wrong number of words, print "unknown command" and the help text, and return false.
}
int main(int argc, char *argv[])
{
    if (argc != 3)
    {
        cout << "Usage: ./client <lb_ip> <lb_port>" << endl;
        return 1;
    }

    signal(SIGPIPE, SIG_IGN); // a broken connection must not kill the client

    LB_HOST = argv[1];
    LB_PORT = atoi(argv[2]);

    string error;

    if (requestDebugFile(LB_HOST.c_str(), LB_PORT, "source.bin", TDBG_FILE, error))
        cout << "Saved " << TDBG_FILE << endl;
    else
        cout << "Error: " << error << endl;

    return 0;
}