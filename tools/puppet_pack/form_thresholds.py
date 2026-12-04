"""Writes lichii/hook/coop_form_thresholds.inc: how many kills of each kind unlock its enemy form.

design-form-unlock-counts phase 1 (owner 2026-12-03: "turning into a stalchild should take like 50 kills to unlock
since there are an abundance of them. Enemies that come scarcely should only require a few, but it should still take a
little bit"). The number comes from how common the kind is in the game's own placement files, never typed by hand
(design-342-forms-appendix.md E.1 + E.2):

- SUPPLY. Every `Banc/**/*.bcett.byml.zs` except the DreamWorld folder (the enemy museum and boss-rush stages) is
  read; each placed actor's `Gyaml` is folded onto the kill counter it raises with coop_enemy_defeat_counters.inc
  (the game's own fold: Enemy_Stalfos_ForChild -> Enemy_Stalfos). Files named `_Child_` / `_Adult_` are one age's
  view of a scene; the others (dungeons) are met by whoever enters. A kind's supply is the larger of (child + other)
  and (adult + other): what one save meets in one pass.
- ENDLESS. A kind some placed maker keeps making (MAKERS below: the Stalchild areas of Hyrule Field, the Guay
  spawners) needs 50 (the owner's Stalchild number), whatever was placed by hand.
- ONCE. A kind every one of whose placed actors has the game's ActorGameDataSetting `NoRespawn` (the actor's own
  component in its ActorParam; ordinary enemies name a `BancReset...` setting and come back when their room loads
  again) is met only `supply` times on one save, so it needs at most its supply.
- The rule (E.2): endless 50 | supply >= 60: 30 | 30-59: 20 | 20-29: 12 | 12-19: 8 | 6-11: 5 | 3-5: 4 | 1-2: 3;
  never below 3 unless `once` (min(rule, supply)) forces it.

Each line of the file is one counter: {counter actor, counter hash, supply, endless, once, kills needed}, sorted by
the counter actor. Counters with no placement outside the DreamWorld still get a row (supply 0 -> the rule's 3).

    python -m puppet_pack.form_thresholds --romfs <extracted romfs> --out lichii/hook/coop_form_thresholds.inc

Only actor names, hashes and counts go in the file (as coop_enemy_defeat_counters.inc holds). No pack rebuild.
"""
import argparse
import glob
import os
import re
import sys

if __package__ in (None, ""):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    __package__ = "puppet_pack"  # noqa: A001

from . import byml, sarc, zs  # noqa: E402
from .defeat_counters import ACTOR_DIR, ACTOR_SUFFIX, _merged  # noqa: E402

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
COUNTERS_INC = os.path.join(REPO, "lichii", "hook", "coop_enemy_defeat_counters.inc")

# Placed actors that keep making a kind (design-342-forms-appendix.md E.1): the Hyrule Field Stalchild areas
# (CreateStalchildCountMax 1-6 each, all night; no Stalchild is placed by hand) and the Guay spawners.
MAKERS = {
    "StalchildAutoPlacementArea": "Enemy_Stalchild",
    "GuaySpawnPosAnchor": "Enemy_Guay",
    "Enemy_FlockGuayManager": "Enemy_Guay",
}
LEFT_OUT = "DreamWorld"  # the enemy museum and the boss-rush stages: not met in play
# design-form-unlock-counts phase 2a (the count gate's rule 2): every scene of the DreamWorld folder (the Boss Rush's 25
# fight stages, BossRushIntervalRoom, EnemyMuseum) is a hall scene where no kill counts. A scene's files are
# <scene>_Dynamic / <scene>_Static; the game's scene name is <scene> (coop::host::scene_from_path of its Banc path).
SCENE_PARTS = ("_Dynamic", "_Static")
NO_RESPAWN = "/NoRespawn.game__component__ActorGameDataSetting"
ENDLESS_NEEDED = 50
MIN_NEEDED = 3
BANDS = ((60, 30), (30, 20), (20, 12), (12, 8), (6, 5), (3, 4))  # (supply at least, kills needed); below: 3


def needed(supply, endless, once):
    """Kills needed for a kind (appendix E.2)."""
    if endless:
        return ENDLESS_NEEDED
    n = MIN_NEEDED
    for least, kills in BANDS:
        if supply >= least:
            n = kills
            break
    if once and supply > 0:
        n = min(n, supply)
    return n


def read_counters(path=COUNTERS_INC):
    """{actor: (counter actor, hash)} from coop_enemy_defeat_counters.inc."""
    out = {}
    with open(path, encoding="utf-8") as f:
        for m in re.finditer(r'\{"([^"]+)", "([^"]+)", (\d+)u\}', f.read()):
            out[m.group(1)] = (m.group(2), int(m.group(3)))
    return out


def age_of(path):
    """'child', 'adult' or 'other' (a dungeon: whoever enters) from a Banc file's name."""
    name = os.path.basename(path)
    if "_Child_" in name:
        return "child"
    if "_Adult_" in name:
        return "adult"
    return "other"


