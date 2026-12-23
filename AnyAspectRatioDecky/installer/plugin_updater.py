import json
import re
import subprocess
from collections.abc import Callable
from pathlib import Path, PurePosixPath
from urllib.parse import unquote, urlparse

from helper import PLUGIN_NAME
from helper.errors import PluginError
from store.mod_sources import repository_path
from utils import files, folders, sizes, text_files, zips
from utils.network import download, final_url

MAX_RELEASE_METADATA_BYTES = 2 * sizes.MIB
MAX_PLUGIN_ZIP_BYTES = 64 * sizes.MIB
MAX_PLUGIN_UNPACKED_BYTES = 128 * sizes.MIB
RESTART_TIMEOUT_SECONDS = 15
_VERSION_PATTERN = re.compile(r"^v?(\d+(?:\.\d+)*)$")


def read_installed_version(plugin_dir: Path) -> str:
    try:
        manifest = text_files.load_json(plugin_dir / "plugin.json")
    except (OSError, ValueError):
        return ""
    version = manifest.get("version") if isinstance(manifest, dict) else None
    return version if isinstance(version, str) else ""


def parse_version(value: str) -> tuple[int, ...] | None:
    match = _VERSION_PATTERN.match(value.strip())
    if match is None:
        return None
    parts = [int(part) for part in match.group(1).split(".")]
    while len(parts) > 1 and parts[-1] == 0:
        parts.pop()
    return tuple(parts)


def latest_release(repository_url: str) -> tuple[str, str]:
    """The repository and the tag of its latest release.

    github.com/<repo>/releases/latest redirects to that release's page; unlike GitHub's API it has no
    60-requests-an-hour limit shared by every device on the network.
    """
    repository = repository_path(repository_url)
    page = unquote(urlparse(final_url(f"https://github.com/{repository}/releases/latest")).path)
    prefix = f"/{repository}/releases/tag/"
    if not page.lower().startswith(prefix.lower()):
        raise PluginError("The repository has no published release yet")
    tag = page[len(prefix):].strip("/")
    if parse_version(tag) is None:
        raise PluginError(f"Latest release tag '{tag}' is not a version number")
    return repository, tag


def plugin_asset(version: str) -> str:
    return f"{PLUGIN_NAME}-{version}.zip"


def check_for_update(
    repository_url: str, installed_version: str, asset: Callable[[str], str] = plugin_asset,
) -> dict[str, object]:
    """Look up the latest release of the repository and report whether it is newer."""
    repository, tag = latest_release(repository_url)
    version = tag.lstrip("vV")
    installed = parse_version(installed_version)
    return {
        "installed_version": installed_version,
        "latest_version": version,
        # An unknown installed version is treated as outdated so a broken install can be repaired.
        "update_available": installed is None or parse_version(tag) > installed,
        "download_url": f"https://github.com/{repository}/releases/download/{tag}/{asset(version)}",
        "release_url": f"https://github.com/{repository}/releases/tag/{tag}",
    }


def _plugin_root_in_archive(names: list[str]) -> str:
    roots = [
        PurePosixPath(name).parent.as_posix()
        for name in names
        if PurePosixPath(name).name == "plugin.json"
    ]
    roots = ["" if root == "." else root for root in roots if root.count("/") == 0]
    if len(roots) != 1:
        raise PluginError(f"The downloaded file is not an {PLUGIN_NAME} plugin zip")
    return roots[0]


def _extract_plugin_zip(archive: Path, plugin_dir: Path) -> str:
    with zips.open_zip(archive, "The downloaded file is not a valid zip") as zip_file:
        members = [info for info in zip_file.infolist() if not info.is_dir()]
        root = _plugin_root_in_archive([info.filename for info in members])
        prefix = f"{root}/" if root else ""
        if sum(info.file_size for info in members) > MAX_PLUGIN_UNPACKED_BYTES:
            raise PluginError("The plugin zip is larger than expected")
        manifest_info = zip_file.getinfo(f"{prefix}plugin.json")
        manifest = json.loads(zips.read_file(zip_file, manifest_info, MAX_RELEASE_METADATA_BYTES, "plugin.json"))
        if manifest.get("name") != PLUGIN_NAME:
            raise PluginError(f"The downloaded file is not an {PLUGIN_NAME} plugin zip")

        plugin_root = plugin_dir.resolve()
        try:
            planned = [
                (info, folders.resolve_inside(plugin_root, info.filename[len(prefix):]))
                for info in members
                if info.filename.startswith(prefix)
            ]
        except ValueError as error:
            raise PluginError("The plugin zip contains an unsafe path") from error
        for info, target in planned:
            zips.extract_file(zip_file, info, target, MAX_PLUGIN_UNPACKED_BYTES, "Plugin file")
        return str(manifest.get("version") or "")


def restart_plugin_loader() -> bool:
    try:
        result = subprocess.run(
            ["systemctl", "restart", "plugin_loader"],
            check=False,
            timeout=RESTART_TIMEOUT_SECONDS,
            capture_output=True,
        )
    except (OSError, subprocess.SubprocessError):
        return False
    return result.returncode == 0


def install_update(
    repository_url: str,
    download_url: str,
    plugin_dir: Path,
    fallback_dir: Path,
) -> dict[str, object]:
    repository = repository_path(repository_url)
    if not download_url.startswith(f"https://github.com/{repository}/releases/download/"):
        raise PluginError("The update must come from the configured repository's releases")

    with folders.temporary() as scratch:
        archive = scratch / Path(urlparse(download_url).path).name
        download(download_url, archive, MAX_PLUGIN_ZIP_BYTES, "Plugin update")
        try:
            version = _extract_plugin_zip(archive, plugin_dir)
        except PermissionError:
            saved = fallback_dir / archive.name
            files.copy(archive, saved)
            return {
                "installed": False,
                "saved_zip": str(saved),
                "file_name": saved.name,
                "size_bytes": saved.stat().st_size,
            }
    return {"installed": True, "version": version, "restarted": restart_plugin_loader()}
