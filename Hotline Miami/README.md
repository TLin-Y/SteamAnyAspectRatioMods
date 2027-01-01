# HOTLINE-MIAMI-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

The mod works with the Windows version and the native Linux version. The native macOS version of Hotline Miami is 32-bit and no longer starts on current macOS, so on a Mac use the Windows version: on macOS Steam with NotProton, Properties > Compatibility > pick a CrossOver version. Windows Steam in CrossOver or CrossOver Preview already runs the Windows version. CrossOver Preview (CrossArch, not Wine) needs no Wine DLL override; with NotProton or a CrossOver bottle, the AnyAspectRatio desktop app sets it on Apply.

![Hotline Miami at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Hotline%20Miami/demo.jpg)

The game fills any screen shape with no black bars. Wider screens show more to the sides, 16:10 and 4:3 show more above and below, at the normal pixel size. The crosshair reaches the whole screen. On 4:3 and 16:10 the HUD and dialogue move to the screen edges; on wider screens they stay in the middle 16:9 area. Menus keep their 16:9 layout.

## 1. Install

Extract the ZIP into the game folder: beside `HotlineGL.exe` (Windows version) or `hotline_launcher` (native Linux version).

## 2. Launch option

- Windows version on SteamOS / Proton / Winlator: `WINEDLLOVERRIDES="dinput8=n,b" %command% -skip`
  `-skip` starts the game without the launcher window. On Windows, the launch option `-skip` does the same. On Winlator, add the environment variable `WINEDLLOVERRIDES` with value `dinput8=n,b`.
- Native Linux version: `/bin/bash -c '[ -f "$0" ] && exec bash "$0" "$@"; exec "$@"' "<game folder>/aar_run.sh" %command%`
  with `<game folder>` replaced by the full path of the folder from step 1. If you remove the mod files, the game still starts, without the mod.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `HotlineMiami_ARFix.ini`. This works for the Windows and the native Linux version.

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution and window mode picked in the game launcher.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

Except with `1`, the resolution and "Windowed" box in the game launcher are ignored. If you open the launcher, keep "Updated" selected (the "Original" version is not changed by the mod).

## 4. Field of View

`FOV` in `[View]` shows more of the world: `1.5` = 50% more, `1.0` = the normal zoom (range 1.0 to 3.0). Changes apply while playing.

Areas outside the level stay black. The pause screen shows the game picture in a 16:9 box.

## 5. Scanlines

Set `Scanlines = false` in `[View]` to turn off the scanline effect. Changes apply while playing.

## 6. HUD

`Layout` in `[HUD]`: `2` = screen edges on 4:3 and 16:10, centered 16:9 on wider screens (default), `1` = centered 16:9, `0` = screen edges. Changes apply while playing.
