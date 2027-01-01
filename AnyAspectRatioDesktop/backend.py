import asyncio
import importlib
import logging
import platform
import os
import sys
import types
from pathlib import Path

PLUGIN_NAME = "AnyAspectRatio"

# The frontend's callables, minus the Decky self-updater (desktop releases update separately).
EXPOSED_METHODS = (
    "add_custom_game_dir",
    "remove_custom_game_dir",
    "exclude_game",
    "include_game",
    "clear_local_data",
    "clear_matched_game",
    "get_cached_scan",
    "get_credits",
    "get_disk_usage",
    "get_log",
    "get_mod_ini",
    "get_mod_log",
    "get_mod_readme",
    "get_offline_mode",
    "get_language",
    "set_language",
    "get_settings",
    "get_downloads_folder",
    "import_author_download",
    "import_offline_pack",
    "save_mod_ini",
    "save_settings",
    "scan_supported_games",
    "select_matched_game",
    "set_mod_applied",
    "set_offline_mode",
    "set_ini_resolution",
    "update_dependencies",
    "refresh_catalog",
)


NATIVE_WINDOWS = sys.platform == "win32"
# build.py names the release files AnyAspectRatio-Desktop-<version>-<suffix>.
RELEASE_SUFFIX = {"win32": "Windows.exe", "darwin": "macOS.zip"}.get(
    sys.platform, "Linux-arm64.tar.xz" if platform.machine().lower() in ("aarch64", "arm64") else "Linux.tar.xz",
)


def _scanned_games(method: str, result: object) -> list[dict]:
    if method == "get_cached_scan" and isinstance(result, dict):
        result = result.get("report")
    elif method != "scan_supported_games":
        return []
    return result.get("supported_games", []) if isinstance(result, dict) else []


def _drop_wine_overrides(method: str, result: object, drop=lambda game: True) -> None:
    """Where the ASI loader DLL loads from the game folder anyway, the UI must not plan launch options or overrides."""
    for game in _scanned_games(method, result):
        if drop(game):
            game["wine_dll_overrides"] = []


def _describe_runtimes(method: str, result: object, home: Path) -> None:
    from launch_setup import runtime_label

    for game in _scanned_games(method, result):
        if game.get("game_path"):
            native = bool(game.get("launch_wrapper")) or game.get("native_build") in ("linux", "macos")
            game["runtime"] = runtime_label(game["game_path"], str(game.get("steam_app_id", "")), native, home, sys.platform)


def _mark_unstarted(method: str, result: object, home: Path) -> None:
    """Linux: a Proton game's overrides go into its prefix, which Proton makes on the game's first start.
    A native build still waiting for Proton already says what to do, so it gets no second message."""
    from launch_setup import prefix_missing

    for game in _scanned_games(method, result):
        game["needs_first_start"] = (
            bool(game.get("wine_dll_overrides")) and not game.get("launch_wrapper") and bool(game.get("game_path"))
            and game.get("native_build") not in ("linux", "macos")
            and prefix_missing(game["game_path"], str(game.get("steam_app_id", "")), home)
        )


# The packaged app's unpacked files (PyInstaller); None when run from a checkout.
BUNDLE_DIR = getattr(sys, "_MEIPASS", None)


_BUNDLED_QT_VARIABLES = (
    "LD_LIBRARY_PATH", "QT_PLUGIN_PATH", "QML2_IMPORT_PATH", "QT_STYLE_OVERRIDE", "QTWEBENGINE_CHROMIUM_FLAGS",
)


def system_environment() -> dict[str, str]:
    """The environment for programs of the system (xdg-open, wine).

    On Linux the packaged app points LD_LIBRARY_PATH (the user's value kept in LD_LIBRARY_PATH_ORIG) and
    Qt's variables at its own bundled Qt; a system file manager or browser must not load those.
    """
    environment = dict(os.environ)
    if BUNDLE_DIR and sys.platform.startswith("linux"):
        original = environment.pop("LD_LIBRARY_PATH_ORIG", None)
        for name in _BUNDLED_QT_VARIABLES:
            environment.pop(name, None)
        if original is not None:
            environment["LD_LIBRARY_PATH"] = original
    return environment


def plugin_root() -> Path:
    """The Decky plugin folder; the packaged app keeps its catalog.json at the bundle root."""
    return Path(BUNDLE_DIR) if BUNDLE_DIR else Path(__file__).resolve().parents[1] / "AnyAspectRatioDecky"


