"""Every log family our code writes has a crash-privacy decision (fix-crash-privacy-filter, 2026-12-10).

A crash report a player saves or posts copies the run's last log lines; co-op's lines (players' names, chat, the server's
address, invite codes, passwords) must stay out. The filter is hookshot/src/hos_coop_crash.h (patch 0027, v3 and the
Linux build) and patch-v4 0025's coop.rs (v4): after every leading "[...]" tag and level word, a family (the words
before the first ':') holding the word "coop" is private. The module also puts "coop: " before every line it writes
(lichii/hook/coop_log_quiet.h CoopFamily, through CoopRuntime::Log).

This test reads every log call's first string literal in lichii/hook and hookshot/src (the module) and every hos_log
call added by hookshot/patches and hookshot/patches-v4 (the host), takes its family, and fails on a family missing from
FAMILIES below: "decide: private or not". The table is reports/fix-crash-privacy-filter.md's.
"""
import glob
import os
import re
import unittest

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))

# family -> (private in a crash report, why). Module families are all private: CoopFamily makes each a "coop: " line.
MODULE = "module line: CoopFamily writes it as a coop: line"
MODULE_FAMILIES = {
    "coop": (True, "names, chat, the server's address, the invite code, the password: co-op's own"),
    "": (True, MODULE + " (a line built elsewhere, written as \"{}\")"),
    "fairy": (True, MODULE + " (the fairy's mod hook lines)"),
    "fairy coop": (True, "the fairy director's lines; " + MODULE),
    "restart": (True, MODULE + " (the Squadala window's restart)"),
    '- Applying "coop ai hold"': (True, MODULE + " (exefs loader, Lichii only)"),
    '- Applying "coop counters"': (True, MODULE + " (exefs loader, Lichii only)"),
    '- Applying "coop puppet"': (True, MODULE + " (exefs loader, Lichii only)"),
    '- Skipping "coop ai hold"': (True, MODULE + " (exefs loader, Lichii only)"),
    '- Skipping "coop counters"': (True, MODULE + " (exefs loader, Lichii only)"),
    '- Skipping "coop puppet"': (True, MODULE + " (exefs loader, Lichii only)"),
    '- Applying "coop horse guard"': (True, MODULE + " (exefs loader, Lichii only)"),
    '- Skipping "coop horse guard"': (True, MODULE + " (exefs loader, Lichii only)"),
}
HOST_FAMILIES = {
    "coop": (True, "the bridge's and the host menu's lines: server, names"),
    "coop voice": (True, "who talks"),
    "coop camera": (True, "a co-op family (no private text today; the safe side)"),
    "%s": (True, "bridge_log: the module's own line, already a coop: line"),
    "cache": (False, "shader cache paths (Longshot's redaction masks the user's folder)"),
    "cheats": (False, "memory addresses of Link's component slot"),
    "display": (False, "HOS_COOP_WINDOW_RECT numbers"),
    "fs": (False, "save and game file paths (Longshot's redaction masks the user's folder)"),
    "hid": (False, "controller numbers and product names (the crash report needs them)"),
    "log": (False, "the log's own quiet mode"),
    "menu": (False, "HUD refresh and mouse tab numbers"),
    "mods": (False, "mod folder names and the merge's result (Longshot's redaction masks the user's folder)"),
    "nvn": (False, "renderer guard counts and addresses"),
    "oe": (False, "output_res values"),
    "restart": (False, "the kit's start file path (Longshot's redaction masks the user's folder)"),
    "skip title": (False, "which title button was chosen"),
    "CRASH": (False, "Longshot's crash lines: thread name, module+offset (patches-v4 0067: the abort/terminate line)"),
    "crash test": (False, "HOS_CRASH_TEST's own words (patches-v4 0067: abort() now)"),
}

LEVELS = ("debug: ", "warning: ", "error: ", "critical: ")
FAMILY_MAX = 32


