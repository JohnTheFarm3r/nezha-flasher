#pragma once
#include <cstdint>
#include <string>
#include <vector>

enum class ReleaseKind { Rom, Kernel, Firmware, Tool, Unknown };

struct Asset {
    std::string name, apiUrl;
    std::string downloadUrl;  // public github.com link: downloads from it do not count against the API limit
    uint64_t size = 0;
};

struct ManifestFile {
    std::string name, sha256;
    uint64_t size = 0;
};

struct ManifestImage {
    std::string file, partition, sha256, variant;  // variant: "cn" or "global" for modemfirmware
    uint64_t size = 0;
};

struct Manifest {
    bool valid = false;
    std::string error;
    std::string type, device, version, build, requiresRom;
    int anti = -1;
    ManifestFile package;               // ROM: the fastboot update ZIP rebuilt from the parts
    std::vector<ManifestFile> parts;    // downloaded files: one ZIP or split volumes .zip.001, .002, ...
    std::vector<ManifestImage> images;
};

struct Release {
    std::string tag, title, body, published;
    std::string publishedAt;  // full timestamp, to tell which of two releases is newer
    bool beta = false;        // a prerelease on GitHub, or a tag ending in -beta
    ReleaseKind kind = ReleaseKind::Unknown;
    std::vector<Asset> assets;
    Manifest manifest;
};

ReleaseKind KindFromTag(const std::string& tag);
const char* KindName(ReleaseKind k);

inline const char* kReleaseRepo = "JohnTheFarm3r/nezha-flasher";
inline const char* kGappsRepo = "MindTheGapps/17.0.0-arm64";

// Fetches releases and their manifest.json. Returns false with error on network failure.
// maxAgeSeconds > 0: a list checked within that time is reused without asking GitHub.
bool FetchReleases(std::vector<Release>& out, std::string& error, int maxAgeSeconds = 0);

// Parses and validates a manifest. Image partitions outside the allowlists make it invalid.
Manifest ParseManifest(const std::string& json, ReleaseKind kind);

struct ToolRelease {
    std::string version;  // tag without the leading v, empty when no flasher release is published
    std::string url;      // the release's page on GitHub
};

// Newest published flasher release (tags starting with v). Returns false with error on network failure.
bool FetchLatestTool(ToolRelease& out, std::string& error);

struct GappsPackage {
    std::string name, url, sha256;
    uint64_t size = 0;
};

// Latest release of a GApps repository, with the SHA-256 from its .sha256sum asset.
bool FetchLatestGapps(GappsPackage& out, std::string& error);
