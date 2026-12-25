// Tests for shared story cutscenes (lichii/hook/coop_shared_scenes.cpp).
#include <doctest/doctest.h>

#include <algorithm>
#include <optional>
#include <ostream>   // (CHECK_MESSAGE prints a string_view: MSVC needs operator<< declared)
#include <string>
#include <string_view>
#include <vector>

#include "coop/host/flag_watcher.hpp"
#include "coop/protocol/codec.hpp"
#include "coop_live_events.h"
#include "coop_shared_scenes.h"

namespace {

using CoopSharedScenes::Here;
using CoopSharedScenes::Joiner;
using CoopSharedScenes::Vec3;

constexpr Vec3 kBridge{10.0f, 0.0f, 20.0f};

Here Free(std::uint64_t now_us, Vec3 link = {15.0f, 0.0f, 22.0f}, std::string scene = "KokiriForest") {
    Here h;
    h.scene = std::move(scene);
    h.can_start = true;
    h.link = link;
    h.now_us = now_us;
    return h;
}

const auto kNotPlayed = [](const std::string&) { return false; };

} // namespace

TEST_CASE("the story cutscene list is sorted, has the story scenes and leaves out the rest") {
    const auto names = CoopSharedScenes::Names();
    CHECK(names.size() > 150);
    CHECK(std::is_sorted(names.begin(), names.end()));
    CHECK(std::adjacent_find(names.begin(), names.end()) == names.end());
    CHECK(CoopSharedScenes::IsShared("Dm_Kokiri_0030"));
    CHECK(CoopSharedScenes::IsShared("Meet_DekuTree"));
    CHECK(CoopSharedScenes::IsShared("Get_StoneOfForest"));
    CHECK_FALSE(CoopSharedScenes::IsShared("Dm_Kokiri_0000"));       // the opening
    CHECK_FALSE(CoopSharedScenes::IsShared("Dm_Deku_BossIn"));       // dungeons-boss
    CHECK_FALSE(CoopSharedScenes::IsShared("Dm_SY_BancChangeArrive"));
    CHECK_FALSE(CoopSharedScenes::IsShared("Dm_TimeTemple_0010"));   // time travel
    CHECK_FALSE(CoopSharedScenes::IsShared("Dm_Awake_Forest_Effect"));
    CHECK_FALSE(CoopSharedScenes::IsShared("Npc_Kokiri_Saria_Child"));  // talks stay local
    CHECK_FALSE(CoopSharedScenes::IsShared("InsideTheDekuTree_Gimmick_RoomD_PlatformUp"));
    // None of them is a gimmick event (those go by coop_live_events' rules).
    for (const auto& p : CoopLiveEvents::Places()) {
        CHECK_FALSE(CoopSharedScenes::IsShared(p.event));
    }
}

TEST_CASE("another player's story cutscene near us plays here once, at once") {
    Joiner j;
    CHECK_FALSE(j.Next(Free(0), kNotPlayed));
    j.Started(1, "Dm_Kokiri_0030", "KokiriForest", kBridge, 100);
    const auto got = j.Next(Free(120), kNotPlayed);
    REQUIRE(got);
    CHECK(*got == "Dm_Kokiri_0030");
    const auto notes = j.TakeNotes();
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].find("playing it here too") != std::string::npos);
    // Our watch then finds it running here: not sent back.
    CHECK_FALSE(j.Ours("Dm_Kokiri_0030", "KokiriForest"));
    // The same start again this visit: not played twice.
    j.Started(2, "Dm_Kokiri_0030", "KokiriForest", kBridge, 200);
    CHECK_FALSE(j.Next(Free(220), kNotPlayed));
    CHECK(j.TakeNotes()[0].find("played here already") != std::string::npos);
}

TEST_CASE("a story cutscene our game starts goes out once, a later start from another player is not replayed") {
    const std::string kMeet = "KokiriForest_Meet_DekuTree_MeetDekuTree_01";  // the Deku Tree's meeting (a setting)
    Joiner j;
    CHECK(j.Ours(kMeet, "KokiriForest"));
    CHECK_FALSE(j.Ours(kMeet, "KokiriForest"));  // the watch finds it again: sent once
    j.Started(1, kMeet, "KokiriForest", kBridge, 10);  // both started it together
    CHECK_FALSE(j.Next(Free(20), kNotPlayed));
    // A new visit of the scene: it may go out again.
    CHECK_FALSE(j.Next(Free(30, kBridge, "LostWoods"), kNotPlayed));
    CHECK(j.Ours(kMeet, "KokiriForest"));
}

TEST_CASE("players not in the room, in another scene, or with it played are not pulled in") {
    Joiner j;
    j.Started(1, "Dm_Kokiri_0030", "KokiriForest", Vec3{100.0f, 0.0f, 20.0f}, 0);
    CHECK_FALSE(j.Next(Free(10), kNotPlayed));
    CHECK(j.TakeNotes()[0].find("too far") != std::string::npos);

    j.Started(1, "Dm_Kokiri_0045", "KokiriForest", kBridge, 0);
    CHECK_FALSE(j.Next(Free(10, kBridge, "LostWoods"), kNotPlayed));
    CHECK(j.Waiting() == 0);  // another scene: dropped

    j.Started(1, "Dm_LostWood_0010", "LostWoods", kBridge, 20);
    CHECK_FALSE(j.Next(Free(30, kBridge, "LostWoods"), [](const std::string&) { return true; }));
    CHECK(j.TakeNotes().back().find("has it played already") != std::string::npos);

    j.Started(1, "Dm_LostWood_0021", "LostWoods", std::nullopt, 40);
    CHECK_FALSE(j.Next(Free(50, kBridge, "LostWoods"), kNotPlayed));
    CHECK(j.TakeNotes().back().find("not known") != std::string::npos);
}

TEST_CASE("a busy game waits up to 3 s, then skips the cutscene") {
    Joiner j;
    j.Started(1, "Dm_Kokiri_0030", "KokiriForest", kBridge, 1'000'000);
    Here busy = Free(1'500'000);
    busy.can_start = false;  // our own talk, a menu or a pause
    CHECK_FALSE(j.Next(busy, kNotPlayed));
    CHECK(j.Waiting() == 1);
    CHECK(j.TakeNotes().empty());
    // Free again within the time: joined late.
    REQUIRE(j.Next(Free(2'000'000), kNotPlayed));

    j.Started(1, "Dm_Kokiri_0045", "KokiriForest", kBridge, 5'000'000);
    Here loading;
    loading.now_us = 6'000'000;  // a load: no scene, no Link
    CHECK_FALSE(j.Next(loading, kNotPlayed));
    CHECK(j.Waiting() == 1);
    busy.now_us = 8'000'000;
    CHECK_FALSE(j.Next(busy, kNotPlayed));
    CHECK(j.Waiting() == 0);
    CHECK(j.TakeNotes().back().find("busy for 3 s") != std::string::npos);
}

TEST_CASE("LICHII_COOP_SHARED_CUTSCENES: on unless 0") {
    CHECK(CoopSharedScenes::OnFromEnv(""));
    CHECK(CoopSharedScenes::OnFromEnv("1"));
    CHECK_FALSE(CoopSharedScenes::OnFromEnv("0"));
}

TEST_CASE("in a dungeon a story cutscene started in another room is not played here") {
    // 12 m apart, but through a wall: the starter's room is not loaded in our
    // game, and the cutscene would show a black picture until it ends.
    Joiner j;
    Here h = Free(120, {15.0f, 0.0f, 22.0f}, "ForestTemple");
    h.dungeon = true;
    h.room = 4;
    j.Started(1, "Dm_ForestTemple_0010", "ForestTemple", Vec3{15.0f, 0.0f, 10.0f}, 100, 7);
    CHECK_FALSE(j.Next(h, kNotPlayed));
    CHECK(j.Waiting() == 1);  // not played from here, held for when we come into their room (row 176)
    const auto notes = j.TakeNotes();
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].find("another room of this dungeon") != std::string::npos);
    CHECK(notes[0].find("held") != std::string::npos);
    // The same room: played (the held one in the other room does not block it).
    j.Started(1, "Dm_ForestTemple_0011", "ForestTemple", Vec3{15.0f, 0.0f, 10.0f}, 200, 4);
    const auto got = j.Next(h, kNotPlayed);
    REQUIRE(got);
    CHECK(*got == "Dm_ForestTemple_0011");
}

