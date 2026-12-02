// SPDX-License-Identifier: GPL-3.0-or-later
//
// Native puppets phase 3: lifting another player, the rules (coop_lift_player.h,
// docs/native-puppets.md "Lifting another player").
#include <doctest/doctest.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <functional>
#include <string>
#include <vector>

#include "coop_carried_pose.h"
#include "coop_lift_player.h"
#include "coop_puppet.h"

namespace proto = coop::protocol;
using namespace CoopLiftPlayer;

namespace {

constexpr std::uint64_t kFrame = 16'667;
const Vec3 kLink{0.0f, 0.0f, 0.0f};

// A young (child) player's copy unless said otherwise: only those are ever lifted.
// `left`: the director left it to the game (LiftYield; round 6: only such a copy is asked for).
CopyView Copy(std::uint8_t number, Vec3 drawn, std::optional<Vec3> game, bool young = true, bool left = true) {
    return CopyView{number, drawn, game, young, left, std::nullopt};
}

// A copy the game lifted onto our Link's hands: drawn on the floor beside us, raised 0.9 m by the game.
CopyView Lifted(std::uint8_t number = 2) {
    return Copy(number, {0.5f, 0.0f, 0.0f}, Vec3{0.3f, 0.9f, 0.0f});
}

// A lifter whose own Link plays a lift.
Lifter Lifting() {
    Lifter l;
    l.SetOurLinkLifts(true);
    return l;
}

Local Here(std::uint8_t self = 2) {
    Local l;
    l.self = self;
    l.our_link = Vec3{10.0f, 0.0f, 10.0f};
    l.young = true;
    return l;
}

}  // namespace

TEST_CASE("lift player: a copy the game raises beside our Link is asked for once, after two frames") {
    Lifter lifter = Lifting();
    std::uint64_t now = 1'000'000;
    // Standing beside it, drawn where the samples say: nothing.
    CHECK_FALSE(lifter.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.5f, 0, 0})}, now).ask);
    // Raised one frame: not yet (a bump, a step).
    CHECK_FALSE(lifter.Frame(kLink, {Lifted()}, now += kFrame).ask);
    const auto out = lifter.Frame(kLink, {Lifted()}, now += kFrame);
    REQUIRE(out.ask);
    CHECK(*out.ask == proto::LiftAsk{proto::kPlayerSelf, 2, 1});  // lift-hot-model: the first lift is number 1
    CHECK(lifter.Held() == 2);
    CHECK(lifter.Now() == Lifter::State::asking);
    // Waiting: no second ask, no place before the yes.
    const auto wait = lifter.Frame(kLink, {Lifted()}, now += kFrame);
    CHECK_FALSE(wait.ask);
    CHECK_FALSE(wait.place);
}

TEST_CASE("lift player: a raised copy out of our reach, or standing on it, is not a lift") {
    Lifter lifter = Lifting();
    std::uint64_t now = 0;
    // Raised but 5 m away (another thing moved it): no.
    for (int i = 0; i < 5; ++i) {
        CHECK_FALSE(lifter.Frame(kLink, {Copy(2, {5, 0, 0}, Vec3{5, 1, 0})}, now += kFrame).ask);
    }
    // Pushed along the floor (phase 1 body) while our Link's own verbs do not lift: no (round 5: a move of any
    // direction counts only during our Link's own lift).
    lifter.SetOurLift(OurLift::none);
    for (int i = 0; i < 5; ++i) {
        CHECK_FALSE(lifter.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.9f, 0, 0})}, now += kFrame).ask);
    }
    CHECK(lifter.Held() == 0);
}

TEST_CASE("lift player: taken, carried, thrown, flying until at rest, then one landed place") {
    Lifter lifter = Lifting();
    std::uint64_t now = 0;
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    REQUIRE(lifter.Frame(kLink, {Lifted()}, now += kFrame).ask);
    lifter.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 0}, now);
    CHECK(lifter.Now() == Lifter::State::holding);
    // Carried: each frame's place as the game has it, held. Walking and turning keep it in our hands.
    auto out = lifter.Frame(kLink, {Lifted()}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::held);
    CHECK(out.place->lifted == 2);
    CHECK(out.place->position == Vec3{0.3f, 0.9f, 0.0f});
    const Vec3 walked{3.0f, 0.0f, 0.0f};
    out = lifter.Frame(walked, {Copy(2, {0.5f, 0, 0}, Vec3{2.7f, 0.9f, 0.0f})}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::held);
    out = lifter.Frame(walked, {Copy(2, {0.5f, 0, 0}, Vec3{3.0f, 0.9f, 0.3f})}, now += kFrame);  // turned
    CHECK(out.place->phase == proto::LiftPhase::held);
    // Thrown: 1.5 m out in one frame: flying, places go on.
    out = lifter.Frame(walked, {Copy(2, {0.5f, 0, 0}, Vec3{3.0f, 1.2f, 1.8f})}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::flying);
    CHECK(lifter.Held() == 2);
    Vec3 at{3.0f, 0.4f, 4.0f};
    out = lifter.Frame(walked, {Copy(2, {0.5f, 0, 0}, at)}, now += kFrame);
    CHECK(out.place->phase == proto::LiftPhase::flying);
    // At rest for kRestFrames frames: one landed place, and the director places it again.
    int landed = 0;
    for (int i = 0; i < kRestFrames + 2; ++i) {
        out = lifter.Frame(walked, {Copy(2, {0.5f, 0, 0}, at)}, now += kFrame);
        if (out.place && out.place->phase == proto::LiftPhase::landed) {
            ++landed;
            CHECK(out.place->position == at);
        }
    }
    CHECK(landed == 1);
    CHECK(lifter.Held() == 0);
}

TEST_CASE("lift player: set down (lower than carried) is a flight too, and a flight ends by kFlightMaxUs") {
    Lifter lifter = Lifting();
    std::uint64_t now = 0;
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    lifter.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 0}, now);
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    auto out = lifter.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.6f, 0.1f, 0.0f})}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::flying);
    // Never quite still (a slope): ends anyway.
    bool landed = false;
    for (int i = 0; i < 200 && !landed; ++i) {
        const float x = 0.6f + 0.05f * static_cast<float>(i);
        out = lifter.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{x, 0.1f, 0.0f})}, now += kFrame);
        landed = out.place && out.place->phase == proto::LiftPhase::landed;
    }
    CHECK(landed);
    CHECK(now <= 4 * kFrame + kFlightMaxUs + 2 * kFrame);
}

TEST_CASE("lift player: refused or unanswered, the copy is let go and not asked again until it is down") {
    Lifter lifter = Lifting();
    std::uint64_t now = 0;
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    lifter.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::event, 0}, now);
    CHECK(lifter.Held() == 0);
    CHECK(lifter.LastRefusal() == proto::LiftRefusal::event);
    CHECK(lifter.Blocked(2));
    // Still raised (the game's lift holds on): no ask every frame.
    for (int i = 0; i < 10; ++i) CHECK_FALSE(lifter.Frame(kLink, {Lifted()}, now += kFrame).ask);
    // Down again, then a new lift: asked.
    lifter.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.5f, 0, 0})}, now += kFrame);
    CHECK_FALSE(lifter.Blocked(2));
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    CHECK(lifter.Frame(kLink, {Lifted()}, now += kFrame).ask);
    // No answer at all: let go after kAnswerWaitUs.
    lifter.Frame(kLink, {Lifted()}, now += kAnswerWaitUs);
    CHECK(lifter.Held() == 0);
    CHECK(lifter.Blocked(2));
    // A late yes for a lift we dropped changes nothing (the lifted game frees itself: no places).
    lifter.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 0}, now);
    CHECK(lifter.Held() == 0);
}

TEST_CASE("lift player: freed by the lifted game, or the copy gone, ends the carry") {
    Lifter lifter = Lifting();
    std::uint64_t now = 0;
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    lifter.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 0}, now);
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    // Another player's answer is not this lift's.
    lifter.Answer(proto::LiftAnswer{3, 1, proto::LiftRefusal::freed, 0}, now);
    CHECK(lifter.Held() == 2);
    lifter.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::freed, 0}, now);
    CHECK(lifter.Held() == 0);
    // Gone mid-carry: the last place, landed.
    for (int i = 0; i < 20; ++i) lifter.Frame(kLink, {}, now += kFrame);  // unblocks (no copy)
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    lifter.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 0}, now);
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    // Row 402: one frame with no copy (rc7 A 9080: a carry ended at the hands) is not gone: the carry goes on.
    auto out = lifter.Frame(kLink, {}, now += kFrame);
    CHECK_FALSE(out.place);
    CHECK(lifter.Held() == 2);
    out = lifter.Frame(kLink, {Lifted()}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::held);
    // Gone kLostUs running: the last place, landed.
    const std::uint64_t gone = now + kFrame;
    for (now = gone; now - gone < kLostUs; now += kFrame) {
        CHECK_FALSE(lifter.Frame(kLink, {}, now).place);
        CHECK(lifter.Held() == 2);
    }
    out = lifter.Frame(kLink, {}, now);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::landed);
    CHECK(lifter.Held() == 0);
}

TEST_CASE("lift player: a Link down but not out is lifted and carried (row 317)") {
    const proto::LiftAsk ask{1, 2};
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    Victim v;
    Local l = Here();
    l.downed = true;  // down but not out: not `down` (dead, out, watching)
    CHECK(v.Ask(ask, l, close_by, 0).refusal == proto::LiftRefusal::none);
    CHECK(v.By() == 1);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {10.5f, 1.0f, 10.0f}, 0, {}, {}}, kFrame);
    const auto s = v.Frame(l, kFrame);
    CHECK_FALSE(s.freed);
    CHECK(s.input_off);
    CHECK(v.Carried());
}

TEST_CASE("lift player: the lifted game decides (event, down, busy, far, lifting someone)") {
    const proto::LiftAsk ask{1, 2};
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    {
        Victim v;
        Local l = Here();
        l.event = true;
        CHECK(v.Ask(ask, l, close_by, 0).refusal == proto::LiftRefusal::event);
        CHECK(v.By() == 0);
    }
    {
        Victim v;
        Local l = Here();
        l.down = true;
        CHECK(v.Ask(ask, l, close_by, 0).refusal == proto::LiftRefusal::down);
    }
    {
        Victim v;
        Local l = Here();
        l.lifting = true;
        CHECK(v.Ask(ask, l, close_by, 0).refusal == proto::LiftRefusal::busy);
    }
    {
        Victim v;
        CHECK(v.Ask(ask, Here(), Vec3{20, 0, 10}, 0).refusal == proto::LiftRefusal::too_far);
    }
    {
        Victim v;
        Local l = Here();
        l.our_link.reset();  // no Link read: a load
        CHECK(v.Ask(ask, l, close_by, 0).refusal == proto::LiftRefusal::event);
    }
    {
        Victim v;
        const auto yes = v.Ask(ask, Here(), close_by, 0);
        CHECK(yes == proto::LiftAnswer{proto::kPlayerSelf, 1, proto::LiftRefusal::none, 0});
        CHECK(v.By() == 1);
        // A second lifter while lifted: busy; the same one again: yes.
        CHECK(v.Ask(proto::LiftAsk{3, 2, 0}, Here(), close_by, 0).refusal == proto::LiftRefusal::busy);
        CHECK(v.Ask(ask, Here(), close_by, 0).refusal == proto::LiftRefusal::none);
    }
}

TEST_CASE("lift player: lifted, our Link follows the lifter's places with input off, then lands its own") {
    Victim v;
    std::uint64_t now = 0;
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 0}, Here(), Vec3{10.5f, 0.0f, 10.0f}, now).refusal == proto::LiftRefusal::none);
    // Before the first place: input off, nowhere to put it yet.
    auto s = v.Frame(Here(), now += kFrame);
    CHECK(s.input_off);
    CHECK_FALSE(s.put);
    // Another player's place is not taken.
    v.Place(proto::LiftPlace{3, 2, proto::LiftPhase::held, {9, 9, 9}, 0, {}, {}}, now);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 0, {}, {}}, now);
    s = v.Frame(Here(), now += kFrame);
    CHECK(s.input_off);
    REQUIRE(s.put);
    CHECK(*s.put == Vec3{1, 2, 3});
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::flying, {1, 3, 5}, 0, {}, {}}, now);
    s = v.Frame(Here(), now += kFrame);
    CHECK(*s.put == Vec3{1, 3, 5});
    // Landed: put there once, input back, the lift over (no freed answer: the lifter ended it).
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::landed, {1, 0, 7}, 0, {}, {}}, now);
    s = v.Frame(Here(), now += kFrame);
    CHECK(*s.put == Vec3{1, 0, 7});
    CHECK_FALSE(s.input_off);
    CHECK_FALSE(s.freed);
    CHECK(v.By() == 0);
    s = v.Frame(Here(), now += kFrame);
    CHECK_FALSE(s.put);
    CHECK_FALSE(s.input_off);
}

TEST_CASE("lift player: the lifted game frees itself (event, death, no places, held too long)") {
    const auto lifted = [](Victim& v, std::uint64_t now) {
        REQUIRE(v.Ask(proto::LiftAsk{1, 2, 0}, Here(), Vec3{10.5f, 0.0f, 10.0f}, now).refusal == proto::LiftRefusal::none);
        v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 0, {}, {}}, now);
    };
    {
        Victim v;
        lifted(v, 0);
        Local l = Here();
        l.event = true;  // a talk or a cutscene starts
        const auto s = v.Frame(l, kFrame);
        REQUIRE(s.freed);
        CHECK(*s.freed == proto::LiftAnswer{proto::kPlayerSelf, 1, proto::LiftRefusal::freed, 0});
        CHECK_FALSE(s.input_off);
        CHECK(v.By() == 0);
    }
    {
        Victim v;
        lifted(v, 0);
        Local l = Here();
        l.down = true;
        CHECK(v.Frame(l, kFrame).freed);
    }
    {
        Victim v;
        lifted(v, 0);
        CHECK_FALSE(v.Frame(Here(), kPlaceWaitUs - 1).freed);
        CHECK(v.Frame(Here(), kPlaceWaitUs).freed);  // the lifter went quiet
    }
    {
        Victim v;
        lifted(v, 0);
        std::uint64_t now = 0;
        bool freed = false;
        while (!freed && now < kMaxHeldUs + kFrame) {
            now += 100'000;
            v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 0, {}, {}}, now);
            freed = v.Frame(Here(), now).freed.has_value();
        }
        CHECK(freed);
        CHECK(now >= kMaxHeldUs);  // wriggled free
    }
}

TEST_CASE("lift player: a copy raised while our own Link does not lift (a platform, a step) is never asked for") {
    Lifter lifter;  // our Link's animation not read: no lift
    std::uint64_t now = 0;
    for (int i = 0; i < 5; ++i) {
        const auto out = lifter.Frame(kLink, {Lifted()}, now += kFrame);
        CHECK_FALSE(out.ask);
        // The probe line once per rise, not every frame.
        CHECK(out.rose_alone == (i == 0 ? 2 : 0));
    }
    lifter.SetOurLinkLifts(false);
    for (int i = 0; i < 5; ++i) {
        CHECK_FALSE(lifter.Frame(kLink, {Lifted()}, now += kFrame).ask);
    }
    CHECK(lifter.Held() == 0);
    // Down again, then our Link's own lift raises it: asked.
    CHECK(lifter.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.5f, 0, 0})}, now += kFrame).rose_alone == 0);
    lifter.SetOurLinkLifts(true);
    CHECK_FALSE(lifter.Frame(kLink, {Lifted()}, now += kFrame).ask);
    CHECK(lifter.Frame(kLink, {Lifted()}, now += kFrame).ask);
}

TEST_CASE("lift player: our Link's own lift is read from its animation name") {
    CHECK_FALSE(OurLinkLifts(std::nullopt));
    CHECK_FALSE(OurLinkLifts(std::string_view("Wait")));
    CHECK_FALSE(OurLinkLifts(std::string_view("Run")));
    CHECK_FALSE(OurLinkLifts(std::string_view("")));
    CHECK(OurLinkLifts(std::string_view("Lift_Start")));
    CHECK(OurLinkLifts(std::string_view("WaitLIFT")));
    CHECK(OurLinkLifts(std::string_view("CarryRun")));
}

TEST_CASE("lift player: an ask from a lifter whose place we do not know is refused") {
    Victim v;
    CHECK(v.Ask(proto::LiftAsk{1, 2, 0}, Here(), std::nullopt, 0).refusal == proto::LiftRefusal::too_far);
    CHECK(v.By() == 0);
    CHECK_FALSE(v.Frame(Here(), kFrame).input_off);
}

TEST_CASE("lift player: input off holds only while the lift's frame renews it") {
    CHECK_FALSE(InputOffFresh(0, 1'000'000));
    CHECK(InputOffFresh(1'000'000, 1'000'000));
    CHECK(InputOffFresh(1'000'000, 1'000'000 + kInputOffStaleUs));
    CHECK_FALSE(InputOffFresh(1'000'000, 1'000'001 + kInputOffStaleUs));
    CHECK(InputOffFresh(2'000'000, 1'000'000));  // a stamp from a later read: still fresh
}

// Owner rule (2026-11-19): only a YOUNG Link is lifted, carried as Ruto; any lifter age.

TEST_CASE("lift player: an adult's copy (or one whose age is not known) is never asked for, and logs nothing") {
    Lifter lifter = Lifting();
    std::uint64_t now = 0;
    for (int i = 0; i < 10; ++i) {
        const CopyView adult = Copy(2, {0.5f, 0.0f, 0.0f}, Vec3{0.3f, 0.9f, 0.0f}, false);
        const auto out = lifter.Frame(kLink, {adult}, now += kFrame);
        CHECK_FALSE(out.ask);
        CHECK_FALSE(out.place);
        CHECK(out.rose_alone == 0);  // no probe line either: nothing happens at all
    }
    CHECK(lifter.Held() == 0);
    // Not our own lift either: still no line for an adult.
    Lifter idle;
    CHECK(idle.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.3f, 0.9f, 0.0f}, false)}, kFrame).rose_alone == 0);
    // The same player young again (the age is re-read every frame): asked as usual.
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    CHECK(lifter.Frame(kLink, {Lifted()}, now += kFrame).ask);
}

TEST_CASE("lift player: an adult lifter lifts a young Link (the lifter's age is never a reason)") {
    // The rules have no lifter age at all: our Link (adult or young) asks for a young copy and the young
    // lifted game says yes, whatever the lifter's age.
    Lifter adult_lifter = Lifting();
    std::uint64_t now = 0;
    adult_lifter.Frame(kLink, {Lifted()}, now += kFrame);
    const auto out = adult_lifter.Frame(kLink, {Lifted()}, now += kFrame);
    REQUIRE(out.ask);
    proto::LiftAsk relayed = *out.ask;
    relayed.player_number = 1;  // the server writes the lifter in
    Victim young;
    const auto answer = young.Ask(relayed, Here(2), Vec3{10.5f, 0.0f, 10.0f}, now);
    CHECK(answer.refusal == proto::LiftRefusal::none);
    CHECK(young.Carried());
}

TEST_CASE("lift player: the copy grows up while asked or carried: the lift ends with a landed place") {
    Lifter lifter = Lifting();
    std::uint64_t now = 0;
    // Asking, then the copy is adult: dropped without waiting for the answer.
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    REQUIRE(lifter.Frame(kLink, {Lifted()}, now += kFrame).ask);
    lifter.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.3f, 0.9f, 0.0f}, false)}, now += kFrame);
    CHECK(lifter.Held() == 0);
    // Carried, then adult: one landed place where we last had it, then let go.
    Lifter carry = Lifting();
    carry.Frame(kLink, {Lifted()}, now += kFrame);
    REQUIRE(carry.Frame(kLink, {Lifted()}, now += kFrame).ask);
    carry.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 0}, now);
    REQUIRE(carry.Frame(kLink, {Lifted()}, now += kFrame).place);
    // Row 402: not young for kLostUs running (one frame's word is not enough).
    const std::uint64_t grown = now + kFrame;
    for (now = grown; now - grown < kLostUs; now += kFrame) {
        CHECK_FALSE(carry.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.3f, 0.9f, 0.0f}, false)}, now).place);
    }
    const auto out = carry.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.3f, 0.9f, 0.0f}, false)}, now);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::landed);
    CHECK(out.place->position == Vec3{0.3f, 0.9f, 0.0f});
    CHECK(carry.Held() == 0);
    // Flying when it grows up: the same.
    Lifter fly = Lifting();
    fly.Frame(kLink, {Lifted()}, now += kFrame);
    fly.Frame(kLink, {Lifted()}, now += kFrame);
    fly.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 0}, now);
    fly.Frame(kLink, {Lifted()}, now += kFrame);
    REQUIRE(fly.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.3f, 1.2f, 1.8f})}, now += kFrame).place->phase ==
            proto::LiftPhase::flying);
    const std::uint64_t grown_flying = now + kFrame;
    for (now = grown_flying; now - grown_flying < kLostUs; now += kFrame) {
        CHECK_FALSE(fly.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.3f, 1.0f, 2.5f}, false)}, now).place);
    }
    const auto f = fly.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.3f, 1.0f, 2.5f}, false)}, now);
    REQUIRE(f.place);
    CHECK(f.place->phase == proto::LiftPhase::landed);
    CHECK(fly.Held() == 0);
}

