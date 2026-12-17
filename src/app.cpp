#include "app.h"

#include "diag.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <ctime>
#include <functional>
#include <mutex>
#include <thread>

#include "dialogs.h"
#include "flows.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "partitions.h"
#include "ui_kit.h"
#include "util.h"
#include "version.h"

using namespace ui;

namespace app {
namespace {

enum class Page { Home, Install, Firmware, Backup, Device, Settings };
enum class Confirm { None, Reboot, EraseData, StartFirst, StartRom, StartKernel, StartLocal, StartFirmware, StartBackup };

HWND g_hwnd = nullptr;
Page g_page = Page::Home;
Settings g_settings;
DeviceMonitor g_monitor;
PlatformTools g_tools;
std::atomic<bool> g_toolsReady{false};
std::atomic<bool> g_quit{false};
std::mutex g_mu;
std::string g_toolsStatus = "Preparing platform tools", g_toolsError;
std::vector<Release> g_releases;
std::atomic<bool> g_fetching{false};
std::string g_fetchError;
std::string g_lastChecked;
std::thread g_pollThread;

JobPtr g_job;
std::function<void()> g_retry;
bool g_showLog = false;
PendingFlash g_pending;
bool g_hasPending = false;

// Install page
int g_installTab = 0, g_romSel = 0, g_kernelSel = 0, g_gapps = 0, g_localKind = 0;
std::wstring g_gappsFile, g_localPath;
bool g_clean = false;
int g_installMode = -1;  // -1 follows the phone, 0 update, 1 first install
int g_firstFwSel = 0;
bool g_gappsTouched = false;
// Firmware page
int g_fwSel = 0, g_modem = -1;
bool g_modemOnly = false;
// Backup page
int g_backupMethod = 0;
bool g_bData = true, g_bFirmware = true, g_bBoot = false, g_bSystem = false;
// Settings page
// Dialog
Confirm g_confirm = Confirm::None;
char g_eraseBuf[16];
Mode g_rebootTarget = Mode::None;
std::string g_rebootTitle;

std::vector<const Release*> ReleasesOf(ReleaseKind k) {
    std::vector<const Release*> out;
    for (auto& r : g_releases)
        if (r.kind == k) out.push_back(&r);
    return out;
}

std::string ReleaseLabel(const Release& r) {
    std::string t = r.title.empty() ? r.tag : r.title;
    return t;
}

void FetchReleases() {
    if (g_fetching.exchange(true)) return;
    std::thread([] {
        std::vector<Release> rel;
        std::string err;
        bool ok = ::FetchReleases(rel, err);
        std::lock_guard<std::mutex> l(g_mu);
        if (ok) g_releases = std::move(rel);
        g_fetchError = ok ? "" : err;
        if (ok) {
            std::string list;
            for (auto& r : g_releases) list += " " + r.tag + (r.manifest.valid ? "" : "(invalid: " + r.manifest.error + ")");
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

template <typename Fn>
void StartJob(const std::string& title, Fn fn, bool retryable) {
    auto launch = [title, fn]() {
        g_job = std::make_shared<Job>(title);
        g_showLog = false;
        JobPtr job = g_job;
        Context ctx = MakeContext();
        std::thread([job, ctx, fn]() {
            fn(job, ctx);
            if (!job->Snapshot().finished) job->Finish(true);
        }).detach();
    };
    g_retry = retryable ? std::function<void()>(launch) : nullptr;
    launch();
}

// ---------- shared pieces ----------

void Changelog(const Release* r) {
    if (!r) return;
    SectionLabel("CHANGELOG");
    ImGui::Dummy(ImVec2(0, S(2)));
    Text(r->published, col::text, g_fonts.bold, 13.5f);
    for (auto& raw : SplitLines(r->body)) {
        std::string line = Trim(raw);
        if (line.empty()) continue;
        if (StartsWith(line, "#")) {
            ImGui::Dummy(ImVec2(0, S(2)));
            Text(Trim(line.substr(line.find_first_not_of('#'))), col::text, g_fonts.semibold, 13.5f);
        } else if (StartsWith(line, "- ") || StartsWith(line, "* ")) {
            TextWrapped(line.substr(2), col::muted, 13);
        } else {
            TextWrapped(line, col::muted, 13);
        }
    }
}

bool PhoneReady(const DeviceInfo& d) { return d.mode != Mode::None && d.mode != Mode::Unauthorized; }

void PhoneHint(const DeviceInfo& d) {
    if (d.mode == Mode::None) TextWrapped("Connect the phone with a USB cable. In Android, turn on USB debugging.", col::muted, 13);
    else if (d.mode == Mode::Unauthorized) TextWrapped("Allow USB debugging on the phone.", col::warn, 13);
}

const char* GappsName(int g) { return g == 0 ? "MindTheGapps latest" : g == 1 ? "Your file" : "None"; }

void GappsPicker(const char* id) {
    SectionLabel("GAPPS");
    ImGui::PushID(id);
    if (Radio("MindTheGapps latest", g_gapps == 0)) g_gapps = 0;
    ImGui::SameLine(0, S(24));
    if (Radio("Choose file", g_gapps == 1)) {
        std::wstring f = PickFile(g_hwnd, L"Choose GApps", L"GApps ZIP", L"*.zip");
        if (!f.empty()) g_gappsFile = f;
        if (!g_gappsFile.empty()) g_gapps = 1;
    }
    ImGui::SameLine(0, S(24));
    if (Radio("None", g_gapps == 2)) g_gapps = 2;
    ImGui::PopID();
    if (g_gapps == 0) TextWrapped("Latest MindTheGapps for Android 17, checked with its SHA-256.", col::muted, 12.5f);
    if (g_gapps == 1 && !g_gappsFile.empty()) {
        TextWrapped(Narrow(g_gappsFile), col::muted, 12.5f);
        if (Button("Change file")) {
            std::wstring f = PickFile(g_hwnd, L"Choose GApps", L"GApps ZIP", L"*.zip");
            if (!f.empty()) g_gappsFile = f;
        }
    }
    if (g_gapps == 2) TextWrapped("Android starts without Google apps.", col::muted, 12.5f);
}

GappsChoice CurrentGapps() { return g_gapps == 0 ? GappsChoice::Latest : g_gapps == 1 ? GappsChoice::File : GappsChoice::None; }

// ---------- sidebar and status ----------

void Sidebar(bool romUpdate) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, col::panel);
    ImGui::BeginChild("side", ImVec2(S(210), -S(32)), ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar);
    ImGui::SetCursorPos(ImVec2(S(14), S(18)));
    ImGui::BeginGroup();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 p = ImGui::GetCursorScreenPos();
    float logo = S(36);
    dl->AddRectFilled(p, ImVec2(p.x + logo, p.y + logo), col::accent, S(8));
    IconAt(dl, ImVec2(p.x + logo / 2, p.y + logo / 2), icon::phone, 18, IM_COL32_WHITE);
    float textH = S(17) + S(15);
    ImGui::SetCursorScreenPos(ImVec2(p.x + logo + S(10), p.y + (logo - textH) / 2 - S(1)));
    ImGui::BeginGroup();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    Text("LOS Xiaomi 17 Ultra", col::text, g_fonts.bold, 13.5f);
    Text(std::string("Flasher ") + kAppVersion, col::label, nullptr, 12);
    ImGui::PopStyleVar();
    ImGui::EndGroup();
    ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + logo));
    ImGui::Dummy(ImVec2(0, 0));
    ImGui::EndGroup();
    ImGui::Dummy(ImVec2(0, S(14)));
    ImGui::SetCursorPosX(S(10));
    ImGui::BeginGroup();
    ImGui::PushItemWidth(S(190));
    bool busy = g_job && g_job->Snapshot().running;
    ImGui::BeginDisabled(busy);
    struct N {
        const char* icon;
        const char* label;
        Page page;
        bool dot;
    } items[] = {{icon::home, "Home", Page::Home, romUpdate},
                 {icon::download, "Install", Page::Install, false},
                 {icon::chip, "Firmware", Page::Firmware, false},
                 {icon::save, "Backup", Page::Backup, false},
                 {icon::phone, "Device", Page::Device, false}};
    for (auto& n : items) {
        ImGui::SetNextItemWidth(S(190));
        ImGui::PushID(n.label);
        ImGui::BeginChild("nav", ImVec2(S(190), S(40)), 0, ImGuiWindowFlags_NoScrollbar);
        if (NavItem(n.icon, n.label, g_page == n.page && !g_job, n.dot)) {
            g_page = n.page;
            g_job.reset();
        }
        ImGui::EndChild();
        ImGui::PopID();
        ImGui::Dummy(ImVec2(0, S(-6)));
    }
    float bottom = ImGui::GetWindowHeight() - S(58);
    ImGui::SetCursorPosY(bottom);
    ImGui::BeginChild("navs", ImVec2(S(190), S(40)), 0, ImGuiWindowFlags_NoScrollbar);
    if (NavItem(icon::settings, "Settings", g_page == Page::Settings && !g_job)) {
        g_page = Page::Settings;
        g_job.reset();
    }
    ImGui::EndChild();
    ImGui::EndDisabled();
    ImGui::PopItemWidth();
    ImGui::EndGroup();
    ImGui::EndChild();
    ImGui::PopStyleColor();
}

void StatusBar(const DeviceInfo& d) {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    float h = S(32);
    ImVec2 p(vp->Pos.x, vp->Pos.y + vp->Size.y - h);
    float w = vp->Size.x;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRectFullScreen();
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), col::well);
    dl->AddLine(p, ImVec2(p.x + w, p.y), col::border);
    float cy = p.y + h / 2;
    ImU32 dot = d.mode == Mode::None ? col::label : d.mode == Mode::Unauthorized ? col::warn : col::ok;
    dl->AddCircleFilled(ImVec2(p.x + S(20), cy), S(4), dot);
    std::string s = d.mode == Mode::None ? "No phone connected" : "Xiaomi 17 Ultra";
    if (d.mode != Mode::None) s += "    " + std::string(ModeName(d.mode));
    if (!d.slot.empty()) s += "    Slot " + d.slot;
    if (d.serials.size() > 1) s += "    " + std::to_string(d.serials.size()) + " phones connected";
    if (d.otherModel) s += "    Other phones are ignored";
    std::string right = g_toolsReady ? "platform-tools " + g_tools.version : g_toolsStatus;
    ImGui::PushFont(g_fonts.regular, 12.5f);
    float ty = TextTopFor(cy);
    dl->AddText(ImVec2(p.x + S(32), ty), col::muted, s.c_str());
    float rw = ImGui::CalcTextSize(right.c_str()).x;
    dl->AddText(ImVec2(IM_ROUND(p.x + w - rw - S(16)), ty), col::label, right.c_str());
    ImGui::PopFont();
    dl->PopClipRect();
}

