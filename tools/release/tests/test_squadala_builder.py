"""Tests of tools/release/squadala_builder.py (design-longshot4-install I2): PIN-v4's bases, the carried pack's reader,
the member reuse key, the Windows program's console/windowed swap and the manifest. The zstd round trip runs where a
zstd program is on the PATH (CI's squadala-builder job runs the real one on Longshot's own files).

    python tools/release/tests/test_squadala_builder.py -v
"""
import hashlib
import json
import os
import shutil
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
import squadala_builder as sb  # noqa: E402

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
SHA_A = "a" * 64
SHA_B = "b" * 64


def pe(subsystem=3, size=0x400):
    """A minimal PE32+ image: MZ, e_lfanew 0x80, the signature, the optional header's magic and subsystem."""
    b = bytearray(size)
    b[:2] = b"MZ"
    struct.pack_into("<I", b, 0x3C, 0x80)
    b[0x80:0x84] = b"PE\0\0"
    struct.pack_into("<H", b, 0x80 + 24, 0x20B)
    struct.pack_into("<H", b, 0x80 + 24 + 68, subsystem)
    return b


def pack_of(members):
    """A pack in sources.rs's format: magic, count, table (name, offset, length, SHA-256), the members."""
    table_len = 12 + sum(2 + len(n.encode()) + 48 for n, _ in members)
    table, body, off = bytearray(), bytearray(), table_len
    for name, data in members:
        nb = name.encode()
        table += struct.pack("<H", len(nb)) + nb + struct.pack("<QQ", off, len(data)) + hashlib.sha256(data).digest()
        body += data
        off += len(data)
    return bytes(sb.PACK_MAGIC + struct.pack("<I", len(members)) + table + body)


def carrying(program, pack):
    t = bytearray(sb.TRAILER_LEN)
    t[:8] = sb.TRAILER_MAGIC
    struct.pack_into("<IIQQ", t, 8, sb.TRAILER_VERSION, 0, len(program), len(pack))
    t[32:64] = hashlib.sha256(pack).digest()
    return bytes(program) + pack + bytes(t)


class Pin(unittest.TestCase):
    def write(self, text):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d)
        p = os.path.join(d, "PIN-v4")
        with open(p, "w", encoding="utf-8") as f:
            f.write(text)
        return sb.read_pin(p)

    def test_repo_pin_reads(self):
        pin = sb.read_pin(os.path.join(REPO, "hookshot", "PIN-v4"))
        w = sb.bases(pin, "windows-x64")
        self.assertEqual(w[0][1], pin["tag"], "the first Windows base is the pinned release (its pack is reused)")
        self.assertEqual(w[0][3], "longshot-builder-v4.2.0-windows-x64.exe")
        # (the stock file P0 downloaded and checked against the release's SHA256SUMS: builder= says the same)
        self.assertIn(w[0][2], pin["builder"])
        self.assertEqual(sb.bases(pin, "linux-x64")[0][3], "longshot-builder-v4.2.0-linux-x64")
        # (v4.1.0 and v4.0.0 stay bases: a player still on either gets a delta too)
        self.assertEqual([b[1] for b in w], ["v4.2.0", "v4.1.0", "v4.0.0"])
        self.assertEqual([b[1] for b in sb.bases(pin, "linux-x64")], ["v4.2.0", "v4.1.0", "v4.0.0"])
        url, sha, member = sb.zstd_pin(pin)
        self.assertTrue(url.startswith("https://github.com/facebook/zstd/releases/download/"))
        self.assertEqual((len(sha), member.endswith("zstd.exe")), (64, True))

    def test_bad_bases_refused(self):
        for bad in ("bases=windows-x64/v4.0.0", "bases=mac/v4.0.0/" + SHA_A, "bases=windows-x64/v4.0.0/" + "g" * 64,
                    "bases="):
            with self.subTest(bad=bad):
                with self.assertRaises(sb.Fail):
                    sb.bases(self.write("tag=v4.0.0\n" + bad + "\n"), "windows-x64")

    def test_first_base_must_be_the_pinned_tag(self):
        pin = self.write("tag=v4.0.0\nbases=windows-x64/v4.0.1/%s windows-x64/v4.0.0/%s\n" % (SHA_A, SHA_B))
        with self.assertRaises(sb.Fail):
            sb.bases(pin, "windows-x64")

    def test_several_bases_kept_in_order(self):
        pin = self.write("tag=v4.0.0\nbases=windows-x64/v4.0.0/%s windows-x64/v4.0.1/%s\n" % (SHA_A, SHA_B.upper()))
        self.assertEqual([(b[1], b[2]) for b in sb.bases(pin, "windows-x64")], [("v4.0.0", SHA_A), ("v4.0.1", SHA_B)])


