// SPDX-License-Identifier: GPL-3.0-or-later
// design-final-castle-escape-0152 phases 2 and 3: who follows the party from Ganondorf's castle into the escape, and
// from both onto the last field, and when.
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop_boss_beaten.h"
#include "coop/protocol/codec.hpp"
#include "coop_end_stage.h"
#include "coop_quest.h"
#include "coop_teleport.h"

using namespace CoopEndStage;

namespace {

constexpr std::uint64_t kS = 1'000'000;

// Downstairs in the castle, Ganondorf just proven dead by another player.
Local Downstairs() {
    Local l;
    l.scene = std::string(kCastle);
    l.free = true;
    l.ganondorf_dead = true;
    return l;
}

// Ticks four times a second in [from, to); how many asks, and when the first came (0: none).
struct Asked {
    int count = 0;
    std::uint64_t first = 0;
};
Asked Run(Follower& f, const Local& l, std::uint64_t from, std::uint64_t to) {
    Asked a;
    for (std::uint64_t t = from; t < to; t += kS / 4) {
        if (f.Tick(l, t).ask && a.count++ == 0) a.first = t;
    }
    return a;
}

// In the escape, another player already on the last field.
Local InEscape() {
    Local l;
    l.scene = std::string(kEscape);
    l.free = true;
    l.ganondorf_dead = true;
    l.party_on_field = true;
    return l;
}

} // namespace

TEST_CASE("end stage: only his castle, only once Ganondorf is dead and Ganon is not") {
    CHECK(Follow(kCastle, true, false, false) == Stage::escape);
    CHECK(Follow(kCastle, false, false, false) == Stage::none);
    CHECK(Follow(kCastle, true, true, false) == Stage::none);  // the end is over: a walk back in takes nobody anywhere
    for (const char* other : {"CrumblingGanonCastle", "FinalBattleField", "GanonCastle", "HyruleField_Adult",
                              "GanondorfStage", ""}) {
        CAPTURE(other);
        CHECK(Follow(other, true, false, false) == Stage::none);
    }
}

TEST_CASE("end stage: a player elsewhere in the castle is asked into the escape once") {
    Follower f;
    Local l = Downstairs();
    const auto step = f.Tick(l, kS);
    CHECK(step.ask);
    CHECK(step.log.find("following the party to CrumblingGanonCastle") != std::string::npos);
    l.asking = true;  // the map change holds and tries by itself
    CHECK(Run(f, l, kS + kS / 4, 60 * kS).count == 0);
    // It gave up (never taken): asked again.
    l.asking = false;
    CHECK(f.Tick(l, 60 * kS).ask);
    CHECK_FALSE(f.Tick(l, 61 * kS).ask);
}

TEST_CASE("end stage: walking into the castle later follows on arrival") {
    Follower f;
    Local l = Downstairs();
    l.scene = "GanonCastle";
    CHECK(Run(f, l, kS, 10 * kS).count == 0);
    l.scene.reset();
    CHECK_FALSE(f.Tick(l, 10 * kS).ask);
    l.scene = std::string(kCastle);
    CHECK(f.Tick(l, 11 * kS).ask);
}

TEST_CASE("end stage: solo and before the proof nothing happens") {
    Follower f;
    Local l = Downstairs();
    l.ganondorf_dead = false;
    for (std::uint64_t t = kS; t < 200 * kS; t += kS) {
        const auto step = f.Tick(l, t);
        CHECK_FALSE(step.ask);
        CHECK(step.log.empty());
    }
}

TEST_CASE("end stage: never in an event, a menu or while downed, and the long wait is said once") {
    Follower f;
    Local l = Downstairs();
    l.free = false;
    int said = 0;
    for (std::uint64_t t = kS; t < 200 * kS; t += kS) {
        const auto step = f.Tick(l, t);
        CHECK_FALSE(step.ask);
        said += step.log.empty() ? 0 : 1;
    }
    CHECK(said == 1);
    l.free = true;
    CHECK(f.Tick(l, 200 * kS).ask);
}

TEST_CASE("end stage: the final hitter's death scene is let play, at most its limit") {
    Follower f;
    Local l = Downstairs();
    l.hitter_watching = true;
    CHECK(Run(f, l, kS, 40 * kS).count == 0);
    l.hitter_watching = false;  // its end heard
    CHECK(f.Tick(l, 40 * kS).ask);
    // The hitter left the session in it: no end is ever heard.
    Follower g;
    l.hitter_watching = true;
    CHECK(Run(g, l, kS, 200 * kS).first == kS + Follower::kDeathSceneUs);
}

