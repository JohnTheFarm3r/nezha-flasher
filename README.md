# LOS Xiaomi 17 Ultra Flasher

Installs and updates LineageOS on the Xiaomi 17 Ultra (nezha), from a Windows PC or from another Android phone.

| Version | Runs on | Get it |
|---|---|---|
| Windows | A PC with a USB cable to the phone | [Download the exe](#windows) |
| Android | Another phone with a USB cable to the Xiaomi 17 Ultra, no root needed | [Download the APK](#android) |

https://github.com/user-attachments/assets/1d7555c0-d4d7-415d-9fbd-d49eb9deed3a

## Features

Both versions have the same pages and flashing steps.

- Update: flashes a new ROM with `fastboot update` and keeps your data, firmware and modem
- First install from HyperOS: flashes firmware with the Chinese or Global modem, then the ROM, and erases data
- Kernel updates and flashing images or ROM packages from the PC or phone the tool runs on
- GApps: the latest MindTheGapps or your own ZIP, sideloaded from recovery after flashing
- Expert settings: an additional ZIP of your choice, such as a root method or a mod, sideloaded after GApps
- Backups of device data, firmware, boot images and system partitions with root or Lineage recovery
- Restart to system, recovery, bootloader, fastbootd or sideload
- Checks for new releases when the app starts and shows a notice for a new ROM or kernel, once per release, also without a phone connected
- Tells you when there is a newer flasher
- Beta ROMs and kernels are listed apart from the stable releases and need two confirmations
- Asks before it closes during a flash (Windows), or goes on in the background (Android)
- Android: adb and fastboot are part of the app

The tool only reads the bootloader state, it doesn't attempt to mess with it.

## Disclaimer

Use at your own risk, just like when flashing mods, custom ROMs or kernels. I don't take any responsibility if you mess your device up. The Windows tool is used daily by me and was tested a lot. Neither version is able to relock your bootloader or similar.

## Download

### Windows

**[Download LOS-Xiaomi17Ultra-Flasher-1.1.4.exe](https://github.com/JohnTheFarm3r/nezha-flasher/releases/download/v1.1.4/LOS-Xiaomi17Ultra-Flasher-1.1.4.exe)** (version 1.1.4)

No installer: run the exe. Android platform tools are downloaded from Google on first start.

On first start, Windows Defender SmartScreen may show "Windows protected your PC" and block the launch. Click **More info**, then **Run anyway**. This is normal for unsigned exe files that Microsoft has not verified (whitelisted) yet; it only has to be allowed once.

### Android

**[Download LOS-Xiaomi17Ultra-Flasher-1.1.4.apk](https://github.com/JohnTheFarm3r/nezha-flasher/releases/download/v1.1.4/LOS-Xiaomi17Ultra-Flasher-1.1.4.apk)** (version 1.1.4)

Open the APK on the phone and allow your browser or file manager to install apps when Android asks. The source is on the [`android` branch](https://github.com/JohnTheFarm3r/nezha-flasher/tree/android).

It needs a phone with Android 10 or newer, a 64-bit ARM processor and USB host support (OTG), and a USB cable that carries data.

1. Turn on USB debugging on the Xiaomi 17 Ultra and connect both phones.
2. When Android asks for access to the USB device, tick **Always open** and tap **OK**. It can ask once for each mode the phone restarts into.
3. Allow USB debugging on the Xiaomi 17 Ultra.

Keep the app open and the screen on while it flashes. Do not swipe the app away or force stop it.

If the phone is not found after it restarts into another mode, unplug the cable and plug it in again.

## Build

### Windows

Requires Visual Studio 2022 or newer with the C++ desktop workload.

```
build.bat
```

The exe is written to `build\`.

### Android

Requires JDK 17 or newer and the Android SDK with NDK 28.2.13676358 and CMake 3.22.1.

```
git clone -b android https://github.com/JohnTheFarm3r/nezha-flasher.git
cd nezha-flasher/android
gradlew assembleDebug
```

The APK is written to `android/app/build/outputs/apk/debug/`. How the app works and where its parts come from is in its [README](https://github.com/JohnTheFarm3r/nezha-flasher/blob/android/android/README.md).

## License

GPL-3.0. Third party code in `third_party` keeps its own license: Dear ImGui (MIT), nlohmann/json (MIT), miniz (MIT).
