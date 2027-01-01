# Alabaster Dawn-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Alabaster Dawn at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Alabaster%20Dawn/demo.jpg)

The game fills any screen shape with no black bars. Wider screens show more of the world to the sides; 16:10 and 4:3 show more above and below. HUD and menus follow the screen edges.

Made for Early Access version 0.2.0-9.

## Install

Extract the ZIP into the game folder `steamapps\common\Alabaster Dawn` and replace `package.json`. Keep a copy of the original `package.json` if you want to remove the mod by hand later.

A game update or "Verify integrity of game files" in Steam restores the original `package.json` and turns the mod off; extract the ZIP again.

## SteamOS / Winlator

No launch option is needed.

## Custom Aspect Ratio

Edit `Width` and `Height` in `AlabasterDawn_ARFix.ini`.

- `0` (default): your screen size. The game starts in full screen.
- `1`: the window size picked in the game. Full screen has the shape of your screen.
- Any other size, for example `1280` and `800`: the game window opens at that size. Full screen (F11 or the game options) uses that shape.

After connecting or disconnecting a TV, restart the game.

## Field of View

`FOV` shows more of the world: `1.1` = 110%, `1.0` = the normal game view. Range 0.5 to 2.0. The HUD gets smaller with higher values.

```ini
[AspectRatio]
Enabled = true

[Resolution]
Width = 0
Height = 0

[View]
FOV = 1.0
```

## Known issues

- On screens much wider than 16:9, small rooms and some cutscene backgrounds do not reach the screen edges.
- One opening cutscene shows a darker box in the middle of the screen on very wide screens.
