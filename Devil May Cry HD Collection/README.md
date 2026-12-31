# Devil May Cry HD Collection-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Devil May Cry at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Devil%20May%20Cry%20HD%20Collection/dmc1demo.jpg)

![Devil May Cry 2 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Devil%20May%20Cry%20HD%20Collection/dmc2demo.jpg)

![Devil May Cry 3 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Devil%20May%20Cry%20HD%20Collection/dmc3demo.jpg)

Runs Devil May Cry 1, 2 and 3 at any aspect ratio without stretching, from 4:3 to 48:9. One install covers all three games and the launcher.

- Gameplay: narrower screens show more above and below, wider screens show more at the sides.
- Menus and 4:3 movies fill the screen height; 16:9 movies keep their original shape.
- Cutscene black bars are removed.
- Devil May Cry 2 keeps its HUD inside the 16:9 area on very wide screens.
- The launcher stays 16:9 in the middle of the screen.

## Install

Extract `DMCHD_ARFix.asi`, `DMCHD_ARFix.ini`, and `dinput8.dll` into the game folder, beside `dmcLauncher.exe`.

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dinput8=n,b" %command%
```

## Custom Aspect Ratio

Edit `DMCHD_ARFix.ini`:

```ini
[Resolution]
Width = 0
Height = 0
```

`0` uses your screen size (default). Any other size is forced. After connecting or disconnecting a TV, restart the game.

## Settings

Every part of the fix can be turned off in `[Features]` of `DMCHD_ARFix.ini` (`true` or `false`):

| Setting | What it does |
| --- | --- |
| `WidenView` | Shows more of the 3D view instead of stretching it |
| `FitMovies` | Keeps movies in their original shape |
| `RemoveLetterbox` | Removes the black bars in cutscenes |
| `FillMenus` | Lets 4:3 menus and movies fill the screen on screens narrower than 16:9 |
| `FixScreenEffects` | Keeps full-screen effects in Devil May Cry 1 covering the whole screen |
| `CenterLauncher` | Keeps the launcher 16:9 in the middle of the screen |
| `Dmc2HudCenter` | Keeps the Devil May Cry 2 HUD inside the 16:9 area on very wide screens |

If a game update breaks one part, turn only that part off.
