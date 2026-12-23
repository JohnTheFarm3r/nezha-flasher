#include "proc.h"

#include <windows.h>

#include <mutex>
#include <set>
#include <thread>

#include "util.h"

static std::mutex g_runningMu;
static std::set<HANDLE> g_running;
static bool g_stopped = false;

void StopProcesses() {
    std::lock_guard<std::mutex> l(g_runningMu);
    g_stopped = true;
    for (HANDLE h : g_running) TerminateProcess(h, 1);
}

static std::wstring QuoteArg(const std::wstring& a) {
    if (!a.empty() && a.find_first_of(L" \t\"") == std::wstring::npos) return a;
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (wchar_t c : a) {
        if (c == L'\\') {
            slashes++;
        } else if (c == L'"') {
            out.append(slashes * 2 + 1, L'\\');
            out += c;
            slashes = 0;
            continue;
        } else {
            slashes = 0;
        }
        out += c;
    }
    out.append(slashes, L'\\');
    out += L'"';
    return out;
}

static void ReadLines(HANDLE h, std::string& all, const std::function<void(const std::string&)>& onLine) {
    char buf[4096];
    std::string line;
    DWORD n = 0;
    while (ReadFile(h, buf, sizeof(buf), &n, nullptr) && n > 0) {
        all.append(buf, n);
        for (DWORD i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\r' || c == '\n') {
                if (!line.empty() && onLine) onLine(line);
                line.clear();
            } else {
                line += c;
            }
        }
    }
    if (!line.empty() && onLine) onLine(line);
}

ProcessResult RunProcess(const std::wstring& exe, const std::vector<std::string>& args,
                         const std::function<void(const std::string&)>& onLine,
                         const std::wstring& stdoutFile,
                         const std::function<void(uint64_t)>& onBytes) {
    ProcessResult res;
    {
        std::lock_guard<std::mutex> l(g_runningMu);
        if (g_stopped) return res;
    }
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE errRead = nullptr, errWrite = nullptr, outRead = nullptr, outWrite = nullptr;
    if (!CreatePipe(&errRead, &errWrite, &sa, 0)) return res;
    SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);
    bool toFile = !stdoutFile.empty();
    if (toFile) {
        if (!CreatePipe(&outRead, &outWrite, &sa, 1 << 20)) {
            CloseHandle(errRead);
            CloseHandle(errWrite);
            return res;
        }
        SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    }

    std::wstring cmd = QuoteArg(exe);
    for (auto& a : args) cmd += L" " + QuoteArg(Widen(a));

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = toFile ? outWrite : errWrite;
    si.hStdError = errWrite;
    PROCESS_INFORMATION pi{};
    std::wstring dir = exe.substr(0, exe.find_last_of(L"\\/"));
    BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                             dir.empty() ? nullptr : dir.c_str(), &si, &pi);
    CloseHandle(errWrite);
    if (outWrite) CloseHandle(outWrite);
    if (!ok) {
        CloseHandle(errRead);
        if (outRead) CloseHandle(outRead);
        res.output = "Could not start " + Narrow(exe);
        return res;
    }
    res.started = true;
    {
        std::lock_guard<std::mutex> l(g_runningMu);
        g_running.insert(pi.hProcess);
        if (g_stopped) TerminateProcess(pi.hProcess, 1);
    }

    std::thread fileThread;
    if (toFile) {
        fileThread = std::thread([&]() {
            HANDLE f = CreateFileW(stdoutFile.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                                   FILE_ATTRIBUTE_NORMAL, nullptr);
            std::vector<char> buf(1 << 20);
            DWORD n = 0;
            uint64_t total = 0;
            while (ReadFile(outRead, buf.data(), (DWORD)buf.size(), &n, nullptr) && n > 0) {
                DWORD w = 0;
                if (f != INVALID_HANDLE_VALUE) WriteFile(f, buf.data(), n, &w, nullptr);
                total += n;
                if (onBytes) onBytes(total);
            }
            if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        });
    }

    ReadLines(errRead, res.output, onLine);
    if (fileThread.joinable()) fileThread.join();
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    res.exitCode = (int)code;
    {
        std::lock_guard<std::mutex> l(g_runningMu);
        g_running.erase(pi.hProcess);
    }
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CloseHandle(errRead);
    if (outRead) CloseHandle(outRead);
    return res;
}
