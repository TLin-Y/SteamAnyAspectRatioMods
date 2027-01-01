# DMC-DEVIL-MAY-CRY-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![DmC Devil May Cry at 4:3, 16:10 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/DmC%20Devil%20May%20Cry/demo.jpg)

## 1. Install

Extract the ZIP into `Binaries\Win32` in the game folder, beside `DMC-DevilMayCry.exe`.

## 2. Optional: SteamOS / Proton / Winlator / macOS

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

## 3. Custom Aspect Ratio

Set the game's display mode to **Windowed** (required). In fullscreen the game does not start with this fix.

Edit `Width` and `Height` in `[Resolution]` in `DMC-DevilMayCry_ARFix.ini`.

- `0` (default): your screen size.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

The game fills the whole screen with no black bars. The HUD and menus stay 16:9
in the middle of the screen. Movies play in 16:9.

`Borderless = true` removes the window frame in windowed mode.
`FOV` in `[Camera]` changes the field of view (default 1.0).
