# DEAD-CELLS-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Dead Cells at 4:3](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Dead%20Cells/43.jpg)

![Dead Cells at 16:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Dead%20Cells/169.jpg)

![Dead Cells at 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Dead%20Cells/329.jpg)

## 1. Install

Extract the ZIP into the game folder, beside `deadcells.exe` (Windows version) or `deadcells` (native Linux and macOS versions).

## 2. Launch option

- Windows version on SteamOS / Proton / Winlator / macOS (CrossOver): `WINEDLLOVERRIDES="dinput8=n,b" %command%`
- Native Linux or macOS version: `/bin/bash -c '[ -f "$0" ] && exec bash "$0" "$@"; exec "$@"' "<game folder>/aar_run.sh" %command%`
  with `<game folder>` replaced by the full path of the folder from step 1. If you remove the mod files, the game still starts, without the mod.
- ARM handhelds (Retroid Pocket Nova): the native Linux version does not start there, with or without the mod. Select a Proton version in Properties > Compatibility and use the Windows version.

## 3. Custom Aspect Ratio

Windows version: edit `Width` and `Height` in `[Window]` in `deadcells_ARFix.ini`. `0` uses
your screen size (default). Any other size runs the game in a borderless window of that size.
After connecting or disconnecting a TV, restart the game.
The native Linux and macOS versions use the screen size and ignore `[Window]`.

The game fills any window shape with no black bars: wider screens show more to
the sides, taller ones (16:10, 4:3) show more above and below. The HUD stays in
the screen corners.

While `[Window] Enabled = true`, the mod controls the window and the in-game
Window Mode option has no effect (Windows version). Set it to `false` to use the game's own
windowed/fullscreen modes; the picture still fills the screen.

## 4. Custom FOV

Edit `FOV` in `[View]` in `deadcells_ARFix.ini`. `1.0` is the game's normal
view, `1.1` shows 110% of it, `2.0` shows 200%. The HUD scales with the view.

Windows: works with the default DirectX version (`deadcells.exe`), not the OpenGL legacy option.
