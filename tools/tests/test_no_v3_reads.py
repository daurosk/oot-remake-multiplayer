#!/usr/bin/env python3
"""The repo's readers of the Longshot 3 series (design-v3-to-v4-test-move-0145; P1-A writes it in report mode, P3 makes
the allow-list empty). Every tracked file naming one of the six v3 names is listed and compared with ALLOWED below, the
files that read them on the day the guard was written: a file not on it fails (a new v3 reader); a file on it that no
longer names any (moved to hookshot/PIN-v4 + hookshot/patches-v4) is only printed: the list only shrinks, so take it out.
    python tools/tests/test_no_v3_reads.py -v
The six names: hookshot/PIN (not PIN-v4), hookshot/patches (not patches-v4), apply_patch.py, host_compile_check (not
host_compile_check_v4), game-core-files.txt, hookshot/fetch.ps1; either separator.
"""
import re
import subprocess
import sys
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
SELF = "tools/tests/test_no_v3_reads.py"
V3 = re.compile(r"hookshot[/\\]+PIN(?!-v4)|hookshot[/\\]+patches(?!-v4)|apply_patch\.py|host_compile_check(?!_v4)"
                r"|game-core-files\.txt|hookshot[/\\]+fetch\.ps1")

ALLOWED = {
    ".github/workflows/build.yml",
    ".github/workflows/msvc-hook.yml",
    "AGENTS.md",
    "THIRD_PARTY_NOTICES.md",
    "docs/hookshot.md",
    "docs/local-coop.md",
    "docs/longshot4.md",
    "docs/objects.md",
    "docs/pause-world.md",
    "docs/playtest.md",
    "docs/setup.md",
    "docs/testing.md",
    "hookshot/README.md",
    "hookshot/dropin/build.ps1",
    "hookshot/dropin/dropin.c",
    "hookshot/dropin/proof-run.ps1",
    "hookshot/fetch.ps1",
    "hookshot/patches-v4/0002-coop-v4-frame-sites.patch",
    "hookshot/patches/0001-coop-bridge.patch",
    "hookshot/patches/0100-coop-late-value-free.patch",
    "hookshot/patches/0101-coop-far-skip.patch",
    "hookshot/src/coop_draw.h",
    "hookshot/src/hos_coop_api.h",
    "lichii/hook/coop_horse_guard.h",
    "tests/hookshot/module_test.cpp",
    "tools/autotest/ingame/pair.py",
    "tools/autotest/ingame/test_dropin_longshot.py",
    "tools/autotest/proven.py",
    "tools/autotest/tests/test_ingame_dropin_pin.py",
    "tools/check_content.py",
    "tools/ci_scope.py",
    "tools/dev/patch-owner.ps1",
    "tools/dev/pytools.json",
    "tools/hookshot/coop_save_remount_test.py",
    "tools/hookshot/host_compile_check.ps1",
    "tools/hookshot/host_compile_check.py",
    "tools/hookshot/host_compile_check.sh",
    "tools/hookshot/hs.py",
    "tools/hookshot/sdl_audio_once_test.py",
    "tools/hookshot/tests/test_charsel_screens_free.py",
    "tools/hookshot/tests/test_cmdbuf_slot_guard.py",
    "tools/hookshot/tests/test_copy_guide.py",
    "tools/hookshot/tests/test_copy_prompt.py",
    "tools/hookshot/tests/test_create_oom_guard.py",
    "tools/hookshot/tests/test_devlost_late_value_v4.py",
    "tools/hookshot/tests/test_exefs_patches.py",
    "tools/hookshot/tests/test_far_skip.py",
    "tools/hookshot/tests/test_gauge_intake.py",
    "tools/hookshot/tests/test_heap_null_guard.py",
    "tools/hookshot/tests/test_lift_prompt.py",
    "tools/hookshot/tests/test_load_scene_no_map.py",
    "tools/hookshot/tests/test_loading_fade_keep.py",
    "tools/hookshot/tests/test_log_quiet.py",
    "tools/hookshot/tests/test_native_guard.py",
    "tools/hookshot/tests/test_pad_numbers.py",
    "tools/hookshot/tests/test_player_pos.py",
    "tools/hookshot/tests/test_player_slot.py",
    "tools/hookshot/tests/test_player_status.py",
    "tools/hookshot/tests/test_puppet_bow_guard.py",
    "tools/hookshot/tests/test_save_picture_guard.py",
    "tools/hookshot/tests/test_stance_answer.py",
    "tools/release/kit/hookshot/TOOLS.txt",
    "tools/release/kit/linux-longshot/scripts/build.sh",
    "tools/release/kit/linux-longshot/scripts/lib.sh",
    "tools/release/kit/scripts/apply_patch.py",
    "tools/release/kit/scripts/game-core-files.txt",
    "tools/release/kit/scripts/kit-paths.ps1",
    "tools/release/kit/scripts/puppet-pack.ps1",
    "tools/release/kit/scripts/update.ps1",
    "tools/release/make_kit_linux.sh",
    "tools/release/mirror_longshot.ps1",
    "tools/release/rebuild_plan.py",
    "tools/release/tests/fixtures/linux-longshot-v0.11.2/scripts/lib.sh",
    "tools/release/tests/fixtures/linux-longshot-v0.13.7/scripts/lib.sh",
    "tools/release/tests/fixtures/update-v0.11.2-select.ps1",
    "tools/release/tests/fixtures/update-v0.13.7-select.ps1",
    "tools/release/tests/kit_clean_layout_test.ps1",
    "tools/release/tests/kit_v4_paths_test.ps1",
    "tools/release/tests/launch_test.ps1",
    "tools/release/tests/linux_longshot_kit_test.sh",
    "tools/release/tests/longshot_install_test.ps1",
    "tools/release/tests/old_kit_update_test.ps1",
    "tools/release/tests/test_apply_patch.py",
    "tools/release/tests/test_rebuild_plan.py",
    "tools/release/tests/update_delta_test.ps1",
    "tools/release/tests/update_layout_test.ps1",
    "tools/release/tests/update_test.ps1",
    "tools/tests/test_check_content.py",
    "tools/tests/test_ci_scope.py",
    "tools/tests/test_log_families.py",
}
# The v3 names in the ALLOWED files on the day the guard was written (counted, not files): only goes down.
MAX_NAMES = 248


