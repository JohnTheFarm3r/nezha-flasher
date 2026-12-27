#include "util.h"

#include <windows.h>
#ifndef __ANDROID__
#include <shlobj.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>

#ifndef __ANDROID__  // see platform_android.cpp
std::wstring Widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::string Narrow(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
#endif

std::string Trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::vector<std::string> SplitLines(const std::string& s) {
    std::vector<std::string> out;
    std::string cur;
    for (char c : s) {
        if (c == '\n' || c == '\r') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else {
            cur += c;
        }
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

bool StartsWith(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

std::string ToLower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)tolower(c); });
    return s;
}

std::string FormatBytes(uint64_t b) {
    char buf[64];
    if (b >= (1ull << 30)) snprintf(buf, sizeof(buf), "%.1f GB", b / 1073741824.0);
    else if (b >= (1ull << 20)) snprintf(buf, sizeof(buf), "%.0f MB", b / 1048576.0);
    else if (b >= 1024) snprintf(buf, sizeof(buf), "%.0f KB", b / 1024.0);
    else snprintf(buf, sizeof(buf), "%llu B", (unsigned long long)b);
    return buf;
}

std::string FormatDuration(double s) {
    char buf[64];
    if (s < 60) snprintf(buf, sizeof(buf), "%d s", (int)s);
    else if (s < 3600) snprintf(buf, sizeof(buf), "%d min", (int)(s / 60 + 0.5));
    else snprintf(buf, sizeof(buf), "%d h %d min", (int)(s / 3600), (int)((int)s % 3600 / 60));
    return buf;
}

#ifndef __ANDROID__
std::wstring AppDataDir() {
    PWSTR p = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) {
        dir = std::wstring(p) + L"\\LOS Xiaomi 17 Ultra Flasher";
        CoTaskMemFree(p);
    }
    EnsureDir(dir);
    return dir;
}

std::wstring ExeDir() {
    wchar_t buf[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    std::wstring p(buf, n);
    return p.substr(0, p.find_last_of(L"\\/"));
}

bool EnsureDir(const std::wstring& path) {
    if (path.empty()) return false;
    int r = SHCreateDirectoryExW(nullptr, path.c_str(), nullptr);
    return r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS || r == ERROR_FILE_EXISTS;
}

bool FileExists(const std::wstring& path) {
    DWORD a = GetFileAttributesW(path.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

uint64_t FileSize(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d)) return 0;
    return ((uint64_t)d.nFileSizeHigh << 32) | d.nFileSizeLow;
}
#endif

std::string TodayIso() {
    time_t t = time(nullptr);
    tm lt;
    localtime_s(&lt, &t);
    char buf[16];
    strftime(buf, sizeof(buf), "%Y-%m-%d", &lt);
    return buf;
}

std::string UtcNow() {
    time_t t = time(nullptr);
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", gmtime(&t));
    return buf;
}

// The date at the start of s, and the V of the first word like V2 among the words after it.
static std::string DatedBuild(const std::string& s) {
    std::string date = s.substr(0, 8);
    if (date.size() != 8 || date.find_first_not_of("0123456789") != std::string::npos) return {};
    int v = 1;
    std::string word;
    for (size_t i = 8; i <= s.size() && v < 2; i++) {
        if (i < s.size() && s[i] != '-') {
            word += s[i];
            continue;
        }
        bool number = word.size() > 1 && word.size() < 5 && word.find_first_not_of("0123456789", 1) == std::string::npos;
        if (number && (word[0] == 'V' || word[0] == 'v')) v = atoi(word.c_str() + 1);
        word.clear();
    }
    return v < 2 ? date : date + "-V" + std::to_string(v);
}

std::string RomBuildOf(const std::string& lineageVersion) {
    auto dash = lineageVersion.find('-');
    return dash == std::string::npos ? std::string() : DatedBuild(lineageVersion.substr(dash + 1));
}

std::string NormalBuild(const std::string& build) {
    std::string b = DatedBuild(build);
    return b.empty() ? build : b;
}

bool NewerBuild(const std::string& a, const std::string& b) {
    auto v = [](const std::string& s) { return s.size() > 10 && s.compare(8, 2, "-V") == 0 ? atoi(s.c_str() + 10) : 1; };
    std::string da = a.substr(0, 8), db = b.substr(0, 8);
    return da != db ? da > db : v(a) > v(b);
}
