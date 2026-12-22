"""The sync census (design-sync-holes-sweep-0152 phase 0): every placed room object with its carrier or a reason.

Sharing was added object by object as players reached them, so an object nobody has reached yet was unknown until a
player was stuck at it. This tool lists every placed object family against a carrier, and its test fails on a hole.

Two halves:

  scan (needs a romfs dump; run by a developer, nothing from the game is in this tool):

      python -m puppet_pack.sync_census --romfs <romfs> --write

  walks every Banc scene: each placement of a placed-object name (PREFIXES) is bound to its room logic node (the
  AiGroup's References, as eye_switches.switch_events binds them), and the tool records per family (the name without
  "Obj_" and its "_A_01..." variant): placements, logic nodes, scenes, the wired inputs of its nodes, and every bool OUTPUT
  plug another node of the same graph reads (a module call reads it in its caller's graph, so module boundaries need
  no following). For every node it records the flags it reads (a GameDataName* string input of a Hold/Query node) and
  sets (of a Trigger/Set node), kept when GameDataList saves them (ResetTypeValue 8 or 24, census_rows.SAVED). For every
  family it reads the pack's ActorParam chain: a LifeRef, an AI (AIInfoRef/ASRef... see PACK_KEYS).
  It also follows every wired input of a placed object back to its sources and every read plug on to its readers
  (class Room: gates, delays, module inputs and outputs), so classify can tell what follows shared state by itself.
  It writes tools/puppet_pack/sync_census.json (committed: names and counts only).

  classify (no romfs: reads the committed json, the hook's sources and the committed reasons file):

      python -m puppet_pack.sync_census --check        # exit 1 on a hole
      python -m puppet_pack.sync_census --md docs/sync-census.md

  Each family gets a carrier from the hook's own name rules and tables (CARRIERS: the C++ rules mirrored here with
  their literal arrays read from the source, and the tables read whole), or a reason from sync_census_reasons.txt.
  Each read plug and each saved flag the graphs read or set needs a carrier too. What has neither is a hole; the
  committed UNDECIDED list (sync_census_undecided.txt) names the holes the first run found, and may only shrink: a
  new hole fails, and so does a line that is no longer a hole (delete it).
"""
import argparse
import glob
import json
import os
import re
import sys

if __package__ in (None, ""):
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    __package__ = "puppet_pack"  # noqa: A001

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))
DATA = os.path.join(HERE, "sync_census.json")
REASONS = os.path.join(HERE, "sync_census_reasons.txt")
UNDECIDED = os.path.join(HERE, "sync_census_undecided.txt")
DOC = os.path.join(REPO, "docs", "sync-census.md")

PREFIXES = ("Obj_", "Animal_", "Shop_", "FldObj_", "OcarinaPoint_", "FairySpirit_", "GroundControlActor_",
            "GrouondControlActor_")
VARIANT = re.compile(r"_[A-Z]_\d{2}.*$")
SAVED = {8, 24}  # census_rows.SAVED
PACK_KEYS = ("LifeRef", "AIInfoRef", "ASRef", "PhysicsRef")


def family(name):
    """Obj_CandleStick_TimeExtinguish_A_01 -> CandleStick_TimeExtinguish; other prefixes are kept."""
    base = name[len("Obj_"):] if name.startswith("Obj_") else name
    return VARIANT.sub("", base) or base


def is_placed(name):
    return isinstance(name, str) and name.startswith(PREFIXES)


def murmur3(text, seed=0):
    data = text.encode("utf-8")
    c1, c2, h, n = 0xCC9E2D51, 0x1B873593, seed, len(data)
    rotl = lambda x, r: ((x << r) | (x >> (32 - r))) & 0xFFFFFFFF  # noqa: E731
    for i in range(0, n - n % 4, 4):
        k = int.from_bytes(data[i:i + 4], "little")
        k = rotl((k * c1) & 0xFFFFFFFF, 15) * c2 & 0xFFFFFFFF
        h = (rotl(h ^ k, 13) * 5 + 0xE6546B64) & 0xFFFFFFFF
    tail, k = data[n - n % 4:], 0
    for i, b in enumerate(tail):
        k |= b << (8 * i)
    if tail:
        h ^= rotl((k * c1) & 0xFFFFFFFF, 15) * c2 & 0xFFFFFFFF
    h ^= n
    h ^= h >> 16
    h = h * 0x85EBCA6B & 0xFFFFFFFF
    h ^= h >> 13
    h = h * 0xC2B2AE35 & 0xFFFFFFFF
    return h ^ (h >> 16)


def flag_use(node_type):
    """'set', 'read' or None for a node that names a flag in a GameDataName* string input."""
    t = node_type.lower()
    if "set" in t or t.startswith("trigger"):
        return "set"
    return "read"


