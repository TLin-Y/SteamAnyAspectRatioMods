# NARUTO SHIPPUDEN Ultimate Ninja STORM 4-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![NARUTO SHIPPUDEN: Ultimate Ninja STORM 4 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/NARUTO%20SHIPPUDEN%20Ultimate%20Ninja%20STORM%204/demo.jpg)

Runs the game at any aspect ratio without black bars, with an adjustable field of view.
Wide screens show more to the sides, narrow screens show more above and below.
Movies, menus and the HUD stay in the centre 16:9 area.

## Install

Extract `NSUNS4_ARFix.asi`, `NSUNS4_ARFix.ini`, and `winmm.dll` into the game folder
(beside `NSUNS4.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winmm=n,b" %command%
```

## Settings

Edit `NSUNS4_ARFix.ini`:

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

- On very wide screens, markers over characters (like the COM icon) sit a bit toward the centre.
