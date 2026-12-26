// Tests for the walking townspeople's frame arithmetic and alias book
// (lichii/hook/coop_npc_anim.h).
#include <doctest/doctest.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <unordered_set>

#include "coop_npc_anim.h"

using namespace CoopNpcAnim;

TEST_CASE("npc-anim: SeenRate measures the owner's speed between two samples") {
    // 100 ms is 3 game frames; 6 frames played in it: 2 frames a game frame.
    CHECK(SeenRate(10.0f, 1'000'000, 16.0f, 1'100'000, 1.0f) == doctest::Approx(2.0f));
    // Standing on its last frame: 0.
    CHECK(SeenRate(30.0f, 1'000'000, 30.0f, 1'100'000, 1.0f) == doctest::Approx(0.0f));
    // Capped.
    CHECK(SeenRate(0.0f, 1'000'000, 100.0f, 1'100'000, 1.0f) == doctest::Approx(4.0f));
}

TEST_CASE("npc-anim: SeenRate falls back to the nominal rate when the samples cannot tell") {
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(SeenRate(0.0f, 1'000'000, 1.0f, 1'010'000, 0.5f) == 0.5f);   // too close
    CHECK(SeenRate(0.0f, 1'000'000, 1.0f, 1'600'000, 0.5f) == 0.5f);   // too far apart
    CHECK(SeenRate(20.0f, 1'000'000, 2.0f, 1'100'000, 0.5f) == 0.5f);  // loop began again
    CHECK(SeenRate(0.0f, 1'100'000, 1.0f, 1'000'000, 0.5f) == 0.5f);   // time went back
    CHECK(SeenRate(nan, 1'000'000, 1.0f, 1'100'000, 0.5f) == 0.5f);
}

TEST_CASE("npc-anim: Loop learns the loop length when the frame drops back") {
    Loop loop;
    loop.See("Walk", 0.0f);
    CHECK(loop.Length() == 0.0f);
    loop.See("Walk", 10.0f);
    loop.See("Walk", 29.0f);
    CHECK(loop.Length() == 0.0f);  // no end seen yet
    loop.See("Walk", 1.0f);
    CHECK(loop.Length() == doctest::Approx(29.0f));
    loop.See("Walk", 0.5f);  // a small drop is noise, not a loop
    CHECK(loop.Length() == doctest::Approx(29.0f));
    loop.See("Run", 4.0f);  // another animation: learned again
    CHECK(loop.Length() == 0.0f);
    loop.See("Run", -1.0f);  // ignored
    loop.See("Run", std::numeric_limits<float>::infinity());
    CHECK(loop.Length() == 0.0f);
}

TEST_CASE("npc-anim: Wrapped and FrameGap work the short way round the loop") {
    CHECK(Wrapped(5.0f, 0.0f) == 5.0f);
    CHECK(Wrapped(35.0f, 30.0f) == doctest::Approx(5.0f));
    CHECK(Wrapped(20.0f, 30.0f) == 20.0f);
    CHECK(Wrapped(-3.0f, 30.0f) == 0.0f);
    CHECK(Wrapped(std::numeric_limits<float>::quiet_NaN(), 30.0f) == 0.0f);

    CHECK(FrameGap(29.0f, 1.0f, 30.0f) == doctest::Approx(2.0f));
    CHECK(FrameGap(29.0f, 1.0f, 0.0f) == doctest::Approx(28.0f));
    CHECK(FrameGap(10.0f, 14.0f, 30.0f) == doctest::Approx(4.0f));
    CHECK(FrameGap(0.0f, 40.0f, 30.0f) == doctest::Approx(40.0f));  // past the loop: as is
}

