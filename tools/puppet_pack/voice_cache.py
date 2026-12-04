"""The Character Select voices, kept between pack makes (row 490, reports/design-voice-cache.md).

Making the voices (voices.build) takes up to ~22 minutes, and the kit makes the pack again after nearly every update
(the pack tool's hash changes). A voice set depends only on the voice code + its table, the characters, the player's
own game files the voice step reads and the game's zstd dictionary, so it is kept in a folder no kit MANIFEST names
(`<kit>\\hookshot\\voice-cache`, Linux `<kit>/data/voice-cache`; build.py `--voice-cache`) and put back into the
next pack while all of those are equal.

- One entry per character set: `<cache>/<first 20 hex of sha256(names JSON)>/` with `files/<rel as in the pack>`
  (exactly the pack's bytes) and `entry.json` (what it was made from; written LAST, see store()).
- Files go between the pack and the cache as hard links (a copy where linking fails: another drive, FAT/exFAT), so
  pack + cache + the kit's kept packs share one copy of the bytes. Safe: the pack tool never writes a file in place
  (build.py write() = tmp + os.replace, a new file).
- The cache can never fail the pack: lookup() and store() catch every error, log one line and the voices are made
  (or the pack goes on without keeping them). place() is the one exception (see there).
Standard library only (kit_pack_check.py imports every staged module, also without numpy).
"""
import hashlib
import json
import os
import shutil
import time

from . import longpath

FORMAT = 1   # bump on any change of the entry's layout
# The code a voice set's bytes come from: voices.py and its own imports (bwav, voice_map) and the compressor of the
# written .bars.zs (zs.py and its own import sarc.py, build.py recompress; review-0140-m note 1).
# tests/test_voice_cache.py walks their `from . import` lines so a new import can never be left out of the key.
SOURCES = ("voices.py", "voice_map.py", "bwav.py", "zs.py", "sarc.py")
KEEP = 2                 # entries kept (as the kit's pack-variants)
TMP = ".tmp-"
TMP_MAX_AGE_S = 3600     # a .tmp- folder of a process still running is left alone unless older than this
ENTRY = "entry.json"
_HERE = os.path.dirname(os.path.abspath(__file__))


def _p(path):
    return longpath.os_path(path, always=True)


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def _read(path):
    with open(_p(path), "rb") as f:
        return f.read()


def source_names(folder=None):
    """SOURCES and every top-level *.json of the tool folder (voice_table.json: the same .json set fix-489 copies
    into the kit and hashes for the pack), names in ordinal order."""
    folder = folder or _HERE
    names = set(SOURCES) | {n for n in os.listdir(folder)
                            if n.lower().endswith(".json") and os.path.isfile(os.path.join(folder, n))}
    return sorted(names, key=lambda n: n.encode("utf-8"))


def sources_hash(folder=None):
    """sha256 over "<name>:<sha256 of the file's bytes>\\n" for source_names() (the line shape of build.tool_hash)."""
    folder = folder or _HERE
    text = "".join(f"{n}:{_sha(_read(os.path.join(folder, n)))}\n" for n in source_names(folder))
    return _sha(text.encode("utf-8"))


def names_json(names):
    return json.dumps({str(n): name for n, name in names.items()}, sort_keys=True)


def names_key(names):
    """The entry folder's name: the first 20 hex of sha256(names JSON)."""
    return _sha(names_json(names).encode("utf-8"))[:20]


class Recording:
    """A voices.RomfsFiles that records every game file the voice step reads: inputs[rel] = sha256 of the raw bytes,
    or None when the game has no such file. Same bars(rel) / stream(rel) as RomfsFiles (through its seen hook)."""

    def __init__(self, files):
        self.files, self.inputs = files, {}
        files.seen = self._seen

    def _seen(self, rel, raw):
        self.inputs[rel] = None if raw is None else _sha(raw)

    def bars(self, rel):
        return self.files.bars(rel)

    def stream(self, rel):
        return self.files.stream(rel)


