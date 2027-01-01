import json
import re
from collections.abc import Iterable
from dataclasses import dataclass, replace
from enum import StrEnum
from pathlib import Path, PurePosixPath
from typing import Annotated, Any

from helper import errors
from helper.errors import PluginError
from helper.validated_types import (
    DisplayTag,
    GitHubRepository,
    GitRef,
    HttpsUrl,
    HttpsUrlOrEmpty,
    IniKey,
    IniSection,
    ModId,
    NonBlank,
    NonEmpty,
    RelativePath,
    RelativePathOrEmpty,
    Sha256,
    Sha256OrEmpty,
    SteamAppId,
    WineOverride,
)
from helper.validator import Validator
from utils import text_files
from utils.json_codec import decode, exact_keys, json_field, one_of

CATALOG_SCHEMA_VERSION = 3
REPOSITORY_OWNER = "TLin-Y"


class SourceKind(StrEnum):
    ARCHIVE = "archive"
    DIRECTORY = "directory"
    FILES = "files"
    LOCAL_ARCHIVE = "local_archive"
    AUTHOR_DOWNLOAD = "author_download"

ZIP_SOURCE_KINDS = frozenset((SourceKind.ARCHIVE, SourceKind.LOCAL_ARCHIVE, SourceKind.AUTHOR_DOWNLOAD))
_HASHED_SOURCE_KINDS = frozenset((SourceKind.DIRECTORY, SourceKind.FILES))


class IniValueKind(StrEnum):
    # Width and height keys hold pixels, e.g. Width=1280 and Height=800.
    PIXELS = "pixels"
    # Aspect ratio, e.g. 8 and 5.
    RATIO = "ratio"
    # One key holds both as text, e.g. Resolution="1280x800"
    PIXELS_STRING = "pixels_string"
    # Same, and "auto" is replaced too.
    PIXELS_STRING_AUTO = "pixels_string_auto"

PIXELS_STRING_KINDS = frozenset((IniValueKind.PIXELS_STRING, IniValueKind.PIXELS_STRING_AUTO))

def _sorted_items(mapping: dict[str, Any]) -> tuple[tuple[str, Any], ...]:
    return tuple(sorted(mapping.items()))


@dataclass(frozen=True, slots=True)
class ModSourceFile:
    path: RelativePath
    destination: RelativePath


@dataclass(frozen=True, slots=True)
class ModSource:
    kind: Annotated[
        SourceKind, one_of(SourceKind.ARCHIVE, SourceKind.DIRECTORY, SourceKind.FILES, SourceKind.AUTHOR_DOWNLOAD)
    ]
    path: RelativePath | None = None
    destination: RelativePathOrEmpty = ""
    files: tuple[ModSourceFile, ...] = ()
    repository_url: str = json_field(default="", skip=True)
    repository_ref: str = json_field(default="", skip=True)
    sha256: Sha256OrEmpty = ""
    files_sha256: Sha256OrEmpty = ""
    file_hashes: tuple[tuple[str, str], ...] = json_field(
        default=(), wire=dict[RelativePath, Sha256], convert=_sorted_items,
    )
    page: HttpsUrlOrEmpty = ""
    download_path: str = json_field(default="", skip=True)
    archive_root: str = json_field(default="", skip=True)


@dataclass(frozen=True, slots=True)
class SupportLink:
    label: NonBlank
    url: HttpsUrl


@dataclass(frozen=True, slots=True)
class ModCredit:
    name: NonBlank
    url: HttpsUrlOrEmpty = ""
    support: tuple[SupportLink, ...] = ()


@exact_keys
@dataclass(frozen=True, slots=True)
class LauncherReplacement:
    source: RelativePath
    target: RelativePath
    backup: RelativePath


@exact_keys
@dataclass(frozen=True, slots=True)
class IniResolutionPair:
    section: IniSection
    width: IniKey
    height: IniKey
    kind: Annotated[IniValueKind, one_of(IniValueKind.PIXELS, IniValueKind.RATIO)]


