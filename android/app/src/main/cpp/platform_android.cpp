// Android versions of the parts of the flasher that use Windows directly: files, network, hashes, log, dialogs.
#include <android/asset_manager.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdio>
#include <filesystem>
#include <map>
#include <mutex>
#include <vector>

#include "diag.h"
#include "dialogs.h"
#include "http.h"
#include "java.h"
#include "mobile.h"
#include "platform_android.h"
#include "platform_tools.h"
#include "proc.h"
#include "sha256.h"
#include "util.h"

namespace fs = std::filesystem;

namespace platform {
std::string filesDir, libraryDir;
AAssetManager* assets = nullptr;
}  // namespace platform

// ---------- util ----------

// wchar_t is a full code point here.
std::wstring Widen(const std::string& s) {
    std::wstring out;
    for (size_t i = 0; i < s.size();) {
        auto c = (unsigned char)s[i];
        int n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (n == 0 || i + (size_t)n > s.size()) {
            out += L'?';
            i++;
            continue;
        }
        uint32_t cp = n == 1 ? c : c & (0xff >> (n + 1));
        for (int k = 1; k < n; k++) cp = (cp << 6) | ((unsigned char)s[i + k] & 0x3f);
        out += (wchar_t)cp;
        i += (size_t)n;
    }
    return out;
}

std::string Narrow(const std::wstring& w) {
    std::string out;
    for (wchar_t wc : w) {
        auto c = (uint32_t)wc;
        if (c < 0x80) {
            out += (char)c;
        } else if (c < 0x800) {
            out += (char)(0xc0 | c >> 6);
            out += (char)(0x80 | (c & 0x3f));
        } else if (c < 0x10000) {
            out += (char)(0xe0 | c >> 12);
            out += (char)(0x80 | ((c >> 6) & 0x3f));
            out += (char)(0x80 | (c & 0x3f));
        } else {
            out += (char)(0xf0 | c >> 18);
            out += (char)(0x80 | ((c >> 12) & 0x3f));
            out += (char)(0x80 | ((c >> 6) & 0x3f));
            out += (char)(0x80 | (c & 0x3f));
        }
    }
    return out;
}

std::wstring AppDataDir() { return Widen(platform::filesDir); }

bool EnsureDir(const std::wstring& path) {
    if (path.empty()) return false;
    std::error_code ec;
    fs::create_directories(Narrow(path), ec);
    return fs::is_directory(Narrow(path), ec);
}

