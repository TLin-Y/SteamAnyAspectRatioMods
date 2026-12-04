# Rayman-Legends-Retold-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Rayman Legends Retold at 4:3, 16:10 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Rayman%20Legends%20Retold/demo.jpg)

Runs the game at any aspect ratio without black bars or stretching, with an optional field-of-view setting. Narrower screens keep the 16:9 side view and show more above and below; wider screens show more at the sides. The aspect ratio follows the game window.

## Install

Extract `RaymanLegendsRetold_ARFix.asi`, `RaymanLegendsRetold_ARFix.ini`, and `dinput8.dll` into the game folder (beside `RaymanLegendsRetold_steam.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dinput8=n,b" %command%
```

## Settings

Edit `RaymanLegendsRetold_ARFix.ini` (changes apply while the game runs):

```ini
[FOV]
Percent = 100
```

`Percent` scales the field of view (100 = the game's view).

Story cutscenes are pre-rendered 16:9 videos and keep their black bars.
