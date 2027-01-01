# Phantom Blade Zero-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Phantom Blade Zero at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Phantom%20Blade%20Zero/demo.jpg)

The game already runs at any aspect ratio without black bars. This mod is a FOV fix: on screens narrower than 16:9 (16:10, 4:3) the game cuts off the sides, and the mod keeps the full 16:9 side view and shows more above and below instead. 16:9 and wider screens keep the game's own view. It also adds an adjustable FOV and any resolution, including sizes missing from the in-game list (such as 48:9).

## Install

Extract `PBZ_ARFix.asi`, `PBZ_ARFix.ini`, and `winhttp.dll` into `platform\steam` (beside `platform\steam\PBZ.exe`, not the `PBZ.exe` in the `steam` folder).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winhttp=n,b" %command%
```

## Settings

Edit `PBZ_ARFix.ini`:

```ini
[Resolution]
Width = 0
Height = 0

[FOV]
Multiplier = 1.0
```

`Width` and `Height` set the resolution and aspect ratio:

- `0` (default): your screen size, in borderless full screen.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

`Multiplier` scales the camera field of view (0.5 to 2.0).

FOV and resolution changes apply while the game is running.

The title screen background stays 16:9 on ultrawide screens, as in the unmodded game.