class Room:
    """One room logic group (an AiGroup and its modules): follows an input to its sources and a plug to its readers.

    A source is one word: flag:NAME, exp:NAME (a BoolExp), plug:FAMILY.PLUG (a placed object's output), actor:NAME.PLUG
    (any other actor's), asker:EVENT.OUTPUT, link (a sensor that waits for the player's own Link), sensor:NAME (one that
    waits for another actor), node:TYPE (a game state the census has no rule for) or input:MODULE.NAME (a module input
    no caller wires). "@once" ends a source behind a gate whose UpdateOnce is 1: the room reads it when it loads.
    A reader is one word: set:FLAG, input:FAMILY.INPUT, actor:NAME.INPUT, asker:EVENT or node:TYPE.INPUT; "&" ends a
    reader that a gate feeds from this plug AND another object's: two players can each hold half of it."""

    DEPTH = 24

    def __init__(self, mods, by_id, graph):
        self.by_id = by_id
        self.mods = [(pre, name, inst, graph(logic) if logic else None) for pre, logic, inst in mods
                     for name in [os.path.basename(str(logic or ""))[: -len(".ain")]]]
        self._drivers = {}

    def actor(self, pre, node):
        inst = node["imm"].get("InstanceName")
        return self.by_id.get((pre, inst)) if inst else None

    @staticmethod
    def event(actor):
        """The event a request actor asks, '' for any other actor."""
        if "RequestActor" not in str(actor.get("Gyaml", "")):
            return ""
        return next((str(v) for k, v in sorted((actor.get("Dynamic") or {}).items()) if k.endswith("EventName") and v), "?")

    @staticmethod
    def wired(gr, node, kinds=("bool", "int")):
        """[(input, source node, its output, kind)] of a node's wired inputs, multi-input lists opened."""
        out = []
        for kind in kinds:
            for name, a, b in node["in"].get(kind, ()):
                if name == "UpdateOnce":
                    continue
                if a <= -100:
                    out += [(name, s, o, kind) for s, o in gr[1](-100 - a, b)]
                elif a >= 0:
                    out.append((name, a, b, kind))
        return out

    def _inside(self, pre, node):
        """(prefix, graph) of the module a call node runs, or None when this group does not hold it."""
        inst = node["imm"].get("InstanceName")
        if not inst or not node["type"].endswith(".module"):
            return None
        return next(((p, g) for p, name, i, g in self.mods
                     if g and i == inst and name == node["type"] and p != pre and p.startswith(pre)), None)

    def _callers(self, pre):
        """[(prefix, graph, call node index)] of the nodes that run the module at pre."""
        out = []
        for p, name, inst, g in self.mods:
            if p != pre or inst is None:
                continue
            for pp, _, _, pg in self.mods:
                if pg and pp != pre and pre.startswith(pp):
                    out += [(pp, pg, k) for k, n in enumerate(pg[0])
                            if n["type"] == name and n["imm"].get("InstanceName") == inst]
        return out

    def _word(self, actor, plug):
        name = str(actor.get("Gyaml"))
        event = self.event(actor)
        if event:
            return f"asker:{event}.{plug}"
        return f"plug:{family(name)}.{plug}" if is_placed(name) else f"actor:{name}.{plug}"

    def sources(self, pre, gr, src, out, kind="bool", once=False, seen=None, depth=0, plugs_to=None):
        """The set of source words that the output (src, out) of this graph comes from. plugs_to, when a list, gets
        (actor, plug) of every actor among them."""
        seen = set() if seen is None else seen
        if not 0 <= src < len(gr[0]) or (id(gr), pre, src, out, kind, once) in seen or depth > self.DEPTH:
            return set()
        seen.add((id(gr), pre, src, out, kind, once))
        node = gr[0][src]
        end = "@once" if once else ""
        plugs = node["out"].get(kind, ())
        plug = plugs[out] if 0 <= out < len(plugs) else ""
        actor = self.actor(pre, node)
        if actor is not None:
            if plugs_to is not None:
                plugs_to.append((actor, plug))
            return {self._word(actor, plug) + end}
        if not node["type"]:  # a module input
            port, found, called = node["imm"].get("Name", ""), set(), False
            for pp, pg, k in self._callers(pre):
                called = True
                for name, s, o, kd in self.wired(pg, pg[0][k]):
                    if name == port:
                        found |= self.sources(pp, pg, s, o, kd, once, seen, depth + 1, plugs_to)
            return found if called else {f"input:{port}{end}"}
        for key, value in node["sdef"].items():
            if key.startswith("GameDataName") and value:
                return {f"{'exp' if key == 'GameDataNameBoolExp' else 'flag'}:{value}{end}"}
        if node["type"] == "HoldGameDataHavePlayedEvent":
            return {f"flag:HavePlayedEvent.{node['sdef'].get('EventName', '')}{end}"}
        if "SensorHitInfo" in node["type"]:
            who = str(node["sdef"].get("ActorName", "")) or "any"
            return {("link" if who == "Player" else f"sensor:{who}") + end}
        inside = self._inside(pre, node)
        if inside:
            p, g = inside
            found = set()
            for n in g[0]:
                if not n["type"] and n["imm"].get("Name") == plug:
                    for _, s, o, kd in self.wired(g, n):
                        found |= self.sources(p, g, s, o, kd, once, seen, depth + 1, plugs_to)
            return found
        wires = self.wired(gr, node)
        gate = node["type"].startswith(("Operate", "HoldGeneral")) or node["type"].endswith(".module")
        if not gate or not wires:
            return {f"node:{node['type']}{end}"}
        once = once or node.get("bdef", {}).get("UpdateOnce") == 1
        found = set()
        for _, s, o, kd in wires:
            found |= self.sources(pre, gr, s, o, kd, once, seen, depth + 1, plugs_to)
        return found

    def _joins(self, pre, gr, j, src, out, origin):
        """True when gate j needs (src, out) AND another state a second player could hold: any other actor's or plug's,
        but not whether an enemy, or the origin (actor, plug) itself, is there (Logic_Alive, Dead: shared lives)."""
        node = gr[0][j]
        if "AND" not in node["type"] and "Count" not in node["type"] and "Math" not in node["type"]:
            return False
        others = []
        for _, s, o, kd in self.wired(gr, node):
            if (s, o) != (src, out):
                self.sources(pre, gr, s, o, kd, plugs_to=others)
        there = lambda a, p: p in ("Logic_Alive", "Dead") and (  # noqa: E731
            a is origin[0] or str(a.get("Gyaml")).startswith("Enemy_"))
        return any((a is not origin[0] or p != origin[1]) and not there(a, p) and not self.event(a)
                   and not (a is origin[0] and origin[1] in ("Logic_Alive", "Dead")) for a, p in others)

    def readers(self, pre, gr, src, out, kind="bool", joined=False, seen=None, depth=0, origin=None):
        """The set of reader words that the output (src, out) of this graph drives."""
        seen = set() if seen is None else seen
        origin = origin or (self.actor(pre, gr[0][src]), gr[0][src]["out"][kind][out])
        found = set()
        if depth > self.DEPTH or (id(gr), pre, src, out, kind, joined) in seen:
            return found
        seen.add((id(gr), pre, src, out, kind, joined))
        for j, node in enumerate(gr[0]):
            for name, s, o, kd in self.wired(gr, node):
                if (s, o, kd) != (src, out, kind):
                    continue
                end = "&" if joined else ""
                actor = self.actor(pre, node)
                if actor is not None:
                    event = self.event(actor)
                    gyaml = str(actor.get("Gyaml"))
                    found.add((f"asker:{event}" if event else f"input:{family(gyaml)}.{name}" if is_placed(gyaml)
                               else f"actor:{gyaml}.{name}") + end)
                    continue
                flag = next((v for k, v in node["sdef"].items() if k.startswith("GameDataName") and v), None)
                if flag and flag_use(node["type"]) == "set":
                    found.add(f"set:{flag}{end}")
                    continue
                if not node["type"]:  # a module output
                    for pp, pg, k in self._callers(pre):
                        for kk in ("bool", "int"):
                            outs = pg[0][k]["out"].get(kk, ())
                            if node["imm"].get("Name") in outs:
                                found |= self.readers(pp, pg, k, list(outs).index(node["imm"]["Name"]), kk, joined, seen,
                                                      depth + 1, origin)
                    continue
                inside = self._inside(pre, node)
                if inside:
                    p, g = inside
                    for k, n in enumerate(g[0]):
                        if not n["type"] and n["imm"].get("Name") == name:
                            for kk in ("bool", "int"):
                                for y in range(len(n["out"].get(kk, ()))):
                                    found |= self.readers(p, g, k, y, kk, joined, seen, depth + 1, origin)
                    continue
                outs = [(kk, y) for kk in ("bool", "int") for y in range(len(node["out"].get(kk, ())))]
                if not outs or not node["type"].startswith(("Operate", "HoldGeneral")) and \
                        not node["type"].endswith(".module"):
                    found.add(f"node:{node['type']}.{name}{end}")
                    continue
                also = joined or self._joins(pre, gr, j, src, out, origin)
                for kk, y in outs:
                    found |= self.readers(pre, gr, j, y, kk, also, seen, depth + 1, origin)
        return found


