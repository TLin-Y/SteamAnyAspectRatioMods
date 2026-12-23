import json
import os
import sys
import tempfile
import unittest
from unittest import mock
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from backend import plugin_root

sys.path.insert(0, str(plugin_root()))

from helper.errors import PluginError

from launch_setup import (
    KEY,
    GAME_RUNNING,
    NOTPROTON_NOT_SET_UP,
    PREFIX_NOT_SET_UP,
    STEAM_MANUAL,
    LaunchSetup,
    bottle_for,
    describe,
    parse_overrides,
    prefix_missing,
    notproton_bottle,
    runtime_label,
)

EXE_KEY = r"HKCU\Software\Wine\AppDefaults\Game.exe\DllOverrides"


class FakeBottle:
    def __init__(self, values: dict[str, str] | None = None) -> None:
        self.prefix = Path("/bottles/Steam")
        self.name = self.prefix.name
        self.registry = {KEY: dict(values or {})}
        self.writes: list[tuple[str, str | None]] = []

    def read(self, key: str) -> dict[str, str]:
        return dict(self.registry.get(key, {}))

    def write(self, key: str, name: str, value: str | None) -> None:
        self.writes.append((name, value))
        values = self.registry.setdefault(key, {})
        if value is None:
            values.pop(name, None)
        else:
            values[name] = value


class FakeSetup(LaunchSetup):
    def __init__(self, records: Path, bottle: FakeBottle) -> None:
        super().__init__(records, "darwin", Path("/home"))
        self.bottle = bottle

    def _bottle(self, game_path: str, record_key: str) -> FakeBottle:
        return self.bottle


class OverrideTextTests(unittest.TestCase):
    def test_catalog_groups_become_wine_values(self) -> None:
        self.assertEqual(
            {"d3d9": "native,builtin", "dinput8": "native,builtin", "vcruntime140": "builtin"},
            parse_overrides(["d3d9,DInput8=n,b", "vcruntime140=b"]),
        )
        for bad in ("dinput8", "=n,b", "dinput8=x"):
            with self.subTest(bad=bad), self.assertRaises(PluginError):
                parse_overrides([bad])

    def test_values_are_shown_in_launch_option_shorthand(self) -> None:
        self.assertEqual("dinput8=n,b;wininet=b;x=disabled", describe(
            {"wininet": "builtin", "dinput8": "native,builtin", "x": "disabled"},
        ))


