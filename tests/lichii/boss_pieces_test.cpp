// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <array>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "coop_boss_pieces.h"
#include "coop_difficulty.h"
#include "coop_ganon_endure.h"
#include "coop_ganon_raid.h"
#include "coop_ganon_sword.h"
#include "coop_enhance.h"

using namespace CoopBossPieces;

namespace {
namespace ai = CoopPivot::ai;

// An actor at 0x1000 whose AI (its BSA) runs one graph with a board of floats, laid out as the game's.
struct Game {
    std::map<std::uint64_t, std::uint8_t> bytes;
    template <typename T>
    void Put(std::uint64_t at, T v) {
        std::uint8_t b[sizeof(T)];
        std::memcpy(b, &v, sizeof v);
        for (std::size_t i = 0; i < sizeof v; ++i) bytes[at + i] = b[i];
    }
    void Zero(std::uint64_t at, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) bytes[at + i] = 0;
    }
    void Text(std::uint64_t at, const std::string& s) {
        for (std::size_t i = 0; i <= s.size(); ++i) bytes[at + i] = static_cast<std::uint8_t>(s.c_str()[i]);
    }
    float F(std::uint64_t at) const {
        float v = 0;
        read(at, &v, 4);
        return v;
    }
    Read read = [this](std::uint64_t at, void* out, std::size_t n) {
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = bytes.find(at + i);
            if (it == bytes.end()) return false;
            static_cast<std::uint8_t*>(out)[i] = it->second;
        }
        return true;
    };
    Write write = [this](std::uint64_t at, float v) {
        Put(at, v);
        return true;
    };

    static constexpr std::uint64_t kActor = 0x1000, kBoard = 0x10800, kValues = 0x10a00, kBinds = 0x10b00;
    explicit Game(const std::vector<std::pair<std::string, float>>& floats) {
        Zero(0x1000, 0x7000);
        Put<std::uint64_t>(kActor + ai::kActorComponents, 0x2000);
        Put<std::uint64_t>(0x2000 + ai::kComponentAi, 0x3000);
        Put<std::uint64_t>(0x3000 + ai::kAiRunners, 0x3400);
        Put<std::uint32_t>(0x3400, 1);
        Put<std::uint64_t>(0x3400 + ai::kRunnersEntries, 0x3500);
        Put<std::uint64_t>(0x3500, 0x3600);
        Put<std::uint64_t>(0x3600 + ai::kEntryRunner, 0x3700);
        Put<std::uint64_t>(0x3700 + ai::kRunnerState, 0x3800);
        Put<std::uint64_t>(0x3800, 0x3900);
        Put<std::int32_t>(0x3900 + ai::kStateCount, 1);
        Put<std::uint64_t>(0x3900 + ai::kStateNodes, 0x3a00);
        Put<std::uint64_t>(0x3a00, 0x4000);
        Put<std::uint64_t>(0x4000 + ai::kNodeGraph, 0x10000);
        const std::uint64_t graph = 0x10000, file = 0x10100, raw = 0x10200, names = 0x10600;
        Zero(graph, 0x1000);
        Put<std::uint64_t>(graph + ai::kGraphFile, file);
        Put<std::uint64_t>(graph + ai::kGraphBoard, kBoard);
        Put<std::uint32_t>(graph + ai::kGraphNodeCount, 1);
        Put<std::uint64_t>(graph + ai::kGraphNodes, 0x10c00);
        Put<std::uint64_t>(0x10c00, 0x4000);
        Put<std::uint64_t>(file + ai::kFileBytes, raw);
        Put<std::uint64_t>(file + ai::kFileNames, names);
        Put<std::int32_t>(raw + ai::kBytesStrings, 0x100);
        Text(raw + 0x100, "Test.root");
        Put<std::uint64_t>(kBoard + ai::kBoardFile, file);
        Put<std::uint16_t>(names + board::kNamesF32, static_cast<std::uint16_t>(floats.size()));
        Put<std::uint32_t>(kBoard + board::kCount, static_cast<std::uint32_t>(floats.size()));
        Put<std::uint64_t>(kBoard + board::kValues, kValues);
        for (std::size_t i = 0; i < floats.size(); ++i) {
            const auto off = static_cast<std::uint32_t>(0x40 * (i + 1));
            Text(raw + 0x100 + off, floats[i].first);
            Put<std::uint32_t>(names + ai::kNamesEntries + 8 * i, off | 0x40000000u);
            Put<float>(kValues + 4 * i, floats[i].second);
        }
    }
};
const std::vector<std::pair<std::string, float>> kFloats{{"GachaInputFrameX", 7.0f},
                                                         {"GachaInputFrame", 330.0f},
                                                         {"Second", 3.0f},
                                                         {"Third", 10.0f},
                                                         {"Fourth", 14.0f}};
