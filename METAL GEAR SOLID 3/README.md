# METAL-GEAR-SOLID-3-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![METAL GEAR SOLID 3 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/METAL%20GEAR%20SOLID%203/demo.jpg)

For METAL GEAR SOLID 3: Snake Eater, Master Collection Version on Steam. The game fills the whole screen with no black bars, from 4:3 up to ultrawide and triple-monitor setups. On screens narrower than 16:9 the HUD moves to the screen edges. On ultrawide screens it stays in a centred 16:9 block. Menus, codec calls and scopes fill the screen too. Pre-rendered movies keep their 16:9 picture.

## 1. Install

Extract the ZIP into the game folder, beside `METAL GEAR SOLID3.exe`.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="wininet=n,b" %command%`

For Winlator / Wine, add the environment variable `WINEDLLOVERRIDES` with the value `wininet=n,b`.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `MGS3_ARFix.ini`.

- `0` (default): your screen size, in a borderless window.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

## 4. Settings (MGS3_ARFix.ini)

Restart the game after a change.

- FOV: field of view, 0.5 to 2.0. Default 1.0.
- Skip: `true` skips the logos and opens the title screen.
- KeepGameSpeed: `true` keeps the normal game speed when your device cannot hold 60 pictures per second (default). `false` is the original, which goes into slow motion.
- 60fpsFix: `true` removes needless waits in the game's own code, so slower devices reach 60 fps and the CPU works less (default). `false` is the original.
- MotionBlur: `true` is the original (default). `false` removes the ghosting in play and in cutscenes, so the picture is sharper.
- AnisotropicFiltering: sharper ground and walls seen at an angle, 1 to 16. Default 16. `0` keeps the game's own setting.
- Layout: HUD position. 0 = centred, 1 = screen edges, 2 = edges on 16:10 and 4:3, centred on ultrawide (default).

The game's own launcher stays 16:9.

![METAL GEAR SOLID 3: what each setting does](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/METAL%20GEAR%20SOLID%203/mgs3.jpg)

## 5. With MGSHDFix

Works with [MGSHDFix](https://github.com/ShizCalev/MGSHDFix/releases) 5.0.4.

1. Install this mod, then MGSHDFix. Replace `wininet.dll`.
2. Run `plugins\MGSHDFix Config Tool.exe` once. Keep `Lock HUD & Movies to 16:9` off.
3. SteamOS: `WINEDLLOVERRIDES="wininet,winhttp=n,b" %command%`

ARM64 (Retroid Pocket): MGSHDFix is untested and may crash.

The bundled wininet.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root.

Thanks to ShizCalev and Lyall. Their open source [MGSHDFix](https://github.com/ShizCalev/MGSHDFix) helped me find several parts of the game code.