class Pack(unittest.TestCase):
    def test_carried_pack_read_and_checked(self):
        pack = pack_of([("tree/host", b"host bytes"), ("tools/sdl", b"sdl bytes")])
        f = carrying(pe(), pack)
        self.assertEqual(sb.carried_pack(f), pack)
        self.assertEqual([n for n, _ in sb.pack_members(pack)], ["tree/host", "tools/sdl"])

    def test_damaged_or_missing_pack_refused(self):
        pack = pack_of([("tree/host", b"host bytes")])
        f = bytearray(carrying(pe(), pack))
        f[len(pe()) + 20] ^= 1
        for bad in (bytes(pe()), bytes(f), carrying(pe(), pack)[:-1]):
            with self.subTest(n=len(bad)):
                with self.assertRaises(sb.Fail):
                    sb.carried_pack(bad)

    def test_member_key_is_sources_rs(self):
        # sources.rs member_key: SHA-256("longshot pack member key 1\0" + settings + "\0" + SHA-256(raw)),
        # settings = "<zstd -V>; <member args>" (the game's Rust's member with --rsyncable -B256KB).
        v = "*** Zstandard CLI (64-bit) v1.5.5, by Yann Collet ***"
        raw = b"raw"
        want = hashlib.sha256(b"longshot pack member key 1\0" + (v + "; -19 -T1 -q -c --check").encode() + b"\0"
                              + hashlib.sha256(raw).digest()).digest()
        self.assertEqual(sb.member_key(raw, v, "tree/host"), want)
        self.assertNotEqual(sb.member_key(raw, v, "tree/longshot-rs"), want)
        body = b"frame" + struct.pack("<II", sb.KEY_FRAME_MAGIC, 32) + want
        self.assertEqual(sb.stored_key(body), want)
        self.assertIsNone(sb.stored_key(b"frame" + b"\0" * 40))


class Windowed(unittest.TestCase):
    def test_swap_and_released(self):
        console = bytes(pe(3))
        sha = sb.sha256_bytes(console)
        w = bytearray(console)
        self.assertEqual(sb.set_subsystem(w, 2), 3)
        self.assertNotEqual(bytes(w), console)
        self.assertEqual(sum(a != b for a, b in zip(w, console)), 1, "one byte of the subsystem differs")
        self.assertEqual(sb.as_released(bytes(w), sha), console, "a windowed program gives the released bytes")
        self.assertEqual(sb.as_released(console, sha), console)
        with self.assertRaises(sb.Fail):
            sb.as_released(bytes(w), SHA_A)

    def test_not_pe_refused(self):
        for bad in (bytearray(b"ELF" + bytes(200)), pe(9)):
            with self.subTest(bad=bytes(bad[:4])):
                with self.assertRaises(sb.Fail):
                    sb.set_subsystem(bytearray(bad), 2)


