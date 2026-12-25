// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <ostream>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "coop_boss_beaten.h"
#include "coop_boss_scenes.h"

namespace proto = coop::protocol;
using CoopBossScenes::Actions;
using CoopBossScenes::Director;
using CoopBossScenes::Local;
using CoopBossScenes::Request;
using CoopBossScenes::Vec;
using Phase = CoopBossScenes::Director::Phase;

namespace {

constexpr std::uint8_t kGohma = 0;
constexpr std::uint8_t kGanondorf = 8;
const std::string kDeku = "InsideTheDekuTree";
// Gohma's room: centre (7.5, 67.2), radius 37, heights 43 to 63.
const Vec kInRoom{7.5f, 50.0f, 67.2f};
const Vec kBeforeDoor{7.5f + 44.0f, 50.0f, 67.2f};  // outside the circle, inside the antechamber
const Vec kFar{7.5f + 80.0f, 50.0f, 67.2f};         // elsewhere in the dungeon

Local At(const Vec& p, std::uint8_t self, bool event = false, std::string scene = kDeku) {
    Local l;
    l.scene = std::move(scene);
    l.position = p;
    l.self = self;
    l.event = event;
    return l;
}

// fix-gohma-no-drop-0152: the boss in this game is known to be another player's (a joiner is played Gohma's own flow,
// her drop, only on such a body).
Local Copy(Local l) {
    l.boss_ours = false;
    return l;
}

proto::BossScene Scene(std::uint8_t from, std::uint8_t boss, proto::BossSceneKind kind, const Vec& at,
                       std::string scene = kDeku) {
    return proto::BossScene{from, std::move(scene), boss, kind, {at.x, at.y, at.z}};
}

std::vector<Request> Took(const char* name) {
    return {Request{name, true}};
}

} // namespace

TEST_CASE("boss scenes: ten bosses, every intro and death event known, no mini-boss") {
    CHECK(CoopBossScenes::Bosses().size() == 13);  // and three mid-fight stage changes (their own case)
    std::set<std::string_view> names;
    for (const auto& b : CoopBossScenes::Bosses().first(10)) {
        names.insert(b.intro);
        names.insert(b.outro);
        if (b.room >= 0) {
            const auto* room = CoopBoss::RoomByIndex(static_cast<std::uint8_t>(b.room));
            REQUIRE(room != nullptr);
            CHECK(room->intro == b.intro);
            CHECK(room->outro == b.outro);
        }
    }
    CHECK(names.size() == 20);
    CHECK(CoopBossScenes::OfEvent("Dm_FinalBattle_BossOut") == std::pair{std::uint8_t{9}, CoopBossScenes::Kind::outro});
    CHECK_FALSE(CoopBossScenes::OfEvent("Dm_Deku_BossIn_Effect"));  // a sub-flow, not the event
    CHECK_FALSE(CoopBossScenes::OfEvent("Dm_FinalBattle_0005"));
}

TEST_CASE("boss scenes: the area is the boss room and the room before its door") {
    const auto& gohma = CoopBossScenes::Bosses()[kGohma];
    CHECK(CoopBossScenes::InArea(gohma, kDeku, std::nullopt, kDeku, kInRoom));
    CHECK(CoopBossScenes::InRoom(gohma, kDeku, std::nullopt, kDeku, kInRoom));
    CHECK(CoopBossScenes::InArea(gohma, kDeku, std::nullopt, kDeku, kBeforeDoor));
    CHECK_FALSE(CoopBossScenes::InRoom(gohma, kDeku, std::nullopt, kDeku, kBeforeDoor));
    CHECK_FALSE(CoopBossScenes::InArea(gohma, kDeku, std::nullopt, kDeku, kFar));
    CHECK_FALSE(CoopBossScenes::InArea(gohma, kDeku, std::nullopt, kDeku, Vec{7.5f, 20.0f, 67.2f}));  // a floor below
    CHECK_FALSE(CoopBossScenes::InArea(gohma, kDeku, std::nullopt, "KokiriForest", kInRoom));
    // No room in the table (Ganondorf): the starter's scene, near the starter.
    const auto& ganondorf = CoopBossScenes::Bosses()[kGanondorf];
    const Vec starter{0.0f, 100.0f, 0.0f};
    CHECK(CoopBossScenes::InArea(ganondorf, "InsideGanonCastle", starter, "InsideGanonCastle", Vec{20.0f, 100.0f, 0.0f}));
    CHECK_FALSE(
        CoopBossScenes::InArea(ganondorf, "InsideGanonCastle", starter, "InsideGanonCastle", Vec{40.0f, 100.0f, 0.0f}));
    CHECK_FALSE(CoopBossScenes::InArea(ganondorf, "InsideGanonCastle", std::nullopt, "InsideGanonCastle", starter));
}

