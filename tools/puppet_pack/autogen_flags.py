"""Prints the unnamed room-state bools of lichii/hook/coop_dungeon.cpp (kAutogenFlags).

Run by a developer against their own romfs dump; nothing from the game is in this tool:

    python -m puppet_pack.autogen_flags --romfs <romfs> --saves <progress.sav>... [--all]
    python -m puppet_pack.autogen_flags --romfs <romfs> --capstans   (kCapstanDirs, the mirrors' saved Ints)
    python -m puppet_pack.autogen_flags --romfs <romfs> --instances [--saves <progress.sav>...]
                                                    (kOpenHoles and kLiveKeys, what a placed object saves itself)

Every scene of Banc is read (the dungeons' and, since flag-census phase 2, the overworld's). A name is
only right if the game saves it: with --saves, a scene with any hash missing from the Bool table of any
save given is left out whole and named in the output (a "// left out" line), so a wrong guess of the
naming in one scene cannot reach the table.

A room's logic graph can keep a saved bool that has no name in GameDataList: the node
`OperateGameDataAllocAutogenGameData` (inputs IsWrite and, for some, Bool) makes one for its
placement. The game names it

    AutogenGameDataLogicNode.<AiGroup Hash><module path><__GUIDHash as a signed int>

and stores Murmur3 x86 32 (seed 0) of that name in the save's Bool table, as any named flag.
<AiGroup Hash> is the top-level AiGroup's Hash (Banc/<scene>/*.bcett.byml), <module path> is ""
for the group's own graph and, for a nested module, its reference's Path without the last part,
with the "/" left out ("_85c6/_4c4c/AiGroup" -> "_85c6_4c4c"); __GUIDHash is the node's int
immediate. Read from the files and checked against a game three ways (fire-temple-a):
  - the Deku Tree torch plate's bool, seen set in a game (deku-test): 0x0f8f3fa3 =
    "AutogenGameDataLogicNode.1272800122779183173172078894";
  - the Fire Temple's big pillar: its event flow waits on the name itself
    (Event/EventFlow/FireTemple_Gimmick, FireTemple_LargePillarFallCamera,
    EventWaitUntilGameDataTrueWithTimeOut "AutogenGameDataLogicNode.15744991116824525035-1232849570");
  - every name this tool makes for the 13 dungeons, nested modules too, is in the Bool table of
    every save on the developer's PC (1196 saves), and no other spelling tried was; the overworld's
    92 (Gerudo Fortress's 12 switch shutters, 80 gossip stones' fairies) are in every save of
    coord test-saves (flag-census phase 2, 2026-12-13).

Each bool is printed with what writes it (the node feeding IsWrite) and a kind:
  room    a room's gimmick state, written true once: a pillar or floor hammered down
          (ActorLogicHammerDrop.Buried), a hammer block stack's piece or the whole stack gone
          (Gimmick_Hammer_Destruction_*), an event asker's EventBool (a trap chest sprung, the
          Deku torch plate, a silver rupee group's reveal), a step switch's first press, a Gerudo
          Fortress switch shutter opened (GerudoFortress_SwitchShutterSet: IsWrite from its OR,
          Bool held at 1)
  player  one player's own: the refill respawns (a pot, grass or a gossip stone's fairy that
          comes back when THAT player is out of bombs, arrows or sticks: Bool and IsWrite from an
          OperateANDPulse on the actor's Dead), and a record that the player walked into an area
Only "room" ones are shared (--all prints both).
"""
import argparse
import glob
import os
import re
import struct
import sys

if __package__ in (None, ""):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    __package__ = "puppet_pack"  # noqa: A001

from . import byml, zs  # noqa: E402
from .eye_switches import _int, read_graph  # noqa: E402

NODE = "OperateGameDataAllocAutogenGameData"
# The dungeon scenes (coop_dungeon.cpp's kDungeonScenes); the tool reads every scene, these are only named.
DUNGEONS = ("BottomOfTheWell", "DodongoCavern", "FireTemple", "ForestTemple", "GanonCastle",
            "GerudoTrainingGround", "IceCavern", "InsideGanonCastle", "InsideJabuJabuBelly",
            "InsideTheDekuTree", "ShadowTemple", "SpiritTemple", "WaterTemple")
