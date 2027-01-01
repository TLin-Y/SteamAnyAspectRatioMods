# Romancing SaGa 2 Revenge of the Seven-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Romancing SaGa 2 Revenge of the Seven at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Romancing%20SaGa%202%20Revenge%20of%20the%20Seven/demo.jpg)

Runs the game at any aspect ratio without black bars, in the field, battles and menus, with an adjustable FOV. Narrower screens keep the 16:9 side view and show more above and below; wider screens show more at the sides. Movies stay 16:9. Works with the full game and the demo.

## Install

Extract `RS2RotS_ARFix.asi`, `RS2RotS_ARFix.ini`, and `dxgi.dll` into `Game\Binaries\Win64` (beside `Romancing SaGa 2 RotS-Win64.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dxgi=n,b" %command%
```

## Settings

Edit `RS2RotS_ARFix.ini`:

```ini
[Resolution]
Width = 0
Height = 0

[FOV]
Multiplier = 1.0

[HUD]
MaxAspectRatio = 2.38
```

`Width` and `Height` set the resolution and aspect ratio:

- `0` (default): your screen size, in borderless full screen.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

`Multiplier` scales the camera field of view (0.5 to 2.0).
`MaxAspectRatio` is the widest shape of the HUD on ultrawide screens: `2.38` keeps the game's own 21:9 layout in the middle, `1.78` keeps it 16:9, `0` spreads it to the screen edges.

Resolution and FOV changes apply while the game is running; restart the game after changing `MaxAspectRatio`.

## Known issues

- The dimmed background behind some pop-up messages covers only the middle 16:9 area.
