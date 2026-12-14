"""Tests for hookshot/patches-v4 0049 (build-local-coop-remember-0143-p1): HOS_COOP_WINDOW_STATE's file, host/hos_coop_state.h.

A local co-op game (only with HOS_COOP_WINDOW_STATE, which the kit's local-coop.ps1 sets) writes its window's own state
to <profile>\\squadala\\window-now.txt when the player ends a move or resize, after each full-screen change and at the
close; the launcher folds it into window-places.txt per plan slot and gives the window that place at the next start.
The test takes hos_coop_state.h out of patch 0049 (and hos_coop_rect.h, which it includes, out of 0032) and compiles a
harness (cc, gcc or clang; skipped where there is none); and checks where display.c writes and reads it. The launcher
side is tools/release/tests/local_coop_test.ps1 ("window memory").

    python tools/hookshot/tests/test_coop_window_state_v4.py
"""
import os
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES_V4 = os.path.join(REPO, "hookshot", "patches-v4")


def patch_text(number):
    name = next(n for n in sorted(os.listdir(PATCHES_V4)) if n.startswith(number + "-"))
    with open(os.path.join(PATCHES_V4, name), encoding="utf-8") as f:
        return f.read()


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def added_file(text, path):
    """The whole of a file the patch adds"""
    return "\n".join(line[1:] for line in file_part(text, path).split("\n") if line.startswith("+") and not line.startswith("+++")) + "\n"


HARNESS = r"""
#include <stdio.h>
#include <string.h>
#include "hos_coop_state.h"
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); return 1; } } while (0)
int main(void) {
    HosCoopWindowState s, t;
    char text[1024];
    memset(&s, 0, sizeof s);
    s.x = -1913, s.y = 8, s.w = 960, s.h = 1040, s.full = 1, s.mx = -1920, s.my = 0, s.mw = 1920, s.mh = 1080, s.dpi = 144;
    strcpy(s.monitor_id, "\\\\?\\DISPLAY#GSM5B09#5&1a2b3c&0&UID4352#{e6f07b5f-ee97-4a90-b076-33f57bf4eaa7}");
    const int n = hos_coop_state_format(text, sizeof text, &s);
    CHECK(n > 0 && (size_t)n == strlen(text));
    CHECK(strstr(text, "rect=-1913,8,960,1040\nfull=1\nmonitor_id=\\\\?\\DISPLAY#GSM5B09") == text);
    CHECK(strstr(text, "\nmonitor_rect=-1920,0,1920,1080\ndpi=144\n") != NULL);
    CHECK(hos_coop_state_parse(text, &t));
    CHECK(t.x == -1913 && t.y == 8 && t.w == 960 && t.h == 1040 && t.full == 1);
    CHECK(t.mx == -1920 && t.my == 0 && t.mw == 1920 && t.mh == 1080 && t.dpi == 144);
    CHECK(!strcmp(t.monitor_id, s.monitor_id));
    /* too small a buffer: nothing */
    CHECK(hos_coop_state_format(text, 20, &s) == 0);
    /* a line break in the id never makes a second line */
    strcpy(s.monitor_id, "a\nfull=0");
    CHECK(hos_coop_state_format(text, sizeof text, &s) > 0 && hos_coop_state_parse(text, &t) && t.full == 1 && !strcmp(t.monitor_id, "a full=0"));
    /* CRLF, unknown keys, any order; the optional keys may be missing or bad */
    CHECK(hos_coop_state_parse("future=1\r\nfull=0\r\nrect=10,20,640,480\r\n", &t) && t.x == 10 && t.h == 480 && !t.full && !t.dpi && !t.mw);
    CHECK(hos_coop_state_parse("rect=0,0,640,480\nfull=0\nmonitor_rect=0,0,10\ndpi=x", &t) && t.mw == 0 && t.dpi == 0);
    /* no rect, a bad rect, no full, a bad full: not a state, all cleared */
    t.x = 7;
    CHECK(!hos_coop_state_parse("full=0\n", &t) && t.x == 0);
    CHECK(!hos_coop_state_parse("rect=0,0,63,480\nfull=0\n", &t));
    CHECK(!hos_coop_state_parse("rect=0,0,640,480x\nfull=0\n", &t));
    CHECK(!hos_coop_state_parse("rect=0,0,640,480\n", &t));
    CHECK(!hos_coop_state_parse("rect=0,0,640,480\nfull=2\n", &t));
    CHECK(!hos_coop_state_parse("rect=0,0,640,480\nfull=10\n", &t));
    CHECK(!hos_coop_state_parse("", &t));
    printf("ok\n");
    return 0;
}
"""


