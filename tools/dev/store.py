"""The local store (row bs-8, design-build-seconds-0144 3.7): work done once per distinct input, kept on this PC.

Kind 'builders': the Squadala builder files of one patch train (squadala-builders.json, the files it names, run.txt),
the same folder layout fetch-builders.ps1 writes and coord tools/builders.ps1 Get-Builders reads.
    <root>/builders/<key>/<version>/   key = this train's inputs at a commit (store.py key), version = the list's

The key is made from git objects (no file reads): SHA-256 over '<path> <object id>' of the builder's inputs, the same
paths as the squadala-builder workflow's 'train' (bs-6) and builders.ps1 Test-BuildersCommit. Same key = same inputs.

    python tools/dev/store.py key  --repo WT --rev SHA
    python tools/dev/store.py put  builders --dir DIR --repo WT [--rev SHA]     (rev: default run.txt head=)
    python tools/dev/store.py get  builders --repo WT --rev SHA --version V     (prints the folder; exit 3 = not stored)
    python tools/dev/store.py list
    python tools/dev/store.py gc   [--keep 6]                                    (newest keys per kind stay)

get: the set of that key AND version, else a set of the same key whose list has a 'train' (bs-6: no version in the
program) is relisted under V's names by the candidate's own tools/release/squadala_builder.py relist, stored, and given.
A list without 'train' carries its version inside the program bytes, so it is never renamed (a miss).

Root: OOT_STORE=<folder>, default <OOT REMAKE>/store. UNDO SWITCH: OOT_STORE=off -> get always misses, put stores
nothing (exit 0), so every kit script takes its old path (offline/builders-<tag>, GitHub).
"""
import argparse
import hashlib
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

INPUTS = ("hookshot/PIN-v4", "hookshot/patches-v4", "tools/squadala_ui_mod.py", "mods/squadala-ui",
          "tools/release/squadala_builder.py", ".github/workflows/squadala-builder.yml")
KINDS = ("builders",)
LIST = "squadala-builders.json"
MISS = 3
HEX64 = re.compile(r"[0-9a-f]{64}")
VERSION = re.compile(r"[A-Za-z0-9._-]+")
NAME = re.compile(r"squadala-builder-[A-Za-z0-9._+-]+")
OOT_ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))


class Fail(Exception):
    pass


def root():
    """The store folder, or None when OOT_STORE=off (the undo switch)."""
    v = os.environ.get("OOT_STORE", "").strip()
    if v.lower() in ("off", "0", "no", "false"):
        return None
    return os.path.abspath(v) if v else os.path.join(OOT_ROOT, "store")


def git(repo, *args):
    p = subprocess.run(["git", "-C", repo] + list(args), capture_output=True, text=True, encoding="utf-8")
    if p.returncode:
        raise Fail("git %s: %s" % (" ".join(args), (p.stderr or p.stdout).strip()[:300]))
    return p.stdout


def key(repo, rev):
    """SHA-256 of the builder inputs' git object ids at rev (a missing path counts as '-')."""
    commit = git(repo, "rev-parse", "--verify", "--quiet", rev + "^{commit}").strip()
    if not commit:
        raise Fail("%s is no commit in %s" % (rev, repo))
    ids = {}
    for line in git(repo, "ls-tree", "--full-tree", commit, "--", *INPUTS).splitlines():
        meta, path = line.split("\t", 1)
        ids[path] = meta.split()[2]
    h = hashlib.sha256()
    for p in INPUTS:
        h.update(("%s %s\n" % (p, ids.get(p, "-"))).encode())
    return h.hexdigest()


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


def listed_files(m):
    out = []
    for platform in sorted((m.get("platforms") or {})):
        p = m["platforms"][platform]
        out += [p["full"]] + [d for _, d in sorted((p.get("deltas") or {}).items())]
    return out


def check_set(d):
    """The list of a builders folder after every file it names has the listed size and SHA-256 (Get-Builders' check)."""
    lp = os.path.join(d, LIST)
    if not os.path.isfile(lp):
        raise Fail("no %s in %s" % (LIST, d))
    with open(lp, encoding="utf-8") as f:
        m = json.load(f)
    if m.get("v") != 1 or not VERSION.fullmatch(str(m.get("version", ""))):
        raise Fail("%s is not a v1 list with a version" % lp)
    files = listed_files(m)
    if not files:
        raise Fail("%s names no files" % lp)
    for f in files:
        n = f.get("name", "")
        if not NAME.fullmatch(n):
            raise Fail("odd file name %r in %s" % (n, lp))
        p = os.path.join(d, n)
        if not os.path.isfile(p) or os.path.getsize(p) != f.get("size") or sha256_file(p) != f.get("sha256"):
            raise Fail("%s is missing or not the listed file (size or SHA-256)" % p)
    return m


