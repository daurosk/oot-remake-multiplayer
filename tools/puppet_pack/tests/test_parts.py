"""Tests for the pack's parts and their store (parts.py, design-pack-parts-0144 phase 1). Synthetic data only.

    python tools/puppet_pack/tests/test_parts.py
"""
import ast
import contextlib
import io
import json
import os
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from puppet_pack import build, byml, hud, parts, sarc  # noqa: E402

try:
    import zstandard
except ImportError:  # pragma: no cover
    zstandard = None


def _insert_in(path, func, line):
    """Puts a line as the first statement of a top-level function of a file (a real code change)."""
    with open(path, encoding="utf-8") as f:
        text = f.read()
    node = next(n for n in ast.parse(text).body if isinstance(n, ast.FunctionDef) and n.name == func)
    first = node.body[0]
    lines = text.splitlines(keepends=True)
    lines.insert(first.lineno - 1, " " * first.col_offset + line + "\n")
    with open(path, "w", encoding="utf-8") as f:
        f.write("".join(lines))


class CodeKeyTest(unittest.TestCase):
    """A part's code key follows the names its make can reach: an edit elsewhere leaves it."""

    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="parts_key_")
        for n in os.listdir(parts.FOLDER):
            if n.endswith(".py"):
                shutil.copyfile(os.path.join(parts.FOLDER, n), os.path.join(self.dir, n))
        self.addCleanup(shutil.rmtree, self.dir, True)

    def keys(self):
        return {p.name: parts.code_key(p, self.dir) for p in parts.PARTS}

    def path(self, name):
        return os.path.join(self.dir, name)

    def test_same_code_same_keys(self):
        self.assertEqual(self.keys(), self.keys())
        self.assertEqual(self.keys(), {p.name: parts.code_key(p) for p in parts.PARTS})   # the copy is the package

    def test_comments_and_blank_lines_do_not_count(self):
        before = self.keys()
        with open(self.path("hud.py"), "a", encoding="utf-8") as f:
            f.write("\n\n# a comment\n\n")
        _insert_in(self.path("build.py"), "write_maps", "# a comment in the part's own function")
        self.assertEqual(self.keys(), before)

    def test_unrelated_function_leaves_both_keys(self):
        before = self.keys()
        _insert_in(self.path("build.py"), "write_tunics", "_edited = 1")
        _insert_in(self.path("build.py"), "build_pack", "_edited = 1")
        after = self.keys()
        self.assertEqual((after["maps"], after["hud"]), (before["maps"], before["hud"]))

    def _changed(self, path, func):
        before = self.keys()
        _insert_in(self.path(path), func, "_edited = 1")
        after = self.keys()
        return {p for p in after if after[p] != before[p]}

    def test_actor_parts_follow_their_own_code(self):
        # Phase 2: each actor part's key changes with the code its make reaches, and only those.
        self.assertEqual(self._changed("build.py", "write_tunics"), {"tunics"})
        self.assertEqual(self._changed("build.py", "write_blade_items"), {"look"})
        self.assertEqual(self._changed("build.py", "write_link_projects"), {"characters"})
        self.assertEqual(self._changed("build.py", "build_pack"), {"puppets"})
        self.assertEqual(self._changed("native_copy.py", "add_native_copies"), {"native"})
        self.assertEqual(self._changed("build.py", "write_form_names"), {"actors-small"})
        # The game's pieces they share (_setup_pieces): the three parts that take them.
        self.assertEqual(self._changed("build.py", "_setup_pieces"), {"puppets", "native", "actors-small"})
        # The HUD's code reaches no actor part.
        self.assertEqual(self._changed("hud.py", "compose_hearts"), {"hud"})

    def test_hud_edit_changes_hud_only(self):
        before = self.keys()
        _insert_in(self.path("hud.py"), "compose_hearts", "_edited = 1")
        after = self.keys()
        self.assertNotEqual(after["hud"], before["hud"])
        self.assertEqual(after["maps"], before["maps"])

    def test_maps_edit_changes_maps_only(self):
        before = self.keys()
        _insert_in(self.path("dungeon_rooms.py"), "write_table", "_edited = 1")
        after = self.keys()
        self.assertNotEqual(after["maps"], before["maps"])
        self.assertEqual(after["hud"], before["hud"])

    def test_constant_reached_through_a_function(self):
        before = self.keys()
        with open(self.path("hud.py"), encoding="utf-8") as f:
            text = f.read()
        with open(self.path("hud.py"), "w", encoding="utf-8") as f:
            f.write(text.replace('EMPTY_ALPHA = 0.85', 'EMPTY_ALPHA = 0.8'))
        self.assertNotEqual(self.keys()["hud"], before["hud"])

    def test_codec_counts_whole(self):
        before = self.keys()
        with open(self.path("zs.py"), "a", encoding="utf-8") as f:
            f.write("\n\ndef _never_called():\n    return 1\n")
        after = self.keys()
        self.assertNotEqual(after["hud"], before["hud"])     # both read through zs
        self.assertNotEqual(after["maps"], before["maps"])

    def test_name_by_string_counts_every_reached_file(self):
        _insert_in(self.path("build.py"), "write_maps", "_g = globals()")
        before = self.keys()
        _insert_in(self.path("build.py"), "write_tunics", "_edited = 1")
        self.assertNotEqual(self.keys()["maps"], before["maps"])

    def test_hud_folder_name_is_in_the_hud_key(self):
        before = self.keys()
        with open(self.path("hud.py"), encoding="utf-8") as f:
            text = f.read()
        self.assertIn('HUD_DIR = "', text)
        with open(self.path("hud.py"), "w", encoding="utf-8") as f:
            f.write(text.replace('HUD_DIR = "', 'HUD_DIR = "x', 1))
        self.assertNotEqual(self.keys()["hud"], before["hud"])

    def test_import_inside_a_function_is_followed(self):
        with open(self.path("helper_x.py"), "w", encoding="utf-8") as f:
            f.write("def helped():\n    return 1\n")
        _insert_in(self.path("build.py"), "write_maps", "from . import helper_x as _hx; _hx.helped()")
        _insert_in(self.path("hud.py"), "compose_hearts", "from .helper_x import helped; helped()")
        before = self.keys()
        with open(self.path("helper_x.py"), "w", encoding="utf-8") as f:
            f.write("def helped():\n    return 2\n")
        after = self.keys()
        self.assertNotEqual(after["maps"], before["maps"])
        self.assertNotEqual(after["hud"], before["hud"])

    def test_part_key_takes_game_flags_and_reads(self):
        k = parts.part_key("hud", "g1", {"lang": "USen"})
        self.assertEqual(k, parts.part_key("hud", "g1", {"lang": "USen"}))
        self.assertNotEqual(k, parts.part_key("hud", "g2", {"lang": "USen"}))
        self.assertNotEqual(k, parts.part_key("hud", "g1", {"lang": "EUfr"}))
        self.assertNotEqual(k, parts.part_key("hud", "g1", {"lang": "USen"}, reads=("x",)))


class GameKeyTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="parts_game_")
        self.addCleanup(shutil.rmtree, self.dir, True)

    def test_folder(self):
        os.makedirs(os.path.join(self.dir, "a"))
        with open(os.path.join(self.dir, "a", "f.bin"), "wb") as f:
            f.write(b"1")
        k = parts.game_key(self.dir)
        self.assertEqual(k, parts.game_key(self.dir))
        with open(os.path.join(self.dir, "a", "f.bin"), "wb") as f:
            f.write(b"22")
        self.assertNotEqual(parts.game_key(self.dir), k)

    def test_nup(self):
        from puppet_pack import dumpcheck, nup
        tid = int(dumpcheck.TITLE_ID, 16)
        game = os.path.join(self.dir, "game.nup")
        nup.write_nup(game, [(tid | 0x800, 0x20000, nup.KIND_UPDATE, {"a/f.bin": (b"1", nup.CODEC_RAW)})])
        k = parts.game_key(game)
        self.assertEqual(k, parts.game_key(game))
        nup.write_nup(game, [(tid | 0x800, 0x20000, nup.KIND_UPDATE, {"a/f.bin": (b"2", nup.CODEC_RAW)})])
        self.assertNotEqual(parts.game_key(game), k)


class StoreTest(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="parts_store_")
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.store = parts.Store(os.path.join(self.dir, "store"), log=lambda *_: None)
        self.made = 0

    def make(self, text=b"hello"):
        def make(out, say):
            self.made += 1
            p = os.path.join(out, "coop_hud", "a.bin")
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p, "wb") as f:
                f.write(text)
            say(f"wrote {p}")
            return {"n": 1}
        return make

    def run_part(self, part="hud", game="g", mod=None, make=None, lines=None):
        mod = mod or os.path.join(self.dir, "mod")
        os.makedirs(mod, exist_ok=True)
        return parts.run(part, make or self.make(), mod, store=self.store, game=game,
                         log=(lines.append if lines is not None else (lambda *_: None)))

    def test_second_run_reuses(self):
        self.assertEqual(self.run_part(), {"n": 1})
        lines = []
        self.assertEqual(self.run_part(mod=os.path.join(self.dir, "mod2"), lines=lines), {"n": 1})
        self.assertEqual(self.made, 1)
        self.assertTrue(any(line.startswith("part hud: reused") for line in lines))
        # The replayed line names the pack's folder, not the temp folder it was made in.
        self.assertIn(os.path.join(self.dir, "mod2", "coop_hud", "a.bin"), lines[0])
        with open(os.path.join(self.dir, "mod2", "coop_hud", "a.bin"), "rb") as f:
            self.assertEqual(f.read(), b"hello")

    def test_link_part_links_and_copy_part_copies(self):
        self.run_part("hud")
        self.assertEqual(os.stat(os.path.join(self.dir, "mod", "coop_hud", "a.bin")).st_nlink, 2)
        self.run_part("maps", mod=os.path.join(self.dir, "mod2"))
        self.assertEqual(os.stat(os.path.join(self.dir, "mod2", "coop_hud", "a.bin")).st_nlink, 1)

    def test_copy_part_write_leaves_store(self):
        self.run_part("maps")
        with open(os.path.join(self.dir, "mod", "coop_hud", "a.bin"), "wb") as f:
            f.write(b"HELLO")
        self.run_part("maps", mod=os.path.join(self.dir, "mod2"))
        self.assertEqual(self.made, 1)
        with open(os.path.join(self.dir, "mod2", "coop_hud", "a.bin"), "rb") as f:
            self.assertEqual(f.read(), b"hello")

    def test_damaged_entry_is_made_again(self):
        self.run_part()
        key = parts.part_key("hud", "g")
        p = os.path.join(self.store._dir("hud", key), parts.FILES, "coop_hud", "a.bin")
        with open(p, "wb") as f:
            f.write(b"cut")
        self.assertEqual(parts.plan(self.store, {"hud": key}), {"hud": "make"})
        self.run_part(mod=os.path.join(self.dir, "mod2"))
        self.assertEqual(self.made, 2)
        self.assertEqual(parts.plan(self.store, {"hud": key}), {"hud": "reuse"})

    def test_keeps_two_newest(self):
        for g in ("g1", "g2", "g3"):
            self.run_part(game=g)
        left = [n for n in os.listdir(os.path.join(self.store.root, "hud"))]
        self.assertEqual(len(left), parts.KEEP)
        keys = {g: parts.part_key("hud", g) for g in ("g1", "g2", "g3")}
        self.assertEqual([parts.plan(self.store, {"hud": keys[g]})["hud"] for g in ("g1", "g2", "g3")],
                         ["make", "reuse", "reuse"])

    def test_not_finished_is_placed_not_kept(self):
        def half(out, say):
            with open(os.path.join(out, "half.txt"), "wb") as f:
                f.write(b"x")
            return None
        self.assertIsNone(self.run_part(make=half))
        self.assertTrue(os.path.isfile(os.path.join(self.dir, "mod", "half.txt")))
        self.assertEqual(os.listdir(os.path.join(self.store.root, "hud")), [])

    def test_failure_keeps_nothing(self):
        def boom(out, say):
            with open(os.path.join(out, "x"), "wb") as f:
                f.write(b"x")
            raise ValueError("boom")
        with self.assertRaises(ValueError):
            self.run_part(make=boom)
        self.assertEqual(os.listdir(os.path.join(self.store.root, "hud")), [])

    def test_no_store_writes_into_the_pack(self):
        mod = os.path.join(self.dir, "plain")
        os.makedirs(mod)
        self.assertEqual(parts.run("hud", self.make(), mod), {"n": 1})
        self.assertTrue(os.path.isfile(os.path.join(mod, "coop_hud", "a.bin")))
        self.assertFalse(os.path.exists(self.store.root))


