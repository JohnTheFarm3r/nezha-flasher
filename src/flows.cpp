#include "flows.h"

#include "diag.h"

#include <windows.h>

#include <chrono>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <thread>

#include "archive.h"
#include "host.h"
#include "http.h"
#include "partitions.h"
#include "proc.h"
#include "sha256.h"
#include "util.h"

std::atomic<bool> g_jobActive{false};

namespace {

// Marks a job as running and keeps the phone selection fixed until it ends.
struct ActiveGuard {
    DeviceMonitor* m;
    explicit ActiveGuard(DeviceMonitor* mon) : m(mon) {
        g_jobActive = true;
        DiagSetJob(true);
        m->Lock(true);
    }
    ~ActiveGuard() {
        m->Lock(false);
        DiagSetJob(false);
        g_jobActive = false;
    }
};

// Recorded before the first write, so an interrupted flash is never mistaken for a finished one.
void MarkUnfinished(JobPtr& job, const DeviceInfo& d, const std::string& what) {
    SavePendingFlash({d.serial, what, TodayIso()});
    job->SetCancellable(false);
}

DeviceInfo Current(Context& ctx) {
    ctx.monitor->Invalidate();
    ctx.monitor->Refresh();
    return ctx.monitor->Get();
}

// Waits until the phone is in one of the given modes.
bool WaitMode(JobPtr& job, Context& ctx, std::set<Mode> modes, int seconds, DeviceInfo& out) {
    for (int i = 0; i < seconds; i++) {
        if (job->cancel && job->Snapshot().cancellable) return false;
        out = Current(ctx);
        if (modes.count(out.mode)) return true;
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    return false;
}

#ifdef __ANDROID__
// Every mode is a new USB device to Android, which asks for access to it again.
const char* kNotDetected = " Allow USB access if this device asks for it. If it does not ask, unplug the cable and plug it in again. Then check again.";
const char* kWaitFastbootd =
    "Waiting for the phone in fastbootd. Allow USB access if this device asks for it. If it does not ask, unplug the cable and plug it in again. "
    "Flashing goes on once the phone shows up.";
#else
// Windows sometimes misses the phone after it restarts into another mode, even with the driver installed.
const char* kNotDetected =
    " If Windows does not list the phone, install or fix its driver. If the driver is installed, unplug the cable and plug it in again. Then check again.";
const char* kWaitFastbootd =
    "Waiting for the phone in fastbootd. If Windows does not list it, install or fix its driver. If the driver is installed, unplug the cable and plug it in again. Flashing goes on once the phone shows up.";
#endif

// Waits like WaitMode. If the phone does not show up in time, the job pauses so the user can fix the driver or the
// cable and check again, or stop. resend repeats the restart command when the phone is found in another mode.
bool WaitModeOrAsk(JobPtr& job, Context& ctx, std::set<Mode> modes, int seconds, DeviceInfo& d, const std::string& problem,
                   const std::function<void(DeviceInfo&)>& resend = nullptr) {
    auto found = [&] {
        job->Hint("");
        return true;
    };
    const int early = 25;
    if (WaitMode(job, ctx, modes, std::min(seconds, early), d)) return found();
    if (kMobile && d.mode == Mode::None && seconds > early && !job->cancel)
        job->Hint(std::string("The phone does not show up over USB yet. If its screen already shows ") + ModeName(*modes.begin()) +
                  ", unplug the cable and plug it in again.", true);
    if (WaitMode(job, ctx, modes, seconds - early, d)) return found();
    while (job->AskRetry(problem + kNotDetected)) {
        job->Log("Looking for the phone again");
        d = Current(ctx);
        if (resend && d.mode != Mode::None && d.mode != Mode::Unauthorized && !modes.count(d.mode)) resend(d);
        if (WaitMode(job, ctx, modes, 30, d)) return found();
    }
    return false;
}

int Fastboot(JobPtr& job, Context& ctx, const std::string& serial, std::vector<std::string> args,
             const std::function<void(const std::string&)>& onLine = nullptr) {
    std::vector<std::string> full = {"-s", serial};
    full.insert(full.end(), args.begin(), args.end());
    std::string shown = "fastboot";
    for (auto& a : args) shown += " " + a;
    job->Log(shown);
    auto r = RunProcess(ctx.tools.fastboot, full, [&](const std::string& line) {
        // fastboot 37 probes super with fetch before flashing; Xiaomi's bootloader does not know the command,
        // fastboot carries on and the flash succeeds. Kept in the diagnostics log only.
        // fastboot update also re-reads super_empty.img from the ZIP before every image.
        if (line.find("Fetching super") != std::string::npos || line.find("fetch first") != std::string::npos ||
            line.find("extracting super_empty.img (0 MB) to RAM") != std::string::npos) {
            Diag("  " + line);
            return;
        }
        job->Log("  " + line);
        if (onLine) onLine(line);
    });
    Diag("  fastboot exit code " + std::to_string(r.exitCode));
    return r.exitCode;
}

int Adb(JobPtr& job, Context& ctx, const std::string& serial, std::vector<std::string> args) {
    std::vector<std::string> full = {"-s", serial};
    full.insert(full.end(), args.begin(), args.end());
    std::string shown = "adb";
    for (auto& a : args) shown += " " + a;
    job->Log(shown);
    auto r = RunProcess(ctx.tools.adb, full, [&](const std::string& line) { job->Log("  " + line); });
    Diag("  adb exit code " + std::to_string(r.exitCode));
    return r.exitCode;
}

const char* kSideloadCancel = "Tap Cancel on the phone's ADB Sideload screen. The phone restarts after that.";
const char* kExtraMissing = "The additional ZIP was not found. Import it again in Settings. Nothing was flashed.";

// Restarts the phone over adb. From Android it first asks the power manager, which closes apps and shuts the
// system down cleanly, like the power menu. Android only allows that from adb for some targets (recovery needs a
// permission adb does not have), so if the phone has not started shutting down after a few seconds the tool
// falls back to adb reboot.
int AdbReboot(JobPtr& job, Context& ctx, const DeviceInfo& d, const std::string& target) {
    std::vector<std::string> args = {"reboot"};
    if (!target.empty()) args.push_back(target);
    if (d.mode == Mode::Android && target != "sideload") {
        std::string cmd = "svc power reboot" + (target.empty() ? std::string() : " " + target);
        job->Log("adb shell " + cmd);
        auto r = RunProcess(ctx.tools.adb, {"-s", d.serial, "shell", cmd + " 2>&1"});
        Diag("  adb shell exit code " + std::to_string(r.exitCode) + " " + Trim(r.output));
        bool refused = r.output.find("Failed to reboot") != std::string::npos || r.output.find("Exception") != std::string::npos || r.output.find("ecurity") != std::string::npos ||
                       r.output.find("usage") != std::string::npos;
        // Shutting down: the phone left adb, or Android marked the shutdown as requested.
        for (int i = 0; i < 15 && !refused; i++) {
            auto st = RunProcess(ctx.tools.adb, {"-s", d.serial, "shell", "getprop sys.shutdown.requested"});
            if (st.exitCode != 0 || !Trim(st.output).empty()) {
                job->Log("Android is shutting down");
                return 0;
            }
            Sleep(1000);
        }
        // Android's own refusal reads like the restart failed, so it is only in the diagnostics log.
        std::string next = (refused ? "Android does not allow a clean restart to " + (target.empty() ? std::string("Android") : target) + " over USB."
                                    : std::string("The phone did not start shutting down.")) +
                           " This is not a failure: it now restarts with adb reboot" + (target.empty() ? "" : " " + target) + " instead.";
        job->Log(next);
        job->Hint(next);
    }
    int rc = Adb(job, ctx, d.serial, args);
    // In ADB sideload, Lineage recovery takes the request and closes USB, but restarts only once Cancel is chosen
    // on its sideload screen.
    if (rc == 0 && d.mode == Mode::Sideload) job->Hint(kSideloadCancel);
    return rc;
}

// The selected phone must be connected. Only phones reporting the Xiaomi 17 Ultra codename are listed.
bool RequirePhone(JobPtr& job, Context& ctx, DeviceInfo& d) {
    for (int i = 0; i < 5; i++) {  // a phone that just changed mode can take a moment to answer
        d = Current(ctx);
        if (d.mode != Mode::None) break;
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
    if (d.mode == Mode::None) return job->Fail("Phone not found. Connect it with a USB cable.");
    if (d.mode == Mode::Unauthorized) return job->Fail("Allow USB debugging on the phone, then start again.");
    return true;
}

// Runs one fastboot flash, retrying once if the same phone comes back in the same mode.
bool FlashOne(JobPtr& job, Context& ctx, DeviceInfo& d, const std::string& target, const std::wstring& file) {
    Mode mode = d.mode;
    for (int attempt = 0; attempt < 2; attempt++) {
        if (Fastboot(job, ctx, d.serial, {"flash", target, Narrow(file)}) == 0) return true;
        if (attempt == 0) {
            job->Log("Retrying " + target);
            if (!WaitMode(job, ctx, {mode}, 30, d)) return false;
        }
    }
    return false;
}

bool RebootToBootloader(JobPtr& job, Context& ctx, DeviceInfo& d) {
    if (d.mode == Mode::Bootloader) return true;
    auto restart = [&](DeviceInfo& p) {
        if (p.mode == Mode::FastbootD) Fastboot(job, ctx, p.serial, {"reboot", "bootloader"});
        else AdbReboot(job, ctx, p, "bootloader");
    };
    restart(d);
    if (!WaitModeOrAsk(job, ctx, {Mode::Bootloader}, 120, d, "The phone did not reach the bootloader.", restart))
        return job->Fail("The phone did not reach the bootloader.");
    return true;
}

// Checks done in bootloader fastboot before anything is written.
bool BootloaderChecks(JobPtr& job, Context& ctx, DeviceInfo& d) {
    if (FastbootGetvar(ctx.tools, d.serial, "product") != kProduct)
        return job->Fail("This phone is not a Xiaomi 17 Ultra. Nothing was flashed.");
    if (FastbootGetvar(ctx.tools, d.serial, "is-userspace") != "no")
        return job->Fail("The phone is not in bootloader fastboot. Nothing was flashed.");
    if (FastbootGetvar(ctx.tools, d.serial, "unlocked") != "yes")
        return job->Fail("The bootloader is locked. This tool never unlocks or locks it. Nothing was flashed.");
    d.slot = FastbootGetvar(ctx.tools, d.serial, "current-slot");
    if (d.slot != "a" && d.slot != "b") return job->Fail("Could not read the active slot. Nothing was flashed.");
    return true;
}

bool DownloadParts(JobPtr& job, Context& ctx, const Release& rel, int step, std::vector<std::wstring>& files) {
    std::wstring dir = DownloadDir(ctx.settings) + SEP + Widen(rel.tag);
    EnsureDir(dir);
    uint64_t total = 0, before = 0;
    for (auto& p : rel.manifest.parts) total += p.size;
    job->Begin(step);
    for (size_t i = 0; i < rel.manifest.parts.size(); i++) {
        auto& part = rel.manifest.parts[i];
        std::wstring path = dir + SEP + Widen(part.name);
        files.push_back(path);
        std::string label = "Part " + std::to_string(i + 1) + " of " + std::to_string(rel.manifest.parts.size());
        if (FileSize(path) == part.size) {
            before += part.size;
            continue;
        }
        const Asset* asset = nullptr;
        for (auto& a : rel.assets)
            if (a.name == part.name) asset = &a;
        if (!asset) return job->Fail("The release is missing " + part.name);
        std::string err;
        auto t0 = std::chrono::steady_clock::now();
        bool ok = HttpDownload(asset->downloadUrl.empty() ? asset->apiUrl : asset->downloadUrl, path,
                               [&](uint64_t done, uint64_t) {
                                   double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
                                   uint64_t all = before + done;
                                   std::string eta;
                                   if (secs > 3 && done > 0)
                                       eta = ", " + FormatDuration((total - all) / (done / secs)) + " left";
                                   job->Progress(step, total ? (float)all / total : -1.0f,
                                                 label + ", " + FormatBytes(all) + " of " + FormatBytes(total) + eta);
                               },
                               job->cancel, err);
        if (!ok) return job->Fail(err);
        before += part.size;
    }
    job->Done(step, FormatBytes(total));
    return true;
}

bool VerifyFiles(JobPtr& job, const std::vector<std::wstring>& files, const std::vector<ManifestFile>& expect, int step) {
    job->Begin(step);
    uint64_t total = 0, before = 0;
    for (auto& e : expect) total += e.size;
    for (size_t i = 0; i < files.size(); i++) {
        if (FileSize(files[i]) != expect[i].size) {
            DeleteFileW(files[i].c_str());
            return job->Fail(expect[i].name + " has the wrong size and was deleted. Start again to download it.");
        }
        std::string h = Sha256File(files[i], [&](uint64_t d) {
            job->Progress(step, (float)(before + d) / total, expect[i].name);
        }, &job->cancel);
        if (job->cancel) return job->Fail("Cancelled");
        if (h != expect[i].sha256) {
            DeleteFileW(files[i].c_str());
            return job->Fail(expect[i].name + " is damaged and was deleted. Start again to download it.");
        }
        before += expect[i].size;
    }
    job->Done(step, "SHA-256 matches");
    return true;
}

bool GetGapps(JobPtr& job, Context& ctx, GappsChoice choice, const std::wstring& file, int step, std::wstring& out) {
    job->Begin(step);
    if (choice == GappsChoice::File) {
        if (!FileExists(file)) return job->Fail("The selected GApps file was not found.");
        out = file;
        job->Done(step, Narrow(file.substr(file.find_last_of(SEP L"/") + 1)));
        return true;
    }
    GappsPackage g;
    std::string err;
    if (!FetchLatestGapps(g, err)) return job->Fail(err);
    std::wstring dir = DownloadDir(ctx.settings) + SEP L"gapps";
    EnsureDir(dir);
    out = dir + SEP + Widen(g.name);
    if (FileSize(out) != g.size || Sha256File(out) != g.sha256) {
        if (!HttpDownload(g.url, out,
                          [&](uint64_t d, uint64_t t) { job->Progress(step, t ? (float)d / t : -1.0f, g.name); },
                          job->cancel, err))
            return job->Fail(err);
        if (Sha256File(out) != g.sha256) {
            DeleteFileW(out.c_str());
            return job->Fail("GApps download is damaged and was deleted.");
        }
    }
    job->Done(step, g.name);
    return true;
}

std::string FileName(const std::wstring& path) { return Narrow(std::filesystem::path(path).filename().wstring()); }

// Restarts to recovery. what names the package in the message when recovery does not answer.
bool RebootToRecovery(JobPtr& job, Context& ctx, DeviceInfo& d, int step, const std::string& what) {
    if (d.mode == Mode::Recovery || d.mode == Mode::Sideload) {
        job->Skip(step, "Already in recovery");
        return true;
    }
    job->Begin(step);
    auto restart = [&](DeviceInfo& p) {
        if (p.mode == Mode::Bootloader || p.mode == Mode::FastbootD) Fastboot(job, ctx, p.serial, {"reboot", "recovery"});
        else AdbReboot(job, ctx, p, "recovery");
    };
    restart(d);
    if (!WaitModeOrAsk(job, ctx, {Mode::Recovery, Mode::Sideload}, 180, d, "Recovery did not answer over USB.", restart))
        return job->Fail("Recovery did not answer over USB. Install " + what + " from recovery manually.");
    job->Done(step);
    return true;
}

// Puts recovery into ADB sideload and sends one ZIP, as progress of the running step. False when recovery did not
// install it; problem is set when the phone did not get into sideload at all.
bool SideloadZip(JobPtr& job, Context& ctx, DeviceInfo& d, const std::wstring& zip, int step, std::string& problem) {
    problem.clear();
    if (d.mode != Mode::Sideload) {
        auto toSideload = [&](DeviceInfo& p) {
            if (p.mode == Mode::Recovery) Adb(job, ctx, p.serial, {"reboot", "sideload"});
        };
        toSideload(d);
        if (!WaitModeOrAsk(job, ctx, {Mode::Sideload}, 120, d, "Recovery did not enter ADB sideload.", toSideload)) {
            problem = "Recovery did not enter ADB sideload.";
            return false;
        }
    }
    job->Hint("If the phone asks to install anyway, tap Yes on the phone.");
    std::string name = FileName(zip);
    job->Log("adb sideload " + name);
    auto r = RunProcess(ctx.tools.adb, {"-s", d.serial, "sideload", Narrow(zip)},
                        [&](const std::string& line) {
                            // adb prints "serving: '<file>'  (~N%)" for every percent; show one line that counts up.
                            auto open = line.find("(~");
                            if (line.rfind("serving:", 0) == 0 && open != std::string::npos) {
                                int pct = atoi(line.c_str() + open + 2);
                                job->LogUpdate("  Sending " + name + "  " + std::to_string(pct) + "%", "  Sending " + name);
                                job->Progress(step, pct / 100.0f, std::to_string(pct) + "%");
                                return;
                            }
                            job->Log("  " + line);
                        });
    Diag("  adb sideload exit code " + std::to_string(r.exitCode));
    job->Hint("");
    return r.exitCode == 0;
}

// Full reboot to recovery, ADB sideload, then start Android unless another ZIP follows.
bool SideloadGapps(JobPtr& job, Context& ctx, DeviceInfo& d, const std::wstring& gapps, int rebootStep, int sideStep, bool startAndroid = true) {
    if (!RebootToRecovery(job, ctx, d, rebootStep, "GApps")) return false;
    job->Begin(sideStep);
    std::string problem;
    if (!SideloadZip(job, ctx, d, gapps, sideStep, problem))
        return job->Fail(problem.empty() ? "GApps installation failed. The phone stays in recovery." : problem);
    job->Done(sideStep, FileName(gapps));
    WaitMode(job, ctx, {Mode::Recovery, Mode::Sideload}, 60, d);
    if (startAndroid) Adb(job, ctx, d.serial, {"reboot"});
    return true;
}

// The additional ZIP of the expert settings, sideloaded with the phone already in recovery. Recovery can refuse a
// ZIP, and the flash before it is finished either way, so a failure is a question to the user and never fails the
// job. False when the phone is left in ADB sideload for the user instead of being started.
bool SideloadExtra(JobPtr& job, Context& ctx, DeviceInfo& d, const std::wstring& zip, int step, std::string& note) {
    std::string name = FileName(zip);
    job->Begin(step, name);
    // Recovery takes a moment to leave ADB sideload after the ZIP before this one. It is entered again for this one.
    if (!WaitMode(job, ctx, {Mode::Recovery}, 30, d)) d = Current(ctx);
    for (;;) {
        std::string problem;
        bool ok = SideloadZip(job, ctx, d, zip, step, problem);
        WaitMode(job, ctx, {Mode::Recovery, Mode::Sideload}, 60, d);  // recovery shows its result, then answers again
        if (ok) {
            job->Done(step, name);
            Adb(job, ctx, d.serial, {"reboot"});
            return true;
        }
        job->Log(name + " was not installed");
        int pick = job->AskChoice(name + " was not installed. " + (problem.empty() ? "" : problem + " ") +
                                      "Everything before it is flashed. Check the ZIP and try again, keep the phone in ADB sideload to install a ZIP "
                                      "yourself, or start Android without it.",
                                  {"Try again", "Stay in sideload", "Start Android"});
        d = Current(ctx);
        if (pick == 0) {
            job->Progress(step, -1.0f, name);
            continue;
        }
        job->FailStep(step, "Not installed");
        if (pick == 1) {
            if (d.mode == Mode::Recovery) {
                Adb(job, ctx, d.serial, {"reboot", "sideload"});
                WaitMode(job, ctx, {Mode::Sideload}, 60, d);
            }
            note = name + " was not installed. The phone waits in ADB sideload for a ZIP from you. Start Android from Restart modes afterwards.";
            return false;
        }
        if (pick == 2) {
            bool inSideload = d.mode == Mode::Sideload;
            Adb(job, ctx, d.serial, {"reboot"});
            note = name + " was not installed. " + (inSideload ? kSideloadCancel : note);
        }
        return pick == 2;
    }
}

// The end of an install: GApps and the additional ZIP from recovery when they are part of it, then Android.
// False when the job failed. note is what the finished job says.
bool StartAndroid(JobPtr& job, Context& ctx, DeviceInfo& d, const std::wstring& gapps, const std::wstring& extra, int sRec, int sSide,
                  int sExtra, int sEnd, std::string& note) {
    if (sSide < 0 && sExtra < 0) {
        job->Begin(sEnd);
        Fastboot(job, ctx, d.serial, {"reboot"});
        job->Done(sEnd);
        return true;
    }
    if (sSide >= 0 ? !SideloadGapps(job, ctx, d, gapps, sRec, sSide, sExtra < 0) : !RebootToRecovery(job, ctx, d, sRec, FileName(extra)))
        return false;
    if (sExtra >= 0 && !SideloadExtra(job, ctx, d, extra, sExtra, note)) job->Skip(sEnd, "Not started");
    else job->Done(sEnd);
    return true;
}

std::string LowerTrim(const std::string& s) { return ToLower(Trim(s)); }

}  // namespace

static bool ImagesReady(JobPtr& job, const Release& rel, const std::vector<std::string>& names, const std::wstring& folder, int step);

bool CheckFastbootInfo(const std::string& text, std::string& error, int& flashCount) {
    flashCount = 0;
    std::set<std::string> allowed(kBootStage.begin(), kBootStage.end());
    allowed.insert(kLogical.begin(), kLogical.end());
    for (auto& raw : SplitLines(text)) {
        std::string line = Trim(raw);
        if (line.empty() || line[0] == '#') continue;
        std::istringstream ss(line);
        std::vector<std::string> w;
        for (std::string t; ss >> t;) w.push_back(t);
        bool ok = false;
        if (w.size() == 2 && w[0] == "version") ok = true;
        else if (w.size() == 1 && w[0] == "update-super") ok = true;
        else if (w.size() == 2 && w[0] == "reboot" && w[1] == "fastboot") ok = true;
        else if (w.size() == 3 && w[0] == "if-wipe" && w[1] == "erase" && (w[2] == "userdata" || w[2] == "metadata")) ok = true;
        else if (w.size() >= 2 && w[0] == "flash") {
            std::string part = w.back();
            bool flagsOk = true;
            for (size_t i = 1; i + 1 < w.size(); i++)
                if (w[i] != "--apply-vbmeta") flagsOk = false;
            ok = flagsOk && allowed.count(part);
            if (ok) flashCount++;
        }
        if (!ok) {
            error = "The package asks for a step this tool does not allow: " + line;
            return false;
        }
    }
    if (flashCount == 0) {
        error = "The package flashes nothing";
        return false;
    }
    return true;
}

std::vector<std::string> LocalImages(const std::wstring& folder) {
    std::vector<std::string> out;
    for (auto* list : {&kBootStage, &kLogical})
        for (auto& p : *list)
            if (FileExists(folder + SEP + Widen(p) + L".img")) out.push_back(p);
    return out;
}

// Downloads or opens the ROM package and checks it. Sets zip and the number of flash commands.
static bool PrepareRom(JobPtr job, Context& ctx, const RomOptions& opt, int sDown, int sVerify, int sJoin, int sCheck, std::wstring& zip,
                       int& flashCount) {
    bool remote = opt.release != nullptr;
    zip = opt.localZip;
    if (remote) {
        const Release& rel = *opt.release;
        std::vector<std::wstring> parts;
        std::wstring dir = DownloadDir(ctx.settings) + SEP + Widen(rel.tag);
        zip = dir + SEP + Widen(rel.manifest.package.name);
        bool haveZip = FileSize(zip) == rel.manifest.package.size;
        if (haveZip) {
            job->Skip(sDown, "Already downloaded");
            job->Skip(sVerify, "Already downloaded");
        } else {
            if (!DownloadParts(job, ctx, rel, sDown, parts)) return false;
            if (!VerifyFiles(job, parts, rel.manifest.parts, sVerify)) return false;
        }
        job->Begin(sJoin);
        if (!haveZip) {
            std::string err;
            if (parts.size() == 1) {
                if (!MoveFileExW(parts[0].c_str(), zip.c_str(), MOVEFILE_REPLACE_EXISTING))
                    return job->Fail("Cannot prepare the package");
            } else {
                if (!JoinVolumes(parts, zip, [&](uint64_t a, uint64_t b) { job->Progress(sJoin, (float)a / b, "Joining parts"); },
                                 job->cancel, err))
                    return job->Fail(err);
                for (auto& p : parts) DeleteFileW(p.c_str());
            }
        }
        std::string h = Sha256File(zip, [&](uint64_t a) {
            job->Progress(sJoin, (float)a / rel.manifest.package.size, "Checking " + rel.manifest.package.name);
        }, &job->cancel);
        if (h != rel.manifest.package.sha256) {
            DeleteFileW(zip.c_str());
            return job->Fail("The package is damaged and was deleted. Start again to download it.");
        }
        job->Done(sJoin, rel.manifest.package.name);
    }

    job->Begin(sCheck);
    std::string info, androidInfo, err;
    flashCount = 0;
    if (!ReadArchiveEntry(zip, "fastboot-info.txt", info, err)) return job->Fail(err);
    if (!CheckFastbootInfo(info, err, flashCount)) return job->Fail(err);
    if (!ReadArchiveEntry(zip, "android-info.txt", androidInfo, err)) return job->Fail(err);
    if (androidInfo.find("require board=nezha") == std::string::npos)
        return job->Fail("This package is not for the Xiaomi 17 Ultra.");
    job->Done(sCheck, std::to_string(flashCount) + " partitions");

    return true;
}

// Runs fastboot update on the active slot without restarting the phone, then checks the slot.
static bool FlashRom(JobPtr job, Context& ctx, DeviceInfo& d, const std::wstring& zip, int flashCount, bool wipe, const std::string& slot,
                     int sFlash) {
    job->Begin(sFlash);
    std::set<std::string> written;
    std::vector<std::string> args;
    if (wipe) args.push_back("-w");
    args.insert(args.end(), {"update", "--skip-reboot", Narrow(zip)});
    for (;;) {
        std::string currentPart;
        // True from "Rebooting into fastboot" until fastboot writes again: a failure in between happened while the
        // phone moved from the bootloader to fastbootd, after the boot images and before any system partition.
        bool atHandoff = false;
        int rc = Fastboot(job, ctx, d.serial, args, [&](const std::string& line) {
            if (StartsWith(line, "Rebooting into fastboot")) {
                atHandoff = true;
                return;
            }
            if (StartsWith(line, "< waiting for")) {
                if (atHandoff) job->Hint(kWaitFastbootd, true);
                return;
            }
            if (line.find("OKAY") != std::string::npos) {
                atHandoff = false;
                job->Hint("");
            }
            auto q1 = line.find('\'');
            auto q2 = q1 == std::string::npos ? q1 : line.find('\'', q1 + 1);
            if (q2 == std::string::npos) return;
            std::string part = line.substr(q1 + 1, q2 - q1 - 1);
            if (StartsWith(line, "Writing")) written.insert(part);
            if (StartsWith(line, "Sending") || StartsWith(line, "Writing")) currentPart = part;
            float p = flashCount ? (float)written.size() / flashCount : -1.0f;
            job->Progress(sFlash, p > 1 ? 1 : p, currentPart);
        });
        job->Hint("");
        if (rc == 0) break;
        if (!atHandoff)
            return job->Fail("Flashing stopped before it finished. The phone was not started. Keep it connected and retry from the start.");
        // Nothing in super was written yet. fastboot update runs the same from the bootloader or from fastbootd,
        // so it can run again once the phone answers. Only a phone found in fastbootd goes on by itself; one that
        // fell back to the bootloader waits for the user, so a phone that never reaches fastbootd cannot loop.
        bool ready = false;
        for (int i = 0; i < 60; i++) {
            d = Current(ctx);
            if (d.mode == Mode::FastbootD) ready = true;
            if (d.mode == Mode::FastbootD || d.mode == Mode::Bootloader) break;
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
        const std::string problem = d.mode == Mode::Bootloader ? "The phone went back to the bootloader instead of fastbootd."
                                                               : "The phone did not come back in fastbootd.";
        while (!ready) {
            if (!job->AskRetry(problem + kNotDetected))
                return job->Fail(problem + " The phone was not started. Keep it connected and retry from the start.");
            job->Log("Looking for the phone again");
            ready = WaitMode(job, ctx, {Mode::FastbootD, Mode::Bootloader}, 30, d);
        }
        job->Log(d.mode == Mode::FastbootD ? "Running fastboot update again" : "Running fastboot update again from the bootloader");
    }
    d = Current(ctx);
    std::string after = FastbootGetvar(ctx.tools, d.serial, "current-slot");
    if (after != slot)
        return job->Fail("The active slot changed during flashing (" + slot + " to " + after + "). The phone was not started. Retry from the start.");
    ClearPendingFlash();
    ForgetInstalledKernel(d.serial);  // the ROM brings its own boot images and vendor_dlkm
    job->Done(sFlash, std::to_string(written.size()) + " partitions written to slot " + slot);

    return true;
}

void RunRomInstall(JobPtr job, Context ctx, RomOptions opt) {
    ActiveGuard guard(ctx.monitor);
    bool remote = opt.release != nullptr;
    int sDown = remote ? job->AddStep("Download") : -1;
    int sVerify = remote ? job->AddStep("Verify download") : -1;
    int sJoin = remote ? job->AddStep("Prepare package") : -1;
    int sCheck = job->AddStep("Check package");
    int sGapps = opt.gapps != GappsChoice::None ? job->AddStep("Get GApps") : -1;
    int sBoot = job->AddStep("Restart to bootloader");
    int sFlash = job->AddStep(opt.cleanInstall ? "Erase data and flash ROM" : "Flash ROM");
    int sRec = sGapps >= 0 || !opt.extraZip.empty() ? job->AddStep("Restart to recovery") : -1;
    int sSide = sGapps >= 0 ? job->AddStep("Install GApps") : -1;
    int sExtra = !opt.extraZip.empty() ? job->AddStep("Install additional ZIP") : -1;
    int sEnd = job->AddStep("Start Android");

    DeviceInfo d;
    if (!RequirePhone(job, ctx, d)) return;
    if (sExtra >= 0 && !FileExists(opt.extraZip)) return (void)job->Fail(kExtraMissing);

    std::wstring zip;
    int flashCount = 0;
    if (!PrepareRom(job, ctx, opt, sDown, sVerify, sJoin, sCheck, zip, flashCount)) return;

    std::wstring gapps;
    if (sGapps >= 0 && !GetGapps(job, ctx, opt.gapps, opt.gappsFile, sGapps, gapps)) return;

    job->SetCancellable(false);
    job->Begin(sBoot);
    if (!RequirePhone(job, ctx, d) || !RebootToBootloader(job, ctx, d) || !BootloaderChecks(job, ctx, d)) return;
    std::string slot = d.slot;
    job->Done(sBoot, "Slot " + slot);

    MarkUnfinished(job, d, "ROM");
    if (!FlashRom(job, ctx, d, zip, flashCount, opt.cleanInstall, slot, sFlash)) return;

    std::string note = opt.cleanInstall ? "The first boot after a clean install takes longer than usual."
                                        : "The first boot after an update can take a little longer than usual.";
    if (!StartAndroid(job, ctx, d, gapps, opt.extraZip, sRec, sSide, sExtra, sEnd, note)) return;
    job->Finish(true, note);
}

void RunImageFlash(JobPtr job, Context ctx, ImageOptions opt) {
    ActiveGuard guard(ctx.monitor);
    bool remote = opt.release != nullptr;
    int sDown = remote ? job->AddStep("Download") : -1;
    int sVerify = remote ? job->AddStep("Verify download") : -1;
    int sUnpack = remote ? job->AddStep("Unpack images") : -1;
    int sBoot = job->AddStep("Restart to bootloader");
    int sFlashB = job->AddStep("Flash boot images");
    int sFastd = job->AddStep("Restart to fastbootd");
    int sFlashL = job->AddStep("Flash system partitions");
    int sGapps = opt.gapps != GappsChoice::None ? job->AddStep("Get GApps") : -1;
    int sRec = sGapps >= 0 || !opt.extraZip.empty() ? job->AddStep("Restart to recovery") : -1;
    int sSide = sGapps >= 0 ? job->AddStep("Install GApps") : -1;
    int sExtra = !opt.extraZip.empty() ? job->AddStep("Install additional ZIP") : -1;
    int sEnd = job->AddStep("Start Android");

    DeviceInfo d;
    if (!RequirePhone(job, ctx, d)) return;
    if (sExtra >= 0 && !FileExists(opt.extraZip)) return (void)job->Fail(kExtraMissing);

    std::string romBuild = d.romBuild;  // read in Android, before the restart to the bootloader
    std::wstring folder = opt.localFolder;
    std::map<std::string, std::string> fileFor;  // partition -> file name
    if (remote) {
        const Release& rel = *opt.release;
        if (!rel.manifest.requiresRom.empty() && d.romBuild.empty())
            return (void)job->Fail("This kernel needs the ROM build " + rel.manifest.requiresRom +
                                   ". Start Android first, so the installed ROM can be checked.");
        if (!rel.manifest.requiresRom.empty() && d.romBuild != rel.manifest.requiresRom)
            return (void)job->Fail("This kernel needs the ROM build " + rel.manifest.requiresRom +
                                   ". Install that ROM first.");
        folder = DownloadDir(ctx.settings) + SEP + Widen(rel.tag) + SEP L"images";
        EnsureDir(folder);
        std::vector<std::string> names;
        for (auto& im : rel.manifest.images) names.push_back(im.file);
        if (ImagesReady(job, rel, names, folder, sUnpack)) {
            job->Skip(sDown, "Already downloaded");
            job->Skip(sVerify, "Already downloaded");
            job->Done(sUnpack, std::to_string(names.size()) + " images from the last download, checked");
        } else {
            if (job->cancel) return (void)job->Fail("Cancelled");
            std::vector<std::wstring> parts;
            if (!DownloadParts(job, ctx, rel, sDown, parts)) return;
            if (!VerifyFiles(job, parts, rel.manifest.parts, sVerify)) return;
            job->Begin(sUnpack);
            std::string err;
            if (!ExtractArchive(parts, names, folder,
                                [&](const std::string& e, uint64_t a, uint64_t b) { job->Progress(sUnpack, b ? (float)a / b : -1, e); },
                                job->cancel, err))
                return (void)job->Fail(err);
            for (auto& im : rel.manifest.images) {
                std::wstring p = folder + SEP + Widen(im.file);
                if (FileSize(p) != im.size || Sha256File(p) != im.sha256)
                    return (void)job->Fail(im.file + " does not match the package list.");
            }
            job->Done(sUnpack, std::to_string(rel.manifest.images.size()) + " images checked");
        }
        for (auto& im : rel.manifest.images) fileFor[im.partition] = im.file;
    } else {
        for (auto& p : LocalImages(folder)) fileFor[p] = p + ".img";
        if (fileFor.empty()) return (void)job->Fail("No flashable images found in the folder.");
    }

    std::vector<std::string> boot, logical;
    for (auto& p : kBootStage)
        if (fileFor.count(p)) boot.push_back(p);
    for (auto& p : kLogical)
        if (fileFor.count(p)) logical.push_back(p);

    std::wstring gapps;
    if (sGapps >= 0 && !GetGapps(job, ctx, opt.gapps, opt.gappsFile, sGapps, gapps)) return;

    job->SetCancellable(false);
    job->Begin(sBoot);
    if (!RequirePhone(job, ctx, d) || !RebootToBootloader(job, ctx, d) || !BootloaderChecks(job, ctx, d)) return;
    std::string slot = d.slot;
    job->Done(sBoot, "Slot " + slot);
    MarkUnfinished(job, d, remote ? "Kernel" : "Images");

    auto flashList = [&](int step, const std::vector<std::string>& list) {
        job->Begin(step);
        for (size_t i = 0; i < list.size(); i++) {
            job->Progress(step, (float)i / list.size(), list[i]);
            if (!FlashOne(job, ctx, d, list[i], folder + SEP + Widen(fileFor[list[i]])))
                return job->Fail("Flashing " + list[i] + " failed. The phone was not started. Keep it connected and retry from the start.");
        }
        job->Done(step, std::to_string(list.size()) + " images");
        return true;
    };

    if (boot.empty()) job->Skip(sFlashB, "None in this package");
    else if (!flashList(sFlashB, boot)) return;

    if (logical.empty()) {
        job->Skip(sFastd, "Not needed");
        job->Skip(sFlashL, "None in this package");
    } else {
        job->Begin(sFastd);
        auto toFastbootd = [&](DeviceInfo& p) {
            if (p.mode == Mode::Bootloader) Fastboot(job, ctx, p.serial, {"reboot", "fastboot"});
        };
        Fastboot(job, ctx, d.serial, {"reboot", "fastboot"});
        if (!WaitModeOrAsk(job, ctx, {Mode::FastbootD}, 120, d, "The phone did not reach fastbootd.", toFastbootd))
            return (void)job->Fail("The phone did not reach fastbootd. It was not started. Retry from the start.");
        if (FastbootGetvar(ctx.tools, d.serial, "product") != kProduct ||
            FastbootGetvar(ctx.tools, d.serial, "current-slot") != slot)
            return (void)job->Fail("Phone or slot check failed in fastbootd. The phone was not started. Retry from the start.");
        job->Done(sFastd);
        if (!flashList(sFlashL, logical)) return;
    }
    ClearPendingFlash();
    if (remote) SaveInstalledKernel({d.serial, opt.release->tag, opt.release->manifest.build, romBuild});
    else ForgetInstalledKernel(d.serial);

    std::string note;
    if (!StartAndroid(job, ctx, d, gapps, opt.extraZip, sRec, sSide, sExtra, sEnd, note)) return;
    job->Finish(true, note);
}

struct FirmwareItem {
    std::string target, file;
};

// Downloads, unpacks and checks the firmware images. Fills the flash plan in the proven order.
// True when every listed image from an earlier run is still in the folder and matches the package list,
// so nothing has to be downloaded or unpacked again.
static bool ImagesReady(JobPtr& job, const Release& rel, const std::vector<std::string>& names, const std::wstring& folder, int step) {
    std::vector<const ManifestImage*> list;
    uint64_t total = 0;
    for (auto& im : rel.manifest.images)
        for (auto& n : names)
            if (n == im.file) {
                list.push_back(&im);
                total += im.size;
            }
    if (list.empty() || list.size() != names.size()) return false;
    for (auto* im : list)
        if (FileSize(folder + SEP + Widen(im->file)) != im->size) return false;
    job->Begin(step);
    uint64_t before = 0;
    for (auto* im : list) {
        std::string h = Sha256File(folder + SEP + Widen(im->file), [&](uint64_t d) {
            job->Progress(step, total ? (float)(before + d) / total : -1, "Checking " + im->file);
        }, &job->cancel);
        if (job->cancel || h != im->sha256) return false;
        before += im->size;
    }
    return true;
}

static bool PrepareFirmware(JobPtr job, Context& ctx, const Release& rel, const FirmwareOptions& opt, int sDown, int sVerify, int sUnpack,
                            std::vector<FirmwareItem>& plan, std::wstring& folder) {
    std::string variant = opt.modem == ModemChoice::Global ? "global" : "cn";
    plan.clear();
    std::vector<std::string> names;
    for (auto& f : kFirmware) {
        std::string p = f.partition;
        if (opt.modemOnly && p != "modemfirmware") continue;
        for (auto& im : rel.manifest.images) {
            bool match = im.partition == p && (p == "modemfirmware" ? im.variant == variant : im.variant.empty());
            if (match) {
                plan.push_back({p + "_ab", im.file});
                names.push_back(im.file);
            }
        }
    }
    folder = DownloadDir(ctx.settings) + SEP + Widen(rel.tag) + SEP L"images";
    EnsureDir(folder);
    if (ImagesReady(job, rel, names, folder, sUnpack)) {
        job->Skip(sDown, "Already downloaded");
        job->Skip(sVerify, "Already downloaded");
        job->Done(sUnpack, std::to_string(plan.size()) + " images from the last download, checked");
        return true;
    }
    if (job->cancel) return job->Fail("Cancelled");
    std::vector<std::wstring> parts;
    if (!DownloadParts(job, ctx, rel, sDown, parts)) return false;
    if (!VerifyFiles(job, parts, rel.manifest.parts, sVerify)) return false;
    job->Begin(sUnpack);
    std::string err;
    if (!ExtractArchive(parts, names, folder,
                        [&](const std::string& e, uint64_t a, uint64_t b) { job->Progress(sUnpack, b ? (float)a / b : -1, e); },
                        job->cancel, err))
        return job->Fail(err);
    for (auto& im : rel.manifest.images) {
        bool used = false;
        for (auto& n : names) used = used || n == im.file;
        if (!used) continue;
        std::wstring p = folder + SEP + Widen(im.file);
        if (FileSize(p) != im.size || Sha256File(p) != im.sha256)
            return job->Fail(im.file + " does not match the package list.");
    }
    job->Done(sUnpack, std::to_string(plan.size()) + " images checked");

    return true;
}

static bool FlashFirmwarePlan(JobPtr job, Context& ctx, DeviceInfo& d, const std::vector<FirmwareItem>& plan, const std::wstring& folder,
                              int sFlash) {
    job->Begin(sFlash);
    for (size_t i = 0; i < plan.size(); i++) {
        job->Progress(sFlash, (float)i / plan.size(), plan[i].target);
        if (!FlashOne(job, ctx, d, plan[i].target, folder + SEP + Widen(plan[i].file)))
            return job->Fail("Flashing " + plan[i].target + " failed. Do not restart the phone. Keep it connected and retry from the start.");
    }
    job->Done(sFlash, std::to_string(plan.size()) + " images");
    return true;
}

void RunFirmwareFlash(JobPtr job, Context ctx, FirmwareOptions opt) {
    ActiveGuard guard(ctx.monitor);
    const Release& rel = *opt.release;
    int sDown = job->AddStep("Download");
    int sVerify = job->AddStep("Verify download");
    int sUnpack = job->AddStep("Unpack images");
    int sBoot = job->AddStep("Restart to bootloader");
    int sCheck = job->AddStep("Check phone");
    int sFlash = job->AddStep(opt.modemOnly ? "Flash modem" : "Flash firmware");

    DeviceInfo d;
    if (!RequirePhone(job, ctx, d)) return;
    std::vector<FirmwareItem> plan;
    std::wstring folder;
    if (!PrepareFirmware(job, ctx, rel, opt, sDown, sVerify, sUnpack, plan, folder)) return;

    job->SetCancellable(false);
    job->Begin(sBoot);
    if (!RequirePhone(job, ctx, d) || !RebootToBootloader(job, ctx, d)) return;
    job->Done(sBoot);

    job->Begin(sCheck);
    if (!BootloaderChecks(job, ctx, d)) return;
    job->Done(sCheck);

    MarkUnfinished(job, d, opt.modemOnly ? "Modem" : "Firmware");
    if (!FlashFirmwarePlan(job, ctx, d, plan, folder, sFlash)) return;
    ClearPendingFlash();
    job->Finish(true, "The phone stays in the bootloader. Install the ROM or restart it from Restart modes.");
}

void RunFirstInstall(JobPtr job, Context ctx, FirstInstallOptions opt) {
    ActiveGuard guard(ctx.monitor);
    const Release& fwRel = *opt.firmware.release;
    int sFwDown = job->AddStep("Download firmware");
    int sFwVerify = job->AddStep("Verify firmware");
    int sFwUnpack = job->AddStep("Unpack firmware");
    int sDown = job->AddStep("Download ROM");
    int sVerify = job->AddStep("Verify ROM");
    int sJoin = job->AddStep("Prepare ROM");
    int sCheck = job->AddStep("Check ROM");
    int sGapps = opt.rom.gapps != GappsChoice::None ? job->AddStep("Get GApps") : -1;
    int sBoot = job->AddStep("Restart to bootloader");
    int sAnti = job->AddStep("Check phone");
    int sFw = job->AddStep("Flash firmware");
    int sFlash = job->AddStep("Erase data and flash ROM");
    int sRec = sGapps >= 0 || !opt.rom.extraZip.empty() ? job->AddStep("Restart to recovery") : -1;
    int sSide = sGapps >= 0 ? job->AddStep("Install GApps") : -1;
    int sExtra = !opt.rom.extraZip.empty() ? job->AddStep("Install additional ZIP") : -1;
    int sEnd = job->AddStep("Start Android");

    DeviceInfo d;
    if (!RequirePhone(job, ctx, d)) return;
    if (sExtra >= 0 && !FileExists(opt.rom.extraZip)) return (void)job->Fail(kExtraMissing);
    std::vector<FirmwareItem> plan;
    std::wstring folder;
    if (!PrepareFirmware(job, ctx, fwRel, opt.firmware, sFwDown, sFwVerify, sFwUnpack, plan, folder)) return;
    std::wstring zip;
    int flashCount = 0;
    if (!PrepareRom(job, ctx, opt.rom, sDown, sVerify, sJoin, sCheck, zip, flashCount)) return;
    std::wstring gapps;
    if (sGapps >= 0 && !GetGapps(job, ctx, opt.rom.gapps, opt.rom.gappsFile, sGapps, gapps)) return;

    job->SetCancellable(false);
    job->Begin(sBoot);
    if (!RequirePhone(job, ctx, d) || !RebootToBootloader(job, ctx, d)) return;
    job->Done(sBoot);
    job->Begin(sAnti);
    if (!BootloaderChecks(job, ctx, d)) return;
    job->Done(sAnti);
    std::string slot = d.slot;

    MarkUnfinished(job, d, "First install");
    if (!FlashFirmwarePlan(job, ctx, d, plan, folder, sFw)) return;
    // The proven firmware script leaves the phone in the bootloader and the ROM is flashed next, without a restart.
    if (!FlashRom(job, ctx, d, zip, flashCount, true, slot, sFlash)) return;

    std::string note = "The first boot after a clean install takes longer than usual.";
    if (!StartAndroid(job, ctx, d, gapps, opt.rom.extraZip, sRec, sSide, sExtra, sEnd, note)) return;
    job->Finish(true, note);
}

void RunBackup(JobPtr job, Context ctx, BackupOptions opt) {
    ActiveGuard guard(ctx.monitor);
    bool root = opt.method == BackupMethod::Root;
    int sAccess = job->AddStep(root ? "Get root access" : "Restart to recovery");
    int sList = job->AddStep("Find partitions");
    int sCopy = job->AddStep("Copy partitions");
    int sCheck = job->AddStep("Verify copies");
    int sBack = root ? -1 : job->AddStep("Start Android");

    DeviceInfo d;
    if (!RequirePhone(job, ctx, d)) return;
    auto shell = [&](const std::string& cmd) {
        std::string full = root ? "su -c '" + cmd + "'" : cmd;
        return AdbShell(ctx.tools, d.serial, full);
    };

    job->Begin(sAccess);
    if (root) {
        if (d.mode != Mode::Android) return (void)job->Fail("Start Android on the phone first.");
        job->Hint("Allow root access for Shell on the phone.");
        if (shell("id").find("uid=0") == std::string::npos)
            return (void)job->Fail("Root access was not granted. Use the Lineage recovery method instead.");
    } else {
        if (d.mode != Mode::Recovery) {
            auto restart = [&](DeviceInfo& p) {
                if (p.mode == Mode::Bootloader || p.mode == Mode::FastbootD) Fastboot(job, ctx, p.serial, {"reboot", "recovery"});
                else AdbReboot(job, ctx, p, "recovery");
            };
            restart(d);
            if (!WaitModeOrAsk(job, ctx, {Mode::Recovery}, 180, d, "Recovery did not answer over USB.", restart))
                return (void)job->Fail("Recovery did not answer over USB.");
        }
        if (AdbShell(ctx.tools, d.serial, "id").find("uid=0") == std::string::npos)
            return (void)job->Fail("Recovery does not give root access over USB.");
    }
    job->Done(sAccess);

    job->Begin(sList);
    std::string slot = Trim(shell("getprop ro.boot.slot_suffix"));
    struct Part {
        std::string name, path;
        uint64_t size = 0;
    };
    std::vector<Part> parts;
    auto add = [&](const std::string& name, const std::string& path) {
        for (auto& p : parts)
            if (p.name == name) return;  // pvmfw is both firmware and a boot image
        parts.push_back({name, path});
    };
    if (opt.deviceData)
        for (auto& p : kDeviceData) add(p, "/dev/block/by-name/" + p);
    if (opt.firmware)
        for (auto& f : kFirmware) add(std::string(f.partition) + slot, "/dev/block/by-name/" + std::string(f.partition) + slot);
    if (opt.bootImages)
        for (auto& p : kBootStage) add(p + slot, "/dev/block/by-name/" + p + slot);
    if (opt.system)
        for (auto& p : kLogical) add(p + slot, "/dev/block/mapper/" + p + slot);
    std::vector<Part> present;
    uint64_t total = 0;
    std::vector<std::string> missing;
    for (auto& p : parts) {
        std::string s = Trim(shell("blockdev --getsize64 " + p.path + " 2>/dev/null"));
        p.size = strtoull(s.c_str(), nullptr, 10);
        if (p.size == 0) {
            missing.push_back(p.name);
            continue;
        }
        total += p.size;
        present.push_back(p);
    }
    if (present.empty()) return (void)job->Fail("No partitions found to back up.");
    ULARGE_INTEGER freeBytes{};
    EnsureDir(opt.folder);
    GetDiskFreeSpaceExW(opt.folder.c_str(), &freeBytes, nullptr, nullptr);
    if (freeBytes.QuadPart < total + (512ull << 20))
        return (void)job->Fail("Not enough free space. Needed " + FormatBytes(total) + ".");
    for (auto& m : missing) job->Log("Not present on " THIS_PHONE ": " + m);
    job->Done(sList, std::to_string(present.size()) + " partitions, " + FormatBytes(total));

    job->Begin(sCopy);
    uint64_t before = 0;
    for (auto& p : present) {
        std::wstring out = opt.folder + SEP + Widen(p.name) + L".img";
        std::string cmd = "dd if=" + p.path + " bs=4194304 2>/dev/null";
        if (root) cmd = "su -c '" + cmd + "'";
        job->Log("Copying " + p.name);
        RunProcess(ctx.tools.adb, {"-s", d.serial, "exec-out", cmd}, nullptr, out, [&](uint64_t n) {
            job->Progress(sCopy, (float)(before + n) / total, p.name + ", " + FormatBytes(before + n) + " of " + FormatBytes(total));
        });
        if (FileSize(out) != p.size) return (void)job->Fail("Copy of " + p.name + " is incomplete.");
        before += p.size;
    }
    job->Done(sCopy, FormatBytes(total));

    job->Begin(sCheck);
    std::ofstream sums(std::filesystem::path(opt.folder + SEP L"SHA256SUMS.txt"));
    for (size_t i = 0; i < present.size(); i++) {
        auto& p = present[i];
        job->Progress(sCheck, (float)i / present.size(), p.name);
        std::string remote = Trim(shell("sha256sum " + p.path)).substr(0, 64);
        std::string local = Sha256File(opt.folder + SEP + Widen(p.name) + L".img");
        if (remote != local) return (void)job->Fail("The copy of " + p.name + " does not match the phone.");
        sums << local << "  " << p.name << ".img\n";
    }
    job->Done(sCheck, "All copies match the phone");

    if (sBack >= 0) {
        job->Begin(sBack);
        Adb(job, ctx, d.serial, {"reboot"});
        job->Done(sBack);
    }
    job->Finish(true, "Saved to " + Narrow(opt.folder));
}

void RunReboot(JobPtr job, Context ctx, Mode target) {
    ActiveGuard guard(ctx.monitor);
    int s = job->AddStep(std::string("Restart to ") + ModeName(target));
    DeviceInfo d;
    if (!RequirePhone(job, ctx, d)) return;
    PendingFlash pending;
    if (target == Mode::Android && LoadPendingFlash(pending) && pending.serial == d.serial)
        return (void)job->Fail("The last " + pending.what + " flash on " THIS_PHONE " did not finish. Retry it before starting Android.");
    job->Begin(s);
    if (target == Mode::Sideload && d.mode == Mode::Sideload) {  // recovery has no restart into sideload from sideload
        job->Done(s, std::string("Already in ") + ModeName(target));
        return (void)job->Finish(true);
    }
    bool fromSideload = d.mode == Mode::Sideload;
    bool fb = d.mode == Mode::Bootloader || d.mode == Mode::FastbootD;
    std::vector<std::string> args = {"reboot"};
    switch (target) {
        case Mode::Recovery: args.push_back("recovery"); break;
        case Mode::Bootloader: args.push_back("bootloader"); break;
        case Mode::FastbootD: args.push_back("fastboot"); break;
        case Mode::Sideload:
            if (fb) return (void)job->Fail("Restart to recovery first.");
            args.push_back("sideload");
            break;
        default: break;
    }
    int rc = fb ? Fastboot(job, ctx, d.serial, args) : AdbReboot(job, ctx, d, args.size() > 1 ? args[1] : "");
    if (rc != 0) return (void)job->Fail("The phone did not accept the command.");
    if (target != Mode::Android && target != Mode::None) {
        std::string problem = "The phone did not reach " + std::string(ModeName(target)) + ".";
        if (!WaitModeOrAsk(job, ctx, {target}, 120, d, problem)) return (void)job->Fail(problem);
    }
    job->Done(s);
    // Android is not waited for, so the sideload hint would be gone before it could be read.
    job->Finish(true, fromSideload && target == Mode::Android ? kSideloadCancel : "");
}

void RunGappsOnly(JobPtr job, Context ctx, GappsOptions opt) {
    ActiveGuard guard(ctx.monitor);
    int sGapps = job->AddStep("Get GApps");
    int sRec = job->AddStep("Restart to recovery");
    int sSide = job->AddStep("Install GApps");
    int sEnd = job->AddStep("Start Android");

    DeviceInfo d;
    if (!RequirePhone(job, ctx, d)) return;
    PendingFlash pending;
    if (LoadPendingFlash(pending) && pending.serial == d.serial)
        return (void)job->Fail("The last " + pending.what + " flash on " THIS_PHONE " did not finish. Retry it first.");
    std::wstring gapps;
    if (!GetGapps(job, ctx, opt.gapps, opt.gappsFile, sGapps, gapps)) return;
    job->SetCancellable(false);
    if (!SideloadGapps(job, ctx, d, gapps, sRec, sSide)) return;
    job->Done(sEnd);
    job->Finish(true);
}
