# MONSTER-HUNTER-WILDS-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Monster Hunter Wilds at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Monster%20Hunter%20Wilds/demo.jpg)

The game fills the whole screen with no black bars, from 4:3 up to ultrawide and triple-monitor setups. On screens narrower than 16:9 the HUD and the button hints move to the screen edges.

Why?
- REFramework is incompatible with ARM64EC containers and can crash when its x86 instrumentation is dispatched. This mod applies aspect-ratio and FOV fixes without relying on REFramework.

## 1. Install

Extract the ZIP into the game folder, beside `MonsterHunterWilds.exe`.

REFramework can stay installed. When its Ultrawide fix is on, this mod leaves the aspect ratio and FOV to REFramework.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="winhttp=n,b" %command%`

For Winlator / Wine, add the environment variable `WINEDLLOVERRIDES` with the value `winhttp=n,b`.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `MHWilds_ARFix.ini`.

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game. `Borderless = false` keeps the window borders.

## 4. Settings (MHWilds_ARFix.ini)

- FOVScale: field of view (1.0 = default).
- AlignToEdges: on screens narrower than 16:9, moves the HUD and button hints to the screen edges.
- Ultrawide: HUD position on ultrawide screens, from 0 (screen edges) to 100 (centred 16:9 block, default).
- DisableVignette: removes the dark screen corners.

The bundled winhttp.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root.
