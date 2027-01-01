# DEVIL-MAY-CRY-5-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Devil May Cry 5 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Devil%20May%20Cry%205/demo.jpg)

The game fills the whole screen with no black bars. The resolution is set for you, and no SteamOS display scaling is needed.

Why?
- REFramework is incompatible with ARM64EC containers and can crash when its x86 instrumentation is dispatched. This mod applies the aspect-ratio fix without relying on REFramework.
- It replaces the old "Devil May Cry 5 Vergil Ultrawide Fix.exe" patcher, which only works on a 2020 build of the game and edits the exe. This mod leaves the game files unchanged.

1. Install

Extract the mod files directly into your game root folder (where DevilMayCry5.exe is located).

2. For SteamOS / Winlator (Wine Users)

For Steam Deck / SteamOS, open the game's Properties, then General > Launch Options, and use:
`WINEDLLOVERRIDES="dinput8=n,b" %command%`

For Winlator / Wine, add the following environment variable to the game or container settings:
Name: WINEDLLOVERRIDES
Value: dinput8=n,b

3. Custom Aspect Ratio

Open DevilMayCry5_ARFix.ini with any text editor and edit Width and Height under [Resolution].

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

The picture always takes the shape of the window. Screens narrower than 16:9 show more above and below, wider screens more to the sides. This mod does not include an FOV setting.

4. Full-Screen Stretching (old way)

The old way (in-game 1280x720 with SteamOS display scaling set to "Stretch") still works. Set Width and Height to 1, and AspectWidth and AspectHeight to the ratio of your screen, for example 16 and 10. To go back to the game's own black bars, set Enabled = false under [FitScreen].

Use the game's borderless or windowed mode.

The bundled dinput8.dll is from Ultimate ASI Loader. Its MIT license is included in Devil-May-Cry-5-v1.3.0.zip and in the repository root.
