# KINGDOM-HEARTS-HD-1.5-2.5-ReMIX-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![The four games at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Kingdom%20Hearts%20HD%201.5-2.5%20ReMIX/demo.jpg)

For Kingdom Hearts Final Mix, Re:Chain of Memories, Kingdom Hearts II Final Mix and Birth by Sleep Final Mix, on Steam and Epic.

The games fill the whole screen with no black bars, from 4:3 up to ultrawide and triple-monitor setups. 16:10 and 4:3 show more above and below, wider screens show more to the sides. The HUD sits at the screen edges on 16:10 and 4:3, and stays together in the middle on ultrawide. Pre-rendered movies keep their 16:9 picture.

## 1. Install

Extract the ZIP into the game folder, beside `KINGDOM HEARTS FINAL MIX.exe`.

If Keyblade Masters Ultrawide is installed, this mod switches it off by renaming its `.asi` file to `.asi.off`. If you start a game without the launcher, restart it once after installing.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

For Winlator / Wine, add the environment variable `WINEDLLOVERRIDES` with the value `dinput8=n,b`.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `KH_ARFix.ini`. `0` uses your screen size (default). Any other size runs the games in a borderless window of that size. After connecting or disconnecting a TV, restart the game.

## 4. Settings (KH_ARFix.ini)

- FOV: field of view, 0.5 to 2.0. Default 1.0.
- NarrowScreenZoom: closer view on 16:10 and 4:3, 0 to 1. Default 0.5. Kingdom Hearts II only.
- SmoothCutscenes: `true` runs cutscenes above 30 fps.
- SteadyFrames: `true` reduces stutter. Default `false`.
- Skip: `true` skips the logos at the start.
- AspectRatio Enabled: `false` brings back the black bars.
- HUD Enabled: `false` keeps the original HUD position.
- Layout: HUD position. 0 = centred, 1 = screen edges, 2 = edges on 16:10 and 4:3, centred on ultrawide (default). Restart after a change.
- ReplaceKeybladeMasters: `true` switches off Keyblade Masters Ultrawide.

Pictures: [Kingdom Hearts](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Kingdom%20Hearts%20HD%201.5-2.5%20ReMIX/kh1.jpg), [Re:Chain of Memories](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Kingdom%20Hearts%20HD%201.5-2.5%20ReMIX/recom.jpg), [Kingdom Hearts II](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Kingdom%20Hearts%20HD%201.5-2.5%20ReMIX/kh2.jpg), [Birth by Sleep](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Kingdom%20Hearts%20HD%201.5-2.5%20ReMIX/bbs.jpg).

![Before and after](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Kingdom%20Hearts%20HD%201.5-2.5%20ReMIX/fixes.jpg)

The bundled dinput8.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root.
