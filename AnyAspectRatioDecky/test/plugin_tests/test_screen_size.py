import unittest
from pathlib import Path
from tempfile import TemporaryDirectory

from helper.platform_hooks import _linux_screen


class LinuxScreenTests(unittest.TestCase):
    def test_the_built_in_screen_wins_and_sideways_panels_are_turned(self) -> None:
        for connectors, expected in (
            ({"card0-eDP-1": ("connected", "800x1280\n"), "card0-DP-1": ("disconnected", "")}, (1280, 800)),
            ({"card0-DP-1": ("connected", "3840x2160\n1920x1080\n"), "card0-eDP-1": ("connected", "800x1280\n")}, (1280, 800)),
            ({"card1-HDMI-A-1": ("connected", "2560x1440\n"), "card1-Writeback-1": ("unknown", "")}, (2560, 1440)),
            ({"card0-DSI-1": ("connected", "")}, None),
            ({}, None),
        ):
            with self.subTest(connectors=connectors), TemporaryDirectory() as folder:
                for name, (status, modes) in connectors.items():
                    connector = Path(folder, name)
                    connector.mkdir()
                    (connector / "status").write_text(status + "\n")
                    (connector / "modes").write_text(modes)
                self.assertEqual(expected, _linux_screen(Path(folder)))


if __name__ == "__main__":
    unittest.main()
