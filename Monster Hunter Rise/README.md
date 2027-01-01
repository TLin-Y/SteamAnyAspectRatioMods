# Monster Hunter Rise-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

Runs the game at any aspect ratio without black bars.

Why?
- REFramework currently blows up on ARM64EC containers. It crashes straight away once the x86 instrumentation gets dispatched.

1. Install

Extract the mod files directly into your Monster Hunter Rise root folder (where MonsterHunterRise.exe is located).

2. For SteamOS / Winlator (Wine Users)

For Steam Deck / SteamOS, open the game's Properties, then General > Launch Options, and use:
`WINEDLLOVERRIDES="dinput8=n,b" %command%`

For Winlator / Wine, add the following environment variable to the game or container settings:
Name: WINEDLLOVERRIDES
Value: dinput8=n,b

3. macOS

- macOS Steam with NotProton: Properties > Compatibility > pick a CrossOver version.
- Windows Steam in a CrossOver bottle: no Compatibility setting is needed.
- CrossOver Preview (CrossArch, not Wine): no Wine DLL override is needed.

With NotProton or a CrossOver bottle, the AnyAspectRatio desktop app sets the Wine DLL override on Apply.

4. Full Screen (default)

Keep the in-game Aspect Ratio at 16:9 and use borderless or windowed mode. Edit `Width` and `Height` under `[Resolution]` in MHRiseFix.ini.

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

The game fills the whole screen; the status bar stays at the top, the minimap and item bar at the bottom, and menus are centered.

Ultrawide screens (21:9, 32:9, 48:9): keep the in-game Aspect Ratio at 16:9; the view widens to fit and the HUD stays in the center 16:9 area. The game supports 21:9 natively, so on a 21:9 screen you can also skip the mod and use the in-game 21:9 Aspect Ratio and Ultra-wide UI Position Correction.

HUD: `AlignHUD = true` under `[FitScreen]` in MHRiseFix.ini moves the HUD to fit your screen (the layout above on taller screens, the center on ultrawide). Set it to false to keep the game's own HUD layout.

Field of view: change `Multiplier` under `[FOV]` in MHRiseFix.ini (1.0 = default, 1.1 = 110%).

5. Full-Screen Stretching (old way)

Set your SteamOS display scaling to "Stretch" and set the in-game resolution to 1280x720. In the ini, set Width and Height to 1, and TargetWidth and TargetHeight to the ratio of your screen, for example 16 and 10. The picture is rendered at that ratio and stretched to fill the screen.

To go back to this behavior only, set `Enabled = false` under `[FitScreen]` in MHRiseFix.ini.

## Demo

![Monster Hunter Rise demo](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Monster%20Hunter%20Rise/demo.jpg)
