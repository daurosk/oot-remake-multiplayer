"""Every co-op function the host C of our Longshot 4 patches calls must be declared or defined by the patches' own text.

On Longshot 3 the hook texts were C strings spliced into a lifted guest function, whose only include was a64.h; a name the
text did not declare (rd32/wr32, file-static helpers of other files, 2026-12-05) compiled with -Wno-everything and only the
game's link failed, long after CI. On Longshot 4 the handlers are ordinary host C (host/coop_bridge.c and the like), built
by the Squadala builder and checked by tools/hookshot/host_compile_check_v4.py on a patched tree; this test is the cheap
text form of the same rule, run on the patches alone (no tree, no compiler): a call of a co-op name (hos_coop_*, coop_*)
in a patch's added host C is declared, defined or #defined by that patch or an earlier one (the series applies in order).
Comments and string literals are not code.

    python tools/hookshot/tests/test_lift_hook_names.py
"""
import os
import re
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES_V4 = os.path.join(REPO, "hookshot", "patches-v4")

CALL = re.compile(r"(?<![\w.>])((?:hos_coop|coop)_\w+)\s*\(")
# a declaration or definition: type words (any macros of the export or the calling convention among them) before the name,
# at the start of a (stripped) line; or a function pointer variable `T (*name)(...)` / `static typedef_fn name;`
DECL = re.compile(r"^\s*(?:__declspec\([^)]*\)\s*)?(?:[A-Za-z_]\w*[\s\*]+)+\**((?:hos_coop|coop)_\w+)\s*\(")
DECL_VAR = re.compile(r"^\s*(?:[A-Za-z_]\w*[\s\*]+)+\**((?:hos_coop|coop)_\w+)\s*[;=,]")
DECL_PTR = re.compile(r"\(\s*\*\s*((?:hos_coop|coop)_\w+)\s*\)\s*\(")
DEFINE = re.compile(r"^\s*#\s*define\s+((?:hos_coop|coop)_\w+)")
NOT_A_TYPE = ("return", "else", "case", "goto", "sizeof", "if", "while", "for")


def strip_c(text):
    """The code of a C text: comments, string and char literals blanked (their line breaks kept)."""
    text = re.sub(r"/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m.group(0)), text, flags=re.S)
    text = re.sub(r"//[^\n]*", "", text)
    text = re.sub(r'"(?:[^"\\\n]|\\.)*"', '""', text)
    return re.sub(r"'(?:[^'\\\n]|\\.)*'", "''", text)


def added_host_c(patch):
    """The lines a patch adds to host/*.c and host/*.h, as one text (a hunk's lines kept in order)."""
    out, on = [], False
    for line in patch.split("\n"):
        if line.startswith("diff --git "):
            path = line.rsplit(" b/", 1)[-1]
            on = path.startswith("host/") and path.endswith((".c", ".h"))
            continue
        if on and line.startswith("+") and not line.startswith("+++"):
            out.append(line[1:])
    return "\n".join(out) + "\n"


def declared_names(code):
    names = set()
    for line in code.split("\n"):
        m = DEFINE.match(line)
        if m:
            names.add(m.group(1))
            continue
        names.update(DECL_PTR.findall(line))
        m = DECL_VAR.match(line)
        if m and line.split()[0] not in NOT_A_TYPE:
            names.add(m.group(1))
        m = DECL.match(line)
        if m and line.split()[0] not in NOT_A_TYPE:
            names.add(m.group(1))
    return names


def unknown_calls(patch, known):
    """Co-op names the patch's added host C calls that neither it nor the earlier ones (known) declare: {name: count}."""
    code = strip_c(added_host_c(patch))
    known = known | declared_names(code)
    bad = {}
    for name in CALL.findall(code):
        if name not in known:
            bad[name] = bad.get(name, 0) + 1
    return bad


def series():
    out = []
    for n in sorted(os.listdir(PATCHES_V4)):
        if n.endswith(".patch"):
            with open(os.path.join(PATCHES_V4, n), encoding="utf-8") as f:
                out.append((n, f.read()))
    return out


class LiftHookNamesTest(unittest.TestCase):
    def test_every_patch_calls_only_co_op_names_the_series_declares(self):
        known, bad = set(), {}
        patches = series()
        self.assertTrue(patches)
        for n, text in patches:
            u = unknown_calls(text, known)
            if u:
                bad[n] = u
            known |= declared_names(strip_c(added_host_c(text)))
        self.assertEqual(bad, {}, "host C calls a co-op name no patch declares (the builder's compile would stop on it)")

    def test_the_handlers_are_seen(self):
        # the scan finds the host C at all: 0005's native_load calls hos_coop_native_copy, which the same patch declares
        text = dict(series())["0005-coop-v4-native-guard.patch"]
        code = strip_c(added_host_c(text))
        self.assertIn("hos_coop_native_copy", CALL.findall(code))
        self.assertIn("hos_coop_native_copy", declared_names(code))

    def test_an_undeclared_helper_is_caught(self):
        # the shape that broke the kit's link on v3 (2026-12-05): a helper another file keeps static, called here
        p = ("diff --git a/host/coop_bridge.c b/host/coop_bridge.c\n"
             "+++ b/host/coop_bridge.c\n"
             "+int hos_coop_site_x(Ctx *c) {\n"
             "+    int32_t life = (int32_t)coop_rd32(c->x[29] + 28ULL);\n"
             "+    return life;\n"
             "+}\n")
        self.assertEqual(unknown_calls(p, set()), {"coop_rd32": 1})
        self.assertEqual(unknown_calls(p, {"coop_rd32"}), {})

    def test_prose_and_strings_are_not_code(self):
        p = ("diff --git a/host/coop_bridge.c b/host/coop_bridge.c\n"
             "+++ b/host/coop_bridge.c\n"
             "+/* a comment naming hos_coop_gone(1) and coop_other(2) in words */\n"
             '+static void f(void) { hos_log("coop_msg(%d) is a word", 1); } // coop_tail(3)\n')
        self.assertEqual(unknown_calls(p, set()), {})

    def test_only_host_files_are_scanned(self):
        p = ("diff --git a/hookshot/src/coop_x.cpp b/hookshot/src/coop_x.cpp\n"
             "+++ b/hookshot/src/coop_x.cpp\n"
             "+void g() { coop_unknown(1); }\n")
        self.assertEqual(unknown_calls(p, set()), {})


if __name__ == "__main__":
    unittest.main()
