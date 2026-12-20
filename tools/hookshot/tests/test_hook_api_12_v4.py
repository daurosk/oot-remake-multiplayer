"""Tests for hookshot/patches-v4 0074 (build-hook-api-prs-0144, design-longshot-hook-api r15 PR 12): audio tap, mic,
PCM out for a built-in mod.

Checked on the patch's text (the Rust is tested by Longshot's own cargo test the patch adds, which CI does not run:
`cargo test -p api native_audio` on the patched tree): the tap is fed after every mod's sound and PCM, the
microphone is refused without the player's consent, and the audio thread never waits on a lock.

    python tools/hookshot/tests/test_hook_api_12_v4.py
"""
import os
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0074-coop-v4-hook-api-12.patch")


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def added(part):
    return "\n".join(line[1:] for line in part.split("\n") if line.startswith("+") and not line.startswith("+++"))


class HookApi12(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()
        cls.api = added(file_part(cls.text, "game/crates/api/src/services/native_audio.rs"))

    def test_base_is_named(self):
        self.assertIn("Base: Longshot v4.2.0 (2843429fd) + patches-v4 0001-0073", self.text)

    def test_the_tap_is_after_the_mods_mix(self):
        hosts = added(file_part(self.text, "game/crates/longshot-game/src/hosts.rs"))
        self.assertLess(hosts.index("m.mix(buf, ch);"), hosts.index("api::services::native_audio::frame(buf, ch);"))
        frame = self.api[self.api.index("pub fn frame("):]
        self.assertLess(frame.index("PCM.try_lock()"), frame.index("TAP.try_lock()"), "the PCM is in what the tap sees")

    def test_mic_needs_consent(self):
        mic = self.api[self.api.index("pub fn audio_mic_open("):]
        self.assertLess(mic.index("if !consent_given(self.id.as_str(), MIC_CONSENT) {"), mic.index("mic::start()"))
        read = self.api[self.api.index("pub fn audio_mic_read("):]
        self.assertIn("if !consent_given(self.id.as_str(), MIC_CONSENT) {", read[:300])

    def test_the_audio_thread_never_waits(self):
        frame = self.api[self.api.index("pub fn frame("):self.api.index("// ---- the mod's side ----")]
        self.assertNotIn("lock(&", frame)
        self.assertEqual(frame.count(".try_lock()"), 2)
        self.assertEqual(self.api.count("self.require(Permission::Audio)?;"), 3)


if __name__ == "__main__":
    unittest.main()
