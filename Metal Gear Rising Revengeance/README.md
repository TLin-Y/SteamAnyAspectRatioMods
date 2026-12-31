# METAL-GEAR-RISING-REVENGEANCE-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

The mod needs the Windows version of the game. On macOS Steam with NotProton: Properties > Compatibility > pick a CrossOver version. Windows Steam in CrossOver or CrossOver Preview already runs the Windows version. CrossOver Preview (CrossArch, not Wine) needs no Wine DLL override; with NotProton or a CrossOver bottle, the AnyAspectRatio desktop app sets it on Apply.

![Metal Gear Rising: Revengeance at 4:3, 16:10 and 32:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Metal%20Gear%20Rising%20Revengeance/demo.jpg)

## 1. Install

Extract the ZIP into the game folder, beside `METAL GEAR RISING REVENGEANCE.exe`.

## 2. SteamOS / Winlator

Launch option: `WINEDLLOVERRIDES="dinput8=n,b" %command%`

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `MetalGearRisingRevengeance_ARFix.ini`.
`0` uses your screen size (default). Any other size is forced. After connecting or disconnecting a TV, restart the game.

The game runs in a borderless window of that size and fills it with no black bars.
The resolution picked in the game options is ignored.

## 4. HUD

On wide screens (21:9, 32:9) the HUD and menus keep their 16:9 shape in the middle of the
screen. To get the original stretched HUD back, set `HudFix = 0` in `[HUD]`.

On taller screens (16:10, 4:3) the game's original HUD is kept. `EdgeHud = 1` keeps HUD
elements unstretched at the screen edges instead; some menu tints and logos then sit at
the top of the screen.

## 5. FOV

The view keeps the 16:9 horizontal FOV on any screen: wider screens show more at the
sides, taller ones (16:10, 4:3) show more above and below. To change it, edit
`Multiplier` in `[FOV]` (`1.1` = 110%, `0.9` = 90%, range 0.5 to 2.0).
