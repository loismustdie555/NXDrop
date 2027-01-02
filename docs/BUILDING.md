# Building NXDrop

Linux, devkitPro with `switch-dev switch-sdl2 switch-sdl2_ttf switch-sdl2_image switch-curl switch-zlib switch-zstd switch-ntfs-3g switch-lwext4` in `/opt/devkitpro`, and [libusbhsfs](https://github.com/DarkMatterCore/libusbhsfs), see below; for the tests also g++, zlib, zstd, SDL2 with ttf and image, `mtp-tools`, `zip`, `unzip`, and `mono-mcs` with Windows Forms for the PC window. On Windows `pc/build.cmd` builds that window with the compiler that every Windows has.

libusbhsfs (USB drives) is not in devkitPro's shop. Once:
```
git clone https://github.com/DarkMatterCore/libusbhsfs
cd libusbhsfs
git checkout 3b897ed6a79c910aa3f13693f17b80afb802b3b5
make BUILD_TYPE=GPL install
```

| Command | Does |
|---|---|
| `tools/release.sh` | everything: builds anew, runs all tests, checks the finished file, packs the source. Use this one |
| `make` | only the program: `out/NXDrop.nro` |
| `make check` | the tests on the PC |
| `make -C tests foreign` | the same USB part against libmtp's own programs |
| `make -C tests nsz` | unpacking compared with nsz itself, the tool that made NSZ (`pip install nsz`). All keys and titles in it are invented |
| `make -C tests web` | the web server with friendly and unfriendly requests |
| `python3 tests/web_page.py tests/build/web_server FOLDER` | the page in Chromium (needs `playwright`) |
| `make -C tests langs` | every screen in every language: nothing cut off, nothing on top of something else |
| `python3 tools/languages.py check` | all translations are complete and their placeholders fit |
| `make -C tests monkey` | presses buttons at random on all screens and looks at the saves afterwards |
| `tests/pc_test.sh FOLDER` | the PC window's inside, on a folder that an emulator itself has written (`tests/emulator-sample.tar.xz`), and NXDrop reading what it made |
| `make -C tests shots` | pictures of all screens in `tests/build/shots` |
| `make EMULATOR=1 elf` | for an emulator without firmware files: no USB, no system fonts, no titles. Tests decrypting and unpacking if samples lie in `selftest` on the card, backs up and restores invented saves through the real save services, and with `selftest/link.txt` (`send direct`, `receive router`, ...) two of them pass saves to each other |
| `tools/make_assets.py` | icons, pictures and spare font again |

## How it is put together
| Folder in `source/` | What |
|---|---|
| `core` | rules for files, checking, two-thread copying, job list, text. Runs on a PC too. `volumes.cpp` puts the SD card and the USB drives into one tree: a drive lies under `/usb1:` |
| `mtp` | the file protocol: `responder.cpp` answers the PC, `transport.hpp` is the cable |
| `install` | reading the four kinds of file (`nsp.cpp`), unpacking (`ncz.cpp`), checking, the question, installing. `Target` is the console's side. `pack.cpp` makes a backup of a title; there `Shelf` is the console's side |
| `saves` | `work.cpp` packs, checks and puts back a save, `saves.cpp` is the list and the order of work, `link.cpp` console to console, `drive.cpp` the drive "Game Saves" |
| `web` | files over Wi-Fi: `web.cpp` is the server, the page is `romfs/web/index.html` |
| `qr` | Project Nayuki's QR code generator, unchanged |
| `app` | settings, file jobs, all screens; `update.cpp` looks for a new version and keeps the one before |
| `ui` | drawing on SDL2 |
| `platform/switch` | USB port, SD card, USB drives (`drives.cpp`), title services, buttons, fonts. `platform/host`: stand-ins for tests |
`tests/fake_libnx` and `fake_nx.cpp` imitate the console's USB service, so that the real `usb.cpp` is tested on a PC. In `tests/drives_test.cpp` folders stand in for USB drives; they are pulled out in the middle of everything. `tests/libusb_shim.c` lets real MTP programs talk to the responder.

`mtp` and `web` are two fronts for the same `Store`s; files, checking, questions and screens are shared.
Logs are in `switch/NXDrop/logs`, apart from everything else, so that the folder can be sent: `log.txt` is this start, `log-1.txt` to `log-4.txt` the four before.
