#include "app.h"

#include "diag.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <functional>
#include <mutex>
#include <thread>

#include "dialogs.h"
#include "flows.h"
#include "host.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "partitions.h"
#include "platform_tools.h"
#include "proc.h"
#include "ui_kit.h"
#include "util.h"
#include "version.h"
#ifdef __ANDROID__
#include "mobile.h"
#endif

using namespace ui;

namespace app {
namespace {

enum class Page { Home, Install, Firmware, Backup, Device, Settings };
enum class Confirm { None, ToolUpdate, UpdateNotice, StopJob, Changelog, BetaWarning, ClearDownloads, Reboot, EraseData, StartGapps, StartFirst, StartRom, StartKernel, StartLocal, StartFirmware, StartBackup };

HWND g_hwnd = nullptr;
Page g_page = Page::Home;
bool g_closeConfirmed = false;  // the user chose to stop the running job and close
Settings g_settings;
DeviceMonitor g_monitor;
PlatformTools g_tools;
std::atomic<bool> g_toolsReady{false};
std::atomic<bool> g_quit{false};
std::mutex g_mu;
std::string g_toolsStatus = "Preparing platform tools", g_toolsError;
std::vector<Release> g_releases;
Release g_logRelease;  // shown in the changelog dialog
uint64_t g_downloadsSize = 0;  // release downloads on disk, measured when Settings opens
double g_downloadsMeasured = -100;
std::string g_clearError;
std::atomic<bool> g_fetching{false};
std::string g_fetchError;
std::string g_lastChecked;
std::thread g_pollThread;
std::mutex g_toolsMu;                 // held while the phone is polled with adb, and while the tools are replaced
ToolRelease g_toolUpdate;           // newer flasher release found at start, empty when none
ToolsRelease g_toolsLatest;         // newest stable platform tools from Google, empty until checked
std::atomic<bool> g_toolsChecking{false}, g_toolsUpdating{false};
std::string g_toolsCheckError, g_toolsUpdateError;

JobPtr g_job;
std::function<void()> g_retry;
PendingFlash g_pending;
bool g_hasPending = false;

// Install page
int g_installTab = 0, g_romSel = 0, g_kernelSel = 0, g_localKind = 0;
std::wstring g_localPath;
bool g_clean = false;
int g_installMode = -1;  // -1 follows the phone, 0 update, 1 first install
std::string g_osSerial, g_os;  // last OS read from the phone; kept while it is in the bootloader, fastbootd or sideload
int g_firstFwSel = 0;
bool g_gappsOn = true;   // install GApps with this run; the package comes from Settings
bool g_gappsTouched = false;
// Firmware page
int g_fwSel = 0, g_modem = 0;  // 0 Chinese, 1 Global
bool g_modemManual = false;     // picked by hand; otherwise it follows the device type
std::string g_hwc;              // last device type read from the phone, kept while it is in fastboot
bool g_modemOnly = false;
// Backup page
int g_backupMethod = 0;
bool g_backupMethodTouched = false;
bool g_userScaleChanged = false;
bool g_rail = false;  // narrow window: the sidebar shows icons only  // applied after the frame, so one frame is never drawn at two scales
bool g_bData = true, g_bFirmware = true, g_bBoot = false, g_bSystem = false;
// Dialog
Confirm g_confirm = Confirm::None;
bool g_closeDialog = false;  // close the open dialog on the next frame
Confirm g_betaNext = Confirm::None;  // the confirmation that follows the beta warning
std::string g_betaAccepted;          // tag of the beta whose warning was accepted for the open dialog
char g_eraseBuf[16];
Mode g_rebootTarget = Mode::None;
std::string g_rebootTitle;
// Update notice
NoticeState g_notice;                   // what earlier starts showed and read from the phone, kept on disk
int g_releaseRound = 0;                 // counts the release lists received
std::string g_noticeKey;                // the release list and phone the notice was last worked out for
std::vector<std::string> g_noticeTags;  // the releases the open notice names
// Expert settings
bool g_extraOn = true;                  // sideload the additional ZIP with this run
std::atomic<bool> g_importing{false};
std::string g_importError;

const char* kLogsButton = kMobile ? "Share log" : "Open logs folder";

void OpenLogs() {
#ifdef __ANDROID__
    mobile::ShareLog(DiagFile());
#else
    OpenFolder(DiagFolder());
#endif
}

const char* kLocalTab = kMobile ? "Local files" : "From " THIS_PC;

const char* kBetaWarning =
    "This is a beta release for testing. Flash it at your own risk. I take no responsibility if your device is bricked, broken or loses data. "
    "You have been warned.";

// Stable releases of a kind.
std::vector<const Release*> ReleasesOf(ReleaseKind k) {
    std::vector<const Release*> out;
    for (auto& r : g_releases)
        if (r.kind == k && !r.beta) out.push_back(&r);
    return out;
}

// What the Install page offers: the stable releases, then the betas.
std::vector<const Release*> InstallList(ReleaseKind k) {
    std::vector<const Release*> out = ReleasesOf(k);
    for (auto& r : g_releases)
        if (r.kind == k && r.beta) out.push_back(&r);
    return out;
}

// The newest beta of a kind, when it is newer than every stable release of it.
const Release* NewBeta(ReleaseKind k) {
    const Release* newest = nullptr;
    for (auto& r : g_releases)
        if (r.kind == k && r.manifest.valid && (!newest || r.publishedAt > newest->publishedAt)) newest = &r;
    return newest && newest->beta ? newest : nullptr;
}

// Release title as shown. ROM releases are titled "LOS 24 ..."; the app spells out LineageOS.
// True when this tool installed the kernel release on the phone and nothing replaced it since:
// same kernel version running and the same ROM build. Read from disk at most once a second.
bool KernelInstalled(const Release& r, const DeviceInfo& d) {
    static InstalledKernel rec;
    static bool have = false;
    static std::string serial;
    static auto last = std::chrono::steady_clock::time_point{};
    auto now = std::chrono::steady_clock::now();
    if (d.serial != serial || now - last > std::chrono::seconds(1)) {
        serial = d.serial;
        last = now;
        have = LoadInstalledKernel(d.serial, rec);
    }
    return have && !d.kernel.empty() && rec.tag == r.tag && rec.uname == d.kernel && rec.romBuild == d.romBuild;
}

// Only claim what can be known. Without a record of the install, the same kernel version may or may not
// carry the release's modules, so it is not called an update. Neither is a kernel older than the ROM,
// which brings its own.
bool KernelUpdate(const Release& r, const DeviceInfo& d) {
    std::string date = r.manifest.version;  // 2026-12-18
    date.erase(std::remove(date.begin(), date.end(), '-'), date.end());
    return !KernelInstalled(r, d) && !d.kernel.empty() && r.manifest.build != d.kernel && date >= d.romBuild.substr(0, 8) &&
           (r.manifest.requiresRom.empty() || r.manifest.requiresRom == d.romBuild);
}

// Root methods patch boot, init_boot or vendor_boot; flashing any of them removes root, whatever the method.
const char* kKofiUrl = "https://ko-fi.com/johnthefarmer";
const char* kRootLost = "Root is removed. This replaces the boot images root is installed in. Root again afterward with the method you used.";

bool ReplacesBootImages(const Release& r) {
    for (auto& im : r.manifest.images)
        if (im.partition == "boot" || im.partition == "init_boot" || im.partition == "vendor_boot" || im.partition == "vendor_kernel_boot")
            return true;
    return false;
}

std::string ReleaseLabel(const Release& r) {
    std::string label = r.title.empty() ? r.tag : r.title;
    if (label.rfind("LOS ", 0) == 0) label = "LineageOS " + label.substr(4);
    return label;
}

uint64_t ReleaseSize(const Release& r) {
    uint64_t size = 0;
    for (auto& p : r.manifest.parts) size += p.size;
    return size;
}

// force: ask GitHub even when the list was checked a few minutes ago.
void FetchReleases(bool force) {
    if (g_fetching.exchange(true)) return;
    std::thread([force] {
        std::vector<Release> rel;
        std::string err;
        bool ok = ::FetchReleases(rel, err, force ? 0 : 600);
        std::lock_guard<std::mutex> l(g_mu);
        if (ok) {
            g_releases = std::move(rel);
            g_releaseRound++;
        }
        g_fetchError = ok ? "" : err;
        if (ok) {
            std::string list;
            for (auto& r : g_releases) list += " " + r.tag + (r.beta ? "(beta)" : "") + (r.manifest.valid ? "" : "(invalid: " + r.manifest.error + ")");
            Diag("Releases checked:" + (list.empty() ? std::string(" none") : list));
        } else {
            Diag("Release check failed: " + err);
        }
        time_t t = time(nullptr);
        tm lt;
        localtime_s(&lt, &t);
        char buf[32];
        strftime(buf, sizeof(buf), "%H:%M", &lt);
        g_lastChecked = buf;
        g_fetching = false;
    }).detach();
}

Context MakeContext() {
    Context c;
    c.tools = g_tools;
    c.settings = g_settings;
    c.monitor = &g_monitor;
    return c;
}

// force: ask Google even when the answer from the last day is still kept.
void CheckToolsUpdate(bool force) {
    if (g_toolsChecking.exchange(true)) return;
    std::thread([force] {
        ToolsRelease r;
        std::string err;
        bool ok = LatestPlatformTools(r, err, force ? 0 : 24 * 3600);
        {
            std::lock_guard<std::mutex> l(g_mu);
            if (ok) g_toolsLatest = r;
            g_toolsCheckError = ok ? "" : err;
        }
        Diag(ok ? "Platform tools: newest stable release is " + r.version : "Platform tools check failed: " + err);
        g_toolsChecking = false;
    }).detach();
}

// Replaces adb and fastboot with the newest stable release. Polling waits, and the adb server is stopped first.
void StartToolsUpdate() {
    if (g_toolsUpdating.exchange(true)) return;
    ToolsRelease r;
    {
        std::lock_guard<std::mutex> l(g_mu);
        r = g_toolsLatest;
        g_toolsUpdateError.clear();
    }
    Diag("User started platform tools update to " + r.version);
    std::thread([r] {
        std::lock_guard<std::mutex> tl(g_toolsMu);
        g_toolsReady = false;
        RunProcess(g_tools.adb, {"kill-server"});
        PlatformTools t;
        std::string err;
        bool ok = UpdatePlatformTools(r, t, [](const std::string& s) {
            std::lock_guard<std::mutex> l(g_mu);
            g_toolsStatus = s;
        }, err);
        {
            std::lock_guard<std::mutex> l(g_mu);
            if (ok) g_tools = t;
            else g_toolsUpdateError = err;
        }
        if (ok) g_monitor.SetTools(t);
        Diag(ok ? "Platform tools updated to " + t.version : "Platform tools update failed: " + err);
        g_toolsReady = true;
        g_toolsUpdating = false;
    }).detach();
}

bool ToolsUpdateAvailable() { return g_toolsReady && NewerVersion(g_toolsLatest.version, g_tools.version); }

template <typename Fn>
void StartJob(const std::string& title, Fn fn, bool retryable) {
    auto launch = [title, fn]() {
        g_job = std::make_shared<Job>(title);
        JobPtr job = g_job;
        Context ctx = MakeContext();
        std::thread([job, ctx, fn]() {
            fn(job, ctx);
            if (!job->Snapshot().finished) job->Finish(true);
        }).detach();
#ifdef __ANDROID__
        mobile::JobStarted();
#endif
    };
    g_retry = retryable ? std::function<void()>(launch) : nullptr;
    launch();
}

// ---------- shared pieces ----------

bool PhoneReady(const DeviceInfo& d) { return d.mode != Mode::None && d.mode != Mode::Unauthorized; }

std::string Upper(std::string s) {
    for (auto& c : s) c = (char)toupper((unsigned char)c);
    return s;
}

// The hardware variant from ro.boot.hwc, set at the factory. Not something the ROM decides.
// The installed ROM by name: "LineageOS 24.0  ·  2026-12-16" from "24.0-20261216-UNOFFICIAL-nezha", or "HyperOS OS3.0...".
// A later build of the same date ends in V2, V3 and so on.
std::string RomName(const DeviceInfo& d) {
    if (d.os == "hyperos") return d.hyperosVersion.empty() ? "HyperOS" : "HyperOS " + d.hyperosVersion;
    if (d.os != "lineage") return "";
    size_t dash = d.romVersion.find('-');
    std::string version = d.romVersion.substr(0, dash);
    if (version.empty()) return "LineageOS";
    std::string name = "LineageOS " + version;
    std::string build = RomBuildOf(d.romVersion);  // 20261216, or 20261216-V2 for a later build of that date
    if (build.empty()) return name;
    name += "  \xc2\xb7  " + build.substr(0, 4) + "-" + build.substr(4, 2) + "-" + build.substr(6, 2);
    if (build.size() > 9) name += " " + build.substr(9);
    return name;
}

std::string DeviceType(const std::string& hwc) {
    std::string u = Upper(hwc);
    if (u.empty()) return "";
    if (u == "CN") return "Chinese (CN)";
    if (u == "GL" || u == "GLOBAL") return "Global (" + hwc + ")";
    return hwc;
}

// GApps package chosen in Settings.
bool GappsFromFile() { return g_settings.gappsSource == 1; }

std::string GappsSourceName() {
    if (!GappsFromFile()) return "MindTheGapps, latest";
    if (g_settings.gappsFile.empty()) return "Your GApps ZIP";
    std::string f = g_settings.gappsFile;
    return f.substr(f.find_last_of("\\/") + 1);
}

bool GappsSourceReady() { return !GappsFromFile() || !g_settings.gappsFile.empty(); }

GappsChoice CurrentGapps(bool on) { return !on ? GappsChoice::None : GappsFromFile() ? GappsChoice::File : GappsChoice::Latest; }

// The additional ZIP of the expert settings is part of this run. Every install can have it, GApps alone cannot.
bool ExtraZipUsed() { return g_settings.expert && !g_settings.extraZip.empty() && g_extraOn && g_installTab != 3; }

// Copies the chosen ZIP into the tool's own folder, on a worker thread: a large file would freeze the window.
void ImportExtraZip(const std::wstring& source) {
    if (source.empty() || g_importing.exchange(true)) return;
    std::thread([source] {
        std::string name, err;
        bool ok = StoreExtraZip(source, name, err);
        std::lock_guard<std::mutex> l(g_mu);
        if (ok) {
            g_settings.extraZip = name;
            SaveSettings(g_settings);
        }
        Diag(ok ? "Additional ZIP imported: " + name : "Additional ZIP not imported: " + err);
        g_importError = ok ? "" : err;
        g_importing = false;
    }).detach();
}

// Main and side column of a page. In a narrow window the side column goes below the main one.
struct Columns {
    float left, right;
    bool stacked;
};

Columns TwoColumns() {
    float total = ImGui::GetContentRegionAvail().x;
    if (total < S(660)) return {total, total, true};
    float right = ImClamp(total * 0.36f, S(290), S(340));
    return {total - right - S(20), right, false};
}

// Moves to the top of the side column, or below the main column when stacked.
void SideColumn(const Columns& c, ImVec2 top) {
    if (c.stacked) Gap(14);
    else ImGui::SetCursorScreenPos(ImVec2(top.x + c.left + S(20), top.y));
}

// Two choice cards side by side, or one above the other when they would get too narrow.
bool PairStacked() { return AvailW() < S(440); }
float PairWidth(bool stacked) { return stacked ? AvailW() : (AvailW() - S(10)) / 2; }
void PairNext(bool stacked) {
    if (stacked) Gap(8);
    else ImGui::SameLine(0, S(10));
}

// Page title with an action at the right of its first line, or below the title when there is no room.
template <typename Fn>
void HeaderWithAction(const std::string& title, const std::string& sub, float actionWidth, Fn action) {
    ImVec2 top = ImGui::GetCursorScreenPos();
    float full = ImGui::GetContentRegionAvail().x;
    ImGui::PushFont(g_fonts.semibold, 22);
    float titleW = ImGui::CalcTextSize(title.c_str()).x;
    ImGui::PopFont();
    ImGui::PushFont(g_fonts.regular, 13.5f);
    float subW = ImGui::CalcTextSize(sub.c_str()).x;
    ImGui::PopFont();
    if (ImMax(titleW, subW) + S(24) + actionWidth > full) {
        PageHeader(title, sub);
        action();
        Gap(14);
        return;
    }
    PageHeader(title, sub);
    ImVec2 after = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(top.x + full - actionWidth, top.y + S(2)));
    action();
    ImGui::SetCursorScreenPos(after);
}

void Changelog(const Release* r, int maxLines = 0) {
    if (!r) return;
    int shown = 0;
    for (auto& raw : SplitLines(r->body)) {
        std::string line = Trim(raw);
        if (line.empty()) continue;
        if (r->beta && StartsWith(line, ">")) continue;  // the warning on GitHub; the tool shows its own below
        if (maxLines && shown >= maxLines) break;
        bool bullet = StartsWith(line, "- ") || StartsWith(line, "* ");
        if (!bullet) {
            // Plain lines are section names like Added or Fixed. A line already in the title, like the build date, is skipped.
            if (StartsWith(line, "#")) line = Trim(line.substr(line.find_first_not_of('#')));
            if (maxLines || line == r->published || ReleaseLabel(*r).find(line) != std::string::npos) continue;
            Gap(6);
            Text(line, col::text, g_fonts.semibold, 13);
        } else {
            line = line.substr(2);
            ImVec2 p = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(p.x + S(3), p.y + S(9)), S(2), col::accentText);
            ImGui::SetCursorScreenPos(ImVec2(p.x + S(14), p.y));
            TextWrapped(line, col::text2, 13);
            shown++;
        }
    }
    if (shown == 0) Text("No release notes.", col::text3, nullptr, 13);
    if (r->beta) {
        Gap(8);
        Banner(icon::warning, kBetaWarning, Tone::Danger);
    }
}

#ifdef __ANDROID__
// The phone is on the USB port, but Android has not given the app access to it yet.
bool UsbAccessBanner() {
    if (!mobile::NeedsUsbAccess()) return false;
    Banner(icon::usb, "A phone is connected. Tick Always open and tap OK when Android asks.", Tone::Warn);
    Gap(8);
    if (Button("Allow USB access", Btn::Primary)) mobile::AskUsbAccess();
    return true;
}
#endif

void PhoneHint(const DeviceInfo& d) {
#ifdef __ANDROID__
    if (d.mode == Mode::None && UsbAccessBanner()) return;
#endif
    if (d.mode == Mode::None) Banner(icon::usb, "Connect the phone with a USB cable. In Android, turn on USB debugging.", Tone::Neutral);
    else if (d.mode == Mode::Unauthorized) Banner(icon::warning, "Allow USB debugging on the phone.", Tone::Warn);
}

// Clickable list row with an icon box, a title, a subline, a pill and a chevron.
bool LinkRow(const char* id, const char* glyph, const std::string& title, const std::string& sub, const std::string& pill, Tone tone,
             float height = 56) {
    float w = AvailW(), h = S(height);
    ImVec2 p = ImGui::GetCursorScreenPos();
    bool pressed = ImGui::InvisibleButton(id, ImVec2(w, h));
    bool hovered = ImGui::IsItemHovered();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (hovered) dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col::raised, S(9));
    ImVec2 b(p.x + S(10), p.y + (h - S(34)) / 2);
    dl->AddRectFilled(b, ImVec2(b.x + S(34), b.y + S(34)), hovered ? col::selected : col::raised, S(8));
    IconAt(dl, ImVec2(b.x + S(17), b.y + S(17)), glyph, 15, col::text2);
    float x = b.x + S(46);
    float textW = p.x + w - S(36) - (pill.empty() ? 0 : PillWidth(pill) + S(10)) - x;
    ImGui::PushFont(g_fonts.medium, 13.5f);
    dl->AddText(ImVec2(x, TextTopFor(p.y + h / 2 - S(9))), col::text, Ellipsize(title, textW).c_str());
    ImGui::PopFont();
    ImGui::PushFont(g_fonts.regular, 12.5f);
    dl->AddText(ImVec2(x, TextTopFor(p.y + h / 2 + S(10))), col::text3, Ellipsize(sub, textW).c_str());
    ImGui::PopFont();
    IconAt(dl, ImVec2(p.x + w - S(18), p.y + h / 2), icon::chevron, 11, col::text3);
    if (!pill.empty()) {
        ImGui::SetCursorScreenPos(ImVec2(p.x + w - S(36) - PillWidth(pill), p.y + h / 2 - S(10.5f)));
        Pill(pill, tone);
    }
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + h));
    ImGui::Dummy(ImVec2(w, 0));
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return pressed;
}

