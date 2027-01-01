# Nioh-Complete-Edition-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

The game fills the whole screen. Any resolution and render resolution in the Nioh
launcher works, because the mod sets the size for you.

![Nioh: Complete Edition at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Nioh%20Complete%20Edition/demo.jpg)

## Install

Extract the ZIP into the game folder, beside `nioh.exe`. `nioh.exe` itself is
not modified.

## SteamOS / Winlator

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

## Custom Aspect Ratio

Open `Nioh_ARFix.ini` with any text editor and edit Width and Height under [Resolution].

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution picked in the Nioh launcher.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

`RenderScale` sets the internal render resolution (Width/Height x RenderScale).
Use a value below 1.0 for better performance. The UI is not affected.

## FOV

The view keeps the 16:9 horizontal FOV on any screen, and wider screens show
more at the sides. To change it, edit `Multiplier` in `[FOV]` in
`Nioh_ARFix.ini` (`1.1` = 110%, `0.9` = 90%, range 0.5 to 2.0).

Movies keep 16:9 with black bars.

Built for Nioh v1.24.07 and newer. Missing patches are logged to
`Nioh_ARFix.log`.
