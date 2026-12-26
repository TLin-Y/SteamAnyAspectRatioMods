# RUNE-FACTORY-GUARDIANS-OF-AZUMA-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Rune Factory: Guardians of Azuma at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Rune%20Factory%20Guardians%20of%20Azuma/demo.jpg)

The game fills the whole screen with no black bars, from 4:3 up to ultrawide and triple-monitor setups. The world map and menus fit your screen too. On screens narrower than 16:9 the HUD moves to the screen edges. On ultrawide screens the HUD and menus stay in a centred 16:9 block, the widest the original game supports.

## 1. Install

Extract the ZIP into `Game\Binaries\Win64` inside the game folder, beside `Game-Win64-Shipping.exe`.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="dxgi=n,b" %command%`

For Winlator / Wine, add the environment variable `WINEDLLOVERRIDES` with the value `dxgi=n,b`.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `RuneFactoryAzuma_ARFix.ini`. The default is 1280x800 (16:10). Set both to 0 to use your screen resolution. The mod replaces the resolution and window mode set in the game. Restart the game after a change so that the menus fit the new size.

## 4. Settings (RuneFactoryAzuma_ARFix.ini)

- Multiplier: field of view (1.0 = default, 0.5 to 2.0).
- Layout: HUD position. 0 = screen edges, 1 = centred 16:9 block, 2 = centred only on ultrawide screens (default).
- MaxRatio: widest area the menus use on ultrawide screens. 16:9 = like the original game (default), 21:9 = wider, 0 = full screen width.

The character preview on the Party page keeps its 16:9 picture.

## 5. What it fixes

| Problem | With the mod |
|---|---|
| Black bars on any screen that is not 16:9 | The picture fills the screen |
| The room or building around you disappears when the Camp menu opens on 4:3 and 16:10 | It stays visible |
| Menus on ultrawide are spread from edge to edge with a cut-off background | Menus stay in the centre and the background fills the screen |
| The world map is stretched on ultrawide and its icons are in the wrong place | The map keeps its shape and the icons line up |
| The blur behind messages ends in the middle of the screen | The blur covers the whole screen |
| The night sky behind the end-of-day report does not fill the screen | The sky fills the screen |

![What the mod fixes](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Rune%20Factory%20Guardians%20of%20Azuma/fixes.jpg)

The bundled dxgi.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root.