@exact_keys
@dataclass(frozen=True, slots=True)
class IniResolutionString:
    """One "WIDTHxHEIGHT" key."""

    section: IniSection
    key: IniKey
    replace_auto: bool = False

    def as_pair(self) -> IniResolutionPair:
        kind = IniValueKind.PIXELS_STRING_AUTO if self.replace_auto else IniValueKind.PIXELS_STRING
        return IniResolutionPair(self.section, self.key, self.key, kind)


@exact_keys
@dataclass(frozen=True, slots=True)
class ModBackup:
    target: RelativePath
    backup: RelativePath


@exact_keys
@dataclass(frozen=True, slots=True)
class NativeBuild:
    executable: RelativePath
    launch_wrapper: RelativePath
    mod_folder: RelativePathOrEmpty = ""


# "Kingdom-Hearts-HD-2.8-v1.0.1.zip" is 1.0.1: the last number with dots. The author adds a letter at times (1.2.3b).
_ZIP_VERSION = re.compile(r"(?<![0-9.])\d+(?:\.\d+){1,3}[a-z]?(?![0-9A-Za-z])")


@dataclass(frozen=True, slots=True)
class ModDefinition:
    mod_id: ModId = json_field("id")
    name: NonEmpty
    steam_app_id: SteamAppId
    install_dir: RelativePath
    source: ModSource
    files: tuple[RelativePath, ...]
    wine_dll_overrides: tuple[WineOverride, ...]
    executable: RelativePathOrEmpty = ""
    ini_file: RelativePath | None = None
    credits: tuple[ModCredit, ...] = ()
    manual: bool = False
    executable_alternatives: tuple[RelativePath, ...] = ()
    backup_file: RelativePath | None = None
    offline_only: bool = False
    launcher_replacement: LauncherReplacement | None = None
    display_tags: tuple[DisplayTag, ...] = ()
    ini_resolution: tuple[IniResolutionPair, ...] = ()
    backups: tuple[ModBackup, ...] = ()
    # Other copies of the game (e.g. a DLC edition in a subfolder): the files go there too when it exists.
    mirror_destinations: tuple[RelativePath, ...] = ()
    linux: NativeBuild | None = None
    macos: NativeBuild | None = None
    # What older versions installed and this one does not, with every checksum: written by scripts/retired_files.py.
    retired_files: tuple[tuple[str, tuple[str, ...]], ...] = json_field(
        default=(), wire=dict[RelativePath, tuple[Sha256, ...]], convert=_sorted_items,
    )

    @property
    def authors(self) -> tuple[str, ...]:
        return tuple(credit.name for credit in self.credits)

    @property
    def version(self) -> str:
        """The version in the zip's name, such as 1.0.7; empty when the name has none."""
        versions = _ZIP_VERSION.findall(PurePosixPath(self.source.path or "").name)
        return versions[-1] if versions else ""

    @property
    def file_backups(self) -> tuple[ModBackup, ...]:
        if self.backup_file is not None:
            return (ModBackup(self.files[0], self.backup_file),)
        return self.backups

    @property
    def executables(self) -> tuple[str, ...]:
        return (self.executable, *self.executable_alternatives) if self.executable else self.executable_alternatives


@dataclass(frozen=True, slots=True)
class _EntryExtras:
    ini_resolution_strings: tuple[IniResolutionString, ...] = ()


@dataclass(frozen=True, slots=True)
class SourceRepository:
    url: GitHubRepository
    ref: GitRef


@dataclass(frozen=True, slots=True)
class _CatalogDocument:
    source_repository: SourceRepository
    mods: tuple[object, ...]
    default_credits: tuple[ModCredit, ...] = ()
    author_downloads: tuple[object, ...] = ()

def _first_repeat(values: Iterable[str]) -> str | None:
    seen: set[str] = set()
    for value in values:
        if value in seen:
            return value
        seen.add(value)
    return None


def _folder(path: str) -> PurePosixPath:
    return PurePosixPath(path).parent


