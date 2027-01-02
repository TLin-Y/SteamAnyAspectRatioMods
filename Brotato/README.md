# Brotato-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

Aspect-ratio fix v1.0.1 for Brotato (game version 1.2.0.3). Runs fill any screen shape (16:10 Steam Deck, 21:9, 32:9, 4:3) without stretching.

## Demo

![Brotato aspect-ratio demo](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Brotato/1.jpg)

## What changes

- Waves and the end-of-run screen fill the screen. The camera, HUD and arena backdrop follow the screen size.
- The shop fills screens taller than 16:9 (16:10, 4:3). On wider screens it stays 16:9, because its layout does not grow past 1920 pixels wide.
- The title screen and the character, weapon and difficulty selection screens keep their 16:9 layout with black bars.

## Install

1. Extract `Brotato-v1.0.1.zip` into the game folder containing `Brotato.exe` (Windows version) or `Brotato.x86_64` (native Linux version). For the native macOS version, see below.
2. No launch option is needed on SteamOS, Linux handhelds, Proton or Winlator: the game loads the fix itself through `override.cfg` (no DLL override).
3. In the game, turn on **Options > Video > Fullscreen**. In windowed mode the game keeps a 16:9 window, so the screen still shows bars.

### Native macOS version

1. In the game folder, right-click `Brotato.app` > **Show Package Contents**, and extract the ZIP into `Contents/MacOS`.
2. Set the Steam launch option to `/bin/bash -c '[ -f "$0" ] && exec bash "$0" "$@"; exec "$@"' "<game folder>/Brotato.app/Contents/MacOS/aar_run.sh" %command%`.

The AnyAspectRatio desktop app does both on Apply.

## Custom Aspect Ratio

There is no INI. The fix follows the game window: in fullscreen it matches your display; on a desktop, a resized window works too.

## Uninstall

Delete `override.cfg`, `AnyAspectRatio.gd` and `aar_run.sh` from the folder you extracted them into. On macOS, also clear the launch option.
