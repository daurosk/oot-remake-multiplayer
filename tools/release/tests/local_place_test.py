#!/usr/bin/env python3
"""Tests for the Linux kit's local co-op placer (tools/release/kit/linux-longshot/scripts/local_place.py, design
reports/design-linux-local-coop.md phase 2): the plan math row for row as the Windows kit's (tools/release/tests/
local_coop_test.ps1 "The windows", "Layouts", "local_full" rows over Get-KitLocalRects / Get-KitLocalPlan /
Get-KitLocalShapeEnv), every layout for 1-4 players on 1 and 2 monitors, coop-options.ini keys, a fake X list
(monitors, work areas from panel struts), the placer on a fake X (asked vs got, full screen, Longshot's own restart),
LONGSHOT_KEEP_BASE. Runs anywhere (no X needed).
  python tools/release/tests/local_place_test.py -v
"""
import io
import json
import os
import shutil
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, '..', 'kit', 'linux-longshot', 'scripts'))
import local_place as lp  # noqa: E402


def fake(i, x, y, w, h, dpi=96, primary=False, bar=0):   # (local_coop_test.ps1 New-FakeMonitor)
    return lp.monitor(i, '\\\\.\\DISPLAY%d' % i, x, y, w, h, primary, [x, y, x + w, y + h - bar], dpi)


M1080 = lambda: [fake(1, 0, 0, 1920, 1080, 96, True, 40)]
MIXED = lambda: [fake(1, 0, 0, 1920, 1080, 96, True, 40), fake(2, 1920, 0, 3840, 2160, 144)]
THREE = lambda: [fake(1, 0, 0, 1920, 1080, 96, True), fake(2, 1920, 0, 1920, 1080), fake(3, 3840, 0, 2560, 1440, 120)]
PORTRAIT = lambda: [fake(1, 0, 0, 1920, 1080, 96, True), fake(2, 1920, -420, 1080, 1920)]
def _read(path):
    if not os.path.exists(path):
        return ''
    with open(path, encoding='utf-8') as f:
        return f.read()


rect = lambda s: ','.join(map(str, s['Rect'])) if s['Rect'] else None


