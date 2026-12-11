#!/usr/bin/env python3
"""What an update from one commit to another makes a PC build again, and about how long it takes.

    python tools/release/rebuild_plan.py <from ref> <to ref> [--json]

Three things are built on a player's PC (and on a test lane) after an update, each only when its own inputs changed:

  game    hookshot/patches/*.patch, hookshot/PIN, tools/release/kit/hookshot/TOOLS.txt
          (scripts/hookshot-build.ps1: the stamp is the pin and the SHA-256 of every patch file)
  pack    the .py and .json files directly in tools/puppet_pack
          (scripts/kit-paths.ps1 Get-PuppetToolHash: any one of them changed = the whole pack again)
  module  hookshot_coop.dll + coop_server: never built on a player's PC (it is in the kit); a lane builds it per
          commit. Inputs (hookshot/CMakeLists.txt): hookshot/src, hookshot/compat, lichii/hook (its core.cmake
          names the hook files), server/, coop/ (coop, coop_net, coop_voice ... libraries), cmake/, CMakeLists.txt

The minutes are the ones measured on the test PC's lane preps of 2026-12-01 (see MINUTES); they are a guide, not a
promise. Exit code 0 always: this reports, it does not gate. It only runs git (no build, no game).
"""
import argparse
import json
import subprocess
import sys

# The stamp (hookshot-build.ps1:208-210) reads PIN's commit=, TOOLS.txt's release= and the top-level patches/*.patch;
# any edit of PIN or TOOLS.txt is counted (a slight over-count), a file in a patches/ subfolder is not.
GAME_FILES = ("hookshot/PIN", "tools/release/kit/hookshot/TOOLS.txt")
PATCH_DIR = "hookshot/patches/"
PACK_DIR = "tools/puppet_pack/"
# Every source folder of the hookshot_coop and coop_server targets (hookshot/CMakeLists.txt:19 _coop_hook = ../lichii/hook,
# :60 compat + ../server, ../coop's coop_version library (cmake/coop_version.cmake); CMakeLists.txt:81-95 cmake/*.cmake, coop/, server/).
# Not inputs: tests/ (COOP_BUILD_TESTS only), tools/coop_test (configured, never built for the module), hookshot/dropin.
MODULE_INPUTS = ("hookshot/src/", "hookshot/compat/", "hookshot/CMakeLists.txt", "lichii/hook/", "coop/", "server/",
                 "cmake/", "CMakeLists.txt")

# Measured: rc0121-6e1b7a209-prep and rc0121-cf2afc107-prep (lane 1, warm caches), 2026-12-01.
MINUTES = {
    "game": (5.6, 11.1),    # hs.py build with one patch changed; Longshot's own part of it is 2.2 min
    "pack": (14.2, 14.3),   # one pack, 847 s and 857 s; a lane makes it once per game (two games = twice)
    "module": (4.4, 4.4),   # hookshot_coop + coop_server, -j2, in a new worktree
}


def changed_files(repo, old, new):
    out = subprocess.run(["git", "-C", repo, "diff", "--name-only", f"{old}..{new}"],
                         check=True, capture_output=True, text=True).stdout
    return [line.strip() for line in out.splitlines() if line.strip()]


def plan(files):
    """The files of a diff, sorted into what each makes a PC build again."""
    game = sorted(f for f in files if f in GAME_FILES or (
        f.startswith(PATCH_DIR) and f.endswith(".patch") and "/" not in f[len(PATCH_DIR):]))
    # (as Get-PuppetToolHash: only the .py and .json files directly in the folder, not its tests or data folders)
    pack = sorted(f for f in files
                  if f.startswith(PACK_DIR) and f.lower().endswith((".py", ".json")) and "/" not in f[len(PACK_DIR):])
    # "CMakeLists.txt" alone is the top-level file only (a startswith would also take every folder's CMakeLists.txt)
    module = sorted(f for f in files if f in MODULE_INPUTS or f.startswith(tuple(m for m in MODULE_INPUTS if m.endswith("/"))))
    return {"game": game, "pack": pack, "module": module}


def minutes(found, games=1):
    """(low, high) minutes for a PC with `games` game folders (a player: 1, a lane: 2)."""
    low = high = 0.0
    if found["game"]:
        low += MINUTES["game"][0]
        high += MINUTES["game"][1]
    if found["pack"]:
        low += MINUTES["pack"][0] * games
        high += MINUTES["pack"][1] * games
    return round(low, 1), round(high, 1)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("old")
    p.add_argument("new")
    p.add_argument("--repo", default=".")
    p.add_argument("--json", action="store_true")
    a = p.parse_args(argv)
    found = plan(changed_files(a.repo, a.old, a.new))
    player = minutes(found, 1)
    lane = minutes(found, 2)
    if a.json:
        json.dump({"from": a.old, "to": a.new, "rebuilds": found, "player_minutes": player,
                   "lane_minutes_without_module": lane}, sys.stdout, indent=1)
        print()
        return 0
    print(f"{a.old} -> {a.new}")
    for what, label in (("game", "GAME build"), ("pack", "PUPPET PACK"), ("module", "module (kit only)")):
        files = found[what]
        print(f"  {label}: {'again, ' + str(len(files)) + ' input(s) changed' if files else 'kept'}")
        for f in files[:8]:
            print(f"      {f}")
        if len(files) > 8:
            print(f"      ... and {len(files) - 8} more")
    if player[1]:
        print(f"  a player's update builds for about {player[0]:g} to {player[1]:g} min (warm caches); "
              f"a two-game lane {lane[0]:g} to {lane[1]:g} min plus the module's {MINUTES['module'][0]:g}")
    else:
        print("  a player's update builds nothing: the new module and scripts are copied in")
    return 0


if __name__ == "__main__":
    sys.exit(main())
