# AnyAspectRatio native loader

Loads a managed mod into native Linux and macOS builds of Mono/FNA games (MonoKickstart), with no changes to game files.

- `aar_run.sh`: Steam launch option `/bin/bash -c '[ -f "$0" ] && exec bash "$0" "$@"; exec "$@"' "<game folder>/aar_run.sh" %command%`, which starts the game unmodded when the script is gone. On Linux it puts `LD_PRELOAD=<game folder>/aar_preload.so` in front of the game's own command, inside Steam's runtime container (FEX's compat tool removes a plain `LD_PRELOAD` launch option). On macOS it starts the game with `DYLD_INSERT_LIBRARIES=<game folder>/aar_preload.dylib`; macOS Steam starts the first word of a launch option directly, so it must be a full path and cannot be a variable assignment.
- `aar_preload.c` -> `aar_preload.so` (Linux x86_64) and `aar_preload.dylib` (macOS x86_64, runs under Rosetta): once the game's `.exe` is loaded, starts `AARLoader.Init()` on a Mono thread. It calls only the Mono functions the game binary exports, and has no library dependencies.
- `AARLoader.cs` -> `AARLoader.dll`: reads `AARLoader.ini` (`[Mod] Assembly / Type / Method`), redirects `Microsoft.Xna.Framework*` references to the game's `FNA.dll`, then calls the mod's `Method(string gameFolder)`.

Build: `build.bat` (Zig 0.17.1 for the .so and .dylib, Roslyn csc for the .dll). Output goes to `out\` (ignored by Git).
