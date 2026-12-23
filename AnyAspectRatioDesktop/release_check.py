"""Release check: the shared backend against a simulated device, or a read-only report of this device's games.

    python release_check.py fake [--out DIR]   Builds a fake home (Linux: a whole Steam with an SD library, shortcuts
                                               and prefixes) and fake game folders, installs mods from a small offline
                                               pack made of the release files, and checks every edge case.
    python release_check.py real [--out DIR]   Lists this device's supported games and where each game's DLL
                                               overrides would go. Changes nothing.
    python release_check.py launch --mod ID    Linux, a real game: applies its mod, starts it through Steam, waits for
                                               the mod's own log, takes a screenshot, closes it, removes the mod and
                                               checks the folder and DLL overrides are as before.

Each run writes release-check-<mode>-<system>.json and .md (every case with its result and the log lines it
produced) and exits with 1 when a case failed.
"""
import argparse
import json
import logging
import os
import platform
import shutil
import struct
import sys
import tempfile
import time
import zipfile
from pathlib import Path

LINUX = sys.platform.startswith("linux")
PACK_MODS = (
    "sanabi", "hades", "undertale", "hotline-miami", "dark-souls-iii", "celeste", "dead-cells", "cuphead",
    "star-ocean-the-second-story-r", "mina-the-hollower",
)
STAR_OCEAN_SHORTCUT, MINA_SHORTCUT = 2890550795, 2759998140
USER_REG = 'WINE REGISTRY Version 2\n\n#arch=win64\n\n[Software\\\\Wine\\\\DllOverrides] 1\n"atl100"="native,builtin"\n'


class Capture(logging.Handler):
    def __init__(self) -> None:
        super().__init__(logging.INFO)
        self.lines: list[str] = []

    def emit(self, record: logging.LogRecord) -> None:
        if not record.getMessage().startswith("Checking "):
            self.lines.append(f"{record.levelname} {record.getMessage()}")


class Check:
    def __init__(self, capture: Capture) -> None:
        self.capture = capture
        self.cases: list[dict] = []
        self._mark = 0

    def case(self, name: str, ok: bool, detail: object = "", logs: tuple[str, ...] = ()) -> bool:
        lines = self.capture.lines[self._mark:]
        self._mark = len(self.capture.lines)
        missing = [text for text in logs if not any(text in line for line in lines)]
        passed = bool(ok) and not missing
        detail = f"{detail} (log lacks: {missing})" if missing else ("" if passed else detail)
        self.cases.append({"name": name, "ok": passed, "detail": str(detail), "log": lines})
        print(f"{'PASS' if passed else 'FAIL'} {name} {detail if not passed else ''}", flush=True)
        return passed


def write(path: Path, data: bytes | str = b"MZ-fake") -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data.encode() if isinstance(data, str) else data)
    return path


def vdf(node: dict, depth: int = 0) -> str:
    pad = "\t" * depth
    lines = []
    for key, value in node.items():
        if isinstance(value, dict):
            lines += [f'{pad}"{key}"', f"{pad}{{", vdf(value, depth + 1), f"{pad}}}"]
        else:
            lines.append(f'{pad}"{key}"\t\t"{value}"')
    return "\n".join(line for line in lines if line)


def binary_vdf(node: dict) -> bytes:
    out = b""
    for key, value in node.items():
        name = key.encode() + b"\0"
        if isinstance(value, dict):
            out += b"\x00" + name + binary_vdf(value) + b"\x08"
        elif isinstance(value, int):
            out += b"\x02" + name + struct.pack("<I", value)
        else:
            out += b"\x01" + name + value.encode() + b"\0"
    return out


def make_pack(plugin_root: Path, target: Path) -> Path:
    """An offline pack in the release format holding PACK_MODS: the release catalog cut down to them, their files."""
    from store.offline_pack import wanted_paths
    from store.plugin_store import DEFAULT_CATALOG_PATH
    from scanner.mod_catalog import load_mod_catalog

    repository = plugin_root.parent
    catalog = json.loads((plugin_root / "catalog.json").read_text(encoding="utf-8"))
    catalog["mods"] = [mod for mod in catalog["mods"] if mod["id"] in PACK_MODS]
    catalog["author_downloads"] = []
    text = json.dumps(catalog, indent=2)
    required, optional = wanted_paths(load_mod_catalog(content=text.encode()))
    root = "AnyAspectRatio-Offline-Mods-check/"
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as pack:
        pack.writestr(root + DEFAULT_CATALOG_PATH, text)
        for path in sorted(required | optional):
            if (repository / path).is_file():
                pack.write(repository / path, root + path)
    return target


