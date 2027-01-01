"""Per-game values that a platform shell (the iOS app) replaces; the Decky plugin and desktop app keep these."""
import ctypes
import os
import sys
from pathlib import Path

BUILT_IN_SCREENS = ("eDP", "DSI", "LVDS")
DESKTOPHORZRES, DESKTOPVERTRES = 118, 117


def _linux_screen(connectors: Path) -> tuple[int, int] | None:
    screens = {}
    for connector in sorted(connectors.glob("card*-*")):
        try:
            if (connector / "status").read_text().strip() != "connected":
                continue
            sides = [int(side) for side in (connector / "modes").read_text().split()[0].split("x")]
        except (OSError, ValueError, IndexError):
            continue
        # Handheld panels are often mounted sideways (the Steam Deck's is 800x1280).
        screens[connector.name.split("-")[1]] = (max(sides), min(sides))
    built_in = [size for name, size in screens.items() if name in BUILT_IN_SCREENS]
    return next(iter(built_in or screens.values()), None)


def screen_size() -> tuple[int, int] | None:
    try:
        if sys.platform == "win32":
            context = ctypes.windll.user32.GetDC(None)
            size = tuple(ctypes.windll.gdi32.GetDeviceCaps(context, index) for index in (DESKTOPHORZRES, DESKTOPVERTRES))
            ctypes.windll.user32.ReleaseDC(None, context)
        elif sys.platform == "darwin":
            graphics = ctypes.CDLL("/System/Library/Frameworks/CoreGraphics.framework/CoreGraphics")
            graphics.CGDisplayPixelsWide.restype = graphics.CGDisplayPixelsHigh.restype = ctypes.c_size_t
            display = graphics.CGMainDisplayID()
            size = (graphics.CGDisplayPixelsWide(display), graphics.CGDisplayPixelsHigh(display))
        else:
            return _linux_screen(Path("/sys/class/drm"))
    except (OSError, AttributeError):
        return None
    return size if all(size) else None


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