def _folded(paths: Iterable[str]) -> set[str]:
    return {path.casefold() for path in paths}


def _reserved_paths(mod: ModDefinition) -> set[str]:
    return set(mod.files) | set(mod.executables)


def _check_executable(mod: ModDefinition) -> None:
    if not mod.executable and not mod.manual:
        raise PluginError("executable is missing")
    if repeat := _first_repeat(mod.executables):
        raise PluginError(f"executable_alternatives repeats {repeat}")


def _check_files(mod: ModDefinition) -> None:
    if not mod.files:
        raise PluginError("files is empty")
    if repeat := _first_repeat(mod.files):
        raise PluginError(f"files repeats {repeat}")
    if mod.ini_file is not None and mod.ini_file not in mod.files:
        raise PluginError("ini_file must be listed in files")
    if used := _folded(mod.files) & _folded(path for path, _ in mod.retired_files):
        raise PluginError(f"retired_files names {min(used)}, which is still in files")


def _check_source(mod: ModDefinition) -> None:
    source = mod.source
    is_file_list = source.kind == SourceKind.FILES
    if source.kind == SourceKind.AUTHOR_DOWNLOAD:
        if not source.page:
            raise PluginError("source.page is missing")
        if source.sha256 or source.path is not None or source.files or source.file_hashes or source.files_sha256:
            raise PluginError("an author download keeps nothing in the repository: only its page and files")
        return
    if source.page:
        raise PluginError("source.page is only for author_download sources")

    if is_file_list:
        if source.path is not None:
            raise PluginError("source.path is only for archive and directory sources")
        if {item.destination for item in source.files} != set(mod.files):
            raise PluginError("source.files destinations must match files")
    else:
        if source.path is None:
            raise PluginError("source.path is missing")
        if source.files:
            raise PluginError("source.files is only for files sources")
        
    if source.files_sha256 and source.kind != SourceKind.ARCHIVE:
        raise PluginError("source.files_sha256 is only for archive sources")
    if source.file_hashes and source.kind not in _HASHED_SOURCE_KINDS:
        raise PluginError("source.file_hashes is only for files and directory sources")
    if unlisted := sorted({path for path, _ in source.file_hashes} - set(mod.files)):
        raise PluginError(f"source.file_hashes names {unlisted[0]}, which is not in files")


def _check_ini(mod: ModDefinition) -> None:
    if mod.ini_resolution and (mod.ini_file is None or mod.manual):
        raise PluginError("ini_resolution needs an ini_file and a mod that is not manual")
    
    seen: set[tuple[str, str]] = set()
    for pair in mod.ini_resolution:
        keys = {(pair.section.casefold(), name.casefold()) for name in (pair.width, pair.height)}
        expected = 1 if pair.kind in PIXELS_STRING_KINDS else 2
        if len(keys) != expected or keys & seen:
            raise PluginError(f"ini_resolution repeats a key in [{pair.section}]")
        seen |= keys


def _check_backup(mod: ModDefinition) -> None:
    reserved = _folded(_reserved_paths(mod))
    if mod.backup_file is not None and (
        len(mod.files) != 1
        or _folder(mod.files[0]) != _folder(mod.backup_file)
        or mod.backup_file.casefold() in reserved
    ):
        raise PluginError("backup_file must sit beside the mod's only file under a free name")
    if mod.backups and (mod.backup_file is not None or mod.manual):
        raise PluginError("backups cannot be combined with backup_file or a manual mod")
    
    taken = reserved | _folded(mod_log_names(mod.files))
    targets: set[str] = set()
    for item in mod.backups:
        if (
            item.target not in mod.files
            or item.target == mod.ini_file
            or item.target.casefold() in targets
            or item.backup.casefold() in taken
            or _folder(item.target) != _folder(item.backup)
        ):
            raise PluginError(
                f"backups: {item.target} must be a mod file, not the INI, backed up once beside itself under a free name"
            )
        targets.add(item.target.casefold())
        taken.add(item.backup.casefold())