def _pid_runs(pid):
    """Whether process `pid` still runs (never signals it: os.kill on Windows would end it)."""
    if pid == os.getpid():
        return True
    if os.name == "nt":
        import ctypes
        k = ctypes.windll.kernel32
        h = k.OpenProcess(0x1000, False, pid)   # PROCESS_QUERY_LIMITED_INFORMATION
        if not h:
            return False
        try:
            code = ctypes.c_ulong()
            return bool(k.GetExitCodeProcess(h, ctypes.byref(code))) and code.value == 259   # STILL_ACTIVE
        finally:
            k.CloseHandle(h)
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except OSError:
        return True
    return True


def _rmtree(path):
    shutil.rmtree(_p(path), ignore_errors=True)
    if os.path.lexists(_p(path)) and not os.path.isdir(_p(path)):
        try:
            os.remove(_p(path))
        except OSError:
            pass


def _clean_tmp(cache):
    """Removes each .tmp-<key>-<pid> folder whose process no longer runs or that is older than an hour; a second pack
    make in the same kit (a lane, a dev run) keeps its store in progress (review-0140-m note 2)."""
    for n in os.listdir(_p(cache)):
        if not n.startswith(TMP):
            continue
        path = os.path.join(cache, n)
        try:
            pid = int(n.rsplit("-", 1)[1])
        except (IndexError, ValueError):
            pid = None
        try:
            old = time.time() - os.stat(_p(path)).st_mtime > TMP_MAX_AGE_S
        except OSError:
            continue
        if pid is None or old or not _pid_runs(pid):
            _rmtree(path)


def _entry_time(path):
    try:
        return os.stat(_p(os.path.join(path, ENTRY))).st_mtime
    except OSError:
        return None


def prune(cache, keep_key=None):
    """Keeps the newest KEEP entries (by entry.json time; a hit touches it), never `keep_key` (the entry just hit or
    stored; review-0140-m note 4); removes a folder with no entry.json (never a whole entry: entry.json comes before
    the rename). .tmp- folders are _clean_tmp's."""
    entries = []
    for n in os.listdir(_p(cache)):
        path = os.path.join(cache, n)
        if n.startswith(TMP) or not os.path.isdir(_p(path)):
            continue
        t = _entry_time(path)
        if t is None:
            _rmtree(path)
        elif n != keep_key:
            entries.append((t, n))
    room = KEEP - (1 if keep_key and os.path.isdir(_p(os.path.join(cache, keep_key))) else 0)
    for _, n in sorted(entries, reverse=True)[max(0, room):]:
        _rmtree(os.path.join(cache, n))


def wanted(names, sources, dict_sha, compress):
    """The key parts an entry must hold (lookup) or holds (store), but its game inputs."""
    return {"format": FORMAT, "sources": sources, "names": _sha(names_json(names).encode("utf-8")),
            "dict": dict_sha, "compress": compress}


def lookup(cache, names, sources, dict_sha, compress, files, log=print):
    """-> (entry, None) on a hit (entry = the entry.json doc with "dir"), else (None, reason for the `voices: made
    now` line). `files`: a voices.RomfsFiles over the player's game (its _raw re-reads each recorded input). A bad
    entry is removed. Never raises."""
    t0 = time.monotonic()
    key = names_key(names)
    path = os.path.join(cache, key)
    try:
        if not os.path.isdir(_p(cache)):
            return None, "none kept yet"
        _clean_tmp(cache)
        prune(cache, key)
        if not os.path.isfile(_p(os.path.join(path, ENTRY))):
            _rmtree(path)
            return None, "none kept yet"
        reason = None
        try:
            doc = json.loads(_read(os.path.join(path, ENTRY)).decode("utf-8"))
            if not isinstance(doc, dict):
                raise ValueError("not an object")
        except (OSError, ValueError) as e:
            doc, reason = None, f"the kept files could not be read ({e})"
        want = wanted(names, sources, dict_sha, compress)
        if reason is None:
            if doc.get("format") != FORMAT or doc.get("sources") != want["sources"] \
                    or doc.get("compress") != want["compress"]:
                reason = "the voice tool or its table changed"
            elif doc.get("names") != want["names"]:
                reason = "none kept yet"
            elif doc.get("dict") != want["dict"]:
                reason = "the game's dictionary changed"
        if reason is None:
            for rel, sha in sorted((doc.get("inputs") or {}).items()):
                raw = files._raw(rel)
                if (None if raw is None else _sha(raw)) != sha:
                    reason = f"the game's sound files changed ({rel})"
                    break
        if reason is None:
            # Whole by size only (review-0140-m note 3): nothing writes a pack or cache file in place (build.py
            # write() = tmp + os.replace), so a file of the right size is the file that was kept.
            for rel, size, _ in doc.get("files") or ():
                try:
                    ok = os.stat(_p(os.path.join(path, "files", *rel.split("/")))).st_size == size
                except OSError:
                    ok = False
                if not ok:
                    reason = f"the kept files are not whole ({rel})"
                    break
            if reason is None and not doc.get("files"):
                reason = "the kept files are not whole (no files)"
        if reason is not None:
            _rmtree(path)
            return None, reason
        os.utime(_p(os.path.join(path, ENTRY)))
        log(f"voices: kept from before, not made again ({len(doc['files'])} files; "
            f"{len(doc.get('inputs') or {})} game files checked in {time.monotonic() - t0:.1f} s)")
        return {**doc, "dir": path}, None
    except Exception as e:   # (the cache never fails the pack)
        _rmtree(path)
        return None, f"the kept files could not be read ({e})"


