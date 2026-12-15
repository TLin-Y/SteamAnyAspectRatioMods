# DRAGONS-DOGMA-2-Any-Aspect-Ratio-and-FOV

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Dragon's Dogma 2 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Dragons%20Dogma%202/demo.jpg)

Set the in-game resolution to your screen resolution (Steam Deck: 1280x800). The game now fills the whole screen with no black bars, from 4:3 up to ultrawide and triple-monitor setups; the mouse and menus line up, and cutscenes fill the screen too. No SteamOS display scaling needed.

Why?
- REFramework is incompatible with ARM64EC containers and can crash when its x86 instrumentation is dispatched. This mod applies aspect-ratio and FOV fixes without relying on REFramework.

1. Install

Extract the mod files directly into your game root folder (where DD2.exe is located).

2. For SteamOS / Winlator (Wine Users)

For Steam Deck / SteamOS, open the game's Properties, then General > Launch Options, and use:
`WINEDLLOVERRIDES="dinput8=n,b" %command%`

For Winlator / Wine, add the following environment variable to the game or container settings:
Name: WINEDLLOVERRIDES
Value: dinput8=n,b

3. Settings (DD2_ARFix.ini)

- Width / Height: window size for a resolution the game does not offer (0 = use the in-game resolution).
- FOVScale: field of view (1.0 = default).
- AlignToEdges: on screens narrower than 16:9, moves the HUD (health bars, notices, map title) to the screen edges.
- DisableVignette: removes the dark screen corners.

The bundled dinput8.dll is from Ultimate ASI Loader. Its MIT license is included in Dragons-Dogma-2-v1.0.0.zip and in the repository root.
