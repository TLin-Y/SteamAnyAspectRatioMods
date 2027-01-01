# Pentiment-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

Aspect-ratio fix v0.2.1 for Pentiment

## Demo

![Pentiment aspect-ratio demo 1](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Pentiment/1.jpg)

![Pentiment aspect-ratio demo 2](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Pentiment/2.jpg)

## Install

1. Extract `Pentiment-v0.2.1.zip` into the game folder containing `Pentiment.exe`.
2. On SteamOS / Proton, set the Steam launch option to:
   `WINEDLLOVERRIDES="winhttp=n,b" %command%`
3. On Winlator, add the environment variable `WINEDLLOVERRIDES` with value `winhttp=n,b`.

## Custom Aspect Ratio

Edit `Width` and `Height` in `Pentiment_ARFix.ini`.

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution and fullscreen setting of the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

```ini
[AspectRatio]
Enabled = true

[Resolution]
Width = 0
Height = 0
Borderless = true
```

Restart the game after editing the INI. Set `Enabled = false` to disable every hook.