def fake_steam(home: Path, sd: Path, downloads: Path) -> dict[str, Path]:
    """A Steam Deck's Steam: the main library, an SD card library, one listed library that is gone, app manifests,
    Proton prefixes in either library, two non-Steam shortcuts and a config.vdf with a value spread over lines."""
    steam = home / ".local/share/Steam"
    elf = b"\x7fELF" + bytes(60)
    write(steam / "steamapps/libraryfolders.vdf", vdf({"libraryfolders": {
        "0": {"path": steam.as_posix()}, "1": {"path": sd.as_posix()}, "2": {"path": (home / "gone-sd").as_posix()},
    }}))
    write(steam / "config/config.vdf", vdf({"InstallConfigStore": {"Software": {"Valve": {"Steam": {
        "CompatToolMapping": {"0": {"name": "proton_experimental"}, "219150": {"name": "proton_10"}},
        "Note": "a value\nspread over lines \\\"quoted\\\"",
    }}}}}))
    games = {
        "sanabi": (sd, "1562700", "SANABI", {"SNB.exe": b"MZ"}),
        "hotline-miami": (sd, "219150", "hotline_miami", {"HotlineMiami.exe": b"MZ"}),
        "hades": (steam, "1145360", "Hades", {"x64/Hades.exe": b"MZ"}),
        "dead-cells": (sd, "588650", "Dead Cells", {"deadcells": elf, "deadcells.sh": b"#!/bin/bash\n"}),
        "cuphead": (sd, "268910", "Cuphead", {"Cuphead.x86_64": elf}),
        "celeste": (sd, "504230", "Celeste", {"Celeste.exe": b"MZ", "Celeste.bin.x86_64": elf}),
    }
    paths = {}
    for mod_id, (library, app_id, folder, files) in games.items():
        write(library / f"steamapps/appmanifest_{app_id}.acf", vdf({"AppState": {"appid": app_id, "name": folder, "installdir": folder}}))
        for name, data in files.items():
            write(library / "steamapps/common" / folder / name, data)
        paths[mod_id] = library / "steamapps/common" / folder
    write(sd / "steamapps/compatdata/1562700/pfx/user.reg", USER_REG)  # SANABI: its prefix on the SD card.
    write(steam / "steamapps/compatdata/219150/pfx/user.reg", USER_REG)  # Hotline Miami: on the SD, prefix in main.
    star_ocean = sd / "steamapps/common/STAR OCEAN THE SECOND STORY R"
    mina = downloads / "TestGames/Mina the Hollower"
    write(star_ocean / "SO2R.exe")
    write(mina / "MinaTheHollower.exe")
    for shortcut in (STAR_OCEAN_SHORTCUT, MINA_SHORTCUT):
        write(steam / f"steamapps/compatdata/{shortcut}/pfx/user.reg", USER_REG)
    write(steam / "userdata/1/config/shortcuts.vdf", binary_vdf({"shortcuts": {
        "0": {"appid": STAR_OCEAN_SHORTCUT, "AppName": "STAR OCEAN THE SECOND STORY R", "Exe": f'"{star_ocean / "SO2R.exe"}"', "StartDir": f'"{star_ocean}"'},
        "1": {"appid": MINA_SHORTCUT, "AppName": "Mina the Hollower", "Exe": f'"{mina / "MinaTheHollower.exe"}"', "StartDir": f'"{mina}"'},
    }}) + b"\x08")
    paths.update({"star-ocean-the-second-story-r": star_ocean, "mina-the-hollower": mina})
    fake_launch_config(steam)
    return paths


OTHER_LAUNCH_OPTIONS = 'PROTON_LOG=1 %command% -name "x y"'


def fake_launch_config(steam: Path) -> Path:
    """The logged-in account's localconfig.vdf: another game's launch options and Celeste without any."""
    write(steam / "config/loginusers.vdf", vdf({"users": {"76561197960265729": {"AccountName": "deck", "MostRecent": "1", "timestamp": "1"}}}))
    return write(steam / "userdata/1/config/localconfig.vdf", vdf({"UserLocalConfigStore": {"Software": {"Valve": {"Steam": {"apps": {
        "219150": {"LaunchOptions": OTHER_LAUNCH_OPTIONS.replace('"', '\\"')}, "504230": {"LastPlayed": "1797900000"},
    }}}}}}))


