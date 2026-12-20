"""tools/dev/version_slot.py and cmake/coop_version.cmake's version.cpp (row dev-speed-11)."""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "dev"))
import version_slot as vs  # noqa: E402

SCRIPT = os.path.join(ROOT, "cmake", "coop_version.cmake")


def fake_binary(text, before=b"MZ\x90\x00" * 50, after=b"\x00tail" * 40):
    slot = (vs.MARKER + text.encode()).ljust(vs.SLOT_BYTES, b"\0")
    return before + slot + after


class Slot(unittest.TestCase):
    def test_header_and_tool_agree(self):
        with open(os.path.join(ROOT, "coop", "include", "coop", "version.hpp"), encoding="utf-8") as f:
            h = f.read()
        self.assertIn("kVersionSlotBytes = %d;" % vs.SLOT_BYTES, h)
        self.assertIn("kVersionMarkerBytes = %d;" % len(vs.MARKER), h)
        with open(SCRIPT, encoding="utf-8") as f:
            c = f.read()
        self.assertIn('set(_coop_marker "%s")' % vs.MARKER.decode(), c)
        self.assertIn("set(_coop_room %d)" % vs.ROOM, c)

    def test_read_and_stamp(self):
        data = fake_binary("v0.14.0-374-g5a5d6c70d")
        self.assertEqual(vs.read_bytes(data), "v0.14.0-374-g5a5d6c70d")
        out = vs.stamp_bytes(data, "v0.14.1")
        self.assertEqual(len(out), len(data))
        self.assertEqual(vs.read_bytes(out), "v0.14.1")
        start = vs.find(out)
        self.assertEqual(out[start + 7:start + vs.ROOM + 1], b"\0" * (vs.ROOM + 1 - 7))   # the old tail is gone
        self.assertEqual(out[:start], data[:start])
        self.assertEqual(out[start + vs.ROOM + 1:], data[start + vs.ROOM + 1:])

    def test_longest_text_keeps_a_nul(self):
        out = vs.stamp_bytes(fake_binary("x"), "9" * vs.ROOM)
        self.assertEqual(vs.read_bytes(out), "9" * vs.ROOM)
        with self.assertRaises(vs.SlotError):
            vs.stamp_bytes(fake_binary("x"), "9" * (vs.ROOM + 1))

    def test_refusals(self):
        with self.assertRaises(vs.SlotError):
            vs.read_bytes(b"no slot here" * 30)
        with self.assertRaises(vs.SlotError):
            vs.read_bytes(fake_binary("a") + fake_binary("b"))
        for bad in ("", "v1 2", 'v1"', "v1\\", "v\u00e9"):
            with self.assertRaises(vs.SlotError):
                vs.stamp_bytes(fake_binary("a"), bad)

    def test_cli_stamp_to_out(self):
        d = tempfile.mkdtemp()
        try:
            src, dst = os.path.join(d, "m.dll"), os.path.join(d, "o.dll")
            with open(src, "wb") as f:
                f.write(fake_binary("v1.0.0-3-gabc"))
            self.assertEqual(vs.main(["stamp", src, "v1.0.1", "--out", dst]), 0)
            self.assertEqual(vs.read(src), "v1.0.0-3-gabc")
            self.assertEqual(vs.read(dst), "v1.0.1")
            self.assertEqual(vs.main(["stamp", src, "bad text"]), 1)
        finally:
            shutil.rmtree(d, ignore_errors=True)


POWERSHELL = shutil.which("powershell") or shutil.which("pwsh")


