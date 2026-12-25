# The world keeps running in menus and events (row 299)

Player report 299 (a suggestion, 0.12.0): in co-op, opening the pause menu should not stop the world, as in an MMO;
the reporter also thinks pausing causes desync. The owner wants it (2026-11-27). Design first, a probe before any
build; then a **host option**, solo never changed.

Status: phase 0 (probe) run in a game: PASS (2026-11-27). Phase 1 (the host option) built. **Phase 2: on by default**
(owner 2026-11-29), with every failure falling back to 0.12.0's menu pause; see "Phase 2" below. **0.13.2: events
stop only their own cast** (owner 2026-12-03: "Nothing should" pause in multiplayer): talks, signs, shops, Navi, item
gets and cutscenes no longer stop the world in a session; see "Events stop only their own cast" at the end. The host
row is now called "World never pauses".

## How the pause works today

### In the game (read from main 1.1.1, build `e0f3ccfaf50065ae`, 2026-11-27)

The game stops its world through a pause manager with **named holds**, not a single flag:

| What | Where | How it was read |
|---|---|---|
| The manager | GOT slot main+0x4cba6d8 -> a global -> the manager | `SeqOneShotRequestPause`'s run (vtable 0x84bd6e08, slot 39 = main+0xd9aec0): `adrp x9, 0x84cda000; ldr x9, [x9, #0x6d8]; ldr x0, [x9]` |
| Its holds | manager +0 u32 count, +8 -> array of 0x20-byte holds sorted by key | the same run's binary search (`add x14, x10, x13, lsl #5; ldr w14, [x14, #8]`) |
| A hold | +8 u32 key (hash of its name: main+0x1739e0(name, 0)), +0x1c u32 how many hold it | Request: `ldadd` +1 on +0x1c; Release (`SeqOneShotReleasePause`, slot 39 = main+0xdad2c0): `cas` -1, never below 0 |
| After a change | manager +0x48, vtable slot 0, called `(sub, key, 1)` on request, `(sub, key, 0)` on release | both runs: `ldr x8, [x0, #0x48]!; ldr x8, [x8]; blr x8` |
| Named in code | Game Over asks `GameOverPause` (string 0x83db8a79) the same way | main+0x30310e0 |
| The UI's own test | manager +0x30..+0x3c, four u32 tested before a screen acts | main+0x2cf094..0x2cf0c4 |
| Per actor | actor +0x30 bits 10 to 15 (six pause kinds); a paused actor goes to state 5 and does not run | docs/objects.md, "Holding a copy's AI" (0xa6740) |

The pause kinds themselves are data (`System/CombinationDataTableData/PauseConfig`, `engine__system__PauseConfig`;
strings in main), and the pause menu's hold is asked by the Sequence graph, so which hold the + and - menus take is
**not known yet**: the probe reads it.

### In co-op

- A player in a menu sends `PLAYER_STATUS` with `in_menu` (and `paused`): `coop/host/src/sampler.cpp` 60 to 65, from
  patch 0018's menu state (`lichii/hook/coop_hook.cpp` 2598 to 2616, also the quick-switch menu).
- The others treat that player as **away** (`coop/protocol/include/coop/protocol/messages.hpp` `status::away`): PvP
  and enemies leave their puppet alone (`coop_dbno_body.cpp` UnseenWhy), counters and switches stop following them
  (`coop_objects.cpp` kCounterAway / kSwitchAway, row 164), shared starts wait (`coop_hook.cpp` 3304), and a boss
  fight they own is handed on after `fight_owner_paused_us`.
- The host's clock stands in its pause and makes the time up after (docs/time.md, "The host's pause").

So a pause today is handled, but every one of these is a hand-over: the paused game's world stood still while the
others' ran on, and coming back means catching up. That is where pause-caused desync can come from (row 164, the
boss hand-overs).

## The probe (phase 0)

`tools/autotest/ingame/test_pause_world.py` (bridge test, game A, the boot's free play), reads only except one step:

1. `state.pause_world` (new, `hookshot/src/coop_pause_world.h`): the holds with a count above 0 and the four words;
   the first read lists every hold to the log (`coop: pause world: probe: hold N key K count C raw ...`).
2. + opens the menu: which holds it took; Link's snapshot (`snapshot_stale`: Longshot takes it only in a running Link
   update) and how many `world` actors moved in 120 frames.
3. `act menu hold release N` (test only): the game's own release of each hold the menu took, done at the next menu
   screen update (patch 0030's `hos_coop_game_screen`, the game's thread): the same reading again, menu still open.
4. The left stick 30 frames under the open menu: does Link walk?
5. + shuts the menu: the holds back to free play's (the menu's own release finds 0 and stays there).

Its `probe: ...` notes answer: which hold is the menu's; with it let go, does the world (NPCs, enemies, Link's update)
run while the menu draws; does the pad reach Link through the menu.

## Options

