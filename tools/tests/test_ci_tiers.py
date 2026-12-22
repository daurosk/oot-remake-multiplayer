"""DEV TIERS (build.yml header, build-full.yml; design-ci-queue-seconds-0141 3.2): the job list of each tier.

No YAML module in CI's install: the job-level 'if', matrix and concurrency expressions are read line by line and
evaluated with a small GitHub expression evaluator (&&, ||, !, ==, !=, startsWith, fromJSON, format).
"""
import itertools
import json
import os
import re
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
WF = os.path.join(ROOT, ".github", "workflows")
LONG_LEGS = {"linux (gcc)", "linux (asan)", "linux (tsan)", "python-tools (ubuntu-latest, 3.10)",
             "python-tools (windows-latest, 3.10)", "python-tools (windows-latest, 3.12)",
             "longshot-crates"}

TOKEN = re.compile(r"\s*(?:('(?:[^']|'')*')|(&&|\|\||==|!=|!|\(|\)|,)|([A-Za-z_][A-Za-z0-9_.\-]*))")


def tokens(s):
    out, i = [], 0
    s = s.strip()
    while i < len(s):
        m = TOKEN.match(s, i)
        if not m or m.end() == i:
            raise ValueError("cannot read %r at %d" % (s, i))
        i = m.end()
        if m.group(1) is not None:
            out.append(("str", m.group(1)[1:-1].replace("''", "'")))
        elif m.group(2):
            out.append(("op", m.group(2)))
        elif m.group(3):
            out.append(("id", m.group(3)))
    return out


def loose_eq(a, b):
    a = "" if a is None else a
    b = "" if b is None else b
    if isinstance(a, str) and isinstance(b, str):
        return a.casefold() == b.casefold()
    return a == b


def evaluate(expr, ctx):
    t = tokens(expr)
    pos = [0]

    def peek():
        return t[pos[0]] if pos[0] < len(t) else (None, None)

    def take(kind=None, val=None):
        k, v = peek()
        if (kind and k != kind) or (val and v != val):
            raise ValueError("expected %s %s in %r, got %s %s" % (kind, val, expr, k, v))
        pos[0] += 1
        return v

    def p_or():
        v = p_and()
        while peek() == ("op", "||"):
            take()
            r = p_and()
            v = v if v else r
        return v

    def p_and():
        v = p_not()
        while peek() == ("op", "&&"):
            take()
            r = p_not()
            v = r if v else v
        return v

    def p_not():
        if peek() == ("op", "!"):
            take()
            return not p_not()
        v = p_prim()
        if peek() in (("op", "=="), ("op", "!=")):
            op = take()
            r = p_prim()
            return loose_eq(v, r) if op == "==" else not loose_eq(v, r)
        return v

    def p_prim():
        k, v = peek()
        if k == "str":
            take()
            return v
        if (k, v) == ("op", "("):
            take()
            r = p_or()
            take("op", ")")
            return r
        name = take("id")
        if name in ("true", "false", "null"):
            return {"true": True, "false": False, "null": None}[name]
        if peek() == ("op", "("):
            take()
            args = []
            while peek() != ("op", ")"):
                args.append(p_or())
                if peek() == ("op", ","):
                    take()
            take("op", ")")
            if name == "fromJSON":
                return json.loads(args[0])
            if name == "startsWith":
                return str(args[0] or "").casefold().startswith(str(args[1] or "").casefold())
            if name == "format":
                return re.sub(r"\{(\d+)\}", lambda m: str(args[1 + int(m.group(1))]), args[0])
            if name == "cancelled":
                return False
            raise ValueError("function %s" % name)
        cur = ctx
        for part in name.split("."):
            cur = cur.get(part) if isinstance(cur, dict) else None
        return cur

    v = p_or()
    if pos[0] != len(t):
        raise ValueError("left over in %r" % expr)
    return v


def unwrap(s):
    s = s.strip()
    return s[3:-2].strip() if s.startswith("${{") and s.endswith("}}") else s


def read(name):
    with open(os.path.join(WF, name), encoding="utf-8") as fh:
        return fh.read()


def jobs(text):
    body = text.split("\njobs:\n", 1)[1]
    out = {}
    for m in re.finditer(r"^  ([A-Za-z0-9_-]+):\n(.*?)(?=^  [A-Za-z0-9_-]+:\n|\Z)", body, re.M | re.S):
        block = m.group(2)
        cond = re.search(r"^    if: (.*)$", block, re.M)
        matrix = dict(re.findall(r"^        (os|python|job|exclude): (\$\{\{ .* \}\})$", block, re.M))
        out[m.group(1)] = (cond.group(1) if cond else None, matrix)
    return out


def ctx(event, ref, inputs, workflow="Build"):
    return {"github": {"event_name": event, "ref": ref, "repository": "daurosk/oot-remake-multiplayer", "base_ref": None,
                       "event": {}, "workflow": workflow, "run_id": "4242", "sha": "abc123"},
            "inputs": inputs, "vars": {}}


