"""Where a mod's Wine DLL overrides go on each desktop OS.

Windows needs none. On macOS they go into the prefix-wide registry key, which covers every exe of the game
like a WINEDLLOVERRIDES launch option. NotProton gives each game its own prefix (steamapps/compatdata/<app id>/pfx);
a CrossOver/Whisky bottle is shared, so each game owns only the DLLs it set. On Linux they go into the game's
own Proton prefix (steamapps/compatdata/<app id>/pfx), written straight into its user.reg while the game is closed.
"""
import contextlib
import json
import os
import re
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass
from pathlib import Path, PureWindowsPath

from helper.errors import PluginError
from helper.platform_hooks import game_running
from scanner import steam_layout
from scanner.steam_library_scanner import _library_roots
from utils.steam_vdf import VdfParseError, read_vdf

from backend import system_environment

MODES = {"n": "native", "b": "builtin"}
_REG_VALUE = re.compile(r"^\s+(\S+)\s+REG_SZ\s+(.*?)\s*$")
_APPLICATION_FOLDERS = ("Applications", "/Applications")  # Per user, then system wide.
_PREVIEW_BOTTLE = re.compile(r'^\s*"Preview"\s*=\s*"1"', re.MULTILINE)
_ARM64_BOTTLE = re.compile(r'^\s*"WineArch"\s*=\s*"arm64"', re.MULTILINE)
_CROSSOVER_WINE = "Contents/SharedSupport/CrossOver/bin/wine"
_WHISKY_WINE = "Library/Application Support/com.isaacmarovitz.Whisky/Libraries/Wine/bin/wine64"
_NOTPROTON_RUNNERS = "Library/Application Support/notproton/runners"
STEAM_MANUAL = (
    "This app cannot change Steam launch options for this game. "
    "Set them in Steam: right-click the game > Properties > General > Launch Options."
)
NOTPROTON_NOT_SET_UP = "Start this game once first, then apply the mod again."
PREFIX_NOT_SET_UP = "Start this game once in Steam, then open the Games tab again."
GAME_RUNNING = "Close the game first, then try again."
_REG_ENTRY = re.compile(r'^"((?:[^"\\]|\\.)*)"="((?:[^"\\]|\\.)*)"$')
_FILETIME_OFFSET = 11644473600
KEY = r"HKCU\Software\Wine\DllOverrides"


def load_records(path: Path, kind: str) -> dict[str, dict]:
    try:
        return json.loads(path.read_text(encoding="utf-8"))
    except FileNotFoundError:
        return {}
    except (OSError, ValueError) as error:
        raise PluginError(f"Saved {kind} records are unreadable: {error}") from error


def save_records(path: Path, records: dict[str, dict]) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    staged = path.with_suffix(".tmp")
    staged.write_text(json.dumps(records, indent=2, sort_keys=True), encoding="utf-8")
    os.replace(staged, path)


def parse_overrides(groups: list[str]) -> dict[str, str]:
    """Groups such as "d3d9,dinput8=n,b" as {dll: "native,builtin"}; modes may also be spelled out."""
    spelled = {name: name for name in MODES.values()}
    overrides: dict[str, str] = {}
    for group in groups:
        dlls, separator, modes = group.partition("=")
        values = [MODES.get(mode.strip().lower()) or spelled.get(mode.strip().lower()) for mode in modes.split(",")]
        names = [dll.strip().lower() for dll in dlls.split(",")]
        if not separator or not all(names) or not all(values):
            raise PluginError(f"Invalid Wine DLL override: {group.strip()} (use the form dinput8=n,b)")
        for dll in names:
            overrides[dll] = ",".join(values)
    return overrides


def parse_override_text(text: str) -> dict[str, str]:
    """What the user typed, in launch-option form: "dinput8=n,b;winmm=n,b". Empty means none."""
    return parse_overrides([group for group in text.split(";") if group.strip()])


def describe(values: dict[str, str]) -> str:
    short = {name: letter for letter, name in MODES.items()}
    return ";".join(
        f"{dll}={','.join(short[mode] for mode in value.split(','))}" if set(value.split(",")) <= short.keys()
        else f"{dll}={value}"
        for dll, value in sorted(values.items())
    )


