from pathlib import Path

from helper.errors import PluginError
from installer import backups, game_folder, launcher, mod_ini
from installer.launcher import Launcher
from scanner.mod_catalog import ModDefinition, mod_log_names
from utils import files, folders


def _modified_ini(mod: ModDefinition, game_root: Path, ini_resolution: tuple[int, int] | None) -> Path | None:
    if mod.ini_file is None:
        return None
    ini_path = folders.resolve_inside(game_root, mod.ini_file)
    if ini_path.is_file() and mod_ini.is_modified(mod, ini_path, ini_resolution):
        return ini_path
    return None


def modified_ini_settings(mod: ModDefinition, game_path: str, ini_resolution: tuple[int, int] | None) -> list[str]:
    ini_path = _modified_ini(mod, game_folder.root(game_path), ini_resolution)
    return [] if ini_path is None else mod_ini.changed_settings(mod, ini_path, ini_resolution)


def _remove_files(
    mod: ModDefinition, game_root: Path, kept_ini: Path | None, file_backups: dict[Path, Path],
    game_launcher: Launcher | None,
) -> None:
    targets = list(dict.fromkeys(
        folders.resolve_inside(game_root, name) for name in (*mod.files, *mod_log_names(mod.files))
    ))
    # A launcher copy made from a mod file is removed after the original launcher is back.
    shipped_launcher = (
        game_launcher.source
        if game_launcher is not None and game_launcher.entry.source in mod.files else None
    )
    backups.restore(file_backups)
    for target in targets:
        if target not in (kept_ini, shipped_launcher) and target not in file_backups:
            files.delete(target)
    launcher.restore(game_launcher)
    if shipped_launcher is not None:
        files.delete(shipped_launcher)
    for backup in file_backups.values():
        files.delete(backup)
    folders.remove_empty_parents([target for target in targets if target != kept_ini], game_root)


def remove_mod_files(
    mod: ModDefinition,
    game_path: str,
    *,
    preserve_modified_ini: bool | None = None,
    ini_resolution: tuple[int, int] | None = None,
) -> list[str]:
    if mod.manual:
        raise PluginError(f"Mod {mod.mod_id} must be installed manually; follow its ReadMe")
    game_root = game_folder.root(game_path)
    file_backups = backups.resolve_files(mod, game_root)
    backups.check_before_remove(file_backups)
    game_launcher = launcher.resolve(mod, game_root)
    launcher.check_before_remove(game_launcher)

    copies = [mod, *game_folder.mirrors(mod, game_root)]
    kept = [
        None if preserve_modified_ini is False else _modified_ini(copy, game_root, ini_resolution) for copy in copies
    ]
    if preserve_modified_ini is None and any(kept):
        return [copy.ini_file for copy, ini_path in zip(copies, kept) if ini_path is not None]
    _remove_files(mod, game_root, kept[0], file_backups, game_launcher)
    for copy, ini_path in zip(copies[1:], kept[1:]):
        _remove_files(copy, game_root, ini_path, {}, None)
    return []
