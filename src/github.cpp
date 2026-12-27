#include "github.h"

#include <windows.h>

#include <algorithm>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <nlohmann/json.hpp>

#include "host.h"
#include "http.h"
#include "partitions.h"
#include "platform_tools.h"
#include "util.h"

using json = nlohmann::json;

ReleaseKind KindFromTag(const std::string& tag) {
    if (StartsWith(tag, "rom-")) return ReleaseKind::Rom;
    if (StartsWith(tag, "kernel-")) return ReleaseKind::Kernel;
    if (StartsWith(tag, "firmware-")) return ReleaseKind::Firmware;
    if (StartsWith(tag, "v")) return ReleaseKind::Tool;
    return ReleaseKind::Unknown;
}

const char* KindName(ReleaseKind k) {
    switch (k) {
        case ReleaseKind::Rom: return "ROM";
        case ReleaseKind::Kernel: return "Kernel";
        case ReleaseKind::Firmware: return "Firmware";
        case ReleaseKind::Tool: return "Flasher";
        default: return "Other";
    }
}

static bool IsBetaTag(const std::string& tag) {
    const std::string end = "-beta";
    return tag.size() > end.size() && tag.compare(tag.size() - end.size(), end.size(), end) == 0;
}

static bool PlainName(const std::string& n) {
    if (n.empty() || n.size() > 128) return false;
    if (n.find_first_of("/\\:*?\"<>|") != std::string::npos) return false;
    return n != "." && n != "..";
}

static bool IsHex64(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s)
        if (!isxdigit((unsigned char)c)) return false;
    return true;
}

Manifest ParseManifest(const std::string& text, ReleaseKind kind) {
    Manifest m;
    json j = json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        m.error = "manifest.json is not valid";
        return m;
    }
    m.type = j.value("type", "");
    m.device = j.value("device", "");
    m.version = j.value("version", "");
    m.build = j.value("build", "");
    if (kind == ReleaseKind::Rom) m.build = NormalBuild(m.build);
    m.requiresRom = NormalBuild(j.value("requires_rom", ""));
    m.anti = j.value("anti", -1);
    const char* want = kind == ReleaseKind::Rom ? "rom" : kind == ReleaseKind::Kernel ? "kernel" : "firmware";
    if (m.type != want) {
        m.error = "Package type does not match its release";
        return m;
    }
    if (m.device != kProduct) {
        m.error = "Package is not for this phone";
        return m;
    }
    for (auto& p : j.value("parts", json::array())) {
        ManifestFile f{p.value("name", ""), ToLower(p.value("sha256", "")), p.value("size", (uint64_t)0)};
        if (!PlainName(f.name) || !IsHex64(f.sha256) || f.size == 0) {
            m.error = "Package part list is not valid";
            return m;
        }
        m.parts.push_back(f);
    }
    if (kind == ReleaseKind::Rom) {
        json p = j.value("package", json::object());
        m.package = {p.value("name", ""), ToLower(p.value("sha256", "")), p.value("size", (uint64_t)0)};
        if (!PlainName(m.package.name) || !IsHex64(m.package.sha256) || m.package.size == 0) {
            m.error = "Package description is not valid";
            return m;
        }
    }
    for (auto& p : j.value("images", json::array())) {
        ManifestImage im{p.value("file", ""), p.value("partition", ""), ToLower(p.value("sha256", "")),
                         p.value("variant", ""), p.value("size", (uint64_t)0)};
        if (!PlainName(im.file) || !IsHex64(im.sha256) || im.size == 0) {
            m.error = "Package image list is not valid";
            return m;
        }
        bool allowed = kind == ReleaseKind::Firmware ? IsFirmwarePartition(im.partition)
                                                     : (Contains(kBootStage, im.partition) || Contains(kLogical, im.partition));
        if (!allowed) {
            m.error = "Package contains a partition this tool does not flash: " + im.partition;
            return m;
        }
        if (kind == ReleaseKind::Firmware && !FirmwareSizeOk(im.partition, im.variant, im.size)) {
            m.error = "Firmware image has an unexpected size: " + im.file;
            return m;
        }
        if (kind != ReleaseKind::Firmware && !im.variant.empty()) {
            m.error = "Package image list is not valid";
            return m;
        }
        m.images.push_back(im);
    }
    if (m.parts.empty() || (kind != ReleaseKind::Rom && m.images.empty())) {
        m.error = "Package is empty";
        return m;
    }
    if (kind == ReleaseKind::Firmware) {
        bool complete = true;
        for (auto& f : kFirmware) {
            std::string p = f.partition;
            auto has = [&](const std::string& variant) {
                for (auto& im : m.images)
                    if (im.partition == p && im.variant == variant) return true;
                return false;
            };
            if (p == "modemfirmware") complete = complete && has("cn") && has("global");
            else complete = complete && has("");
        }
        if (!complete || m.images.size() != kFirmware.size() + 1) {
            m.error = "Firmware package is incomplete";
            return m;
        }
    }
    m.valid = true;
    return m;
}