TEST_CASE("lift player: the lifted game refuses when its own Link is adult or its age not read (not_young)") {
    Victim v;
    Local adult = Here(2);
    adult.young = false;
    const auto a = v.Ask(proto::LiftAsk{1, 2, 0}, adult, Vec3{10.5f, 0.0f, 10.0f}, 0);
    CHECK(a.refusal == proto::LiftRefusal::not_young);
    CHECK(a.lifter == 1);
    CHECK_FALSE(v.Carried());
    CHECK_FALSE(v.Frame(adult, kFrame).input_off);  // nothing taken: input stays ours
    // Age changed while the ask was on its way (asked as child, adult when it lands): the answer is the game's now.
    Victim w;
    Local grown = Here(2);
    grown.young = false;
    CHECK(w.Ask(proto::LiftAsk{1, 2, 0}, grown, Vec3{10.5f, 0.0f, 10.0f}, 0).refusal == proto::LiftRefusal::not_young);
    // Young: yes.
    CHECK(w.Ask(proto::LiftAsk{1, 2, 0}, Here(2), Vec3{10.5f, 0.0f, 10.0f}, 0).refusal == proto::LiftRefusal::none);
}

TEST_CASE("lift player: grown up while lifted, the lifted game frees itself (not_young) and its Link is its own") {
    Victim v;
    std::uint64_t now = 0;
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 0}, Here(2), Vec3{10.5f, 0.0f, 10.0f}, now).refusal == proto::LiftRefusal::none);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, Vec3{10.3f, 0.9f, 10.0f}, 0, {}, {}}, now += kFrame);
    CHECK(v.Frame(Here(2), now).input_off);
    CHECK(v.Carried());
    Local grown = Here(2);
    grown.young = false;
    const auto step = v.Frame(grown, now += kFrame);
    REQUIRE(step.freed);
    CHECK(step.freed->refusal == proto::LiftRefusal::not_young);
    CHECK(step.freed->lifter == 1);
    CHECK_FALSE(step.input_off);  // input back: our Link falls and lands by its own controller
    CHECK_FALSE(step.put);        // and is not put anywhere by us
    CHECK_FALSE(v.Carried());
    // Places that still come are ignored.
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, Vec3{10.3f, 0.9f, 10.0f}, 0, {}, {}}, now += kFrame);
    CHECK_FALSE(v.Frame(grown, now).put);
}

TEST_CASE("lift player: carried as Ruto: Link's own Ruto carry counts as a lift, and the carried pose") {
    CHECK(OurLinkLifts(std::string_view("Lift_Up_Ruto")));
    CHECK(OurLinkLifts(std::string_view("Lift_Ready_Ruto")));
    CHECK(OurLinkLifts(std::string_view("Pose_Ruto")));
    CHECK(OurLinkLifts(std::string_view("Pose_Ruto_Run")));
    CHECK_FALSE(OurLinkLifts(std::string_view("Pose_Bow")));
    const auto pose = CarriedAnimation();
    CHECK(pose.name == "Eaten");
    CHECK(pose.frame == 0.0f);
    CHECK(pose.rate == 1.0f);  // the copy loops Ruto's Act_LiftRest_Wait, not frame 0 held
}

TEST_CASE("lift player: row 312, a lifted player mashing breaks free, a held button or slow presses do not") {
    const auto lifted = [](Victim& v, std::uint64_t now) {
        REQUIRE(v.Ask(proto::LiftAsk{1, 2, 0}, Here(), Vec3{10.5f, 0.0f, 10.0f}, now).refusal == proto::LiftRefusal::none);
        v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 0, {}, {}}, now);
    };
    CHECK(NewPresses(0, 0b11) == 2);
    CHECK(NewPresses(0b01, 0b11) == 1);
    CHECK(NewPresses(0b11, 0b11) == 0);  // held: no new press
    CHECK(NewPresses(0b11, 0) == 0);     // let go: no press
    {
        // Mashing: one press every 100 ms (10 a second against the drain of 2) frees in about 1.3 s, not before
        // kStruggleFull presses.
        Victim v;
        lifted(v, 0);
        std::uint64_t now = 0;
        int presses = 0;
        Victim::Step s;
        while (!s.freed && now < 10'000'000) {
            now += 100'000;
            v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 0, {}, {}}, now);
            v.Struggle(1, now);
            ++presses;
            s = v.Frame(Here(), now);
        }
        REQUIRE(s.freed);
        CHECK(s.struggled);
        CHECK(*s.freed == proto::LiftAnswer{proto::kPlayerSelf, 1, proto::LiftRefusal::freed, 0});
        CHECK_FALSE(s.input_off);
        CHECK(presses >= static_cast<int>(kStruggleFull));
        CHECK(now < kMaxHeldUs);
        CHECK(v.By() == 0);
        // Freed by a struggle: no new lift (from anyone) for kFreeGraceUs, then yes again.
        CHECK(v.Ask(proto::LiftAsk{1, 2, 0}, Here(), Vec3{10.5f, 0.0f, 10.0f}, now + 1).refusal ==
              proto::LiftRefusal::busy);
        CHECK(v.Ask(proto::LiftAsk{3, 2, 0}, Here(), Vec3{10.5f, 0.0f, 10.0f}, now + kFreeGraceUs - 1).refusal ==
              proto::LiftRefusal::busy);
        CHECK(v.Ask(proto::LiftAsk{1, 2, 0}, Here(), Vec3{10.5f, 0.0f, 10.0f}, now + kFreeGraceUs).refusal ==
              proto::LiftRefusal::none);
        CHECK(v.Meter() == 0.0f);  // a new lift starts with an empty meter
    }
    {
        // One press every 600 ms: the drain (2 a second) empties it each time; never free by struggling.
        Victim v;
        lifted(v, 0);
        bool struggled = false;
        for (std::uint64_t now = 600'000; now < 10'000'000; now += 600'000) {
            v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 0, {}, {}}, now);
            v.Struggle(1, now);
            const auto s = v.Frame(Here(), now);
            struggled = struggled || s.struggled;
        }
        CHECK_FALSE(struggled);
        CHECK(v.By() == 1);  // still held by P1
    }
    {
        // Presses before the lift, or after it ended, count for nothing.
        Victim v;
        v.Struggle(50, 0);
        lifted(v, 0);
        CHECK(v.Meter() == 0.0f);
        const auto s = v.Frame(Here(), kFrame);
        CHECK_FALSE(s.freed);
        CHECK(s.input_off);
    }
    {
        // A downed Link (row 317, carried to safety) struggles free the same way (struggle-312): mashing frees it,
        // the struggle grace holds, and it is still downed (the lift does not change it; Local is the dbno's).
        Victim v;
        Local l = Here();
        l.downed = true;
        REQUIRE(v.Ask(proto::LiftAsk{1, 2, 0}, l, Vec3{10.5f, 0.0f, 10.0f}, 0).refusal == proto::LiftRefusal::none);
        std::uint64_t now = 0;
        Victim::Step s;
        while (!s.freed && now < 10'000'000) {
            now += 100'000;
            v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 0, {}, {}}, now);
            v.Struggle(1, now);
            s = v.Frame(l, now);
        }
        REQUIRE(s.freed);
        CHECK(s.struggled);
        CHECK(now < kMaxHeldUs);
        CHECK_FALSE(v.Carried());
        CHECK(v.Ask(proto::LiftAsk{1, 2, 0}, l, Vec3{10.5f, 0.0f, 10.0f}, now + 1).refusal == proto::LiftRefusal::busy);
    }
    {
        // Other frees (an event) are not "struggled" and leave no grace.
        Victim v;
        lifted(v, 0);
        Local l = Here();
        l.event = true;
        const auto s = v.Frame(l, kFrame);
        REQUIRE(s.freed);
        CHECK_FALSE(s.struggled);
        CHECK(v.Ask(proto::LiftAsk{1, 2, 0}, Here(), Vec3{10.5f, 0.0f, 10.0f}, 2 * kFrame).refusal ==
              proto::LiftRefusal::none);
    }
}

// Row 312 (rc17n, rc17o): the game moved the copy into our Link's hands at the 'Pick Up' press and the director put
// it back the same frame. Round 5 keys the yield on our Link's own action verbs (the game's state) and on the game's
// MOVE of the copy, not on a rise or the main animation.
TEST_CASE("lift player: our Link's lift from its action verbs (the game's ActionVerb enum)") {
    CHECK(LiftOfVerbs(40, 0) == OurLift::none);         // Wait, no sub action
    CHECK(LiftOfVerbs(1, 58) == OurLift::none);         // Walk, sword sheathed
    CHECK(LiftOfVerbs(42, 0) == OurLift::picking);      // PreLift
    CHECK(LiftOfVerbs(40, 43) == OurLift::carrying);    // Wait + sub Lift: rc17o's 'Wait' while carrying
    CHECK(LiftOfVerbs(1, 43) == OurLift::carrying);     // Walk + sub Lift
    CHECK(LiftOfVerbs(46, 43) == OurLift::releasing);   // Throw
    CHECK(LiftOfVerbs(49, 43) == OurLift::releasing);   // Put
    CHECK(LiftOfVerbs(40, 26) == OurLift::releasing);   // sub LiftDrop
    CHECK(Lifts(OurLift::picking));
    CHECK(Lifts(OurLift::carrying));
    CHECK_FALSE(Lifts(OurLift::releasing));
    CHECK_FALSE(Lifts(OurLift::none));
    CHECK(LiftableCopy("CoopPuppet_Child_Red_Carry_Pvp"));  // rc17o's P66
    CHECK(LiftableCopy("CoopPuppet_Child_Blue"));
    CHECK_FALSE(LiftableCopy("CoopPuppet_Child_Red_NoLift_Pvp"));
    CHECK_FALSE(LiftableCopy("CoopPuppet_Adult_Red"));
    CHECK_FALSE(LiftableCopy("Player"));
}

TEST_CASE("lift player: rc17o standing press: the game moves the copy ACROSS into the hands, asked by the verbs") {
    Lifter l;
    l.SetOurLift(OurLift::picking);
    std::uint64_t now = 0;
    // Drawn 1 m in front; the pick-up moves it 0.9 m across and only 0.15 m up (under round 4's kRiseM).
    const CopyView across = Copy(2, {1.0f, 0, 0}, Vec3{0.1f, 0.15f, 0.0f});
    CHECK_FALSE(l.Frame(kLink, {across}, now += kFrame).ask);
    const auto out = l.Frame(kLink, {across}, now += kFrame);
    REQUIRE(out.ask);
    CHECK(out.ask->lifted == 2);
    // The same move while our Link does not lift (a push, a platform): never asked, logged once.
    Lifter idle;
    idle.SetOurLift(OurLift::none);
    CHECK(idle.Frame(kLink, {across}, now += kFrame).rose_alone == 2);
    CHECK_FALSE(idle.Frame(kLink, {across}, now += kFrame).ask);
    CHECK_FALSE(idle.Frame(kLink, {across}, now += kFrame).ask);
    // Carrying (sub Lift, main Wait: rc17o's 'Wait') counts as our lift too.
    Lifter carry;
    carry.SetOurLift(OurLift::carrying);
    carry.Frame(kLink, {across}, now += kFrame);
    CHECK(carry.Frame(kLink, {across}, now += kFrame).ask);
}

TEST_CASE("lift player: by the verbs, the carried place is taken once carrying, and the game letting go is a flight") {
    Lifter l;
    l.SetOurLift(OurLift::picking);
    std::uint64_t now = 0;
    const Vec3 floor{0.8f, 0.0f, 0.0f};
    l.Frame(kLink, {Copy(2, floor, Vec3{0.4f, 0.3f, 0.0f})}, now += kFrame);
    REQUIRE(l.Frame(kLink, {Copy(2, floor, Vec3{0.4f, 0.3f, 0.0f})}, now += kFrame).ask);
    l.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 0}, now);
    // Still picking: low in front, then raised overhead: held all along.
    auto out = l.Frame(kLink, {Copy(2, floor, Vec3{0.4f, 0.3f, 0.0f})}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::held);
    l.SetOurLift(OurLift::carrying);
    out = l.Frame(kLink, {Copy(2, floor, Vec3{0.0f, 1.0f, 0.0f})}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::held);
    // Set down (Put): only 0.4 m lower than carried, under kReleaseM: still held while Put runs ...
    l.SetOurLift(OurLift::releasing);
    out = l.Frame(kLink, {Copy(2, floor, Vec3{0.5f, 0.6f, 0.0f})}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::held);
    // ... and once our Link's lift is over (no lift verb), the copy is out of the hands: a flight until at rest.
    l.SetOurLift(OurLift::none);
    out = l.Frame(kLink, {Copy(2, floor, Vec3{0.6f, 0.0f, 0.0f})}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::flying);
    for (int i = 0; i < kRestFrames + 1 && !(out.place && out.place->phase == proto::LiftPhase::landed); ++i) {
        out = l.Frame(kLink, {Copy(2, floor, Vec3{0.6f, 0.0f, 0.0f})}, now += kFrame);
    }
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::landed);
    CHECK(l.Held() == 0);
    // Blocked until it is down AND our Link's lift is over (one press, one ask).
    CHECK(l.Blocked(2));
    l.SetOurLift(OurLift::carrying);
    l.Frame(kLink, {Copy(2, floor, floor)}, now += kFrame);
    CHECK(l.Blocked(2));
    l.SetOurLift(OurLift::none);
    l.Frame(kLink, {Copy(2, floor, floor)}, now += kFrame);
    CHECK_FALSE(l.Blocked(2));
}

TEST_CASE("lift player: the director leaves the game's own lift to the game, keyed on our Link's verbs (LiftYield)") {
    const Vec3 floor{1.0f, 0.0f, 0.0f};
    const Vec3 across{0.1f, 0.15f, 0.0f};  // rc17o standing: 'snap 1.136 m', mostly across
    const Vec3 raised{1.0f, 0.32f, 0.0f};  // rc17o downed: 'raised it 0.32 m'
    const std::optional<Vec3> ours = kLink;
    const auto picking = std::optional<OurLift>(OurLift::picking);
    const auto carrying = std::optional<OurLift>(OurLift::carrying);
    const auto none = std::optional<OurLift>(OurLift::none);
    const auto fresh = none;  // round 6: our Link carried nothing the frame before (a pick-up's start)
    SUBCASE("standing: moved across while picking up: left from the first frame until the Lifter holds it") {
        LiftYield y;
        CHECK_FALSE(y.Frame(floor, floor, ours, picking, fresh, false, false, true));  // not moved: placed
        CHECK(y.Frame(across, floor, ours, picking, fresh, false, false, true));       // the first moved frame: left
        CHECK(y.Yielding());
        Lifter l;
        l.SetOurLift(OurLift::picking);
        CHECK_FALSE(l.Frame(kLink, {Copy(2, floor, across)}, kFrame).ask);
        CHECK(y.Frame(across, floor, ours, picking, fresh, false, false, true));
        CHECK(l.Frame(kLink, {Copy(2, floor, across)}, 2 * kFrame).ask);
        CHECK_FALSE(y.Frame(across, floor, ours, picking, fresh, false, true, true));  // held: the hold leaves it
        CHECK_FALSE(y.Yielding());
    }
    SUBCASE("downed: raised 0.32 m, then the main slot says Wait while the sub slot carries: still left") {
        LiftYield y;
        CHECK(y.Frame(raised, floor, ours, picking, fresh, false, false, true));
        // rc17o's 'Wait' for well over round 4's 100 ms (and a 300 ms stall is one frame here).
        for (int i = 0; i < 60; ++i) CHECK(y.Frame(raised, floor, ours, carrying, fresh, false, false, true));
    }
    SUBCASE("moved while our Link does not lift (a push, a platform, a settle): placed, never left") {
        LiftYield y;
        CHECK_FALSE(y.Frame(across, floor, ours, none, fresh, false, false, true));
        CHECK_FALSE(y.Frame(across, floor, ours, std::optional<OurLift>(OurLift::releasing), fresh, false, false, true));
        CHECK_FALSE(y.Yielding());
    }
    SUBCASE("our Link's lift over with no hold: placed again, spent until down and the lift over") {
        LiftYield y;
        CHECK(y.Frame(across, floor, ours, picking, fresh, false, false, true));
        CHECK_FALSE(y.Frame(across, floor, ours, none, fresh, false, false, true));
        CHECK_FALSE(y.Frame(across, floor, ours, picking, fresh, false, false, true));  // spent
        CHECK_FALSE(y.Frame(floor, floor, ours, none, fresh, false, false, true));      // down, lift over
        CHECK(y.Frame(across, floor, ours, picking, fresh, false, false, true));        // a new lift
    }
    SUBCASE("never asked for (blocked, no session): placed again after kYieldMaxFrames") {
        LiftYield y;
        for (int i = 0; i < kYieldMaxFrames; ++i) CHECK(y.Frame(across, floor, ours, carrying, fresh, false, false, true));
        CHECK_FALSE(y.Frame(across, floor, ours, carrying, fresh, false, false, true));
    }
    SUBCASE("the Lifter let go (refused): put back, spent while our Link still lifts and until the copy is down") {
        LiftYield y;
        CHECK(y.Frame(across, floor, ours, picking, fresh, false, false, true));
        CHECK_FALSE(y.Frame(across, floor, ours, picking, fresh, false, true, true));
        CHECK_FALSE(y.Frame(across, floor, ours, carrying, fresh, false, false, true));  // refused: not held on
        CHECK_FALSE(y.Frame(floor, floor, ours, carrying, fresh, false, false, true));   // down, but the lift still on
        CHECK_FALSE(y.Frame(across, floor, ours, carrying, fresh, false, false, true));  // one press, one ask
        CHECK_FALSE(y.Frame(floor, floor, ours, none, fresh, false, false, true));
        CHECK(y.Frame(across, floor, ours, picking, fresh, false, false, true));
    }
    SUBCASE("out of our Link's reach, moved too little, not read, or our Link not read: never left") {
        LiftYield y;
        CHECK_FALSE(y.Frame(Vec3{5.0f, 1.1f, 0.0f}, Vec3{5.0f, 0.0f, 0.0f}, ours, picking, fresh, false, false, true));
        CHECK_FALSE(y.Frame(Vec3{1.0f, kMovedM - 0.01f, 0.0f}, floor, ours, picking, fresh, false, false, true));
        CHECK_FALSE(y.Frame(std::nullopt, floor, ours, picking, fresh, false, false, true));
        CHECK_FALSE(y.Frame(across, floor, std::nullopt, picking, fresh, false, false, true));
    }
    SUBCASE("verbs not read: the animation gate, said within kLiftLagFrames") {
        LiftYield y;
        for (int i = 0; i < kLiftLagFrames; ++i) CHECK(y.Frame(across, floor, ours, std::nullopt, fresh, false, false, true));
        CHECK(y.Frame(across, floor, ours, std::nullopt, fresh, true, false, true));
        LiftYield n;
        for (int i = 0; i < kLiftLagFrames; ++i) CHECK(n.Frame(across, floor, ours, std::nullopt, fresh, false, false, true));
        CHECK_FALSE(n.Frame(across, floor, ours, std::nullopt, fresh, false, false, true));  // never said: placed again
    }
}

TEST_CASE("lift player: round 6, our Link carries a pot while a nearby copy is moved 0.25 m in one frame: no yield, no ask") {
    const Vec3 floor{1.0f, 0.0f, 0.0f};
    const Vec3 pushed{1.0f - kMovedM, 0.0f, 0.0f};  // moved kMovedM toward our Link in one frame
    const std::optional<Vec3> ours = kLink;
    const auto carrying = std::optional<OurLift>(OurLift::carrying);
    // Standing and downed copies alike: the game's Lifter already holds the pot (sub Lift 43 the frame before).
    for (const Vec3 moved : {pushed, Vec3{1.0f, kMovedM, 0.0f}}) {
        LiftYield y;
        CHECK_FALSE(y.Frame(moved, floor, ours, carrying, carrying, false, false, true));
        CHECK_FALSE(y.Yielding());
        CHECK_FALSE(y.Frame(moved, floor, ours, carrying, carrying, false, false, true));  // pushed again
        // Letting the pot go (throw, put) the frame before is no pick-up's start either.
        CHECK_FALSE(y.Frame(moved, floor, ours, std::optional<OurLift>(OurLift::picking),
                            std::optional<OurLift>(OurLift::releasing), false, false, true));
        // The verbs of the frame before not read: no start.
        CHECK_FALSE(y.Frame(moved, floor, ours, carrying, std::nullopt, false, false, true));
        // The same move at a pick-up's start (nothing carried the frame before) is our lift.
        LiftYield start;
        CHECK(start.Frame(moved, floor, ours, std::optional<OurLift>(OurLift::picking),
                          std::optional<OurLift>(OurLift::none), false, false, true));
        LiftYield first_carry;  // the first carry frame after the pick-up
        CHECK(first_carry.Frame(moved, floor, ours, carrying, std::optional<OurLift>(OurLift::picking), false, false,
                                true));
    }
    // The Lifter: a copy the director did not leave to the game is never asked for, and said once.
    Lifter l;
    l.SetOurLift(OurLift::carrying);
    std::uint64_t now = 0;
    CHECK(l.Frame(kLink, {Copy(2, floor, pushed, true, false)}, now += kFrame).not_this == 2);
    for (int i = 0; i < 10; ++i) {
        const auto out = l.Frame(kLink, {Copy(2, floor, pushed, true, false)}, now += kFrame);
        CHECK_FALSE(out.ask);
        CHECK(out.not_this == 0);  // said once a move
    }
    CHECK(l.Held() == 0);
}

