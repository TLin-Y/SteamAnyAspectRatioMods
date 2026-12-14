# Monster Hunter: World-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Monster Hunter: World at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Monster%20Hunter%20World/demo.jpg)

Runs the game at any aspect ratio without black bars, with DirectX 11 and DirectX 12. Narrower screens keep the 16:9 side view and show more above and below; wider screens show more at the sides.

## Install

Extract `MonsterHunterWorld_ARFix.asi`, `MonsterHunterWorld_ARFix.ini`, and `dinput8.dll` into the game folder (beside `MonsterHunterWorld.exe`).

Remove other aspect ratio fixes first (for example `mhw_16x10.ini` and its `dinput8.dll`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dinput8=n,b" %command%
```

## Settings

Pick your screen resolution in the game, for example 1280 x 800 on the Steam Deck.

Edit `MonsterHunterWorld_ARFix.ini` and restart the game:

```ini
[HUD]
Fix = true
BottomEdge = true
Ultrawide = 100

[FOV]
Fix = true
Multiplier = 1.0
```

- `Fix`: on 16:10 and 4:3, the HUD on the right side sits at the screen edge.
- `BottomEdge`: on 16:10 and 4:3, the minimap and item bar sit at the bottom edge.
- `Ultrawide`: on screens wider than 16:9, 100 keeps the HUD in a centred 16:9 area, 0 puts it at the screen edges.
- `[FOV] Fix`: on 16:10 and 4:3, keeps the 16:9 side view and shows more above and below. Set it to `false` for the game's own cropped view.
- `Multiplier`: 1.1 shows 10% more (0.5 to 2.0).
