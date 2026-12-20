"""The per-kind form sound sheet (design-form-sound phase 2): which sound keys each enemy form's body emitted in its
player's game, and which its copy emitted in the other games, from the game logs' phase-1 count lines:

    coop: form sound: our CoopForm_<kind> body emitted '<key>' (N)
    coop: form sound: P<n>'s Enemy_<kind> copy emitted '<key>' (N)
    coop: form sound: our Link muted (N emits answered this form)

A key's line is printed at its first emit and every 200th, so a key seen once was emitted at least once; N is a floor of
the count. The same log copied into two folders is read once (its form sound lines compared). For each kind and key:

  both        the body and a copy emitted it: the copy is heard as the body is
  body only   the body emitted it, no copy did: the copy did not run that action whole (or no one watched it run):
              a row for form move r3 / attack-3, never fixed by a started sound
  copy only   a copy emitted it, the body never did (a reaction only a copy plays, as a hit by its watcher)
  no copy     the kind has no copy line in these logs: nothing to compare

Run by a developer over the owner's logs:

    python tools/form_sound_kinds.py --logs <dir or file>... [--md <out.md>]
"""
import argparse
import hashlib
import os
import re
import sys

EMIT = re.compile(r"coop: form sound: (?:our (\S+) body|P(\d+)'s (\S+) copy) emitted '(.*)' \((\d+)\)")
MUTED = re.compile(r"coop: form sound: our Link muted \((\d+) emits answered this form\)")
PREFIXES = ("CoopForm_", "Enemy_")


def kind_of(label):
    for p in PREFIXES:
        if label.startswith(p):
            return label[len(p):]
    return label


class Sheet:
    def __init__(self):
        self.keys = {}  # (kind, key) -> {"body": [logs, most], "copy": [logs, most]}
        self.copies = set()  # kinds with any copy line
        self.logs = 0
        self.muted = []  # N of each 'our Link muted' line

    def add(self, lines):
        """One log's lines. Returns False when it held no form sound line."""
        seen = {}
        muted = []
        for line in lines:
            m = EMIT.search(line)
            if m:
                body, _, copy, key, n = m.groups()
                side = "body" if body else "copy"
                k = (kind_of(body or copy), key or "?", side)
                seen[k] = max(seen.get(k, 0), int(n))
                continue
            m = MUTED.search(line)
            if m:
                muted.append(int(m.group(1)))
        if not seen and not muted:
            return False
        self.logs += 1
        self.muted += muted
        for (kind, key, side), n in seen.items():
            if side == "copy":
                self.copies.add(kind)
            slot = self.keys.setdefault((kind, key), {"body": [0, 0], "copy": [0, 0]})[side]
            slot[0] += 1
            slot[1] = max(slot[1], n)
        return True

    def verdict(self, kind, key):
        s = self.keys[(kind, key)]
        if s["body"][0] and s["copy"][0]:
            return "both"
        if s["copy"][0]:
            return "copy only"
        return "body only" if kind in self.copies else "no copy"


def read_logs(paths, sheet=None):
    sheet = sheet or Sheet()
    done = set()
    for root in paths:
        files = [root] if os.path.isfile(root) else sorted(
            os.path.join(d, f) for d, _, fs in os.walk(root) for f in fs if f.endswith((".txt", ".log")))
        for path in files:
            try:
                with open(path, encoding="utf-8", errors="replace") as f:
                    text = f.read()
            except OSError:
                continue
            if "coop: form sound: " not in text:
                continue
            lines = [ln[ln.index("coop: form sound: "):] for ln in text.splitlines() if "coop: form sound: " in ln]
            digest = hashlib.sha1("\n".join(lines).encode()).hexdigest()
            if digest in done:
                continue
            done.add(digest)
            sheet.add(lines)
    return sheet


ORDER = ("body only", "copy only", "both", "no copy")


def markdown(sheet):
    kinds = sorted({k for k, _ in sheet.keys})
    head = (f"{sheet.logs} logs, {len(kinds)} kinds, {len(sheet.keys)} kind x key rows: " + ", ".join(
        f"{v} {n}" for v in ORDER if (n := sum(1 for k in sheet.keys if sheet.verdict(*k) == v))))
    out = [head, ""]
    if sheet.muted:
        out += [f"Our Link muted while formed: {len(sheet.muted)} forms, {sum(sheet.muted)} emits answered "
                f"(most in one form {max(sheet.muted)}).", ""]
    out += ["| kind | key | body (logs, most N) | copy (logs, most N) | verdict |", "|---|---|---|---|---|"]
    for kind in kinds:
        rows = sorted((k for k in sheet.keys if k[0] == kind), key=lambda k: (ORDER.index(sheet.verdict(*k)), k[1]))
        for k in rows:
            s = sheet.keys[k]
            cell = lambda x: f"{x[0]}, {x[1]}" if x[0] else "-"
            out.append(f"| {kind} | {k[1]} | {cell(s['body'])} | {cell(s['copy'])} | {sheet.verdict(*k)} |")
    return out


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    p.add_argument("--logs", nargs="+", required=True)
    p.add_argument("--md", help="write the sheet here (else stdout)")
    a = p.parse_args(argv)
    lines = markdown(read_logs(a.logs))
    text = "\n".join(lines) + "\n"
    if a.md:
        with open(a.md, "w", encoding="utf-8") as f:
            f.write(text)
        print(lines[0])
    else:
        sys.stdout.write(text)
    return 0


if __name__ == "__main__":
    sys.exit(main())
