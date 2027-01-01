# RESIDENT-EVIL-7-Any-Aspect-Ratio-and-FOV

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Resident Evil 7 demo](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Resident%20Evil%207/demo.jpg)

The game fills the whole screen with no black bars. The resolution is set for you, and no SteamOS display scaling is needed.

Why?
- REFramework is incompatible with ARM64EC containers and can crash when its x86 instrumentation is dispatched. This mod works without it, and also beside it.

1. Install

Extract the mod files directly into your game root folder (where re7.exe is located).

REFramework can stay installed. When its Ultrawide fix is on, this mod leaves the aspect ratio and FOV to REFramework.

Updating from an older version: the first start renames the old `dinput8.dll` to `dinput8.dll.old`. You can delete that file.

2. For SteamOS / Winlator (Wine Users)

For Steam Deck / SteamOS, open the game's Properties, then General > Launch Options, and use:
`WINEDLLOVERRIDES="winhttp=n,b" %command%`

For Winlator / Wine, add the following environment variable to the game or container settings:
Name: WINEDLLOVERRIDES
Value: winhttp=n,b

3. Custom Aspect Ratio & FOV

Open RE7_ARFix.ini with any text editor and edit Width and Height under [Resolution].

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

On screens wider than 16:9 the view is widened to the sides and the HUD and menus keep their 16:9 shape. On screens wider than 21:9 the vignette is turned off.

To change the FOV, edit FOVScale under [FOV].

4. Full Screen

The mod removes the game's black bars so the picture fills any screen at full resolution. To go back to the game's own black bars, set Enabled = false under [FitScreen] in RE7_ARFix.ini.

The bundled winhttp.dll is from Ultimate ASI Loader. Its MIT license is included in Resident-Evil-7-v1.6.0.zip and in the repository root.
