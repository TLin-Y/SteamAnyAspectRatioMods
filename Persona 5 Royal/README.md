# PERSONA-5-ROYAL-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Persona 5 Royal at 4:3 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Persona%205%20Royal/demo.jpg)

## 1. Install

Extract the ZIP into the game folder, beside `P5R.exe`.

## 2. Optional: SteamOS / Proton / Winlator / macOS

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

macOS (CrossOver): set the bottle's graphics to **DXMT**. DXVK also runs the
full fix but stutters. With D3DMetal the 3D fix works, but menus, text boxes and
movies stay stretched.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `P5R_ARFix.ini`.

- `0` (default): your screen size. Play in full screen or borderless, the mod does not change the window.
- `1`: the resolution picked in the game's Config menu.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

The 3D scene fills the whole screen: taller screens (16:10, 4:3) show more above
and below, wider ones (21:9, 32:9) show more to the sides. Menus, text boxes,
portraits and the HUD keep their original 16:9 shape, so nothing is stretched.
Set `VerticalAlign` in `[Interface]` to `Top`, `Center` (default) or `Bottom` to
move them. Menu backgrounds, screen tints, fades, transitions and the battle
results screen cover the whole screen. Movies keep their 16:9 shape, centred
with black bars.

The black event bars are hidden; set `EventBars = 1` to keep them. `FOV` in
`[Camera]` scales the field of view (default 1.0, lower zooms in).

## 4. Text Size

`TextScale` in `[Interface]` sets the game text size (default 1.0, the original
size; range 0.5 to 2.0). On handheld screens 1.3 is easier to read. Text drawn as
images (button hints, menu titles) keeps its size.

With larger text, the big white arrow at the right of the dialogue box can cover
the end of long lines. Set `HideNextArrow = true` to hide it (default `false`).

No SteamOS "Stretch" scaling is needed any more (it was required by v1.0.0).
