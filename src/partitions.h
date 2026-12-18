#pragma once
#include <string>
#include <vector>

// Every partition this tool may write. Nothing outside these lists is ever flashed.

// Bootloader fastboot, written to the current slot. Order matches the tested install script.
inline const std::vector<std::string> kBootStage = {
    "vbmeta", "vbmeta_system", "boot", "init_boot", "vendor_boot", "dtbo", "recovery", "pvmfw", "vendor_kernel_boot",
};

// Fastbootd logical partitions, written to the current slot.
inline const std::vector<std::string> kLogical = {
    "system", "system_ext", "product", "vendor", "odm", "system_dlkm", "vendor_dlkm", "odm_dlkm",
};

struct FirmwareImage {
    const char* partition;  // flashed as <partition>_ab
    unsigned long long size;
};

// Firmware images, flash order and exact sizes of OS4.0.4.0.XPACNXM.
inline const std::vector<FirmwareImage> kFirmware = {
    {"abl", 335872}, {"xbl", 1186784}, {"xbl_config", 393256}, {"multiimgqti", 12088},
    {"multiimgoem", 32768}, {"tme_seq_patch", 4864}, {"tme_fw", 207936}, {"tme_config", 43760},
    {"xbl_ac_config", 44388}, {"uefi", 2793272}, {"aop", 421652}, {"aop_config", 28568},
    {"tz", 4229516}, {"hyp", 1531512}, {"modem", 167772160}, {"modemfirmware", 176959488},
    {"bluetooth", 8388608}, {"dsp", 77594624}, {"keymaster", 3363272}, {"spuservice", 90568},
    {"devcfg", 57192}, {"qupfw", 64720}, {"uefisecapp", 201160}, {"imagefv", 6299648},
    {"shrm", 183072}, {"cpucp", 454284}, {"idmanager", 65992}, {"featenabler", 105440},
    {"xbl_ramdump", 896920}, {"cpucp_dtb", 12088}, {"soccp", 8388608}, {"soccp_debug", 72480},
    {"soccp_dcd", 20328}, {"pdp", 376696}, {"pdp_cdb", 12088}, {"tz_ac_config", 64868},
    {"hyp_ac_config", 77156}, {"dcp", 8388608}, {"tz_qti_config", 138596}, {"secretkeeper", 1053128},
    {"vm-bootsys", 33018052}, {"qtvm_dtbo", 5242880}, {"pvmfw", 1048576}, {"countrycode", 1048576},
};

// modemfirmware has two variants. The user picks one before flashing.
inline constexpr unsigned long long kModemCnSize = 176959488;      // OS4.0.4.0 Chinese
inline constexpr unsigned long long kModemGlobalSize = 177156096;  // OS4.0.8.0 global

inline bool FirmwareSizeOk(const std::string& partition, const std::string& variant, unsigned long long size) {
    if (partition == "modemfirmware") {
        if (variant == "cn") return size == kModemCnSize;
        if (variant == "global") return size == kModemGlobalSize;
        return false;
    }
    if (!variant.empty()) return false;
    for (auto& f : kFirmware)
        if (partition == f.partition) return size == f.size;
    return false;
}

// Partitions unique to each phone. Backup only.
inline const std::vector<std::string> kDeviceData = {"persist", "modemst1", "modemst2", "fsg", "fsc"};

inline bool Contains(const std::vector<std::string>& v, const std::string& s) {
    for (auto& x : v)
        if (x == s) return true;
    return false;
}

inline bool IsFirmwarePartition(const std::string& p) {
    for (auto& f : kFirmware)
        if (p == f.partition) return true;
    return false;
}

inline const char* kProduct = "nezha";
