#pragma once
#include <memory>
#include <string>
#include <vector>

#include "device.h"
#include "github.h"
#include "job.h"
#include "platform_tools.h"
#include "settings.h"

enum class GappsChoice { Latest, File, None };
enum class ModemChoice { Chinese, Global };
enum class BackupMethod { Root, Recovery };

struct Context {
    PlatformTools tools;
    Settings settings;
    DeviceMonitor* monitor = nullptr;
};

struct RomOptions {
    std::shared_ptr<const Release> release;  // or localZip
    std::wstring localZip;
    GappsChoice gapps = GappsChoice::Latest;
    std::wstring gappsFile;
    std::wstring extraZip;             // additional ZIP, sideloaded after GApps; empty for none
    bool cleanInstall = false;         // only after the confirmation dialog
};

struct ImageOptions {
    std::shared_ptr<const Release> release;  // kernel release, or localFolder
    std::wstring localFolder;
    GappsChoice gapps = GappsChoice::None;
    std::wstring gappsFile;
    std::wstring extraZip;
};

struct FirmwareOptions {
    std::shared_ptr<const Release> release;
    ModemChoice modem = ModemChoice::Chinese;
    bool modemOnly = false;
};

// Coming from HyperOS: firmware with the chosen modem, then the ROM with a data wipe, in one run.
struct FirstInstallOptions {
    FirmwareOptions firmware;
    RomOptions rom;  // cleanInstall is ignored, the wipe is always done
};

struct GappsOptions {
    GappsChoice gapps = GappsChoice::Latest;  // Latest or File
    std::wstring gappsFile;
};

struct BackupOptions {
    BackupMethod method = BackupMethod::Root;
    bool deviceData = true, firmware = true, bootImages = false, system = false;
    std::wstring folder;
};

// Each runs on the calling thread and reports through the job.
void RunRomInstall(JobPtr job, Context ctx, RomOptions opt);
void RunImageFlash(JobPtr job, Context ctx, ImageOptions opt);
void RunFirmwareFlash(JobPtr job, Context ctx, FirmwareOptions opt);
void RunFirstInstall(JobPtr job, Context ctx, FirstInstallOptions opt);
void RunGappsOnly(JobPtr job, Context ctx, GappsOptions opt);  // sideloads GApps from recovery, nothing else
void RunBackup(JobPtr job, Context ctx, BackupOptions opt);
void RunReboot(JobPtr job, Context ctx, Mode target);

// Validates fastboot-info.txt of a ROM package against the allowlists.
bool CheckFastbootInfo(const std::string& text, std::string& error, int& flashCount);

// Image files of a local folder that this tool would flash, in flash order.
std::vector<std::string> LocalImages(const std::wstring& folder);

extern std::atomic<bool> g_jobActive;
