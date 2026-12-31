# Castlevania Belmont's Curse-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Castlevania Belmont's Curse at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Castlevania%20Belmont%27s%20Curse/demo.jpg)

Runs the game at any aspect ratio without black bars.
4:3 and 16:10 show the full width of the picture plus more above and below. Ultrawide shows more at the sides, with the HUD in the centre 16:9 area.

## Install

Extract `BelmontsCurse_ARFix.asi`, `BelmontsCurse_ARFix.ini`, and `winhttp.dll` into the game folder
(`Castlevania Belmont's Curse`), beside `Castlevania Belmont's Curse.exe`.

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winhttp=n,b" %command%
```

## Custom Aspect Ratio

Edit `Width` and `Height` in `BelmontsCurse_ARFix.ini`.
`0` uses your screen size (borderless fullscreen, the default). Any other size runs the game in a borderless window of that size.
After connecting or disconnecting a TV, restart the game.
The in-game resolution and window mode settings are overridden by the mod.

## Other settings

- `[FOV] Multiplier`: zooms the view out (1.0 to 2.0).
- `[HUD] CenterOnUltrawide`: `false` moves the HUD to the screen edges on ultrawide.
- `[CutsceneBars] Hide`: `false` keeps the black bars in cutscenes.
- `[Intro] Skip`: `false` shows the logos at startup.
- `[AspectRatio] Enabled`: `false` turns the mod off.

Settings can be changed while the game is running, except `Skip` and `Enabled`.

## Wider view

At 16:10 and 4:3 the game cuts off the sides of the picture. The mod shows the full width, plus more above and below. Left: without the mod. Right: with the mod; the red box is what the game shows without it.

![Gameplay at 16:10, without and with the mod](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Castlevania%20Belmont%27s%20Curse/viewDemo.jpg)

## Cutscene bars

Cutscenes fill the whole screen. Left: without the mod. Right: with the mod.

![Cutscene at 4:3, without and with the mod](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Castlevania%20Belmont%27s%20Curse/cutsceneDemo.jpg)

## Menu and map fix

At 4:3 the menu is cut off: the tabs, the button hints and part of the map are missing. The mod shows the whole page. Left: without the mod, problems circled in red. Right: with the mod.

![Map menu at 4:3, without and with the mod](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Castlevania%20Belmont%27s%20Curse/menuDemo.jpg)

## Known issues

- Movies stay 16:9.
- If you change the resolution while a menu is open, close and reopen the menu.
- On very wide or tall screens some areas show where the level art ends.
