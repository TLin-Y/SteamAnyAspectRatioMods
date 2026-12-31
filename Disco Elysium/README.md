# Disco Elysium-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Disco Elysium at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Disco%20Elysium/demo.jpg)

Runs the game at any resolution and aspect ratio without black bars.
The game supports 16:10 and 21:9 itself, but at 16:10 it shows less of the world at the sides. With this mod, narrower screens keep the 16:9 view and show more above and below; wider screens show more at the sides.
On screens wider than 21:9 the menus and HUD stay in the centre.

## Install

Extract `DiscoElysium_ARFix.asi`, `DiscoElysium_ARFix.ini`, and `winhttp.dll` into the game folder (beside `disco.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winhttp=n,b" %command%
```

## macOS

The mod needs the Windows version of the game. On macOS Steam with NotProton: Properties > Compatibility > pick a CrossOver version. Windows Steam in CrossOver or CrossOver Preview already runs the Windows version. CrossOver Preview (CrossArch, not Wine) needs no Wine DLL override; with NotProton or a CrossOver bottle, the AnyAspectRatio desktop app sets it on Apply.

## Settings

Edit `DiscoElysium_ARFix.ini`:

```ini
[Resolution]
Width = 0
Height = 0

[View]
Zoom = 1.0

[HUD]
Layout = 2
```

- `Width`, `Height`: screen resolution. `0` = your screen size (default), any other size is forced. The in-game resolution setting is ignored. After connecting or disconnecting a TV, restart the game.
- `Zoom`: how much of the world you see, 0.5 to 2.0; above 1.0 shows more
- `Layout`: menu and HUD area on wide screens
  - `2`: up to 21:9, centered 21:9 on wider screens
  - `1`: up to 16:9, centered 16:9 on wider screens

Changes apply while the game is running.