class Rects(unittest.TestCase):   # local_coop_test.ps1 "--- The windows ---"
    def test_two_halves(self):
        two = lp.rects([0, 0, 1920, 1040], 2)
        self.assertEqual(two, [[0, 0, 960, 1040], [960, 0, 960, 1040]])

    def test_4k_halves(self):
        k4 = lp.rects([0, 0, 3840, 2100], 2)
        self.assertEqual((k4[0][2], k4[0][3], k4[1][0]), (1920, 2100, 1920))

    def test_quarters_left_monitor(self):
        four = lp.rects([-1920, 100, 0, 1180], 4)
        self.assertEqual((len(four), four[3][0], four[3][1], four[0][3]), (4, -960, 640, 540))

    def test_three_quarters(self):
        three = lp.rects([0, 0, 1920, 1040], 3)
        self.assertEqual((len(three), three[2][0], three[2][1]), (3, 0, 520))

    def test_client_and_shape(self):
        f144 = (12, 46, 12, 12)   # (a 144 dpi frame; the rows only use its size)
        c4 = lp.client(lp.rects([0, 0, 3840, 2100], 2)[0], f144)
        self.assertEqual(c4, (1920 - 24, 2100 - 58))
        sh = lp.shape_env(c4, 144)
        self.assertEqual(sh['OutputSet'], 'system/graphics:output_res=' + sh['HOS_OUTPUT_RES'])
        self.assertEqual(sh['HOS_ASPECT'], '%d:%d' % c4)
        self.assertEqual(sh['HOS_OUTPUT_RES'], '%dx%d' % (c4[0] // 8 * 8, c4[1] // 8 * 8))
        self.assertEqual(sh['HOS_WINDOW_SIZE'], '%dx%d' % (round(c4[0] * 96 / 144), round(c4[1] * 96 / 144)))

    def test_row_451(self):
        own = lp.shape_env((1898, 2032), 144, (1920, 1080))
        self.assertEqual((own['HOS_OUTPUT_RES'], own['HOS_ASPECT'], own['HOS_WINDOW_SIZE']), ('1896x2032', '1898:2032', '1265x1355'))
        self.assertEqual(lp.shape_env((952, 1009), 96, (1920, 1080))['HOS_OUTPUT_RES'], '952x1008')
        self.assertEqual(lp.shape_env((952, 1009), 96, (1920, 1080))['HOS_WINDOW_SIZE'], '952x1009')
        self.assertEqual(lp.shape_env((1272, 1369), 96, (2560, 1440))['HOS_OUTPUT_RES'], '1272x1368')
        self.assertEqual(lp.shape_env((1272, 1369), 96, (1280, 720))['HOS_OUTPUT_RES'], '1272x1368')
        w, h = map(int, lp.shape_env((1898, 2032), 144, (1280, 720))['HOS_OUTPUT_RES'].split('x'))
        self.assertTrue(w == 1280 and abs(h - 2032 * 1280 / 1898) <= 8)
        w, h = map(int, lp.shape_env((952, 1009), 96, (640, 360))['HOS_OUTPUT_RES'].split('x'))
        self.assertTrue(w == 640 and abs(h - 1009 * 640 / 952) <= 8)
        self.assertEqual(lp.shape_env((952, 480), 96, (1280, 720))['HOS_OUTPUT_RES'], '952x480')

    def test_big_and_small(self):
        bw, bh = map(int, lp.shape_env((3824, 4200), 96)['HOS_OUTPUT_RES'].split('x'))
        self.assertTrue(bw * bh <= 5120 * 2880 and abs(bw / bh - 3824 / 4200) < 0.01)
        self.assertEqual(lp.client([0, 0, 300, 300], (12, 46, 12, 12)), (0, 0))
        self.assertEqual(lp.shape_env((0, 0), 96), {})


class Plan(unittest.TestCase):   # local_coop_test.ps1 "--- Layouts ---" and "local_full" rows
    def test_no_key_as_before(self):
        pl = lp.plan(M1080(), 2, {})
        old2 = lp.rects([0, 0, 1920, 1040], 2)
        self.assertEqual(pl['Layout'], 'tile')
        self.assertFalse(pl['Problems'] or pl['Notes'] or pl['Slots'][0]['Full'])
        self.assertEqual([s['Rect'] for s in pl['Slots']], old2)

    def test_monitors_on_one(self):
        pl = lp.plan(M1080(), 2, {'Layout': 'monitors'})
        self.assertEqual(len(pl['Problems']), 1)
        self.assertIn('1 monitor for 2 players: players 1 and 2 share monitor 1', pl['Problems'][0])
        self.assertFalse(pl['Slots'][0]['Full'])
        self.assertEqual(pl['Slots'][1]['Rect'][0], 960)

    def test_auto_on_one(self):
        pl = lp.plan(M1080(), 2, {'Layout': 'auto'})
        self.assertFalse(pl['Problems'])
        self.assertIn('share monitor 1', ' '.join(pl['Notes']))

    def test_two_monitors_full(self):
        pl = lp.plan(MIXED(), 2, {'Layout': 'monitors'})
        s = pl['Slots']
        self.assertFalse(pl['Problems'])
        self.assertTrue(s[0]['Full'] and s[1]['Full'])
        self.assertEqual((s[0]['Monitor'], s[1]['Monitor'], s[1]['Dpi']), (1, 2, 144))
        self.assertEqual((rect(s[1]), rect(s[0])), ('1920,0,3840,2160', '0,0,1920,1040'))

    def test_choice_keys(self):
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, 'coop-options.ini'), 'w', newline='') as f:
                f.write('# local_layout = side\r\nlocal_layout = Monitors\r\nlocal_monitors = \\\\.\\DISPLAY2, 1  # mine\r\nlocal_fit = 16:9\r\n')
            ch = lp.read_choice(d)
        self.assertEqual((ch['Layout'], ch['Fit'], ch['Monitors'], ch['Share']), ('monitors', '16:9', ['\\\\.\\DISPLAY2', '1'], ''))
        pl = lp.plan(MIXED(), 2, ch)
        self.assertEqual((pl['Slots'][0]['Monitor'], pl['Slots'][1]['Monitor'], pl['Fit']), (2, 1, '16:9'))
        _, shapes = lp.layout(MIXED(), 2, ch)
        self.assertEqual(shapes, [{}, {}])   # (picture 16:9: no shape switches)

    def test_full_slot_shape(self):
        pl, shapes = lp.layout(MIXED(), 2, {'Layout': 'monitors'}, (8, 31, 8, 8))
        self.assertEqual(shapes[1]['HOS_ASPECT'], '3840:2160')
        self.assertEqual(shapes[1]['HOS_WINDOW_SIZE'], '%dx%d' % (round((3840 - 16) * 96 / 144), round((2160 - 39) * 96 / 144)))
        self.assertEqual(shapes[0]['HOS_ASPECT'], '1920:1080')

    def test_three_monitors_four_players(self):
        pl = lp.plan(THREE(), 4, {'Layout': 'monitors'})
        s = pl['Slots']
        self.assertEqual((s[0]['Monitor'], s[3]['Monitor']), (1, 1))
        self.assertTrue(not s[0]['Full'] and s[1]['Full'] and s[2]['Full'] and s[3]['Rect'][0] == 960)
        self.assertRegex(' '.join(pl['Problems']), r'3 monitors for 4 players: players 1 and 4 share monitor 1 \(1920x1080, \\\\\.\\DISPLAY1\) side by side')
        pl = lp.plan(THREE(), 4, {'Layout': 'monitors', 'Share': 'stacked'})
        self.assertEqual((pl['Slots'][3]['Rect'][1], pl['Slots'][3]['Rect'][0]), (540, 0))

    def test_portrait(self):
        pl = lp.plan(PORTRAIT(), 2, {'Layout': 'stacked', 'Monitors': ['2']})
        s = pl['Slots']
        self.assertFalse(pl['Notes'])
        self.assertEqual((s[0]['Rect'][1], s[1]['Rect'][1], s[0]['Rect'][2], s[1]['Monitor']), (-420, 540, 1080, 2))
        pl = lp.plan(PORTRAIT(), 2, {'Layout': 'monitors'})
        self.assertTrue(pl['Slots'][1]['Full'])
        self.assertEqual(pl['Slots'][1]['Screen'][2:], [1080, 1920])

    def test_unplugged_monitor(self):
        pl = lp.plan(MIXED(), 2, {'Layout': 'monitors', 'Monitors': ['\\\\.\\DISPLAY9', '2']})
        self.assertEqual(len(pl['Problems']), 1)
        self.assertIn('DISPLAY9', pl['Problems'][0])
        self.assertIn('not connected', pl['Problems'][0])
        self.assertEqual(pl['Slots'][1]['Monitor'], 2)
        # (tile: player 1's saved monitor gone -> the primary, said)
        two = [lp.monitor(0, 'HDMI-1', -1920, 0, 1920, 1080), lp.monitor(0, 'DP-1', 0, 0, 2560, 1440, True)]
        pl = lp.plan(lp.order_monitors(two), 2, {'Layout': 'tile', 'Monitors': ['DP-3']})
        self.assertEqual(pl['Slots'][0]['Name'], 'DP-1')
        self.assertEqual(pl['Slots'][1]['Name'], 'DP-1')
        self.assertIn("Player 1's monitor DP-3 (local_monitors) is not connected", pl['Problems'][0])

    def test_linux_names(self):
        two = lp.order_monitors([lp.monitor(0, 'DP-1', 1920, 0, 2560, 1440, True), lp.monitor(0, 'HDMI-A-1', 0, 0, 1920, 1080)])
        self.assertEqual([m['Index'] for m in two], [1, 2])
        self.assertEqual(two[0]['Name'], 'HDMI-A-1')
        pl = lp.plan(two, 2, {'Layout': 'monitors', 'Monitors': ['dp-1', 'hdmi-a-1']})
        self.assertEqual((pl['Slots'][0]['Monitor'], pl['Slots'][1]['Monitor']), (2, 1))

    def test_shapes(self):
        pl = lp.plan(M1080(), 3, {'Layout': 'stacked'})
        self.assertEqual((pl['Slots'][2]['Rect'][1], pl['Slots'][1]['Rect'][0]), (520, 960))
        self.assertIn('too thin or too wide; they go in quarters', ' '.join(pl['Notes']))
        pl = lp.plan(M1080(), 2, {'Layout': 'stacked'})
        self.assertEqual((pl['Slots'][1]['Rect'][1], pl['Slots'][1]['Rect'][2]), (520, 1920))
        self.assertFalse(pl['Notes'])
        pl = lp.plan(M1080(), 4, {'Layout': 'side'})
        self.assertEqual(pl['Slots'][3]['Rect'][:2], [960, 520])
        pl = lp.plan(M1080(), 3, {'Layout': 'side'})
        self.assertEqual(pl['Slots'][2]['Rect'], [1280, 0, 640, 1040])
        pl = lp.plan(M1080(), 2, {'Layout': 'quarters'})
        self.assertEqual((pl['Slots'][1]['Rect'][0], pl['Slots'][1]['Rect'][3]), (960, 520))

    def test_free_and_unknown(self):
        pl = lp.plan(M1080(), 2, {'Layout': 'free'})
        self.assertTrue(pl['Slots'][0]['Rect'] is None and pl['Slots'][1]['Rect'] is None)
        self.assertIn('F11', ' '.join(pl['Notes']))
        self.assertEqual(lp.layout(M1080(), 2, {'Layout': 'free'})[1], [{}, {}])
        pl = lp.plan(M1080(), 2, {'Layout': 'grid'})
        self.assertEqual(pl['Layout'], 'tile')
        self.assertIn('grid is not a layout', ' '.join(pl['Notes']))

    def test_local_full(self):
        pl = lp.plan(MIXED(), 2, {'Layout': 'monitors'})
        self.assertTrue(pl['Slots'][0]['Full'] and pl['Slots'][1]['Full'] and not pl['Notes'])
        pl = lp.plan(MIXED(), 2, {'Layout': 'monitors', 'Full': ['window']})
        self.assertTrue(not pl['Slots'][0]['Full'] and rect(pl['Slots'][0]) == '0,0,1920,1040' and pl['Slots'][1]['Full'] and not pl['Notes'])
        pl = lp.plan(M1080(), 2, {'Layout': 'side', 'Full': ['full', 'full']})
        self.assertTrue(not pl['Slots'][0]['Full'] and not pl['Slots'][1]['Full'] and len(pl['Notes']) == 1 and not pl['Problems'])
        self.assertRegex(pl['Notes'][0], r'^Players 1 and 2 full screen: they share monitor 1')
        pl = lp.plan(THREE(), 4, {'Layout': 'monitors', 'Full': ['', 'window', '', 'full']})
        s = pl['Slots']
        self.assertEqual([x['Full'] for x in s], [False, False, True, False])
        self.assertEqual(len([n for n in pl['Notes'] if 'Player 4 full screen: shares monitor 1' in n]), 1)
        pl = lp.plan(MIXED(), 2, {'Layout': 'tile', 'Monitors': ['1', '2'], 'Full': ['full', 'full']})
        self.assertTrue(pl['Slots'][0]['Full'] and pl['Slots'][1]['Full'] and pl['Slots'][1]['Monitor'] == 2)
        pl = lp.plan(MIXED(), 2, {'Layout': 'tile', 'Monitors': ['1', '2']})
        self.assertTrue(not pl['Slots'][0]['Full'] and not pl['Slots'][1]['Full'] and rect(pl['Slots'][1]) == '1920,0,3840,2160')
        pl = lp.plan(MIXED(), 2, {'Layout': 'free', 'Full': ['full']})
        self.assertTrue(not pl['Slots'][0]['Full'] and pl['Slots'][0]['Rect'] is None and len(pl['Notes']) == 1 and 'F11' in pl['Notes'][0])
        pl = lp.plan(MIXED(), 2, {'Layout': 'monitors', 'Full': ['big']})
        self.assertTrue(pl['Slots'][0]['Full'])
        self.assertIn('local_full = big for player 1 is not known', ' '.join(pl['Notes']))

    def test_every_layout_players_monitors(self):
        """1-4 players x every layout x 1-2 monitors: one slot each, inside its monitor's work area, no two overlap
        on one monitor; 1 player: the whole work area (or full screen), never a Problem for tile."""
        for mons in (M1080, MIXED):
            for lay in lp.LAYOUTS:
                for n in (1, 2, 3, 4):
                    pl, shapes = lp.layout(mons(), n, {'Layout': lay})
                    self.assertEqual(len(pl['Slots']), n)
                    for s in pl['Slots']:
                        if lay == 'free':
                            self.assertIsNone(s['Rect'])
                            continue
                        m = mons()[s['Monitor'] - 1]
                        r, wk = s['Rect'], m['Work']
                        self.assertTrue(wk[0] <= r[0] and wk[1] <= r[1] and r[0] + r[2] <= wk[2] and r[1] + r[3] <= wk[3], (lay, n, r, wk))
                    on = {}
                    for s in pl['Slots']:
                        if s['Rect']:
                            for o in on.get(s['Monitor'], []):
                                a, b = s['Rect'], o
                                self.assertFalse(a[0] < b[0] + b[2] and b[0] < a[0] + a[2] and a[1] < b[1] + b[3] and b[1] < a[1] + a[3], (lay, n, a, b))
                            on.setdefault(s['Monitor'], []).append(s['Rect'])
                    if n == 1 and lay != 'free':
                        wk = mons()[pl['Slots'][0]['Monitor'] - 1]['Work']
                        self.assertEqual(pl['Slots'][0]['Rect'], [wk[0], wk[1], wk[2] - wk[0], wk[3] - wk[1]])
                    if lay == 'tile':
                        self.assertFalse(pl['Problems'])


