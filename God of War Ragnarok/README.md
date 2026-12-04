# God of War Ragnarok-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![God of War Ragnarok at 48:9, 4:3 and 1:1](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/God%20of%20War%20Ragnarok/demo.jpg)

Runs the game at any aspect ratio without black bars, from 1:1 to 48:9. Narrower screens keep the side view and show more above and below; wider screens show more at the sides. Includes an FOV multiplier.

## Install

Extract `GoWR_ARFix.asi`, `GoWR_ARFix.ini`, and `winhttp.dll` into the game folder (beside `GoWR.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winhttp=n,b" %command%
```

## Settings

Pick your screen resolution in the game and keep **Graphics & Camera > Aspect Ratio** on **Auto**, for example 1280 x 800 on the Steam Deck.

Edit `GoWR_ARFix.ini` and restart the game:

```ini
[FOV]
Multiplier = 1.0
```

`Multiplier` scales the camera field of view (0.5 to 2.0). `1.1` = 110%, `1.2` = 120%.
