import json
import os
import plistlib
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

REPO = Path(__file__).resolve().parents[3]
for folder in (REPO / "AnyAspectRatioIOS/python", REPO / "AnyAspectRatioDesktop", REPO / "AnyAspectRatioDecky"):
    sys.path.insert(0, str(folder))

import madeira  # noqa: E402
from launch_setup import LaunchSetup  # noqa: E402

IPAD_PRO_13 = 1376 / 1032
SANABI = "Program Files (x86)/Steam/steamapps/common/SANABI"


class ResolutionTests(unittest.TestCase):
    def test_shape_matches_bcd_defaults(self) -> None:
        self.assertEqual((1112, 832), madeira.shape(IPAD_PRO_13, madeira.DEFAULT_PIXELS))

    def test_screen_aspect_reads_either_orientation(self) -> None:
        self.assertAlmostEqual(IPAD_PRO_13, madeira.screen_aspect({madeira.SCREEN_ENVIRONMENT: "1032x1376"}))
        self.assertAlmostEqual(4 / 3, madeira.screen_aspect({}))

    def test_bcd_size_caps_the_pixels_and_the_screen_sets_the_shape(self) -> None:
        def game(size):
            return madeira.Game(madeira.Install(Path("/docs"), "bcd", "BCD"), SANABI, size)

        cases = {
            (1112, 832): ((1112, 832), {}),
            (1280, 720): ((1112, 832), {"emulator": "BCD", "resolution": "1280x720"}),
            (1920, 1080): ((1664, 1248), {"emulator": "BCD", "resolution": "1920x1080"}),
            None: ((1112, 832), {}),
        }
        for size, (expected, mismatch) in cases.items():
            with self.subTest(size=size):
                self.assertEqual(expected, madeira.game_resolution(game(size), (1280, 800), IPAD_PRO_13))
                self.assertEqual(mismatch, madeira.resolution_mismatch(game(size), IPAD_PRO_13))
        self.assertEqual((1176, 880), madeira.game_resolution(None, (1280, 800), IPAD_PRO_13))


class BcdFolderTests(unittest.TestCase):
    def setUp(self) -> None:
        self.root = Path(tempfile.mkdtemp())
        self.documents = self.root / "BCD-UUID/Documents"
        self.game_path = self.documents / "wine/drive_c" / SANABI
        self.game_path.mkdir(parents=True)
        library = {"entries": [{"relativePath": SANABI, "resolution": "1280x720", "steamAppID": 1562700}]}
        (self.documents / "bcd-library.json").write_text(json.dumps(library), encoding="utf-8")

    def test_finds_the_game_and_its_settings_file(self) -> None:
        game = madeira.find_game(self.game_path)
        self.assertEqual((1280, 720), game.resolution)
        # The name BCD gave SANABI's file on a real iPad.
        self.assertEqual(self.root / "BCD-UUID" / madeira.CONFIGS / "3ae072203b5bcef9.cfg", game.config)
        self.assertIsNone(madeira.find_game(self.root / "elsewhere/SANABI"))

    def test_overrides_round_trip_keeps_bcd_settings(self) -> None:
        config = madeira.find_game(self.game_path).config
        config.parent.mkdir(parents=True)
        original = ("# BCD's recommended settings\nenv.MADEIRA_EC_HOOK_TRACE = 0\n"
                    "env.WINEDLLOVERRIDES = galaxy64=;dsound=n,b\n")
        config.write_text(original, encoding="utf-8")

        class Setup(LaunchSetup):
            def _bottle(self, game_path: str, record_key: str) -> madeira.ConfigBottle:
                return madeira.ConfigBottle(config, "BCD")

        setup = Setup(self.root / "records.json")
        result = setup.apply("1562700:sanabi", str(self.game_path), "", ["winmm=n,b"])
        self.assertEqual("winmm=n,b", result["updatedOptions"])
        lines = config.read_text(encoding="utf-8").splitlines()
        self.assertEqual("env.WINEDLLOVERRIDES = galaxy64=;dsound=n,b;winmm=n,b", lines[-1])
        self.assertEqual({"galaxy64": "", "dsound": "native,builtin", "winmm": "native,builtin"},
                         madeira.ConfigBottle(config, "BCD").read(madeira.OVERRIDES_KEY))

        removed = setup.remove("1562700:sanabi", str(self.game_path), "")
        self.assertTrue(removed["changed"])
        self.assertEqual(original, config.read_text(encoding="utf-8"))

    def test_a_new_settings_file_holds_only_the_overrides(self) -> None:
        config = madeira.find_game(self.game_path).config
        bottle = madeira.ConfigBottle(config, "BCD")
        bottle.write(madeira.OVERRIDES_KEY, "dinput8", "native,builtin")
        self.assertEqual("env.WINEDLLOVERRIDES = dinput8=n,b\n", config.read_text(encoding="utf-8"))
        bottle.write(madeira.OVERRIDES_KEY, "dinput8", None)
        self.assertEqual("", config.read_text(encoding="utf-8"))