// ---------- pages ----------

void PendingBanner(const DeviceInfo& d) {
    if (!g_hasPending) return;
    BeginCard("pending", 0, 0, false, col::dangerBg);
    Text(icon::warning + std::string("  The last ") + g_pending.what + " flash did not finish", col::danger, g_fonts.semibold, 14);
    TextWrapped("Started " + g_pending.date + ". Do not start Android on this phone. Flash it again from the start.", col::text, 13);
    if (g_retry && Button("Retry from the start", true)) g_retry();
    EndCard();
}

void DeviceSummary(const DeviceInfo& d) {
    BeginCard("device");
    if (!PhoneReady(d)) {
        Text("No phone connected", col::text, g_fonts.semibold, 15);
        PhoneHint(d);
        if (!g_toolsReady && !g_toolsError.empty()) TextWrapped(g_toolsError, col::danger, 13);
        if (ImGui::IsWindowAppearing() == false && d.mode == Mode::None &&
            Button("USB driver help")) OpenUrl("https://developer.android.com/studio/run/win-usb");
    } else {
        FieldGrid({{"Mode", ModeName(d.mode)},
                   {"ROM", d.romVersion},
                   {"Kernel", d.kernel.substr(0, d.kernel.find('-'))},
                   {"Active slot", d.slot},
                   {"Region", d.region},
                   {"Bootloader", d.unlocked == "yes" ? "Unlocked" : d.unlocked == "no" ? "Locked" : ""}},
                  3);
    }
    EndCard();
}

void UpdateCard(const char* id, const char* title, const Release* r, const std::string& state, bool isNew, float w, Page go, bool anyRelease) {
    BeginCard(id, w, anyRelease ? S(190) : 0, isNew);
    Text(title, col::text, g_fonts.bold, 15);
    ImGui::SameLine();
    if (r) {
        float pw = ImGui::CalcTextSize(state.c_str()).x + S(30);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImMax(0.0f, w - S(36) - ImGui::CalcTextSize(title).x - pw - S(12)));
        Pill(state, isNew ? col::accent : col::well, isNew ? IM_COL32_WHITE : col::muted);
        Text(r->manifest.version.empty() ? r->tag : r->manifest.version, col::text, g_fonts.bold, 20);
        uint64_t size = 0;
        for (auto& p : r->manifest.parts) size += p.size;
        Text(r->published + (size ? "  ·  " + FormatBytes(size) : ""), col::muted, nullptr, 12.5f);
        if (!r->manifest.valid) TextWrapped(r->manifest.error, col::warn, 12.5f);
        ImGui::Dummy(ImVec2(0, S(4)));
        if (Button(isNew ? "Install" : "Open", isNew, 0, true)) g_page = go;
    } else {
        ImGui::NewLine();
        Text("No release yet", col::muted, nullptr, 13);
    }
    EndCard();
}