TEST_CASE("boss scenes: the first game's intro plays in every game of the area, not far away") {
    Director a, b, c;
    // A's game takes the intro: it is the starter.
    Actions out = a.Tick(At(kInRoom, 1, true), Took("Dm_Deku_BossIn"), 1'000'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
    CHECK(a.phase(kGohma) == Phase::intro);
    CHECK(a.starter(kGohma) == 1);
    proto::BossScene start = out.send[0];
    start.player_number = 1;  // as the server relays it

    // B stands before the door: moved into the room, whose own door event plays it (fix-gohma-second-in-0152).
    b.Receive(start);
    out = b.Tick(Copy(At(kBeforeDoor, 2)), {}, 1'100'000);
    CHECK_FALSE(out.play);
    REQUIRE(out.move_to);
    CHECK(CoopBossScenes::InRoom(CoopBossScenes::Bosses()[kGohma], kDeku, std::nullopt, kDeku, *out.move_to));
    CHECK(out.chat.empty());
    CHECK(b.starter(kGohma) == 1);

    // C is elsewhere in the dungeon: no cutscene, no move, one chat line.
    c.Receive(start);
    out = c.Tick(At(kFar, 3), {}, 1'100'000);
    CHECK_FALSE(out.play);
    CHECK_FALSE(out.move_to);
    REQUIRE(out.chat.size() == 1);
    CHECK(out.chat[0].player == 1);
    CHECK(out.chat[0].text == "entered the boss room of Queen Gohma");
    c.Receive(start);
    CHECK(c.Tick(At(kFar, 3), {}, 1'200'000).chat.empty());  // once
}

TEST_CASE("boss scenes: every intro ends when the starter's ends, one skipping alone waits") {
    Director a, b;
    proto::BossScene start = a.Tick(At(kInRoom, 1, true), Took("Dm_Deku_BossIn"), 1'000'000).send.at(0);
    start.player_number = 1;
    b.Receive(start);
    CHECK_FALSE(b.Tick(Copy(At(kInRoom, 2)), {}, 1'100'000).play);
    b.Tick(At(kInRoom, 2, true), Took("Dm_Deku_BossIn"), 1'200'000);  // B's own door event

    SUBCASE("the starter ends first: the fight is on, B's door event ends by itself (Volvagia's is skipped, below)") {
        Actions out = a.Tick(At(kInRoom, 1, false), {}, 20'000'000);
        REQUIRE(out.send.size() == 1);
        proto::BossScene end = out.send[0];
        CHECK(end.kind == proto::BossSceneKind::intro_end);
        end.player_number = 1;
        b.Receive(end);
        out = b.Tick(At(kInRoom, 2, true), {}, 20'100'000);
        CHECK_FALSE(out.skip);
        CHECK(b.phase(kGohma) == Phase::fight);
        CHECK_FALSE(b.Tick(At(kInRoom, 2, true), {}, 20'700'000).skip);
    }
    SUBCASE("B skips alone: nothing is sent, B waits for the starter's") {
        Actions out = b.Tick(At(kInRoom, 2, false), {}, 5'000'000);
        CHECK(out.send.empty());
        CHECK(b.phase(kGohma) == Phase::intro);
        CHECK_FALSE(a.Tick(At(kInRoom, 1, true), {}, 5'100'000).skip);  // A's intro goes on
    }
}

TEST_CASE("boss scenes: two games starting together agree on the lower number") {
    Director a, b;
    proto::BossScene sa = a.Tick(At(kInRoom, 1, true), Took("Dm_Deku_BossIn"), 1'000'000).send.at(0);
    proto::BossScene sb = b.Tick(At(kInRoom, 2, true), Took("Dm_Deku_BossIn"), 1'000'000).send.at(0);
    sa.player_number = 1;
    sb.player_number = 2;
    a.Receive(sb);
    b.Receive(sa);
    a.Tick(At(kInRoom, 1, true), {}, 1'100'000);
    b.Tick(At(kInRoom, 2, true), {}, 1'100'000);
    CHECK(a.starter(kGohma) == 1);
    CHECK(b.starter(kGohma) == 1);
    // B's own end sends nothing: only the starter's ends it.
    CHECK(b.Tick(At(kInRoom, 2, false), {}, 3'000'000).send.empty());
    CHECK(a.Tick(At(kInRoom, 1, false), {}, 3'000'000).send.size() == 1);
}

TEST_CASE("boss scenes: a late arrival goes straight into the fight") {
    Director b;
    proto::BossScene start = Scene(1, kGohma, proto::BossSceneKind::intro_start, kInRoom);
    proto::BossScene end = Scene(1, kGohma, proto::BossSceneKind::intro_end, kInRoom);
    b.Receive(start);
    b.Tick(At(kFar, 2), {}, 1'000'000);  // far: not played
    b.Receive(end);
    b.Tick(At(kFar, 2), {}, 20'000'000);
    CHECK(b.phase(kGohma) == Phase::fight);

    SUBCASE("walks in: its own door event plays out, nothing sent") {
        Actions out = b.Tick(At(kInRoom, 2, true), Took("Dm_Deku_BossIn"), 30'000'000);
        CHECK_FALSE(out.skip);
        CHECK(out.send.empty());
    }
    SUBCASE("stands before the door: moved in, a few tries") {
        Actions out = b.Tick(At(kBeforeDoor, 2), {}, 30'000'000);
        CHECK(out.move_to);
        CHECK_FALSE(b.Tick(At(kBeforeDoor, 2), {}, 31'000'000).move_to);
        CHECK(b.Tick(At(kBeforeDoor, 2), {}, 33'100'000).move_to);
        CHECK(b.Tick(At(kBeforeDoor, 2), {}, 36'200'000).move_to);
        CHECK_FALSE(b.Tick(At(kBeforeDoor, 2), {}, 39'300'000).move_to);  // 3 tries
    }
    SUBCASE("a game that never heard the start: told the fight is on") {
        Director late;
        proto::BossScene own = late.Tick(At(kInRoom, 3, true), Took("Dm_Deku_BossIn"), 30'000'000).send.at(0);
        own.player_number = 3;
        b.Receive(own);
        Actions out = b.Tick(At(kInRoom, 2), {}, 30'100'000);
        REQUIRE(out.send.size() == 1);
        proto::BossScene told = out.send[0];
        CHECK(told.kind == proto::BossSceneKind::intro_end);
        told.player_number = 2;
        late.Receive(told);
        CHECK_FALSE(late.Tick(At(kInRoom, 3, true), {}, 30'200'000).skip);
        CHECK(late.phase(kGohma) == Phase::fight);
    }
}

TEST_CASE("boss scenes: the starter leaving during the intro blocks nobody") {
    Director b;
    b.Receive(Scene(1, kGohma, proto::BossSceneKind::intro_start, kInRoom));
    b.Tick(At(kInRoom, 2), {}, 1'000'000);
    b.Tick(At(kInRoom, 2, true), Took("Dm_Deku_BossIn"), 1'100'000);
    SUBCASE("left") {
        b.Receive(proto::PlayerLeft{1, proto::LeaveReason::timed_out});
        Actions out = b.Tick(At(kInRoom, 2, true), {}, 2'000'000);
        CHECK(b.phase(kGohma) == Phase::fight);
        CHECK_FALSE(out.skip);  // ours plays to its own end
        CHECK(b.Tick(At(kInRoom, 2, false), {}, 9'000'000).send.empty());
    }
    SUBCASE("no end ever heard") {
        b.Tick(At(kInRoom, 2, false), {}, 10'000'000);
        CHECK(b.phase(kGohma) == Phase::intro);
        b.Tick(At(kInRoom, 2, false), {}, 1'000'000 + Director::kIntroMaxUs);
        CHECK(b.phase(kGohma) == Phase::fight);
    }
    SUBCASE("reset on a disconnect") {
        b.Reset();
        CHECK(b.phase(kGohma) == Phase::none);
    }
}

TEST_CASE("boss scenes: the death plays in the area, outside only a chat line") {
    Director a, b, c;
    proto::BossScene death = a.Tick(At(kInRoom, 1, true), Took("Dm_Deku_BossOut"), 100'000'000).send.at(0);
    CHECK(death.kind == proto::BossSceneKind::outro_start);
    death.player_number = 1;
    b.Receive(death);
    Actions out = b.Tick(At(kInRoom, 2), {}, 100'100'000);
    CHECK(out.play == std::optional<std::string>("Dm_Deku_BossOut"));
    c.Receive(death);
    out = c.Tick(At(kFar, 3), {}, 100'100'000);
    CHECK_FALSE(out.play);
    REQUIRE(out.chat.size() == 1);
    CHECK(out.chat[0].text == "beat Queen Gohma");
    // B's game takes it (our ask), then it ends: done. bsc-scenes-ledger: B says its own end too (the server's
    // ledger counts who played the death), though A started it.
    b.Tick(At(kInRoom, 2, true), Took("Dm_Deku_BossOut"), 100'200'000);
    CHECK(b.OutroRan(kGohma));
    CHECK_FALSE(b.IntroRan(kGohma));
    out = b.Tick(At(kInRoom, 2, false), {}, 110'000'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::outro_end);
    CHECK(b.phase(kGohma) == Phase::done);
    CHECK_FALSE(c.OutroRan(kGohma));  // outside the area: it never ran
    // B's end reaches A while A's own death still plays: A's is not cut short.
    proto::BossScene b_end = out.send[0];
    b_end.player_number = 2;
    a.Receive(b_end);
    a.Tick(At(kInRoom, 1, true), {}, 110'100'000);
    CHECK(a.phase(kGohma) == Phase::outro);
    out = a.Tick(At(kInRoom, 1, false), {}, 120'000'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::outro_end);
    // A game whose own boss dies the same moment plays its own; it starts nothing new.
    Director d;
    d.Receive(death);
    d.Tick(At(kInRoom, 4), {}, 100'100'000);
    CHECK(d.Tick(At(kInRoom, 4, true), Took("Dm_Deku_BossOut"), 100'150'000).send.empty());
}

TEST_CASE("boss scenes: the settings a boss's own logic asks start its intro and death (Gohma on Longshot)") {
    // 0.11 run (deku-test-b): Gohma's logic asked InsideTheDekuTree_BossAppear, whose flow plays Dm_Deku_BossIn as
    // a sub-event the request wrap never sees; the intro was not shared.
    CHECK(CoopBossScenes::OfEvent("InsideTheDekuTree_BossAppear") ==
          std::optional(std::pair{kGohma, CoopBossScenes::Kind::intro}));
    CHECK(CoopBossScenes::OfEvent("InsideTheDekuTree_BossDie") ==
          std::optional(std::pair{kGohma, CoopBossScenes::Kind::outro}));
    CHECK(CoopBossScenes::OfEvent("InsideTheDekuTree_BossDie_DreamWorld") ==
          std::optional(std::pair{kGohma, CoopBossScenes::Kind::outro}));
    CHECK(CoopBossScenes::OfEvent("SageOfFire_DefeatBoss") ==
          std::optional(std::pair{std::uint8_t{4}, CoopBossScenes::Kind::outro}));
    CHECK(CoopBossScenes::OfEvent("InsideGanonCastle_Dungeon_BossDie_2") ==
          std::optional(std::pair{std::uint8_t{9}, CoopBossScenes::Kind::outro}));
    // Mid-fight: never Ganon's death; its own stage change (shared as an intro of its own, entry 11).
    CHECK(CoopBossScenes::OfEvent("InsideGanonCastle_Dungeon_Boss_GetMasterSword") ==
          std::optional(std::pair{std::uint8_t{11}, CoopBossScenes::Kind::intro}));
    CHECK(CoopBossScenes::OfEvent("InsideGanonCastle_Dungeon_BossBind0") ==
          std::optional(std::pair{std::uint8_t{12}, CoopBossScenes::Kind::intro}));
    CHECK_FALSE(CoopBossScenes::OfEvent(""));

    Director a, b;
    Actions out = a.Tick(At(kInRoom, 1, true), Took("InsideTheDekuTree_BossAppear"), 1'000'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
    REQUIRE_FALSE(out.log.empty());
    CHECK(out.log.back() == "Dm_Deku_BossIn: our game started it: the others in the area play it too (asked as "
                            "InsideTheDekuTree_BossAppear)");
    proto::BossScene start = out.send[0];
    start.player_number = 1;
    b.Receive(start);
    // Neither the setting that would run the fight's start again nor its flow is asked of the joiner: its own door's
    // event plays the flow (fix-gohma-second-in-0152).
    CHECK_FALSE(b.Tick(Copy(At(kBeforeDoor, 2)), {}, 1'100'000).play);

    out = a.Tick(At(kInRoom, 1, true), Took("InsideTheDekuTree_BossDie"), 100'000'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::outro_start);
    proto::BossScene death = out.send[0];
    death.player_number = 1;
    b.Receive(death);
    CHECK(b.Tick(At(kInRoom, 2), {}, 100'100'000).play == std::optional<std::string>("Dm_Deku_BossOut"));
}

TEST_CASE("boss scenes: our intro or death seen with no name starts a fresh intro, never a leftover") {
    // 0.11 run 4 (boss-intro): Gohma's game asked only InsideTheDekuTree_BossArea_ShutIn; the older rules' own
    // reading of our event in the boss room names it instead.
    const auto searched = [](const char* name) { return std::vector<Request>{Request{name, true, true}}; };
    Director a;
    Actions out = a.Tick(At(kInRoom, 1, true), searched("Dm_Deku_BossIn"), 1'000'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
    CHECK(a.phase(kGohma) == Phase::intro);
    // Found again later in the fight (a name left in the session): nothing, no skip.
    a.Tick(At(kInRoom, 1, false), {}, 30'000'000);
    REQUIRE(a.phase(kGohma) == Phase::fight);
    out = a.Tick(At(kInRoom, 1, true), searched("Dm_Deku_BossIn"), 40'000'000);
    CHECK(out.send.empty());
    CHECK_FALSE(out.skip);
    // The death found by the search: shared once.
    const auto owner = [](Local l) {
        l.boss_ours = true;
        return l;
    };
    out = a.Tick(owner(At(kInRoom, 1, true)), searched("Dm_Deku_BossOut"), 100'000'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::outro_start);
    out = a.Tick(owner(At(kInRoom, 1, true)), searched("Dm_Deku_BossOut"), 100'500'000);
    CHECK(out.send.empty());
    // Beaten: a leftover intro starts nothing.
    a.Tick(At(kInRoom, 1, false), {}, 130'000'000);
    CHECK(a.Tick(At(kInRoom, 1, true), searched("Dm_Deku_BossIn"), 140'000'000).send.empty());
    // Another scene: nothing.
    Director c;
    CHECK(c.Tick(At(kInRoom, 3, true, "KokiriForest"), searched("Dm_Deku_BossIn"), 1'000'000).send.empty());
    CHECK(c.phase(kGohma) == Phase::none);
}

TEST_CASE("boss scenes: another's death is asked as the boss's own death setting in its dungeon (report 88)") {
    // The setting's flow entry moves our quest on (Get_StoneOfForest DefeatBoss, GoToWarpPoint): the room makes
    // the blue warp in our game too. The death flow alone moved nothing, so a guest's warp did nothing.
    proto::BossScene death = Scene(1, kGohma, proto::BossSceneKind::outro_start, kInRoom);
    const auto with_boss = [](Local l) {
        l.boss_ours = false;  // our walk has the boss (a copy)
        return l;
    };
    SUBCASE("asked as the setting, taken: played with the owner's, no fallback") {
        Director b;
        b.Receive(death);
        CHECK(b.Tick(with_boss(At(kInRoom, 2)), {}, 1'000'000).play == std::optional<std::string>("InsideTheDekuTree_BossDie"));
        Actions out = b.Tick(with_boss(At(kInRoom, 2, true)), Took("InsideTheDekuTree_BossDie"), 1'100'000);
        CHECK_FALSE(out.play);
        CHECK(out.send.empty());  // player 1 started it
        CHECK(b.phase(kGohma) == Phase::outro);
    }
    SUBCASE("our copy lives at the death: the setting waits for it to die (report 105, review boss-0113)") {
        // The real order: the owner's outro_start comes while our copy is held alive (life 1); the glue's
        // SetDying releases it only after this Tick, so the copy can read dead on a later tick at the earliest.
        const auto alive = [&with_boss](Local l, std::optional<bool> lives) {
            l = with_boss(l);
            l.boss_alive = lives;
            return l;
        };
        const auto said = [](const Actions& out, const char* text) {
            return std::any_of(out.log.begin(), out.log.end(),
                               [&](const std::string& l) { return l.find(text) != std::string::npos; });
        };
        {
            // Released, it dies in its own game a few frames later: the setting (quest step and warp here).
            Director b;
            b.Receive(death);
            Actions out = b.Tick(alive(At(kInRoom, 2), true), {}, 1'000'000);
            CHECK_FALSE(out.play);  // never the setting while it lives (Revirie's black screen)
            CHECK(said(out, "our copy still lives: waiting for it to die here"));
            CHECK(b.phase(kGohma) == Phase::outro);
            CHECK(b.CopyAwaited(kGohma));  // boss-guest-kill-end: its last life is given now
            CHECK_FALSE(b.Tick(alive(At(kInRoom, 2), true), {}, 1'250'000).play);
            out = b.Tick(alive(At(kInRoom, 2), false), {}, 1'500'000);
            CHECK_FALSE(b.CopyAwaited(kGohma));
            CHECK(out.play == std::optional<std::string>("InsideTheDekuTree_BossDie"));
            out = b.Tick(alive(At(kInRoom, 2, true), false), Took("InsideTheDekuTree_BossDie"), 1'600'000);
            CHECK_FALSE(out.play);
            // Its end: done, nothing asked again. While the death event runs nothing is refused by us (the
            // manager refuses the boss logic's asks itself); once it is over, a second death is refused.
            out = b.Tick(alive(At(kInRoom, 2, true), false), {}, 5'000'000);
            CHECK(out.refuse_deaths == 0);
            out = b.Tick(alive(At(kInRoom, 2), std::nullopt), {}, 6'000'000);
            CHECK_FALSE(out.play);
            CHECK(b.phase(kGohma) == Phase::done);
            CHECK(out.refuse_deaths == (1u << kGohma));
            CHECK_FALSE(b.Tick(alive(At(kInRoom, 2), false), {}, 7'000'000).play);
        }
        {
            // Still alive after kCopyWaitUs (a game built without patch 0007's LIFE_STOPS, a stop holding it): the
            // death flow alone, and that is its one death cutscene here (review-boss-0114 risk 3): nothing is asked
            // when the copy dies later, and our game's own late ask of the setting is refused at the request.
            Director b;
            b.Receive(death);
            b.Tick(alive(At(kInRoom, 2), true), {}, 1'000'000);
            Actions out = b.Tick(alive(At(kInRoom, 2), true), {}, 1'000'000 + Director::kCopyWaitUs);
            CHECK(out.play == std::optional<std::string>("Dm_Deku_BossOut"));
            CHECK(said(out, "nothing asked again"));
            CHECK(out.refuse_deaths == 0);  // (not played yet)
            out = b.Tick(alive(At(kInRoom, 2, true), true), Took("Dm_Deku_BossOut"), 2'600'000);
            CHECK_FALSE(out.play);
            CHECK(out.refuse_deaths == 0);  // (its event runs)
            CHECK_FALSE(b.Tick(alive(At(kInRoom, 2, true), false), {}, 8'000'000).play);  // the flow still runs
            out = b.Tick(alive(At(kInRoom, 2), false), {}, 9'000'000);  // the flow's end; the copy reads dead
            CHECK(b.phase(kGohma) == Phase::done);
            CHECK_FALSE(out.play);  // never the setting after the flow: no second cutscene
            CHECK(out.refuse_deaths == (1u << kGohma));
            for (std::uint64_t t = 9'250'000; t < 40'000'000; t += 250'000) {
                CHECK_FALSE(b.Tick(alive(At(kInRoom, 2), false), {}, t).play);
            }
            // The copy's own death logic asks the setting late: the request refuses it (RefuseAsk), and the
            // refusal asks no flow either.
            CoopBossScenes::RefusedDeaths().store(out.refuse_deaths);
            CHECK(CoopBossScenes::RefuseAsk("InsideTheDekuTree_BossDie"));
            CHECK(CoopBossScenes::RefuseAsk("Dm_Deku_BossOut"));
            CHECK_FALSE(CoopBossScenes::RefuseAsk("InsideTheDekuTree_BossAppear"));  // (an intro: never)
            CHECK_FALSE(CoopBossScenes::RefuseAsk("Dm_Dodongo_BossOut"));             // (another boss's)
            CoopBossScenes::RefusedDeaths().store(0);
            CHECK_FALSE(CoopBossScenes::RefuseAsk("InsideTheDekuTree_BossDie"));
            out = b.Tick(alive(At(kInRoom, 2), false), {Request{"InsideTheDekuTree_BossDie", false}}, 40'000'000);
            CHECK_FALSE(out.play);
            CHECK(said(out, "refused at the request"));
            // Its logic asks again (every frame): said once per fight (review-boss-0114 nit).
            out = b.Tick(alive(At(kInRoom, 2), false), {Request{"InsideTheDekuTree_BossDie", false}}, 40'100'000);
            CHECK_FALSE(out.play);
            CHECK_FALSE(said(out, "refused at the request"));
            // Out of its area: nothing refused (the bit is only for where its death played).
            CHECK(b.Tick(alive(At(kFar, 2), false), {}, 41'000'000).refuse_deaths == 0);
        }
        {
            // Our copy's own death logic asks the setting itself while we wait: nothing more asked.
            Director b;
            b.Receive(death);
            b.Tick(alive(At(kInRoom, 2), true), {}, 1'000'000);
            Actions out = b.Tick(alive(At(kInRoom, 2, true), false), Took("InsideTheDekuTree_BossDie"), 1'250'000);
            CHECK_FALSE(out.play);
            CHECK_FALSE(b.Tick(alive(At(kInRoom, 2, true), false), {}, 3'000'000).play);
        }
        {
            // Left the area while waiting: nothing asked.
            Director b;
            b.Receive(death);
            b.Tick(alive(At(kInRoom, 2), true), {}, 1'000'000);
            CHECK_FALSE(b.Tick(alive(At(kFar, 2), false), {}, 1'250'000).play);
            CHECK_FALSE(b.Tick(alive(At(kInRoom, 2), false), {}, 1'500'000).play);
        }
        // Our copy already dead (or gone from the walk) when the death comes: the setting, as before.
        Director d;
        d.Receive(death);
        CHECK(d.Tick(alive(At(kInRoom, 2), false), {}, 1'000'000).play ==
              std::optional<std::string>("InsideTheDekuTree_BossDie"));
        // The owner's own game (boss ours) never comes here with its own death; another's death while we own
        // the boss (a hand-over in flight) still asks the setting.
        Director e;
        e.Receive(death);
        Local owner = At(kInRoom, 2);
        owner.boss_ours = true;
        owner.boss_alive = true;
        CHECK(e.Tick(owner, {}, 1'000'000).play == std::optional<std::string>("InsideTheDekuTree_BossDie"));
    }
    SUBCASE("the setting refused: the death flow alone, once") {
        Director b;
        b.Receive(death);
        b.Tick(with_boss(At(kInRoom, 2)), {}, 1'000'000);
        Actions out = b.Tick(with_boss(At(kInRoom, 2)), {Request{"InsideTheDekuTree_BossDie", false}}, 1'100'000);
        CHECK(out.play == std::optional<std::string>("Dm_Deku_BossOut"));
        CHECK(out.refuse_deaths == 0);  // nothing played: nothing refused
        out = b.Tick(with_boss(At(kInRoom, 2)), {Request{"Dm_Deku_BossOut", false}}, 1'200'000);
        CHECK_FALSE(out.play);  // the flow refused too: nothing more
        CHECK(out.refuse_deaths == 0);
    }
    SUBCASE("the owner's own death: one cutscene, its later asks refused once its event is over") {
        Director b;
        Local owner = At(kInRoom, 1, true);
        owner.boss_ours = true;
        Actions out = b.Tick(owner, Took("InsideTheDekuTree_BossDie"), 1'000'000);
        CHECK(b.phase(kGohma) == Phase::outro);
        CHECK(out.refuse_deaths == 0);  // its event runs: the boss logic's repeated asks are the manager's to refuse
        out = b.Tick(owner, {Request{"InsideTheDekuTree_BossDie", false}}, 1'100'000);
        CHECK_FALSE(out.play);
        owner.event = false;
        out = b.Tick(owner, {}, 9'000'000);
        CHECK(out.refuse_deaths == (1u << kGohma));
    }
    SUBCASE("a refusal we did not ask (too late) asks nothing") {
        Director b;
        b.Receive(death);
        b.Tick(with_boss(At(kInRoom, 2)), {}, 1'000'000);
        CHECK_FALSE(b.Tick(with_boss(At(kInRoom, 2)), {Request{"InsideTheDekuTree_BossDie", false}},
                           1'000'000 + Director::kJoinUs + 1).play);
    }
    SUBCASE("King Dodongo and Barinade: their quests' own death settings") {
        const auto boss = [](std::string_view name) {
            for (std::size_t i = 0; i < CoopBossScenes::Bosses().size(); ++i) {
                if (CoopBossScenes::Bosses()[i].name == name) {
                    return static_cast<std::uint8_t>(i);
                }
            }
            return std::uint8_t{0xff};
        };
        for (const auto& [name, setting] : {std::pair{"King Dodongo", "Get_StoneOfFire_DefeatBoss"},
                                            std::pair{"Barinade", "Get_StoneOfWater_DestroyBoss"}}) {
            const std::uint8_t i = boss(name);
            REQUIRE(i < CoopBossScenes::Bosses().size());
            const auto* room = CoopBoss::RoomByIndex(static_cast<std::uint8_t>(CoopBossScenes::Bosses()[i].room));
            REQUIRE(room != nullptr);
            const Vec centre{room->centre_x, (room->y_low + room->y_high) / 2.0f, room->centre_z};
            Director b;
            b.Receive(Scene(1, i, proto::BossSceneKind::outro_start, centre, std::string(room->scene)));
            CHECK(b.Tick(with_boss(At(centre, 2, false, std::string(room->scene))), {}, 1'000'000).play ==
                  std::optional<std::string>(setting));
        }
    }
    SUBCASE("no boss in our walk (our save beat it already, or the copy is gone): the death flow") {
        // King Dodongo's and Barinade's settings would set a Complete quest back and signal an absent boss.
        Director b;
        b.Receive(death);
        CHECK(b.Tick(At(kInRoom, 2), {}, 1'000'000).play == std::optional<std::string>("Dm_Deku_BossOut"));
    }
    SUBCASE("the boss rush: the death flow, as before, and Ganondorf in his castle: his own death setting") {
        Director b;
        const Vec starter{0.0f, 0.0f, 0.0f};
        b.Receive(Scene(1, kGohma, proto::BossSceneKind::outro_start, starter, "GohmaStage"));
        CHECK(b.Tick(with_boss(At(Vec{10.0f, 0.0f, 0.0f}, 2, false, "GohmaStage")), {}, 1'000'000).play ==
              std::optional<std::string>("Dm_Deku_BossOut"));
        // fix-ganondorf-end-black-0144: the flow alone ended black with no collapse in every game but the owner's.
        Director g;
        g.Receive(Scene(1, kGanondorf, proto::BossSceneKind::outro_start, starter, "InsideGanonCastle"));
        CHECK(g.Tick(with_boss(At(Vec{10.0f, 0.0f, 0.0f}, 2, false, "InsideGanonCastle")), {}, 1'000'000).play ==
              std::optional<std::string>("InsideGanonCastle_Dungeon_BossDie_1"));
        // Ganondorf in a boss rush stage (not his death scene): the death flow, as before.
        Director r;
        r.Receive(Scene(1, kGanondorf, proto::BossSceneKind::outro_start, starter, "GanondorfStage"));
        CHECK(r.Tick(with_boss(At(Vec{10.0f, 0.0f, 0.0f}, 2, false, "GanondorfStage")), {}, 1'000'000).play ==
              std::optional<std::string>("Dm_InsideGanonCastle_BossOut"));
    }
}

TEST_CASE("boss scenes: a copy that dies in its own game starts no death, the owner's does (review boss-intro)") {
    // A's eye hit judged lethal on A's copy while the owner B refused it: A's walk reads its boss gone.
    const auto searched = [](const char* name) { return std::vector<Request>{Request{name, true, true}}; };
    Director a;
    a.Tick(At(kInRoom, 1, true), searched("Dm_Deku_BossIn"), 1'000'000);
    a.Tick(At(kInRoom, 1, false), {}, 30'000'000);
    REQUIRE(a.phase(kGohma) == Phase::fight);
    Local copy = At(kInRoom, 1, true);
    copy.boss_ours = false;
    Actions out = a.Tick(copy, searched("Dm_Deku_BossOut"), 60'000'000);
    CHECK(out.send.empty());
    CHECK_FALSE(out.play);
    CHECK(a.phase(kGohma) == Phase::fight);
    Local unknown = At(kInRoom, 1, true);  // no walk reading: not the owner's either
    CHECK(a.Tick(unknown, searched("Dm_Deku_BossOut"), 61'000'000).send.empty());
    // The owner's death comes: then A plays it.
    a.Receive(Scene(2, kGohma, proto::BossSceneKind::outro_start, kInRoom));
    out = a.Tick(At(kInRoom, 1, false), {}, 62'000'000);
    CHECK(out.play == std::optional<std::string>("Dm_Deku_BossOut"));
    // A death our game asked by name (a request) is still ours to share, owner or not (as before).
    Director c;
    c.Tick(At(kInRoom, 3, true), searched("Dm_Deku_BossIn"), 1'000'000);
    c.Tick(At(kInRoom, 3, false), {}, 30'000'000);
    CHECK(c.Tick(At(kInRoom, 3, true), Took("Dm_Deku_BossOut"), 60'000'000).send.size() == 1);
}

TEST_CASE("boss scenes: one heart container for all, never two") {
    Director a, b, c;
    auto beaten = [](Director& d, std::uint8_t self) {
        d.Receive(Scene(self == 1 ? 2 : 1, kGohma, proto::BossSceneKind::outro_start, kInRoom));
        Local l = At(kInRoom, self);
        l.max_life = 12;
        d.Tick(l, {}, 1'000'000);
    };
    beaten(a, 1);
    beaten(b, 2);
    beaten(c, 3);
    auto with = [](std::uint8_t self, std::int32_t max, const Vec& p = kInRoom) {
        Local l = At(p, self);
        l.max_life = max;
        return l;
    };
    SUBCASE("the players who did not take it get their hearts filled, once, the one who took it does not") {
        const proto::BossHeart given{1, kGohma, true, 16};
        a.Receive(given);
        c.Receive(given);
        CHECK_FALSE(a.Tick(with(1, 16), {}, 2'000'000).refill);
        CHECK(c.Tick(with(3, 12), {}, 2'000'000).refill);
        CHECK_FALSE(c.Tick(with(3, 16), {}, 2'100'000).refill);   // (once)
        c.Receive(given);                                         // (the answer again: no second refill)
        CHECK_FALSE(c.Tick(with(3, 16), {}, 2'200'000).refill);
    }
    SUBCASE("a maximum another game's pickup raised (the shared MaxLife flag) sends no claim") {
        // Four players, 2026-11-20: every game claimed when the flag raised its maximum, and the first claim to reach
        // the server named the wrong player.
        Local l = with(2, 16);
        l.max_life_from_others = true;
        CHECK(b.Tick(l, {}, 2'000'000).claims.empty());
        CHECK(b.Tick(with(2, 16), {}, 2'100'000).claims.empty());   // (once: not claimed later either)
        CHECK(a.Tick(with(1, 16), {}, 2'000'000).claims.size() == 1);   // the one who took it still claims
    }
    SUBCASE("A and B grab it together: the server's one answer, one +1 each, C too") {
        Actions oa = a.Tick(with(1, 16), {}, 2'000'000);
        Actions ob = b.Tick(with(2, 16), {}, 2'000'000);
        REQUIRE(oa.claims.size() == 1);
        REQUIRE(ob.claims.size() == 1);
        CHECK(oa.claims[0] == proto::BossHeart{0, kGohma, false, 16});
        const proto::BossHeart given{1, kGohma, true, 16};  // the server took A's
        for (Director* d : {&a, &b, &c}) {
            d->Receive(given);
        }
        b.Receive(given);  // B's own claim answered too
        CHECK_FALSE(a.Tick(with(1, 16), {}, 2'100'000).set_max_life);
        CHECK_FALSE(b.Tick(with(2, 16), {}, 2'100'000).set_max_life);
        Actions oc = c.Tick(with(3, 12, kFar), {}, 2'100'000);  // outside the area: still gets it
        CHECK(oc.set_max_life == std::optional<std::int32_t>(16));
        CHECK(oc.claims.empty());
        // C's raise is not a pickup of its own.
        CHECK(c.Tick(with(3, 16), {}, 2'200'000).claims.empty());
    }
    SUBCASE("in the beaten boss's area our own maximum is capped at one container, then at the answer") {
        // Before any answer: our maximum when the boss died + one container (the flag watcher holds it).
        CHECK(b.Tick(with(2, 12), {}, 1'500'000).max_life_cap == std::optional<std::int32_t>(16));
        CHECK(a.Tick(with(1, 16), {}, 2'000'000).max_life_cap == std::optional<std::int32_t>(16));
        b.Receive(proto::BossHeart{1, kGohma, true, 16});
        Actions ob = b.Tick(with(2, 12), {}, 2'100'000);
        CHECK(ob.set_max_life == std::optional<std::int32_t>(16));
        CHECK(ob.max_life_cap == std::optional<std::int32_t>(16));  // a second pickup can't pass it
        CHECK(ob.claims.empty());
        // Outside the area: no cap (no container there), the answer still raises.
        CHECK_FALSE(c.Tick(with(3, 12, kFar), {}, 2'100'000).max_life_cap);
        // A diverged save above the winner's: never capped below its own maximum.
        Director d;
        d.Receive(Scene(1, kGohma, proto::BossSceneKind::outro_start, kInRoom));
        d.Tick(with(4, 24), {}, 1'000'000);
        d.Tick(with(4, 24), {}, 1'100'000);
        d.Receive(proto::BossHeart{1, kGohma, true, 16});
        Actions od = d.Tick(with(4, 24), {}, 1'200'000);
        CHECK(od.max_life_cap == std::optional<std::int32_t>(24));
        CHECK_FALSE(od.set_max_life);
    }
    SUBCASE("a claim past what the message carries is not sent") {
        Director d;
        d.Receive(Scene(1, kGohma, proto::BossSceneKind::outro_start, kInRoom));
        d.Tick(with(4, 80), {}, 1'000'000);
        CHECK(d.Tick(with(4, 84), {}, 2'000'000).claims.empty());
    }
    SUBCASE("a rise before the boss is beaten is no claim") {
        Director d;
        d.Tick(with(4, 12), {}, 1'000'000);
        CHECK(d.Tick(with(4, 16), {}, 2'000'000).claims.empty());
    }
}

TEST_CASE("boss scenes: row 361: nobody is moved past the door of a boss their game has not made (Barinade)") {
    // meeshmouse, 3 players: the host and player 2 fought Barinade, player 3's room was empty. Her placement is
    // IsIntendedForEventAppear: in each game only the door's own Get_StoneOfWater_BossAppear makes her, and the
    // area's move put player 3 past it.
    constexpr std::uint8_t kBarinade = 2;
    const std::string jabu = "InsideJabuJabuBelly";
    // Barinade's room: centre (42.3, -110.3), radius 21, heights 97 to 118.
    const Vec in_room{42.3f, 100.0f, -110.3f};
    // Outside the circle, inside the antechamber, on the far side of the boss door (z -89.7, into the room -Z;
    // fix-boss-sync-entry-0151: x + 28 at the centre's z was beside the room, on its side of the door's plane).
    const Vec before_door{42.3f, 104.0f, -110.3f + 28.0f};
    const auto at = [&](const Vec& p, std::uint8_t self, bool event = false) { return At(p, self, event, jabu); };
    const auto moved_log = [](const Actions& out) {
        return std::count_if(out.log.begin(), out.log.end(), [](const std::string& l) {
            return l.find("not moving in") != std::string::npos;
        });
    };
    Director a;
    proto::BossScene start = a.Tick(at(in_room, 1, true), Took("Dm_InsideJabu_Jabu_BossIn"), 1'000'000).send.at(0);
    start.player_number = 1;

    SUBCASE("during the intro: a joiner before the door gets a chat line, no intro, and walks in itself") {
        Director c;
        c.SetDoorEntry(false);  // design-boss-door-entry-0142 off: today's rule (boss_door_test: the door entry)
        c.Receive(start);
        Actions out = c.Tick(at(before_door, 3), {}, 1'100'000);
        CHECK_FALSE(out.play);  // fix-boss-intro-unmade-0143: no intro without the boss
        REQUIRE(out.chat.size() == 1);
        CHECK_FALSE(out.move_to);
        CHECK(moved_log(out) == 1);
        CHECK_FALSE(c.Tick(at(before_door, 3), {}, 5'000'000).move_to);
        CHECK(moved_log(c.Tick(at(before_door, 3), {}, 9'000'000)) == 0);  // said once
    }
    SUBCASE("in the fight: a late arrival before the door is not moved, through the door its intro is skipped") {
        Director c;
        c.SetDoorEntry(false);  // design-boss-door-entry-0142 off: today's rule (boss_door_test: the door entry)
        c.Receive(start);
        c.Tick(Local{}, {}, 1'100'000);  // loading elsewhere
        proto::BossScene end = Scene(1, kBarinade, proto::BossSceneKind::intro_end, in_room, jabu);
        c.Receive(end);
        c.Tick(Local{}, {}, 20'000'000);
        CHECK(c.phase(kBarinade) == Phase::fight);
        for (std::uint64_t t = 30'000'000; t <= 45'000'000; t += 3'100'000) {
            CHECK_FALSE(c.Tick(at(before_door, 3), {}, t).move_to);
        }
        // Its own door: the game makes Barinade and asks her intro, skipped as a late one.
        Actions out = c.Tick(at(in_room, 3, true), Took("Dm_InsideJabu_Jabu_BossIn"), 50'000'000);
        CHECK(out.skip);
        CHECK(out.send.empty());
    }
    SUBCASE("a game that has her (out of the room, then back before the door) is moved in as before") {
        Director c;
        c.SetDoorEntry(false);  // design-boss-door-entry-0142 off: today's rule (boss_door_test: the door entry)
        c.Receive(start);
        c.Receive(Scene(1, kBarinade, proto::BossSceneKind::intro_end, in_room, jabu));
        c.Tick(Local{}, {}, 20'000'000);
        Local made = at(before_door, 3);
        made.boss_made = true;
        CHECK(c.Tick(made, {}, 30'000'000).move_to);
        made.boss_made = false;  // read, and not there (gone or dead): no move
        CHECK_FALSE(c.Tick(made, {}, 40'000'000).move_to);
    }
}

TEST_CASE("boss scenes: a second player is not moved during the appear event of their own game (Phantom Ganon's intro)") {
    // Every boss its own event makes: the event sets Link's place itself.
    for (const std::uint8_t boss : {std::uint8_t{1}, std::uint8_t{3}, std::uint8_t{4}}) {
        CAPTURE(int(boss));
        const auto* room = CoopBoss::RoomByIndex(boss);
        REQUIRE(room != nullptr);
        const std::string scene(room->scene);
        const std::string flow(CoopBossScenes::Bosses()[boss].intro);
        const Vec in_room{room->centre_x, room->y_low + 1.0f, room->centre_z};
        const Vec spot = CoopBoss::ArrivalFor(*room, 2);
        const Vec far{spot.x + 15.0f, spot.y, spot.z};
        Director a;
        proto::BossScene start = a.Tick(At(in_room, 1, true, scene), Took(flow.c_str()), 1'000'000).send.at(0);
        start.player_number = 1;
        Director b;
        b.SetDoorEntry(false);
        b.Receive(start);
        CHECK_FALSE(b.Tick(At(far, 2, false, scene), {}, 1'100'000).move_to);  // no boss here yet
        Local own = At(far, 2, true, scene);
        own.boss_made = true;  // our own event made it
        CHECK_FALSE(b.Tick(own, {}, 2'000'000).move_to);
        CHECK_FALSE(b.Tick(own, {}, 9'000'000).move_to);
        own.event = false;  // no event of ours holds Link: moved in as before
        CHECK(b.Tick(own, {}, 12'000'000).move_to);
    }
}

TEST_CASE("boss scenes: fix-boss-intro-unmade-0143: no intro where our game has not made the boss, one chat line") {
    // Fire Temple room 26 deletes its appear asker once HavePlayedEvent.Dm_FireTemple_BossIn is set and makes Volvagia
    // only from her own appear flag: the intro flow asked alone left a save with the intro played and no boss.
    constexpr std::uint8_t kVolvagia = 4;
    const std::string fire = "FireTemple";
    const auto* room = CoopBoss::RoomByIndex(kVolvagia);
    REQUIRE(room != nullptr);
    const Vec in_room{room->centre_x, room->y_low + 1.0f, room->centre_z};
    const auto at = [&](std::uint8_t self, bool event = false) { return At(in_room, self, event, fire); };
    // Her appear setting (the room asker's) is our game's start of her fight.
    Director a;
    Actions first = a.Tick(at(1, true), Took("SageOfFire_BossAppear"), 1'000'000);
    REQUIRE(first.send.size() == 1);
    CHECK(first.send[0].kind == proto::BossSceneKind::intro_start);
    CHECK(a.phase(kVolvagia) == Phase::intro);
    proto::BossScene start = first.send[0];
    start.player_number = 1;

    SUBCASE("boss not made, door entry off (unread or read gone): no intro, one chat line naming the starter") {
        Director c;
        c.SetDoorEntry(false);  // build-boss-rooms-0144: every event-appear room takes the door entry when on
        const auto* door = CoopBossDoor::RowFor(kVolvagia);
        REQUIRE(door != nullptr);
        const auto outside = [&](std::uint8_t self) { return At(CoopBossDoor::StandFor(*door, self), self, false, fire); };
        c.Receive(start);
        Actions out = c.Tick(outside(2), {}, 1'100'000);
        CHECK_FALSE(out.play);
        REQUIRE(out.chat.size() == 1);
        CHECK(out.chat[0].player == 1);
        CHECK(out.chat[0].text == "started the fight with Volvagia: walk in through the boss door");
        CHECK(c.phase(kVolvagia) == Phase::intro);
        CHECK(c.Tick(outside(2), {}, 1'200'000).chat.empty());  // once per fight
        Director d;
        d.SetDoorEntry(false);
        d.Receive(start);
        Local gone = outside(3);
        gone.boss_made = false;
        Actions out3 = d.Tick(gone, {}, 1'100'000);
        CHECK_FALSE(out3.play);
        CHECK(out3.chat.size() == 1);
        // In the room already (he walked in beside the starter): not told to walk in.
        Director e;
        e.Receive(start);
        Actions in = e.Tick(at(2), {}, 1'100'000);
        CHECK_FALSE(in.play);
        CHECK_FALSE(in.move_to);
        CHECK(in.chat.empty());
        // Before Jabu-Jabu's door, inside her room's circle: told, at the start and late.
        const auto* jabu_room = CoopBoss::RoomByIndex(2);
        const auto* jabu_door = CoopBossDoor::RowFor(2);
        REQUIRE(jabu_room != nullptr);
        REQUIRE(jabu_door != nullptr);
        const std::string jabu(jabu_room->scene);
        const Vec stand = CoopBossDoor::StandFor(*jabu_door, 2);
        REQUIRE(CoopBoss::Inside(*jabu_room, stand));
        proto::BossScene barinade = Scene(1, 2, proto::BossSceneKind::intro_start, CoopBoss::ArrivalFor(*jabu_room, 1), jabu);
        Director g;
        g.Receive(barinade);
        CHECK(g.Tick(At(stand, 2, false, jabu), {}, 1'100'000).chat.size() == 1);
        barinade.start_in_ms = 250;
        Director h;
        h.Receive(barinade);
        h.Tick(At(stand, 2, false, "LakeHylia"), {}, 1'000'000);
        h.Tick(At(stand, 2, false, "LakeHylia"), {}, 1'300'000);
        CHECK(h.Tick(At(stand, 2, false, jabu), {}, 5'000'000).chat.size() == 1);
    }
    SUBCASE("boss not made, door entry on (phase 2, build-boss-rooms-0144): no intro, no chat, the door entry instead") {
        Director c;
        c.SetDoorEntry(true);  // off by default (boss-door-2): the switch's own path
        c.Receive(start);
        Actions out = c.Tick(at(2), {}, 1'100'000);
        CHECK_FALSE(out.play);
        CHECK(out.chat.empty());
        bool door = false;
        for (const auto& line : out.log) door = door || line.find("door entry instead") != std::string::npos;
        CHECK(door);
    }
    SUBCASE("boss made: the intro plays here as today") {
        Director c;
        c.Receive(start);
        Local made = at(2);
        made.boss_made = true;
        Actions out = c.Tick(made, {}, 1'100'000);
        CHECK(out.play == std::optional<std::string>("Dm_FireTemple_BossIn"));
        CHECK(out.chat.empty());
    }
    SUBCASE("walked in late through its own door: our appear setting is told as a late start, never a new fight") {
        Director c;
        c.Receive(start);
        c.Tick(at(2), {}, 1'100'000);
        c.Receive(Scene(1, kVolvagia, proto::BossSceneKind::intro_end, in_room, fire));
        c.Tick(Local{}, {}, 20'000'000);
        REQUIRE(c.phase(kVolvagia) == Phase::fight);
        Actions out = c.Tick(at(2, true), Took("SageOfFire_BossAppear"), 30'000'000);
        CHECK(out.send.empty());  // no intro_start: nobody else is asked to play it again
        CHECK(c.phase(kVolvagia) == Phase::fight);
    }
    SUBCASE("Gohma (placed): moved in, her door's event plays it, and the rows with no room are played as before") {
        Director c;
        proto::BossScene g = Scene(1, kGohma, proto::BossSceneKind::intro_start, kInRoom);
        c.Receive(g);
        const Actions moved = c.Tick(Copy(At(kBeforeDoor, 2)), {}, 1'100'000);
        CHECK_FALSE(moved.play);
        CHECK(moved.move_to);
        Director e;
        const Vec there{0.0f, 0.0f, 0.0f};
        e.Receive(Scene(1, kGanondorf, proto::BossSceneKind::intro_start, there, "InsideGanonCastle_Dungeon"));
        CHECK(e.Tick(At(there, 2, false, "InsideGanonCastle_Dungeon"), {}, 1'100'000).play.has_value());
    }
}

TEST_CASE("boss scenes: fix-boss-intro-unmade-0143: every event-appear boss's appear setting starts its intro") {
    const std::pair<const char*, std::uint8_t> rows[] = {
        {"Get_StoneOfFire_AppearBoss", 1}, {"ForestTemple_SageOfForest_PhantomGanonAppearance", 3},
        {"SageOfFire_BossAppear", 4}, {"Demo_SageOfWater_BossAppears", 5}, {"ShadowTemple_BossAppear", 6},
        {"SageOfSpirit_BossStart", 7}};
    for (const auto& [name, boss] : rows) {
        CHECK(CoopBossScenes::OfEvent(name) == std::pair{boss, CoopBossScenes::Kind::intro});
    }
    // Jabu-Jabu's door asks it at every pass (after the fight's start it only opens): not an intro.
    CHECK_FALSE(CoopBossScenes::OfEvent("Get_StoneOfWater_BossAppear"));
}

TEST_CASE("boss scenes: during the intro every joiner is put at its spot, the starter never") {
    const auto* room = CoopBoss::RoomByIndex(0);
    REQUIRE(room != nullptr);
    const Vec corridor{-12.0f, 48.5f, 66.5f};  // the way to Gohma's door: inside the room's circle
    CHECK(CoopBossScenes::InRoom(CoopBossScenes::Bosses()[kGohma], kDeku, std::nullopt, kDeku, corridor));
    Director a, b, c;
    proto::BossScene start = a.Tick(At(kInRoom, 1, true), Took("Dm_Deku_BossIn"), 1'000'000).send.at(0);
    start.player_number = 1;
    CHECK_FALSE(a.Tick(At(kInRoom, 1, true), {}, 1'100'000).move_to);  // the starter stays
    b.Receive(start);
    Actions out = b.Tick(At(corridor, 2), {}, 1'100'000);
    REQUIRE(out.move_to);
    const Vec spot = CoopBoss::ArrivalFor(*room, 2);
    CHECK(out.move_to->x == spot.x);
    CHECK(out.move_to->z == spot.z);
    // Already at its spot: left alone.
    c.Receive(start);
    CHECK_FALSE(c.Tick(At(CoopBoss::ArrivalFor(*room, 3), 3), {}, 1'100'000).move_to);
}

TEST_CASE("boss scenes: Twinrova's merge plays in every game near the starter, nobody moved") {
    constexpr std::uint8_t kMerge = 10;
    const auto& merge = CoopBossScenes::Bosses()[kMerge];
    CHECK(merge.intro == "SageOfSpirit_BossChange");
    CHECK(merge.room < 0);
    CHECK(CoopBossScenes::OfEvent("SageOfSpirit_BossChange") == std::pair{kMerge, CoopBossScenes::Kind::intro});
    CHECK(CoopBossScenes::OfEvent("InsideGanonCastle_Dungeon_Boss_GetMasterSword") ==
          std::pair{std::uint8_t{11}, CoopBossScenes::Kind::intro});
    const Vec at{0.0f, 140.0f, -158.0f};
    Director a, b;
    // B's game asks the merge as its sisters die: it starts it.
    Actions out = b.Tick(At(at, 2, true, "TwinrovaStage"), Took("SageOfSpirit_BossChange"), 1'000'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].boss == kMerge);
    proto::BossScene start = out.send[0];
    start.player_number = 2;
    // A's game, its sisters dead too but its own logic never asked: asked for it now, not moved.
    a.Receive(start);
    out = a.Tick(At(Vec{8.0f, 140.0f, -158.0f}, 1, false, "TwinrovaStage"), {}, 1'100'000);
    CHECK(out.play == std::optional<std::string>("SageOfSpirit_BossChange"));
    CHECK_FALSE(out.move_to);
}

TEST_CASE("boss scenes: in a boss rush stage the area is near the starter, and nobody is moved") {
    const auto& gohma = CoopBossScenes::Bosses()[kGohma];
    const Vec starter{0.0f, 0.0f, 0.0f};
    CHECK(CoopBossScenes::InArea(gohma, "GohmaStage", starter, "GohmaStage", Vec{10.0f, 0.0f, 0.0f}));
    CHECK_FALSE(CoopBossScenes::InArea(gohma, "GohmaStage", starter, "GohmaStage", Vec{40.0f, 0.0f, 0.0f}));
    CHECK_FALSE(CoopBossScenes::InArea(gohma, "GohmaStage", starter, "KokiriForest", Vec{10.0f, 0.0f, 0.0f}));  // the starter's scene only
    Director b;
    b.Receive(Scene(1, kGohma, proto::BossSceneKind::intro_start, starter, "GohmaStage"));
    Actions out = b.Tick(At(Vec{10.0f, 0.0f, 0.0f}, 2, false, "GohmaStage"), {}, 1'000'000);
    CHECK(out.play == std::optional<std::string>("Dm_Deku_BossIn"));
    CHECK_FALSE(out.move_to);
}

TEST_CASE("boss scenes: the door's event ending as our game takes the intro does not end the intro") {
    Director a;
    a.Tick(At(kInRoom, 1, true), {}, 500'000);  // the boss door's own event runs
    // Our game takes the intro on the tick the door's event ended, before the intro runs.
    Actions out = a.Tick(At(kInRoom, 1, false), Took("Dm_Deku_BossIn"), 1'000'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
    CHECK(a.phase(kGohma) == Phase::intro);
    a.Tick(At(kInRoom, 1, true), {}, 1'100'000);  // the intro runs
    CHECK(a.phase(kGohma) == Phase::intro);
    out = a.Tick(At(kInRoom, 1, false), {}, 20'000'000);  // and ends: now it counts
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_end);
}

TEST_CASE("boss scenes: the cap's base is our maximum when the death was heard, wherever we were") {
    // A player outside the area hears the death at 12, then the winner's 16 comes by the shared flag,
    // then it walks in before the server's answer: one container on 12, not on 16.
    Director e;
    auto with = [](std::int32_t max, const Vec& p) {
        Local l = At(p, 5);
        l.max_life = max;
        return l;
    };
    e.Tick(with(12, kFar), {}, 500'000);
    e.Receive(Scene(1, kGohma, proto::BossSceneKind::outro_start, kInRoom));
    CHECK_FALSE(e.Tick(with(12, kFar), {}, 1'000'000).max_life_cap);  // outside: no cap
    CHECK(e.Tick(with(16, kFar), {}, 2'000'000).claims.empty());     // the flag's 16, outside
    Actions out = e.Tick(with(16, kInRoom), {}, 3'000'000);
    CHECK(out.max_life_cap == std::optional<std::int32_t>(16));
    CHECK(out.claims.empty());
}

TEST_CASE("boss scenes: the boss's own start of the fight is never skipped (player report #30)") {
    // The 0.11.0 run: our intro (seen without a name) ended, then Gohma's own logic asked
    // InsideTheDekuTree_BossAppear in our game; it was force-skipped as a late arrival's.
    Director b;
    std::vector<Request> seen{Request{"Dm_Deku_BossIn", true, true}};
    b.Tick(At(kInRoom, 1, true), seen, 1'000'000);
    b.Tick(At(kInRoom, 1, true), {}, 2'000'000);
    b.Tick(At(kInRoom, 1, false), {}, 10'000'000);  // ours is over: the fight is on
    REQUIRE(b.phase(kGohma) == Phase::fight);
    Actions out = b.Tick(At(kInRoom, 1, true), Took("InsideTheDekuTree_BossAppear"), 11'000'000);
    CHECK_FALSE(out.skip);
    CHECK_FALSE(b.Tick(At(kInRoom, 1, true), {}, 11'200'000).skip);
    // The flow itself, late: part of her room's own door event, never skipped (fix-gohma-second-in-0152).
    Director late;
    late.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_start, kInRoom));
    late.Tick(At(kFar, 1), {}, 1'000'000);
    late.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_end, kInRoom));
    late.Tick(At(kFar, 1), {}, 20'000'000);
    CHECK_FALSE(late.Tick(At(kInRoom, 1, true), Took("Dm_Deku_BossIn"), 30'000'000).skip);
}

TEST_CASE("boss scenes: a follower's own BossAppear plays out when the starter's intro ends") {
    Director b;
    b.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_start, kInRoom));
    b.Tick(At(kInRoom, 1), {}, 1'000'000);
    b.Tick(At(kInRoom, 1, true), Took("InsideTheDekuTree_BossAppear"), 1'500'000);
    b.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_end, kInRoom));
    CHECK_FALSE(b.Tick(At(kInRoom, 1, true), {}, 5'000'000).skip);
    CHECK(b.phase(kGohma) == Phase::fight);
}

TEST_CASE("boss scenes: DeathMayRun says while our own death of a boss may still run here (row 136)") {
    const proto::BossScene death = Scene(1, kGohma, proto::BossSceneKind::outro_start, kInRoom);
    const auto copy = [](Local l) {
        l.boss_ours = false;
        l.boss_alive = false;
        return l;
    };
    SUBCASE("nothing heard, nothing asked: nothing of ours runs it") {
        Director b;
        CHECK_FALSE(b.DeathMayRun(kGohma));
        b.Tick(At(kInRoom, 2), {}, 1'000'000);
        CHECK_FALSE(b.DeathMayRun(kGohma));
        CHECK_FALSE(b.DeathMayRun(200));
    }
    SUBCASE("an outro_start not yet taken, asked, playing, over") {
        Director b;
        b.Receive(death);
        CHECK(b.DeathMayRun(kGohma));  // the next Tick joins it
        CHECK_FALSE(b.DeathMayRun(1));  // another boss
        CHECK(b.Tick(copy(At(kInRoom, 2)), {}, 1'000'000).play);
        CHECK(b.DeathMayRun(kGohma));  // asked, not taken yet
        b.Tick(copy(At(kInRoom, 2, true)), Took("InsideTheDekuTree_BossDie"), 1'100'000);
        CHECK(b.DeathMayRun(kGohma));  // it plays
        b.Tick(copy(At(kInRoom, 2)), {}, 9'000'000);
        CHECK(b.phase(kGohma) == Phase::done);
        CHECK_FALSE(b.DeathMayRun(kGohma));  // over: its beaten set may be given here
    }
    SUBCASE("asked but never taken: nothing runs once kJoinUs is past") {
        Director b;
        b.Receive(death);
        CHECK(b.Tick(copy(At(kInRoom, 2)), {}, 1'000'000).play);
        b.Tick(copy(At(kInRoom, 2)), {}, 1'000'000 + Director::kJoinUs / 2);
        CHECK(b.DeathMayRun(kGohma));
        b.Tick(copy(At(kInRoom, 2)), {}, 1'000'000 + Director::kJoinUs + 1);
        CHECK_FALSE(b.DeathMayRun(kGohma));
    }
    SUBCASE("our copy still lives: the setting waits for it") {
        Director b;
        b.Receive(death);
        Local alive = At(kInRoom, 2);
        alive.boss_ours = false;
        alive.boss_alive = true;
        CHECK_FALSE(b.Tick(alive, {}, 1'000'000).play);
        CHECK(b.DeathMayRun(kGohma));
    }
    SUBCASE("came into the area after the death (walked in during it, fell in later): nothing asked, nothing runs") {
        Director b;
        b.Receive(death);
        CHECK_FALSE(b.Tick(At(kFar, 2), {}, 1'000'000).play);  // elsewhere in the dungeon at the death: a chat line
        CHECK(b.phase(kGohma) == Phase::outro);
        CHECK_FALSE(b.DeathMayRun(kGohma));
        CHECK_FALSE(b.Tick(At(kInRoom, 2), {}, 2'000'000).play);  // in the room during the others' death
        CHECK_FALSE(b.DeathMayRun(kGohma));
    }
    SUBCASE("any event of our game: it may be the death (seen with no name)") {
        Director b;
        b.Tick(At(kInRoom, 2, true), {}, 1'000'000);
        CHECK(b.DeathMayRun(kGohma));
        b.Tick(At(kInRoom, 2), {}, 2'000'000);
        CHECK_FALSE(b.DeathMayRun(kGohma));
    }
}