def run_txt(d):
    r = {}
    p = os.path.join(d, "run.txt")
    if os.path.isfile(p):
        with open(p, encoding="utf-8") as f:
            for line in f:
                mm = re.match(r"^(\w+)=(\S+)$", line.strip())
                if mm:
                    r[mm.group(1)] = mm.group(2)
    return r


def link_or_copy(src, dst):
    try:
        os.link(src, dst)
    except OSError:
        shutil.copyfile(src, dst)


def commit_dir(part, final):
    """part -> final in one rename; a folder already there stays (kits may name its bytes): returns False then."""
    try:
        os.rename(part, final)
        return True
    except OSError:
        if os.path.isdir(final):
            shutil.rmtree(part, ignore_errors=True)
            return False
        raise


def put_builders(st, d, repo, rev, note=None):
    m = check_set(d)
    rt = run_txt(d)
    rev = rev or rt.get("head", "")
    if not rev:
        raise Fail("no --rev and %s has no run.txt head=" % d)
    k = key(repo, rev)
    final = os.path.join(st, "builders", k, m["version"])
    if os.path.isdir(final):
        return final, k, False
    os.makedirs(os.path.dirname(final), exist_ok=True)
    part = tempfile.mkdtemp(prefix=".part-", dir=os.path.dirname(final))
    for f in listed_files(m):
        link_or_copy(os.path.join(d, f["name"]), os.path.join(part, f["name"]))
    shutil.copyfile(os.path.join(d, LIST), os.path.join(part, LIST))
    if not rt.get("head"):
        rt["head"] = git(repo, "rev-parse", rev + "^{commit}").strip()
    with open(os.path.join(part, "run.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("run=%s\nhead=%s\n" % (rt.get("run", "local"), rt["head"]))
    info = {"kind": "builders", "key": k, "version": m["version"], "train": m.get("train", ""),
            "built_as": m.get("built_as") or m["version"], "head": rt["head"], "run": rt.get("run", "local"),
            "stored": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())}
    info.update(note or {})
    with open(os.path.join(part, "store.json"), "w", encoding="utf-8", newline="\n") as f:
        json.dump(info, f, indent=1, sort_keys=True)
        f.write("\n")
    check_set(part)
    return final, k, commit_dir(part, final)


def load_builder_tool(repo, rev, tmp):
    """rev's own squadala_builder.py (part of the key; the worktree's file may differ), or None without relist."""
    rel = "tools/release/squadala_builder.py"
    if not git(repo, "ls-tree", "--full-tree", rev, "--", rel).strip():
        return None
    p = os.path.join(tmp, "squadala_builder.py")
    with open(p, "w", encoding="utf-8", newline="\n") as f:
        f.write(git(repo, "show", "%s:%s" % (rev, rel)))
    spec = importlib.util.spec_from_file_location("squadala_builder_for_store", p)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod if hasattr(mod, "relist") and hasattr(mod, "read_pin") else None


def relisted(st, repo, rev, k, src, version):
    """A stored set of the same key and a 'train' under version's names (bs-6 relist), stored beside it."""
    with open(os.path.join(src, LIST), encoding="utf-8") as f:
        listed = json.load(f)
    train = listed.get("train", "")
    if not HEX64.fullmatch(train or ""):
        return None
    mm = re.match(r"^(https://.+/releases/download/)[^/]+/$", listed.get("url", ""))
    if not mm:
        raise Fail("the stored list's url %r is no release download url" % listed.get("url"))
    tmp = tempfile.mkdtemp(prefix=".relist-", dir=os.path.join(st, "builders", k))
    try:
        sb = load_builder_tool(repo, rev, tmp)
        if sb is None:
            return None
        pin = git(repo, "show", "%s:hookshot/PIN-v4" % rev)
        pin_path = os.path.join(tmp, "PIN-v4")
        with open(pin_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(pin)
        out = os.path.join(tmp, "out")
        plats = sb.relist(listed, src, out, version, mm.group(1) + "builders-%s/" % version, train, sb.read_pin(pin_path))
        merged = None
        flat = os.path.join(tmp, "flat")
        os.makedirs(flat)
        for platform in plats:
            pd = os.path.join(out, platform)
            with open(os.path.join(pd, LIST), encoding="utf-8") as f:
                one = json.load(f)
            for n in os.listdir(pd):
                if n != LIST:
                    os.replace(os.path.join(pd, n), os.path.join(flat, n))
            if merged is None:
                merged = one
            else:
                for kk in set(merged) | set(one):
                    if kk != "platforms" and merged.get(kk) != one.get(kk):
                        raise Fail("the relisted platform lists differ in %s" % kk)
                merged["platforms"].update(one["platforms"])
        with open(os.path.join(flat, LIST), "w", encoding="utf-8", newline="\n") as f:
            json.dump(merged, f, indent=1, sort_keys=True)
            f.write("\n")
        shutil.copyfile(os.path.join(src, "run.txt"), os.path.join(flat, "run.txt"))
        final, _, _ = put_builders(st, flat, repo, rev, {"relisted_from": listed.get("version", "")})
        return final
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def get_builders(st, repo, rev, version):
    k = key(repo, rev)
    kd = os.path.join(st, "builders", k)
    exact = os.path.join(kd, version)
    if os.path.isdir(exact):
        check_set(exact)
        return exact
    if not os.path.isdir(kd):
        return None
    for v in sorted((x for x in os.listdir(kd) if not x.startswith(".")),
                    key=lambda x: os.path.getmtime(os.path.join(kd, x)), reverse=True):
        try:
            check_set(os.path.join(kd, v))
        except Fail:
            continue
        got = relisted(st, repo, rev, k, os.path.join(kd, v), version)
        if got:
            return got
    return None


def entries(st, kind):
    kd = os.path.join(st, kind)
    if not os.path.isdir(kd):
        return []
    out = []
    for k in os.listdir(kd):
        p = os.path.join(kd, k)
        if os.path.isdir(p) and not k.startswith("."):
            out.append((max([os.path.getmtime(p)] + [os.path.getmtime(os.path.join(p, v)) for v in os.listdir(p)]), k, p))
    return sorted(out, reverse=True)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    s = ap.add_subparsers(dest="cmd", required=True)
    c = s.add_parser("key")
    c.add_argument("--repo", default=".")
    c.add_argument("--rev", default="HEAD")
    for name in ("put", "get"):
        c = s.add_parser(name)
        c.add_argument("kind", choices=KINDS)
        c.add_argument("--repo", default=".")
        c.add_argument("--rev", default="")
        if name == "put":
            c.add_argument("--dir", required=True)
        else:
            c.add_argument("--version", required=True)
    s.add_parser("list")
    c = s.add_parser("gc")
    c.add_argument("--keep", type=int, default=6)
    a = ap.parse_args(argv)
    try:
        if a.cmd == "key":
            print(key(a.repo, a.rev))
            return 0
        st = root()
        if st is None:
            print("store: off (OOT_STORE=off)", file=sys.stderr)
            return MISS if a.cmd == "get" else 0
        if a.cmd == "put":
            final, k, new = put_builders(st, os.path.abspath(a.dir), a.repo, a.rev)
            print(final)
            print("store: %s builders %s key %s" % ("stored" if new else "kept (already stored)", os.path.basename(final), k[:12]),
                  file=sys.stderr)
            return 0
        if a.cmd == "get":
            if not VERSION.fullmatch(a.version):
                raise Fail("version %r is not [A-Za-z0-9._-]" % a.version)
            got = get_builders(st, a.repo, a.rev or "HEAD", a.version)
            if not got:
                print("store: no builders for this train and version %s" % a.version, file=sys.stderr)
                return MISS
            print(got)
            return 0
        if a.cmd == "list":
            for kind in KINDS:
                for t, k, p in entries(st, kind):
                    print("%s %s %s %s" % (kind, k[:12], time.strftime("%Y-%m-%d %H:%M", time.gmtime(t)),
                                           " ".join(sorted(v for v in os.listdir(p) if not v.startswith(".")))))
            return 0
        if a.cmd == "gc":
            for kind in KINDS:
                for t, k, p in entries(st, kind)[max(a.keep, 1):]:
                    shutil.rmtree(p)
                    print("store gc: removed %s %s" % (kind, k[:12]))
            return 0
    except (Fail, OSError, ValueError, KeyError) as e:
        print("store: %s" % e, file=sys.stderr)
        return 1
    return 1


if __name__ == "__main__":
    sys.exit(main())
