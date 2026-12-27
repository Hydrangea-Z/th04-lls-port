# TH04 Lotus Land Story · Native Port

A C++17 Windows x64 and Linux port of ZUN's PC-98 game *Touhou 4: Lotus Land Story* (東方幻想郷). This repository contains the development snapshot with local changes to practice mode, replay recording and playback, and Windows presentation.

The port is based on [N0zoM1z0/th04 at commit 8468c6f](https://github.com/N0zoM1z0/th04/tree/8468c6ff9d80b2d4b9afe419c05900f412f10c93) from the `port/modern-64` branch. See the [upstream project](https://github.com/N0zoM1z0/th04) for the PC-98 DOS reconstruction and portable documentation.

## Build

Use CMake 3.16 or newer, Ninja, and a 64-bit C++17 toolchain. On Windows, use MinGW-w64 GCC (for example, MSYS2 UCRT64). On Linux, install GCC, pkg-config and the SDL2 development package. Install zlib development files or let CMake fetch its pinned source archive. To use a local copy of the pinned archive, pass `-DTH04_ZLIB_ARCHIVE=/path/to/zlib-1.4.tar.gz`.

```sh
cmake -S port64 -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --target th04-port64
```

The Windows build can also use `port64\build-windows.bat` from an environment with GCC, CMake and Ninja on `PATH`. The checked-in source builds without any original game files.

## Run with your own game data

Use Python 3.9 or newer and an installed copy of the Japanese full version. See the [upstream data preparation guide](https://github.com/N0zoM1z0/th04/blob/8468c6ff9d80b2d4b9afe419c05900f412f10c93/docs/PREPARE_DATA.md) for supported media and offline setup.

```sh
python port64/prepare_assets.py --game-dir /path/to/TH04-original --output-dir run --fetch-support
```

On Windows, copy `th04-port64.exe` and `port64/Play.bat` into `run`, then run `Play.bat`. On Linux, run the following from the checkout.

```sh
./build/th04-port64 --hdi run/th04.hdi --font-bmp run/FREECG98.BMP --save-dir run/save-normal --title --audio --pmd-driver pmd86 --opna-rom run/ym2608_adpcm_rom.bin
```

## In-game options

- **Input Mode** defaults to **Original**, which uses PC-98 keyboard sampling. **Enhanced** buffers short keyboard presses for gameplay, including movement, Shot and Bomb. Hold Shift for focused movement. Replays use the input recorded by the game.
- **Hitboxes** can show the player marker while focused or together with hazard outlines. The diamond marks the player's collision center.
- **Smooth Motion** is an optional Windows setting that interpolates standard enemy bullets, player shots and items between game updates. The Windows GDI path also clears the black bars separately to avoid flashing the game viewport during a repaint.

## Source review

- `port64/view.cpp` and `port64/host_window.*` handle rendering, presentation and host timing.
- `port64/native_replay.*` handles the replay file format. `port64/practice_*` contains practice UI, settings and boss setup.
- The CMake project registers contract tests. These three can run without game assets.

```sh
cmake --build build --target th04-port64-host-window-contracts th04-port64-native-replay-contracts th04-port64-practice-menu-contracts
ctest --test-dir build -R "host-window-contracts|native-replay-contracts|practice-menu-contracts" --output-on-failure
```

Original game data, fonts, ROMs, patch assets, custom artwork, and binaries are not distributed here. Touhou Project and the original game are by ZUN / Team Shanghai Alice. See the [MIT license](LICENSE) for project source and the [BSD-3-Clause license](port64/vendor/ymfm/LICENSE) for ymfm. The [upstream credits](https://github.com/N0zoM1z0/th04/tree/8468c6ff9d80b2d4b9afe419c05900f412f10c93#credits) acknowledge the reconstruction and port's other dependencies.
