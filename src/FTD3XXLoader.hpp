// Run-time loader for FTDI's D3XX library (FTD3XXWU.dll or FTD3XX.dll on
// Windows, libftd3xx.so on Linux, libftd3xx.dylib on macOS).
//
// The RSR200 uses an FTDI FT601Q USB 3.0 FIFO bridge. FTDI ships two Windows
// drivers: the newer WinUSB based one (FTD3XXWU.dll, recommended by Reuter for
// Windows 10/11 64 bit) and the older FTDIBUS3 one (FTD3XX.dll). Both export the
// same functions, so the library is loaded at run time and only the calls the
// module needs are bound. Nothing from FTDI is linked or shipped with the module.
//
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <string>
#include <cstdint>
#include <cstddef>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX // keep std::min/std::max usable (MSVC)
#endif
#include <windows.h>
#endif

namespace ftd3xx {

#ifndef _WIN32
// The types of FTDI's D3XX for Linux (WinTypes.h): ULONG and DWORD are 32 bit.
typedef void *HANDLE;
typedef unsigned int ULONG, *PULONG, DWORD, *LPDWORD;
typedef unsigned char UCHAR, *PUCHAR, BOOLEAN;
typedef int BOOL;
typedef void *PVOID;
struct OVERLAPPED { void *dummy[4]; HANDLE hEvent; };
typedef OVERLAPPED *LPOVERLAPPED;
#define WINAPI
#endif

typedef PVOID FT_HANDLE;
typedef ULONG FT_STATUS;

// Status codes, in the order of FTDI's FT_STATUS enum.
enum : FT_STATUS {
    FT_OK = 0,
    FT_INVALID_HANDLE = 1,
    FT_DEVICE_NOT_FOUND = 2,
    FT_DEVICE_NOT_OPENED = 3,
    FT_IO_ERROR = 4,
    FT_INSUFFICIENT_RESOURCES = 5,
    FT_INVALID_PARAMETER = 6,
    FT_NOT_SUPPORTED = 17,
    FT_TIMEOUT = 19,
    FT_OPERATION_ABORTED = 20,
    FT_IO_PENDING = 24,
    FT_IO_INCOMPLETE = 25,
    FT_DEVICE_NOT_CONNECTED = 30,
};

enum : DWORD {
    FT_OPEN_BY_SERIAL_NUMBER = 0x01,
    FT_OPEN_BY_DESCRIPTION = 0x02,
    FT_OPEN_BY_INDEX = 0x10,
};

struct DeviceInfoNode {
    ULONG Flags;
    ULONG Type;
    ULONG ID;
    DWORD LocId;
    char SerialNumber[16];
    char Description[32];
    FT_HANDLE ftHandle;
};

static_assert(sizeof(ULONG) == 4 && sizeof(DWORD) == 4, "D3XX requires 32-bit ULONG/DWORD");
static_assert(sizeof(FT_STATUS) == 4, "D3XX status must be 32-bit");
static_assert(offsetof(DeviceInfoNode, SerialNumber) == 16 &&
              offsetof(DeviceInfoNode, Description) == 32 &&
              offsetof(DeviceInfoNode, ftHandle) == 64 &&
              sizeof(DeviceInfoNode) == 64 + sizeof(void *), "D3XX device node ABI mismatch");

const char *statusName(FT_STATUS s);

class Library {
public:
    typedef FT_STATUS(WINAPI *Create_t)(PVOID, DWORD, FT_HANDLE *);
    typedef FT_STATUS(WINAPI *Close_t)(FT_HANDLE);
    typedef FT_STATUS(WINAPI *Pipe_t)(FT_HANDLE, UCHAR, PUCHAR, ULONG, PULONG, LPOVERLAPPED);
    typedef FT_STATUS(WINAPI *GetOverlappedResult_t)(FT_HANDLE, LPOVERLAPPED, PULONG, BOOL);
    typedef FT_STATUS(WINAPI *Overlapped_t)(FT_HANDLE, LPOVERLAPPED);
    typedef FT_STATUS(WINAPI *SetStreamPipe_t)(FT_HANDLE, BOOLEAN, BOOLEAN, UCHAR, ULONG);
    typedef FT_STATUS(WINAPI *ClearStreamPipe_t)(FT_HANDLE, BOOLEAN, BOOLEAN, UCHAR);
    typedef FT_STATUS(WINAPI *AbortPipe_t)(FT_HANDLE, UCHAR);
    typedef FT_STATUS(WINAPI *SetPipeTimeout_t)(FT_HANDLE, UCHAR, ULONG);
    typedef FT_STATUS(WINAPI *CreateDeviceInfoList_t)(LPDWORD);
    typedef FT_STATUS(WINAPI *GetDeviceInfoList_t)(DeviceInfoNode *, LPDWORD);
    // Linux/macOS: FT_ReadPipeEx/FT_WritePipeEx(handle, FIFO index, buffer, length, done, timeout ms)
    typedef FT_STATUS(WINAPI *PipeTimeout_t)(FT_HANDLE, UCHAR, PUCHAR, ULONG, PULONG, DWORD);

    Create_t Create = nullptr;
    Close_t Close = nullptr;
    Pipe_t ReadPipe = nullptr;
    Pipe_t WritePipe = nullptr;
    GetOverlappedResult_t GetOverlappedResult = nullptr;
    Overlapped_t InitializeOverlapped = nullptr;
    Overlapped_t ReleaseOverlapped = nullptr;
    SetStreamPipe_t SetStreamPipe = nullptr;
    ClearStreamPipe_t ClearStreamPipe = nullptr;
    AbortPipe_t AbortPipe = nullptr;
    SetPipeTimeout_t SetPipeTimeout = nullptr;
    CreateDeviceInfoList_t CreateDeviceInfoList = nullptr;
    GetDeviceInfoList_t GetDeviceInfoList = nullptr;
    PipeTimeout_t ReadPipeEx = nullptr;  // Unix only
    PipeTimeout_t WritePipeEx = nullptr; // Unix only

    // Loads the library once per process. `preferred` is a file name or path
    // (device argument ftdi_dll); empty tries FTD3XXWU.dll, then FTD3XX.dll
    // (Unix: native shared-library names, then executable / standard dirs).
    // Returns nullptr and fills `error` if no usable library was found.
    static Library *get(const std::string &preferred, std::string &error);

    const std::string &path() const { return _path; }

private:
    bool load(const std::string &name, std::string &error);
    std::string _path;
    void *_module = nullptr;
};

} // namespace ftd3xx