@unittest.skipUnless(POWERSHELL, "needs PowerShell")
class KitStamp(unittest.TestCase):
    """tools/release/version_slot.ps1 (make_kit_hookshot.ps1's stamp, fix-release-version-stamp-0144) writes what
    version_slot.py reads, and stamps only a kit named for a release."""

    def ps(self, script):
        lib = os.path.join(ROOT, "tools", "release", "version_slot.ps1")
        r = subprocess.run([POWERSHELL, "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
                            "$ErrorActionPreference = 'Stop'; . '%s'; %s" % (lib.replace("'", "''"), script)],
                           capture_output=True, text=True, timeout=120)
        return r.returncode, r.stdout.strip(), r.stderr.strip()

    def test_stamp_matches_python(self):
        d = tempfile.mkdtemp()
        try:
            a, b = os.path.join(d, "a.dll"), os.path.join(d, "b.dll")
            for p in (a, b):
                with open(p, "wb") as f:
                    f.write(fake_binary("v0.14.3-17-gdeadbeef0"))
            rc, out, err = self.ps("Set-KitVersionSlot '%s' 'v0.15.0'; Get-KitVersionSlot '%s'" % (a, a))
            self.assertEqual(rc, 0, err)
            self.assertEqual(out.splitlines(), ["v0.15.0", "v0.15.0"])
            vs.stamp(b, "v0.15.0")
            with open(a, "rb") as fa, open(b, "rb") as fb:
                self.assertEqual(fa.read(), fb.read())   # byte for byte what version_slot.py makes
            rc, out, err = self.ps("Set-KitVersionSlot '%s' 'v0.15.0-test-1a2b3c4d' | Out-Null; Get-KitVersionSlot '%s'" % (a, a))
            self.assertEqual((rc, out), (0, "v0.15.0-test-1a2b3c4d"), err)
            self.assertEqual(vs.read(a), "v0.15.0-test-1a2b3c4d")
        finally:
            shutil.rmtree(d, ignore_errors=True)

    def test_refusals(self):
        d = tempfile.mkdtemp()
        try:
            none, two = os.path.join(d, "none.dll"), os.path.join(d, "two.dll")
            with open(none, "wb") as f:
                f.write(b"no slot here" * 30)
            with open(two, "wb") as f:
                f.write(fake_binary("a") + fake_binary("b"))
            for p in (none, two):
                rc, out, err = self.ps("Set-KitVersionSlot '%s' 'v1.0.0'" % p)
                self.assertNotEqual(rc, 0)
                rc, out, err = self.ps("'[' + (Get-KitVersionSlot '%s') + ']'" % p)
                self.assertEqual(out, "[]")
            good = os.path.join(d, "good.dll")
            with open(good, "wb") as f:
                f.write(fake_binary("v1.0.0"))
            for bad in ("v1 2", "9" * (vs.ROOM + 1)):
                rc, out, err = self.ps("Set-KitVersionSlot '%s' '%s'" % (good, bad))
                self.assertNotEqual(rc, 0, bad)
            self.assertEqual(vs.read(good), "v1.0.0")
        finally:
            shutil.rmtree(d, ignore_errors=True)

    def test_which_kits_are_stamped(self):
        cases = {"v0.15.0": True, "v0.15.0-rc1": True, "v0.15.0-test-1a2b3c4d": True, "v1.0.0-beta1": True,
                 "": False, "dev-1a2b3c4d": False, "ci-1a2b3c4d": False, "Squadala-x": False}
        script = "; ".join("[string](Test-KitVersionStamp '%s')" % k for k in cases)
        rc, out, err = self.ps(script)
        self.assertEqual(rc, 0, err)
        self.assertEqual(out.splitlines(), [str(v) for v in cases.values()])