namespace {

// Message for a request GitHub refused because of its hourly limit, empty when it was not refused for that.
std::string LimitMessage(const HttpResponse& res) {
    if (!res.rateLimited) return {};
    if (res.rateReset <= 0) return "GitHub limit reached. Try again later.";
    time_t t = (time_t)res.rateReset;
    tm lt;
    localtime_s(&lt, &t);
    char buf[16];
    strftime(buf, sizeof(buf), "%H:%M", &lt);
    return std::string("GitHub limit reached. Checks work again at ") + buf + ".";
}

// The asset's public link when GitHub gave one, otherwise its API link.
const std::string& AssetUrl(const Asset& a) { return a.downloadUrl.empty() ? a.apiUrl : a.downloadUrl; }

// GitHub API GET that keeps the last answer with its ETag on disk. GitHub answers 304 when nothing
// changed and the kept answer is used. Without a login a 304 still counts against the hourly limit,
// so an answer younger than maxAgeSeconds is reused without asking at all.
HttpResponse CachedApiGet(const std::string& url, const std::string& cacheName, int maxAgeSeconds = 0) {
    static std::mutex mu;
    std::lock_guard<std::mutex> lock(mu);
    std::filesystem::path path = AppDataDir() + SEP + Widen(cacheName);
    json cached;
    {
        std::ifstream f(path, std::ios::binary);
        if (f) cached = json::parse(f, nullptr, false);
    }
    bool haveCache = cached.is_object() && cached.value("url", "") == url && cached.contains("body");
    if (haveCache && maxAgeSeconds > 0 && time(nullptr) - cached.value("time", (int64_t)0) < maxAgeSeconds) {
        HttpResponse res;
        res.status = 200;
        res.body = cached.value("body", "");
        return res;
    }
    std::string etag = haveCache ? cached.value("etag", "") : "";
    HttpResponse res = HttpGet(url, "application/vnd.github+json", etag);
    if (res.status == 304 && haveCache) {
        res.status = 200;
        res.body = cached.value("body", "");
        res.etag = etag;
    }
    if (res.status == 200 && !res.etag.empty()) {
        std::ofstream f(path, std::ios::binary | std::ios::trunc);
        if (f) f << json{{"url", url}, {"etag", res.etag}, {"body", res.body}, {"time", (int64_t)time(nullptr)}}.dump();
    }
    return res;
}

}  // namespace

bool FetchReleases(std::vector<Release>& out, std::string& error, int maxAgeSeconds) {
    out.clear();
    auto res = CachedApiGet(std::string("https://api.github.com/repos/") + kReleaseRepo + "/releases?per_page=50", "releases-cache.json",
                            maxAgeSeconds);
    if (res.status == 0) {
        error = res.error;
        return false;
    }
    if (res.status == 404) return true;  // no releases published yet
    if (res.rateLimited) {
        error = LimitMessage(res);
        return false;
    }
    if (res.status != 200) {
        error = "GitHub answered with HTTP " + std::to_string(res.status);
        return false;
    }
    json j = json::parse(res.body, nullptr, false);
    if (!j.is_array()) {
        error = "Unexpected answer from GitHub";
        return false;
    }
    out.clear();
    for (auto& r : j) {
        if (r.value("draft", false)) continue;
        Release rel;
        rel.tag = r.value("tag_name", "");
        rel.beta = r.value("prerelease", false) || IsBetaTag(rel.tag);
        rel.title = r.value("name", "");
        rel.body = r.value("body", "");
        rel.publishedAt = r.value("published_at", "");
        rel.published = rel.publishedAt.substr(0, 10);
        rel.kind = KindFromTag(rel.tag);
        if (rel.kind == ReleaseKind::Unknown) continue;
        if (rel.beta && rel.kind != ReleaseKind::Rom && rel.kind != ReleaseKind::Kernel) continue;
        for (auto& a : r.value("assets", json::array()))
            rel.assets.push_back({a.value("name", ""), a.value("url", ""), a.value("browser_download_url", ""), a.value("size", (uint64_t)0)});
        if (rel.kind != ReleaseKind::Tool) {
            const Asset* man = nullptr;
            for (auto& a : rel.assets)
                if (a.name == "manifest.json") man = &a;
            if (!man) {
                rel.manifest.error = "Release has no manifest.json";
            } else {
                auto mr = HttpGet(AssetUrl(*man), "application/octet-stream");
                if (mr.rateLimited) rel.manifest.error = LimitMessage(mr);
                else if (mr.status == 0) rel.manifest.error = "Could not download manifest.json: " + mr.error;
                else if (mr.status != 200) rel.manifest.error = "Could not download manifest.json (HTTP " + std::to_string(mr.status) + ")";
                else rel.manifest = ParseManifest(mr.body, rel.kind);
            }
        }
        out.push_back(std::move(rel));
    }
    // Newest first. GitHub orders by the date of the tagged commit, which releases share, not by when they were published.
    std::stable_sort(out.begin(), out.end(), [](const Release& a, const Release& b) { return a.publishedAt > b.publishedAt; });
    return true;
}

