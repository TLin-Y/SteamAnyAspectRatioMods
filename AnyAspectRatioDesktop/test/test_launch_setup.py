import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from backend import plugin_root

sys.path.insert(0, str(plugin_root()))

from helper.errors import PluginError

from launch_setup import (
    KEY,
    NOTPROTON_NOT_SET_UP,
    STEAM_MANUAL,
    LaunchSetup,
    bottle_for,
    describe,
    parse_overrides,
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

    def _bottle(self, game_path: str) -> FakeBottle:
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

    def test_linux_without_a_bottle_explains_the_steam_setting(self) -> None:
        setup = LaunchSetup(self.records, "linux", Path(tempfile.mkdtemp()))
        with self.assertRaisesRegex(PluginError, "Launch Options"):
            setup.read("1:mod", "/games/Game", ["dinput8=n,b"])
        info = setup.info("1:mod", "/games/Game", ["dinput8=n,b"])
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
        data.mkdir(parents=True)
        (data / "notproton-build").write_text("26.3.0.1\nCrossOver 26.3\n")
        wine = home / "Library/Application Support/notproton/runners/crossover-26.3.0.1/CrossOver"
        for tool in ("lib/wine/x86_64-unix/wine", "bin/wineserver"):
            (wine / tool).parent.mkdir(parents=True, exist_ok=True)
            (wine / tool).write_text("")
        bottle = setup._bottle(str(game))
        self.assertEqual(("NotProton", "Guac", (str(wine / "lib/wine/x86_64-unix/wine"),)), (bottle.tool, bottle.name, bottle.command))
        self.assertIn(("WINEPREFIX", str(data / "pfx")), bottle.environment)
        self.assertIn(("WINESERVER", str(wine / "bin/wineserver")), bottle.environment)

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
        bottle = LaunchSetup(self.records, "darwin", home)._bottle(str(game))
        self.assertEqual(game.parents[2].resolve(), bottle.prefix.resolve())
        with self.assertRaisesRegex(PluginError, "Launch Options"):
            LaunchSetup(self.records, "linux", home)._bottle(str(game))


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


if __name__ == "__main__":
    unittest.main()
