# METAL-GEAR-SOLID-PEACE-WALKER-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![METAL GEAR SOLID Peace Walker at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/METAL%20GEAR%20SOLID%20Peace%20Walker/demo.jpg)

For METAL GEAR SOLID: Peace Walker, Master Collection Version on Steam. The game fills the whole screen with no black bars, from 4:3 up to ultrawide and triple-monitor setups. On screens narrower than 16:9 the HUD moves to the screen edges. On ultrawide screens it stays in a centred 16:9 block. Movies and comic cutscenes keep their 16:9 picture.

## 1. Install

Extract the ZIP into the `mgspw` folder of the game, beside `METAL GEAR SOLID PEACE WALKER.exe`.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="winmm=n,b" %command%`

For Winlator / Wine, add the environment variable `WINEDLLOVERRIDES` with the value `winmm=n,b`.

## 3. Custom Aspect Ratio

The picture takes the shape of your screen or window by default. For another shape, edit `Width` and `Height` in `[Resolution]` in `MGSPW_ARFix.ini`, for example 1280 and 960 for 4:3. `0` means automatic.

The sharpness comes from the resolution in the game's launcher. Pick a higher one on a large screen. On a handheld, a lower one makes the game run smoother.

## 4. Settings (MGSPW_ARFix.ini)

Restart the game after a change.

- FOV: field of view, 0.5 to 2.0. Default 1.0.
- Skip: `true` skips the logos and opens the title screen.
- Enabled in `[HUD]`: `true` keeps the HUD, menus and movies in their right shape (default).
- Layout: HUD position. 0 = centred, 1 = screen edges, 2 = edges on 16:10 and 4:3, centred on ultrawide (default).
- MaxRatio: widest shape the HUD uses on ultrawide with `Layout = 1`. Default 21:9. `0` = real screen edges.

The game's own launcher stays 16:9.

## 5. With MGSPatriotFix

Works with [MGSPatriotFix](https://github.com/ShizCalev/MGSPatriotFix/releases) 0.2.6.

1. Install this mod, then extract MGSPatriotFix one folder above `mgspw`. Replace `winmm.dll`.
2. Run `MGSPatriotFix Config Tool.exe` once.

ARM64 (Retroid Pocket): MGSPatriotFix is untested and may crash.

The bundled winmm.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root.