std::size_t Hold(Tuner& t, Game& g, std::uint64_t actor, std::uint64_t now) {
    return t.Set(actor, kHoldKeys.data(), kHoldKeys.size(), kHoldFrames, now, g.read, g.write);
}
}  // namespace

TEST_CASE("boss pieces: a value the game wrote since is the game's, and a new actor there gets its own") {
    Game g(kFloats);
    Tuner t;
    REQUIRE(Hold(t, g, Game::kActor, 1000) == 1);
    CHECK(g.F(Game::kValues) == 7.0f);  // a longer name that starts alike is not its key
    g.Put<float>(Game::kValues + 4, 300.0f);  // made again at the same address: its own value once more
    CHECK(Hold(t, g, Game::kActor, 1001) == 1);
    CHECK(g.F(Game::kValues + 4) == 480.0f);
    g.Put<float>(Game::kValues + 4, 99.0f);
    CHECK(t.Restore(Game::kActor, g.read, g.write) == 0);
    CHECK(g.F(Game::kValues + 4) == 99.0f);
}

TEST_CASE("boss pieces: a float bound to another board, or shared, is not written here") {
    Game g(kFloats);
    for (std::uint64_t i = 0; i < 5; ++i) {
        g.Zero(Game::kBinds + 16 * i, 16);
        g.Put<std::int8_t>(Game::kBinds + 16 * i, -1);
        g.Put<std::int16_t>(Game::kBinds + 16 * i + 2, static_cast<std::int16_t>(i == 3 ? 0 : -1));
    }
    g.Put<std::uint32_t>(Game::kBoard + board::kBindCount, 5);
    g.Put<std::uint64_t>(Game::kBoard + board::kBinds, Game::kBinds);
    CHECK_FALSE(FloatAt(g.read, Game::kBoard, "Third"));
    CHECK(FloatAt(g.read, Game::kBoard, "Fourth") == Game::kValues + 16);
    CHECK_FALSE(FloatAt(g.read, Game::kBoard, "Four"));
    g.Put<std::uint64_t>(Game::kBoard + ai::kBoardShared, 0x5000);
    CHECK_FALSE(FloatAt(g.read, Game::kBoard, "Fourth"));
    CHECK_FALSE(FloatAt(g.read, 0, "Fourth"));
}

TEST_CASE("boss pieces: a Like Like holds 8 seconds while a friend is near, its own time otherwise") {
    Game g({{"GachaInputFrame", 330.0f}});
    Tuner t;
    const auto set = [&](std::uint64_t now) {
        return t.Set(Game::kActor, kHoldKeys.data(), kHoldKeys.size(), kHoldFrames, now, g.read, g.write);
    };
    CHECK(set(1000) == 1);
    CHECK(g.F(Game::kValues) == 480.0f);
    CHECK(set(5000) == 0);
    CHECK(t.Restore(Game::kActor, g.read, g.write) == 1);  // the friend left, or went down
    CHECK(g.F(Game::kValues) == 330.0f);
    CHECK(set(6000) == 1);  // and is back
    CHECK(g.F(Game::kValues) == 480.0f);
}

