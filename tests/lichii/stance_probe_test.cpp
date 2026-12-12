// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-battle-stance-per-player-0142 P0: the log-only probe of the game's "in battle" state
// (lichii/hook/coop_stance_probe.h), on a fake guest.
#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

#include "../../lichii/hook/coop_stance_probe.h"

namespace {

using namespace CoopStanceProbe;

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
    Probe p;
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
    for (; t <= 1000 + Probe::kLineMs - Probe::kLookMs; t += Probe::kLookMs) {
        if ((t - 1000) % 1000 == 0) {
            p.Publish({Copy(kLizalfos, "Enemy_Lizalfos", 2)}, t);  // the walk keeps it fresh
        }
        p.Frame(m.reader(), kMain, kLink, t);
    }
    CHECK(p.TakeLines().empty());
    CHECK(p.GetCounts().ready == p.GetCounts().looks);
    CHECK(p.GetCounts().others_only == p.GetCounts().looks);
    p.Publish({Copy(kLizalfos, "Enemy_Lizalfos", 2)}, t);
    p.Frame(m.reader(), kMain, kLink, 1000 + Probe::kLineMs);
    lines = p.TakeLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].starts_with("stance: 300 of 300 looks in battle, 300 held only by others' copies (targeting_us=0); "
                               "last: ready=1 nearest fighting Enemy_Lizalfos 8.0 m owner 2"));
    CHECK(p.GetCounts() == Probe::Counts{1, 1, 1});  // the look at the line's time opens the next window

    // The session ends: nothing more is looked at.
    p.Publish({}, 1000 + Probe::kLineMs);
    p.Frame(m.reader(), kMain, kLink, 1000 + Probe::kLineMs + Probe::kLookMs);
    CHECK(p.GetCounts().looks == 1);  // still only the look at the line's time
}

TEST_CASE("stance probe: another build's words at the read site: said once, nothing looked at") {
    Memory m;
    m.Battle(1, {kLizalfos});
    m.Put<std::uint32_t>(kMain + addr::kStanceTest, 0xd503201f);
    Probe p;
    p.Publish({Copy(kLizalfos, "Enemy_Lizalfos", 2)}, 1000);
    p.Frame(m.reader(), kMain, kLink, 1000);
    p.Frame(m.reader(), kMain, kLink, 1200);
    const std::vector<std::string> lines = p.TakeLines();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("another build, nothing is looked at") != std::string::npos);
    CHECK(p.GetCounts().looks == 0);
}
