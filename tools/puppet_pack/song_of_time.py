"""Checks the Song of Time signs' saved bools of lichii/hook/coop_dungeon.cpp (kSongOfTimeFlags).

Run by a developer against their own romfs dump; nothing from the game is in this tool:

    python -m puppet_pack.song_of_time --romfs <romfs>

Each `Obj_SongOfTimeSign_A_01` placement has a saved Bool, a member of the GameDataList struct
`IsSongOfTimeSymbolChangeState`:

    IsSongOfTimeSymbolChangeState.<the sign placement's Hash, decimal>

The sign's AI writes it only with `isSaveGameData`, so the table holds those signs. A placement that does not name
`isSaveGameData` is saved: the sign's own blackboard table gives true for it. The tool FAILS unless every
sign's bool is a member of the struct (Hash and Value both) and in the Bool table, every member has a sign, and
the table has exactly the saved signs with the same hash, scene and `isOnceOnly`.
"""
import argparse
import glob
import os
import re
import sys

if __package__ in (None, ""):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    __package__ = "puppet_pack"  # noqa: A001

from . import byml, zs  # noqa: E402
from .autogen_flags import murmur3  # noqa: E402
from .eye_switches import _int  # noqa: E402

STRUCT = "IsSongOfTimeSymbolChangeState"
SIGN = "Obj_SongOfTimeSign_A_01"
SOURCE = os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
                      "lichii", "hook", "coop_dungeon.cpp")


class SongOfTimeError(ValueError):
    pass


def bool_name(sign):
    return f"{STRUCT}.{sign}"


def signs(bancs):
    """bancs: [(scene, Banc document)]. -> [row] sorted by bool hash, one per sign Hash:
    {hash, scene, sign, once, saved}. A child and an adult map may place the same sign."""
    rows = {}
    for scene, root in bancs:
        for a in root.get("Actors", []) or []:
            if a.get("Gyaml", "") != SIGN:
                continue
            sign = _int(a["Hash"])
            dyn = a.get("Dynamic", {}) or {}
            row = {"hash": murmur3(bool_name(sign)), "scene": scene, "sign": sign,
                   "once": bool(dyn.get("isOnceOnly")), "saved": bool(dyn.get("isSaveGameData", True))}
            if rows.setdefault(sign, row) != row:
                raise SongOfTimeError(f"sign {sign} placed twice and differs ({rows[sign]} / {row})")
    return sorted(rows.values(), key=lambda r: r["hash"])


def table(source):
    """coop_dungeon.cpp's text -> [(bool hash, scene, sign, once)] of kSongOfTimeFlags."""
    m = re.search(r"kSongOfTimeFlags\s*=[^\n]*\n(.*?)\n\}\);", source, re.S)
    if not m:
        raise SongOfTimeError("no kSongOfTimeFlags table")
    rows = re.findall(r'\{(0x[0-9a-f]+), "(\w+)", (\d+)ull, (true|false)\}', m.group(1))
    if len(rows) != m.group(1).count("{0x"):
        raise SongOfTimeError("a kSongOfTimeFlags row did not parse")
    return [(int(h, 16), scene, int(sign), once == "true") for h, scene, sign, once in rows]


def check(rows, members, bools, tab):
    """rows: signs(); members: {member Hash: Value} of the struct; bools: Bool hashes; tab: table()."""
    errors = []
    seen = set()
    for r in rows:
        m = murmur3(str(r["sign"]))
        if members.get(m) != r["hash"]:
            errors.append(f"{r['scene']} sign {r['sign']}: not in {STRUCT} as {r['hash']:#010x}")
        seen.add(m)
    for m, v in sorted(members.items()):
        if m not in seen:
            errors.append(f"{STRUCT} member {m:#010x} (bool {v:#010x}) has no sign")
        if v not in bools:
            errors.append(f"{STRUCT} member {m:#010x}: bool {v:#010x} is not in the Bool table")
    want = sorted((r["hash"], r["scene"], r["sign"], r["once"]) for r in rows if r["saved"])
    for row in sorted(set(want) - set(tab)):
        errors.append(f"not in the table: {row}")
    for row in sorted(set(tab) - set(want)):
        errors.append(f"the table has a row the game has not: {row}")
    if len(tab) != len(set(tab)):
        errors.append("the table has a row twice")
    if errors:
        raise SongOfTimeError("\n".join(errors))


def read_romfs(romfs):
    """-> (rows, members, bools) read from the romfs."""
    dicts = zs.Dicts.from_romfs(romfs)

    def load(path):
        with open(path, "rb") as f:
            return byml.loads(dicts.decompress(f.read()))

    bancs = [(os.path.basename(os.path.dirname(p)), load(p))
             for p in sorted(glob.glob(os.path.join(romfs, "Banc", "*", "*.bcett.byml.zs")))]
    data = load(os.path.join(romfs, "GameData", "GameDataList.Product.110.byml.zs"))["Data"]
    want = murmur3(STRUCT)
    for s in data.get("Struct", []) or []:
        if _int(s["Hash"]) == want:
            members = {_int(m["Hash"]): _int(m["Value"]) for m in s.get("DefaultValue", []) or []}
            return signs(bancs), members, {_int(b["Hash"]) for b in data["Bool"]}
    raise SongOfTimeError(f"no struct {STRUCT} in GameDataList")


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    p.add_argument("--romfs", required=True)
    a = p.parse_args(argv)
    rows, members, bools = read_romfs(a.romfs)
    with open(SOURCE, encoding="utf-8") as f:
        tab = table(f.read())
    try:
        check(rows, members, bools, tab)
    except SongOfTimeError as e:
        print(f"song_of_time: FAIL\n{e}", file=sys.stderr)
        return 1
    print(f"song_of_time: OK, {len(rows)} signs, {len(tab)} saved bools in the table")
    return 0


if __name__ == "__main__":
    sys.exit(main())
