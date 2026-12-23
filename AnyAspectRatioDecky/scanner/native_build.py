"""Tell a game's native Linux/macOS build from the Windows build a Wine DLL override needs."""
import os
import sys
from pathlib import Path

NATIVE_SYSTEMS = ("linux", "macos")
UNSURE = "unsure"

_SYSTEMS = {"linux": "linux", "darwin": "macos"}
_MAGIC = {
    "linux": (b"\x7fELF",),
    "macos": (b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe", b"\xca\xfe\xba\xbe"),
}
_LAUNCHER_SUFFIXES = ("", ".sh", ".x86", ".x86_64")


def _is_launcher(entry: os.DirEntry, system: str, scripts: bool) -> bool:
    suffix = os.path.splitext(entry.name)[1].casefold()
    if system == "macos" and suffix == ".app":
        return entry.is_dir()
    if suffix not in _LAUNCHER_SUFFIXES or not entry.is_file():
        return False
    try:
        with open(entry.path, "rb") as file:
            start = file.read(4)
    except OSError:
        return False
    return start in _MAGIC[system] or (scripts and start.startswith(b"#!"))


def detect_native_build(
    game_path: Path, executable_found: bool, has_native_build: bool, proton_forced: bool | None = None,
) -> str:
    """"linux"/"macos" when only that build is installed, "unsure" when it can't be told, else "".

    `has_native_build`: the catalog says Steam offers one, so a missing Windows exe is worth a warning.
    `proton_forced`: Linux Steam says whether the game runs through a compatibility tool. With both a Windows exe
    and a native launcher in the folder (FNA games ship their .exe in the Linux build too), that decides it.
    """
    system = _SYSTEMS.get(sys.platform)
    if system is None:
        return ""
    try:
        with os.scandir(game_path) as found:
            entries = list(found)
    except OSError:
        return ""
    # Windows games may ship a stray shell script, so next to the Windows exe only a real binary counts.
    native = any(_is_launcher(entry, system, scripts=not executable_found) for entry in entries)
    if native and system == "linux" and proton_forced is not None:
        return "" if proton_forced else system
    if executable_found:
        return UNSURE if native else ""
    if native:
        other_exe = any(entry.name.casefold().endswith(".exe") for entry in entries)
        return UNSURE if other_exe else system
    return UNSURE if has_native_build else ""