class FakeX:
    """A fake X: monitors, panels' struts, client windows (pid, viewable, client geometry, frame), recorded requests."""

    def __init__(self, mons=(), struts=(), workarea=None, root=(1920, 1080), frame=(0, 30, 0, 0), moveresize=True):
        self.mons, self._struts, self._wa, self._root = list(mons), list(struts), workarea, root
        self.wins, self.frame, self.calls, self._mr = {}, frame, [], moveresize

    def monitors(self): return self.mons
    def struts(self): return self._struts
    def workarea(self): return self._wa
    def root_size(self): return self._root
    def supported(self, name): return self._mr
    def windows(self): return list(self.wins)
    def pid(self, w): return self.wins[w]['pid']
    def viewable(self, w): return self.wins[w]['view']
    def extents(self, w): return self.frame if w in self.wins else None
    def sync(self): pass

    def geometry(self, w):
        return tuple(self.wins[w]['geo']) if w in self.wins else None

    def state(self, w, add, names):
        self.calls.append(('state', w, add, tuple(names)))
        if add and '_NET_WM_STATE_FULLSCREEN' in names:
            self.wins[w]['geo'] = list(self.full)

    def move(self, w, x, y, cw, ch):
        self.calls.append(('move', w, x, y, cw, ch))
        f = self.frame
        self.wins[w]['geo'] = [x + f[0], y + f[1], cw, ch]


