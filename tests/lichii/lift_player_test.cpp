// SPDX-License-Identifier: GPL-3.0-or-later
//
// Native puppets phase 3: lifting another player, the rules (coop_lift_player.h,
// docs/native-puppets.md "Lifting another player").
#include <doctest/doctest.h>
#include "coop_test_paths.hpp"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <functional>
#include <string>
#include <vector>

#include "coop_carried_pose.h"
#include "coop_lift_player.h"

namespace proto = coop::protocol;
using namespace CoopLiftPlayer;

namespace {

constexpr std::uint64_t kFrame = 16'667;
const Vec3 kLink{0.0f, 0.0f, 0.0f};

// A player's copy whose age is known (child or adult: either is lifted) unless said otherwise.
// `left`: the director left it to the game (LiftYield; round 6: only such a copy is asked for).
CopyView Copy(std::uint8_t number, Vec3 drawn, std::optional<Vec3> game, bool aged = true, bool left = true) {
    return CopyView{number, drawn, game, aged, left, std::nullopt};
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
    l.aged = true;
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
    CHECK(*out.ask == proto::LiftAsk{proto::kPlayerSelf, 2, 1});  // lift-model: the first lift is number 1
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

TEST_CASE("lift player: a game that cannot hold our Link refuses at once (row 438)") {
    // Player Wolf (row 438): 'when i pick up someone it only picks up on my screen then drops them'. Real Players off
    // (the kit's default) and the carry seat off: nothing on the lifted game holds its Link, so a yes was freed
    // kNoHoldUs later with the input off meanwhile (repro-lift-0130n-1 B 11096 -> 11156). Now: refused at once.
    const proto::LiftAsk ask{1, 2};
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    {
        Victim v;
        Local l = Here();
        l.can_hold = false;
        CHECK(v.Ask(ask, l, close_by, 0).refusal == proto::LiftRefusal::not_sharing);
        CHECK(v.By() == 0);
        CHECK_FALSE(v.Carried());
        const auto s = v.Frame(l, kFrame);
        CHECK_FALSE(s.input_off);  // never taken: the input stays the player's
        CHECK_FALSE(s.freed);
    }
    {
        Victim v;  // the grown-up rule still answers first
        Local l = Here();
        l.can_hold = false;
        l.aged = false;
        CHECK(v.Ask(ask, l, close_by, 0).refusal == proto::LiftRefusal::not_young);
    }
    {
        Victim v;  // a game that can hold: as before
        Local l = Here();
        l.can_hold = true;
        CHECK(v.Ask(ask, l, close_by, 0).refusal == proto::LiftRefusal::none);
        CHECK(v.By() == 1);
    }
}

TEST_CASE("lift player: the yes is per carrier: no real Player of it, its Lifter, or our Liftable refuse (row 511)") {
    // Row 511 (design-fix-511 E2): the yes was global; velvet 0.13.2 had no real Player of the carrier (bodies held,
    // log.1 3802) and husky 0.13.4's Link had no Liftable (a seed's Player_Child pack): both said yes, never held,
    // freed 2 s later, the carrier's copy snapped back to the pick-up spot.
    using CoopLiftPlayer::CanHold;
    using CoopLiftPlayer::CarrierHere;
    using CoopLiftPlayer::HoldBlock;
    CHECK(CanHold(true, CarrierHere::ready, false, true, false) == HoldBlock::none);
    CHECK(CanHold(true, CarrierHere::ready, false, std::nullopt, false) == HoldBlock::none);  // not read: no check
    CHECK(CanHold(false, CarrierHere::ready, false, true, false) == HoldBlock::native_off);   // row 438
    CHECK(CanHold(true, CarrierHere::none, false, true, false) == HoldBlock::no_carrier);
    // fix-carry-refused-custom-models-0144: the carrier's real Player failed here: said, not 'no real Player'
    CHECK(CanHold(true, CarrierHere::none, false, true, false, true) == HoldBlock::carrier_failed);
    CHECK(CanHold(true, CarrierHere::ready, false, true, false, true) == HoldBlock::none);  // back again: it holds
    CHECK(std::string(CoopLiftPlayer::HoldBlockText(HoldBlock::carrier_failed)).find("failed") != std::string::npos);
    CHECK(CanHold(true, CarrierHere::none, true, true, false) == HoldBlock::bodies_held);    // velvet
    CHECK(CanHold(true, CarrierHere::no_lifter, false, true, false) == HoldBlock::carrier_no_lifter);
    CHECK(CanHold(true, CarrierHere::ready, false, false, false) == HoldBlock::no_liftable);  // husky
    // The seat ride needs neither the carrier's Lifter nor our Liftable.
    CHECK(CanHold(false, CarrierHere::none, true, false, true) == HoldBlock::none);
    // Each block has its own text (the refusal line names the cause).
    CHECK(std::string(CoopLiftPlayer::HoldBlockText(HoldBlock::bodies_held)).find("restart") != std::string::npos);
    CHECK(std::string(CoopLiftPlayer::HoldBlockText(HoldBlock::no_liftable)).find("Liftable") != std::string::npos);

    // A carrier with no real Player here gets not_sharing at once: no carry, input never off, nothing to free.
    const proto::LiftAsk ask{1, 2};
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    for (const auto block : {CanHold(true, CarrierHere::none, true, true, false),
                             CanHold(true, CarrierHere::ready, false, false, false)}) {
        Victim v;
        Local l = Here();
        l.can_hold = block == HoldBlock::none;
        CHECK(v.Ask(ask, l, close_by, 0).refusal == proto::LiftRefusal::not_sharing);
        CHECK(v.By() == 0);
        const auto s = v.Frame(l, kFrame);
        CHECK_FALSE(s.input_off);
        CHECK_FALSE(s.freed);
    }
}

TEST_CASE("lift player: carry-form: a player in an enemy form is not lifted (busy)") {
    // owner 12-04: "the carry prompt should go away when you're a form"; a formed player is neither carried nor carries.
    const proto::LiftAsk ask{1, 2};
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    {
        Victim v;
        Local l = Here();
        l.formed = true;
        CHECK(v.Ask(ask, l, close_by, 0).refusal == proto::LiftRefusal::busy);
        CHECK(v.By() == 0);
        CHECK_FALSE(v.Carried());
        const auto s = v.Frame(l, kFrame);
        CHECK_FALSE(s.input_off);
    }
    {
        Victim v;  // back to Link: lifted as before
        Local l = Here();
        l.formed = false;
        CHECK(v.Ask(ask, l, close_by, 0).refusal == proto::LiftRefusal::none);
        CHECK(v.By() == 1);
    }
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
    // Another player's place is not taken.
    v.Place(proto::LiftPlace{3, 2, proto::LiftPhase::held, {9, 9, 9}, 0, {}, {}}, now);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 0, {}, {}}, now);
    s = v.Frame(Here(), now += kFrame);
    CHECK(s.input_off);
    CHECK(v.Carried());
    // Landed (set down: the carrier copy's Lifter let go): input back, the lift over (no freed answer).
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::landed, {1, 0, 7}, 0, {}, {}}, now);
    s = v.Frame(Here(), now += kFrame);
    CHECK_FALSE(s.input_off);
    CHECK_FALSE(s.freed);
    CHECK(v.By() == 0);
    s = v.Frame(Here(), now += kFrame);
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
        while (!freed && now < kLongHoldUs) {
            now += 100'000;
            v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 0, {}, {}}, now);
            freed = v.Frame(Here(), now).freed.has_value();
        }
        CHECK_FALSE(freed);  // row 419: held as long as the carrier holds
        CHECK(v.Carried());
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

// Owner rule (2026-12-14, build-carry-any-age-0144; young-only before): every age lifts every age, carried as Ruto.
// Only a copy whose player's age is not known yet is never asked for.

TEST_CASE("lift player: a copy whose age is not known is never asked for, and logs nothing") {
    Lifter lifter = Lifting();
    std::uint64_t now = 0;
    for (int i = 0; i < 10; ++i) {
        const CopyView unknown = Copy(2, {0.5f, 0.0f, 0.0f}, Vec3{0.3f, 0.9f, 0.0f}, false);
        const auto out = lifter.Frame(kLink, {unknown}, now += kFrame);
        CHECK_FALSE(out.ask);
        CHECK_FALSE(out.place);
        CHECK(out.rose_alone == 0);  // no probe line either: nothing happens at all
    }
    CHECK(lifter.Held() == 0);
    // Not our own lift either: still no line for an age not known.
    Lifter idle;
    CHECK(idle.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.3f, 0.9f, 0.0f}, false)}, kFrame).rose_alone == 0);
    // The same player's age known again (re-read every frame): asked as usual.
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    CHECK(lifter.Frame(kLink, {Lifted()}, now += kFrame).ask);
}

TEST_CASE("lift player: every age pair lifts (owner 2026-12-14): the rules hold no age kind, only whether it is known") {
    // LiftableCopy: the pack's young and adult puppet copies are both left to the game's lift; their no-lift twins
    // and the real Player stand-ins never.
    CHECK(LiftableCopy("CoopPuppet_Child_Red"));
    CHECK(LiftableCopy("CoopPuppet_Adult_Red"));
    CHECK(LiftableCopy("CoopPuppet_Adult_Pvp"));
    CHECK_FALSE(LiftableCopy("CoopPuppet_Adult_Red_NoLift"));
    CHECK_FALSE(LiftableCopy("CoopPuppet_Child_NoLift_Pvp"));
    CHECK_FALSE(LiftableCopy("CoopNative_Adult"));
    CHECK_FALSE(LiftableCopy("Player_Adult"));
    // An adult player's copy (its age known) is asked for exactly as a young one's.
    Lifter lifter = Lifting();
    std::uint64_t now = 0;
    const CopyView adult = Copy(2, {0.5f, 0.0f, 0.0f}, Vec3{0.3f, 0.9f, 0.0f}, true);
    lifter.Frame(kLink, {adult}, now += kFrame);
    CHECK(lifter.Frame(kLink, {adult}, now += kFrame).ask);
    // An adult lifted game (its age read) says yes.
    Victim v;
    Local grown_up = Here(2);
    grown_up.aged = true;
    CHECK(v.Ask(proto::LiftAsk{1, 2, 0}, grown_up, Vec3{10.5f, 0.0f, 10.0f}, 0).refusal == proto::LiftRefusal::none);
    CHECK(v.Carried());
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
    // Carried, then its age not known: one landed place where we last had it, then let go.
    Lifter carry = Lifting();
    carry.Frame(kLink, {Lifted()}, now += kFrame);
    REQUIRE(carry.Frame(kLink, {Lifted()}, now += kFrame).ask);
    carry.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 0}, now);
    REQUIRE(carry.Frame(kLink, {Lifted()}, now += kFrame).place);
    // Row 402: age not known for kLostUs running (one frame's word is not enough).
    const std::uint64_t grown = now + kFrame;
    for (now = grown; now - grown < kLostUs; now += kFrame) {
        CHECK_FALSE(carry.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.3f, 0.9f, 0.0f}, false)}, now).place);
    }
    const auto out = carry.Frame(kLink, {Copy(2, {0.5f, 0, 0}, Vec3{0.3f, 0.9f, 0.0f}, false)}, now);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::landed);
    CHECK(out.place->position == Vec3{0.3f, 0.9f, 0.0f});
    CHECK(carry.Held() == 0);
    // Flying when its age stops being known: the same.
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

TEST_CASE("lift player: the lifted game refuses only while its own age is not read (not_young)") {
    Victim v;
    Local adult = Here(2);
    adult.aged = false;
    const auto a = v.Ask(proto::LiftAsk{1, 2, 0}, adult, Vec3{10.5f, 0.0f, 10.0f}, 0);
    CHECK(a.refusal == proto::LiftRefusal::not_young);
    CHECK(a.lifter == 1);
    CHECK_FALSE(v.Carried());
    CHECK_FALSE(v.Frame(adult, kFrame).input_off);  // nothing taken: input stays ours
    // Age not read when the ask lands: the answer is the game's now.
    Victim w;
    Local grown = Here(2);
    grown.aged = false;
    CHECK(w.Ask(proto::LiftAsk{1, 2, 0}, grown, Vec3{10.5f, 0.0f, 10.0f}, 0).refusal == proto::LiftRefusal::not_young);
    // Age read (child or adult alike: Local has no age kind at all): yes.
    CHECK(w.Ask(proto::LiftAsk{1, 2, 0}, Here(2), Vec3{10.5f, 0.0f, 10.0f}, 0).refusal == proto::LiftRefusal::none);
}

TEST_CASE("lift player: age not read while lifted, the lifted game frees itself (not_young) and its Link is its own") {
    Victim v;
    std::uint64_t now = 0;
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 0}, Here(2), Vec3{10.5f, 0.0f, 10.0f}, now).refusal == proto::LiftRefusal::none);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, Vec3{10.3f, 0.9f, 10.0f}, 0, {}, {}}, now += kFrame);
    CHECK(v.Frame(Here(2), now).input_off);
    CHECK(v.Carried());
    Local grown = Here(2);
    grown.aged = false;
    const auto step = v.Frame(grown, now += kFrame);
    REQUIRE(step.freed);
    CHECK(step.freed->refusal == proto::LiftRefusal::not_young);
    CHECK(step.freed->lifter == 1);
    CHECK_FALSE(step.input_off);  // input back: our Link falls and lands by its own controller
    CHECK_FALSE(v.Carried());
    // Places that still come are ignored.
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, Vec3{10.3f, 0.9f, 10.0f}, 0, {}, {}}, now += kFrame);
    CHECK_FALSE(v.Frame(grown, now).input_off);
}

TEST_CASE("lift player: carried as Ruto: Link's own Ruto carry counts as a lift, and the carried pose") {
    CHECK(OurLinkLifts(std::string_view("Lift_Up_Ruto")));
    CHECK(OurLinkLifts(std::string_view("Lift_Ready_Ruto")));
    CHECK(OurLinkLifts(std::string_view("Pose_Ruto")));
    CHECK(OurLinkLifts(std::string_view("Pose_Ruto_Run")));
    CHECK_FALSE(OurLinkLifts(std::string_view("Pose_Bow")));
    // design-carry-free-actions P3: this build sends no carried pose (CarriedAnimation is gone); "Eaten" is only
    // what older builds send, shown as the stand (ShownCommand).
    CHECK(kCarriedPose == "Eaten");
}

TEST_CASE("lift player: fix-carry-hookshot-pull, a held Link's hookshot that bites frees the carry") {
    const auto lifted = [](Victim& v, std::uint64_t now) {
        REQUIRE(v.Ask(proto::LiftAsk{1, 2, 0}, Here(), Vec3{10.5f, 0.0f, 10.0f}, now).refusal == proto::LiftRefusal::none);
        v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 0, {}, {}}, now);
    };
    const auto shooting = [](std::optional<std::int32_t> state, std::int32_t main = verb::kHookshotShoot) {
        Local l = Here();
        l.main_verb = main;
        l.hook_state = state;
        return l;
    };
    // The game's own selector (hookshotshoot.module node 4): 0 done, 2 flying, 3 the pull, 4 hit a thing.
    CHECK(hook_state::kTryGet == 0x2e00b00);
    CHECK(hook_state::kActorComponents == 0x270);
    CHECK(hook_state::kComponentEquipmentUser == 0x200);
    CHECK(hook_state::kPull == 3);
    // Read only while carried with the shot as the main verb.
    CHECK(HookStateWanted(true, verb::kHookshotShoot));
    CHECK_FALSE(HookStateWanted(false, verb::kHookshotShoot));
    CHECK_FALSE(HookStateWanted(true, verb::kWait));
    CHECK_FALSE(HookStateWanted(true, std::nullopt));
    CHECK(HookPulls(verb::kHookshotShoot, hook_state::kPull));
    for (const std::int32_t s : {hook_state::kDone, hook_state::kFlying, hook_state::kHitThing, 1, 5}) {
        CHECK_FALSE(HookPulls(verb::kHookshotShoot, s));
    }
    CHECK_FALSE(HookPulls(verb::kHookshotShoot, std::nullopt));
    CHECK_FALSE(HookPulls(verb::kWait, hook_state::kPull));  // a stale state after the shot: no free
    CHECK_FALSE(HookPulls(std::nullopt, hook_state::kPull));
    {
        // Aim, fly, hit a thing: still held. The bite (3): freed at once, as a struggle, with the regrab guard.
        Victim v;
        lifted(v, 0);
        std::uint64_t now = 0;
        for (const auto state : {std::optional<std::int32_t>{}, std::optional<std::int32_t>{hook_state::kFlying},
                                 std::optional<std::int32_t>{hook_state::kHitThing}}) {
            now += 16'000;
            v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 0, {}, {}}, now);
            const auto s = v.Frame(shooting(state), now);
            CHECK_FALSE(s.freed);
            CHECK_FALSE(s.hooked);
            CHECK(s.input_off);
            CHECK(v.By() == 1);
        }
        now += 16'000;
        const auto s = v.Frame(shooting(hook_state::kPull), now);
        REQUIRE(s.freed);
        CHECK(s.hooked);
        CHECK_FALSE(s.struggled);
        CHECK(*s.freed == proto::LiftAnswer{proto::kPlayerSelf, 1, proto::LiftRefusal::freed, 0});
        CHECK_FALSE(s.input_off);
        CHECK(v.By() == 0);
        CHECK(v.Ask(proto::LiftAsk{1, 2, 0}, Here(), Vec3{10.5f, 0.0f, 10.0f}, now + 1).refusal ==
              proto::LiftRefusal::busy);
        CHECK(v.Ask(proto::LiftAsk{1, 2, 0}, Here(), Vec3{10.5f, 0.0f, 10.0f}, now + kFreeGraceUs).refusal ==
              proto::LiftRefusal::none);
    }
    {
        // A pull state read while the main verb is no longer the shot (a stale read): held on.
        Victim v;
        lifted(v, 0);
        const auto s = v.Frame(shooting(hook_state::kPull, verb::kWait), 16'000);
        CHECK_FALSE(s.freed);
        CHECK(v.By() == 1);
    }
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
        CHECK(now < kLongHoldUs);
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
        CHECK(now < kLongHoldUs);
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
    CHECK(LiftableCopy("CoopPuppet_Adult_Red"));  // build-carry-any-age-0144: every age is lifted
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
    CHECK(LiftKeyed(2, false, "CoopPuppet_Adult_Green"));           // an adult's copy too (every age lifts)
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
    SUBCASE("its age not known by its presence") {
        CopyView c = Copy(2, floor, hands, false);
        CHECK(Said(l, c).find("age not known") != std::string::npos);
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

// lift-model: the carried-thing model of our player lift. Each lift has a number; a stale answer or
// place of an older lift never ends the next one; the game lets go of a held copy by its own drop.
TEST_CASE("lift-model: a late 'freed' of the last lift does not end the next one") {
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

TEST_CASE("lift-model: the lift count goes on over a reset (a reconnect)") {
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

TEST_CASE("lift-model: the lifted game echoes the lift and takes only its places") {
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    Victim v;
    // A refusal names the asked lift too.
    Local unread = Here();
    unread.aged = false;
    CHECK(v.Ask(proto::LiftAsk{1, 2, 4}, unread, close_by, 0) ==
          proto::LiftAnswer{proto::kPlayerSelf, 1, proto::LiftRefusal::not_young, 4});
    std::uint64_t now = kFrame;
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 5}, Here(), close_by, now) ==
            proto::LiftAnswer{proto::kPlayerSelf, 1, proto::LiftRefusal::none, 5});
    CHECK(v.Lift() == 5);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 5, {}, {}}, now += kFrame);
    // Lift 4's late 'landed' does not end lift 5.
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::landed, {9, 9, 9}, 4, {}, {}}, now += kFrame);
    auto s = v.Frame(Here(), now);
    CHECK(s.input_off);
    CHECK(v.By() == 1);
    // Freed (no place for kPlaceWaitUs): the answer names lift 5.
    s = v.Frame(Here(), now + kPlaceWaitUs);
    REQUIRE(s.freed);
    CHECK(*s.freed == proto::LiftAnswer{proto::kPlayerSelf, 1, proto::LiftRefusal::freed, 5});
    CHECK(v.Lift() == 0);
}

TEST_CASE("lift-model: SameLift: 0 (a game before the number) matches any") {
    CHECK(SameLift(3, 3));
    CHECK_FALSE(SameLift(3, 4));
    CHECK(SameLift(0, 4));
    CHECK(SameLift(4, 0));
}

TEST_CASE("row 448: no let-go call while our own event (a loading zone, door, warp) holds our Link") {
    // owner-0140 crash: carried into the Market loading zone, kLetGo ran inside the scene exit.
    CHECK(release::WaitsForEvent(true, true));        // held in our event: the game's event keeps the carry
    CHECK_FALSE(release::WaitsForEvent(true, false));  // held, no event: the let-go as before (LetGo::Frame)
    CHECK_FALSE(release::WaitsForEvent(false, true));  // not held: nothing to wait for (hidden/parked as before)
    CHECK_FALSE(release::WaitsForEvent(false, false));
    static_assert(release::WaitsForEvent(true, true), "constexpr");
}

TEST_CASE("row 448 third games: a donor a carrier holds is not let go, parked or deleted inside our own event") {
    // The director is not built in the unit tests, so its source is checked: ThirdLetGoFirst asks no carrier let-go
    // (third_going stays false) and waits while our event runs, as LetGoFirst does for our own Link's Lifter.
    std::ifstream f(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii" / "hook" / "coop_puppet.cpp",
                    std::ios::binary);
    REQUIRE(f);
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string src = ss.str();
    const auto at = src.find("bool Director::ThirdLetGoFirst(");
    REQUIRE(at != std::string::npos);
    const std::string body = src.substr(at, src.find("\n}\n", at) - at);
    const auto wait = body.find("release::WaitsForEvent(true, input_.local_event)");
    REQUIRE(wait != std::string::npos);
    CHECK(wait < body.find("slot.third_going = true;"));
    // A drop already asked is left as it is (review: reset, the carry was wanted again inside the event).
    CHECK(body.substr(wait, body.find("return true;", wait) - wait).find("third_going = false") == std::string::npos);
    // ThirdHoldCall makes no carrier call (take, let-go, throw) in our event, before any of them is built.
    const auto hold = src.find("std::optional<Call> Director::ThirdHoldCall(");
    REQUIRE(hold != std::string::npos);
    const std::string hold_body = src.substr(hold, src.find("\n}\n", hold) - hold);
    const auto gate = hold_body.find("if (input_.local_event) {");
    REQUIRE(gate != std::string::npos);
    CHECK(gate < hold_body.find("SelfThrow::Do"));
    CHECK(gate < hold_body.find("third_hold.Frame("));
    // A carrier deleted in our event waits (no ending let-go call inside it).
    const auto del = src.find("if (input_.local_event) return std::nullopt;");
    REQUIRE(del != std::string::npos);
    CHECK(del < src.find("ThirdHoldCall(slot, guest, true)"));
}

