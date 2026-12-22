// SPDX-License-Identifier: GPL-3.0-or-later
// CoopRideStart (design-census-ship-0152): the Shadow Temple ship leaves for everyone in its room together. The start
// crosses once; the per-visit flag never does.
#include <doctest/doctest.h>

#include <algorithm>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "coop/host/game_flags.hpp"
#include "coop/protocol/codec.hpp"
#include "coop_dungeon.h"
#include "coop_live_events.h"
#include "coop_ride_start.h"
#include "coop_shared_scenes.h"

using namespace CoopRideStart;

TEST_CASE("ride start: the ship's start is sent once per rise of our own flag") {
    Decider d;
    d.Visit("ShadowTemple");
    CHECK_FALSE(d.Local(false, 0));
    CHECK(d.Local(true, 16));
    CHECK_FALSE(d.Local(true, 32));       // still on its way: not said again
    CHECK_FALSE(d.Local(false, 60'000));  // the game cleared it (the ship came back)
    CHECK(d.Local(true, 90'000));         // a later ride
}

TEST_CASE("ride start: a flag already up when first read is no start") {
    Decider d;
    d.Visit("ShadowTemple");
    CHECK_FALSE(d.Local(true, 0));  // another player came in mid-ride
    // Nobody else here for a while (not read), then somebody again: what rose meanwhile is not said.
    CHECK_FALSE(d.Local(false, 16));
    CHECK_FALSE(d.Local(std::nullopt, 32));
    CHECK_FALSE(d.Local(true, 48));
    // A new visit starts over.
    CHECK_FALSE(d.Local(false, 64));
    d.Visit("KakarikoVillage");
    d.Visit("ShadowTemple");
    CHECK_FALSE(d.Local(true, 80));
}

TEST_CASE("ride start: the rise another player's start caused is not sent back") {
    Decider d;
    d.Visit("ShadowTemple");
    CHECK_FALSE(d.Local(false, 0));
    REQUIRE(d.Remote(false, true, true, 10) == Verdict::set);
    d.Wrote(10);
    CHECK_FALSE(d.Local(false, 16));  // the game has not taken it yet
    CHECK_FALSE(d.Local(true, 32));   // ours by the write
    CHECK_FALSE(d.Local(false, 40'000));
    CHECK(d.Local(true, 50'000));  // our own song on the way back: said
    // A write the game never took does not swallow a much later ride of our own.
    CHECK_FALSE(d.Local(false, 60'000));
    d.Wrote(60'000);
    CHECK(d.Local(true, 60'001 + kWroteMs));
}

TEST_CASE("ride start: another player's start is dropped unless our ship can leave") {
    Decider d;
    d.Visit("ShadowTemple");
    CHECK(d.Remote(false, true, true, 0) == Verdict::set);
    CHECK(d.Remote(std::nullopt, true, true, 0) == Verdict::flag_unknown);
    CHECK(d.Remote(true, true, true, 0) == Verdict::already_left);
    CHECK(d.Remote(false, false, true, 0) == Verdict::other_room);
    CHECK(d.Remote(false, true, false, 0) == Verdict::not_home);
    // Two starts in one frame: one set.
    d.Wrote(0);
    CHECK(d.Remote(false, true, true, 0) == Verdict::already_left);
    for (const Verdict v : {Verdict::flag_unknown, Verdict::already_left, Verdict::other_room, Verdict::not_home}) {
        CHECK(Why(v).size() > 5);
    }
}

TEST_CASE("ride start: the ship is at home within a metre of its dock") {
    const Ride* ride = RideIn("ShadowTemple");
    REQUIRE(ride != nullptr);
    Ships s;
    CHECK_FALSE(s.AtHome(*ride));  // not seen: its room is not loaded
    s.Set({{"Obj_ShadowTemple_PaddleShip_A_01", {136.6f, 39.1f, -62.2f}}});
    CHECK(s.AtHome(*ride));
    s.Set({{"Obj_ShadowTemple_PaddleShip_A_01", {134.0f, 39.3f, -62.2f}}});
    CHECK_FALSE(s.AtHome(*ride));
    s.Set({{"Obj_Other", {136.6f, 39.3f, -62.2f}}});
    CHECK_FALSE(s.AtHome(*ride));
    CHECK(IsRideActor("Obj_ShadowTemple_PaddleShip_A_01"));
    CHECK_FALSE(IsRideActor("Obj_ShadowTemple_PaddleShip_A_01_Attention"));  // the song spot
}

TEST_CASE("ride start: its name is no gimmick or story event's, and its flag is not shared") {
    for (const Ride& r : Rides()) {
        CHECK(r.hash == coop::host::flag_hash(std::string(r.flag)));
        CHECK(RideOf(r.scene, r.flag) == &r);
        CHECK(RideOf("ForestTemple", r.flag) == nullptr);
        // Never the live decider's, never a story start (the network thread's other queue).
        CHECK_FALSE(CoopDungeon::HeldIn(coop::host::flag_hash("HavePlayedEvent." + std::string(r.flag))).has_value());
        CHECK_FALSE(CoopSharedScenes::IsStory(r.flag));
        for (const auto& f : CoopDungeon::Flags()) CHECK(f.hash != r.hash);
        // It fits the message as it is.
        coop::protocol::DungeonEvent e;
        e.scene = std::string(r.scene);
        e.name = std::string(r.flag);
        CHECK(e.name.size() <= coop::protocol::kMaxEventNameChars);
    }
    CHECK(RideOf("ShadowTemple", "ShadowTemple_Gimmick_Departure") == nullptr);
    CHECK(RideOf("ShadowTemple", "no such event") == nullptr);
    for (const auto e : CoopLiveEvents::EventsIn("ShadowTemple")) CHECK(RideOf("ShadowTemple", e) == nullptr);
}
