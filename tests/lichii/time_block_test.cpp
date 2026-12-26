// SPDX-License-Identifier: GPL-3.0-or-later
// Tests for a Song of Time block another player's song moved (lichii/hook/coop_time_block.cpp, time-block-live).
#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <vector>

#include "coop/host/game_flags.hpp"
#include "coop_brain_state.h"
#include "coop_dungeon.h"
#include "coop_fairy.h"
#include "coop_logic_set.h"
#include "coop_time_block.h"

namespace {

namespace t = CoopTimeBlock;
namespace bb = CoopBrainState::addr;

constexpr std::uint64_t kMain = 0x7100000000;
constexpr std::uint64_t kBlock = 0x9000;
constexpr std::uint64_t kActor = 0x100000;
constexpr std::uint64_t kFire = 2746495421777107222ull;   // starts active, once only
constexpr std::uint64_t kIce = 10005195530866645031ull;   // starts inactive, toggles
constexpr std::uint64_t kSpirit22 = 11723591217473557144ull;

class FakeGuest : public CoopPuppet::Guest {
public:
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* b = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes.find(address + i);
            b[i] = it == bytes.end() ? 0 : it->second;
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* b = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) bytes[address + i] = b[i];
        return true;
    }
    template <typename T>
    void Put(std::uint64_t address, T v) {
        Write(address, &v, sizeof v);
    }
    template <typename T>
    T Get(std::uint64_t address) {
        T v{};
        Read(address, &v, sizeof v);
        return v;
    }
    std::map<std::uint64_t, std::uint8_t> bytes;
};

// One loaded sign that switches on the message, as the game's does.
struct World {
    FakeGuest g;
    t::Switcher switcher;
    std::uint64_t now = 10'000;
    std::uint64_t sign;
    bool flag = false;
    bool event = false;
    bool deaf = false;
    int sends = 0;

    World(std::uint64_t hash, bool active) : sign(hash) {
        g.Put<std::uint32_t>(kActor + CoopFairy::addr::kActorState, CoopFairy::addr::kStatePresent);
        g.Put<std::uint32_t>(kActor + t::addr::kTransceiverId, 77);
        g.Put<std::uint64_t>(kActor + bb::kActorComponents, 0x200000);
        g.Put<std::uint64_t>(0x200000, 0x210000);
        g.Put<std::uint64_t>(0x210000 + bb::kHolderBlackboard, 0x220000);
        g.Put<std::int32_t>(0x220000 + bb::kBoolNameCount, 2);
        g.Put<std::uint64_t>(0x220000 + bb::kBoolNames, 0x230000);
        g.Put<std::int32_t>(0x220000 + bb::kBoolValueCount, 2);
        g.Put<std::uint64_t>(0x220000 + bb::kBoolValues, 0x240000);
        g.Put<std::uint64_t>(0x230000, 0x250000);
        g.Put<std::uint64_t>(0x230008, 0x250020);
        g.Write(0x250000, "isActiveX", 10);  // a longer name is another key
        g.Write(0x250020, "isActive", 9);
        Active(active);
    }
    void Active(bool on) { g.Put<std::uint8_t>(0x240001, on ? 1 : 0); }
    bool Active() { return g.Get<std::uint8_t>(0x240001) != 0; }
    void Run(std::uint64_t ms) {
        for (const std::uint64_t end = now + ms; now < end; now += 50) {
            switcher.Want({{kActor, sign, flag}}, event, kMain, now);
            auto call = switcher.Step(g, false, 0, now);
            for (int i = 0; call && i < 4; ++i) {
                std::uint64_t result = 0;
                if (call->function == kMain + CoopLogicSet::addr::kMalloc) {
                    result = kBlock;
                } else {
                    REQUIRE(call->function == kMain + t::addr::kSend);
                    CHECK(call->x[0] == kActor + 0x3e0);
                    CHECK(g.Get<std::uint32_t>(call->x[2]) == 77);
                    CHECK(g.Get<std::uint32_t>(call->x[2] + 4) == 0x33db0002);
                    CHECK(g.Get<std::uint8_t>(call->x[2] + 8) == 0);
                    CHECK(g.Get<std::uint8_t>(call->x[3]) == 0);
                    ++sends;
                    if (!deaf) Active(!Active());
                }
                call = switcher.Step(g, true, result, now);
            }
        }
    }
};

}  // namespace

