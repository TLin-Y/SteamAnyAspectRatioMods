import asyncio
import re
import sys
import threading
import time
from collections.abc import Sequence
from dataclasses import asdict, replace
from pathlib import Path

import decky

plugin_dir = str(Path(__file__).resolve().parent)
# Store builds keep the Python packages in py_modules/; search it and the plugin root first.
for import_root in (plugin_dir, str(Path(plugin_dir) / "py_modules")):
    if import_root in sys.path:
        sys.path.remove(import_root)
    sys.path.insert(0, import_root)

from helper import PLUGIN_NAME, errors, platform_hooks
from helper.build_flavor import SELF_UPDATE_ENABLED
from helper.errors import PluginError
from helper.validator import Validator
from installer.apply import apply_mod_files
from installer.backups import MissingModBackupError
from installer.mod_ini import read_mod_ini, update_existing_ini_resolution, write_mod_ini
from installer.mod_logs import existing_mod_logs, read_mod_log
from installer.plugin_updater import check_for_update, install_update, read_installed_version
from installer.remove import modified_ini_settings, remove_mod_files
from logger.plugin_logger import log
from scanner.author_downloads import applied_download, downloads_folder, import_download, keep_download
from scanner.local_archives import scan_local_archives
from scanner.mod_catalog import (
    ModDefinition,
    SourceKind,
    mod_log_names,
    read_catalog_repository,
    summarize_credits,
)
from scanner.supported_game_scanner import (
    CUSTOM_APP_ID,
    SupportedGame,
    SupportedGameScanReport,
    exclusion_key,
    scan_supported_games as scan_supported_games_report,
)
from store.dependencies import (
    load_active_catalog,
    refresh_catalog_on_start,
    update_dependencies,
)
from store.mod_sources import fetch_mod_readme, set_archive_cache_dir, set_pack_dir
from store.offline_pack import install_pack, pack_operation
from store.plugin_store import (
    DEFAULT_CATALOG_PATH,
    MAX_CUSTOM_GAME_DIRS,
    MAX_EXCLUDED_GAMES,
    PluginStore,
    Settings,
    validate_custom_game_dir,
    validate_settings,
)
from utils.network import DOWNLOAD_TIMEOUT_SECONDS, NetworkError, is_not_found, set_offline_mode
from utils.retry import retry_once

log.bind(decky.logger)
_store: PluginStore | None = None


def get_store() -> PluginStore:
    """Open the persistent data directory once and wire the cache and file log to it."""
    global _store
    if _store is None:
        data_dir = (
            getattr(decky, "DECKY_PLUGIN_RUNTIME_DIR", None)
            or getattr(decky, "DECKY_PLUGIN_SETTINGS_DIR", None)
            or Path.home() / ".local" / "share" / PLUGIN_NAME
        )
        store = PluginStore(Path(data_dir))
        store.ensure_directories()
        set_archive_cache_dir(store.archive_cache_dir)
        set_pack_dir(store.pack_dir)
        set_offline_mode(store.load_settings().offline_mode)
        log.attach_file(store.log_path)
        _store = store
    return _store


def _user_downloads_folder() -> Path:
    home = getattr(decky, "DECKY_USER_HOME", None)
    return downloads_folder(Path(home) if home else None)


def _update_available(game: SupportedGame, mod: ModDefinition, hashes: dict[str, dict[str, str]]) -> bool:
    applied_hash = hashes.get(game.game_path, {}).get(mod.mod_id) if game.game_path else None
    return bool(
        game.files_present
        and mod.source.kind == SourceKind.ARCHIVE
        and mod.source.sha256
        and applied_hash
        and applied_hash != mod.source.sha256
    )


def _include_tracked_backup_targets(
    game: SupportedGame,
    mod: ModDefinition,
    hashes: dict[str, dict[str, str]],
) -> SupportedGame:
    if (
        game.game_path is None
        or mod.source.sha256 is None
        or hashes.get(game.game_path, {}).get(mod.mod_id) != mod.source.sha256
    ):
        return game

    missing_backups = [
        item
        for item in mod.file_backups
        if (Path(game.game_path) / item.target).is_file()
        and not (Path(game.game_path) / item.backup).is_file()
    ]
    if not missing_backups:
        return game

    targets = {item.target for item in missing_backups}
    present_files = list(dict.fromkeys([*game.files_present, *targets]))
    missing_files = [path for path in game.files_missing if path not in targets]
    file_status = (
        "complete" if not missing_files
        else "partial" if present_files
        else "not_detected"
    )
    return replace(
        game,
        file_status=file_status,
        files_present=present_files,
        files_missing=missing_files,
        mod_files=list(dict.fromkeys([*game.mod_files, *targets])),
    )


