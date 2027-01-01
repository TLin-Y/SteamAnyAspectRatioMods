import hashlib
from collections.abc import Iterable, Mapping
from pathlib import PurePosixPath

from installer import game_folder, leftovers
from scanner.mod_catalog import ModDefinition
from utils import files, folders

_EDITABLE = frozenset((".cfg", ".config", ".ini", ".json", ".toml", ".txt", ".xml"))


def fixed_files(paths: Iterable[str]) -> list[str]:
    return sorted(path for path in paths if PurePosixPath(path).suffix.lower() not in _EDITABLE)


def combined_sha256(hashes: Mapping[str, str]) -> str:
    lines = [f"{path}\n{hashes[path]}\n" for path in fixed_files(hashes)]
    return hashlib.sha256("".join(lines).encode()).hexdigest() if lines else ""


def is_current(mod: ModDefinition, game_path: str, installed_files: Mapping[str, leftovers.InstalledFile]) -> bool | None:
    """None when unknown, also when Steam or another tool replaced a file: an update would ask about it forever."""
    expected = mod.source.files_sha256 or combined_sha256(dict(mod.source.file_hashes))
    if not expected:
        return None
    root = game_folder.root(game_path)
    installed = {path: folders.resolve_inside(root, path) for path in fixed_files(mod.files)}
    if not all(target.is_file() for target in installed.values()):
        return None
    if combined_sha256({path: files.known_sha256(target) for path, target in installed.items()}) == expected:
        return True
    if installed_files and not all(leftovers.is_installed(game_path, path, installed_files) for path in installed):
        return None
    return False
