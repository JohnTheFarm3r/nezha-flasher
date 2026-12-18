# LOS Xiaomi 17 Ultra Flasher

Windows tool to install and update LineageOS on the Xiaomi 17 Ultra (nezha).

https://github.com/user-attachments/assets/1d7555c0-d4d7-415d-9fbd-d49eb9deed3a

## Features

- Update: flashes a new ROM with `fastboot update` and keeps your data, firmware and modem
- First install from HyperOS: flashes firmware with the Chinese or Global modem, then the ROM, and erases data
- Kernel updates and flashing images or ROM packages from this PC
- GApps: the latest MindTheGapps or your own ZIP, sideloaded from recovery after flashing
- Backups of device data, firmware, boot images and system partitions with root or Lineage recovery
- Restart to system, recovery, bootloader, fastbootd or sideload
- Checks for new releases when the app starts

The tool only reads the bootloader state, it doesn't attempt to mess with it.

## Disclaimer

Use at your own risk, just like when flashing mods, custom ROMs or kernels. I don't take any responsibility if you mess your device up. The tool is used daily by me and was tested a lot, and it has no ability to relock your bootloader or similar.

## Download

**[Download LOS-Xiaomi17Ultra-Flasher-1.0.1.exe](https://github.com/JohnTheFarm3r/nezha-flasher/releases/download/v1.0.1/LOS-Xiaomi17Ultra-Flasher-1.0.1.exe)** (version 1.0.1)

No installer: run the exe. Android platform tools are downloaded from Google on first start.

On first start, Windows Defender SmartScreen may show "Windows protected your PC" and block the launch. Click **More info**, then **Run anyway**. This is normal for unsigned exe files that Microsoft has not verified (whitelisted) yet; it only has to be allowed once.

## Build

Requires Visual Studio 2022 or newer with the C++ desktop workload.

```
build.bat
```

The exe is written to `build\`.

## License

GPL-3.0. Third party code in `third_party` keeps its own license: Dear ImGui (MIT), nlohmann/json (MIT), miniz (MIT).