class Manifest(unittest.TestCase):
    def test_manifest_full_and_delta(self):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d)
        pin = os.path.join(d, "PIN-v4")
        with open(pin, "w", encoding="utf-8") as f:
            f.write("tag=v4.0.0\ncommit=b518d140c\nbases=windows-x64/v4.0.0/%s windows-x64/v4.0.1/%s\n" % (SHA_A, SHA_B))
        full = os.path.join(d, sb.full_name("0.14.0", "windows-x64"))
        with open(full, "wb") as f:
            f.write(b"full program")
        with open(os.path.join(d, sb.delta_name("0.14.0", "windows-x64", "v4.0.0")), "wb") as f:
            f.write(b"delta")
        out = os.path.join(d, "squadala-builders.json")
        url = "https://github.com/daurosk/oot-remake-multiplayer/releases/download/v0.14.0"
        self.assertEqual(sb.main(["manifest", "--pin", pin, "--version", "0.14.0", "--platform", "windows-x64",
                                  "--full", full, "--deltas", d, "--release-url", url, "--out", out]), 0)
        with open(out, encoding="utf-8") as f:
            m = json.load(f)
        w = m["platforms"]["windows-x64"]
        self.assertEqual((m["v"], m["version"], m["url"], m["decode"]), (1, "0.14.0", url + "/", ["-d", "--long=31"]))
        self.assertEqual(w["full"], {"name": "squadala-builder-0.14.0-windows-x64.exe", "size": 12,
                                     "sha256": hashlib.sha256(b"full program").hexdigest()})
        self.assertEqual(list(w["deltas"]), [SHA_A], "v4.0.1 has no delta file: its players get the full file")
        self.assertEqual(w["deltas"][SHA_A]["name"], "squadala-builder-0.14.0-windows-x64-from-v4.0.0.zst")
        self.assertEqual(w["program"], "Longshot.exe")
        # a second platform keeps the first
        lfull = os.path.join(d, sb.full_name("0.14.0", "linux-x64"))
        with open(lfull, "wb") as f:
            f.write(b"linux")
        with open(pin, "a", encoding="utf-8") as f:
            f.write("bases=windows-x64/v4.0.0/%s linux-x64/v4.0.0/%s\n" % (SHA_A, SHA_B))
        self.assertEqual(sb.main(["manifest", "--pin", pin, "--version", "0.14.0", "--platform", "linux-x64",
                                  "--full", lfull, "--deltas", d, "--release-url", url, "--out", out]), 0)
        with open(out, encoding="utf-8") as f:
            m = json.load(f)
        self.assertEqual(sorted(m["platforms"]), ["linux-x64", "windows-x64"])

    def test_manifest_three_deltas_on_the_repo_pin(self):
        # (longshot-v420 P4: every base of hookshot/PIN-v4 gets its delta, per platform, in PIN order)
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d)
        pin = os.path.join(REPO, "hookshot", "PIN-v4")
        out = os.path.join(d, "squadala-builders.json")
        for p in ("windows-x64", "linux-x64"):
            full = os.path.join(d, sb.full_name("0.15.0", p))
            with open(full, "wb") as f:
                f.write(b"full " + p.encode())
            want = sb.bases(sb.read_pin(pin), p)
            for _, tag, _, _ in want:
                with open(os.path.join(d, sb.delta_name("0.15.0", p, tag)), "wb") as f:
                    f.write(b"delta " + tag.encode())
            self.assertEqual(sb.main(["manifest", "--pin", pin, "--version", "0.15.0", "--platform", p, "--full", full,
                                      "--deltas", d, "--release-url", "https://x", "--out", out]), 0)
            with open(out, encoding="utf-8") as f:
                deltas = json.load(f)["platforms"][p]["deltas"]
            self.assertEqual(len(want), 3, p)
            self.assertEqual(sorted(deltas), sorted(b[2] for b in want), p)
            self.assertEqual([deltas[b[2]]["base"] for b in want], ["v4.2.0", "v4.1.0", "v4.0.0"], p)
            for _, tag, sha, _ in want:
                self.assertEqual(deltas[sha]["name"], sb.delta_name("0.15.0", p, tag))

    def test_manifest_carries_the_window_stamp(self):
        # (owner5b 5a: the kit refuses a builder list without the Squadala window's stamp)
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d)
        pin = os.path.join(d, "PIN-v4")
        with open(pin, "w", encoding="utf-8") as f:
            f.write("tag=v4.0.0\nbases=windows-x64/v4.0.0/%s\n" % SHA_A)
        full = os.path.join(d, sb.full_name("0.14.0", "windows-x64"))
        with open(full, "wb") as f:
            f.write(b"full program")
        out = os.path.join(d, "m.json")
        args = ["manifest", "--pin", pin, "--version", "0.14.0", "--platform", "windows-x64", "--full", full,
                "--deltas", d, "--release-url", "https://x", "--out", out]
        self.assertEqual(sb.main(args + ["--squadala-ui", SHA_B]), 0)
        with open(out, encoding="utf-8") as f:
            self.assertEqual(json.load(f)["squadala_ui"], SHA_B)
        self.assertEqual(sb.main(args + ["--squadala-ui", "not a sha"]), 1)

    def test_misnamed_full_refused(self):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d)
        pin = os.path.join(d, "PIN-v4")
        with open(pin, "w", encoding="utf-8") as f:
            f.write("tag=v4.0.0\nbases=windows-x64/v4.0.0/%s\n" % SHA_A)
        full = os.path.join(d, "Longshot.exe")
        open(full, "wb").close()
        self.assertEqual(sb.main(["manifest", "--pin", pin, "--version", "0.14.0", "--platform", "windows-x64",
                                  "--full", full, "--deltas", d, "--release-url", "https://x", "--out",
                                  os.path.join(d, "m.json")]), 1)


