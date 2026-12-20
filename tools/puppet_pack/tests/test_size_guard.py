"""Tests for the size-table guard (size_guard.py): every file in a pack actor we add has the room the game gives
the same kind of file. Synthetic data only.

    python tools/puppet_pack/tests/test_size_guard.py

assert_guarded is the check each actor family's own test runs on what its writer made (test_enemy_forms,
test_native_copy, test_puppet_pack: forms, native copies, the seed trail and impacts, puppets, gear-colour copies).
"""
import os
import sys
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import build, byml, size_guard  # noqa: E402

# The room the game's own params have over their bytes in the dump romfs (BSAParam 5312.., ELinkParam 84 bytes ->
# 5160, AIInfo 216 -> 5312): the fakes give every game file this much, so 'file + 4 KB' is short as in the game.
GAME_ROOM = 5100
OLD_RULE = build.PACK_SIZE_MARGIN  # the 'file + 4 KB' sizing behind issue 111, rows 342, native and the seed trail


class Table:
    """A size table on a dict (get / set / add_new, as rstb.Rstb)."""

    def __init__(self, rows=None):
        self.rows = dict(rows or {})

    def get(self, path):
        return self.rows.get(path)

    def set(self, path, size):
        self.rows[path] = size

    add_new = set


def game_like(packs, table=None, room=GAME_ROOM):
    """`table` (a new Table if None) with every member of `packs` ({actor: {path: bytes}}) that has no entry yet given
    its bytes and `room`, as the game's own entries."""
    table = table if table is not None else Table()
    for members in packs.values():
        for path, data in members.items():
            if not table.get(path):
                table.set(path, len(data) + room)
    return table


def assert_guarded(tc, game_packs, game_table, new_packs, mod_table, want=()):
    """`tc` fails if any member of `new_packs` has a short entry in `mod_table`, or if one shrunk to the old rule
    (its bytes and 4 KB) is NOT caught where the game's entries ask more than that. `want`: member paths that must
    have an entry (the family's own params). Returns how many shrunk entries were caught."""
    shorts = size_guard.check_packs(game_packs, game_table, new_packs, mod_table)
    tc.assertEqual([f"{s.actor}: {s.path} {s.entry} < {s.need} ({s.rule})" for s in shorts], [])
    game = size_guard.GameSizes.from_packs(game_packs, game_table)
    caught = 0
    for actor, members in sorted(new_packs.items()):
        for path, data in sorted(members.items()):
            if path in want:
                tc.assertTrue(mod_table.get(path), f"{actor}: {path} has no entry")
            old = len(data) + OLD_RULE
            if not mod_table.get(path) or game.need(path, data)[0] <= old:
                continue
            got = [s.path for s in size_guard.check_packs(game_packs, game_table, {actor: members},
                                                          _Shrunk(mod_table, path, old))]
            tc.assertIn(path, got, f"{actor}: {path} shrunk to its bytes and 4 KB was not caught")
            caught += 1
    return caught


class _Shrunk:
    def __init__(self, table, path, size):
        self.table, self.path, self.size = table, path, size

    def get(self, path):
        return self.size if path == self.path else self.table.get(path)


def doc(n):
    return byml.dumps({"UserName": "x" * n})


ELINK = "Component/ELink/Src.engine__component__ELinkParam.bgyml"
BSA = "Component/BSAParam/Src.game__component__BSAParam.bgyml"


