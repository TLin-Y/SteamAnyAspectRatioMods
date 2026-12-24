# RAIN-WORLD-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Rain World at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Rain%20World/demo.jpg)

## 1. Install

Extract the ZIP into the game folder, beside `RainWorld.exe`. The mod works without Remix; you don't need to enable anything in the game.

## 2. SteamOS / Winlator / macOS

Launch option: `WINEDLLOVERRIDES="winmm=n,b;winhttp=n,b" %command%`

On Winlator, add the environment variable `WINEDLLOVERRIDES` with value `winmm=n,b;winhttp=n,b`.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `RainWorld_ARFix.ini`. The default is
1280x800 (16:10). The game runs in a borderless window of that size; use your screen
resolution to fill the screen. `0` uses your screen resolution. On macOS the window always
fills the whole screen.

The camera follows the slugcat smoothly and shows as much of the current room as the screen
allows: wider screens show more to the sides, taller screens (16:10, 4:3) more above and below.
Past the edges of the room the screen stays black. Menus, the HUD and the pause screen stay
in the middle on wide screens.

`Enabled = false` in `[AspectRatio]` turns the mod off.

## 4. FOV and FillRoom

`FOV` in `[View]` zooms out (`1.2`) or in (`0.8`), range 0.5 to 2.0.

`FillRoom` in `[View]` zooms in just enough in rooms that are smaller than the screen, so
there are no black borders. `auto` (default) does this only on screens taller than 16:9;
`true` always, `false` never.

`FillDarkRoom` in `[View]` does the same for rooms where most of the picture is solid rock:
it zooms in on the open part of the room (up to 2x) and keeps the camera there. Same
`auto` / `true` / `false` choices as `FillRoom`.

Press `F9` in the game to switch the automatic zoom off (full width at your `FOV`) and on
again, if a room looks wrong. `ToggleKey` in `[View]` picks another key, `None` turns it off.
On the Steam Deck, map a button to `F9` in the controller settings.

## 5. Camera

`RoomScroll = false` in `[Camera]` keeps the original camera that jumps from screen to
screen. `Type = Vanilla` uses a camera that only moves when the slugcat gets close to the
edge of the screen.

## 6. HUD and Intro

`Centered = false` in `[HUD]` puts the HUD at the edges of wide screens.

`TextScale` in `[HUD]` makes the in-game hints and dialog boxes bigger (1.0 to 2.0,
default 1.0). I use `TextScale = 2.0` on handhelds.

`Skip = true` in `[Intro]` (default) skips the logos and opens the main menu.

## Credits

[![SBCameraScroll](https://img.shields.io/badge/GitHub-SchuhBaum-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/SchuhBaum/SBCameraScroll)

The scrolling camera and the room pictures are SchuhBaum's SBCameraScroll (MIT license,
included as `LICENSE-SBCameraScroll.txt`). If you already use SBCameraScroll in Remix, my
mod leaves the camera to it.