def skip_tag(s):
    if not s.startswith("["):
        return s
    end = s.find("]")
    return s if end < 0 else s[end + 1:].lstrip(" ")


def private(line):
    """hos_coop_crash_private / coop::private, the same rule in Python."""
    p = line
    while True:
        q = skip_tag(p)
        if q == p:
            break
        p = q
    more = True
    while more:
        more = False
        for w in LEVELS:
            if p.startswith(w):
                p, more = p[len(w):], True
                break
    n = 0
    while n < FAMILY_MAX and n < len(p) and p[n] not in ":\n":
        n += 1
    if n >= len(p) or p[n] != ":":
        return False
    fam = p[:n]
    return re.search(r"(?<![A-Za-z0-9_])[cC][oO][oO][pP](?![A-Za-z0-9_])", fam) is not None


def coop_family(line):
    """lichii/hook/coop_log_quiet.h CoopFamily in Python."""
    at, more = 0, True
    while more:
        more = False
        for w in LEVELS:
            if line.startswith(w, at):
                at, more = at + len(w), True
                break
    text = line[at:]
    return line if text.startswith("coop:") or text.startswith("coop voice:") else line[:at] + "coop: " + text


MODULE_CALL = re.compile(r'\b(?:LOG_(?:DEBUG|INFO|WARNING|ERROR|CRITICAL)\(\s*[\w:]+\s*,|CoopRuntime::Log\(\s*(?:std::string\()?)'
                         r'\s*"((?:[^"\\]|\\.)*)"')
HOST_CALL = re.compile(r'\bhos_log(?:_at)?\(\s*(?:HOS_LOG_\w+\s*,\s*)?"((?:[^"\\]|\\.)*)"')


def family(literal):
    return re.match(r"([^:{]*)", literal.replace('\\"', '"')).group(1).strip()


def module_literals():
    out = []
    for root in ("lichii/hook", "hookshot/src"):
        for dp, _, files in os.walk(os.path.join(REPO, root)):
            for f in files:
                if f.endswith((".cpp", ".h", ".hpp", ".inc")):
                    path = os.path.join(dp, f)
                    with open(path, encoding="utf-8", errors="replace") as fh:
                        text = fh.read()
                    out += [(os.path.relpath(path, REPO), m.group(1)) for m in MODULE_CALL.finditer(text)]
    return out


def host_literals():
    out = []
    for path in glob.glob(os.path.join(REPO, "hookshot", "patches", "*.patch")) + \
            glob.glob(os.path.join(REPO, "hookshot", "patches-v4", "*.patch")):
        with open(path, encoding="utf-8", errors="replace") as fh:
            for line in fh:
                if line.startswith("+"):
                    out += [(os.path.relpath(path, REPO), m.group(1)) for m in HOST_CALL.finditer(line)]
    return out


def read(rel):
    with open(os.path.join(REPO, rel), encoding="utf-8") as fh:
        return fh.read()


class Families(unittest.TestCase):
    def test_every_module_family_is_decided(self):
        lits = module_literals()
        self.assertGreater(len(lits), 1000)
        for where, lit in lits:
            fam = family(lit)
            self.assertIn(fam, MODULE_FAMILIES, f"{where}: new log family {fam!r} ({lit[:60]!r}): decide: private or not "
                                                 "(tools/tests/test_log_families.py MODULE_FAMILIES)")

    def test_every_host_family_is_decided(self):
        lits = host_literals()
        self.assertGreater(len(lits), 100)
        for where, lit in lits:
            fam = family(lit)
            self.assertIn(fam, HOST_FAMILIES, f"{where}: new log family {fam!r} ({lit[:60]!r}): decide: private or not "
                                               "(tools/tests/test_log_families.py HOST_FAMILIES)")

    def test_every_module_line_is_private_in_a_crash_report(self):
        for where, lit in module_literals():
            sample = lit.replace('\\"', '"').replace("{}", "Saria")
            for level in ("", "debug: ", "warning: "):
                line = coop_family(level + sample)
                for tags in ("", "[hos Main] ", "[longshot pre-crash] [hos Main] [held] "):
                    self.assertTrue(private(tags + line), f"{where}: {tags + line!r}")
        for fam, (priv, _) in MODULE_FAMILIES.items():
            self.assertTrue(priv, fam)

    def test_each_host_decision_is_what_the_filter_does(self):
        for fam, (priv, why) in HOST_FAMILIES.items():
            if fam == "%s":
                continue   # (the module's line itself: covered above)
            for tags in ("", "[hos Main] [warn] ", "[longshot pre-crash] [hos Main] [held] "):
                self.assertEqual(private(f"{tags}{fam}: x"), priv, f"{fam}: {why}")


