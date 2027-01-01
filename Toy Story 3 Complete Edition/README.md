# Toy Story 3 Complete Edition-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Toy Story 3 Complete Edition at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Toy%20Story%203%20Complete%20Edition/demo.jpg)

Runs the game at any resolution and aspect ratio without black bars. Narrower screens show more above and below; wider screens show more at the sides. Videos stay 16:9.

> [!NOTE]
> The game uses a very wide camera. If it looks stretched or makes you dizzy on a small screen, set `Multiplier = 0.8`.

## Install

Extract `ToyStory3_ARFix.asi`, `ToyStory3_ARFix.ini`, and `dinput8.dll` into the game folder (beside `Toy Story 3 Complete Edition.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dinput8=n,b" %command%
```

## Settings

Edit `ToyStory3_ARFix.ini` and restart the game:

```ini
[Resolution]
Width = 0
Height = 0

[FOV]
Multiplier = 1.0

[HUD]
Layout = 2

[Intro]
Skip = 1

[Graphics]
ShadowResolution = 1.0
ShadowDistance = 0
RenderScale = 1.0
AnisotropicFiltering = 0
```

- `Width`, `Height`: `0` = your screen size (default), `1` = the resolution picked in the game, any other size is forced. After connecting or disconnecting a TV, restart the game.
- `Multiplier`: camera field of view, 0.5 to 2.0
- `Layout`: HUD position
  - `2`: screen edges on 4:3 and 16:10, centered 16:9 on wider screens
  - `1`: centered 16:9
  - `0`: stretched
- `Skip`: `1` = skip the startup logos
- `ShadowResolution`: sharper shadows, 1.0 to 6.0
- `ShadowDistance`: how far shadows are drawn, up to 200. `0` = game default
- `RenderScale`: `2.0` = smoother edges, below `1.0` = faster
- `AnisotropicFiltering`: sharper distant textures, up to 16
