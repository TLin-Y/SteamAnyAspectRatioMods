# DARK SOULS: REMASTERED-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![DARK SOULS: REMASTERED at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/DARK%20SOULS%20REMASTERED%20FOV/demo.jpg)

Runs the game at any resolution and aspect ratio, with the field of view set automatically.

**Offline only: while the mod is installed, the game always starts offline and cannot log in to the online service. Remove the mod files before playing online.**

1. Install

Extract the mod files into your DARK SOULS REMASTERED folder (where DarkSoulsRemastered.exe is located). If you used my older version, overwrite its files.

2. For SteamOS / Winlator (Wine Users)

For Steam Deck / SteamOS, open the game's Properties, then General > Launch Options, and use:
`WINEDLLOVERRIDES="dinput8=n,b" %command%`

For Winlator / Wine, add the following environment variable to the game or container settings:
Name: WINEDLLOVERRIDES
Value: dinput8=n,b

3. Custom Aspect Ratio

Open DSR_FovFix.ini and set `Width` and `Height` under `[Resolution]`. `0` uses your screen size (default). Any other size is forced. The in-game resolution setting is ignored. After connecting or disconnecting a TV, restart the game.

4. Options in DSR_FovFix.ini

- `Borderless = true`: the game always runs as a borderless window at your resolution. Set it to false to use the game's own window or fullscreen mode.
- `[View] FOV`: field of view multiplier (1.0 = default, 1.1 = 110%). You can change it while the game is running.
- `[HUD] UltrawideEdges = false`: on ultrawide screens the HUD stays in the center. Set it to true to use the screen edges. On 4:3 and 16:10 the HUD is always at the edges.
- `[Intro] Skip = true`: skips the logos at startup.
