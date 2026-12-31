# GOD-EATER-RESURRECTION-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![GOD EATER RESURRECTION at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/GOD%20EATER%20RESURRECTION/demo.jpg)

## 1. Install

Extract the ZIP into the game folder, beside `GER.exe`.

## 2. Optional: SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

## 3. Custom Aspect Ratio

The game runs in a borderless window.
Edit `Width` and `Height` in `[Resolution]` in `GER_ARFix.ini`. `0` uses your screen size (default). Any other size is forced. After connecting or disconnecting a TV, restart the game.

- Screens narrower than 16:9 (16:10, 4:3): the game fills the screen and shows
  more from top to bottom. The battle HUD sits at the screen edges.
- Screens wider than 16:9 (21:9, 32:9, 48:9): the game fills the screen and shows
  more at the sides. The HUD stays 16:9 in the middle.
- Menus stay 16:9 in the middle. Movies stay 16:9 with black bars.

`Layout` in `[HUD]`: 2 = screen edges on 4:3 and 16:10, centered 16:9 on wider screens; 1 = always centered 16:9; 0 = always screen edges.

`Percent` in `[FOV]` widens the view (100 = default).

The in-game Fullscreen option has no effect; the game always stays in the borderless window.

## Known issue

On screens narrower than 16:9 with the HUD at the screen edges, the map in the pause menu sits a little above the center.