TEST_CASE("enemies-dying-01111: a boss's death has begun here in the boss rush's stage too (DeathBegunHere)") {
    // Run 20261122-092813 (King Dodongo in the boss rush's DodongoStage): the dying list matched only the room's
    // dungeon scene, so B's copy was never named dying. The director's own area (Here) is the starter's scene there.
    const Vec starter{0.0f, 0.0f, 0.0f};
    Local near = At(Vec{10.0f, 0.0f, 0.0f}, 2, false, "GohmaStage");
    near.boss_ours = false;
    Director b;
    CHECK_FALSE(b.DeathBegunHere(kGohma, near));  // no death yet
    b.Receive(Scene(1, kGohma, proto::BossSceneKind::outro_start, starter, "GohmaStage"));
    b.Tick(near, {}, 1'000'000);
    CHECK(b.DeathBegunHere(kGohma, near));
    CHECK_FALSE(b.DeathBegunHere(kGohma, At(Vec{40.0f, 0.0f, 0.0f}, 2, false, "GohmaStage")));  // out of its area
    CHECK_FALSE(b.DeathBegunHere(kGohma, At(Vec{10.0f, 0.0f, 0.0f}, 2, false, "KokiriForest")));  // another scene
    CHECK_FALSE(b.DeathBegunHere(1, near));  // another boss
}

TEST_CASE("fix-boss-entry-giveup-0143: a move that worked starts the move tries over, a bounded number of times") {
    const auto* room = CoopBoss::RoomByIndex(0);
    REQUIRE(room != nullptr);
    const Vec corridor{-12.0f, 48.5f, 66.5f};  // the way to Gohma's door: inside the room's circle
    const Vec spot = CoopBoss::ArrivalFor(*room, 2);
    Director a, b;
    proto::BossScene start = a.Tick(At(kInRoom, 1, true), Took("Dm_Deku_BossIn"), 1'000'000).send.at(0);
    start.player_number = 1;
    b.Receive(start);
    std::uint64_t t = 1'100'000;
    REQUIRE(b.Tick(At(corridor, 2), {}, t).move_to);
    // Read at our spot after the move: the tries start over, so a knock-back out gets three new ones at once.
    t += 100'000;
    Actions in = b.Tick(At(spot, 2), {}, t);
    CHECK_FALSE(in.move_to);
    CHECK(std::any_of(in.log.begin(), in.log.end(), [](const std::string& l) {
        return l.find("move tries start over (1 of 3)") != std::string::npos;
    }));
    t += 100'000;
    CHECK(b.Tick(At(corridor, 2), {}, t).move_to);  // no 3 s wait: a new try 1
    // Out and in again and again: the tries start over kMoveRounds times, then only kMoveTries more moves.
    unsigned moves = 2;
    for (int i = 0; i < 20; ++i) {
        t += 3'100'000;
        b.Tick(At(spot, 2), {}, t);
        t += 3'100'000;
        moves += b.Tick(At(corridor, 2), {}, t).move_to ? 1 : 0;
    }
    CHECK(moves == Director::kMoveRounds + Director::kMoveTries);
}

TEST_CASE("bsc-scenes-fix-close-0144: a fight first heard at its death is late, one heard from its start is not") {
    Director heard, late;
    heard.Receive(Scene(1, kGohma, proto::BossSceneKind::intro_start, kInRoom));
    heard.Tick(At(kInRoom, 2), {}, 100'000'000);
    CHECK_FALSE(heard.DeathBegun(kGohma));
    CHECK_FALSE(late.DeathBegun(kGohma));
    const proto::BossScene death = Scene(1, kGohma, proto::BossSceneKind::outro_start, kInRoom);
    heard.Receive(death);
    late.Receive(death);  // joined (or rejoined: Reset) mid-fight: its start never came here
    heard.Tick(At(kInRoom, 2), {}, 200'000'000);
    late.Tick(At(kInRoom, 3), {}, 200'000'000);
    CHECK(heard.DeathBegun(kGohma));
    CHECK(late.DeathBegun(kGohma));
    CHECK_FALSE(heard.Late(kGohma));
    CHECK(late.Late(kGohma));
    SUBCASE("a new intro is a new fight: late no more") {
        late.Receive(Scene(1, kGohma, proto::BossSceneKind::outro_end, kInRoom));
        late.Tick(At(kInRoom, 3), {}, 250'000'000);
        REQUIRE(late.phase(kGohma) == Phase::done);
        late.Tick(At(kInRoom, 3, true), Took("Dm_Deku_BossIn"), 300'000'000);
        CHECK_FALSE(late.Late(kGohma));
        CHECK_FALSE(late.DeathBegun(kGohma));
    }
}

TEST_CASE("design-boss-event-flag-0142 P3: the boss-asked settings come from the boss's own table, not the name list") {
    using CoopBossScenes::Kind;
    using CoopBossScenes::OfEvent;
    CHECK(OfEvent("InsideTheDekuTree_BossAppear") == std::optional(std::pair<std::uint8_t, Kind>{0, Kind::intro}));
    CHECK(OfEvent("InsideTheDekuTree_BossDie") == std::optional(std::pair<std::uint8_t, Kind>{0, Kind::outro}));
    CHECK(OfEvent("InsideTheDekuTree_BossDie_DreamWorld") == std::optional(std::pair<std::uint8_t, Kind>{0, Kind::outro}));
    CHECK(OfEvent("Get_StoneOfFire_DefeatBoss") == std::optional(std::pair<std::uint8_t, Kind>{1, Kind::outro}));
    CHECK(OfEvent("Get_StoneOfFire_AppearBoss") == std::optional(std::pair<std::uint8_t, Kind>{1, Kind::intro}));  // listed
    CHECK(OfEvent("SageOfSpirit_BossEnd") == std::optional(std::pair<std::uint8_t, Kind>{7, Kind::outro}));
    CHECK(OfEvent("InsideGanonCastle_Dungeon_BossDie_1") == std::optional(std::pair<std::uint8_t, Kind>{8, Kind::outro}));
    CHECK(OfEvent("InsideGanonCastle_Dungeon_BossDie_2") == std::optional(std::pair<std::uint8_t, Kind>{9, Kind::outro}));
    // Ganon's sword moment is its own row's intro, never his death; the sisters' merge and his bind theirs.
    CHECK(OfEvent("InsideGanonCastle_Dungeon_Boss_GetMasterSword") ==
          std::optional(std::pair<std::uint8_t, Kind>{11, Kind::intro}));
    CHECK(OfEvent("SageOfSpirit_BossChange") == std::optional(std::pair<std::uint8_t, Kind>{10, Kind::intro}));
    CHECK(OfEvent("InsideGanonCastle_Dungeon_BossBind0") == std::optional(std::pair<std::uint8_t, Kind>{12, Kind::intro}));
    // Mini-bosses have no row.
    CHECK_FALSE(OfEvent("SageOfSpirit_MiddleBossEnd"));
}

TEST_CASE("fix-ganon-p2-black-0144: a mid-fight stage change is never skipped (Ganon's Master Sword moment)") {
    constexpr std::uint8_t kSword = 11;
    REQUIRE(CoopBossScenes::Bosses()[kSword].intro == "InsideGanonCastle_Dungeon_Boss_GetMasterSword");
    const std::string field = "FinalBattleField";
    const Vec at{27.2f, 100.0f, -0.3f};
    SUBCASE("a follower's is not skipped when the starter's ends (the host's 240 s black screen)") {
        Director b;
        b.Receive(Scene(2, kSword, proto::BossSceneKind::intro_start, at, field));
        Actions out = b.Tick(At(at, 1, false, field), {}, 1'000'000);
        REQUIRE(out.play == std::optional<std::string>("InsideGanonCastle_Dungeon_Boss_GetMasterSword"));
        b.Tick(At(at, 1, true, field), Took("InsideGanonCastle_Dungeon_Boss_GetMasterSword"), 1'200'000);
        b.Receive(Scene(2, kSword, proto::BossSceneKind::intro_end, at, field));
        out = b.Tick(At(at, 1, true, field), {}, 50'000'000);
        CHECK_FALSE(out.skip);
        CHECK(b.phase(kSword) == Phase::fight);
        CHECK_FALSE(b.Tick(At(at, 1, true, field), {}, 50'600'000).skip);
        CHECK_FALSE(b.Tick(At(at, 1, true, field), {}, 51'200'000).skip);
    }
    SUBCASE("a game whose own Ganon reaches it after the first one's ended plays it too (player 3)") {
        Director c;
        c.Receive(Scene(2, kSword, proto::BossSceneKind::intro_start, at, field));
        c.Tick(At(Vec{200.0f, 100.0f, 0.0f}, 3, false, field), {}, 1'000'000);  // too far: not played
        c.Receive(Scene(2, kSword, proto::BossSceneKind::intro_end, at, field));
        c.Tick(At(Vec{200.0f, 100.0f, 0.0f}, 3, false, field), {}, 50'000'000);
        REQUIRE(c.phase(kSword) == Phase::fight);
        CHECK_FALSE(c.Tick(At(at, 3, true, field), Took("InsideGanonCastle_Dungeon_Boss_GetMasterSword"), 90'000'000).skip);
        CHECK_FALSE(c.Tick(At(at, 3, true, field), {}, 90'600'000).skip);
    }
    SUBCASE("Twinrova's merge and Zelda's bind: the same") {
        for (const std::uint8_t stage : {std::uint8_t{10}, std::uint8_t{12}}) {
            const std::string name(CoopBossScenes::Bosses()[stage].intro);
            Director d;
            d.Receive(Scene(2, stage, proto::BossSceneKind::intro_start, at, field));
            d.Tick(At(at, 1, false, field), {}, 1'000'000);
            d.Tick(At(at, 1, true, field), Took(name.c_str()), 1'200'000);
            d.Receive(Scene(2, stage, proto::BossSceneKind::intro_end, at, field));
            CHECK_FALSE(d.Tick(At(at, 1, true, field), {}, 20'000'000).skip);
        }
    }
    SUBCASE("a boss's intro flow is still skipped as before") {
        constexpr const char* kStage = "GohmaStage";
        Director b;
        b.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_start, kInRoom, kStage));
        b.Tick(At(kInRoom, 1, false, kStage), {}, 1'000'000);
        b.Tick(At(kInRoom, 1, true, kStage), Took("Dm_Deku_BossIn"), 1'200'000);
        b.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_end, kInRoom, kStage));
        CHECK(b.Tick(At(kInRoom, 1, true, kStage), {}, 20'000'000).skip);
    }
}