void PendingBanner() {
    if (!g_hasPending) return;
    Banner(icon::warning,
           "The last " + g_pending.what + " flash did not finish (started " + g_pending.date +
               "). Do not start Android on " THIS_PHONE ". Flash it again from the start.",
           Tone::Danger);
    if (g_retry) {
        Gap(2);
        if (Button("Retry from the start", Btn::Primary)) g_retry();
    }
    Gap(6);
}

// ---------- sidebar ----------

void PhoneCard(const DeviceInfo& d) {
    float w = ImGui::GetContentRegionAvail().x;
    bool connected = d.mode != Mode::None;
    BeginCard("phonecard", w, 12, connected ? col::card : col::side, connected ? col::line : col::border, 12);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    dl->AddRectFilled(p, ImVec2(p.x + S(34), p.y + S(34)), connected ? col::raised : col::card, S(8));
    IconAt(dl, ImVec2(p.x + S(17), p.y + S(17)), connected ? icon::phone : icon::usb, 16, connected ? col::text2 : col::text3);
    ImGui::SetCursorScreenPos(ImVec2(p.x + S(44), p.y + S(1)));
    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(2)));
    if (connected) {
        Text("Xiaomi 17 Ultra", col::text, g_fonts.semibold, 13);
        Text(d.serial.empty() ? std::string("nezha") : "nezha  \xc2\xb7  " + d.serial, col::text3, g_fonts.mono, 11.5f);
    } else {
        Text("No phone connected", col::text2, g_fonts.semibold, 13);
        Text("Waiting for USB", col::text3, nullptr, 11.5f);
    }
    ImGui::PopStyleVar();
    ImGui::EndGroup();
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + S(34)));
    ImGui::Dummy(ImVec2(0, 0));
    if (connected) {
        Gap(2);
        std::vector<std::pair<std::string, Tone>> pills;
        if (d.mode == Mode::Unauthorized) pills.push_back({"Allow USB debugging", Tone::Warn});
        else pills.push_back({ModeName(d.mode), Tone::Accent});
        if (!d.slot.empty()) pills.push_back({"Slot " + Upper(d.slot), Tone::Neutral});
        if (d.unlocked == "yes") pills.push_back({"Unlocked", Tone::Neutral});
        if (d.unlocked == "no") pills.push_back({"Locked", Tone::Warn});
        float x0 = ImGui::GetCursorScreenPos().x, avail = AvailW(), x = 0;
        for (size_t i = 0; i < pills.size(); i++) {
            float pw = PillWidth(pills[i].first);
            if (i > 0) {
                if (x + S(6) + pw <= avail) {
                    ImGui::SameLine(0, S(6));
                    x += S(6);
                } else {
                    x = 0;
                }
            }
            (void)x0;
            Pill(pills[i].first, pills[i].second);
            x += pw;
        }
        if (d.serials.size() > 1) TextWrapped(std::to_string(d.serials.size()) + " phones connected. Choose one in Restart modes.", col::warn, 11.5f);
        if (d.otherModel) TextWrapped("Other phones are ignored.", col::text3, 11.5f);
    }
    EndCard();
}

// The phone in the collapsed sidebar: an icon with a status dot, details in a tooltip.
void PhoneRail(const DeviceInfo& d) {
    float w = ImGui::GetContentRegionAvail().x;
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("phonerail", ImVec2(w, S(44)));
    bool connected = d.mode != Mode::None;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 b(p.x + (w - S(40)) / 2, p.y + S(2));
    dl->AddRectFilled(b, ImVec2(b.x + S(40), b.y + S(40)), connected ? col::raised : col::card, S(10));
    dl->AddRect(b, ImVec2(b.x + S(40), b.y + S(40)), col::line, S(10));
    IconAt(dl, ImVec2(b.x + S(20), b.y + S(20)), connected ? icon::phone : icon::usb, 16, connected ? col::text2 : col::text3);
    ImU32 dot = !connected ? col::text3 : d.mode == Mode::Unauthorized ? col::warn : col::accent;
    dl->AddCircleFilled(ImVec2(b.x + S(36), b.y + S(4)), S(5), col::side);
    dl->AddCircleFilled(ImVec2(b.x + S(36), b.y + S(4)), S(3.5f), dot);
    if (ImGui::IsItemHovered()) {
        std::string tip = !connected ? "No phone connected" : d.mode == Mode::Unauthorized ? "Allow USB debugging on the phone"
                                                                                           : "Xiaomi 17 Ultra  \xc2\xb7  " + d.serial + "\n" + ModeName(d.mode);
        if (connected && !d.slot.empty()) tip += "  \xc2\xb7  Slot " + Upper(d.slot);
        if (d.unlocked == "yes") tip += "  \xc2\xb7  Unlocked";
        if (d.unlocked == "no") tip += "  \xc2\xb7  Locked";
        ImGui::SetTooltip("%s", tip.c_str());
    }
}

void Sidebar(const DeviceInfo& d, bool romNew) {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    float sw = g_rail ? S(68) : S(248);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, col::side);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(12), S(18)));
    ImGui::BeginChild("side", ImVec2(sw, vp->Size.y), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 wp = ImGui::GetWindowPos();
    dl->AddLine(ImVec2(wp.x + sw - 1, wp.y), ImVec2(wp.x + sw - 1, wp.y + vp->Size.y), col::divider);

    // Brand
    ImVec2 p = ImGui::GetCursorScreenPos();
    p.x += g_rail ? (ImGui::GetContentRegionAvail().x - S(32)) / 2 : S(6);
    dl->AddRectFilled(p, ImVec2(p.x + S(32), p.y + S(32)), col::accent, S(9));
    // The slanted bolt looks off-center when its box is centered; nudge it toward its visual center.
    IconAt(dl, ImVec2(p.x + S(16.6f), p.y + S(16.6f)), icon::bolt, 16, col::onAccent);
    if (!g_rail) {
        ImGui::SetCursorScreenPos(ImVec2(p.x + S(42), p.y - S(1)));
        ImGui::BeginGroup();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(1)));
        Text("Xiaomi 17 Ultra Flasher", col::text, g_fonts.semibold, 13.5f);
        Text(std::string("LineageOS  \xc2\xb7  v") + kAppVersion, col::text3, nullptr, 11.5f);
        ImGui::PopStyleVar();
        ImGui::EndGroup();
    }
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetWindowPos().x + S(12), p.y + S(32)));
    ImGui::Dummy(ImVec2(0, 0));
    Gap(18);

    if (g_rail) PhoneRail(d);
    else PhoneCard(d);
    Gap(12);

    bool busy = g_job && g_job->Snapshot().running;
    auto nav = [&](const char* glyph, const char* label, Page page, const char* badge = nullptr) {
        if (NavItem(glyph, label, g_page == page && !g_job, badge, !busy)) {
            g_page = page;
            g_job.reset();
        }
    };
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(2)));
    // Section labels, or a short divider in the collapsed sidebar.
    auto section = [&](const char* label) {
        if (!g_rail) {
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + S(10));
            SectionLabel(label);
            Gap(4);
            return;
        }
        ImVec2 q = ImGui::GetCursorScreenPos();
        float w = ImGui::GetContentRegionAvail().x;
        dl->AddLine(ImVec2(q.x + S(10), q.y + S(6)), ImVec2(q.x + w - S(10), q.y + S(6)), col::divider);
        ImGui::Dummy(ImVec2(w, S(12)));
    };
    section("FLASH");
    nav(icon::home, "Overview", Page::Home);
    nav(icon::download, "Install", Page::Install, romNew ? "Update" : nullptr);
    nav(icon::chip, "Firmware", Page::Firmware);
    Gap(12);
    section("DEVICE");
    nav(icon::power, "Restart modes", Page::Device);
    nav(icon::save, "Backup", Page::Backup);

    // Bottom: Ko-fi link, settings and platform tools
    float bottom = ImGui::GetWindowHeight() - S(18) - 2 * (S(36) + S(2)) - S(40);
    if (ImGui::GetCursorPosY() < bottom) ImGui::SetCursorPosY(bottom);
    if (NavItem(icon::heart, "Support on Ko-fi", false)) OpenUrl(kKofiUrl);
    nav(icon::settings, "Settings", Page::Settings);
    ImGui::PopStyleVar();
    Gap(8);
    ImVec2 f = ImGui::GetCursorScreenPos();
    float fw = ImGui::GetContentRegionAvail().x;
    dl->AddLine(f, ImVec2(f.x + fw, f.y), col::divider);
    bool ready = g_toolsReady;
    bool toolsNewer = ToolsUpdateAvailable();
    std::string status = ready ? "platform-tools " + g_tools.version + (toolsNewer ? ", update" : "") : g_toolsStatus;
    ImU32 dot = ready ? col::accent : g_toolsError.empty() ? col::text3 : col::danger;
    if (g_rail) {
        dl->AddCircleFilled(ImVec2(f.x + fw / 2, f.y + S(20)), S(3.5f), dot);
        ImGui::Dummy(ImVec2(fw, S(30)));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", status.c_str());
    } else {
        dl->AddCircleFilled(ImVec2(f.x + S(13), f.y + S(20)), S(3), dot);
        ImGui::PushFont(ready ? g_fonts.mono : g_fonts.regular, 11.5f);
        dl->AddText(ImVec2(f.x + S(24), TextTopFor(f.y + S(20))), col::text3, Ellipsize(status, fw - S(24)).c_str());
        ImGui::PopFont();
        ImGui::Dummy(ImVec2(fw, S(30)));
    }
    // A newer platform tools release is installed from Settings.
    if (toolsNewer && ImGui::IsItemHovered()) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (ImGui::IsMouseClicked(0) && !busy) {
            g_page = Page::Settings;
            g_job.reset();
        }
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

#ifdef __ANDROID__

// ---------- phone layout: status on top, tabs at the bottom ----------

bool BarIcon(const char* id, const char* glyph, ImVec2 center, bool active, bool enabled) {
    float r = S(22);
    ImGui::SetCursorScreenPos(ImVec2(center.x - r, center.y - r));
    bool pressed = ImGui::InvisibleButton(id, ImVec2(r * 2, r * 2)) && enabled;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (active) dl->AddRectFilled(ImVec2(center.x - S(18), center.y - S(18)), ImVec2(center.x + S(18), center.y + S(18)), col::raised, S(9));
    IconAt(dl, center, glyph, 18, !enabled ? col::faint : active ? col::accent : col::text2);
    return pressed;
}

// The app name with the phone's state under it. Returns the height of the bar.
float TopBar(const DeviceInfo& d) {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    float top = vp->Pos.y + mobile::g_safeTop, h = S(60);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(vp->Pos, ImVec2(vp->Pos.x + vp->Size.x, top + h), col::side);
    dl->AddLine(ImVec2(vp->Pos.x, top + h - 1), ImVec2(vp->Pos.x + vp->Size.x, top + h - 1), col::divider);
    float mid = top + h / 2;
    ImVec2 p(vp->Pos.x + S(16), mid - S(17));
    dl->AddRectFilled(p, ImVec2(p.x + S(34), p.y + S(34)), col::accent, S(9));
    IconAt(dl, ImVec2(p.x + S(17), p.y + S(17)), icon::bolt, 18, col::onAccent);
    float x = p.x + S(46), room = vp->Pos.x + vp->Size.x - S(100) - x;
    ImGui::PushFont(g_fonts.semibold, 15);
    dl->AddText(ImVec2(x, TextTopFor(mid - S(9.5f))), col::text, Ellipsize("Xiaomi 17 Ultra Flasher", room).c_str());
    ImGui::PopFont();
    std::string state = "No phone connected";
    ImU32 dot = col::text3;
    if (!g_toolsReady) {
        state = g_toolsStatus;
        if (!g_toolsError.empty()) dot = col::danger;
    } else if (d.mode == Mode::Unauthorized) {
        state = "Allow USB debugging";
        dot = col::warn;
    } else if (d.mode != Mode::None) {
        state = ModeName(d.mode);
        if (!d.slot.empty()) state += "  \xc2\xb7  Slot " + Upper(d.slot);
        if (d.unlocked == "yes") state += "  \xc2\xb7  Unlocked";
        if (d.unlocked == "no") state += "  \xc2\xb7  Locked";
        dot = col::accent;
    } else if (mobile::NeedsUsbAccess()) {
        state = "Allow USB access";
        dot = col::warn;
    }
    dl->AddCircleFilled(ImVec2(x + S(4), mid + S(11)), S(3.5f), dot);
    ImGui::PushFont(g_fonts.regular, 12.5f);
    dl->AddText(ImVec2(x + S(14), TextTopFor(mid + S(11))), col::text2, Ellipsize(state, room - S(14)).c_str());
    ImGui::PopFont();
    float right = vp->Pos.x + vp->Size.x;
    if (BarIcon("kofi", icon::heart, ImVec2(right - S(74), mid), false, true)) OpenUrl(kKofiUrl);
    if (BarIcon("settings", icon::settings, ImVec2(right - S(30), mid), g_page == Page::Settings && !g_job, !Busy())) {
        g_page = Page::Settings;
        g_job.reset();
    }
    return mobile::g_safeTop + h;
}

void BottomTabs(ImVec2 p, ImVec2 size, bool romNew) {
    struct Tab {
        const char* glyph;
        const char* label;
        Page page;
    } tabs[] = {{icon::home, "Overview", Page::Home},
                {icon::download, "Install", Page::Install},
                {icon::chip, "Firmware", Page::Firmware},
                {icon::power, "Restart", Page::Device},
                {icon::save, "Backup", Page::Backup}};
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(p, ImVec2(p.x + size.x, p.y + size.y), col::side);
    dl->AddLine(p, ImVec2(p.x + size.x, p.y), col::divider);
    bool busy = Busy();
    float w = size.x / 5, h = S(60);
    for (int i = 0; i < 5; i++) {
        Tab& t = tabs[i];
        ImGui::SetCursorScreenPos(ImVec2(p.x + w * i, p.y));
        ImGui::PushID(i);
        if (ImGui::InvisibleButton("tab", ImVec2(w, h)) && !busy) {
            g_page = t.page;
            g_job.reset();
        }
        ImGui::PopID();
        bool active = g_page == t.page && !g_job;
        float cx = p.x + w * i + w / 2;
        if (active) dl->AddRectFilled(ImVec2(cx - S(26), p.y + S(6)), ImVec2(cx + S(26), p.y + S(34)), col::accentSoft, S(14));
        IconAt(dl, ImVec2(cx, p.y + S(20)), t.glyph, 18, busy ? col::faint : active ? col::accent : col::text2);
        if (romNew && t.page == Page::Install && !busy) dl->AddCircleFilled(ImVec2(cx + S(12), p.y + S(12)), S(4), col::accent);
        ImGui::PushFont(active ? g_fonts.semibold : g_fonts.medium, 11.5f);
        std::string label = Ellipsize(t.label, w - S(4));
        dl->AddText(ImVec2(IM_ROUND(cx - ImGui::CalcTextSize(label.c_str()).x / 2), TextTopFor(p.y + S(45))), busy ? col::faint : active ? col::text : col::text2, label.c_str());
        ImGui::PopFont();
    }
}

#endif

// ---------- overview ----------

void ConnectHero(const DeviceInfo& d) {
    BeginCard("connect", 0, 28);
    float w = AvailW();
    bool showArt = w >= S(600);  // the drawing is left out when it would squeeze the steps
    float art = showArt ? ImClamp(w * 0.42f, S(220), S(340)) : 0;
    float left = showArt ? w - art - S(32) : w;
    ImVec2 top = ImGui::GetCursorScreenPos();
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + left);
    TextWrapped("Connect your Xiaomi 17 Ultra", col::text, 22, g_fonts.semibold);
    Gap(2);
    TextWrapped("The tool finds the phone by itself in Android, recovery or fastboot.", col::text2, 14);
    Gap(10);
    auto step = [&](const char* n, const char* title, const char* sub) {
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        ImVec2 c(p.x + S(12), p.y + S(11));
        dl->AddCircleFilled(c, S(12), col::raised);
        dl->AddCircle(c, S(11.5f), col::border);
        ImGui::PushFont(g_fonts.semibold, 12);
        dl->AddText(ImVec2(IM_ROUND(c.x - ImGui::CalcTextSize(n).x / 2), TextTopFor(c.y)), col::text2, n);
        ImGui::PopFont();
        ImGui::SetCursorScreenPos(ImVec2(p.x + S(36), p.y));
        ImGui::BeginGroup();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(2)));
        TextWrapped(title, col::text, 13.5f, g_fonts.medium);
        TextWrapped(sub, col::text3, 12.5f);
        ImGui::PopStyleVar();
        ImGui::EndGroup();
        Gap(6);
    };
#ifdef __ANDROID__
    step("1", "Turn on USB debugging in Android", "In Developer options on the Xiaomi 17 Ultra");
    step("2", "Connect it to this device with a USB cable", "When Android asks, tick Always open and tap OK. It asks once for each mode.");
    step("3", "Allow USB debugging on the Xiaomi 17 Ultra", "Tick Always allow from this computer");
    TextWrapped("If nothing is found, this device has to control the USB connection. Android shows that choice in the USB settings while the cable is connected.",
                col::text3, 12.5f);
    if (d.otherModel) TextWrapped("The connected phone is not a Xiaomi 17 Ultra.", col::warn, 12.5f);
    if (d.mode == Mode::None && mobile::NeedsUsbAccess()) {
        Gap(8);
        UsbAccessBanner();
    }
#else
    step("1", "Turn on USB debugging in Android", "In Developer options on the phone");
    step("2", "Connect the cable and allow this PC", "Tick Always allow from this computer");
#endif
    if (d.mode == Mode::Unauthorized) Banner(icon::warning, "The phone is connected. Allow USB debugging on the phone.", Tone::Warn, left);
    if (!g_toolsReady && !g_toolsError.empty()) Banner(icon::warning, g_toolsError, Tone::Danger, left);
#ifndef __ANDROID__
    Gap(6);
    if (Button("Get USB driver")) OpenUrl("https://developer.android.com/studio/run/win-usb");
    if (ButtonWidth("Get USB driver") + S(8) + ButtonWidth("How to install it", Btn::Ghost) <= left) ImGui::SameLine(0, S(8));
    if (Button("How to install it", Btn::Ghost)) OpenUrl("https://developer.android.com/studio/run/oem-usb");
#endif
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    float leftH = ImGui::GetItemRectSize().y;

    if (!showArt) {
        EndCard();
        return;
    }
    // Phone, dots and PC
    float h = ImMax(leftH, S(230));
    ImVec2 a(top.x + w - art, top.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, ImVec2(a.x + art, a.y + h), col::side, S(12));
    dl->AddRect(a, ImVec2(a.x + art, a.y + h), col::divider, S(12));
    float cx = a.x + art / 2, cy = a.y + h / 2;
    // Phone (72 wide), a 56 gap holding the dots, then the PC (96 wide), centered as one group.
    float gapMid = cx - S(112) + S(72) + S(28);
    ImVec2 ph(cx - S(112), cy - S(70));
    dl->AddRectFilled(ph, ImVec2(ph.x + S(72), ph.y + S(140)), col::card, S(14));
    dl->AddRect(ph, ImVec2(ph.x + S(72), ph.y + S(140)), col::border, S(14), 0, S(2));
    dl->AddRectFilled(ImVec2(ph.x + S(26), ph.y + S(126)), ImVec2(ph.x + S(46), ph.y + S(129)), col::border, S(2));
    for (int i = 0; i < 3; i++) {
        float t = (float)fmod(ImGui::GetTime() * 1.2 + i * 0.33, 1.0);
        int alpha = (int)(80 + 175 * (1.0f - t));
        dl->AddCircleFilled(ImVec2(gapMid - S(14) + i * S(14), cy), S(3.5f), IM_COL32(0x34, 0xd3, 0xb0, alpha));
    }
    ImVec2 pc(cx + S(16), cy - S(38));
    dl->AddRectFilled(pc, ImVec2(pc.x + S(96), pc.y + S(66)), col::card, S(7));
    dl->AddRect(pc, ImVec2(pc.x + S(96), pc.y + S(66)), col::border, S(7), 0, S(2));
    dl->AddRectFilled(ImVec2(pc.x + S(30), pc.y + S(74)), ImVec2(pc.x + S(66), pc.y + S(78)), col::border, S(2));
    ImGui::SetCursorScreenPos(ImVec2(top.x, top.y + h));
    ImGui::Dummy(ImVec2(w, 0));
    EndCard();
}

