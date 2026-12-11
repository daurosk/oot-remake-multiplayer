#!/usr/bin/env python3
"""Selftests of tools/dev/pytools.py and its list tools/dev/pytools.json (dev-speed-3).

The coverage test reads build.yml's python-tools job line by line (no YAML module in CI's install) and proves every
python / powershell command it runs is a step of the list, with the same OS and file conditions: the list and the
workflow name the same tests, so green locally is green in CI. Standard library only."""
import glob
import os
import re
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import pytools  # noqa: E402

BUILD_YML = os.path.join(pytools.ROOT, ".github", "workflows", "build.yml")


def python_tools_steps(text):
    """[(name, if, [command lines])] of the python-tools job."""
    lines = text.splitlines()
    start = lines.index("  python-tools:")
    end = next(k for k in range(start + 1, len(lines)) if re.match(r"^  [a-z][a-z0-9-]*:$", lines[k]))
    steps, cur, k = [], None, start
    while k < end:
        line = lines[k]
        m = re.match(r"^      - (?:name: (.*)|uses: .*|run: (.*))$", line)
        if m:
            cur = [m.group(1) or "", None, [m.group(2)] if m.group(2) else []]
            steps.append(cur)
        elif cur is not None:
            m = re.match(r"^        if: (.*)$", line)
            if m:
                cur[1] = m.group(1)
            elif line == "        run: |":
                k += 1
                while k < end and lines[k].startswith("          "):
                    cur[2].append(lines[k].strip())
                    k += 1
                continue
            else:
                m = re.match(r"^        run: (.*)$", line)
                if m:
                    cur[2].append(m.group(1))
        k += 1
    return steps


def test_commands(steps):
    """(command, os, if_exists) for every python/powershell line; pip install and shell set-up are not tests."""
    out = []
    for name, cond, runs in steps:
        os_name = {"runner.os == 'Linux'": "linux", "runner.os == 'Windows'": "windows"}.get(cond)
        m = re.match(r"^hashFiles\('([^']+)'\) != ''$", cond or "")
        for r in runs:
            r = r.split("  #", 1)[0].strip()
            if not re.match(r"^(python|powershell) ", r) or r.startswith("python -m pip install"):
                continue
            out.append((r, os_name, m.group(1) if m else None))
    return out


class Coverage(unittest.TestCase):
    def setUp(self):
        with open(BUILD_YML, encoding="utf-8") as f:
            self.cmds = test_commands(python_tools_steps(f.read()))
        self.data = pytools.load()
        self.by_run = {" ".join(s["run"]): s for s in self.data["steps"]}

    def test_reads_the_job(self):
        self.assertGreater(len(self.cmds), 100)

    def test_every_workflow_command_is_listed(self):
        missing = [c for c, _, _ in self.cmds if c not in self.by_run]
        self.assertEqual(missing, [], "build.yml python-tools runs these, tools/dev/pytools.json does not")

    def test_conditions_match(self):
        for c, os_name, if_exists in self.cmds:
            s = self.by_run.get(c)
            if s:
                self.assertEqual(s.get("os"), os_name, c)
                self.assertEqual(s.get("if_exists"), if_exists, c)

    def test_no_duplicates_and_known_areas(self):
        runs = [" ".join(s["run"]) for s in self.data["steps"]]
        self.assertEqual(len(runs), len(set(runs)))
        for s in self.data["steps"]:
            self.assertIn(s["area"], self.data["areas"], s["run"])

    def test_listed_files_exist(self):
        for s in self.data["steps"]:
            for a in s["run"]:
                if a.startswith("tools/") and "*" not in a and not s.get("if_exists"):
                    self.assertTrue(os.path.isfile(os.path.join(pytools.ROOT, a)), a)

    def test_xdist_steps_are_plain_unittest_files(self):
        for s in self.data["steps"]:
            if not s.get("xdist"):
                continue
            self.assertEqual((s["run"][0], s["run"][2:]), ("python", ["-v"]), s["run"])
            with open(os.path.join(pytools.ROOT, s["run"][1]), encoding="utf-8") as f:
                text = f.read()
            self.assertNotIn("load_tests", text, s["run"][1])
            self.assertEqual(pytools.argv_of(s)[1:4], ["-m", "pytest", s["run"][1]])

    def test_slow_step_has_its_own_timeout(self):
        # the in-game selftests need more than the default 1200 s when run beside the other steps (gate TIMEOUT 12-10)
        t = [s.get("timeout", 0) for s in self.data["steps"] if "test_ingame_*.py" in " ".join(s["run"])]
        self.assertTrue(t and min(t) >= 3000, t)

    def test_scenario_writer_and_reader_share_a_lock(self):
        locks = {s["run"][1]: s.get("lock") for s in self.data["steps"] if len(s["run"]) > 1}
        self.assertIsNotNone(locks["tools/autotest/tests/test_ocarina_notes.py"])
        self.assertEqual(locks["tools/autotest/tests/test_ocarina_notes.py"], locks["tools/autotest/tests/test_hookshot.py"])

    def test_file_is_written_the_way_dumps_writes_it(self):
        with open(pytools.LIST, encoding="utf-8") as f:
            self.assertEqual(f.read(), pytools.dumps(self.data))

    def test_ingame_area_holds_what_the_fake_selftests_read(self):
        """The in-game selftests run only for 'ingame' paths: every repository file their sources join a path to
        must be one, and a module-only diff must not pick them (they took the gate past its 3600 s limit)."""
        data = pytools.load()
        step = [s for s in data["steps"] if "tools/autotest/tests/test_ingame.py" in s["run"]]
        self.assertEqual([s["area"] for s in step], ["ingame"])
        join = re.compile(r'(?:REPO|ROOT|"\.\.",\s*"\.\.",\s*"\.\."),\s*((?:"(?:coop|lichii|hookshot|docs|server)[^"]*"'
                          r')(?:,\s*"[^"]+")*)')
        found = set()
        for pat in ("tools/autotest/*.py", "tools/autotest/ingame/**/*.py", "tools/autotest/tests/test_ingame*.py"):
            for path in glob.glob(os.path.join(pytools.ROOT, pat), recursive=True):
                with open(path, encoding="utf-8") as f:
                    for m in join.finditer(f.read()):
                        rel = "/".join(re.findall(r'"([^"]+)"', m.group(1)))
                        if os.path.isfile(os.path.join(pytools.ROOT, rel)):
                            found.add(rel)
        self.assertIn("coop/host/include/coop/host/game_items.hpp", found)
        self.assertEqual([p for p in sorted(found) if not pytools.matches(p, data["areas"]["ingame"])], [])
        module = ["hookshot/src/coop_title.cpp", "lichii/hook/coop_puppet.cpp", "docs/puppet.md"]
        self.assertNotIn(step[0], pytools.select_changed(data, data["steps"], module))

    def test_machine_slots_are_shared(self):
        with tempfile.TemporaryDirectory() as d:
            held = [pytools.machine_slot("t", 2, d) for _ in range(2)]
            path = [os.path.join(d, "pytools-t-%d.lock" % k) for k in range(2)]
            self.assertEqual([pytools.try_lock(p) for p in path], [None, None])
            held[1].close()
            with pytools.machine_slot("t", 2, d) as again:
                self.assertEqual(os.path.basename(again.name), "pytools-t-1.lock")
            held[0].close()

    def test_only_this_selftest_is_extra(self):
        listed = {c for c, _, _ in self.cmds}
        extra = [r for r in self.by_run if r not in listed]
        self.assertEqual(extra, ["python tools/dev/tests/pytools_selftest.py -v"])


