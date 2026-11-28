# God of War-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![God of War at 4:3, 16:10 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/God%20of%20War/demo.jpg)

Runs the game at any aspect ratio without black bars, from 4:3 to 48:9. Narrower screens keep the 16:9 side view and show more above and below; wider screens show more at the sides. The opening logo video stays 16:9. Includes an FOV multiplier.

## Install

Extract `GoW_ARFix.asi`, `GoW_ARFix.ini`, and `dxgi.dll` into the game folder (beside `GoW.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dxgi=n,b" %command%
```

## Settings

Pick your screen resolution in the game, for example 1280 x 800 on the Steam Deck.

Edit `GoW_ARFix.ini` and restart the game:

```ini
[FOV]
Multiplier = 1.0
```

`Multiplier` scales the camera field of view (0.5 to 2.0). `1.1` = 110%, `1.2` = 120%.

## HUD

To keep the HUD in the middle of wide screens, set **Settings > HUD > Wide Hud** to **Off** in the game.