TEST_CASE("end stage: a game in the fight goes by its own death event") {
    Follower f;
    Local l = Downstairs();
    l.boss_here = true;
    l.death_may_run = true;  // asked, or playing
    CHECK(Run(f, l, kS, 100 * kS).count == 0);
    // The event ended, its own scene change is reserved: the few frames before the load ask nothing.
    l.death_may_run = false;
    l.death_ran = true;
    CHECK(Run(f, l, 100 * kS, 105 * kS).count == 0);
    l.scene.reset();
    CHECK_FALSE(f.Tick(l, 105 * kS).ask);
    l.scene = std::string(kEscape);
    CHECK(Run(f, l, 106 * kS, 300 * kS).count == 0);
}

TEST_CASE("end stage: our own Ganondorf that never dies here holds nobody for good") {
    Follower f;
    Local l = Downstairs();
    l.boss_here = true;  // made in our game, our Link far from him: no death of ours is asked
    CHECK(Run(f, l, kS, 100 * kS).first == kS + Follower::kOwnWayUs);
}

TEST_CASE("end stage: a death our game ran in an earlier visit is no way out of this one") {
    Follower f;
    Local l = Downstairs();
    l.death_ran = true;  // left the escape and walked back in
    CHECK(f.Tick(l, kS).ask);
    // A new fight clears it; its own death then counts.
    Follower g;
    l.ganondorf_dead = false;
    CHECK_FALSE(g.Tick(l, kS).ask);
    l.death_ran = false;
    CHECK_FALSE(g.Tick(l, 2 * kS).ask);
    l.death_ran = true;
    l.ganondorf_dead = true;
    CHECK(Run(g, l, 3 * kS, 20 * kS).count == 0);
}

TEST_CASE("end stage: the host loads a save with him alive: no more follow, a new kill starts over") {
    Follower f;
    Local l = Downstairs();
    CHECK(f.Tick(l, kS).ask);
    l.ganondorf_dead = false;
    CHECK(Run(f, l, 2 * kS, 60 * kS).count == 0);
    l.ganondorf_dead = true;
    CHECK(f.Tick(l, 60 * kS).ask);
}

TEST_CASE("end stage: the scene change is the one Ganondorf's death setting reserves") {
    // Defeat_Ganon:InsideGanonCastle_Dungeon_BossDie_1's EventReserveBancChange (start_points.py FLOW_ARRIVALS).
    CHECK(CoopTeleport::ArrivalEvent(kEscape, kEscapeStart) == "CrumblingGanonCastle_Arrive");
    CHECK(CoopTeleport::ArrivalHasStarter(kEscape, kEscapeStart));  // its entrance actor has the start's name
    CHECK(CoopTeleport::IsKnownScene(kEscape));
    CHECK(CoopBossBeaten::DeathScene(kGanondorf) == kCastle);
}

TEST_CASE("end stage: a party member on the last field: the escape and the castle past Ganondorf lead there") {
    CHECK(Follow(kEscape, true, false, true) == Stage::field);
    CHECK(Follow(kEscape, false, false, true) == Stage::field);  // no record (a save made in the escape): he is dead
    CHECK(Follow(kCastle, true, false, true) == Stage::field);
    CHECK(Follow(kCastle, false, false, true) == Stage::none);   // our Ganondorf still stands
    CHECK(Follow(kEscape, true, true, true) == Stage::none);     // Ganon dead: the end is over
    for (const char* other : {"FinalBattleField", "GanonCastle", "HyruleField_Adult", "GanonStage", ""}) {
        CAPTURE(other);
        CHECK(Follow(other, true, false, true) == Stage::none);
    }
}

TEST_CASE("end stage: the player still in the escape is asked onto the last field once") {
    Follower f;
    Local l = InEscape();
    l.party_on_field = false;
    CHECK(Run(f, l, kS, 60 * kS).count == 0);  // their own run, as long as nobody is there
    l.party_on_field = true;
    CHECK_FALSE(f.Tick(l, 60 * kS).ask);
    l.free = false;  // an event of ours: the settling starts over
    CHECK_FALSE(f.Tick(l, 61 * kS).ask);
    l.free = true;
    CHECK_FALSE(f.Tick(l, 62 * kS).ask);
    const auto step = f.Tick(l, 62 * kS + Follower::kSettleUs);
    CHECK(step.ask);
    CHECK(step.scene == kField);
    CHECK(step.start == kFieldStart);
    CHECK_FALSE(step.give_set);  // the arrival event sets the quest's step
    CHECK(step.log.find("following the party to FinalBattleField") != std::string::npos);
    l.asking = true;
    CHECK(Run(f, l, 65 * kS, 200 * kS).count == 0);
}