class RuleTest(unittest.TestCase):
    def setUp(self):
        self.game = {"Src": {ELINK: doc(10), BSA: doc(300)}}
        self.game_table = Table({ELINK: len(doc(10)) + 5160, BSA: len(doc(300)) + 5312})

    def check(self, new, rows):
        return size_guard.check_packs(self.game, self.game_table, new, Table(rows))

    def test_kind(self):
        self.assertEqual(size_guard.kind("Component/ModelInfo/X.engine__component__ModelInfo.bgyml"),
                         ("Component/ModelInfo", "engine__component__ModelInfo.bgyml"))
        self.assertEqual(size_guard.kind("AI/X.root.ainb"), ("AI", "root.ainb"))
        self.assertEqual(size_guard.kind("Pack"), ("", ""))

    def test_the_old_file_and_4_kb_is_short(self):
        # CoopShotTrail_Seed (forms-pick-342): its ELinkParam had its bytes and 4 KB where the game gives 5160
        path = "Component/ELink/CoopShotTrail_Seed.engine__component__ELinkParam.bgyml"
        data = doc(40)
        [s] = self.check({"CoopShotTrail_Seed": {path: data}}, {path: len(data) + OLD_RULE})
        self.assertEqual((s.actor, s.path, s.entry, s.need), ("CoopShotTrail_Seed", path, len(data) + OLD_RULE,
                                                              len(data) + 5160))
        self.assertIn("kind floor", s.rule)
        self.assertEqual(self.check({"A": {path: data}}, {path: len(data) + 5160}), [])

    def test_a_copy_of_a_game_file_has_at_least_its_entry(self):
        # CoopForm_Stalchild's BSAParam: the enemy's bytes under its own name; the game's entry of those bytes
        path = "Component/BSAParam/CoopForm_X.game__component__BSAParam.bgyml"
        self.game_table.set(BSA, 9000)
        [s] = self.check({"CoopForm_X": {path: doc(300)}}, {path: len(doc(300)) + 5312})
        self.assertEqual(s.need, 9000)
        self.assertIn(BSA, s.rule)
        self.assertEqual(self.check({"CoopForm_X": {path: doc(300)}}, {path: 9000}), [])

    def test_smallest_room_of_the_kind(self):
        # the floor is the game's smallest room of the kind: a file sized as the roomiest is not asked for more
        self.game["Other"] = {"Component/BSAParam/O.game__component__BSAParam.bgyml": doc(5)}
        self.game_table.set("Component/BSAParam/O.game__component__BSAParam.bgyml", len(doc(5)) + 7000)
        path = "Component/BSAParam/New.game__component__BSAParam.bgyml"
        self.assertEqual(self.check({"N": {path: doc(50)}}, {path: len(doc(50)) + 5312}), [])

    def test_no_entry_and_unknown_kinds(self):
        # no entry: the game sizes the file itself (CoopShotFx_*'s SLink, the puppets' ModelInfo are made so)
        self.assertEqual(self.check({"A": {ELINK.replace("Src", "A"): doc(40)}}, {}), [])
        # a kind the game has no entry for: only its bytes
        path = "Component/New/A.x__New.bgyml"
        self.assertEqual(self.check({"A": {path: doc(40)}}, {path: len(doc(40))}), [])
        [s] = self.check({"A": {path: doc(40)}}, {path: len(doc(40)) - 1})
        self.assertEqual(s.rule, "its bytes")

    def test_assert_guarded_catches_a_shrunk_entry(self):
        path = "Component/ELink/A.engine__component__ELinkParam.bgyml"
        new = {"A": {path: doc(40)}}
        self.assertEqual(assert_guarded(self, self.game, self.game_table, new, Table({path: len(doc(40)) + 5200}),
                                        want=[path]), 1)
        with self.assertRaises(AssertionError):
            assert_guarded(self, self.game, self.game_table, new, Table({path: len(doc(40)) + OLD_RULE}))

    def test_check_romfs_reads_folders(self):
        # the CLI's path: game and mod folders with packs and size tables (plain, no zstd)
        import tempfile
        from puppet_pack import rstb, sarc
        with tempfile.TemporaryDirectory() as d:
            game, mod = os.path.join(d, "game"), os.path.join(d, "mod")

            def put(root, actor, members, table):
                os.makedirs(os.path.join(root, "Pack", "Actor"), exist_ok=True)
                os.makedirs(os.path.join(root, "System", "Resource"), exist_ok=True)
                if actor:
                    with open(os.path.join(root, "Pack", "Actor", actor + ".pack.zs"), "wb") as f:
                        f.write(sarc.write(members))
                t = rstb.Rstb()
                for p, n in table.items():
                    t.add_new(p, n)
                with open(os.path.join(root, "System", "Resource", "ResourceSizeTable.Product.1.T.rsizetable.zs"),
                          "wb") as f:
                    f.write(t.dumps())
            put(game, "Src", self.game["Src"], self.game_table.rows)
            path = "Component/ELink/A.engine__component__ELinkParam.bgyml"
            put(mod, "CoopA", {path: doc(40)}, {path: len(doc(40)) + OLD_RULE})
            shorts, n = size_guard.check_romfs(game, mod, dicts=_Plain())
            self.assertEqual(n, 1)
            self.assertEqual([s.path for s in shorts], [path])