TEST_CASE("lift-model: a held copy is let go by the game's own drop before it is placed, parked or deleted") {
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

// lift-model-b: a third game sees another pair's lift by the server's copies of its places and its end.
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
    // An answer that ends it (struggled free, a drop, a revive, age not read): only that lift's.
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

TEST_CASE("lift-model-b step 2: a carrier's Lifter takes the donor by the game's own carry and drops it at every end") {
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

TEST_CASE("lift-model-b step 2: the link gate takes a donor only when its record names it with its generation") {
    CHECK(LinkGateOk(0x1000, 0x1000, 7, 7));
    CHECK_FALSE(LinkGateOk(0x1000, 0x2000, 7, 7));       // the record is another actor's
    CHECK_FALSE(LinkGateOk(0x1000, 0x1000, 6, 7));       // an older generation
    CHECK_FALSE(LinkGateOk(0, 0, 7, 7));                 // no actor
    CHECK_FALSE(LinkGateOk(0x1000, 0x1000, 0xffffffffu, 0xffffffffu));  // a dead link's generation
    CHECK(third_hold::kLinkGeneration == 0x1ffffffffull);  // main+0x8954a0's one store at +0x10
}

TEST_CASE("fix-carry-gate-line-0145: a failed link gate names what failed") {
    LinkGate g;
    g.actor = 0x1000;
    CHECK(g.Why() == "the link gate failed: the link vtables not read");
    g.vtables = true;
    CHECK(g.Why() == "the link gate failed: its record not read");
    g.read = true;
    g.record_generation = 6;
    g.actor_generation = 7;
    CHECK(g.Why() == "the link gate failed: its record names no actor");
    g.record_actor = 0x2000;
    CHECK(g.Why() == "the link gate failed: its record names another actor 0x2000");
    g.record_actor = 0x1000;
    CHECK_FALSE(g.Ok());
    CHECK(g.Why() == "the link gate failed: its record has generation 6, the actor 7");
    g.record_generation = g.actor_generation = 0xffffffffu;
    CHECK(g.Why() == "the link gate failed: the actor has no generation (gone)");
    g.record_generation = g.actor_generation = 7;
    CHECK(g.Ok());
    CHECK(g.Why().empty());
    g.actor = 0;
    CHECK(g.Why() == "the link gate failed: no actor");
}

TEST_CASE("fix-carry-gate-line-0145: a carry not held is said only when it lasts, once, and once when it is over") {
    using S = FallbackWatch::Say;
    FallbackWatch w;
    std::uint64_t frame = 100;
    auto run = [&](int frames, std::uint64_t key, HoldState state) {  // the says of these frames, in order
        std::vector<S> said;
        for (int i = 0; i < frames; ++i) {
            ++frame;
            // The director asks a slot again after each call of the same frame: it counts once.
            for (int ask = 0; ask < 3; ++ask) {
                if (const S s = w.Frame(frame, key, state); s != S::nothing) said.push_back(s);
            }
        }
        return said;
    };
    SUBCASE("a donor going is no failure, however long") {
        CHECK(ThirdHoldState(true, true, true, false) == HoldState::waiting);
        CHECK(ThirdHoldState(true, true, true, true) == HoldState::waiting);
        CHECK(run(10 * kFallbackFrames, 3, ThirdHoldState(true, true, true, false)).empty());
        // Nor the old one let go before the new one is taken.
        CHECK(ThirdHoldState(false, false, true, false) == HoldState::waiting);
    }
    SUBCASE("one bad frame, or many apart, is not said") {
        for (int i = 0; i < 2 * kFallbackFrames; ++i) {
            CHECK(run(1, 3, ThirdHoldState(true, false, true, false)).empty());
            CHECK(run(1, 3, ThirdHoldState(true, false, true, true)).empty());
        }
        CHECK(run(kFallbackFrames - 1, 3, HoldState::failing).empty());
        CHECK(run(1, 3, HoldState::ok).empty());  // (and nothing to say over)
    }
    SUBCASE("a lasting failure: one line, one more when it is over, then silent for this carry") {
        CHECK(ThirdHoldState(true, false, false, true) == HoldState::failing);
        CHECK(run(kFallbackFrames - 1, 3, HoldState::failing).empty());
        CHECK(run(1, 3, HoldState::failing) == std::vector<S>{S::failed});
        CHECK(w.Frames() == kFallbackFrames);
        CHECK(run(kFallbackFrames, 3, HoldState::failing).empty());
        CHECK(run(1, 3, HoldState::waiting).empty());  // going: not over yet
        CHECK(run(5, 3, HoldState::ok) == std::vector<S>{S::recovered});
        CHECK(w.Frames() == 2 * kFallbackFrames);
        CHECK(run(3 * kFallbackFrames, 3, HoldState::failing).empty());
        CHECK(run(5, 3, HoldState::ok).empty());
        // Another carry, or the same player again after this one ended: said again.
        CHECK(run(kFallbackFrames, 4, HoldState::failing) == std::vector<S>{S::failed});
        CHECK(run(1, 0, HoldState::failing).empty());
        CHECK(run(kFallbackFrames, 4, HoldState::failing) == std::vector<S>{S::failed});
    }
    SUBCASE("our own Link: said before the Victim frees it, at 30 frames a second too") {
        CHECK(static_cast<std::uint64_t>(kOurFallbackFrames) * 33'334 < kNoHoldUs);
    }
}

TEST_CASE("fix-carry-gate-line-0145: the director says every hold and ride fallback through the watch") {
    std::ifstream f(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii" / "hook" / "coop_puppet.cpp",
                    std::ios::binary);
    REQUIRE(f);
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string src = ss.str();
    CHECK(src.find("\"the link gate failed\"") == std::string::npos);  // never without its reason
    for (const char* call : {"ThirdHoldCall", "SeatRideCall", "GrabRideCall", "HorseRideCall", "ObjectHoldCall"}) {
        CAPTURE(call);
        const auto at = src.find(std::string("std::optional<Call> Director::") + call + "(");
        REQUIRE(at != std::string::npos);
        const std::string body = src.substr(at, src.find("\n}\n", at) - at);
        CHECK(body.find("_watch.Frame(") != std::string::npos);
        CHECK(body.find("link.Why()") != std::string::npos);
    }
    const auto third = src.find("std::optional<Call> Director::ThirdHoldCall(");
    CHECK(src.find("ThirdHoldState(now == carried, going, lifter_read, gate)", third) != std::string::npos);
}

TEST_CASE("lift-model-b step 2 (review-c123-35): a held donor stays left to the game while its carrier gets no call, and is freed on every end") {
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

TEST_CASE("warp-while-carried: a carrier's real Player lets go before it is parked, and never rises with a held Link") {
    using D = ThirdHold::Do;
    using third_hold::HoldKept;
    using third_hold::ParkOf;
    using third_hold::ParkStep;
    // One carrier copy as Director::NewFrame (the park) and ThirdHoldCall (the hold) step it, a frame each. The held
    // Link follows the carrier's hand: `top` is the highest place of the carrier copy while its Lifter holds.
    struct Game {
        ThirdHold h;
        bool parked = false, held = false, last_held = false;
        ParkStep step = ParkStep::park;
        float top = 0.0f;
        int let_go_in_event = 0, takes = 0;
        void Frame(bool park_wanted, bool our_event, bool carry) {
            if (park_wanted) {
                step = ParkOf(parked, last_held || h.Bound(), our_event);
                if (step == ParkStep::park) parked = true;
            } else {
                step = ParkStep::park;
                parked = false;
            }
            if (held) top = std::max(top, parked ? 500.0f : 0.0f);
            if (our_event) return;  // row 448: no carrier call at all
            const D d = h.Frame(carry && HoldKept(step, parked, held), held, false, !held && parked);
            last_held = held;
            if (d == D::lift) { held = true; ++takes; }
            if (d == D::let_go) held = false;
        }
        void Take() {
            for (int i = 0; i < 6; ++i) Frame(false, false, true);
            REQUIRE(held);
            REQUIRE(last_held);
        }
    };
    {   // lane 209 A 40504: the carrier's boss intro (their cutscene) while the carry goes on.
        Game g;
        g.Take();
        for (int i = 0; i < 60; ++i) g.Frame(true, false, true);
        CHECK(g.top == 0.0f);  // (before: 500, our Link at y 587)
        CHECK_FALSE(g.held);
        CHECK(g.parked);
        for (int i = 0; i < 6; ++i) g.Frame(false, false, true);  // the intro over, the carry still on: held again
        CHECK(g.held);
        CHECK(g.takes == 2);
    }
    {   // our own warp, door or void-out while carried: no let-go inside it (row 448), so no park under the hold.
        Game g;
        g.Take();
        for (int i = 0; i < 60; ++i) g.Frame(true, true, false);
        CHECK(g.top == 0.0f);
        CHECK(g.held);
        CHECK_FALSE(g.parked);
        for (int i = 0; i < 6; ++i) g.Frame(true, false, false);  // the event over in the same scene: let go, then parked
        CHECK_FALSE(g.held);
        CHECK(g.parked);
        CHECK(g.top == 0.0f);
    }
    {   // the park asked on every step of a take (bound, lifted but not read yet): never up there with our Link.
        for (int at = 0; at < 5; ++at) {
            CAPTURE(at);
            Game g;
            for (int i = 0; i < at; ++i) g.Frame(false, false, true);
            for (int i = 0; i < 20; ++i) g.Frame(true, false, true);
            CHECK(g.top == 0.0f);
            CHECK_FALSE(g.held);
            CHECK(g.parked);
        }
    }
    // Nothing held: parked at once, as before.
    CHECK(ParkOf(false, false, false) == ParkStep::park);
    CHECK(ParkOf(false, false, true) == ParkStep::park);
}

TEST_CASE("lift-model-b (review-c123-35 nit): a carrier that goes idle without a delete starts its next carry clean") {
    using D = ThirdHold::Do;
    // A carrier mid-carry: bound cell, carries P2, its Lifter held P2's donor when last read, the gate line said.
    ThirdHold h;
    std::uint8_t carried = 2;
    FallbackWatch gate_watch;
    for (int f = 1; f <= kFallbackFrames; ++f) gate_watch.Frame(static_cast<std::uint64_t>(f), 2, HoldState::failing);
    REQUIRE(gate_watch.Frames() == kFallbackFrames);
    bool last_held = true;
    bool going = true;  // (a donor's flag; the same slot rule)
    CHECK(h.Frame(true, false, false) == D::bind);
    REQUIRE(h.Bound());
    // The actor is gone (state 7, or freed and its address reused as our Link): live -> idle, no delete path.
    // Before the fix the slot kept all of it: re-made live, it said it held P2 before its new Lifter was read,
    // and its first try was a lift on a cell never bound for the new carry.
    CHECK(CarrierHolds(true, carried, 2, last_held, h.GaveUp()));
    ForgetThirdCarry(h, carried, gate_watch, last_held, going);  // the slot loop, for any slot not live
    CHECK(carried == 0);
    CHECK(gate_watch.Frames() == 0);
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
    FallbackWatch g2;
    bool l2 = true, o2 = false;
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

TEST_CASE("lift-throw-0131-2 / carry-fable S3: thrown, one flying place from the hands with the MEASURED velocity") {
    std::uint64_t now = 0;
    Lifter l = Carrying(now);
    REQUIRE(l.Now() == Lifter::State::holding);
    // The throw verb runs while the copy is still in the hands: held, nothing thrown yet.
    l.SetOurLift(OurLift::releasing);
    l.SetOurThrow(true);
    auto out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::held);
    CHECK_FALSE(out.place->velocity);
    CHECK_FALSE(out.thrown);
    // The game lets go: plain flying places (still held on the thrown game) while our game's own throw moves the copy
    // for kThrowMeasureUs; then ONE flying place at the hands with the velocity measured from the let-go, and our
    // lift is over (the copy follows the thrown player's own samples again: Held 0, so the director places it).
    out = l.Frame(kLink, {LetGoCopy()}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::flying);
    CHECK_FALSE(out.place->velocity);
    CHECK_FALSE(out.thrown);
    out = l.Frame(kLink, {LetGoCopy(Vec3{0.1f, 1.225f, 0.0f})}, now += kFrame);  // 16.7 ms: not yet
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::flying);
    CHECK_FALSE(out.place->velocity);
    CHECK_FALSE(out.thrown);
    out = l.Frame(kLink, {LetGoCopy(Vec3{0.2f, 1.25f, 0.0f})}, now += kFrame);  // 33.3 ms
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::flying);
    CHECK(out.place->lifted == 2);
    CHECK(out.place->position == Vec3{0.0f, 1.2f, 0.0f});
    REQUIRE(out.place->velocity);  // 0.2 m across and 0.05 m up in two frames
    const float two_frames = 2.0f * static_cast<float>(kFrame) / 1e6f;
    CHECK((*out.place->velocity)[0] == doctest::Approx(0.2f / two_frames).epsilon(1e-3));
    CHECK((*out.place->velocity)[1] == doctest::Approx(0.05f / two_frames).epsilon(1e-3));
    CHECK((*out.place->velocity)[2] == doctest::Approx(0.0f));
    CHECK(out.thrown);
    CHECK(l.Held() == 0);
    CHECK(l.Now() == Lifter::State::idle);
    // interactions-smooth P1: the same mark on the next kMarkRepeat-1 frames; then no more places for that lift,
    // wherever the copy goes; it is not asked again while it flies.
    l.SetOurLift(OurLift::none);
    l.SetOurThrow(false);
    for (int i = 0; i < 30; ++i) {
        out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.1f * i, 1.0f, 0.0f})}, now += kFrame);
        CHECK(out.place.has_value() == (i < kMarkRepeat - 1));
        if (out.place) {
            CHECK(out.repeat);
            CHECK(out.thrown);
            CHECK(out.place->position == Vec3{0.0f, 1.2f, 0.0f});
        }
        CHECK_FALSE(out.ask);
    }
}

TEST_CASE("lift-throw-0131-2: a set-down or a drop by a hit is not thrown: the game's place, no velocity, as before") {
    for (const bool hit : {false, true}) {
        std::uint64_t now = 0;
        Lifter l = Carrying(now);
        l.SetOurThrow(false);  // Put 49, or sub LiftDrop 26: never the throw verb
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

TEST_CASE("lift-throw-0131-2: the throw verb a little after the let-go still throws from the hands, late not") {
    SUBCASE("within kLatchUs") {
        std::uint64_t now = 0;
        Lifter l = Carrying(now);
        l.SetOurLift(OurLift::none);  // released by the verbs (no lift verb)
        l.SetOurThrow(false);
        auto out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
        REQUIRE(out.place);
        CHECK(out.place->phase == proto::LiftPhase::flying);
        CHECK_FALSE(out.place->velocity);
        l.SetOurThrow(true);
        out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.1f, 0.0f})}, now += kFrame);
        REQUIRE(out.place);  // one frame after the let-go: measured over kThrowMeasureUs, not yet
        CHECK_FALSE(out.thrown);
        CHECK_FALSE(out.place->velocity);
        out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.3f, 1.25f, 0.0f})}, now += kFrame);
        REQUIRE(out.place);
        CHECK(out.thrown);
        REQUIRE(out.place->velocity);
        CHECK((*out.place->velocity)[0] == doctest::Approx(0.3f / (2.0f * static_cast<float>(kFrame) / 1e6f)).epsilon(1e-3));
        CHECK((*out.place->velocity)[1] == doctest::Approx(0.0f));
        CHECK(out.place->position == Vec3{0.0f, 1.25f, 0.0f});  // from the hands at the let-go
        CHECK(l.Held() == 0);
    }
    SUBCASE("after the landed place (row 507 B T5)") {
        // The lift ends at its landed place (the copy still kRestFrames): a 46 after it is no throw of this lift.
        std::uint64_t now = 0;
        Lifter l = Carrying(now);
        l.SetOurLift(OurLift::none);
        l.SetOurThrow(false);
        const auto c = Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f});
        auto out = l.Frame(kLink, {c}, now += kFrame);
        for (int i = 0; i < kRestFrames + 1 && !(out.place && out.place->phase == proto::LiftPhase::landed); ++i) {
            out = l.Frame(kLink, {c}, now += kFrame);
        }
        REQUIRE(out.place);
        CHECK(out.place->phase == proto::LiftPhase::landed);
        l.SetOurLift(OurLift::releasing);
        l.SetOurThrow(true);
        out = l.Frame(kLink, {c}, now += kFrame);
        CHECK_FALSE(out.thrown);
        CHECK_FALSE(out.place);
    }
}

TEST_CASE("row 507 B: the throw latch: the game's Throw verb at any frame of the lift up to the landed place") {
    // design-fix-507 3B. L1: 46 seen while holding, over before the let-go's measure frame; L2: 46 read late.
    const auto two_frames = 2.0f * static_cast<float>(kFrame) / 1e6f;
    SUBCASE("T1 (L1): 46 while holding, over at the let-go: thrown on the measure frame, from the hands") {
        std::uint64_t now = 0;
        Lifter l = Carrying(now);
        l.SetOurLift(OurLift::releasing);
        l.SetOurThrow(true);
        auto out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
        REQUIRE(out.place);
        CHECK(out.place->phase == proto::LiftPhase::held);
        l.SetOurLift(OurLift::none);  // 46 over: no lift verb on the let-go frame
        l.SetOurThrow(false);
        out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
        REQUIRE(out.place);
        CHECK_FALSE(out.thrown);
        out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.1f, 1.25f, 0.0f})}, now += kFrame);
        CHECK_FALSE(out.thrown);
        out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.2f, 1.25f, 0.0f})}, now += kFrame);
        REQUIRE(out.place);
        CHECK(out.thrown);
        CHECK(out.place->position == Vec3{0.0f, 1.25f, 0.0f});
        REQUIRE(out.place->velocity);
        CHECK((*out.place->velocity)[0] == doctest::Approx(0.2f / two_frames).epsilon(1e-3));
    }
    SUBCASE("T2 (L2): let-go with no verb, 46 first read 400 ms later while it still flies: thrown") {
        std::uint64_t now = 0;
        Lifter l = Carrying(now);
        l.SetOurLift(OurLift::none);
        l.SetOurThrow(false);
        float x = 0.0f;
        auto out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{x, 1.25f, 0.0f})}, now += kFrame);
        REQUIRE(out.place);
        CHECK(out.place->phase == proto::LiftPhase::flying);
        for (int i = 0; i < 24; ++i) {  // ~400 ms, moving (never kRestFrames still)
            x += 0.05f;
            out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{x, 1.25f, 0.0f})}, now += kFrame);
            REQUIRE(out.place);
            CHECK(out.place->phase == proto::LiftPhase::flying);
            CHECK_FALSE(out.thrown);
        }
        l.SetOurLift(OurLift::releasing);
        l.SetOurThrow(true);
        out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{x + 0.05f, 1.25f, 0.0f})}, now += kFrame);
        REQUIRE(out.place);
        CHECK(out.thrown);
        CHECK(out.place->position == Vec3{0.0f, 1.25f, 0.0f});
    }
    SUBCASE("T3: last verb wins: 46 then Put while holding, let-go: a set-down") {
        std::uint64_t now = 0;
        Lifter l = Carrying(now);
        l.SetOurLift(OurLift::releasing);
        l.SetOurThrow(true);
        l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
        l.SetOurThrow(false);  // Put 49: releasing, no throw (same read)
        l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
        l.SetOurLift(OurLift::none);
        const Vec3 down{0.5f, 0.0f, 0.0f};
        auto out = l.Frame(kLink, {LetGoCopy(down)}, now += kFrame);
        for (int i = 0; i < kRestFrames + 2 && out.place && out.place->phase != proto::LiftPhase::landed; ++i) {
            CHECK_FALSE(out.thrown);
            out = l.Frame(kLink, {LetGoCopy(down)}, now += kFrame);
        }
        REQUIRE(out.place);
        CHECK_FALSE(out.thrown);
        CHECK(out.place->phase == proto::LiftPhase::landed);
    }
    SUBCASE("T3b (N1): a Put whose throw word is not of the same read keeps the latch") {
        std::uint64_t now = 0;
        Lifter l = Carrying(now);
        l.SetOurLift(OurLift::releasing);
        l.SetOurThrow(true);
        l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
        l.SetOurThrow(false, false);  // the throw word stale apart from the verb: not a fresh non-46 release
        l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
        l.SetOurLift(OurLift::none);
        l.SetOurThrow(false);
        auto out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
        out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.1f, 1.25f, 0.0f})}, now += kFrame);
        out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.2f, 1.25f, 0.0f})}, now += kFrame);
        CHECK(out.thrown);
    }
    SUBCASE("T4: not sticky: 46, then carrying again, then Put and let-go: never thrown") {
        std::uint64_t now = 0;
        Lifter l = Carrying(now);
        l.SetOurLift(OurLift::releasing);
        l.SetOurThrow(true);
        l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
        l.SetOurLift(OurLift::carrying);  // the game's throw did not let go (can-throw said no)
        l.SetOurThrow(false);
        l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
        l.SetOurLift(OurLift::releasing);  // Put
        l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
        l.SetOurLift(OurLift::none);
        const Vec3 down{0.5f, 0.0f, 0.0f};
        for (int i = 0; i < kRestFrames + 3; ++i) {
            const auto out = l.Frame(kLink, {LetGoCopy(down)}, now += kFrame);
            CHECK_FALSE(out.thrown);
        }
    }
    SUBCASE("T6: flying, then picking another thing, then 46: not thrown") {
        std::uint64_t now = 0;
        Lifter l = Carrying(now);
        l.SetOurLift(OurLift::none);
        l.SetOurThrow(false);
        float x = 0.0f;
        l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{x, 1.25f, 0.0f})}, now += kFrame);
        l.SetOurLift(OurLift::picking);  // a pot: this copy is not held
        x += 0.05f;
        auto out = l.Frame(kLink, {LetGoCopy(Vec3{x, 1.25f, 0.0f})}, now += kFrame);
        CHECK_FALSE(out.thrown);
        l.SetOurLift(OurLift::releasing);
        l.SetOurThrow(true);
        for (int i = 0; i < 4; ++i) {
            x += 0.05f;
            out = l.Frame(kLink, {LetGoCopy(Vec3{x, 1.25f, 0.0f})}, now += kFrame);
            CHECK_FALSE(out.thrown);
        }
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

