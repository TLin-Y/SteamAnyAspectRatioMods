# CHAINED ECHOES-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Chained Echoes at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Chained%20Echoes/demo.jpg)

The game fills the whole screen with no black bars, from 4:3 up to ultrawide and triple-monitor setups. 4:3 and 16:10 screens see more above and below, wider screens see more at the sides, at the normal pixel size. The battle HUD and the dialogue boxes sit at the top and bottom of 4:3 and 16:10 screens, and on ultrawide they stay in the middle.

The mod works with the Windows version, the native Linux version (tested on the Steam Deck and the Retroid Pocket Nova) and the native macOS version on Macs with Apple silicon. To play the Windows version on a Mac instead, in macOS Steam with NotProton: Properties > Compatibility > pick a CrossOver version. Windows Steam in CrossOver or CrossOver Preview already runs the Windows version. CrossOver Preview (CrossArch, not Wine) needs no Wine DLL override; with NotProton or a CrossOver bottle, the AnyAspectRatio desktop app sets it on Apply.

## 1. Install

Extract the ZIP into the game folder, beside `Chained Echoes.exe` (Windows version), `Chained_Echoes.x86_64` (native Linux version) or `ChainedEchoes.app` (native macOS version).

Native Linux or macOS version: set the Steam launch option to `/bin/bash -c '[ -f "$0" ] && exec bash "$0" "$@"; exec "$@"' "<game folder>/aar_run.sh" %command%`. The AnyAspectRatio plugin or desktop app sets it on Apply.

## 2. SteamOS / Proton / Winlator

On the Steam Deck and other Linux PCs, Steam installs the native Linux version. Use the launch option from step 1.

To use the Windows version instead, open Properties > Compatibility and select a Proton version first, so Steam installs it.

Launch option for the Windows version: `WINEDLLOVERRIDES="winhttp=n,b" %command%`

For Winlator / Wine, add the environment variable `WINEDLLOVERRIDES` with the value `winhttp=n,b`.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `ChainedEchoes_ARFix.ini`.

- `0` (default): your screen size, in full screen.
- `1`: the screen mode picked in the game under Options. Its full screen modes fill your screen too.
- Any other size, for example `1280` and `800`: that size is forced, in a window.

After connecting or disconnecting a TV, restart the game.

With `0` or a forced size, the screen mode in the game's options has no effect. On a MacBook with a camera notch, the native version fills the screen below the notch. The Windows version on a Mac ignores these values and always uses the screen mode picked in the game.

## 4. Settings (ChainedEchoes_ARFix.ini)

You can change these while the game runs.

- MaxRatio: how far out the battle HUD, quest box and notices sit on wide screens. 16:9 (default) = in the middle, 21:9 = wider, 0 = at the edges of any screen.

## 5. Good to know

- Rooms that are smaller than your screen keep black sides, so you do not see the next room.
- Menus, the map, the title screen and the end credits stay in the middle on ultrawide.
- On 32:9 and wider, some painted skies end before the edge of the screen, mostly in story scenes.

The bundled winhttp.dll is from Ultimate ASI Loader. Its MIT license is included in the ZIP and in the repository root.