def scan_graphs(scenes, graph):
    """The census of placed families and flags from already-read scenes.

    scenes: {scene: (actors, groups)}, the Banc documents' Actors and AiGroups lists.
    graph:  logic path -> read_graph() result or None.
    A family's "undriven": the scenes of its placements that no input drives, by what is wired ("" = nothing).
    -> {"families": {...}, "flags": {name: {"read": [scenes], "set": [scenes], "from": sources of its setters}}}"""
    from .eye_switches import _int, _prefix
    fams, flags = {}, {}

    def fam(name):
        return fams.setdefault(family(name), {"names": set(), "placed": 0, "nodes": 0, "scenes": set(),
                                              "inputs": set(), "from": {}, "undriven": {}, "plugs": {}})

    for scene, (actors, groups) in sorted(scenes.items()):
        by_hash, wired = {}, {}  # wired: id of a placed actor -> its wired inputs
        for a in actors:
            if "Hash" in a:
                by_hash[_int(a["Hash"])] = a
            name = a.get("Gyaml")
            if is_placed(name):
                f = fam(name)
                f["names"].add(name)
                f["placed"] += 1
                f["scenes"].add(scene)
        for g in groups:
            refs = g.get("References", []) or []
            mods = [("", g.get("Logic", ""))] + [(_prefix(r["Path"]), r["Logic"]) for r in refs if "Logic" in r]
            by_id = {(_prefix(r["Path"]), r["Id"]): by_hash[_int(r["Reference"])]
                     for r in refs if "Reference" in r and _int(r["Reference"]) in by_hash}
            room = Room([("", g.get("Logic", ""), None)] + [(_prefix(r["Path"]), r["Logic"], r.get("InstanceName"))
                                                            for r in refs if "Logic" in r], by_id, graph)
            read = set()
            for pre, logic in mods:
                gr = graph(logic) if logic else None
                if gr is None:
                    continue
                nodes, multi = gr
                actor_of = {}
                for i, node in enumerate(nodes):
                    inst = node["imm"].get("InstanceName")
                    a = by_id.get((pre, inst)) if inst else None
                    if a is not None and is_placed(a.get("Gyaml")):
                        actor_of[i] = a["Gyaml"]
                        wired.setdefault(id(a), set()).update(w[0] for w in room.wired(gr, node, ("bool",)))
                        f = fam(a["Gyaml"])
                        f["nodes"] += 1
                        f["inputs"].update(n for n, src, _ in node["in"]["bool"] if src != -1)
                        for name, src, out, kind in room.wired(gr, node, ("bool",)):
                            f["from"].setdefault(name, set()).update(room.sources(pre, gr, src, out, kind))
                for node in nodes:
                    for key, value in node["sdef"].items():
                        if key.startswith("GameDataName") and value:
                            use = flag_use(node["type"])
                            row = flags.setdefault(value, {"read": set(), "set": set(), "from": set()})
                            row[use].add(scene)
                            if use == "set":
                                for _, src, out, kind in room.wired(gr, node, ("bool",)):
                                    row["from"] |= room.sources(pre, gr, src, out, kind)
                    sources = []
                    for _, src, out in node["in"]["bool"]:
                        if src <= -100:
                            sources += multi(-100 - src, out)
                        elif src >= 0:
                            sources.append((src, out))
                    for src, out in sources:
                        if src in actor_of:
                            plugs = nodes[src]["out"]["bool"]
                            if 0 <= out < len(plugs):
                                p = fam(actor_of[src])["plugs"].setdefault(
                                    plugs[out], {"reads": 0, "scenes": set(), "to": set()})
                                p["reads"] += 1
                                if (pre, src, out) not in read:
                                    read.add((pre, src, out))
                                    p["to"] |= room.readers(pre, gr, src, out)
                                p["scenes"].add(scene)
        for a in actors:
            if is_placed(a.get("Gyaml")) and wired.get(id(a), set()) <= NOT_DRIVING:
                fam(a["Gyaml"])["undriven"].setdefault("+".join(sorted(wired.get(id(a), ()))), set()).add(scene)
    return {"families": fams, "flags": flags}


def scan(romfs, log=print):
    """Reads the romfs dump -> the census document (json-ready)."""
    from . import byml, sarc, zs
    from .eye_switches import read_graph
    from .census_rows import game_tables
    dicts = zs.Dicts.from_romfs(romfs)
    graphs = {}

    def graph(logic):
        path = os.path.join(romfs, "Logic", os.path.basename(str(logic)) + "b")
        if path not in graphs:
            graphs[path] = None
            if os.path.exists(path):
                with open(path, "rb") as f:
                    graphs[path] = read_graph(f.read())
        return graphs[path]

    scenes = {}
    for folder in sorted(glob.glob(os.path.join(romfs, "Banc", "*"))):
        actors, groups = [], []
        for path in sorted(glob.glob(os.path.join(folder, "*.bcett.byml.zs"))):
            with open(path, "rb") as f:
                root = byml.loads(dicts.decompress(f.read()))
            actors += root.get("Actors", []) or []
            groups += root.get("AiGroups", []) or []
        scenes[os.path.basename(folder)] = (actors, groups)
    census = scan_graphs(scenes, graph)
    with open(os.path.join(romfs, "GameData", "GameDataList.Product.110.byml.zs"), "rb") as f:
        data = byml.loads(dicts.decompress(f.read()))["Data"]
    tables = game_tables(data)
    flags = {}
    for name, use in census["flags"].items():
        table, reset = tables.get(murmur3(name), (None, None))
        if reset in SAVED:
            flags[name] = {"table": table, "read": sorted(use["read"]), "set": sorted(use["set"])}
    visit, exps = visit_flags(census), expressions(census, data, flags)
    from .look_items import actor_components
    out = {}
    for fname, f in sorted(census["families"].items()):
        row = {"names": sorted(f["names"]), "placed": f["placed"], "nodes": f["nodes"], "scenes": sorted(f["scenes"]),
               "inputs": sorted(f["inputs"]), "from": {i: sorted(s) for i, s in sorted(f["from"].items())},
               "undriven": {i: sorted(s) for i, s in sorted(f["undriven"].items())} if f["nodes"] else {},
               "plugs": {p: {"reads": v["reads"], "scenes": sorted(v["scenes"]), "to": sorted(v["to"])}
                         for p, v in sorted(f["plugs"].items())}}
        keys = set()
        for name in row["names"]:
            src = os.path.join(romfs, "Pack", "Actor", name + ".pack.zs")
            if not os.path.isfile(src):
                continue
            with open(src, "rb") as fh:
                members = sarc.read(dicts.decompress(fh.read()))
            comps = actor_components(members, name) or {}
            keys.update(k for k in PACK_KEYS if comps.get(k))
        row["pack"] = sorted(keys)
        out[fname] = row
    log(f"sync census: {len(out)} families, {sum(r['placed'] for r in out.values())} placements, "
        f"{len(flags)} saved flags read or set by room graphs")
    return {"source": "romfs Banc + Logic + Pack/Actor + GameDataList (1.1.1)", "families": out,
            "visit": {n: visit[n] for n in sorted(visit) if n not in flags}, "exps": exps,
            "flags": dict(sorted(flags.items()))}


def _words(census):
    """Every source and reader word of the families."""
    for f in census["families"].values():
        for words in list(f["from"].values()) + [p["to"] for p in f["plugs"].values()]:
            yield from words


def visit_flags(census):
    """{flag: the sources of its setters} of every flag the families' words name (scan() keeps the ones no save has:
    a room's own notes, as good as what sets them)."""
    out, todo = {}, {w.split(":", 1)[1].split("@")[0].rstrip("&") for w in _words(census) if w.startswith(("flag:", "set:"))}
    while todo:
        name = todo.pop()
        out[name] = sorted(census["flags"].get(name, {}).get("from", ()))
        todo |= {w[5:].split("@")[0] for w in out[name] if w.startswith("flag:")} - set(out)
    return out


