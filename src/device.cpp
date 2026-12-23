#include "device.h"

#include "diag.h"

#include <algorithm>

#include "partitions.h"
#include "proc.h"
#include "util.h"

const char* ModeName(Mode m) {
    switch (m) {
        case Mode::Android: return "Android";
        case Mode::Recovery: return "Recovery";
        case Mode::Sideload: return "Sideload";
        case Mode::Bootloader: return "Bootloader";
        case Mode::FastbootD: return "FastbootD";
        case Mode::Unauthorized: return "Not authorized";
        default: return "Not connected";
    }
}

std::string AdbShell(const PlatformTools& t, const std::string& serial, const std::string& cmd, int* exitCode) {
    auto r = RunProcess(t.adb, {"-s", serial, "shell", cmd});
    if (exitCode) *exitCode = r.exitCode;
    if (DiagJobActive()) Diag("  adb shell " + cmd + " -> [" + std::to_string(r.exitCode) + "] " + Trim(r.output).substr(0, 400));
    return Trim(r.output);
}

std::string FastbootGetvar(const PlatformTools& t, const std::string& serial, const std::string& var) {
    auto r = RunProcess(t.fastboot, {"-s", serial, "getvar", var});
    for (auto& line : SplitLines(r.output)) {
        std::string prefix = var + ":";
        if (StartsWith(line, prefix)) {
            std::string v = Trim(line.substr(prefix.size()));
            if (DiagJobActive()) Diag("  fastboot getvar " + var + " -> " + v);
            return v;
        }
    }
    if (DiagJobActive()) Diag("  fastboot getvar " + var + " -> no answer [" + std::to_string(r.exitCode) + "]");
    return {};
}

void DeviceMonitor::SetTools(const PlatformTools& t) {
    std::lock_guard<std::mutex> l(mu_);
    tools_ = t;
}

DeviceInfo DeviceMonitor::Get() {
    std::lock_guard<std::mutex> l(mu_);
    return info_;
}

void DeviceMonitor::Select(const std::string& serial) {
    std::lock_guard<std::mutex> l(mu_);
    if (!locked_) {
        selected_ = serial;
        picked_ = true;
        detailsFor_.clear();
    }
}

void DeviceMonitor::Lock(bool locked) {
    std::lock_guard<std::mutex> l(mu_);
    locked_ = locked;
}

void DeviceMonitor::Invalidate() {
    std::lock_guard<std::mutex> l(mu_);
    detailsFor_.clear();
}

