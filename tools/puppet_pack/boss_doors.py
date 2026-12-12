"""Prints the eight boss rooms' entry doors of lichii/hook/coop_live_places.cpp (kBossDoors).

Run by a developer against their own romfs dump; nothing from the game is in this tool:

    python -m puppet_pack.boss_doors --romfs <romfs>

Why (design-boss-door-entry-0142, phase 0): every boss but Gohma (and the merged Twinrova) is
IsIntendedForEventAppear: a game has it only after its own game ran the boss's appear setting. A Link moved past
the door skips that (row 361). Door entry asks the door's own event instead, so it needs, per room: the door
placement (Hash, Translate, its forward), the events it asks (ShutterEvent, NomralEvent, OpenChainShutterEvent),
its boss lock (the lock placement its Reference links name; the lock follows IsChainLockDoorOpen.<door Hash>,
lock_doors.py) and who asks the appear setting (the door itself, or an EventRequestActor in the room).

The door of a room: the placement nearest the boss placement (height counted twice, as coop_rooms.h
kHeightWeight: Forest's room-4 shutter one floor up is nearer in plain 3D) that is a door or shutter (Gyaml has "Shutter"
or starts with "Obj_Door", no "ChainLock") and names at least one of the three events. The tool FAILS unless each
room has one, each appear setting has exactly one asker in its scene, and the door's lock (if any) is a boss lock.
"""
import argparse
import glob
import math
import os
import sys

if __package__ in (None, ""):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    __package__ = "puppet_pack"  # noqa: A001

from . import byml, zs  # noqa: E402
from .eye_switches import _int  # noqa: E402

# (CoopBoss::Rooms() index, scene, boss placement, appear setting or "" for a placed boss): coop_boss.h AppearBodies.
ROOMS = (
    (0, "InsideTheDekuTree", "Enemy_DungeonBoss_Gohma", ""),
    (1, "DodongoCavern", "Enemy_DungeonBoss_Dodongo", "Get_StoneOfFire_AppearBoss"),
    (2, "InsideJabuJabuBelly", "Enemy_DungeonBoss_Barinade", "Get_StoneOfWater_BossAppear"),
    (3, "ForestTemple", "Enemy_DungeonBoss_PhantomGanon", "ForestTemple_SageOfForest_PhantomGanonAppearance"),
    (4, "FireTemple", "Enemy_DungeonBoss_Volvagia", "SageOfFire_BossAppear"),
    (5, "WaterTemple", "Enemy_DungeonBoss_Morpha", "Demo_SageOfWater_BossAppears"),
    (6, "ShadowTemple", "Enemy_DungeonBoss_BongoBongo", "ShadowTemple_BossAppear"),
    (7, "SpiritTemple", "Enemy_DungeonBoss_Twinrova", "SageOfSpirit_BossStart"),
)
EVENTS = ("ShutterEvent", "NomralEvent", "OpenChainShutterEvent")
HEIGHT_W = 2.0  # coop_rooms.h kHeightWeight
BOSS_LOCKS = ("Obj_DoorChainLock_A_02", "Dm_Obj_DoorChainLock_A_01")  # lock_doors.py BOSS


def _val(v):
    return v.v if hasattr(v, "v") else v


def forward(rotate):
    """The placement's forward on the ground (x, z): the third column of Rz * Ry * Rx (radians)."""
    rx, ry, rz = (float(_val(a)) for a in rotate)
    # third column of Rz(rz) * Ry(ry) * Rx(rx)
    fx = math.cos(rz) * math.sin(ry) * math.cos(rx) + math.sin(rz) * math.sin(rx)
    fz = math.cos(ry) * math.cos(rx)
    n = math.hypot(fx, fz)
    return (round(fx / n, 2) + 0.0, round(fz / n, 2) + 0.0) if n > 1e-3 else (0.0, 0.0)


def is_door(gyaml):
    return ("Shutter" in gyaml or gyaml.startswith("Obj_Door")) and "ChainLock" not in gyaml


