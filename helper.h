#pragma once

#include <string>
#include <cstdint>
#include <cstddef>

using namespace std;


// Helper.h should contain the structs, functions, constants, etc. that are used more than one time in the project. For example, the structs that are used in both server and client, the constants that are used in all three files. 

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