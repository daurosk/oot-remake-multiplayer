"""Writes lichii/hook/coop_rogue_spots.inc: the Trial of Courage arenas' floor points, from the game's placements.

    python -m puppet_pack.rogue_spots --romfs <romfs> --out lichii/hook/coop_rogue_spots.inc

design-rogue-hordes P1 (coord reports/design-rogue-hordes.md 2 "Floor the game itself proves", N5, appendix C): the
module has no ground or navmesh query, so a wave's enemy may only rise where the game's own data puts a body on the
floor: the floor markers of extra_spots.py (DestinationAnchor with its facing, WarpSafePosAnchor, StartPos, grass).
For each arena scene (coop_rogue_run.h kArenas) every such marker of the fight room (the start's side of its doors) is kept (not only those near a placed
enemy: an arena's enemies are ours), in a stable order, one of any two closer than APART_M dropped. An arena needs
MOST_LEAST markers (N5); below that it is still written and the run uses its learned points too (design 6 P1
fallback), and the tool exits 1 so the shortfall is seen. No pack rebuild: the table is compiled into the module.

fix-trial-torch-burns-shield-0153: BarinadeStage's fight room has only three such markers, so it also takes points of
the scene's own walk mesh (navmesh.py: the floor the game lets its enemies walk on): mesh_points.

design-rogue-field-arena F1: the Hyrule Field circle (coop_rogue_arena.h kRows "HyruleField": middle FIELD_CENTRE,
radius FIELD_R) gets its own rows by scene (HyruleField_Child / _Adult): the floor markers inside the circle only (the
N5 "16 markers" count is for sealed rooms), and every exit actor of the scene (its loading zones, EXIT_ACTORS) as a
point (x, z) in kRogueFieldExits, which tests/lichii/rogue_arena_test.cpp holds at R + 30 m or more from the middle.
"""
import argparse
import math
import os
import sys

if __package__ in (None, ""):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    __package__ = "puppet_pack"  # noqa: A001

from . import navmesh  # noqa: E402
from .extra_spots import at, f, facing, is_ground  # noqa: E402

ARENAS = ("BarinadeStage", "GanondorfStage", "StalfosWeakStage")  # coop_rogue_run.h kArenas, by id
APART_M = 4.0
DOOR_M = 5.0  # the two landings of one door (4 m apart in the game's rooms)
# build-trial-arena-2-0145: a sealed room's floor is its start's level; markers more than HEIGHT_M above or under it lie
# on another floor (GanondorfStage has two 13-14 m under its floor) and are not the fight room's.
HEIGHT_M = 2.0
MOST_LEAST = 16
# build-trial-spots-0144 (rca-trial-no-spot-0144 fix 3): a still player needs spots near him. Every arena: SPREAD_LEAST
# markers, NEAR_LEAST of them NEAR_M from its arrival (a sealed room's StartPos, the field's pull-back land point).
SPREAD_LEAST = 8
NEAR_LEAST = 4
NEAR_M = (8.0, 25.0)
FIELD_LAND = (93.304, 148.669, 85.942)  # coop_rogue_arena.h kRows "HyruleField" land
# More floor the game itself proves in the arenas (rogue only; extra_spots.is_ground stays as it is): a floor tile
# (Ganon's room is all tiles), and where the game places an enemy that walks on the floor.
FLOOR_PREFIX = ("Obj_InsideGanonCastle_BrokenFloor_",)
FLOOR_ENEMIES = ("Enemy_Stalfos_Weak", "Enemy_Stalfos", "Enemy_Tektite_Blue", "Enemy_Tektite_Red", "Enemy_Moblin",
                 "Enemy_Wolfos", "Enemy_BabyDodongo", "Enemy_Dodongo", "Enemy_Stalchild", "Enemy_Gibdo",
                 "Enemy_ReDead", "Enemy_Dinolfos", "Enemy_LikeLike")
# The arenas that take walk mesh points too: a grid MESH_STEP_M apart, each with mesh MESH_EDGE_M around it at its own
# height (MESH_FLAT_M), so off the walls and the door's steps. StalfosWeakStage is short too, but no run has shown that
# its mesh is all good ground, so it keeps its markers only.
MESH_ARENAS = ("BarinadeStage",)
MESH_STEP_M = 5.0
MESH_EDGE_M = 1.5
MESH_FLAT_M = 0.3
FIELD_SCENES = ("HyruleField_Child", "HyruleField_Adult")  # coop_rogue_arena.h kRows "HyruleField", by age
FIELD_CENTRE = (100.0, 100.0)  # (x, z): coop_rogue_arena.h kRows' centre_x, centre_z
FIELD_R = 60.0                 # coop_rogue_arena.h kFieldR
EXIT_ACTORS = ("FieldAndDungeonEntranceEventRequestActor",)  # the field's loading zones (design-rogue-field-arena 2)


