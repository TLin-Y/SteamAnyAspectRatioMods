# AnyAspectRatio for iOS

Play your Windows games in full screen at your screen's shape (4:3 on most iPads) on iPhone and iPad, in Madeira-based game apps such as [Madeira](https://github.com/willfaust/Madeira) and [BCD](https://github.com/thebcd69/bcd-games).

This app finds the Steam games installed in those apps and applies their aspect-ratio fixes. It is the [AnyAspectRatio Decky plugin](../AnyAspectRatioDecky/README.md) as an iOS app.

| Apply a fix per game                       | Play at the screen's shape                     |
| ------------------------------------------ | ---------------------------------------------- |
| ![Games tab on an iPad](../resources/ios-games.jpg) | ![A game in full screen at 4:3](../resources/ios-game.jpg) |

## Install

You need [SideStore](https://sidestore.io) and [LiveContainer](https://github.com/LiveContainer/LiveContainer), with your game app (Madeira, BCD, ...) installed **inside LiveContainer**.

1. Download `AnyAspectRatio-iOS-....ipa` from the [latest release](https://github.com/TLin-Y/SteamAnyAspectRatioMods/releases/latest).
2. In LiveContainer, tap **+** and pick the file.
3. Open **AnyAspectRatio**, press **Scan for supported games** and turn on **Apply** for a game.

The app also sets the game's DLL setting in your game app (the same as **Game's own copy first** in BCD). **Remove** takes the fix and that setting away again.

## How the mods work

Each mod is a small DLL that patches the game engine. Depending on the game, it adds a custom resolution, fixes the aspect ratio and adjusts the FOV, so you see the same view as at 16:9 with more of the scene around it.

- The app only finds your games and copies the mod files into them. An applied mod stays in the game folder and works without the app.
- To get new mods and mod updates, open the Mods tab and press **Update catalog & mods**.

Adjust your game app's resolution and the in-game resolution so the mod works properly:

![System resolution, in-game resolution and mod resolution nested inside each other](../resources/how-mods-work.svg?v=18210063)

## Good to know

- **Resolution:** a fix uses the resolution your game app gives the game, in your screen's shape. If a game is set to another shape (16:9, say), its card shows a red note: pick a resolution under **This screen's shape** in your game app's settings for that game.
- **Controllers in BCD:** SDL games such as Hades see no controller in BCD ([BCD issue #100](https://github.com/thebcd69/bcd-games/issues/100)). Turn on **Settings → Fix controllers in SDL games**: it adds one line to your game app's settings for all games; turn it off to remove it.
- Fixes are made for the Steam version of each game. A game update may need a new fix. Whether a game runs at all depends on your game app.
- Fixes by **Lyall** are shipped as-is and not all tested by me. If one misbehaves, press **Remove** and tell me which game.
- Anti-cheat or online games: use fixes at your own risk.
- This app has zero tracking or upload code, whether offline mode is on or off.
- **Settings → Offline mode** blocks all internet use. Import the offline mods pack from the release page first.
- Deleting the app keeps applied fixes. Press **Remove** on each game first if you want them gone.

## License

MIT, see [LICENSE](../LICENSE). Third-party notices: [THIRD_PARTY_NOTICES.md](../AnyAspectRatioDecky/THIRD_PARTY_NOTICES.md). The app includes [Python](https://www.python.org) (PSF License, through [BeeWare's Python-Apple-support](https://github.com/beeware/Python-Apple-support)) and Mozilla's CA certificates (MPL 2.0). To build it yourself, see [scripts/build_ipa.sh](./scripts/build_ipa.sh).
