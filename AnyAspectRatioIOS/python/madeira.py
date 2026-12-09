"""Madeira (github.com/willfaust/Madeira) and its forks (BCD, ...), Wine game apps for iOS, seen from a sibling
LiveContainer guest.

A Steam game lives in the app's prefix (Documents/wine/drive_c/...). The app keeps per-game settings in
Library/Application Support/GameConfigs/<FNV-1a 64 of the lowercased "C:\\<relativePath>">.cfg, "key = value"
lines with the last line winning; its library (Documents/<prefix>-library.json: madeira, bcd, ...) holds each
game's resolution, and Documents/<prefix>.cfg is its global settings file.
"""
import json
import math
import os
import plistlib
from dataclasses import dataclass
from pathlib import Path

LIBRARY_SUFFIX = "-library.json"
CONFIGS = "Library/Application Support/GameConfigs"
OVERRIDES_KEY = "env.WINEDLLOVERRIDES"
# SDL2 games skip an XInput-only pad while SDL's raw-input driver is on, and Madeira offers no raw-input pad.
SDL_RAWINPUT_KEY = "env.SDL_JOYSTICK_RAWINPUT"
# The app's default size: the screen's shape at 1280x720's pixel count; a size within 1.5% of the shape fills the screen.
DEFAULT_PIXELS = 1280 * 720
LIGHT_PIXELS = 944 * 656
FILL_TOLERANCE = 0.015
SCREEN_ENVIRONMENT = "AAR_SCREEN_POINTS"
MODES = {"n": "native", "b": "builtin"}
SHORT = {name: letter for letter, name in MODES.items()}


def fnv1a64(text: str) -> int:
    value = 0xCBF29CE484222325
    for byte in text.encode("utf-8"):
        value = ((value ^ byte) * 0x100000001B3) & 0xFFFFFFFFFFFFFFFF
    return value


def _rounded(value: float) -> int:
    return math.floor(value + 0.5)


def screen_aspect(environment=os.environ) -> float:
    width, _, height = environment.get(SCREEN_ENVIRONMENT, "").partition("x")
    try:
        long, short = sorted((float(width), float(height)), reverse=True)
    except ValueError:
        return 4 / 3
    return long / short if short > 0 else 4 / 3


def shape(aspect: float, pixels: int) -> tuple[int, int]:
    """The screen's shape at about this pixel count, both sides multiples of 8 (BCD's ResolutionChoices.shape)."""
    height = _rounded(math.sqrt(pixels / aspect) / 8) * 8
    return _rounded(height * aspect / 8) * 8, height


def fills(width: int, height: int, aspect: float) -> bool:
    return height > 0 and abs(width / height / aspect - 1) < FILL_TOLERANCE


def _parse_size(text: object) -> tuple[int, int] | None:
    width, _, height = str(text or "").lower().partition("x")
    return (int(width), int(height)) if width.isdigit() and height.isdigit() and int(height) > 0 else None


@dataclass(frozen=True)
class Install:
    documents: Path
    prefix: str
    name: str

    @property
    def library(self) -> Path:
        return self.documents / f"{self.prefix}{LIBRARY_SUFFIX}"

    @property
    def global_config(self) -> Path:
        return self.documents / f"{self.prefix}.cfg"

    def entries(self) -> list[dict]:
        try:
            entries = json.loads(self.library.read_text(encoding="utf-8")).get("entries", [])
        except (OSError, ValueError, AttributeError):
            return []
        return [entry for entry in entries if isinstance(entry, dict)] if isinstance(entries, list) else []


def _app_name(container: Path) -> str | None:
    """The display name LiveContainer's app record gives the guest that owns this data container."""
    applications = container.parent.parent.parent / "Applications"
    for bundle in sorted(applications.glob("*.app")):
        try:
            record = plistlib.loads((bundle / "LCAppInfo.plist").read_bytes())
            info = plistlib.loads((bundle / "Info.plist").read_bytes())
        except (OSError, plistlib.InvalidFileException):
            continue
        folders = [record.get("LCDataUUID")] + [entry.get("folderName") for entry in record.get("LCContainers", [])]
        if container.name in folders:
            return info.get("CFBundleDisplayName") or info.get("CFBundleName")
    return None


def install_at(documents: Path) -> Install | None:
    for library in sorted(documents.glob(f"*{LIBRARY_SUFFIX}")):
        prefix = library.name[: -len(LIBRARY_SUFFIX)]
        if prefix and _is_library(library):
            fallback = prefix.upper() if len(prefix) <= 3 else prefix.capitalize()
            return Install(documents, prefix, _app_name(documents.parent) or fallback)
    return None


def _is_library(library: Path) -> bool:
    try:
        return isinstance(json.loads(library.read_text(encoding="utf-8")).get("entries"), list)
    except (OSError, ValueError, AttributeError):
        return False


