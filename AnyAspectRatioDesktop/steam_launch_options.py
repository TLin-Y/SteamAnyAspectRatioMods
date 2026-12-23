"""Steam saves localconfig.vdf on exit, so it is written only while that Steam is closed."""
import copy
import os
import re
import subprocess
import sys
import time
from dataclasses import dataclass
from pathlib import Path

from helper.errors import PluginError
from scanner import steam_layout
from scanner.steam_library_scanner import _library_roots
from utils.steam_vdf import VdfParseError, parse_vdf, read_vdf

from backend import system_environment
from launch_setup import load_records, save_records

WRAPPER_FALLBACK = '[ -f "$0" ] && exec bash "$0" "$@"; exec "$@"'
COMMAND = "%command%"
APPS_PATH = ("UserLocalConfigStore", "Software", "Valve", "Steam", "apps")
STEAM_RUNNING = "Steam is running. Close Steam, then try again."
UNSAFE_WRITE = "The launch options could not be written to Steam's localconfig.vdf safely."
_FLATPAK = ".var/app/com.valvesoftware.Steam"
_TOKEN = re.compile(r'"((?:\\.|[^"\\])*)"|(\{|\})|//[^\r\n]*|([^\s{}"]+)')
_ASSIGNMENT = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*=")
_QUOTED = re.compile(r'(["\\$`])')


@dataclass(frozen=True)
class Token:
    raw: str
    value: str


def tokenize(options: str) -> list[Token]:
    tokens: list[Token] = []
    start = -1
    quote = ""
    escaped = False

    def push(end: int) -> None:
        nonlocal start
        if start < 0:
            return
        raw = options[start:end]
        value = ""
        inner = ""
        index = 0
        while index < len(raw):
            character = raw[index]
            if character == "\\" and inner != "'" and index + 1 < len(raw):
                value += raw[index + 1]
                index += 1
            elif inner:
                if character == inner:
                    inner = ""
                else:
                    value += character
            elif character in "'\"":
                inner = character
            else:
                value += character
            index += 1
        tokens.append(Token(raw, value))
        start = -1

    for index, character in enumerate(options):
        if start < 0:
            if character.isspace():
                continue
            start = index
        if escaped:
            escaped = False
        elif character == "\\" and quote != "'":
            escaped = True
        elif quote:
            if character == quote:
                quote = ""
        elif character in "'\"":
            quote = character
        elif character.isspace():
            push(index)
    if quote or escaped:
        raise PluginError("Current Steam launch options contain incomplete quoting and cannot be changed safely.")
    push(len(options))
    return tokens


def serialize(tokens: list[Token]) -> str:
    return " ".join(token.raw for token in tokens)


def wrapper_tokens(path: str) -> list[Token]:
    return [
        Token("/bin/bash", "/bin/bash"), Token("-c", "-c"),
        Token(f"'{WRAPPER_FALLBACK}'", WRAPPER_FALLBACK), Token('"' + _QUOTED.sub(r"\\\1", path) + '"', path),
    ]


def _prefix_length(tokens: list[Token]) -> int:
    index = 0
    while index < len(tokens) and _ASSIGNMENT.match(tokens[index].value):
        index += 1
    return index


def _without_wrapper(tokens: list[Token], wrapper: str) -> bool:
    expected = [token.value for token in wrapper_tokens(wrapper)]
    for index in range(len(tokens) - len(expected) + 1):
        if [token.value for token in tokens[index:index + len(expected)]] == expected:
            del tokens[index:index + len(expected)]
            return True
    return False


def merge_wrapper(options: str, wrapper: str, previous: str = "") -> tuple[str, bool, bool]:
    """(options, wrapper added, %command% added); a previous wrapper of another path is replaced."""
    tokens = tokenize(options)
    if previous and previous != wrapper:
        _without_wrapper(tokens, previous)
    if _without_wrapper(list(tokens), wrapper):
        return serialize(tokens), False, False
    prefix = _prefix_length(tokens)
    added = wrapper_tokens(wrapper)
    tokens[prefix:prefix] = added
    command_added = not any(token.value.lower() == COMMAND for token in tokens)
    if command_added:
        tokens.insert(prefix + len(added), Token(COMMAND, COMMAND))
    return serialize(tokens), True, command_added


