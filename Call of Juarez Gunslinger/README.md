# CALL-OF-JUAREZ-GUNSLINGER-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Call of Juarez: Gunslinger at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Call%20of%20Juarez%20Gunslinger/demo.jpg)

## 1. Install

Extract the ZIP into the game folder, beside `CoJGunslinger.exe`.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="d3d9=n,b" %command%`

## 3. Custom Aspect Ratio

Pick your screen resolution in the game's **Video** options. The mod follows it.

The game fills the whole screen with no black bars. Screens narrower than 16:9
(16:10, 4:3) show more at the top and bottom, wider screens show more at the sides.
You don't need to edit `Video.scr`.

Settings in `CoJGunslinger_ARFix.ini`:

- `FullScreen = true` removes the black bars above and below the picture.
- `HideComicBorder = true` removes the hand-painted comic border around the screen.
- `VertPlus = true` keeps the 16:9 side view on 16:10 and 4:3 screens.
- `Multiplier` in `[FOV]` changes the field of view (`1.2` = 20% wider, range 0.5
  to 2.0). Changes apply while the game is running.

Story movies are 16:9 videos with their own black bars, so they keep them.
