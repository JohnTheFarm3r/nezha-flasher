#pragma once
#include <atomic>
#include <mutex>
#include <string>
#include <vector>

#include "platform_tools.h"

enum class Mode { None, Android, Recovery, Sideload, Bootloader, FastbootD, Unauthorized };

const char* ModeName(Mode m);

struct DeviceInfo {
    Mode mode = Mode::None;
    std::string serial;
    int count = 0;              // phones of this model found over USB
    std::vector<std::string> serials;  // all phones of this model, for the picker
    std::vector<std::string> unauthorized;  // in serials, but USB debugging is not allowed yet, so the model is not known
    bool otherModel = false;    // a different phone is connected
    std::string slot;           // "a" or "b"
    std::string romVersion;     // ro.lineage.version
    std::string hyperosVersion; // ro.mi.os.version.name
    std::string romBuild;       // YYYYMMDD, or YYYYMMDD-V2 and so on for a later build of that date
    std::string kernel;         // uname -r
    std::string securityPatch;
    std::string region;         // ro.boot.hwc
    std::string os;             // "lineage" or "hyperos", read in Android or recovery; empty when it cannot be read
    std::string unlocked;       // "yes" or "no" (bootloader), "" if unknown
    std::string anti;           // bootloader only
    bool suPresent = false;     // an su binary exists (root not yet granted)
    bool gapps = false;         // Google Play services is installed (Android only)
    int battery = -1;
};

// Polls adb and fastboot. Network ADB connections are ignored: flashing needs USB.
class DeviceMonitor {
public:
    void SetTools(const PlatformTools& t);
    void Refresh();             // blocking, call from a worker thread
    bool Polled() const { return polled_; }  // phones were looked for at least once
    DeviceInfo Get();
    void Invalidate();          // forget cached details after a mode change
    void Select(const std::string& serial);  // phone shown and used by jobs
    void Lock(bool locked);     // while locked, never switch to another phone
private:
    std::mutex mu_;
    std::mutex refreshMu_;      // one refresh at a time: fastboot USB access is exclusive
    std::string selected_;
    bool picked_ = false;       // selected_ was chosen in the picker, not automatically
    bool locked_ = false;
    PlatformTools tools_;
    DeviceInfo info_;
    std::string detailsFor_;    // serial + mode the details belong to
    std::atomic<bool> polled_{false};
};

std::string AdbShell(const PlatformTools& t, const std::string& serial, const std::string& cmd, int* exitCode = nullptr);
std::string FastbootGetvar(const PlatformTools& t, const std::string& serial, const std::string& var);