def _link_or_copy(src, dst):
    os.makedirs(_p(os.path.dirname(dst)), exist_ok=True)
    if os.path.lexists(_p(dst)):
        os.remove(_p(dst))
    try:
        os.link(_p(src), _p(dst))
    except OSError:
        shutil.copyfile(_p(src), _p(dst))


def place(entry, out_romfs):
    """Puts every kept file into the pack (hard link, else copy). -> [(rel without .zs, unpacked size)] for each
    .bars.zs (for the size table). A file that cannot be put (disk full, I/O error) removes the entry and raises
    the OSError: the pack ends with the normal error, as any failed pack write, and the next start makes the voices."""
    out = []
    try:
        for rel, _size, unpacked in entry["files"]:
            _link_or_copy(os.path.join(entry["dir"], "files", *rel.split("/")),
                          os.path.join(out_romfs, *rel.split("/")))
            if rel.endswith(".bars.zs"):
                out.append((rel[:-3], unpacked))
    except OSError:
        _rmtree(entry["dir"])
        raise
    return out


def store(cache, names, sources, dict_sha, compress, inputs, lists, written, seconds, log=print):
    """Keeps the voice files just written into the pack. `written`: [(rel as in the pack, its path, unpacked size or
    None)]. The files go into <cache>/.tmp-<key>-<pid>/, then entry.json (tmp + replace), then the folder is renamed
    to <cache>/<key>: a store killed half way leaves no entry. -> True when kept. Never raises."""
    key = names_key(names)
    tmp = os.path.join(cache, f"{TMP}{key}-{os.getpid()}")
    try:
        os.makedirs(_p(cache), exist_ok=True)
        _rmtree(tmp)
        files, total = [], 0
        for rel, path, unpacked in sorted(written):
            dst = os.path.join(tmp, "files", *rel.split("/"))
            _link_or_copy(path, dst)
            size = os.stat(_p(dst)).st_size
            total += size
            files.append([rel, size, unpacked])
        doc = {**wanted(names, sources, dict_sha, compress), "inputs": dict(sorted(inputs.items())),
               "lists": {age: {str(n): a for n, a in sorted(m.items())} for age, m in lists.items()},
               "files": files, "made_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
               "seconds": round(seconds, 1)}
        part = os.path.join(tmp, ENTRY + ".tmp")
        with open(_p(part), "w", encoding="utf-8") as f:
            json.dump(doc, f, indent=1)
        os.replace(_p(part), _p(os.path.join(tmp, ENTRY)))
        final = os.path.join(cache, key)
        _rmtree(final)
        os.replace(_p(tmp), _p(final))
        prune(cache, key)
        log(f"voices: kept for the next update ({len(files)} files, {total / 1e6:.0f} MB, {cache})")
        return True
    except Exception as e:   # (the cache never fails the pack)
        _rmtree(tmp)
        log(f"voices: could not be kept for the next update ({e}): the pack is fine, they are made again next time")
        return False