def _files(root):
    out = {}
    for d, _dirs, names in os.walk(root):
        for n in names:
            p = os.path.join(d, n)
            with open(p, "rb") as f:
                out[os.path.relpath(p, root).replace(os.sep, "/")] = f.read()
    return out


@unittest.skipIf(zstandard is None, "zstandard is not installed")
class PartsBuildTest(unittest.TestCase):
    """The whole tool on the made-up romfs of test_puppet_pack.FullBuildTest, with the HUD's files of test_hud: a make
    with a store gives the same pack as one without, and a second make reuses both parts."""

    def setUp(self):
        import test_hud
        import test_puppet_pack
        test_puppet_pack.FullBuildTest.setUp(self)
        self.addCleanup(shutil.rmtree, self.dir, True)
        for font in hud.FONTS.values():
            self.write(f"{hud.FONT_DIR}/{font}.Nin_Ounce_NVN2.bfotf.zs", test_hud.obfuscate_font(b"OTTO" + font.encode()))
        full = test_hud.swizzle(b"".join(test_hud.bc4(255, 255, [0] * 16) for _ in range(4)), 16, 2, 0)
        tex = [(n, 0x1D01, 8, 8, 0, full, (2, 2, 2, 2)) for n in hud.TEXTURES]
        self.write("UI/Layout2Archive/Common.Product.100.Nin_Ounce_NVN2.bntx.zs", test_hud.make_bntx(tex))
        self.write("Mals/USen.Product.110.sarc.zs", sarc.write({hud.LOCATIONS: test_hud.make_msbt({"FieldA": "Field A"})}))

    def write(self, rel, data):
        p = os.path.join(self.romfs, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)

    def make(self, name, *more):
        out = io.StringIO()
        mod = os.path.join(self.dir, name)
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = build.main(["--romfs", self.romfs, "--mod-dir", mod, "--any-version", *more])
        self.assertEqual(code, 0, out.getvalue()[-3000:])
        return mod, out.getvalue()

    def test_store_make_equals_plain_make_and_second_reuses(self):
        store = os.path.join(self.dir, "store")
        plain, _ = self.make("plain")
        first, said1 = self.make("first", "--parts-store", store)
        second, said2 = self.make("second", "--parts-store", store)
        self.assertIn("part maps: made", said1)
        self.assertIn("part hud: made", said1)
        self.assertIn("part maps: reused", said2)
        self.assertIn("part hud: reused", said2)
        self.assertNotIn("part maps: made", said2)
        self.assertIn("coop_rooms.txt:", said2)       # the part's own lines, said again
        files = _files(plain)
        self.assertIn("coop_hud/hud.json", files)     # the HUD really was made
        self.assertIn("coop_maps.txt", files)
        self.assertEqual(_files(first), files)
        self.assertEqual(_files(second), files)
        m = json.loads(files["coop_puppet.json"])
        self.assertIn("rooms", m)
        self.assertEqual(list(m)[-1], "tool_sha256")   # the manifest's order as before
        self.assertEqual(os.stat(os.path.join(second, "coop_hud", "hud.json")).st_nlink, 3)   # store + 2 packs
        self.assertEqual(os.stat(os.path.join(second, "coop_maps.txt")).st_nlink, 1)          # a copy part
        # The HUD's language is in the hud part's key only.
        _, said3 = self.make("third", "--parts-store", store, "--hud-lang", "EUen")
        self.assertIn("part maps: reused", said3)
        self.assertNotIn("part hud: reused", said3)


