#pragma once

#include <string>
#include <cstdint>
#include <cstddef>

#include <cerrno>

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>

using namespace std;


// Helper.h should contain the structs, functions, constants, etc. that are used more than one time in the project. For example, the structs that are used in both server and client, the constants that are used in all three files. 

// ---- Constants used in more than one file ----
const int32_t MAX_VARS_PER_FRAME = 16;
const int32_t MAX_STACK_DEPTH = 64;
const int32_t IO_BUFFER_SIZE = 64 * 1024;


struct FuncEntry
{
    string funcName;
    int64_t byteOffsetInResolveBin; // where this function's FUNC header record sits
};
struct PendingPatch
{
    int64_t byteOffsetOfOffsetField; // where in resolve.bin to seek back and overwrite
    string targetFuncName;
};
// Core structs
struct Variable
{
    string name;
    int32_t value;
};
struct Frame
{
    string func_name;
    int32_t argc;
    Variable argv[MAX_VARS_PER_FRAME];
    int32_t returnLine;
    Variable locals[MAX_VARS_PER_FRAME];
    int32_t localCount;
};

struct Snapshot
{
    Frame callStack[MAX_STACK_DEPTH];
    int32_t stackDepth;
};


struct TTDBHeader
{
    char magic[4]; // "TTDB"
    int32_t version;
    int32_t stepCount;
    int64_t indexOffset;
};

// Add crc32Update() below these structs

inline uint32_t crc32Update(uint32_t crc,const unsigned char *data, size_t length)
{
    for (size_t i = 0; i < length; i++)
    {
        crc = crc ^ data[i];

        for (int j = 0; j < 8; j++)
        {
            if (crc & 1)
            {
                crc = (crc >> 1) ^ 0xEDB88320u;
            }
            else
            {
                crc = crc >> 1;
            }
        }
    }

    return crc;
}

// send() may send less than we asked, so repeat until all n bytes are sent
inline bool sendAll(int sock, const char *buf, size_t n)
{
    size_t totalSent = 0;

    while (totalSent < n)
    {
        ssize_t sent = send(sock, buf + totalSent, n - totalSent, 0);

        if (sent < 0 && errno == EINTR)
            continue;

        if (sent <= 0)
            return false;

        totalSent += sent;
    }
    return true;
}

// after this many seconds of silence, recv() and send() fail instead of waiting forever
inline bool setSocketTimeout(int sock, int seconds)
{
    timeval timeout{};
    timeout.tv_sec = seconds;

    return setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) == 0 &&
           setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)) == 0;
}