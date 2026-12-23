#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

struct PlatformTools {
    std::wstring adb, fastboot;
    std::string version;
};

// Uses the platform tools in the app data folder, or downloads them from Google.
// adb.exe and fastboot.exe must carry a valid Google LLC signature.
bool EnsurePlatformTools(PlatformTools& out, const std::function<void(const std::string&)>& status,
                         const std::atomic<bool>& cancel, std::string& error);

bool SignedByGoogle(const std::wstring& file);

// The newest stable platform tools for Windows in Google's SDK repository.
struct ToolsRelease {
    std::string version, url, sha1;
    uint64_t size = 0;
};

// Asks Google for the newest stable release. maxAgeSeconds reuses an earlier answer that is that recent.
bool LatestPlatformTools(ToolsRelease& out, std::string& error, int maxAgeSeconds);

// True when version a is newer than b ("37.0.4" > "37.0.3").
bool NewerVersion(const std::string& a, const std::string& b);

// Downloads the release, checks its size, SHA-1 and Google signature, then replaces the platform tools folder.
// adb's server must be stopped first. The current tools are kept when anything fails.
bool UpdatePlatformTools(const ToolsRelease& r, PlatformTools& out, const std::function<void(const std::string&)>& status, std::string& error);
