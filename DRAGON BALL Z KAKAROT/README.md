# DRAGON BALL Z KAKAROT-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![DRAGON BALL Z: KAKAROT at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/DRAGON%20BALL%20Z%20KAKAROT/demo.jpg)

Runs the game at any aspect ratio without black bars, with an adjustable field of view.
Wide screens show more to the sides, narrow screens show more above and below.
Movies, menus and the HUD stay in the centre 16:9 area.
Works with both Steam launch options (Play and Play HD).

## Install

Extract `DBZK_ARFix.asi`, `DBZK_ARFix.ini`, and `winhttp.dll` into
`AT\Binaries\Win64` (beside `AT-Win64-Shipping.exe`).

For Play HD, also extract them into `dlc\Remaster\AT\Binaries\Win64`.

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winhttp=n,b" %command%
```

## Settings

Edit `DBZK_ARFix.ini`:

```ini
[Resolution]
Width = 0
Height = 0

[FOV]
Multiplier = 1.0

[HUD]
Center = 1
```

`Width` and `Height` set the resolution. `0` uses the game's own resolution setting. Set both (for example 1280x800) to force a size, e.g. on macOS.
`Multiplier` changes the field of view; above 1.0 shows more of the world. Changes apply while the game is running.
`Center = 0` spreads the HUD and menus to the screen edges on wide screens.

## Known issues

- Dimmed menu backgrounds and loading screens stay in the centre 16:9 area.
