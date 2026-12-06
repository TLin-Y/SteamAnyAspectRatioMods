# WARRIORS-OROCHI-3-Ultimate-Any-Aspect-Ratio-Fov-With-Slow-Motion-Fix

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![WARRIORS OROCHI 3 Ultimate at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Warriors%20Orochi%203%20Ultimate/demo.jpg)

Works in any mode: pick the last in-game resolution (it shows your screen size, e.g. 1280x800 on Steam Deck) for a native picture with a fitted HUD, or keep the old way (1280x720 with SteamOS display scaling set to "Stretch").

# Install
Extract the mod files directly into your Steam game.exe folder.

# For SteamOS / Winlator (Wine Users)
For Steam Deck / SteamOS, open the game's Properties, then General > Launch Options, and use:
`WINEDLLOVERRIDES="dinput8=n,b" %command%`

For Winlator / Wine, add this environment variable to the game or container settings:
Name: WINEDLLOVERRIDES
Value: dinput8=n,b

# Custom Aspect Ratio
Open WO3U_ARFix.ini with any text editor. Under [Custom Resolution], Width and Height set the resolution (e.g., 4:3, 16:10, 21:9); 0 uses your screen size. Set Enabled = false to keep the game's own resolution list.

FOVPercent under [FOV] changes the field of view: 100 is the normal view, 110 shows 10% more (50 to 200).

HudToEdges under [Fix HUD] places the battle HUD at the screen edges on screens narrower than 16:9 (4:3, 16:10). Set it to false to keep the HUD centred. On these screens the Gauntlet Mode minimap shows the whole map without fog.

# Known issue
Gauntlet Mode: in some stages the glow under your party can flicker for a frame.

# Credits
Custom resolution and HUD fixes adapted from [WO3UFix](https://codeberg.org/Lyall/WO3UFix) by Lyall (MIT License, included as LICENSE-WO3UFix.txt).