def is_floor(gyaml):
    """A sealed room's floor marker: extra_spots' ground kinds, a floor tile, a placed floor enemy (the field keeps
    is_ground: its placed enemies differ by age, and one age's markers stand for both)."""
    return is_ground(gyaml) or gyaml.startswith(FLOOR_PREFIX) or gyaml in FLOOR_ENEMIES


def arena_points(actors, floor=is_ground):
    """[(at, facing)]: the scene's floor markers ('floor' of its Gyaml), sorted, none within APART_M of an earlier one."""
    found = sorted({(at(a), facing(a)) for a in actors if floor(str(a.get("Gyaml", "")))})
    kept = []
    for p, face in found:
        if all((p[0] - q[0]) ** 2 + (p[1] - q[1]) ** 2 + (p[2] - q[2]) ** 2 >= APART_M * APART_M for q, _ in kept):
            kept.append((p, face))
    return kept


def mesh_points(faces, start, kept, in_room):
    """[(at, facing)]: walk mesh points of the fight room, on a grid about the start, none within APART_M of 'kept'."""
    if not faces:
        return []
    ring = [(MESH_EDGE_M * math.cos(k * math.pi / 4), MESH_EDGE_M * math.sin(k * math.pi / 4)) for k in range(8)]
    corners = [p for face in faces for p in face]
    out = []
    for i in range(math.ceil((min(p[0] for p in corners) - start[0]) / MESH_STEP_M),
                   math.floor((max(p[0] for p in corners) - start[0]) / MESH_STEP_M) + 1):
        for j in range(math.ceil((min(p[2] for p in corners) - start[2]) / MESH_STEP_M),
                       math.floor((max(p[2] for p in corners) - start[2]) / MESH_STEP_M) + 1):
            x, z = start[0] + i * MESH_STEP_M, start[2] + j * MESH_STEP_M
            y = navmesh.height(faces, x, z, start[1])
            if y is None or not in_room((x, y, z)):
                continue
            around = [navmesh.height(faces, x + dx, z + dz, y) for dx, dz in ring]
            if any(h is None or abs(h - y) > MESH_FLAT_M for h in around):
                continue
            if all(math.dist((x, y, z), q) >= APART_M for q, _ in kept):
                out.append(((x, y, z), (0.0, 0.0)))
    return out


def room_points(actors, faces=()):
    """A sealed arena's floor markers on its start's side of every door and within HEIGHT_M of its start's height: a
    run never leaves the fight room. Then the points of its walk mesh ('faces'), under the same rules.

    A door is a pair of DestinationAnchors that face away from each other within DOOR_M, one landing on each side."""
    starts = sorted(at(a) for a in actors if str(a.get("Gyaml", "")) == "StartPos")
    anchors = [(at(a), facing(a)) for a in actors if str(a.get("Gyaml", "")) == "DestinationAnchor"]
    if not starts:
        return arena_points(actors, is_floor)
    doors = []  # (middle x, middle z, the start's side x, z)
    for p, fp in anchors:
        for q, fq in anchors:
            gap = (p[0] - q[0], p[2] - q[2])
            away = fp[0] * fq[0] + fp[1] * fq[1] < -0.9 and gap[0] * fp[0] + gap[1] * fp[1] > 0.0
            if not away or math.hypot(*gap) > DOOR_M:
                continue
            middle = ((p[0] + q[0]) / 2, (p[2] + q[2]) / 2)
            if (starts[0][0] - middle[0]) * fp[0] + (starts[0][2] - middle[1]) * fp[1] > 0.0:
                doors.append((*middle, *fp))

    def in_room(p):
        x, y, z = p
        if abs(y - starts[0][1]) > HEIGHT_M:
            return False
        return all((x - mx) * fx + (z - mz) * fz > 0.0 for mx, mz, fx, fz in doors)

    kept = arena_points([a for a in actors if in_room(at(a))], is_floor)
    return kept + mesh_points(faces, starts[0], kept, in_room)


def arenas(scenes, meshes=None):
    """[(arena, [(at, facing)])] in kArenas order, then the field scenes' circle points (missing: no points).
    'meshes': {arena: walk mesh faces}.

    One Banc holds both ages' field (coop_rogue_arena.h kRows): an age with no marker of its own takes the other's."""
    sealed = [(name, room_points(scenes.get(name, []), (meshes or {}).get(name, ()))) for name in ARENAS]
    field = {name: field_points(scenes.get(name, [])) for name in FIELD_SCENES}
    either = next((points for points in field.values() if points), [])
    return sealed + [(name, field[name] or either) for name in FIELD_SCENES]


