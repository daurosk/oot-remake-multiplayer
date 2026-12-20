"""Tests for hookshot/patches-v4 0058 (fix-longshot-menu-input-0143): the Insert menu takes the pads the game would,
whichever window is in front (v3's patch 0039 on Longshot 4; v3's own test is tools/hookshot/menu_pads_behind_test.py).

In local co-op one game is always behind the other and its picked pad plays it. Checked on the patch's text: host/nn_hid.c
read_input gives the pads through one function in front and behind (pads_to_game), behind with the pads not this
game's it zeroes pad_raw_now, keys_behind gives nothing while the menu is open, and menu_input.rs begin() reads the
pads with no front test (its keys keep theirs). pads_to_game itself (added whole by the patch) is compiled with fakes
for the pads (cc, gcc or clang; skipped where there is none): the open menu's pads never reach the game, in front or
behind, and each one waits until let go after the close.

    python tools/hookshot/tests/test_menu_pads_behind_v4.py
"""
import os
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0058-coop-v4-menu-pads-behind.patch")


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def lines(part, sign):
    return [line[1:] for line in part.split("\n") if line.startswith(sign) and not line.startswith(sign * 3)]


def added_function(part, marker):
    """A function the patch adds whole: its + lines from the signature to the closing brace"""
    added = lines(part, "+")
    start = next(i for i, line in enumerate(added) if line.startswith(marker))
    end = next(i for i in range(start, len(added)) if added[i] == "}")
    return "\n".join(added[start:end + 1]) + "\n"


HARNESS = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL:%d %s\n", __LINE__, #x); exit(1); } } while (0)
typedef long LONG;
static volatile LONG pad_raw_now;
static uint64_t pad_after_menu, pad_raw_game;
static int menu_open, sprint_now, used;
static uint64_t pads_down;   /* (by position; here the game's buttons are the same bits) */
static int32_t pads_stick[4];
static int hos_input_held(void) { return menu_open; }
static void pads_read(uint64_t *b, int32_t s[4], int *deck) {
    (void)deck;
    *b |= pads_down, pad_raw_game = pads_down, pad_raw_now = (LONG)pads_down;
    memcpy(s, pads_stick, sizeof pads_stick);
}
static uint64_t bound_pad_buttons(uint64_t raw) { return raw; }
static void pads_stick_in(int32_t stick[4], const int32_t ps[4]) { for (int i = 0; i < 4; i++) if (ps[i]) stick[i] = ps[i]; }
static int pad_sprint_down(void) { return 0; }
static void player_used(void) { used++; }
enum { PAD_PLAYER_NONE, PAD_PLAYER_PADS, PAD_PLAYER_GIVEN };   /* (4.2.0 host/nn_hid.c: the mods' chords' source) */
static uint64_t raw_player;
static void pad_raw_player_set(uint64_t v, int kind) { raw_player = kind == PAD_PLAYER_PADS ? v : 0; }
@@FN@@
static uint64_t game(int front, int32_t s[4]) {
    uint64_t b = 0;
    memset(s, 0, 4 * sizeof *s);
    raw_player = 0xdead;
    pads_to_game(&b, s, NULL, front);
    CHECK(raw_player == (uint32_t)pad_raw_now);   /* (the pads are the chords' source, front and behind) */
    return b;
}
int main(void) {
    int32_t s[4];
    for (int front = 1; front >= 0; front--) {
        pads_down = 2; CHECK(game(front, s) == 2);
        pads_down = 0; CHECK(game(front, s) == 0);
        /* the menu open: its pads (hos_pad_raw), never the game's, sticks too */
        menu_open = 1; pads_down = 2; pads_stick[0] = 30000;
        CHECK(game(front, s) == 0 && s[0] == 0 && pad_raw_now == 2);
        /* closed by that press: it waits until let go, the stick counts at once */
        menu_open = 0; CHECK(game(front, s) == 0 && s[0] == 30000);
        pads_down = 2 | 8; CHECK(game(front, s) == 8);
        pads_down = 0; pads_stick[0] = 0; CHECK(game(front, s) == 0);
        pads_down = 2; CHECK(game(front, s) == 2);
        pads_down = 0; CHECK(game(front, s) == 0);
    }
    used = 0; pads_stick[0] = 30000;
    game(0, s); CHECK(used == 0);   /* (behind: not the player's input at this window, as before) */
    game(1, s); CHECK(used == 1);
    puts("PASS");
    return 0;
}
"""


class MenuPadsBehindV4(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()
        cls.hid = file_part(cls.text, "host/nn_hid.c")
        cls.menu = file_part(cls.text, "game/crates/api/src/services/menu_input.rs")

    def test_header(self):
        self.assertIn("Base: Longshot v4.2.0 (2843429fd) + patches-v4 0001-0057.", self.text)

    def test_read_input_one_pad_path(self):
        added = "\n".join(lines(self.hid, "+"))
        self.assertIn("down = pads_to_game(buttons, stick, &deck_builtin_input, 1);", added)
        self.assertIn("pads_to_game(buttons, stick, NULL, 0);", added)
        self.assertIn("else InterlockedExchange(&pad_raw_now, 0);", added)
        self.assertIn("if (hos_input_keyboard_mode() == 1 && !hos_input_held()) keys_behind(buttons, stick);", added)
        # (npad_states' read for a recorded frame: the picked pad counts there too, and no stale pads behind)
        self.assertIn("|| hos_input_pad_pick() > 0) {", added)
        removed = "\n".join(lines(self.hid, "-"))
        self.assertIn("*buttons |= pb | pads_touch_buttons();", removed, "the behind branch no longer gives the pads to the game directly")

    def test_menu_reads_the_pads_with_no_front_test(self):
        self.assertIn("        let pads = if i.front { i.pad } else { 0 };", lines(self.menu, "-"))
        self.assertIn("        let pads = i.pad;", lines(self.menu, "+"))
        self.assertNotIn("list_keys", "\n".join(lines(self.menu, "-") + lines(self.menu, "+")), "the keys keep their front test")
        tests = file_part(self.text, "game/crates/api/src/services/menu_input/tests.rs")
        self.assertIn("fn the_pads_work_the_menu_with_the_window_behind()", tests)

    def test_pads_to_game(self):
        cc = next((c for c in ("cc", "gcc", "clang") if shutil.which(c)), None)
        if not cc:
            self.skipTest("no C compiler")
        fn = added_function(self.hid, "static uint64_t pads_to_game(")
        self.assertIn("const int menu = hos_input_held();", fn)
        with tempfile.TemporaryDirectory() as d:
            src, exe = os.path.join(d, "t.c"), os.path.join(d, "t.exe")
            with open(src, "w", encoding="utf-8") as f:
                f.write(HARNESS.replace("@@FN@@", fn))
            subprocess.run([cc, "-std=gnu11", "-Wall", "-o", exe, src], check=True)
            r = subprocess.run([exe], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stderr)


if __name__ == "__main__":
    unittest.main()