void PageHome(const DeviceInfo& d, bool romNew) {
    ImGui::BeginGroup();
    Heading("Home", g_lastChecked.empty() ? "" : "Checked at " + g_lastChecked);
    ImGui::EndGroup();
    ImGui::SameLine(ImGui::GetContentRegionAvail().x - S(170) + ImGui::GetCursorPosX() - ImGui::GetCursorPosX());
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - S(160));
    if (Button(g_fetching ? "Checking..." : "Check for updates", false, S(160), !g_fetching)) FetchReleases();
    PendingBanner(d);
    DeviceSummary(d);
    ImGui::Dummy(ImVec2(0, S(4)));
    SectionLabel("UPDATES");
    if (!g_fetchError.empty()) TextWrapped(g_fetchError, col::warn, 13);
    auto roms = ReleasesOf(ReleaseKind::Rom);
    auto kernels = ReleasesOf(ReleaseKind::Kernel);
    auto fws = ReleasesOf(ReleaseKind::Firmware);
    float w = (ImGui::GetContentRegionAvail().x - S(32)) / 3;
    const Release* rom = roms.empty() ? nullptr : roms[0];
    const Release* ker = kernels.empty() ? nullptr : kernels[0];
    const Release* fw = fws.empty() ? nullptr : fws[0];
    std::string romState = !rom ? "" : d.romBuild.empty() ? "Available" : romNew ? "New" : rom->manifest.build == d.romBuild ? "Installed" : "Available";
    bool kerInstalled = ker && !d.kernel.empty() && ker->manifest.build == d.kernel;
    UpdateCard("rom", "ROM", rom, romState, romNew, w, Page::Install, rom || ker || fw);
    ImGui::SameLine(0, S(16));
    UpdateCard("kernel", "Kernel", ker, kerInstalled ? "Installed" : "Available", false, w, Page::Install, rom || ker || fw);
    ImGui::SameLine(0, S(16));
    UpdateCard("fw", "Firmware", fw, "Available", false, w, Page::Firmware, rom || ker || fw);
}

int InstallMode(const DeviceInfo& d) {
    if (g_installMode >= 0) return g_installMode;
    return d.mode == Mode::Android && d.romVersion.empty() ? 1 : 0;
}