@dataclass(frozen=True)
class Bottle:
    prefix: Path
    command: tuple[str, ...]
    environment: tuple[tuple[str, str], ...] = ()
    tool: str = "Wine"
    label: str = ""

    @property
    def name(self) -> str:
        return self.label or self.prefix.name

    def reg(self, *args: str) -> subprocess.CompletedProcess:
        environment = {**system_environment(), **dict(self.environment)}
        # stderr goes to a file: Wine's background processes inherit it and would hold a pipe open for seconds.
        with tempfile.TemporaryFile() as errors:
            try:
                result = subprocess.run(
                    [*self.command, "reg", *args], stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=errors,
                    text=True, errors="replace", env=environment, timeout=60,
                )
            except (OSError, subprocess.TimeoutExpired) as error:
                raise PluginError(f"Could not run Wine for the bottle {self.name}: {error}") from error
            errors.seek(0)
            result.stderr = errors.read().decode(errors="replace")
        return result

    def read(self, key: str) -> dict[str, str]:
        result = self.reg("query", key)
        if result.returncode != 0:
            return {}  # The key does not exist yet.
        return {
            match[1].lower(): match[2]
            for line in result.stdout.splitlines()
            if (match := _REG_VALUE.match(line))
        }

    def write(self, key: str, name: str, value: str | None) -> None:
        args = ("add", key, "/v", name, "/d", value, "/f") if value is not None else ("delete", key, "/v", name, "/f")
        result = self.reg(*args)
        if result.returncode != 0:
            detail = (result.stderr or result.stdout).strip().splitlines()
            raise PluginError(f"Wine could not update {name} in the bottle {self.name}: {detail[-1] if detail else result.returncode}")


def _unescape(text: str) -> str:
    return re.sub(r"\\(.)", r"\1", text)


def _escape(text: str) -> str:
    return text.replace("\\", "\\\\").replace('"', '\\"')


@dataclass(frozen=True)
class ProtonPrefix:
    """A Proton game's own prefix. Proton's Wine cannot run outside Steam, so its user.reg is edited directly."""

    prefix: Path
    app_id: str
    game_path: str
    label: str = ""
    tool: str = "Proton"

    @property
    def name(self) -> str:
        return self.label or self.prefix.parent.name

    @property
    def registry(self) -> Path:
        return self.prefix / "user.reg"

    @staticmethod
    def _header(key: str) -> str:
        return "[" + key.removeprefix("HKCU\\").replace("\\", "\\\\") + "]"

    def _lines(self) -> list[str]:
        try:
            return self.registry.read_text(encoding="utf-8", errors="surrogateescape").split("\n")
        except OSError as error:
            raise PluginError(f"Could not read the Proton prefix of {self.name}: {error}") from error

    def _section(self, lines: list[str], key: str) -> tuple[int, int] | None:
        header = self._header(key).lower()
        for start, line in enumerate(lines):
            lowered = line.lower()
            if lowered == header or lowered.startswith(header + " "):
                end = start + 1
                while end < len(lines) and not lines[end].startswith("["):
                    end += 1
                return start, end
        return None

    @staticmethod
    def _entry(line: str) -> tuple[str, str] | None:
        match = _REG_ENTRY.match(line.rstrip("\r"))
        return (_unescape(match[1]).lower(), _unescape(match[2])) if match else None

    def read(self, key: str) -> dict[str, str]:
        lines = self._lines()
        found = self._section(lines, key)
        if found is None:
            return {}
        return dict(entry for line in lines[found[0] + 1:found[1]] if (entry := self._entry(line)))

    def write(self, key: str, name: str, value: str | None) -> None:
        if game_running(self.app_id, self.game_path):
            raise PluginError(GAME_RUNNING)  # Wine writes its registry back when the game exits.
        lines = self._lines()
        line = None if value is None else f'"{_escape(name)}"="{_escape(value)}"'
        found = self._section(lines, key)
        if found is None:
            if line is None:
                return
            while lines and not lines[-1].strip():
                lines.pop()
            now = int(time.time())
            lines += ["", f"{self._header(key)} {now}", f"#time={(now + _FILETIME_OFFSET) * 10_000_000:x}", line, ""]
        else:
            start, end = found
            index = next((
                at for at in range(start + 1, end)
                if (entry := self._entry(lines[at])) and entry[0] == name.lower()
            ), None)
            if index is not None and line is None:
                del lines[index]
            elif index is not None:
                lines[index] = line
            elif line is not None:
                last = end
                while last > start + 1 and not lines[last - 1].strip():
                    last -= 1
                lines.insert(last, line)
        staged = self.registry.with_name("user.reg.anyaspectratio")
        try:
            staged.write_bytes("\n".join(lines).encode("utf-8", errors="surrogateescape"))
            os.replace(staged, self.registry)
        except OSError as error:
            with contextlib.suppress(OSError):
                staged.unlink(missing_ok=True)
            raise PluginError(f"Could not update the Proton prefix of {self.name}: {error}") from error


