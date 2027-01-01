# BAYONETTA-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Bayonetta at 4:3, 16:10 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Bayonetta/demo.jpg)

## 1. Install

Extract the ZIP into the game folder, beside `Bayonetta.exe`, the `aspect unlock` registry files are not needed.

## 2. SteamOS / Winlator

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

## 3. Custom Aspect Ratio

The game fills your screen with no black bars. Menus and movies keep their 16:9 shape
in the middle of the screen. The battle HUD moves to the screen edges, see section 6.

You do not need to change anything. For another size, edit `Width` and `Height` in
`[Resolution]` in `Bayonetta_ARFix.ini`:

- `0` (default): your screen size, handheld or on a TV. The resolution in the game options has no effect.
- `1`: the resolution picked in the game options. Use this to play in a small window.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

If a forced size has a different shape than your screen (for example 32:9 on a
16:10 Steam Deck), set **Display Mode** to **Windowed** in the game's Display
Settings. Fullscreen is switched to a borderless window automatically.

## 4. FOV

The view keeps the 16:9 horizontal FOV on any screen: wider screens show more at the
sides, taller ones (16:10, 4:3) show more above and below. To change it, edit
`Multiplier` in `[FOV]` in `Bayonetta_ARFix.ini` (`1.1` = 110%, `0.9` = 90%, range
0.5 to 2.0).

## 5. Cutscenes

`60fps = true` in `[Cutscenes]` (default) runs cutscenes at 60 fps instead of 30. Set it to
`false` if your device cannot hold 60 fps. Video files keep their own speed.

## 6. Battle HUD

The life and magic gauge, the verse and halo counter, the combo points and the quick
items. Edit `[HUD]` in `Bayonetta_ARFix.ini`:

- `Edges = true` (default): on 16:10 and 4:3 screens the HUD sits at the top and bottom edges. `false` keeps it in the middle 16:9 area.
- `MaxRatio`: how wide the HUD is on ultrawide screens. `16:9` (default) keeps it in the middle, `21:9` is wider, `0` puts it at the screen edges.

Restart the game after a change.
