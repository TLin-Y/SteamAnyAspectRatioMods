# Guacamelee-2-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

## Install

Extract the files into the game folder containing `Guac2_x64.exe` (Steam) or `Guac2_64.exe` (GOG). The Steam install folder is `steamapps\common\Guacamelee2`.

Version 2.0.1 includes separate Steam and GOG executable scan profiles. The Steam profile waits up to 30 seconds for executable code to initialize before installing hooks.

## SteamOS / Winlator

Set the launch option or Wine environment variable to:

`WINEDLLOVERRIDES="dinput8=n,b" %command%`

## Custom Aspect Ratio

Edit `Width` and `Height` in `Guac2_ARFix.ini`. The picture always matches that shape.

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

A size larger than your screen is scaled down to fit it.

On screens narrower than 16:9 you see more above and below, on wider screens more to the sides.