TEST_CASE("row 176: a start we were too far from is held and joined when we come near while it is not played here") {
    // Run 20261119-222229: player 2 was 81 m away when player 1 started Dm_ForestTemple_0015 (Meg); it walked into
    // her area while the cutscene still played and its own room logic started a second one: two Megs, two owners.
    const Vec3 kMeg{0.0f, 100.0f, -3.5f};
    Joiner j;
    Here far = Free(1'000'000, Vec3{0.0f, 101.0f, 77.0f}, "ForestTemple");  // the entrance, 81 m
    far.dungeon = true;
    far.room = 1;
    j.Started(1, "Dm_ForestTemple_0015", "ForestTemple", kMeg, 900'000, 2);
    CHECK(j.WaitsIn("Dm_ForestTemple_0015", "ForestTemple"));  // CoopStory::MegStartMend leaves it alone
    CHECK_FALSE(j.WaitsIn("Dm_ForestTemple_0015", "HyruleField"));
    CHECK_FALSE(j.Next(far, kNotPlayed));
    CHECK(j.Waiting() == 1);
    CHECK(j.TakeNotes().at(0).find("too far") != std::string::npos);
    far.now_us = 5'000'000;
    CHECK_FALSE(j.Next(far, kNotPlayed));
    CHECK(j.TakeNotes().empty());  // noted once
    // In the room now, but our game busy (a talk): it waits 3 s from when we came near, not from the start.
    Here near = Free(20'000'000, Vec3{12.0f, 100.0f, -3.5f}, "ForestTemple");
    near.dungeon = true;
    near.room = 2;
    near.can_start = false;
    CHECK_FALSE(j.Next(near, kNotPlayed));
    CHECK(j.Waiting() == 1);
    near.can_start = true;
    near.now_us = 21'000'000;
    CHECK(j.Next(near, kNotPlayed) == std::optional<std::string>("Dm_ForestTemple_0015"));
    CHECK(j.TakeNotes().back().find("now near us: playing it here too (late)") != std::string::npos);
    CHECK_FALSE(j.Ours("Dm_ForestTemple_0015", "ForestTemple"));  // joined: not sent back
}

TEST_CASE("row 176: a held start is dropped once our save has it played, or after kHoldUs") {
    const Vec3 kFar{0.0f, 0.0f, 200.0f};
    Joiner j;
    j.Started(1, "Dm_Kokiri_0030", "KokiriForest", kFar, 0);
    CHECK_FALSE(j.Next(Free(10), kNotPlayed));
    CHECK(j.Waiting() == 1);
    // The starter's result came by the flags: never played here.
    CHECK_FALSE(j.Next(Free(20), [](const std::string&) { return true; }));
    CHECK(j.Waiting() == 0);
    CHECK(j.TakeNotes().back().find("has it played already") != std::string::npos);

    j.Started(1, "Dm_Kokiri_0045", "KokiriForest", kFar, 0);
    CHECK_FALSE(j.Next(Free(10), kNotPlayed));
    CHECK(j.Waiting() == 1);
    CHECK_FALSE(j.Next(Free(CoopSharedScenes::kHoldUs + 1), kNotPlayed));
    CHECK(j.Waiting() == 0);
    CHECK(j.TakeNotes().back().find("too far") != std::string::npos);
}

TEST_CASE("row 176: our game starting a held start of another player is theirs late, not a new start sent out") {
    Joiner j;
    j.Started(2, "Dm_ForestTemple_0015", "ForestTemple", Vec3{0.0f, 100.0f, -3.5f}, 0);
    Here far = Free(10, Vec3{0.0f, 101.0f, 77.0f}, "ForestTemple");
    CHECK_FALSE(j.Next(far, kNotPlayed));
    j.TakeNotes();
    // A place into Meg's area: our room logic starts it before the join is asked.
    CHECK_FALSE(j.Ours("Dm_ForestTemple_0015", "ForestTemple"));
    CHECK(j.Waiting() == 0);
    CHECK(j.TakeNotes().at(0).find("which player 2 started here earlier (held for us): theirs, not sent") !=
          std::string::npos);
    // Without a held start ours goes out as before.
    CHECK(j.Ours("Dm_ForestTemple_0016", "ForestTemple"));
}

TEST_CASE("row 176: a held start outlasts kHoldUs while its starter is still in that scene") {
    // The row 176 Forest playtest (0.11.7): Meg's fight ran past 2 min. Player 1 came to the hall after that and its own
    // room logic started a second Dm_ForestTemple_0017 (a second Meg). Player 2, the starter, was still there.
    const Vec3 kMeg{0.0f, 100.0f, -3.5f};
    Joiner j;
    j.Started(2, "Dm_ForestTemple_0017", "ForestTemple", kMeg, 0, 2);
    Here far = Free(10, Vec3{60.0f, 104.0f, 0.0f}, "ForestTemple");  // Amy's room, 60 m
    far.in_scene = {2};
    CHECK_FALSE(j.Next(far, kNotPlayed));
    CHECK(j.Waiting() == 1);
    j.TakeNotes();
    far.now_us = CoopSharedScenes::kHoldUs + 60'000'000;  // 3 min: the starter is still in the scene
    CHECK_FALSE(j.Next(far, kNotPlayed));
    CHECK(j.Waiting() == 1);
    CHECK(j.TakeNotes().empty());
    // Our room logic starts it as we come in: theirs, late, not sent.
    CHECK_FALSE(j.Ours("Dm_ForestTemple_0017", "ForestTemple"));
    CHECK(j.TakeNotes().at(0).find("which player 2 started here earlier (held for us): theirs, not sent") !=
          std::string::npos);

    // Or we come near and join it, 3 min late.
    Joiner k;
    k.Started(2, "Dm_ForestTemple_0015", "ForestTemple", kMeg, 0);
    Here away = Free(10, Vec3{60.0f, 104.0f, 0.0f}, "ForestTemple");
    away.in_scene = {1, 2};
    CHECK_FALSE(k.Next(away, kNotPlayed));
    Here near = Free(CoopSharedScenes::kHoldUs + 60'000'000, Vec3{3.0f, 100.0f, -3.5f}, "ForestTemple");
    near.in_scene = {2};
    CHECK(k.Next(near, kNotPlayed) == std::optional<std::string>("Dm_ForestTemple_0015"));
    CHECK(k.TakeNotes().back().find("(late)") != std::string::npos);
}

TEST_CASE("row 176: past kHoldUs a held start is dropped once its starter left the scene") {
    const Vec3 kMeg{0.0f, 100.0f, -3.5f};
    Joiner j;
    j.Started(2, "Dm_ForestTemple_0017", "ForestTemple", kMeg, 0);
    Here far = Free(10, Vec3{60.0f, 104.0f, 0.0f}, "ForestTemple");
    far.in_scene = {2};
    CHECK_FALSE(j.Next(far, kNotPlayed));
    j.TakeNotes();
    // Still within kHoldUs: kept even with the starter gone (as before).
    far.in_scene.clear();
    far.now_us = 60'000'000;
    CHECK_FALSE(j.Next(far, kNotPlayed));
    CHECK(j.Waiting() == 1);
    // Past it, with only another player here: their fight left with them, so ours is a new one, sent.
    far.in_scene = {3};
    far.now_us = CoopSharedScenes::kHoldUs + 1;
    CHECK_FALSE(j.Next(far, kNotPlayed));
    CHECK(j.Waiting() == 0);
    CHECK(j.TakeNotes().back().find("its result comes by the flags") != std::string::npos);
    CHECK(j.Ours("Dm_ForestTemple_0017", "ForestTemple"));

    // A load (scene not known) past kHoldUs does not drop it; the next scene decides.
    Joiner k;
    k.Started(2, "Dm_ForestTemple_0015", "ForestTemple", kMeg, 0);
    Here early = Free(10, Vec3{60.0f, 104.0f, 0.0f}, "ForestTemple");
    early.in_scene = {2};
    CHECK_FALSE(k.Next(early, kNotPlayed));
    CHECK(k.Waiting() == 1);
    Here load;
    load.now_us = CoopSharedScenes::kHoldUs + 5;
    CHECK_FALSE(k.Next(load, kNotPlayed));
    CHECK(k.Waiting() == 1);
    // A start first looked at only after kHoldUs (never held) is not kept by its starter alone.
    Joiner m;
    m.Started(2, "Dm_ForestTemple_0013", "ForestTemple", kMeg, 0);
    Here late = Free(CoopSharedScenes::kHoldUs + 1, Vec3{60.0f, 104.0f, 0.0f}, "ForestTemple");
    late.in_scene = {2};
    CHECK_FALSE(m.Next(late, kNotPlayed));
    CHECK(m.Waiting() == 0);
}

TEST_CASE("row 176: every Poe sister's cutscene is a shared story start, so the hold covers all four") {
    // Amy 0013, Beth 0011/0021/0022, Joelle 0012/0031/0032, Meg 0017 (out of her painting) and 0015 (her fight).
    for (const char* name : {"Dm_ForestTemple_0011", "Dm_ForestTemple_0012", "Dm_ForestTemple_0013",
                             "Dm_ForestTemple_0015", "Dm_ForestTemple_0017", "Dm_ForestTemple_0021",
                             "Dm_ForestTemple_0022", "Dm_ForestTemple_0031", "Dm_ForestTemple_0032"}) {
        CAPTURE(name);
        CHECK(CoopSharedScenes::Askable(name));
        const auto names = CoopSharedScenes::Names();
        CHECK(std::find(names.begin(), names.end(), std::string_view(name)) != names.end());
    }
}

TEST_CASE("in a dungeon with no room known only a very near starter is joined") {
    Joiner j;
    Here h = Free(120, {15.0f, 0.0f, 22.0f}, "ForestTemple");
    h.dungeon = true;  // no room: no table
    j.Started(1, "Dm_ForestTemple_0010", "ForestTemple", Vec3{15.0f, 0.0f, 10.0f}, 100);  // 12 m
    CHECK_FALSE(j.Next(h, kNotPlayed));
    CHECK(j.TakeNotes().at(0).find("room in this dungeon is not known") != std::string::npos);
    j.Started(1, "Dm_ForestTemple_0011", "ForestTemple", Vec3{15.0f, 0.0f, 17.0f}, 100);  // 5 m
    CHECK(j.Next(h, kNotPlayed) == std::optional<std::string>("Dm_ForestTemple_0011"));
    // Our room known, theirs not (or the other way): the same short reach.
    h.room = 4;
    j.Started(1, "Dm_ForestTemple_0012", "ForestTemple", Vec3{15.0f, 0.0f, 10.0f}, 100);
    CHECK_FALSE(j.Next(h, kNotPlayed));
}

TEST_CASE("outside a dungeon rooms do not count: the 30 m rule alone") {
    Joiner j;
    Here h = Free(120);  // KokiriForest, not a dungeon
    h.room = 1;          // ignored
    j.Started(1, "Dm_Kokiri_0030", "KokiriForest", kBridge, 100, 2);
    CHECK(j.Next(h, kNotPlayed) == std::optional<std::string>("Dm_Kokiri_0030"));
}

TEST_CASE("intro-ocarina: Saria's gift is never started in a game still in the opening") {
    // A player's report (0.10.1, Longshot, hosting): a rupee taken in the intro gave the Fairy Ocarina and froze in
    // the cutscene: Dm_Kokiri_0150 (Saria on the bridge) asked in a game where Saria is not at the bridge yet.
    constexpr std::uint32_t kDekuTreeLast = 0xebaec07fu;  // HavePlayedEvent.Dm_Kokiri_0140
    constexpr std::uint32_t kExitBlocker = 0xe5dc5674u;   // KokiriForest_Npc_Kokiri_007_Child_Blocker_00
    std::optional<bool> deku_tree = false, blocker = true;
    const auto flag = [&](std::uint32_t h) -> std::optional<bool> {
        if (h == kDekuTreeLast) return deku_tree;
        if (h == kExitBlocker) return blocker;
        return std::nullopt;
    };
    CHECK(coop::protocol::flag_hash("HavePlayedEvent.Dm_Kokiri_0140") == kDekuTreeLast);
    CHECK(coop::protocol::flag_hash("KokiriForest_Npc_Kokiri_007_Child_Blocker_00") == kExitBlocker);
    CHECK(CoopSharedScenes::Needs("Dm_Kokiri_0150").size() == 2);
    for (const auto& n : CoopSharedScenes::Needs("Dm_Kokiri_0150")) {
        CHECK_MESSAGE(coop::protocol::flag_hash(n.what) == n.hash, n.what);
    }
    CHECK(CoopSharedScenes::Needs("Dm_Kokiri_0030").empty());
    CHECK_FALSE(CoopSharedScenes::GateHolds("Dm_Kokiri_0150", flag));
    CHECK(CoopSharedScenes::GateHolds("Dm_Kokiri_0030", flag));  // no gate

    // Another player's Saria's gift is never joined (rows 195/204: a part of a gift scene), not waited for.
    Joiner j;
    j.Started(1, "Dm_Kokiri_0150", "KokiriForest", kBridge, 100);
    CHECK_FALSE(j.Next(Free(120), kNotPlayed, flag));
    CHECK(j.Waiting() == 0);
    CHECK(j.TakeNotes().back().find("a part of a gift scene") != std::string::npos);
    // Unreadable flags hold nothing either.
    deku_tree.reset();
    blocker.reset();
    CHECK_FALSE(CoopSharedScenes::GateHolds("Dm_Kokiri_0150", flag));

    // After the Deku Tree's last scene too (rows 195/204): joined alone, the timeline spent the gift with no
    // ocarina; each game plays its own bridge scene.
    deku_tree = true;
    Joiner after;
    after.Started(1, "Dm_Kokiri_0150", "KokiriForest", kBridge, 100);
    CHECK_FALSE(after.Next(Free(120), kNotPlayed, flag));
    CHECK(after.Waiting() == 0);
    CHECK(after.TakeNotes().back().find("a part of a gift scene") != std::string::npos);
    Joiner gift;
    gift.Started(1, "Dm_Kokiri_0155", "KokiriForest", kBridge, 100);
    CHECK_FALSE(gift.Next(Free(120), kNotPlayed, flag));
    // Or the exit blocker gone (an open forest): it holds as well.
    deku_tree = false;
    blocker = false;
    CHECK(CoopSharedScenes::GateHolds("Dm_Kokiri_0150", flag));
    // Other scenes are not gated.
    blocker = true;
    Joiner other;
    other.Started(1, "Dm_Kokiri_0050", "KokiriForest", kBridge, 100);
    CHECK(other.Next(Free(120), kNotPlayed, flag) == std::optional<std::string>("Dm_Kokiri_0050"));
}

TEST_CASE("a story cutscene asked by its event setting is sent and joined by that setting (player report 110)") {
    using CoopSharedScenes::Askable;
    using CoopSharedScenes::IsStory;
    using CoopSharedScenes::IsStorySetting;
    using CoopSharedScenes::StoryOfRequest;
    // The Deku Tree's meeting, as the EventRequestActor in KokiriForest_Child asks it.
    constexpr std::string_view kEntry = "KokiriForest_Meet_DekuTree_MeetDekuTree_01";
    CHECK(StoryOfRequest(kEntry) == std::optional<std::string_view>("Meet_DekuTree"));
    CHECK(StoryOfRequest("Get_StoneOfFire_MeetDarnia") == std::optional<std::string_view>("Get_StoneOfFire"));
    CHECK(StoryOfRequest("Dm_Kokiri_0070") == std::optional<std::string_view>("Dm_Kokiri_0070"));
    CHECK_FALSE(StoryOfRequest("Npc_Kokiri_Mido_Child").has_value());                     // a talk
    CHECK_FALSE(StoryOfRequest("GoronCity_SecretHole_AppearTreasureBox").has_value());    // a gimmick
    CHECK_FALSE(StoryOfRequest("Get_StoneOfFire_AppearBoss").has_value());                // a boss event
    // The key is the setting: Ruto taking the stone is a shared setting of Get_StoneOfWater in
    // InsideJabuJabuBelly, not the flow name.
    CHECK(IsStorySetting("Get_StoneOfWater_RutoGetStone"));
    // fix-ruto-cutscene-black-0144: a setting that waits (IsWaitEnd) for an NPC's own AI schedule step is not
    // shared: a game that joined Ruto's meeting faded out and then waited for her warp for good (her AI there was
    // in 'Act_Sulk_Wait'): a black screen the skip could not pass. The same for Impa's and the Goron child's.
    for (const std::string_view n : {"Get_StoneOfWater_MeetRuto", "Get_StoneOfWater_TalkWithImpa",
                                     "Get_StoneOfFire_DodongoCavernOpne"}) {
        CHECK_MESSAGE(!IsStory(n), std::string(n));
        CHECK_MESSAGE(!StoryOfRequest(n).has_value(), std::string(n));
    }
    // Every named setting of a story flow is classified from the game's data (story_requests.py): shared ones
    // whether placed or asked another way (the Fire Temple's Gorons) ...
    CHECK(StoryOfRequest("Dm_FireTemple_0015") == std::optional<std::string_view>("Dm_FireTemple_0020"));
    // ... and not: a boss event, a dungeon gimmick, the player's own talk, a room event, and the ones whose flow
    // changes what is the player's own (read from the flow: the letter shown from a bottle, the fish given from
    // one, the ocarina input at the waterfall and Darunia's door, the bomb bag's chest, the Kokiri Sword equipped
    // from the pouch).
    for (const std::string_view n : {"Get_StoneOfWater_DestroyBoss", "StoneOfWater_ElevatedFloor",
                                     "Meet_Darunia_PlayOcarina", "Check_DaruniaDoor", "Talk_Deku_01_Attacked",
                                     "Get_StoneOfWater_ShowLetter", "Get_StoneOfWater_JabuJabuEat",
                                     "Get_StoneOfWater_WaterfallSplit", "GoronCity_PlayZeldasLullaby_OpenDaruniaRoom",
                                     "Get_StoneOfFire_GetBombBag", "Get_StoneOfForest_GetSword"}) {
        CHECK_MESSAGE(!IsStory(n), std::string(n));
    }
    // A story name whose flow changes what is the player's own (Talon woken: the Cucco taken from the pouch) is
    // neither sent nor joined; a gift of an item co-op shares is (Zelda's letter), except the parts of Saria's
    // bridge scene, whose gift only its setting gives (rows 195/204).
    CHECK(CoopSharedScenes::IsShared("Dm_HrlCastle_0020"));
    CHECK_FALSE(Askable("Dm_HrlCastle_0020"));
    CHECK(CoopSharedScenes::NotShared("Dm_HrlCastle_0020") == "it changes the player's own things");
    CHECK(Askable("Dm_HrlCastle_0050"));
    CHECK_FALSE(Askable("Dm_Kokiri_0155"));
    CHECK_FALSE(Askable("Dm_Kokiri_0150"));
    CHECK(CoopSharedScenes::IsShared("Dm_Kokiri_0150"));  // still a story name: its leftovers are recognised
    CHECK(CoopSharedScenes::NotShared("Meet_GreatFairy") == "the game has no event setting of that name");
    CHECK(CoopSharedScenes::NotShared("Dm_Kokiri_0070").empty());
    // A Great Fairy's fountain: its flow has the paid heal (Dm_FairyFountain_Din:Pay, 500 rupees), read once the
    // reader took a switch's cases right (8 bytes each; the old 0x10 never reached it): the player's own.
    CHECK_FALSE(Askable("Dm_FairyFountain_Din"));
    CHECK(CoopSharedScenes::NotShared("Dm_FairyFountain_Din") == "it changes the player's own things");
    // The Forest Temple's twisted corridor (row 173): its flows toggle the corridor's flags and turn it round the
    // player; a game in the same room that joined turned its own corridor again, under its player. Neither sent nor
    // joined; the corridor's state comes by its held flags. Every other Forest Temple story scene stays shared.
    for (const std::string_view n : {"Dm_ForestTemple_0005", "Dm_ForestTemple_0007"}) {
        CHECK_MESSAGE(CoopSharedScenes::IsShared(n), std::string(n));
        CHECK_MESSAGE(!Askable(n), std::string(n));
        CHECK(CoopSharedScenes::NotShared(n) == "it turns a room of each game's own (the held flags bring it)");
    }
    CHECK(Askable("Dm_ForestTemple_0010"));
    CHECK(Askable("Dm_ForestTemple_0000"));
    CHECK(IsStory(kEntry));
    CHECK(IsStory("Dm_Kokiri_0070"));
    CHECK_FALSE(IsStory("Npc_Kokiri_Mido_Child"));
    // The story names with no setting: no game can be asked for them.
    for (const std::string_view n : {"Meet_DekuTree", "Meet_GreatFairy", "Get_StoneOfForest", "Get_StoneOfFire",
                                     "Get_StoneOfWater", "Dm_FinalBattle_0000", "Dm_LostWood_0030"}) {
        CHECK_MESSAGE(CoopSharedScenes::IsShared(n), std::string(n));
        CHECK_MESSAGE(!Askable(n), std::string(n));
    }
    CHECK(Askable(kEntry));
    // A movie only (no flowchart to read), and a part of Saria's gift scene: never joined (rows 195/204).
    CHECK_FALSE(Askable("Dm_Kokiri_0150"));
    for (const auto& r : CoopSharedScenes::StorySettings()) {
        CHECK_MESSAGE(CoopSharedScenes::IsShared(r.flow), std::string(r.flow));
        CHECK(Askable(r.request));
        CHECK(StoryOfRequest(r.request) == std::optional<std::string_view>(r.flow));
    }

    // The guard (intro-ocarina): the setting is a story start, not "another event".
    auto request = [](std::string_view name) {
        CoopLiveEvents::GameRequest r;
        std::copy(name.begin(), name.end(), r.name);
        r.taken = true;
        return r;
    };
    const auto names_span = CoopSharedScenes::Names();
    const std::vector<std::string_view> flows(names_span.begin(), names_span.end());
    const std::vector<std::string_view> names = CoopSharedScenes::RequestNames();
    const std::vector<CoopLiveEvents::GameRequest> asked{request(kEntry)};
    CHECK(CoopLiveEvents::RequestedOtherOf(asked, flows));  // by flow names only (before): refused
    CHECK_FALSE(CoopLiveEvents::RequestedOtherOf(asked, names));
    CHECK(CoopLiveEvents::RequestedOf(asked, names) == std::optional<std::string>(kEntry));
    // A talk setting of the same quest (a row id) is another event: the search's flow name is refused.
    const std::vector<CoopLiveEvents::GameRequest> talk{request("178488356_1871805950_2638247227_D_T")};
    CHECK(CoopLiveEvents::RequestedOtherOf(talk, names));

    // Through the start source: the setting given once, by the request; the search's flow name after it is
    // not given again (it is no setting: a leftover of the running event).
    CoopLiveEvents::StartSource source;
    source.Scene("KokiriForest_Child");
    const auto find = [] { return std::optional<std::string>("Meet_DekuTree"); };
    CHECK(source.Frame(CoopLiveEvents::RequestedOf(asked, names), CoopLiveEvents::RequestedOtherOf(asked, names),
                       true, true, find) == std::optional<std::string>(kEntry));
    CHECK_FALSE(source.Frame(std::nullopt, false, true, true, find).has_value());
    CHECK(source.Refused() == 0);
}

TEST_CASE("a joined story setting reads its own played flag, and a story name with no setting is not joined") {
    // The flags the game has (GameDataList.Product.110): HavePlayedEvent per setting; none for the quests' flows.
    CHECK(coop::host::flag_hash("HavePlayedEvent.KokiriForest_Meet_DekuTree_MeetDekuTree_01") == 0xef98d829u);
    CHECK(coop::host::flag_hash("HavePlayedEvent.Get_StoneOfFire_MeetDarnia") == 0x507d99c9u);
    CHECK(coop::host::flag_hash("HavePlayedEvent.Get_StoneOfFire_DodongoCavernOpne") == 0x516ed011u);
    CHECK(coop::host::flag_hash("HavePlayedEvent.Get_StoneOfWater_MeetRuto") == 0x64d3877fu);
    CHECK(coop::host::flag_hash("HavePlayedEvent.Get_StoneOfWater_JabuJabuEat") == 0xfb7c9b2cu);
    CHECK(coop::host::flag_hash("HavePlayedEvent.Dm_Kokiri_0140") == 0xebaec07fu);

    const std::string kEntry = "KokiriForest_Meet_DekuTree_MeetDekuTree_01";
    // The hook's played check: HavePlayedEvent.<name joined>.
    const auto saw = [&](bool met) {
        return [&, met](const std::string& n) { return met && "HavePlayedEvent." + n == "HavePlayedEvent." + kEntry; };
    };
    const Here here = Free(120, {15.0f, 0.0f, 22.0f}, "KokiriForest_Child");
    // B has met the Deku Tree; A starts the meeting near B: B is not asked to play it again.
    Joiner seen;
    seen.Started(1, kEntry, "KokiriForest_Child", kBridge, 100);
    CHECK_FALSE(seen.Next(here, saw(true)).has_value());
    // A B that has not met it is asked for that same setting.
    Joiner fresh;
    fresh.Started(1, kEntry, "KokiriForest_Child", kBridge, 100);
    CHECK(fresh.Next(here, saw(false)) == std::optional<std::string>(kEntry));
    // A quest's flow name (an older game, or the search with no request) is never joined: nothing to ask.
    Joiner quest;
    quest.Started(1, "Get_StoneOfForest", "KokiriForest_Child", kBridge, 100);
    CHECK(quest.Waiting() == 0);
    CHECK_FALSE(quest.Next(here, kNotPlayed).has_value());
    const auto notes = quest.TakeNotes();
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].find("no event setting") != std::string::npos);
    // Nor a story cutscene that takes the player's own things (Talon woken with the Cucco).
    Joiner cucco;
    cucco.Started(1, "Dm_HrlCastle_0020", "LonLonRanch", kBridge, 100);
    CHECK(cucco.Waiting() == 0);
    CHECK(cucco.TakeNotes()[0].find("the player's own things") != std::string::npos);
    // Nor the twisted corridor's turn (row 173): a friend in the corridor's room is not turned with it.
    Joiner twist;
    twist.Started(1, "Dm_ForestTemple_0005", "ForestTemple", kBridge, 100);
    CHECK(twist.Waiting() == 0);
    CHECK_FALSE(twist.Next(here, kNotPlayed).has_value());
    CHECK(twist.TakeNotes()[0].find("turns a room") != std::string::npos);
}

