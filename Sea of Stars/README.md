# Sea of Stars-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Sea of Stars at 4:3, 16:10 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Sea%20of%20Stars/demo.jpg)

Runs the game at any aspect ratio without black bars, keeping the pixel art sharp, with an optional zoom-out.
On ultrawide screens the HUD stays in the centre 16:9 area.
Works with the Steam and Epic Games versions.

## Install

Extract `SeaOfStars_ARFix.asi`, `SeaOfStars_ARFix.ini`, and `winhttp.dll` into the game folder
(`Sea of Stars` on Steam, `SeaofStarsSunsetEdition` on Epic), beside `SeaOfStars.exe`.

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winhttp=n,b" %command%
```

## Settings

Edit `SeaOfStars_ARFix.ini`:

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
`Multiplier` zooms the view out (1.0 to 2.0); the HUD keeps its size.
`Hide = true` removes the black cutscene bars; `false` keeps them at the screen edges.
Changes apply while the game is running.

## Known issues

- On very wide or tall screens some areas show where the level art ends.
