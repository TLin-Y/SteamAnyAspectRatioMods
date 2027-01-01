import hashlib
import io
import json
import sys
import unittest
import zipfile
from datetime import date
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))

import retired_files  # noqa: E402
from installer.file_versions import combined_sha256  # noqa: E402
import update_catalog_hashes  # noqa: E402
from update_catalog_hashes import game_order, sorted_catalog_text, updated_catalog_text, updated_readme_text, with_retired_files  # noqa: E402


def mod(name, app="1", path="A/A-v1.0.0.zip", version="1.0.0", offline=False):
    return SimpleNamespace(
        mod_id=name, name=f"{name} - Fix", steam_app_id=app, version=version, offline_only=offline,
        source=SimpleNamespace(path=path),
    )


def readme(*rows):
    lines = ["![](https://img.shields.io/badge/Game%20mods-9-blue)", "| Game | Author | Steam ID | Version | Released | Details |",
             "|---|---|---|---|---|---|", *rows, "", "after"]
    return "\r\n".join(lines)


def row(name, app="1", version="1.0.0", released="2026-01-01"):
    steam = f"[{app}](https://store.steampowered.com/app/{app})" if app != "0" else "Not on Steam (GOG)"
    return f"| {name} | Me | {steam} | [v{version}](./A/A-v{version}.zip) | {released} | x |"


class UpdateCatalogTests(unittest.TestCase):
    def test_games_are_alphabetical_with_numbers_by_value(self) -> None:
        names = ["AI: The Somnium Files", "Castlevania Advance", "Castlevania: Belmont's Curse", "Final Fantasy X/X-2",
                 "Final Fantasy XII", "Nioh 2", "Nioh 10", "Nioh: Complete Edition", "NOBUNAGA"]
        self.assertEqual(names, sorted(reversed(names), key=game_order))

    def test_sorting_moves_whole_entries_and_keeps_their_text(self) -> None:
        entry = '    {{\r\n      "name": "{0}",\r\n      "files": ["a",  "b"]\r\n    }}'.format
        text = '{{\r\n  "mods": [\r\n{},\r\n{}\r\n  ],\r\n  "author_downloads": [\r\n{}\r\n  ]\r\n}}\r\n'.format
        result = sorted_catalog_text(text(entry("Nioh 2"), entry("Celeste"), entry("Zed")))
        self.assertEqual(text(entry("Celeste"), entry("Nioh 2"), entry("Zed")), result)
        json.loads(result)

    def test_the_readme_follows_the_catalog(self) -> None:
        mods = (mod("Nioh", "2", path="A/A-v1.1.0.zip", version="1.1.0"), mod("Celeste", offline=True), mod("Anno", "0"))
        self.assertEqual(
            readme(row("Anno", "0"), row("Celeste (Offline)"), row("Nioh", "2", "1.1.0", date.today().isoformat())).replace("mods-9", "mods-3"),
            updated_readme_text(readme(row("NIOH", "2"), row("Celeste"), row("Anno", "0")), mods),
        )

    def test_a_game_in_only_one_of_the_two_is_an_error(self) -> None:
        with self.assertRaisesRegex(SystemExit, "no row for: Nioh"):
            updated_readme_text(readme(row("Celeste")), (mod("Celeste"), mod("Nioh", "2")))
        with self.assertRaisesRegex(SystemExit, "does not have: Nioh"):
            updated_readme_text(readme(row("Celeste"), row("Nioh", "2")), (mod("Celeste"),))

    def test_files_that_a_new_version_dropped_are_found_in_the_history(self) -> None:
        def entry(name: str, *files: str, **extra: object) -> dict:
            source = {"kind": "archive", "path": f"{name}.zip", "destination": "Game"}
            return {"id": "fix", "steam_app_id": "7", "install_dir": "Game", "source": source, "files": [f"Game/{file}" for file in files], **extra}

        def zipped(**files: bytes) -> bytes:
            content = io.BytesIO()
            with zipfile.ZipFile(content, "w") as archive:
                for name, data in files.items():
                    archive.writestr(f"{name}.dll", data)
            return content.getvalue()

        commits = {
            "c2": {retired_files.CATALOG: json.dumps({"mods": [entry("v2", "dinput8.dll", "game.dll", backups=[{"target": "Game/game.dll", "backup": "x"}])]}).encode(),
                   "v2.zip": zipped(dinput8=b"two", game=b"mod")},
            "c1": {retired_files.CATALOG: json.dumps({"mods": [entry("v1", "dinput8.dll")]}).encode(), "v1.zip": zipped(dinput8=b"one")},
            "c0": {retired_files.CATALOG: json.dumps({"mods": [{"id": "fix", "steam_app_id": "7", "files": ["dinput8.dll"]}]}).encode()},
        }
        with (
            patch.object(retired_files.History, "__init__", lambda _: None), patch.object(retired_files.History, "__exit__", lambda *_: None),
            patch.object(retired_files.History, "commits", lambda _: list(commits)),
            patch.object(retired_files.History, "read", lambda _, commit, path: commits[commit].get(path)),
        ):
            now = entry("v3", "winmm.dll", retired_files={"Game/older.dll": ["a" * 64], "Game/winmm.dll": ["b" * 64]})
            found = retired_files.retired_files({"mods": [now]})
        digests = sorted(hashlib.sha256(data).hexdigest() for data in (b"one", b"two"))
        self.assertEqual({"fix": {"Game/dinput8.dll": digests, "Game/older.dll": ["a" * 64]}}, found,
                         "every version's checksum, what squashed commits had, and no file of the game that was backed up")

    def test_every_archive_gets_the_version_of_its_own_files(self) -> None:
        entries = [{"id": name, "source": {"kind": "archive", "path": f"{name}.zip"}, "files": ["fix.asi", "fix.ini"]} for name in "ab"]
        text = json.dumps({"mods": entries}, indent=2)
        with TemporaryDirectory() as folder, patch.object(update_catalog_hashes, "REPOSITORY_ROOT", Path(folder)):
            for name in "ab":
                with zipfile.ZipFile(Path(folder, f"{name}.zip"), "w") as archive:
                    archive.writestr("fix.asi", name)
                    archive.writestr("fix.ini", "settings")
            once = updated_catalog_text(text)
            versions = [item["source"]["files_sha256"] for item in json.loads(once)["mods"]]
            self.assertEqual([combined_sha256({"fix.asi": hashlib.sha256(name.encode()).hexdigest()}) for name in "ab"], versions)
            self.assertEqual(once, updated_catalog_text(once))
            one_line = text.replace('"kind": "archive",\n        "path": "a.zip"', '"kind": "archive", "path": "a.zip"')
            self.assertNotEqual(text, one_line)
            with self.assertRaisesRegex(SystemExit, "line of its own"):
                updated_catalog_text(one_line)

    def test_retired_files_are_one_line_that_is_replaced(self) -> None:
        text = '{\n  "mods": [\n    {\n      "id": "fix",\n      "install_dir": "Game",\n      "files": []\n    }\n  ]\n}\n'
        once = with_retired_files(text, {"fix": {"a.dll": ["1"]}})
        self.assertEqual({"a.dll": ["1"]}, json.loads(once)["mods"][0]["retired_files"])
        self.assertEqual(once, with_retired_files(once, {"fix": {"a.dll": ["1"]}}))
        self.assertEqual(text, with_retired_files(once, {}))
