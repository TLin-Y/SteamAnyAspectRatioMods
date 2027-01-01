# AI-THE-SOMNIUM-FILES-Any-Aspect-Ratio

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961)

## Install

1. Close the game. Back up `AI_TheSomniumFiles_Data\Managed\Assembly-CSharp.dll`
   as `Assembly-CSharp.dll.ai1-original.bak`.
2. Extract the ZIP beside `AI_TheSomniumFiles.exe`, merging folders.
3. Launch normally through Steam and its configuration tool.

## Custom Aspect Ratio

Edit `Width` and `Height` in `AI1_ARFix.ini`, then restart.

- `0` (default): your screen size, in borderless full screen.
- `1`: the resolution and window mode picked in the configuration tool.
- Any other size, for example `1280` and `800`: that size is forced.

After connecting or disconnecting a TV, restart the game.

```ini
[Resolution]
Width = 0
Height = 0
Fullscreen = false
PreserveHUDAspect = true
HideBlackBars = true
```

`Fullscreen` is used for a forced size only.

`PreserveHUDAspect = true` keeps HUD proportions at all aspect ratios.

`HideBlackBars = true` removes the black cinematic bars. Set it to `false` to keep them.

Fixes 3D/AI Sight selection and menu reopening after minimize/restore.

Tested on Windows at 4:3 and ultrawide.

![4:3 demo](./43.jpg)
![Ultrawide demo](./ultrawide.jpg)
