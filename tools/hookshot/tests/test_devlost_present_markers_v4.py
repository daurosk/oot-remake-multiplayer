"""Tests for hookshot/patches-v4 0080 (fix-devlost-steamdeck-0144): the device-lost report is written whole and names the
present copy (reports/rca-devlost-steamdeck-0144.md: a Steam Deck's 10 records all stop on the frame's last game draw,
with only the unmarked present copy after it, and log quiet held the 6th+ 'finished before' line).

Checked on the patch's text: the first "vk: device lost:" line turns the log quiet off for the rest of the process
(hos_thread.c), so no report line is held; the new marker kind 'P' takes no kind Longshot or 0060 already uses and is
named by its step as R is; the three markers sit at their sites in the present copy (after its first full_barrier,
before record_overlays, before the PRESENT_SRC_KHR barrier); the 'reached' line says its window; and the patch takes
nothing away but the lines it re-states (no behaviour change).

    python tools/hookshot/tests/test_devlost_present_markers_v4.py
"""
import os
import re
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0080-coop-v4-devlost-present-markers.patch")

# (Longshot 4.1.0's kinds and patches-v4 0060's: vk_draw.cpp checkpoint_kind)
KINDS_TAKEN = set("dcimbwugspenoLTOMXAR") | set("BFfEk")


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def lines(part, sign):
    return [line[1:] for line in part.split("\n") if line.startswith(sign) and not line.startswith(sign * 3)]


def new_side(part):
    """The file's lines after the patch, hunk by hunk (context and added lines)"""
    return "\n".join(line[1:] for line in part.split("\n") if line[:1] in (" ", "+") and not line.startswith("+++"))


class DevLostPresentMarkers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()
        cls.host = file_part(cls.text, "host/hos_thread.c")
        cls.draw = file_part(cls.text, "gpu/vk/vk_draw.cpp")
        cls.replay = file_part(cls.text, "gpu/vk/vk_replay.cpp")
        cls.internal = file_part(cls.text, "gpu/vk/vk_internal.h")

    def test_report_not_quieted(self):
        host = new_side(self.host)
        self.assertIn("static int log_quiet_lost;", host)
        # (set on the device-lost prefix, the line checkpoints_report writes first, before anything is decided about it)
        self.assertRegex(host, r"if \(!strncmp\(buf, HOS_REPORT_DEVICE_LOST_PREFIX, sizeof HOS_REPORT_DEVICE_LOST_PREFIX - 1\)\) \{\n"
                               r"\s+__atomic_store_n\(&log_quiet_lost, 1, __ATOMIC_RELEASE\);\n"
                               r"\s+hos_crash_record_fatal\(NULL, HOS_CRASH_REASON_DEVICE_LOST")
        # (nothing held once it is set: the same early return as HOS_LOG_ALL=1)
        self.assertRegex(host, r"if \(log_quiet_all \|\| level <= HOS_LOG_WARN \|\| __atomic_load_n\(&log_quiet_crashing, __ATOMIC_ACQUIRE\) \|\|\n"
                               r"\s+__atomic_load_n\(&log_quiet_lost, __ATOMIC_ACQUIRE\)\)\n\s+return 0;")

    def test_kind_new_and_named(self):
        added = "\n".join(lines(self.draw, "+"))
        self.assertNotIn("P", KINDS_TAKEN)
        self.assertIn("c == 'P' ? \"present\"", added)
        self.assertIn("(kind == 'R' || kind == 'P') && key < checkpoint_names_n", added)
        self.assertRegex(new_side(self.draw), r"void checkpoint_present_mark\(VkCommandBuffer cmd, const char\* name\) \{\n"
                                              r"    if \(!checkpoints_on\(\)\) return;\n"
                                              r"    checkpoint_mark\(cmd, checkpoint_name_index\(name\), 'P'\);")
        self.assertIn("void checkpoint_present_mark(VkCommandBuffer cmd, const char* name);", "\n".join(lines(self.internal, "+")))

    def test_present_copy_sites(self):
        rp = new_side(self.replay)
        self.assertRegex(rp, r"    full_barrier\(f\.cmd\);   // \(after the game's work for the frame[^\n]*\n(?://[^\n]*\n|    //[^\n]*\n)*"
                             r"    checkpoint_present_mark\(f\.cmd, \"copy\"\);\n"
                             r"    image_barrier\(f\.cmd, dst, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL\);")
        self.assertRegex(rp, r"    checkpoint_present_mark\(f\.cmd, \"overlays\"\);\n    record_overlays\(f\.cmd, index,")
        self.assertRegex(rp, r"    checkpoint_present_mark\(f\.cmd, \"copy end\"\);\n"
                             r"    image_barrier\(f\.cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR\);")
        self.assertEqual(len(re.findall(r"checkpoint_present_mark\(", "\n".join(lines(self.replay, "+")))), 3)

    def test_reached_window_wording(self):
        added = "\n".join(lines(self.draw, "+"))
        self.assertIn("window = n - first + 1;", added)
        self.assertIn('"vk: device lost: %u markers set, %u of the last %u reached; the last whose earlier work all finished: %u"', added)
        self.assertIn("n ? window : 0, last_done);", added)

    def test_no_behaviour_change(self):
        removed = sorted(l.strip() for part in (self.host, self.draw, self.replay, self.internal) for l in lines(part, "-"))
        self.assertEqual(removed, sorted([
            "if (!strncmp(buf, HOS_REPORT_DEVICE_LOST_PREFIX, sizeof HOS_REPORT_DEVICE_LOST_PREFIX - 1))",
            "else if (!strncmp(buf, HOS_REPORT_FATAL_PREFIX, sizeof HOS_REPORT_FATAL_PREFIX - 1))",
            "if (log_quiet_all || level <= HOS_LOG_WARN || __atomic_load_n(&log_quiet_crashing, __ATOMIC_ACQUIRE)) return 0;",
            "const uint32_t n = checkpoint_n.load(), first = n > 0xFFFF ? n - 0xFFFF : 1;",
            'logf("vk: device lost: %u markers set, %u reached; the last whose earlier work all finished: %u", n, reached, last_done);',
            "const char* name = kind == 'R' && key < checkpoint_names_n.load(std::memory_order_acquire)",
        ]))
        self.assertIn("} else if (!strncmp(buf, HOS_REPORT_FATAL_PREFIX, sizeof HOS_REPORT_FATAL_PREFIX - 1))", "\n".join(lines(self.host, "+")))
        added = "\n".join(lines(self.host, "+") + lines(self.draw, "+") + lines(self.replay, "+"))
        for word in ("vkWaitSemaphores", "vkQueueWaitIdle", "lock_guard", "getenv", "env_on", "sleep", "vkCmdPipelineBarrier"):
            self.assertNotIn(word, added)


if __name__ == "__main__":
    unittest.main()