@dataclass(frozen=True)
class GamePrefix:
    prefix: Path
    steam_data: Path | None = None  # compatdata/<app id>: Steam made the prefix through a compatibility tool.


def steam_app_id(game: Path, app_id: str | None = None) -> str | None:
    """The Steam app id a game's prefix is named after: the scan's (games and non-Steam shortcuts), else its manifest's."""
    if app_id and app_id.isdigit():
        return app_id
    steamapps = game.parent.parent
    if game.parent.name == "common" and steamapps.name == "steamapps":
        return _app_id(steamapps.parent, game.name)
    return None


def find_prefix(game: Path, home: Path, platform: str, app_id: str | None) -> GamePrefix | None:
    """A game's Wine prefix on Linux or macOS, best match first:
    1. compatdata/<app id> in any Steam library (Proton, NotProton; Steam games and non-Steam shortcuts),
    2. the prefix the game is installed in (CrossOver and Whisky bottles, Lutris, Heroic, Bottles...),
    3. the prefix of a Windows Steam whose library holds the game (a bottle's Steam with libraries on other drives).
    A prefix counts once it has a user.reg: Wine writes it on its first start.
    """
    roots = [*(home / root for root in steam_layout.ROOTS if (home / root).is_dir()), *steam_layout.system_roots(platform, home)]
    libraries = {root: _library_roots(root)[0] for root in roots}
    if app_id:
        own = [game.parent.parent] if game.parent.name == "common" else []
        for steamapps in dict.fromkeys([*own, *(library / "steamapps" for found in libraries.values() for library in found)]):
            data = steamapps / "compatdata" / app_id
            if (data / "pfx/user.reg").is_file():
                return GamePrefix(data / "pfx", data)
    inside = steam_layout.wine_prefix(game)
    if inside is not None and (inside / "user.reg").is_file():
        return GamePrefix(inside)
    resolved = game.resolve()
    for root, found in libraries.items():
        host = steam_layout.wine_prefix(root)
        if host is not None and (host / "user.reg").is_file() and any(resolved.is_relative_to(library.resolve()) for library in found):
            return GamePrefix(host)
    return None


def prefix_missing(game_path: str, app_id: str, home: Path) -> bool:
    """Linux: a Steam game or shortcut whose prefix Proton has not made yet."""
    game = Path(game_path)
    steam_id = steam_app_id(game, app_id)
    return steam_id is not None and find_prefix(game, home, "linux", steam_id) is None


def _bottle_config(prefix: Path) -> str:
    try:
        return (prefix / "cxbottle.conf").read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""


def crossover_edition(prefix: Path) -> str:
    """"CrossOver Preview" for a bottle that Preview made (its cxbottle.conf says so), else "CrossOver"."""
    return "CrossOver Preview" if _PREVIEW_BOTTLE.search(_bottle_config(prefix)) else "CrossOver"


def runtime_label(game_path: str, app_id: str, native: bool, home: Path, platform: str) -> str:
    """The engine that runs the game: its native build, or Wine for a Windows build, CrossArch when that Wine is arm64."""
    if native:
        return "macOS" if platform == "darwin" else "Linux"
    game = Path(game_path)
    steam_id = steam_app_id(game, app_id)
    found = find_prefix(game, home, platform, steam_id)
    if platform != "darwin":
        return "Wine" if found or steam_id else ""
    if found is None:
        if any(game.glob("*.app")):
            return "macOS"
        if not ((home / _NOTPROTON_RUNNERS).is_dir() and game.parent.name == "common" and game.parent.parent.name == "steamapps"):
            return ""
        runner = notproton_runner(home, steam_id or "")
        return "CrossArch" if runner and runner[1] else "Wine"
    if found.steam_data is not None:
        runner = notproton_runner(home, found.steam_data.name, found.steam_data)
        return "CrossArch" if runner and runner[1] else "Wine"
    if found.prefix.parent.parent.name == "CrossOver" and _ARM64_BOTTLE.search(_bottle_config(found.prefix)):
        return "CrossArch"
    return "Wine"


