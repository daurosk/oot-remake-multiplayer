"""Any client of a session's game bridge counts as a tester command for the session's idle watchdog (live.py).

Why (NEXT16, 2026-11-24): a script or tool that talked to a game's bridge directly (the play-test port, or the
control pipe) did not touch the session's `active` file, so the 10-minute idle watchdog read the tester as gone and
quit both games in the middle of a run. Only live.py's own commands and mcp_playtest.py touched it.

How: `live.py start` writes one small file per bridge of its games (the play-test port, the control pipe) into a
folder of the temp directory; the file holds the session folder. Every request that hookshot.Bridge or
playtest_client.Client sends on such a bridge calls touch(key), which sets the modified time of that session's
`active` file (at most once every THROTTLE_S per bridge). A bridge with no file, a session folder that is gone or
any error: nothing happens, a client never fails because of this. The session's close removes its files.
Standard library only.
"""
import os
import re
import tempfile
import time

DIR = os.path.join(tempfile.gettempdir(), "oot-playtest-sessions")
ACTIVE = "active"        # the session folder's idle-clock file (live.py active_file)
THROTTLE_S = 2.0
_SAFE = re.compile(r"[^A-Za-z0-9_.-]")
_last = {}


def port_key(port):
    return "port-%d" % int(port)


def pipe_key(name):
    return "pipe-%s" % str(name).replace("\\\\.\\pipe\\", "")   # (with or without the pipe prefix: hookshot.pipe_name)


def _file(key, folder=None):
    return os.path.join(folder or DIR, _SAFE.sub("_", str(key))[:100] + ".txt")


def register(keys, session, folder=None):
    """Names `session` (its folder) as the owner of each bridge key. Returns the keys written."""
    folder = folder or DIR
    os.makedirs(folder, exist_ok=True)
    done = []
    for key in keys:
        path = _file(key, folder)
        tmp = path + ".%d.tmp" % os.getpid()
        with open(tmp, "w", encoding="utf-8") as f:
            f.write(os.path.abspath(session))
        os.replace(tmp, path)
        done.append(key)
    return done


def unregister(keys, session, folder=None):
    """Removes each key's file while it still names `session` (another session may own the bridge by now)."""
    for key in keys:
        path = _file(key, folder)
        try:
            with open(path, encoding="utf-8") as f:
                owner = f.read().strip()
            if os.path.normcase(owner) == os.path.normcase(os.path.abspath(session)):
                os.remove(path)
        except OSError:
            pass


def owner(key, folder=None):
    """The session folder that owns this bridge, or None."""
    try:
        with open(_file(key, folder), encoding="utf-8") as f:
            return f.read().strip() or None
    except OSError:
        return None


def touch(key, folder=None, clock=time.monotonic):
    """A client used this bridge now: the owning session's idle clock restarts. Never raises. True when it touched."""
    try:
        now = clock()
        k = (folder or DIR, key)
        if now - _last.get(k, -1e9) < THROTTLE_S:
            return False
        _last[k] = now
        session = owner(key, folder)
        if not session or not os.path.isdir(session):
            return False
        path = os.path.join(session, ACTIVE)
        with open(path, "a", encoding="utf-8"):
            pass
        os.utime(path, None)
        return True
    except Exception:
        return False
