# Mass Effect Legendary Edition-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Mass Effect Legendary Edition at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Mass%20Effect%20Legendary%20Edition/demo.jpg)

Removes the black bars from cutscenes and conversations in Mass Effect 1, 2 and 3, runs the games in a borderless window of any size, and skips the startup movie. Wide screens see more to the sides, tall screens see more above and below. The HUD stays in the middle 16:9 area on very wide screens.

## Install

Extract `MassEffectLE_ARFix.asi`, `MassEffectLE_ARFix.ini`, and `dxgi.dll` into each game folder you want to fix:

- `Mass Effect Legendary Edition\Game\ME1\Binaries\Win64` (beside `MassEffect1.exe`)
- `Mass Effect Legendary Edition\Game\ME2\Binaries\Win64` (beside `MassEffect2.exe`)
- `Mass Effect Legendary Edition\Game\ME3\Binaries\Win64` (beside `MassEffect3.exe`)
- `Mass Effect Legendary Edition\Game\Launcher` (beside `MassEffectLauncher.exe`), optional: skips the launcher's intro movie and can start a game directly

Start the games from the Legendary Edition launcher as usual.

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dxgi=n,b" %command%
```

## Custom Aspect Ratio

Edit `MassEffectLE_ARFix.ini` in the game folder and restart the game:

```ini
[Resolution]
Width = 0
Height = 0
```

`0` uses your screen size (default). Any other size is forced, for example `1280` x `960` for 4:3 or `2560` x `480` for 48:9. After connecting or disconnecting a TV, restart the game. A size larger than the screen is scaled down to fit.

## Settings

```ini
[AspectRatio]
Enabled = true

[View]
FOV = 1.0
AimFOV = 1.0
CutsceneFOV = 1.0

[Intro]
Skip = true

[HUD]
Layout = 2
Aspect = 16:9

[Launcher]
AutoStart = 0
```

- `Enabled`: removes the cutscene bars. Set it to `false` for the original bars.
- `FOV`: multiplies the field of view while walking and in combat (0.5 to 2.0). Changes apply while the game runs.
- `AimFOV`: field of view while aiming with the right mouse button or left trigger (0.5 to 2.0). `1.0` keeps the game's own weapon zoom, so a wider `FOV` does not make aiming fish-eyed. Changes apply while the game runs.
- `CutsceneFOV`: field of view in cutscenes and conversations (0.5 to 2.0). Above `1.0` shows more around the characters on wide screens. Changes apply while the game runs.
- `Skip`: skips the startup movie of the games, and the launcher's intro movie when the mod is in the launcher folder.
- `Layout`: HUD and menu position. Restart the game after changing it.
  - `2`: screen edges up to the `Aspect` shape, centered in that shape on wider screens
  - `1`: always centered in the `Aspect` shape
  - `0`: screen edges
- `Aspect`: widest HUD shape, for example `16:9`, `21:9` or `2.4`. Restart the game after changing it.
- `AutoStart`: in the launcher folder, `1`, `2` or `3` starts Mass Effect 1, 2 or 3 directly without the launcher screens, and the launcher closes when the game quits. `0` shows the launcher as usual. The launcher itself is still needed: the EA app only lets the games start through it.

## Cutscene bars

Cutscenes and conversations fill the whole screen instead of a 16:9 box. Top: without the mod. Bottom: with the mod.

![Mass Effect 3 cutscene at 48:9, without and with the mod](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Mass%20Effect%20Legendary%20Edition/letterboxDemo.jpg)

## Field of view

Each pair shows `1.0` and then `1.4`: `FOV` while walking, `AimFOV` while aiming, and `CutsceneFOV` in a cutscene.

![Mass Effect field of view settings at 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Mass%20Effect%20Legendary%20Edition/fovDemo.jpg)

## HUD fix

On very wide screens the games put the HUD at the far screen edges and blow pop-up windows up past the top and bottom of the screen. With `Layout = 2` the HUD stays in the middle `Aspect` area (16:9 by default) and pop-ups keep their normal size. Rows 1 and 3: without the mod, problems circled in red. Rows 2 and 4: with the mod.

![Mass Effect HUD and pop-up at 48:9, without and with the mod](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Mass%20Effect%20Legendary%20Edition/hudDialogBug.jpg)

## Anti-aliasing fix

On screens wider than 4096 pixels the games' own anti-aliasing draws ghost outlines of the right side of the picture over the left side, in gameplay and cutscenes. The mod fixes this, so anti-aliasing can stay on. Top: without the mod, ghosts circled in red. Bottom: with the mod.

![Mass Effect anti-aliasing ghosting at 48:9, without and with the mod](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Mass%20Effect%20Legendary%20Edition/stockBug.jpg)

## Known issues

- At very wide sizes the opening text crawl of each game is too large; the games do this without the mod too.
- The Genesis comics show the neighbouring pages at the sides on wide screens.