class XList(unittest.TestCase):
    def test_monitors_from_x(self):
        x = FakeX(mons=[('DP-1', 1920, 0, 2560, 1440, False), ('eDP-1', 0, 0, 1920, 1080, True)], root=(4480, 1440),
                  struts=[[0, 0, 0, 44, 0, 0, 0, 0, 0, 0, 0, 1919]])   # (a 44 px panel at the bottom of the root, x 0-1919)
        mons = lp.x_monitors(x)
        self.assertEqual([m['Name'] for m in mons], ['eDP-1', 'DP-1'])
        self.assertTrue(mons[0]['Primary'])
        # (the bottom strut reaches y 1396 of the root: the 1080-high laptop screen is not under it, the 1440 one is not
        # inside x 0-1919: neither loses a row; a panel there would be at the root's bottom, so test one that is)
        self.assertEqual(mons[0]['Work'], [0, 0, 1920, 1080])
        x._struts = [[0, 0, 0, 40, 0, 0, 0, 0, 0, 0, 1920, 4479]]   # (a 40 px panel under DP-1)
        mons = lp.x_monitors(x)
        self.assertEqual((mons[0]['Work'], mons[1]['Work']), ([0, 0, 1920, 1080], [1920, 0, 4480, 1400]))

    def test_workarea_when_no_struts(self):
        x = FakeX(mons=[('DP-1', 0, 0, 1920, 1080, True)], workarea=[0, 32, 1920, 1048])
        self.assertEqual(lp.x_monitors(x)[0]['Work'], [0, 32, 1920, 1080])

    def test_fake_env_list(self):
        mons = lp.fake_monitors(json.dumps([{'name': 'B', 'x': 1920, 'y': 0, 'w': 1920, 'h': 1080},
                                            {'name': 'A', 'x': 0, 'y': 0, 'w': 1920, 'h': 1080, 'primary': True, 'work': [0, 0, 1920, 1040]}]))
        self.assertEqual([(m['Index'], m['Name']) for m in mons], [(1, 'A'), (2, 'B')])
        self.assertEqual(mons[0]['Work'], [0, 0, 1920, 1040])

    def test_plan_command_lines(self):
        env = {'KIT_LOCAL_MONITORS': json.dumps([{'name': 'DP-1', 'x': 0, 'y': 0, 'w': 1920, 'h': 1080, 'primary': True, 'work': [0, 0, 1920, 1040]},
                                                  {'name': 'HDMI-1', 'x': 1920, 'y': 0, 'w': 1920, 'h': 1080}])}
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, 'coop-options.ini'), 'w') as f:
                f.write('local_layout = monitors\nlocal_monitors = HDMI-1, DP-1\n')
            old = dict(os.environ)
            os.environ.update(env)
            try:
                out = io.StringIO()
                code = lp.cmd_plan({'data': d, 'players': '2', 'out': os.path.join(d, 'p.json')}, out)
            finally:
                os.environ.clear()
                os.environ.update(old)
            lines = out.getvalue().splitlines()
            saved = json.loads(_read(os.path.join(d, 'p.json')))
        self.assertEqual(code, 0)
        self.assertIn('say:Local co-op layout: monitors, 2 monitor(s)', lines)
        self.assertIn('say:  player 1: monitor 2 (1920x1080, HDMI-1), full screen', lines)
        self.assertIn('env:1:HOS_ASPECT=1920:1080', lines)
        self.assertIn('env:2:OUTPUT_SET=system/graphics:output_res=1920x1080', lines)
        self.assertIn('place:1', lines)
        self.assertNotIn('x11', lines)   # (a fake list: no placers)
        self.assertEqual(saved['plan']['Slots'][0]['Monitor'], 2)

    def test_plan_no_x(self):
        old = dict(os.environ)
        for k in ('KIT_LOCAL_MONITORS', 'DISPLAY'):
            os.environ.pop(k, None)
        os.environ['WAYLAND_DISPLAY'] = 'wayland-0'
        try:
            out = io.StringIO()
            code = lp.cmd_plan({'data': '.', 'players': '2'}, out)
        finally:
            os.environ.clear()
            os.environ.update(old)
        self.assertEqual(code, 3)
        self.assertRegex(out.getvalue(), r'^say:Local co-op: a Wayland session without X \(XWayland\)')


