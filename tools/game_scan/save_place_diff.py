"""Which saved flags differ between two saved games (slot_NN/progress.sav), by hash. Read only.

For the Trial of Courage's place question (reports/design-rogue-core-p2-rows-0145.md, N1): a slot saved inside an
arena against its base slot; the flags that differ, minus the run's own, are where the file loads.

    python -I tools/game_scan/save_place_diff.py BASE.sav OTHER.sav [--names DIR_OR_FILE ...] [--json]

The layout is tools/autotest/save_flags.py's: a table of 8-byte records from 0x20, a record {0, t} opens type t,
any other {hash, word}. For Bool, Int, Float, Enum and UInt the word is the value; for every other type it is the
offset of the value in the pool after the table, and the value runs to the next offset any record names (or the
Bool64bitKey set). The 64-bit key set (a placement's own state) is compared as a set. Type names follow the game's
GameData type order (Bool 0, Int 2, Enum 6, String64 16, UInt 20 are the ones save_flags.py checks; the rest are
that order, inferred).

Names: a differing hash is named when the Murmur3 (seed 0) of a word in the repo's own text has it: the word lists
are docs/, lichii/hook/ and tools/autotest/ingame/ (and --names). Nothing is written; the files are opened read only.
"""
import argparse
import json
import os
import re
import struct
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(REPO, "tools", "autotest"))
sys.path.insert(0, os.path.join(REPO, "tools", "autotest", "ingame"))
import save_flags as sf  # noqa: E402
from flag_names import murmur3  # noqa: E402

TYPE_NAMES = [
    "Bool", "BoolArray", "Int", "IntArray", "Float", "FloatArray", "Enum", "EnumArray",
    "Vector2", "Vector2Array", "Vector3", "Vector3Array", "String16", "String16Array", "String32", "String32Array",
    "String64", "String64Array", "Binary", "BinaryArray", "UInt", "UIntArray", "Int64", "Int64Array",
    "UInt64", "UInt64Array", "WString16", "WString16Array", "WString32", "WString32Array", "WString64",
    "WString64Array",
]
INLINE = {0: "<I", 2: "<i", 4: "<f", 6: "<I", 20: "<I"}
TEXT_TYPES = {12, 14, 16}
FLOAT_TYPES = {8, 10}
NAME_DIRS = ("docs", os.path.join("lichii", "hook"), os.path.join("tools", "autotest", "ingame"))
NAME_EXT = (".md", ".h", ".cpp", ".inc", ".py", ".json", ".txt", ".tsv")
WORD = re.compile(r"[A-Za-z_][A-Za-z0-9_.]{2,80}")
# Names found for the place (read-trial-p2-proofs-0145; each checked by its hash in a kit save): the saved scene and
# the saved spot. Hashed like the repo's words.
PLACE_WORDS = ("Sequence_CurrentBanc", "PlayerStatus.SavePos", "PlayerStatus.CurrentPos", "PlayerStatus.Life")


def kind_name(t):
    return TYPE_NAMES[t] if 0 <= t < len(TYPE_NAMES) else "type%d" % t


def records(data):
    """([(type, hash, word)] in table order, the key set's offset (0: none), its keys). Checked as save_flags.index."""
    sf.index(data)  # (raises SaveError on a bad table)
    pool = struct.unpack_from("<I", data, 8)[0]
    out, kind, at = [], None, sf.TABLE
    while at + 8 <= pool:
        first, second = struct.unpack_from("<II", data, at)
        if first == 0:
            if second == sf.END:
                break
            kind = second
        else:
            out.append((kind, first, second))
        at += 8
    keys_at, keys = sf.key_set(data)
    return out, keys_at, keys


def values(data):
    """{(type, hash): value}: a number for the inline types, else the pool bytes (text for the String types)."""
    recs, keys_at, _ = records(data)
    pool = struct.unpack_from("<I", data, 8)[0]
    ends = sorted({w for t, _, w in recs if t not in INLINE and pool <= w <= len(data)} | {keys_at or len(data)})
    out = {}
    for t, h, w in recs:
        if t in INLINE:
            out[(t, h)] = struct.unpack(INLINE[t], struct.pack("<I", w))[0]
            continue
        nxt = next((e for e in ends if e > w), len(data))
        raw = bytes(data[w:nxt]) if pool <= w <= len(data) else b""
        if t in TEXT_TYPES:
            out[(t, h)] = raw.split(b"\0", 1)[0].decode("utf-8", "replace")
        elif t in FLOAT_TYPES:
            n = 2 if t == 8 else 3
            out[(t, h)] = (tuple(round(v, 3) for v in struct.unpack_from("<%df" % n, raw))
                           if len(raw) >= 4 * n else raw.hex())
        else:
            out[(t, h)] = raw.hex()
    return out


