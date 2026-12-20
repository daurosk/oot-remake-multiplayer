"""Character Select voices, built on the player's PC from the player's own game files (docs/puppet.md,
"Character voices").

No sound is shipped. For each character, every one of Link's voice clips (Vo_Pl<Age>_*) gets a stand-in cut
from clips the game already has for that character's voice type (voice_table.json). The clips are trimmed,
scaled to Link's loudness, encoded and written into the shape of Link's own clip: an archive
CoopVoice_<Age>_<key>.bars under Link's name hashes, plus a stream file for each clip that Link streams. The
Character Select hook turns a request for Player_<Age> into the list Player_<Age>_V<NN>; the list names our
archive before Link's, so the game finds our clip first. voice_map.check() is the gate: when a rule breaks, no
voice is written, and silent() gives every character a silent archive instead (never Link's clips).
"""
import json
import os
import time
import zlib

try:
    import numpy as np
except ImportError:      # build() needs numpy; silent() does not
    np = None

from . import bwav
from . import voice_map as vm

TABLE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "voice_table.json")
RESOURCE = "Sound/Resource"
STREAM = "Sound/Resource/Stream"
VARIANTS = ("Child", "Adult")
SILENCE_DB = 40.0      # a 10 ms frame this far below the loudest is silence at the ends
PEAK = 32767 * 10 ** (-1 / 20)
FADE_S = 0.02          # fade-out when a clip is cut to the length cap
FADE_IN_S = 0.01       # fade-in when the cut starts inside the clip
PEAK_AT = 0.25         # where in a cut the clip's loudest 10 ms falls (part of the cut's length)


class VoiceError(ValueError):
    pass


class RomfsFiles:
    """The player's game files for build(): archives unpacked, stream files as they are. `reader`: the game as a
    hud.DirReader / hud.NupReader (files(dir), read(rel)) instead of the folder `romfs`: a kit's pack is made from
    the player's .nup, whose sound files a .nup build does not extract (nup-parity-0140)."""

    seen = None   # seen(rel, raw or None) after each read: voice_cache.Recording (row 490) records the inputs

    def __init__(self, romfs, dicts, reader=None):
        self.romfs, self.dicts, self.reader = romfs, dicts, reader

    def _raw(self, rel):
        raw = self._read(rel)
        if self.seen is not None:
            self.seen(rel, raw)
        return raw

    def _read(self, rel):
        if self.reader is not None:
            d, _, name = rel.rpartition("/")
            return self.reader.read(rel) if name in self.reader.files(d) else None
        p = os.path.join(self.romfs, *rel.split("/"))
        if not os.path.isfile(p):
            return None
        with open(p, "rb") as f:
            return f.read()

    def bars(self, rel):
        raw = self._raw(rel + ".zs")
        return None if raw is None else self.dicts.decompress(raw)

    def stream(self, rel):
        return self._raw(rel)


def load_table(path=TABLE):
    with open(path, encoding="utf-8") as f:
        doc = json.load(f)
    if doc.get("format") != 1:
        raise VoiceError(f"{os.path.basename(path)}: format 1 wanted")
    return doc["characters"]


def bank_of(voice):
    """The archive a voice type's clips are in: Custom_X -> NV_USen_Custom_X; enemies, animals and NV_ names as
    they are; any other NPC type X -> NV_X."""
    if voice.startswith("Custom_"):
        return "NV_USen_" + voice
    if voice.startswith(("Enemy_", "Animal_", "NV_")):
        return voice
    return "NV_" + voice


def db(x):
    return 20 * np.log10(max(float(x), 1e-9) / 32768.0)