bool FetchLatestGapps(GappsPackage& out, std::string& error) {
    auto res = CachedApiGet(std::string("https://api.github.com/repos/") + kGappsRepo + "/releases/latest", "gapps-cache.json");
    if (res.status != 200) {
        error = res.status == 0 ? res.error
                : res.rateLimited ? LimitMessage(res)
                                  : "GApps release not found (HTTP " + std::to_string(res.status) + ")";
        return false;
    }
    json j = json::parse(res.body, nullptr, false);
    if (!j.is_object()) {
        error = "Unexpected answer from GitHub";
        return false;
    }
    std::string sumUrl;
    for (auto& a : j.value("assets", json::array())) {
        std::string n = a.value("name", "");
        if (n.size() > 4 && n.substr(n.size() - 4) == ".zip") {
            out.name = n;
            out.url = a.value("browser_download_url", "");
            if (out.url.empty()) out.url = a.value("url", "");
            out.size = a.value("size", (uint64_t)0);
        }
    }
    for (auto& a : j.value("assets", json::array()))
        if (a.value("name", "") == out.name + ".sha256sum") {
            sumUrl = a.value("browser_download_url", "");
            if (sumUrl.empty()) sumUrl = a.value("url", "");
        }
    if (out.name.empty() || sumUrl.empty()) {
        error = "GApps release has no zip with a checksum";
        return false;
    }
    auto s = HttpGet(sumUrl, "application/octet-stream");
    std::string sum = Trim(s.body).substr(0, 64);
    if (s.status != 200 || !IsHex64(sum)) {
        error = "Could not read the GApps checksum";
        return false;
    }
    out.sha256 = ToLower(sum);
    return true;
}

bool FetchLatestTool(ToolRelease& out, std::string& error) {
    // Same list and cache as FetchReleases, so a check at start leaves the release list fresh for it.
    auto res = CachedApiGet(std::string("https://api.github.com/repos/") + kReleaseRepo + "/releases?per_page=50", "releases-cache.json");
    if (res.status == 0) {
        error = res.error;
        return false;
    }
    if (res.rateLimited) {
        error = LimitMessage(res);
        return false;
    }
    if (res.status != 200) {
        error = "GitHub answered with HTTP " + std::to_string(res.status);
        return false;
    }
    json j = json::parse(res.body, nullptr, false);
    if (!j.is_array()) {
        error = "Unexpected answer from GitHub";
        return false;
    }
    out = {};
    for (auto& r : j) {
        if (r.value("draft", false) || r.value("prerelease", false)) continue;
        std::string tag = r.value("tag_name", "");
        if (KindFromTag(tag) != ReleaseKind::Tool) continue;
        std::string version = tag.substr(1);
        if (kMobile) {  // only a release that has the Android app is an update here
            bool apk = false;
            for (auto& a : r.value("assets", json::array())) {
                std::string n = a.value("name", "");
                apk = apk || (n.size() > 4 && n.substr(n.size() - 4) == ".apk");
            }
            if (!apk) continue;
        }
        if (!out.version.empty() && !NewerVersion(version, out.version)) continue;
        out.version = version;
        out.url = r.value("html_url", "");
    }
    return true;
}
