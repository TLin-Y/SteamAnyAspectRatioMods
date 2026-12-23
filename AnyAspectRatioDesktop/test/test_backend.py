import logging
import re
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from backend import EXPOSED_METHODS, RELEASE_SUFFIX, DesktopBackend, _drop_wine_overrides, default_data_dir, plugin_root


class DesktopBackendTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.data_dir = Path(tempfile.mkdtemp())
        cls.backend = DesktopBackend(cls.data_dir, logging.Logger("desktop_tests"))

    @classmethod
    def tearDownClass(cls) -> None:
        cls.backend.stop()

    def test_plugin_methods_exist_for_every_exposed_name(self) -> None:
        for name in EXPOSED_METHODS:
            with self.subTest(name=name):
                self.assertTrue(callable(getattr(self.backend._plugin, name)))

    def test_settings_use_the_desktop_data_folder_and_show_the_app_update(self) -> None:
        settings = self.backend.call("get_settings")
        self.assertEqual(str(self.data_dir), settings["paths"]["data_dir"])
        self.assertTrue(settings["self_update_enabled"])
        self.assertEqual("bundled", settings["catalog"]["origin"])

    def test_self_update_and_unknown_methods_are_refused(self) -> None:
        for name in ("install_plugin_update", "_main", "missing"):
            with self.subTest(name=name), self.assertRaises(ValueError):
                self.backend.call(name)

    def test_update_check_offers_this_os_release_file(self) -> None:
        base = "https://github.com/TLin-Y/SteamAnyAspectRatioMods/releases/download/v9.0.0/"
        with (
            mock.patch("installer.plugin_updater.latest_release", return_value=("TLin-Y/SteamAnyAspectRatioMods", "v9.0.0")),
            mock.patch("utils.network.final_url", side_effect=lambda url: url) as head,
        ):
            info = self.backend.call("check_plugin_update")
        self.assertTrue(info["update_available"])
        self.assertEqual("9.0.0", info["latest_version"])
        self.assertEqual(base + f"AnyAspectRatio-Desktop-9.0.0-{RELEASE_SUFFIX}", info["download_url"])
        head.assert_called_once_with(info["download_url"])
        self.assertTrue(info["installed_version"])

    def test_a_release_without_this_os_file_yet_opens_the_release_page(self) -> None:
        from urllib.error import HTTPError

        from utils.network import NetworkError

        missing = NetworkError("HTTP 404: Not Found")
        missing.__cause__ = HTTPError("https://github.com/", 404, "Not Found", None, None)
        with (
            mock.patch("installer.plugin_updater.latest_release", return_value=("TLin-Y/SteamAnyAspectRatioMods", "v9.0.0")),
            mock.patch("utils.network.final_url", side_effect=missing),
        ):
            info = self.backend.call("check_plugin_update")
        self.assertEqual("https://github.com/TLin-Y/SteamAnyAspectRatioMods/releases/tag/v9.0.0", info["download_url"])

    def test_the_linux_x64_and_arm64_files_never_match_each_other(self) -> None:
        from backend import PLUGIN_NAME

        def matches(suffix: str, name: str) -> bool:
            return re.match(rf"^{PLUGIN_NAME}-Desktop-v?\d+(?:\.\d+)*-{re.escape(suffix)}$", name) is not None

        self.assertTrue(matches("Linux.tar.xz", "AnyAspectRatio-Desktop-2.5.0-Linux.tar.xz"))
        self.assertFalse(matches("Linux.tar.xz", "AnyAspectRatio-Desktop-2.5.0-Linux-arm64.tar.xz"))
        self.assertFalse(matches("Linux-arm64.tar.xz", "AnyAspectRatio-Desktop-2.5.0-Linux.tar.xz"))

    def test_data_folder_follows_each_platform_convention(self) -> None:
        home = Path("/home/user")
        cases = (
            ("win32", {"LOCALAPPDATA": "C:/Users/user/AppData/Local"}, Path("C:/Users/user/AppData/Local")),
            ("win32", {}, home / "AppData" / "Local"),
            ("darwin", {"XDG_DATA_HOME": "/ignored"}, home / "Library" / "Application Support"),
            ("linux", {"XDG_DATA_HOME": "/data"}, Path("/data")),
            ("linux", {}, home / ".local" / "share"),
        )
        for platform, environment, base in cases:
            with self.subTest(platform=platform, environment=environment):
                self.assertEqual(base / "AnyAspectRatio", default_data_dir(platform, environment, home))

    def test_installed_games_are_grouped_by_folder_with_supported_ones_marked(self) -> None:
        from unittest.mock import patch

        from scanner.steam_library_scanner import InstalledApp, SteamScanReport

        library = Path("/lib/steamapps/common")
        apps = [
            InstalledApp("1", "Zeta", "Zeta", "/lib", str(library / "Zeta")),
            InstalledApp("2", "alpha", "alpha", "/lib", str(library / "alpha")),
            InstalledApp("3", "Missing", "Missing", "/lib", None),
        ]
        cached = {"report": {"supported_games": [
            {"game_path": str(library / "Zeta"), "steam_app_id": "1"},
            {"game_path": "/games/Own", "steam_app_id": "custom", "app_name": "Own"},
        ]}}
        store = self.backend._main.get_store()
        with (
            patch("scanner.steam_library_scanner.discover_steam_apps", return_value=SteamScanReport(1, 3, apps, [])),
            patch.object(store, "load_last_scan", return_value=cached),
        ):
            groups = self.backend.games_by_folder()
        self.assertEqual([
            {"folder": str(Path("/games")), "games": [{"name": "Own", "path": "/games/Own", "supported": True}]},
            {"folder": str(library), "games": [
                {"name": "alpha", "path": str(library / "alpha"), "supported": False},
                {"name": "Zeta", "path": str(library / "Zeta"), "supported": True},
            ]},
        ], groups)

    def test_native_builds_with_a_launch_script_go_to_steams_launch_options(self) -> None:
        from types import SimpleNamespace

        wrapper = "/g/Celeste.app/Contents/Resources/aar_run.sh"
        game = SimpleNamespace(mod_id="celeste", game_path="/g/Celeste.app/Contents/Resources", launch_wrapper=wrapper)
        setup, steam = mock.Mock(), mock.Mock()
        steam.apply.return_value = steam.remove.return_value = {"currentOptions": "", "updatedOptions": ""}
        with (
            mock.patch("backend.NATIVE_WINDOWS", False),
            mock.patch.object(self.backend, "_find_game", return_value=game),
            mock.patch.object(self.backend, "_launch_setup", setup),
            mock.patch.object(self.backend, "_steam_options", steam),
        ):
            self.backend.launch("read", 504230)
            self.backend.launch("plan_remove", 504230, "celeste", None, game.game_path)
            self.backend.launch("prepare", 504230, "celeste", [], game.game_path)
            self.backend.launch("apply", 504230, "celeste", [], game.game_path, True)
            self.backend.launch("remove", 504230, "celeste", None, game.game_path)
        self.assertEqual([], setup.mock_calls)
        self.assertEqual([
            mock.call.read("504230", game.game_path),
            mock.call.plan_remove("504230:celeste", "504230", game.game_path),
            mock.call.prepare("504230:celeste", "504230", game.game_path, wrapper),
            mock.call.apply("504230:celeste", "504230", game.game_path, wrapper, True),
            mock.call.remove("504230:celeste", "504230", game.game_path, False),
        ], steam.mock_calls)

    def test_launch_actions_use_the_copy_of_the_game_they_were_given(self) -> None:
        from types import SimpleNamespace

        copies = [SimpleNamespace(steam_app_id="1", mod_id="mod", game_path=path) for path in ("/one", "/two")]
        with mock.patch.object(self.backend._main.Plugin, "_scan", return_value=SimpleNamespace(supported_games=copies)):
            self.assertEqual("/two", self.backend._find_game(1, "mod", "/two").game_path)
            self.assertEqual("/one", self.backend._find_game(1, "mod").game_path)
            with self.assertRaisesRegex(ValueError, "no longer installed"):
                self.backend._find_game(1, "mod", "/three")

    def test_macos_drops_overrides_only_for_crossarch_bottles(self) -> None:
        from types import SimpleNamespace

        games = [
            {"game_path": f"/{runtime}/Game", "steam_app_id": "1", "wine_dll_overrides": ["dinput8=n,b"]}
            for runtime in ("CrossArch", "CrossOver", "NotProton", "Whisky")
        ]
        with (
            mock.patch("backend.sys", SimpleNamespace(platform="darwin")),
            mock.patch("backend.NATIVE_WINDOWS", False),
            mock.patch("launch_setup.runtime_label", lambda path, *_: path.split("/")[1]),
            mock.patch.object(self.backend._plugin, "get_cached_scan", mock.AsyncMock(return_value={"report": {"supported_games": games}})),
        ):
            self.backend.call("get_cached_scan")
        self.assertEqual([[], ["dinput8=n,b"], ["dinput8=n,b"], ["dinput8=n,b"]], [game["wine_dll_overrides"] for game in games])

    def test_overrides_are_dropped_only_for_the_games_the_filter_picks(self) -> None:
        report = {"supported_games": [
            {"game_path": "/bottle/Game", "wine_dll_overrides": ["dinput8=n,b"]},
            {"game_path": "/whisky/Game", "wine_dll_overrides": ["winmm=n,b"]},
        ]}
        _drop_wine_overrides("get_cached_scan", {"report": report}, lambda game: game["game_path"].startswith("/bottle"))
        self.assertEqual([[], ["winmm=n,b"]], [game["wine_dll_overrides"] for game in report["supported_games"]])
        _drop_wine_overrides("get_settings", report)
        self.assertEqual(["winmm=n,b"], report["supported_games"][1]["wine_dll_overrides"])

    def test_plugin_root_holds_the_bundled_catalog(self) -> None:
        self.assertTrue((plugin_root() / "catalog.json").is_file())


if __name__ == "__main__":
    unittest.main()
