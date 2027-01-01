# Final Fantasy XIII: Combined Fixes

[![GitHub](https://img.shields.io/badge/GitHub-TLin--Y-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/TLin-Y/SteamAnyAspectRatioMods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961) [![GitHub](https://img.shields.io/badge/GitHub-rebtd7-181717?style=for-the-badge&logo=github&logoColor=white)](https://github.com/rebtd7/FF13Fix)

The AnyAspectRatio package combines TLin-Y's aspect-ratio fix and rebtd7's FF13Fix 1.6.4, based on OneTweakNG by Nucleoprotein. FF13Fix provides performance and controller fixes.

## Install

Apply with the AnyAspectRatio plugin, or extract `FF13-ARFix-with-FF13Fix-v2.0.1.zip` beside `ffxiiiimg.exe` in `FINAL FANTASY XIII\white_data\prog\win\bin`.

On SteamOS / Winlator, use `WINEDLLOVERRIDES="d3d9,dinput8=n,b" %command%`. For a separate DXVK installation, see [FF13Fix's README](./FF13Fix_README.txt).

If you use the 4GB patch, keep a copy of the unpatched `ffxiiiimg.exe` in the same folder, named `untouched.exe`. Without it the game stops with "Application load error 3:0000065432".

## Configuration

In `FF13_ARFix.ini`, `Width` and `Height` are 0 by default, which uses the size of your screen. Set both to use another size. The plugin's global resolution setting leaves 0 as it is. The resolution in the launcher is ignored.

Edit `FF13Fix.ini` separately for FF13Fix options. The plugin's INI editor opens `FF13_ARFix.ini`; back up `FF13Fix.ini` before removing the combined mod if you want to keep custom FF13Fix settings.

## Attribution and source

The unchanged upstream release is `FF13Fix_164_.zip`. The combined package contains FF13Fix's GPLv3 license and MinHook notices. Corresponding source is available from the upstream projects:

- [FF13Fix 1.6.4 source](https://github.com/rebtd7/FF13Fix/archive/refs/tags/1.6.4.zip)
- [MinHook source at submodule revision 423d1e45](https://github.com/TsudaKageyu/minhook/archive/423d1e45af2ed2719a5c31e990e935ef301ed9c3.zip)

The standalone aspect-ratio fix and its source are in `Final Fantasy XIII` at the repository root. Ultimate ASI Loader's license is included in the combined package.