SAVE_MAGIC = 0x01020304
SAVE_TABLE = 0x20
SAVE_END = 0x20  # the type opener after the last type
PREFIX = "AutogenGameDataLogicNode."


def murmur3(data, seed=0):
    """Murmur3 x86 32, the game's flag hash."""
    if isinstance(data, str):
        data = data.encode("utf-8")
    c1, c2 = 0xCC9E2D51, 0x1B873593
    h = seed
    n = len(data) // 4

    def rotl(x, r):
        return ((x << r) | (x >> (32 - r))) & 0xFFFFFFFF

    for i in range(n):
        k = int.from_bytes(data[4 * i:4 * i + 4], "little")
        k = rotl((k * c1) & 0xFFFFFFFF, 15)
        h ^= (k * c2) & 0xFFFFFFFF
        h = (rotl(h, 13) * 5 + 0xE6546B64) & 0xFFFFFFFF
    tail = data[4 * n:]
    k = 0
    for j in range(len(tail) - 1, -1, -1):
        k ^= tail[j] << (8 * j)
    if tail:
        k = rotl((k * c1) & 0xFFFFFFFF, 15)
        h ^= (k * c2) & 0xFFFFFFFF
    h ^= len(data)
    h ^= h >> 16
    h = (h * 0x85EBCA6B) & 0xFFFFFFFF
    h ^= h >> 13
    h = (h * 0xC2B2AE35) & 0xFFFFFFFF
    return h ^ (h >> 16)


def module_path(ref_path):
    """A nested module's part of the name: its reference's Path without the last part, no "/"."""
    return "".join(ref_path.split("/")[:-1])


def flag_name(group_hash, path, guid):
    """The bool's name; guid is the node's __GUIDHash as stored (an unsigned 32-bit word)."""
    signed = guid - (1 << 32) if guid >= 1 << 31 else guid
    return f"{PREFIX}{group_hash}{path}{signed}"


def int_immediates(data):
    """[{name: value}] per node: its int immediates (__GUIDHash among them)."""
    u32 = lambda o: struct.unpack_from("<I", data, o)[0]  # noqa: E731
    pool = u32(0x24)

    def text(o):
        return data[pool + o: data.index(b"\0", pool + o)].decode("utf-8", "replace")

    commands, count, imm = u32(0x0C), u32(0x10), u32(0x2C)
    table = u32(imm)
    out = []
    for i in range(count):
        body = u32(0x74 + commands * 0x18 + i * 0x3C + 0x14)
        first, n = u32(body), u32(body + 4)
        out.append({text(u32(table + 0x0C * k)): u32(table + 0x0C * k + 8) for k in range(first, first + n)})
    return out


def _source(nodes, node, plug_in):
    """'type[instance].plug' of the node feeding `plug_in`, or ''."""
    for name, src, out in node["in"]["bool"]:
        if name == plug_in and 0 <= src < len(nodes):
            s = nodes[src]
            outs = s["out"]["bool"]
            inst = s["imm"].get("InstanceName", "")
            return f"{s['type']}[{inst}].{outs[out] if 0 <= out < len(outs) else out}"
    return ""


def kind_of(nodes, node, graph_name=""):
    """("room" or "player", why)."""
    if graph_name.startswith("GossipStoneWithFairySpirit"):
        return "player", "a gossip stone's fairy (one player's song)"
    write = _source(nodes, node, "IsWrite")
    value = _source(nodes, node, "Bool")
    if value and write.startswith("OperateANDPulse"):
        return "player", "a refill respawn (written when that player's actor breaks)"
    if write.startswith("OperateANDFixInputTrue"):
        # Ganon's Castle room 24: set as the player walks into an area (HoldActorObserver on Player).
        src = [n for n in node["in"]["bool"] if n[0] == "IsWrite"][0][1]
        feed = _source(nodes, nodes[src], "BoolMulti")
        if "HoldActorObserverBySensorHitInfo" in feed:
            return "player", "one player walked into an area"
    return "room", write