TEST_CASE("no story cutscene shared in 0.11.3 stops being shared unless the game's data gives a reason") {
    // Regression (review of report 110): every name of the story list is still sent and joined, but the
    // ones the game has no event setting of and the ones whose flow changes what is the player's own (a
    // trade, rupees, gear from the pouch). A new name here needs its reason in coop_story_requests.inc.
    const std::vector<std::string_view> allowed = {
        // no event setting (kNoSetting)
        "Dm_FinalBattle_0000", "Dm_LostWood_0030", "Get_StoneOfFire", "Get_StoneOfForest", "Get_StoneOfWater",
        "Meet_DekuTree", "Meet_GreatFairy",
        // the player's own (kOwnStory)
        "Dm_DeathMtTrail_0050",  // takes the Eye Drops (Biggoron's trade)
        "Dm_HrlCastle_0020",     // takes the Cucco (Talon)
        "Dm_Kokiri_0063",        // equips the Kokiri Sword from the pouch
        "Dm_LonLon_0030",        // rupees
        "Dm_LonLon_0040",        // Ingo beaten: moves the player's own Get_Epona to AfterWonGambleRace (row 150)
        "Dm_LostWood_0015",      // Biggoron's sword trade challenge removed (not the Pocket Egg: the old
                                 // reader's misread case reached an egg taken that its real cases never do)
        // a room's own state turned (kRoomStory): the twisted corridor (row 173)
        "Dm_ForestTemple_0005", "Dm_ForestTemple_0007",
        // the parts of Saria's bridge scene, whose gift only its setting gives (kGiftParts, rows 195/204)
        "Dm_Kokiri_0150", "Dm_Kokiri_0155",
        // the Great Fairies' paid heal (Dm_FairyFountain_Din:Pay, 500 rupees)
        "Dm_FairyFountain_Courage", "Dm_FairyFountain_Din", "Dm_FairyFountain_Frore", "Dm_FairyFountain_Nayru",
        "Dm_FairyFountain_Power", "Dm_FairyFountain_Wisdom",
        // own scene (U11, Discord 531/532): the castle escape is each game's own (OWN_SCENES CrumblingGanonCastle)
        "Dm_FinalBattle_0002", "Dm_FinalBattle_0005", "Dm_InsideGanonCastle_0110", "Dm_InsideGanonCastle_0150",
        "Dm_InsideGanonCastle_0160", "Dm_InsideGanonCastle_0170", "Dm_InsideGanonCastle_0180", "Dm_InsideGanonCastle_0190",
    };
    std::size_t dropped = 0;
    for (const std::string_view n : CoopSharedScenes::Names()) {
        if (!CoopSharedScenes::Askable(n)) {
            ++dropped;
            CHECK_MESSAGE(std::find(allowed.begin(), allowed.end(), n) != allowed.end(), std::string(n));
            CHECK_MESSAGE(!CoopSharedScenes::NotShared(n).empty(), std::string(n));
        }
    }
    CHECK(dropped == allowed.size());
}

