# Castlevania-Dominus-Collection-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Castlevania Dominus Collection at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Castlevania%20Dominus%20Collection/demo.jpg)

Dawn of Sorrow, Portrait of Ruin and Order of Ecclesia fill the whole screen, from 4:3 to 48:9. You see more of the room, and the view stops at its ends as in the original. The map and status are see-through panels in the corners. Haunted Castle Revisited fills the screen too. The original Haunted Castle keeps its original view, as large as the screen allows.

## Install

Extract `DominusCollection_ARFix.asi`, `DominusCollection_ARFix.ini`, and `winmm.dll` into the game folder
(`Castlevania Dominus Collection`), beside `game.exe`.

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winmm=n,b" %command%
```

## Custom Aspect Ratio

Edit `Width` and `Height` in `DominusCollection_ARFix.ini`. `0` uses your screen size (default). Any other size is forced.
After connecting or disconnecting a TV, restart the game.

## Controls

- Right stick: look around the room. Only with the wide picture, not on a 4:3 screen with `WideMode = Auto`.
- Right stick click: make the map larger, click again for normal.
- SELECT: switch between status, map, both and nothing.
- R2: touch screen. The right stick then moves the touch cursor for a moment.
- F9: show or hide the map and status.

If the right stick click does nothing, pick the official controller layout for this game in Steam.

## Start a game directly

The logos and the opening movie are skipped. To skip the collection menu too, set `Game` in `DominusCollection_ARFix.ini`:

- `0`: collection menu (default)
- `1`: Dawn of Sorrow
- `2`: Portrait of Ruin
- `3`: Order of Ecclesia
- `4`: Haunted Castle
- `5`: Haunted Castle Revisited

Set `LoadLatestSave = true` to also load your latest save state of that game.

## Settings

All settings are in `DominusCollection_ARFix.ini`.

`WideMode` turns the wide picture on or off:

- `Auto`: the mod decides by your screen. Wider than 4:3 is the same as `Wide`, 4:3 gets the original picture with the map and status over it, without the right stick camera. This is the default.
- `Wide`: always the wide picture, with all the wide settings below.
- `False`: the original 4:3 picture on every screen. The map and status still lie over it, and the wide settings below do nothing.

Wide settings:

- `LookAround`: `true` lets the right stick look around the room, `false` turns that off.
- `LookDistance`: how far the right stick looks, from `0` to `100`. The default is `50`, half a screen.
- `StopAtRoomEdges`: `true` stops the view at the ends of a room, as in the original. `false` keeps your character in the middle, and you see the next room there.
- `ShowNeighbours`: `true` shows the rooms next to the current one, `false` leaves those areas black.
- `NeighbourBrightness`: how bright those rooms are, from `0` to `100`. The default is `100`.
- `HudAspectRatio`: where the health bar sits on an ultrawide screen. `16:9` is the default, `21:9`, `32:9` and `48:9` put it further out, `Screen` puts it at the edge of the screen. Not for the original Haunted Castle.
- `ExperimentalWide`: `true` shows more of the level at the sides in the original Haunted Castle, with some glitches. The default is `false`.
- `MirrorLevelEnds`: `true` continues the picture past the ends of a Haunted Castle level, `false` leaves it black.

Map and status:

- `Mode`: `Overlay` lays them over the picture. `SideBySide` puts them beside the original 4:3 picture.
- `ShowOverlay`: `false` starts without them.
- `ShowMap` and `ShowStatus`: `Always`, `Widescreen` (only on 16:9 and wider) or `Never`.
- `OverlayWidth` and `OverlayWidth4x3`: how large they are, in percent.
- `OverlayOpacity`: how solid they are, from `0` to `100`. The default is `80`.
- `OverlayAtScreenEdge`: `true` puts them at the edges of an ultrawide screen, `false` inside the area of `HudAspectRatio`.
- `AlignMap`: `false` keeps the map in the middle of its panel, as in the original.
- `SelectCyclesOverlay`: `false` keeps the SELECT button as in the original.

Other settings:

- `ClickResizesMap`: `true` lets a click of the right stick resize the map, `false` turns that off.
- `AutoMagicSeal`: `true` draws the Magic Seal after a boss fight in Dawn of Sorrow for you, without button prompts. The default is `false`.
- `Skip`: `false` plays the logos and the opening movie.

Restart the game after changing the resolution, `WideMode`, `ExperimentalWide`, `Skip` or `Game`.

What they look like:

![What each setting does](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Castlevania%20Dominus%20Collection/graphic.jpg)

## Known issues

- Some areas beside a room stay black.
- The collection menu and story scenes keep their original shape.
- `ExperimentalWide` can show wrong scenery, effects or enemies at the sides of the original Haunted Castle.
- Both Haunted Castle games: change the screen shape before you start the game, not while it runs.
- Both Haunted Castle games: on 32:9 and wider, enemies far at the sides appear a little late.
