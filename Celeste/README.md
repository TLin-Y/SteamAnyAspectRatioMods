# Celeste-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

The game fills any screen shape with no black bars and keeps its sharp pixel art. Wider screens show more of the level to the sides; 16:10 and 4:3 show more above and below. The 3D mountain fills the screen too. The HUD, menus and dialog stay in the centred 16:9 area, and screen fades cover the whole screen.

## Demo

![Celeste at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Celeste/demo.jpg)

## Install

1. Extract the archive into the game folder containing `Celeste.exe`. The mod works with the Windows version and with the native Linux and macOS versions of the game.
   - macOS: that folder is inside the app. Right-click `Celeste.app` > Show Package Contents, then open `Contents/Resources`.
2. Windows version on SteamOS / Proton: set the Steam launch option to
   `WINEDLLOVERRIDES="winmm=n,b" %command%`
3. Native Linux or macOS version: set the Steam launch option to
   `/bin/bash -c '[ -f "$0" ] && exec bash "$0" "$@"; exec "$@"' "<game folder>/aar_run.sh" %command%`
   with `<game folder>` replaced by the full path of the folder from step 1. If you remove the mod files, the game still starts, without the mod.
4. On Winlator, add the environment variable `WINEDLLOVERRIDES` with value `winmm=n,b`.

## Custom Aspect Ratio

Edit `Width` and `Height` in `Celeste_ARFix.ini`.

- `0` (default): your screen size. The game starts in full screen.
- `1`: the window size and full screen setting picked in the game.
- Any other size, for example `1280` and `800`: a window of that size.

After connecting or disconnecting a TV, restart the game.

```ini
[AspectRatio]
Enabled = true

[Resolution]
Width = 0
Height = 0
```

The mod also fixes the missing lighting under Proton 11 (invisible platforms in Chapter 5). This fix stays on with `Enabled = false`.

## Known Issues

- At the edges of some rooms you can see a little past the room, where the game repeats the edge tiles.
- The loading screen at game start keeps its 16:9 look for a few seconds.

## Thanks

Thanks to [minh-dat](https://github.com/minh-dat) for finding the Proton 11 lighting bug and for the [native Linux port](https://github.com/minh-dat/celeste-arfix-linux) of this fix.
