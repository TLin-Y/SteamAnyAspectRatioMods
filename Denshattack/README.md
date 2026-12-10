# Denshattack!-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Denshattack! at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Denshattack/demo.jpg)

The game already draws any aspect ratio without black bars, but its resolution list only offers 16:9 sizes (on the Steam Deck the highest is 1280x720), so 16:10 and other shapes cannot be picked in-game. This mod sets any resolution you choose (default 1280x800 for the Steam Deck) and adds an adjustable FOV.

## Install

Extract `Denshattack_ARFix.asi`, `Denshattack_ARFix.ini`, and `winhttp.dll` into `Denshattack_Proto\Binaries\Win64` (beside `Denshattack_Proto-Win64-Shipping.exe`, not the `Denshattack_Proto.exe` in the game's main folder).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winhttp=n,b" %command%
```

## Settings

Edit `Denshattack_ARFix.ini`:

```ini
[Resolution]
Width = 1280
Height = 800

[FOV]
Multiplier = 1.0
```

`Width` and `Height` set the game resolution and aspect ratio (default 1280x800, 16:10). Your screen size gives borderless full screen. Set both to `0` to use the in-game resolution instead. While they are set, the in-game resolution setting is ignored.
`Multiplier` scales the camera field of view (0.5 to 2.0).

FOV and resolution changes apply while the game is running.
