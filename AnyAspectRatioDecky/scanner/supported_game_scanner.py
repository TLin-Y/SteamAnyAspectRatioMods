import os
import re
import sys
from collections.abc import Sequence
from dataclasses import asdict, dataclass, field, replace
from pathlib import Path

from installer import launcher
from logger.plugin_logger import log
from scanner.author_downloads import find_downloads, scan_download_folders
from scanner.local_archives import LocalArchive, build_local_mods, scan_local_archives
from scanner.mod_catalog import ModDefinition, NativeBuild, SourceKind, load_mod_catalog, mirrored
from scanner.native_build import NATIVE_SYSTEMS, detect_native_build
from scanner.non_steam_shortcuts import scan_non_steam_shortcuts
from scanner.steam_library_scanner import (
    InstalledApp,
    SteamScanReport,
    discover_steam_apps,
    find_steam_roots,
)

# Stands in for a Steam app id on games found in the user's own game folders.
CUSTOM_APP_ID = "custom"
PROTON_ONLY_TAG = "proton-only"


@dataclass(frozen=True)
class SupportedGame:
    mod_id: str
    mod_name: str
    steam_app_id: str
    app_name: str
    game_path: str | None
    executable_path: str
    executable_found: bool
    file_status: str
    files_present: list[str]
    files_missing: list[str]
    ini_path: str | None
    ini_file: str | None
    mod_files: list[str]
    source_kind: str
    wine_dll_overrides: list[str]
    manual: bool = False
    matched_by_executable: bool = False
    update_available: bool = False
    ambiguity_group: str | None = None
    match_locked: bool = False
    log_files: list[str] = field(default_factory=list)
    offline_only: bool = False
    display_tags: list[str] = field(default_factory=list)
    backup_files: list[str] = field(default_factory=list)
    download_page: str = ""
    download_file: str = ""
    resolution_mismatch: dict[str, str] = field(default_factory=dict)
    native_build: str = ""
    launch_wrapper: str = ""
    excluded: bool = False
    # When the game was installed or last updated (Unix seconds); the list shows the newest first.
    installed_at: int = 0
    mod_version: str = ""
    mod_authors: tuple[str, ...] = ()
    installed_version: str = ""

    @property
    def needs_windows_build(self) -> bool:
        return self.native_build in NATIVE_SYSTEMS and not self.launch_wrapper

    def to_dict(self) -> dict[str, object]:
        data = asdict(self)
        data["kind"] = data.pop("source_kind")
        return data

    @classmethod
    def from_dict(cls, data: dict[str, object]) -> "SupportedGame":
        """Inverse of to_dict; raises TypeError/KeyError for data in another shape."""
        fields = dict(data)
        fields["source_kind"] = fields.pop("kind")
        return cls(**fields)


@dataclass
class SupportedGameScanReport:
    steam_scan: SteamScanReport
    catalogued_mods: int
    supported_games: list[SupportedGame]
    warnings: list[str]
    local_mods: int = 0
    mods: dict[str, ModDefinition] = field(default_factory=dict)

    def to_dict(self) -> dict[str, object]:
        return {
            "steam_scan": {
                "libraries_scanned": self.steam_scan.libraries_scanned,
                "apps_scanned": self.steam_scan.apps_scanned,
            },
            "catalogued_mods": self.catalogued_mods,
            "local_archive_count": self.local_mods,
            "supported_games": [
                game.to_dict() for game in self.supported_games
            ],
            "warnings": self.warnings,
        }


def exclusion_key(steam_app_id: str, game_path: str | None) -> str:
    """What a hidden game is remembered by: its Steam app id, or the folder of a game found outside Steam."""
    return f"folder:{game_path}" if steam_app_id == CUSTOM_APP_ID else f"steam:{steam_app_id}"


def _executable_paths(mod: ModDefinition) -> tuple[str, ...]:
    return ((mod.executable,) if mod.executable else ()) + mod.executable_alternatives