void LatestTiles() {
    auto roms = ReleasesOf(ReleaseKind::Rom);
    auto kernels = ReleasesOf(ReleaseKind::Kernel);
    auto fws = ReleasesOf(ReleaseKind::Firmware);
    float total = ImGui::GetContentRegionAvail().x;
    bool stacked = total < S(560);
    float w = stacked ? total : (total - S(28)) / 3;
    // Firmware comes from Xiaomi's OS releases; its upload date says nothing about it.
    // Without a stable release, the newest beta is shown and named as one.
    auto tile = [&](const char* id, const std::string& name, ReleaseKind kind, const std::vector<const Release*>& list) {
        const Release* r = list.empty() ? NewBeta(kind) : list[0];
        BeginCard(id, w, 16);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(4)));
        Text((r && r->beta ? "Latest beta " : "Latest ") + name, col::text3, nullptr, 12);
        if (!r) {
            Text(g_fetching ? "Checking" : "No release yet", col::text2, g_fonts.medium, 14);
        } else {
            TextWrapped(ReleaseLabel(*r), col::text, 14, g_fonts.semibold);
            if (kind == ReleaseKind::Firmware) Text("Xiaomi stock firmware", col::text3, nullptr, 12);
            else Text(r->published, col::text3, g_fonts.mono, 12);
        }
        ImGui::PopStyleVar();
        EndCard();
    };
    auto next = [&] {
        if (stacked) Gap(10);
        else ImGui::SameLine(0, S(14));
    };
    tile("lr", "ROM", ReleaseKind::Rom, roms);
    next();
    tile("lk", "kernel", ReleaseKind::Kernel, kernels);
    next();
    tile("lf", "firmware", ReleaseKind::Firmware, fws);
}

void RomHero(const DeviceInfo& d, bool romNew) {
    auto roms = ReleasesOf(ReleaseKind::Rom);
    const Release* rom = roms.empty() ? nullptr : roms[0];
    if (!rom) {
        BeginCard("norom", 0, 24);
        Text("ROM", col::text3, nullptr, 12);
        Text(g_fetching ? "Checking for releases" : NewBeta(ReleaseKind::Rom) ? "No stable ROM release yet" : "No ROM release yet", col::text, g_fonts.semibold, 18);
        if (!g_fetchError.empty()) TextWrapped(g_fetchError, col::warn, 13);
        EndCard();
        return;
    }
    bool hyperos = g_os == "hyperos";
    bool installed = !d.romBuild.empty() && rom->manifest.build == d.romBuild;
    BeginCard("hero", 0, 20);
    float w = AvailW();
    bool stacked = w < S(640);
    float right = stacked ? w : ImClamp(w * 0.42f, S(260), S(360));
    float left = stacked ? w : w - right - S(28);
    ImVec2 top = ImGui::GetCursorScreenPos();

    // The left side is centered against the action panel, measured on the previous frame.
    static float lastLeftH = 0, lastRightH = 0;
    if (!stacked && lastRightH > lastLeftH) ImGui::SetCursorScreenPos(ImVec2(top.x, top.y + (lastRightH - lastLeftH) / 2));
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + left);
    if (romNew) Pill("New ROM", Tone::AccentSolid);
    else if (installed) Pill("Installed", Tone::Neutral);
    else Pill("ROM", Tone::Accent);
    ImGui::SameLine(0, S(10));
    TextInRow("Published " + rom->published, 21, col::text2, nullptr, 12.5f);
    Gap(6);
    TextWrapped(ReleaseLabel(*rom), col::text, 26, g_fonts.semibold);
    if (!rom->manifest.valid) TextWrapped(rom->manifest.error, col::warn, 12.5f);
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    float leftH = ImGui::GetItemRectSize().y;
    lastLeftH = leftH;

    // Right panel: what an install does, and the action. Below the text when narrow.
    if (stacked) Gap(14);
    else ImGui::SetCursorScreenPos(ImVec2(top.x + left + S(28), top.y));
    BeginCard("heroact", right, 18, col::side, col::divider, 10);
    uint64_t size = ReleaseSize(*rom);
    std::string parts = std::to_string(rom->manifest.parts.size()) + (rom->manifest.parts.size() == 1 ? " file" : " parts");
    FieldGrid({{"Download", size ? FormatBytes(size) + "  \xc2\xb7  " + parts : parts},
               {"Method", "fastboot update"},
               {"GApps", d.mode == Mode::Android && !d.gapps ? "Not on " THIS_PHONE : GappsSourceName()}},
              2);
    Gap(10);
    const char* label = hyperos ? "Set up first install" : romNew ? "Install update" : "Install";
    float bw = AvailW();
    float logW = ImMax(S(110), ButtonWidth("Changelog"));
    bool buttonsStacked = bw - logW - S(8) < ButtonWidth(label, Btn::Primary);
    if (Button(label, Btn::Primary, buttonsStacked ? bw : bw - logW - S(8), rom->manifest.valid, 42)) {
        g_page = Page::Install;
        g_installTab = 0;
        g_romSel = 0;
    }
    if (buttonsStacked) Gap(8);
    else ImGui::SameLine(0, S(8));
    if (Button("Changelog", Btn::Secondary, buttonsStacked ? bw : logW, true, 42)) {
        g_logRelease = *rom;
        g_confirm = Confirm::Changelog;
    }
    EndCard();
    float rightH = ImGui::GetItemRectSize().y;
    lastRightH = rightH;
    if (!stacked) {
        ImGui::SetCursorScreenPos(ImVec2(top.x, top.y + ImMax(leftH, rightH)));
        ImGui::Dummy(ImVec2(w, 0));
    }
    EndCard();
}

// Opens the Install page with this ROM or kernel selected.
void OpenInstall(const Release* r) {
    auto list = InstallList(r->kind);
    bool rom = r->kind == ReleaseKind::Rom;
    g_page = Page::Install;
    g_installTab = rom ? 0 : 1;
    (rom ? g_romSel : g_kernelSel) = (int)(std::find(list.begin(), list.end(), r) - list.begin());
}

// Betas newer than the latest stable release, apart from the stable updates.
void BetaCard(const DeviceInfo& d) {
    const Release* betas[] = {NewBeta(ReleaseKind::Rom), NewBeta(ReleaseKind::Kernel)};
    if (!betas[0] && !betas[1]) return;
    BeginCard("beta", 0, 12);
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + S(10));  // in line with the rows' icons
    SectionLabel("BETA / TESTING");
    for (const Release* r : betas) {
        if (!r) continue;
        bool rom = r->kind == ReleaseKind::Rom;
        bool installed = rom ? !d.romBuild.empty() && r->manifest.build == d.romBuild : KernelInstalled(*r, d);
        bool update = rom ? !d.romBuild.empty() && NewerBuild(r->manifest.build, d.romBuild) : KernelUpdate(*r, d);
        if (LinkRow(rom ? "brom" : "bker", rom ? icon::download : icon::layers, rom ? "Beta ROM" : "Beta kernel",
                    ReleaseLabel(*r) + "  \xc2\xb7  " + r->published, installed ? "Installed" : update ? "Beta update" : "",
                    installed ? Tone::Neutral : Tone::Warn))
            OpenInstall(r);
    }
    EndCard();
}

void PageHome(const DeviceInfo& d, bool romNew) {
    std::string sub = g_fetching ? "Checking for releases" : g_lastChecked.empty() ? "Releases not checked yet" : "Releases checked today at " + g_lastChecked;
    float bw = ImMax(S(176), ButtonWidth("Check for updates", Btn::Secondary, icon::refresh));
    HeaderWithAction("Overview", sub, bw, [bw] {
        if (Button(g_fetching ? "Checking" : "Check for updates", Btn::Secondary, bw, !g_fetching, 36, icon::refresh)) FetchReleases(true);
    });
    PendingBanner();
    if (!g_fetchError.empty()) {
        Banner(icon::warning, g_fetchError, Tone::Warn);
        Gap(6);
    }
    if (!PhoneReady(d)) {
        ConnectHero(d);
        Gap(16);
        LatestTiles();
        Gap(16);
        BetaCard(d);
        return;
    }
    if (kMobile) {  // in the sidebar on a PC
        PhoneCard(d);
        Gap(14);
    }
    RomHero(d, romNew);
    Gap(16);
    if (NewBeta(ReleaseKind::Rom) || NewBeta(ReleaseKind::Kernel)) {
        BetaCard(d);
        Gap(16);
    }

    // Both cards share one height, reaching the bottom of the window when there is room. Their natural
    // heights are measured on the previous frame; the rows are spread out to fill the rest.
    static float naturalLeft = 0, naturalRight = 0;
    float total = ImGui::GetContentRegionAvail().x;
    bool stacked = total < S(640);  // one card above the other, each at its natural height
    float half = stacked ? total : (total - S(18)) / 2;
    float room = ImGui::GetContentRegionAvail().y - S(14);
    float cardH = stacked ? 0 : ImMax(room, ImMax(naturalLeft, naturalRight));
    float headerH = S(52);
    ImVec2 rowTop = ImGui::GetCursorScreenPos();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(S(12), 0));

    std::vector<std::pair<std::string, std::string>> rows = {
        {"Mode", ModeName(d.mode)},
        {"Active slot", Upper(d.slot)},
        {"Bootloader", d.unlocked == "yes" ? "Unlocked" : d.unlocked == "no" ? "Locked" : ""},
        {"ROM", RomName(d)},
        {"Security patch", d.securityPatch},
        {"Kernel", d.kernel.substr(0, d.kernel.find('-'))},
        {"Device type", DeviceType(d.region)}};
    if (d.mode == Mode::Android) rows.push_back({"Battery", d.battery >= 0 ? std::to_string(d.battery) + "%" : ""});
    float rowsNatural = rows.size() * S(38);
    naturalLeft = headerH + rowsNatural;
    float rowH = stacked ? S(38) : ImMax(S(38), (cardH - headerH) / rows.size());
    BeginCard("phone", half, 0);
    {
        ImVec2 hp = ImGui::GetCursorScreenPos();
        float cw = AvailW();
        ImGui::SetCursorScreenPos(ImVec2(hp.x + S(20), hp.y + (headerH - S(16)) / 2));
        Text(THIS_PHONE_CAP, col::text, g_fonts.semibold, 14);
        ImGui::PushFont(g_fonts.medium, 12.5f);
        float lw = ImGui::CalcTextSize("Restart modes").x;
        ImGui::PopFont();
        ImGui::SetCursorScreenPos(ImVec2(hp.x + cw - S(20) - lw, hp.y + (headerH - S(16)) / 2 + S(1)));
        if (Link("Restart modes")) g_page = Page::Device;
        ImGui::SetCursorScreenPos(ImVec2(hp.x, hp.y + headerH));
        ImGui::GetWindowDrawList()->AddLine(ImVec2(hp.x, hp.y + headerH), ImVec2(hp.x + cw, hp.y + headerH), col::divider);
        KeyValueRows(rows, 1, {"Security patch", "Kernel"}, rowH / g_scale);
    }
    EndCard();

    if (stacked) Gap(14);
    else ImGui::SetCursorScreenPos(ImVec2(rowTop.x + half + S(18), rowTop.y));
    auto kernels = ReleasesOf(ReleaseKind::Kernel);
    auto fws = ReleasesOf(ReleaseKind::Firmware);
    const Release* ker = kernels.empty() ? NewBeta(ReleaseKind::Kernel) : kernels[0];  // a beta when there is no stable kernel
    const Release* fw = fws.empty() ? nullptr : fws[0];
    bool kerInstalled = ker && KernelInstalled(*ker, d);
    bool kerUpdate = ker && KernelUpdate(*ker, d);
    // Firmware cannot be read from Lineage, only from HyperOS.
    bool fwInstalled = fw && !d.hyperosVersion.empty() && StartsWith(d.hyperosVersion, fw->manifest.version);
    float pad = S(8);
    naturalRight = headerH + 3 * S(60) + pad;
    float linkH = stacked ? S(60) : ImMax(S(60), (cardH - headerH - pad) / 3);
    BeginCard("others", half, 0);
    {
        ImVec2 hp = ImGui::GetCursorScreenPos();
        float cw = AvailW();
        ImGui::SetCursorScreenPos(ImVec2(hp.x + S(20), hp.y + (headerH - S(16)) / 2));
        Text("Other releases", col::text, g_fonts.semibold, 14);
        ImGui::GetWindowDrawList()->AddLine(ImVec2(hp.x, hp.y + headerH), ImVec2(hp.x + cw, hp.y + headerH), col::divider);
        ImGui::SetCursorScreenPos(ImVec2(hp.x + pad, hp.y + headerH));
        ImGui::BeginGroup();
        ImGui::PushItemWidth(cw - pad * 2);
        ImGui::SetCursorScreenPos(ImVec2(hp.x + pad, hp.y + headerH));
        ImGui::BeginChild("rows", ImVec2(cw - pad * 2, linkH * 3), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
        if (LinkRow("ker", icon::layers, "Kernel", ker ? ReleaseLabel(*ker) + "  \xc2\xb7  " + ker->published : "No release yet",
                    kerInstalled ? "Installed" : ker && ker->beta ? "Beta" : kerUpdate ? "Update" : "",
                    kerInstalled ? Tone::Neutral : ker && ker->beta ? Tone::Warn : Tone::Accent, linkH / g_scale)) {
            if (ker) {
                OpenInstall(ker);
            } else {
                g_page = Page::Install;
                g_installTab = 1;
            }
        }
        if (LinkRow("fw", icon::chip, "Firmware", fw ? ReleaseLabel(*fw) + "  \xc2\xb7  Xiaomi stock firmware" : "No release yet", fwInstalled ? "Installed" : "",
                    Tone::Neutral, linkH / g_scale))
            g_page = Page::Firmware;
        std::string gsub = d.mode != Mode::Android ? "Shown in Android" : d.gapps ? "Found on " THIS_PHONE : "Not on " THIS_PHONE;
        if (LinkRow("gapps", icon::package, "Google apps", gsub, d.mode == Mode::Android && d.gapps ? "Installed" : "", Tone::Neutral,
                    linkH / g_scale)) {
            g_page = Page::Install;
            g_installTab = 3;
        }
        ImGui::EndChild();
        ImGui::PopItemWidth();
        ImGui::EndGroup();
        // Row dividers like the phone details table.
        for (int i = 1; i < 3; i++) {
            float y = hp.y + headerH + linkH * i;
            ImGui::GetWindowDrawList()->AddLine(ImVec2(hp.x, y), ImVec2(hp.x + cw, y), col::divider);
        }
        ImGui::SetCursorScreenPos(ImVec2(hp.x, hp.y + (stacked ? headerH + linkH * 3 + pad : cardH)));
        ImGui::Dummy(ImVec2(cw, 0));
    }
    EndCard();
    ImGui::PopStyleVar();
    if (!stacked) {
        ImGui::SetCursorScreenPos(ImVec2(rowTop.x, rowTop.y + cardH));
        ImGui::Dummy(ImVec2(total, 0));
    }
}

// ---------- install ----------

int SuggestedModem() {
    std::string u = Upper(g_hwc);
    return u == "GL" || u == "GLOBAL" ? 1 : 0;
}

// Remembers which OS the phone runs. A manual install type choice is dropped when that changes.
void TrackOs(const DeviceInfo& d) {
    if (d.serial.empty()) return;
    if (d.serial != g_osSerial) {
        g_osSerial = d.serial;
        g_os.clear();
        g_installMode = -1;
        g_hwc.clear();
        g_modemManual = false;
    }
    if (!d.os.empty() && d.os != g_os) {
        g_os = d.os;
        g_installMode = -1;
    }
    if (!d.region.empty() && d.region != g_hwc) {
        g_hwc = d.region;
        g_modemManual = false;
    }
    // Global hardware gets the Global modem. Chinese hardware, or a device type not read yet, gets the Chinese one.
    if (!g_modemManual) g_modem = SuggestedModem();
}

void PickModem(int m) {
    g_modem = m;
    g_modemManual = true;
}

// Marks the modem that matches the phone's hardware, when the device type is known.
std::string ModemBadge(int m) {
    std::string u = Upper(g_hwc);
    bool known = u == "CN" || u == "GL" || u == "GLOBAL";
    if (!known || SuggestedModem() != m) return "";
    return "Matches " THIS_PHONE;
}

// HyperOS needs a first install. LineageOS, or an OS not read yet, gets an update.
int SuggestedInstallMode() { return g_os == "hyperos" ? 1 : 0; }

int InstallMode(const DeviceInfo&) {
    if (g_installMode >= 0) return g_installMode;
    return SuggestedInstallMode();
}

std::vector<std::string> ImagesOf(const Release* r, const std::vector<std::string>& stage) {
    std::vector<std::string> out;
    if (!r) return out;
    for (auto& p : stage)
        for (auto& im : r->manifest.images)
            if (im.partition == p) {
                out.push_back(p);
                break;
            }
    return out;
}

std::string Join(const std::vector<std::string>& v) {
    std::string s;
    for (auto& x : v) s += (s.empty() ? "" : ", ") + x;
    return s;
}

// The steps of the flow that Start runs, in order, as the flows in flows.cpp do them.
std::vector<std::string> FlashPlan(const DeviceInfo& d, bool first, const Release* chosen, const Release* firstFw) {
    std::vector<std::string> plan;
    bool gapps = g_installTab == 3 || (g_installTab != 1 && g_gappsOn);
    std::string getGapps = GappsFromFile() ? "Uses your GApps ZIP, " + GappsSourceName() : "Downloads the latest MindTheGapps and checks it";
    std::string checks = "Restarts to the bootloader and checks the model, unlock state and slot";
    auto tail = [&]() {
        if (gapps) plan.push_back("Restarts to recovery and installs GApps");
        if (ExtraZipUsed()) plan.push_back(std::string(gapps ? "Restarts recovery" : "Restarts to recovery") + " and installs " + g_settings.extraZip);
        plan.push_back("Starts Android");
    };
    if (g_installTab == 3) {
        plan.push_back(getGapps);
        plan.push_back(d.mode == Mode::Recovery || d.mode == Mode::Sideload ? "Installs GApps with ADB sideload" : "Restarts to recovery and installs GApps");
        plan.push_back("Starts Android");
        return plan;
    }
    if (g_installTab == 0 && first) {
        plan.push_back("Downloads, verifies and unpacks the firmware");
        plan.push_back("Downloads and verifies the ROM");
        plan.push_back("Prepares and checks the ROM");
        if (gapps) plan.push_back(getGapps);
        plan.push_back("Restarts to the bootloader and checks the model, unlock state and slot");
        // Release titles already start with "Firmware".
        plan.push_back("Flashes " + (firstFw ? ReleaseLabel(*firstFw) : std::string("the firmware")) + " with the " +
                       (g_modem == 1 ? "Global" : "Chinese") + " modem");
        plan.push_back("Erases data and flashes the ROM");
        tail();
        return plan;
    }
    if (g_installTab == 0) {
        plan.push_back("Downloads the ROM and verifies it");
        plan.push_back("Prepares and checks the package");
        if (gapps) plan.push_back(getGapps);
        plan.push_back(checks);
        plan.push_back(g_clean ? "Erases data and flashes the ROM" : "Flashes the ROM");
        tail();
        return plan;
    }
    if (g_installTab == 2 && g_localKind == 0) {
        plan.push_back("Checks the package");
        if (gapps) plan.push_back(getGapps);
        plan.push_back(checks);
        plan.push_back(g_clean ? "Erases data and flashes the ROM" : "Flashes the ROM");
        tail();
        return plan;
    }
    std::vector<std::string> boot, logical;
    if (g_installTab == 1) {
        plan.push_back("Downloads and verifies the kernel");
        plan.push_back("Unpacks and checks the images");
        boot = ImagesOf(chosen, kBootStage);
        logical = ImagesOf(chosen, kLogical);
    } else {
        auto local = g_localPath.empty() ? std::vector<std::string>() : LocalImages(g_localPath);
        for (auto& p : kBootStage)
            if (Contains(local, p)) boot.push_back(p);
        for (auto& p : kLogical)
            if (Contains(local, p)) logical.push_back(p);
    }
    if (gapps) plan.push_back(getGapps);
    plan.push_back(checks);
    if (!boot.empty()) plan.push_back("Flashes " + Join(boot));
    if (!logical.empty()) plan.push_back("Restarts to fastbootd and flashes " + Join(logical));
    if (g_installTab == 2 && boot.empty() && logical.empty()) plan.push_back(g_localPath.empty() ? "Flashes the images in the folder you choose" : "No flashable images found in the chosen folder");
    tail();
    return plan;
}

