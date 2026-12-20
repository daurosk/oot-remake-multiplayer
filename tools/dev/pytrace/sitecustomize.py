"""Input tracer for tools/dev/pytools.py's result cache (row bs-2, design-build-seconds-0144 3.2).

pytools.py puts this folder first on PYTHONPATH and sets COOP_PYTRACE_DIR for a step it may cache. Every python process of
that step (also child pythons, which inherit both) then writes one file in that folder, one line per path:
  R <path>   a file the process opened for reading (an imported module's source for its .pyc)
  W <path>   a file it opened for writing (an output, not an input)
  D <path>   a directory it listed (os.listdir / os.scandir: glob, os.walk, pathlib)
  U <why>    something it cannot follow: a child that is not a traced python. pytools.py then never caches the step.
Without COOP_PYTRACE_DIR this file does nothing. Either way it runs the next sitecustomize on sys.path, if there is one.
Standard library only."""
import os
import sys


def _chain():
    """Run the sitecustomize this one hides (a venv or distribution may have its own)."""
    try:
        import importlib.machinery
        import importlib.util
        here = os.path.normcase(os.path.dirname(os.path.abspath(__file__)))
        rest = [p for p in sys.path if os.path.normcase(os.path.abspath(p or os.curdir)) != here]
        spec = importlib.machinery.PathFinder.find_spec("sitecustomize", rest)
        if spec is None or spec.loader is None or not spec.origin:
            return
        if os.path.normcase(os.path.abspath(spec.origin)) == os.path.normcase(os.path.abspath(__file__)):
            return
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
    except Exception:   # a broken sitecustomize elsewhere must not break the step; python itself ignores it the same way
        pass


def _python_name(path):
    """True for a python interpreter's file name (python, python3, python3.13, pythonw, python.exe ...)."""
    # (either separator: a Windows path read on Linux too, as the CI python-tools job runs the tests)
    base = str(path).replace("\\", "/").rsplit("/", 1)[-1].lower()
    if base.endswith(".exe"):
        base = base[:-4]
    if not base.startswith("python"):
        return False
    rest = base[len("python"):]
    if rest.endswith("w"):
        rest = rest[:-1]
    if rest.endswith("_d"):
        rest = rest[:-2]
    return all(c.isdigit() or c == "." for c in rest)


def _split_command(line):
    """Windows command line -> words (quotes kept out); good enough to find the program and python's own flags."""
    out, cur, quoted, any_ = [], [], False, False
    for c in line:
        if c == '"':
            quoted, any_ = not quoted, True
        elif c in " \t" and not quoted:
            if cur or any_:
                out.append("".join(cur))
            cur, any_ = [], False
        else:
            cur.append(c)
    if cur or any_:
        out.append("".join(cur))
    return out


def _blind_flags(words):
    """python's own options before -c/-m/the script: -I, -E or -S keep this tracer out of the child."""
    k = 0
    while k < len(words):
        w = str(words[k])
        if not w.startswith("-") or w == "-" or w.startswith("--"):
            return False
        opts = w[1:]
        for j, c in enumerate(opts):
            if c in "IES":
                return True
            if c in "cm":
                return False
            if c in "XW":
                if j == len(opts) - 1:
                    k += 1   # its value is the next word
                break
        k += 1
    return False


def _env_traced(env, trace_dir, tracer_dir):
    """A child env (None: this process's) still carries the trace folder and this tracer on PYTHONPATH."""
    if env is None:
        env = os.environ
    got, path = None, None
    try:
        for k, v in env.items():
            if isinstance(k, bytes):
                k = os.fsdecode(k)
                v = os.fsdecode(v)
            ku = k.upper() if os.name == "nt" else k
            if ku == "COOP_PYTRACE_DIR":
                got = v
            elif ku == "PYTHONPATH":
                path = v
    except Exception:
        return False
    if got is None or os.path.normcase(os.path.abspath(got)) != trace_dir:
        return False
    return any(os.path.normcase(os.path.abspath(p)) == tracer_dir for p in (path or "").split(os.pathsep) if p)


