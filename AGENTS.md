# Guide for coding agents

You are an AI coding agent and someone has handed you this repository. This page tells you what the project is, the rules you must never break, and how to turn your work into a pull request. Read it all before you change anything. Humans: the same rules are in [CONTRIBUTING.md](CONTRIBUTING.md).

## The hard rule (read first)

**Nothing that came out of the game goes into the repository, an issue or a pull request.** No game files, keys, firmware, saves, extracted data, shaders, shader caches, audio, movies, screenshots of the game's files, or builds that contain any of them. Only information about the game goes in: addresses, offsets, hashes, short masked instruction signatures made by `tools/game_scan` ([docs/game-builds.md](docs/game-builds.md)), and code we wrote.

- Never ask the user for game files, keys or firmware, and never accept them. If they paste or attach one, do not read it into the repository; tell them it cannot be used.
- Logs: a zip from `collect-logs.cmd` is already masked, but it goes through the `/bugreport` command on the Squadala! Discord (https://discord.gg/GwtRKAqng5), never as an attachment on a public issue or pull request ([docs/setup.md](docs/setup.md)). Still, never paste addresses, IP addresses, user names or passwords from a log into an issue, a commit or a pull request. Quote only the lines you need, masked.
- `tools/check_content.py` enforces this. It must pass. Never bypass it or the git hook (`--no-verify`).

## The UI rule

**Every co-op screen, menu, tab, notice, name tag and HUD piece is built from the game's own UI: its Layout panes, buttons, textures, fonts, icons and sounds, through the game's own UI system.** No hand-drawn UI: no rectangles, lines, bars, circles, boxes or panels drawn by our code (Dear ImGui or any other drawing), and no pictures we made. The game's assets are read from the player's own game at run time (never committed; see the hard rule above).

- Everything fits on screen: no row hidden below a scroll, no text cut off, nothing off the edge. When a list is longer than the screen, it pages (the game's own page buttons), and Back is always in view.
- It looks and behaves like the game's own menus: the game's focus frame, move and decide sounds, A to pick, B to go back one step.
- A pull request that adds a drawn shape or a screen that does not fit is sent back in review. Name in the pull request the game pane or texture each new UI piece uses.

## How we fix and build things

These are the project's standing engineering rules. A review sends a change back for breaking one.

- **Root cause, every related case.** No band-aids. Find the real cause and fix it there, then search the code for the same pattern (other bosses, enemies, scenes, flags, platforms, code paths) and fix every case that shares it, not only the reported one. In the PR say what the root cause is, which related cases you found, and how each is covered. A symptom patch, or a missed related case, is sent back.
- **Solo must work.** Anything that is not inherently multiplayer must work with co-op idle (no host, no join): settings, Customize, the Mods tab and mod loading, solo difficulty options, story and save fixes. Test and say in the PR that the idle path still works.
- **Native to the game.** Do it with the game's own functions, actors, flags, animations and assets, through the hook layer and our module. No poking game memory from outside, no copying state, poses or pixels to fake an effect. Name the game functions you used in the PR. Keep patches to the recomp small and generic; features live in the module.
- **A remote action must look like the real one.** When another player hits an enemy, opens a door or lifts a platform, your screen shows what a local action shows through the game's own path: the enemy flinches, the hit flash, sparks and sound play, the health bar changes. A remote hit that is silent or invisible is a bug.
- **Screenshot proof for anything visible.** A log line only proves a message was sent. For anything you can see (platforms, doors, actors, items, HUD, other players, menus), list the visible checks under "Check in game" in the PR; the maintainer's in-game run takes the screenshots on every game concerned. Do not call it proven from log lines.
- **Nothing sent to Longshot.** Our builds never send crash reports, telemetry or performance statistics to Longshot or anyone else, not even opt-in. Players report problems through the Squadala! Discord `/bugreport` command and `collect-logs.cmd` ([docs/problem-reports.md](docs/problem-reports.md)).
- **Discord Rich Presence is ours.** When the mod is loaded it always shows the Squadala name, icon and our own status (solo and co-op), replacing the game's own presence ([docs/presence.md](docs/presence.md)).
- **Everything shipped must work together.** A change is checked against what else ships with it: other contributors' features, public and private games, Character Select, colour options, with and without the mod on the other side. Where two pieces clash, add a fix on top; do not drop either.
- **Honest reports.** Say what you ran and what you did not. Never write "fixed" for what only a game run could show.

## Licence rules

- The project is GPL-3.0. Your contribution is GPL-3.0.
- Copy code only from projects whose licence is compatible (MIT, BSD, ISC, zlib, Apache-2.0, CC0, GPL-3.0). Keep its header, credit it next to the code and add an entry to [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- Projects without a licence file (Ship of Harkinian and its Anchor server) and closed projects (the TOTK Online mod): study how they behave if useful, copy nothing, not even small pieces.
- Never add secrets, tokens, passwords or personal data.

## What the project is

Online co-op for the Ocarina of Time remake on PC. Up to 16 players see each other as Link, share progress and fight the same enemies.

- **Today:** co-op runs on [Longshot](https://git.magicbean.dev/MagicBeanDev/Longshot), a native PC recompilation of the game by Team MagicBean, whose changes are being merged into [Hookshot](https://git.notrexed.dev/Hookshot/Hookshot) (NotRexed and contributors). Releases are Longshot only. The emulator (Fritchii) build still exists in the code, but its releases ended.
- **Direction for 1.0:** co-op ships as an add-on module for the recomp (`hookshot_coop.dll`). Patches to the recomp stay minimal and generic (a hook layer: frame calls, input, drawing, memory); every co-op feature lives in our module (`hookshot/src` plus the shared `lichii/hook` code). Prefer a change in the module over a new patch.
- One design, one wire protocol, one server for every build.

## Repo map

| Path | What it is |
|---|---|
| `coop/` | Shared library: protocol, network, game memory readers, presence, overlay, voice |
| `server/` | `coop_server`: relays and decides, never runs the game |
| `lichii/hook/` | The co-op game code, built into the Longshot module (file list: `core.cmake`) |
| `lichii/` (rest) | Retired emulator pieces, kept for reference |
| `hookshot/src/` | The Longshot module: frame driver, menus, chat box, drawing, input |
| `hookshot/patches/`, `hookshot/PIN` | Our patches to Longshot and the commit they apply to |
| `hookshot/compat/` | Stand-ins for the emulator API that `lichii/hook` uses |
| `tests/` | doctest unit tests, one folder per area |
| `tools/` | `check_content.py`, `autotest/` (maintainer only), `playtest/`, `release/`, others |
| `docs/` | Design and player docs |

**Read [docs/README.md](docs/README.md) first**, then only the one doc for your task. **Look an address up in [docs/addresses.md](docs/addresses.md) before you search the code or the game for it.** Which doc holds what: [docs/contributing-agents.md](docs/contributing-agents.md#where-things-are-written-down).
- Do not read a long doc whole: search it (`grep -n`) and read the range. When you find something new about the game, write it in the area doc (and the address in the code next to its constant), so the next agent does not look it up again.

## What to do with what the user gives you

A crash log, a desync, a screenshot, a feature idea, a typo or a question: **before you start on it, read [docs/contributing-agents.md](docs/contributing-agents.md)** and follow its row. If the cause needs a game run to find, say so, write down what to check in the game, and stop guessing.

## Commands

Needs CMake 3.24+, a C++20 compiler (Visual Studio 2022 on Windows, GCC or Clang on Linux), Python 3.10+. ENet, doctest and Monocypher are fetched by CMake at pinned commits.

```sh
git config core.hooksPath .githooks        # once: runs check_content before every commit
cmake -S . -B build -DCOOP_BUILD_TESTS=ON
cmake --build build --config Release --parallel
ctest --test-dir build -C Release --output-on-failure
python tools/check_content.py
```

Or all of it at once: `tools/dev-check.sh` (Linux, macOS, Git Bash) or `powershell -File tools/dev-check.ps1` (Windows).

Python tool tests (CI runs these; run the ones for what you touched): `python tools/puppet_pack/tests/test_puppet_pack.py`, `tools/puppet_pack/tests/test_title_menu.py`, `tools/autotest/tests/test_save_flags.py`, `tools/autotest/tests/test_hookshot.py`, `tools/netsim/tests/test_netsim.py`, `tools/release/tests/test_apply_patch.py`, `tools/check_actions_test.py`. Kit script tests: `tools/release/tests/*_test.ps1`. The full list is in `.github/workflows/build.yml` and `content-guard.yml`.

A new test file goes in the `add_executable(coop_tests ...)` list in `tests/CMakeLists.txt`, and a new `lichii/hook` source it needs goes there too. Test names must not contain `;`.

**You do not need the game.** You cannot run it and should not try: there are no game files here. The unit tests and CI are your proof. Whatever only the game can show goes in the PR's "Check in game" list; the maintainer checks it in one combined in-game test ([docs/testing.md](docs/testing.md)).

### How tests and CI run

**Before you push, read [docs/contributing-agents.md](docs/contributing-agents.md#how-tests-and-ci-run).** A bug fix starts with a failing test; warnings are errors; a review OK or "ready" counts only on a finished green run; test listeners bind `127.0.0.1` only.

## Reviews

- Every change is reviewed by someone who did not write it, before it merges. Nothing merges unreviewed, however small.
- A review checks the root cause and related cases, the solo path, native implementation, UI rules, screenshot proof for visible changes, protocol and docs updates, and the content rules above.
- A review returns CHANGES for: a symptom patch, a missed related case, a hand-drawn UI shape or a screen that does not fit, a visible test with no screenshot, a remote hit that shows nothing, anything that only works in a session.
- If you are the author, you do not review your own change. Answer review comments by pushing to the same branch.

## Pull requests from outside contributors

- Contributors' commits are merged as authored: `git merge --no-ff` of the PR head, never squash, rebase-rewrite or cherry-pick under another name. What review finds is fixed by the maintainers in a separate commit on top; contributors are not asked to redo the work, and the merge comment thanks them and names what was added.
- A contributor's own commit trailers (including AI co-author lines) are kept as authored. Our own commits carry none.
- When a release build starts, the maintainer sets a cutoff time. Commits pushed to a PR after it go into the next update (nobody chases a moving PR head); the PR comment says so.
- Every merged contributor is listed in the README's Contributors section.

## How to contribute

1. Fork the repository and branch from `main`. Branch name: a short lowercase topic with hyphens (`wave-command`, `boss-door-fix`). Never push to this repository directly.
2. One topic per branch and per pull request. Small diffs. Tests next to the code they test.
3. Message changes: a new message type, a component or a layout change comes with [docs/protocol.md](docs/protocol.md) changed in the same PR. Follow its "Versioning" section: a layout an older reader cannot skip raises the version; new types take a free range (each branch keeps a block of 5, for example "355 to 359 kept"). Type numbers, the protocol version and other shared numbers (settings keys, patch numbers) are claimed by nobody until merged: say in the PR which numbers you took, so the maintainer can renumber if another PR took them first.
4. Changes to `.github/workflows/` pin each action to a full commit hash with its version in a comment (`tools/check_actions.py` checks it).
5. Commit messages: plain sentences, no `feat:` prefixes. Name a source file in the message if you copied code from it.
6. Fill in the PR template (`.github/PULL_REQUEST_TEMPLATE.md`) honestly:
   - **Issues:** `Fixes #N` only for what is fully resolved and proven (in the game, if the issue is about the game). Otherwise `Part of #N`. Since you cannot run the game, a game bug is usually `Part of #N` with the in-game check listed.
   - **Testing:** the unit tests you added and ran, and that CI is green.
   - **Check in game:** short steps the maintainer can follow.
   - **Not yet proven:** everything else.
7. Before you push: build, unit tests and `tools/check_content.py` pass. Never use `--no-verify`, never force-push someone else's branch, never commit build output.
8. Every PR is reviewed before it is merged. Answer review comments by pushing to the same branch.
9. Your commits reach `main` as you wrote them, with your name on them: an outside PR is merged with `git merge --no-ff` of its head (GitHub shows it merged), never squashed, rebased, cherry-picked under another name or redone by the maintainer. A change the maintainer needs goes on top as a separate commit. That is how you show up in the repository's contributors list and in the README.

## Style

- English, plain short sentences, in code comments, docs, commits and PRs. Match the docs' tone: say what happens, not how great it is.
- Follow the surrounding code: C++20, the existing names and file layout. No new dependency without a reason in the PR and an entry in `THIRD_PARTY_NOTICES.md`.
- Change docs when behaviour changes: the area doc, `docs/sync-coverage.md` for what is shared, `docs/known-issues.md` for what players see.
- Do not write release names or old version tags in the repository (`check_content.py` refuses them); give the date or the issue instead.

## Play-testing the game (agent tester)

Only for a session that was handed **running test games**: read [docs/playtest-agents.md](docs/playtest-agents.md) before your first call. Everything above still holds. A coding session never starts games itself. **Never edit the mod's source during a test run.**
