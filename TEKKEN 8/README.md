# TEKKEN 8-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![TEKKEN 8 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/TEKKEN%208/demo.jpg)

Runs the game at any aspect ratio without black bars, with an adjustable FOV. Narrower screens show more above and below, and the life bars move to the top edge. Wider screens show more of the stage at the sides; menus and the battle HUD stay 16:9 in the middle. Videos and the stage select stay 16:9.

## Install

Extract `TEKKEN8_ARFix.asi`, `TEKKEN8_ARFix.ini`, and `dinput8.dll` into `Polaris\Binaries\Win64` (beside `Polaris-Win64-Shipping.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dinput8=n,b" %command%
```

## Settings

Edit `TEKKEN8_ARFix.ini`:

```ini
[Resolution]
Width = 1280
Height = 800

[FOV]
Multiplier = 1.0

[HUD]
Top = 1
```

`Width` and `Height` set the game resolution and aspect ratio (default 1280x800, 16:10). Your screen size gives borderless full screen. Set both to `0` to use the in-game resolution instead. While they are set, the in-game display settings are ignored.
`Multiplier` scales the camera field of view (0.5 to 2.0).
`Top = 1` puts the life bars at the top edge on screens narrower than 16:9; `0` keeps them in the middle 16:9 area. It applies from the next fight.

FOV and resolution changes apply while the game is running.