TEST_CASE("npc-anim: Aliases keep the owner's play while the slot shows the AI's name") {
    Aliases book;
    constexpr std::uint64_t kActor = 0x1000;
    constexpr std::uint64_t kAiName = 0x5000;
    // Nothing played yet: only the real name counts.
    CHECK_FALSE(book.Shows(kActor, "Run", kAiName, "Wait"));
    CHECK(book.Find(kActor) == nullptr);
    book.Played(kActor, "Run", kAiName, "Wait");
    CHECK(book.Size() == 1);
    // The debug line names the play hidden under the AI's name.
    REQUIRE(book.Find(kActor) != nullptr);
    CHECK(book.Find(kActor)->played == "Run");
    // The slot names the AI's "Wait" at the same pointer: our "Run" plays.
    CHECK(book.Shows(kActor, "Run", kAiName, "Wait"));
    // The owner went on to another animation: play it.
    CHECK_FALSE(book.Shows(kActor, "Walk", kAiName, "Wait"));
    // The AI asked for another one (its play went through): play ours again.
    CHECK_FALSE(book.Shows(kActor, "Run", 0x6000, "Talk"));
    CHECK_FALSE(book.Shows(kActor, "Run", kAiName, "Talk"));
    // The slot really shows the owner's: nothing hidden, the entry goes.
    CHECK(book.Shows(kActor, "Run", 0x7000, "Run"));
    CHECK(book.Size() == 0);
}

TEST_CASE("npc-anim: Aliases give back the entries no longer wished") {
    Aliases book;
    book.Played(1, "Run", 0x10, "Wait");
    book.Played(2, "Walk", 0x20, "Wait");
    book.Played(3, "Run", 0x30, "Talk");
    const auto dropped = book.Drop(2);
    REQUIRE(dropped.has_value());
    CHECK(dropped->played == "Walk");
    CHECK_FALSE(book.Drop(2).has_value());

    const auto gone = book.DropAllBut(std::unordered_set<std::uint64_t>{1});
    REQUIRE(gone.size() == 1);
    CHECK(gone[0].first == 3);
    CHECK(gone[0].second.name == "Talk");
    CHECK(gone[0].second.name_at == 0x30);
    CHECK(book.Size() == 1);
}

// jitter-b: a copy's frame is set at most once a second, and never again for an animation
// whose sets do not take (the walking child of walk 20261114-094808, ~383 frames off).
TEST_CASE("npc anim resync: sets once a second and gives up on sets that do not take") {
    using V = CoopNpcAnim::Resync::Verdict;
    CoopNpcAnim::Resync r;
    CHECK(r.Check(1, "Walk", 1.0f, 1000) == V::in_step);
    CHECK(r.Check(1, "Walk", 383.0f, 1033) == V::set);
    CHECK(r.Check(1, "Walk", 383.0f, 1066) == V::wait);   // a sample later: not again yet
    CHECK(r.Check(1, "Walk", 383.0f, 2000) == V::wait);
    CHECK(r.Check(1, "Walk", 383.0f, 2033) == V::set);    // one miss
    CHECK(r.Check(1, "Walk", 383.0f, 3033) == V::give_up);
    CHECK(r.Check(1, "Walk", 383.0f, 9000) == V::given_up);
    // Another animation starts afresh.
    CHECK(r.Check(1, "Run", 50.0f, 9033) == V::set);
}

TEST_CASE("npc anim resync: a set that took is followed by another only after a real drift") {
    using V = CoopNpcAnim::Resync::Verdict;
    CoopNpcAnim::Resync r;
    CHECK(r.Check(2, "Act_Care", 100.0f, 0) == V::set);
    CHECK(r.Check(2, "Act_Care", 0.5f, 33) == V::in_step);  // it took
    CHECK(r.Check(2, "Act_Care", 10.0f, 5000) == V::set);   // drifted later: set again
    CHECK(r.Check(2, "Act_Care", 1.0f, 5033) == V::in_step);
    CHECK(r.Check(2, "Act_Care", 9.0f, 9000) == V::set);    // still sets after in-step checks
    // An unreadable frame (infinity) counts as off.
    CHECK(r.Check(3, "Walk", std::numeric_limits<float>::infinity(), 0) == V::set);
    r.Keep(std::unordered_set<std::uint64_t>{2});
    CHECK(r.Size() == 1);
}