def readers(repo=REPO, counts=None):
    """{path: first matching name} of every tracked file naming a v3 name; counts (a dict) gets {path: number of v3 names}"""
    files = subprocess.run(["git", "-C", str(repo), "ls-files", "-z"], capture_output=True, check=True).stdout
    out = {}
    for rel in files.decode("utf-8").split("\0"):
        if not rel or rel == SELF:
            continue
        try:
            text = (repo / rel).read_bytes().decode("utf-8")
        except (OSError, UnicodeDecodeError):
            continue
        m = V3.search(text)
        if m:
            out[rel] = m.group(0)
            if counts is not None:
                counts[rel] = len(V3.findall(text))
    return out


class NoNewV3Readers(unittest.TestCase):
    def test_no_new_reader(self):
        counts = {}
        found = readers(counts=counts)
        new = sorted(set(found) - ALLOWED)
        gone = sorted(ALLOWED - set(found))
        if gone:
            print("\ntest_no_v3_reads: no longer a v3 reader (take it out of ALLOWED): " + ", ".join(gone))
        print("\ntest_no_v3_reads: %d v3 readers (allow-list %d files)" % (len(found), len(ALLOWED)))
        self.assertEqual(new, [], "new readers of the Longshot 3 series (read hookshot/PIN-v4 + hookshot/patches-v4 "
                                  "instead): " + ", ".join("%s (%s)" % (f, found[f]) for f in new))
        # The design counts v3 reads: a new one inside a file already on ALLOWED (a build.yml step, a tool) fails too.
        # When a phase takes v3 reads out, lower MAX_NAMES to the printed number (it only goes down).
        total = sum(n for f, n in counts.items() if f in ALLOWED)
        print("test_no_v3_reads: %d v3 names in allowed files (at most %d)" % (total, MAX_NAMES))
        self.assertLessEqual(total, MAX_NAMES, "more v3 names in the allowed files than MAX_NAMES: a new read of the "
                                               "Longshot 3 series (read hookshot/PIN-v4 + hookshot/patches-v4 instead)")

    def test_the_names(self):
        for hit in ("hookshot/PIN", "hookshot\\PIN", "hookshot/patches/0039-x.patch", "scripts/apply_patch.py",
                    "tools/hookshot/host_compile_check.ps1", "game-core-files.txt", "hookshot/fetch.ps1"):
            self.assertTrue(V3.search(hit), hit)
        for miss in ("hookshot/PIN-v4", "hookshot/patches-v4/0009-coop-v4-guards.patch", "host_compile_check_v4.py",
                     "tools/hookshot/hs.py"):
            self.assertFalse(V3.search(miss), miss)

    def test_a_made_up_new_reader_fails(self):
        import tempfile
        with tempfile.TemporaryDirectory() as t:
            t = Path(t)
            subprocess.run(["git", "init", "-q", str(t)], check=True)
            (t / "new_reader.py").write_text("open('hookshot/patches/0001-x.patch')\n", encoding="utf-8")
            (t / "fine.py").write_text("open('hookshot/patches-v4/0001-x.patch')\n", encoding="utf-8")
            subprocess.run(["git", "-C", str(t), "add", "."], check=True)
            self.assertEqual(sorted(set(readers(t)) - ALLOWED), ["new_reader.py"])


if __name__ == "__main__":
    unittest.main()