class LaunchSetupTests(unittest.TestCase):
    def setUp(self) -> None:
        self.records = Path(tempfile.mkdtemp()) / "wine_overrides.json"

    def test_apply_then_remove_restores_the_bottle_exactly(self) -> None:
        bottle = FakeBottle({"winmm": "builtin", "dsound": "native,builtin"})
        setup = FakeSetup(self.records, bottle)
        self.assertEqual(
            {"currentOptions": "winmm=b", "proposedOptions": "dinput8=n,b;winmm=n,b"},
            setup.prepare("1:mod", "/game", ["dinput8,winmm=n,b"]),
        )
        result = setup.apply("1:mod", "/game", "C:\\Game\\Game.exe", ["dinput8,winmm=n,b", "dsound=n,b"])
        self.assertEqual("dinput8=n,b;dsound=n,b;winmm=n,b", result["updatedOptions"])
        self.assertEqual([("dinput8", "native,builtin"), ("winmm", "native,builtin")], bottle.writes)

        removal = setup.remove("1:mod", "/game", "Game.exe")
        self.assertTrue(removal["hadRecord"] and removal["changed"])
        self.assertEqual({"winmm": "builtin", "dsound": "native,builtin"}, bottle.registry[KEY])
        self.assertEqual({}, setup._load())

    def test_remove_keeps_values_the_user_changed_and_ignores_unknown_mods(self) -> None:
        bottle = FakeBottle()
        setup = FakeSetup(self.records, bottle)
        setup.apply("1:mod", "/game", "Game.exe", ["dinput8=n,b"])
        bottle.registry[KEY]["dinput8"] = "native"
        removal = setup.remove("1:mod", "/game", "Game.exe")
        self.assertFalse(removal["changed"])
        self.assertEqual({"dinput8": "native"}, bottle.registry[KEY])
        self.assertFalse(setup.remove("1:mod", "/game", "Game.exe")["hadRecord"])

    def test_a_shared_bottle_keeps_a_dll_another_mod_still_needs(self) -> None:
        bottle = FakeBottle()
        setup = FakeSetup(self.records, bottle)
        setup.apply("1:a", "/games/A", "A.exe", ["dinput8=n,b"])
        setup.apply("2:b", "/games/B", "B.exe", ["dinput8,winmm=n,b"])
        self.assertFalse(setup.remove("1:a", "/games/A", "A.exe")["changed"])
        self.assertEqual({"dinput8": "native,builtin", "winmm": "native,builtin"}, bottle.registry[KEY])
        setup.remove("2:b", "/games/B", "B.exe")
        self.assertEqual({}, bottle.registry[KEY])
        self.assertEqual({}, setup._load())

    def test_reapply_moves_an_old_per_exe_record_to_the_prefix_key(self) -> None:
        bottle = FakeBottle()
        bottle.registry[EXE_KEY] = {"dsound": "native,builtin"}
        old = {"previous": {"dsound": None}, "added": {"dsound": "native,builtin"}}
        self.records.write_text(json.dumps({"1:mod": old}), encoding="utf-8")
        setup = FakeSetup(self.records, bottle)
        setup.apply("1:mod", "/game", "Game.exe", ["dsound=n,b"])
        self.assertEqual(({}, {"dsound": "native,builtin"}), (bottle.registry[EXE_KEY], bottle.registry[KEY]))
        setup.remove("1:mod", "/game", "Game.exe")
        self.assertEqual({}, bottle.registry[KEY])

    def test_copies_of_one_game_in_two_bottles_keep_their_own_records(self) -> None:
        first, second = FakeBottle({"winmm": "builtin"}), FakeBottle()
        second.prefix, second.name = Path("/bottles/Preview"), "Preview"
        setup = FakeSetup(self.records, first)
        setup._bottle = lambda game_path, record_key: {"/one": first, "/two": second}[game_path]
        setup.apply("1:mod", "/one", "Game.exe", ["winmm=n,b"])
        setup.apply("1:mod", "/two", "Game.exe", ["winmm=n,b"])
        self.assertEqual(2, len(setup._load()))
        self.assertEqual("winmm=n,b", setup.read("1:mod", "/two", ["winmm=n,b"]))
        self.assertTrue(setup.remove("1:mod", "/two", "Game.exe")["changed"])
        self.assertEqual(({"winmm": "native,builtin"}, {}), (first.registry[KEY], second.registry[KEY]))
        self.assertTrue(setup.remove("1:mod", "/one", "Game.exe")["changed"])
        self.assertEqual(({"winmm": "builtin"}, {}), (first.registry[KEY], setup._load()))

    def test_a_record_saved_before_copies_were_told_apart_still_removes(self) -> None:
        bottle = FakeBottle()
        setup = FakeSetup(self.records, bottle)
        setup.apply("1:mod", "/game", "Game.exe", ["dinput8=n,b"])
        records = setup._load()
        (key,) = records
        setup._save({"1:mod": records[key]})
        setup.apply("1:mod", "/game", "Game.exe", ["dinput8=n,b"])
        self.assertEqual(["1:mod"], list(setup._load()))
        self.assertTrue(setup.remove("1:mod", "/game", "Game.exe")["changed"])
        self.assertEqual(({}, {}), (bottle.registry[KEY], setup._load()))

    def test_linux_without_a_bottle_explains_the_steam_setting(self) -> None:
        setup = LaunchSetup(self.records, "linux", Path(tempfile.mkdtemp()))
        with self.assertRaisesRegex(PluginError, "Launch Options"):
            setup.read("custom:mod", "/games/Game", ["dinput8=n,b"])
        info = setup.info("custom:mod", "/games/Game", ["dinput8=n,b"])
        self.assertEqual((None, STEAM_MANUAL), (info["bottle"], info["message"]))

    def test_notproton_uses_the_games_own_prefix_and_its_wine(self) -> None:
        home = Path(tempfile.mkdtemp()).resolve()  # macOS: /var is /private/var
        steamapps = home / "Library/Application Support/Steam/steamapps"
        game = steamapps / "common/Guac"
        game.mkdir(parents=True)
        (steamapps / "appmanifest_275390.acf").write_text('"AppState"\n{\n"appid" "275390"\n"name" "Guac"\n"installdir" "Guac"\n}\n')
        setup = LaunchSetup(self.records, "darwin", home)
        self.assertEqual(STEAM_MANUAL, setup.info("1:mod", str(game), ["dinput8=n,b"])["message"])  # No NotProton.
        (home / "Library/Application Support/notproton/runners").mkdir(parents=True)  # Installed, game never run.
        with self.assertRaisesRegex(PluginError, "Start this game once first"):
            setup.read("1:mod", str(game), ["dinput8=n,b"])
        info = setup.info("1:mod", str(game), ["dinput8=n,b"])
        self.assertEqual((None, NOTPROTON_NOT_SET_UP), (info["bottle"], info["message"]))

        data = steamapps / "compatdata/275390"
        (data / "pfx").mkdir(parents=True)
        (data / "pfx/user.reg").write_text(USER_REG)
        (data / "notproton-build").write_text("26.3.0.1\nCrossOver 26.3\n")
        wine = home / "Library/Application Support/notproton/runners/crossover-26.3.0.1/CrossOver"
        for tool in ("lib/wine/x86_64-unix/wine", "bin/wineserver"):
            (wine / tool).parent.mkdir(parents=True, exist_ok=True)
            (wine / tool).write_text("")
        bottle = setup._bottle(str(game), "275390:mod")
        self.assertEqual(("NotProton", "Guac", (str(wine / "lib/wine/x86_64-unix/wine"),)), (bottle.tool, bottle.name, bottle.command))
        self.assertIn(("WINEPREFIX", str(data / "pfx")), bottle.environment)
        self.assertIn(("WINESERVER", str(wine / "bin/wineserver")), bottle.environment)
        shortcut = home / "Games/Guac"
        shortcut.mkdir(parents=True)
        (steamapps / "compatdata/275390").rename(steamapps / "compatdata/3000000001")
        self.assertEqual("NotProton", setup._bottle(str(shortcut), "3000000001:mod").tool)

    def test_macos_steam_without_a_bottle_explains_the_steam_setting(self) -> None:
        home = Path(tempfile.mkdtemp())
        game = home / "Library/Application Support/Steam/steamapps/common/Game"
        game.mkdir(parents=True)
        info = LaunchSetup(self.records, "darwin", home).info("1:mod", str(game), ["winhttp=n,b"])
        self.assertEqual((None, STEAM_MANUAL), (info["bottle"], info["message"]))

    def test_info_shows_the_bottle_what_is_set_and_what_the_mod_needs(self) -> None:
        bottle = FakeBottle({"winmm": "native,builtin", "ole32": "builtin"})
        bottle.tool = "CrossOver"
        setup = FakeSetup(self.records, bottle)
        info = setup.info("1:mod", "/game", ["dinput8,winmm=n,b"])
        self.assertEqual({"name": "Steam", "tool": "CrossOver"}, info["bottle"])
        self.assertEqual(("winmm=n,b", "dinput8=n,b;winmm=n,b"), (info["current"], info["required"]))

    def test_the_typed_overrides_become_exactly_what_the_game_has_and_the_bottle_keeps_the_rest(self) -> None:
        bottle = FakeBottle({"winmm": "native,builtin", "dsound": "builtin", "ole32": "builtin"})
        setup = FakeSetup(self.records, bottle)
        typed = setup.set_overrides("1:mod", "/game", "Game.exe", " dinput8=n,b ; dsound=builtin;", ["winmm=n,b"])
        self.assertEqual("dinput8=n,b;dsound=b", typed)
        self.assertEqual({"dinput8": "native,builtin", "dsound": "builtin", "ole32": "builtin"}, bottle.registry[KEY])
        self.assertEqual([("winmm", None), ("dinput8", "native,builtin")], bottle.writes)
        self.assertEqual("dinput8=n,b;dsound=b", setup.read("1:mod", "/game", ["winmm=n,b"]))
        self.assertEqual("", setup.set_overrides("1:mod", "/game", "Game.exe", "  ", ["winmm=n,b"]))
        self.assertEqual({"ole32": "builtin"}, bottle.registry[KEY])
        with self.assertRaisesRegex(PluginError, "dinput8=n,b"):
            setup.set_overrides("1:mod", "/game", "Game.exe", "dinput8=nb", [])

    def test_remove_after_the_wine_button_restores_the_bottle_defaults(self) -> None:
        bottle = FakeBottle({"wininet": "builtin", "ole32": "builtin"})
        setup = FakeSetup(self.records, bottle)
        setup.set_overrides("1:mod", "/game", "Game.exe", "dinput8=n,b;wininet=n,b", ["dinput8=n,b"])
        setup.remove("1:mod", "/game", "Game.exe")
        self.assertEqual({"wininet": "builtin", "ole32": "builtin"}, bottle.registry[KEY])

    def test_a_game_inside_a_prefix_uses_that_prefix(self) -> None:
        home = Path(tempfile.mkdtemp())
        game = home / "prefix/drive_c/Games/Game"
        game.mkdir(parents=True)
        with self.assertRaisesRegex(PluginError, "Launch Options"):
            LaunchSetup(self.records, "darwin", home)._bottle(str(game), "custom:mod")  # Never started: no user.reg.
        (home / "prefix/user.reg").write_text(USER_REG)
        for platform in ("darwin", "linux"):
            bottle = LaunchSetup(self.records, platform, home)._bottle(str(game), "custom:mod")
            self.assertEqual(game.parents[2].resolve(), bottle.prefix.resolve())


