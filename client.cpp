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

const int MAX_NAME_LENGTH = 16 * 1024 * 1024; // a longer name means a damaged file

const int REPLY_TIMEOUT_SEC = 30;         // how long we wait for a reply
string LB_HOST = "127.0.0.1";
int LB_PORT = 5000;


// ---- Structs only the client needs ----
struct TdbgReader
{
    FILE *file;            // the open .tdbg file
    TTDBHeader header;
    vector<int64_t> index; // index[i] = where snapshot i starts in the file
};
struct DebugSession
{
    bool active;         // false until a "start" has worked
    TdbgReader reader;   // the .tdbg file stays open for the whole session
    int64_t currentStep; // starts from 0, but we show it to the user from 1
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

bool readInt32(FILE *f, int32_t &value)
{
    return fread(&value, sizeof(value), 1, f) == 1;
}

bool readInt64(FILE *f, int64_t &value)
{
    return fread(&value, sizeof(value), 1, f) == 1;
}

bool readString(FILE *f, string &text)
{
    // a string is saved as [length: 4 bytes][characters]
    int32_t length;

    if (!readInt32(f, length) || length < 0 || length > MAX_NAME_LENGTH)
    {
        return false;
    }

    text.resize(length);

    return length == 0 || fread(&text[0], 1, length, f) == (size_t)length;
}

bool readVariables(FILE *f, Variable vars[], int32_t count)
{
    // a wrong count means a damaged file, and it would go outside the array
    if (count < 0 || count > MAX_VARS_PER_FRAME)
    {
        return false;
    }

    for (int32_t i = 0; i < count; i++)
    {
        if (!readString(f, vars[i].name) || !readInt32(f, vars[i].value))
        {
            return false;
        }
    }
    return true;
}

bool readFrame(FILE *f, Frame &frame)
{
    // same order as writeFrame() in the server
    return readString(f, frame.func_name) &&
           readInt32(f, frame.argc) &&
           readVariables(f, frame.argv, frame.argc) &&
           readInt32(f, frame.returnLine) &&
           readInt32(f, frame.localCount) &&
           readVariables(f, frame.locals, frame.localCount);
}

void closeTdbg(TdbgReader &r)
{
    if (r.file != nullptr)
    {
        fclose(r.file);
    }

    r.file = nullptr;
    r.index.clear();
}

bool openTdbg(const char *path, TdbgReader &r)
{
    r.file = fopen(path, "rb");

    if (r.file == nullptr)
    {
        return false;
    }

    // 1. Read the header one field at a time, because the server wrote it like that
    //    (reading the whole struct would also read padding bytes that are not in the file)
    bool ok = fread(r.header.magic, 1, 4, r.file) == 4 &&
              readInt32(r.file, r.header.version) &&
              readInt32(r.file, r.header.stepCount) &&
              readInt64(r.file, r.header.indexOffset);

    // 2. Is it really our file?
    if (!ok ||
        memcmp(r.header.magic, "TTDB", 4) != 0 ||
        r.header.version != 1 ||
        r.header.stepCount <= 0)
    {
        closeTdbg(r);
        return false;
    }

    // 3. The index is the last thing in the file, so its size must match exactly
    fseek(r.file, 0, SEEK_END);
    int64_t fileSize = ftell(r.file);
    int64_t indexSize = (int64_t)r.header.stepCount * 8;

    if (r.header.indexOffset < 0 || r.header.indexOffset != fileSize - indexSize)
    {
        closeTdbg(r);
        return false;
    }

    // 4. Read the index
    fseek(r.file, r.header.indexOffset, SEEK_SET);
    r.index.resize(r.header.stepCount);

    for (int32_t i = 0; i < r.header.stepCount; i++)
    {
        if (!readInt64(r.file, r.index[i]))
        {
            closeTdbg(r);
            return false;
        }
    }

    return true;
}

Snapshot *readSnapshotAt(TdbgReader &r, int32_t step)
{
    if (step < 0 || step >= r.header.stepCount)
    {
        return nullptr;
    }

    // The index tells where this snapshot starts, so jump straight to it
    if (fseek(r.file, r.index[step], SEEK_SET) != 0)
    {
        return nullptr;
    }

    // Snapshot is big, so it is made with new. The caller must delete it.
    Snapshot *snap = new Snapshot;

    bool ok = readInt32(r.file, snap->stackDepth) &&
              snap->stackDepth >= 0 &&
              snap->stackDepth <= MAX_STACK_DEPTH;

    for (int32_t i = 0; ok && i < snap->stackDepth; i++)
    {
        ok = readFrame(r.file, snap->callStack[i]);
    }

    if (!ok)
    {
        delete snap;
        return nullptr;
    }

    return snap;
}

// =============================================================================================
// PART C: THE SESSION IN MEMORY
// There is one DebugSession variable, created in main() and passed to every command by reference.
// =============================================================================================

void initSession(DebugSession &s)
{
    s.active = false;
    s.reader.file = nullptr;
    s.currentStep = 0;
}

void closeSession(DebugSession &s)
{
    if (s.active)
    {
        closeTdbg(s.reader);
    }

    s.active = false;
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
    {
        cout << "Saved " << TDBG_FILE << endl;

        TdbgReader reader;

        if (!openTdbg(TDBG_FILE, reader))
        {
            cout << "damaged .tdbg file" << endl;
            return 1;
        }

        cout << "Total steps: " << reader.header.stepCount << endl;

        for (int32_t i = 0; i < reader.header.stepCount; i++)
        {
            Snapshot *snap = readSnapshotAt(reader, i);

            if (snap == nullptr)
            {
                cout << "cannot read step " << i + 1 << endl;
                break;
            }

            cout << "step " << i + 1 << ": stack depth " << snap->stackDepth;

            if (snap->stackDepth > 0)
            {
                cout << ", running " << snap->callStack[0].func_name;
            }

            cout << endl;
            delete snap;
        }

        closeTdbg(reader);
    }
    else
        cout << "Error: " << error << endl;

    return 0;
}

