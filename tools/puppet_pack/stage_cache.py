"""Pack stages kept between packs (option B of reports/workflow-design-fable.md section 2.2).

A new kit's pack tool used to make the whole pack again when any .py of the tool changed (kit-paths.ps1
Get-PuppetToolHash): 14 minutes a game. Most of them were one stage that a pack-tool change rarely touches: the
Character Select voices (voices.build, 684.5 s of the measured pack, reports/pack-stages.md). Such a stage is kept
here, keyed by ITS OWN inputs only, and used again while none of them changed.

A wrong key is a stale pack, so a stage's key is spelled out, never guessed:
  - `code`: the tool files the stage runs or reads (an explicit list per stage, STAGES below; a test checks that the
    list holds every module those files import);
  - `values`: everything else it depends on, given by the caller (arguments, library versions, the game's zs
    dictionaries);
  - `reads`: every game file the stage read, recorded while it ran (Recorder): name -> SHA-256 of its bytes, or None
    when it was not there. A kept stage is used only when every one of them still hashes the same.
A kept stage that cannot be read, or whose recorded inputs do not match, is never used: the stage runs again.

One zip per stage and key (stored, not compressed): `index.json` (format, stage, key, reads, value) and the files.
The newest KEEP entries of a stage are kept, older ones deleted."""

import hashlib
import json
import os
import zipfile

FORMAT = 1
KEEP = 2
HERE = os.path.dirname(os.path.abspath(__file__))

# Each stage's code (file names in this folder). The voices stage: voices.build and what it imports, and its table.
STAGES = {
    "voices": ("voices.py", "bwav.py", "voice_map.py", "voice_table.json"),
}


def code_hash(names, folder=None):
    """SHA-256 over "<name>:<sha256 of the file>\\n" for the listed files (as build.tool_hash, but only these)."""
    folder = folder or HERE
    text = ""
    for n in sorted(names, key=lambda n: n.encode("utf-8")):
        with open(os.path.join(folder, n), "rb") as f:
            text += f"{n}:{hashlib.sha256(f.read()).hexdigest()}\n"
    return hashlib.sha256(text.encode("utf-8")).hexdigest()


def stage_key(stage, values, folder=None):
    """The key of a stage: its name, FORMAT, its code (STAGES) and the caller's values (JSON, keys sorted)."""
    doc = {"format": FORMAT, "stage": stage, "code": code_hash(STAGES[stage], folder), "values": values}
    return hashlib.sha256(json.dumps(doc, sort_keys=True, separators=(",", ":")).encode("utf-8")).hexdigest()


def _sha(data):
    return None if data is None else hashlib.sha256(data).hexdigest()


class Recorder:
    """A voices.RomfsFiles-like reader that remembers every file read (its name and the SHA-256 of the bytes the
    game file had, None when it was not there): the stage's `reads`."""

    def __init__(self, files, raw=None):
        """`files`: the reader the stage uses (.bars, .stream). `raw(kind, rel)`: the game file's own bytes for that
        read (the compressed archive for .bars), so a lookup can check them without unpacking."""
        self.files, self.raw, self.reads = files, raw, {}

    def _note(self, kind, rel, got):
        data = self.raw(kind, rel) if self.raw else got
        self.reads[f"{kind}:{rel}"] = _sha(data)

    def bars(self, rel):
        got = self.files.bars(rel)
        self._note("bars", rel, got)
        return got

    def stream(self, rel):
        got = self.files.stream(rel)
        self._note("stream", rel, got)
        return got


class StageCache:
    """The kept stages in `root` (a folder of the kit's, kit-paths.ps1 Get-KitPackArgs). `log` says each hit, miss
    and the reason."""

    def __init__(self, root, log=print):
        self.root, self.log = root, log

    def _path(self, stage, key):
        return os.path.join(self.root, stage, key[:32] + ".zip")

    def get(self, stage, key, raw):
        """The kept (value, files) of `stage` for `key`, or None. `raw(kind, rel)` gives a recorded read's bytes
        now (None when the file is gone); one changed, added or removed read = None."""
        path = self._path(stage, key)
        if not os.path.isfile(path):
            self.log(f"stage {stage}: not kept yet for these inputs: made")
            return None
        try:
            with zipfile.ZipFile(path) as z:
                index = json.loads(z.read("index.json"))
                if index.get("format") != FORMAT or index.get("stage") != stage or index.get("key") != key:
                    self.log(f"stage {stage}: the kept one is for other inputs: made again")
                    return None
                for name, sha in index["reads"].items():
                    kind, _, rel = name.partition(":")
                    if _sha(raw(kind, rel)) != sha:
                        self.log(f"stage {stage}: the game file {rel} changed since it was kept: made again")
                        return None
                files = {rel: z.read("files/" + rel) for rel in index["files"]}
        except (OSError, ValueError, KeyError, zipfile.BadZipFile) as e:
            self.log(f"stage {stage}: the kept one could not be read ({e}): made again")
            return None
        os.utime(path)   # (the newest are kept: a used entry counts as new)
        self.log(f"stage {stage}: kept from an earlier pack (its inputs did not change)")
        return index["value"], files

    def put(self, stage, key, reads, value, files):
        """Keep a stage's JSON `value` and its `files` ({rel: bytes}); then only the newest KEEP of the stage. A
        failure only means the stage is made again next time."""
        path = self._path(stage, key)
        tmp = path + ".tmp"
        try:
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with zipfile.ZipFile(tmp, "w", zipfile.ZIP_STORED) as z:
                z.writestr("index.json", json.dumps({"format": FORMAT, "stage": stage, "key": key, "reads": reads,
                                                     "value": value, "files": sorted(files)}))
                for rel in sorted(files):
                    z.writestr("files/" + rel, files[rel])
            os.replace(tmp, path)
        except OSError as e:
            self.log(f"stage {stage}: not kept ({e})")
            try:
                os.remove(tmp)
            except OSError:
                pass
            return
        folder = os.path.dirname(path)
        kept = sorted((os.path.join(folder, n) for n in os.listdir(folder) if n.endswith(".zip")),
                      key=os.path.getmtime, reverse=True)
        for old in kept[KEEP:]:
            try:
                os.remove(old)
            except OSError:
                pass