TEST_CASE("time block: every shared sign is known, with its Bool") {
    CHECK(t::Signs().size() == 13);
    std::set<std::uint64_t> hashes;
    for (const auto& s : t::Signs()) hashes.insert(s.hash);
    CHECK(hashes.size() == 13);
    for (const auto& f : CoopDungeon::SongOfTimeFlags()) {
        const t::Sign* s = t::FindSign(f.sign);
        REQUIRE(s != nullptr);
        CHECK(s->flag == f.hash);
        if (f.once) CHECK(s->starts_active);
    }
    const t::Sign* spirit = t::FindSign(kSpirit22);
    REQUIRE(spirit != nullptr);
    CHECK(spirit->flag == coop::host::flag_hash("IsSongOfTimeSymbolChangeState.11723591217473557144"));
    CHECK_FALSE(spirit->starts_active);
}

TEST_CASE("time block: another player's song switches a loaded sign once, and back when they play again") {
    World fire(kFire, true);
    fire.Run(5000);
    CHECK(fire.sends == 0);  // solo and idle: the two agree
    fire.flag = true;        // another player's song
    fire.Run(10'000);
    CHECK(fire.sends == 1);
    CHECK_FALSE(fire.Active());

    World ice(kIce, false);
    ice.flag = true;
    ice.Run(5000);
    CHECK(ice.sends == 1);
    CHECK(ice.Active());
    ice.flag = false;
    ice.Run(5000);
    CHECK(ice.sends == 2);
    CHECK_FALSE(ice.Active());
}

TEST_CASE("time block: our own song at the same moment is not switched back") {
    World ice(kIce, false);
    ice.Run(500);
    ice.event = true;  // our song runs, and the other player's Bool comes in the middle of it
    ice.flag = true;
    ice.Run(6000);
    CHECK(ice.sends == 0);
    ice.Active(true);  // our song switches the sign
    ice.event = false;
    ice.Run(6000);
    CHECK(ice.sends == 0);
    // Our song alone: the sign turns a moment before its Bool.
    ice.Active(false);
    ice.Run(300);
    ice.flag = false;
    ice.Run(6000);
    CHECK(ice.sends == 0);
}

TEST_CASE("time block: a sign that does not switch is told a few times, then left") {
    World fire(kFire, true);
    fire.deaf = true;
    fire.flag = true;
    fire.Run(60'000);
    CHECK(fire.sends == t::Switcher::kMaxSends);
    World none(kFire, true);
    none.g.Put<std::uint32_t>(kActor + t::addr::kTransceiverId, ~0u);  // cannot be told yet
    none.flag = true;
    none.Run(5000);
    CHECK(none.sends == 0);
}

TEST_CASE("time block: Spirit Temple room 22 follows its saved Bool both ways, every song") {
    World here(kSpirit22, false);
    here.Run(500);
    for (int song = 1; song <= 3; ++song) {  // another player's songs: on, off, on
        here.flag = song % 2 == 1;
        here.Run(5000);
        CHECK(here.sends == song);
        CHECK(here.Active() == (song % 2 == 1));
    }
    // A player who comes back with the block on: the sign loads on from its Bool, and nothing is sent.
    World back(kSpirit22, true);
    back.flag = true;
    back.Run(5000);
    CHECK(back.sends == 0);
    CHECK(back.Active());
    // The group's state comes after the sign loaded from an older save (a player who joins in the room).
    World late(kSpirit22, true);
    late.flag = false;
    late.Run(5000);
    CHECK(late.sends == 1);
    CHECK_FALSE(late.Active());
}
