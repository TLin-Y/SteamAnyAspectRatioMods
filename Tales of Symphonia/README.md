# TALES-OF-SYMPHONIA-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Tales of Symphonia at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Tales%20of%20Symphonia/demo.jpg)

## 1. Install

Extract the ZIP into the game folder, beside `TOS.exe`.

## 2. SteamOS / Winlator

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `TOS_ARFix.ini`. The default is
1280x800 (16:10). The game runs in a borderless window of that size; use your screen
resolution to fill the screen. `0` uses your screen resolution.

The game fills the screen, with no stretching and no black bar at the top. Menus and
movies keep their 16:9 shape in the middle of the screen. On ultrawide screens the title
screen has black bars at the sides, because its picture ends there.

The in-game **Resolution** and **Full Screen** options are ignored. The other options
(MSAA, voice language and so on) still work.

## 4. FOV

Wider screens show more at the sides, taller ones (16:10, 4:3) show more above and
below. To change it, edit `Multiplier` in `[FOV]` (`1.1` = 110%, `0.9` = 90%, range 0.5
to 2.0).

## 5. Battle HUD

`Layout` in `[HUD]`:

- `2` (default): the battle HUD sits at the screen edges on 16:10 and 4:3, and in the
  16:9 middle on wider screens.
- `0`: at the screen edges on every screen.
- `1`: always in the 16:9 middle.

## 6. Picture

The game has no setting for these effects. In `[Image]`:

- `SoftFilter = 0` (default): turns off the full-screen soft filter for a sharper
  picture. `1` brings it back.
- `Bloom = 1` (default): the game's own glow. `0` turns it off, which also makes the
  picture a little darker.

## 7. Intro

`Skip` in `[Intro]`: `1` (default) skips the logos and the opening movie and goes straight
to the title screen. `0` plays them.

## 8. Frame Rate

`FPS` in `[Frame Rate]`: `60` (default) plays at 60 fps, and the game still runs at its
normal speed. `30` is the original. Use `90`, `120` or more on faster screens.

## 9. Game Speed

Press **F9** to switch between normal speed and fast forward. `Fast` in `[Game Speed]`
sets the fast forward speed: `2` (default), `3` or `4`. The game always starts at normal
speed.

FOV, HUD, picture, frame rate and fast forward changes apply while the game is running.
The others need a restart.
