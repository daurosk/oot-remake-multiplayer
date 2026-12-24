# SPDX-License-Identifier: GPL-3.0-or-later
"""`screenshot` with `window`: the game's window as the screen shows it, Longshot's overlays (its menu, co-op's pages,
name tags) included. The game's own shot is taken before those are drawn. Only the game's client area is copied, and
only while nine points of it are its own window, so another program's window over the game is not copied (a small one between the points still could be). Windows."""
import ctypes
import os
import sys
import time

POINTS = (0.02, 0.5, 0.98)


def covered(client, pid, owner_at):
    """The first of the nine points that is not game `pid`'s window, else None. owner_at(x, y) -> a pid."""
    l, t, r, b = client
    for fx in POINTS:
        for fy in POINTS:
            at = (l + int((r - l - 1) * fx), t + int((b - t - 1) * fy))
            if owner_at(*at) != pid:
                return at
    return None


def _owner_at(x, y):
    from ctypes import wintypes
    u = ctypes.windll.user32
    u.WindowFromPoint.argtypes, u.WindowFromPoint.restype = [wintypes.POINT], wintypes.HWND
    owner = wintypes.DWORD()
    u.GetWindowThreadProcessId(u.WindowFromPoint(wintypes.POINT(x, y)), ctypes.byref(owner))
    return owner.value


def _raise(pid):
    """The game's window on top without giving it the focus (a focused game reads the keyboard)."""
    from ctypes import wintypes
    u = ctypes.windll.user32

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def each(h, _):
        owner = wintypes.DWORD()
        u.GetWindowThreadProcessId(h, ctypes.byref(owner))
        if owner.value == pid and u.IsWindowVisible(h):
            for after in (-1, -2):   # topmost, then not: above the others, not stuck there
                u.SetWindowPos(wintypes.HWND(h), wintypes.HWND(after), 0, 0, 0, 0, 0x0001 | 0x0002 | 0x0010)
        return True
    u.EnumWindows(each, 0)


def take(session, tag, path):
    """Saves game `tag`'s window to path; ValueError with the reason."""
    if sys.platform != "win32":
        raise ValueError("window: Windows only; take the shot without it")
    if not session:
        raise ValueError("window: needs --session (games from live.py start)")
    try:
        from PIL import ImageGrab
    except ImportError:
        raise ValueError("window: Pillow is not installed (python -m pip install pillow)")
    ingame = os.path.join(os.path.dirname(os.path.abspath(__file__)), "ingame")
    if ingame not in sys.path:
        sys.path.append(ingame)
    import windowshot   # (only here: it loads the in-game tests' modules)
    try:
        pid = windowshot.session_pids(session).get(tag)
    except Exception as e:
        raise ValueError(str(e))
    if not pid:
        raise ValueError("window: the session's pids.json names no process for game %s" % tag)
    u = ctypes.windll.user32
    old = None
    if hasattr(u, "SetThreadDpiAwarenessContext"):
        u.SetThreadDpiAwarenessContext.restype = ctypes.c_void_p
        u.SetThreadDpiAwarenessContext.argtypes = [ctypes.c_void_p]
        old = u.SetThreadDpiAwarenessContext(ctypes.c_void_p(-4))   # real pixels, as ImageGrab counts them
    try:
        _raise(pid)
        time.sleep(0.2)
        bounds = windowshot.window_bounds(pid)
        if not bounds or bounds[1][2] - bounds[1][0] < 100:
            raise ValueError("window: game %s has no window on the screen (minimised or closed)" % tag)
        at = covered(bounds[1], pid, _owner_at)
        if at:
            raise ValueError("window: another window covers game %s at %d,%d: move it off the game and call again "
                             "(coord/game-windows.ps1 puts the games side by side)" % (tag, at[0], at[1]))
        os.makedirs(os.path.dirname(path), exist_ok=True)
        ImageGrab.grab(bbox=bounds[1], all_screens=True).save(path)
    finally:
        if old:
            u.SetThreadDpiAwarenessContext(ctypes.c_void_p(old))
    return path
