// SPDX-License-Identifier: GPL-3.0-or-later
// What holds an autosave our game has taken but not made (hookshot/src/coop_save_hold.h).
#include <doctest/doctest.h>

#include "coop_save_hold.h"

using namespace CoopSaveHold;

TEST_CASE("save hold: each holder is named") {
    Seen s;
    s.link = true;
    CHECK_FALSE(Marked(s));
    s.flags = 1;
    CHECK(Marked(s));
    CHECK(HeldBy(s).starts_with("nothing we read"));
    s.event_a = 0x1000;
    CHECK(HeldBy(s) == "an event counts as running (the save step's look)");
    s.phase = 4;
    CHECK(HeldBy(s) == "a save's steps are not finished; an event counts as running (the save step's look)");
    s = Seen{};
    CHECK(HeldBy(s) == "no Link");
    s.link = true;
    s.busy = 0x18;   // bits the game's step does not look at
    s.state = 0x5;
    CHECK(HeldBy(s).starts_with("nothing we read"));
    s.busy = 0x20;
    s.bits1c = 0x40;
    CHECK(HeldBy(s) == "the game's busy bits; Link +0x1c34");
}

TEST_CASE("save hold: the verbs, floors and waters the game does not save in") {
    Seen s;
    s.link = true;
    s.verb = 40;   // Wait
    CHECK_FALSE(HoldingVerb(s));
    s.verb = 35;   // Slide
    CHECK(HoldingVerb(s));
    s.verb_pass = 4;
    CHECK_FALSE(HoldingVerb(s));
    s.verb = 156;   // PreAbyss: never passed over
    CHECK(HoldingVerb(s));
    s = Seen{};
    s.link = true;
    s.water = 0.2f;
    s.water_kind = 0x21;
    CHECK(HeldBy(s) == "nothing we read");
    s.water_kind = 3;
    CHECK(HeldBy(s) == "the water he stands in");
    s.water = 0.0f;
    s.hit_bits = 1;
    s.hit_on = 1;
    s.hit_kind = 5;
    CHECK(HeldBy(s) == "the floor's kind");
    s.hit_bits = 4;
    CHECK(HeldBy(s) == "the floor's bit 2");
}

TEST_CASE("save hold: Link's sign is told by the places") {
    Seen s;
    s.link = true;
    s.place = {1.0f, 2.0f, 3.0f};
    CHECK(HeldBy(s) == "Link's safe-to-save sign is off here");
    s.safe_place = s.place;
    CHECK(HeldBy(s) == "Link's safe-to-save sign is not given on");
    s.mgr_place = s.place;
    CHECK(HeldBy(s) == "nothing we read");
}

TEST_CASE("save hold: a hang is told once, after 10 s, and its end once") {
    using What = Watch::What;
    Watch w;
    std::uint64_t now = 5'000'000;
    CHECK(w.Step(now, true) == What::none);
    CHECK(w.Step(now + kHungUs - 1, true) == What::none);
    CHECK(w.Step(now + kHungUs, true) == What::hung);
    CHECK(w.Step(now + 2 * kHungUs, true) == What::none);
    CHECK(w.Step(now + 2 * kHungUs + 1, false) == What::used);
    CHECK(w.Step(now + 2 * kHungUs + 2, false) == What::none);
    // an ask used up in time says nothing
    CHECK(w.Step(now + 3 * kHungUs, true) == What::none);
    CHECK(w.Step(now + 3 * kHungUs + 1'000'000, false) == What::none);
}
