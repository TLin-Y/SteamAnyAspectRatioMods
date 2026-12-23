from unittest.mock import patch

from support.builders import app_for, archive_source, mod
from support.plugin import PluginTest

from helper.errors import PluginError
from store.plugin_store import MAX_EXCLUDED_GAMES, Settings

FIX = mod(archive_source(), "fix.asi", steam_app_id="1001")
OTHER = mod(archive_source(), "other.asi", mod_id="other", steam_app_id="1002")
ONLINE = mod(archive_source(), "online.asi", mod_id="online", steam_app_id="1003", offline_only=True)


class ExcludedGameTests(PluginTest):
    def test_a_game_is_hidden_once_kept_by_other_settings_and_shown_again(self) -> None:
        hidden = [["steam:1001", "Fix Game"]]
        self.assertEqual(hidden, self.call("exclude_game", "1001", str(self.game), " Fix Game ")["excluded_games"])
        self.assertEqual(hidden, self.call("exclude_game", "1001", "/elsewhere", "Renamed")["excluded_games"])
        self.call("save_settings", "", "", "", "", "1600", "900")
        self.assertEqual((("steam:1001", "Fix Game"),), self.store.load_settings().excluded_games)
        self.assertEqual(hidden, [list(item) for item in self.call("get_settings")["settings"]["excluded_games"]])
        self.assertEqual([], self.call("include_game", "steam:1001")["excluded_games"])
        self.assertEqual((), self.store.load_settings().excluded_games)

    def test_folder_games_are_hidden_by_their_folder(self) -> None:
        self.assertEqual([["folder:/games/One", "/games/One"]], self.call("exclude_game", "custom", "/games/One", "")["excluded_games"])

    def test_bad_input_and_too_many_games_are_refused(self) -> None:
        for args in (("", "/g", "x"), (1001, "/g", "x"), ("1001", None, "x")):
            with self.subTest(args=args), self.assertRaises(PluginError):
                self.call("exclude_game", *args)
        self.store.save_settings(Settings(excluded_games=tuple((f"steam:{n}", "x") for n in range(MAX_EXCLUDED_GAMES))))
        with self.assertRaisesRegex(PluginError, "At most"):
            self.call("exclude_game", "99999", "/g", "x")

    def test_a_saved_list_of_the_wrong_shape_is_ignored(self) -> None:
        self.store.settings_path.write_text('{"excluded_games": [["steam:1"], 2], "offline_mode": true}', encoding="utf-8")
        settings = self.store.load_settings()
        self.assertEqual(((), True), (settings.excluded_games, settings.offline_mode))

    def test_scans_and_the_cached_scan_mark_hidden_games(self) -> None:
        report = lambda: self.report(FIX, OTHER, apps=[app_for(FIX, self.game), app_for(OTHER, self.folder("other"))])
        with self.catalog(lambda: (FIX, OTHER), report):
            self.call("exclude_game", "1001", str(self.game), "Fix Game")
            scanned = self.call("scan_supported_games")
            flags = {game["mod_id"]: game["excluded"] for game in scanned["supported_games"]}
            self.assertEqual({FIX.mod_id: True, "other": False}, flags)
            self.call("include_game", "steam:1001")
            cached = self.call("get_cached_scan")["report"]["supported_games"]
            self.assertEqual({FIX.mod_id: False, "other": False}, {game["mod_id"]: game["excluded"] for game in cached})

    def scan_flags(self, applied: bool = False) -> dict[str, bool]:
        folder = self.folder("online")
        if applied:
            (folder / "online.asi").write_bytes(b"mod")
        report = lambda: self.report(FIX, ONLINE, apps=[app_for(FIX, self.game), app_for(ONLINE, folder)])
        with self.catalog(lambda: (FIX, ONLINE), report):
            return {game["mod_id"]: game["excluded"] for game in self.call("scan_supported_games")["supported_games"]}

    def test_offline_only_mods_start_excluded_until_the_user_includes_them(self) -> None:
        self.assertEqual({FIX.mod_id: False, "online": True}, self.scan_flags())
        self.call("include_game", "steam:1003")
        self.assertEqual(("steam:1003",), self.store.load_settings().included_games)
        self.assertEqual({FIX.mod_id: False, "online": False}, self.scan_flags())
        self.call("exclude_game", "1003", "/g", "Online")
        self.assertEqual((), self.store.load_settings().included_games)
        self.assertEqual({FIX.mod_id: False, "online": True}, self.scan_flags())

    def test_an_applied_offline_only_mod_stays_listed_and_applying_counts_as_a_choice(self) -> None:
        self.assertEqual({FIX.mod_id: False, "online": False}, self.scan_flags(applied=True))
        with (
            patch.object(self.main.Plugin, "_resolve_mod_game", return_value=(ONLINE, str(self.game))),
            patch.object(self.main, "remove_mod_files", return_value=[]),
        ):
            self.call("set_mod_applied", ONLINE.mod_id, str(self.game), False)
        self.assertIn("steam:1003", self.store.load_settings().included_games)
