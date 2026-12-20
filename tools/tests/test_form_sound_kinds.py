"""Tests for form_sound_kinds.py (design-form-sound phase 2). A sample log, synthetic.

    python tools/tests/test_form_sound_kinds.py
"""
import os
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

import form_sound_kinds as fsk  # noqa: E402

H = """[I] [hos Presentation Thread] coop: form sound: our CoopForm_Wolfos body emitted 'FootStep' (1)
[I] [hos Presentation Thread] coop: form sound: our CoopForm_Wolfos body emitted 'FootStep' (200)
[I] [hos Presentation Thread] coop: form sound: our CoopForm_Wolfos body emitted 'Attack01' (1)
[I] [hos Presentation Thread] coop: form sound: our CoopForm_Dodongo body emitted '' (1)
[I] [hos host] coop: form sound: our Link muted (42 emits answered this form)
"""
P2 = """[I] [hos Presentation Thread] coop: form sound: P1's Enemy_Wolfos copy emitted 'FootStep' (1)
[I] [hos Presentation Thread] coop: form sound: P1's Enemy_Wolfos copy emitted 'Voice_Damage' (1)
unrelated line
"""


class FormSoundKindsTest(unittest.TestCase):
    def sheet(self, d):
        for name, text in (("a/H.txt", H), ("a/P2.txt", P2), ("b/H-copy.txt", H), ("b/none.txt", "nothing\n")):
            os.makedirs(os.path.join(d, os.path.dirname(name)), exist_ok=True)
            with open(os.path.join(d, name), "w", encoding="utf-8") as f:
                f.write(text)
        return fsk.read_logs([d])

    def test_verdicts_and_counts(self):
        with tempfile.TemporaryDirectory() as d:
            s = self.sheet(d)
        self.assertEqual(s.logs, 2)  # the copied H log is read once, the log with no line not at all
        self.assertEqual(s.verdict("Wolfos", "FootStep"), "both")
        self.assertEqual(s.keys[("Wolfos", "FootStep")]["body"], [1, 200])
        self.assertEqual(s.verdict("Wolfos", "Attack01"), "body only")
        self.assertEqual(s.verdict("Wolfos", "Voice_Damage"), "copy only")
        self.assertEqual(s.verdict("Dodongo", "?"), "no copy")
        self.assertEqual(s.muted, [42])

    def test_markdown_and_main(self):
        with tempfile.TemporaryDirectory() as d:
            out = os.path.join(d, "sheet.md")
            self.sheet(os.path.join(d, "logs"))
            self.assertEqual(fsk.main(["--logs", os.path.join(d, "logs"), "--md", out]), 0)
            with open(out, encoding="utf-8") as f:
                text = f.read()
        self.assertTrue(text.startswith("2 logs, 2 kinds, 4 kind x key rows: body only 1, copy only 1, both 1, no copy 1"))
        self.assertIn("| Wolfos | Attack01 | 1, 1 | - | body only |", text)
        self.assertIn("Our Link muted while formed: 1 forms, 42 emits answered", text)

    def test_kind_of(self):
        self.assertEqual(fsk.kind_of("CoopForm_IronKnuckle_Black"), "IronKnuckle_Black")
        self.assertEqual(fsk.kind_of("Enemy_IronKnuckle_Black"), "IronKnuckle_Black")
        self.assertEqual(fsk.kind_of("Tektite_Blue"), "Tektite_Blue")


if __name__ == "__main__":
    unittest.main()