void PageInstall(const DeviceInfo& d) {
    Heading("Install", "Update keeps your data. First install is for phones coming from HyperOS.");
    PendingBanner(d);
    Tabs("itab", {"ROM", "Kernel", "From this PC"}, &g_installTab);
    ImGui::Dummy(ImVec2(0, S(4)));
    float total = ImGui::GetContentRegionAvail().x;
    float right = S(310);
    float left = total - right - S(18);
    auto roms = ReleasesOf(ReleaseKind::Rom);
    auto kernels = ReleasesOf(ReleaseKind::Kernel);
    const Release* chosen = nullptr;

    int mode = InstallMode(d);
    bool first = g_installTab == 0 && mode == 1;
    auto fws = ReleasesOf(ReleaseKind::Firmware);
    const Release* firstFw = first && g_firstFwSel < (int)fws.size() ? fws[g_firstFwSel] : nullptr;
    ImGui::BeginGroup();
    if (g_installTab == 0) {
        BeginCard("mode", left);
        SectionLabel("TYPE");
        bool known = d.mode == Mode::Android;
        bool onRom = !d.romVersion.empty();
        if (OptionRow("mu", known && onRom ? "Update  ·  this phone runs this ROM" : "Update",
                      "Flashes the new ROM. Keeps your data, firmware and modem.", mode == 0))
            g_installMode = 0;
        if (OptionRow("mf", known && !onRom ? "First install  ·  this phone runs HyperOS" : "First install",
                      "Coming from HyperOS. Flashes firmware and modem, then the ROM, and erases all data.", mode == 1))
            g_installMode = 1;
        EndCard();
    }
    if (g_installTab == 0 || g_installTab == 1) {
        auto& list = g_installTab == 0 ? roms : kernels;
        int& sel = g_installTab == 0 ? g_romSel : g_kernelSel;
        BeginCard("pkg", left);
        SectionLabel("PACKAGE");
        if (list.empty()) TextWrapped(g_fetching ? "Loading releases" : g_fetchError.empty() ? "No releases yet." : g_fetchError, col::muted, 13);
        for (int i = 0; i < (int)list.size() && i < 6; i++) {
            const Release& r = *list[i];
            uint64_t size = 0;
            for (auto& p : r.manifest.parts) size += p.size;
            std::string sub = r.published;
            if (size) sub += "  ·  " + std::to_string(r.manifest.parts.size()) + (r.manifest.parts.size() == 1 ? " file" : " parts") + "  ·  " + FormatBytes(size);
            if (i == 0) sub = "Latest  ·  " + sub;
            if (g_installTab == 0 && !d.romBuild.empty() && r.manifest.build == d.romBuild) sub += "  ·  Installed";
            if (!r.manifest.valid) sub = r.manifest.error;
            ImGui::PushID(i);
            if (OptionRow("r", ReleaseLabel(r), sub, sel == i, r.manifest.valid)) sel = i;
            ImGui::PopID();
        }
        if (sel < (int)list.size()) chosen = list[sel];
        EndCard();
        if (first) {
            BeginCard("ffw", left);
            SectionLabel("FIRMWARE");
            if (fws.empty()) TextWrapped(g_fetching ? "Loading releases" : "No firmware release yet.", col::muted, 13);
            for (int i = 0; i < (int)fws.size() && i < 3; i++) {
                ImGui::PushID(i);
                std::string sub = fws[i]->manifest.valid ? fws[i]->published + "  ·  anti-rollback " + std::to_string(fws[i]->manifest.anti)
                                                         : fws[i]->manifest.error;
                if (OptionRow("f", ReleaseLabel(*fws[i]), sub, g_firstFwSel == i, fws[i]->manifest.valid)) g_firstFwSel = i;
                ImGui::PopID();
            }
            EndCard();
            BeginCard("fmodem", left);
            SectionLabel("MODEM");
            TextWrapped(d.region.empty() ? "Choose the modem for this phone." : "This phone reports region " + d.region + ". Choose the modem for this phone.",
                        col::muted, 13);
            if (OptionRow("cn", "Chinese", "OS4.0.4.0 modem firmware", g_modem == 0)) g_modem = 0;
            if (OptionRow("gl", "Global", "OS4.0.8.0 modem firmware", g_modem == 1)) g_modem = 1;
            EndCard();
        }
        if (g_installTab == 0) {
            if (!g_gappsTouched && d.mode == Mode::Android) g_gapps = d.gapps ? 0 : 2;
            BeginCard("gapps", left);
            int before = g_gapps;
            GappsPicker("gapps0");
            if (g_gapps != before) g_gappsTouched = true;
            if (d.mode == Mode::Android && mode == 0)
                TextWrapped(d.gapps ? "GApps are installed on this phone. Install them again so they keep working after the update."
                                    : "No GApps on this phone.",
                            col::muted, 12.5f);
            EndCard();
        } else if (chosen && !chosen->manifest.requiresRom.empty()) {
            BeginCard("req", left);
            Text("Needs ROM build " + chosen->manifest.requiresRom, col::text, g_fonts.semibold, 14);
            bool match = d.romBuild == chosen->manifest.requiresRom;
            TextWrapped(match ? "This phone has it." : d.romBuild.empty() ? "Start Android to check the installed ROM." : "This phone has " + d.romBuild + ". Install the matching ROM first.",
                        match ? col::ok : col::warn, 13);
            EndCard();
        }
    } else {
        BeginCard("local", left);
        SectionLabel("SOURCE");
        if (OptionRow("lz", "ROM package", "A full fastboot ZIP, flashed with fastboot update", g_localKind == 0)) {
            g_localKind = 0;
            g_localPath.clear();
        }
        if (OptionRow("lf", "Folder with images", "Flashes the .img files the tool knows, like boot.img or vendor_dlkm.img", g_localKind == 1)) {
            g_localKind = 1;
            g_localPath.clear();
        }
        ImGui::Dummy(ImVec2(0, S(2)));
        if (Button(g_localKind == 0 ? "Choose ZIP" : "Choose folder")) {
            g_localPath = g_localKind == 0 ? PickFile(g_hwnd, L"Choose ROM package", L"ROM ZIP", L"*.zip")
                                           : PickFolder(g_hwnd, L"Choose folder with images");
        }
        if (!g_localPath.empty()) {
            TextWrapped(Narrow(g_localPath), col::muted, 12.5f);
            if (g_localKind == 1) {
                auto imgs = LocalImages(g_localPath);
                std::string s;
                for (auto& i : imgs) s += (s.empty() ? "" : ", ") + i;
                TextWrapped(imgs.empty() ? "No flashable images in this folder." : "Will flash: " + s, imgs.empty() ? col::warn : col::text, 13);
            }
        }
        EndCard();
        BeginCard("gapps", left);
        GappsPicker("gapps2");
        EndCard();
    }
    ImGui::EndGroup();
    ImGui::SameLine(0, S(18));
    ImGui::BeginGroup();
    if (chosen) {
        BeginCard("log", right);
        Changelog(chosen);
        EndCard();
    }
    bool romLike = (g_installTab == 0 && !first) || (g_installTab == 2 && g_localKind == 0);
    if (first) {
        BeginCard("wipe", right, 0, false, col::dangerBg);
        Text("All data will be erased", col::danger, g_fonts.semibold, 14);
        TextWrapped("Required when coming from HyperOS. Back up what you need first.", col::text, 12.5f);
        EndCard();
    }
    if (g_installTab == 0 && !first && d.suPresent) {
        BeginCard("root", right);
        Text("Root is removed", col::text, g_fonts.semibold, 14);
        TextWrapped("The update replaces init_boot, where Magisk is installed. Root the phone again with the Magisk app afterward.", col::muted, 12.5f);
        EndCard();
    }
    if (romLike) {
        BeginCard("clean", right);
        bool v = g_clean;
        if (ToggleRow("cleant", &v, "Clean install", g_clean ? "All data on the phone will be erased" : "Erases all data. Off by default.",
                      g_clean ? col::danger : col::text)) {
            if (v) {
                g_confirm = Confirm::EraseData;
                g_eraseBuf[0] = 0;
            } else {
                g_clean = false;
            }
        }
        EndCard();
    }
    PhoneHint(d);
    bool canStart = g_toolsReady && PhoneReady(d) && !(g_gapps == 1 && g_gappsFile.empty());
    if (g_installTab < 2) canStart = canStart && chosen && chosen->manifest.valid;
    if (first) canStart = canStart && firstFw && firstFw->manifest.valid && g_modem >= 0;
    else canStart = canStart && !g_localPath.empty() && (g_localKind == 0 || !LocalImages(g_localPath).empty());
    if (Button("Start install", true, right, canStart)) {
        g_eraseBuf[0] = 0;
        g_confirm = first ? Confirm::StartFirst : g_installTab == 0 ? Confirm::StartRom : g_installTab == 1 ? Confirm::StartKernel : Confirm::StartLocal;
    }
    ImGui::EndGroup();
}

