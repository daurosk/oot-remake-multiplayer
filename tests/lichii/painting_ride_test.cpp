// SPDX-License-Identifier: GPL-3.0-or-later
// fix-phantom-ride-handover-0152: Phantom Ganon made ours in his painting ride (coop_painting_ride.h).
#include <doctest/doctest.h>

#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <vector>

#include "coop_painting_ride.h"

using namespace CoopPaintingRide;

namespace {

constexpr std::uint64_t kGanon = 0x1000000;
constexpr std::uint64_t kCustomAt = 0x1800000;
constexpr std::uint64_t kPerformer = 0x2000000;
constexpr std::uint64_t kImitation = 0x3000000;

class FakeGuest : public CoopPuppet::Guest {
public:
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes.find(address + i);
            o[i] = it == bytes.end() ? 0 : it->second;
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* b = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) {
            bytes[address + i] = b[i];
        }
        return true;
    }
    template <typename T>
    void Put(std::uint64_t address, T value) {
        Write(address, &value, sizeof value);
    }
    template <typename T>
    T Get(std::uint64_t address) {
        T v{};
        Read(address, &v, sizeof v);
        return v;
    }
    // [[[actor + 0x270]] + 0x10] and one group of it: another key first, then `key`.
    std::uint64_t Board(std::uint64_t actor, std::string_view key, std::uint64_t names, std::uint64_t size) {
        const std::uint64_t bb = actor + 0x10000;
        Put<std::uint64_t>(actor + 0x270, bb + 0x1000);
        Put<std::uint64_t>(bb + 0x1000, bb + 0x1100);
        Put<std::uint64_t>(bb + 0x1110, bb);
        Put<std::int32_t>(bb + names, 2);
        Put<std::uint64_t>(bb + names + 8, bb + 0x2000);
        Put<std::int32_t>(bb + names + 0x10, 2);
        Put<std::uint64_t>(bb + names + 0x18, bb + 0x3000);
        const std::string first = "Another";
        const std::string second(key);
        Put<std::uint64_t>(bb + 0x2000, bb + 0x4000);
        Put<std::uint64_t>(bb + 0x2008, bb + 0x4100);
        Write(bb + 0x4000, first.c_str(), first.size() + 1);
        Write(bb + 0x4100, second.c_str(), second.size() + 1);
        return bb + 0x3000 + size;
    }
    std::map<std::uint64_t, std::uint8_t> bytes;
};

// His game's part: the paintings as main+0x27831b0 and the painting's AI treat them.
struct Fight {
    enum class Block { none, untriggered, show_on, show_unstarted };
    FakeGuest g;
    Watch w;
    Block block = Block::none;
    std::uint64_t performer = 0, imitation = 0;
    bool seen_on = false;
    int picks = 0;
    std::vector<std::string> notes;

    Fight() {
        g.Put<std::uint64_t>(g.Board(kGanon, kCustomKey, kCustomNameCount, 8), kCustomAt);
        performer = g.Board(kPerformer, kPerformerFlag, 0x188, 1);
        imitation = g.Board(kImitation, kPerformerFlag, 0x188, 1);
        Place(1.0f, 2.0f, 3.0f);
    }
    void Place(float x, float y, float z) {
        g.Put<float>(kCustomAt + kAppearPos, x);
        g.Put<float>(kCustomAt + kAppearPos + 4, y);
        g.Put<float>(kCustomAt + kAppearPos + 8, z);
    }
    std::uint8_t Flags() { return g.Get<std::uint8_t>(kCustomAt + kFlags); }
    void SetFlags(std::uint8_t f) { g.Put<std::uint8_t>(kCustomAt + kFlags, f); }
    void Game() {
        std::uint8_t f = Flags();
        if ((f & kDisappear) != 0) {
            f = static_cast<std::uint8_t>(f & ~kDisappear);
            if (block == Block::untriggered) {
                block = Block::none;
            }
        }
        const bool on = g.Get<std::uint8_t>(imitation) != 0;
        seen_on = seen_on || on;
        if ((block == Block::show_on || block == Block::show_unstarted) && seen_on && !on) {
            block = Block::none;
        }
        if (block == Block::none && (f & kPickAsked) != 0) {
            f = static_cast<std::uint8_t>(f & ~kPickAsked);
            ++picks;
        }
        SetFlags(f);
    }
    void Frame(bool ours, const char* animation) {
        w.Step(g, {{kGanon, std::string(kBoss), ours, animation}},
               {{kPerformer, "Enemy_GhostPicturePerformer_PhantomGanon"},
                {kImitation, "Enemy_GhostPicturePerformer_PhantomGanonImitation"}});
        Keep();
        if (ours) {
            Game();
        }
    }
    void Keep() {
        for (std::string& n : w.TakeNotes()) {
            notes.push_back(std::move(n));
        }
    }
    // Frames until the pick (0: none in `most`).
    std::uint64_t UntilPick(std::uint64_t most, const char* animation = "Run") {
        const int before = picks;
        for (std::uint64_t i = 1; i <= most; ++i) {
            Frame(true, animation);
            if (picks != before) {
                return i;
            }
        }
        return 0;
    }
    bool Said(const char* text) const {
        return std::any_of(notes.begin(), notes.end(),
                           [text](const std::string& n) { return n.find(text) != std::string::npos; });
    }
};

}  // namespace

