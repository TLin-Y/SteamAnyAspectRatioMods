import hashlib
from dataclasses import replace
from unittest.mock import patch

from support.builders import app_for, archive_source, loose_mod, mod, zip_bytes
from support.fakes import serving
from support.plugin import PluginTest

from installer import leftovers
from scanner.mod_catalog import ModBackup

FILES = {"loader1": b"loader 1", "loader2": b"loader 2", "asi1": b"asi 1", "asi2": b"asi 2", "ini": b"[Fix]\nA = 1\n", "data": b"mod data"}


def version(number: int, loader: str, **changes: object):
    return loose_mod({loader: f"loader{number}", "fix.asi": f"asi{number}", "fix.ini": "ini"}, ini_file="fix.ini", **changes)


V1, V2 = version(1, "dinput8.dll"), version(2, "winmm.dll")


class UpdateTestCase(PluginTest):

    def change(self, mod, applied: bool = True, **options: object) -> dict:
        with (
            patch.object(self.main.Plugin, "_resolve_mod_game", return_value=(mod, str(self.game))),
            self.catalog(lambda: (mod,), lambda: self.report(mod)), serving(FILES),
        ):
            return self.call("set_mod_applied", mod.mod_id, str(self.game), applied, **options)

    def offers_update(self, mod) -> bool:
        report = self.report(mod, apps=[app_for(mod, self.game)])
        with self.catalog(lambda: (mod,), lambda: report):
            return self.main.Plugin._scan().supported_games[0].update_available

    def update(self, mod=V2) -> dict:
        return self.change(mod, replace_existing_files=True)


class LeftoverTests(UpdateTestCase):
    """A new version of a mod does not leave the files of the old one behind."""

    def test_an_update_deletes_the_loader_that_only_the_old_version_had(self) -> None:
        self.change(V1)
        self.assertTrue(self.offers_update(V2))
        self.update()
        self.assert_files({"dinput8.dll": None, "winmm.dll": "loader 2", "fix.asi": "asi 2"})
        self.assertFalse(self.offers_update(V2))
        self.change(V2, applied=False)
        self.assertEqual([], [path for path in self.game.iterdir() if path.is_file()])
        self.assertEqual({}, self.store.load_installed_files())

    def test_removing_the_new_version_deletes_the_old_loader_too(self) -> None:
        self.change(V1)
        self.write({"winmm.dll": "loader 2"})
        self.change(V2, applied=False, preserve_modified_ini=False)
        self.assert_files({"dinput8.dll": None, "winmm.dll": None, "fix.asi": None})

    def test_a_file_that_is_no_longer_the_installed_one_stays(self) -> None:
        self.change(V1)
        self.write({"dinput8.dll": "REFramework", "old.txt": "mine"})
        self.assertFalse(self.offers_update(V2))
        self.update()
        self.assert_files({"dinput8.dll": "REFramework", "old.txt": "mine", "winmm.dll": "loader 2"})

    def test_without_a_record_the_catalog_knows_the_old_files(self) -> None:
        known = replace(V2, retired_files=(("dinput8.dll", (hashlib.sha256(b"loader 1").hexdigest(),)),))
        self.write({"dinput8.dll": "loader 1", "winmm.dll": "loader 2", "fix.asi": "asi 2", "fix.ini": FILES["ini"].decode()})
        self.assertFalse(self.offers_update(V2))
        self.assertTrue(self.offers_update(known), "both loaders are there: the mod runs twice")
        self.update(known)
        self.assert_files({"dinput8.dll": None, "winmm.dll": "loader 2"})

    def test_a_mod_that_left_the_catalog_is_cleaned_up_by_its_successor(self) -> None:
        self.change(replace(V1, mod_id="old-mod", ini_file=None))
        self.update()
        self.assert_files({"dinput8.dll": None, "winmm.dll": "loader 2"})
        self.assertEqual(["test-mod"], list(self.store.load_installed_files()[str(self.game)]))

    def test_another_mod_in_the_same_folder_keeps_its_files(self) -> None:
        other = replace(version(1, "dinput8.dll"), mod_id="other")
        self.write({"dinput8.dll": "loader 1"})
        installed = leftovers.record(other, str(self.game), (), {})
        self.assertEqual({}, leftovers.find(V2, str(self.game), {"other": installed, "test-mod": installed}, gone=()))

    def test_a_replaced_file_of_the_game_comes_back(self) -> None:
        self.write({"game.dat": "original"})
        self.change(loose_mod({"game.dat": "data", "fix.asi": "asi1"}, backups=(ModBackup("game.dat", "game.dat.bak"),)), replace_existing_files=True)
        self.assert_files({"game.dat": "mod data", "game.dat.bak": "original"})
        self.update()
        self.assert_files({"game.dat": "original", "game.dat.bak": None, "winmm.dll": "loader 2"})

        self.write({"game.dat": "mod data"})
        gone = {"old": {"game.dat": {"sha256": hashlib.sha256(b"mod data").hexdigest(), "backup": "game.dat.bak"}}}
        self.assertEqual({}, leftovers.find(V2, str(self.game), gone, gone), "without the backup the game would miss it")

    def test_a_file_in_use_is_named_and_tried_again(self) -> None:
        self.change(V1)
        with patch.object(leftovers.files, "delete", side_effect=PermissionError("in use")):
            result = self.update()
        self.assertIn("dinput8.dll", result["ini_adjustment_warning"])
        self.assertTrue(self.offers_update(V2))
        self.update()
        self.assert_files({"dinput8.dll": None})

    def test_a_damaged_list_of_files_is_written_anew(self) -> None:
        for damaged in ("not json", "[]", '{"/game": {"test-mod": []}}', '{"/game": {"test-mod": {"fix.asi": {"sha256": 1}}}}'):
            self.store.installed_files_path.write_text(damaged, encoding="utf-8")
            self.assertEqual({}, self.store.load_installed_files(), damaged)
        self.change(V1)
        self.assertEqual(["test-mod"], list(self.store.load_installed_files()[str(self.game)]))

    def test_a_failed_clean_up_is_a_warning_and_the_mod_is_applied(self) -> None:
        with patch.object(leftovers, "record", side_effect=PermissionError("in use")):
            result = self.change(V1)
        self.assertEqual([], result["conflicting_files"])
        self.assertIn("could not be cleaned up", result["ini_adjustment_warning"])
        self.assert_files({"fix.asi": "asi 1"})

    def test_a_kept_file_stays_recorded_as_the_old_versions(self) -> None:
        self.change(V1)
        before = self.store.load_installed_files()[str(self.game)]["test-mod"]
        self.assertEqual(["fix.asi"], self.change(V2, replace_existing_files=False)["conflicting_files"])
        after = self.store.load_installed_files()[str(self.game)]["test-mod"]
        self.assertEqual(before["fix.asi"], after["fix.asi"])


