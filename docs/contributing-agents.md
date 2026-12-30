# For agents: from the user's input to a pull request

The parts of [AGENTS.md](../AGENTS.md) you need only for some tasks. Its rules all hold here too.

## What to do with what the user gives you

First look for an existing issue: `gh issue list --state all --search "<key words>"` (or the issues page). Ask the user only for what you cannot get yourself: the co-op version (`VERSION.txt` in their kit), the game version, who hosted, how many players, the steps. Never ask for game files.

| The user gives you | Do this |
|---|---|
| A crash log, a `collect-logs` zip, an error message | Find the matching issue or draft one from the Crash form (`.github/ISSUE_TEMPLATE/1-crash.yml`); tell the user to attach the zip to `/bugreport` on the Squadala! Discord, not to the issue. Find the last co-op lines (`coop:`) before the crash and the code that prints them (`grep -rn` in `lichii/hook`, `hookshot/src`, `coop`). Find the cause. Write a unit test that fails for it, fix, run the tests, open a PR. |
| A desync ("X looks different on the other screen", "the boss is not the same for both") | Look the thing up in [docs/sync-coverage.md](sync-coverage.md): is it shared at all, by which path, is it proven. Read its area doc and the messages it uses in [docs/protocol.md](protocol.md). Not shared yet: that is a feature (next rows). Shared but wrong: find where the owner sends it and where the copy applies it, test, fix. Update its sync-coverage row in the same PR. Draft the issue from the Desync form if there is none. |
| A screenshot, a Discord message, a bug description | Turn it into the facts the Bug form asks for (`3-bug.yml`), then the same as a crash: issue, cause, failing test, fix. |
| A feature idea ("add a /wave command") | Check open issues and [docs/plan.md](plan.md). Find the nearest existing feature and copy its shape (for a chat command: `lichii/hook/coop_teleport.{h,cpp}` parses `/teleport`, its test is `tests/lichii/teleport_test.cpp`, and the Commands page lists it in `hookshot/src/coop_pause_menu.cpp`). A new or changed message goes in [docs/protocol.md](protocol.md) in the same PR. Keep it small and on one topic. |
| A typo or a docs fix | Fix it and open a PR. No issue needed. |
| A question about how something works | Answer from the docs and code; change nothing unless asked. |

If the cause needs a game run to find, say so, write down what to check in the game, and stop guessing.

## How tests and CI run

Full details: [docs/testing.md](testing.md) (CI tiers, automatic tests). In short:

- **Unit tests first.** A bug fix starts with a test that fails for the cause, then the fix. Test names must not contain `;` (CMake configure fails). Run the CMake configure and the tests before you push.
- **CI tiers.** The `Build` workflow runs a small tier on a push to your branch (the `linux (gcc)` job, Python tool tests, Content guard) and the full tier (Windows MSVC, gcc, clang, ASan, TSan, Python 3.10 and 3.12, Longshot Linux) on a pull request into `main`. Do not push needlessly: one push per batch of commits.
- **The Linux gcc job builds the tests with `-Werror`.** Fix warnings, do not silence them. On a branch, let that job finish (2 to 3 minutes) before you call the work green.
- **Changes under `lichii/hook/` or `hookshot/src/`** also need the `linux (gcc)` job's strict compile of the Hookshot module green (step "Compile the hook code": g++-13, `COOP_HOOK_STRICT`, warnings as errors; it runs on every push). It catches errors the plain test build does not (for example string truncation warnings). The Fritchii emulator is retired (0.11.12): no job builds it.
- **Green means finished.** A review OK, or "ready", is only valid on a run that has finished green and ran the tests your change touches. Quote the run id and job. "It will be OK once CI is green" is not an OK.
- **Two-game tests** (`tools/autotest/` scenarios, maintainer only) need the game and run one at a time; the maintainer runs them for your "Check in game" list. Test listeners bind `127.0.0.1` only.

## Where things are written down

- Wire protocol, message types, channels and version history: [docs/protocol.md](protocol.md); code in `coop/protocol/`.
- What is shared between games and what is not, per actor class: [docs/sync-coverage.md](sync-coverage.md).
- Area design notes: `docs/objects.md`, `flags.md`, `items.md`, `dungeon.md`, `dungeons-boss.md`, `world.md`, `spawns.md`, `puppet.md`, `time.md`, `voice.md`, `scenes.md`.
- Game addresses: [docs/addresses.md](addresses.md) first; the code that uses them (`lichii/hook/*.h`, `coop_sites.h`, `coop_game_scan_patterns.inc`) and the area docs hold the layouts and the reasoning. Game builds and signatures: [docs/game-builds.md](game-builds.md).
- What is done, open and waited on: [docs/agent-state.md](agent-state.md). What the test-kit work learned about the game (offsets, behaviour found in runs): [docs/agent-handoff.md](agent-handoff.md).
- Longshot module and patches: [docs/hookshot.md](hookshot.md). Plan: [docs/plan.md](plan.md). Known issues: [docs/known-issues.md](known-issues.md). Tests: [docs/testing.md](testing.md); live two-game play-testing: [docs/playtest.md](playtest.md).