def compiler():
    for cc in ("cc", "gcc", "clang"):
        if shutil.which(cc):
            return cc
    return None


class CoopWindowState(unittest.TestCase):
    def test_display_c_writes_at_the_players_moves_full_screen_and_close_and_reads_at_creation(self):
        text = patch_text("0049")
        header = added_file(text, "host/hos_coop_state.h")
        for name in ("static inline int hos_coop_state_format(", "static inline int hos_coop_state_parse(", '#include "hos_coop_rect.h"'):
            self.assertIn(name, header)
        display = file_part(text, "host/display.c")
        added = "\n".join(line[1:] for line in display.split("\n") if line.startswith("+") and not line.startswith("+++"))
        self.assertIn('_wgetenv(L"HOS_COOP_WINDOW_STATE")', added)
        self.assertIn('case WM_EXITSIZEMOVE:', added)
        self.assertIn('coop_state_write(w, "moved")', added)
        self.assertIn('coop_state_write(w, on ? "full screen" : "windowed")', added)
        self.assertIn('MoveFileExW(tmp, path, MOVEFILE_REPLACE_EXISTING)', added)
        self.assertIn('if (coop_state_read(&own))', added)
        # (the close write is the game window's own WM_CLOSE: the hunk that adds it follows restart_waiting_for_enter = 0,
        # which only wndproc has; pop_wndproc's WM_CLOSE is another window's)
        close = display[display.index('coop_state_write(w, "closed")') - 400:display.index('coop_state_write(w, "closed")')]
        self.assertIn("restart_waiting_for_enter = 0;", close)
        self.assertEqual(added.count('coop_state_write(w, "closed")'), 1)
        self.assertIn("SW(HOS_COOP_WINDOW_STATE,", text)

    def test_linux_display_sdl_writes_on_x11_when_a_change_held_and_at_the_close(self):
        # (patch-v4 0065, design-local-coop-remember-0143 phase 4: the same file from the Linux game; read by local_place.py)
        text = patch_text("0065")
        display = file_part(text, "host/posix/display_sdl.c")
        added = "\n".join(line[1:] for line in display.split("\n") if line.startswith("+") and not line.startswith("+++"))
        self.assertIn('#include "../hos_coop_state.h"', added)
        self.assertIn('getenv("HOS_COOP_WINDOW_STATE")', added)
        self.assertIn('strcmp(driver, "x11")', added)   # (Wayland: no position, nothing written)
        self.assertIn('hos_coop_state_format(text,', added)
        self.assertIn('"area=client\\n"', added)
        self.assertIn('rename(tmp, coop_state_file)', added)
        self.assertIn('fullscreen || hos_sdl_is_fullscreen(window)', added)
        self.assertEqual(added.count("coop_state_tick(0);"), 1)   # (the main loop's once-a-second look)
        self.assertEqual(added.count("coop_state_tick(1);"), 3)   # (the window's close, Restart now, Quit)
        close = display[display.index("case HOS_SDL_EV_CLOSE:"):display.index("case HOS_SDL_EV_CLOSE:") + 200]
        self.assertIn("coop_state_tick(1);", close)
        self.assertIn("SW(HOS_COOP_WINDOW_STATE,", text)
        self.assertIn("Linux: 0065", text)

    @unittest.skipUnless(compiler(), "no C compiler")
    def test_the_file_text_round_trips_and_a_bad_one_is_no_state(self):
        with tempfile.TemporaryDirectory() as d:
            for number, name in (("0032", "hos_coop_rect.h"), ("0049", "hos_coop_state.h")):
                with open(os.path.join(d, name), "w", encoding="utf-8") as f:
                    f.write(added_file(patch_text(number), "host/" + name))
            with open(os.path.join(d, "t.c"), "w", encoding="utf-8") as f:
                f.write(HARNESS)
            exe = os.path.join(d, "t.exe" if os.name == "nt" else "t")
            flags = ["-std=c11", "-Wall", "-Werror"]
            if os.name == "nt":
                flags += ["-D_CRT_SECURE_NO_WARNINGS"]
            subprocess.run([compiler()] + flags + ["-I", d, "-o", exe, os.path.join(d, "t.c")], check=True)
            out = subprocess.run([exe], capture_output=True, text=True)
            self.assertEqual(out.returncode, 0, out.stdout + out.stderr)


if __name__ == "__main__":
    unittest.main()
