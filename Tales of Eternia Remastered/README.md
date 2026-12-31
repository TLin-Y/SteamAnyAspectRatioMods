# Tales-of-Eternia-Remastered-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Tales of Eternia Remastered at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Tales%20of%20Eternia%20Remastered/demo.jpg)

Runs the game at any resolution and aspect ratio. Towns, dungeons and the world map show more of the scene instead of black bars.

Some maps are only one screen of art, so they keep black edges where the map ends. On screens taller than 16:9 the battle background fills the screen and the battle HUD moves to the screen edges. On screens wider than 16:9 battles keep their 16:9 background: each battle stage is drawn by its own original PS1 code (about 930 places), so it cannot be widened reliably.

## Install

Extract `TOERemaster_ARFix.asi`, `TOERemaster_ARFix.ini`, and `winhttp.dll` into the game folder (beside `Tales of Eternia Remastered.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winhttp=n,b" %command%
```

## Settings

Edit `TOERemaster_ARFix.ini`:

```ini
[Resolution]
Width = 0
Height = 0

[Display]
Borderless = true

[Field]
Extend = true

[WorldMap]
Extend = true

[Battle]
FillBackground = true

[HUD]
Edges = true

[Intro]
Skip = true
```

- `Width`, `Height`: screen resolution. `0` = your screen size (default), any other size is forced. The in-game resolution setting is ignored. After connecting or disconnecting a TV, restart the game.
- `Borderless`: borderless full screen; `false` = a normal window
- `[Field] Extend`: show more of towns and dungeons
- `[WorldMap] Extend`: show more of the world map
- `FillBackground`: in battle on screens taller than 16:9, stretch the battle background to fill the screen
- `Edges`: in battle on screens taller than 16:9, move the party status and enemy names to the screen edges
- `Skip`: skip the logos, the autosave notice and the opening movie, and go straight to the title menu

Resolution changes apply while the game is running.
