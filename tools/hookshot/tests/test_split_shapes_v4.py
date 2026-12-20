"""Tests for hookshot/patches-v4 0029 (design-longshot4-p4 G3, from v3 0047): a local co-op window's own shape on Longshot v4.

On Longshot v4.2.0 (#4031) the picture's sizes are game/crates/wide-size's whole-number shapes and HOS_ASPECT is read by
Ratio::parse (W:H, W/H or a number; the kit sends the window's W:H). The patch keeps a split screen window's shapes
there (Ratio::clamp_split, picture_split, within_shapes from 1:2) with its own Rust tests in wide-size's tests.rs, run
in the squadala-builder job; this test checks they are in the patch, and compiles the one C helper the patch still adds
to host/hos_wide_size.h, hos_output_size_valid_split (a split screen game's run output_res: 1:2 to 5:4, at least
320 x 360, at most 7680 x 2160's pixels; the shapes hos_output_size_valid takes stay taken), with hos_output_size_valid
as Longshot has it (5:4 to 48:9, at least 640 x 360).

    python tools/hookshot/tests/test_split_shapes_v4.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCHES_V4 = os.path.join(REPO, "hookshot", "patches-v4")


def patch_text():
    name = next(n for n in sorted(os.listdir(PATCHES_V4)) if n.startswith("0029-"))
    with open(os.path.join(PATCHES_V4, name), encoding="utf-8") as f:
        return f.read()


def added_lines(text, path):
    """The lines the patch adds to path"""
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    part = part if end < 0 else part[:end]
    return "\n".join(line[1:] for line in part.split("\n") if line.startswith("+") and not line.startswith("+++"))


def sysmods_path(text):
    """the widescreen mod's sysmods.rs, as the patch names it"""
    return re.search(r"diff --git a/(\S*sysmods\.rs) ", text).group(1)


def helpers(text):
    """hos_output_size_valid_split, as the patch adds it"""
    added = added_lines(text, "host/hos_wide_size.h")
    m = re.search(r"static inline int hos_output_size_valid_split\(.*?\n}\n", added, re.S)
    return m.group(0)


