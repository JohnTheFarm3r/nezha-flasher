# LOS Xiaomi 17 Ultra Flasher for browsers

Installs and updates LineageOS on the Xiaomi 17 Ultra (nezha) from a web page, on Windows and Linux.

**[Open the flasher](https://johnthefarm3r.github.io/nezha-flasher/)** in Chrome, Edge, Brave or another Chromium browser. Firefox and Safari have no USB access for web pages.

It has the pages and flashing steps of the Windows and Android versions. What is different in a browser:

- adb and fastboot are part of the page.
- The browser asks for the phone once for each mode it restarts into. Click **Connect phone** and choose it. After that, the page connects to the phone in that mode by itself.
- Only one program can use the phone at a time. Close other tools that use adb or fastboot.
- Downloads are kept in the browser's own storage. Settings shows their size and clears them.
- A backup is copied into the browser first and then saved as one ZIP.
- Notifications for new releases come while the page is open, also in a background tab. Installed as an app, some browsers also check while it is closed.
- Keep the page open and the cable connected while it flashes.

Releases come from [nezha-flasher](https://github.com/JohnTheFarm3r/nezha-flasher/releases). Web pages cannot read release files, so [nezha-flasher-files](https://github.com/JohnTheFarm3r/nezha-flasher-files) holds a copy of each. Every download is checked with its SHA-256.

## Disclaimer

Use at your own risk, just like when flashing mods, custom ROMs or kernels. I don't take any responsibility if you mess your device up.

## Development

Plain JavaScript modules without a build step. `node --test` runs the tests with a simulated phone. `version.js` holds the version: open pages offer to load a newer one.