void PageFirmware(const DeviceInfo& d) {
    Heading("Firmware", "Bootloader, modem and other low-level images for both slots.");
    PendingBanner(d);
    float total = ImGui::GetContentRegionAvail().x;
    float right = S(310);
    float left = total - right - S(18);
    auto fws = ReleasesOf(ReleaseKind::Firmware);
    const Release* chosen = g_fwSel < (int)fws.size() ? fws[g_fwSel] : nullptr;
    ImGui::BeginGroup();
    BeginCard("fwpkg", left);
    SectionLabel("PACKAGE");
    if (fws.empty()) TextWrapped(g_fetching ? "Loading releases" : g_fetchError.empty() ? "No releases yet." : g_fetchError, col::muted, 13);
    for (int i = 0; i < (int)fws.size() && i < 4; i++) {
        ImGui::PushID(i);
        std::string sub = fws[i]->manifest.valid ? fws[i]->published + "  ·  " + std::to_string(kFirmware.size()) + " images  ·  anti-rollback " +
                                                       std::to_string(fws[i]->manifest.anti)
                                                 : fws[i]->manifest.error;
        if (OptionRow("f", ReleaseLabel(*fws[i]), sub, g_fwSel == i, fws[i]->manifest.valid)) g_fwSel = i;
        ImGui::PopID();
    }
    EndCard();
    BeginCard("modem", left);
    SectionLabel("MODEM");
    TextWrapped(d.region.empty() ? "Choose the modem for this phone." : "This phone reports region " + d.region + ". Choose the modem for this phone.",
                col::muted, 13);
    if (OptionRow("cn", "Chinese", "OS4.0.4.0 modem firmware", g_modem == 0)) g_modem = 0;
    if (OptionRow("gl", "Global", "OS4.0.8.0 modem firmware", g_modem == 1)) g_modem = 1;
    EndCard();
    ImGui::EndGroup();
    ImGui::SameLine(0, S(18));
    ImGui::BeginGroup();
    if (chosen) {
        BeginCard("fwlog", right);
        Changelog(chosen);
        EndCard();
    }
    BeginCard("fwonly", right);
    ToggleRow("modemonly", &g_modemOnly, "Modem only", "Flash only modemfirmware");
    EndCard();
    PhoneHint(d);
    bool can = g_toolsReady && PhoneReady(d) && chosen && chosen->manifest.valid && g_modem >= 0;
    if (Button(g_modemOnly ? "Flash modem" : "Flash firmware", true, right, can)) g_confirm = Confirm::StartFirmware;
    ImGui::EndGroup();
}

void PageBackup(const DeviceInfo& d) {
    Heading("Backup", "Copies partitions from the phone to this PC.");
    float total = ImGui::GetContentRegionAvail().x;
    float right = S(310);
    float left = total - right - S(18);
    ImGui::BeginGroup();
    BeginCard("root", left);
    Text("Backups need root access", col::text, g_fonts.semibold, 14);
    std::string rootText = d.mode != Mode::Android ? "With root, the backup runs in Android. Without root, the tool restarts the phone to Lineage recovery and copies from there."
                           : d.suPresent ? "Root is installed. The phone will ask you to allow it."
                                         : "No root found. Use Lineage recovery.";
    TextWrapped(rootText, col::muted, 13);
    EndCard();
    BeginCard("what", left);
    SectionLabel("WHAT TO BACK UP");
    auto row = [&](const char* id, bool* v, const char* t, const char* s) { ToggleRow(id, v, t, s); };
    row("bd", &g_bData, "Device data", "persist, modemst1, modemst2, fsg, fsc. Unique to this phone.");
    row("bf", &g_bFirmware, "Firmware", "44 firmware partitions of the active slot");
    row("bb", &g_bBoot, "Boot images", "boot, init_boot, vendor_boot, dtbo, recovery, vbmeta and more");
    row("bs", &g_bSystem, "System partitions", "system, vendor, product, odm and more. Over 10 GB.");
    EndCard();
    ImGui::EndGroup();
    ImGui::SameLine(0, S(18));
    ImGui::BeginGroup();
    BeginCard("method", right);
    SectionLabel("METHOD");
    if (OptionRow("mr", "Root in Android", "", g_backupMethod == 0)) g_backupMethod = 0;
    if (OptionRow("mc", "Lineage recovery", "", g_backupMethod == 1)) g_backupMethod = 1;
    EndCard();
    BeginCard("dest", right);
    SectionLabel("SAVE TO");
    TextWrapped(g_settings.backupDir.empty() ? "No folder chosen" : g_settings.backupDir, g_settings.backupDir.empty() ? col::warn : col::muted, 12.5f);
    if (Button("Choose folder", false, AvailW())) {
        std::wstring f = PickFolder(g_hwnd, L"Choose backup folder");
        if (!f.empty()) {
            g_settings.backupDir = Narrow(f);
            SaveSettings(g_settings);
        }
    }
    EndCard();
    PhoneHint(d);
    bool any = g_bData || g_bFirmware || g_bBoot || g_bSystem;
    bool can = g_toolsReady && PhoneReady(d) && any && !g_settings.backupDir.empty();
    if (Button("Start backup", true, right, can)) g_confirm = Confirm::StartBackup;
    ImGui::EndGroup();
}

void PageDevice(const DeviceInfo& d) {
    Heading("Device", "Restart the phone into another mode.");
    PendingBanner(d);
    if (d.serials.size() > 1) {
        BeginCard("pick");
        Text("Several phones are connected. Choose the one to use.", col::text, g_fonts.semibold, 14);
        for (auto& s : d.serials) {
            if (OptionRow(s.c_str(), "Xiaomi 17 Ultra", "Serial " + s, s == d.serial)) g_monitor.Select(s);
        }
        EndCard();
    }
    float w = (ImGui::GetContentRegionAvail().x - S(32)) / 3;
    struct T {
        const char* title;
        const char* sub;
        Mode target;
    } tiles[] = {{"System", "Start Android", Mode::Android},
                 {"Recovery", "Lineage recovery", Mode::Recovery},
                 {"Bootloader", "Fastboot for boot images and firmware", Mode::Bootloader},
                 {"FastbootD", "Fastboot for system partitions", Mode::FastbootD},
                 {"Sideload", "Recovery ADB sideload", Mode::Sideload}};
    int i = 0;
    for (auto& t : tiles) {
        if (i % 3) ImGui::SameLine(0, S(16));
        bool enabled = PhoneReady(d) && g_toolsReady && d.mode != t.target;
        ImGui::PushID(i);
        ImVec2 p = ImGui::GetCursorScreenPos();
        BeginCard("tile", w, S(86), d.mode == t.target);
        Text(t.title, enabled || d.mode == t.target ? col::text : col::label, g_fonts.bold, 15);
        Text(d.mode == t.target ? "Current mode" : t.sub, col::muted, nullptr, 12.5f);
        EndCard();
        ImVec2 q = ImGui::GetItemRectMax();
        ImGui::SetCursorScreenPos(p);
        if (ImGui::InvisibleButton("hit", ImVec2(w, q.y - p.y)) && enabled) {
            g_rebootTarget = t.target;
            g_rebootTitle = t.title;
            g_confirm = Confirm::Reboot;
        }
        if (ImGui::IsItemHovered() && enabled) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::PopID();
        i++;
    }
    ImGui::Dummy(ImVec2(0, S(6)));
    SectionLabel("PHONE");
    BeginCard("info");
    if (!PhoneReady(d)) {
        PhoneHint(d);
    } else {
        FieldGrid({{"Mode", ModeName(d.mode)},
                   {"Serial", d.serial},
                   {"Active slot", d.slot},
                   {"Bootloader", d.unlocked == "yes" ? "Unlocked" : d.unlocked == "no" ? "Locked" : ""},
                   {"ROM", d.romVersion},
                   {"Security patch", d.securityPatch},
                   {"Region", d.region},
                   {d.mode == Mode::Bootloader ? "Anti-rollback" : "Battery",
                    d.mode == Mode::Bootloader ? d.anti : d.battery >= 0 ? std::to_string(d.battery) + "%" : ""}},
                  4);
    }
    EndCard();
}