TEST_CASE("lift-throw-0131-2: every end of a thrown flight (time, an event, down, grown up) ends it with no answer") {
    for (int end = 0; end < 4; ++end) {
        std::uint64_t now = 0;
        Victim v = ThrownVictim(now);
        const auto first = v.Frame(At(Vec3{1, 2, 3}), now += kFrame);
        REQUIRE(first.flying);
        REQUIRE_FALSE(first.released);
        Local local = At(Vec3{1, 2, 3});
        if (end == 0) now += kThrownMaxUs;
        if (end == 1) local.event = true;
        if (end == 2) local.down = true;
        if (end == 3) local.aged = false;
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
    CHECK_FALSE(s.flying);
    CHECK(s.input_off);  // still held: a set-down ends on its landed place
}

TEST_CASE("row 419: a thrown flight ends on the game's own landing (Fall, then another verb), not on a clock") {
    std::uint64_t now = 0;
    Victim v = ThrownVictim(now);
    Local l = At(Vec3{1, 2, 3});
    // Before its Fall (the throw's own verbs), and verbs not read: still flying, input off.
    l.main_verb = verb::kThrow;
    for (int i = 0; i < 5; ++i) {
        const auto s = v.Frame(l, now += kFrame);
        CHECK(s.flying);
        CHECK(s.input_off);
        CHECK_FALSE(s.released);
    }
    l.main_verb.reset();
    CHECK(v.Frame(l, now += kFrame).flying);
    // In the air for 2 s (longer than any arc we ever computed): still flying.
    l.main_verb = verb::kFall;
    for (int i = 0; i < 120; ++i) {
        const auto s = v.Frame(l, now += kFrame);
        CHECK(s.flying);
        CHECK_FALSE(s.released);
    }
    // Landed by the game's own fall (row 460: its thrown state over): released, input back, the lift over.
    l.main_verb = verb::kFall + 1;
    v.SetThrownState(ThrownState::over);
    const auto s = v.Frame(l, now += kFrame);
    CHECK(s.released);
    CHECK_FALSE(s.input_off);
    CHECK_FALSE(s.freed);
    CHECK(v.By() == 0);
    CHECK_FALSE(v.Thrown());
}

TEST_CASE("throw-fable-2: a thrown Link's buttons reach it once out of the hands, and its jump attack is the flight") {
    std::uint64_t now = 0;
    Victim v = ThrownVictim(now);
    Local l = At(Vec3{1, 2, 3});
    // Thrown, the carrier's Lifter still holds us (or not known): no button yet.
    l.main_verb = verb::kThrow;
    l.lifter_holds = true;
    CHECK_FALSE(v.Frame(l, now += kFrame).buttons);
    l.lifter_holds.reset();
    CHECK_FALSE(v.Frame(l, now += kFrame).buttons);
    // Out of the hands, falling: buttons on, the sticks still off.
    l.lifter_holds = false;
    l.main_verb = verb::kFall;
    auto s = v.Frame(l, now += kFrame);
    CHECK(s.flying);
    CHECK(s.buttons);
    CHECK(s.input_off);
    CHECK_FALSE(s.attacking);
    // The game's own jump attack out of the fall: still the flight (not a landing).
    l.main_verb = verb::kJumpAttack;
    for (int i = 0; i < 30; ++i) {
        s = v.Frame(l, now += kFrame);
        CHECK(s.flying);
        CHECK(s.attacking);
        CHECK(s.input_off);
        CHECK_FALSE(s.released);
    }
    // Its own landing (any other verb, the game's thrown state over: row 460) ends the flight: everything back.
    l.main_verb = verb::kFall - 1;  // Land
    v.SetThrownState(ThrownState::over);
    s = v.Frame(l, now += kFrame);
    CHECK(s.released);
    CHECK_FALSE(s.buttons);
    CHECK_FALSE(s.input_off);
    CHECK(v.By() == 0);
    // A jump attack with no Fall read before it (started the frame of the release) is in the air as well.
    Victim w = ThrownVictim(now);
    l.main_verb = verb::kJumpAttack;
    CHECK(w.Frame(l, now += kFrame).attacking);
    l.main_verb = verb::kFall - 1;
    w.SetThrownState(ThrownState::over);
    CHECK(w.Frame(l, now += kFrame).released);
}

TEST_CASE("row 460: a thrown Link's landing is the game's thrown state over, not the throw's first-frame Land blip") {
    // P2 log owner-0140b 11522-11547: f0-f4 Fall 33 rising, f5 Land 32 still rising (Liftable state 6): the throw ended
    // there and the Link went straight up. design-fix-460-461 section 2, shapes (a)-(d).
    SUBCASE("(a) Fall x4, Land x2 with the state on, Fall again: still flying") {
        std::uint64_t now = 0;
        Victim v = ThrownVictim(now);
        Local l = At(Vec3{1, 2, 3});
        v.SetThrownState(ThrownState::on);
        l.main_verb = verb::kFall;
        for (int i = 0; i < 4; ++i) CHECK_FALSE(v.Frame(l, now += kFrame).released);
        l.main_verb = verb::kFall - 1;
        for (int i = 0; i < 2; ++i) {
            const auto s = v.Frame(l, now += kFrame);
            CHECK(s.flying);
            CHECK_FALSE(s.released);
        }
        l.main_verb = verb::kFall;
        for (int i = 0; i < 30; ++i) CHECK(v.Frame(l, now += kFrame).flying);
        CHECK(v.Thrown());
    }
    SUBCASE("(b) Fall, then Land with the state over: released that frame") {
        std::uint64_t now = 0;
        Victim v = ThrownVictim(now);
        Local l = At(Vec3{1, 2, 3});
        v.SetThrownState(ThrownState::on);
        l.main_verb = verb::kFall;
        for (int i = 0; i < 30; ++i) CHECK(v.Frame(l, now += kFrame).flying);
        v.SetThrownState(ThrownState::over);
        l.main_verb = verb::kFall - 1;
        CHECK(v.Frame(l, now += kFrame).released);
        CHECK(v.By() == 0);
    }
    for (const ThrownState st : {ThrownState::on, ThrownState::unseen}) {
        CAPTURE(static_cast<int>(st));
        // (c) Fall, then Land held with the state on (still 6 after a real landing) or never seen: released after
        // kLandHoldUs, not before.
        std::uint64_t now = 0;
        Victim v = ThrownVictim(now);
        Local l = At(Vec3{1, 2, 3});
        v.SetThrownState(st);
        l.main_verb = verb::kFall;
        for (int i = 0; i < 10; ++i) CHECK(v.Frame(l, now += kFrame).flying);
        l.main_verb = verb::kFall - 1;
        const std::uint64_t off = now + kFrame;
        bool released = false;
        while (!released && now < off + kLandHoldUs + 2 * kFrame) released = v.Frame(l, now += kFrame).released;
        CHECK(released);
        CHECK(now >= off + kLandHoldUs);
    }
    SUBCASE("(d) Land f0-f5, then Fall (the 14-throw shape): flying until the landing, as before") {
        std::uint64_t now = 0;
        Victim v = ThrownVictim(now);
        Local l = At(Vec3{1, 2, 3});
        v.SetThrownState(ThrownState::on);
        l.main_verb = verb::kFall - 1;
        for (int i = 0; i < 6; ++i) CHECK(v.Frame(l, now += kFrame).flying);
        l.main_verb = verb::kFall;
        for (int i = 0; i < 30; ++i) CHECK(v.Frame(l, now += kFrame).flying);
        v.SetThrownState(ThrownState::over);
        l.main_verb = verb::kFall - 1;
        CHECK(v.Frame(l, now += kFrame).released);
    }
    SUBCASE("review A1: a failed read of the Liftable state never counts as over") {
        constexpr std::uint32_t k6 = thrown_fly::kStateThrown;
        CHECK(NextThrownState(ThrownState::unseen, true, k6, k6) == ThrownState::on);
        CHECK(NextThrownState(ThrownState::on, false, 0xffffffffu, k6) == ThrownState::on);
        CHECK(NextThrownState(ThrownState::on, false, 0, k6) == ThrownState::on);
        CHECK(NextThrownState(ThrownState::unseen, false, 0, k6) == ThrownState::unseen);
        CHECK(NextThrownState(ThrownState::on, true, 0, k6) == ThrownState::over);
        CHECK(NextThrownState(ThrownState::unseen, true, 0, k6) == ThrownState::unseen);  // never 6: not over
        CHECK(NextThrownState(ThrownState::over, true, k6, k6) == ThrownState::on);
    }
    SUBCASE("the state is cleared when not thrown (a new lift starts unseen)") {
        Victim v;
        v.SetThrownState(ThrownState::over);  // not lifted: kept unseen
        std::uint64_t now = 0;
        Victim w = ThrownVictim(now);
        Local l = At(Vec3{1, 2, 3});
        l.main_verb = verb::kFall;
        CHECK(w.Frame(l, now += kFrame).flying);
        l.main_verb = verb::kFall - 1;
        CHECK_FALSE(w.Frame(l, now += kFrame).released);  // unseen and not held: still flying
    }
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
    CHECK(CoopCarriedPose::kPose == kCarriedPose);  // the name older builds send (Rule now holds third-game carriers)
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
    CHECK_FALSE(l.Frame(kLink, {glitch_young}, now += kFrame).place);  // one frame age not known: waits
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

TEST_CASE("row 406 rc8c (fails on 60fb2f97e, B 29930): a throw that finds our held Link sunk under the hands is not ended on its first frames") {
    std::uint64_t now = 0;
    Local here;
    here.self = 2;
    here.our_link = Vec3{1.0f, 0.0f, 3.0f};  // stood on the floor (y 0) when lifted
    here.aged = true;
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
std::string SourceOf(const char* file) {
    std::ifstream f(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii" / "hook" / file, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
}  // namespace

TEST_CASE("lift player: a Heroes vs Villains spirit is not lifted (busy), as a form") {
    CHECK_FALSE(FormedForLift(false, false));
    CHECK(FormedForLift(true, false));
    CHECK(FormedForLift(false, true));
    const proto::LiftAsk ask{1, 2};
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    Victim v;
    Local l = Here();
    l.formed = FormedForLift(false, true);
    CHECK(v.Ask(ask, l, close_by, 0).refusal == proto::LiftRefusal::busy);
    CHECK(v.By() == 0);
}

TEST_CASE("carry-form: a form is not lifted from its start, not only once its copy is live") {
    // Coordinator #257 (designer gap on 7cfc5a1fa): OurFormOn is form_live, false for up to 4 s after the start; the
    // lifted game must say busy from the Session's start (s.on).
    const std::string glue = SourceOf("coop_lift_player_game.cpp");
    CHECK(glue.find("local.formed = CoopLiftPlayer::FormedForLift(CoopEnemyFormsGame::OurFormStarted(), ") !=
          std::string::npos);
    CHECK(glue.find("local.formed = CoopEnemyFormsGame::OurFormOn()") == std::string::npos);
    const std::string forms = SourceOf("coop_enemy_forms_game.cpp");
    const auto at = forms.find("bool OurFormStarted() noexcept {");
    REQUIRE(at != std::string::npos);
    const auto body = forms.substr(at, forms.find('}', at) - at);
    CHECK(body.find("TheShared().on.load(") != std::string::npos);
    // In that window the Victim refuses as for any form.
    const proto::LiftAsk ask{1, 2};
    Victim v;
    Local l = Here();
    l.formed = true;
    CHECK(v.Ask(ask, l, Vec3{10.5f, 0.0f, 10.0f}, 0).refusal == proto::LiftRefusal::busy);
    CHECK(v.By() == 0);
}

TEST_CASE("row 419: no put, speed or gravity on our held Link: only the Liftable gate step is left") {
    const std::string src = SourceOf("coop_objects.cpp");
    CHECK(src.find("HeldStillStep(") == std::string::npos);
    CHECK(src.find("CarriedGravityStep(") == std::string::npos);
    const auto a = src.find("void LiftGateStep(CoopPuppet::Guest& guest) {");
    REQUIRE(a != std::string::npos);
    const auto b = src.find("\n}\n", a);
    REQUIRE(b != std::string::npos);
    const std::string fn = src.substr(a, b - a);
    CHECK(fn.find("kSetMatrix") == std::string::npos);    // no put
    CHECK(fn.find("CoopPuppet::Call") == std::string::npos);  // no game call at all: one bit, written when it differs
    CHECK(fn.find("guest.Write(liftable + kFlags, &next, sizeof next)") != std::string::npos);
    // carry-fable-5: offered only until the take; never while the carrier's Lifter holds our Link (the game's Lifter
    // resets a carry whose Liftable is still offered: rc0130 0931c9bff dropped every hold 8 frames after its take)
    CHECK(fn.find("CoopLiftPlayer::LiftGateOpen(CoopLiftPlayerGame::OurInputOff(), holds)") != std::string::npos);
    CHECK(fn.find("OurInputOff() || CoopPuppet::OurLinkLifterHeld()") == std::string::npos);
    CHECK(CoopLiftPlayer::LiftGateOpen(true, false));    // asked yes, not taken yet (and after a drop: the retries)
    CHECK(!CoopLiftPlayer::LiftGateOpen(true, true));    // held: closed, as a held Cucco's Liftable is
    CHECK(!CoopLiftPlayer::LiftGateOpen(false, false));  // no carry: nothing can take a real Link
    CHECK(!CoopLiftPlayer::LiftGateOpen(false, true));
    // design-carry-free-actions P3: the carried pose of our own Link (it was held only while the game's Lifter held
    // our Link) is removed: held, our Link plays the game's own Wait and items.
    CHECK(src.find("CoopCarriedPose::TheBody()") == std::string::npos);
}

TEST_CASE("row 419: the carrier copy's own Lifter lifts, throws and drops our REAL Link, unless the seat ride is on") {
    const std::string src = SourceOf("coop_puppet.cpp");
    const auto a = src.find("std::optional<Call> Director::ThirdHoldCall(Slot& slot, Guest& guest, bool ending) {");
    REQUIRE(a != std::string::npos);
    const auto b = src.find("\n}\n", a);
    REQUIRE(b != std::string::npos);
    const std::string fn = src.substr(a, b - a);
    CHECK(fn.find("donor_actor = CoopPose::FindPlayer(guest, input_.main_base);") != std::string::npos);
    CHECK(fn.find("t.function = input_.main_base + th::kThrow;") != std::string::npos);
    CHECK(fn.find("t.x[1] = input_.main_base + th::kThrowTag;") != std::string::npos);
    CHECK(fn.find("CoopLiftPlayer::release::kLetGo") != std::string::npos);  // every other end: the game's drop
    CHECK(CoopLiftPlayer::third_hold::kThrow == 0x2e51540);
    CHECK(CoopLiftPlayer::third_hold::kThrowTag == 0x3ee4f90);
    // the player carrying our Link stays their real Player for the carry (no longer their look donor)
    CHECK(src.find("if (g_our_carrier.load(std::memory_order_relaxed) == r.number) native = false;") == std::string::npos);
    // carry-fable kill switch: the self hold is what a player lift is while the seat ride is off (the default)
    CHECK(fn.find("if (now == 0 && our_carrier && our_carry == OurCarry::held) now = th::kSelf;") != std::string::npos);
    CHECK(fn.find("const bool seat_on = CarrySeat().has_value();") != std::string::npos);
    CHECK(fn.find("const bool our_carrier = !seat_on && !ending") != std::string::npos);
}

TEST_CASE("carry-fable S2: our real Link rides the seat on the carrier's copy (the game's own ride), source") {
    const std::string src = SourceOf("coop_puppet.cpp");
    const auto a = src.find("std::optional<Call> Director::SeatRideCall(Slot& slot, Guest& guest, bool ending) {");
    REQUIRE(a != std::string::npos);
    const auto b = src.find("\n}\n", a);
    REQUIRE(b != std::string::npos);
    const std::string fn = src.substr(a, b - a);
    CHECK(fn.find("if (slot.native ||") != std::string::npos);  // a copy only, never a real Player
    CHECK(fn.find("CoopPose::FindPlayer(guest, input_.main_base)") != std::string::npos);  // our REAL Link rides
    CHECK(fn.find("c.function = input_.main_base + st::kRide;") != std::string::npos);
    // interactions-smooth P1 (r2 C2): no velocity call on the seat path any more (VelocityCallOk was its gate)
    CHECK(fn.find("VelocityCallOk") == std::string::npos);
    CHECK(fn.find("kSetMatrix") == std::string::npos);  // no put of ours
    CHECK(seat::kRide == 0x2e9d5c0);
    CHECK(seat::kRideArgGot == 0x4c7e618);
    CHECK(seat::kComponentRider == 0x3a8);
    CHECK(seat::kComponentRidable == 0x3a0);
    CHECK(seat::kModeRide == 1);
    // fix-epona-seat-p3-drop-0144 (rca-epona-seat-p3-drop-0144): the ride call (mode 1) puts the ridden actor's link at
    // rider+0x20 (record +0x28, generation +0x30) and sets the state [rider+0x38] to 1; nothing writes +0x188/+0x190.
    CHECK(seat::kRiderRecord == 0x28);
    CHECK(seat::kRiderGeneration == 0x30);
    CHECK(seat::kRiderState == 0x38);
    CHECK(seat::kRideWaitFrames == 3);
    // P0: the Rider's state is read and given to the rules, and a copy's delete waits for the unbind
    CHECK(fn.find("slot.seat_ride.Frame(want, riding_host, riding_any, rider_state == 0)") != std::string::npos);
    CHECK(src.find("if (going && slot.seat_ride.HoldsDelete()) return std::nullopt;") != std::string::npos);
    // KILL SWITCH (P0b: the ride call crashed the game): off unless LICHII_COOP_CARRY_SEAT is exactly 0 or 1
    CHECK_FALSE(seat::SeatOfEnv(nullptr));
    CHECK_FALSE(seat::SeatOfEnv(""));
    CHECK_FALSE(seat::SeatOfEnv("12"));
    CHECK_FALSE(seat::SeatOfEnv("on"));
    CHECK(seat::SeatOfEnv("1") == 1);
    CHECK(seat::SeatOfEnv("0") == 0);
    // off: the call returns before any read, bind or ride call
    const auto off = fn.find("if (!seat_on && !slot.seat_ride.Bound()) return std::nullopt;");
    // interactions-smooth P1 (r2 C2): the seat path gives no velocity call after the get-off (it never flew a Player).
    CHECK(src.find("seat_velocity_owed") == std::string::npos);
    CHECK(fn.find("kSlotSetLinearVelocity") == std::string::npos);
    CHECK(fn.find("g_our_throw_velocity") == std::string::npos);
    REQUIRE(off != std::string::npos);
    CHECK(off < fn.find("CoopPose::FindPlayer(guest, input_.main_base)"));
    CHECK(off < fn.find("th::kBind"));
    CHECK(fn.find("const bool carry_held = seat_on && !ending") != std::string::npos);
    // with the seat ride on, the player carrying our Link is shown by their copy for the whole carry
    CHECK(src.find("if ((h.lift_near && !object_holder && !our_carrier) || seat_carrier) {\n"
                   "                native = false;") !=
          std::string::npos);
}

TEST_CASE("carry-fable S2: the seat ride's steps: bind, ONE ride call, held, get off, unbind") {
    using D = SeatRide::Do;
    SeatRide r;
    CHECK(r.Frame(false, false, false) == D::nothing);  // no carry: nothing, ever
    CHECK_FALSE(r.Bound());
    CHECK(r.Frame(true, false, false, true, true) == D::nothing);  // busy: no first call
    CHECK(r.Frame(true, false, false) == D::bind);
    CHECK(r.Bound());
    CHECK(r.Frame(true, false, false) == D::ride);
    CHECK(r.RideTries() == 1);
    // fix-epona-seat-p3-drop-0144: the game seats in the call (state 1, the link at rider+0x20 naming the host): the
    // next frame rides the host, mounted; no second call.
    CHECK_FALSE(r.Mounted());
    CHECK(r.Frame(true, true, true, false) == D::nothing);
    CHECK(r.RideTries() == 1);
    CHECK(r.WaitFrames() == 0);
    CHECK(r.Mounted());  // this frame only
    for (int i = 0; i < 600; ++i) CHECK(r.Frame(true, true, true, false) == D::nothing);  // held: no call of ours
    CHECK_FALSE(r.Mounted());
    CHECK(r.Rode());
    // The carry ends (set down, thrown, freed): the game's get-off once, then asked again every kOffEveryFrames.
    CHECK(r.Frame(false, true, true, false) == D::get_off);
    for (int i = 1; i < seat::kOffEveryFrames; ++i) CHECK(r.Frame(false, true, true, false) == D::nothing);
    CHECK(r.Frame(false, true, true, false) == D::get_off);
    CHECK(r.OffTries() == 2);
    // Off the seat but the Rider not idle yet: the cell stays bound.
    CHECK(r.Frame(false, false, false, false) == D::nothing);
    CHECK(r.Bound());
    // Idle: the cell is unbound, and the ride had held.
    CHECK(r.Frame(false, false, false, true) == D::unbind);
    CHECK(r.GotOff());
    CHECK_FALSE(r.Bound());
    CHECK(r.Frame(false, false, false) == D::nothing);
    CHECK_FALSE(r.GotOff());
    // The next carry starts clean.
    CHECK(r.Frame(true, false, false) == D::bind);
    CHECK(r.Frame(true, false, false) == D::ride);
    CHECK(r.Frame(true, true, true, false) == D::nothing);
}

TEST_CASE("carry-fable S2 (P0 crash): never a second ride call while pending, never an unbind while the Rider is not idle") {
    using D = SeatRide::Do;
    SeatRide r;
    CHECK(r.Frame(true, false, false) == D::bind);
    CHECK(r.Frame(true, false, false) == D::ride);
    // Pending for the whole wait: one give-up line, no call, the cell still bound.
    int gave_up = 0;
    for (int i = 0; i < seat::kRideWaitFrames + 50; ++i) {
        const D d = r.Frame(true, false, false, false);
        CHECK((d == D::nothing || d == D::ride_gave_up));
        if (d == D::ride_gave_up) ++gave_up;
    }
    CHECK(gave_up == 1);
    CHECK(r.RideTries() == 1);
    CHECK(r.Bound());
    // The carry ends (the Victim freed it) while the mount is STILL pending: no unbind (P0 unbound here and crashed).
    for (int i = 0; i < 20; ++i) CHECK(r.Frame(false, false, false, false) == D::nothing);
    CHECK(r.Bound());
    CHECK(r.HoldsDelete());
    // The late mount lands after the carry's end: the game's get-off, then (idle) the unbind.
    CHECK(r.Frame(false, true, true, false) == D::get_off);
    CHECK(r.Frame(false, false, false, false) == D::nothing);
    CHECK(r.Frame(false, false, false, true) == D::unbind);
    CHECK_FALSE(r.Bound());
    // A copy's delete does not wait for ever on a Rider that never goes idle.
    SeatRide n;
    CHECK(n.Frame(true, false, false) == D::bind);
    CHECK(n.Frame(true, false, false) == D::ride);
    for (int i = 0; i < seat::kEndWaitFrames; ++i) CHECK(n.Frame(false, false, false, false) == D::nothing);
    CHECK(n.Bound());
    CHECK_FALSE(n.HoldsDelete());
}

// fix-epona-seat-p3-drop-0144: the game seats in the call (state 1 + the link at rider+0x20 the same frame), so there is
// no pending state: riding the host the next frame is the mount; state 1 without the host is another ride (no call of
// ours ever while the state is 1, said once); a taken call whose host is not ridden is given up after kRideWaitFrames.
TEST_CASE("epona-seat-p3-drop: never a ride call while the Rider rides (state 1), said once, no 120-frame pending wait") {
    using D = SeatRide::Do;
    SeatRide r;
    CHECK(r.Frame(true, false, false) == D::bind);
    int said = 0;
    for (int i = 0; i < 20; ++i) {
        const D d = r.Frame(true, false, true, false);  // rides another actor (a Like Like, its own horse)
        CHECK(d != D::ride);
        if (d == D::ride_gave_up) ++said;
    }
    CHECK(said == 1);
    CHECK(r.RideTries() == 0);
    // The ride call seats in the call: the next frame the Rider rides the host = mounted.
    SeatRide m;
    CHECK(m.Frame(true, false, false) == D::bind);
    CHECK(m.Frame(true, false, false) == D::ride);
    CHECK(m.Frame(true, true, true, false) == D::nothing);
    CHECK(m.Mounted());
    CHECK(m.RideTries() == 1);
    // A taken call (state 1) whose link does not name the host: given up within kRideWaitFrames + 1, no second call.
    SeatRide w;
    CHECK(w.Frame(true, false, false) == D::bind);
    CHECK(w.Frame(true, false, false) == D::ride);
    int gave_up = 0;
    for (int i = 0; i <= 3; ++i) {
        const D d = w.Frame(true, false, true, false);
        CHECK(d != D::ride);
        if (d == D::ride_gave_up) ++gave_up;
    }
    CHECK(gave_up == 1);
    CHECK(w.RideTries() == 1);
}

TEST_CASE("carry-fable S2: a refused ride (the Rider idle again) is called again, kRideTries times, then given up once") {
    using D = SeatRide::Do;
    SeatRide r;
    CHECK(r.Frame(true, false, false) == D::bind);
    for (int i = 0; i < seat::kRideTries; ++i) CHECK(r.Frame(true, false, false, true) == D::ride);
    CHECK(r.Frame(true, false, false, true) == D::ride_gave_up);
    for (int i = 0; i < 10; ++i) CHECK(r.Frame(true, false, false, true) == D::nothing);
    CHECK(r.Frame(false, false, false, true) == D::unbind);  // (the Victim freed it: kNoHoldUs); idle: unbound
    CHECK_FALSE(r.GotOff());                                 // never held: no throw velocity
    CHECK(r.Frame(false, false, false) == D::nothing);
    // Lost in the carry (the game put our Link off: a hit; idle again): asked again with the tries left.
    SeatRide l;
    CHECK(l.Frame(true, false, false) == D::bind);
    CHECK(l.Frame(true, false, false) == D::ride);
    CHECK(l.Frame(true, true, true, false) == D::nothing);
    CHECK(l.Frame(true, false, false, true) == D::ride);
    CHECK(l.RideTries() == 2);
    // Bound, but never called (the carry ended on the bind frame): unbound at once.
    SeatRide b;
    CHECK(b.Frame(true, false, false) == D::bind);
    CHECK(b.Frame(false, false, false, false) == D::unbind);
}

TEST_CASE("carry-fable S2: a get-off the game never does is given up, and our Link riding something else is left alone") {
    using D = SeatRide::Do;
    SeatRide r;
    CHECK(r.Frame(true, false, false) == D::bind);
    CHECK(r.Frame(true, false, false) == D::ride);
    CHECK(r.Frame(true, true, true, false) == D::nothing);
    int offs = 0;
    D last = D::nothing;
    for (int i = 0; i <= seat::kOffEveryFrames * seat::kOffTries; ++i) {
        last = r.Frame(false, true, true, false);
        if (last == D::get_off) ++offs;
    }
    CHECK(offs == seat::kOffTries);
    CHECK(last == D::off_gave_up);
    // Still riding: the cell stays bound (never unbound under a Rider that rides).
    for (int i = 0; i < 10; ++i) CHECK(r.Frame(false, true, true, false) == D::nothing);
    CHECK(r.Bound());
    // Never asked to ride by us (a Like Like has our Link): no get-off of ours.
    SeatRide n;
    for (int i = 0; i < 10; ++i) CHECK(n.Frame(false, false, true, false) == D::nothing);
}

TEST_CASE("carry-fable S3: the thrown Link keeps the throw's measured velocity, and off the seat and never falling ends it") {
    std::uint64_t now = 0;
    Victim v = ThrownVictim(now, Vec3{1, 2, 3}, Vec3{6, 2, -1});
    REQUIRE(v.Thrown());
    REQUIRE(v.ThrowVelocity());
    CHECK(*v.ThrowVelocity() == Vec3{6, 2, -1});
    // Still on the seat (the get-off runs), no Fall yet: flying, its input off.
    auto s = v.Frame(Here(), now += kFrame);
    CHECK(s.flying);
    CHECK(s.input_off);
    // Off the seat, standing (the game's get-off found a safe spot; no Fall): its own after kThrownNoFallUs.
    v.SetGotOff(true);
    s = v.Frame(Here(), now += kFrame);
    CHECK(s.flying);
    CHECK_FALSE(s.released);
    s = v.Frame(Here(), now += kThrownNoFallUs);
    CHECK(s.released);
    CHECK(v.By() == 0);
    CHECK_FALSE(v.ThrowVelocity());
    // Not thrown: the word is not kept.
    Victim h;
    h.SetGotOff(true);
    CHECK(h.By() == 0);
}

TEST_CASE("row 406: the hold's pull is only for a held Link: thrown, it is not Carried") {
    std::uint64_t now = 0;
    Victim v = ThrownVictim(now, Vec3{1, 2, 3}, Vec3{6, 0, 0});
    CHECK_FALSE(v.Carried());  // the glue gives the arc's velocity, never the hands' pull
}

TEST_CASE("row 419 no lasting effects: our Link is never put or flown by the glue, every end lets the Lifter go") {
    // The glue (coop_lift_player_game.cpp) is not built in the unit tests, so its source is checked.
    std::ifstream f(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii" / "hook" / "coop_lift_player_game.cpp",
                    std::ios::binary);
    REQUIRE(f);
    std::stringstream ss;
    ss << f.rdbuf();
    const std::string src = ss.str();
    CHECK(src.find("CoopObjects::PlaceOurLink(") == std::string::npos);
    CHECK(src.find("SetFlight(step") == std::string::npos);
    CHECK(src.find("SetHoldHands(step") == std::string::npos);
    CHECK(src.find("CoopPuppet::SetOurCarry(carry);") != std::string::npos);
    const auto a = src.find("void EndOurLift(Glue& g) {");
    REQUIRE(a != std::string::npos);
    const std::string end = src.substr(a, src.find("\n}\n", a) - a);
    CHECK(end.find("CoopPuppet::SetOurCarry(CoopPuppet::OurCarry::none);") != std::string::npos);
    const auto d = src.find("if (session == nullptr) {");
    REQUIRE(d != std::string::npos);
    CHECK(src.find("EndOurLift(g);", d) < src.find("return;", d));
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
    SUBCASE("thrown: the game's own throw and fall, ended by its own landing (row 419)") {
        std::uint64_t now = 0;
        Victim v = ThrownVictim(now);
        CHECK(run(v, now, 200, [&](int i, const Victim::Step&) {
                  Local l = At(Vec3{1, 2, 3});
                  l.main_verb = i < 3 ? verb::kThrow : i < 60 ? verb::kFall : verb::kFall + 1;
                  return l;
              }) == 1);
    }
    SUBCASE("thrown, verbs never read: the guard ends it (kThrownMaxUs)") {
        std::uint64_t now = 0;
        Victim v = ThrownVictim(now);
        CHECK(run(v, now, static_cast<int>(kThrownMaxUs / kFrame) + 60,
                  [&](int, const Victim::Step&) { return At(Vec3{1, 2, 3}); }) == 1);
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
    bool old_parked = false;  // row 423: the old actor after the swap, parked out of sight until it goes
    for (int f = 0; f < 400; ++f) {
        if (!swapped && spare_live < 0 && f >= create) spare_live = f;
        const bool live_parked = spare_live >= 0 && f > spare_live;  // (its first hide is said the frame after)
        parked = live_parked ? parked + 1 : 0;
        const bool worn_same = live_parked && f - spare_live >= dress;
        Drawn d;
        if (!swapped && FreshSwapNow(true, live_parked, static_cast<std::uint32_t>(parked), worn_same)) {
            swapped = true;
            old_parked = true;  // parked (not drawn) from the swap frame itself
            old_frames = 1;
        } else if (old_parked && FreshOldGoes(old_frames, false)) {
            old_parked = false;  // no target: deleted, unseen
        } else if (old_parked) {
            ++old_frames;
        }
        d.copy_actor = swapped ? 2 : 1;
        d.count = 1;  // the copy's number draws one actor; the spare and the swapped-out one are parked
        out.push_back(d);
        if (swapped && !old_parked && f > 0 && out.size() > 40) break;
    }
    return out;
}
}  // namespace

TEST_CASE("row 408: the fresh copy is swapped in with no frame where no copy is drawn (no blink)") {
    // Row 423: and no frame with two (021a1fe8b drew the old one 2 frames more at the copy's place: 'two puppets').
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
            CHECK(frames_both == 0);  // row 423: the swapped-out actor is never drawn beside the fresh one
        }
    }
    CHECK_FALSE(FreshSwapNow(false, true, 1000, true));  // the copy not live: no swap (its next actor is fresh anyway)
    CHECK_FALSE(FreshSwapNow(true, false, 1000, true));  // the spare not made or not parked yet
    CHECK_FALSE(FreshSwapNow(true, true, kFreshParkedFrames - 1, true));
    CHECK(FreshSwapNow(true, true, kFreshParkedFrames, true));
    CHECK_FALSE(FreshSwapNow(true, true, kFreshParkedFrames, false));  // waits for its gear ...
    CHECK(FreshSwapNow(true, true, kFreshDressMaxFrames, false));      // ... a while at most
    // Row 423: the swapped-out actor goes once parked a moment and its body's park setter call is made (never while
    // its body still stands at the copy's place), or after kFreshOldHideMaxFrames anyway.
    CHECK_FALSE(FreshOldGoes(1, false));
    CHECK(FreshOldGoes(kFreshOldHideFrames, false));
    CHECK_FALSE(FreshOldGoes(kFreshOldHideFrames, true));
    CHECK_FALSE(FreshOldGoes(kFreshOldHideMaxFrames - 1, true));
    CHECK(FreshOldGoes(kFreshOldHideMaxFrames, true));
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
    // owner rc0130: carried, the sample plays a stand or a move (Lift* only for the pick-up): still held; the hold
    // ends when the owner's pose stream names nothing (candidate 0), or at once on a throw
    CHECK(oh::Wanted(cucco, "Wait", false, true));
    CHECK(oh::Wanted(cucco, "Run", false, true));
    CHECK(oh::Wanted(cucco, "", false, true));
    CHECK_FALSE(oh::Wanted(0, "Wait", false, true));              // its player put it down
    CHECK_FALSE(oh::Wanted(cucco, "LiftThrow", false, true));     // thrown: the game's own drop
    CHECK_FALSE(oh::Wanted(cucco, "ThrowObject", false, true));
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

TEST_CASE("row 501: another player's held bomb: arms first, kept carry variables, one hold per carry") {
    namespace oh = CoopLiftPlayer::object_hold;
    // F1: the Lifter's take waits for the carry arms and the kept variables, or kArmsFirstFrames.
    CHECK(oh::ArmsReady(true, true, 1));
    CHECK_FALSE(oh::ArmsReady(true, false, 1));
    CHECK_FALSE(oh::ArmsReady(false, true, oh::kArmsFirstFrames - 1));
    CHECK(oh::ArmsReady(false, false, oh::kArmsFirstFrames));  // timed out: lifted anyway (said once)
    {  // the wait is ThirdHold's busy wait: no bind, no lift try spent; then bind, lift as before
        CoopLiftPlayer::ThirdHold h;
        for (int k = 0; k < 30; ++k) CHECK(h.Frame(true, false, false, true) == CoopLiftPlayer::ThirdHold::Do::nothing);
        CHECK_FALSE(h.Bound());
        CHECK(h.Frame(true, false, false, false) == CoopLiftPlayer::ThirdHold::Do::bind);
        CHECK(h.Frame(true, false, false, false) == CoopLiftPlayer::ThirdHold::Do::lift);
    }
    // F3b: a second held bomb of the same holder never replaces the one it has; freed once that one is gone.
    CHECK(oh::KeepCandidate(0xa0, true, 0xb0) == 0xa0);
    CHECK(oh::KeepCandidate(0xa0, false, 0xb0) == 0xb0);
    CHECK(oh::KeepCandidate(0, false, 0xb0) == 0xb0);
    CHECK(oh::KeepCandidate(0xa0, false, 0) == 0);
    // F3a: a bomb in their hands keeps a character, or a player whose poses do not come, their real Player.
    CHECK(oh::BombHolderReal(true, true, true));
    CHECK(oh::BombHolderReal(true, false, false));
    CHECK_FALSE(oh::BombHolderReal(true, false, true));  // a pose-driven Link: its donor, as today
    CHECK_FALSE(oh::BombHolderReal(false, true, false));
    // F3 a2: a held stand-in is made again as the game's bomb once its holder is ready; never otherwise.
    CHECK(oh::RemakeAsGameBomb(true, true, true, false));
    CHECK_FALSE(oh::RemakeAsGameBomb(true, true, false, false));
    CHECK_FALSE(oh::RemakeAsGameBomb(true, false, true, false));  // already the game's bomb
    CHECK_FALSE(oh::RemakeAsGameBomb(true, true, true, true));    // removed, exploding or being taken
    CHECK_FALSE(oh::RemakeAsGameBomb(false, true, true, false));  // thrown
    // The wiring (coop_puppet.cpp, coop_spawn.cpp).
    const std::string src = SourceOf("coop_puppet.cpp");
    CHECK(src.find("slot.object_hold.Frame(want, held, other, arms_wait)") != std::string::npos);
    CHECK(src.find("const bool holds_object = (slot.object_actor != 0 && slot.object_last_held) || arming ||") !=
          std::string::npos);
    CHECK(src.find("kCarryVarsEvery") == std::string::npos);  // F2: read back every frame
    CHECK(src.find("if (any && !all) slot.as_vars.ReassertCarry();") != std::string::npos);
    // fix-playable-npc-carry-0152: a character's real Player takes its player's poses while it holds, at the world build.
    CHECK(src.find("(CoopPose::CharacterPoseOn() || !CoopNativePlayer::IsNativeCharacter(slot.actor_name)) &&") !=
          std::string::npos);
    CHECK(src.find("r.character != 0 && !CoopPose::Fits(r.number, now_ms),") != std::string::npos);
    CHECK(src.find("(pose_fits_ & (std::uint64_t{1} << PlayerOf(slot.number))) == 0 &&") != std::string::npos);
    CHECK(src.find("!slot.native && BodyTakesPose(slot.actor_name) &&") != std::string::npos);
    CHECK(src.find("if (pose_copy_ && BodyTakesPose(slot.actor_name) &&") != std::string::npos);
    CHECK(src.find("g_bomb_held[r.number].load(std::memory_order_relaxed) != 0 || bomb_real;") != std::string::npos);
    const std::string spawn = SourceOf("coop_spawn.cpp");
    CHECK(spawn.find("CoopPuppet::SetBombHolders(bomb_holders, bombs_in_hands);") != std::string::npos);
    CHECK(spawn.find("Rekey(r, true);") != std::string::npos);
}

TEST_CASE("carry-edge-0121: held, the carrier copy's Lifter never takes or loses our Link: freed after kNoHoldUs") {
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    const auto lifted = [&](Victim& v, std::uint64_t now) {
        REQUIRE(v.Ask(proto::LiftAsk{1, 2, 0}, Here(), close_by, now).refusal == proto::LiftRefusal::none);
    };
    const auto place = [](Victim& v, std::uint64_t now) {
        v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 0, {}, {}}, now);
    };
    {  // never taken: held (input off) until kNoHoldUs, then freed and told
        Victim v;
        std::uint64_t now = 1'000'000;
        lifted(v, now);
        Local l = Here();
        l.lifter_holds = false;
        Victim::Step s;
        while (now < 1'000'000 + kNoHoldUs - kFrame) {
            place(v, now);
            s = v.Frame(l, now += kFrame);
            REQUIRE(s.input_off);
        }
        place(v, now);
        s = v.Frame(l, now += 2 * kFrame);
        REQUIRE(s.freed);
        CHECK(s.freed->refusal == proto::LiftRefusal::freed);
        CHECK(s.not_held);
        CHECK_FALSE(s.input_off);
        CHECK(v.By() == 0);
    }
    {  // held, then lost (the copy dropped us here): freed kNoHoldUs after the last held frame
        Victim v;
        std::uint64_t now = 1'000'000;
        lifted(v, now);
        Local l = Here();
        l.lifter_holds = true;
        for (int i = 0; i < 300; ++i) {  // 5 s held: never freed while held
            place(v, now);
            REQUIRE(v.Frame(l, now += kFrame).input_off);
        }
        l.lifter_holds = false;
        const std::uint64_t lost = now;
        Victim::Step s;
        while (!s.freed && now - lost < 2 * kNoHoldUs) {
            place(v, now);
            s = v.Frame(l, now += kFrame);
        }
        REQUIRE(s.freed);
        CHECK(s.not_held);
        CHECK(now - lost >= kNoHoldUs);
    }
    {  // not known (no director read): no check, as before
        Victim v;
        std::uint64_t now = 1'000'000;
        lifted(v, now);
        for (int i = 0; i < 300; ++i) {
            place(v, now);
            REQUIRE(v.Frame(Here(), now += kFrame).input_off);
        }
    }
    {  // thrown: the hold check is not the throw's (the game's own fall ends it)
        Victim v;
        std::uint64_t now = 1'000'000;
        lifted(v, now);
        Local l = Here();
        l.lifter_holds = false;
        proto::LiftPlace thrown{1, 2, proto::LiftPhase::flying, {1, 2, 3}, 0, {}, {}};
        thrown.velocity = Vec3{};
        v.Place(thrown, now);
        for (int i = 0; i < 150; ++i) {  // 2.5 s in the air
            const auto s = v.Frame(l, now += kFrame);
            REQUIRE(s.flying);
            REQUIRE_FALSE(s.freed);
        }
    }
}

TEST_CASE("carry-edge-0121: our Link down while lifting: the lift ends with a landed place, no new ask") {
    Lifter lifter = Lifting();
    std::uint64_t now = 0;
    CHECK_FALSE(lifter.EndOurDown());  // nothing going on
    lifter.Frame(kLink, {Lifted()}, now += kFrame);
    REQUIRE(lifter.Frame(kLink, {Lifted()}, now += kFrame).ask);
    lifter.Answer(proto::LiftAnswer{2, 1, proto::LiftRefusal::none, 0}, now);
    REQUIRE(lifter.Frame(kLink, {Lifted()}, now += kFrame).place);
    const auto end = lifter.EndOurDown();
    REQUIRE(end);
    CHECK(end->phase == proto::LiftPhase::landed);
    CHECK(end->lifted == 2);
    CHECK(end->position == Vec3{0.3f, 0.9f, 0.0f});
    CHECK(lifter.Held() == 0);
    CHECK(lifter.Now() == Lifter::State::idle);
    // Still raised (the game drops it by its own let-go next): not asked again until it is down.
    for (int i = 0; i < 5; ++i) CHECK_FALSE(lifter.Frame(kLink, {Lifted()}, now += kFrame).ask);
    // The lifted game ends it on that landed place.
    Victim v;
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 1}, Here(), Vec3{10.5f, 0.0f, 10.0f}, 0).refusal == proto::LiftRefusal::none);
    proto::LiftPlace landed = *end;
    landed.player_number = 1;
    v.Place(landed, kFrame);
    const auto s = v.Frame(Here(), 2 * kFrame);
    CHECK_FALSE(s.input_off);
    CHECK(v.By() == 0);
}

