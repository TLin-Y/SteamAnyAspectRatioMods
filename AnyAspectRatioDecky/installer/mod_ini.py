import math
from pathlib import Path
from typing import NamedTuple

from helper.errors import PluginError
from installer import game_folder, staging
from scanner.mod_catalog import PIXELS_STRING_KINDS, IniResolutionPair, IniValueKind, ModDefinition
from utils import files, folders, ini, sizes, text_files

MAX_INI_SIZE_BYTES = 256 * sizes.KIB
MAX_CHANGED_SETTINGS = 20


class IniResolution(NamedTuple):
    width: int
    height: int
    forced: bool = False


def _ini_path(mod: ModDefinition, game_path: str) -> Path:
    if mod.ini_file is None:
        raise PluginError("This mod does not define an INI configuration file")
    path = folders.resolve_inside(game_folder.root(game_path), mod.ini_file)
    game_folder.reject_non_file(path, "Mod INI path")
    return path


def _key(name: str) -> bytes:
    return name.lower().encode("ascii")


def _with_decimals_of(current: bytes, number: int) -> bytes:
    _, dot, decimals = current.partition(b".")
    return str(number).encode("ascii") + dot + b"0" * len(decimals)


def _number_replacements(
    lines: list[bytes], rows: tuple[ini.Value, ...], numbers: tuple[int, ...], whole_numbers: bool, forced: bool,
) -> list[tuple[ini.Value, bytes]]:
    current = [row.read(lines) for row in rows]
    if not all(ini.is_decimal(value) for value in current):
        return []
    if whole_numbers and not all(value.isdigit() for value in current):
        return []
    # 0 = the screen's size: kept unless the user forces a size. 1 x 1 = the size picked in the game: always kept.
    automatic = any(float(value) <= 0 for value in current)
    if (automatic and not forced) or all(float(value) == 1 for value in current):
        return []
    return [(row, _with_decimals_of(value, number)) for row, value, number in zip(rows, current, numbers)]


def _with_values(lines: list[bytes], replacements: list[tuple[ini.Value, bytes]]) -> bytes:
    for row, value in {row.line: (row, value) for row, value in replacements}.values():
        line = lines[row.line]
        lines[row.line] = line[:row.start] + value + line[row.end:]
    return b"".join(lines)


