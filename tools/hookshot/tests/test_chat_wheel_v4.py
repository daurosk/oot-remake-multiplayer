"""Tests for hookshot/patches-v4 0063 (fix-chat-scroll-0144): the window offers the mouse wheel to the module's open chat box.

Checked on the patch's text: host/coop_bridge.c looks the optional export hos_coop_mouse up and calls it inside
enter()/leave(); host/display.c WM_MOUSEWHEEL and host/posix/display_sdl.c offer it only while hos_coop_keys_taken() and
Longshot's UI does not own the point, one event per whole notch; the module's Mouse() gives the wheel to the open box
before the cheats panel.

    python tools/hookshot/tests/test_chat_wheel_v4.py
"""
import os
import re
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0063-coop-v4-chat-wheel.patch")
SRC = os.path.join(REPO, "hookshot", "src")


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def file_part(text, path):
    m = re.search(r"^diff --git a/%s b/%s\n(.*?)(?=^diff --git |\Z)" % (re.escape(path), re.escape(path)), text, re.S | re.M)
    return m.group(1) if m else None


def added(part):
    return "\n".join(line[1:] for line in part.split("\n") if line.startswith("+") and not line.startswith("+++"))


class ChatWheelPatch(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.text = read(PATCH)

    def test_only_additions(self):
        removed = [l for l in self.text.split("\n") if l.startswith("-") and not l.startswith("---")]
        self.assertEqual(removed, [], "0063 changes none of Longshot's lines, it only adds")

    def test_bridge_looks_up_and_guards(self):
        part = added(file_part(self.text, "host/coop_bridge.c"))
        self.assertIn('coop_sym(coop_module, "hos_coop_mouse")', part)
        body = part[part.index("int hos_coop_mouse(float fx, float fy, int event) {"):]
        self.assertIn("if (!enter()) return 0;", body)
        self.assertIn("leave();", body)

    def test_windows_wheel_offered_only_while_typing_and_not_the_ui(self):
        part = added(file_part(self.text, "host/display.c"))
        self.assertIn("if (!ui && known && hos_coop_keys_taken()", part)
        self.assertIn("WHEEL_DELTA", part)
        self.assertIn("if (taken) return 0;", part)
        # (v4.3.0, #4199: a notch in play is a key of the mods' actions; not while the chat box is typed in)
        self.assertRegex(file_part(self.text, "host/display.c"),
                         r"\n\+ +if \(!hos_coop_keys_taken\(\)\)[^\n]*\n +hos_vk_note_wheel\(")

    def test_linux_wheel_offered_only_when_the_ui_does_not_own_it(self):
        part = file_part(self.text, "host/posix/display_sdl.c")
        lines = part.split("\n")
        i = next(k for k, l in enumerate(lines) if "else if (coop_wheel(" in l)
        self.assertIn("if (ui_owns(", lines[i - 2])
        # (v4.3.0, #4199: the mods' key only for a turn the box did not take)
        self.assertIn("else if (!game_menu_open)", lines[i + 1])
        self.assertIn("!hos_coop_keys_taken()", added(part))

    def test_wheel_event_numbers_match_the_api(self):
        api = read(os.path.join(SRC, "hos_coop_api.h"))
        self.assertIn("HOS_COOP_MOUSE_WHEEL_UP = 2, HOS_COOP_MOUSE_WHEEL_DOWN = 3", api)
        for path in ("host/display.c", "host/posix/display_sdl.c"):
            part = added(file_part(self.text, path))
            self.assertIn("2 /* HOS_COOP_MOUSE_WHEEL_UP */", part)
            self.assertIn("3 /* HOS_COOP_MOUSE_WHEEL_DOWN */", part)

    def test_module_gives_the_wheel_to_the_box_before_the_cheats(self):
        src = read(os.path.join(SRC, "coop_hookshot.cpp"))
        body = src[src.index("bool Mouse(float fx, float fy, int event) {"):]
        body = body[:body.index("\n}\n")]
        self.assertLess(body.index("g_box.Wheel("), body.index("if (!g_cheats.open())"))
        self.assertIn("g_chat_log_mode.load()", body)


if __name__ == "__main__":
    unittest.main()
