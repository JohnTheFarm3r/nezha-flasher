#pragma once
#include <string>

struct Settings {
    bool checkOnStart = true;
    std::string downloadDir;  // empty: app data folder
    std::string backupDir;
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
