"""Writes lichii/hook/coop_start_points.inc: the entrance start points of every scene.

    python -m puppet_pack.start_points --romfs <romfs> --out lichii/hook/coop_start_points.inc

/teleport to another scene must name a start point of that scene
(Sequence_ReservedNextStartPosName). Without one the game keeps the start name of
the scene it came from, which the new scene does not have, and the picture stays
black after the load (docs/scenes.md, "The start point").

A scene's start points are its `StartPos` placements (Banc/<area>/<scene>_*.bcett.byml.zs).
Kept: the named ones a loading zone uses, found by the `EntrancePos*` placement the game
puts at (or within 5 m of) each of them. A scene with none of those keeps its plain
named ones. Cutscene, warp-song, boss-rush, ending or mini-game starts are never kept
(they may start an event): a scene with only those (BossRushIntervalRoom, the ending's
Demo_ShootingLocation_Tapestry_ED) gets no row, so /teleport there is refused.

The game has 80 scenes (Banc/BancBasedResource/StartPos.byml lists them all). Lake Hylia,
Lon Lon Ranch and the Temple of Time are areas of HyruleField_Child/_Adult (their start
names, LakeHylia_*, StartPos_Get_Epona_Race, StartPos_DoorOfTime, are there), and
interiors are parts of their village's scene: there are no separate scenes for them.

Each row also says whether the scene has an entrance actor of the start's name (a
`FieldAndDungeonEntranceEventRequestActor` placement). The game's map change event
Dm_SY_BancChangeGo reserves the start's name as the arrival event's starter
(Sequence_ReservedEventStarterName), and Sequence/AfterChangeBanc.module looks that actor up
after the load (SeqQueryEventSubstituteStarterMgrTryGetActor). The boss stages and EnemyMuseum
have none: the game's own entries to them reserve the starter '' (DreamBossStage's
EventReserveBancChange). The module does the same for a row that says false (issue 289: the
arrival event never began there and the picture stayed black).

It also writes lichii/hook/coop_arrival_events.inc (--arrivals-out): the arrival event the
game's own doors ask at each start (their FieldAndDungeonEntranceEventRequestActor's
NextEventName, the BootEventName of Dm_SY_BancChangeGo), for every start whose arrival is
not the plain Dm_SY_BancChangeArrive. /teleport asks the same one (fix-arrival-no-event-0144:
the plain arrival at ZoraFountain_FromInsideJabuJabuBelly and GoronCity_LostWoodSide_after,
whose doors ask their own, never began and the picture stayed black). Where the game's doors
to one start disagree and one of them asks the plain event, the plain one is kept (the game
itself pairs it with that starter).

FLOW_ARRIVALS adds the scene changes no door makes but an event flow does (its EventReserveBancChange:
NextBanc, NextStartPos, BootEventName): Ganondorf's death into the castle's escape, which co-op asks for
the players who were not in that event (coop_end_stage.h).
"""
import argparse
import glob
import math
import os
import re
import sys

if __package__ in (None, ""):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    __package__ = "puppet_pack"  # noqa: A001

from . import byml, evfl, zs  # noqa: E402

SPECIAL = re.compile(
    r"SubEvent|Defeat|Sage|Stone|Bolero|Prelude|Nocturne|Serenade|Minuet|Requiem|_Air|Return|Warp|"
    r"After_|MiniGame|HitTarget|Ending|BeforeBoss|InBattle|Restart|UnderWater|BossRush"
)
ENTRANCE_NEAR = 5.0
ENTRANCE_ACTOR = "FieldAndDungeonEntranceEventRequestActor"


def scene_placements(romfs):
    """({scene: [(name, [x, y, z]), ...]} in file order, every StartPos placement;
    {scene: {name, ...}}, every entrance actor's name)."""
    dicts = zs.Dicts.from_romfs(romfs)
    out, entrances = {}, {}
    for path in sorted(glob.glob(os.path.join(romfs, "Banc", "*", "*.bcett.byml.zs"))):
        scene = os.path.basename(path)[: -len(".bcett.byml.zs")]
        for suffix in ("_Static", "_Dynamic"):
            if scene.endswith(suffix):
                scene = scene[: -len(suffix)]
        with open(path, "rb") as f:
            root = byml.loads(dicts.decompress(f.read()))
        for actor in root.get("Actors", []) or []:
            if str(actor.get("Gyaml", "")) == ENTRANCE_ACTOR:
                entrances.setdefault(scene, set()).add(str(actor.get("Name", "")))
            if str(actor.get("Gyaml", "")) != "StartPos":
                continue
            t = actor.get("Translate") or [0, 0, 0]
            out.setdefault(scene, []).append((str(actor.get("Name", "")), [float(v) for v in t]))
    return out, entrances


PLAIN_ARRIVAL = "Dm_SY_BancChangeArrive"