class BottleTests(unittest.TestCase):
    def test_crossover_and_generic_prefixes_get_their_wine_command(self) -> None:
        home = Path(tempfile.mkdtemp())
        wine = home / "Applications/CrossOver.app/Contents/SharedSupport/CrossOver/bin/wine"
        wine.parent.mkdir(parents=True)
        wine.touch()
        steam = home / "Library/Application Support/CrossOver/Bottles/Steam-3/drive_c/Program Files (x86)/Steam"
        bottle = bottle_for(steam, home)
        self.assertEqual((str(wine), "--bottle", "Steam-3"), bottle.command)
        generic = bottle_for(home / "prefix/drive_c/Steam", home)
        self.assertEqual(("wine",), generic.command)
        self.assertEqual((("WINEPREFIX", str(home / "prefix")),), generic.environment)
        self.assertIsNone(bottle_for(home / ".local/share/Steam", home))

    def test_a_crossover_preview_bottle_is_driven_by_crossover_preview(self) -> None:
        home = Path(tempfile.mkdtemp())
        bottles = home / "Library/Application Support/CrossOver/Bottles"
        (bottles / "Steam").mkdir(parents=True)
        (bottles / "Steam/cxbottle.conf").write_text('[Bottle]\n"WineArch" = "arm64"\n"Preview" = "1"\n', encoding="utf-8")
        steam = bottles / "Steam/drive_c/Program Files (x86)/Steam"
        stable = home / "Applications/CrossOver.app/Contents/SharedSupport/CrossOver/bin/wine"
        stable.parent.mkdir(parents=True)
        stable.touch()
        with mock.patch("launch_setup._APPLICATION_FOLDERS", ("Applications",)), \
                self.assertRaisesRegex(PluginError, "belongs to CrossOver Preview"):
            bottle_for(steam, home)
        preview = home / "Applications/CrossOver Preview.app/Contents/SharedSupport/CrossOver/bin/wine"
        preview.parent.mkdir(parents=True)
        preview.touch()
        bottle = bottle_for(steam, home)
        self.assertEqual(((str(preview), "--bottle", "Steam"), "CrossOver Preview"), (bottle.command, bottle.tool))
        (bottles / "Steam/cxbottle.conf").write_text('[Bottle]\n"WineArch" = "win64"\n', encoding="utf-8")
        self.assertEqual(((str(stable), "--bottle", "Steam"), "CrossOver"), (bottle_for(steam, home).command, bottle_for(steam, home).tool))


    def test_each_game_is_labelled_by_its_engine(self) -> None:
        home = Path(tempfile.mkdtemp()).resolve()
        support = home / "Library/Application Support"

        def label(path: Path, platform: str = "darwin", app_id: str = "custom", native: bool = False) -> str:
            return runtime_label(str(path), app_id, native, home, platform)

        def prefix(root: Path) -> Path:
            game = root / "drive_c/Games/Game"
            game.mkdir(parents=True)
            (root / "user.reg").write_text(USER_REG)
            return game

        bottle = support / "CrossOver/Bottles/Steam"
        in_bottle = prefix(bottle)
        (bottle / "cxbottle.conf").write_text('[Bottle]\n"WineArch" = "arm64"\n"Preview" = "1"\n', encoding="utf-8")
        self.assertEqual("CrossArch", label(in_bottle))
        (bottle / "cxbottle.conf").write_text('[Bottle]\n"WineArch" = "win64"\n"Preview" = "1"\n', encoding="utf-8")
        self.assertEqual("Wine", label(in_bottle))
        self.assertEqual("Wine", label(prefix(home / "Library/Containers/com.isaacmarovitz.Whisky/Bottles/X")))
        generic = prefix(home / "prefix")
        self.assertEqual(("Wine", "Wine"), (label(generic), label(generic, "linux")))
        self.assertEqual(("macOS", "Linux"), (label(generic, native=True), label(generic, "linux", native=True)))
        self.assertEqual(("", ""), (label(home / "Games/Game"), label(home / "Games/Game", "linux")))
        native = support / "Steam/steamapps/common/Brotato"
        (native / "Brotato.app").mkdir(parents=True)
        self.assertEqual("macOS", label(native, app_id="1942280"))
        proton = home / ".local/share/Steam/steamapps/common/Guac"
        proton.mkdir(parents=True)
        self.assertEqual("Wine", label(proton, "linux", "275390"))

    def test_notproton_runs_arm64_unless_its_tool_is_rosetta(self) -> None:
        home = Path(tempfile.mkdtemp()).resolve()
        steam = home / "Library/Application Support/Steam"
        game = steam / "steamapps/common/Guac"
        game.mkdir(parents=True)
        runners = home / "Library/Application Support/notproton/runners"
        x86 = runners / "crossover-26.3.0.1/CrossOver"
        fex = runners / "crossover-27.0.0.2-fex/CrossOver"
        for tool in (x86 / "lib/wine/x86_64-unix/wine", x86 / "bin/wineserver", fex / "lib/wine/x86_64-unix/wine",
                     fex / "bin/wineserver-x86", fex / "lib/wine/aarch64-unix/wine.app/Contents/MacOS/wine", fex / "bin/wineserver-arm64"):
            tool.parent.mkdir(parents=True, exist_ok=True)
            tool.write_text("")
        self.assertEqual("Wine", runtime_label(str(game), "275390", False, home, "darwin"))
        data = steam / "steamapps/compatdata/275390"
        (data / "pfx").mkdir(parents=True)
        (data / "pfx/user.reg").write_text(USER_REG)
        (data / "notproton-build").write_text("26.3.0.1\n")
        self.assertEqual("Wine", runtime_label(str(game), "275390", False, home, "darwin"))

        def map_tool(name: str, flavor: str, build: str, app_id: str = "275390") -> None:
            (steam / "compatibilitytools.d" / name).mkdir(parents=True, exist_ok=True)
            (steam / "compatibilitytools.d" / name / "flavor").write_text(flavor + "\n")
            (steam / "compatibilitytools.d" / name / "build").write_text(build + "\n")
            (steam / "config").mkdir(exist_ok=True)
            (steam / "config/config.vdf").write_text(
                f'"InstallConfigStore"{{"Software"{{"Valve"{{"Steam"{{"CompatToolMapping"{{"{app_id}"{{"name" "{name}"}}}}}}}}}}}}', encoding="utf-8",
            )

        map_tool("notproton-fex", "fex", "27.0.0.2-fex")
        self.assertEqual("CrossArch", runtime_label(str(game), "275390", False, home, "darwin"))
        map_tool("notproton-fex-rosetta", "rosetta", "27.0.0.2-fex", app_id="0")
        self.assertEqual("Wine", runtime_label(str(game), "275390", False, home, "darwin"))
        bottle = notproton_bottle(data, home, "Guac")
        self.assertEqual((str(fex / "lib/wine/x86_64-unix/wine"),), bottle.command)
        self.assertIn(("WINESERVER", str(fex / "bin/wineserver-x86")), bottle.environment)

