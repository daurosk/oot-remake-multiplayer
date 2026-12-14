"""The puppet pack made as PARTS, each kept in a store and used again while its key holds (design-pack-parts-0144).

A part is one stage of build.py's make. Its key is a SHA-256 of what can change its files:
  - the code it can reach (code_key: the part's entry functions, followed through the package by name),
  - the game (game_key: the .nup's file index, or each file of a RomFS folder by size and time),
  - its own flags and mod inputs, and the keys of the parts it reads from.
A made part is kept in <store>/<part>/<key>/ as its files plus record.json (what it added to coop_puppet.json, the
lines it logged, the size of each file). A make with a store: for each part, its key in the store -> its files are
linked (or copied) into the pack and its record replayed; else the stage runs into a temp folder that becomes the
store's entry, then is placed the same way. Without a store (no --parts-store) the stage writes into the pack as
before. The files in the pack are the same bytes either way.

Phase 1 has two parts: "maps" (coop_rooms.txt, coop_maps.txt, talk marks) and "hud" (coop_hud/).
"""
import ast
import base64
import hashlib
import json
import os
import shutil
import sys
import time
import uuid

FOLDER = os.path.dirname(os.path.abspath(__file__))
# The codecs count as whole files: a change anywhere in one may change any file it writes.
CODECS = frozenset(("sarc", "byml", "bfres", "rstb", "ainb", "bwav", "msbt", "evfl", "zs", "nup"))
KEEP = 2            # keys kept per part (the newest used): a switch back and forth is a reuse, not a make
NAME_LEN = 24       # hex digits of the key in the store's folder name (the whole key is in record.json)
RECORD = "record.json"
FILES = "files"
FORMAT = 1          # record.json's own layout
PACK = "<pack>"     # the pack's folder in a kept log line


class Part:
    """entries: the (module, name) the part's make starts from. copy: its files are copied into the pack, not
    hard-linked (a file something writes onto in place later must never be the store's own bytes): True for all of
    them, or a function of the part's piece of coop_puppet.json giving the pack paths copied (the others linked)."""

    def __init__(self, name, entries, copy=False):
        self.name, self.entries, self.copy = name, tuple(entries), copy

    def copied(self, piece):
        """True (every file copied) or the set of pack paths copied."""
        return self.copy(piece or {}) if callable(self.copy) else bool(self.copy)


def put_in_place(piece):
    """The pack paths the kit's start copies a file onto IN PLACE (Copy-Item -Force / shutil.copyfile write into the
    file there): your own tunic (kit-paths.ps1 Set-KitSelfTunic, self_tunic.put: self_tunic.FIXED and every colour's
    self_files) and a worn skin's own files (the skin entries' self_files). A part file at one of them is a copy."""
    from . import self_tunic
    rels = set(self_tunic.FIXED)
    for per in (piece.get("self_files") or {}).values():
        if isinstance(per, dict):
            rels.update(per)
    for entry in piece.get("skins") or ():
        if isinstance(entry, dict) and isinstance(entry.get("self_files"), dict):
            rels.update(entry["self_files"])
    return {"romfs/" + r for r in rels if isinstance(r, str)}


# Where the start rewrites pack files in place otherwise (merge_tables.py: the size tables, the actor tables, the
# GameData lists and the UI archives it merged into): written by the make's last steps (ui, assemble), never by a part.
MERGED_IN_PLACE = ("romfs/System/Resource/", "romfs/RSDB/", "romfs/GameData/", "romfs/UI/", "romfs/Mals/")

