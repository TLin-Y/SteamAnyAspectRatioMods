# The-Messenger-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

The game fills any screen shape with no black bars. Wider screens show more to the sides; 16:10 and 4:3 keep the full width and show more above and below. Story pictures keep their 16:9 shape.

## Demo

![The Messenger at 4:3, 16:10 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/The%20Messenger/demo.jpg)

## Install

1. Extract the archive into the game folder containing `TheMessenger.exe`.
2. On SteamOS / Proton, set the Steam launch option to:
   `WINEDLLOVERRIDES="winhttp=n,b" %command%`
3. On Winlator, add the environment variable `WINEDLLOVERRIDES` with value `winhttp=n,b`.

## Custom Aspect Ratio

Edit `Width` and `Height` in `TheMessenger_ARFix.ini`.

- `0` (default): your screen size, in full screen.
- `1`: the resolution picked in the game options.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

Except with `0`, the game's Fullscreen option still applies. On macOS (CrossOver) the values are ignored; choose the resolution in the game.

## Field of View

`FOV` shows more or less of the level: `1.2` = 20% more, `0.8` = closer. Range 0.5 to 2.0. The HUD keeps its size.

## HUD

On screens wider than 16:9, `Centered = true` keeps the HUD information inside the centred 16:9 area so it stays easy to read; `false` puts it at the screen edges. `Transparent = true` hides the black HUD bar so the level shows behind it; `false` keeps the bar.

```ini
[AspectRatio]
Enabled = true

[Resolution]
Width = 0
Height = 0

[View]
FOV = 1.0

[HUD]
Centered = true
Transparent = true
```
