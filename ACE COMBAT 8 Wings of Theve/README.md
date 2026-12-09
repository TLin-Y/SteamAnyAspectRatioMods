# ACE COMBAT 8-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![ACE COMBAT 8 at 4:3 (FOV 1.0 and 2.0), 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/ACE%20COMBAT%208%20Wings%20of%20Theve/demo.jpg)

Removes the black bars in missions and cutscenes at any aspect ratio. Screens narrower than 16:9 (16:10, 4:3) keep the full 16:9 side view and show more above and below; wider screens see more to the sides. It also keeps the HUD unstretched, lets you widen the HUD on wide screens, and adds an adjustable FOV and any resolution. The title screen and menus keep the game's own frame.

## Offline only

The mod starts the game without Easy Anti-Cheat, so play the campaign offline only. Never play ACE COMBAT ONLINE with any mods installed, not only this one. Remove the mod before playing online.

## Install

1. Extract `dinput8.dll`, `AceCombat8_ARFix.asi`, `AceCombat8_ARFix.ini`, and `AC8_Launcher.exe` into `Game\Binaries\Win64` (beside `AceCombat8.exe`).
2. In the game folder, rename `start_protected_game.exe` to `start_protected_game-old.exe`.
3. Copy `AC8_Launcher.exe` into the game folder and rename the copy to `start_protected_game.exe`.

To remove the mod, delete the new `start_protected_game.exe`, rename `start_protected_game-old.exe` back to `start_protected_game.exe`, and delete the files from step 1.

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dinput8=n,b" %command%
```

## Settings

Edit `AceCombat8_ARFix.ini`:

```ini
[Resolution]
Width = 0
Height = 0

[FOV]
Multiplier = 1.0

[HUD]
Fix = true
AspectRatio = 16:9
```

`Width` and `Height` set the game resolution and aspect ratio, for example `1280` and `800` (16:10). Your screen size gives borderless full screen. `0` (default) uses the in-game resolution.
`Multiplier` scales the camera field of view (0.5 to 2.0).
`Fix = true` keeps the HUD at its normal shape on every screen. `false` uses the game's own HUD.
`AspectRatio` sets how wide the in-flight HUD spreads, for example `16:9` (default), `21:9` or `32:9`. It never goes wider than your screen. Restart the mission after changing it or the resolution.

FOV and resolution changes apply while the game is running.