# The make's order. Phase 3 adds ui (after actors-small) and assemble.
# The actor parts start from their make_* function in build.py; puppets, native and actors-small also from
# _setup_pieces (the game's pieces they share, read on every make).
_SHARED = ("build", "_setup_pieces")
PARTS = (
    Part("tunics", (("build", "make_tunics"),), copy=put_in_place),
    Part("look", (("build", "make_look"),)),
    Part("characters", (("build", "make_characters"),)),
    Part("puppets", (("build", "make_puppets"), _SHARED), copy=put_in_place),
    Part("native", (("build", "make_native"), _SHARED)),
    Part("actors-small", (("build", "make_actors_small"), _SHARED)),
    # build.write_maps reads the scene and map files extract_nup takes out of a .nup (nup_scene_files) and the fonts
    # talk_marks reads: what is taken out is part of what it reads.
    Part("maps", (("build", "write_maps"), ("build", "extract_nup")), copy=True),
    # hud.build reads the game through a reader (NupReader for a .nup, DirReader for a folder).
    Part("hud", (("build", "_build_hud"), ("hud", "NupReader"), ("hud", "DirReader"))),
)
BY_NAME = {p.name: p for p in PARTS}


# -- code key -----------------------------------------------------------------------------------------------------

class _Module:
    def __init__(self, name, tree):
        self.name = name
        self.tree = tree
        self.defs = {}      # top-level name -> [nodes that make or change it]
        self.imports = {}   # local name -> ("mod", module) | ("name", module, name), package modules only
        for node in tree.body:
            self._top(node)

    def _own(self, name, node):
        self.defs.setdefault(name, []).append(node)

    def _import(self, node):
        _add_import(self.imports, node)

    def _top(self, node):
        if isinstance(node, (ast.Import, ast.ImportFrom)):
            self._import(node)
        elif isinstance(node, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)):
            self._own(node.name, node)
        elif isinstance(node, ast.Expr) and isinstance(node.value, ast.Constant):
            pass    # the module's docstring
        else:
            # An assignment, or module-level code (if / try / for / a call): it belongs to every name it makes or
            # changes, and to every name it reads when it is a bare call (X.update(...)); never fewer.
            for sub in ast.walk(node):
                if isinstance(sub, (ast.Import, ast.ImportFrom)):
                    self._import(sub)
            for name in _made_names(node):
                self._own(name, node)


def _add_import(imports, node):
    """local name -> ("mod", module) | ("name", module, name) for an import of the package (others are left out)."""
    if isinstance(node, ast.ImportFrom) and (node.level == 1 or node.module == "puppet_pack"
                                             or (node.module or "").startswith("puppet_pack.")):
        mod = node.module if node.level == 1 else (node.module or "")[len("puppet_pack."):] or None
        for a in node.names:
            local = a.asname or a.name
            imports[local] = ("mod", a.name) if mod is None else ("name", mod, a.name)
    elif isinstance(node, ast.Import):
        for a in node.names:
            if a.name.startswith("puppet_pack."):
                imports[a.asname or a.name] = ("mod", a.name[len("puppet_pack."):])


def _made_names(node):
    names = set()
    for sub in ast.walk(node):
        if isinstance(sub, ast.Name) and isinstance(sub.ctx, (ast.Store, ast.Del)):
            names.add(sub.id)
        elif isinstance(sub, (ast.FunctionDef, ast.AsyncFunctionDef, ast.ClassDef)):
            names.add(sub.name)
        elif isinstance(sub, (ast.Subscript, ast.Attribute)) and isinstance(sub.ctx, (ast.Store, ast.Del)):
            base = sub.value
            while isinstance(base, (ast.Subscript, ast.Attribute)):
                base = base.value
            if isinstance(base, ast.Name):
                names.add(base.id)
    if isinstance(node, ast.Expr):
        names.update(s.id for s in ast.walk(node) if isinstance(s, ast.Name))
    return names


_INDEX = {}
_PARSED = {}    # (file name, sha256 of its bytes) -> _Module: a file is parsed once per content


def _index(folder):
    folder = os.path.abspath(folder)
    names = sorted(n for n in os.listdir(folder) if n.endswith(".py") and os.path.isfile(os.path.join(folder, n)))
    stamp = (folder, tuple((n, os.stat(os.path.join(folder, n)).st_mtime_ns, os.path.getsize(os.path.join(folder, n)))
                           for n in names))
    hit = _INDEX.get(stamp)
    if hit is None:
        hit = {}
        for n in names:
            with open(os.path.join(folder, n), "rb") as f:
                data = f.read()
            parsed = (n, hashlib.sha256(data).hexdigest())
            if parsed not in _PARSED:
                _PARSED[parsed] = _Module(n[:-3], ast.parse(data, n))
            hit[n[:-3]] = _PARSED[parsed]
        _INDEX.clear()     # (one folder at a time is all a make reads; tests change files in place)
        _INDEX[stamp] = hit
    return hit