def _crossover_command(prefix: Path, home: Path, edition: str) -> tuple[str, ...] | None:
    for folder in _APPLICATION_FOLDERS:
        wine = home / folder / f"{edition}.app" / _CROSSOVER_WINE  # An absolute folder replaces home.
        if wine.is_file():
            return (str(wine), "--bottle", prefix.name)
    return None


def bottle_for(steam_root: Path, home: Path) -> Bottle | None:
    prefix = steam_layout.wine_prefix(steam_root)
    if prefix is None:
        return None
    if prefix.parent.parent.name == "CrossOver":
        edition = crossover_edition(prefix)
        command = _crossover_command(prefix, home, edition)
        if command is None:
            raise PluginError(f"The bottle {prefix.name} belongs to {edition}, and {edition}.app was not found in Applications.")
        return Bottle(prefix, command, tool=edition)
    whisky = home / _WHISKY_WINE
    if "com.isaacmarovitz.Whisky" in prefix.parts and whisky.is_file():
        return Bottle(prefix, (str(whisky),), (("WINEPREFIX", str(prefix)),), "Whisky")
    return Bottle(prefix, ("wine",), (("WINEPREFIX", str(prefix)),))


def _app_id(library: Path, install_dir: str) -> str | None:
    for manifest in steam_layout.manifests(library):
        try:
            state = read_vdf(manifest).get("AppState")
        except (OSError, UnicodeError, VdfParseError):
            continue
        if isinstance(state, dict) and state.get("installdir") == install_dir:
            return steam_layout.manifest_app_id(manifest)
    return None


def _first_word(path: Path) -> str:
    try:
        words = path.read_text(encoding="utf-8").split()
    except OSError:
        return ""
    return words[0] if words else ""


def notproton_runner(home: Path, app_id: str, data: Path | None = None) -> tuple[Path, bool] | None:
    """NotProton's CrossOver for the game and whether it runs arm64, chosen as NotProton's run script does."""
    steam = home / "Library/Application Support/Steam"
    try:
        config = read_vdf(steam / "config/config.vdf")
    except (OSError, UnicodeError, VdfParseError):
        config = {}
    mapping = _get_ci(config, ("InstallConfigStore", "Software", "Valve", "Steam", "CompatToolMapping"))
    entry = (mapping.get(app_id) or mapping.get("0")) if isinstance(mapping, dict) else None
    tool = steam / "compatibilitytools.d" / str(_get_ci(entry, ("name",)) or "")
    has_tool = isinstance(entry, dict) and (tool / "flavor").is_file()
    flavor = _first_word(tool / "flavor") if has_tool else ""
    build = (_first_word(tool / "build") if has_tool else "") or (_first_word(data / "notproton-build") if data else "")
    if not build:
        return None
    root = home / _NOTPROTON_RUNNERS / f"crossover-{build}" / "CrossOver"
    arm64 = flavor != "rosetta" and (root / "lib/wine/aarch64-unix/wine.app/Contents/MacOS/wine").is_file() \
        and (root / "bin/wineserver-arm64").is_file()
    return root, arm64


def _get_ci(node: object, path: tuple[str, ...]) -> object:
    for key in path:
        if not isinstance(node, dict):
            return None
        node = next((value for name, value in node.items() if name.lower() == key.lower()), None)
    return node


def notproton_bottle(data: Path, home: Path, name: str) -> Bottle:
    """A prefix macOS Steam made through NotProton (data = compatdata/<app id>), driven by NotProton's own CrossOver."""
    runners = home / _NOTPROTON_RUNNERS
    runner = notproton_runner(home, data.name, data)
    if runner is None:
        raise PluginError(NOTPROTON_NOT_SET_UP if runners.is_dir() else STEAM_MANUAL)
    root, arm64 = runner
    if arm64:
        loader, server, unix = root / "lib/wine/aarch64-unix/wine.app/Contents/MacOS/wine", root / "bin/wineserver-arm64", "aarch64-unix"
    else:
        loader, unix = root / "lib/wine/x86_64-unix/wine", "x86_64-unix"
        server = root / "bin/wineserver" if (root / "bin/wineserver").is_file() else root / "bin/wineserver-x86"
    if not (loader.is_file() and server.is_file()):
        raise PluginError(f"NotProton's Wine for {root.parent.name} was not found in {runners}. Start the game once with NotProton.")
    prefix = data / "pfx"
    environment = (
        ("WINEPREFIX", str(prefix)), ("WINESERVER", str(server)),
        ("WINEDLLPATH", f"{root}/lib/wine/x86_64-windows:{root}/lib/wine/{unix}"), ("WINEDEBUG", "-all"),
    )
    return Bottle(prefix, (str(loader),), environment, "NotProton", name)