def remove_owned(options: str, record: dict) -> tuple[str, bool]:
    tokens = tokenize(options)
    changed = bool(record.get("wrapper")) and _without_wrapper(tokens, record["wrapper"])
    if record.get("commandTokenAdded"):
        prefix = _prefix_length(tokens)
        if prefix < len(tokens) and tokens[prefix].value.lower() == COMMAND:
            rest = [token.value for position, token in enumerate(tokens) if position != prefix]
            if rest == [token.value for token in tokenize(record.get("original", ""))]:
                del tokens[prefix]
                changed = True
    return serialize(tokens), changed


@dataclass
class _Node:
    key_start: int
    open_end: int
    children: dict


def _parse_spans(text: str) -> _Node:
    tokens = []
    position = 0
    while position < len(text):
        match = _TOKEN.match(text, position)
        if match is None:
            if text[position].isspace():
                position += 1
                continue
            raise VdfParseError(f"Unexpected character at offset {position}")
        position = match.end()
        if not match.group(0).startswith("//"):
            tokens.append(match)

    def parse(index: int, node: _Node, nested: bool) -> int:
        while index < len(tokens):
            key = tokens[index]
            if key.group(2) == "}":
                if not nested:
                    raise VdfParseError("Unexpected closing brace")
                return index + 1
            if index + 1 >= len(tokens):
                raise VdfParseError("Value is missing")
            name = (key.group(1) if key.group(1) is not None else key.group(3) or "").lower()
            value = tokens[index + 1]
            if value.group(2) == "{":
                child = _Node(key.start(), value.end(), {})
                node.children[name] = child
                index = parse(index + 2, child, True)
            elif value.group(2) == "}":
                raise VdfParseError("Value is missing")
            else:
                node.children[name] = (value.start(), value.end())
                index += 2
        if nested:
            raise VdfParseError("Unclosed object")
        return index

    root = _Node(0, 0, {})
    parse(0, root, False)
    return root


def _indent(text: str, position: int) -> str:
    lead = text[text.rfind("\n", 0, position) + 1:position]
    return lead if not lead.strip() else ""


def _get(document: object, path: tuple[str, ...]) -> object:
    node = document
    for key in path:
        if not isinstance(node, dict):
            return None
        node = next((value for name, value in node.items() if name.lower() == key.lower()), None)
    return node


def options_in(document: dict, app_id: str) -> str:
    value = _get(document, (*APPS_PATH, app_id, "LaunchOptions"))
    return value if isinstance(value, str) else ""


def _without_options(document: dict, app_id: str) -> dict:
    stripped = copy.deepcopy(document)
    app = _get(stripped, (*APPS_PATH, app_id))
    if isinstance(app, dict):
        for name in [name for name in app if name.lower() == "launchoptions"]:
            del app[name]
        if not app:
            apps = _get(stripped, APPS_PATH)
            for name in [name for name in apps if name.lower() == app_id.lower()]:
                del apps[name]
    return stripped


def with_launch_options(text: str, app_id: str, options: str) -> str:
    node = _parse_spans(text)
    for key in APPS_PATH:
        node = node.children.get(key.lower()) if isinstance(node, _Node) else None
    if not isinstance(node, _Node):
        raise PluginError("Steam's localconfig.vdf has no apps section yet. Start the game once from Steam, then try again.")
    newline = "\r\n" if "\r\n" in text else "\n"
    app = node.children.get(app_id.lower())
    value = '"' + options.replace("\\", "\\\\").replace('"', '\\"') + '"'
    if isinstance(app, _Node) and isinstance(app.children.get("launchoptions"), tuple):
        start, end = app.children["launchoptions"]
        updated = text[:start] + value + text[end:]
    elif isinstance(app, _Node) and "launchoptions" not in app.children:
        indent = _indent(text, app.key_start) + "\t"
        updated = text[:app.open_end] + f'{newline}{indent}"LaunchOptions"\t\t{value}' + text[app.open_end:]
    elif app is None:
        indent = _indent(text, node.key_start) + "\t"
        block = f'{newline}{indent}"{app_id}"{newline}{indent}{{{newline}{indent}\t"LaunchOptions"\t\t{value}{newline}{indent}}}'
        updated = text[:node.open_end] + block + text[node.open_end:]
    else:
        raise PluginError(UNSAFE_WRITE)
    before, after = parse_vdf(text), parse_vdf(updated)
    if options_in(after, app_id) != options or _without_options(after, app_id) != _without_options(before, app_id):
        raise PluginError(UNSAFE_WRITE)
    return updated


