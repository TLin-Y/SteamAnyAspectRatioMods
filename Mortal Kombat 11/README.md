# Mortal Kombat 11-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Mortal Kombat 11 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Mortal%20Kombat%2011/demo.jpg)

Runs the game at any aspect ratio without black bars, from 4:3 to 48:9. Narrower screens keep the 16:9 side view and show more above and below; wider screens show more at the sides. The HUD uses the game's own wide-screen layout. Story cutscenes are 16:9 videos with cinematic bars built in, so they keep their bars.

## Install

Extract the ZIP into `Binaries\Retail` in the game folder, beside `MK11.exe`. Works with DirectX 11 and DirectX 12.

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dinput8=n,b" %command%
```

## Settings

Pick your screen resolution in the game (**Options > Graphics > Screen Resolution**), for example 1280 x 800 on the Steam Deck.
