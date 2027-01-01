# Cuphead-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

The mod needs the Windows version of the game. On macOS Steam with NotProton: Properties > Compatibility > pick a CrossOver version. Windows Steam in CrossOver or CrossOver Preview already runs the Windows version. CrossOver Preview (CrossArch, not Wine) needs no Wine DLL override; with NotProton or a CrossOver bottle, the AnyAspectRatio desktop app sets it on Apply.

The game fills any screen shape with no black bars. Wider screens show more to the sides; 16:10 and 4:3 keep the full width and show more above and below. Enemies and attacks keep their original timing.

## Demo

![Cuphead at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Cuphead/demo.jpg)

## Install

1. Extract the archive into the game folder containing `Cuphead.exe`.
2. On SteamOS / Proton, set the Steam launch option to:
   `WINEDLLOVERRIDES="winhttp=n,b" %command%`
3. On Winlator, add the environment variable `WINEDLLOVERRIDES` with value `winhttp=n,b`.

## Custom Aspect Ratio

Edit `Width` and `Height` in `Cuphead_ARFix.ini`.

- `0` (default): your screen size, in full screen.
- `1`: the resolution picked in the game options.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

Except with `0`, the game's Fullscreen option still applies. On macOS (CrossOver) the values are ignored; choose the resolution in the game.

## Options

- `FOV`: shows more or less of the level: `1.2` = 20% more, `0.8` = closer. Range 0.5 to 2.0.
- `FitLevel`: keeps the wider view inside the level artwork where the level has edges.
- `BlackBorders`: shows black where the level artwork ends.
- `MapFix`: lets the map camera and player reach the map edges.
- `HUDFix`: on screens wider than 16:9, keeps the HUD and menus inside the centred 16:9 area; `false` puts them at the screen edges. On narrower screens the HUD is always at the edges.

```ini
[AspectRatio]
Enabled = true

[Resolution]
Width = 0
Height = 0

[View]
FOV = 1.0
FitLevel = true
BlackBorders = true

[Map]
MapFix = true

[HUD]
HUDFix = true
```

## Known Issues

The game's artwork is drawn for 16:9, so some things cannot be filled:

- Past the edge of a level's artwork the screen is black, and some far backgrounds end with a hard edge on 32:9 and wider.
- Boss stages are about 2:1 wide; on 32:9 and wider, much of the screen is black. A lower `FOV` reduces this.
- Enemies appear at the edge of the original 16:9 view, so on very wide screens they can pop in inside the picture.
- The title picture stays 16:9.
- With `HUDFix` on very wide screens, the pause menu darkens only the centred 16:9 area.
- On 4:3 the map's coin counter and EQUIP prompt sit a little lower than the screen corners.