def save_bools(data):
    """The Bool hashes of a saved game's flag table (progress.sav: openers (0, type) 0..0x1f, then the end)."""
    if len(data) < SAVE_TABLE or struct.unpack_from("<I", data, 0)[0] != SAVE_MAGIC:
        raise ValueError("not a saved game (magic)")
    pool = struct.unpack_from("<I", data, 8)[0]
    out, kind, at = set(), None, SAVE_TABLE
    while at + 8 <= min(pool, len(data)):
        first, second = struct.unpack_from("<II", data, at)
        if first == 0:
            if second == SAVE_END:
                return out
            kind = second
        elif kind == 0:
            out.add(first)
        at += 8
    raise ValueError("no end record before the pool")


def checked(rows, bool_sets):
    """(rows kept, {scene: (missing, total)} left out): a scene stays only when every hash of it is in every set."""
    by_scene = {}
    for r in rows:
        by_scene.setdefault(r[1], []).append(r)
    kept, left = [], {}
    for scene, rs in by_scene.items():
        missing = sum(1 for r in rs if not all(r[0] in s for s in bool_sets))
        if missing:
            left[scene] = (missing, len(rs))
        else:
            kept += rs
    return sorted(kept, key=lambda r: (r[1], r[0])), left


def autogen_flags(romfs, dicts=None, scenes=None):
    """[(hash, scene, graph, writer, kind, name)] sorted by scene and hash, one per bool."""
    if dicts is None:
        dicts = zs.Dicts.from_romfs(romfs)
    graphs = {}

    def graph(logic):
        path = os.path.join(romfs, "Logic", os.path.basename(str(logic)) + "b")
        if path not in graphs:
            if os.path.exists(path):
                with open(path, "rb") as f:
                    data = f.read()
                graphs[path] = (read_graph(data)[0], int_immediates(data))
            else:
                graphs[path] = None
        return graphs[path]

    found = {}
    for folder in sorted(glob.glob(os.path.join(romfs, "Banc", "*"))):
        scene = os.path.basename(folder)
        if scenes is not None and scene not in scenes:
            continue
        for path in sorted(glob.glob(os.path.join(folder, "*.bcett.byml.zs"))):
            with open(path, "rb") as f:
                root = byml.loads(dicts.decompress(f.read()))
            for g in root.get("AiGroups", []) or []:
                top = _int(g["Hash"])
                mods = [("", g.get("Logic", ""))]
                mods += [(module_path(r["Path"]), r["Logic"]) for r in g.get("References", []) or []
                         if "Logic" in r]
                for mpath, logic in mods:
                    gr = graph(logic)
                    if gr is None:
                        continue
                    nodes, ints = gr
                    for i, node in enumerate(nodes):
                        if node["type"] != NODE or "__GUIDHash" not in ints[i]:
                            continue
                        name = flag_name(top, mpath, ints[i]["__GUIDHash"])
                        h = murmur3(name)
                        graph_name = os.path.basename(str(logic)).split(".")[0]
                        kind, why = kind_of(nodes, node, graph_name)
                        found.setdefault(h, (h, scene, graph_name, why, kind, name))
    return sorted(found.values(), key=lambda r: (r[1], r[0]))


# The Spirit Temple's turning mirrors' saved direction (coop_dungeon.cpp kCapstanDirs, design-sync-holes-sweep
# phase 3). The mirror's AI (Obj_SpiritTemple_CapstanMirror_A_01.root: QueryGetGameDataInt, OneShotSetGameDataInt,
# GameBancParam) keeps one saved Int per placement, a member of the GameDataList struct CapstanMirrorDirIndex:
#     CapstanMirrorDirIndex.<the mirror placement's Hash, decimal>
# with member Hash = murmur3(str(placement Hash)) and Value = murmur3(full name), as the locked doors' bools.
CAPSTAN = "Obj_SpiritTemple_CapstanMirror_A_01"
CAPSTAN_STRUCT = "CapstanMirrorDirIndex"
SAVED = 8  # GameDataList ResetTypeValue of a saved flag
SOURCE = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
                      "lichii", "hook", "coop_dungeon.cpp")