void PageSettings() {
    Heading("Settings");
    float w = ImMin(ImGui::GetContentRegionAvail().x, S(640));
    BeginCard("upd", w);
    SectionLabel("UPDATES");
    ToggleRow("cos", &g_settings.checkOnStart, "Check for updates when the app starts", "");
    EndCard();
    BeginCard("files", w);
    SectionLabel("DOWNLOADS");
    TextWrapped(Narrow(DownloadDir(g_settings)), col::muted, 12.5f);
    if (Button("Change folder")) {
        std::wstring f = PickFolder(g_hwnd, L"Choose download folder");
        if (!f.empty()) g_settings.downloadDir = Narrow(f);
    }
    ImGui::SameLine();
    if (Button("Open folder")) OpenFolder(DownloadDir(g_settings));
    EndCard();
    BeginCard("diag", w);
    SectionLabel("DIAGNOSTICS");
    TextWrapped("Every session is logged here: phone state, each command and its output, and every step. The newest 30 logs are kept.", col::muted, 12.5f);
    TextWrapped(Narrow(DiagFolder()), col::muted, 12.5f);
    if (Button("Open logs folder")) OpenFolder(DiagFolder());
    EndCard();
    if (Button("Save", true, S(140))) SaveSettings(g_settings);
}

// ---------- progress view ----------

void JobView() {
    JobSnapshot s = g_job->Snapshot();
    ImGui::BeginGroup();
    Heading(s.title, s.running ? "Keep the phone connected." : s.success ? "Done." : "Stopped.");
    ImGui::EndGroup();
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - S(150));
    if (s.running) {
        if (Button(g_job->cancel ? "Cancelling" : "Cancel", false, S(150), s.cancellable && !g_job->cancel)) {
            g_job->cancel = true;
            Diag("User pressed Cancel");
        }
    } else {
        if (Button("Close", false, S(150))) {
            g_job.reset();
            g_hasPending = LoadPendingFlash(g_pending);
            return;
        }
    }
    float total = ImGui::GetContentRegionAvail().x;
    float left = S(360);
    float right = total - left - S(18);
    BeginCard("steps", left);
    for (size_t i = 0; i < s.steps.size(); i++) {
        auto& st = s.steps[i];
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        float r = S(12);
        ImVec2 c(p.x + r, p.y + r);
        if (st.state == StepState::Done) {
            dl->AddCircleFilled(c, r, col::accent);
            IconAt(dl, c, icon::check, 12, IM_COL32_WHITE);
        } else if (st.state == StepState::Running) {
            dl->AddCircle(c, r - S(1), col::accent, 0, S(2));
            float t = (float)ImGui::GetTime() * 5;
            dl->PathArcTo(c, r - S(1), t, t + 1.6f, 12);
            dl->PathStroke(IM_COL32_WHITE, 0, S(2));
        } else if (st.state == StepState::Failed) {
            dl->AddCircleFilled(c, r, col::danger);
            IconAt(dl, c, icon::cross, 10, IM_COL32_WHITE);
        } else {
            dl->AddCircle(c, r - S(1), col::border, 0, S(1.5f));
            std::string n = std::to_string(i + 1);
            ImGui::PushFont(g_fonts.semibold, 12);
            ImVec2 ts = ImGui::CalcTextSize(n.c_str());
            dl->AddText(ImVec2(IM_ROUND(c.x - ts.x / 2), TextTopFor(c.y)), st.state == StepState::Skipped ? col::border : col::label, n.c_str());
            ImGui::PopFont();
        }
        ImGui::SetCursorScreenPos(ImVec2(p.x + S(36), p.y + S(1)));
        ImGui::BeginGroup();
        ImU32 tc = st.state == StepState::Pending || st.state == StepState::Skipped ? col::muted : st.state == StepState::Failed ? col::danger : col::text;
        Text(st.title, tc, g_fonts.semibold, 14);
        if (!st.detail.empty()) TextWrapped(st.detail, col::muted, 12.5f);
        ImGui::EndGroup();
        ImGui::Dummy(ImVec2(0, S(4)));
    }
    EndCard();
    ImGui::SameLine(0, S(18));
    ImGui::BeginGroup();
    BeginCard("now", right, 0, false, s.finished && !s.success ? col::dangerBg : col::card);
    if (s.running) {
        const Step* cur = nullptr;
        for (auto& st : s.steps)
            if (st.state == StepState::Running) cur = &st;
        ImVec2 tp = ImGui::GetCursorScreenPos();
        float inner = AvailW();
        Text(cur ? cur->title : "Starting", col::text, g_fonts.bold, 16);
        if (cur && cur->progress >= 0) {
            char pct[16];
            snprintf(pct, sizeof(pct), "%d%%", (int)(cur->progress * 100));
            ImVec2 tmax = ImGui::GetItemRectMax();
            ImGui::PushFont(g_fonts.semibold, 13);
            float pw = ImGui::CalcTextSize(pct).x;
            ImGui::GetWindowDrawList()->AddText(ImVec2(IM_ROUND(tp.x + inner - pw), TextTopFor((tp.y + tmax.y) / 2)), col::muted, pct);
            ImGui::PopFont();
        }
        ImGui::Dummy(ImVec2(0, S(2)));
        ProgressBar(cur ? cur->progress : -1);
        if (cur && !cur->detail.empty()) Text(cur->detail, col::muted, nullptr, 12.5f);
        if (!s.hint.empty()) {
            ImGui::Dummy(ImVec2(0, S(4)));
            Text(icon::info + std::string("  ") + s.hint, col::warn, g_fonts.semibold, 13.5f);
        }
        if (!s.cancellable) TextWrapped("The phone is being written. Do not unplug it.", col::muted, 12.5f);
    } else if (s.success) {
        Text(icon::check + std::string("  Finished"), col::ok, g_fonts.bold, 16);
        if (!s.resultNote.empty()) TextWrapped(s.resultNote, col::muted, 13);
    } else {
        Text(icon::warning + std::string("  Stopped"), col::danger, g_fonts.bold, 16);
        TextWrapped(s.error, col::text, 13.5f);
        TextWrapped("Everything that happened is saved in the diagnostics log.", col::muted, 12.5f);
        ImGui::Dummy(ImVec2(0, S(4)));
        if (g_retry) {
            if (Button("Retry from the start", true)) {
                g_retry();
                return;
            }
            ImGui::SameLine();
        }
        if (Button("Open logs folder", false)) OpenFolder(DiagFolder());
    }
    EndCard();
    float h = ImGui::GetContentRegionAvail().y - S(4);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, col::well);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(14), S(12)));
    {
        ImVec2 hp = ImGui::GetCursorScreenPos();
        SectionLabel("DETAILS");
        ImGui::PushFont(g_fonts.semibold, 12);
        ImVec2 ts = ImGui::CalcTextSize("Copy log");
        ImGui::PopFont();
        ImVec2 bp(hp.x + right - ts.x - S(4), hp.y);
        ImGui::SetCursorScreenPos(bp);
        bool copy = ImGui::InvisibleButton("copylog", ImVec2(ts.x + S(4), ts.y + S(2)));
        bool hov = ImGui::IsItemHovered();
        ImGui::PushFont(g_fonts.semibold, 12);
        ImGui::GetWindowDrawList()->AddText(ImVec2(bp.x + S(2), bp.y), hov ? col::text : col::accent, "Copy log");
        ImGui::PopFont();
        if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        if (copy) {
            std::string all;
            for (auto& l : s.log) all += l + "\n";
            ImGui::SetClipboardText(all.c_str());
        }
        ImGui::SetCursorScreenPos(ImVec2(hp.x, ImGui::GetCursorScreenPos().y));
    }
    h = ImGui::GetContentRegionAvail().y - S(4);
    ImGui::BeginChild("log", ImVec2(right, ImMax(h, S(160))), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_Borders);
    ImGui::PushFont(g_fonts.mono, 12.5f);
    ImGui::PushStyleColor(ImGuiCol_Text, col::muted);
    for (auto& l : s.log) ImGui::TextUnformatted(l.c_str());
    if (s.running && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - S(40)) ImGui::SetScrollHereY(1.0f);
    ImGui::PopStyleColor();
    ImGui::PopFont();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    ImGui::EndGroup();
}

