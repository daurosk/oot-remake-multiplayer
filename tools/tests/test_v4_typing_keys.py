"""One "text is being typed" fact (hos_coop_keys_taken = CoopHookshot::KeysTaken) that every key reader asks (menu nits L4).

The fact: the chat box, the cheats panel, the - menu's page field, co-op's menu's fields (title and tree pages), the
Mods tab's and the Lobby's Say something. Its readers: the game's pad keys (patches-v4 0041, nn_hid.c key()), Longshot's
"input taken" (0041, game_host.c hos_input_taken: a folder mod's action key in api/src/services/input.rs, hos_key_down's
readers, the free camera), our folder-mod runtime keys and push to talk.
"""
import os
import re
import unittest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
PATCH = os.path.join(ROOT, "hookshot", "patches-v4", "0041-coop-v4-typing-keys.patch")
SRC = os.path.join(ROOT, "hookshot", "src")


def read(*parts):
    with open(os.path.join(*parts), encoding="utf-8") as f:
        return f.read()


def file_hunks(text, path):
    """The lines of one file's diff in the patch."""
    m = re.search(r"^diff --git a/%s b/%s\n(.*?)(?=^diff --git |\Z)" % (re.escape(path), re.escape(path)), text, re.S | re.M)
    return m.group(1).splitlines() if m else None


def function(text, head):
    """A C/C++ function's body from its head line to its first closing brace at column 0."""
    i = text.index(head)
    return text[i:text.index("\n}\n", i)]


class HostReadersRefuse(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.text = read(PATCH)

    def test_input_taken_asks_the_fact(self):
        hunk = file_hunks(self.text, "host/game_host.c")
        self.assertIsNotNone(hunk, "0041 no longer patches host/game_host.c")
        added = [l for l in hunk if l.startswith("+")]
        self.assertIn("+int hos_coop_keys_taken(void);   /* (oot-remake-multiplayer, coop_bridge.c) */", added)
        self.assertTrue(any("if (hos_input_held() || hos_coop_keys_taken()) return 1;" in l for l in added),
                        "hos_input_taken does not say taken while co-op types")
        # (its first line, before the Linux bridge's "no window, a bridge key held: the game's" answer)
        head = hunk.index(" int hos_input_taken(void) {")
        self.assertEqual([l for l in hunk[head + 1:] if not l.startswith("-")][0],
                         "+    if (hos_input_held() || hos_coop_keys_taken()) return 1;")

    def test_game_keys_refuse(self):
        hunk = file_hunks(self.text, "host/nn_hid.c")
        self.assertTrue(any(l.startswith("+") and "!hos_coop_keys_taken()" in l for l in hunk))

    def test_bridge_answers_from_the_module(self):
        hunk = "\n".join(file_hunks(self.text, "host/coop_bridge.c"))
        self.assertIn('coop_sym(coop_module, "hos_coop_keys_taken")', hunk)
        self.assertIn("+int hos_coop_keys_taken(void) {", hunk)


class ModuleReadersRefuse(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.hook = read(SRC, "coop_hookshot.cpp")

    def test_export_is_keys_taken(self):
        body = function(self.hook, "COOP_HOOKSHOT_EXPORT int hos_coop_keys_taken(void) {")
        self.assertIn("CoopHookshot::KeysTaken()", body)

    def test_fact_covers_every_field(self):
        body = function(self.hook, "bool KeysTaken() {")
        for who in ("CoopPauseTab::KeysTaken()", "CoopPause::KeysTaken()", "g_box.KeysTaken(", "g_cheats.KeysTaken("):
            self.assertIn(who, body)
        pause = function(read(SRC, "coop_pause.cpp"), "bool KeysTaken() {")
        for who in ("CoopModsTab::KeysTaken()", "CoopLobbyTab::KeysTaken()", "g_menu.typing()"):
            self.assertIn(who, pause)

    def test_folder_mod_keys_refuse(self):
        body = function(self.hook, "static int KeyPress(uint32_t vk, bool repeat) {")
        self.assertIn("!CoopHookshot::KeysTaken() && CoopModsRuntime::Key(vk, repeat)", body)
        self.assertLess(body.index("CoopHookshot::TypeKey(vk, repeat)"), body.index("CoopModsRuntime::Key"))

    def test_push_to_talk_refuses(self):
        voice = read(SRC, "coop_voice_hookshot.cpp")
        body = voice[voice.index("bool KeyDown(std::uint32_t vk) {"):]
        self.assertIn("CoopHookshot::KeysTaken()", body[:body.index("\n}\n")])


if __name__ == "__main__":
    unittest.main()
