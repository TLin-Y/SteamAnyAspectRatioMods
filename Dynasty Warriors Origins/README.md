# Dynasty Warriors: Origins - Any Aspect Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

## 1. Install

Extract the ZIP into the game folder, next to the game executable.

## 2. Choose your resolution

Edit `Width` and `Height` in `DWOriginsFix.ini`.

- `0` (default): your screen size.
- `1`: the game's own resolution list is not changed.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

`TargetWidth` and `TargetHeight` are the built-in game resolution to replace, not the output resolution. Leave the default `3840x2160`.

![4:3 gameplay demonstration](demo1.jpg)

![Ultrawide gameplay demonstration](demo2-ultrawide.jpg)

In the game's graphics options, keep the aspect ratio at **16:9** on every screen, also on 21:9 and wider ones, and select the top resolution entry (the replaced `3840x2160`). It now shows your custom resolution. The game's own 21:9 mode draws the picture off-center on very wide screens such as 48:9.

## 3. Field of view

`FOVScale` in the `[FOV]` section of `DWOriginsFix.ini`:

- `0` (default): automatic. On screens narrower than 16:9 (16:10, 4:3), the field of view is widened so you see as much to the sides as at 16:9. 16:9 and wider screens are unchanged.
- `0.5` to `2.0`: multiply the game's field of view by this value, for example `1.2` for 20% wider.
- Any other value turns the FOV change off.

Only the main 3D camera is changed; the HUD keeps its layout.

## 4. Steam Deck launch option

In the game's **Properties > General > Launch Options**, enter:

```text
WINEDLLOVERRIDES="dinput8=n,b" %command%
```

Windows does not need a launch option.
