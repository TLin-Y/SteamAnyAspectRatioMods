# RESIDENT-EVIL-4-2005-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Resident Evil 4 (2005) at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Resident%20Evil%204%202005/demo.jpg)

## 1. Install

Extract the ZIP into the game's `Bin32` folder, beside `bio4.exe`.

## 2. Optional: SteamOS / Proton / Winlator / macOS

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `RE4_2005_ARFix.ini`.

- `0` (default): your screen size.
- `1`: the resolution picked in the game's Video Settings.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

- Screens narrower than 16:9 (16:10, 4:3): the game fills the screen and shows
  more from top to bottom. The HUD sits at the screen edges, and menus stay 16:9.
- Screens wider than 16:9 (21:9, 32:9, 48:9): the game fills the screen and shows
  more at the sides. The HUD and menus stay 16:9 in the middle.

`Multiplier` in `[FOV]` widens the view (1.0 = default).

## 4. Optional: use it with re4_tweaks

1. Install [re4_tweaks](https://github.com/nipkownix/re4_tweaks) first. Rename its `dinput8.dll` to `winmm.dll` and its `dinput8.ini` to `winmm.ini`.
2. Install this mod.
3. SteamOS / Proton launch option: `WINEDLLOVERRIDES="dinput8,winmm=n,b" %command%`
4. On 16:10 and ultrawide screens, set `UltraWideAspectSupport = false` and `Remove16by10BlackBars = false` in `winmm.ini`.