def _dump(node):
    return ast.dump(node, annotate_fields=True, include_attributes=False)


def _dynamic(node, modules):
    """Whether a definition reaches package names by a string (getattr on a package module, globals(), vars(),
    importlib, __import__): its part then hashes every file it reached."""
    for sub in ast.walk(node):
        if isinstance(sub, ast.Call):
            f = sub.func
            if isinstance(f, ast.Name) and f.id in ("globals", "vars", "__import__"):
                return True
            if isinstance(f, ast.Name) and f.id in ("getattr", "setattr", "hasattr") and sub.args \
                    and isinstance(sub.args[0], ast.Name) and sub.args[0].id in modules:
                return True
        if isinstance(sub, ast.Name) and sub.id == "importlib":
            return True
    return False


def reach(entries, folder=None):
    """{(module, name)} every definition the entries can reach, the set of modules counted whole, and whether a
    reached definition was dynamic."""
    index = _index(folder or FOLDER)
    seen, whole, dynamic = set(), set(), False
    todo = list(entries)
    while todo:
        mod, name = todo.pop()
        if (mod, name) in seen or mod not in index:
            continue
        seen.add((mod, name))
        m = index[mod]
        if mod in CODECS and mod not in whole:
            whole.add(mod)
            todo.extend((mod, n) for n in m.defs)
        if name == "*":     # the module used as a value (passed around): every name of it
            if mod not in whole:
                whole.add(mod)
                todo.extend((mod, n) for n in m.defs)
            continue
        nodes = m.defs.get(name)
        if nodes is None:
            imp = m.imports.get(name)
            if imp is not None:
                todo.append((imp[1], "*") if imp[0] == "mod" else (imp[1], imp[2]))
            continue
        for node in nodes:
            # The definition's own imports (`from . import voices` inside a function) are followed like the module's.
            local = {}
            for sub in ast.walk(node):
                if isinstance(sub, (ast.Import, ast.ImportFrom)):
                    _add_import(local, sub)
            imports = {**m.imports, **local}
            mod_aliases = {k for k, v in imports.items() if v[0] == "mod"}
            dynamic = dynamic or _dynamic(node, mod_aliases)
            in_attr = set()
            for sub in ast.walk(node):
                if isinstance(sub, ast.Attribute) and isinstance(sub.value, ast.Name) \
                        and sub.value.id in mod_aliases:
                    in_attr.add(id(sub.value))
                    todo.append((imports[sub.value.id][1], sub.attr))
            for sub in ast.walk(node):
                if isinstance(sub, ast.Name) and id(sub) not in in_attr:
                    if sub.id in local:
                        imp = local[sub.id]
                        todo.append((imp[1], "*") if imp[0] == "mod" else (imp[1], imp[2]))
                    if sub.id in m.defs or sub.id in m.imports:
                        todo.append((mod, sub.id))
    return seen, whole, dynamic


def code_key(part, folder=None):
    """SHA-256 of the source (as parsed: comments and blank lines do not count) of every definition the part can
    reach, sorted by name; the codecs and a module used as a value count whole, and a part that reached a name by a
    string counts every module it reached whole."""
    part = BY_NAME[part] if isinstance(part, str) else part
    index = _index(folder or FOLDER)
    seen, whole, dynamic = reach(part.entries, folder)
    if dynamic:
        whole |= {mod for mod, _ in seen}
    lines = []
    for mod in sorted(whole):
        lines.append(f"module {mod} {hashlib.sha256(_dump(index[mod].tree).encode()).hexdigest()}")
    for mod, name in sorted(seen):
        if mod in whole or name == "*":
            continue
        nodes = index[mod].defs.get(name)
        if nodes:
            text = "\n".join(_dump(n) for n in nodes)
            lines.append(f"def {mod}.{name} {hashlib.sha256(text.encode()).hexdigest()}")
    return hashlib.sha256("\n".join(lines).encode()).hexdigest()


