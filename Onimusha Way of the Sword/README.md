# ONIMUSHA-WAY-OF-THE-SWORD-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Onimusha: Way of the Sword demo](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Onimusha%20Way%20of%20the%20Sword/demo.jpg)

Why?
- REFramework is incompatible with ARM64EC containers and can crash when its x86 instrumentation is dispatched. This mod removes the letterbox without relying on REFramework.

## 1. Install

Extract the ZIP into the game folder, beside `OnimushaWotS.exe`.

Updating from 1.1.2 or older: the loader is now `winhttp.dll`. The mod renames its old `dinput8.dll` to `dinput8.dll.old` the first time the game starts. REFramework's `dinput8.dll` is not touched.

REFramework can stay installed. When its Ultrawide fix is on, this mod leaves the aspect ratio and FOV to REFramework. Restart the game after you change that option.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="winhttp=n,b" %command%`

With REFramework: `WINEDLLOVERRIDES="winhttp,dinput8=n,b" %command%`

## 3. macOS

- macOS Steam with NotProton: Properties > Compatibility > pick a CrossOver version.
- Windows Steam in a CrossOver bottle: no Compatibility setting is needed.
- CrossOver Preview (CrossArch, not Wine): no Wine DLL override is needed.

With NotProton or a CrossOver bottle, the AnyAspectRatio desktop app sets the Wine DLL override on Apply.

## 4. Custom Aspect Ratio

Edit `Width` and `Height` in `[Window]` in `OnimushaWotS_ARFix.ini`.

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game. Set `Borderless = false` to keep window borders.

## 5. FOV

Set `FOVScale` in `[FOV]` (default 1.0, range 0 - 2.0) to widen or narrow the camera view.

The bundled winhttp.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root.
