#include "settings.h"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

#include "archive.h"
#include "host.h"
#include "partitions.h"
#include "util.h"

using json = nlohmann::json;

static std::filesystem::path SettingsPath() { return AppDataDir() + SEP L"settings.json"; }

Settings LoadSettings() {
    Settings s;
    std::ifstream f(SettingsPath());
    if (f) {
        std::stringstream ss;
        ss << f.rdbuf();
        json j = json::parse(ss.str(), nullptr, false);
        if (j.is_object()) {
            s.checkOnStart = j.value("check_on_start", s.checkOnStart);
            s.uiScale = j.value("ui_scale", 0);
            s.fontScale = j.value("font_scale", 100);
            if (s.uiScale != 0 && (s.uiScale < 75 || s.uiScale > 200)) s.uiScale = 0;
            if (s.fontScale < 75 || s.fontScale > 150) s.fontScale = 100;
            s.downloadDir = j.value("download_dir", "");
            s.backupDir = j.value("backup_dir", "");
            s.gappsSource = j.value("gapps_source", 0) == 1 ? 1 : 0;
            s.gappsFile = j.value("gapps_file", "");
            s.expert = j.value("expert", false);
            s.extraZip = j.value("extra_zip", "");
        }
    }
    return s;
}

void SaveSettings(const Settings& s) {
    json j = {{"check_on_start", s.checkOnStart},
              {"ui_scale", s.uiScale},
              {"font_scale", s.fontScale},
              {"download_dir", s.downloadDir},
              {"backup_dir", s.backupDir},
              {"gapps_source", s.gappsSource},
              {"gapps_file", s.gappsFile},
              {"expert", s.expert},
              {"extra_zip", s.extraZip}};
    std::ofstream(SettingsPath()) << j.dump(2);
}

std::wstring DownloadDir(const Settings& s) {
    std::wstring d = s.downloadDir.empty() ? AppDataDir() + SEP L"downloads" : Widen(s.downloadDir);
    EnsureDir(d);
    return d;
}

// Only folders the tool creates count, so other files in a folder the user picked are never touched.
static bool IsDownloadFolder(const std::filesystem::directory_entry& e) {
    if (!e.is_directory()) return false;
    std::wstring n = e.path().filename().wstring();
    return n == L"gapps" || n.rfind(L"rom-", 0) == 0 || n.rfind(L"firmware-", 0) == 0 || n.rfind(L"kernel-", 0) == 0;
}

uint64_t DownloadsSize(const Settings& s) {
    namespace fs = std::filesystem;
    std::error_code ec;
    uint64_t total = 0;
    for (auto& e : fs::directory_iterator(DownloadDir(s), ec)) {
        if (!IsDownloadFolder(e)) continue;
        for (auto& f : fs::recursive_directory_iterator(e.path(), ec))
            if (f.is_regular_file(ec)) total += f.file_size(ec);
    }
    return total;
}

bool ClearDownloads(const Settings& s, std::string& error) {
    namespace fs = std::filesystem;
    std::error_code ec;
    bool ok = true;
    for (auto& e : fs::directory_iterator(DownloadDir(s), ec)) {
        if (!IsDownloadFolder(e)) continue;
        std::error_code rc;
        fs::remove_all(e.path(), rc);
        if (rc) {
            ok = false;
            error = "Some files could not be deleted: " + Narrow(e.path().filename().wstring()) + ".";
        }
    }
    return ok;
}

static std::filesystem::path PendingPath() { return AppDataDir() + SEP L"unfinished-flash.json"; }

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

void ClearPendingFlash() { DeleteFileW(PendingPath().wstring().c_str()); }

static std::filesystem::path KernelsPath() { return AppDataDir() + SEP L"installed-kernels.json"; }

static json LoadKernels() {
    std::ifstream f(KernelsPath());
    if (!f) return json::object();
    std::stringstream ss;
    ss << f.rdbuf();
    json j = json::parse(ss.str(), nullptr, false);
    return j.is_object() ? j : json::object();
}

bool LoadInstalledKernel(const std::string& serial, InstalledKernel& out) {
    json j = LoadKernels();
    if (serial.empty() || !j.contains(serial) || !j[serial].is_object()) return false;
    const json& k = j[serial];
    out = {serial, k.value("tag", ""), k.value("uname", ""), k.value("rom_build", "")};
    return !out.tag.empty();
}

void SaveInstalledKernel(const InstalledKernel& k) {
    json j = LoadKernels();
    j[k.serial] = {{"tag", k.tag}, {"uname", k.uname}, {"rom_build", k.romBuild}};
    std::ofstream(KernelsPath()) << j.dump(2);
}

void ForgetInstalledKernel(const std::string& serial) {
    json j = LoadKernels();
    if (!j.contains(serial)) return;
    j.erase(serial);
    std::ofstream(KernelsPath()) << j.dump(2);
}

static std::filesystem::path NoticePath() { return std::filesystem::path(AppDataDir()) / L"update-notice.json"; }

NoticeState LoadNoticeState() {
    NoticeState n;
    std::ifstream f(NoticePath());
    if (!f) return n;
    std::stringstream ss;
    ss << f.rdbuf();
    json j = json::parse(ss.str(), nullptr, false);
    if (!j.is_object()) return n;
    n.since = j.value("since", "");
    n.serial = j.value("serial", "");
    n.romBuild = j.value("rom_build", "");
    n.kernel = j.value("kernel", "");
    for (auto& t : j.value("shown", json::array()))
        if (t.is_string()) n.shown.push_back(t.get<std::string>());
    return n;
}

void SaveNoticeState(const NoticeState& n) {
    json j = {{"since", n.since}, {"serial", n.serial}, {"rom_build", n.romBuild}, {"kernel", n.kernel}, {"shown", n.shown}};
    std::ofstream(NoticePath()) << j.dump(2);
}

static std::filesystem::path ExtraZipDir() { return std::filesystem::path(AppDataDir()) / L"extra-zip"; }

std::wstring ExtraZipPath(const Settings& s) {
    return s.extraZip.empty() ? std::wstring() : (ExtraZipDir() / Widen(s.extraZip)).wstring();
}

bool StoreExtraZip(const std::wstring& source, std::string& name, std::string& error) {
    namespace fs = std::filesystem;
    std::vector<std::string> entries;
    if (!ListArchive(source, entries, error)) {
        error = "This file is not a ZIP.";
        return false;
    }
    // What recovery runs from a ZIP: its own installer, or an A/B update payload.
    const char* installer = "META-INF/com/google/android/update-binary";
    if (!Contains(entries, installer) && !Contains(entries, "payload.bin")) {
        error = std::string("Recovery cannot install this ZIP. It has no ") + installer + ".";
        return false;
    }
    fs::path from(source), dir = ExtraZipDir(), to = dir / from.filename(), tmp = dir / L"import.tmp";
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (!fs::equivalent(from, to, ec)) {  // not the kept copy itself
        fs::copy_file(from, tmp, fs::copy_options::overwrite_existing, ec);
        if (!ec) fs::rename(tmp, to, ec);
        if (ec) {
            fs::remove(tmp, ec);
            error = "The ZIP could not be copied.";
            return false;
        }
    }
    for (auto& e : fs::directory_iterator(dir, ec)) {
        std::error_code rc;
        if (e.path().filename() != to.filename()) fs::remove(e.path(), rc);
    }
    name = Narrow(to.filename().wstring());
    return true;
}

void DeleteExtraZip() {
    std::error_code ec;
    std::filesystem::remove_all(ExtraZipDir(), ec);
}
