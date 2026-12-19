# SIGNALIS-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![SIGNALIS at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/SIGNALIS/demo.jpg)

Runs the game at any resolution and aspect ratio without black bars. Menus, the inventory, the map and the UI stay in a centered 16:9 area.

SIGNALIS only draws the room you are in, on a black background. So a bigger screen does not show more of the world: you get more black around the room. To use the space, my mod adds AutoZoom: each time you enter a room it zooms in until the room fills the screen, without cutting anything off. On screens wider than 16:9 it fills the height.

## Install

Extract `SIGNALIS_ARFix.asi`, `SIGNALIS_ARFix.ini`, and `winhttp.dll` into the game folder (beside `SIGNALIS.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winhttp=n,b" %command%
```

## macOS

The mod needs the Windows version of the game. On macOS Steam with NotProton: Properties > Compatibility > pick a CrossOver version. Windows Steam in CrossOver or CrossOver Preview already runs the Windows version. CrossOver Preview (CrossArch, not Wine) needs no Wine DLL override; with NotProton or a CrossOver bottle, the AnyAspectRatio desktop app sets it on Apply.

## Settings

Edit `SIGNALIS_ARFix.ini`:

```ini
[Resolution]
Width = 1280
Height = 800

[View]
Zoom = 1.0
AutoZoom = true
AutoZoomDarkRooms = false

[Intro]
Skip = true
```

- `Width`, `Height`: screen resolution. `0` = use your screen resolution. The in-game resolution setting is ignored
- `Zoom`: how much of the world you see, 0.5 to 2.0; above 1.0 shows more
- `AutoZoom`: zoom in on each room so it fills the screen. Press **F9** in game to switch it on or off
- `AutoZoomDarkRooms`: in very dark rooms AutoZoom cannot see where the room ends, so by default it leaves them unzoomed to avoid cutting anything off. `true` zooms dark rooms too
- `Skip`: skip the logos and warnings at startup and go straight to the title screen

Cutscenes keep the game's own framing. Changes apply while the game is running, except `Skip`.
