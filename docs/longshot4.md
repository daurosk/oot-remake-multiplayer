# Co-op on Longshot 4 (0.14.0)

How Squadala gets onto a player's Longshot 4, where its menus live, how the engine patches were carried over, and
what the first two porting phases showed. The code comments cite the designs behind this page by name; this is the
cleaned copy of them. Where the code and a design differ, this page follows the code and says so.

"v4" is Longshot v4.3.1 (v4.2.0 in 0.15.0 and 0.15.1, v4.1.0 up to 0.14.3, v4.0.0 before 0.14.0; the commit and the stock programs' SHA-256 are in `hookshot/PIN-v4`). A path that starts with
`game/`, `builder/`, `host/`, `gpu/` or `docs/modding/` is in Longshot's tree with our patches applied. **module** is
`hookshot_coop` (`hookshot/src`); **bridge** is `host/coop_bridge.c`, added by `hookshot/patches-v4`.

## Contents

| A comment says | Read |
|---|---|
| `design-longshot4` | [1. The port](#1-the-port-design-longshot4) and [5. Results](#5-results-of-the-first-porting-phases) |
| `design-longshot4-install` (sections, phases I1-I6, appendix A1-A3) | [2. Install](#2-install-design-longshot4-install) |
| `design-longshot4-ui` (findings, sections 1-3, v3 patch rows such as 0022) | [3. UI](#3-ui-design-longshot4-ui) |
| `design-longshot4-p4` (R1, R2, items 2.1-2.9, groups G1-G7, parts P-A to P-D) | [4. Phase P4](#4-phase-p4-design-longshot4-p4) |
| `review-design-longshot4-p4-5 CHANGE 1/2/3` | [4, 2.9, "Editing profile.json at start"](#editing-profilejson-at-start) |

`design-v4-kit-mods` (the kit's own mods on v4) is cited by some files and is not covered here.

## 1. The port (design-longshot4)

**Why the engine is still patched.** v4's mod API cannot carry co-op yet: script mods are JavaScript/TypeScript only,
their network is WebSocket/HTTPS to declared origins (co-op is UDP plus voice), a player's mod may not use local IPC,
and our hooks change game calls synchronously every frame. So 0.14.0 keeps a patched build (`hookshot/patches-v4`) plus
the prebuilt module, and moves pieces onto the API where it can (the Squadala window is the first).

**The goal for 1.0** is Squadala as an add-on mod with no engine patches, on any recomp or emulator that takes such
mods. So the co-op core (sync, protocol, server) stays platform-neutral behind a thin per-platform adapter; the
Longshot 4 bridge is the first adapter. No core logic may depend on a Longshot-only feature.

**Phases.** P0: build our fork and load the module. P1: core co-op. P2: world sync (patches-v4 0014 and 0015 carry
all 29 world-sync rows). P3: menus ([section 3](#3-ui-design-longshot4-ui)). P4: the rest of the v3 patches
([section 4](#4-phase-p4-design-longshot4-p4)). The module, `lichii/hook`, the server and the wire protocol are shared
with the v3 build.

**Port to 4.2.0 (design-longshot-v420-port-0144, v0.15.0).** Each patch was replayed as one commit from v4.1.0 onto
v4.2.0 and exported again; numbers and file names stay, and the module (`hookshot/src`) is unchanged. 0020 (minimap
move) is gone: upstreamed by #3966, so patches-v4 held 86 files (0001-0087 without 0020; 0087
far-skip from dev replayed on 4.2.0); 0089 (widescreen side groups uncapped) came after the port. 0052 is reduced: v4.2.0
takes the present lock itself (#3355), so the patch keeps only our own fence, the 5 s wait outside the lock, the
step-named log line and the named device-lost. 0062 holds a whole call (4.2.0 makes a call's writes all or none,
#3766) and refuses one that can never fit its queue. Tests moved (rule T): upstream deleted its `tests/` folder (#3754),
so the hunks of 0025, 0026, 0066, 0067 and 0075 on those files are dropped; a check upstream moved next to the code is
edited there, and our own proof stays in `tools/hookshot/tests` and the longshot-crates CI job. `hookshot/PIN-v4`
lists v4.2.0 first, then v4.1.0 and v4.0.0, so players on any of the three update by delta. Rollback: the port lands
on dev as one merge, so `git revert -m 1 <the port merge commit>` puts back PIN-v4, all patches, the kit and the tests.
The longshot-crates job leaves out by exact name (`SKIP` in `tools/ci/longshot_crate_tests.py`) 4 upstream tests red
on the unpatched v4.2.0 (Build 50438888507): api `the_aspect_ratio_and_the_output_resolution_move_each_other_from_the_menu`,
longshot-game `a_benchmark_preset_fixes_the_graphics_tab` (no glslang: no crt row), modtool `every_example_passes_its_tests_5`
(the whole shard, for expressions and statues) and `the_fps_counter_passes_its_tests_2`. At the next pin bump run them
again and drop each that passes.

**Port to 4.3.0 (design-longshot-v430-port-0153, v0.15.2).** The same replay, from v4.2.0 onto v4.3.0: numbers and file names
stay, the module is unchanged, and the port is one merge again (rollback as above).

- *The pin is v4.3.1* (released a day after 4.3.0; three fixes: the raised GPU clock is for the Steam Deck only, as on 4.3.0 it could
  turn AMD handhelds off on Linux; Controls > Bindings no longer stops the Insert menu; a Christmas prop). The patches were made on
  v4.3.0 (their `Base:` lines) and apply clean on v4.3.1 as they are: none touches a program file it changed. Players on 4.3.0,
  4.2.0, 4.1.0 and 4.0.0 all update by delta.
- *What a player notices:* the first start after the update builds the game and its shaders again, once (minutes). Longshot's
  own menu has new rows (GPU performance, Depth of field, N64 ocarina prompts, Seasonal events). Its Christmas event is live on
  24 and 25 December only; it changes what is drawn in that player's own game, and its two editors are off as shipped.
- *Reduced:* 0032 lost its list-valued settings hunk (upstream's own now, #3744), 0058 its pads function (upstream's
  `pads_for_game` does the same, #4466). 0026 uses upstream's stand-in files (#4419): one a crash left behind is cleared after a
  day, not after a minute.
- *Re-made on changed code:* 0022 (upstream holds the save lock at the mount), 0036, 0041, 0059 (a finished recording may keep
  its buffer, #4279), 0062 (upstream's Progress pages use the same queued writes, #2421), 0063 (the chat box takes the mouse
  wheel before a mod's action, #4199).
- *Give-back sites new in 4.3.0:* the shading rate images got a fault-map tag (0086), and the capture spares trimmed at a refused
  submit are counted in the device-lost record (0094).
- *Upstream tests left out* of the longshot-crates job, run again on the unpatched v4.3.0: the two of modtool and the examples
  expressions and statues pass now and run again; the ones of api and longshot-game are still red there, and three of game-core
  are new (they need a process each, upstream runs them so).
- *Compile check:* `host_compile_check_v4.py` passes upstream's new `-mtls-dialect=gnu2` on Linux.
- *Switches back to 4.2's behaviour, for comparing only:* `HOS_NVN_REC_HANDOVER=0`, `RX_VK_DISPATCH_WAIT=1`, `RX_VK_MESH_CONV=2`.

## 2. Install (design-longshot4-install)

### Install 1: what the player gets

A player who has Longshot 4 double-clicks `Start Squadala.bat` (Linux: `start-squadala.sh`). Squadala is installed
**beside** their Longshot, built on the files their PC already built, and their Longshot, its profiles and its saves are
left exactly as they were. Nothing compiles the engine's Rust on the player's PC, and no game code is ever downloaded.
Player-facing text: [setup.md](setup.md), [setup-linux.md](setup-linux.md).

### Install 2: the one mechanism

Squadala is a **version folder of its own** holding **our `Longshot.exe`** (v4.3.1 plus patches-v4). It has to be our
program: the host C changes could be compiled by a stock builder, but the game-side Rust (the trampolines every hook
site needs, and the Squadala window mod) is prebuilt inside the program, and a stock builder links it only for the tree
it carries.

Rejected: patching the player's unpacked source tree (needs a Rust toolchain and a long compile on every PC);
shipping a built game (it is made from the player's own copy of the game and must never be shared); the mod API alone
(see section 1); an entry in the Longshot Launcher's library.

- The build is `Longshot.exe build --profile <Squadala profile> --game <their game file> --output user` with
  `LONGSHOT_CACHE` set to **their** builder cache, so only our files compile again. Longshot's own window shows progress.
- The cache: a launcher install names it in `launcher-instance.json`; else `%LOCALAPPDATA%\Longshot\cache\longshot-builder`
  (Linux `~/.cache/longshot/longshot-builder`), or the `cache` folder of a portable or standalone install. A wrong
  folder is not an error, just a silent first build.
- The player's Longshot is only read (`longshot-find.ps1` / `longshot-find.sh`): the program's bytes,
  `longshot_release.json`, `launcher-instance.json` and one profile.
- A Squadala release is GPL-3.0 like the rest: its source is the `PIN-v4` commit plus `patches-v4`.

### Install 3: what is where

Squadala home is `%LOCALAPPDATA%\Squadala` (Linux `~/.local/share/squadala`), or, from 0.14.1, a `Squadala-data` folder on the drive (file system) of the builder cache / the player's Longshot / the kit when that is another one, named by `%LOCALAPPDATA%\Squadala-home.txt` (Linux `<data home>/squadala-home.txt`): the builder hard-links the game's unpacked files from the cache only on one drive and copies them (about 26 GB) across drives. `SQUADALA_HOME` wins. An install already in the default place is moved once (`Move-SquadalaHome` / `squadala_move_home`: copied and checked, then only what the start makes again is removed there; saves, settings, mods, install.json and any .nup stay as a spare copy with `MOVED.txt`):

| Path | Holds |
|---|---|
| `longshot-<tag>/Longshot.exe` | our program |
| `longshot-<tag>/builds/<name>/` | the game the builder made |
| `longshot-<tag>/squadala/` | the module home: `hookshot_coop`, `coop.ini`, our data (patch-v4 0027) |
| `profile/` | `profile.json`, `settings/`, `saves/`, `mods/` (the puppet pack is a mod here; every module reader of the pack's files, from the forms menu to rooms, maps and the HUD, looks in this `mods/` through `CoopProfileMods::ModsDir`) |
| `install.json` | what was found and made, with the program's SHA-256 |

The module home sits two folders above the game program because a profile with accepted code mods plays
`builds/<stamp>/`, a new folder after a Mods-tab restart: a module copied beside one game folder would be missing in
the next.

**Discord.** Longshot's `system/discord` mod is switched off in our build (`switched_off`, patch-v4 0021; not a setting a
player can flip back, and not an environment line that a hand start would lose). The module sends Squadala's status
itself (`coop_discord_rpc.*`).

### Install 4: who owns what, and the cases

| State | Owner | Never |
|---|---|---|
| The player's Longshot | their Launcher | written by us |
| The build cache | Longshot's builder | touched by a script of ours |
| Squadala home | our kit | placed inside Longshot's data |
| Supported Longshot releases | `hookshot/PIN-v4` `bases=` (CI writes `squadala-builders.json` from it) | hand-copied into a script |
| Saves and settings in play | the Squadala profile, after one first copy | synced back to Longshot |

- The first copy takes saves and settings, never `mods/` or `trust.json`. Coming from 0.13, the kit game's saves come
  before any Longshot profile's.
- Several Longshot versions: the newest one that is listed in `bases=`. Several profiles: the newest `last_played`.
- An unknown Longshot version is never blocked and never patched: Squadala downloads or uses its own copy.
- No Longshot at all: Squadala brings its program, asks for the game file once, and does a first build.
- Squadala updates: most replace only `squadala/` (seconds). A new program is written beside and checked first; the one
  the game was last built with stays as `Longshot.exe.previous` until the new game is built.
- `-Repair` writes the program again if it differs and has the builder verify the game folder. Uninstall removes
  Squadala home and asks whether to keep the saves.
- About 4 GB free is checked before anything is written. A second start while one plays is answered by the profile lock.

### Install I1-I6: the phases

| Phase | What |
|---|---|
| I1, I1b | Windows install and every kit script on the v4 layout (`longshot-install.ps1`, `Get-KitV4Layout`) |
| I2 | CI builds our program the way Longshot's release does, reusing stock's unchanged pack members, and publishes the full file plus a zstd delta from the stock release (`squadala-builder.yml`, `tools/release/squadala_builder.py`) |
| I3 | Linux and Steam Deck (`longshot-find.sh`, `longshot-install.sh`) |
| I4 | update, repair, uninstall, coming from 0.13 |
| I5 | Discord (above) |
| I6 | puppet pack made beside the game build; removal of the v3 build scripts |

**How the program reaches the kit (as the code is now):**

- Linux: `longshot-install.sh` reads `scripts/squadala-builders.json`, applies the delta to the player's program (read
  only), checks the result's SHA-256, and downloads the full file if anything fails.
- Windows: `longshot-install.ps1` takes the program carried in the kit (`longshot4\Longshot.exe`,
  `make_kit_hookshot.ps1 -Longshot4Program`). The delta installer `longshot-delta.ps1` exists and is tested (`-Builders`
  puts it in a kit), but the Windows start does not call it yet.
- The delta needs `zstd -d --long=31`. A fetched stock Windows program was made windowed (PE subsystem 2), so its
  released bytes are restored before it is used as the base, and our result is made windowed after the SHA-256 check.
- The v3 build scripts (`hookshot-build.ps1`, `apply_patch.py`, `game-core-files.txt`) are still in the tree.

### Install appendix A1-A3: kit paths and per-game files

**A1, A2.** The kit has one source of v4 paths (`Get-KitV4Layout` in `kit-paths.ps1`, and its twin in the Linux
`lib.sh`) built from what `Longshot.exe info` answers. No other script joins a v4 path itself.

| Thing | v4 place |
|---|---|
| Game folder | not a fixed name: ask the builder (`build.folder`) |
| Game program | `<game>/longshot-game(.exe)`, started only by the builder |
| Game log | `<game>/diagnostics/logs/longshot_log.txt` |
| Bug reports | `<game>/diagnostics/bug-reports/pending/` |
| Settings, saves | `<profile>/settings/settings.toml`, `<profile>/saves/save/` |

**A3.**

- Log per run: the builder rotates the folder log at every start, so local co-op sends each game's output to
  `<profile>/squadala-run.log`. A second local game is a second profile played by the same program.
- Settings: only the game writes `settings.toml`. The module reads a line through `game_setting_line`, which the bridge
  hands it (patch-v4 0028), so a run's `--set` value counts. Local co-op sets per-game values with `play --set`, which
  is never saved.
- `coop.ini`: the bridge reads `<profile>/squadala/coop.ini` first, then `<version>/squadala/coop.ini`.

## 3. UI (design-longshot4-ui)

### UI 0: three findings that shaped it

- **F1.** `longshot/ipc` is for Longshot's own system mods only, and the other channels do not fit a local link. So the
  Squadala window is a script **system mod of our build**, `system/squadala` (source `mods/squadala-ui`), listed under
  Built-in in the Mods tab and switchable there. If ipc opens to players' mods, the same folder becomes an ordinary mod.
- **F2.** The title's Multiplayer entries, the pause menu's Multiplayer tab and the map state are the game's own screens
  driven from hooks, not Longshot UI. They stay native (patch-v4 0017).
- **F3.** v4 does not add mod buttons to a pause layout it does not know, and our pack replaces that layout. So we add no
  `pauseMenu` button; our tab has its own "Longshot Settings" entry. (Established by reading, not shown in game.)

Only what lived inside Longshot's Insert menu moved to the new window.

### UI 1: the protocol ("squadala-ui", version 1)

**1.1** The window is a renderer with no co-op logic: the module's menu API (tabs, rows, selection, help, prompts,
picture) is carried message for message.

| Window to module | Module to window |
|---|---|
| `hello {v, mod, lang, pid, caps}` | `hello_r {v, module, tabs, title}` |
| `show`, `hide`, `rect` | `tabs`, `page`, `picture` |
| `input {seq, tab, ev}` | `input_r {seq, taken}` (not taken on Back: close) |
| `text {seq, tab, row, value}` | `want` (open a tab, close, Longshot's menu, restart) |
| `restart {answer}`, `ping` | `pong` |
| `mods_r`, `mods_changed` | `mods_set`, `mods_move` ([2.9](#p4-29-mods-page-start-merge-shared-cache-g7)) |

**1.2** A frame is a 32-bit little-endian length and one UTF-8 JSON object of at most 60000 bytes. Unknown types and
fields are ignored; a changed meaning needs a new `v`. A page is sent only when its content changed.

**1.3** The module serves it on its own thread (`coop_ui_ipc*.{h,cpp}`), one endpoint per game process: the pipe
`squadala-ui-<pid high>-<pid low>` on Windows, a socket in `XDG_RUNTIME_DIR`, `TMPDIR` or `/tmp` on Linux. The game
thread never touches the pipe and the server never waits for the game thread, so a stalled window cannot stall the
game, and the window answers on every screen. The outbox is bounded and drops only old pages, never answers. The pipe
is limited to the current user, refuses remote clients, and nothing leaves the PC. The window reconnects every 2 s.

### UI 2: the window and the rows

**2.1** A window at the top left, opened by the title and pause entries or the **F5** keybind ("Open
Squadala"). Insert opens only Longshot's menu. A choice row is a three-option choice so a pad's Left and Right work; the
module owns the selection and the page wins over the window's focus. A Longshot window draws only its title bar, so ours
sets the menu theme's box colour (`$surface`, nearly solid) as its ground: the hearts and menus behind it do not show
through the rows. It gives the window no title: Longshot writes the mod's name there, and a title after it. Choices and
text fields share one column and On/Off rows a narrower one, so the arrows stand under each other; a choice's value of
more than 24 characters is drawn in the small text.

**2.2** by v3 patch number:

| Row | On v4 |
|---|---|
| 0004 title Host/Join, 0030 pause tab, 0018 map state | native, as 0.13 (patch-v4 0017) |
| 0012, 0031 menu tabs and column | the Squadala window |
| 0019 menu picture | shapes are drawn in the window; the live Link is shown in the game beside it, camera from patch-v4 0018 |
| 0022 typing | a real text field; the whole text is sent (`coop_menu_set_text`). The in-game chat box (T) keeps `hos_coop_key` / `hos_coop_char` / `hos_coop_keys_taken`: patches-v4 0041 offers the window's keys and typed text to the module first (Windows and Linux) |
| 0028 skip title | v4's own setting. When it is on the title is passed by: Host and Join are in the pause tab and the window, and Co-op Settings says so |
| 0032 settings | the game's own settings through the bridge (patch-v4 0019) |
| 0037 Longshot Settings | the window opens Longshot's menu |
| 0048 local co-op Field of view | none: undone 2026-12-08, every game keeps its player's own (the kit sets no `system/fov` entry) |
| 0068 minimap on narrow pictures | upstreamed in Longshot 4.2.0 (#3966) |
| 0072 restart | the module restarts through the kit (`coop_ui_restart.h`). Longshot's own Restart buttons go through its builder |

### UI 3: where the mod lives

`mods/squadala-ui/` is the source. `tools/squadala_ui_mod.py` copies it into the patched tree as `game/mods/squadala`,
so the game and the builder both embed it (the builder checks ipc endpoints against its own copy). It adds files only,
needs no prompt, and a change to it needs a new program and game build to ship. The squadala-builder workflow copies
it into the tree it builds and writes its stamp (`squadala_ui_mod.py --stamp`) into squadala-builders.json as
`squadala_ui`; `make_kit_hookshot.ps1 -Builders` refuses a list without this repo's stamp. A game whose window never
connects logs "Squadala window: no client after 30 s" once.

## 4. Phase P4 (design-longshot4-p4)

### P4 R1 and R2

- **R1.** v4's Linux link exports no `hos_coop_*` names, so `HosCoopApi` has a last member
  `host_sym(name)` answered from a table in the bridge. The module asks it first and keeps the exe lookup for v3
  (`coop_host_sym.h`).
- **R2.** Every host call into the module counts itself in, so the close waits for it (patch-v4 0010).

### P4 groups

| Group | Items | v3 patches | patches-v4 |
|---|---|---|---|
| G1 host functions and host save | R1, 2.1 | 0008, 0025 | 0022 |
| G2 voice | 2.2 | 0009, 0033 (upstream in v4.2.0: hos_sdl_init starts each subsystem once) | 0023 |
| G3 pads, local co-op, split screen | 2.3 | 0015, 0016, 0050, 0047 | 0029 |
| G4 camera and textures | 2.4, 2.5 | 0040, 0043, 0020, 0001 (scene camera) | 0024, 0034 |
| G5 crash report | 2.7 | 0027 | 0025 |
| G6 two renderer rows | 2.8 | 0077, 0061 | 0035, 0036 |
| G7 Mods page, start merge, shared cache | 2.9 | 0011, 0073, 0035 | 0026 |

**2.1 Host save.** The staged-save code is still in `host/nn_fs.c`; the save root is the profile's `saves/`. The guest
and multiplayer save folders sit inside it. A guest on the host's save reads its own mod store slots (not examined
further).

**2.2 Voice.** Mixed into the final audio, microphone through the host; carried over unchanged. As on v3, it is not
attached on Linux yet.

**2.3 Pads and split screen.** Per-game pad choice, extra local players and narrow pictures. A split game may be as
narrow as 1:2: only when `HOS_ASPECT` is set, which the kit does for local games alone. v4 no longer has
`HOS_OUTPUT_RES`; the kit adds `system/graphics:output_res` to the run's settings from the same size. From v4.2.0
`HOS_ASPECT` takes W:H, W/H or a number (the kit sends W:H).

**2.4 Camera, 2.5 textures.** The module may turn the player camera (and keep it awake on the Customize page) and
override live textures; the override is applied where the renderer reads guest memory.

**2.6 Discord.** Not part of P4: see [Install 3](#install-3-what-is-where).

**2.7 Crash report.** Nothing is sent to Longshot: no report addresses, issue links point to our page, the pipeline
list is not offered, and co-op's own log lines are left out of what a report would send. The local log keeps them.

**2.8 Two renderer rows.** v4 still has both causes, so both are fixed in the host, not inside the draw job (whose
sites lose the GPU device on v4, as v3 0077 placed them).
- Row 502 (crash when putting on a tunic, v3 0077), patch-v4 0035: the game still ends a null command buffer when two
  jobs share overflow slot 0, and v4's `n_nvnCommandBufferEndRecording` (`host/nvn_native.c`) used it without a check.
  Every `nvnCommandBuffer*` call now goes through one null guard: a null buffer's end returns an empty recording, the
  other calls do nothing, and one log line ("row 502 guard") names which of the two slot counts was behind it. The two
  jobs still share the slot for that frame, so one pass may miss a frame.
- Row 379 (a flash when the pause menu opens, v3 0061), patch-v4 0036: after a GPU buffer write v4 still uploads a
  drawn image whole over what was drawn (`gpu/vk/vk_texture.cpp`) and leaves out write-backs over 1 MB
  (`vk_memory.cpp`). 0061's "only the parts written" is applied to both write histories, the B-tree one v4 uses by
  default included; one count line ("vk: drawn parts (row 379)"). Tests: `tools/hookshot/drawn_writeback_test.py`.

### P4 2.9: Mods page, start merge, shared cache (G7)

Facts that decide it: v4 has one mods list, `"mods"` in `<profile>/profile.json` (a mod lower in it wins), and both the
game and the builder read it. v4 merges size tables and archives two mods both ship, but not whole BYML tables, so our
table merge is still needed.

**P-A, the Mods page** (`coop_profile_mods.*`, `coop_mods_edits.*`, `mods/squadala-ui/src/mods.ts`). The module reads
the list (shown top wins, the reverse of v4's own tab) and never writes it while the game runs: it asks the window,
which uses `longshot/mods-host`. Edits are offered only if the window's `hello` had `caps: ["mods"]`; `mods_set` and
`mods_move` are never dropped; no answer in 5 s puts the row back. "Original game" switches off every mod that is not
ours and not required, remembers which were on, and says which it left.

#### Editing profile.json at start

This is a named exception to "v4's builder writes `profile.json`", used for Original game
(`coop_start_merge.h`):

- only in a game that is not sandboxed (a confined game writes nothing and asks the window instead);
- only at start, before the mods are scanned;
- only the `"on"` value of entries in the file, plus an entry for a mod folder that has none;
- only manual mods with no code that ask for no network or IPC permission (others go through the window and need a
  restart, because the builder keeps its own copy of what it allows);
- under v4's edit lock (`.longshot-edit.lock`), written in place with a `.bak` first.

The kit's start does the same before the builder and stays the main path.

**P-B, start merge.** `hos_coop_boot` calls the module's `hos_coop_before_mods` before the mods are scanned, so the
merge (`tools/puppet_pack/merge_tables.py --profile`) runs at every start, including v4's own Restart. It is stamped: with
nothing changed it writes nothing. Not run in Original game, in a sandboxed game, or with `OOT_COOP_START_MERGE=0`.
The kit is found through `coop-kit.txt`; a path from a file only says where to look for two fixed file names.

**Local co-op player 2-4.** Each such game's own co-op folder is `<profile>\squadala` (the folder of the coop.ini the
bridge picks): coop.ini, coop-player.ini (its controller), player-key.txt, gold-race, coop-saves.ini and the host's
coop-bans.txt are read there, by the module and by the emulator code's ConfigDir
(`hookshot/compat/common/fs/path_util.h` = `CoopFiles::PlayerDir()`). Before 0.14.0-rc2 the emulator code read the module
home's coop.ini (no server line), so player 2 never joined player 1's game. Player 1 and a single online game keep the
module home unless their profile has its own coop.ini (as before: the Multiplayer tab already read that one).
Player 1's game hosts on 127.0.0.1 only, so a code or address from its Host page never reaches it: a player 2-4 game's
own Join (Multiplayer tab) always joins player 1's game from its coop.ini, keeps those lines when it ends the start's
co-op, and a failed join says "Player 1's game on this PC could not be reached" (not "Your friend ...").

**P-C, shared cache writes.** Two games can share one game folder, so cache files are written to a per-process
stand-in and moved over; if the move is refused, that game serves its own stand-in (`hos_zs_write_shared`).

**P-D, mod code context.** v3 0035 came from the old lifter. Nothing is ported unless a code mod fails on v4.

## 5. Results of the first porting phases

### Build times (P0, Windows, 32 threads)

| Build | Time |
|---|---|
| Our builder from source, cold | 661 s (CI's job, never the player's) |
| Our game, cold cache | 664 s |
| Stock v4.0.0 game, cold cache | 471 s |
| Our game on a cache stock v4 had filled | 147 s (4 of 890 units; about 2 min of it shaders) |
| Again with a warm cache | 7 s |

### Core co-op (P1, patches-v4 0001-0013)

Proven with two games and a server on one PC:

- both loaded into a world, synced objects, and **saw each other** as the game's own Player;
- a close leaves the session cleanly (v4 exits without `atexit`, so the close path calls the module: patch-v4 0007),
  after waiting for calls still inside it (0010);
- pad input, pose play, the bow and null-read guards and finding our own Link work with their sites placed once.

Found on the way: placing sites inside one draw function loses the GPU device on v4 (see 2.8); a v4 site's signature is
searched over the whole program, so it needs enough words to be unique.

Not proven by P1: a Linux game build and boot (the host C was only syntax-checked there).

### How a hook site is added

A row in `game/sites/sites.toml`, a function in `game/crates/host-sys/src/ffi.rs` and its line in `sites.rs`, an engine
callback in `game/crates/game-core/src/engine.rs`, a declaration in `host/game_host.h`, and the owner line in
`builder/crates/sites/tests/site_owners.txt`.

patch 0020 upstreamed in Longshot 4.2.0 (#3966)