def default_data_dir(platform: str = sys.platform, environment=os.environ, home: Path | None = None) -> Path:
    home = Path.home() if home is None else home
    if platform == "win32":
        base = environment.get("LOCALAPPDATA") or home / "AppData" / "Local"
    elif platform == "darwin":
        base = home / "Library" / "Application Support"
    else:
        base = environment.get("XDG_DATA_HOME") or home / ".local" / "share"
    return Path(base) / PLUGIN_NAME


def load_plugin_module(data_dir: Path, logger: logging.Logger):
    """Decky's main.py, imported with a stand-in `decky` module that supplies the logger and data folder."""
    decky = types.ModuleType("decky")
    decky.logger = logger
    decky.DECKY_PLUGIN_RUNTIME_DIR = str(data_dir)
    sys.modules["decky"] = decky
    root = str(plugin_root())
    if root not in sys.path:
        sys.path.insert(0, root)
    main = importlib.import_module("main")
    main.SELF_UPDATE_ENABLED = False
    return main


class DesktopBackend:
    """Runs the Decky plugin's RPC methods synchronously, one event loop per call."""

    def __init__(self, data_dir: Path | None = None, logger: logging.Logger | None = None) -> None:
        if logger is None:
            logger = logging.getLogger(PLUGIN_NAME)
            logger.setLevel(logging.INFO)
        self._main = load_plugin_module(data_dir or default_data_dir(), logger)
        self._plugin = self._main.Plugin()
        from launch_setup import LaunchSetup  # Imports the plugin packages, so only after load_plugin_module.
        from steam_launch_options import SteamLaunchOptions

        data = self._main.get_store().data_dir
        self._launch_setup = LaunchSetup(data / "wine_overrides.json")
        self._steam_options = SteamLaunchOptions(data / "steam_launch_options.json")

    def launch(
        self, action: str, app_id: int | str, mod_id: str | None = None, groups: list[str] | str | None = None,
        game_path: str | None = None, quit_steam: bool = False,
    ) -> object:
        """Read, plan, add or remove a game's Wine DLL overrides (the desktop stand-in for Steam launch options)."""
        if NATIVE_WINDOWS:
            raise self._main.PluginError("Windows games load the mod's DLL from their own folder; nothing to set.")
        game = self._find_game(app_id, mod_id, game_path)
        if game.launch_wrapper:
            return self._launch_wrapper(action, str(app_id), game, bool(quit_steam))
        if action == "plan_remove":
            return {"steamRunning": False}
        setup = self._launch_setup
        record_key = f"{app_id}:{game.mod_id}"
        with self._main.log.on_error(f"Wine override {action} failed: {game.mod_id}"):
            required = list(game.wine_dll_overrides)
            if action == "info":
                return setup.info(record_key, game.game_path, required)
            if action == "set":
                saved = setup.set_overrides(record_key, game.game_path, game.executable_path, str(groups or ""), required)
                self._main.log.info("Wine overrides set: %s -> %s", game.mod_id, saved)
                return saved
            if action == "read":
                return setup.read(record_key, game.game_path, required)
            if action == "prepare":
                return setup.prepare(record_key, game.game_path, groups or [])
            if action == "apply":
                result = setup.apply(record_key, game.game_path, game.executable_path, groups or [])
            elif action == "remove":
                result = setup.remove(record_key, game.game_path, game.executable_path)
            else:
                raise ValueError(f"Unknown launch action: {action}")
        self._main.log.info("Wine overrides %s: %s %s -> %s", action, game.mod_id, result["currentOptions"], result["updatedOptions"])
        return result

    def _launch_wrapper(self, action: str, app_id: str, game, quit_steam: bool) -> object:
        options = self._steam_options
        record_key = f"{app_id}:{game.mod_id}"
        with self._main.log.on_error(f"Steam launch options {action} failed: {game.mod_id}"):
            if action == "plan_remove":
                return options.plan_remove(record_key, app_id, game.game_path)
            if action == "read":
                return options.read(app_id, game.game_path)
            if action == "prepare":
                return options.prepare(record_key, app_id, game.game_path, game.launch_wrapper)
            if action == "apply":
                result = options.apply(record_key, app_id, game.game_path, game.launch_wrapper, quit_steam)
            elif action == "remove":
                result = options.remove(record_key, app_id, game.game_path, quit_steam)
            else:
                raise ValueError(f"Unknown launch action: {action}")
        self._main.log.info("Steam launch options %s: %s %s -> %s", action, game.mod_id, result["currentOptions"], result["updatedOptions"])
        return result

    def system_info(self) -> dict[str, object]:
        import system_info

        store = self._main.get_store()
        return {
            "device": system_info.device_name(),
            "os": system_info.os_name(),
            "disks": system_info.disks(),
            "games": system_info.game_counts(store.load_last_scan()),
        }

    def games_by_folder(self) -> list[dict[str, object]]:
        """Every installed Steam game and folder game, grouped by the folder that holds them."""
        from scanner.steam_library_scanner import discover_steam_apps
        from scanner.supported_game_scanner import CUSTOM_APP_ID

        cached = self._main.get_store().load_last_scan() or {}
        scanned = cached.get("report", {}).get("supported_games", []) if isinstance(cached, dict) else []
        supported = {game.get("game_path") for game in scanned if isinstance(game, dict)}
        games = [(app.name, app.game_path) for app in discover_steam_apps().apps if app.game_path]
        games += [
            (game.get("app_name", ""), game["game_path"]) for game in scanned
            if isinstance(game, dict) and game.get("steam_app_id") == CUSTOM_APP_ID and game.get("game_path")
        ]
        groups: dict[str, dict[str, dict[str, object]]] = {}
        for name, path in games:
            groups.setdefault(str(Path(path).parent), {})[path] = {"name": name, "path": path, "supported": path in supported}
        return [
            {"folder": folder, "games": sorted(entries.values(), key=lambda game: str(game["name"]).casefold())}
            for folder, entries in sorted(groups.items(), key=lambda item: item[0].casefold())
        ]

    def virtual_desktops(self) -> list[dict[str, object]]:
        import system_info

        return system_info.virtual_desktops()

    def _find_game(self, app_id: int, mod_id: str | None, game_path: str | None = None):
        games = [
            game for game in self._main.Plugin._scan().supported_games
            if game.steam_app_id == str(app_id) and game.game_path and (mod_id is None or game.mod_id == mod_id)
            and (not game_path or game.game_path == game_path)
        ]
        if not games:
            raise self._main.PluginError("The game is no longer installed. Scan again and retry.")
        return games[0]

    @staticmethod
    def release_asset_name(version: str) -> str:
        return f"{PLUGIN_NAME}-Desktop-{version}-{RELEASE_SUFFIX}"

    def check_app_update(self) -> dict[str, object]:
        """The Decky updater's check, but for this OS's desktop release file."""
        from installer.plugin_updater import check_for_update, read_installed_version
        from utils.network import NetworkError, final_url, is_not_found

        with self._main.log.on_error("App update check failed"):
            result = check_for_update(
                self._plugin._update_repository(), read_installed_version(plugin_root()),
                self.release_asset_name,
            )
        if result["update_available"]:
            try:
                final_url(str(result["download_url"]))
            except NetworkError as error:
                if is_not_found(error):
                    # Uploaded after the release is published, or not built for this system: open the release page.
                    self._main.log.info("Release %s has no file for this system yet", result["latest_version"])
                    result["download_url"] = result["release_url"]
                else:
                    self._main.log.warning("Could not check the release file: %s", error)
        return result

    def call(self, method: str, *args: object, **kwargs: object) -> object:
        if method == "check_plugin_update":
            return self.check_app_update()
        if method not in EXPOSED_METHODS:
            raise ValueError(f"Unknown method: {method}")
        result = asyncio.run(getattr(self._plugin, method)(*args, **kwargs))
        if sys.platform == "darwin" or sys.platform.startswith("linux"):
            _describe_runtimes(method, result, Path.home())
        if NATIVE_WINDOWS:
            _drop_wine_overrides(method, result)
        elif sys.platform == "darwin":
            _drop_wine_overrides(method, result, lambda game: game.get("runtime") == "CrossArch")
        else:
            _mark_unstarted(method, result, Path.home())
        if method == "get_settings" and isinstance(result, dict):
            result["self_update_enabled"] = True  # Shows the update check; installing opens the download.
        return result

    def start(self) -> None:
        self._main.log.info("Desktop app started")  # The page fetches the newest catalog when it opens.

    def stop(self) -> None:
        self._main.log.info("Desktop app stopped")
        self._main.log.close()