def capstans(bancs):
    """bancs: [(scene, Banc document)] -> [(Int hash, room, placement Hash)] sorted by hash, one per mirror."""
    rows = {}
    for _scene, root in bancs:
        for a in root.get("Actors", []) or []:
            if a.get("Gyaml", "") != CAPSTAN:
                continue
            mirror = _int(a["Hash"])
            room = int((a.get("Dynamic", {}) or {}).get("DefaultDungeonRoomIndex", 0))
            rows[mirror] = (murmur3(f"{CAPSTAN_STRUCT}.{mirror}"), room, mirror)
    return sorted(rows.values())


def capstan_table(source):
    """coop_dungeon.cpp's text -> [(Int hash, room, placement Hash)] of kCapstanDirs."""
    m = re.search(r"kCapstanDirs\s*=[^\n]*\n(.*?)\n\}\);", source, re.S)
    if not m:
        raise ValueError("no kCapstanDirs table")
    rows = re.findall(r"\{(0x[0-9a-f]+), (\d+), (\d+)ull\}", m.group(1))
    if len(rows) != m.group(1).count("{0x"):
        raise ValueError("a kCapstanDirs row did not parse")
    return [(int(h, 16), int(room), int(mirror)) for h, room, mirror in rows]


def check_capstans(rows, members, ints, tab):
    """rows: capstans(); members: {member Hash: Value} of the struct; ints: {Int hash: ResetTypeValue};
    tab: capstan_table(). -> list of errors (empty: the table is the game's)."""
    errors = []
    seen = set()
    for h, _room, mirror in rows:
        m = murmur3(str(mirror))
        if members.get(m) != h:
            errors.append(f"mirror {mirror}: not in {CAPSTAN_STRUCT} as {h:#010x}")
        if ints.get(h) != SAVED:
            errors.append(f"mirror {mirror}: Int {h:#010x} is not a saved Int ({ints.get(h)})")
        seen.add(m)
    for m, v in sorted(members.items()):
        if m not in seen:
            errors.append(f"{CAPSTAN_STRUCT} member {m:#010x} (Int {v:#010x}) has no mirror")
    if sorted(tab) != list(tab):
        errors.append("the table is not sorted by hash")
    for row in sorted(set(rows) ^ set(tab)):
        errors.append(f"{'not in the table' if row in rows else 'not a placed mirror'}: {row}")
    return errors


def read_capstans(romfs, dicts=None):
    """-> (rows, members, ints) read from the romfs."""
    if dicts is None:
        dicts = zs.Dicts.from_romfs(romfs)

    def load(path):
        with open(path, "rb") as f:
            return byml.loads(dicts.decompress(f.read()))

    bancs = [(os.path.basename(os.path.dirname(p)), load(p))
             for p in sorted(glob.glob(os.path.join(romfs, "Banc", "*", "*.bcett.byml.zs")))]
    data = load(os.path.join(romfs, "GameData", "GameDataList.Product.110.byml.zs"))["Data"]
    want = murmur3(CAPSTAN_STRUCT)
    for s in data.get("Struct", []) or []:
        if _int(s["Hash"]) == want:
            members = {_int(m["Hash"]): _int(m["Value"]) for m in s.get("DefaultValue", []) or []}
            ints = {_int(r["Hash"]): r.get("ResetTypeValue") for r in data.get("Int", []) or []}
            return capstans(bancs), members, ints
    raise ValueError(f"no struct {CAPSTAN_STRUCT} in GameDataList")


