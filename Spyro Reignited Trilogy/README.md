# Spyro Reignited Trilogy-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Spyro Reignited Trilogy at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Spyro%20Reignited%20Trilogy/demo.jpg)

Runs all three games at any aspect ratio without black bars. Narrower screens show more above and below; wider screens show more at the sides. The HUD stays in place and story videos keep their shape with black around them.

## Install

Extract `Spyro_ARFix.asi`, `Spyro_ARFix.ini`, and `winhttp.dll` into `Falcon\Binaries\Win64` in the game folder, beside `Spyro-Win64-Shipping.exe`.

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winhttp=n,b" %command%
```

## Settings

Edit `Spyro_ARFix.ini` and restart the game:

```ini
[Resolution]
Width = 0
Height = 0

[FOV]
Multiplier = 1.0

[HUD]
Layout = 2

[Intro]
Skip = 1
```

- `Width`, `Height`: screen resolution. `0` = use the in-game setting
- `Multiplier`: camera field of view, 0.5 to 2.0. Above 1.0 shows more of the world
- `Layout`: HUD position
  - `2`: screen edges on 4:3 and 16:10, centered 16:9 on wider screens
  - `1`: centered 16:9
  - `0`: screen edges
- `Skip`: `1` = skip the startup logos
