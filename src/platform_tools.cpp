#include "platform_tools.h"

#include <windows.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

#include <cstdio>
#include <ctime>
#include <filesystem>
#include <nlohmann/json.hpp>
#include <vector>
#include <fstream>
#include <sstream>

#include "http.h"
#include "miniz.h"
#include "sha256.h"
#include "util.h"

static const char* kUrl = "https://dl.google.com/android/repository/platform-tools-latest-windows.zip";
static const char* kRequired[] = {"adb.exe", "fastboot.exe", "AdbWinApi.dll", "AdbWinUsbApi.dll", "source.properties"};

static bool WantedEntry(const std::string& name) {
    if (name.find('/') != std::string::npos || name.empty()) return false;
    std::string l = ToLower(name);
    if (l == "adb.exe" || l == "fastboot.exe" || l == "source.properties") return true;
    return l.size() > 4 && l.substr(l.size() - 4) == ".dll";
}

bool SignedByGoogle(const std::wstring& file) {
    WINTRUST_FILE_INFO fi{};
    fi.cbStruct = sizeof(fi);
    fi.pcwszFilePath = file.c_str();
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    WINTRUST_DATA wd{};
    wd.cbStruct = sizeof(wd);
    wd.dwUIChoice = WTD_UI_NONE;
    wd.fdwRevocationChecks = WTD_REVOKE_NONE;
    wd.dwUnionChoice = WTD_CHOICE_FILE;
    wd.pFile = &fi;
    wd.dwStateAction = WTD_STATEACTION_VERIFY;
    LONG r = WinVerifyTrust(nullptr, &action, &wd);
    bool ok = false;
    if (r == ERROR_SUCCESS) {
        CRYPT_PROVIDER_DATA* pd = WTHelperProvDataFromStateData(wd.hWVTStateData);
        CRYPT_PROVIDER_SGNR* sg = pd ? WTHelperGetProvSignerFromChain(pd, 0, FALSE, 0) : nullptr;
        if (sg && sg->csCertChain > 0 && sg->pasCertChain[0].pCert) {
            wchar_t name[256];
            CertGetNameStringW(sg->pasCertChain[0].pCert, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, name, 256);
            ok = wcscmp(name, L"Google LLC") == 0;
        }
    }
    wd.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(nullptr, &action, &wd);
    return ok;
}

static std::string ReadVersion(const std::wstring& dir) {
    std::ifstream f(dir + L"\\source.properties");
    std::string line;
    while (std::getline(f, line))
        if (StartsWith(line, "Pkg.Revision=")) return Trim(line.substr(13));
    return {};
}

static bool Unpack(const std::wstring& zipPath, const std::wstring& dir, std::string& error) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, zipPath.c_str(), L"rb") != 0 || !f) {
        error = "Cannot open the platform tools download";
        return false;
    }
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_cfile(&zip, f, 0, 0)) {
        fclose(f);
        error = "Platform tools download is damaged";
        return false;
    }
    bool ok = true;
    mz_uint count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < count && ok; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&zip, i, &st) || st.m_is_directory) continue;
        std::string full = st.m_filename;
        if (!StartsWith(full, "platform-tools/")) continue;
        std::string name = full.substr(15);
        if (!WantedEntry(name)) continue;
        size_t size = 0;
        void* data = mz_zip_reader_extract_to_heap(&zip, i, &size, 0);
        if (!data) {
            error = "Could not unpack " + name;
            ok = false;
            break;
        }
        std::ofstream out(dir + L"\\" + Widen(name), std::ios::binary);
        out.write((const char*)data, (std::streamsize)size);
        mz_free(data);
    }
    for (const char* name : kRequired)
        if (ok && !FileExists(dir + L"\\" + Widen(name))) {
            error = "Platform tools download is missing " + std::string(name);
            ok = false;
        }
    mz_zip_reader_end(&zip);
    fclose(f);
    return ok;
}

bool EnsurePlatformTools(PlatformTools& out, const std::function<void(const std::string&)>& status,
                         const std::atomic<bool>& cancel, std::string& error) {
    std::wstring dir = AppDataDir() + L"\\platform-tools";
    out.adb = dir + L"\\adb.exe";
    out.fastboot = dir + L"\\fastboot.exe";
    if (FileExists(out.adb) && FileExists(out.fastboot) && SignedByGoogle(out.adb) && SignedByGoogle(out.fastboot)) {
        out.version = ReadVersion(dir);
        return true;
    }
    EnsureDir(dir);
    status("Downloading platform tools from Google");
    std::wstring zip = AppDataDir() + L"\\platform-tools.zip";
    if (!HttpDownload(kUrl, zip, nullptr, cancel, error)) return false;
    status("Unpacking platform tools");
    bool ok = Unpack(zip, dir, error);
    DeleteFileW(zip.c_str());
    if (!ok) return false;
    if (!SignedByGoogle(out.adb) || !SignedByGoogle(out.fastboot)) {
        DeleteFileW(out.adb.c_str());
        DeleteFileW(out.fastboot.c_str());
        error = "Platform tools signature check failed. They were removed.";
        return false;
    }
    out.version = ReadVersion(dir);
    return true;
}

static const char* kRepoBase = "https://dl.google.com/android/repository/";

// Text between <tag> and </tag> after from, or empty.
static std::string Between(const std::string& s, const std::string& tag, size_t from = 0, size_t to = std::string::npos) {
    size_t a = s.find("<" + tag + ">", from);
    if (a == std::string::npos || a >= to) return {};
    a += tag.size() + 2;
    size_t b = s.find("</" + tag + ">", a);
    if (b == std::string::npos || b > to) return {};
    return Trim(s.substr(a, b - a));
}

