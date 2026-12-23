#pragma once
// The few Win32 file calls the shared sources use, on top of POSIX.

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>

#include "util.h"

using HWND = struct HWND__*;
using HANDLE = intptr_t;
using DWORD = uint32_t;
using BOOL = int;
union ULARGE_INTEGER {
    uint64_t QuadPart;
};

inline constexpr HANDLE INVALID_HANDLE_VALUE = -1;
inline constexpr DWORD GENERIC_READ = 1, GENERIC_WRITE = 2, FILE_SHARE_READ = 1, OPEN_EXISTING = 3, CREATE_ALWAYS = 2;
inline constexpr DWORD FILE_ATTRIBUTE_NORMAL = 0, FILE_FLAG_SEQUENTIAL_SCAN = 0, MOVEFILE_REPLACE_EXISTING = 1;

inline HANDLE CreateFileW(const wchar_t* path, DWORD access, DWORD, void*, DWORD creation, DWORD, void*) {
    int flags = (access & GENERIC_WRITE ? O_WRONLY : O_RDONLY) | O_CLOEXEC;
    if (creation == CREATE_ALWAYS) flags |= O_CREAT | O_TRUNC;
    return open(Narrow(path).c_str(), flags, 0600);
}

inline BOOL ReadFile(HANDLE f, void* buf, DWORD n, DWORD* got, void*) {
    ssize_t r = TEMP_FAILURE_RETRY(read((int)f, buf, n));
    *got = r > 0 ? (DWORD)r : 0;
    return r >= 0;
}

inline BOOL WriteFile(HANDLE f, const void* buf, DWORD n, DWORD* written, void*) {
    DWORD done = 0;
    while (done < n) {
        ssize_t r = TEMP_FAILURE_RETRY(write((int)f, (const char*)buf + done, n - done));
        if (r <= 0) break;
        done += (DWORD)r;
    }
    *written = done;
    return done == n;
}

inline void CloseHandle(HANDLE f) { close((int)f); }
inline BOOL DeleteFileW(const wchar_t* path) { return unlink(Narrow(path).c_str()) == 0; }
inline BOOL MoveFileExW(const wchar_t* from, const wchar_t* to, DWORD) { return rename(Narrow(from).c_str(), Narrow(to).c_str()) == 0; }
inline void Sleep(DWORD ms) { usleep(ms * 1000); }

inline BOOL GetDiskFreeSpaceExW(const wchar_t* dir, ULARGE_INTEGER* available, void*, void*) {
    struct statvfs v {};
    if (statvfs(Narrow(dir).c_str(), &v) != 0) return 0;
    available->QuadPart = (uint64_t)v.f_bavail * v.f_frsize;
    return 1;
}

inline int localtime_s(tm* out, const time_t* t) { return localtime_r(t, out) ? 0 : errno; }

inline int _wfopen_s(FILE** f, const wchar_t* path, const wchar_t* mode) {
    *f = fopen(Narrow(path).c_str(), Narrow(mode).c_str());
    return *f ? 0 : errno;
}
inline int _fseeki64(FILE* f, long long offset, int whence) { return fseeko(f, offset, whence); }
