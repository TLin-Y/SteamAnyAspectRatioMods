# Mina-the-Hollower-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

**Known issue:** at a few resolutions, such as 1024x768 and 1152x864, a black area can appear below some rooms. Use 1280x800 or larger (for 4:3, 1280x960). Steam Deck is not affected.

The game fills any screen shape with no black bars and keeps its sharp pixel art. Wider screens show more to the sides; 16:10 and 4:3 show more above and below. The HUD moves to the screen edge and its black bar is hidden. Title, menus and story pictures keep their 16:9 art.

## Demo

![Mina the Hollower at 4:3 (normal and far FOV), 16:10 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Mina%20the%20Hollower/demo.jpg)

## Install

1. Extract the archive into the game folder: beside `MinaTheHollower.exe` (Windows version), `MinaTheHollower` (native Linux version) or `Mina the Hollower.app` (native macOS version).
2. Set the Steam launch option:
   - Windows version on SteamOS / Proton / macOS (CrossOver): `WINEDLLOVERRIDES="dxgi=n,b" %command%`
   - Native Linux or macOS version: `/bin/bash -c '[ -f "$0" ] && exec bash "$0" "$@"; exec "$@"' "<game folder>/aar_run.sh" %command%`
     with `<game folder>` replaced by the full path of the folder from step 1. If you remove the mod files, the game still starts, without the mod.
3. On Winlator, add the environment variable `WINEDLLOVERRIDES` with value `dxgi=n,b`.

## Custom Aspect Ratio

Windows version: edit `Width` and `Height` in `MinaTheHollower_ARFix.ini`.

- `0` (default): your screen size, in a borderless window.
- `1`: the display mode picked in the game options.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

The native Linux and macOS versions use the game's own window or fullscreen size and ignore `[Resolution]`. On a MacBook, fullscreen also covers the area beside the camera notch.

## Field of View

`FOV` shows more of the world: `2.0` = twice as much, `1.0` = the normal game zoom. Range 1.0 to 4.0. The pixel art stays sharp, so the zoom changes in steps. Changes in the INI apply while playing; restart the game to move the HUD to the new screen edge. At high values you may see past the edge of some areas.

`ShowOutsideRoom = true` shows the scenery around the current room, as the game does at 16:9. On screens taller or wider than 16:9 some room edges can show a black strip; set it to `false` to keep the camera inside the room instead.

## HUD

`ScreenEdge = true` puts the HUD at the real bottom of screens taller than 16:9; on wider screens it stays in the centre. `HideBar = true` hides the black bar behind the HUD.

```ini
[AspectRatio]
Enabled = true

[Resolution]
Width = 0
Height = 0

[View]
FOV = 1.0
ShowOutsideRoom = true

[HUD]
ScreenEdge = true
HideBar = true
```
