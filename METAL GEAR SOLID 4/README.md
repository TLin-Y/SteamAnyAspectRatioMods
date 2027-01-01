# METAL-GEAR-SOLID-4-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![METAL GEAR SOLID 4 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/METAL%20GEAR%20SOLID%204/demo.jpg)

For METAL GEAR SOLID 4: Guns of the Patriots, Master Collection Version on Steam. The game fills the whole screen with no black bars, from 4:3 up to ultrawide and triple-monitor setups. On screens narrower than 16:9 the HUD moves to the screen edges. On ultrawide screens it stays in a centred 16:9 block. Menus and pre-rendered movies keep their 16:9 picture.

## 1. Install

Extract the ZIP into the `MGS4` folder inside the game folder, beside `mgs4.exe`.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="winmm=n,b" %command%`

For Winlator / Wine, add the environment variable `WINEDLLOVERRIDES` with the value `winmm=n,b`.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `MGS4_ARFix.ini`.

- `0` (default): your screen size, in a borderless window.
- `1`: the window mode and size picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

## 4. Settings (MGS4_ARFix.ini)

Restart the game after a change.

- FOV: field of view, 0.5 to 2.0. Default 1.0.
- Skip: `true` skips the logos and the title screen and opens the main menu.
- ShadowResolution: sharper shadows, for example 4096 or 8192. 8192 needs a strong graphics card. Default 0 keeps the game's own setting.
- MotionBlur: `true` is the original (default). `false` removes the blur when the camera moves, so the picture is sharper.
- AnisotropicFiltering: sharper ground and walls seen at an angle, 1 to 16. Default 16. `0` keeps the game's own setting.
- Layout: HUD position. 0 = centred, 1 = screen edges, 2 = edges on 16:10 and 4:3, centred on ultrawide (default).

The game's own launcher stays 16:9.

![METAL GEAR SOLID 4: what each setting does](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/METAL%20GEAR%20SOLID%204/mgs4.jpg)

## 5. With MGSPatriotFix

Works with [MGSPatriotFix](https://github.com/ShizCalev/MGSPatriotFix/releases) 0.2.6.

1. Install this mod, then extract MGSPatriotFix one folder above `MGS4`. Replace `winmm.dll`.
2. Run `MGSPatriotFix Config Tool.exe` once.

ARM64 (Retroid Pocket): MGSPatriotFix is untested and may crash.

The bundled winmm.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root.
