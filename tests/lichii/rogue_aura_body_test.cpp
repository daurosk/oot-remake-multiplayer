// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-trial-upgrade-aura-0144 P2 (lichii/hook/coop_rogue_aura_body.h, coop_rogue_aura_call.h): the upgrade looks on
// another player's body: the Keeper fed with their bits, its starts within the effect budget, and the game calls.
#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>

#include "coop_puppet.h"
#include "coop_rogue_aura_call.h"

namespace au = CoopRogueAura;
using Type = au::Op::Type;

namespace {

constexpr std::uint64_t kUser = 0x1000;
constexpr au::Kinds kPower = au::Bit(au::Kind::power);
constexpr au::Kinds kTide = au::Bit(au::Kind::tide);

struct Body {
    au::Keeper keeper;
    bool budget = true;
    int taken = 0;
    std::uint64_t now = 1000;
    std::optional<au::Op> Next(au::Kinds want, std::uint64_t user = kUser) {
        return au::BodyNext(keeper, now, want, user, [this](std::uint64_t) {
            if (budget) {
                ++taken;
            }
            return budget;
        });
    }
    // Starts every wanted leaf: find says not playing, search finds it, emit.
    void StartAll(au::Kinds want) {
        int wanted = 0;
        for (const au::Leaf& l : au::kLeaves) {
            wanted += (want & au::Bit(l.kind)) != 0 ? 1 : 0;
        }
        for (int i = 0; i < 200 && Started() < wanted; ++i) {
            const auto op = Next(want);
            if (!op) {
                now += au::kCheckMs;
                continue;
            }
            keeper.Done(op->type != Type::find);
        }
    }
    int Started() const {
        int n = 0;
        for (std::size_t i = 0; i < au::kLeaves.size(); ++i) {
            n += keeper.Started(i) ? 1 : 0;
        }
        return n;
    }
};

class FakeGuest : public CoopPuppet::Guest {
public:
    void Map(std::uint64_t address, std::size_t size) {
        for (std::uint64_t p = address & ~0xfffULL; p < address + size; p += 0x1000) {
            pages_[p];
        }
    }
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = pages_.find((address + i) & ~0xfffULL);
            if (it == pages_.end()) {
                return false;
            }
            o[i] = it->second[(address + i) & 0xfff];
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = pages_.find((address + i) & ~0xfffULL);
            if (it == pages_.end()) {
                return false;
            }
            it->second[(address + i) & 0xfff] = p[i];
        }
        return true;
    }
    template <typename T>
    void Put(std::uint64_t address, T value) {
        Map(address, sizeof(T));
        Write(address, &value, sizeof(T));
    }
    std::string TextAt(std::uint64_t address) {
        std::string out;
        char c = 0;
        while (Read(address + out.size(), &c, 1) && c != '\0') {
            out += c;
        }
        return out;
    }

private:
    std::map<std::uint64_t, std::array<std::uint8_t, 0x1000>> pages_;
};

}  // namespace

TEST_CASE("aura body: the cells fit the puppet block after her Navi's voice") {
    CHECK(CoopPuppet::block::kAura >= CoopPuppetFlame::block::kLookEnd);  // (after the weapon looks' room)
    CHECK(CoopPuppetFlame::block::kLookText == CoopLinkSound::block::kNaviVoiceEnd);
    CHECK(CoopPuppet::block::kAura + au::kCellsBytes == CoopPuppet::block::kSize);
    constexpr au::Cells c{};
    CHECK(c.text + au::kCellsTextMax + 1 <= c.handles);
    CHECK(c.handles + au::kLeavesMax * au::kCellsHandleSize == au::kCellsBytes);
    CHECK(au::OthersShown(0xff) == 0xff);  // (every kind drawn on another body until the budget says otherwise)
}

TEST_CASE("aura body: their bits on: find, search, then a start within the budget") {
    Body b;
    auto op = b.Next(kPower);
    REQUIRE(op);
    CHECK(op->type == Type::find);
    CHECK(b.keeper.Done(false).has_value());  // (not playing: search chained)
    op = b.Next(kPower);          // (made on the next frame)
    REQUIRE(op);
    CHECK(op->type == Type::search);
    b.keeper.Done(true);
    b.budget = false;  // the effect budget is spent this second: the start waits, never dropped
    CHECK_FALSE(b.Next(kPower).has_value());
    CHECK_FALSE(b.Next(kPower).has_value());
    REQUIRE(b.keeper.Pending());
    CHECK(b.keeper.Pending()->type == Type::emit);
    b.budget = true;
    op = b.Next(kPower);
    REQUIRE(op);
    CHECK(op->type == Type::emit);
    CHECK(b.taken == 1);
    b.keeper.Done(true);
    CHECK(b.keeper.Started(op->leaf));
}

TEST_CASE("aura body: only starts take from the budget, playing leaves are not started twice") {
    Body b;
    b.StartAll(kPower | kTide);
    CHECK(b.Started() == 2);  // (one pack key a kind)
    CHECK(b.taken == 2);
    // Later checks: find says playing: nothing more.
    for (int i = 0; i < 8; ++i) {
        b.now += au::kCheckMs;
        if (const auto op = b.Next(kPower | kTide)) {
            CHECK(op->type == Type::find);
            CHECK_FALSE(b.keeper.Done(true).has_value());
        }
    }
    CHECK(b.taken == 2);
}

