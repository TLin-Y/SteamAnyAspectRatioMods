# KINGDOM-HEARTS-HD-2.8-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Kingdom Hearts HD 2.8 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Kingdom%20Hearts%20HD%202.8%20Final%20Chapter%20Prologue/demo.jpg)

For Dream Drop Distance and 0.2 Birth by Sleep.

The games fill the whole screen with no black bars, from 4:3 up to ultrawide and triple-monitor setups. 16:10 and 4:3 show more above and below, wider screens show more to the sides. The HUD and minimap sit at the screen edges on 16:10 and 4:3, and stay together in the middle on ultrawide. Pre-rendered movies keep their 16:9 picture.

## 1. Install

Extract the ZIP into the game folder, beside `KINGDOM HEARTS Dream Drop Distance.exe`. The files for 0.2 Birth by Sleep go into their own folder automatically.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

For Winlator / Wine, add the environment variable `WINEDLLOVERRIDES` with the value `dinput8=n,b`.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `KH_ARFix.ini`.

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution picked in the game. 0.2 Birth by Sleep only, Dream Drop Distance uses your screen size.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

## 4. Settings (KH_ARFix.ini)

- FOV: field of view, 0.5 to 2.0. Default 1.0.
- NarrowScreenZoom: closer view on 16:10 and 4:3, 0 to 1. Default 0.5. 0.2 Birth by Sleep only.
- SmoothCutscenes: `true` runs cutscenes above 30 fps. Dream Drop Distance only.
- SteadyFrames: `true` reduces stutter. Default `false`. Dream Drop Distance only.
- Skip: `true` skips the logos at the start.
- AspectRatio Enabled: `false` brings back the black bars. Dream Drop Distance only.
- HUD Enabled: `false` keeps the original HUD position. Dream Drop Distance only.
- Layout: HUD position. 0 = centred, 1 = screen edges, 2 = edges on 16:10 and 4:3, centred on ultrawide (default). Restart after a change.

Pictures: [Dream Drop Distance](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Kingdom%20Hearts%20HD%202.8%20Final%20Chapter%20Prologue/ddd.jpg), [0.2 Birth by Sleep](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Kingdom%20Hearts%20HD%202.8%20Final%20Chapter%20Prologue/kh02.jpg).

The bundled dinput8.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root.