def expressions(census, data, flags):
    """{BoolExp name: its operands}: a flag's name, "#hash" for a Bool no graph names, or "enum" (a story step)."""
    from .census_rows import _int
    names = {murmur3(n): n for n in census["flags"]}
    rows = {_int(r["Hash"]) & 0xFFFFFFFF: r for r in data.get("BoolExp", ())}
    out = {}
    for exp in sorted({w[4:].split("@")[0] for w in _words(census) if w.startswith("exp:")}):
        ops = [[_int(v) for v in op] for op in rows.get(murmur3(exp), {}).get("Values", ())]
        out[exp] = sorted({names.get(op[1], f"#{op[1]:08x}") if op[0] == 0 else "enum"
                           for op in ops if len(op) > 1 and op[0] != 2})  # 0 a Bool, 2 a constant, else an Enum compare
    return out


# ---------------------------------------------------------------- classify (no romfs)

LITERAL = re.compile(r'"((?:[^"\\\n]|\\.)*)"')
HOOK = os.path.join("lichii", "hook")
# eye_switches.py's own switch rules (the generator of kSwitches and kSwitchPlugs)
SWITCH = re.compile(r"^Obj_(?:[A-Za-z]+_)*(?:EyeSwitch|StepSwitch|SwitchHit|HammerSwitch|DiveSwitch|SolarSwitch)(?:_|$)")
PRESS_SWITCH = re.compile(r"^Obj_(?:[A-Za-z_]+_)?(?:StepSwitch|Stepswitch)(?:_|$)")
# Inputs that only make, remove or reset an actor (room_objects.NOT_DRIVING)
NOT_DRIVING = frozenset({"Logic_Create", "Logic_Delete", "RespawnTrigger", "ForceWarp", "IisForceWarp"})
# The dream battles are one player's own (sync_census_reasons.txt): nothing there has to follow another game
OWN_SCENES = frozenset({"DreamWorld"})


def _read(repo, rel):
    with open(os.path.join(repo, rel), encoding="utf-8", errors="replace") as f:
        return f.read()


def _body(text, head):
    """The braces block that follows the first 'head' in text ('' when head is not there)."""
    at = text.find(head)
    if at < 0:
        return ""
    start = text.find("{", at)
    depth = 0
    for i in range(start, len(text)):
        depth += {"{": 1, "}": -1}.get(text[i], 0)
        if depth == 0:
            return text[start:i + 1]
    return text[start:]


def _array(block, name):
    """The string literals of 'name' = {...} / name{...} / name[] = {...} inside block."""
    m = re.search(re.escape(name) + r"(?:\[\])?\s*(?:=\s*)?\{", block)
    if not m:
        raise ValueError(f"{name} not found")
    return LITERAL.findall(_body(block[m.start():], name))


class Rules:
    """The hook's own name rules, read from its sources (the C++ arrays are read, the logic mirrored here).

    Each rule names the file and function it mirrors; test_sync_census checks every name still exists there."""

    MIRRORS = (
        (os.path.join(HOOK, "coop_world.cpp"), ("bool IsLock(", "bool IsBreakableName(", "bool IsMovable(",
                                                 "bool IsGravestone(", "bool IsRoller(", "bool IsFaller(",
                                                 "bool IsLyingKey(", "bool IsGoldToken(", "bool IsCapstan(",
                                                 "bool IsShifter(", "bool IsWorldObject(")),
        (os.path.join(HOOK, "coop_objects_sync.cpp"), ("bool RemovedWhenTaken(", "bool IsShared(",
                                                        "bool IsOwnFollower(")),
        (os.path.join(HOOK, "coop_platforms.cpp"), ("bool IsDriver(",)),
        (os.path.join(HOOK, "coop_spawn.cpp"), ("bool IsBombFlower(",)),
    )

    def __init__(self, repo=REPO):
        world = _read(repo, os.path.join(HOOK, "coop_world.cpp"))
        top = world[: world.find("bool IsLock(")]
        self.prefixes, self.parts, self.grass = _array(top, "kPrefixes"), _array(top, "kParts"), _array(top, "kGrass")
        taken = _body(_read(repo, os.path.join(HOOK, "coop_objects_sync.cpp")), "bool RemovedWhenTaken(")
        self.taken_prefixes, self.taken_parts = _array(taken, "kPrefixes"), _array(taken, "kParts")
        # IsShared leaves these out before its Animal_ rule: each game's own (dogs, Epona, called horses)
        own = _body(_read(repo, os.path.join(HOOK, "coop_objects_sync.cpp")), "bool IsOwnFollower(")
        self.own_prefixes = tuple(re.findall(r'starts_with\("([^"]+)"\)', own))
        self.own_names = frozenset(re.findall(r'name == "([^"]+)"', own))
        faller = _body(world, "bool IsFaller(")
        self.faller_prefixes = tuple(re.findall(r'starts_with\("([^"]+)"\)', faller))
        self.driver_parts = _array(_body(_read(repo, os.path.join(HOOK, "coop_platforms.cpp")), "bool IsDriver("),
                                   "kParts")
        self.flower_prefixes = tuple(re.findall(r'starts_with\("([^"]+)"\)', _body(
            _read(repo, os.path.join(HOOK, "coop_spawn.cpp")), "bool IsBombFlower(")))

    # coop_world.cpp
    def is_lock(self, n):
        return n.startswith("Obj_") and "DoorChainLock" in n and "HrlCity" not in n

    def is_breakable(self, n):
        if n.endswith("_Gold"):
            return False  # IsGoldTwin: a world object (is_world), never a breakable
        return self.is_lock(n) or n in self.grass or (
            n.startswith("Obj_") and (n.startswith(tuple(self.prefixes)) or any(p in n for p in self.parts)))

    def is_gravestone(self, n):
        return n.startswith("Obj_Tombstone_") or n in ("Obj_Graveyard_Tombstone_A_01", "Obj_Graveyard_Tombstone_A_02")

    def is_roller(self, n):
        return n.startswith("Obj_") and "RollingRock_" in n and "RollingRockArea" not in n

    def is_movable(self, n):
        if not n.startswith("Obj_") or "BasePosAnchor" in n:
            return False
        return ("MovableBox_" in n or n.startswith(("Obj_SliderBox_", "Obj_AmosStatue_", "Obj_Goron_Statue_"))
                or self.is_roller(n) or self.is_gravestone(n))

    def is_capstan(self, n):
        return n.startswith("Obj_SpiritTemple_CapstanMirror_") or n == "Obj_ShadowTemple_Statue_A_01"

    def is_shifter(self, n):
        return self.is_capstan(n) or n.startswith((
            "Obj_FireTemple_HammerDropFloor_", "Obj_FireTemple_HammerDropPillar_", "Obj_FireTemple_HammerStair_",
            "Obj_InsideTheDekuTree_FallingLadder_", "Obj_InsideTheDekuTree_FallingFloor_")) or \
            n == "Obj_ShadowTemple_FallingFloor_A_03"

    def is_world(self, n):
        return (self.is_breakable(n) or self.is_movable(n) or self.is_shifter(n)
                or n.startswith(self.faller_prefixes + ("Obj_Dungeon_SmallKey",))
                or n == "Obj_Token_Gold" or (n.endswith("_Gold") and self.is_breakable(n[: -len("_Gold")])))

    # coop_objects_sync.cpp IsOwnFollower
    def is_own_follower(self, n):
        return n.startswith(self.own_prefixes) or n in self.own_names

    # coop_objects_sync.cpp RemovedWhenTaken and IsShared (its Enemy_/Npc_ branches do not reach placed objects)
    def is_taken(self, n):
        if self.is_own_follower(n):
            return False
        return (n.startswith(tuple(self.taken_prefixes)) or any(p in n for p in self.taken_parts)
                or n.startswith("Animal_") or self.is_breakable(n))

    # coop_spawn.cpp IsBombFlower: the fruit a player lifts goes to the others as a bomb
    def is_bomb_flower(self, n):
        return n.startswith(self.flower_prefixes)

    # coop_platforms.cpp IsDriver
    def is_driver(self, n):
        if n.startswith(("GroundControlActor_", "GrouondControlActor_")):
            return True
        return n.startswith(("Obj_", "Land_")) and any(p in n for p in self.driver_parts)


