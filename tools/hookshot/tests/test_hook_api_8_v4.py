"""Tests for hookshot/patches-v4 0070 (build-hook-api-prs-0144, design-longshot-hook-api r15 PR 8): named hooks for
built-in Rust mods over the core's sites, the wraps and the present.

Checked on the patch's text (the Rust itself is tested by Longshot's own cargo tests, which the patch adds and which CI
does not run: `cargo test -p game-sites --features fake named`, `cargo test -p api native_hooks` on the patched tree): every
named hook's site sources are rows our v4 patches add, the listeners run as the engine's handler (the one way onto an
outcome site), ModApi checks the tier a handler on the game's own site needs, and the C tells a wrap's and the present's
named hook only while its byte is set.

    python tools/hookshot/tests/test_hook_api_8_v4.py
"""
import glob
import os
import re
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES = os.path.join(REPO, "hookshot", "patches-v4")
PATCH = os.path.join(PATCHES, "0070-coop-v4-hook-api-8.patch")

HOOKS = ("game.frame", "game.present", "actor.ai_calc", "actor.create_request", "actor.delete_request",
         "actor.life_step", "actor.life_zero", "actor.shoot", "actor.anim_play", "actor.brain_verb",
         "actor.action_verb", "world.time_set", "event.request", "event.pause_actor", "save.load_start", "save.loaded",
         "save.game_over_save", "sound.emit")


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def added(part):
    return "\n".join(line[1:] for line in part.split("\n") if line.startswith("+") and not line.startswith("+++"))


class HookApi8(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()
        cls.named = added(file_part(cls.text, "game/crates/game-sites/src/named.rs"))

    def test_base_is_named(self):
        self.assertIn("Base: Longshot v4.2.0 (2843429fd) + patches-v4 0001-0069", self.text)

    def test_every_hook_is_in_the_table_once(self):
        for name in HOOKS:
            self.assertEqual(self.named.count('name: "%s",' % name), 1, name)
        self.assertIn("pub fn layout_hash() -> u64", self.named)

    def test_every_site_source_is_a_row_our_v4_patches_add(self):
        rows = set()
        for p in sorted(glob.glob(os.path.join(PATCHES, "*.patch"))):
            with open(p, encoding="utf-8", errors="replace") as f:
                rows.update(re.findall(r'^\+name = "(coop\.[^"]+)"', f.read(), re.M))
        sites = set(re.findall(r'Site\("([^"]+)"\)', self.named))
        self.assertEqual(len(sites), 12)
        self.assertEqual(sites - rows, set(), "named hook sources with no site row")
        for wid, row in re.findall(r'(\d+) => "(coop\.wrap\.[^"]+)"', self.named):
            self.assertIn(row, rows, wid)

    def test_listeners_run_as_the_engines_handler(self):
        chain = added(file_part(self.text, "game/crates/game-sites/src/chain.rs"))
        body = chain[chain.index("pub(crate) fn add_engine_handler("):]
        body = body[:body.index("\n}")]
        self.assertNotIn("outcome", body.split("{", 1)[1], "the engine's handler is not refused on an outcome site")
        self.assertIn("chain::add_engine_handler(site, i32::MIN, Handler::Fn(site_hit))", self.named)
        self.assertIn("if r.lists[id.0].is_empty() {\n        turn_on(r, id.0)?;", self.named)
        self.assertIn("if r.lists[i].is_empty() {\n        turn_off(r, i);", self.named)

    def test_mod_api_checks_the_tier(self):
        api = added(file_part(self.text, "game/crates/api/src/services/native_hooks.rs"))
        self.assertIn("if id.hook().form == Form::Observe { Permission::HooksObserve } else { Permission::HooksChange }",
                      api)
        self.assertIn("named::unlisten(handle);", api, "the journal's undo")

    def test_the_c_tells_named_hooks_only_while_their_byte_is_set(self):
        c = added(file_part(self.text, "host/coop_bridge.c"))
        self.assertIn("if (hos_named_present_on) hos_named_present();", c)
        self.assertIn("const int named = id < 64u && hos_named_wrap_on[id];", c)
        self.assertIn("if (named && !skip) skip = hos_named_wrap(id, 0, c) != 0;", c)
        self.assertIn("if (named) (void)hos_named_wrap(id, 1, c);", c)
        self.assertIn("pub static hos_named_wrap_on: [AtomicU8; WRAP_IDS]", self.named)


if __name__ == "__main__":
    unittest.main()