def fake_mac_steam(home: Path) -> Path:
    """macOS Steam with the native Celeste: its mod files go into the app bundle's Resources."""
    steam = home / "Library/Application Support/Steam"
    write(steam / "steamapps/libraryfolders.vdf", vdf({"libraryfolders": {"0": {"path": steam.as_posix()}}}))
    write(steam / "steamapps/appmanifest_504230.acf", vdf({"AppState": {"appid": "504230", "name": "Celeste", "installdir": "Celeste"}}))
    contents = steam / "steamapps/common/Celeste/Celeste.app/Contents"
    write(contents / "MacOS/Celeste", b"\xcf\xfa\xed\xfe" + bytes(60))
    write(contents / "Resources/Celeste.exe", b"MZ")
    fake_launch_config(steam)
    return contents / "Resources"


def check_native_launch(check, backend, steam: Path, path: str) -> None:
    """A native build's launch wrapper goes into Steam's launch options (Steam closed) and comes out again."""
    from utils.steam_vdf import read_vdf

    config = steam / "userdata/1/config/localconfig.vdf"

    def apps() -> dict:
        return read_vdf(config)["UserLocalConfigStore"]["Software"]["Valve"]["Steam"]["apps"]

    applied = backend.call("set_mod_applied", "celeste", path, True)
    plan = backend.launch("prepare", "504230", "celeste", [], path)
    backend.launch("apply", "504230", "celeste", [], path, False)
    written = apps()["504230"].get("LaunchOptions", "")
    again = backend.launch("prepare", "504230", "celeste", [], path)
    expected = f"/bin/bash -c '[ -f \"$0\" ] && exec bash \"$0\" \"$@\"; exec \"$@\"' \"{path}/aar_run.sh\" %command%"
    check.case(
        "native build: Steam's launch option is set while Steam is closed",
        applied["applied"] and not plan["steamRunning"] and written == expected and again["proposedOptions"] == written
        and apps()["219150"]["LaunchOptions"] == OTHER_LAUNCH_OPTIONS and apps()["504230"].get("LastPlayed") == "1797900000",
        (applied, plan, written), ("Steam launch options apply: celeste",),
    )
    removal = backend.launch("remove", "504230", "celeste", None, path)
    backend.call("set_mod_applied", "celeste", path, False, None, False)
    check.case(
        "native build: remove takes out only the launch option it added",
        removal["hadRecord"] and removal["changed"] and apps()["504230"].get("LaunchOptions") == ""
        and apps()["219150"]["LaunchOptions"] == OTHER_LAUNCH_OPTIONS and not (Path(path) / "aar_run.sh").exists(),
        removal, ("Steam launch options remove: celeste",),
    )


def fake_folders(root: Path) -> None:
    write(root / "SANABI/SNB.exe")
    write(root / "SANABI copy/SNB.exe")
    write(root / "Hades/x64/Hades.exe")
    write(root / "Hades/x64Vk/Hades.exe")
    write(root / "Hades/x64/winmm.dll", b"FOREIGN-WINMM")
    write(root / "DARK SOULS III/Game/DarkSoulsIII.exe")
    write(root / "Undertale/UNDERTALE.exe")
    write(root / "Undertale/data.win", b"ORIGINAL-DATA")
    write(root / "Hotline Miami/HotlineMiami.exe")
    write(root / "Hotline Miami/dinput8.dll", b"OLD-LOADER")
    write(root / "Hotline Miami/HotlineMiami_ARFix.asi", b"OLD-ASI")
    (root / "Empty").mkdir(parents=True)