void GappsCard(const char* id, const std::string& n, const DeviceInfo& d, bool canSkip, int mode, float width) {
    BeginCard(id, width, 18);
    std::string right = d.mode != Mode::Android ? "" : d.gapps ? "Found on " THIS_PHONE : "Not on " THIS_PHONE;
    StepNumber(n, "Google apps", right);
    Gap(4);
    bool besideSwitch = canSkip;  // name and pill on the switch's line
    if (canSkip) {
        int v = g_gappsOn ? 0 : 1;
        if (Segmented("gon", {"Install GApps", "Skip"}, &v)) {
            g_gappsOn = v == 0;
            g_gappsTouched = true;
        }
        ImGui::PushFont(g_fonts.medium, 13);
        float nameW = ImGui::CalcTextSize(GappsSourceName().c_str()).x;
        ImGui::PopFont();
        float need = nameW + (GappsFromFile() ? 0 : S(8) + PillWidth("Recommended"));
        if (ImGui::GetItemRectMax().x + S(14) + need <= ImGui::GetCursorScreenPos().x + AvailW()) ImGui::SameLine(0, S(14));
        else {
            besideSwitch = false;
            Gap(6);
        }
    }
    // Name, pill and link share one vertical center: the segmented control's, or the pill's.
    float mid = ImGui::GetCursorPosY() + (besideSwitch ? S(17) : S(10.5f));
    float textY = mid - ImGui::GetTextLineHeight() / 2;
    ImGui::SetCursorPosY(textY);
    Text(GappsSourceName(), g_gappsOn || !canSkip ? col::text : col::faint, g_fonts.medium, 13);
    if (!GappsFromFile()) {
        ImGui::SameLine(0, S(8));
        ImGui::SetCursorPosY(mid - S(10.5f));
        Pill("Recommended", Tone::Accent);
    }
    // The link goes on its own line when the row is too narrow for it.
    float linkW = 0;
    {
        ImGui::PushFont(g_fonts.medium, 13);
        linkW = ImGui::CalcTextSize("Change in Settings").x;
        ImGui::PopFont();
    }
    float cardRight = ImGui::GetCursorScreenPos().x + AvailW();
    if (ImGui::GetItemRectMax().x + S(14) + linkW <= cardRight) {
        ImGui::SameLine(0, S(14));
        ImGui::SetCursorPosY(textY);
    } else {
        Gap(2);
    }
    if (Link("Change in Settings", 13)) g_page = Page::Settings;
    Gap(4);
    if (!GappsSourceReady()) Banner(icon::warning, "Choose your GApps ZIP in Settings, or switch back to MindTheGapps.", Tone::Warn);
    else if (canSkip && !g_gappsOn) TextWrapped("No GApps are installed by this run.", col::text2, 12.5f);
    else if (mode == 0 && d.mode == Mode::Android && d.gapps)
        TextWrapped("GApps are on " THIS_PHONE ". They are installed again from recovery after the flash so they keep working.", col::text2, 12.5f);
    else if (!GappsFromFile()) TextWrapped("The latest MindTheGapps for Android 17, checked with its SHA-256, installed from recovery.", col::text2, 12.5f);
    else TextWrapped("Your ZIP is installed from recovery with ADB sideload.", col::text2, 12.5f);
    EndCard();
}

// sel counts from the start of the Install page's list; first is where this part of it starts.
void ReleaseList(const char* id, const std::vector<const Release*>& list, int first, int& sel, int max, const DeviceInfo& d, bool rom) {
    BeginCard(id, 0, 0, col::card, col::line, 11);
    int count = ImMin((int)list.size(), max);
    for (int i = 0; i < count; i++) {
        const Release& r = *list[i];
        uint64_t size = ReleaseSize(r);
        std::string sub = r.published;
        if (size) sub += "  \xc2\xb7  " + std::to_string(r.manifest.parts.size()) + (r.manifest.parts.size() == 1 ? " file" : " parts") + "  \xc2\xb7  " + FormatBytes(size);
        bool inst = rom ? (!d.romBuild.empty() && r.manifest.build == d.romBuild) : KernelInstalled(r, d);
        if (!r.manifest.valid) sub = r.manifest.error;
        ImGui::PushID(i);
        std::string badge = inst ? "Installed" : r.beta ? "Beta" : i == 0 ? "Latest" : "";
        if (ListRow("r", ReleaseLabel(r), sub, sel == first + i, r.manifest.valid, badge,
                    badge == "Latest" ? Tone::AccentSolid : badge == "Beta" ? Tone::Warn : Tone::Neutral, i, count))
            sel = first + i;
        ImGui::PopID();
    }
    EndCard();
}

void PageInstall(const DeviceInfo& d) {
    float segW = 0;
    {
        ImGui::PushFont(g_fonts.medium, 13);
        for (auto s : {"ROM", "Kernel", kLocalTab, "GApps only"}) segW += ImGui::CalcTextSize(s).x + S(28);
        ImGui::PopFont();
        segW += S(6);
    }
    Columns c = TwoColumns();
    HeaderWithAction("Install", c.stacked ? "Pick what to flash. The plan below lists every step." : "Pick what to flash. The plan on the right lists every step.",
                     segW, [] { Segmented("itab", {"ROM", "Kernel", kLocalTab, "GApps only"}, &g_installTab); });
    PendingBanner();
    auto roms = InstallList(ReleaseKind::Rom);
    auto kernels = InstallList(ReleaseKind::Kernel);
    auto fws = ReleasesOf(ReleaseKind::Firmware);
    const Release* chosen = nullptr;
    int mode = InstallMode(d);
    bool first = g_installTab == 0 && mode == 1;
    const Release* firstFw = first && g_firstFwSel < (int)fws.size() ? fws[g_firstFwSel] : nullptr;
    if (g_installTab == 0 && !g_gappsTouched && d.mode == Mode::Android) g_gappsOn = d.gapps;
    if (g_installTab == 0 && first && !g_gappsTouched && d.mode == Mode::Android) g_gappsOn = true;

    ImVec2 top = ImGui::GetCursorScreenPos();
    ImGui::BeginGroup();
    ImGui::PushItemWidth(c.left);
    auto loading = [&](const std::vector<const Release*>& list) {
        if (list.empty()) TextWrapped(g_fetching ? "Loading releases" : g_fetchError.empty() ? "No releases yet." : g_fetchError, col::text2, 13);
    };
    if (g_installTab == 0) {
        BeginCard("mode", c.left);
        StepNumber("1", "Install type");
        Gap(4);
        // The option that fits the phone's OS comes first.
        bool pairSt = PairStacked();
        float cw = PairWidth(pairSt);
        std::string su = "A newer LineageOS build, or the same one again.";
        std::string sf = "Coming from HyperOS. Erases all data.";
        std::string bu = g_os == "lineage" ? "Runs LineageOS" : "", bf = g_os == "hyperos" ? "Runs HyperOS" : "";
        float ch = pairSt ? 0 : ImMax(ChoiceCardHeight(su, cw, "Update", bu), ChoiceCardHeight(sf, cw, "First install", bf));
        auto update = [&] {
            if (ChoiceCard("mu", "Update", su, mode == 0, cw, ch, bu)) g_installMode = 0;
        };
        auto firstCard = [&] {
            if (ChoiceCard("mf", "First install", sf, mode == 1, cw, ch, bf)) g_installMode = 1;
        };
        if (SuggestedInstallMode() == 1) {
            firstCard();
            PairNext(pairSt);
            update();
        } else {
            update();
            PairNext(pairSt);
            firstCard();
        }
        EndCard();
        Gap(14);
    }
    if (g_installTab == 0 || g_installTab == 1) {
        auto& list = g_installTab == 0 ? roms : kernels;
        int& sel = g_installTab == 0 ? g_romSel : g_kernelSel;
        BeginCard("pkg", c.left);
        StepNumber(g_installTab == 0 ? "2" : "1", g_installTab == 0 ? "ROM build" : "Kernel build");
        Gap(4);
        loading(list);
        auto beta = std::find_if(list.begin(), list.end(), [](const Release* r) { return r->beta; });
        std::vector<const Release*> stable(list.begin(), beta), betas(beta, list.end());
        if (!stable.empty()) ReleaseList("list", stable, 0, sel, 6, d, g_installTab == 0);
        if (!betas.empty()) {
            Gap(6);
            SectionLabel("BETA / TESTING");
            ReleaseList("betas", betas, (int)stable.size(), sel, 6, d, g_installTab == 0);
        }
        if (sel < (int)list.size()) chosen = list[sel];
        EndCard();
        Gap(14);
        if (first) {
            BeginCard("ffw", c.left);
            StepNumber("3", "Firmware and modem", d.region.empty() ? "" : "Device type: " + DeviceType(d.region));
            Gap(4);
            bool pairSt = PairStacked();
            float cw = PairWidth(pairSt);
            float mh = pairSt ? 0 : ImMax(ChoiceCardHeight("OS4.0.4.0", cw, "Chinese modem", ModemBadge(0)), ChoiceCardHeight("OS4.0.8.0", cw, "Global modem", ModemBadge(1)));
            if (ChoiceCard("cn", "Chinese modem", "OS4.0.4.0", g_modem == 0, cw, mh, ModemBadge(0), true, true)) PickModem(0);
            PairNext(pairSt);
            if (ChoiceCard("gl", "Global modem", "OS4.0.8.0", g_modem == 1, cw, mh, ModemBadge(1), true, true)) PickModem(1);
            Gap(6);
            if (fws.empty()) TextWrapped(g_fetching ? "Loading releases" : "No firmware release yet.", col::text2, 13);
            else {
                BeginCard("fwl", 0, 0, col::card, col::line, 11);
                int count = ImMin((int)fws.size(), 3);
                for (int i = 0; i < count; i++) {
                    ImGui::PushID(i);
                    std::string sub = fws[i]->manifest.valid ? std::string("Xiaomi stock firmware")
                                                             : fws[i]->manifest.error;
                    if (ListRow("f", ReleaseLabel(*fws[i]), sub, g_firstFwSel == i, fws[i]->manifest.valid, i == 0 ? "Latest" : "", Tone::AccentSolid, i,
                                count))
                        g_firstFwSel = i;
                    ImGui::PopID();
                }
                EndCard();
            }
            EndCard();
            Gap(14);
        }
        if (g_installTab == 0) {
            GappsCard("gapps", first ? "4" : "3", d, true, mode, c.left);
            Gap(14);
        } else if (chosen && !chosen->manifest.requiresRom.empty()) {
            bool match = d.romBuild == chosen->manifest.requiresRom;
            Banner(match ? icon::check : icon::warning,
                   "Needs ROM build " + chosen->manifest.requiresRom + ". " +
                       (match ? THIS_PHONE_CAP " has it." : d.romBuild.empty() ? "Start Android to check the installed ROM." : THIS_PHONE_CAP " has " + d.romBuild + ". Install the matching ROM first."),
                   match ? Tone::Accent : Tone::Warn, c.left);
            Gap(14);
        }
        if (chosen) {
            BeginCard("log", c.left);
            SectionLabel("CHANGELOG");
            Gap(2);
            Text(ReleaseLabel(*chosen) + "  \xc2\xb7  " + chosen->published, col::text, g_fonts.semibold, 13.5f);
            Changelog(chosen);
            EndCard();
        }
    } else if (g_installTab == 2) {
        BeginCard("local", c.left);
        StepNumber("1", "Source");
        Gap(4);
        bool pairSt = PairStacked();
        float cw = PairWidth(pairSt);
        std::string sz = "A full fastboot ZIP, flashed with fastboot update.";
        std::string sf = "The .img files the tool knows, like boot.img or vendor_dlkm.img.";
        float ch = pairSt ? 0 : ImMax(ChoiceCardHeight(sz, cw), ChoiceCardHeight(sf, cw));
        if (ChoiceCard("lz", "ROM package", sz, g_localKind == 0, cw, ch) && g_localKind != 0) {
            g_localKind = 0;
            g_localPath.clear();
        }
        PairNext(pairSt);
        if (ChoiceCard("lf", "Folder with images", sf, g_localKind == 1, cw, ch) && g_localKind != 1) {
            g_localKind = 1;
            g_localPath.clear();
        }
        Gap(8);
        if (PathBox("pick", g_localKind == 0 ? icon::document : icon::folder, Narrow(g_localPath), g_localKind == 0 ? "Choose ZIP" : "Choose folder",
                    g_localKind == 0 ? "No ZIP chosen" : "No folder chosen")) {
            auto set = [](const std::wstring& f) { g_localPath = f; };
            if (g_localKind == 0) PickFile(g_hwnd, L"Choose ROM package", L"ROM ZIP", L"*.zip", set);
            else PickFolder(g_hwnd, L"Choose folder with images", set);
        }
        if (g_localKind == 1 && !g_localPath.empty()) {
            Gap(4);
            auto imgs = LocalImages(g_localPath);
            if (imgs.empty()) Banner(icon::warning, "No flashable images in this folder.", Tone::Warn);
            else {
                Text("Will flash", col::text3, nullptr, 12);
                Chips(imgs, "");
            }
        }
        EndCard();
        Gap(14);
        GappsCard("gapps", "2", d, true, 2, c.left);
    } else {
        GappsCard("gapps", "1", d, false, 3, c.left);
        Gap(14);
        Banner(icon::info,
               "The phone restarts to Lineage recovery and installs the ZIP with ADB sideload." +
                   std::string(d.mode == Mode::Android && d.gapps ? " The GApps on " THIS_PHONE " are replaced with this version." : ""),
               Tone::Neutral, c.left);
    }
    ImGui::PopItemWidth();
    ImGui::EndGroup();

    // Right column: the plan, what happens to the data, and Start
    SideColumn(c, top);
    ImGui::BeginGroup();
    BeginCard("plan", c.right);
    SectionLabel("FLASH PLAN");
    Gap(4);
    auto plan = g_installTab < 2 && !chosen ? std::vector<std::string>() : FlashPlan(d, first, chosen, firstFw);
    if (plan.empty()) TextWrapped(g_installTab == 1 ? "No kernel build to install." : "No ROM build to install.", col::text3, 13);
    for (size_t i = 0; i < plan.size(); i++) {
        char n[8];
        snprintf(n, sizeof(n), "%02d", (int)i + 1);
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::PushFont(g_fonts.mono, 11.5f);
        ImGui::GetWindowDrawList()->AddText(ImVec2(p.x, p.y + S(2)), col::text3, n);
        ImGui::PopFont();
        ImGui::SetCursorScreenPos(ImVec2(p.x + S(26), p.y));
        TextWrapped(plan[i], col::text, 13);
    }
    // The data line only shows where erasing is a choice: a ROM install.
    bool romLike = (g_installTab == 0 && !first) || (g_installTab == 2 && g_localKind == 0);
    bool erase = first || (romLike && g_clean);
    if (romLike || first) {
        Gap(4);
        Divider();
        Gap(4);
        if (erase) Banner(icon::warning, first ? "All data will be erased. Required when coming from HyperOS. Back up first if you have any important files or apps."
                         : "All data on the phone will be erased. Back up first if you have any important files or apps.", Tone::Danger);
        else Text(icon::check + std::string("  Data is not erased"), col::accentText, g_fonts.medium, 13);
    }
    if (romLike) {
        Gap(4);
        bool v = g_clean;
        if (ToggleRow("clean", &v, "Clean install", "Erase all data. Asks to confirm.", g_clean ? col::dangerText : col::text)) {
            if (v) {
                g_confirm = Confirm::EraseData;
                g_eraseBuf[0] = 0;
            } else {
                g_clean = false;
            }
        }
    }
    if (g_settings.expert && !g_settings.extraZip.empty() && g_installTab != 3 && !plan.empty()) {
        if (romLike) {
            Gap(10);
        } else if (first) {
            Gap(8);
        } else {
            Gap(4);
            Divider();
            Gap(4);
        }
        ToggleRow("extra", &g_extraOn, "Additional ZIP", g_settings.extraZip);
    }
    bool rootLost = g_installTab == 0 ? !first : g_installTab == 1 && g_kernelSel < (int)kernels.size() && ReplacesBootImages(*kernels[g_kernelSel]);
    if (rootLost && d.suPresent) {
        Gap(4);
        Banner(icon::info, kRootLost, Tone::Warn);
    }
    EndCard();
    Gap(12);
    if (!PhoneReady(d)) {
        PhoneHint(d);
        Gap(8);
    }
    bool gappsUsed = g_installTab == 3 || (g_installTab != 1 && g_gappsOn);
    bool canStart = g_toolsReady && PhoneReady(d) && !(gappsUsed && !GappsSourceReady()) && !g_importing;
    if (g_installTab < 2) canStart = canStart && chosen && chosen->manifest.valid;
    if (first) canStart = canStart && firstFw && firstFw->manifest.valid;
    else if (g_installTab == 2) canStart = canStart && !g_localPath.empty() && (g_localKind == 0 || !LocalImages(g_localPath).empty());
    const char* cta = g_installTab == 3 ? "Review and install GApps" : first ? "Review first install" : "Review and install";
    if (Button(cta, Btn::Primary, c.right, canStart, 44)) {
        g_eraseBuf[0] = 0;
        g_confirm = g_installTab == 3 ? Confirm::StartGapps : first ? Confirm::StartFirst : g_installTab == 0 ? Confirm::StartRom : g_installTab == 1 ? Confirm::StartKernel : Confirm::StartLocal;
    }
    ImGui::EndGroup();
}

// ---------- firmware ----------

