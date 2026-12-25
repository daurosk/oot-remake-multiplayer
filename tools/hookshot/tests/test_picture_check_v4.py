"""Tests for hookshot/patches-v4 0103 (fix-rx580-menus-0152): the log says whether an AMD GCN card's Windows driver turns the
menus' pictures (ASTC) into BC3 right.

The patch's own header (gpu/vk/coop_picture_check.h: the known input, the judge and the log's line) is compiled and run on
outputs made here: right ones, zeros (what see-through menus would be), nothing written, and one wrong block. Checked on the
patch's text: it runs on that driver and those cards only, once, and adds no submission, wait, lock or switch.

    python tools/hookshot/tests/test_picture_check_v4.py
"""
import os
import re
import shutil
import subprocess
import tempfile
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0103-coop-v4-picture-check.patch")
HEADER = "gpu/vk/coop_picture_check.h"
CXX = os.environ.get("CXX") or shutil.which("g++") or shutil.which("clang++")

MAIN = r"""
#include "coop_picture_check.h"
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>
using namespace coop_picture_check;

// The shader's encoder (bc3_encode.glsl) for the two inputs: gray texels, whose colours lie on one line
static uint32_t q565(uint32_t r, uint32_t g, uint32_t b) {
    return (r * 31 + 127) / 255 << 11 | (g * 63 + 127) / 255 << 5 | (b * 31 + 127) / 255;
}
static void encode(const uint32_t* px, uint32_t* out) {
    uint32_t lo = 255, hi = 0, top = px[0], bottom = px[0];
    for (int i = 0; i < 16; i++) {
        lo = std::min(lo, px[i] >> 24), hi = std::max(hi, px[i] >> 24);
        if ((px[i] & 255) > (top & 255)) top = px[i];
        if ((px[i] & 255) < (bottom & 255)) bottom = px[i];
    }
    uint64_t a = hi | lo << 8;
    uint32_t c0 = q565(top & 255, top >> 8 & 255, top >> 16 & 255), c1 = q565(bottom & 255, bottom >> 8 & 255, bottom >> 16 & 255), idx = 0;
    const int span = (int)(top & 255) - (int)(bottom & 255);
    for (int i = 0; i < 16; i++) {
        if (hi != lo) {
            const uint32_t s = ((hi - (px[i] >> 24)) * 7 + (hi - lo) / 2) / (hi - lo);
            a |= (uint64_t)(s == 0 ? 0 : s == 7 ? 1 : s + 1) << (16 + 3 * i);
        }
        if (span) {
            const int j = (((int)(top & 255) - (int)(px[i] & 255)) * 3 + span / 2) / span;
            idx |= (uint32_t)(j == 0 ? 0 : j == 3 ? 1 : j + 1) << (2 * i);
        }
    }
    out[0] = (uint32_t)a, out[1] = (uint32_t)(a >> 32), out[2] = c0 | c1 << 16, out[3] = idx;
}
static void run_right(std::vector<uint32_t>& w) {
    for (uint32_t i = 0; i < kSide * kSide; i++) w[kDecodedAt / 4 + i] = kFlatTexel;
    for (uint32_t b = 0; b < kBlocks; b++) {
        uint32_t flat[16], ramp[16];
        for (uint32_t i = 0; i < 16; i++) {
            const uint32_t x = b % 8 * 4 + i % 4, y = b / 8 * 4 + i / 4;
            flat[i] = w[kDecodedAt / 4 + y * kSide + x], ramp[i] = w[kRampAt / 4 + y * kSide + x];
        }
        encode(flat, &w[kFlatBlocksAt / 4 + b * 4]), encode(ramp, &w[kRampBlocksAt / 4 + b * 4]);
    }
}
int main(int, char** argv) {
    std::vector<uint32_t> w(kBytes / 4);
    fill(w.data());
    const std::string mode = argv[1];
    if (mode != "nothing") run_right(w);
    if (mode == "zeros") std::memset(&w[kFlatBlocksAt / 4], 0, kBytes - kFlatBlocksAt);
    if (mode == "one block") std::memset(&w[kRampBlocksAt / 4 + 27 * 4], 0, 16);
    if (mode == "decoder") std::memset(&w[kDecodedAt / 4], 0, kSide * kSide * 4);
    char text[400];
    line(w.data(), text, sizeof text);
    // (the zeros' texel: see-through, what the player would see)
    const uint32_t none[4] = {};
    std::printf("%s\nzero block alpha %u\n", text, bc3_texel(none, 5) >> 24);
}
"""


def added(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    part = part if end < 0 else part[:end + 1]
    return "\n".join(l[1:] for l in part.split("\n") if l.startswith("+") and not l.startswith("+++")) + "\n"


class PictureCheck(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            text = f.read()
        cls.diff = text[text.index("diff --git"):]
        cls.code = added(cls.diff, "gpu/vk/vk_texture.cpp")

    def test_lines(self):
        if not CXX:
            self.skipTest("no C++ compiler")
        with tempfile.TemporaryDirectory() as d:
            with open(os.path.join(d, os.path.basename(HEADER)), "w", encoding="utf-8", newline="\n") as f:
                f.write(added(self.diff, HEADER))
            with open(os.path.join(d, "t.cpp"), "w", encoding="utf-8", newline="\n") as f:
                f.write(MAIN)
            exe = os.path.join(d, "t.exe")
            subprocess.run([CXX, "-std=c++20", "-Wall", "-Wextra", "-Werror", *(["-static"] if os.name == "nt" else []), "-o", exe,
                            os.path.join(d, "t.cpp")], check=True,
                           env=dict(os.environ, PATH=os.path.dirname(CXX) + os.pathsep + os.environ.get("PATH", "")))

            def said(mode):
                return subprocess.run([exe, mode], check=True, capture_output=True, text=True).stdout

            self.assertIn("turns ASTC into BC3 right", said("right"))
            zeros = said("zeros")
            self.assertIn("WRONG", zeros)
            self.assertIn("decoder 1024, encoder 0 (one colour)", zeros)
            self.assertIn("zero block alpha 0", zeros)
            nothing = said("nothing")
            self.assertIn("decoder 0", nothing)
            self.assertIn("first words a5a5a5a5 | a5a5a5a5", nothing)
            self.assertIn("encoder 1024 (one colour) and 1008 (a ramp)", said("one block"))
            self.assertIn("decoder 0, encoder 1024", said("decoder"))

    def test_only_there_and_once(self):
        body = self.code[self.code.index("void picture_check_record"):self.code.index("void picture_check_read")]
        first = body.split("\n")[2]
        self.assertIn("!dev.policy.bc_array_no_cube", first)
        self.assertIn("return;", first)
        self.assertIn("picture_check_asked.exchange(true)", body)
        self.assertIn("!bc3t_texels", first)

    def test_no_wait_no_lock_no_switch(self):
        removed = [l for l in self.diff.split("\n") if l.startswith("-") and not l.startswith("---")]
        self.assertEqual(removed, [])
        for word in ("vkQueue", "vkWait", "lock_guard", "unique_lock", "getenv", "env_on"):
            self.assertNotIn(word, self.code)
        self.assertEqual(len(re.findall(r"^    picture_check_record\(cmd\);", self.code, re.M)), 1)
        self.assertEqual(len(re.findall(r"^    picture_check_read\(\);", self.code, re.M)), 1)


if __name__ == "__main__":
    unittest.main()