class PriorDeltas(unittest.TestCase):
    """Row bs-14: deltas from the last 2 released Squadala programs (prior + manifest --extra-bases)."""
    REPO_NAME = "daurosk/oot-remake-multiplayer"

    def tmp(self):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d)
        return d

    def test_published_takes_the_last_releases_only(self):
        rel = [{"tag_name": "v0.14.1"}, {"tag_name": "v0.14.3"}, {"tag_name": "v0.14.2"},
               {"tag_name": "v0.14.4-rc1"}, {"tag_name": "builders-0.14.3"}, {"tag_name": "v0.15.0", "draft": True},
               {"tag_name": "v0.14.9", "prerelease": True}, {"tag_name": "v0.14.10"}]
        self.assertEqual(sb.published(rel, "", 2), ["0.14.10", "0.14.3"], "by version, not by list order or text")
        self.assertEqual(sb.published(rel, "0.14.10", 2), ["0.14.3", "0.14.2"], "never the version being built")
        self.assertEqual(sb.published(rel, "", 0), [], "--last 0: none (the undo switch)")

    def lists(self, d, versions, bad=()):
        """A fake GitHub: the release list, each release's squadala-builders.json and full program."""
        files = sb.GITHUB_FILES % self.REPO_NAME
        served, data = {}, {}
        for v in versions:
            name = sb.full_name(v, "windows-x64")
            body = ("program " + v).encode()
            data[name] = body
            served[files + "builders-%s/squadala-builders.json" % v] = {
                "v": 1, "version": v, "url": files + "builders-%s/" % v,
                "platforms": {"windows-x64": {"full": {"name": name, "size": len(body),
                                                       "sha256": hashlib.sha256(body).hexdigest()}}}}
        for v in bad:
            served[files + "builders-%s/squadala-builders.json" % v] = {"v": 1, "version": "other"}
        served[sb.GITHUB_RELEASES_API % self.REPO_NAME] = [{"tag_name": "v" + v} for v in list(versions) + list(bad)]

        def fetch_json(url, token=""):
            if url not in served:
                raise OSError("404 " + url)
            return served[url]

        def download(urls, out, sha256):
            name = urls[0].rsplit("/", 1)[1]
            with open(out, "wb") as f:
                f.write(data[name])
            if sb.sha256_file(out) != sha256:
                raise sb.Fail("sha")
            return urls[0]
        old = (sb.fetch_json, sb.download)
        sb.fetch_json, sb.download = fetch_json, download
        self.addCleanup(setattr, sb, "fetch_json", old[0])
        self.addCleanup(setattr, sb, "download", old[1])
        return data

    def test_prior_fetches_the_last_two_programs(self):
        d = self.tmp()
        data = self.lists(d, ["0.14.1", "0.14.2", "0.14.3"], bad=["0.14.9"])
        out = os.path.join(d, "prior")
        self.assertEqual(sb.main(["prior", "--repo", self.REPO_NAME, "--platform", "windows-x64", "--last", "2",
                                  "--not-version", "0.14.4", "--out", out]), 0)
        with open(os.path.join(out, "prior.txt"), encoding="utf-8") as f:
            lines = f.read().splitlines()
        # (0.14.9's list is for another version: skipped with a warning, never a failed build)
        self.assertEqual([l.split()[1] for l in lines], ["squadala-0.14.3"])
        lines_all = sb.extra_bases(os.path.join(out, "prior.txt"), "windows-x64")
        self.assertEqual(lines_all[0][2], hashlib.sha256(data[sb.full_name("0.14.3", "windows-x64")]).hexdigest())
        self.assertTrue(os.path.isfile(os.path.join(out, sb.full_name("0.14.3", "windows-x64"))))

    def test_prior_without_network_lists_nothing(self):
        d = self.tmp()
        self.lists(d, [])
        old = sb.fetch_json
        sb.fetch_json = lambda url, token="": (_ for _ in ()).throw(OSError("offline"))
        self.addCleanup(setattr, sb, "fetch_json", old)
        out = os.path.join(d, "prior")
        self.assertEqual(sb.main(["prior", "--repo", self.REPO_NAME, "--platform", "linux-x64", "--out", out]), 0)
        with open(os.path.join(out, "prior.txt"), encoding="utf-8") as f:
            self.assertEqual(f.read(), "")

    def test_prior_refuses_a_list_pointing_elsewhere(self):
        d = self.tmp()
        self.lists(d, ["0.14.3"])
        url = sb.GITHUB_FILES % self.REPO_NAME + "builders-0.14.3/squadala-builders.json"
        listed = sb.fetch_json(url)
        listed["url"] = "https://example.invalid/"
        with self.assertRaises(sb.Fail):
            sb.prior_full(self.REPO_NAME, "0.14.3", "windows-x64")

    def test_manifest_lists_the_prior_deltas(self):
        d = self.tmp()
        pin = os.path.join(d, "PIN-v4")
        with open(pin, "w", encoding="utf-8") as f:
            f.write("tag=v4.1.0\nbases=windows-x64/v4.1.0/%s\n" % SHA_A)
        full = os.path.join(d, sb.full_name("0.14.4", "windows-x64"))
        with open(full, "wb") as f:
            f.write(b"full program")
        full_sha = hashlib.sha256(b"full program").hexdigest()
        for tag in ("v4.1.0", "squadala-0.14.3"):
            with open(os.path.join(d, sb.delta_name("0.14.4", "windows-x64", tag)), "wb") as f:
                f.write(b"delta " + tag.encode())
        prior = os.path.join(d, "prior.txt")
        with open(prior, "w", encoding="utf-8") as f:
            f.write("windows-x64 squadala-0.14.3 %s a.exe\n" % SHA_B)
            f.write("windows-x64 squadala-0.14.2 %s b.exe\n" % ("c" * 64))   # (no delta file: left out)
            f.write("windows-x64 squadala-0.14.1 %s c.exe\n" % full_sha)     # (the same program: no delta)
            f.write("linux-x64 squadala-0.14.3 %s d\n" % ("d" * 64))          # (another platform)
        out = os.path.join(d, "m.json")
        args = ["manifest", "--pin", pin, "--version", "0.14.4", "--platform", "windows-x64", "--full", full,
                "--deltas", d, "--release-url", "https://x", "--out", out]
        self.assertEqual(sb.main(args + ["--extra-bases", prior]), 0)
        with open(out, encoding="utf-8") as f:
            deltas = json.load(f)["platforms"]["windows-x64"]["deltas"]
        self.assertEqual(sorted(deltas), sorted([SHA_A, SHA_B]))
        self.assertEqual(deltas[SHA_B]["base"], "squadala-0.14.3")
        self.assertEqual(deltas[SHA_B]["name"], "squadala-builder-0.14.4-windows-x64-from-squadala-0.14.3.zst")
        # without --extra-bases (SQ_PRIOR_RELEASES=0, the undo): today's list
        self.assertEqual(sb.main(args), 0)
        with open(out, encoding="utf-8") as f:
            self.assertEqual(list(json.load(f)["platforms"]["windows-x64"]["deltas"]), [SHA_A])

    def test_bad_extra_base_line_refused(self):
        d = self.tmp()
        p = os.path.join(d, "prior.txt")
        for line in ("windows-x64 v4.1.0 %s a.exe" % SHA_A, "windows-x64 squadala-1 %s ../a.exe" % SHA_A,
                     "windows-x64 squadala-1 nothex a.exe", "mac squadala-1 %s a" % SHA_A):
            with open(p, "w", encoding="utf-8") as f:
                f.write(line + "\n")
            with self.assertRaises(sb.Fail, msg=line):
                sb.extra_bases(p, "windows-x64")

    def test_workflow_has_the_undo_switch(self):
        with open(os.path.join(REPO, ".github", "workflows", "squadala-builder.yml"), encoding="utf-8") as fh:
            wf = fh.read()
        self.assertIn('SQ_PRIOR_RELEASES: "2"', wf)
        self.assertIn('--extra-bases "$W/prior/prior.txt"', wf)