class SameRule(unittest.TestCase):
    """The C header, its copy in patch 0027, coop.rs and this file's port agree on the constants."""

    def test_constants(self):
        c = read("hookshot/src/hos_coop_crash.h")
        rs = read("hookshot/patches-v4/0025-coop-v4-crash-report.patch")
        self.assertIn("#define HOS_COOP_CRASH_FAMILY_MAX %d " % FAMILY_MAX, c)
        self.assertIn("+pub const FAMILY_MAX: usize = %d;" % FAMILY_MAX, rs)
        self.assertIn('{"debug: ", "warning: ", "error: ", "critical: "}', c)
        self.assertIn('+const LEVELS: [&str; 4] = ["debug: ", "warning: ", "error: ", "critical: "];', rs)
        self.assertIn('kLevelWords[] = {"debug: ", "warning: ", "error: ", "critical: "}', read("lichii/hook/coop_log_quiet.h"))

    def test_the_module_writes_through_coop_family(self):
        hs = read("hookshot/src/coop_hookshot.cpp")
        self.assertIn("const std::string out = CoopLogQuiet::Out(line, ", hs)
        self.assertNotIn("static CoopLogQuiet::SummaryGate gate;", hs)   # (the leaked Gate() instead)
        self.assertIn("g_api->log(CoopLogQuiet::CoopFamily(line).c_str());", read("hookshot/src/coop_event_run_module.cpp"))
        # No other writer hands the bridge a line directly.
        for root in ("hookshot/src", "lichii/hook"):
            for path in glob.glob(os.path.join(REPO, root, "*.cpp")) + glob.glob(os.path.join(REPO, root, "*.h")):
                with open(path, encoding="utf-8", errors="replace") as fh:
                    for n, line in enumerate(fh, 1):
                        if re.search(r"\bapi->log\(", line):
                            self.assertTrue("CoopLogQuiet::" in line or "marked" in line or "out.c_str()" in line,
                                            f"{os.path.relpath(path, REPO)}:{n}: a log line not through CoopFamily")

    def test_the_port(self):
        self.assertTrue(private("[longshot pre-crash] [hos T] [held] [debug] debug: coop: Saria joined"))
        self.assertTrue(private("[hos T] fairy coop: P2"))
        self.assertTrue(private("[a] [b] [c] [d] Coop Lobby: x"))
        self.assertFalse(private("[hos T] cooperative: x"))
        self.assertFalse(private("[hos T] [error] coopx: x"))
        self.assertFalse(private("[hos T] vk: coop: x"))
        self.assertFalse(private("[hos T] info: coop: x"))
        self.assertFalse(private("[hos main] thread coop                     lr 0x0 sp 0x0 x0 0x0; frames"))
        self.assertFalse(private("[hos main] CRASH: exception 0xc0000005 at hookshot_coop.dll+0x1"))
        self.assertEqual(coop_family("debug: fairy coop: x"), "debug: coop: fairy coop: x")
        self.assertEqual(coop_family("warning: coop: x"), "warning: coop: x")


if __name__ == "__main__":
    unittest.main()
