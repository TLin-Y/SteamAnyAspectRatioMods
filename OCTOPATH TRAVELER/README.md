# OCTOPATH TRAVELER-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

![OCTOPATH TRAVELER at 4:3, 16:10 and 48:9](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/OCTOPATH%20TRAVELER/demo.jpg)

Runs the game at any aspect ratio without black bars. Narrower screens show more above and below; wider screens show more at the sides. Menus and the HUD stay in the 16:9 area like the original game.

## Install

Extract `OctopathTraveler_ARFix.asi`, `OctopathTraveler_ARFix.ini`, and `winhttp.dll` into `Octopath_Traveler\Binaries\Win64` inside the game folder
(beside `Octopath_Traveler-Win64-Shipping.exe`).

## SteamOS / Winlator

Add the launch option:

```text
WINEDLLOVERRIDES="winhttp=n,b" %command%
```

## Settings

Edit `OctopathTraveler_ARFix.ini` and restart the game:

```ini
[Resolution]
Width = 1280
Height = 800

[FOV]
Multiplier = 1.0

[DepthOfField]
Enabled = 1
```

`Width` and `Height` set the resolution and aspect ratio (default 1280x800, 16:10) in a borderless window of that size; the in-game resolution setting is overridden.
Set both to `0` to use the in-game resolution instead; on ultrawide screens choose Borderless in the game's display settings.
`Multiplier` scales the camera field of view (0.5 to 2.0), cutscenes included.
`Enabled = 0` turns off the depth of field blur for a fully sharp picture.
