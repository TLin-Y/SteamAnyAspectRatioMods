# Tales-of-Graces-f-Remastered-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Tales of Graces f Remastered at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Tales%20of%20Graces%20f%20Remastered/demo.jpg)

Runs the game at any resolution and aspect ratio. The field, towns, battles and cutscenes fill the screen and show more of the scene instead of black bars. Menus stay in a centred 16:9 box.

This is a minimum fix. Known issues:

- Some screen effects and tutorial highlights are still drawn for a 16:9 screen.
- Menus, item pop-ups and most of the field HUD stay in the 16:9 box.
- On ultrawide screens, distant scenery can appear or disappear at the sides while you walk. See [Scenery on ultrawide](#scenery-on-ultrawide-experimental).

Each of these effects is drawn by its own part of the original game code. Tracking all of them down would mean investigating that code piece by piece, and would make the fix much less stable, so I keep them as they are.

## Install

Extract `TOGFRemaster_ARFix.asi`, `TOGFRemaster_ARFix.ini`, and `winhttp.dll` into the game folder (beside `Tales of Graces f Remastered.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winhttp=n,b" %command%
```

## Settings

Edit `TOGFRemaster_ARFix.ini`:

```ini
[Resolution]
Width = 0
Height = 0

[Display]
Borderless = true

[HUD]
Edges = true

[Image]
DepthOfField = true
Bloom = true
ScreenLight = true
Outline = true

[Intro]
Skip = true

[Experimental]
KeepScenery = false
```

- `Width`, `Height`: screen resolution. `0` = your screen size (default), any other size is forced. The in-game resolution setting is ignored. After connecting or disconnecting a TV, restart the game.
- `Borderless`: borderless full screen; `false` = a normal window
- `Edges`: on screens taller than 16:9, move the battle party status, the battle results, the button hints and the field compass to the screen edges
- `Skip`: skip the logos and the opening movie and go straight to the title menu; `false` plays them

Resolution, `[HUD]` and `[Image]` changes apply while the game is running. The others need a restart.

## Picture settings

The game has no option for these effects. `true` is the game's own look, `false` turns the effect off. Pick what you like from the picture:

![Tales of Graces f Remastered picture settings](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Tales%20of%20Graces%20f%20Remastered/graphic.jpg)

- `DepthOfField`: `false` = no blur in the distance
- `Bloom`: `false` = no haze and more contrast, but a darker picture
- `ScreenLight`: `false` = less colour tint in the distance
- `Outline`: `false` = no dark lines around characters

## Scenery on ultrawide (experimental)

The maps still work the way they did on the Wii. To save memory and drawing time, each town and field is cut into sections, and the ground is divided into invisible zones. For every zone, the developers wrote a list by hand: "from here, show these sections". When you step into another zone, everything that is not on its list is hidden at once.

The lists were made for a 16:9 screen, where the hidden sections are out of view. An ultrawide screen shows more at the sides, so you can see a garden or a building vanish and leave empty sky.

`KeepScenery = true` keeps sections visible once the game has loaded them. It only works on screens wider than 16:9, and it is off by default because it changes what the developers chose to show:

- Scenery that should stay hidden may show up in the wrong place. I have only tested it in one town.
- Scenery the game has not loaded yet is still missing until you walk through a zone that uses it.

If something looks wrong, set it back to `false`.