void PageFirmware(const DeviceInfo& d) {
    PageHeader("Firmware", "Bootloader, modem and other low-level images, written to both slots.");
    PendingBanner();
    Columns c = TwoColumns();
    auto fws = ReleasesOf(ReleaseKind::Firmware);
    const Release* chosen = g_fwSel < (int)fws.size() ? fws[g_fwSel] : nullptr;
    ImVec2 top = ImGui::GetCursorScreenPos();
    ImGui::BeginGroup();
    BeginCard("fwpkg", c.left);
    Text("Package", col::text, g_fonts.semibold, 14);
    Gap(4);
    if (fws.empty()) TextWrapped(g_fetching ? "Loading releases" : g_fetchError.empty() ? "No releases yet." : g_fetchError, col::text2, 13);
    else {
        BeginCard("list", 0, 0, col::card, col::line, 11);
        int count = ImMin((int)fws.size(), 4);
        for (int i = 0; i < count; i++) {
            ImGui::PushID(i);
            std::string sub = fws[i]->manifest.valid ? "Xiaomi stock firmware  \xc2\xb7  " + std::to_string(kFirmware.size()) + " images"
                                                     : fws[i]->manifest.error;
            if (ListRow("f", ReleaseLabel(*fws[i]), sub, g_fwSel == i, fws[i]->manifest.valid, i == 0 ? "Latest" : "", Tone::AccentSolid, i, count)) g_fwSel = i;
            ImGui::PopID();
        }
        EndCard();
    }
    EndCard();
    Gap(14);
    BeginCard("modem", c.left);
    Text("Modem", col::text, g_fonts.semibold, 14);
    if (!d.region.empty()) {
        std::string dt = "Device type: " + DeviceType(d.region);
        ImGui::PushFont(g_fonts.regular, 12);
        float rw = ImGui::CalcTextSize(dt.c_str()).x;
        ImGui::PopFont();
        ImGui::SameLine();
        if (AvailW() >= rw + S(12)) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + AvailW() - rw);
        else ImGui::NewLine();
        Text(dt, col::text3, nullptr, 12);
    }
    Gap(4);
    bool pairSt = PairStacked();
    float cw = PairWidth(pairSt);
    float mh = pairSt ? 0 : ImMax(ChoiceCardHeight("OS4.0.4.0 modem", cw, "Chinese", ModemBadge(0)), ChoiceCardHeight("OS4.0.8.0 modem", cw, "Global", ModemBadge(1)));
    if (ChoiceCard("cn", "Chinese", "OS4.0.4.0 modem", g_modem == 0, cw, mh, ModemBadge(0), true, true)) PickModem(0);
    PairNext(pairSt);
    if (ChoiceCard("gl", "Global", "OS4.0.8.0 modem", g_modem == 1, cw, mh, ModemBadge(1), true, true)) PickModem(1);
    EndCard();
    Gap(14);
    BeginCard("images", c.left);
    std::vector<std::string> names;
    for (auto& f : kFirmware)
        if (!g_modemOnly || std::string(f.partition) == "modemfirmware") names.push_back(f.partition);
    Text(g_modemOnly ? "Image in this run" : "Images in this package", col::text, g_fonts.semibold, 14);
    Gap(4);
    Chips(names, "modemfirmware");
    Gap(2);
    TextWrapped(g_modemOnly ? "Only modemfirmware is written, to both slots, in the variant chosen above."
                            : "All " + std::to_string(names.size()) + " images are written to both slots, in this order. modemfirmware is the variant chosen above.",
                col::text3, 12);
    EndCard();
    ImGui::EndGroup();

    SideColumn(c, top);
    ImGui::BeginGroup();
    BeginCard("anti", c.right);
    SectionLabel("ANTI-ROLLBACK");
    Gap(2);
    Text(chosen && chosen->manifest.anti >= 0 ? "Level " + std::to_string(chosen->manifest.anti) : "Level unknown", col::text, g_fonts.semibold, 20);
    Text("in this package" + (d.mode == Mode::Bootloader && !d.anti.empty() ? ",  phone is at level " + d.anti : std::string()), col::text2, nullptr, 12.5f);
    Gap(4);
    TextWrapped("The phone and each firmware package report an anti-rollback level. Whether Xiaomi enforces it, and whether a downgrade is safe, "
                "is not known and this tool cannot check it.",
                col::text2, 12.5f);
    Gap(2);
    TextWrapped("Before downgrading firmware or the OS, check with the community that it is safe.", col::text2, 12.5f);

    EndCard();
    Gap(12);
    BeginCard("fwonly", c.right, 16);
    ToggleRow("modemonly", &g_modemOnly, "Modem only", "Flash only modemfirmware");
    EndCard();
    Gap(10);
    TextWrapped("The phone stays in the bootloader afterwards.", col::text3, 12);
    Gap(6);
    if (!PhoneReady(d)) {
        PhoneHint(d);
        Gap(8);
    }
    bool can = g_toolsReady && PhoneReady(d) && chosen && chosen->manifest.valid;
    if (Button(g_modemOnly ? "Review and flash modem" : "Review and flash firmware", Btn::Primary, c.right, can, 44)) g_confirm = Confirm::StartFirmware;
    ImGui::EndGroup();
}

// ---------- backup ----------

void PageBackup(const DeviceInfo& d) {
    PageHeader("Backup", "Copies partitions from the phone to " THIS_PC ". Nothing on the phone is changed.");
    if (d.mode != Mode::Android) Banner(icon::info, "With root, the backup runs in Android. Without root, the tool restarts the phone to Lineage recovery and copies from there.", Tone::Neutral);
    else if (d.suPresent) Banner(icon::check, "Root is installed. The phone will ask you to allow it.", Tone::Accent);
    else Banner(icon::warning, "No root found on " THIS_PHONE ". Use Lineage recovery.", Tone::Warn);
    Gap(14);
    Columns c = TwoColumns();
    ImVec2 top = ImGui::GetCursorScreenPos();
    BeginCard("what", c.left, 0);
    ImGui::SetCursorPos(ImVec2(ImGui::GetCursorPosX() + S(20), ImGui::GetCursorPosY() + S(16)));
    Text("What to back up", col::text, g_fonts.semibold, 14);
    Gap(8);
    Divider();
    CheckRow("bd", &g_bData, "Device data", "persist  modemst1  modemst2  fsg  fsc", "Unique to " THIS_PHONE, "", 0, 4, true);
    CheckRow("bf", &g_bFirmware, "Firmware", std::to_string(kFirmware.size()) + " firmware partitions of the active slot", "", "", 1, 4);
    CheckRow("bb", &g_bBoot, "Boot images", "boot, init_boot, vendor_boot, dtbo, recovery, vbmeta and more", "", "", 2, 4);
    CheckRow("bs", &g_bSystem, "System partitions", "system, vendor, product, odm and more", "", "Over 10 GB", 3, 4);
    EndCard();

    SideColumn(c, top);
    ImGui::BeginGroup();
    BeginCard("method", c.right);
    SectionLabel("METHOD");
    Gap(4);
    // Without root in Android, recovery is the only way that works.
    if (!g_backupMethodTouched && d.mode == Mode::Android) g_backupMethod = d.suPresent ? 0 : 1;
    if (Segmented("bm", {"Root in Android", "Lineage recovery"}, &g_backupMethod, AvailW())) g_backupMethodTouched = true;
    Gap(4);
    TextWrapped(g_backupMethod == 0 ? "Runs in Android. The phone asks you to allow root access."
                                    : "The phone restarts to Lineage recovery, the partitions are copied, then it starts Android.",
                col::text2, 12.5f);
    EndCard();
    Gap(12);
    BeginCard("dest", c.right);
    SectionLabel("SAVE TO");
    Gap(4);
    if (PathBox("folder", icon::folder, g_settings.backupDir, "Change", "No folder chosen")) {
        PickFolder(g_hwnd, L"Choose backup folder", [](const std::wstring& f) {
            g_settings.backupDir = Narrow(f);
            SaveSettings(g_settings);
        });
    }
    Gap(2);
    TextWrapped("A dated folder is created inside it. Free space is checked before copying.", col::text3, 12);
    EndCard();
    Gap(12);
    if (!PhoneReady(d)) {
        PhoneHint(d);
        Gap(8);
    }
    bool any = g_bData || g_bFirmware || g_bBoot || g_bSystem;
    bool can = g_toolsReady && PhoneReady(d) && any && !g_settings.backupDir.empty();
    if (Button("Start backup", Btn::Primary, c.right, can, 44)) g_confirm = Confirm::StartBackup;
    ImGui::EndGroup();
}

// ---------- restart modes ----------

void PageDevice(const DeviceInfo& d) {
    PageHeader("Restart modes", "Restart the phone into another mode. Each restart asks you to confirm.");
    PendingBanner();
    if (d.serials.size() > 1) {
        BeginCard("pick");
        Text("Several phones are connected. Choose the one to use.", col::text, g_fonts.semibold, 14);
        Gap(4);
        BeginCard("pl", 0, 0, col::card, col::line, 11);
        int count = (int)d.serials.size();
        for (int i = 0; i < count; i++) {
            const std::string& s = d.serials[i];
            bool unknown = std::find(d.unauthorized.begin(), d.unauthorized.end(), s) != d.unauthorized.end();
            std::string title = unknown ? "Phone not authorized" : "Xiaomi 17 Ultra";
            std::string sub = "Serial " + s + (unknown ? "  \xc2\xb7  allow USB debugging on it to see its model" : "");
            if (ListRow(s.c_str(), title, sub, s == d.serial, true, "", Tone::Neutral, i, count)) g_monitor.Select(s);
        }
        EndCard();
        EndCard();
        Gap(14);
    }
    struct T {
        const char* glyph;
        const char* title;
        const char* sub;
        Mode target;
    } tiles[] = {{icon::phone, "System", "Start Android", Mode::Android},
                 {icon::repair, "Recovery", "Lineage recovery", Mode::Recovery},
                 {icon::bolt, "Bootloader", "Fastboot for boot images and firmware", Mode::Bootloader},
                 {icon::layers, "FastbootD", "Fastboot for system partitions", Mode::FastbootD},
                 {icon::download, "Sideload", "Recovery ADB sideload", Mode::Sideload}};
    float total = ImGui::GetContentRegionAvail().x;
    int cols = total > S(820) ? 5 : total > S(480) ? 3 : 2;
    float gap = S(12);
    float w = (total - gap * (cols - 1)) / cols;
    float h = S(118);
    ImGui::PushFont(g_fonts.regular, 12.5f);
    for (auto& t : tiles) h = ImMax(h, S(78) + ImGui::CalcTextSize(t.sub, nullptr, false, w - S(32)).y + S(16));
    ImGui::PopFont();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int i = 0; i < 5; i++) {
        auto& t = tiles[i];
        if (i % cols) ImGui::SameLine(0, gap);
        bool current = d.mode == t.target;
        bool enabled = PhoneReady(d) && g_toolsReady && !current;
        ImGui::PushID(i);
        ImVec2 p = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("tile", ImVec2(w, h)) && enabled) {
            g_rebootTarget = t.target;
            g_rebootTitle = t.title;
            g_confirm = Confirm::Reboot;
        }
        bool hovered = ImGui::IsItemHovered() && enabled;
        ImGui::PopID();
        ImVec2 q(p.x + w, p.y + h);
        dl->AddRectFilled(p, q, current ? col::accentFaint : hovered ? col::raised : col::card, S(12));
        dl->AddRect(p, q, current ? col::accent : col::line, S(12));
        IconAt(dl, ImVec2(p.x + S(27), p.y + S(28)), t.glyph, 18, current ? col::accentText : enabled ? col::text2 : col::faint);
        if (current) {
            ImGui::SetCursorScreenPos(ImVec2(q.x - S(14) - PillWidth("Current"), p.y + S(17)));
            Pill("Current", Tone::AccentSolid);
        }
        ImGui::PushFont(g_fonts.semibold, 14.5f);
        dl->AddText(ImVec2(p.x + S(16), p.y + S(56)), enabled || current ? col::text : col::faint, t.title);
        ImGui::PopFont();
        ImGui::PushFont(g_fonts.regular, 12.5f);
        const char* sub = current ? "Current mode" : t.sub;
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(p.x + S(16), p.y + S(78)), enabled || current ? col::text2 : col::faint, sub, nullptr,
                    w - S(32));
        ImGui::PopFont();
        if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::SetCursorScreenPos(p);
        ImGui::Dummy(ImVec2(w, h));
    }
    Gap(18);
    if (!PhoneReady(d)) {
        PhoneHint(d);
        return;
    }
    std::vector<std::pair<std::string, std::string>> rows = {
        {"Model", "Xiaomi 17 Ultra (nezha)"},
        {"Serial", d.serial},
        {"Mode", ModeName(d.mode)},
        {"Active slot", Upper(d.slot)},
        {"ROM", RomName(d)},
        {"Security patch", d.securityPatch},
        {"Kernel", d.kernel.substr(0, d.kernel.find('-'))},
        {"Bootloader", d.unlocked == "yes" ? "Unlocked" : d.unlocked == "no" ? "Locked" : ""},
        {"Device type", DeviceType(d.region)}};
    if (d.mode == Mode::Android) {
        rows.push_back({"GApps", d.gapps ? "Installed" : "Not found"});
        rows.push_back({"Root", d.suPresent ? "Found" : "Not found"});
        rows.push_back({"Battery", d.battery >= 0 ? std::to_string(d.battery) + "%" : ""});
    }
    if (d.mode == Mode::Bootloader) rows.push_back({"Anti-rollback", d.anti});
    BeginCard("info", 0, 0);
    ImVec2 hp = ImGui::GetCursorScreenPos();
    float cw = AvailW();
    ImGui::SetCursorScreenPos(ImVec2(hp.x + S(20), hp.y + S(16)));
    Text("Phone details", col::text, g_fonts.semibold, 14);
    float copyW = ImMax(S(78), ButtonWidth("Copy", Btn::Secondary, icon::copy));
    ImGui::SetCursorScreenPos(ImVec2(hp.x + cw - S(20) - copyW, hp.y + S(10)));
    if (Button("Copy", Btn::Secondary, copyW, true, 30, icon::copy)) {
        std::string all;
        for (auto& r : rows) all += r.first + ": " + (r.second.empty() ? "Unknown" : r.second) + "\n";
        ImGui::SetClipboardText(all.c_str());
    }
    ImGui::SetCursorScreenPos(ImVec2(hp.x, hp.y + S(50)));
    Divider();
    KeyValueRows(rows, total > S(820) ? 3 : 2, {"Serial", "Security patch", "Kernel"});
    EndCard();
}

// ---------- settings ----------

constexpr float kRowButton = kMobile ? 36.0f : 32.0f;  // height of a button inside a settings row

