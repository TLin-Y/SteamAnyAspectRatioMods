# TALES-OF-ZESTIRIA-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Tales of Zestiria at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Tales%20of%20Zestiria/demo.jpg)

## 1. Install

Extract the ZIP into the game folder, beside `Tales of Zestiria.exe`.

## 2. SteamOS / Winlator

Launch option: `WINEDLLOVERRIDES="winmm=n,b" %command%`

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `TOZ_ARFix.ini`. The default is
1280x800 (16:10). The game runs in a borderless window of that size; use your screen
resolution to fill the screen. `0` uses your screen resolution.

The game fills the screen with no stretching. Menus and movies keep their 16:9
shape in the middle of the screen, and the mouse pointer matches them.

The in-game **Resolution** and **Fullscreen** options are ignored. The other graphics
options still work.

## 4. FOV

Wider screens show more at the sides, taller ones (16:10, 4:3) show more above and
below. To change it, edit `Multiplier` in `[FOV]` (`1.1` = 110%, `0.9` = 90%, range 0.5
to 2.0). This also works while the game is running.

## 5. Battle HUD

`Layout` in `[HUD]`:

- `2` (default): the battle HUD sits at the screen edges on 16:10 and 4:3, and in the
  16:9 middle on wider screens.
- `0`: at the screen edges on every screen.
- `1`: in the 16:9 middle on every screen.

This also works while the game is running. The paused battle menu and the map stay in the
16:9 middle.

## 6. Intro

`Skip` in `[Intro]`: `1` (default) skips the logos and the opening movie and goes straight
to the title screen. `0` plays them.

## 7. Voice Language

The game asks for the voice language at every start. `Voice` in `[Audio]` answers it for
you: `English` (default) or `Japanese`. `Ask` brings the question back.
