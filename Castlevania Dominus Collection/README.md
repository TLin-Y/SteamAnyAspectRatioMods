# Castlevania-Dominus-Collection-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Castlevania Dominus Collection at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Castlevania%20Dominus%20Collection/demo.jpg)

Dawn of Sorrow, Portrait of Ruin and Order of Ecclesia fill the whole screen, from 4:3 to 48:9. You see more of the room and the rooms next to it. The map and status are see-through panels in the corners.

## Install

Extract `DominusCollection_ARFix.asi`, `DominusCollection_ARFix.ini`, and `winmm.dll` into the game folder
(`Castlevania Dominus Collection`), beside `game.exe`.

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winmm=n,b" %command%
```

## Custom Aspect Ratio

Edit `Width` and `Height` in `DominusCollection_ARFix.ini`. The default is 1280x800 (16:10).
`0` uses your screen resolution.

## Controls

| Button | What it does |
|---|---|
| Right stick | Look around the room |
| Right stick click | Make the map larger, click again for normal |
| SELECT | Switch between status, map, both and nothing |
| R2 | Touch screen. The right stick then moves the touch cursor for a moment. |
| F9 | Show or hide the map and status |

If the right stick click does nothing, pick the official controller layout for this game in Steam.

## Start straight in a game

The logos and the opening movie are skipped. To skip the collection menu too, set `Game` in `DominusCollection_ARFix.ini`:

| `Game =` | Starts |
|---|---|
| `0` | Collection menu (default) |
| `1` | Dawn of Sorrow |
| `2` | Portrait of Ruin |
| `3` | Order of Ecclesia |

Set `LoadLatestSave = true` to also load your latest save state of that game.

## Settings

Change these in `DominusCollection_ARFix.ini`:

| I want to | Set |
|---|---|
| Play the original 4:3 picture, with the map and status beside it | `Mode = Auto` |
| Hide the rooms next to mine | `ShowNeighbours = false` |
| Make those rooms darker | `NeighbourBrightness = 60` |
| Always show the status, also on 4:3 and 16:10 | `ShowStatus = Always` |
| Start without the map and status | `ShowOverlay = false` |
| Make the map and status bigger or smaller | `OverlayWidth`, `OverlayWidth4x3` |
| Keep the map in the middle of its panel, as in the original | `AlignMap = false` |
| Make them more or less see-through | `OverlayOpacity` |
| Look further with the right stick | `LookDistance = 100` |
| Use the right stick and SELECT as in the original | `LookAround = false`, `ClickResizesMap = false`, `SelectCyclesOverlay = false` |
| See the logos and the opening movie | `Skip = false` |

What they look like:

![What each setting does](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Castlevania%20Dominus%20Collection/graphic.jpg)

## Known issues

- Some areas beside a room stay black.
- The collection menu and Haunted Castle keep their original shape.
