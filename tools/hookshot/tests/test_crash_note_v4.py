"""Tests for hookshot/patches-v4 0068 (tooling-crash-record-boss-brains-0144, reports/rca-crash-null-node-800e9a54-0144.md,
row 1313): the crash record carries the co-op module's note (its boss brain table) as coop_note lines.

Checked on the patch's text and the module's source: the game's header, its static asserts and the builder read the note
at the same place (2560, 1536 bytes, its length at 576), between the block's head and the host stack's copy, with the
block's size unchanged; the bridge hands "hos_crash_note" to the module, which asks for that name with the same cap;
the failing thread's writer (hos_crash_record_write) does not touch the note; the record prints each line through
label() before record_complete. The mechanism itself is tested by the builder's own tests the patch adds
(crash_block the_coop_note_is_read_whole_and_only_as_far_as_its_count, record the_coop_note_is_printed_as_labels) and
the module's (tests/lichii/boss_native_test.cpp "the crash note ...").

    python tools/hookshot/tests/test_crash_note_v4.py
"""
import os
import re
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0068-coop-v4-crash-note.patch")


def read(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def added(part):
    return "\n".join(line[1:] for line in part.split("\n") if line.startswith("+") and not line.startswith("+++"))


class CrashNotePatch(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.patch = read(PATCH)

    def part(self, path):
        return added(file_part(self.patch, path))

    def test_the_game_and_the_builder_agree_on_the_place(self):
        header = self.part("host/hos_crash_record.h")
        self.assertIn("HOS_CRASH_NOTE_AT = 2560, HOS_CRASH_NOTE_CAP = 1536", header)
        self.assertIn("uint32_t note_bytes;           /*  576", header)
        self.assertIn("uint8_t spare[444];            /*  580 */", header)
        record_c = self.part("host/hos_crash_record.c")
        self.assertIn("offsetof(HosCrashBlock, note_bytes) == 576 && HOS_CRASH_NOTE_AT == sizeof(HosCrashBlock)", record_c)
        self.assertIn("HOS_CRASH_NOTE_AT + HOS_CRASH_NOTE_CAP <= HOS_CRASH_STACK_AT", record_c)
        block = self.part("builder/crates/build-core/src/crash_block.rs")
        self.assertIn("pub const NOTE_AT: usize = 2560;", block)
        self.assertIn("pub const NOTE_CAP: usize = 1536;", block)
        self.assertIn("note_bytes: (u32_at(b, 576) as usize).min(NOTE_CAP),", block)
        self.assertNotIn("HOS_CRASH_BLOCK_SIZE =", header, "the block's size is unchanged (an older builder maps it)")
        self.assertNotIn("pub const SIZE", block)

    def test_the_note_is_written_off_the_failing_thread_only(self):
        record_c = self.part("host/hos_crash_record.c")
        writer = record_c[record_c.index("void hos_crash_note("):]
        self.assertLess(writer.index("note_bytes, 0"), writer.index("memcpy("))
        self.assertLess(writer.index("memcpy("), writer.index("note_bytes, bytes, __ATOMIC_RELEASE"))
        self.assertIn("if (bytes > HOS_CRASH_NOTE_CAP) bytes = HOS_CRASH_NOTE_CAP;", writer)
        self.assertNotIn("hos_crash_record_write", writer)
        self.assertNotIn("int hos_crash_record_write(", file_part(self.patch, "host/hos_crash_record.c"))

    def test_the_bridge_and_the_module_use_one_name_and_cap(self):
        self.assertIn('{"hos_crash_note", (void *)hos_crash_note},', self.part("host/coop_bridge.c"))
        note = read(os.path.join(REPO, "hookshot", "src", "coop_crash_note.h"))
        self.assertIn('CoopHostSym::Find("hos_crash_note")', note)
        self.assertIn("inline constexpr std::size_t kCap = 1536;", note)
        self.assertIn("CoopCrashNote::Frame(g_on);", read(os.path.join(REPO, "hookshot", "src", "coop_hookshot.cpp")))
        self.assertIn("std::string CrashNote(std::size_t cap) const;",
                      read(os.path.join(REPO, "lichii", "hook", "coop_boss_native.h")))

    def test_the_record_prints_each_line_as_a_label_before_its_end(self):
        record = self.part("builder/crates/crash/src/record.rs")
        self.assertIn('o.put("coop_note", label(&line, who, host, 240));', record)
        whole = file_part(self.patch, "builder/crates/crash/src/record.rs")
        self.assertLess(whole.index('o.put("coop_note"'), whole.index('o.put("record_complete", "yes");'))

    def test_the_module_note_holds_nothing_label_redacts(self):
        source = read(os.path.join(REPO, "lichii", "hook", "coop_boss_native.cpp"))
        body = source[source.index("std::string Table::CrashNote("):]
        body = body[:body.index("\n}\n")]
        for literal in re.findall(r'"((?:[^"\\\n]|\\.)*)"', body):   # (the C strings, escapes kept)
            self.assertNotIn(":", literal, literal)
            self.assertNotIn("/", literal, literal)


if __name__ == "__main__":
    unittest.main()