def _check_launcher(mod: ModDefinition) -> None:
    """An offline mod without other backups may swap the game's launcher for one of its files."""
    launcher = mod.launcher_replacement
    if launcher is None:
        return
    if not mod.offline_only or mod.manual or mod.backup_file is not None or mod.backups:
        raise PluginError("launcher_replacement is only for offline_only mods without backups")
    
    reserved = _reserved_paths(mod)
    if (
        len({launcher.source, launcher.target, launcher.backup}) != 3
        or launcher.source not in reserved
        or launcher.target in mod.files
        or launcher.target == mod.executable
        or launcher.backup in reserved
        or _folder(launcher.target) != _folder(launcher.backup)
    ):
        raise PluginError("launcher_replacement must copy a mod file over another launcher, backed up beside it")


def _check_mirrors(mod: ModDefinition) -> None:
    if not mod.mirror_destinations:
        return
    destination = mod.source.destination
    if (
        mod.source.kind not in ZIP_SOURCE_KINDS
        or not destination
        or mod.manual
        or mod.file_backups
        or mod.launcher_replacement is not None
        or mod.linux is not None
        or mod.macos is not None
    ):
        raise PluginError("mirror_destinations needs an archive with a destination and no backups, launcher or native build")
    if _first_repeat(_folded((destination, *mod.mirror_destinations))):
        raise PluginError("mirror_destinations repeats a destination")


def mirrored(mod: ModDefinition, destination: str) -> ModDefinition:
    def moved(path: str) -> str:
        return f"{destination}/{path.removeprefix(mod.source.destination + '/')}"

    return replace(
        mod,
        source=replace(mod.source, destination=destination),
        files=tuple(moved(path) for path in mod.files),
        ini_file=None if mod.ini_file is None else moved(mod.ini_file),
        mirror_destinations=(),
    )


def _check_mod(mod: ModDefinition) -> None:
    _check_executable(mod)
    _check_files(mod)
    _check_source(mod)
    _check_ini(mod)
    _check_backup(mod)
    _check_launcher(mod)
    _check_mirrors(mod)
    for system, build in (("linux", mod.linux), ("macos", mod.macos)):
        if build is not None and build.launch_wrapper not in mod.files:
            raise PluginError(f"{system}.launch_wrapper must be listed in files")
    if repeat := _first_repeat(mod.display_tags):
        raise PluginError(f"display_tags repeats {repeat}")


def mod_log_names(files: tuple[str, ...] | list[str]) -> list[str]:
    """The <name>.log written beside each .asi plugin, and beside each .dll that comes with its own .ini."""
    stems = {str(PurePosixPath(path).with_suffix("")).casefold() for path in files if Validator.Files.has_extension(path, ".ini")}
    return list(dict.fromkeys(
        str(PurePosixPath(path).with_suffix(".log"))
        for path in files
        if Validator.Files.has_extension(path, ".asi")
        or (Validator.Files.has_extension(path, ".dll") and str(PurePosixPath(path).with_suffix("")).casefold() in stems)
    ))


def summarize_credits(
    mods: tuple[ModDefinition, ...], applied_mod_ids: frozenset[str] = frozenset(),
) -> list[dict[str, object]]:
    """Group mods by author name: the repository owner first, then most applied, then most mods; applied mods first.

    One author credited slightly differently in two entries is listed once, with every link once.
    Authors whose mods are all author downloads (not hosted or tested here) come last.
    """
    credits: dict[str, list[ModCredit]] = {}
    authors: dict[str, list[ModDefinition]] = {}
    for mod in mods:
        for credit in mod.credits:
            key = credit.name.casefold()
            if credit not in credits.setdefault(key, []):
                credits[key].append(credit)
            if mod not in authors.setdefault(key, []):
                authors[key].append(mod)

    def external(owned: list[ModDefinition]) -> bool:
        return all(mod.source.kind == SourceKind.AUTHOR_DOWNLOAD for mod in owned)

    def support(key: str) -> list[dict[str, str]]:
        links = {link.url: link.label for credit in credits[key] for link in credit.support}
        return [{"label": label, "url": url} for url, label in links.items()]

    return [
        {
            "name": credits[key][0].name,
            "url": next((credit.url for credit in credits[key] if credit.url), ""),
            "support": support(key),
            "external": external(owned),
            "mod_count": len(owned),
            "mods": [
                {"id": mod.mod_id, "name": mod.name, "version": mod.version, "applied": mod.mod_id in applied_mod_ids}
                for mod in sorted(owned, key=lambda mod: (mod.mod_id not in applied_mod_ids, mod.name.lower()))
            ],
        }
        for key, owned in sorted(
            authors.items(), key=lambda item: (
                external(item[1]),
                credits[item[0]][0].name != REPOSITORY_OWNER,
                -sum(mod.mod_id in applied_mod_ids for mod in item[1]),
                -len(item[1]),
                item[0],
            )
        )
    ]


