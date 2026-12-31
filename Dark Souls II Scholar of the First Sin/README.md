# Dark-Souls-II-Scholar-of-the-First-Sin-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Dark Souls II: Scholar of the First Sin at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Dark%20Souls%20II%20Scholar%20of%20the%20First%20Sin/demo.jpg)

Runs the game at any aspect ratio without black bars, also in cutscenes, with the HUD at the screen edges.

**Offline only: while the mod is installed, the game always starts offline and cannot log in to the online service. Remove the mod files before playing online.**

1. Install

Extract the mod files into your Dark Souls II Scholar of the First Sin `Game` folder (where DarkSoulsII.exe is located).

This is for Scholar of the First Sin only, not for the original Dark Souls II.

2. For SteamOS / Winlator (Wine Users)

For Steam Deck / SteamOS, open the game's Properties, then General > Launch Options, and use:
`WINEDLLOVERRIDES="dinput8=n,b" %command%`

For Winlator / Wine, add the following environment variable to the game or container settings:
Name: WINEDLLOVERRIDES
Value: dinput8=n,b

3. Custom Aspect Ratio

Open DS2_ARFix.ini and set `Width` and `Height` under `[Resolution]`. `0` uses your screen size (default). Any other size is forced. The in-game resolution setting is ignored. After connecting or disconnecting a TV, restart the game.

4. Options in DS2_ARFix.ini

- `Borderless = true`: the game always runs as a borderless window at your resolution, also when the in-game option is Fullscreen. Set it to false to use the game's own window or fullscreen mode.
- `[View] FOV`: field of view multiplier (1.0 = default, 1.1 = 110%). It can be changed while the game is running.
- `[HUD] UltrawideEdges = false`: on ultrawide screens the HUD stays in the center. Set it to true to move it to the left and right screen edges.
- `[Intro] Skip = true`: skips the logos at startup.

The prologue movie keeps its original shape.
