# PALWORLD-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Palworld at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Palworld/demo.jpg)

The game fills the whole screen, and the HUD stays in the middle on ultrawide screens.

## Install
1. Extract the mod files into `Pal\Binaries\Win64` (where `Palworld-Win64-Shipping.exe` is located).

## SteamOS / Winlator
Set the launch option to:
`WINEDLLOVERRIDES="winmm=n,b" %command%`

For Winlator, set `WINEDLLOVERRIDES` to `winmm=n,b`.

## Custom Aspect Ratio
Open `Palworld_ARFix.ini` with any text editor and edit Width and Height under [Resolution].

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

## FOV
The view keeps the 16:9 horizontal FOV on any screen, and wider screens show more at the sides.
To change it, edit `Multiplier` in `Palworld_ARFix.ini` (`1.2` = 120%, `0.9` = 90%, range 0.5 to 2.0).

## HUD on Ultrawide Screens
Edit `MaxRatio` under `[HUD]` in `Palworld_ARFix.ini`:

- `16:9` (default): the HUD sits in the middle.
- `21:9`: further out.
- `0`: at the screen edges.

On 16:9 and narrower screens the HUD stays at the edges.

## UI Size
To make text and menus larger or smaller, edit `Scale` under `[UI]` in `Palworld_ARFix.ini` (`1.2` = 120%, range 0.5 to 2.0).