class KitScriptsStamp(unittest.TestCase):
    """Both kit scripts stamp a release kit's copies of the module and the server, and VERSION.txt hashes those copies."""

    def read(self, *p):
        with open(os.path.join(ROOT, *p), encoding="utf-8") as f:
            return f.read()

    def test_windows_kit(self):
        mk = self.read("tools", "release", "make_kit_hookshot.ps1")
        self.assertIn(". (Join-Path $here 'version_slot.ps1')", mk)
        self.assertIn("if (Test-KitVersionStamp $Release) {", mk)
        self.assertIn("Set-KitVersionSlot $f $Release", mk)
        self.assertIn("foreach ($f in $kitDll, $kitSrv)", mk)
        self.assertIn('"hookshot_coop.dll: $((Get-Sha $kitDll)', mk)
        self.assertIn('"coop_server.exe: $((Get-Sha $kitSrv)', mk)
        # stamped after the copies are in the kit, never the build tree's files
        self.assertLess(mk.index("Copy-Item -LiteralPath $HookshotDll -Destination $hsKit"), mk.index("Set-KitVersionSlot $f $Release"))
        self.assertNotIn("Set-KitVersionSlot $HookshotDll", mk)
        self.assertNotIn("Set-KitVersionSlot $server", mk)

    def test_linux_kit(self):
        sh = self.read("tools", "release", "make_kit_linux.sh")
        self.assertIn("if [[ $release =~ ^v[0-9]+\\.[0-9]+\\.[0-9]+ ]]; then", sh)
        self.assertIn('"$repo/tools/dev/version_slot.py" stamp "$f" "$release"', sh)
        self.assertIn('for f in "$kit/data/longshot/hookshot_coop.so" "$kit/data/server/coop_server"; do', sh)
        self.assertIn('hookshot_coop.so: $(sha16 "$kit/data/longshot/hookshot_coop.so")', sh)
        self.assertIn('coop_server: $(sha16 "$kit/data/server/coop_server")', sh)
        self.assertLess(sh.index('install -m 644 "$module" "$kit/data/longshot/hookshot_coop.so"'), sh.index("version_slot.py\" stamp"))

    def test_linux_kit_stamp_runs(self):
        """make_kit_linux.sh's stamp block, run by bash on fake kit copies: v* names stamp, ci-/dev- keep the built text."""
        bash = r"C:\Program Files\Git\bin\bash.exe" if os.name == "nt" else shutil.which("bash")
        if not bash or not os.path.exists(bash):
            self.skipTest("needs bash")
        sh = self.read("tools", "release", "make_kit_linux.sh").splitlines()
        a = next(i for i, l in enumerate(sh) if l.startswith("if [[ $release =~ ^v"))
        block = "\n".join(sh[a:next(i for i in range(a, len(sh)) if sh[i] == "fi") + 1])
        for release, want in (("v0.15.0", "v0.15.0"), ("v0.15.0-test-abcdef12", "v0.15.0-test-abcdef12"),
                              ("ci-abcdef12", "v0.14.3-7-gabc"), ("dev-abcdef12", "v0.14.3-7-gabc")):
            with self.subTest(release=release), tempfile.TemporaryDirectory() as d:
                os.makedirs(os.path.join(d, "tools", "dev")); os.makedirs(os.path.join(d, "shim"))
                shutil.copy(os.path.join(ROOT, "tools", "dev", "version_slot.py"), os.path.join(d, "tools", "dev"))
                with open(os.path.join(d, "shim", "python3"), "w", newline="\n") as f:   # (not the Windows Store stub)
                    f.write('#!/bin/sh\nexec "%s" "$@"\n' % sys.executable.replace("\\", "/"))
                os.chmod(os.path.join(d, "shim", "python3"), 0o755)
                built = fake_binary("v0.14.3-7-gabc")
                files = [os.path.join(d, "kit", "data", "longshot", "hookshot_coop.so"), os.path.join(d, "kit", "data", "server", "coop_server")]
                for p in files:
                    os.makedirs(os.path.dirname(p), exist_ok=True)
                    with open(p, "wb") as f:
                        f.write(built)
                script = 'die() { echo "die: $*" >&2; exit 1; }\nPATH="$PWD/shim:$PATH"\nrepo=.; kit=kit; release="$1"\n' + block + "\n"
                r = subprocess.run([bash, "-c", script, "bash", release], cwd=d, capture_output=True, text=True)
                self.assertEqual(r.returncode, 0, r.stderr)
                for p in files:
                    with open(p, "rb") as f:
                        out = f.read()
                    self.assertEqual(vs.read_bytes(out), want)
                    self.assertEqual(out, vs.stamp_bytes(built, want))   # only the slot differs, the length kept