TEST_CASE("boss pieces: the Like Like's hold alone is put back when the session ends") {
    Game g({{"GachaInputFrame", 330.0f}});
    Tuner t;
    CHECK_FALSE(t.Any());  // nothing written: nothing to put back
    REQUIRE(Hold(t, g, Game::kActor, 1000) == 1);
    CHECK(t.Any());
    CHECK(t.RestoreAll(g.read, g.write) == 1);
    CHECK(g.F(Game::kValues) == 330.0f);
    CHECK_FALSE(t.Any());
}

TEST_CASE("boss pieces: Ganon's fight is asked open, told its first lost life, and over when he is gone") {
    std::vector<std::string> calls;
    bool on = false;
    const FightCalls fight{[&](std::uint64_t id) { calls.push_back("on " + std::to_string(id)); return on; },
                           [&](std::uint64_t id) { calls.push_back("hurt " + std::to_string(id)); },
                           [&](std::uint64_t id) { calls.push_back("over " + std::to_string(id)); }};
    OpenFights f;
    CHECK_FALSE(f.Step(7, false, fight));  // alone so far: nothing fixes it
    f.Keep({7}, fight);
    on = true;                             // the second game is in before the first damage
    CHECK(f.Step(7, false, fight));
    CHECK(f.Step(7, true, fight));
    CHECK(calls == std::vector<std::string>{"on 7", "on 7", "on 7", "hurt 7"});
    calls.clear();
    f.Keep({}, fight);                     // dead or gone
    f.Keep({}, fight);
    CHECK(calls == std::vector<std::string>{"over 7"});
}

TEST_CASE("boss pieces: after a load Ganon's hurt fight is over and asked anew") {
    CoopEnhance::Fights fights;
    const auto key = [](std::uint64_t id) { return CoopEnhance::Key{CoopEnhance::Kind::enemy, id}; };
    const FightCalls calls{[&](std::uint64_t id) { return fights.Ask(key(id), 16, true).on; },
                           [&](std::uint64_t id) { fights.Hurt(key(id)); },
                           [&](std::uint64_t id) { fights.End(key(id)); }};
    OpenFights f;
    f.Step(7, true, calls);  // hurt: fixed
    fights.TakeOut();
    fights.Scene(std::nullopt);  // one frame without a scene is no load: the fight goes on
    f.Step(7, true, calls);
    CHECK(fights.TakeOut().empty());
    for (int i = 0; i < CoopEnhance::Fights::kNoSceneFrames; ++i) fights.Scene(std::nullopt);  // the load
    f.Step(7, false, calls);
    const auto out = fights.TakeOut();
    REQUIRE(out.size() == 2);
    CHECK(out[0].state == coop::protocol::EnhanceState::over);
    CHECK(out[1].state == coop::protocol::EnhanceState::start);
}

TEST_CASE("boss pieces: Ganon's attack speed goes by the players in his fight, and never over its cap") {
    CHECK(GanonStepFor(0).speed_pct == 100);
    CHECK(GanonStepFor(1).speed_pct == 100);
    CHECK(GanonStepFor(2).speed_pct == 120);
    CHECK(GanonStepFor(3).speed_pct == 125);
    CHECK(GanonStepFor(4).speed_pct == 130);
    CHECK(GanonStepFor(16).speed_pct == 130);
    for (const GanonStep& step : kGanonSteps) CHECK(step.speed_pct <= kGanonMostSpeed);
}

TEST_CASE("boss pieces: in his last stage Ganon's attacks play 10 points faster, at most 140, alone never") {
    CHECK(GanonSpeedPct(1, true) == 100);
    CHECK(GanonSpeedPct(2, false) == 120);
    CHECK(GanonSpeedPct(2, true) == 130);
    CHECK(GanonSpeedPct(3, true) == 135);
    CHECK(GanonSpeedPct(4, true) == 140);
    CHECK(GanonSpeedPct(16, true) == 140);
}