def steam_root(game_path: str, home: Path) -> Path | None:
    game = Path(game_path).resolve()
    for relative in steam_layout.ROOTS:
        root = home / relative
        if root.is_dir() and any(game.is_relative_to(library.resolve()) for library in _library_roots(root)[0]):
            return root
    return None


def user_config(root: Path) -> Path:
    """The MostRecent account in loginusers.vdf, else the newest login."""
    try:
        users = read_vdf(root / "config/loginusers.vdf").get("users")
    except (OSError, UnicodeError, VdfParseError):
        users = None
    accounts = []
    if isinstance(users, dict):
        for steam_id, user in users.items():
            if steam_id.isdigit() and isinstance(user, dict):
                recent = str(_get(user, ("MostRecent",)) or "0") == "1"
                stamp = str(_get(user, ("timestamp",)) or "0")
                accounts.append((recent, int(stamp) if stamp.isdigit() else 0, int(steam_id) & 0xFFFFFFFF))
    for _, _, account in sorted(accounts, reverse=True):
        config = root / "userdata" / str(account) / "config/localconfig.vdf"
        if config.is_file():
            return config
    configs = sorted(root.glob("userdata/*/config/localconfig.vdf"))
    if len(configs) == 1:
        return configs[0]
    raise PluginError("Could not tell which Steam account's launch options to change. Start Steam and log in once, then try again.")


class SteamProcess:
    def __init__(self, root: Path, platform: str = sys.platform) -> None:
        self.root = root
        self.platform = platform
        self.flatpak = _FLATPAK in root.as_posix()

    def running(self) -> bool:
        root = self.root.resolve()
        if self.platform == "darwin":
            try:
                listing = subprocess.run(["ps", "-axo", "comm="], capture_output=True, text=True, timeout=10).stdout
            except (OSError, subprocess.TimeoutExpired):
                return True
            return any(Path(line.strip()).name == "steam_osx" and Path(line.strip()).is_relative_to(root) for line in listing.splitlines())
        try:
            links = list(Path("/proc").glob("[0-9]*/exe"))
        except OSError:
            return True
        for link in links:
            try:
                target = Path(os.readlink(link))
            except OSError:
                continue
            if target.name == "steam" and (self.flatpak or target.is_relative_to(root)):
                return True  # Flatpak's exe path is inside its sandbox, so any steam counts there.
        return False

    def quit(self, timeout: float = 60) -> None:
        if self.platform == "darwin":
            command = ["osascript", "-e", 'quit app "Steam"']
        elif self.flatpak:
            command = ["flatpak", "run", "com.valvesoftware.Steam", "-shutdown"]
        else:
            command = ["steam", "-shutdown"]
        try:
            subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=system_environment(), start_new_session=True)
        except OSError as error:
            raise PluginError(f"Could not close Steam: {error}") from error
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if not self.running():
                return
            time.sleep(0.5)
        raise PluginError("Steam did not close within a minute. Close Steam, then try again.")


