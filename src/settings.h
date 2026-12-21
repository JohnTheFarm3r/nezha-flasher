#pragma once
#include <string>

struct Settings {
    bool checkOnStart = true;
    std::string downloadDir;  // empty: app data folder
    std::string backupDir;
    int gappsSource = 0;     // 0: latest MindTheGapps, 1: gappsFile
    std::string gappsFile;   // GApps ZIP sideloaded instead of MindTheGapps
    int uiScale = 0;         // 0 follows the Windows display scale, otherwise a fixed percent
    int fontScale = 100;     // percent, text only
};

// Written before the first partition is changed and removed after success.
struct PendingFlash {
    std::string serial, what, date;
};

bool LoadPendingFlash(PendingFlash& out);
void SavePendingFlash(const PendingFlash& p);
void ClearPendingFlash();

// Kernel release this tool installed on a phone. uname -r alone cannot tell releases apart:
// a module-only release (vendor_dlkm) keeps the same kernel version.
struct InstalledKernel {
    std::string serial, tag, uname, romBuild;
};

bool LoadInstalledKernel(const std::string& serial, InstalledKernel& out);
void SaveInstalledKernel(const InstalledKernel& k);
void ForgetInstalledKernel(const std::string& serial);  // a ROM or image flash replaced the kernel images

Settings LoadSettings();
void SaveSettings(const Settings& s);
std::wstring DownloadDir(const Settings& s);
// Release downloads the tool made in the download folder: rom-*, firmware-*, kernel-* and gapps.
uint64_t DownloadsSize(const Settings& s);
bool ClearDownloads(const Settings& s, std::string& error);