TEST_CASE("lift player: round 6, two copies near our Link: only the nearest one moved toward him is this lift") {
    const Vec3 near_floor{0.6f, 0.0f, 0.0f};
    const Vec3 far_floor{1.0f, 0.0f, 0.5f};
    const std::optional<Vec3> ours = kLink;
    const auto picking = std::optional<OurLift>(OurLift::picking);
    const auto none = std::optional<OurLift>(OurLift::none);
    CHECK(NearestCopy(near_floor, {far_floor}, kLink));
    CHECK_FALSE(NearestCopy(far_floor, {near_floor}, kLink));
    CHECK(NearestCopy(near_floor, {}, kLink));
    CHECK(NearestCopy(near_floor, {Vec3{-0.6f, 0.0f, 0.0f}}, kLink));  // a tie counts as nearest
    // Both moved in the same frame of our pick-up: the far one is not left, the near one is.
    LiftYield near_y;
    LiftYield far_y;
    CHECK(near_y.Frame(Vec3{0.3f, 0.5f, 0.0f}, near_floor, ours, picking, none, false, false,
                       NearestCopy(near_floor, {far_floor}, kLink)));
    CHECK_FALSE(far_y.Frame(Vec3{0.7f, 0.0f, 0.3f}, far_floor, ours, picking, none, false, false,
                            NearestCopy(far_floor, {near_floor}, kLink)));
    // Moved AWAY from our Link (a push), even the nearest one at a pick-up's start: not this lift.
    LiftYield away;
    CHECK_FALSE(away.Frame(Vec3{0.6f + 2 * kMovedM, 0.0f, 0.0f}, near_floor, ours, picking, none, false, false, true));
    // The Lifter asks for the one the director left to the game only.
    Lifter l;
    l.SetOurLift(OurLift::picking);
    std::uint64_t now = 0;
    const std::vector<CopyView> both{Copy(2, near_floor, Vec3{0.3f, 0.5f, 0.0f}, true, true),
                                     Copy(3, far_floor, Vec3{0.7f, 0.0f, 0.3f}, true, false)};
    const auto first = l.Frame(kLink, both, now += kFrame);
    CHECK_FALSE(first.ask);
    CHECK(first.not_this == 3);
    const auto second = l.Frame(kLink, both, now += kFrame);
    REQUIRE(second.ask);
    CHECK(second.ask->lifted == 2);
}

TEST_CASE("lift player: round 7, the game's Lifter: held id match, another thing (a pot), or none (-1)") {
    constexpr std::uint32_t kCopyId = 0x1234;
    constexpr std::uint32_t kPotId = 0x777;
    CHECK(HeldOf(GameHeld{1, kCopyId}, kCopyId) == HeldBy::this_copy);
    CHECK(HeldOf(GameHeld{1, kPotId}, kCopyId) == HeldBy::other);
    CHECK(HeldOf(GameHeld{1, held::kNoId}, kCopyId) == HeldBy::nothing);
    CHECK(HeldOf(GameHeld{0, kCopyId}, kCopyId) == HeldBy::nothing);  // state 0: holds nothing
    CHECK(HeldOf(GameHeld{1, held::kNoId}, held::kNoId) == HeldBy::nothing);

    const Vec3 floor{1.0f, 0.0f, 0.0f};
    const Vec3 across{0.1f, 0.15f, 0.0f};
    const std::optional<Vec3> ours = kLink;
    const auto picking = std::optional<OurLift>(OurLift::picking);
    const auto carrying = std::optional<OurLift>(OurLift::carrying);
    const auto none = std::optional<OurLift>(OurLift::none);
    SUBCASE("this copy held: confirmed, left until the hold, and the Lifter asks") {
        LiftYield y;
        CHECK(y.Frame(across, floor, ours, picking, none, false, false, true, HeldBy::nothing));
        CHECK_FALSE(y.Confirmed());
        CHECK(y.Frame(across, floor, ours, carrying, picking, false, false, true, HeldBy::this_copy));
        CHECK(y.Confirmed());
        for (int i = 0; i < 30; ++i) CHECK(y.Frame(across, floor, ours, carrying, carrying, false, false, true,
                                                   HeldBy::this_copy));
        Lifter l;
        l.SetOurLift(OurLift::carrying);
        std::uint64_t now = 0;
        CopyView c = Copy(2, floor, across);
        c.held = false;  // not yet held: the Lifter waits
        CHECK_FALSE(l.Frame(kLink, {c}, now += kFrame).ask);
        CHECK_FALSE(l.Frame(kLink, {c}, now += kFrame).ask);
        c.held = true;
        CHECK(l.Frame(kLink, {c}, now += kFrame).ask);
    }
    SUBCASE("a pot held: never started, even at a pick-up's start, and another thing taken mid-yield undoes it") {
        LiftYield y;
        CHECK_FALSE(y.Frame(across, floor, ours, picking, none, false, false, true, HeldBy::other));
        LiftYield z;
        CHECK(z.Frame(across, floor, ours, picking, none, false, false, true, HeldBy::nothing));
        CHECK_FALSE(z.Frame(across, floor, ours, carrying, picking, false, false, true, HeldBy::other));
        CHECK_FALSE(z.Yielding());
        CHECK_FALSE(z.Frame(across, floor, ours, carrying, carrying, false, false, true, HeldBy::this_copy));  // spent
    }
    SUBCASE("none held (-1): left while picking up and kRiseFrames, then put back") {
        LiftYield y;
        CHECK(y.Frame(across, floor, ours, picking, none, false, false, true, HeldBy::nothing));
        for (int i = 0; i < 20; ++i) {
            CHECK(y.Frame(across, floor, ours, picking, picking, false, false, true, HeldBy::nothing));
        }
        LiftYield z;
        CHECK(z.Frame(across, floor, ours, carrying, picking, false, false, true, HeldBy::nothing));
        for (int i = 1; i < kRiseFrames; ++i) {
            CHECK(z.Frame(across, floor, ours, carrying, carrying, false, false, true, HeldBy::nothing));
        }
        CHECK_FALSE(z.Frame(across, floor, ours, carrying, carrying, false, false, true, HeldBy::nothing));
    }
    SUBCASE("held, then the Lifter lets go (state 0, id -1): the yield ends, and the carry ends as a flight") {
        LiftYield y;
        CHECK(y.Frame(across, floor, ours, carrying, picking, false, false, true, HeldBy::this_copy));
        CHECK_FALSE(y.Frame(across, floor, ours, carrying, carrying, false, false, true, HeldBy::nothing));
        Lifter l;
        l.SetOurLift(OurLift::carrying);
        std::uint64_t now = 0;
        CopyView c = Copy(2, floor, across);
        c.held = true;
        l.Frame(kLink, {c}, now += kFrame);
        REQUIRE(l.Frame(kLink, {c}, now += kFrame).ask);
        l.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 0}, now);
        auto out = l.Frame(kLink, {c}, now += kFrame);
        REQUIRE(out.place);
        CHECK(out.place->phase == proto::LiftPhase::held);
        c.held = false;  // the game's Lifter let go, though the verbs still say carrying
        out = l.Frame(kLink, {c}, now += kFrame);
        REQUIRE(out.place);
        CHECK(out.place->phase == proto::LiftPhase::flying);
    }
}

TEST_CASE("lift player: round 8, only the slot drawing a player's liftable copy keys the lift (rc17q: no ask)") {
    // rc17q (A's log): P2's look donor 0x42 'CoopPuppet_Child_Red_Carry_Pvp' was left to the game and held by our
    // Lifter, but the fairy's own Director drew P2's Navi as slot 2 in the same frame and its record (not left,
    // nothing held, the fairy's place) replaced the donor's: the Lifter never asked.
    CHECK(LiftKeyed(0x42, false, "CoopPuppet_Child_Red_Carry_Pvp"));
    CHECK(LiftKeyed(2, false, "CoopPuppet_Child_Green"));
    CHECK_FALSE(LiftKeyed(2, false, "Dm_Npc_Navi_Look1"));          // the fairy's Director: its Navi as slot 2
    CHECK_FALSE(LiftKeyed(2, true, "CoopNative_Child_Pvp"));        // a real Player (run by the game)
    CHECK_FALSE(LiftKeyed(2, true, "CoopPuppet_Child_Green"));      // native: never, whatever its actor
    CHECK_FALSE(LiftKeyed(0x42, false, "CoopPuppet_Child_Green_NoLift_Pvp"));
    CHECK_FALSE(LiftKeyed(2, false, "CoopPuppet_Adult_Green"));
    CHECK_FALSE(LiftKeyed(0, false, "CoopPuppet_Child_Green"));     // our own Link

    const Vec3 floor{1.0f, 0.0f, 0.0f};
    const Vec3 hands{0.1f, 0.6f, 0.0f};
    Lifter l;
    l.SetOurLift(OurLift::carrying);
    std::uint64_t now = 0;
    // The fairy's record in the donor's place (what the Lifter saw in rc17q): never an ask.
    CopyView fairy = Copy(2, Vec3{0.4f, 1.0f, 0.3f}, Vec3{0.41f, 1.0f, 0.3f}, true, false);
    for (int i = 0; i < 10; ++i) CHECK_FALSE(l.Frame(kLink, {fairy}, now += kFrame).ask);
    // The donor's own record (round 8: the only one kept): asked after kRiseFrames.
    CopyView donor = Copy(2, floor, hands);
    donor.held = true;
    CHECK_FALSE(l.Frame(kLink, {donor}, now += kFrame).ask);
    const auto out = l.Frame(kLink, {donor}, now += kFrame);
    REQUIRE(out.ask);
    CHECK(out.ask->lifted == 2);
}

TEST_CASE("lift player: round 8, every skip of a copy our Link's lift is on is said once per lift") {
    const Vec3 floor{1.0f, 0.0f, 0.0f};
    const Vec3 hands{0.1f, 0.6f, 0.0f};
    std::uint64_t now = 0;
    auto Said = [&](Lifter& l, const CopyView& c) {
        const auto out = l.Frame(kLink, {c}, now += kFrame);
        CHECK_FALSE(out.ask);
        return out.skipped == c.number && out.skip_why != nullptr ? std::string(out.skip_why) : std::string();
    };
    Lifter l;
    l.SetOurLift(OurLift::carrying);
    SUBCASE("not young by its presence") {
        CopyView c = Copy(2, floor, hands, false);
        CHECK(Said(l, c).find("young") != std::string::npos);
        CHECK(Said(l, c).empty());  // once
    }
    SUBCASE("the game's place not read, not moved, out of reach") {
        CHECK(Said(l, Copy(2, floor, std::nullopt)).find("not read") != std::string::npos);
        CHECK(Said(l, Copy(2, floor, Vec3{1.05f, 0.0f, 0.0f})).find("not moved") != std::string::npos);
        CHECK(Said(l, Copy(2, Vec3{5.0f, 0.0f, 0.0f}, Vec3{3.0f, 0.0f, 0.0f})).find("reach") != std::string::npos);
    }
    SUBCASE("our Link's Lifter does not hold it") {
        CopyView c = Copy(2, floor, hands);
        c.held = false;
        CHECK(Said(l, c).find("does not hold") != std::string::npos);
        CHECK(Said(l, c).empty());
    }
    SUBCASE("not said while our Link does not lift, nor for a copy not left and not held") {
        CopyView c = Copy(2, floor, std::nullopt, true, false);
        CHECK(Said(l, c).empty());
        Lifter idle;
        idle.SetOurLift(OurLift::none);
        CHECK(Said(idle, Copy(2, floor, std::nullopt)).empty());
    }
    SUBCASE("said again in the next lift") {
        CopyView c = Copy(2, floor, hands, false);
        CHECK_FALSE(Said(l, c).empty());
        l.SetOurLift(OurLift::none);
        CHECK(Said(l, c).empty());
        l.SetOurLift(OurLift::picking);
        CHECK_FALSE(Said(l, c).empty());
    }
}

// lift-hot-model: Heroes of Time's carried-thing model, our player lift. Each lift has a number; a stale answer or
// place of an older lift never ends the next one; the game lets go of a held copy by its own drop.
TEST_CASE("lift-hot-model: a late 'freed' of the last lift does not end the next one") {
    Lifter lifter = Lifting();
    std::uint64_t now = 0;
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    const auto first = lifter.Frame(kLink, {Lifted()}, now += kFrame);
    REQUIRE(first.ask);
    CHECK(first.ask->lift == 1);
    CHECK(lifter.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 1}, now));
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    CHECK(lifter.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::event, 1}, now));  // lift 1 ends
    CHECK(lifter.Held() == 0);
    for (int i = 0; i < 20; ++i) lifter.Frame(kLink, {}, now += kFrame);  // down again: unblocked
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    const auto second = lifter.Frame(kLink, {Lifted()}, now += kFrame);
    REQUIRE(second.ask);
    CHECK(second.ask->lift == 2);
    CHECK(lifter.Lift() == 2);
    // Lift 1's 'freed' comes late (another channel than the places): not for this lift.
    CHECK_FALSE(lifter.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::freed, 1}, now));
    CHECK(lifter.Now() == Lifter::State::asking);
    CHECK(lifter.Held() == 2);
    // Lift 2's yes is taken; its places carry its number.
    CHECK(lifter.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 2}, now));
    CHECK(lifter.Now() == Lifter::State::holding);
    const auto out = lifter.Frame(kLink, {Lifted()}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->lift == 2);
    // A game before the number (0) still answers as before.
    CHECK(lifter.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::freed, 0}, now));
    CHECK(lifter.Held() == 0);
}

TEST_CASE("lift-hot-model: the lift count goes on over a reset (a reconnect)") {
    Lifter lifter = Lifting();
    std::uint64_t now = 0;
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    REQUIRE(lifter.Frame(kLink, {Lifted()}, now += kFrame).ask->lift == 1);
    lifter.Reset();
    lifter.SetOurLinkLifts(true);
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    const auto out = lifter.Frame(kLink, {Lifted()}, now += kFrame);
    REQUIRE(out.ask);
    CHECK(out.ask->lift == 2);
    CHECK_FALSE(lifter.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 1}, now));  // the old lift's yes
    CHECK(lifter.Now() == Lifter::State::asking);
}

TEST_CASE("lift-hot-model: the lifted game echoes the lift and takes only its places") {
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    Victim v;
    // A refusal names the asked lift too.
    Local adult = Here();
    adult.young = false;
    CHECK(v.Ask(proto::LiftAsk{1, 2, 4}, adult, close_by, 0) ==
          proto::LiftAnswer{proto::kPlayerSelf, 1, proto::LiftRefusal::not_young, 4});
    std::uint64_t now = kFrame;
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 5}, Here(), close_by, now) ==
            proto::LiftAnswer{proto::kPlayerSelf, 1, proto::LiftRefusal::none, 5});
    CHECK(v.Lift() == 5);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 5, {}, {}}, now += kFrame);
    // Lift 4's late 'landed' does not end lift 5.
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::landed, {9, 9, 9}, 4, {}, {}}, now += kFrame);
    auto s = v.Frame(Here(), now);
    REQUIRE(s.put);
    CHECK(*s.put == Vec3{1, 2, 3});
    CHECK(s.input_off);
    CHECK(v.By() == 1);
    // Freed (no place for kPlaceWaitUs): the answer names lift 5.
    s = v.Frame(Here(), now + kPlaceWaitUs);
    REQUIRE(s.freed);
    CHECK(*s.freed == proto::LiftAnswer{proto::kPlayerSelf, 1, proto::LiftRefusal::freed, 5});
    CHECK(v.Lift() == 0);
}

TEST_CASE("lift-hot-model: SameLift: 0 (a game before the number) matches any") {
    CHECK(SameLift(3, 3));
    CHECK_FALSE(SameLift(3, 4));
    CHECK(SameLift(0, 4));
    CHECK(SameLift(4, 0));
}

TEST_CASE("lift-hot-model: a held copy is let go by the game's own drop before it is placed, parked or deleted") {
    // The game's own functions (dump/main.plain, coop_lift_player.h namespace release).
    CHECK(release::kLetGo == 0x2e50d00);
    CHECK(release::kGetLifter == 0x973230);
    LetGo g;
    // Not held, or kept by the lift: nothing (the old ways).
    CHECK(g.Frame(false, false) == LetGo::Do::nothing);
    CHECK(g.Frame(true, true) == LetGo::Do::nothing);
    // Held and about to be moved: the let-go, each frame until the game let go (a pick-up takes two).
    CHECK(g.Frame(true, false) == LetGo::Do::let_go);
    CHECK(g.Frame(true, false) == LetGo::Do::let_go);
    CHECK(g.Frame(false, false) == LetGo::Do::nothing);  // the game let go: placed now
    CHECK(g.Tries() == 0);
    // A game that never lets go: kTries calls, then said once, then placed as before.
    for (int i = 0; i < release::kTries; ++i) CHECK(g.Frame(true, false) == LetGo::Do::let_go);
    CHECK(g.Frame(true, false) == LetGo::Do::gave_up);
    CHECK(g.Frame(true, false) == LetGo::Do::nothing);
    // Kept again (a new lift): counts from 0.
    CHECK(g.Frame(true, true) == LetGo::Do::nothing);
    CHECK(g.Frame(true, false) == LetGo::Do::let_go);
}

// lift-hot-model-b: a third game sees another pair's lift by the server's copies of its places and its end.
TEST_CASE("player lift: a third game's watcher starts on a held place and ends on every end path") {
    using P = proto::LiftPhase;
    const std::uint8_t self = 3;
    Watcher w;
    // Not seen from a flying or landed place alone; never a lift our own Link is in.
    w.Place(proto::LiftPlace{1, 2, P::flying, {1, 2, 3}, 4, {}, {}}, self, 0);
    w.Place(proto::LiftPlace{3, 2, P::held, {1, 2, 3}, 4, {}, {}}, self, 0);
    w.Place(proto::LiftPlace{1, 3, P::held, {1, 2, 3}, 4, {}, {}}, self, 0);
    CHECK(w.Carries().empty());
    // Held: P1 holds P2, at the last place.
    w.Place(proto::LiftPlace{1, 2, P::held, {1, 2, 3}, 4, {}, {}}, self, 0);
    REQUIRE(w.Carries().size() == 1);
    CHECK(w.HolderOf(2) == 1);
    w.Place(proto::LiftPlace{1, 2, P::flying, {4, 5, 6}, 4, {}, {}}, self, kFrame);
    CHECK(w.Carries()[0].phase == P::flying);
    CHECK(w.Carries()[0].at == Vec3{4, 5, 6});
    // An older lift's late landed place does not end this one; this lift's does (set down, throw landed).
    w.Place(proto::LiftPlace{1, 2, P::landed, {0, 0, 0}, 3, {}, {}}, self, kFrame);
    CHECK(w.HolderOf(2) == 1);
    w.Place(proto::LiftPlace{1, 2, P::landed, {0, 0, 0}, 4, {}, {}}, self, kFrame);
    CHECK(w.HolderOf(2) == 0);
    // An answer that ends it (struggled free, a drop, a revive, not young): only that lift's.
    w.Place(proto::LiftPlace{1, 2, P::held, {1, 2, 3}, 5, {}, {}}, self, 0);
    w.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 5});
    w.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::freed, 4});
    CHECK(w.HolderOf(2) == 1);
    w.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::freed, 5});
    CHECK(w.HolderOf(2) == 0);
    // No place for kPlaceWaitUs (the lifter's game let go, left or lost the connection).
    w.Place(proto::LiftPlace{1, 2, P::held, {1, 2, 3}, 6, {}, {}}, self, 0);
    w.Frame(kPlaceWaitUs - 1);
    CHECK(w.HolderOf(2) == 1);
    w.Frame(kPlaceWaitUs);
    CHECK(w.HolderOf(2) == 0);
    // Either player gone (disconnect, scene change, grown up): Forget; our own reset: Reset.
    w.Place(proto::LiftPlace{1, 2, P::held, {1, 2, 3}, 7, {}, {}}, self, 0);
    w.Place(proto::LiftPlace{4, 5, P::held, {1, 2, 3}, 1, {}, {}}, self, 0);
    w.Forget(2);
    CHECK(w.HolderOf(2) == 0);
    CHECK(w.HolderOf(5) == 4);
    w.Reset();
    CHECK(w.Carries().empty());
}

