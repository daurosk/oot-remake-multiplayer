"""Do the two halves of the play-test kit match: what the tools here need of the game's module, and what that module
says it has (docs/playtest.md, "Do the halves match"). Standard library only.

    python kit_needs.py --port 5001 [--port 5002]    ask running games
    python kit_needs.py --dll hookshot_coop.dll      read a module file: no game needed
    ... --rules RULES-MCP.md                         also: are these the rules the kit was installed with

The module's list is kHas in hookshot/src/coop_playtest_core.h; `hello` gives it. A new bridge command, script line or
behaviour that a tool relies on goes in that list and, when a build without it is still in use, in NEEDS.
Exit code: 0 they match, 1 something is missing, 2 nothing could be asked.
"""
import argparse
import hashlib
import os
import re
import sys

MARK = "PLAYTEST-HAS"

# What a module may lack: its name in kHas -> (the tools that rely on it, what an older build does instead). Every row
# is newer than the list itself, so a module with no list has none of them and all that is older.
NEEDS = {
    "cmd:to_title": (("to_title",), "it refuses the command"),
    "menu:window": (("menu window",), "it refuses the line"),
    "act:bossvar": (("act bossvar", "both bossvar"), "it does not know the line"),
    "flag-refuses": (("flag",), "it answers ok also for a flag it cannot write: read the flag back with flag_read"),
    "warp-event": (("warp", "arrive", "setup", "preset"),
                   "a warp into a place that opens on an event times out though Link is there: look with get_state"),
    "solo-world": (("get_world", "look"), "there is no actor list before the game hosts or joins"),
    "chat-note": (("wait",), "its log has no line for a chat message that arrived"),
}
REFUSED = ("cmd:to_title", "menu:window", "act:bossvar")   # without it the tool cannot work: not even tried
NOTED = {"flag": "flag-refuses", "warp": "warp-event"}      # it works, but its answer needs a word of care


def words(text):
    """The abilities in the module's list."""
    got = str(text).split()
    return frozenset(got[1:] if got[:1] == [MARK] else got)


def of_client(client):
    """What the game's module says it has; None: a module older than the list."""
    has = client.hello().get("has")
    return None if has is None else words(has)


def of_dll(path):
    """The same from the module file."""
    with open(path, "rb") as f:
        m = re.search(MARK.encode() + rb"( [a-z0-9_:-]+)+", f.read())
    return words(m.group().decode()) if m else None


def missing(has):
    return [n for n in NEEDS if has is None or n not in has]


def script_needs(script):
    """The rows a test script's lines rely on."""
    out = []
    for line in re.split(r"[;\n]", str(script)):
        w = line.split("#")[0].lower().split()
        for name in (("act:" + w[0],) if w else ()) + (("menu:" + w[1],) if w[:1] == ["menu"] and len(w) == 2 else ()):
            if name in NEEDS and name not in out:
                out.append(name)
    return out


def call_needs(tool, args):
    """The rows without which this call cannot work."""
    if tool == "to_title":
        return ["cmd:to_title"]
    if tool == "menu":
        return script_needs("menu %s" % args.get("page"))
    return []


def refuse_older(client, names, what):
    """Raises when the game's module lacks one of these: the game is asked only when there is something to ask."""
    lacks = [n for n in names if n in missing(of_client(client))] if names else []
    if lacks:
        raise ValueError("%s needs a newer build: this game's module has no %s. Nothing was sent; a new tool kit does not "
                         "help, the game itself must be built again" % (what, ", ".join(lacks)))


def note_older(client, tool):
    """A word of care for the reply of a tool that works differently on this older module, or None."""
    name = NOTED.get(tool)
    if name and name in missing(of_client(client)):
        return "this game's module is older than the tool: " + NEEDS[name][1]
    return None


def rules_line(rules, kit_dir):
    """(ok, text): are the rules in `rules` the ones this kit was installed with (RULES.sha256 beside its VERSION)."""
    try:
        with open(os.path.join(kit_dir, "RULES.sha256"), encoding="utf-8") as f:
            want = f.read().split()[0]
    except (OSError, IndexError):
        return False, "rules: NOT KNOWN: this kit has no RULES.sha256 (written when it is installed)"
    try:
        have = rules_sum(rules)
    except OSError as e:
        return False, "rules: MISSING: %s" % e.strerror
    return (True, "rules: the kit's own") if have == want else (False, "rules: DIFFERENT from the ones this kit came with")


def rules_sum(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read().replace(b"\r\n", b"\n")).hexdigest()


def report(name, has):
    """(ok, lines) for one module."""
    lacks = missing(has)
    if not lacks:
        return True, ["%s: MATCH: the module has all the tools need" % name]
    out = ["%s: NO MATCH: the module is older than the tools%s" % (name, "" if has is not None else " (it has no list)")]
    for n in lacks:
        tools, instead = NEEDS[n]
        out.append("  %-13s %-28s %s; %s" % (n, ", ".join(tools), "DO NOT USE" if n in REFUSED else "with care", instead))
    return False, out


def main(argv=None):
    ap = argparse.ArgumentParser(description="Do the tools and the game's module match?")
    ap.add_argument("--port", type=int, action="append", default=[])
    ap.add_argument("--dll", action="append", default=[])
    ap.add_argument("--rules")
    a = ap.parse_args(argv)
    if not a.port and not a.dll:
        ap.error("give --port or --dll")
    code = 0
    for kind, what in [("port", p) for p in a.port] + [("dll", p) for p in a.dll]:
        name = "game on port %s" % what if kind == "port" else os.path.basename(what)
        try:
            if kind == "dll":
                has = of_dll(what)
            else:
                import playtest_client as pc
                client = pc.Client(what, hold=False)
                try:
                    has = of_client(client)
                finally:
                    client.close()
        except (OSError, ValueError) as e:
            print("%s: NOT ASKED: %s" % (name, e))
            code = 2
            continue
        ok, lines = report(name, has)
        print("\n".join(lines))
        code = code or (0 if ok else 1)
    if a.rules:
        ok, line = rules_line(a.rules, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))
        print(line)
        code = code or (0 if ok else 1)
    return code


if __name__ == "__main__":
    sys.exit(main())
