from pathlib import Path

from helper.errors import PluginError
from scanner.mod_catalog import ModDefinition, mirrored
from utils import folders


def root(game_path: str) -> Path:
    path = Path(game_path).resolve(strict=True)
    if not path.is_dir():
        raise PluginError("Game installation directory is unavailable")
    return path


def mirrors(mod: ModDefinition, game_root: Path) -> list[ModDefinition]:
    """The mod's mirrored copies whose folder this installation has."""
    return [
        mirrored(mod, destination) for destination in mod.mirror_destinations
        if folders.resolve_inside(game_root, destination).is_dir()
    ]


def reject_non_file(path: Path, label: str) -> None:
    """A missing path is fine, but anything other than a regular file (a folder, say) is not."""
    if path.exists() and not path.is_file():
        raise PluginError(f"{label} is not a regular file: {path.name}")
