import hashlib
from dataclasses import replace
from email.message import Message
from unittest.mock import patch
from urllib.error import HTTPError

from support.builders import app_for, catalog_mod, write_zip
from support.plugin import PluginTest

from installer import backups, file_versions
from scanner.mod_catalog import ModDefinition, load_mod_catalog
from store.mod_sources import set_pack_dir
from utils.network import NetworkError, OfflineModeError

HASHED = next(mod for mod in load_mod_catalog() if mod.source.files_sha256 and mod.ini_file and not mod.file_backups)


def version_of(paths, content: bytes) -> str:
    return file_versions.combined_sha256(dict.fromkeys(paths, hashlib.sha256(content).hexdigest()))


def released(entry: ModDefinition, content: bytes, **source: object) -> ModDefinition:
    return replace(entry, source=replace(entry.source, files_sha256=version_of(entry.files, content), **source))


class AppliedVersionTests(PluginTest):
    def scan(self, entry: ModDefinition):
        report = self.report(entry, apps=[app_for(entry, self.game, "Game")])
        with self.catalog(lambda: (entry,), lambda: report):
            return self.main.Plugin._scan().supported_games[0]

    def set_applied(self, entry: ModDefinition, applied: bool, conflicts: list[str], **options: object):
        with (
            patch.object(self.main.Plugin, "_resolve_mod_game", return_value=(entry, str(self.game))),
            patch.object(self.main, "apply_mod_files", return_value=conflicts),
            patch.object(self.main, "remove_mod_files", return_value=conflicts),
        ):
            return self.call("set_mod_applied", entry.mod_id, str(self.game), applied, **options)

    def test_the_files_tell_the_version_however_they_got_there(self) -> None:
        entry = released(HASHED, b"new")
        fixed = file_versions.fixed_files(entry.files)
        self.assertTrue(fixed)
        self.assertNotIn(entry.ini_file, fixed)

        def seen(mod: ModDefinition) -> tuple[bool, str, str]:
            game = self.scan(mod)
            self.assertEqual(("TLin-Y",), game.mod_authors)
            return game.update_available, game.installed_version, game.mod_version

        latest = entry.version
        self.assertTrue(latest)
        self.assertEqual((False, "", latest), seen(entry), "not installed")
        self.write(dict.fromkeys(entry.files, "new"))
        self.assertEqual((False, latest, latest), seen(entry))
        self.write({entry.ini_file: "edited by the player"})
        self.assertEqual((False, latest, latest), seen(entry))
        self.assertEqual((True, "", "9.8.7"), seen(released(entry, b"newer", path="Game/Game-v9.8.7.zip")))
        self.assertEqual((False, "", latest), seen(replace(entry, source=replace(entry.source, files_sha256=""))), "older catalog")
        self.write({fixed[0]: "older"})
        self.assertEqual((True, "", latest), seen(entry))
        (self.game / fixed[0]).unlink()
        self.assertFalse(seen(entry)[0], "incomplete")

    def test_loose_files_without_a_version_are_compared_too(self) -> None:
        loose = next(mod for mod in load_mod_catalog() if mod.source.file_hashes)
        hashes = tuple((path, hashlib.sha256(b"new").hexdigest()) for path in loose.files)
        entry = replace(loose, source=replace(loose.source, file_hashes=hashes))
        self.write(dict.fromkeys(entry.files, "new"))
        self.assertFalse(self.scan(entry).update_available)
        self.write(dict.fromkeys(entry.files, "older"))
        self.assertTrue(self.scan(entry).update_available)

    def test_native_build_refuses_apply_but_not_remove(self) -> None:
        entry = catalog_mod("shogun-showdown")
        report = self.report(entry, apps=[app_for(entry, self.game, "Game")])
        report.supported_games = [replace(report.supported_games[0], native_build="linux")]
        with (
            self.catalog(lambda: (entry,), lambda: report),
            patch.object(self.main, "apply_mod_files") as apply_files,
            patch.object(self.main, "remove_mod_files", return_value=[]) as remove_files,
        ):
            with self.assertRaisesRegex(ValueError, "Proton"):
                self.call("set_mod_applied", entry.mod_id, str(self.game), True)
            self.call("set_mod_applied", entry.mod_id, str(self.game), False)
        apply_files.assert_not_called()
        remove_files.assert_called_once()

    def test_missing_archive_refreshes_the_catalog_once_and_applies_the_new_entry(self) -> None:
        refreshed = replace(HASHED, source=replace(HASHED.source, sha256="b" * 64))
        game = (str(self.game),)
        for code, applies in ((404, [HASHED, refreshed]), (500, [HASHED])):
            failure = NetworkError(f"HTTP {code}")
            failure.__cause__ = HTTPError("https://example.com", code, "", Message(), None)
            with (
                self.subTest(code=code),
                patch.object(self.main.Plugin, "_resolve_mod_game", side_effect=[(HASHED, *game), (refreshed, *game)]),
                patch.object(self.main, "apply_mod_files", side_effect=[failure, []]) as apply,
                patch.object(self.main, "refresh_catalog_on_start") as refresh,
            ):
                if code == 404:
                    self.call("set_mod_applied", HASHED.mod_id, str(self.game), True)
                else:
                    with self.assertRaisesRegex(NetworkError, "HTTP 500"):
                        self.call("set_mod_applied", HASHED.mod_id, str(self.game), True)
                self.assertEqual(applies, [call.args[0] for call in apply.call_args_list])
                self.assertEqual(code == 404, refresh.called)

    def test_offline_mode_is_an_answer_and_no_failure(self) -> None:
        with (
            patch.object(self.main.Plugin, "_resolve_mod_game", return_value=(HASHED, str(self.game))),
            patch.object(self.main, "apply_mod_files", side_effect=OfflineModeError("offline")),
        ):
            result = self.call("set_mod_applied", HASHED.mod_id, str(self.game), True)
        self.assertEqual({"applied": False, "conflicting_files": [], "offline": True}, result)

    def test_lost_backup_is_reported_until_steam_restores_the_file(self) -> None:
        undertale = catalog_mod("undertale")
        undertale = released(undertale, b"patched")
        self.write({undertale.files[0]: "patched"})
        applied = self.scan(undertale)
        self.assertEqual("complete", applied.file_status)
        self.assertIn(undertale.files[0], applied.mod_files)
        with (
            patch.object(self.main.Plugin, "_resolve_mod_game", return_value=(undertale, str(self.game))),
            patch.object(self.main, "remove_mod_files",
                         side_effect=backups.MissingModBackupError("Verify integrity of game files")),
        ):
            result = self.call("set_mod_applied", undertale.mod_id, str(self.game), False)
        self.assertIn("Verify integrity of game files", result["warning"])
        self.assertEqual("complete", self.scan(undertale).file_status)
        self.write({undertale.files[0]: "the game's own"})
        restored = self.scan(undertale)
        self.assertEqual("not_detected", restored.file_status)
        self.assertNotIn(undertale.files[0], restored.mod_files)

    def test_local_archives_never_offer_updates(self) -> None:
        local = replace(HASHED, source=replace(HASHED.source, kind="local_archive", files_sha256=""))
        self.write(dict.fromkeys(local.files, "any"))
        self.assertFalse(self.scan(local).update_available)

    def test_a_file_someone_else_changed_offers_no_update_that_can_never_finish(self) -> None:
        entry = released(HASHED, b"new")
        fixed = file_versions.fixed_files(entry.files)
        record = {path: {"sha256": hashlib.sha256(b"old").hexdigest()} for path in entry.files}
        self.store.set_installed_files(str(self.game), {entry.mod_id: record})
        self.write(dict.fromkeys(entry.files, "old"))
        self.assertTrue(self.scan(entry).update_available, "still what Apply installed")
        self.write({fixed[0]: "ReShade"})
        self.assertFalse(self.scan(entry).update_available, "replaced later")
        self.write({fixed[0]: "old"})
        self.store.set_installed_files(str(self.game), {entry.mod_id: {path: item for path, item in record.items() if path != fixed[0]}})
        self.assertFalse(self.scan(entry).update_available, "kept at Apply")
        self.write(dict.fromkeys(fixed, "new"))
        self.assertEqual(entry.version, self.scan(entry).installed_version)

    def test_a_file_that_cannot_be_read_is_reported(self) -> None:
        self.write(dict.fromkeys(HASHED.files, "any"))
        report = self.report(HASHED, apps=[app_for(HASHED, self.game, "Game")])
        with (
            self.catalog(lambda: (HASHED,), lambda: report),
            patch.object(file_versions.files, "known_sha256", side_effect=PermissionError("in use")),
        ):
            result = self.main.Plugin._scan()
        self.assertFalse(result.supported_games[0].update_available)
        self.assertTrue(any("Could not check the version" in warning for warning in result.warnings))

    def test_an_update_replaces_the_files_and_clears_the_badge_everywhere(self) -> None:
        re2 = catalog_mod("resident-evil-2")
        pack = self.folder("pack")
        set_pack_dir(pack)

        def archive(content: bytes) -> str:
            write_zip(pack / "mod.zip", dict.fromkeys(re2.files, content))
            return hashlib.sha256((pack / "mod.zip").read_bytes()).hexdigest()

        old = released(re2, b"old", path="mod.zip", sha256=archive(b"old"))
        active = [old]

        def badge(result) -> bool:
            return result["supported_games"][0]["update_available"]

        def cached_badge() -> bool:
            return badge(self.call("get_cached_scan")["report"])

        with self.catalog(lambda: active, lambda: self.report(active[0], apps=[app_for(re2, self.game, "Game")])):
            self.assertEqual([], self.call("set_mod_applied", old.mod_id, str(self.game), True)["conflicting_files"])
            self.call("scan_supported_games")
            active[0] = released(old, b"new", sha256=archive(b"new"))
            self.assertTrue(badge(self.call("scan_supported_games")))
            with patch.object(file_versions.files, "known_sha256", side_effect=AssertionError("the saved list reads no mod files")):
                self.assertTrue(cached_badge())
            result = self.call("set_mod_applied", old.mod_id, str(self.game), True, False)
            self.assertEqual(set(old.files), set(result["conflicting_files"]))
            stale = self.call("scan_supported_games")
            self.assertTrue(badge(stale), "the user kept the old files")

            self.assertEqual([], self.call("set_mod_applied", old.mod_id, str(self.game), True)["conflicting_files"])
            self.assert_files(dict.fromkeys(old.files, "new"))
            self.assertIsNone(self.call("get_cached_scan"))
            self.assertFalse(badge(self.call("scan_supported_games")))
            self.assertFalse(cached_badge())
