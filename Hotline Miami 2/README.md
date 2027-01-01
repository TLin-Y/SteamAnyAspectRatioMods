# HOTLINE-MIAMI-2-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Hotline Miami 2 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Hotline%20Miami%202/demo.jpg)

The mod works with the Windows version and the native Linux and macOS versions of the game.

The game fills any screen shape with no black bars. Wider screens show more to the sides, 16:10 and 4:3 show more above and below, at the normal pixel size. The crosshair reaches the whole screen. On 4:3 and 16:10 the HUD and dialogue sit at the screen edges; on wider screens they stay in the middle 16:9 area. Menus keep their 16:9 layout.

## 1. Install

Extract the ZIP into the game folder: beside `HotlineMiami2.exe` (Windows version), `HotlineMiami2` (native Linux version) or `HotlineMiami2.app` (native macOS version).

## 2. Launch option

- Windows version on SteamOS / Proton / macOS (CrossOver): `WINEDLLOVERRIDES="winmm=n,b" %command%`
  On Winlator, add the environment variable `WINEDLLOVERRIDES` with value `winmm=n,b`.
- Native Linux or macOS version: `/bin/bash -c '[ -f "$0" ] && exec bash "$0" "$@"; exec "$@"' "<game folder>/aar_run.sh" %command%`
  with `<game folder>` replaced by the full path of the folder from step 1. If you remove the mod files, the game still starts, without the mod.

## 3. Custom Aspect Ratio

Windows version: edit `Width` and `Height` in `[Resolution]` in `HotlineMiami2_ARFix.ini`.

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution and fullscreen setting of the game options.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game. Except with `1`, the resolution and fullscreen setting in the game options are ignored.

The native Linux and macOS versions use the game's own window or fullscreen size and ignore `[Resolution]`.

## 4. Field of View

`FOV` in `[View]` shows more of the world: `1.5` = 50% more, `1.0` = the normal zoom (range 1.0 to 3.0). Changes up to 2.0 apply while playing; higher values need a game restart.

Areas outside the level stay black. The pause screen shows the game picture in a 16:9 box.

## 5. HUD

`Layout` in `[HUD]`: `2` = screen edges on 4:3 and 16:10, centered 16:9 on wider screens (default), `1` = centered 16:9, `0` = screen edges. Changes apply while playing.
