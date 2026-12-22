"""Writes lichii/hook/coop_lift_solids.inc: the collision solid of every motor lift.

    python -m puppet_pack.lift_solids --romfs <romfs> --out lichii/hook/coop_lift_solids.inc
    python -m puppet_pack.lift_solids --nup <game.nup> --out lichii/hook/coop_lift_solids.inc

A motor lift: an actor with an UpDownLift game parameter (the lift AI drives a physics slider with MoveForce)
whose own body is Dynamic. A body put inside such a lift works against its motor; a lift of any other motion type
(Kinematic, Static) is moved by place and cannot be held back, so it is not in the table.

One line per lift, read from its own files (PhysicsRef -> ControllerSet -> shape; each $parent chain followed):
the lowest and highest point of its shape and the outline seen from above (the convex hull of every part), all
metres from the actor's place, and MoveDistance (0: its files do not say). Nothing from the game is in this tool.
"""
import argparse
import glob
import itertools
import math
import os
import sys

if __package__ in (None, ""):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    __package__ = "puppet_pack"  # noqa: A001

from . import byml, sarc, zs  # noqa: E402
from .autogen_flags import murmur3  # noqa: E402

DYNAMIC = murmur3("Dynamic")
ZERO = {"X": 0.0, "Y": 0.0, "Z": 0.0}


class LiftSolidError(ValueError):
    pass


def number(v):
    """A byml value (a plain number or a typed one) as a Python number."""
    return getattr(v, "v", getattr(v, "value", v))


def pack_path(ref):
    """`Work/X.gyml` or `?X.bgyml` -> the pack's file name."""
    ref = ref.lstrip("?")
    if ref.startswith("Work/"):
        ref = ref[len("Work/"):]
    return ref[:-len(".gyml")] + ".bgyml" if ref.endswith(".gyml") else ref


def merged(files, path):
    """A param file with its $parent chain merged under it (a parent outside the pack adds nothing)."""
    out = {}
    seen = set()
    while path in files and path not in seen:
        seen.add(path)
        own = files[path]
        for k, v in own.items():
            if k == "Components" and isinstance(out.get(k), dict):
                out[k] = {**v, **out[k]}
            else:
                out.setdefault(k, v)
        parent = own.get("$parent")
        if not parent:
            break
        path = pack_path(parent)
    return out


def hull(points):
    """The convex hull of (x, z) points, counterclockwise, no point on a line between two others."""
    pts = sorted(set(points))
    if len(pts) < 3:
        return pts

    def half(ps):
        out = []
        for p in ps:
            while len(out) >= 2 and ((out[-1][0] - out[-2][0]) * (p[1] - out[-2][1])
                                     - (out[-1][1] - out[-2][1]) * (p[0] - out[-2][0])) <= 1e-9:
                out.pop()
            out.append(p)
        return out[:-1]
    return half(pts) + half(reversed(pts))


def xyz(v):
    return tuple(float(number(v[a])) for a in "XYZ")


def solid(shape):
    """-> (bottom, top, outline) of a shape made of polytopes and boxes."""
    points = []
    for kind, parts in shape.items():
        if kind in ("AutoCalc", "$parent") or not parts:
            continue
        if kind not in ("Polytope", "Box"):
            raise LiftSolidError(f"a {kind} part is not read")
        for p in parts:
            if any(abs(c) > 1e-6 for c in xyz(p.get("OffsetRotation", ZERO))):
                raise LiftSolidError("a turned part is not read")
            off = xyz(p.get("OffsetTranslation", ZERO))
            if kind == "Box":
                at, half = xyz(p.get("Center", ZERO)), xyz(p["HalfExtents"])
                corners = [tuple(c + s * h for c, s, h in zip(at, sign, half))
                           for sign in itertools.product((-1, 1), repeat=3)]
            else:
                corners = [xyz(v) for v in p["Vertices"]]
            points += [tuple(a + b for a, b in zip(v, off)) for v in corners]
    if not points:
        raise LiftSolidError("no part")
    ys = [p[1] for p in points]
    return min(ys), max(ys), hull([(round(p[0], 2), round(p[2], 2)) for p in points])