@unittest.skipUnless(shutil.which("zstd"), "no zstd program on the PATH")
class Delta(unittest.TestCase):
    def test_round_trip_and_wrong_sha(self):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d)
        base, full = os.path.join(d, "base"), os.path.join(d, "full")
        data = os.urandom(1 << 20)
        with open(base, "wb") as f:
            f.write(data)
        with open(full, "wb") as f:
            f.write(data[:500000] + b"squadala" + data[500000:])
        delta, out = os.path.join(d, "d.zst"), os.path.join(d, "out")
        self.assertEqual(sb.main(["delta", "--base", base, "--full", full, "--out", delta]), 0)
        self.assertLess(os.path.getsize(delta), 10000)
        sha = sb.sha256_file(full)
        self.assertEqual(sb.main(["apply", "--base", base, "--delta", delta, "--sha256", sha, "--out", out]), 0)
        self.assertEqual(sb.sha256_file(out), sha)
        os.remove(out)
        self.assertEqual(sb.main(["apply", "--base", base, "--delta", delta, "--sha256", SHA_A, "--out", out]), 1)
        self.assertFalse(os.path.exists(out) or os.path.exists(out + ".part"), "nothing left of a wrong result")


class Relist(unittest.TestCase):
    """Row bs-6: a set built before from the same patch train, under this run's version, bytes unchanged."""
    TRAIN = "c" * 64

    def make(self):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d)
        files, out = os.path.join(d, "files"), os.path.join(d, "out")
        os.makedirs(files)
        pin = {"tag": "v4.0.0", "commit": "b518d140c"}
        plats = {}
        for p in sb.PLATFORMS:
            full = sb.full_name("0.14.3-rc1", p)
            delta = sb.delta_name("0.14.3-rc1", p, "v4.0.0")
            for n, b in ((full, b"full " + p.encode()), (delta, b"delta " + p.encode())):
                with open(os.path.join(files, n), "wb") as f:
                    f.write(b)
            plats[p] = {"program": "Longshot.exe" if p == "windows-x64" else "Longshot",
                        "full": {"name": full, "size": 5 + len(p), "sha256": hashlib.sha256(b"full " + p.encode()).hexdigest()},
                        "deltas": {SHA_A: {"base": "v4.0.0", "name": delta, "size": 6 + len(p),
                                           "sha256": hashlib.sha256(b"delta " + p.encode()).hexdigest()}}}
        listed = {"v": 1, "version": "0.14.3-rc1", "url": "https://x/builders-0.14.3-rc1/", "longshot": pin,
                  "decode": ["-d", "--long=31"], "squadala_ui": SHA_B, "train": self.TRAIN, "platforms": plats}
        return d, files, out, pin, listed

    def test_renamed_same_bytes_one_list_per_platform(self):
        d, files, out, pin, listed = self.make()
        url = "https://github.com/daurosk/oot-remake-multiplayer/releases/download/builders-0.14.4"
        self.assertEqual(sb.relist(listed, files, out, "0.14.4", url, self.TRAIN, pin), list(sb.PLATFORMS))
        for p in sb.PLATFORMS:
            with open(os.path.join(out, p, "squadala-builders.json"), encoding="utf-8") as f:
                m = json.load(f)
            self.assertEqual((m["version"], m["url"], m["train"], m["built_as"], m["squadala_ui"], list(m["platforms"])),
                             ("0.14.4", url + "/", self.TRAIN, "0.14.3-rc1", SHA_B, [p]))
            w = m["platforms"][p]
            self.assertEqual(w["full"]["name"], sb.full_name("0.14.4", p))
            self.assertEqual(w["full"]["sha256"], listed["platforms"][p]["full"]["sha256"], "the bytes stay the tested ones")
            self.assertEqual(w["deltas"][SHA_A]["name"], sb.delta_name("0.14.4", p, "v4.0.0"))
            for f in (w["full"], w["deltas"][SHA_A]):
                self.assertEqual(sb.sha256_file(os.path.join(out, p, f["name"])), f["sha256"])
            self.assertEqual(sorted(os.listdir(os.path.join(out, p))),
                             sorted([w["full"]["name"], w["deltas"][SHA_A]["name"], "squadala-builders.json"]))
        # the list a reused set leaves keeps its first build's name and its train: reusable again
        with open(os.path.join(out, "linux-x64", "squadala-builders.json"), encoding="utf-8") as f:
            again = json.load(f)
        self.assertEqual(sb.train_of(again), self.TRAIN)

    def test_refused(self):
        for what in ("train", "pin", "sha", "missing", "name", "platform", "old list"):
            with self.subTest(what=what):
                d, files, out, pin, listed = self.make()
                train = self.TRAIN
                if what == "train":
                    train = "d" * 64
                elif what == "pin":
                    pin = dict(pin, commit="other")
                elif what == "sha":
                    with open(os.path.join(files, listed["platforms"]["linux-x64"]["full"]["name"]), "ab") as f:
                        f.write(b"x")
                elif what == "missing":
                    os.remove(os.path.join(files, listed["platforms"]["windows-x64"]["deltas"][SHA_A]["name"]))
                elif what == "name":
                    listed["platforms"]["windows-x64"]["full"]["name"] = "../squadala-builder-x"
                elif what == "platform":
                    del listed["platforms"]["linux-x64"]
                else:
                    del listed["train"]
                with self.assertRaises(sb.Fail):
                    sb.relist(listed, files, out, "0.14.4", "https://x", train, pin)
                self.assertFalse(os.path.exists(out), "nothing written when a check fails")

    def test_commands(self):
        d, files, out, pin, listed = self.make()
        lp, pp = os.path.join(d, "list.json"), os.path.join(d, "PIN-v4")
        with open(lp, "w", encoding="utf-8") as f:
            json.dump(listed, f)
        with open(pp, "w", encoding="utf-8") as f:
            f.write("tag=v4.0.0\ncommit=b518d140c\nbases=windows-x64/v4.0.0/%s\n" % SHA_A)
        self.assertEqual(sb.main(["relist", "--list", lp, "--files", files, "--pin", pp, "--train", self.TRAIN,
                                  "--version", "0.14.4", "--release-url", "https://x", "--out", out]), 0)
        self.assertEqual(sb.main(["relist", "--list", lp, "--files", files, "--pin", pp, "--train", "d" * 64,
                                  "--version", "0.14.4", "--release-url", "https://x", "--out", out + "2"]), 1)
        self.assertEqual(sb.train_of(listed), self.TRAIN)
        self.assertEqual(sb.train_of({"v": 1}), "", "a list from before bs-6 has no train")
        self.assertEqual(sb.train_of({"train": "not hex"}), "")

    def test_manifest_records_the_train(self):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d)
        pin = os.path.join(d, "PIN-v4")
        with open(pin, "w", encoding="utf-8") as f:
            f.write("tag=v4.0.0\nbases=windows-x64/v4.0.0/%s\n" % SHA_A)
        full = os.path.join(d, sb.full_name("0.14.4", "windows-x64"))
        with open(full, "wb") as f:
            f.write(b"full program")
        out = os.path.join(d, "m.json")
        args = ["manifest", "--pin", pin, "--version", "0.14.4", "--platform", "windows-x64", "--full", full,
                "--deltas", d, "--release-url", "https://x", "--out", out]
        self.assertEqual(sb.main(args + ["--train", self.TRAIN]), 0)
        with open(out, encoding="utf-8") as f:
            self.assertEqual(json.load(f)["train"], self.TRAIN)
        self.assertEqual(sb.main(args + ["--train", "short"]), 1)


