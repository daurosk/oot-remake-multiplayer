"""Size-table guard: every file in a pack actor we add has at least the room the game gives the same kind of file.

    python -m puppet_pack.size_guard --romfs <the game's extracted romfs> --mod <a built mod's romfs folder>

The game parses each param of an actor in a heap of the file's size-table entry. Its own entries run some KB over
the file (a BSAParam ~5.3 KB, a SchedulerParam 5.7-7.7 KB, an ELinkParam of 84 bytes 5160). A file of ours sized
as its bytes and 4 KB is too small: the game drops the actor's create (state 4, 'request dropped'), with no other
sign. That was issue 111 (the puppet's ActorParam), forms-pick-342 (every CoopForm_* / CoopFormCopy_*: their own
BSAParam and SchedulerParam), the native copies' ModelInfo (CoopNative_*: all 15 creates dropped on rc17d) and the
seed trail's ELinkParam / AIInfo (CoopShotTrail_Seed: never made).

The rule, for every member of every pack actor the mod adds (a Pack/Actor pack the game does not have) that has
an entry (a file with none is sized by the game itself):
- `kind floor`: entry - bytes >= the smallest entry - bytes the game gives any file of the same kind (same folder
  and file type, e.g. Component/ModelInfo/*.engine__component__ModelInfo.bgyml) in its own actor packs;
- `game file`: a file with the same bytes as a game file of that kind has at least that file's entry (the
  smallest, when several game files have those bytes);
- and at least its own bytes.
A kind the game has no entry for is held to the last rule only.

And for every member of a game actor pack the mod replaces (a Pack/Actor pack the game has too) that is longer than
the game's own member of that path (`grown`): entry >= the game's entry + twice what it grew by (its bytes and a
parsed copy of the longer names), as build.grown_room gives it. That was rc12 (crash-20261202T1410*): Player_Child's
ActorParam grew by a LiftableRef on the game's 8,376 entry, ran out of heap at the save load and crashed both games.

`other_shorts` holds OTHER mods' actor packs (a randomizer seed, e.g. one made on ootrando.com) to the same rules at
every start (merge_tables.merge_mods), against the entry the game will read (the largest of the game's and every enabled
mod's table, as Longshot 3.2 merges them: host/mods.c, restbl_merge): row 506 (chubblex, 0.13.2), a seed's
Obj_Rando_BrokenRock_A_01 (the game's rock with 11 Components for 9, sized near the game's 6,728) ran out of parse heap
entering Goron City, the rc12 crash frame for frame. A new file with a `$parent` (an ActorParam copied from a game
actor) also gets the `copied` rule: at least the largest entry the game gives a file of its kind with that `$parent`,
plus twice what it is longer than that file and the margin.
"""
import argparse
import glob
import hashlib
import os
import sys
from collections import namedtuple

if __package__ in (None, ""):  # run as a script: python tools/puppet_pack/size_guard.py
    sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    __package__ = "puppet_pack"

from . import byml, rstb, sarc, zs  # noqa: E402

TABLE_GLOB = ("System", "Resource", "ResourceSizeTable.Product.*.rsizetable.zs")

Short = namedtuple("Short", "actor path entry need rule")


def kind(path):
    """A member's kind: (its folder, its file type: the name after the first dot)."""
    folder, _, base = path.rpartition("/")
    return folder, base.split(".", 1)[1] if "." in base else ""


def _digest(data):
    return hashlib.sha1(data).digest()


class GameSizes:
    """The game's entries for the kinds of file in its own actor packs: the smallest room over the bytes per kind
    (`floors`), and the smallest entry per (kind, bytes) (`same`)."""

    def __init__(self):
        self.floors = {}
        self.floor_of = {}
        self.same = {}

    def add(self, path, data, entry):
        if not entry:
            return
        k = kind(path)
        room = entry - len(data)
        if k not in self.floors or room < self.floors[k]:
            self.floors[k] = room
            self.floor_of[k] = path
        key = (k, _digest(data))
        if key not in self.same or entry < self.same[key][0]:
            self.same[key] = (entry, path)

    @classmethod
    def from_packs(cls, packs, table, kinds=None):
        """`packs`: {actor: {member path: bytes}} of the game; `table`: the game's size table."""
        out = cls()
        for members in packs.values():
            for path, data in members.items():
                if kinds is None or kind(path) in kinds:
                    out.add(path, data, table.get(path))
        return out

    def need(self, path, data):
        """(the smallest entry `path` with these bytes may have, the rule that sets it)."""
        return self.need_of(path, len(data), _digest(data))

    def need_of(self, path, length, digest):
        """need() from the bytes' length and _digest only (other_shorts keeps no bytes)."""
        k = kind(path)
        need, rule = length, "its bytes"
        if k in self.floors and length + self.floors[k] > need:
            need = length + self.floors[k]
            rule = f"kind floor {self.floors[k]} over the bytes ({self.floor_of[k]})"
        same = self.same.get((k, digest))
        if same and same[0] > need:
            need, rule = same[0], f"game file with the same bytes ({same[1]})"
        return need, rule