def trim(x, rate):
    """x without the silence at both ends (10 ms frames more than SILENCE_DB below the loudest)."""
    hop = max(1, rate // 100)
    m = len(x) // hop
    if m < 2:
        return x
    f = np.sqrt((x[:m * hop].astype(np.float64).reshape(m, hop) ** 2).mean(axis=1))
    if f.max() <= 0:
        return x[:hop]
    on = np.nonzero(f >= f.max() * 10 ** (-SILENCE_DB / 20))[0]
    return x[on[0] * hop:min(len(x), (on[-1] + 1) * hop)]


def rms_db(x):
    x = x.astype(np.float64)
    return db(np.sqrt((x * x).mean())) if len(x) else -120.0


def resample(x, rate, to):
    if rate == to or not len(x):
        return x
    n = max(1, int(round(len(x) * to / rate)))
    return np.interp(np.arange(n) * rate / to, np.arange(len(x)), x.astype(np.float64)).astype(np.int16)


def half_db(g):
    """A gain to the nearest 0.5 dB: clips that differ less share one encoded clip."""
    return round(g * 2) / 2


def fit(x, gain_db):
    """x scaled by gain_db, its peaks above -1 dBFS bent down softly (no hard clipping)."""
    y = x.astype(np.float64) * 10 ** (gain_db / 20)
    knee = 0.7 * PEAK
    a = np.abs(y)
    over = a > knee
    a[over] = knee + (PEAK - knee) * np.tanh((a[over] - knee) / (PEAK - knee))
    return (np.sign(y) * a).round().astype(np.int16)


def loudest(x, rate):
    """The middle sample of x's loudest 10 ms frame."""
    hop = max(1, rate // 100)
    m = len(x) // hop
    if m < 1:
        return len(x) // 2
    f = (x[:m * hop].astype(np.float64).reshape(m, hop) ** 2).sum(axis=1)
    return int(np.argmax(f)) * hop + hop // 2


def cut(x, rate, seconds):
    """x cut to `seconds` around its loudest 10 ms: that frame falls PEAK_AT into the cut (or the cut starts at the
    clip's start, or ends at its end). A fade-in when the cut starts inside the clip, a fade-out at its end."""
    n = int(seconds * rate)
    if len(x) <= n:
        return x
    start = min(max(0, loudest(x, rate) - int(PEAK_AT * n)), len(x) - n)
    y = x[start:start + n].astype(np.float64)
    k = min(n, int(FADE_S * rate))
    y[n - k:] *= np.linspace(1, 0, k)
    if start:
        k = min(n, int(FADE_IN_S * rate))
        y[:k] *= np.linspace(0, 1, k)
    return y.astype(np.int16)


class Bank:
    """One archive of the player's game: its clip names and their samples."""

    def __init__(self, files, name):
        self.files, self.name = files, name
        self.data = files.bars(f"{RESOURCE}/{name}.bars")
        self.names = bwav.bars_names(self.data) if self.data is not None else {}

    def samples(self, name):
        _, at = self.names[name]
        if at is None:
            return None, 0
        if bwav.header(self.data, at)["prefetch"]:
            raw = self.files.stream(f"{STREAM}/{name}.bwav")
            if raw is None:
                return None, 0
            return bwav.decode(raw)
        return bwav.decode(self.data, at)


class Voice:
    """A voice type's usable clips: {class: [(name, trimmed samples, rms dB)]}, at Link's rate."""

    def __init__(self, files, voice, rate):
        self.voice = voice
        self.by_class = {}
        bank = Bank(files, bank_of(voice))
        for name in sorted(bank.names):
            c = vm.clip_class(name)
            if c is None:
                continue
            x, r = bank.samples(name)
            if x is None or not len(x):
                continue
            x = trim(resample(x, r, rate), rate)
            self.by_class.setdefault(c, []).append((name, x, rms_db(x)))

    def __bool__(self):
        return bool(self.by_class)


class Link:
    """Link's voice clips for one age: names, BWAV offsets, AMTA blocks, lengths and loudness."""

    def __init__(self, files, age):
        self.age = age
        self.data = files.bars(f"{RESOURCE}/Player_{age}.bars")
        if self.data is None:
            raise VoiceError(f"no {RESOURCE}/Player_{age}.bars")
        self.names = {n: e for n, e in bwav.bars_names(self.data).items()
                      if n.startswith(f"Vo_Pl{age}_") and e[1] is not None}
        bank = Bank.__new__(Bank)
        bank.files, bank.data, bank.names = files, self.data, self.names
        self.length, self.rms = {}, {}
        rates = set()
        for n in self.names:
            x, r = bank.samples(n)
            if x is None:
                raise VoiceError(f"Link's {n} could not be read")
            rates.add(r)
            self.length[n] = len(x) / r
            self.rms[n] = rms_db(trim(x, r))
        if len(rates) != 1:
            raise VoiceError(f"Link's {age} clips have rates {sorted(rates)}")
        self.rate = rates.pop()
        loud = sorted(v for v in self.rms.values() if v > -60)
        self.median_rms = loud[len(loud) // 2] if loud else -20.0
        self.events = {}
        for n in sorted(self.names):
            self.events.setdefault(vm.event_of(n), []).append(n)

    def target(self, event):
        """The loudness a stand-in aims at: the median of Link's clips for the event (near-silent ones left out),
        or Link's median over all his clips."""
        loud = sorted(self.rms[n] for n in self.events[event] if self.rms[n] > -60)
        return loud[len(loud) // 2] if loud else self.median_rms

    def longest(self, event):
        return max(self.length[n] for n in self.events[event])


def _fit(v, c, n, cap, rate):
    """n of voice v's clips of class c that fit the cap, rotated; None when none fits."""
    fits = [k for k in v.by_class.get(c, []) if cap is None or len(k[1]) <= cap * rate]
    return [(v.voice, c) + fits[i % len(fits)] for i in range(n)] if fits else None


def _cut(v, c, n, cap, rate):
    """n of voice v's clips of class c, each cut to the cap around its loudest part, rotated; None when it has none."""
    got = []
    for name, x, _ in v.by_class.get(c, []):
        y = cut(x, rate, cap)
        got.append((v.voice, c, name, y, rms_db(y)))
    return [got[i % len(got)] for i in range(n)] if got else None


def choose(event, voices, n, cap, rate):
    """n (voice, class, name, samples, rms) for one event, rotated to n.
    1. The event's own classes (vm.own(event)), in order: the first voice of the chain with clips of the class that
       fit the cap, else the first voice with any clip of it, every clip cut to the cap around its loudest part.
    2. Else the other classes of prefs(event), voice by voice: the first voice with a fitting clip of one of them,
       else the first with any clip of one of them, cut."""
    own = vm.own(event)
    for c in own:
        for pick in (_fit, _cut):
            for v in voices:
                got = pick(v, c, n, cap, rate)
                if got:
                    return got
    rest = [c for c in vm.prefs(event) if c not in own]
    for pick in (_fit, _cut):
        for v in voices:
            for c in rest:
                got = pick(v, c, n, cap, rate)
                if got:
                    return got
    return []


def stream_code(i):
    """Two characters for a voice archive's stream files: 'V0aPl...' keeps the length of 'Vo_Pl...'. A digit first, so
    a name never matches the mod's own 'V<2 letters>Pl...' files (on a disk that ignores case too). The last code is
    the silent archive's."""
    if i >= 10 * 26 - 1:
        raise VoiceError("too many voice archives")
    return chr(48 + i // 26) + chr(97 + i % 26)


SILENT_CODE = "9z"


def archive_name(age, key):
    """Our archives are CoopVoice_<Age>_..., never the mod's PlayerVoice_<Age>_<voice> (which the kit deletes)."""
    return f"CoopVoice_{age}_{key}"


def silent(files, log=print):
    """A silent stand-in for each of Link's voice clips, per age; needs no numpy. For a character whose voice was not
    made: its list names this archive before Link's, so it says nothing (never Link's voice).
    -> {"files": {rel: bytes}, "archives": {age: archive file name}}. Raises VoiceError without Link's archive."""
    out_files, archives = {}, {}
    for age in VARIANTS:
        data = files.bars(f"{RESOURCE}/Player_{age}.bars")
        if data is None:
            raise VoiceError(f"no {RESOURCE}/Player_{age}.bars")
        assets, streams = [], {}
        for n, (amta, at) in sorted(bwav.bars_names(data).items()):
            if not n.startswith(f"Vo_Pl{age}_") or at is None:
                continue
            head, stream = bwav.clip_bytes(data, 14, (0,) * 16, bytes(8), at)
            if stream is not None:
                sname = streams.get(len(n))
                if sname is None:
                    sname = streams[len(n)] = "V" + SILENT_CODE + n[3:]
                    out_files[f"{STREAM}/{sname}.bwav"] = stream
                amta = bwav.with_amta_name(amta, sname)
            assets.append((zlib.crc32(n.encode("latin1")), amta, head))
        if not assets:
            raise VoiceError(f"no voice clips in {RESOURCE}/Player_{age}.bars")
        archives[age] = archive_name(age, "Silent") + ".bars"
        out_files[f"{RESOURCE}/{archives[age]}"] = bwav.bars_build(assets)
    return {"files": out_files, "archives": archives}


PROGRESS_S = 30   # row 526: one "N of M done" line per finished archive, at most one per this many seconds


GROUP = 12  # archives whose new clips are encoded together (speed-pack-install-0144)
JOBS_MAX = 8
BATCH = 64  # clips per encode batch (bwav.encode_adpcm; also the unit sent to a job process)


def jobs_default():
    """Processes for the clips' encode: half the PC's logical CPUs (the game build runs beside the make), 1 to
    JOBS_MAX. PUPPET_PACK_JOBS=<n> sets it (1: no extra process)."""
    want = os.environ.get("PUPPET_PACK_JOBS", "").strip()
    if want.isdigit():
        return max(1, int(want))
    return max(1, min(JOBS_MAX, (os.cpu_count() or 2) // 2))


def _pool(jobs, log):
    """A process pool of `jobs` for bwav.encode_adpcm, or None (one process)."""
    if jobs <= 1:
        return None
    try:
        from concurrent.futures import ProcessPoolExecutor
        return ProcessPoolExecutor(max_workers=jobs)
    except (ImportError, OSError, ValueError, NotImplementedError) as e:
        log(f"voices: encoding in one process ({e.__class__.__name__}: {e})")
        return None


def _encode(pool, clips, log):
    """bwav.encode_adpcm over the pool in pool[0]; a pool that cannot run (its processes fail to start or die) is
    dropped with one line and the clips are encoded here: the same bytes either way."""
    if pool[0] is not None:
        try:
            return bwav.encode_adpcm(clips, batch=BATCH, pool=pool[0])
        except Exception as e:   # BrokenProcessPool, OSError, a pickling error: never a different result
            log(f"voices: encoding in one process from now on ({e.__class__.__name__}: {e})")
            try:
                pool[0].shutdown(wait=False, cancel_futures=True)
            except Exception:
                pass
            pool[0] = None
    return bwav.encode_adpcm(clips, batch=BATCH)


def build(files, characters, table=None, log=print, resume=None, clock=time.monotonic, jobs=None):
    """The voice files and lists for the characters ({stored number: name}).

    files: .bars(rel) -> the unpacked archive or None; .stream(rel) -> a stream file's bytes or None.
    resume: a voice_cache.Partial (row 526: each archive made is kept there at once, and an archive a stopped make
        already kept is read back instead of made), or None. Link() and Voice() still run for every age, so every
        game file is read (Recording.inputs stays whole) and the result equals an uninterrupted make.
    jobs: processes for the clips' encode (None: jobs_default(); 1: this process only). The bytes are the same for
        any number.
    -> {"files": {rel: bytes} (archives unpacked, streams as they are), "lists": {age: {number: archive}},
        "clips": [vm.Clip]}. Raises VoiceError or ValueError (a broken rule) when no voice may be written."""
    if np is None:
        raise ImportError("numpy is not installed")
    table = load_table() if table is None else table
    links = {a: Link(files, a) for a in VARIANTS}
    # Each character's row; the characters that share a chain and default share an archive.
    keys, chars = {}, []
    for number, name in sorted(characters.items()):
        row = table.get(name)
        if row is None:
            raise VoiceError(f"{name} (#{number}) is not in {os.path.basename(TABLE)}")
        if row.get("link"):
            chars.append(vm.Character(name, (), vm.LINK))
            continue
        chain, default = tuple(row["chain"]), row["default"]
        chars.append(vm.Character(name, chain, default, bool(row.get("creature"))))
        keys.setdefault(chain + (default,), []).append(number)
    wanted = sorted({v for k in keys for v in k})
    out_files, lists, clips = {}, {a: {} for a in VARIANTS}, []
    built, creatures, cache, encoded = set(), set(), {}, {}
    # Row 526: the first make with Character Select takes ~20 min; the window says so and counts up (build.py runs
    # under python -u, so each line shows at once).
    total, done, made_now = len(keys) * len(VARIANTS), 0, 0
    if keys:
        log(f"voices: making {total} voice sets for {len(characters)} characters from your own game. The first time "
            f"takes about 20 minutes (longer on a slow PC); they are kept for later updates. Keep this window open.")
        kept_before = resume.count() if resume is not None else 0
        if kept_before:
            log(f"voices: {min(kept_before, total)} of {total} kept from the start that was stopped")
    t0 = last = clock()
    pool = [_pool(jobs_default() if jobs is None else jobs, log) if keys else None]
    try:
        for age in VARIANTS:
            link = links[age]
            voices = {}
            for v in wanted:
                if (v, link.rate) not in cache:
                    cache[v, link.rate] = Voice(files, v, link.rate)
                voices[v] = cache[v, link.rate]
                if voices[v]:
                    built.add(v)
                if v.startswith(("Enemy_", "Animal_", "NV_Cow")):
                    creatures.add(v)
            ordered = sorted(keys)
            # speed-pack-install-0144: GROUP archives at a time, every new clip of the group is encoded at once, spread
            # over the job processes (the encode is ~90% of the voices' time); then the archives are written in order.
            # Each clip's encode is its own (bwav._encode works row by row), so the bytes equal a one-by-one make.
            for g in range(0, len(ordered), GROUP):
                group, todo = [], []
                for i in range(g, min(g + GROUP, len(ordered))):
                    key = ordered[i]
                    archive = archive_name(age, key[0]) + ("" if sum(k[0] == key[0] for k in keys) == 1 else f"_{i}")
                    got = resume.load(age, i, archive) if resume is not None else None
                    if got is not None:   # (kept by a make that was stopped: the same bytes, read back)
                        group.append((i, key, archive, got, None))
                        continue
                    chain = [voices[v] for v in key if voices[v]]
                    slots = {}
                    for event, names in link.events.items():
                        cap = vm.cap_s(event, link.longest(event))
                        for name, picked in zip(names, choose(event, chain, len(names), cap, link.rate)):
                            slots[name] = picked
                    # Each slot's clip at the gain that meets Link's loudness for the event; one clip at one gain is
                    # encoded once for every archive.
                    order = sorted(slots)
                    for n in order:
                        voice, _, source, x, level = slots[n]
                        gain = half_db(link.target(vm.event_of(n)) - level)
                        k = (age, voice, source, len(x), gain)
                        if k not in encoded:
                            encoded[k] = None
                            todo.append((k, fit(x, gain)))
                    group.append((i, key, archive, None, (slots, order)))
                if todo:
                    for (k, y), cd in zip(todo, _encode(pool, [y for _, y in todo], log)):
                        encoded[k] = (y, cd)
                for i, key, archive, got, made in group:
                    if got is not None:
                        out_files.update(got["files"])
                        clips.extend(vm.Clip(**c) for c in got["clips"])
                        for number in keys[key]:
                            lists[age][number] = archive + ".bars"
                        done += 1
                        continue
                    slots, order = made
                    mine = len(clips)
                    before = set(out_files)
                    code = stream_code(i)
                    assets, streams = [], {}
                    for n in order:
                        voice, _, source, x, level = slots[n]
                        y, (coefs, data) = encoded[(age, voice, source, len(x),
                                                    half_db(link.target(vm.event_of(n)) - level))]
                        amta, at = link.names[n]
                        head, stream = bwav.clip_bytes(link.data, len(y), coefs, data, at)
                        if stream is not None:
                            # One stream file for equal clips whose names have the same length (the AMTA keeps its
                            # size).
                            same = zlib.crc32(stream), len(stream), len(n)
                            sname = streams.get(same)
                            if sname is None:
                                sname = streams[same] = "V" + code + n[3:]
                                out_files[f"{STREAM}/{sname}.bwav"] = stream
                            amta = bwav.with_amta_name(amta, sname)
                        assets.append((zlib.crc32(n.encode("latin1")), amta, head))
                        ev = vm.event_of(n)
                        clips.append(vm.Clip(archive, age, n, source, len(y) / link.rate, link.longest(ev), rms_db(y),
                                             link.target(ev)))
                    out_files[f"{RESOURCE}/{archive}.bars"] = bwav.bars_build(assets)
                    for number in keys[key]:
                        lists[age][number] = archive + ".bars"
                    if resume is not None:
                        resume.save(age, i, archive, {r: out_files[r] for r in out_files if r not in before},
                                    clips[mine:])
                    done, made_now = done + 1, made_now + 1
                    now = clock()
                    if now - last >= PROGRESS_S and done < total:   # (row 489 + 526: a long step never looks hung)
                        last = now
                        left = (now - t0) / made_now * (total - done)
                        log(f"voices: {done} of {total} done ({int((now - t0) // 60)} min, about "
                            f"{max(1, round(left / 60))} min left)")
            log(f"voices: {age}: {len(keys)} voice archives, {len(link.names)} of Link's clips each")
    finally:
        if pool[0] is not None:
            pool[0].shutdown(wait=True, cancel_futures=True)
    link_names = {a: set(links[a].names) for a in VARIANTS}
    vm.check(chars, built, creatures, clips, link_names)
    return {"files": out_files, "lists": lists, "clips": clips}


def list_entry(base, archive):
    """A Player_<Age>_V<NN> list: the voice archive first, then the game's own Player_<Age> list."""
    entry = {k: list(v) if isinstance(v, list) else v for k, v in base.items()}
    entry["Bars"] = [archive] + [b for b in base.get("Bars", []) if b != archive]
    return entry
