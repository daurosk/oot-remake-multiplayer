// SPDX-License-Identifier: GPL-3.0-or-later
// When a reading is too old to use (lichii/hook/coop_fresh.h, hud-fresh-0121).
#include <doctest/doctest.h>

#include <cstdint>

#include "coop_fresh.h"

TEST_CASE("fresh: a game stepped a frame every 1.5 s keeps each frame's reading (testkit-0120 kit-in-play)") {
    // Written at present 100, read 1500 ms later on the next frame, before that frame's present.
    CHECK_FALSE(CoopFresh::Stale(1500, 1000, 100, 100));
    // ... or just after it (one present, the reading of that present not yet written).
    CHECK_FALSE(CoopFresh::Stale(1500, 1000, 100, 101));
    // A long hitch: no presents at all for 5 s.
    CHECK_FALSE(CoopFresh::Stale(5000, 1000, 100, 100));
}

TEST_CASE("fresh: a load or a menu (presents go on, the reading stops) drops it as before") {
    CHECK(CoopFresh::Stale(1000, 1000, 100, 160));   // a second of presents at 60 fps
    CHECK(CoopFresh::Stale(1200, 1000, 100, 102));
    CHECK_FALSE(CoopFresh::Stale(999, 1000, 100, 160));   // younger than a second: never stale
}

TEST_CASE("fresh: the present count") {
    const std::uint64_t was = CoopFresh::Presents();
    CoopFresh::Present();
    CoopFresh::Present();
    CHECK(CoopFresh::Presents() == was + 2);
    CHECK_FALSE(CoopFresh::Stale(0, 1000, was + 5, was + 2));   // (a reading "from the future": never stale)
    CHECK_FALSE(CoopFresh::Stale(5000, 1000, was + 5, was + 2));
}

TEST_CASE("row 394: a camera is lost by the game's frames, not by a frame hitch") {
    CoopFresh::Serial seen;
    // Camera frame 10 first seen at present 100; a 300 ms hitch: the next present (101) still has frame 10
    CHECK_FALSE(seen.Stale(10, 0, 250, 100, 4));
    CHECK_FALSE(seen.Stale(10, 300, 250, 101, 4));
    // The renderer catches up: a new frame, counted from now
    CHECK_FALSE(seen.Stale(11, 0, 250, 102, 4));
    // A menu or a load: presents go on, no new camera; dropped only once old AND 4 presents on
    CHECK_FALSE(seen.Stale(11, 100, 250, 110, 4));
    CHECK_FALSE(seen.Stale(11, 260, 250, 105, 4));
    CHECK(seen.Stale(11, 260, 250, 106, 4));
    // A game running a frame a second keeps it (each present brings a new frame)
    CHECK_FALSE(seen.Stale(12, 1000, 250, 107, 4));
}

// Run NEXT268: each time the held game ran again our own Link was nobody's for a frame (1.5 s of wall clock alone).
TEST_CASE("fresh: larvae-targets: what a walk saw of our Link outlives a standstill, not a load") {
    CoopFresh::Stamp s;
    CHECK(s.Old(5000, 1500));  // never seen
    s.Set(5000);
    CHECK_FALSE(s.Old(5000 + 3000, 1500));   // a 3 s and a 14 s hold, then the first frame
    CHECK_FALSE(s.Old(5000 + 14000, 1500));
    for (std::uint64_t i = 0; i + 1 < CoopFresh::kWalkPresents; ++i) CoopFresh::Present();
    CHECK_FALSE(s.Old(5000 + 14000, 1500));  // no walk yet
    CoopFresh::Present();
    CHECK(s.Old(5000 + 14000, 1500));        // the game goes on and no walk sees him: a load
    CHECK_FALSE(s.Old(5000 + 1400, 1500));   // (a fast game inside the time)
    s.Set(5000 + 14000);
    CHECK_FALSE(s.Old(5000 + 14000, 1500));
}