def _is_file(path: Path, cache: dict[Path, bool]) -> bool:
    if path not in cache:
        cache[path] = path.is_file()
    return cache[path]


def _find_executable(
    mod: ModDefinition, game_path: Path, file_cache: dict[Path, bool]
) -> Path | None:
    return next(
        (path for name in _executable_paths(mod) if _is_file(path := game_path / name, file_cache)),
        None,
    )


def _modified_time(path: Path | None) -> int:
    try:
        return int(path.stat().st_mtime) if path is not None else 0
    except OSError:
        return 0


def _installed_at(executable: Path | None, app: InstalledApp, game_path: Path | None) -> int:
    """The exe's time (a mod never changes it), else Steam's, else the folder's (a mod's files change that one)."""
    return _modified_time(executable) or app.last_updated or _modified_time(game_path)


def _build_game(
    mod: ModDefinition, app: InstalledApp, file_cache: dict[Path, bool], launch_wrapper: str = ""
) -> SupportedGame:
    game_path = Path(app.game_path) if app.game_path is not None else None
    found_executable = (
        _find_executable(mod, game_path, file_cache) if game_path is not None else None
    )
    executable_path = found_executable or (
        game_path / mod.executable if game_path is not None and mod.executable else None
    )
    executable_found = found_executable is not None
    backup_paths = {item.target: item.backup for item in mod.file_backups}
    present_files = [
        path
        for path in mod.files
        if game_path is not None and _is_file(game_path / path, file_cache)
        and (
            path not in backup_paths
            or _is_file(game_path / backup_paths[path], file_cache)
        )
    ]
    present_set = set(present_files)
    missing_files = [path for path in mod.files if path not in present_set]
    if present_files and game_path is not None:
        # A copy of the game installed after Apply (DBZK's HD edition) still needs the files.
        missing_files += [
            path
            for destination in mod.mirror_destinations
            if (game_path / destination).is_dir()
            for path in mirrored(mod, destination).files
            if not _is_file(game_path / path, file_cache)
        ]
    launcher_backup_present = False
    if mod.launcher_replacement is not None:
        replacement = mod.launcher_replacement
        launcher_backup_present = (
            game_path is not None and _is_file(game_path / replacement.backup, file_cache)
        )
        if game_path is not None and launcher.setup_complete(mod, game_path):
            present_files.append(replacement.target)
        else:
            missing_files.append(replacement.target)
    if not present_files and not launcher_backup_present:
        file_status = "not_detected"
    elif missing_files:
        file_status = "partial"
    else:
        file_status = "complete"

    ini_path = (
        str(game_path / mod.ini_file)
        if game_path is not None
        and mod.ini_file is not None
        and _is_file(game_path / mod.ini_file, file_cache)
        else None
    )
    return SupportedGame(
        mod_id=mod.mod_id,
        mod_name=mod.name,
        steam_app_id=app.app_id,
        app_name=app.name,
        game_path=app.game_path,
        executable_path=str(executable_path) if executable_path is not None else "",
        executable_found=executable_found,
        file_status=file_status,
        files_present=present_files,
        files_missing=missing_files,
        ini_path=ini_path,
        ini_file=mod.ini_file,
        mod_files=[
            *(path for path in mod.files if path not in backup_paths or path in present_set),
            *([mod.launcher_replacement.target] if mod.launcher_replacement else []),
        ],
        source_kind=mod.source.kind,
        wine_dll_overrides=list(mod.wine_dll_overrides),
        manual=mod.manual,
        offline_only=mod.offline_only,
        display_tags=list(mod.display_tags),
        backup_files=[item.target for item in mod.file_backups],
        download_page=mod.source.page,
        native_build=(
            detect_native_build(game_path, executable_found, PROTON_ONLY_TAG in mod.display_tags, app.proton_forced)
            if game_path is not None and mod.wine_dll_overrides and _executable_paths(mod)
            else ""
        ),
        launch_wrapper=launch_wrapper,
        installed_at=_installed_at(found_executable, app, game_path),
        mod_version=mod.version,
        mod_authors=mod.authors,
    )


