# Absolum-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

Gameplay fills any screen shape with no black bars. Wider screens show more to the sides; 16:10 and 4:3 show more above and below. The HUD, dialogue and menus stay in a centred 16:9 area, and name tags and prompts stay above their characters. Title, menus and movies look like the normal game.

## Demo

![Absolum at 4:3, 16:10 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Absolum/demo.jpg)

## Install

1. If you used an older version or Lyall's AbsolumFix, remove `AbsolumFix.asi` and `AbsolumFix.ini` from the game folder. `winhttp.dll` is replaced by this mod.
2. Extract the archive into the folder containing `Absolum.exe` (on Steam, `Absolum\x64.steam`).
3. On SteamOS / Proton, set the Steam launch option to:
   `WINEDLLOVERRIDES="winhttp=n,b" %command%`
4. On Winlator, add the environment variable `WINEDLLOVERRIDES` with value `winhttp=n,b`.
5. In the game options, set the display to Fullscreen. Fullscreen uses the shape of your screen. In windowed mode, resize the window to any shape.

## Options

Edit `Absolum_ARFix.ini`:

```ini
[AspectRatio]
Enabled = true

[View]
KeepWidth = true

[HUD]
HideParked = true
```

- `KeepWidth = true`: on 16:10 and 4:3 you see the same width as on 16:9, plus more above and below. `false` keeps the height and shows less on the sides.
- `HideParked = true`: on 16:10 and 4:3, hides HUD panels the game keeps just outside the 16:9 area.

Thanks to Lyall's [AbsolumFix](https://codeberg.org/Lyall/AbsolumFix), the first fix for this game.