def rewrite_ini_resolution(
    content: bytes, width: int, height: int, pairs: tuple[IniResolutionPair, ...], *, forced: bool = False,
) -> bytes:
    lines = content.splitlines(keepends=True)
    sections = ini.values_by_section(lines)
    divisor = math.gcd(width, height)
    replacements: list[tuple[ini.Value, bytes]] = []
    for pair in pairs:
        values = sections.get(_key(pair.section), {})
        width_rows, height_rows = values.get(_key(pair.width), []), values.get(_key(pair.height), [])
        match pair.kind, width_rows, height_rows:
            case kind, [row], _ if kind in PIXELS_STRING_KINDS:
                quote = ini.resolution_quote(row.read(lines))
                if quote is None and kind == IniValueKind.PIXELS_STRING_AUTO:
                    quote = ini.auto_quote(row.read(lines))
                if quote is not None:
                    replacements.append((row, quote + f"{width}x{height}".encode("ascii") + quote))
            case IniValueKind.RATIO, [width_row], [height_row]:
                ratio = (width // divisor, height // divisor)
                replacements += _number_replacements(lines, (width_row, height_row), ratio, False, forced)
            case IniValueKind.PIXELS, [width_row], [height_row]:
                replacements += _number_replacements(lines, (width_row, height_row), (width, height), True, forced)
    return _with_values(lines, replacements)


def restore_ini_resolution(content: bytes, shipped: bytes, pairs: tuple[IniResolutionPair, ...]) -> bytes:
    lines, shipped_lines = content.splitlines(keepends=True), shipped.splitlines(keepends=True)
    sections, shipped_sections = ini.values_by_section(lines), ini.values_by_section(shipped_lines)
    replacements: list[tuple[ini.Value, bytes]] = []
    for pair in pairs:
        keys = dict.fromkeys((_key(pair.width), _key(pair.height)))
        rows = [sections.get(_key(pair.section), {}).get(key, []) for key in keys]
        originals = [shipped_sections.get(_key(pair.section), {}).get(key, []) for key in keys]
        if any(len(found) != 1 for found in (*rows, *originals)):
            continue
        if all(ini.is_decimal(row.read(lines)) and float(row.read(lines)) == 1 for (row,) in rows):
            continue
        replacements += [(row, original.read(shipped_lines)) for (row,), (original,) in zip(rows, originals)]
    return _with_values(lines, replacements)


def _with_resolution(mod: ModDefinition, content: bytes, ini_resolution: tuple[int, ...] | None) -> bytes:
    if ini_resolution is None:
        return content
    size = IniResolution(*ini_resolution)
    return rewrite_ini_resolution(content, size.width, size.height, mod.ini_resolution, forced=size.forced)


def adjust_staged(
    mod: ModDefinition, staged_ini: Path, ini_resolution: tuple[int, int], warnings: list[str] | None,
) -> None:
    try:
        content = files.read_limited(staged_ini, MAX_INI_SIZE_BYTES, "Mod INI")
        adjusted = _with_resolution(mod, content, ini_resolution)
        if adjusted != content:
            files.write_bytes_atomic(staged_ini, adjusted)
    except (OSError, ValueError):
        if warnings is not None:
            warnings.append(f"Could not adjust {mod.ini_file}; the original INI was kept.")


def _shipped(mod: ModDefinition) -> bytes:
    return staging.read_source_file(mod, mod.ini_file, MAX_INI_SIZE_BYTES, "Mod INI source")


def _originals(mod: ModDefinition, ini_resolution: tuple[int, int] | None) -> tuple[bytes, bytes]:
    shipped = _shipped(mod)
    return _with_resolution(mod, shipped, ini_resolution), shipped


def is_modified(mod: ModDefinition, ini_path: Path, ini_resolution: tuple[int, int] | None) -> bool:
    try:
        return files.read_limited(ini_path, MAX_INI_SIZE_BYTES, "Mod INI file") not in _originals(mod, ini_resolution)
    except (OSError, ValueError, KeyError):
        # Original unavailable (offline, bad cache): keep the user's INI safe by asking.
        return True


def changed_settings(mod: ModDefinition, ini_path: Path, ini_resolution: tuple[int, int] | None) -> list[str]:
    """Setting lines of the installed INI that the original does not have; empty when it cannot tell."""
    try:
        originals = b"\n".join(_originals(mod, ini_resolution)).decode(text_files.TEXT_ENCODING, errors="replace")
        installed = files.read_limited(ini_path, MAX_INI_SIZE_BYTES, "Mod INI file").decode(text_files.TEXT_ENCODING, errors="replace")
    except (OSError, ValueError, KeyError):
        return []
    shipped = {line.strip() for line in originals.splitlines()}
    changed = [
        line.strip() for line in installed.splitlines()
        if line.strip() and line.strip()[0] not in ";#[" and line.strip() not in shipped
    ]
    return changed[:MAX_CHANGED_SETTINGS]


def read_mod_ini(mod: ModDefinition, game_path: str) -> tuple[str, bool]:
    ini_path = _ini_path(mod, game_path)
    if not ini_path.exists():
        return "", False
    content = files.read_limited(ini_path, MAX_INI_SIZE_BYTES, "Mod INI file")
    try:
        return content.decode(text_files.TEXT_ENCODING), True
    except UnicodeDecodeError as error:
        raise PluginError("Mod INI file is not valid UTF-8 text") from error


def write_mod_ini(mod: ModDefinition, game_path: str, content: str, *, expected_content: str | None = None) -> bool:
    if not isinstance(content, str) or not isinstance(expected_content, (str, type(None))):
        raise PluginError("Mod INI content must be text")
    encoded_content = content.encode(text_files.TEXT_ENCODING)
    expected = None if expected_content is None else expected_content.encode(text_files.TEXT_ENCODING)
    if len(encoded_content) > MAX_INI_SIZE_BYTES:
        raise PluginError(f"Mod INI content exceeds the {sizes.label(MAX_INI_SIZE_BYTES)} editor limit")
    ini_path = _ini_path(mod, game_path)

    def unchanged_since_read() -> None:
        if expected is None:
            return
        if not ini_path.is_file():
            raise PluginError("Mod INI no longer exists")
        if files.read_limited(ini_path, MAX_INI_SIZE_BYTES + 1, "Mod INI file") != expected:
            raise PluginError("Mod INI changed during the update; try again")

    preserved = files.write_bytes_atomic(ini_path, encoded_content, keep_mode=True, before_replace=unchanged_since_read)
    for mirror in game_folder.mirrors(mod, game_folder.root(game_path)):
        mirror_path = _ini_path(mirror, game_path)
        if mirror_path.is_file():
            files.write_bytes_atomic(mirror_path, encoded_content, keep_mode=True)
    return preserved


def update_existing_ini_resolution(
    mod: ModDefinition, game_path: str, size: IniResolution,
) -> tuple[bool, bool]:
    if not mod.ini_resolution:
        raise PluginError("This mod has no catalogued resolution fields")
    content, exists = read_mod_ini(mod, game_path)
    if not exists:
        raise PluginError("Mod INI no longer exists")
    original = content.encode(text_files.TEXT_ENCODING)
    if size.forced:
        adjusted = _with_resolution(mod, original, size)
    else:
        adjusted = restore_ini_resolution(original, _with_resolution(mod, _shipped(mod), size), mod.ini_resolution)
    if adjusted == original:
        return False, True
    return True, write_mod_ini(mod, game_path, adjusted.decode(text_files.TEXT_ENCODING), expected_content=content)