def short_entries(packs, table, game):
    """[Short] for every member of `packs` ({actor: {member path: bytes}}, the packs we add) whose entry in `table`
    (the mod's size table) is below what `game` (GameSizes) asks for it. Members with no entry are left out."""
    out = []
    for actor in sorted(packs):
        for path, data in sorted(packs[actor].items()):
            entry = table.get(path)
            if not entry:
                continue
            need, rule = game.need(path, data)
            if entry < need:
                out.append(Short(actor, path, entry, need, rule))
    return out


def grown_entries(game_packs, game_table, packs, table):
    """[Short] for every member of `packs` ({actor: {path: bytes}}, game packs the mod replaces) that is longer than
    the game's member of that path (`game_packs`, same shape) and whose entry in `table` is below the game's entry
    (`game_table`) plus twice what it grew by. Members the game has no entry for are left out."""
    out = []
    for actor in sorted(packs):
        game = game_packs.get(actor) or {}
        for path, data in sorted(packs[actor].items()):
            old = game.get(path)
            game_entry = game_table.get(path)
            if old is None or not game_entry or len(data) <= len(old):
                continue
            need = game_entry + 2 * (len(data) - len(old))
            entry = table.get(path) or 0
            if entry < need:
                out.append(Short(actor, path, entry, need, f"grown by {len(data) - len(old)} bytes over the game's "
                                 f"{len(old)} on its entry {game_entry}"))
    return out


MARGIN = 0x1000   # (build.PACK_SIZE_MARGIN: build imports this module)

# Loose game files (no actor pack) a mod replaces with a longer copy, held to the `grown` rule as a pack member:
# the ELink2 effect table with the weapon-look keys (build.weapon_look_elink, design-trial-weapon-looks-0144 P1).
# and the list of always-loaded effect files with the element looks' files (build.element_effect_list).
GROWN_FILES = (("ELink2", "elink2.Product.*.belnk.zs"), ("Effect", "EffectFileInfo.Product.*.byml.zs"))


def grown_files(dicts, romfs, game_table, mod_romfs, mod_table):
    """[Short] for every GROWN_FILES file the mod has that is longer than the game's and whose entry in `mod_table`
    is below the game's entry plus twice what it grew by (actor: the file's folder)."""
    out = []
    for parts in GROWN_FILES:
        for path in sorted(glob.glob(os.path.join(mod_romfs, *parts))):
            name = os.path.relpath(path, mod_romfs).replace(os.sep, "/")
            src = os.path.join(romfs, *name.split("/"))
            if not os.path.isfile(src):
                continue
            key = name[:-3] if name.endswith(".zs") else name
            new = zs.maybe_decompress(dicts, _read(path))
            old = zs.maybe_decompress(dicts, _read(src))
            out += grown_entries({parts[0]: {key: old}}, game_table, {parts[0]: {key: new}}, mod_table)
    return out


def parent_of(path, data):
    """The pack member a byml file's `$parent` names (build.ref_to_member), else None."""
    if not path.endswith((".bgyml", ".byml")):
        return None
    try:
        doc = byml.loads(data)
    except Exception:   # (not a byml we can read: no parent rule for it)
        return None
    ref = doc.get("$parent") if isinstance(doc, dict) else None
    if not isinstance(ref, str) or not ref:
        return None
    p = ref[1:] if ref.startswith("?") else ref
    if p.startswith("Work/"):
        p = p[5:]
        if p.endswith(".gyml"):
            p = p[:-5] + ".bgyml"
    return p