def lift(name, files):
    """-> (name, bottom, top, travel, outline) of an actor's files (path -> param), or None: no motor lift."""
    params = [p for p in files if p.startswith("GameParameter/UpDownLift/")]
    if not params:
        return None
    own = [p for p in params if os.path.basename(p).split(".")[0] == name]
    if not own:
        raise LiftSolidError(f"{name}: no UpDownLift parameter of its own")
    actor = merged(files, f"Actor/{name}.engine__actor__ActorParam.bgyml")
    physics = merged(files, pack_path(actor["Components"]["PhysicsRef"]))
    control = merged(files, pack_path(physics["ControllerSetPath"]))
    bodies = [merged(files, pack_path(b["FilePath"])) for b in control["RigidBodyEntityNamePathAry"]]
    if not any(int(number(b.get("MotionType", 0))) == DYNAMIC for b in bodies):
        return None
    names = {b.get("ShapeName") for b in bodies}
    shapes = [pack_path(s["FilePath"]) for s in control["ShapeNamePathAry"] if s["Name"] in names]
    if len(shapes) != 1:
        raise LiftSolidError(f"{name}: {len(shapes)} body shapes")
    bottom, top, outline = solid(files[shapes[0]])
    travel = float(number(merged(files, own[0]).get("MoveDistance", 0.0)))
    return name, bottom, top, travel, outline


def table(rows):
    """The .inc file's lines."""
    out = ["// Written by tools/puppet_pack/lift_solids.py: do not edit.",
           "// name, bottom, top, travel, outline from above (x, z), metres from the actor's place."]
    for name, bottom, top, travel, outline in sorted(rows):
        pts = ", ".join(f"{{{x:.2f}f, {z:.2f}f}}" for x, z in outline)
        out.append(f'{{"{name}", {bottom:.2f}f, {top:.2f}f, {travel:.2f}f, {len(outline)}, {{{{{pts}}}}}}},')
    return out


def lifts(packs):
    """`packs`: (actor name, raw sarc) of every Obj_ actor."""
    rows = []
    for name, raw in packs:
        if b"UpDownLift" not in raw:
            continue
        files = {p: byml.loads(d) for p, d in sarc.read(raw).items() if p.endswith(".bgyml")}
        row = lift(name, files)
        if row is not None:
            rows.append(row)
    return rows


def packs_of(a):
    end = ".pack.zs"
    if a.romfs:
        dicts = zs.Dicts.from_romfs(a.romfs)
        for path in sorted(glob.glob(os.path.join(a.romfs, "Pack", "Actor", "Obj_*" + end))):
            with open(path, "rb") as f:
                yield os.path.basename(path)[:-len(end)], dicts.decompress(f.read())
        return
    from . import nup
    with nup.Nup(a.nup) as n:
        dicts = zs.Dicts(n.read("Pack/ZsDic.pack.zs"))
        for entry in n.listdir("Pack/Actor"):
            name = entry if isinstance(entry, str) else entry[0]
            if name.startswith("Obj_") and name.endswith(end):
                yield name[:-len(end)], dicts.decompress(n.read("Pack/Actor/" + name))


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    src = p.add_mutually_exclusive_group(required=True)
    src.add_argument("--romfs")
    src.add_argument("--nup")
    p.add_argument("--out", required=True)
    a = p.parse_args(argv)
    rows = lifts(packs_of(a))
    if not rows or any(not math.isfinite(v) for r in rows for v in r[1:4]):
        print("lift_solids: FAIL: no motor lift read", file=sys.stderr)
        return 1
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(table(rows)) + "\n")
    print(f"lift_solids: {len(rows)} motor lifts -> {a.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
