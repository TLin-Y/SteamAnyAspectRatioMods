# TEKKEN 7-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![TEKKEN 7 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/TEKKEN%207/demo.jpg)

Runs the game at any aspect ratio without black bars, with an adjustable FOV. Narrower screens show more above and below; the life bars move to the top edge and menu backgrounds fill the screen. Wider screens show more of the stage at the sides; menus and the battle HUD stay 16:9 in the middle. Videos stay 16:9.

## Install

Extract `TEKKEN7_ARFix.asi`, `TEKKEN7_ARFix.ini`, and `dinput8.dll` into `TekkenGame\Binaries\Win64` (beside `TekkenGame-Win64-Shipping.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dinput8=n,b" %command%
```

## Settings

Edit `TEKKEN7_ARFix.ini`:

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

After connecting or disconnecting a TV, restart the game. Except with `1`, the in-game display settings are ignored.

`Multiplier` scales the camera field of view (0.5 to 2.0).

FOV and resolution changes apply while the game is running.
