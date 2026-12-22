#!/usr/bin/env python3
"""local_place.py: where each local co-op game goes on a Linux desktop (design-linux-local-coop phase 2).

The Linux twin of the Windows kit's layout code (scripts/local-coop.ps1 Get-KitLocalMonitors / Get-KitLocalChoice /
Get-KitLocalPlan / Get-KitLocalRects / Get-KitLocalGrid / Get-KitLocalLayout / Get-KitLocalPlayerShape /
Get-KitLocalShapeEnv): the SAME coop-options.ini keys and values (local_layout, local_monitors, local_full, local_share,
local_fit), the same plan. Kit Python only (ctypes on libX11 / libXrandr; nothing to install). Called by local-coop.sh:

  local_place.py plan --data DIR --players N [--frame FILE] [--out FILE] [--profiles LINES]
      The monitors (XRRGetMonitors; each one's work area = its rect less the panels' struts), the plan, and per seat
      the shape switches. Prints lines for local-coop.sh: "say:TEXT" (say and log), "log:TEXT" (log only),
      "env:P:KEY=VALUE" (seat P's HOS_ASPECT, HOS_OUTPUT_RES, OUTPUT_SET, HOS_WINDOW_SIZE), "place:P" (seat P is placed:
      it runs with SDL_VIDEODRIVER=x11), "x11" (the monitors came from X: start the placers). --out keeps the plan
      (JSON) for "place". Exit 3: no X to ask (no DISPLAY, a Wayland session without XWayland, no libX11): the
      "say:" line says why and local-coop.sh does as phase 1 did. --profiles (window memory, design-local-coop-remember-0143
      phase 4): one line per player, the profile of each seat about to start ('' a seat that runs): its window-now.txt
      folded, its own place used (set_own_places), its run-shape.txt slot lines written.
  local_place.py place --plan FILE --player P --pid BUILDER --log FILE [--frame FILE] [--state FILE]
      Runs beside seat P's builder until it ends: each window of its game (found by _NET_WM_PID of the game pid, the
      builder itself or its longshot-game child, up to 120 s) goes to its slot (_NET_MOVERESIZE_WINDOW, else
      XMoveResizeWindow), full screen (_NET_WM_STATE_FULLSCREEN) where the plan says; a new window (Longshot's own
      restart of the seat: a new game process) goes there again, or where --state (the seat's window-now.txt) says the
      old window was (window memory). Logs asked vs got per window; the window frame it
      measured goes to --frame for the next start's sizes.
  local_place.py monitors
      The monitors for local-coop.sh's setup questions (phase 3): "mon<TAB>INDEX<TAB>NAME<TAB>WxH<TAB>PRIMARY" each,
      1 = the leftmost (the numbers local_monitors takes); exit 3 when there is no X to ask.
  local_place.py keep-base --settings FILE ENTRY,ENTRY...
      LONGSHOT_KEEP_BASE for those run entries (kit-paths.ps1 Get-KitV4KeepBase: each <mod id>:<key>'s value in the
      profile's settings.toml, an empty value for no line).

Knobs (tests): KIT_LOCAL_MONITORS (a JSON list of monitors instead of X's: name, x, y, w, h, primary, work
[l, t, r, b]), KIT_LOCAL_PROC (/proc), KIT_LOCAL_WAIT (s, 120), KIT_LOCAL_POLL (s between looks, 0.5).
Tests: tools/release/tests/local_place_test.py (plan math = the Windows rows, a fake X).
"""
import json
import math
import os
import re
import sys
import time

LAYOUTS = ('tile', 'auto', 'monitors', 'side', 'stacked', 'quarters', 'free')
# The window frame (left, top, right, bottom) before one was measured: the Windows kit's 96 dpi fall-back
# (local-coop.ps1 Get-KitLocalFrame: 8 px borders, a 23 px title). The placer measures the real one
# (_NET_FRAME_EXTENTS) and keeps it in --frame for the next start.
FRAME_DEFAULT = (8, 31, 8, 8)


# ---- the kit's coop-options.ini ---------------------------------------------------------------------------------------
def ini_value(text, key):
    """Get-KitLocalIniValue: the last active key = value line (key in any case), a trailing ' # ...' comment off."""
    v = ''
    for line in text.splitlines():
        t = line.strip()
        if t[:1] in ('#', ';'):
            continue
        eq = t.find('=')
        if eq > 0 and t[:eq].strip().lower() == key.lower():
            v = re.sub(r'\s+[#;].*$', '', t[eq + 1:].strip())
    return v


def _list(v, lower=False):
    out = [x.strip().lower() if lower else x.strip() for x in v.split(',')] if v else []
    while out and not out[-1]:
        out.pop()
    return out


def read_choice(data):
    """Get-KitLocalChoice: the layout keys of the kit's coop-options.ini (lower case; '' when not set)."""
    text = ''
    try:
        with open(os.path.join(data, 'coop-options.ini'), encoding='utf-8-sig', errors='replace') as f:   # (a hand edit's UTF-8 mark: fix-coop-ini-bom-0152)
            text = f.read()
    except OSError:
        pass
    return {'Layout': ini_value(text, 'local_layout').lower(), 'Monitors': _list(ini_value(text, 'local_monitors')),
            'Full': _list(ini_value(text, 'local_full'), True), 'Share': ini_value(text, 'local_share').lower(),
            'Fit': ini_value(text, 'local_fit').lower()}


# ---- the plan (pure: ports of the Windows functions, the same rows in the tests) --------------------------------------
def monitor(index, name, x, y, w, h, primary=False, work=None, dpi=96):
    """One monitor as Get-KitLocalMonitors has it (Rect, Work: [l, t, r, b]). X pixels are 96 dpi (HOS_WINDOW_SIZE)."""
    r = [x, y, x + w, y + h]
    return {'Index': index, 'Name': name, 'Rect': r, 'Work': list(work) if work else list(r), 'Dpi': dpi, 'Primary': bool(primary)}


def order_monitors(mons):
    """Left to right, then top to bottom: monitor 1..M (Get-KitLocalMonitors)."""
    mons = sorted(mons, key=lambda m: (m['Rect'][0], m['Rect'][1]))
    for i, m in enumerate(mons):
        m['Index'] = i + 1
    return mons


def grid(work, count, shape='tile'):
    """Get-KitLocalGrid: (columns, rows, the shape used) for count windows on work [l, t, r, b]."""
    w = float(work[2] - work[0])
    h = float(work[3] - work[1])
    if count <= 1:
        return (1, 1, shape)
    if shape == 'side':
        return (2, 2, 'side') if count >= 4 else (count, 1, 'side')
    if shape == 'stacked':
        rh = h / count
        if rh >= 360 and w / rh <= 48.0 / 9:
            return (1, count, 'stacked')
        return (2, 2, 'quarters') if count >= 3 else (2, 1, 'side')
    if shape == 'quarters':
        return (2, 2, 'quarters')
    return (2, 1 if count <= 2 else 2, 'tile')


