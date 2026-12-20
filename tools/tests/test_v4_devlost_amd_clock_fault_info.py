"""hookshot/patches-v4/0088: with the AMD buffer markers a lost device's report says how long the GPU had finished no marked
work, and the fault info (device_fault_report, 0086's map lines with it) is written after the marker report too
(fix-devlost-amd-760m-0144, rca-devlost-amd-760m-2-0144: a Radeon 760M and a Steam Deck lost their device with 0055's
markers on, and nothing said whether it was a fault or Windows' timeout). Upload chunk sizes are as v4.2.0."""
import os
import re
import unittest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
PATCH = os.path.join(ROOT, "hookshot", "patches-v4", "0088-coop-v4-devlost-amd-clock-fault-info.patch")
README = os.path.join(ROOT, "hookshot", "README.md")


def file_hunks(text, path):
    m = re.search(r"^diff --git a/%s b/%s\n(.*?)(?=^diff --git |\Z)" % (re.escape(path), re.escape(path)), text, re.S | re.M)
    return m.group(1).splitlines() if m else None


def added(lines):
    return [l[1:] for l in lines if l.startswith("+") and not l.startswith("+++")]


def removed(lines):
    return [l[1:] for l in lines if l.startswith("-") and not l.startswith("---")]


def code(lines):
    """Added lines with // comments and string literals taken out."""
    out = []
    for l in added(lines):
        l = re.sub(r'"(?:[^"\\]|\\.)*"', '""', l)
        out.append(l.split("//", 1)[0])
    return "\n".join(out)


class DevlostAmdClockFaultInfo(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()
        cls.draw = file_hunks(cls.text, "gpu/vk/vk_draw.cpp")

    def test_only_these_files_and_base(self):
        self.assertEqual(re.findall(r"^diff --git a/(\S+)", self.text, re.M), ["gpu/vk/vk_draw.cpp"],
                         "the chunk part (vk_texture.cpp, vk_replay.cpp, Longshot's stubs) is dropped")
        head = self.text.split("diff --git", 1)[0]
        self.assertIn("Renderer only: rebuilds the exe, no game site.", head)
        self.assertIn("patches-v4 0001-0087", self.text.split("diff --git", 1)[0])

    def test_fault_info_after_amd_markers(self):
        add = code(self.draw)
        rem = [l.strip() for l in removed(self.draw)]
        self.assertEqual(rem, ['struct FaultLast { ~FaultLast() { if ((!dev.checkpoints && !marker_words) || env_on("RX_VK_FAULT_INFO")) device_fault_report(); } } fault_last;'],
                         "only the FaultLast condition is replaced")
        self.assertIn('struct FaultLast { ~FaultLast() { if (!dev.checkpoints || env_on("")) device_fault_report(); } } fault_last;', add)
        self.assertNotIn("!marker_words) ||", add, "the AMD markers no longer skip the fault report")
        # (it stays the last thing written: the destructor runs after buffer_markers_report and the watch ring)
        ctx = "\n".join(self.draw)
        i = ctx.index("struct FaultLast")
        self.assertIn("     const auto watched = [] {", ctx[i:], "declared before the marker report it follows (a destructor: written last)")
        self.assertIn("rca-devlost-amd-760m-2-0144", "\n".join(added(self.draw)))

    def test_clock_reads_only(self):
        add = code(self.draw)
        for bad in ("mutex", "lock_guard", "vkWait", "vkQueue", "vkDeviceWaitIdle", "device_lost(", "condition_variable"):
            self.assertNotIn(bad, add, bad)
        self.assertIn("Sleep(100);", add)
        self.assertIn("marker_words[2 * ((s - 1) & 0xFFFF) + 1] == s", add, "the done word of a marker, as buffer_markers_report reads it")
        self.assertIn("vkGetSemaphoreCounterValue(dev.device, tl, &v)", add)
        self.assertIn("if (got == VK_ERROR_DEVICE_LOST) {", add)
        # (the CPU's own recording is not a GPU stall: since when submissions waited with none finishing, from the timeline)
        self.assertIn("if (v != seen || v >= vk_timeline_sent()) waiting = 0;", add)
        self.assertIn("marker_waiting_ns.store(waiting, std::memory_order_relaxed);", add)
        self.assertIn("if (!marker_words || started.exchange(true)) return;", add, "only with the AMD buffer markers, once")

    def test_started_and_reported(self):
        add = added(self.draw)
        self.assertTrue(any(l.strip().startswith("marker_clock_start();") for l in add))
        rep = [l for l in add if "marker_clock_line();" in l and "if (marker_words)" in l]
        self.assertEqual(len(rep), 1)
        # (after the 'reading' line the host's records key on, before the memory side)
        m = re.search(r"\+    if \(marker_words\) marker_clock_line\(\);.*\n     memory_lost_report\(\);", self.text)
        self.assertIsNotNone(m)
        self.assertIn("vk: device lost: the GPU had finished no marked work for %lld ms", self.text)
        self.assertIn("and no submission for %lld ms \"\n+         \"with submissions waiting", self.text)

    def test_upstream_cut_blocks_untouched(self):
        # (Longshot's own tests cut these blocks out of the file: the patch leaves their bodies as they are)
        for name in ("void buffer_markers_report() {", "void checkpoint_mark(", "void gpu_hang_watch_start() {"):
            self.assertFalse(any(name in l for l in added(self.draw) + removed(self.draw)), name)

    def test_readme_row(self):
        with open(README, encoding="utf-8") as f:
            self.assertIn("patches-v4/0088-coop-v4-devlost-amd-clock-fault-info.patch", f.read())


if __name__ == "__main__":
    unittest.main()