class LaunchSetup:
    """Owns the DLL overrides this app added, so removing a mod restores exactly what was there before."""

    def __init__(self, records_path: Path, platform: str = sys.platform, home: Path | None = None) -> None:
        self._records_path = records_path
        self._platform = platform
        self._home = Path.home() if home is None else home

    def _bottle(self, game_path: str, record_key: str) -> Bottle | ProtonPrefix:
        """Where this game's overrides go: the prefix find_prefix picks, driven the way this OS can."""
        linux = self._platform.startswith("linux")
        if not linux and self._platform != "darwin":
            raise PluginError(STEAM_MANUAL)
        game = Path(game_path)
        app_id = steam_app_id(game, record_key.partition(":")[0])
        found = find_prefix(game, self._home, self._platform, app_id)
        if found is None:
            if app_id is None:
                raise PluginError(STEAM_MANUAL)
            raise PluginError(PREFIX_NOT_SET_UP if linux else NOTPROTON_NOT_SET_UP if (self._home / _NOTPROTON_RUNNERS).is_dir() else STEAM_MANUAL)
        if linux:
            return ProtonPrefix(found.prefix, app_id or "", game_path, game.name, "Proton" if found.steam_data else "Wine")
        if found.steam_data is not None:
            return notproton_bottle(found.steam_data, self._home, game.name)
        bottle = bottle_for(found.prefix / "drive_c", self._home)
        if bottle is None:
            raise PluginError(STEAM_MANUAL)
        return bottle

    @staticmethod
    def _key(executable_path: str) -> str:
        exe = PureWindowsPath(executable_path).name if "\\" in executable_path else Path(executable_path).name
        if not exe:
            raise PluginError("The game's executable is unknown, so its Wine overrides cannot be set.")
        return rf"HKCU\Software\Wine\AppDefaults\{exe}\DllOverrides"

    def _load(self) -> dict[str, dict]:
        return load_records(self._records_path, "Wine override")

    def _save(self, records: dict[str, dict]) -> None:
        save_records(self._records_path, records)

    @staticmethod
    def _copy_key(records: dict, record_key: str, bottle: Bottle) -> str:
        """Each bottle's copy of a game keeps its own record; one saved before this keeps its plain key."""
        copy = f"|{bottle.prefix}"
        saved = records.get(record_key)
        if record_key.endswith(copy) or (saved is not None and saved.get("prefix", str(bottle.prefix)) == str(bottle.prefix)):
            return record_key
        return record_key + copy

    def _record(self, bottle: Bottle, record_key: str, game_path: str, executable_path: str) -> tuple[dict, dict]:
        if "key" not in self._load().get(record_key, {"key": KEY}):
            self.remove(record_key, game_path, executable_path)
        records = self._load()
        record = records.setdefault(record_key, {"key": KEY, "prefix": str(bottle.prefix), "previous": {}, "added": {}})
        record.setdefault("needs", {})
        return records, record

    @staticmethod
    def _view(bottle: Bottle, record: dict, groups: list[str]) -> dict[str, str]:
        names = parse_overrides(groups).keys() | record.get("needs", {}).keys() | record.get("added", {}).keys()
        return {dll: value for dll, value in bottle.read(KEY).items() if dll in names}

    def _add(self, bottle: Bottle, records: dict, record: dict, wanted: dict[str, str]) -> None:
        current = bottle.read(KEY)
        record["needs"].update(wanted)
        self._save(records)
        for dll, value in sorted(wanted.items()):
            if current.get(dll) == value:
                continue
            record["previous"].setdefault(dll, current.get(dll))
            record["added"][dll] = value
            # Recorded first: a crash after the write still lets Remove undo it.
            self._save(records)
            bottle.write(KEY, dll, value)

    @staticmethod
    def _release(bottle: Bottle, records: dict, record_key: str, dll: str, current: dict, key: str, delete: bool) -> bool:
        record = records[record_key]
        record.get("needs", {}).pop(dll, None)
        value, previous = record["added"].pop(dll, None), record["previous"].pop(dll, None)
        if value is None and not delete:
            return False
        value = value or current.get(dll)
        if current.get(dll) != value:
            return False  # Changed by the user since; theirs to keep.
        heir = next((
            other for name, other in records.items()
            if name != record_key and other.get("key") == key and other.get("prefix") == record.get("prefix")
            and other.get("needs", {}).get(dll) == value
        ), None)
        if heir is not None:
            heir["previous"].setdefault(dll, previous)
            heir["added"][dll] = value
            return False
        bottle.write(key, dll, previous)
        return True

    def info(self, record_key: str, game_path: str, groups: list[str]) -> dict[str, object]:
        required = parse_overrides(groups)
        try:
            bottle = self._bottle(game_path, record_key)
            records = self._load()
            current = describe(self._view(bottle, records.get(self._copy_key(records, record_key, bottle), {}), groups))
        except PluginError as error:  # No prefix yet, or its Wine can't run here: the message says what to do.
            return {"bottle": None, "message": str(error), "required": describe(required)}
        return {"bottle": {"name": bottle.name, "tool": bottle.tool}, "current": current, "required": describe(required)}

    def _saved(self, bottle: Bottle, record_key: str) -> dict:
        records = self._load()
        return records.get(self._copy_key(records, record_key, bottle), {})

    def read(self, record_key: str, game_path: str, groups: list[str]) -> str:
        bottle = self._bottle(game_path, record_key)
        return describe(self._view(bottle, self._saved(bottle, record_key), groups))

    def prepare(self, record_key: str, game_path: str, groups: list[str]) -> dict[str, object]:
        bottle = self._bottle(game_path, record_key)
        current = self._view(bottle, self._saved(bottle, record_key), groups)
        return {"currentOptions": describe(current), "proposedOptions": describe({**current, **parse_overrides(groups)})}

    def set_overrides(self, record_key: str, game_path: str, executable_path: str, text: str, groups: list[str]) -> str:
        """Make the game's overrides exactly what the user typed."""
        wanted = parse_override_text(text)
        bottle = self._bottle(game_path, record_key)
        record_key = self._copy_key(self._load(), record_key, bottle)
        records, record = self._record(bottle, record_key, game_path, executable_path)
        shown = self._view(bottle, record, groups)
        for dll in sorted(shown.keys() - wanted.keys()):
            self._release(bottle, records, record_key, dll, shown, KEY, delete=True)
        self._add(bottle, records, record, wanted)
        return describe(wanted)

    def apply(self, record_key: str, game_path: str, executable_path: str, groups: list[str]) -> dict[str, str]:
        bottle = self._bottle(game_path, record_key)
        record_key = self._copy_key(self._load(), record_key, bottle)
        records, record = self._record(bottle, record_key, game_path, executable_path)
        current = self._view(bottle, record, groups)
        wanted = parse_overrides(groups)
        self._add(bottle, records, record, wanted)
        return {"currentOptions": describe(current), "updatedOptions": describe({**current, **wanted})}

    def remove(self, record_key: str, game_path: str, executable_path: str) -> dict[str, object]:
        bottle = self._bottle(game_path, record_key)
        records = self._load()
        record_key = self._copy_key(records, record_key, bottle)
        record = records.get(record_key)
        if record is None:
            return {"hadRecord": False, "changed": False, "currentOptions": "", "updatedOptions": ""}
        key = record.get("key") or self._key(executable_path)
        everything = bottle.read(key)
        names = record.get("needs", {}).keys() | record["added"].keys()
        current = {dll: value for dll, value in everything.items() if dll in names}
        updated = dict(current)
        for dll in sorted(record["added"]):
            previous = record["previous"].get(dll)
            if self._release(bottle, records, record_key, dll, everything, key, delete=False):
                if previous is None:
                    updated.pop(dll, None)
                else:
                    updated[dll] = previous
        del records[record_key]
        self._save(records)
        return {
            "hadRecord": True, "changed": updated != current,
            "currentOptions": describe(current), "updatedOptions": describe(updated),
        }
