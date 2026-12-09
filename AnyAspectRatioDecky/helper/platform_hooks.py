"""Per-game values that a platform shell (the iOS app) replaces; the Decky plugin and desktop app keep these."""
from pathlib import Path


def game_resolution(game_path: Path, default: tuple[int, int]) -> tuple[int, int]:
    return default


def resolution_mismatch(game_path: Path) -> dict[str, str]:
    """{"emulator": name, "resolution": "WxH"} when the emulator runs this game in another shape than the screen."""
    return {}
