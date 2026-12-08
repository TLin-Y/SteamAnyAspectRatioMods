# Mortal Kombat 1-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Mortal Kombat 1 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Mortal%20Kombat%201/demo.jpg)

Runs the game at any aspect ratio without black bars, from 4:3 to 48:9, with an adjustable FOV. Narrower screens keep the 16:9 side view and show more above and below; the life bars move to the top edge and the meters to the bottom edge. Wider screens show more of the stage at the sides (the game itself stops widening at 32:9); the meters stay under the life bars. Story cutscenes are 21:9 videos and keep their bars.

## Install

Extract `MK1_ARFix.asi`, `MK1_ARFix.ini`, and `winhttp.dll` into `MK12\Binaries\Win64` in the game folder (beside the `MK12.exe` there, not the one in the game folder root).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winhttp=n,b" %command%
```

## Settings

Pick your screen resolution in the game's display settings, for example 1280 x 800 on the Steam Deck.

Edit `MK1_ARFix.ini`:

```ini
[FOV]
Multiplier = 1.0

[HUD]
HUDFix = 1
```

`Multiplier` scales the camera field of view (0.5 to 2.0).
`HUDFix = 1` puts the life bars and meters at the top and bottom edges on screens narrower than 16:9, and keeps the meters under the life bars on wide screens. `0` keeps the game's own HUD layout.

FOV changes apply while the game is running; HUD changes from the next fight.