TEST_CASE("carry-edge-0121: both lift each other at once: both refuse (each is asking: busy), nobody held") {
    // Each game's Lifter is asking (Held() != 0) when the other's ask arrives: lifting = busy on both.
    Lifter a = Lifting(), b = Lifting();
    std::uint64_t now = 0;
    a.Frame(kLink, {Lifted(2)}, now += kFrame);
    b.Frame(kLink, {Lifted(1)}, now);
    const auto ask_a = a.Frame(kLink, {Lifted(2)}, now += kFrame).ask;
    const auto ask_b = b.Frame(kLink, {Lifted(1)}, now).ask;
    REQUIRE(ask_a);
    REQUIRE(ask_b);
    Victim va, vb;
    Local la = Here(1), lb = Here(2);
    la.lifting = a.Held() != 0;
    lb.lifting = b.Held() != 0;
    const auto ans_b = vb.Ask(proto::LiftAsk{1, 2, ask_a->lift}, lb, Vec3{10.5f, 0.0f, 10.0f}, now);
    const auto ans_a = va.Ask(proto::LiftAsk{2, 1, ask_b->lift}, la, Vec3{10.5f, 0.0f, 10.0f}, now);
    CHECK(ans_a.refusal == proto::LiftRefusal::busy);
    CHECK(ans_b.refusal == proto::LiftRefusal::busy);
    CHECK(va.By() == 0);
    CHECK(vb.By() == 0);
    a.Answer(proto::LiftAnswer{2, 1, ans_b.refusal, ask_a->lift}, now);
    b.Answer(proto::LiftAnswer{1, 2, ans_a.refusal, ask_b->lift}, now);
    CHECK(a.Held() == 0);
    CHECK(b.Held() == 0);
}

TEST_CASE("carry-edge-0121: Race mode shares no lift (LiftsShared)") {
    CHECK(LiftsShared(true, false));
    CHECK_FALSE(LiftsShared(true, true));
    CHECK_FALSE(LiftsShared(false, false));
    CHECK_FALSE(LiftsShared(false, true));
}

// carry-smooth-0121 (a): the copy our Link threw stays the game's own throw until it lands and its player's samples
// (show-delay late: still in our hands at the let-go) catch up; never pulled back into the hands.
TEST_CASE("lift player: a thrown copy is left to the game's throw until it lands and its samples catch up (ReleaseLeft)") {
    const Vec3 hands{0.0f, 1.0f, 0.0f};
    // The game flies it 0.1 m a frame for 20 frames to x = 2 m, then rests; the samples follow the same arc 12 frames
    // late (show delay + latency).
    auto game_at = [&](int f) { return Vec3{0.1f * static_cast<float>(std::min(f, 20)), f < 20 ? 1.0f : 0.0f, 0.0f}; };
    auto sample_at = [&](int f) { return f < 12 ? hands : game_at(f - 12); };
    ReleaseLeft t;
    std::uint64_t now = 10'000;
    t.Start(game_at(0), now);
    REQUIRE(t.Active());
    int f = 0;
    int handed = -1;
    for (f = 1; f < 120; ++f) {
        now += 16;
        if (!t.Frame(game_at(f), sample_at(f), std::nullopt, now)) {
            handed = f;
            break;
        }
    }
    REQUIRE(handed > 0);
    CHECK(t.Ended() == ReleaseLeft::End::caught_up);
    CHECK_FALSE(ReleaseEases(t.Ended()));
    CHECK(handed >= 20 + kRestFrames);                                    // not before it landed and rested
    CHECK(Distance(sample_at(handed), game_at(handed)) <= kThrowHandM);  // the hand-over eases at most this far
    CHECK(t.Flown() == doctest::Approx(Distance(game_at(20), game_at(0))));
}

TEST_CASE("lift player: a thrown copy the game did not fly is handed back at once to its samples (ReleaseLeft)") {
    const Vec3 hands{0.0f, 1.0f, 0.0f};
    ReleaseLeft t;
    std::uint64_t now = 10'000;
    t.Start(hands, now);
    int f = 0;
    while (t.Frame(hands, Vec3{0.5f * static_cast<float>(f), 1.0f, 0.0f}, std::nullopt, now += 16)) ++f;
    CHECK(t.Ended() == ReleaseLeft::End::not_flown);
    CHECK(f + 1 == kRestFrames);  // as soon as it reads at rest: no longer than before this window, ~8 frames
}

TEST_CASE("lift player: a thrown copy whose samples land elsewhere, or never rests, or is not read, is handed back") {
    const Vec3 hands{0.0f, 1.0f, 0.0f};
    const Vec3 landed{2.0f, 0.0f, 0.0f};
    {
        // interactions-smooth P1 (d): landed by a wall on our screen, the samples elsewhere and still moving, their
        // speed not known: kHandBackWaitMs after the rest, eased (no sit then jump).
        ReleaseLeft t;
        std::uint64_t now = 10'000;
        t.Start(hands, now);
        t.Frame(landed, hands, std::nullopt, now += 16);  // the throw's one big step
        std::uint64_t rested = 0;
        int frames = 1;
        float x = 3.5f;
        while (t.Frame(landed, Vec3{x += 0.05f, 0.0f, 0.0f}, std::nullopt, now += 16)) {
            if (++frames == kRestFrames + 1) rested = now;  // (the frame it reads at rest)
        }
        CHECK(t.Ended() == ReleaseLeft::End::wait);
        CHECK(ReleaseEases(t.Ended()));
        CHECK(now - rested >= kHandBackWaitMs);
        CHECK(now - rested <= kHandBackWaitMs + 16);
    }
    {
        // Never at rest (sliding down a slope): the time cap.
        ReleaseLeft t;
        std::uint64_t now = 10'000;
        t.Start(hands, now);
        float x = 0.0f;
        while (t.Frame(Vec3{x += 0.05f, 0.0f, 0.0f}, hands, std::nullopt, now += 16)) {
        }
        CHECK(t.Ended() == ReleaseLeft::End::cap);
        CHECK(now - 10'000 >= kThrowLeftMaxMs);
        CHECK(now - 10'000 <= kThrowLeftMaxMs + 16);
    }
    {
        ReleaseLeft t;
        t.Start(hands, 10'000);
        CHECK_FALSE(t.Frame(std::nullopt, hands, std::nullopt, 10'016));
        CHECK(t.Ended() == ReleaseLeft::End::not_read);
        CHECK_FALSE(t.Active());
        ReleaseLeft u;
        u.Start(std::nullopt, 10'000);
        CHECK_FALSE(u.Active());
        CHECK_FALSE(u.Frame(hands, hands, std::nullopt, 10'016));
    }
}

// interactions-smooth P1 (b)/(c): the copy is never held for samples that are out of the hands and at rest, or whose
// flight is over; samples still in the hands never end it early (no pull back into the hands).
TEST_CASE("interactions-smooth P1: ReleaseLeft hands back on the samples' rest or landing, eased, never to the hands") {
    const Vec3 hands{0.0f, 1.0f, 0.0f};
    const Vec3 landed{2.0f, 0.0f, 0.0f};
    SUBCASE("(b) samples at rest out of the hands, 1.5 m off: at the copy's rest, eased") {
        ReleaseLeft t;
        std::uint64_t now = 10'000;
        t.Start(hands, now);
        t.Frame(landed, hands, std::nullopt, now += 16);
        int frames = 1;
        while (t.Frame(landed, Vec3{3.5f, 0.0f, 0.0f}, std::nullopt, now += 16)) ++frames;
        CHECK(t.Ended() == ReleaseLeft::End::samples_rest);
        CHECK(ReleaseEases(t.Ended()));
        CHECK(frames <= kRestFrames + 1);  // within a frame of the copy's rest (the samples read at rest too)
    }
    SUBCASE("(c) samples keep moving after landing (sliding), their up/down speed ~0: eased within 0.6 s") {
        ReleaseLeft t;
        std::uint64_t now = 10'000;
        t.Start(hands, now);
        t.Frame(landed, hands, std::nullopt, now += 16);
        float x = 3.0f;
        const std::uint64_t start = now;
        while (t.Frame(landed, Vec3{x += 0.05f, 0.0f, 0.0f}, Vec3{3.0f, 0.1f, 0.0f}, now += 16)) {
        }
        CHECK(t.Ended() == ReleaseLeft::End::samples_landed);
        CHECK(ReleaseEases(t.Ended()));
        CHECK(now - start <= 600);
    }
    SUBCASE("samples still in the hands (late), at rest and level: not handed back to the hands until (d)") {
        ReleaseLeft t;
        std::uint64_t now = 10'000;
        t.Start(hands, now);
        t.Frame(landed, hands, std::nullopt, now += 16);
        int frames = 1;
        while (t.Frame(landed, hands, Vec3{0.0f, 0.0f, 0.0f}, now += 16)) ++frames;
        CHECK(t.Ended() == ReleaseLeft::End::wait);
        CHECK(frames > kRestFrames + 30);
    }
    SUBCASE("(c) needs the samples' speed: not known -> skipped") {
        ReleaseLeft t;
        std::uint64_t now = 10'000;
        t.Start(hands, now);
        t.Frame(landed, hands, std::nullopt, now += 16);
        float x = 3.0f;
        while (t.Frame(landed, Vec3{x += 0.05f, 0.0f, 0.0f}, std::nullopt, now += 16)) {
        }
        CHECK(t.Ended() == ReleaseLeft::End::wait);
    }
    SUBCASE("mid-flight samples (falling fast) do not end it") {
        ReleaseLeft t;
        std::uint64_t now = 10'000;
        t.Start(hands, now);
        t.Frame(landed, hands, std::nullopt, now += 16);
        float x = 3.0f;
        while (t.Frame(landed, Vec3{x += 0.05f, 0.0f, 0.0f}, Vec3{3.0f, -4.0f, 0.0f}, now += 16)) {
        }
        CHECK(t.Ended() == ReleaseLeft::End::wait);
    }
}

namespace {
// A carried copy at the hands, our Link facing +z.
Lifter CarryingFacing(std::uint64_t& now, std::optional<Vec3> facing) {
    Lifter l = Carrying(now);
    l.SetOurFacing(facing);
    return l;
}
}  // namespace

TEST_CASE("interactions-smooth P1: the throw mark on the let-go frame, our facing x kMarkSpeed, 4 times, same lift") {
    std::uint64_t now = 0;
    Lifter l = CarryingFacing(now, Vec3{0.0f, 0.0f, 1.0f});
    const std::uint16_t lift = l.Lift();
    REQUIRE(lift != 0);
    l.SetOurLift(OurLift::releasing);
    l.SetOurThrow(true);
    auto out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::held);
    // The let-go frame itself: the mark (no 30 ms wait).
    out = l.Frame(kLink, {LetGoCopy()}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.thrown);
    CHECK_FALSE(out.repeat);
    CHECK_FALSE(out.measured);
    CHECK(out.place->phase == proto::LiftPhase::flying);
    CHECK(out.place->position == Vec3{0.0f, 1.2f, 0.0f});
    CHECK(out.place->lift == lift);
    REQUIRE(out.place->velocity);
    CHECK(*out.place->velocity == Vec3{0.0f, 0.0f, kMarkSpeed});
    CHECK(third_hold::ThrowVelocityUsable(*out.place->velocity));
    CHECK(l.Held() == 0);
    const proto::LiftPlace mark = *out.place;
    int repeats = 0;
    for (int i = 0; i < 10; ++i) {
        out = l.Frame(kLink, {LetGoCopy(Vec3{0.0f, 1.0f, 0.3f * i})}, now += kFrame);
        if (!out.place) continue;
        ++repeats;
        CHECK(out.repeat);
        CHECK(out.place->position == mark.position);
        CHECK(out.place->lift == lift);
        CHECK(out.place->velocity == mark.velocity);
    }
    CHECK(repeats == kMarkRepeat - 1);
}

TEST_CASE("interactions-smooth P1: the mark on the late latch frame (46 read after the let-go), from the hands") {
    std::uint64_t now = 0;
    Lifter l = CarryingFacing(now, Vec3{1.0f, 0.0f, 0.0f});
    l.SetOurLift(OurLift::none);
    l.SetOurThrow(false);
    auto out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 1.25f, 0.0f})}, now += kFrame);
    REQUIRE(out.place);
    CHECK_FALSE(out.thrown);  // plain flying: still held on the thrown game
    for (int i = 0; i < 2; ++i) {
        out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.1f * (i + 1), 1.25f, 0.0f})}, now += kFrame);
        REQUIRE(out.place);
        CHECK_FALSE(out.thrown);
    }
    l.SetOurThrow(true);  // row 507: 46 read late
    out = l.Frame(kLink, {Copy(2, {0.8f, 0.0f, 0.0f}, Vec3{0.3f, 1.25f, 0.0f})}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.thrown);
    CHECK(out.place->position == Vec3{0.0f, 1.25f, 0.0f});
    REQUIRE(out.place->velocity);
    CHECK(*out.place->velocity == Vec3{kMarkSpeed, 0.0f, 0.0f});
}