USER_REG = (
    "WINE REGISTRY Version 2\n;; All keys relative to REGISTRY\\\\User\\\\S-1-5-21-0-0-0-1000\n\n#arch=win64\n\n"
    "[Software\\\\Wine\\\\AppDefaults\\\\Other.exe\\\\DllOverrides] 1791145017\n#time=1dd543d4e82df34\n\"dxgi\"=\"native\"\n\n"
    "[Software\\\\Wine\\\\DllOverrides] 1791145017\n#time=1dd543d4e82df34\n\"atl100\"=\"native,builtin\"\n\n"
    "[Software\\\\Wine\\\\Fonts] 1791145017\n#time=1dd543d4e82df34\n\"LogPixels\"=dword:00000060\n"
)


class ProtonPrefixTests(unittest.TestCase):
    def setUp(self) -> None:
        self.home = Path(tempfile.mkdtemp())
        self.records = self.home / "records.json"
        steamapps = self.home / "SD/SteamLibrary/steamapps"
        self.game = steamapps / "common/Game"
        self.game.mkdir(parents=True)
        (steamapps / "appmanifest_42.acf").write_text('"AppState"\n{\n"appid" "42"\n"name" "Game"\n"installdir" "Game"\n}\n')
        self.registry = steamapps / "compatdata/42/pfx/user.reg"
        self.setup = LaunchSetup(self.records, "linux", self.home)
        running = mock.patch("launch_setup.game_running", return_value=False)
        self.running = running.start()
        self.addCleanup(running.stop)

    def make_prefix(self, text: str = USER_REG) -> None:
        self.registry.parent.mkdir(parents=True)
        self.registry.write_bytes(text.encode())

    def test_apply_then_remove_restores_the_prefix_exactly(self) -> None:
        self.make_prefix()
        self.setup.apply("42:mod", str(self.game), str(self.game / "Game.exe"), ["dinput8=n,b"])
        text = self.registry.read_text()
        self.assertIn('"atl100"="native,builtin"\n"dinput8"="native,builtin"\n\n[Software\\\\Wine\\\\Fonts]', text)
        info = self.setup.info("42:mod", str(self.game), ["dinput8=n,b"])
        self.assertEqual(({"name": "Game", "tool": "Proton"}, "dinput8=n,b"), (info["bottle"], info["current"]))
        self.setup.remove("42:mod", str(self.game), str(self.game / "Game.exe"))
        self.assertEqual(USER_REG, self.registry.read_text())

    def test_a_prefix_without_the_section_gets_one(self) -> None:
        self.make_prefix("WINE REGISTRY Version 2\n\n#arch=win64\n")
        self.setup.apply("42:mod", str(self.game), str(self.game / "Game.exe"), ["winmm=n,b"])
        lines = self.registry.read_text().split("\n")
        at = next(i for i, line in enumerate(lines) if line.startswith("[Software\\\\Wine\\\\DllOverrides] "))
        self.assertTrue(lines[at + 1].startswith("#time="))
        self.assertEqual('"winmm"="native,builtin"', lines[at + 2])
        self.setup.remove("42:mod", str(self.game), str(self.game / "Game.exe"))
        self.assertNotIn('"winmm"', self.registry.read_text())

    def test_a_game_never_started_waits_for_its_prefix(self) -> None:
        self.assertTrue(prefix_missing(str(self.game), "42", self.home))
        info = self.setup.info("42:mod", str(self.game), ["dinput8=n,b"])
        self.assertEqual((None, PREFIX_NOT_SET_UP), (info["bottle"], info["message"]))
        self.make_prefix()
        self.assertFalse(prefix_missing(str(self.game), "42", self.home))
        self.assertFalse(prefix_missing(str(self.home / "Games/Folder Game"), "custom", self.home))

    def test_a_game_on_another_drive_uses_the_prefix_in_the_main_steam_folder(self) -> None:
        self.registry = self.home / ".local/share/Steam/steamapps/compatdata/42/pfx/user.reg"
        self.make_prefix()
        self.assertFalse(prefix_missing(str(self.game), "42", self.home))
        self.setup.apply("42:mod", str(self.game), str(self.game / "Game.exe"), ["dinput8=n,b"])
        self.assertIn('"dinput8"="native,builtin"', self.registry.read_text())

    def test_a_non_steam_shortcut_uses_the_prefix_of_its_shortcut_id(self) -> None:
        self.registry = self.home / ".local/share/Steam/steamapps/compatdata/2890550795/pfx/user.reg"
        self.make_prefix()
        for shortcut in (self.game.parent / "Shortcut Game", self.home / "Downloads/Shortcut Game"):
            shortcut.mkdir(parents=True)
            self.setup.apply("2890550795:mod", str(shortcut), str(shortcut / "Game.exe"), ["winmm=n,b"])
            self.assertIn('"winmm"="native,builtin"', self.registry.read_text())
            self.assertTrue(self.setup.remove("2890550795:mod", str(shortcut), str(shortcut / "Game.exe"))["changed"])
            self.assertEqual(USER_REG, self.registry.read_text())
        self.assertTrue(prefix_missing(str(self.home / "Downloads/Shortcut Game"), "2890550796", self.home))

    def test_a_prefix_in_another_library_that_steam_lists_is_found(self) -> None:
        steam = self.home / ".local/share/Steam/steamapps"
        steam.mkdir(parents=True)
        other = self.home / "Other Drive"
        (steam / "libraryfolders.vdf").write_text(f'"libraryfolders" {{ "1" {{ "path" "{other.as_posix()}" }} }}')
        self.registry = other / "steamapps/compatdata/7/pfx/user.reg"
        self.make_prefix()
        self.assertFalse(prefix_missing(str(self.home / "Downloads/Shortcut Game"), "7", self.home))

    def test_a_game_installed_inside_a_wine_prefix_uses_that_prefix(self) -> None:
        self.registry = self.home / "Games/lutris/pfx/user.reg"
        self.make_prefix()
        game = self.registry.parent / "drive_c/Games/Game"
        game.mkdir(parents=True)
        self.setup.apply("custom:mod", str(game), str(game / "Game.exe"), ["dinput8=n,b"])
        self.assertIn('"dinput8"="native,builtin"', self.registry.read_text())
        self.assertEqual("Wine", self.setup.info("custom:mod", str(game), ["dinput8=n,b"])["bottle"]["tool"])
        self.setup.remove("custom:mod", str(game), str(game / "Game.exe"))
        self.assertEqual(USER_REG, self.registry.read_text())

    def test_nothing_is_written_while_the_game_runs(self) -> None:
        self.make_prefix()
        self.running.return_value = True
        with self.assertRaisesRegex(PluginError, GAME_RUNNING):
            self.setup.apply("42:mod", str(self.game), str(self.game / "Game.exe"), ["dinput8=n,b"])
        self.assertEqual(USER_REG, self.registry.read_text())

    def test_a_failed_write_keeps_the_prefix_and_leaves_no_temporary_file(self) -> None:
        self.make_prefix()
        replace = os.replace

        def fail_on_registry(source, target) -> None:
            if Path(target).name == "user.reg":
                raise OSError("disk full")
            replace(source, target)

        with mock.patch("launch_setup.os.replace", side_effect=fail_on_registry), self.assertRaisesRegex(PluginError, "disk full"):
            self.setup.apply("42:mod", str(self.game), str(self.game / "Game.exe"), ["dinput8=n,b"])
        self.assertEqual(USER_REG, self.registry.read_text())
        self.assertEqual(["user.reg"], sorted(path.name for path in self.registry.parent.iterdir()))

if __name__ == "__main__":
    unittest.main()