def run_fake(check: Check, backend, work: Path, pack: Path | None) -> None:
    home, sd, data = work / "home", work / "sd", work / "data"
    folders, gone = work / "games", work / "games-gone"
    fake_folders(folders)
    gone.mkdir()
    lutris_games = home / "Games/lutris/pfx/drive_c/Games"
    write(lutris_games / "SANABI/SNB.exe")
    write(lutris_games.parent.parent / "user.reg", USER_REG)
    steam_games = fake_steam(home, sd, home / "Downloads") if LINUX else {}

    def call(method: str, *args):
        return backend.call(method, *args)

    def scan() -> dict:
        return call("scan_supported_games")

    def game(mod_id: str, path: Path) -> dict | None:
        return next((g for g in scan()["supported_games"] if g["mod_id"] == mod_id and Path(g["game_path"]) == path), None)

    pack = call("import_offline_pack", str(pack or make_pack(Path(backend._main.__file__).parent, work / "pack.zip")))
    check.case("offline pack of the release files imports", pack.get("mod_count") == len(PACK_MODS), pack)
    for folder in (folders, gone, lutris_games):
        call("add_custom_game_dir", str(folder))
    again = call("add_custom_game_dir", str(folders))
    check.case("a game folder added twice is kept once", again["custom_game_dirs"].count(str(folders)) == 1, again)
    shutil.rmtree(gone)
    report = scan()
    games = report["supported_games"]
    mine = [g for g in games if str(work) in (g.get("game_path") or "")]
    check.case("a deleted game folder warns", any("games-gone" in w for w in report["warnings"]), report["warnings"])
    check.case("two copies of one game are both found", sum(Path(g["game_path"]).parent == folders and g["mod_id"] == "sanabi" for g in mine) == 2)
    check.case("an empty folder matches nothing", not any(Path(g["game_path"]).name == "Empty" for g in mine))
    check.case("an offline-only mod is excluded by default", any(g["mod_id"] == "dark-souls-iii" and g.get("excluded") for g in mine))

    sanabi = folders / "SANABI"
    result = call("set_mod_applied", "sanabi", str(sanabi), True)
    check.case("apply installs into the chosen copy only", result["applied"] and (sanabi / "winmm.dll").is_file() and not (folders / "SANABI copy/winmm.dll").exists(), result, ("Mod apply completed: sanabi",))
    ini = call("get_mod_ini", "sanabi", str(sanabi))
    edited = ini["content"].replace("MaintainFOV = true", "MaintainFOV = false")
    call("save_mod_ini", "sanabi", str(sanabi), edited, ini["content"])
    result = call("set_mod_applied", "sanabi", str(sanabi), False)
    check.case("remove asks about an edited INI and names the setting", result["conflicting_files"] == ["SNB_ARFix.ini"] and "MaintainFOV" in str(result.get("ini_changes")), result, ("waits for confirmation",))
    call("set_mod_applied", "sanabi", str(sanabi), False, None, True)
    call("set_mod_applied", "sanabi", str(sanabi), True)
    check.case("re-apply keeps the edited INI", "MaintainFOV = false" in (sanabi / "SNB_ARFix.ini").read_text())
    call("set_mod_applied", "sanabi", str(sanabi), False, None, False)
    left = sorted(path.name for path in sanabi.iterdir())
    check.case("remove without keeping the INI leaves only the game", left == ["SNB.exe"], left, ("Mod remove completed: sanabi",))

    hades = folders / "Hades"
    result = call("set_mod_applied", "hades", str(hades), True)
    check.case("another tool's DLL makes apply ask first", "x64/winmm.dll" in result["conflicting_files"] and (hades / "x64/winmm.dll").read_bytes() == b"FOREIGN-WINMM", result)
    call("set_mod_applied", "hades", str(hades), True, True)
    check.case("replace installs over it", (hades / "x64/winmm.dll").read_bytes() != b"FOREIGN-WINMM")
    call("set_mod_applied", "hades", str(hades), False, None, False)

    undertale = folders / "Undertale"
    call("set_mod_applied", "undertale", str(undertale), True, True)
    check.case("a replaced file is backed up", (undertale / "data.win.bak").read_bytes() == b"ORIGINAL-DATA")
    call("set_mod_applied", "undertale", str(undertale), False)
    check.case("remove puts the original back", (undertale / "data.win").read_bytes() == b"ORIGINAL-DATA" and not (undertale / "data.win.bak").exists())

    hotline = folders / "Hotline Miami"
    result = call("set_mod_applied", "hotline-miami", str(hotline), True)
    check.case("leftover files of an older mod make apply ask", {"dinput8.dll", "HotlineMiami_ARFix.asi"} <= set(result["conflicting_files"]) and (hotline / "dinput8.dll").read_bytes() == b"OLD-LOADER", result)
    call("set_mod_applied", "hotline-miami", str(hotline), True, True)
    call("set_mod_applied", "hotline-miami", str(hotline), False, None, False)
    left = sorted(path.name for path in hotline.iterdir())
    check.case("remove clears them", left == ["HotlineMiami.exe"], left)

    if sys.platform == "win32":
        check.case("Windows: no game asks for a DLL override", not any(g.get("wine_dll_overrides") for g in mine))
        return
    if not LINUX:
        from launch_setup import find_prefix

        lutris = next(g for g in mine if Path(g["game_path"]).parent == lutris_games)
        found = find_prefix(Path(lutris["game_path"]), home, sys.platform, None)
        check.case("a game inside a Wine prefix is matched to that prefix", found is not None and found.prefix == lutris_games.parent.parent, found)
        info = backend.launch("info", "custom", "sanabi", game_path=lutris["game_path"])
        check.case("its Wine settings answer (plain Wine is not installed here)", "bottle" in info, info)
        resources = fake_mac_steam(home)
        celeste = next((g for g in scan()["supported_games"] if g["mod_id"] == "celeste" and Path(g["game_path"]).resolve() == resources.resolve()), {})
        check.case("macOS: the native Celeste installs into its app bundle", celeste.get("launch_wrapper") == f"{celeste.get('game_path')}/aar_run.sh", celeste)
        if celeste:
            check_native_launch(check, backend, home / "Library/Application Support/Steam", celeste["game_path"])
        return

    check.case("Steam's config with a value over several lines reads", not any("compatibility tool" in w for w in report["warnings"]), report["warnings"])
    check.case("a listed library that is gone warns", any("gone-sd" in w for w in report["warnings"]), report["warnings"])
    by_id = {g["mod_id"]: g for g in mine if Path(g["game_path"]) == steam_games.get(g["mod_id"])}
    check.case("every Steam game and shortcut is found", set(by_id) == set(steam_games), sorted(set(steam_games) - set(by_id)))
    check.case("a native-only build needs the Windows build", by_id.get("cuphead", {}).get("native_build") == "linux" and not by_id["cuphead"].get("launch_wrapper"))
    check.case("a native build with a launch wrapper is supported", all(by_id.get(m, {}).get("launch_wrapper") for m in ("celeste", "dead-cells")))
    check.case("a game never started asks to start it once", by_id.get("hades", {}).get("needs_first_start") is True, by_id.get("hades"))
    others = [mod_id for mod_id, g in by_id.items() if mod_id != "hades" and g.get("needs_first_start")]
    check.case("no other game asks to start once", not others, others)
    prefixes = {
        "sanabi": sd / "steamapps/compatdata/1562700/pfx/user.reg",
        "hotline-miami": home / ".local/share/Steam/steamapps/compatdata/219150/pfx/user.reg",
        "star-ocean-the-second-story-r": home / f".local/share/Steam/steamapps/compatdata/{STAR_OCEAN_SHORTCUT}/pfx/user.reg",
        "mina-the-hollower": home / f".local/share/Steam/steamapps/compatdata/{MINA_SHORTCUT}/pfx/user.reg",
    }
    names = {"sanabi": "prefix on the SD card", "hotline-miami": "SD game, prefix in the main library", "star-ocean-the-second-story-r": "shortcut in an SD library folder", "mina-the-hollower": "shortcut in Downloads"}
    for mod_id, registry in prefixes.items():
        g = by_id[mod_id]
        path, app_id, overrides = g["game_path"], str(g["steam_app_id"]), g["wine_dll_overrides"]
        before = sorted(p.name for p in Path(path).iterdir())
        applied = call("set_mod_applied", mod_id, path, True)
        backend.launch("apply", app_id, mod_id, overrides, path)
        dll = overrides[0].partition("=")[0]
        written = f'"{dll}"="native,builtin"' in registry.read_text()
        backend.launch("remove", app_id, mod_id, None, path)
        call("set_mod_applied", mod_id, path, False, None, False)
        restored = registry.read_text() == USER_REG and sorted(p.name for p in Path(path).iterdir()) == before
        check.case(f"{names[mod_id]}: override written to its prefix and removed", applied["applied"] and written and restored, (applied, written, restored), (f"Wine overrides apply: {mod_id}", f"Wine overrides remove: {mod_id}"))
    if "celeste" in by_id:
        check_native_launch(check, backend, home / ".local/share/Steam", by_id["celeste"]["game_path"])
    lutris = next((g for g in mine if Path(g["game_path"]).parent == lutris_games), None)
    info = backend.launch("info", "custom", "sanabi", game_path=lutris["game_path"]) if lutris else {}
    check.case("a game inside a Lutris-style prefix uses that prefix", (info.get("bottle") or {}).get("tool") == "Wine", info)
    info = backend.launch("info", "custom", "sanabi", game_path=str(sanabi))
    check.case("a folder game outside any prefix gets the manual line", info.get("bottle") is None and "Launch Options" in info.get("message", ""), info)