def _native_build(mod: ModDefinition) -> NativeBuild | None:
    if sys.platform.startswith("linux"):
        return mod.linux
    return mod.macos if sys.platform == "darwin" else None


def _for_native_build(mod: ModDefinition, app: InstalledApp, file_cache: dict[Path, bool]) -> tuple[InstalledApp, str]:
    build = _native_build(mod)
    if build is None or app.game_path is None or not _is_file(Path(app.game_path) / build.executable, file_cache):
        return app, ""
    if build.mod_folder:
        app = replace(app, game_path=str(Path(app.game_path) / build.mod_folder))
    return app, (Path(app.game_path) / build.launch_wrapper).as_posix()


# Names many games use for their exe: finding one says nothing about which game it is.
_GENERIC_EXECUTABLES = frozenset(
    f"{name}.exe" for name in ("app", "game", "launch", "launcher", "main", "start", "start_protected_game", "startup")
)


def _base_name(path: str) -> str:
    return Path(path).name.casefold()


def _letters(text: str) -> str:
    return "".join(letter for letter in text.casefold() if letter.isalnum())


def _initials(title: str) -> str:
    """"Dead or Alive 5 Last Round" -> "doa5lr"."""
    return "".join(word if word.isdigit() else word[0] for word in re.findall(r"\w+", title.casefold()))


@dataclass
class _ExecutableIndex:
    owners: dict[str, set[str]] = field(default_factory=dict)
    file_owners: dict[str, set[str]] = field(default_factory=dict)
    by_name: dict[str, list[tuple[ModDefinition, str]]] = field(default_factory=dict)
    by_root: dict[str, list[tuple[ModDefinition, str]]] = field(default_factory=dict)

    @classmethod
    def build(cls, catalog: tuple[ModDefinition, ...]) -> "_ExecutableIndex":
        index = cls()
        for mod in catalog:
            for executable in _executable_paths(mod):
                path = Path(executable)
                name = path.name.casefold()
                index.owners.setdefault(name, set()).add(mod.mod_id)
                index.by_name.setdefault(name, []).append((mod, executable))
                index.by_root.setdefault(os.path.normcase(path.parts[0]), []).append((mod, executable))
            for file in mod.files:
                index.file_owners.setdefault(_base_name(file), set()).add(mod.mod_id)
        return index

    def _proven(self, mod: ModDefinition, root: Path, file_cache: dict[Path, bool]) -> bool:
        """The folder holds an exe only this mod's game has, or a file only this mod installs (not its INI, which Remove may keep)."""
        telling = [
            path for path in _executable_paths(mod)
            if len(self.owners[_base_name(path)]) == 1 and _base_name(path) not in _GENERIC_EXECUTABLES
        ] + [
            path for path in mod.files if path != mod.ini_file and len(self.file_owners[_base_name(path)]) == 1
        ]
        return any(_is_file(root / path, file_cache) for path in telling)

    def credible(
        self, found: list[tuple[ModDefinition, Path]], names: tuple[str, ...], file_cache: dict[Path, bool], user_named: bool,
    ) -> list[tuple[ModDefinition, Path]]:
        """Of the mods whose exe name was found: the proven ones, else those the game's name fits best, else none.

        Zero Escape's Launcher.exe is not Resident Evil 5's. Steam names a demo or an edition after the whole title;
        a folder or a shortcut may have a shorter name, or the initials.
        """
        if proven := [(mod, root) for mod, root in found if self._proven(mod, root, file_cache)]:
            return proven

        def fit(mod: ModDefinition) -> int:
            title = mod.name.rsplit(" - ", 1)[0]
            titles = {_letters(title), _letters(mod.install_dir)} - {""}
            given = {_letters(name) for name in names}
            return max((
                min(len(full), len(name)) for full in titles for name in given
                if full in name
                or (user_named and len(name) >= 3 and _initials(title).startswith(name))
                or (user_named and len(name) >= 4 and full.startswith(name))
            ), default=0)

        fits = [(fit(mod), mod, root) for mod, root in found]
        best = max((score for score, _, _ in fits), default=0)
        return [(mod, root) for score, mod, root in fits if score == best > 0]


