# Virtua Fighter 5 R.E.V.O. World Stage-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Virtua Fighter 5 R.E.V.O. World Stage at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Virtua%20Fighter%205%20R.E.V.O.%20World%20Stage/demo.jpg)

Runs the game at any aspect ratio without the side art and black bars in fights. Narrower screens show more above and below, wider screens show more of the stage at the sides. Menus and the battle HUD stay 16:9 in the middle.

## Install

Extract `VFREVO_ARFix.asi`, `VFREVO_ARFix.ini`, and `dinput8.dll` into `runtime\media` (beside `VFREVO.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="dinput8=n,b" %command%
```

## Settings

Edit `VFREVO_ARFix.ini`:

```ini
[Resolution]
Width = 1280
Height = 800

[HUD]
Top = 0
```

`Width` and `Height` set the game resolution and aspect ratio (default 1280x800, 16:10). Your screen size gives borderless full screen. Set both to `0` to use the in-game resolution instead. While they are set, the in-game display settings are ignored.
`Top = 1` moves the battle HUD to the top edge on screens narrower than 16:9. This moves the whole HUD, not only the life bars. `0` keeps it in the middle 16:9 area.

Restart the game after changing the INI.

## Known issues

- The anti-cheat launch option (`start_protected_game.exe`) is untested. Use it with the mod at your own risk.