TEST_CASE("end stage: from the castle straight onto the last field, with his beaten set") {
    Follower f;
    Local l = Downstairs();
    CHECK(f.Tick(l, kS).scene == kEscape);
    Follower g;
    l.party_on_field = true;
    l.hitter_watching = true;  // whoever it was is past it
    CHECK_FALSE(g.Tick(l, kS).ask);
    const auto step = g.Tick(l, kS + Follower::kSettleUs);
    CHECK(step.ask);
    CHECK(step.scene == kField);
    CHECK(step.give_set);
}

TEST_CASE("end stage: our own last gate comes first: no ask, and one still held is dropped") {
    Follower f;
    Local l = InEscape();
    l.free = false;  // our own EscapeComplete plays
    CHECK(Run(f, l, kS, 40 * kS).count == 0);
    l.free = true;  // it is over, its scene change comes a moment later
    CHECK(Run(f, l, 40 * kS, 41 * kS).count == 0);
    l.scene.reset();
    auto step = f.Tick(l, 41 * kS);
    CHECK_FALSE(step.ask);
    CHECK(step.drop.empty());  // nothing was asked

    Follower g;
    l = InEscape();
    CHECK(Run(g, l, kS, 4 * kS).count == 1);
    l.scene = std::string(kField);  // there by our own gate (the load was not seen)
    step = g.Tick(l, 5 * kS);
    CHECK(step.drop == kField);
    CHECK_FALSE(step.ask);
    CHECK(g.Tick(l, 6 * kS).drop.empty());  // said once
}

TEST_CASE("end stage: the player on the last field leaves before we go: our run goes on") {
    Follower f;
    Local l = InEscape();
    CHECK(Run(f, l, kS, 4 * kS).count == 1);
    l.asking = true;
    l.party_on_field = false;
    CHECK(f.Tick(l, 4 * kS).drop == kField);
    l.asking = false;
    CHECK(Run(f, l, 5 * kS, 60 * kS).count == 0);
}

TEST_CASE("end stage: a game over in the escape comes back to it and follows again") {
    Follower f;
    Local l = InEscape();
    CHECK(Run(f, l, kS, 4 * kS).count == 1);
    l.scene.reset();
    CHECK(f.Tick(l, 5 * kS).drop == kField);
    l.scene = std::string(kEscape);
    CHECK(Run(f, l, 6 * kS, 9 * kS).count == 1);
}

TEST_CASE("end stage: the last field is entered by the last gate's start point and arrival event") {
    CHECK(CoopTeleport::ArrivalEvent(kField, kFieldStart) == "InsideGanonCaslte_Dungeon_Escape");
    CHECK(CoopTeleport::ArrivalHasStarter(kField, kFieldStart));
    CHECK(CoopTeleport::IsKnownScene(kField));
    CHECK(CoopBossBeaten::DeathScene(kGanon) == kField);
}

// fix-final-follow-escape-complete-0152: the last gate's own result for a game that came by the party's gate.
namespace {

std::uint32_t Name(std::string_view s) {
    return coop::protocol::flag_hash(s);
}

// Guest memory, byte by byte: unwritten bytes cannot be read.
class GateMemory : public CoopPuppet::Guest {
public:
    std::map<std::uint64_t, std::uint8_t> bytes;
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes.find(address + i);
            if (it == bytes.end()) return false;
            o[i] = it->second;
        }
        return true;
    }
    bool Write(std::uint64_t, const void*, std::size_t) override { return false; }
    template <typename T>
    void Put(std::uint64_t address, T v) {
        const auto bits = static_cast<std::uint64_t>(v);
        for (std::size_t i = 0; i < sizeof v; ++i) {
            bytes[address + i] = static_cast<std::uint8_t>(bits >> (8 * i));
        }
    }
};

constexpr std::uint64_t kMain = 0x80020000;
constexpr std::uint64_t kMgr = 0x90000000;
constexpr std::uint64_t kEntry = 0x91000000;

