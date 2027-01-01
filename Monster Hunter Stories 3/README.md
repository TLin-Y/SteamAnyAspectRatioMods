# MONSTER-HUNTER-STORIES-3-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Monster Hunter Stories 3 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Monster%20Hunter%20Stories%203/demo.jpg)

The game fills the whole screen with no black bars, from 4:3 up to ultrawide and triple-monitor setups. On screens narrower than 16:9 the HUD moves to the screen edges. On ultrawide screens it stays in a centred 16:9 block. Pre-rendered movies keep their 16:9 picture.

## 1. Install

Extract the ZIP into the game folder, beside `MONSTER_HUNTER_STORIES_3_TWISTED_REFLECTION.exe`.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="winhttp=n,b" %command%`

For Winlator / Wine, add the environment variable `WINEDLLOVERRIDES` with the value `winhttp=n,b`.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `MHStories3_ARFix.ini`.

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game. `Borderless = false` keeps the window borders.

## 4. Settings (MHStories3_ARFix.ini)

- FOVScale: field of view (1.0 = default).
- AlignToEdges: keeps the HUD and menus in their correct shape, at the screen edges on narrow screens and in the centre on ultrawide screens.
- Skip: skips the logos when the game starts.
- DisableVignette: removes the dark screen corners.
- DetailedTrees: shows distant trees as real trees instead of flat pictures on ultrawide screens.

The bundled winhttp.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root.