def _record_outcome(
    store: PluginStore, mod: ModDefinition, game_path: str, applied: bool, conflicts: list[str], awaiting: bool,
) -> None:
    """Persist what an apply/remove changed: applied version, cached scan and saved game match."""
    outcome = f"Mod files were {'applied' if applied else 'removed'}, but"
    complete = not conflicts
    if mod.source.kind == SourceKind.ARCHIVE and complete:
        with errors.wrap(f"{outcome} the applied version could not be saved"):
            store.set_applied_hash(game_path, mod.mod_id, (mod.source.sha256 or None) if applied else None)
    if not awaiting:
        with errors.wrap(f"{outcome} the cached game status could not be cleared"):
            store.clear_last_scan()
    if not applied and complete:
        with errors.wrap(f"{outcome} the saved game match could not be cleared"):
            store.remove_matched_game(mod.mod_id, game_path)


def _applied_mod_ids(store: PluginStore) -> frozenset[str]:
    """Mods whose files are all present in some game, per the last scan (Apply/Remove clears it)."""
    cached = store.load_last_scan()
    games = cached["report"].get("supported_games") if cached else None
    if not isinstance(games, list):
        return frozenset()
    return frozenset(
        game["mod_id"] for game in games
        if isinstance(game, dict) and game.get("file_status") == "complete" and isinstance(game.get("mod_id"), str)
    )


def _fetch_online_catalog(store: PluginStore) -> bool | None:
    with pack_operation():
        return refresh_catalog_on_start(store, store.load_settings())


def _is_chosen(game: SupportedGame, choices: dict[str, dict[str, str]]) -> bool:
    choice = choices.get(game.ambiguity_group) if game.ambiguity_group else None
    return bool(choice) and choice["mod_id"] == game.mod_id and choice["game_path"] == game.game_path


def _find_mod_logs(files: Sequence[str], name: str, game_path: str | None, warnings: list[str]) -> list[str]:
    if not game_path or not mod_log_names(files):
        return []
    with errors.collect(warnings, f"Could not check logs for {name}"):
        return existing_mod_logs(files, game_path)
    return []


def _load_applied_hashes(store: PluginStore, warnings: list[str]) -> dict[str, dict[str, str]] | None:
    with errors.collect(warnings, "Mod update checks are skipped"):
        return store.load_applied_hashes()
    return None


def _with_resolution_mismatch(game: SupportedGame) -> SupportedGame:
    mismatch = platform_hooks.resolution_mismatch(Path(game.game_path)) if game.game_path else {}
    return replace(game, resolution_mismatch=mismatch) if mismatch else game


def _refresh_games(
    games: list[SupportedGame],
    mods: dict[str, ModDefinition],
    hashes: dict[str, dict[str, str]] | None,
    choices: dict[str, dict[str, str]],
    warnings: list[str],
    excluded: frozenset[str] = frozenset(),
    included: frozenset[str] = frozenset(),
) -> list[SupportedGame]:
    """Recompute what changes without a rescan: update flags, mod logs and saved game choices.

    In an ambiguity group with a saved choice, only the chosen game is kept and it is locked.
    Unknown mods (catalog changed) and unreadable hashes leave the cached update flag alone.
    """
    locked_groups = {game.ambiguity_group for game in games if _is_chosen(game, choices)}
    refreshed = []
    for game in games:
        locked = game.ambiguity_group in locked_groups
        if locked and not _is_chosen(game, choices):
            continue
        mod = mods.get(game.mod_id)
        changes: dict[str, object] = {"match_locked": True} if locked else {}
        key = exclusion_key(game.steam_app_id, game.game_path)
        changes["excluded"] = key in excluded or (
            game.offline_only and key not in included and game.file_status == "not_detected"
        )
        if mod is not None and hashes is not None:
            changes["update_available"] = _update_available(game, mod, hashes)
        files = mod.files if mod is not None else game.mod_files
        changes["log_files"] = _find_mod_logs(files, game.mod_name, game.game_path, warnings)
        refreshed.append(replace(game, **changes))
    return refreshed


CATALOG_REFRESH_INTERVAL = 10.0
# Offline mode connects nowhere: a ReadMe from an offline pack shows remote images as their text (badges are drawn locally).
_REMOTE_IMAGE = re.compile(r"!\[([^\]]*)\]\((?!https://img\.shields\.io/)https?://[^)]*\)")
# Held while the catalog is fetched. A lock, not a task: the desktop app calls from several threads and event loops.
_catalog_lock = threading.Lock()


def _wait_for_catalog() -> None:
    if _catalog_lock.acquire(timeout=2 * DOWNLOAD_TIMEOUT_SECONDS):
        _catalog_lock.release()
    else:
        log.warning("Catalog refresh still running; continuing with the current catalog")


