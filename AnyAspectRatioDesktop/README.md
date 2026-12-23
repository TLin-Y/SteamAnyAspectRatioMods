# AnyAspectRatio Desktop

Play your games in full screen at any aspect ratio (32:9 / 21:9 / 16:10 / 4:3 / 3:2 etc.) on Windows, macOS and Linux.

This app finds your supported games and applies their aspect-ratio fixes. It is the [AnyAspectRatio Decky plugin](../AnyAspectRatioDecky/README.md) as a desktop app.

| Apply a fix per game                              | Edit its settings                                          |
| ------------------------------------------------- | ---------------------------------------------------------- |
| ![Games tab](../resources/desktop-games.jpg)      | ![Editing a fix's INI](../resources/desktop-edit-ini.jpg) |

## Install

Download the file for your system from the [latest release](https://github.com/TLin-Y/SteamAnyAspectRatioMods/releases/latest):

| System | File | How to start |
|---|---|---|
| Windows 10/11 | `...-Windows.exe` | Run it. If SmartScreen says "Windows protected your PC", click **More info**, then **Run anyway**. |
| macOS (Apple silicon) | `...-macOS.zip` | Unzip and move **AnyAspectRatio** to Applications, then open it. If macOS says it cannot check the app, click **Done**, open **System Settings > Privacy & Security**, scroll down and click **Open Anyway**, then confirm. This is needed once. |
| Linux (x86_64) | `...-Linux.tar.xz` | Extract it and run `AnyAspectRatio/AnyAspectRatio`. |
| Linux (arm64) | `...-Linux-arm64.tar.xz` | Extract it and run `AnyAspectRatio/AnyAspectRatio`. Needs a 2024 or newer distribution (glibc 2.39, for example Ubuntu 24.04). |

The warnings on Windows and macOS appear because the app is not signed with a paid certificate; the app itself does not change your system settings.

Your supported games show up by themselves; turn on **Apply** for a game.

- **macOS:** works with macOS Steam running games through NotProton (Properties > Compatibility > pick a CrossOver version) and with Windows Steam in a CrossOver, CrossOver Preview or Whisky bottle. CrossOver and NotProton load the mod without any extra setting; for Whisky bottles the app sets the Wine DLL override on Apply. Games with a native macOS version (such as Celeste) need the launch option the app shows.
- **Linux:** start each game once in Steam first, so Proton sets it up; the app then needs nothing more. Games with a native Linux version (such as Celeste) show a launch option to paste into the game's Steam properties.
- **Games outside Steam:** add their folder under **Settings → Game folders**.

## How the mods work

Each mod is a small DLL that patches the game engine. Depending on the game, it adds a custom resolution, fixes the aspect ratio and adjusts the FOV, so you see the same view as at 16:9 with more of the scene around it.

- The app only finds your games and copies the mod files into them. An applied mod stays in the game folder and works without the app.
- New mods and mod updates arrive by themselves whenever you open the app.

Adjust your system resolution and in-game resolution so the mod works properly:

![System resolution, in-game resolution and mod resolution nested inside each other](../resources/how-mods-work.svg?v=18210063)

## Good to know

- Fixes are made for the Steam version of each game. A game update may need a new fix.
- Fixes by **Lyall** are shipped as-is and not all tested by me. If one misbehaves, press **Remove** and tell me which game.
- Anti-cheat or online games: use fixes at your own risk.
- This app has zero tracking or upload code, whether offline mode is on or off.
- **Settings → Offline mode** blocks all internet use. Import the offline mods pack from the release page first.
- Deleting the app keeps applied fixes. Press **Remove** on each game first if you want them gone.

## License

MIT, see [LICENSE](../LICENSE). Third-party notices: [THIRD_PARTY_NOTICES.md](../AnyAspectRatioDecky/THIRD_PARTY_NOTICES.md); each download includes the licenses of the open-source parts it uses. To build the app yourself, see [build.py](./build.py).