TEST_CASE("npc anim resync: what a set moved the animation by is kept until the slot's next play (boss-copies P3)") {
    CoopNpcAnim::Resync r;
    // The set seeks the animation and leaves the timer: 100 -> frame 40, the timer runs on from 100.
    CHECK(r.Place(1, "Roll", 100.0f, 1000, 1.0f) == doctest::Approx(100.0f));
    r.NoteSet(1, 40.0f, 100.0f, 1000, 1.0f);
    CHECK(r.Place(1, "Roll", 102.0f, 1066, 1.0f) == doctest::Approx(42.0f));
    CHECK(r.Place(1, "Roll", 130.0f, 2000, 1.0f) == doctest::Approx(70.0f));
    // Played again by its own game: the timer started over, and tells the place.
    CHECK(r.Place(1, "Roll", 1.0f, 2033, 1.0f) == doctest::Approx(1.0f));
    // A set that does write the timer: nothing kept, up or down.
    r.NoteSet(1, 30.0f, 1.0f, 2033, 1.0f);
    CHECK(r.Place(1, "Roll", 32.0f, 2100, 1.0f) == doctest::Approx(32.0f));
    r.NoteSet(1, 5.0f, 32.0f, 2100, 1.0f);
    CHECK(r.Place(1, "Roll", 7.0f, 2166, 1.0f) == doctest::Approx(7.0f));
    // Our own play, put at frame 15 right after it: its timer starts at 0. Another name starts afresh.
    r.Played(1, "Bite", 15.0f, 3000, 1.0f);
    CHECK(r.Place(1, "Bite", 2.0f, 3066, 1.0f) == doctest::Approx(17.0f));
    CHECK(r.Place(1, "Walk", 2.0f, 3100, 1.0f) == doctest::Approx(2.0f));
    // Slots are apart.
    r.NoteSet(1, 12.0f, 2.0f, 3100, 1.0f);
    CHECK(r.Place(2, "Walk", 2.0f, 3133, 1.0f) == doctest::Approx(2.0f));
}

TEST_CASE("npc-anim: a copy is never set to its owner's slot timer past the start with no loop known (row 413)") {
    // rc9 game-out-A: the owner's 'Walk' at timer 1247.3 and 'Run' at 2221.5 (+0x10c never wraps for a loop).
    // Before: those frames were set on the copy (past its animation's end: one frozen pose, set again each second).
    CHECK_FALSE(FrameToSet(1247.3f, 0.0f).has_value());
    CHECK_FALSE(FrameToSet(2221.5f, 0.0f).has_value());
    CHECK_FALSE(FrameToSet(kStartWindow + 0.5f, 0.0f).has_value());
    // Near its start (a one-shot such as 'Lifted', row 386): the owner's frame, as before.
    CHECK(*FrameToSet(0.0f, 0.0f) == 0.0f);
    CHECK(*FrameToSet(8.4f, 0.0f) == doctest::Approx(8.4f));
    // A loop learned from the samples: inside it.
    CHECK(*FrameToSet(1247.0f, 20.0f) == doctest::Approx(7.0f));
    CHECK_FALSE(FrameToSet(std::numeric_limits<float>::quiet_NaN(), 0.0f).has_value());
    CHECK_FALSE(FrameToSet(-1.0f, 20.0f).has_value());
    // The copy's own timer is unbounded too: compared inside the loop (before: 295 frames off, set every second).
    CHECK(CopyGap(305.0f, 5.0f, 20.0f) == doctest::Approx(0.0f));
    CHECK(CopyGap(10.0f, 12.0f, 0.0f) == doctest::Approx(2.0f));
}

TEST_CASE("npc-anim: PlayCount moves on a new name or the same name played again, not while it runs (boss-copy-smooth S1)") {
    CoopNpcAnim::PlayCount c;
    CHECK(c.See("Walk", 0.0f) == 1);
    for (int i = 1; i < 20; ++i) {
        CHECK(c.See("Walk", static_cast<float>(i) * 2.0f) == 1);  // runs on: no move
    }
    CHECK(c.See("Walk", 0.5f) == 2);  // played again: its timer started over
    CHECK(c.See("Inhale", 0.0f) == 3);
    CHECK(c.See("", 0.0f) == 3);      // plays nothing: unchanged
    CHECK(c.See("Inhale", 5.0f) == 3);
}
