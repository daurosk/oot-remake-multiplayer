// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-battle-stance-per-player-0142 P0 + P1: the look at the game's "in battle" state and our Link's answer word
// for Hookshot's guard (lichii/hook/coop_stance.h), on a fake guest.
#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "../../lichii/hook/coop_stance.h"

namespace {

using namespace CoopStance;

constexpr std::uint64_t kMain = 0x100000;               // main_base in the fake
constexpr std::uint64_t kHolder = 0x200000;
constexpr std::uint64_t kLink = 0x210000, kLizalfos = 0x220000, kStalfos = 0x230000;
constexpr std::int32_t kNode = 0x5a0;                   // the node's offset inside its actor

struct Memory {
    std::vector<std::uint8_t> bytes = std::vector<std::uint8_t>(0x5000000);  // from 0
    Reader reader() {
        return [this](std::uint64_t a, void* out, std::size_t n) {
            if (a + n > bytes.size()) {
                return false;
            }
            std::memcpy(out, bytes.data() + a, n);
            return true;
        };
    }
    template <class T>
    void Put(std::uint64_t a, T v) {
        std::memcpy(bytes.data() + a, &v, sizeof v);
    }
    void Actor(std::uint64_t actor, const char* name, std::array<float, 3> at) {
        Put<std::uint64_t>(actor + addr::kActorName, actor + 0x700);
        std::memcpy(bytes.data() + actor + 0x700, name, std::strlen(name) + 1);
        std::memcpy(bytes.data() + actor + addr::kActorPosition, at.data(), sizeof at);
    }
    Memory() {
        Put<std::uint32_t>(kMain + addr::kStanceRead, kStanceReadWord);
        Put<std::uint32_t>(kMain + addr::kStanceTest, kStanceTestWord);
        Put<std::uint64_t>(kMain + addr::kBattleHolder, kHolder);
        Put<std::int32_t>(kHolder + addr::kBattleNodeOffset, kNode);
        Actor(kLink, "Player", {0, 0, 0});
        Actor(kLizalfos, "Enemy_Lizalfos", {8, 0, 0});
        Actor(kStalfos, "Enemy_Stalfos", {3, 4, 0});
    }
    // The battle list: in battle (state 1) with these actors, in order.
    void Battle(std::uint32_t state, const std::vector<std::uint64_t>& actors) {
        Put<std::uint32_t>(kHolder + addr::kBattleState, state);
        Put<std::int32_t>(kHolder + addr::kBattleListCount, static_cast<std::int32_t>(actors.size()));
        Put<std::uint64_t>(kHolder + addr::kBattleListHead, actors.empty() ? 0 : actors[0] + kNode);
        for (std::size_t i = 0; i < actors.size(); ++i) {
            Put<std::uint64_t>(actors[i] + kNode, i + 1 < actors.size() ? actors[i + 1] + kNode : 0);  // next
            Put<std::uint64_t>(actors[i] + kNode + 8, 0);                                            // prev
        }
    }
};

Fight Copy(std::uint64_t actor, const char* name, std::uint8_t owner, bool targeting = false) {
    return {actor, name, false, owner, targeting, false};
}

}  // namespace

TEST_CASE("stance probe: another player's copy alone holds the battle state: others only, its owner named") {
    Memory m;
    m.Battle(1, {kLizalfos});
    const std::vector<Fight> fights{Copy(kLizalfos, "Enemy_Lizalfos", 2)};
    const Look look = ReadLook(m.reader(), kMain, kLink, fights);
    CHECK(look.read);
    CHECK(look.ready);
    REQUIRE(look.listed.size() == 1);
    CHECK(look.listed[0].actor == kLizalfos);
    CHECK(look.listed[0].name == "Enemy_Lizalfos");
    CHECK(look.listed[0].distance == doctest::Approx(8.0f));
    CHECK(look.others_only);
    CHECK(LookText(look) ==
          "ready=1 nearest fighting Enemy_Lizalfos 8.0 m owner 2 ours=0 targeting_us=0; list 1, read 1, on the walk 1; "
          "only others' copies hold it");
}