def tally(banc_files, counters):
    """From [(path, [Gyaml, ...])]: ({counter: {'child','adult','other'} counts}, {counter: set of placed actors},
    set of endless counters). Files under the DreamWorld folder are left out."""
    counts, placed, endless = {}, {}, set()
    for path, names in banc_files:
        if LEFT_OUT in path.replace("\\", "/").split("/"):
            continue
        age = age_of(path)
        for g in names:
            if g in MAKERS:
                c = counters.get(MAKERS[g])
                if c:
                    endless.add(c[0])
                continue
            c = counters.get(g)
            if not c:
                continue
            counts.setdefault(c[0], {"child": 0, "adult": 0, "other": 0})[age] += 1
            placed.setdefault(c[0], set()).add(g)
    return counts, placed, endless


def supply_of(by_age):
    return max(by_age["child"], by_age["adult"]) + by_age["other"]


def rows_of(counters, counts, placed, endless, no_respawn):
    """[(counter, hash, supply, endless, once, needed)] for every counter, sorted. `no_respawn(actor)`: whether the
    actor's ActorGameDataSetting is NoRespawn."""
    hashes = {}
    for counter, h in counters.values():
        hashes[counter] = h
    rows = []
    for counter in sorted(hashes):
        supply = supply_of(counts[counter]) if counter in counts else 0
        once = bool(placed.get(counter)) and all(no_respawn(a) for a in sorted(placed[counter]))
        is_endless = counter in endless
        rows.append((counter, hashes[counter], supply, is_endless, once, needed(supply, is_endless, once)))
    return rows


def actor_no_respawn(romfs, dicts, actor):
    with open(os.path.join(romfs, "Pack", "Actor", actor + ".pack.zs"), "rb") as f:
        files = sarc.read(dicts.decompress(f.read()))
    ref = _merged(files, ACTOR_DIR + actor + ACTOR_SUFFIX).get("Components", {}).get("ActorGameDataSetting", "")
    return NO_RESPAWN in ref


def read_romfs(romfs, counters):
    dicts = zs.Dicts.from_romfs(romfs)
    banc = []
    for p in sorted(glob.glob(os.path.join(romfs, "Banc", "**", "*.bcett.byml.zs"), recursive=True)):
        with open(p, "rb") as f:
            v = byml.loads(dicts.decompress(f.read()))
        banc.append((os.path.relpath(p, romfs), [a.get("Gyaml", "") for a in (v.get("Actors") or [])]))
    counts, placed, endless = tally(banc, counters)
    cache = {}

    def no_respawn(actor):
        if actor not in cache:
            cache[actor] = actor_no_respawn(romfs, dicts, actor)
        return cache[actor]

    return rows_of(counters, counts, placed, endless, no_respawn)


def hall_scenes(banc_paths):
    """The scene names (sorted, once each) of the files under a Banc/DreamWorld folder, from romfs-relative paths."""
    out = set()
    for path in banc_paths:
        parts = path.replace("\\", "/").split("/")
        if LEFT_OUT not in parts[:-1]:
            continue
        stem = parts[-1].split(".", 1)[0]
        for part in SCENE_PARTS:
            if stem.endswith(part):
                stem = stem[: -len(part)]
                break
        if stem:
            out.add(stem)
    return sorted(out)


def render_hall(scenes):
    lines = ["// Written by tools/puppet_pack/form_thresholds.py from the game's romfs (the scenes under Banc/DreamWorld:",
             "// the Boss Rush hall, design-form-unlock-counts phase 2a rule 2). Do not edit: run the tool again.",
             "// Read by coop_kill_gate.cpp (kHallScenes): a kill in one of these scenes never counts."]
    lines += [f'"{s}",' for s in scenes]
    return "\n".join(lines) + "\n"


def render(rows):
    lines = ["// Written by tools/puppet_pack/form_thresholds.py from the game's romfs (placements per kill counter,",
             "// design-form-unlock-counts / design-342-forms-appendix.md E.2). Do not edit: run the tool again.",
             "// Read by coop_enemy_forms_unlock.cpp: {counter actor (DefeatedEnemyNum.<it>), counter hash, supply,",
             "// endless, once, kills needed}."]
    for counter, h, supply, endless, once, n in rows:
        lines.append(f'{{"{counter}", {h}u, {supply}, {str(endless).lower()}, {str(once).lower()}, {n}}},')
    return "\n".join(lines) + "\n"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--romfs", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--counters", default=COUNTERS_INC)
    ap.add_argument("--hall-out", help="the hall scenes' file (default: coop_hall_scenes.inc beside --out)")
    a = ap.parse_args(argv)
    rows = read_romfs(a.romfs, read_counters(a.counters))
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write(render(rows))
    hall_out = a.hall_out or os.path.join(os.path.dirname(os.path.abspath(a.out)), "coop_hall_scenes.inc")
    banc = glob.glob(os.path.join(a.romfs, "Banc", "**", "*.bcett.byml.zs"), recursive=True)
    hall = hall_scenes(os.path.relpath(p, a.romfs) for p in banc)
    with open(hall_out, "w", encoding="utf-8", newline="\n") as f:
        f.write(render_hall(hall))
    print(f"{len(hall)} hall scenes -> {hall_out}")
    for r in rows:
        print(f"{r[0]:<34} supply {r[2]:>3} endless {int(r[3])} once {int(r[4])} -> {r[5]}")
    print(f"{len(rows)} counters -> {a.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