def _install(trace_dir):
    import itertools
    import threading
    after_popen = threading.local()   # _winapi.CreateProcess right after subprocess.Popen is that same child
    tracer_dir = os.path.normcase(os.path.dirname(os.path.abspath(__file__)))
    trace_dir = os.path.normcase(os.path.abspath(trace_dir))
    name = os.path.join(trace_dir, "%d-%d.trace" % (os.getpid(), id(sys) & 0xFFFFFF))
    for n in itertools.count():
        try:
            f = open(name if n == 0 else "%s.%d" % (name, n), "x", encoding="utf-8", buffering=1, newline="\n")
            break
        except FileExistsError:
            continue
        except OSError:
            return   # no trace file: pytools.py sees no trace for this process only if it is the step's first one
    seen = set()
    write_ops = os.O_WRONLY | os.O_RDWR | os.O_APPEND | os.O_CREAT | os.O_TRUNC
    cache_dir = os.sep + "__pycache__" + os.sep
    abspath, fspath, fsdecode = os.path.abspath, os.fspath, os.fsdecode

    def line(kind, text):
        key = kind + "\t" + text
        if key in seen:
            return
        seen.add(key)
        try:
            f.write(key.replace("\n", " ") + "\n")
        except Exception:
            pass

    def path_of(p):
        if p is None:
            return abspath(os.curdir)
        if isinstance(p, int):
            return None
        p = fspath(p)
        if isinstance(p, bytes):
            p = fsdecode(p)
        return abspath(p)

    def source_of(pyc):
        """.../__pycache__/name.cpython-313.pyc -> .../name.py (the .py is what decides the module)."""
        folder, base = os.path.split(pyc)
        return os.path.join(os.path.dirname(folder), base.split(".", 1)[0] + ".py")

    def child(program, words, env):
        if program is None and words:
            program = words[0]
        if program is None or not _python_name(program):
            line("U", "child %s" % os.path.basename(str(program)))
        elif _blind_flags(words[1:]):
            line("U", "python child with -I/-E/-S")
        elif not _env_traced(env, trace_dir, tracer_dir):
            line("U", "python child without the tracer in its env")

    def hook(event, args):
        try:
            if event == "open":
                p = path_of(args[0])
                if p is None:
                    return
                mode, flags = args[1], args[2]
                if (mode is not None and any(c in mode for c in "wax+")) or (mode is None and flags & write_ops):
                    line("W", p)
                elif cache_dir in p and p.endswith(".pyc"):
                    line("R", source_of(p))
                else:
                    line("R", p)
            elif event in ("os.listdir", "os.scandir"):
                p = path_of(args[0])
                if p is not None:
                    line("D", p)
            elif event == "subprocess.Popen":
                program, words, env = args[0], args[1], args[3]
                if isinstance(words, (str, bytes)):
                    words = _split_command(fsdecode(words))
                else:
                    words = [fsdecode(fspath(w)) for w in words]
                child(program, words, env)
                after_popen.flag = True
            elif event == "_winapi.CreateProcess":
                # Popen's own CreateProcess was judged above (and python 3.13 passes no usable command line here).
                # Otherwise it is multiprocessing starting a python with this env: judge the env.
                if getattr(after_popen, "flag", False):
                    after_popen.flag = False
                elif not _env_traced(None, trace_dir, tracer_dir):
                    line("U", "python child without the tracer in its env")
            elif event in ("os.system", "os.exec", "os.spawn", "os.posix_spawn", "os.startfile", "pty.spawn"):
                line("U", event)
        except Exception as e:   # never break the step; a trace we could not read is a step we do not cache
            line("U", "tracer error %s on %s" % (type(e).__name__, event))

    line("S", " ".join(str(a) for a in getattr(sys, "argv", []))[:300] or sys.executable)
    sys.addaudithook(hook)


if os.environ.get("COOP_PYTRACE_DIR") and hasattr(sys, "addaudithook"):
    try:
        _install(os.environ["COOP_PYTRACE_DIR"])
    except Exception:
        pass
_chain()
