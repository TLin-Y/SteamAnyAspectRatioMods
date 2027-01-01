# Ys-VIII-Lacrimosa-of-DANA-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

## Install

Extract the files into the game folder containing `ys8.exe`.

## SteamOS / Winlator

Set the launch option or Wine environment variable to:

`WINEDLLOVERRIDES="dinput8=n,b" %command%`

## Custom Aspect Ratio

Edit `Width` and `Height` in `Ys8_AspectPatch.ini`.

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

The 3D view renders at your full resolution and fills the screen. The HUD and menus stay 16:9 and centered. On screens narrower than 16:9 you see more above and below.

`CustomAR` is an optional manual aspect-ratio override. Leave `SharedProjection = false`; that experimental option may distort the UI.

The gameplay patch validates the supported game executable before making changes. Check `Ys8_AspectPatch.log` if a patch is not applied.

## Screenshots

![Ys VIII at 32:9, 16:10 and 4:3](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Ys%20VIII%20Lacrimosa%20of%20DANA/demo.jpg)
