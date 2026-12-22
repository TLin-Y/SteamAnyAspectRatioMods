# SLEEPING-DOGS-DEFINITIVE-EDITION-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![Sleeping Dogs: Definitive Edition cutscene, original and with the mod](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/Sleeping%20Dogs%20Definitive%20Edition/demo.jpg)

## 1. Install

Extract the ZIP into the game folder, beside `sdhdship.exe`.

## 2. SteamOS / Winlator / macOS

Launch option: `WINEDLLOVERRIDES="winhttp=n,b" %command%`

The mod needs the Windows version of the game. On macOS Steam with NotProton: Properties > Compatibility > pick a CrossOver version. Windows Steam in CrossOver or CrossOver Preview already runs the Windows version.

## 3. Custom Aspect Ratio

Edit `Width` and `Height` in `[Resolution]` in `SleepingDogsDE_ARFix.ini`. The default is
1280x800 (16:10). The game runs in a borderless window of that size; use your screen
resolution to fill the screen. `0` uses your screen resolution.

The game itself already fills any screen during play. My mod removes the black bars in
cutscenes, so they fill the screen too, without stretching. Screens narrower than 16:9
(16:10, 4:3) show more at the top and bottom, wider screens show more at the sides.
Video cutscenes and the main menu background are 16:9 videos, so they keep their black bars.

`Enabled = false` in `[AspectRatio]` brings the original cutscene black bars back.

## 4. FOV

`FOV` in `[View]` changes the field of view (`1.1` = 110%, `0.9` = 90%, range 0.5 to 2.0).
Changes apply while the game is running.

## 5. Intro

`Skip` in `[Intro]`: `true` (default) skips the logos and the autosave notice, so the game
opens on the title screen and one key press goes straight to the main menu. `false` shows
them.
