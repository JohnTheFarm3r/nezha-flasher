#include "platform_tools.h"

#include <windows.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

#include <cstdio>
#include <fstream>
#include <sstream>

#include "http.h"
#include "miniz.h"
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
