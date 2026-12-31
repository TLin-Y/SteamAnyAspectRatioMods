# Dark-Souls-III-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Dark Souls III at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Dark%20Souls%20III/demo.jpg)

Runs the game at any aspect ratio without black bars, with the HUD at the screen edges.

**Offline only: while the mod is installed, the game always starts offline and cannot log in to the online service. Remove the mod files before playing online.**

1. Install

Extract the mod files into your Dark Souls III `Game` folder (where DarkSoulsIII.exe is located).

If you used my older version, delete `d3d11.dll` from that folder; it is no longer needed.

2. For SteamOS / Winlator (Wine Users)

For Steam Deck / SteamOS, open the game's Properties, then General > Launch Options, and use:
`WINEDLLOVERRIDES="dinput8=n,b" %command%`

For Winlator / Wine, add the following environment variable to the game or container settings:
Name: WINEDLLOVERRIDES
Value: dinput8=n,b

3. Custom Aspect Ratio

Open DS3_ARFix.ini and set `Width` and `Height` under `[Resolution]`. `0` uses your screen size (default). Any other size is forced. The in-game resolution setting is ignored. After connecting or disconnecting a TV, restart the game.

4. Options in DS3_ARFix.ini

- `Borderless = true`: the game always runs as a borderless window at your resolution, also when the in-game option is Fullscreen. Set it to false to use the game's own window or fullscreen mode.
- `[HUD] Edges = true`: on 4:3 and 16:10 the health bars sit at the top edge and the items and souls at the bottom edge. On ultrawide screens the HUD stays in the center.
- `[View] FOV`: field of view multiplier (1.0 = default, 1.1 = 110%).
- `[Image] Vignette = auto`: removes the dark screen edges on ultrawide screens. `false` removes them everywhere, `true` keeps them.
- `[Framerate] Limit = 60`: frame rate limit (for example 120, or 0 for unlimited). The game was made for 60, so I keep 60 as the default.
- `[Intro] Skip = true`: skips the logos at startup.

FOV, Vignette and Limit can be changed while the game is running.