TEST_CASE("interactions-smooth P1: no repeat of the mark once a new lift is asked") {
    std::uint64_t now = 0;
    Lifter l = CarryingFacing(now, Vec3{0.0f, 0.0f, 1.0f});
    l.SetOurLift(OurLift::none);
    l.SetOurThrow(true);
    auto out = l.Frame(kLink, {LetGoCopy()}, now += kFrame);
    REQUIRE(out.thrown);
    const std::uint16_t old = out.place->lift;
    // A new lift starts at once (another copy rises into the hands): its ask, and no old mark after it.
    l.SetOurThrow(false);
    l.SetOurLift(OurLift::picking);
    bool asked = false;
    int repeats_after_ask = 0;
    for (int i = 0; i < 12; ++i) {
        auto c = Copy(3, {0.8f, 0.0f, 0.0f}, Vec3{0.0f, 0.2f * static_cast<float>(i + 1), 0.0f});
        c.held = true;
        out = l.Frame(kLink, {c}, now += kFrame);
        if (out.ask) {
            asked = true;
            CHECK(out.ask->lift != old);
        }
        if (out.place && out.place->lift == old && asked) ++repeats_after_ask;
        if (asked) CHECK_FALSE(out.repeat);
    }
    CHECK(repeats_after_ask == 0);
}

TEST_CASE("interactions-smooth P1: the thrown game takes the first mark and ignores its repeats, ThrowVector heading") {
    std::uint64_t now = 0;
    Victim v = ThrownVictim(now, Vec3{1, 2, 3}, Vec3{0.0f, 0.0f, kMarkSpeed});
    REQUIRE(v.ThrowVelocity());
    CHECK(*v.ThrowVelocity() == Vec3{0.0f, 0.0f, kMarkSpeed});
    for (int i = 0; i < kMarkRepeat - 1; ++i) {
        v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::flying, {1, 2, 3}, 4, Vec3{kMarkSpeed, 0.0f, 0.0f}, {}},
                now += kFrame);
    }
    CHECK(*v.ThrowVelocity() == Vec3{0.0f, 0.0f, kMarkSpeed});  // the first one kept
    // The game's own vector keeps its sizes (forward 120 units, up 170); only the heading turns to the mark's.
    const Vec3 game{120.0f, 170.0f, 0.0f};
    const Vec3 thrown = third_hold::ThrowVector(game, Vec3{0.0f, 0.0f, kMarkSpeed});
    CHECK(thrown[0] == doctest::Approx(0.0f).epsilon(1e-5));
    CHECK(thrown[1] == 170.0f);
    CHECK(thrown[2] == doctest::Approx(120.0f));
}

// interactions-smooth P5: the thrown game moves the landing by the gap between the carrier's let-go (the mark's
// place) and our Link's start at our copy of the carrier's hands (drawn D behind): the same game flight from there.
TEST_CASE("interactions-smooth P5: the throw origin gap moves the landing, the game's flight kept") {
    namespace th = third_hold;
    std::uint64_t now = 0;
    Victim v = ThrownVictim(now, Vec3{1, 2, 3}, Vec3{0.0f, 0.0f, kMarkSpeed});
    REQUIRE(v.ThrowFrom());
    CHECK(*v.ThrowFrom() == Vec3{1, 2, 3});  // the mark's place
    // A repeat of the mark from elsewhere does not move it.
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::flying, {9, 9, 9}, 4, Vec3{kMarkSpeed, 0.0f, 0.0f}, {}}, now += kFrame);
    CHECK(*v.ThrowFrom() == Vec3{1, 2, 3});
    // Running 6 m/s, D - L 95 ms: our Link starts 0.57 m behind the carrier's let-go, along the throw (+x).
    const Vec3 game{120.0f, 170.0f, 0.0f};
    const auto gap = th::ThrowOriginGap(Vec3{10.57f, 5.0f, 0.0f}, Vec3{10.0f, 4.2f, 0.0f});
    REQUIRE(gap);
    CHECK((*gap)[1] == 0.0f);  // flat only: the up part (the flight time) is the game's
    const Vec3 thrown = th::ThrowVectorFrom(game, *gap);
    CHECK(thrown[1] == 170.0f);
    CHECK(thrown[2] == doctest::Approx(0.0f));
    // The game's flat 120 flies ~6.4 m; the moved flight lands 0.57 m further: start + flight = the carrier's landing.
    const float flown = thrown[0] * th::kThrowMetresPerFlatUnit;
    CHECK(10.0f + flown == doctest::Approx(10.57f + game[0] * th::kThrowMetresPerFlatUnit).epsilon(1e-4));
    // Sideways (the carrier walked across its throw): the gap is added the same way.
    const Vec3 side = th::ThrowVectorFrom(game, Vec3{0.0f, 0.0f, -0.4f});
    CHECK(side[2] * th::kThrowMetresPerFlatUnit == doctest::Approx(-0.4f));
    // Noise, a teleport, not finite: no gap. No flat part or a bad vector: kept.
    CHECK_FALSE(th::ThrowOriginGap(Vec3{1.0f, 0.0f, 1.0f}, Vec3{1.05f, 3.0f, 1.0f}));
    CHECK_FALSE(th::ThrowOriginGap(Vec3{5.0f, 0.0f, 0.0f}, Vec3{0.0f, 0.0f, 0.0f}));
    CHECK_FALSE(th::ThrowOriginGap(Vec3{std::nanf(""), 0.0f, 0.0f}, Vec3{}));
    CHECK(th::ThrowVectorFrom(Vec3{0.0f, 170.0f, 0.0f}, Vec3{0.5f, 0.0f, 0.0f}) == Vec3{0.0f, 170.0f, 0.0f});
    CHECK(std::isnan(th::ThrowVectorFrom(Vec3{std::nanf(""), 170.0f, 0.0f}, Vec3{0.5f, 0.0f, 0.0f})[0]));
    // Ended (taken again, freed): no origin is kept for the next throw.
    v.Reset();
    CHECK_FALSE(v.ThrowFrom());
    // The director's note step reads it with the heading, and logs every throw's gap.
    const std::string src = SourceOf("coop_puppet.cpp");
    const auto at = src.find("case Throw::note:");
    REQUIRE(at != std::string::npos);
    const std::string block = src.substr(at, src.find("case Throw::reset:", at) - at);
    CHECK(block.find("th::ThrowVectorFrom(headed, *gap)") != std::string::npos);
    CHECK(block.find("throw origin: ") != std::string::npos);
}

TEST_CASE("carry-hold-rc13 (row 430): the carrier's Lifter waits while parked, settling or busy, no try spent") {
    using D = ThirdHold::Do;
    ThirdHold t;
    // rc13 B 7204-7223: busy for many frames (parked, then the game's own drop): nothing called, nothing spent.
    for (int i = 0; i < 60; ++i) REQUIRE(t.Frame(true, false, false, true) == D::nothing);
    CHECK_FALSE(t.Bound());
    // Ready: the usual bind, lift, unbind, kLiftTries times, then said once.
    for (int i = 0; i < third_hold::kLiftTries; ++i) {
        REQUIRE(t.Frame(true, false, false) == D::bind);
        REQUIRE(t.Frame(true, false, false) == D::lift);
        REQUIRE(t.Frame(true, false, false) == D::unbind);
    }
    CHECK(t.Frame(true, false, false) == D::lift_gave_up);
    CHECK(t.Frame(true, false, false) == D::nothing);
    // A bound cell unbinds when it turns busy (no lift on a busy Lifter).
    ThirdHold b;
    REQUIRE(b.Frame(true, false, false) == D::bind);
    CHECK(b.Frame(true, false, false, true) == D::unbind);
    CHECK(b.Frame(true, false, false, true) == D::nothing);
    // Held, then dropped by the game: busy while its Lifter is not free, then tried again (tries reset by the hold).
    ThirdHold h;
    REQUIRE(h.Frame(true, false, false) == D::bind);
    REQUIRE(h.Frame(true, false, false) == D::lift);
    REQUIRE(h.Frame(true, true, false) == D::unbind);
    CHECK(h.Frame(true, true, false) == D::nothing);
    for (int i = 0; i < 20; ++i) REQUIRE(h.Frame(true, false, false, true) == D::nothing);
    CHECK(h.Frame(true, false, false) == D::bind);
    CHECK(h.Frame(true, false, false) == D::lift);
    // Busy is never a reason to drop what it holds: held and not wanted is let go as before.
    ThirdHold g;
    CHECK(g.Frame(false, true, false, true) == D::let_go);
}

TEST_CASE("carry-hold-rc13 (row 431): after a spent lift, a NEW press the game takes this copy on is kept (no shove)") {
    const Vec3 floor{1.0f, 0.0f, 0.0f};
    const Vec3 across{0.1f, 0.15f, 0.0f};  // the copy pressed against our Link: never 'down' where we drew it
    const std::optional<Vec3> ours = kLink;
    const auto picking = std::optional<OurLift>(OurLift::picking);
    const auto carrying = std::optional<OurLift>(OurLift::carrying);
    const auto none = std::optional<OurLift>(OurLift::none);
    LiftYield y;
    REQUIRE(y.Frame(across, floor, ours, picking, none, false, false, true, HeldBy::this_copy));
    REQUIRE_FALSE(y.Frame(across, floor, ours, carrying, picking, false, true, true, HeldBy::this_copy));  // held
    // The carry ended (the game let go): spent; the same press's lift still on: not kept.
    CHECK_FALSE(y.Frame(across, floor, ours, carrying, carrying, false, false, true, HeldBy::this_copy));
    // Our Link's lift over, the copy still not down (rc13 A 8909-9036).
    CHECK_FALSE(y.Frame(across, floor, ours, none, carrying, false, false, true, HeldBy::nothing));
    // A new press: the game's Lifter takes THIS copy: kept (old code: spent -> LetGoFirst dropped it, placed again).
    const bool kept = y.Frame(across, floor, ours, picking, none, false, false, true, HeldBy::this_copy);
    CHECK(kept);
    LetGo g;
    CHECK(g.Frame(true, kept) == LetGo::Do::nothing);
    // Still never for a press the game takes nothing on, nor another thing.
    LiftYield n;
    REQUIRE(n.Frame(across, floor, ours, picking, none, false, false, true, HeldBy::this_copy));
    REQUIRE_FALSE(n.Frame(across, floor, ours, carrying, picking, false, true, true, HeldBy::this_copy));
    REQUIRE_FALSE(n.Frame(across, floor, ours, carrying, carrying, false, false, true, HeldBy::this_copy));
    REQUIRE_FALSE(n.Frame(across, floor, ours, none, carrying, false, false, true, HeldBy::nothing));
    CHECK_FALSE(n.Frame(across, floor, ours, picking, none, false, false, true, HeldBy::other));
}

TEST_CASE("carry-hold-rc13 (row 430): thrown while the carrier copy's Lifter did not hold us: our own at once") {
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    proto::LiftPlace thrown{1, 2, proto::LiftPhase::flying, {1, 2, 3}, 0, {}, {}};
    thrown.velocity = Vec3{};
    {  // never held here (rc13 B 7300 -> 7484: input off 4 s): ended on the first frame, no answer
        Victim v;
        std::uint64_t now = 1'000'000;
        REQUIRE(v.Ask(proto::LiftAsk{1, 2, 0}, Here(), close_by, now).refusal == proto::LiftRefusal::none);
        Local l = Here();
        l.lifter_holds = false;
        for (int i = 0; i < 30; ++i) REQUIRE(v.Frame(l, now += kFrame).input_off);
        v.Place(thrown, now);
        const auto s = v.Frame(l, now += kFrame);
        CHECK(s.not_held);
        CHECK_FALSE(s.flying);
        CHECK_FALSE(s.input_off);
        CHECK_FALSE(s.freed);
        CHECK(v.By() == 0);
        // and the next lift is not refused as busy
        CHECK(v.Ask(proto::LiftAsk{1, 2, 1}, Here(), close_by, now += kFrame).refusal == proto::LiftRefusal::none);
    }
    {  // held when thrown: the game's own throw flies us, as before
        Victim v;
        std::uint64_t now = 1'000'000;
        REQUIRE(v.Ask(proto::LiftAsk{1, 2, 0}, Here(), close_by, now).refusal == proto::LiftRefusal::none);
        Local l = Here();
        l.lifter_holds = true;
        for (int i = 0; i < 30; ++i) REQUIRE(v.Frame(l, now += kFrame).input_off);
        v.Place(thrown, now);
        l.lifter_holds = false;  // in the air: the Lifter let go
        for (int i = 0; i < 60; ++i) {
            const auto s = v.Frame(l, now += kFrame);
            REQUIRE(s.flying);
            REQUIRE_FALSE(s.not_held);
        }
    }
}

TEST_CASE("carry-hold-rc13 review: the carrier plays LiftReady after the unpark, not busy, the lift is called") {
    using D = ThirdHold::Do;
    using third_hold::CarrierReady;
    using third_hold::kCarrierReadyFrames;
    // Parked: never ready. Just unparked: not ready until kCarrierReadyFrames live frames, whatever it plays.
    CHECK_FALSE(CarrierReady(true, true, 1000));
    CHECK_FALSE(CarrierReady(true, false, 0));
    CHECK_FALSE(CarrierReady(true, false, kCarrierReadyFrames - 1));
    CHECK(CarrierReady(true, false, kCarrierReadyFrames));
    CHECK(CarrierReady(false, true, 0));  // not a real Player: no park of its own
    // rc13 B 7210 -> 7214: unparked, then its own command is the carry's 'LiftReady' (not a move command, which made the
    // old settle gate true every frame). Only the live frames count: after them the lift is called.
    ThirdHold t;
    std::uint32_t live = 0;
    int lifts = 0;
    for (int frame = 0; frame < 40; ++frame) {
        const bool busy = !CarrierReady(true, false, live);
        if (live < kCarrierReadyFrames) ++live;
        const auto d = t.Frame(true, false, false, busy);
        if (frame < static_cast<int>(kCarrierReadyFrames)) REQUIRE(d == D::nothing);
        if (d == D::lift) ++lifts;
    }
    CHECK(lifts >= 1);
    // A carrier live long before the carry (unparked earlier) is ready at once.
    ThirdHold n;
    CHECK(n.Frame(true, false, false, !CarrierReady(true, false, kCarrierReadyFrames)) == D::bind);
    CHECK(n.Frame(true, false, false, !CarrierReady(true, false, kCarrierReadyFrames)) == D::lift);
}

TEST_CASE("carry-held-grav: our Link's gravity 0 only while the carrier copy's Lifter holds it, 1 again at any end") {
    // Only held AND carried (not thrown): the yes alone, a throw, or the Lifter not holding give no 0.
    CHECK(HeldGravityWanted(true, true));
    CHECK_FALSE(HeldGravityWanted(true, false));   // asked yes, not taken yet (or dropped): its own gravity
    CHECK_FALSE(HeldGravityWanted(false, true));   // thrown (Carried false): the game's throw falls by its own
    CHECK_FALSE(HeldGravityWanted(false, false));
    constexpr std::uint64_t link = 0x1050000000;
    HeldGravity g;
    CHECK_FALSE(g.Frame(false, link));              // never held: nothing called
    for (int i = 0; i < 5; ++i) {                  // held: 0 renewed every frame
        const auto w = g.Frame(true, link);
        REQUIRE(w);
        CHECK(*w == 0.0f);
        g.Given(*w);
    }
    auto w = g.Frame(false, link);                 // the hold ends: 1 once
    REQUIRE(w);
    CHECK(*w == 1.0f);
    CHECK(g.Frame(false, link) == std::optional<float>(1.0f));  // a call not made: asked again
    g.Given(1.0f);
    CHECK_FALSE(g.Frame(false, link));             // given: nothing more
    // Not read (0) keeps the actor: a hold ending in that gap still puts 1 back on the same actor.
    g.Given(*g.Frame(true, link));
    CHECK_FALSE(g.Frame(false, 0));
    CHECK(g.Frame(false, link) == std::optional<float>(1.0f));
    // A different actor (a load) starts at the game's own 1: nothing owed.
    HeldGravity h;
    h.Given(*h.Frame(true, link));
    CHECK_FALSE(h.Frame(false, link + 0x1000));
    // The step is keyed on exactly that rule, and the old lift-hold-0131 step stays gone.
    const std::string src = SourceOf("coop_objects.cpp");
    CHECK(src.find("CarriedGravityStep(") == std::string::npos);
    const auto a = src.find("std::optional<CoopPuppet::Call> HeldGravityStep(CoopPuppet::Guest& guest, bool after_call) {");
    REQUIRE(a != std::string::npos);
    const std::string fn = src.substr(a, src.find("\n}\n", a) - a);
    CHECK(fn.find("HeldGravityWanted(CoopLiftPlayerGame::Carried(), CoopPuppet::OurLinkLifterHeld())") !=
          std::string::npos);
    CHECK(fn.find("kSetMatrix") == std::string::npos);  // no put of our Link
    CHECK(fn.find("kSetLinearVelocity") == std::string::npos);  // no speed of ours
}

TEST_CASE("rows 435/436: a real Player whose Lifter holds an object shows the lift-up whenever its sample is no Lift") {
    using CoopCarriedPose::HeldObjectCommand;
    // Not holding: the sample as it is (no carry pose from a stand or a move).
    CHECK(HeldObjectCommand("Wait", false) == "Wait");
    CHECK(HeldObjectCommand("LiftUp", false) == "LiftUp");
    // Holding: the pick-up, the put and the throw are played as sampled...
    CHECK(HeldObjectCommand("LiftReady", true) == "LiftReady");
    CHECK(HeldObjectCommand("LiftPut", true) == "LiftPut");
    CHECK(HeldObjectCommand("LiftThrow", true) == "LiftThrow");
    // ...and a stand, a move or no sample at all is the lift-up (arms up), also on a take that settled after the
    // pick-up was over (owner 4f9b8f29c: no memory of an earlier sample is needed).
    CHECK(HeldObjectCommand("Wait", true) == CoopCarriedPose::kHeldObjectCommand);
    CHECK(HeldObjectCommand("Move", true) == CoopCarriedPose::kHeldObjectCommand);
    CHECK(HeldObjectCommand("", true) == CoopCarriedPose::kHeldObjectCommand);
    CHECK(CoopCarriedPose::CarrierCommand(CoopCarriedPose::kHeldObjectCommand));
    // The glue: the director uses the rule, keeps no remembered command, and a holder takes its player's poses.
    const std::string src = SourceOf("coop_puppet.cpp");
    CHECK(src.find("carrier_command") == std::string::npos);
    CHECK(src.find("CoopCarriedPose::HeldObjectCommand(command, holds_object)") !=
          std::string::npos);
    // carry-fable-5, the carry walk layer: 'LiftWait' on the upper slot, then slot 0 follows the sample.
    {
        using CoopCarriedPose::WalkLayer;
        using Do = WalkLayer::Do;
        CHECK(CoopCarriedPose::kWalkCommand == "CommonUpper");  // carry-walk-fable-4: the game's own (main+0x26b5068)
        {
            // hold-c: the game's own request for the carry (main+0x26c3fb0), byte for byte.
            const std::uint64_t at = 0x5000;
            // carry-walk-fable-7: the request goes on the Lift sub action's channel (main+0x27e5c64 / 0x27e5ce4:
            // mov w1, #1), one 0xd8 channel after channel 0 (main+0x49ae40-0x49ae5c), never on the main state's.
            CHECK(CoopCarriedPose::kWalkChannel == 1);
            CHECK(CoopCarriedPose::kWalkChannelAt == CoopCarriedPose::kWalkChannel0 + 0xd8);
            const auto r = CoopCarriedPose::WalkRequest(at, 0x7100, "Move");
            REQUIRE(r);
            const auto u64 = [&r](std::size_t o) { std::uint64_t v = 0; std::memcpy(&v, r->data() + o, 8); return v; };
            const auto u32 = [&r](std::size_t o) { std::uint32_t v = 0; std::memcpy(&v, r->data() + o, 4); return v; };
            CHECK(r->size() == 0xd8);
            CHECK(u64(0) == 0x7100);
            for (std::size_t i = 0; i < 4; ++i) {
                CHECK(u64(0x08 + 0x30 * i) == at + 0x14 + 0x30 * i);  // each entry's char* is its own text
                CHECK(u32(0x10 + 0x30 * i) == 0x20);
            }
            CHECK(std::string(reinterpret_cast<const char*>(r->data() + 0x14)) == "CommonUpper");
            CHECK(std::string(reinterpret_cast<const char*>(r->data() + 0x44)) == "Move");
            CHECK((*r)[0x74] == 0);
            CHECK((*r)[0xa4] == 0);
            CHECK((*r)[0xc8] == 0xe);  // the arms: slots 1-3
            CHECK((*r)[0xc9] == 0x1);  // the legs: slot 0
            CHECK(((*r)[0xca] == 0 && (*r)[0xcb] == 0));
            CHECK(u64(0xcc) == 0);     // no flags
            CHECK_FALSE(CoopCarriedPose::WalkRequest(at, 0x7100, ""));
            CHECK_FALSE(CoopCarriedPose::WalkRequest(at, 0x7100, std::string(0x20, 'a')));
            CHECK(CoopCarriedPose::WalkRequest(at, 0x7100, std::string(0x1f, 'a')));
            // carry-walk-fable-5: ours is known by entry 0 (and its legs by entry 1); the take-back's request.
            CHECK(CoopCarriedPose::WalkRequestOurs(*r));
            CHECK(CoopCarriedPose::WalkRequestOurs(*r, "Move"));
            CHECK_FALSE(CoopCarriedPose::WalkRequestOurs(*r, "Wait"));  // its legs' command changed: handed again
            std::array<std::uint8_t, CoopCarriedPose::kWalkRequestBytes> own{};  // its own state's: 'Wait', every bit
            std::memcpy(own.data() + 0x14, "Wait", 4);
            own[0xc8] = 0x1f;
            own[0xcc] = 0x00;
            own[0xcd] = 0x01;  // (flags 0x100: the component's step saw it)
            CHECK_FALSE(CoopCarriedPose::WalkRequestOurs(own));
            CHECK_FALSE(CoopCarriedPose::WalkRequestOurs({}));
            auto arms_elsewhere = *r;
            arms_elsewhere[0xc8] = 0x1f;
            CHECK_FALSE(CoopCarriedPose::WalkRequestOurs(arms_elsewhere));
            const auto back = CoopCarriedPose::WalkRequestAt(own, 0x9000, 0x7100);
            std::uint64_t v = 0;
            std::memcpy(&v, back.data(), 8);
            CHECK(v == 0x7100);
            for (std::size_t i = 0; i < 4; ++i) {
                std::uint32_t cap = 0;
                std::memcpy(&v, back.data() + 0x08 + 0x30 * i, 8);
                std::memcpy(&cap, back.data() + 0x10 + 0x30 * i, 4);
                CHECK(v == 0x9000 + 0x14 + 0x30 * i);
                CHECK(cap == 0x20);
            }
            CHECK(CoopCarriedPose::WalkRequestText(back, 0) == "Wait");
            CHECK(CoopCarriedPose::WalkRequestText(back, 1).empty());
            CHECK((back[0xc8] == 0x1f && back[0xcd] == 0x01));  // masks and flags as they were
            const auto empty = CoopCarriedPose::WalkRequestAt({}, 0x9000, 0x7100);  // none kept: the cleared channel
            CHECK((CoopCarriedPose::WalkRequestText(empty, 0).empty() && empty[0xc8] == 0 && empty[0xc9] == 0));
            std::array<std::uint8_t, CoopCarriedPose::kWalkRequestBytes> unended{};
            std::memset(unended.data() + 0x14, 'a', 0x20);
            CHECK(CoopCarriedPose::WalkRequestText(CoopCarriedPose::WalkRequestAt(unended, 0, 0), 0).size() == 0x1f);
        }
        {
            // carry-walk-fable-5: the asks start again once the request showed (kMaxAsks is for one that never shows).
            WalkLayer a;
            std::uint64_t f = 1;
            for (int round = 0; round < 3 * WalkLayer::kMaxAsks; ++round) {
                CHECK(a.Frame(true, 1, false, f) == Do::play_upper);  // (its own state handed another request)
                f += WalkLayer::kAskGapFrames;
                CHECK(a.Frame(true, 1, true, f++) == Do::nothing);
                CHECK(a.Frame(true, 1, true, f++) == Do::nothing);
                f += WalkLayer::kAskGapFrames;
            }
            CHECK(a.Asks() == 1);
            CHECK(a.Frame(false, 1, false, f) == Do::sync_upper);  // the carry over: the slots are still synced back
        }
        CHECK(CoopCarriedPose::UpperCommand("CommonUpper"));
        CHECK(CoopCarriedPose::UpperCommand("ItemEmptyUpper"));
        CHECK(!CoopCarriedPose::UpperCommand("Wait"));
        WalkLayer w;
        CHECK(w.Frame(false, 3, false, 1) == Do::nothing);  // no carry: nothing, nothing to undo
        CHECK(w.Frame(true, 0, false, 2) == Do::nothing);   // the upper slot not known: the pinned clip as before
        CHECK(!w.Shows());
        CHECK(w.Frame(true, 3, false, 10) == Do::play_upper);
        CHECK(w.Frame(true, 3, false, 11) == Do::nothing);  // a play shows from the next frames on: no ask a frame
        CHECK(w.Frame(true, 3, true, 12) == Do::nothing);
        CHECK(w.Shows());                                   // slot 0 may follow the sample now
        CHECK(w.AskSlot() == 3);                            // the first ask: the upper slot itself
        CHECK(w.Frame(true, 3, false, 13) == Do::play_upper);  // not all three show: the next slot is asked
        CHECK(!w.Shows());
        CHECK(w.AskSlot() == 4);
        CHECK(w.Frame(true, 3, false, 13 + WalkLayer::kAskGapFrames) == Do::play_upper);
        CHECK(w.AskSlot() == 5);
        CHECK(w.Frame(true, 3, false, 13 + 2 * WalkLayer::kAskGapFrames) == Do::play_upper);
        CHECK(w.AskSlot() == 3);                            // in turn
        CHECK(w.Frame(false, 3, false, 40) == Do::sync_upper);  // over (a throw, a put, let go): the three slots
        CHECK(w.SyncSlot() == 3);                               // follow slot 0 again, one a frame
        CHECK(w.Syncing());
        CHECK(w.Frame(false, 3, false, 41) == Do::sync_upper);
        CHECK(w.SyncSlot() == 4);
        CHECK(w.Frame(false, 3, false, 42) == Do::sync_upper);
        CHECK(w.SyncSlot() == 5);
        CHECK(!w.Syncing());
        CHECK(w.Frame(false, 3, false, 43) == Do::nothing);     // once each
        WalkLayer n;  // never shows: kMaxAsks asks, said once, then left
        int asks = 0;
        for (std::uint64_t f = 0; f < 2000; ++f) asks += n.Frame(true, 2, false, f) == Do::play_upper ? 1 : 0;
        CHECK(asks == WalkLayer::kMaxAsks);
        CHECK(n.GaveUp());
        CHECK(!n.GaveUp());
        // the game's own plays on a held carrier: slot 0 as before; its upper slot only once set, never LiftWait
        CoopCarriedPose::Carriers c;
        const std::optional<std::string> slot0 = std::string("LiftUp");
        c.Frame(4, 1, true, 0x1000, 0x2000, slot0, "LiftUp", 100);
        CHECK(c.SkipPlay(0x1000, 0, "Wait", 110));
        CHECK(!c.SkipPlay(0x1000, 3, "ItemEmptyUpper", 110));
        c.SetUpper(4, 3);
        CHECK(c.SkipPlay(0x1000, 3, "ItemEmptyUpper", 110));
        CHECK(!c.SkipPlay(0x1000, 3, "CommonUpper", 110));
        CHECK(c.SkipPlay(0x1000, 3, "LiftWait", 110));        // (only the big rock's, never ours)
        CHECK(c.SkipPlay(0x1000, 4, "ItemEmptyUpper", 110));  // the three slots of the game's mask
        CHECK(c.SkipPlay(0x1000, 5, "ItemEmptyUpper", 110));
        CHECK(!c.SkipPlay(0x1000, 5, "CommonUpper", 110));
        CHECK(!c.SkipPlay(0x1000, 6, "ItemEmptyUpper", 110));
        CHECK(!c.SkipPlay(0x1000, 2, "ItemEmptyUpper", 110));
        CHECK(!c.SkipPlay(0x1000, 3, "ItemEmptyUpper", 100 + CoopCarriedPose::Carriers::kStaleMs));  // stale
        c.SetUpper(4, -1);
        CHECK(!c.SkipPlay(0x1000, 3, "ItemEmptyUpper", 110));
    }
    CHECK(src.find("walk.Frame(want_upper, upper, shows, frames_)") != std::string::npos);
    // carry-walk-fable-2: the upper slot is the AS file's 'Upper' (1) from the start and after a new game process,
    // never 0 (a game whose own Link never carries found none: the carrier glided on the held player's screen).
    CHECK(CoopCarriedPose::kUpperSlot == 1);
    CHECK(src.find("static std::int32_t s_upper = CoopCarriedPose::kUpperSlot;") != std::string::npos);
    CHECK(src.find("s_upper = 0;") == std::string::npos);
    {
        CoopCarriedPose::WalkLayer w;  // with the slot known from the first frame the layer asks at once
        CHECK(w.Frame(true, CoopCarriedPose::kUpperSlot, false, 1) == CoopCarriedPose::WalkLayer::Do::play_upper);
        CHECK(w.Frame(true, CoopCarriedPose::kUpperSlot, true, 2) == CoopCarriedPose::WalkLayer::Do::nothing);
        CHECK(w.Shows());
    }
    CHECK(src.find("const bool want_upper = wanted && upper_now.has_value();") != std::string::npos);
    CHECK(src.find("carriers.SetUpper(number, want_upper ? upper : -1)") != std::string::npos);
    const auto a = src.find("bool Director::HolderTakesPose(const Slot& slot) const {");
    REQUIRE(a != std::string::npos);
    const std::string fn = src.substr(a, src.find("\n}\n", a) - a);
    CHECK(fn.find("slot.native && !slot.native_parked") != std::string::npos);
    CHECK(fn.find("slot.object_actor != 0 && slot.object_last_held") != std::string::npos);
    CHECK(fn.find("slot.third_carried != 0 && slot.third_last_held") != std::string::npos);
    CHECK(src.find("} else if (HolderTakesPose(slot)) {") != std::string::npos);
    // carry-fable-5: and for the whole carry of our Link by this player (no glide before the take or after a lost
    // hold), with the proof lines of what the game does with the written poses.
    CHECK(fn.find("carries_us") != std::string::npos);
    CHECK(fn.find("g_our_carrier.load(std::memory_order_relaxed) == PlayerOf(slot.number)") != std::string::npos);
    CHECK(src.find("CoopPose::TakeWritesOf(holder->actor)") != std::string::npos);
}

