# Shogun-Showdown-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

The game fits any screen shape. Wider screens (21:9, 32:9, 48:9) show more of each room to the sides, as far as the room art goes; past that the sides stay dark. 16:10 and 4:3 keep the full width and add space above and below instead of cutting off the sides and HUD. The HUD keeps its size; on 16:10 and 4:3 it moves out to the top and bottom edges. The title screen keeps its 16:9 picture.

The game only has a thin strip of room art, so by default the room is zoomed in (the middle 4:3 part of the 16:9 picture) to fill more of the screen. Press `F9` to switch to the full view and back.

## Why the sides or top stay dark

The game's art is made for 16:9. Each room is a strip of pixel art only 148 pixels tall inside a 480x270 picture, with black above and below; the title screen is a single 16:9 painting. There is no art beyond that for a mod to show. So on wider screens the extra width only shows as much room as the game drew (more in some rooms, almost none in others), and on taller screens the extra height is black. This is a limit of the game's assets, not of the mod. The zoomed view (below) is there to make better use of the screen anyway.

## Demo

![Shogun Showdown at 4:3, 16:10 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Shogun%20Showdown/demo.jpg)

## Install

The mod works with the Windows version, the native Linux version and the native macOS version.

1. Extract the archive into the game folder containing `ShogunShowdown.exe` (Windows version), `ShogunShowdown.x86_64` (native Linux version) or `ShogunShowdown.app` (native macOS version).
2. Native Linux or macOS version: set the Steam launch option to `/bin/bash -c '[ -f "$0" ] && exec bash "$0" "$@"; exec "$@"' "<game folder>/aar_run.sh" %command%`. The AnyAspectRatio plugin or desktop app sets it on Apply.
3. Windows version on SteamOS / Proton: set the Steam launch option to:
   `WINEDLLOVERRIDES="winhttp=n,b" %command%`
4. Windows version on Winlator: add the environment variable `WINEDLLOVERRIDES` with value `winhttp=n,b`.

## Custom Aspect Ratio

Edit `Width` and `Height` in `ShogunShowdown_ARFix.ini`.

- `0` (default): your screen size, in full screen.
- `1`: the resolution picked in the game options.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

Except with `0`, the game's Fullscreen option still applies. On a MacBook with a camera notch, the native version fills the screen below the notch. The Windows version on a Mac (CrossOver) ignores the values, choose the resolution in the game.

## Zoomed view (F9)

The zoomed view trims the left and right edges of each room. Enemies at the far ends of a long room can sit in the trimmed area; press `F9` to see the whole room, and again to zoom back in. The map always opens in the full view. On 16:9 screens the zoomed room reaches the HUD, so the tile bar can cover the health pips under the characters; the full view avoids that.

On Steam Deck, map a back button to `F9` in the Steam Input layout. On a MacBook, press `fn` + `F9`. Change the key with `ToggleKey`, the zoom with `[Zoom] Ratio` (the share of the 16:9 width shown: `0.75` = the middle 4:3 part, `0.8` = 80%, range 0.5 to 1.0), and start in the full view with `StartZoomed = false`.

## Field of View

`[View] FOV` sets the full view: `1.2` shows 20% more of each room. Range 1.0 to 2.0. The HUD keeps its size.

```ini
[AspectRatio]
Enabled = true

[Resolution]
Width = 0
Height = 0

[View]
FOV = 1.0

[Zoom]
Ratio = 0.75
StartZoomed = true
ToggleKey = F9
```
