"""hookshot/patches-v4/0052: the movie upscale prewarm (and FSR 4's preparation) submit under dev.present_mu, on a fence of their own.

On Longshot 4.2.0 (#3355) the prewarm's lock is upstream's: the patch keeps the own fence, the 5 s wait outside the lock,
the step-named 'prewarmed: no (...)' line and the named device_lost (the lock is moved into a block, never taken twice)."""
import os
import re
import unittest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..")
PATCH = os.path.join(ROOT, "hookshot", "patches-v4", "0052-coop-v4-prewarm-queue-lock.patch")


def file_hunks(text, path):
    """The +/- and context lines of one file's diff in the patch."""
    m = re.search(r"^diff --git a/%s b/%s\n(.*?)(?=^diff --git |\Z)" % (re.escape(path), re.escape(path)), text, re.S | re.M)
    return m.group(1).splitlines() if m else None


def added(lines):
    return [l[1:] for l in lines if l.startswith("+") and not l.startswith("+++")]


def removed(lines):
    return [l[1:] for l in lines if l.startswith("-") and not l.startswith("---")]


def index_of(lines, needle):
    for i, l in enumerate(lines):
        if needle in l:
            return i
    raise AssertionError("not found: " + needle)


class PrewarmQueueLock(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()
        cls.draw = file_hunks(cls.text, "gpu/vk/vk_draw.cpp")
        cls.fsr4 = file_hunks(cls.text, "gpu/vk/vk_fsr4.cpp")

    def test_only_two_files(self):
        self.assertEqual(sorted(re.findall(r"^diff --git a/(\S+) ", self.text, re.M)), ["gpu/vk/vk_draw.cpp", "gpu/vk/vk_fsr4.cpp"])

    def test_prewarm_wait_idle_gone(self):
        self.assertIsNotNone(self.draw)
        self.assertTrue(any("vkQueueWaitIdle(dev.queue)" in l for l in removed(self.draw)))
        self.assertFalse(any("vkQueueWaitIdle(" in l for l in added(self.draw)))
        self.assertTrue(any("vkQueueSubmit2(dev.queue, 1, &si, VK_NULL_HANDLE)" in l for l in removed(self.draw)))

    def test_prewarm_submit_inside_lock_wait_outside(self):
        a = added(self.draw)
        lock = index_of(a, "std::lock_guard qk(dev.present_mu);")
        flush = index_of(a, "queue_flush_locked();")
        submit = index_of(a, "sent = vkQueueSubmit2(dev.queue, 1, &si, fence);")
        close = next(i for i in range(submit, len(a)) if a[i].strip() == "}")
        wait = index_of(a, "vkWaitForFences(dev.device, 1, &fence, VK_TRUE, 5000000000ull)")
        self.assertTrue(lock < flush < submit < close < wait, (lock, flush, submit, close, wait))

    def test_prewarm_one_lock(self):
        # (4.2.0's own lock_guard is removed where it waited idle under it, and taken once around the submit alone)
        self.assertEqual(sum("std::lock_guard qk(dev.present_mu)" in l for l in added(self.draw)), 1)
        self.assertEqual(sum("std::lock_guard qk(dev.present_mu)" in l for l in removed(self.draw)), 1)

    def test_prewarm_fence_made_and_freed(self):
        a = "\n".join(added(self.draw))
        self.assertIn("vkCreateFence(dev.device, &fci, nullptr, &fence)", a)
        self.assertIn("if (fence) vkDestroyFence(dev.device, fence, nullptr);", a)
        # (a wait that timed out keeps what the GPU may still use: the return comes before any destroy)
        self.assertLess(a.index("if (res == VK_TIMEOUT) return;"), a.index("vkDestroyFence"))

    def test_prewarm_lines(self):
        a = "\n".join(added(self.draw))
        self.assertIn('logf("vk: movie upscale dispatch prewarmed: yes");', a)
        self.assertIn('"vk: movie upscale dispatch prewarmed: no (%s: VkResult %d%s)"', a)
        self.assertIn("if (res == VK_ERROR_DEVICE_LOST)", a)
        self.assertRegex(a, r'device_lost\("[^"]*movie upscale prewarm')
        self.assertTrue(any('logf("vk: movie upscale dispatch prewarmed: %s", ok ? "yes" : "no");' in l for l in removed(self.draw)))

    def test_fsr4_same_shape(self):
        self.assertIsNotNone(self.fsr4)
        self.assertTrue(any("vkQueueWaitIdle(dev.queue)" in l for l in removed(self.fsr4)))
        a = added(self.fsr4)
        self.assertFalse(any("vkQueueWaitIdle(" in l for l in a))
        lock = index_of(a, "std::lock_guard qk(dev.present_mu);")
        flush = index_of(a, "queue_flush_locked();")
        submit = index_of(a, "sent = vkQueueSubmit2(dev.queue, 1, &si, fence);")
        wait = index_of(a, "vkWaitForFences(dev.device, 1, &fence, VK_TRUE, UINT64_MAX)")
        self.assertTrue(lock < flush < submit < wait)
        self.assertGreaterEqual(sum("vkDestroyFence(dev.device, fence, nullptr);" in l for l in a), 2)


if __name__ == "__main__":
    unittest.main()