bool FileExists(const std::wstring& path) {
    struct stat st {};
    return stat(Narrow(path).c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

uint64_t FileSize(const std::wstring& path) {
    struct stat st {};
    return stat(Narrow(path).c_str(), &st) == 0 ? (uint64_t)st.st_size : 0;
}

// ---------- diagnostics log ----------

namespace {
std::mutex g_logMu;
FILE* g_log = nullptr;
std::wstring g_logPath;
std::atomic<bool> g_logJob{false};

std::string Stamp(bool file) {
    timeval t{};
    gettimeofday(&t, nullptr);
    tm lt{};
    localtime_r(&t.tv_sec, &lt);
    char buf[64];
    strftime(buf, sizeof(buf), file ? "%Y-%m-%d_%H%M%S" : "%H:%M:%S", &lt);
    if (!file) snprintf(buf + strlen(buf), 8, ".%03d", (int)(t.tv_usec / 1000));
    return buf;
}
}  // namespace

std::wstring DiagFolder() { return AppDataDir() + L"/logs"; }
std::wstring DiagFile() { return g_logPath; }

void DiagOpen() {
    std::string dir = Narrow(DiagFolder());
    EnsureDir(Widen(dir));
    std::vector<std::string> old;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(dir, ec))
        if (e.path().extension() == ".log") old.push_back(e.path().string());
    std::sort(old.begin(), old.end());  // names start with the date, so this is oldest first
    for (size_t i = 0; i + 29 < old.size(); i++) unlink(old[i].c_str());
    std::lock_guard<std::mutex> l(g_logMu);
    std::string path = dir + "/" + Stamp(true) + ".log";
    g_logPath = Widen(path);
    g_log = fopen(path.c_str(), "abe");
}

void Diag(const std::string& line) {
    std::lock_guard<std::mutex> l(g_logMu);
    if (!g_log) return;
    fprintf(g_log, "%s  %s\n", Stamp(false).c_str(), line.c_str());
    fflush(g_log);
}

void DiagSetJob(bool active) { g_logJob = active; }
bool DiagJobActive() { return g_logJob; }

// ---------- dialogs ----------

namespace {
std::mutex g_pickMu;
Picked g_picked;
std::wstring g_result;
bool g_haveResult = false;

void Pick(bool folder, Picked picked) {
    {
        std::lock_guard<std::mutex> l(g_pickMu);
        g_picked = std::move(picked);
        g_haveResult = false;
    }
    java::Call("pick", "(Z)V", (jboolean)folder);
}
}  // namespace

void PickFile(HWND__*, const wchar_t*, const wchar_t*, const wchar_t*, Picked picked) { Pick(false, std::move(picked)); }
void PickFolder(HWND__*, const wchar_t*, Picked picked) { Pick(true, std::move(picked)); }

void platform::SetPicked(const std::string& path) {
    std::lock_guard<std::mutex> l(g_pickMu);
    g_result = Widen(path);
    g_haveResult = true;
}

void platform::DeliverPicked() {
    Picked fn;
    std::wstring path;
    {
        std::lock_guard<std::mutex> l(g_pickMu);
        if (!g_haveResult) return;
        g_haveResult = false;
        fn = std::move(g_picked);
        g_picked = nullptr;
        path = g_result;
    }
    if (fn && !path.empty()) fn(path);
}

void OpenUrl(const char* url) { java::Call("openUrl", "(Ljava/lang/String;)V", (jstring)java::Str(url)); }
void OpenFolder(const std::wstring&) {}

// ---------- mobile ----------

namespace mobile {

float g_safeTop = 0, g_safeBottom = 0, g_keyboard = 0;

void* Asset(const char* name, int& size) {
    static std::map<std::string, std::vector<char>> kept;
    auto& data = kept[name];
    if (data.empty()) {
        AAsset* a = AAssetManager_open(platform::assets, name, AASSET_MODE_BUFFER);
        if (!a) return nullptr;
        data.resize((size_t)AAsset_getLength(a));
        AAsset_read(a, data.data(), data.size());
        AAsset_close(a);
    }
    size = (int)data.size();
    return data.data();
}

bool NeedsUsbAccess() { return platform::needsUsbAccess; }
void AskUsbAccess() { java::Call("askUsbAccess", "()V"); }
void JobStarted() { java::Call("jobStarted", "()V"); }
void ShareLog(const std::wstring& file) { java::Call("shareLog", "(Ljava/lang/String;)V", (jstring)java::Str(Narrow(file))); }
void Quit() { java::Call("quit", "()V"); }

}  // namespace mobile

std::atomic<bool> platform::needsUsbAccess{false};

// ---------- network ----------

namespace {
struct Download {
    const std::function<void(uint64_t, uint64_t)>* onProgress;
    const std::atomic<bool>* cancel;
};
}  // namespace

bool platform::DownloadProgress(jlong handle, jlong done, jlong total) {
    auto* d = (Download*)handle;
    if (*d->cancel) return false;
    if (*d->onProgress) (*d->onProgress)((uint64_t)done, (uint64_t)total);
    return true;
}

HttpResponse HttpGet(const std::string& url, const std::string& accept, const std::string& ifNoneMatch) {
    HttpResponse res;
    JNIEnv* env = java::Env();
    // status, body, error, etag, rate limit remaining, rate limit reset
    auto a = (jobjectArray)java::CallObject(env, "httpGet", "(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;)[Ljava/lang/String;",
                                            (jstring)java::Str(url), (jstring)java::Str(accept), (jstring)java::Str(ifNoneMatch));
    if (!a) {
        res.error = "Request failed";
        return res;
    }
    auto get = [&](int i) {
        auto s = (jstring)env->GetObjectArrayElement(a, i);
        std::string v = java::ToString(env, s);
        if (s) env->DeleteLocalRef(s);
        return v;
    };
    res.status = atoi(get(0).c_str());
    res.body = get(1);
    res.error = get(2);
    res.etag = get(3);
    if ((res.status == 403 || res.status == 429) && get(4) == "0") {
        res.rateLimited = true;
        res.rateReset = strtoll(get(5).c_str(), nullptr, 10);
    }
    env->DeleteLocalRef(a);
    return res;
}

bool HttpDownload(const std::string& url, const std::wstring& dest, const std::function<void(uint64_t, uint64_t)>& onProgress,
                  const std::atomic<bool>& cancel, std::string& error) {
    Download d{&onProgress, &cancel};
    error = java::CallString("httpDownload", "(Ljava/lang/String;Ljava/lang/String;J)Ljava/lang/String;", (jstring)java::Str(url),
                             (jstring)java::Str(Narrow(dest)), (jlong)&d);
    if (error.empty() && !FileExists(dest)) error = "Cannot finish the download file";
    return error.empty();
}

// ---------- hashes ----------

namespace {
std::string HashFile(const std::wstring& path, const char* algorithm, const std::function<void(uint64_t)>& onProgress, const std::atomic<bool>* cancel) {
    FILE* f = fopen(Narrow(path).c_str(), "rbe");
    if (!f) return {};
    setvbuf(f, nullptr, _IONBF, 0);
    JNIEnv* env = java::Env();
    jobject digest = java::CallObject(env, "digest", "(Ljava/lang/String;)Ljava/security/MessageDigest;", (jstring)java::Str(algorithm));
    std::vector<char> buf(4 << 20);
    jobject view = env->NewDirectByteBuffer(buf.data(), (jlong)buf.size());
    uint64_t done = 0;
    size_t n;
    bool ok = digest && view;
    while (ok && (n = fread(buf.data(), 1, buf.size(), f)) > 0) {
        if (cancel && *cancel) ok = false;
        else java::Call("digestUpdate", "(Ljava/security/MessageDigest;Ljava/nio/ByteBuffer;I)V", digest, view, (jint)n);
        done += n;
        if (onProgress) onProgress(done);
    }
    if (ferror(f)) ok = false;
    fclose(f);
    std::string hex = ok ? java::CallString("digestHex", "(Ljava/security/MessageDigest;)Ljava/lang/String;", digest) : "";
    if (view) env->DeleteLocalRef(view);
    if (digest) env->DeleteLocalRef(digest);
    return hex;
}
}  // namespace

std::string Sha256File(const std::wstring& path, const std::function<void(uint64_t)>& onProgress, const std::atomic<bool>* cancel) {
    return HashFile(path, "SHA-256", onProgress, cancel);
}
std::string Sha1File(const std::wstring& path) { return HashFile(path, "SHA-1", nullptr, nullptr); }

// ---------- adb and fastboot ----------

// Both are part of the app. Android only runs programs from the folder the app's native libraries are installed in.
bool EnsurePlatformTools(PlatformTools& out, const std::function<void(const std::string&)>& status, const std::atomic<bool>&, std::string& error) {
    out.adb = Widen(platform::libraryDir + "/libadb.so");
    out.fastboot = Widen(platform::libraryDir + "/libfastboot.so");
    if (!FileExists(out.adb) || !FileExists(out.fastboot)) {
        error = "adb and fastboot are missing from the app. Install it again.";
        return false;
    }
    status("Starting adb");
    std::error_code ec;
    fs::remove_all(platform::filesDir + "/tmp", ec);  // left over from an update that was interrupted
    auto v = RunProcess(out.adb, {"version"});
    for (auto& line : SplitLines(v.output))
        if (StartsWith(line, "Version ")) out.version = line.substr(8, line.find('-') == std::string::npos ? std::string::npos : line.find('-') - 8);
    auto r = RunProcess(out.adb, {"start-server"});
    if (r.exitCode != 0) {
        error = "adb did not start: " + Trim(r.output);
        return false;
    }
    return true;
}

bool NewerVersion(const std::string& a, const std::string& b) {
    if (a.empty() || b.empty()) return !a.empty();
    int x[3] = {}, y[3] = {};
    sscanf(a.c_str(), "%d.%d.%d", &x[0], &x[1], &x[2]);
    sscanf(b.c_str(), "%d.%d.%d", &y[0], &y[1], &y[2]);
    return std::lexicographical_compare(y, y + 3, x, x + 3);
}

// They are updated with the app.
bool LatestPlatformTools(ToolsRelease&, std::string&, int) { return false; }
bool UpdatePlatformTools(const ToolsRelease&, PlatformTools&, const std::function<void(const std::string&)>&, std::string&) { return false; }
