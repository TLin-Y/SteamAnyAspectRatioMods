# Castlevania-Advance-Collection-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Castlevania Advance Collection at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Castlevania%20Advance%20Collection/demo.jpg)

Circle of the Moon, Harmony of Dissonance, Aria of Sorrow and Dracula X fill the whole screen, from 4:3 to 48:9. You see more of the room, and in the first three games also the rooms next to it.

## Install

Extract `AdvanceCollection_ARFix.asi`, `AdvanceCollection_ARFix.ini`, and `winmm.dll` into the game folder
(`Castlevania Advance Collection`), beside `game.exe`.

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winmm=n,b" %command%
```

## Custom Aspect Ratio

Edit `Width` and `Height` in `AdvanceCollection_ARFix.ini`. The default is 1280x800 (16:10).
`0` uses your screen resolution.

## Look around

Hold the right stick to look around the room while you play. The health bar stays in place, and the view stops at the edge of the room.

## Settings

All settings are in `AdvanceCollection_ARFix.ini`:

- `Wide`: `true` shows more of the room, `false` keeps the original picture.
- `ShowNeighbours`: `true` shows the rooms next to the current one, `false` leaves those areas black.
- `LookAround`: `true` lets the right stick look around the room, `false` turns that off.
- `LookDistance`: how far the right stick looks, from `0` to `100`. The default is `50`, half a screen.
- `Skip`: `true` skips the logos and the opening movie, `false` plays them.
- `Game`: what starts first. `0` is the collection menu, `1` Circle of the Moon, `2` Harmony of Dissonance, `3` Aria of Sorrow, `4` Dracula X.

Restart the game after changing the resolution, `Wide`, `Skip` or `Game`.

## Known issues

- Some areas beside a room stay black.
- On screens much wider than 21:9, enemies and torches far to the side appear when you get closer.
- The menus inside the games keep their original shape, with black bars around them.
- In Dracula X, the area past the end of a level stays black.
