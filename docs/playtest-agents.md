# For agents: play-testing the game with the kit

For an AI session (or a person) that was handed **running test games** with the play-test bridge on. It says how to
start, drive, read, shoot and replay, which tool does which step, and what you may write down for the next tester. This
is the one page of instructions for a tester; how the bridge and each tool work is in [playtest.md](playtest.md).

A coding session never starts games itself: the maintainer's test lane holds the two test copies, and only a run the
maintainer gave you may start them ([playtest.md](playtest.md), "On a test lane"). If no games are running, you
cannot play-test: write the check down in the pull request's "Check in game" list instead ([AGENTS.md](../AGENTS.md)).

## The hard rule

**Nothing that came out of the game goes into the repository, an issue or a pull request.** That includes
screenshots, game logs, saves, extracted data and builds. Screenshots and logs stay on your PC (`<log dir>/shots/`,
the session folder). What you may commit is information about the game (a position, a menu path, a flag name) and
calls you wrote. `tools/check_content.py` enforces it and must pass; never bypass it or the git hook.

- A log goes to the maintainer only through the `/bugreport` command on the Squadala! Discord, never as an
  attachment on a public issue or pull request ([setup.md](setup.md)). `check_logs` masks lines for you to quote;
  `log` is raw: never paste it.
- Never write an address, IP address, user name, password or local path from a run into a file, an issue or a commit.
- A run writes into the working folder by default (`playtest-logs/`, `shots/*.png`, `calls.jsonl`, `.mcp.json`, a
  `sessions/` folder). `.gitignore` and `check_content` keep these out, but do not rely on them: put `--log-dir` and
  `--session` outside the repository when you can, and **add only your `tools/playtest/` file** (`git add
  tools/playtest/...`), never `git add -A` or `git add .`.

- **Never edit the mod's source during a test run.** Report; do not fix. Fixing is a separate session, so a test run
  cannot quietly hide what it was meant to catch.
The scenarios are in [tests/scenarios.md](../tests/scenarios.md). Everything in [AGENTS.md](../AGENTS.md) still holds.

## 1. Start

1. **Check the setup.** `python -I tools/autotest/kit_doctor.py --lane N` prints one `OK`, `WARN` or `FAIL` line per
   check and changes nothing. Fix every `FAIL` first ([playtest.md](playtest.md), "Kit doctor").