TEST_CASE("fix-ganondorf-end-black-0144: every game asks Ganondorf's and Ganon's own death setting, never the flow alone") {
    // Owner 12-16: after Ganondorf's defeat the cutscene played and every game but the final hitter's went black.
    // The followers got Dm_InsideGanonCastle_BossOut alone (a timeline, no stage change: guest log 12-15 142472 'playing
    // it here too'); the collapse comes from the boss's own death setting InsideGanonCastle_Dungeon_BossDie_1, which
    // their copy's late ask could not start (refused once the flow played: 142619 'its death cutscene played here
    // already'), or held by the copy ask gate (design-boss-event-flag-0142) until it was too late.
    const Vec owner_at{0.0f, 0.0f, 0.0f};
    const Vec near{12.0f, 0.0f, 0.0f};
    const auto said = [](const Actions& out, const char* text) {
        return std::any_of(out.log.begin(), out.log.end(),
                           [&](const std::string& l) { return l.find(text) != std::string::npos; });
    };
    const auto copy = [](Local l, std::optional<bool> lives) {
        l.boss_ours = false;
        l.boss_alive = lives;
        return l;
    };
    const std::string die1 = "InsideGanonCastle_Dungeon_BossDie_1";
    const std::string castle = "InsideGanonCastle";
    SUBCASE("2 to 5 players: each follower waits for its copy to die, then asks the setting") {
        for (std::uint8_t players = 2; players <= 5; ++players) {
            for (std::uint8_t self = 2; self <= players; ++self) {
                Director d;
                d.Receive(Scene(1, kGanondorf, proto::BossSceneKind::outro_start, owner_at, castle));
                Actions out = d.Tick(copy(At(near, self, false, castle), true), {}, 1'000'000);
                CHECK_FALSE(out.play);
                CHECK(said(out, "waiting for it to die here"));
                out = d.Tick(copy(At(near, self, false, castle), false), {}, 1'300'000);
                CHECK(out.play == std::optional<std::string>(die1));
                out = d.Tick(copy(At(near, self, true, castle), false), Took(die1.c_str()), 1'400'000);
                CHECK_FALSE(out.play);
                CHECK(d.phase(kGanondorf) == Phase::outro);
                CHECK(out.refuse_deaths == 0);
            }
        }
    }
    SUBCASE("the copy's own ask held by the gate meanwhile: no flow alone, the setting once it reads dead") {
        Director d;
        d.Receive(Scene(1, kGanondorf, proto::BossSceneKind::outro_start, owner_at, castle));
        d.Tick(copy(At(near, 2, false, castle), true), {}, 1'000'000);
        // (the same tick our copy reads dead: the setting, asked by us, so the gate lets it through)
        Actions out = d.Tick(copy(At(near, 2, false, castle), false), {Request{die1, false}}, 1'100'000);
        CHECK(out.play == std::optional<std::string>(die1));
        CHECK(out.refuse_deaths == 0);  // nothing played here yet: never refused
        out = d.Tick(copy(At(near, 2, true, castle), false), Took(die1.c_str()), 1'200'000);
        CHECK_FALSE(out.play);
        CHECK(d.phase(kGanondorf) == Phase::outro);
    }
    SUBCASE("our ask refused: asked again (10 s at most), never the flow alone") {
        Director d;
        d.Receive(Scene(1, kGanondorf, proto::BossSceneKind::outro_start, owner_at, castle));
        CHECK(d.Tick(copy(At(near, 2, false, castle), false), {}, 1'000'000).play == std::optional<std::string>(die1));
        std::uint64_t t = 1'100'000;
        for (; t < 1'000'000 + Director::kStageAskForUs; t += 100'000) {
            Actions out = d.Tick(copy(At(near, 2, false, castle), false), {Request{die1, false}}, t);
            CHECK(out.play == std::optional<std::string>(die1));
        }
        Actions out = d.Tick(copy(At(near, 2, false, castle), false), {Request{die1, false}}, t + 200'000);
        CHECK_FALSE(out.play);
        CHECK(said(out, "nothing more asked"));
        // Taken in time (another try): played, one death here.
        Director e;
        e.Receive(Scene(1, kGanondorf, proto::BossSceneKind::outro_start, owner_at, castle));
        e.Tick(copy(At(near, 3, false, castle), false), {}, 1'000'000);
        e.Tick(copy(At(near, 3, false, castle), false), {Request{die1, false}}, 1'100'000);
        out = e.Tick(copy(At(near, 3, true, castle), false), Took(die1.c_str()), 1'200'000);
        CHECK_FALSE(out.play);
        CHECK(e.phase(kGanondorf) == Phase::outro);
    }
    SUBCASE("the copy still alive: a longer wait, then the setting anyway (never the flow alone)") {
        Director d;
        d.Receive(Scene(1, kGanondorf, proto::BossSceneKind::outro_start, owner_at, castle));
        d.Tick(copy(At(near, 2, false, castle), true), {}, 1'000'000);
        CHECK_FALSE(d.Tick(copy(At(near, 2, false, castle), true), {}, 1'000'000 + Director::kCopyWaitUs).play);
        CHECK_FALSE(d.Tick(copy(At(near, 2, false, castle), true), {}, 1'000'000 + Director::kStageDeathWaitUs - 1).play);
        Actions out = d.Tick(copy(At(near, 2, false, castle), true), {}, 1'000'000 + Director::kStageDeathWaitUs);
        CHECK(out.play == std::optional<std::string>(die1));
        CHECK(said(out, "asking its own death anyway"));
    }
    SUBCASE("the owner (host or guest, the final hitter) runs its own death, a hand-over in flight asks the setting") {
        Director o;
        Local owner = At(near, 1, true, castle);
        owner.boss_ours = true;
        Actions out = o.Tick(owner, Took(die1.c_str()), 1'000'000);
        CHECK(o.phase(kGanondorf) == Phase::outro);
        CHECK_FALSE(out.send.empty());  // its outro_start goes to the others
        Director h;
        h.Receive(Scene(3, kGanondorf, proto::BossSceneKind::outro_start, owner_at, castle));
        Local mine = At(near, 1, false, castle);
        mine.boss_ours = true;
        mine.boss_alive = true;
        CHECK(h.Tick(mine, {}, 1'000'000).play == std::optional<std::string>(die1));
    }
    SUBCASE("Ganon's end in his field: BossDie_2, the Master Sword moment stays its own row") {
        Director g;
        g.Receive(Scene(1, 9, proto::BossSceneKind::outro_start, owner_at, "FinalBattleField"));
        CHECK(g.Tick(copy(At(near, 2, false, "FinalBattleField"), false), {}, 1'000'000).play ==
              std::optional<std::string>("InsideGanonCastle_Dungeon_BossDie_2"));
        const auto sword = CoopBossScenes::OfEvent("InsideGanonCastle_Dungeon_Boss_GetMasterSword");
        REQUIRE(sword);
        CHECK(sword->first != 9);
    }
    SUBCASE("far from the death (another room): a chat line, nothing played") {
        Director d;
        d.Receive(Scene(1, kGanondorf, proto::BossSceneKind::outro_start, owner_at, castle));
        CHECK_FALSE(d.Tick(copy(At(near, 2, false, "Kakariko"), false), {}, 1'000'000).play);
    }
}

TEST_CASE("build-boss-ganondorf-end-0144: Ganondorf's and Ganon's death scenes have their boss (BossOfScene), rooms unchanged") {
    // design-boss-softlocks-0144 1a: the glue read boss_ours / boss_alive only in the 8 rooms' scenes, so in
    // InsideGanonCastle and FinalBattleField they were never known and Join played the death flow alone.
    const auto castle = CoopBoss::BossOfScene("InsideGanonCastle");
    REQUIRE(castle);
    CHECK(castle->row == kGanondorf);
    CHECK(castle->room == nullptr);
    REQUIRE(castle->bodies.size() == 1);
    CHECK(castle->bodies[0] == "Enemy_DungeonBoss_Ganondorf");
    CHECK(castle->later.empty());
    CHECK(castle->appear.empty());
    const auto field = CoopBoss::BossOfScene("FinalBattleField");
    REQUIRE(field);
    CHECK(field->row == 9);
    CHECK(field->room == nullptr);
    REQUIRE(field->bodies.size() == 1);
    CHECK(field->bodies[0] == "Enemy_DungeonBoss_Ganon");
    REQUIRE(field->later.size() == 1);
    CHECK(field->later[0] == "Enemy_DungeonBoss_Ganon_SecondHalfBattle");
    const auto all = CoopBoss::AllBodies(*field);
    CHECK(all.size() == 2);
    // design-final-intro-late-0153 phase 2: while his death is kept for our game, its first half is never named dying.
    CHECK(CoopBoss::DyingBodies(*field, false) == all);
    const auto due = CoopBoss::DyingBodies(*field, true);
    REQUIRE(due.size() == 1);
    CHECK(due[0] == "Enemy_DungeonBoss_Ganon_SecondHalfBattle");
    // The 8 rooms as Rooms(), Bodies() and AppearBodies(); kRooms itself is not grown (doors, pull-in, arenas).
    CHECK(CoopBoss::Rooms().size() == 8);
    for (const auto& room : CoopBoss::Rooms()) {
        const auto sb = CoopBoss::BossOfScene(room.scene);
        REQUIRE(sb);
        CHECK(sb->row == room.index);
        CHECK(sb->room == &room);
        CHECK(sb->bodies.size() == CoopBoss::Bodies(room).size());
        CHECK(sb->appear.size() == CoopBoss::AppearBodies(room).size());
        CHECK(sb->later.empty());
    }
    CHECK_FALSE(CoopBoss::BossOfScene("Kakariko"));
    CHECK_FALSE(CoopBoss::BossOfScene("GanondorfStage"));
}

TEST_CASE("build-boss-ganondorf-end-0144: a stage death with the owner unknown asks the setting, never the flow alone") {
    // dev 655a12201 had no effect in a real game: boss_ours was always unknown there (nullopt) and Join picked
    // Dm_InsideGanonCastle_BossOut alone (bubba run.1.log:39238 'playing it here too'), which ends black.
    const Vec owner_at{0.0f, 0.0f, 0.0f};
    const Vec near{12.0f, 0.0f, 0.0f};
    const auto with = [](Local l, std::optional<bool> ours, std::optional<bool> lives) {
        l.boss_ours = ours;
        l.boss_alive = lives;
        return l;
    };
    const std::string die1 = "InsideGanonCastle_Dungeon_BossDie_1";
    const std::string die2 = "InsideGanonCastle_Dungeon_BossDie_2";
    struct Row {
        std::uint8_t boss;
        std::string scene;
        std::string setting;
    };
    for (const Row& row : {Row{kGanondorf, "InsideGanonCastle", die1}, Row{9, "FinalBattleField", die2}}) {
        CAPTURE(row.scene);
        SUBCASE("owner and life unknown: the setting at once") {
            Director d;
            d.Receive(Scene(1, row.boss, proto::BossSceneKind::outro_start, owner_at, row.scene));
            const Actions out = d.Tick(with(At(near, 2, false, row.scene), std::nullopt, std::nullopt), {}, 1'000'000);
            CHECK(out.play == std::optional<std::string>(row.setting));
            CHECK_FALSE(out.play == std::optional<std::string>(std::string(CoopBossScenes::Bosses()[row.boss].outro)));
        }
        SUBCASE("owner unknown, body read dead: the setting") {
            Director d;
            d.Receive(Scene(1, row.boss, proto::BossSceneKind::outro_start, owner_at, row.scene));
            CHECK(d.Tick(with(At(near, 2, false, row.scene), std::nullopt, false), {}, 1'000'000).play ==
                  std::optional<std::string>(row.setting));
        }
        SUBCASE("owner unknown, body alive: waits as a copy, then the setting (never the flow alone)") {
            Director d;
            d.Receive(Scene(1, row.boss, proto::BossSceneKind::outro_start, owner_at, row.scene));
            CHECK_FALSE(d.Tick(with(At(near, 2, false, row.scene), std::nullopt, true), {}, 1'000'000).play);
            CHECK_FALSE(
                d.Tick(with(At(near, 2, false, row.scene), std::nullopt, true), {}, 1'000'000 + Director::kCopyWaitUs).play);
            const Actions out = d.Tick(with(At(near, 2, false, row.scene), std::nullopt, true), {},
                                       1'000'000 + Director::kStageDeathWaitUs);
            CHECK(out.play == std::optional<std::string>(row.setting));
        }
        SUBCASE("a copy read dead: the setting, a live copy: waits") {
            Director d;
            d.Receive(Scene(1, row.boss, proto::BossSceneKind::outro_start, owner_at, row.scene));
            CHECK(d.Tick(with(At(near, 2, false, row.scene), false, false), {}, 1'000'000).play ==
                  std::optional<std::string>(row.setting));
            Director e;
            e.Receive(Scene(1, row.boss, proto::BossSceneKind::outro_start, owner_at, row.scene));
            CHECK_FALSE(e.Tick(with(At(near, 3, false, row.scene), false, true), {}, 1'000'000).play);
        }
    }
    SUBCASE("a boss rush stage (not the death scene) keeps the death flow, as before") {
        Director d;
        d.Receive(Scene(1, kGanondorf, proto::BossSceneKind::outro_start, owner_at, "GanondorfStage"));
        CHECK(d.Tick(with(At(near, 2, false, "GanondorfStage"), std::nullopt, std::nullopt), {}, 1'000'000).play ==
              std::optional<std::string>("Dm_InsideGanonCastle_BossOut"));
    }
    SUBCASE("a dungeon boss with the owner unknown keeps the death flow, as before (rooms unchanged)") {
        Director d;
        d.Receive(Scene(1, kGohma, proto::BossSceneKind::outro_start, kInRoom));
        CHECK(d.Tick(At(kInRoom, 2), {}, 1'000'000).play == std::optional<std::string>("Dm_Deku_BossOut"));
    }
}

TEST_CASE("boss scenes: T1: two games each owning a sister: the merge starts no death, her real death one") {
    constexpr std::uint8_t kTwinrova = 7;
    const std::string spirit = "SpiritTemple";
    const Vec in_room{0.0f, 140.0f, -157.8f};
    const auto outro_starts = [](const Actions& out) {
        return std::count_if(out.send.begin(), out.send.end(), [](const proto::BossScene& m) {
            return m.kind == proto::BossSceneKind::outro_start;
        });
    };
    Director a, b;
    CHECK_FALSE(a.StageChangePlaying());
    // Both games' sisters die: each game's own logic asks the merge.
    Actions out = a.Tick(At(in_room, 1, true, spirit), Took("SageOfSpirit_BossChange"), 1'000'000);
    CHECK(outro_starts(out) == 0);
    out = b.Tick(At(in_room, 2, true, spirit), Took("SageOfSpirit_BossChange"), 1'000'000);
    CHECK(outro_starts(out) == 0);
    out = a.Tick(At(in_room, 1, true, spirit), {}, 2'000'000);
    CHECK(outro_starts(out) == 0);
    CHECK(a.StageChangePlaying());
    CHECK(b.StageChangePlaying());
    CHECK(a.phase(kTwinrova) == Phase::none);
    // The merge over: no stage change plays; the fused Twinrova dies in A's game: one death.
    a.Tick(At(in_room, 1, false, spirit), {}, 30'000'000);
    CHECK_FALSE(a.StageChangePlaying());
    out = a.Tick(At(in_room, 1, true, spirit), Took("Dm_SpiritTemple_BossOut"), 90'000'000);
    CHECK(outro_starts(out) == 1);
    CHECK_FALSE(a.StageChangePlaying());
}

// build-boss-morpha-room-0144 (A1): a Link who was in Morpha's room and stands in a corner of its square walkway
// (outside the 20 m circle) is not moved to the room's start (an island); one past the boss door is.
namespace {

constexpr std::uint8_t kMorphaBoss = 5;
const std::string kWater = "WaterTemple";

Local AtWater(const Vec& p) {
    Local l = At(p, 2, false, kWater);
    l.boss_made = true;
    return l;
}

} // namespace

TEST_CASE("build-boss-morpha-room-0144: a corner of Morpha's room is no reason to move, the door is") {
    const auto* room = CoopBoss::RoomByIndex(kMorphaBoss);
    REQUIRE(room != nullptr);
    const Vec centre{room->centre_x, 131.4f, room->centre_z};
    const Vec corner{room->centre_x + 19.0f, 131.4f, room->centre_z + 19.0f};
    const Vec walkway{room->centre_x + 16.3f, 131.7f, room->centre_z + 12.4f};
    const Vec out_door{-4.5f, 131.4f, -70.0f};
    Director b;
    b.Receive(Scene(1, kMorphaBoss, proto::BossSceneKind::intro_start, centre, kWater));
    b.Receive(Scene(1, kMorphaBoss, proto::BossSceneKind::intro_end, centre, kWater));
    std::uint64_t t = 1'000'000;
    b.Tick(AtWater(centre), {}, t);
    REQUIRE(b.phase(kMorphaBoss) == Phase::fight);
    for (const Vec& p : {corner, walkway}) {
        for (int i = 0; i < 10; ++i) {
            t += 3'100'000;
            CHECK_FALSE(b.Tick(AtWater(p), {}, t).move_to);
        }
    }
    {
        // A frame without a position (a load, a menu) keeps was_in: the corner again is still no reason to move.
        Local none = AtWater(corner);
        none.position.reset();
        t += 3'100'000;
        b.Tick(none, {}, t);
        t += 3'100'000;
        CHECK_FALSE(b.Tick(AtWater(corner), {}, t).move_to);
    }
    t += 3'100'000;
    CHECK(b.Tick(AtWater(out_door), {}, t).move_to);  // out of the door: brought back
    // Once out of the door, a corner is reached only through it again: until back in, it moves as before.
    Director c;
    c.Receive(Scene(1, kMorphaBoss, proto::BossSceneKind::intro_start, centre, kWater));
    c.Receive(Scene(1, kMorphaBoss, proto::BossSceneKind::intro_end, centre, kWater));
    CHECK(c.Tick(AtWater(Vec{-4.5f, 131.4f, -66.0f}), {}, 1'000'000).move_to);  // never in, before the door
}

TEST_CASE("fix-twinrova-join-stage2-0144: a game that comes in during Twinrova's stage 2 asks the sisters' merge itself") {
    constexpr std::uint8_t kTwinrova = 7;
    constexpr std::uint8_t kMerge = 10;
    const std::string spirit = "SpiritTemple";
    const Vec in_room{0.0f, 140.0f, -157.8f};
    const std::optional<std::string> merge("SageOfSpirit_BossChange");
    // made: CoopObjects::LastBossAlive of Koume and Kotake as the glue reads it (true: the sisters live here).
    const auto at = [&](std::uint8_t self, bool event, std::optional<bool> made, std::string scene = "SpiritTemple") {
        Local l = At(in_room, self, event, std::move(scene));
        l.boss_made = made;
        return l;
    };
    const auto from = [](proto::BossScene m, std::uint8_t player) {
        m.player_number = player;
        return m;
    };
    // A game in the fight from its start: its intro (the door event made the sisters), then, with merge, the
    // sisters' merge its own logic asked (stage 2: the sisters are gone). What it sent, as the others hear it.
    const auto fought = [&](Director& d, std::uint8_t self, bool with_merge) {
        std::vector<proto::BossScene> sent;
        const auto keep = [&](const Actions& o) {
            for (const auto& m : o.send) sent.push_back(from(m, self));
        };
        keep(d.Tick(at(self, true, true), Took("Dm_SpiritTemple_BossIn"), 1'000'000));
        keep(d.Tick(at(self, true, true), {}, 2'000'000));
        keep(d.Tick(at(self, false, true), {}, 20'000'000));
        if (with_merge) {
            keep(d.Tick(at(self, true, false), Took("SageOfSpirit_BossChange"), 30'000'000));
            keep(d.Tick(at(self, true, false), {}, 31'000'000));
            keep(d.Tick(at(self, false, false), {}, 45'000'000));
        }
        return sent;
    };
    // A game that never heard the fight: its own door event makes the sisters and starts the intro; what it sends.
    const auto late_start = [&](Director& l, std::uint8_t self, std::uint64_t t) {
        const Actions o = l.Tick(at(self, true, true), Took("Dm_SpiritTemple_BossIn"), t);
        REQUIRE(o.send.size() == 1);
        return from(o.send[0], self);
    };
    const auto answer = [&](Director& d, std::uint8_t self, const proto::BossScene& start, std::uint64_t t,
                            bool event = false, std::optional<bool> made = false, bool fused = true) {
        d.Receive(start);
        std::vector<proto::BossScene> out;
        Local l = at(self, event, made);
        l.boss_later = fused;  // CoopObjects::LastBossOnWalk of the fused Twinrova, as the glue reads it
        for (const auto& m : d.Tick(l, {}, t).send) out.push_back(from(m, self));
        return out;
    };
    const auto of_merge = [](const std::vector<proto::BossScene>& told) {
        return std::count_if(told.begin(), told.end(), [](const proto::BossScene& m) { return m.boss == kMerge; });
    };
    // A game with the fight on here walks in through the boss door again: the sisters are made, what it sends.
    const auto back_in = [&](Director& d, std::uint8_t self, std::uint64_t t) {
        std::vector<proto::BossScene> out;
        for (const auto& m : d.Tick(at(self, true, true), Took("Dm_SpiritTemple_BossIn"), t).send) {
            out.push_back(from(m, self));
        }
        d.Tick(at(self, true, true), {}, t + 200'000);
        return out;
    };
    const auto merges_asked = [&](Director& l, std::uint8_t self, std::uint64_t from_t, std::uint64_t to_t) {
        int n = 0;
        for (std::uint64_t t = from_t; t <= to_t; t += 500'000) n += l.Tick(at(self, false, true), {}, t).play == merge;
        return n;
    };

    SUBCASE("joins in stage 2: told of the merge, asks it once its intro is over, then never again") {
        Director a, late;
        fought(a, 1, true);
        const auto told = answer(a, 1, late_start(late, 2, 60'000'000), 60'100'000);
        REQUIRE(told.size() == 2);
        CHECK(told[0].boss == kTwinrova);
        CHECK(told[1].boss == kMerge);
        CHECK(told[1].kind == proto::BossSceneKind::intro_end);
        for (const auto& m : told) late.Receive(m);
        Actions out = late.Tick(at(2, true, true), {}, 60'200'000);
        CHECK(out.skip);              // its intro: the fight is on
        CHECK_FALSE(out.play);        // not while its event runs
        CHECK(late.phase(kMerge) == Phase::fight);
        out = late.Tick(at(2, false, true), {}, 61'000'000);
        CHECK(out.play == merge);     // the game's own merge event: its flow makes the fused Twinrova here
        CHECK(out.send.empty());      // nothing told: the others are past it
        out = late.Tick(at(2, true, true), Took("SageOfSpirit_BossChange"), 61'100'000);
        CHECK_FALSE(out.skip);        // a stage change plays out
        CHECK(out.send.empty());
        CHECK(late.StageChangePlaying());
        late.Tick(at(2, false, false), {}, 80'000'000);
        CHECK(merges_asked(late, 2, 81'000'000, 120'000'000) == 0);
        CHECK(late.phase(kTwinrova) == Phase::fight);
    }
    SUBCASE("comes back (a rejoin resets what it knew): the same") {
        Director a, late;
        fought(a, 1, true);
        fought(late, 2, true);
        late.Reset();
        for (const auto& m : answer(a, 1, late_start(late, 2, 60'000'000), 60'100'000)) late.Receive(m);
        late.Tick(at(2, true, true), {}, 60'200'000);
        CHECK(merges_asked(late, 2, 61'000'000, 61'000'000) == 1);
    }
    SUBCASE("joins at the merge (it plays in the others' games): told, asks it when free") {
        Director a, late;
        fought(a, 1, false);
        a.Tick(at(1, true, false), Took("SageOfSpirit_BossChange"), 30'000'000);
        a.Tick(at(1, true, false), {}, 31'000'000);
        const auto told = answer(a, 1, late_start(late, 2, 32'000'000), 32'100'000, true, false, false);
        REQUIRE(told.size() == 2);
        for (const auto& m : told) late.Receive(m);
        late.Tick(at(2, true, true), {}, 32'200'000);
        CHECK(merges_asked(late, 2, 33'000'000, 33'000'000) == 1);
    }
    SUBCASE("joins in stage 1: nothing told of the merge, nothing asked") {
        Director a, late;
        fought(a, 1, false);
        const auto told = answer(a, 1, late_start(late, 2, 25'000'000), 25'100'000, false, true, false);
        REQUIRE(told.size() == 1);
        CHECK(told[0].boss == kTwinrova);
        for (const auto& m : told) late.Receive(m);
        late.Tick(at(2, true, true), {}, 25'200'000);
        CHECK(merges_asked(late, 2, 26'000'000, 40'000'000) == 0);
        CHECK(late.phase(kMerge) == Phase::none);
    }
    SUBCASE("after her death: nothing told of the merge, nothing asked") {
        Director a, late;
        fought(a, 1, true);
        a.Tick(at(1, true, false), Took("Dm_SpiritTemple_BossOut"), 50'000'000);
        const auto told = answer(a, 1, late_start(late, 2, 52'000'000), 52'100'000, true, false);
        CHECK(std::none_of(told.begin(), told.end(), [](const proto::BossScene& m) { return m.boss == kMerge; }));
        for (const auto& m : told) late.Receive(m);
        late.Tick(at(2, true, true), {}, 52'200'000);
        CHECK(merges_asked(late, 2, 53'000'000, 70'000'000) == 0);
    }
    SUBCASE("in the session but away during the merge, walks in later: asks it then") {
        Director a, late;
        for (const auto& m : fought(a, 1, true)) late.Receive(m);
        late.Tick(at(2, false, std::nullopt, "Kakariko"), {}, 46'000'000);  // away: nothing played
        CHECK(late.phase(kMerge) == Phase::fight);
        const Actions out = late.Tick(at(2, true, true), Took("Dm_SpiritTemple_BossIn"), 60'000'000);
        CHECK(out.skip);
        // Asked anew (fix-twinrova-wipe-catch-up-0153): the merge it heard of may be of a try that is over.
        REQUIRE(out.send.size() == 1);
        CHECK(out.send[0].boss == kTwinrova);
        CHECK(out.send[0].start_in_ms == proto::kBossSceneAskStages);
        const auto told = answer(a, 1, from(out.send[0], 2), 60'100'000);
        REQUIRE(told.size() == 1);  // the stage alone: our game knows the fight is on
        CHECK(told[0].boss == kMerge);
        late.Receive(told[0]);
        CHECK(merges_asked(late, 2, 61'000'000, 61'000'000) == 1);
    }
    SUBCASE("fix-twinrova-wipe-catch-up-0153: wiped in stage 2, back in the temple with nothing made: tells nothing") {
        for (const std::optional<bool> made : {std::optional<bool>(false), std::optional<bool>()}) {
            Director a, late;
            fought(a, 1, true);
            const auto told = answer(a, 1, late_start(late, 2, 60'000'000), 60'100'000, false, made, false);
            CHECK(told.size() == 1);
            CHECK(told[0].boss == kTwinrova);
            for (const auto& m : told) late.Receive(m);
            late.Tick(at(2, true, true), {}, 60'200'000);
            CHECK(merges_asked(late, 2, 61'000'000, 90'000'000) == 0);  // its own first stage
        }
    }
    SUBCASE("fix-twinrova-wipe-catch-up-0153: still on the Game Over screen, the fused Twinrova behind it: tells nothing") {
        Director a, late, b;
        fought(a, 1, true);
        fought(b, 3, true);
        const auto start = late_start(late, 2, 60'000'000);
        const auto asked = back_in(b, 3, 60'000'000);
        REQUIRE(asked.size() == 1);
        Local dead = at(1, false, false);
        dead.boss_later = true;
        dead.link_dead = true;
        a.Receive(start);
        Actions out = a.Tick(dead, {}, 60'100'000);
        REQUIRE(out.send.size() == 1);
        CHECK(out.send[0].boss == kTwinrova);
        a.Receive(asked[0]);
        CHECK(a.Tick(dead, {}, 60'200'000).send.empty());
        dead.link_dead = false;  // up in the fight: past it
        a.Receive(asked[0]);
        CHECK(of_merge(a.Tick(dead, {}, 60'300'000).send) == 1);
    }
    SUBCASE("fix-twinrova-wipe-catch-up-0153: two games, one away at the merge, the other wiped: a fresh fight for both") {
        Director a, b;
        for (const auto& m : fought(a, 1, true)) b.Receive(m);
        b.Tick(at(2, false, std::nullopt, "Kakariko"), {}, 46'000'000);
        REQUIRE(b.phase(kMerge) == Phase::fight);
        SUBCASE("the one that was away goes in first") {
            const auto asked = back_in(b, 2, 120'000'000);
            CHECK(asked.size() == 1);
            for (const auto& q : asked) CHECK(answer(a, 1, q, 120'300'000, false, false, false).empty());
            CHECK(merges_asked(b, 2, 121'000'000, 150'000'000) == 0);
        }
        SUBCASE("the wiped one goes in first") {
            back_in(a, 1, 110'000'000);
            const auto asked = back_in(b, 2, 120'000'000);
            CHECK(asked.size() == 1);
            for (const auto& q : asked) CHECK(answer(a, 1, q, 120'300'000, false, true, false).empty());
            CHECK(merges_asked(b, 2, 121'000'000, 150'000'000) == 0);
        }
        SUBCASE("its own sisters deleted when it walked out (they still read alive): nothing asked at the door") {
            Local l = at(2, false, true);
            l.boss_gone = true;
            for (std::uint64_t t = 120'000'000; t < 140'000'000; t += 500'000) CHECK_FALSE(b.Tick(l, {}, t).play);
        }
    }
    SUBCASE("fix-twinrova-wipe-catch-up-0153: down and back twice within a minute while the others are in stage 2") {
        Director a, b;
        fought(a, 1, true);
        fought(b, 2, true);
        for (const std::uint64_t t : {60'000'000ull, 90'000'000ull}) {  // (the second: its intro ran 28 s ago)
            const auto asked = back_in(b, 2, t);
            CHECK(asked.size() == 1);
            for (const auto& q : asked) {
                for (const auto& m : answer(a, 1, q, t + 300'000)) b.Receive(m);
            }
            CHECK(merges_asked(b, 2, t + 2'000'000, t + 2'000'000) == 1);
            b.Tick(at(2, true, true), Took("SageOfSpirit_BossChange"), t + 2'100'000);
            b.Tick(at(2, true, false), {}, t + 2'200'000);
            b.Tick(at(2, false, false), {}, t + 20'000'000);
            CHECK(merges_asked(b, 2, t + 21'000'000, t + 25'000'000) == 0);
        }
    }
    SUBCASE("fix-twinrova-wipe-catch-up-0153: asked while the only one past it cannot tell: told a moment later, once") {
        for (const bool menu : {true, false}) {  // (its scene unread; the merge just over, the fused one not walked yet)
            for (const int then : {0, 1, 2, 3}) {
                Director a, b;
                fought(a, 1, true);
                fought(b, 2, true);
                const auto asked = back_in(b, 2, 120'000'000);
                REQUIRE(asked.size() == 1);
                Local l = at(1, false, false);
                l.boss_later = false;
                if (menu) l.scene.reset();
                a.Receive(asked[0]);
                CHECK(a.Tick(l, {}, 120'100'000).send.empty());
                Local up = at(1, false, false);
                up.boss_later = true;
                if (then == 0) {  // she stands there: told, once
                    const Actions out = a.Tick(up, {}, 122'000'000);
                    REQUIRE(of_merge(out.send) == 1);
                    b.Receive(from(out.send[0], 1));
                    CHECK(merges_asked(b, 2, 123'000'000, 123'000'000) == 1);
                    CHECK(a.Tick(up, {}, 123'000'000).send.empty());
                } else if (then == 1) {  // its Link died meanwhile (a wipe): nothing, also once up in the next try
                    Local dead = up;
                    dead.link_dead = true;
                    CHECK(a.Tick(dead, {}, 121'000'000).send.empty());
                    CHECK(a.Tick(up, {}, 122'000'000).send.empty());
                } else if (then == 2) {  // its sisters are made again: nothing
                    CHECK(a.Tick(at(1, false, true), {}, 121'000'000).send.empty());
                    CHECK(a.Tick(up, {}, 122'000'000).send.empty());
                } else {  // too long ago: nothing
                    CHECK(a.Tick(up, {}, 131'000'000).send.empty());
                }
            }
        }
    }
    SUBCASE("fix-twinrova-wipe-catch-up-0153: an answer to another's question does not drop our shared start of it") {
        Director b;
        fought(b, 2, false);
        proto::BossScene start;
        start.player_number = 1;
        start.scene = spirit;
        start.boss = kMerge;
        start.kind = proto::BossSceneKind::intro_start;
        start.position = {in_room.x, in_room.y, in_room.z};
        start.start_in_ms = 400;
        b.Receive(start);
        CHECK_FALSE(b.Tick(at(2, false, false), {}, 30'000'000).play);
        start.kind = proto::BossSceneKind::intro_end;
        start.start_in_ms = 0;
        b.Receive(start);
        CHECK_FALSE(b.Tick(at(2, false, false), {}, 30'100'000).play);
        CHECK(b.Tick(at(2, false, false), {}, 30'500'000).play == merge);
    }
    SUBCASE("fix-twinrova-wipe-catch-up-0153: the question starts nothing in a game that knows no fight") {
        Director a, b, fresh;
        fought(a, 1, true);
        fought(b, 2, true);
        const auto asked = back_in(b, 2, 120'000'000);
        REQUIRE(asked.size() == 1);
        fresh.Receive(asked[0]);
        const Actions out = fresh.Tick(at(3, false, false), {}, 120'100'000);
        CHECK(out.send.empty());
        CHECK_FALSE(out.play);
        CHECK_FALSE(out.move_to);
        CHECK(fresh.phase(kTwinrova) == Phase::none);
        // The starter reconnected in stage 2 (it lost what it knew): the fused Twinrova stands there, it answers.
        a.Reset();
        CHECK(of_merge(answer(a, 1, asked[0], 120'200'000)) == 1);
        CHECK(a.phase(kTwinrova) == Phase::none);
    }
    SUBCASE("2 to 5 players: every game past it answers, the late one asks once a round, at most 5 tries") {
        std::array<Director, 4> others;
        Director late;
        const proto::BossScene start = late_start(late, 5, 60'000'000);
        for (std::size_t i = 0; i < others.size(); ++i) {
            fought(others[i], static_cast<std::uint8_t>(i + 1), true);
            for (const auto& m : answer(others[i], static_cast<std::uint8_t>(i + 1), start, 60'100'000)) {
                late.Receive(m);
            }
        }
        late.Tick(at(5, true, true), {}, 60'200'000);
        CHECK(late.Tick(at(5, false, true), {}, 61'000'000).play == merge);
        CHECK_FALSE(late.Tick(at(5, false, true), {}, 61'500'000).play);  // one ask a round
        // Not taken (another event of ours held the manager): asked again, 5 tries in all.
        late.Tick(at(5, false, true), {Request{"SageOfSpirit_BossChange", false}}, 61'600'000);
        CHECK(merges_asked(late, 5, 63'000'000, 80'000'000) == 4);
    }
    SUBCASE("a game whose sisters are dead or gone asks nothing (its own logic asks the merge)") {
        Director a, late;
        fought(a, 1, true);
        for (const auto& m : answer(a, 1, late_start(late, 2, 60'000'000), 60'100'000)) late.Receive(m);
        late.Tick(at(2, true, true), {}, 60'200'000);
        CHECK_FALSE(late.Tick(at(2, false, false), {}, 61'000'000).play);
        CHECK_FALSE(late.Tick(at(2, false, std::nullopt), {}, 62'000'000).play);
    }
    SUBCASE("a wipe: our game made the sisters again after its own merge: asks nothing, tells nothing") {
        Director a, late;
        fought(a, 1, true);
        CHECK(a.Tick(at(1, true, true), Took("Dm_SpiritTemple_BossIn"), 100'000'000).skip);
        CHECK(merges_asked(a, 1, 120'000'000, 140'000'000) == 0);
        CHECK(a.phase(kMerge) == Phase::none);
        const auto told = answer(a, 1, late_start(late, 2, 150'000'000), 150'100'000, false, true, false);
        CHECK(std::none_of(told.begin(), told.end(), [](const proto::BossScene& m) { return m.boss == kMerge; }));
    }
    SUBCASE("solo: its own merge, nothing asked again") {
        Director a;
        fought(a, 1, true);
        CHECK(merges_asked(a, 1, 50'000'000, 80'000'000) == 0);
        Director b;
        fought(b, 1, false);
        CHECK(merges_asked(b, 1, 21'000'000, 80'000'000) == 0);
    }
}

TEST_CASE("fix-boss-end-hold-0144: in a stage with the boss here, another's death lets our boss's own end through, no cutscene alone") {
    // rca-twinrova-downed-end-0144: in TwinrovaStage the cutscene alone was asked (and dropped as played), while our
    // copy's own SageOfSpirit_BossEnd was held 90 s by the ask gate. Now its own Die settings are let through.
    const std::array<std::vector<std::string>, 8> kDie{{
        {"InsideTheDekuTree_BossDie", "InsideTheDekuTree_BossDie_DreamWorld"},
        {"Get_StoneOfFire_DefeatBoss"},
        {"Get_StoneOfWater_DestroyBoss"},
        {"ForestTemple_SageOfForest_PhantomGanonDefeat"},
        {"SageOfFire_DefeatBoss"},
        {"Demo_SageOfWater_BossDefeat"},
        {"ShadowTemple_BossWin"},
        {"SageOfSpirit_BossEnd"},
    }};
    const Vec starter{0.0f, 0.0f, 0.0f};
    const Vec near{10.0f, 0.0f, 0.0f};
    for (std::uint8_t row = 0; row < kDie.size(); ++row) {
        CAPTURE(int(row));
        const std::string stage = "RematchStage" + std::to_string(row);
        Local l = At(near, 2, false, stage);
        l.boss_walked = static_cast<std::uint16_t>(1u << row);
        Director d;
        d.Receive(Scene(1, row, proto::BossSceneKind::outro_start, starter, stage));
        Actions out = d.Tick(l, {}, 1'000'000);
        CHECK_FALSE(out.play);  // never the cutscene alone at once
        CHECK(out.let_ask == kDie[row]);
        // Our copy's own ask is taken: nothing more asked, nothing let through any more.
        const std::string own = kDie[row][0];
        out = d.Tick(l, Took(own.c_str()), 1'100'000);
        CHECK_FALSE(out.play);
        CHECK(out.let_ask.empty());
        l.event = true;
        CHECK_FALSE(d.Tick(l, {}, 1'200'000).play);
        l.event = false;
        CHECK_FALSE(d.Tick(l, {}, 1'300'000 + Director::kOwnAskWaitUs).play);
    }
    SUBCASE("no own ask taken within 6 s: the death flow alone, once") {
        Local l = At(near, 2, false, "TwinrovaStage");
        l.boss_walked = 1u << 7;
        Director d;
        d.Receive(Scene(1, 7, proto::BossSceneKind::outro_start, starter, "TwinrovaStage"));
        CHECK_FALSE(d.Tick(l, {}, 1'000'000).play);
        CHECK_FALSE(d.Tick(l, {}, 1'000'000 + Director::kOwnAskWaitUs - 1).play);
        Actions out = d.Tick(l, {}, 1'000'000 + Director::kOwnAskWaitUs);
        CHECK(out.play == std::optional<std::string>(std::string(CoopBossScenes::Bosses()[7].outro)));
        for (std::uint64_t t = 1'000'000 + Director::kOwnAskWaitUs + 100'000; t < 30'000'000; t += 100'000) {
            CHECK_FALSE(d.Tick(l, {Request{"SageOfSpirit_BossEnd", false}}, t).play);
        }
    }
    SUBCASE("the boss not in our walk: the death flow, as before") {
        Director d;
        d.Receive(Scene(1, 7, proto::BossSceneKind::outro_start, starter, "TwinrovaStage"));
        CHECK(d.Tick(At(near, 2, false, "TwinrovaStage"), {}, 1'000'000).play ==
              std::optional<std::string>(std::string(CoopBossScenes::Bosses()[7].outro)));
    }
}

TEST_CASE("fix-boss-end-hold-0144: 300 refused asks of a held end: at most one cutscene ask, at most 3 lines") {
    const Vec starter{0.0f, 0.0f, 0.0f};
    const Vec near{10.0f, 0.0f, 0.0f};
    for (const bool walked : {true, false}) {
        CAPTURE(walked);
        Local l = At(near, 2, false, "TwinrovaStage");
        l.boss_walked = walked ? (1u << 7) : 0u;
        Director d;
        d.Receive(Scene(1, 7, proto::BossSceneKind::outro_start, starter, "TwinrovaStage"));
        const std::string flow(CoopBossScenes::Bosses()[7].outro);
        Actions first = d.Tick(l, {}, 1'000'000);
        int cutscene = first.play == std::optional<std::string>(flow) ? 1 : 0;
        std::size_t lines = 0;
        for (int i = 1; i <= 300; ++i) {
            Actions out = d.Tick(l, {Request{"SageOfSpirit_BossEnd", false}}, 1'000'000 + std::uint64_t(i) * 16'000);
            if (out.play == std::optional<std::string>(flow)) ++cutscene;
            lines += out.log.size();
        }
        // The walked game asks none (its copy's own end is let through); the other asks its first and, after the
        // refusal, the fallback once: never one per refusal.
        CHECK(cutscene <= (walked ? 0 : 2));
        CHECK(lines <= (walked ? 3u : 4u));  // (+1: the other game's fallback line)
    }
}

TEST_CASE("fix-gohma-one-starter-0152: her Appear is let through by an intro another game started only in a stage") {
    // In her own room that intro is the door's cutscene: her Appear after it is her owner's to ask (the ask gate).
    Director d;
    d.Receive(Scene(1, kGohma, proto::BossSceneKind::intro_start, kInRoom));
    CHECK(d.Tick(At(kInRoom, 2), {}, 1'000'000).let_ask.empty());
    // The boss rush's stage has no door: its asker's Appear is the intro (fix-boss-end-hold-0144).
    Director stage;
    const Vec at{0.0f, 0.0f, 0.0f};
    stage.Receive(Scene(1, kGohma, proto::BossSceneKind::intro_start, at, "GohmaStage"));
    Actions out = stage.Tick(At(at, 2, false, "GohmaStage"), {}, 1'000'000);
    CHECK(std::find(out.let_ask.begin(), out.let_ask.end(), "InsideTheDekuTree_BossAppear") != out.let_ask.end());
    out = stage.Tick(At(at, 2, false, "GohmaStage"), Took("InsideTheDekuTree_BossAppear"), 1'200'000);
    CHECK(out.let_ask.empty());
}

TEST_CASE("fix-ganon-p2-starter-0144 P1: Ganon's settings name the body whose performer asks them, others none") {
    CHECK(CoopBossScenes::StarterBody("InsideGanonCastle_Dungeon_Boss_GetMasterSword") == "Enemy_DungeonBoss_Ganon");
    CHECK(CoopBossScenes::StarterBody("InsideGanonCastle_Dungeon_BossDie_2") == "Enemy_DungeonBoss_Ganon_SecondHalfBattle");
    CHECK(CoopBossScenes::StarterBody("InsideGanonCastle_Dungeon_BossBind0") == "Enemy_DungeonBoss_Ganon_SecondHalfBattle");
    for (const char* s : {"SageOfSpirit_BossChange", "SageOfSpirit_BossEnd", "InsideGanonCastle_Dungeon_BossDie_1",
                          "Dm_FinalBattle_BossOut", "Dm_FinalBattle_BossIn", "InsideTheDekuTree_BossDie", ""}) {
        CHECK(CoopBossScenes::StarterBody(s).empty());
    }
}

TEST_CASE("fix-held-intro-asker-0153: a boss's held appear setting is asked through its room's asker, others not") {
    // Phantom Ganon: the starter's held ask, asked again at the shared start, names a setting with an asker's place.
    Director d;
    Local l = At(kInRoom, 1);
    const auto* room = CoopBoss::RoomByIndex(3);
    l.scene = "ForestTemple";
    l.position = Vec{room->centre_x, room->y_low + 1.0f, room->centre_z};
    l.others = true;  // (alone nothing is held)
    l.rtt_ms = 100;
    l.boss_made = true;
    constexpr const char* kAppear = "ForestTemple_SageOfForest_PhantomGanonAppearance";
    d.Tick(l, {}, 1'000'000);
    d.Tick(l, {{kAppear, false, false}}, 1'100'000);
    std::optional<std::string> asked;
    for (std::uint64_t t = 1'200'000; t < 2'000'000 && !asked; t += 50'000) asked = d.Tick(l, {}, t).play;
    REQUIRE(asked);
    CHECK(*asked == kAppear);
    REQUIRE(CoopBossScenes::StarterAsker(*asked));
    CHECK((*CoopBossScenes::StarterAsker(*asked))[0] == doctest::Approx(-9.0f));

    // Every boss whose room's asker makes it.
    for (const char* s : {"Get_StoneOfFire_AppearBoss", "SageOfFire_BossAppear", "Demo_SageOfWater_BossAppears",
                          "ShadowTemple_BossAppear", "SageOfSpirit_BossStart"}) {
        CAPTURE(s);
        CHECK(CoopBossScenes::StarterAsker(s));
        CHECK(CoopBossScenes::StarterBody(s).empty());
    }
    // Barinade's door asks hers; the flows, deaths and stage changes are no room asker's.
    for (const char* s : {"Get_StoneOfWater_BossAppear", "Dm_ForestTemple_BossIn", "SageOfFire_DefeatBoss",
                          "SageOfSpirit_BossChange", "InsideGanonCastle_Dungeon_BossBind0", ""}) {
        CAPTURE(s);
        CHECK_FALSE(CoopBossScenes::StarterAsker(s));
    }
}

// fix-twinrova-merge-0144 (rca-twinrova-no-merge-0144 (3)): both sisters dead with no hit read (a test kill, a death
// given to the Life step): no game asked the merge. The owner's game sets a sister's own merge flag after 1 s.
namespace {
const Vec kSpiritRoom{0.0f, 140.0f, -157.8f};
constexpr std::uint8_t kMergeRow = 10;
const std::optional<std::string> kKotakeBody("Enemy_DungeonBoss_Kotake");
Local Sisters(std::uint8_t self, bool dead, bool ours, bool event = false) {
    Local l = At(kSpiritRoom, self, event, "SpiritTemple");
    l.sisters_dead = dead;
    l.sisters_alive = !dead;
    l.sisters_ours = ours;
    l.sister_body = *kKotakeBody;
    return l;
}
bool Logged(const Actions& a, const std::string& what) {
    return std::any_of(a.log.begin(), a.log.end(), [&](const std::string& l) { return l.find(what) != std::string::npos; });
}
}  // namespace

TEST_CASE("fix-twinrova-merge-0144: both sisters dead, no merge for 1 s: the owner's game sets one sister's merge flag") {
    Director d;
    d.Tick(Sisters(1, false, true), {}, 1'000'000);
    SUBCASE("set after 1 s, 3 s apart, 3 at most, the ask through her performer once at 10 s") {
        CHECK_FALSE(d.Tick(Sisters(1, true, true), {}, 10'000'000).merge_flag);
        CHECK_FALSE(d.Tick(Sisters(1, true, true), {}, 10'900'000).merge_flag);
        Actions out = d.Tick(Sisters(1, true, true), {}, 11'000'000);
        CHECK(out.merge_flag == kKotakeBody);
        CHECK(Logged(out, "the sisters died with no hit read: Kotake's own merge flag set (1 of 3)"));
        int sets = 1, body = 0;
        for (std::uint64_t t = 11'500'000; t <= 60'000'000; t += 500'000) {
            const Actions o = d.Tick(Sisters(1, true, true), {}, t);
            sets += o.merge_flag ? 1 : 0;
            if (o.body_ask) {
                ++body;
                CHECK(o.body_ask->first == "SageOfSpirit_BossChange");
                CHECK(o.body_ask->second == *kKotakeBody);
                CHECK(t >= 20'000'000);
            }
            CHECK_FALSE(o.play);
        }
        CHECK(sets == 3);
        CHECK(body == 1);
    }
    SUBCASE("a merge taken before that: nothing set, nothing asked") {
        d.Tick(Sisters(1, true, true), {}, 10'000'000);
        d.Tick(Sisters(1, true, true, true), Took("SageOfSpirit_BossChange"), 10'500'000);
        for (std::uint64_t t = 11'000'000; t <= 40'000'000; t += 500'000) {
            const Actions o = d.Tick(Sisters(1, true, true, t < 20'000'000), {}, t);
            CHECK_FALSE(o.merge_flag);
            CHECK_FALSE(o.body_ask);
        }
    }
    SUBCASE("the fused Twinrova here, an event running, or a sister alive: nothing") {
        for (std::uint64_t t = 10'000'000; t <= 40'000'000; t += 500'000) {
            Local l = Sisters(1, true, true);
            l.twinrova_walked = t < 20'000'000;
            l.event = t >= 20'000'000 && t < 30'000'000;
            if (t >= 30'000'000) {
                l.sisters_dead = false;
                l.sisters_alive = true;
            }
            const Actions o = d.Tick(l, {}, t);
            CHECK_FALSE(o.merge_flag);
            CHECK_FALSE(o.body_ask);
        }
    }
    SUBCASE("Solo / no session: the glue reads no sisters, nothing is ever set") {
        for (std::uint64_t t = 10'000'000; t <= 40'000'000; t += 500'000) {
            Local l = At(kSpiritRoom, 1, false, "SpiritTemple");
            const Actions o = d.Tick(l, {}, t);
            CHECK_FALSE(o.merge_flag);
            CHECK_FALSE(o.body_ask);
        }
    }
}

TEST_CASE("fix-twinrova-merge-0144: a copy's game waits for the owner's merge start, or 6 s, 3 sets at most") {
    SUBCASE("no start heard: 6 s, then the ask through her performer at 15 s") {
        Director c;
        c.Tick(Sisters(2, false, false), {}, 1'000'000);
        int sets = 0, body = 0;
        std::uint64_t first = 0, asked = 0;
        for (std::uint64_t t = 10'000'000; t <= 60'000'000; t += 500'000) {
            const Actions o = c.Tick(Sisters(2, true, false), {}, t);
            if (o.merge_flag && first == 0) first = t;
            sets += o.merge_flag ? 1 : 0;
            if (o.body_ask) {
                ++body;
                asked = t;
            }
        }
        CHECK(first == 16'000'000);
        CHECK(sets == 3);
        CHECK(body == 1);
        CHECK(asked == 25'000'000);
    }
    SUBCASE("the owner's start heard: 1 s, its merge asked by name and not taken in 3 s: once by her body") {
        Director c;
        c.Tick(Sisters(2, false, false), {}, 1'000'000);
        c.Tick(Sisters(2, true, false), {}, 10'000'000);
        c.Receive(Scene(1, kMergeRow, proto::BossSceneKind::intro_start, kSpiritRoom, "SpiritTemple"));
        Actions out = c.Tick(Sisters(2, true, false), {}, 10'500'000);
        CHECK(out.play == std::optional<std::string>("SageOfSpirit_BossChange"));  // Join, by name (as before)
        CHECK_FALSE(out.merge_flag);
        out = c.Tick(Sisters(2, true, false), {}, 11'000'000);
        CHECK(out.merge_flag == kKotakeBody);
        int body = 0;
        for (std::uint64_t t = 11'500'000; t <= 14'000'000; t += 500'000) {
            const Actions o = c.Tick(Sisters(2, true, false), {}, t);
            if (o.body_ask) {
                ++body;
                CHECK(t == 13'500'000);
                CHECK(Logged(o, "not taken here: asking it through our Enemy_DungeonBoss_Kotake's performer"));
            }
        }
        CHECK(body == 1);
        // Taken now: never another set or ask.
        c.Tick(Sisters(2, true, false, true), Took("SageOfSpirit_BossChange"), 14'500'000);
        for (std::uint64_t t = 15'000'000; t <= 40'000'000; t += 500'000) {
            const Actions o = c.Tick(Sisters(2, true, false), {}, t);
            CHECK_FALSE(o.merge_flag);
            CHECK_FALSE(o.body_ask);
        }
    }
}

// build-boss-rally-pd (design-boss-rally-0151 part 4): boss cutscenes start together in every game of the area.
namespace {
constexpr std::uint8_t kVolv = 4;
const std::string kFire = "FireTemple";
Local FireAt(const Vec& p, std::uint8_t self, bool event = false) {
    Local l = At(p, self, event, kFire);
    l.others = true;
    l.rtt_ms = 100;  // a shared start 250 ms after it is sent
    return l;
}
Vec VolvRoom() {
    const auto* room = CoopBoss::RoomByIndex(kVolv);
    return Vec{room->centre_x, room->y_low + 1.0f, room->centre_z};
}
bool Same(const Vec& a, const Vec& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }
constexpr std::uint32_t kIntroBit = 1u << kVolv;
constexpr std::uint32_t kDeathBit = 1u << (kVolv + 16);
} // namespace

TEST_CASE("build-boss-rally-pd: all members ask at T, the starter's own ask held until T") {
    Director a;
    Local la = FireAt(VolvRoom(), 1);
    la.boss_made = true;
    // In a session with others, a fresh intro of the room we stand in is held at the request.
    Actions out = a.Tick(la, {}, 1'000'000);
    CHECK((out.hold & kIntroBit) != 0);
    CHECK((out.hold & 1u) == 0);  // never Gohma's (her intro is never asked by name)
    CHECK(CoopBossScenes::HeldAsks().load() == 0);  // (the glue publishes it)
    CoopBossScenes::HeldAsks().store(out.hold);
    CHECK(CoopBossScenes::RefuseAsk("SageOfFire_BossAppear"));
    CHECK(CoopBossScenes::RefuseAsk("Dm_FireTemple_BossIn"));
    CHECK_FALSE(CoopBossScenes::RefuseAsk("Dm_FireTemple_BossOut"));  // (no death held: the boss is not ours here)
    CoopBossScenes::HeldAsks().store(0);
    // Our game's ask, refused by the hold: we start it for the area, 100 + 150 ms from now; ours not asked yet.
    out = a.Tick(la, {Request{"SageOfFire_BossAppear", false}}, 1'050'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
    CHECK(out.send[0].start_in_ms == 250);
    CHECK_FALSE(out.play);
    CHECK(a.phase(kVolv) == Phase::intro);
    CHECK(a.starter(kVolv) == 1);
    CHECK((out.hold & kIntroBit) != 0);  // still held: its own asks again are refused until T
    out = a.Tick(la, {Request{"SageOfFire_BossAppear", false}}, 1'200'000);
    CHECK(out.send.empty());
    CHECK(out.log.empty());
    CHECK_FALSE(out.play);
    // At T: let through and asked by name, the same moment the others ask theirs.
    out = a.Tick(la, {}, 1'300'000);
    CHECK((out.hold & kIntroBit) == 0);
    CHECK(out.play == std::optional<std::string>("SageOfFire_BossAppear"));
    out = a.Tick(FireAt(VolvRoom(), 1, true), {Request{"SageOfFire_BossAppear", true}}, 1'350'000);
    CHECK(out.send.empty());  // (no second start)

    proto::BossScene start = Scene(1, kVolv, proto::BossSceneKind::intro_start, VolvRoom(), kFire);
    start.start_in_ms = 250;
    // B, in the room with its boss made: asks at T less its own round trip, not on hearing.
    Director b;
    Local lb = FireAt(VolvRoom(), 2);
    lb.boss_made = true;
    b.Receive(start);
    out = b.Tick(lb, {}, 5'000'000);
    CHECK_FALSE(out.play);
    CHECK(b.phase(kVolv) == Phase::intro);
    CHECK((out.hold & kIntroBit) == 0);  // another's start is known: ours is not held, theirs leads
    out = b.Tick(lb, {}, 5'100'000);
    CHECK_FALSE(out.play);
    out = b.Tick(lb, {}, 5'150'000);
    CHECK(out.play == std::optional<std::string>("Dm_FireTemple_BossIn"));

    // Solo (no others): nothing held, our game's start is today's (at once, start_in_ms 0).
    Director s;
    Local solo = At(VolvRoom(), 1, true, kFire);
    out = s.Tick(solo, {}, 1'000'000);
    CHECK(out.hold == 0);
    out = s.Tick(solo, Took("SageOfFire_BossAppear"), 1'100'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].start_in_ms == 0);
}

TEST_CASE("boss-door-2: an ask our save has played already is not held: asked again by name it would be dropped") {
    // Every setting a hold can ask again by name, and whether the requester would drop it: PlayedAsks.
    const auto only = [](std::string_view one) {
        return CoopBossScenes::PlayedAsks([one](std::string_view n) { return n == one; });
    };
    CHECK(CoopBossScenes::PlayedAsks([](std::string_view) { return false; }) == 0);
    CHECK(only("SageOfFire_BossAppear") == kIntroBit);
    CHECK(only("Dm_FireTemple_BossIn") == kIntroBit);
    CHECK(only("SageOfFire_DefeatBoss") == kDeathBit);
    CHECK(only("Get_StoneOfFire_AppearBoss") == 1u << 1);
    CHECK(only("Dm_InsideGanonCastle_BossIn") == 1u << 8);
    CHECK(only("SageOfSpirit_BossChange") == 1u << 10);
    CHECK(only("InsideGanonCastle_Dungeon_Boss_GetMasterSword") == 0);  // through Ganon's performer: never dropped
    CHECK(only("InsideGanonCastle_Dungeon_BossBind0") == 0);

    // The retry after a wipe in a save that kept the event: the starter's own ask goes through at once.
    Director a;
    Local la = FireAt(VolvRoom(), 1);
    la.boss_made = false;
    la.boss_ours = true;
    CHECK((a.Tick(la, {}, 1'000'000).hold & (kIntroBit | kDeathBit)) == (kIntroBit | kDeathBit));
    la.played_asks = kIntroBit | (1u << 10);
    Actions out = a.Tick(la, {}, 1'100'000);
    CHECK((out.hold & kIntroBit) == 0);
    CHECK((out.hold & (1u << 10)) == 0);
    CHECK((out.hold & kDeathBit) != 0);  // the others as before
    CHECK((out.hold & (1u << 11)) != 0);
    la.event = true;
    out = a.Tick(la, Took("SageOfFire_BossAppear"), 1'200'000);
    REQUIRE(out.send.size() == 1);  // the others still hear it
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
    CHECK(out.send[0].start_in_ms == 0);
    CHECK_FALSE(out.skip);
    CHECK_FALSE(out.play);
    CHECK(a.HoldsOn());
    // The death too.
    Director d;
    Local ld = FireAt(VolvRoom(), 1);
    ld.boss_made = ld.boss_ours = ld.boss_alive = true;
    ld.played_asks = kDeathBit;
    CHECK((d.Tick(ld, {}, 1'000'000).hold & kDeathBit) == 0);
}

TEST_CASE("build-boss-rally-pd: a member with no boss made during an intro is put in the room and asks the intro setting at T, no door entry") {
    // Guest 21775 (rc-0151-2): "not played here: our game has not made the boss; door entry instead" and no movie.
    const auto* room = CoopBoss::RoomByIndex(kVolv);
    const auto* door = CoopBossDoor::RowFor(kVolv);
    REQUIRE(door != nullptr);
    const Vec before = CoopBossDoor::StandFor(*door, 2);
    REQUIRE(CoopBossScenes::InArea(CoopBossScenes::Bosses()[kVolv], kFire, VolvRoom(), kFire, before));
    proto::BossScene start = Scene(1, kVolv, proto::BossSceneKind::intro_start, VolvRoom(), kFire);
    start.start_in_ms = 250;
    Director c;
    c.SetRoomAsk(true);  // off by default (boss-door-2): the switch's own path
    Local lc = FireAt(before, 2);
    lc.boss_made = false;
    lc.boss_door = true;
    c.Receive(start);
    Actions out = c.Tick(lc, {}, 1'000'000);
    CHECK_FALSE(out.play);
    CHECK_FALSE(out.move_to);
    CHECK(out.door_log.empty());
    out = c.Tick(lc, {}, 1'160'000);  // T (less our round trip)
    REQUIRE(out.move_to);
    CHECK(CoopBossScenes::InRoom(CoopBossScenes::Bosses()[kVolv], kFire, std::nullopt, kFire, *out.move_to));
    CHECK(Same(*out.move_to, CoopBoss::ArrivalFor(*room, 2)));
    CHECK_FALSE(out.play);
    CHECK(out.door_log.empty());
    CHECK_FALSE(out.door_ask);
    Local inside = FireAt(*out.move_to, 2);
    inside.boss_made = false;
    out = c.Tick(inside, {}, 1'300'000);
    CHECK_FALSE(out.play);  // (it settles first)
    out = c.Tick(inside, {}, 1'500'000);
    CHECK(out.play == std::optional<std::string>("SageOfFire_BossAppear"));
    CHECK(out.door_log.empty());
    // Taken: the boss's own start of the fight here, played whole (never skipped by the starter's end).
    out = c.Tick(FireAt(inside.position.value_or(VolvRoom()), 2, true), {Request{"SageOfFire_BossAppear", true}},
                 1'600'000);
    c.Receive(Scene(1, kVolv, proto::BossSceneKind::intro_end, VolvRoom(), kFire));
    out = c.Tick(FireAt(VolvRoom(), 2, true), {}, 2'000'000);
    CHECK(c.phase(kVolv) == Phase::fight);
    CHECK_FALSE(out.skip);
    for (std::uint64_t t = 2'100'000; t < 12'000'000; t += 500'000) {
        CHECK_FALSE(c.Tick(FireAt(VolvRoom(), 2, true), {}, t).door_ask);
    }
}

TEST_CASE("build-boss-rally-pd: a non-starter's intro end never ends the starter's") {
    // Host 22354-22355 (rc-0151-2): player 2's own short event ended and the host's intro was to be cut.
    Director a;
    Actions out = a.Tick(At(kInRoom, 1, true), Took("Dm_Deku_BossIn"), 1'000'000);
    REQUIRE(out.send.size() == 1);
    a.Tick(At(kInRoom, 1, true), {}, 1'200'000);
    a.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_end, kInRoom));
    out = a.Tick(At(kInRoom, 1, true), {}, 6'000'000);
    CHECK(a.phase(kGohma) == Phase::intro);
    CHECK_FALSE(out.skip);
    CHECK(out.send.empty());
    // Our own end still ends it for all.
    out = a.Tick(At(kInRoom, 1, false), {}, 7'000'000);
    CHECK(a.phase(kGohma) == Phase::fight);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_end);
    // A game whose fight is on answers our start at once: that end is still taken (the fight is on there).
    Director d;
    d.Tick(At(kInRoom, 1, true), Took("Dm_Deku_BossIn"), 1'000'000);
    d.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_end, kInRoom));
    d.Tick(At(kInRoom, 1, true), {}, 1'400'000);
    CHECK(d.phase(kGohma) == Phase::fight);
}

TEST_CASE("build-boss-rally-pd: a late arrival during the intro is held at the door until intro_end, then comes in") {
    const auto* room = CoopBoss::RoomByIndex(kVolv);
    const auto* door = CoopBossDoor::RowFor(kVolv);
    REQUIRE(door != nullptr);
    proto::BossScene start = Scene(1, kVolv, proto::BossSceneKind::intro_start, VolvRoom(), kFire);
    start.start_in_ms = 250;
    Director d;
    Local away = FireAt(VolvRoom(), 3);
    away.scene = "DeathMountainCrater";  // elsewhere at T
    d.Receive(start);
    Actions out = d.Tick(away, {}, 1'000'000);
    out = d.Tick(away, {}, 1'300'000);
    CHECK_FALSE(out.play);
    // It comes into the room before the door during the intro: one line, stood at the door, no intro, no move in.
    Local near = FireAt(CoopBossDoor::StandFor(*door, 3), 3);
    near.boss_made = true;
    near.position->x += 0.5f;
    out = d.Tick(near, {}, 5'000'000);
    CHECK_FALSE(out.play);
    REQUIRE(out.chat.size() == 1);
    CHECK(out.chat[0].player == 0);
    REQUIRE(out.move_to);
    CHECK(Same(*out.move_to, CoopBossDoor::StandFor(*door, 3)));
    for (std::uint64_t t = 5'500'000; t < 12'000'000; t += 500'000) {
        const Actions o = d.Tick(near, {}, t);
        CHECK_FALSE(o.move_to);
        CHECK_FALSE(o.play);
        CHECK(o.chat.empty());
    }
    // The starter's end: the fight's rules take it in (its game has the boss: moved to its spot).
    d.Receive(Scene(1, kVolv, proto::BossSceneKind::intro_end, VolvRoom(), kFire));
    out = d.Tick(near, {}, 12'500'000);
    CHECK(d.phase(kVolv) == Phase::fight);
    REQUIRE(out.move_to);
    CHECK(Same(*out.move_to, CoopBoss::ArrivalFor(*room, 3)));
}

TEST_CASE("boss-door-2: no boss made at the shared start: not put in the room, nothing asked, he walks in himself") {
    // NEXT194 King Dodongo, guest first: the ask in the room was dropped as played, and the host stood in an empty
    // arena. In a save that has beaten the boss the setting would also move its quest step back.
    int rooms = 0;
    for (std::uint8_t b = 0; b < CoopBossScenes::Bosses().size(); ++b) {
        const auto& boss = CoopBossScenes::Bosses()[b];
        const auto* door = boss.room >= 0 ? CoopBossDoor::RowFor(static_cast<std::uint8_t>(boss.room)) : nullptr;
        if (door == nullptr || boss.intro_asks[0].empty()) continue;
        const CoopBoss::Room* room = CoopBoss::RoomByIndex(static_cast<std::uint8_t>(boss.room));
        REQUIRE(room != nullptr);
        CAPTURE(std::string(boss.name));
        ++rooms;
        const Vec in = CoopBoss::ArrivalFor(*room, 1);
        proto::BossScene start = Scene(1, b, proto::BossSceneKind::intro_start, in, std::string(room->scene));
        start.start_in_ms = 250;
        Director c;
        Local l = FireAt(CoopBossDoor::StandFor(*door, 2), 2);
        l.scene = std::string(room->scene);
        l.boss_made = false;
        c.Receive(start);
        int chats = 0;
        for (std::uint64_t t = 1'000'000; t < 20'000'000; t += 100'000) {
            if (t == 4'000'000) c.Receive(Scene(1, b, proto::BossSceneKind::intro_end, in, std::string(room->scene)));
            const Actions o = c.Tick(l, {}, t);
            CHECK_FALSE(o.move_to);
            CHECK_FALSE(o.play);
            CHECK_FALSE(o.door_ask);
            chats += static_cast<int>(o.chat.size());
        }
        CHECK(chats >= 1);
        // He walks in: his own game's ask makes the boss and is not skipped.
        l.position = CoopBoss::ArrivalFor(*room, 2);
        l.event = true;
        CHECK_FALSE(c.Tick(l, {Request{std::string(boss.intro_asks[0]), true}}, 21'000'000).skip);
    }
    CHECK(rooms >= 5);
}

TEST_CASE("boss-door-2: no boss made: the host is not put in the room for a guest's start, the rest of the shared start stays") {
    // The cases of daurosk's fix/fallback-boss-late-room-0152 that the case above does not have.
    int rooms = 0;
    for (std::uint8_t b = 0; b < CoopBossScenes::Bosses().size(); ++b) {
        const auto& boss = CoopBossScenes::Bosses()[b];
        const auto* door = boss.room >= 0 ? CoopBossDoor::RowFor(static_cast<std::uint8_t>(boss.room)) : nullptr;
        if (door == nullptr || boss.intro_asks[0].empty()) continue;
        const CoopBoss::Room* room = CoopBoss::RoomByIndex(static_cast<std::uint8_t>(boss.room));
        CAPTURE(std::string(boss.name));
        ++rooms;
        proto::BossScene start = Scene(2, b, proto::BossSceneKind::intro_start, CoopBoss::ArrivalFor(*room, 2),
                                       std::string(room->scene));
        start.start_in_ms = 250;
        for (const bool made : {false, true}) {
            CAPTURE(made);
            Director d;
            Local l = At(CoopBossDoor::StandFor(*door, 1), 1, false, std::string(room->scene));
            l.others = true;
            l.rtt_ms = 100;
            l.boss_made = made;
            d.Receive(start);
            d.Tick(l, {}, 1'000'000);
            const Actions o = d.Tick(l, {}, 1'160'000);
            if (made) {  // our game has the boss: the intro flow with the others, as before
                CHECK(o.play == std::optional<std::string>(std::string(boss.intro)));
            } else {
                CHECK_FALSE(o.play);
                CHECK_FALSE(o.move_to);
                CHECK_FALSE(o.door_ask);
            }
        }
    }
    CHECK(rooms >= 5);
    // The starter's own held ask still starts the area together.
    Director a;
    Local la = FireAt(VolvRoom(), 1);
    la.others = true;
    la.rtt_ms = 100;
    la.boss_made = false;
    a.Tick(la, {}, 1'000'000);
    const Actions o = a.Tick(la, {Request{"SageOfFire_BossAppear", false}}, 1'050'000);
    REQUIRE(o.send.size() == 1);
    CHECK(o.send[0].start_in_ms == 250);
}

TEST_CASE("boss-door-2: late, no boss made, before the door: one walk-in line and no move, through intro_end") {
    const auto* door = CoopBossDoor::RowFor(kVolv);
    REQUIRE(door != nullptr);
    proto::BossScene start = Scene(1, kVolv, proto::BossSceneKind::intro_start, VolvRoom(), kFire);
    start.start_in_ms = 250;
    Director d;
    Local away = FireAt(VolvRoom(), 3);
    away.scene = "DeathMountainCrater";  // elsewhere at the start: that has its own line
    d.Receive(start);
    d.Tick(away, {}, 1'000'000);
    d.Tick(away, {}, 1'300'000);
    Local near = FireAt(CoopBossDoor::StandFor(*door, 3), 3);
    near.boss_made = false;
    near.position->x += 0.5f;
    std::vector<std::string> lines;
    for (std::uint64_t t = 5'000'000; t < 25'000'000; t += 500'000) {
        if (t == 12'000'000) d.Receive(Scene(1, kVolv, proto::BossSceneKind::intro_end, VolvRoom(), kFire));
        const Actions o = d.Tick(near, {}, t);
        CHECK_FALSE(o.move_to);
        CHECK_FALSE(o.play);
        CHECK_FALSE(o.door_ask);
        for (const auto& c : o.chat) lines.push_back(c.text);
    }
    CHECK(d.phase(kVolv) == Phase::fight);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("walk in through the boss door") != std::string::npos);
}

TEST_CASE("boss-door-2: a late arrival already past the door plane is not stood back outside it") {
    const auto* room = CoopBoss::RoomByIndex(kVolv);
    const auto* door = CoopBossDoor::RowFor(kVolv);
    REQUIRE(door != nullptr);
    const Vec stand = CoopBossDoor::StandFor(*door, 1);
    const Vec past{2 * door->x - stand.x, door->y, 2 * door->z - stand.z};  // as far behind the door as the stand is before
    REQUIRE(CoopBoss::StillInside(*room, past));
    REQUIRE_FALSE(CoopBossScenes::InRoom(CoopBossScenes::Bosses()[kVolv], kFire, std::nullopt, kFire, past));
    proto::BossScene start = Scene(1, kVolv, proto::BossSceneKind::intro_start, VolvRoom(), kFire);
    start.start_in_ms = 250;
    Director d;
    Local away = FireAt(VolvRoom(), 3);
    away.scene = "DeathMountainCrater";
    d.Receive(start);
    d.Tick(away, {}, 1'000'000);
    d.Tick(away, {}, 1'300'000);
    Local in = FireAt(past, 3);
    in.boss_made = false;
    for (std::uint64_t t = 5'000'000; t < 9'000'000; t += 500'000) {
        const Actions o = d.Tick(in, {}, t);
        CHECK_FALSE(o.move_to);
        CHECK(o.chat.empty());
    }
}

TEST_CASE("build-boss-rally-pd: the death starts at T for every member") {
    Director a;
    Local owner = FireAt(VolvRoom(), 1);
    owner.boss_made = true;
    owner.boss_ours = true;
    owner.boss_alive = true;
    Actions out = a.Tick(owner, {}, 1'000'000);
    CHECK((out.hold & kDeathBit) != 0);
    // The owner's boss asks its death: held, the area's death starts at T.
    out = a.Tick(owner, {Request{"Dm_FireTemple_BossOut", false}}, 1'100'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::outro_start);
    CHECK(out.send[0].start_in_ms == 250);
    CHECK_FALSE(out.play);
    CHECK(a.phase(kVolv) == Phase::outro);
    out = a.Tick(owner, {Request{"Dm_FireTemple_BossOut", false}}, 1'300'000);
    CHECK_FALSE(out.play);
    CHECK((out.hold & kDeathBit) != 0);
    out = a.Tick(owner, {}, 1'350'000);
    CHECK((out.hold & kDeathBit) == 0);
    CHECK(out.play == std::optional<std::string>("Dm_FireTemple_BossOut"));

    // A copy's game in the area: its Join waits for T.
    proto::BossScene death = Scene(1, kVolv, proto::BossSceneKind::outro_start, VolvRoom(), kFire);
    death.start_in_ms = 250;
    Director b;
    Local copy = FireAt(VolvRoom(), 2);
    copy.boss_made = true;
    copy.boss_ours = false;
    copy.boss_alive = false;
    b.Receive(death);
    out = b.Tick(copy, {}, 3'000'000);
    CHECK(b.phase(kVolv) == Phase::outro);
    CHECK_FALSE(out.play);
    out = b.Tick(copy, {}, 3'160'000);
    CHECK(out.play.has_value());
}

TEST_CASE("fix-volvagia-death: a death waiting for its shared start may still run, in the owner's game and a copy's") {
    // The beaten set given in that wait marks the death event as played, so no game ran the death at T.
    Director a;
    Local owner = FireAt(VolvRoom(), 1);
    owner.boss_made = true;
    owner.boss_ours = true;
    owner.boss_alive = true;
    a.Tick(owner, {}, 1'000'000);
    CHECK_FALSE(a.DeathMayRun(kVolv));
    Actions out = a.Tick(owner, {Request{"SageOfFire_DefeatBoss", false}}, 1'100'000);
    REQUIRE(out.send.size() == 1);
    REQUIRE(out.send[0].start_in_ms == 250);
    CHECK(a.DeathMayRun(kVolv));  // held until T
    a.Tick(owner, {}, 1'400'000);
    CHECK(a.DeathMayRun(kVolv));  // past T, its own ask not taken yet
    a.Tick(FireAt(VolvRoom(), 1, true), {Request{"SageOfFire_DefeatBoss", true}}, 1'450'000);
    CHECK(a.DeathMayRun(kVolv));  // it plays
    a.Tick(owner, {}, 20'000'000);
    CHECK_FALSE(a.DeathMayRun(kVolv));  // over

    proto::BossScene death = Scene(1, kVolv, proto::BossSceneKind::outro_start, VolvRoom(), kFire);
    death.start_in_ms = 250;
    Director b;
    Local copy = FireAt(VolvRoom(), 2);
    copy.boss_made = true;
    copy.boss_ours = false;
    copy.boss_alive = false;
    b.Receive(death);
    CHECK_FALSE(b.Tick(copy, {}, 3'000'000).play);
    CHECK(b.DeathMayRun(kVolv));  // waits for T
    CHECK(b.Tick(copy, {}, 3'160'000).play);
    CHECK(b.DeathMayRun(kVolv));  // asked
}

TEST_CASE("fix-volvagia-death: a player elsewhere at the shared start still gets the beaten set on coming in") {
    const CoopBossBeaten::BeatenSet* set = CoopBossBeaten::ForRoom(kVolv);
    REQUIRE(set != nullptr);
    proto::BossScene death = Scene(1, kVolv, proto::BossSceneKind::outro_start, VolvRoom(), kFire);
    death.start_in_ms = 250;
    Director b;
    b.Receive(death);
    CHECK_FALSE(b.Tick(FireAt(kFar, 2), {}, 3'000'000).play);
    CHECK_FALSE(b.Tick(FireAt(kFar, 2), {}, 3'300'000).play);  // T passed: nothing asked here
    CHECK_FALSE(b.Tick(FireAt(VolvRoom(), 2), {}, 4'000'000).play);
    CHECK_FALSE(b.DeathMayRun(kVolv));
    const auto alive = [&](std::uint32_t hash) -> std::optional<std::uint32_t> {
        if (hash == set->quest) {
            return set->below.back();
        }
        for (const auto& w : set->bools) {
            if (w.hash == hash) {
                return w.value ? 0u : 1u;
            }
        }
        return std::nullopt;
    };
    CoopBossBeaten::Apply apply;
    const std::vector<std::uint8_t> beaten{kVolv};
    const auto given = apply.Check(kFire, true, beaten, alive, [](std::uint8_t) { return true; },
                                   [&](std::uint8_t room) { return b.DeathMayRun(room); });
    CHECK(given.size() == set->bools.size() + 1);
}

TEST_CASE("build-boss-rally-pd (review): the owner that held and started the intro still starts the held death") {
    Director a;
    Local owner = FireAt(VolvRoom(), 1);
    owner.boss_made = true;
    owner.boss_ours = true;
    owner.boss_alive = true;
    Actions out = a.Tick(owner, {}, 1'000'000);
    out = a.Tick(owner, {Request{"SageOfFire_BossAppear", false}}, 1'050'000);
    REQUIRE(out.send.size() == 1);
    out = a.Tick(owner, {}, 1'300'000);
    CHECK(out.play == std::optional<std::string>("SageOfFire_BossAppear"));
    out = a.Tick(FireAt(VolvRoom(), 1, true), {Request{"SageOfFire_BossAppear", true}}, 1'350'000);
    out = a.Tick(owner, {}, 20'000'000);  // the intro over: the fight is on
    CHECK(a.phase(kVolv) == Phase::fight);
    CHECK((out.hold & kDeathBit) != 0);
    // Its death, refused by the hold: our game starts it for the area (the intro's held ask is done, not in the way).
    out = a.Tick(owner, {Request{"Dm_FireTemple_BossOut", false}}, 30'000'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::outro_start);
    CHECK(out.send[0].start_in_ms == 250);
    CHECK(a.phase(kVolv) == Phase::outro);
}

TEST_CASE("build-boss-rally-pd (review R4): a held death not taken at T + 1 s is asked again at once, logged") {
    Director a;
    Local owner = FireAt(VolvRoom(), 1);
    owner.boss_made = true;
    owner.boss_ours = true;
    owner.boss_alive = true;
    a.Tick(owner, {}, 1'000'000);
    Actions out = a.Tick(owner, {Request{"Dm_FireTemple_BossOut", false}}, 1'100'000);
    REQUIRE(out.send.size() == 1);
    out = a.Tick(owner, {}, 1'350'000);
    REQUIRE(out.play == std::optional<std::string>("Dm_FireTemple_BossOut"));
    // Our game refuses it at T (mid-move): nothing more until T + 1 s.
    out = a.Tick(owner, {Request{"Dm_FireTemple_BossOut", false}}, 1'400'000);
    CHECK_FALSE(out.play);
    out = a.Tick(owner, {}, 2'000'000);
    CHECK_FALSE(out.play);
    out = a.Tick(owner, {}, 2'360'000);
    CHECK(out.play == std::optional<std::string>("Dm_FireTemple_BossOut"));
    CHECK_FALSE(a.HoldsOn());
    CHECK((out.hold & kDeathBit) == 0);
    bool logged = false;
    for (const auto& line : out.log) {
        logged = logged || line.find("held death asked again now") != std::string::npos;
    }
    CHECK(logged);
}

TEST_CASE("build-boss-rally-pd: a held ask not taken after its time turns the holds off (design N5 fallback)") {
    Director a;
    Local la = FireAt(VolvRoom(), 1);
    la.boss_made = true;
    a.Tick(la, {}, 1'000'000);
    Actions out = a.Tick(la, {Request{"Dm_FireTemple_BossIn", false}}, 1'050'000);
    REQUIRE(out.send.size() == 1);
    out = a.Tick(la, {}, 1'300'000);
    CHECK(out.play == std::optional<std::string>("Dm_FireTemple_BossIn"));
    out = a.Tick(la, {Request{"Dm_FireTemple_BossIn", false}}, 1'400'000);
    out = a.Tick(la, {}, 5'000'000);
    CHECK_FALSE(a.HoldsOn());
    CHECK(out.hold == 0);
    CHECK(a.phase(kVolv) == Phase::fight);  // nobody waits for an intro that never ran here
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_end);
}

TEST_CASE("the design C2: a copy that asks its boss's start first asks the owner, who starts it for all at T") {
    Director b, a, c;
    Local copy = FireAt(VolvRoom(), 2);
    copy.boss_made = true;
    copy.boss_ours = false;
    Actions out = b.Tick(copy, {}, 1'000'000);
    REQUIRE((out.hold & kIntroBit) != 0);
    out = b.Tick(copy, {Request{"SageOfFire_BossAppear", false}}, 1'050'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
    CHECK(out.send[0].start_in_ms == proto::kBossSceneAskOwner);
    CHECK(b.phase(kVolv) == Phase::none);
    CHECK_FALSE(out.play);
    out = b.Tick(copy, {Request{"SageOfFire_BossAppear", false}}, 1'100'000);
    CHECK(out.send.empty());  // asked once
    proto::BossScene ask = Scene(2, kVolv, proto::BossSceneKind::intro_start, VolvRoom(), kFire);
    ask.start_in_ms = proto::kBossSceneAskOwner;
    // Another copy's game: waits for the owner's start.
    Local other = FireAt(VolvRoom(), 3);
    other.boss_made = true;
    other.boss_ours = false;
    c.Receive(ask);
    out = c.Tick(other, {}, 1'200'000);
    CHECK_FALSE(out.play);
    CHECK(c.phase(kVolv) == Phase::none);
    // The owner's game asks its own start; held at the request, it starts it for the area at a shared time.
    Local owner = FireAt(VolvRoom(), 1);
    owner.boss_made = true;
    owner.boss_ours = true;
    a.Tick(owner, {}, 1'150'000);
    a.Receive(ask);
    out = a.Tick(owner, {}, 1'200'000);
    REQUIRE(out.play);
    const std::string asked = *out.play;
    out = a.Tick(owner, {Request{asked, false}}, 1'250'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
    CHECK(out.send[0].start_in_ms == 250);
    CHECK(a.starter(kVolv) == 1);
    // The copy follows the owner's start at T.
    proto::BossScene start = out.send[0];
    start.player_number = 1;
    b.Receive(start);
    out = b.Tick(copy, {}, 1'300'000);
    CHECK(b.phase(kVolv) == Phase::intro);
    CHECK(b.starter(kVolv) == 1);
    CHECK_FALSE(out.play);
    out = b.Tick(copy, {}, 1'460'000);
    CHECK(out.play == std::optional<std::string>("Dm_FireTemple_BossIn"));
}

TEST_CASE("fix-audit-low-0152: an owner far from the boss room is not made to start it, the copy that asked does") {
    Director a;
    Local owner = FireAt({200.0f, 0.0f, 200.0f}, 1);
    owner.boss_made = true;
    owner.boss_ours = true;
    REQUIRE_FALSE(CoopBossScenes::InArea(CoopBossScenes::Bosses()[kVolv], kFire, std::nullopt, kFire, *owner.position));
    proto::BossScene ask = Scene(2, kVolv, proto::BossSceneKind::intro_start, VolvRoom(), kFire);
    ask.start_in_ms = proto::kBossSceneAskOwner;
    a.Receive(ask);
    Actions out = a.Tick(owner, {}, 1'000'000);
    CHECK_FALSE(out.play);
    CHECK(a.phase(kVolv) == Phase::none);
    // The copy: no start came within kJoinUs, its boss's next ask starts it.
    Director b;
    Local copy = FireAt(VolvRoom(), 2);
    copy.boss_made = true;
    copy.boss_ours = false;
    b.Tick(copy, {}, 1'000'000);
    b.Tick(copy, {Request{"SageOfFire_BossAppear", false}}, 1'050'000);
    out = b.Tick(copy, {Request{"SageOfFire_BossAppear", false}}, 1'050'000 + Director::kJoinUs);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
    CHECK(out.send[0].start_in_ms != proto::kBossSceneAskOwner);
    CHECK(b.starter(kVolv) == 2);
    // Asked only once (a room's setting): the copy's game starts it by itself all the same.
    Director c;
    c.Tick(copy, {}, 1'000'000);
    c.Tick(copy, {Request{"SageOfFire_BossAppear", false}}, 1'050'000);
    out = c.Tick(copy, {}, 1'050'000 + Director::kJoinUs - 1);
    CHECK(out.send.empty());
    out = c.Tick(copy, {}, 1'050'000 + Director::kJoinUs);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
    CHECK(out.send[0].start_in_ms != proto::kBossSceneAskOwner);
    CHECK(c.phase(kVolv) == Phase::intro);
    out = c.Tick(copy, {}, 1'050'000 + Director::kJoinUs + out.send[0].start_in_ms * 1000ull);
    CHECK(out.play == std::optional<std::string>("SageOfFire_BossAppear"));
    // Its Link left the area meanwhile: nothing starts there.
    Director d;
    d.Tick(copy, {}, 1'000'000);
    d.Tick(copy, {Request{"SageOfFire_BossAppear", false}}, 1'050'000);
    Local gone = copy;
    gone.position = owner.position;
    out = d.Tick(gone, {}, 1'050'000 + Director::kJoinUs);
    CHECK(out.send.empty());
    CHECK_FALSE(out.play);
    CHECK(d.phase(kVolv) == Phase::none);
}

TEST_CASE("the design C3: the starter's end skips ours only if both started within 2 s") {
    // (GohmaStage: in her own room it is part of the door's event and never skipped, fix-gohma-second-in-0152)
    constexpr const char* kStage = "GohmaStage";
    const proto::BossScene start = Scene(1, kGohma, proto::BossSceneKind::intro_start, kInRoom, kStage);
    const proto::BossScene end = Scene(1, kGohma, proto::BossSceneKind::intro_end, kInRoom, kStage);
    Director b;
    b.Receive(start);
    b.Tick(At(kInRoom, 2, false, kStage), {}, 1'000'000);
    b.Tick(At(kInRoom, 2, true, kStage), Took("Dm_Deku_BossIn"), 1'200'000);
    b.Receive(end);
    Actions out = b.Tick(At(kInRoom, 2, true, kStage), {}, 20'000'000);
    CHECK(out.skip);
    Director c;
    c.Receive(start);
    c.Tick(At(kFar, 3, false, "HyruleField"), {}, 1'000'000);  // elsewhere: not played
    c.Tick(At(kInRoom, 3, true, kStage), Took("Dm_Deku_BossIn"), 6'000'000);  // its own, 5 s later
    c.Receive(end);
    out = c.Tick(At(kInRoom, 3, true, kStage), {}, 20'000'000);
    CHECK_FALSE(out.skip);
    CHECK(c.phase(kGohma) == Phase::fight);
    CHECK(std::any_of(out.log.begin(), out.log.end(),
                      [](const std::string& l) { return l.find("too far apart") != std::string::npos; }));
}

TEST_CASE("the design C4: a cutscene our game played within 60 s is skipped at once, never started again") {
    // (GohmaStage: in her own room it is part of the door's event and never skipped, fix-gohma-second-in-0152)
    constexpr const char* kStage = "GohmaStage";
    Director a;
    a.Tick(At(kInRoom, 1, true, kStage), Took("Dm_Deku_BossIn"), 1'000'000);
    a.Tick(At(kInRoom, 1, true, kStage), {}, 1'200'000);
    Actions out = a.Tick(At(kInRoom, 1, false, kStage), {}, 30'000'000);  // ours ended
    REQUIRE(out.send.size() == 1);
    a.Receive(proto::BossHeart{2, kGohma, true, 16});  // (beaten: its fight is over here)
    a.Tick(At(kInRoom, 1, false, kStage), {}, 31'000'000);
    CHECK(a.phase(kGohma) == Phase::done);
    // A reload in the room plays it again 20 s later: skipped, nobody told, no new fight.
    out = a.Tick(At(kInRoom, 1, true, kStage), Took("Dm_Deku_BossIn"), 50'000'000);
    CHECK(out.send.empty());
    CHECK(a.phase(kGohma) == Phase::done);
    out = a.Tick(At(kInRoom, 1, true, kStage), {}, 50'500'000);
    CHECK(out.skip);
    // Past 60 s it is a new fight as before.
    Director d;
    d.Tick(At(kInRoom, 1, true, kStage), Took("Dm_Deku_BossIn"), 1'000'000);
    d.Tick(At(kInRoom, 1, true, kStage), {}, 1'200'000);
    d.Tick(At(kInRoom, 1, false, kStage), {}, 30'000'000);
    d.Receive(proto::BossHeart{2, kGohma, true, 16});
    d.Tick(At(kInRoom, 1, false, kStage), {}, 31'000'000);
    out = d.Tick(At(kInRoom, 1, true, kStage), Took("Dm_Deku_BossIn"), 95'000'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
}

// E2 (design-boss-rally-0151): a mid-fight stage change starts at one shared time in every game of the area.
TEST_CASE("E2: the owner's mid-fight stage change is asked at T by every member, a copy's own ask first is held") {
    constexpr std::uint8_t kSword = 11;
    const std::string sword(CoopBossScenes::Bosses()[kSword].intro);
    const std::string field = "FinalBattleField";
    const Vec at{27.2f, 100.0f, -0.3f};
    auto in_field = [&](std::uint8_t self, bool ours) {
        Local l = At(at, self, false, field);
        l.others = true;
        l.rtt_ms = 100;  // a shared start 250 ms after it is sent
        l.boss_made = true;
        l.boss_ours = ours;
        return l;
    };
    const std::uint32_t bit = 1u << kSword;
    // The owner's game: the stage change is held at the request; its ask starts it for the area.
    Director a;
    Local owner = in_field(1, true);
    Actions out = a.Tick(owner, {}, 1'000'000);
    CHECK((out.hold & bit) != 0);
    CoopBossScenes::HeldAsks().store(out.hold);
    CHECK(CoopBossScenes::RefuseAsk(sword));
    CoopBossScenes::HeldAsks().store(0);
    out = a.Tick(owner, {Request{sword, false}}, 1'050'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].boss == kSword);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
    CHECK(out.send[0].start_in_ms == 250);
    CHECK_FALSE(out.play);
    out = a.Tick(owner, {}, 1'200'000);
    CHECK_FALSE(out.play);
    CHECK((out.hold & bit) != 0);  // held until T
    out = a.Tick(owner, {}, 1'300'000);
    CHECK((out.hold & bit) == 0);
    CHECK(out.play == std::optional<std::string>(sword));  // at T, by name (the glue asks it through Ganon's performer)

    // A member: asks it at T less its own round trip, not on hearing.
    proto::BossScene start = Scene(1, kSword, proto::BossSceneKind::intro_start, at, field);
    start.start_in_ms = 250;
    Director b;
    Local copy = in_field(2, false);
    b.Receive(start);
    out = b.Tick(copy, {}, 5'000'000);
    CHECK_FALSE(out.play);
    CHECK((out.hold & bit) == 0);  // the owner's start is known: nothing of ours held
    out = b.Tick(copy, {}, 5'150'000);
    CHECK(out.play == std::optional<std::string>(sword));

    // A copy's game whose own Ganon asks it before the owner's: refused (held), the owner is asked to start it.
    Director c;
    Local early = in_field(3, false);
    out = c.Tick(early, {}, 1'000'000);
    CHECK((out.hold & bit) != 0);
    out = c.Tick(early, {Request{sword, false}}, 1'050'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].start_in_ms == proto::kBossSceneAskOwner);
    CHECK_FALSE(out.play);
    CHECK(c.phase(kSword) == Phase::none);
    const proto::BossScene ask = out.send[0];
    // (review) No start from the owner within kJoinUs: the copy's game starts it itself (its Ganon may ask it once).
    out = c.Tick(early, {}, 1'050'000 + Director::kJoinUs);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
    CHECK(out.send[0].start_in_ms == 250);
    CHECK(c.phase(kSword) == Phase::intro);
    out = c.Tick(early, {}, 1'050'000 + Director::kJoinUs + 250'000);
    CHECK(out.play == std::optional<std::string>(sword));
    // The owner's game, asked: our game asks it, held, and starts it for the area.
    Director d;
    Local owner_d = in_field(1, true);
    d.Tick(owner_d, {}, 1'000'000);
    proto::BossScene asked = ask;
    asked.player_number = 3;
    d.Receive(asked);
    out = d.Tick(owner_d, {}, 1'100'000);
    CHECK(out.play == std::optional<std::string>(sword));

    // Solo: today's (nothing held, started at once).
    Director s;
    out = s.Tick(At(at, 1, false, field), {}, 1'000'000);
    CHECK(out.hold == 0);
    out = s.Tick(At(at, 1, true, field), Took(sword.c_str()), 1'100'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].start_in_ms == 0);
}

TEST_CASE("E2: a held stage change not taken at T + 1 s is asked again at once, never dropped") {
    constexpr std::uint8_t kMerge = 10;
    const std::string merge(CoopBossScenes::Bosses()[kMerge].intro);
    const Vec at{0.0f, 140.0f, -158.0f};
    Local l = At(at, 1, false, "TwinrovaStage");
    l.others = true;
    l.rtt_ms = 100;
    l.boss_ours = true;
    Director a;
    Actions out = a.Tick(l, {}, 1'000'000);
    out = a.Tick(l, {Request{merge, false}}, 1'050'000);
    REQUIRE(out.send.size() == 1);
    out = a.Tick(l, {}, 1'300'000);
    CHECK(out.play == std::optional<std::string>(merge));
    out = a.Tick(l, {Request{merge, false}}, 1'350'000);  // not taken
    out = a.Tick(l, {}, 2'300'000);
    CHECK(out.play == std::optional<std::string>(merge));
    CHECK_FALSE(a.HoldsOn());
}

namespace {
constexpr std::uint8_t kPhantom = 3;
constexpr std::uint32_t kPhantomIntro = 1u << (kPhantom + 16);
const char* const kPhantomSetting = "ForestTemple_SageOfForest_PhantomGanonAppearance";
Local PhantomAt(bool event, std::optional<bool> made) {
    const auto* room = CoopBoss::RoomByIndex(kPhantom);
    Local l = At(Vec{room->centre_x, room->y_low + 1.0f, room->centre_z}, 2, event, "ForestTemple");
    l.boss_ours = false;
    l.boss_alive = made;
    l.boss_made = made;
    return l;
}
// Our game (a copy's) played its own-setting intro in player 1's fight, which is on.
void PhantomFightOn(Director& d) {
    const Vec at = *PhantomAt(false, true).position;
    d.Receive(Scene(1, kPhantom, proto::BossSceneKind::intro_start, at, "ForestTemple"));
    d.Tick(PhantomAt(false, std::nullopt), {}, 1'000'000);
    d.Tick(PhantomAt(true, true), Took(kPhantomSetting), 1'500'000);
    d.Receive(Scene(1, kPhantom, proto::BossSceneKind::intro_end, at, "ForestTemple"));
    d.Tick(PhantomAt(true, true), {}, 20'000'000);
}
} // namespace

TEST_CASE("fix-phantom-intro-replay-0152: the room's second ask of the intro in the same fight is refused") {
    Director d;
    PhantomFightOn(d);
    CHECK(d.Tick(PhantomAt(true, true), {}, 20'100'000).refuse_deaths == 0);  // (ours still runs)
    Actions out = d.Tick(PhantomAt(false, true), {}, 21'000'000);
    REQUIRE(d.phase(kPhantom) == Phase::fight);
    CHECK(out.refuse_deaths == kPhantomIntro);
    out = d.Tick(PhantomAt(false, std::nullopt), {}, 60'000'000);  // one missed walk is not a boss gone
    out = d.Tick(PhantomAt(false, true), {}, 60'100'000);
    CHECK(out.refuse_deaths == kPhantomIntro);
    CoopBossScenes::RefusedDeaths().store(out.refuse_deaths);
    CHECK(CoopBossScenes::RefuseAsk(kPhantomSetting));
    CHECK(CoopBossScenes::RefuseAsk("Dm_ForestTemple_BossIn"));
    CHECK_FALSE(CoopBossScenes::RefuseAsk("Dm_ForestTemple_BossOut"));  // (his death still plays)
    CHECK_FALSE(CoopBossScenes::RefuseAsk("SageOfFire_BossAppear"));    // (another boss's)
    CoopBossScenes::RefusedDeaths().store(0);
}

TEST_CASE("fix-phantom-intro-replay-0152: a first ask in the fight, or one after a reload, still plays (report #30)") {
    const auto plays = [](Director& d, std::uint64_t t) {
        CHECK(d.Tick(PhantomAt(false, std::nullopt), {}, t).refuse_deaths == 0);
        const Actions out = d.Tick(PhantomAt(true, true), Took(kPhantomSetting), t + 100'000);
        CHECK_FALSE(out.skip);
        CHECK(out.refuse_deaths == 0);
    };
    SUBCASE("we came in late: our game's first ask") {
        Director d;
        const Vec at = *PhantomAt(false, true).position;
        d.Receive(Scene(1, kPhantom, proto::BossSceneKind::intro_start, at, "ForestTemple"));
        d.Receive(Scene(1, kPhantom, proto::BossSceneKind::intro_end, at, "ForestTemple"));
        plays(d, 30'000'000);
    }
    SUBCASE("a reload in the fight: the boss is gone here, the room's ask makes him again") {
        Director d;
        PhantomFightOn(d);
        CHECK(d.Tick(PhantomAt(false, true), {}, 21'000'000).refuse_deaths == kPhantomIntro);
        d.Tick(Local{}, {}, 30'000'000);  // the load
        d.Tick(Local{}, {}, 31'500'000);
        // Made again from its flag before the room asks: still the first ask since.
        CHECK(d.Tick(PhantomAt(false, true), {}, 32'000'000).refuse_deaths == 0);
        plays(d, 33'000'000);
    }
    SUBCASE("deleted alive (a walk out, his room unloaded): boss_made still says alive, but he is not there") {
        Director d;
        PhantomFightOn(d);
        CHECK(d.Tick(PhantomAt(false, true), {}, 21'000'000).refuse_deaths == kPhantomIntro);
        Local gone = PhantomAt(false, true);
        gone.boss_gone = true;
        CHECK(d.Tick(gone, {}, 30'000'000).refuse_deaths == 0);
        CHECK(d.Tick(gone, {}, 31'000'000).refuse_deaths == 0);
        plays(d, 32'000'000);
    }
    SUBCASE("our Link out of his area, his body kept by our game") {
        Director d;
        PhantomFightOn(d);
        CHECK(d.Tick(PhantomAt(false, true), {}, 21'000'000).refuse_deaths == kPhantomIntro);
        Local out = PhantomAt(false, true);
        out.position->x += 500.0f;
        CHECK(d.Tick(out, {}, 30'000'000).refuse_deaths == 0);
        CHECK(d.Tick(out, {}, 31'000'000).refuse_deaths == 0);
        plays(d, 32'000'000);
    }
}

TEST_CASE("fix-phantom-intro-replay-0152: the refused second ask is logged once, with its time") {
    Director d;
    PhantomFightOn(d);
    d.Tick(PhantomAt(false, true), {}, 21'000'000);
    const std::vector<CoopBossScenes::Request> refused{{kPhantomSetting, false}};
    const auto lines = [&](std::uint64_t t) {
        std::size_t n = 0;
        for (const std::string& l : d.Tick(PhantomAt(false, true), refused, t).log) {
            n += l.find("asked it again 45 s after it ended here") != std::string::npos ? 1 : 0;
        }
        return n;
    };
    CHECK(lines(66'000'000) == 1);
    CHECK(lines(66'100'000) == 0);
}

TEST_CASE("fix-phantom-intro-replay-0152: an ask refused every frame is logged once, until its reason changes or it is taken") {
    CoopBossScenes::AskLines lines;
    CHECK(lines.Line(kPhantomSetting, true, false));
    CHECK(lines.Line(kPhantomSetting, false, true));
    for (int frame = 0; frame < 100; ++frame) {
        CHECK_FALSE(lines.Line(kPhantomSetting, false, true));
        CHECK(lines.Line("Dm_Deku_BossIn", false, false).has_value() == (frame == 0));  // another event, asked between
    }
    CHECK(lines.Line(kPhantomSetting, false, false));  // refused by the game itself now
    CHECK_FALSE(lines.Line(kPhantomSetting, false, false));
    CHECK(lines.Line(kPhantomSetting, true, false));  // taken: always said
    CHECK(lines.Line(kPhantomSetting, false, false));
}

// design-final-intro-late-0153 phase 1: Ganon's last field. Every game plays its own intro (the only maker of its fight);
// a game that comes after the Master Sword moment asks that scene itself, right after its own intro.
namespace {

constexpr std::uint8_t kGanon = 9;
constexpr std::uint8_t kSwordRow = 11;
const std::string kField = "FinalBattleField";
const char* const kAppear2 = "InsideGanonCastle_Dungeon_BossAppear_2";
const char* const kSwordAsk = "InsideGanonCastle_Dungeon_Boss_GetMasterSword";
const Vec kFieldEntrance{-60.0f, 100.0f, 0.0f};  // 60 m from kFieldRing
const Vec kFieldRing{0.0f, 100.0f, 0.0f};

enum class Half { none, first, second };  // which of Ganon's halves stands in that game

Local OnField(std::uint8_t self, Half half, bool event = false, const Vec& p = kFieldRing) {
    Local l = At(p, self, event, kField);
    l.others = true;
    l.rtt_ms = 100;
    l.boss_later = half == Half::second;  // as the glue reads them (LastBossOnWalk)
    l.boss_made = half == Half::first;
    return l;
}

std::vector<proto::BossScene> From(const Actions& a, std::uint8_t player) {
    std::vector<proto::BossScene> out = a.send;
    for (auto& m : out) m.player_number = player;
    return out;
}

// That game's own intro, start to end. What it sent at its start.
std::vector<proto::BossScene> PlayAppear(Director& d, std::uint8_t self, std::uint64_t t, const Vec& p = kFieldRing) {
    const Actions out = d.Tick(OnField(self, Half::none, true, p), Took(kAppear2), t);
    CHECK_FALSE(out.play);
    CHECK_FALSE(out.skip);
    CHECK_FALSE(out.move_to);
    d.Tick(OnField(self, Half::first, true, p), {}, t + 200'000);
    return From(out, self);
}

// ... and the sword scene its own Ganon reaches, to its end: the second half stands.
void PlaySword(Director& d, std::uint8_t self, std::uint64_t t) {
    d.Tick(OnField(self, Half::first, true), Took(kSwordAsk), t);
    d.Tick(OnField(self, Half::first, true), {}, t + 200'000);
    d.Tick(OnField(self, Half::second), {}, t + 20'000'000);
}

// A game that fought from the start and is past the sword moment at 60 s.
void PartyInSecondHalf(Director& d, std::uint8_t self) {
    PlayAppear(d, self, 1'000'000);
    d.Tick(OnField(self, Half::first), {}, 10'000'000);
    PlaySword(d, self, 30'000'000);
    REQUIRE(d.phase(kGanon) == Phase::fight);
}

std::vector<proto::BossScene> Hear(Director& d, const Local& l, const std::vector<proto::BossScene>& in, std::uint64_t t) {
    for (const auto& m : in) d.Receive(m);
    const Actions out = d.Tick(l, {}, t);
    CHECK_FALSE(out.play);
    CHECK_FALSE(out.skip);
    CHECK_FALSE(out.move_to);
    return From(out, l.self);
}

// The times our game asked the sword scene over a stretch of ticks (nothing takes it).
std::vector<std::uint64_t> SwordAsks(Director& d, const Local& l, std::uint64_t from, std::uint64_t to) {
    std::vector<std::uint64_t> at;
    for (std::uint64_t t = from; t <= to; t += 250'000) {
        if (d.Tick(l, {}, t).play == std::optional<std::string>(kSwordAsk)) at.push_back(t);
    }
    return at;
}

} // namespace

TEST_CASE("design-final-intro-late-0153: Ganon's appear is each game's own: known, never held, joined or skipped") {
    CHECK(CoopBossScenes::OfEvent(kAppear2) == std::pair{kGanon, CoopBossScenes::Kind::intro});
    Director a, b;
    Actions out = a.Tick(OnField(1, Half::none), {}, 500'000);
    CHECK((out.hold & (1u << kGanon)) == 0);
    CHECK((out.hold & (1u << kGanondorf)) != 0);  // (Ganondorf's: as before)
    out = a.Tick(OnField(1, Half::none, true), Took(kAppear2), 1'000'000);
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].boss == kGanon);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
    CHECK(out.send[0].start_in_ms == 0);
    CHECK((out.hold & (1u << kGanon)) == 0);
    // B, on the field: plays nothing, is moved nowhere, answers nothing (no fight known).
    CHECK(Hear(b, OnField(2, Half::none), From(out, 1), 1'100'000).empty());
    CHECK(b.phase(kGanon) == Phase::intro);
    // B's own, while A's runs: not skipped, not even when A's ends.
    out = b.Tick(OnField(2, Half::none, true), Took(kAppear2), 2'000'000);
    CHECK_FALSE(out.skip);
    REQUIRE(out.send.size() == 1);
    CHECK(b.starter(kGanon) == 2);
    CHECK(Hear(a, OnField(1, Half::none, true), From(out, 2), 2'050'000).empty());  // A's own runs: no answer
    b.Receive(Scene(1, kGanon, proto::BossSceneKind::intro_end, kFieldRing, kField));
    for (std::uint64_t t = 2'100'000; t < 9'000'000; t += 500'000) {
        out = b.Tick(OnField(2, Half::first, true), {}, t);
        CHECK_FALSE(out.skip);
        CHECK((out.hold & (1u << kGanon)) == 0);
    }
    b.Tick(OnField(2, Half::first), {}, 9'000'000);
    CHECK(b.phase(kGanon) == Phase::fight);
    // Elsewhere: one chat line, nothing else.
    Director far;
    far.Receive(Scene(1, kGanon, proto::BossSceneKind::intro_start, kFieldRing, kField));
    out = far.Tick(At(kInRoom, 3, false, "Kakariko"), {}, 1'000'000);
    CHECK(out.chat.size() == 1);
    CHECK_FALSE(out.play);
    // ... and it does not use up the line of his death.
    far.Receive(Scene(1, kGanon, proto::BossSceneKind::outro_start, kFieldRing, kField));
    out = far.Tick(At(kInRoom, 3, false, "Kakariko"), {}, 2'000'000);
    REQUIRE(out.chat.size() == 1);
    CHECK(out.chat[0].text == "beat Ganon");
    CHECK_FALSE(out.play);
}

TEST_CASE("design-final-intro-late-0153: late after the sword moment: the sword scene right after our own intro") {
    Director a, b;
    PartyInSecondHalf(a, 1);
    const auto start = PlayAppear(b, 2, 60'000'000, kFieldEntrance);  // (60 m from the fight)
    REQUIRE(start.size() == 1);
    const auto told = Hear(a, OnField(1, Half::second), start, 60'300'000);
    REQUIRE(told.size() == 2);
    CHECK(told[0].boss == kGanon);
    CHECK(told[0].kind == proto::BossSceneKind::intro_end);
    CHECK(told[1].boss == kSwordRow);
    CHECK(told[1].kind == proto::BossSceneKind::intro_end);
    CHECK(Hear(b, OnField(2, Half::first, true, kFieldEntrance), told, 60'500'000).empty());  // in our intro: nothing

    SUBCASE("asked once our event is over, taken: never again") {
        Actions out = b.Tick(OnField(2, Half::first, false, kFieldEntrance), {}, 70'000'000);
        CHECK(out.play == std::optional<std::string>(kSwordAsk));
        CHECK((out.hold & (1u << kSwordRow)) == 0);
        out = b.Tick(OnField(2, Half::first, true, kFieldEntrance), Took(kSwordAsk), 70'200'000);
        CHECK_FALSE(out.skip);
        CHECK(out.send.empty());  // nothing told: the party is past it
        CHECK(b.StageChangePlaying());
        b.Tick(OnField(2, Half::first, true, kFieldEntrance), {}, 70'400'000);
        CHECK(SwordAsks(b, OnField(2, Half::second), 90'000'000, 120'000'000).empty());
        CHECK(b.phase(kGanon) == Phase::fight);
    }
    SUBCASE("never taken: at most five asks, 2 s apart, then our own first half") {
        const auto asks = SwordAsks(b, OnField(2, Half::first), 70'000'000, 120'000'000);
        REQUIRE(asks.size() == 5);
        for (std::size_t i = 1; i < asks.size(); ++i) CHECK(asks[i] - asks[i - 1] >= 2'000'000);
    }
    SUBCASE("not without our first half, not while its place is unread, not off the field") {
        CHECK(SwordAsks(b, OnField(2, Half::none), 70'000'000, 80'000'000).empty());
        Local unread = OnField(2, Half::first);
        unread.boss_made.reset();
        CHECK(SwordAsks(b, unread, 80'250'000, 90'000'000).empty());
        CHECK(SwordAsks(b, At(kFieldRing, 2, false, "Kakariko"), 90'250'000, 100'000'000).empty());
        CHECK(SwordAsks(b, OnField(2, Half::first), 100'250'000, 100'250'000).size() == 1);
    }
    SUBCASE("a restart soon after our own sword scene: told anew, asked again") {
        b.Tick(OnField(2, Half::first), {}, 70'000'000);
        PlaySword(b, 2, 70'200'000);
        const auto again = PlayAppear(b, 2, 100'000'000);
        REQUIRE(again.size() == 1);
        CHECK(again[0].kind == proto::BossSceneKind::intro_start);
        CHECK(b.phase(kSwordRow) == Phase::none);  // forgotten until told
        const auto told_again = Hear(a, OnField(1, Half::second), again, 100'300'000);
        REQUIRE(told_again.size() == 2);
        Hear(b, OnField(2, Half::first, true), told_again, 100'500'000);
        Actions out = b.Tick(OnField(2, Half::first), {}, 110'000'000);
        CHECK(out.play == std::optional<std::string>(kSwordAsk));
        // (within 60 s of the last one: it is no replay)
        b.Tick(OnField(2, Half::first, true), Took(kSwordAsk), 110'200'000);
        b.Tick(OnField(2, Half::first, true), {}, 110'400'000);
        CHECK(SwordAsks(b, OnField(2, Half::first), 130'000'000, 150'000'000).empty());
    }
}

TEST_CASE("design-final-intro-late-0153: who answers a late intro: only a game whose second half stands now") {
    SUBCASE("the party in the first half: the fight is on, no stage") {
        Director a, b;
        PlayAppear(a, 1, 1'000'000);
        a.Tick(OnField(1, Half::first), {}, 10'000'000);
        const auto told = Hear(a, OnField(1, Half::first), PlayAppear(b, 2, 20'000'000), 20'300'000);
        REQUIRE(told.size() == 1);
        CHECK(told[0].boss == kGanon);
        Hear(b, OnField(2, Half::first, true), told, 20'500'000);
        CHECK(SwordAsks(b, OnField(2, Half::first), 30'000'000, 60'000'000).empty());
    }
    SUBCASE("a party wipe: everybody is back at the first half, nobody gets an early sword scene") {
        Director a, b, c;
        PartyInSecondHalf(a, 1);
        PartyInSecondHalf(b, 2);
        c.Receive(Scene(1, kSwordRow, proto::BossSceneKind::intro_start, kFieldRing, kField));  // C only heard of it
        c.Tick(At(kInRoom, 3, false, "Kakariko"), {}, 30'000'000);
        const auto start = PlayAppear(a, 1, 100'000'000);
        const auto told = Hear(b, OnField(2, Half::none), start, 100'300'000);
        REQUIRE(told.size() == 1);
        CHECK(told[0].boss == kGanon);
        CHECK(Hear(c, OnField(3, Half::none), start, 100'300'000).empty());
        Hear(a, OnField(1, Half::first, true), told, 100'500'000);
        CHECK(SwordAsks(a, OnField(1, Half::first), 110'000'000, 140'000'000).empty());
        // C walks in: its heard stage is forgotten too, A (first half) tells no stage.
        const auto told_c = Hear(a, OnField(1, Half::first), PlayAppear(c, 3, 141'000'000), 141'300'000);
        REQUIRE(told_c.size() == 1);
        Hear(c, OnField(3, Half::first, true), told_c, 141'500'000);
        CHECK(SwordAsks(c, OnField(3, Half::first), 150'000'000, 170'000'000).empty());
    }
    SUBCASE("a party wipe, one still on the Game Over screen: its second half stands behind it, but it tells no stage") {
        Director a, b, c;
        PartyInSecondHalf(a, 1);
        PartyInSecondHalf(b, 2);
        const auto start = PlayAppear(a, 1, 100'000'000);  // A pressed Try Again first
        Local dead = OnField(2, Half::second, true);
        dead.link_dead = true;
        const auto told = Hear(b, dead, start, 100'300'000);
        REQUIRE(told.size() == 1);
        CHECK(told[0].boss == kGanon);
        Hear(a, OnField(1, Half::first, true), told, 100'500'000);
        CHECK(SwordAsks(a, OnField(1, Half::first), 110'000'000, 140'000'000).empty());
        // One player still up in the second half: that game answers.
        PartyInSecondHalf(c, 3);
        CHECK(Hear(c, OnField(3, Half::second), start, 100'300'000).size() == 2);
    }
    SUBCASE("a game that lost what it knew (a reconnect) still answers: its second half stands") {
        Director a, b;
        PartyInSecondHalf(a, 1);
        a.Reset();
        const auto told = Hear(a, OnField(1, Half::second), PlayAppear(b, 2, 60'000'000), 60'300'000);
        REQUIRE(told.size() == 2);
        CHECK(told[1].boss == kSwordRow);
        CHECK(a.phase(kGanon) == Phase::fight);
    }
    SUBCASE("late during the party's sword scene: told, asked after our own intro") {
        Director a, b;
        PlayAppear(a, 1, 1'000'000);
        a.Tick(OnField(1, Half::first), {}, 10'000'000);
        a.Tick(OnField(1, Half::first, true), Took(kSwordAsk), 30'000'000);
        const auto told = Hear(a, OnField(1, Half::first, true), PlayAppear(b, 2, 30'500'000), 30'800'000);
        REQUIRE(told.size() == 2);
        Hear(b, OnField(2, Half::first, true), told, 31'000'000);
        CHECK(SwordAsks(b, OnField(2, Half::first), 40'000'000, 40'000'000).size() == 1);
    }
    SUBCASE("two late together, the lower number second: each catches up by itself") {
        Director a, b, c;
        PartyInSecondHalf(a, 1);
        const auto start_c = PlayAppear(c, 3, 60'000'000);
        const auto start_b = PlayAppear(b, 2, 60'500'000);
        Hear(c, OnField(3, Half::first, true), start_b, 60'800'000);
        Hear(b, OnField(2, Half::first, true), start_c, 60'800'000);
        auto told = Hear(a, OnField(1, Half::second), start_c, 60'800'000);
        for (const auto& m : Hear(a, OnField(1, Half::second), start_b, 60'900'000)) told.push_back(m);
        REQUIRE(told.size() == 4);
        Hear(b, OnField(2, Half::first, true), told, 61'000'000);
        Hear(c, OnField(3, Half::first, true), told, 61'000'000);
        CHECK(SwordAsks(b, OnField(2, Half::first), 70'000'000, 70'000'000).size() == 1);
        CHECK(SwordAsks(c, OnField(3, Half::first), 70'000'000, 70'000'000).size() == 1);
    }
}

TEST_CASE("design-final-intro-late-0153: the party's own sword moment keeps its shared start") {
    // Ganon's first half still stands when his sword moment starts: the catch-up must not ask it before the shared time.
    Director a, b;
    for (Director* d : {&a, &b}) {
        const std::uint8_t self = d == &a ? 1 : 2;
        PlayAppear(*d, self, 1'000'000);
        d->Tick(OnField(self, Half::first), {}, 10'000'000);
    }
    Actions out = a.Tick(OnField(1, Half::first), {Request{kSwordAsk, false}}, 30'000'000);  // held at the request
    const auto start = From(out, 1);
    REQUIRE(start.size() == 1);
    CHECK(start[0].start_in_ms == 250);
    CHECK_FALSE(out.play);
    CHECK_FALSE(a.Tick(OnField(1, Half::first), {}, 30'100'000).play);
    CHECK(Hear(b, OnField(2, Half::first), start, 30'050'000).empty());
    CHECK_FALSE(b.Tick(OnField(2, Half::first), {}, 30'100'000).play);
    CHECK(b.Tick(OnField(2, Half::first), {}, 30'250'000).play == std::optional<std::string>(kSwordAsk));
    CHECK_FALSE(b.Tick(OnField(2, Half::first), {}, 30'300'000).play);  // asked once, not twice
}

// design-final-intro-late-0153 phase 2: his death, heard before our game has his second half, waits for it.
namespace {

const char* const kGanonDie = "InsideGanonCastle_Dungeon_BossDie_2";
const std::string kEscapeScene = "CrumblingGanonCastle";

proto::BossScene GanonDied(std::uint8_t from) {
    return Scene(from, kGanon, proto::BossSceneKind::outro_start, kFieldRing, kField);
}

// Our second half as the glue reads it: standing, ours, dead or alive.
Local SecondHalf(std::uint8_t self, bool alive, bool event = false) {
    Local l = OnField(self, Half::second, event);
    l.boss_ours = true;
    l.boss_alive = alive;
    return l;
}

// Every ask of ours over a stretch of ticks, nothing taken.
std::vector<std::string> Asks(Director& d, const Local& l, std::uint64_t from, std::uint64_t to) {
    std::vector<std::string> out;
    for (std::uint64_t t = from; t <= to; t += 250'000) {
        if (const Actions a = d.Tick(l, {}, t); a.play) out.push_back(*a.play);
    }
    return out;
}

// The sword scene asked at t, taken and over; then his death asked, once, taken and over.
void SwordThenDeath(Director& d, std::uint8_t self, std::uint64_t t) {
    CHECK(d.DeathDue(kGanon));
    CHECK(d.Tick(OnField(self, Half::first), {}, t).play == std::optional<std::string>(kSwordAsk));
    CHECK(d.DeathDue(kGanon));  // (the first half still stands: never named dying)
    CHECK_FALSE(d.Tick(OnField(self, Half::first, true), Took(kSwordAsk), t + 200'000).skip);
    CHECK_FALSE(d.Tick(OnField(self, Half::second, true), {}, t + 400'000).play);  // his second half, in the scene
    CHECK(d.DeathDue(kGanon));
    CHECK(d.DeathMayRun(kGanon));
    const Actions out = d.Tick(SecondHalf(self, false), {}, t + 20'000'000);
    CHECK(out.play == std::optional<std::string>(kGanonDie));
    CHECK_FALSE(d.DeathDue(kGanon));
    CHECK_FALSE(d.Tick(SecondHalf(self, false, true), Took(kGanonDie), t + 20'200'000).skip);
    d.Tick(SecondHalf(self, false, true), {}, t + 20'400'000);
    CHECK(d.phase(kGanon) == Phase::outro);
    d.Tick(SecondHalf(self, false), {}, t + 60'000'000);
    CHECK(d.phase(kGanon) == Phase::done);
    CHECK(Asks(d, SecondHalf(self, false), t + 60'250'000, t + 80'000'000).empty());
}

} // namespace

TEST_CASE("design-final-intro-late-0153 phase 2: a death heard before our second half: the sword scene, then his death") {
    Director b;
    SUBCASE("on the field in our first half, nobody left to answer") {
        PlayAppear(b, 2, 1'000'000);
        b.Tick(OnField(2, Half::first), {}, 10'000'000);
        b.Receive(GanonDied(1));
        b.Receive(proto::PlayerLeft{1});
        // Not asked now: neither the setting nor the flow alone.
        const Actions out = b.Tick(OnField(2, Half::first, true), {}, 11'000'000);
        CHECK_FALSE(out.play);
        CHECK(b.phase(kGanon) == Phase::outro);
        SwordThenDeath(b, 2, 12'000'000);
    }
    SUBCASE("in the escape: kept through a load and our own intro") {
        b.Receive(GanonDied(1));
        Actions out = b.Tick(At(kInRoom, 2, false, kEscapeScene), {}, 1'000'000);
        CHECK_FALSE(out.play);
        REQUIRE(out.chat.size() == 1);
        CHECK(out.chat[0].text == "beat Ganon");
        Local loading = At(kInRoom, 2);
        loading.scene.reset();
        CHECK(Asks(b, loading, 2'000'000, 4'000'000).empty());
        CHECK(Asks(b, OnField(2, Half::none), 5'000'000, 9'000'000).empty());
        const auto start = PlayAppear(b, 2, 10'000'000);
        REQUIRE(start.size() == 1);  // (still says it is late)
        CHECK(start[0].kind == proto::BossSceneKind::intro_start);
        SwordThenDeath(b, 2, 20'000'000);
    }
    SUBCASE("heard while the scene loads, its owner's end heard too") {
        b.Receive(GanonDied(1));
        Local loading = At(kInRoom, 2);
        loading.scene.reset();
        b.Tick(loading, {}, 1'000'000);
        b.Receive(Scene(1, kGanon, proto::BossSceneKind::outro_end, kFieldRing, kField));
        b.Tick(loading, {}, 2'000'000);
        PlayAppear(b, 2, 10'000'000);
        SwordThenDeath(b, 2, 20'000'000);
    }
    SUBCASE("heard during our own sword scene: asked when it is over") {
        PlayAppear(b, 2, 1'000'000);
        b.Tick(OnField(2, Half::first), {}, 10'000'000);
        b.Tick(OnField(2, Half::first, true), Took(kSwordAsk), 30'000'000);
        b.Tick(OnField(2, Half::second, true), {}, 30'200'000);
        b.Receive(GanonDied(1));
        CHECK(Asks(b, OnField(2, Half::second, true), 31'000'000, 60'000'000).empty());  // (the Draw button waits)
        CHECK(b.DeathDue(kGanon));
        CHECK(b.Tick(SecondHalf(2, false), {}, 61'000'000).play == std::optional<std::string>(kGanonDie));
    }
    SUBCASE("our second half still alive when its turn comes: waits for it to die, as any copy") {
        b.Receive(GanonDied(1));
        b.Tick(OnField(2, Half::none), {}, 1'000'000);
        PlayAppear(b, 2, 2'000'000);
        CHECK(b.Tick(OnField(2, Half::first), {}, 10'000'000).play == std::optional<std::string>(kSwordAsk));
        b.Tick(OnField(2, Half::first, true), Took(kSwordAsk), 10'200'000);
        b.Tick(OnField(2, Half::second, true), {}, 10'400'000);
        Local copy = SecondHalf(2, true);
        copy.boss_ours = false;
        CHECK_FALSE(b.Tick(copy, {}, 30'000'000).play);
        CHECK_FALSE(b.DeathDue(kGanon));  // (from now on every body of his is named dying)
        copy.boss_alive = false;
        CHECK(b.Tick(copy, {}, 30'250'000).play == std::optional<std::string>(kGanonDie));
    }
    SUBCASE("the sword scene never taken: five asks, his death never asked, our own fight goes on") {
        PlayAppear(b, 2, 1'000'000);
        b.Tick(OnField(2, Half::first), {}, 10'000'000);
        b.Receive(GanonDied(1));
        const auto asks = Asks(b, OnField(2, Half::first), 11'000'000, 90'000'000);
        CHECK(asks == std::vector<std::string>(5, kSwordAsk));
    }
}

TEST_CASE("design-final-intro-late-0153 phase 2: a death heard with our second half here is asked as before") {
    Director b;
    PartyInSecondHalf(b, 2);
    b.Receive(GanonDied(1));
    const Actions out = b.Tick(SecondHalf(2, false), {}, 60'000'000);
    CHECK(out.play == std::optional<std::string>(kGanonDie));
    CHECK(out.send.empty());
    CHECK_FALSE(b.DeathDue(kGanon));
}

TEST_CASE("design-final-intro-late-0153 phase 2: a game whose Ganon dies now tells a late one all of it") {
    Director a, b;
    PartyInSecondHalf(a, 1);
    a.Tick(SecondHalf(1, false, true), Took(kGanonDie), 60'000'000);
    a.Tick(SecondHalf(1, false, true), {}, 60'200'000);
    const auto start = PlayAppear(b, 2, 61'000'000);  // (B joined the session after his death: heard nothing)
    const auto told = Hear(a, OnField(1, Half::none, true), start, 61'300'000);
    REQUIRE(told.size() == 3);
    CHECK(told[0].boss == kGanon);
    CHECK(told[0].kind == proto::BossSceneKind::intro_end);
    CHECK(told[1].boss == kSwordRow);
    CHECK(told[1].kind == proto::BossSceneKind::intro_end);
    CHECK(told[2].boss == kGanon);
    CHECK(told[2].kind == proto::BossSceneKind::outro_start);
    CHECK(Hear(b, OnField(2, Half::first, true), told, 61'500'000).empty());
    SwordThenDeath(b, 2, 70'000'000);
    // Over in A's game: nothing told any more (an earlier try's death is not this one's).
    a.Tick(OnField(1, Half::none), {}, 100'000'000);
    CHECK(a.phase(kGanon) == Phase::done);
    Director c;
    CHECK(Hear(a, OnField(1, Half::none), PlayAppear(c, 3, 101'000'000), 101'300'000).empty());
}

TEST_CASE("design-final-intro-late-0153 phase 2: a death heard elsewhere, or left behind, is not ours later") {
    Director b;
    SUBCASE("heard in Kakariko") {
        b.Receive(GanonDied(1));
        CHECK_FALSE(b.Tick(At(kInRoom, 2, false, "Kakariko"), {}, 1'000'000).play);
        CHECK_FALSE(b.DeathDue(kGanon));
    }
    SUBCASE("kept in the escape, then another scene") {
        b.Receive(GanonDied(1));
        b.Tick(At(kInRoom, 2, false, kEscapeScene), {}, 1'000'000);
        CHECK(b.DeathDue(kGanon));
        b.Tick(At(kInRoom, 2, false, "Kakariko"), {}, 2'000'000);
        CHECK_FALSE(b.DeathDue(kGanon));
    }
    SUBCASE("a boss rush stage's Ganon, heard in the escape") {
        b.Receive(Scene(1, kGanon, proto::BossSceneKind::outro_start, kFieldRing, "GanonStage"));
        b.Tick(At(kInRoom, 2, false, kEscapeScene), {}, 1'000'000);
        CHECK_FALSE(b.DeathDue(kGanon));
    }
    // Our own later fight: a new one, to its own end.
    PlayAppear(b, 2, 100'000'000);
    b.Tick(OnField(2, Half::first), {}, 110'000'000);
    CHECK(b.phase(kGanon) == Phase::fight);
    CHECK(Asks(b, OnField(2, Half::first), 110'250'000, 140'000'000).empty());
}

TEST_CASE("design-final-intro-late-0153 phase 2: his death again, after an ending played here") {
    Director b;
    PartyInSecondHalf(b, 2);
    b.Tick(SecondHalf(2, false, true), Took(kGanonDie), 60'000'000);
    b.Tick(SecondHalf(2, false, true), {}, 60'200'000);
    b.Tick(OnField(2, Half::none), {}, 90'000'000);
    REQUIRE(b.phase(kGanon) == Phase::done);
    // Said to a late player just after ours: not for us.
    b.Receive(GanonDied(1));
    b.Tick(OnField(2, Half::none), {}, 95'000'000);
    CHECK_FALSE(b.DeathDue(kGanon));
    // The end fought again, and we are late to it.
    b.Receive(GanonDied(1));
    b.Tick(At(kInRoom, 2, false, kEscapeScene), {}, 900'000'000);
    CHECK(b.DeathDue(kGanon));
    PlayAppear(b, 2, 910'000'000);
    SwordThenDeath(b, 2, 920'000'000);
}

TEST_CASE("design-final-intro-late-0153 phase 2: a kept death never ends a new fight") {
    Director b;
    b.Receive(GanonDied(1));
    b.Tick(At(kInRoom, 2, false, kEscapeScene), {}, 1'000'000);
    REQUIRE(b.DeathDue(kGanon));
    const auto again = [](std::uint8_t player) {
        return Scene(player, kGanon, proto::BossSceneKind::intro_start, kFieldRing, kField);
    };
    SUBCASE("the player who beat him fights again while we are still in the escape") {
        b.Receive(again(1));
        b.Tick(At(kInRoom, 2, false, kEscapeScene), {}, 300'000'000);
        CHECK_FALSE(b.DeathDue(kGanon));
        PlayAppear(b, 2, 310'000'000);
        CHECK(Asks(b, OnField(2, Half::first), 320'000'000, 350'000'000).empty());
        CHECK(b.phase(kGanon) == Phase::fight);
    }
    SUBCASE("another one whose game played it too, while our first half stands") {
        b.Receive(Scene(3, kGanon, proto::BossSceneKind::outro_end, kFieldRing, kField));
        PlayAppear(b, 2, 310'000'000);
        CHECK(b.DeathDue(kGanon));  // (our own intro is the way to it)
        b.Receive(again(3));
        b.Tick(OnField(2, Half::first, true), {}, 311'000'000);
        CHECK_FALSE(b.DeathDue(kGanon));
        CHECK(Asks(b, OnField(2, Half::first), 320'000'000, 350'000'000).empty());
        CHECK(b.phase(kGanon) == Phase::fight);
    }
    SUBCASE("another late player's intro, or one with the number of a player who left: kept") {
        b.Receive(again(3));
        b.Receive(proto::PlayerLeft{1});
        b.Receive(again(1));
        b.Tick(At(kInRoom, 2, false, kEscapeScene), {}, 2'000'000);
        CHECK(b.DeathDue(kGanon));
        PlayAppear(b, 2, 10'000'000);
        SwordThenDeath(b, 2, 20'000'000);
    }
    SUBCASE("the title screen: the next file may be another one") {
        Local title = At(kInRoom, 2);
        title.scene.reset();
        title.title = true;
        b.Tick(title, {}, 2'000'000);
        CHECK_FALSE(b.DeathDue(kGanon));
        b.Receive(GanonDied(3));
        b.Tick(title, {}, 3'000'000);
        CHECK_FALSE(b.DeathDue(kGanon));
        PlayAppear(b, 2, 10'000'000);
        CHECK(Asks(b, OnField(2, Half::first), 20'000'000, 50'000'000).empty());
    }
}

TEST_CASE("design-final-intro-late-0153 phase 2: our second half stands, but we forgot its sword scene (a reconnect)") {
    Director b;  // (Reset: nothing known)
    b.Receive(GanonDied(1));
    b.Tick(OnField(2, Half::none), {}, 1'000'000);  // (the object walk not fresh on that tick)
    CHECK(b.DeathDue(kGanon));
    CHECK(b.Tick(SecondHalf(2, false), {}, 1'250'000).play == std::optional<std::string>(kGanonDie));
}

// boss-fight-reset (lane 194a, Phantom Ganon): a fight all have left is over for every game.
namespace {

const Vec kForestIn{-9.2f, 74.7f, -67.8f};  // where both Links stood in that fight
const Vec kForestFar{0.0f, 0.0f, 0.0f};

struct ForestGame {
    Director d;
    std::uint8_t self;
    std::uint64_t t = 1'000'000;
    std::vector<Local::Place> places{};

    Local Here(const Vec& p, bool event = false) {
        Local l = At(p, self, event, "ForestTemple");
        l.boss_made = true;
        l.others = true;
        l.others_at = places;
        return l;
    }
    Local Load() {
        Local l;
        l.self = self;
        l.others = true;
        l.others_at = places;
        return l;
    }
    Actions Tick(const Local& l, const std::vector<Request>& ours = {}) { return d.Tick(l, ours, t += 100'000); }
    void Says(std::uint8_t from, proto::BossState state) {
        d.Receive(proto::BossRoom{from, "ForestTemple", kPhantom, state});
    }
    // Player 1's intro, played by all, and its end: the fight is on. `in`: our Link is in the room too.
    void ToFight(bool in) {
        const Vec at = in ? kForestIn : kForestFar;
        Tick(Here(at));
        if (self == 1) {
            Tick(Here(at, true), Took("Dm_ForestTemple_BossIn"));
            Tick(Here(at, true));
        } else {
            d.Receive(Scene(1, kPhantom, proto::BossSceneKind::intro_start, kForestIn, "ForestTemple"));
            Tick(Here(at));
            if (in) {
                Tick(Here(at, true), Took("Dm_ForestTemple_BossIn"));
                Tick(Here(at, true));
            }
            d.Receive(Scene(1, kPhantom, proto::BossSceneKind::intro_end, kForestIn, "ForestTemple"));
        }
        Tick(Here(at));
        REQUIRE(d.phase(kPhantom) == Phase::fight);
    }
};

} // namespace

TEST_CASE("boss-fight-reset: the last one out ends the fight in every game, and the next intro is shared again") {
    ForestGame a{{}, 1}, b{{}, 2}, c{{}, 3};  // c is elsewhere in the temple all along
    a.ToFight(true);
    b.ToFight(true);
    c.ToFight(false);
    a.Says(2, proto::BossState::intro_end);
    b.Says(1, proto::BossState::intro_end);
    c.Says(1, proto::BossState::intro_end);
    c.Says(2, proto::BossState::intro_end);
    // A goes through a load and is out: B is still in, nothing is over.
    a.Tick(a.Load());
    a.Tick(a.Here(kForestFar));
    b.Says(1, proto::BossState::left);
    c.Says(1, proto::BossState::left);
    b.Tick(b.Here(kForestIn));
    c.Tick(c.Here(kForestFar));
    CHECK(a.d.phase(kPhantom) == Phase::fight);
    CHECK(b.d.phase(kPhantom) == Phase::fight);
    CHECK(c.d.phase(kPhantom) == Phase::fight);
    // B's map change (its event, then a load): in until its game says otherwise.
    b.Tick(b.Here(kForestIn, true));
    b.Tick(b.Load());
    CHECK(b.d.phase(kPhantom) == Phase::fight);
    b.Tick(b.Here(kForestFar));
    a.Says(2, proto::BossState::left);
    c.Says(2, proto::BossState::left);
    a.Tick(a.Here(kForestFar));
    c.Tick(c.Here(kForestFar));
    CHECK(a.d.phase(kPhantom) == Phase::none);
    CHECK(b.d.phase(kPhantom) == Phase::none);
    CHECK(c.d.phase(kPhantom) == Phase::none);
    // Again within the minute: a new fight's intro, told to the others, no replay and no late arrival.
    const Actions out = a.Tick(a.Here(kForestIn, true), Took("Dm_ForestTemple_BossIn"));
    REQUIRE(out.send.size() == 1);
    CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
    CHECK_FALSE(out.skip);
    CHECK(a.d.phase(kPhantom) == Phase::intro);
}

TEST_CASE("boss-fight-reset: a wipe and Try Again back inside the room is a new fight") {
    ForestGame a{{}, 1};
    a.ToFight(true);
    a.Says(2, proto::BossState::intro_end);
    Local dead = a.Here(kForestIn);
    dead.link_dead = true;
    a.Tick(dead);
    CHECK(a.d.phase(kPhantom) == Phase::fight);  // (down, the other fights on)
    a.Tick(a.Load());
    CHECK(a.d.phase(kPhantom) == Phase::fight);
    a.Says(2, proto::BossState::left);           // (their load after their death)
    a.t += CoopBoss::kDeadLoadUs;
    a.Tick(a.Load());
    CHECK(a.d.phase(kPhantom) == Phase::none);
    const Actions out = a.Tick(a.Here(kForestIn, true), Took("Dm_ForestTemple_BossIn"));
    CHECK(a.d.phase(kPhantom) == Phase::intro);
    CHECK_FALSE(out.skip);
}

TEST_CASE("boss-fight-reset: alone at no life, a frame that cannot be read does not end the running fight") {
    ForestGame a{{}, 1};
    a.ToFight(true);
    Local dead = a.Here(kForestIn);
    dead.link_dead = true;
    a.Tick(dead);
    a.Tick(a.Load());  // one frame without a reading
    a.Tick(dead);
    a.t += 5'000'000;
    a.Tick(dead);
    a.Tick(a.Load());  // and another, long after the first
    a.Tick(a.Here(kForestIn));  // (the bottled fairy's revive)
    CHECK(a.d.phase(kPhantom) == Phase::fight);
    a.Tick(a.Load());  // a load alone, not dead
    a.t += 5'000'000;
    a.Tick(a.Load());
    CHECK(a.d.phase(kPhantom) == Phase::fight);
    SUBCASE("a load after a death seen only when it is over") {
        a.Tick(dead);
        a.Tick(a.Load());
        a.t += 5'000'000;
        a.Tick(a.Here(kForestIn));
        CHECK(a.d.phase(kPhantom) == Phase::none);
    }
}

TEST_CASE("boss-fight-reset: a fight in a boss rush stage is judged by the starter's place, not the dungeon's room") {
    const std::string stage = "DodongoStage";
    const Vec at{5.0f, 0.0f, 5.0f};
    Director c;
    Local l = At(kFar, 3);
    l.others_at = {{1, std::nullopt, std::nullopt}};  // (their place not known yet)
    c.Receive(Scene(1, 1, proto::BossSceneKind::intro_start, at, stage));
    c.Receive(Scene(1, 1, proto::BossSceneKind::intro_end, at, stage));
    c.Tick(l, {}, 1'000'000);
    c.Tick(l, {}, 1'100'000);
    REQUIRE(c.phase(1) == Phase::fight);
    l.others_at = {{1, stage, at}};
    c.Tick(l, {}, 1'200'000);
    CHECK(c.phase(1) == Phase::fight);
    l.others_at = {{1, std::string("HyruleField"), at}};
    c.Tick(l, {}, 1'300'000);
    CHECK(c.phase(1) == Phase::none);
}

TEST_CASE("boss-fight-reset: the last one quits, also during a load") {
    ForestGame c{{}, 3};
    c.ToFight(false);
    c.Says(1, proto::BossState::intro_end);
    c.Says(2, proto::BossState::intro_end);
    c.d.Receive(proto::PlayerLeft{2});
    c.Tick(c.Here(kForestFar));
    CHECK(c.d.phase(kPhantom) == Phase::fight);
    // Player 1 is silent for a minute (a load, a menu): in.
    c.t += 60'000'000;
    c.Tick(c.Here(kForestFar));
    CHECK(c.d.phase(kPhantom) == Phase::fight);
    // Their quit and the next fight's start in one batch: the start is a new fight's.
    c.d.Receive(proto::PlayerLeft{1});
    c.d.Receive(Scene(4, kPhantom, proto::BossSceneKind::intro_start, kForestIn, "ForestTemple"));
    c.Tick(c.Here(kForestFar));
    CHECK(c.d.phase(kPhantom) == Phase::intro);
    CHECK(c.d.starter(kPhantom) == 4);
}

TEST_CASE("boss-fight-reset: a dropped connection keeps its player in the fight for the seat's hold") {
    ForestGame c{{}, 3};
    c.ToFight(false);
    c.places = {{1, std::string("ForestTemple"), kForestIn}};
    c.Tick(c.Here(kForestFar));
    c.d.Receive(proto::PlayerLeft{1, proto::LeaveReason::timed_out});
    c.places.clear();
    c.Tick(c.Here(kForestFar));
    c.t += 28'000'000;
    c.Tick(c.Here(kForestFar));
    CHECK(c.d.phase(kPhantom) == Phase::fight);
    SUBCASE("back inside: the fight goes on, and we come in late, with no shared intro") {
        c.places = {{1, std::string("ForestTemple"), kForestIn}};
        c.Says(1, proto::BossState::in_room);
        c.t += 10'000'000;
        c.Tick(c.Here(kForestFar));
        CHECK(c.d.phase(kPhantom) == Phase::fight);
        const Actions out = c.Tick(c.Here(kForestIn, true), Took("Dm_ForestTemple_BossIn"));
        CHECK(out.skip);
        CHECK(c.d.phase(kPhantom) == Phase::fight);
    }
    SUBCASE("not back in time: over") {
        c.t += 3'000'000;
        c.Tick(c.Here(kForestFar));
        CHECK(c.d.phase(kPhantom) == Phase::none);
    }
    SUBCASE("back elsewhere: over at once") {
        c.places = {{1, std::string("HyruleField"), kForestFar}};
        c.Tick(c.Here(kForestFar));
        CHECK(c.d.phase(kPhantom) == Phase::none);
    }
}

TEST_CASE("boss-fight-reset: one who only says in_room counts by where they stand") {
    ForestGame c{{}, 3};
    c.ToFight(false);
    c.Says(1, proto::BossState::intro_end);
    c.Says(2, proto::BossState::in_room);
    const auto* door = CoopLiveEvents::BossDoorOf(kPhantom);
    REQUIRE(door != nullptr);
    const std::optional<Vec> start = CoopBossDoor::Entry{}.Start(*door, 2, 1).stand;
    REQUIRE(start);
    const Vec stand = *start;
    SUBCASE("moved in with no event of their own: inside, the fight goes on") {
        c.places = {{2, std::string("ForestTemple"), kForestIn}};
        c.Says(1, proto::BossState::left);
        c.Tick(c.Here(kForestFar));
        CHECK(c.d.phase(kPhantom) == Phase::fight);
    }
    SUBCASE("waiting at the door: not in the fight") {
        c.places = {{2, std::string("ForestTemple"), stand}};
        c.Says(1, proto::BossState::left);
        c.Tick(c.Here(kForestFar));
        CHECK(c.d.phase(kPhantom) == Phase::none);
    }
    SUBCASE("their place not known: no reset on a guess") {
        c.Says(1, proto::BossState::left);
        c.Tick(c.Here(kForestFar));
        CHECK(c.d.phase(kPhantom) == Phase::fight);
    }
}

TEST_CASE("boss-fight-reset: Ganondorf has no room, the places of the players tell") {
    Director c;
    const std::string castle = "InsideGanonCastle";
    const Vec at{0.0f, 100.0f, 0.0f};
    c.Receive(Scene(1, kGanondorf, proto::BossSceneKind::intro_start, at, castle));
    c.Receive(Scene(1, kGanondorf, proto::BossSceneKind::intro_end, at, castle));
    Local l = At(kFar, 3);
    l.others_at = {{1, castle, at}};
    c.Tick(l, {}, 1'000'000);
    CHECK(c.phase(kGanondorf) == Phase::fight);
    l.others_at = {{1, std::nullopt, std::nullopt}};  // a load
    c.Tick(l, {}, 1'100'000);
    CHECK(c.phase(kGanondorf) == Phase::fight);
    l.others_at = {{1, std::string("HyruleField"), at}};
    c.Tick(l, {}, 1'200'000);
    CHECK(c.phase(kGanondorf) == Phase::none);
}

namespace {
constexpr const char* kGohmaAppear = "InsideTheDekuTree_BossAppear";
constexpr std::uint32_t kGohmaIntroBit = 1u << (kGohma + 16);
Local GohmaAt(bool ours, bool event = false) {
    Local l = At(kInRoom, 1, event);
    l.boss_ours = ours;
    return l;
}
}  // namespace

TEST_CASE("fix-gohma-intro-twice-0152: Gohma's own Appear plays once a fight while she is another player's") {
    // rc-0152-3, player 1 (profile-2008-gohma2.log 7466-7605): the door's cutscene, her Appear while she was ours, the
    // hand-over in the middle of it, then our copy asked the Appear again 1 s after it ended.
    Director d;
    d.Receive(proto::BossRoom{2, kDeku, kGohma, proto::BossState::intro_end});  // player 2 is in the fight too
    d.Tick(GohmaAt(true), {}, 1'000'000);
    CHECK(d.AppearDue(kGohma));
    d.Tick(GohmaAt(true, true), {Request{"Dm_Deku_BossIn", true, true}}, 2'000'000);
    d.Tick(GohmaAt(true, true), {}, 3'000'000);
    Actions out = d.Tick(GohmaAt(false), {}, 10'000'000);
    REQUIRE(d.phase(kGohma) == Phase::fight);
    CHECK(d.AppearDue(kGohma));                        // the door's cutscene is not it
    CHECK((out.refuse_deaths & kGohmaIntroBit) == 0);  // ... and does not use it up
    out = d.Tick(GohmaAt(true, true), Took(kGohmaAppear), 11'000'000);
    CHECK_FALSE(out.skip);
    CHECK_FALSE(d.AppearDue(kGohma));
    out = d.Tick(GohmaAt(false, true), {}, 12'000'000);  // handed over in the middle
    CHECK((out.refuse_deaths & kGohmaIntroBit) == 0);
    out = d.Tick(GohmaAt(false), {}, 32'000'000);
    CHECK((out.refuse_deaths & kGohmaIntroBit) != 0);  // over: refused from this tick on
    CoopBossScenes::RefusedDeaths().store(out.refuse_deaths);
    CHECK(CoopBossScenes::RefuseAsk(kGohmaAppear));
    CHECK_FALSE(CoopBossScenes::RefuseAsk("InsideTheDekuTree_BossDie"));
    CoopBossScenes::RefusedDeaths().store(0);
    CHECK(Logged(d.Tick(GohmaAt(false), {Request{kGohmaAppear, false}}, 33'000'000), "one intro per fight"));
    CHECK_FALSE(Logged(d.Tick(GohmaAt(false), {Request{kGohmaAppear, false}}, 33'100'000), "one intro per fight"));

    SUBCASE("ours again (her owner left): her own ask is let through, so she is never stuck") {
        CHECK((d.Tick(GohmaAt(true), {}, 34'000'000).refuse_deaths & kGohmaIntroBit) == 0);
    }
    SUBCASE("a load after a wipe, the other still fighting: due again, and played whole") {
        Local load = GohmaAt(false);
        load.title = true;
        d.Tick(load, {}, 34'000'000);
        CHECK(d.AppearDue(kGohma));
        out = d.Tick(GohmaAt(false), {}, 35'000'000);
        REQUIRE(d.phase(kGohma) == Phase::fight);
        CHECK((out.refuse_deaths & kGohmaIntroBit) == 0);
        out = d.Tick(GohmaAt(false, true), Took(kGohmaAppear), 36'000'000);
        CHECK_FALSE(out.skip);
        CHECK(Logged(out, "our copy of the boss asked its own Appear"));
        CHECK_FALSE(d.AppearDue(kGohma));
    }
    SUBCASE("a walk out of the room: due again") {
        Local far = GohmaAt(false);
        far.position = kFar;
        d.Tick(far, {}, 34'000'000);
        CHECK(d.AppearDue(kGohma));
        CHECK((d.Tick(GohmaAt(false), {}, 35'000'000).refuse_deaths & kGohmaIntroBit) == 0);
    }
}

TEST_CASE("fix-gohma-host-no-drop-scene-0152: her Appear is owed to a player in her room who did not look up, once") {
    using What = Director::Owed::What;
    Director d;
    d.Tick(At(kFar, 1), {}, 1'000'000);
    d.NoteWait(kGohma, true);
    CHECK(d.AppearOwed(kGohma, false).what == What::none);  // not in her room
    d.Receive(proto::BossRoom{2, kDeku, kGohma, proto::BossState::intro_end});
    d.Tick(GohmaAt(false), {}, 2'000'000);
    CHECK(d.AppearOwed(kGohma, false).what == What::wait);  // not read in this visit yet: kept, not dropped
    d.NoteWait(kGohma, false);
    CHECK(d.AppearOwed(kGohma, false, true).what == What::none);  // a late arrival: she lost life, her fight is on
    d.NoteWait(kGohma, std::nullopt);                             // (her death's animation says nothing: still none)
    CHECK(d.AppearOwed(kGohma, false, true).what == What::none);
    // fix-gohma-no-drop-0152: unhurt, her owner's ask can only be her Appear, whatever our copy shows.
    CHECK(d.AppearOwed(kGohma, false).what == What::ask);
    d.NoteWait(kGohma, true);
    // t5-rc4-gohma-2128 A :19799: within the 1.5 s our copy plays the owner's 'C01-Enemy_DungeonBoss_Gohma-A-0'.
    d.NoteWait(kGohma, std::nullopt);
    const auto owed = d.AppearOwed(kGohma, false);
    CHECK(owed.what == What::ask);
    CHECK(owed.setting == kGohmaAppear);
    CHECK(d.AppearOwed(kGohma, true).what == What::wait);  // an event of ours runs
    for (std::uint8_t b = 1; b < 8; ++b) {
        d.NoteWait(b, true);
        CHECK(d.AppearOwed(b, false).what == What::none);
    }
    CHECK_FALSE(d.Tick(GohmaAt(false, true), Took(kGohmaAppear), 3'000'000).skip);
    CHECK(d.AppearOwed(kGohma, true).what == What::none);  // it plays
    d.Tick(GohmaAt(false, true), {}, 4'000'000);
    const Actions out = d.Tick(GohmaAt(false), {}, 24'000'000);
    CHECK(d.AppearOwed(kGohma, false).what == What::none);  // it played: never twice
    CHECK((out.refuse_deaths & kGohmaIntroBit) != 0);
    // The next try after dying (a load): owed again.
    Local load = GohmaAt(false);
    load.title = true;
    d.Tick(load, {}, 25'000'000);
    d.NoteWait(kGohma, std::nullopt);  // out of the room: the last try's reading is forgotten
    d.Tick(GohmaAt(false), {}, 26'000'000);
    CHECK(d.AppearOwed(kGohma, false).what == What::wait);
    d.NoteWait(kGohma, true);
    CHECK(d.AppearOwed(kGohma, false).what == What::ask);
}

TEST_CASE("fix-gohma-one-starter-0152: our skipped door cutscene uses up no Appear her owner asks meanwhile") {
    using What = Director::Owed::What;
    // gohma-548b-try3 B: 'Walk_Start' / 'Walk' in our cutscene and just after it, while the first player looks up.
    Director d;
    d.Receive(proto::BossRoom{1, kDeku, kGohma, proto::BossState::intro_end});
    d.Tick(GohmaAt(false), {}, 1'000'000);
    d.NoteWait(kGohma, true, false, 1'000'000);
    d.NoteWait(kGohma, false, true, 2'000'000);
    CHECK(d.AppearOwed(kGohma, true).what == What::wait);
    d.NoteWait(kGohma, false, false, 2'900'000);  // over, her body not put back yet as last read
    CHECK(d.AppearOwed(kGohma, false).what == What::ask);
    d.NoteWait(kGohma, false, false, 2'000'000 + Director::kOwnEventStaleUs);
    CHECK(d.AppearOwed(kGohma, false, true).what == What::none);  // she fights: she lost life
    CHECK(d.AppearOwed(kGohma, false).what == What::ask);         // fix-gohma-no-drop-0152: unhurt: still owed
}

TEST_CASE("fix-gohma-one-starter-0152: her door cutscene is not skipped at the starter's end") {
    for (const bool ours : {true, false}) {
        CAPTURE(ours);
        Local l = GohmaAt(ours, true);
        l.self = 2;
        Director d;
        d.Receive(Scene(1, kGohma, proto::BossSceneKind::intro_start, kInRoom));
        Local before = l;
        before.event = false;
        // fix-gohma-no-drop-0152, fix-gohma-second-in-0152: her drop flow is never asked by name, ours or a copy.
        CHECK_FALSE(d.Tick(before, {}, 1'000'000).play);
        d.Tick(l, {Request{"Dm_Deku_BossIn", true, true}}, 1'200'000);  // our own door's event (the room's ShutIn)
        d.Receive(Scene(1, kGohma, proto::BossSceneKind::intro_end, kInRoom));
        const Actions out = d.Tick(l, {}, 9'000'000);
        CHECK_FALSE(out.skip);
    }
}

TEST_CASE("fix-gohma-no-drop-0152: run2's order: a joiner's door cutscene is never her drop flow") {
    using What = Director::Owed::What;
    // gohma-1d8-run2: player 2 through the door first; player 1 owns her and is moved in 2 s later. Join played
    // Dm_Deku_BossIn there (A14057 taken, A14054 her own body in 'C01-...'): her drop, asked by nobody, told to no copy.
    Director d;  // player 1, her owner
    d.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_start, kInRoom));
    const Actions out = d.Tick(GohmaAt(true), {}, 1'000'000);
    CHECK_FALSE(out.play);
    CHECK(Logged(out, "not played here: in her own room our own door's event plays it, and her drop is her owner's ask (she is ours"));
    d.Tick(GohmaAt(true, true), {Request{"Dm_Deku_BossIn", true, true}}, 1'200'000);  // our own door's event
    d.NoteWait(kGohma, true);                                                         // 'Sleep'
    d.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_end, kInRoom));
    const Actions end = d.Tick(GohmaAt(true, true), {}, 5'000'000);
    CHECK_FALSE(end.skip);  // her owner's door event ends by itself
    d.Tick(GohmaAt(true), {}, 6'000'000);
    CHECK(d.AppearDue(kGohma));                                        // nothing used it up
    CHECK(d.AppearOwedOurs(kGohma, false, false).what == What::none);  // in her wait: her own AI finds and asks
    SUBCASE("ownership not read yet: not played either (no race with the walk)") {
        Director u;
        u.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_start, kInRoom));
        CHECK_FALSE(u.Tick(At(kInRoom, 1), {}, 1'000'000).play);
    }
    SUBCASE("nor on a body known to be another player's: our own door's event plays it (fix-gohma-second-in-0152)") {
        Director c;
        c.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_start, kInRoom));
        CHECK_FALSE(c.Tick(GohmaAt(false), {}, 1'000'000).play);
    }
    SUBCASE("a boss with no Appear row is played as before, ours too") {
        Director o;
        o.Receive(Scene(2, 1, proto::BossSceneKind::intro_start, kInRoom));
        CHECK_FALSE(Logged(o.Tick(GohmaAt(true), {}, 1'000'000), "not played here: in her own room"));
    }
}

TEST_CASE("fix-gohma-no-drop-0152: run5's order: handed over in the middle of a find, her new owner asks the drop") {
    using What = Director::Owed::What;
    // gohma-1d8-run5: player 2 owns her and started; player 1 (B) walked in 2 s later; both look up; row 303 gives her
    // to B (B15655) while A's own AI finds. B's AI leaves her wait for the fight with no ask (B15874 'CeilingMove').
    Director d;  // player 1
    d.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_start, kInRoom));
    d.Tick(GohmaAt(false, true), {Request{"Dm_Deku_BossIn", true, true}}, 1'000'000);  // our own door's event
    d.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_end, kInRoom));
    d.Tick(GohmaAt(false, true), {}, 3'000'000);
    d.Tick(GohmaAt(false), {}, 4'000'000);
    d.NoteWait(kGohma, true);  // 'Pre_Battle_Ceiling_Wait'
    CHECK(d.AppearOwedOurs(kGohma, false, false).what == What::none);  // a copy: her owner's to ask
    d.Tick(GohmaAt(true), {}, 5'000'000);                              // handed over
    CHECK(d.AppearOwedOurs(kGohma, false, false).what == What::none);  // still her wait (verb 65)
    d.NoteWait(kGohma, false);                                         // 'CeilingMove'
    const auto owed = d.AppearOwedOurs(kGohma, false, false);
    CHECK(owed.what == What::ask);
    CHECK(owed.setting == kGohmaAppear);
    CHECK(d.AppearOwedOurs(kGohma, true, false).what == What::wait);   // an event of ours runs: after it
    CHECK(d.AppearOwedOurs(kGohma, false, true).what == What::none);   // she lost life: her fight is on, no drop
    for (std::uint8_t b = 1; b < 8; ++b) {
        d.NoteWait(b, false);
        CHECK(d.AppearOwedOurs(b, false, false).what == What::none);   // no other boss asks an Appear of its own
    }
    SUBCASE("the old owner, a copy now showing her fight's move, follows the new owner's ask") {
        Director a;  // player 2
        Local two = GohmaAt(false);
        two.self = 2;
        a.Receive(proto::BossRoom{1, kDeku, kGohma, proto::BossState::intro_end});
        a.Tick(two, {}, 5'000'000);
        a.NoteWait(kGohma, false);
        CHECK(a.AppearOwed(kGohma, false).what == What::ask);
        CHECK(a.AppearOwedOurs(kGohma, false, false).what == What::none);  // not ours
    }
    SUBCASE("taken: once") {
        d.Tick(GohmaAt(true, true), Took(kGohmaAppear), 6'000'000);
        CHECK(d.AppearOwedOurs(kGohma, true, false).what == What::none);
        d.Tick(GohmaAt(true, true), {}, 7'000'000);
        d.Tick(GohmaAt(true), {}, 30'000'000);
        d.NoteWait(kGohma, false);  // 'Walk_Start'
        CHECK(d.AppearOwedOurs(kGohma, false, false).what == What::none);
    }
    SUBCASE("hosted or connected again in the middle of her fight, before anybody hurt her: no second drop") {
        d.Tick(GohmaAt(true, true), Took(kGohmaAppear), 6'000'000);
        d.Tick(GohmaAt(true), {}, 30'000'000);
        d.Reset();  // the session ended; a new one begins in her room
        CHECK(d.AppearOwedOurs(kGohma, false, false).what == What::none);
        d.Tick(GohmaAt(true), {}, 40'000'000);
        d.NoteWait(kGohma, false);  // 'CeilingMove'
        REQUIRE(d.AppearDue(kGohma));
        CHECK(d.AppearOwedOurs(kGohma, false, false).what == What::none);
        d.NoteWait(kGohma, true);  // (a next try, back in her wait: owed as ever)
        d.NoteWait(kGohma, false);
        CHECK(d.AppearOwedOurs(kGohma, false, false).what == What::ask);
    }
    SUBCASE("out of her room: nothing asked") {
        d.Tick(At(kFar, 1), {}, 6'000'000);
        d.NoteWait(kGohma, false);
        CHECK(d.AppearOwedOurs(kGohma, false, false).what == What::none);
    }
}