TEST_CASE("stance probe: a copy targeting us, one of ours, a boss, or an enemy off the walk is not others only") {
    Memory m;
    m.Battle(1, {kLizalfos, kStalfos});
    std::vector<Fight> fights{Copy(kLizalfos, "Enemy_Lizalfos", 2), Copy(kStalfos, "Enemy_Stalfos", 3, true)};
    Look look = ReadLook(m.reader(), kMain, kLink, fights);
    CHECK_FALSE(look.others_only);
    REQUIRE(Nearest(look) != nullptr);
    CHECK(Nearest(look)->actor == kStalfos);  // 5 m against 8 m
    CHECK(LookText(look).starts_with("ready=1 nearest fighting Enemy_Stalfos 5.0 m owner 3 ours=0 targeting_us=1;"));

    fights[1].targeting_us = false;
    CHECK(ReadLook(m.reader(), kMain, kLink, fights).others_only);
    fights[1].ours = true;
    CHECK_FALSE(ReadLook(m.reader(), kMain, kLink, fights).others_only);
    fights[1].ours = false;
    fights[1].boss = true;
    CHECK_FALSE(ReadLook(m.reader(), kMain, kLink, fights).others_only);
    fights[1].boss = false;
    fights[1].ours.reset();  // no owner known
    CHECK_FALSE(ReadLook(m.reader(), kMain, kLink, fights).others_only);
    fights.pop_back();       // not on the walk
    look = ReadLook(m.reader(), kMain, kLink, fights);
    CHECK_FALSE(look.others_only);
    CHECK(LookText(look).find("Enemy_Stalfos 5.0 m (not on the walk)") != std::string::npos);
}

TEST_CASE("stance probe: not in battle, an empty list, an unread holder") {
    Memory m;
    m.Battle(0, {kLizalfos});
    const std::vector<Fight> fights{Copy(kLizalfos, "Enemy_Lizalfos", 2)};
    Look look = ReadLook(m.reader(), kMain, kLink, fights);
    CHECK(look.read);
    CHECK_FALSE(look.ready);
    CHECK_FALSE(look.others_only);
    m.Battle(1, {});
    look = ReadLook(m.reader(), kMain, kLink, fights);
    CHECK(look.ready);
    CHECK_FALSE(look.others_only);
    CHECK(LookText(look) == "ready=1 nearest fighting none (list 0)");
    m.Put<std::uint64_t>(kMain + addr::kBattleHolder, 0);
    CHECK_FALSE(ReadLook(m.reader(), kMain, kLink, fights).read);
    CHECK(LookText(ReadLook(m.reader(), kMain, kLink, fights)) == "not read");
}

TEST_CASE("stance probe: session only, the site checked once, one counted line every 30 s") {
    Memory m;
    m.Battle(1, {kLizalfos});
    Stance p;
    // Solo: nothing published, nothing read or said.
    p.Frame(m.reader(), kMain, kLink, 1000);
    CHECK(p.TakeLines().empty());
    CHECK(p.GetCounts().looks == 0);

    p.Publish({Copy(kLizalfos, "Enemy_Lizalfos", 2)}, 1000);
    std::uint64_t t = 1000;
    p.Frame(m.reader(), kMain, kLink, t);
    std::vector<std::string> lines = p.TakeLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("is this build's") != std::string::npos);
    for (; t <= 1000 + Stance::kLineMs - Stance::kLookMs; t += Stance::kLookMs) {
        if ((t - 1000) % 1000 == 0) {
            p.Publish({Copy(kLizalfos, "Enemy_Lizalfos", 2)}, t);  // the walk keeps it fresh
        }
        p.Frame(m.reader(), kMain, kLink, t);
    }
    CHECK(p.TakeLines().empty());
    CHECK(p.GetCounts().ready == p.GetCounts().looks);
    CHECK(p.GetCounts().others_only == p.GetCounts().looks);
    p.Publish({Copy(kLizalfos, "Enemy_Lizalfos", 2)}, t);
    p.Frame(m.reader(), kMain, kLink, 1000 + Stance::kLineMs);
    lines = p.TakeLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].starts_with("stance guess: 300 of 300 looks in battle, 300 held only by others' copies "
                               "(targeting_us=0), 300 answered 'not in battle' for our Link at main+0xbbca0; "
                               "last: ready=1 nearest fighting Enemy_Lizalfos 8.0 m owner 2"));
    CHECK(p.GetCounts() == Stance::Counts{1, 1, 1, 1});  // the look at the line's time opens the next window

    // The session ends: nothing more is looked at.
    p.Publish({}, 1000 + Stance::kLineMs);
    p.Frame(m.reader(), kMain, kLink, 1000 + Stance::kLineMs + Stance::kLookMs);
    CHECK(p.GetCounts().looks == 1);  // still only the look at the line's time
}

