"""tools/dev/store.py: the local store of builder sets (row bs-8, design-build-seconds-0144 3.7)."""
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
import store  # noqa: E402

# a stand-in for tools/release/squadala_builder.py's relist (bs-6): renames every file to the version, one list per platform
STUB = '''
import json, os, shutil
def read_pin(p):
    return {"tag": open(p).read().strip(), "commit": ""}
def relist(listed, files, out, version, release_url, train, pin):
    assert listed["train"] == train
    plats = sorted(listed["platforms"])
    for pl in plats:
        p = listed["platforms"][pl]
        d = os.path.join(out, pl)
        os.makedirs(d)
        new = "squadala-builder-%s-%s" % (version, pl)
        shutil.copyfile(os.path.join(files, p["full"]["name"]), os.path.join(d, new))
        m = dict(listed, version=version, url=release_url, built_as=listed["version"],
                 platforms={pl: dict(p, full=dict(p["full"], name=new), deltas={})})
        json.dump(m, open(os.path.join(d, "squadala-builders.json"), "w"))
    return plats
'''


def git(repo, *a):
    return subprocess.run(["git", "-C", repo] + list(a), capture_output=True, text=True, check=True).stdout.strip()


class Store(unittest.TestCase):
    @classmethod
    def setUpClass(cls):   # one repo for every test (git is slow to start on Windows); a test only adds files it removes
        cls.t0 = tempfile.mkdtemp(prefix="store-test-")
        cls.repo = os.path.join(cls.t0, "repo")
        os.makedirs(cls.repo)
        git(cls.repo, "init", "-q", "-b", "main")
        git(cls.repo, "config", "user.email", "t@example.invalid")
        git(cls.repo, "config", "user.name", "t")
        git(cls.repo, "config", "commit.gpgsign", "false")
        cls.write(cls, "hookshot/PIN-v4", "v4.1.0\n")
        cls.write(cls, "hookshot/patches-v4/0001.patch", "a\n")
        cls.write(cls, "src/a.cpp", "int a;\n")
        cls.c1 = cls.commit(cls, "one")
        cls.write(cls, "src/a.cpp", "int b;\n")          # not a builder input: same key
        cls.c2 = cls.commit(cls, "two")
        cls.write(cls, "hookshot/patches-v4/0002.patch", "b\n")   # a builder input: new key
        cls.c3 = cls.commit(cls, "three")

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.t0, ignore_errors=True)

    def setUp(self):
        self.t = tempfile.mkdtemp(prefix="case-", dir=self.t0)
        self.root = os.path.join(self.t, "store")
        os.environ["OOT_STORE"] = self.root

    def tearDown(self):
        os.environ.pop("OOT_STORE", None)
        stub = os.path.join(self.repo, "tools", "release", "squadala_builder.py")
        if os.path.exists(stub):
            os.remove(stub)
        shutil.rmtree(self.t, ignore_errors=True)

    def write(self, rel, text):
        p = os.path.join(self.repo, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", newline="\n") as f:
            f.write(text)

    def commit(self, msg):
        git(self.repo, "add", "-A")
        git(self.repo, "commit", "-q", "-m", msg)
        return git(self.repo, "rev-parse", "HEAD")

    def commit_tool(self):
        """A commit whose own squadala_builder.py is the stand-in (it is a key input, so a new train)."""
        self.write("tools/release/squadala_builder.py", STUB)
        git(self.repo, "add", "-A")
        git(self.repo, "commit", "-q", "--allow-empty", "-m", "relist tool")
        return git(self.repo, "rev-parse", "HEAD")

    def make_set(self, version, train="", head=None):
        d = tempfile.mkdtemp(dir=self.t, prefix="set-")
        plats = {}
        for pl in ("windows-x64", "linux-x64"):
            n = "squadala-builder-%s-%s" % (version, pl)
            body = ("program %s %s" % (version, pl)).encode()
            with open(os.path.join(d, n), "wb") as f:
                f.write(body)
            plats[pl] = {"full": {"name": n, "size": len(body), "sha256": hashlib.sha256(body).hexdigest()}, "deltas": {}}
        m = {"v": 1, "version": version, "url": "https://example.invalid/o/r/releases/download/builders-%s/" % version,
             "longshot": {"tag": "v4.1.0", "commit": ""}, "decode": [1, 2], "platforms": plats}
        if train:
            m["train"] = train
        with open(os.path.join(d, "squadala-builders.json"), "w") as f:
            json.dump(m, f)
        with open(os.path.join(d, "run.txt"), "w") as f:
            f.write("run=123\nhead=%s\n" % (head or self.c1))
        return d

    def main(self, *a):
        return store.main(list(a))

    def test_key_follows_builder_inputs_only(self):
        self.assertEqual(store.key(self.repo, self.c1), store.key(self.repo, self.c2))
        self.assertNotEqual(store.key(self.repo, self.c1), store.key(self.repo, self.c3))

    def test_put_then_get_same_version_any_commit_of_the_train(self):
        self.assertEqual(self.main("put", "builders", "--dir", self.make_set("0.15.0"), "--repo", self.repo), 0)
        got = store.get_builders(self.root, self.repo, self.c2, "0.15.0")
        self.assertTrue(got and got.endswith("0.15.0"))
        store.check_set(got)
        self.assertIsNone(store.get_builders(self.root, self.repo, self.c3, "0.15.0"))   # other train: a miss
        self.assertEqual(self.main("get", "builders", "--repo", self.repo, "--rev", self.c3, "--version", "0.15.0"), store.MISS)

    def test_put_twice_keeps_the_first_bytes(self):
        self.main("put", "builders", "--dir", self.make_set("0.15.0"), "--repo", self.repo)
        first = os.path.join(store.get_builders(self.root, self.repo, self.c1, "0.15.0"), "store.json")
        with open(first) as f:
            before = f.read()
        self.main("put", "builders", "--dir", self.make_set("0.15.0"), "--repo", self.repo)
        with open(first) as f:
            self.assertEqual(f.read(), before)

    def test_bad_set_is_refused(self):
        d = self.make_set("0.15.0")
        with open(os.path.join(d, "squadala-builder-0.15.0-linux-x64"), "ab") as f:
            f.write(b"x")
        self.assertEqual(self.main("put", "builders", "--dir", d, "--repo", self.repo), 1)
        self.assertFalse(os.path.isdir(os.path.join(self.root, "builders", store.key(self.repo, self.c1), "0.15.0")))

    def test_other_version_without_train_is_a_miss(self):
        r = self.commit_tool()
        self.main("put", "builders", "--dir", self.make_set("0.14.3", head=r), "--repo", self.repo)
        self.assertIsNone(store.get_builders(self.root, self.repo, r, "0.15.0"))

    def test_other_version_with_train_is_relisted_and_stored(self):
        self.main("put", "builders", "--dir", self.make_set("0.14.3", train="a" * 64), "--repo", self.repo)
        self.assertIsNone(store.get_builders(self.root, self.repo, self.c1, "0.15.0"))   # no relist tool: a miss
        r = self.commit_tool()
        self.main("put", "builders", "--dir", self.make_set("0.14.3", train="a" * 64, head=r), "--repo", self.repo)
        os.remove(os.path.join(self.repo, "tools", "release", "squadala_builder.py"))   # r's own tool is used
        got = store.get_builders(self.root, self.repo, r, "0.15.0")
        self.assertTrue(got and got.endswith("0.15.0"))
        m = store.check_set(got)
        self.assertEqual(m["version"], "0.15.0")
        self.assertEqual(sorted(m["platforms"]), ["linux-x64", "windows-x64"])
        self.assertEqual(m["url"], "https://example.invalid/o/r/releases/download/builders-0.15.0/")
        with open(os.path.join(got, "store.json")) as f:
            self.assertEqual(json.load(f)["relisted_from"], "0.14.3")
        self.assertEqual([x for x in os.listdir(os.path.dirname(got)) if x.startswith(".")], [])

    def test_off_switch(self):
        os.environ["OOT_STORE"] = "off"
        self.assertEqual(self.main("put", "builders", "--dir", self.make_set("0.15.0"), "--repo", self.repo), 0)
        self.assertFalse(os.path.exists(self.root))
        self.assertEqual(self.main("get", "builders", "--repo", self.repo, "--rev", self.c1, "--version", "0.15.0"), store.MISS)

    def test_gc_keeps_newest_keys(self):
        self.main("put", "builders", "--dir", self.make_set("0.15.0"), "--repo", self.repo)
        os.utime(os.path.join(self.root, "builders", store.key(self.repo, self.c1)), (1, 1))
        os.utime(os.path.join(self.root, "builders", store.key(self.repo, self.c1), "0.15.0"), (1, 1))
        self.main("put", "builders", "--dir", self.make_set("0.15.1", head=self.c3), "--repo", self.repo)
        self.assertEqual(self.main("gc", "--keep", "1"), 0)
        self.assertEqual(os.listdir(os.path.join(self.root, "builders")), [store.key(self.repo, self.c3)])


if __name__ == "__main__":
    unittest.main()