void DeviceMonitor::Refresh() {
    std::lock_guard<std::mutex> once(refreshMu_);
    PlatformTools t;
    {
        std::lock_guard<std::mutex> l(mu_);
        t = tools_;
    }
    if (t.adb.empty()) return;

    struct Found {
        std::string serial;
        Mode mode;
    };
    std::vector<Found> found;
    bool other = false;

    auto adb = RunProcess(t.adb, {"devices", "-l"});
    for (auto& line : SplitLines(adb.output)) {
        if (StartsWith(line, "List of") || StartsWith(line, "*")) continue;
        auto tab = line.find_first_of(" \t");
        if (tab == std::string::npos) continue;
        std::string serial = line.substr(0, tab);
        if (serial.find(':') != std::string::npos) continue;  // network connection
        std::string rest = line.substr(tab);
        Mode m = Mode::None;
        if (rest.find(" unauthorized") != std::string::npos) m = Mode::Unauthorized;
        else if (rest.find(" sideload") != std::string::npos) m = Mode::Sideload;
        else if (rest.find(" recovery") != std::string::npos) m = Mode::Recovery;
        else if (rest.find(" device ") != std::string::npos) m = Mode::Android;
        if (m == Mode::None) continue;
        bool isModel = rest.find("device:nezha") != std::string::npos || rest.find("product:nezha") != std::string::npos;
        if (m == Mode::Unauthorized || isModel) found.push_back({serial, m});
        else other = true;
    }

    auto fb = RunProcess(t.fastboot, {"devices"});
    for (auto& line : SplitLines(fb.output)) {
        auto tab = line.find_first_of(" \t");
        if (tab == std::string::npos || line.find("fastboot") == std::string::npos) continue;
        std::string serial = line.substr(0, tab);
        if (FastbootGetvar(t, serial, "product") != kProduct) {
            other = true;
            continue;
        }
        Mode m = FastbootGetvar(t, serial, "is-userspace") == "yes" ? Mode::FastbootD : Mode::Bootloader;
        found.push_back({serial, m});
    }

    DeviceInfo next;
    next.count = (int)found.size();
    next.otherModel = other;
    for (auto& f : found) {
        if (std::find(next.serials.begin(), next.serials.end(), f.serial) != next.serials.end()) continue;
        next.serials.push_back(f.serial);
        if (f.mode == Mode::Unauthorized) next.unauthorized.push_back(f.serial);
    }
    {
        std::lock_guard<std::mutex> l(mu_);
        // An unauthorized phone can be any model, so it is only chosen automatically when no Xiaomi 17 Ultra is found.
        // Picking it in the picker still works.
        const Found* present = nullptr;
        const Found* best = nullptr;
        for (auto& f : found) {
            if (f.serial == selected_) present = &f;
            if (!best || (best->mode == Mode::Unauthorized && f.mode != Mode::Unauthorized)) best = &f;
        }
        bool autoUnauthorized = present && present->mode == Mode::Unauthorized && !picked_;
        if (!locked_ && (!present || autoUnauthorized) && (best ? best->serial : "") != selected_) {
            selected_ = best ? best->serial : "";
            picked_ = false;
        }
        for (auto& f : found)
            if (f.serial == selected_) {
                next.serial = f.serial;
                next.mode = f.mode;
            }
        if (locked_ && next.serial.empty()) next.serial = selected_;  // locked phone is gone for now
    }

    std::string key = next.serial + "|" + ModeName(next.mode);
    {
        std::lock_guard<std::mutex> l(mu_);
        if (key == detailsFor_ && info_.serial == next.serial) {
            DeviceInfo kept = info_;
            kept.count = next.count;
            kept.otherModel = next.otherModel;
            kept.serials = next.serials;
            info_ = kept;
            return;
        }
    }

    if (next.mode == Mode::Android || next.mode == Mode::Recovery) {
        std::string props = AdbShell(t, next.serial,
                                     "getprop ro.boot.slot_suffix; getprop ro.lineage.version; uname -r; "
                                     "getprop ro.build.version.security_patch; getprop ro.boot.hwc; "
                                     "getprop ro.boot.verifiedbootstate; command -v su; getprop ro.mi.os.version.name; "
                                     "getprop ro.build.display.id");
        std::vector<std::string> v;
        std::string cur;
        for (char c : props + "\n") {
            if (c == '\n') {
                v.push_back(Trim(cur));
                cur.clear();
            } else if (c != '\r') {
                cur += c;
            }
        }
        v.resize(9);
        next.slot = StartsWith(v[0], "_") ? v[0].substr(1) : v[0];
        next.romVersion = v[1];
        next.hyperosVersion = v[7];
        next.kernel = v[2];
        next.securityPatch = v[3];
        next.region = v[4];
        if (v[5] == "orange") next.unlocked = "yes";
        else if (v[5] == "green") next.unlocked = "no";
        next.suPresent = !v[6].empty();
        // Lineage sets ro.lineage.version in Android and its recovery; HyperOS sets ro.mi.os.version.name.
        std::string display = ToLower(v[8]);
        if (!next.romVersion.empty() || display.find("lineage") != std::string::npos) next.os = "lineage";
        else if (!v[7].empty() || next.mode == Mode::Android) next.os = "hyperos";
        auto dash = next.romVersion.find('-');
        if (dash != std::string::npos) next.romBuild = next.romVersion.substr(dash + 1, 8);
        if (next.mode == Mode::Android) {
            std::string lvl = AdbShell(t, next.serial, "dumpsys battery | grep -m1 level");
            auto c = lvl.find(':');
            if (c != std::string::npos) next.battery = atoi(lvl.substr(c + 1).c_str());
            next.gapps = AdbShell(t, next.serial, "pm path com.google.android.gms").find("package:") != std::string::npos;
        }
    } else if (next.mode == Mode::Bootloader || next.mode == Mode::FastbootD) {
        next.slot = FastbootGetvar(t, next.serial, "current-slot");
        next.unlocked = FastbootGetvar(t, next.serial, "unlocked");
        if (next.mode == Mode::Bootloader) next.anti = FastbootGetvar(t, next.serial, "anti");
    }

    if (next.mode == Mode::None) {
        Diag(std::string("Phone: none") + (next.otherModel ? ", another phone model is connected" : ""));
    } else {
        Diag("Phone: " + next.serial + ", " + ModeName(next.mode) + ", slot " + next.slot + ", rom " + next.romVersion + ", kernel " + next.kernel +
             ", patch " + next.securityPatch + ", region " + next.region + ", os " + (next.os.empty() ? "unknown" : next.os) + ", unlocked " + next.unlocked +
             (next.anti.empty() ? "" : ", anti " + next.anti) + ", su " + (next.suPresent ? "yes" : "no") + ", gapps " + (next.gapps ? "yes" : "no") +
             ", phones of this model " + std::to_string(next.count) + (next.otherModel ? ", another model also connected" : ""));
    }
    std::lock_guard<std::mutex> l(mu_);
    info_ = next;
    detailsFor_ = key;
}
