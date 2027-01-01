# PRAGMATA-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![PRAGMATA at 16:10](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/PRAGMATA/1610.jpg)

![PRAGMATA at 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/PRAGMATA/329.jpg)

## 1. Install

Extract the ZIP into the game folder, beside `PRAGMATA.exe`.

## 2. Optional: SteamOS / Proton / Winlator / macOS

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Window]` in `PRAGMATA_ARFix.ini`.

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game. Set `Borderless = false` to keep window borders.

The fix selects the engine display type that matches the configured aspect
ratio so the mouse cursor and menu input stay aligned. `ForceAspectDisplayType`
is enabled by default; existing INI files using `ForceFit` remain compatible.
