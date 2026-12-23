# AnyAspectRatio v2.5.0: one tap per game on Steam Deck, Windows, macOS, Linux and iOS, now with native Linux and macOS games

## New in 2.5.0

- **Native Linux and macOS games:** a mod can now also support a game's native Linux or macOS version, starting with Celeste. The Decky plugin and the desktop app install it and set (or show) the launch option. If the mod files are removed, the game still starts.
- **Always up to date:** opening the plugin (or its Games tab) fetches the newest mod list and rescans your games, with a progress bar. Scan and Update buttons are only needed by hand now, so they sit behind **Settings > More settings**.
- **Exclude games:** **Excluded games** above the game list picks the games the plugin leaves alone. Offline-only mods (Elden Ring, Dark Souls III, ACE COMBAT 8, Virtua Fighter 5) start excluded unless they are already applied.
- **Clearer list:** newest installed games first (or A-Z), the game filter looks like a search box, the credits say how many of each author's mods are applied, and two installs of the same game (for example in CrossOver and CrossOver Preview) are both listed with their folders. The INI editor sets settings apart from comments, and ReadMe images fit the panel.
- **macOS:** games in CrossOver, CrossOver Preview and NotProton need no Wine DLL override any more; the app only copies the mod files.
- **Linux desktop app:** about 30% smaller download, a new arm64 build, and Proton games get their DLL override in the game's own prefix, so there is no launch option to paste.
- **Fixes:** the update check no longer runs into GitHub's hourly limit; Apply all shows one game's dialog at a time; changing a mod while the game runs tells you to restart it; a second copy of a game (DRAGON BALL Z: KAKAROT's HD edition) installed later is filled by Apply; the removal prompt names every changed INI and the settings you changed in it.
- **New fixes:** Alice: Madness Returns, ANIMAL WELL, Celeste, Disco Elysium, Dragon's Dogma 2, GOD EATER 2 Rage Burst, GOD EATER 3, GOD EATER RESURRECTION, Hotline Miami, Hotline Miami 2: Wrong Number, Monster Hunter Wilds, Resident Evil 4 (2005), SIGNALIS, Sleeping Dogs: Definitive Edition, Spyro Reignited Trilogy, Tales of Eternia Remastered, Tales of Graces f Remastered, Tales of Symphonia, Toy Story 3 Complete Edition and Waltz and Jam.
- **Updated:** Apollo Justice: Ace Attorney Trilogy, Cuphead, Dark Souls III, DAVE THE DIVER, Hades, Injustice 2, METAL GEAR RISING: REVENGEANCE, Monster Hunter Rise, Monster Hunter: World, Onimusha: Way of the Sword, Persona 5 Royal, PRAGMATA, Resident Evil Requiem, Tales of Arise and Tales of Vesperia: Definitive Edition.

## New in 2.4.1

- **Fixed:** the Decky plugin 2.4.0 didn't start, so Scan did nothing. If you have 2.4.0, install the 2.4.1 zip by hand.
- **Updated:** Devil May Cry HD Collection.

## New in 2.4.0

- **New fixes:** ACE COMBAT 8: WINGS OF THEVE, Call of Juarez: Gunslinger, Cuphead, Denshattack!, Devil May Cry HD Collection, Injustice 2, Mortal Kombat 1, OCTOPATH TRAVELER, Phantom Blade Zero, Resident Evil 0, Resident Evil HD Remaster, Tales of Vesperia: Definitive Edition, TEKKEN 7, TEKKEN 8 and Virtua Fighter 5 R.E.V.O. World Stage.
- **Updated:** DAVE THE DIVER, DYNASTY WARRIORS 9, DYNASTY WARRIORS 9 Empires, FINAL FANTASY XV WINDOWS EDITION, Hades, METAL GEAR RISING: REVENGEANCE, Mortal Kombat 11, SAMURAI WARRIORS 4 DX, THE KING OF FIGHTERS XV, Visions of Mana, WARRIORS OROCHI 3 Ultimate and Ys VIII: Lacrimosa of DANA.
- **31 languages.** 20 more languages in Steam's order: ไทย, العربية, Bahasa Indonesia, Bahasa Melayu, Български, Čeština, Dansk, Español (Latinoamérica), Ελληνικά, Magyar, Nederlands, Norsk, Polski, Português, Română, Suomi, Svenska, Türkçe, Tiếng Việt, Українська. The plugin follows Steam's language, or pick one in Settings.
- **iOS app.** The same app for iPhone and iPad, for Steam games run in Wine apps (Madeira, BCD) inside LiveContainer. See the [iOS guide](https://github.com/TLin-Y/SteamAnyAspectRatioMods/blob/main/AnyAspectRatioIOS/README.md).

## New in 2.3.0

- **New fixes:** Alabaster Dawn, DRAGON BALL Z: KAKAROT, God of War, God of War Ragnarok, METAL GEAR RISING: REVENGEANCE, Mina the Hollower, Mortal Kombat 11, NARUTO SHIPPUDEN: Ultimate Ninja STORM 4, NARUTO X BORUTO Ultimate Ninja STORM CONNECTIONS, Rayman Legends Retold, Romancing SaGa 2: Revenge of the Seven, SCARLET NEXUS, Sea of Stars, SHINOBI: Art of Vengeance, Shogun Showdown, THE KING OF FIGHTERS XV, The Messenger and To the Moon.
- **Updated:** Absolum (now my own fix), AI: THE SOMNIUM FILES, DAVE THE DIVER, Dead Cells, Hades, Life is Strange 2, Monster Hunter Rise, Monster Hunter: World, Persona 5 Royal, Resident Evil 2/3/4/7/Village/Requiem and SANABI.
- **11 languages.** The plugin follows Steam's language: English, Simplified and Traditional Chinese, Japanese, Korean, French, German, Spanish, Italian, Brazilian Portuguese and Russian. You can also pick one in Settings.
- **Apply or update everything at once.** The Games tab has **Apply all mods** and **Update all mods**. It lists the games before it starts, then applies them one by one, asking each game what its own Apply would ask.
- **DLC editions.** When a game's DLC edition lives in its own folder (DRAGON BALL Z: KAKAROT HD), Apply installs the fix there too, and Remove takes it out of both.
- **macOS with NotProton.** Games that macOS Steam runs through NotProton (Properties > Compatibility > a CrossOver version) get their Wine DLL overrides set on Apply, like games in a CrossOver bottle. CrossOver Preview (CrossArch, not Wine) needs none.
- **Fixes on Steam Deck, Linux and macOS:** Black Myth: Wukong, Deus Ex: Mankind Divided, Dragon Age II, Dragon Age: Origins, DRAGON QUEST III HD-2D Remake, DRAGON QUEST TREASURES, Mandragora, Master Detective Archives: RAIN CODE Plus, Syberia: The World Before and Watch_Dogs now install there (their zips use Windows-style paths).
- **Fixes:** saving a mod's settings no longer overwrites changes made elsewhere in the meantime, and a page that fails to load no longer reopens the same error dialog over and over.

## New in 2.2.0

- **New fixes:** DYNASTY WARRIORS 9, DYNASTY WARRIORS 9 Empires, Dynasty Warriors 8 Empires, ONE PIECE PIRATE WARRIORS 3, SAMURAI WARRIORS 4 DX, SAMURAI WARRIORS 4-II, SAMURAI WARRIORS 5 and Sonic Frontiers.
- **My own fixes now** for FINAL FANTASY RESONANCE, Hades, Monster Hunter: World and Sonic Racing: CrossWorlds, replacing the third-party ones.
- **Updated:** Devil May Cry 4 Special Edition, DYNASTY WARRIORS 6, 7 and 8, Plants vs. Zombies GOTY Edition, Rayman Legends, SAMURAI WARRIORS: Spirit of Sanada and Warriors Orochi 4 Ultimate.
- **Fixes from the author's page.** Some authors don't allow their files to be shared, so I don't host them. Their fixes are listed again: press **Get** to open the author's page, download the zip, then **Scan**. The plugin finds the zip in your Downloads folder (or press **Choose zip**), installs it and sets your resolution. It keeps its own copy, so Remove still works after you delete the download. The first one is FINAL FANTASY X/X-2 HD Remaster (Kamiccolo). The Mods tab lists these authors under **External Source (untested)**.
- **Choose what to delete.** The Mods tab's delete button now asks which local files to remove: caches, logs, or the saved author downloads.

## New in 2.1.0

- **New fixes:** Bayonetta, CRISIS CORE -FINAL FANTASY VII- REUNION, DYNASTY WARRIORS 6, Emperor: Rise of the Middle Kingdom, FINAL FANTASY XV WINDOWS EDITION, Hollow Knight, Hollow Knight: Silksong, Life is Strange Remastered, Life is Strange: Before the Storm Remastered, Life is Strange 2, Plants vs. Zombies GOTY Edition (16:9; back up your save first, see its ReadMe), STAR OCEAN THE SECOND STORY R and The Adventures of Elliot: The Millennium Tales.
- **Updated:** DAVE THE DIVER, Dead Cells, Devil May Cry 4 Special Edition, Devil May Cry 5, DmC Devil May Cry, Dynasty Warriors 3: Complete Edition Remastered, DYNASTY WARRIORS 7 and 8, Dynasty Warriors: Origins, Final Fantasy XIII, both Guacamelee! games, Ninja Gaiden Sigma 2, Nioh: Complete Edition, both Ori games, Persona 5 Royal, Resident Evil 2/3/4/7/Village/Requiem, SAMURAI WARRIORS: Spirit of Sanada, Warriors Orochi 3 and 4 Ultimate and Ys VIII: Lacrimosa of DANA.
- **Removed:** Bloodstained: Ritual of the Night and Detroit: Become Human.
- **Desktop app updates.** Check for a new version in the app and open its download.
- **Scan progress** in the Games tab, and mods grouped by author in the Mods tab.
- **Clearer labels.** Undertale and Plants vs. Zombies now show **(4:3 -> 16:9 Fix)** in the Games tab.
- **Safer Apply.** If Apply fails partway, the original files it had replaced are put back.
- **Cleaner Remove.** Remove now works when the game's original files are read-only on Windows, and restored files keep their permissions.

## New in 2.0.0

- **Desktop app.** The same plugin as an app for Windows, macOS (Apple silicon) and Linux. Download one file and run it; nothing else to install. On macOS it sets the Wine override inside your CrossOver or Whisky bottle for you. See the [desktop guide](https://github.com/TLin-Y/SteamAnyAspectRatioMods/blob/main/AnyAspectRatioDesktop/README.md).
- **New fixes:** ASTLIBRA Revision, Brotato, CODE VEIN, Detroit: Become Human, Devil May Cry 4 Special Edition, DmC Devil May Cry, DragonSword: Awakening, Onimusha: Way of the Sword and Resident Evil Requiem.
- **Updated:** Dynasty Warriors: Origins, Monster Hunter Rise, NINJA GAIDEN Sigma, Ninja Gaiden Sigma 2, NINJA GAIDEN 3: Razor's Edge, Palworld, Pentiment, Persona 4 Golden, Persona 5 Royal, Resident Evil 2/3/4/7/Village and Trials of Mana.
- **Removed:** the RESONANCE OF FATE/END OF ETERNITY ENHANCED REMASTER fix.
- **Game folders.** Games outside Steam can be added under **Settings → Game folders**: a game's folder, or a folder that holds several games.
- **Filter games by name** in the Games tab.
- **See each step.** While a fix is applied or removed, the game's card shows what it is doing.

## New in 1.9.0

- **New fixes:** Apollo Justice: Ace Attorney Trilogy, Daemon X Machina: Titanic Scion, Dead Cells, Devil May Cry 5, FINAL FANTASY RESONANCE, FINAL FANTASY X/X-2 HD Remaster, KINGDOM HEARTS -HD 1.5+2.5 ReMIX-, KINGDOM HEARTS III, Nioh: Complete Edition, PRAGMATA, Persona 4 Golden, Phoenix Wright: Ace Attorney Trilogy, Yakuza 0 and Yakuza Kiwami (Legacy).
- **Updated:** the DragonTweak fixes for the Yakuza, Like a Dragon and Judgment games, AI: THE SOMNIUM FILES, DAVE THE DIVER, Final Fantasy XIII, Master Detective Archives: RAIN CODE Plus, Ninja Gaiden Sigma 2, Ori and the Blind Forest, Pentiment, Persona 5 Royal, SANABI, Trials of Mana and Ys VIII: Lacrimosa of DANA.
- **Touch-friendly editing.** Settings values and INI lines now open in a dialog, so the on-screen keyboard no longer drops key presses, and the panel stays where you were after the dialog closes.
- **Tidier Settings.** The mod source, local mod folder and Reset to defaults moved under **More settings**. **Update current** shows a short summary and only lists mods that need attention.
- **Simpler offline setup.** The in-plugin offline pack download is gone. Download the offline pack from the release page and use **Mods → Import offline mods pack**.
- **Scans only when you ask.** Changing settings or updating the catalog no longer rescans your games; the Games tab tells you when a new scan would show changes.
- **Cleaner uninstall.** Uninstalling the plugin deletes its downloaded offline pack and caches. Your settings and the fixes installed in your games stay.
- **Under the hood.** A large clean-up of the plugin's backend and faster archive caching. Nothing changes in how you use it.

## New in 1.8.0

- **AI: THE SOMNIUM FILES fix.** Adds custom aspect-ratio support, with an option to preserve HUD proportions.
- **Safe original-file backup and restore.** Applying a fix can preserve catalogued game files beside their replacements; Remove restores the originals.
- **Large offline packs split into parts.** Download all parts together in the plugin, or keep them in one folder and select any part to import.

Tired of black bars, stretched UI, or cropped cameras on your Deck's 16:10 screen? **AnyAspectRatio** is a Decky Loader plugin that finds the games you own, installs the right aspect-ratio fix, and sets the Steam launch options for you. No file copying, no terminal.

## New in 1.7.0

- **Set your mod resolution.** Save a width and height in Settings to use for supported mod INIs when applying fixes. The default is 1280x800.
- **Update current mods.** Scan installed mods and update supported resolution fields using the saved dimensions. Review the confirmation before overwriting values; zero-valued defaults are kept.
- **Clearer game labels.** Games that require display stretching or manual installation are marked in the Games tab.
- **Catalog updates in Mods.** Update the catalog from the top of the Mods tab.
- **INI editing on restricted filesystems.** If preserving file permissions is denied, the plugin can still attempt to save the INI; permission fallback details are logged.

### Games added or updated since 1.6.0

- **New fixes:** Bloodstained: Ritual of the Night, DAVE THE DIVER, Guacamelee! 2, Guacamelee! Super Turbo Championship Edition, Rayman Legends, SANABI, SONIC X SHADOW GENERATIONS, and Ys VIII: Lacrimosa of DANA.
- **Updated:** Absolum now uses my fix; both Guacamelee! fixes were updated after their initial addition. Ori and the Blind Forest: Definitive Edition has an additional manual download. The Prince of Persia: The Lost Crown listing now warns of reported Steam Deck crashes.
- **Documentation:** Corrected the custom aspect-ratio instructions for Resident Evil 2 Remake and Warriors Orochi 3 Ultimate.

![Games tab](https://raw.githubusercontent.com/TLin-Y/SteamAnyAspectRatioMods/main/resources/games-tab.jpg?v=4556e8ed)

## What it does

- **One-tap Apply / Remove.** Pick a game, press Apply. Press Remove to undo it cleanly.
- **Launch options handled for you.** Fixes that need a Proton DLL override get the right Steam launch option automatically. If you decline or it fails, the files are still installed.
- **100+ games supported.** My own fixes (Dark Souls III, Resident Evil 2/3/4/7/Village, Monster Hunter Rise, Ori, Tales of Arise, Dynasty Warriors, Warriors Orochi, Final Fantasy XIII, Visions of Mana, Ninja Gaiden Sigma 2 and more) plus fixes by [Lyall](https://codeberg.org/Lyall), redistributed unchanged. Full list with versions and dates: [main README](https://github.com/TLin-Y/SteamAnyAspectRatioMods#game-mods).
- **Made for the Deck.** My own fixes default to **16:10 (1280x800)**, matching the Deck screen.
- **Finds your games everywhere.** Scans every Steam library, including the microSD card. If a game was moved and exists in two places, the bigger install wins.
- **Non-Steam games work too.** Added a GOG or DRM-free copy as a non-Steam shortcut? Point it directly at a unique catalogued executable. Wrapper scripts cannot be matched safely.
- **Edit settings in the plugin.** Change resolution, aspect ratio or FOV right from Game Mode. Changes save automatically.
- **Read the ReadMe in-game.** Each fix's instructions are one button away, and the screen shows which game folder it resolved.
- **Safe by design.**
  - Only the files listed for that mod are touched.
  - If a file differs from the mod's, it asks before replacing it.
  - When removing, it can keep your edited settings file.
- **Manual fixes section.** A few fixes can't be installed automatically. They are listed with a ReadMe button, so you can still see which of your games have one.
- **Always fresh.** The mod list refreshes when the plugin starts (unless Offline mode is on).
- **Full offline mode.** One switch in Settings locks the plugin so it never connects to the internet: no startup refresh, no downloads, no tracking. It stays on after a reboot. Great if you care about privacy.
- **Offline friendly.** Download or import the **Offline Pack** from the Mods tab to use its fixes without internet. You can also point the plugin at a folder of your own mod zips.

## Install (about 2 minutes)

You need a Steam Deck (or SteamOS) with [Decky Loader](https://decky.xyz).

1. Download **AnyAspectRatio-2.3.0.zip** from the Assets below and put it on your Deck (for example in `Downloads`).
2. In Game Mode open Decky (the `...` button), go to **Settings → General** and turn on **Developer mode**.
3. Go to **Settings → Developer → Install Plugin from ZIP**, pick the zip and confirm.
4. Open **AnyAspectRatio** in the Decky menu, go to the **Mods** tab, press **Import offline mods pack** and pick **AnyAspectRatio-Offline-Mods-2.3.0.zip** (also in the Assets, about 500 MB). If the pack has numbered parts, keep them together in one folder and select any part. Skip this step if your Deck is online.
5. Press **Scan for supported games**.

To update, install the newer zip the same way. To remove, uninstall it from the Decky plugin list.

On Windows, macOS or Linux, download **AnyAspectRatio-Desktop-2.3.0** for your system from the Assets instead and follow the [desktop guide](https://github.com/TLin-Y/SteamAnyAspectRatioMods/blob/main/AnyAspectRatioDesktop/README.md).

## Good to know

- **Full-stretch fixes** (Monster Hunter Rise, Resident Evil 2/3/4/7/Village, Warriors Orochi 3): set the game's in-game resolution to **1280x720** and display scaling to **Stretch**, otherwise the picture will not stretch to fill the screen.

- Resolution settings affect only catalogued fields in supported mods. Existing installations are not changed until you use **Update current** or apply a fix again.
- Third-party fixes haven't all been tested by me. If one misbehaves, press Remove and tell me which game.
- Existing installs without a recorded applied archive hash are not labeled **New** until a full Apply records their version.
- Some fixes are for specific game versions. If a game updates, a fix may need a new release.
- Anti-cheat or online games: use fixes at your own risk.

## Credits and support

Huge thanks to [Lyall](https://codeberg.org/Lyall) ([Patreon](https://www.patreon.com/Wintermance) | [Ko-fi](https://ko-fi.com/W7W01UAI9)), ThirteenAG (Ultimate ASI Loader), and all the mod authors who make this possible. See my [thanks to external mod authors](https://github.com/TLin-Y/SteamAnyAspectRatioMods/blob/main/external/THANKS.md).

If this helps you, you can support me on [Ko-fi](https://ko-fi.com/lin66961). Bug reports and game requests: open an issue on [GitHub](https://github.com/TLin-Y/SteamAnyAspectRatioMods/issues).