TEST_CASE("aura body: bits off, out of 30 m or hidden (want 0): our leaves are killed, no budget") {
    Body b;
    b.StartAll(kPower | kTide);
    const int taken = b.taken;
    int kills = 0;
    for (int i = 0; i < 16; ++i) {
        const auto op = b.Next(kTide);  // (power went)
        if (!op) {
            break;
        }
        if (op->type == Type::find) {
            b.keeper.Done(true);  // (tide still plays)
            continue;
        }
        CHECK(op->type == Type::kill);
        CHECK(au::kLeaves[op->leaf].kind == au::Kind::power);
        b.keeper.Done(true);
        ++kills;
    }
    CHECK(kills == 1);
    for (int i = 0; i < 8; ++i) {
        const auto op = b.Next(0);  // (walked out of 30 m)
        if (!op) {
            break;
        }
        CHECK(op->type == Type::kill);
        b.keeper.Done(true);
        ++kills;
    }
    CHECK(kills == 2);
    CHECK(b.Started() == 0);
    CHECK_FALSE(b.keeper.Busy());
    CHECK(b.taken == taken);
}

TEST_CASE("aura body: a body made again starts everything again") {
    Body b;
    b.StartAll(kPower);
    CHECK(b.Started() == 1);
    // The slot's actor made again (Director::Create: Forget): nothing killed, started again.
    b.keeper.Forget();
    CHECK(b.Started() == 0);
    auto op = b.Next(kPower);
    REQUIRE(op);
    CHECK(op->type == Type::find);
    b.keeper.Done(true);
    // A new effect user (a load, an age change): the same.
    b.StartAll(kPower);
    const auto again = b.Next(kPower, kUser + 0x100);
    REQUIRE(again);
    CHECK(again->type == Type::find);
    CHECK(b.Started() == 0);
}

TEST_CASE("aura body: a call not made is asked again") {
    Body b;
    const auto op = b.Next(kPower);
    REQUIRE(op);
    b.keeper.Dropped();
    CHECK_FALSE(b.keeper.Pending().has_value());
    const auto again = b.Next(kPower);  // (its check was reset: asked at once)
    REQUIRE(again);
    CHECK(again->type == Type::find);
}

TEST_CASE("aura call: the game's calls with their cells in the block") {
    constexpr std::uint64_t kMain = 0x80020000;
    constexpr std::uint64_t kBlock = 0x200000;
    constexpr std::uint64_t kResource = 0x180000;
    constexpr std::uint64_t kAccessor = 0x190000;
    constexpr au::Cells cells{CoopPuppet::block::kAura, CoopPuppet::block::kAura + 0x10,
                              CoopPuppet::block::kAura + 0x20, CoopPuppet::block::kAura + 0x60};
    FakeGuest g;
    g.Map(kBlock, CoopPuppet::block::kSize);
    g.Put<std::uint64_t>(kUser + CoopLinkSound::addr::kUserResource, kResource);
    g.Put<std::uint64_t>(kResource + CoopLinkSound::addr::kResourceAccessor, kAccessor);

    const au::Op find{Type::find, 1};
    auto c = au::MakeCall(g, kMain, kUser, kBlock, cells, find);
    REQUIRE(c);
    CHECK(c->function == kMain + CoopPuppetFlame::addr::kFindPlaying);
    CHECK(c->x[0] == kUser);
    CHECK(c->x[1] == kBlock + cells.find);
    CHECK(g.TextAt(kBlock + cells.text) == std::string(au::kLeaves[1].key));

    c = au::MakeCall(g, kMain, kUser, kBlock, cells, au::Op{Type::search, 1});
    REQUIRE(c);
    CHECK(c->function == kMain + CoopLinkSound::addr::kSearchAsset);
    CHECK(c->x[0] == kAccessor);
    CHECK(c->x[1] == kBlock + cells.asset);

    c = au::MakeCall(g, kMain, kUser, kBlock, cells, au::Op{Type::emit, 1});
    REQUIRE(c);
    CHECK(c->function == kMain + CoopLinkSound::addr::kEmit);
    CHECK(c->x[0] == kUser);
    CHECK(c->x[2] == kBlock + cells.handles + au::kCellsHandleSize);

    c = au::MakeCall(g, kMain, kUser, kBlock, cells, au::Op{Type::kill, 1});
    REQUIRE(c);
    CHECK(c->function == kMain + CoopPuppetFlame::addr::kKill);
    CHECK(c->x[0] == kBlock + cells.handles + au::kCellsHandleSize);

    // No user's resource (a body gone): no search; no block: no call.
    CHECK_FALSE(au::MakeCall(g, kMain, kUser + 8, kBlock, cells, au::Op{Type::search, 0}).has_value());
    CHECK_FALSE(au::MakeCall(g, kMain, kUser, 0, cells, find).has_value());
    CHECK_FALSE(au::MakeCall(g, kMain, kUser, 0x900000, cells, find).has_value());
}
