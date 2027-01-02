# NEVA-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Neva at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Neva/demo.jpg)

The game fills the whole screen with no black bars, from 4:3 up to ultrawide and triple-monitor setups. 4:3 and 16:10 screens see more above and below, wider screens see more at the sides. The health flowers and the tutorial texts sit at the bottom and top of 4:3 and 16:10 screens, and menus stay in the middle.

The mod works with the Windows version and with the native macOS version on Macs with Apple silicon. To play the Windows version on a Mac instead, in macOS Steam with NotProton: Properties > Compatibility > pick a CrossOver version. Windows Steam in CrossOver or CrossOver Preview already runs the Windows version. CrossOver Preview (CrossArch, not Wine) needs no Wine DLL override. With NotProton or a CrossOver bottle, the AnyAspectRatio desktop app sets it on Apply.

## 1. Install

Extract the ZIP into the game folder, beside `Neva.exe` (Windows version) or `Neva.app` (native macOS version).

Native macOS version: set the Steam launch option to `/bin/bash -c '[ -f "$0" ] && exec bash "$0" "$@"; exec "$@"' "<game folder>/aar_run.sh" %command%`. The AnyAspectRatio desktop app sets it on Apply.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="winhttp=n,b" %command%`

For Winlator / Wine, add the environment variable `WINEDLLOVERRIDES` with the value `winhttp=n,b`.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `Neva_ARFix.ini`.

- `0` (default): your screen size, in a borderless window (native macOS version: in full screen).
- `1`: the resolution picked in the game. Full screen then takes the shape of your screen.
- Any other size, for example `1280` and `800`: that size is forced. The native macOS version shows it in a window.

After connecting or disconnecting a TV, restart the game.

With `0` or a forced size, the full screen and resolution settings in the game have no effect. On a MacBook with a camera notch, the native version fills the screen below the notch. The Windows version on a Mac ignores the values, choose the resolution in the game.

## 4. Settings (Neva_ARFix.ini)

You can change these while the game runs, except Skip.

- FOV: field of view (1.0 = default, 0.5 to 2.0).
- MaxRatio: the widest picture, for example `21:9` or `32:9`, with black sides beyond it. 0 (default) fills any screen.
- Skip: skips the startup logos (default true).

## 5. Good to know

- Movies keep their 16:9 picture, and the title screen stops at 21:9.
- On 32:9 and wider, the painted scenery ends before the edge of the screen in a few places, mostly at the start and end of a level. Set MaxRatio to `21:9` if you prefer black sides there.

The bundled winhttp.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root.