# -- game key -----------------------------------------------------------------------------------------------------

def game_key(romfs):
    """The game a make reads: for a .nup its table of contents' SHA-256 (every file's name, size, place and hash, of
    every package), read from the superblock; for a RomFS folder every file's path, size and time."""
    from . import nup
    h = hashlib.sha256()
    if os.path.isfile(romfs) and nup.is_nup(romfs):
        with open(romfs, "rb") as f:
            head = f.read(nup.SUPER.size)
        fields = nup.SUPER.unpack(head)
        h.update(b"nup\n" + fields[5] + str(os.path.getsize(romfs)).encode())
        return h.hexdigest()
    h.update(b"dir\n")
    rows = []
    for root, dirs, files in os.walk(romfs):
        dirs.sort()
        for n in files:
            p = os.path.join(root, n)
            st = os.stat(p)
            rows.append(f"{os.path.relpath(p, romfs).replace(os.sep, '/')}\t{st.st_size}\t{st.st_mtime_ns}")
    h.update("\n".join(sorted(rows)).encode("utf-8"))
    return h.hexdigest()


def _env():
    """What else the files depend on: the Python and zstandard versions the make runs with."""
    try:
        import zstandard
        zver = zstandard.__version__
    except ImportError:  # pragma: no cover
        zver = "none"
    return f"python {sys.version_info[0]}.{sys.version_info[1]} zstandard {zver}"


def part_key(part, game, flags=None, reads=(), folder=None):
    """A part's key. game: game_key(); flags: the part's own flags and mod inputs (JSON-able); reads: the keys of the
    parts it reads from, in order."""
    text = json.dumps({"part": part, "code": code_key(part, folder), "game": game, "flags": flags or {},
                       "reads": list(reads), "env": _env(), "record": FORMAT}, sort_keys=True)
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


# -- store --------------------------------------------------------------------------------------------------------

def _entry_ok(d, key):
    """The record of a store entry when it is whole (its key, and every file there at its size), else None."""
    try:
        with open(os.path.join(d, RECORD), encoding="utf-8") as f:
            rec = json.load(f)
        if rec.get("key") == key and all(os.path.getsize(os.path.join(d, FILES, r)) == size
                                         for r, size in rec["files"].items()):
            return rec
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        pass
    return None