// ---------- confirmation dialogs ----------

void ConfirmDialog(const DeviceInfo& d) {
    if (g_confirm == Confirm::None) return;
    if (!ImGui::IsPopupOpen("confirm")) ImGui::OpenPopup("confirm");
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x / 2, vp->Pos.y + vp->Size.y / 2), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(S(480), 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(26), S(24)));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, S(18));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 1);
    if (ImGui::BeginPopupModal("confirm", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_AlwaysAutoResize)) {
        auto close = [] {
            g_confirm = Confirm::None;
            ImGui::CloseCurrentPopup();
        };
        float bw = S(140);
        auto phoneLine = [&]() {
            Text("Phone", col::label, nullptr, 12);
            Text("Xiaomi 17 Ultra  ·  " + d.serial + (d.slot.empty() ? "" : "  ·  slot " + d.slot), col::text, g_fonts.semibold, 14);
        };
        if (g_confirm == Confirm::Reboot) {
            Text("Restart to " + g_rebootTitle + "?", col::text, g_fonts.bold, 20);
            ImGui::Dummy(ImVec2(0, S(2)));
            phoneLine();
            ImGui::Dummy(ImVec2(0, S(2)));
            TextWrapped("The phone restarts now. Apps that are open on it are closed.", col::muted, 13.5f);
            ImGui::Dummy(ImVec2(0, S(8)));
            if (Button("Cancel", false, bw)) close();
            ImGui::SameLine();
            if (Button("Restart", true, bw)) {
                Mode target = g_rebootTarget;
                std::string title = g_rebootTitle;
                Diag("User confirmed: Restart to " + title + ". Phone " + d.serial + " in " + ModeName(d.mode));
                close();
                g_monitor.Select(d.serial);
                StartJob("Restart to " + title, [target](JobPtr j, Context c) { RunReboot(j, c, target); }, false);
            }
        } else if (g_confirm == Confirm::EraseData) {
            Text("Erase all data?", col::text, g_fonts.bold, 20);
            TextWrapped("A clean install erases the phone's storage. Apps, photos, messages and files on the phone are deleted and cannot be restored.", col::muted, 13.5f);
            Text("Type ERASE to continue", col::label, nullptr, 12);
            ImGui::SetNextItemWidth(-1);
            ImGui::InputText("##erase", g_eraseBuf, sizeof(g_eraseBuf), ImGuiInputTextFlags_CharsUppercase);
            ImGui::Dummy(ImVec2(0, S(6)));
            if (Button("Keep my data", false, bw)) {
                g_clean = false;
                close();
            }
            ImGui::SameLine();
            if (Button("Erase data", false, bw, strcmp(g_eraseBuf, "ERASE") == 0, true)) {
                g_clean = true;
                close();
            }
        } else {
            const char* title = g_confirm == Confirm::StartFirst ? "Start first install?" : g_confirm == Confirm::StartBackup ? "Start backup?" : g_confirm == Confirm::StartFirmware ? (g_modemOnly ? "Flash modem?" : "Flash firmware?") : "Start install?";
            Text(title, col::text, g_fonts.bold, 20);
            ImGui::Dummy(ImVec2(0, S(2)));
            phoneLine();
            ImGui::Dummy(ImVec2(0, S(2)));
            std::string what, data = "Your data is kept.";
            ImU32 dataCol = col::ok;
            auto roms = ReleasesOf(ReleaseKind::Rom);
            auto kernels = ReleasesOf(ReleaseKind::Kernel);
            auto fws = ReleasesOf(ReleaseKind::Firmware);
            if (g_confirm == Confirm::StartRom && g_romSel < (int)roms.size()) what = ReleaseLabel(*roms[g_romSel]) + ", GApps: " + GappsName(g_gapps);
            if (g_confirm == Confirm::StartFirst && g_romSel < (int)roms.size() && g_firstFwSel < (int)fws.size())
                what = ReleaseLabel(*fws[g_firstFwSel]) + ", " + (g_modem == 1 ? "Global" : "Chinese") + " modem, then " + ReleaseLabel(*roms[g_romSel]) +
                       ", GApps: " + GappsName(g_gapps);
            if (g_confirm == Confirm::StartRom && d.suPresent) what += ". Root is removed.";
            if (g_confirm == Confirm::StartKernel && g_kernelSel < (int)kernels.size()) what = ReleaseLabel(*kernels[g_kernelSel]);
            if (g_confirm == Confirm::StartLocal) what = Narrow(g_localPath) + ", GApps: " + GappsName(g_gapps);
            if (g_confirm == Confirm::StartFirmware && g_fwSel < (int)fws.size())
                what = ReleaseLabel(*fws[g_fwSel]) + (g_modemOnly ? ", modem only" : "") + ", " + (g_modem == 1 ? "Global" : "Chinese") + " modem";
            if (g_confirm == Confirm::StartBackup) {
                what = std::string(g_backupMethod == 0 ? "Root in Android" : "Lineage recovery") + " to " + g_settings.backupDir;
                data = "Nothing on the phone is changed.";
            }
            if (g_confirm == Confirm::StartFirst ||
                ((g_confirm == Confirm::StartRom || (g_confirm == Confirm::StartLocal && g_localKind == 0)) && g_clean)) {
                data = "All data on the phone will be erased.";
                dataCol = col::danger;
            }
            Text(g_confirm == Confirm::StartBackup ? "Folder" : "Package", col::label, nullptr, 12);
            TextWrapped(what, col::text, 13.5f);
            ImGui::Dummy(ImVec2(0, S(2)));
            Text(data, dataCol, g_fonts.semibold, 13.5f);
            if (g_confirm != Confirm::StartBackup)
                TextWrapped("The bootloader lock state is never changed. Keep the cable connected until the tool says it is finished.", col::muted, 12.5f);
            bool typed = true;
            if (g_confirm == Confirm::StartFirst) {
                ImGui::Dummy(ImVec2(0, S(4)));
                Text("Type ERASE to continue", col::label, nullptr, 12);
                ImGui::SetNextItemWidth(-1);
                ImGui::InputText("##erase2", g_eraseBuf, sizeof(g_eraseBuf), ImGuiInputTextFlags_CharsUppercase);
                typed = strcmp(g_eraseBuf, "ERASE") == 0;
            }
            ImGui::Dummy(ImVec2(0, S(8)));
            if (Button("Cancel", false, bw)) close();
            ImGui::SameLine();
            if (Button("Start", true, bw, typed)) {
                Diag("User confirmed: " + std::string(title) + " " + what + ". " + data + " Phone " + d.serial + " slot " + d.slot);
                Confirm which = g_confirm;
                close();
                g_monitor.Select(d.serial);
                if (which == Confirm::StartFirst) {
                    FirstInstallOptions o;
                    o.firmware.release = std::make_shared<Release>(*fws[g_firstFwSel]);
                    o.firmware.modem = g_modem == 1 ? ModemChoice::Global : ModemChoice::Chinese;
                    o.rom.release = std::make_shared<Release>(*roms[g_romSel]);
                    o.rom.gapps = CurrentGapps();
                    o.rom.gappsFile = g_gappsFile;
                    o.rom.cleanInstall = true;
                    StartJob("First install", [o](JobPtr j, Context c) { RunFirstInstall(j, c, o); }, true);
                } else if (which == Confirm::StartRom) {
                    RomOptions o;
                    o.release = std::make_shared<Release>(*roms[g_romSel]);
                    o.gapps = CurrentGapps();
                    o.gappsFile = g_gappsFile;
                    o.cleanInstall = g_clean;
                    StartJob("Installing " + ReleaseLabel(*o.release), [o](JobPtr j, Context c) { RunRomInstall(j, c, o); }, true);
                } else if (which == Confirm::StartKernel) {
                    ImageOptions o;
                    o.release = std::make_shared<Release>(*kernels[g_kernelSel]);
                    StartJob("Installing " + ReleaseLabel(*o.release), [o](JobPtr j, Context c) { RunImageFlash(j, c, o); }, true);
                } else if (which == Confirm::StartLocal && g_localKind == 0) {
                    RomOptions o;
                    o.localZip = g_localPath;
                    o.gapps = CurrentGapps();
                    o.gappsFile = g_gappsFile;
                    o.cleanInstall = g_clean;
                    StartJob("Installing ROM package", [o](JobPtr j, Context c) { RunRomInstall(j, c, o); }, true);
                } else if (which == Confirm::StartLocal) {
                    ImageOptions o;
                    o.localFolder = g_localPath;
                    o.gapps = CurrentGapps();
                    o.gappsFile = g_gappsFile;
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
                    o.folder = Widen(g_settings.backupDir) + L"\\Xiaomi17Ultra-backup-" + Widen(stamp);
                    StartJob("Backup", [o](JobPtr j, Context c) { RunBackup(j, c, o); }, false);
                }
            }
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(3);
}

}  // namespace