# A carried family's read plugs that its carrier delivers: the life an object loses (world, take), the place or turn
# of a moved one (world), a switch's state (its saved flag or the plug share). Plugs outside these are their own
# state (a torch's Burning, a lift's Moving) and need their own line.
LIFE_PLUGS = frozenset({"Dead", "Logic_Alive", "IsDeathProcedureComplete", "IsLifeZero", "Cutted", "NoCutted",
                        "IsStab", "Buried", "CanPassing"})
MOVE_PLUGS = frozenset({"IsStop", "IsFinishMove", "IsMoveAction", "GrabMoveTiming", "IsConstraint", "isDownEnd",
                        "IsOn_Xm", "IsOn_Xp", "IsOn_Zm", "IsOn_Zp", "Correct", "CorrectDirIndex", "InCorrect",
                        "RotateClockwise", "RotateCounterClockwise", "isHit"})
SWITCH_PLUGS = frozenset({"OnState", "OffState", "FirstOn", "isHit"})
ALL = None  # a table that names the actor itself: its state is restored from what the table carries

# Hook tables read whole: (label, file). A family member is named when a literal equals it, or is a prefix of it
# ending at a "_" (the tables' starts_with rules).
TABLES = (
    ("keys", "coop_dungeon.cpp"),
    ("chests", "coop_chests.cpp"),
    ("doors", "coop_door_seen.cpp"),
    ("boss door", "coop_boss_door.cpp"),
    ("presence gates", "coop_presence_gates.inc"),
    ("pickups", "coop_pickup_share_table.inc"),
    ("pivot", "coop_pivot.h"),
    ("event result", "coop_event_result.cpp"),
    ("ride start", "coop_ride_start.cpp"),
)

EVENT_FILES = ("coop_live_places.cpp", "coop_event_result.cpp", "coop_shared_scenes.cpp", "coop_hallway.cpp")


def _named(names, literal):
    return any(n == literal or (n.startswith(literal) and (literal.endswith("_") or n[len(literal)] == "_"))
               for n in names)


def _lits(text):
    out = set()
    for lit in LITERAL.findall(text):
        out.update(p for p in lit.split("+") if p)
    return out


class Carriers:
    def __init__(self, repo=REPO):
        self.rules = Rules(repo)
        self.tables = [(label, sorted(l for l in _lits(_read(repo, os.path.join(HOOK, f))) if is_placed(l)))
                       for label, f in TABLES]
        from .room_objects import is_paused_hazard, player_driven
        room = _read(repo, os.path.join(HOOK, "coop_room_objects.cpp"))
        self.riders = set(_array(room, "kRiderNames"))
        # kPlacements' pause-counter hazards (room_objects.PAUSE_PARTS) no player's own body drives: CoopCounters lines
        # their waits up (one with a shared input, the Forest Temple's falling ceiling, once it loops)
        self.paused = {n for n, why in self._plug_lines(_body(room, "kPlacements[] ="), 1, 2).items()
                       if is_paused_hazard(n) and not any(player_driven(w) for w in why)}
        self.switch_plugs = self._plug_lines(_body(room, "kSwitchPlugs[] ="), 1, 2)
        self.groups = set()
        for line in re.findall(r"^\s*\{(.*)\},", _body(room, "kGroupFlags[] ="), re.M):
            lits = LITERAL.findall(line.split("//")[0])
            if len(lits) >= 3:
                self.groups.update(p for p in lits[-1].split("+") if is_placed(p))
        eye = _read(repo, os.path.join(HOOK, "coop_eye_switch.cpp"))
        self.eye_plugs = self._plug_lines(_body(eye, "kSwitches[] ="), 2, 3)
        self.event_plugs = {}  # Obj_X.Plug named on a coop_event_result.cpp trigger line: the event result path drives it
        for line in _read(repo, os.path.join(HOOK, "coop_event_result.cpp")).splitlines():
            m = re.match(r"\s*\{Trigger::(\w+),.*//\s*([A-Za-z]\w*)\.(\w+)", line)
            if m and is_placed(m.group(2)):
                self.event_plugs.setdefault(m.group(2), set()).add(m.group(3))
        # The room events another player's game hears of: a live place, a result line, a shared scene, a hallway turn
        self.events = set()
        for name in EVENT_FILES:
            text = re.sub(r"//.*", "", _read(repo, os.path.join(HOOK, name)))
            self.events.update(l for l in _lits(text) if re.fullmatch(r"\w+", l))
        # Land_ parts of the room whose life a hook table shares (the covers of the hidden holes)
        self.lands = {l for l in _lits(_read(repo, os.path.join(HOOK, "coop_dungeon.cpp"))) if l.startswith("Land_")}
        story = _read(repo, os.path.join(HOOK, "coop_story.cpp"))
        self.story_items = {l for l in _lits(story) if l.startswith("Item_")}
        bean = _read(repo, os.path.join(HOOK, "coop_bean_spots.h"))
        self.bean = "Obj_SmallFarm_" in bean and "IsPlantedMagicBean_SmallFarm" in bean
        orders = _read(repo, os.path.join(HOOK, "coop_boss_orders.h"))
        self.boss_tiles = "ExecuteInsideGanonCastleBrokenFloorAI" in orders and "kTileReceive" in orders
        dungeon_h = _read(repo, os.path.join(HOOK, "coop_dungeon.h"))
        self.song_signs = "Obj_SongOfTimeSign_A_01" in dungeon_h and "kSongOfTimeFlags" in _read(
            repo, os.path.join(HOOK, "coop_dungeon.cpp"))
        self.holes = "Obj_InsideJabu_Jabu_Hole_A_01" in dungeon_h and "kOpenHoles" in _read(
            repo, os.path.join(HOOK, "coop_dungeon.cpp"))
        self.flags = set()
        for root in (HOOK, os.path.join("coop", "host")):
            for dp, _, files in os.walk(os.path.join(repo, root)):
                for f in files:
                    if f.endswith((".cpp", ".h", ".inc", ".hpp")):
                        self.flags |= _lits(_read(repo, os.path.relpath(os.path.join(dp, f), repo)))
        # Left out of the shared lists on purpose: a literal that says "not shared" is no carrier.
        self.hashes = {murmur3(l) for l in self.flags}
        self.not_shared = frozenset(_array(_read(repo, os.path.join(HOOK, "coop_dungeon.cpp")), "kNotShared"))

    @staticmethod
    def _plug_lines(block, name_at, plug_at):
        """{actor name: {plug}} from a generated table's lines (the name and plug literal positions)."""
        out = {}
        for line in re.findall(r"^\s*\{(.*)\},", block, re.M):
            lits = LITERAL.findall(line.split("//")[0])
            if len(lits) > max(name_at, plug_at):
                out.setdefault(lits[name_at], set()).add(lits[plug_at])
        return out

    def of(self, names):
        """[(carrier label, plugs it delivers or ALL)] for a family's member names."""
        r, out = self.rules, []
        if any(r.is_world(n) for n in names):
            out.append(("world", LIFE_PLUGS | MOVE_PLUGS))
        if any(r.is_taken(n) for n in names):
            out.append(("take", LIFE_PLUGS))
        if any(r.is_driver(n) for n in names):
            out.append(("platforms", frozenset()))
        if any(n in self.paused for n in names):
            out.append(("pause counter", frozenset({"isFalling"})))  # set by the same loop
        if any(r.is_bomb_flower(n) for n in names):
            out.append(("bomb fruit", frozenset()))
        if any(n in self.riders for n in names):
            out.append(("lift ride", frozenset({"RideOnPlayer", "RideOnCharacter"})))
        for label, table in (("switch share", self.switch_plugs), ("eye switch", self.eye_plugs)):
            plugs = set().union(*(table.get(n, set()) for n in names))
            if plugs:
                out.append((label, frozenset(plugs | SWITCH_PLUGS)))
        if any(n in self.groups for n in names):
            out.append(("group flag", ALL))
        if any(SWITCH.match(n) or PRESS_SWITCH.match(n) for n in names):
            out.append(("switch flags", SWITCH_PLUGS))  # their saved flags (coop_dungeon.cpp kFlags), stand mode
        plugs = set().union(*(self.event_plugs.get(n, set()) for n in names))
        if plugs:
            out.append(("event result", frozenset(plugs)))
        if any("Item_" + family(n) in self.story_items for n in names if n.startswith("Obj_")):
            out.append(("story item", ALL))  # coop_story.cpp: the item's own flags
        if self.bean and any(n.startswith("Obj_SmallFarm_") for n in names):
            out.append(("bean spots", ALL))  # coop_bean_spots.h: IsPlantedMagicBean_SmallFarm.<soil>
        if self.song_signs and any(n.startswith("Obj_SongOfTimeSign_") for n in names):
            out.append(("song of time signs", ALL))  # coop_dungeon.cpp kSongOfTimeFlags
        if self.boss_tiles and "Obj_InsideGanonCastle_BrokenFloor_A_01" in names:
            out.append(("boss orders", ALL))  # coop_boss_orders.h kTileReceive: Ganondorf's marks and falls of a tile
        if self.holes and any(n == "Obj_InsideJabu_Jabu_Hole_A_01" for n in names):
            out.append(("open holes", ALL))  # coop_dungeon.cpp kOpenHoles
        for label, lits in self.tables:
            if any(_named(names, l) for l in lits):
                out.append((label, ALL))
        return out