def _excluded_keys(settings: Settings) -> frozenset[str]:
    return frozenset(key for key, _ in settings.excluded_games)


def _included_keys(settings: Settings) -> frozenset[str]:
    return frozenset(settings.included_games)


def _with_included(settings: Settings, *keys: str) -> Settings:
    included = tuple(dict.fromkeys((*keys, *settings.included_games)))[:MAX_EXCLUDED_GAMES]
    return settings if included == settings.included_games else replace(settings, included_games=included)


def _excluded_list(settings: Settings) -> dict[str, object]:
    return {"excluded_games": [list(item) for item in settings.excluded_games]}


class Plugin:
    @staticmethod
    def _scan(*, include_all_matches: bool = False):
        store = get_store()
        settings = store.load_settings()
        source = load_active_catalog(store, settings)
        report = scan_supported_games_report(
            source.mods,
            local_archive_dir=settings.local_archive_dir or None,
            local_index_path=store.local_index_path,
            custom_game_dirs=settings.custom_game_dirs,
            download_folders=[store.author_downloads_dir, _user_downloads_folder()],
            download_index_dir=store.cache_dir,
        )
        hashes = _load_applied_hashes(store, report.warnings) or {}
        games = [
            _include_tracked_backup_targets(game, report.mods[game.mod_id], hashes)
            for game in report.supported_games
        ]
        choices = {} if include_all_matches else store.load_matched_games()
        report.supported_games = [
            _with_resolution_mismatch(game)
            for game in _refresh_games(games, report.mods, hashes, choices, report.warnings, _excluded_keys(settings), _included_keys(settings))
        ]
        if source.warning:
            log.warning("Cached catalog is unusable; using the bundled catalog")
            report.warnings.append(source.warning)
        return report

    @staticmethod
    def _resolve_mod_game(mod_id: str, game_path: str, applying: bool = False) -> tuple[ModDefinition, str]:
        report = Plugin._scan()
        mod = report.mods.get(mod_id)
        if mod is None:
            raise PluginError("Mod is not present in the catalog")
        game = next(
            (
                candidate
                for candidate in report.supported_games
                if candidate.mod_id == mod_id and candidate.game_path == game_path
            ),
            None,
        )
        if game is None or game.game_path is None:
            raise PluginError("Game installation is no longer available")
        if applying and game.needs_windows_build:
            raise PluginError("The native build of this game is installed; this fix requires the Windows build via Proton/Wine")
        return mod, game.game_path

    @staticmethod
    def _get_mod_definition(mod_id: str) -> ModDefinition:
        mod = Plugin._scan().mods.get(mod_id)
        if mod is None:
            raise PluginError("Mod is not present in the catalog")
        return mod

    @staticmethod
    def _scan_local_archives(store: PluginStore, settings: Settings):
        return scan_local_archives(
            settings.local_archive_dir or None,
            store.local_index_path,
        )

    async def get_cached_scan(self) -> dict[str, object] | None:
        store = get_store()
        cached = store.load_last_scan()
        if cached is None:
            return None
        report = cached["report"]
        try:
            games = [SupportedGame.from_dict(game) for game in report["supported_games"]]
            warnings = list(report["warnings"])
        except (KeyError, TypeError, ValueError):
            return None  # Written by another plugin version: treat as no cached scan.
        settings = store.load_settings()
        mods = {mod.mod_id: mod for mod in load_active_catalog(store, settings).mods}
        hashes = _load_applied_hashes(store, warnings)
        games = _refresh_games(games, mods, hashes, store.load_matched_games(), warnings, _excluded_keys(settings), _included_keys(settings))
        report["supported_games"] = [game.to_dict() for game in games]
        report["warnings"] = warnings
        return cached

    async def select_matched_game(self, group: str, mod_id: str, game_path: str) -> dict[str, object]:
        report = self._scan(include_all_matches=True)
        if not any(
            game.ambiguity_group == group and game.mod_id == mod_id and game.game_path == game_path
            for game in report.supported_games
        ):
            raise PluginError("Selected game is no longer available. Scan again and retry.")
        store = get_store()
        store.set_matched_game(group, mod_id, game_path)
        store.clear_last_scan()
        return {"selected": True}

    async def clear_matched_game(self, group: str, mod_id: str, game_path: str) -> dict[str, object]:
        with log.on_error(f"Clearing the game selection failed: {mod_id}"):
            report = self._scan()
            game = next(
                (game for game in report.supported_games
                 if game.ambiguity_group == group and game.mod_id == mod_id and game.game_path == game_path),
                None,
            )
            if game is None or not game.match_locked:
                raise PluginError("Saved game selection has changed. Scan again and retry.")
            if not game.manual and game.files_present:
                raise PluginError("Remove the mod files before changing the game selection.")
            store = get_store()
            store.clear_last_scan()
            store.clear_matched_game(group, mod_id, game_path)
        return {"cleared": True}

    async def get_credits(self) -> dict[str, object]:
        store = get_store()
        source = load_active_catalog(store, store.load_settings())
        return {
            "mod_count": len(source.mods),
            "offline_mode": store.load_settings().offline_mode,
            "authors": summarize_credits(source.mods, _applied_mod_ids(store)),
            "pack": store.pack_stats(),
        }

    async def import_offline_pack(self, archive_path: str) -> dict[str, object]:
        store = get_store()
        with log.on_error("Offline pack import failed"):
            result = await asyncio.to_thread(install_pack, store, store.load_settings(), Path(archive_path))
        warning = await self._refresh_online_catalog(store)
        return {**result, "warning": warning}

    @staticmethod
    async def _refresh_online_catalog(store: PluginStore) -> str | None:
        try:
            await asyncio.to_thread(_fetch_online_catalog, store)
        except (OSError, ValueError) as error:
            log.warning("Catalog refresh failed: %s", error)
            return f"Could not refresh the online catalog: {error}"
        return None

    async def clear_local_data(self, caches: bool = True, logs: bool = True, downloads: bool = False) -> dict[str, object]:
        store = get_store()
        with log.on_error("Clearing local data failed"), pack_operation():
            if caches:
                store.clear_local_data()
            if downloads:
                store.clear_author_downloads()
            if logs:
                log.clear_files()
        return {}

    async def get_settings(self) -> dict[str, object]:
        store = get_store()
        settings = store.load_settings()
        defaults = Settings()
        source = load_active_catalog(store, settings)
        default_url, default_ref = read_catalog_repository()
        archives, warnings = self._scan_local_archives(store, settings)
        meta = store.catalog_meta() if source.origin == "cache" else None
        return {
            "settings": asdict(settings),
            "defaults": {
                "catalog_repository_url": default_url,
                "catalog_ref": default_ref,
                "catalog_path": DEFAULT_CATALOG_PATH,
                "ini_resolution_width": defaults.ini_resolution_width,
                "ini_resolution_height": defaults.ini_resolution_height,
            },
            "catalog": {
                "origin": source.origin,
                "mod_count": len(source.mods),
                "fetched_at": meta.get("fetched_at") if meta else None,
                "warning": source.warning,
            },
            "local_archives": {"count": len(archives), "warnings": warnings},
            "self_update_enabled": SELF_UPDATE_ENABLED,
            "paths": {
                "data_dir": str(store.data_dir),
                "log_file": str(store.log_path),
            },
        }

    async def save_settings(
        self,
        catalog_repository_url: str,
        catalog_ref: str,
        catalog_path: str,
        local_archive_dir: str,
        ini_resolution_width: str,
        ini_resolution_height: str,
    ) -> dict[str, object]:
        store = get_store()
        with log.on_error("Settings rejected"):
            if not all(
                isinstance(value, str) and value.isascii() and value.isdecimal()
                for value in (ini_resolution_width, ini_resolution_height)
            ):
                raise PluginError("INI resolution dimensions must be whole numbers")
            requested = validate_settings(
                Settings(
                    catalog_repository_url,
                    catalog_ref,
                    catalog_path,
                    local_archive_dir,
                    ini_resolution_width=int(ini_resolution_width),
                    ini_resolution_height=int(ini_resolution_height),
                )
            )

        default_url, default_ref = read_catalog_repository()

        def unless_default(value: str, default: str) -> str:
            return "" if value == default else value  # "" means "use the shipped default"

        with pack_operation():
            previous = store.load_settings()
            settings = replace(
                requested,
                catalog_repository_url=unless_default(requested.catalog_repository_url, default_url),
                catalog_ref=unless_default(requested.catalog_ref, default_ref),
                catalog_path=unless_default(requested.catalog_path, DEFAULT_CATALOG_PATH),
                offline_mode=previous.offline_mode,
                custom_game_dirs=previous.custom_game_dirs,
                language=previous.language,
                excluded_games=previous.excluded_games,
                included_games=previous.included_games,
                ini_resolution_update_pending=(
                    previous.ini_resolution_update_pending
                    or (requested.ini_resolution_width, requested.ini_resolution_height)
                    != (previous.ini_resolution_width, previous.ini_resolution_height)
                ),
            )
            store.save_settings(settings)
            source_changed = previous.source_key() != settings.source_key()
            if source_changed:
                store.clear_catalog_cache()
                store.clear_archive_cache()
                store.clear_pack()
            if previous.local_archive_dir != settings.local_archive_dir:
                store.clear_local_index()
        log.info("Settings saved (mod source changed: %s)", source_changed)
        return {"saved": True, "source_changed": source_changed}

    async def add_custom_game_dir(self, folder: str) -> dict[str, object]:
        store = get_store()
        with log.on_error("Adding a game folder failed"):
            if not isinstance(folder, str):
                raise PluginError("Game folder must be a path")
            folder = validate_custom_game_dir(folder)
            settings = store.load_settings()
            if folder in settings.custom_game_dirs:
                return {"custom_game_dirs": list(settings.custom_game_dirs)}
            if len(settings.custom_game_dirs) >= MAX_CUSTOM_GAME_DIRS:
                raise PluginError(f"At most {MAX_CUSTOM_GAME_DIRS} game folders can be added")
            settings = replace(settings, custom_game_dirs=(*settings.custom_game_dirs, folder))
            store.save_settings(settings)
            store.clear_last_scan()
        log.info("Game folder added (%d configured)", len(settings.custom_game_dirs))
        return {"custom_game_dirs": list(settings.custom_game_dirs)}

    async def remove_custom_game_dir(self, folder: str) -> dict[str, object]:
        store = get_store()
        settings = store.load_settings()
        remaining = tuple(item for item in settings.custom_game_dirs if item != folder)
        if remaining != settings.custom_game_dirs:
            store.save_settings(replace(settings, custom_game_dirs=remaining))
            store.clear_last_scan()
            log.info("Game folder removed (%d configured)", len(remaining))
        return {"custom_game_dirs": list(remaining)}

    async def exclude_game(self, steam_app_id: str, game_path: str, name: str) -> dict[str, object]:
        store = get_store()
        with log.on_error("Excluding a game failed"):
            if not all(isinstance(value, str) for value in (steam_app_id, game_path, name)) or not steam_app_id:
                raise PluginError("The game to exclude is not valid")
            key = exclusion_key(steam_app_id, game_path)
            settings = store.load_settings()
            if key in settings.included_games:
                settings = replace(settings, included_games=tuple(item for item in settings.included_games if item != key))
                store.save_settings(settings)
            if key not in _excluded_keys(settings):
                if len(settings.excluded_games) >= MAX_EXCLUDED_GAMES:
                    raise PluginError(f"At most {MAX_EXCLUDED_GAMES} games can be excluded")
                settings = replace(settings, excluded_games=(*settings.excluded_games, (key, name.strip()[:200] or game_path or steam_app_id)))
                store.save_settings(settings)
        log.info("Game excluded (%d excluded)", len(settings.excluded_games))
        return _excluded_list(settings)

    async def include_game(self, key: str) -> dict[str, object]:
        store = get_store()
        with log.on_error("Including a game failed"):
            if not isinstance(key, str) or not key or len(key) > 4096:
                raise PluginError("The game to include is not valid")
            settings = store.load_settings()
            remaining = tuple(item for item in settings.excluded_games if item[0] != key)
            changed = _with_included(replace(settings, excluded_games=remaining), key)
            if changed != settings:
                settings = changed
                store.save_settings(settings)
                log.info("Game included again (%d excluded)", len(remaining))
        return _excluded_list(settings)

    async def get_offline_mode(self) -> bool:
        return get_store().load_settings().offline_mode

    async def get_language(self) -> str:
        return get_store().load_settings().language

    async def set_language(self, language: str) -> str:
        if not Validator.Settings.language(language):
            raise PluginError(f"Unsupported language: {language}")
        store = get_store()
        store.save_settings(replace(store.load_settings(), language=language))
        log.info("Language set to %s", language or "automatic")
        return language

    async def get_disk_usage(self) -> int:
        return await asyncio.to_thread(get_store().disk_usage)

    async def get_log(self, max_lines: int = 300) -> dict[str, object]:
        path = get_store().log_path
        try:
            content = log.read_tail(max(1, min(max_lines, 2000)))
        except FileNotFoundError:
            return {"content": "", "path": str(path)}
        return {"content": content, "path": str(path)}

    async def set_offline_mode(self, enabled: bool) -> dict[str, object]:
        store = get_store()
        store.save_settings(replace(store.load_settings(), offline_mode=bool(enabled)))
        set_offline_mode(bool(enabled))
        log.info("Offline mode %s", "on" if enabled else "off")
        warning = None if enabled else await self._refresh_online_catalog(store)
        return {"offline_mode": bool(enabled), "warning": warning}

    async def update_dependencies(self) -> dict[str, object]:
        store = get_store()
        settings = store.load_settings()
        log.info("Catalog update started")
        with log.on_error("Catalog update failed"), pack_operation():
            result = update_dependencies(store, settings)
        store.clear_local_index()
        archives, warnings = self._scan_local_archives(store, settings)
        log.info(
            "Catalog update completed: %s mods, changed: %s",
            result["mod_count"], result["catalog_changed"],
        )
        return {**result, "local_archive_count": len(archives), "warnings": warnings}

    async def scan_supported_games(self) -> dict[str, object]:
        await self._catalog_settled()
        log.info("Scan started")
        with log.on_error("Scan failed"):
            # In a thread, so the page can read the log for progress meanwhile.
            report = await asyncio.to_thread(self._scan)
        for warning in report.warnings:
            if warning.startswith("Steam library is unavailable:"):
                log.warning(warning)
        log.info(
            "Scan completed: %s libraries, %s apps, %s supported",
            report.steam_scan.libraries_scanned,
            report.steam_scan.apps_scanned,
            len(report.supported_games),
        )
        result = report.to_dict()
        try:
            get_store().save_last_scan(result)
        except OSError:
            log.warning("Could not save the scan result")
        return result

    async def update_current_resolution(self) -> dict[str, object]:
        log.info("Resolution update started")
        with log.on_error("Resolution update failed"):
            report = self._scan()
            settings = get_store().load_settings()

        candidates: dict[tuple[str, str], list[SupportedGame]] = {}
        skipped: list[str] = []
        for game in report.supported_games:
            mod = report.mods[game.mod_id]
            if not game.game_path or game.manual or game.excluded:
                continue
            if not mod.ini_resolution:
                continue
            if game.ambiguity_group and not game.match_locked:
                skipped.append(f"{game.app_name}: select the correct mod first.")
                continue
            if not game.ini_path:
                continue
            if game.file_status != "complete":
                skipped.append(f"{game.app_name}: mod files are incomplete.")
                continue
            key = (str(Path(game.game_path).resolve()), mod.ini_file or "")
            candidates.setdefault(key, []).append(game)

        # Locked before any INI changes, so a running pack operation stops the update instead of failing it halfway.
        with pack_operation():
            updated, unchanged, failures = self._update_ini_resolutions(candidates, report, settings, skipped)
            store = get_store()
            latest = store.load_settings()
            if (
                not failures
                and latest.ini_resolution_update_pending
                and (latest.ini_resolution_width, latest.ini_resolution_height)
                == (settings.ini_resolution_width, settings.ini_resolution_height)
            ):
                latest = replace(latest, ini_resolution_update_pending=False)
                store.save_settings(latest)
        log.info(
            "Resolution update completed: %d updated, %d unchanged, %d skipped, %d failed",
            len(updated), len(unchanged), len(skipped), len(failures),
        )
        for message in skipped:
            log.info("Resolution update skipped: %s", message)
        return {
            "updated": updated, "unchanged": unchanged, "skipped": skipped, "failures": failures,
            "resolution_update_pending": latest.ini_resolution_update_pending,
        }

    @staticmethod
    def _update_ini_resolutions(
        candidates: dict[tuple[str, str], list[SupportedGame]],
        report: SupportedGameScanReport,
        settings: Settings,
        skipped: list[str],
    ) -> tuple[list[str], list[str], list[str]]:
        updated: list[str] = []
        unchanged: list[str] = []
        failures: list[str] = []
        for games in candidates.values():
            if len(games) != 1:
                skipped.extend(f"{game.app_name}: INI is shared by multiple matches." for game in games)
                continue
            game = games[0]
            mod = report.mods[game.mod_id]
            if game.game_path is None:
                continue
            try:
                width, height = platform_hooks.game_resolution(
                    Path(game.game_path), (settings.ini_resolution_width, settings.ini_resolution_height)
                )
                changed, permissions_preserved = update_existing_ini_resolution(mod, game.game_path, width, height)
            except (OSError, ValueError) as error:
                log.error(f"Resolution update failed: {mod.mod_id}", error)
                failures.append(f"{game.app_name}: {error}")
                continue
            if changed:
                updated.append(game.app_name)
                if not permissions_preserved:
                    log.warning("Could not keep INI file permissions: %s", mod.mod_id)
            else:
                unchanged.append(game.app_name)
        return updated, unchanged, failures

    async def set_mod_applied(
        self,
        mod_id: str,
        game_path: str,
        applied: bool,
        replace_existing_files: bool | None = None,
        preserve_modified_ini: bool | None = None,
    ) -> dict[str, object]:
        """Apply or remove a mod's files.

        Conflicting files are returned for confirmation first; the UI calls again with
        replace_existing_files (apply) or preserve_modified_ini (remove) set.
        """
        await self._catalog_settled()
        phase = "apply" if applied else "remove"
        log.info("Mod %s started: %s", phase, mod_id)
        ini_warnings: list[str] = []
        with log.on_error(f"Mod {phase} failed: {mod_id}"):
            mod, path = self._resolve_mod_game(mod_id, game_path, applying=applied)
            store = get_store()
            settings = store.load_settings()
            resolution = platform_hooks.game_resolution(
                Path(path), (settings.ini_resolution_width, settings.ini_resolution_height)
            )
            if applied:
                def apply() -> list[str]:
                    nonlocal mod
                    if mod.source.kind == SourceKind.AUTHOR_DOWNLOAD:
                        mod = keep_download(mod, store.author_downloads_dir)
                    return apply_mod_files(
                        mod, path,
                        replace_existing_files=replace_existing_files,
                        ini_resolution=resolution,
                        ini_adjustment_warnings=ini_warnings,
                    )

                def refresh_stale_catalog() -> None:
                    nonlocal mod
                    log.warning("Mod archive not found, refreshing the catalog: %s", mod_id)
                    _fetch_online_catalog(store)
                    mod, _ = self._resolve_mod_game(mod_id, game_path)

                conflicts = retry_once(apply, is_not_found, refresh_stale_catalog)
                awaiting = bool(conflicts) and replace_existing_files is None
            else:
                if mod.source.kind == SourceKind.AUTHOR_DOWNLOAD:
                    mod = applied_download(mod, store.author_downloads_dir)
                try:
                    conflicts = remove_mod_files(
                        mod, path, preserve_modified_ini=preserve_modified_ini, ini_resolution=resolution
                    )
                except MissingModBackupError as error:
                    store.set_applied_hash(path, mod.mod_id, None)
                    store.clear_last_scan()
                    log.warning("Mod %s failed, backup missing: %s", phase, mod_id)
                    return {"applied": True, "conflicting_files": [], "warning": str(error)}
                awaiting = bool(conflicts) and preserve_modified_ini is None
            _record_outcome(store, mod, path, applied, conflicts, awaiting)
            if mod.offline_only and not awaiting:
                settings = store.load_settings()
                chosen = _with_included(settings, exclusion_key(mod.steam_app_id, path), exclusion_key(CUSTOM_APP_ID, path))
                if chosen != settings:
                    store.save_settings(chosen)

        if awaiting:
            log.info("Mod %s waits for confirmation (%d files differ): %s", phase, len(conflicts), mod_id)
        else:
            log.info("Mod %s completed: %s", phase, mod_id)
        result: dict[str, object] = {"applied": applied, "conflicting_files": conflicts}
        if not applied and mod.ini_file in conflicts:
            result["ini_changes"] = modified_ini_settings(mod, path, resolution)
        if ini_warnings:
            log.warning("Skipped INI resolution adjustment: %s", mod_id)
        if not conflicts and platform_hooks.game_running(mod.steam_app_id, Path(path)):
            log.info("Mod %s done while the game runs: %s", phase, mod_id)
            ini_warnings.append("The game is running: restart it for the change to take effect.")
        if ini_warnings:
            result["ini_adjustment_warning"] = " ".join(ini_warnings)
        return result

    async def get_downloads_folder(self) -> str:
        return str(_user_downloads_folder())

    async def import_author_download(self, mod_id: str, archive_path: str) -> dict[str, object]:
        with log.on_error(f"Choosing the download failed: {mod_id}"):
            mod = self._get_mod_definition(mod_id)
            if mod.source.kind != SourceKind.AUTHOR_DOWNLOAD:
                raise PluginError("This mod is not downloaded from its author's page")
            if not isinstance(archive_path, str) or not archive_path:
                raise PluginError("Choose a zip file")
            store = get_store()
            await asyncio.to_thread(import_download, mod, Path(archive_path), store.author_downloads_dir)
            store.clear_last_scan()
        log.info("Author download chosen: %s", mod_id)
        return {}

    async def get_mod_ini(self, mod_id: str, game_path: str) -> dict[str, object]:
        with log.on_error(f"Reading mod INI failed: {mod_id}"):
            mod, installed_game_path = self._resolve_mod_game(mod_id, game_path)
            content, exists = read_mod_ini(mod, installed_game_path)
        return {"ini_file": mod.ini_file, "content": content, "exists": exists}

    async def get_mod_log(self, mod_id: str, game_path: str, name: str) -> dict[str, object]:
        with log.on_error(f"Reading mod log failed: {mod_id}"):
            mod, installed_game_path = self._resolve_mod_game(mod_id, game_path)
            content, truncated = read_mod_log(mod, installed_game_path, name)
        return {"name": name, "content": content, "truncated": truncated}

    async def get_mod_readme(self, mod_id: str) -> dict[str, str]:
        mod = self._get_mod_definition(mod_id)
        try:
            with log.on_error(f"Reading mod README failed: {mod_id}"):
                content = fetch_mod_readme(mod)
        except NetworkError as error:
            # Shown in place of the README, so the dialog still opens while offline.
            return {"title": mod.name, "content": f"**Could not load the ReadMe.**\n\n{error}"}
        if get_store().load_settings().offline_mode:
            content = _REMOTE_IMAGE.sub(r"\1", content)
        return {"title": mod.name, "content": content}

    async def save_mod_ini(
        self, mod_id: str, game_path: str, content: str, expected_content: str | None = None,
    ) -> dict[str, object]:
        with log.on_error(f"Saving mod INI failed: {mod_id}"):
            mod, installed_game_path = self._resolve_mod_game(mod_id, game_path)
            permissions_preserved = write_mod_ini(mod, installed_game_path, content, expected_content=expected_content)
        if not permissions_preserved:
            log.warning("Could not keep INI file permissions: %s", mod_id)
        return {"saved": True, "ini_file": mod.ini_file, "permissions_preserved": permissions_preserved}

    @staticmethod
    def _update_repository() -> str:
        configured = get_store().load_settings().catalog_repository_url
        return configured or read_catalog_repository()[0]

    @staticmethod
    def _require_self_update() -> None:
        if not SELF_UPDATE_ENABLED:
            raise PluginError("Plugin updates are delivered through the Decky Plugin Store.")

    async def check_plugin_update(self) -> dict[str, object]:
        self._require_self_update()
        installed = read_installed_version(Path(plugin_dir))
        with log.on_error("Plugin update check failed"):
            return await asyncio.to_thread(
                check_for_update, self._update_repository(), installed
            )

    async def install_plugin_update(self) -> dict[str, object]:
        self._require_self_update()
        log.info("Plugin update started")
        repository = self._update_repository()
        with log.on_error("Plugin update failed"):
            info = await asyncio.to_thread(
                check_for_update, repository, read_installed_version(Path(plugin_dir))
            )
            if not info["update_available"]:
                raise PluginError("The plugin is already up to date.")
            try:
                result = await asyncio.to_thread(
                    install_update,
                    repository,
                    str(info["download_url"]),
                    Path(plugin_dir),
                    _user_downloads_folder(),
                )
            except NetworkError as error:
                if not is_not_found(error):
                    raise
                raise PluginError(
                    f"Release {info['latest_version']} has no {PLUGIN_NAME}-{info['latest_version']}.zip file attached"
                ) from error
        log.info("Plugin update completed")
        return result

    async def _main(self) -> None:
        store = get_store()
        log.info("Plugin started")
        self._catalog_refresh = asyncio.create_task(self._refresh_catalog(store))

    async def _refresh_catalog(self, store: PluginStore) -> bool | None:
        """Fetch the newest catalog; the bundled or cached one stays in use on failure. None when not fetched."""
        if not _catalog_lock.acquire(blocking=False):
            await self._catalog_settled()
            return None
        log.info("Catalog refresh started")
        try:
            changed = await asyncio.to_thread(_fetch_online_catalog, store)
        except Exception as error:
            log.warning("Catalog refresh failed: %s", error)
            return None
        finally:
            self._catalog_refreshed_at = time.monotonic()
            _catalog_lock.release()
        log.info("Catalog refresh completed (changed: %s)", changed)
        return changed

    async def _catalog_settled(self) -> None:
        """A running catalog refresh may replace the catalog and clear the archive cache: let it finish first."""
        if _catalog_lock.locked():
            await asyncio.to_thread(_wait_for_catalog)

    async def refresh_catalog(self) -> dict[str, object]:
        """Called when the panel opens: the newest catalog, unless offline or fetched in the last few seconds."""
        store = get_store()
        recent = time.monotonic() - getattr(self, "_catalog_refreshed_at", -CATALOG_REFRESH_INTERVAL) < CATALOG_REFRESH_INTERVAL
        if store.load_settings().offline_mode or recent:
            return {"refreshed": False, "changed": False}
        changed = await self._refresh_catalog(store)
        return {"refreshed": changed is not None, "changed": bool(changed)}

    async def _unload(self) -> None:
        if task := getattr(self, "_catalog_refresh", None):
            task.cancel()
        log.info("Plugin stopped")

    async def _uninstall(self) -> None:
        """Free the disk space of downloaded zips and caches; settings, logs and applied fixes stay."""
        get_store().clear_local_data()
        log.info("Plugin uninstalled, local caches deleted")
        log.close()