class OtherShortsTest(unittest.TestCase):
    """Row 506: other mods' actor packs (a seed made on ootrando.com: Obj_Rando_BrokenRock_A_01, the game's rock with
    11 Components for 9, sized near the game's entry) against the entry the game will read."""

    PARENT = "Work/Actor/WallCrack.engine__actor__ActorParam.gyml"
    GAME_AP = "Actor/Obj_BrokenRock_A_01.engine__actor__ActorParam.bgyml"
    RANDO_AP = "Actor/Obj_Rando_BrokenRock_A_01.engine__actor__ActorParam.bgyml"
    WALL_AP = "Actor/WallCrack.engine__actor__ActorParam.bgyml"
    ELINK = "Component/ELink/Obj_BrokenRock_A_01.engine__component__ELinkParam.bgyml"

    def ap(self, n):
        return byml.dumps({"$parent": self.PARENT, "Components": {f"C{i}": f"Work/Component/X{i}.gyml" for i in range(n)}})

    def setUp(self):
        self.game_packs = {"Obj_BrokenRock_A_01": {self.GAME_AP: self.ap(9), self.WALL_AP: doc(300), self.ELINK: doc(20)}}
        self.game_table = Table({self.GAME_AP: 6728, self.WALL_AP: 9592, self.ELINK: 5160})

    def shorts(self, mod_members, mod_rows):
        rows = dict(self.game_table.rows)
        rows.update(mod_rows)
        return size_guard.other_shorts(self.game_packs.items(), self.game_table,
                                       [("zz_OOTRR-CUSTOM", {"Obj_Rando_BrokenRock_A_01": mod_members})], rows.get)

    def test_a_copied_actor_param_sized_near_the_game_entry_is_short(self):
        data = self.ap(11)
        grown = len(data) - len(self.ap(9))
        got = self.shorts({self.RANDO_AP: data}, {self.RANDO_AP: 6728})
        self.assertEqual([(s.actor, s.path, s.entry) for s in got],
                         [("zz_OOTRR-CUSTOM: Obj_Rando_BrokenRock_A_01", self.RANDO_AP, 6728)])
        self.assertEqual(got[0].need, 6728 + 2 * grown + size_guard.MARGIN)
        self.assertIn("copied", got[0].rule)

    def test_an_entry_with_the_room_is_left_alone(self):
        data = self.ap(11)
        self.assertEqual(self.shorts({self.RANDO_AP: data}, {self.RANDO_AP: 6728 + 2 * len(data) + 8192}), [])

    def test_a_member_with_no_entry_is_left_to_the_game(self):
        self.assertEqual(self.shorts({self.RANDO_AP: self.ap(11)}, {}), [])

    def test_a_game_file_made_longer_is_grown(self):
        got = self.shorts({self.ELINK: doc(60)}, {})
        self.assertEqual([s.path for s in got], [self.ELINK])
        self.assertEqual(got[0].need, 5160 + 2 * (len(doc(60)) - len(doc(20))) + size_guard.MARGIN)
        # (the same bytes, or fewer, as the game's: its own entry holds)
        self.assertEqual(self.shorts({self.ELINK: doc(20), self.WALL_AP: doc(100)}, {}), [])

    def test_no_member_with_an_entry_reads_no_game_pack(self):
        def never():
            raise AssertionError("game packs read")
            yield
        self.assertEqual(size_guard.other_shorts(never(), self.game_table, [("m", {"A": {"x/y.bgyml": b"1"}})],
                                                 lambda p: 0), [])


def _old_other_shorts(game_packs, game_table, mod_packs, entry_of):
    """other_shorts as it was before fix-size-tables-memory-0144 (every member's bytes held): the reference."""
    kind, parent_of, MARGIN = size_guard.kind, size_guard.parent_of, size_guard.MARGIN
    cands = []
    for mod, packs in mod_packs:
        for actor in sorted(packs):
            for path, data in sorted(packs[actor].items()):
                entry = entry_of(path)
                if entry:
                    cands.append((mod, actor, path, data, entry))
    if not cands:
        return []
    paths = {c[2] for c in cands}
    kinds = {kind(c[2]) for c in cands}
    parents = {}
    for _, _, path, data, _ in cands:
        if path not in parents:
            parents[path] = parent_of(path, data)
    parent_kinds = {kind(p) for p, par in parents.items() if par}
    lengths, game, best = {}, size_guard.GameSizes(), {}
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
    for mod, actor, path, data, entry in cands:
        if path in lengths:
            game_entry = game_table.get(path)
            if not game_entry or len(data) <= lengths[path]:
                continue
            grown = len(data) - lengths[path]
            need = game_entry + 2 * grown + MARGIN
            rule = f"grown by {grown} bytes over the game's {lengths[path]} on its entry {game_entry}"
        else:
            need, rule = game.need(path, data)
            par = parents.get(path)
            copied = best.get((kind(path), par)) if par else None
            if copied:
                n = copied[0] + 2 * max(0, len(data) - copied[1]) + MARGIN
                if n > need:
                    need, rule = n, f"copied: the game's largest entry with $parent {par} ({copied[2]}, {copied[0]})"
        if entry < need:
            out.append(size_guard.Short(f"{mod}: {actor}", path, entry, need, rule))
    return out


