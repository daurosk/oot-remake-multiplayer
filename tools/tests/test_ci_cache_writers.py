"""Actions cache writers (tooling-ci-windows-sccache-miss-0152).

The repo's Actions cache holds 10 GB. A cache saved on a work branch or a pull request is scoped to that ref, so no other
run can read it; on 2026-12-21 such sccache entries (one per object file, 3.4 GB) helped fill the cache to
10.7 GB. Rules proven here, by reading the workflow files as text (no YAML module in this job):
- every job with SCCACHE_GHA_ENABLED sets SCCACHE_GHA_RW_MODE to READ_WRITE only on main, dev and integrate-*, else
  READ_ONLY (cache-warm.yml, which runs on main only, is the one refresher and may write);
- every sccache-action step pins one and the same sccache version (the version is part of the cache key: an unpinned one
  went from v0.21.0 to v0.22.0 on 2026-12-19 and every object missed);
- every actions/cache/save step in build.yml and msvc-hook.yml runs only on main, dev or integrate-*;
- the Longshot tools cache is a restore (with a fallback key) + a gated save, never the combined actions/cache.
"""
import os
import re
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WF = os.path.join(ROOT, ".github", "workflows")
WRITER_REFS = ("github.ref == 'refs/heads/main'", "github.ref == 'refs/heads/dev'",
               "startsWith(github.ref, 'refs/heads/integrate-')")


def lines(name):
    with open(os.path.join(WF, name), encoding="utf-8") as f:
        return f.read().split("\n")


def steps(ls):
    """(first line index, text) of each '- name:' / '- uses:' step block."""
    starts = [i for i, l in enumerate(ls) if re.match(r"^\s+- (name|uses|id|if|run):", l)]
    out = []
    for n, s in enumerate(starts):
        end = starts[n + 1] if n + 1 < len(starts) else len(ls)
        out.append((s, "\n".join(ls[s:end])))
    return out


class SccacheWriters(unittest.TestCase):
    def test_rw_mode_only_on_integration_refs(self):
        found = 0
        for name in sorted(os.listdir(WF)):
            if not name.endswith(".yml") or name == "cache-warm.yml":
                continue
            ls = lines(name)
            for i, l in enumerate(ls):
                if not re.match(r'^\s+SCCACHE_GHA_ENABLED:\s*"?true"?\s*$', l):
                    continue
                found += 1
                env = [x for x in ls[i + 1:i + 12] if "SCCACHE_GHA_RW_MODE:" in x]
                self.assertEqual(len(env), 1, f"{name}:{i + 1}: SCCACHE_GHA_ENABLED without SCCACHE_GHA_RW_MODE")
                mode = env[0]
                for ref in WRITER_REFS:
                    self.assertIn(ref, mode, f"{name}:{i + 1}")
                self.assertRegex(mode, r"&& 'READ_WRITE' \|\| 'READ_ONLY' }}", f"{name}:{i + 1}: default must be READ_ONLY")
                self.assertNotIn("refs/pull", mode)
        self.assertGreaterEqual(found, 2, "build.yml windows and msvc-hook.yml msvc-module use sccache")


class SccacheVersion(unittest.TestCase):
    def test_one_pinned_version(self):
        found = []
        for name in sorted(os.listdir(WF)):
            if not name.endswith(".yml"):
                continue
            for at, text in steps(lines(name)):
                if "/sccache-action@" not in text:
                    continue
                m = re.search(r'^\s+version: "(v\d+\.\d+\.\d+)"\s*$', text, re.M)
                self.assertIsNotNone(m, f"{name}:{at + 1}: sccache-action without a pinned version")
                found.append(m.group(1))
        self.assertGreaterEqual(len(found), 4)
        self.assertEqual(len(set(found)), 1, found)


class CacheSaves(unittest.TestCase):
    def test_saves_gated_to_integration_refs(self):
        for name in ("build.yml", "msvc-hook.yml"):
            for at, text in steps(lines(name)):
                if "actions/cache/save@" not in text:
                    continue
                cond = re.search(r"^\s+if: (.*)$", text, re.M)
                self.assertIsNotNone(cond, f"{name}:{at + 1}: cache save without an if")
                for ref in WRITER_REFS:
                    self.assertIn(ref, cond.group(1), f"{name}:{at + 1}: cache save not limited to main/dev/integrate-*")

    def test_longshot_tools_restore_and_gated_save(self):
        text = "\n".join(lines("build.yml"))
        blocks = [t for _, t in steps(lines("build.yml")) if "path: .longshot-dl" in t]
        self.assertEqual(len(blocks), 2, "one restore + one save of .longshot-dl")
        self.assertIn("actions/cache/restore@", blocks[0])
        self.assertIn("restore-keys:", blocks[0])
        self.assertIn("actions/cache/save@", blocks[1])
        self.assertNotRegex(text, r"uses: actions/cache@\S+.*\n\s+with:\n\s+path: \.longshot-dl")
        # the fallback key restores older tools: the script drops them before the save, or each bump would grow the cache
        with open(os.path.join(ROOT, "tools", "hookshot", "longshot_tools.ps1"), encoding="utf-8") as f:
            script = f.read()
        self.assertRegex(script, r"(?s)GITHUB_ACTIONS -eq 'true'.*\$keep -notcontains.*Remove-Item")


if __name__ == "__main__":
    unittest.main()
