# LOS Xiaomi 17 Ultra Flasher

Windows tool to install and update LineageOS on the Xiaomi 17 Ultra (nezha).

## Features

- Update: flashes a new ROM with `fastboot update` and keeps your data, firmware and modem
- First install from HyperOS: flashes firmware with the Chinese or Global modem, then the ROM, and erases data
- Kernel updates and flashing images or ROM packages from this PC
- GApps: the latest MindTheGapps or your own ZIP, sideloaded from recovery after flashing
- Backups of device data, firmware, boot images and system partitions with root or Lineage recovery
- Restart to system, recovery, bootloader, fastbootd or sideload
- Checks for new releases when the app starts

The bootloader lock state is never changed. Every flash checks the phone model, serial and active slot first.

## Download

Get the latest `LOS-Xiaomi17Ultra-Flasher.exe` from Releases. Android platform tools are downloaded from Google on first start.

## Build

Requires Visual Studio 2022 or newer with the C++ desktop workload.

```
build.bat
```

The exe is written to `build\`.

## License

GPL-3.0. Third party code in `third_party` keeps its own license: Dear ImGui (MIT), nlohmann/json (MIT), miniz (MIT).
