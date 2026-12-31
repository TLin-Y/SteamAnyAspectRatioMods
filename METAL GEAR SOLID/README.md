# METAL-GEAR-SOLID-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![METAL GEAR SOLID at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/METAL%20GEAR%20SOLID/demo.jpg)

For METAL GEAR SOLID and its VR Missions, Master Collection Version on Steam. The game fills the whole screen, from 4:3 up to ultrawide and triple-monitor setups, and it is always drawn sharp at your resolution. On 4:3 and 16:10 the HUD sits at the screen edges. On ultrawide screens it stays in a centred 16:9 block. Codec calls and menus keep their original 4:3 shape in the middle. Movies are larger, without stretching.

## 1. Install

Extract the ZIP into the game folder, beside `METAL GEAR SOLID.exe`.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="d3d11=n,b" %command%`

For Winlator / Wine, add the environment variable `WINEDLLOVERRIDES` with the value `d3d11=n,b`.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `MGS1_ARFix.ini`. `0` uses your screen size (default). Any other size runs the game in a borderless window of that size. After connecting or disconnecting a TV, restart the game.

## 4. Settings (MGS1_ARFix.ini)

Restart the game after a change.

- CutsceneBars: `false` removes the black bars from cutscenes (default). `true` is the original.
- MovieSize: 0 = original, 1 = large with room for subtitles (default), 2 = whole screen.
- Skip: `true` skips the company logos and notices before the start menu.
- SmoothMotion: `true` shows 60 pictures per second instead of 30 (default). The game speed stays the same. `false` is the original.
- MotionBlur: `true` is the original (default). `false` removes the blur that some story scenes put over the picture, so they look sharper.
- HUD Enabled: `false` leaves the HUD, codec calls and menus stretched, and turns SmoothMotion off.
- Layout: HUD position. 0 = centred, 1 = screen edges, 2 = edges on 16:10 and 4:3, centred on ultrawide (default).

The mod sets **Resolution Settings** and **Game Screen Settings** in the game's own Screen options, so changing them there has no effect. The start menu stays 16:9.

## 5. With MGSM2Fix

Use only one. This mod turns itself off when [MGSM2Fix](https://github.com/nuggslet/MGSM2Fix/releases) is installed.

ARM64 (Retroid Pocket): MGSM2Fix 4.0.5 does not start.

The bundled d3d11.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root.

Thanks to nuggslet. The open source [MGSM2Fix](https://github.com/nuggslet/MGSM2Fix) helped me find several parts of the game code.
