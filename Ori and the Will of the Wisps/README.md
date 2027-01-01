# Ori-and-the-Will-of-the-Wisps-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Ori and the Will of the Wisps at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Ori%20and%20the%20Will%20of%20the%20Wisps/demo.jpg)

The game fills the whole screen with no black bars, from 4:3 up to ultrawide and triple-monitor setups. 4:3 and 16:10 screens see more above and below, wider screens see more at the sides.

## 1. Install

Extract the ZIP into the game folder, beside `oriwotw.exe`.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="version=n,b" %command%`

For Winlator / Wine, add the environment variable `WINEDLLOVERRIDES` with the value `version=n,b`.

## 3. Resolution

Play in full screen. The picture always takes the shape of your screen. Edit `Width` and `Height` in `OriARFix.ini`, then restart the game.

- `0` (default): your screen size. The resolution in the game options has no effect in full screen.
- `1`: the resolution picked in the game. Full screen keeps its height and takes the shape of your screen. Use a lower one for more speed.
- Any other size, for example `1280` and `800`: that size is forced.

With `0` and `1`, a window keeps the size picked in the game. After connecting or disconnecting a TV, restart the game.

## 4. Settings (OriARFix.ini)

- MaintainFOV: true (default) keeps the full 16:9 width on narrower screens, false keeps the original height.
- FOVScale: zoom (1.0 = default, 1.15 = closer).

The bundled version.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root.
