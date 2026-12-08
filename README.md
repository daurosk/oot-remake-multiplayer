<p align="center"><img src="docs/images/squadala-logo.jpg" alt="Squadala! logo: a Korok holding a propeller leaf, with a blue, a red, an orange and a green fairy" width="320"></p>

# Squadala!

Online and local co-op for the Ocarina of Time remake on PC: up to 16 players see each other in the world, share progress and fight the same enemies. (The repository keeps its name, `oot-remake-multiplayer`.)

**Discord:** https://discord.gg/GwtRKAqng5 for players, testers and contributors. Found a bug? Type `/bugreport` there and attach the zip from `scripts\collect-logs.cmd` ([how](docs/setup.md#reporting-a-problem)).

## Key features

- **Online co-op for up to 16 players**: Host and Join from the game's own Multiplayer tab, one invite code, or join by address; chat, name tags and the player list.
- **Randomizer**: OOTRR is built in; in co-op the host's seed is everyone's world ([randomizer.md](docs/randomizer.md)).
- **Playable NPCs**: with Snail's [OoT Character Select](https://github.com/snaildev99/OoT-Character-Select) (the kit offers to download it) you play as the game's other characters, and the other players see yours ([mods.md](docs/mods.md#character-select)).
- **Play as the enemies you beat** ([enemy-forms.md](docs/enemy-forms.md)).
- **One shared adventure**: key items, songs, dungeon switches, doors, chests and the host's save and time of day are shared; enemies, bosses and boss intros are fought together.
- **Down, not out**: at zero hearts you crawl until a teammate helps you up; difficulty follows the number of players.
- **Customize Link**: colours for the tunic and each piece of gear, seen by everyone; custom models as skins.
- **Proximity voice chat** (off until you turn it on), optional **PvP**, `/teleport` to a friend, and **Chinese** text.
- **Linux and Steam Deck** (experimental) and **emulator support** ([below](#emulator-support)).
- **Coming in 0.14.0**: split-screen local co-op on Longshot v4.

## Play the newest release

Get **[the newest release (v0.13.7, Latest)](https://github.com/daurosk/oot-remake-multiplayer/releases/latest)**, unzip it to a short folder such as `C:\Squadala` and double-click **Start Squadala.bat**. The first start asks for your game file (a `.nup`, dragged into the window) and builds the game from it: 10 to 45 minutes and about 60 GB free, once. Then choose **Host** or **Join** in the game's menu, **Multiplayer** tab (F1 in play). Full steps: **[docs/setup.md](docs/setup.md)**. Kit already installed: it offers the update on start, or run `Update.bat`.

What you need:

- Your own legally obtained copy of the game (game version 1.1.1, see [docs/game-builds.md](docs/game-builds.md)). This repository has no game files, keys or firmware and never will.
- 64-bit Windows (Linux and Steam Deck are experimental: [docs/setup-linux.md](docs/setup-linux.md)), 16 GB of RAM and a graphics card with mesh shaders (NVIDIA RTX 20 or newer, AMD RX 6000 or newer).
- Every player needs the same co-op build (a game or server of another protocol is refused at join) and their own copy of the game.

Releases run on [Longshot](https://git.magicbean.dev/MagicBeanDev/Longshot) v3.2.0 (Team MagicBean), a native PC version of the game that the kit builds on your PC from your own copy. What changed in each version: the [release notes](https://github.com/daurosk/oot-remake-multiplayer/releases).

## Emulator support

Co-op was first built into the Lichii emulator ([Fritchii](https://github.com/Frizti/Fritchii) by Frizti). The emulator build is **[v0.1.0-test10](https://github.com/daurosk/oot-remake-multiplayer/releases/tag/v0.1.0-test10)**, an early test release (2026-11-12) and the last one that ships the emulator; later releases are Longshot only. It needs the emulator's own setup: your game, keys and firmware, and `make-puppet-pack.cmd` run once; the host runs `Host.bat` and the others `Join.bat` with the invite code. Steps: [docs/setup-emulator.md](docs/setup-emulator.md). It is an early build with known bugs ([known issues in its release notes](https://github.com/daurosk/oot-remake-multiplayer/releases/tag/v0.1.0-test10)); newer features come in the Longshot releases, and it cannot join a Longshot game.

## More

- **Docs:** [docs/README.md](docs/README.md) lists every page and when to read it. Start with [setup](docs/setup.md), [playing online](docs/play-online.md), [playing on one network](docs/play-lan.md), [local co-op](docs/local-coop.md), [mods](docs/mods.md), [FAQ](docs/faq.md) and [known issues](docs/known-issues.md).
- **Plan and state:** [docs/plan.md](docs/plan.md) and [docs/hookshot.md](docs/hookshot.md).
- **Building:** CMake 3.24+ and a C++20 compiler (Visual Studio 2022 on Windows): `cmake -S . -B build`, `cmake --build build --config Release`, `ctest --test-dir build -C Release`. More: [docs/testing.md](docs/testing.md).
- **Contributing:** fork, branch, pull request; every pull request is reviewed. Read [CONTRIBUTING.md](CONTRIBUTING.md) first (AI coding agents: [AGENTS.md](AGENTS.md)). Questions: [Discussions](https://github.com/daurosk/oot-remake-multiplayer/discussions) or Discord.
- **Rules:** no game content (`tools/check_content.py` checks every push), our own code only (others' code is copied only where its licence allows, and credited), plain English.

## Credits

- [Fritchii](https://github.com/Frizti/Fritchii) by Frizti (GPL-3.0): the emulator co-op was first built into (retired since 0.11.12).
- [Longshot](https://git.magicbean.dev/MagicBeanDev/Longshot) by Team MagicBean and contributors (GPL-3.0), whose changes are being merged into [Hookshot](https://git.notrexed.dev/Hookshot/Hookshot) (NotRexed and contributors): the native PC build co-op also runs on ([docs/hookshot.md](docs/hookshot.md)).
- [OOTRR](https://github.com/ootrando/ootrr) by REALAZK (GPL-3.0-or-later): the randomizer the kit downloads and runs on the player's PC ([docs/mods.md](docs/mods.md#the-randomizer)).
- [OoT Character Select](https://github.com/snaildev99/OoT-Character-Select) by snaildev99 (Snail; its code MIT): play as the game's other characters. Character tab and Customize layout: Snail (snaildev99), OoT Character Select, used with his permission: without his mod the kit builds the − menu's Characters tab with Link and his Customize screen from his code on each player's PC (no game files shipped), and the page says where to get his mod for the other characters. Snail distributes it: at its first start the kit asks whether to get his NPC characters (Y downloads them, N or no key in 15 s skips; `Reinstall Character Select.bat` gets them later), then downloads it from his own release page onto your PC and switches it on in the Mods tab ([docs/mods.md](docs/mods.md#character-select)). The kit carries none of its files; The Legend of Zelda: Ocarina of Time and its characters belong to Nintendo.
- [Nucleus Co-op](https://github.com/SplitScreen-Me/splitscreenme-nucleus): the split-screen tool our handler (`tools/nucleus`) is for; not shipped with the kit.
- Other code and libraries we use, and their licences: [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).

Thanks to zizerak and Hot Onion for development tips (Hot Onion's tip, sharing each moving platform's clock with the server's time, is how the platforms are kept in step), and to everyone who play-tested.

## Contributors

People who contributed code:

- bmitch87 (Linux Longshot: GCC module build and clean-PC kit test, PR #221; IP address and Port rows for joining and hosting, PR #230).
- SrAjoloteuwu (bosses: Gohma's long intro is not her death, PR #210; no teleport to the other age's Link, PR #211; boss ready guard, PR #209).
- cirnoice9 (Chinese text for the Multiplayer tab, PR #224; the whole co-op interface in Chinese, PR #231; the chat's notices in Chinese and long notices that wrap, PRs #231 and #256; the Hookshot crash fix, PR #233; Gold Skulltula tokens taken once for everyone, PR #257; NVIDIA DLSS from an SDK already on the PC, PR #229).
- StarAppeal (Linux Longshot: the game's functions the co-op module finds by name, PR #228; NVIDIA DLSS and DLAA for the Longshot kits, `NVIDIA DLSS.bat` and `--dlss`, PR #235).
- TheProjectNavi (problem reports, PR #259; crossplay: each game names its build to the server, PR #260; solo or multiplayer saves, from PR #236; a guest back on the title asks for the host's save again, PR #278; lifts and platforms wait for a player riding them, PR #279; skin gear, PR #276; skin effects, PR #277).
- Waso2101 (custom character models as puppet skins, PR #254; co-author of skin effects, PR #277).
- DrHammer79 (study tools for mapping the game, PRs #265, #266 and #269; room names for Host and Join through a relay, PRs #267, #268 and #270; host approval for joiners, `/allow` and `/deny`, PR #273; the game's own UI system documented and the pack tool that adds parts and text to its layouts, PRs #271 and #272; the pause menu's Multiplayer tab and page, PRs #274, #275, #281, #284, #285, #286, #288 (games on this network, auto-rejoin) and #289 (stay through a stall); host approval for a late joiner, PR #290; mod API versions 2 and 3, PRs #282 and #283; the title menu, Join, Co-op Settings, same-network join and split-screen camera, PRs #291 to #306; every co-op screen in the game's own UI, Customize Link on System, player list sizes and the Original game switch, PR #308).
- snaildev99 (Character Select characters on the other players' puppets, with their Customize options, PR #299; the build half of Longshot #134 put onto v3.0.0 so mods' code patches are built into the game, our patch 0034; and OoT Character Select itself, which the kit offers to download; co-op's own Characters tab and the - menu's Multiplayer, Lobby and Mods screen are built with his page code, MIT, with his permission).
- Scrunt123 (a join refused for a different randomizer world explains the mismatch and offers to match the host's world, PR #343; Character Select and a randomizer seed together keep each other's saved values, characters and textures, PR #345; the endless black screen at loading zones fixed at its cause, the loading screen kept made, PR #348).

Every contributor whose pull request is merged is added here. GitHub's list: [contributors](https://github.com/daurosk/oot-remake-multiplayer/graphs/contributors).

## Licence

GPL-3.0, see [LICENSE](LICENSE). This keeps the project compatible with Lichii and Eden, which are GPL-3.0.

This is a fan project. It is not affiliated with or endorsed by Nintendo. The Legend of Zelda and Ocarina of Time are trademarks of Nintendo.