TEST_CASE("rows 435/436: a held copy placed by its owner's places has gravity 0 while placed, 1 again after") {
    using CoopLiftPlayer::HeldCopyGravity;
    HeldCopyGravity g;
    constexpr std::uint64_t cucco = 0x5000, ruto = 0x6000;
    CHECK_FALSE(g.Frame());  // nothing stilled: no call
    g.Stilled(cucco);
    auto w = g.Frame();
    REQUIRE(w);
    CHECK(w->actor == cucco);
    CHECK(w->scale == 0.0f);
    // The call not made (another caller's frame): asked again.
    g.Stilled(cucco);
    w = g.Frame();
    REQUIRE(w);
    CHECK(w->scale == 0.0f);
    g.Given(*w);
    // Given once: nothing more while it is stilled every frame.
    for (int i = 0; i < 30; ++i) {
        g.Stilled(cucco);
        CHECK_FALSE(g.Frame());
    }
    // A second copy gets its 0 while the first is held.
    g.Stilled(cucco);
    g.Stilled(ruto);
    w = g.Frame();
    REQUIRE(w);
    CHECK(w->actor == ruto);
    CHECK(w->scale == 0.0f);
    g.Given(*w);
    // The first is no longer stilled (thrown, put down, or taken by a Lifter here): 1 after kQuietFrames, once.
    for (std::uint32_t i = 0; i + 2 < HeldCopyGravity::kQuietFrames; ++i) {
        g.Stilled(ruto);
        CHECK_FALSE(g.Frame());
    }
    g.Stilled(ruto);
    w = g.Frame();
    REQUIRE(w);
    CHECK(w->actor == cucco);
    CHECK(w->scale == 1.0f);
    // Not made: asked again; made: forgotten.
    g.Stilled(ruto);
    w = g.Frame();
    REQUIRE(w);
    CHECK(w->scale == 1.0f);
    g.Given(*w);
    g.Stilled(ruto);
    CHECK_FALSE(g.Frame());
    CHECK(g.Size() == 1);
    // A 0 wins over a 1 owed in the same frame; the 1 follows.
    for (std::uint32_t i = 0; i < HeldCopyGravity::kQuietFrames; ++i) g.Frame();  // ruto quiet now: 1 owed
    g.Stilled(cucco);
    w = g.Frame();
    REQUIRE(w);
    CHECK(w->actor == cucco);
    CHECK(w->scale == 0.0f);
    g.Given(*w);
    g.Stilled(cucco);
    w = g.Frame();
    REQUIRE(w);
    CHECK(w->actor == ruto);
    CHECK(w->scale == 1.0f);
    // A copy that is gone owes nothing; one stilled but never given 0 is forgotten without a call.
    g.Gone(ruto);
    g.Gone(cucco);
    CHECK(g.Size() == 0);
    g.Stilled(cucco);
    for (std::uint32_t i = 0; i < HeldCopyGravity::kQuietFrames; ++i) g.Frame();
    CHECK(g.Size() == 0);
    // At most kMax copies.
    for (std::uint64_t a = 1; a <= HeldCopyGravity::kMax + 4; ++a) g.Stilled(0x9000 + a);
    CHECK(g.Size() == HeldCopyGravity::kMax);
    g.Reset();
    CHECK_FALSE(g.Frame());
    // The glue: only the proven controller class, only after the Mover cleared its speed, one call a frame.
    const std::string src = SourceOf("coop_objects.cpp");
    const auto a = src.find("std::optional<CoopPuppet::Call> HeldCopyGravityStep(CoopPuppet::Guest& guest, bool after_call) {");
    REQUIRE(a != std::string::npos);
    const std::string fn = src.substr(a, src.find("\n}\n", a) - a);
    CHECK(fn.find("vtable != main + CoopLiftPlayer::thrown_velocity::kControllerVtable") != std::string::npos);
    CHECK(fn.find("CoopLiftPlayer::GravityCallOk(main, vtable, function)") != std::string::npos);
    CHECK(fn.find("kSetMatrix") == std::string::npos);
    CHECK(src.find("NoteHeldCopyStilled(actor);") != std::string::npos);
    CHECK(src.find("return HeldGravityCaller(guest, after_call);") != std::string::npos);
}

// carry-fable-5 (owner 7c3cbe93f: "throwing doesn't work 90 percent of the time"): the steps of one throw of our real
// Link: the game's own throw first; while the Lifter still holds after it, the throw's own calls one by one.
TEST_CASE("third_hold::ThrowVelocityUsable: the carrier game's measured throw, never a standstill, a teleport or a NaN") {
    namespace th = CoopLiftPlayer::third_hold;
    using CoopLiftPlayer::Vec3;
    CHECK(th::ThrowVelocityUsable(Vec3{4.0f, 5.0f, -3.0f}));    // a throw: forward and up
    CHECK(th::ThrowVelocityUsable(Vec3{0.0f, -0.6f, 0.0f}));    // let fall from the hands still counts
    CHECK_FALSE(th::ThrowVelocityUsable(Vec3{0.0f, 0.0f, 0.0f}));  // nothing measured: the game's own vector stays
    CHECK_FALSE(th::ThrowVelocityUsable(Vec3{0.1f, 0.2f, 0.1f}));
    CHECK_FALSE(th::ThrowVelocityUsable(Vec3{300.0f, 0.0f, 0.0f}));  // the copy was put elsewhere, not thrown
    CHECK_FALSE(th::ThrowVelocityUsable(Vec3{std::nanf(""), 1.0f, 1.0f}));
    CHECK_FALSE(th::ThrowVelocityUsable(Vec3{1.0f, HUGE_VALF, 1.0f}));
    CHECK(th::kLifterThrowVelocity == 0x258);  // dump main+0x2e51304: str s0, [x0, #0x258]
}

// throw-dist-fable (owner 3d547c248: "Throwing doesnt have any distance at all"): the Lifter's own throw vector keeps
// its sizes (the game's throw units); the carrier game's m/s measure only turns its heading, never replaces it.
TEST_CASE("third_hold::ThrowVector: the game's throw sizes are kept, only the heading follows the carrier's measure") {
    namespace th = CoopLiftPlayer::third_hold;
    using CoopLiftPlayer::Vec3;
    const auto flat = [](const Vec3& v) { return std::sqrt(v[0] * v[0] + v[2] * v[2]); };
    // The owner's throw 1 (B 16854): the set-up's vector and the measure of the same throw.
    const Vec3 game{118.78f, 170.00f, -17.08f}, measured{3.37f, 9.00f, -0.48f};
    const Vec3 thrown = th::ThrowVector(game, measured);
    CHECK(flat(thrown) == doctest::Approx(flat(game)).epsilon(1e-4));  // 120 forward, not 3.4
    CHECK(thrown[1] == game[1]);                                       // 170 up, not 9
    CHECK(th::FlatAngleDeg(thrown, measured) < 0.1f);
    CHECK(th::FlatAngleDeg(game, measured) < 0.2f);  // (carry-fable c1cc27651: the real Player faces its player's way)
    // The carrier turned while it threw: the heading is the carrier game's, the sizes still the game's.
    const Vec3 turned = th::ThrowVector(game, Vec3{0.0f, 9.0f, 3.4f});
    CHECK(turned[0] == doctest::Approx(0.0f).epsilon(1e-4));
    CHECK(turned[2] == doctest::Approx(flat(game)).epsilon(1e-4));
    CHECK(turned[1] == game[1]);
    // No measure, a measure with no clear flat part (a wall in front of the carrier, a let-fall), a teleport: kept.
    CHECK(th::ThrowVector(game, Vec3{}) == game);
    CHECK(th::ThrowVector(game, Vec3{0.3f, 9.0f, 0.2f}) == game);
    CHECK(th::ThrowVector(game, Vec3{300.0f, 0.0f, 0.0f}) == game);
    CHECK(th::ThrowVector(game, Vec3{std::nanf(""), 1.0f, 1.0f}) == game);
    // The set-up wrote no forward part (no body): nothing to turn, never the m/s measure in its place.
    CHECK(th::ThrowVector(Vec3{}, measured) == Vec3{});
    CHECK(th::ThrowVector(Vec3{0.0f, 170.0f, 0.0f}, measured) == Vec3{0.0f, 170.0f, 0.0f});
    const Vec3 bad{std::nanf(""), 170.0f, 0.0f};
    CHECK(std::isnan(th::ThrowVector(bad, measured)[0]));
    CHECK(th::FlatAngleDeg(Vec3{1.0f, 0.0f, 0.0f}, Vec3{0.0f, 5.0f, 2.0f}) == doctest::Approx(90.0f));
    CHECK(th::FlatAngleDeg(Vec3{}, measured) == 0.0f);
    // The director's throw block gives our Link no speed of its own and never writes the measure as the vector.
    const std::string src = SourceOf("coop_puppet.cpp");
    const auto at = src.find("throw-dist-fable: the Lifter's own throw vector");
    REQUIRE(at != std::string::npos);
    const std::string block = src.substr(at, src.find("case Throw::reset:", at) - at);
    CHECK(block.find("kSlotSetLinearVelocity") == std::string::npos);
    CHECK(block.find("th::kLifterThrowVelocity, measured") == std::string::npos);
    CHECK(block.find("th::ThrowVector(game, measured)") != std::string::npos);
}

TEST_CASE("third_hold::ThrownClear: the carrier's real Player is out from under our thrown Link until the throw ends") {
    using CoopLiftPlayer::third_hold::ThrownClear;
    // Not before the release: held, or thrown with its Lifter still holding.
    CHECK_FALSE(ThrownClear(false, true, false));
    // The frame its Lifter lets go of our thrown Link: clear, and kept every frame of the flight.
    CHECK(ThrownClear(false, true, true));
    CHECK(ThrownClear(true, true, false));
    // The throw is over (landed, blocked, freed, another carrier, disconnected): back, also on a release frame.
    CHECK_FALSE(ThrownClear(true, false, false));
    CHECK_FALSE(ThrownClear(false, false, true));
    CHECK(CoopLiftPlayer::third_hold::kThrowTraceFrames == 45);
    // A throw starts only on a frame with room for all of its calls (8 a frame: after at most 2 others).
    using CoopLiftPlayer::third_hold::ThrowFits;
    CHECK(ThrowFits(0, 8));
    CHECK(ThrowFits(2, 8));
    CHECK_FALSE(ThrowFits(3, 8));
    CHECK_FALSE(ThrowFits(8, 8));
}

TEST_CASE("third_hold::SelfThrow: the game's throw, then its own steps while still held") {
    using T = CoopLiftPlayer::third_hold::SelfThrow;
    T t;
    CHECK(t.Frame(false, true) == T::Do::nothing);  // not held: nothing to throw
    CHECK(!t.Started());
    CHECK(t.Frame(true, true) == T::Do::game_throw);
    CHECK(t.Started());
    CHECK(!t.Refused());
    // the game's throw took: no longer held, nothing more
    CHECK(t.Frame(false, true) == T::Do::nothing);
    CHECK(!t.Refused());
    t.Reset();
    // it said no: still held
    CHECK(t.Frame(true, true) == T::Do::game_throw);
    CHECK(t.Frame(true, true) == T::Do::kind);
    CHECK(t.Refused());
    CHECK(t.Frame(true, true) == T::Do::set);
    CHECK(t.Frame(true, true) == T::Do::note);
    CHECK(t.Frame(true, true) == T::Do::reset);
    CHECK(t.Frame(true, true) == T::Do::nothing);  // spent: the caller's let-go is next
    t.Reset();
    // no params: no kind to read, no steps
    CHECK(t.Frame(true, false) == T::Do::game_throw);
    CHECK(t.Frame(true, false) == T::Do::nothing);
    CHECK(t.Frame(true, true) == T::Do::nothing);
    CHECK(CoopLiftPlayer::third_hold::kThrowMode == 3);
}

// carry-fable-6 (owner 2026-12-03, rc0130-cand 897ffd877: "carry animation is still Link lying face down for the
// player that's being carried ... just have Link stand").
TEST_CASE("carry-fable-6: a carried Link stands, on its own screen and on its copies") {
    using CoopCarriedPose::Rule;
    using Do = Rule::Do;
    CHECK(CoopCarriedPose::kHeld == "Wait");
    // A copy of a carried player is told the stand for the carried pose its player sends; nothing else changes.
    CHECK(CoopCarriedPose::ShownCommand(kCarriedPose, true) == "Wait");
    CHECK(CoopCarriedPose::ShownCommand("LiftWait", true) == "LiftWait");
    CHECK(CoopCarriedPose::ShownCommand("Move", true) == "Move");
    // Not carried (a Like Like has them): the game's own 'Eaten', as before.
    CHECK(CoopCarriedPose::ShownCommand(kCarriedPose, false) == kCarriedPose);
    // The name older builds send for a carried player (design-carry-free-actions P3: this build sends none).
    CHECK(kCarriedPose == "Eaten");
    CHECK(CoopCarriedPose::CarryPose("Eaten"));
    CHECK_FALSE(CoopCarriedPose::CarryPose("Wait"));
    // Our own Link: held in the stand; the game's own 'Wait' goes through, its 'Fall' and 'Eaten' do not.
    constexpr std::uint64_t link = 0x1000;
    const std::optional<std::string> fall = std::string("Fall");
    const std::optional<std::string> wait = std::string("Wait");
    Rule r;
    CHECK(r.Frame(true, link, false, fall, CoopCarriedPose::kHeld) == Do::play);
    CHECK(r.Skips(0, "Fall"));
    CHECK(r.Skips(0, "Eaten"));
    CHECK_FALSE(r.Skips(0, "Wait"));
    for (int i = 0; i < 100; ++i) CHECK(r.Frame(true, link, false, wait, CoopCarriedPose::kHeld) == Do::nothing);
    CHECK(r.Replays() == 0);
    // Already standing at the take: nothing is played at all.
    Rule s;
    CHECK(s.Frame(true, link, false, wait, CoopCarriedPose::kHeld) == Do::nothing);
    CHECK(s.Held() == link);
    CHECK(s.Frame(false, link, false, wait, CoopCarriedPose::kHeld) == Do::release);
}

// carry-walk-fable (owner rc0130 3d547c248: "Carrying doesnt work if you drop someone and try to pick them up again
// immediately"). B 17789 -> 17877 -> 18064: lift 4 thrown and never seen landed, lift 5 answered yes inside it.
TEST_CASE("carry-walk-fable: a yes while the lift before it is still thrown starts a new held lift") {
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    Victim v;
    Local l = Here();
    l.lifter_holds = true;
    std::uint64_t now = 1'000'000;
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 4}, l, close_by, now).refusal == proto::LiftRefusal::none);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {10.5f, 1.0f, 10.0f}, 4, {}, {}}, now);
    CHECK(v.Frame(l, now += kFrame).input_off);
    proto::LiftPlace thrown{1, 2, proto::LiftPhase::flying, {10.5f, 1.0f, 10.0f}, 4, {}, {}};
    thrown.velocity = Vec3{3.0f, 8.0f, 0.0f};
    v.Place(thrown, now);
    REQUIRE(v.Thrown());
    l.lifter_holds = false;
    CHECK(v.Frame(l, now += kFrame).flying);
    // The same carrier picks our Link up again at once (lift 5).
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 5}, l, close_by, now += kFrame).refusal == proto::LiftRefusal::none);
    CHECK(v.Carried());
    CHECK_FALSE(v.Thrown());
    CHECK_FALSE(v.ThrowVelocity());
    CHECK(v.Lift() == 5);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {10.5f, 1.0f, 10.0f}, 5, {}, {}}, now);
    auto s = v.Frame(l, now += kFrame);
    CHECK(s.input_off);
    CHECK_FALSE(s.flying);
    CHECK_FALSE(s.released);
    // A late place of lift 4 changes nothing; lift 5 is held for as long as its places come and the Lifter holds.
    v.Place(thrown, now);
    CHECK(v.Carried());
    l.lifter_holds = true;
    for (int i = 0; i < 400; ++i) {  // past kThrownMaxUs since lift 4's throw
        v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {10.5f, 1.0f, 10.0f}, 5, {}, {}}, now);
        s = v.Frame(l, now += kFrame);
        REQUIRE(s.input_off);
        REQUIRE_FALSE(s.flying);
    }
    CHECK(v.By() == 1);
}

TEST_CASE("carry-walk-fable: a thrown Link is out of the hands: another player may pick it up, a held one is busy") {
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    Victim v;
    Local l = Here();
    l.lifter_holds = true;
    std::uint64_t now = 1'000'000;
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 1}, l, close_by, now).refusal == proto::LiftRefusal::none);
    CHECK(v.Ask(proto::LiftAsk{3, 2, 1}, l, close_by, now).refusal == proto::LiftRefusal::busy);
    proto::LiftPlace thrown{1, 2, proto::LiftPhase::flying, {10.5f, 1.0f, 10.0f}, 1, {}, {}};
    thrown.velocity = Vec3{3.0f, 8.0f, 0.0f};
    v.Place(thrown, now);
    l.lifter_holds = false;
    CHECK(v.Frame(l, now += kFrame).flying);
    CHECK(v.Ask(proto::LiftAsk{3, 2, 7}, l, close_by, now).refusal == proto::LiftRefusal::none);
    CHECK(v.By() == 3);
    CHECK(v.Carried());
}

TEST_CASE("carry-walk-fable: thrown, out of the hands and never in Fall: its own after kThrownNoFallUs, not 4 s") {
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    const auto thrown_victim = [&](Victim& v, Local& l, std::uint64_t& now) {
        l.lifter_holds = true;
        REQUIRE(v.Ask(proto::LiftAsk{1, 2, 1}, l, close_by, now).refusal == proto::LiftRefusal::none);
        CHECK(v.Frame(l, now += kFrame).input_off);
        proto::LiftPlace thrown{1, 2, proto::LiftPhase::flying, {10.5f, 1.0f, 10.0f}, 1, {}, {}};
        thrown.velocity = Vec3{3.0f, 8.0f, 0.0f};
        v.Place(thrown, now);
    };
    SUBCASE("never Fall (B lift 4: 'Land' at once)") {
        Victim v;
        Local l = Here();
        std::uint64_t now = 1'000'000;
        thrown_victim(v, l, now);
        l.main_verb = 1;
        // Still in the hands (the throw's own steps): flying, however long.
        for (int i = 0; i < 60; ++i) REQUIRE(v.Frame(l, now += kFrame).flying);
        l.lifter_holds = false;
        const std::uint64_t out = now + kFrame;
        Victim::Step s;
        while (v.By() != 0 && now < out + 2 * kThrownNoFallUs) s = v.Frame(l, now += kFrame);
        CHECK(s.released);
        CHECK(v.By() == 0);
        CHECK(now - out >= kThrownNoFallUs);
        CHECK(now - out < kThrownNoFallUs + 2 * kFrame);
    }
    SUBCASE("in Fall: only its own landing ends it") {
        Victim v;
        Local l = Here();
        std::uint64_t now = 1'000'000;
        thrown_victim(v, l, now);
        l.lifter_holds = false;
        l.main_verb = verb::kFall;
        for (int i = 0; i < 120; ++i) REQUIRE(v.Frame(l, now += kFrame).flying);  // 2 s in the air
        l.main_verb = 1;
        v.SetThrownState(ThrownState::over);  // row 460: the game's thrown state over
        CHECK(v.Frame(l, now += kFrame).released);
    }
    SUBCASE("the hold not known, or the verb not read: the guard as before") {
        Victim v;
        Local l = Here();
        std::uint64_t now = 1'000'000;
        thrown_victim(v, l, now);
        l.lifter_holds = std::nullopt;
        l.main_verb = 1;
        for (int i = 0; i < 120; ++i) REQUIRE(v.Frame(l, now += kFrame).flying);
    }
}