TEST_CASE("report 200: the Gerudo cells' own scenes are not shared, and a joiner on another level waits") {
    // The catch (the caught player thrown into the prison) and the carpenter freed by the player who opened the
    // cell warp the Player to that player's own place: never sent or joined (the rescue comes by its flags).
    CHECK_FALSE(CoopSharedScenes::IsStory("Dm_Gerudo_0010"));
    CHECK_FALSE(CoopSharedScenes::IsStory("Dm_Gerudo_0020"));
    for (const char* setting : {"Dm_Gerudo_0021", "Dm_Gerudo_0022", "Dm_Gerudo_0023"}) {
        CHECK_FALSE(CoopSharedScenes::IsStory(setting));
        CHECK_FALSE(CoopSharedScenes::StoryOfRequest(setting).has_value());
    }
    CHECK(CoopSharedScenes::IsShared("Dm_Gerudo_0025"));  // the card: still everyone's

    // A shared scene started in cell 4's room (floor 110); we stand on the roof over it, 18 m away and 12 m up.
    const Vec3 cell{14.7f, 110.0f, -76.6f};
    Joiner roof;
    roof.Started(1, "Dm_Gerudo_0000", "GerudoFortress_Adult", cell, 0);
    CHECK_FALSE(roof.Next(Free(100, Vec3{14.0f, 122.0f, -90.0f}, "GerudoFortress_Adult"), kNotPlayed));
    // On its floor, as near: joined.
    Joiner floor;
    floor.Started(1, "Dm_Gerudo_0000", "GerudoFortress_Adult", cell, 0);
    const auto got = floor.Next(Free(100, Vec3{16.0f, 110.5f, -80.0f}, "GerudoFortress_Adult"), kNotPlayed);
    REQUIRE(got);
    CHECK(*got == "Dm_Gerudo_0000");
    CHECK(CoopSharedScenes::NotNearYet("too far: 12 m above them"));

    // Only the fortress: every other scene joins as before, a joiner 12 m up a slope too.
    CHECK(CoopSharedScenes::StackedScene("GerudoFortress_Adult"));
    CHECK_FALSE(CoopSharedScenes::StackedScene("DeathMtTrail"));
    CHECK_FALSE(CoopSharedScenes::StackedScene("GerudoTrainingGround"));
    Joiner slope;
    slope.Started(1, "Dm_Kokiri_0030", "KokiriForest", kBridge, 0);
    const auto up = slope.Next(Free(100, Vec3{12.0f, 12.0f, 22.0f}), kNotPlayed);
    REQUIRE(up);
    CHECK(*up == "Dm_Kokiri_0030");
}