class ReleaseAction(unittest.TestCase):
    """The tag's run never replaces a release's builder files: the kits carry the release's list."""
    FULL = {"name": "squadala-builder-0.14.0-linux-x64", "size": 10, "sha256": SHA_A}
    DELTA = {"name": "squadala-builder-0.14.0-linux-x64-from-v4.0.0.zst", "size": 3, "sha256": SHA_B}
    LIST = {"platforms": {"linux-x64": {"full": FULL, "deltas": {SHA_B: DELTA}}}}

    def assets(self, *files):
        return [{"name": f["name"], "size": f["size"], "digest": "sha256:" + f["sha256"]} for f in files]

    def whole(self):
        return self.assets(self.FULL, self.DELTA, {"name": "squadala-builders.json", "size": 1, "sha256": SHA_A})

    def test_no_builder_file_uploads(self):
        kit = {"name": "Squadala-v0.14.0-linux.zip", "size": 5, "sha256": SHA_A}
        self.assertEqual(sb.release_action(self.assets(kit), None), "upload")

    def test_whole_set_is_kept(self):
        self.assertEqual(sb.release_action(self.whole(), self.LIST), "keep")

    def test_other_or_partial_set_fails(self):
        other = dict(self.FULL, sha256=SHA_B)
        short = dict(self.FULL, size=9)
        for assets, listed in ((self.assets(other, self.DELTA), self.LIST), (self.assets(short, self.DELTA), self.LIST),
                               (self.assets(self.FULL), self.LIST), (self.assets(self.FULL), None)):
            with self.subTest(assets=assets, listed=bool(listed)):
                with self.assertRaises(sb.Fail):
                    sb.release_action(assets, listed)

    def test_command_reads_gh_json(self):
        d = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, d)
        assets, listed = os.path.join(d, "assets.json"), os.path.join(d, "list.json")
        with open(assets, "w", encoding="utf-8") as f:
            json.dump({"assets": self.whole()}, f)
        with open(listed, "w", encoding="utf-8") as f:
            json.dump(self.LIST, f)
        self.assertEqual(sb.main(["release-action", "--assets", assets, "--list", listed]), 0)
        self.assertEqual(sb.main(["release-action", "--assets", assets, "--list", listed + ".none"]), 1)