void Init(HWND__* hwnd) {
    g_hwnd = hwnd;
    DiagOpen();
    Diag(std::string("LOS Xiaomi 17 Ultra Flasher ") + kAppVersion + " started");
    g_settings = LoadSettings();
    g_hasPending = LoadPendingFlash(g_pending);
    if (g_hasPending) Diag("Unfinished flash recorded: " + g_pending.what + " on " + g_pending.serial + ", started " + g_pending.date);
    if (g_settings.checkOnStart) FetchReleases();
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
            Diag("Platform tools " + t.version + " ready, signed by Google");
        } else {
            std::lock_guard<std::mutex> l(g_mu);
            g_toolsError = err;
            g_toolsStatus = "Platform tools missing";
            Diag("Platform tools failed: " + err);
        }
        while (!g_quit) {
            if (g_toolsReady && !g_jobActive) g_monitor.Refresh();
            for (int i = 0; i < 15 && !g_quit; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    });
}

void Frame() {
    DeviceInfo d = g_monitor.Get();
    bool romNew = false;
    std::lock_guard<std::mutex> l(g_mu);
    for (auto& r : g_releases)
        if (r.kind == ReleaseKind::Rom && r.manifest.valid) {
            romNew = !d.romBuild.empty() && r.manifest.build > d.romBuild;
            break;
        }

    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::Begin("root", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                      ImGuiWindowFlags_NoBringToFrontOnFocus);
    Sidebar(romNew);
    ImGui::SameLine(0, 0);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(S(30), S(26)));
    ImGui::BeginChild("main", ImVec2(0, -S(32)), ImGuiChildFlags_AlwaysUseWindowPadding);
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
    }
    ConfirmDialog(d);
    ImGui::EndChild();
    ImGui::PopStyleVar();
    StatusBar(d);
    ImGui::End();
}

void Shutdown() {
    g_quit = true;
    if (g_pollThread.joinable()) g_pollThread.join();
}

bool Busy() { return g_job && g_job->Snapshot().running; }

}  // namespace app
