// SPDX-License-Identifier: GPL-3.0-or-later
#include "FTD3XXLoader.hpp"

#include <mutex>
#include <map>
#include <vector>
#include "ProgramPath.hpp"

#ifndef _WIN32
#include <dlfcn.h>
#include <limits.h>
#include <unistd.h>
#endif

namespace ftd3xx {

const char *statusName(FT_STATUS s)
{
    switch (s) {
    case FT_OK: return "FT_OK";
    case FT_INVALID_HANDLE: return "FT_INVALID_HANDLE";
    case FT_DEVICE_NOT_FOUND: return "FT_DEVICE_NOT_FOUND";
    case FT_DEVICE_NOT_OPENED: return "FT_DEVICE_NOT_OPENED";
    case FT_IO_ERROR: return "FT_IO_ERROR";
    case FT_INSUFFICIENT_RESOURCES: return "FT_INSUFFICIENT_RESOURCES";
    case FT_INVALID_PARAMETER: return "FT_INVALID_PARAMETER";
    case FT_NOT_SUPPORTED: return "FT_NOT_SUPPORTED";
    case FT_TIMEOUT: return "FT_TIMEOUT";
    case FT_OPERATION_ABORTED: return "FT_OPERATION_ABORTED";
    case FT_IO_PENDING: return "FT_IO_PENDING";
    case FT_IO_INCOMPLETE: return "FT_IO_INCOMPLETE";
    case FT_DEVICE_NOT_CONNECTED: return "FT_DEVICE_NOT_CONNECTED";
    default: return "FT_STATUS(other)";
    }
}

#ifdef _WIN32

template <typename T>
static bool bind(HMODULE m, T &fn, const char *name, std::string &missing)
{
    fn = reinterpret_cast<T>(reinterpret_cast<void *>(GetProcAddress(m, name)));
    if (fn == nullptr) missing += std::string(missing.empty() ? "" : ", ") + name;
    return fn != nullptr;
}

bool Library::load(const std::string &name, std::string &error)
{
    HMODULE m = LoadLibraryA(name.c_str());
    if (m == nullptr) {
        DWORD e = GetLastError();
        error += name + (e == ERROR_BAD_EXE_FORMAT ? ": is a 32-bit DLL, a 64-bit one is needed"
                                                   : ": not found (Windows error " + std::to_string(e) + ")") + ". ";
        return false;
    }
    std::string missing;
    bind(m, Create, "FT_Create", missing);
    bind(m, Close, "FT_Close", missing);
    bind(m, ReadPipe, "FT_ReadPipe", missing);
    bind(m, WritePipe, "FT_WritePipe", missing);
    bind(m, GetOverlappedResult, "FT_GetOverlappedResult", missing);
    bind(m, InitializeOverlapped, "FT_InitializeOverlapped", missing);
    bind(m, ReleaseOverlapped, "FT_ReleaseOverlapped", missing);
    bind(m, SetStreamPipe, "FT_SetStreamPipe", missing);
    bind(m, ClearStreamPipe, "FT_ClearStreamPipe", missing);
    bind(m, AbortPipe, "FT_AbortPipe", missing);
    bind(m, SetPipeTimeout, "FT_SetPipeTimeout", missing);
    bind(m, CreateDeviceInfoList, "FT_CreateDeviceInfoList", missing);
    bind(m, GetDeviceInfoList, "FT_GetDeviceInfoList", missing);
    if (!missing.empty()) {
        error += name + ": missing " + missing + ". ";
        FreeLibrary(m);
        return false;
    }
    char buf[MAX_PATH] = {0};
    GetModuleFileNameA(m, buf, MAX_PATH);
    _path = buf;
    _module = m;
    return true;
}

#else

template <typename T>
static bool bind(void *m, T &fn, const char *name, std::string &missing)
{
    fn = reinterpret_cast<T>(dlsym(m, name));
    if (fn == nullptr) missing += std::string(missing.empty() ? "" : ", ") + name;
    return fn != nullptr;
}

bool Library::load(const std::string &name, std::string &error)
{
    void *m = dlopen(name.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (m == nullptr) {
        const char *e = dlerror();
        error += name + ": " + (e ? e : "not found") + ". ";
        return false;
    }
    std::string missing;
    bind(m, Create, "FT_Create", missing);
    bind(m, Close, "FT_Close", missing);
    bind(m, ReadPipeEx, "FT_ReadPipeEx", missing);
    bind(m, WritePipeEx, "FT_WritePipeEx", missing);
    bind(m, AbortPipe, "FT_AbortPipe", missing);
    bind(m, CreateDeviceInfoList, "FT_CreateDeviceInfoList", missing);
    bind(m, GetDeviceInfoList, "FT_GetDeviceInfoList", missing);
    if (!missing.empty()) {
        error += name + ": missing " + missing + ". ";
        dlclose(m);
        return false;
    }
    _path = name;
    _module = m;
    return true;
}

#endif

Library *Library::get(const std::string &preferred, std::string &error)
{
    static std::mutex mutex;
    static std::map<std::string, Library *> loaded;
    std::lock_guard<std::mutex> lock(mutex);

    auto it = loaded.find(preferred);
    if (it != loaded.end()) return it->second;

    auto lib = new Library();
    bool ok = false;
    if (!preferred.empty()) ok = lib->load(preferred, error);
#ifdef _WIN32
    else ok = lib->load("FTD3XXWU.dll", error) || lib->load("FTD3XX.dll", error);
#else
    else {
#ifdef __APPLE__
        const std::vector<std::string> names = {"libftd3xx.dylib", "libftd3xx_ARM.dylib"};
        const std::vector<std::string> dirs = {"/usr/local/lib/", "/opt/homebrew/lib/"};
#else
        const std::vector<std::string> names = {"libftd3xx.so", "libftd3xx.so.1"
#ifdef __aarch64__
            , "libftd3xx_ARM.so"
#endif
        };
        const std::vector<std::string> dirs = {"/usr/local/lib/"};
#endif
        const auto exeDir = rsr200::programDirectory();
        for (const auto &name : names) {
            if (lib->load(name, error)) { ok = true; break; }
            if (!exeDir.empty() && lib->load(exeDir + name, error)) { ok = true; break; }
            for (const auto &dir : dirs)
                if (lib->load(dir + name, error)) { ok = true; break; }
            if (ok) break;
        }
    }
#endif
    if (!ok) {
        delete lib;
        return nullptr; // not cached: a later call may find a newly installed DLL
    }
    loaded[preferred] = lib;
    return lib;
}

} // namespace ftd3xx