class Placer(unittest.TestCase):
    def run_seat(self, x, slot, script, wait=5, naps=None):
        """script: per poll, a callable run before the look (adds windows, ends the builder: returns False)."""
        steps = iter(script)
        naps = [] if naps is None else naps
        state = {'alive': True, 'game': 0}
        lp_alive, lp_game = lp.alive, lp.game_pid
        lp.alive = lambda pid: state['alive']
        lp.game_pid = lambda b: state['game']
        t = [0.0]
        try:
            with tempfile.TemporaryDirectory() as d:
                log, ff = os.path.join(d, 'local-coop.log'), os.path.join(d, 'frame.txt')
                orig_sleep = lp.time.sleep
                lp.time.sleep = lambda s: None
                try:
                    def nap(s):
                        naps.append(s)
                        t[0] += 1
                        try:
                            next(steps)(state)
                        except StopIteration:
                            state['alive'] = False
                    n = lp.run_placer(x, slot, 1234, log, ff, wait=wait, poll=1, clock=lambda: t[0], nap=nap)
                finally:
                    lp.time.sleep = orig_sleep
                text = _read(log)
                frame = _read(ff)
        finally:
            lp.alive, lp.game_pid = lp_alive, lp_game
        return n, text, frame

    def test_window_placed_then_again_after_restart(self):
        x = FakeX(frame=(1, 30, 1, 1))
        slot = {'Player': 2, 'Monitor': 1, 'Rect': [960, 0, 960, 1040], 'Full': False, 'Screen': [0, 0, 1920, 1080]}

        def show(pid, win):
            def f(st):
                st['game'] = pid
                x.wins[win] = {'pid': pid, 'view': True, 'geo': [100, 100, 640, 480]}
            return f

        def other(st):   # (another game's window: never moved)
            x.wins[99] = {'pid': 777, 'view': True, 'geo': [0, 0, 10, 10]}
        n, text, frame = self.run_seat(x, slot, [other, show(50, 7), lambda st: None, show(51, 8), lambda st: None])
        moves = [c for c in x.calls if c[0] == 'move']
        self.assertEqual(n, 2)
        self.assertEqual(moves, [('move', 7, 960, 0, 958, 1009), ('move', 8, 960, 0, 958, 1009)])
        self.assertIn('player 2 window: asked 960,0 960x1040, got 960,0 960x1040 (frame 1,30,1,1).', text)
        self.assertIn('player 2 window again (a new game)', text)
        self.assertEqual(frame.split(), ['1', '30', '1', '1'])

    def test_placed_window_looks_less_often_until_a_restart(self):
        # review-build-linux-local-coop-p2 note: /proc every 0.5 s for as long as each seat runs; once placed it waits longer.
        x = FakeX(frame=(1, 30, 1, 1))
        slot = {'Player': 2, 'Monitor': 1, 'Rect': [960, 0, 960, 1040], 'Full': False, 'Screen': [0, 0, 1920, 1080]}

        def show(pid, win):
            def f(st):
                st['game'] = pid
                x.wins[win] = {'pid': pid, 'view': True, 'geo': [100, 100, 640, 480]}
            return f

        def restart(st):   # (Longshot's restart: a new game, its window not up yet)
            x.wins.pop(7, None)
            st['game'] = 51
        naps = []
        n, _, _ = self.run_seat(x, slot, [lambda st: None, show(50, 7), lambda st: None, restart, show(51, 8)], naps=naps)
        self.assertEqual(n, 2)
        slow = lp.SETTLED_POLL_TIMES
        # (each look, then its nap: none; none; placed now; placed before: slow; the new game's window not up; placed)
        self.assertEqual(naps, [1, 1, 1, slow, 1, 1])

    def test_full_screen(self):
        x = FakeX(frame=(0, 0, 0, 0))
        x.full = [1920, 0, 3840, 2160]
        slot = {'Player': 1, 'Monitor': 2, 'Rect': [1920, 0, 3840, 2160], 'Full': True, 'Screen': [1920, 0, 3840, 2160]}

        def show(st):
            st['game'] = 60
            x.wins[5] = {'pid': 60, 'view': True, 'geo': [0, 0, 800, 600]}
        n, text, _ = self.run_seat(x, slot, [show, lambda st: None])
        self.assertEqual(n, 1)
        self.assertIn(('state', 5, True, ('_NET_WM_STATE_FULLSCREEN',)), x.calls)
        self.assertLess(x.calls.index(('move', 5, 1920, 0, 3840, 2160)), x.calls.index(('state', 5, True, ('_NET_WM_STATE_FULLSCREEN',))))
        self.assertIn('asked full screen on monitor 2 (3840x2160 at 1920,0), got 1920,0 3840x2160', text)

    def test_no_window_said_once(self):
        x = FakeX()
        slot = {'Player': 3, 'Monitor': 1, 'Rect': [0, 520, 960, 520], 'Full': False, 'Screen': [0, 0, 1920, 1080]}

        def game(st):
            st['game'] = 70
        n, text, _ = self.run_seat(x, slot, [game] + [lambda st: None] * 8, wait=3)
        self.assertEqual(n, 0)
        self.assertEqual(text.count('player 3: no window of its game (pid 70) in 3 s'), 1)

    def test_not_viewable_waits(self):
        x = FakeX()
        slot = {'Player': 2, 'Monitor': 1, 'Rect': [960, 0, 960, 1040], 'Full': False, 'Screen': [0, 0, 1920, 1080]}

        def hidden(st):
            st['game'] = 80
            x.wins[9] = {'pid': 80, 'view': False, 'geo': [0, 0, 1, 1]}

        def shown(st):
            x.wins[9]['view'] = True
        n, _, _ = self.run_seat(x, slot, [hidden, lambda st: None, shown, lambda st: None])
        self.assertEqual(n, 1)