def steam_game_pids(app_id: str) -> list[int]:
    """Steam's launcher for this app id and everything Proton started under it (Wine and its server included)."""
    marks = (f"AppId={app_id}\0".encode(), f"STEAM_COMPAT_APP_ID={app_id}\0".encode(), f"SteamAppId={app_id}\0".encode())
    pids = []
    for entry in Path("/proc").iterdir():
        if not entry.name.isdigit() or int(entry.name) == os.getpid():
            continue
        try:
            text = (entry / "cmdline").read_bytes() + b"\0" + (entry / "environ").read_bytes()
        except OSError:
            continue
        if b"steam://rungameid" not in text and any(mark in text for mark in marks):
            pids.append(int(entry.name))
    return pids


def desktop_environment() -> tuple[dict[str, str], bool]:
    """This environment with the desktop's display settings, so `steam` and `spectacle` reach the screen whatever the
    display, Wayland socket or X auth file are called; taken from the running Steam client, else the desktop shell.
    Also whether Steam was running."""
    names = ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "XDG_RUNTIME_DIR", "DBUS_SESSION_BUS_ADDRESS")
    found: dict[str, dict[str, str]] = {}
    for entry in Path("/proc").iterdir():
        try:
            arguments = (entry / "cmdline").read_bytes().split(b"\0")[:2] if entry.name.isdigit() else []
            program = next((name for name in (Path(os.fsdecode(a)).name for a in arguments) if name in _DESKTOP_PROGRAMS), None)
            if program is None or program in found:
                continue  # The first two arguments: FEX runs Steam as `FEXInterpreter .../steam` on arm64.
            pairs = [item.split(b"=", 1) for item in (entry / "environ").read_bytes().split(b"\0") if b"=" in item]
        except OSError:
            continue
        variables = {key.decode(): value.decode() for key, value in pairs if key.decode() in names}
        if "DISPLAY" in variables or "WAYLAND_DISPLAY" in variables:
            found[program] = variables
    best = next((found[name] for name in _DESKTOP_PROGRAMS if name in found), {})
    return {**os.environ, **best}, any(name in found for name in ("steam", "steamwebhelper"))