def _owns_folder(mod: ModDefinition, root: Path, relative: str, file_cache: dict[Path, bool]) -> bool:
    """A launcher another game may ship too (FromSoftware's start_protected_game.exe) needs the mod's own exe beside it."""
    return mod.launcher_replacement is None or relative == mod.executable or _is_file(root / mod.executable, file_cache)


# Fallback matching, by .exe name
def _match_by_executable(
    app: InstalledApp,
    index: _ExecutableIndex,
    file_cache: dict[Path, bool],
    warnings: list[str],
    allowed: set[str] | None = None,
    user_named: bool = False,
) -> list[ModDefinition]:
    """The mods whose exe is in the folder. `allowed` holds the mods of a known Steam app: its id already proves the game."""
    if app.game_path is None:
        return []

    root = Path(app.game_path)
    try:
        with os.scandir(root) as entries:
            root_entries = {
                os.path.normcase(entry.name) for entry in entries
                if os.path.normcase(entry.name) in index.by_root
            }
    except OSError as error:
        warnings.append(f"Could not scan game directory {root}: {error}")
        return []

    probes: dict[Path, bool] = {}
    found: dict[str, ModDefinition] = {}
    for root_name in root_entries:
        for mod, path in index.by_root[root_name]:
            if (allowed is None or mod.mod_id in allowed) and _is_file(root / path, probes) and _owns_folder(mod, root, path, probes):
                found[mod.mod_id] = mod
    if allowed is None:
        pairs = index.credible([(mod, root) for mod in found.values()], (app.name, app.install_dir), probes, user_named)
        if found and not pairs:
            log.info("%s: its .exe name is shared by several games, and nothing else fits a mod", app.name)
        found = {mod.mod_id: mod for mod, _ in pairs}
    file_cache.update((path, True) for path, exists in probes.items() if exists)
    return sorted(found.values(), key=lambda mod: mod.mod_id)


def _shortcut_roots(
    executable: Path, candidates: list[tuple[ModDefinition, str]], file_cache: dict[Path, bool],
) -> list[tuple[ModDefinition, Path]]:
    roots = []
    for mod, relative in candidates:
        parts = Path(relative).parts
        if len(executable.parts) <= len(parts):
            continue
        root = executable
        for _ in parts:
            root = root.parent
        if root / relative != executable or not _owns_folder(mod, root, relative, file_cache):
            continue
        roots.append((mod, root))
    return roots


def _layout_warnings(
    mod: ModDefinition, app: InstalledApp, game: SupportedGame, directory_cache: dict[Path, bool],
) -> list[str]:
    if app.game_path is None or game.needs_windows_build or game.launch_wrapper:
        return []
    
    warnings = []
    if _executable_paths(mod) and not game.executable_found:
        expected = ", ".join(_executable_paths(mod))
        warnings.append(
            f"Mod {mod.mod_id} for app {app.app_id}: no catalogued executable found in "
            f"{app.game_path}; expected {expected}. The game layout or catalog may have changed."
        )

    if mod.source.destination and not mod.manual:
        destination = Path(app.game_path) / mod.source.destination
        if destination not in directory_cache:
            directory_cache[destination] = destination.is_dir()
        if not directory_cache[destination]:
            warnings.append(
                f"Mod {mod.mod_id} for app {app.app_id}: catalog destination {destination} "
                "does not exist. Applying the mod may create this directory; verify the game layout first."
            )
    return warnings