2. **Start the games** (maintainer's lane): `python -I tools/autotest/live.py start --playtest --lane N --session DIR
   --server coop_server.exe`. It plays each game's boot script (a warp past the title), leaves both games open and
   starts the watchdog that ends the session after `--max-minutes` (30) or `--idle-minutes` (10) without a tool call.
3. **Connect the tools.** `python -I tools/autotest/kit_doctor.py --write-mcp .mcp.json --lane N --session DIR
   --log-dir LOGDIR` writes one MCP server per game (`oot-p1`, `oot-p2`) from the template, plus `oot-playtest` for the
   session. Register them before your session starts (`claude mcp list` shows `Connected`). All servers share one
   `--log-dir` and one `--session`.
4. **Hold every game first.** Call `get_state` on each game before anything else: a game whose tools you never called
   still runs in real time. After that **the games are paused between your calls**: nothing happens unless you act.

## 2. Which tool for which step

A tool does the step: use it. Do not write stick scripts, sleep loops or log searches of your own around the bridge.
A tool fails: read the whole message (most name the next step), try once more after changing something, and say in your
report which tool failed, with what arguments and the message. Every tool's arguments are in its own description; the
details are in [playtest.md](playtest.md). A test (`tools/autotest/tests/test_playtest_tool_page.py`) fails when a
tool has no row here: add the row with the tool.

### One game (`oot-p1`, `oot-p2`; in `oot-pair` with `player`)

| I want to | Tool |
|---|---|
| see the whole situation as short text | `look` |
| read the exact state, or only what changed | `get_state` |
| see the actors near Link | `get_world`, `get_actor` |
| read a flag | `flag_read` |
| read the texts the game showed | `get_text` |
| take a picture | `screenshot` |
| take a picture with co-op's menu pages or name tags in it | `screenshot` with window: true (the game's window from the screen; Windows, the game not covered) |
| pick a row of co-op's menu by its name | `menu_row` with row: the name (open the menu with `menu` first) |
| read the co-op log, find what went wrong | `log`, `check_logs` |
| know the run is still sound | `session_status` |
| let the game run, or wait for something | `step`, `step_until`, `wait_until` |
| hold the game or let it run free | `pause`, `resume` |
| set a whole test start up in one call | `setup`, `preset` |
| get one item, set one flag | `give`, `flag` |
| be somewhere | `warp`, `place` |
| get from the title into play | `boot` |
| set the time of day | `set_time` |
| save a test point and come back to it | `save_point`, `load_point` |
| walk, turn | `walk_to`, `go_to`, `go_to_actor`, `face` |
| keep a walked route for the next tester | `record_route` |
| climb, move a block, jump off an edge | `climb`, `push`, `jump` |
| swim and dive | `swim`, `dive` |
| ride Epona | `mount`, `ride`, `dismount` |
| press buttons, type, play a song | `press`, `type_text`, `play_song` |
| talk, open a chest or door, use an A prompt | `talk`, `open`, `interact` |
| fight | `fight`, `attack`, `shoot` |
| send Phantom Ganon's light balls back with the sword (Ganondorf: the test `hit`, the ball still hits Link) | `return_balls` |
| shoot a boss part that moves (Bongo's hand, Morpha's core, Gohma's eye: the test `hit`, the shots missed in the game); take a Twinrova beam on the shield; bomb King Dodongo's inhale | `shoot_moving`; `reflect`; `bomb_mouth` |
| use an item | `assign`, `use_item` |
| hold the shield up at an enemy | `guard` |
| go back to the title screen | `to_title` |
| damage an enemy or Link | `kill`, `hit`, `hurt` |
| change what Link wears, open co-op's menu, chat | `wear`, `dress`, `menu`, `chat` |
| compare the shared flags of the games | `checkpoint`, `desync_check` |

### Both games (`oot-playtest`; the players are `A` and `B`)

| I want to | Tool |
|---|---|
| see both games in one call | `brief`, `state` |
| compare where actors stand in both games, read at the same moment | `compare` |
| play input in both games at the same moment, or in one | `both`, `act` |
| remember a point in both logs and read what came after | `mark`, `lines` |
| wait for a log line or a state | `wait`, `wait_log` |
| see map loads, events and flags as they happen | `watch` |
| wait real time (while the server is down) | `sleep` |
| put both players in a fight or a place in one call | `arrive` |
| take pictures | `shot`, `shots` |
| compare the shared flags | `checkpoint`, `desync_check` |
| find what went wrong in both logs | `check_logs` |
| drop a player out, bring one back, stop the server, add a third player | `quit_game`, `relaunch`, `server`, `client` |
| send one of Longshot's own control requests | `longshot` |

Known faults: changed and not
yet run in a game: `arrive`'s boss life step, `compare` with a boss in the room, `wait` seeing a received chat
(the log line `chat line received`) and `preset` in `oot-pair` with no `player`; if one fails, read the life or
the actors with `look` on both, take a picture for chat, and set one player at a time.

## 3. Drive

- Set a test up with `warp`, `place`, `flag` and `give`. Do not walk across Hyrule. `warp` in free play goes by
  Longshot's teleport (a map of its list, no entrance); for an entrance or another map, start the session with a boot
  script that warps.
- Move with `walk_to x z` (short legs, a clear line: it does no pathfinding), `go_to_actor id name`, `press`. After a
  `warp`, `step_until "event == false"` instead of a `step`, `get_state`, `step` loop.
- Climb, push and jump with `climb` (ladder or vines, to a height), `push` (a block, a distance or steps, `pull` too) and `jump` (run off
  an edge toward a point). `push` holds A to grab the block first. Fire with `shoot item` at an `id` or a point: it
  turns the view with a stick until the target is under the reticle, as a player aims, and says `not aimed` (no shot)
  when it cannot; `hit`, `miss` or `not fired` comes from the target's life and the ammo (`assist` only nudges a shot
  that was already within 4 degrees and 0.5 m). `shoot` with `on_log` holds the drawn shot and lets it go when the co-op log
  writes that text (plus `delay_frames`): use it to fire at a boss's own move. `to_title` takes a game back to the
  title screen. `place` and a setup's `place` are written once: after a death call `place` again. A `give` needs any
  text box closed. `quit_game` also closes an attached session's game (`kill` cannot). Link turns with the stick, never by a written yaw. Each says why it
  stopped (`stuck`, `not climbing`, `slipped`, `respawned` ...).
- Act with the helpers: `attack`, `face`, `talk`, `open`, `use_item`, `kill`/`hit` (the **name** from `get_world`, and
  the `id` when there are several). `hit` with `real` (script `hit NAME N real`) goes in as a hit record through the
  game's damage step, as another player's hit is replayed, so a boss's own hit reaction runs (Phantom Ganon's phase
  change); a plain `hit` is given straight to the Life step and stops at the boss's life stops.
- Hold the shield up at an actor with the script line `guard NAME TICKS` (`live.py do`, for set-up: the MCP `act` refuses it as it does `face`, a written yaw): Link is turned to the
  nearest actor of that name in the world list, then ZL is held for TICKS, the game's own lock-on and shield (the
  Mirror Shield up at a boss beam). `guard NAME` alone only turns him.
- Talk with `talk`: it reads the speakers and the reply buttons and presses A to the end. When buttons show and no
  `reply` is left it stops and lists them: talk again with `reply` (a text, or a list in order) and the `since` it
  gave. `boxes` hold each box's words (the markup cut out, kept in `raw`) with its speaker; `get_text` reads the texts the game set since a `last`. Both need a game built with patch
  0041 (`hooked` true); without it `talk` presses A once and says so ([playtest.md](playtest.md), "Text boxes").
- Fight with `fight id name`: it walks up, locks on (`ZL`), slashes (`Y`) and guards (`ZL` alone) until the enemy's
  life is 0, Link is low, or the frames run out, then answers `dead`, `gone`, `low`, `stopped` or `alive` with a `look`.
  It stops (`stopped: event`) during a cutscene and presses nothing: wait it out first (`step_until "event == false"`;
  a dungeon's title card after a warp is one). Then `desync_check` and look in the other game. A boss that needs a stun first (Gohma: a Deku Seed in her eye) needs
  `use_item` before `fight`.
- **A carried player falls into a void** (recipe, not yet run in a game). Warp both to `StalfosStage` (a bridge over a
  void: y is about 46 on it, and a fall there has been seen at 70.5, -62.3). `arrive` or `place` both on the bridge near
  (57, 46.1, -62.7), let A lift B (`press` A beside B; the log says `our Link lifted`), then on A `place` 70.5 46 -62.3
  or `walk_to` it. Step both games together until both stand (`wait_until` on_ground). A held Link's own void-out is
  skipped while held (log: `our held Link's own PreAbyss ... not taken`), so B falls out only once let go. **Never
  `warp` while a Link falls**: the loading screen stayed black once.
- **A player holds a pot when a boss intro starts** (recipe, not yet run in a game). `preset` before-phantom-ganon on
  both. A: `place` 15.7 88.1 -38.3, `get_world` for `Obj_Pot_A_02` (two stand at 13.75 and 15.68, 88.03, -39.5),
  `interact` with one, `screenshot` to see it in A's hands. B then starts the intro as usual: B `place` 0 59.5 -39.4,
  `press` A at the door, `place` 0 74.7 -61. If A is not taken into it from up there, `place` A at 0 59.5 -39.4 with the
  pot and go in the same way; look again that the pot is still held before the door. `shots` of both during the intro.
- Let the other game run (`step 30`) after an action that should sync: a held game receives nothing.
- Stuck? Try the data first ([tools/playtest/data](../tools/playtest/data/README.md): known stuck spots and how to
  get round them). If a step fails twice the same way, stop, write down what you saw and go to the next goal. Do not
  retry for ever, and **never edit the mod's source during a run**: report, do not fix. A fix is another session.

### Things that trip a tester

- **Start from a save that fits the test.** A puzzle, block, chest or door test needs a save in which that dungeon is
  not done yet. In a finished dungeon a push block loads on its answer spot (in the Deku Tree basement the flag is
  `InsideTheDekuTree_Level_RoomH_ClearBlock`), chests are open and there is no prompt. Setting the flags back by hand
  is not enough: on 2026-12-22 the block then stood at its start and "Grab" still did not come, with co-op on or off,
  while a save from the start of the dungeon gave it at once. Use such a save in both games, and read the
  flags of the puzzle with `flag_read` before you call a missing prompt a bug.
- `push` was run in a game on 2026-12-22 (the Deku Tree basement block, push and pull, both players). One step moved
  that block 1.5 m, not 0.75 m: read where the block stands after it.
- A chest offers "Open" only from its front. No prompt from one side: try the others.
- A `warp` asked while a talk is open waits for that event: the game takes the scene request only after it ends, so the
  call answers `timeout` with `event` still true, and no press reaches the game during it. End the talk first (press A
  or B until `event` is false), then warp.
- `warp` takes a real scene name (`Market_Child`, not `Market`). In free play it goes by Longshot's teleport: maps of its
  list, no entrance. An entrance or another map answers `not_in_event`: restart with a boot script that warps there.
- The pause menu's Key Items and Threads of Time tabs read `???` until the save has a key item and the owl's flag
  (`UI_IsFinishChallengeMenuOpenEvent`): the game's own masked tab ([game-ui.md](game-ui.md), "The tab strip"), not
  missing text. For the tab names set the flag and `give` `PouchData.Item_PocketEgg.StockNum`, `Item_OddMushroom`,
  `Item_Stone_Forest`, `Item_Ocarina_Fairy` and `Item_Medal_Forest` (all five, the same `PouchData.<item>.StockNum`
  form). Zelda's Letter alone leaves the tab `???`. In a session the flag is shared, so the other game follows.

## 4. Read state

- `get_state`: scene, Link's place `[x, y, z]` in metres, facing (0 = +z, 90 = +x), life, event, loading, the A
  prompt, `room` (a dungeon room, guessed from the puppet pack's rooms table) and `body` (child or adult, from our Link
  actor: trust it over `age` right after an area change). Pass the last `state_id` as `since` and only what changed
  comes back.
- `get_world [kind] [within_m]`: the actors near Link (enemies, chests, doors, switches), with an `id` you pass to the
  helpers, solo too (`solo` true: there `kill`/`hit` take the name only). An empty list with a `why` is not "nothing
  here".
- `check_logs`: the oracle for "did anything go wrong": flagged `coop:` lines, **masked**. A clean verdict is not proof.
- `session_status`: is the run still sound (bridge connected, session not ended, both games alive).
- Pos and facing are the game's last running snapshot: after steps on a held game they can be old
  (`snapshot_stale`); read `get_state` again after a `step`.

## 5. Shoot and compare

- `checkpoint TAG` on **every** game with the same tag after each action that should sync, then `desync_check`. A
  `live` difference counts after two looks 60 frames apart ([playtest.md](playtest.md), "What `desync_check` compares").
- `screenshot` only when the picture matters (a puppet, a door, a chest lid). Anything you can see is proven by a
  shot, never by flags alone. The shot stays on your PC; name its path in your report.
- A bug report has: the scenario, the steps (the tool calls), what was expected, what happened, the first tag where
  the games differ with each game's frame, and the shot paths. Quote only masked lines.

## 6. Replay and share

Every kit call is written to `calls.jsonl` in the session folder, one JSON line each. Run a log again with
`python -I tools/autotest/live.py replay --session DIR [--dry-run] [FILE]`: looks are skipped, it stops at the first call
that fails. A replay starts from the state the first run started from; a walk may land on other frames.

When a run found a good way to set something up, **save it as a script** for the next tester:
`python -I tools/autotest/kit_library.py save DIR/calls.jsonl --out tools/playtest/scripts/NAME.jsonl --what "..."
--scene Map --start "..." --expect "..."`. Read the file, take out wrong turns, add the expected result.

Positions, routes, menu paths and stuck spots you found go in [tools/playtest/data](../tools/playtest/data/README.md),
one JSON file per scene, with where each number came from.

Both folders, the formats and the check are in [tools/playtest/README.md](../tools/playtest/README.md).
`python tools/autotest/kit_library.py check` reads every file; CI runs it and `tools/autotest/tests/test_kit_library.py`.
Share them like any change: fork, branch, a normal pull request ([AGENTS.md](../AGENTS.md), "How to contribute"). Say
which game version and kit version the file was made with and whether you ran it in a game or only checked it.
