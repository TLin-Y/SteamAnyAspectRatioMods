# Tales-of-Arise-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Tales of Arise at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Tales%20of%20Arise/demo.jpg)

Runs the game at any resolution and aspect ratio without black bars. Ultrawide screens show more of the scene instead of a zoomed-in picture.

## Install

Extract `ToA_ARFix_TLin.asi`, `ToA_ARFix.ini`, and `winmm.dll` into `Arise\Binaries\Win64` in the game folder (beside `Tales of Arise.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winmm=n,b" %command%
```

## Settings

Edit `ToA_ARFix.ini`:

```ini
[Resolution]
Width = 0
Height = 0

[Display]
Borderless = true

[FOV]
WidenOnUltrawide = true
Multiplier = 1.0

[HUD]
Layout = 2
BattleShade = false

[Movies]
KeepShape = true
BlackSides = false

[Intro]
Skip = true
```

- `Width`, `Height`: screen resolution. `0` = use your screen resolution
- `Borderless`: borderless window; `false` = a normal window. With `false` and resolution `0`, the in-game display settings are used
- `WidenOnUltrawide`: on screens wider than 16:9, show more of the scene instead of zooming in
- `Multiplier`: camera field of view, 0.5 to 2.0. Above 1.0 shows more of the world
- `Layout`: HUD position
  - `2`: screen edges on 4:3 and 16:10, centered 16:9 on wider screens
  - `1`: centered 16:9
  - `0`: screen edges
- `BattleShade`: with the centered HUD, `true` = keep the dark shade behind the battle HUD
- `KeepShape`: play movies in 16:9; `false` = let the game stretch them
- `BlackSides`: `true` = black around 16:9 movies instead of the 3D scene. The picture can jump in cutscenes that mix movies with 3D scenes
- `Skip`: skip the logos, the autosave notice and the opening movie, and go straight to the title screen

All settings except `Skip` apply while the game is running.
