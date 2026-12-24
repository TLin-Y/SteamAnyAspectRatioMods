# Hades-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

The mod works with the Windows version (DirectX, Vulkan, 32-bit) and with the native macOS version of the game. Windows version on macOS: with NotProton or a CrossOver bottle, the AnyAspectRatio desktop app sets the Wine DLL override on Apply; CrossOver Preview (CrossArch) needs none.

![Hades at 4:3, 16:10 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Hades/demo.jpg)

Runs the game at any aspect ratio without black bars or stretching. Wider screens show more at the sides; narrower screens (4:3, 16:10) show more above and below. Menus, dialogue and subtitles stay centred.

## Install

Extract the zip into the Hades game folder (the folder with `Content`, `x64`, `x64Vk` and `x86`). It places the files beside `x64/Hades.exe` (DirectX), `x64Vk/Hades.exe` (Vulkan, used on Steam Deck) and `x86/Hades.exe` (32-bit).

Native macOS version: the zip also places `aar_run.sh` and `aar_preload.dylib` in `x64Vk`. Set the Steam launch option to

```text
/bin/bash -c '[ -f "$0" ] && exec bash "$0" "$@"; exec "$@"' "<game folder>/x64Vk/aar_run.sh" %command%
```

with `<game folder>` replaced by the full path of the Hades folder. If you remove the mod files, the game still starts, without the mod. In full screen the game then uses the whole display, the area beside the camera notch included.

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winmm=n,b" %command%
```

## Settings

The game uses the resolution set in the game (Options > Display).

Edit `Hades_ARFix.ini` (in `x64`, `x64Vk` or `x86`, whichever you play; `x64Vk` on macOS) to choose the area the HUD is placed in:

```ini
[HUD]
Width = 0
Height = 0
```

`0` and `0` = automatic: a centred 16:9 area on screens narrower than 16:9, full screen up to 21:9, a centred 21:9 area on 32:9, and a centred 16:9 area on triple-monitor screens. Set e.g. `16` and `9` for the original layout.

### Camera zoom (experimental)

To zoom the camera in (useful on small handheld screens), raise `Zoom` in the same file, e.g. `1.3`. Back up your save folder (`Documents\Saved Games\Hades`) before trying it.

```ini
[Camera]
Zoom = 1.0
```

## Alternative

[Hephaistos](https://github.com/nbusseneau/hephaistos) by Nicolas Busseneau (MIT) is another complete fix that patches the game files; it must be run manually.
