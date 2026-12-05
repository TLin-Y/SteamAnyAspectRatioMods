# NARUTO X BORUTO Ultimate Ninja STORM CONNECTIONS-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![NARUTO X BORUTO Ultimate Ninja STORM CONNECTIONS at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/NARUTO%20X%20BORUTO%20Ultimate%20Ninja%20STORM%20CONNECTIONS/demo.jpg)

Runs the game at any aspect ratio without black bars, with an adjustable field of view.
Wide screens show more to the sides, narrow screens show more above and below.
Movies, menus and the HUD stay in the centre 16:9 area.

## Install

Extract `NSUNSC_ARFix.asi`, `NSUNSC_ARFix.ini`, and `dinput8.dll` into the game folder
(beside `NSUNSC.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dinput8=n,b" %command%
```

## Settings

Edit `NSUNSC_ARFix.ini`:

```ini
[Resolution]
Width = 0
Height = 0

[FOV]
Percent = 100
```

`Width` and `Height` set the resolution. `0` uses the game's own resolution setting. Set both (for example 1280x800) to force a size, e.g. on macOS.
`Percent` changes the field of view; above 100 shows more of the world. Changes apply while the game is running.
Set the screen size before starting the game; resizing the window while it runs keeps the old shape.

## Known issues

- Dimmed menu backgrounds stop at the edges of the centre 16:9 area.