TEST_CASE("boss pieces: only Ganon's attacks play faster, once") {
    for (const char* attack : {"RightHandWeaponAttack", "LeftAreaAttack", "RushAttack", "JumpAttack_End",
                               "DoubleChargeWeaponAttack_St_afterDemo"}) {
        CHECK(GanonRate(attack, 1.0f, 120) == 1.2f);
    }
    CHECK(GanonRate("RushAttack", 1.0f, 200) == 1.4f);  // the cap holds here too
    CHECK_FALSE(GanonRate("RushAttack", 1.2f, 120));    // the owner's rate on a copy: not raised again
    CHECK_FALSE(GanonRate("RushAttack", 1.0f, 100));
    // stuns, falls, downs, walking, the middle scene, and the jump's flight (it would land short)
    for (const char* other : {"Down_Start", "SmallDamage", "LightArrowDamage_Start", "Walk_Start", "Run_Start", "Turn",
                              "Provoke", "Die", "DoubleChargeWeaponAttack_Demo_St", "JumpAttack_Start",
                              "JumpAttack_Loop", ""}) {
        CHECK_FALSE(GanonRate(other, 1.0f, 130));
    }
}

TEST_CASE("boss pieces: the bodies that play faster are the last walk's, the others are the game's own") {
    FastGanons fast;
    CHECK_FALSE(fast.Any());
    CHECK(fast.Of(0) == 0);
    CHECK(fast.Set({{0x7f0012345678, 120}, {0x7f00aaaa0000, 120}}));
    CHECK(fast.Any());
    CHECK(fast.Of(0x7f0012345678) == 120);
    CHECK(fast.Of(0x7f00aaaa0000) == 120);
    CHECK(fast.Of(0x7f0012345679) == 0);
    CHECK_FALSE(fast.Set({{0x7f0012345678, 120}, {0x7f00aaaa0000, 120}}));  // the same: nothing to say
    CHECK(fast.Set({{0x7f0012345678, 130}}));
    CHECK(fast.Of(0x7f0012345678) == 130);
    CHECK(fast.Of(0x7f00aaaa0000) == 0);
    CHECK(fast.Set({}));  // dead, gone, option off, no session
    CHECK_FALSE(fast.Any());
    CHECK(fast.Of(0x7f0012345678) == 0);
}

TEST_CASE("boss pieces: Ganon's damage goes by the players in his fight, and by the first row without scaling") {
    CHECK(GanonDamagePct(1, true) == 100);
    CHECK(GanonDamagePct(2, true) == 125);
    CHECK(GanonDamagePct(3, true) == 140);
    CHECK(GanonDamagePct(4, true) == 150);
    CHECK(GanonDamagePct(16, true) == 150);
    CHECK(GanonDamagePct(0, false) == 100);
    CHECK(GanonDamagePct(1, false) == 100);
    CHECK(GanonDamagePct(4, false) == 125);
    CHECK(IsGanonShot("DungeonBossGanon_Bullet_ShockWave"));
    CHECK(IsGanonShot("Ganon_Bullet_ShockSquirt_Weak"));
    CHECK_FALSE(IsGanonShot("Ganondorf_Bullet_LightBall"));
    CHECK_FALSE(IsGanonShot("CoopFx_FireRing"));  // the boss rings: their own quarters
    CHECK_FALSE(IsGanonShot("Enemy_DungeonBoss_Ganon"));
}