_DESKTOP_PROGRAMS = ("steam", "steamwebhelper", "plasmashell", "kwin_wayland", "gnome-shell")


def wait_until(test, seconds: float, step: float = 3) -> bool:
    deadline = time.time() + seconds
    while time.time() < deadline:
        if test():
            return True
        time.sleep(step)
    return bool(test())


def run_launch(check: Check, backend, work: Path, pack: Path | None, mod_id: str, out: Path) -> None:
    """A real game: apply, start it through Steam, see the mod's own log, close it, remove, compare."""
    import signal
    import subprocess

    from scanner.mod_catalog import mod_log_names

    if not LINUX:
        check.case("the launch test runs on Linux", False)
        return
    backend.call("import_offline_pack", str(pack or make_pack(Path(backend._main.__file__).parent, work / "pack.zip")))
    found = [g for g in backend.call("scan_supported_games")["supported_games"] if g["mod_id"] == mod_id and g.get("game_path")]
    if not check.case(f"{mod_id} is installed once on this device", len(found) == 1, [g["game_path"] for g in found]):
        return
    game = found[0]
    path, app_id, overrides = Path(game["game_path"]), str(game["steam_app_id"]), game["wine_dll_overrides"]
    present = [f for f in game["mod_files"] if (path / f).exists()]
    installed = len(present) == len(game["mod_files"])
    if not check.case("its mod is fully installed or not at all (the test never replaces a setup)", installed or not present, present):
        return
    if steam_game_pids(app_id) and not check.case("the game is not running", False):
        return
    listing = sorted(p.name for p in path.iterdir())
    before = backend.launch("read", app_id, mod_id, None, str(path)) if overrides else ""
    if installed:
        check.case("already installed: start it as it is and change nothing", True)
    else:
        applied = backend.call("set_mod_applied", mod_id, str(path), True)
        if overrides:
            backend.launch("apply", app_id, mod_id, overrides, str(path))
        check.case(f"apply: mod files and overrides ({', '.join(overrides) or 'none'})", applied["applied"], applied, (f"Mod apply completed: {mod_id}",))
    logs = [path / name for name in mod_log_names(game["mod_files"])]
    game_id = int(app_id) << 32 | 0x02000000 if int(app_id) >= 1 << 31 else int(app_id)  # A non-Steam shortcut's game id.
    desktop, steam_running = desktop_environment()
    check.case(f"the desktop was found (Steam {'running' if steam_running else 'not running: the launch starts it'})", "DISPLAY" in desktop or "WAYLAND_DISPLAY" in desktop)
    if not steam_running:  # A launch sent while Steam is still starting can wait forever for a dialog it never shows.
        subprocess.Popen(["steam"], env=desktop, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
        up = wait_until(lambda: desktop_environment()[1], 300)
        check.case("Steam started first", up)
        time.sleep(45)
    console = Path.home() / ".local/share/Steam/logs/console_log.txt"
    seen = console.stat().st_size if console.is_file() else 0
    started = time.time()
    subprocess.Popen(["steam", f"steam://rungameid/{game_id}"], env=desktop, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)

    def steam_log() -> str:
        try:
            with console.open("rb") as stream:
                stream.seek(seen)
                return stream.read().decode(errors="replace")
        except OSError:
            return ""

    def settled() -> bool:
        return any(log.is_file() and log.stat().st_mtime >= started - 1 for log in logs) or "waiting for user response" in steam_log()

    wait_until(settled, 240)
    loaded = any(log.is_file() and log.stat().st_mtime >= started - 1 for log in logs)
    text = next((log.read_text(errors="replace") for log in logs if log.is_file()), "")
    check.capture.lines += [f"STEAM {line}" for line in steam_log().splitlines() if "GameAction" in line or "Game process" in line][:20]
    waiting = "waiting for user response" in steam_log()
    check.case(f"Steam started the game and the mod wrote {', '.join(log.name for log in logs)}", loaded,
               "Steam is waiting for a dialog on screen" if waiting else f"no log after {round(time.time() - started)} s")
    check.capture.lines += [f"MODLOG {line}" for line in text.splitlines()[:15]]
    check.case("the mod's log", bool(text))
    if loaded:
        time.sleep(40)
        if shutil.which("spectacle"):
            shot = out / f"launch-{mod_id}.png"
            subprocess.run(["spectacle", "-b", "-n", "-f", "-o", str(shot)], env=desktop, timeout=60, capture_output=True)
            check.case(f"screenshot {shot.name}", shot.is_file())
    for sig in (signal.SIGTERM, signal.SIGKILL):
        for pid in steam_game_pids(app_id):
            try:
                os.kill(pid, sig)
            except OSError:
                pass
        if wait_until(lambda: not steam_game_pids(app_id), 30):
            break
    check.case("the game and its Wine have exited", not steam_game_pids(app_id), steam_game_pids(app_id))
    if installed:
        return
    removed = backend.call("set_mod_applied", mod_id, str(path), False)
    if removed.get("conflicting_files"):
        removed = backend.call("set_mod_applied", mod_id, str(path), False, None, False)
    if overrides:
        backend.launch("remove", app_id, mod_id, None, str(path))
    after = backend.launch("read", app_id, mod_id, None, str(path)) if overrides else ""
    left = sorted(p.name for p in path.iterdir())
    check.case("remove: the folder and the DLL overrides are as before", left == listing and after == before, {"new": sorted(set(left) - set(listing)), "gone": sorted(set(listing) - set(left)), "overrides": (before, after)}, (f"Mod remove completed: {mod_id}",))


def run_real(check: Check, backend) -> None:
    report = backend.call("scan_supported_games")
    games = report["supported_games"]
    check.case(f"scan: {len(games)} supported games, {report['steam_scan']['apps_scanned']} Steam apps", bool(games), report["warnings"])
    for warning in report["warnings"]:
        check.case(f"warning: {warning[:150]}", True)
    for g in games:
        line = f"{g['mod_id']} ({g.get('steam_app_id')}) {g['game_path']}"
        flags = [name for name in ("excluded", "needs_first_start", "native_build", "launch_wrapper", "matched_by_executable") if g.get(name)]
        target = ""
        if g.get("wine_dll_overrides") and not g.get("launch_wrapper") and sys.platform != "win32":
            info = backend.launch("info", str(g.get("steam_app_id", "")), g["mod_id"], game_path=g["game_path"])
            target = f"{info['bottle']['tool']}: {info['bottle']['name']}" if info["bottle"] else info["message"]
        check.case(f"{line} [{', '.join(flags)}] {target}".rstrip(), True)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("mode", choices=("fake", "real", "launch"))
    parser.add_argument("--mod", help="launch: the catalog id of the game's mod")
    parser.add_argument("--out", type=Path, default=Path.cwd())
    parser.add_argument("--pack", type=Path, help="fake: a pack made by --make-pack elsewhere (no repository here)")
    parser.add_argument("--make-pack", type=Path, help="only write the check's offline pack to this file")
    args = parser.parse_args()
    work = Path(tempfile.mkdtemp(prefix="aar-release-check-"))
    if args.make_pack:
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        from backend import plugin_root

        sys.path.insert(0, str(plugin_root()))
        print(make_pack(plugin_root(), args.make_pack.resolve()))
        return 0
    if args.mode == "launch" and not args.mod:
        parser.error("launch needs --mod")
    args.out.mkdir(parents=True, exist_ok=True)
    if args.mode == "fake":
        os.environ.pop("STEAM_COMPAT_CLIENT_INSTALL_PATH", None)
        if sys.platform != "win32":
            os.environ["HOME"] = str(work / "home")  # Steam, shortcuts and prefixes are found from the home folder.
    write(work / "data/settings.json", json.dumps({"offline_mode": True}))
    capture = Capture()
    logger = logging.getLogger("aar-release-check")
    logger.setLevel(logging.INFO)
    logger.addHandler(capture)
    sys.path.insert(0, str(Path(__file__).resolve().parent))
    from backend import DesktopBackend

    backend = DesktopBackend(work / "data", logger)
    check = Check(capture)
    started = time.time()
    try:
        if args.mode == "fake":
            run_fake(check, backend, work, args.pack and args.pack.resolve())
        elif args.mode == "launch":
            run_launch(check, backend, work, args.pack and args.pack.resolve(), args.mod, args.out.resolve())
        else:
            run_real(check, backend)
    except Exception as error:
        check.case("the run finished", False, repr(error))
    finally:
        backend.stop()
    version = json.loads((Path(backend._main.__file__).parent / "plugin.json").read_text(encoding="utf-8"))["version"]
    system = {"win32": "Windows", "darwin": "macOS"}.get(sys.platform, "Linux") + "-" + platform.machine()
    summary = {
        "mode": args.mode, "version": version, "system": system, "python": platform.python_version(),
        "host": platform.node(), "seconds": round(time.time() - started, 1),
        "passed": sum(case["ok"] for case in check.cases), "failed": sum(not case["ok"] for case in check.cases),
        "cases": check.cases,
    }
    args.out.mkdir(parents=True, exist_ok=True)
    stem = args.out / f"release-check-{args.mode}{'-' + args.mod if args.mod else ''}-{system}"
    stem.with_suffix(".json").write_text(json.dumps(summary, indent=2), encoding="utf-8")
    lines = [f"# Release check ({args.mode}): {version} on {system}", "", f"{summary['passed']} passed, {summary['failed']} failed, {summary['seconds']} s", ""]
    for case in check.cases:
        lines.append(f"- {'PASS' if case['ok'] else '**FAIL**'} {case['name']}" + (f": {case['detail']}" if case["detail"] else ""))
        lines += [f"  - `{line}`" for line in case["log"][-8:]]
    stem.with_suffix(".md").write_text("\n".join(lines) + "\n", encoding="utf-8")
    shutil.rmtree(work, ignore_errors=True)
    print(f"{summary['passed']} passed, {summary['failed']} failed -> {stem}.md")
    return 1 if summary["failed"] else 0


if __name__ == "__main__":
    sys.exit(main())