class Store:
    """<root>/<part>/<key[:NAME_LEN]>/{record.json, files/...}. An entry is put whole (made in a temp folder, then one
    rename), so a make stopped half-way leaves no entry; a damaged or incomplete one is a miss and is removed."""

    def __init__(self, root, log=print):
        self.root, self.log = root, log
        self.keys = {}      # part -> its key in this make (a later part's reads)

    def _dir(self, part, key):
        return os.path.join(self.root, part, key[:NAME_LEN])

    def find(self, part, key):
        d = self._dir(part, key)
        rec = _entry_ok(d, key)
        if rec is None:
            if os.path.isdir(d):
                self.log(f"part {part}: the kept copy is incomplete or damaged; made again")
                shutil.rmtree(d, ignore_errors=True)
            return None
        try:
            os.utime(os.path.join(d, RECORD))    # used now: kept by prune()
        except OSError:
            pass
        return rec

    def staging(self, part):
        d = os.path.join(self.root, part, f".new-{uuid.uuid4().hex[:12]}")
        os.makedirs(d)
        return d

    def put(self, part, key, staging, piece, logged, seconds, state=None):
        files = {}
        for root, _dirs, names in os.walk(staging):
            for n in names:
                p = os.path.join(root, n)
                files[os.path.relpath(p, staging).replace(os.sep, "/")] = os.path.getsize(p)
        rec = {"format": FORMAT, "part": part, "key": key, "files": dict(sorted(files.items())),
               "manifest": piece, "log": logged, "seconds": round(seconds, 1), **({"state": state} if state else {})}
        entry = staging + ".entry"
        os.makedirs(entry)
        os.replace(staging, os.path.join(entry, FILES))
        with open(os.path.join(entry, RECORD), "w", encoding="utf-8") as f:
            json.dump(rec, f, indent=1)
        d = self._dir(part, key)
        shutil.rmtree(d, ignore_errors=True)
        os.replace(entry, d)
        self.prune(part)
        return rec

    def prune(self, part):
        """Keeps the KEEP newest used entries of a part; temp folders of a make that stopped are removed too."""
        base = os.path.join(self.root, part)
        kept = []
        for n in os.listdir(base):
            p = os.path.join(base, n)
            if n.startswith(".new-"):
                shutil.rmtree(p, ignore_errors=True)
                continue
            try:
                kept.append((os.path.getmtime(os.path.join(p, RECORD)), n))
            except OSError:
                shutil.rmtree(p, ignore_errors=True)
        for _t, n in sorted(kept, reverse=True)[KEEP:]:
            shutil.rmtree(os.path.join(base, n), ignore_errors=True)

    def place(self, part, key, rec, mod_dir, copy=False):
        """Every file of the entry into mod_dir: a hard link (a copy when the drive has none, or for a copy part, or a
        path in copy when it is a set)."""
        src = os.path.join(self._dir(part, key), FILES)
        for r in rec["files"]:
            a, b = os.path.join(src, r), os.path.join(mod_dir, r)
            os.makedirs(os.path.dirname(b), exist_ok=True)
            if os.path.lexists(b):
                os.remove(b)
            if not (copy is True or (copy and r in copy) or r.startswith(MERGED_IN_PLACE)):
                try:
                    os.link(a, b)
                    continue
                except OSError:
                    pass
            shutil.copyfile(a, b)


def _copy_tree(src, dst):
    for root, _dirs, names in os.walk(src):
        for n in names:
            a = os.path.join(root, n)
            b = os.path.join(dst, os.path.relpath(a, src))
            os.makedirs(os.path.dirname(b), exist_ok=True)
            shutil.copyfile(a, b)


class _TableView:
    """The size table as a part sees it: every path it reads or writes is noted in its Recorder first."""

    def __init__(self, table, rec):
        self._table, self._rec = table, rec

    def get(self, path):
        self._rec.note(path)
        return self._table.get(path)

    def set(self, path, size):
        self._rec.note(path)
        self._table.set(path, size)

    def add_new(self, path, size):
        self._rec.note(path)
        self._table.add_new(path, size)

    def __getattr__(self, name):   # (a part reaches the table only through get / set / add_new: else it is not replayable)
        raise AttributeError(f"a part uses the size table's {name}: parts.Recorder records get, set and add_new only")


class Recorder:
    """What a part does beside its files, so a kept copy does it again: the size-table entries it read or changed
    (rstb.Rstb: a path's name row and crc row, before and after the part) and the ActorInfo / GameActorInfo rows it
    added (ai, gai). replay() takes the kept copy only when every entry it read is what it was then: an entry another
    part sizes differently now means the part is made again, never a pack with a stale size."""

    def __init__(self, table):
        self._table = table
        self.table = _TableView(table, self) if table is not None else None
        self.ai, self.gai = [], []
        self._before = {}   # path -> [name row, crc row] before the part first touched it

    def _state(self, path):
        from . import rstb
        return [self._table.by_name.get(path), self._table.by_crc.get(rstb.Rstb.crc(path))]

    def note(self, path):
        if path not in self._before:
            self._before[path] = self._state(path)

    def dump(self):
        from . import byml
        rows = None
        if self.ai or self.gai:
            rows = base64.b64encode(byml.dumps({"ai": list(self.ai), "gai": list(self.gai)})).decode("ascii")
        return {"table": [[p, *b, *self._state(p)] for p, b in sorted(self._before.items())], "rows": rows}

    def replay(self, state):
        """Applies a kept part's state to the table and its rows to ai / gai; False (nothing changed) when an entry it
        read differs now."""
        from . import byml, rstb
        entries = (state or {}).get("table", [])
        if any(self._state(p) != [n, c] for p, n, c, _n, _c in entries):
            return False
        for p, _n, _c, n, c in entries:
            if n is None:
                self._table.by_name.pop(p, None)
            else:
                self._table.by_name[p] = n
            if c is None:
                self._table.by_crc.pop(rstb.Rstb.crc(p), None)
            else:
                self._table.by_crc[rstb.Rstb.crc(p)] = c
        if (state or {}).get("rows"):
            doc = byml.loads(base64.b64decode(state["rows"]))
            self.ai, self.gai = list(doc.get("ai") or []), list(doc.get("gai") or [])
        return True

    def rows_into(self, rows):
        if rows is not None:
            rows[0].extend(self.ai)
            rows[1].extend(self.gai)


