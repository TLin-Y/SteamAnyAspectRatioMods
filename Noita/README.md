# NOITA-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Noita at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Noita/demo.jpg)

The game fills the whole screen with no black bars, from 4:3 up to ultrawide and triple-monitor setups. 16:10 and 4:3 show more above and below, wider screens show more to the sides, at the normal pixel size. The HUD sits at the screen edges, and on ultrawide it stays in the middle so you do not have to look far to the sides. Light and darkness stay in the right place.

This is not a Workshop mod. You do not need to enable anything in the game's Mods menu. Turn off other ultrawide or resolution mods.

## 1. Install

Extract the ZIP into the game folder, beside `noita.exe`.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="winmm=n,b" %command%`

For Winlator / Wine, add the environment variable `WINEDLLOVERRIDES` with the value `winmm=n,b`.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `Noita_ARFix.ini`. `0` uses your screen size (default). Any other size is forced. After connecting or disconnecting a TV, restart the game. The resolution in the game options is ignored. The window mode still works.

## 4. HUD Position

`MaxRatio` in `[HUD]` sets how wide the HUD is on ultrawide screens. It moves the wands, inventory, health bars and messages.

- `16:9`: in the middle, like on a normal screen (default)
- `21:9`: wider
- `0`: at the screen edges

Restart the game after a change.

## 5. Text Size

`Size` in `[Text]` makes the text larger: `1.0` = normal, up to `1.5` for small screens like the Steam Deck. The options menu keeps its normal text size. Restart the game after a change.

## 6. What it fixes

| Problem | With the mod |
|---|---|
| Black bars on any screen that is not 16:9 | The picture fills the screen |
| Darkness covers places that should be lit on 4:3 and 16:10 | Light and darkness line up with the world |
| Wide screens show caves you have not explored yet | Unexplored caves stay dark |
| Tiny menus on large screens | Menus keep their normal size |
| "Apply & Return" in the options brings the bars back | Your screen size is kept |
| Wands and health bars far apart on ultrawide | The HUD stays in the middle |
| Small text on handhelds | `Size` makes it larger |

![What the mod fixes](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Noita/fixes.jpg)

The bundled winmm.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root.