TEST_CASE("painting ride: made ours in it, the painting that waits for its trigger gets it") {
    Fight f;
    f.block = Fight::Block::untriggered;
    f.Frame(false, "Run");
    f.SetFlags(kPickAsked);
    CHECK(f.UntilPick(5000) == kHandedSteps);
    f.Frame(true, "Run");
    CHECK(f.Said("painting ride: made ours in it ('Run', flags 02, comes out at 1.0 2.0 3.0, performer show 0, imitation show 0)"));
    CHECK(f.Said("disappear trigger sent (1)"));
    CHECK(f.Said("the next painting is picked after 10.0 s (disappear trigger sent 1, shows ended 0)"));
    CHECK(f.g.Get<std::uint8_t>(f.imitation) == 0);
}

TEST_CASE("painting ride: a show that never ends, or never began, is ended") {
    for (const auto block : {Fight::Block::show_on, Fight::Block::show_unstarted}) {
        Fight f;
        f.block = block;
        f.g.Put<std::uint8_t>(f.imitation, block == Fight::Block::show_on ? 1 : 0);
        f.Frame(false, "RideJumpAttack_End");
        f.SetFlags(kPickAsked);
        CHECK(f.UntilPick(5000) == kHandedSteps + kShowSteps + kPulseSteps);
        CHECK(f.g.Get<std::uint8_t>(f.performer) == 0);
        CHECK(f.g.Get<std::uint8_t>(f.imitation) == 0);
        CHECK(f.Said("the painting shows are ended (1)"));
    }
}

TEST_CASE("painting ride: nothing is pushed in a ride as long as those seen going well") {
    const auto left_alone = [](bool handed, std::uint64_t seconds) {
        Fight f;
        f.block = Fight::Block::show_on;  // (the show still plays)
        f.g.Put<std::uint8_t>(f.imitation, 1);
        f.Frame(!handed, "Fly");
        f.SetFlags(kPickAsked);
        for (std::uint64_t i = 0; i < seconds * kStepsASecond; ++i) {
            f.Frame(true, "Run");
        }
        return f.Flags() == kPickAsked && f.g.Get<std::uint8_t>(f.performer) == 0 &&
               f.g.Get<std::uint8_t>(f.imitation) == 1 && !f.Said("trigger sent") && !f.Said("are ended");
    };
    CHECK(left_alone(true, 8));    // after a hand-over: 439 game frames at most
    CHECK(left_alone(false, 17));  // ours all along: 968 game frames at most
}

TEST_CASE("painting ride: both players leave in turn: the second hand-over is helped as the first") {
    Fight f;
    for (int i = 0; i < 2; ++i) {
        f.block = Fight::Block::untriggered;
        f.Frame(false, "Run");
        f.SetFlags(kPickAsked);
        CHECK(f.UntilPick(5000) == kHandedSteps);
    }
}