TEST_CASE("player lift: a third game's watcher keeps one lift per player") {
    using P = proto::LiftPhase;
    Watcher w;
    w.Place(proto::LiftPlace{1, 2, P::held, {1, 2, 3}, 9, {}, {}}, 0, 0);
    // An older lift's late held place is ignored; a newer lift of the same pair replaces it.
    w.Place(proto::LiftPlace{1, 2, P::held, {7, 7, 7}, 8, {}, {}}, 0, kFrame);
    CHECK(w.Carries()[0].at == Vec3{1, 2, 3});
    w.Place(proto::LiftPlace{1, 2, P::held, {8, 8, 8}, 10, {}, {}}, 0, kFrame);
    CHECK(w.Carries()[0].lift == 10);
    // P1 now holds P4: its lift of P2 ended. P4 is not also a lifter.
    w.Place(proto::LiftPlace{4, 5, P::held, {1, 2, 3}, 1, {}, {}}, 0, kFrame);
    w.Place(proto::LiftPlace{1, 4, P::held, {1, 2, 3}, 11, {}, {}}, 0, kFrame);
    CHECK(w.HolderOf(2) == 0);
    CHECK(w.HolderOf(5) == 0);
    CHECK(w.HolderOf(4) == 1);
    CHECK(w.Carries().size() == 1);
}

TEST_CASE("lift-hot-model-b step 2: a carrier's Lifter takes the donor by the game's own carry and drops it at every end") {
    using D = ThirdHold::Do;
    ThirdHold h;
    // Held carry, not held yet: bind, lift, then the link is let go the frame after (as the game's caller does).
    CHECK(h.Frame(true, false, false) == D::bind);
    CHECK(h.Bound());
    CHECK(h.Frame(true, false, false) == D::lift);
    CHECK(h.Frame(true, true, false) == D::unbind);
    CHECK_FALSE(h.Bound());
    CHECK(h.Frame(true, true, false) == D::nothing);  // held: nothing of ours
    // The carry ends (set down, thrown, freed, refused, no place, a player gone, scene, disconnect, deleted): the
    // game's own drop while it still holds the donor, capped; then nothing.
    for (int i = 0; i < release::kTries; ++i) CHECK(h.Frame(false, true, false) == D::let_go);
    CHECK(h.Frame(false, true, false) == D::gave_up);
    CHECK(h.Frame(false, true, false) == D::nothing);
    CHECK(h.Frame(false, false, false) == D::nothing);

    // A lift that never takes: kLiftTries tries, said once, then nothing until the next carry.
    ThirdHold n;
    for (int i = 0; i < third_hold::kLiftTries; ++i) {
        CHECK(n.Frame(true, false, false) == D::bind);
        CHECK(n.Frame(true, false, false) == D::lift);
        CHECK(n.Frame(true, false, false) == D::unbind);
    }
    CHECK(n.Frame(true, false, false) == D::lift_gave_up);
    CHECK(n.Frame(true, false, false) == D::nothing);
    CHECK(n.Frame(false, false, false) == D::nothing);
    CHECK(n.Frame(true, false, false) == D::bind);  // a new carry tries again

    // The carry ends between bind and lift: the bound link is let go, no lift.
    ThirdHold e;
    CHECK(e.Frame(true, false, false) == D::bind);
    CHECK(e.Frame(false, false, false) == D::unbind);
    CHECK(e.Frame(false, false, false) == D::nothing);
    // The Lifter holds something else (a pot): never taken from it.
    ThirdHold o;
    CHECK(o.Frame(true, false, true) == D::nothing);
    CHECK_FALSE(o.Bound());
    // The carry ends after the lift call: the link is let go first, then the drop.
    ThirdHold l;
    CHECK(l.Frame(true, false, false) == D::bind);
    CHECK(l.Frame(true, false, false) == D::lift);
    CHECK(l.Frame(false, true, false) == D::unbind);
    CHECK(l.Frame(false, true, false) == D::let_go);
    CHECK(l.Frame(false, false, false) == D::nothing);
}

TEST_CASE("lift-hot-model-b step 2: the link gate takes a donor only when its record names it with its generation") {
    CHECK(LinkGateOk(0x1000, 0x1000, 7, 7));
    CHECK_FALSE(LinkGateOk(0x1000, 0x2000, 7, 7));       // the record is another actor's
    CHECK_FALSE(LinkGateOk(0x1000, 0x1000, 6, 7));       // an older generation
    CHECK_FALSE(LinkGateOk(0, 0, 7, 7));                 // no actor
    CHECK_FALSE(LinkGateOk(0x1000, 0x1000, 0xffffffffu, 0xffffffffu));  // a dead link's generation
    CHECK(third_hold::kLinkGeneration == 0x1ffffffffull);  // main+0x8954a0's one store at +0x10
}

TEST_CASE("lift-hot-model-b step 2 (review-c123-35): a held donor stays left to the game while its carrier gets no call, and is freed on every end") {
    using D = ThirdHold::Do;
    // A small director: the carrier slot (live real Player carrying P2) and the game's Lifter. The carrier is judged
    // only on the frames the call budget reaches it; the donor every frame: placed or deleted only when not held.
    struct Carrier {
        bool live = true;
        std::uint8_t carries = 2;
        bool last_held = false;
        ThirdHold h;
    } c;
    bool game_holds = false;
    auto judge = [&](bool want) {  // ThirdHoldCall: read the Lifter, step, keep the evidence
        const auto d = c.h.Frame(want, game_holds, false);
        if (d == D::lift) game_holds = true;
        c.last_held = game_holds;
        return d;
    };
    auto donor_free = [&] { return !CarrierHolds(c.live, c.carries, 2, c.last_held, c.h.GaveUp()); };
    CHECK(judge(true) == D::bind);
    CHECK(judge(true) == D::lift);
    CHECK(judge(true) == D::unbind);
    CHECK_FALSE(donor_free());
    // The budget goes to earlier slots for 5 frames: no call for the carrier, the Lifter still holds: never placed.
    for (int f = 0; f < 5; ++f) CHECK_FALSE(donor_free());
    // The donor is to be deleted (its player left): the carrier's want is false at its next call; the delete waits.
    for (int f = 0; f < 3; ++f) CHECK_FALSE(donor_free());  // skipped again
    CHECK(judge(false) == D::let_go);
    game_holds = false;  // the game's own drop
    CHECK_FALSE(donor_free());  // not read since: still waits (the read is the evidence)
    CHECK(judge(false) == D::nothing);
    CHECK(donor_free());
    // The let-go calls run out: the donor is no longer ours to wait for.
    Carrier g;
    g.last_held = true;
    for (int i = 0; i < release::kTries; ++i) CHECK(g.h.Frame(false, true, false) == D::let_go);
    CHECK(CarrierHolds(g.live, g.carries, 2, g.last_held, g.h.GaveUp()));
    CHECK(g.h.Frame(false, true, false) == D::gave_up);
    CHECK_FALSE(CarrierHolds(g.live, g.carries, 2, g.last_held, g.h.GaveUp()));
    // The carrier slot is deleted or no longer a live real Player, or carries another player: free.
    CHECK_FALSE(CarrierHolds(false, 2, 2, true, false));
    CHECK_FALSE(CarrierHolds(true, 3, 2, true, false));
    CHECK_FALSE(CarrierHolds(true, 0, 0, true, false));
    CHECK(CarrierHolds(true, 2, 2, true, false));
}

TEST_CASE("lift-hot-model-b (review-c123-35 nit): a carrier that goes idle without a delete starts its next carry clean") {
    using D = ThirdHold::Do;
    // A carrier mid-carry: bound cell, carries P2, its Lifter held P2's donor when last read, the gate line said.
    ThirdHold h;
    std::uint8_t carried = 2;
    bool gate_said = true;
    bool last_held = true;
    bool going = true;  // (a donor's flag; the same slot rule)
    CHECK(h.Frame(true, false, false) == D::bind);
    REQUIRE(h.Bound());
    // The actor is gone (state 7, or freed and its address reused as our Link): live -> idle, no delete path.
    // Before the fix the slot kept all of it: re-made live, it said it held P2 before its new Lifter was read,
    // and its first try was a lift on a cell never bound for the new carry.
    CHECK(CarrierHolds(true, carried, 2, last_held, h.GaveUp()));
    ForgetThirdCarry(h, carried, gate_said, last_held, going);  // the slot loop, for any slot not live
    CHECK(carried == 0);
    CHECK_FALSE(gate_said);
    CHECK_FALSE(last_held);
    CHECK_FALSE(going);
    CHECK_FALSE(h.Bound());
    CHECK_FALSE(h.GaveUp());
    CHECK(h.LetGoTries() == 0);
    // Re-made live: no hold until its own Lifter is read, and the next carry starts with a bind.
    CHECK_FALSE(CarrierHolds(true, carried, 2, last_held, h.GaveUp()));
    CHECK(h.Frame(true, false, false) == D::bind);
    CHECK(h.Frame(true, false, false) == D::lift);
    CHECK(h.Frame(true, false, false) == D::unbind);
    // A carrier that had given up its let-go is a fresh carrier too.
    ThirdHold spent;
    for (int i = 0; i <= release::kTries; ++i) spent.Frame(false, true, false);
    REQUIRE(spent.GaveUp());
    std::uint8_t c2 = 3;
    bool g2 = false, l2 = true, o2 = false;
    ForgetThirdCarry(spent, c2, g2, l2, o2);
    CHECK_FALSE(spent.GaveUp());
    CHECK(spent.Frame(false, true, false) == D::let_go);
}

TEST_CASE("lift player: row 378, the Lifter takes the copy before it moves: kept, never let go, and asked") {
    // rc17s (owner, A's log 10608-10624, B's 12973-12999): 'picking up' -> 'our Link's Lifter holds this copy' ->
    // the same frame 'still holds this copy as it is placed again: the game lets go first' -> 'carrying' -> 'no lift'.
    // The take comes before the move: LiftYield waited for kMovedM, so LetGoFirst dropped every carry.
    const Vec3 floor{0.5f, 0.0f, 0.0f};
    const std::optional<Vec3> ours = kLink;
    const auto picking = std::optional<OurLift>(OurLift::picking);
    const auto carrying = std::optional<OurLift>(OurLift::carrying);
    const auto none = std::optional<OurLift>(OurLift::none);
    SUBCASE("standing: held this copy where we drew it: the yield starts, so LetGo calls nothing") {
        LiftYield y;
        const bool kept = y.Frame(floor, floor, ours, picking, none, false, false, true, HeldBy::this_copy);
        CHECK(kept);  // old code: false (not moved), and LetGo's first frame was a drop
        LetGo g;
        CHECK(g.Frame(true, kept) == LetGo::Do::nothing);
        // Kept while the game carries it, moved or not, until the Lifter's hold (SetGameHolds) takes over.
        CHECK(y.Frame(floor, floor, ours, carrying, picking, false, false, true, HeldBy::this_copy));
        CHECK(y.Frame(Vec3{0.0f, 0.9f, 0.0f}, floor, ours, carrying, carrying, false, false, true,
                      HeldBy::this_copy));
        CHECK_FALSE(y.Frame(Vec3{0.0f, 0.9f, 0.0f}, floor, ours, carrying, carrying, false, true, true,
                            HeldBy::this_copy));  // the hold itself (asked, yes)
    }
    SUBCASE("downed: the same, the copy on the ground under our Link") {
        LiftYield y;
        CHECK(y.Frame(kLink, kLink, ours, picking, none, false, false, true, HeldBy::this_copy));
    }
    SUBCASE("still never for a copy our Link does not take, nor once the lift is spent (refused): let go") {
        LiftYield y;
        CHECK_FALSE(y.Frame(floor, floor, ours, picking, none, false, false, true, HeldBy::nothing));
        CHECK_FALSE(y.Frame(floor, floor, ours, picking, none, false, false, true, HeldBy::other));
        CHECK_FALSE(y.Frame(floor, floor, ours, none, none, false, false, true, HeldBy::this_copy));  // no lift
        LiftYield r;
        CHECK(r.Frame(floor, floor, ours, picking, none, false, false, true, HeldBy::this_copy));
        CHECK_FALSE(r.Frame(floor, floor, ours, carrying, picking, false, true, true, HeldBy::this_copy));  // held
        const bool kept = r.Frame(floor, floor, ours, carrying, carrying, false, false, true, HeldBy::this_copy);
        CHECK_FALSE(kept);  // the hold ended (refused): spent, so the game is asked to let go
        LetGo g;
        CHECK(g.Frame(true, kept) == LetGo::Do::let_go);
    }
    SUBCASE("the Lifter asks from the take, before any move") {
        Lifter l;
        l.SetOurLift(OurLift::picking);
        std::uint64_t now = 0;
        CopyView c = Copy(2, floor, floor);  // left to the game, not moved
        c.held = true;
        CHECK_FALSE(l.Frame(kLink, {c}, now += kFrame).ask);
        const auto out = l.Frame(kLink, {c}, now += kFrame);
        REQUIRE(out.ask);  // old code: never ('not moved from where we drew it')
        CHECK(out.ask->lifted == 2);
        CHECK(out.skipped == 0);
    }
}

TEST_CASE("lift-anim-0131: every carried player is shown by its carried pose, and our carrier by its own carry") {
    SUBCASE("nothing lifted: nobody") {
        CHECK(ShownOfLifts(0, 0, {}) == LiftShown{});
    }
    SUBCASE("lifter game: the copy our Lifter holds or threw (2 players, host or client)") {
        const LiftShown s = ShownOfLifts(2, 0, {});
        CHECK(s.carried == (1u << 2));
        CHECK(s.our_carrier == 0);
    }
    SUBCASE("lifted game: our carrier is shown by its donor, our own Link is no copy here") {
        const LiftShown s = ShownOfLifts(0, 3, {});
        CHECK(s.carried == 0);
        CHECK(s.our_carrier == 3);
    }
    SUBCASE("third game (3 players): every watched lift, held or thrown") {
        Watcher::Carry held, thrown;
        held.lifter = 1;
        held.lifted = 2;
        thrown.lifter = 4;
        thrown.lifted = 5;
        thrown.phase = proto::LiftPhase::flying;
        const LiftShown s = ShownOfLifts(0, 0, {held, thrown});
        CHECK(s.carried == ((1u << 2) | (1u << 5)));
        CHECK(s.our_carrier == 0);
    }
    SUBCASE("a number out of the mask's range is left out (never a shift past 31)") {
        Watcher::Carry far;
        far.lifter = 1;
        far.lifted = 40;
        CHECK(ShownOfLifts(32, 0, {far}).carried == 0);
    }
}

// lift-hold-0131 (owner 12-01, rc 6ed24e5e6: "they don't stay in hand they fall through you and teleport back"): the
// carried game's own Link fell by its controller between two LIFT_PLACEs (Fall / Slide / Land in its log). While a
// lift places it, its gravity scale is 0, renewed every frame; 1 once, at any end; a new Link actor starts at 1.
TEST_CASE("lift-hold-0131, our carried Link's gravity is held at 0 while a lift places it") {
    constexpr std::uint64_t link = 0x1000;
    // The caller's part: a call handed over and run is Given; one not made is not.
    auto run = [](CarriedGravity& g, bool lifted, std::uint64_t l, bool made = true) {
        const auto s = g.Frame(lifted, l);
        if (s && made) g.Given(*s);
        return s;
    };
    SUBCASE("not lifted: nothing called") {
        CarriedGravity g;
        CHECK_FALSE(run(g, false, link));
        CHECK_FALSE(run(g, false, link));
        CHECK_FALSE(run(g, true, 0));  // our Link not read: nothing
    }
    SUBCASE("lifted: 0 every frame, then 1 once at the end") {
        CarriedGravity g;
        for (int i = 0; i < 5; ++i) {
            const auto s = run(g, true, link);
            REQUIRE(s);
            CHECK(*s == 0.0f);
        }
        const auto back = run(g, false, link);
        REQUIRE(back);
        CHECK(*back == 1.0f);
        CHECK_FALSE(run(g, false, link));
    }
    SUBCASE("a new Link actor (a load mid-lift) starts at the game's own 1") {
        CarriedGravity g;
        REQUIRE(run(g, true, link));
        CHECK_FALSE(run(g, false, link + 0x10));  // the new actor was never given 0
        CHECK_FALSE(run(g, false, 0));
    }
    SUBCASE("a call not made leaves nothing owed") {
        CarriedGravity g;
        REQUIRE(run(g, true, link, false));
        CHECK_FALSE(run(g, false, link));  // never given 0: no 1 to put back
    }
    SUBCASE("review-b213-2: our Link not read for a while, the lift ends in that gap: 1 still goes back") {
        CarriedGravity g;
        REQUIRE(run(g, true, link));
        CHECK_FALSE(run(g, true, 0));   // the walk is stale: nothing, and nothing forgotten
        CHECK_FALSE(run(g, false, 0));  // the lift ends while not read
        const auto back = run(g, false, link);  // the same actor read again
        REQUIRE(back);
        CHECK(*back == 1.0f);
        CHECK_FALSE(run(g, false, link));
    }
    SUBCASE("review-b213-2: 0 given, then a renewal not made: the game still holds 0, so 1 goes back") {
        CarriedGravity g;
        REQUIRE(run(g, true, link));
        REQUIRE(run(g, true, link, false));
        const auto back = run(g, false, link);
        REQUIRE(back);
        CHECK(*back == 1.0f);
    }
    SUBCASE("review-b213-2: a restore not made is asked again every frame until made") {
        CarriedGravity g;
        REQUIRE(run(g, true, link));
        for (int i = 0; i < 3; ++i) {
            const auto s = run(g, false, link, false);
            REQUIRE(s);
            CHECK(*s == 1.0f);
        }
        REQUIRE(run(g, false, link));
        CHECK(g.Applied() == 1.0f);
        CHECK_FALSE(run(g, false, link));
    }
    SUBCASE("the call's pointers: vtable in main's data, function in main's text") {
        constexpr std::uint64_t main = 0x8000000;
        namespace cg = carried_gravity;
        CHECK(GravityCallOk(main, main + cg::kMainDataStart, main + 0x4c6580));
        CHECK_FALSE(GravityCallOk(0, main + cg::kMainDataStart, main + 0x4c6580));
        CHECK_FALSE(GravityCallOk(main, main + 0x100, main + 0x4c6580));               // vtable in text
        CHECK_FALSE(GravityCallOk(main, main + cg::kMainDataStart, main + cg::kMainTextEnd));  // function past text
        CHECK_FALSE(GravityCallOk(main, main + cg::kMainDataStart, main + 0x4c6582));  // unaligned
        CHECK_FALSE(GravityCallOk(main, main + cg::kMainEnd, main + 0x4c6580));
    }
}

namespace {
// A lift taken and carried overhead (verbs: picking, then carrying), for the throw cases below.
Lifter Carrying(std::uint64_t& now) {
    Lifter l;
    l.SetOurLift(OurLift::picking);
    const Vec3 floor{0.8f, 0.0f, 0.0f};
    l.Frame(kLink, {Copy(2, floor, Vec3{0.4f, 0.3f, 0.0f})}, now += kFrame);
    l.Frame(kLink, {Copy(2, floor, Vec3{0.4f, 0.3f, 0.0f})}, now += kFrame);
    l.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 0}, now);
    l.Frame(kLink, {Copy(2, floor, Vec3{0.4f, 0.3f, 0.0f})}, now += kFrame);
    l.SetOurLift(OurLift::carrying);
    l.Frame(kLink, {Copy(2, floor, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
    return l;
}
}  // namespace

TEST_CASE("lift-throw-0131: our Link's flat facing from its rotation (column 2)") {
    const auto ahead = FlatFacing({0.0f, 0.0f, 0.0f, 1.0f});
    REQUIRE(ahead);
    CHECK((*ahead)[0] == doctest::Approx(0.0f));
    CHECK((*ahead)[2] == doctest::Approx(1.0f));
    const float h = std::sqrt(0.5f);
    const auto turned = FlatFacing({0.0f, h, 0.0f, h});  // 90 degrees about up: faces +x
    REQUIRE(turned);
    CHECK((*turned)[0] == doctest::Approx(1.0f));
    CHECK((*turned)[2] == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK((*turned)[1] == 0.0f);
    CHECK_FALSE(FlatFacing({h, 0.0f, 0.0f, h}));  // facing straight down
    CHECK_FALSE(FlatFacing({std::nanf(""), 0.0f, 0.0f, 1.0f}));
}

namespace {
// The let-go of a carried copy (the game's Lifter holds nothing now), at the hands.
CopyView LetGoCopy(Vec3 at = Vec3{0.0f, 1.2f, 0.0f}) {
    auto c = Copy(2, {0.8f, 0.0f, 0.0f}, at);
    c.held = false;
    return c;
}
// Our Link (P2) lifted by P1 (lift 4), thrown from `from` at `velocity`.
Victim ThrownVictim(std::uint64_t& now, Vec3 from = Vec3{1, 2, 3}, Vec3 velocity = Vec3{6, 0, 0}) {
    Victim v;
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 4}, Here(), Vec3{10.5f, 0.0f, 10.0f}, now).refusal ==
            proto::LiftRefusal::none);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 4, {}, {}}, now);
    v.Frame(Here(), now += kFrame);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::flying, from, 4, velocity, {}}, now);
    return v;
}
}  // namespace

