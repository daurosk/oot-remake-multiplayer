# Setting up Squadala!

Squadala!, online co-op for the Ocarina of Time remake, on [Longshot](https://git.magicbean.dev/MagicBeanDev/Longshot) (Team MagicBean and contributors, GPL-3.0; its changes are being merged into [Hookshot](https://git.notrexed.dev/Hookshot/Hookshot) by NotRexed and contributors): a native PC version of the game that the kit builds on your PC from your own copy. There is no emulator: the game runs as a normal Windows program. This is an early test build (the newest is on the [releases page](https://github.com/daurosk/oot-remake-multiplayer/releases)); [known-issues.md](known-issues.md) lists what works and what does not yet.

The kit has one file to start: **`Start Squadala.bat`**. Everything else is done by it or in the game. (Two to four players on this one PC: **`Start Squadala Local Co-op.bat`** asks how many and starts a game for each, after the same checks; [play-lan.md](play-lan.md#two-to-four-players-on-one-pc). Only game 1 plays the music, every game its sound effects; `local_music = all` in `coop-options.ini` gives every game its music: [local-coop.md](local-coop.md#music-with-one-game-per-player).) (The older emulator kits, with `Host.bat` and `Join.bat`, have their own guide: [setup-emulator.md](setup-emulator.md). A player on an emulator kit cannot join a game hosted with this kit, nor the other way round: every player needs this kit, the same version.)

## Contents

- [What you need](#what-you-need)
- [Step by step](#step-by-step)
- [Updating](#updating)
- [Going back to an older version](#going-back-to-an-older-version)
- [The kit folder](#the-kit-folder)
- [If something goes wrong](#if-something-goes-wrong)
- [Built Longshot yourself?](#built-longshot-yourself)
- [The randomizer](#the-randomizer)
- [Customize Link](#customize-link)
- [Discord status](#discord-status)
- [In the game, saves, the emulator kit](#in-the-game-saves-the-emulator-kit)
- [NVIDIA DLSS](#nvidia-dlss)
- [AMD FSR 4](#amd-fsr-4)
- [Intel XeSS](#intel-xess)
- [Low frame rate](#low-frame-rate)
- [Check the download](#check-the-download)
- [Reporting a problem](#reporting-a-problem)

## What you need

- **Windows 10 or 11, 64-bit.** No administrator rights are needed.
- **A graphics card with Vulkan 1.3**, ideally with mesh shaders: NVIDIA GTX 16 or RTX 20 series or newer, or AMD RX 6000 series or newer. Older cards (for example GTX 10 series, RX 5000 series, RX 400 and 500 series) have no mesh shaders: Longshot starts on them through a slower path at its lowest settings, preparing the shaders takes much longer, and some have open problems ([known issues](known-issues.md#known-issues)). Intel cards are mostly untested. An integrated card shares the PC's memory and is not recommended.
- **16 GB of RAM** (the game uses about 10 GB; 8 GB of video memory is recommended). **Two to four players on this PC** (local co-op) need, for **each** game: about 4 GB of video memory (2 games: an 8 GB card) and about 10 GB of memory (RAM + page file). From 0.14.3 the local co-op start gives each game its share of the card and does not start the games when a share would be under 4 GB.
- **About 4 GB free** on your Windows drive for Squadala (the start checks this), plus about 26 GB for Longshot's build cache when Longshot has not built your game on this PC yet. **Expected size from 0.14.0:** about 3.5 GB in `%LOCALAPPDATA%\Squadala` (4.5 GB with Character Select) and under 0.1 GB of kit, besides your `.nup` and your own Longshot; a kit updated from 0.13 removes its 0.13 build (about 37 GB) once the new game is built. **0.13 kits needed about 60 GB** on the drive the kit is on, for the first build. The 0.13 kit builds Longshot on your PC with co-op built into its source; the 60 GB is the build's peak. Afterwards about 37 GB stay (measured on a built kit): the game in `hookshot\game` is 35 GB (24 GB of it your game's unpacked files, 7 GB its shader programs), and the build files in `hookshot\work`, `tools` and `downloads` are about 2 GB, kept so that updates take minutes.
- **Your own game as a `.nup` file** (or its `romfs` and `exefs` folders): program `0400486024DEC000`, update v131072, build `e0f3ccfa`. No keys or firmware are needed. Every player needs their own copy of the game.
- An internet connection for the first build (it downloads Longshot's build tools, about 400 MB) and to play.
- Still on Longshot 3.2.0? Use [Squadala 0.13.7](https://github.com/daurosk/oot-remake-multiplayer/releases/tag/v0.13.7); 0.14.x and newer need Longshot 4 (0.14.x is built on 4.1.0, 0.15.0 and 0.15.1 on 4.2.0, 0.15.2 on 4.3.1; any of 4.0.0, 4.1.0, 4.2.0, 4.3.0 and 4.3.1 is fine as your own).

<a id="play-on-hookshot-experimental"></a>

## Step by step

1. **Download** `Squadala-<version>-windows.zip` (up to v0.11.2 `oot-coop-<version>-windows.zip`; the `oot-coop-<version>.zip` beside it is the same file, for older kits' updaters) from the newest release on the [releases page](https://github.com/daurosk/oot-remake-multiplayer/releases).
2. **Unzip it.** Right-click the zip, choose **Extract All...**, and extract it to a short folder, for example `C:\OoT-Coop`. Not inside the zip, not in OneDrive (your Desktop and Documents are often in OneDrive), not under Program Files.
3. **Double-click `Squadala.exe`** (or `Start Squadala.bat`: the same start) in that folder. `Squadala.exe` opens the Squadala window (Ctrl+Tab goes through its pages, Esc goes back). **Play**: **Play** (Enter) runs `Start Squadala.bat`: solo, or with friends from the game's menu. Three cards open their own pages. **Host a game**: choose the game mode (Normal, Race, Heroes vs Villains, Trial of Courage), who can join (friends with your code, or anyone from the public list under a room name), the number of players and whether you approve each join, then **Host**: the game opens and hosts by itself, and the window shows your code with **Copy the code** as soon as the game has made it. Trial of Courage has its arena, kit and shrines there, and two starts: **Start alone**, or **Host with friends** (the game hosts and opens its Trial page; you press Start run when your friends are in). **Join a game**: paste your friend's code, room name or address (and the password, if there is one), then **Join**: the game opens and joins by itself. Beside it are the **Public games** that are open now, with their players and difficulty: **Join** on a row joins that one (a game that asks its host's password fills in the boxes for you), **Refresh** looks again. The code and the password go to the game over the clipboard only, never into a file. **Local co-op**: **Start local co-op** runs `Start Squadala Local Co-op.bat`, with the setup window or straight with 2, 3 or 4 players and the last setup. **Player** (also the card at the top right): your **Name**, **Tunic colour** and **Voice chat** (Off, Open mic, Push to talk). These are the game's own settings (Settings > You): a change in the window shows in the game at its next start and a change in the game shows in the window; while a game runs they are changed in the game only. The Host page's rows are the game's own Host page settings in the same way. Everything else (game rules, the relay, the rest of Link's look) stays in the game's menu, and nothing needs the window: Host and Join are in the game's menu as before. **Kit and help**: **Update now** and **Tools folder** open the files of the same names, **Report a problem** opens a small form for the Squadala team ([below](#reporting-a-problem)), **Make a full log zip** runs `collect-logs.cmd` and **Desktop shortcut** puts Squadala on your desktop. The window is sharp at every Windows scale (100% to 200%). From Squadala.exe the start's text window stays hidden (so nothing typed or clicked by mistake goes into it): the Squadala window shows its last line and closes by itself when the game opens, and the text window opens by itself when the start asks you something or stops with a message (**Show the start window** opens it any time). Play or `Start Squadala.bat`: A window opens and checks the kit first (see [If something goes wrong](#if-something-goes-wrong)).
4. **The first time, give it your game.** From 0.14.1 it first looks for your game's `.nup` file on this PC (Downloads, Desktop, Documents, your user folder, beside the kit, your emulators' game folders, Longshot's folders and the top two folders of every drive, for about 10 seconds; only a file that is this game in the right version counts) and says `Found your game file: ...`. Found more than once (two different copies): it lists them, Enter takes number 1. Not found: it asks you to drag your game's `.nup` file into the window and press Enter. It remembers the file; it never asks again (if your own Longshot 4 already has your game, it takes that one and does not ask). Then it builds the game: **about 10 minutes the first time** (about 3 when Longshot already built it on this PC). The window shows each stage; the PC stays usable. It also makes the puppet pack (the other players' Link and tunic colours) from your game, and puts a **Squadala** shortcut on your desktop. With the Character Select mod, the pack also makes each character's voice from your game's own clips: that takes longer the first time. The voices are kept (in `%LOCALAPPDATA%\Squadala\pack\voice-cache`; 0.13 kits: `hookshot\voice-cache`) and put back after an update, so later updates do not make them again; the folder can be deleted at any time, the voices are then made again once.
5. **The game starts.** **Host** and **Join** are in the game's menu, on the **Multiplayer** tab (with **Lobby** and **Mods** after it). To open it: in play press **F1**, or **−** and then **R** along the tabs (on a controller **−**, then R past Map); on the title screen press **−**. The D-pad or the arrow keys choose, A or Enter confirms, B or Esc goes back.
   - **Host:** one press. The Host screen's first row, **Code**, shows the invite code, already on your clipboard (A copies it again). Send the code in a DM (Discord, a text), never in a public channel; that is all most hosts need. Below it: **Paste answer code (or Ctrl+V)** when a friend's game shows an answer code, **Same network** for friends in the same house, **VPN** for friends on Radmin VPN, Hamachi, ZeroTier, Tailscale or WireGuard with you, and **Port** to choose a custom UDP port (1 to 65535; default 27510; changing it while hosting restarts hosting: friends join again with the new code).
   - **Join:** type your friend's room name or address into **Room or address**, then their **Password** (and **Port** for an address), then **Join**. A code or an address line on your clipboard pastes with Ctrl+V, or with A on **Room or address** on a controller.
   - **Co-op Settings:** your name, your colour, the number of players and port when you host (`Players when you host`, `Port when you host`), voice chat.
6. **Next time**, double-click `Start Squadala.bat` or the desktop shortcut: the game starts in seconds.

To check it works: in the game the other players show as Link with their name tags, and **T** opens the chat box. The game's log (from 0.14.0 `%LOCALAPPDATA%\Squadala\profile\squadala-run.log`; 0.13 kits: `longshot_log.txt` in the `logs` folder of the kit's `hookshot\game\`) says `coop: module loaded`, then `coop: connected`.

**A new game file.** From 0.14.1, put a new `.nup` beside the one Squadala uses (or in the kit folder, or the folder the kit is in) and the next start asks once: `Found another game file: <path> (<GB>, <date>). Use it?` Type **Y** and Enter to build from it from then on; Enter alone keeps the one you have, and that file is not asked about again. Only a file newer than yours, of this game in the right version, is offered (another game or version is named, not offered); a start with no one at the window never asks. To pick any other file at any time, run `Tools\Choose Game File.bat`: it lists the `.nup` files found on this PC (or take one you drag in) and builds the game from the one you choose. Longshot's build cache knows a `.nup` by the file itself (its size and its table of contents' SHA-256), not by its name or place, so nothing built from the old file is reused for a different one.

## Updating

Nothing to do: on every start the kit asks GitHub whether a new co-op version is out, and if so asks you once (`auto_update = yes` in `coop-options.ini` updates without asking, `no` never does). It downloads the new kit, checks it, keeps your settings, your game file and the built game, and puts the new co-op into the game in seconds. It builds the game again only when the update moves to a new Longshot (it says so: about 15 minutes). Every player needs the same version.

**A kit older than 0.11.3** (its start file is `Start OoT Co-op.bat`) updates in two steps by itself: first to 0.11.3, then, on the next start, to the newest version (its updater only knows the old download names, which releases from 0.11.4 on no longer have). To go straight to the newest version, download `Update.bat` from the newest release into your kit folder and double-click it. From 0.11.4 the kit has one start file, `Start Squadala.bat`: the update moves your desktop and Start menu shortcuts and your Steam entry over to it and removes `Start OoT Co-op.bat` (if Steam was open, restart it once).

`Update.bat` in the kit's `Tools` folder updates by hand (for example when the start said it could not reach GitHub). It is also attached to each release: dropped into an older emulator kit, it turns that kit into a Longshot kit. The emulator, `Host.bat`, `Join.bat` and the other old files go into a `backup-<version>\` folder; your emulator files (`emulator\user`: its saves, keys and settings) are not changed. From 0.14.0 the start then moves both whole into `Squadala files\` (`Squadala files\emulator\`, `Squadala files\backup-<version>\`); delete the emulator folder only when you no longer need those saves. **To keep playing on the emulator**, keep your emulator kit (the last emulator release is the early test release of 2026-11-12 on the [releases page](https://github.com/daurosk/oot-remake-multiplayer/releases)) as it is (do not put a newer `Update.bat` in it) and unzip the Longshot kit into a new folder.

**Where `Update.bat` goes.** Your kit folder is the folder with **Start Squadala.bat** in it (and the `Tools` and `Squadala files` folders). A kit from 0.14.0 on already has `Tools\Update.bat`: double-click that one, no download needed. The `Update.bat` attached to a release is for older kits: put it in the kit folder, beside **Start Squadala.bat** (or `Host.bat` in an emulator kit). Put somewhere else (the folder you unzipped the kit into, or your Downloads folder), it looks for your kit: in the folders inside that folder, then the kit Squadala started last. It updates the one kit it finds (it names it and asks first); with none or several it says so and changes nothing. If an update fails, the window says why, and its lines are saved for you to send: `Squadala files\hookshot\logs\start-log.txt` in the kit, or `Update-log.txt` beside an `Update.bat` that found no kit.

**Updating by hand** (when `Update.bat` cannot, for example: no answer from GitHub). Nothing of yours is lost:
1. Close Squadala: the game and its other windows.
2. Download `Squadala-<version>-windows.zip` (only that file) from the newest release on the [releases page](https://github.com/daurosk/oot-remake-multiplayer/releases).
3. Right-click the zip, **Extract All...**, and extract it to a **new** folder with a short path, such as `C:\Squadala-new` (not into your old kit folder).
4. Open the new folder (and the `Squadala-<version>` folder in it, if Windows made one) and double-click **Start Squadala.bat**. It finds your game, saves and settings by itself: from 0.14.0 they are in `%LOCALAPPDATA%\Squadala`, not in the kit folder (a 0.13 kit: the new kit uses its game; keep the old kit folder until the new one works).
5. Only if you changed `coop-options.ini`: copy it from your old kit (its `Squadala files` folder; a 0.13 kit: the kit folder itself) into the new `Squadala files` folder.
6. Play from the new folder from now on (your desktop shortcut follows it at its first start). Delete the old kit folder once the new one works and has your saves; an emulator kit (`Host.bat`, `Join.bat`): keep its `emulator\user` folder, your emulator saves.

### From 0.14.0: Squadala on your Longshot 4

From 0.14.0 Squadala sits beside your own Longshot 4 in its own folder, `%LOCALAPPDATA%\Squadala` (its program in `longshot-<version>\`, such as `longshot-4.3.1\` from 0.15.2, the co-op files in `longshot-<version>\squadala\`, its own profile with your saves in `profile\`). Your Longshot, its launcher and its saves are never changed.

**Which drive (from 0.14.1):** Squadala's folder goes on the same drive as Longshot's build cache (the drive of your own Longshot), or, with no Longshot, the drive of the Squadala folder: then the game's files are linked from that cache instead of copied (about 26 GB). When that drive is not the one `%LOCALAPPDATA%` is on, the folder is `Squadala-data` next to your Longshot folder (or next to the Squadala folder, or at the top of that drive), and `%LOCALAPPDATA%\Squadala-home.txt` names it. An install from 0.14.0 on C: is moved there once at the next start: your saves, settings and mods go with it, the old game files on C: are removed, and `%LOCALAPPDATA%\Squadala` keeps only a spare copy of your saves, settings and mods (its `MOVED.txt` says so; delete it once the game runs). Before anything big is written the start checks the free space and says which drive needs how much. `SQUADALA_HOME` (below) still wins. Linux: the same, by file system, with `~/.local/share/squadala-home.txt`.

**Choose another folder:** set the user environment variable `SQUADALA_HOME` to the full path of the folder you want (Windows: Start, "Edit environment variables for your account", New, then close and open the kit again; Linux: `$SQUADALA_HOME`, see [setup-linux.md](setup-linux.md)). Squadala then puts its program, game and profile (your saves) there instead of `%LOCALAPPDATA%\Squadala`. Set it before the first start (from 0.14.1 the start already puts it on your Longshot's drive, see "Which drive" above). To move an existing install: close the game, move the whole `%LOCALAPPDATA%\Squadala` folder to the new place, then set the variable. Longshot's own build cache stays in `%LOCALAPPDATA%\Longshot`, and the kit's `logs` and the Windows shortcut are not moved. Not yet a menu choice and not tested by us for moved installs.

- **Updates** work as above. Most updates change only the co-op files: the next start says "Updating Squadala (... -> ...): co-op files only, seconds" and the game opens. An update with a new Squadala program says so and builds only the changed parts of the game (about 3 minutes); the program the game was last built with is kept as `Longshot.exe.previous` until the new game is built (only as a file for going back by hand; Squadala does not start it). Starting a newer kit after an older one (a second kit folder) updates the same way.
- **Coming from 0.13**: the first 0.14 start copies the save slots of your kit's 0.13 game (`hookshot\game`) into Squadala once (before any Longshot profile's saves); once the 0.14 game is built, that folder's 0.13 build (about 37 GB) is removed and only your saves and settings stay in it, so `Tools\Revert.bat` back to 0.13 builds that game again with them.
- **Repair**: `Start Squadala.bat -Repair` (in a terminal in the kit folder) writes Squadala's program again from the kit and, after the build, has Longshot check every file of the game folder and put back a damaged one.
- **Uninstall**: `Tools\Uninstall Squadala.bat` asks first, then removes `%LOCALAPPDATA%\Squadala` and the desktop shortcut "Squadala". It asks whether to keep your saves (Enter keeps them: they stay in `%LOCALAPPDATA%\Squadala\profile\saves` and a later Squadala uses them again). Your Longshot and Longshot's build cache are not touched; delete the kit folder yourself.

## Going back to an older version

If a new version gives you trouble, double-click `Revert.bat` in the kit's `Tools` folder: it puts back the version your kit had before its last update. Every update keeps the version it replaces in `Squadala files\previous\` (the last two; only the kit's own files, a few MB), and a kit updated by an older updater goes back from its `backup-<version>\` folder.

- **Every player in a session needs the same version**: the versions do not talk to each other. Tell your friends to go back too (their own `Tools\Revert.bat`), or you cannot play together.
- Your saves, your settings, `coop-options.ini` and the built game are kept, and so is the version you left: `Tools\Update.bat` goes forward again.
- The game: when only the co-op patches differ, the next start updates it in a few minutes. When the older version is on another Longshot, it is built again (15 to 45 minutes; it asks first). Going back to 0.11 or later, a build of that version already in this PC's game cache (testers' PCs: `%LOCALAPPDATA%\oot-coop\hs-cache`) is copied in instead; going back to 0.10.1 always builds again.
- Starting the kit does not update straight back: it stays on the version you went back to and asks again only when a release newer than the one you left comes out (with `auto_update = yes` too).
- Any older release by its tag: open a terminal in the kit folder and run `Tools\Update.bat -Version v0.10.1` (downloaded from the release and checked against its SHA-256, as an update is).

On Linux the same is `bash revert.sh` and `bash scripts/update.sh --version <tag>`.

## The kit folder

From 0.14.0 the folder shows five things: the three files below, `Tools\` (what you run on purpose) and `Squadala files\` (the kit itself). A 0.14.0 kit unzipped over an older one tidies the folder into this shape at its next start.

| What | Why |
|---|---|
| `Squadala.exe` | The Squadala window: Play, Host a game, Join a game, Local co-op (2 to 4 players), your name, tunic colour and voice chat (the game's own settings), Update now, Report a problem (a small form), Make a full log zip, Tools folder, Desktop shortcut (the buttons run the files below; `Squadala.exe --play` starts at once, for a shortcut or Steam) |
| `Start Squadala.bat` | The start itself (Squadala.exe's Play runs it; double-click it when Squadala.exe does not start) |
| `Start Squadala Local Co-op.bat` | 2 to 4 players on this PC |
| `collect-logs.cmd` | Makes a log zip for a bug report ([below](#reporting-a-problem)) |
| `Tools\README.txt` | The steps above, short |
| `Tools\Update.bat` | Updates by hand (the start does it by itself) |
| `Tools\Revert.bat` | Goes back to the version before the last update ([above](#going-back-to-an-older-version)); `Squadala files\previous\` holds the versions kept for it |
| `Tools\Uninstall Squadala.bat` | From 0.14.0: removes Squadala's Longshot 4 install from this PC, asks whether to keep your saves ([above](#from-0140-squadala-on-your-longshot-4)) |
| `Tools\NVIDIA DLSS.bat` | Builds the game again with NVIDIA DLSS ([below](#nvidia-dlss)) |
| `Tools\AMD FSR 4.bat` | Builds the game again with AMD FSR 4 and its native AA ([below](#amd-fsr-4)) |
| `Tools\Intel XeSS.bat` | Puts Intel's XeSS library beside the game ([below](#intel-xess); from 0.14.0 it builds the game again, 0.13 kits do not) |
| `Tools\Reinstall Character Select.bat`, `Tools\Uninstall Character Select.bat` | Gets or removes Snail's Character Select mod |
| `Tools\check-hosting.cmd` | Says why others cannot connect to the server you host |

Inside `Squadala files\`. Paths in these pages such as `hookshot\`, `logs\` or `scripts\` are inside it:

| What | Why |
|---|---|
| `coop-options.ini` | Co-op switches; the game's Co-op Settings write it too |
| `start-server.cmd`, `server\` | A dedicated co-op server, only if you want one (Host in the game needs neither) |
| `hookshot\` | The co-op module and Longshot's pin and patches; after the first start also `logs\` and `downloads\` (OOTRR and, if you took them, Character Select's files). A 0.14.0 start builds no game here: that is in `%LOCALAPPDATA%\Squadala`. A kit that came from 0.13 keeps that version's `tools\` (its Python); its `work\`, `game-variants\` and the built files of `game\` (about 37 GB) are removed once the 0.14 game is built: `game\` keeps only your 0.13 saves and settings, and `Tools\Revert.bat` to 0.13 builds that game again |
| `scripts\`, `tools\` | What the start runs |
| `docs\`, `licenses\` | This guide, the known issues, the licences and where the source is |
| `logs\`, `VERSION.txt`, `MANIFEST.txt` | Logs, the kit's version, its file list (for the updater) |

Nothing of the game is in the kit. The built game and the puppet pack are made from your game: never share or upload them.

<a id="troubleshooting"></a>

## If something goes wrong

<a id="defender-download"></a>

**The download stops with "Virus detected"** (Edge), or Windows Security removes the zip or `Update.bat`, naming for example `Trojan:Script/Wacatac`: Microsoft Defender has blocked the file. The kit's scripts are not signed, and Defender sometimes takes them for malware by mistake. Only go on if the file is from our [releases page](https://github.com/daurosk/oot-remake-multiplayer/releases).
1. Open **Windows Security > Virus & threat protection > Protection updates > Check for updates**, then download again: a newer update may no longer flag it.
2. Still blocked: **Virus & threat protection > Protection history**, open the entry for the file, **Actions > Allow on device** (or **Restore**), then download again.
3. Before you open it, check it is the file we published: in PowerShell, `Get-FileHash "$env:USERPROFILE\Downloads\<file name>"` must show the same SHA-256 as the releases page shows beside that file (open **Assets** under the release; it is the text after `sha256:`, and capitals do not matter). If it differs, delete the file. For a zip, the release also has a `.sha256` file to compare with: open it in Notepad, it holds the same value and the zip's name.

**Another antivirus flags it** (Kaspersky, Malwarebytes and others, or a few of the scanners on VirusTotal): programs and scripts without a signature can be flagged by guesswork or machine learning, whatever the warning's name says. Do not take that on trust: check the file as in step 3 first. A match means it is the file we published, unchanged; only then restore or allow it in that antivirus.

**Allow on device** lets that detection name through on the whole PC, not just this file: to undo it, remove it under **Virus & threat protection > Allowed threats**. Do not turn real-time protection off for this.

The start window says what is wrong and what to do. What it checks:

- **"Not enough free memory for ... games"**: a warning only, the game still starts. Each game takes about 10 GB of memory (RAM and page file together). Close other programs; if the line says the page file is set by hand, let Windows manage it (Windows search: **View advanced system settings > Performance Settings > Advanced > Virtual memory**), and if it names a full drive, free space on it. On Linux, close other programs or make the swap file larger.
- **"This kit is still inside its zip file."** You opened the zip and double-clicked the file inside it. Close it, right-click the zip, **Extract All...**, and start `Start Squadala.bat` in the folder it made.
- **"Squadala is already starting in another window."** You double-clicked twice. Wait for the first window (the first build takes a while).
- **"This folder is in OneDrive"**, **"...letters the game build cannot handle"**, **"...too long"**, **"...cannot be written to"**: the first build cannot work in this folder. It offers to copy the kit to `C:\OoT-Coop` and start it there; say yes (or move the folder yourself). Once the game is built, the kit no longer asks.
- **"Your antivirus has most likely removed..."**: Windows Security (or another antivirus) took a file of the kit or of the built game. Open **Windows Security > Virus & threat protection > Protection history**, restore the file, and add the kit folder under **Exclusions**. Then start again: the game is not built again.
- **"The game isn't set up yet... Set it up now?"**: the first start. Answer **Y** (or wait a minute) and it builds the game once; **n** builds nothing until the next start.
- **Nothing happens on a double-click of `Squadala.exe`**, or your antivirus removed it: Windows' Smart App Control or the antivirus blocks a program it does not know. Double-click `Start Squadala.bat` instead: it is the same start, and it says what Windows blocks.
- **"Windows protected your PC"** when you start `Squadala.exe` or `Start Squadala.bat`: SmartScreen, because the kit's files came from a downloaded zip. Click **More info**, then **Run anyway**. The kit then takes Windows' "downloaded from the internet" mark off its own files, once, so Windows does not ask about them again. To avoid it from the start: right-click the zip, **Properties**, tick **Unblock**, **OK**, then extract it. Defender's exclusions and turning real-time protection off do not change SmartScreen.
- **"Windows Smart App Control is blocking this kit's PowerShell scripts"** or **"...blocked <file>"**: Smart App Control (Windows 11) blocks programs and scripts without a known signature, whatever Defender's settings are; the kit's are not signed. To use the kit, turn it off: **Windows Security > App & browser control > Smart App Control settings > Off**. Windows cannot turn it back on without a reset of Windows, so that is your choice. (Longshot's own builder is a single program that downloads its tools itself, so nothing it runs carries the internet mark; the kit is PowerShell scripts from a zip.)
- **"PowerShell on this PC runs in ConstrainedLanguage mode"** or **"A Group Policy on this PC sets PowerShell's execution policy"**: a policy (work or school PCs, or a privacy or tweak tool) stops unsigned scripts. On your own PC the message says which setting to change; otherwise ask the PC's owner.
- (0.13 kits) **"Windows would not let the build move or delete ...\hookshot\tools.new"** (in 0.10.1: a red `Access to the path '...\tools.new' is denied`, even as administrator): a program still had a file of the freshly unpacked tools open. The kit now tries again for 30 seconds, then moves the folder with robocopy, which copies even files another program has open. When even that fails, the message names the program holding it (an antivirus, Explorer, the search indexer, a sync client such as Google Drive or Dropbox): close it or add the kit folder to its exclusions, and start again. A kit inside a cloud-sync folder: move it out, to `C:\OoT-Coop`.
- **"Windows refused to let PowerShell write in this kit's folder (access denied)"**: Controlled folder access or another antivirus. The message says where to allow `powershell.exe`.
- **"Controlled folder access protects <folder>"**: Windows Security's ransomware protection guards that folder (Documents, Desktop and others) and stops the game build writing there, even with real-time protection off. Move the kit to `C:\OoT-Coop`.
- Whatever Windows said, `logs\windows-checks.txt` in the kit has what the start found. It is in the log zip `collect-logs.cmd` makes; when that zip cannot be made, it makes `coop-logs-windows-checks.zip` instead.
- What the start window and the update said is in `hookshot\logs\start-log.txt` (the start before: `start-log.1.txt`), also in that zip (with the user and PC names masked).
- (0.13 kits) **"The co-op game this kit built is not in <folder> any more"**: the built game folder was moved or deleted. Moved it? Answer **n**, move it back to that folder and start again. Otherwise answer **Y** and it is built again.
- (0.13 kits) **"The co-op game's files are not from one build, so the game is not started"**: a file of the built game (`hookshot.exe`, `image.bin`, `longshot_vk.dll` and the others Longshot copied in) is not the one Longshot put there, for example one file was copied over from another build. The start names the file, changes nothing and asks **Build the game again now?** Answer **Y** (or wait a minute): it takes the wrong files out and builds the game again (5 to 45 minutes); your saves and settings stay. **n** ends the start; the game is never started with files of two builds. `NVIDIA DLSS.bat` and the kit's own build refuse the same way and say to start `Start Squadala.bat`; a kit with `Build-Hookshot-Coop.bat` can also run `Build-Hookshot-Coop.bat -Rebuild`. A mixed game is also never kept as a build for later (`hookshot\game-variants`). The check compares each file with the checksum in the game's `.longshot_installed.json`; a game without that note (the first start, or an older Longshot) is not checked, and `exefs_patches.txt` is not covered.
- (0.13 kits) **"This kit is a test kit (hookshot\hold-game.txt)"**: only kits for testers have the file `hookshot\hold-game.txt`; players never need it. With it the kit never builds its game again for other patches or another Longshot pin than the game was built from (a kit with old `hookshot\patches` once built a game of two builds). The message says which parts differ. To go on, copy `hookshot\patches`, `PIN` and `TOOLS.txt` from the build the game came from, or delete `hookshot\hold-game.txt` to build it again on purpose. Updates and `Revert.bat` of a normal kit build again as before.
- **"The co-op module hookshot_coop.dll is missing"**: antivirus took it, as in the line above: restore it, add the exclusion, start again. Building again does not help.
- **"Files of this kit are missing"**: the unzip did not finish. Unzip the kit again.
- **"The Microsoft Visual C++ runtime is missing"**: install it from Microsoft ([vc_redist.x64.exe](https://aka.ms/vs/17/release/vc_redist.x64.exe)) and start again.
- **"This is not the game version co-op needs"**: your `.nup` is another version of the game. Co-op needs program `0400486024DEC000`, update v131072, build `e0f3ccfa`. To give another file: from 0.14.1 run `Tools\Choose Game File.bat` (0.14.0: `Tools\Uninstall Squadala.bat`, answer to keep your saves, and start again); 0.13 kits: delete `hookshot\game-files.txt` in the kit and start again.
- **The build stops on a download or a SHA-256 that does not match:** start again (a download may have broken off). If it keeps failing, report it with the window's text.
- **Not enough space:** the start asks for about 4 GB free, about 30 GB when Longshot has not built your game on this PC yet; the message names the drive (0.13 kits: the build warns below about 60 GB free on the kit's drive; free some space, or move the kit).
- **Note: another co-op kit is on this PC.** An older kit folder: you can delete it once this one works. The new kit takes your game file from it, so it does not ask again.
- **The game closes at the start or the screen goes black:** check your card (above; one without mesh shaders is slower and has more open problems) and that its driver is up to date. Longshot's own open problems are on [Longshot's page](https://git.magicbean.dev/MagicBeanDev/Longshot/issues). To see whether co-op is the cause, try the same without co-op: from 0.14.0 in your own Longshot 4 (it has no co-op); 0.13 kits: set `HOS_COOP=0` before starting `longshot.exe`. If it crashes without co-op too, it is Longshot's problem, not co-op's.
- **The game looks like plain Longshot (no Multiplayer tab, no Host or Join):** that game was not started by the kit. Start **Start Squadala.bat**, not Longshot, its launcher or its shortcut, and not a `squadala-builder-...` file (release pages up to 0.14.0 list them; from 0.14.1 they sit on a separate "not for players" release): the kit downloads those itself, and started by hand one is plain Longshot without co-op (delete it). Linux and Steam Deck: [setup-linux.md](setup-linux.md#if-something-goes-wrong).
- **A Steam Controller (or another pad Steam Input runs) does nothing in play, or the camera only swings around:** started outside Steam while Steam is open, Steam turns the pad into a mouse and keyboard (its Desktop layout), so the menus seem to work and play does not. Add `Start Squadala.bat` to Steam (**Games > Add a Non-Steam Game to My Library**), start it from Steam, and set its controller layout (the game's page in Steam > **Controller**) to a gamepad layout. If you picked a pad in the Multiplayer tab's **Settings > Controller**, set it back to **Auto**.
- **The game crashes in the graphics driver**: OBS game capture, Overwolf and similar overlays hook into the game's drawing, and when the log names `graphics-hook64.dll`, `ow-graphics-hook64.dll` or `nvoglv64.dll` that is the cause. Close them (in OBS use Window or Display capture), update your GPU driver, and start again.
- **The game says `device lost` soon after the start or in the middle of a session**: it may also be an overlay, but that is not proven. Try the same: close overlays, update your GPU driver, start again. If it keeps happening, send the log.
- **After a crash**: the next start says in one line what the crash record shows and what to try, once for each crash, whether or not you send reports:
  - "Last time the game closed by itself in the graphics driver or an overlay (OBS game capture, Overwolf); not caused by co-op. Close OBS game capture (use Window or Display capture instead) and other overlays, update the GPU driver, then play."
  - "Last time the game closed by itself: the graphics driver reset ("device lost"); not caused by co-op. Update the GPU driver and close overlays such as OBS game capture or Overwolf; on a small graphics card do not run two games at once."
  - "The game closed by itself last time; a report was made." (any other cause: send `/bugreport` if it happens again).
- **Host or Join says a router blocks the way in**, or friends cannot reach you: the Host screen says what to do (the answer code, UPnP, **Same network**, **VPN**); [play-online.md](play-online.md) has more.

## Built Longshot yourself?

From 0.14.0 there is nothing to do: Squadala sits beside your own Longshot 4 and copies your saves once ([above](#from-0140-squadala-on-your-longshot-4)). **The rest of this section is about 0.13 kits**, except that you still start Squadala only with `Start Squadala.bat`.

**You do not need your own Longshot build, and you never start `longshot.exe` yourself:** the kit builds its own game (in `hookshotgame`, with co-op inside) and **Start Squadala.bat** is the only way to start it. A Longshot you built or downloaded has no co-op, so it cannot see your friends. The kit's own `longshot.exe` started by hand has co-op but misses what the start file adds (the puppet pack, your settings, the update check): the game's chat then says it was not started with Start Squadala.bat.

The kit never plays a Longshot you built with Longshot's own builder, and moving that game into the kit folder does nothing: co-op needs its own build of the Longshot release the kit is made for (`hookshot\PIN`, now v3.0.0-rc.6), with co-op's changes in its source. A nightly or dev build is another version, so it cannot be used either.

Before the first build the kit asks once: **"Built Longshot yourself? ... Drag your Longshot game folder ... into this window"** (the folder with `longshot.exe`; just Enter, or 60 seconds, for no). The answer is kept in `hookshot\longshot-folder.txt`: to be asked again, delete that file before the game is built (once it is built, copy saves by hand, below). It then:
- copies the tool downloads your Longshot's setup already has, when they are the very same files (by SHA-256): less to download;
- copies its compiled files too when it is the same release (v3.0.0), so that what co-op does not change is not compiled again (the game is still translated again, with co-op in it);
- copies your saves into the co-op game after the build (below).

Nothing is ever changed in your Longshot's folders. Without a folder, the kit still reuses the downloads in Longshot Builder's home (`%LOCALAPPDATA%\LongshotBuilder`) when it finds one.

### Bring your own Longshot save

Given your Longshot folder (above), the first build copies its save slots (`user\save\<account>\slot_NN`, with `account.sav` and `option.sav`) into the co-op game's `user\save\<account>\`. It only copies: your Longshot's saves stay as they are, and a slot the co-op game has already is never overwritten (it says which it left). The saves are the game's own files, so a save from a nightly should load too when it is the same game version (not tested yet).

Already set up on 0.14.0? Close both games and copy the `slot_NN` folders (and `account.sav`, `option.sav`) into `%LOCALAPPDATA%\Squadala\profile\saves\save\<account>\` (keep a copy of that folder first). On 0.13 kits: close both games, keep a copy of the kit's `hookshot\game\user\save` if it has slots you want, then copy the `slot_NN` folders (and `account.sav`, `option.sav`) from `<your Longshot>\bin\user\save\<account>\` (or `<your Longshot>\user\save\...`) to the same place under the kit's `hookshot\game\`.

## The randomizer

The kit brings the randomizer, OOTRR: the first build (and an update that moves it) downloads it into `%LOCALAPPDATA%\Squadala\tools\ootrr\` (0.13 kits: `hookshot\game\tools\ootrr\`), and it builds seeds from the game files the build already unpacked. Nothing to download or set. It is off until you, or the host in co-op, turn it on in the Mods tab (**OoT Remake Randomizer**, **Settings**): [mods.md](mods.md#the-randomizer). Step by step for co-op: [randomizer.md](randomizer.md). Do not install OOTRR by hand next to co-op: with a second OOTRR the game crashes at start.

## Customize Link

The Multiplayer tab's **Customize Link** page colours your tunic and each part of your gear (shields, swords, boots, gauntlets). Your own Link wears it when the menu closes, the other players see it on your Link, and it is saved in `coop-options.ini` for the next start ([puppet.md, The Link customizer](puppet.md#the-link-customizer)). The kit makes the puppet pack these colours are drawn with from your own game by itself, and again after an update that changes it.

## Discord status

With Discord open on the same PC, your Discord profile shows **Playing Squadala!** with the Squadala! logo (the Korok with the propeller leaf and four fairies), the release (*Squadala! 0.11.4*), *Solo* or *Co-op: 3 players*, and how long you have played. Only that goes to Discord: no names, no addresses, no invite code. It works the same on Windows and Linux, hosting, joining or playing alone.

- **Turn it off:** from 0.14.0 add the line `discord_status = 0` to `coop.ini` (a running game reads it again within 15 seconds). 0.13 kits: in the game press **Insert** (or F1), and set the **Discord status** row to off. It stays off.
- **Where `coop.ini` is (from 0.14.0):** `%LOCALAPPDATA%\Squadala\longshot-4.3.1\squadala\coop.ini` (0.15.0 and 0.15.1: `longshot-4.2.0`; 0.14.x: `longshot-4.1.0`); when `%LOCALAPPDATA%\Squadala\profile\squadala\coop.ini` exists, that file is used instead.
- **Always Squadala!:** the status is always Squadala!'s, at the title, in play, paused or idle: the Squadala! application's name and icon, its release on the first line and *Solo* / *Co-op* on the second. Longshot's own status (the place Link is, his age and hearts) is never shown in a co-op game, and another `discord_app_id=` is not taken. From 0.14.0 you may add `discord_details=` to `coop.ini` to put your own words on the first line.
- **0.13 kits:** The kit writes `discord_app_id=`, `discord_image=none`, `discord_details=` and `discord_state=` into `longshot_options.ini` next to the game before each start; you may change the words of `discord_details=` (the first line), and the kit leaves a line you changed alone from then on. The *Solo* / *Co-op* line comes from the co-op module and wins over `discord_state=` ([hookshot/README.md, patch 0026](../hookshot/README.md)).

## In the game, saves, the emulator kit

<a id="co-op-on-hookshot"></a><a id="saves"></a><a id="emulator-setup-for-new-players"></a><a id="4-the-puppet-pack"></a><a id="linux-and-steam-deck"></a>

The co-op keys in the game (chat **T**, player list **F6**; the debug panel **F7** and item cheats **F8** are only in developer builds, not in release kits), the chat commands and how saves are shared are the same as in the emulator kits: [setup-emulator.md](setup-emulator.md#co-op-on-hookshot) and [setup-emulator.md, "Saves"](setup-emulator.md#saves). That guide also covers the older emulator kits themselves (keys, firmware, the puppet pack, Linux).

## NVIDIA DLSS

Longshot has **NVIDIA DLSS** and **DLAA** (and DLSS Frame Generation on RTX 40 and newer) only in a game built with NVIDIA's DLSS SDK. That SDK is under NVIDIA's own license, and nobody may pass it on: the kit never carries it, and a normal build offers only AMD FSR 3.1 and the game's own upscaler. With an NVIDIA RTX card:

1. Double-click `NVIDIA DLSS.bat` in the kit's `Tools` folder. It shows NVIDIA's license and asks whether you accept it (**y**).
2. It downloads NVIDIA's DLSS SDK (from 0.14.0 into the Longshot cache, see below; 0.13 kits: into `hookshot\work\ngx-sdk`) and builds the game again with it: much shorter than the first build, since only what changes is compiled. 0.13 kits: if the Longshot Builder or the Longshot Launcher already fetched the SDK on this PC, the kit starts from that copy and downloads only what differs (`"Tools\NVIDIA DLSS.bat" -DlssSdk <folder>` names another one). If the download fails on a 0.13 kit (offline?), `"Tools\NVIDIA DLSS.bat" -NoDlss` builds the game without DLSS (Longshot 4 kits: below).
3. In the game: **Graphics → Upscaler: NVIDIA DLSS** (DLAA is DLSS's **Native** on the Render resolution row).

**Longshot 4 kits (from 0.14.0):** Squadala's own Longshot builder downloads NVIDIA's files itself (into the Longshot cache's `runtimes\`, each file checked against its SHA-256) and puts them in the game's `ngx\`. If your own Longshot builds with DLSS (ticked in the Longshot Launcher), or this kit's 0.13 game had it, `Start Squadala.bat` asks once whether you accept NVIDIA's license: **yes** builds the game with DLSS and Squadala's profile keeps it; **Enter** (no) is not asked again (and if Squadala's profile still listed DLSS without the license, it comes off that list). `NVIDIA DLSS.bat` adds it at any time, `"Tools\NVIDIA DLSS.bat" -NoDlss` takes it out. Squadala never takes the license from your own Longshot's choice: you say yes to the kit's own question. If NVIDIA's files cannot be downloaded (offline?), the builder leaves DLSS out of that build and the game starts without it; the next start online builds it in. With no internet on that PC, the start names NVIDIA's zip: download it on any device, then run `Longshot.exe runtimes import <that zip>` with Squadala's Longshot.exe, which the start names. If NVIDIA's files change in a Longshot update, the builder leaves DLSS out until you accept the license again: the start says so and asks once more. The same goes for `AMD FSR 4.bat` and `Intel XeSS.bat`. DLSS Frame Generation is not offered on Longshot 4 yet.

The kit remembers the choice (from 0.14.0 in Squadala's profile; 0.13 kits: `hookshot\dlss.txt`): the builds after an update keep DLSS. `"Tools\NVIDIA DLSS.bat" -NoDlss` builds the game again without it. A game built with DLSS holds NVIDIA's files (`ngx\`): never share that game folder. With Nucleus split screen, each game has its own settings: pick **Upscaler: NVIDIA DLSS** once in each Nucleus game (the handler links in the `ngx` folder at every start). Linux: `bash start-squadala.sh --dlss` ([setup-linux.md](setup-linux.md#nvidia-dlss)).

## AMD FSR 4

Every build has **AMD FSR 3.1**. Longshot has **AMD FSR 4** and **AMD FSR 4 Native AA** (FSR 4's anti-aliasing at full size, no upscaling) only in a game built with FSR 4 that has AMD's FSR runtime beside it (`amd_fidelityfx_loader_vk.dll`, `amd_fidelityfx_upscaler_vk.dll`), which is under AMD's own license. The kit does not carry it. With an AMD Radeon card (RX 6000 and newer; AMD's runtime picks the model for your card):

1. Double-click `AMD FSR 4.bat` in the kit's `Tools` folder. It shows AMD's license and asks whether you accept it (**y**).
2. It builds the game again with FSR 4 and downloads AMD's runtime (FSR SDK 2.4; 0.13 kits keep it in `hookshot\work\ffx-sdk`; each file checked against its SHA-256) into the game folder: much shorter than the first build. If the download fails (offline?): 0.13 kits, `"Tools\AMD FSR 4.bat" -NoFsr4` builds the game without FSR 4; from 0.14.0 the game is built without it, as for DLSS [above](#nvidia-dlss).
3. In the game: **Graphics → Upscaler: AMD FSR 4** or **AMD FSR 4 Native AA**. If the row says AMD's files have no FSR 4 for this GPU, your card cannot run it: keep AMD FSR 3.1.

The kit remembers the choice (from 0.14.0 in Squadala's profile; 0.13 kits: `hookshot\fsr4.txt`): the builds after an update keep FSR 4. `"Tools\AMD FSR 4.bat" -NoFsr4` builds the game again without it. DLSS and FSR 4 can both be in one game. Linux: `bash start-squadala.sh --fsr4` ([setup-linux.md](setup-linux.md#amd-fsr-4)).

## Intel XeSS

Every game also has **Intel XeSS** and **Intel XeSS Native AA** on the Upscaler row, once Intel's XeSS library (`libxess.dll`, Intel's, under Intel's own license) is beside the game. The kit does not carry it. XeSS runs on Intel Arc cards and on most AMD and NVIDIA cards too:

1. Double-click `Intel XeSS.bat` in the kit's `Tools` folder. It shows Intel's license and asks whether you accept it (**y**).
2. It downloads Intel's library (XeSS 2.0.2, about 78 MB; each file checked against its SHA-256) and puts it beside the game. **From 0.14.0** Squadala's Longshot builder does this and builds the game again (about 3 minutes; run `Start Squadala.bat` once first). **0.13 kits:** no game build, it takes a minute, and the download is kept in `hookshot\work\xess-sdk`. If the download fails (offline?), the game works without XeSS; run `Intel XeSS.bat` again later.
3. In the game: **Graphics → Upscaler: Intel XeSS** or **Intel XeSS Native AA**. If the row says XeSS cannot run on this GPU, keep another upscaler.

The kit remembers the choice (from 0.14.0 in Squadala's profile; 0.13 kits: `hookshot\xess.txt`): every game it builds or copies after that gets Intel's library too. `"Tools\Intel XeSS.bat" -NoXess` takes it out again (a `libxess.dll` you put there yourself is left alone). Linux has no XeSS: Intel publishes no Linux library.

## Low frame rate

Longshot builds its shaders the first time it sees each place, so the first minutes in a new place may stutter; it is smooth the next time. Close other programs that use the graphics card, and keep the driver up to date.

## Check the download

Optional. The updater checks every download against the SHA-256 published with the release, which proves the file arrived whole. Each release's zip and `Update.bat` are also signed by our release workflow on GitHub (an artifact attestation). To check a zip you downloaded, install the [GitHub CLI](https://cli.github.com), run `gh auth login` once, and in the folder with the zip:

```
gh attestation verify Squadala-<version>-windows.zip --repo daurosk/oot-remake-multiplayer --signer-workflow daurosk/oot-remake-multiplayer/.github/workflows/release-attest.yml
```

It must say the verification succeeded. If it fails, do not use the zip, and tell us ([Reporting a problem](#reporting-a-problem)).

## Reporting a problem

**From the game (from 0.15.2):** the **Report a problem** page (F7, or Multiplayer > Settings in the - menu) sends what you type, a small picture if you leave it on, where you were and the last co-op lines of this game's log to the Squadala team. Names from the log, addresses and codes are masked; please leave out names in what you type. Nothing is sent until you press **Send**, and it works with automatic reports off. With no internet it is kept on this PC and sent when the game closes or at the next start. For a crash, or when we ask for the whole log, send the zip described below.

**From the Squadala window (also when the game does not start):** `Squadala.exe` > **Report a problem** opens a small form: pick what it is about, type what happened, press **Send**. It sends your words, the version and the last co-op lines of your last game's log, masked the same way, with no picture; nothing is sent before **Send**. **Make a full log zip** beside it makes the zip described below.

After the game crashes, the next title screen asks once: "The game crashed last time. Please send /bugreport on Discord with the zip of collect-logs.cmd." Any button closes it (the cursor is back on the title's first button, as before the page came up), and it does not come back for that crash (it is never shown for a game that was only closed). A load that never ended (2 minutes of the game's loading with no world, for example a mod missing a file) is asked about the same way: "Loading got stuck last time." To turn it off, set `LICHII_COOP_PROBLEM_ASK=0` in `coop-options.ini`.

When you send a report **from the game** in a co-op game, the others are told in the chat box that you sent one (not what it says), so they can add theirs from the same page: both sides help us most. Nothing of theirs is sent before their own **Send**.

Close the game and double-click `collect-logs.cmd` in the kit folder (kits before 0.14.0: `scripts\collect-logs.cmd`). It makes `coop-logs-<date>.zip` in `Squadala files` (before 0.14.0: in the kit folder) and opens that folder with the zip selected. In the zip: the game's log, the co-op settings, the server logs, the build's log and the kit's version, and each game's crash records (`bug-reports`: the game's record of each crash, its crash window's report, the shaders the graphics driver crashed on; from 0.12.1). With Nucleus split screen, every player's game log is in it (under `nucleus`); with local co-op, every game's log and crash records (under `local-players`). Then, on the [Squadala! Discord](https://discord.gg/GwtRKAqng5), type **`/bugreport`**, describe what you did and what went wrong, and attach that zip; the bot answers with your report's number. You may also describe it on the repo's [issue page](https://github.com/daurosk/oot-remake-multiplayer/issues) (give the report number there), but never attach the zip to a public issue. Addresses, your Windows user name, your PC name and any session password are masked in it; still, never paste addresses or log lines with addresses into a public issue. The game logs in the zip are shortened so it fits the 10 MB Discord takes: the emulator's repeated statistics lines (`vk:`, `vi:`, `nvn:`, `vcores:`) are thinned, and a long log keeps its start and its end (each copy's first lines say what was left out; the files on the PC keep everything). When a zip is still over 10 MB, collect-logs says so.

A problem in Heroes vs Villains: also open its setup page's checklist (Page 3 and on) and use **Copy setup**, then paste that one `hv setup:` line into the report: it says every value the game was started with ([heroes-villains.md](heroes-villains.md)).

The game log also leaves out lines that only repeat the same renderer and host statistics, so it stays short. If we ask you for a complete log, add the line `HOS_LOG_ALL = 1` to `coop-options.ini`, play until the problem happens, and then collect the logs as above. With it the game writes every line, as it did before. Take the line out again afterwards.