TEST_CASE("painting ride: a pick made in time, a copy and another move are left alone") {
    Fight f;
    f.block = Fight::Block::untriggered;
    f.SetFlags(kPickAsked);
    for (int i = 0; i < 5000; ++i) {
        f.Frame(false, "Run");  // a copy: its owner's game decides
    }
    CHECK(f.Flags() == kPickAsked);
    CHECK(f.UntilPick(5000, "First") == 0);
    CHECK_FALSE(f.Said("trigger sent"));

    Fight own;  // ours all along: not before kOwnSteps
    own.block = Fight::Block::untriggered;
    own.SetFlags(kPickAsked);
    CHECK(own.UntilPick(kOwnSteps - 1) == 0);
    CHECK(own.notes.empty());
    CHECK(own.UntilPick(5) == 1);
}

// fix-phantom-ganon-nonowner-0152: the paintings stay empty in a copy's game. A pick made between two walks never shows its
// ask (flag 02): the place and the show say it.
TEST_CASE("painting ride: a copy's line comes at each change of the pick or a show, not each walk") {
    Fight f;
    const auto frames = [&f](const char* animation) {
        for (int i = 0; i < 10; ++i) {
            f.Frame(false, animation);
        }
        return f.notes.size();
    };
    CHECK(frames("Wait") == 0);  // not in the ride
    CHECK(frames("Run") == 1);
    f.Place(4.0f, 5.0f, 6.0f);  // picked
    CHECK(frames("Run") == 2);
    f.g.Put<std::uint8_t>(f.performer, 1);  // shown
    CHECK(frames("Run") == 3);
    CHECK(f.Said("painting ride: a copy ('Run', flags 00, comes out at 4.0 5.0 6.0, performer show 1, imitation show 0)"));
    f.SetFlags(kPickAsked);
    CHECK(frames("Run") == 4);
    CHECK(f.Flags() == kPickAsked);  // read only
    for (int i = 0; i < 2 * kCopyLines; ++i) {  // never a flood
        f.Place(static_cast<float>(i), 0.0f, 0.0f);
        f.Frame(false, "Run");
    }
    CHECK(f.notes.size() == static_cast<std::size_t>(kCopyLines));
}

TEST_CASE("painting ride: picked, but the painting never gives its notice") {
    Fight f;
    f.Frame(false, "Run");
    f.SetFlags(kPickAsked);
    REQUIRE(f.UntilPick(5) == 1);
    for (std::uint64_t i = 0; i + 1 < kNoticeSteps; ++i) {
        f.Frame(true, "Run");
    }
    CHECK(f.Flags() == 0);
    f.Frame(true, "Run");
    CHECK(f.Flags() == kAppearNotice);
    f.Frame(true, "Appear");
    CHECK(f.Said("painting ride: over, "));

    Fight none;  // no place to come out at: never given
    none.Place(std::numeric_limits<float>::quiet_NaN(), 0.0f, 0.0f);
    none.Frame(false, "Run");
    none.SetFlags(kPickAsked);
    for (std::uint64_t i = 0; i < 2 * kNoticeSteps; ++i) {
        none.Frame(true, "Run");
    }
    CHECK(none.Flags() == 0);
    CHECK(none.Said("NO PLACE to come out at"));
}

TEST_CASE("painting ride: the session ends in it: helped with no session, then nothing more is done") {
    Fight f;
    f.block = Fight::Block::untriggered;
    f.Frame(false, "Run");
    const auto there = [](std::uint64_t, std::string_view) { return true; };
    const auto alone = [&](int frames) {
        for (int i = 0; i < frames; ++i) {
            f.w.StepAlone(f.g, there);
            f.Keep();
            f.Game();
        }
    };
    alone(30);  // (his AI chooses again first)
    f.SetFlags(kPickAsked);
    alone(static_cast<int>(kHandedSteps) + 1);
    CHECK(f.picks == 1);
    f.block = Fight::Block::untriggered;
    f.SetFlags(kPickAsked);
    alone(5000);
    CHECK(f.Flags() == kPickAsked);

    Fight gone;  // the boss is gone: nothing read or written at its address
    gone.block = Fight::Block::untriggered;
    gone.Frame(false, "Run");
    gone.SetFlags(kPickAsked);
    for (int i = 0; i < 5000; ++i) {
        gone.w.StepAlone(gone.g, [](std::uint64_t, std::string_view) { return false; });
    }
    CHECK(gone.Flags() == kPickAsked);
}
