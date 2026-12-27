#pragma once
#include <cstdint>
#include <string>
#include <vector>

std::wstring Widen(const std::string& s);
std::string Narrow(const std::wstring& s);
std::string Trim(const std::string& s);
std::vector<std::string> SplitLines(const std::string& s);
bool StartsWith(const std::string& s, const std::string& prefix);
std::string ToLower(std::string s);
std::string FormatBytes(uint64_t bytes);
std::string FormatDuration(double seconds);
std::wstring AppDataDir();      // %LOCALAPPDATA%\LOS Xiaomi 17 Ultra Flasher, created on demand
std::wstring ExeDir();
bool EnsureDir(const std::wstring& path);
bool FileExists(const std::wstring& path);
uint64_t FileSize(const std::wstring& path);
std::string TodayIso();         // YYYY-MM-DD in local time
std::string UtcNow();           // 2026-12-28T10:15:00Z, the form GitHub gives a release's publish time in

// A ROM build is named by its date. A later build of the same date is V2, the next V3: 20261228, 20261228-V2.
std::string RomBuildOf(const std::string& lineageVersion);    // "24.0-20261228-UNOFFICIAL-V2-nezha" gives "20261228-V2"
std::string NormalBuild(const std::string& build);            // "20261228-v2" gives "20261228-V2"; unchanged without a date
bool NewerBuild(const std::string& a, const std::string& b);  // a later date, or a higher V of the same date
