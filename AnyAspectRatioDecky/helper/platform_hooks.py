"""Per-game values that a platform shell (the iOS app) replaces; the Decky plugin and desktop app keep these."""
import os
from pathlib import Path


def game_resolution(game_path: Path, default: tuple[int, int]) -> tuple[int, int]:
    return default


def game_running(steam_app_id: str, game_path: Path, proc: Path = Path("/proc")) -> bool:
    """Linux: Steam's launcher for this app id, or a program started from the game folder, is running."""
    if not proc.is_dir():
        return False
    launch = f"AppId={steam_app_id}".encode() if steam_app_id.isdigit() else None
    folder = os.fsencode(os.path.join(game_path, ""))
    for entry in proc.iterdir():
        if not entry.name.isdigit():
            continue
        try:
            arguments = (entry / "cmdline").read_bytes().split(b"\0")
        except OSError:
            continue
        if launch and b"SteamLaunch" in arguments and launch in arguments:
            return True
        if arguments and arguments[0].startswith(folder):
            return True
    return False


def resolution_mismatch(game_path: Path) -> dict[str, str]:
    """{"emulator": name, "resolution": "WxH"} when the emulator runs this game in another shape than the screen."""
    return {}
