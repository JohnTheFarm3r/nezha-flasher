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