def door_arrivals(romfs):
    """{(scene, start): {event, ...}}: the arrival events the game's own doors ask at each start."""
    dicts = zs.Dicts.from_romfs(romfs)
    out = {}
    for path in sorted(glob.glob(os.path.join(romfs, "Banc", "*", "*.bcett.byml.zs"))):
        with open(path, "rb") as f:
            root = byml.loads(dicts.decompress(f.read()))
        for actor in root.get("Actors", []) or []:
            if str(actor.get("Gyaml", "")) != ENTRANCE_ACTOR:
                continue
            dyn = actor.get("Dynamic") or {}
            start, event = str(dyn.get("NextStartPosName", "") or ""), str(dyn.get("NextEventName", "") or "")
            if not start or not event:
                continue
            for key in ("NextBancParamNameChild", "NextBancParamNameAdult", "NextBancParamName"):
                scene = str(dyn.get(key, "") or "")
                if scene:
                    out.setdefault((scene, start), set()).add(event)
    return out


# (flow, entry, the scene it goes to): Defeat_Ganon's Ganondorf death setting.
FLOW_ARRIVALS = (("Defeat_Ganon", "InsideGanonCastle_Dungeon_BossDie_1", "CrumblingGanonCastle"),)


def reserved(actions, scene):
    """{(scene, start): {event}} of the EventReserveBancChange actions that go to `scene` (evfl.actions_of's list)."""
    out = {}
    for _actor, action, params in actions:
        if action == "EventReserveBancChange" and params.get("NextBanc") == scene:
            start, event = params.get("NextStartPos") or "", params.get("BootEventName") or ""
            if start and event:
                out.setdefault((scene, start), set()).add(event)
    return out


def flow_arrivals(romfs):
    """FLOW_ARRIVALS' starts and arrival events, read from the game's event flows."""
    dicts = zs.Dicts.from_romfs(romfs)
    out = {}
    for flow, entry, scene in FLOW_ARRIVALS:
        with open(os.path.join(romfs, "Event", "EventFlow", flow + ".bfevfl.zs"), "rb") as f:
            flows = {flow: evfl.parse(dicts.decompress(f.read()))}
        found = reserved(evfl.actions_of(flows, flow, entry), scene)
        if not found:
            raise SystemExit(f"{flow}:{entry} reserves no scene change to {scene}")
        out.update(found)
    return out


def arrival_of(events):
    """The one arrival /teleport asks at a start, from the events the game's doors ask there."""
    if PLAIN_ARRIVAL in events:
        return PLAIN_ARRIVAL
    return sorted(events)[0]


def arrival_rows(doors):
    """The table rows: every start whose arrival is not the plain one, sorted."""
    rows = []
    for (scene, start), events in sorted(doors.items()):
        event = arrival_of(events)
        if event != PLAIN_ARRIVAL:
            rows.append('    {"%s", "%s", "%s"},\n' % (scene, start, event))
    return rows


def scene_starts(romfs):
    """{scene: [(name, [x, y, z]), ...]} in file order, every StartPos placement."""
    return scene_placements(romfs)[0]


def row(scene, name, t, entrance_names):
    """One table row; the last field: the scene has an entrance actor named as the start."""
    return '    {"%s", "%s", %.2ff, %.2ff, %.2ff, %s},\n' % (
        scene, name, t[0], t[1], t[2], "true" if name in entrance_names else "false")


def choose(starts):
    """The start points /teleport may use, from one scene's StartPos list."""
    named, seen = [], set()
    for name, t in starts:
        if name and not name.startswith("EntrancePos") and name not in seen:
            seen.add(name)
            named.append((name, t))
    marks = [t for name, t in starts if name.startswith("EntrancePos")]
    plain = [(n, t) for n, t in named if not SPECIAL.search(n)]
    entrances = [(n, t) for n, t in plain if any(math.dist(t, m) < ENTRANCE_NEAR for m in marks)]
    return entrances or plain


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--romfs", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--arrivals-out", help="default: coop_arrival_events.inc beside --out")
    args = ap.parse_args(argv)
    arrivals_out = args.arrivals_out or os.path.join(os.path.dirname(os.path.abspath(args.out)),
                                                     "coop_arrival_events.inc")
    rows = []
    placements, entrances = scene_placements(args.romfs)
    for scene, starts in sorted(placements.items()):
        for name, t in choose(starts):
            rows.append(row(scene, name, t, entrances.get(scene, ())))
    with open(args.out, "w", newline="\n") as f:
        f.write("// Written by tools/puppet_pack/start_points.py from the game's scene files; do not edit.\n")
        f.write("// {scene, start point name, x, y, z, entrance actor}: the entrance start points /teleport may use;\n")
        f.write("// entrance actor: the scene has a FieldAndDungeonEntranceEventRequestActor of the start's name.\n")
        f.writelines(rows)
    print(f"{len(rows)} start points written to {args.out}")
    doors = door_arrivals(args.romfs)
    for key, events in flow_arrivals(args.romfs).items():
        doors.setdefault(key, set()).update(events)
    arrivals = arrival_rows(doors)
    with open(arrivals_out, "w", newline="\n") as f:
        f.write("// Written by tools/puppet_pack/start_points.py from the game's scene files; do not edit.\n")
        f.write("// {scene, start point name, arrival event}: the arrival event the game's own doors ask at that start\n")
        f.write("// (their entrance actor's NextEventName); a start not listed arrives with Dm_SY_BancChangeArrive.\n")
        f.writelines(arrivals)
    print(f"{len(arrivals)} arrival events written to {arrivals_out}")


if __name__ == "__main__":
    main()
