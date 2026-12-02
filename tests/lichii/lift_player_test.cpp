// SPDX-License-Identifier: GPL-3.0-or-later
//
// Native puppets phase 3: lifting another player, the rules (coop_lift_player.h,
// docs/native-puppets.md "Lifting another player").
#include <doctest/doctest.h>

#include <string>

#include "coop_carried_pose.h"
#include "coop_lift_player.h"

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
    const auto out = lifter.Frame(kLink, {}, now += kFrame);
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
    const auto out = carry.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.3f, 0.9f, 0.0f}, false)}, now += kFrame);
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
    const auto f = fly.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.3f, 1.0f, 2.5f}, false)}, now += kFrame);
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

TEST_CASE("lift-throw-0131-2: thrown, our Link is put at the hands once, launched once, flies its own until it lands") {
    std::uint64_t now = 0;
    Victim v = ThrownVictim(now, Vec3{1, 2, 3}, Vec3{6, 0, 0});
    CHECK(v.Thrown());
    CHECK_FALSE(v.Carried());  // its samples carry its own flight, not the carried pose
    auto s = v.Frame(Here(), now += kFrame);
    REQUIRE(s.put);
    CHECK(*s.put == Vec3{1 + CoopLiftPlayer::kThrowClearM, 2, 3});  // row 384: ahead of the hands, clear of the carrier
    REQUIRE(s.launch);
    CHECK(s.launch->velocity == Vec3{6, 0, 0});
    CHECK(s.flying);
    CHECK(s.input_off);
    CHECK_FALSE(s.freed);
    // On: no place put on it any more (a late place of the lift is not taken), no answer while it flies, long past
    // kPlaceWaitUs (no places come).
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::flying, {9, 9, 9}, 4, {}, {}}, now);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::landed, {9, 9, 9}, 4, {}, {}}, now);
    v.Struggle(100, now);  // a struggle does not end a flight
    for (int i = 0; i < 120; ++i) {
        s = v.Frame(Here(), now += kFrame);
        CHECK_FALSE(s.put);
        CHECK_FALSE(s.launch);
        CHECK(s.flying);
        CHECK(s.input_off);
        CHECK_FALSE(s.freed);
    }
    CHECK(now > kPlaceWaitUs);
    // Its own Fall is over (ThrowLaunch): the lift ends, input back, no answer (the carrier let go already).
    v.ThrowLanded();
    s = v.Frame(Here(), now += kFrame);
    CHECK_FALSE(s.put);
    CHECK_FALSE(s.flying);
    CHECK_FALSE(s.input_off);
    CHECK_FALSE(s.freed);
    CHECK(v.By() == 0);
    CHECK_FALSE(v.Thrown());
}