class Reasons:
    """sync_census_reasons.txt: '<family|plug|flag> <fnmatch pattern> <reason>' lines; '#' comments."""

    def __init__(self, path=REASONS):
        import fnmatch
        self._match = fnmatch.fnmatchcase
        self.lines = []
        with open(path, encoding="utf-8") as f:
            for raw in f:
                line = raw.strip()
                if not line or line.startswith("#"):
                    continue
                kind, pattern, why = line.split(None, 2)
                if kind not in ("family", "plug", "flag"):
                    raise ValueError(f"reasons: unknown kind {kind!r} in {line!r}")
                self.lines.append((kind, pattern, why))
        self.used = set()

    def of(self, kind, key):
        for i, (k, pattern, why) in enumerate(self.lines):
            if k == kind and self._match(key, pattern):
                self.used.add(i)
                return why
        return None


def scenery(row):
    return not row["nodes"] and not {"LifeRef", "AIInfoRef"} & set(row.get("pack", ()))


def derived(row):
    """Made and removed by its room's logic only: no plug of it is read, its wired inputs only create, delete or reset
    it, and its pack has no life and no AI that could change it by itself. Each game computes it from what feeds those
    inputs: saved flags (the flag census below) and other actors' plugs (the plug census)."""
    return (row["nodes"] and not row["plugs"] and set(row["inputs"]) <= NOT_DRIVING
            and not {"LifeRef", "AIInfoRef"} & set(row.get("pack", ())))


# How a reason ends: it says the object follows shared state, or that nothing about it can differ
PER_GAME, SCENERY = "(derived per game).", "(scenery)."


def said(why):
    """(verdict, detail) of a reasons line."""
    return ("derived" if why.endswith(PER_GAME) else "scenery" if why.endswith(SCENERY) else "per player"), why