@dataclass
class _GameMatcher:
    """Collects the supported games of single iteration. (light weight)"""

    index: _ExecutableIndex
    warnings: list[str]
    games: list[SupportedGame] = field(default_factory=list)
    file_cache: dict[Path, bool] = field(default_factory=dict)
    directory_cache: dict[Path, bool] = field(default_factory=dict)
    known: set[tuple[str | None, str]] = field(default_factory=set)

    def add_game(self, mod: ModDefinition, app: InstalledApp, by_executable: bool, ambiguity_group: str | None) -> None:
        app, launch_wrapper = _for_native_build(mod, app, self.file_cache)
        game = _build_game(mod, app, self.file_cache, launch_wrapper)
        if by_executable or ambiguity_group is not None:
            game = replace(game, matched_by_executable=by_executable, ambiguity_group=ambiguity_group)
        self.games.append(game)
        self.warnings.extend(_layout_warnings(mod, app, game, self.directory_cache))
        self.known.add((app.game_path, mod.mod_id))

    def match_app(self, app: InstalledApp, app_mods: list[ModDefinition]) -> None:
        """Match by install folder; fall back to the executable when the folder differs or no mod names the app."""
        matched = [(mod, False, False) for mod in app_mods if app.install_dir == mod.install_dir]
        mismatched = [mod for mod in app_mods if app.install_dir != mod.install_dir]
        for mod in mismatched:
            self.warnings.append(
                f"Installed app {app.app_id} directory {app.install_dir} "
                f"does not match catalog directory {mod.install_dir}"
            )
        if mismatched or not app_mods:
            allowed = {mod.mod_id for mod in mismatched} if mismatched else None
            found = _match_by_executable(app, self.index, self.file_cache, self.warnings, allowed)
            matched += [(mod, True, allowed is None and len(found) > 1) for mod in found]

        for mod, by_executable, ambiguous in matched:
            self.add_game(mod, app, by_executable, f"{app.app_id}:{app.game_path}" if ambiguous else None)

    def match_shortcut(self, shortcut: InstalledApp) -> None:
        """Match a non-Steam shortcut whose executable is a catalogued one; skip games already found."""
        if not shortcut.shortcut_executable:
            return
        executable = Path(shortcut.shortcut_executable)
        name = executable.name.casefold()
        candidates = self.index.by_name.get(name, [])
        if not candidates or not executable.is_file():
            return

        roots = _shortcut_roots(executable, candidates, self.file_cache)
        roots = self.index.credible(
            roots, (shortcut.name, *(root.name for _, root in roots)), self.file_cache, user_named=True,
        )
        ambiguous = len(roots) > 1
        for mod, root in roots:
            game = replace(shortcut, game_path=str(root))
            if (game.game_path, mod.mod_id) not in self.known:
                self.add_game(mod, game, True, f"{shortcut.app_id}:{executable}" if ambiguous else None)

    def match_folder(self, folder: Path, steam_folders: set[str]) -> None:
        """Match a game installed outside Steam by the catalogued executables in its folder.

        A folder Steam already knows is skipped: its games are matched by app id, and an exe-name
        match there would only add other mods' false positives.
        """
        key = _folder_key(folder)
        if key in steam_folders:
            return
        steam_folders.add(key)  # A folder reached twice (nested or repeated game folders) is matched once.
        app = InstalledApp(CUSTOM_APP_ID, folder.name, folder.name, str(folder.parent), str(folder))
        found = _match_by_executable(app, self.index, self.file_cache, self.warnings, user_named=True)
        for mod in found:
            self.add_game(mod, app, True, f"{CUSTOM_APP_ID}:{folder}" if len(found) > 1 else None)


def _folder_key(folder: Path | str) -> str:
    return os.path.normcase(os.path.realpath(folder))