@unittest.skipUnless(shutil.which("cmake") and shutil.which("git"), "needs cmake and git")
class VersionCpp(unittest.TestCase):
    """version.cpp's content for a plain commit, a tag and a forced text, and no rewrite when unchanged."""

    def setUp(self):
        self.d = tempfile.mkdtemp()
        self.repo = os.path.join(self.d, "repo")
        os.makedirs(self.repo)
        self.git("init", "-q")
        with open(os.path.join(self.repo, "a.txt"), "w") as f:
            f.write("a\n")
        self.git("add", "a.txt")
        self.git("-c", "user.name=t", "-c", "user.email=t@example.invalid", "commit", "-q", "-m", "a")
        self.out = os.path.join(self.d, "build", "version.cpp")

    def tearDown(self):
        shutil.rmtree(self.d, ignore_errors=True)

    def git(self, *args):
        return subprocess.run(["git", "-C", self.repo] + list(args), check=True, capture_output=True, text=True).stdout.strip()

    def run_script(self, *defs):
        cmd = ["cmake", "-DCOOP_GIT_DIR=" + self.repo, "-DCOOP_VERSION_OUT=" + self.out] + list(defs) + ["-P", SCRIPT]
        subprocess.run(cmd, check=True, capture_output=True)
        with open(self.out, encoding="utf-8") as f:
            return f.read()

    def slot_text(self, cpp):
        m = re.search(r'kVersionSlot\[kVersionSlotBytes\] = "@@COOP-VERSION-SLOT@@" "([^"]*)";', cpp)
        self.assertIsNotNone(m, cpp)
        return m.group(1)

    def test_plain_commit(self):
        cpp = self.run_script()
        self.assertEqual(self.slot_text(cpp), self.git("rev-parse", "--short", "HEAD"))
        self.assertIn('#include "coop/version.hpp"', cpp)
        self.assertIn("const char* version_text()", cpp)
        self.assertIn("const char* volatile slot = kVersionSlot;", cpp)

    def test_tag(self):
        self.git("tag", "v9.8.7")
        self.assertEqual(self.slot_text(self.run_script()), "v9.8.7")

    def test_builders_tag_is_not_the_release(self):
        # the builder files' release tag (builders-<version>) on a newer commit never names the build (the 0.14.3 Linux
        # kit said builders-0.14.1-503-g...: fix-release-version-stamp-0144)
        self.git("tag", "v9.8.7")
        with open(os.path.join(self.repo, "b.txt"), "w") as f:
            f.write("b\n")
        self.git("add", "b.txt")
        self.git("-c", "user.name=t", "-c", "user.email=t@example.invalid", "commit", "-q", "-m", "b")
        self.git("tag", "builders-9.9.9")
        text = self.slot_text(self.run_script())
        self.assertTrue(text.startswith("v9.8.7-1-g"), text)

    def test_builders_tag_alone_gives_the_commit(self):
        self.git("tag", "builders-9.9.9")
        self.assertEqual(self.slot_text(self.run_script()), self.git("rev-parse", "--short", "HEAD"))

    def test_forced_text_is_cleaned_and_cut(self):
        self.assertEqual(self.slot_text(self.run_script("-DCOOP_VERSION_TEXT=v1.2.3 rc\"1")), "v1.2.3_rc_1")
        self.assertEqual(len(self.slot_text(self.run_script("-DCOOP_VERSION_TEXT=" + "x" * 300))), vs.ROOM)

    def test_unchanged_text_is_not_rewritten(self):
        self.run_script()
        old = os.stat(self.out).st_mtime_ns
        os.utime(self.out, ns=(old - 10**9, old - 10**9))
        self.run_script()
        self.assertEqual(os.stat(self.out).st_mtime_ns, old - 10**9)

    def test_generated_slot_reads_back(self):
        self.git("tag", "v0.0.1")
        cpp = self.run_script()
        text = self.slot_text(cpp)
        self.assertEqual(vs.read_bytes(fake_binary(text)), "v0.0.1")


if __name__ == "__main__":
    unittest.main()
