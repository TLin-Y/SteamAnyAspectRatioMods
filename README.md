# SteamAnyAspectRatioMods

[![Game mods](https://img.shields.io/badge/Game%20mods-249-2EA043?style=for-the-badge)](#game-mods) [![Support on Ko-fi](https://img.shields.io/badge/Ko--fi-Support%20me-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/lin66961) [![Downloads (excl. mods)](https://img.shields.io/github/downloads/TLin-Y/SteamAnyAspectRatioMods/total?style=for-the-badge&label=Downloads%20%28excl.%20mods%29&color=0969DA)](https://github.com/TLin-Y/SteamAnyAspectRatioMods/releases)

Play your favorite games at the aspect ratio you want (32:9 / 21:9 / 16:10 / 4:3 / 3:2 etc.), on the platform you choose. This collection provides easy to use, cross platform aspect ratio fixes for Steam games in Proton/Wine/Linux/MacOS/SteamOS/Windows/iOS/Android.

[Jump to the full game mods list](#game-mods)

<sub>(Also from me: [SteamDeckAnyVibration](https://github.com/TLin-Y/SteamDeckAnyVibration), 50–90% stronger or weaker vibration control for SteamOS.)</sub>

---

New to mods? The [step-by-step guides](./docs/README.md) explain everything, no experience needed.

Find your games and apply the fixes automatically:

- **Windows / macOS / Linux:** [Desktop app](./AnyAspectRatioDesktop/README.md)
- **iPhone / iPad:** [iOS app](./AnyAspectRatioIOS/README.md) (for Madeira)
- **SteamOS / DroidDeck:** [Decky plugin](./AnyAspectRatioDecky/README.md)

**Blocked on Windows 11?** Try again with **Smart App Control** turned off. [Why?](./docs/windows-11-smart-app-control.md)

![The Games, Mods and Settings tabs of the AnyAspectRatio plugin](resources/plugin-overview.jpg)

## Support

If these fixes make your games better, you can [support the author on Ko-fi](https://ko-fi.com/lin66961).

Special thanks to everyone below for supporting these open-source fixes:

- Adrenadylan, SanjiSasuke, Mike, woasnoafloaf, G3dE0nn

## About this collection

This is a casual solo side project, and I'll be dropping updates whenever I get time.

Each fix is made and tested for the Steam version of one specific game. Other versions (Epic, GOG, Game Pass, ...) are untested and may not be supported. My goal is fully automated fixes: an ASI loader and an ASI mod that work as soon as you extract them, with no extra .exe tools or complex steps.

Huge thanks to [Cheat Engine](https://github.com/cheat-engine/cheat-engine/): about 90% of the games here were investigated with it. I use LLMs to track down values in memory dumps, analyse logs, and save time by scripting repeated tests and running them on several platforms in parallel. The main work of finding each fix, writing the code draft and testing it is done by me.

## Credits

This repository includes original fixes as well as work based on and distributed alongside projects by other authors. Individual game READMEs document game-specific sources, contributors, and notices.

Our thanks to the creators of the external mods are in [external/THANKS.md](./external/THANKS.md).

- **Lyall** — source code, patterns, and fixes reused or adapted in this repository, including [Sky1stChapterFix](https://codeberg.org/Lyall/Sky1stChapterFix), [NinjaGaidenMCFix](https://codeberg.org/Lyall/NinjaGaidenMCFix), and other [Lyall fixes](https://codeberg.org/Lyall). See the [compiler notes](./compiler/README.md) for the derived-source details and license. His fixes are mirrored here unchanged for the Decky plugin. Please support him too: [Patreon](https://www.patreon.com/Wintermance) | [Ko-fi](https://ko-fi.com/W7W01UAI9).
- **ThirteenAG** — [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader), included by some game mods to load ASI plugins.
- **Dark Byte (Eric Heijnen)** — [Cheat Engine](https://github.com/cheat-engine/cheat-engine/), the tool used to find the aspect-ratio and FOV values for about 90% of the games here.
- **Compiler dependencies** — [inipp](https://github.com/mcmtroffaes/inipp), [SafetyHook](https://github.com/cursey/safetyhook), [spdlog](https://github.com/gabime/spdlog), [Zydis](https://github.com/zyantific/zydis), and [Zycore](https://github.com/zyantific/zycore) (used by Zydis). The compiler setup pins specific upstream revisions.
- **TEODORMAX** — [FFXIII2UW](https://www.nexusmods.com/finalfantasyxiii2/mods/42) for Final Fantasy XIII-2 and [UltrawideFix](https://www.nexusmods.com/lightningreturnsfinalfantasy13/mods/35) for Lightning Returns.
- **Twig** — [Undertale Widescreen Fix](https://steamcommunity.com/sharedfiles/filedetails/?id=2953302517) and [PvZWidescreenSteam](https://github.com/Twig6943/PvZWidescreenSteam) for Plants vs. Zombies, based on [PvZWidescreen](https://github.com/HenryJk/PvZWidescreen) by **HenryJk**.
- **khazar321** — [khazar321](https://next.nexusmods.com/profile/khazar321) on Nexus Mods, co-author of the SIGNALIS fix since 1.1.0.
- **Mezigore** — [Yakuza Kiwami talk bars fix](https://github.com/Mezigore/yakuza-kiwami-talk-bars) (MIT), packaged with DragonTweak for Yakuza Kiwami.
- **SchuhBaum** — [SBCameraScroll](https://github.com/SchuhBaum/SBCameraScroll) (MIT): the scrolling camera and merged room pictures in the Rain World fix are built on it.
- **TechieW** — [EldenRingMods](https://github.com/techiew/EldenRingMods) (MIT), packaged as the [Elden Ring Ultrawide Fix](https://www.nexusmods.com/eldenring/mods/7870), for offline play.
- **p1xel8ted** — [UltrawideFixes](https://github.com/p1xel8ted/UltrawideFixes) for Hollow Knight and Hollow Knight: Silksong.
- **PhantomGamers** — [SUWSF](https://github.com/PhantomGamers/SUWSF), used by the Daemon X Machina patches.
- **Yuki** — [Daemon X Machina: Titanic Scion Widescreen Fix](https://yuki.pet/daemon-x-machina-titanic-scion-widescreen-fix/).
- **rebtd7** — [FF13Fix](https://github.com/rebtd7/FF13Fix), based on OneTweakNG by Nucleoprotein.
- **Nozomi Miyamori** — [NGS2 NM Plugin](https://github.com/nm004/ngs2-nm-plugin) for Ninja Gaiden Sigma 2.
- **Fiend Busa** — [Black Mod](https://www.nexusmods.com/ninjagaidenmastercollection/mods/37) for Ninja Gaiden Sigma 2.

## In action

Resident Evil 3 running on a handheld:

![Resident Evil 3 running on a handheld](resources/demo.jpg)

Monster Hunter Rise running at 48:9 on a triple-monitor setup:

![Monster Hunter Rise running at 48:9](resources/demo-48x9-mhrise.jpg)

## Development

My code standard and how to build another ASI fix: [development notes](./docs/development.md).

## License

The [MIT License](./LICENSE) applies only to original code and documentation authored by TLin-Y, unless a file or directory states otherwise. It does not grant rights to third-party code, game files, or other assets. The compiler's Lyall-derived files and the bundled Ultimate ASI Loader each retain their separate license and attribution.

## Game Mods


| Game | Author | Steam ID | Version | Released | Details |
|---|---|---|---|---|---|
| 1000xRESIST | TLin-Y | [1675830](https://store.steampowered.com/app/1675830) | [v1.1.1](./1000xRESIST/1000xRESIST-v1.1.1.zip) | 2026-12-30 | [README](./1000xRESIST/README.md) |
| Absolum | TLin-Y | [1904480](https://store.steampowered.com/app/1904480) | [v1.0.0](./Absolum/Absolum-v1.0.0.zip) | 2026-11-29 | [README](./Absolum/README.md) |
| Ace Combat 8: Wings of Theve (Offline) | TLin-Y | [2288340](https://store.steampowered.com/app/2288340) | [v1.0.0](./ACE%20COMBAT%208%20Wings%20of%20Theve/ACE-COMBAT-8-Wings-of-Theve-v1.0.0.zip) | 2026-12-08 | [README](./ACE%20COMBAT%208%20Wings%20of%20Theve/README.md) |
| Afterimage | TLin-Y | [1701520](https://store.steampowered.com/app/1701520) | [v1.0.0](./Afterimage/Afterimage-v1.0.0.zip) | 2026-12-30 | [README](./Afterimage/README.md) |
| AI: The Somnium Files | TLin-Y | [948740](https://store.steampowered.com/app/948740) | [v1.1.0](./AI%20The%20Somnium%20Files/AI-The-Somnium-Files-v1.1.0.zip) | 2026-12-31 | [README](./AI%20The%20Somnium%20Files/README.md) |
| AI: The Somnium Files - nirvanA Initiative | Lyall | [1449200](https://store.steampowered.com/app/1449200) | [v1.0.7](./external/Lyall/AISomniumFiles2Fix/AISomniumFiles2Fix_1.0.7.zip) | 2025-07-07 | [AISomniumFiles2Fix](https://codeberg.org/Lyall/AISomniumFiles2Fix) |
| Alabaster Dawn | TLin-Y | [3110760](https://store.steampowered.com/app/3110760) | [v1.1.0](./Alabaster%20Dawn/Alabaster-Dawn-v1.1.0.zip) | 2026-12-31 | [README](./Alabaster%20Dawn/README.md) |
| Alice: Madness Returns | TLin-Y | [19680](https://store.steampowered.com/app/19680) | [v1.0.1](./Alice%20Madness%20Returns/Alice-Madness-Returns-v1.0.1.zip) | 2026-12-31 | [README](./Alice%20Madness%20Returns/README.md) |
| Animal Well | TLin-Y | [813230](https://store.steampowered.com/app/813230) | [v1.0.4](./Animal%20Well/Animal-Well-v1.0.4.zip) | 2026-12-31 | [README](./Animal%20Well/README.md) |
| Apollo Justice: Ace Attorney Trilogy | TLin-Y | [2187220](https://store.steampowered.com/app/2187220) | [v1.1.0](./Apollo%20Justice%20Ace%20Attorney%20Trilogy/Apollo-Justice-Ace-Attorney-Trilogy-v1.1.0.zip) | 2026-12-31 | [README](./Apollo%20Justice%20Ace%20Attorney%20Trilogy/README.md) |
| Assassin’s Creed Shadows | Lyall | [3159330](https://store.steampowered.com/app/3159330) | [v0.0.8](./external/Lyall/ACShadowsFix/ACShadowsFix_0.0.8.zip) | 2026-06-17 | [ACShadowsFix](https://codeberg.org/Lyall/ACShadowsFix) |
| Astlibra Revision | TLin-Y | [1718570](https://store.steampowered.com/app/1718570) | [v1.0.1](./ASTLIBRA%20Revision/ASTLIBRA-Revision-v1.0.1.zip) | 2026-12-31 | [README](./ASTLIBRA%20Revision/README.md) |
| Atelier Yumia: The Alchemist of Memories & the Envisioned Land | Lyall | [3123410](https://store.steampowered.com/app/3123410) | [v0.0.6](./external/Lyall/AtelierYumiaFix/AtelierYumiaFix_0.0.6.zip) | 2025-05-31 | [AtelierYumiaFix](https://codeberg.org/Lyall/AtelierYumiaFix) |
| Bayonetta | TLin-Y | [460790](https://store.steampowered.com/app/460790) | [v1.3.0](./Bayonetta/Bayonetta-v1.3.0.zip) | 2027-01-01 | [README](./Bayonetta/README.md) |
| Beast of Reincarnation | Lyall | [2001760](https://store.steampowered.com/app/2001760) | [v0.0.6](./external/Lyall/BeastOfReincarnationFix/BeastOfReincarnationFix_0.0.6.zip) | 2026-08-26 | [BeastOfReincarnationFix](https://codeberg.org/Lyall/BeastOfReincarnationFix) |
| Binary Domain | Lyall | [203750](https://store.steampowered.com/app/203750) | [v0.0.2](./external/Lyall/BinaryDomainFix/BinaryDomainFix_0.0.2.zip) | 2026-07-30 | [BinaryDomainFix](https://codeberg.org/Lyall/BinaryDomainFix) |
| Black Myth: Wukong | Lyall | [2358720](https://store.steampowered.com/app/2358720) | [v0.8.5](./external/Lyall/WukongTweak/WukongTweak_0.8.5.zip) | 2025-06-04 | [WukongTweak](https://codeberg.org/Lyall/WukongTweak) |
| Bravely Default Flying Fairy HD Remaster | Lyall | [2833580](https://store.steampowered.com/app/2833580) | [v0.0.1](./external/Lyall/BDFFHDFix/BDFFHDFix_0.0.1.zip) | 2026-04-30 | [BDFFHDFix](https://codeberg.org/Lyall/BDFFHDFix) |
| Bravely Default II | Lyall | [1446650](https://store.steampowered.com/app/1446650) | [v0.0.4](./external/Lyall/BravelyDefault2Fix/BravelyDefault2Fix_0.0.4.zip) | 2025-06-21 | [BravelyDefault2Fix](https://codeberg.org/Lyall/BravelyDefault2Fix) |
| Brotato | TLin-Y | [1942280](https://store.steampowered.com/app/1942280) | [v1.0.0](./Brotato/Brotato-v1.0.0.zip) | 2026-11-16 | [README](./Brotato/README.md) |
| Call of Juarez: Gunslinger | TLin-Y | [204450](https://store.steampowered.com/app/204450) | [v1.0.0](./Call%20of%20Juarez%20Gunslinger/Call-of-Juarez-Gunslinger-v1.0.0.zip) | 2026-12-10 | [README](./Call%20of%20Juarez%20Gunslinger/README.md) |
| Castlevania Advance Collection | TLin-Y | [1552550](https://store.steampowered.com/app/1552550) | [v1.2.2](./Castlevania%20Advance%20Collection/Castlevania-Advance-Collection-v1.2.2.zip) | 2026-12-31 | [README](./Castlevania%20Advance%20Collection/README.md) |
| Castlevania: Belmont's Curse | TLin-Y | [4231820](https://store.steampowered.com/app/4231820) | [v1.0.1](./Castlevania%20Belmont%27s%20Curse/Castlevania-Belmonts-Curse-v1.0.1.zip) | 2026-12-31 | [README](./Castlevania%20Belmont%27s%20Curse/README.md) |
| Castlevania Dominus Collection | TLin-Y | [2369900](https://store.steampowered.com/app/2369900) | [v1.1.0](./Castlevania%20Dominus%20Collection/Castlevania-Dominus-Collection-v1.1.0.zip) | 2027-01-01 | [README](./Castlevania%20Dominus%20Collection/README.md) |
| Celeste | TLin-Y | [504230](https://store.steampowered.com/app/504230) | [v1.2.0](./Celeste/Celeste-v1.2.0.zip) | 2026-12-31 | [README](./Celeste/README.md) |
| Chained Echoes | TLin-Y | [1229240](https://store.steampowered.com/app/1229240) | [v1.0.1](./Chained%20Echoes/Chained-Echoes-v1.0.1.zip) | 2027-01-02 | [README](./Chained%20Echoes/README.md) |
| Clair Obscur: Expedition 33 | Lyall | [1903340](https://store.steampowered.com/app/1903340) | [v0.0.15](./external/Lyall/ClairObscurFix/ClairObscurFix_0.0.15.zip) | 2025-12-22 | [ClairObscurFix](https://codeberg.org/Lyall/ClairObscurFix) |
| Code Vein | TLin-Y | [678960](https://store.steampowered.com/app/678960) | [v1.0.0](./CODE%20VEIN/CODE-VEIN-v1.0.0.zip) | 2026-11-17 | [README](./CODE%20VEIN/README.md) |
| Crisis Core -Final Fantasy VII- Reunion | TLin-Y | [1608070](https://store.steampowered.com/app/1608070) | [v1.0.0](./Crisis%20Core%20Final%20Fantasy%20VII%20Reunion/Crisis-Core-Final-Fantasy-VII-Reunion-v1.0.0.zip) | 2026-11-21 | [README](./Crisis%20Core%20Final%20Fantasy%20VII%20Reunion/README.md) |
| Cuphead | TLin-Y | [268910](https://store.steampowered.com/app/268910) | [v1.1.0](./Cuphead/Cuphead-v1.1.0.zip) | 2026-12-31 | [README](./Cuphead/README.md) |
| Daemon X Machina: Titanic Scion | Yuki | [1342490](https://store.steampowered.com/app/1342490) | [patch.zip](./external/Yuki/Daemon%20X%20Machina%20Titanic%20Scion%20Widescreen%20Fix/patch.zip) | 2026-10-05 | [Widescreen Fix](https://yuki.pet/daemon-x-machina-titanic-scion-widescreen-fix/) |
| Dark Souls II: Scholar of the First Sin (Offline) | TLin-Y | [335300](https://store.steampowered.com/app/335300) | [v1.0.1](./Dark%20Souls%20II%20Scholar%20of%20the%20First%20Sin/Dark-Souls-II-Scholar-of-the-First-Sin-v1.0.1.zip) | 2026-12-31 | [README](./Dark%20Souls%20II%20Scholar%20of%20the%20First%20Sin/README.md) |
| Dark Souls III (Offline) | TLin-Y | [374320](https://store.steampowered.com/app/374320) | [v1.2.1](./Dark%20Souls%20III/Dark-Souls-III-v1.2.1.zip) | 2026-12-31 | [README](./Dark%20Souls%20III/README.md) |
| Dark Souls: Remastered (Offline) | TLin-Y | [570940](https://store.steampowered.com/app/570940) | [v2.0.1](./DARK%20SOULS%20REMASTERED%20FOV/Dark-Souls-Remastered-FOV-v2.0.1.zip) | 2026-12-31 | [README](./DARK%20SOULS%20REMASTERED%20FOV/README.md) |
| Dave the Diver | TLin-Y | [1868140](https://store.steampowered.com/app/1868140) | [v1.6.0](./DAVE%20THE%20DIVER/DAVE-THE-DIVER-v1.6.0.zip) | 2026-12-31 | [README](./DAVE%20THE%20DIVER/README.md) |
| Dead Cells | TLin-Y | [588650](https://store.steampowered.com/app/588650) | [v1.2.2](./Dead%20Cells/Dead-Cells-v1.2.2.zip) | 2026-12-31 | [README](./Dead%20Cells/README.md) |
| Dead or Alive 5 Last Round: Core Fighters | Lyall | [311730](https://store.steampowered.com/app/311730) | [v0.0.1](./external/Lyall/DOA5LRFix/DOA5LRFix_0.0.1.zip) | 2025-11-30 | [DOA5LRFix](https://codeberg.org/Lyall/DOA5LRFix) |
| Dead or Alive 6 | Lyall | [838380](https://store.steampowered.com/app/838380) | [v0.0.1](./external/Lyall/DOA6Fix/DOA6Fix_0.0.1.zip) | 2025-12-08 | [DOA6Fix](https://codeberg.org/Lyall/DOA6Fix) |
| Death Stranding 2: On the Beach | Lyall | [3280350](https://store.steampowered.com/app/3280350) | [v0.0.5](./external/Lyall/DeathStranding2Fix/DeathStranding2Fix_0.0.5.zip) | 2026-06-12 | [DeathStranding2Fix](https://codeberg.org/Lyall/DeathStranding2Fix) |
| Death Stranding Director's Cut | Lyall | [1850570](https://store.steampowered.com/app/1850570) | [v0.0.2](./external/Lyall/DeathStrandingDCFix/DeathStrandingDCFix_0.0.2.zip) | 2025-07-04 | [DeathStrandingDCFix](https://codeberg.org/Lyall/DeathStrandingDCFix) |
| Denshattack! | TLin-Y | [2524850](https://store.steampowered.com/app/2524850) | [v1.1.0](./Denshattack/Denshattack-v1.1.0.zip) | 2026-12-31 | [README](./Denshattack/README.md) |
| Deus Ex: Mankind Divided | Lyall | [337000](https://store.steampowered.com/app/337000) | [v0.0.4](./external/Lyall/DeusExMDFix/DeusExMDFix_0.0.4.zip) | 2025-06-02 | [DeusExMDFix](https://codeberg.org/Lyall/DeusExMDFix) |
| Devil May Cry 4 Special Edition | TLin-Y | [329050](https://store.steampowered.com/app/329050) | [v1.1.0](./Devil%20May%20Cry%204%20Special%20Edition/Devil-May-Cry-4-Special-Edition-v1.1.0.zip) | 2026-12-31 | [README](./Devil%20May%20Cry%204%20Special%20Edition/README.md) |
| Devil May Cry 5 | TLin-Y | [601150](https://store.steampowered.com/app/601150) | [v1.4.0](./Devil%20May%20Cry%205/Devil-May-Cry-5-v1.4.0.zip) | 2027-01-01 | [README](./Devil%20May%20Cry%205/README.md) |
| Devil May Cry HD Collection | TLin-Y | [631510](https://store.steampowered.com/app/631510) | [v1.0.2](./Devil%20May%20Cry%20HD%20Collection/Devil-May-Cry-HD-Collection-v1.0.2.zip) | 2026-12-31 | [README](./Devil%20May%20Cry%20HD%20Collection/README.md) |
| Disco Elysium | TLin-Y | [632470](https://store.steampowered.com/app/632470) | [v1.0.2](./Disco%20Elysium/Disco-Elysium-v1.0.2.zip) | 2026-12-31 | [README](./Disco%20Elysium/README.md) |
| DmC Devil May Cry | TLin-Y | [220440](https://store.steampowered.com/app/220440) | [v1.1.0](./DmC%20Devil%20May%20Cry/DmC-Devil-May-Cry-v1.1.0.zip) | 2026-12-31 | [README](./DmC%20Devil%20May%20Cry/README.md) |
| Dragon Age II | Lyall | [1238040](https://store.steampowered.com/app/1238040) | [v0.0.3](./external/Lyall/DAFix/DAFix_0.0.3.zip) | 2025-06-04 | [DAFix](https://codeberg.org/Lyall/DAFix) |
| Dragon Age: Origins | Lyall | [47810](https://store.steampowered.com/app/47810) | [v0.0.3](./external/Lyall/DAFix/DAFix_0.0.3.zip) | 2025-06-04 | [DAFix](https://codeberg.org/Lyall/DAFix) |
| Dragon Ball Xenoverse 2 | Lyall | [454650](https://store.steampowered.com/app/454650) | [v0.0.2](./external/Lyall/DBXV2Fix/DBXV2Fix_0.0.2.zip) | 2026-01-23 | [DBXV2Fix](https://codeberg.org/Lyall/DBXV2Fix) (manual install) |
| Dragon Ball Z: Kakarot | TLin-Y | [851850](https://store.steampowered.com/app/851850) | [v1.0.0](./DRAGON%20BALL%20Z%20KAKAROT/DRAGON-BALL-Z-KAKAROT-v1.0.0.zip) | 2026-12-05 | [README](./DRAGON%20BALL%20Z%20KAKAROT/README.md) |
| Dragon Quest III HD-2D Remake | Lyall | [2701660](https://store.steampowered.com/app/2701660) | [v0.0.4](./external/Lyall/DQ3Fix/DQ3Fix_0.0.4.zip) | 2025-06-04 | [DQ3Fix](https://codeberg.org/Lyall/DQ3Fix) |
| Dragon Quest Treasures | Lyall | [2021210](https://store.steampowered.com/app/2021210) | [v0.0.4](./external/Lyall/DQTreasuresFix/DQTreasuresFix_0.0.4.zip) | 2025-06-04 | [DQTreasuresFix](https://codeberg.org/Lyall/DQTreasuresFix) |
| Dragon Quest VII Reimagined | Lyall | [2499860](https://store.steampowered.com/app/2499860) | [v0.0.5](./external/Lyall/DQ7RFix/DQ7RFix_0.0.5.zip) | 2026-03-10 | [DQ7RFix](https://codeberg.org/Lyall/DQ7RFix) |
| Dragon Quest XI S: Echoes of an Elusive Age - Definitive Edition | Lyall | [1295510](https://store.steampowered.com/app/1295510) | [v0.9.3](./external/Lyall/DQXISFix/DQXISFix_0.9.3.zip) | 2026-01-18 | [DQXISFix](https://codeberg.org/Lyall/DQXISFix) |
| Dragon's Dogma 2 | TLin-Y | [2054970](https://store.steampowered.com/app/2054970) | [v1.1.0](./Dragons%20Dogma%202/Dragons-Dogma-2-v1.1.0.zip) | 2026-12-28 | [README](./Dragons%20Dogma%202/README.md) |
| Dragon's Dogma: Dark Arisen | Lyall | [367500](https://store.steampowered.com/app/367500) | [v0.9.1](./external/Lyall/DDDAFix/DDDAFix_0.9.1.zip) | 2025-06-21 | [DDDAFix](https://codeberg.org/Lyall/DDDAFix) |
| DragonSword: Awakening | TLin-Y | [4570720](https://store.steampowered.com/app/4570720) | [v1.1.0](./DragonSword%20Awakening/DragonSword-Awakening-v1.1.0.zip) | 2026-12-31 | [README](./DragonSword%20Awakening/README.md) |
| Dynasty Warriors 3: Complete Edition Remastered | TLin-Y | [3841510](https://store.steampowered.com/app/3841510) | [v1.3.0](./Dynasty%20Warriors%203%20Remastered/DW3RE-v1.3.0.zip) | 2026-12-31 | [README](./Dynasty%20Warriors%203%20Remastered/README.md) |
| Dynasty Warriors 6 | TLin-Y | Not on Steam (GOG) | [v1.1.0](./Dynasty%20Warriors%206/Dynasty-Warriors-6-v1.1.0.zip) | 2026-11-25 | [README](./Dynasty%20Warriors%206/README.md) |
| Dynasty Warriors 7: Xtreme Legends Definitive Edition | TLin-Y | [968790](https://store.steampowered.com/app/968790) | [v1.2.0](./DYNASTY%20WARRIORS%207%20Xtreme%20Legends%20Definitive%20Edition/Dynasty-Warriors-7-Xtreme-Legends-Definitive-Edition-v1.2.0.zip) | 2026-11-25 | [README](./DYNASTY%20WARRIORS%207%20Xtreme%20Legends%20Definitive%20Edition/README.md) |
| Dynasty Warriors 8 Empires | TLin-Y | [322520](https://store.steampowered.com/app/322520) | [v1.0.0](./Dynasty%20Warriors%208%20Empires/Dynasty-Warriors-8-Empires-v1.0.0.zip) | 2026-11-27 | [README](./Dynasty%20Warriors%208%20Empires/README.md) |
| Dynasty Warriors 8: Xtreme Legends Complete Edition | TLin-Y | [278080](https://store.steampowered.com/app/278080) | [v1.2.2](./DYNASTY%20WARRIORS%208%20Xtreme%20Legends%20Complete%20Edition/Dynasty-Warriors-8-Xtreme-Legends-Complete-Edition-v1.2.2.zip) | 2026-11-27 | [README](./DYNASTY%20WARRIORS%208%20Xtreme%20Legends%20Complete%20Edition/README.md) |
| Dynasty Warriors 9 | TLin-Y | [730310](https://store.steampowered.com/app/730310) | [v1.0.1](./DYNASTY%20WARRIORS%209/Dynasty-Warriors-9-v1.0.1.zip) | 2026-12-11 | [README](./DYNASTY%20WARRIORS%209/README.md) |
| Dynasty Warriors 9 Empires | TLin-Y | [1341200](https://store.steampowered.com/app/1341200) | [v1.0.1](./DYNASTY%20WARRIORS%209%20Empires/Dynasty-Warriors-9-Empires-v1.0.1.zip) | 2026-12-11 | [README](./DYNASTY%20WARRIORS%209%20Empires/README.md) |
| Dynasty Warriors: Origins | TLin-Y | [2384580](https://store.steampowered.com/app/2384580) | [v1.2.0](./Dynasty%20Warriors%20Origins/Dynasty-Warriors-Origins-v1.2.0.zip) | 2026-12-31 | [README](./Dynasty%20Warriors%20Origins/README.md) |
| Eiyuden Chronicle: Hundred Heroes | Lyall | [1658280](https://store.steampowered.com/app/1658280) | [v0.9.8](./external/Lyall/HundredHeroesFix/HundredHeroesFix_0.9.8.zip) | 2025-06-06 | [HundredHeroesFix](https://codeberg.org/Lyall/HundredHeroesFix) |
| Elden Ring (Offline) | TechieW | [1245620](https://store.steampowered.com/app/1245620) | [v1.0.1](./external/TechieW/ELDEN%20RING/Elden%20Ring%20Ultrawide%20Fix-7870-1-0-1-1746293446.zip) | 2025-05-03 | [README](./external/TechieW/ELDEN%20RING/README.md) |
| Emperor: Rise of the Middle Kingdom | TLin-Y | Not on Steam (GOG) | [v1.0.1](./Emperor%20Rise%20of%20the%20Middle%20Kingdom/Emperor-Rise-of-the-Middle-Kingdom-v1.0.1.zip) | 2026-12-31 | [README](./Emperor%20Rise%20of%20the%20Middle%20Kingdom/README.md) |
| Fatal Frame II: Crimson Butterfly Remake | Lyall | [3920610](https://store.steampowered.com/app/3920610) | [v0.0.2](./external/Lyall/FF2RFix/FF2RFix_0.0.2.zip) | 2026-03-13 | [FF2RFix](https://codeberg.org/Lyall/FF2RFix) |
| Fate/Samurai Remnant | Lyall | [1902690](https://store.steampowered.com/app/1902690) | [v0.0.2](./external/Lyall/FateSamuraiRemnantFix/FateSamuraiRemnantFix_0.0.2.zip) | 2025-06-01 | [FateSamuraiRemnantFix](https://codeberg.org/Lyall/FateSamuraiRemnantFix) |
| Final Fantasy Resonance | TLin-Y | [3259780](https://store.steampowered.com/app/3259780) | [v1.0.1](./FINAL%20FANTASY%20RESONANCE/FINAL-FANTASY-RESONANCE-v1.0.1.zip) | 2026-12-31 | [README](./FINAL%20FANTASY%20RESONANCE/README.md) |
| Final Fantasy VII Rebirth | Lyall | [2909400](https://store.steampowered.com/app/2909400) | [v0.0.13](./external/Lyall/FF7RebirthFix/FF7RebirthFix_0.0.13.zip) | 2026-06-04 | [FF7RebirthFix](https://codeberg.org/Lyall/FF7RebirthFix) |
| Final Fantasy VII Remake Intergrade | Lyall | [1462040](https://store.steampowered.com/app/1462040) | [v0.0.3](./external/Lyall/FF7RemakeFix/FF7RemakeFix_0.0.3.zip) | 2026-12-24 | [FF7RemakeFix](https://codeberg.org/Lyall/FF7RemakeFix) |
| Final Fantasy X/X-2 HD Remaster | Kamiccolo | [359870](https://store.steampowered.com/app/359870) | [Author's page (not hosted here)](https://community.pcgamingwiki.com/files/file/2432-final-fantasy-xx-2-hd-remaster-anima-edition/) | 2022-11-01 | [PCGamingWiki](https://community.pcgamingwiki.com/files/file/2432-final-fantasy-xx-2-hd-remaster-anima-edition/) |
| Final Fantasy XII The Zodiac Age | TLin-Y | [595520](https://store.steampowered.com/app/595520) | [v1.1.0](./Final%20Fantasy%20XII%20The%20Zodiac%20Age/Final-Fantasy-XII-The-Zodiac-Age-v1.1.0.zip) | 2026-12-31 | [README](./Final%20Fantasy%20XII%20The%20Zodiac%20Age/README.md) |
| Final Fantasy XIII | TLin-Y, rebtd7 | [292120](https://store.steampowered.com/app/292120) | [Combined package v2.0.1](./external/rebtd7/FF13Fix/FF13-ARFix-with-FF13Fix-v2.0.1.zip) | 2027-01-01 | [README](./Final%20Fantasy%20XIII/README.md) |
| Final Fantasy XIII-2 | TEODORMAX | [292140](https://store.steampowered.com/app/292140) | [v1.4.0](./external/TEODORMAX/FFXIII2UW/FFXIII2UW_1.4.0.zip) | 2026-07-17 | [FFXIII2UW](https://www.nexusmods.com/finalfantasyxiii2/mods/42) |
| Final Fantasy XV Windows Edition | TLin-Y | [637650](https://store.steampowered.com/app/637650) | [v1.0.2](./Final%20Fantasy%20XV/Final-Fantasy-XV-v1.0.2.zip) | 2026-12-11 | [README](./Final%20Fantasy%20XV/README.md) |
| Final Fantasy XVI | Lyall | [2515020](https://store.steampowered.com/app/2515020) | [v0.8.5](./external/Lyall/FFXVIFix/FFXVIFix_0.8.5.zip) | 2025-06-05 | [FFXVIFix](https://codeberg.org/Lyall/FFXVIFix) |
| God Eater 2 Rage Burst | TLin-Y | [438490](https://store.steampowered.com/app/438490) | [v1.0.1](./GOD%20EATER%202%20Rage%20Burst/GOD-EATER-2-Rage-Burst-v1.0.1.zip) | 2026-12-31 | [README](./GOD%20EATER%202%20Rage%20Burst/README.md) |
| God Eater 3 | TLin-Y | [899440](https://store.steampowered.com/app/899440) | [v1.0.0](./GOD%20EATER%203/GOD-EATER-3-v1.0.0.zip) | 2026-12-16 | [README](./GOD%20EATER%203/README.md) |
| God Eater Resurrection | TLin-Y | [460870](https://store.steampowered.com/app/460870) | [v1.0.1](./GOD%20EATER%20RESURRECTION/GOD-EATER-RESURRECTION-v1.0.1.zip) | 2026-12-31 | [README](./GOD%20EATER%20RESURRECTION/README.md) |
| God of War | TLin-Y | [1593500](https://store.steampowered.com/app/1593500) | [v1.0.0](./God%20of%20War/God-of-War-v1.0.0.zip) | 2026-11-28 | [README](./God%20of%20War/README.md) |
| God of War Ragnarok | TLin-Y | [2322010](https://store.steampowered.com/app/2322010) | [v1.0.0](./God%20of%20War%20Ragnarok/God-of-War-Ragnarok-v1.0.0.zip) | 2026-12-03 | [README](./God%20of%20War%20Ragnarok/README.md) |
| Granblue Fantasy: Relink | Lyall | [881020](https://store.steampowered.com/app/881020) | [v1.1.5](./external/Lyall/GBFRelinkFix/GBFRelinkFix_1.1.5.zip) | 2026-08-07 | [GBFRelinkFix](https://codeberg.org/Lyall/GBFRelinkFix) |
| Guacamelee! 2 | TLin-Y | [534550](https://store.steampowered.com/app/534550) | [v2.1.0](./Guacamelee%202/Guacamelee-2-v2.1.0.zip) | 2026-12-31 | [README](./Guacamelee%202/README.md) |
| Guacamelee! Super Turbo Championship Edition | TLin-Y | [275390](https://store.steampowered.com/app/275390) | [v2.1.0](./Guacamelee%20Super%20Turbo%20Championship%20Edition/Guacamelee-STCE-v2.1.0.zip) | 2026-12-31 | [README](./Guacamelee%20Super%20Turbo%20Championship%20Edition/README.md) |
| Hades | TLin-Y | [1145360](https://store.steampowered.com/app/1145360) | [v1.3.0](./Hades/Hades-v1.3.0.zip) | 2026-12-23 | [README](./Hades/README.md) |
| Hatsune Miku: Project Diva Mega Mix+ | Lyall | [1761390](https://store.steampowered.com/app/1761390) | [v0.0.1](./external/Lyall/MegaMixPlusFix/MegaMixPlusFix_0.0.1.zip) | 2025-06-01 | [MegaMixPlusFix](https://codeberg.org/Lyall/MegaMixPlusFix) |
| Hollow Knight | p1xel8ted | [367520](https://store.steampowered.com/app/367520) | [v0.1.2](./external/p1xel8ted/Hollow%20Knight%20Ultra-Wide/01.HollowKnight_v0.1.2_WindowsProton.zip) | 2026-03-08 | [UltrawideFixes](https://github.com/p1xel8ted/UltrawideFixes/releases/tag/HollowKnight) |
| Hollow Knight: Silksong | p1xel8ted | [1030300](https://store.steampowered.com/app/1030300) | [v0.1.8](./external/p1xel8ted/Silksong%20Ultra-Wide/01.%20Silksong%20Ultra-Wide%20-%20Windows-Wine-Proton-32-0-1-8-1773743500.zip) | 2026-03-17 | [Nexus Mods](https://www.nexusmods.com/hollowknightsilksong/mods/32) |
| Hotline Miami | TLin-Y | [219150](https://store.steampowered.com/app/219150) | [v1.2.0](./Hotline%20Miami/Hotline-Miami-v1.2.0.zip) | 2026-12-31 | [README](./Hotline%20Miami/README.md) |
| Hotline Miami 2: Wrong Number | TLin-Y | [274170](https://store.steampowered.com/app/274170) | [v1.2.0](./Hotline%20Miami%202/Hotline-Miami-2-v1.2.0.zip) | 2026-12-31 | [README](./Hotline%20Miami%202/README.md) |
| Indiana Jones and the Great Circle | Lyall | [2677660](https://store.steampowered.com/app/2677660) | [v0.0.8](./external/Lyall/GreatCircleFix/GreatCircleFix_0.0.8.zip) | 2025-06-01 | [GreatCircleFix](https://codeberg.org/Lyall/GreatCircleFix) |
| Injustice 2 | TLin-Y | [627270](https://store.steampowered.com/app/627270) | [v1.1.0](./Injustice%202/Injustice-2-v1.1.0.zip) | 2026-12-12 | [README](./Injustice%202/README.md) |
| Judgment | Lyall | [2058180](https://store.steampowered.com/app/2058180) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Kingdom Hearts -HD 1.5+2.5 ReMIX- | TLin-Y | [2552430](https://store.steampowered.com/app/2552430) | [v1.0.4](./Kingdom%20Hearts%20HD%201.5-2.5%20ReMIX/Kingdom-Hearts-HD-1.5-2.5-ReMIX-v1.0.4.zip) | 2026-12-31 | [README](./Kingdom%20Hearts%20HD%201.5-2.5%20ReMIX/README.md) |
| Kingdom Hearts HD 2.8 Final Chapter Prologue | TLin-Y | [2552440](https://store.steampowered.com/app/2552440) | [v1.1.0](./Kingdom%20Hearts%20HD%202.8%20Final%20Chapter%20Prologue/Kingdom-Hearts-HD-2.8-v1.1.0.zip) | 2026-12-31 | [README](./Kingdom%20Hearts%20HD%202.8%20Final%20Chapter%20Prologue/README.md) |
| Kingdom Hearts III | TLin-Y | [2552450](https://store.steampowered.com/app/2552450) | [v1.1.0](./Kingdom%20Hearts%20III/Kingdom-Hearts-III-v1.1.0.zip) | 2026-12-31 | [README](./Kingdom%20Hearts%20III/README.md) |
| LEGO Batman: Legacy of the Dark Knight | Lyall | [2215200](https://store.steampowered.com/app/2215200) | [v0.0.4](./external/Lyall/LEGOBatmanLotDKFix/LEGOBatmanLotDKFix_0.0.4.zip) | 2026-09-17 | [LEGOBatmanLotDKFix](https://codeberg.org/Lyall/LEGOBatmanLotDKFix) |
| Life is Strange 2 | TLin-Y | [532210](https://store.steampowered.com/app/532210) | [v1.0.1](./Life%20is%20Strange%202/Life-is-Strange-2-v1.0.1.zip) | 2026-12-29 | [README](./Life%20is%20Strange%202/README.md) |
| Life is Strange: Before the Storm Remastered | TLin-Y | [1265930](https://store.steampowered.com/app/1265930) | [v1.0.0](./Life%20is%20Strange%20Before%20the%20Storm%20Remastered/Life-is-Strange-Before-the-Storm-Remastered-v1.0.0.zip) | 2026-11-24 | [README](./Life%20is%20Strange%20Before%20the%20Storm%20Remastered/README.md) |
| Life is Strange: Double Exposure | TLin-Y | [1874000](https://store.steampowered.com/app/1874000) | [v1.0.0](./Life%20is%20Strange%20Double%20Exposure/Life-is-Strange-Double-Exposure-v1.0.0.zip) | 2026-12-28 | [README](./Life%20is%20Strange%20Double%20Exposure/README.md) |
| Life is Strange Remastered | TLin-Y | [1265920](https://store.steampowered.com/app/1265920) | [v1.0.2](./Life%20is%20Strange%20Remastered/Life-is-Strange-Remastered-v1.0.2.zip) | 2026-12-29 | [README](./Life%20is%20Strange%20Remastered/README.md) |
| Life is Strange: Reunion | TLin-Y | [2624870](https://store.steampowered.com/app/2624870) | [v1.0.1](./Life%20is%20Strange%20Reunion/Life-is-Strange-Reunion-v1.0.1.zip) | 2026-12-28 | [README](./Life%20is%20Strange%20Reunion/README.md) |
| Lightning Returns: Final Fantasy XIII | TEODORMAX | [345350](https://store.steampowered.com/app/345350) | [v1.0.0](./external/TEODORMAX/UltrawideFix-LRFF13/UltrawideFix-LRFF13_1.0.0.zip) | 2026-07-28 | [UltrawideFix](https://www.nexusmods.com/lightningreturnsfinalfantasy13/mods/35) |
| Like a Dragon Gaiden: The Man Who Erased His Name | Lyall | [2375550](https://store.steampowered.com/app/2375550) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Like a Dragon: Infinite Wealth | Lyall | [2072450](https://store.steampowered.com/app/2072450) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Like a Dragon: Pirate Yakuza in Hawaii | Lyall | [3061810](https://store.steampowered.com/app/3061810) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Lost Judgment | Lyall | [2058190](https://store.steampowered.com/app/2058190) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Mandragora: Whispers of the Witch Tree | Lyall | [1721060](https://store.steampowered.com/app/1721060) | [v0.0.2](./external/Lyall/MandragoraFix/MandragoraFix_0.0.2.zip) | 2025-05-29 | [MandragoraFix](https://codeberg.org/Lyall/MandragoraFix) |
| Mass Effect Legendary Edition | TLin-Y | [1328670](https://store.steampowered.com/app/1328670) | [v1.0.1](./Mass%20Effect%20Legendary%20Edition/Mass-Effect-Legendary-Edition-v1.0.1.zip) | 2026-12-31 | [README](./Mass%20Effect%20Legendary%20Edition/README.md) |
| Master Detective Archives: Rain Code Plus | Lyall | [2903950](https://store.steampowered.com/app/2903950) | [v0.0.1](./external/Lyall/MDARainCodePlusFix/MDARainCodePlusFix_0.0.1.zip) | 2025-06-01 | [MDARainCodePlusFix](https://codeberg.org/Lyall/MDARainCodePlusFix) |
| Metal Gear Rising: Revengeance | TLin-Y | [235460](https://store.steampowered.com/app/235460) | [v1.0.1](./Metal%20Gear%20Rising%20Revengeance/Metal-Gear-Rising-Revengeance-v1.0.1.zip) | 2026-12-31 | [README](./Metal%20Gear%20Rising%20Revengeance/README.md) |
| Metal Gear Solid 2: Sons of Liberty - Master Collection Version | TLin-Y | [2131640](https://store.steampowered.com/app/2131640) | [v1.1.0](./METAL%20GEAR%20SOLID%202/METAL-GEAR-SOLID-2-v1.1.0.zip) | 2026-12-31 | [README](./METAL%20GEAR%20SOLID%202/README.md) |
| Metal Gear Solid 3: Snake Eater - Master Collection Version | TLin-Y | [2131650](https://store.steampowered.com/app/2131650) | [v1.1.0](./METAL%20GEAR%20SOLID%203/METAL-GEAR-SOLID-3-v1.1.0.zip) | 2026-12-31 | [README](./METAL%20GEAR%20SOLID%203/README.md) |
| Metal Gear Solid 4: Guns of the Patriots - Master Collection Version | TLin-Y | [2492670](https://store.steampowered.com/app/2492670) | [v1.1.0](./METAL%20GEAR%20SOLID%204/METAL-GEAR-SOLID-4-v1.1.0.zip) | 2026-12-31 | [README](./METAL%20GEAR%20SOLID%204/README.md) |
| Metal Gear Solid - Master Collection Version | TLin-Y | [2131630](https://store.steampowered.com/app/2131630) | [v1.0.2](./METAL%20GEAR%20SOLID/METAL-GEAR-SOLID-v1.0.2.zip) | 2026-12-31 | [README](./METAL%20GEAR%20SOLID/README.md) |
| Metal Gear Solid: Peace Walker - Master Collection Version | TLin-Y | [2492660](https://store.steampowered.com/app/2492660) | [v1.1.0](./METAL%20GEAR%20SOLID%20Peace%20Walker/METAL-GEAR-SOLID-PEACE-WALKER-v1.1.0.zip) | 2027-01-01 | [README](./METAL%20GEAR%20SOLID%20Peace%20Walker/README.md) |
| Metal Gear Solid V: Ground Zeroes | Lyall | [311340](https://store.steampowered.com/app/311340) | [v0.0.3](./external/Lyall/MGSVFix/MGSVFix_0.0.3.zip) | 2026-06-11 | [MGSVFix](https://codeberg.org/Lyall/MGSVFix) |
| Metal Gear Solid V: The Phantom Pain | Lyall | [287700](https://store.steampowered.com/app/287700) | [v0.0.3](./external/Lyall/MGSVFix/MGSVFix_0.0.3.zip) | 2026-06-11 | [MGSVFix](https://codeberg.org/Lyall/MGSVFix) |
| Metal Gear Solid Δ: Snake Eater | Lyall | [2417610](https://store.steampowered.com/app/2417610) | [v0.0.6](./external/Lyall/MGSDeltaFix/MGSDeltaFix_0.0.6.zip) | 2025-11-01 | [MGSDeltaFix](https://codeberg.org/Lyall/MGSDeltaFix) |
| Metaphor: ReFantazio | Lyall | [2679460](https://store.steampowered.com/app/2679460) | [v0.8.5](./external/Lyall/MetaphorFix/MetaphorFix_0.8.5.zip) | 2025-06-04 | [MetaphorFix](https://codeberg.org/Lyall/MetaphorFix) |
| Mina the Hollower | TLin-Y | [1875580](https://store.steampowered.com/app/1875580) | [v1.2.0](./Mina%20the%20Hollower/Mina-the-Hollower-v1.2.0.zip) | 2026-12-31 | [README](./Mina%20the%20Hollower/README.md) |
| Monster Hunter Rise | TLin-Y | [1446780](https://store.steampowered.com/app/1446780) | [v1.5.0](./Monster%20Hunter%20Rise/Monster-Hunter-Rise-v1.5.0.zip) | 2027-01-01 | [README](./Monster%20Hunter%20Rise/README.md) |
| Monster Hunter Stories 3: Twisted Reflection | TLin-Y | [2852190](https://store.steampowered.com/app/2852190) | [v1.2.0](./Monster%20Hunter%20Stories%203/Monster-Hunter-Stories-3-v1.2.0.zip) | 2027-01-01 | [README](./Monster%20Hunter%20Stories%203/README.md) |
| Monster Hunter Wilds | TLin-Y | [2246340](https://store.steampowered.com/app/2246340) | [v1.1.0](./Monster%20Hunter%20Wilds/Monster-Hunter-Wilds-v1.1.0.zip) | 2026-12-31 | [README](./Monster%20Hunter%20Wilds/README.md) |
| Monster Hunter: World | TLin-Y | [582010](https://store.steampowered.com/app/582010) | [v1.2.0](./Monster%20Hunter%20World/Monster-Hunter-World-v1.2.0.zip) | 2026-12-14 | [README](./Monster%20Hunter%20World/README.md) |
| Mortal Kombat 1 | TLin-Y | [1971870](https://store.steampowered.com/app/1971870) | [v1.0.0](./Mortal%20Kombat%201/Mortal-Kombat-1-v1.0.0.zip) | 2026-12-07 | [README](./Mortal%20Kombat%201/README.md) |
| Mortal Kombat 11 | TLin-Y | [976310](https://store.steampowered.com/app/976310) | [v1.1.1](./Mortal%20Kombat%2011/Mortal-Kombat-11-v1.1.1.zip) | 2026-12-23 | [README](./Mortal%20Kombat%2011/README.md) |
| Naruto Shippuden: Ultimate Ninja Storm 4 | TLin-Y | [349040](https://store.steampowered.com/app/349040) | [v1.0.0](./NARUTO%20SHIPPUDEN%20Ultimate%20Ninja%20STORM%204/NARUTO-SHIPPUDEN-Ultimate-Ninja-STORM-4-v1.0.0.zip) | 2026-12-05 | [README](./NARUTO%20SHIPPUDEN%20Ultimate%20Ninja%20STORM%204/README.md) |
| Naruto X Boruto Ultimate Ninja Storm Connections | TLin-Y | [1020790](https://store.steampowered.com/app/1020790) | [v1.0.0](./NARUTO%20X%20BORUTO%20Ultimate%20Ninja%20STORM%20CONNECTIONS/NARUTO-X-BORUTO-Ultimate-Ninja-STORM-CONNECTIONS-v1.0.0.zip) | 2026-12-05 | [README](./NARUTO%20X%20BORUTO%20Ultimate%20Ninja%20STORM%20CONNECTIONS/README.md) |
| Neva | TLin-Y | [2420660](https://store.steampowered.com/app/2420660) | [v1.1.0](./Neva/Neva-v1.1.0.zip) | 2027-01-02 | [README](./Neva/README.md) |
| Ni no Kuni II: Revenant Kingdom | Lyall | [589360](https://store.steampowered.com/app/589360) | [v0.0.1](./external/Lyall/NiNoKuni2Fix/NiNoKuni2Fix_0.0.1.zip) | 2026-08-15 | [NiNoKuni2Fix](https://codeberg.org/Lyall/NiNoKuni2Fix) |
| Ni no Kuni Wrath of the White Witch Remastered | Lyall | [798460](https://store.steampowered.com/app/798460) | [v0.0.1](./external/Lyall/NiNoKuniFix/NiNoKuniFix_0.0.1.zip) | 2026-05-17 | [NiNoKuniFix](https://codeberg.org/Lyall/NiNoKuniFix) |
| NieR Replicant ver.1.22474487139... | Lyall | [1113560](https://store.steampowered.com/app/1113560) | [v0.0.1](./external/Lyall/NierReplicantFix/NierReplicantFix_0.0.1.zip) | 2026-05-26 | [NierReplicantFix](https://codeberg.org/Lyall/NierReplicantFix) |
| Ninja Gaiden 3: Razor's Edge | Lyall | [1369760](https://store.steampowered.com/app/1369760) | [v0.0.1](./external/Lyall/NinjaGaidenMCFix/NinjaGaidenMCFix_0.0.1.zip) | 2025-06-19 | [NinjaGaidenMCFix](https://codeberg.org/Lyall/NinjaGaidenMCFix) |
| Ninja Gaiden Sigma | Lyall | [1580780](https://store.steampowered.com/app/1580780) | [v0.0.1](./external/Lyall/NinjaGaidenMCFix/NinjaGaidenMCFix_0.0.1.zip) | 2025-06-19 | [NinjaGaidenMCFix](https://codeberg.org/Lyall/NinjaGaidenMCFix) |
| Ninja Gaiden Sigma 2 | TLin-Y, Lyall | [1580790](https://store.steampowered.com/app/1580790) | [Aspect Ratio Fix](./Ninja%20Gaiden%20Sigma%202/NG2%20Aspect%20Ratio) | 2027-01-01 | [README](./Ninja%20Gaiden%20Sigma%202/README.md) |
| Nioh 2 – The Complete Edition | Lyall | [1325200](https://store.steampowered.com/app/1325200) | [v0.0.3](./external/Lyall/Nioh2Fix/Nioh2Fix_0.0.3.zip) | 2026-02-23 | [Nioh2Fix](https://codeberg.org/Lyall/Nioh2Fix) |
| Nioh 3 | Lyall | [3681010](https://store.steampowered.com/app/3681010) | [v0.0.6](./external/Lyall/Nioh3Fix/Nioh3Fix_0.0.6.zip) | 2026-08-25 | [Nioh3Fix](https://codeberg.org/Lyall/Nioh3Fix) |
| Nioh: Complete Edition | TLin-Y | [485510](https://store.steampowered.com/app/485510) | [v1.2.0](./Nioh%20Complete%20Edition/Nioh-Complete-Edition-v1.2.0.zip) | 2027-01-01 | [README](./Nioh%20Complete%20Edition/README.md) |
| No Sleep For Kaname Date | Lyall | [2752180](https://store.steampowered.com/app/2752180) | [v0.0.1](./external/Lyall/NoSleepForKanameDateFix/NoSleepForKanameDateFix_0.0.1.zip) | 2026-06-12 | [NoSleepForKanameDateFix](https://codeberg.org/Lyall/NoSleepForKanameDateFix) |
| Noita | TLin-Y | [881100](https://store.steampowered.com/app/881100) | [v1.1.1](./Noita/Noita-v1.1.1.zip) | 2026-12-31 | [README](./Noita/README.md) |
| Octopath Traveler | TLin-Y | [921570](https://store.steampowered.com/app/921570) | [v1.1.0](./OCTOPATH%20TRAVELER/OCTOPATH-TRAVELER-v1.1.0.zip) | 2026-12-31 | [README](./OCTOPATH%20TRAVELER/README.md) |
| Octopath Traveler 0 | Lyall | [3014320](https://store.steampowered.com/app/3014320) | [v0.0.4](./external/Lyall/Octopath0Fix/Octopath0Fix_0.0.4.zip) | 2026-03-05 | [Octopath0Fix](https://codeberg.org/Lyall/Octopath0Fix) |
| Octopath Traveler II | Lyall | [1971650](https://store.steampowered.com/app/1971650) | [v0.9.0](./external/Lyall/Octopath2Fix/Octopath2Fix_0.9.0.zip) | 2025-06-08 | [Octopath2Fix](https://codeberg.org/Lyall/Octopath2Fix) |
| One Piece Pirate Warriors 3 | TLin-Y | [331600](https://store.steampowered.com/app/331600) | [v1.0.0](./ONE%20PIECE%20PIRATE%20WARRIORS%203/One-Piece-Pirate-Warriors-3-v1.0.0.zip) | 2026-11-26 | [README](./ONE%20PIECE%20PIRATE%20WARRIORS%203/README.md) |
| One Piece: Pirate Warriors 4 | Lyall | [1089090](https://store.steampowered.com/app/1089090) | [v0.0.4](./external/Lyall/OPPW4Fix/OPPW4Fix_0.0.4.zip) | 2025-06-05 | [OPPW4Fix](https://codeberg.org/Lyall/OPPW4Fix) |
| Onimusha: Way of the Sword | TLin-Y | [2638890](https://store.steampowered.com/app/2638890) | [v1.2.0](./Onimusha%20Way%20of%20the%20Sword/Onimusha-Way-of-the-Sword-v1.2.0.zip) | 2026-12-31 | [README](./Onimusha%20Way%20of%20the%20Sword/README.md) |
| Ori and the Blind Forest: Definitive Edition | TLin-Y | [387290](https://store.steampowered.com/app/387290) | [v1.1.2](./Ori%20and%20the%20Blind%20Forest%20Definitive%20Edition/Ori-and-the-Blind-Forest-Definitive-Edition-v1.1.2.zip) | 2026-12-31 | [README](./Ori%20and%20the%20Blind%20Forest%20Definitive%20Edition/README.md) |
| Ori and the Will of the Wisps | TLin-Y | [1057090](https://store.steampowered.com/app/1057090) | [v1.3.0](./Ori%20and%20the%20Will%20of%20the%20Wisps/Ori-and-the-Will-of-the-Wisps-v1.3.0.zip) | 2027-01-01 | [README](./Ori%20and%20the%20Will%20of%20the%20Wisps/README.md) |
| Palworld | TLin-Y | [1623730](https://store.steampowered.com/app/1623730) | [v1.2.0](./Palworld/Palworld-v1.2.0.zip) | 2027-01-01 | [README](./Palworld/README.md) |
| Pentiment | TLin-Y | [1205520](https://store.steampowered.com/app/1205520) | [v0.3.0](./Pentiment/Pentiment-v0.3.0.zip) | 2026-12-31 | [README](./Pentiment/README.md) |
| Persona 3 Reload | Lyall | [2161700](https://store.steampowered.com/app/2161700) | [v1.2.4](./external/Lyall/P3RFix/P3RFix_1.2.4.zip) | 2025-06-05 | [P3RFix](https://codeberg.org/Lyall/P3RFix) |
| Persona 4 Golden | TLin-Y | [1113000](https://store.steampowered.com/app/1113000) | [v1.4.0](./Persona%204%20Golden/Persona-4-Golden-v1.4.0.zip) | 2026-12-31 | [README](./Persona%204%20Golden/README.md) |
| Persona 5 Royal | TLin-Y | [1687950](https://store.steampowered.com/app/1687950) | [v2.5.0](./Persona%205%20Royal/Persona-5-Royal-v2.5.0.zip) | 2026-12-31 | [README](./Persona%205%20Royal/README.md) |
| Persona 5 Strikers | Lyall | [1382330](https://store.steampowered.com/app/1382330) | [v1.0.2](./external/Lyall/P5StrikersFix/P5StrikersFix_1.0.2.zip) | 2026-08-21 | [P5StrikersFix](https://codeberg.org/Lyall/P5StrikersFix) |
| Phantom Blade Zero | TLin-Y | [4115450](https://store.steampowered.com/app/4115450) | [v1.1.0](./Phantom%20Blade%20Zero/Phantom-Blade-Zero-v1.1.0.zip) | 2026-12-31 | [README](./Phantom%20Blade%20Zero/README.md) |
| Phoenix Wright: Ace Attorney Trilogy | TLin-Y | [787480](https://store.steampowered.com/app/787480) | [v1.1.0](./Phoenix%20Wright%20Ace%20Attorney%20Trilogy/Phoenix-Wright-Ace-Attorney-Trilogy-v1.1.0.zip) | 2026-12-31 | [README](./Phoenix%20Wright%20Ace%20Attorney%20Trilogy/README.md) |
| Plants vs. Zombies GOTY Edition | Twig, HenryJk | [3590](https://store.steampowered.com/app/3590) | [v1.0](./external/Twig/PvZWidescreenSteam/PvZWidescreenForSteam.zip) | 2024-03-16 | [README](./external/Twig/PvZWidescreenSteam/README.md) |
| Pragmata | TLin-Y | [3357650](https://store.steampowered.com/app/3357650) | [v1.2.0](./PRAGMATA/PRAGMATA-v1.2.0.zip) | 2026-12-31 | [README](./PRAGMATA/README.md) |
| Prince of Persia: The Lost Crown | Lyall | [2751000](https://store.steampowered.com/app/2751000) | [v0.8.6](./external/Lyall/PoPTLCFix/PoPTLCFix_0.8.6.zip) | 2025-06-06 | [PoPTLCFix](https://codeberg.org/Lyall/PoPTLCFix) |
| Raidou Remastered: The Mystery of the Soulless Army | Lyall | [2288350](https://store.steampowered.com/app/2288350) | [v0.0.4](./external/Lyall/RaidouFix/RaidouFix_0.0.4.zip) | 2025-06-25 | [RaidouFix](https://codeberg.org/Lyall/RaidouFix) |
| Rain World | TLin-Y | [312520](https://store.steampowered.com/app/312520) | [v1.0.1](./Rain%20World/Rain-World-v1.0.1.zip) | 2026-12-31 | [README](./Rain%20World/README.md) |
| Rayman Legends | TLin-Y | [242550](https://store.steampowered.com/app/242550) | [v2.1.0](./Rayman%20Legends/Rayman-Legends-v2.1.0.zip) | 2026-12-31 | [README](./Rayman%20Legends/README.md) |
| Rayman Legends Retold | TLin-Y | [4084710](https://store.steampowered.com/app/4084710) | [v1.0.1](./Rayman%20Legends%20Retold/Rayman-Legends-Retold-v1.0.1.zip) | 2026-12-04 | [README](./Rayman%20Legends%20Retold/README.md) |
| Resident Evil 0 | TLin-Y | [339340](https://store.steampowered.com/app/339340) | [v1.1.0](./Resident%20Evil%200/Resident-Evil-0-v1.1.0.zip) | 2026-12-31 | [README](./Resident%20Evil%200/README.md) |
| Resident Evil 2 Remake | TLin-Y | [883710](https://store.steampowered.com/app/883710) | [v1.7.0](./Resident%20Evil%202%20Remake/Resident-Evil-2-Remake-v1.7.0.zip) | 2027-01-01 | [README](./Resident%20Evil%202%20Remake/README.md) |
| Resident Evil 3 Remake | TLin-Y | [952060](https://store.steampowered.com/app/952060) | [v1.8.0](./Resident%20Evil%203%20Remake/Resident-Evil-3-Remake-v1.8.0.zip) | 2027-01-01 | [README](./Resident%20Evil%203%20Remake/README.md) |
| Resident Evil 4 (2005) | TLin-Y | [254700](https://store.steampowered.com/app/254700) | [v1.1.0](./Resident%20Evil%204%202005/Resident-Evil-4-2005-v1.1.0.zip) | 2026-12-31 | [README](./Resident%20Evil%204%202005/README.md) |
| Resident Evil 4 Remake | TLin-Y | [2050650](https://store.steampowered.com/app/2050650) | [v1.7.0](./Resident%20Evil%204%20Remake/Resident-Evil-4-Remake-v1.7.0.zip) | 2027-01-01 | [README](./Resident%20Evil%204%20Remake/README.md) |
| Resident Evil 5 | Lyall | [21690](https://store.steampowered.com/app/21690) | [v1.0.5](./external/Lyall/RE5Fix/RE5Fix_1.0.5.zip) | 2026-10-25 | [RE5Fix](https://codeberg.org/Lyall/RE5Fix) |
| Resident Evil 7 | TLin-Y | [418370](https://store.steampowered.com/app/418370) | [v1.6.0](./Resident%20Evil%207/Resident-Evil-7-v1.6.0.zip) | 2027-01-01 | [README](./Resident%20Evil%207/README.md) |
| Resident Evil HD Remaster | TLin-Y | [304240](https://store.steampowered.com/app/304240) | [v1.1.0](./Resident%20Evil%20HD%20Remaster/Resident-Evil-HD-Remaster-v1.1.0.zip) | 2026-12-31 | [README](./Resident%20Evil%20HD%20Remaster/README.md) |
| Resident Evil Requiem | TLin-Y | [3764200](https://store.steampowered.com/app/3764200) | [v1.4.0](./Resident%20Evil%20Requiem/Resident-Evil-Requiem-v1.4.0.zip) | 2027-01-01 | [README](./Resident%20Evil%20Requiem/README.md) |
| Resident Evil Village | TLin-Y | [1196590](https://store.steampowered.com/app/1196590) | [v1.6.0](./Resident%20Evil%20Village/Resident-Evil-Village-v1.6.0.zip) | 2027-01-01 | [README](./Resident%20Evil%20Village/README.md) |
| Rise of the Ronin | Lyall | [1340990](https://store.steampowered.com/app/1340990) | [v0.0.4](./external/Lyall/RiseOfTheRoninFix/RiseOfTheRoninFix_0.0.4.zip) | 2025-05-30 | [RiseOfTheRoninFix](https://codeberg.org/Lyall/RiseOfTheRoninFix) |
| Romancing SaGa 2: Revenge of the Seven | TLin-Y | [2455640](https://store.steampowered.com/app/2455640) | [v1.1.0](./Romancing%20SaGa%202%20Revenge%20of%20the%20Seven/Romancing-SaGa-2-Revenge-of-the-Seven-v1.1.0.zip) | 2026-12-31 | [README](./Romancing%20SaGa%202%20Revenge%20of%20the%20Seven/README.md) |
| Rune Factory: Guardians of Azuma | TLin-Y | [2864560](https://store.steampowered.com/app/2864560) | [v1.0.2](./Rune%20Factory%20Guardians%20of%20Azuma/Rune-Factory-Guardians-of-Azuma-v1.0.2.zip) | 2026-12-31 | [README](./Rune%20Factory%20Guardians%20of%20Azuma/README.md) |
| Samurai Warriors 4 DX | TLin-Y | [2719200](https://store.steampowered.com/app/2719200) | [v1.0.1](./SAMURAI%20WARRIORS%204%20DX/Samurai-Warriors-4-DX-v1.0.1.zip) | 2026-12-11 | [README](./SAMURAI%20WARRIORS%204%20DX/README.md) |
| Samurai Warriors 4-II | TLin-Y | [348470](https://store.steampowered.com/app/348470) | [v1.0.0](./SAMURAI%20WARRIORS%204-II/Samurai-Warriors-4-II-v1.0.0.zip) | 2026-11-26 | [README](./SAMURAI%20WARRIORS%204-II/README.md) |
| Samurai Warriors 5 | TLin-Y | [1591530](https://store.steampowered.com/app/1591530) | [v1.0.0](./SAMURAI%20WARRIORS%205/Samurai-Warriors-5-v1.0.0.zip) | 2026-11-27 | [README](./SAMURAI%20WARRIORS%205/README.md) |
| Samurai Warriors: Spirit of Sanada | TLin-Y | [595740](https://store.steampowered.com/app/595740) | [v1.2.1](./Samurai%20Warriors%20Spirit%20of%20Sanada/Samurai-Warriors-Spirit-of-Sanada-v1.2.1.zip) | 2026-11-25 | [README](./Samurai%20Warriors%20Spirit%20of%20Sanada/README.md) |
| Sanabi | TLin-Y | [1562700](https://store.steampowered.com/app/1562700) | [v1.2.0](./SANABI/SANABI-v1.2.0.zip) | 2026-11-28 | [README](./SANABI/README.md) |
| Scarlet Nexus | TLin-Y | [775500](https://store.steampowered.com/app/775500) | [v1.1.0](./SCARLET%20NEXUS/SCARLET-NEXUS-v1.1.0.zip) | 2026-12-31 | [README](./SCARLET%20NEXUS/README.md) |
| Sea of Stars | TLin-Y | [1244090](https://store.steampowered.com/app/1244090) | [v1.1.1](./Sea%20of%20Stars/Sea-of-Stars-v1.1.1.zip) | 2026-12-31 | [README](./Sea%20of%20Stars/README.md) |
| Sekiro: Shadows Die Twice - GOTY Edition | Lyall | [814380](https://store.steampowered.com/app/814380) | [v0.0.1](./external/Lyall/SekiroFix/SekiroFix_0.0.1.zip) | 2025-06-09 | [SekiroFix](https://codeberg.org/Lyall/SekiroFix) |
| Shadows of the Damned: Hella Remastered | Lyall | [2535440](https://store.steampowered.com/app/2535440) | [v0.0.3](./external/Lyall/SotDFix/SotDFix_0.0.3.zip) | 2025-06-04 | [SotDFix](https://codeberg.org/Lyall/SotDFix) |
| Shin Megami Tensei V: Vengeance | Lyall | [1875830](https://store.steampowered.com/app/1875830) | [v1.0.0](./external/Lyall/SMTVFix/SMTVFix_1.0.0.zip) | 2025-09-20 | [SMTVFix](https://codeberg.org/Lyall/SMTVFix) |
| Shinobi: Art of Vengeance | TLin-Y | [2361770](https://store.steampowered.com/app/2361770) | [v1.0.1](./SHINOBI%20Art%20of%20Vengeance/SHINOBI-Art-of-Vengeance-v1.0.1.zip) | 2026-12-31 | [README](./SHINOBI%20Art%20of%20Vengeance/README.md) |
| Shogun Showdown | TLin-Y | [2084000](https://store.steampowered.com/app/2084000) | [v1.1.0](./Shogun%20Showdown/Shogun-Showdown-v1.1.0.zip) | 2026-12-31 | [README](./Shogun%20Showdown/README.md) |
| Signalis | TLin-Y, khazar321 | [1262350](https://store.steampowered.com/app/1262350) | [v1.1.0](./SIGNALIS/SIGNALIS-v1.1.0.zip) | 2026-12-28 | [README](./SIGNALIS/README.md) |
| Silent Hill f | Lyall | [2947440](https://store.steampowered.com/app/2947440) | [v0.0.1](./external/Lyall/SHfFix/SHfFix_0.0.1.zip) | 2025-09-24 | [SHfFix](https://codeberg.org/Lyall/SHfFix) |
| Sleeping Dogs: Definitive Edition | TLin-Y | [307690](https://store.steampowered.com/app/307690) | [v1.0.2](./Sleeping%20Dogs%20Definitive%20Edition/Sleeping-Dogs-Definitive-Edition-v1.0.2.zip) | 2026-12-31 | [README](./Sleeping%20Dogs%20Definitive%20Edition/README.md) |
| Sonic Frontiers | TLin-Y | [1237320](https://store.steampowered.com/app/1237320) | [v1.0.0](./Sonic%20Frontiers/Sonic-Frontiers-v1.0.0.zip) | 2026-11-26 | [README](./Sonic%20Frontiers/README.md) |
| Sonic Racing: CrossWorlds | TLin-Y | [2486820](https://store.steampowered.com/app/2486820) | [v1.0.0](./Sonic%20Racing%20CrossWorlds/Sonic-Racing-CrossWorlds-v1.0.0.zip) | 2026-11-26 | [README](./Sonic%20Racing%20CrossWorlds/README.md) |
| Sonic X Shadow Generations | TLin-Y | [2513280](https://store.steampowered.com/app/2513280) | [v1.0.0](./SONIC%20X%20SHADOW%20GENERATIONS/SONIC-X-SHADOW-GENERATIONS-v1.0.0.zip) | 2026-11-08 | [README](./SONIC%20X%20SHADOW%20GENERATIONS/README.md) |
| Soul Hackers 2 | Lyall | [1777620](https://store.steampowered.com/app/1777620) | [vv0.0.5](./external/Lyall/SoulHackers2Fix/SoulHackers2Fix_v0.0.5.zip) | 2022-09-08 | [SoulHackers2Fix](https://codeberg.org/Lyall/SoulHackers2Fix) |
| Spyro Reignited Trilogy | TLin-Y | [996580](https://store.steampowered.com/app/996580) | [v1.0.0](./Spyro%20Reignited%20Trilogy/Spyro-Reignited-Trilogy-v1.0.0.zip) | 2026-12-13 | [README](./Spyro%20Reignited%20Trilogy/README.md) |
| Star Ocean - The Last Hope - 4K & Full HD Remaster | Lyall | [609150](https://store.steampowered.com/app/609150) | [v0.9.1](./external/Lyall/SO4Fix/SO4Fix_0.9.1.zip) | 2025-06-06 | [SO4Fix](https://codeberg.org/Lyall/SO4Fix) |
| Star Ocean The Second Story R | TLin-Y | [2238900](https://store.steampowered.com/app/2238900) | [v1.1.0](./STAR%20OCEAN%20THE%20SECOND%20STORY%20R/STAR-OCEAN-THE-SECOND-STORY-R-v1.1.0.zip) | 2026-12-31 | [README](./STAR%20OCEAN%20THE%20SECOND%20STORY%20R/README.md) |
| Stranger of Paradise Final Fantasy Origin | TLin-Y | [1358700](https://store.steampowered.com/app/1358700) | [v1.0.1](./Stranger%20of%20Paradise%20Final%20Fantasy%20Origin/Stranger-of-Paradise-Final-Fantasy-Origin-v1.0.1.zip) | 2026-12-31 | [README](./Stranger%20of%20Paradise%20Final%20Fantasy%20Origin/README.md) |
| Syberia: The World Before | Lyall | [1410640](https://store.steampowered.com/app/1410640) | [v1.0.3](./external/Lyall/SyberiaTWBFix/SyberiaTWBFix_1.0.3.zip) | 2025-06-21 | [SyberiaTWBFix](https://codeberg.org/Lyall/SyberiaTWBFix) |
| Tales of Arise | TLin-Y | [740130](https://store.steampowered.com/app/740130) | [v1.3.1](./Tales%20of%20Arise/Tales-of-Arise-v1.3.1.zip) | 2026-12-21 | [README](./Tales%20of%20Arise/README.md) |
| Tales of Berseria Remastered | Lyall | [2331020](https://store.steampowered.com/app/2331020) | [v0.0.1](./external/Lyall/ToBRFix/ToBRFix_0.0.1.zip) | 2026-03-29 | [ToBRFix](https://codeberg.org/Lyall/ToBRFix) |
| Tales of Eternia Remastered | TLin-Y | [3470960](https://store.steampowered.com/app/3470960) | [v1.1.1](./Tales%20of%20Eternia%20Remastered/Tales-of-Eternia-Remastered-v1.1.1.zip) | 2026-12-31 | [README](./Tales%20of%20Eternia%20Remastered/README.md) |
| Tales of Graces f Remastered | TLin-Y | [2530980](https://store.steampowered.com/app/2530980) | [v1.0.1](./Tales%20of%20Graces%20f%20Remastered/Tales-of-Graces-f-Remastered-v1.0.1.zip) | 2026-12-31 | [README](./Tales%20of%20Graces%20f%20Remastered/README.md) |
| Tales of Symphonia | TLin-Y | [372360](https://store.steampowered.com/app/372360) | [v1.0.2](./Tales%20of%20Symphonia/Tales-of-Symphonia-v1.0.2.zip) | 2026-12-31 | [README](./Tales%20of%20Symphonia/README.md) |
| Tales of Vesperia: Definitive Edition | TLin-Y | [738540](https://store.steampowered.com/app/738540) | [v1.4.0](./Tales%20of%20Vesperia%20Definitive%20Edition/Tales-of-Vesperia-Definitive-Edition-v1.4.0.zip) | 2026-12-31 | [README](./Tales%20of%20Vesperia%20Definitive%20Edition/README.md) |
| Tales of Xillia Remastered | Lyall | [2246670](https://store.steampowered.com/app/2246670) | [v0.0.1](./external/Lyall/TalesofXilliaFix/TalesofXilliaFix_0.0.1.zip) | 2025-11-18 | [TalesofXilliaFix](https://codeberg.org/Lyall/TalesofXilliaFix) |
| Tales of Zestiria | TLin-Y | [351970](https://store.steampowered.com/app/351970) | [v1.0.1](./Tales%20of%20Zestiria/Tales-of-Zestiria-v1.0.1.zip) | 2026-12-31 | [README](./Tales%20of%20Zestiria/README.md) |
| Tekken 7 | TLin-Y | [389730](https://store.steampowered.com/app/389730) | [v1.1.0](./TEKKEN%207/TEKKEN-7-v1.1.0.zip) | 2026-12-31 | [README](./TEKKEN%207/README.md) |
| Tekken 8 | TLin-Y | [1778820](https://store.steampowered.com/app/1778820) | [v1.1.0](./TEKKEN%208/TEKKEN-8-v1.1.0.zip) | 2026-12-31 | [README](./TEKKEN%208/README.md) |
| The Adventures of Elliot: The Millennium Tales | TLin-Y | [3483510](https://store.steampowered.com/app/3483510) | [v1.0.0](./The%20Adventures%20of%20Elliot%20The%20Millennium%20Tales/The-Adventures-of-Elliot-The-Millennium-Tales-v1.0.0.zip) | 2026-11-24 | [README](./The%20Adventures%20of%20Elliot%20The%20Millennium%20Tales/README.md) |
| The Hundred Line -Last Defense Academy- | Lyall | [3014080](https://store.steampowered.com/app/3014080) | [v0.0.1](./external/Lyall/HundredLineFix/HundredLineFix_0.0.1.zip) | 2025-05-29 | [HundredLineFix](https://codeberg.org/Lyall/HundredLineFix) |
| The King of Fighters XV | TLin-Y | [1498570](https://store.steampowered.com/app/1498570) | [v1.2.0](./THE%20KING%20OF%20FIGHTERS%20XV/THE-KING-OF-FIGHTERS-XV-v1.2.0.zip) | 2026-12-31 | [README](./THE%20KING%20OF%20FIGHTERS%20XV/README.md) |
| The Messenger | TLin-Y | [764790](https://store.steampowered.com/app/764790) | [v1.2.0](./The%20Messenger/The-Messenger-v1.2.0.zip) | 2026-12-31 | [README](./The%20Messenger/README.md) |
| To the Moon | TLin-Y | [206440](https://store.steampowered.com/app/206440) | [v1.1.0](./To%20the%20Moon/To-the-Moon-v1.1.0.zip) | 2026-12-31 | [README](./To%20the%20Moon/README.md) |
| Tom Clancy's Ghost Recon: Future Soldier | Lyall | [212630](https://store.steampowered.com/app/212630) | [v0.0.2](./external/Lyall/FutureSoldierFix/FutureSoldierFix_0.0.2.zip) | 2026-02-14 | [FutureSoldierFix](https://codeberg.org/Lyall/FutureSoldierFix) |
| Tormented Souls 2 | Lyall | [2464280](https://store.steampowered.com/app/2464280) | [v0.0.1](./external/Lyall/TormentedSouls2Fix/TormentedSouls2Fix_0.0.1.zip) | 2025-12-11 | [TormentedSouls2Fix](https://codeberg.org/Lyall/TormentedSouls2Fix) |
| Toy Story 3 Complete Edition | TLin-Y | [4049180](https://store.steampowered.com/app/4049180) | [v1.1.0](./Toy%20Story%203%20Complete%20Edition/Toy-Story-3-Complete-Edition-v1.1.0.zip) | 2026-12-31 | [README](./Toy%20Story%203%20Complete%20Edition/README.md) |
| Trails in the Sky 1st Chapter | Lyall | [3375780](https://store.steampowered.com/app/3375780) | [v0.0.2](./external/Lyall/Sky1stChapterFix/Sky1stChapterFix_0.0.2.zip) | 2025-10-20 | [Sky1stChapterFix](https://codeberg.org/Lyall/Sky1stChapterFix) |
| Trials of Mana | TLin-Y | [924980](https://store.steampowered.com/app/924980) | [v1.1.0](./Trials%20of%20Mana/Trials-of-Mana-v1.1.0.zip) | 2026-12-31 | [README](./Trials%20of%20Mana/README.md) |
| Undertale | Twig | [391540](https://store.steampowered.com/app/391540) | [Widescreen Fix](./external/Twig/Undertale/Undertale-Ultrawide-Fix.zip) | 2026-11-06 | [Steam Community](https://steamcommunity.com/sharedfiles/filedetails/?id=2953302517) |
| Venus Vacation Prism - Dead or Alive Xtreme | Lyall | [3155730](https://store.steampowered.com/app/3155730) | [v0.0.1](./external/Lyall/DOAXVVPrismFix/DOAXVVPrismFix_0.0.1.zip) | 2026-01-22 | [DOAXVVPrismFix](https://codeberg.org/Lyall/DOAXVVPrismFix) |
| Virtua Fighter 5 R.E.V.O. World Stage (Offline) | TLin-Y | [3112260](https://store.steampowered.com/app/3112260) | [v1.1.0](./Virtua%20Fighter%205%20R.E.V.O.%20World%20Stage/Virtua-Fighter-5-R.E.V.O.-World-Stage-v1.1.0.zip) | 2026-12-31 | [README](./Virtua%20Fighter%205%20R.E.V.O.%20World%20Stage/README.md) |
| Visions of Mana | TLin-Y | [2490990](https://store.steampowered.com/app/2490990) | [v1.2.0](./Visions%20of%20Mana/Visions-of-Mana-v1.2.0.zip) | 2026-12-31 | [README](./Visions%20of%20Mana/README.md) |
| Waltz and Jam | TLin-Y | [2686570](https://store.steampowered.com/app/2686570) | [v1.0.1](./Waltz%20and%20Jam/Waltz-and-Jam-v1.0.1.zip) | 2026-12-31 | [README](./Waltz%20and%20Jam/README.md) |
| Warriors Orochi 3 Ultimate | TLin-Y | [1879330](https://store.steampowered.com/app/1879330) | [v1.5.1](./Warriors%20Orochi%203%20Ultimate/Warriors-Orochi-3-Ultimate-v1.5.1.zip) | 2026-12-07 | [README](./Warriors%20Orochi%203%20Ultimate/README.md) |
| Warriors Orochi 4 Ultimate | TLin-Y | [831560](https://store.steampowered.com/app/831560) | [v1.5.0](./Warriors%20Orochi%204%20Ultimate/Warriors-Orochi-4-Ultimate-v1.5.0.zip) | 2027-01-01 | [README](./Warriors%20Orochi%204%20Ultimate/README.md) |
| Watch_Dogs | Lyall | [243470](https://store.steampowered.com/app/243470) | [v0.0.1](./external/Lyall/WatchDogsFix/WatchDogsFix_0.0.1.zip) | 2025-05-29 | [WatchDogsFix](https://codeberg.org/Lyall/WatchDogsFix) |
| Wild Hearts | Lyall | [1938010](https://store.steampowered.com/app/1938010) | [v0.0.1](./external/Lyall/WildHeartsFix/WildHeartsFix_0.0.1.zip) | 2026-02-28 | [WildHeartsFix](https://codeberg.org/Lyall/WildHeartsFix) (manual install) |
| Wo Long: Fallen Dynasty | Lyall | [1448440](https://store.steampowered.com/app/1448440) | [v0.0.2](./external/Lyall/WoLongFix/WoLongFix_0.0.2.zip) | 2025-07-18 | [WoLongFix](https://codeberg.org/Lyall/WoLongFix) |
| World of Final Fantasy | Lyall | [552700](https://store.steampowered.com/app/552700) | [v0.8.0](./external/Lyall/WOFFFix/WOFFFix_0.8.0.zip) | 2025-06-08 | [WOFFFix](https://codeberg.org/Lyall/WOFFFix) |
| Yakuza 0 | Lyall | [638970](https://store.steampowered.com/app/638970) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Yakuza 0 Director's Cut | Lyall | [2988580](https://store.steampowered.com/app/2988580) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Yakuza 3 Remastered | Lyall | [1088710](https://store.steampowered.com/app/1088710) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Yakuza 4 Remastered | Lyall | [1105500](https://store.steampowered.com/app/1105500) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Yakuza 5 Remastered | Lyall | [1105510](https://store.steampowered.com/app/1105510) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Yakuza 6: The Song of Life | Lyall | [1388590](https://store.steampowered.com/app/1388590) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Yakuza Kiwami | Lyall, Mezigore | [3717330](https://store.steampowered.com/app/3717330) | [v1.0](./external/Mezigore/YakuzaTalkBars/DragonTweak_0.0.6-with-YakuzaTalkBars-v1.0.zip) | 2026-12-30 | [README](./external/Mezigore/YakuzaTalkBars/README.md) |
| Yakuza Kiwami 2 | Lyall | [3717340](https://store.steampowered.com/app/3717340) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Yakuza Kiwami 2 (Legacy) | Lyall | [927380](https://store.steampowered.com/app/927380) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Yakuza Kiwami 3 & Dark Ties | Lyall | [3937550](https://store.steampowered.com/app/3937550) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Yakuza Kiwami (Legacy) | Lyall | [834530](https://store.steampowered.com/app/834530) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Yakuza: Like a Dragon | Lyall | [1235140](https://store.steampowered.com/app/1235140) | [v0.0.6](./external/Lyall/DragonTweak/DragonTweak_0.0.6.zip) | 2026-01-21 | [DragonTweak](https://codeberg.org/Lyall/DragonTweak) |
| Ys VIII: Lacrimosa of Dana | TLin-Y | [579180](https://store.steampowered.com/app/579180) | [v1.3.0](./Ys%20VIII%20Lacrimosa%20of%20DANA/Ys-VIII-Lacrimosa-of-DANA-v1.3.0.zip) | 2026-12-31 | [README](./Ys%20VIII%20Lacrimosa%20of%20DANA/README.md) |

Version links open the release archive (or the mod folder when it ships loose files).