TEST_CASE("lift-throw-0131-2: thrown, one flying place from the hands with the game's throw velocity, then let go") {
    std::uint64_t now = 0;
    Lifter l = Carrying(now);
    REQUIRE(l.Now() == Lifter::State::holding);
    const Vec3 facing{0.6f, 0.0f, 0.8f};
    // The throw verb runs while the copy is still in the hands: held, nothing thrown yet.
    l.SetOurLift(OurLift::releasing);
    l.SetOurThrow(true, facing);
    auto out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::held);
    CHECK_FALSE(out.place->velocity);
    CHECK_FALSE(out.thrown);
    // The game lets go: one flying place at the hands with the velocity, and our lift is over (the copy follows the
    // thrown player's own samples again: Held 0, so the director places it).
    out = l.Frame(kLink, {LetGoCopy()}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::flying);
    CHECK(out.place->lifted == 2);
    CHECK(out.place->position == Vec3{0.0f, 1.2f, 0.0f});
    REQUIRE(out.place->velocity);
    CHECK((*out.place->velocity)[0] == doctest::Approx(0.6f * throw_arc::kSpeedMps));
    CHECK((*out.place->velocity)[1] == 0.0f);
    CHECK((*out.place->velocity)[2] == doctest::Approx(0.8f * throw_arc::kSpeedMps));
    REQUIRE(out.thrown);
    CHECK(out.thrown->from == out.place->position);
    CHECK(l.Held() == 0);
    CHECK(l.Now() == Lifter::State::idle);
    // No more places for that lift, wherever the copy goes; it is not asked again while it flies.
    l.SetOurLift(OurLift::none);
    l.SetOurThrow(false, facing);
    for (int i = 0; i < 30; ++i) {
        out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.1f * i, 1.0f, 0.0f})}, now += kFrame);
        CHECK_FALSE(out.place);
        CHECK_FALSE(out.ask);
    }
}

TEST_CASE("lift-throw-0131-2: a set-down or a drop by a hit is not thrown: the game's place, no velocity, as before") {
    for (const bool hit : {false, true}) {
        std::uint64_t now = 0;
        Lifter l = Carrying(now);
        l.SetOurThrow(false, Vec3{1.0f, 0.0f, 0.0f});  // Put 49, or sub LiftDrop 26: never the throw verb
        l.SetOurLift(hit ? OurLift::releasing : OurLift::none);
        const Vec3 down{0.5f, 0.0f, 0.0f};
        auto out = l.Frame(kLink, {LetGoCopy(down)}, now += kFrame);
        REQUIRE(out.place);
        CHECK(out.place->phase == proto::LiftPhase::flying);
        CHECK_FALSE(out.place->velocity);
        CHECK_FALSE(out.thrown);
        for (int i = 0; i < kRestFrames + 1 && out.place->phase != proto::LiftPhase::landed; ++i) {
            out = l.Frame(kLink, {LetGoCopy(down)}, now += kFrame);
            REQUIRE(out.place);
            CHECK_FALSE(out.place->velocity);
        }
        CHECK(out.place->phase == proto::LiftPhase::landed);
        CHECK(out.place->position == down);
    }
}

TEST_CASE("lift-throw-0131-2: the throw verb a little after the let-go still throws from the hands, late or unfaced not") {
    SUBCASE("within kLatchUs") {
        std::uint64_t now = 0;
        Lifter l = Carrying(now);
        l.SetOurLift(OurLift::none);  // released by the verbs (no lift verb)
        l.SetOurThrow(false, Vec3{0.0f, 0.0f, 1.0f});
        auto out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
        REQUIRE(out.place);
        CHECK(out.place->phase == proto::LiftPhase::flying);
        CHECK_FALSE(out.place->velocity);
        l.SetOurThrow(true, Vec3{0.0f, 0.0f, 1.0f});
        out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.1f, 0.0f})}, now += kFrame);
        REQUIRE(out.place);
        REQUIRE(out.place->velocity);
        CHECK(out.place->position == Vec3{0.0f, 1.25f, 0.0f});  // from the hands at the let-go
        CHECK((*out.place->velocity)[2] == doctest::Approx(throw_arc::kSpeedMps));
        CHECK(l.Held() == 0);
    }
    SUBCASE("too late") {
        std::uint64_t now = 0;
        Lifter l = Carrying(now);
        l.SetOurLift(OurLift::none);
        l.SetOurThrow(false, Vec3{0.0f, 0.0f, 1.0f});
        const auto c = Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f});
        l.Frame(kLink, {c}, now += kFrame);
        now += throw_arc::kLatchUs + kFrame;
        l.SetOurThrow(true, Vec3{0.0f, 0.0f, 1.0f});
        const auto out = l.Frame(kLink, {c}, now);
        CHECK_FALSE(out.thrown);
        CHECK_FALSE((out.place && out.place->velocity));
    }
    SUBCASE("our Link's facing not read") {
        std::uint64_t now = 0;
        Lifter l = Carrying(now);
        l.SetOurLift(OurLift::none);
        l.SetOurThrow(true, std::nullopt);
        const auto out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
        CHECK_FALSE(out.thrown);
        CHECK_FALSE((out.place && out.place->velocity));
    }
}

namespace {
// Our Link read back at `at` (where the game has it), otherwise as Here().
Local At(const Vec3& at) {
    Local l = Here();
    l.our_link = at;
    return l;
}
}  // namespace

namespace {
// Row 402 rc9b: the game's own move of our thrown Link, as its controller does it with the velocity given: from `at`
// along `v` for one frame, never past a wall at x = wall_x (it stops there) and never under the ground (ground(x)).
struct FakeMove {
    float wall_x = 1e9f;
    float (*ground)(float) = nullptr;
    Vec3 Step(const Vec3& at, const Vec3& v) const {
        const float dt = static_cast<float>(kFrame) / 1e6f;
        Vec3 n{at[0] + v[0] * dt, at[1] + v[1] * dt, at[2] + v[2] * dt};
        if (n[0] > wall_x) n[0] = wall_x;
        if (ground != nullptr && n[1] < ground(n[0])) n[1] = ground(n[0]);
        return n;
    }
};
}  // namespace

namespace {
// Row 412: our thrown Link as the rc9 owner log shows it on B: on the ground (a ground state: Wait/Land drive the speed
// from the stick, input off, so the given velocity moves it nowhere), and the walk's setter put, when there is one,
// lands (B 9063-9634: the hold's puts kept it at the carrier's hands' x/z the whole carry).
Vec3 GroundStateStep(const Vec3& at, const std::optional<Vec3>& put, float floor_y) {
    Vec3 n = put ? *put : at;
    if (n[1] < floor_y) n[1] = floor_y;
    return n;
}
}  // namespace

TEST_CASE("row 412 (rc9 B 9654-9658): thrown from the ground, our Link is put along the arc every frame and flies") {
    // rc9 (offline/owner-rc9): A 10763 'P2 thrown: from -117.89 98.04 58.67 at 3.43 0 5.31 m/s' (the hands); B 9654
    // our Link read at the throw -118.08 96.81 58.38 (on the floor: the carrier at 96.77, A 10775); B 9656 the velocity
    // given; B 9658 'let go ... at -117.90 96.77 58.76 (the game stopped it ...)': 0.42 m from the start. Before this
    // fix (one start put, then the velocity alone, then the stall check) this fake ends 'blocked' at the thrower.
    const float floor_y = 96.77f;
    const Vec3 hands{-117.89f, 98.04f, 58.67f};
    const Vec3 thrown_v{3.43f, 0.0f, 5.31f};
    std::uint64_t now = 0;
    Local here;
    here.self = 2;
    here.our_link = Vec3{-118.08f, floor_y, 58.38f};  // our own floor when lifted (no carrier drawn: the arc's floor)
    here.young = true;
    Victim v;
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 4}, here, Vec3{-118.0f, floor_y, 58.0f}, now).refusal ==
            proto::LiftRefusal::none);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, hands, 4, {}, {}}, now);
    v.Frame(here, now += kFrame);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::flying, hands, 4, thrown_v, {}}, now);
    const std::uint64_t start = now;
    REQUIRE(v.Thrown());
    const ThrowArc arc{Throw{hands, thrown_v}, floor_y};
    Vec3 at{-118.08f, 96.81f, 58.38f};  // B 9654: the read at the throw
    Victim::Step s;
    int frames = 0;
    float top = at[1];
    for (; frames < 200; ++frames) {
        s = v.Frame(At(at), now += kFrame);
        CHECK(s.flying);
        CHECK_FALSE(s.freed);
        if (s.released) break;
        const float secs = static_cast<float>(now - start) / 1e6f;
        REQUIRE(s.put);  // every frame, on the arc (rc9: only the first frame)
        CHECK((*s.put)[0] == doctest::Approx(arc.At(secs)[0]));
        CHECK((*s.put)[1] == doctest::Approx(arc.At(secs)[1]));
        CHECK((*s.put)[2] == doctest::Approx(arc.At(secs)[2]));
        REQUIRE(s.velocity);  // and the arc's velocity, so a Fall between two puts goes the same way
        CHECK((*s.velocity)[0] == doctest::Approx(3.43f));
        CHECK((*s.velocity)[1] == doctest::Approx(throw_flight::kUpMps - throw_flight::kGravity * secs));
        CHECK((*s.velocity)[2] == doctest::Approx(5.31f));
        CHECK(s.input_off);
        at = GroundStateStep(at, s.put, floor_y);
        top = std::max(top, at[1]);
    }
    REQUIRE(s.released);
    CHECK(frames == static_cast<int>(arc.ReleaseS() * 1e6f / static_cast<float>(kFrame)));
    CHECK_FALSE(s.put);  // let go: nothing put or given, its own fall from just over the floor
    CHECK_FALSE(s.velocity);
    CHECK_FALSE(s.input_off);
    CHECK(top > hands[1] + 0.2f);  // a lob over the hands, not a slide on the floor
    CHECK(at[1] > floor_y);
    CHECK(at[1] < floor_y + throw_flight::kReleaseAboveM + 0.15f);
    const float flat = std::hypot(at[0] - hands[0], at[2] - hands[2]);
    CHECK(flat > 4.0f);  // rc9: 0.42 m ('players just spawn right where the thrower is')
    CHECK(v.By() == 0);
    CHECK_FALSE(v.Thrown());
    s = v.Frame(At(at), now += kFrame);
    CHECK_FALSE(s.put);
    CHECK_FALSE(s.velocity);
    CHECK_FALSE(s.flying);
    CHECK_FALSE(s.released);
}

TEST_CASE("row 412: a read that does not go on (the ground state) never ends the flight early, the arc's time does") {
    // rc9: all 15 throws on B ended as 'the game stopped it' 0.1-0.4 m from the start in open ground (the stall check).
    std::uint64_t now = 0;
    Victim v = ThrownVictim(now, Vec3{1, 2, 3}, Vec3{6, 0, 0});
    const ThrowArc arc{Throw{Vec3{1, 2, 3}, Vec3{6, 0, 0}}, 0.0f};
    const Vec3 stuck{1.0f, 0.0f, 3.0f};  // the read never moves at all
    Victim::Step s;
    int frames = 0;
    for (; frames < 200; ++frames) {
        s = v.Frame(At(stuck), now += kFrame);
        if (s.released) break;
        REQUIRE(s.put);
        REQUIRE(s.velocity);
    }
    CHECK(s.released);
    CHECK(frames == static_cast<int>(arc.ReleaseS() * 1e6f / static_cast<float>(kFrame)));
}

TEST_CASE("row 402: the throw's arc starts where we last held our Link, let go over the carrier's floor as drawn") {
    std::uint64_t now = 0;
    Victim v;
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 4}, Here(), Vec3{10.5f, 0.0f, 10.0f}, now).refusal == proto::LiftRefusal::none);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {10.0f, 1.8f, 10.4f}, 4, {}, {}}, now);
    const Vec3 carrier{10.0f, 0.5f, 10.0f};
    v.ShowCarrier(carrier, Vec3{0.0f, 0.0f, 1.0f});
    const auto held = v.Frame(Here(), now += kFrame);
    REQUIRE(held.put);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::flying, {10.5f, 1.8f, 10.9f}, 4, Vec3{0, 0, 6}, {}}, now);
    const auto first = v.Frame(At(*held.put), now);  // the same instant: the arc's start
    REQUIRE(first.velocity);
    REQUIRE(first.put);  // the arc's start: where we last held it (rc8c: it had sunk under the hands)
    CHECK(*first.put == *held.put);
    CHECK((*first.velocity)[1] == doctest::Approx(throw_flight::kUpMps));
    const FakeMove game;
    Vec3 at = *held.put;
    at = game.Step(at, *first.velocity);
    Victim::Step s = first;
    for (int i = 0; i < 200 && !s.released; ++i) {
        s = v.Frame(At(at), now += kFrame);
        if (s.velocity) at = game.Step(at, *s.velocity);
    }
    CHECK(s.released);
    CHECK(at[1] > carrier[1]);  // over the carrier's floor, not ours (y 0) ...
    CHECK(at[1] < carrier[1] + throw_flight::kReleaseAboveM + 0.2f);  // ... let go just over it
    CHECK(at[2] > (*held.put)[2] + 3.0f);  // on along the throw (z)
    CHECK(v.By() == 0);
    // At or below the release height already: let go at once.
    const ThrowArc low{Throw{Vec3{0, 0.2f, 0}, Vec3{6, 0, 0}}, 0.0f};
    CHECK(low.ReleaseS() == 0.0f);
    CHECK(low.At(low.LandS())[1] == doctest::Approx(throw_flight::kAboveFloorM));
    // The arc's velocity: flat part as thrown, up part kUpMps minus g*s (never before the let-go).
    const ThrowArc arc{Throw{Vec3{0, 2, 0}, Vec3{3, 0, -4}}, 0.0f};
    CHECK(arc.Velocity(-1.0f)[1] == doctest::Approx(throw_flight::kUpMps));
    CHECK(arc.Velocity(0.5f)[0] == doctest::Approx(3.0f));
    CHECK(arc.Velocity(0.5f)[1] == doctest::Approx(throw_flight::kUpMps - 0.5f * throw_flight::kGravity));
    CHECK(arc.Velocity(0.5f)[2] == doctest::Approx(-4.0f));
}

TEST_CASE("lift-throw-0131-2: every end of a thrown flight (time, an event, down, grown up) ends it with no answer") {
    for (int end = 0; end < 4; ++end) {
        std::uint64_t now = 0;
        Victim v = ThrownVictim(now);
        const auto first = v.Frame(At(Vec3{1, 2, 3}), now += kFrame);
        REQUIRE(first.flying);
        REQUIRE_FALSE(first.released);
        REQUIRE(first.velocity);
        Local local = At(Vec3{1, 2, 3});
        if (end == 0) now += kThrownMaxUs;
        if (end == 1) local.event = true;
        if (end == 2) local.down = true;
        if (end == 3) local.young = false;
        const auto s = v.Frame(local, now += kFrame);
        CHECK_FALSE(s.flying);
        CHECK_FALSE(s.input_off);
        CHECK_FALSE(s.velocity);
        CHECK_FALSE(s.freed);
        CHECK(v.By() == 0);
    }
    // A plain flying place (a set-down) is not a throw: followed as before.
    std::uint64_t now = 0;
    Victim v;
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 4}, Here(), Vec3{10.5f, 0.0f, 10.0f}, now).refusal == proto::LiftRefusal::none);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::flying, {1, 3, 5}, 4, {}, {}}, now);
    const auto s = v.Frame(Here(), now += kFrame);
    CHECK_FALSE(v.Thrown());
    CHECK_FALSE(s.flying);
    REQUIRE(s.put);
    CHECK(*s.put == Vec3{1, 3, 5});
}

TEST_CASE("lift-throw-0131-2: only the proven SetLinearVelocity of the Player controller is called") {
    namespace tv = thrown_velocity;
    namespace cg = carried_gravity;
    const std::uint64_t main = 0x8000000;
    const std::uint64_t vtable = main + tv::kControllerVtable;
    CHECK(tv::kControllerVtable >= cg::kMainDataStart);
    CHECK(tv::kControllerVtable < cg::kMainEnd);
    CHECK(VelocityCallOk(main, vtable, main + tv::kSetLinearVelocity));
    CHECK_FALSE(VelocityCallOk(main, vtable, main + 0x539df0));  // slot 0x70's SetForwardSpeed: not this call
    CHECK_FALSE(VelocityCallOk(0, vtable, main + tv::kSetLinearVelocity));
    CHECK_FALSE(VelocityCallOk(main, main + 0x1000, main + tv::kSetLinearVelocity));  // a vtable outside main's data
}

// Row 385 (owner rc4: a carried player / held thing falls through the holder on the other screen, snaps back to his
// hands, forever): the setter's teleport keeps the body's speed and gravity 0 clears none, so while held our Link's
// velocity is 0 every frame; never while thrown (OurThrow: the throw's own velocity) or not held.
TEST_CASE("carry-fall-385: our held Link's speed is cleared every held frame, never otherwise") {
    constexpr std::uint64_t link = 0x1000;
    SUBCASE("held: velocity 0 every frame, the first give says its line once") {
        HeldStill h;
        for (int i = 0; i < 6; ++i) {
            const auto o = h.Frame(true, link);
            CHECK(o.give);
            CHECK(o.first == (i == 0));
            h.Given();
        }
        CHECK(h.Gives() == 6);
    }
    SUBCASE("not held (walking, thrown, the lift over): nothing given") {
        HeldStill h;
        CHECK_FALSE(h.Frame(false, link).give);
        CHECK_FALSE(h.Frame(false, 0).give);
    }
    SUBCASE("our Link not read this frame: nothing given, the hold goes on") {
        HeldStill h;
        REQUIRE(h.Frame(true, link).give);
        h.Given();
        CHECK_FALSE(h.Frame(true, 0).give);
        const auto o = h.Frame(true, link);
        CHECK(o.give);
        CHECK_FALSE(o.first);
    }
    SUBCASE("a give not made: the next frame asks again and is still the first") {
        HeldStill h;
        REQUIRE(h.Frame(true, link).first);
        CHECK(h.Frame(true, link).first);
    }
    SUBCASE("a new hold (or a new Link actor) says its line again") {
        HeldStill h;
        REQUIRE(h.Frame(true, link).give);
        h.Given();
        CHECK_FALSE(h.Frame(false, link).give);  // put down / thrown
        CHECK(h.Frame(true, link).first);
        h.Given();
        CHECK(h.Frame(true, link + 0x10).first);  // a load mid-lift
    }
}

TEST_CASE("carry-fall-385: a held copy's speed is cleared only when held and only on the proven class") {
    namespace tv = thrown_velocity;
    const std::uint64_t main = 0x8000000;
    const std::uint64_t vtable = main + tv::kControllerVtable;
    CHECK(HeldCopyStill(true, main, vtable, main + tv::kSetLinearVelocity));
    CHECK_FALSE(HeldCopyStill(false, main, vtable, main + tv::kSetLinearVelocity));  // not held: its own physics
    CHECK_FALSE(HeldCopyStill(true, main, vtable, main + 0x539df0));                 // another class's slot 0x78
    CHECK_FALSE(HeldCopyStill(true, main, main + 0x1000, main + tv::kSetLinearVelocity));
}

// carry-fall-385-3: a held cucco / pot / bomb / boulder copy is a rigid body: its speed is cleared by the call of the
// game's OneShotPhysicsRigidBodySetVelocityMps (main+0x12dbe0 on [[[actor+0x270]+0x50]+0x20]+0x190).
TEST_CASE("carry-fall-385-3: a held copy's rigid body is cleared only when held and only a live body of main") {
    namespace rb = rigid_body_velocity;
    namespace g = carried_gravity;
    const std::uint64_t main = 0x8000000;
    const std::uint64_t body = 0x20000000;
    CHECK(rb::kChain == std::array<std::uint64_t, 4>{0x270, 0x50, 0x20, 0x190});
    CHECK(rb::kSetNextLinearVelocity == 0x12dbe0);
    CHECK(RigidBodyStillOk(true, main, body, main + g::kMainDataStart + 0x100));
    CHECK_FALSE(RigidBodyStillOk(false, main, body, main + g::kMainDataStart + 0x100));  // not held
    CHECK_FALSE(RigidBodyStillOk(true, main, 0, main + g::kMainDataStart + 0x100));     // no body
    CHECK_FALSE(RigidBodyStillOk(true, main, body, main + 0x1000));                     // vtable in text
    CHECK_FALSE(RigidBodyStillOk(true, main, body, main + g::kMainEnd));                // past main
    CHECK_FALSE(RigidBodyStillOk(true, 0, body, g::kMainDataStart + 0x100));            // main not known
}