class SteamLaunchOptions:
    def __init__(self, records_path: Path, platform: str = sys.platform, home: Path | None = None, process=SteamProcess) -> None:
        self._records_path = records_path
        self._platform = platform
        self._home = Path.home() if home is None else home
        self._process = process

    def _load(self) -> dict[str, dict]:
        return load_records(self._records_path, "launch-option")

    def _steam(self, game_path: str, record: dict | None = None) -> tuple[Path, Path]:
        root = steam_root(game_path, self._home)
        if root is None:
            raise PluginError("This game is not in a Steam library, so set the launch option where you start it.")
        saved = Path(record["config"]) if record and record.get("config") else None
        return root, saved if saved is not None and saved.is_file() else user_config(root)

    @staticmethod
    def _read(config: Path, app_id: str) -> str:
        try:
            return options_in(read_vdf(config), app_id)
        except (OSError, UnicodeError, VdfParseError) as error:
            raise PluginError(f"Could not read Steam's launch options ({config}): {error}") from error

    @staticmethod
    def _write(config: Path, app_id: str, options: str) -> None:
        try:
            raw = config.read_bytes()
            bom = b"\xef\xbb\xbf" if raw.startswith(b"\xef\xbb\xbf") else b""
            updated = with_launch_options(raw[len(bom):].decode("utf-8"), app_id, options)
            staged = config.with_name(config.name + ".anyaspectratio")
            staged.write_bytes(bom + updated.encode("utf-8"))
            os.chmod(staged, config.stat().st_mode & 0o7777)
            os.replace(staged, config)
        except (OSError, UnicodeError, VdfParseError) as error:
            raise PluginError(f"Could not write Steam's launch options ({config}): {error}") from error

    def _close_steam(self, root: Path, quit_steam: bool) -> None:
        process = self._process(root, self._platform)
        if process.running():
            if not quit_steam:
                raise PluginError(STEAM_RUNNING)
            process.quit()

    def _running(self, root: Path) -> bool:
        return self._process(root, self._platform).running()

    def read(self, app_id: str, game_path: str) -> str:
        return self._read(self._steam(game_path)[1], app_id)

    def prepare(self, record_key: str, app_id: str, game_path: str, wrapper: str) -> dict[str, object]:
        record = self._load().get(record_key) or {}
        root, config = self._steam(game_path, record)
        current = self._read(config, app_id)
        proposed = merge_wrapper(current, wrapper, record.get("wrapper", ""))[0]
        return {"currentOptions": current, "proposedOptions": proposed, "steamRunning": proposed != current and self._running(root)}

    def apply(self, record_key: str, app_id: str, game_path: str, wrapper: str, quit_steam: bool = False) -> dict[str, str]:
        records = self._load()
        existing = records.get(record_key)
        previous = (existing or {}).get("wrapper", "")
        root, config = self._steam(game_path, existing)
        current = self._read(config, app_id)
        merged, added, command_added = merge_wrapper(current, wrapper, previous)
        if merged == current and existing is None:
            return {"currentOptions": current, "updatedOptions": merged}
        if merged != current:
            self._close_steam(root, quit_steam)
            current = self._read(config, app_id)  # Steam saves its own copy when it closes.
            merged, added, command_added = merge_wrapper(current, wrapper, previous)
        records[record_key] = {
            "config": str(config),
            "original": (existing or {}).get("original", current),
            "wrapper": wrapper if added or previous == wrapper else "",
            "commandTokenAdded": bool((existing or {}).get("commandTokenAdded")) or command_added,
        }
        save_records(self._records_path, records)  # Before the write, so Remove can undo a write cut short.
        if merged != current:
            self._write(config, app_id, merged)
        return {"currentOptions": current, "updatedOptions": merged}

    def plan_remove(self, record_key: str, app_id: str, game_path: str) -> dict[str, bool]:
        record = self._load().get(record_key)
        if record is None:
            return {"steamRunning": False}
        root, config = self._steam(game_path, record)
        current = self._read(config, app_id)
        return {"steamRunning": remove_owned(current, record)[0] != current and self._running(root)}

    def remove(self, record_key: str, app_id: str, game_path: str, quit_steam: bool = False) -> dict[str, object]:
        records = self._load()
        record = records.get(record_key)
        root, config = self._steam(game_path, record)
        current = self._read(config, app_id)
        if record is None:
            return {"hadRecord": False, "changed": False, "currentOptions": current, "updatedOptions": current}
        updated, changed = remove_owned(current, record)
        if updated != current:
            self._close_steam(root, quit_steam)
            current = self._read(config, app_id)
            updated, changed = remove_owned(current, record)
            if updated != current:
                self._write(config, app_id, updated)
        del records[record_key]
        save_records(self._records_path, records)
        return {"hadRecord": True, "changed": changed, "currentOptions": current, "updatedOptions": updated}
