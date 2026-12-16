# DAVE THE DIVER-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

The mod needs the Windows version of the game. On macOS Steam with NotProton: Properties > Compatibility > pick a CrossOver version. Windows Steam in CrossOver or CrossOver Preview already runs the Windows version. CrossOver Preview (CrossArch, not Wine) needs no Wine DLL override; with NotProton or a CrossOver bottle, the AnyAspectRatio desktop app sets it on Apply.

The fix unlocks the game camera viewport for different aspect ratios, with optional text size and field of view settings.

## Demo

![DAVE THE DIVER gameplay at a narrower aspect ratio](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/DAVE%20THE%20DIVER/1.jpg)

![DAVE THE DIVER ultrawide gameplay](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/DAVE%20THE%20DIVER/2.jpg)

## Install

1. Extract the archive into the game folder containing `DaveTheDiver.exe`.
2. On SteamOS / Proton, set the Steam launch option to:
   `WINEDLLOVERRIDES="winmm=n,b" %command%`
3. On Winlator, add the environment variable `WINEDLLOVERRIDES` with value `winmm=n,b`.

## Custom Aspect Ratio

Edit `Dave_ARFix.ini` to set the desired `Width` and `Height`. The default is 1280x800 (16:10); positive values run the game in a borderless window of that size, centered on the screen. Set both values to `0` to keep the game's resolution and fullscreen settings while using the viewport fix.

On macOS (CrossOver / Whisky), `Width` and `Height` are ignored so the game can run fullscreen; choose Fullscreen in the game's settings.

## Text Size and Field of View

- `[UI] Scale` makes text and the HUD larger (for example `1.2`). Values above about `1.2` can push full-screen menus past the screen edge.
- `[UI] HudToEdges = true` moves the HUD to the screen edges on screens that are not 16:9 (for example 4:3). Some HUD parts may still sit away from the edge.
- `[Camera] FOV` shows more of the scene (for example `1.2`). `1.0` keeps the game's view.

```ini
[AspectRatio]
Enabled = true

[Resolution]
Width = 1280
Height = 800

[UI]
Scale = 1.0
HudToEdges = false

[Camera]
FOV = 1.0
```

The fix finds the game code by name, so it keeps working across game updates that keep that code. Check `Dave_ARFix.log` if the fix does not load.
