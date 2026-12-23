"""Check catalog `install_dir` and `executable` against Steam's public app info.

`install_dir` must equal Steam's `installdir`; `executable` or one of `executable_alternatives` must
be a Steam Windows launch entry. A mod loaded through a Wine DLL override needs the `proton-only`
display tag when Steam also has a native Linux or macOS build, because SteamOS/macOS Steam runs that
build instead of the Windows exe. A mod with a `linux` or `macos` block supports that native build instead, so it must not
carry the tag. Mods that correctly target another exe (Steam starts a launcher) are listed in steam_catalog_exceptions.json with Steam's launch list at review time; the exception
lapses when that list changes.

Usage: python scripts/verify_catalog_steam.py
Exit codes: 0 verified, 1 mismatches or stale exceptions, 2 Steam unreachable.
"""

import json
import sys
from pathlib import Path

SCRIPTS = Path(__file__).resolve().parent
CATALOG_PATH = SCRIPTS.parent / "catalog.json"
EXCEPTIONS_PATH = SCRIPTS / "steam_catalog_exceptions.json"
sys.path.insert(0, str(SCRIPTS))

import steam_pics  # noqa: E402

PROTON_ONLY_TAG = "proton-only"
NATIVE_BLOCKS = {"linux": "Linux", "macos": "macOS"}


def normalize(path: str) -> str:
    return path.replace("\\", "/").strip().lstrip("/").casefold()


def _launches(appinfo: dict):
    """(oslist, executable) of each Steam launch entry."""
    for entry in (appinfo.get("config", {}).get("launch") or {}).values():
        if isinstance(entry, dict) and entry.get("executable"):
            oslist = str((entry.get("config") or {}).get("oslist", "")).lower()
            yield oslist, entry["executable"].replace("\\", "/").lstrip("/")


def windows_launches(appinfo: dict) -> list[str]:
    """Launch executables usable on Windows; entries without an oslist count."""
    return list(dict.fromkeys(exe for oslist, exe in _launches(appinfo) if not oslist or "windows" in oslist))


def native_launches(appinfo: dict) -> list[str]:
    """Launch executables Steam runs natively on Linux or macOS (an .exe there still goes through Proton/Wine)."""
    return list(dict.fromkeys(
        exe for oslist, exe in _launches(appinfo)
        if ("linux" in oslist or "macos" in oslist) and not exe.lower().endswith(".exe")
    ))


def proton_tag_problem(mod: dict, appinfo: dict) -> str | None:
    tagged = PROTON_ONLY_TAG in mod.get("display_tags", [])
    blocks = [system for system in NATIVE_BLOCKS if mod.get(system)]
    if blocks:
        if tagged:
            return f"the mod has a {blocks[0]} block for the native build; remove display tag {PROTON_ONLY_TAG!r}"
        for system in blocks:
            if not any(system in oslist and not exe.lower().endswith(".exe") for oslist, exe in _launches(appinfo)):
                return f"the mod has a {system} block but Steam offers no native {NATIVE_BLOCKS[system]} build"
        return None
    native = native_launches(appinfo) if mod.get("wine_dll_overrides") else []
    if native and not tagged:
        return (f"Steam has a native Linux/macOS build {native} that runs instead of the Windows exe; "
                f"add display tag {PROTON_ONLY_TAG!r} and a README step to force Proton")
    if tagged and not native:
        return f"display tag {PROTON_ONLY_TAG!r} but the mod needs no Proton (no native Linux/macOS build or no DLL override)"
    return None


def executable_matches(mod: dict, launches: list[str]) -> bool:
    wanted = {normalize(p) for p in [mod.get("executable"), *mod.get("executable_alternatives", [])] if p}
    return bool(wanted & {normalize(p) for p in launches})


def check_mod(mod: dict, appinfo: dict | None, exceptions: dict) -> list[str]:
    if appinfo is None:
        return [f"Steam has no public app {mod['steam_app_id']}"]
    problems = []
    steam_dir = appinfo.get("config", {}).get("installdir")
    if steam_dir != mod["install_dir"]:
        problems.append(f"install_dir {mod['install_dir']!r} != Steam installdir {steam_dir!r}")
    launches = windows_launches(appinfo)
    executable = mod.get("executable")
    if executable and not executable_matches(mod, launches):
        exception = exceptions.get(mod["id"])
        if exception is None:
            problems.append(f"executable {executable!r} is not a Steam launch entry {launches}; "
                            "fix it, or add an exception if the mod targets a non-launch exe")
        elif sorted(exception["steam_launch"]) != sorted(launches):
            problems.append(f"Steam launch entries changed from {exception['steam_launch']} "
                            f"to {launches}; recheck executable {executable!r} and the exception")
    if problem := proton_tag_problem(mod, appinfo):
        problems.append(problem)
    return problems


def verify(mods: list[dict], pics: dict[int, dict | None], exceptions: dict) -> tuple[dict, list[str]]:
    """Return ({mod id: problems}, stale exception notes)."""
    failures = {}
    notes = [f"exception for unknown mod id {mod_id!r}"
             for mod_id in exceptions.keys() - {mod["id"] for mod in mods}]
    for mod in mods:
        appinfo = pics.get(int(mod["steam_app_id"]))
        problems = check_mod(mod, appinfo, exceptions)
        if problems:
            failures[mod["id"]] = problems
        elif mod["id"] in exceptions and executable_matches(mod, windows_launches(appinfo)):
            notes.append(f"exception for {mod['id']!r} is no longer needed")
    return failures, notes


def load_exceptions() -> dict:
    return json.loads(EXCEPTIONS_PATH.read_text(encoding="utf-8"))


def main() -> int:
    catalog = json.loads(CATALOG_PATH.read_text(encoding="utf-8"))
    mods = [mod for mod in [*catalog["mods"], *catalog.get("author_downloads", [])] if mod["steam_app_id"] != "0"]  # "0": not sold on Steam
    exceptions = load_exceptions()
    try:
        pics = steam_pics.lookup(sorted({int(mod["steam_app_id"]) for mod in mods}))
    except Exception as error:
        print(f"Steam metadata check could not reach Steam: {type(error).__name__}: {error}", file=sys.stderr)
        return 2
    failures, notes = verify(mods, pics, exceptions)
    for mod_id, problems in failures.items():
        for problem in problems:
            print(f"FAIL {mod_id}: {problem}")
    for note in notes:
        print(f"NOTE {note}")
    print(f"Steam metadata check: {len(mods) - len(failures)}/{len(mods)} catalog entries match Steam "
          f"({len(exceptions)} exceptions)")
    return 1 if failures or notes else 0


if __name__ == "__main__":
    sys.exit(main())
