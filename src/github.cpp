#include "github.h"

#include <nlohmann/json.hpp>

#include "http.h"
#include "partitions.h"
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
    m.requiresRom = j.value("requires_rom", "");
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
        bool complete = m.anti >= 0;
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

bool FetchReleases(std::vector<Release>& out, std::string& error) {
    out.clear();
    auto res = HttpGet(std::string("https://api.github.com/repos/") + kReleaseRepo + "/releases?per_page=50",
                       "application/vnd.github+json");
    if (res.status == 0) {
        error = res.error;
        return false;
    }
    if (res.status == 404) return true;  // no releases published yet
    if (res.status == 403) {
        error = "GitHub limit reached. Try again later.";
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
        if (r.value("draft", false) || r.value("prerelease", false)) continue;
        Release rel;
        rel.tag = r.value("tag_name", "");
        rel.title = r.value("name", "");
        rel.body = r.value("body", "");
        rel.published = r.value("published_at", "").substr(0, 10);
        rel.kind = KindFromTag(rel.tag);
        if (rel.kind == ReleaseKind::Unknown) continue;
        for (auto& a : r.value("assets", json::array()))
            rel.assets.push_back({a.value("name", ""), a.value("url", ""), a.value("size", (uint64_t)0)});
        if (rel.kind != ReleaseKind::Tool) {
            const Asset* man = nullptr;
            for (auto& a : rel.assets)
                if (a.name == "manifest.json") man = &a;
            if (!man) {
                rel.manifest.error = "Release has no manifest.json";
            } else {
                auto mr = HttpGet(man->apiUrl, "application/octet-stream");
                if (mr.status != 200) rel.manifest.error = "Could not read manifest.json";
                else rel.manifest = ParseManifest(mr.body, rel.kind);
            }
        }
        out.push_back(std::move(rel));
    }
    return true;
}

bool FetchLatestGapps(GappsPackage& out, std::string& error) {
    auto res = HttpGet(std::string("https://api.github.com/repos/") + kGappsRepo + "/releases/latest", "application/vnd.github+json");
    if (res.status != 200) {
        error = res.status == 0 ? res.error : "GApps release not found (HTTP " + std::to_string(res.status) + ")";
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
            out.url = a.value("url", "");
            out.size = a.value("size", (uint64_t)0);
        }
    }
    for (auto& a : j.value("assets", json::array()))
        if (a.value("name", "") == out.name + ".sha256sum") sumUrl = a.value("url", "");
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