void PageSettings() {
    PageHeader("Settings", "Changes are saved as you make them.");
    float w = ImMin(ImGui::GetContentRegionAvail().x, S(720));
    auto section = [](const char* label) {
        SectionLabel(label);
        Gap(4);
    };
    section("APPEARANCE");
    BeginCard("look", w, 18);
    {
        static const int uiSteps[] = {0, 100, 125, 150, 175, 200};
        static const int mobileSteps[] = {80, 90, 0, 110, 120};
        static const int textSteps[] = {90, 100, 110, 120};
        auto row = [&](const char* id, const char* title, const char* sub, const std::vector<std::string>& labels, const int* steps, int count,
                       int& value) {
            ImVec2 p = ImGui::GetCursorScreenPos();
            float rw = AvailW();
            int idx = 1;
            for (int i = 0; i < count; i++)
                if (steps[i] == value) idx = i;
            float segW = 0;
            ImGui::PushFont(g_fonts.medium, 13);
            for (auto& l : labels) segW += ImGui::CalcTextSize(l.c_str()).x + S(28);
            ImGui::PopFont();
            segW += S(6);
            ImGui::PushFont(g_fonts.medium, 13.5f);
            float titleW = ImGui::CalcTextSize(title).x;
            ImGui::PopFont();
            bool beside = titleW + S(24) + segW <= rw && rw - segW - S(24) >= S(200);
            ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(3)));
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + (beside ? rw - segW - S(24) : rw));
            Text(title, col::text, g_fonts.medium, 13.5f);
            ImGui::PushFont(g_fonts.regular, 12.5f);
            ImGui::PushStyleColor(ImGuiCol_Text, col::text3);
            ImGui::TextWrapped("%s", sub);
            ImGui::PopStyleColor();
            ImGui::PopFont();
            ImGui::PopTextWrapPos();
            ImGui::PopStyleVar();
            ImVec2 after = ImGui::GetCursorScreenPos();
            bool changed;
            if (beside) {
                ImGui::SetCursorScreenPos(ImVec2(p.x + rw - segW, p.y + S(2)));
                changed = Segmented(id, labels, &idx);
                ImGui::SetCursorScreenPos(ImVec2(after.x, ImMax(after.y, ImGui::GetItemRectMax().y + ImGui::GetStyle().ItemSpacing.y)));
                ImGui::Dummy(ImVec2(0, 0));
            } else {
                Gap(4);
                changed = Segmented(id, labels, &idx, segW > rw ? rw : 0);
            }
            if (changed && steps[idx] != value) {
                value = steps[idx];
                SaveSettings(g_settings);
                g_userScaleChanged = true;
            }
        };
        if (kMobile)
            row("uiscale", "Interface size", "Makes everything larger or smaller", {"80%", "90%", "100%", "110%", "120%"}, mobileSteps, 5, g_settings.uiScale);
        std::string windows = "Windows (" + std::to_string((int)(ui::g_dpi * 100 + 0.5f)) + "%)";
        if (!kMobile) row("uiscale", "Interface size", "Follows the Windows display scale. Pick a size to use it instead.",
            {windows, "100%", "125%", "150%", "175%", "200%"}, uiSteps, 6, g_settings.uiScale);
        Gap(6);
        Divider();
        Gap(6);
        row("fontscale", "Text size", "Makes text larger or smaller without changing the layout", {"Small", "Default", "Large", "Larger"}, textSteps, 4,
            g_settings.fontScale);
    }
    EndCard();
    Gap(18);

    section("UPDATES");
    BeginCard("upd", w, 18);
    if (ToggleRow("cos", &g_settings.checkOnStart, "Check for releases when the app starts",
                  kMobile ? "ROM, kernel and firmware releases from GitHub" : "ROM, kernel and firmware releases from GitHub, and platform tools from Google"))
        SaveSettings(g_settings);
    if (!kMobile) {  // adb and fastboot are part of the Android app
        Gap(14);
        Divider();
        Gap(14);
        // Platform tools: the installed version, and an update from Google when there is a newer stable release.
        bool newer = ToolsUpdateAvailable();
        std::string sub;
        ImU32 subColor = col::text3;
        if (g_toolsUpdating) sub = g_toolsStatus;
        else if (!g_toolsReady) sub = g_toolsStatus;
        else if (g_toolsChecking) sub = "Version " + g_tools.version + ". Checking Google for a newer release.";
        else if (newer) sub = "Version " + g_tools.version + " is installed. " + g_toolsLatest.version + " is available from Google.";
        else if (!g_toolsLatest.version.empty()) sub = "Version " + g_tools.version + ", the newest stable release.";
        else sub = "Version " + g_tools.version + ".";
        std::string note = !g_toolsUpdateError.empty() ? g_toolsUpdateError : !g_toolsCheckError.empty() && !g_toolsChecking ? g_toolsCheckError : "";
        std::string label = newer ? "Update to " + g_toolsLatest.version : g_toolsChecking ? "Checking" : g_toolsUpdating ? "Updating" : "Check now";
        Btn kind = newer ? Btn::Primary : Btn::Secondary;
        float rw = AvailW();
        float bw = ImMax(S(130), ButtonWidth(label.c_str(), kind));
        bool below = rw - bw - S(14) < S(200);
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::BeginGroup();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(3)));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + (below ? rw : rw - bw - S(14)));
        Text("Platform tools", col::text, g_fonts.medium, 13.5f);
        TextWrapped(sub, subColor, 12.5f);
        if (!note.empty()) TextWrapped(note, col::warn, 12.5f);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleVar();
        ImGui::EndGroup();
        ImVec2 after = ImGui::GetCursorScreenPos();
        float th = ImGui::GetItemRectSize().y;
        bool enabled = g_toolsReady && !g_toolsChecking && !g_toolsUpdating && !Busy();
        if (below) Gap(6);
        else ImGui::SetCursorScreenPos(ImVec2(p.x + rw - bw, p.y + ImMax(0.0f, (th - S(32)) / 2)));
        if (Button(label.c_str(), kind, bw, enabled, 32)) {
            if (newer) StartToolsUpdate();
            else CheckToolsUpdate(true);
        }
        if (!below) {
            ImGui::SetCursorScreenPos(ImVec2(after.x, ImMax(after.y, ImGui::GetItemRectMax().y + ImGui::GetStyle().ItemSpacing.y)));
            ImGui::Dummy(ImVec2(0, 0));
        }
    }
    EndCard();
    Gap(18);

    section("GAPPS");
    BeginCard("gapps", w, 14);
    float cw = AvailW();
    std::string sm = "The latest release for Android 17, downloaded and checked with its SHA-256.";
    std::string so = "A GApps ZIP from " THIS_PC ". It is sideloaded instead of MindTheGapps on every install.";
    if (ChoiceCard("mtg", "MindTheGapps", sm, g_settings.gappsSource == 0, cw, 0, "Recommended")) {
        g_settings.gappsSource = 0;
        SaveSettings(g_settings);
    }
    Gap(8);
    if (ChoiceCard("other", "Other", so, g_settings.gappsSource == 1, cw, 0)) {
        g_settings.gappsSource = 1;
        SaveSettings(g_settings);
    }
    if (g_settings.gappsSource == 1) {
        Gap(8);
        if (PathBox("gfile", icon::document, g_settings.gappsFile, "Choose file", "No file chosen. Installs with GApps cannot start without it.")) {
            PickFile(g_hwnd, L"Choose GApps", L"GApps ZIP", L"*.zip", [](const std::wstring& f) {
                g_settings.gappsFile = Narrow(f);
                SaveSettings(g_settings);
            });
        }
    }
    EndCard();
    Gap(18);

    section("FOLDERS");
    BeginCard("folders", w, 0);
    auto folderRow = [&](const char* id, const char* title, const std::wstring& path, bool last, std::function<void()> change) {
        ImGui::PushID(id);
        ImVec2 p = ImGui::GetCursorScreenPos();
        float rw = AvailW();
        float openW = ImMax(S(70), ButtonWidth("Open", Btn::Ghost)), changeW = ImMax(S(82), ButtonWidth("Change"));
        float btnW = kMobile ? changeW : openW + S(8) + changeW;
        bool below = rw - S(36) - btnW - S(10) < S(200);  // buttons under the path when it would get too narrow
        ImGui::SetCursorScreenPos(ImVec2(p.x + S(18), p.y + S(14)));
        ImGui::BeginGroup();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(3)));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + rw - S(36) - (below ? 0 : btnW + S(10)));
        Text(title, col::text, g_fonts.medium, 13.5f);
        Mono(Narrow(path), col::text3, 12);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleVar();
        ImGui::EndGroup();
        float th = ImGui::GetItemRectSize().y;
        float rowH = below ? th + S(28) + S(10) + S(kRowButton) : th + S(28);
        if (below) ImGui::SetCursorScreenPos(ImVec2(p.x + S(18), p.y + S(14) + th + S(10)));
        else ImGui::SetCursorScreenPos(ImVec2(p.x + rw - S(18) - btnW, p.y + (rowH - S(kRowButton)) / 2));
        if (!kMobile) {
            if (Button("Open", Btn::Ghost, openW, true, 32)) OpenFolder(path);
            ImGui::SameLine(0, S(8));
        }
        if (Button("Change", Btn::Secondary, changeW, true, 32)) change();
        if (!last) ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y + rowH), ImVec2(p.x + rw, p.y + rowH), col::divider);
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + rowH));
        ImGui::Dummy(ImVec2(rw, 0));
        ImGui::PopID();
    };
    folderRow("dl", "Downloads", DownloadDir(g_settings), false, [] {
        PickFolder(g_hwnd, L"Choose download folder", [](const std::wstring& f) {
            g_settings.downloadDir = Narrow(f);
            SaveSettings(g_settings);
        });
    });
    {
        // Downloaded releases, kept so the next install does not download them again.
        if (ImGui::GetTime() - g_downloadsMeasured > 5) {
            g_downloadsSize = DownloadsSize(g_settings);
            g_downloadsMeasured = ImGui::GetTime();
        }
        ImGui::PushID("clear");
        ImVec2 p = ImGui::GetCursorScreenPos();
        float rw = AvailW();
        float bw = ImMax(S(130), ButtonWidth("Clear downloads"));
        bool below = rw - S(36) - bw - S(10) < S(200);
        ImGui::SetCursorScreenPos(ImVec2(p.x + S(18), p.y + S(14)));
        ImGui::BeginGroup();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(3)));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + rw - S(36) - (below ? 0 : bw + S(10)));
        Text("Downloaded releases", col::text, g_fonts.medium, 13.5f);
        TextWrapped(g_downloadsSize ? FormatBytes(g_downloadsSize) + ". Reused by the next install of the same release." : "Nothing downloaded.", col::text3, 12.5f);
        if (!g_clearError.empty()) TextWrapped(g_clearError, col::warn, 12.5f);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleVar();
        ImGui::EndGroup();
        float th = ImGui::GetItemRectSize().y;
        float rowH = below ? th + S(28) + S(10) + S(kRowButton) : th + S(28);
        if (below) ImGui::SetCursorScreenPos(ImVec2(p.x + S(18), p.y + S(14) + th + S(10)));
        else ImGui::SetCursorScreenPos(ImVec2(p.x + rw - S(18) - bw, p.y + (rowH - S(kRowButton)) / 2));
        if (Button("Clear downloads", Btn::Secondary, bw, g_downloadsSize > 0, 32)) g_confirm = Confirm::ClearDownloads;
        ImGui::GetWindowDrawList()->AddLine(ImVec2(p.x, p.y + rowH), ImVec2(p.x + rw, p.y + rowH), col::divider);
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + rowH));
        ImGui::Dummy(ImVec2(rw, 0));
        ImGui::PopID();
    }
    folderRow("bk", "Backups", g_settings.backupDir.empty() ? std::wstring(L"Not chosen yet") : Widen(g_settings.backupDir), true, [] {
        PickFolder(g_hwnd, L"Choose backup folder", [](const std::wstring& f) {
            g_settings.backupDir = Narrow(f);
            SaveSettings(g_settings);
        });
    });
    EndCard();
    Gap(18);

    section("EXPERT");
    BeginCard("expert", w, 18);
    if (ToggleRow("expert", &g_settings.expert, "Expert settings", "")) SaveSettings(g_settings);
    if (g_settings.expert) {
        bool has = !g_settings.extraZip.empty();
        Gap(14);
        Divider();
        Gap(14);
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(3)));
        Text("Additional ZIP", col::text, g_fonts.medium, 13.5f);
        TextWrapped("A ZIP that recovery can install, such as a root method or a mod. It is sideloaded after GApps, before Android starts. "
                    "The flasher keeps its own copy.",
                    col::text3, 12.5f);
        ImGui::PopStyleVar();
        Gap(8);
        if (PathBox("xzip", icon::package, g_importing ? "Importing" : g_settings.extraZip, has ? "Replace" : "Import ZIP", "No ZIP imported", false) &&
            !g_importing)
            PickFile(g_hwnd, L"Choose a ZIP", L"ZIP or APK", L"*.zip;*.apk", [](const std::wstring& f) { ImportExtraZip(f); });
        if (!g_importError.empty()) {
            Gap(6);
            TextWrapped(g_importError, col::warn, 12.5f);
        }
        if (has && !g_importing) {
            Gap(8);
            if (Button("Remove", Btn::Secondary, ImMax(S(96), ButtonWidth("Remove")), true, kRowButton)) {
                DeleteExtraZip();
                g_settings.extraZip.clear();
                g_importError.clear();
                SaveSettings(g_settings);
                Diag("Additional ZIP removed");
            }
        }
    }
    EndCard();
    Gap(18);

    section("DIAGNOSTICS");
    BeginCard("diag", w, 18);
    ImVec2 p = ImGui::GetCursorScreenPos();
    float rw = AvailW();
    float logsW = ImMax(S(146), ButtonWidth(kLogsButton));
    bool below = rw - logsW - S(14) < S(200);
    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(3)));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + (below ? rw : rw - logsW - S(14)));
    Text("Session logs", col::text, g_fonts.medium, 13.5f);
    ImGui::PushFont(g_fonts.regular, 12.5f);
    ImGui::PushStyleColor(ImGuiCol_Text, col::text3);
    ImGui::TextWrapped("Phone state, every command and its output. The newest 30 logs are kept.");
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::PopTextWrapPos();
    ImGui::PopStyleVar();
    ImGui::EndGroup();
    ImVec2 after = ImGui::GetCursorScreenPos();
    if (below) {
        Gap(6);
        if (Button(kLogsButton, Btn::Secondary, logsW, true, 32)) OpenLogs();
    } else {
        ImGui::SetCursorScreenPos(ImVec2(p.x + rw - logsW, p.y + S(4)));
        if (Button(kLogsButton, Btn::Secondary, logsW, true, 32)) OpenLogs();
        ImGui::SetCursorScreenPos(after);
        ImGui::Dummy(ImVec2(0, 0));
    }
    EndCard();
    Gap(18);

    section("ABOUT");
    BeginCard("about", w, 0);
    int link = KeyValueRows({{"App version", kAppVersion},
                      {"Made by", "JohnTheFarm3r"},
                      {"Source code", "github.com/JohnTheFarm3r/nezha-flasher"},
                      {"Support", "ko-fi.com/johnthefarmer"},
                      {kMobile ? "adb and fastboot" : "Platform tools", !g_toolsReady ? g_toolsStatus : kMobile ? g_tools.version : g_tools.version + ", signed by Google"},
                      {"License", "GPL-3.0"}},
                     1, {"App version"}, 44, {"Source code", "Support"});
    if (link == 2) OpenUrl("https://github.com/JohnTheFarm3r/nezha-flasher");
    if (link == 3) OpenUrl(kKofiUrl);
    EndCard();
    Gap(8);
}

// ---------- progress ----------

void StepDot(ImDrawList* dl, ImVec2 c, StepState st, int n) {
    float r = S(11);
    switch (st) {
        case StepState::Done:
            dl->AddCircleFilled(c, r, col::accent);
            IconAt(dl, c, icon::check, 10, col::onAccent);
            break;
        case StepState::Running: {
            dl->AddCircle(c, r - S(1), col::accentSoft, 0, S(2));
            float t = (float)ImGui::GetTime() * 5;
            dl->PathArcTo(c, r - S(1), t, t + 1.8f, 14);
            dl->PathStroke(col::accent, 0, S(2));
            break;
        }
        case StepState::Failed:
            dl->AddCircleFilled(c, r, col::danger);
            IconAt(dl, c, icon::cross, 9, col::onDanger);
            break;
        default: {
            dl->AddCircle(c, r - S(0.75f), col::border, 0, S(1.5f));
            std::string s = std::to_string(n);
            ImGui::PushFont(g_fonts.semibold, 11);
            dl->AddText(ImVec2(IM_ROUND(c.x - ImGui::CalcTextSize(s.c_str()).x / 2), TextTopFor(c.y)), st == StepState::Skipped ? col::faint : col::text3,
                        s.c_str());
            ImGui::PopFont();
        }
    }
}

void JobView() {
    JobSnapshot s = g_job->Snapshot();
    float actionW = ImMax(S(110), ImMax(ButtonWidth("Cancelling"), ButtonWidth("Close")));
    bool closed = false;
    HeaderWithAction(s.title, s.running ? (kMobile ? "Keep the phone connected and this app open." : "Keep the phone connected.") : s.success ? "Done." : "Stopped.", actionW, [&] {
        if (s.running) {
            if (Button(g_job->cancel ? "Cancelling" : "Cancel", Btn::Secondary, actionW, s.cancellable && !g_job->cancel, 36)) {
                g_job->cancel = true;
                Diag("User pressed Cancel");
            }
        } else if (Button("Close", Btn::Secondary, actionW, true, 36)) {
            closed = true;
        }
    });
    if (closed) {
        g_job.reset();
        g_hasPending = LoadPendingFlash(g_pending);
        return;
    }

    int curIdx = -1, failIdx = -1;
    for (size_t i = 0; i < s.steps.size(); i++) {
        if (s.steps[i].state == StepState::Running) curIdx = (int)i;
        if (s.steps[i].state == StepState::Failed) failIdx = (int)i;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (s.running) {
        BeginCard("now", 0, 22);
        const Step* cur = curIdx >= 0 ? &s.steps[curIdx] : nullptr;
        ImVec2 p = ImGui::GetCursorScreenPos();
        float w = AvailW();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(3)));
        Text(cur ? "Step " + std::to_string(curIdx + 1) + " of " + std::to_string(s.steps.size()) : "Starting", col::text3, nullptr, 12);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w - S(90));  // room for the percentage
        ImGui::PushFont(g_fonts.semibold, 18);
        ImGui::TextWrapped("%s", cur ? cur->title.c_str() : "Preparing");
        ImGui::PopFont();
        ImGui::PopTextWrapPos();
        ImGui::PopStyleVar();
        if (cur && cur->progress >= 0) {
            char pct[16];
            snprintf(pct, sizeof(pct), "%d%%", (int)(cur->progress * 100));
            ImGui::PushFont(g_fonts.semibold, 30);
            float pw = ImGui::CalcTextSize(pct).x;
            dl->AddText(ImVec2(p.x + w - pw, p.y + S(2)), col::text, pct);
            ImGui::PopFont();
        }
        Gap(8);
        ProgressBar(cur ? cur->progress : -1);
        Gap(4);
        if (cur && !cur->detail.empty()) Mono(cur->detail, col::text2, 12.5f);
        if (!s.hint.empty()) {
            Gap(4);
            Banner(icon::info, s.hint, Tone::Warn);
        }
        if (!s.prompt.empty()) {
            Gap(4);
            Banner(s.choices.empty() ? icon::usb : icon::warning, s.prompt, Tone::Warn);
            Gap(6);
            if (s.choices.empty()) {
                if (Button("Check again", Btn::Primary)) g_job->Answer(true);
                ImGui::SameLine(0, S(8));
                if (Button("Stop", Btn::Secondary)) g_job->Answer(false);
            } else {
                // Side by side while they fit, else one under the other.
                float avail = AvailW(), used = 0;
                for (size_t i = 0; i < s.choices.size(); i++) {
                    Btn kind = i == 0 ? Btn::Primary : Btn::Secondary;
                    float bw = ButtonWidth(s.choices[i].c_str(), kind);
                    bool beside = i > 0 && used + S(8) + bw <= avail;
                    if (beside) ImGui::SameLine(0, S(8));
                    used = beside ? used + S(8) + bw : bw;
                    if (Button(s.choices[i].c_str(), kind, bw)) g_job->Choose((int)i);
                }
            }
        } else if (!s.cancellable && !(s.hintReplug && !s.hint.empty())) {
            Gap(4);
            Banner(icon::usb, kMobile ? "The phone is being written. Do not unplug it, close this app or turn off the screen. It could be left unable to start (soft bricked)."
                                      : "The phone is being written. Do not unplug it.", Tone::Warn);
        }
        EndCard();
    } else {
        bool ok = s.success;
        BeginCard("result", 0, 22, col::card, ok ? col::accentEdge : col::dangerEdge);
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImVec2 c(p.x + S(20), p.y + S(20));
        dl->AddCircleFilled(c, S(20), ok ? col::accentSoft : IM_COL32(0xf2, 0x71, 0x6b, 36));
        IconAt(dl, c, ok ? icon::check : icon::cross, 15, ok ? col::accentText : col::dangerText);
        ImGui::SetCursorScreenPos(ImVec2(p.x + S(56), p.y));
        ImGui::BeginGroup();
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + AvailW());
        if (ok) {
            Text("Finished", col::text, g_fonts.semibold, 18);
            if (!s.resultNote.empty()) TextWrapped(s.resultNote, col::text2, 13.5f);
            Gap(6);
            if (Button("Back to overview", Btn::Primary)) {
                g_job.reset();
                g_hasPending = LoadPendingFlash(g_pending);
                g_page = Page::Home;
                ImGui::PopTextWrapPos();
                ImGui::EndGroup();
                EndCard();
                return;
            }
        } else {
            Text(failIdx >= 0 ? "Stopped at " + s.steps[failIdx].title : "Stopped", col::text, g_fonts.semibold, 18);
            TextWrapped(s.error, col::dangerBody, 13.5f);
            TextWrapped("Everything that happened is saved in the diagnostics log.", col::text2, 12.5f);
            Gap(6);
            bool retried = false;
            if (g_retry) {
                if (Button("Retry from the start", Btn::Primary)) retried = true;
                if (ImGui::GetItemRectMax().x + S(8) + ButtonWidth(kLogsButton) <= ImGui::GetCursorScreenPos().x + AvailW()) ImGui::SameLine(0, S(8));
            }
            if (Button(kLogsButton)) OpenLogs();
            if (retried) g_retry();
        }
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
        EndCard();
    }
    Gap(18);

    // Steps and log
    float total = ImGui::GetContentRegionAvail().x;
    bool stacked = total < S(640);
    float left = stacked ? total : ImClamp(total * 0.36f, S(280), S(340));
    float right = stacked ? total : total - left - S(18);
    float h = ImMax(ImGui::GetContentRegionAvail().y - S(2), S(240));
    ImVec2 top = ImGui::GetCursorScreenPos();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, col::card);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(18), S(18)));
    ImGui::BeginChild("steps", ImVec2(left, stacked ? 0 : h), ImGuiChildFlags_AlwaysUseWindowPadding | (stacked ? ImGuiChildFlags_AutoResizeY : 0));
    ImDrawList* sdl = ImGui::GetWindowDrawList();
    for (size_t i = 0; i < s.steps.size(); i++) {
        auto& st = s.steps[i];
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImVec2 c(p.x + S(11), p.y + S(11));
        ImGui::SetCursorScreenPos(ImVec2(p.x + S(34), p.y + S(1)));
        ImGui::BeginGroup();
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(2)));
        ImU32 tc = st.state == StepState::Pending ? col::text3 : st.state == StepState::Skipped ? col::faint : st.state == StepState::Failed ? col::dangerText : col::text;
        Text(st.title, tc, g_fonts.medium, 13);
        if (!st.detail.empty() && st.state != StepState::Running) TextWrapped(st.detail, col::text3, 12, g_fonts.regular);
        ImGui::PopStyleVar();
        ImGui::EndGroup();
        float bottom = ImMax(ImGui::GetItemRectMax().y, p.y + S(22)) + S(12);
        if (i + 1 < s.steps.size())
            sdl->AddLine(ImVec2(c.x, c.y + S(13)), ImVec2(c.x, bottom + S(-2)), st.state == StepState::Done ? col::accentEdge : col::line, S(2));
        StepDot(sdl, c, st.state, (int)i + 1);
        ImGui::SetCursorScreenPos(ImVec2(p.x, bottom));
        ImGui::Dummy(ImVec2(0, 0));
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    float stepsH = stacked ? ImGui::GetItemRectSize().y : h;
    dl->AddRect(top, ImVec2(top.x + left, top.y + stepsH), col::line, S(12));

    ImVec2 lt(top.x + left + S(18), top.y);
    if (stacked) {
        // The log goes under the steps and fills the rest of the page, at least 260 high.
        lt = ImVec2(top.x, top.y + stepsH + S(14));
        h = ImMax(ImGui::GetContentRegionAvail().y - stepsH - S(16), S(260));
    }
    dl->AddRectFilled(lt, ImVec2(lt.x + right, lt.y + h), col::logBg, S(12));
    dl->AddRect(lt, ImVec2(lt.x + right, lt.y + h), col::line, S(12));
    ImGui::SetCursorScreenPos(ImVec2(lt.x + S(16), lt.y + S(14)));
    SectionLabel("LOG");
    float copyW = ImMax(S(92), ButtonWidth("Copy log"));
    ImGui::SetCursorScreenPos(ImVec2(lt.x + right - S(14) - copyW, lt.y + S(8)));
    if (kMobile) ImGui::SetCursorScreenPos(ImVec2(lt.x + right - S(8) - copyW, lt.y + S(4)));
    if (Button("Copy log", Btn::Secondary, copyW, true, 28)) {
        std::string all;
        for (auto& l : s.log) all += l + "\n";
        ImGui::SetClipboardText(all.c_str());
    }
    dl->AddLine(ImVec2(lt.x, lt.y + S(44)), ImVec2(lt.x + right, lt.y + S(44)), col::divider);
    ImGui::SetCursorScreenPos(ImVec2(lt.x + 1, lt.y + S(45)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(16), S(12)));
    ImGui::BeginChild("log", ImVec2(right - 2, h - S(46)), ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_HorizontalScrollbar);
    ImGui::PushFont(g_fonts.mono, 12);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(3)));
    for (auto& l : s.log) {
        ImU32 c = StartsWith(l, "Error") ? col::dangerText : StartsWith(l, " ") ? col::text2 : col::text;
        ImGui::PushStyleColor(ImGuiCol_Text, c);
        ImGui::TextUnformatted(l.c_str());
        ImGui::PopStyleColor();
    }
    if (s.running && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - S(40)) ImGui::SetScrollHereY(1.0f);
    ImGui::PopStyleVar();
    ImGui::PopFont();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::SetCursorScreenPos(ImVec2(top.x, lt.y + h));
    ImGui::Dummy(ImVec2(total, 0));
}

