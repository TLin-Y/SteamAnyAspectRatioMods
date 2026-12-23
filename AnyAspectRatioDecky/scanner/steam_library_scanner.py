import os
import sys
from collections.abc import Mapping, Sequence
from dataclasses import asdict, dataclass, field, replace
from pathlib import Path

from helper.validator import Validator
from logger.plugin_logger import log
from scanner import steam_layout
from utils import folders
from utils.steam_vdf import VdfParseError, read_vdf


def _add_unique_path(paths: list[Path], seen: set[str], path: Path) -> None:
    key = os.path.normcase(str(path))
    if key not in seen:
        paths.append(path)
        seen.add(key)


@dataclass(frozen=True)
class InstalledApp:
    app_id: str
    name: str
    install_dir: str
    library_path: str
    game_path: str | None
    shortcut_executable: str | None = None
    last_updated: int = 0
    # Steam games: whether a compatibility tool is set for this app in Steam; None when unknown.
    proton_forced: bool | None = None


@dataclass
class SteamScanReport:
    libraries_scanned: int
    apps_scanned: int
    apps: list[InstalledApp]
    warnings: list[str]
    shortcuts: list[InstalledApp] = field(default_factory=list)

    def to_dict(self) -> dict[str, object]:
        return {
            "libraries_scanned": self.libraries_scanned,
            "apps_scanned": self.apps_scanned,
            "apps": [asdict(app) for app in self.apps],
            "warnings": self.warnings,
        }


def find_steam_roots(
    home: Path | None = None,
    environment: Mapping[str, str] | None = None,
    system_roots: Sequence[Path] | None = None,
) -> list[Path]:
    env = os.environ if environment is None else environment
    user_home = Path.home() if home is None else home
    candidates: list[Path] = []
    configured_root = env.get(steam_layout.ROOT_ENVIRONMENT)
    if configured_root:
        candidates.append(Path(configured_root).expanduser())
    candidates.extend(steam_layout.system_roots() if system_roots is None else system_roots)
    candidates.extend(user_home / relative_path for relative_path in steam_layout.ROOTS)

    roots: list[Path] = []
    seen: set[str] = set()
    for candidate in candidates:
        resolved = candidate.resolve(strict=False)
        if resolved.is_dir():
            _add_unique_path(roots, seen, resolved)
    return roots


def _library_roots(steam_root: Path) -> tuple[list[Path], list[str]]:
    roots: list[Path] = []
    seen: set[str] = set()
    _add_unique_path(roots, seen, steam_root.resolve(strict=False))
    warnings: list[str] = []
    config_path = steam_layout.library_config(steam_root)
    if not config_path.exists():
        return roots, [f"Library configuration not found: {config_path}"]

    try:
        document = read_vdf(config_path)
    except (OSError, UnicodeError, VdfParseError) as error:
        return roots, [
            f"Could not read library configuration {config_path}: {error}"
        ]

    library_folders = document.get("libraryfolders")
    if not isinstance(library_folders, dict):
        return roots, [
            f"Library configuration has no libraryfolders object: {config_path}"
        ]

    for index, value in library_folders.items():
        if not index.isdigit():
            continue
        raw_path = value.get("path") if isinstance(value, dict) else value
        if not isinstance(raw_path, str) or not raw_path:
            warnings.append(
                f"Library {index} has no valid path in {config_path}"
            )
            continue
        library_path = steam_layout.wine_drive_path(raw_path, steam_root) or Path(raw_path).expanduser()
        if not library_path.is_absolute():
            warnings.append(
                f"Library {index} path is not absolute in {config_path}"
            )
            continue
        resolved = library_path.resolve(strict=False)
        _add_unique_path(roots, seen, resolved)
    return roots, warnings


def _directory_size(path: str | None) -> int:
    if path is None:
        return -1
    return folders.stats(Path(path), ignore_errors=True)[1]


def _keep_largest_installs(apps: list[InstalledApp], steam_of: dict[str, int]) -> list[InstalledApp]:
    """A game moved between libraries of one Steam can leave a stale copy behind; keep its largest folder.

    Copies in different Steam installations (two Wine bottles, Flatpak and native Steam) are all kept.
    """
    groups: dict[tuple[int, str], list[InstalledApp]] = {}
    for app in apps:
        groups.setdefault((steam_of[app.library_path], app.app_id), []).append(app)
    winners = {
        id(group[0] if len(group) == 1 else max(group, key=lambda app: _directory_size(app.game_path)))
        for group in groups.values()
    }
    return [app for app in apps if id(app) in winners]


