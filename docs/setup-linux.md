# Squadala! on Linux and Steam Deck (Longshot)

The Linux kit is the same Squadala! co-op as the Windows kit, on [Longshot](https://git.magicbean.dev/MagicBeanDev/Longshot)'s
Linux build: the game is compiled on your PC from your own copy of it, with co-op built in. There is no emulator.

**Experimental:** it runs on Linux, and players host and join with it. Not yet checked on Linux
([#150](https://github.com/daurosk/oot-remake-multiplayer/issues/150)): the away/paused state, the Map page and HUD
refresh. Please report what happens: `/bugreport` on the [Squadala! Discord](https://discord.gg/GwtRKAqng5), with the
zip from `bash start-squadala.sh --logs`.

## What you need

- A 64-bit x86 PC with a Vulkan 1.3 graphics driver (Mesa or NVIDIA), or a Steam Deck.
- A Linux from 2022 or newer (glibc 2.35: Ubuntu 22.04, Debian 12, Fedora 36, Arch, SteamOS 3).
- Your own dump of the game as a `.nup` (program `0400486024DEC000`, update v131072). Each player needs their own.
- About 30 GB free for the first start (about 4 GB when Longshot on this PC has built your game already). The first
  build takes about 10 minutes, once, and needs the internet (the start says what it downloads and how big).
- `bash`, and `curl` or `wget`. To unzip: `unzip`, a file manager, or Ark on the Steam Deck.

## Steps

1. Download `Squadala-<version>-linux.zip` and unzip it to a folder of your own, such as `~/Squadala`. (Not the
   `squadala-builder-...` files on the same page: the kit downloads those itself, and started by hand one is plain
   Longshot, with no Multiplayer tab.)
2. Open a terminal in that folder and type `bash start-squadala.sh`. (Typing `bash` first works even when the unzip
   tool dropped the file's "executable" mark.)
3. The first time it looks for your game's `.nup` by itself (from 0.14.1: Downloads, Desktop, Documents, your home
   folder, beside the kit, your emulators' game folders, and SD cards and drives under /run/media, /media and /mnt, two
   folders deep, for about 10 seconds; only this game in the right version counts) and says `Found your game file: ...`.
   Two different copies: it lists them, Enter takes number 1. None found: it asks you to drag your `.nup` into the
   terminal and press Enter. Then it builds the game, once.
4. The game starts. **Host** or **Join** in the game's menu (the Multiplayer tab). Host gives you an invite code for
   your friends (it is also put on your clipboard); Join takes a room name or an address and the password.

After the first build, `bash start-squadala.sh` starts the game in seconds, and the kit adds a **Squadala** entry to
your applications menu. Each start checks for a new co-op version and offers it; every player needs the same one.

## Steam Deck

1. Switch to **Desktop Mode** (Steam button > Power > Switch to Desktop).
2. Unzip the kit (Dolphin, right-click > Extract) to `~/Squadala` (not on the SD card's root if it is formatted
   exFAT: the build needs a Linux file system; the Deck's own storage or an ext4 SD card).
3. Right-click the folder's empty space > **Open Terminal Here** (Konsole), type `bash start-squadala.sh`, give it your
   `.nup`, and let it build (plug the Deck in).
4. When the game has started once, close it. In Steam (still in Desktop Mode): **Games > Add a Non-Steam Game to My
   Library**, tick **Squadala**, **Add Selected Programs**.
5. Back in **Game Mode**, start Squadala from your library. The controls are the Deck's own (Steam Input gives the
   game a standard controller). **Steam + X** opens the on-screen keyboard for the chat box (T on a keyboard) and for
   typing an invite code in the Join page. Game Mode has no clipboard tool: the invite code is shown in the
   Multiplayer tab to read out or type.

**A Steam Deck kit on 0.15.1 needs one update from a terminal** (Desktop Mode: `bash start-squadala.sh`): Game
Mode does not install it.

Updates: the first start after a new version asks in the terminal (no answer in 60 s: yes); from 0.15.2 on, in Game Mode or from a
desktop shortcut there is no terminal, so the start updates by itself (`auto_update = no` in `data/coop-options.ini`
turns that off; a kit you took back to an older version stays on it). Each start writes what its update step did in one line (`update: checked|skipped|failed: why`) to
`data/logs/update-starts.txt`, and problem reports carry the newest three. A kit older than 0.11.3 (started with
`start-oot-coop.sh`) updates in two steps: to 0.11.3 first, then to the newest on the next start. From 0.11.4 the kit has
one start file, `start-squadala.sh`: the update moves your menu entry and Steam entry over to it (if Steam was open,
restart it once).

## NixOS

**Not yet tried on a real NixOS PC**: our checks run it on Ubuntu with Nix, without the game or a graphics card. Please
say how it went on the [Squadala! Discord](https://discord.gg/GwtRKAqng5).

The repository has a Nix flake that starts the kit inside a common Linux environment (the loader, the libraries and the
programs the kit's scripts and downloads expect). It does not replace the kit: it downloads and builds nothing of
Squadala or the game itself, and nothing of your game goes into `/nix/store`.

1. Do step 1 of [Steps](#steps): unzip the Linux zip to a folder of your own.
2. In that folder, instead of `bash start-squadala.sh`:

   ```
   nix --extra-experimental-features "nix-command flakes" run github:daurosk/oot-remake-multiplayer
   ```

   With flakes switched on in your system, `nix run github:daurosk/oot-remake-multiplayer` is enough. Options go after
   `--`: `nix run github:daurosk/oot-remake-multiplayer -- --logs`.
3. The rest is as on this page. Where it says `bash <file>`, run it inside the environment:
   `nix run github:daurosk/oot-remake-multiplayer#squadala-env -- bash Tools/revert.sh`.

- Local co-op: `nix run github:daurosk/oot-remake-multiplayer#local-coop`.
- From another folder: set `SQUADALA_KIT` to the kit's folder.
- The menu entries start through the flake too (a kit from 0.15.2 on; an older kit's entries start without it).
- No graphics driver found, or an error that names `GLIBC_`: your system may be newer than the flake's own nixpkgs. Add
  `--override-input nixpkgs nixpkgs` after `run`: it then uses your system's.
- To have a `squadala-env` command that stays: add the flake's `packages.x86_64-linux.squadala-env` to your system.

## With your Longshot 4

Every Linux kit from 0.15.0 on is a Longshot 4 kit (it has `scripts/squadala-builders.json`): it puts Squadala beside
your own Longshot 4. Kits up to 0.14.3 could still build an older game in the kit's `data/game` with Longshot 3's
builder; that build is gone (where this page still names `data/game`, it is that older kit's). **Your Longshot is only
read, never changed.**

- It looks for your Longshot (its launcher install first; from a terminal it can ask you for the folder). Longshot
  4.3.1, 4.3.0, 4.2.0, 4.1.0 and 4.0.0 are made into Squadala's program by a small download (0.15.2 is built on 4.3.1); with none, or
  another version, Squadala downloads its own copy of the program.
- Squadala lives in `~/.local/share/squadala` (or `$SQUADALA_HOME`; from 0.14.1 on another file system, such as an SD card, when your Longshot or the kit is there: then `squadala-data` beside it, named by `~/.local/share/squadala-home.txt`): the program and the co-op files in
  `longshot-<version>/`, its own profile and saves in `profile/`. It uses Longshot's build cache, so a game you already
  built there is mostly reused.
- Longshot 4's Insert menu has no Quit at the end of the Gameplay tab as the older game had: **Save**, **Restart** and
  **Quit** are in the **Exit** choice in the menu's top bar ([known-issues.md](known-issues.md#questions-players-ask)).
- Saves are copied once: from this kit's older game (`data/game`) when it has one, else from your Longshot profile.
  Both stay as they are.
- `--rebuild` repairs: the game is built again where needed and Longshot checks every file of the game folder (a damaged
  file is put back). The downloaded program is kept as long as it is whole.
- The **puppet pack** (how you see the other players' Link) is made from your game file before the build, into your Squadala
  profile's `mods/coop-puppet` (1 to 4 minutes; with the Character Select mod about 20 minutes the first time, its voices
  need `numpy`). It is made with Longshot's builder Python (its AppImage downloaded once, about 95 MB, and unpacked into
  Squadala's `python/`; it has the `zstandard` package the pack tool needs; Character Select's tool runs on it too), or
  with your python3 when it has `zstandard`. On NixOS that Python is started with your system's own loader; nothing to
  set up. It is made again when the pack tool or the Character Select characters change, or with
  `bash start-squadala.sh --pack`, which makes it and builds the game with it, without starting the game. It is also
  made again when a file in it is missing. Without the pack the title has no **Multiplayer** row (press **−** on the title,
  **View** on a Steam Deck, for the Multiplayer tab) and the other players show as their names without a Link. Each
  start switches it on if it is not on yet; if you switch it off in the Mods tab it stays off.
  `--game <your .nup>` names the game file. `--fsr4` does nothing there yet.
- **NVIDIA DLSS on Longshot 4** (from 0.14.3): Squadala's builder asks for NVIDIA's license before it builds with DLSS. A
  start from a terminal asks once when your own Longshot builds with DLSS, or when Squadala's profile has DLSS without the
  license (`y` builds with it, `n` without). A start without a terminal never stops on it: the game is built without
  DLSS and the start says so. `bash start-squadala.sh --dlss` from a terminal asks and builds it in; `--no-dlss` takes it out.
- **A new game file** (from 0.14.1): put a new `.nup` beside the one Squadala uses (or in the kit folder, or the folder
  the kit is in) and the next start from a terminal asks once: `Found another game file: <path> (<size>, <date>). Use
  it?` Type **y** and Enter to build from it from then on; Enter alone keeps yours, and that file is not asked about
  again. Only a newer file of this game in the right version is offered; a start without a terminal (Game Mode, the
  menu entry) never asks. `bash start-squadala.sh --choose-game` lists the `.nup` files found on this PC (or takes
  one you drag in) and builds from the one you choose; `--game <your .nup>` names one directly. Longshot's build
  cache knows a `.nup` by the file itself (its size and its table of contents' SHA-256), not its name or place, so nothing built from the old file is reused for a different one.
- To remove it: delete the kit folder, `~/.local/share/applications/oot-coop.desktop` and `~/.local/share/squadala`
  (keep `squadala/profile/saves` if you want your saves).

## Local co-op on one PC

2 to 4 players on this PC, a game window and a controller each: `bash start-squadala-local-coop.sh` or the menu entry
**Squadala Local Co-op** (Longshot 4 kits). It shows your last setup: Enter starts it, `c` changes it (players, layout,
a monitor per player, names and tunic colours, Save as); from the menu entry the same as kdialog or zenity dialogs.
In a game started alone, Multiplayer > Local co-op > Start the games opens the others, joined to it.
Steam Deck: Desktop Mode, and start Steam first so the controllers work. See
[local-coop.md](local-coop.md#on-linux-and-steam-deck).

## Voice chat

Proximity voice chat works as on Windows ([voice.md](voice.md)): turn it on in the game's co-op settings (Proximity
voice chat), open mic or push to talk (hold **V**; on a non-US keyboard, the key in V's place). It records through
SDL from the system's sound server (PipeWire, PulseAudio or ALSA), so the microphone must be one the system itself
can record from:

- Check it shows in your sound settings (KDE: System Settings > Audio; GNOME: Settings > Sound > Input) with its level
  moving when you speak, and is not muted. `wpctl status` (PipeWire) or `pactl list short sources` lists it too.
- Steam as a Flatpak: Squadala started from Steam runs inside Steam's sandbox, which needs the sound server's socket
  (on by default). If the log says `coop: voice: the microphone did not start`, give it back with
  `flatpak override --user --socket=pulseaudio com.valvesoftware.Steam` and start Steam again.
- On speakers, use headphones or push to talk: open mic would send the others' voices back as an echo.
- Steam Deck push to talk: in Game Mode, press the Steam button > **Controller settings** > **Edit layout** >
  **Back grips**, and set **L4** (or another back grip) to the keyboard key **V**. Hold it to talk (Voice mode: Push to
  talk). A pad button the game gets works too: `LICHII_COOP_VOICE_PAD=L3` in the kit's `coop-options.ini`
  ([voice.md](voice.md#for-players)).
- Local co-op on one PC: only game 1 has voice (one microphone; the others' voices heard once).

## If something goes wrong

The terminal says what happened and what to do. Common ones:

| It says | Do |
|---|---|
| "needs your game file ... from a terminal" | The game is not built yet: start it from a terminal once (Steam Deck: Desktop Mode, step 3). |
| "Longshot cannot build from these files" | The `.nup` is another version of the game: dump version 1.1.1 (update v131072). |
| "no Vulkan driver found" | Install your graphics driver's Vulkan part (Ubuntu: `sudo apt install libvulkan1 mesa-vulkan-drivers`). |
| "Squadala needs about N GB free", or "Longshot's build cache ... needs about N GB free" | Free space in the folder it names. For Squadala's own folder you can also set `SQUADALA_HOME` to a folder on another drive. |
| "too old (glibc ...)" | Your Linux is older than 2022: update it. |
| "Missing on this PC: curl" | Install it (`sudo apt install curl`, `sudo dnf install curl`, `sudo pacman -S curl`). |
| The download or build stopped | Start again: it goes on from where it stopped. |
| You want another game file, or Squadala off this PC | `bash Tools/choose-game-file.sh` lists the `.nup` files on this PC and builds from the one you pick. `bash Tools/uninstall-squadala.sh` removes Squadala's folder (`~/.local/share/squadala`, or where `SQUADALA_HOME` put it) and its menu entry; it asks first, Enter keeps your saves, and your own Longshot is not touched. Then delete the kit folder (and remove its non-Steam entry in Steam, if you added one). |
| The game looks like plain Longshot: no Multiplayer tab, no Host or Join | That game was not started by the kit. Start `start-squadala.sh` (or the **Squadala** entry in your menu or in Steam), not Longshot, its launcher or its Steam entry, and not a `squadala-builder-...` file (release pages up to 0.14.0 list them; from 0.14.1 they sit on a separate "not for players" release; the kit says so when it finds one in Downloads, Desktop, Documents or your home folder; delete it). Co-op lives only in `~/.local/share/squadala`. |
| The title shows only New Game (or Continue) and Options: no **Multiplayer** row | The puppet pack (it adds that row) was not made. Kits up to 0.14.0 made it with your python3, which on SteamOS and most Linux systems has no `zstandard` package, so it failed. Update to 0.14.1 or newer (it uses Longshot's builder Python), or install `zstandard` (`pip install --user zstandard`, or your distro's `python3-zstandard`) and run `bash start-squadala.sh --pack` from a terminal. Until then press **−** on the title (**View** on a Steam Deck) for the Multiplayer tab. |
| "This game had no co-op" or "Co-op did not load" | The kit checks each game's log after it closes. Send `bash start-squadala.sh --logs` with a problem report. |
| "The co-op game's files are not from one build" | A file of the built game is not the one Longshot put there (the message names it). Nothing was changed and the game is not started. `bash start-squadala.sh --rebuild` takes the wrong files out and builds the game again (5 to 60 minutes); saves and settings stay. A game without `.longshot_installed.json` (an older Longshot) is not checked. |

**After a crash**, the next start says in one line what the crash record shows and what to try (once for each crash, whether or not you send reports, in the terminal or, from the menu entry, wherever the start's output goes): a graphics driver reset ("device lost") points to the GPU driver and overlays, any other crash says "The game closed by itself last time; a report was made." Send `bash start-squadala.sh --logs` with a problem report if it happens again.

To report a problem to the Squadala team: **Squadala - Report a problem** in your applications menu, or `bash start-squadala.sh --report`. It asks what it is about and what happened, and sends that with the version and the last co-op lines of your last game's log, masked, only when you say so.

For a bug report with the whole logs: `bash start-squadala.sh --logs` (or the menu entry's right-click action **Make a full log zip**) writes `coop-logs-<time>.zip` beside it (passwords, codes,
addresses and your user name are masked). On the [Squadala! Discord](https://discord.gg/GwtRKAqng5) type `/bugreport`, say what happened and
attach that zip (never to a public issue). A PC with no `python3`, `zip` or `bsdtar` gets a `.tar.gz` instead: zip it first,
the bot takes a `.zip` only.

## Discord status

As on Windows ([setup.md, "Discord status"](setup.md#discord-status)): with Discord running (also the Flatpak or Snap one), it shows **Playing Squadala!**; to turn it off with a Longshot 4 kit, add the line `discord_status = 0` to `~/.local/share/squadala/longshot-<version>/squadala/coop.ini` (under `$SQUADALA_HOME` if you set it). With the older game, the game's Insert menu row **Discord status** turns it off, and the kit writes its lines into `data/game/longshot_options.ini`.

## NVIDIA DLSS

A normal build offers AMD FSR 3.1 and the game's own upscaler: Longshot has **NVIDIA DLSS** and **DLAA** only in a game built with NVIDIA's DLSS SDK, which is under NVIDIA's own license and never in the kit. With an NVIDIA RTX card, run `bash start-squadala.sh --dlss` from a terminal once: it asks whether you accept NVIDIA's license (**y**), downloads NVIDIA's files (0.13 kits: the SDK into `data/work/ngx-sdk`; Longshot 4 kits: Squadala's builder, [above](#with-your-longshot-4)) and builds the game again with them. Then in the game: **Graphics → Upscaler: NVIDIA DLSS**.

The kit remembers it (0.13 kits: `data/dlss.txt`; Longshot 4 kits: Squadala's profile), so the builds after an update keep DLSS; `--no-dlss` builds the game again without it. NVIDIA's Linux driver loads DLSS only from a folder whose whole path is plain ASCII: keep the kit in a folder such as `~/OoT-Coop`. A game built with DLSS holds NVIDIA's files (`data/game/ngx/`): never share it.

## AMD FSR 4

**Longshot 4 kits: `--fsr4` does nothing there yet; the rest of this section is for 0.13 kits.** Longshot has **AMD FSR 4** and **AMD FSR 4 Native AA** only in a game built with FSR 4 that has AMD's FSR 4 library beside it. `bash start-squadala.sh --fsr4` builds the game again with FSR 4 (the kit remembers it in `data/fsr4.txt`; `--no-fsr4` builds it again without). AMD publishes its FSR 4 runtime for Windows only, so on Linux the kit downloads nothing: put a Vulkan `amd_fidelityfx_upscaler_vk.so` in `data/game/` yourself. Then in the game: **Graphics → Upscaler: AMD FSR 4**; without that file the row says AMD's files were not found, and AMD FSR 3.1 stays in every build.

## Going back to an older version

`bash Tools/revert.sh` in the kit folder (`bash revert.sh` in a kit with the older flat folder, below) puts back the version the kit had before its last update. Every update keeps the version it replaces in `previous/` (the last two; only the kit's own files). Going back to a version with the flat folder puts the folder back the way that version had it.

- **Every player in a session needs the same version** (the versions do not talk to each other): tell your friends to go back too.
- Your saves, settings, `data/coop-options.ini` and the built game are kept, and so is the version you left: `bash scripts/update.sh` (in the tidy folder `bash "Squadala files/scripts/update.sh"`) goes forward again.
- The next start updates the game for that version (a few minutes when only co-op's patches differ; built again when it is on another Longshot).
- Starting the kit does not update straight back: it asks again only when a release newer than the one you left comes out.
- Any older release by its tag: `bash scripts/update.sh --version v0.11.0` (tidy folder: `bash "Squadala files/scripts/update.sh" --version v0.11.0`) (SHA-256 checked, as an update is).

## What is where

A newer kit has a tidy folder, like the Windows kit: four things at the top.

| Path | What |
|---|---|
| `start-squadala.sh` | The one file you start. |
| `collect-logs.sh` | Packs the logs into one zip to send with a problem report. |
| `Tools/` | `README.txt` (the short version of this page), `revert.sh` (above), `choose-game-file.sh` and `uninstall-squadala.sh` ("If something goes wrong"), Uninstall/Reinstall Character Select. |
| `Squadala files/` | Everything else: the kit's `scripts/`, `data/`, `VERSION.txt`, `MANIFEST.txt` and `previous/` (the paths below are inside it). |

An older kit (flat folder) has everything at the top: `start-squadala.sh`, `README.txt`, `revert.sh`, the Character Select scripts, `scripts/`, `data/`. Updating it to a tidy kit moves your files into `Squadala files/` for you (saves, settings, `data/coop-options.ini`, the built game, logs and any file of your own the kit did not put there stay yours; a file of your own at the top stays at the top). The menu entry follows. If an update or start stops half-way, the next start finishes the move. Unzipping a new kit over an old folder is fine too: the next start tidies it.

| Path (in `Squadala files/`, or at the top of an older kit) | What |
|---|---|
| `scripts/` | The kit's scripts (start, install, update, logs) and `squadala-builders.json` (Squadala's Longshot program: its delta from your Longshot 4, or the whole file). |
| `data/coop-options.ini` | Co-op's settings (the Multiplayer tab writes them). Updates keep your values. |
| `data/longshot/` | The co-op module (`hookshot_coop.so`), `PIN-v4` (the Longshot 4 release Squadala's program is made from) and `LINUX.txt` (the Longshot AppImage whose Python makes the puppet pack). |
| `~/.local/share/squadala/` | Not in the kit: Squadala's program, game, profile, saves and settings ([above](#with-your-longshot-4)). An older kit kept its game in `data/game/`. |
| `data/logs/` | The build log and the kit's own logs. |

To remove everything: `bash Tools/uninstall-squadala.sh` (Squadala's folder in your home and the menu entry; an older kit with its game in `data/game/`: only the menu entry), then delete the kit folder.

## How it works (for the curious)

`scripts/longshot-install.sh` finds your Longshot 4 (`scripts/longshot-find.sh`: the launcher's versions in
`~/.local/share/longshot`, a portable or standalone folder, and the build cache `launcher-instance.json` names, else
`~/.cache/longshot/longshot-builder`), makes Squadala's Longshot program from yours with the kit's delta (the kit's own
`zstd`, else your system's; SHA-256 checked) or downloads it whole, and runs it: `Longshot build --profile <Squadala's
profile> --game <your .nup>` on Longshot's build cache, then `play`. That program is Longshot 4 with co-op's patches
(`hookshot/patches-v4` in the co-op repo), built by our CI the way Longshot builds its releases. `hookshot_coop.so` sits in
`longshot-<version>/squadala/`, where the game loads it at its first frame (log line `coop: module loaded`). The co-op code is the same as
on Windows; only the clipboard (wl-copy / xclip / xsel) and the folder names differ.

Two or more games on one PC: while they run, each runs at 60 FPS at most (a higher cap comes back when you play
alone; `LICHII_COOP_LOCAL_PACE=off` in `coop-options.ini` keeps your own cap), as on Windows. Both logs then say
`coop: local pace: 2 games on this PC`. Games in separate sandboxes (each its own Flatpak, for example) do not see
each other and keep their own caps.