def _entry_label(entry: object, index: int) -> str:
    mod_id = entry.get("id") if isinstance(entry, dict) else None
    return mod_id if isinstance(mod_id, str) and mod_id else str(index)


def _parse_mod(
    entry: object,
    index: int,
    repository: SourceRepository,
    default_credits: tuple[ModCredit, ...],
    author_download: bool = False,
) -> ModDefinition:
    with errors.wrap(f"Mod catalog entry {_entry_label(entry, index)}"):
        mod = decode(entry, ModDefinition)
        if (mod.source.kind == SourceKind.AUTHOR_DOWNLOAD) != author_download:
            raise PluginError("author_download sources go in author_downloads, and only they do")
        extras = decode(entry, _EntryExtras)
        mod = replace(
            mod,
            source=replace(mod.source, repository_url=repository.url, repository_ref=repository.ref),
            credits=mod.credits or default_credits,
            ini_resolution=mod.ini_resolution + tuple(item.as_pair() for item in extras.ini_resolution_strings),
        )
        _check_mod(mod)
    return mod


def _read_catalog_document(path: Path, content: bytes | None = None) -> _CatalogDocument:
    try:
        document = text_files.load_json(path) if content is None else json.loads(content.decode(text_files.TEXT_ENCODING))
    except json.JSONDecodeError as error:
        raise PluginError(f"Mod catalog is not valid JSON: {error}") from error
    version = document.get("schema_version") if isinstance(document, dict) else None
    if type(version) is not int or version != CATALOG_SCHEMA_VERSION:
        raise PluginError(f"Unsupported mod catalog schema version: {version}")
    with errors.wrap("Mod catalog"):
        return decode(document, _CatalogDocument)


def bundled_catalog_path() -> Path:
    """catalog.json at the plugin root; store builds keep this package under py_modules/."""
    package_root = Path(__file__).resolve().parents[1]
    plugin_root = package_root.parent if package_root.name == "py_modules" else package_root
    return plugin_root / "catalog.json"


def read_catalog_repository(path: Path | None = None) -> tuple[str, str]:
    repository = _read_catalog_document(bundled_catalog_path() if path is None else path).source_repository
    return repository.url, repository.ref


def load_mod_catalog(
    path: Path | None = None,
    *,
    content: bytes | None = None,
    repository_url: str | None = None,
    repository_ref: str | None = None,
) -> tuple[ModDefinition, ...]:
    document = _read_catalog_document(bundled_catalog_path() if path is None else path, content)
    repository = SourceRepository(
        repository_url or document.source_repository.url,
        repository_ref or document.source_repository.ref,
    )
    mods = tuple(
        _parse_mod(entry, index, repository, document.default_credits)
        for index, entry in enumerate(document.mods)
    ) + tuple(
        _parse_mod(entry, index, repository, document.default_credits, author_download=True)
        for index, entry in enumerate(document.author_downloads)
    )
    
    if repeat := _first_repeat(mod.mod_id for mod in mods):
        raise PluginError(f"Duplicate mod ID in catalog: {repeat}")
    return mods