TEST_CASE("lift-throw-0131-2: every end of a thrown flight (time, an event, down, grown up) ends it with no answer") {
    for (int end = 0; end < 4; ++end) {
        std::uint64_t now = 0;
        Victim v = ThrownVictim(now);
        REQUIRE(v.Frame(Here(), now += kFrame).launch);
        Local local = Here();
        if (end == 0) now += kThrownMaxUs;
        if (end == 1) local.event = true;
        if (end == 2) local.down = true;
        if (end == 3) local.young = false;
        const auto s = v.Frame(local, now += kFrame);
        CHECK_FALSE(s.flying);
        CHECK_FALSE(s.input_off);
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
    CHECK_FALSE(s.launch);
    REQUIRE(s.put);
    CHECK(*s.put == Vec3{1, 3, 5});
}

TEST_CASE("lift-throw-0131-2: ThrowLaunch gives the velocity until one give is made in Fall, then the game's Fall has it") {
    ThrowLaunch t;
    const Vec3 v{6, 0, 0};
    std::uint64_t now = 1'000'000;
    CHECK_FALSE(t.Frame(0, v, verb::kFall, now).give);  // no throw
    // The first frames: still the carried state (not Fall yet): given each frame.
    for (int i = 0; i < 3; ++i) {
        const auto o = t.Frame(7, v, 0, now += kFrame);
        REQUIRE(o.give);
        CHECK(*o.give == v);
        CHECK_FALSE(o.landed);
        t.Given();
    }
    // Fall: given on kFallGives more frames (the Fall has the speed from then on) ...
    auto o = t.Frame(7, v, verb::kFall, now += kFrame);
    REQUIRE(o.give);
    t.Given();
    o = t.Frame(7, v, verb::kFall, now += kFrame);
    REQUIRE(o.give);
    t.Given();
    // ... then left to the game's own Fall (its drag, gravity and collision).
    for (int i = 0; i < 20; ++i) {
        o = t.Frame(7, v, verb::kFall, now += kFrame);
        CHECK_FALSE(o.give);
        CHECK_FALSE(o.landed);
    }
    CHECK(t.Gives() == 3 + ThrowLaunch::kFallGives);
    // A give that was not made (the call missed) is asked again.
    ThrowLaunch u;
    REQUIRE(u.Frame(8, v, verb::kFall, now).give);  // not Given
    CHECK(u.Frame(8, v, verb::kFall, now += kFrame).give);
}

TEST_CASE("lift-throw-0131-2: wall in the path: the game's own Fall stops it and lands it, and the flight ends there") {
    // A wall right in front: the controller's collision stops the forward speed; our Link drops and lands (Land 32)
    // within a few frames. The flight ends at the game's own landing, wherever that is (no drawn place).
    ThrowLaunch t;
    std::uint64_t now = 0;
    for (int i = 0; i < ThrowLaunch::kFallGives; ++i) {
        REQUIRE(t.Frame(3, Vec3{6, 0, 0}, verb::kFall, now += kFrame).give);
        t.Given();
    }
    CHECK_FALSE(t.Frame(3, Vec3{6, 0, 0}, verb::kFall, now += kFrame).landed);
    const auto o = t.Frame(3, Vec3{6, 0, 0}, 32 /* Land */, now += kFrame);
    CHECK(o.landed);
    CHECK_FALSE(o.give);
    // Said once: the next frames of the same throw are nothing.
    CHECK_FALSE(t.Frame(3, Vec3{6, 0, 0}, 0, now += kFrame).landed);
    CHECK_FALSE(t.Frame(3, Vec3{6, 0, 0}, 0, now += kFrame).give);
    // A new throw starts again.
    CHECK(t.Frame(4, Vec3{6, 0, 0}, 0, now += kFrame).give);
}

TEST_CASE("lift-throw-0131-2: no floor (thrown off a ledge or into the void): the game's own Fall goes on, ends by kMaxUs") {
    ThrowLaunch t;
    std::uint64_t now = 0;
    const std::uint64_t start = now + kFrame;
    for (int i = 0; i < ThrowLaunch::kFallGives; ++i) {
        t.Frame(5, Vec3{0, 0, 6}, verb::kFall, now += kFrame);
        t.Given();
    }
    // Falling on and on: no more gives, no landing (the game's void respawn or a far floor ends it).
    while (now - start + kFrame < ThrowLaunch::kMaxUs) {
        const auto o = t.Frame(5, Vec3{0, 0, 6}, verb::kFall, now += kFrame);
        CHECK_FALSE(o.give);
        CHECK_FALSE(o.landed);
        if (o.landed) break;
    }
    // The void respawn puts our Link on the ground (not Fall any more): over. Or kMaxUs with verbs not read: over.
    CHECK(t.Frame(5, Vec3{0, 0, 6}, 0, now += kFrame).landed);
    ThrowLaunch u;
    now = 0;
    REQUIRE(u.Frame(6, Vec3{0, 0, 6}, std::nullopt, now += kFrame).give);
    u.Given();
    int gives = 1;
    bool landed = false;
    while (!landed && now < 2 * ThrowLaunch::kMaxUs) {
        const auto o = u.Frame(6, Vec3{0, 0, 6}, std::nullopt, now += kFrame);
        if (o.give) {
            u.Given();
            ++gives;
        }
        landed = o.landed;
    }
    CHECK(landed);
    CHECK(gives == ThrowLaunch::kMaxGives);  // given at most kMaxGives times when Fall is never read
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

TEST_CASE("row 384: a throw's flight starts kThrowClearM ahead of the hands along the throw, at the hands' height") {
    using CoopLiftPlayer::kThrowClearM;
    using CoopLiftPlayer::Throw;
    using CoopLiftPlayer::ThrowStart;
    // The rc4 throw: from -94.63 98.76 51.45 at 5.78 0 -2.55 m/s.
    const Vec3 at = ThrowStart(Throw{Vec3{-94.63f, 98.76f, 51.45f}, Vec3{5.78f, 0.0f, -2.55f}});
    const float flat = std::hypot(at[0] + 94.63f, at[2] - 51.45f);
    CHECK(flat == doctest::Approx(kThrowClearM).epsilon(1e-4));
    CHECK(at[1] == 98.76f);
    CHECK(at[0] > -94.63f);  // along the throw
    CHECK(at[2] < 51.45f);
    // No flat velocity (or not finite): at the hands, as before.
    CHECK(ThrowStart(Throw{Vec3{1, 2, 3}, Vec3{0, 0, 0}}) == Vec3{1, 2, 3});
    CHECK(ThrowStart(Throw{Vec3{1, 2, 3}, Vec3{std::nanf(""), 0, 1}}) == Vec3{1, 2, 3});
}
