// SPDX-License-Identifier: GPL-3.0-or-later
// fix-king-dodongo-inhale-fx-0152: a copy's effects follow the animation the Mover plays (lichii/hook/coop_xlink_feed.h).
#include <doctest/doctest.h>

#include <cstdint>
#include <cstring>
#include <map>
#include <string>

#include "coop_xlink_feed.h"

namespace {

using namespace CoopXlinkFeed;

constexpr std::uint64_t kMain = 0x80000000, kActor = 0x1000, kTableAt = 0x3000, kLink = 0x4000, kAs = 0x5000,
                        kInner = 0x6000, kController = 0x7000, kXlinkAt = 0x8000;

class FakeGuest : public CoopPuppet::Guest {
public:
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes_.find(address + i);
            if (it == bytes_.end()) return false;
            o[i] = it->second;
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) bytes_[address + i] = p[i];
        return true;
    }
    template <typename T>
    void Put(std::uint64_t address, T value) { Write(address, &value, sizeof value); }
    void Forget(std::uint64_t address) { bytes_.erase(address); }

private:
    std::map<std::uint64_t, std::uint8_t> bytes_;
};

FakeGuest Boss() {
    FakeGuest g;
    g.Put<std::uint32_t>(kActor + kRequests, 0);
    g.Put<std::uint32_t>(kActor + kFlags4a8, 0x00800000);
    g.Put<std::uint64_t>(kActor + kTable, kTableAt);
    g.Put<std::uint64_t>(kTableAt + kTableLink, kLink);
    g.Put<std::uint64_t>(kTableAt + kTableAs, kAs);
    g.Put<std::uint64_t>(kAs + kAsStep, kInner);
    g.Put<std::uint64_t>(kInner + kAsStep, kController);
    g.Put<std::uint32_t>(kLink + kLinkFlags, kLinkHasSlots);
    g.Put<std::uint64_t>(kLink + kLinkXlink, kXlinkAt);
    g.Put<std::uint32_t>(kXlinkAt + kXlinkStopped, 0);
    return g;
}

// The game's side as its code reads: a play sets bit 5 when the name changes, the animation step clears it, the feed
// hands a slot with the bit to the effect user, whose loop runs while the action is Inhale or Inhale_Loop.
struct Game {
    std::string name = "Wait", action = "Wait";
    std::uint32_t slot = 0;
    void Play(const std::string& n) {
        if (n != name) slot |= 0x20u;
        name = n;
    }
    void Feed() {
        if ((slot & 0x20u) != 0) action = name;
    }
    void Frame(const std::string& ai = {}) {
        slot &= ~0xb0u;            // 0x2afca0
        if (!ai.empty()) Play(ai);  // 0xcb9c0
        Feed();                    // 0x2a07a0
    }
    bool Wind() const { return action == "Inhale" || action == "Inhale_Loop"; }
};

// One play of the Mover between two frames, then the next frame.
void MoverPlays(Game& game, FakeGuest& guest, AfterPlay& after, const std::string& name) {
    game.Play(name);
    after.Played(kActor, false);
    if (const auto c = after.Take(guest, kMain)) {
        CHECK(c->function == kMain + 0x2a5750);
        CHECK(c->x[0] == kLink);
        CHECK(c->x[1] == kController);
        CHECK(c->x[2] == 0);
        game.Feed();
    }
    game.Frame();
}

} // namespace

TEST_CASE("fix-king-dodongo-inhale-fx-0152: the copy's inhale wind starts with the owner's inhale and ends with it") {
    Game owner;
    owner.Frame("Inhale");
    CHECK(owner.Wind());  // his own AI's play falls inside the frame

    Game bare;  // the play alone, between two frames: what the copy had
    bare.Play("Inhale");
    bare.Frame();
    CHECK_FALSE(bare.Wind());

    Game copy;
    FakeGuest guest = Boss();
    AfterPlay after;
    MoverPlays(copy, guest, after, "Inhale_Start");
    CHECK_FALSE(copy.Wind());
    MoverPlays(copy, guest, after, "Inhale");
    CHECK(copy.Wind());
    MoverPlays(copy, guest, after, "Inhale_Loop");
    CHECK(copy.Wind());
    MoverPlays(copy, guest, after, "BombEat");
    CHECK_FALSE(copy.Wind());
    CHECK(after.Fed() == 4);
    // The owner left while he inhaled: the copy is ours, its own AI's next play ends the wind.
    MoverPlays(copy, guest, after, "Inhale");
    copy.Frame("Inhale_End");
    CHECK_FALSE(copy.Wind());
}

TEST_CASE("fix-king-dodongo-inhale-fx-0152: one feed per play, none after a dropped or aliased one") {
    FakeGuest guest = Boss();
    AfterPlay after;
    CHECK_FALSE(after.Take(guest, kMain).has_value());
    after.Played(kActor, false);
    CHECK(after.Take(guest, kMain).has_value());
    CHECK_FALSE(after.Take(guest, kMain).has_value());
    after.Played(kActor, false);
    after.Drop();
    CHECK_FALSE(after.Take(guest, kMain).has_value());
    after.Played(kActor, true);
    CHECK_FALSE(after.Take(guest, kMain).has_value());
    CHECK(after.Fed() == 1);
    CHECK(after.NotFed() == 0);
}

TEST_CASE("fix-king-dodongo-inhale-fx-0152: no feed where the game makes none") {
    const auto fed = [](auto change) {
        FakeGuest g = Boss();
        change(g);
        return FeedCall(g, kMain, kActor).has_value();
    };
    CHECK(fed([](FakeGuest&) {}));
    CHECK(fed([](FakeGuest& g) { g.Put<std::uint32_t>(kActor + kRequests, 0x28000); }));  // a detail tier only
    for (const std::uint32_t bit : {0x1u, 0x2u, 0x4u, 0x40u, 0x80u, 0x400u}) {
        CHECK_FALSE(fed([bit](FakeGuest& g) { g.Put<std::uint32_t>(kActor + kRequests, bit); }));
    }
    CHECK_FALSE(fed([](FakeGuest& g) { g.Put<std::uint32_t>(kActor + kFlags4a8, kBoneBound); }));
    CHECK_FALSE(fed([](FakeGuest& g) { g.Put<std::uint32_t>(kLink + kLinkFlags, 0); }));
    CHECK_FALSE(fed([](FakeGuest& g) { g.Put<std::uint32_t>(kLink + kLinkFlags, kLinkHasSlots | kLinkOff); }));
    CHECK_FALSE(fed([](FakeGuest& g) { g.Put<std::uint32_t>(kXlinkAt + kXlinkStopped, 1); }));
    CHECK_FALSE(fed([](FakeGuest& g) { g.Put<std::uint64_t>(kTableAt + kTableLink, 0); }));
    CHECK_FALSE(fed([](FakeGuest& g) { g.Put<std::uint64_t>(kTableAt + kTableAs, 0); }));
    CHECK_FALSE(fed([](FakeGuest& g) { g.Forget(kLink + kLinkXlink); }));
    FakeGuest g = Boss();
    CHECK_FALSE(FeedCall(g, 0, kActor).has_value());
    CHECK_FALSE(FeedCall(g, kMain, 0).has_value());
}
