// design-pause-run-v2 phase 3 (appendix D3): the refused set (lichii/hook/coop_event_refused.h): add, cap, forget,
// when it is forgotten, and the boss rule.
#include <doctest/doctest.h>

#include <cstdint>

#include "coop_event_refused.h"

using CoopEventRefused::Forgetter;
using CoopEventRefused::Set;

TEST_CASE("event refused: the set adds, answers, caps at kCap and forgets") {
    Set set;
    CHECK(set.Size() == 0);
    CHECK_FALSE(set.Has(0x100));
    CHECK(set.Add(0x100));
    CHECK(set.Add(0x100));  // the walk asks again: one entry
    CHECK(set.Has(0x100));
    CHECK(set.Size() == 1);
    for (std::uint64_t a = 1; set.Size() < CoopEventRefused::kCap; ++a) set.Add(0x10000 + a);
    CHECK(set.Size() == CoopEventRefused::kCap);
    CHECK_FALSE(set.Add(0x200));  // full: not added (that actor waits as today)
    CHECK_FALSE(set.Has(0x200));
    CHECK(set.Full() == 1);
    CHECK(set.Add(0x100));  // one it has still answers
    CHECK(set.Forget() == CoopEventRefused::kCap);
    CHECK(set.Size() == 0);
    CHECK(set.Full() == 0);
    CHECK_FALSE(set.Has(0x100));
}

TEST_CASE("event refused: forgotten when the event word falls, a load begins or the option leaves force, not before the event word rises") {
    Forgetter f;
    // Refusals come in the frames before our event word reads true: kept.
    CHECK_FALSE(f.Frame(false, false, true));
    CHECK_FALSE(f.Frame(false, false, true));
    CHECK_FALSE(f.Frame(true, false, true));
    CHECK_FALSE(f.Frame(true, false, true));
    CHECK(f.Frame(false, false, true));        // the event ended
    CHECK_FALSE(f.Frame(false, false, true));  // (once)
    CHECK_FALSE(f.Frame(true, false, true));
    CHECK(f.Frame(true, true, true));          // a load begins inside the event
    CHECK_FALSE(f.Frame(true, true, true));
    CHECK(f.Frame(false, false, true));        // its end: the event word fell
    CHECK(f.Frame(false, false, false));       // the option left force (solo, co-op idle, off): always empty
    CHECK(f.Frame(true, false, false));
}

