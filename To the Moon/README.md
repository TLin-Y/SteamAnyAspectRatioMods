# To the Moon-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![To the Moon at 4:3, 16:10 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/To%20the%20Moon/demo-serenityforge.jpg)

One install for the whole Steam game: To the Moon, its two minisodes, and the classic edition.

- To the Moon and the minisodes fill any screen shape with no black bars. Wider screens show more of the map to the sides; 16:10 and 4:3 show more above and below. The memory HUD moves to the screen bottom. Menus, dialogue and story pictures keep their 16:9 art.
- The classic edition loses its black side bars and shows more of the map to the sides, up to 48:9. Menus, dialogue and story pictures stay in the centre 4:3 area.

![To the Moon classic at 4:3, 16:10 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/To%20the%20Moon/demo.jpg)

## Install

Extract the ZIP into the game folder `steamapps\common\To the Moon`. It adds files to `To the Moon (SerenityForge)`, `Minisode_1 (SerenityForge)`, `Minisode_2 (SerenityForge)` and `To the Moon` (classic), and one `ToTheMoon_ARFix.ini` for all of them.

## SteamOS / Winlator

On SteamOS: Properties > Compatibility > select a Proton version. The mod needs the Windows version of the game.

Add the launch option:

```text
WINEDLLOVERRIDES="winmm=n,b;winhttp=n,b" %command%
```

On Winlator, add the environment variable `WINEDLLOVERRIDES` with value `winmm=n,b;winhttp=n,b`.

## Custom Aspect Ratio

Edit `Width` and `Height` in `ToTheMoon_ARFix.ini`.

- `0` (default): your screen size, in borderless full screen.
- `1`: the resolution picked in the game options.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

- To the Moon and the minisodes: set `Borderless = false` for a window.
- The classic edition uses the shape only. Fullscreen fills the screen. In windowed mode (Alt+Enter) the window opens at that shape, 480 pixels tall. `0` and `1` both use your screen's shape.

## Field of View

For To the Moon and the minisodes: `FOV` shows more of the world: `2.0` = twice as much, `1.0` = the normal game zoom. Range 1.0 to 2.0.

`HideShading = true` hides the 16:9 shading and dark bands at the screen edges. `ScreenEdge = true` puts the memory HUD at the real bottom of screens taller than 16:9.

```ini
[AspectRatio]
Enabled = true

[Resolution]
Width = 0
Height = 0
Borderless = true

[View]
FOV = 1.0
HideShading = true

[HUD]
ScreenEdge = true
```

## Known issues

- Small rooms are narrower than wide screens, so black space stays around them.
- The classic edition always draws 480 lines, so FOV does not apply to it.
