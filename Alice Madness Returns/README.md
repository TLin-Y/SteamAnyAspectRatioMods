# ALICE-MADNESS-RETURNS-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Alice: Madness Returns at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Alice%20Madness%20Returns/demo.jpg)

## 1. Install

Extract the ZIP into the game folder `Binaries\Win32`, beside `AliceMadnessReturns.exe`.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="winmm=n,b" %command%`

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `AliceMadnessReturns_ARFix.ini`. `0` uses your screen size (default), any other size is forced. After connecting or disconnecting a TV, restart the game.

The game runs in a borderless window of that size. The resolution setting in the game options is ignored.

- Screens narrower than 16:9 (16:10, 4:3): the game fills the screen and shows more from top to bottom. The health bar and HUD sit at the screen edges.
- Screens wider than 16:9 (21:9, 32:9, 48:9): the game fills the screen and shows more at the sides. The HUD stays 16:9 in the middle.
- Menus and movies keep their 16:9 layout.

`Edges` in `[HUD]`: `false` keeps the HUD in the middle 16:9 area on 4:3 and 16:10.

`FOV` in `[View]` widens the view (`1.0` = default). `Edges` and `FOV` apply while playing.

## 4. Performance

The game alone is limited to 30 fps and stutters in menus. The mod raises the limit to 60 fps and turns off background level streaming, as the community PC guides recommend. Set `FrameRateLimit` in `[Performance]` to change the limit (`0` = the game's own limit). Changes in this section need a game restart.

## 5. Intro

`SkipIntro` in `[Startup]` skips the logo movies at launch (default on).
