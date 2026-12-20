// SPDX-License-Identifier: GPL-3.0-or-later
// The scene flow's gates (hookshot/src/coop_scene_flow.h, rows 860 890, fix-load-scene-no-map-0143): what co-op does
// not do while a map change is underway, and the module's one line when the game patch 0090 skipped the step.
#include <doctest/doctest.h>

#include <string>

#include "coop_scene_flow.h"

using namespace CoopSceneFlow;

TEST_CASE("scene flow: a map change is underway while the scene loads or an event's map change waits") {
    CHECK_FALSE(MapChangeUnderway(Flow{}));
    CHECK(MapChangeUnderway(Flow{true, false}));
    CHECK(MapChangeUnderway(Flow{false, true}));
    CHECK(MapChangeUnderway(Flow{true, true}));
}

TEST_CASE("scene flow: an event's map change counts for kEventWaitMaxMs at most (a stale ChangeBancOnEvent holds nothing)") {
    CHECK_FALSE(EventWaitCounts(false, 0));
    CHECK(EventWaitCounts(true, 0));
    CHECK(EventWaitCounts(true, kEventWaitMaxMs - 1));
    CHECK_FALSE(EventWaitCounts(true, kEventWaitMaxMs));
    CHECK_FALSE(EventWaitCounts(true, 600000));
}

TEST_CASE("scene flow: (A) our to-title drive waits only while a map change is underway") {
    CHECK(ToTitleWaits(true));
    CHECK_FALSE(ToTitleWaits(false));
}

TEST_CASE("scene flow: (B) the player's pick is kept only under a running world in a map change, on System") {
    CHECK(KeepMenuPick(true, true, true));
    CHECK_FALSE(KeepMenuPick(false, true, true));    // solo / a paused menu: the game's own, as shipped
    CHECK_FALSE(KeepMenuPick(true, false, true));    // no map change: System's Title Screen as shipped
    CHECK_FALSE(KeepMenuPick(true, true, false));    // another page: its A goes to the game
}

TEST_CASE("KeepMenuPick: hold pending keeps A on the question (fix-title-stuck-session-world-0144)") {
    CHECK(KeepMenuPick(false, false, true, true, true));          // the world's hold not yet in force: A waits
    CHECK(KeepMenuPick(true, false, true, true, true));
    CHECK_FALSE(KeepMenuPick(false, false, true, true, false));   // System's page buttons: not this reason
    CHECK_FALSE(KeepMenuPick(false, false, true, false, true));   // in force (or the 1 s cap passed, or solo): A goes
    CHECK(KeepMenuPick(true, true, true, false, false));          // the map change reason as before
}

TEST_CASE("scene flow: no map change event once our drive pressed Title Screen") {
    CHECK_FALSE(RefuseMapChangeToTitle("Dm_SY_BancChangeGo", 0));
    CHECK_FALSE(RefuseMapChangeToTitle("Dm_SY_BancChangeGo", 1));   // (still on the way to System: the menu's own rule)
    CHECK(RefuseMapChangeToTitle("Dm_SY_BancChangeGo", 2));
    CHECK(RefuseMapChangeToTitle("Dm_SY_BancChangeGo", 3));
    CHECK_FALSE(RefuseMapChangeToTitle("Dm_SY_Treasurebox", 3));     // other events: not a map change
}

TEST_CASE("scene flow: the guard's line once a run, naming the flow") {
    CHECK_FALSE(SayGuard(0, false));
    CHECK(SayGuard(1, false));
    CHECK_FALSE(SayGuard(5, true));
    Report r;
    r.hits = 1, r.to_title_phase = 3, r.menu = "menu", r.world_runs = true, r.flow = Flow{false, true};
    r.load_began_ago_ms = 1200, r.load_ended_ago_ms = -1;
    const std::string line = GuardLine(r);
    CHECK(line.find("coop: scene flow: the game's RequestLoadCurrentScene ran with no map") == 0);
    CHECK(line.find("(1 so far)") != std::string::npos);
    CHECK(line.find("to-title answered") != std::string::npos);
    CHECK(line.find("menu menu, world runs yes") != std::string::npos);
    CHECK(line.find("Sequence_IsLoadingBanc off, an event's map change waits yes") != std::string::npos);
    CHECK(line.find("last scene load began 1200 ms ago, ended never") != std::string::npos);
    r.to_title_phase = 7;
    CHECK(GuardLine(r).find("to-title ?,") != std::string::npos);
}
