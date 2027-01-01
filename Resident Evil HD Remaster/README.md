# RESIDENT-EVIL-HD-REMASTER-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Resident Evil HD Remaster at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Resident%20Evil%20HD%20Remaster/demo.jpg)

## 1. Install

Extract the ZIP into the game folder, beside `bhd.exe`.

## 2. Optional: SteamOS / Proton / Winlator / macOS

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `ResidentEvilHD_ARFix.ini`.
- `0` (default): your screen size, in a borderless window.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

This mod is for screens between 4:3 and 16:9, such as the Steam Deck (16:10).
The game fills the whole screen and shows more of each room from top to bottom.
Keep the in-game Display option on "Wide".

Each room is a pre-rendered 4:3 picture, and 16:9 already shows a cut of it.
There is nothing more to show at the sides, so wider screens keep the game in
16:9 in the middle of the screen.

`Borderless = true` removes the window frame.
`CenterUI = true` keeps menus and movies 16:9 in the middle of the screen, and
keeps the whole game 16:9 on screens wider than 16:9.