// story-skip-together (design-story-skip-together-0142): the starter's end skips the joiners' copies.
TEST_CASE("skip together: a joined cutscene is skipped when its starter's ends, again every 0.5 s up to 6 s") {
    using CoopSharedScenes::SkipTogether;
    using CoopSharedScenes::EndHash;
    const std::string name = "KokiriForest_Meet_DekuTree_MeetDekuTree_01";
    SkipTogether s;
    s.Visit("KokiriForest");
    s.Joined(2, name, 1'000'000);
    int same_asked = 0;
    const auto same = [&](const std::string& n) {
        ++same_asked;
        return n == name;
    };
    CHECK_FALSE(s.Tick(true, 1'100'000, same).skip);  // ours runs; no end yet
    CHECK(same_asked == 0);
    s.Ended(3, EndHash(name), 0, 2'000'000);  // another player's end: not our starter
    CHECK_FALSE(s.Tick(true, 2'000'000, same).skip);
    s.Ended(2, EndHash("Dm_Kokiri_0150"), 0, 2'000'000);  // another name
    CHECK_FALSE(s.Tick(true, 2'000'000, same).skip);
    s.Ended(2, EndHash(name), 0, 2'000'000);
    auto step = s.Tick(true, 2'010'000, same);
    CHECK(step.skip);
    CHECK(step.player == 2);
    CHECK(step.name == name);
    CHECK_FALSE(step.send);
    CHECK_FALSE(s.Tick(true, 2'100'000, same).skip);  // not before 0.5 s
    CHECK(s.Tick(true, 2'510'000, same).skip);         // again
    CHECK(s.Tick(true, 7'900'000, same).skip);         // still within 6 s
    CHECK_FALSE(s.Tick(true, 8'100'000, same).skip);   // the clock stops at 6 s
    CHECK(s.Idle());
}