TEST_CASE("fix-gohma-second-in-0152: second through her door: our door event alone plays her intro and is not skipped") {
    // gohma-4313-run3, player 2 (B15108-16295): the flow asked by name waited behind the room's ShutIn; the skip at the
    // starter's end hit ShutIn (its flag never set, asked again) and the flow then ran a second time.
    for (const bool ours : {false, true}) {
        CAPTURE(ours);
        Director d;
        d.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_start, kInRoom));
        CHECK_FALSE(d.Tick(GohmaAt(ours), {}, 1'000'000).play);
        d.Tick(GohmaAt(ours, true), {Request{"Dm_Deku_BossIn", true, true}}, 2'000'000);  // our own door's event
        d.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_end, kInRoom));
        for (std::uint64_t t = 5'000'000; t <= 9'000'000; t += 500'000) {
            const Actions out = d.Tick(GohmaAt(ours, true), {}, t);
            CHECK_FALSE(out.skip);
            CHECK_FALSE(out.play);
        }
        CHECK(d.phase(kGohma) == Phase::fight);
        d.Tick(GohmaAt(ours), {}, 10'000'000);
        CHECK(d.AppearDue(kGohma));  // her drop is still to come
    }
    // Seen as asked by name all the same (not found by the search): still our door's event, not skipped (review).
    Director n;
    n.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_start, kInRoom));
    n.Tick(GohmaAt(false), {}, 1'000'000);
    n.Tick(GohmaAt(false, true), Took("Dm_Deku_BossIn"), 1'200'000);
    n.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_end, kInRoom));
    const Actions kept = n.Tick(GohmaAt(false, true), {}, 5'000'000);
    CHECK_FALSE(kept.skip);
    CHECK(Logged(kept, "but it is our own door's event, which ends by itself: not skipped"));
    // Another boss's intro is skipped as before, every 0.5 s until it is gone.
    Local in = FireAt(VolvRoom(), 2, true);
    in.boss_made = true;
    proto::BossScene end = Scene(1, kVolv, proto::BossSceneKind::intro_start, VolvRoom(), kFire);
    Director w;
    w.Receive(end);
    w.Tick(in, {}, 1'000'000);
    w.Tick(in, Took("Dm_FireTemple_BossIn"), 1'100'000);
    end.kind = proto::BossSceneKind::intro_end;
    w.Receive(end);
    CHECK(w.Tick(in, {}, 5'000'000).skip);
    CHECK_FALSE(w.Tick(in, {}, 5'200'000).skip);
    CHECK(w.Tick(in, {}, 5'600'000).skip);
    in.event = false;
    CHECK_FALSE(w.Tick(in, {}, 6'200'000).skip);
}