class OtherShortsStreamTest(unittest.TestCase):
    """fix-size-tables-memory-0144 (row 1236, MemoryError): other mods' actor packs are read one at a time and only a
    small record of each member with an entry is kept; the result is the one the old all-in-memory read gave."""

    O = OtherShortsTest

    def fixture(self):
        o = self.O
        ap = o.ap(o, 9)
        game_packs = {"Obj_BrokenRock_A_01": {o.GAME_AP: ap, o.WALL_AP: doc(300), o.ELINK: doc(20)},
                      "WallCrack": {o.WALL_AP: doc(280), "Sound/W.bnk": b"s" * 50}}
        game_table = Table({o.GAME_AP: 6728, o.WALL_AP: 9592, o.ELINK: 5160, "Sound/W.bnk": 5200})
        other_parent = byml.dumps({"$parent": "Work/Actor/Other.engine__actor__ActorParam.gyml"})
        mods = [
            ("zz_A", {"Obj_Rando_B": {o.RANDO_AP: o.ap(o, 11), o.ELINK: doc(60), "Sound/W.bnk": b"t" * 90},
                      "Obj_Rando_A": {"Actor/New.engine__actor__ActorParam.bgyml": o.ap(o, 14), "x/none.bin": b"z"}}),
            ("zz_B", {"Obj-Rando": {o.RANDO_AP: other_parent, o.ELINK: doc(20)},
                      "Obj": {"Sound/W.bnk": b"s" * 50}}),
        ]
        rows = dict(game_table.rows)
        rows.update({o.RANDO_AP: 6728, "Actor/New.engine__actor__ActorParam.bgyml": 7000, o.ELINK: 5160})
        return game_packs, game_table, mods, rows.get

    def test_the_result_is_the_old_one(self):
        game_packs, game_table, mods, entry_of = self.fixture()
        want = _old_other_shorts(game_packs.items(), game_table, mods, entry_of)
        self.assertTrue(want)
        self.assertEqual(size_guard.other_shorts(game_packs.items(), game_table, mods, entry_of), want)
        # (lazy: packs in the order a folder lists its files, not sorted; the same shorts in the same order)
        lazy = ((m, iter(sorted(packs.items(), reverse=True))) for m, packs in mods)
        self.assertEqual(size_guard.other_shorts(iter(game_packs.items()), game_table, lazy, entry_of), want)

    def test_many_large_packs_keep_memory_bounded(self):
        import tracemalloc
        size, count = 1 << 20, 40   # (40 MB of members in all; one pack is 1 MB)
        o = self.O
        game_packs = [("Obj_BrokenRock_A_01", {o.ELINK: doc(20)})]
        game_table = Table({o.ELINK: 5160})

        def packs(mod):
            for i in range(count):
                yield f"Obj_{i:03}", {o.ELINK: doc(60), f"Model/{mod}_{i}.bfres": bytes(size)}

        def entry_of(path):
            return 5160 if path == o.ELINK else (size + 10 if path.endswith(".bfres") else 0)

        tracemalloc.start()
        try:
            got = size_guard.other_shorts(game_packs, game_table, ((m, packs(m)) for m in ("zz_A", "zz_B")), entry_of)
            _, peak = tracemalloc.get_traced_memory()
        finally:
            tracemalloc.stop()
        self.assertEqual(len(got), 2 * count)   # (the grown ELink of every pack)
        self.assertLess(peak, 4 * size)


class _Plain:
    @staticmethod
    def decompress(data):
        return data


if __name__ == "__main__":
    unittest.main()