| | What | For | Against |
|---|---|---|---|
| A | Let go of the menu's own hold while the menu is open (the game's own release, module only, at each menu screen update; only the hold the menu took, only in a session with the host's option on) | No game patch; the game's own path; solo untouched (needs a session) | Things that assume a paused world while a menu shows: Link's input, the menu's own Link model, sounds; must be measured |
| B | A wrap on the request (patch 0005's table: one row), dropping the menu's request | Never paused at all | A game rebuild; same assumptions as A |
| C | Keep the pause, shorten the hand-overs (longer grace for an `in_menu` player) | Smallest change | Not what the row asks: the paused player's world still stands |

## Risks to measure before building

- **Input**: with the world running, Link's update may read the pad the menu is using (step 4). If so, Link's input is
  held off while the menu shows (patch 0017's input-off wrap, `docs/native-player.md`).
- **Being hit**: a menu player's Link stands in a running world. Today the others' enemies ignore an away player; with
  this option the player is not away (MMO rule: you can be hit). The option's text says so.
- **Status**: with the option on, a menu player sends `in_menu` but not `paused`, so counters, switches and boss
  ownership keep following them (no hand-over: the desync this row is about).
- **Timers and events**: the world's timers run (a heat or water timer, a minigame). An event (cutscene) keeps its own
  pause: only the menu's hold is let go, never another's. (0.13.2: events run too, through another way; see "Events
  stop only their own cast".)
- **Solo and co-op idle**: unchanged (no session, or the option off: nothing is released).

## Verdict

The probe ran once on lane 2 (`pause-world-a01fc8e2-2`, 2026-11-27 23:21 UTC, run tree a01fc8e21 = integrate-0121
53d40ab3e + this branch c4dd61e1f; summary.json `test_pause_world_probe` PASS, 166 s; game A, child Link in Kakariko
Village, the boot's free play). Its readings:

| Step | Holds (slot: key, count) | The four UI words | Link's snapshot | `world` actors moved / seen |
|---|---|---|---|---|
| Free play | none | 0, 0, 0, 0 | fresh | 0 / 19 |
| + menu open | 16: 0xba597383, 1 | 2134548244, 747643567, 75423, 0 | stale (Link's update stopped) | 1 / 23 |
| Menu open, hold 16 let go | none | 0, 0, 0, 0 | fresh (Link's update runs) | 3 / 26 |
| Stick 30 frames under the open menu | none | - | Link walked (-118.9, 96.68, 58.7) -> (-117.39, 96.82, 58.34) | - |
| + menu shut | none (equal to free play's) | 0, 0, 0, 0 | fresh | 2 / 26 |

The release line: `coop: pause world: test release 16 key 0xba597383: count 1 -> 0, notify 0x80b1ba60 called`; the
menu's own release at shut found 0 and stayed there.

What this settles:

- **The + menu takes one hold**, key 0xba597383, and only that one. Letting it go with the game's own release restarts
  Link's update while the menu stays open, and shutting the menu leaves the holds as in free play. **Option A works
  with no game patch**: release only that key, only while the menu is open, only in a session with the host's option on.
- **The pad reaches Link through the menu** (risk "Input": confirmed). Option A must hold Link's input off while the menu
  shows (patch 0017's input-off wrap), and a test must show Link stands still under the menu.

What it does not settle (phase 1 must prove each in a game):

- **The UI words go back to 0 when the hold is let go** (they read the manager's +0x30..+0x3c, which screens test before
  they act). The menu may then stop taking input or act as if shut. Phase 1 must show the menu still opens pages, moves
  its cursor and shuts, with screenshots on each game (user-facing).
- **Other actors**: Kakariko's free play moved 0 of 19 actors, so "3 moved" with the hold let go is weak proof that NPCs
  and enemies run. Phase 1 measures in a scene with moving enemies.
- The - menu (and the quick-switch menu) were not read: the probe only opened +.

Next (phase 1, the host option): option A in the module behind the host's option, Link's input off while the menu
shows, `in_menu` without `paused` sent; tests: the menu works (shots), Link stands, enemies move under the menu, solo
and co-op idle unchanged (nothing released).

## Phase 1: the host option (design, B #158 GO 2026-11-27)

Branch `pause-world-299-p1` off integrate-0121. Default **off** (phase 2 turned it on): no session, or the option off,
nothing is released and nothing changes (solo, co-op idle and today's co-op pause stay exactly as they are).

1. **The setting** (`lichii/hook/coop_pause_world_mode.{h,cpp}`, made as `coop_switch_stand_mode.h`): the host's choice
   in coop-options.ini (`pause_world = on`; no line: off), sent in the host's `MOD_SETTINGS` (491) as mod id `coop`, key
   `pause_world`, value `on`/`off` (docs/protocol.md "co-op's own host settings": no new type, no version, so no clash
   with row 298's protocol 19); an older host sends none: off. In force from the next Host, as Shared floor switches.
   Wired where CoopSwitchStandMode is: `coop_mod_share.cpp` (OnWelcomed, OnHosting, OnHostSettings, the host's list
   and its key filter), `coop_pause.cpp` (SessionNow, Host), `coop_pause_files.cpp`, `coop_title_menu.{h,cpp}`
   Read/Write.
2. **The row** on the Host settings page (`coop_pause_menu.cpp` HostRuleLines, after Shared floor switches, the same
   `Toggle` + `ruled_help`; `Act::kPauseWorld`, Change as kFloorSwitches): "World runs in menus", help: "On: in a game you
   host, the world keeps going while a player is in the pause menu (enemies can still hit them). Used at your next
   Host." The game's own panes and font (the existing Toggle row), no new pane. (0.13.2: the row is "World never
   pauses", help "On: in a game you host, the world keeps going in menus, talks and cutscenes (enemies can hit you in
   menus, not while you read). Applies at your next Host."; see the last section.)
3. **The release** (`coop_pause_world_module.cpp` OnScreen, the game's thread): while the setting is in force, in a
   session, and a game menu is up (`CoopMapPage::MenuState()->menu_open || CoopPauseTab::GameMenuUp()`, as row 199),
   release each held hold whose key is in **one table** of menu holds (`coop_pause_world.h kMenuHolds`; +: 0xba597383
   from the phase 0 run; the - menu's and the quick-switch menu's keys are read first by the phase 1 test's probe
   step, never guessed) with the game's own release (the probe's Release). Only those keys: an event's or Game Over's
   hold is never touched. The menu's own release at shut finds 0 and stays there (cas, never below 0).
   **The menu gate** (design-pause-run Changes 2026-12-03): 0.13.0's OnScreen released these keys at every screen update
   in a session with no menu test, but the same three holds are also taken by the ocarina's (`Sequence/OcarinaPauseOn`)
   and the load check's (`Sequence/LoadCheck`) sequences, which are not menus. Now (`CoopPauseWorld::MenuGate`, `MayGo`,
   `PlanFor`): PreGamePause 0xb584333e and GamePause 0xba597383 go only while a menu kind is in front (+, -, the R item
   choice, forms); PostGamePause 0x90ddf88b (the closing state) also for `kTailUs` = 1 s after one was in front, so the
   close does not stop the world; otherwise nothing goes and the load check pauses as the game does.
   **An event's menu** (fix-emerald-menu-stuck-0141, `CoopPauseWorld::EventMenuNow`, the 3-argument `GateFor`): the
   + / - menu (`kMenu` only) in front while an event runs is the event's own (the Kokiri Emerald's Key Items open
   performance, docs/game-ui.md); it keeps the game's pause: no hold goes, PostGamePause in its tail neither, until no
   menu is in front past the tail. The ocarina's notes and the R item choice never latch (the free ocarina is itself an
   event). A player's own - menu open when an event starts on their game latches too: the original game's pause for
   the rest of that menu.
   **The ocarina's notes** (design-pause-run-v2 phase 1a, owner 2026-12-03 "nothing pauses in multiplayer"): the notes
   screen `Ocarina_00` is a fifth menu kind (`MenuKind::kOcarina`): open = one of patch 0018's running screens has the
   `UIOcarinaScreen` vtable main+0x4bea4f8 (guest 0x84c0a4f8, named by its factory 0x84c0a860: `tools/game_scan/vtables.py`)
   in state 1 or 2 (+0x1a6), read as the R item choice's `QuickSwitchOpen` (`CoopPauseWorld::OcarinaOpen`). In a session
   its holds go as a menu's; the picture is the item choice's (`ShortCutBG_00` panes, the layer call); our Link's input is
   held off while the world runs (the notes are read by `Sequence/Ocarina.module`'s `SeqQueryControllerTrigMaskChecker`,
   not by Link: not proven in a game). Solo and co-op idle: kIdle, the ocarina stops the world as always. The load check
   is unchanged: released only while the + menu is in front (its System page), kept once its load starts.
   A hold that is not the menu's, held 30 screen updates in a session, is logged once per key per session:
   `coop: pause world: other hold key 0x<k> count <n> held` (design-pause-run appendix).
4. **Root cause of "the UI words go to 0"**: the words at manager +0x30 are what the notify sub keeps for the holds in
   force, and screens test them (main+0x2cf094..0x2cf0c4) before acting. Before building 3, read that test in main: if it
   only asks "is a pause in force" for screens that are not the menu's own, nothing to do; if the menu's own screens
   need it, the release keeps the menu's bits (set them back after the notify, from the reading before) instead of
   leaving 0. The phase 1 test proves the menu still acts: with the option on, L/R moves the - menu's pages
   (`menu.map_page` / `menu.minus.tab`), the cursor moves, B/+ shuts it.
5. **Link's input** off while a menu is up and its hold was let go (patch 0017's input-off wrap, docs/native-player.md
   "Its own input"): the phase 0 run showed the stick walks Link under the menu.
6. **Status**: with the setting in force a menu player sends `in_menu` but not `paused`/away, so enemies, counters,
   switches and boss ownership keep following them (no hand-over: the desync row 299 is about).
7. **The test** (`tools/autotest/ingame/test_pause_world.py`, a second test): a scene with moving enemies (not
   Kakariko's free play, where 0 of 19 actors moved: weak) for "the world runs"; option off: the menu holds as today;
   option on: the menu's holds let go, enemies moved, Link stands under the stick, the menu still pages and shuts;
   framebuffer shots on each game of the Host settings page with the new row and of the open menu with the world
   running (user-facing), compared to stored refs (NO-REF until the owner approves).

### Phase 1 reading: the UI words and the menu's holds (main 1.1.1, build `e0f3ccfaf50065ae`)

- **The four words are a 128-bit set**, one bit per hold in force. A screen tests a hold this way: if any word is not 0,
  it looks the key up in the manager's +0x40 hash table (key -> bit number), then tests that bit. The test at
  main+0x2cf094..0x2cf0c4 (in main+0x2cf010) tests only keys 0x7bf055fc and 0x0778e566, not the menu's.
- **The menu's holds**: one screen object keeps one of three holds by its state (+0x384), from the table at
  main+0x3f16804 {1: 0xb584333e, 2: 0xba597383, 3: 0x90ddf88b}. Each change releases the old state's key and asks the
  new one (Request main+0xafb980, `ldadd` +1; Release main+0xafba70, `cas` -1 never below 0): state 1 at main+0x33eb440,
  1 -> 2 at main+0x2d6880 (0xba597383, the key phase 0 saw while the menu was open), -> 3 at main+0x33ec974, 3 -> 0 at
  main+0x2d6840.
- **Nothing tests those three bits**: each key appears in code only at those Request/Release calls (an immediate
  scan of main's text for `mov`/`movk` pairs), never in a bit test. So the release may leave the menu's bits at 0;
  item 4 needs no code. The test still proves the menu acts with the hold let go (pages, cursor, shut).
- So `kMenuHolds` is that table's three keys, all from code (none guessed). The test's probe step logs which of them
  the - menu and the quick-switch menu take; a menu that takes a key not in the table stays paused as today.

### Phase 1 test (`test_pause_world.py` `test_pause_world_mode`, boot live-stalfos-weak-room)

Game A, two Stalfos walking at Link. A probe step first (notes only): which holds the - menu and the quick-switch
menu (R held) take with the option off. Option off: the + menu takes a hold, `world_runs` false, Link's snapshot
stale, B reads A's status with in_menu or paused. `act menu world on`: the Settings page lists "World runs in menus"
(a shot on each game); the + menu's 'menu hold' release line comes, its hold is gone, `world_runs` true, Link's
snapshot fresh, a Stalfos moved, B reads A's status without in_menu/paused, Link stands under a held stick (shots on
each game); the - menu with the option on: world runs, Map, R Multiplayer, L Map, MINUS shuts (`menu_up` false).
`act menu world off`: the + menu holds the world again. State it reads: `pause_world` {in_force, world_runs,
menu_up}, `coop.players[].status` (the other player's last PLAYER_STATUS bits, docs/playtest.md).

## Phase 2: on by default (owner 2026-11-29, branch `defaults-298-299`)

The owner: rows 298 and 299 must be on by default, the host can still turn each off on the Settings tab.

- **The default.** `coop-options.ini` with no `pause_world` line is on; the host's off is `pause_world = off` (an rc's
  `pause_world = on` line still reads on). `CoopPauseWorldMode`'s choice starts on too. In force only in a session, from
  the host's `MOD_SETTINGS`: solo and co-op idle pause exactly as before, and a guest under a host that sends no entry
  stays off. A 0.12.0 game is protocol 18 and cannot join a 0.13.0 (protocol 19) session, so no old peer meets it.
- **What "pausing still exists" meant** (the 11-29 audit): (1) the option was off unless the host found it: every menu
  stopped the world and handed things over (the fix: on by default); (2) the quick-switch item menu (UIShortCutScreen)
  was never a "menu up" for the release, so if it takes one of the menu's holds the world ran under it with our Link's
  input not held off and the others told we are paused; now it counts as a menu in front (`coop_hookshot.cpp`
  hos_coop_game_screen), the same test PLAYER_STATUS's in_menu uses; (3) the host's clock was told "paused" in a menu
  even with the world running (`coop_hook.cpp` CoopTime::Frame): harmless (the catch-up only counts reads where the
  clock stood) but wrong, now not while the world runs.
- **What still pauses, by design (0.13.0):** an event (cutscene), Game Over, an item get or text box: their holds are not the
  menu's and are never touched. (0.13.2: events no longer pause a session's world, see "Events stop only their own
  cast"; Game Over still does.) The quick-switch menu, if it takes a hold that is not in `kMenuHolds`: read from main
  (build of `dump/main.plain`, 2026-11-29): the PauseMgr Request (there main+0xafba80, key in w0) has only four
  callers: the menu's three states (0x2d6994 0xba597383, 0x33eb548 0xb584333e, 0x33eca7c 0x90ddf88b) and one
  config-gated handler (0xb731d8, key 0x95dfb2f7, no Release caller: not a menu). So no other screen asks this
  manager for a hold through that path; whether the quick-switch stops the world through the menu's keys or another way
  (the Sequence graph's SeqOneShotRequestPause) is not proven without a game: if it is another way, it pauses as in
  0.12.0 (nothing is let go, `WorldFree` false, the others see it paused).
- **Fallbacks, each to 0.12.0's pause, logged once a session** (`CoopPauseWorld::PlanFor`, `coop_pause_world_module.cpp`):
  the exe cannot call the game's release (no call/cas in its API); the pause manager cannot be read; a release failed
  (no notify function, the holds unreadable, the notify call failed, or an exception): then nothing more is released
  until the session ends. Log `coop: pause world: <why>: menus pause the world as in 0.12.0 (fallback; said once a
  session)`. A release now reads the notify function before it lets the count down, so a failure never leaves a count
  at 0 with the hold's bit still set (the world paused after the menu). The first release of a session is logged in
  full, the rest are quiet.
- **Stale state:** `WorldRuns` (our Link's input off, PLAYER_STATUS without in_menu) is true only while screen updates
  keep coming (`Fresh`, 250 ms, or `FreshByFrames`, 15 of the game's own frames): with no screen update after a menu
  went, our Link is never left without input. The frames count because a game that stood still (a hitch, the test
  bridge's hold) updated no screen either: by time alone a map change asked right after it was let in under the open
  menu and the picture stayed black. The bridge's `menu close` shuts Longshot's menu, not the game's - menu: press B.
- Tests: `tests/hookshot/pause_world_test.cpp` (PlanFor, the menu gate, Fresh), `tests/hookshot/pause_menu_test.cpp` (the rows on by
  default, the ini lines), `tests/lichii/pause_world_mode_test.cpp` (the default choice in force when we host).

## Phase 0 reading: the live picture under a menu (design-pause-run, 2026-12-03)

Read from `dump/main.plain` (build `e0f3ccfaf50065ae`, the build of the tables above: `SeqOneShotRequestPause`'s slot 39
there is still main+0xd9aec0) with capstone; `main+X` = game address `0x80020000 + X`. A vtable slot holds a main
offset. This answers design-pause-run "Not proven" 1 and 4 (`coord-multiplayer/reports/design-pause-run.md`).

### 1. `SeqOneShotSetLayerVisible` (the layer the menus hide)

| What | Value | How it was read |
|---|---|---|
| The node's class | vtable `0x84bdd210` (main+0x4bbd210) | name string `0x83d7aa42`; its only code ref is the name getter `0x83305460`, which sits in slot 19 of this vtable (`0x84bdd2a8`), as `SeqOneShotRequestPause`'s getter sits in slot 19 of `0x84bd6e08` |
| Properties (slot 28 = main+0xa2eb10) | `LayerTag` at node `+0x20`, `IsVisible` at node `+0x28`: each a pointer (low 2 bits masked) to the value, u32 and u8 | slot 28 binds name `0x83d5c367` "LayerTag" to `x0+0x20` and `0x83d9070b` "IsVisible" to `x0+0x28` |
| The run (slot 39) | main+0x32e4ea0 (`0x83304ea0`). It calls NO game function for the flag: it writes the flag itself | disassembly below |
| Tag to look up | the u32 at `*(node+0x20)`: `0xb9f65e9a`, `0xabb747f4`, `0x450f9d67` pass through, anything else becomes `0x1b6ce343` (the menus' tag) | `csel` on the three constants -> index into the u32 table at `0x83f05220` = `{0x1b6ce343, 0xb9f65e9a, 0xabb747f4, 0x450f9d67}`; that table is main data at file offset `0x3ee44f0`, the first of design section 2's five "tag in main's data" places |
| Tag -> layer index | `R = *(*(0x84eb50a8) + 0x38)` (global in bss, main+0x4e950a8; phase 1 re-read: `ldr x9,[x9]; ldr x21,[x9,#0x38]`, one load deeper than first written). Under `nn::os::LockMutex(R+0x120)`: for each bit i (0..31) set in u32 `R+0x108`, group `g = *(R+8+8*i)` (skip 0); `g+0x10` count (skipped unless count-1 < u32 `g+0`), `g+8` a sorted u32 array; binary search for the tag; on the first hit, index = s32 `g+0x38`. Then `UnlockMutex` | the run, `0x83304efc..0x83304fd4`; the lock pair are PLT `0x83c62460` / `0x83c62470`, imports `_ZN2nn2os9LockMutexEPNS0_9MutexTypeE` / `_ZN2nn2os11UnlockMutexEPNS0_9MutexTypeE` (MOD0 .rela.plt, GOT main+0x4cbf3f8 / +0x400) |
| Index -> layer | `T = *(0x84ea1cf0)` (bss, main+0x4e81cf0): count u32 `T+0x20`, array = the pointer `*(T+0x28)` (phase 1 re-read: `ldr x8,[x8,#0x28]; ldr x20,[x8,w9,uxtw #3]`); layer = `array[index < count ? index : 0]`; a negative index or a 0 layer = nothing done | `0x83304fd8..0x83304ffc` |
| **The flag** | **layer `+0x88` (u16) bit 0 = visible.** Written only when it differs from `IsVisible`: `nn::os::LockMutex(*(layer+0x20) + 0x4c0)`, `flag = (flag & 0xfffe) \| IsVisible`, `UnlockMutex` | `0x83305000..0x8330503c` (`ldrh w8,[x20,#0x88]; and w8,w8,#1; cmp w8,w21; b.eq` skip) |
| Done | node `+0x18` gets bit 31 (the one-shot's done mark) | `0x83305040..0x83305050` |

- So phase 1's "the game's own layer-visible call" is this write, done the way the run does it: look the layer up with
  tag `0x1b6ce343`, read `+0x88` bit 0 (the "never call when the flag already reads visible" rule is the run's own
  `b.eq`), and set it under the same mutex with the two imports. No game function to call; nothing to patch.
- The close sequence uses the same node class (one class per node name), so its "visible 1" is the same write; the
  phase table's fallback (the close sequence's caller of the same tag) is not needed.
- Not read here: what else reads `+0x88` bit 0 (the table global `0x84ea1cf0` has 36 code refs). That the world is
  drawn with the bit set under a menu stays design "Not proven" 2 (phase 1's owner check).

### 2. `SeqOneShotCloseScreen` and the screen lookup (`MenuBG_00`)

| What | Value | How it was read |
|---|---|---|
| The node's class | vtable `0x84bce368` (docs/game-ui.md lists it) | name getter `0x832ee790` in its slot 19 (`0x84bce400`) |
| Properties (slot 28 = main+0x86a4f0) | `ScreenName` at node `+0x20` (pointer to the string pointer), `IsDirect` at `+0x30` (pointer to the u8: `ldr x8,[x19,#0x30]; ldrb w8,[x8]`) | slot 28 binds `0x83e11f1d` "ScreenName" and `0x83da97fe` "IsDirect" |
| The run (slot 39) | main+0xb80e60 (`0x80ba0e60`) | disassembly |
| Lookup | `mgr = **0x84c9e098` (GOT main+0x4c7e098); `h = f_801939e0(name, 0)` (MurmurHash3, seed 0); `index = (*(mgr+0x48))->vtable[10](*(mgr+0x48), h)`; `screen = *(mgr+0x10)[index < u32 *(mgr+8) ? index : 0]` | `0x80ba0e70..0x80ba0eb8`: the same lookup as `SeqOneShotOpenScreen` (docs/game-ui.md "Opening a screen") |
| Close | only if `screen` != 0, state `+0x1a6` == 0 and request s8 `+0x1a5` >= 1: `screen->vtable[6](screen, IsDirect ? -4 : -1)` | `0x80ba0ebc..0x80ba0f0c` |
| `MenuBG_00` | hash `0xf5b7168b` (docs/game-ui.md); `PlusMinusPauseOff.module.ainb` has `SeqOneShotCloseScreen` with `ScreenName` strings `MenuBG_00` and `MenuOverlay_00` | ainb strings |

- So `MenuBG_00`, though its UIScreen row has no Class, is a screen object in the UI manager's array: the game's own
  close sequence finds it by this lookup with its name hash. Its layout is `*(screen+0x28)` (docs/game-ui.md:97,
  `coop_pause_tab.h` kScreenLayout), and its panes are found as the tab strip finds its parts (`kFindPane`). The same
  lookup with `0xc5a49707` gives `ShortCutBG_00`.
- A miss is not a 0: the lookup clamps a bad index to slot 0. Phase 1 must check the screen it gets (its layout's
  `P_Capture_00` pane found by name; else `g_failed` and the 0.12.0 pause), never trust the index alone.

### 3. The LayerTag word in the Sequence files (design review nit 1)

The u32 `0x1b6ce343` itself sits at file offset `0x1ee8` (PlusMinusPauseCapture), `0x1da8` (PlusMinusPauseOff),
`0xe08` (ShortCutPauseOn) and `0xb10` (ShortCutPauseOff) of each `.module.ainb`, once in each (searched today). Design
section 2's first offsets are the starts of the records; the value is the record's word at `+0xc`.

### 4. Phase 1: the picture follows WorldRuns (design-pause-run phase 1, `coop_pause_world_module.cpp` Follow)

- While `WorldRuns()`: layer `0x1b6ce343` visible again (bit 0 of `+0x88` set only when it reads hidden, under its
  mutex) and the backdrop's picture panes hidden (`kBackdropPanes`: `MenuBG_00` `P_Capture_00`; `ShortCutBG_00`
  `P_CaptureBG_00`, `P_CaptureClearBG_00`), each found by name after the screen lookup above (no slot-0 clamp).
- Every path that makes `WorldRuns()` false (menu shut, host option off, fallback, failed release, exception) goes
  through Follow, which shows the panes we hid again in the same update; the layer is left to the game's close.
- If the menu screen updates stop after a menu shuts with the panes still hidden (nothing calls OnScreen), they stay
  hidden until the next OnScreen (the next menu's first update, solo too through kIdle) restores them. Nothing shows
  wrong meanwhile: the game's close sequence closes the backdrop screen (`MenuBG_00` / `ShortCutBG_00`), so the hidden
  panes are not drawn.

### What a player sees behind a menu (design-pause-live-world phase 1, 0.14.x)

In a session with "World never pauses" on, every menu and dialog below sits over the sharp, moving game. This replaces
section 4's `kBackdropPanes`: the blur belongs to a screen, not to the menu that opens it, so the table is by screen
(`coop_pause_world.h` `kPictureScreens` and `kPicturePanes`, decided by `PicturePlan`, tested in
`tests/hookshot/pause_world_test.cpp`).

| Screen | When it shows | Hidden while the world runs |
|---|---|---|
| `MenuBG_00` | the + and - menus | `P_Capture_00`, `P_Noise_00`, `P_Equipment3DFade_00` |
| `ShortCutBG_00` | the R item choice, the ocarina's notes | `P_CaptureBG_00`, `P_CaptureClearBG_00`, `P_Grad_00` |
| `SystemBG_00` | System page dialogs (back to title, reset options) | `P_Capture_00`, `P_Noise_00` |
| `MessageLog_01` | the message log | `P_Capture_00`, `P_Noise_00` |
| `EnemyInfo_00` | enemy info | `P_Capture_00` |
| `PlusMenu_00` | the + menu's pages | `P_Equipment3DFade_00`, `P_3DFade_01`, `P_3DFade_02` (sections 5 and 6) |

- **Kept:** the panels' own art, the dialog backing (`SystemBG_00` `P_Bg_00`) and the capture source panes (`C_*`).
  `GameOver_00` is not in the table: the death screen stays as the game draws it.
- **Screens with no menu kind** (`SystemBG_00`, `MessageLog_01`, `EnemyInfo_00`) are touched only when no hold is held
  and the menu layer reads visible; otherwise they keep the game's picture. While one of them is made live, our Link's
  input is held off.
- **Restored** in the same update when the world stops running (row off, session end, another hold, a fallback).
- **Missing pane:** a menu backdrop's own picture not found falls back to 0.12.0's pause for the session; any other
  row is skipped and logged once, and the rest work.
- **Unchanged:** solo, co-op idle and the row off keep the game's pause and blur (solo live menus, the design's
  phase 3, are not built). No game patch, pack file or wire message.
- **Log**, one line per open, 200 a session at most: `coop: pause world: <menu | quick | ocarina> up: holds <keys>,
  released <n>, world_runs <0|1>, layer <a>-><b>, ...` for a menu, and `coop: pause world: <screen> open: kind <k>,
  world_runs <0|1>, holds <keys>, layer read <0|1|?>, hid <panes>, input_off <0|1>` for a screen with no menu kind
  (`hid none | kept (<why>)` when it kept the game's picture).
- **Not proven without a game:** that music and enemy sounds go on behind every menu, and that the 3D model's own
  scene leaves the world visible on the Equipment page. The steps are in [playtest.md](playtest.md), "Check by hand
  (live picture behind menus)".

### 5. The Equipment page (design-pause-live-world phase 2, 0.14.x)

- Phase 1 keyed the live picture on screens (`coop_pause_world.h` `kPictureScreens` / `kPicturePanes`, `PicturePlan`).
  Phase 2 adds the Equipment page's fill: `P_Equipment3DFade_00` on `MenuBG_00` and on `PlusMenu_00` (hash
  `0xc0a4dec4`, docs/game-ui.md). `PlusMenu_00` is the + menu's own screen (`with` = the menu kind): its row counts
  only by its own open state (+0x1a6) and only while the + / - menu is in front, never under the R item choice or the
  ocarina, and it never gets a "screen open" line of its own.
- The read (romfs Common blarc, `MenuBG_00.buil` and `PlusMenu_00.buil`, 2026-12-08): both panes are 3840x2160 and their
  material has no texture (a plain full-screen fill, drawn above the frozen picture and under the panels). It is
  hidden on every page (no page test). Corrected 2026-12-10 (design-owner8-pause-live): the animation target code
  `60 02` that `IsMask` and the page steps key is the pane's VISIBLE bit, not alpha (`60 04` is alpha), so the game's
  own animations do write these visible bits (`IsMask`: `P_Capture_00` 1 -> 0, `P_Equipment3DFade_00` 0 -> 1); see 6.
  `P_3DFade_01` / `P_3DFade_02` (`PlusMenu_00`, 1680x2000) draw `C_3DFade_00` / `C_3DFade_01`'s captures of the 3D
  model and `ActorFade` takes them from 1 to 0 in 15 frames at a page change (hidden while the world runs since 6).
- Check of that read, in every game: a held row whose pane reads visible again is hidden again and said once a session,
  `coop: pause world: <screen> <pane>: the game showed it again: hidden again`. Each + page change while the world runs
  says `coop: pause world: menu page change, page <n>, pouch type <t>, P_Equipment3DFade_00 <bit>, hid <screen/pane ...>`
  (page 3 = Equipment).
- Not proven: whether the 3D model's own scene (`3DUICamera`, Pouch env) also covers the world behind Link. If the owner
  still sees no world on Equipment, owner question 3 a is ready: `PictureIn.keep_capture` for that page only.

### 6. A still on every page but System (owner 2026-12-09): open, probed

- The owner's test of 0.14.0 (kit owner-kit-0140-10): the world was live only on the System page; on the other pages a
  still picture of the moment the menu opened. The log had the world running there (`world_runs 1`, the same panes
  hidden on pages 0, 3, 4 and 5), so neither the holds nor our hides are page-gated.
- Not the cause: the pouch display type alone. `f_80e01af0` (main+0xde1af0) sends types 0, 1, 3 and System's 4 through
  the same tail (layer 6 shown, layer registry `+0x118` bit 1); only type 5 hides layer 6. Types 0/1 differ from 4 by
  the slot actor shown, `+0x30c` (3, against 0) and type 0's `f_80b7a990`; the holder's update (main+0x3394d2c) runs
  `f_83396fe0` for every type but 4 and 5. A first fix that asked type 4 on every page (a87c94979) was reverted: it
  dropped the Link / item 3D preview.
- `menu up ... page 4, pouch type 4` (squadala-run.log:1839) was the - menu (the tab strip's line before it: "the Minus
  menu, lights category 2", Map): `+0x530` keeps the last + page under the - menu. The probe keys pages on `+0x53c` /
  `+0x52c` too.
- The layouts (romfs Common blarc, 2026-12-10): no + page layout (`PaCollectMenu_00`, `PaEquipmentMenu_00`,
  `PaItemMenu_00`, `PaSystemMenu_00`) has a capture pane. `PlusMenu_00` has `C_3DFade_00/01` (captures) drawn by
  `P_3DFade_01/02` (1680x2000 at x -1080 / +1080: the screen but a 480-wide middle strip). `MenuBG_00` has `In`, `Out`,
  `SystemIn` (0 to 8 frames, a colour 1 -> 0.62) and `IsMask` (two frames, two targets, step keys 1 -> 0).
  `MapMenu_00` and `ChallengeMenu_01` have capture panes of their own (`C_CaptureMap_00`, `C_CapU_00`, ...).
- Open guesses, one probe line each page (+ or -), 1 s after the page came, while the world runs:
  `coop: pause world: probe: + page <n> | - category <c> steady, page <n>, pouch type <t>, P_Equipment3DFade_00 <bit>,
  shown again by the game: <screen/pane xN ...>; P_3DFade_01 <visible>/<alpha> P_3DFade_02 ... C_3DFade_00 ...
  P_Capture_00 ... C_Capture_00 ...`. (1) A held picture pane shown again every frame on that page (`IsMask` or a page
  step keying `P_Capture_00`): a count in the hundreds there and 0 on System. (2) `P_3DFade_01/02` left visible at
  alpha 1 over the world: `1/1.00` there and `0` or `/0.00` on System. (3) The steady pouch type per page.

- Built (fix-owner8-pause-live-3, 2026-12-10; design-owner8-pause-live causes 2 and 3, the owner's log still to
  decide which one it was):
  - Cause 2, the game's own animations re-show a held pane (`60 02` is the VISIBLE bit: `IsMask` and the + page steps
    key `P_Capture_00` and `P_Equipment3DFade_00`). Those rows (`PicturePane::moved`) are now also held off screen by
    their place: own x (+0x6c) + 20000, the place marked changed (main+0x152af50, as the game's place setter ends),
    checked every update (placed again by the game = held away again from its new x), and put back at the restore only
    while the place still reads ours. The visible-bit re-hide every update stays.
  - Cause 3, `PlusMenu_00`'s `P_3DFade_01` / `P_3DFade_02` (the model's one-shot captures): two more rows, hidden while
    the world runs under the + menu, held the same way. Lost while the world runs: the model's 15-frame crossfade at a
    page change. The model itself (scene 1, layer 6) is not touched.
  - Probe line: `...; held away 0x<rows>; render mode <applied> (asked <pending>)`.
- Cause 1 read (who draws scene 1's backdrop): the pouch setter's tail (main+0xde1f24..0xde1f5c) also writes byte
  +0x2e6 of the object at `**(main+0x4c7e740)` (the type when 2 or 3, else 0), a request the object's update
  (main+0x31bff10) moves to +0x2e7 and applies with main+0xe83a30 on the render view `[*(main+0x4e950a8)+0x58][1]`
  (mode 1 one way, every other mode another: view +0x168 -> +0x540, +0x1b70 -> +0x20, +0xd14 bit 1). That is the
  engine's render setup of the model's view, not a 2D pane: no module-level switch found that keeps the model and drops
  only a backdrop. Open as a design question; the probe's render mode per page tells whether System differs.

### 7. Phases 2 and 3 (design-pause-run): the forms swap strip, no dim

- **No dim pane.** Phase 2's dark picture pane was conditional ("only if shots show unreadable text") and owner question
  1 (dim or clear) was settled by design-pause-live-world's working default Q2 a, fully clear (its C4 table hides the
  darkening panes `P_Noise_00` and `P_Grad_00` too). So phase 2 took its own fallback, "no dim needed: forms only,
  module only": no pack change, no patch train.
- **The forms swap strip** (row 342 P-MENU, `CoopFormSwap_00` on a `UISimpleInfoScreen`, `coop_form_swap_screen.h`) is
  `MenuKind::kForms`, the last kind at the call site (`hos_coop_game_screen`: item choice, ocarina, + / -, then
  `CoopEnemyFormsGame::StripOpen()`). It takes no hold, opens no capture and makes no layer call, so:
  - `MenuLetsGo(kForms)` is false: `GateFor` treats it as no menu kind (a menu hold held under it is the load check's
    or an event's and is never let go; it starts no PostGamePause tail). `WorldRuns()` stays false under it, so no map
    change is refused (`RefuseMapChangeUnderMenu`) and the scene flow is as before.
  - `FormsInputOff(kind, world_free)`: in a session with the option in force and no hold held, our Link's input is
    held off under the strip (both input-off wraps, through `OurInputOff`), as under the game's menus. Set in Follow,
    the one place every OnScreen path passes; the drops come with `world_free` false.
  - Solo / co-op idle: kIdle, nothing changes (the strip runs over a moving world as in 0.14.x; a solo world stop is
    design-dpad-menu D3, not built).
  - Picture: as with no menu kind (`BackdropScreens` / `WithScreens` 0, never a layer write).
- **Log line** (once per strip open in a session, when the world is free):
  `coop: pause world: forms up: holds none, released 0, world_runs 1, layer 0->0, hid none, menu holds held <keys|none>
  (the strip takes none)`. The last part is the guess's check: a menu hold that comes with the strip shows there (the
  world then stays held and nothing is let go). With the world held all the time the strip was open, the same line comes
  at its close with `world_runs 0`.
- **Tests:** `tests/hookshot/pause_world_test.cpp` ("the forms swap strip lets nothing go ...": gate, plan, solo,
  input rows), `tests/hookshot/module_test.cpp` (the call site, `menu_up = MenuLetsGo(menu)`, Follow's store,
  OurInputOff).
- **Default:** the host's row "World never pauses" stays on by default (`lichii/hook/coop_pause_world_mode.h`, owner
  2026-11-29); nothing new to switch.

### The session ends under an open menu (fix-join-inside-black-0152, 0.15.2)

The game takes the + / - menu's open hold (`0xba597383`) once, when the menu opens; going from the - menu to the + menu
through the tab strip is the same menu. A session that ended there (Stop hosting, Leave, the host gone, the setting
turned off) or a fallback used to forget the hold it had let go: the world ran on under solo's menu, and a Title Screen
answered in that menu, by hand or by the next join's own way back, never came (black for good). Now `SettleMenu` puts
that hold back at the next screen update, only while the tab strip reads open, and it is the menu's own again: its close
lets it go. A menu that was closing gets it given back by `TitleHold::After`. A session lost after Title Screen was
answered keeps the hold until the title is made. A session's System page with no hold in force at all takes the menu's
own, whoever let it go.

### System's questions hold the world (fix-title-stuck-session-world-0144, 0.15.0)

**Why.** In a session with "World runs in menus" in force the + menu's hold is let go, so the world ran under System's
question too. With Link still on the save's load spot, Title Screen -> Title Screen showed the game's load screen and the
scene was never deleted: black for good (keep-ip29-title T2/T3; the Trial's Start run with both players unmoved). With
the world held (solo, the same spot) the title came. Which game wait it is is not proven (an actor made and deleted in a
loop by the running world, or an event asked again under the menu); the fix removes the running world from under the
question, the state the game was made for ('title: pause as the game does' above, begun at the question instead of at
the load). Since v0.14.0 (the menu holds let go); a live player bug, silent in auto reports.

**fix-title-stuck-root-0144** (reports/rca-title-stuck-hold-fails-0144.md): the hold above is the right mechanism (engaged
and 5 s old, the title came 3 of 3) but it failed twice: the module lost its let-go state under the open menu (one
update that read no menu kind), so there was nothing to take; and our Trial drive answered 0.3 s after the take while
the game's re-make loop (Npc_Kokiri_006_Child, Npc_Fairy, Npc_Equipment_001 on the start spot) still ran, then the
30-update guard let the hold go again. Every FAIL had that loop running at the answer; every PASS had it quiet.

**The rule** (`coop_pause_world.h` TitleHold, TakeBack, HoldPending, AnswerLine; `coop_pause_world_module.cpp` OnScreen;
`coop_hookshot.cpp` gives OnScreen its Reads: our drive's phase, the title up, actors made lately, the strip's reads):
- Our drive = solo's menu: while a to-title drive of ours is on (`CoopPauseTab::ToTitlePhase` >= 1, from before its
  + press: Trial kit / again / back to title, a join with a file loaded) the gate lets no menu hold go, so its menu opens
  held as in solo and nothing needs taking. A drive that gave up with the menu still open: the normal plan lets go again.
- Latch (TitleHoldNow): on at the System PAGE (`kHoldAtSystemPage`, page 5 with the pages open) or while a System question
  (UISystemWindowScreen updated in the last 400 ms, QuestionSeen) is up, with the + / - menu in front. Every question
  counts (Title Screen, Load, Save, Reset). A yes stays latched (the pages in state 3, or no pages update since the
  question) through the tail. No: the pages update in state 2 at least twice after the question's last update
  (PagesSayNo); the latch goes and the page asks no more until it is left, so the world behind moves again at once.
  Leaving the System page, another kind in front, no menu past the tail, or Plan kIdle: off.
  The page asks only once the menu had its release (PageAsks: not in the update a menu is first seen, and after a hold
  was let go; an event's menu or our drive as before), so a menu the game reopens straight on System releases first.
  A question answered No (or a yes whose menu stayed open) is spent (QuestionSpent) through its close fade: only a new
  question or a new answer press asks again; in its close fade (latch off) an A is not kept (QuestionWaits): it goes to
  the game, which opens the question anew, and the module re-asks it latched and held.
  The game's reopen (ReopenSeen): a + menu the game brings back after closing it itself (the stamp: its pages in state
  3, latch on or off, or the latch gone with the menu; no title, drive or trip end since; within kTripMaxUs) is the
  SAME menu and game pause, however long kind read none (a Save keeps one pause over close, save screen, reopen; it takes
  no hold at the reopen): page spent, latch off, our takes back, the let-go state and keys kept (Reopened, not MenuUp).
  Only the + menu's own pages opening again (state 0 / 1) are the reopen; a kind edge never is: the close fade's kMenu
  read, early or after the pages went quiet, is the closing menu (a Title Screen yes keeps its latch and takes through
  it), and while the stamp stands a fresh + menu waits for its pages (no MenuUp). At the reopen the menu counts as let
  go only if the game took no hold (its Save); a player's new + within 20 s has its hold released first, as usual.
- Gate: with the latch on (or our drive on) no menu hold goes, PostGamePause's tail included.
- Take (Plan::kTake): EVERY key this menu let go is kept (LetGo adds, never replaces: the + menu's open hold and the
  question's) and each one that reads 0 is taken back, one per screen update: count 0 -> 1, then the manager's notify
  (manager +0x48, vtable slot 0) with (sub, key, 1), every read first; once per latch / question (never 2). Line: `coop:
  pause world: menu hold N key 0x..: count 0 -> 1 (System's question): taken back`.
- A "no menu" read under the open menu shorter than the tail (1 s) keeps the let-go state, the keys and the episode;
  only a menu up after none for longer than the tail starts again. Said once a menu: `coop: pause world: menu kind read
  none under the open menu (strip state S seen N ms ago, menu_open M, pages state P seen N ms ago): let-go state kept`.
- Order (fix-title-stuck-quiet-0144): the answer waits, for 2 screen updates in a row, until (1) every key this menu
  let go reads held, (2) HELD FLOOR: they have all read held without a break for at least 1 s (`kHeldFloorUs`; a break,
  the latch off or a new menu starts it again; with nothing let go, our drive's menu held from its open, it counts from
  the latch's first update), and (3) no actor was made in the last 1 s (`CoopObjects::MadeLately(kQuietMs)`). The floor
  decides (the re-make loop stops at the hold at once); the count only catches "keys held but the world still makes
  actors". The count is always on: the share scan (`Objects::Collect`, every 2 frames in a session) diffs the live
  actor list against its last good scan (`coop_made_diff.h`; a first scan, a scan more than 500 ms after the last or
  in another scene only seeds), so a player's game and a test kit with `LICHII_COOP_DEBUG_OBJECTS` take the same path. Both askers wait: the player's A on System's buttons
  and on its question (CoopSceneFlow::KeepMenuPick's second reason, hold_pending) and our drive's answer. 8 s at most
  (`kHoldPendingMaxUs`), then it passes; phase 1's honest cancel and the answered-no-title line stay the net. The
  drive's wait does not use up its own. Under our drive the menu is held from its open, so its wait is normally 0.
- Phase 0 line at every answer to System's question (pad or drive), only with the latch on: `coop: pause world: title
  answer: keys let go K.., held K.., held for N ms, actors made in the last 1 s: N, drive phase P, waited N ms` (and
  `(the 8 s cap passed: ...)` when it passed unheld).
- Holds we took are ours until the trip is over (no 30-update guard): the title up (then each one still held is let go),
  our drive ended with no title (gave up, left with no title, dropped), or, with no drive, 20 s (`kTripMaxUs` = the
  drive's kAnsweredMaxMs) after the latch and the menu went with no title, only after a yes (its button, or an A whose
  button was not read), so a cancelled game is playable; with no answer (the game shut the menu) or No: at once when the
  menu is gone. Line: `coop:
  pause world: the hold taken back at System's question (key 0x..) is still held, the trip over (...): let go`.
- Picture and input: under the latch the picture stays as while the world ran (panes hidden, the layer on: a still,
  sharp world behind the dialog, no blur, no pop); our Link's input stays off. The restore at the menu's close is unchanged.
- Option off, solo, co-op idle, the 0.12.0 fallback: none of this runs (nothing was let go, no latch, no answer line).
- The answered-no-title line adds 'actors made in the last 5 s: N' (the object walk's '+' lines) and 'title hold: on/off,
  taken yes/no'.

**Tester's result:** not yet run (T2, T3, T4 No, T5 solo; keep-title-hold/).


## Events stop only their own cast (design-pause-run-v2, 0.13.2)

The owner (2026-12-03): "I actually want the game to not pause at all in multiplayer", and "Navi hint should not pause
the game either. Nothing should." So in a session with the host's row on, when a player talks to someone, reads a
sign, shops, gets an item, hears Navi or watches a cutscene, that player's part plays as the game stages it (camera,
text, Link's scripted moves, the skip button), and everything else (enemies, other players, platforms, timers, the
day) keeps moving on every screen. Solo, co-op idle and a host with the row off: events pause as in the original game.
Design: `reports/design-pause-run-v2.md` and its appendix in the coordination folder; the reading behind it:
`reports/pause-v2-p0.md`.

### Two stop systems

The game stops its world in two ways (read from main build `e0f3ccfaf50065ae`, romfs 1.1.1):

- **(A) The pause manager's named holds** (the table at the top). Menus, the ocarina, Game Over, warps and scene loads
  ask for them through their Sequence graphs. Phase 1 and 2 above let the menus' holds go.
- **(B) An event's "non-member pause".** No event graph asks for a hold (`Event`, `BeforeEvent`, `AfterEvent`,
  `NaviHintEvent`, `MenuToEvent` have no `SeqOneShotRequestPause`). Instead each event row (RSDB `EventSetting`, 2380
  rows) names a setting list whose `NonEventMemberPauseType` says what happens to every actor that is not in the event:
  `None` (479 rows: the game's own "world runs" events, such as townspeople talking near you), `AllPause` (1643 rows:
  talks, signs, chests, shops, Navi, item gets, boss deaths, minigames), `AllPauseAndObstacleHide` (the story cutscenes,
  which also hide what is in the way) and `AllPauseAndAllHideThoroughly` (3 rows: `Dm_Ending_0000`, `Dm_Kokiri_0090`,
  `Dm_SageRoom_0027`).

System (B) pauses one actor at a time with f_800c6740 `(actor, kind)` (and its quick form f_800c66a0): it sets bit
`kind + 10` of actor +0x30, and the actor stops running (state 5). Six kinds exist. Two of them are the event's:

- **Kind 0**: the event manager's walk over the actors, f_80f66e20, calls it at 0x80f67184 for every actor with no event
  in its event component and no opt-out. Every `AllPause` and hide type uses it.
- **Kind 4**: only the "hide thoroughly" type. An event begin callback (f_80badf90) pauses its component's actor list
  through a thunk that ends in `b 0x800c6740`; the call returns to 0x80bae068.

At the event's end the game un-pauses with f_80412e10 `(actor, mask)`, which returns at once when the bit is clear. No
kind 0 or kind 4 caller reads the pause function's answer.

### The gate

Patch 0067 (`hookshot/patches/0067-coop-event-pause.patch`) wraps both functions: wrap 43 = main+0xa6740 (f_800c6740),
wrap 44 = main+0xa66a0 (f_800c66a0). The wrap body is `hookshot/src/coop_event_run_module.cpp`; the decision is the pure
`CoopEventRun::EventRunPlan` (`coop_event_run.h`). Each pause request is checked in this order, and the first test that
matches lets the game's pause happen:

1. The host's row is not in force (one atomic read of `CoopPauseWorldMode::InForce`: solo, co-op idle, row off). This is
   the only cost solo pays.
2. The kind is not one the event run refuses: anything but kind 0, and kind 4 from any place but the hide-thoroughly
   callback (seven other callers pass a kind read from data). Kinds 1, 2, 3 and 5 are always the game's.
3. A scene load is in progress (`CoopNativeUi::SceneLoading`).
4. A kept event is running (the table below).
5. The actor is a member of the event (the walk's own test: `[actor + 0x270] + 0x88`, its table at +0x18, any of the
   four event slots +0x10 / +0x48 / +0x80 / +0xb8 set). A read that fails counts as a member: we never refuse on a
   wrong read.

Otherwise the pause is refused: the game's function is not run, nothing is written, and the actor keeps running. Its
release at the event's end is then a no-op (the bit is clear). Everything else of the event is the game's: its members
stay in their event state, and the hiding of the hide types is not a pause kind, so what the scene hides stays hidden
(it keeps moving, unseen).

**The refused set** (`lichii/hook/coop_event_refused.h`, header only, used by the module and the hook). Each refused
actor's address is remembered for the event's length (a locked set, at most 4096; when full nothing is added and
those actors are treated as before). The set is cleared when our Link's event ends, when a scene load begins and when
the row leaves force. It is the one source for "this actor is not in our event": see [objects.md](objects.md),
"Waiting for our event". The release side never uses it.

### Kept events

Some events must keep the world stopped because a scene is being swapped or there is no session world. They are
matched EXACTLY (never by prefix) on the name of the event request the game took (Hookshot's request wrap 3,
`CoopEventRun::NoteRequest`), 24 names in `CoopEventRun::KeptNames`: Game Over (`DmF_SY_GameOver`,
`DreamWorld_GameOver` and the minigames' Game Over rows), Farore's Wind (`FaroreWind`, `FaroreWindArrive`), the
opening's load (`Opening_LoadingKokiriForest`), the title (`TitleEventBase`, `Title_Background`, `Dm_Title_00x5`) and
the credits (`Dm_StaffCredit_0000`, `_0005`). `Delayed_GameOver` is not in the table: its type is already `None`.

A kept event keeps the game's pause for its own length (`CoopEventRun::KeptLatch`): from the frame its request is taken
until another request is taken, or until the event it started has run and ended outside a load (the credits' and the
title's own scene changes do not end it). If no run is ever seen, the latch ends at the next load's end or after
30 s, and the log says so once. While a kept event is latched every pause request passes through, members and
non-members, and the game runs that event exactly as in solo.

If an event breaks when the world runs (a script that needs a frozen world), its name goes in the kept table: one line,
same mechanism.

### A map change asked under a menu

While the world runs under a menu, the game's map change event (`Dm_SY_BancChangeGo`: a loading zone, Longshot's
teleport) is refused at the request (`CoopPauseWorld::RefuseMapChangeUnderMenu`, the request wrap answers "not taken");
a loading zone asks again while Link stands in it. Longshot's teleport (its Cheats page, the control `teleport`, the
play-test `warp` with no entrance) asks once more 1.5 s later and is then dropped: ask it again once the menu is shut.
Our own askers never ask under a game menu (`local.menu`): `/teleport` and a map ask (`MapAsk`: the Trial's
arena, a carried player's map change, the play-test `warp` with an entrance) wait for it, 5 min at most (the Trial's
arena ends sooner: its own limits, 30 s once asked and 90 s for the gathering, count under a menu too), and
the down-but-not-out respawn's entrance change is not asked there (the respawn falls back as for any failed move). Run under the open menu it ended
in about 1 s with no load, and the player was left on a black screen with no position (NEXT2-101, an adult teleport
from the Fire Temple with the Multiplayer > Game rules > Difficulty page open). In solo the menu's hold keeps such an
event waiting until the menu shuts. Log: `coop: pause world: the map change event Dm_SY_BancChangeGo is refused while
the world runs under a menu`.

### What still stops a player's world in a session

Scene loads, warps (their stop is the load: `WarpPause`), room resets, Game Over, Farore's Wind, the title and the
credits. These stop only that player's game; the others never stop. Pause kinds 1, 2, 3 and 5 are not the events' and
are left to the game.

### Our Link while an event holds him

- **He cannot be hurt or pushed** (the owner's question 1, recommended answer built: "I am safe until it ends"). One
  writer for Link's invincibility: the downed system's. `lichii/hook/coop_event_shield.h` gives
  `LinkShielded(in_force, gate_live, our_link_in_event)` with a 0.5 s tail (`kTailMs`) after the event lets him go, so
  a hit already flying does not land on the first free frame. `coop_dbno_game.cpp` Frame sets the want and
  `coop_dbno_body.cpp` (Crawl::Next) holds the same no-reaction key as a downed Link (`lying || shielded`). Solo or row
  off: the bool is false.
- **What the others see.** `PLAYER_STATUS` still carries `in_cutscene`; the bits sent did not change. With the row in
  force, a 0.13.2 game reads `in_cutscene` as "cannot be hit" only, not "his world stands still"
  (`coop/host/sampler.hpp` `world_stopped_bits(mask, in_force)`). `paused`, `loading`, `in_menu` and `dead` keep their
  meaning. So a player in an event keeps leading and following lifts (`coop_objects.cpp` kCounterAway, the one rule
  that read `in_cutscene` as a world stop). Unchanged on purpose: he is not a PvP, lift or form-hit target, a downed
  player in an event is not revived (`coop_dbno_body.cpp` UnseenWhy), his puppet stands as his Link does, and shared
  story starts in our own game still wait for our own event to end (the game runs one event at a time). The server's
  boss hand-over from an owner in a cutscene needs the boss to stand still for 3 s, which a running world does not do.
  A 0.13.0 game in the same session still treats `in_cutscene` as away, as before.
- **Shared actors near him.** An actor the gate refused follows its owner at once (kills, hurts, places, animations),
  is never claimed by our event, and a boss whose every actor of ours was refused keeps its fight on its owner's
  changes (`coop_boss_game.cpp`). See [objects.md](objects.md), "Waiting for our event".
- **The day runs on.** See [time.md](time.md), "Events in a session".

### Log lines

- `coop: event run: the first non-member pause refused (type 0/4): events stop only their own cast while the host's
  World runs option is in force` (once a session).
- `coop: event run: <event> type 0: <n> non-member pauses refused (actors kept running), link shielded <0/1>`, with
  `(<k> of kind 4, hide thoroughly)` when any (once per event name per session).
- `coop: event run: other pause kind <k> from main+<where> (the game's pause applies)` (once per kind).
- `coop: event run: kept <name>: end not seen, latch by load/30 s`.
- `coop: objects: our Link is in an event: <n> actors the game left out of it follow their owners`.

### Tests

`tests/hookshot/event_run_test.cpp` (the plan for every input, the member test with failed reads, the 24 kept names
and non-prefix misses, the latch, the shield and its tail, the hide types), `tests/hookshot/module_test.cpp` (patch
0067: the wrap rows, the in-force test before any read, no write, one shield writer), `tests/lichii/event_refused_test.cpp`,
`tests/lichii/guard_test.cpp`, `tests/lichii/time_test.cpp`, the sampler and objects tests, and
`tests/hookshot/pause_menu_test.cpp` (the row's name and help).

### Not proven (found by play)

- An event whose script expects a frozen world (a chest dropping where an enemy now walks, a boss death with its adds
  alive, a minigame). The per-event log line names every event that ran with actors kept running; one that breaks goes
  in the kept table.
- That the walk never pauses an actor an event waits on (the Deku Scrub talk of issue 144 is the check; see
  [objects.md](objects.md)).
