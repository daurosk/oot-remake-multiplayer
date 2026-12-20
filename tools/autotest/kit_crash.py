"""The 'Longshot closed unexpectedly' dialog of a game that crashed or was killed (tooling-live-kit-reach-0145).

Every game starts a child '<exe> --crash-watch <game pid>'; when the game dies the watcher shows that dialog, which
stays and blocks the next start of the same home (ingame-proofs-0144-17: the tester closed it by hand). live.py
relaunch closes the watchers of the game it starts again, and only theirs (never another game's), with the window's
own close (CloseMainWindow), never Enter: the dialog's default button, Report, opens a browser.
"""
import os
import re
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "hookshot"))
import hs  # noqa: E402  (run_quiet: no console window flashes, test_no_window)

WATCH = re.compile(r"--crash-watch[\s=]+\"?(\d+)")
WINDOWS = sys.platform == "win32"
LIST_PS = ("Get-CimInstance Win32_Process | Where-Object { $_.CommandLine -like '*--crash-watch*' } | "
           "ForEach-Object { '{0}\t{1}' -f $_.ProcessId, $_.CommandLine }")


def _ps(command, timeout=30):
    r = hs.run_quiet(["powershell", "-NoProfile", "-NonInteractive", "-Command", command], capture_output=True,
                     text=True, timeout=timeout)
    return r.stdout


def list_watchers(run=_ps):
    """[(watcher pid, watched game pid)] of the crash watchers running now (none off Windows)."""
    if not WINDOWS and run is _ps:
        return []
    out = []
    for line in (run(LIST_PS) or "").splitlines():
        pid, _, cmd = line.partition("\t")
        m = WATCH.search(cmd)
        if pid.strip().isdigit() and m:
            out.append((int(pid), int(m.group(1))))
    return out


def close_window(pid, run=_ps):
    run("$p = Get-Process -Id %d -ErrorAction SilentlyContinue; if ($p) { [void]$p.CloseMainWindow() }" % int(pid))


def close_dialogs(game_pids, lister=list_watchers, closer=close_window, alive=None, sleep=time.sleep, wait_s=5.0):
    """Closes the crash watchers (and so their dialogs) of the given game pids. {"closed": [watcher pids gone],
    "left": [watcher pids still there after wait_s]}; both empty when none was found."""
    want = {int(p) for p in game_pids if p}
    hits = [w for w, g in lister() if g in want] if want else []
    for w in hits:
        closer(w)
    left = list(hits)
    waited = 0.0
    while left and waited < wait_s:
        sleep(0.25)
        waited += 0.25
        if alive is not None:
            left = [w for w in left if alive(w)]
        else:
            running = {w for w, _ in lister()}
            left = [w for w in left if w in running]
    return {"closed": [w for w in hits if w not in left], "left": left}
