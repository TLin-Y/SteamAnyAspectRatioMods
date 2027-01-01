# APOLLO-JUSTICE-ACE-ATTORNEY-TRILOGY-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Apollo Justice: Ace Attorney Trilogy at 16:10](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Apollo%20Justice%20Ace%20Attorney%20Trilogy/1610.jpg)

![Apollo Justice: Ace Attorney Trilogy at 4:3](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Apollo%20Justice%20Ace%20Attorney%20Trilogy/43.jpg)

## 1. Install

Extract the ZIP into the game folder, beside `GS456.exe`.

## 2. SteamOS / Proton / Winlator

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

## 3. macOS

- macOS Steam with NotProton: Properties > Compatibility > pick a CrossOver version.
- Windows Steam in a CrossOver bottle: no Compatibility setting is needed.
- CrossOver Preview (CrossArch, not Wine): no Wine DLL override is needed.

With NotProton or a CrossOver bottle, the AnyAspectRatio desktop app sets the Wine DLL override on Apply.

## 4. Custom Aspect Ratio

Edit `Width` and `Height` in `[Window]` in `GS456_ARFix.ini`.

- `0` (default): your screen size, in a borderless window.
- `1`: the resolution picked in the game.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

The fix starts about 15 seconds after launch. It only changes the game's
display settings in memory and never modifies game code, so the game's
integrity check stays happy.

Narrower than 16:9 (16:10, 4:3): the scene fills the screen using the game's
full 3:2 background art, while the text box and HUD keep their 16:9 layout.

Wider than 16:9: the game's art is 16:9 only, so the picture stays 16:9 with
black at the sides. This is expected and not a mod bug.
