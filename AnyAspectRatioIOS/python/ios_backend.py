"""The desktop backend on iOS: the plugin finds Steam in other LiveContainer guests, and BCD gets the overrides."""
import dataclasses
import json
import logging
import os
import re
import shutil
import sys
from pathlib import Path

APP_DIR = Path(__file__).resolve().parent
# The app bundle keeps the desktop code beside this file; a repository checkout keeps it at the root.
DESKTOP = next(folder for folder in (APP_DIR / "AnyAspectRatioDesktop", APP_DIR.parents[1] / "AnyAspectRatioDesktop")
               if folder.is_dir())
sys.path.insert(0, str(DESKTOP))

import backend  # noqa: E402
import madeira  # noqa: E402

backend.RELEASE_ASSET = re.compile(rf"^{backend.PLUGIN_NAME}-iOS-v?\d+(?:\.\d+)*\.ipa$")
NOT_MADEIRA = (
    "This app can set DLL overrides only for games in Madeira-based apps (Madeira, BCD, ...). "
    "Set them in your game app's own settings for this game."
)


def data_dir() -> Path:
    return Path.home() / "Library" / "Application Support" / backend.PLUGIN_NAME


class IosBackend(backend.DesktopBackend):
    def __init__(self, data_folder: Path | None = None, logger: logging.Logger | None = None) -> None:
        super().__init__(data_folder or data_dir(), logger)
        from helper import platform_hooks
        from helper.errors import PluginError
        from launch_setup import LaunchSetup

        aspect = madeira.screen_aspect()
        platform_hooks.game_resolution = lambda path, default: madeira.game_resolution(madeira.find_game(Path(path)), default, aspect)
        platform_hooks.resolution_mismatch = lambda path: madeira.resolution_mismatch(madeira.find_game(Path(path)), aspect)

        class MadeiraLaunchSetup(LaunchSetup):
            def _bottle(self, game_path: str, record_key: str) -> madeira.ConfigBottle:
                game = madeira.find_game(Path(game_path))
                if game is None:
                    raise PluginError(NOT_MADEIRA)
                return madeira.ConfigBottle(game.config, game.install.name)

        store = self._main.get_store()
        self._launch_setup = MadeiraLaunchSetup(store.data_dir / "wine_overrides.json")
        self._aspect = aspect
        if not store.settings_path.exists():
            width, height = self._bcd_default()
            store.save_settings(dataclasses.replace(store.load_settings(), ini_resolution_width=width,
                                                    ini_resolution_height=height))

    def _bcd_default(self) -> tuple[int, int]:
        return madeira.shape(self._aspect, madeira.DEFAULT_PIXELS)

    def call(self, method: str, *args: object, **kwargs: object) -> object:
        result = super().call(method, *args, **kwargs)
        if method == "get_settings" and isinstance(result, dict) and isinstance(result.get("defaults"), dict):
            result["defaults"]["ini_resolution_width"], result["defaults"]["ini_resolution_height"] = self._bcd_default()
        return result

    def system_info(self) -> dict[str, object]:
        import system_info

        usage = shutil.disk_usage(Path.home())
        return {
            "device": os.environ.get("AAR_DEVICE", "iPad"),
            "os": os.environ.get("AAR_OS", "iPadOS"),
            "disks": [{"path": "This device", "free_bytes": usage.free, "total_bytes": usage.total}],
            "games": system_info.game_counts(self._main.get_store().load_last_scan()),
        }

    def virtual_desktops(self) -> list[dict[str, object]]:
        found = madeira.installs(Path.home())
        label = found[0].name if found else "Madeira"
        return [
            {"label": f"{label} {name}", "width": width, "height": height}
            for name, pixels in (("default", madeira.DEFAULT_PIXELS), ("light", madeira.LIGHT_PIXELS))
            for width, height in [madeira.shape(self._aspect, pixels)]
        ]

    def bcd_controller_fix(self, enabled: bool | None = None) -> dict[str, object]:
        """App-wide SDL setting so SDL2 games see the XInput pad; None only reports. Off restores what was there."""
        records_path = self._main.get_store().data_dir / "bcd_settings.json"
        try:
            records = json.loads(records_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            records = {}
        found = madeira.installs(Path.home())
        configs = [install.global_config for install in found]
        if enabled is True:
            for config in configs:
                previous = madeira.get_value(config, madeira.SDL_RAWINPUT_KEY)
                if previous != "0":
                    records.setdefault(str(config), {"previous": previous})
                    records_path.parent.mkdir(parents=True, exist_ok=True)
                    records_path.write_text(json.dumps(records, indent=2), encoding="utf-8")
                    madeira.set_value(config, madeira.SDL_RAWINPUT_KEY, "0")
        elif enabled is False:
            for path, record in list(records.items()):
                config = Path(path)
                if madeira.get_value(config, madeira.SDL_RAWINPUT_KEY) == "0":
                    madeira.set_value(config, madeira.SDL_RAWINPUT_KEY, record.get("previous"))
                del records[path]
            records_path.parent.mkdir(parents=True, exist_ok=True)
            records_path.write_text(json.dumps(records, indent=2), encoding="utf-8")
        return {
            "available": bool(configs),
            "enabled": bool(configs) and all(madeira.get_value(config, madeira.SDL_RAWINPUT_KEY) == "0" for config in configs),
            "apps": [install.name for install in found],
        }