TEST_CASE("stance probe: another build's words at the read site: said once, nothing looked at") {
    Memory m;
    m.Battle(1, {kLizalfos});
    m.Put<std::uint32_t>(kMain + addr::kStanceTest, 0xd503201f);
    Stance p;
    p.Publish({Copy(kLizalfos, "Enemy_Lizalfos", 2)}, 1000);
    p.Frame(m.reader(), kMain, kLink, 1000);
    p.Frame(m.reader(), kMain, kLink, 1200);
    const std::vector<std::string> lines = p.TakeLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("another build, nothing is looked at") != std::string::npos);
    CHECK(p.GetCounts().looks == 0);
}

TEST_CASE("stance answer: the table (solo, ours, targeting, boss, copy only, off, not in battle)") {
    // The game's word passes in every case but one: set, held only by others' copies, the answer on.
    CHECK(StanceAnswer(1, false, true) == 1);   // solo / ours / targeting us / a boss: not others only
    CHECK(StanceAnswer(1, true, true) == 0);    // copy only: "not in battle" for our Link
    CHECK(StanceAnswer(1, true, false) == 1);   // LICHII_COOP_STANCE=0
    CHECK(StanceAnswer(0, true, true) == 0);    // not in battle stays not in battle (never the reverse)
    CHECK(StanceAnswer(0, false, true) == 0);
    CHECK(StanceAnswer(2, true, true) == 2);    // a word that is not 1 is the game's (the test compares == 1)

    Memory m;
    const std::vector<Fight> none;
    std::vector<Fight> fights{Copy(kLizalfos, "Enemy_Lizalfos", 2)};
    m.Battle(1, {kLizalfos});
    CHECK(ReadLook(m.reader(), kMain, kLink, fights).others_only);
    CHECK_FALSE(ReadLook(m.reader(), kMain, kLink, none).others_only);                          // solo: no copies
    fights[0].ours = true;
    CHECK_FALSE(ReadLook(m.reader(), kMain, kLink, fights).others_only);                        // owned
    fights[0] = Copy(kLizalfos, "Enemy_Lizalfos", 2, true);
    CHECK_FALSE(ReadLook(m.reader(), kMain, kLink, fights).others_only);                        // targeting us
    fights[0] = Copy(kLizalfos, "Enemy_Lizalfos", 2);
    fights[0].boss = true;
    CHECK_FALSE(ReadLook(m.reader(), kMain, kLink, fights).others_only);                        // a boss
    // A list the look did not follow to its end (the count says more) is never others only.
    fights[0] = Copy(kLizalfos, "Enemy_Lizalfos", 2);
    m.Put<std::int32_t>(kHolder + addr::kBattleListCount, 2);
    CHECK_FALSE(ReadLook(m.reader(), kMain, kLink, fights).others_only);
}