TEST_CASE("carry-walk-fable: put down and picked up again before the landed place: old lift landed, new one asked") {
    std::uint64_t now = 0;
    Lifter l = Carrying(now);
    REQUIRE(l.Now() == Lifter::State::holding);
    const std::uint16_t first = l.Lift();
    // Put down: the game's Lifter lets go, no throw verb: flying places (still held on the carried game).
    l.SetOurLift(OurLift::releasing);
    l.SetOurThrow(false);
    auto out = l.Frame(kLink, {LetGoCopy(Vec3{0.6f, 0.4f, 0.0f})}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::flying);
    CHECK(l.Now() == Lifter::State::flying);
    l.SetOurLift(OurLift::none);
    out = l.Frame(kLink, {LetGoCopy(Vec3{0.6f, 0.2f, 0.0f})}, now += kFrame);
    CHECK(l.Now() == Lifter::State::flying);
    CHECK_FALSE(out.ask);
    // Picked up again at once: PreLift and the Lifter holds this copy.
    l.SetOurLift(OurLift::picking);
    CopyView again = LetGoCopy(Vec3{0.6f, 0.1f, 0.0f});
    again.held = true;
    out = l.Frame(kLink, {again}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::landed);
    CHECK(out.place->lift == first);
    REQUIRE(out.ask);
    CHECK(out.ask->lifted == 2);
    CHECK(out.ask->lift != first);
    CHECK(l.Now() == Lifter::State::asking);
    CHECK(l.Held() == 2);
    CHECK_FALSE(l.Blocked(2));
    REQUIRE(l.Answer(proto::LiftAnswer{2, proto::kPlayerSelf, proto::LiftRefusal::none, out.ask->lift}, now));
    CHECK(l.Now() == Lifter::State::holding);
    out = l.Frame(kLink, {again}, now += kFrame);
    REQUIRE(out.place);
    CHECK(out.place->phase == proto::LiftPhase::held);
    CHECK(out.place->lift == l.Lift());
}

TEST_CASE("thrown_fly: our thrown Link's mover gets the flat part of the game's throw velocity while the thrown state lasts") {
    namespace tf = CoopLiftPlayer::thrown_fly;
    // The owner's throw (988a log B 4282): v17c (5.90 8.95 -2.26) m/s -> 6.32 m/s flat along its heading, per frame.
    const auto move = tf::MoveFor({5.90f, 8.95f, -2.26f});
    REQUIRE(move);
    CHECK(move->dir[0] == doctest::Approx(0.9338f).epsilon(0.001));
    CHECK(move->dir[1] == 0.0f);
    CHECK(move->dir[2] == doctest::Approx(-0.3577f).epsilon(0.001));
    CHECK(move->speed * tf::kFramesPerS == doctest::Approx(6.318f).epsilon(0.001));
    // A drop (no flat part) and a broken read give no move; a huge one is the mover's own cap.
    CHECK_FALSE(tf::MoveFor({0.0f, 8.95f, 0.1f}));
    CHECK_FALSE(tf::MoveFor({std::nanf(""), 1.0f, 1.0f}));
    CHECK(tf::MoveFor({600.0f, 0.0f, 0.0f})->speed == doctest::Approx(tf::kMaxPerFrame));

    tf::Phase phase = tf::Phase::idle;
    std::uint32_t waited = 0;
    // No throw: nothing.
    CHECK(tf::Step(phase, waited, false, false, false) == tf::Do::nothing);
    // Thrown, the game's thrown state not there yet: waits; then every frame of the state is a mover call.
    CHECK(tf::Step(phase, waited, true, false, false) == tf::Do::nothing);
    CHECK(tf::Step(phase, waited, true, true, true) == tf::Do::fly);
    for (int i = 0; i < 34; ++i) CHECK(tf::Step(phase, waited, true, true, true) == tf::Do::fly);
    // The game's own landing ends its thrown state: one stop, then nothing more this throw (no slide on the ground).
    CHECK(tf::Step(phase, waited, true, false, true) == tf::Do::stop);
    CHECK(tf::Step(phase, waited, true, true, true) == tf::Do::nothing);
    CHECK(tf::Step(phase, waited, false, false, false) == tf::Do::nothing);
    // The throw ended mid-air (blocked, freed, the carrier gone): one stop.
    CHECK(tf::Step(phase, waited, true, true, true) == tf::Do::fly);
    CHECK(tf::Step(phase, waited, false, true, true) == tf::Do::stop);
    CHECK(phase == tf::Phase::idle);
    // The thrown state never comes: given up once, left to the game.
    for (std::uint32_t i = 0; i + 1 < tf::kWaitFrames; ++i) CHECK(tf::Step(phase, waited, true, false, false) == tf::Do::nothing);
    CHECK(tf::Step(phase, waited, true, false, false) == tf::Do::gave_up);
    CHECK(tf::Step(phase, waited, true, true, true) == tf::Do::nothing);

    // The wrap: only the game's own writes for our flying Link's work are skipped, only while the flight is fresh.
    tf::Mover m;
    CHECK_FALSE(m.Skip(0x1000, 0x2000, 50));
    m.Renew(0x1000, 0x2000, 100);
    CHECK(m.Skip(0x1000, 0x7fff0000, 100));            // the game's (Fall's stack direction)
    CHECK_FALSE(m.Skip(0x1000, 0x2000, 100));          // ours
    CHECK_FALSE(m.Skip(0x3000, 0x7fff0000, 100));      // another character's mover
    CHECK(m.Skip(0x1000, 0x7fff0000, 100 + tf::Mover::kFreshUs));
    CHECK_FALSE(m.Skip(0x1000, 0x7fff0000, 101 + tf::Mover::kFreshUs));  // not renewed: a load, a pause
    m.Clear();
    CHECK_FALSE(m.Skip(0x1000, 0x7fff0000, 100));
}

TEST_CASE("row 461: our Link in another player's hands does not take its own PreAbyss (the void-out), nothing else") {
    using CoopLiftPlayer::HeldSkipsVerb;
    namespace verb = CoopLiftPlayer::verb;
    CHECK(verb::kPreAbyss == 156);  // coop_dbno_body.h:199 verb::kPreAbyss
    CHECK(HeldSkipsVerb(true, 156));
    for (const std::int32_t v : {33, 32, 84, 159, 141, 114, 46}) {
        CHECK_FALSE(HeldSkipsVerb(true, v));  // Fall, Land, Swim, PreEvent, PreDie, JumpAttack, Throw run as before
    }
    CHECK_FALSE(HeldSkipsVerb(false, 156));  // thrown, set down, dropped, solo: the game's PreAbyss runs
    // The wrap asks it for our own Link, before the crawl's skip, never for our own call.
    const std::string src = SourceOf("../../hookshot/src/coop_hookshot.cpp");
    const auto a = src.find("HeldSkipsVerb(CoopPuppet::OurLinkHeldInHands(), held_ask->verb)");
    REQUIRE(a != std::string::npos);
    const auto c = src.find("if (crawl.Skip(x[0], r, t_own_call)) {");
    REQUIRE(c != std::string::npos);
    CHECK(a < c);
    CHECK(src.rfind("if (!t_own_call && crawl.IsOurs(x[0])) {", a) > src.rfind("HOS_COOP_WRAP_ACTION_VERB", a));
    const std::string puppet = SourceOf("coop_puppet.cpp");
    CHECK(puppet.find("== OurCarry::held &&\n           g_our_lifter_holds.load(") != std::string::npos);
    // Row 548: a listed native copy's own PreAbyss is answered as taken on the same wrap, before the crawl, never for
    // our own call; the wrap reads a copy's request even with boss actions off; the guard's BSA offset is the BSA's.
    const auto k = src.find("copy_ask && CoopNativeGuard::CopySkipsVerb(copy_ask->verb)");
    REQUIRE(k != std::string::npos);
    CHECK(k < c);
    CHECK(src.rfind("HOS_COOP_WRAP_ACTION_VERB", k) == src.rfind("HOS_COOP_WRAP_ACTION_VERB", a));
    CHECK(src.find("!CoopFormCopiesGame::IsCopy(x[0]) && CoopNativeGuard::CopyOfBsa(x[0]) == 0)) {") < k);
    CHECK(puppet.find("CoopNativeGuard::SetBsa(slot.number, bsa, local_bsa)") != std::string::npos);
    // fix-morpha-stuck-0153: a copy left in a swim is asked to wait before the skip answers its ask as taken.
    const auto wait = src.find("CoopLiftPlayer::RequestToWait(wait);", k);
    REQUIRE(wait != std::string::npos);
    CHECK(src.find("CoopNativeGuard::CopyLeavesSwim(copy, copy_ask->verb, copy_ask->slot,", k) < wait);
    CHECK(wait < src.find("CoopNativeGuard::NoteCopyVerbSkipped(copy, copy_ask->verb);", k));
    CHECK(puppet.find("CoopNativeGuard::SetDry(slot.number,") != std::string::npos);
    // fix-epona-seat-ride-command-0144: a seated copy's own Fall / SlippingDown / Slide, in the same CopyOfBsa block,
    // after the judged verbs, read only while seated.
    const auto s = src.find("seat_ask && CoopNativeGuard::CopySeatedSkipsVerb(copy, seat_ask->verb)");
    REQUIRE(s != std::string::npos);
    CHECK(s > k);
    CHECK(s < c);
    CHECK(src.rfind("if (const std::uint8_t copy = CoopNativeGuard::CopyOfBsa(x[0])) {", s) ==
          src.rfind("if (const std::uint8_t copy = CoopNativeGuard::CopyOfBsa(x[0])) {", k));
    CHECK(src.find("CoopNativeGuard::Seated(copy) ? CoopBossNative::ActionFromRequest(r)", k) < s);
}

TEST_CASE("ride-command: the seated bit is cleared at the ride's give-up and the slot's reset (source)") {
    const std::string src = SourceOf("coop_puppet.cpp");
    const auto mounted = src.find("CoopNativeGuard::SetSeated(slot.number, true);");
    REQUIRE(mounted != std::string::npos);
    CHECK(mounted - src.rfind("if (slot.horse_ride.Mounted()) {", mounted) < 600);
    const auto horse = src.find("std::optional<Call> Director::HorseRideCall(");
    REQUIRE(horse != std::string::npos);
    const auto gave = src.find("case CoopLiftPlayer::SeatRide::Do::ride_gave_up:", horse);
    REQUIRE(gave != std::string::npos);
    CHECK(src.find("CoopNativeGuard::SetSeated(slot.number, false);", gave) < src.find("off_gave_up:", gave));
    const auto unbind = src.find("case CoopLiftPlayer::SeatRide::Do::unbind: {", horse);
    REQUIRE(unbind != std::string::npos);
    CHECK(src.find("CoopNativeGuard::SetSeated(slot.number, false);", unbind) < gave);
    // The waiting copy's gravity 1 on the ground beside its horse copy, only while it waits (never with the seat off).
    CHECK(src.find("const bool horse_ground = slot.native_parked && !slot.horse_ride.Bound() && HorseSeatWaits(slot);\n"
                   "    const float want = NativeGravityScale(slot.native_parked, slot.native_air, horse_ground);") !=
          std::string::npos);
    const auto reset = src.find("if (slot.horse_mounted) CoopNativeGuard::SetSeated(slot.number, false);");
    REQUIRE(reset != std::string::npos);
    CHECK(src.find("slot.horse_ride.Reset();", reset) - reset < 120);
}


TEST_CASE("carry-free P1: a held Link's own move/air asks become Wait (or taken), items/attacks/shield pass") {
    using CoopLiftPlayer::HeldAsk;
    using CoopLiftPlayer::HeldVerb;
    namespace verb = CoopLiftPlayer::verb;
    // design section 3.1, every denied verb (Land/WaterDive/Swim decided -> Wait; LockOnMove below).
    const std::vector<std::int32_t> denied{1,  4,  8,  10, 13, 18, 24,  28,  25,  29,  68,  70,  71, 32,
                                           33, 34, 35, 36, 82, 84, 99, 105, 114, 118, 175, 234, 253};
    for (const std::int32_t v : denied) {
        CAPTURE(v);
        CHECK(HeldVerb(v, 33) == HeldAsk::to_wait);  // held in the air: Fall -> the game's Wait
        CHECK(HeldVerb(v, 40) == HeldAsk::taken);    // in Wait already: the ask is taken, Wait stays
        CHECK(HeldVerb(v, 121) == HeldAsk::to_wait); // an item ended and asks to move: Wait
    }
    CHECK(denied.size() + 1 == CoopLiftPlayer::kHeldMoveVerbs.size());  // + LockOnMove 66
    // LockOnMove: the lock-on (65) stays, never walks.
    CHECK(HeldVerb(verb::kLockOnMove, verb::kLockOnWait) == HeldAsk::taken);
    CHECK(HeldVerb(verb::kLockOnMove, verb::kWait) == HeldAsk::taken);
    CHECK(HeldVerb(verb::kLockOnMove, 33) == HeldAsk::to_wait);
    // Pass: HookshotShoot, Crouch, Wait, PreLift, Throw, Put, LockOnWait, BasicAttack, ChargeAttack, RangedAttack,
    // PlayMusic, UseItem, and the rest of the design's pass list, whatever the main verb is.
    for (const std::int32_t v : {5, 12, 40, 42, 46, 49, 52, 61, 65, 112, 119, 121, 220, 235, 237, 238, 243, 244, 245,
                                 246, 247, 258, 156}) {
        CAPTURE(v);
        CHECK(HeldVerb(v, 33) == HeldAsk::pass);
        CHECK(HeldVerb(v, 40) == HeldAsk::pass);
    }
    CHECK(verb::kWait == 40);
    CHECK(verb::kRangedAttack == 121);
    CHECK(verb::kHookshotShoot == 5);
}

TEST_CASE("carry-free P1: RequestToWait writes Wait 40, no plug, no start-over, no place, keeps the rest") {
    std::array<std::uint8_t, 0x60> r{};
    for (std::size_t i = 0; i < r.size(); ++i) r[i] = static_cast<std::uint8_t>(i + 1);
    const std::int32_t walk = 1;
    std::memcpy(r.data() + 0x4c, &walk, sizeof walk);
    const std::uint16_t flags = 0x0103;  // start-over + other bits
    std::memcpy(r.data() + 0x50, &flags, sizeof flags);
    r[0x40] = 1;
    const auto before = r;
    CoopLiftPlayer::RequestToWait(r);
    std::int32_t v = 0;
    std::memcpy(&v, r.data() + 0x4c, sizeof v);
    CHECK(v == 40);
    std::uint16_t f = 0;
    std::memcpy(&f, r.data() + 0x50, sizeof f);
    CHECK(f == 0x0003);
    CHECK(r[0x40] == 0);
    float place = 0.0f;
    std::memcpy(&place, r.data(), sizeof place);
    CHECK(std::isnan(place));
    for (std::size_t i = 4; i < r.size(); ++i) {  // slot 0x48, kinds, plug pointer, asking node 0x58: as the game made them
        if (i == 0x40 || (i >= 0x4c && i < 0x50) || (i >= 0x50 && i < 0x52)) continue;
        CAPTURE(i);
        CHECK(r[i] == before[i]);
    }
}

TEST_CASE("carry-free P1: the pad site lets buttons and camera stick through held free, the move stick never") {
    using CoopLiftPlayer::HeldPad;
    using CoopLiftPlayer::PadWhileOff;
    // held free: buttons + camera stick reach our Link; the move stick does not
    CHECK(PadWhileOff(false, false, true, false) == HeldPad{false, true, false});
    // the aim fallback (AIMSTICK=1, aiming): the move stick passes too
    CHECK(PadWhileOff(false, false, true, true) == HeldPad{false, false, false});
    // a game menu over a running world: everything zeroed, held or not
    CHECK(PadWhileOff(true, false, true, false) == HeldPad{true, true, true});
    CHECK(PadWhileOff(true, true, false, false) == HeldPad{true, true, true});
    // thrown (throw-fable-2): buttons only; input off without held free: nothing
    CHECK(PadWhileOff(false, true, false, false) == HeldPad{false, true, true});
    CHECK(PadWhileOff(false, false, false, false) == HeldPad{true, true, true});
}

TEST_CASE("fix-quickswitch-camera-0144: the R item choice zeroes only the camera stick at our Link's pad site") {
    using CoopLiftPlayer::HeldPad;
    using CoopLiftPlayer::PadSiteOff;
    constexpr HeldPad none{false, false, false};
    constexpr HeldPad all{true, true, true};
    // input on, no item choice: nothing zeroed (as before the fix)
    CHECK(PadSiteOff(false, all, false) == none);
    // input on, the item choice in front (solo, co-op idle, a session: the world runs under it): the camera stick only;
    // the buttons and the move stick stay the player's
    CHECK(PadSiteOff(false, all, true) == HeldPad{false, false, true});
    // input off (a menu over a running world, held, thrown): PadWhileOff's answer, the camera stick added under the
    // item choice
    CHECK(PadSiteOff(true, all, false) == all);
    CHECK(PadSiteOff(true, HeldPad{false, true, false}, false) == HeldPad{false, true, false});
    CHECK(PadSiteOff(true, HeldPad{false, true, false}, true) == HeldPad{false, true, true});
    CHECK(PadSiteOff(true, HeldPad{false, false, false}, true) == HeldPad{false, false, true});
}

TEST_CASE("carry-free P1: struggle by the move stick only while held free, none while the aim fallback aims (B1)") {
    using CoopLiftPlayer::StruggleMask;
    constexpr std::uint64_t a = 1ull << 0, b = 1ull << 1, x = 1ull << 2, y = 1ull << 3;
    constexpr std::uint64_t sticks = (1ull << 16) | (1ull << 17) | (1ull << 18) | (1ull << 19);
    CHECK(StruggleMask(false, false) == (a | b | x | y | sticks));  // not held free: as before (row 312)
    CHECK(StruggleMask(true, false) == sticks);                    // held free: no A/B/X/Y
    CHECK((StruggleMask(true, false) & (a | b | x | y)) == 0);
    CHECK(StruggleMask(true, true) == 0);  // aiming with the move stick never fills the meter
    // Victim::Struggle counts new pushes of those bits only.
    CHECK(CoopLiftPlayer::AimStickPass(true, true, 121));
    CHECK(CoopLiftPlayer::AimStickPass(true, true, 5));
    CHECK_FALSE(CoopLiftPlayer::AimStickPass(true, true, 40));
    CHECK_FALSE(CoopLiftPlayer::AimStickPass(false, true, 121));  // AIMSTICK off (default): no pass
    CHECK_FALSE(CoopLiftPlayer::AimStickPass(true, false, 121));
}

TEST_CASE("carry-free P1/P3: HeldFree only in the hands: not thrown, not down, no menu (no kill switch since P3)") {
    using CoopLiftPlayer::HeldFreeRule;
    //                 off   flight carried flying down  menu
    CHECK(HeldFreeRule(true, false, true, false, false, false));
    CHECK_FALSE(HeldFreeRule(false, false, true, false, false, false));  // input not off by the lift
    CHECK_FALSE(HeldFreeRule(true, true, true, false, false, false));    // OurFlightButtons: thrown
    CHECK_FALSE(HeldFreeRule(true, false, false, false, false, false));  // not carried (solo: always)
    CHECK_FALSE(HeldFreeRule(true, false, true, true, false, false));    // flying
    CHECK_FALSE(HeldFreeRule(true, false, true, false, true, false));    // down
    CHECK_FALSE(HeldFreeRule(true, false, true, false, false, true));    // a menu over a running world
}

TEST_CASE("carry-free P1: the wrap's branch order, the pad site, the struggle mask, the pose off, wrap 18") {
    const std::string src = SourceOf("../../hookshot/src/coop_hookshot.cpp");
    const auto stun = src.find("if (CoopPvpStunGame::Skip(x[0], r, t_own_call, crawl.IsOurs(x[0]))) {");
    const auto held = src.find("if (!t_own_call && crawl.IsOurs(x[0]) && HeldFreeHere()) {");
    REQUIRE(stun != std::string::npos);
    REQUIRE(held != std::string::npos);
    const auto actions = src.find("if (!t.ActionsOn()) {", held);
    REQUIRE(actions != std::string::npos);
    CHECK(stun < held);  // after the PvP stun's skip (and so after held PreAbyss and the crawl)
    CHECK(src.find("if (!t.ActionsOn()) {", stun) == actions);  // before the boss table
    CHECK(src.find("CoopLiftPlayer::HeldVerb(ask->verb, main_now)", held) < actions);
    CHECK(src.find("CoopLiftPlayer::RequestToWait(r);", held) < actions);
    CHECK(src.find("CoopLiftPlayer::PadWhileOff(") != std::string::npos);
    // (design-n64-aim-stick-0152: "Aim with the left stick" aiming is no struggle either)
    CHECK(src.find("CoopLiftPlayerGame::NotePad(b & CoopLiftPlayer::StruggleMask(held_free, aiming));") !=
          std::string::npos);
    const auto aiming = src.find("const bool aiming = HeldAimPass(held_free) ||");
    REQUIRE(aiming != std::string::npos);
    CHECK(src.find("CoopAimStick::OurSwapActive().load(std::memory_order_relaxed);", aiming) <
          src.find("StruggleMask(held_free, aiming)", aiming));
    // The swap runs first at the sticks' site: before what is zeroed there and before the Frame is kept.
    const auto swap = src.find("if (id == CoopPlayerInput::kPadSticks) AimStickSite(x[19], v);");
    REQUIRE(swap != std::string::npos);
    CHECK(swap < src.find("CoopLiftPlayer::PadSiteOff("));
    // Solo works: our Link is the game's own player there, never the session's object walk's (unset with no session).
    const auto site = src.find("void AimStickSite(");
    REQUIRE(site != std::string::npos);
    const std::string body = src.substr(site, src.find("\n}\n", site) - site);
    CHECK(body.find("CoopPose::FindPlayer(") != std::string::npos);
    CHECK(body.find("= CoopObjects::OurLinkActor()") == std::string::npos);
    const auto pad_site = src.find("const int done = CoopNativePlayerGame::PadSite(id, x, v, guest, controller);");
    REQUIRE(pad_site != std::string::npos);
    CHECK(swap < pad_site);
    // Seats 2 to 4: only after PadSite, which writes that seat's own controller into the registers.
    const auto extra = src.find("if (id == CoopPlayerInput::kPadSticks) AimStickExtraSite(x[19], v);");
    REQUIRE(extra != std::string::npos);
    CHECK(pad_site < extra);
    CHECK(src.find("CoopLiftPlayerGame::OurInputOff() && !held_free) ||") != std::string::npos);
    const std::string objects = SourceOf("coop_objects.cpp");
    // P3: the carried pose's caller (order 76) is gone: nothing holds our held Link's slot 0 any more.
    CHECK(objects.find("CoopCallerOrders::kCarriedPose") == std::string::npos);
    const std::string glue = SourceOf("coop_lift_player_game.cpp");
    CHECK(glue.find("\"coop: lift: held free: verb {} passed") != std::string::npos);
    CHECK(glue.find("\"coop: lift: held free: {} asks to Wait, {} taken, wrap18 {} in this hold\"") != std::string::npos);
    CHECK(glue.find("\"coop: lift: held free: freed by event (verb {})\"") != std::string::npos);
}