class MadeiraLayoutTests(unittest.TestCase):
    def test_upstream_madeira_is_found_and_named_by_livecontainer(self) -> None:
        documents_root = Path(tempfile.mkdtemp()) / "Documents"
        container = documents_root / "Data/Application/MADEIRA-UUID"
        documents = container / "Documents"
        game_path = documents / "wine/drive_c" / SANABI
        game_path.mkdir(parents=True)
        (documents / "madeira-library.json").write_text(
            json.dumps({"entries": [{"relativePath": SANABI, "resolution": "1112x832"}]}), encoding="utf-8")
        bundle = documents_root / "Applications/com.example.madeira.app"
        bundle.mkdir(parents=True)
        (bundle / "LCAppInfo.plist").write_bytes(plistlib.dumps({"LCDataUUID": "MADEIRA-UUID"}))
        (bundle / "Info.plist").write_bytes(plistlib.dumps({"CFBundleDisplayName": "Madeira"}))

        game = madeira.find_game(game_path)
        self.assertEqual(("madeira", "Madeira"), (game.install.prefix, game.install.name))
        self.assertEqual(documents / "madeira.cfg", game.install.global_config)
        self.assertEqual(container / madeira.CONFIGS / "3ae072203b5bcef9.cfg", game.config)
        (documents / "madeira-library.json").write_text('{"entries": [{"relativePath": "%s", "resolution": "1280x720"}]}' % SANABI)
        self.assertEqual({"emulator": "Madeira", "resolution": "1280x720"},
                         madeira.resolution_mismatch(madeira.find_game(game_path), IPAD_PRO_13))


class ControllerFixTests(unittest.TestCase):
    def test_switch_sets_and_restores_bcds_global_setting(self) -> None:
        root = Path(tempfile.mkdtemp()) / "Documents/Data/Application"
        home = root / "OWN"
        home.mkdir(parents=True)
        documents = root / "BCD-UUID/Documents"
        documents.mkdir(parents=True)
        (documents / "bcd-library.json").write_text('{"entries": []}', encoding="utf-8")
        config = documents / "bcd.cfg"
        config.write_text("env.MADEIRA_JIT_SHORTCUT = 1\n", encoding="utf-8")
        self.assertEqual([(documents, "bcd", "BCD")], [(i.documents, i.prefix, i.name) for i in madeira.installs(home)])

        with patch.dict(os.environ, {"HOME": str(home), "USERPROFILE": str(home)}):
            import ios_backend

            backend = ios_backend.IosBackend(home / "data")
            self.assertEqual({"available": True, "enabled": False, "apps": ["BCD"]}, backend.bcd_controller_fix())
            self.assertEqual({"available": True, "enabled": True, "apps": ["BCD"]}, backend.bcd_controller_fix(True))
            self.assertEqual("env.MADEIRA_JIT_SHORTCUT = 1\nenv.SDL_JOYSTICK_RAWINPUT = 0\n", config.read_text(encoding="utf-8"))
            self.assertEqual({"available": True, "enabled": False, "apps": ["BCD"]}, backend.bcd_controller_fix(False))
            self.assertEqual("env.MADEIRA_JIT_SHORTCUT = 1\n", config.read_text(encoding="utf-8"))

            madeira.set_value(config, madeira.SDL_RAWINPUT_KEY, "1")  # the user's own choice
            backend.bcd_controller_fix(True)
            madeira.set_value(config, madeira.SDL_RAWINPUT_KEY, "2")  # changed by hand while on: theirs to keep
            backend.bcd_controller_fix(False)
            self.assertEqual("2", madeira.get_value(config, madeira.SDL_RAWINPUT_KEY))
            backend.stop()


if __name__ == "__main__":
    unittest.main()