// The game's ChallengeMgr with the escape's quest as its only entry, at `at`; the setStep call our want gets.
std::optional<CoopPuppet::Call> AskedAt(const char* at) {
    GateMemory m;
    m.Put<std::uint64_t>(kMain + CoopQuest::kChallengeMgr, kMgr);
    for (std::uint64_t a = 0; a < 3; ++a) {
        m.Put<std::int32_t>(kMgr + 0x40 + 0x10 * a, a == 0 ? 1 : 0);
        m.Put<std::uint64_t>(kMgr + 0x48 + 0x10 * a, a == 0 ? kEntry : 0);
    }
    m.Put<std::uint32_t>(kEntry + 0x08, Name("EscapeFromCrumblingGanonCastle"));
    m.Put<std::uint32_t>(kEntry + 0x10, Name(at));
    m.Put<std::uint16_t>(kEntry + 0x16, 0);
    m.Put<std::uint32_t>(kEntry + 0xa4, 0);
    CoopQuest::StepWant w{kEscapeChallenge, kEscapeDone, {}, std::string(kEscapeQuestName)};
    w.steps.assign(kEscapeRun.begin(), kEscapeRun.end());
    CoopQuest::Challenges c;
    std::vector<CoopQuest::StepWant> wants;
    wants.push_back(std::move(w));
    c.Want(std::move(wants));
    return c.Step(m, false, 0, kMain);
}

} // namespace

TEST_CASE("end stage: the escape's quest is the game's names, and its run leaves Ready out") {
    CHECK(kEscapeQuest == Name("Step_EscapeFromCrumblingGanonCastle"));
    CHECK(kEscapeChallenge == Name(kEscapeQuestName));
    CHECK(kEscapeDone == Name("Complete"));
    // The Enum's values in its order (GameDataList): NotReady, Ready, Reset, Step01..Step13, Complete.
    REQUIRE(kEscapeRun.size() == 16);
    CHECK(kEscapeRun[0] == Name("NotReady"));
    CHECK(kEscapeRun[1] == Name("Reset"));
    for (int i = 1; i <= 13; ++i) {
        char step[16];
        std::snprintf(step, sizeof step, "Step%02d", i);
        CAPTURE(step);
        CHECK(kEscapeRun[static_cast<std::size_t>(i) + 1] == Name(step));
        CHECK(EscapeRunning(Name(step)));
    }
    CHECK(kEscapeRun.back() == kEscapeDone);
    CHECK(std::find(kEscapeRun.begin(), kEscapeRun.end(), Name("Ready")) == kEscapeRun.end());
    CHECK(EscapeRunning(Name("Reset")));
    CHECK_FALSE(EscapeRunning(Name("NotReady")));
    CHECK_FALSE(EscapeRunning(Name("Ready")));     // straight from the castle: as before
    CHECK_FALSE(EscapeRunning(Name("Complete")));  // our own gate
    CHECK_FALSE(EscapeRunning(std::nullopt));
    CHECK_FALSE(EscapeRunning(0x12345678u));
}

TEST_CASE("end stage: a follower from the escape gets its gate's Complete through the game's setStep") {
    for (const char* at : {"Reset", "Step01", "Step05", "Step13"}) {
        CAPTURE(at);
        const auto call = AskedAt(at);
        REQUIRE(call.has_value());
        CHECK(call->function == kMain + CoopQuest::kSetStep);
        CHECK(call->x[0] == kMgr);
        CHECK(call->x[1] == Name("EscapeFromCrumblingGanonCastle"));
        CHECK(call->x[2] == Name("Complete"));
        CHECK(call->x[3] == 0);
        CHECK(call->x[4] == 0);
        CHECK(call->x[5] == 0);  // no force, as the game's own calls
    }
}

TEST_CASE("end stage: a game at Ready, NotReady or Complete on the last field is asked nothing") {
    CHECK_FALSE(AskedAt("Ready").has_value());     // straight from the castle
    CHECK_FALSE(AskedAt("NotReady").has_value());
    CHECK_FALSE(AskedAt("Complete").has_value());  // the first player through the gate, a save from the field
    CHECK_FALSE(AskedAt("SomethingNew").has_value());
}

TEST_CASE("end stage: the gate's result is owed only while the last field was just seen") {
    GateLeft g;
    CHECK_FALSE(g.Owed(kS));
    g.See(true, 10 * kS);
    CHECK(g.Owed(10 * kS));
    CHECK(g.Owed(11 * kS));
    CHECK_FALSE(g.Owed(10 * kS + GateLeft::kFreshUs));  // the frame part that sees the scene stopped
    g.See(true, 20 * kS);
    g.See(false, 21 * kS);  // another scene, a load, solo, a race
    CHECK_FALSE(g.Owed(21 * kS));
    g.See(true, 0);
    CHECK(g.Owed(1));
}
