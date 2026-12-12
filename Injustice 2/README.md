# Injustice 2-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Injustice 2 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Injustice%202/demo.jpg)

Runs the game at any aspect ratio without black bars, from 4:3 to 48:9. Narrower screens show more above and below; wider screens show more at the sides. On 4:3 and 16:10 the fight HUD sits at the top and bottom of the screen; on wider screens it stays in the middle at 16:9. In-game story scenes show the whole picture without cinematic bars. Story videos stay 16:9 with black around them.

## Install

Extract `Injustice2_ARFix.asi`, `Injustice2_ARFix.ini`, and `dinput8.dll` into `Binaries\Retail` in the game folder, beside `Injustice2.exe`.

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dinput8=n,b" %command%
```

## Settings

Pick your screen resolution in the game (**Options > Graphics**), for example 1280 x 800 on the Steam Deck.

Edit `Injustice2_ARFix.ini`:

```ini
[Features]
FullScreen = 1
HideCinematicBars = 1
BlackBesideVideos = 1

[HUD]
Layout = 2
```

Restart the game after changing it.

- `FullScreen`: `1` = fill the whole screen
- `HideCinematicBars`: `1` = remove the black bars of in-game story scenes
- `BlackBesideVideos`: `1` = black around story videos, `0` = show the 3D scene there
- `Layout`: HUD position
  - `2`: top and bottom of the screen on 4:3 and 16:10, centered 16:9 on wider screens
  - `1`: centered 16:9