def diff(base, other):
    """(changed [(type, hash, base, other)], only in base, only in other, keys added, keys gone)."""
    a, b = values(base), values(other)
    changed = [(t, h, a[(t, h)], b[(t, h)]) for (t, h) in sorted(a.keys() & b.keys()) if a[(t, h)] != b[(t, h)]]
    only_a = sorted(a.keys() - b.keys())
    only_b = sorted(b.keys() - a.keys())
    ka, kb = set(records(base)[2]), set(records(other)[2])
    return changed, only_a, only_b, sorted(kb - ka), sorted(ka - kb)


def name_table(hashes, extra=()):
    """{hash: name} for the hashes a word of the repo's text (or the extra files / folders) gives."""
    want, names, seen = set(hashes), {}, set()
    for w in PLACE_WORDS:
        if murmur3(w) in want:
            names[murmur3(w)] = w
    paths = []
    for d in [os.path.join(REPO, p) for p in NAME_DIRS] + list(extra):
        if os.path.isfile(d):
            paths.append(d)
            continue
        for root, _, files in os.walk(d):
            paths += [os.path.join(root, f) for f in files if f.endswith(NAME_EXT)]
    for p in paths:
        try:
            with open(p, encoding="utf-8", errors="replace") as f:
                text = f.read()
        except OSError:
            continue
        for w in set(WORD.findall(text)) - seen:
            seen.add(w)
            for cand in {w, w.strip(".")}:
                h = murmur3(cand)
                if h in want and h not in names:
                    names[h] = cand
    return names


def show(v):
    if isinstance(v, float):
        return "%g" % v
    if isinstance(v, str) and re.fullmatch(r"[0-9a-f]*", v) and len(v) > 48:
        return v[:48] + "...(%d bytes)" % (len(v) // 2)
    return repr(v) if isinstance(v, str) else str(v)


def report(base_path, other_path, extra_names=(), as_json=False):
    with open(base_path, "rb") as f:
        base = f.read()
    with open(other_path, "rb") as f:
        other = f.read()
    changed, only_a, only_b, keys_added, keys_gone = diff(base, other)
    hashes = {h for _, h, _, _ in changed} | {h for _, h in only_a + only_b}
    names = name_table(hashes, extra_names)
    rows = [{"kind": kind_name(t), "hash": "%#010x" % h, "name": names.get(h, ""), "base": a, "other": b}
            for t, h, a, b in changed]
    if as_json:
        return json.dumps({"changed": rows,
                           "only_base": ["%s %#010x" % (kind_name(t), h) for t, h in only_a],
                           "only_other": ["%s %#010x" % (kind_name(t), h) for t, h in only_b],
                           "keys_added": ["%#018x" % k for k in keys_added],
                           "keys_gone": ["%#018x" % k for k in keys_gone]}, indent=1, default=str)
    lines = ["%d changed, %d only in base, %d only in other, keys +%d -%d" %
             (len(rows), len(only_a), len(only_b), len(keys_added), len(keys_gone))]
    for r in rows:
        lines.append("%-12s %s %-40s %s -> %s" % (r["kind"], r["hash"], r["name"] or "?", show(r["base"]),
                                                  show(r["other"])))
    for label, lst in (("only in base", only_a), ("only in other", only_b)):
        for t, h in lst:
            lines.append("%s: %s %#010x %s" % (label, kind_name(t), h, names.get(h, "?")))
    for label, lst in (("key added", keys_added), ("key gone", keys_gone)):
        for k in lst:
            lines.append("%s: %#018x" % (label, k))
    return "\n".join(lines)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("base")
    ap.add_argument("other")
    ap.add_argument("--names", nargs="*", default=[], help="more files or folders whose words may name a hash")
    ap.add_argument("--json", action="store_true")
    a = ap.parse_args(argv)
    try:
        print(report(a.base, a.other, a.names, a.json))
    except (OSError, sf.SaveError) as e:
        print("save_place_diff: %s" % e, file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