class Tiers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.text = read("build.yml")
        cls.jobs = jobs(cls.text)
        cls.tier_expr = re.search(r"^      tier: (\$\{\{ .* \}\})$", cls.text, re.M).group(1)

    def legs(self, c):
        c = dict(c)
        c["needs"] = {"scope": {"result": "success",
                                "outputs": {"full": "true", "kit": "true", "longshot": "true", "same_tree": "",
                                            "objects": "true", "tier": evaluate(unwrap(self.tier_expr), c)}}}
        out = set()
        for name, (cond, matrix) in self.jobs.items():
            if name == "same-tree" or (cond is not None and not evaluate(unwrap(cond), c)):
                continue
            if name == "python-tools":
                ex = evaluate(unwrap(matrix["exclude"]), c)
                for os_, py in itertools.product(evaluate(unwrap(matrix["os"]), c), evaluate(unwrap(matrix["python"]), c)):
                    if {"os": os_, "python": py} not in ex:
                        out.add("python-tools (%s, %s)" % (os_, py))
            elif name == "linux":
                out.update("linux (%s)" % j for j in evaluate(unwrap(matrix["job"]), c))
            else:
                out.add(name)
        return out

    def test_fast_dev_push_has_no_long_leg(self):
        fast = self.legs(ctx("push", "refs/heads/dev", {}))
        self.assertEqual(fast, {"scope", "python-tools (ubuntu-latest, 3.12)", "windows", "windows-objects", "windows-kit",
                                "windows-hook", "linux (clang)", "linux-longshot", "linux-longshot-tests"})
        self.assertFalse(fast & LONG_LEGS)
        self.assertFalse([x for x in fast if re.search(r"gcc|asan|tsan|3\.10|windows-latest", x)], fast)

    def test_full_holds_exactly_the_long_legs(self):
        for event in ("push", "workflow_dispatch"):
            for ref in ("refs/heads/dev", "refs/heads/release-0141"):
                full = self.legs(ctx(event, ref, {"tier": "full", "sha": "", "full_run": False}, "Build full"))
                self.assertEqual(full - {"scope"}, LONG_LEGS, (event, ref))

    def test_fast_plus_full_is_every_leg_of_a_manual_run(self):
        fast = self.legs(ctx("push", "refs/heads/dev", {}))
        full = self.legs(ctx("push", "refs/heads/dev", {"tier": "full", "sha": "", "full_run": False}, "Build full"))
        manual = self.legs(ctx("workflow_dispatch", "refs/heads/dev", {"base": "auto", "full_run": False}))
        self.assertEqual((fast | full) - {"windows-objects"}, manual)   # (it only fills the cache: pushes only)
        self.assertEqual(len(manual), 15)        # scope + 14 build/test jobs
        # main and integrate-* pushes keep every leg (no tier)
        for ref in ("refs/heads/main", "refs/heads/integrate-0141"):
            self.assertEqual(self.legs(ctx("push", ref, {})) - {"windows-objects"}, manual, ref)

    def group(self, text, c):
        g = re.search(r"^  group: (\$\{\{ .* \}\})$", text, re.M).group(1)
        k = re.search(r"^  cancel-in-progress: (.*)$", text, re.M).group(1)
        return evaluate(unwrap(g), c), evaluate(unwrap(k), c)

    def test_groups_never_collide_or_cancel(self):
        fast = self.group(self.text, ctx("push", "refs/heads/dev", {}))
        self.assertEqual(fast, ("Build-push-refs/heads/dev-abc123", False))
        full_in = self.group(self.text, ctx("push", "refs/heads/dev", {"tier": "full"}, "Build full"))
        self.assertEqual(full_in, ("Build full-tier-full-run-4242", False))
        bf = read("build-full.yml")
        caller = self.group(bf, ctx("push", "refs/heads/dev", {}, "Build full"))
        self.assertEqual(caller, ("build-full-refs/heads/dev", False))
        manual = self.group(bf, ctx("workflow_dispatch", "refs/heads/dev", {"sha": "f00d"}, "Build full"))
        self.assertEqual(manual, ("build-full-sha-f00d", False))
        self.assertEqual(len({fast[0], full_in[0], caller[0], manual[0]}), 4)
        self.assertIn("uses: ./.github/workflows/build.yml", bf)
        self.assertIn("tier: full", bf)
        # the work-branch manual Build still cancels its own older run; main keeps every commit's run
        self.assertTrue(self.group(self.text, ctx("workflow_dispatch", "refs/heads/fix-x", {}))[1])
        self.assertFalse(self.group(self.text, ctx("push", "refs/heads/main", {}))[1])

    def test_dedup_reads_its_own_tier(self):
        self.assertIn("DEDUP_WORKFLOW: ${{ inputs.tier == 'full' && 'build-full.yml' || 'build.yml' }}", self.text)
        self.assertIn('--workflow "$DEDUP_WORKFLOW"', self.text)


if __name__ == "__main__":
    unittest.main()
