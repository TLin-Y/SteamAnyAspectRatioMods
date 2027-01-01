# WARRIORS-OROCHI-4-Ultimate-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![WARRIORS OROCHI 4 Ultimate at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Warriors%20Orochi%204%20Ultimate/demo.jpg)

Fills the screen at any aspect ratio. The HUD, menus and movies keep their 16:9 shape, and screens narrower than 16:9 get extra view above and below.

# Install
Extract the mod files directly into your Steam game.exe folder.

In the game's graphics settings, pick the last resolution (it shows your screen size, e.g. 1280x800 on Steam Deck). Fullscreen and windowed both work.

# For SteamOS / Winlator (Wine Users)
For Steam Deck / SteamOS, open the game's Properties, then General > Launch Options, and use:
`WINEDLLOVERRIDES="dinput8=n,b" %command%`

For Winlator / Wine, add this environment variable to the game or container settings:
Name: WINEDLLOVERRIDES
Value: dinput8=n,b

# Custom Aspect Ratio
Open WO4U_ARFix.ini with any text editor. The picture takes the shape of your screen by itself. Screens narrower than 16:9 show more above and below.

FOVScale changes the field of view: 1.0 is the normal view, and lower values show more.

Under [Custom Resolution], Width and Height set the last resolution of the game's list:

- `0` (default): your screen size.
- `1`: the game's own list, unchanged.
- Any other size, for example `1280` and `800`.

In full screen the game stretches a forced size to the whole screen. Use windowed mode for a size with another shape than your screen.

After connecting or disconnecting a TV, restart the game.

To force another shape, set TargetWidth and TargetHeight, for example 16 and 10. 0 is automatic.
