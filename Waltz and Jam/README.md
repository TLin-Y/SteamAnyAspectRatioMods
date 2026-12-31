# Waltz and Jam-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Waltz & Jam at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Waltz%20and%20Jam/demo.jpg)

Runs the game at any resolution and aspect ratio without black bars. Narrower screens show more above and below; wider screens show more at the sides. Cutscenes fill the screen too. Menus with painted backgrounds stay 16:9.

## Install

Extract `WaltzAndJam_ARFix.asi`, `WaltzAndJam_ARFix.ini`, and `winhttp.dll` into the game folder (beside `WaltzAndJam.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winhttp=n,b" %command%
```

## Settings

Edit `WaltzAndJam_ARFix.ini` and restart the game:

```ini
[Resolution]
Width = 0
Height = 0

[FOV]
Multiplier = 1.0

[HUD]
Layout = 2

[Intro]
Skip = 1

[Graphics]
EdgeBlur = 0
```

- `Width`, `Height`: screen resolution. `0` = your screen size (default), any other size is forced. The in-game resolution setting is ignored. After connecting or disconnecting a TV, restart the game.
- `Multiplier`: camera field of view, 0.5 to 2.0
- `Layout`: HUD position
  - `2`: screen edges on 4:3 and 16:10, centered 16:9 on wider screens
  - `1`: centered 16:9
  - `0`: screen edges
- `Skip`: `1` = skip the startup logos
- `EdgeBlur`: `0` = no blur around the screen edges, `1` = keep the game's blur