class Follow:
    """What follows shared state on its own (design-census-families-rest-0152 phase 8), read from the scan's wiring.

    A family follows when it has an input that drives it (not only NOT_DRIVING ones), every source of those inputs is
    shared (shared()), no source of any input is a saved flag nobody shares, and every plug of it that a graph reads
    follows too: a torch lit by a player has shared inputs as well, but its Burning asks an event. An own Link's sensor
    on a driving input does not follow: it starts the object in one game only (a falling ceiling, a climb wall).
    One placement that no input drives keeps the whole family out (undriven(); the dream battles aside): the others'
    wiring says nothing about it.
    A family with a life and no AI (a chair an Iron Knuckle breaks) follows when its Dead sets the shared flag that
    deletes it.

    A plug follows when each reader is a setter of a shared or reasoned flag, an input of a decided family, an area or a
    demo's actor, or an event the others hear of; never through a gate that needs another object's state too ("&":
    two players can hold half each and neither game sees both). A mover's plugs (platforms) follow when its own inputs do.

    Least fixpoint: a family or plug is in only when what it rests on is in already; nothing vouches for itself."""

    def __init__(self, doc, carriers, reasons):
        self.doc, self.carriers, self.reasons = doc, carriers, reasons
        fams = doc["families"]
        self.found = {f: carriers.of(r["names"]) for f, r in fams.items()}
        self.why = {f: reasons.of("family", f) for f in fams}
        self.families, self.plugs = {}, {}  # name -> what it follows, in words
        before = None
        while before != (len(self.families), len(self.plugs)):
            before = (len(self.families), len(self.plugs))
            for fname, row in sorted(fams.items()):
                for plug, p in sorted(row["plugs"].items()):
                    if (fname, plug) not in self.plugs and not self.plug_decided(fname, plug):
                        why = self.plug(fname, row, p)
                        if why:
                            self.plugs[fname, plug] = why
                if fname not in self.families and not self.found[fname] and not self.why[fname]:
                    why = self.family(fname, row)
                    if why:
                        self.families[fname] = why

    def flag(self, name, seen=()):
        """True when a flag has the same value in every game: a shared list names it, or no save has it and everything
        that sets it is shared."""
        if name in self.carriers.not_shared or name in seen:
            return False
        if name in self.carriers.flags:
            return True
        froms = self.doc.get("visit", {}).get(name)
        return bool(froms) and all(self.shared(w, (*seen, name)) for w in froms)

    def expression(self, name):
        ops = self.doc.get("exps", {}).get(name)
        return bool(ops) and all(int(o[1:], 16) in self.carriers.hashes if o.startswith("#") else
                                 o != "enum" and self.flag(o) for o in ops)

    def plug_decided(self, fname, plug):
        return any(plugs is ALL or plug in plugs for _, plugs in self.found.get(fname, ())) or \
            bool(self.reasons.of("plug", f"{fname}.{plug}"))

    def shared(self, word, seen=()):
        kind, _, rest = word.partition(":")
        rest = rest.split("@")[0]
        name, _, plug = rest.rpartition(".")
        if kind == "flag":
            return self.flag(rest, seen)
        if kind == "exp":
            return self.expression(rest)
        if kind == "asker":
            return name in self.carriers.events
        if kind == "actor":  # the boss sync; a cover's shared break
            return name.startswith("Enemy_DungeonBoss_") or (plug in LIFE_PLUGS and name in self.carriers.lands)
        if kind == "plug":
            return (name, plug) in self.plugs or any(
                plugs is ALL or plug in plugs for _, plugs in self.found.get(name, ()))
        return False

    def blocked(self, row):
        """The saved flags among a family's sources that no shared list names."""
        names = {w[5:].split("@")[0] for words in row.get("from", {}).values() for w in words if w.startswith("flag:")}
        return sorted(n for n in names if n in self.doc["flags"] and not self.flag(n))

    @staticmethod
    def undriven(row):
        """What is wired to the placements no input drives, as a set of "A+B" input names."""
        return {i for i, scenes in row.get("undriven", {}).items() if set(scenes) - OWN_SCENES}

    def driven(self, row):
        """The sources of the inputs that drive a family; empty when there are none, one is not shared or a placement
        has none."""
        if self.undriven(row):
            return []
        words = {w for i, ws in row.get("from", {}).items() if i not in NOT_DRIVING for w in ws}
        return sorted(words) if words and all(self.shared(w) for w in words) and not self.blocked(row) else []

    def family(self, fname, row):
        if not all((fname, p) in self.plugs or self.plug_decided(fname, p) for p in row["plugs"]):
            return None
        words = self.driven(row)
        if words:
            return "follows " + self.say(words)
        dead = {w[4:] for w in row["plugs"].get("Dead", {}).get("to", ()) if w.startswith("set:")}
        gone = {w[5:] for w in row.get("from", {}).get("Logic_Delete", ()) if w.startswith("flag:")}
        if dead and dead == gone and set(row["from"]) == {"Logic_Delete"} \
                and self.undriven(row) <= {"Logic_Delete"} and "AIInfoRef" not in row.get("pack", ()) \
                and all(self.flag(n) for n in dead):
            return "broken in one game, its flag removes it in the others: " + self.say(sorted("flag:" + n for n in gone))
        return None

    def plug(self, fname, row, p):
        words = p.get("to", ())
        if words and all(self.reader(w) for w in words):
            return "only drives " + self.say(words)
        if any(label == "platforms" for label, _ in self.found[fname]) and self.driven(row):
            return "its mover follows " + self.say(self.driven(row))
        return None

    def reader(self, word):
        kind, _, rest = word.partition(":")
        if rest.endswith("&"):
            return False
        name = rest.rpartition(".")[0]
        if kind == "set":
            return self.flag(rest) or rest in self.carriers.not_shared or bool(self.reasons.of("flag", rest))
        if kind == "input":  # a "(derived per game)" sentence rests on what drives the object: it cannot vouch for that
            why = self.why.get(name)
            return bool(self.found.get(name) or why and not why.endswith(PER_GAME)) or name in self.families
        if kind == "asker":
            return rest in self.carriers.events
        return kind == "actor" and (name.startswith("Dm_") or "Area" in name)

    @staticmethod
    def say(words):
        shown = [w.partition(":")[2] + (" (on reload)" if w.endswith("@once") else "") for w in words]
        shown = [s.replace("@once", "") for s in shown]
        return ", ".join(shown[:3]) + (f" +{len(shown) - 3}" if len(shown) > 3 else "")


def classify(doc, carriers, reasons):
    """-> (families, plugs, flags, holes): rows of (key, verdict, detail); holes = sorted 'kind key' strings."""
    fam_rows, plug_rows, flag_rows, holes = [], [], [], []
    follow = Follow(doc, carriers, reasons)
    for fname, row in sorted(doc["families"].items()):
        found, why = follow.found[fname], follow.why[fname]
        if found:
            verdict, detail = "carried", ", ".join(label for label, _ in found)
        elif why:
            verdict, detail = said(why)
        elif scenery(row):
            verdict, detail = "scenery", "no logic node, no life, no AI in its pack"
        elif derived(row):
            verdict, detail = "derived", "made and removed by its room's logic only (inputs: " + \
                (", ".join(row["inputs"]) or "none") + ")"
        elif fname in follow.families:
            verdict, detail = "derived", follow.families[fname]
        else:
            blocked = follow.blocked(row)
            verdict, detail = "HOLE", "reads flags nobody shares: " + ", ".join(blocked) if blocked else ""
            holes.append("family " + fname)
        fam_rows.append((fname, verdict, detail))
        for plug in sorted(row["plugs"]):
            key = f"{fname}.{plug}"
            by = [label for label, plugs in found if plugs is ALL or plug in plugs]
            pwhy = reasons.of("plug", key)
            if by:
                pv, pd = "carried", ", ".join(by)
            elif pwhy or why:
                pv, pd = said(pwhy or why)
            elif (fname, plug) in follow.plugs:
                pv, pd = "derived", follow.plugs[fname, plug]
            else:
                pv, pd = "HOLE", ""
                holes.append("plug " + key)
            plug_rows.append((key, pv, pd))
    for name, f in sorted(doc["flags"].items()):
        why = reasons.of("flag", name)
        if name in carriers.not_shared:
            v, d = "per player", "left out of the shared flags on purpose (coop_dungeon.cpp kNotShared)"
        elif name in carriers.flags:
            v, d = "named", "a hook or host list names it"
        elif why:
            v, d = "per player", why
        else:
            v, d = "HOLE", ""
            holes.append("flag " + name)
        flag_rows.append((name, v, d))
    return fam_rows, plug_rows, flag_rows, sorted(holes)


def read_undecided(path=UNDECIDED):
    with open(path, encoding="utf-8") as f:
        return [l.strip() for l in f if l.strip() and not l.startswith("#")]


def gate(doc, carriers, reasons, undecided):
    """-> (new holes, stale undecided lines). Both must be empty."""
    *_, holes = classify(doc, carriers, reasons)
    hs, us = set(holes), set(undecided)
    return sorted(hs - us), sorted(us - hs)


def _cell(text):
    return text.replace("|", "/")


