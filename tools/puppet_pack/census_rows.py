"""The flag census's rows (design-flag-census-0142 phase 3): every flag the census named, resolved and classed offline.

The game logs `coop: flags: census:` lines (coop_hook.cpp, coop/host flag_census.cpp): writes of flags that no list of
ours has, each as `0x<hash> <type> <value> in <scene>`. This tool reads those lines from problem reports and game logs,
counts each hash (reports, players' writes, values, scenes), and with a romfs dump looks each hash up in
GameData/GameDataList (its table and ResetTypeValue) and in the unnamed room bools the game makes
(puppet_pack.autogen_flags). It then classes each hash:

  scene-reset   ResetTypeValue not a saved one: the game itself resets it at a scene change; never shared
  per-frame     written more than PER_FRAME times in one session: a live state (timers, AI, weather), not a world fact
  room          an unnamed room bool the generator calls a room's state (written true once): a row candidate
  player        an unnamed room bool the generator calls one player's own (refill respawns, fairies): never shared
  saved-unnamed saved, in GameDataList, no name known offline: needs a name before it can be a row
  not-in-list   in no table of GameDataList and no generated name (a mod's flag, a key64 placement key, a Struct member)

Run by a developer against their own logs and romfs dump; nothing from the game is in this tool:

    python -m puppet_pack.census_rows --logs <dir or file>... [--romfs <romfs>] [--md <out.md>]

Without --romfs only the log side is printed (every hash "unresolved").
"""
import argparse
import os
import re
import sys

LINE = re.compile(r"coop: flags: census: (.*)")
ENTRY = re.compile(r"(0x[0-9a-f]{8}) (Bool|Int|Float|Enum|String64|UInt|key64) (\S+) in (\S+?)(?: x(\d+))?(?=[,)]|$)")
SAVED = {8, 24}  # GameDataList ResetTypeValue of a saved flag (docs/flags.md, boss_beaten.py, bean_spots.py)
PER_FRAME = 10000  # writes of one key in one session above which it is a live state (the 'most written' list)
TABLES = ("Bool", "Int", "Float", "Enum", "UInt", "String64", "Int64", "UInt64", "Vector2", "Vector3",
          "Bool64bitKey", "BoolArray", "IntArray", "EnumArray", "Struct", "BoolExp")


class Seen:
    __slots__ = ("hash", "types", "values", "scenes", "reports", "most")

    def __init__(self, h):
        self.hash, self.types, self.values, self.scenes, self.reports, self.most = h, set(), set(), set(), set(), 0


def report_of(path, root):
    """The report a log file belongs to: its first folder under the logs root (or the file itself)."""
    rel = os.path.relpath(path, root)
    parts = rel.replace("\\", "/").split("/")
    return parts[0] if len(parts) > 1 else rel


def parse(lines, report, seen):
    """Census lines -> seen {hash: Seen}. A 'session end' line's xN counts are per session (the most written)."""
    for line in lines:
        m = LINE.search(line)
        if not m:
            continue
        for h, typ, value, scene, count in ENTRY.findall(m.group(1)):
            s = seen.setdefault(h, Seen(h))
            s.types.add(typ)
            if len(s.values) < 8:
                s.values.add(value)
            if scene != "?":
                s.scenes.add(scene)
            s.reports.add(report)
            if count:
                s.most = max(s.most, int(count))
    return seen


def read_logs(paths):
    seen = {}
    for root in paths:
        files = [root] if os.path.isfile(root) else [
            os.path.join(d, f) for d, _, fs in os.walk(root) for f in fs if f.endswith((".txt", ".log"))]
        base = root if os.path.isdir(root) else os.path.dirname(root)
        for path in files:
            try:
                with open(path, encoding="utf-8", errors="replace") as f:
                    if "coop: flags: census:" not in (text := f.read()):
                        continue
            except OSError:
                continue
            parse(text.splitlines(), report_of(path, base), seen)
    return seen


def _int(v):
    v = getattr(v, "v", v)  # byml's UInt / Int64 / UInt64 wrappers
    return int(v, 0) if isinstance(v, str) else int(v)


def game_tables(data):
    """GameDataList's Data -> {hash: (table, ResetTypeValue)} for every table that has rows with a Hash."""
    out = {}
    for table, rows in data.items():
        if not isinstance(rows, list):
            continue
        for r in rows:
            if isinstance(r, dict) and "Hash" in r:
                out.setdefault(_int(r["Hash"]) & 0xFFFFFFFF, (table, _int(r.get("ResetTypeValue", 0))))
    return out


def classify(s, tables, autogen):
    """-> (class, why) for one Seen, from the game's tables and the generated room bools."""
    h = int(s.hash, 16)
    if h in autogen:
        scene, graph, why, kind = autogen[h]
        return ("room" if kind == "room" else "player"), f"{scene} {graph}: {why}"
    if h not in tables:
        return "not-in-list", "in no GameDataList table, no generated name"
    table, reset = tables[h]
    if reset not in SAVED:
        return "scene-reset", f"{table} ResetTypeValue {reset}"
    if s.most > PER_FRAME:
        return "per-frame", f"{table} saved, {s.most} writes in one session"
    return "saved-unnamed", f"{table} ResetTypeValue {reset}"


def read_romfs(romfs):
    from . import autogen_flags, byml, zs
    dicts = zs.Dicts.from_romfs(romfs)
    with open(os.path.join(romfs, "GameData", "GameDataList.Product.110.byml.zs"), "rb") as f:
        data = byml.loads(dicts.decompress(f.read()))["Data"]
    gen = {h: (scene, graph, why, kind) for h, scene, graph, why, kind, _ in autogen_flags.autogen_flags(romfs, dicts)}
    return game_tables(data), gen


ORDER = ("room", "saved-unnamed", "not-in-list", "player", "per-frame", "scene-reset", "unresolved")


def rows(seen, tables=None, autogen=None):
    out = []
    for s in seen.values():
        cls, why = classify(s, tables, autogen or {}) if tables is not None else ("unresolved", "no romfs given")
        out.append((cls, s, why))
    out.sort(key=lambda r: (ORDER.index(r[0]), -len(r[1].reports), r[1].hash))
    return out


def markdown(out, n_reports):
    lines = [f"| hash | type | class | reports (of {n_reports}) | values | scenes | why |", "|---|---|---|---|---|---|---|"]
    for cls, s, why in out:
        scenes = ", ".join(sorted(s.scenes)[:4]) + (" ..." if len(s.scenes) > 4 else "")
        lines.append(f"| {s.hash} | {'/'.join(sorted(s.types))} | {cls} | {len(s.reports)} | "
                     f"{' '.join(sorted(s.values))} | {scenes or '?'} | {why} |")
    return lines


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    p.add_argument("--logs", nargs="+", required=True)
    p.add_argument("--romfs")
    p.add_argument("--md", help="write the table here (else stdout)")
    a = p.parse_args(argv)
    seen = read_logs(a.logs)
    tables, gen = read_romfs(a.romfs) if a.romfs else (None, None)
    out = rows(seen, tables, gen)
    n_reports = len({r for s in seen.values() for r in s.reports})
    counts = {}
    for cls, _, _ in out:
        counts[cls] = counts.get(cls, 0) + 1
    head = f"{len(seen)} hashes from {n_reports} reports: " + ", ".join(f"{k} {counts[k]}" for k in ORDER if k in counts)
    text = "\n".join([head, ""] + markdown(out, n_reports)) + "\n"
    if a.md:
        with open(a.md, "w", encoding="utf-8") as f:
            f.write(text)
        print(head)
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
