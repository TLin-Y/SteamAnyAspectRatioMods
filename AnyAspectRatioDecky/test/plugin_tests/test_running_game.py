from pathlib import Path
from unittest.mock import patch

from support.builders import catalog_mod
from support.plugin import PluginTest

from helper.platform_hooks import game_running

CELESTE = catalog_mod("celeste")
RUNNING = "The game is running"


class RunningGameTests(PluginTest):
    def process(self, pid: int, *arguments: str) -> None:
        self.write({f"proc/{pid}/cmdline": "\0".join(arguments) + "\0"}, self.root)

    def test_steam_launches_and_programs_from_the_game_folder_count_as_running(self) -> None:
        proc = self.root / "proc"
        proc.mkdir()
        self.assertFalse(game_running("504230", self.game, proc))
        self.process(10, "bash", "-c", f"ls {self.game}")
        self.process(11, "reaper", "SteamLaunch", "AppId=5042300", "--", "/other/game")
        self.write({"proc/self/cmdline": "x"}, self.root)
        self.assertFalse(game_running("504230", self.game, proc))
        self.process(12, "reaper", "SteamLaunch", "AppId=504230", "--", "/bin/bash", "-c", "x")
        self.assertTrue(game_running("504230", self.game, proc))
        (proc / "12/cmdline").unlink()
        self.process(13, str(self.game / "Celeste.bin.x86_64"))
        self.assertTrue(game_running("custom", self.game, proc))
        self.assertFalse(game_running("504230", self.game, self.root / "missing"))

    def test_applying_while_the_game_runs_says_to_restart_it(self) -> None:
        def apply(running: bool) -> dict:
            with (
                patch.object(self.main.Plugin, "_resolve_mod_game", return_value=(CELESTE, str(self.game))),
                patch.object(self.main, "apply_mod_files", return_value=[]),
                patch.object(self.main.platform_hooks, "game_running", return_value=running) as check,
            ):
                result = self.call("set_mod_applied", CELESTE.mod_id, str(self.game), True)
            check.assert_called_once_with(CELESTE.steam_app_id, Path(self.game))
            return result

        self.assertIn(RUNNING, apply(True)["ini_adjustment_warning"])
        self.assertNotIn("ini_adjustment_warning", apply(False))