static std::vector<int> VersionParts(const std::string& v) {
    std::vector<int> out;
    std::stringstream ss(v);
    std::string p;
    while (std::getline(ss, p, '.')) out.push_back(atoi(p.c_str()));
    while (out.size() < 3) out.push_back(0);
    return out;
}

bool NewerVersion(const std::string& a, const std::string& b) {
    if (a.empty()) return false;
    if (b.empty()) return true;
    return VersionParts(a) > VersionParts(b);
}

static std::wstring CheckCachePath() { return AppDataDir() + L"\\platform-tools-check.json"; }

bool LatestPlatformTools(ToolsRelease& out, std::string& error, int maxAgeSeconds) {
    using json = nlohmann::json;
    {
        std::ifstream f(CheckCachePath());
        json j = json::parse(f, nullptr, false);
        if (!j.is_discarded() && maxAgeSeconds > 0 && time(nullptr) - j.value("time", (int64_t)0) < maxAgeSeconds) {
            out.version = j.value("version", "");
            out.url = j.value("url", "");
            out.sha1 = j.value("sha1", "");
            out.size = j.value("size", (uint64_t)0);
            if (!out.version.empty()) return true;
        }
    }
    auto res = HttpGet(std::string(kRepoBase) + "repository2-3.xml", "application/xml");
    if (res.status != 200) {
        error = res.error.empty() ? "Google's SDK repository answered " + std::to_string(res.status) + "." : res.error;
        return false;
    }
    const std::string& x = res.body;
    // Each release is a <remotePackage path="platform-tools"> block. Only the stable channel (channel-0) counts.
    ToolsRelease best;
    size_t pos = 0;
    const std::string open = "<remotePackage path=\"platform-tools\">";
    while ((pos = x.find(open, pos)) != std::string::npos) {
        size_t end = x.find("</remotePackage>", pos);
        if (end == std::string::npos) break;
        std::string block = x.substr(pos, end - pos);
        pos = end;
        if (block.find("<channelRef ref=\"channel-0\"/>") == std::string::npos) continue;
        std::string major = Between(block, "major"), minor = Between(block, "minor"), micro = Between(block, "micro");
        if (major.empty()) continue;
        std::string version = major + "." + (minor.empty() ? "0" : minor) + "." + (micro.empty() ? "0" : micro);
        size_t win = block.find("<host-os>windows</host-os>");
        if (win == std::string::npos) continue;
        size_t arch = block.rfind("<archive>", win);
        if (arch == std::string::npos) continue;
        ToolsRelease r;
        r.version = version;
        r.url = Between(block, "url", arch, win);
        r.size = strtoull(Between(block, "size", arch, win).c_str(), nullptr, 10);
        size_t c = block.find("<checksum type=\"sha1\">", arch);
        if (c != std::string::npos && c < win) {
            c += 22;
            r.sha1 = ToLower(Trim(block.substr(c, block.find("</checksum>", c) - c)));
        }
        if (r.url.empty() || r.sha1.size() != 40 || !r.size) continue;
        if (NewerVersion(r.version, best.version)) best = r;
    }
    if (best.version.empty()) {
        error = "No stable platform tools found in Google's SDK repository.";
        return false;
    }
    out = best;
    json j = {{"time", (int64_t)time(nullptr)}, {"version", best.version}, {"url", best.url}, {"sha1", best.sha1}, {"size", best.size}};
    std::ofstream(CheckCachePath()) << j.dump(2);
    return true;
}

bool UpdatePlatformTools(const ToolsRelease& r, PlatformTools& out, const std::function<void(const std::string&)>& status, std::string& error) {
    namespace fs = std::filesystem;
    std::wstring base = AppDataDir();
    std::wstring dir = base + L"\\platform-tools", next = base + L"\\platform-tools.new", old = base + L"\\platform-tools.old";
    std::wstring zip = base + L"\\platform-tools-update.zip";
    std::error_code ec;
    fs::remove_all(next, ec);
    fs::remove_all(old, ec);
    static std::atomic<bool> noCancel{false};
    status("Downloading platform tools " + r.version);
    if (!HttpDownload(kRepoBase + r.url, zip, nullptr, noCancel, error)) return false;
    status("Checking platform tools " + r.version);
    if (FileSize(zip) != r.size || Sha1File(zip) != r.sha1) {
        DeleteFileW(zip.c_str());
        error = "The platform tools download does not match Google's checksum. Nothing was changed.";
        return false;
    }
    EnsureDir(next);
    bool ok = Unpack(zip, next, error);
    DeleteFileW(zip.c_str());
    if (ok && (!SignedByGoogle(next + L"\\adb.exe") || !SignedByGoogle(next + L"\\fastboot.exe"))) {
        error = "The new platform tools are not signed by Google. Nothing was changed.";
        ok = false;
    }
    if (!ok) {
        fs::remove_all(next, ec);
        return false;
    }
    // Swap the folders; the old one comes back if the new one cannot be moved in.
    if (!MoveFileExW(dir.c_str(), old.c_str(), 0)) {
        fs::remove_all(next, ec);
        error = "The current platform tools are in use. Close other programs that use adb and try again.";
        return false;
    }
    if (!MoveFileExW(next.c_str(), dir.c_str(), 0)) {
        MoveFileExW(old.c_str(), dir.c_str(), 0);
        fs::remove_all(next, ec);
        error = "The new platform tools could not be moved in. Nothing was changed.";
        return false;
    }
    fs::remove_all(old, ec);
    out.adb = dir + L"\\adb.exe";
    out.fastboot = dir + L"\\fastboot.exe";
    out.version = ReadVersion(dir);
    return true;
}