def _custom_game_folders(custom_game_dirs: Sequence[str], warnings: list[str]) -> list[Path]:
    """Each configured folder and the folders directly inside it (a folder of games, or one game)."""
    found: list[Path] = []
    for configured in custom_game_dirs:
        folder = Path(configured)
        try:
            with os.scandir(folder) as entries:
                children = sorted(
                    Path(entry.path) for entry in entries
                    if entry.is_dir(follow_symlinks=False) and not entry.name.startswith(".")
                )
        except OSError as error:
            warnings.append(f"Game folder is unavailable: {folder} ({error.strerror or error})")
            continue
        found += [folder, *children]
    return found


def match_supported_games(
    steam_scan: SteamScanReport,
    catalog: tuple[ModDefinition, ...],
    local_mods: tuple[ModDefinition, ...] = (),
    custom_game_dirs: Sequence[str] = (),
) -> SupportedGameScanReport:
    mods_by_app_id: dict[str, list[ModDefinition]] = {}
    for mod in (*local_mods, *catalog):
        mods_by_app_id.setdefault(mod.steam_app_id, []).append(mod)

    matcher = _GameMatcher(_ExecutableIndex.build(catalog), list(steam_scan.warnings))
    for app in steam_scan.apps:
        log.info("Checking %s", app.name)
        matcher.match_app(app, mods_by_app_id.get(app.app_id, []))
    for shortcut in steam_scan.shortcuts:
        matcher.match_shortcut(shortcut)
    steam_folders = {
        _folder_key(app.game_path) for app in (*steam_scan.apps, *steam_scan.shortcuts) if app.game_path
    } | {_folder_key(game_path) for game_path, _ in matcher.known if game_path}
    for folder in _custom_game_folders(custom_game_dirs, matcher.warnings):
        log.info("Checking folder %s", folder)
        matcher.match_folder(folder, steam_folders)

    return SupportedGameScanReport(
        steam_scan=steam_scan,
        catalogued_mods=len(catalog),
        supported_games=matcher.games,
        warnings=matcher.warnings,
        local_mods=len(local_mods),
        mods={mod.mod_id: mod for mod in (*local_mods, *catalog)},
    )


def add_author_downloads(
    report: SupportedGameScanReport,
    local_archives: Sequence[LocalArchive],
    folders: Sequence[Path],
    index_dir: Path | None = None,
) -> None:
    """Look for the user's zips only when an author-download game is installed."""
    installed = {game.mod_id for game in report.supported_games}
    mods = [
        mod for mod in report.mods.values()
        if mod.mod_id in installed and mod.source.kind == SourceKind.AUTHOR_DOWNLOAD
    ]
    if not mods:
        return
    found = find_downloads(mods, [*local_archives, *scan_download_folders(folders, index_dir)])
    report.mods.update(found)
    report.supported_games = [
        replace(game, download_file=found[game.mod_id].source.download_path) if game.mod_id in found else game
        for game in report.supported_games
    ]


def scan_supported_games(
    catalog: tuple[ModDefinition, ...] | None = None,
    *,
    local_archive_dir: str | None = None,
    local_index_path: Path | None = None,
    custom_game_dirs: Sequence[str] = (),
    download_folders: Sequence[Path] = (),
    download_index_dir: Path | None = None,
) -> SupportedGameScanReport:
    steam_scan = discover_steam_apps()
    steam_scan.shortcuts = scan_non_steam_shortcuts(find_steam_roots())
    catalog = load_mod_catalog() if catalog is None else catalog

    archives, archive_warnings = scan_local_archives(local_archive_dir, local_index_path)
    local_mods, match_warnings = build_local_mods(
        archives,
        steam_scan.apps,
        {mod.steam_app_id for mod in catalog},
    )
    
    report = match_supported_games(steam_scan, catalog, local_mods, custom_game_dirs)
    report.warnings.extend([*archive_warnings, *match_warnings])
    add_author_downloads(report, archives, download_folders, download_index_dir)

    return report