// lift-anim-0131 (B #216 order 1): our own carried Link on our own screen played Fall / Slide (owner-final2 A); while
// carried it is held in the carried pose on slot 0 and the game's own slot-0 plays are skipped (no flashing).
TEST_CASE("lift-anim-0131, our carried Link is held in the carried pose on our own screen") {
    using CoopCarriedPose::Rule;
    using Do = Rule::Do;
    constexpr std::uint64_t link = 0x1000;
    const std::optional<std::string> fall = std::string("Fall");
    const std::optional<std::string> pose = std::string(CoopCarriedPose::kPose);
    CHECK(CoopCarriedPose::kPose == kCarriedPose);  // our screen plays what the copies play
    SUBCASE("not carried, solo: nothing held, nothing played") {
        Rule r;
        CHECK(r.Frame(false, link, false, fall) == Do::nothing);
        CHECK(r.Held() == 0);
        CHECK_FALSE(r.Skips(0, "Fall"));
    }
    SUBCASE("carried: the pose is played once, then held, the game's plays on slot 0 are skipped, never the pose") {
        Rule r;
        CHECK(r.Frame(true, link, false, fall) == Do::play);
        CHECK(r.Held() == link);
        CHECK(r.Skips(0, "Fall"));
        CHECK(r.Skips(0, "Slide"));
        CHECK_FALSE(r.Skips(0, CoopCarriedPose::kPose));  // our own play goes through
        CHECK_FALSE(r.Skips(1, "Fall"));                  // other slots are the game's
        for (int i = 0; i < 100; ++i) CHECK(r.Frame(true, link, false, pose) == Do::nothing);  // no replay: steady
        CHECK(r.Replays() == 0);
    }
    SUBCASE("the lift ends: released at once, the game's own plays go through") {
        Rule r;
        REQUIRE(r.Frame(true, link, false, fall) == Do::play);
        REQUIRE(r.Frame(true, link, false, pose) == Do::nothing);
        CHECK(r.Frame(false, link, false, pose) == Do::release);
        CHECK(r.Held() == 0);
        CHECK_FALSE(r.Skips(0, "Land"));
        CHECK(r.Frame(false, link, false, std::string("Land")) == Do::nothing);
    }
    SUBCASE("our downed Link's lying pose wins: no hold while it is held") {
        Rule r;
        CHECK(r.Frame(true, link, true, fall) == Do::nothing);
        CHECK(r.Held() == 0);
        REQUIRE(r.Frame(true, link, false, fall) == Do::play);
        CHECK(r.Frame(true, link, true, pose) == Do::release);
        CHECK(r.Held() == 0);
    }
    SUBCASE("slot 0 not read, or no Link: nothing played blind") {
        Rule r;
        CHECK(r.Frame(true, link, false, std::nullopt) == Do::nothing);
        CHECK(r.Frame(true, 0, false, fall) == Do::release);  // (held from the frame before)
        CHECK(r.Frame(true, 0, false, fall) == Do::nothing);
    }
    SUBCASE("a new Link actor mid-carry (a load): the old hold is let go, the new one held from the next frame") {
        Rule r;
        REQUIRE(r.Frame(true, link, false, fall) == Do::play);
        CHECK(r.Frame(true, link + 0x10, false, fall) == Do::release);
        CHECK(r.Held() == 0);
        CHECK(r.Frame(true, link + 0x10, false, fall) == Do::play);
        CHECK(r.Held() == link + 0x10);
    }
    SUBCASE("a pose the AS does not take: kMaxFirstTries plays, then left to the game this carry") {
        Rule r;
        for (int i = 0; i < CoopCarriedPose::kMaxFirstTries; ++i) CHECK(r.Frame(true, link, false, fall) == Do::play);
        CHECK(r.Frame(true, link, false, fall) == Do::refused);
        CHECK(r.Held() == 0);
        CHECK_FALSE(r.Skips(0, "Fall"));
        CHECK(r.Frame(true, link, false, fall) == Do::nothing);  // not again this carry
        CHECK(r.Frame(false, link, false, fall) == Do::nothing);
        CHECK(r.Frame(true, link, false, fall) == Do::play);     // the next carry tries again
    }
    SUBCASE("flicker guard: a game play past the skips is answered at most kMaxReplays times a carry") {
        Rule r;
        REQUIRE(r.Frame(true, link, false, fall) == Do::play);
        REQUIRE(r.Frame(true, link, false, pose) == Do::nothing);
        for (int i = 0; i < CoopCarriedPose::kMaxReplays; ++i) {
            CHECK(r.Frame(true, link, false, fall) == Do::play);
            CHECK(r.Frame(true, link, false, pose) == Do::nothing);
        }
        CHECK(r.Frame(true, link, false, fall) == Do::flicker);
        CHECK(r.Held() == 0);
        CHECK(r.Frame(true, link, false, fall) == Do::nothing);
    }
}

// lift-anim-0131 order 2 (B #216): a third game's carrier (its real Player, whose Lifter holds the donor) plays its
// player's sampled Lift* carry on slot 0, and its own AI's slot-0 plays are skipped while it holds.
TEST_CASE("lift-anim-0131, a third game's carrier plays its carry, its own AI's plays skipped meanwhile") {
    using CoopCarriedPose::Carriers;
    using Do = CoopCarriedPose::Rule::Do;
    std::uint64_t f = 0;  // the director frame: each step below is a new frame
    constexpr std::uint64_t actor = 0x2000, controller = 0x3000;
    constexpr std::uint64_t t = 1000;
    const std::optional<std::string> walk = std::string("Walk");
    SUBCASE("the Lift* commands only") {
        CHECK(CoopCarriedPose::CarrierCommand("LiftWait"));
        CHECK(CoopCarriedPose::CarrierCommand("LiftUp"));
        CHECK(CoopCarriedPose::CarrierCommand("LiftThrow"));
        CHECK_FALSE(CoopCarriedPose::CarrierCommand("Lift"));
        CHECK_FALSE(CoopCarriedPose::CarrierCommand("Walk"));
        CHECK_FALSE(CoopCarriedPose::CarrierCommand(""));
        // Row 384 part 2: a carry pose the AS was last told is kept under the pose copy until the player's
        // command leaves the carry, then played over once; any other command is forgotten as before.
        using CoopCarriedPose::UnderPose;
        using CoopCarriedPose::UnderPoseCopy;
        CHECK(CoopCarriedPose::CarryPose("Eaten"));
        CHECK(CoopCarriedPose::CarryPose("LiftWait"));
        CHECK_FALSE(CoopCarriedPose::CarryPose("Wait"));
        CHECK(UnderPose("Walk", "Run") == UnderPoseCopy::forget);
        CHECK(UnderPose("", "Wait") == UnderPoseCopy::forget);
        CHECK(UnderPose("Eaten", "Eaten") == UnderPoseCopy::keep);      // carried (or the show delay's last frames)
        CHECK(UnderPose("Eaten", "Wait") == UnderPoseCopy::replay);     // landed / put down / freed
        CHECK(UnderPose("Eaten", "") == UnderPoseCopy::replay);         // (no command: Animate plays nothing, kept)
        CHECK(UnderPose("LiftWait", "LiftThrow") == UnderPoseCopy::keep);
        CHECK(UnderPose("LiftThrow", "Wait") == UnderPoseCopy::replay);  // the carrier after the throw
        CHECK(UnderPose("LiftWalk", "DamageS") == UnderPoseCopy::replay);  // dropped on a hit
        // Row 399 (rc5 B 7487/7622: replayed, still stuck): the replay's frame set and partial-slot syncs are owed
        // after its play; until they are made the copy goes on through Animate (finish), whatever was told or is now.
        CHECK(UnderPose("Fall", "Fall", true) == UnderPoseCopy::finish);  // the replayed 'Fall', slots 1..n owed
        CHECK(UnderPose("Land", "Wait", true) == UnderPoseCopy::finish);
        CHECK(UnderPose("Fall", "Fall", false) == UnderPoseCopy::forget);  // all made: the pose copy alone again
        CHECK(UnderPose("Eaten", "Eaten", false) == UnderPoseCopy::keep);  // a new carry before: kept as before
        // Row 400 (rc6 B 22770: one 'Slide' replay, then forgotten: the AS kept 'Slide'): after a carry the AS follows
        // its player's commands (row 402: for good): each new command played, the same one kept, none kept.
        CHECK(UnderPose("Slide", "Fall", false, true) == UnderPoseCopy::replay);
        CHECK(UnderPose("Fall", "Land", false, true) == UnderPoseCopy::replay);
        CHECK(UnderPose("Land", "Wait", false, true) == UnderPoseCopy::replay);
        CHECK(UnderPose("Wait", "Wait", false, true) == UnderPoseCopy::keep);
        CHECK(UnderPose("Wait", "", false, true) == UnderPoseCopy::keep);
        CHECK(UnderPose("", "Wait", false, true) == UnderPoseCopy::replay);  // our Lifter let go: the name cleared
        CHECK(UnderPose("Fall", "Land", true, true) == UnderPoseCopy::finish);  // a play's own steps first
        CHECK(UnderPose("Wait", "Wait", false, false) == UnderPoseCopy::forget);  // never carried: as before
        // Row 402 (rc7 A 9337/9347: 'DamageS', then the window ended: frozen): following has no end, any later
        // command is played (Slot::carry_follow stays set until the slot is cleared).
        CHECK(UnderPose("DamageS", "Attack", false, true) == UnderPoseCopy::replay);
        CHECK(UnderPose("Attack", "Roll", false, true) == UnderPoseCopy::replay);
    }
    SUBCASE("not carrying: nothing held, every play the game's (lock-free)") {
        Carriers c;
        CHECK(c.Frame(3, ++f, false, actor, controller, walk, "Walk", t) == Do::nothing);
        CHECK_FALSE(c.Any());
        CHECK_FALSE(c.SkipSlotPlay(controller, 0, "Walk", t));
    }
    SUBCASE("carrying: played, then the AI's plays on its controller or actor are skipped, never the carry itself") {
        Carriers c;
        CHECK(c.Frame(3, ++f, true, actor, controller, walk, "LiftWait", t) == Do::play);
        CHECK(c.Held(3));
        CHECK_FALSE(c.Held(4));
        CHECK(c.SkipSlotPlay(controller, 0, "Walk", t + 1));
        CHECK(c.SkipPlay(actor, 0, "Run", t + 1));
        CHECK_FALSE(c.SkipSlotPlay(controller, 0, "LiftWait", t + 1));
        CHECK_FALSE(c.SkipSlotPlay(controller, 1, "Walk", t + 1));   // other slots: the game's
        CHECK_FALSE(c.SkipSlotPlay(controller + 8, 0, "Walk", t + 1));  // another actor: the game's
        CHECK(c.Skipped(3) == 2);
        CHECK(c.Frame(3, ++f, true, actor, controller, std::string("LiftWait"), "LiftWait", t + 16) == Do::nothing);
    }
    SUBCASE("the carry changes command (wait -> throw): played at once, the new one is held") {
        Carriers c;
        REQUIRE(c.Frame(3, ++f, true, actor, controller, walk, "LiftWait", t) == Do::play);
        REQUIRE(c.Frame(3, ++f, true, actor, controller, std::string("LiftWait"), "LiftWait", t + 16) == Do::nothing);
        CHECK(c.Frame(3, ++f, true, actor, controller, std::string("LiftWait"), "LiftThrow", t + 32) == Do::play);
        CHECK(c.SkipSlotPlay(controller, 0, "LiftWait", t + 33));
        CHECK_FALSE(c.SkipSlotPlay(controller, 0, "LiftThrow", t + 33));
    }
    SUBCASE("its Lifter lets go: released the same frame") {
        Carriers c;
        REQUIRE(c.Frame(3, ++f, true, actor, controller, walk, "LiftWait", t) == Do::play);
        CHECK(c.Frame(3, ++f, false, actor, controller, std::nullopt, "Walk", t + 16) == Do::release);
        CHECK_FALSE(c.Any());
        CHECK_FALSE(c.SkipSlotPlay(controller, 0, "Walk", t + 17));
    }
    SUBCASE("an entry not renewed (its slot deleted): skips nothing after kStaleMs") {
        Carriers c;
        REQUIRE(c.Frame(3, ++f, true, actor, controller, walk, "LiftWait", t) == Do::play);
        CHECK(c.SkipSlotPlay(controller, 0, "Walk", t + Carriers::kStaleMs - 1));
        CHECK_FALSE(c.SkipSlotPlay(controller, 0, "Walk", t + Carriers::kStaleMs));
    }
    SUBCASE("no controller read: nothing held, nothing played blind") {
        Carriers c;
        CHECK(c.Frame(3, ++f, true, actor, 0, walk, "LiftWait", t) == Do::nothing);
        CHECK_FALSE(c.Any());
    }
    SUBCASE("two carriers at once, and a number out of range") {
        Carriers c;
        REQUIRE(c.Frame(2, ++f, true, actor, controller, walk, "LiftWait", t) == Do::play);
        REQUIRE(c.Frame(5, ++f, true, actor + 0x100, controller + 0x100, walk, "LiftUp", t) == Do::play);
        CHECK(c.SkipSlotPlay(controller + 0x100, 0, "Walk", t + 1));
        CHECK(c.SkipSlotPlay(controller, 0, "Walk", t + 1));
        CHECK(c.Frame(40, ++f, true, actor, controller, walk, "LiftWait", t) == Do::nothing);
    }
    SUBCASE("flicker guard: the AI past the skips kMaxReplays times, then its own animation this carry") {
        Carriers c;
        REQUIRE(c.Frame(3, ++f, true, actor, controller, walk, "LiftWait", t) == Do::play);
        const std::optional<std::string> held = std::string("LiftWait");
        REQUIRE(c.Frame(3, ++f, true, actor, controller, held, "LiftWait", t) == Do::nothing);
        for (int i = 0; i < CoopCarriedPose::kMaxReplays; ++i) {
            CHECK(c.Frame(3, ++f, true, actor, controller, walk, "LiftWait", t) == Do::play);
            CHECK(c.Frame(3, ++f, true, actor, controller, held, "LiftWait", t) == Do::nothing);
        }
        CHECK(c.Frame(3, ++f, true, actor, controller, walk, "LiftWait", t) == Do::flicker);
        CHECK_FALSE(c.Any());
        CHECK_FALSE(c.SkipSlotPlay(controller, 0, "Walk", t));
    }
    SUBCASE("review-b212-1: the director's later steps in the same frame do nothing (no 'refused' on a carry's first frame)") {
        Carriers c;
        REQUIRE(c.Frame(3, 7, true, actor, controller, walk, "LiftWait", t) == Do::play);
        CHECK(c.SteppedIn(3, 7));
        CHECK_FALSE(c.SteppedIn(3, 8));
        for (int i = 0; i < 10; ++i) {  // slot 0 still shows the AI's Walk this frame (the play shows from the next)
            CHECK(c.Frame(3, 7, true, actor, controller, walk, "LiftWait", t) == Do::nothing);
        }
        CHECK(c.Held(3));
        CHECK(c.SkipSlotPlay(controller, 0, "Walk", t + 1));
        CHECK(c.Frame(3, 8, true, actor, controller, std::string("LiftWait"), "LiftWait", t + 16) == Do::nothing);
        CHECK(c.Held(3));  // held, not refused
        CHECK(c.Frame(3, 9, true, actor, controller, walk, "LiftWait", t + 32) == Do::play);  // a replay, next frame
    }
}

// lift-view-0131 (row 382, owner on rc1: "on their screen ... they are floating off to the side"). The carried game put
// its Link at the world place the carrier's game had the copy, but it draws the carrier a show delay behind and turned
// its own way: the place goes in the carrier's frame and is put in the hands of the carrier as the carried game draws it.
TEST_CASE("lift-view-0131, a held place is put in the hands of the carrier as we draw it") {
    SUBCASE("HoldOf and OnCarrier give back the place and facing, whatever the carrier's facing") {
        const Vec3 lifter{10.0f, 1.0f, 10.0f};
        const Vec3 f{0.6f, 0.0f, 0.8f};
        const Vec3 copy{10.0f + 0.6f * 0.4f + 0.8f * 0.1f, 1.9f, 10.0f + 0.8f * 0.4f - 0.6f * 0.1f};  // 0.4 ahead, 0.1 right
        const auto h = HoldOf(copy, f, lifter, f);
        REQUIRE(h);
        CHECK(h->offset[0] == doctest::Approx(0.1f));
        CHECK(h->offset[1] == doctest::Approx(0.9f));
        CHECK(h->offset[2] == doctest::Approx(0.4f));
        CHECK(h->facing[0] == doctest::Approx(0.0f));
        CHECK(h->facing[2] == doctest::Approx(1.0f));  // faces as the carrier
        const auto same = OnCarrier(*h, lifter, f);
        for (int i = 0; i < 3; ++i) CHECK(same.at[i] == doctest::Approx(copy[i]));
        CHECK(same.facing[0] == doctest::Approx(f[0]));
        CHECK(same.facing[2] == doctest::Approx(f[2]));
        // The carrier drawn elsewhere and turned a quarter: the hands go with it.
        const auto moved = OnCarrier(*h, Vec3{0.0f, 5.0f, 0.0f}, Vec3{1.0f, 0.0f, 0.0f});
        CHECK(moved.at[0] == doctest::Approx(0.4f));    // 0.4 ahead along +x
        CHECK(moved.at[1] == doctest::Approx(5.9f));
        CHECK(moved.at[2] == doctest::Approx(-0.1f));   // right of +x is -z (RightOf)
        CHECK(moved.facing[0] == doctest::Approx(1.0f));
        // The copy turned the other way from its carrier: so it is on our screen.
        const auto back = HoldOf(copy, Vec3{-0.6f, 0.0f, -0.8f}, lifter, f);
        REQUIRE(back);
        CHECK(back->facing[2] == doctest::Approx(-1.0f));
        CHECK_FALSE(HoldOf(copy, f, lifter, std::nullopt));  // the lifter's facing not read: none
    }
    SUBCASE("FlatFacingOfRows reads column 2 of the actor's rows") {
        const std::array<float, 9> quarter{0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.0f, -1.0f, 0.0f, 0.0f};  // faces +x
        const auto f = FlatFacingOfRows(quarter);
        REQUIRE(f);
        CHECK((*f)[0] == doctest::Approx(1.0f));
        CHECK((*f)[2] == doctest::Approx(0.0f));
        CHECK_FALSE(FlatFacingOfRows(std::array<float, 9>{1, 0, 0, 0, 0, 1, 0, -1, 0}));  // faces straight up
    }
    SUBCASE("the Victim puts a held place on the carrier it is shown, turned with it, landed stays the world place") {
        const proto::LiftAsk ask{1, 2};
        Victim v;
        Local l = Here();
        REQUIRE(v.Ask(ask, l, Vec3{10.5f, 0.0f, 10.0f}, 0).refusal == proto::LiftRefusal::none);
        proto::LiftPlace held{1, 2, proto::LiftPhase::held, {13.0f, 1.0f, 10.0f}, 0, {}, {}};
        held.hold = proto::LiftHold{{0.0f, 1.2f, 0.4f}, {0.0f, 0.0f, 1.0f}};
        v.Place(held, kFrame);
        // Owner-final3 B lift 27: the world place 0.4 m ahead of the carrier we draw (show delay); now on it.
        v.ShowCarrier(Vec3{12.0f, 0.0f, 10.0f}, Vec3{1.0f, 0.0f, 0.0f});
        auto s = v.Frame(l, kFrame);
        REQUIRE(s.put);
        CHECK((*s.put)[0] == doctest::Approx(12.4f));
        CHECK((*s.put)[1] == doctest::Approx(1.2f));
        CHECK((*s.put)[2] == doctest::Approx(10.0f));
        REQUIRE(s.facing);
        CHECK((*s.facing)[0] == doctest::Approx(1.0f));
        // The carrier not drawn here: the world place, our own facing.
        v.ShowCarrier(std::nullopt, std::nullopt);
        s = v.Frame(l, 2 * kFrame);
        REQUIRE(s.put);
        CHECK((*s.put)[0] == doctest::Approx(13.0f));
        CHECK_FALSE(s.facing);
        // A place without a hold (an older carrier's game): the world place.
        v.ShowCarrier(Vec3{12.0f, 0.0f, 10.0f}, Vec3{1.0f, 0.0f, 0.0f});
        v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {13.0f, 1.0f, 10.0f}, 0, {}, {}}, 3 * kFrame);
        s = v.Frame(l, 3 * kFrame);
        CHECK((*s.put)[0] == doctest::Approx(13.0f));
        CHECK_FALSE(s.facing);
        // Set down: flying and landed are the world places (where the carrier's game let it rest).
        v.Place(held, 4 * kFrame);
        v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::landed, {14.0f, 0.0f, 10.0f}, 0, {}, {}}, 5 * kFrame);
        s = v.Frame(l, 5 * kFrame);
        REQUIRE(s.put);
        CHECK((*s.put)[0] == doctest::Approx(14.0f));
        CHECK_FALSE(s.facing);
        CHECK(v.By() == 0);
    }
}

TEST_CASE("row 402: while our verbs carry, the place does not end the carry, the Lifter's let-go does") {
    std::uint64_t now = 0;
    Lifter l = Carrying(now);
    REQUIRE(l.Now() == Lifter::State::holding);
    // rc7 A 9020-9086: verbs carrying, Lifter holding; the copy's place read far off and low: still held.
    CopyView odd = Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{2.5f, 0.2f, 0.0f});
    odd.held = true;
    auto out = l.Frame(kLink, {odd}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::held);
    const CopyView glitch_young = Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f}, false);
    CHECK_FALSE(l.Frame(kLink, {glitch_young}, now += kFrame).place);  // one frame not young: waits
    CHECK(l.Now() == Lifter::State::holding);
    out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::held);
    // A set-down: the verbs say releasing and the Lifter lets go: flying.
    l.SetOurLift(OurLift::releasing);
    CopyView put = Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.6f, 0.0f, 0.0f});
    put.held = false;
    out = l.Frame(kLink, {put}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::flying);
    // Verbs not read: the place decides as before (out by more than kReleaseM: flying).
    std::uint64_t t = 0;
    Lifter m = Carrying(t);
    m.SetOurLinkLifts(true);
    out = m.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{1.6f, 1.25f, 0.0f})}, t += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::flying);
}

