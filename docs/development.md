# Development

## Code standard

1. **Minimal code.** A single math line beats a full function.
2. **Version-compatible.** Target one layer above the `.exe`: engine identifiers, names or unique signatures.
3. **Static patches only as a fallback**, when 1 and 2 aren't enough.
4. **Cover everything:** Proton, x86 and ARM64, 4:3 to 48:9.

```mermaid
flowchart TD
    A[Find the aspect ratio and FOV values] --> B{Engine identifier, name<br/>or unique signature?}
    B -- Yes --> C[Runtime hook in an .asi]
    B -- No --> D[Static patch as a fallback]
    C --> E[Test: Proton, x86 and ARM64, 4:3 to 48:9]
    D --> E
    E --> F[Zip + README + catalog entry]
```

I avoid patching the `.exe` on disk: game updates break it, and every aspect ratio or FOV change needs a new patch.

## Building another ASI fix

The reusable Windows/x64 ASI compiler is in [compiler](../compiler/README.md). Its build files and dependencies are isolated from the game mods in this repository. The sample implementation is based on the clean source layout of Lyall's [Sky1stChapterFix](https://codeberg.org/Lyall/Sky1stChapterFix). Replace `compiler/dllmain.cpp` and set `compiler/build_config.json` for each game. Lyall's license and attribution remain with the derived source, while the generated plugin's version metadata identifies AnyAspectRatio as its publisher.

## General methods

None of the fixes here is generic. General methods do exist, but they are not always easy to use or compatible with Proton and Wine on x86 and ARM64:

- [SUWSF](https://github.com/PhantomGamers/SUWSF)
- [REFramework](https://github.com/praydog/REFramework)
- [Universal UE4 Console Unlocker](https://framedsc.com/GeneralGuides/universal_ue4_consoleunlocker.htm)
- [WSGF](https://www.wsgf.org/phpBB3/viewforum.php?f=95) guides
