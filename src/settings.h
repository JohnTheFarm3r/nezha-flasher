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

Settings LoadSettings();
void SaveSettings(const Settings& s);
std::wstring DownloadDir(const Settings& s);
// Release downloads the tool made in the download folder: rom-*, firmware-*, kernel-* and gapps.
uint64_t DownloadsSize(const Settings& s);
bool ClearDownloads(const Settings& s, std::string& error);