class UpdateTests(UpdateTestCase):
    """Updating a mod replaces its own files; the user is only asked about their settings and other tools' files."""

    EDITED = "[Fix]\nA = 5\n"

    def test_an_update_without_changed_settings_asks_nothing(self) -> None:
        self.change(V1)
        result = self.change(V2)
        self.assertEqual(([], None), (result["conflicting_files"], result.get("lost_settings")))
        self.assert_files({"winmm.dll": "loader 2", "fix.asi": "asi 2", "dinput8.dll": None})

    def test_an_update_names_the_settings_it_resets_and_waits(self) -> None:
        self.change(V1)
        self.write({"fix.ini": self.EDITED})
        self.assertEqual(["A = 5"], self.change(V2)["lost_settings"])
        self.assert_files({"fix.asi": "asi 1", "fix.ini": self.EDITED, "winmm.dll": None, "dinput8.dll": "loader 1"})
        self.update()
        self.assert_files({"fix.asi": "asi 2", "fix.ini": FILES["ini"].decode(), "winmm.dll": "loader 2", "dinput8.dll": None})

    def test_another_tools_file_is_still_asked_about(self) -> None:
        self.change(V1)
        self.write({"winmm.dll": "ReShade"})
        result = self.change(V2)
        self.assertEqual((["fix.asi", "winmm.dll"], None), (sorted(result["conflicting_files"]), result.get("lost_settings")))
        self.assert_files({"winmm.dll": "ReShade", "fix.asi": "asi 1"})

    def test_an_install_from_before_there_was_a_record(self) -> None:
        zipped = zip_bytes({"winmm.dll": b"loader 2", "fix.asi": b"asi 2", "fix.ini": FILES["ini"]})
        fix = mod(archive_source(sha256=hashlib.sha256(zipped).hexdigest()), "winmm.dll", "fix.asi", "fix.ini", ini_file="fix.ini")

        def change() -> dict:
            with (
                patch.object(self.main.Plugin, "_resolve_mod_game", return_value=(fix, str(self.game))),
                self.catalog(lambda: (fix,), lambda: self.report(fix)), serving(zipped),
            ):
                return self.call("set_mod_applied", fix.mod_id, str(self.game), True)

        old = {"winmm.dll": "loader 2", "fix.asi": "asi 1", "fix.ini": self.EDITED}
        self.write(old)
        result = change()
        self.assertEqual((["fix.asi", "fix.ini"], None), (sorted(result["conflicting_files"]), result.get("lost_settings")),
                         "the .asi may be a newer one the user copied")
        self.assert_files(old)

    def test_a_data_file_the_game_updated_is_asked_about_without_a_record(self) -> None:
        zipped = zip_bytes({"data.win": b"mod data 2"})
        fix = mod(archive_source(sha256=hashlib.sha256(zipped).hexdigest()), "data.win", backups=(ModBackup("data.win", "data.win.bak"),))
        self.write({"data.win": "the game's new version", "data.win.bak": "the game's old version"})
        with (
            patch.object(self.main.Plugin, "_resolve_mod_game", return_value=(fix, str(self.game))),
            self.catalog(lambda: (fix,), lambda: self.report(fix)), serving(zipped),
        ):
            result = self.call("set_mod_applied", fix.mod_id, str(self.game), True)
        self.assertEqual((["data.win"], None), (result["conflicting_files"], result.get("lost_settings")))
        self.assert_files({"data.win": "the game's new version"})

    def test_a_new_default_ini_replaces_the_one_the_user_never_edited(self) -> None:
        self.change(V1)
        FILES["ini2"] = b"[Fix]\nA = 2\n"
        self.addCleanup(FILES.pop, "ini2")
        new = loose_mod({"dinput8.dll": "loader1", "fix.asi": "asi1", "fix.ini": "ini2"}, ini_file="fix.ini")
        self.assertEqual([], self.change(new)["conflicting_files"])
        self.assert_files({"fix.ini": "[Fix]\nA = 2\n"})

    def test_an_edited_ini_of_the_same_version_is_no_update(self) -> None:
        self.change(V1)
        self.write({"fix.ini": self.EDITED})
        result = self.change(V1)
        self.assertEqual((["fix.ini"], None), (result["conflicting_files"], result.get("lost_settings")))
