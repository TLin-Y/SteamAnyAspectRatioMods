# SCARLET NEXUS-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![SCARLET NEXUS at 4:3, 16:10 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/SCARLET%20NEXUS/demo.jpg)

Runs the game at any aspect ratio without black bars, in gameplay, menus and cutscenes, with an adjustable FOV. Narrower screens keep the 16:9 side view and show more above and below; wider screens show more at the sides. Works with the full game v1.08 and the Story Demo.

## Install

Extract `ScarletNexus_ARFix.asi`, `ScarletNexus_ARFix.ini`, and `dxgi.dll` into `ScarletNexus\Binaries\Win64` (beside `ScarletNexus-Win64-Shipping.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dxgi=n,b" %command%
```

## Settings

Edit `ScarletNexus_ARFix.ini`:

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

`Multiplier` scales the camera field of view (0.5 to 2.0), cutscenes included.

Saved changes apply while the game is running, so you can tune the FOV without restarting.

## Known issues

- The dimmed background behind pop-up messages covers only the middle 16:9 area.