class BuildersRelease(unittest.TestCase):
    """The builder files go on their own release, builders-<version> (row tooling-release-builders-hidden-0141): the list's
    url names it, the tag's run uploads there (a prerelease, never latest), and the v-tag release keeps only the kits."""

    def read(self, name):
        with open(os.path.join(REPO, ".github", "workflows", name), encoding="utf-8") as fh:
            return fh.read()

    def test_list_url_names_the_builders_release(self):
        wf = self.read("squadala-builder.yml")
        self.assertIn('SQ_RELEASE_URL=https://github.com/${GITHUB_REPOSITORY}/releases/download/builders-$v"', wf)
        self.assertNotIn("releases/download/$tag", wf)

    def test_tag_run_uploads_to_the_builders_release_only(self):
        wf = self.read("squadala-builder.yml")
        publish = wf[wf.index("  publish:"):]
        self.assertIn('gh release upload "$rel" files/*', publish)
        self.assertNotIn('gh release upload "$GITHUB_REF_NAME"', publish)
        self.assertIn("--prerelease --latest=false", publish)
        self.assertIn("(not for players)", publish)

    def test_attest_skips_builders_releases(self):
        self.assertIn("!startsWith(github.event.release.tag_name, 'builders-')", self.read("release-attest.yml"))


if __name__ == "__main__":
    unittest.main()