def scene_actors(romfs, scene, dicts):
    actors = []
    for path in sorted(glob.glob(os.path.join(romfs, "Banc", scene, "*.bcett.byml.zs"))):
        with open(path, "rb") as f:
            actors += byml.loads(dicts.decompress(f.read())).get("Actors", []) or []
    return actors


def _at(a):
    return tuple(round(float(_val(x)), 1) for x in (a.get("Translate") or [0, 0, 0]))


def door_row(index, scene, boss, appear, actors):
    """One kBossDoors row (a dict), or raise ValueError."""
    bosses = [a for a in actors if str(_val(a.get("Gyaml"))) == boss]
    if len(bosses) != 1:
        raise ValueError(f"{scene}: {len(bosses)} {boss} placements")
    b = _at(bosses[0])
    doors = []
    for a in actors:
        dyn = a.get("Dynamic") or {}
        if is_door(str(_val(a.get("Gyaml")))) and any(dyn.get(k) for k in EVENTS):
            p = _at(a)
            doors.append((math.hypot(p[0] - b[0], HEIGHT_W * (p[1] - b[1]), p[2] - b[2]), a))
    if not doors:
        raise ValueError(f"{scene}: no door with an event")
    door = min(doors, key=lambda d: d[0])[1]
    dyn = door.get("Dynamic") or {}
    ev = {k: str(_val(dyn.get(k) or "")) for k in EVENTS}
    by_hash = {_int(a["Hash"]): a for a in actors if "Hash" in a}
    locks = [by_hash[_int(link["Dst"])] for link in door.get("Links", []) or []
             if _int(link["Dst"]) in by_hash and "ChainLock" in str(_val(by_hash[_int(link["Dst"])].get("Gyaml")))]
    lock = 0
    if locks:
        if len(locks) != 1 or str(_val(locks[0].get("Gyaml"))) not in BOSS_LOCKS:
            raise ValueError(f"{scene}: door lock is not one boss lock")
        lock = _int(locks[0]["Hash"])
    asker = None
    if appear:
        if appear not in ev.values():
            askers = [a for a in actors if str(_val((a.get("Dynamic") or {}).get("RequestEventName") or "")) == appear]
            if len(askers) != 1:
                raise ValueError(f"{scene}: {len(askers)} askers of {appear}")
            asker = _at(askers[0])
    return {
        "index": index, "scene": scene, "door": _int(door["Hash"]), "gyaml": str(_val(door.get("Gyaml"))),
        "at": _at(door), "forward": forward(door.get("Rotate") or [0, 0, 0]),
        "room": int(_val(dyn.get("DefaultDungeonRoomIndex", -1))), "events": ev, "lock": lock,
        "appear": appear, "asker": asker,
    }


def _f(v):
    return f"{v:.1f}f" if abs(v) >= 0.05 else "0.0f"


def cpp(row):
    ev = row["events"]
    x, y, z = row["at"]
    fx, fz = row["forward"]
    ask = "true" if row["appear"] and row["asker"] is None else "false"
    ax, ay, az = row["asker"] or (0.0, 0.0, 0.0)
    return (f'    {{{row["index"]}, "{row["scene"]}", {row["door"]}ull, {_f(x)}, {_f(y)}, {_f(z)}, {fx:.2f}f, '
            f'{fz:.2f}f, {row["room"]}, "{ev["ShutterEvent"]}", "{ev["NomralEvent"]}", '
            f'"{ev["OpenChainShutterEvent"]}", {row["lock"]}ull, "{row["appear"]}", {ask}, '
            f'{_f(ax)}, {_f(ay)}, {_f(az)}}},  // {row["gyaml"]}')


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--romfs", required=True)
    args = ap.parse_args(argv)
    dicts = zs.Dicts.from_romfs(args.romfs)
    for index, scene, boss, appear in ROOMS:
        print(cpp(door_row(index, scene, boss, appear, scene_actors(args.romfs, scene, dicts))))
    return 0


if __name__ == "__main__":
    sys.exit(main())