TEST_CASE("fix-gohma-second-in-0152: a player back in the middle of her fight, made her owner, asks no second drop") {
    using What = Director::Owed::What;
    Director d;
    d.Tick(GohmaAt(false), {}, 1'000'000);
    SUBCASE("her fight was on when we came in") {
        d.NoteWait(kGohma, true);                      // our fresh copy's own body, before the owner's state came
        d.NoteOwnerShows(kGohma, "");                  // (her owner's sample not here yet)
        d.NoteOwnerShows(kGohma, "Walk");
        d.NoteWait(kGohma, false);
        d.Tick(GohmaAt(true), {}, 2'000'000);          // the other pressed Try Again: ours now
        d.NoteOwnerShows(kGohma, "Walk");
        CHECK(d.AppearOwedOurs(kGohma, false, false).what == What::none);
    }
    SUBCASE("we saw her wait, and her owner's game played the drop") {
        d.NoteWait(kGohma, true);
        d.NoteOwnerShows(kGohma, "Pre_Battle_Ceiling_Wait");
        d.NoteOwnerShows(kGohma, "C01-Enemy_DungeonBoss_Gohma-A-0");
        d.NoteOwnerShows(kGohma, "Walk");
        d.NoteWait(kGohma, false);
        d.Tick(GohmaAt(true), {}, 2'000'000);
        CHECK(d.AppearOwedOurs(kGohma, false, false).what == What::none);
        d.NoteOwnerShows(kGohma, "Sleep");             // the next try: owed again
        d.NoteOwnerShows(kGohma, "CeilingMove");
        CHECK(d.AppearOwedOurs(kGohma, false, false).what == What::ask);
    }
    SUBCASE("the door's cutscene shows the same animations, then she waits: owed") {
        d.NoteWait(kGohma, true);
        d.NoteOwnerShows(kGohma, "C02-Enemy_DungeonBoss_Gohma-A-0");
        d.NoteOwnerShows(kGohma, "Pre_Battle_Ceiling_Wait");
        d.Tick(GohmaAt(true), {}, 2'000'000);
        d.NoteWait(kGohma, false);
        d.NoteOwnerShows(kGohma, "CeilingMove");
        CHECK(d.AppearOwedOurs(kGohma, false, false).what == What::ask);
    }
    SUBCASE("her owner left in the middle of the drop, which our game never took: still owed (review)") {
        d.NoteWait(kGohma, true);
        d.NoteOwnerShows(kGohma, "Pre_Battle_Ceiling_Wait");
        d.NoteOwnerShows(kGohma, "C01-Enemy_DungeonBoss_Gohma-A-0");
        d.Tick(GohmaAt(true), {}, 2'000'000);
        d.NoteWait(kGohma, false);
        d.NoteOwnerShows(kGohma, "CeilingMove");  // our own body now
        CHECK(d.AppearOwedOurs(kGohma, false, false).what == What::ask);
    }
    SUBCASE("out of her room it is forgotten (a retry)") {
        d.NoteOwnerShows(kGohma, "Walk");
        d.Tick(At(kFar, 1), {}, 2'000'000);
        d.NoteWait(kGohma, std::nullopt);
        d.Tick(GohmaAt(true), {}, 3'000'000);
        d.NoteWait(kGohma, true);
        d.NoteOwnerShows(kGohma, "Sleep");
        d.NoteWait(kGohma, false);
        d.NoteOwnerShows(kGohma, "CeilingMove");
        CHECK(d.AppearOwedOurs(kGohma, false, false).what == What::ask);
    }
}

