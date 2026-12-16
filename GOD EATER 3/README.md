# GOD-EATER-3-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![GOD EATER 3 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/GOD%20EATER%203/demo.jpg)

## 1. Install

Extract the ZIP into the game folder, beside `ge3.exe`.

## 2. Optional: SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

## 3. Custom Aspect Ratio

The game runs in a borderless window at your screen resolution (0 = screen resolution).
To use another size, edit `Width` and `Height` in `[Resolution]` in `ge3_ARFix.ini`.

- Screens narrower than 16:9 (16:10, 4:3): the game fills the screen and shows
  more from top to bottom. The HUD sits at the screen edges.
- Screens wider than 16:9 (21:9, 32:9, 48:9): the game fills the screen and shows
  more at the sides. The HUD stays 16:9 in the middle.
- Movies stay 16:9 with black bars.

`Layout` in `[HUD]`: 2 = screen edges on 4:3 and 16:10, centered 16:9 on wider screens; 1 = always centered 16:9; 0 = always screen edges.

`Percent` in `[FOV]` widens the view (100 = default).

## Known issue

On screens wider than about 4.5:1 (for example 48:9), the title menu text is not shown. The menu still works (the highlighted item is visible). 21:9 and 32:9 are not affected.