def _json(piece):
    """The piece as JSON gives it back (tuples as lists, keys as text): a made part and a kept one return the same."""
    return None if piece is None else json.loads(json.dumps(piece))


def run(part, make, mod_dir, store=None, game=None, flags=None, reads=(), log=print, table=None, rows=None):
    """One part of the make. make(out_dir, log) writes the part's files under out_dir (as it would under the pack's
    folder) and returns what it adds to coop_puppet.json (a dict), or None when it did not finish (then nothing is
    kept: its files go into the pack as made, and the next make tries again).
    table (an rstb.Rstb) and rows ((ActorInfo rows, GameActorInfo rows), lists): the make's shared state; make is then
    make(out_dir, log, rec) and sizes through rec.table and adds rows to rec.ai / rec.gai (Recorder), kept with the
    part and done again on a reuse. No store: make(mod_dir, ...), the make of before. Returns the dict (as JSON)."""
    rec = Recorder(table) if table is not None else None
    call = (lambda out, say: make(out, say, rec)) if rec is not None else make
    if store is None:
        piece = _json(call(mod_dir, log))
        if rec is not None:
            rec.rows_into(rows)
        return piece
    p = BY_NAME[part]
    key = part_key(part, game, flags, reads)
    store.keys[part] = key
    found = store.find(part, key)
    if found is not None and rec is not None and not rec.replay(found.get("state")):
        log(f"part {part}: the kept copy read size-table entries that are other now; made again")
        found = None
    if found is not None:
        if rec is not None:
            rec.rows_into(rows)
        store.place(part, key, found, mod_dir, p.copied(found["manifest"]))
        for line in found.get("log", []):
            log(line.replace(PACK, mod_dir))
        log(f"part {part}: reused {key[:12]} ({len(found['files'])} files)")
        return found["manifest"]
    logged = []
    staging = store.staging(part)

    def say(*args):     # (a line naming the temp folder names the pack's folder: on a reuse, that pack's)
        line = " ".join(str(a) for a in args)
        logged.append(line.replace(staging, PACK))
        log(line.replace(staging, mod_dir))

    t = time.monotonic()
    try:
        piece = _json(call(staging, say))
    except BaseException:
        shutil.rmtree(staging, ignore_errors=True)
        raise
    seconds = time.monotonic() - t
    if rec is not None:
        rec.rows_into(rows)
    if piece is None:   # not finished: placed as made, not kept
        _copy_tree(staging, mod_dir)
        shutil.rmtree(staging, ignore_errors=True)
        log(f"part {part}: made, not kept ({seconds:.1f} s)")
        return piece
    found = store.put(part, key, staging, piece, logged, seconds, rec.dump() if rec is not None else None)
    store.place(part, key, found, mod_dir, p.copied(piece))
    log(f"part {part}: made {key[:12]} in {seconds:.1f} s ({len(found['files'])} files)")
    return piece


def plan(store, keys):
    """{part: "reuse" | "make"} for {part: key}: what a make with this store would do (no file is written)."""
    return {part: "reuse" if _entry_ok(store._dir(part, key), key) is not None else "make"
            for part, key in keys.items()}