class WindowMemory(unittest.TestCase):   # local_coop_test.ps1 "memory:" / "identity:" rows, the Linux way
    TWO = [{'name': 'DP-1', 'x': 0, 'y': 0, 'w': 1920, 'h': 1080, 'primary': True, 'work': [0, 0, 1920, 1040]},
           {'name': 'HDMI-1', 'x': 1920, 'y': 0, 'w': 2560, 'h': 1440}]

    def plan(self, d, mons, players=2, profiles=None, ini='local_layout = tile\n'):
        with open(os.path.join(d, 'coop-options.ini'), 'w') as f:
            f.write(ini)
        with open(os.path.join(d, 'frame.txt'), 'w') as f:
            f.write('2 30 2 2\n')
        old = dict(os.environ)
        os.environ['KIT_LOCAL_MONITORS'] = json.dumps(mons)
        try:
            out = io.StringIO()
            a = {'data': d, 'players': str(players), 'out': os.path.join(d, 'p.json'), 'frame': os.path.join(d, 'frame.txt')}
            if profiles is not None:
                a['profiles'] = '\n'.join(profiles) + '\n'
            code = lp.cmd_plan(a, out)
        finally:
            os.environ.clear()
            os.environ.update(old)
        self.assertEqual(code, 0)
        return out.getvalue().splitlines(), json.loads(_read(os.path.join(d, 'p.json')))['plan']

    def seat(self, d, name='profileB'):
        p = os.path.join(d, name)
        os.makedirs(os.path.join(p, 'squadala'), exist_ok=True)
        return p

    def now(self, prof, text):
        with open(os.path.join(prof, 'squadala', 'window-now.txt'), 'w') as f:
            f.write(text)

    def test_window_now_text(self):
        n = lp.window_now('rect=10,20,800,600\r\nfull=0\nmonitor_id=sdl3:x11:DELL U2415\nmonitor_rect=0,0,0,0\ndpi=0\narea=client\nnew=1\n')
        self.assertEqual((n['Rect'], n['Full'], n['MonitorId'], n['MonitorRect'], n['Client']), ([10, 20, 800, 600], False, 'sdl3:x11:DELL U2415', None, True))
        self.assertIsNone(lp.window_now('rect=1,2,3,4\nfull=0\n'))   # (too small)
        self.assertIsNone(lp.window_now('rect=1,2,800,600\nfull=2\n'))
        self.assertFalse(lp.window_now('rect=1,2,800,600\nfull=1\n')['Client'])
        self.assertEqual(lp.outer_rect([10, 40, 800, 600], (2, 30, 2, 2)), [8, 10, 804, 632])

    def test_no_profiles_no_files(self):   # (the plan as before: nothing read or written)
        with tempfile.TemporaryDirectory() as d:
            b = self.seat(d)
            self.now(b, 'rect=100,100,800,600\nfull=0\narea=client\n')
            lines, pl = self.plan(d, self.TWO)
            self.assertTrue(os.path.exists(os.path.join(b, 'squadala', 'window-now.txt')))
            self.assertFalse(os.path.exists(os.path.join(b, 'squadala', 'run-shape.txt')))
            self.assertNotIn('Key', pl['Slots'][1])

    def test_moved_window_comes_back_then_at_its_slot_is_forgotten(self):
        with tempfile.TemporaryDirectory() as d:
            a, b = self.seat(d, 'profile'), self.seat(d)
            lines, pl = self.plan(d, self.TWO, profiles=[a, b])
            seat = lp.read_seat(b)
            self.assertEqual(seat['slot'], '2|tile|DP-1|960,0,960,1040|0')
            self.assertEqual((seat['slot_rect'], seat['slot_full']), ('960,0,960,1040', '0'))
            # (game 2 dragged to the other monitor and made smaller: its own area written)
            self.now(b, 'rect=2102,130,1200,700\nfull=0\nmonitor_id=sdl3:x11:Q27\nmonitor_rect=0,0,0,0\ndpi=0\narea=client\n')
            lines, pl = self.plan(d, self.TWO, profiles=[a, b])
            s = pl['Slots'][1]
            self.assertEqual((s['Rect'], s['Full'], s['Monitor'], s.get('Own')), ([2100, 100, 1204, 732], False, 2, True))
            self.assertIn('say:  player 2: monitor 2 (2560x1440, HDMI-1), your own place, at 2100,100 1204x732', lines)
            self.assertIn('env:2:HOS_ASPECT=1200:700', lines)
            self.assertIn('place:2', lines)
            self.assertFalse(os.path.exists(os.path.join(b, 'squadala', 'window-now.txt')))
            e = lp.read_places(b)
            self.assertEqual((len(e), e[0]['Key'], e[0]['MonitorName'], e[0]['MonitorRect'], e[0]['MonitorId']),
                             (1, '2|tile|DP-1|960,0,960,1040|0', 'HDMI-1', [1920, 0, 2560, 1440], 'sdl3:x11:Q27'))
            self.assertEqual(lp.read_seat(b)['slot'], '2|tile|DP-1|960,0,960,1040|0')   # (the slot's key, not the own place's)
            # (a start with nothing new: the same own place)
            lines, pl = self.plan(d, self.TWO, profiles=[a, b])
            self.assertTrue(pl['Slots'][1].get('Own'))
            # (moved back to its slot, 3 px off: the entry goes)
            self.now(b, 'rect=965,30,955,1007\nfull=0\narea=client\n')
            lines, pl = self.plan(d, self.TWO, profiles=[a, b])
            self.assertFalse(pl['Slots'][1].get('Own'))
            self.assertEqual(pl['Slots'][1]['Rect'], [960, 0, 960, 1040])
            self.assertEqual(lp.read_places(b), [])

    def test_full_screen_remembered(self):
        with tempfile.TemporaryDirectory() as d:
            a, b = self.seat(d, 'profile'), self.seat(d)
            self.plan(d, self.TWO, profiles=[a, b])
            self.now(b, 'rect=2000,100,1280,720\nfull=1\narea=client\n')
            lines, pl = self.plan(d, self.TWO, profiles=[a, b])
            s = pl['Slots'][1]
            self.assertEqual((s['Full'], s['Monitor'], s['Screen']), (True, 2, [1920, 0, 2560, 1440]))
            self.assertIn('env:2:HOS_ASPECT=2560:1440', lines)
            self.assertIn('say:  player 2: monitor 2 (2560x1440, HDMI-1), your own place, full screen', lines)

    def test_named_monitors_and_full_slot_left_at_its_place(self):   # (rc-0144-4, 12-20; local_coop_test.ps1 'named')
        ini = 'local_layout = monitors\nlocal_monitors = DP-1, HDMI-1\n'
        with tempfile.TemporaryDirectory() as d:
            a, b = self.seat(d, 'profile'), self.seat(d)
            lines, pl = self.plan(d, self.TWO, profiles=[a, b], ini=ini)
            s = pl['Slots'][1]
            self.assertTrue(s['Named'] and s['Full'] and s['Monitor'] == 2)
            self.assertFalse(self.plan(d, self.TWO, profiles=[a, b])[1]['Slots'][1]['Named'])
            lines, pl = self.plan(d, self.TWO, profiles=[a, b], ini=ini)
            key, r = lp.read_seat(b)['slot'], pl['Slots'][1]['Rect']
            # (closed as a window at the full slot's own place: nothing remembered)
            self.now(b, 'rect=%d,%d,%d,%d\nfull=0\n' % (r[0] + 2, r[1] + 1, r[2] - 2, r[3]))
            lines, pl = self.plan(d, self.TWO, profiles=[a, b], ini=ini)
            self.assertEqual(lp.read_places(b), [])
            self.assertTrue(pl['Slots'][1]['Full'] and not pl['Slots'][1].get('Own'))
            # (an older kit's entry of the same kind: forgotten, full screen again)
            lp.save_places(b, [{'Key': key, 'Rect': list(r), 'Full': False, 'MonitorRect': [1920, 0, 2560, 1440], 'MonitorName': 'HDMI-1'}])
            lines, pl = self.plan(d, self.TWO, profiles=[a, b], ini=ini)
            self.assertEqual(lp.read_places(b), [])
            self.assertTrue(pl['Slots'][1]['Full'] and not pl['Slots'][1].get('Own'))
            # (a place left on another monitor than local_monitors names: not used, said, forgotten)
            lp.save_places(b, [{'Key': key, 'Rect': [100, 100, 876, 736], 'Full': False, 'MonitorRect': [0, 0, 1920, 1080], 'MonitorName': 'DP-1'}])
            lines, pl = self.plan(d, self.TWO, profiles=[a, b], ini=ini)
            self.assertIn("say:  Note: player 2's own window place is not used: it is on another monitor than the setup's (local_monitors).", lines)
            self.assertEqual((pl['Slots'][1]['Monitor'], pl['Slots'][1]['Full'], lp.read_places(b)), (2, True, []))
            # (moved on purpose on the named monitor: still the player's own)
            lp.save_places(b, [{'Key': key, 'Rect': [2000, 100, 1280, 760], 'Full': False, 'MonitorRect': [1920, 0, 2560, 1440], 'MonitorName': 'HDMI-1'}])
            lines, pl = self.plan(d, self.TWO, profiles=[a, b], ini=ini)
            s = pl['Slots'][1]
            self.assertEqual((s.get('Own'), s['Rect'], s['Full'], s['Monitor']), (True, [2000, 100, 1280, 760], False, 2))

    def test_monitor_moved_resized_unplugged_and_back(self):
        with tempfile.TemporaryDirectory() as d:
            a, b = self.seat(d, 'profile'), self.seat(d)
            self.plan(d, self.TWO, profiles=[a, b])
            self.now(b, 'rect=2102,130,1200,700\nfull=0\narea=client\n')
            self.plan(d, self.TWO, profiles=[a, b])
            moved = [dict(self.TWO[0]), dict(self.TWO[1], x=-2560)]   # (HDMI-1 now left of DP-1: the place moves with it)
            lines, pl = self.plan(d, moved, profiles=[a, b])
            hd = next(s for s in pl['Slots'] if s['Player'] == 2)
            self.assertEqual((hd['Rect'], hd.get('Own')), ([-2380, 100, 1204, 732], True))
            other = [dict(self.TWO[0]), dict(self.TWO[1], w=1920, h=1080)]
            lines, pl = self.plan(d, other, profiles=[a, b])
            self.assertIn("say:  Note: player 2's own window place is not used: its monitor changed size.", lines)
            lines, pl = self.plan(d, [self.TWO[0]], profiles=[a, b])
            self.assertIn("say:  Note: player 2's own window place is not used: its monitor is not connected (or changed size or place).", lines)
            self.assertEqual(len(lp.read_places(b)), 1)   # (kept for when it comes back)
            lines, pl = self.plan(d, self.TWO, profiles=[a, b])
            self.assertTrue(pl['Slots'][1].get('Own'))

    def test_other_setup_other_slot_and_max(self):
        with tempfile.TemporaryDirectory() as d:
            a, b = self.seat(d, 'profile'), self.seat(d)
            self.plan(d, self.TWO, profiles=[a, b])
            self.now(b, 'rect=2102,130,1200,700\nfull=0\narea=client\n')
            self.plan(d, self.TWO, profiles=[a, b])
            lines, pl = self.plan(d, self.TWO, profiles=[a, b], ini='local_layout = monitors\n')
            self.assertFalse(pl['Slots'][1].get('Own'))
            self.assertEqual(lp.read_seat(b)['slot'], '2|monitors|HDMI-1|0,0,2560,1440|1')
            places = [{'Key': 'k%d' % i, 'Rect': [0, 0, 800, 600], 'Full': False, 'MonitorRect': None} for i in range(10)]
            lp.save_places(b, places)
            self.assertEqual([e['Key'] for e in lp.read_places(b)], ['k%d' % i for i in range(8)])

    def test_running_seat_not_touched(self):   # (the game's Start: '' for a seat that runs)
        with tempfile.TemporaryDirectory() as d:
            a, b = self.seat(d, 'profile'), self.seat(d)
            self.now(b, 'rect=100,100,800,600\nfull=0\narea=client\n')
            self.plan(d, self.TWO, profiles=['', ''])
            self.assertTrue(os.path.exists(os.path.join(b, 'squadala', 'window-now.txt')))

    def test_placer_restart_at_own_place(self):
        x = FakeX(frame=(1, 30, 1, 1))
        slot = {'Player': 2, 'Monitor': 1, 'Rect': [960, 0, 960, 1040], 'Full': False, 'Screen': [0, 0, 1920, 1080]}
        with tempfile.TemporaryDirectory() as d:
            st = os.path.join(d, 'window-now.txt')
            with open(st, 'w') as f:
                f.write('rect=201,130,800,600\nfull=0\narea=client\n')

            def show(pid, win):
                def f(state):
                    state['game'] = pid
                    x.wins[win] = {'pid': pid, 'view': True, 'geo': [100, 100, 640, 480]}
                return f
            steps = iter([show(50, 7), lambda s: None, show(51, 8), lambda s: None])
            state = {'alive': True, 'game': 0}
            lp_alive, lp_game, orig_sleep = lp.alive, lp.game_pid, lp.time.sleep
            lp.alive, lp.game_pid, lp.time.sleep = (lambda p: state['alive']), (lambda b: state['game']), (lambda s: None)

            def nap(s):
                try:
                    next(steps)(state)
                except StopIteration:
                    state['alive'] = False
            try:
                lp.run_placer(x, slot, 1234, os.path.join(d, 'log'), None, wait=5, poll=1, clock=lambda: 0, nap=nap, state_file=st)
            finally:
                lp.alive, lp.game_pid, lp.time.sleep = lp_alive, lp_game, orig_sleep
            log = _read(os.path.join(d, 'log'))
        moves = [c for c in x.calls if c[0] == 'move']
        self.assertEqual(moves, [('move', 7, 960, 0, 958, 1009), ('move', 8, 200, 100, 800, 600)])
        self.assertIn('again (a new game): asked 200,100 802x631 (its own place)', log)


