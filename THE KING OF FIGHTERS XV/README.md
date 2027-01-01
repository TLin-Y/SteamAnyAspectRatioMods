# THE KING OF FIGHTERS XV-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![THE KING OF FIGHTERS XV at 4:3, 16:10 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/THE%20KING%20OF%20FIGHTERS%20XV/demo.jpg)

Runs the game at any aspect ratio without black bars, with an adjustable FOV. Narrower screens keep the 16:9 side view and show more above and below; wider screens show more of the stage at the sides. On narrower screens menus and the battle HUD reach the screen edges; on wider screens menus, the HUD and movies stay 16:9 in the middle.

## Install

Extract `KOFXV_ARFix.asi`, `KOFXV_ARFix.ini`, and `dxgi.dll` into `KOFXV\Binaries\Win64` (beside `KOFXV-Win64-Shipping.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dxgi=n,b" %command%
```

## Settings

Edit `KOFXV_ARFix.ini`:

```ini
[Resolution]
Width = 0
Height = 0

[FOV]
Multiplier = 1.0

[HUD]
Center = 1

[Movie]
Fill = 1
```

`Width` and `Height` set the resolution and aspect ratio:

- `0` (default): your screen size, in borderless full screen.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

`Multiplier` scales the camera field of view (0.5 to 2.0).
`Center` is for screens wider than 16:9: `1` keeps menus, the HUD and movies 16:9 in the middle, `0` spreads the main menu and battle HUD to the screen edges.
`Fill` is for screens narrower than 16:9: `1` makes movies fill the screen (the sides are cropped), `0` keeps them 16:9.

FOV and resolution changes apply while the game is running.