def markdown(doc, carriers, reasons, undecided):
    fams, plugs, flags, holes = classify(doc, carriers, reasons)
    count = lambda rows, v: sum(1 for r in rows if r[1] == v)  # noqa: E731
    shown = lambda v: "undecided" if v == "HOLE" else v  # noqa: E731
    out = ["# Sync census",
           "",
           "Every placed room object family, every output plug a room graph reads, and every saved flag a room graph",
           "reads or sets, with what carries it to the other games or why it stays each player's own. Generated by",
           "`tools/puppet_pack/sync_census.py --md docs/sync-census.md` from the committed scan",
           "(`tools/puppet_pack/sync_census.json`), the hook's own name rules and tables, and",
           "`tools/puppet_pack/sync_census_reasons.txt`. Do not edit by hand.",
           "",
           "**undecided** = a hole the first census found, listed in `tools/puppet_pack/sync_census_undecided.txt`.",
           "That list may only shrink: test_sync_census.py fails on a new hole and on a line that is no longer one.",
           "The phases of design-sync-holes-sweep-0152 close most of them; each fix deletes its lines.",
           "",
           f"- Families: {len(fams)} ({count(fams, 'carried')} carried, {count(fams, 'per player')} per player,"
           f" {count(fams, 'scenery')} scenery, {count(fams, 'derived')} derived, {count(fams, 'HOLE')} undecided)",
           f"- Plugs read by room graphs: {len(plugs)} ({count(plugs, 'carried')} carried,"
           f" {count(plugs, 'derived')} derived, {count(plugs, 'per player')} per player,"
           f" {count(plugs, 'HOLE')} undecided)",
           f"- Saved flags read or set by room graphs: {len(flags)} ({count(flags, 'named')} named by a shared list,"
           f" {count(flags, 'per player')} per player, {count(flags, 'HOLE')} undecided)",
           "",
           "Carriers: world = CoopWorld (coop_world.cpp IsWorldObject), take = the objects sync's taken rule",
           "(coop_objects_sync.cpp RemovedWhenTaken), platforms = CoopPlatforms::IsDriver, lift ride = kRiderNames,",
           "switch share = kSwitchPlugs, group flag = kGroupFlags (coop_room_objects.cpp), eye switch = kSwitches",
           "(coop_eye_switch.cpp), and the tables of " + ", ".join(f"{f} ({label})" for label, f in TABLES) + ".",
           "A carrier delivers only its own plugs: world and take the life (Dead, Logic_Alive, ...), world also a",
           "moved object's place and turn, a switch its state; a table that names the actor delivers all of them.",
           "Also: switch flags = eye_switches.py's switch name rules (their saved flags, coop_dungeon.cpp kFlags),",
           "event result = the object.plug a coop_event_result.cpp trigger line names, story item = coop_story.cpp's",
           "Item_ of the same name, pause counter = kPlacements' free hazards (coop_counters.cpp AlignPause),",
           "bean spots = coop_bean_spots.h, song of time signs = kSongOfTimeFlags,",
           "boss orders = coop_boss_orders.h kTileReceive (Ganondorf's floor tiles),",
           "open holes = coop_dungeon.cpp kOpenHoles.",
           "bomb fruit = CoopSpawn's thrown bomb (coop_spawn.cpp IsBombFlower).",
           "**derived** = each game computes it from state that is shared: made and removed by its room's logic only (no",
           "plug of it read, no input but create, delete, reset, no life and no AI of its own), or every input that",
           "drives it (each placement has one) comes from a shared flag, a carried or derived plug, an event the other",
           "games hear of or the boss (sync_census.py Follow; a sensor of the player's own Link does not count), or a reasons line says so.",
           "A plug is derived when all it drives is a shared flag, a decided object, an area or such an event, and no gate",
           "on the way needs another object's state too.",
           "",
           "## Families",
           "",
           "| Family | Placed | Logic nodes | Scenes | Verdict | Carrier or reason |",
           "|---|---|---|---|---|---|"]
    for fname, v, d in fams:
        row = doc["families"][fname]
        scenes = ", ".join(row["scenes"][:4]) + (f" +{len(row['scenes']) - 4}" if len(row["scenes"]) > 4 else "")
        out.append(f"| `{fname}` | {row['placed']} | {row['nodes']} | {scenes} | {shown(v)} | {_cell(d)} |")
    out += ["", "## Plugs read by room graphs", "", "| Plug | Reads | Verdict | Carrier or reason |", "|---|---|---|---|"]
    for key, v, d in plugs:
        fname, plug = key.split(".", 1)
        out.append(f"| `{key}` | {doc['families'][fname]['plugs'][plug]['reads']} | {shown(v)} | {_cell(d)} |")
    once = sorted({(f, i, w.split(":", 1)[1].split("@")[0]) for f, row in doc["families"].items()
                   for i, words in row.get("from", {}).items() for w in words if w.endswith("@once")})
    verdict = {f: v for f, v, _ in fams}
    out += ["", "## Inputs the room reads only when it loads", "",
            "Behind a gate with UpdateOnce: a flag from another game shows here after a reload.", "",
            "| Family | Input | Source | Family verdict |", "|---|---|---|---|"]
    out += [f"| `{f}` | `{i}` | `{w}` | {shown(verdict[f])} |" for f, i, w in once]
    out += ["", "## Saved flags read or set by room graphs, not named by a shared list", "",
            "Flags a hook or host list names are only counted above.", "",
            "| Flag | Table | Read in | Set in | Verdict | Reason |", "|---|---|---|---|---|---|"]
    for name, v, d in flags:
        if v == "named":
            continue
        f = doc["flags"][name]
        out.append(f"| `{name}` | {f['table']} | {', '.join(f['read'][:3])} | {', '.join(f['set'][:3])} |"
                   f" {shown(v)} | {_cell(d)} |")
    return "\n".join(out) + "\n"


def write_data(doc, path=DATA):
    """The scan as json, one family and one flag per line (small diffs when the game or the walk changes)."""
    line = lambda k, v: json.dumps(k) + ": " + json.dumps(v, sort_keys=True, separators=(",", ":"))  # noqa: E731
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write("{\n" + json.dumps("source") + ": " + json.dumps(doc["source"]) + ",\n")
        for part in ("families", "visit", "exps", "flags"):
            rows = sorted(doc[part].items())
            f.write(json.dumps(part) + ": {\n" + ",\n".join(line(k, v) for k, v in rows) + "\n}")
            f.write(",\n" if part != "flags" else "\n")
        f.write("}\n")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--romfs", help="scan this romfs dump (writes the json with --write)")
    ap.add_argument("--write", action="store_true", help="write tools/puppet_pack/sync_census.json from --romfs")
    ap.add_argument("--check", action="store_true", help="exit 1 on a new hole or a stale undecided line")
    ap.add_argument("--md", help="write the census page here (docs/sync-census.md)")
    ap.add_argument("--undecided", action="store_true",
                    help="rewrite sync_census_undecided.txt with today's holes (first run only: it may only shrink)")
    a = ap.parse_args(argv)
    if a.romfs:
        doc = scan(a.romfs)
        if a.write:
            write_data(doc)
    with open(DATA, encoding="utf-8") as f:
        doc = json.load(f)
    carriers, reasons = Carriers(), Reasons()
    if a.undecided:
        *_, holes = classify(doc, carriers, reasons)
        with open(UNDECIDED, "w", encoding="utf-8", newline="\n") as f:
            f.write("# The holes the first sync census found (sync_census.py --undecided). This list may only shrink:\n"
                    "# give a line a carrier (hook) or a reason (sync_census_reasons.txt), then delete it.\n")
            f.write("".join(h + "\n" for h in holes))
    undecided = read_undecided()
    if a.md:
        with open(a.md, "w", encoding="utf-8", newline="\n") as f:
            f.write(markdown(doc, carriers, reasons, undecided))
    new, stale = gate(doc, carriers, reasons, undecided)
    for h in new:
        print("sync census: new hole:", h)
    for h in stale:
        print("sync census: no longer a hole, delete from sync_census_undecided.txt:", h)
    print(f"sync census: {len(doc['families'])} families, {len(undecided)} undecided, {len(new)} new holes,"
          f" {len(stale)} stale lines")
    return 1 if a.check and (new or stale) else 0


if __name__ == "__main__":
    sys.exit(main())