TEST_CASE("interactions-smooth P2: an early landed waits until our copy shows the let-go (mark), then the place") {
    // Victim lifted by P1; the landed arrives L = 40 ms after the let-go, the copy is drawn D = 100 ms behind.
    Victim v;
    std::uint64_t now = 1'000'000;
    REQUIRE(v.Ask(proto::LiftAsk{1, 2, 0}, Here(), Vec3{10.5f, 0.0f, 10.0f}, now).refusal == proto::LiftRefusal::none);
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 0, {}, {}}, now);
    const std::uint64_t t_let = 50'000'000;   // server time of the let-go sample (mark)
    std::uint64_t server = t_let + 40'000;    // arrival, server time
    ShownLetGo s;
    s.Hold(proto::LiftPlace{1, 2, proto::LiftPhase::landed, {1, 0, 7}, 0, {}, {}}, t_let, now, 100'000);
    CHECK(s.Pending());
    // Shown = server - D is before the mark for D - L = 60 ms: nothing due, our Link stays held.
    for (int i = 0; i < 3; ++i) {
        CHECK_FALSE(s.Take(server - 100'000, now).has_value());
        CHECK(v.Frame(Here(), now).input_off);
        CHECK(v.Carried());
        now += kFrame;
        server += kFrame;
    }
    server += 20'000;  // shown passes the mark
    const auto d = s.Take(server - 100'000, now);
    REQUIRE(d);
    CHECK(d->by_mark);
    CHECK(d->place.phase == proto::LiftPhase::landed);
    CHECK_FALSE(s.Pending());
    v.Place(d->place, now);
    CHECK_FALSE(v.Frame(Here(), now += kFrame).input_off);
    CHECK(v.By() == 0);
}

TEST_CASE("interactions-smooth P2: early landed + show delay D, no samples: OurCarry stays held D ms, then none (cap)") {
    ShownLetGo s;
    const std::uint64_t at = 2'000'000;
    s.Hold(proto::LiftPlace{1, 2, proto::LiftPhase::landed, {1, 0, 7}, 0, {}, {}}, std::nullopt, at, 250'000);
    CHECK_FALSE(s.Take(std::nullopt, at).has_value());
    CHECK_FALSE(s.Take(99'999'999, at + 249'999).has_value());  // no mark: a shown time alone never releases it
    const auto d = s.Take(std::nullopt, at + 250'000);
    REQUIRE(d);
    CHECK_FALSE(d->by_mark);
    CHECK(d->held_us == 250'000);
    // D grown past the presence cap (stalled samples): clamped, so the cap stays under kPlaceWaitUs.
    s.Hold(proto::LiftPlace{1, 2, proto::LiftPhase::landed, {}, 0, {}, {}}, std::nullopt, at, 5'000'000);
    CHECK_FALSE(s.Take(std::nullopt, at + ShownLetGo::kMaxShowUs - 1).has_value());
    CHECK(s.Take(std::nullopt, at + ShownLetGo::kMaxShowUs).has_value());
    CHECK(ShownLetGo::kMaxShowUs < kPlaceWaitUs);
}

TEST_CASE("interactions-smooth P2: a late landed (its let-go already shown) is due at once") {
    ShownLetGo s;
    s.Hold(proto::LiftPlace{1, 2, proto::LiftPhase::landed, {}, 0, {}, {}}, 10'000'000, 3'000'000, 100'000);
    const auto d = s.Take(10'000'000 + 33'000, 3'000'000);  // the copy shows a frame after the mark
    REQUIRE(d);
    CHECK(d->by_mark);
    CHECK(d->held_us == 0);
}

TEST_CASE("interactions-smooth P2: Clear (freed/struggled during the wait) leaves nothing, a newer landed replaces") {
    ShownLetGo s;
    s.Hold(proto::LiftPlace{1, 2, proto::LiftPhase::landed, {}, 5, {}, {}}, 1'000, 0, 100'000);
    s.Clear();
    CHECK_FALSE(s.Pending());
    CHECK_FALSE(s.Take(1'000'000, 1'000'000).has_value());
    s.Hold(proto::LiftPlace{1, 2, proto::LiftPhase::landed, {}, 5, {}, {}}, 1'000, 0, 100'000);
    s.Hold(proto::LiftPlace{1, 2, proto::LiftPhase::landed, {}, 6, {}, {}}, 9'000, 10'000, 100'000);
    CHECK_FALSE(s.Take(5'000, 10'000).has_value());  // the older mark is gone with its place
    const auto d = s.Take(9'000, 10'000);
    REQUIRE(d);
    CHECK(d->place.lift == 6);
    CHECK_FALSE(s.Take(9'000, 10'000).has_value());  // handed out once
}

TEST_CASE("interactions-smooth P2: a watched landed is held until shown: the carry stays listed, then erased") {
    Watcher w;
    std::uint64_t now = 1'000'000;
    w.Place(proto::LiftPlace{1, 2, proto::LiftPhase::held, {1, 2, 3}, 7, {}, {}}, 3, now);
    REQUIRE(w.HolderOf(2) == 1);
    ShownLetGo s;
    const std::uint64_t mark = 40'000'000;
    s.Hold(proto::LiftPlace{1, 2, proto::LiftPhase::landed, {1, 0, 7}, 7, {}, {}}, mark, now, 100'000);
    for (int i = 0; i < 4; ++i) {
        CHECK_FALSE(s.Take(mark - 60'000 + i * 10'000, now).has_value());
        w.Frame(now);
        CHECK(w.HolderOf(2) == 1);
        REQUIRE(w.Carries().size() == 1);
        CHECK(w.Carries()[0].phase == proto::LiftPhase::held);
        now += kFrame;
    }
    const auto d = s.Take(mark, now);
    REQUIRE(d);
    w.Place(d->place, 3, now);
    CHECK(w.Carries().empty());
}

TEST_CASE("design-carry-free-actions P2/P3: a carried Link sends what it plays, never the carried mark") {
    // P3: the sample override is gone (P2 still sent "Eaten" while thrown or not held free): the read step only logs.
    const std::string glue = SourceOf("coop_lift_player_game.cpp");
    const auto from = glue.find("void CarriedPose(const std::optional<coop::host::PlayerReading>& reading) {");
    REQUIRE(from != std::string::npos);
    const std::string body = glue.substr(from, glue.find("\n}\n", from) - from);
    CHECK(body.find("reading->animation =") == std::string::npos);
    CHECK(body.find("CarriedAnimation") == std::string::npos);
    CHECK(body.find("our own Link plays '{}' and sends it (its copies play it)") != std::string::npos);
    // What the copies show for a sample that is no carried mark: the command itself (no stand in its place).
    CHECK(CoopCarriedPose::ShownCommand("Wait", true) == "Wait");
    CHECK(CoopCarriedPose::ShownCommand(kCarriedPose, true) == CoopCarriedPose::kHeld);  // older builds
}

// interactions-smooth P3 (design-interactions-smooth Phase 3, r2 C4): a lift the lifted game is KNOWN to refuse is
// never left to our Link's lift (no rise then drop); every unknown is today's path.
TEST_CASE("lift player: interactions-smooth P3: KnownRefusal refuses on known values only") {
    const std::uint64_t now = 10'000'000;
    KnownOfCopy unknown;  // a join: nothing known yet
    CHECK(KnownRefusal(unknown, now) == proto::LiftRefusal::none);
    KnownOfCopy child;  // (no age in it: every known age is lifted, owner 2026-12-14)
    child.status = 0;
    child.distance = 1.0f;
    CHECK(KnownRefusal(child, now) == proto::LiftRefusal::none);
    SUBCASE("a not_sharing answer counts kKnownNotSharingUs, then the next lift asks again") {
        KnownOfCopy k = child;
        k.not_sharing_us = now - 1'000'000;
        CHECK(KnownRefusal(k, now) == proto::LiftRefusal::not_sharing);
        CHECK(KnownRefusal(k, k.not_sharing_us + kKnownNotSharingUs) == proto::LiftRefusal::none);
    }
    SUBCASE("out or watching, or dead and not downed: down, downed is lifted (row 317)") {
        KnownOfCopy k = child;
        k.dbno_out = true;
        CHECK(KnownRefusal(k, now) == proto::LiftRefusal::down);
        KnownOfCopy dead = child;
        dead.status = proto::status::dead;
        CHECK(KnownRefusal(dead, now) == proto::LiftRefusal::down);
        dead.dbno_downed = true;
        CHECK(KnownRefusal(dead, now) == proto::LiftRefusal::none);
    }
    SUBCASE("paused, in a menu, a load or a cutscene by status: event, typing is not") {
        for (const std::uint8_t bit : {proto::status::paused, proto::status::loading, proto::status::in_cutscene,
                                       proto::status::in_menu}) {
            KnownOfCopy k = child;
            k.status = bit;
            CHECK(KnownRefusal(k, now) == proto::LiftRefusal::event);
        }
        KnownOfCopy typing = child;
        typing.status = proto::status::typing;
        CHECK(KnownRefusal(typing, now) == proto::LiftRefusal::none);
    }
    SUBCASE("known beyond kFarM, or in another place: too_far, distance not known: ask") {
        KnownOfCopy k = child;
        k.distance = kFarM + 0.5f;
        CHECK(KnownRefusal(k, now) == proto::LiftRefusal::too_far);
        k.distance.reset();
        CHECK(KnownRefusal(k, now) == proto::LiftRefusal::none);
        k.other_place = true;
        CHECK(KnownRefusal(k, now) == proto::LiftRefusal::too_far);
    }
}

TEST_CASE("lift player: interactions-smooth P3: a known refusal never starts a yield, a running yield is not cut") {
    const Vec3 floor{1.0f, 0.0f, 0.0f};
    const Vec3 across{0.1f, 0.15f, 0.0f};
    const std::optional<Vec3> ours = kLink;
    const auto picking = std::optional<OurLift>(OurLift::picking);
    const auto carrying = std::optional<OurLift>(OurLift::carrying);
    const auto fresh = std::optional<OurLift>(OurLift::none);
    SUBCASE("moved at the pick-up: placed again, said as KnownNo, without it the same frame is left to the game") {
        LiftYield y;
        CHECK_FALSE(y.Frame(across, floor, ours, picking, fresh, false, false, true, std::nullopt, true));
        CHECK(y.KnownNo());
        CHECK_FALSE(y.Yielding());
        LiftYield n;
        CHECK(n.Frame(across, floor, ours, picking, fresh, false, false, true, std::nullopt, false));
        CHECK_FALSE(n.KnownNo());
    }
    SUBCASE("the game's Lifter takes THIS copy on the pick-up frame (row 378): still not left") {
        LiftYield y;
        CHECK_FALSE(y.Frame(floor, floor, ours, picking, fresh, false, false, true, HeldBy::this_copy, true));
        CHECK(y.KnownNo());
        LiftYield n;
        CHECK(n.Frame(floor, floor, ours, picking, fresh, false, false, true, HeldBy::this_copy, false));
    }
    SUBCASE("known only once the yield runs (e.g. its status came late): the lift's own rules go on") {
        LiftYield y;
        CHECK(y.Frame(across, floor, ours, picking, fresh, false, false, true, std::nullopt, false));
        CHECK(y.Frame(across, floor, ours, carrying, fresh, false, false, true, std::nullopt, true));
        CHECK_FALSE(y.KnownNo());
    }
    SUBCASE("no longer known (a not_sharing aged out): the next press is left to the game") {
        LiftYield y;
        CHECK_FALSE(y.Frame(across, floor, ours, picking, fresh, false, false, true, std::nullopt, true));
        CHECK(y.Frame(across, floor, ours, picking, fresh, false, false, true, std::nullopt, false));
    }
}

TEST_CASE("lift player: interactions-smooth P3 (N3): the victim says once a lift how long after the ask it was held") {
    const proto::LiftAsk ask{1, 2};
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    const std::uint64_t t0 = 5'000'000;
    Victim v;
    Local l = Here();
    REQUIRE(v.Ask(ask, l, close_by, t0).refusal == proto::LiftRefusal::none);
    l.lifter_holds = false;  // the carrier copy is still unparking (CarrierReady)
    CHECK_FALSE(v.Frame(l, t0 + kFrame).held_after_us);
    l.lifter_holds = true;
    const auto held = v.Frame(l, t0 + 200'000);
    REQUIRE(held.held_after_us);
    CHECK(*held.held_after_us == 200'000);
    CHECK_FALSE(v.Frame(l, t0 + 200'000 + kFrame).held_after_us);  // once a lift
    SUBCASE("not known (no read): never said") {
        Victim u;
        Local m = Here();
        REQUIRE(u.Ask(ask, m, close_by, t0).refusal == proto::LiftRefusal::none);
        CHECK_FALSE(u.Frame(m, t0 + kFrame).held_after_us);
    }
}

// design-carry-free-actions P3 (bombs, hookshot, thrown mid-action, cleanup). The cleanup (no kill switch, no hold of
// our own Link's slot 0, no caller order 76) fails on the P2 code; the bomb and thrown cases guard the game's own rules.
TEST_CASE("design-carry-free-actions P3: the cleanup: no kill switch, no carried pose of our own Link, order 76 free") {
    const std::string glue = SourceOf("coop_lift_player_game.cpp");
    CHECK(glue.find("std::getenv(\"LICHII_COOP_CARRY_FREE\")") == std::string::npos);  // P1-P2's kill switch
    CHECK(glue.find("CarryFreeOn") == std::string::npos);
    CHECK(glue.find("std::getenv(\"LICHII_COOP_CARRY_FREE_AIMSTICK\")") != std::string::npos);  // N5 fallback stays
    const std::string pose = SourceOf("coop_carried_pose.h");
    CHECK(pose.find("class Body") == std::string::npos);
    CHECK(pose.find("Body& TheBody()") == std::string::npos);
    CHECK(pose.find("class Rule") != std::string::npos);      // the third game's carriers still use it
    CHECK(pose.find("class Carriers") != std::string::npos);
    const std::string orders = SourceOf("coop_caller_orders.h");
    CHECK(orders.find("kCarriedPose") == std::string::npos);
    CHECK(orders.find("// 76 stays reserved") != std::string::npos);
    const std::string hook = SourceOf("../../hookshot/src/coop_hookshot.cpp");
    CHECK(hook.find("CoopCarriedPose::TheBody()") == std::string::npos);
    CHECK(hook.find("CoopCarriedPose::TheCarriers().SkipPlay(") != std::string::npos);
    CHECK(hook.find("CoopCarriedPose::TheCarriers().SkipSlotPlay(") != std::string::npos);
}

TEST_CASE("design-carry-free-actions P3: a bomb in the hands: the game's own pull, throw and put, never a player lift") {
    // Pulled (PreLift 42, then sub Lift 43), thrown (Throw 46) or put (Put 49): every one passes at the wrap, from Wait
    // and from the bomb's own verbs; the move verbs around them are still made Wait.
    for (const std::int32_t main_now : {verb::kWait, verb::kPreLift, verb::kThrow, verb::kPut}) {
        CHECK(HeldVerb(verb::kPreLift, main_now) == HeldAsk::pass);
        CHECK(HeldVerb(verb::kThrow, main_now) == HeldAsk::pass);
        CHECK(HeldVerb(verb::kPut, main_now) == HeldAsk::pass);
        CHECK(HeldVerb(1, main_now) == (main_now == verb::kWait ? HeldAsk::taken : HeldAsk::to_wait));  // Walk: never
    }
    CHECK(LiftOfVerbs(verb::kPreLift, 0) == OurLift::picking);
    CHECK(LiftOfVerbs(verb::kWait, verb::kLift) == OurLift::carrying);
    CHECK(LiftOfVerbs(verb::kThrow, verb::kLift) == OurLift::releasing);
    // Our held Link's own lift (the bomb) never asks to lift a player: an ask needs our Link's Lifter to hold THAT
    // copy (row 312 round 7); it holds the bomb. A young copy beside us moved by the game (the carrier's own carry
    // shoves it) is skipped, frame after frame, while the bomb is picked and carried.
    const Vec3 floor{1.0f, 0.0f, 0.0f};
    const Vec3 hands{0.1f, 0.6f, 0.0f};
    std::uint64_t now = 0;
    Lifter l;
    for (const OurLift bomb : {OurLift::picking, OurLift::carrying, OurLift::releasing}) {
        l.SetOurLift(bomb);
        CopyView c = Copy(2, floor, hands);
        c.held = false;
        for (int i = 0; i < 30; ++i) CHECK_FALSE(l.Frame(kLink, {c}, now += kFrame).ask);
    }
}

TEST_CASE("design-carry-free-actions P3: thrown mid-action (aiming): the game's own fall and landing, then play on") {
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    const auto thrown_aiming = [&](Victim& v, Local& l, std::uint64_t& now) {
        l.lifter_holds = true;
        REQUIRE(v.Ask(proto::LiftAsk{1, 2, 1}, l, close_by, now).refusal == proto::LiftRefusal::none);
        l.main_verb = verb::kRangedAttack;  // aiming the slingshot in the hands
        const auto held = v.Frame(l, now += kFrame);
        CHECK(held.input_off);
        CHECK(v.Carried());  // HeldFree's "carried": in the hands
        proto::LiftPlace thrown{1, 2, proto::LiftPhase::flying, {10.5f, 1.0f, 10.0f}, 1, {}, {}};
        thrown.velocity = Vec3{3.0f, 8.0f, 0.0f};
        v.Place(thrown, now);
        CHECK_FALSE(v.Carried());  // thrown: HeldFree is false, the wrap lets the game's own Fall through
        CHECK(v.Thrown());
    };
    SUBCASE("the aim ends in the game's Fall, then its landing") {
        Victim v;
        Local l = Here();
        std::uint64_t now = 1'000'000;
        thrown_aiming(v, l, now);
        for (int i = 0; i < 10; ++i) CHECK(v.Frame(l, now += kFrame).flying);  // still aiming in the air
        l.main_verb = verb::kFall;
        for (int i = 0; i < 30; ++i) CHECK(v.Frame(l, now += kFrame).flying);
        l.main_verb = verb::kWait;
        v.SetThrownState(ThrownState::over);
        const auto s = v.Frame(l, now += kFrame);
        CHECK(s.released);
        CHECK_FALSE(s.input_off);
        CHECK(v.By() == 0);
    }
    SUBCASE("out of the hands and never in Fall (the aim held on): its own after kThrownNoFallUs") {
        Victim v;
        Local l = Here();
        std::uint64_t now = 1'000'000;
        thrown_aiming(v, l, now);
        l.lifter_holds = false;
        const std::uint64_t out = now + kFrame;
        Victim::Step s;
        while (v.By() != 0 && now < out + 2 * kThrownNoFallUs) s = v.Frame(l, now += kFrame);
        CHECK(s.released);
        CHECK_FALSE(s.input_off);
        CHECK(now - out >= kThrownNoFallUs);
    }
}


// fix-carry-npc-horizontal-0144: the held body's tilt probe (CoopLiftPlayer::held_probe).
TEST_CASE("lift player: held probe reads a body's tilt from its rows and its quaternion") {
    namespace hp = CoopLiftPlayer::held_probe;
    const std::array<float, 9> upright{1, 0, 0, 0, 1, 0, 0, 0, 1};
    // Pitched 90 degrees about x: its up axis (column 1) lies along z.
    const std::array<float, 9> lying{1, 0, 0, 0, 0, -1, 0, 1, 0};
    REQUIRE(hp::TiltOfRows(upright).has_value());
    CHECK(*hp::TiltOfRows(upright) < 0.5f);
    CHECK(*hp::TiltOfRows(lying) == doctest::Approx(90.0f).epsilon(0.01));
    CHECK(std::string(hp::TiltWord(hp::TiltOfRows(upright))) == "upright");
    CHECK(std::string(hp::TiltWord(hp::TiltOfRows(lying))) == "lying (its matrix is tipped)");
    CHECK(std::string(hp::TiltWord(std::nullopt)) == "tilt not read");
    CHECK_FALSE(hp::TiltOfRows(std::array<float, 9>{}).has_value());
    // Quaternions: none, a yaw only (still upright), and 90 degrees about x (lying).
    CHECK(*hp::TiltOfQuat({0, 0, 0, 1}) < 0.5f);
    const float s = std::sqrt(0.5f);
    CHECK(*hp::TiltOfQuat({0, s, 0, s}) < 0.5f);
    CHECK(*hp::TiltOfQuat({s, 0, 0, s}) == doctest::Approx(90.0f).epsilon(0.01));
    CHECK(*hp::TiltOfQuat({0, 0, s, s}) == doctest::Approx(90.0f).epsilon(0.01));
}

TEST_CASE("lift player: held probe says the hold's start, its changes (at most one a quarter second) and its end") {
    namespace hp = CoopLiftPlayer::held_probe;
    hp::Watch w;
    using S = hp::Watch::Say;
    CHECK(w.Frame(false, std::nullopt, "", 0) == S::nothing);
    CHECK(w.Frame(true, 2.0f, "Wait", 100) == S::start);
    CHECK(w.Frame(true, 3.0f, "Wait", 116) == S::nothing);   // same word, same command
    CHECK(w.Frame(true, 88.0f, "Wait", 200) == S::nothing);  // changed, but within kGapMs of the last line
    CHECK(w.Frame(true, 88.0f, "Wait", 400) == S::change);
    CHECK(w.Frame(true, 88.0f, "Wait", 900) == S::nothing);
    CHECK(w.Frame(true, 88.0f, "Fall", 1200) == S::change);
    CHECK(w.Frame(false, std::nullopt, "", 1300) == S::end);
    CHECK(w.Frame(false, std::nullopt, "", 1316) == S::nothing);
    CHECK(w.Frame(true, 1.0f, "Wait", 1400) == S::start);    // the next hold starts anew
}

// fix-carry-npc-horizontal-0144-2: a carried character copy takes no AS variables (as no bones); a Link copy never does.
TEST_CASE("lift player: a character copy's AS variables are not written while it is carried") {
    namespace hp = CoopLiftPlayer::held_probe;
    CHECK(hp::CopyTakesAsVars(true, false));        // a character copy on its feet: its player's walk/run variables
    CHECK_FALSE(hp::CopyTakesAsVars(true, true));   // carried: its player's InAir 1 would pick the air variants
    CHECK_FALSE(hp::CopyTakesAsVars(false, false)); // a Link copy: never (its pose copy)
    CHECK_FALSE(hp::CopyTakesAsVars(false, true));
}

TEST_CASE("lift player: a character carrier's arms first, then the bind (fix-carry-npc-horizontal-0144-3)") {
    namespace th = CoopLiftPlayer::third_hold;
    namespace oh = CoopLiftPlayer::object_hold;
    CHECK(th::CarrierArmsFirst(true));         // a Character Select carrier: no bones come, the AS is its only arms
    CHECK_FALSE(th::CarrierArmsFirst(false));  // a Link carrier: as before (its player's poses come)
    // wanted, not held, ready, a character, arms not ready, nothing bound: the bind waits
    CHECK(th::ArmsWait(true, false, false, true, false, false));
    CHECK_FALSE(th::ArmsWait(true, false, false, true, true, false));   // arms show + variables kept (or timed out)
    CHECK_FALSE(th::ArmsWait(true, true, false, true, false, false));   // already held
    CHECK_FALSE(th::ArmsWait(true, false, true, true, false, false));   // busy waits on its own (parked, settling)
    CHECK_FALSE(th::ArmsWait(true, false, false, false, false, false)); // a Link carrier never waits
    CHECK_FALSE(th::ArmsWait(false, false, false, true, false, false)); // no carry
    CHECK_FALSE(th::ArmsWait(true, false, false, true, false, true));   // a bound cell goes on to its lift
    // the wait ends: arms + variables, or kArmsFirstFrames (lifted anyway, said once)
    CHECK(oh::ArmsReady(false, false, oh::kArmsFirstFrames));
    // A wait keeps the ThirdHold from binding (no try spent), and it binds the frame the wait ends.
    ThirdHold h;
    CHECK(h.Frame(true, false, false, true) == ThirdHold::Do::nothing);
    CHECK(h.Frame(true, false, false, false) == ThirdHold::Do::bind);
    // The wiring (coop_puppet.cpp): the player hold waits on it, and CarrierPoseCall asks the arms while arming.
    const std::string src = SourceOf("coop_puppet.cpp");
    CHECK(src.find("slot.third_hold.Frame(want, held, other, busy || arms_wait)") != std::string::npos);
    CHECK(src.find("(slot.third_carried != 0 && slot.third_arming)") != std::string::npos);
    CHECK(src.find("th::CarrierArmsFirst(OwnSkeleton(slot.actor_name) ||") != std::string::npos);
}

TEST_CASE("lift player: our own map change waits: held our Link is let go and the carrier told, no new lift") {
    const proto::LiftAsk ask{1, 2};
    const Vec3 close_by{10.5f, 0.0f, 10.0f};
    Victim v;
    Local l = Here();
    v.LetGo();  // no lift: nothing kept for the next one
    REQUIRE(v.Ask(ask, l, close_by, 0).refusal == proto::LiftRefusal::none);
    CHECK_FALSE(v.Frame(l, kFrame).freed);
    v.LetGo();
    const auto s = v.Frame(l, 2 * kFrame);
    REQUIRE(s.freed);
    CHECK(s.freed->refusal == proto::LiftRefusal::freed);
    CHECK(s.let_go);
    CHECK_FALSE(s.input_off);
    CHECK_FALSE(v.Carried());
    l.leaving = true;
    CHECK(v.Ask(ask, l, close_by, 3 * kFrame).refusal == proto::LiftRefusal::event);
    l.leaving = false;
    CHECK(v.Ask(ask, l, close_by, 4 * kFrame).refusal == proto::LiftRefusal::none);
    // Thrown: the flight goes on to its own landing.
    v.Place(proto::LiftPlace{1, 2, proto::LiftPhase::flying, {10.5f, 1.0f, 10.0f}, 0, Vec3{1.0f, 0.0f, 0.0f}, {}},
            5 * kFrame);
    REQUIRE(v.Thrown());
    v.LetGo();
    CHECK(v.Frame(l, 6 * kFrame).flying);
}