TEST_CASE("row 406 rc8c: thrown while our held Link had sunk 1.2 m under the hands, it still flies from the hands") {
    // rc8c (offline/owner-rc8): all 6 throws ended on their first frame as 'blocked' (B 29930 ... 34762), the read
    // back 0.5-1.3 m under the hands. Row 412: put on the arc every frame (from the hands) and given its velocity.
    std::uint64_t now = 0;
    Victim v = ThrownVictim(now, Vec3{1, 2, 3}, Vec3{6, 0, 0});
    const Vec3 sunk{1.0f, 0.8f, 3.0f};
    auto s = v.Frame(At(sunk), now += kFrame);
    REQUIRE(s.flying);
    CHECK_FALSE(s.released);
    REQUIRE(s.put);
    // on the arc from the hands (one frame along it), not from the sunk read
    const Vec3 first = ThrowArc{Throw{Vec3{1, 2, 3}, Vec3{6, 0, 0}}, 0.0f}.At(static_cast<float>(kFrame) / 1e6f);
    CHECK((*s.put)[0] == doctest::Approx(first[0]));
    CHECK((*s.put)[1] == doctest::Approx(first[1]));
    REQUIRE(s.velocity);
    const FakeMove game;
    Vec3 at = game.Step(*s.put, *s.velocity);
    for (int i = 0; i < 4; ++i) {
        s = v.Frame(At(i == 0 ? sunk : at), now += kFrame);  // the read still lags a frame at the sunk place
        CHECK_FALSE(s.released);
        REQUIRE(s.velocity);
        at = game.Step(at, *s.velocity);
    }
    for (int i = 0; i < 200 && !s.released; ++i) {
        s = v.Frame(At(at), now += kFrame);
        if (s.velocity) at = game.Step(at, *s.velocity);
    }
    CHECK(s.released);
    CHECK(at[0] > 5.0f);  // flew on ~5 m (rc8c: 0 m)
}

TEST_CASE("row 406 rc8c (fails on 60fb2f97e, B 29930): a throw that finds our held Link sunk under the hands is not ended on its first frames") {
    std::uint64_t now = 0;
    Local here;
    here.self = 2;
    here.our_link = Vec3{1.0f, 0.0f, 3.0f};  // stood on the floor (y 0) when lifted
    here.young = true;
    Victim v;
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 4}, here, Vec3{1.5f, 2.0f, 3.0f}, now).refusal == proto::LiftRefusal::none);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 4, {}, {}}, now);
    v.Frame(here, now += kFrame);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::flying, {1, 2, 3}, 4, Vec3{6, 0, 0}, {}}, now);
    Local sunk = here;
    sunk.our_link = Vec3{1.0f, 0.8f, 3.0f};  // rc8c B: let go at 96.72 with the hands at ~97.9
    for (int i = 0; i < 3; ++i) {
        const auto s = v.Frame(sunk, now += kFrame);
        CHECK(s.flying);
        CHECK_FALSE(s.released);  // rc8c: released + blocked on frame 1 ('the game stopped it', B 29930 ... 34762)
    }
}

namespace {
// Row 410: the game's Fall on a held Link (rc9 B): gravity 1 given back every frame (main+0x92c6d0); a frame with the
// setter's put lands at the hands with the speed then cleared (row 385's order); a frame with none falls on from where
// it was with the speed it has, and the floor stops it.
struct Body {
    Vec3 at{};
    float vy = 0.0f;
};
Body FallFrame(Body b, const std::optional<Vec3>& put, float floor_y) {
    const float dt = static_cast<float>(kFrame) / 1e6f;
    if (put) {
        b.at = *put;
        b.vy = 0.0f;
    }
    b.vy -= throw_flight::kGravity * dt;
    b.at[1] += b.vy * dt;
    if (b.at[1] < floor_y) {
        b.at[1] = floor_y;
        b.vy = 0.0f;
    }
    return b;
}
std::string SourceOf(const char* file) {
    std::ifstream f(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii" / "hook" / file, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
}  // namespace

TEST_CASE("row 410 rc9 (B 9030-9654): held, our Link is put in the hands every game frame, never only at the share's") {
    // rc9 lift 1: the floor 96.68, thrown from the hands at 98.04 (A 10763); the share's Mover made 285 and 267 setter
    // moves in 10 s (B 9306, 9526) at 56-58 fps: one put every ~2 frames (here: every 2nd, and 1 frame in 3 missed).
    const float floor_y = 96.68f;
    const Vec3 hands{-117.94f, 98.04f, 58.58f};
    Body share_only{hands, 0.0f}, every_frame{hands, 0.0f};
    float lowest_share = hands[1], lowest_every = hands[1];
    for (int i = 0; i < 6 * 60; ++i) {
        const bool share_put = i % 2 == 0 && i % 3 != 1;
        share_only = FallFrame(share_only, share_put ? std::optional<Vec3>(hands) : std::nullopt, floor_y);
        const HeldFrame f = HeldFrameOf(std::nullopt, hands);  // HeldStillStep, every game frame
        every_frame = FallFrame(every_frame, f.put, floor_y);
        CHECK(f.velocity == Vec3{});  // the give right after the put: speed 0
        lowest_share = std::min(lowest_share, share_only.at[1]);
        lowest_every = std::min(lowest_every, every_frame.at[1]);
    }
    CHECK(lowest_share < hands[1] - 0.005f);  // the drop between the share's puts
    CHECK(lowest_every > hands[1] - 0.005f);  // one frame of gravity at most (~3 mm), taken back the next frame
    // Thrown (row 412): the arc's put and velocity at the game frame's own time; not held: nothing put.
    const ThrowArc arc{Throw{hands, Vec3{3.43f, 0.0f, 5.31f}}, floor_y};
    const HeldFrame thrown = HeldFrameOf(FlightFrameAt(arc, 1'000'000, 1'000'000), hands);
    REQUIRE(thrown.put);
    CHECK(*thrown.put == hands);
    CHECK(thrown.velocity == Vec3{3.43f, throw_flight::kUpMps, 5.31f});
    CHECK_FALSE(HeldFrameOf(std::nullopt, std::nullopt).put);
}

TEST_CASE("row 412: thrown, the calc thread puts our Link on the arc EVERY game frame at that frame's time") {
    // rc9: the share's Mover made ~28 puts/s (B 9306, 9526: 285 and 267 in 10 s at 56-58 fps); the Link fell between.
    const float floor_y = 96.77f;
    const ThrowArc arc{Throw{Vec3{-117.89f, 98.04f, 58.67f}, Vec3{3.43f, 0.0f, 5.31f}}, floor_y};
    const std::uint64_t from = 5'000'000;
    Body share_only{arc.t.from, 0.0f}, every_frame{arc.t.from, 0.0f};
    float worst_share = 0.0f, worst_every = 0.0f;
    int frame = 0;
    for (std::uint64_t now = from + kFrame; now - from < static_cast<std::uint64_t>(arc.ReleaseS() * 1e6f); now += kFrame) {
        const float secs = static_cast<float>(now - from) / 1e6f;
        const HeldFrame f = HeldFrameOf(FlightFrameAt(arc, from, now), Vec3{});  // the hands are not used thrown
        REQUIRE(f.put);
        CHECK((*f.put)[1] == doctest::Approx(arc.At(secs)[1]));
        CHECK(f.velocity[0] == doctest::Approx(3.43f));
        every_frame = FallFrame(every_frame, f.put, floor_y);
        const bool share_put = frame % 2 == 0 && frame % 3 != 1;
        share_only = FallFrame(share_only, share_put ? std::optional<Vec3>(arc.At(secs)) : std::nullopt, floor_y);
        worst_every = std::max(worst_every, Distance(every_frame.at, arc.At(secs)));
        worst_share = std::max(worst_share, Distance(share_only.at, arc.At(secs)));
        ++frame;
    }
    CHECK(frame > 30);
    CHECK(worst_share > 0.05f);   // the bumps: up to a few frames of the arc behind
    CHECK(worst_every < 0.005f);  // on the arc every frame
    // Past the release: no put, the arc's velocity still given (its own fall from there).
    const HeldFrame past = FlightFrameAt(arc, from, from + static_cast<std::uint64_t>(arc.ReleaseS() * 1e6f) + kFrame);
    CHECK_FALSE(past.put);
    CHECK(past.velocity[1] < 0.0f);
}

TEST_CASE("row 410: HeldStillStep makes the setter's put first and the speed's give right after, in the same frame") {
    const std::string src = SourceOf("coop_objects.cpp");
    const auto a = src.find("HeldStillStep(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result) {");
    REQUIRE(a != std::string::npos);
    const auto b = src.find("\n}\n", a);
    REQUIRE(b != std::string::npos);
    const std::string fn = src.substr(a, b - a);
    CHECK(fn.find("CoopLiftPlayer::HeldFrameOf(") != std::string::npos);
    CHECK(fn.find("c.function = main + kSetMatrix;") != std::string::npos);
    // after the put's call: the queued give is made (not left to the next frame)
    const auto put_done = fn.find("} else if (pending_put) {");
    REQUIRE(put_done != std::string::npos);
    CHECK(fn.find("return c;", put_done) < fn.find("} else if (pending_give) {", put_done));
    CHECK(fn.find("HoldVelocity") == std::string::npos);  // row 406's pull (read before the teleport) is gone
}

TEST_CASE("row 406: the hold's pull is only for a held Link: thrown, it is not Carried") {
    std::uint64_t now = 0;
    Victim v = ThrownVictim(now, Vec3{1, 2, 3}, Vec3{6, 0, 0});
    CHECK_FALSE(v.Carried());  // the glue gives the arc's velocity, never the hands' pull
}

TEST_CASE("row 406 no lasting effects: every lift end in the glue drops our Link's pinned put at once") {
    // The glue (coop_lift_player_game.cpp) is not built in the unit tests, so its source is checked: the not-connected
    // reset and every end of a thrown flight call CoopObjects::ForgetOurLinkPut (else a put lingers up to 200 ms).
    std::ifstream f(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii" / "hook" / "coop_lift_player_game.cpp",
                    std::ios::binary);
    REQUIRE(f);
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string src = ss.str();
    const auto block = [&](const std::string& from, const std::string& to) {
        const auto a = src.find(from);
        REQUIRE(a != std::string::npos);
        const auto b = src.find(to, a);
        REQUIRE(b != std::string::npos);
        return src.substr(a, b - a);
    };
    // Not connected: the lift ends; the put goes in the same block, before the Victim is reset.
    const std::string disconnect = block("if (session == nullptr) {", "g.victim.Reset();");
    CHECK(disconnect.find("CoopObjects::ForgetOurLinkPut();") != std::string::npos);
    // Any change from flying to not (released, blocked, down, event, grown up, time).
    const std::string flight_end = block("if (step.flying != g.flying) {", "if (step.flying) {");
    CHECK(flight_end.find("if (!step.flying) CoopObjects::ForgetOurLinkPut();") != std::string::npos);
}

// Row 408 (owner rc8: "stuck in a frozen animation when moving around"; owner rule: "after a player is dropped or thrown
// there should be no lasting effects lingering"). One end-of-lift judge (AfterLift) for every end path on both games.
namespace {
// A copy's lift state as the Director keeps it (coop_puppet.cpp AfterLiftFrame + the carry-over block): carry_follow
// (row 402: "follows for good", set at the let-go, cleared only with the slot) and the remakes asked. A remake makes
// the actor again: the create's reset clears all of it (the pre-lift state).
struct CopyLift {
    bool carry_follow = false;
    int remakes = 0;
    bool operator==(const CopyLift&) const = default;
};
// One frame of a copy: `in_lift` its lift signals (AsShown, the carried pose, our Lifter holds it, a let-go owed...),
// `let_go` our Lifter let go of it this frame. `fixed`: row 408's rule; else c642b8f3a's (no remake: follow for good).
struct CopyModel {
    CopyLift st;
    AfterLift after{500};
    bool fixed = true;
    void Frame(bool in_lift, bool let_go, std::uint64_t now_ms) {
        if (let_go) st.carry_follow = true;  // row 400/402: its AS follows its player's commands from the let-go
        if (fixed && after.Frame(in_lift, now_ms)) {
            ++st.remakes;
            st.carry_follow = false;  // the fresh copy: the pose copy alone, as before the first lift
        }
    }
    CopyLift State() const { return CopyLift{st.carry_follow, 0}; }
};
// Frames at 60 per s (ms) through one lift: `held` frames in a lift, `gap_at` one frame with no signal mid-lift (the
// present thread's AsShown and the calc thread's held read are not in step), then `after` frames out of it.
void Lift(CopyModel& m, std::uint64_t& ms, int held, int after, int gap_at = -1) {
    for (int i = 0; i < held; ++i) m.Frame(i != gap_at, false, ms += 16);
    m.Frame(false, true, ms += 16);  // the let-go (rc8 A 31892 set down, A 31329 thrown, A 32948 freed)
    for (int i = 0; i < after; ++i) m.Frame(false, false, ms += 16);
}
}  // namespace

TEST_CASE("row 408 (rc8 A 36212-36608): every end of a lift leaves the copy as it was before the lift") {
    const CopyLift pre{};  // rc8 A 5716-31110: before the first lift the pose copy alone drew it (played normally)
    for (const bool fixed : {false, true}) {
        CAPTURE(fixed);
        std::uint64_t ms = 0;
        CopyModel m;
        m.fixed = fixed;
        for (int i = 0; i < 600; ++i) m.Frame(false, false, ms += 16);  // no lift: never made again
        CHECK(m.st.remakes == 0);
        // Set down, a throw (signals through the flight, one frame's gap mid-carry), a drop on a hit, the game's own
        // unasked grab and let-go (A 34475-34648): each ends with the copy's pre-lift state.
        const int gaps[] = {-1, 40, -1, -1};
        int lifts = 0;
        for (const int gap : gaps) {
            Lift(m, ms, 120, 60, gap);
            ++lifts;
            if (fixed) {
                CHECK(m.State() == pre);       // nothing of the lift is left on it
                CHECK(m.st.remakes == lifts);  // one remake a lift: none on the mid-carry gap, none twice
            } else {
                CHECK(m.State() != pre);  // c642b8f3a: carry_follow for good: the AS (Move at 0) drawn = a frozen slide
            }
        }
    }
}

TEST_CASE("row 408: the remake waits for the lift to be over a while, a new lift before it starts the wait again") {
    AfterLift a{500};
    std::uint64_t ms = 0;
    CHECK_FALSE(a.Frame(false, ms));  // never in a lift: nothing to put back
    CHECK_FALSE(a.Frame(true, ms += 16));
    CHECK(a.Touched());
    CHECK_FALSE(a.Frame(false, ms += 16));  // one frame out: too soon (a gap mid-carry)
    CHECK_FALSE(a.Frame(false, ms += 400));
    CHECK_FALSE(a.Frame(true, ms += 16));   // lifted again within the wait
    CHECK_FALSE(a.Frame(false, ms += 499));
    CHECK(a.Frame(false, ms += 1));         // 500 ms over: the reset, once
    CHECK_FALSE(a.Touched());
    CHECK_FALSE(a.Frame(false, ms += 5000));
    // A warp, a scene change or a disconnect: the slot's actor goes; the new one owes nothing (the create's Reset).
    CHECK_FALSE(a.Frame(true, ms += 16));
    a.Reset();
    CHECK_FALSE(a.Frame(false, ms += 5000));
}

TEST_CASE("row 408: our Link's lift, every end path, runs the one end-of-lift reset once, the frame it is over") {
    // `local(i, last)`: frame i's Local (`last` the step before it; places sent go in here). Returns how often AfterLift
    // fired; from that frame on, the Victim and its step are as before the lift.
    using LocalOf = std::function<Local(int, const Victim::Step&)>;
    const auto run = [](Victim& v, std::uint64_t& now, int frames, const LocalOf& local) {
        AfterLift a;
        int ends = 0;
        bool after = false;
        Victim::Step s;
        for (int i = 0; i < frames; ++i) {
            const Local l = local(i, s);
            s = v.Frame(l, now += kFrame);
            if (a.Frame(OurLinkInLift(v, s), now)) {
                ++ends;
                after = true;
            }
            if (after) {  // the pre-lift state: no lifter, not carried, input on, nothing put, no flight
                CHECK(v.By() == 0);
                CHECK_FALSE(v.Carried());
                CHECK_FALSE(v.Thrown());
                CHECK_FALSE(s.input_off);
                CHECK_FALSE(s.put);
                CHECK_FALSE(s.velocity);
                CHECK_FALSE(s.flying);
                CHECK(v.Meter() == 0.0f);
            }
        }
        CHECK(after);
        return ends;
    };
    const auto held = [](std::uint64_t now) {
        Victim v;
        REQUIRE(v.Ask(proto::LiftAsk{1, 2, 4}, Here(), Vec3{10.5f, 0.0f, 10.0f}, now).refusal ==
                proto::LiftRefusal::none);
        v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 4, {}, {}}, now);
        return v;
    };
    SUBCASE("set down (a drop on a hit too: the carrier's game sends the landed place)") {
        std::uint64_t now = 0;
        Victim v = held(now);
        CHECK(run(v, now, 120, [&](int i, const Victim::Step&) {
                  if (i < 30) v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 4, {}, {}}, now);
                  if (i == 30) v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::landed, {2, 0, 3}, 4, {}, {}}, now);
                  return Here();
              }) == 1);
    }
    SUBCASE("thrown, its own move stopped at a wall: the flight to its release (row 412: put on the arc)") {
        std::uint64_t now = 0;
        Victim v = ThrownVictim(now, Vec3{1, 2, 3}, Vec3{6, 0, 0});
        FakeMove game;
        game.wall_x = 2.5f;
        Vec3 at{1, 2, 3};
        CHECK(run(v, now, 200, [&](int, const Victim::Step& last) {
                  if (last.velocity) at = game.Step(at, *last.velocity);
                  return At(at);
              }) == 1);
    }
    SUBCASE("thrown over the floor: the flight to its release") {
        std::uint64_t now = 0;
        Victim v = ThrownVictim(now, Vec3{1, 2, 3}, Vec3{6, 0, 0});
        FakeMove game;
        Vec3 at{1, 2, 3};
        CHECK(run(v, now, 300, [&](int, const Victim::Step& last) {
                  if (last.velocity) at = game.Step(at, *last.velocity);
                  return At(at);
              }) == 1);
    }
    SUBCASE("struggled free") {
        std::uint64_t now = 0;
        Victim v = held(now);
        CHECK(run(v, now, 120, [&](int i, const Victim::Step&) {
                  if (i == 10) v.Struggle(1000, now);
                  return Here();
              }) == 1);
    }
    SUBCASE("a disconnect: the glue's not-connected branch runs the same reset (EndOurLift) and forgets the judge") {
        std::uint64_t now = 0;
        Victim v = held(now);
        AfterLift a;
        now += kFrame;
        CHECK_FALSE(a.Frame(OurLinkInLift(v, v.Frame(Here(), now)), now));
        v.Reset();
        a.Reset();
        CHECK(v.By() == 0);
        now += kFrame;
        CHECK_FALSE(a.Frame(OurLinkInLift(v, v.Frame(Here(), now)), now));  // nothing owed twice
    }
}

namespace {
// Row 408 (Coordinator #226: every blink is a bug, rows 394/395/404). Frames of one copy's fresh remake as the
// Director runs it (FreshCopies): `create` frames from the ask to a live actor (rc8 A 6098-6182: 117 ms = 7 frames),
// `dress` frames more until its gear is on. Returns, per frame, how many actors are drawn at the copy's place, and
// which actor the copy's number draws. `fresh`: row 408's hidden spare and one-frame swap; else 844517ff8's remake
// (the copy's own actor deleted, then made again in its slot).
struct Drawn {
    int count = 0;
    int copy_actor = 0;  // 1 the lifted (old) actor, 2 the fresh one, 0 none
};
std::vector<Drawn> FreshFrames(bool fresh, int create, int dress) {
    std::vector<Drawn> out;
    if (!fresh) {
        out.push_back({0, 0});                                     // the delete: gone from the next frame
        for (int i = 0; i < create; ++i) out.push_back({0, 0});    // nothing drawn while it is made again
        for (int i = 0; i < 30; ++i) out.push_back({1, 2});
        return out;
    }
    // The spare: asked, made (hidden: parked, never drawn at the copy's place), parked frames counted, dressed.
    int spare_live = -1, parked = 0;
    bool swapped = false;
    std::uint32_t old_frames = 0;
    bool old_drawn = false;
    for (int f = 0; f < 400; ++f) {
        if (!swapped && spare_live < 0 && f >= create) spare_live = f;
        const bool live_parked = spare_live >= 0 && f > spare_live;  // (its first hide is said the frame after)
        parked = live_parked ? parked + 1 : 0;
        const bool worn_same = live_parked && f - spare_live >= dress;
        Drawn d;
        if (!swapped && FreshSwapNow(true, live_parked, static_cast<std::uint32_t>(parked), worn_same)) {
            swapped = true;
            old_drawn = true;
            old_frames = 1;
        } else if (old_drawn && old_frames >= kFreshOverlapFrames) {
            old_drawn = false;  // no target: deleted (gone from this frame at the earliest)
        } else if (old_drawn) {
            ++old_frames;
        }
        d.copy_actor = swapped ? 2 : 1;
        d.count = 1 + (old_drawn && swapped ? 1 : 0);
        out.push_back(d);
        if (swapped && !old_drawn && f > 0 && out.size() > 40) break;
    }
    return out;
}
}  // namespace