TEST_CASE("skip together: the skip stops once our event is gone, and a later event is never skipped") {
    using CoopSharedScenes::SkipTogether;
    using CoopSharedScenes::EndHash;
    SkipTogether s;
    s.Visit("KokiriForest");
    s.Joined(2, "Dm_Kokiri_0100", 0);
    const auto same = [](const std::string&) { return true; };
    s.Tick(true, 100'000, same);
    s.Ended(2, EndHash("Dm_Kokiri_0100"), 0, 1'000'000);
    CHECK(s.Tick(true, 1'000'000, same).skip);
    CHECK_FALSE(s.Tick(false, 1'200'000, same).skip);  // ours is over
    CHECK(s.Idle());
    CHECK_FALSE(s.Tick(true, 1'800'000, same).skip);   // a talk starts after it: untouched
}

TEST_CASE("skip together: a late start of ours is still skipped within the clock, another event is not") {
    using CoopSharedScenes::SkipTogether;
    using CoopSharedScenes::EndHash;
    SkipTogether s;
    s.Visit("ZorasDomain");
    s.Joined(1, "Dm_ZorasDomain_0010", 0);
    bool ours_runs = false;
    const auto same = [&](const std::string&) { return ours_runs; };
    s.Ended(1, EndHash("Dm_ZorasDomain_0010"), 0, 500'000);  // their end came before ours began
    CHECK_FALSE(s.Tick(false, 600'000, same).skip);
    CHECK_FALSE(s.Tick(true, 700'000, same).skip);  // an event runs, but not the joined one
    const auto notes = s.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(),
                      [](const std::string& l) { return l.find("another event") != std::string::npos; }));
    ours_runs = true;
    CHECK(s.Tick(true, 1'300'000, same).skip);
}

TEST_CASE("skip together: our own start sends its end once it is over, we never skip our own") {
    using CoopSharedScenes::SkipTogether;
    using CoopSharedScenes::EndHash;
    SkipTogether s;
    s.Visit("KokiriForest");
    const auto same = [](const std::string&) { return true; };
    s.Sent("Dm_Kokiri_0100", 0);
    CHECK_FALSE(s.Tick(true, 100'000, same).send);
    s.Ended(2, EndHash("Dm_Kokiri_0100"), 0, 200'000);  // someone else's end of the same name: we joined nothing
    CHECK_FALSE(s.Tick(true, 200'000, same).skip);
    const auto step = s.Tick(false, 300'000, same);
    REQUIRE(step.send);
    CHECK(*step.send == EndHash("Dm_Kokiri_0100"));
    CHECK_FALSE(step.skip);
    CHECK_FALSE(s.Tick(false, 400'000, same).send);  // once
    CHECK(s.Idle());
}

TEST_CASE("skip together: a start that never ran sends nothing, a scene change forgets all, solo is idle") {
    using CoopSharedScenes::SkipTogether;
    using CoopSharedScenes::EndHash;
    const auto same = [](const std::string&) { return true; };
    SkipTogether solo;
    solo.Visit("KokiriForest");
    CHECK(solo.Idle());
    CHECK_FALSE(solo.Tick(true, 0, same).skip);
    CHECK_FALSE(solo.Tick(false, 1, same).send);

    SkipTogether s;
    s.Visit("KokiriForest");
    s.Sent("Dm_Kokiri_0100", 0);
    CHECK_FALSE(s.Tick(false, CoopSharedScenes::kRunWaitUs + 1, same).send);
    CHECK(s.Idle());

    s.Joined(2, "Dm_Kokiri_0100", 10'000'000);
    s.Tick(true, 10'100'000, same);
    s.Visit("LostWoods");
    s.Ended(2, EndHash("Dm_Kokiri_0100"), 0, 10'200'000);
    CHECK_FALSE(s.Tick(true, 10'200'000, same).skip);
    CHECK(s.Idle());
    // An unread frame changes nothing.
    s.Joined(2, "Dm_LostWood_0000_GoronCity", 20'000'000);
    s.Ended(2, EndHash("Dm_LostWood_0000_GoronCity"), 0, 20'000'000);
    CHECK_FALSE(s.Tick(std::nullopt, 20'100'000, same).skip);
    CHECK(s.Tick(true, 20'200'000, same).skip);
}

TEST_CASE("skip together: the joiner remembers whom it joined") {
    Joiner j;
    j.Started(4, "Dm_Kokiri_0030", "KokiriForest", kBridge, 0);
    const auto name = j.Next(Free(10), [](const std::string&) { return false; });
    REQUIRE(name);
    CHECK(j.LastJoinedFrom() == 4);
}

// design-story-start-after-entry-0153: a player who comes into the scene after a start (STORY_RUNS).
namespace {

constexpr Vec3 kMegRoom{0.0f, 100.0f, -3.5f};
constexpr Vec3 kEntrance{0.0f, 101.0f, 77.0f};  // 81 m away
constexpr std::uint64_t kSec = 1'000'000;
const std::string kMegStart = "Dm_ForestTemple_0015";
const std::string kTemple = "ForestTemple";

Here InTemple(std::uint64_t now_us, Vec3 link) {
    Here h = Free(now_us, link, kTemple);
    h.dungeon = true;
    h.room = link == kEntrance ? 1 : 2;
    return h;
}

const auto kFightOn = [](std::uint32_t) { return std::optional<bool>(false); };
const auto kFightOver = [](std::uint32_t) { return std::optional<bool>(true); };

bool Has(const std::vector<std::string>& notes, std::string_view text) {
    return std::any_of(notes.begin(), notes.end(),
                       [&](const std::string& l) { return l.find(text) != std::string::npos; });
}

} // namespace

TEST_CASE("said again: every 2 s while its event runs, then a fight every 6 s while we stay in the scene") {
    using CoopSharedScenes::kRepeatUs;
    using CoopSharedScenes::kStayUs;
    CoopSharedScenes::Sayer s;
    s.Visit(kTemple);
    CHECK(s.Idle());
    CHECK_FALSE(s.Tick(true, kMegRoom, true, 0, kFightOn));  // nothing sent: nothing said
    s.Sent(kMegStart, kMegRoom, 0);
    CHECK_FALSE(s.Tick(true, kEntrance, true, kRepeatUs - 1, kFightOn));
    auto say = s.Tick(true, kEntrance, true, kRepeatUs, kFightOn);
    REQUIRE(say);
    CHECK(say->name == kMegStart);
    CHECK(say->place == kMegRoom);  // where it started, not where we are now
    CHECK(say->running);
    CHECK(say->count == 1);
    CHECK_FALSE(s.Tick(true, kEntrance, true, 2 * kRepeatUs - 1, kFightOn));
    CHECK(s.Tick(true, kEntrance, true, 2 * kRepeatUs, kFightOn));
    CHECK_FALSE(s.Tick(std::nullopt, kEntrance, true, 3 * kRepeatUs, kFightOn));  // not read: nothing said
    // Its event ended: the word that was due, then one every kStayUs.
    say = s.Tick(false, kEntrance, true, 3 * kRepeatUs, kFightOn);
    REQUIRE(say);
    CHECK_FALSE(say->running);
    CHECK(say->count == 3);
    CHECK_FALSE(s.Tick(false, kEntrance, true, 3 * kRepeatUs + kStayUs - 1, kFightOn));
    CHECK_FALSE(s.Tick(true, kEntrance, true, 3 * kRepeatUs + kStayUs - 1, kFightOn));  // (another event: still over)
    say = s.Tick(true, kEntrance, true, 3 * kRepeatUs + kStayUs, kFightOn);
    REQUIRE(say);
    CHECK_FALSE(say->running);
    // A load changes nothing, a new scene ends all.
    s.Visit("");
    s.Visit(kTemple);
    CHECK_FALSE(s.Idle());
    s.Visit("HyruleField");
    CHECK(s.Idle());
    CHECK_FALSE(s.Tick(false, kEntrance, true, 1000 * kSec, kFightOn));
}

TEST_CASE("said again: a second start, every fight, one that never ran, no place yet, nobody else, Forget") {
    using CoopSharedScenes::kRepeatUs;
    CoopSharedScenes::Sayer s;
    s.Visit(kTemple);
    s.Sent(kMegStart, kMegRoom, 0);
    s.Tick(true, kMegRoom, true, 1, kFightOn);
    s.Sent("B", kMegRoom, 10);
    // One word a frame, the oldest due first; the first event is over (our game runs one at a time), its fight is not.
    auto say = s.Tick(true, kMegRoom, true, kRepeatUs + 10, kFightOn);
    REQUIRE(say);
    CHECK(say->name == kMegStart);
    CHECK_FALSE(say->running);
    say = s.Tick(true, kMegRoom, true, kRepeatUs + 11, kFightOn);
    REQUIRE(say);
    CHECK(say->name == "B");
    CHECK(say->running);
    CHECK_FALSE(s.Tick(true, kMegRoom, true, kRepeatUs + 12, kFightOn));
    // Nobody else in the session (Solo in a room of our own): the word waits and goes once somebody is there.
    CHECK_FALSE(s.Tick(true, kMegRoom, false, 100 * kSec, kFightOn));
    CHECK(s.Tick(true, kMegRoom, true, 100 * kSec + 1, kFightOn));
    s.Forget();
    CHECK(s.Idle());

    // Every fight of the game fits the bound: none is dropped, each is said.
    const auto fights = CoopSharedScenes::StoryFights();
    REQUIRE(fights.size() <= CoopSharedScenes::kSaidMax);
    for (const auto& f : fights) {
        s.Sent(std::string(f.name), kMegRoom, 200 * kSec);
        CHECK(s.TakeNotes().empty());
    }
    std::vector<std::string> said;
    for (int i = 0; i < 20; ++i) {
        if (const auto w = s.Tick(true, kMegRoom, true, 203 * kSec, kFightOn)) {
            said.push_back(w->name);
        }
    }
    CHECK(said.size() == fights.size());
    s.Forget();

    s.Sent("Never", kMegRoom, 0);
    CHECK_FALSE(s.Tick(false, kMegRoom, false, CoopSharedScenes::kRunWaitUs, kFightOn));
    CHECK_FALSE(s.Idle());
    CHECK_FALSE(s.Tick(false, kMegRoom, true, CoopSharedScenes::kRunWaitUs + 1, kFightOn));
    CHECK(s.Idle());

    s.Sent("NoPlace", std::nullopt, 0);
    CHECK_FALSE(s.Tick(true, std::nullopt, true, kRepeatUs, kFightOn));
    say = s.Tick(true, kMegRoom, true, kRepeatUs + 1, kFightOn);
    REQUIRE(say);
    CHECK(say->place == kMegRoom);
}

TEST_CASE("said again: a start with no fight is over with its event, a fight once its end flag is 1") {
    using CoopSharedScenes::kRepeatUs;
    using CoopSharedScenes::kStayUs;
    CoopSharedScenes::Sayer s;
    s.Visit("WaterTemple");
    s.Sent("Dm_WaterTemple_0020", kMegRoom, 0);
    CHECK(s.Tick(true, kMegRoom, true, kRepeatUs, kFightOn));
    CHECK_FALSE(s.Tick(false, kMegRoom, true, 2 * kRepeatUs, kFightOn));
    CHECK(s.Idle());
    // Over too when the next one starts, seen ended or not.
    s.Sent("Dm_WaterTemple_0020", kMegRoom, 0);
    s.Tick(true, kMegRoom, true, 1, kFightOn);
    s.Sent("Dm_WaterTemple_0021", kMegRoom, 10);
    const auto say = s.Tick(true, kMegRoom, true, 100 * kSec, kFightOn);
    REQUIRE(say);
    CHECK(say->name == "Dm_WaterTemple_0021");
    CHECK_FALSE(s.Tick(true, kMegRoom, true, 100 * kSec + 1, kFightOn));
    s.Forget();
    // An end that is not proven is told only while its event runs.
    s.Sent("Dm_SacredForest_0000", kMegRoom, 0);
    CHECK(s.Tick(true, kMegRoom, true, kRepeatUs, kFightOn));
    CHECK_FALSE(s.Tick(false, kMegRoom, true, 2 * kRepeatUs, kFightOn));
    CHECK(s.Idle());

    bool dead = false;
    bool read = true;
    const auto meg = [&](std::uint32_t h) {
        CHECK(h == coop::protocol::flag_hash("ForestTemple_DefeatMeg"));
        return read ? std::optional<bool>(dead) : std::nullopt;
    };
    s.Sent(kMegStart, kMegRoom, 0);
    s.Tick(true, kMegRoom, true, 1, meg);
    CHECK(s.Tick(false, kMegRoom, true, kRepeatUs, meg));
    read = false;  // not read: not said, not forgotten
    CHECK_FALSE(s.Tick(false, kMegRoom, true, kRepeatUs + kStayUs, meg));
    CHECK_FALSE(s.Idle());
    read = true;
    CHECK(s.Tick(false, kMegRoom, true, kRepeatUs + kStayUs + 1, meg));
    dead = true;
    CHECK_FALSE(s.Tick(false, kMegRoom, true, 100 * kSec, meg));
    CHECK(s.Idle());
}

TEST_CASE("a start told again to a game that came in later is held, then joined late when it comes near") {
    Joiner j;
    CHECK_FALSE(j.Next(InTemple(0, kEntrance), kNotPlayed));
    j.Heard(1, kMegStart, kTemple, kMegRoom, 0, 2);
    CHECK(j.Waiting() == 1);
    CHECK_FALSE(j.Next(InTemple(1, kEntrance), kNotPlayed));
    CHECK(Has(j.TakeNotes(), "told again"));
    for (std::uint64_t t = 6; t < 60; t += 6) {  // the next words of it change and say nothing
        j.Heard(1, kMegStart, kTemple, kMegRoom, t * kSec, 2);
        CHECK_FALSE(j.Next(InTemple(t * kSec, kEntrance), kNotPlayed));
    }
    CHECK(j.Waiting() == 1);
    CHECK(j.TakeNotes().empty());
    const auto name = j.Next(InTemple(60 * kSec, kMegRoom), kNotPlayed);
    REQUIRE(name);
    CHECK(*name == kMegStart);
    CHECK(j.LastJoinedFrom() == 1);
    CHECK(Has(j.TakeNotes(), "earlier (told again)"));
    // The join runs here as an event of ours: never sent back, and its next word is ignored.
    CHECK_FALSE(j.Ours(kMegStart, kTemple));
    j.Heard(1, kMegStart, kTemple, kMegRoom, 66 * kSec, 2);
    CHECK(j.Waiting() == 0);
    CHECK(j.TakeNotes().empty());
}

TEST_CASE("our own start of one told again is theirs, not sent, even in the frame the word came") {
    Joiner j;
    CHECK_FALSE(j.Next(InTemple(0, kMegRoom), kNotPlayed));
    j.Heard(2, kMegStart, kTemple, kMegRoom, 10, 2);
    CHECK_FALSE(j.Ours(kMegStart, kTemple));
    CHECK(Has(j.TakeNotes(), "theirs, not sent"));
    CHECK(j.Waiting() == 0);
    // One we sent ourselves: another game's word of it is nothing new.
    CHECK(j.Ours("Dm_ForestTemple_0016", kTemple));
    j.Heard(2, "Dm_ForestTemple_0016", kTemple, kMegRoom, 20, 2);
    CHECK(j.Waiting() == 0);
}

TEST_CASE("a start told again that was judged and not joined is not taken again by its next words") {
    Joiner j;
    const auto played = [](const std::string&) { return true; };
    CHECK_FALSE(j.Next(InTemple(0, kEntrance), played));
    j.Heard(1, kMegStart, kTemple, kMegRoom, 0, 2);
    CHECK_FALSE(j.Next(InTemple(1, kEntrance), played));
    CHECK(Has(j.TakeNotes(), "has it played already"));
    j.Heard(1, kMegStart, kTemple, kMegRoom, 6 * kSec, 2);
    CHECK(j.Waiting() == 0);
    CHECK(j.TakeNotes().empty());

    // Busy for 3 s while near: no second clock by the next word.
    Joiner b;
    Here busy = InTemple(0, kMegRoom);
    busy.can_start = false;
    CHECK_FALSE(b.Next(busy, kNotPlayed));
    b.Heard(1, kMegStart, kTemple, kMegRoom, 0, 2);
    CHECK_FALSE(b.Next(busy, kNotPlayed));
    CHECK(b.Waiting() == 1);
    busy.now_us = CoopSharedScenes::kJoinUs;
    CHECK_FALSE(b.Next(busy, kNotPlayed));
    CHECK(Has(b.TakeNotes(), "busy for 3 s"));
    b.Heard(1, kMegStart, kTemple, kMegRoom, 6 * kSec, 2);
    CHECK(b.Waiting() == 0);
    // But a new start of it (DUNGEON_EVENT) is judged anew, as before.
    b.Started(3, kMegStart, kTemple, kMegRoom, 9 * kSec, 2);
    CHECK(b.Next(InTemple(9 * kSec, kMegRoom), kNotPlayed));
}

TEST_CASE("a start told again is taken where the first word could not be judged") {
    // Their place was not known at the start.
    Joiner j;
    CHECK_FALSE(j.Next(InTemple(0, kEntrance), kNotPlayed));
    j.Started(1, kMegStart, kTemple, std::nullopt, 0);
    CHECK_FALSE(j.Next(InTemple(1, kEntrance), kNotPlayed));
    CHECK(Has(j.TakeNotes(), "is not known"));
    j.Heard(1, kMegStart, kTemple, kMegRoom, 2 * kSec, 2);
    CHECK_FALSE(j.Next(InTemple(2 * kSec, kEntrance), kNotPlayed));
    CHECK(j.Waiting() == 1);

    // Our Link was not there yet (a long load) for the 3 s of the first word.
    Joiner l;
    Here load = InTemple(0, kEntrance);
    load.link.reset();
    load.can_start = false;
    l.Heard(1, kMegStart, kTemple, kMegRoom, 0, 2);
    CHECK_FALSE(l.Next(load, kNotPlayed));
    load.now_us = 4 * kSec;
    CHECK_FALSE(l.Next(load, kNotPlayed));
    CHECK(l.Waiting() == 0);
    l.Heard(1, kMegStart, kTemple, kMegRoom, 6 * kSec, 2);
    CHECK_FALSE(l.Next(InTemple(6 * kSec, kEntrance), kNotPlayed));
    CHECK(l.Waiting() == 1);
}

TEST_CASE("a start and its next word make one pending start, in either order") {
    Joiner j;
    CHECK_FALSE(j.Next(InTemple(0, kEntrance), kNotPlayed));
    j.Heard(1, kMegStart, kTemple, kMegRoom, 0, 2);
    j.Started(1, kMegStart, kTemple, kMegRoom, 1, 2);
    CHECK(j.Waiting() == 1);
    Joiner k;
    CHECK_FALSE(k.Next(InTemple(0, kEntrance), kNotPlayed));
    k.Started(1, kMegStart, kTemple, kMegRoom, 0, 2);
    k.Heard(1, kMegStart, kTemple, kMegRoom, 1, 2);
    CHECK(k.Waiting() == 1);
}

TEST_CASE("past kHoldUs a start told again is held while its starter stays, and taken anew when they come back") {
    using CoopSharedScenes::kHoldUs;
    Joiner j;
    Here far = InTemple(0, kEntrance);
    far.in_scene = {1};
    j.Heard(1, kMegStart, kTemple, kMegRoom, 0, 2);
    CHECK_FALSE(j.Next(far, kNotPlayed));
    far.now_us = kHoldUs + 60 * kSec;
    CHECK_FALSE(j.Next(far, kNotPlayed));
    CHECK(j.Waiting() == 1);
    far.in_scene.clear();  // they left, or lost the connection
    far.now_us += kSec;
    CHECK_FALSE(j.Next(far, kNotPlayed));
    CHECK(j.Waiting() == 0);
    // It was only a lost connection: they are back and say it again. Held again: no second Meg.
    far.in_scene = {1};
    far.now_us += kSec;
    j.Heard(1, kMegStart, kTemple, kMegRoom, far.now_us, 2);
    CHECK_FALSE(j.Next(far, kNotPlayed));
    CHECK(j.Waiting() == 1);
    CHECK_FALSE(j.Ours(kMegStart, kTemple));
    // Really gone: our own start is a new one of ours, sent.
    Joiner g;
    far.in_scene = {1};
    far.now_us = 0;
    g.Heard(1, kMegStart, kTemple, kMegRoom, 0, 2);
    CHECK_FALSE(g.Next(far, kNotPlayed));
    far.in_scene.clear();
    far.now_us = kHoldUs + kSec;
    CHECK_FALSE(g.Next(far, kNotPlayed));
    CHECK(g.Ours(kMegStart, kTemple));
}

TEST_CASE("a scene left and entered again: the next word is held again, also one that came during the load") {
    Joiner j;
    const auto played = [](const std::string&) { return true; };
    CHECK_FALSE(j.Next(InTemple(0, kEntrance), played));
    j.Heard(1, kMegStart, kTemple, kMegRoom, 0, 2);
    CHECK_FALSE(j.Next(InTemple(1, kEntrance), played));  // passed this visit
    CHECK_FALSE(j.Next(Free(10 * kSec, {}, "SacredForestMeadow"), kNotPlayed));
    j.Heard(1, kMegStart, kTemple, kMegRoom, 11 * kSec, 2);  // the server has us there already
    CHECK_FALSE(j.Next(Free(11 * kSec, {}, "SacredForestMeadow"), kNotPlayed));
    CHECK_FALSE(j.Next(InTemple(12 * kSec, kEntrance), kNotPlayed));
    CHECK(j.Waiting() == 1);
}

TEST_CASE("a word of a name that is no shared story start is nothing") {
    Joiner j;
    CHECK_FALSE(j.Next(InTemple(0, kEntrance), kNotPlayed));
    j.Heard(1, "InsideTheDekuTree_Gimmick_RoomD_PlatformUp", kTemple, kMegRoom, 0, 2);
    j.Heard(1, "Dm_ForestTemple_0005", kTemple, kMegRoom, 0, 2);  // each game's own (the twisted corridor)
    j.Heard(1, "Nothing", kTemple, kMegRoom, 0, 2);
    CHECK(j.Waiting() == 0);
    CHECK(j.TakeNotes().empty());
}

// The end of what a start left (review of f456578dd): over, it is neither held nor joined.
TEST_CASE("the review's two runs: a newcomer long after the scenes is asked for nothing") {
    struct Run {
        const char* scene;
        const char* first;
        const char* second;
    };
    for (const Run& run : {Run{"WaterTemple", "Dm_WaterTemple_0020", "Dm_WaterTemple_0022"},
                           Run{"ForestTemple", "Dm_ForestTemple_0015", "Dm_ForestTemple_0016"}}) {
        CAPTURE(run.scene);
        CoopSharedScenes::Sayer a;
        Joiner b;
        a.Visit(run.scene);
        const std::uint64_t enters = 1200 * kSec;
        for (std::uint64_t t = 0; t < enters + 120 * kSec; t += kSec / 10) {
            if (t == 0 || t == 600 * kSec) {
                a.Sent(t == 0 ? run.first : run.second, kMegRoom, t);
            }
            const bool running = t % (600 * kSec) < 20 * kSec && t < enters;  // each event 20 s
            const auto say = a.Tick(running, kMegRoom, true, t, kFightOver);   // (Meg died long ago)
            if (t < enters) {
                continue;
            }
            CHECK_FALSE(say);
            if (say) {
                b.Heard(1, say->name, run.scene, say->place, t, 2);
            }
            Here here = InTemple(t, kMegRoom);
            here.scene = run.scene;
            here.in_scene = {1};
            CHECK_FALSE(b.Next(here, kNotPlayed, kFightOver));
        }
    }
}

TEST_CASE("Meg alive is still joined late, long after her cutscene ended") {
    CoopSharedScenes::Sayer a;
    Joiner b;
    a.Visit(kTemple);
    a.Sent(kMegStart, kMegRoom, 0);
    CHECK_FALSE(a.Tick(true, kMegRoom, true, 1, kFightOn));
    std::optional<std::string> name;
    for (std::uint64_t t = 300 * kSec; t < 310 * kSec && !name; t += kSec / 10) {
        if (const auto say = a.Tick(false, kMegRoom, true, t, kFightOn)) {
            b.Heard(1, say->name, kTemple, say->place, t, 2);
        }
        Here here = InTemple(t, kMegRoom);
        here.in_scene = {1};
        name = b.Next(here, kNotPlayed, kFightOn);
    }
    REQUIRE(name);
    CHECK(*name == kMegStart);
}

TEST_CASE("Meg killed while we hold her start: dropped, told late or held from the start, and not taken again") {
    for (const bool late : {true, false}) {
        CAPTURE(late);
        Joiner j;
        Here far = InTemple(0, kEntrance);
        far.in_scene = {1};
        CHECK_FALSE(j.Next(far, kNotPlayed, kFightOn));
        if (late) {
            j.Heard(1, kMegStart, kTemple, kMegRoom, 0, 2);
        } else {
            j.Started(1, kMegStart, kTemple, kMegRoom, 0, 2);
        }
        CHECK_FALSE(j.Next(far, kNotPlayed, kFightOn));
        // Her cutscene ended and nobody says it for a while: her fight goes on, so it is still held.
        j.Ended(1, CoopSharedScenes::EndHash(kMegStart));
        far.now_us = 200 * kSec;
        CHECK_FALSE(j.Next(far, kNotPlayed, kFightOn));
        CHECK(j.Waiting() == 1);
        // A flag that cannot be read ends nothing.
        CHECK_FALSE(j.Next(far, kNotPlayed, [](std::uint32_t) { return std::optional<bool>(); }));
        CHECK(j.Waiting() == 1);
        j.TakeNotes();
        CHECK_FALSE(j.Next(far, kNotPlayed, kFightOver));
        CHECK(j.Waiting() == 0);
        CHECK(Has(j.TakeNotes(), "the fight it started is over"));
        j.Heard(1, kMegStart, kTemple, kMegRoom, 201 * kSec, 2);  // a word sent before their flag was set
        CHECK(j.Waiting() == 0);
        CHECK_FALSE(j.Next(InTemple(202 * kSec, kMegRoom), kNotPlayed, kFightOver));
    }
}

TEST_CASE("a held start with no fight is dropped when its starter's event ends") {
    const std::string water = "Dm_WaterTemple_0020";
    Joiner j;
    Here far = InTemple(0, kEntrance);
    far.scene = "WaterTemple";
    far.in_scene = {1, 2};
    CHECK_FALSE(j.Next(far, kNotPlayed, kFightOn));
    j.Started(1, water, far.scene, kMegRoom, 0, 2);
    CHECK_FALSE(j.Next(far, kNotPlayed, kFightOn));
    j.Ended(2, CoopSharedScenes::EndHash(water));                  // another player's end
    j.Ended(1, CoopSharedScenes::EndHash("Dm_WaterTemple_0021"));  // the end of another scene
    CHECK_FALSE(j.Next(far, kNotPlayed, kFightOn));
    CHECK(j.Waiting() == 1);
    j.Ended(1, CoopSharedScenes::EndHash(water));
    // A load judges nothing; the scene does.
    Here load = far;
    load.scene.clear();
    CHECK_FALSE(j.Next(load, kNotPlayed, kFightOn));
    CHECK(j.Waiting() == 1);
    CHECK_FALSE(j.Next(far, kNotPlayed, kFightOn));
    CHECK(j.Waiting() == 0);
    CHECK(Has(j.TakeNotes(), "it is over in their game"));
    // Our own start of it is then a new one of ours.
    CHECK(j.Ours(water, "WaterTemple"));

    // Started once more by the same player before we looked: that one runs.
    Joiner k;
    CHECK_FALSE(k.Next(far, kNotPlayed, kFightOn));
    k.Started(1, water, far.scene, kMegRoom, 0, 2);
    CHECK_FALSE(k.Next(far, kNotPlayed, kFightOn));
    k.Ended(1, CoopSharedScenes::EndHash(water));
    k.Started(1, water, far.scene, kMegRoom, 10, 2);
    CHECK_FALSE(k.Next(far, kNotPlayed, kFightOn));
    CHECK(k.Waiting() == 1);

    // A fresh start near us is played though its short event ended before our game was free: as before.
    Joiner n;
    Here near = far;
    near.link = kMegRoom;
    near.room = 2;
    near.can_start = false;
    CHECK_FALSE(n.Next(near, kNotPlayed, kFightOn));
    n.Started(1, water, near.scene, kMegRoom, 0, 2);
    n.Ended(1, CoopSharedScenes::EndHash(water));
    CHECK_FALSE(n.Next(near, kNotPlayed, kFightOn));
    near.can_start = true;
    near.now_us = kSec;
    CHECK(n.Next(near, kNotPlayed, kFightOn));
}

TEST_CASE("the silence after a start's words ends it where the STORY_END was lost, and a new word brings it back") {
    using CoopSceneHold::kSilentUs;
    const std::string water = "Dm_WaterTemple_0020";
    Joiner j;
    Here far = InTemple(0, kEntrance);
    far.scene = "WaterTemple";
    far.in_scene = {1};
    CHECK_FALSE(j.Next(far, kNotPlayed, kFightOn));
    j.Heard(1, water, far.scene, kMegRoom, 0, 2);
    CHECK_FALSE(j.Next(far, kNotPlayed, kFightOn));
    j.Heard(1, water, far.scene, kMegRoom, 2 * kSec, 2);
    far.now_us = 2 * kSec + kSilentUs - 1;
    CHECK_FALSE(j.Next(far, kNotPlayed, kFightOn));
    CHECK(j.Waiting() == 1);
    far.now_us += 1;
    CHECK_FALSE(j.Next(far, kNotPlayed, kFightOn));
    CHECK(j.Waiting() == 0);
    j.Heard(1, water, far.scene, kMegRoom, far.now_us, 2);  // only their connection was slow: it runs
    CHECK_FALSE(j.Next(far, kNotPlayed, kFightOn));
    CHECK(j.Waiting() == 1);

    // A starter on an older build says no word again: its silence means nothing.
    Joiner o;
    far.now_us = 0;
    CHECK_FALSE(o.Next(far, kNotPlayed, kFightOn));
    o.Started(1, water, far.scene, kMegRoom, 0, 2);
    CHECK_FALSE(o.Next(far, kNotPlayed, kFightOn));
    far.now_us = 100 * kSec;
    CHECK_FALSE(o.Next(far, kNotPlayed, kFightOn));
    CHECK(o.Waiting() == 1);
}

TEST_CASE("a start whose end is not proven is held as before, but a late word of it ends with its event") {
    const std::string moblin = "Dm_SacredForest_0000";
    REQUIRE(CoopSharedScenes::EndNotProven(moblin));
    Here far = Free(0, kEntrance, "SacredForestMeadow");
    far.in_scene = {1};
    Joiner held;
    CHECK_FALSE(held.Next(far, kNotPlayed, kFightOn));
    held.Started(1, moblin, far.scene, kMegRoom, 0);
    CHECK_FALSE(held.Next(far, kNotPlayed, kFightOn));
    held.Ended(1, CoopSharedScenes::EndHash(moblin));
    CHECK_FALSE(held.Next(far, kNotPlayed, kFightOn));
    CHECK(held.Waiting() == 1);
    Joiner late;
    CHECK_FALSE(late.Next(far, kNotPlayed, kFightOn));
    late.Heard(1, moblin, far.scene, kMegRoom, 0);
    late.Ended(1, CoopSharedScenes::EndHash(moblin));
    CHECK_FALSE(late.Next(far, kNotPlayed, kFightOn));
    CHECK(late.Waiting() == 0);
}

TEST_CASE("every fight is a shared start that ends by a shared saved flag") {
    for (const auto& f : CoopSharedScenes::StoryFights()) {
        CAPTURE(f.name);
        CHECK(CoopSharedScenes::IsStory(f.name));
        CHECK(CoopSharedScenes::Askable(f.name));
        CHECK_FALSE(CoopSharedScenes::EndNotProven(f.name));
        CHECK(CoopSharedScenes::FightOf(f.name) == &f);
        CHECK(f.end == coop::protocol::flag_hash(f.flag));
    }
    CHECK(CoopSharedScenes::FightOf("Dm_WaterTemple_0020") == nullptr);
}

TEST_CASE("a sister who comes by a shared flag, and Amy's puzzle, are over with their event: never played late") {
    // Beth 0011/0021/0022, Joelle 0012/0031/0032, Meg out of her painting 0017: the shared _Generate flag makes her in
    // a late game, where her painting and its performer are gone. Amy 0013 puts her puzzle's blocks back.
    for (const std::string name : {"Dm_ForestTemple_0011", "Dm_ForestTemple_0012", "Dm_ForestTemple_0013",
                                   "Dm_ForestTemple_0017", "Dm_ForestTemple_0021", "Dm_ForestTemple_0022",
                                   "Dm_ForestTemple_0031", "Dm_ForestTemple_0032"}) {
        CAPTURE(name);
        CHECK(CoopSharedScenes::FightOf(name) == nullptr);
        CHECK_FALSE(CoopSharedScenes::EndNotProven(name));
        CoopSharedScenes::Sayer a;
        a.Visit(kTemple);
        a.Sent(name, kMegRoom, 0);
        CHECK(a.Tick(true, kMegRoom, true, 2 * kSec, kFightOn));
        CHECK_FALSE(a.Tick(false, kMegRoom, true, 60 * kSec, kFightOn));
        for (const bool late : {true, false}) {
            Joiner j;
            Here far = InTemple(0, kEntrance);
            far.in_scene = {1};
            CHECK_FALSE(j.Next(far, kNotPlayed, kFightOn));
            if (late) {
                j.Heard(1, name, kTemple, kMegRoom, 0, 2);
            } else {
                j.Started(1, name, kTemple, kMegRoom, 0, 2);
            }
            CHECK_FALSE(j.Next(far, kNotPlayed, kFightOn));
            j.Ended(1, CoopSharedScenes::EndHash(name));
            CHECK_FALSE(j.Next(InTemple(20 * kSec, kMegRoom), kNotPlayed, kFightOn));
            CHECK(j.Waiting() == 0);
        }
    }
}

// boss-story-leavers: the starter of a fight left the scene; the fight is still on.
TEST_CASE("said on: a game that joined a fight's start says it once its starter is silent, one game only") {
    using CoopSharedScenes::kStayUs;
    using CoopSharedScenes::Sayer;
    for (const auto& fight : CoopSharedScenes::StoryFights()) {
        const std::string name(fight.name);
        CAPTURE(name);
        Sayer two, three;
        std::uint8_t number = 2;
        for (Sayer* s : {&two, &three}) {
            s->Visit(kTemple);
            s->Self(number++);
            s->Joined(name, 1, kMegRoom, 0);
        }
        unsigned said_two = 0, said_three = 0;
        const auto run = [&](std::uint64_t from, std::uint64_t to, bool starter_here, bool two_here) {
            for (std::uint64_t t = from; t < to; t += kSec / 10) {
                if (starter_here && t % kStayUs == 0) {
                    two.Heard(name, kTemple, t);
                    three.Heard(name, kTemple, t);
                }
                const bool running = t < 20 * kSec;
                if (two_here) {
                    if (const auto say = two.Tick(running, kMegRoom, true, t, kFightOn)) {
                        ++said_two;
                        CHECK(say->name == name);
                        CHECK(say->place == kMegRoom);
                        three.Heard(name, kTemple, t);
                    }
                }
                if (const auto say = three.Tick(running, kMegRoom, true, t, kFightOn)) {
                    ++said_three;
                    two.Heard(name, kTemple, t);
                }
            }
        };
        run(0, 60 * kSec, true, true);
        CHECK(said_two == 0);
        CHECK(said_three == 0);
        run(60 * kSec, 120 * kSec, false, true);  // player 1 left: player 2 says it, player 3 hears that
        CHECK(said_two >= 8);
        CHECK(said_three == 0);
        run(120 * kSec, 150 * kSec, false, false);  // player 2 left too
        CHECK(said_three >= 3);
        CHECK_FALSE(three.Tick(false, kMegRoom, true, 200 * kSec, kFightOver));
        CHECK(three.Idle());
    }
}

TEST_CASE("said on: not a start that is over with its event, not our own, none after a scene change") {
    CoopSharedScenes::Sayer s;
    s.Visit(kTemple);
    s.Self(2);
    s.Joined("Dm_ForestTemple_0016", 1, kMegRoom, 0);
    s.Joined("Dm_SacredForest_0000", 1, kMegRoom, 0);  // its end is not proven
    CHECK(s.Idle());
    // Our own start is never made silent by another game's word.
    s.Sent(kMegStart, kMegRoom, 0);
    s.Joined(kMegStart, 1, kMegRoom, 0);
    s.Heard(kMegStart, kTemple, 1);
    CHECK(s.Tick(true, kMegRoom, true, CoopSharedScenes::kRepeatUs, kFightOn));
    s.Visit("SacredForestMeadow");
    CHECK(s.Idle());
}

TEST_CASE("said on: whose start runs here is known, joined or held and then ours, a new sayer keeps it held") {
    Joiner j;
    CHECK_FALSE(j.JoinedFrom(kMegStart));
    j.Started(1, kMegStart, kTemple, kMegRoom, 0, 2);
    CHECK(j.Next(InTemple(0, kMegRoom), kNotPlayed));
    CHECK(j.JoinedFrom(kMegStart) == std::optional<std::uint8_t>(1));

    Joiner k;
    CHECK_FALSE(k.Next(InTemple(0, kEntrance), kNotPlayed));
    k.Heard(1, kMegStart, kTemple, kMegRoom, 0, 2);
    CHECK_FALSE(k.Next(InTemple(1, kEntrance), kNotPlayed));
    k.Heard(3, kMegStart, kTemple, kMegRoom, 10 * kSec, 2);  // player 1 left, player 3 says it on
    Here far = InTemple(CoopSharedScenes::kHoldUs + kSec, kEntrance);
    far.in_scene = {3};
    CHECK_FALSE(k.Next(far, kNotPlayed));
    CHECK(k.Waiting() == 1);
    CHECK_FALSE(k.Ours(kMegStart, kTemple));
    CHECK(k.JoinedFrom(kMegStart) == std::optional<std::uint8_t>(3));

    Joiner own;
    CHECK(own.Ours(kMegStart, kTemple));
    CHECK_FALSE(own.JoinedFrom(kMegStart));
}
