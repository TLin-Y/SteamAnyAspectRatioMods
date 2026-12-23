import os
from pathlib import Path
from unittest.mock import patch

from support.builders import shortcuts_vdf
from support.sandbox import SandboxTest

from scanner import steam_layout, steam_library_scanner
from scanner.non_steam_shortcuts import parse_shortcuts
from scanner.steam_library_scanner import InstalledApp, SteamScanReport, find_steam_roots, scan_steam_libraries
from scanner.supported_game_scanner import _installed_at


def manifest(app_id: str, install_dir: str, name: str = "Game") -> str:
    return f'"AppState" {{ "appid" "{app_id}" "name" "{name}" "installdir" "{install_dir}" }}'


def library_config(*libraries: Path) -> str:
    entries = " ".join(f'"{index}" {{ "path" "{path.as_posix()}" }}' for index, path in enumerate(libraries))
    return f'"libraryfolders" {{ {entries} }}'


class SteamLibraryTests(SandboxTest):
    def library(self, folder: str, apps: dict[str, str], *more_libraries: Path, games: bool = True) -> Path:
        """A Steam library listing itself (and more_libraries), with an app manifest per app id -> install folder."""
        root = self.folder(folder)
        self.write({"steamapps/libraryfolders.vdf": library_config(root, *more_libraries)}, root)
        for app_id, install_dir in apps.items():
            self.write({f"steamapps/appmanifest_{app_id}.acf": manifest(app_id, install_dir)}, root)
            if games:
                (root / "steamapps/common" / install_dir.replace("\\\\", "/")).mkdir(parents=True, exist_ok=True)
        return root

    def scan(self, *libraries: Path) -> SteamScanReport:
        return scan_steam_libraries(list(libraries))

    def test_steam_roots_come_from_known_folders_and_steam_itself(self) -> None:
        native = self.folder(".local/share/Steam")
        environment = {"STEAM_COMPAT_CLIENT_INSTALL_PATH": str(native)}
        self.assertEqual([native.resolve()], find_steam_roots(home=self.root, environment=environment, system_roots=()))
        flatpak = self.folder(".var/app/com.valvesoftware.Steam/.local/share/Steam")
        self.assertEqual(
            [native.resolve(), flatpak.resolve()], find_steam_roots(home=self.root, environment={}, system_roots=())
        )

    def test_system_steam_roots_come_first_and_missing_ones_are_skipped(self) -> None:
        native = self.folder(".local/share/Steam")
        registry = self.folder("Program Files/Steam")
        roots = find_steam_roots(home=self.root, environment={}, system_roots=(registry, self.root / "missing"))
        self.assertEqual([registry.resolve(), native.resolve()], roots)

    def test_macos_finds_windows_steam_in_crossover_and_whisky_bottles(self) -> None:
        crossover = self.folder("Library/Application Support/CrossOver/Bottles/Steam/drive_c/Program Files (x86)/Steam")
        whisky = self.folder("Library/Containers/com.isaacmarovitz.Whisky/Bottles/Games/drive_c/Program Files/Steam")
        self.folder("Library/Application Support/CrossOver/Bottles/Empty/drive_c")
        self.assertEqual([crossover, whisky], steam_layout.system_roots("darwin", self.root))
        self.assertEqual([], steam_layout.system_roots("linux", self.root))

    def test_ios_finds_windows_steam_in_other_livecontainer_guests(self) -> None:
        guests = "Documents/Data/Application"
        bcd = self.folder(f"{guests}/BCD-UUID/Documents/wine/drive_c/Program Files (x86)/Steam")
        self.folder(f"{guests}/OWN-UUID/Documents/wine/drive_c/Program Files (x86)/Steam")
        self.folder(f"{guests}/OTHER-UUID/Documents")
        home = self.root / guests / "OWN-UUID"
        self.assertEqual([bcd], steam_layout.system_roots("ios", home))
        self.assertEqual([], steam_layout.system_roots("ios", self.root))

    def test_windows_library_paths_inside_a_wine_prefix_map_to_its_drives(self) -> None:
        prefix = self.folder("bottle")
        steam = self.folder("bottle/drive_c/Program Files (x86)/Steam")
        mapped = steam_layout.wine_drive_path("D:\\\\SteamLibrary", steam, "darwin")
        self.assertEqual(Path(f"{prefix}/dosdevices/d:/SteamLibrary"), mapped)
        self.assertEqual(prefix / "drive_c" / "Games", steam_layout.wine_drive_path("C:\\Games", steam, "darwin"))
        self.assertIsNone(steam_layout.wine_drive_path("D:\\SteamLibrary", steam, "win32"))
        self.assertIsNone(steam_layout.wine_drive_path("/home/deck/SteamLibrary", steam, "linux"))
        self.assertIsNone(steam_layout.wine_drive_path("D:\\SteamLibrary", self.folder("native/Steam"), "linux"))

    def test_manifest_app_id_needs_the_exact_manifest_name(self) -> None:
        for name, expected in (("appmanifest_123.acf", "123"), ("appmanifest_.acf", None), ("appmanifest_12a.acf", None),
                               ("appmanifest_123.acf.bak", None), ("xappmanifest_123.acf", None),
                               ("appmanifest_\u0661.acf", None)):
            with self.subTest(name=name):
                self.assertEqual(expected, steam_layout.manifest_app_id(Path(name)))

    def test_scans_the_default_and_removable_libraries(self) -> None:
        sd_card = self.library("sd-card/SteamLibrary", {"200": "Nested/Game B"})
        report = self.scan(self.library("Steam", {"100": "Game A"}, sd_card))
        self.assertEqual((2, ["100", "200"]), (report.libraries_scanned, [app.app_id for app in report.apps]))
        self.assertEqual(("Nested/Game B", str(sd_card.resolve())), (report.apps[1].install_dir, report.apps[1].library_path))

    def test_steam_says_when_a_game_was_installed_or_updated(self) -> None:
        root = self.library("Steam", {"100": "Game A"})
        self.write({"steamapps/appmanifest_100.acf": '"AppState" { "appid" "100" "name" "A" "installdir" "Game A" "LastUpdated" "1700000000" }'}, root)
        self.write({"steamapps/appmanifest_101.acf": '"AppState" { "appid" "101" "name" "B" "installdir" "Game A" "LastUpdated" "soon" }'}, root)
        self.assertEqual([1700000000, 0], [app.last_updated for app in self.scan(root).apps])

    def test_the_install_time_is_the_exes_then_steams_then_the_folders(self) -> None:
        game = self.folder("game")
        exe = game / "game.exe"
        exe.write_bytes(b"")
        os.utime(exe, (1_600_000_000, 1_600_000_000))
        os.utime(game, (1_800_000_000, 1_800_000_000))
        app = InstalledApp("1", "Game", "game", str(game.parent), str(game), last_updated=1_700_000_000)
        self.assertEqual(1_600_000_000, _installed_at(exe, app, game))
        self.assertEqual(1_700_000_000, _installed_at(None, app, game))
        self.assertEqual(1_700_000_000, _installed_at(game / "missing.exe", app, game))
        self.assertEqual(1_800_000_000, _installed_at(None, InstalledApp("1", "Game", "game", "", str(game)), game))
        self.assertEqual(0, _installed_at(None, InstalledApp("1", "Game", "game", "", None), None))

    def test_a_compatibility_tool_chosen_in_steam_is_known_per_game(self) -> None:
        root = self.library("Steam", {"100": "Game A", "200": "Game B"})
        self.write({"config/config.vdf": '"InstallConfigStore" { "Software" { "valve" { "Steam" { "CompatToolMapping" {'
                    ' "0" { "name" "proton_10" } "100" { "name" "proton_10" "config" "" } "300" { "name" "" } } } } } }'}, root)
        with patch.object(steam_library_scanner, "_READS_COMPAT_TOOLS", True):
            self.assertEqual({"100": True, "200": False}, {app.app_id: app.proton_forced for app in self.scan(root).apps})
            self.write({"config/config.vdf": '"broken" {'}, root)
            self.assertEqual({None}, {app.proton_forced for app in self.scan(root).apps})
        self.assertEqual({None}, {app.proton_forced for app in self.scan(root).apps})

    def test_problems_are_warned_about_without_hiding_other_games(self) -> None:
        steam = self.library("Steam", {"100": "Good"})
        self.write({"steamapps/appmanifest_200.acf": '"broken" {'}, steam)
        report = self.scan(steam)
        self.assertEqual(["100"], [app.app_id for app in report.apps])
        self.assertEqual(1, len(report.warnings))
        self.assertIn("appmanifest_200.acf", report.warnings[0])

        (steam / "steamapps/libraryfolders.vdf").unlink()
        self.assertTrue(any("configuration not found" in warning for warning in self.scan(steam).warnings))

        self.write({"steamapps/libraryfolders.vdf": library_config(steam, self.root / "missing/SteamLibrary")}, steam)
        report = self.scan(steam)
        self.assertEqual(1, report.apps_scanned)
        self.assertTrue(any("unavailable" in warning for warning in report.warnings))

    def test_a_moved_game_keeps_its_largest_copy(self) -> None:
        second = self.library("sd/SteamLibrary", {"100": "Game"})
        first = self.library("Steam", {"100": "Game"}, second)
        self.write({"steamapps/common/Game/leftover.txt": "x"}, first)
        self.write({"steamapps/common/Game/game.bin": "x" * 1000}, second)
        moved = str((second / "steamapps/common/Game").resolve())
        for order in ((first, second), (second, first)):
            with self.subTest(first=order[0].name):
                self.write({"steamapps/libraryfolders.vdf": library_config(*order)}, first)
                report = self.scan(first)
                self.assertEqual((1, moved), (report.apps_scanned, report.apps[0].game_path))

    def test_copies_in_two_steam_installations_are_both_kept(self) -> None:
        bottle = self.library("Bottles/Steam/drive_c/Steam", {"100": "Game"})
        preview = self.library("Bottles/Preview/drive_c/Steam", {"100": "Game"})
        self.write({"steamapps/common/Game/game.bin": "x" * 1000}, bottle)
        report = self.scan(bottle, preview)
        self.assertEqual(
            sorted(str((root / "steamapps/common/Game").resolve()) for root in (bottle, preview)),
            sorted(app.game_path for app in report.apps),
        )

    def test_manifests_cannot_point_outside_the_library(self) -> None:
        unsafe = {"101": "..\\\\Outside", "102": "Game\\\\..\\\\..\\\\Outside", "103": "C:\\\\Games\\\\X", "104": "../Outside"}
        steam = self.library("Steam", {**unsafe, "200": "Good Game", "201": "Studio\\\\Game"}, games=False)
        (steam / "steamapps/common/Good Game").mkdir(parents=True)
        self.write({"steamapps/appmanifest_300.acf": manifest("999", "Game")}, steam)
        report = self.scan(steam)
        self.assertEqual(["200", "201"], sorted(app.app_id for app in report.apps))
        self.assertEqual(4, sum("Unsafe install directory" in warning for warning in report.warnings))
        self.assertTrue(any("does not match" in warning for warning in report.warnings))


class ShortcutFileTests(SandboxTest):
    def test_parses_a_shortcut_with_an_unsigned_app_id(self) -> None:
        game, script = self.folder("games/Wukong"), str(self.root / "x.sh")
        (app,) = parse_shortcuts(shortcuts_vdf((3000000001, "Black Myth GOG", script, str(game))))
        self.assertEqual(("3000000001", "Black Myth GOG", str(game), script),
                         (app.app_id, app.name, app.game_path, app.shortcut_executable))
