# Castlevania-Advance-Collection-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Castlevania Advance Collection at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Castlevania%20Advance%20Collection/demo.jpg)

Circle of the Moon, Harmony of Dissonance, Aria of Sorrow and Dracula X fill the whole screen, from 4:3 to 48:9. You see more of the room, and the view stops at its ends as in the original.

## Install

Extract `AdvanceCollection_ARFix.asi`, `AdvanceCollection_ARFix.ini`, and `winmm.dll` into the game folder
(`Castlevania Advance Collection`), beside `game.exe`.

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winmm=n,b" %command%
```

## Custom Aspect Ratio

Edit `Width` and `Height` in `AdvanceCollection_ARFix.ini`. `0` uses your screen size (default). Any other size is forced.
After connecting or disconnecting a TV, restart the game.

## Look around

Hold the right stick to look around the room while you play. On a 4:3 screen, set `WideMode = Wide` for this. The health bar stays in place, and the view stops at the edge of the room.

## Map

A small see-through map shows the explored castle in the top right corner while you play, in all games except Dracula X. Click the right stick to switch it between small, large and off. SELECT still opens the full map.

## Settings

All settings are in `AdvanceCollection_ARFix.ini`:

- `WideMode`: `Auto` decides by your screen, a wider screen shows more of the room. `Wide` always shows the wide picture, with all the wide settings here. `False` keeps the original picture on every screen, with the map over it. The default is `Auto`.
- `StopAtRoomEdges`: `true` stops the view at the ends of a room, as in the original. `false` keeps your character in the middle, and you see the next room there.
- `ShowNeighbours`: `true` shows the rooms next to the current one, `false` leaves those areas black.
- `LookAround`: `true` lets the right stick look around the room, `false` turns that off. Only with the wide picture, not on a 4:3 screen with `WideMode = Auto`.
- `LookDistance`: how far the right stick looks, from `0` to `100`. The default is `50`, half a screen.
- `ClickResizesMap`: `true` lets a click of the right stick change the map, `false` turns that off.
- `ShowMap`: `true` shows the map while you play, `false` hides it.
- `MapOpacity`: how solid the map is, from `0` to `100`. The default is `80`.
- `Skip`: `true` skips the logos and the opening movie, `false` plays them.
- `Game`: what starts first. `0` is the collection menu, `1` Circle of the Moon, `2` Harmony of Dissonance, `3` Aria of Sorrow, `4` Dracula X.
- `LoadLatestSave`: `true` also loads your latest save state of that game.

Restart the game after changing the resolution, `WideMode`, `Skip` or `Game`.

## Known issues

- Some areas beside a room stay black.
- On screens much wider than 21:9, enemies and torches far to the side appear when you get closer.
- The menus inside the games keep their original shape, with black bars around them.
- In Dracula X, the area past the end of a level stays black.