def _read_manifest(
    manifest_path: Path, library: Path, common_dir: Path, warnings: list[str],
) -> InstalledApp | None:
    """Parse appmanifest_<id>.acf; an unusable manifest adds a warning and returns None."""
    manifest_app_id = steam_layout.manifest_app_id(manifest_path)
    if manifest_app_id is None:
        return None
    try:
        document = read_vdf(manifest_path)
    except (OSError, UnicodeError, VdfParseError) as error:
        warnings.append(f"Could not read app manifest {manifest_path}: {error}")
        return None
    
    app_state = document.get("AppState")
    if not isinstance(app_state, dict):
        warnings.append(f"App manifest has no AppState object: {manifest_path}")
        return None
    
    app_id, name, install_dir = (app_state.get(key) for key in ("appid", "name", "installdir"))
    if not all(isinstance(value, str) and value for value in (app_id, name, install_dir)):
        warnings.append(f"App manifest is missing appid, name, or installdir: {manifest_path}")
        return None
    if app_id != manifest_app_id:
        warnings.append(f"App ID does not match manifest filename: {manifest_path}")
        return None
    if not Validator.Paths.is_relative(install_dir.replace("\\", "/")):
        warnings.append(f"Unsafe install directory in app manifest: {manifest_path}")
        return None
    
    candidate_path = (common_dir / install_dir).resolve(strict=False)
    try:
        candidate_path.relative_to(common_dir)
    except ValueError:
        warnings.append(f"Install directory escapes the Steam common folder: {manifest_path}")
        return None
    
    game_path = str(candidate_path) if candidate_path.is_dir() else None
    if game_path is None:
        warnings.append(f"Installed game directory is unavailable: {candidate_path}")
    updated = app_state.get("LastUpdated")
    return InstalledApp(
        app_id=app_id, name=name, install_dir=install_dir, library_path=str(library), game_path=game_path,
        last_updated=int(updated) if isinstance(updated, str) and updated.isdigit() else 0,
    )


# Only Linux Steam picks between a native build and Proton per game.
_READS_COMPAT_TOOLS = sys.platform.startswith("linux")


def _proton_forced_apps(steam_root: Path) -> frozenset[str] | None:
    """App ids with a compatibility tool chosen in Steam (Properties > Compatibility). A game with a native build
    runs that build unless it has one; Steam's default tool (app "0") only covers games without one.
    None when unknown: not Linux, or Steam's config can't be read."""
    if not _READS_COMPAT_TOOLS:
        return None
    try:
        node: object = read_vdf(steam_root / "config" / "config.vdf")
    except (OSError, UnicodeError, VdfParseError) as error:
        log.warning("Could not read Steam's compatibility tool choices: %s", error)
        return None
    for key in ("InstallConfigStore", "Software", "Valve", "Steam", "CompatToolMapping"):
        node = next((value for name, value in node.items() if name.casefold() == key.casefold()), None) if isinstance(node, dict) else None
    if not isinstance(node, dict):
        return frozenset()
    return frozenset(app for app, entry in node.items() if app != "0" and isinstance(entry, dict) and entry.get("name"))


def scan_steam_libraries(steam_roots: Sequence[Path]) -> SteamScanReport:
    libraries: list[Path] = []
    warnings: list[str] = []
    seen_libraries: set[str] = set()
    steam_of: dict[str, int] = {}
    for index, steam_root in enumerate(steam_roots):
        found, root_warnings = _library_roots(steam_root)
        warnings.extend(root_warnings)
        for library in found:
            _add_unique_path(libraries, seen_libraries, library)
            steam_of.setdefault(str(library), index)
    forced_by_root = [_proton_forced_apps(steam_root) for steam_root in steam_roots]

    apps: list[InstalledApp] = []
    for library in libraries:
        if not library.is_dir():
            warnings.append(f"Steam library is unavailable: {library}")
            continue
        
        apps_dir = steam_layout.apps_dir(library)
        if not apps_dir.is_dir():
            warnings.append(f"Steam library has no {apps_dir.name} directory: {library}")
            continue

        common_dir = steam_layout.games_dir(library).resolve(strict=False)
        try:
            manifests = steam_layout.manifests(library)
        except OSError as error:
            warnings.append(f"Could not enumerate manifests in {apps_dir}: {error}")
            continue

        log.info("Reading Steam library %s (%d games)", library, len(manifests))
        forced = forced_by_root[steam_of[str(library)]]
        for manifest_path in manifests:
            app = _read_manifest(manifest_path, library, common_dir, warnings)
            if app is not None:
                apps.append(replace(app, proton_forced=None if forced is None else app.app_id in forced))

    apps = _keep_largest_installs(apps, steam_of)
    return SteamScanReport(
        libraries_scanned=len(libraries),
        apps_scanned=len(apps),
        apps=apps,
        warnings=warnings,
    )


def discover_steam_apps() -> SteamScanReport:
    roots = find_steam_roots()
    if not roots:
        return SteamScanReport(
            libraries_scanned=0,
            apps_scanned=0,
            apps=[],
            warnings=["No Steam installation was found in the current user's standard locations."],
        )
    return scan_steam_libraries(roots)
