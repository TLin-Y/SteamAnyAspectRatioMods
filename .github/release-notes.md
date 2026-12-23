[![Game mods](https://img.shields.io/badge/Game%20mods-226-2EA043?style=for-the-badge)](https://github.com/TLin-Y/SteamAnyAspectRatioMods#game-mods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961) [![Downloads (excl. mods)](https://img.shields.io/github/downloads/TLin-Y/SteamAnyAspectRatioMods/total?style=for-the-badge&label=Downloads%20%28excl.%20mods%29&color=0969DA)](https://github.com/TLin-Y/SteamAnyAspectRatioMods/releases)

### Play at full-screen at any aspect ratio (32:9/16:10/4:3/3:2...), one tap per game.
---------------------------------------------------------------------------
**AnyAspectRatio** finds the games you own, installs the right aspect-ratio fix, and sets the launch options for you.
On **SteamOS, Windows, macOS, Linux, iOS and Android (DroidDeck)**. No file copying, no terminal.

- This plugin only finds your games and copies the mod files into them. 
- An applied mod stays in the game folder and works without the plugin.
- New mods and mod updates arrive by themselves whenever you open the plugin.

## Install

- **Steam Deck / SteamOS / DroidDeck (Decky plugin):** [guide](https://github.com/TLin-Y/SteamAnyAspectRatioMods/blob/main/AnyAspectRatioDecky/README.md)
- **Windows / macOS / Linux (desktop app):** [guide](https://github.com/TLin-Y/SteamAnyAspectRatioMods/blob/main/AnyAspectRatioDesktop/README.md)
- **iOS: iPhone / iPad (Madeira, BCD, in LiveContainer):** [guide](https://github.com/TLin-Y/SteamAnyAspectRatioMods/blob/main/AnyAspectRatioIOS/README.md)

## What's new in v2.5.0

- **Native Linux and macOS games:** a mod can now also support a game's native Linux or macOS version, starting with Celeste. The Decky plugin and the desktop app install it and set (or show) the launch option. If the mod files are removed, the game still starts.
- **Always up to date:** opening the plugin (or its Games tab) fetches the newest mod list and rescans your games, with a progress bar. Scan and Update buttons are only needed by hand now, so they sit behind **Settings > More settings**.
- **Exclude games:** **Excluded games** above the game list picks the games the plugin leaves alone. Offline-only mods (Elden Ring, Dark Souls III, ACE COMBAT 8, Virtua Fighter 5) start excluded unless they are already applied.
- **Clearer list:** newest installed games first (or A-Z), the game filter looks like a search box, the credits say how many of each author's mods are applied, and two installs of the same game (for example in CrossOver and CrossOver Preview) are both listed with their folders. The INI editor sets settings apart from comments, and ReadMe images fit the panel.
- **macOS:** games in CrossOver, CrossOver Preview and NotProton need no Wine DLL override any more; the app only copies the mod files.
- **Linux desktop app:** about 30% smaller download, a new arm64 build, and Proton games get their DLL override in the game's own prefix, so there is no launch option to paste.
- **Fixes:** the update check no longer runs into GitHub's hourly limit; Apply all shows one game's dialog at a time; changing a mod while the game runs tells you to restart it; a second copy of a game (DRAGON BALL Z: KAKAROT's HD edition) installed later is filled by Apply; the removal prompt names every changed INI and the settings you changed in it.

### Games added since 2.4.1 (20)

Alice: Madness Returns, ANIMAL WELL, Celeste, Disco Elysium, Dragon's Dogma 2, GOD EATER 2 Rage Burst, GOD EATER 3, GOD EATER RESURRECTION, Hotline Miami, Hotline Miami 2: Wrong Number, Monster Hunter Wilds, Resident Evil 4 (2005), SIGNALIS, Sleeping Dogs: Definitive Edition, Spyro Reignited Trilogy, Tales of Eternia Remastered, Tales of Graces f Remastered, Tales of Symphonia, Toy Story 3 Complete Edition and Waltz and Jam.

### Games updated since 2.4.1 (15)

Apollo Justice: Ace Attorney Trilogy, Cuphead, Dark Souls III, DAVE THE DIVER, Hades, Injustice 2, METAL GEAR RISING: REVENGEANCE, Monster Hunter Rise, Monster Hunter: World, Onimusha: Way of the Sword, Persona 5 Royal, PRAGMATA, Resident Evil Requiem, Tales of Arise and Tales of Vesperia: Definitive Edition.

## What's new in v2.4.1

- **Fixed:** the Decky plugin 2.4.0 didn't start, so Scan did nothing. If you have 2.4.0, download `AnyAspectRatio-2.4.1.zip` and install it by hand.
- **Updated:** Devil May Cry HD Collection

## What's new in v2.4.0

- **31 languages:** 20 more in Steam's order
- **iOS app:** iPhone / iPad, for Steam games in Madeira or BCD inside LiveContainer.

### Games added since 2.3.0

1. ACE COMBAT 8: WINGS OF THEVE
2. Call of Juarez: Gunslinger
3. Cuphead
4. Denshattack!
5. Devil May Cry HD Collection
6. Injustice 2
7. Mortal Kombat 1
8. OCTOPATH TRAVELER
9. Phantom Blade Zero
10. Resident Evil 0
11. Resident Evil HD Remaster
12. Tales of Vesperia: Definitive Edition
13. TEKKEN 7
14. TEKKEN 8
15. Virtua Fighter 5 R.E.V.O. World Stage

### Games updated since 2.3.0

1. DAVE THE DIVER (Dec update: game changed the engine, reimplemented the mod)
2. DYNASTY WARRIORS 9
3. DYNASTY WARRIORS 9 Empires
4. FINAL FANTASY XV WINDOWS EDITION (ARM64 patch)
5. Hades (Now support both 64bit/32bit)
6. METAL GEAR RISING: REVENGEANCE (Few bug fixes)
7. Mortal Kombat 11 (Allow HUD stay in 16:9)
8. SAMURAI WARRIORS 4 DX (Few bug fixes)
9. THE KING OF FIGHTERS XV (stretched movie fixed)
10. Visions of Mana (cutscene letterbox removal)
11. WARRIORS OROCHI 3 Ultimate (added minimap defog feature)
12. Ys VIII: Lacrimosa of DANA (ARM64 patch)

## Support

If these fixes make your games better, you can [support the author on Ko-fi](https://ko-fi.com/lin66961).

Special thanks to everyone below for supporting these open-source fixes:

- Adrenadylan
- SanjiSasuke
- woasnoafloaf
- G3dE0nn

<img width="4800" height="3600" alt="demo" src="https://github.com/user-attachments/assets/79d7b129-e30a-42c7-af25-5faa9ee5e200" />