ACTOR_PARTS = ("tunics", "look", "characters", "puppets", "native", "actors-small")


class ActorPartsTest(unittest.TestCase):
    """Phase 2 proof on a made-up romfs with every actor piece (test_puppet_pack's PvP, lift, carry, perception and
    guard packs) and a Character Select mod beside the pack: a pack made from kept parts is the pack made from scratch."""

    ARGS = ("--puppet-pvp=auto", "--puppet-liftable", "auto", "--puppet-carry", "--puppet-body=auto", "--enemy-forms",
            "--tunics", "green,red,blue", "--look-copies", "2", "--blade-copies", "1")

    def setUp(self):
        import test_puppet_pack as tpp
        tpp.FullBuildTest.setUp(self)
        self.addCleanup(shutil.rmtree, self.dir, True)
        zsdic = sarc.read(zstandard.ZstdDecompressor().decompressobj().decompress(self.dicts_raw))
        z = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(zsdic["pack.zsdic"]))
        for v in ("Child", "Adult"):
            self.write(f"Pack/Actor/Player_{v}.pack.zs", z.compress(sarc.write(tpp.with_pvp(tpp.fake_player_pack(v), v))))
        tpp.FullBuildTest.add_perception_and_guards(self)
        self.write(f"Pack/Actor/{build.ATTENTION_SOURCE}.pack.zs", z.compress(sarc.write(tpp.fake_attention_pack())))
        self.write(f"Pack/Actor/{build.LIFTABLE_SOURCE}.pack.zs", z.compress(sarc.write(tpp.fake_ruto_pack())))
        zd = zstandard.ZstdCompressor(dict_data=zstandard.ZstdCompressionDict(zsdic[build.CARRY_AS_DICT]))
        self.write(f"AS/Player_{build.asb_carry.CARRY_VARIANTS[0]}.root.asb.zs", zd.compress(tpp.fake_asb()))
        self.write(build.asb_carry.RUTO_MODEL + ".zs", zstandard.ZstdCompressor().compress(tpp.fake_fres()))
        # The Player's death table (test_native_copy): the native part writes its copy and sizes it.
        cell = {"$type": "game__death__DeathReasonProceduresCell", "ColumnKey": "Data",
                "DeathProcedure": byml.UInt(1645062411), "RowKey": "LifeDepleted"}
        self.write(build.native_copy.PLAYER_DEATH_TABLE, byml.dumps({"CellList": {"LifeDepleted___Data": cell}}))
        # The Character Select mod beside the packs (test_build_characters): one character with an adult model.
        self.mods = os.path.join(self.dir, "mods")
        self.cs = os.path.join(self.mods, "OoT Character Select")
        self.put(os.path.join(self.cs, "romfs", "Model", "Player_Adult_C005.Player_Adult.bfres.zs"), b"made up")
        doc = {"format": 1, "mod": "OoT Character Select",
               "actor_heaps": {v: {"InstanceHeapSize": 0x7000000, "PreActorRenderInfoHeapSize": 0x60000}
                               for v in build.VARIANTS},
               "characters": [{"number": 0, "name": "Link"}, {"number": 7, "name": "Made Up", "file": 5}]}
        self.put(os.path.join(self.cs, build.CHARACTERS_FILE), json.dumps(doc).encode())
        self.store = os.path.join(self.dir, "store")
        self.n = 0

    write = PartsBuildTest.write

    @staticmethod
    def put(path, data):
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)

    def make(self, *more, store=True):
        self.n += 1
        mod = os.path.join(self.mods, f"pack{self.n}")
        out = io.StringIO()
        args = ["--romfs", self.romfs, "--mod-dir", mod, "--any-version", "--no-hud", *self.ARGS, *more]
        if store:
            args += ["--parts-store", self.store]
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = build.main(args)
        self.assertEqual(code, 0, out.getvalue()[-3000:])
        return mod, out.getvalue()

    def said(self, text):
        return {p: ("reused" if f"part {p}: reused" in text else "made" if f"part {p}: made" in text else None)
                for p in ACTOR_PARTS}

    def assertSamePack(self, a, b, why=""):
        fa, fb = _files(a), _files(b)
        self.assertEqual(sorted(fa), sorted(fb), why)
        for r in fa:
            self.assertEqual(fa[r], fb[r], f"{why}: {r}")

    def test_parts_equal_whole(self):
        plain, said = self.make(store=False)
        self.assertNotIn("part ", said)
        m = json.loads(_files(plain)["coop_puppet.json"])
        # The actor parts made something here (the made-up romfs has no gear items, enemies or shot sources: the look
        # part has only its blocks, native its death table, actors-small your own Link's lift).
        self.assertTrue(m["tunics"] and m["characters"] and m["actors"] and m.get("liftable") and m.get("pvp")
                        and m.get("player_liftable"))
        self.assertIn("romfs/" + build.native_copy.NATIVE_DEATH_TABLE, _files(plain))
        self.assertTrue(any(a["character"] == 5 for a in m["actors"]))
        self.assertTrue(any("carry_of" in a for a in m["actors"]))
        first, said1 = self.make()
        self.assertEqual(set(self.said(said1).values()), {"made"})
        self.assertSamePack(first, plain, "first make with a store")
        second, said2 = self.make()
        self.assertEqual(set(self.said(said2).values()), {"reused"})
        self.assertSamePack(second, plain, "every part reused")
        # Each part dropped from the store in turn: made again alone, the others reused, the same pack.
        for p in ACTOR_PARTS:
            shutil.rmtree(os.path.join(self.store, p))
            again, text = self.make()
            self.assertEqual(self.said(text), {q: "made" if q == p else "reused" for q in ACTOR_PARTS}, p)
            self.assertSamePack(again, plain, f"{p} made again")

    def test_changed_inputs_equal_from_scratch(self):
        # Each change: only the parts whose key holds it are made again, and the pack is the one made from scratch.
        self.make()
        cases = [
            (("--look-copies", "1"), {"look", "puppets"}),     # (puppets reads the look part's key)
            (("--no-seed-trail",), {"actors-small"}),
            (("--no-cloth",), {"puppets", "native"}),
        ]
        for more, want in cases:
            scratch, _ = self.make(*more, store=False)
            parts_made, text = self.make(*more)
            self.assertEqual({p for p, s in self.said(text).items() if s == "made"}, want, more)
            self.assertSamePack(parts_made, scratch, " ".join(more))
        # The Character Select mod's files (its own key): the parts that read them.
        self.put(os.path.join(self.cs, "romfs", "Model", "Player_Adult_C005.Player_Adult.bfres.zs"), b"made up, 2")
        scratch, _ = self.make(store=False)
        parts_made, text = self.make()
        self.assertEqual({p for p, s in self.said(text).items() if s == "made"}, {"puppets", "native"})
        self.assertSamePack(parts_made, scratch, "the mod's model file changed")
        # Each game file changed (a folder romfs: every file's size and time is the game key): all made again.
        for rel in ("Pack/Actor/Player_Child.pack.zs", f"Pack/Actor/{build.LIFTABLE_SOURCE}.pack.zs",
                    "Tex/Angin_Tile_A_Alb.bntx.zs"):
            p = os.path.join(self.romfs, *rel.split("/"))
            with open(p, "rb") as f:
                data = f.read()
            self.put(p, data)
            st = os.stat(p)
            os.utime(p, ns=(st.st_atime_ns, st.st_mtime_ns + 10_000_000_000))
            scratch, _ = self.make(store=False)
            parts_made, text = self.make()
            self.assertEqual(set(self.said(text).values()), {"made"}, rel)
            self.assertSamePack(parts_made, scratch, rel)

    def test_kept_part_on_another_size_table_is_made_again(self):
        # A part whose kept copy read a size-table entry that another part sizes otherwise now is made again
        # (Recorder.replay), never placed with a stale size.
        self.make()
        rec = None
        for d in os.listdir(os.path.join(self.store, "native")):
            with open(os.path.join(self.store, "native", d, parts.RECORD), encoding="utf-8") as f:
                rec = json.load(f)
            entry = rec["state"]["table"][0]
            entry[1], entry[2] = 12345, 12345          # (what it read then: not what the table holds)
            with open(os.path.join(self.store, "native", d, parts.RECORD), "w", encoding="utf-8") as f:
                json.dump(rec, f)
        self.assertIsNotNone(rec)
        scratch, _ = self.make(store=False)
        again, text = self.make()
        self.assertIn("part native: the kept copy read size-table entries that are other now; made again", text)
        self.assertEqual(self.said(text)["native"], "made")
        self.assertSamePack(again, scratch, "native made again")

    def test_copy_class(self):
        # Every pack file the start writes onto in place (Set-KitSelfTunic / self_tunic.put, merge_tables) is a copy,
        # never a hard link into the store: putting your colour in leaves the store's bytes as they were.
        from puppet_pack import self_tunic
        self.make()
        mod, _ = self.make()
        m = json.loads(_files(mod)["coop_puppet.json"])
        targets = parts.put_in_place(m)
        self.assertTrue(any(t.startswith("romfs/Tex/") for t in targets))
        store_before = _files(self.store)
        linked = 0
        for r in _files(mod):
            nlink = os.stat(os.path.join(mod, *r.split("/"))).st_nlink
            if r in targets or r.startswith(parts.MERGED_IN_PLACE):
                self.assertEqual(nlink, 1, r)
            linked += nlink > 1
        self.assertGreater(linked, 50)    # the rest are links (the make's point)
        for colour in ("red", "blue", "green"):
            self.assertTrue(self_tunic.put(mod, colour, painted=False), colour)
        self.assertEqual(_files(self.store), store_before)


if __name__ == "__main__":
    unittest.main()
