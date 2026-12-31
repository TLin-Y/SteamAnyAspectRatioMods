# Animal-Well-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

**Known issues:**
- Lighting and shadow effects only cover the 16:9 area of the current room. The neighbouring rooms around it can look darker, mostly in dark rooms.
- On the title screen with the two rabbits, the light can flash.
- The zoomed-in map can show a little of the map outside its frame.

The game fills any screen shape with no black bars and keeps its sharp pixel art. The extra space shows the neighbouring rooms: above and below on 16:10 and 4:3, left and right on wider screens.

## Demo

![ANIMAL WELL at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Animal%20Well/demo.jpg)

## Install

1. Extract the archive into the game folder containing `Animal Well.exe`.
2. On SteamOS / Proton, set the Steam launch option to:
   `WINEDLLOVERRIDES="dxgi=n,b" %command%`
3. On Winlator, add the environment variable `WINEDLLOVERRIDES` with value `dxgi=n,b`.

## Custom Aspect Ratio

Edit `Width` and `Height` in `AnimalWell_ARFix.ini`. `0` uses your screen size (default). Any other size runs the game in a borderless window of that size, shrunk to fit if it is larger than the screen. After connecting or disconnecting a TV, restart the game.

`ShowNeighbours = false` shows black around the current room instead of the neighbouring rooms.

## Brightness

`Brightness` sets the picture brightness in percent: `100` is the normal game, `180` is 180%. Range 50 to 300. Dark areas get the most lift, so it helps on OLED screens. Changes in the INI apply while playing.

## HUD

`ScreenEdge = true` moves the item box and hearts to the real bottom of screens taller than 16:9. On wider screens the HUD stays in the centre. Set it to `false` to keep the HUD in the 16:9 area.

```ini
[AspectRatio]
Enabled = true

[Resolution]
Width = 0
Height = 0

[View]
ShowNeighbours = true
Brightness = 100

[HUD]
ScreenEdge = true
```
