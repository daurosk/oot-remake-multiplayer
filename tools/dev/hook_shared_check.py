"""tools/dev/hook_shared_check.py <build dir> [file names...]: the hook files the unit tests take from the module (bs-4).

tests/CMakeLists.txt archives hookshot_coop's own objects of the code files both build (coop_tests_code), except the
files in coop_tests_per_build_files. That is only right while such a file comes out of the preprocessor the same with
the module's flags as with the tests' (COOP_DEBUG_PANELS, COOP_ENEMY_FORMS_BUILT, LICHII_COOP and the include order
differ). This runs cl /EP both ways for each shared file (or the named module files) and prints SAME or DIFFERS;
exit 1 when one differs: add it to coop_tests_per_build_files. Windows + MSVC build dir (Ninja) only; about 6 s a file.
"""
import concurrent.futures
import hashlib
import json
import os
import re
import subprocess
import sys

VSWHERE = r"C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"


def vcvars():
    out = subprocess.run([VSWHERE, "-latest", "-products", "*", "-property", "installationPath"],
                         capture_output=True, text=True, check=True).stdout.strip()
    return os.path.join(out, "VC", "Auxiliary", "Build", "vcvars64.bat")


def flags(command):
    """The command without the compiler, its output and its source, and with /EP (sccache prefix dropped too)."""
    rest = command.split('cl.exe"', 1)[1] if 'cl.exe"' in command else command.split("cl.exe", 1)[1]
    rest = re.sub(r"/Fo\S+|/Fd\S+|/FS|/showIncludes|-Dhookshot_coop_EXPORTS", " ", rest)
    return re.sub(r"\s-c\s+.*$", " ", rest) + " /EP "   # (the source path may hold spaces)


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    build = argv[1]
    only = set(argv[2:])
    db = json.loads(subprocess.run(["ninja", "-C", build, "-t", "compdb"], capture_output=True, text=True,
                                   check=True).stdout)
    ninja = open(os.path.join(build, "build.ninja"), encoding="utf-8", errors="replace").read()
    lib = next(line for line in ninja.splitlines() if re.match(r"build tests[\\/]coop_tests_code\.(lib|a):", line))
    shared = set(re.findall(r"hookshot_coop\.dir\S*?[\\/]([\w.]+?)\.(?:obj|o)\b", lib))
    template = next(e for e in db if "coop_tests_code.dir" in e["command"])
    module = {os.path.basename(e["file"]): e for e in db if "hookshot_coop.dir" in e["command"]}
    names = sorted(only) if only else sorted(shared)   # (named files: checked whether they are shared or not)
    bat = vcvars()

    def ep(command, directory, source):
        cmd = f'call "{bat}" >nul && cl {flags(command)} "{source}"'
        run = subprocess.run(cmd, shell=True, cwd=directory, capture_output=True)   # (cmd.exe, its own quoting)
        if run.returncode != 0 or not run.stdout.strip():
            raise SystemExit(f"hook_shared_check: cl /EP failed for {source}: {run.stderr.decode(errors='replace')[-400:]}")
        return hashlib.sha256(re.sub(rb"\s+", b" ", run.stdout)).hexdigest()

    def one(name):
        e = module[name]
        source = e["file"] if os.path.isabs(e["file"]) else os.path.join(e["directory"], e["file"])
        same = ep(e["command"], e["directory"], source) == ep(template["command"], template["directory"], source)
        return name, same

    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        results = list(pool.map(one, names))
    bad = [n for n, same in results if not same]
    for n, same in results:
        print(("SAME    " if same else "DIFFERS ") + n)
    print(f"hook_shared_check: {len(results) - len(bad)} same, {len(bad)} differ")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