@dataclass(frozen=True)
class Game:
    install: Install
    relative_path: str
    resolution: tuple[int, int] | None

    @property
    def config(self) -> Path:
        windows = "C:\\" + self.relative_path.replace("/", "\\")
        return self.install.documents.parent / CONFIGS / f"{fnv1a64(windows.lower()):016x}.cfg"


def find_game(game_path: Path) -> Game | None:
    parts = game_path.parts
    lowered = [part.lower() for part in parts]
    if "drive_c" not in lowered:
        return None
    drive = lowered.index("drive_c")
    relative = "/".join(parts[drive + 1:])
    install = next((found for index in range(drive, 0, -1) if (found := install_at(Path(*parts[:index])))), None)
    if install is None or not relative:
        return None
    entry = next((item for item in install.entries()
                  if str(item.get("relativePath", "")).casefold() == relative.casefold()), {})
    return Game(install, entry.get("relativePath") or relative, _parse_size(entry.get("resolution")))


def game_resolution(game: Game | None, default: tuple[int, int], aspect: float) -> tuple[int, int]:
    """The screen's shape, at most BCD's pixel count for the game (its own size when that already fills the screen)."""
    if game is None:
        return shape(aspect, default[0] * default[1])
    size = game.resolution or shape(aspect, DEFAULT_PIXELS)
    return size if fills(*size, aspect) else shape(aspect, size[0] * size[1])


def resolution_mismatch(game: Game | None, aspect: float) -> dict[str, str]:
    if game is None or game.resolution is None or fills(*game.resolution, aspect):
        return {}
    return {"emulator": game.install.name, "resolution": "{}x{}".format(*game.resolution)}


def _entries(line: str) -> list[tuple[list[str], str]]:
    entries = []
    for entry in line.split(";"):
        names, separator, mode = entry.partition("=")
        dlls = [name.strip().lower() for name in names.split(",") if name.strip()]
        if dlls:
            entries.append((dlls, mode.strip() if separator else ""))
    return entries


def _long(mode: str) -> str:
    return ",".join(MODES.get(part.strip().lower(), part.strip().lower()) for part in mode.split(",")) if mode else ""


def _short(value: str) -> str:
    return ",".join(SHORT.get(part, part) for part in value.split(",")) if value else ""


def _lines(config: Path) -> list[str]:
    try:
        return config.read_text(encoding="utf-8").splitlines()
    except FileNotFoundError:
        return []


def _line_index(lines: list[str], key: str) -> int | None:
    matches = [index for index, line in enumerate(lines)
               if not line.lstrip().startswith("#") and line.partition("=")[0].strip() == key]
    return matches[-1] if matches else None


def get_value(config: Path, key: str) -> str | None:
    lines = _lines(config)
    index = _line_index(lines, key)
    return None if index is None else lines[index].partition("=")[2].strip()


def set_value(config: Path, key: str, value: str | None) -> None:
    """Sets the key's last line (or appends one); None deletes that line. Other lines stay as written."""
    lines = _lines(config)
    index = _line_index(lines, key)
    if value is None:
        if index is None:
            return
        del lines[index]
    elif index is None:
        lines.append(f"{key} = {value}")
    else:
        lines[index] = f"{key} = {value}"
    config.parent.mkdir(parents=True, exist_ok=True)
    staged = config.with_suffix(".aar-tmp")
    staged.write_text("".join(f"{item}\n" for item in lines), encoding="utf-8")
    os.replace(staged, config)


def installs(home: Path) -> list[Install]:
    """Each Madeira-family app among the other LiveContainer guests (home is .../Data/Application/<uuid>)."""
    if home.parent.name != "Application" or home.parent.parent.name != "Data":
        return []
    return [install for container in sorted(home.parent.glob("*")) if container.name != home.name
            if (install := install_at(container / "Documents"))]


@dataclass(frozen=True)
class ConfigBottle:
    """LaunchSetup's bottle for one game: the DLL overrides line of the game's own settings file."""

    config: Path
    tool: str

    @property
    def prefix(self) -> Path:
        return self.config

    @property
    def name(self) -> str:
        return self.tool

    def read(self, key: str) -> dict[str, str]:
        line = get_value(self.config, OVERRIDES_KEY) or ""
        return {dll: _long(mode) for dlls, mode in _entries(line) for dll in dlls}

    def write(self, key: str, name: str, value: str | None) -> None:
        kept = []
        for dlls, mode in _entries(get_value(self.config, OVERRIDES_KEY) or ""):
            dlls = [dll for dll in dlls if dll != name]
            if dlls:
                kept.append((dlls, mode))
        if value is not None:
            kept.append(([name], _short(value)))
        text = ";".join(",".join(dlls) + "=" + mode for dlls, mode in kept)
        set_value(self.config, OVERRIDES_KEY, text or None)