def rects(work, count, shape='tile'):
    """Get-KitLocalRects: [x, y, w, h] per window."""
    w = work[2] - work[0]
    h = work[3] - work[1]
    cols, rows, _ = grid(work, count, shape)
    cw = w // cols
    ch = h // rows
    return [[work[0] + (i % cols) * cw, work[1] + (i // cols) * ch, cw, ch] for i in range(count)]


def find_monitor(mons, spec):
    """Find-KitLocalMonitor: by name (DP-1; a Windows name with its leading backslashes too), any case, else by number 1..M."""
    s = str(spec).strip()
    if not s:
        return None
    bare = re.sub(r'^\\\\\.\\', '', s).lower()
    for m in mons:
        if m['Name'] and re.sub(r'^\\\\\.\\', '', m['Name']).lower() == bare:
            return m
    if s.isdigit() and 1 <= int(s) <= len(mons):
        return mons[int(s) - 1]
    return None


def label(m):
    r = m['Rect']
    return 'monitor %d (%dx%d%s)' % (m['Index'], r[2] - r[0], r[3] - r[1], ', ' + m['Name'] if m['Name'] else '')


WORDS = {'side': 'side by side', 'stacked': 'top and bottom', 'quarters': 'in quarters', 'tile': 'side by side or in quarters'}


def plan(mons, players, choice=None):
    """Get-KitLocalPlan: per player a slot {Player, Monitor, Name, Rect [x, y, w, h] or None (free), Full, Dpi, Screen},
    with Notes (said) and Problems (said; the start goes on)."""
    notes, problems = [], []
    choice = choice or {}
    count = len(mons)
    layout = choice.get('Layout') or 'tile'
    if layout not in LAYOUTS:
        notes.append('local_layout = %s is not a layout (tile, side, stacked, quarters, monitors, auto, free): shared monitor, as before.' % layout)
        layout = 'tile'
    fit = choice.get('Fit') or 'fill'
    if fit in ('16:9', '16x9', '169'):
        fit = '16:9'
    elif fit != 'fill':
        notes.append('local_fit = %s is not known (fill or 16:9): fill.' % fit)
        fit = 'fill'
    share = choice.get('Share') or 'side'
    if share not in ('side', 'stacked', 'quarters'):
        notes.append('local_share = %s is not known (side, stacked or quarters): side.' % share)
        share = 'side'
    if layout == 'auto':
        layout = 'monitors' if count >= players else 'auto'
    own = layout in ('monitors', 'auto')
    primary = next((m for m in mons if m['Primary']), mons[0])
    specs = list(choice.get('Monitors') or [])
    specs_full = list(choice.get('Full') or [])
    want = []
    for p in range(1, players + 1):
        v = specs_full[p - 1].strip().lower() if len(specs_full) >= p else ''
        if v and v not in ('full', 'window'):
            notes.append('local_full = %s for player %d is not known (full, window or empty): auto.' % (v, p))
            v = ''
        want.append(v)
    on, named = [], []   # (named: the setup names this player's monitor (local_monitors) and it is connected)
    for p in range(1, players + 1):
        spec = specs[p - 1] if len(specs) >= p else ''
        m = None
        if spec:
            m = find_monitor(mons, spec)
            if not m:
                problems.append("Player %d's monitor %s (local_monitors) is not connected: player %d is on another monitor." % (p, spec, p))
        named.append(bool(m))
        if not m:
            m = mons[(p - 1) % count] if own else (on[0] if p > 1 else primary)
        on.append(m)
    groups = {}
    for i in range(players):
        groups.setdefault(on[i]['Index'], []).append(i + 1)
    slots = [None] * players
    shared = []
    for _, ps in groups.items():
        m = on[ps[0] - 1]
        scr = [m['Rect'][0], m['Rect'][1], m['Rect'][2] - m['Rect'][0], m['Rect'][3] - m['Rect'][1]]
        wk = m['Work']
        alone = len(ps) == 1
        if layout == 'free':
            rs = [None] * len(ps)
        elif alone:
            rs = [[wk[0], wk[1], wk[2] - wk[0], wk[3] - wk[1]]]
        else:
            shape = share if own else layout
            g = grid(wk, len(ps), shape)
            if g[2] != shape:
                notes.append('%s: %d windows top and bottom would be too thin or too wide; they go %s.' % (label(m), len(ps), WORDS[g[2]]))
            rs = rects(wk, len(ps), shape)
            if own:
                shared.append('players %s share %s %s' % (' and '.join(map(str, ps)), label(m), WORDS[g[2]]))
            fw = [q for q in ps if want[q - 1] == 'full']
            if len(fw) > 1:
                notes.append('Players %s full screen: they share %s; they stay windows there.' % (' and '.join(map(str, fw)), label(m)))
            elif len(fw) == 1:
                notes.append('Player %d full screen: shares %s; stays a window there.' % (fw[0], label(m)))
        for j, q in enumerate(ps):
            w = want[q - 1]
            full = layout != 'free' and alone and (w == 'full' or (w == '' and own))
            slots[q - 1] = {'Player': q, 'Monitor': m['Index'], 'Name': m['Name'], 'Rect': rs[j], 'Full': full, 'Dpi': m['Dpi'], 'Screen': scr,
                            'Named': named[q - 1]}
    if shared:
        line = '%d monitor%s for %d players: %s.' % (count, '' if count == 1 else 's', players, '; '.join(shared))
        (problems if layout == 'monitors' and count < players else notes).append(line)
    if layout == 'free':
        notes.append('Free: move each window yourself; F11 in a game for full screen.')
    return {'Layout': layout, 'Fit': fit, 'Share': share, 'Slots': slots, 'Notes': notes, 'Problems': problems}


def client(rect, frame):
    """Get-KitLocalClient: the picture's part of a window placed at rect, frame (left, top, right, bottom); (0, 0) too small."""
    w = rect[2] - (frame[0] + frame[2])
    h = rect[3] - (frame[1] + frame[3])
    if w < 320 or h < 360:
        return (0, 0)
    return (int(w), int(h))


def shape_env(cl, dpi=96, own=(0, 0)):
    """Get-KitLocalShapeEnv: HOS_ASPECT, HOS_OUTPUT_RES + OutputSet (8-pixel steps, at most 5120 x 2880's pixels),
    HOS_WINDOW_SIZE (at 96 dpi); {} for no client."""
    if not cl or cl[0] <= 0 or cl[1] <= 0:
        return {}
    w, h = float(cl[0]), float(cl[1])
    k = 1.0
    if own and own[0] > 0 and own[1] > 0:
        band = min(w, h * own[0] / own[1])
        if own[0] < band:
            k = own[0] / band
    if w * h * k * k > 5120.0 * 2880:
        k = math.sqrt(5120.0 * 2880 / (w * h))
    ow = int(math.floor(w * k / 8) * 8)
    oh = int(math.floor(h * k / 8) * 8)
    dpi = dpi if dpi > 0 else 96
    out = {'HOS_ASPECT': '%d:%d' % (cl[0], cl[1])}
    if ow >= 320 and oh >= 360:
        out['HOS_OUTPUT_RES'] = '%dx%d' % (ow, oh)
        out['OutputSet'] = 'system/graphics:output_res=%dx%d' % (ow, oh)
    out['HOS_WINDOW_SIZE'] = '%dx%d' % (round_half_even(w * 96 / dpi), round_half_even(h * 96 / dpi))
    return out


def round_half_even(x):   # ([math]::Round: banker's rounding, as Python's round)
    return int(round(x))


def layout(mons, players, choice, frame=FRAME_DEFAULT):
    """Get-KitLocalLayout + Get-KitLocalPlayerShape: the plan and per seat its shape switches (no HOS_COOP_WINDOW_RECT:
    the Linux game's display_sdl.c reads none; the placer puts the window there). The player's own output_res is not
    lowered on Linux (phase 1's k = 1)."""
    pl = plan(mons, players, choice)
    return pl, [slot_shape(s, pl['Fit'], frame) for s in pl['Slots']]


def slot_shape(s, fit, frame=FRAME_DEFAULT):
    """One slot's shape switches (Get-KitLocalPlayerShape): its client, or its monitor's size when full screen."""
    if not s['Rect'] or fit == '16:9':
        cl = (0, 0)
    elif s['Full']:
        cl = (s['Screen'][2], s['Screen'][3])
    else:
        cl = client(s['Rect'], frame)
    env = shape_env(cl, s['Dpi'])
    if s['Full'] and env.get('HOS_WINDOW_SIZE') and s['Rect']:
        c = client(s['Rect'], frame)
        if c[0] > 0:
            env['HOS_WINDOW_SIZE'] = '%dx%d' % (round_half_even(c[0] * 96 / s['Dpi']), round_half_even(c[1] * 96 / s['Dpi']))
    return env


def plan_lines(mons, pl):
    """Write-KitLocalPlan's lines."""
    lines = ['Local co-op layout: %s%s, %d monitor(s)' % (pl['Layout'], ', picture ' + pl['Fit'] if pl['Fit'] != 'fill' else '', len(mons))]
    for s in pl['Slots']:
        m = next(x for x in mons if x['Index'] == s['Monitor'])
        r = s['Rect']
        where = 'free (where the game opens it)' if not r else 'full screen' if s['Full'] else 'at %d,%d %dx%d' % tuple(r)
        if s.get('Own'):
            where = 'your own place, ' + where
        lines.append('  player %d: %s, %s' % (s['Player'], label(m), where))
    lines += ['  Note: ' + n for n in pl['Notes']]
    lines += ['  Problem: ' + p for p in pl['Problems']]
    lines += ['  Note: ' + n for n in pl.get('OwnNotes', [])]
    return lines


# ---- LONGSHOT_KEEP_BASE (kit-paths.ps1 Get-KitV4SettingsValue / Get-KitV4KeepBase) ------------------------------------
DEVICE_LINES = {'system/graphics:fullscreen_monitor': 'fullscreen_monitor_id', 'system/audio:output_device': 'audio_output_device_id'}


def settings_value(text, mod_id, key):
    inside = False
    table = re.compile(r'^\s*\[\s*("' + re.escape(mod_id) + '"|' + re.escape(mod_id) + r')\s*\]\s*(#.*)?$')
    line_re = re.compile(r'^\s*("?)' + re.escape(key) + r'\1\s*=\s*(.*)$')
    for l in text.splitlines():
        if re.match(r'^\s*\[', l):
            inside = bool(table.match(l))
            continue
        m = line_re.match(l) if inside else None
        if not m:
            continue
        v = m.group(2).strip()
        if v.startswith('"'):
            q = re.match(r'^"(?:[^"\\]|\\.)*"', v)
            if q:
                return q.group(0)
        return re.sub(r'\s*#.*$', '', v).strip()
    return ''


def keep_base(entries, settings_path):
    text = ''
    try:
        with open(settings_path, encoding='utf-8', errors='replace') as f:
            text = f.read()
    except OSError:
        pass
    out = []
    for e in [x for x in entries if x]:
        target = e.split('=', 1)[0].strip()
        m = re.match(r'^(.+):([^:]+)$', target)
        if not m:
            continue
        ln = DEVICE_LINES.get(target, m.group(2))
        out.append('%s=%s' % (target, settings_value(text, m.group(1), ln).replace(',', '\\,')))
    return ','.join(out)


# ---- X (ctypes on libX11 / libXrandr) ---------------------------------------------------------------------------------
class NoX(Exception):
    pass


class X:
    """The few X requests the placer needs. Every method returns None / [] when X says no (a window gone)."""

    def __init__(self):
        import ctypes
        import ctypes.util
        self.c = ctypes
        disp = os.environ.get('DISPLAY', '')
        if not disp:
            if os.environ.get('WAYLAND_DISPLAY'):
                raise NoX('a Wayland session without X (XWayland): the windows are where your desktop puts them; '
                          'full screen per game: F11 in it')
            raise NoX('no X display (DISPLAY is not set): the windows are where your desktop puts them')
        self.x = self._lib(('X11',), ('libX11.so.6', 'libX11.so'))
        if not self.x:
            raise NoX('libX11 is not on this PC: the windows are where your desktop puts them')
        c = ctypes
        x = self.x
        x.XOpenDisplay.restype = c.c_void_p
        x.XOpenDisplay.argtypes = [c.c_char_p]
        x.XDefaultRootWindow.restype = c.c_ulong
        x.XDefaultRootWindow.argtypes = [c.c_void_p]
        x.XInternAtom.restype = c.c_ulong
        x.XInternAtom.argtypes = [c.c_void_p, c.c_char_p, c.c_int]
        x.XGetWindowProperty.argtypes = [c.c_void_p, c.c_ulong, c.c_ulong, c.c_long, c.c_long, c.c_int, c.c_ulong,
                                         c.POINTER(c.c_ulong), c.POINTER(c.c_int), c.POINTER(c.c_ulong),
                                         c.POINTER(c.c_ulong), c.POINTER(c.c_void_p)]
        x.XFree.argtypes = [c.c_void_p]
        x.XGetAtomName.restype = c.c_void_p
        x.XGetAtomName.argtypes = [c.c_void_p, c.c_ulong]
        x.XSendEvent.argtypes = [c.c_void_p, c.c_ulong, c.c_int, c.c_long, c.c_void_p]
        x.XFlush.argtypes = [c.c_void_p]
        x.XSync.argtypes = [c.c_void_p, c.c_int]
        x.XMoveResizeWindow.argtypes = [c.c_void_p, c.c_ulong, c.c_int, c.c_int, c.c_uint, c.c_uint]
        x.XTranslateCoordinates.argtypes = [c.c_void_p, c.c_ulong, c.c_ulong, c.c_int, c.c_int, c.POINTER(c.c_int),
                                            c.POINTER(c.c_int), c.POINTER(c.c_ulong)]
        x.XGetWindowAttributes.argtypes = [c.c_void_p, c.c_ulong, c.c_void_p]

        class Attrs(c.Structure):
            _fields_ = [('x', c.c_int), ('y', c.c_int), ('width', c.c_int), ('height', c.c_int), ('border_width', c.c_int),
                        ('depth', c.c_int), ('visual', c.c_void_p), ('root', c.c_ulong), ('class_', c.c_int),
                        ('bit_gravity', c.c_int), ('win_gravity', c.c_int), ('backing_store', c.c_int),
                        ('backing_planes', c.c_ulong), ('backing_pixel', c.c_ulong), ('save_under', c.c_int),
                        ('colormap', c.c_ulong), ('map_installed', c.c_int), ('map_state', c.c_int),
                        ('all_event_masks', c.c_long), ('your_event_mask', c.c_long),
                        ('do_not_propagate_mask', c.c_long), ('override_redirect', c.c_int), ('screen', c.c_void_p)]

        class ClientMessage(c.Structure):
            _fields_ = [('type', c.c_int), ('serial', c.c_ulong), ('send_event', c.c_int), ('display', c.c_void_p),
                        ('window', c.c_ulong), ('message_type', c.c_ulong), ('format', c.c_int), ('l', c.c_long * 5)]

        class Event(c.Union):
            _fields_ = [('xclient', ClientMessage), ('pad', c.c_long * 24)]

        self.Attrs, self.Event = Attrs, Event
        # (X's default error handler ends the process: a window that closed between two requests must not)
        self._handler = c.CFUNCTYPE(c.c_int, c.c_void_p, c.c_void_p)(lambda d, e: 0)
        x.XSetErrorHandler(self._handler)
        self.d = x.XOpenDisplay(None)
        if not self.d:
            raise NoX('X display %s could not be opened: the windows are where your desktop puts them' % disp)
        self.root = x.XDefaultRootWindow(self.d)
        self.xr = self._lib(('Xrandr',), ('libXrandr.so.2', 'libXrandr.so'))
        self._atoms = {}

    def _lib(self, names, files):
        c = self.c
        for f in [c.util.find_library(n) for n in names] + list(files):
            if not f:
                continue
            try:
                return c.CDLL(f)
            except OSError:
                pass
        return None

    def atom(self, name):
        if name not in self._atoms:
            self._atoms[name] = self.x.XInternAtom(self.d, name.encode(), 0)
        return self._atoms[name]

    def cardinals(self, win, name):
        """A 32-bit property (CARDINAL, WINDOW, ATOM) as a list of ints; [] when none."""
        c = self.c
        t, fmt, n, after, data = c.c_ulong(), c.c_int(), c.c_ulong(), c.c_ulong(), c.c_void_p()
        r = self.x.XGetWindowProperty(self.d, win, self.atom(name), 0, 4096, 0, 0, c.byref(t), c.byref(fmt), c.byref(n),
                                      c.byref(after), c.byref(data))
        if r != 0 or not data.value:
            return []
        try:
            if fmt.value != 32:
                return []
            arr = c.cast(data, c.POINTER(c.c_ulong))
            return [int(arr[i]) for i in range(n.value)]
        finally:
            self.x.XFree(data)

    def monitors(self):
        """[(name, x, y, w, h, primary)] from XRRGetMonitors; the root window's size alone without Xrandr."""
        c = self.c
        out = []
        if self.xr is not None:
            class Mon(c.Structure):
                _fields_ = [('name', c.c_ulong), ('primary', c.c_int), ('automatic', c.c_int), ('noutput', c.c_int),
                            ('x', c.c_int), ('y', c.c_int), ('width', c.c_int), ('height', c.c_int),
                            ('mwidth', c.c_int), ('mheight', c.c_int), ('outputs', c.c_void_p)]
            self.xr.XRRGetMonitors.restype = c.POINTER(Mon)
            self.xr.XRRGetMonitors.argtypes = [c.c_void_p, c.c_ulong, c.c_int, c.POINTER(c.c_int)]
            self.xr.XRRFreeMonitors.argtypes = [c.POINTER(Mon)]
            n = c.c_int()
            ms = self.xr.XRRGetMonitors(self.d, self.root, 1, c.byref(n))
            if ms:
                for i in range(n.value):
                    m = ms[i]
                    p = self.x.XGetAtomName(self.d, m.name)
                    name = c.string_at(p).decode('utf-8', 'replace') if p else ''
                    if p:
                        self.x.XFree(p)
                    if m.width > 0 and m.height > 0:
                        out.append((name, m.x, m.y, m.width, m.height, bool(m.primary)))
                self.xr.XRRFreeMonitors(ms)
        if not out:
            g = self.geometry(self.root)
            if g:
                out.append(('', 0, 0, g[2], g[3], True))
        return out

    def struts(self):
        """Each panel's _NET_WM_STRUT_PARTIAL (12 values; _NET_WM_STRUT's 4 spread over the whole edge)."""
        out = []
        for w in self.cardinals(self.root, '_NET_CLIENT_LIST'):
            s = self.cardinals(w, '_NET_WM_STRUT_PARTIAL')
            if len(s) < 12:
                s4 = self.cardinals(w, '_NET_WM_STRUT')
                if len(s4) < 4:
                    continue
                big = 1 << 30
                s = s4[:4] + [0, big, 0, big, 0, big, 0, big]
            if any(s[:4]):
                out.append(s[:12])
        return out

    def workarea(self):
        a = self.cardinals(self.root, '_NET_WORKAREA')
        return a[:4] if len(a) >= 4 else None

    def root_size(self):
        g = self.geometry(self.root)
        return (g[2], g[3]) if g else (0, 0)

    def supported(self, name):
        return self.atom(name) in self.cardinals(self.root, '_NET_SUPPORTED')

    def windows(self):
        return self.cardinals(self.root, '_NET_CLIENT_LIST')

    def pid(self, win):
        p = self.cardinals(win, '_NET_WM_PID')
        return p[0] if p else 0

    def viewable(self, win):
        a = self.Attrs()
        return bool(self.x.XGetWindowAttributes(self.d, win, self.c.byref(a))) and a.map_state == 2

    def geometry(self, win):
        """The window's own (client) area in root coordinates: (x, y, w, h); None when it is gone."""
        c = self.c
        a = self.Attrs()
        if not self.x.XGetWindowAttributes(self.d, win, c.byref(a)):
            return None
        if win == self.root:
            return (0, 0, a.width, a.height)
        xx, yy, ch = c.c_int(), c.c_int(), c.c_ulong()
        if not self.x.XTranslateCoordinates(self.d, win, self.root, 0, 0, c.byref(xx), c.byref(yy), c.byref(ch)):
            return None
        return (xx.value, yy.value, a.width, a.height)

    def extents(self, win):
        e = self.cardinals(win, '_NET_FRAME_EXTENTS')   # (left, right, top, bottom)
        return (e[0], e[2], e[1], e[3]) if len(e) >= 4 else None   # -> (left, top, right, bottom)

    def message(self, win, name, values):
        ev = self.Event()
        ev.xclient.type = 33   # ClientMessage
        ev.xclient.window = win
        ev.xclient.message_type = self.atom(name)
        ev.xclient.format = 32
        for i, v in enumerate(values[:5]):
            ev.xclient.l[i] = v
        self.x.XSendEvent(self.d, self.root, 0, (1 << 20) | (1 << 19), self.c.byref(ev))
        self.x.XFlush(self.d)

    def state(self, win, add, names):
        """_NET_WM_STATE add (1) or remove (0) up to two states, as a pager (source 2)."""
        a = [self.atom(n) for n in names] + [0, 0]
        self.message(win, '_NET_WM_STATE', [1 if add else 0, a[0], a[1], 2, 0])

    def move(self, win, x, y, w, h):
        """The window's frame's top left at x, y and its own area w x h (NorthWest gravity: EWMH puts the frame there)."""
        if self.supported('_NET_MOVERESIZE_WINDOW'):
            self.message(win, '_NET_MOVERESIZE_WINDOW', [1 | (0xF << 8) | (2 << 12), x, y, max(1, w), max(1, h)])
        else:
            self.x.XMoveResizeWindow(self.d, win, x, y, max(1, w), max(1, h))
            self.x.XFlush(self.d)

    def sync(self):
        self.x.XSync(self.d, 0)


def x_monitors(x):
    """Our monitor list from X: each one's work area = its rect less the panels' struts on it (_NET_WM_STRUT_PARTIAL),
    else its rect cut by _NET_WORKAREA (a desktop whose panels are not X windows), else the rect."""
    mons = [monitor(0, n, mx, my, mw, mh, pr) for (n, mx, my, mw, mh, pr) in x.monitors()]
    if not mons:
        return []
    struts = x.struts()
    rw, rh = x.root_size()
    wa = None if struts else x.workarea()
    for m in mons:
        l, t, r, b = m['Rect']
        wl, wt, wr, wb = l, t, r, b
        for s in struts:
            L, R, T, B, ly0, ly1, ry0, ry1, tx0, tx1, bx0, bx1 = s
            if L > l and ly0 < b and ly1 >= t:
                wl = max(wl, min(L, r))
            if R and rw - R < r and ry0 < b and ry1 >= t:
                wr = min(wr, max(rw - R, l))
            if T > t and tx0 < r and tx1 >= l:
                wt = max(wt, min(T, b))
            if B and rh - B < b and bx0 < r and bx1 >= l:
                wb = min(wb, max(rh - B, t))
        if wa:
            wl, wt = max(wl, wa[0]), max(wt, wa[1])
            wr, wb = min(wr, wa[0] + wa[2]), min(wb, wa[1] + wa[3])
        if wr - wl >= 320 and wb - wt >= 360:
            m['Work'] = [wl, wt, wr, wb]
    return order_monitors(mons)


def fake_monitors(text):
    """KIT_LOCAL_MONITORS: [{"name", "x", "y", "w", "h", "primary", "work": [l, t, r, b]}, ...]."""
    out = []
    for m in json.loads(text):
        out.append(monitor(0, m.get('name', ''), int(m['x']), int(m['y']), int(m['w']), int(m['h']), m.get('primary', False), m.get('work')))
    return order_monitors(out)


# ---- the game's window ------------------------------------------------------------------------------------------------
def is_prepare(proc_dir, exe):
    """Whether a longshot-game process is its builder's shader preparation (first argument --prepare-shaders; from
    Longshot v4.2.0 its program is prepare/longshot-game), never the game: local-coop.sh local_coop_game_pid."""
    if os.path.basename(os.path.dirname(exe)) == 'prepare':
        return True
    try:
        with open(os.path.join(proc_dir, 'cmdline'), 'rb') as f:
            args = f.read().split(b'\0')
    except OSError:
        return False
    return len(args) > 1 and args[1] == b'--prepare-shaders'


def game_pid(builder, proc=None):
    """local-coop.sh local_coop_game_pid: the builder once it became the game, else its child whose program is
    longshot-game* and not its shader preparation (is_prepare); 0 for none (yet)."""
    proc = proc or os.environ.get('KIT_LOCAL_PROC', '/proc')
    try:
        names = os.listdir(proc)
    except OSError:
        return 0
    for d in names:
        if not d.isdigit():
            continue
        try:
            exe = os.readlink(os.path.join(proc, d, 'exe'))
        except OSError:
            continue
        if not os.path.basename(exe).startswith('longshot-game') or is_prepare(os.path.join(proc, d), exe):
            continue
        if int(d) != builder:
            try:
                with open(os.path.join(proc, d, 'stat')) as f:
                    st = f.read()
                ppid = int(st[st.rindex(')') + 2:].split()[1])
            except (OSError, ValueError, IndexError):
                continue
            if ppid != builder:
                continue
        return int(d)
    return 0


def alive(pid):
    try:
        os.kill(pid, 0)
        return True
    except ProcessLookupError:
        return False
    except PermissionError:
        return True


def find_window(x, pid):
    """The game's window: a viewable window of _NET_CLIENT_LIST with _NET_WM_PID = pid (the largest if several)."""
    best, area = 0, -1
    for w in x.windows():
        if x.pid(w) != pid or not x.viewable(w):
            continue
        g = x.geometry(w)
        a = g[2] * g[3] if g else 0
        if a > area:
            best, area = w, a
    return best


def place_window(x, win, slot, wait=1.0):
    """Puts win at slot's rect (its frame there, its own area the rect less the frame), full screen when slot says;
    returns (got (x, y, w, h) of the frame, frame (l, t, r, b) or None)."""
    r = slot['Rect']
    fs = ['_NET_WM_STATE_FULLSCREEN', '_NET_WM_STATE_MAXIMIZED_VERT']
    x.state(win, False, fs)
    x.state(win, False, ['_NET_WM_STATE_MAXIMIZED_HORZ'])
    fr = x.extents(win) or (0, 0, 0, 0)
    x.move(win, r[0], r[1], r[2] - fr[0] - fr[2], r[3] - fr[1] - fr[3])
    if slot['Full']:
        time.sleep(min(wait, 0.3))
        x.state(win, True, ['_NET_WM_STATE_FULLSCREEN'])
    x.sync()
    time.sleep(wait)
    g = x.geometry(win)
    fr = x.extents(win)
    if not g:
        return None, fr
    f = fr or (0, 0, 0, 0)
    return (g[0] - f[0], g[1] - f[1], g[2] + f[0] + f[2], g[3] + f[1] + f[3]), fr


def log_to(path, line):
    if not path:
        return
    try:
        with open(path, 'a', encoding='utf-8') as f:
            f.write('%s %s\n' % (time.strftime('%Y-%m-%d %H:%M:%S'), line))
    except OSError:
        pass


# Once the running game's window is placed the placer only waits for Longshot's restart (a new game, a new window):
# it looks SETTLED_POLL_TIMES less often (2 s at the default 0.5 s poll) instead of scanning /proc every poll.
SETTLED_POLL_TIMES = 4


def asked_text(slot):
    if slot['Full']:
        return 'full screen on monitor %d (%dx%d at %d,%d)' % (slot['Monitor'], slot['Screen'][2], slot['Screen'][3], slot['Screen'][0], slot['Screen'][1])
    return '%d,%d %dx%d' % tuple(slot['Rect'])


def run_placer(x, slot, builder, log, frame_file=None, wait=None, poll=None, clock=time.monotonic, nap=time.sleep, state_file=None):
    """Seat slot['Player']'s windows to their slot while its builder runs (Longshot's own restart: a new game, a new
    window, placed again; at the place the old game's window-now.txt state_file has, window memory, when there is one).
    Returns the number of windows placed."""
    p = slot['Player']
    wait = float(os.environ.get('KIT_LOCAL_WAIT', '120')) if wait is None else wait
    poll = float(os.environ.get('KIT_LOCAL_POLL', '0.5')) if poll is None else poll
    seen_frame = None
    placed = set()
    game, since, said, count = 0, clock(), False, 0
    while alive(builder):
        g = game_pid(builder)
        if g and g != game:
            game, since, said = g, clock(), False
        settled = False   # (this game's window is placed: only a restart is left to see, so the look can wait longer)
        if g:
            w = find_window(x, g)
            settled = bool(w) and w in placed
            if w and w not in placed:
                to = slot
                if count:   # (Longshot's own restart: where the player had the old window)
                    to = own_restart_slot(slot, state_file, seen_frame or (read_frame(frame_file) if frame_file else FRAME_DEFAULT))
                asked = asked_text(to) + (' (its own place)' if to is not slot else '')
                got, fr = place_window(x, w, to)
                seen_frame = fr if fr and any(fr) else seen_frame
                placed.add(w)
                count += 1
                gtxt = '%d,%d %dx%d' % got if got else 'nothing (the window closed)'
                ftxt = ' (frame %d,%d,%d,%d)' % fr if fr else ''
                log_to(log, 'Local co-op: player %d window%s: asked %s, got %s%s.' % (p, ' again (a new game)' if count > 1 else '', asked, gtxt, ftxt))
                if fr and frame_file and not to['Full'] and any(fr):
                    try:
                        with open(frame_file, 'w') as f:
                            f.write('%d %d %d %d\n' % fr)
                    except OSError:
                        pass
            elif not w and not said and clock() - since > wait:
                log_to(log, 'Local co-op: player %d: no window of its game (pid %d) in %d s: not placed (where your desktop put it).' % (p, g, wait))
                said = True
        nap(poll * SETTLED_POLL_TIMES if settled else poll)
    return count


def read_frame(path):
    try:
        with open(path) as f:
            v = [int(t) for t in f.read().split()]
        if len(v) == 4 and all(0 <= t <= 200 for t in v):
            return tuple(v)
    except (OSError, ValueError):
        pass
    return FRAME_DEFAULT


# ---- window memory (design-local-coop-remember-0143 phase 4; local-coop.ps1's "Window memory", patch-v4 0065) -----------
# A seat's game (HOS_COOP_WINDOW_STATE, local-coop.sh: seats on X) writes <profile>/squadala/window-now.txt: rect (its own
# area in X's root coordinates, area=client), full, monitor_id (Longshot's sdl<n>:<driver>:<name>, logged only). At the
# next plan of that seat (a start, the game's Start for a seat not running) it is folded into the seat's
# window-places.txt under the plan slot it was started in (run-shape.txt slot=), as its outer rect (the frame the placer
# measured) on the X monitor it is on, and removed; then the slot the plan gives the player now takes the remembered
# place when that monitor is there and the place on it (set_own_places, the one insertion point, as Windows'
# Set-KitLocalOwnPlaces). A window left at its slot's own place forgets the slot's entry instead. The monitor is known by
# its X output name (DP-1: the port, which stays when monitors are renumbered; Linux's local_monitors names it so), else
# by its rect. Longshot's own restart of a seat: its placer puts the new window at window-now.txt's place (run_placer).
PLACE_NOW_FILE = 'window-now.txt'
PLACES_FILE = 'window-places.txt'
SEAT_FILE = 'run-shape.txt'   # (Linux: only the slot= lines Windows' run-shape.txt has too)
PLACES_MAX = 8                # (entries a seat keeps, newest first: one per slot)
PLACE_SLACK = 8               # (px: a window placed a few pixels off is at its slot's place)
PLACE_ON_SCREEN = 100         # (px of a place, each way, on its monitor's work area to be used)


def place_file(profile, name):
    return os.path.join(profile, 'squadala', name)


def rect_text(text):
    """"x,y,w,h" -> [x, y, w, h] (w and h 64..32767, hos_coop_window_rect's rule), else None."""
    m = re.match(r'^\s*(-?\d+)\s*,\s*(-?\d+)\s*,\s*(\d+)\s*,\s*(\d+)\s*$', str(text or ''))
    if not m:
        return None
    r = [int(v) for v in m.groups()]
    return r if 64 <= r[2] <= 32767 and 64 <= r[3] <= 32767 else None


def window_now(text):
    """window-now.txt's text -> {Rect, Full, MonitorId, MonitorRect, Dpi, Client}, None without a valid rect= and full=."""
    v = {}
    for line in str(text).splitlines():
        m = re.match(r'^([a-z_]+)=(.*)$', line.rstrip('\r'))
        if m:
            v[m.group(1)] = m.group(2)
    r = rect_text(v.get('rect'))
    if not r or v.get('full') not in ('0', '1'):
        return None
    dpi = int(v['dpi']) if re.match(r'^\d+$', v.get('dpi', '')) else 0
    return {'Rect': r, 'Full': v['full'] == '1', 'MonitorId': v.get('monitor_id', ''), 'MonitorRect': rect_text(v.get('monitor_rect')),
            'Dpi': dpi, 'Client': v.get('area') == 'client'}


def outer_rect(r, frame):
    """A window's own area -> its outer rect with frame (left, top, right, bottom)."""
    f = frame or (0, 0, 0, 0)
    return [r[0] - f[0], r[1] - f[1], r[2] + f[0] + f[2], r[3] + f[1] + f[3]]


def monitor_at(mons, r):
    """The monitor the middle of rect r is on, else None."""
    cx, cy = r[0] + r[2] // 2, r[1] + r[3] // 2
    return next((m for m in mons if m['Rect'][0] <= cx < m['Rect'][2] and m['Rect'][1] <= cy < m['Rect'][3]), None)


def mon_rect(m):
    return [m['Rect'][0], m['Rect'][1], m['Rect'][2] - m['Rect'][0], m['Rect'][3] - m['Rect'][1]]


def slot_key(players, layout_word, slot, m):
    """Get-KitLocalSlotKey: players|layout|monitor|slot rect from the monitor's corner|full; the monitor is its X name."""
    name = re.sub(r'[\t\r\n|]', ' ', str((m or {}).get('Name') or ''))
    rel = ''
    if slot.get('Rect') and m:
        r = slot['Rect']
        rel = '%d,%d,%d,%d' % (r[0] - m['Rect'][0], r[1] - m['Rect'][1], r[2], r[3])
    return '%d|%s|%s|%s|%s' % (players, layout_word, name, rel, '1' if slot.get('Full') else '0')


def place_near(a, b, slack=PLACE_SLACK):
    return bool(a and b and len(a) == 4 and len(b) == 4 and all(abs(a[i] - b[i]) <= slack for i in range(4)))


def _read_text(path):
    try:
        with open(path, encoding='utf-8') as f:
            return f.read()
    except (OSError, UnicodeDecodeError):
        return None


def _write_text(path, text):
    try:
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path + '.tmp', 'w', encoding='utf-8', newline='\n') as f:
            f.write(text)
        os.replace(path + '.tmp', path)
    except OSError:
        pass


def read_places(profile):
    """A seat's window-places.txt, newest first: key, x,y,w,h, full, monitor x,y,w,h, dpi, monitor (X name), game's
    monitor_id, tab-separated; a line not read is left out."""
    out = []
    for line in (_read_text(place_file(profile, PLACES_FILE)) or '').splitlines():
        f = line.split('\t')
        if len(f) < 6 or not f[0]:
            continue
        r = rect_text(f[1])
        if not r or f[2] not in ('0', '1'):
            continue
        out.append({'Key': f[0], 'Rect': r, 'Full': f[2] == '1', 'MonitorRect': rect_text(f[3]),
                    'Dpi': int(f[4]) if f[4].isdigit() else 0, 'MonitorName': f[5], 'MonitorId': f[6] if len(f) > 6 else ''})
    return out


def save_places(profile, places):
    clean = lambda s: re.sub(r'[\t\r\n]', ' ', str(s or ''))
    lines = ['\t'.join([e['Key'], '%d,%d,%d,%d' % tuple(e['Rect']), '1' if e['Full'] else '0',
                        '%d,%d,%d,%d' % tuple(e['MonitorRect']) if e.get('MonitorRect') else '', str(e.get('Dpi') or 0),
                        clean(e.get('MonitorName')), clean(e.get('MonitorId'))]) for e in places[:PLACES_MAX] if e]
    path = place_file(profile, PLACES_FILE)
    if not lines:
        try:
            os.remove(path)
        except OSError:
            pass
        return
    _write_text(path, '\n'.join(lines) + '\n')


def read_seat(profile):
    """The seat's run-shape.txt: key=value lines (slot=, slot_rect=, slot_full=)."""
    out = {}
    for line in (_read_text(place_file(profile, SEAT_FILE)) or '').splitlines():
        k, eq, v = line.partition('=')
        if eq:
            out[k.strip()] = v.rstrip('\r')
    return out


def save_seat(profile, slot):
    """The plan slot the seat's game starts in (ConvertTo-KitLocalSeatSlot): what its window-now.txt is folded under."""
    r = slot.get('SlotRect')
    _write_text(place_file(profile, SEAT_FILE), 'slot=%s\nslot_rect=%s\nslot_full=%s\n' % (
        slot['Key'], '%d,%d,%d,%d' % tuple(r) if r else '', '1' if slot.get('SlotFull') else '0'))


def merge_place(places, now, seat):
    """Merge-KitLocalPlace: the seat's slot entry replaced by the window's state (now: outer rect, MonitorRect), or taken
    out when the window is at the slot's own place (same full; full on the slot's monitor; a window within PLACE_SLACK)."""
    places = [e for e in places if e]
    key = (seat or {}).get('slot', '')
    if not now or not key:
        return places
    slot_full = seat.get('slot_full') == '1'
    slot_rect = rect_text(seat.get('slot_rect'))
    on_slot_monitor = True
    mr = now.get('MonitorRect')
    if slot_full and slot_rect and mr:
        cx, cy = slot_rect[0] + slot_rect[2] // 2, slot_rect[1] + slot_rect[3] // 2
        on_slot_monitor = mr[0] <= cx < mr[0] + mr[2] and mr[1] <= cy < mr[1] + mr[3]
    same = now['Full'] == slot_full and (on_slot_monitor if slot_full else place_near(now['Rect'], slot_rect))
    # (a full-screen slot whose window is not full screen but still at the slot's own place: full screen not taken, or the
    # game closed or crashed before it was: the launcher's place, not the player's (rc-0144-4, 12-20; Merge-KitLocalPlace))
    if not same and slot_full and not now['Full'] and slot_rect and place_near(now['Rect'], slot_rect):
        same = True
    rest = [e for e in places if e['Key'] != key]
    if same:
        return rest
    return [{'Key': key, 'Rect': now['Rect'], 'Full': now['Full'], 'MonitorRect': now.get('MonitorRect'), 'Dpi': now.get('Dpi') or 0,
             'MonitorName': now.get('MonitorName', ''), 'MonitorId': now.get('MonitorId', '')}] + rest


def fold_now(now, mons, frame):
    """window-now.txt's state as a place: its outer rect (the game wrote its own area) and the X monitor it is on."""
    r = outer_rect(now['Rect'], frame) if now.get('Client') else list(now['Rect'])
    m = monitor_at(mons, r)
    return dict(now, Rect=r, MonitorRect=mon_rect(m) if m else now.get('MonitorRect'), MonitorName=m['Name'] if m else '')


def update_places(profile, mons, frame=FRAME_DEFAULT):
    """Update-KitLocalPlaces: the seat's window-now.txt folded into window-places.txt and removed."""
    path = place_file(profile, PLACE_NOW_FILE)
    text = _read_text(path)
    try:
        os.remove(path)
    except OSError:
        pass
    now = window_now(text) if text is not None else None
    seat = read_seat(profile)
    if not now or not seat.get('slot'):
        return
    save_places(profile, merge_place(read_places(profile), fold_now(now, mons, frame), seat))


def resolve_own_place(entry, mons):
    """Resolve-KitLocalOwnPlace: {Monitor, Rect} or {Why}. Its monitor: the one with its X name (one only; moved = the
    place moves with it, another size = not used), else the one whose rect is its monitor rect."""
    mr, r, m = entry.get('MonitorRect'), list(entry['Rect']), None
    name = (entry.get('MonitorName') or '').lower()
    hits = [x for x in mons if name and (x['Name'] or '').lower() == name]
    if len(hits) == 1:
        m = hits[0]
        if mr:
            if mon_rect(m)[2:] != mr[2:]:
                return {'Why': 'its monitor changed size'}
            r = [r[0] + m['Rect'][0] - mr[0], r[1] + m['Rect'][1] - mr[1], r[2], r[3]]
    if not m and mr:
        m = next((x for x in mons if mon_rect(x) == mr), None)
    if not m:
        return {'Why': 'its monitor is not connected (or changed size or place)'}
    w = m['Work']
    iw = min(r[0] + r[2], w[2]) - max(r[0], w[0])
    ih = min(r[1] + r[3], w[3]) - max(r[1], w[1])
    if iw < PLACE_ON_SCREEN or ih < PLACE_ON_SCREEN:
        return {'Why': 'it is not on the screen'}
    return {'Monitor': m, 'Rect': r}


def set_own_places(mons, pl, shapes, profiles, frame=FRAME_DEFAULT):
    """Set-KitLocalOwnPlaces: each slot gets its Key (SlotRect, SlotFull: the plan's own); the seat of profiles (player i
    = profiles[i - 1]; '' none: a seat that runs now) has its window-now.txt folded, its remembered place for that key
    replaces the slot's rect, full screen and monitor (Own) with its shape, and its run-shape.txt names the slot.
    Lines for the plan go in pl['OwnNotes'] (a place not used, and why)."""
    slots = pl['Slots']
    pl['OwnNotes'] = []
    for i, s in enumerate(slots):
        m = next((x for x in mons if x['Index'] == s['Monitor']), None)
        s['Key'] = slot_key(len(slots), pl['Layout'], s, m)
        s['SlotRect'], s['SlotFull'] = s['Rect'], bool(s['Full'])
        prof = profiles[i] if i < len(profiles) else ''
        if not prof:
            continue
        update_places(prof, mons, frame)
        save_seat(prof, s)
        places = read_places(prof)
        e = next((x for x in places if x['Key'] == s['Key']), None)
        if not e:
            continue
        rest = [x for x in places if x['Key'] != s['Key']]
        # (an entry an older kit kept for a full-screen slot: a window at the slot's own place: forgotten, full screen again)
        if s['Full'] and not e['Full'] and s['Rect'] and place_near(e['Rect'], s['Rect']):
            save_places(prof, rest)
            continue
        use = resolve_own_place(e, mons)
        if use.get('Why'):
            pl['OwnNotes'].append("player %d's own window place is not used: %s." % (i + 1, use['Why']))
            continue
        if s.get('Named') and use['Monitor']['Index'] != s['Monitor']:
            # (the setup names this player's monitor (local_monitors): a place left on another monitor does not move the
            # player off it; forgotten, said once (Set-KitLocalOwnPlaces))
            pl['OwnNotes'].append("player %d's own window place is not used: it is on another monitor than the setup's (local_monitors)." % (i + 1))
            save_places(prof, rest)
            continue
        um = use['Monitor']
        s.update(Rect=use['Rect'], Full=bool(e['Full']), Screen=mon_rect(um), Monitor=um['Index'], Name=um['Name'], Dpi=um['Dpi'], Own=True)
        shapes[i] = slot_shape(s, pl['Fit'], frame)


def own_restart_slot(slot, state_file, frame):
    """Longshot's own restart of a seat (run_placer, a new window): the slot at the place window-now.txt has (the old
    game wrote it at its close), else the slot as it is."""
    now = window_now(_read_text(state_file) or '') if state_file else None
    if not now:
        return slot
    r = outer_rect(now['Rect'], frame) if now.get('Client') else now['Rect']
    return dict(slot, Rect=r, Full=now['Full'])


# ---- the commands ------------------------------------------------------------------------------------------------------
def _args(argv):
    out, i = {}, 0
    while i < len(argv):
        if argv[i].startswith('--') and i + 1 < len(argv):
            out[argv[i][2:]] = argv[i + 1]
            i += 2
        else:
            i += 1
    return out


def cmd_plan(a, out=sys.stdout):
    players = int(a.get('players', '2'))
    fake = os.environ.get('KIT_LOCAL_MONITORS')
    from_x = False
    if fake:
        mons = fake_monitors(fake)
    else:
        try:
            mons = x_monitors(X())
            from_x = True
        except NoX as e:
            out.write('say:Local co-op: %s.\n' % e)
            return 3
        if not mons:
            out.write('say:Local co-op: X has no monitor list: the windows are where your desktop puts them.\n')
            return 3
    frame = read_frame(a['frame']) if a.get('frame') else FRAME_DEFAULT
    pl, shapes = layout(mons, players, read_choice(a.get('data', '.')), frame)
    if a.get('profiles') is not None:   # (window memory: the seats about to start, by player; '' a seat that runs)
        set_own_places(mons, pl, shapes, a['profiles'].split('\n'), frame)
    loud = pl['Layout'] != 'tile' or pl['Notes'] or pl['Problems'] or pl.get('OwnNotes') or any(s.get('Own') for s in pl['Slots'])
    for l in plan_lines(mons, pl):
        out.write('%s:%s\n' % ('say' if loud else 'log', l))
    for s, env in zip(pl['Slots'], shapes):
        for k in ('HOS_ASPECT', 'HOS_OUTPUT_RES', 'HOS_WINDOW_SIZE'):
            if k in env:
                out.write('env:%d:%s=%s\n' % (s['Player'], k, env[k]))
        if 'OutputSet' in env:
            out.write('env:%d:OUTPUT_SET=%s\n' % (s['Player'], env['OutputSet']))
        if s['Rect']:
            out.write('place:%d\n' % s['Player'])
    if from_x:
        out.write('x11\n')
    if a.get('out'):
        with open(a['out'], 'w', encoding='utf-8') as f:
            json.dump({'monitors': mons, 'plan': pl}, f)
    return 0


def cmd_monitors(out=sys.stdout):
    """The monitors for local-coop.sh's setup questions (phase 3): "mon<TAB>index<TAB>name<TAB>WxH<TAB>primary" each,
    in the plan's order (1 = the leftmost); 3 when X has none to give."""
    fake = os.environ.get('KIT_LOCAL_MONITORS')
    try:
        mons = fake_monitors(fake) if fake else x_monitors(X())
    except NoX:
        return 3
    for m in mons:
        r = m['Rect']
        out.write('mon\t%d\t%s\t%dx%d\t%d\n' % (m['Index'], m['Name'], r[2] - r[0], r[3] - r[1], 1 if m['Primary'] else 0))
    return 0 if mons else 3


def cmd_place(a):
    with open(a['plan'], encoding='utf-8') as f:
        pl = json.load(f)['plan']
    p = int(a['player'])
    slot = pl['Slots'][p - 1] if 0 < p <= len(pl['Slots']) else None
    if not slot or not slot['Rect']:
        return 0
    try:
        x = X()
    except NoX as e:
        log_to(a.get('log'), 'Local co-op: player %d not placed: %s.' % (p, e))
        return 0
    run_placer(x, slot, int(a['pid']), a.get('log'), a.get('frame'), state_file=a.get('state'))
    return 0


def main(argv):
    if not argv or argv[0] in ('-h', '--help'):
        print(__doc__)
        return 0
    a = _args(argv[1:])
    if argv[0] == 'plan':
        return cmd_plan(a)
    if argv[0] == 'place':
        return cmd_place(a)
    if argv[0] == 'monitors':
        return cmd_monitors()
    if argv[0] == 'keep-base':
        print(keep_base([e.strip() for e in a.get('entries', '').split(',')], a.get('settings', '')))
        return 0
    print('local_place.py: plan, place, monitors or keep-base (--help)', file=sys.stderr)
    return 2


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
