#include "settings.h"

#include <windows.h>

#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

#include "util.h"

using json = nlohmann::json;

static std::wstring SettingsPath() { return AppDataDir() + L"\\settings.json"; }

Settings LoadSettings() {
    Settings s;
    std::ifstream f(SettingsPath());
    if (f) {
        std::stringstream ss;
        ss << f.rdbuf();
        json j = json::parse(ss.str(), nullptr, false);
        if (j.is_object()) {
            s.checkOnStart = j.value("check_on_start", s.checkOnStart);
            s.downloadDir = j.value("download_dir", "");
            s.backupDir = j.value("backup_dir", "");
        }
    }
    return s;
}

void SaveSettings(const Settings& s) {
    json j = {{"check_on_start", s.checkOnStart},
              {"download_dir", s.downloadDir},
              {"backup_dir", s.backupDir}};
    std::ofstream(SettingsPath()) << j.dump(2);
}

std::wstring DownloadDir(const Settings& s) {
    std::wstring d = s.downloadDir.empty() ? AppDataDir() + L"\\downloads" : Widen(s.downloadDir);
    EnsureDir(d);
    return d;
}

static std::wstring PendingPath() { return AppDataDir() + L"\\unfinished-flash.json"; }

bool LoadPendingFlash(PendingFlash& out) {
    std::ifstream f(PendingPath());
    if (!f) return false;
    std::stringstream ss;
    ss << f.rdbuf();
    json j = json::parse(ss.str(), nullptr, false);
    if (!j.is_object()) return false;
    out.serial = j.value("serial", "");
    out.what = j.value("what", "");
    out.date = j.value("date", "");
    return !out.serial.empty();
}

void SavePendingFlash(const PendingFlash& p) {
    json j = {{"serial", p.serial}, {"what", p.what}, {"date", p.date}};
    std::ofstream(PendingPath()) << j.dump(2);
}

void ClearPendingFlash() { DeleteFileW(PendingPath().c_str()); }