TEST_CASE("row 408: the fresh copy is swapped in with no frame where no copy is drawn (no blink)") {
    for (const int create : {1, 7, 30}) {
        for (const int dress : {0, 20, 500}) {
            CAPTURE(create);
            CAPTURE(dress);
            const auto old_rule = FreshFrames(false, create, dress);
            const auto new_rule = FreshFrames(true, create, dress);
            int old_gaps = 0;
            for (const auto& d : old_rule) old_gaps += d.count == 0 ? 1 : 0;
            CHECK(old_gaps >= 1);  // 844517ff8: deleted then made again: the blink the owner reports
            bool swapped = false;
            int frames_both = 0;
            for (const auto& d : new_rule) {
                CHECK(d.count >= 1);       // every frame a copy is drawn at the copy's place
                CHECK(d.copy_actor != 0);
                if (d.copy_actor == 2) swapped = true;
                if (swapped) CHECK(d.copy_actor == 2);  // never back to the lifted actor
                frames_both += d.count == 2 ? 1 : 0;
            }
            CHECK(swapped);  // (dressed or not: by kFreshDressMaxFrames at the latest)
            CHECK(frames_both == static_cast<int>(kFreshOverlapFrames));  // the old one stays just the overlap
        }
    }
    CHECK_FALSE(FreshSwapNow(false, true, 1000, true));  // the copy not live: no swap (its next actor is fresh anyway)
    CHECK_FALSE(FreshSwapNow(true, false, 1000, true));  // the spare not made or not parked yet
    CHECK_FALSE(FreshSwapNow(true, true, kFreshParkedFrames - 1, true));
    CHECK(FreshSwapNow(true, true, kFreshParkedFrames, true));
    CHECK_FALSE(FreshSwapNow(true, true, kFreshParkedFrames, false));  // waits for its gear ...
    CHECK(FreshSwapNow(true, true, kFreshDressMaxFrames, false));      // ... a while at most
}

// Row 409 (owner 12-02: "Both games should look identical"): our own screen draws the same carry twin of us the other
// games draw, while carried. Before: no stand-in target existed (our real Link played the Like Like's Eaten).
TEST_CASE("lift: row 409: our carried stand-in is the carry twin of our copy in the carried pose") {
    CoopPuppet::PlannerSettings s;
    s.carry_actors = {"CoopPuppet_Child_Red_Carry"};
    CoopPuppet::Planner p(s);
    const std::vector<CoopPuppet::Remote> none;
    CoopPuppet::SelfStandIn self;
    self.number = 1;
    self.show = true;
    self.position = CoopPuppet::Vec3{1, 2, 3};
    p.SetSelfStandIn(self);
    auto in = p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{1, 2, 3}, false, none, 1000, {}, {}, 0xFF3030u);
    REQUIRE(in.targets.size() == 1);
    const auto& t = in.targets[0];
    CHECK(t.number == 1);
    CHECK(t.stand_in);
    CHECK(t.actor == "CoopPuppet_Child_Red_Carry");
    REQUIRE(t.anim);
    CHECK(t.anim->name == CoopLiftPlayer::kCarriedPose);  // what the other games play for us (CarriedAnimation)
    CHECK(t.show == CoopPuppet::Show::show);
    CHECK(t.position == CoopPuppet::Vec3{1, 2, 3});
    // Parked ahead (a carry may come): made and posed, out of sight.
    self.show = false;
    p.SetSelfStandIn(self);
    in = p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{1, 2, 3}, false, none, 1100, {}, {}, 0xFF3030u);
    REQUIRE(in.targets.size() == 1);
    CHECK(in.targets[0].show == CoopPuppet::Show::hide);
    CHECK(in.targets[0].anim->name == CoopLiftPlayer::kCarriedPose);
    // No carry twin here (carry off, or a failed lift): no stand-in; our real Link keeps its own pose.
    p.SetCarryOff(true);
    CHECK(p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{1, 2, 3}, false, none, 1200, {}, {}, 0xFF3030u)
              .targets.empty());
    p.SetCarryOff(false);
    p.SetFailedLifts({"CoopPuppet_Child_Red"});
    CHECK(p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{1, 2, 3}, false, none, 1300, {}, {}, 0xFF3030u)
              .targets.empty());
    // None asked (solo, not young, nobody near): nothing.
    p.SetFailedLifts({});
    p.SetSelfStandIn(std::nullopt);
    CHECK(p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{1, 2, 3}, false, none, 1400, {}, {}, 0xFF3030u)
              .targets.empty());
    // A remote with our own number (our echo) never gets a second slot: no stand-in then.
    std::vector<CoopPuppet::Remote> echo(1);
    echo[0].number = 1;
    echo[0].scene = "Kokiri";
    echo[0].color = 0xFF3030u;
    p.SetSelfStandIn(self);
    in = p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{1, 2, 3}, false, echo, 1500, {}, {}, 0xFF3030u);
    REQUIRE(in.targets.size() == 1);
    CHECK_FALSE(in.targets[0].stand_in);
}

TEST_CASE("lift: row 409: the stand-in rule never leaves a frame with neither Link shown") {
    using CoopCarriedPose::StandIn;
    // Solo, or an adult Link: never.
    CHECK_FALSE(StandIn(false, true, true, true, true, false).want);
    CHECK_FALSE(StandIn(true, false, true, true, true, false).want);
    // A player in reach: made ahead and parked; the real Link shown.
    auto f = StandIn(true, true, true, false, false, false);
    CHECK(f.want);
    CHECK_FALSE(f.show);
    CHECK_FALSE(f.hide_real);
    // Carried: drawn; the real Link hidden only once the director drew it (an overlap frame, never a gap).
    f = StandIn(true, true, false, true, false, false);
    CHECK(f.show);
    CHECK_FALSE(f.hide_real);
    f = StandIn(true, true, false, true, true, false);
    CHECK(f.show);
    CHECK(f.hide_real);
    // The carry's end (set down, thrown, freed, a drop): the real Link shown on that frame, the stand-in still drawn
    // until the director parks it next frame (an overlap, never a blink).
    f = StandIn(true, true, true, false, true, false);
    CHECK_FALSE(f.hide_real);
    CHECK_FALSE(f.show);
    // A disconnect: nothing kept.
    f = StandIn(false, true, true, true, true, false);
    CHECK_FALSE(f.want);
    CHECK_FALSE(f.hide_real);
    // A Like Like's grab is no carry: no stand-in drawn, no hide (the real Link keeps the Like Like's Eaten).
    f = StandIn(true, true, false, false, false, false);
    CHECK_FALSE(f.show);
    CHECK_FALSE(f.hide_real);
    // Another hide owns the model bits: ours never touches them.
    CHECK_FALSE(StandIn(true, true, false, true, true, true).hide_real);
}

TEST_CASE("lift: row 409: every lift end path shows the real Link again (EndOurLift and the disconnect)") {
    std::ifstream f(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii" / "hook" / "coop_lift_player_game.cpp",
                    std::ios::binary);
    REQUIRE(f);
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string src = ss.str();
    const auto end = src.find("void EndOurLift(Glue& g) {");
    REQUIRE(end != std::string::npos);
    CHECK(src.find("g.hide_real.store(false);", end) < src.find("\n}\n", end));
    CHECK(src.find("CoopPuppet::SetSelfStandIn(std::nullopt);  // row 409: no stand-in out of a session") !=
          std::string::npos);
    CHECK(src.find("return Carried() && TheGlue().hide_real") != std::string::npos);
    // Step 5: our number reaches the look pool in a session (our stand-in's own copy) and leaves it out of one.
    CHECK(src.find("CoopLookShare::SetSelf(self);") != std::string::npos);
    CHECK(src.find("CoopLookShare::SetSelf(0);") != std::string::npos);
    // Row 410: shown, the stand-in sits at the carrier's hands, never only where our real Link is.
    const auto frame = src.find("void StandInFrame(");
    REQUIRE(frame != std::string::npos);
    CHECK(src.find("if (const auto hands = OurHoldHands()) in.position", frame) < src.find("\n}\n", frame));
}

TEST_CASE("row 414: another player's held object is held by its real Player's Lifter, never placed by us meanwhile") {
    namespace oh = CoopLiftPlayer::object_hold;
    // rc9 B: the cucco copy was teleported while its own AI flew it ('Flap'): the old rule never held it.
    CHECK(oh::HoldCommand("LiftWait"));
    CHECK(oh::HoldCommand("LiftWalk"));
    CHECK_FALSE(oh::HoldCommand("LiftThrow"));  // a throw lets go at once: the owner's flight moves it
    CHECK_FALSE(oh::HoldCommand("Lift"));
    CHECK_FALSE(oh::HoldCommand("Wait"));
    const std::uint64_t cucco = 0x104fabd490;
    CHECK(oh::Wanted(cucco, "LiftWait", false, true));
    CHECK_FALSE(oh::Wanted(0, "LiftWait", false, true));          // nothing held
    CHECK_FALSE(oh::Wanted(cucco, "Wait", false, true));          // its player put it down
    CHECK_FALSE(oh::Wanted(cucco, "LiftWait", true, true));       // a player carry has the Lifter
    CHECK_FALSE(oh::Wanted(cucco, "LiftWait", false, false));     // link gate failed: follows places
    std::array<std::uint64_t, oh::kPlayers> natively{};
    CHECK_FALSE(oh::Skip(cucco, natively));  // before the Lifter holds it: placed as before
    natively[1] = cucco;
    CHECK(oh::Skip(cucco, natively));        // held by P1's Lifter: no teleport, no speed write of ours
    CHECK_FALSE(oh::Skip(0x1050209b38, natively));
    CHECK_FALSE(oh::Skip(0, natively));
    // The same steps as the third-game carry: bind, lift, unbind; the game's own drop when no longer wanted.
    CoopLiftPlayer::ThirdHold h;
    using Do = CoopLiftPlayer::ThirdHold::Do;
    CHECK(h.Frame(true, false, false) == Do::bind);
    CHECK(h.Frame(true, false, false) == Do::lift);
    CHECK(h.Frame(true, true, false) == Do::unbind);
    CHECK(h.Frame(true, true, false) == Do::nothing);
    CHECK(h.Frame(false, true, false) == Do::let_go);  // thrown / put down: no lasting hold
    CHECK(h.Frame(false, false, false) == Do::nothing);
    CHECK_FALSE(h.Bound());
}

TEST_CASE("row 414 step 2: another player's held bomb is the game's own bomb in its real Player's Lifter") {
    namespace oh = CoopLiftPlayer::object_hold;
    // The pack's CoopShot_Bomb has no liftable (tools/puppet_pack/build.py): a Lifter cannot hold it.
    CHECK_FALSE(oh::kHeldBombStandInLiftable);
    CHECK(oh::HeldBombIsGameBomb(true, true));         // its holder's real Player can hold: the game's own bomb
    CHECK_FALSE(oh::HeldBombIsGameBomb(true, false));  // no real Player to hold it: the stand-in, placed as before
    CHECK_FALSE(oh::HeldBombIsGameBomb(false, true));  // not held: a flying bomb as before
    CHECK(oh::BombCandidate(true, true, false));
    CHECK_FALSE(oh::BombCandidate(true, true, true));   // the stand-in: never handed to a Lifter
    CHECK_FALSE(oh::BombCandidate(true, false, false)); // not made yet
    CHECK_FALSE(oh::BombCandidate(false, true, false)); // thrown: the owner's flight moves it
    // Its delete waits for the Lifter's own let-go (no actor deleted under a hold), but never for long.
    CHECK(oh::DeleteWaits(true, 0));
    CHECK(oh::DeleteWaits(true, oh::kLetGoWaitMs - 1));
    CHECK_FALSE(oh::DeleteWaits(true, oh::kLetGoWaitMs));
    CHECK_FALSE(oh::DeleteWaits(false, 0));
}

TEST_CASE("row 412 (throw-wall-412): the game's ray is built as main+0xdf610-0xdf750 builds it") {
    namespace w = CoopLiftPlayer::throw_wall;
    const std::uint64_t main = 0x8500000000ull, block = 0x9100001000ull;
    const Vec3 from{1.0f, 2.0f, 3.0f}, to{4.0f, 5.0f, 6.0f};
    const std::uint64_t mask = 0x123456789abcdefull;
    const auto b = CoopLiftPlayer::WallRayImage(main, block, from, to, mask);
    const auto u64 = [&](std::size_t at) { std::uint64_t v; std::memcpy(&v, b.data() + at, 8); return v; };
    const auto u32 = [&](std::size_t at) { std::uint32_t v; std::memcpy(&v, b.data() + at, 4); return v; };
    const auto f32 = [&](std::size_t at) { float v; std::memcpy(&v, b.data() + at, 4); return v; };
    CHECK(b.size() == 0x180);
    CHECK(u64(0x00) == main + 0x497fba0);
    CHECK(f32(0x08) == 1.0f);
    CHECK(f32(0x0c) == 2.0f);
    CHECK(f32(0x10) == 3.0f);
    CHECK(f32(0x14) == 4.0f);
    CHECK(f32(0x18) == 5.0f);
    CHECK(f32(0x1c) == 6.0f);
    CHECK(b[0x20] == 0);  // no hit yet
    CHECK(f32(0x3c) == -1.0f);
    CHECK(u32(0x40) == 0xffffffffu);
    CHECK(u64(0x60) == block + 0x128);  // into itself
    CHECK(u32(0x90) == 1);
    for (std::size_t i = 0x98; i < 0x114; ++i) CHECK(b[i] == 0);  // the memset at 0xdf66c
    CHECK(u32(0x114) == 1);
    CHECK(b[0x118] == 0);  // state bits: not skipped (bit 3), as each game caller
    CHECK(u64(0x128) == main + 0x4c31470);
    CHECK(u32(0x130) == 0xe);
    CHECK(u64(0x138) == (mask & ~std::uint64_t{0xc000}));
    CHECK(u64(0x140) == 0x07ffffffeeffffffull);
    CHECK(u64(0x148) == 0x3fffffull);
    CHECK(u64(0x150) == 0x07ffffffeeffffffull);
    CHECK(u64(0x158) == 1);
    CHECK(u64(0x160) == 0);
    CHECK(w::kMaskHitOnlyGround == 26);  // romfs RayCastLayerMask "HitOnlyGround" = RayCastLayerMaskValue 26
}

TEST_CASE("row 412 (throw-wall-412): the cast is made only when every guard reads the proven value") {
    namespace w = CoopLiftPlayer::throw_wall;
    const std::uint64_t main = 0x8500000000ull;
    CoopLiftPlayer::WallCastReads r;
    r.ray_vtable_got = main + 0x497fb90;     // the GOT word at main+0x4c7e370 (main.flat: 0x497fb90)
    r.filter_vtable_got = main + 0x4c31460;  // main+0x4cb7580
    r.singleton_got = main + 0x4e87ff0;      // main+0x4c7df00
    r.ray_cast_slot = main + 0x11fd820;      // the ray vtable's slot 0x70
    r.cast_word0 = 0x39446008;
    r.cast_word1 = 0x37180608;
    CHECK(CoopLiftPlayer::WallCastOk(main, r));
    CHECK_FALSE(CoopLiftPlayer::WallCastOk(0, r));
    auto bad = r;
    bad.ray_cast_slot += 4;
    CHECK_FALSE(CoopLiftPlayer::WallCastOk(main, bad));
    bad = r;
    bad.cast_word0 = 0xd503237f;  // another build's code
    CHECK_FALSE(CoopLiftPlayer::WallCastOk(main, bad));
    bad = r;
    bad.singleton_got = 0;
    CHECK_FALSE(CoopLiftPlayer::WallCastOk(main, bad));
    bad = r;
    bad.filter_vtable_got = main + w::kFilterVtable;  // the vtable itself, not its symbol (-0x10)
    CHECK_FALSE(CoopLiftPlayer::WallCastOk(main, bad));
}

TEST_CASE("row 412 (throw-wall-412): a ray that meets a wall stops our Link short of it, never behind its last put") {
    namespace w = CoopLiftPlayer::throw_wall;
    // One flight frame: 0.1 m along +x.
    const Vec3 last{10.0f, 1.0f, 0.0f}, next{10.1f, 1.0f, 0.0f};
    const auto r = CoopLiftPlayer::WallRayOf(last, next);
    REQUIRE(r);
    CHECK(r->len == doctest::Approx(0.1f + w::kBackM));
    CHECK(r->from[1] == doctest::Approx(1.0f + w::kBodyUpM));  // at its middle: the floor is not a wall
    CHECK(r->to[0] == doctest::Approx(10.0f + 0.1f + w::kBackM));
    CHECK(r->to[1] == doctest::Approx(1.0f + w::kBodyUpM));
    CHECK_FALSE(CoopLiftPlayer::WallStopAt(*r, false, 0.5f));    // no hit: the arc's put
    CHECK_FALSE(CoopLiftPlayer::WallStopAt(*r, true, -1.0f));    // the untouched -1: not taken
    CHECK_FALSE(CoopLiftPlayer::WallStopAt(*r, true, 1.5f));
    // A wall at the ray's end (0.4 m on): stopped kBackM short of it = the next put itself.
    auto at = CoopLiftPlayer::WallStopAt(*r, true, 1.0f);
    REQUIRE(at);
    CHECK((*at)[0] == doctest::Approx(10.1f));
    CHECK((*at)[1] == doctest::Approx(1.0f));
    // A wall right in front (0.2 m): stopped at the last put (not 0.1 m behind it).
    at = CoopLiftPlayer::WallStopAt(*r, true, 0.2f / r->len);
    REQUIRE(at);
    CHECK((*at)[0] == doctest::Approx(10.0f));
    // Started inside (the game's fraction 0): the last put.
    at = CoopLiftPlayer::WallStopAt(*r, true, 0.0f);
    REQUIRE(at);
    CHECK((*at)[0] == doctest::Approx(10.0f));
    // No move: nothing cast.
    CHECK_FALSE(CoopLiftPlayer::WallRayOf(last, last));
    // A ceiling: straight up 0.1 m, the ray goes up too, the stop is below the hit.
    const auto up = CoopLiftPlayer::WallRayOf(last, Vec3{10.0f, 1.1f, 0.0f});
    REQUIRE(up);
    at = CoopLiftPlayer::WallStopAt(*up, true, 1.0f);
    REQUIRE(at);
    CHECK((*at)[1] == doctest::Approx(1.1f));
}

TEST_CASE("row 412 (throw-wall-412): a wall stop lets the flight go there at once, and nothing lingers") {
    const float floor_y = 96.77f;
    const Vec3 hands{-117.89f, 98.04f, 58.67f};
    const Vec3 thrown_v{3.43f, 0.0f, 5.31f};
    std::uint64_t now = 0;
    Local here;
    here.self = 2;
    here.our_link = Vec3{-118.08f, floor_y, 58.38f};
    here.young = true;
    Victim v;
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 4}, here, Vec3{-118.0f, floor_y, 58.0f}, now).refusal ==
            proto::LiftRefusal::none);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, hands, 4, {}, {}}, now);
    v.Frame(here, now += kFrame);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::flying, hands, 4, thrown_v, {}}, now);
    const std::uint64_t flight = v.ThrownUs();
    REQUIRE(v.Thrown());
    auto s = v.Frame(here, now += kFrame);
    CHECK(s.flying);
    CHECK(s.put);
    CHECK_FALSE(s.wall);
    v.WallStop(flight + 1, Vec3{0.0f, 0.0f, 0.0f});  // an older/other flight's stop: not taken
    s = v.Frame(here, now += kFrame);
    CHECK(s.put);
    CHECK_FALSE(s.released);
    const Vec3 wall{-117.5f, 98.2f, 59.3f};
    v.WallStop(flight, wall);
    s = v.Frame(here, now += kFrame);
    CHECK(s.flying);
    CHECK(s.released);  // let go there: input back, gravity 1, its own fall
    REQUIRE(s.wall);
    CHECK((*s.wall)[0] == wall[0]);
    CHECK_FALSE(s.put);
    CHECK_FALSE(s.velocity);
    CHECK_FALSE(s.input_off);
    CHECK(v.By() == 0);
    CHECK_FALSE(v.Thrown());
    s = v.Frame(here, now += kFrame);  // nothing after: no put, no flight, no stop
    CHECK_FALSE(s.put);
    CHECK_FALSE(s.flying);
    CHECK_FALSE(s.released);
    CHECK_FALSE(s.wall);
    v.WallStop(flight, wall);  // a late stop after the end: ignored
    s = v.Frame(here, now += kFrame);
    CHECK_FALSE(s.released);
}