HOLE = "Obj_InsideJabu_Jabu_Hole_"
HOLE_STRUCT = "IsOpenHole"
BONE = "Obj_Gerudo_CowBoneDecoration_"
ONE_TIME = 24  # ResetTypeValue of a saved flag or key the game never resets
PER_VISIT = 88  # ResetTypeValue of a placement's key the game resets with its area (a pot's)
OWN_SCENES = ("DreamWorld",)  # the dream battles: one player's own


def instances(bancs, members, keys):
    """What a placed object's own AI saves (design-census-families-rest phase 11).
    bancs: [(scene, Banc document)]; members: {member Hash: Value} of HOLE_STRUCT; keys: {placement Hash:
    ResetTypeValue} of Bool64bitKey. -> (holes [(Bool hash, scene, placement Hash)] sorted: every Jabu hole with a
    member; bones [(placement Hash, scene, actor)] sorted by scene, actor, Hash: every cow bone with a key)."""
    holes, bones = set(), set()
    for scene, root in bancs:
        for a in root.get("Actors", []) or []:
            name, placement = a.get("Gyaml", ""), _int(a.get("Hash", 0))
            if name.startswith(HOLE) and murmur3(str(placement)) in members:
                holes.add((murmur3(f"{HOLE_STRUCT}.{placement}"), scene, placement))
            elif name.startswith(BONE) and scene not in OWN_SCENES and placement in keys:
                bones.add((placement, scene, name))
    return sorted(holes), sorted(bones, key=lambda r: (r[1], r[2], r[0]))


def instance_tables(source):
    """coop_dungeon.cpp's text -> (rows of kOpenHoles, rows of kLiveKeys), as instances() gives them."""
    out = []
    for table, row in (("kOpenHoles", r'\{(0x[0-9a-f]+), "(\w+)", (\d+)ull\}'),
                       ("kLiveKeys", r'\{(0x[0-9a-f]+), "(\w+)", "(\w+)"\}')):
        m = re.search(table + r"\s*=[^\n]*\n(.*?)\n\}\);", source, re.S)
        if not m:
            raise ValueError(f"no {table} table")
        rows = re.findall(row, m.group(1))
        if len(rows) != m.group(1).count("{0x"):
            raise ValueError(f"a {table} row did not parse")
        out.append(rows)
    return ([(int(h, 16), scene, int(p)) for h, scene, p in out[0]],
            [(int(k, 16), scene, name) for k, scene, name in out[1]])


def check_instances(holes, bones, members, bools, keys, tabs, bool_sets=()):
    """holes, bones: instances(); members, keys: its inputs; bools: {Bool hash: ResetTypeValue}; tabs:
    instance_tables(); bool_sets: save_bools() of each save. -> list of errors (empty: the tables are the game's)."""
    errors = []
    for h, _scene, placement in holes:
        if members.get(murmur3(str(placement))) != h:
            errors.append(f"hole {placement}: not in {HOLE_STRUCT} as {h:#010x}")
        if bools.get(h) != ONE_TIME:
            errors.append(f"hole {placement}: Bool {h:#010x} is not a saved Bool ({bools.get(h)})")
        if not all(h in s for s in bool_sets):
            errors.append(f"hole {placement}: Bool {h:#010x} is not in every save's Bool table")
    for m in sorted(set(members) - {murmur3(str(p)) for _h, _s, p in holes}):
        errors.append(f"{HOLE_STRUCT} member {m:#010x} has no hole")
    for placement, scene, name in bones:
        if keys[placement] != PER_VISIT:
            errors.append(f"{scene} {name} {placement:#018x}: key of reset type {keys[placement]}, not {PER_VISIT}")
    for what, rows, tab in (("kOpenHoles", holes, tabs[0]), ("kLiveKeys", bones, tabs[1])):
        if list(rows) != list(tab):
            errors.append(f"{what} is not the game's: {sorted(set(rows) ^ set(tab)) or 'order'}")
    return errors