// ---------- update notice ----------

// True when the release's files are complete in the downloads folder.
bool Downloaded(const Release& r) {
    std::wstring dir = DownloadDir(g_settings) + SEP + Widen(r.tag) + SEP;
    auto& m = r.manifest;
    if (m.package.size && FileSize(dir + Widen(m.package.name)) == m.package.size) return true;
    bool parts = !m.parts.empty(), images = !m.images.empty();
    for (auto& p : m.parts) parts = parts && FileSize(dir + Widen(p.name)) == p.size;
    for (auto& im : m.images) images = images && FileSize(dir + L"images" SEP + Widen(im.file)) == im.size;
    return parts || images;
}

// Keeps the LineageOS build and kernel read from the phone, for the times it is not connected or cannot tell.
void RememberPhone(const DeviceInfo& d) {
    if (d.serial.empty()) return;
    if (d.os == "lineage" && !d.romBuild.empty()) {
        if (d.serial == g_notice.serial && d.romBuild == g_notice.romBuild && d.kernel == g_notice.kernel) return;
        g_notice.serial = d.serial;
        g_notice.romBuild = d.romBuild;
        g_notice.kernel = d.kernel;
    } else if (d.os == "hyperos" && d.serial == g_notice.serial) {
        g_notice.serial.clear();
        g_notice.romBuild.clear();
        g_notice.kernel.clear();
    } else {
        return;
    }
    SaveNoticeState(g_notice);
}

// The releases the notice names: the newest stable ROM and kernel, and a beta newer than those, when they are an
// update for the phone. A phone that is not connected or cannot tell counts with what was last read from it.
// With no phone read yet, a release counts when it was published after the notice was first used.
// A release is named once, and not at all when it is downloaded already.
std::vector<const Release*> NoticeReleases(const DeviceInfo& d) {
    std::vector<const Release*> out;
    if (d.os == "hyperos") return out;  // LineageOS is not installed, so nothing is an update
    DeviceInfo phone = d;
    bool known = d.os == "lineage" && !d.romBuild.empty();
    if (!known && !g_notice.romBuild.empty() && (d.serial.empty() || d.serial == g_notice.serial)) {
        phone.serial = g_notice.serial;
        phone.romBuild = g_notice.romBuild;
        phone.kernel = g_notice.kernel;
        known = true;
    }
    auto roms = ReleasesOf(ReleaseKind::Rom), kernels = ReleasesOf(ReleaseKind::Kernel);
    const Release* candidates[] = {roms.empty() ? nullptr : roms[0], kernels.empty() ? nullptr : kernels[0], NewBeta(ReleaseKind::Rom),
                                   NewBeta(ReleaseKind::Kernel)};
    for (const Release* r : candidates) {
        if (!r || !r->manifest.valid || Contains(g_notice.shown, r->tag) || Downloaded(*r)) continue;
        bool news = !known ? r->publishedAt > g_notice.since
                    : r->kind == ReleaseKind::Rom ? NewerBuild(r->manifest.build, phone.romBuild)
                                                  : KernelUpdate(*r, phone);
        if (news) out.push_back(r);
    }
    return out;
}

// Opens the notice when a release check or the phone brings something new. It waits until phones were looked for
// once, so a connected phone that is up to date gets none.
void CheckNotice(const DeviceInfo& d) {
    RememberPhone(d);
    if (!g_releaseRound || (!g_monitor.Polled() && g_toolsError.empty())) return;
    std::string key = std::to_string(g_releaseRound) + "|" + d.serial + "|" + d.os + "|" + d.romBuild + "|" + d.kernel;
    if (key == g_noticeKey) return;
    g_noticeKey = key;
    auto news = NoticeReleases(d);
    if (news.empty()) return;
    // Tags of releases that are gone are dropped, so the list stays short.
    auto listed = [](const std::string& tag) {
        for (auto& r : g_releases)
            if (r.tag == tag) return true;
        return false;
    };
    auto& shown = g_notice.shown;
    shown.erase(std::remove_if(shown.begin(), shown.end(), [&](const std::string& t) { return !listed(t); }), shown.end());
    g_noticeTags.clear();
    std::string names;
    for (const Release* r : news) {
        g_noticeTags.push_back(r->tag);
        shown.push_back(r->tag);
        names += " " + r->tag;
    }
    SaveNoticeState(g_notice);
    Diag("Update notice shown for" + names);
    g_confirm = Confirm::UpdateNotice;
}

// ---------- confirmation dialogs ----------

// Line across the whole dialog, past its padding.
void DialogDivider() {
    ImVec2 p = ImGui::GetCursorScreenPos();
    float x0 = ImGui::GetWindowPos().x, x1 = x0 + ImGui::GetWindowWidth();
    ImGui::GetWindowDrawList()->AddLine(ImVec2(x0, p.y), ImVec2(x1, p.y), col::divider);
    ImGui::Dummy(ImVec2(0, 1));
}

// Icon tile, title, and the phone the action is for.
std::string PhoneLine(const DeviceInfo& d) {
    return "Xiaomi 17 Ultra  \xc2\xb7  " + d.serial + (d.slot.empty() ? "" : "  \xc2\xb7  Slot " + Upper(d.slot));
}

void DialogHeader(const char* glyph, const std::string& title, const std::string& sub, bool danger) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float t = S(40);
    dl->AddRectFilled(p, ImVec2(p.x + t, p.y + t), danger ? col::dangerSoft : col::accentFaint, S(10));
    dl->AddRect(p, ImVec2(p.x + t, p.y + t), danger ? col::dangerEdge : col::accentEdge, S(10));
    IconAt(dl, ImVec2(p.x + t / 2, p.y + t / 2), glyph, 17, danger ? col::dangerText : col::accentText);
    ImGui::SetCursorScreenPos(ImVec2(p.x + t + S(14), p.y + S(1)));
    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(2)));
    Text(title, col::text, g_fonts.semibold, 17);
    if (kMobile) TextWrapped(sub, col::text3, 12.5f);
    else Text(sub, col::text3, nullptr, 12.5f);
    ImGui::PopStyleVar();
    ImGui::EndGroup();
    ImGui::SetCursorScreenPos(ImVec2(p.x, ImMax(p.y + t, ImGui::GetItemRectMax().y)));
    ImGui::Dummy(ImVec2(0, 0));
}

// What the action uses: labels on the left, values on the right, one row each.
void DialogTable(const std::vector<std::pair<std::string, std::string>>& rows) {
    if (rows.empty()) return;
    float w = AvailW();
    ImGui::PushFont(g_fonts.regular, 12.5f);
    float labelW = S(72);
    for (auto& r : rows) labelW = ImMax(labelW, ImGui::CalcTextSize(r.first.c_str()).x);
    ImGui::PopFont();
    labelW += S(20);
    float padX = S(14), padY = S(10);
    float valueW = w - padX * 2 - labelW;
    ImVec2 start = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
    float y = start.y;
    for (size_t i = 0; i < rows.size(); i++) {
        ImGui::PushFont(g_fonts.medium, 13.5f);
        float vh = ImGui::CalcTextSize(rows[i].second.c_str(), nullptr, false, valueW).y;
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(start.x + padX + labelW, y + padY), col::text, rows[i].second.c_str(), nullptr, valueW);
        float lineH = ImGui::GetFontSize();
        ImGui::PopFont();
        ImGui::PushFont(g_fonts.regular, 12.5f);
        dl->AddText(ImVec2(start.x + padX, y + padY + (lineH - ImGui::GetFontSize()) / 2 + S(1)), col::text3, rows[i].first.c_str());
        ImGui::PopFont();
        y += vh + padY * 2;
        if (i + 1 < rows.size()) dl->AddLine(ImVec2(start.x + padX, y), ImVec2(start.x + w - padX, y), col::line);
    }
    dl->ChannelsSetCurrent(0);
    dl->AddRectFilled(start, ImVec2(start.x + w, y), col::side, S(10));
    dl->AddRect(start, ImVec2(start.x + w, y), col::line, S(10));
    dl->ChannelsMerge();
    ImGui::Dummy(ImVec2(w, y - start.y));
}

// One line of what happens during the action, with an icon.
void DialogNote(const char* glyph, const std::string& text, ImU32 iconColor, ImU32 textColor) {
    ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos(ImVec2(p.x + S(28), p.y));
    ImGui::BeginGroup();
    TextWrapped(text, textColor, 13);
    ImGui::EndGroup();
    ImGui::PushFont(g_fonts.regular, 13);
    float firstLine = ImGui::GetFontSize();
    ImGui::PopFont();
    IconAt(ImGui::GetWindowDrawList(), ImVec2(p.x + S(9), p.y + firstLine / 2 + S(1)), glyph, 14, iconColor);
}

bool EraseInput(const char* id) {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(6)));
    Text("Type ERASE to continue", col::text2, nullptr, 12.5f);
    ImGui::SetNextItemWidth(-1);
    bool typed = strcmp(g_eraseBuf, "ERASE") == 0;
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
    ImGui::PushStyleColor(ImGuiCol_Border, typed ? col::danger : col::border);
    ImGui::PushFont(g_fonts.mono, 14);
    ImGui::InputText(id, g_eraseBuf, sizeof(g_eraseBuf), ImGuiInputTextFlags_CharsUppercase);
    if (kMobile && ImGui::IsItemActive()) ImGui::SetScrollHereY(1.0f);  // stays in view above the keyboard
    ImGui::PopFont();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    return strcmp(g_eraseBuf, "ERASE") == 0;
}

// Right-aligned pair of buttons at the bottom of a dialog. Returns 1 for the first, 2 for the second.
int DialogButtons(const char* cancel, const char* ok, Btn kind, bool okEnabled) {
    Gap(18);
    DialogDivider();
    Gap(16);
    ImGui::PushFont(g_fonts.semibold, 13.5f);
    float w1 = ImGui::CalcTextSize(cancel).x + S(32), w2 = ImGui::CalcTextSize(ok).x + S(36);
    ImGui::PopFont();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + AvailW() - w1 - w2 - S(10));
    int r = 0;
    if (Button(cancel, Btn::Secondary, w1)) r = 1;
    ImGui::SameLine(0, S(10));
    if (Button(ok, kind, w2, okEnabled)) r = 2;
    return r;
}

// How the chosen action restarts the phone, from its current mode. Matches the steps in flows.cpp.
std::string RestartNote(const DeviceInfo& d, Confirm which) {
    bool inRecovery = d.mode == Mode::Recovery || d.mode == Mode::Sideload;
    bool inBootloader = d.mode == Mode::Bootloader;
    bool gapps = g_gappsOn && which != Confirm::StartKernel;  // kernel installs never include GApps
    bool extra = ExtraZipUsed();
    std::string then = gapps && extra ? ", then to Lineage recovery to install GApps and the additional ZIP, then starts Android."
                       : gapps        ? ", then to Lineage recovery to install GApps, then starts Android."
                       : extra        ? ", then to Lineage recovery to install the additional ZIP, then starts Android."
                                      : ", then starts Android.";
    switch (which) {
        case Confirm::StartBackup:
            if (g_backupMethod == 0) return "";
            return inRecovery ? "The phone is already in recovery. Android is started when the copy is done."
                              : "The phone restarts to Lineage recovery for the copy, then starts Android.";
        case Confirm::StartGapps:
            return inRecovery ? "The phone is already in recovery. Android is started when GApps are installed."
                              : "The phone restarts to Lineage recovery, then starts Android.";
        case Confirm::StartFirmware:
            return inBootloader ? "The phone is already in the bootloader and stays there afterwards."
                                : "The phone restarts to the bootloader and stays there afterwards.";
        case Confirm::StartKernel:
        case Confirm::StartLocal:
            if (which == Confirm::StartLocal && g_localKind == 0) break;
            {
                bool logical = false;
                if (which == Confirm::StartKernel) {
                    auto kernels = InstallList(ReleaseKind::Kernel);
                    logical = g_kernelSel < (int)kernels.size() && !ImagesOf(kernels[g_kernelSel], kLogical).empty();
                } else {
                    for (auto& p : LocalImages(g_localPath))
                        if (Contains(kLogical, p)) logical = true;
                }
                return std::string(inBootloader ? "The phone is already in the bootloader" : "The phone restarts to the bootloader") +
                       (logical ? ", then to fastbootd for the system partitions" : "") + then;
            }
        default: break;
    }
    return std::string(inBootloader ? "The phone is already in the bootloader for the flash" : "The phone restarts to the bootloader for the flash") + then;
}

// The beta an install confirmation is about to flash, null when it is a stable release.
const Release* BetaToInstall(Confirm which) {
    bool rom = which == Confirm::StartFirst || which == Confirm::StartRom;
    if (!rom && which != Confirm::StartKernel) return nullptr;
    auto list = InstallList(rom ? ReleaseKind::Rom : ReleaseKind::Kernel);
    int sel = rom ? g_romSel : g_kernelSel;
    return sel < (int)list.size() && list[sel]->beta ? list[sel] : nullptr;
}

