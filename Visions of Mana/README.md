# Visions of Mana-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

Runs the game at any aspect ratio with a wider view on wide screens, no black bars in cutscenes, and cutscenes at your normal frame rate instead of 30 FPS.

## Install

Extract `VoM_ARFix.asi`, `VoM_ARFix.ini`, and `dxgi.dll` into `VisionsofMana\Binaries\Win64`
(beside `VisionsofMana-Win64-Shipping.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dxgi=n,b" %command%
```

Windows does not need a launch option.

## Settings

Edit `VoM_ARFix.ini` and restart the game:

```ini
[Resolution]
Width = 0
Height = 0

[FOV]
Multiplier = 1.0

[Framerate]
UncapCutscenes = true
```

`Width` and `Height` set the resolution and aspect ratio:

- `0` (default): your screen size, in borderless full screen.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

`Multiplier` scales the camera field of view (0.5 to 2.0), cutscenes included.
`UncapCutscenes = false` keeps the game's 30 FPS limit in cutscenes.

## Demo

![Visions of Mana at 16:10](VoM-1610.jpg)

![Visions of Mana ultrawide](VoM-ultrawide.jpg)
