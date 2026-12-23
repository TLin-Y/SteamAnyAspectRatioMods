import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from backend import plugin_root

sys.path.insert(0, str(plugin_root()))

from helper.errors import PluginError
from utils.steam_vdf import parse_vdf

from steam_launch_options import (
    STEAM_RUNNING,
    SteamLaunchOptions,
    merge_wrapper,
    remove_owned,
    serialize,
    user_config,
    with_launch_options,
    wrapper_tokens,
)

MAC_WRAPPER = "/Users/lin/Library/Application Support/Steam/steamapps/common/Celeste/Celeste.app/Contents/Resources/aar_run.sh"
MAC_OPTION = """/bin/bash -c '[ -f "$0" ] && exec bash "$0" "$@"; exec "$@"' "/Users/lin/Library/Application Support/Steam/steamapps/common/Celeste/Celeste.app/Contents/Resources/aar_run.sh" %command%"""
STORED = r'''"LaunchOptions"		"/bin/bash -c '[ -f \"$0\" ] && exec bash \"$0\" \"$@\"; exec \"$@\"' \"/Users/lin/Library/Application Support/Steam/steamapps/common/Celeste/Celeste.app/Contents/Resources/aar_run.sh\" %command%"'''


def localconfig(apps: str) -> str:
    return (
        '"UserLocalConfigStore"\n{\n\t"Broadcast"\n\t{\n\t\t"Permissions"\t\t"1"\n\t}\n'
        '\t"Software"\n\t{\n\t\t"Valve"\n\t\t{\n\t\t\t"Steam"\n\t\t\t{\n'
        f'\t\t\t\t"apps"\n\t\t\t\t{{\n{apps}\t\t\t\t}}\n'
        '\t\t\t\t"LastPlayedTimesSyncTime"\t\t"1"\n\t\t\t}\n\t\t}\n\t}\n}\n'
    )


APP_WITH_OTHER = '\t\t\t\t\t"504230"\n\t\t\t\t\t{\n\t\t\t\t\t\t"LastPlayed"\t\t"1797900000"\n\t\t\t\t\t}\n'
OTHER_APP = '\t\t\t\t\t"1145360"\n\t\t\t\t\t{\n\t\t\t\t\t\t"LaunchOptions"\t\t"PROTON_LOG=1 %command%"\n\t\t\t\t\t}\n'


class FakeSteam:
    state = False
    quits = 0

    def __init__(self, root: Path, platform: str) -> None:
        self.root = root

    def running(self) -> bool:
        return FakeSteam.state

    def quit(self) -> None:
        FakeSteam.quits += 1
        FakeSteam.state = False


class WrapperTextTests(unittest.TestCase):
    def test_the_wrapper_matches_the_plugin_and_what_steam_keeps(self) -> None:
        self.assertEqual(MAC_OPTION, serialize(wrapper_tokens(MAC_WRAPPER)) + " %command%")
        self.assertEqual((MAC_OPTION, True, True), merge_wrapper("", MAC_WRAPPER))
        document = parse_vdf(localconfig('\t\t\t\t\t"504230"\n\t\t\t\t\t{\n\t\t\t\t\t\t' + STORED + "\n\t\t\t\t\t}\n"))
        stored = document["UserLocalConfigStore"]["Software"]["Valve"]["Steam"]["apps"]["504230"]["LaunchOptions"]
        self.assertEqual(MAC_OPTION, stored)
        self.assertEqual((MAC_OPTION, False, False), merge_wrapper(stored, MAC_WRAPPER))

    def test_the_wrapper_goes_after_variables_and_before_the_command(self) -> None:
        merged, added, command = merge_wrapper("MANGOHUD=1 %command% -windowed", "/g/aar_run.sh")
        self.assertEqual(
            "MANGOHUD=1 /bin/bash -c '[ -f \"$0\" ] && exec bash \"$0\" \"$@\"; exec \"$@\"' \"/g/aar_run.sh\" %command% -windowed", merged,
        )
        self.assertEqual((True, False), (added, command))
        self.assertEqual(("MANGOHUD=1 %command% -windowed", True), remove_owned(merged, {"wrapper": "/g/aar_run.sh", "original": "MANGOHUD=1 %command% -windowed"}))

    def test_remove_takes_the_added_command_only_when_nothing_else_changed(self) -> None:
        record = {"wrapper": "/g/aar_run.sh", "original": "", "commandTokenAdded": True}
        merged = merge_wrapper("", "/g/aar_run.sh")[0]
        self.assertEqual(("", True), remove_owned(merged, record))
        self.assertEqual(("%command% -dx11", True), remove_owned(merged + " -dx11", record))

    def test_a_moved_game_gets_its_new_wrapper_in_place_of_the_old_one(self) -> None:
        old = merge_wrapper("-dx11", "/sd/Celeste/aar_run.sh")[0]
        self.assertEqual(merge_wrapper("-dx11", "/home/Celeste/aar_run.sh")[0], merge_wrapper(old, "/home/Celeste/aar_run.sh", "/sd/Celeste/aar_run.sh")[0])

    def test_unbalanced_quotes_are_refused(self) -> None:
        with self.assertRaisesRegex(PluginError, "incomplete quoting"):
            merge_wrapper('"%command%', "/g/aar_run.sh")