TEST_CASE("ganon pieces: his life counts for more hits with every player up to 16, alone as the game") {
    namespace R = CoopGanonRaid;
    CHECK(R::For(0).life_pct == 100);
    CHECK(R::For(1).life_pct == 100);
    CHECK(R::For(R::Counted(1, false)).life_pct == 100);
    CHECK(R::For(R::Counted(16, false)).life_pct == 166);
    CHECK(R::ThePlayers().load() == 0);
    constexpr std::array<std::uint16_t, 15> extra{166, 164, 158, 161, 163, 165, 166, 170,
                                                  173, 175, 178, 179, 181, 187, 200};
    constexpr std::array<std::uint16_t, 15> in_all{265, 360, 426,  515,  603,  693,  780, 884,
                                                   986, 1085, 1192, 1288, 1393, 1496, 1600};  // Normal
    // His last stage: the numbers agreed for 2, 3, 4, 8 and 16 players, the others between them; three downs of 6.
    for (const auto& [players, late] : {std::pair{2u, 400}, std::pair{3u, 540}, std::pair{4u, 640}, std::pair{8u, 1040},
                                        std::pair{16u, 1600}}) {
        CAPTURE(players);
        const auto v = coop::protocol::difficulty_in_force(coop::protocol::DifficultyChoice{}, players);
        CoopDifficulty::Kinds kinds;
        REQUIRE(kinds.Mark(0x1000, CoopDifficulty::Kind::boss_life, 0, R::LifePct(players, true)));
        CHECK(std::abs(static_cast<int>(kinds.PctFor(0x1000, v)) - late) <= 2);
        CHECK(R::LifePct(players, false) == R::For(players).life_pct);
    }
    CHECK(R::LifePct(1, true) == 100);
    CHECK(R::kLateDowns * R::kLateShare == 18);
    for (unsigned players = 2; players <= 16; ++players) {
        CAPTURE(players);
        const std::uint16_t pct = R::For(R::Counted(players, true)).life_pct;
        CHECK(pct == extra[players - 2]);
        // His 36 life in full shares: 4 downs, then 5, then 6.
        const int share = R::For(players).open_life;
        CHECK((36 + share - 1) / share == (players < 5 ? 4 : players < 9 ? 5 : 6));
        const auto v = coop::protocol::difficulty_in_force(coop::protocol::DifficultyChoice{}, players);
        CoopDifficulty::Kinds kinds;
        REQUIRE(kinds.Mark(0x1000, CoopDifficulty::Kind::boss_life, 0, pct));
        REQUIRE(kinds.Mark(0x2000, CoopDifficulty::Kind::boss_life));
        CHECK(kinds.PctFor(0x1000, v) == in_all[players - 2]);
        CHECK(kinds.PctFor(0x2000, v) == v.boss_hp_pct);  // the other bosses as before
        // No hit is lost: hits of 1 to 8 add up to his life times the percent, however small each one's share is.
        for (const int hit : {1, 2, 4, 8}) {
            CAPTURE(hit);
            REQUIRE(kinds.Mark(0x3000, CoopDifficulty::Kind::boss_life, 0, pct));
            int n = 0, life = 36;
            for (; life > 0 && n < 100'000; ++n) {
                life -= kinds.Step(0x3000, hit, v, static_cast<std::uint64_t>(n + 1), [] { return std::uint64_t{0}; });
            }
            const double want = 36.0 * in_all[players - 2] / 100.0 / hit;
            CHECK(n >= want - 1.0);
            CHECK(n <= want + 1.0);
            kinds.Forget(0x3000);
        }
    }
    CHECK(CoopDifficulty::WithLifeExtra(coop::protocol::kMaxBossHpPct, 400) == CoopDifficulty::kMostBossLifePct);
    CHECK(CoopDifficulty::WithLifeExtra(65535, 400) == CoopDifficulty::kMostBossLifePct);
}