void ConfirmDialog(const DeviceInfo& d) {
    if (g_confirm == Confirm::None) return;
    // A beta is confirmed twice: its warning first, then the install. A list refresh can change the selection
    // while a dialog is open, so the accepted warning only counts for the release it was shown for.
    if (g_confirm == Confirm::BetaWarning) g_confirm = g_betaNext;
    const Release* beta = BetaToInstall(g_confirm);
    if (beta && g_betaAccepted != beta->tag) {
        g_betaNext = g_confirm;
        g_confirm = Confirm::BetaWarning;
    }
    if (!ImGui::IsPopupOpen("confirm")) ImGui::OpenPopup("confirm");
    ImGuiViewport* vp = ImGui::GetMainViewport();
    float areaTop = vp->Pos.y, areaH = vp->Size.y;
#ifdef __ANDROID__
    areaTop += mobile::g_safeTop;
    areaH -= mobile::g_safeTop + ImMax(mobile::g_safeBottom, mobile::g_keyboard);
#endif
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x / 2, areaTop + areaH / 2), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    float dw = ImMin(S(g_confirm == Confirm::Reboot ? 400.0f : g_confirm == Confirm::Changelog ? 560.0f : 460.0f), vp->Size.x - S(32));
    ImGui::SetNextWindowSize(ImVec2(dw, 0));
    ImGui::SetNextWindowSizeConstraints(ImVec2(dw, 0), ImVec2(dw, areaH - S(32)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(24), S(22)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, S(16));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1);
    ImGui::PushStyleColor(ImGuiCol_PopupBg, col::card);
    ImGui::PushStyleColor(ImGuiCol_Border, col::border);
    if (ImGui::BeginPopupModal("confirm", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize)) {
        auto close = [] {
            g_confirm = Confirm::None;
            g_betaAccepted.clear();
            ImGui::CloseCurrentPopup();
        };
#ifdef __ANDROID__
        if (g_closeDialog) {  // Android's back gesture
            g_closeDialog = false;
            close();
            ImGui::EndPopup();
            ImGui::PopStyleColor(2);
            ImGui::PopStyleVar(3);
            return;
        }
#endif
        if (g_confirm == Confirm::ToolUpdate) {
            DialogHeader(icon::download, "Flasher update available", "Version " + g_toolUpdate.version + ", you have " + kAppVersion, false);
            Gap(16);
            TextWrapped("Download the new version before you go on. It may contain fixes or changes the flasher needs to work correctly.",
                        col::text2, 13.5f);
            int r = DialogButtons("Close flasher", "Open release page", Btn::Primary, true);
#ifdef __ANDROID__
            if (r == 1) mobile::Quit();
#else
            if (r == 1) PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
#endif
            if (r == 2) OpenUrl(g_toolUpdate.url.c_str());
        } else if (g_confirm == Confirm::UpdateNotice) {
            std::vector<std::pair<std::string, std::string>> rows;
            const Release* first = nullptr;
            bool stable = false, betas = false;
            for (auto& tag : g_noticeTags)
                for (auto& r : g_releases) {
                    if (r.tag != tag) continue;
                    bool rom = r.kind == ReleaseKind::Rom;
                    rows.push_back({r.beta ? (rom ? "Beta ROM" : "Beta kernel") : rom ? "ROM" : "Kernel", ReleaseLabel(r)});
                    (r.beta ? betas : stable) = true;
                    if (!first) first = &r;
                }
            if (!first) {
                close();  // the releases are gone from the list
            } else {
                std::string have = d.os == "lineage" ? RomName(d) : "";
                DialogHeader(icon::download, stable && betas ? "Update and beta update available" : betas ? "Beta update available" : "Update available",
                             have.empty() ? "Published " + first->published : THIS_PHONE_CAP " has " + have, false);
                Gap(18);
                DialogTable(rows);
                int r = DialogButtons("Later", "Go to Install", Btn::Primary, true);
                if (r == 1 || ImGui::IsKeyPressed(ImGuiKey_Escape)) close();
                if (r == 2) {
                    OpenInstall(first);
                    close();
                }
            }
        } else if (g_confirm == Confirm::StopJob) {
            JobSnapshot s = g_job->Snapshot();
            bool writing = !s.cancellable;
            DialogHeader(icon::warning, writing ? "Stop flashing?" : "Stop and close?", s.title, true);
            Gap(16);
            if (writing)
                Banner(icon::warning, "The phone is not finished yet. Stopping now can leave it unable to start (soft bricked).", Tone::Danger);
            else
                TextWrapped("This is not finished yet.", col::text2, 13.5f);
            int r = DialogButtons(writing ? "Keep flashing" : "Keep going", "Stop and close", Btn::Danger, true);
            if (r == 1 || s.finished || ImGui::IsKeyPressed(ImGuiKey_Escape)) close();  // also when the job ends meanwhile
            else if (r == 2) {
                Diag("User stopped the job and closed the flasher: " + s.title);
                g_closeConfirmed = true;
                close();
#ifndef __ANDROID__  // only a window asks this
                PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
#endif
            }
        } else if (g_confirm == Confirm::Changelog) {
            const Release& r = g_logRelease;
            DialogHeader(icon::document, ReleaseLabel(r), r.kind == ReleaseKind::Firmware ? "Xiaomi stock firmware" : "Published " + r.published, false);
            Gap(16);
            DialogDivider();
            // The notes scroll inside the dialog; the header and the button stay in place.
            float maxH = ImMax(S(160), areaH - S(32) - S(230));
            ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(FLT_MAX, maxH));
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, S(12)));
            ImGui::PushStyleColor(ImGuiCol_ChildBg, 0);
            ImGui::BeginChild("notes", ImVec2(AvailW(), 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding);
            Changelog(&r);
            ImGui::EndChild();
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();
            DialogDivider();
            Gap(16);
            float cw = ImMax(S(96), ButtonWidth("Close"));
            ImGui::SetCursorPosX(ImGui::GetCursorPosX() + AvailW() - cw);
            if (Button("Close", Btn::Secondary, cw) || ImGui::IsKeyPressed(ImGuiKey_Escape)) close();
        } else if (g_confirm == Confirm::BetaWarning) {
            DialogHeader(icon::warning, beta->kind == ReleaseKind::Rom ? "Beta ROM" : "Beta kernel", ReleaseLabel(*beta), true);
            Gap(16);
            Banner(icon::warning, kBetaWarning, Tone::Danger);
            int r = DialogButtons("Cancel", "I understand, continue", Btn::Danger, true);
            if (r == 1) close();
            if (r == 2) {
                Diag("User accepted the beta warning for " + beta->tag);
                g_betaAccepted = beta->tag;
                g_confirm = g_betaNext;
            }
        } else if (g_confirm == Confirm::ClearDownloads) {
            DialogHeader(icon::erase, "Clear downloads?", FormatBytes(g_downloadsSize) + " on " THIS_PC, true);
            Gap(16);
            TextWrapped("Deletes the downloaded ROM, firmware, kernel and GApps files. The next install downloads them again.", col::text2, 13.5f);
            int r = DialogButtons("Cancel", "Clear downloads", Btn::Danger, true);
            if (r == 1) close();
            if (r == 2) {
                g_clearError.clear();
                Diag("User cleared downloads, " + FormatBytes(g_downloadsSize));
                if (!ClearDownloads(g_settings, g_clearError)) Diag(g_clearError);
                g_downloadsMeasured = -100;
                close();
            }
        } else if (g_confirm == Confirm::Reboot) {
            DialogHeader(icon::power, "Restart to " + g_rebootTitle + "?", PhoneLine(d), false);
            Gap(16);
            if (d.mode == Mode::Sideload)
                DialogNote(icon::power, "In ADB sideload the phone restarts only after you tap Cancel on its screen. The tool tells you when.", col::text3,
                           col::text2);
            else
                DialogNote(icon::power, "The phone restarts now. Apps that are open on it are closed.", col::text3, col::text2);
            int r = DialogButtons("Cancel", "Restart", Btn::Primary, true);
            if (r == 1) close();
            if (r == 2) {
                Mode target = g_rebootTarget;
                std::string title = g_rebootTitle;
                Diag("User confirmed: Restart to " + title + ". Phone " + d.serial + " in " + ModeName(d.mode));
                close();
                g_monitor.Select(d.serial);
                StartJob("Restart to " + title, [target](JobPtr j, Context c) { RunReboot(j, c, target); }, false);
            }
        } else if (g_confirm == Confirm::EraseData) {
            DialogHeader(icon::erase, "Erase all data?", PhoneLine(d), true);
            Gap(16);
            TextWrapped("A clean install erases the phone's storage.", col::text2, 13.5f);
            Gap(10);
            Banner(icon::warning, "Apps, photos, messages and files on the phone are deleted and cannot be restored.", Tone::Danger);
            Gap(14);
            bool typed = EraseInput("##erase");
            int r = DialogButtons("Keep my data", "Erase data", Btn::Danger, typed);
            if (r == 1) {
                g_clean = false;
                close();
            }
            if (r == 2) {
                g_clean = true;
                close();
            }
        } else {
            auto roms = InstallList(ReleaseKind::Rom);
            auto kernels = InstallList(ReleaseKind::Kernel);
            auto fws = ReleasesOf(ReleaseKind::Firmware);
            bool gappsOn = g_installTab == 3 || g_gappsOn;
            std::string gappsName = gappsOn ? GappsSourceName() : "None";
            std::string modem = g_modem == 1 ? "Global" : "Chinese";
            const char* title = "Start install?";
            const char* okLabel = "Install";
            const char* glyph = icon::download;
            // Release titles start with what they are ("Firmware OS4.0.4.0"); the row label already says it.
            auto bare = [](const std::string& label, const std::string& prefix) {
                return label.rfind(prefix + " ", 0) == 0 ? label.substr(prefix.size() + 1) : label;
            };
            std::vector<std::pair<std::string, std::string>> rows;
            bool erase = false, backup = false;
            switch (g_confirm) {
                case Confirm::StartGapps:
                    title = "Install GApps?";
                    glyph = icon::package;
                    rows = {{"GApps", GappsSourceName()}, {"Method", "ADB sideload in Lineage recovery"}};
                    break;
                case Confirm::StartFirst:
                    title = beta ? "Start first install with a beta ROM?" : "Start first install?";
                    okLabel = beta ? "Erase and install beta" : "Erase and install";
                    erase = true;
                    if (g_firstFwSel < (int)fws.size()) rows.push_back({"Firmware", bare(ReleaseLabel(*fws[g_firstFwSel]), "Firmware")});
                    rows.push_back({"Modem", modem});
                    if (g_romSel < (int)roms.size()) rows.push_back({"ROM", ReleaseLabel(*roms[g_romSel])});
                    rows.push_back({"GApps", gappsName});
                    break;
                case Confirm::StartRom:
                    title = beta ? "Install this beta ROM?" : "Install this ROM?";
                    if (beta) okLabel = "Install beta";
                    erase = g_clean;
                    if (g_romSel < (int)roms.size()) rows.push_back({"ROM", ReleaseLabel(*roms[g_romSel])});
                    rows.push_back({"GApps", gappsName});
                    if (d.suPresent) rows.push_back({"Root", "Removed. Root again afterward."});
                    break;
                case Confirm::StartKernel:
                    title = beta ? "Install this beta kernel?" : "Install this kernel?";
                    if (beta) okLabel = "Install beta";
                    glyph = icon::layers;
                    if (g_kernelSel < (int)kernels.size()) {
                        rows.push_back({"Kernel", ReleaseLabel(*kernels[g_kernelSel])});
                        if (d.suPresent && ReplacesBootImages(*kernels[g_kernelSel])) rows.push_back({"Root", "Removed. Root again afterward."});
                    }
                    break;
                case Confirm::StartLocal:
                    title = g_localKind == 0 ? "Install this package?" : "Flash these images?";
                    glyph = g_localKind == 0 ? icon::document : icon::folder;
                    okLabel = g_localKind == 0 ? "Install" : "Flash";
                    erase = g_localKind == 0 && g_clean;
                    rows.push_back({g_localKind == 0 ? "Package" : "Folder", Narrow(g_localPath)});
                    rows.push_back({"GApps", gappsName});
                    break;
                case Confirm::StartFirmware:
                    title = g_modemOnly ? "Flash modem?" : "Flash firmware?";
                    okLabel = "Flash";
                    glyph = icon::chip;
                    if (g_fwSel < (int)fws.size()) rows.push_back({"Firmware", bare(ReleaseLabel(*fws[g_fwSel]), "Firmware")});
                    rows.push_back({"Modem", modem});
                    rows.push_back({"Writes", g_modemOnly ? "modemfirmware, to both slots" : "All " + std::to_string(kFirmware.size()) + " images, to both slots"});
                    break;
                case Confirm::StartBackup:
                    title = "Start backup?";
                    okLabel = "Start backup";
                    glyph = icon::save;
                    backup = true;
                    rows = {{"Method", g_backupMethod == 0 ? "Root in Android" : "Lineage recovery"}, {"Folder", g_settings.backupDir}};
                    break;
                default: break;
            }
            bool extra = ExtraZipUsed() && (g_confirm == Confirm::StartFirst || g_confirm == Confirm::StartRom || g_confirm == Confirm::StartKernel ||
                                            g_confirm == Confirm::StartLocal);
            if (extra) rows.push_back({"Additional ZIP", g_settings.extraZip});
            DialogHeader(erase ? icon::erase : glyph, title, PhoneLine(d), erase);
            Gap(18);
            DialogTable(rows);
            bool romInstall = g_confirm == Confirm::StartFirst || g_confirm == Confirm::StartRom || (g_confirm == Confirm::StartLocal && g_localKind == 0);
            std::string data = erase ? "All data on the phone will be erased." : romInstall ? "Data is not erased." : "";
            std::string restart = RestartNote(d, g_confirm);
            if (!restart.empty() || !backup || (romInstall && !erase)) {
                Gap(16);
                SectionLabel("WHAT HAPPENS");
                Gap(8);
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, S(10)));
                if (!restart.empty()) DialogNote(icon::power, restart, col::text3, col::text2);
                if (!backup) DialogNote(icon::usb, "Keep the cable connected until the tool says it is finished.", col::text3, col::text2);
                if (romInstall && !erase) DialogNote(icon::check, data, col::accentText, col::text2);
                ImGui::PopStyleVar();
            }
            if (erase) {
                Gap(14);
                Banner(icon::warning, data + " Apps, photos, messages and files cannot be restored.", Tone::Danger);
            }
            if (beta) {
                Gap(14);
                Banner(icon::warning, "Beta release, flashed at your own risk.", Tone::Danger);
            }
            bool typed = true;
            if (g_confirm == Confirm::StartFirst) {
                Gap(14);
                typed = EraseInput("##erase2");
            }
            int r = DialogButtons("Cancel", okLabel, erase || beta ? Btn::Danger : Btn::Primary, typed);
            if (r == 1) close();
            if (r == 2) {
                std::string what;
                for (auto& row : rows) what += (what.empty() ? "" : ", ") + row.first + ": " + row.second;
                Diag("User confirmed: " + std::string(title) + " " + what + ". " + data + " Phone " + d.serial + " slot " + d.slot);
                Confirm which = g_confirm;
                close();
                g_monitor.Select(d.serial);
                std::wstring gappsFile = Widen(g_settings.gappsFile);
                std::wstring extraZip = extra ? ExtraZipPath(g_settings) : std::wstring();
                if (which == Confirm::StartGapps) {
                    GappsOptions o;
                    o.gapps = CurrentGapps(true);
                    o.gappsFile = gappsFile;
                    StartJob("Installing GApps", [o](JobPtr j, Context c) { RunGappsOnly(j, c, o); }, true);
                } else if (which == Confirm::StartFirst) {
                    FirstInstallOptions o;
                    o.firmware.release = std::make_shared<Release>(*fws[g_firstFwSel]);
                    o.firmware.modem = g_modem == 1 ? ModemChoice::Global : ModemChoice::Chinese;
                    o.rom.release = std::make_shared<Release>(*roms[g_romSel]);
                    o.rom.gapps = CurrentGapps(g_gappsOn);
                    o.rom.gappsFile = gappsFile;
                    o.rom.extraZip = extraZip;
                    o.rom.cleanInstall = true;
                    StartJob("First install", [o](JobPtr j, Context c) { RunFirstInstall(j, c, o); }, true);
                } else if (which == Confirm::StartRom) {
                    RomOptions o;
                    o.release = std::make_shared<Release>(*roms[g_romSel]);
                    o.gapps = CurrentGapps(g_gappsOn);
                    o.gappsFile = gappsFile;
                    o.extraZip = extraZip;
                    o.cleanInstall = g_clean;
                    StartJob("Installing " + ReleaseLabel(*o.release), [o](JobPtr j, Context c) { RunRomInstall(j, c, o); }, true);
                } else if (which == Confirm::StartKernel) {
                    ImageOptions o;
                    o.release = std::make_shared<Release>(*kernels[g_kernelSel]);
                    o.extraZip = extraZip;
                    StartJob("Installing " + ReleaseLabel(*o.release), [o](JobPtr j, Context c) { RunImageFlash(j, c, o); }, true);
                } else if (which == Confirm::StartLocal && g_localKind == 0) {
                    RomOptions o;
                    o.localZip = g_localPath;
                    o.gapps = CurrentGapps(g_gappsOn);
                    o.gappsFile = gappsFile;
                    o.extraZip = extraZip;
                    o.cleanInstall = g_clean;
                    StartJob("Installing ROM package", [o](JobPtr j, Context c) { RunRomInstall(j, c, o); }, true);
                } else if (which == Confirm::StartLocal) {
                    ImageOptions o;
                    o.localFolder = g_localPath;
                    o.gapps = CurrentGapps(g_gappsOn);
                    o.gappsFile = gappsFile;
                    o.extraZip = extraZip;
                    StartJob("Flashing images", [o](JobPtr j, Context c) { RunImageFlash(j, c, o); }, true);
                } else if (which == Confirm::StartFirmware) {
                    FirmwareOptions o;
                    o.release = std::make_shared<Release>(*fws[g_fwSel]);
                    o.modem = g_modem == 1 ? ModemChoice::Global : ModemChoice::Chinese;
                    o.modemOnly = g_modemOnly;
                    StartJob(g_modemOnly ? "Flashing modem" : "Flashing firmware", [o](JobPtr j, Context c) { RunFirmwareFlash(j, c, o); }, true);
                } else if (which == Confirm::StartBackup) {
                    BackupOptions o;
                    o.method = g_backupMethod == 0 ? BackupMethod::Root : BackupMethod::Recovery;
                    o.deviceData = g_bData;
                    o.firmware = g_bFirmware;
                    o.bootImages = g_bBoot;
                    o.system = g_bSystem;
                    char stamp[32];
                    time_t t = time(nullptr);
                    tm lt;
                    localtime_s(&lt, &t);
                    strftime(stamp, sizeof(stamp), "%Y-%m-%d-%H%M", &lt);
                    o.folder = Widen(g_settings.backupDir) + SEP L"Xiaomi17Ultra-backup-" + Widen(stamp);
                    StartJob("Backup", [o](JobPtr j, Context c) { RunBackup(j, c, o); }, false);
                }
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(3);
}

std::atomic<time_t> g_toolCheckedAt{0};

// At every start, whatever the check-on-start setting says. Stays quiet when offline or up to date.
void CheckToolUpdate() {
    g_toolCheckedAt = time(nullptr);
    std::thread([] {
        ToolRelease t;
        std::string err;
        if (!FetchLatestTool(t, err)) {
            Diag("Flasher update check failed: " + err);
            g_toolCheckedAt = 0;  // try again when the app is opened next
            return;
        }
        Diag("Flasher update check: newest release is " + (t.version.empty() ? std::string("none") : t.version));
        if (!NewerVersion(t.version, kAppVersion)) return;
        if (t.url.empty()) t.url = std::string("https://github.com/") + kReleaseRepo + "/releases";
        std::lock_guard<std::mutex> l(g_mu);
        g_toolUpdate = t;
    }).detach();
}

}  // namespace

void Init(HWND__* hwnd) {
    g_hwnd = hwnd;
    DiagOpen();
    Diag(std::string("LOS Xiaomi 17 Ultra Flasher ") + kAppVersion + " started");
    g_settings = LoadSettings();
    g_notice = LoadNoticeState();
    if (g_notice.since.empty()) {
        g_notice.since = UtcNow();
        SaveNoticeState(g_notice);
    }
    g_hasPending = LoadPendingFlash(g_pending);
    if (g_hasPending) Diag("Unfinished flash recorded: " + g_pending.what + " on " + g_pending.serial + ", started " + g_pending.date);
    CheckToolUpdate();
    if (g_settings.checkOnStart) FetchReleases(false);
    g_pollThread = std::thread([] {
        static std::atomic<bool> noCancel{false};
        PlatformTools t;
        std::string err;
        if (EnsurePlatformTools(t, [](const std::string& s) {
                std::lock_guard<std::mutex> l(g_mu);
                g_toolsStatus = s;
            }, noCancel, err)) {
            g_tools = t;
            g_monitor.SetTools(t);
            g_toolsReady = true;
            Diag("Platform tools " + t.version + (kMobile ? " ready" : " ready, signed by Google"));
            if (g_settings.checkOnStart && !kMobile) CheckToolsUpdate(false);
        } else {
            std::lock_guard<std::mutex> l(g_mu);
            g_toolsError = err;
            g_toolsStatus = "Platform tools missing";
            Diag("Platform tools failed: " + err);
        }
        while (!g_quit) {
            {
                std::lock_guard<std::mutex> tl(g_toolsMu);
                if (g_toolsReady && !g_jobActive) g_monitor.Refresh();
            }
            for (int i = 0; i < 15 && !g_quit; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    });
}

void Frame() {
    DeviceInfo d = g_monitor.Get();
    TrackOs(d);
    bool romNew = false;
    std::lock_guard<std::mutex> l(g_mu);
    for (auto& r : g_releases)
        if (r.kind == ReleaseKind::Rom && !r.beta && r.manifest.valid) {
            romNew = !d.romBuild.empty() && NewerBuild(r.manifest.build, d.romBuild);
            break;
        }

    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::Begin("root", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                      ImGuiWindowFlags_NoBringToFrontOnFocus);
#ifdef __ANDROID__
    float barH = TopBar(d);
    float tabsH = S(60) + mobile::g_safeBottom;
    ImGui::SetCursorScreenPos(ImVec2(vp->Pos.x, vp->Pos.y + barH));
    static Page lastPage = Page::Home;
    static Job* lastJob = nullptr;
    if (g_page != lastPage || g_job.get() != lastJob) ImGui::SetNextWindowScroll(ImVec2(0, 0));
    lastPage = g_page;
    lastJob = g_job.get();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(16), S(16)));
    ImGui::BeginChild("main", ImVec2(0, vp->Size.y - barH - tabsH), ImGuiChildFlags_AlwaysUseWindowPadding);
#else
    // Narrow window: icon sidebar and less padding around the page.
    g_rail = vp->Size.x < S(940);
    bool tight = vp->Size.x < S(760);
    Sidebar(d, romNew);
    ImGui::SameLine(0, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, tight ? ImVec2(S(20), S(20)) : ImVec2(S(36), S(28)));
    ImGui::BeginChild("main", ImVec2(0, 0), ImGuiChildFlags_AlwaysUseWindowPadding);
#endif
    if (g_job) {
        JobView();
    } else {
        switch (g_page) {
            case Page::Home: PageHome(d, romNew); break;
            case Page::Install: PageInstall(d); break;
            case Page::Firmware: PageFirmware(d); break;
            case Page::Backup: PageBackup(d); break;
            case Page::Device: PageDevice(d); break;
            case Page::Settings: PageSettings(); break;
        }
        Gap(12);
    }
    // Shown once nothing else is open and no job is running, and it cannot be dismissed.
    if (!g_toolUpdate.version.empty() && g_confirm == Confirm::None && !(g_job && g_job->Snapshot().running)) g_confirm = Confirm::ToolUpdate;
    if (g_confirm == Confirm::None && !g_job) CheckNotice(d);
    ConfirmDialog(d);
    ImGui::EndChild();
    ImGui::PopStyleVar();
#ifdef __ANDROID__
    BottomTabs(ImVec2(vp->Pos.x, vp->Pos.y + vp->Size.y - tabsH), ImVec2(vp->Size.x, tabsH), romNew);
#endif
    ImGui::End();
    if (g_userScaleChanged) {
        g_userScaleChanged = false;
        ui::g_userScale = g_settings.uiScale / 100.0f;
        ui::g_fontScale = g_settings.fontScale / 100.0f;
        ui::UpdateScale();
        ui::g_styleDirty = true;
    }
}

void Shutdown() {
    g_quit = true;
    if (Busy()) {
        g_job->cancel = true;
        g_job->Answer(false);
        for (int i = 0; i < 40 && Busy(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (g_pollThread.joinable()) g_pollThread.join();
}

#ifdef __ANDROID__
bool Back() {
    std::lock_guard<std::mutex> l(g_mu);
    if (g_confirm != Confirm::None) {
        if (g_confirm != Confirm::ToolUpdate) g_closeDialog = true;
        return true;
    }
    if (Busy()) return false;
    if (g_job) {
        g_job.reset();
        g_hasPending = LoadPendingFlash(g_pending);
        return true;
    }
    if (g_page == Page::Home) return false;
    g_page = Page::Home;
    return true;
}

bool Status(std::string& title, std::string& step, float& progress) {
    std::lock_guard<std::mutex> l(g_mu);
    if (!g_job) return false;
    JobSnapshot s = g_job->Snapshot();
    title = s.title;
    step = !s.prompt.empty() ? s.prompt : s.activity;
    progress = -1;
    for (auto& st : s.steps)
        if (st.state == StepState::Running) progress = st.progress;
    if (!s.running) step = s.success ? "Finished" : s.error;
    return s.running;
}

// Android keeps the app in memory for days, so a start alone would rarely check for updates.
void Resumed() {
    static time_t releasesAt = time(nullptr);  // the start checks them
    time_t now = time(nullptr);
    if (now - g_toolCheckedAt > 60 * 60) CheckToolUpdate();
    if (g_settings.checkOnStart && now - releasesAt > 60 * 60) {
        releasesAt = now;
        FetchReleases(false);  // a new release then shows its notice
    }
}

bool Animating() { return Busy() || (g_page == Page::Home && g_fetching); }
#endif

bool Busy() { return g_job && g_job->Snapshot().running; }

bool RequestClose() {
    if (!Busy() || g_closeConfirmed) return true;
    g_confirm = Confirm::StopJob;
    return false;
}

}  // namespace app