class LocalConfigTextTests(unittest.TestCase):
    def test_an_existing_value_is_replaced_and_nothing_else(self) -> None:
        text = localconfig(OTHER_APP + '\t\t\t\t\t"504230"\n\t\t\t\t\t{\n\t\t\t\t\t\t"LaunchOptions"\t\t"-old"\n\t\t\t\t\t}\n')
        updated = with_launch_options(text, "504230", MAC_OPTION)
        self.assertEqual(text.replace('"-old"', STORED.partition("\t\t")[2]), updated)

    def test_an_app_without_launch_options_gets_the_line_first(self) -> None:
        updated = with_launch_options(localconfig(APP_WITH_OTHER), "504230", "-x \"y\"")
        self.assertIn('\t\t\t\t\t{\n\t\t\t\t\t\t"LaunchOptions"\t\t"-x \\"y\\""\n\t\t\t\t\t\t"LastPlayed"', updated)
        apps = parse_vdf(updated)["UserLocalConfigStore"]["Software"]["Valve"]["Steam"]["apps"]
        self.assertEqual({"LaunchOptions": '-x "y"', "LastPlayed": "1797900000"}, apps["504230"])

    def test_a_missing_app_gets_its_own_section_and_crlf_stays(self) -> None:
        text = localconfig(OTHER_APP).replace("\n", "\r\n")
        updated = with_launch_options(text, "504230", "%command%")
        self.assertNotIn("\n", updated.replace("\r\n", ""))
        apps = parse_vdf(updated)["UserLocalConfigStore"]["Software"]["Valve"]["Steam"]["apps"]
        self.assertEqual({"LaunchOptions": "%command%"}, apps["504230"])
        self.assertEqual("PROTON_LOG=1 %command%", apps["1145360"]["LaunchOptions"])

    def test_a_config_without_an_apps_section_is_left_alone(self) -> None:
        with self.assertRaisesRegex(PluginError, "Start the game once"):
            with_launch_options('"UserLocalConfigStore"\n{\n}\n', "504230", "%command%")