def read_instances(romfs, dicts=None):
    """-> (holes, bones, members, bools, keys) read from the romfs."""
    if dicts is None:
        dicts = zs.Dicts.from_romfs(romfs)

    def load(path):
        with open(path, "rb") as f:
            return byml.loads(dicts.decompress(f.read()))

    bancs = [(os.path.basename(os.path.dirname(p)), load(p))
             for p in sorted(glob.glob(os.path.join(romfs, "Banc", "*", "*.bcett.byml.zs")))]
    data = load(os.path.join(romfs, "GameData", "GameDataList.Product.110.byml.zs"))["Data"]
    members = {}
    for s in data.get("Struct", []) or []:
        if _int(s["Hash"]) == murmur3(HOLE_STRUCT):
            members = {_int(m["Hash"]): _int(m["Value"]) for m in s.get("DefaultValue", []) or []}
    if not members:
        raise ValueError(f"no struct {HOLE_STRUCT} in GameDataList")
    bools = {_int(r["Hash"]): r.get("ResetTypeValue") for r in data.get("Bool", []) or []}
    keys = {_int(r["Hash"]): r.get("ResetTypeValue") for r in data.get("Bool64bitKey", []) or []}
    return (*instances(bancs, members, keys), members, bools, keys)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    p.add_argument("--romfs", required=True)
    p.add_argument("--saves", nargs="+",
                   help="progress.sav files: a scene with a hash missing from any of their Bool tables is left out")
    p.add_argument("--all", action="store_true", help="also the player-own ones (as comments)")
    p.add_argument("--capstans", action="store_true",
                   help="check coop_dungeon.cpp's kCapstanDirs against the romfs (the mirrors' saved Ints) and print it")
    p.add_argument("--instances", action="store_true",
                   help="check coop_dungeon.cpp's kOpenHoles and kLiveKeys against the romfs (and --saves) and print them")
    a = p.parse_args(argv)
    if a.instances:
        holes, bones, members, bools, keys = read_instances(a.romfs)
        for h, scene, placement in holes:
            print(f'    {{{h:#010x}, "{scene}", {placement}ull}},')
        for placement, scene, name in bones:
            print(f'    {{{placement:#018x}, "{scene}", "{name}"}},')
        sets = []
        for path in a.saves or []:
            with open(path, "rb") as f:
                sets.append(save_bools(f.read()))
        with open(SOURCE, encoding="utf-8") as f:
            errors = check_instances(holes, bones, members, bools, keys, instance_tables(f.read()), sets)
        if errors:
            print("autogen_flags --instances: FAIL\n" + "\n".join(errors), file=sys.stderr)
            return 1
        print(f"autogen_flags --instances: OK, {len(holes)} holes, {len(bones)} cow bones, {len(sets)} saves",
              file=sys.stderr)
        return 0
    if a.capstans:
        rows, members, ints = read_capstans(a.romfs)
        with open(SOURCE, encoding="utf-8") as f:
            errors = check_capstans(rows, members, ints, capstan_table(f.read()))
        for h, room, mirror in rows:
            print(f"    {{{h:#010x}, {room}, {mirror}ull}},")
        if errors:
            print("autogen_flags --capstans: FAIL\n" + "\n".join(errors), file=sys.stderr)
            return 1
        print(f"autogen_flags --capstans: OK, {len(rows)} mirrors", file=sys.stderr)
        return 0
    if not a.saves:
        p.error("--saves is required (unless --capstans or --instances)")
    bool_sets = []
    for path in a.saves:
        with open(path, "rb") as f:
            bool_sets.append(save_bools(f.read()))
    rows, left = checked(autogen_flags(a.romfs), bool_sets)
    for scene, (missing, total) in sorted(left.items()):
        print(f"    // left out: {scene}: {missing} of {total} names not in every save's Bool table")
    for h, scene, graph_name, why, kind, name in rows:
        if kind != "room" and not a.all:
            continue
        lead = "    " if kind == "room" else "    // not shared: "
        print(f'{lead}{{{h:#010x}, "{scene}", "{graph_name}: {why}"}},')
    return 0


if __name__ == "__main__":
    sys.exit(main())