TEST_CASE("fix-gohma-intro-twice-0152: a late joiner gets her Appear once, the other bosses ask none of their own") {
    Director d;
    d.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_start, kInRoom));
    d.Tick(At(kFar, 1), {}, 1'000'000);
    d.Receive(Scene(2, kGohma, proto::BossSceneKind::intro_end, kInRoom));
    d.Tick(At(kFar, 1), {}, 20'000'000);
    REQUIRE(d.phase(kGohma) == Phase::fight);
    CHECK((d.Tick(GohmaAt(false), {}, 30'000'000).refuse_deaths & kGohmaIntroBit) == 0);
    CHECK(d.AppearDue(kGohma));
    CHECK_FALSE(d.Tick(GohmaAt(false, true), Took(kGohmaAppear), 31'000'000).skip);
    CHECK_FALSE(d.Tick(GohmaAt(false, true), {}, 32'000'000).skip);
    CHECK((d.Tick(GohmaAt(false), {}, 52'000'000).refuse_deaths & kGohmaIntroBit) != 0);
    for (std::uint8_t b = 1; b < 8; ++b) {
        CAPTURE(b);
        CHECK_FALSE(d.AppearDue(b));
    }
}

TEST_CASE("fix-gohma-retry-freeze-0152: her Appear through our copy that only waits is ended, a playing one never") {
    // gohma-4313-dieretry1 B34588-46077: asked through our copy, taken; the copy stays in 'Pre_Battle_Ceiling_Find'
    // and our Link in the event for over 210 s.
    constexpr std::uint64_t t0 = 3'000'000;
    const auto begin = [&](Director& d, bool ours) {
        d.Receive(proto::BossRoom{1, kDeku, kGohma, proto::BossState::intro_end});
        d.Tick(GohmaAt(ours), {}, 1'000'000);
        d.NoteWait(kGohma, true);
        CHECK_FALSE(d.Tick(GohmaAt(ours, true), Took(kGohmaAppear), t0).skip);
    };
    {
        Director d;
        begin(d, false);
        bool skipped = false;
        for (std::uint64_t t = t0 + 100'000; t < t0 + Director::kAppearHangUs; t += 100'000) {
            d.NoteWait(kGohma, true);  // 'Pre_Battle_Ceiling_Find', every frame
            skipped = skipped || d.Tick(GohmaAt(false, true), {}, t).skip;
        }
        CHECK_FALSE(skipped);  // the find's own length and more: left alone
        d.NoteWait(kGohma, true);
        const Actions out = d.Tick(GohmaAt(false, true), {}, t0 + Director::kAppearHangUs + 200'000);
        CHECK(out.skip);
        CHECK(std::any_of(out.log.begin(), out.log.end(),
                          [](const std::string& l) { return l.find("skipping ours") != std::string::npos; }));
        CHECK(d.AppearOwed(kGohma, false).what == Director::Owed::What::none);  // taken: not asked again
    }
    {
        // A copy that plays the scene: an event's animation is no reading ('C01-...'), the count starts over.
        Director d;
        begin(d, false);
        bool skipped = false;
        for (std::uint64_t t = t0 + 100'000; t < t0 + 25'000'000; t += 100'000) {
            const bool find = t < t0 + 3'000'000 || (t > t0 + 9'000'000 && t < t0 + 9'500'000);
            d.NoteWait(kGohma, find ? std::optional<bool>(true) : std::nullopt);
            skipped = skipped || d.Tick(GohmaAt(false, true), {}, t).skip;
        }
        CHECK_FALSE(skipped);
    }
    {
        // Her owner's own Appear is never skipped, whatever she shows.
        Director d;
        begin(d, true);
        bool skipped = false;
        for (std::uint64_t t = t0 + 100'000; t < t0 + 25'000'000; t += 100'000) {
            d.NoteWait(kGohma, true);
            skipped = skipped || d.Tick(GohmaAt(true, true), {}, t).skip;
        }
        CHECK_FALSE(skipped);
    }
}

TEST_CASE("fix-gohma-retry-freeze-0152: the boss's death in its owner's game ends her Appear through our copy") {
    Director d;
    d.Receive(proto::BossRoom{2, kDeku, kGohma, proto::BossState::intro_end});
    d.Tick(GohmaAt(false), {}, 1'000'000);
    d.NoteWait(kGohma, true);
    CHECK_FALSE(d.Tick(GohmaAt(false, true), Took(kGohmaAppear), 3'000'000).skip);
    d.NoteWait(kGohma, std::nullopt);  // (it plays: no hang)
    CHECK_FALSE(d.Tick(GohmaAt(false, true), {}, 4'000'000).skip);
    d.Receive(Scene(2, kGohma, proto::BossSceneKind::outro_start, kInRoom));
    Local l = GohmaAt(false, true);
    l.boss_alive = true;
    const Actions out = d.Tick(l, {}, 5'000'000);
    CHECK(out.skip);
}

TEST_CASE("boss-story-leavers: the starter leaves before our intro began: ours still plays, then the fight") {
    // In the wait before the shared start, or between our ask and our game taking it.
    for (const bool in_wait : {true, false}) {
        CAPTURE(in_wait);
        proto::BossScene start = Scene(1, kVolv, proto::BossSceneKind::intro_start, VolvRoom(), kFire);
        start.start_in_ms = 250;
        Director b;
        Local in = FireAt(VolvRoom(), 2);
        in.boss_made = true;
        b.Tick(in, {}, 900'000);
        b.Receive(start);
        CHECK_FALSE(b.Tick(in, {}, 1'000'000).play);
        const proto::PlayerLeft left{1, proto::LeaveReason::left};
        std::optional<std::string> play;
        if (in_wait) b.Receive(left);
        for (std::uint64_t t = 1'050'000; t <= 1'300'000 && !play; t += 50'000) play = b.Tick(in, {}, t).play;
        CHECK(play == std::optional<std::string>("Dm_FireTemple_BossIn"));
        if (!in_wait) b.Receive(left);
        b.Tick(in, {}, 1'350'000);
        CHECK(b.phase(kVolv) == Phase::intro);
        in.event = true;
        CHECK_FALSE(b.Tick(in, Took("Dm_FireTemple_BossIn"), 1'400'000).skip);
        CHECK(b.phase(kVolv) == Phase::fight);
        CHECK_FALSE(b.Tick(in, {}, 2'000'000).skip);
        in.event = false;
        CHECK(b.Tick(in, {}, 9'000'000).send.empty());
        CHECK(b.phase(kVolv) == Phase::fight);
    }
}

TEST_CASE("boss-story-leavers: the starter left and our game never takes the intro: the fight, no long wait") {
    proto::BossScene start = Scene(1, kVolv, proto::BossSceneKind::intro_start, VolvRoom(), kFire);
    start.start_in_ms = 250;
    Director b;
    Local in = FireAt(VolvRoom(), 2);
    in.boss_made = true;
    b.Tick(in, {}, 900'000);
    b.Receive(start);
    b.Tick(in, {}, 1'000'000);
    b.Receive(proto::PlayerLeft{1, proto::LeaveReason::left});
    b.Tick(in, {}, 1'300'000);
    b.Tick(in, {}, 1'400'000 + Director::kJoinUs);
    CHECK(b.phase(kVolv) == Phase::fight);
}

TEST_CASE("boss-story-leavers: the only fighter leaves during the death: the next fight's intro plays here") {
    Director b;
    b.Receive(Scene(1, kGohma, proto::BossSceneKind::intro_start, kInRoom));
    b.Receive(Scene(1, kGohma, proto::BossSceneKind::outro_start, kInRoom));
    const Local away = At(kInRoom, 2, false, "KokiriForest");
    b.Tick(away, {}, 1'000'000);
    CHECK(b.phase(kGohma) == Phase::outro);

    SUBCASE("alone: over, and our own start is a new fight's") {
        b.Receive(proto::PlayerLeft{1, proto::LeaveReason::left});
        b.Tick(away, {}, 5'000'000);
        CHECK(b.phase(kGohma) == Phase::done);
        b.Tick(At(kInRoom, 2), {}, 60'000'000);
        const Actions out = b.Tick(At(kInRoom, 2, true), Took("Dm_Deku_BossIn"), 61'000'000);
        CHECK_FALSE(out.skip);
        REQUIRE(out.send.size() == 1);
        CHECK(out.send[0].kind == proto::BossSceneKind::intro_start);
    }
    SUBCASE("another player still in it: his end tells") {
        b.Receive(Scene(3, kGohma, proto::BossSceneKind::intro_start, kInRoom));
        b.Receive(proto::PlayerLeft{1, proto::LeaveReason::left});
        b.Tick(away, {}, 5'000'000);
        CHECK(b.phase(kGohma) == Phase::outro);
        b.Receive(Scene(3, kGohma, proto::BossSceneKind::outro_end, kInRoom));
        b.Tick(away, {}, 6'000'000);
        CHECK(b.phase(kGohma) == Phase::done);
    }
    SUBCASE("we are in it, our death still to be taken: kept") {
        Director c;
        c.Tick(At(kInRoom, 2), {}, 900'000);
        c.Receive(Scene(1, kGohma, proto::BossSceneKind::outro_start, kInRoom));
        CHECK(c.Tick(At(kInRoom, 2), {}, 1'000'000).play);
        c.Receive(proto::PlayerLeft{1, proto::LeaveReason::left});
        c.Tick(At(kInRoom, 2), {}, 1'100'000);
        CHECK(c.phase(kGohma) == Phase::outro);
    }
}

TEST_CASE("boss-story-leavers: two start the intro together and the leading one leaves: our held ask still plays") {
    Director b;
    Local in = FireAt(VolvRoom(), 2);
    in.boss_made = true;
    b.Tick(in, {}, 900'000);
    Actions out = b.Tick(in, {Request{"Dm_FireTemple_BossIn", false}}, 1'000'000);
    REQUIRE(out.send.size() == 1);
    REQUIRE(out.send[0].kind == proto::BossSceneKind::intro_start);
    REQUIRE(out.send[0].start_in_ms > 100);
    const std::uint64_t at = 1'000'000 + std::uint64_t{out.send[0].start_in_ms} * 1000;
    proto::BossScene theirs = Scene(1, kVolv, proto::BossSceneKind::intro_start, VolvRoom(), kFire);
    theirs.start_in_ms = 250;
    b.Receive(theirs);
    b.Tick(in, {}, 1'050'000);
    b.Receive(proto::PlayerLeft{1, proto::LeaveReason::left});
    b.Tick(in, {}, 1'090'000);
    CHECK(b.phase(kVolv) == Phase::intro);
    b.Tick(in, {}, at + 50'000);
    in.event = true;
    CHECK_FALSE(b.Tick(in, Took("Dm_FireTemple_BossIn"), at + 100'000).skip);
    CHECK_FALSE(b.Tick(in, {}, at + 1'000'000).skip);
    CHECK(b.phase(kVolv) == Phase::fight);
}

TEST_CASE("fix-copy-end-boss-made-0153: a boss off the walk in his fight: the second ask of his intro stays refused") {
    Director d;
    PhantomFightOn(d);
    Local away = PhantomAt(false, false);  // (made: a body on the walk)
    away.boss_alive = true;
    away.boss_away = true;
    CHECK(d.Tick(PhantomAt(false, true), {}, 20'900'000).refuse_deaths == kPhantomIntro);  // (on the walk since)
    CHECK(d.Tick(away, {}, 21'000'000).refuse_deaths == kPhantomIntro);
    CHECK(d.Tick(away, {}, 60'000'000).refuse_deaths == kPhantomIntro);
    away.boss_away = false;  // (our Link was out of the room: the only ask that makes him goes through)
    CHECK(d.Tick(away, {}, 61'000'000).refuse_deaths == 0);
    CHECK(d.Tick(away, {}, 63'000'000).refuse_deaths == 0);
}

TEST_CASE("fix-copy-end-boss-made-0153: an old body off the walk before the intro ended does not refuse the room's ask") {
    constexpr std::uint8_t kMorpha = 5;
    const auto* room = CoopBoss::RoomByIndex(kMorpha);
    const Vec at{room->centre_x, room->y_low + 1.0f, room->centre_z};
    const auto in_room = [&](bool event, bool made, bool away) {
        Local l = At(at, 2, event, std::string(room->scene));
        l.boss_ours = false;
        l.boss_alive = true;
        l.boss_made = made;
        l.boss_away = away;
        return l;
    };
    Director d;
    // The body of an earlier entry still sleeps on the walk as player 1 starts the intro: made, so the bare intro plays.
    d.Tick(in_room(false, true, false), {}, 900'000);
    d.Receive(Scene(1, kMorpha, proto::BossSceneKind::intro_start, at, std::string(room->scene)));
    CHECK(d.Tick(in_room(false, true, false), {}, 1'000'000).play == std::optional<std::string>("Dm_WaterTemple_BossIn"));
    d.Tick(in_room(true, true, false), Took("Dm_WaterTemple_BossIn"), 1'500'000);
    d.Tick(in_room(true, false, true), {}, 5'000'000);  // it goes off the walk, our Link in the room
    d.Receive(Scene(1, kMorpha, proto::BossSceneKind::intro_end, at, std::string(room->scene)));
    CHECK(d.Tick(in_room(false, false, true), {}, 20'000'000).refuse_deaths == 0);
    CHECK(d.Tick(in_room(false, false, true), {}, 20'100'000).refuse_deaths == 0);  // the only ask that makes her
    CHECK(d.Tick(in_room(false, false, true), {}, 40'000'000).refuse_deaths == 0);
}

TEST_CASE("fix-copy-end-boss-made-0153: away as his intro ends, then on the walk: the next ask is refused as a replay") {
    Director d;
    PhantomFightOn(d);
    Local away = PhantomAt(false, false);
    away.boss_alive = true;
    away.boss_away = true;
    CHECK(d.Tick(away, {}, 21'000'000).refuse_deaths == 0);
    CHECK(d.Tick(away, {}, 23'000'000).refuse_deaths == 0);
    CHECK(d.Tick(PhantomAt(false, true), {}, 23'100'000).refuse_deaths == kPhantomIntro);
    CHECK(d.Tick(away, {}, 24'000'000).refuse_deaths == kPhantomIntro);
    CHECK(d.Tick(away, {}, 60'000'000).refuse_deaths == kPhantomIntro);
}
