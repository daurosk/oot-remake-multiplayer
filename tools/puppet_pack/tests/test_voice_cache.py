"""Tests for the Character Select voice cache (voice_cache.py, row 490, reports/design-voice-cache.md). Made-up files
only: no game, no numpy. The whole pack build with the cache: test_puppet_pack.py (build_character_voices_cached).

    python tools/puppet_pack/tests/test_voice_cache.py
"""
import ast
import json
import os
import shutil
import sys
import tempfile
import time
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))

from puppet_pack import voice_cache as vc, voices  # noqa: E402

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
NAMES = {0: "Link", 7: "Saria"}
SRC, DICT, COMP = "s" * 64, "d" * 64, "pack.zsdic:16"
LINK = f"{voices.RESOURCE}/Player_Child.bars"
CLIP = f"{voices.STREAM}/Vo_PlChild_Wait_01.bwav"
LISTS = {"Child": {7: "CoopVoice_Child_Custom_Saria.bars"}, "Adult": {7: "CoopVoice_Adult_Custom_Saria.bars"}}


class Plain:
    """Dictionaries that store the archives as they are."""

    @staticmethod
    def decompress(raw):
        return raw


class Cache(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)
        self.romfs = os.path.join(self.dir, "romfs")
        self.put_game(LINK + ".zs", b"link's archive")
        self.cache = os.path.join(self.dir, "voice-cache")
        self.said = []

    def put_game(self, rel, data):
        p = os.path.join(self.romfs, *rel.split("/"))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "wb") as f:
            f.write(data)

    def files(self):
        return voices.RomfsFiles(self.romfs, Plain())

    def make(self, names=NAMES, sources=SRC, dict_sha=DICT, compress=COMP, pack="pack1"):
        """A voice make as build.py does it: the inputs read through a Recording, the files written into a pack,
        then stored. -> (pack romfs, the written files {rel: bytes})."""
        rec = vc.Recording(self.files())
        rec.bars(LINK)        # read: bytes
        rec.stream(CLIP)      # read: the game has none (null)
        out = os.path.join(self.dir, pack, "romfs")
        files = {f"{voices.RESOURCE}/CoopVoice_{a}_Custom_Saria.bars.zs": f"{a} archive {names}".encode() for a in LISTS}
        files[f"{voices.STREAM}/V0aPlChild_Wait_01.bwav"] = b"a stream file"
        written = []
        for rel, data in files.items():
            p = os.path.join(out, *rel.split("/"))
            os.makedirs(os.path.dirname(p), exist_ok=True)
            with open(p + ".tmp", "wb") as f:   # (as build.py write(): a new file, never in place)
                f.write(data)
            os.replace(p + ".tmp", p)
            written.append((rel, p, len(data) + 100 if rel.endswith(".bars.zs") else None))
        self.assertTrue(vc.store(self.cache, names, sources, dict_sha, compress, rec.inputs, LISTS, written, 12.5,
                                 self.said.append), self.said)
        return out, files

    def look(self, names=NAMES, sources=SRC, dict_sha=DICT, compress=COMP):
        return vc.lookup(self.cache, names, sources, dict_sha, compress, self.files(), self.said.append)

    def entry_dir(self, names=NAMES):
        return os.path.join(self.cache, vc.names_key(names))

    def entries(self):
        return sorted(n for n in os.listdir(self.cache) if not n.startswith(vc.TMP))

    # 1. hit
    def test_a_kept_set_is_put_back_byte_for_byte(self):
        _, files = self.make()
        self.assertTrue(any(x.startswith("voices: kept for the next update (3 files") for x in self.said), self.said)
        doc = json.load(open(os.path.join(self.entry_dir(), vc.ENTRY), encoding="utf-8"))
        self.assertEqual(doc["inputs"], {LINK + ".zs": vc._sha(b"link's archive"), CLIP: None})
        entry, why = self.look()
        self.assertIsNone(why)
        self.assertEqual({a: {int(n): x for n, x in m.items()} for a, m in entry["lists"].items()}, LISTS)
        out = os.path.join(self.dir, "pack2", "romfs")
        bars = vc.place(entry, out)
        for rel, data in files.items():
            with open(os.path.join(out, *rel.split("/")), "rb") as f:
                self.assertEqual(f.read(), data)
        self.assertEqual(sorted(bars), sorted((r[:-3], len(d) + 100) for r, d in files.items() if r.endswith(".zs")))
        self.assertTrue(any(x.startswith("voices: kept from before, not made again (3 files; 2 game files checked")
                            for x in self.said), self.said)

    # 2. every key part alone makes a miss with its reason
    def test_each_key_part_makes_a_miss(self):
        cases = [
            (dict(sources="t" * 64), "the voice tool or its table changed"),
            (dict(compress="other.zsdic:16"), "the voice tool or its table changed"),
            (dict(dict_sha="e" * 64), "the game's dictionary changed"),
        ]
        for kw, reason in cases:
            with self.subTest(kw=kw):
                self.make()
                entry, why = self.look(**kw)
                self.assertIsNone(entry)
                self.assertEqual(why, reason)
                self.assertFalse(os.path.exists(self.entry_dir()))   # (a bad entry is removed)
        self.make()
        self.assertEqual(self.look(names={0: "Link", 7: "Ruto"}), (None, "none kept yet"))
        self.assertTrue(os.path.isdir(self.entry_dir()))   # (another character set's entry stays)

    def test_a_changed_or_new_game_file_makes_a_miss(self):
        self.make()
        self.put_game(LINK + ".zs", b"link's archive, patched")
        self.assertEqual(self.look(), (None, f"the game's sound files changed ({LINK}.zs)"))
        self.make()
        self.put_game(CLIP, b"now the game has it")   # (null -> bytes)
        self.assertEqual(self.look(), (None, f"the game's sound files changed ({CLIP})"))

    def test_the_sources_hash_covers_the_code_and_every_top_level_json(self):
        tool = os.path.join(self.dir, "tool")
        os.makedirs(tool)
        for n in vc.source_names(HERE):
            shutil.copy(os.path.join(HERE, n), tool)
        self.assertIn("voice_table.json", vc.source_names(tool))
        first = vc.sources_hash(tool)
        self.assertEqual(first, vc.sources_hash(HERE))
        for n in ("voice_table.json", "voices.py", "zs.py"):
            with self.subTest(n=n):
                p = os.path.join(tool, n)
                data = open(p, "rb").read()
                with open(p, "ab") as f:
                    f.write(b"\n")
                self.assertNotEqual(vc.sources_hash(tool), first)
                with open(p, "wb") as f:
                    f.write(data)
        with open(os.path.join(tool, "new_table.json"), "w") as f:
            f.write("{}")
        self.assertNotEqual(vc.sources_hash(tool), first)

    # 3. broken entries
    def test_broken_entries_are_a_miss_and_removed(self):
        def no_entry():
            os.remove(os.path.join(self.entry_dir(), vc.ENTRY))

        def truncated():
            p = os.path.join(self.entry_dir(), vc.ENTRY)
            data = open(p, "rb").read()
            with open(p, "wb") as f:
                f.write(data[:len(data) // 2])

        def edit(**kw):
            def go():
                p = os.path.join(self.entry_dir(), vc.ENTRY)
                doc = json.load(open(p, encoding="utf-8"))
                doc.update(kw)
                with open(p, "w", encoding="utf-8") as f:
                    json.dump(doc, f)
            return go

        stream = f"{voices.STREAM}/V0aPlChild_Wait_01.bwav"

        def kept_file():
            return os.path.join(self.entry_dir(), "files", *stream.split("/"))

        def missing():
            os.remove(kept_file())

        def other_size():
            os.remove(kept_file())   # (a hard link: a new file, never the pack's bytes)
            with open(kept_file(), "wb") as f:
                f.write(b"longer than it was")

        cases = [(no_entry, "none kept yet"), (truncated, "the kept files could not be read ("),
                 (edit(format=2), "the voice tool or its table changed"),
                 (missing, f"the kept files are not whole ({stream})"),
                 (other_size, f"the kept files are not whole ({stream})")]
        for broke, reason in cases:
            with self.subTest(reason=reason):
                self.make()
                broke()
                entry, why = self.look()
                self.assertIsNone(entry)
                self.assertTrue(why.startswith(reason), why)
                self.assertFalse(os.path.exists(self.entry_dir()))
                self.make()   # the next make keeps a whole entry again
                self.assertIsNotNone(self.look()[0])

    def test_tmp_folders_of_dead_or_old_makes_are_removed_a_running_ones_kept(self):
        self.make()
        dead = os.path.join(self.cache, f"{vc.TMP}abc-999999")
        mine = os.path.join(self.cache, f"{vc.TMP}abc-{os.getpid()}")
        old = os.path.join(self.cache, f"{vc.TMP}def-{os.getpid()}")
        junk = os.path.join(self.cache, f"{vc.TMP}x")
        for p in (dead, mine, old, junk):
            os.makedirs(p)
        hour_ago = time.time() - vc.TMP_MAX_AGE_S - 60
        os.utime(old, (hour_ago, hour_ago))
        with mock.patch.object(vc, "_pid_runs", side_effect=lambda pid: pid == os.getpid()):
            self.assertIsNotNone(self.look()[0])
        self.assertEqual([os.path.exists(p) for p in (dead, mine, old, junk)], [False, True, False, False])

    def test_pid_runs(self):
        self.assertTrue(vc._pid_runs(os.getpid()))
        self.assertFalse(vc._pid_runs(999999))

    # 4. store failing never fails the make
    def test_a_store_that_fails_logs_one_line(self):
        with open(self.cache, "w") as f:   # (the cache path is a file)
            f.write("not a folder")
        out = os.path.join(self.dir, "p", "a.bwav")
        os.makedirs(os.path.dirname(out))
        open(out, "wb").close()
        self.assertFalse(vc.store(self.cache, NAMES, SRC, DICT, COMP, {}, LISTS, [("x/a.bwav", out, None)], 1.0,
                                  self.said.append))
        lines = [x for x in self.said if x.startswith("voices: could not be kept for the next update (")]
        self.assertEqual(len(lines), 1, self.said)
        self.assertIn("the pack is fine, they are made again next time", lines[0])
        self.assertEqual(self.look(), (None, "none kept yet"))

    def test_a_lookup_that_raises_is_a_miss(self):
        self.make()
        with mock.patch.object(vc, "_clean_tmp", side_effect=PermissionError("denied")):
            entry, why = self.look()
        self.assertIsNone(entry)
        self.assertEqual(why, "the kept files could not be read (denied)")

    # 5. no hard links: copies
    def test_copies_when_links_fail(self):
        with mock.patch.object(vc.os, "link", side_effect=OSError("no links here")):
            _, files = self.make()
            entry, why = self.look()
            self.assertIsNone(why)
            out = os.path.join(self.dir, "pack2", "romfs")
            vc.place(entry, out)
        for rel, data in files.items():
            with open(os.path.join(out, *rel.split("/")), "rb") as f:
                self.assertEqual(f.read(), data)

    def test_place_failing_removes_the_entry_and_raises(self):
        self.make()
        entry, _ = self.look()
        with mock.patch.object(vc.shutil, "copyfile", side_effect=OSError("disk full")), \
                mock.patch.object(vc.os, "link", side_effect=OSError("no links")):
            with self.assertRaises(OSError):
                vc.place(entry, os.path.join(self.dir, "pack2", "romfs"))
        self.assertFalse(os.path.exists(self.entry_dir()))

    # 6. the newest two entries stay; the one just hit or stored always
    def test_the_oldest_of_three_entries_is_removed(self):
        sets = [{0: "Link", 7: n} for n in ("Saria", "Ruto", "Darunia")]
        for i, names in enumerate(sets):
            self.make(names=names)
            t = time.time() - 100 + i
            os.utime(os.path.join(self.entry_dir(names), vc.ENTRY), (t, t))
        self.assertEqual(self.entries(), sorted(vc.names_key(n) for n in sets[1:]))

    def test_the_entry_just_hit_is_never_pruned(self):
        saria, ruto = ({0: "Link", 7: n} for n in ("Saria", "Ruto"))
        self.make(names=saria)
        self.make(names=ruto)
        # two more entries newer than both (other kit runs), Saria's the oldest of four: a hit on it keeps it
        old = time.time() - 1000
        os.utime(os.path.join(self.entry_dir(saria), vc.ENTRY), (old, old))
        for k in ("0" * 20, "1" * 20):
            shutil.copytree(self.entry_dir(ruto), os.path.join(self.cache, k))
        self.assertIsNotNone(self.look(names=saria)[0])
        self.assertIn(vc.names_key(saria), self.entries())
        self.assertEqual(len(self.entries()), vc.KEEP)

    # 8. closure pin: every module the voice code imports is in the key
    def test_every_import_of_the_voice_code_is_in_sources(self):
        seen, todo = set(), ["voices.py"]
        while todo:
            n = todo.pop()
            if n in seen:
                continue
            seen.add(n)
            tree = ast.parse(open(os.path.join(HERE, n), encoding="utf-8").read())
            for node in ast.walk(tree):
                if isinstance(node, ast.ImportFrom) and node.level == 1:
                    mods = [node.module] if node.module else [a.name for a in node.names]
                    todo += [m.split(".")[0] + ".py" for m in mods]
        seen.add("zs.py")   # (the compressor of the written files: build.py recompress)
        todo = ["zs.py"]
        while todo:
            n = todo.pop()
            tree = ast.parse(open(os.path.join(HERE, n), encoding="utf-8").read())
            for node in ast.walk(tree):
                if isinstance(node, ast.ImportFrom) and node.level == 1:
                    for m in ([node.module] if node.module else [a.name for a in node.names]):
                        f = m.split(".")[0] + ".py"
                        if f not in seen:
                            seen.add(f)
                            todo.append(f)
        self.assertEqual(sorted(seen - set(vc.SOURCES)), [])

    def test_it_needs_no_numpy(self):
        tree = ast.parse(open(os.path.join(HERE, "voice_cache.py"), encoding="utf-8").read())
        names = {a.name for node in ast.walk(tree) if isinstance(node, (ast.Import, ast.ImportFrom))
                 for a in node.names}
        self.assertNotIn("numpy", names)
        self.assertNotIn("voices", names)


if __name__ == "__main__":
    unittest.main()
