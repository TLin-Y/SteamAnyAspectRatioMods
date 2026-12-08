# Mortal Kombat 11-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Mortal Kombat 11 at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Mortal%20Kombat%2011/demo.jpg)

Runs the game at any aspect ratio without black bars, from 4:3 to 48:9. Narrower screens keep the 16:9 side view and show more above and below; wider screens show more at the sides. Narrower screens put the life bars at the top edge and the meters at the bottom edge; on wide screens the meters stay under the life bars (optional, see Settings). Story cutscenes are 16:9 videos with cinematic bars built in, so they keep their bars.

## Install

Extract `MK11_ARFix.asi`, `MK11_ARFix.ini`, and `dinput8.dll` into `Binaries\Retail` in the game folder, beside `MK11.exe`. Works with DirectX 11 and DirectX 12.

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dinput8=n,b" %command%
```

## Settings

Pick your screen resolution in the game (**Options > Graphics > Screen Resolution**), for example 1280 x 800 on the Steam Deck.

Edit `MK11_ARFix.ini`:

```ini
[HUD]
HUDFix = 1
```

`HUDFix = 1` moves the life bars to the top edge and the meters to the bottom edge on screens narrower than 16:9, and keeps the meters under the life bars on screens wider than 16:9. `0` keeps the game's own HUD layout. Restart the game after changing it.

## Known issue

On screens narrower than 16:10 (for example 4:3), the names on the menu cards (such as Practice and Tutorial) are missing. 16:10 and wider screens are not affected.
