// Each other player's delay (coop_show_delay.h, report 37) reaches the enemy
// copies it owns and the holds that wait for its answer to our hit.

#include <doctest/doctest.h>

#include "coop_objects_sync.h"
#include "coop_show_delay.h"

using CoopObjects::Sync;

TEST_CASE("show delay (hook): a player's delay is the floor until set, and reaches its copies and holds") {
    CHECK(CoopShowDelay::Us(0) == CoopShowDelay::kFloorUs);
    CHECK(CoopShowDelay::Us(200) == CoopShowDelay::kFloorUs);  // no such player
    CoopShowDelay::Set(5, 40'000);                              // under the floor: the floor
    CHECK(CoopShowDelay::Us(5) == CoopShowDelay::kFloorUs);
    CHECK(Sync::BehindUs(5) == Sync::kBehindUs);
    CHECK(Sync::AnswerHoldUs(Sync::kHitNoWakeUs, 5) == Sync::kHitNoWakeUs);  // a LAN: as before

    CoopShowDelay::Set(5, 300'000);
    CHECK(CoopShowDelay::Us(5) == 300'000);
    CHECK(Sync::BehindUs(5) == 300'000);
    // 200 ms later each way than on a LAN.
    CHECK(Sync::AnswerHoldUs(Sync::kHitNoWakeUs, 5) == Sync::kHitNoWakeUs + 400'000);
    CHECK(Sync::AnswerHoldUs(Sync::kHitHoldUs, 5) == Sync::kHitHoldUs + 400'000);
    CoopShowDelay::Set(5, 0);
    CHECK(Sync::BehindUs(5) == Sync::kBehindUs);
}

// interactions-smooth P6: the floor is 60 ms (each copy sooner on a LAN); the setting brings back the old 100 ms.
// Enemy copies keep their own floor (Sync::kBehindUs 100 ms) and the LAN hit holds.
TEST_CASE("show delay (hook): the floor is 60 ms, the setting brings the old 100 ms back") {
    CHECK(CoopShowDelay::kFloorUs == 60'000);
    CHECK(CoopShowDelay::FloorUs() == 60'000);
    CoopShowDelay::Set(5, 70'000);  // a LAN's aim (age ~10 ms + the 60 ms margin): shown at it, not at 100
    CHECK(CoopShowDelay::Us(5) == 70'000);
    CHECK(Sync::BehindUs(5) == Sync::kBehindUs);
    CHECK(Sync::AnswerHoldUs(Sync::kHitNoWakeUs, 5) == Sync::kHitNoWakeUs);
    CoopShowDelay::SetFloor(coop::presence::floor_from_ms("100"));  // the stutter fallback
    CHECK(CoopShowDelay::Us(5) == 100'000);
    CHECK(CoopShowDelay::Us(0) == 100'000);
    CoopShowDelay::SetFloor(CoopShowDelay::kFloorUs);
    CoopShowDelay::Set(5, 0);
    CHECK(CoopShowDelay::Us(5) == 60'000);
}

TEST_CASE("build-sync-enemies-0144 P3: an owner's copies drawn past their newest sample too often are shown later") {
    CoopCopyDelay::Instance().Reset();
    CoopCopyDelay::Table::SetOn(true);
    REQUIRE(Sync::BehindUs(5) == Sync::kBehindUs);
    std::uint64_t at = 1'000'000;
    for (int i = 0; i < 130; ++i, at += 16'000) {
        CoopCopyDelay::Instance().Show(5, i % 3 == 0, at);
    }
    CHECK(Sync::BehindUs(5) == Sync::kBehindUs + CoopCopyDelay::kRaiseUs);
    CHECK(Sync::BehindUs(6) == Sync::kBehindUs);
    // The hit hold waits for the owner's answer that much later too (both ways).
    CHECK(Sync::AnswerHoldUs(Sync::kHitNoWakeUs, 5) == Sync::kHitNoWakeUs + 2 * CoopCopyDelay::kRaiseUs);
    CoopCopyDelay::Instance().Reset();
    CoopCopyDelay::Table::SetOn(false);
    CHECK(Sync::BehindUs(5) == Sync::kBehindUs);
}
