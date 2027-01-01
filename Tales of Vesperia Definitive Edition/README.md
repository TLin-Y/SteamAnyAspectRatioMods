# TALES-OF-VESPERIA-DEFINITIVE-EDITION-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Tales of Vesperia: Definitive Edition at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Tales%20of%20Vesperia%20Definitive%20Edition/demo.jpg)

## 1. Install

Extract the ZIP into the game folder, beside `TOV_DE.exe`.

## 2. SteamOS / Winlator

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `TOV_DE_ARFix.ini`.

- `0` (default): your screen size, in a borderless window.
- `1`: the game's own settings.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

The game fills the screen with no black bars. Menus and movies keep their 16:9 shape
in the middle of the screen. Other graphics settings (VSync, LOD, shadows,
antialiasing) still work in **Configs > Graphics Settings**.

## 4. FOV

Wider screens show more at the sides, taller ones (16:10, 4:3) show more above and
below. To change it, edit `Multiplier` in `[FOV]` in `TOV_DE_ARFix.ini` (`1.1` = 110%,
`0.9` = 90%, range 0.5 to 2.0).

## 5. Battle HUD

`Layout` in `[HUD]` in `TOV_DE_ARFix.ini`:

- `2` (default): the battle HUD sits at the screen edges on 16:10 and 4:3, and in the
  16:9 middle on wider screens.
- `0`: at the screen edges on every screen.
- `1`: always in the 16:9 middle.

## 6. Picture

The game has no setting for its blur filters. In `[Image]` in `TOV_DE_ARFix.ini`:

- `SoftFilter = 0` (default): turns off the full-screen soft filter for a sharper
  picture. If edges look jagged, turn on antialiasing in **Configs > Graphics Settings**.
- `Bloom = 0` (default): turns off the bloom halo around lights.
- `1` brings back the game's own look.

![Tales of Vesperia: Definitive Edition picture settings](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Tales%20of%20Vesperia%20Definitive%20Edition/graphic.jpg)

## 7. Intro and voice

In `TOV_DE_ARFix.ini`:

- `Skip` in `[Intro]`: `1` (default) skips the logos and the opening movie and goes straight
  to the title screen. `0` plays them.
- `Voice` in `[Audio]`: `English` (default) or `Japanese` picks the voice language, so the game
  no longer asks at every start. `Ask` keeps the question.

## 8. Known issue

The blurred background of the main menu (opened with **Y**) is squeezed into the 16:9
middle on screens that are not 16:9. The menu itself is fine. I am still working on it.
