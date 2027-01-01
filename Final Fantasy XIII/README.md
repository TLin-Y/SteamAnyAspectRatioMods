# FINAL-FANTASY-XIII-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Final Fantasy XIII at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Final%20Fantasy%20XIII/demo.jpg)

The game fills the whole screen with no black bars, from 4:3 up to ultrawide and triple-monitor setups. 16:10 and 4:3 show the full width and more above and below. Wider screens show more to the sides. The minimap, the battle commands and the party HP sit at the screen edges. Movies keep their shape in the middle, and on taller screens the subtitles sit below the picture.

## 1. Install

Use the AnyAspectRatio plugin, or extract `FF13-ARFix-with-FF13Fix-v2.0.1.zip` into the folder of the game's `ffxiiiimg.exe`:

`steamapps\common\FINAL FANTASY XIII\white_data\prog\win\bin`

This package also contains [FF13Fix](https://github.com/rebtd7/FF13Fix) by rebtd7, which improves the performance and adds controller vibration. `Final-Fantasy-XIII-v2.0.1.zip` is the same mod without FF13Fix.

If you used version 1, replace the old `FF13_ARFix.ini` too. The settings have changed.

**If you use the 4GB patch (Large Address Aware):** put a copy of the original, unpatched `ffxiiiimg.exe` in the same folder and name it `untouched.exe`. Without it the game stops with "Application load error 3:0000065432". If you no longer have the original, verify the game files in Steam, copy the exe, then patch it again.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="d3d9,dinput8=n,b" %command%`

For Winlator / Wine, add the environment variable `WINEDLLOVERRIDES` with the value `d3d9,dinput8=n,b`.

On a Mac with CrossOver or NotProton, keep the default graphics setting. With DXVK the game has sound but stays black.

## 3. Custom Aspect Ratio

You do not need to change anything. The mod uses the size of your screen, and the resolution in the launcher is ignored.

To use another size, edit `Width` and `Height` in `[Resolution]` in `FF13_ARFix.ini`. Set both to 0 to go back to the screen size.

## 4. Settings

Edit `FF13_ARFix.ini` and restart the game after a change.

- `Borderless` in `[Window]`: `true` = a window without a frame that fills the screen (default). `false` = window or full screen, as chosen in the launcher.
- `MaxRatio` in `[HUD]`: how wide the HUD is on ultrawide screens. `16:9` = in the middle (default), `21:9` = wider, `0` = at the screen edges.
- `SubtitlesAtEdge` in `[HUD]`: `true` = on 16:10, 4:3 and 5:4 screens the subtitles sit at the bottom of the screen, below the movie picture (default). `false` = inside the picture.
- `Skip` in `[Intro]`: `true` = go straight to the title screen without the opening movie (default). `false` = play it. All other movies play as usual.

The options of FF13Fix are in `FF13Fix.ini`.

Connect your controller before you start the game. If you want to connect it while playing, set `DisableIngameControllerHotSwapping = false` in `FF13Fix.ini`. This turns off the vibration.

The bundled dinput8.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root. FF13Fix 1.6.4 is based on OneTweakNG by Nucleoprotein. Its GPLv3 license is included, and its source is available for [FF13Fix 1.6.4](https://github.com/rebtd7/FF13Fix/archive/refs/tags/1.6.4.zip) and its [MinHook submodule](https://github.com/TsudaKageyu/minhook/archive/423d1e45af2ed2719a5c31e990e935ef301ed9c3.zip).