namespace {
// Ganon's brain: the time he endures is bound to a number in his parameters, and the board's own (0) is not read.
struct Endure : Game {
    static constexpr std::uint64_t kMain = 0x80000000, kParam = 0x20000;
    static constexpr std::uint64_t kTime = kParam + CoopGanonEndure::kParamTime;
    Endure() : Game({{"ChargeAttackForbidFrame", 90.0f}, {std::string(CoopGanonSword::kCounter), 0.0f}}) {
        for (int i = 0; i < 2; ++i) {
            Zero(kBinds + 16 * i, 16);
            Put<std::int8_t>(kBinds + 16 * i, -1);
            Put<std::int16_t>(kBinds + 16 * i + 2, -1);
        }
        Put<std::uint64_t>(kBinds + 16 + kBindPointer, kTime);
        Put<std::uint32_t>(kBoard + board::kBindCount, 2);
        Put<std::uint64_t>(kBoard + board::kBinds, kBinds);
        Put<std::uint64_t>(kParam, kMain + CoopGanonEndure::kParamVtable);
        Put<float>(kTime, 300.0f);
    }
    CoopGanonEndure::Keeper keeper;
    CoopGanonEndure::Keeper::Did Hold(std::uint64_t now) {
        return keeper.Set(kActor, kMain, CoopGanonSword::kHeld, now, read, write);
    }
};
using Did = CoopGanonEndure::Keeper::Did;
}  // namespace

TEST_CASE("ganon endure: a number his brain reads through a pointer is written where it is kept") {
    Endure g;
    CHECK(FindFloat(g.read, Game::kBoard, CoopGanonSword::kCounter).where == FloatPlace::Where::outside);
    CHECK_FALSE(FloatAt(g.read, Game::kBoard, CoopGanonSword::kCounter));  // (the board's own is not what the game reads)
    REQUIRE(g.Hold(1'000) == Did::set);
    CHECK(g.F(Endure::kTime) == CoopGanonSword::kHeld);
    CHECK(g.F(Game::kValues + 4) == 0.0f);
    CHECK(g.keeper.Was() == 300.0f);
    CHECK(g.keeper.Now() == CoopGanonSword::kHeld);
    CHECK(g.Hold(1'100) == Did::nothing);
    CHECK(g.keeper.Restore(g.read, g.write));
    CHECK(g.F(Endure::kTime) == 300.0f);
    CHECK_FALSE(g.keeper.Any());
    CHECK_FALSE(g.keeper.Restore(g.read, g.write));
}

TEST_CASE("ganon endure: his body gone (Try Again), the game's own number is put back all the same") {
    Endure g;
    REQUIRE(g.Hold(1'000) == Did::set);
    g.Zero(Game::kActor, 0x7000);
    g.Zero(Game::kBoard, 0x200);
    CHECK(g.keeper.Restore(g.read, g.write));
    CHECK(g.F(Endure::kTime) == 300.0f);
}

TEST_CASE("ganon endure: another body of his with the same parameters keeps what the game had") {
    Endure g;
    REQUIRE(g.Hold(1'000) == Did::set);
    g.Put<std::uint64_t>(Endure::kParam, 0);  // not readable as his for a walk
    CHECK(g.Hold(2'000) == Did::nothing);
    g.Put<std::uint64_t>(Endure::kParam, Endure::kMain + CoopGanonEndure::kParamVtable);
    CHECK(g.Hold(3'000) == Did::nothing);
    CHECK(g.keeper.Restore(g.read, g.write));
    CHECK(g.F(Endure::kTime) == 300.0f);
}

TEST_CASE("ganon endure: an object of another kind, or parameters made anew, are left alone") {
    Endure g;
    g.Put<std::uint64_t>(Endure::kParam, Endure::kMain + 0x1000);
    CHECK(g.Hold(1'000) == Did::nothing);
    CHECK(g.Hold(1'000 + CoopGanonEndure::Keeper::kSayMs) == Did::not_found);  // said once
    CHECK(g.keeper.Why() == "it is kept in an object of another kind");
    CHECK(g.Hold(20'000) == Did::nothing);
    CHECK(g.F(Endure::kTime) == 300.0f);

    Endure h;
    REQUIRE(h.Hold(1'000) == Did::set);
    h.Put<float>(Endure::kTime, 300.0f);  // loaded again
    CHECK_FALSE(h.keeper.Restore(h.read, h.write));
    CHECK(h.F(Endure::kTime) == 300.0f);
}
