"""Compile a header-heavy push on several runners (ci-windows-header-heavy-build-time-0152).

A merge that changes a wide header (coop/protocol messages, lichii/hook/coop_puppet.h) makes build.yml's windows job
recompile 300 to 480 files: 51 to 71 min on one 4-core runner. Job windows-objects compiles them on SLICES runners
first; sccache stores the objects in the Actions cache and the windows job, which waits for them, gets hits. It only fills the
cache: the windows job still builds, links and tests everything itself, also when a slice failed or did not run.

  compile_slices.py fanout --before <sha>       prints objects=true|false for $GITHUB_OUTPUT: does the push before..HEAD
                                                make at least MIN_FILES .cpp files recompile? (scope job; any doubt = false,
                                                the windows job then compiles alone, as before)
  compile_slices.py build --dir build --slice I  compiles slice I (1..SLICES) of a configured Ninja build folder
"""
import argparse
import json
import os
import re
import subprocess
import sys

SLICES = 4          # build.yml windows-objects: matrix part [1, 2, 3, 4] (tools/tests/test_compile_slices.py)
MIN_FILES = 40      # fewer files than this compile in the windows job in less time than the slices take to start
CODE_DIRS = ("coop/", "hookshot/", "lichii/hook/", "server/", "steam_link/", "tests/", "tools/coop_test/")
CODE = (".cpp", ".c", ".hpp", ".h", ".inc")
UNITS = (".cpp", ".c")
INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*[<"]([^">]+)[">]', re.M)
FLAGS = re.compile(r"CMAKE_|GIT_TAG|_compile_|include_directories|[ (]option\(|^.option\(", re.I)
MAX_COMMAND = 24000  # characters of object names per cmake call (Windows allows 32767 in all)


def recompiled(changed, sources):
    """The .cpp / .c files of sources ({path: text}) that a change of the paths in changed recompiles: themselves and
    every file that includes one, through other headers too. Includes match by file name: too many rather than too few."""
    readers = {}
    for path, text in sources.items():
        for inc in INCLUDE.findall(text):
            readers.setdefault(inc.replace("\\", "/").rsplit("/", 1)[-1], []).append(path)
    todo = [f for f in changed if f.endswith(CODE) and f.startswith(CODE_DIRS)]
    seen = set(todo)
    while todo:
        for reader in readers.get(todo.pop().rsplit("/", 1)[-1], ()):
            if reader not in seen:
                seen.add(reader)
                todo.append(reader)
    return {f for f in seen if f.endswith(UNITS) and f in sources}


def cmake_files(changed):
    return [f for f in changed if f == "CMakeLists.txt" or (f.startswith("cmake/") and f.endswith(".cmake")) or
            (f.endswith("/CMakeLists.txt") and f.startswith(CODE_DIRS))]


def flags_changed(diff):
    """True when a diff of CMake files touches a line that can change many compile commands. (A new test only adds its
    file to a list.)"""
    return any(re.match(r"[-+]\s*[^#\s]", l) and not l.startswith(("---", "+++")) and FLAGS.search(l)
               for l in diff.splitlines())


def fanout(before, root="."):
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
    import ci_scope
    changed = ci_scope.pushed_files(before)
    if changed is None:
        return False, "unknown diff"
    cmake = cmake_files(changed)
    if cmake and flags_changed(ci_scope.git("diff", "-U0", "--no-renames", before, "HEAD", "--", *cmake)):
        return True, "compile flags changed"
    if not any(f.endswith(CODE) and f.startswith(CODE_DIRS) for f in changed):
        return False, "no C++ file changed"
    sources = {}
    for f in ci_scope.git("ls-files").splitlines():
        if f.endswith(CODE) and f.startswith(CODE_DIRS) and os.path.isfile(os.path.join(root, f)):
            with open(os.path.join(root, f), encoding="utf-8", errors="replace") as fh:
                sources[f] = fh.read()
    n = len(recompiled(changed, sources))
    return n >= MIN_FILES, "about %d files recompile" % n


def weight(obj, size):
    """Relative compile time of an object: a fixed part (headers) and its file's size; code outside tests/ is optimized,
    about 3 times the time per byte (measured: with this the 4 slices were within 5% of each other)."""
    return 8000 + size * (1 if obj.startswith("tests/") else 3)


def split(objects, slices=SLICES):
    """objects: {object: weight}. A list of slices, each a list of objects; every object is in exactly one."""
    bins = [[0, []] for _ in range(slices)]
    for obj in sorted(objects, key=lambda o: (-objects[o], o)):
        least = min(bins, key=lambda b: b[0])
        least[0] += objects[obj]
        least[1].append(obj)
    return [b[1] for b in bins]


def build_objects(build_dir):
    """{object path as Ninja names it: weight} of every C and C++ object of the build (ninja -t compdb: no extra CMake
    setting, so the slices configure exactly as the windows job does)."""
    text = subprocess.run(["ninja", "-C", build_dir, "-t", "compdb"], capture_output=True, encoding="utf-8",
                          errors="replace", check=True).stdout
    out = {}
    for c in json.loads(text[text.index("["):]):
        obj = c["output"].replace("\\", "/")
        if not obj.endswith((".obj", ".o")):
            continue   # (links, archives)
        src = os.path.join(c["directory"], c["file"])
        out[obj] = weight(obj, os.path.getsize(src) if os.path.isfile(src) else 0)   # (a generated file: not there yet)
    return out


def batches(objects, limit=MAX_COMMAND):
    out, size = [[]], 0
    for o in objects:
        if out[-1] and size + len(o) + 3 > limit:
            out.append([])
            size = 0
        out[-1].append(o)
        size += len(o) + 3
    return out


def build(build_dir, part, jobs):
    mine = split(build_objects(build_dir))[part - 1]
    print("slice %d of %d: %d objects" % (part, SLICES, len(mine)), flush=True)
    code = 0
    for names in batches(mine):
        # (-k 0: a file that does not compile stops nothing else; the windows job shows the error)
        code = subprocess.call(["cmake", "--build", build_dir, "--parallel", str(jobs), "--target"] + names +
                               ["--", "-k", "0"]) or code
    return code


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = p.add_subparsers(dest="command", required=True)
    f = sub.add_parser("fanout")
    f.add_argument("--before", default="")
    b = sub.add_parser("build")
    b.add_argument("--dir", default="build")
    b.add_argument("--slice", type=int, required=True, choices=range(1, SLICES + 1))
    b.add_argument("--jobs", type=int, default=os.cpu_count() or 4)
    a = p.parse_args(argv)
    if a.command == "build":
        return build(a.dir, a.slice, a.jobs)
    try:
        yes, why = fanout(a.before)
    except Exception as e:   # (never a red scope job: every C++ job needs it)
        yes, why = False, "error: %s" % e
    print("objects=%s" % ("true" if yes else "false"))
    print("compile slices: %s (%s)" % ("yes" if yes else "no", why), file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
