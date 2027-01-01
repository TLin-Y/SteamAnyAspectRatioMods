# KINGDOM-HEARTS-III-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Kingdom Hearts III at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Kingdom%20Hearts%20III/demo.jpg)

For Steam and Epic. The game fills the whole screen with no black bars, from 4:3 up to ultrawide and triple-monitor setups. On screens narrower than 16:9 the HUD moves to the screen edges. On ultrawide screens it stays in a centred 16:9 block. Pre-rendered movies keep their 16:9 picture.

## 1. Install

Extract the ZIP into `KINGDOM HEARTS III\Binaries\Win64`, beside `KINGDOM HEARTS III.exe`.

If Keyblade Masters Ultrawide is installed, this mod switches it off by renaming its `.asi` file to `.asi.off`. Restart the game once after installing.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

For Winlator / Wine, add the environment variable `WINEDLLOVERRIDES` with the value `dinput8=n,b`.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `KH3_ARFix.ini`.

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

## 4. Settings (KH3_ARFix.ini)

- FOV: field of view, 0.5 to 2.0. Default 1.0.
- NarrowScreenZoom: closer view on 16:10 and 4:3, 0 to 1. Default 0.5.
- Skip: `true` skips the logos at the start.
- Layout: HUD position. 0 = centred, 1 = screen edges, 2 = edges on 16:10 and 4:3, centred on ultrawide (default). Restart after a change.
- ReplaceKeybladeMasters: `true` switches off Keyblade Masters Ultrawide.

![Kingdom Hearts III: what each setting does](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Kingdom%20Hearts%20III/kh3.jpg)

The bundled dinput8.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root.
