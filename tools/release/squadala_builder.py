"""The Squadala builder's release files (design-longshot4-install, phase I2): what CI's squadala-builder workflow runs
around Longshot's own packaging, and the rules the kit's installer (scripts/longshot-delta.ps1) keeps the same way.

The Squadala builder is Longshot's own release program (longshot-builder) made from hookshot/PIN-v4's commit with
hookshot/patches-v4 applied, packaged as Longshot's release job packages it (longshot-packager release sources
--reuse, then attach: Longshot's docs/dev/reference/releases.md), so every pack member our patches do not change is
the stock release's bytes. A player who has the stock program gets only a zstd delta from it.

    python -I tools/release/squadala_builder.py bases --pin hookshot/PIN-v4 [--platform P]
    python -I tools/release/squadala_builder.py fetch-base --pin hookshot/PIN-v4 --platform P --out DIR [--all]
    python -I tools/release/squadala_builder.py pack FILE --out PACK
    python -I tools/release/squadala_builder.py check-zstd PACK [--zstd ZSTD]
    python -I tools/release/squadala_builder.py released FILE --sha256 HEX --out OUT
    python -I tools/release/squadala_builder.py windowed IN --out OUT
    python -I tools/release/squadala_builder.py delta --base B --full F --out D [--zstd ZSTD]
    python -I tools/release/squadala_builder.py apply --base B --delta D --sha256 HEX --out O [--zstd ZSTD]
    python -I tools/release/squadala_builder.py manifest --pin hookshot/PIN-v4 --version V --platform P --full F
                                                     --deltas DIR --release-url URL --out JSON [--extra-bases TXT]
    python -I tools/release/squadala_builder.py prior --repo OWNER/NAME --platform P --last N --not-version V --out DIR
    python -I tools/release/squadala_builder.py release-action --assets JSON [--list JSON]
    python -I tools/release/squadala_builder.py train-of --list JSON
    python -I tools/release/squadala_builder.py relist --list JSON --files DIR --pin hookshot/PIN-v4 --train HEX
                                                   --version V --release-url URL --out DIR
    python -I tools/release/squadala_builder.py zstd-pin --pin hookshot/PIN-v4 [--platform windows-x64]
    python -I tools/release/squadala_builder.py shaders --from STOCK_TREE --to CHECKOUT

- `bases`: PIN-v4's bases= list (the Longshot releases a delta is made from), one `<platform> <tag> <sha256> <file>`
  a line.
- `fetch-base`: a base's full file from Longshot's forge (its CDN first, as Longshot's own fetch asks), checked by
  PIN-v4's SHA-256; the first base of the platform (the one the build reuses), or every one with --all.
- `pack`: the pack a release program carries, cut from its end (Longshot's build-driver sources.rs trailer), its
  SHA-256 checked: what `release sources --reuse` takes unchanged members from.
- `check-zstd`: whether this PC's zstd is the one the base's pack was made with (a member's reuse key is the SHA-256
  of the zstd program's -V and of its raw bytes, sources.rs member_key): with another zstd no member is reused and the
  delta is large, so CI stops here and says which zstd it needs.
- `released`: a program as released: a Windows program made windowed (PE subsystem 2) back to the console one (3)
  when that is what gives --sha256 (Longshot's release crate install.rs as_released); exit 1 when neither does.
- `windowed`: a Windows program made windowed (subsystem 2), as Longshot's fetch installs it (release::swap::windowed).
- `delta`: `zstd --patch-from=<base> --long=31 -19`, then decoded again (`zstd -d --long=31 --patch-from`) and
  compared with the full file whole.
- `apply`: what the installer does: the delta decoded on the base, its SHA-256 checked against --sha256; with --zstd
  the kit's own zstd (CI's check that the kit decodes what CI encoded).
- `manifest`: squadala-builders.json, the kit's one list of what it may download: per platform the full file's
  name, size and SHA-256 and, per base SHA-256 (PIN-v4's bases=), the delta's. A platform already in --out is kept.
  --extra-bases: `prior`'s lines; their deltas are listed the same way, base `squadala-<version>` (row bs-14).
- `prior` (row bs-14, design-build-seconds-0144 3.12): the full programs of the last N published Squadala releases
  (tags vX.Y.Z, not drafts or prereleases, highest first, never --not-version), each from its own squadala-builders.json
  and checked by its SHA-256, into --out; DIR/prior.txt and stdout get one `<platform> squadala-<version> <sha256>
  <file>` a line. Best effort: a release it cannot read is skipped with a warning and the exit status stays 0, so a
  player whose program has no delta simply gets today's (the stock delta or the whole file).
- `release-action`: what the tag's run may do with its release (never replace a file of it): prints `upload` (no builder
  file there) or `keep` (the whole set its own squadala-builders.json names, sizes and SHA-256 equal); else exit 1.
- `train-of`: the patch train a list was built from ("train": SHA-256 of the program's inputs + the build recipe, the
  workflow's scope job), or an empty line for a list made before row bs-6.
- `relist`: the reuse of a set built before from the same train (row bs-6, design-build-seconds-0144 3.6): every file the
  merged --list names is checked in --files (size + SHA-256), copied to --out/<platform>/ under this --version's names
  with a one-platform list each (as the build job leaves them). The bytes stay the ones built and tested before, so a
  player whose program has that SHA-256 updates co-op files only. A list of another train or PIN-v4, or a file that is
  not the listed one, fails (the workflow then builds).
- `zstd-pin`: PIN-v4's zstd line for a platform as `<url> <sha256> <path in zip>`.
- `shaders`: the base release's compiled shaders (gen/shaders/ and every `out` its STAMP names, from the stock pack
  unpacked) into the checkout, which tracks none of them (build-driver sources.rs generated_shaders): patches-v4 change
  no shader source, so these are the bytes compiling them again gives (a changed source fails the build loudly:
  shaders_out_of_date), and the pack's tree/gen member stays the stock one.

Python's standard library only; exit status 0 done, 1 failed, 2 a command line it does not take.
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import urllib.request

# Longshot's build-driver sources.rs: the trailer a release program ends with, and a member's reuse key.
TRAILER_MAGIC = b"LSPKEND\n"
TRAILER_VERSION = 1
TRAILER_LEN = 64
PACK_MAGIC = b"LSPAK02\n"
KEY_FRAME_MAGIC = 0x184D2A5E
KEY_FRAME_LEN = 40
MEMBER_ZSTD = ["-19", "-T1", "-q", "-c", "--check"]
RSYNCABLE_MEMBER = "tree/longshot-rs"
RSYNCABLE_ZSTD = ["--rsyncable", "-B256KB"]

# The delta's zstd arguments: --long=31 lets a match reach the whole base (Longshot's full file is ~160 MB); a delta
# made with it is refused by a decoder not given --long=31 too (design-longshot4-install I2).
DELTA_ENCODE = ["-19", "--long=31", "-q", "-f"]
DELTA_DECODE = ["-d", "--long=31", "-q", "-f"]

PLATFORMS = ("windows-x64", "linux-x64")
# (bs-14) Our own releases: their list and files are on GitHub, builders-<version> (or the v-tag release up to 0.14.0).
GITHUB_RELEASES_API = "https://api.github.com/repos/%s/releases?per_page=100"
GITHUB_FILES = "https://github.com/%s/releases/download/"
RELEASE_TAG = re.compile(r"v(\d+)\.(\d+)\.(\d+)")
PRIOR_TAG = re.compile(r"squadala-[0-9A-Za-z._-]+")
FORGE_FILES = ("https://git-cdn.magicbean.dev/MagicBeanDev/Longshot/releases/download/",
               "https://git.magicbean.dev/MagicBeanDev/Longshot/releases/download/")


class Fail(Exception):
    pass


def sha256_bytes(b):
    return hashlib.sha256(b).hexdigest()


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def read_pin(path):
    """PIN-v4 as a dict of its key=value lines (comments and blank lines skipped)."""
    pin = {}
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.strip()
            if not line or line.startswith("#") or "=" not in line:
                continue
            k, v = line.split("=", 1)
            pin[k.strip()] = v.strip()
    return pin


def release_file(tag, platform):
    """Longshot's name for a release's full file (releases.md: the release files' names)."""
    if platform not in PLATFORMS:
        raise Fail("unknown platform %s" % platform)
    return "longshot-builder-%s-%s%s" % (tag, platform, ".exe" if platform == "windows-x64" else "")


def bases(pin, platform=None):
    """PIN-v4's bases=: [(platform, tag, sha256, file)], in the pin's order."""
    out = []
    for item in pin.get("bases", "").split():
        parts = item.split("/")
        if len(parts) != 3 or parts[0] not in PLATFORMS or len(parts[2]) != 64:
            raise Fail("PIN-v4 bases=: %r is not <platform>/<tag>/<sha256>" % item)
        try:
            int(parts[2], 16)
        except ValueError:
            raise Fail("PIN-v4 bases=: %r: the SHA-256 is not hex" % item)
        if platform is None or parts[0] == platform:
            out.append((parts[0], parts[1], parts[2].lower(), release_file(parts[1], parts[0])))
    if not out:
        raise Fail("PIN-v4 has no base for %s" % (platform or "any platform"))
    tag = pin.get("tag")
    first = {}
    for b in out:
        first.setdefault(b[0], b)
    for p, b in first.items():
        if tag and b[1] != tag:
            raise Fail("PIN-v4: the first %s base is %s, not tag=%s (the build reuses its pack)" % (p, b[1], tag))
    return out


def zstd_pin(pin, platform="windows-x64"):
    v = pin.get("zstd-" + platform, "").split()
    if len(v) != 4 or v[1] != "sha256" or len(v[2]) != 64:
        raise Fail("PIN-v4 has no zstd-%s=<url> sha256 <hex> <path in zip>" % platform)
    return v[0], v[2].lower(), v[3]


# ---- the pack a release program carries ----

def carried_pack(data):
    """The pack at the end of a release program's bytes, its SHA-256 checked (sources.rs: trailer, find_pack)."""
    if len(data) < TRAILER_LEN or data[-TRAILER_LEN:][:8] != TRAILER_MAGIC:
        raise Fail("no pack trailer: not a Longshot release program")
    t = data[-TRAILER_LEN:]
    (version,) = struct.unpack_from("<I", t, 8)
    if version != TRAILER_VERSION:
        raise Fail("pack trailer version %d, not %d" % (version, TRAILER_VERSION))
    off, ln = struct.unpack_from("<QQ", t, 16)
    if off + ln != len(data) - TRAILER_LEN:
        raise Fail("the pack does not end where the trailer starts")
    pack = data[off:off + ln]
    if hashlib.sha256(pack).digest() != t[32:64]:
        raise Fail("the pack's SHA-256 is not the trailer's (a damaged file)")
    if pack[:8] != PACK_MAGIC:
        raise Fail("the pack's magic is %r, not %r" % (pack[:8], PACK_MAGIC))
    return pack


def pack_members(pack):
    """[(name, bytes)] of a pack, in its table's order."""
    (n,) = struct.unpack_from("<I", pack, 8)
    i, out = 12, []
    for _ in range(n):
        (ln,) = struct.unpack_from("<H", pack, i)
        i += 2
        name = pack[i:i + ln].decode("utf-8")
        i += ln
        off, size = struct.unpack_from("<QQ", pack, i)
        i += 16
        digest = pack[i:i + 32]
        i += 32
        body = pack[off:off + size]
        if hashlib.sha256(body).digest() != digest:
            raise Fail("pack member %s: SHA-256 differs from its table" % name)
        out.append((name, body))
    return out


def member_args(name):
    return MEMBER_ZSTD + (RSYNCABLE_ZSTD if name == RSYNCABLE_MEMBER else [])


def member_key(raw, zstd_version, name):
    """sources.rs member_key(raw, member_settings(version, name))."""
    settings = "%s; %s" % (zstd_version, " ".join(member_args(name)))
    h = hashlib.sha256()
    h.update(b"longshot pack member key 1\0")
    h.update(settings.encode("utf-8"))
    h.update(b"\0")
    h.update(hashlib.sha256(raw).digest())
    return h.digest()


def stored_key(body):
    if len(body) < KEY_FRAME_LEN:
        return None
    magic, size = struct.unpack_from("<II", body, len(body) - KEY_FRAME_LEN)
    if magic != KEY_FRAME_MAGIC or size != 32:
        return None
    return body[-32:]


# ---- Windows programs: console <-> windowed (release::swap::set_subsystem) ----

def set_subsystem(exe, to):
    """exe (a bytearray) with its PE subsystem set to `to`; the subsystem it had (2 or 3)."""
    if exe[:2] != b"MZ" or len(exe) < 0x40:
        raise Fail("the Windows program is not a PE image")
    (pe,) = struct.unpack_from("<I", exe, 0x3C)
    if exe[pe:pe + 4] != b"PE\0\0":
        raise Fail("the Windows program is not a PE image")
    optional, subsystem = pe + 24, pe + 24 + 68
    if len(exe) < subsystem + 2:
        raise Fail("the Windows program has no optional header")
    (magic,) = struct.unpack_from("<H", exe, optional)
    if magic not in (0x10B, 0x20B):
        raise Fail("the Windows program has no optional header")
    (was,) = struct.unpack_from("<H", exe, subsystem)
    if was not in (2, 3):
        raise Fail("the Windows program's subsystem is %d, not a console's or a window's" % was)
    struct.pack_into("<H", exe, subsystem, to)
    return was


def as_released(data, sha256):
    """A program's bytes as the full file released (install.rs as_released); Fail when it is not that file."""
    if sha256_bytes(data) == sha256:
        return bytes(data)
    b = bytearray(data)
    try:
        if set_subsystem(b, 3) == 2 and sha256_bytes(b) == sha256:
            return bytes(b)
    except Fail:
        pass
    raise Fail("the program is not the file whose SHA-256 is %s" % sha256)


# ---- zstd ----

def zstd_program(given=None):
    z = given or shutil.which("zstd")
    if not z:
        raise Fail("no zstd program (give --zstd)")
    return z


def zstd_version(z):
    r = subprocess.run([z, "-V"], capture_output=True, text=True)
    v = r.stdout.strip()
    if r.returncode or not v:
        raise Fail("%s -V said no version" % z)
    return v


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        raise Fail("%s: exit %d: %s" % (" ".join(cmd), r.returncode, (r.stderr or r.stdout).strip()[-400:]))


def make_delta(z, base, full, out):
    run([z] + DELTA_ENCODE + ["--patch-from=" + base, full, "-o", out])


def apply_delta(z, base, delta, out):
    run([z] + DELTA_DECODE + ["--patch-from=" + base, delta, "-o", out])


# ---- commands ----

def cmd_bases(a):
    for b in bases(read_pin(a.pin), a.platform):
        print(" ".join(b))


def download(urls, out, sha256):
    last = "no URL"
    for url in urls:
        part = out + ".part"
        try:
            req = urllib.request.Request(url, headers={"User-Agent": "squadala-builder-ci"})
            with urllib.request.urlopen(req, timeout=120) as r, open(part, "wb") as f:
                shutil.copyfileobj(r, f, 1 << 20)
        except OSError as e:
            last = "%s: %s" % (url, e)
            continue
        got = sha256_file(part)
        if got != sha256:
            last = "%s: SHA-256 %s, not %s" % (url, got, sha256)
            os.remove(part)
            continue
        os.replace(part, out)
        return url
    raise Fail("could not download %s (%s)" % (os.path.basename(out), last))


def cmd_fetch_base(a):
    os.makedirs(a.out, exist_ok=True)
    want = bases(read_pin(a.pin), a.platform)
    for platform, tag, sha, name in (want if a.all else want[:1]):
        out = os.path.join(a.out, name)
        if os.path.isfile(out) and sha256_file(out) == sha:
            print(out)
            continue
        download([u + tag + "/" + name for u in FORGE_FILES], out, sha)
        print(out)


def cmd_pack(a):
    with open(a.file, "rb") as f:
        pack = carried_pack(f.read())
    with open(a.out, "wb") as f:
        f.write(pack)
    print("%s: %d bytes, %d members" % (a.out, len(pack), len(pack_members(pack))))


def cmd_check_zstd(a):
    z = zstd_program(a.zstd)
    version = zstd_version(z)
    with open(a.pack, "rb") as f:
        pack = f.read()
    keyed = [(n, b) for n, b in pack_members(pack) if stored_key(b)]
    if not keyed:
        raise Fail("the pack's members carry no reuse key: nothing can be reused")
    name, body = min(keyed, key=lambda m: len(m[1]))
    with tempfile.TemporaryDirectory() as t:
        src, raw = os.path.join(t, "m.zst"), os.path.join(t, "m")
        with open(src, "wb") as f:
            f.write(body)
        run([z, "-d", "-q", "-f", src, "-o", raw])
        with open(raw, "rb") as f:
            data = f.read()
    if member_key(data, version, name) != stored_key(body):
        raise Fail("this zstd (%s) is not the one the base's pack was made with: no member would be reused "
                   "(member %s's key differs); install the zstd the base release used" % (version, name))
    print("zstd %s: the base's members are reusable (checked on %s)" % (version, name))


def cmd_released(a):
    with open(a.file, "rb") as f:
        data = as_released(f.read(), a.sha256.lower())
    with open(a.out, "wb") as f:
        f.write(data)
    print("%s: the released file, sha256 %s" % (a.out, a.sha256.lower()))


def cmd_windowed(a):
    with open(a.file, "rb") as f:
        b = bytearray(f.read())
    set_subsystem(b, 2)
    with open(a.out, "wb") as f:
        f.write(b)
    print(a.out)


def cmd_delta(a):
    z = zstd_program(a.zstd)
    make_delta(z, a.base, a.full, a.out)
    with tempfile.TemporaryDirectory() as t:
        back = os.path.join(t, "full")
        apply_delta(z, a.base, a.out, back)
        if sha256_file(back) != sha256_file(a.full):
            raise Fail("the delta does not decode to the full file")
    print("delta %s: %d bytes (full %d, base %d)" % (a.out, os.path.getsize(a.out), os.path.getsize(a.full),
                                                    os.path.getsize(a.base)))


def cmd_apply(a):
    z = zstd_program(a.zstd)
    part = a.out + ".part"
    apply_delta(z, a.base, a.delta, part)
    got = sha256_file(part)
    if got != a.sha256.lower():
        os.remove(part)
        raise Fail("the delta gave SHA-256 %s, not %s" % (got, a.sha256.lower()))
    os.replace(part, a.out)
    print("%s: sha256 %s" % (a.out, got))


def full_name(version, platform):
    return "squadala-builder-%s-%s%s" % (version, platform, ".exe" if platform == "windows-x64" else "")


def delta_name(version, platform, base_tag):
    return "squadala-builder-%s-%s-from-%s.zst" % (version, platform, base_tag)


def extra_bases(path, platform):
    """`prior`'s lines (platform, squadala-<version>, sha256, file) for one platform; [] without a file."""
    out = []
    if not path:
        return out
    with open(path, encoding="utf-8") as f:
        for line in f.read().splitlines():
            if not line.strip():
                continue
            parts = line.split()
            if (len(parts) != 4 or parts[0] not in PLATFORMS or not PRIOR_TAG.fullmatch(parts[1])
                    or not re.fullmatch(r"[0-9a-f]{64}", parts[2]) or "/" in parts[3] or "\\" in parts[3]):
                raise Fail("%s: %r is not '<platform> squadala-<version> <sha256> <file>'" % (path, line))
            if parts[0] == platform:
                out.append(tuple(parts))
    return out


def cmd_manifest(a):
    pin = read_pin(a.pin)
    full = {"name": os.path.basename(a.full), "size": os.path.getsize(a.full), "sha256": sha256_file(a.full)}
    if full["name"] != full_name(a.version, a.platform):
        raise Fail("the full file is named %s, not %s" % (full["name"], full_name(a.version, a.platform)))
    deltas = {}
    for platform, tag, sha, _ in bases(pin, a.platform):
        path = os.path.join(a.deltas, delta_name(a.version, platform, tag))
        if not os.path.isfile(path):
            print("::warning::no delta from %s (%s): players with it download the full file" % (tag, path))
            continue
        deltas[sha] = {"base": tag, "name": os.path.basename(path), "size": os.path.getsize(path),
                       "sha256": sha256_file(path)}
    # (bs-14) deltas from our own last releases' programs: a player who has one downloads only what changed
    for platform, tag, sha, _ in extra_bases(a.extra_bases, a.platform):
        path = os.path.join(a.deltas, delta_name(a.version, platform, tag))
        if sha == full["sha256"] or sha in deltas:
            continue
        if not os.path.isfile(path):
            print("::notice::no delta from %s (%s): players with it get the stock delta or the full file" % (tag, path))
            continue
        deltas[sha] = {"base": tag, "name": os.path.basename(path), "size": os.path.getsize(path),
                       "sha256": sha256_file(path)}
    m = {}
    if os.path.isfile(a.out):
        with open(a.out, encoding="utf-8") as f:
            m = json.load(f)
        if m.get("version") != a.version:
            m = {}
    m.update({"v": 1, "version": a.version, "url": a.release_url.rstrip("/") + "/",
              "longshot": {"tag": pin.get("tag", ""), "commit": pin.get("commit", "")},
              "decode": DELTA_DECODE[:2]})
    if a.train:
        # (row bs-6: the workflow's train key; a later run of the same train reuses this set, relist)
        if not re.fullmatch(r"[0-9a-f]{64}", a.train):
            raise Fail("--train is no SHA-256 (the workflow's scope job, outputs.train): %r" % a.train)
        m["train"] = a.train
    if a.squadala_ui:
        # (tools/squadala_ui_mod.py --stamp of the mod copied into this build's tree: the kit checks it, owner5b 5a)
        if not re.fullmatch(r"[0-9a-f]{64}", a.squadala_ui):
            raise Fail("--squadala-ui is no SHA-256 (tools/squadala_ui_mod.py --stamp): %r" % a.squadala_ui)
        m["squadala_ui"] = a.squadala_ui
    m.setdefault("platforms", {})[a.platform] = {
        "program": "Longshot.exe" if a.platform == "windows-x64" else "Longshot",
        "full": full, "deltas": deltas}
    with open(a.out, "w", encoding="utf-8", newline="\n") as f:
        json.dump(m, f, indent=1, sort_keys=True)
        f.write("\n")
    print("%s: %s full %d bytes; %s" % (a.out, a.platform, full["size"], ", ".join(
        "delta from %s %d bytes" % (d["base"], d["size"]) for d in deltas.values()) or "no delta"))


def release_action(assets, listed):
    """What a tag's run may do with its release: "upload" when it has no builder file, "keep" when it has the whole
    set its own list names. assets: gh's `release view --json assets`; listed: that release's squadala-builders.json
    (None when it has none). Anything between fails: the kits carry the release's list, so a file is never replaced."""
    have = {x["name"]: x for x in assets if x["name"].startswith("squadala-builder")}
    if not have:
        return "upload"
    if listed is None:
        raise Fail("the release has builder files but no squadala-builders.json: %s" % ", ".join(sorted(have)))
    bad = []
    for plat in listed["platforms"].values():
        for want in [plat["full"]] + list(plat["deltas"].values()):
            got = have.get(want["name"])
            if got is None:
                bad.append("%s is missing" % want["name"])
            elif got["size"] != want["size"] or got.get("digest") not in (None, "", "sha256:" + want["sha256"]):
                bad.append("%s is not the listed file" % want["name"])
    if bad:
        raise Fail("the release does not match its own squadala-builders.json: %s" % "; ".join(bad))
    return "keep"


def cmd_release_action(a):
    with open(a.assets, encoding="utf-8") as f:
        assets = json.load(f)["assets"]
    listed = None
    if a.list and os.path.exists(a.list):
        with open(a.list, encoding="utf-8") as f:
            listed = json.load(f)
    print(release_action(assets, listed))


def train_of(listed):
    t = listed.get("train", "") if isinstance(listed, dict) else ""
    return t if isinstance(t, str) and re.fullmatch(r"[0-9a-f]{64}", t) else ""


def cmd_train_of(a):
    with open(a.list, encoding="utf-8") as f:
        print(train_of(json.load(f)))


FILE_NAME = re.compile(r"squadala-builder-[A-Za-z0-9._-]+")


def relist(listed, files, out, version, release_url, train, pin):
    """The set of an earlier run of the same train under this version's names (cmd_relist). Returns the platforms."""
    if not re.fullmatch(r"[0-9a-f]{64}", train or ""):
        raise Fail("--train is no SHA-256: %r" % train)
    if not re.fullmatch(r"[A-Za-z0-9._-]+", version or ""):
        raise Fail("version %r is not [A-Za-z0-9._-]" % version)
    if listed.get("v") != 1 or train_of(listed) != train:
        raise Fail("the list is of train %r, not %s" % (listed.get("train"), train))
    want_ls = {"tag": pin.get("tag", ""), "commit": pin.get("commit", "")}
    if listed.get("longshot") != want_ls:
        raise Fail("the list is made from Longshot %r, PIN-v4 names %r" % (listed.get("longshot"), want_ls))
    if listed.get("decode") != DELTA_DECODE[:2]:
        raise Fail("the list's decode %r is not %r" % (listed.get("decode"), DELTA_DECODE[:2]))
    plats = listed.get("platforms") or {}
    if sorted(plats) != sorted(PLATFORMS):
        raise Fail("the list has platforms %s, not %s" % (sorted(plats), sorted(PLATFORMS)))
    plan = []
    for platform in PLATFORMS:
        p = plats[platform]
        entries = [(p["full"], full_name(version, platform))]
        for sha, d in sorted((p.get("deltas") or {}).items()):
            if not re.fullmatch(r"[0-9a-f]{64}", sha) or not re.fullmatch(r"[A-Za-z0-9._+-]+", d.get("base", "")):
                raise Fail("odd delta entry %r in the list" % d)
            entries.append((d, delta_name(version, platform, d["base"])))
        for f, new in entries:
            name = f.get("name", "")
            if not FILE_NAME.fullmatch(name):
                raise Fail("odd file name %r in the list" % name)
            path = os.path.join(files, name)
            if not os.path.isfile(path):
                raise Fail("%s is listed but not in %s" % (name, files))
            if os.path.getsize(path) != f.get("size") or sha256_file(path) != f.get("sha256"):
                raise Fail("%s is not the listed file (size or SHA-256)" % name)
        plan.append((platform, p, entries))
    if os.path.exists(out) and os.listdir(out):
        raise Fail("%s is not empty" % out)
    for platform, p, entries in plan:
        d = os.path.join(out, platform)
        os.makedirs(d, exist_ok=True)
        renamed = {}
        for f, new in entries:
            src, dst = os.path.join(files, f["name"]), os.path.join(d, new)
            try:
                os.link(src, dst)
            except OSError:
                shutil.copyfile(src, dst)
            renamed[id(f)] = dict(f, name=new)
        m = {"v": 1, "version": version, "url": release_url.rstrip("/") + "/", "longshot": listed["longshot"],
             "decode": listed["decode"], "train": train,
             "built_as": listed.get("built_as") or listed.get("version", ""),
             "platforms": {platform: dict(p, full=renamed[id(p["full"])],
                                          deltas={s: renamed[id(x)] for s, x in (p.get("deltas") or {}).items()})}}
        if listed.get("squadala_ui"):
            m["squadala_ui"] = listed["squadala_ui"]
        with open(os.path.join(d, "squadala-builders.json"), "w", encoding="utf-8", newline="\n") as fh:
            json.dump(m, fh, indent=1, sort_keys=True)
            fh.write("\n")
    return [x[0] for x in plan]


def cmd_relist(a):
    with open(a.list, encoding="utf-8") as f:
        listed = json.load(f)
    plats = relist(listed, a.files, a.out, a.version, a.release_url, a.train, read_pin(a.pin))
    print("relist: the set built as %s (train %s) is now %s's: %s" % (
        listed.get("built_as") or listed.get("version"), a.train[:12], a.version, ", ".join(plats)))
def fetch_json(url, token=""):
    req = urllib.request.Request(url, headers={"User-Agent": "squadala-builder-ci", "Accept": "application/json"})
    if token:
        # (never sent on to a redirect's host)
        req.add_unredirected_header("Authorization", "Bearer " + token)
    with urllib.request.urlopen(req, timeout=60) as r:
        return json.loads(r.read(16 << 20).decode("utf-8"))


def published(releases, not_version, last):
    """The versions of the last `last` published releases: vX.Y.Z, no draft or prerelease, highest first."""
    seen = {}
    for r in releases:
        m = RELEASE_TAG.fullmatch(str(r.get("tag_name", "")))
        if not m or r.get("draft") or r.get("prerelease"):
            continue
        v = r["tag_name"][1:]
        if v != not_version:
            seen[v] = tuple(int(x) for x in m.groups())
    return sorted(seen, key=seen.get, reverse=True)[:max(0, last)]


def prior_full(repo, version, platform):
    """(url, name, sha256) of release `version`'s full program for `platform`, from its own squadala-builders.json."""
    files = GITHUB_FILES % repo
    m, last = None, "no list"
    for rel in ("builders-" + version, "v" + version):
        try:
            m = fetch_json(files + rel + "/squadala-builders.json")
        except (OSError, ValueError) as e:
            last = "%s: %s" % (rel, e)
            m = None
            continue
        break
    if m is None:
        raise Fail("no squadala-builders.json (%s)" % last)
    if m.get("version") != version:
        raise Fail("its squadala-builders.json is for %r" % m.get("version"))
    full = ((m.get("platforms") or {}).get(platform) or {}).get("full") or {}
    url, name, sha = str(m.get("url", "")), str(full.get("name", "")), str(full.get("sha256", "")).lower()
    if not url.startswith(files) or name != full_name(version, platform) or not re.fullmatch(r"[0-9a-f]{64}", sha):
        raise Fail("its squadala-builders.json has no %s program this run takes" % platform)
    return url.rstrip("/") + "/", name, sha


def cmd_prior(a):
    os.makedirs(a.out, exist_ok=True)
    token = os.environ.get("GH_TOKEN", "")
    lines = []
    try:
        versions = published(fetch_json(GITHUB_RELEASES_API % a.repo, token), a.not_version, a.last)
    except (OSError, ValueError) as e:
        print("::warning::prior: the release list could not be read (%s): no deltas from earlier Squadala programs" % e,
              file=sys.stderr)
        versions = []
    for v in versions:
        try:
            url, name, sha = prior_full(a.repo, v, a.platform)
            out = os.path.join(a.out, name)
            if not (os.path.isfile(out) and sha256_file(out) == sha):
                download([url + name], out, sha)
        except (Fail, OSError) as e:
            print("::warning::prior: Squadala %s (%s) skipped: %s" % (v, a.platform, e), file=sys.stderr)
            continue
        lines.append("%s squadala-%s %s %s" % (a.platform, v, sha, name))
    with open(os.path.join(a.out, "prior.txt"), "w", encoding="utf-8", newline="\n") as f:
        f.write("".join(l + "\n" for l in lines))
    for l in lines:
        print(l)


def cmd_zstd_pin(a):
    print(" ".join(zstd_pin(read_pin(a.pin), a.platform)))


def cmd_shaders(a):
    stamp = os.path.join(a.src, "gen", "shaders", "STAMP")
    if not os.path.isfile(stamp):
        raise Fail("%s: no gen/shaders/STAMP in the stock tree" % a.src)
    with open(stamp, encoding="utf-8") as f:
        outs = [l[5:] for l in f.read().splitlines() if l.startswith("out  ")]
    shutil.copytree(os.path.join(a.src, "gen", "shaders"), os.path.join(a.to, "gen", "shaders"), dirs_exist_ok=True)
    copied = 0
    for rel in outs:
        if any(p in ("", ".", "..") for p in rel.split("/")):
            raise Fail("STAMP names %r, not a path in the tree" % rel)
        src, dst = os.path.join(a.src, *rel.split("/")), os.path.join(a.to, *rel.split("/"))
        if not os.path.isfile(src):
            raise Fail("the stock tree has no %s (its STAMP names it)" % rel)
        if not os.path.isfile(dst):
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copy2(src, dst)
            copied += 1
    print("shaders: gen/shaders and %d of %d STAMP outputs copied from the stock tree" % (copied, len(outs)))


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    s = p.add_subparsers(dest="what", required=True)
    c = s.add_parser("bases")
    c.add_argument("--pin", required=True)
    c.add_argument("--platform", choices=PLATFORMS)
    c.set_defaults(fn=cmd_bases)
    c = s.add_parser("fetch-base")
    c.add_argument("--pin", required=True)
    c.add_argument("--platform", choices=PLATFORMS, required=True)
    c.add_argument("--out", required=True)
    c.add_argument("--all", action="store_true")
    c.set_defaults(fn=cmd_fetch_base)
    c = s.add_parser("pack")
    c.add_argument("file")
    c.add_argument("--out", required=True)
    c.set_defaults(fn=cmd_pack)
    c = s.add_parser("check-zstd")
    c.add_argument("pack")
    c.add_argument("--zstd")
    c.set_defaults(fn=cmd_check_zstd)
    c = s.add_parser("released")
    c.add_argument("file")
    c.add_argument("--sha256", required=True)
    c.add_argument("--out", required=True)
    c.set_defaults(fn=cmd_released)
    c = s.add_parser("windowed")
    c.add_argument("file")
    c.add_argument("--out", required=True)
    c.set_defaults(fn=cmd_windowed)
    c = s.add_parser("delta")
    c.add_argument("--base", required=True)
    c.add_argument("--full", required=True)
    c.add_argument("--out", required=True)
    c.add_argument("--zstd")
    c.set_defaults(fn=cmd_delta)
    c = s.add_parser("apply")
    c.add_argument("--base", required=True)
    c.add_argument("--delta", required=True)
    c.add_argument("--sha256", required=True)
    c.add_argument("--out", required=True)
    c.add_argument("--zstd")
    c.set_defaults(fn=cmd_apply)
    c = s.add_parser("manifest")
    c.add_argument("--pin", required=True)
    c.add_argument("--version", required=True)
    c.add_argument("--platform", choices=PLATFORMS, required=True)
    c.add_argument("--full", required=True)
    c.add_argument("--deltas", required=True)
    c.add_argument("--release-url", required=True)
    c.add_argument("--out", required=True)
    c.add_argument("--squadala-ui", default="", help="tools/squadala_ui_mod.py --stamp of the tree's game/mods/squadala")
    c.add_argument("--train", default="", help="the workflow's train key (row bs-6): what a later run reuses the set by")
    c.add_argument("--extra-bases", default="", help="prior's lines: deltas from earlier Squadala programs (bs-14)")
    c.set_defaults(fn=cmd_manifest)
    c = s.add_parser("train-of")
    c.add_argument("--list", required=True)
    c.set_defaults(fn=cmd_train_of)
    c = s.add_parser("relist")
    c.add_argument("--list", required=True)
    c.add_argument("--files", required=True)
    c.add_argument("--pin", required=True)
    c.add_argument("--train", required=True)
    c.add_argument("--version", required=True)
    c.add_argument("--release-url", required=True)
    c.add_argument("--out", required=True)
    c.set_defaults(fn=cmd_relist)
    c = s.add_parser("prior")
    c.add_argument("--repo", required=True)
    c.add_argument("--platform", choices=PLATFORMS, required=True)
    c.add_argument("--last", type=int, default=2)
    c.add_argument("--not-version", default="")
    c.add_argument("--out", required=True)
    c.set_defaults(fn=cmd_prior)
    c = s.add_parser("release-action")
    c.add_argument("--assets", required=True)
    c.add_argument("--list")
    c.set_defaults(fn=cmd_release_action)
    c = s.add_parser("zstd-pin")
    c.add_argument("--pin", required=True)
    c.add_argument("--platform", choices=PLATFORMS, default="windows-x64")
    c.set_defaults(fn=cmd_zstd_pin)
    c = s.add_parser("shaders")
    c.add_argument("--from", dest="src", required=True)
    c.add_argument("--to", required=True)
    c.set_defaults(fn=cmd_shaders)
    a = p.parse_args(argv)
    try:
        a.fn(a)
    except Fail as e:
        print("squadala_builder: %s" % e, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
