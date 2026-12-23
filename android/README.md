# Xiaomi 17 Ultra Flasher for Android

The flasher as an Android app. It installs and updates LineageOS on a Xiaomi 17 Ultra (nezha) that is connected with a USB cable to the phone the app runs on. No root is needed.

It shares its pages and flashing steps with the Windows tool. This branch holds both, so changes can be merged between them.

## What you need

- A phone with Android 10 or newer, a 64-bit ARM processor and USB host support (OTG)
- A USB cable that carries data between the two phones
- Free storage for the ROM download and its unpacked images

## Connect

1. On the Xiaomi 17 Ultra, turn on USB debugging in Developer options.
2. Connect both phones. If nothing is found, open the USB settings on one of them and let the phone with the app control USB.
3. When Android asks for access to the USB device, tick **Always open** and tap **OK**. Android, recovery, sideload, the bootloader and fastbootd can each count as a new device, so it asks once for each. Without the tick it asks on every connection. Keep the app open while flashing.
4. Allow USB debugging on the Xiaomi 17 Ultra.

## How it works

adb and fastboot are part of the app. Android only lets the app itself use a USB device, not the programs it starts, so the app passes their data on: adb connects to a socket file in the app's private folder, and fastboot uses its TCP protocol on a loopback port that is open only while fastboot runs.

## Build

Requires JDK 17 or newer and the Android SDK with NDK 28.2.13676358 and CMake 3.22.1.

```
cd android
gradlew assembleDebug
```

The APK is written to `android/app/build/outputs/apk/debug/`.

`gradlew assembleRelease` writes `LOS-Xiaomi17Ultra-Flasher-<version>.apk` to `android/app/build/release/`. It is signed when `nezhaFlasherStoreFile`, `nezhaFlasherStorePassword`, `nezhaFlasherKeyAlias` and `nezhaFlasherKeyPassword` are set in your own `~/.gradle/gradle.properties`.

`app/src/main/jniLibs/arm64-v8a` holds adb, fastboot, mke2fs and make_f2fs. `tools/build_platform_tools.sh` builds them on Linux from [android-tools](https://github.com/nmeum/android-tools) 37.0.1, with checked downloads and the patches in `tools/patches`. `tools/make_icons.py` builds the icon font.

## Third party

- adb, fastboot and make_f2fs from the Android Open Source Project, and mke2fs from e2fsprogs, packaged by android-tools (Apache 2.0, GPL-2.0 and others)
- Android patches from [Termux](https://github.com/termux/termux-packages)
- Icons from [Fluent UI System Icons](https://github.com/microsoft/fluentui-system-icons) (MIT)
- Inter and JetBrains Mono (OFL)
