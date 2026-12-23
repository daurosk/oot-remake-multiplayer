"""Tests for hookshot/patches-v4 0062 (build-longshot-hook-api-p7a, design-longshot-hook-api r15 PR 7a): named readers and
flag writes for built-in Rust mods, and the game's flag queues never filled.

Checked on the patch's text (the Rust itself is tested by Longshot's own cargo tests, which the patch extends and which
CI does not run: `cargo test -p game-core -p api` on the patched tree): each of the 5 setter wrappers asks for room
before it calls the game, the apply step holds a write with no room instead of dropping it, the journal's undo writes
answer Made {Yes, No, Later}, travel counts played time from 1 and BridgeQueue's cancel and finish clear only their
own ticket, and ModApi gains the named readers with the script bindings' permissions.

    python tools/hookshot/tests/test_hook_api_7a_v4.py
"""
import os
import re
import unittest

REPO = os.path.dirname(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
PATCH = os.path.join(REPO, "hookshot", "patches-v4", "0062-coop-v4-hook-api-7a.patch")


def file_part(text, path):
    part = text[text.index("diff --git a/%s b/%s" % (path, path)):]
    end = part.find("\ndiff --git", 1)
    return part if end < 0 else part[:end]


def after(part):
    """The hunks' text after the patch: context and added lines"""
    return "\n".join(line[1:] for line in part.split("\n")
                     if (line.startswith("+") and not line.startswith("+++")) or line.startswith(" "))


def added(part):
    return "\n".join(line[1:] for line in part.split("\n") if line.startswith("+") and not line.startswith("+++"))


class HookApi7a(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(PATCH, encoding="utf-8") as f:
            cls.text = f.read()

    def part(self, path):
        return added(file_part(self.text, path))

    def test_base_is_named(self):
        self.assertIn("Base: Longshot v4.3.0 (19d540587) + patches-v4 0001-0061", self.text)

    def test_each_setter_wrapper_asks_for_room_first(self):
        flags = after(file_part(self.text, "game/crates/game-core/src/flags.rs"))
        for setter, kind in (("set_bool_queued", "Bool"), ("set_enum_queued", "Enum"), ("add_int_queued", "Int")):
            body = flags[flags.index("pub fn %s(" % setter):]
            body = body[:body.index("\n    }")]
            self.assertIn("self.room(QueueKind::%s, hash)?;" % kind, body, setter)
            self.assertLess(body.index("self.room("), body.index("_call(caller"), setter + ": room before the call")
        spawn = self.part("game/crates/game-core/src/call/spawn.rs")
        self.assertEqual(spawn.count("key64_room(manager)?;"), 2, "respawn_set and respawn_set_own")
        self.assertIn("self.taken < self.size / 2", flags, "under half taken")
        layout = self.part("game/crates/game-core/src/layout/flags.rs")
        for name, size, word in (("BOOL", "0x30", "0x40"), ("ENUM", "0x270", "0x280"), ("INT", "0xf0", "0x100"),
                                 ("KEY64", "0xc68", "0xc78")):
            self.assertRegex(layout, r"QUEUE_%s: Queue = Queue \{ size: %s, word: %s \}" % (name, size, word))

    def test_the_apply_step_holds_a_write_with_no_room(self):
        writes = self.part("game/crates/api/src/services/writes.rs")
        # (Longshot 4.2.0 makes a call's writes all or none, #3766: a call with no room is held whole, and its kinds
        # hold the later calls that write one of them)
        self.assertIn("fn call_has_room(call: &[Pending]) -> bool", writes)
        self.assertIn("CallMade::NoRoom(call) => self.hold_call(call, &mut held_kinds)", writes)
        self.assertIn("if call.iter().any(|p| held_kinds.contains(&p.kind))", writes)
        self.assertIn("held_kinds.push(p.kind);", writes)
        self.assertIn("if !call_has_room(&call) {", writes)
        # (a setter's NoRoom mid-call: the writes made are put back, newest first, before the call is given back)
        self.assertRegex(writes, r"for m in made\.iter\(\)\.rev\(\) \{\s*put_back\(m, &mut self\.writes\.get_mut\(\)\.counters\);"
                                 r"\s*\}\s*return CallMade::NoRoom\(")
        # (a call needing more than half a queue never fits: refused, not held for ever)
        self.assertIn("fn call_never_fits(call: &[Pending]) -> bool", writes)
        self.assertIn("more writes of one kind than the game's queue ever has room for", writes)
        # (review jf: the life that lowered hearts bring is the call's: never held, traced with no outcome)
        self.assertIn("brought: true,", writes)
        self.assertIn("return CallMade::NoRoom(held_again(made, p, rest));", writes)
        self.assertIn("made.into_iter().filter(|m| !m.brought)", writes)
        # (v4.3.0: a tree's call's flag set back is no write its mod asked, and outlives a save load)
        self.assertIn("if !p.brought && p.attempt.call != RESET_CALL {", writes)
        self.assertIn("self.resets.push((p.attempt.mod_id, p.attempt.flag));", writes)
        self.assertIn("w.waiting() + ps.len() > WRITES_A_FRAME", writes)
        self.assertIn("self.queue.len() + self.held.len()", writes, "held writes count")
        self.assertIn("WriteStatus::Dropped", writes)
        self.assertIn("pub const OUTCOMES_KEPT: usize = 4 * WRITES_A_FRAME;", writes)

    def test_undo_writes_answer_later(self):
        journal = self.part("game/crates/api/src/journal.rs")
        self.assertIn("fn flag_write(&mut self, hash: u32, kind: FlagKind, value: i64) -> Made;", journal)
        self.assertIn("Made::Later => Undone::Later,", journal)
        self.assertIn("queued_undos", journal)

    def test_travel_counts_played_time_and_the_bridge_clears_only_its_own(self):
        travel = self.part("game/crates/game-core/src/travel.rs")
        self.assertIn("played_ns: 1,", travel)
        self.assertIn("pub const PLAYED_STEP_CAP_NS: i64 = 100_000_000;", travel)
        self.assertIn("if wait.taken || reserved {", travel)
        self.assertEqual(travel.count("if self.taking == t.0 {"), 2, "cancel and finish")
        self.assertNotRegex(file_part(self.text, "game/crates/game-core/src/travel.rs"),
                            re.compile(r"^\+.*host_sys::time::now_ns\(\) - self\.last\.requested_at", re.M))

    def test_mod_api_named_readers_check_the_bindings_permissions(self):
        reads = self.part("game/crates/api/src/services/native_reads.rs")
        for fn, perm in (("pub fn flag(", "StateRead"), ("pub fn flag_set(", "StateWrite"),
                         ("pub fn player_state(", "StateRead"), ("pub fn actors_list(", "ActorsRead"),
                         ("pub fn items_held(", "ItemsRead"), ("pub fn placement_set(", "StateWrite")):
            body = reads[reads.index(fn):]
            self.assertIn("self.require(Permission::%s)?;" % perm, body[:body.index("\n    }")], fn)
        self.assertIn("pub fn write_outcomes(&mut self) -> WriteOutcomes", reads)


if __name__ == "__main__":
    unittest.main()
