# Ninja-Gaiden-Sigma-2-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

Aspect ratio fix only, based on [NinjaGaidenMCFix](https://codeberg.org/Lyall/NinjaGaidenMCFix) by Lyall. The game takes the shape of your screen.

## Install

1. Copy the files from `NG2 Aspect Ratio` (`dinput8.dll`, `NinjaGaidenMCFix.asi`, `NinjaGaidenMCFix.ini`) into the game folder, beside `NINJA GAIDEN SIGMA2.exe`.
2. SteamOS launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`. For Winlator, set the environment variable `WINEDLLOVERRIDES=dinput8=n,b`.

## Custom Aspect Ratio

Set the resolution in the game to 3840x2160. The mod replaces it with the size from `NinjaGaidenMCFix.ini`. Edit `Width` and `Height` under `[Custom Resolution]`.

- `0` (default): your screen size.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

If the game crashes or shows a black screen during in-game movies (opening a chest, the logo), try renaming the `databin/movie` folder.

## Optional mods (install manually)

These are not included. Download them from their authors and follow their instructions. Use only one of the first two; Black Mod already includes the Gore Effects.

- Black Mod by Fiend Busa: https://www.nexusmods.com/ninjagaidenmastercollection/mods/37
- Gore Effects: https://www.nexusmods.com/ninjagaidenmastercollection/mods/236
- NGS2 NM Plugin by Nozomi Miyamori: https://github.com/nm004/ngs2-nm-plugin