def other_shorts(game_packs, game_table, mod_packs, entry_of):
    """[Short] for the members of other mods' actor packs whose entry the game will read is short (row 506).

    `mod_packs`: an iterable of (mod name, packs), packs {actor: {member path: bytes}} or a lazy iterable of
    (actor, {member path: bytes}) (merge_tables reads one pack at a time: only a small record of each member with an
    entry is kept, never its bytes, so memory stays bounded by one pack, fix-size-tables-memory-0144);
    `entry_of(path)`: the entry the game will read for a path (0/None: none, the game sizes it itself: left out); `game_packs`: an iterable of (actor, {path: bytes}), the
    game's own actor packs (read once, and only when some member has an entry); `game_table`: the game's size table.
    - a member whose path the game has (a game pack replaced, or a game file copied in): when it is longer than the
      game's file, entry >= the game's entry + twice what it grew by + MARGIN (`grown`, build.grown_room);
    - a member the game has not: `kind floor` and `game file` (GameSizes.need), and `copied` (its `$parent` above);
    Short.actor is `<mod>: <actor>`."""
    cands, parsed = [], {}
    for mod, packs in mod_packs:
        mine = []
        for actor, members in (packs.items() if isinstance(packs, dict) else packs):
            for path, data in members.items():
                entry = entry_of(path)
                if entry:
                    digest = _digest(data)
                    if (path, digest) not in parsed:
                        parsed[(path, digest)] = parent_of(path, data)
                    mine.append((actor, path, len(data), digest, entry))
        cands += [(mod,) + c for c in sorted(mine, key=lambda c: (c[0], c[1]))]
    if not cands:
        return []
    parents = {}   # (the first candidate's `$parent` per path, in mod, actor, path order)
    for _, _, path, _, digest, _ in cands:
        parents.setdefault(path, parsed[(path, digest)])
    paths = {c[2] for c in cands}
    kinds = {kind(c[2]) for c in cands}
    parent_kinds = {kind(p) for p, par in parents.items() if par}
    lengths, game, best = {}, GameSizes(), {}
    for _, members in game_packs:
        for path, data in members.items():
            if path in paths:
                lengths[path] = min(lengths.get(path, len(data)), len(data))
            k = kind(path)
            if k in kinds:
                game.add(path, data, game_table.get(path))
            if k in parent_kinds:
                entry = game_table.get(path)
                par = parent_of(path, data) if entry else None
                if par and ((k, par) not in best or entry > best[(k, par)][0]):
                    best[(k, par)] = (entry, len(data), path)
    out = []
    for mod, actor, path, length, digest, entry in cands:
        if path in lengths:
            game_entry = game_table.get(path)
            if not game_entry or length <= lengths[path]:
                continue
            grown = length - lengths[path]
            need = game_entry + 2 * grown + MARGIN
            rule = f"grown by {grown} bytes over the game's {lengths[path]} on its entry {game_entry}"
        else:
            need, rule = game.need_of(path, length, digest)
            par = parents.get(path)
            copied = best.get((kind(path), par)) if par else None
            if copied:
                n = copied[0] + 2 * max(0, length - copied[1]) + MARGIN
                if n > need:
                    need, rule = n, f"copied: the game's largest entry with $parent {par} ({copied[2]}, {copied[0]})"
        if entry < need:
            out.append(Short(f"{mod}: {actor}", path, entry, need, rule))
    return out


def _read(path):
    with open(path, "rb") as f:
        return f.read()


def _table(dicts, romfs):
    found = glob.glob(os.path.join(romfs, *TABLE_GLOB))
    if len(found) != 1:
        raise SystemExit(f"size_guard: want one size table in {romfs}, found {len(found)}")
    return rstb.Rstb.loads(dicts.decompress(_read(found[0])))


def _packs(dicts, folder, names):
    out = {}
    for name in names:
        out[name] = sarc.read(zs.maybe_decompress(dicts, _read(os.path.join(folder, name + ".pack.zs"))))
    return out


def _pack_names(folder):
    return {f[:-len(".pack.zs")] for f in os.listdir(folder) if f.endswith(".pack.zs")} if os.path.isdir(folder) \
        else set()


def check_packs(game_packs, game_table, new_packs, mod_table):
    """[Short] for `new_packs` ({actor: {member path: bytes}}, the packs a mod adds) and `mod_table` (its size table)
    against `game_packs` (the game's actor packs, same shape) and `game_table` (the game's size table)."""
    kinds = {kind(p) for members in new_packs.values() for p in members}
    return short_entries(new_packs, mod_table, GameSizes.from_packs(game_packs, game_table, kinds))


def check_romfs(romfs, mod_romfs, dicts=None):
    """([Short], how many new packs) for the mod at `mod_romfs` (its romfs folder) built from the game at `romfs` (an
    extracted romfs): its new actor packs and its size table against the game's actor packs and size table."""
    dicts = dicts or zs.Dicts.from_romfs(romfs)
    game_dir = os.path.join(romfs, "Pack", "Actor")
    mod_dir = os.path.join(mod_romfs, "Pack", "Actor")
    game_names = _pack_names(game_dir)
    new = _packs(dicts, mod_dir, sorted(_pack_names(mod_dir) - game_names))
    kinds = {kind(p) for members in new.values() for p in members}
    game_table = _table(dicts, romfs)
    game = GameSizes()
    for name in sorted(game_names):  # (one pack at a time: the game's packs together are too big to hold)
        for path, data in _packs(dicts, game_dir, [name])[name].items():
            if kind(path) in kinds:
                game.add(path, data, game_table.get(path))
    mod_table = _table(dicts, mod_romfs)
    shorts = short_entries(new, mod_table, game)
    for name in sorted(_pack_names(mod_dir) & game_names):  # (the game packs it replaces: their grown members)
        shorts += grown_entries(_packs(dicts, game_dir, [name]), game_table, _packs(dicts, mod_dir, [name]), mod_table)
    shorts += grown_files(dicts, romfs, game_table, mod_romfs, mod_table)
    return shorts, len(new)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--romfs", required=True, help="the game's extracted romfs folder")
    ap.add_argument("--mod", required=True, help="a built mod's romfs folder (with Pack/Actor and its size table)")
    a = ap.parse_args(argv)
    shorts, n = check_romfs(a.romfs, a.mod)
    for s in shorts:
        print(f"SHORT {s.actor}: {s.path} entry {s.entry} < {s.need} ({s.rule})")
    print(f"size_guard: {n} new actor packs (and the game packs it replaces), {len(shorts)} short entries")
    return 1 if shorts else 0


if __name__ == "__main__":
    sys.exit(main())
