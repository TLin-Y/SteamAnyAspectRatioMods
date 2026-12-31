# SHINOBI Art of Vengeance-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![SHINOBI: Art of Vengeance at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/SHINOBI%20Art%20of%20Vengeance/demo.jpg)

Runs the game at any aspect ratio without black bars, with an adjustable field of view.
Wide screens show more to the sides, narrow screens show more above and below.
Movies, menus and the HUD stay in the centre 16:9 area.

## Install

Extract `SHINOBI_AOV_ARFix.asi`, `SHINOBI_AOV_ARFix.ini`, and `winhttp.dll` into `SHINOBI_AOV`
(beside `SHINOBI_AOV.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winhttp=n,b" %command%
```

## Settings

Edit `SHINOBI_AOV_ARFix.ini`:

```ini
[Resolution]
Width = 0
Height = 0

[FOV]
Multiplier = 1.0

[CutsceneBars]
Hide = true
```

`Width` and `Height` set the resolution. `0` uses your screen size (borderless fullscreen, the default). Any other size runs the game in a borderless window of that size.
After connecting or disconnecting a TV, restart the game.
The in-game resolution and display mode settings are overridden by the mod.
`Multiplier` changes the field of view (0.5 to 2.0); above 1.0 shows more of the world.
`Hide = true` removes the black cutscene bars; `false` stretches them to the screen edges.
Changes apply while the game is running.

## Known issues

- On very wide screens some areas show where the level art ends.