class SteamLaunchOptionsTests(unittest.TestCase):
    def setUp(self) -> None:
        self.home = Path(tempfile.mkdtemp())
        self.steam = self.home / ".local/share/Steam"
        self.game = self.steam / "steamapps/common/Celeste"
        self.game.mkdir(parents=True)
        (self.steam / "steamapps/libraryfolders.vdf").write_text(
            f'"libraryfolders"\n{{\n\t"0"\n\t{{\n\t\t"path"\t\t"{self.steam.as_posix()}"\n\t}}\n}}\n', encoding="utf-8",
        )
        (self.steam / "config").mkdir()
        (self.steam / "config/loginusers.vdf").write_text(
            '"users"\n{\n\t"76561199080880129"\n\t{\n\t\t"AccountName"\t\t"a"\n\t\t"timestamp"\t\t"200"\n\t}\n'
            '\t"76561198774126148"\n\t{\n\t\t"AccountName"\t\t"b"\n\t\t"timestamp"\t\t"100"\n\t}\n}\n', encoding="utf-8",
        )
        for account in ("1120614401", "813860420"):
            (self.steam / f"userdata/{account}/config").mkdir(parents=True)
            (self.steam / f"userdata/{account}/config/localconfig.vdf").write_text(localconfig(APP_WITH_OTHER), encoding="utf-8")
        self.config = self.steam / "userdata/1120614401/config/localconfig.vdf"
        self.wrapper = (self.game / "aar_run.sh").as_posix()
        self.records = self.home / "data/steam_launch_options.json"
        FakeSteam.state, FakeSteam.quits = False, 0
        self.options = SteamLaunchOptions(self.records, "linux", self.home, FakeSteam)

    def apply(self, quit_steam: bool = False) -> dict:
        return self.options.apply("504230:celeste", "504230", str(self.game), self.wrapper, quit_steam)

    def remove(self, quit_steam: bool = False) -> dict:
        return self.options.remove("504230:celeste", "504230", str(self.game), quit_steam)

    def test_the_newest_login_is_the_account_changed(self) -> None:
        self.assertEqual(self.config, user_config(self.steam))
        (self.steam / "config/loginusers.vdf").write_text(
            '"users"\n{\n\t"76561198774126148"\n\t{\n\t\t"MostRecent"\t\t"1"\n\t\t"timestamp"\t\t"1"\n\t}\n}\n', encoding="utf-8",
        )
        self.assertEqual(self.steam / "userdata/813860420/config/localconfig.vdf", user_config(self.steam))

    def test_apply_while_steam_is_closed_writes_and_remove_restores_the_file(self) -> None:
        before = self.config.read_bytes()
        plan = self.options.prepare("504230:celeste", "504230", str(self.game), self.wrapper)
        self.assertEqual({"currentOptions": "", "proposedOptions": merge_wrapper("", self.wrapper)[0], "steamRunning": False}, plan)
        self.assertEqual(plan["proposedOptions"], self.apply()["updatedOptions"])
        self.assertEqual(plan["proposedOptions"], self.options.read("504230", str(self.game)))
        self.assertEqual(before, (self.steam / "userdata/813860420/config/localconfig.vdf").read_bytes())
        self.assertEqual(plan["proposedOptions"], self.apply()["updatedOptions"])
        removal = self.remove()
        self.assertEqual((True, True, ""), (removal["hadRecord"], removal["changed"], removal["updatedOptions"]))
        self.assertEqual("", self.options.read("504230", str(self.game)))
        self.assertEqual({}, json.loads(self.records.read_text(encoding="utf-8")))
        self.assertEqual(0, FakeSteam.quits)

    def test_an_option_already_set_by_hand_needs_no_steam_quit_and_is_left_on_remove(self) -> None:
        self.config.write_text(with_launch_options(self.config.read_text(encoding="utf-8"), "504230", merge_wrapper("", self.wrapper)[0]), encoding="utf-8")
        FakeSteam.state = True
        plan = self.options.prepare("504230:celeste", "504230", str(self.game), self.wrapper)
        self.assertFalse(plan["steamRunning"])
        self.assertEqual(plan["currentOptions"], self.apply()["updatedOptions"])
        self.assertFalse(self.records.exists())
        self.assertFalse(self.remove()["hadRecord"])
        self.assertEqual(0, FakeSteam.quits)

    def test_a_running_steam_is_closed_only_when_the_user_agreed_and_stays_closed(self) -> None:
        FakeSteam.state = True
        before = self.config.read_bytes()
        self.assertTrue(self.options.prepare("504230:celeste", "504230", str(self.game), self.wrapper)["steamRunning"])
        with self.assertRaisesRegex(PluginError, STEAM_RUNNING):
            self.apply()
        self.assertEqual(before, self.config.read_bytes())
        self.assertFalse(self.records.exists())
        self.apply(quit_steam=True)
        self.assertEqual((1, False), (FakeSteam.quits, FakeSteam.state))
        self.assertIn("aar_run.sh", self.options.read("504230", str(self.game)))
        self.assertEqual({"steamRunning": False}, self.options.plan_remove("504230:celeste", "504230", str(self.game)))
        FakeSteam.state = True
        self.assertEqual({"steamRunning": True}, self.options.plan_remove("504230:celeste", "504230", str(self.game)))
        with self.assertRaisesRegex(PluginError, STEAM_RUNNING):
            self.remove()
        self.assertIn("aar_run.sh", self.options.read("504230", str(self.game)))
        self.assertTrue(self.remove(quit_steam=True)["changed"])
        self.assertEqual(2, FakeSteam.quits)
        self.assertEqual({"steamRunning": False}, self.options.plan_remove("504230:celeste", "504230", str(self.game)))
        self.assertEqual("", self.options.read("504230", str(self.game)))

    def test_a_game_outside_steam_libraries_is_refused(self) -> None:
        other = self.home / "Games/Celeste"
        other.mkdir(parents=True)
        with self.assertRaisesRegex(PluginError, "not in a Steam library"):
            self.options.prepare("504230:celeste", "504230", str(other), (other / "aar_run.sh").as_posix())


if __name__ == "__main__":
    unittest.main()