class Selection(unittest.TestCase):
    DATA = {"full": ["tools/dev/**", "tools/*.py"],
            "areas": {"a": ["tools/a/**", "lichii/hook/**"], "b": ["tools/b/**"], "all": ["**"]},
            "steps": [{"area": "a", "run": ["a1"], "cost": 5}, {"area": "b", "run": ["b1"], "cost": 1},
                      {"area": "b", "run": ["b2"], "cost": 9, "os": "windows"}, {"area": "all", "run": ["c"]}]}

    def names(self, steps):
        return [s["run"][0] for s in steps]

    def test_glob(self):
        g = pytools.glob_re
        self.assertTrue(g("tools/a/**").match("tools/a/x/y.py"))
        self.assertFalse(g("tools/*.py").match("tools/a/x.py"))
        self.assertTrue(g("tools/*.py").match("tools/check_content.py"))
        self.assertTrue(g("**/x.py").match("x.py"))

    def test_changed_picks_areas(self):
        st = self.DATA["steps"]
        self.assertEqual(self.names(pytools.select_changed(self.DATA, st, ["tools/b/q.py"])), ["b1", "b2", "c"])
        self.assertEqual(self.names(pytools.select_changed(self.DATA, st, ["lichii/hook/h.cpp"])), ["a1", "c"])

    def test_changed_full_and_unknown(self):
        st = self.DATA["steps"]
        self.assertEqual(len(pytools.select_changed(self.DATA, st, ["tools/dev/pytools.json"])), 4)
        no_all = dict(self.DATA, areas={"a": ["tools/a/**"]})
        self.assertEqual(len(pytools.select_changed(no_all, [st[0]], ["somewhere/new.py"])), 1)

    def test_os_filter(self):
        self.assertEqual(self.names(pytools.for_os(self.DATA["steps"], "linux")), ["a1", "b1", "c"])

    def test_shards_cover_once_and_balance(self):
        st = [{"run": [str(k)], "cost": c} for k, c in enumerate([50, 40, 30, 20, 10, 5, 5, 1])]
        parts = [pytools.shard(st, i, 3) for i in (1, 2, 3)]
        flat = sorted(s["run"][0] for p in parts for s in p)
        self.assertEqual(flat, sorted(s["run"][0] for s in st))
        loads = [sum(s["cost"] for s in p) for p in parts]
        self.assertLessEqual(max(loads) - min(loads), 50)
        self.assertEqual(parts, [pytools.shard(st, i, 3) for i in (1, 2, 3)])
        with self.assertRaises(ValueError):
            pytools.shard(st, 4, 3)

    def test_real_list_shards_cover(self):
        st = pytools.load()["steps"]
        got = sorted(" ".join(s["run"]) for i in (1, 2, 3, 4) for s in pytools.shard(st, i, 4))
        self.assertEqual(got, sorted(" ".join(s["run"]) for s in st))


if __name__ == "__main__":
    unittest.main()
