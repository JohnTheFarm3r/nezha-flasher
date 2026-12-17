#pragma once
#include <atomic>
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