def inside(p, centre=FIELD_CENTRE, r=FIELD_R):
    return (p[0] - centre[0]) ** 2 + (p[2] - centre[1]) ** 2 <= r * r


def field_points(actors):
    """The circle's floor markers: arena_points of the scene, only those inside FIELD_R of FIELD_CENTRE."""
    return [(p, face) for p, face in arena_points(actors) if inside(p)]


def field_exits(scenes):
    """[(scene, (x, z))]: every exit actor of each field scene, sorted."""
    found = []
    for name in FIELD_SCENES:
        points = sorted({(at(a)[0], at(a)[2]) for a in scenes.get(name, []) if str(a.get("Gyaml", "")) in EXIT_ACTORS})
        found += [(name, p) for p in points]
    return found


def render(found, exits=()):
    lines = [
        "// Generated by tools/puppet_pack/rogue_spots.py from the game's Banc placements and walk meshes; do not edit.",
        "// The Trial of Courage arenas' floor points (x, y, z, door facing x, z), at least 4 m apart, and each",
        "// arena's range (coop_rogue_spawn.cpp ArenaSpots; design-rogue-hordes appendix C).",
        "constexpr CoopDifficulty::Marker kRogueSpots[] = {",
    ]
    ranges, n = [], 0
    for name, points in found:
        if points:
            lines.append(f"    // {name}")
        for p, (fx, fz) in points:
            lines.append(f"    {{{f(p[0])}, {f(p[1])}, {f(p[2])}, {f(fx)}, {f(fz)}}},")
        ranges.append((name, n, n + len(points)))
        n += len(points)
    lines.append("    {0.0f, 0.0f, 0.0f, 0.0f, 0.0f},  // (never empty; no arena's point)")
    lines.append("};")
    lines.append("constexpr RogueArenaSpots kRogueArenaSpots[] = {")
    for name, a, b in ranges:
        lines.append(f'    {{"{name}", {a}, {b}}},')
    lines.append("};")
    lines.append("// The field scenes' exit actors (x, z): the circle keeps R + 30 m from each (coop_rogue_arena.h).")
    lines.append("constexpr RogueFieldExit kRogueFieldExits[] = {")
    for name, (x, z) in exits:
        lines.append(f'    {{"{name}", {f(x)}, {f(z)}}},')
    lines.append('    {"", 0.0f, 0.0f},  // (never empty; no exit)')
    lines.append("};")
    return "\n".join(lines) + "\n"


def short(found):
    return [(name, len(points)) for name, points in found if len(points) < MOST_LEAST and name in ARENAS]


def arrivals(scenes):
    """{arena: (x, y, z)}: where a run puts its players (a sealed room's first StartPos; the field's land point)."""
    out = {name: FIELD_LAND for name in FIELD_SCENES}
    for name in ARENAS:
        starts = sorted(at(a) for a in scenes.get(name, []) if str(a.get("Gyaml", "")) == "StartPos")
        if starts:
            out[name] = starts[0]
    return out


def spread_short(found, arrive):
    """[(arena, markers, near)]: every arena under SPREAD_LEAST markers or under NEAR_LEAST within NEAR_M (flat) of
    its arrival (no arrival: none near)."""
    out = []
    for name, points in found:
        a = arrive.get(name)
        near = 0 if a is None else sum(
            1 for p, _ in points if NEAR_M[0] <= math.hypot(p[0] - a[0], p[2] - a[2]) <= NEAR_M[1])
        if len(points) < SPREAD_LEAST or near < NEAR_LEAST:
            out.append((name, len(points), near))
    return out


def main(argv=None):
    from .designed_enemies import scene_actors

    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--romfs", required=True, help="your own extracted game (holds Banc)")
    ap.add_argument("--out", required=True)
    args = ap.parse_args(argv)
    scenes = scene_actors(args.romfs)
    found = arenas(scenes, {name: navmesh.load(args.romfs, name) for name in MESH_ARENAS})
    exits = field_exits(scenes)
    with open(args.out, "w", newline="\n") as fh:
        fh.write(render(found, exits))
    for name, points in found:
        print(f"{name}: {len(points)} floor points")
    print(f"field exits: {len(exits)}")
    for name, count in short(found):
        print(f"N5: {name} has {count} markers, fewer than {MOST_LEAST}: the run adds learned points", file=sys.stderr)
    spread = spread_short(found, arrivals(scenes))
    for name, count, near in spread:
        print(f"spread: {name} has {count} markers ({SPREAD_LEAST} wanted), {near} of them {NEAR_M[0]:g}-{NEAR_M[1]:g} m "
              f"from its arrival ({NEAR_LEAST} wanted)", file=sys.stderr)
    return 1 if short(found) or spread else 0


if __name__ == "__main__":
    sys.exit(main())
