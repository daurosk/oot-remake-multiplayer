#!/usr/bin/env python3
"""patches-v4 0022 (v3 0008 on v4's staged saves; design-v3-to-v4-test-move-0145 P1-A): the account save switched between
folders (the player's own save/<uid>, a guest's <uid>-coop, the multiplayer saves' <uid>-mp) through the module's
hos_coop_fs_save_remount, run through Longshot's own nn::fs HLEs without a game. Every folder must stage in its own
work copy and publish only into itself at Commit: going back to the own folder after a session as a guest writes the
player's own save, never the co-op folder. Run on Longshot 4's source with patches-v4 applied
(tools/ci/longshot_v4_tree.sh), on Linux:
    python -I -B save_remount_v4_test.py <patched source> [--cc gcc] [--cxx g++]
Built with Longshot's own harness for host/nn_fs.c, host/tests/fs/save_commit.cpp (its Fs driver, stubs and --wrap
list, as host/tests/fs/tests.cmake builds fs_save_commit), with one case of ours added after it; only ours is run. The
text rules of 0022 (the mods' save data on the module's folder) stay in coop_save_remount_test.py --v4-text.
Exit status 0 when all hold.
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

WRAPS = ("hos_romfs_file_read", "MoveFileExA", "DeleteFileA", "CloseHandle", "FlushFileBuffers", "pthread_rwlock_wrlock",
         "pthread_rwlock_rdlock", "Sleep")

CASE = r'''
#include "%(harness)s"
extern "C" int hos_coop_fs_save_remount(const char* root);
extern "C" int hos_coop_fs_save_root(char* out, size_t cap);
extern "C" void hos_coop_close(void) {}   // (hos_close_finish's call into the module, host/coop_bridge.c: none here)
static std::string coop_root() {
  char b[4096];
  REQUIRE(hos_coop_fs_save_root(b, sizeof b) == 1);
  std::string s(b);
  std::replace(s.begin(), s.end(), '\\', '/');   // (nn_fs.c joins with Windows' separator; the Linux layer takes both)
  return fs::path(s).lexically_normal().string();
}
static std::string norm(const fs::path& p) { return p.lexically_normal().string(); }
static void coop_save(Fs& f, const std::string& d) {
  f.call(H_create, {f.path("progress.sav"), 0});   // (already there: refused, and the file is overwritten below)
  const uint64_t h = f.open("progress.sav");
  REQUIRE(f.call(H_resize, {h, d.size()}) == 0);
  REQUIRE(f.write(h, d) == 0);
  f.close(h);
  REQUIRE_MESSAGE(f.commit() == 0, f.text());
}
TEST_CASE("coop remount: own, guest, own, guest, multiplayer, own again, the game's own mount; each folder only itself") {
  Fs f = fresh("coop-remount");
  const fs::path own = f.root / "save" / UID, coop = f.root / "save" / (std::string(UID) + "-coop"),
                 mp = f.root / "save" / (std::string(UID) + "-mp");
  auto got = [&](const fs::path& d) { return there(d / "progress.sav") ? rd(d / "progress.sav") : std::string("(none)"); };
  auto work = [&](const std::string& n) { return rd(f.root / "save-work" / n / "progress.sav"); };
  f.mount();
  coop_save(f, "own-1");
  CHECK(got(own) == "own-1");
  CHECK(coop_root() == norm(own));
  CHECK(coop_root() == norm(own));   // (asking twice keeps no lock: the remount below would wait for ever)
  // a guest: <uid>-coop, in its own work copy
  REQUIRE_MESSAGE(hos_coop_fs_save_remount(coop.c_str()) == 1, f.text());
  CHECK(coop_root() == norm(coop));
  coop_save(f, "guest-1");
  CHECK(got(own) == "own-1");
  CHECK(got(coop) == "guest-1");
  CHECK(work(std::string(UID) + "-coop") == "guest-1");
  // back to the own folder: Longshot's own work copy save-work/<uid>, published into own only
  REQUIRE_MESSAGE(hos_coop_fs_save_remount(own.c_str()) == 1, f.text());
  CHECK(coop_root() == norm(own));
  coop_save(f, "own-2");
  CHECK(got(own) == "own-2");
  CHECK(got(coop) == "guest-1");
  CHECK(work(UID) == "own-2");
  CHECK(work(std::string(UID) + "-coop") == "guest-1");
  // a guest again, then the multiplayer saves: a third folder, a third work copy
  REQUIRE(hos_coop_fs_save_remount(coop.c_str()) == 1);
  coop_save(f, "guest-2");
  REQUIRE(hos_coop_fs_save_remount(mp.c_str()) == 1);
  CHECK(coop_root() == norm(mp));
  coop_save(f, "mp-1");
  CHECK(got(own) == "own-2");
  CHECK(got(coop) == "guest-2");
  CHECK(got(mp) == "mp-1");
  CHECK(work(std::string(UID) + "-mp") == "mp-1");
  // the own folder named another way (a trailing separator) is still the own folder
  REQUIRE(hos_coop_fs_save_remount((own.string() + "/").c_str()) == 1);
  coop_save(f, "own-3");
  CHECK(got(own) == "own-3");
  CHECK(got(coop) == "guest-2");
  // the game mounts its save again (a title reload, Try Again): the folder switched to stays
  REQUIRE(hos_coop_fs_save_remount(coop.c_str()) == 1);
  f.unmount();
  f.mount();
  CHECK(coop_root() == norm(coop));
  coop_save(f, "guest-3");
  CHECK(got(own) == "own-3");
  CHECK(got(coop) == "guest-3");
  CHECK(got(mp) == "mp-1");
  f.unmount();
  std::vector<std::string> works;
  for (auto& e : fs::directory_iterator(f.root / "save-work"))
    if (e.is_directory()) works.push_back(e.path().filename().string());
  std::sort(works.begin(), works.end());
  CHECK(works == std::vector<std::string>{UID, std::string(UID) + "-coop", std::string(UID) + "-mp"});
}
'''


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("source", type=Path)
    ap.add_argument("--cc", default="gcc")
    ap.add_argument("--cxx", default="g++")
    a = ap.parse_args()
    src = a.source.resolve()
    fs_c = (src / "host" / "nn_fs.c").read_text(encoding="utf-8")
    if "int hos_coop_fs_save_remount(const char *root)" not in fs_c:
        sys.exit("FAIL: host/nn_fs.c has no hos_coop_fs_save_remount (patches-v4 0022 not applied)")
    harness = src / "host" / "tests" / "fs" / "save_commit.cpp"
    if not harness.is_file():
        sys.exit("FAIL: %s is missing (Longshot's nn_fs harness)" % harness)
    inc = ["-I", str(src / "tests/support/a64_stub"), "-I", str(src / "host"), "-I", str(src / "host/posix"),
           "-I", str(src / "tests/support"), "-I", str(src / "third_party/doctest"), "-D_GNU_SOURCE", "-DA64_WRITE_TRACK"]
    with tempfile.TemporaryDirectory(prefix="save-remount-v4-") as t:
        t = Path(t)
        (t / "case.cpp").write_text(CASE % {"harness": harness.as_posix()}, encoding="utf-8")
        # (the stubs' cut of hos_close.c, host/tests/fs/cuts.toml, made by Longshot's own cutter as its CMake does)
        (t / "cut").mkdir()
        r = subprocess.run([sys.executable, "-I", str(src / "tests/tools/cuts.py"), "cut", "fs_close_finish",
                            str(t / "cut" / "fs_close_finish.inc"), "--dir", str(src / "host/tests/fs")],
                           capture_output=True, text=True, cwd=src)
        if r.returncode:
            sys.exit("FAIL: the cut fs_close_finish:\n" + (r.stdout + r.stderr)[-3000:])
        inc += ["-I", str(t)]
        units = [(a.cxx, t / "case.cpp", ["-std=c++20"]), (a.cxx, src / "tests/support/doctest_impl.cpp", ["-std=c++20"])]
        units += [(a.cc, src / p, ["-std=gnu11"]) for p in ("host/tests/fs/save_commit_stubs.c", "host/nn_fs.c", "host/romfs.c",
                                                            "host/romfs_index.c", "host/posix/win32_posix.c")]
        objs = []
        for i, (cc, f, std) in enumerate(units):
            o = t / ("%d.o" % i)
            r = subprocess.run([cc, *std, "-O1", "-w", *inc, "-c", str(f), "-o", str(o)], capture_output=True, text=True)
            if r.returncode:
                sys.exit("FAIL: %s did not compile:\n%s" % (f, (r.stdout + r.stderr)[-3000:]))
            objs.append(str(o))
        exe = t / "save_remount"
        r = subprocess.run([a.cxx, *objs, *("-Wl,--wrap=" + w for w in WRAPS), "-ldl", "-lpthread", "-o", str(exe)],
                           capture_output=True, text=True)
        if r.returncode:
            sys.exit("FAIL: the harness did not link:\n" + (r.stdout + r.stderr)[-3000:])
        env = dict(os.environ, HOS_FS_TRACE="1", LS_BUILD=str(t))   # (check.h's TempDir: under LS_BUILD/tmp)
        for k in ("HOS_SAVE_DIR", "LONGSHOT_PROFILE"):
            env.pop(k, None)
        r = subprocess.run([str(exe), "-tc=coop remount*"], capture_output=True, text=True, env=env, cwd=t, timeout=300)
        out = (r.stdout + r.stderr).strip()
        if r.returncode or "1 passed" not in out:
            sys.exit("FAIL: patches-v4 0022's folder switch:\n" + out[-4000:])
        print(out.splitlines()[-1])
    print("save_remount_v4_test: ok (own, guest, own, guest, multiplayer, own again, the game's own mount; "
          "each folder written only into itself)")


if __name__ == "__main__":
    main()