TEST_CASE("stance answer: the word names our Link only while others' copies alone hold the state") {
    Memory m;
    m.Battle(1, {kLizalfos});
    Stance s;
    CHECK(s.Word() == 0);
    CHECK(*s.Words() == 0);
    // Solo: nothing published, the word stays 0.
    s.Frame(m.reader(), kMain, kLink, 1000);
    CHECK(s.Word() == 0);

    s.Publish({Copy(kLizalfos, "Enemy_Lizalfos", 2)}, 1000);
    s.Frame(m.reader(), kMain, kLink, 1000);
    CHECK(s.Word() == kLink);
    CHECK(*s.Words() == kLink);

    // The copy turns on us (the chase / wake rule's flag): the game's answer from the next look.
    s.Publish({Copy(kLizalfos, "Enemy_Lizalfos", 2, true)}, 1050);
    s.Frame(m.reader(), kMain, kLink, 1050);
    CHECK(s.Word() == kLink);  // (between looks the last answer stands: at most kLookMs)
    s.Frame(m.reader(), kMain, kLink, 1100);
    CHECK(s.Word() == 0);

    // One of ours joins a copy's fight: the game's answer.
    s.Publish({Copy(kLizalfos, "Enemy_Lizalfos", 2), {kStalfos, "Enemy_Stalfos", true, 1, false, false}}, 1200);
    m.Battle(1, {kLizalfos, kStalfos});
    s.Frame(m.reader(), kMain, kLink, 1200);
    CHECK(s.Word() == 0);

    // Back to the copy alone, then the battle ends: 0.
    s.Publish({Copy(kLizalfos, "Enemy_Lizalfos", 2)}, 1300);
    m.Battle(1, {kLizalfos});
    s.Frame(m.reader(), kMain, kLink, 1300);
    CHECK(s.Word() == kLink);
    m.Battle(0, {});
    s.Frame(m.reader(), kMain, kLink, 1400);
    CHECK(s.Word() == 0);

    // No Link known: 0.
    m.Battle(1, {kLizalfos});
    s.Frame(m.reader(), kMain, 0, 1500);
    CHECK(s.Word() == 0);
    s.Frame(m.reader(), kMain, kLink, 1600);
    CHECK(s.Word() == kLink);

    // Off (LICHII_COOP_STANCE=0): 0 at once and after each look; the looks go on.
    s.SetOn(false);
    CHECK_FALSE(s.On());
    CHECK(s.Word() == 0);
    s.Frame(m.reader(), kMain, kLink, 1700);
    CHECK(s.Word() == 0);
    CHECK(s.GetCounts().others_only > 0);
    s.SetOn(true);
    s.Frame(m.reader(), kMain, kLink, 1800);
    CHECK(s.Word() == kLink);

    // The walk stalls (no publish for kFreshMs): 0.
    s.Frame(m.reader(), kMain, kLink, 1300 + Stance::kFreshMs + 1);
    CHECK(s.Word() == 0);

    // The session ends: 0.
    s.Publish({Copy(kLizalfos, "Enemy_Lizalfos", 2)}, 4000);
    s.Frame(m.reader(), kMain, kLink, 4000);
    CHECK(s.Word() == kLink);
    s.Publish({}, 4050);
    CHECK(s.Word() == 0);

    // Reset: 0.
    s.Publish({Copy(kLizalfos, "Enemy_Lizalfos", 2)}, 5000);
    s.Frame(m.reader(), kMain, kLink, 5000);
    CHECK(s.Word() == kLink);
    s.Reset();
    CHECK(s.Word() == 0);
}

TEST_CASE("stance answer: another build's words at the read site: the word stays 0") {
    Memory m;
    m.Battle(1, {kLizalfos});
    m.Put<std::uint32_t>(kMain + addr::kStanceRead, 0xd503201f);
    Stance s;
    s.Publish({Copy(kLizalfos, "Enemy_Lizalfos", 2)}, 1000);
    s.Frame(m.reader(), kMain, kLink, 1000);
    s.Frame(m.reader(), kMain, kLink, 1200);
    CHECK(s.Word() == 0);
}