# (Longshot's own rule, host/hos_wide_size.h's hos_output_size_valid, as v4.0.0 to v4.2.0 have it)
BASE = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
static inline int hos_output_size_valid(uint32_t w, uint32_t h) {
    return w >= 640 && h >= 360 && (uint64_t)w * h <= 7680ULL * 2160 &&
           (uint64_t)w * 4 >= (uint64_t)h * 5 && (uint64_t)w * 9 <= (uint64_t)h * 48;
}
"""

HARNESS = r"""
#include <stdio.h>
#define CHECK(c) do { if (!(c)) { printf("FAIL %s\n", #c); return 1; } } while (0)
int main(void) {
    CHECK(hos_output_size_valid_split(960, 1080));    /* (a half of 1920x1080) */
    CHECK(hos_output_size_valid_split(640, 1280));    /* (1:2) */
    CHECK(hos_output_size_valid_split(320, 360));
    CHECK(!hos_output_size_valid_split(600, 1280));   /* (narrower than 1:2) */
    CHECK(!hos_output_size_valid_split(312, 360));    /* (under 320 wide) */
    CHECK(hos_output_size_valid_split(2560, 1440) && hos_output_size_valid_split(1800, 1440));   /* (still taken) */
    CHECK(!hos_output_size_valid(960, 1080));         /* (the file's and the menu's rule: 5:4 at the narrowest) */
    printf("split_shapes_v4: ok\n");
    return 0;
}
"""


def compiler():   # (as test_pad_numbers.py's)
    for cc in ("cc", "gcc", "clang"):
        found = shutil.which(cc)
        if found:
            return found
    llvm = r"C:\Program Files\LLVM\bin\clang.exe"
    return llvm if os.path.exists(llvm) else None


class SplitShapesV4(unittest.TestCase):
    def test_patch_has_the_split_rules(self):
        text = patch_text()
        lib = added_lines(text, "game/crates/wide-size/src/lib.rs")
        # (the 1:2 floor: the shape, its clamp, the picture and within_shapes' narrowest bound)
        self.assertIn("pub const SPLIT_NARROWEST: Ratio = Ratio { num: 1, den: 2 };", lib)
        self.assertIn("pub fn clamp_split(self) -> Ratio {", lib)
        self.assertIn("pub fn picture_split(want: Ratio, output: Size, max_px: u64, max_set: bool) -> Option<Size> {", lib)
        self.assertIn("want.shaped_for(true).then(|| wide_picture(output, want.clamp_split(), max_px, max_set))", lib)
        self.assertIn("a split screen window's shape under 3:4 from 1:2", lib)
        self.assertIn("let lo = if r.cmp_frac(3, 4) == Ordering::Less {\n        Ratio::SPLIT_NARROWEST", lib)
        # (not split as before; the split only for a run with HOS_ASPECT, the kit's, and its output_res)
        self.assertIn('host_sys::paths::switch("HOS_ASPECT").is_some()', added_lines(text, sysmods_path(text)))
        self.assertIn('hos_options_run_set("output_res") && getenv("HOS_ASPECT") != NULL', text)
        self.assertNotIn('getenv("HOS_OUTPUT_RES")', text)   # (GONE on v4: LONGSHOT_SET's output_res)
        # (Longshot 4.2.0 parses HOS_ASPECT itself: nothing of ours is left)
        added = "\n".join(l for l in text.split("\n") if l.startswith("+"))
        for gone in ("hos_aspect_parse", "fn wide_clamp_split", "1920x2100"):
            self.assertFalse(gone in added, gone)

    def test_patch_has_the_rust_cases(self):
        """wide-size's tests.rs, as the patch adds it (run by cargo in the squadala-builder job)"""
        tests = added_lines(patch_text(), "game/crates/wide-size/src/tests.rs")
        for case in (
            # (1:2 floor)
            "assert_eq!(Ratio::new(2, 5).clamp_split(), Ratio::SPLIT_NARROWEST",
            "assert_eq!(picture_split(Ratio::new(2, 5), (2560, 1440), WIDE_MAX_PX, false), Some((720, 1440))",
            # (two players: a half of 16:9)
            "assert_eq!(Ratio::new(8, 9).clamp_split(), Ratio::new(8, 9));",
            "assert_eq!(picture_split(Ratio::new(8, 9), (960, 1080), WIDE_MAX_PX, false), Some((960, 1080)));",
            "assert_eq!(wide_size(1080, Ratio::new(8, 9), WIDE_MAX_PX), (960, 1080)",
            # (three and four players)
            "assert_eq!(picture_split(Ratio::new(960, 540), o, WIDE_MAX_PX, false), None",
            "for r in [Ratio::new(944, 481), Ratio::new(960, 460)] {",
            "assert_eq!(picture_split(r, o, WIDE_MAX_PX, false), picture(r, o, WIDE_MAX_PX, false, false)",
            # (clamp)
            "assert_eq!(Ratio::new(6, 1).clamp_split(), Ratio::SURROUND);",
            "assert_eq!(Ratio::NONE.clamp_split(), Ratio::NONE);",
            # (not split: as before)
            "assert_eq!(picture(Ratio::new(8, 9), (2560, 1440), WIDE_MAX_PX, false, false), None",
            # (the kit's HOS_ASPECT, parsed by Longshot)
            'assert_eq!(Ratio::parse("960:1080"), Some(Ratio::new(960, 1080)));',
            'assert_eq!(Ratio::parse("1904:2048"), Some(Ratio::new(1904, 2048)));',
            'assert_eq!(Ratio::parse("8/9"), Some(Ratio::new(8, 9)));',
            'assert_eq!(Ratio::parse("0.8889"), Some(Ratio::new(8889, 10000)));',
            'assert_eq!(Ratio::parse(""), None);',
            'assert_eq!(Ratio::parse("0:9"), None);',
        ):
            self.assertIn(case, tests)

    def test_harness(self):
        cc = compiler()
        if not cc:
            self.skipTest("no C compiler")
        with tempfile.TemporaryDirectory() as tmp:
            src = os.path.join(tmp, "t.c")
            with open(src, "w", encoding="utf-8") as f:
                f.write(BASE + helpers(patch_text()) + HARNESS)
            exe = os.path.join(tmp, "t.exe" if os.name == "nt" else "t")
            r = subprocess.run([cc, "-std=c11", "-Wall", "-Werror", src, "-o", exe, "-lm"] if os.name != "nt"
                               else [cc, "-std=c11", "-Wall", "-Werror", "-D_CRT_SECURE_NO_WARNINGS", src, "-o", exe],
                               capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            r = subprocess.run([exe], capture_output=True, text=True)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("split_shapes_v4: ok", r.stdout)


if __name__ == "__main__":
    unittest.main()
