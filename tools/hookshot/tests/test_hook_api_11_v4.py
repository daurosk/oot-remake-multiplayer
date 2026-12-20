"""Tests for hookshot/patches-v4 0073 (build-hook-api-prs-0144, design-longshot-hook-api r15 PR 11): save.set_root.

Checked on the patch's text (the Rust is tested by Longshot's own cargo test the patch adds, which CI does not run:
`cargo test -p api native_saves` on the patched tree): the C refuses any name that could leave the profile's save
folder and any call after the save is mounted, both mounts use the sub-folder, and the module's own folder still wins.

    python tools/hookshot/tests/test_hook_api_11_v4.py
"""
import os
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0073-coop-v4-hook-api-11.patch")


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def added(part):
    return "\n".join(line[1:] for line in part.split("\n") if line.startswith("+") and not line.startswith("+++"))


def after(part):
    return "\n".join(line[1:] for line in part.split("\n")
                     if (line.startswith("+") and not line.startswith("+++")) or line.startswith(" "))


class HookApi11(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()
        cls.c = added(file_part(cls.text, "host/nn_fs.c"))

    def test_base_is_named(self):
        self.assertIn("Base: Longshot v4.2.0 (2843429fd) + patches-v4 0001-0072", self.text)

    def test_only_a_plain_name_before_the_mount(self):
        self.assertIn("int ok = n >= 1 && n <= 32;", self.c)
        self.assertIn("ok = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || "
                      "ch == '_' || ch == '-';", self.c)
        # (Longshot 4.2.0 keeps every mounted save in saves: hos_saves_profile's test alone)
        self.assertIn("const int opened = saves != NULL;", self.c)
        self.assertIn("if (!opened) snprintf(save_sub, sizeof save_sub, \"%s\", sub);", self.c)

    def test_both_mounts_use_it_and_the_modules_folder_wins(self):
        self.assertIn('if (is_save && save_sub[0]) snprintf(root, sizeof root, "%s\\\\%s-%s", hos_saves_root(), sub, '
                      'save_sub);', self.c)
        self.assertIn("if (save_sub[0] && !coop_save_dir[0]) {", self.c)
        whole = after(file_part(self.text, "host/nn_fs.c"))
        self.assertLess(whole.index("if (is_save && save_sub[0])"), whole.index("if (is_save && coop_save_dir[0]"),
                        "the module's folder is set after, so it wins")

    def test_sub_folder_gets_the_derived_id(self):
        # (dispatch-0144-13's answer: as on v4.1, a sub-folder's mods' save data follows its name: 0022's id rule, one helper)
        self.assertIn("static int save_sub_folder(const char *committed);", self.c)
        self.assertIn("if (access.owner->coop_mod_uid[0] && save_sub_folder(access.owner->committed)) return "
                      "access.owner->coop_mod_uid;", self.c)
        self.assertIn("coop_mod_uid_fill(s, sub_uid);", self.c)
        self.assertEqual(self.c.count("coop_mod_store_keep(committed, s);"), 1, "its 0.14.x data kept by 0022's move")
        self.assertIn('named = snprintf(coop_uid, sizeof coop_uid, "%s-%s", sub + 5, save_sub) < (int)sizeof coop_uid, '
                      'work_name = coop_uid;', self.c)
        self.assertNotIn("uint64_t a = 14695981039346656037ull", self.c, "0022's helper, not a copy")

    def test_rust_and_api(self):
        files = added(file_part(self.text, "game/crates/host-sys/src/files.rs"))
        self.assertIn("(1..=32).contains(&sub.len()) && sub.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'_' || "
                      "b == b'-')", files)
        api = added(file_part(self.text, "game/crates/api/src/services/native_saves.rs"))
        self.assertIn("self.require(Permission::Storage)?;", api)
        self.assertIn('pub const SAVE_ROOT_CLAIM: &str = "save.root";', api)


if __name__ == "__main__":
    unittest.main()
