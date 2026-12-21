#include "diag.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <vector>

#include "util.h"

namespace {
std::mutex g_mu;
FILE* g_file = nullptr;
std::wstring g_path;
std::atomic<bool> g_job{false};

std::string Stamp(const char* fmt) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    char buf[64];
    if (fmt[0] == 'f')
        snprintf(buf, sizeof(buf), "%04d-%02d-%02d_%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    else
        snprintf(buf, sizeof(buf), "%02d:%02d:%02d.%03d", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    return buf;
}
}  // namespace

std::wstring DiagFolder() { return AppDataDir() + L"\\logs"; }
std::wstring DiagFile() { return g_path; }

void DiagOpen() {
    std::wstring dir = DiagFolder();
    EnsureDir(dir);
    std::vector<std::wstring> old;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*.log").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do old.push_back(fd.cFileName);
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    std::sort(old.begin(), old.end());  // names start with the date, so this is oldest first
    while (old.size() >= 30) {
        DeleteFileW((dir + L"\\" + old.front()).c_str());
        old.erase(old.begin());
    }
    std::lock_guard<std::mutex> l(g_mu);
    g_path = dir + L"\\" + Widen(Stamp("f")) + L".log";
    g_file = _wfopen(g_path.c_str(), L"ab");
}

void Diag(const std::string& line) {
    std::lock_guard<std::mutex> l(g_mu);
    if (!g_file) return;
    std::string out = Stamp("t") + "  " + line;
    if (out.empty() || out.back() != '\n') out += "\r\n";
    fwrite(out.data(), 1, out.size(), g_file);
    fflush(g_file);
}

void DiagSetJob(bool active) { g_job = active; }
bool DiagJobActive() { return g_job; }