class GamePid(unittest.TestCase):
    def test_proc(self):
        with tempfile.TemporaryDirectory() as d:
            exe = os.path.join(d, 'longshot-game')
            open(exe, 'w').close()
            other = os.path.join(d, 'squadala-longshot')
            open(other, 'w').close()
            try:
                for pid, ppid, target in ((100, 1, other), (101, 100, exe), (102, 1, exe)):
                    os.makedirs(os.path.join(d, 'proc', str(pid)))
                    os.symlink(target, os.path.join(d, 'proc', str(pid), 'exe'))
                    with open(os.path.join(d, 'proc', str(pid), 'stat'), 'w') as f:
                        f.write('%d (a b) S %d 1 1\n' % (pid, ppid))
            except (OSError, NotImplementedError):
                self.skipTest('no symlinks here')
            self.assertEqual(lp.game_pid(100, os.path.join(d, 'proc')), 101)
            self.assertEqual(lp.game_pid(102, os.path.join(d, 'proc')), 102)
            self.assertEqual(lp.game_pid(103, os.path.join(d, 'proc')), 0)

    def test_never_the_shader_preparation(self):
        # fix-live-v420-prepare-child-0144: v4.1.0 "longshot-game --prepare-shaders", v4.2.0 prepare/longshot-game
        with tempfile.TemporaryDirectory() as d:
            proc = os.path.join(d, 'proc')
            os.makedirs(os.path.join(d, 'prepare'))
            game, prep = os.path.join(d, 'longshot-game'), os.path.join(d, 'prepare', 'longshot-game')
            for f in (game, prep):
                open(f, 'w').close()

            def add(pid, ppid, exe, *args):
                os.makedirs(os.path.join(proc, str(pid)))
                os.symlink(exe, os.path.join(proc, str(pid), 'exe'))
                with open(os.path.join(proc, str(pid), 'stat'), 'w') as f:
                    f.write('%d (x) S %d 1 1\n' % (pid, ppid))
                with open(os.path.join(proc, str(pid), 'cmdline'), 'wb') as f:
                    f.write(b''.join(a.encode() + b'\0' for a in (exe,) + args))
            try:
                add(201, 200, prep, '--prepare-shaders', '--compile-shaders', 'most')
                add(202, 200, game, '--prepare-shaders', '--compile-shaders', 'most')
            except (OSError, NotImplementedError):
                self.skipTest('no symlinks here')
            self.assertEqual(lp.game_pid(200, proc), 0, 'only the preparation: no game yet')
            add(203, 200, game)
            self.assertEqual(lp.game_pid(200, proc), 203, 'preparation alive + game alive')
            for p in ('201', '202'):
                shutil.rmtree(os.path.join(proc, p))
            self.assertEqual(lp.game_pid(200, proc), 203, 'preparation ended + game alive')
            shutil.rmtree(os.path.join(proc, '203'))
            self.assertEqual(lp.game_pid(200, proc), 0, 'the game ended')


class KeepBase(unittest.TestCase):
    def test_keep_base(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, 'settings.toml')
            with open(p, 'w') as f:
                f.write('[other]\nfullscreen = 1\n["system/graphics"]\nfullscreen = 0 # x\noutput_res = "1920x1080"\n'
                        'fullscreen_monitor_id = "a,b"\n[system/controls]\nmouse_camera = 1\n')
            got = lp.keep_base(['system/graphics:fullscreen=0', 'system/graphics:output_res=960x1040',
                                'system/controls:mouse_camera=2', 'system/graphics:fullscreen_monitor=0',
                                'system/skip-title:skip_title_screen=0', 'bad'], p)
        self.assertEqual(got, 'system/graphics:fullscreen=0,system/graphics:output_res="1920x1080",'
                              'system/controls:mouse_camera=1,system/graphics:fullscreen_monitor="a\\,b",'
                              'system/skip-title:skip_title_screen=')

    def test_no_file(self):
        self.assertEqual(lp.keep_base(['a/b:c=1'], '/nowhere/settings.toml'), 'a/b:c=')


if __name__ == '__main__':
    unittest.main()
