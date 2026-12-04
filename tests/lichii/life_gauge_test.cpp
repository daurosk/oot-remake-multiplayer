// SPDX-License-Identifier: GPL-3.0-or-later
// CoopLifeGauge (row 238, hearts-238-01112-2): when to ask the game's own heart and magic gauge refresh after co-op
// wrote life, max life or magic. The refresh itself is a game call (coop_hook.cpp, AddLifeGaugeCaller).
#include <doctest/doctest.h>

#include "coop_life_gauge.h"

using CoopLifeGauge::kDelayMs;
using CoopLifeGauge::kMostWaitMs;

TEST_CASE("life gauge: the flags it shows are life, max life and magic only") {
    CHECK(CoopLifeGauge::Shown(0xfbe01da1u));  // PlayerStatus.MaxLife
    CHECK(CoopLifeGauge::Shown(0x31ab5580u));  // PlayerStatus.Life
    CHECK(CoopLifeGauge::Shown(0x12d63a97u));  // PlayerStatus.MPMax
    CHECK(CoopLifeGauge::Shown(0x76b18200u));  // PlayerStatus.MP
    CHECK_FALSE(CoopLifeGauge::Shown(0xe753508bu));  // a capacity (bombs)
    CHECK_FALSE(CoopLifeGauge::Shown(0u));
}

TEST_CASE("life gauge: asked once, a moment after the last write") {
    CoopLifeGauge::Refresher r;
    r.SetInPlay(true);
    CHECK_FALSE(r.Due(100));  // nothing wanted
    r.Want(100);
    CHECK_FALSE(r.Due(100 + kDelayMs - 1));  // the setter's queue and Link's write-back first
    r.Want(200);                             // a later write moves it
    CHECK_FALSE(r.Due(100 + kDelayMs));
    CHECK(r.Due(200 + kDelayMs));
    CHECK_FALSE(r.Due(5000));  // once
}

TEST_CASE("life gauge: off play (the title, a load) it waits until Link is back") {
    CoopLifeGauge::Refresher r;
    r.Want(100);
    CHECK_FALSE(r.Due(1000));
    r.SetInPlay(true);
    CHECK(r.Due(1000));
}

TEST_CASE("life gauge: it waits for MaxLife and our Link's max to agree, but not for ever") {
    CoopLifeGauge::Refresher r;
    r.SetInPlay(true);
    r.SetSettled(false);  // the flag lowered, Link not yet (or the other way)
    r.Want(100);
    CHECK_FALSE(r.Due(100 + kDelayMs));
    r.SetSettled(true);  // the walk lowered Link
    CHECK(r.Due(100 + kDelayMs + 16));
    r.SetSettled(false);  // they never agree (a hold the game undoes): asked anyway after the longest wait
    r.Want(10000);
    CHECK_FALSE(r.Due(10000 + kMostWaitMs - 1));
    CHECK(r.Due(10000 + kMostWaitMs));
}

TEST_CASE("life gauge: writes without end do not hold the refresh off past the longest wait") {
    CoopLifeGauge::Refresher r;
    r.SetInPlay(true);
    std::uint64_t now = 1000;
    bool asked = false;
    for (; now < 1000 + 2 * kMostWaitMs && !asked; now += 16) {
        r.Want(now);  // a write every frame (a hold the game keeps putting back)
        asked = r.Due(now);
    }
    CHECK(asked);
    CHECK(now <= 1000 + kMostWaitMs + 16);
}

// design-magic-flash: the game's refresh action run whole (start half, then the update half each frame).
namespace {
using Runner = CoopLifeGauge::Runner;
using Call = Runner::Call;
using Event = Runner::Event;
constexpr std::uint64_t kHud = 0x1000, kHearts = 0x2000, kMagic = 0x3000;

// One start half on a frame where the refresh is due: find, hearts refresh, magic refresh.
void Start(Runner& r, std::uint64_t magic = kMagic) {
    REQUIRE(r.Frame(true, true) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, magic) == Call::kHeartsStart);
    CHECK(r.Hearts() == kHearts);
    if (magic != 0) {
        REQUIRE(r.Returned(0) == Call::kMagicStart);
        CHECK(r.Magic() == kMagic);
    }
    REQUIRE(r.Returned(0) == Call::kNone);
    CHECK(r.TakeEvent() == Event::kStarted);
}
}  // namespace

TEST_CASE("life gauge runner: start, hearts steps until true, then the magic step until true, then idle") {
    Runner r;
    CHECK(r.Idle());
    CHECK(r.Frame(false, true) == Call::kNone);  // nothing wanted
    Start(r);
    CHECK_FALSE(r.Idle());
    for (int frame = 0; frame < 3; ++frame) {  // the hearts' part not ended yet
        REQUIRE(r.Frame(false, true) == Call::kFind);
        REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStep);
        CHECK(r.Returned(0) == Call::kNone);
        CHECK(r.TakeEvent() == Event::kNone);
    }
    // Hearts ended: the magic step in the same frame, as the game does.
    REQUIRE(r.Frame(false, true) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStep);
    REQUIRE(r.Returned(1) == Call::kMagicStep);
    CHECK(r.Returned(0) == Call::kNone);  // the gauge not at its value yet
    // The next frame: hearts again (the game calls it every frame), then the magic step ends it.
    REQUIRE(r.Frame(false, true) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStep);
    REQUIRE(r.Returned(0x101) == Call::kMagicStep);  // bit 0 only
    CHECK(r.Returned(1) == Call::kNone);
    CHECK(r.TakeEvent() == Event::kEnded);
    CHECK(r.HeartsFrames() == 5);
    CHECK(r.MagicFrames() == 2);
    CHECK(r.Idle());
    CHECK(r.Frame(false, true) == Call::kNone);  // nothing more
}

TEST_CASE("life gauge runner: no magic gauge (no meter yet): hearts only, ends with the hearts step") {
    Runner r;
    Start(r, 0);
    REQUIRE(r.Frame(false, true) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, 0) == Call::kHeartsStep);
    CHECK(r.Returned(1) == Call::kNone);  // never a magic call on gauge 0
    CHECK(r.TakeEvent() == Event::kEnded);
    CHECK(r.Idle());
}

TEST_CASE("life gauge runner: no HUD or no heart gauge: nothing called") {
    Runner r;
    REQUIRE(r.Frame(true, true) == Call::kFind);
    CHECK(r.Found(0, 0, 0) == Call::kNone);
    CHECK(r.TakeEvent() == Event::kNoGauge);
    CHECK(r.Idle());
    REQUIRE(r.Frame(true, true) == Call::kFind);
    CHECK(r.Found(kHud, 0, kMagic) == Call::kNone);
    CHECK(r.TakeEvent() == Event::kNoGauge);
}

TEST_CASE("life gauge runner: a want while stepping runs the start half again, then still ends") {
    Runner r;
    Start(r);
    REQUIRE(r.Frame(false, true) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStep);
    REQUIRE(r.Returned(0) == Call::kNone);
    Start(r);  // a new co-op write: the start half again
    REQUIRE(r.Frame(false, true) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStep);
    REQUIRE(r.Returned(1) == Call::kMagicStep);
    CHECK(r.Returned(1) == Call::kNone);
    CHECK(r.TakeEvent() == Event::kEnded);
    CHECK(r.HeartsFrames() == 1);  // counted from the last start
    CHECK(r.Idle());
}

TEST_CASE("life gauge runner: off play it waits, then steps on") {
    Runner r;
    Start(r);
    CHECK(r.Frame(false, false) == Call::kNone);  // a menu, a load: no call, not dropped
    CHECK_FALSE(r.Idle());
    REQUIRE(r.Frame(false, true) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStep);
    REQUIRE(r.Returned(1) == Call::kMagicStep);
    CHECK(r.Returned(1) == Call::kNone);
    CHECK(r.TakeEvent() == Event::kEnded);
}

TEST_CASE("life gauge runner: a want off play starts once back in play") {
    Runner r;
    CHECK(r.Frame(true, false) == Call::kNone);
    CHECK_FALSE(r.Idle());
    Start(r);  // due again or not, the start half runs once in play
    CHECK(r.Frame(false, true) == Call::kFind);
}

TEST_CASE("life gauge runner: the HUD or a gauge changed between frames (scene load): idle without a call") {
    for (int which = 0; which < 4; ++which) {
        Runner r;
        Start(r);
        REQUIRE(r.Frame(false, true) == Call::kFind);
        const std::uint64_t hud = which == 0 ? 0 : which == 1 ? kHud + 8 : kHud;
        const std::uint64_t hearts = which == 2 ? kHearts + 8 : kHearts;
        const std::uint64_t magic = which == 3 ? 0 : kMagic;
        CHECK(r.Found(hud, hearts, magic) == Call::kNone);
        CHECK(r.TakeEvent() == Event::kDropped);
        CHECK(r.Idle());
    }
}

TEST_CASE("life gauge runner: a frame whose calls ran out in the start half starts it again") {
    Runner r;
    REQUIRE(r.Frame(true, true) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStart);
    // CoopSvc::kCallsPerFrame ran out: no result; the next frame asks again.
    CHECK(r.Frame(false, true) == Call::kFind);
    CHECK(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStart);
}

TEST_CASE("life gauge runner: a frame whose calls ran out while stepping just steps on") {
    Runner r;
    Start(r);
    REQUIRE(r.Frame(false, true) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStep);
    REQUIRE(r.Returned(1) == Call::kMagicStep);  // ran out before the magic step's result
    CHECK(r.Frame(false, true) == Call::kFind);
    CHECK(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStep);  // not the start half again
}

TEST_CASE("life gauge runner: a hearts step that never ends stops at the cap") {
    Runner r;
    Start(r);
    for (int frame = 0; frame < Runner::kMostStepFrames; ++frame) {
        REQUIRE(r.Frame(false, true) == Call::kFind);
        REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStep);
        REQUIRE(r.Returned(0) == Call::kNone);
    }
    REQUIRE(r.Frame(false, true) == Call::kFind);
    CHECK(r.Found(kHud, kHearts, kMagic) == Call::kNone);
    CHECK(r.TakeEvent() == Event::kCapped);
    CHECK(r.Idle());
}

// design-form-damage D1 step 4 (D15): while a form is on the heart gauge's own words carry the form's pair, written as
// the game's refresh (f_71033bc100, its at-once path) writes them, only when they differ.
TEST_CASE("life gauge: form damage D1: the form's pair written as the refresh writes it, only when it differs") {
    using CoopLifeGauge::FormPair;
    using CoopLifeGauge::FormWords;
    using CoopLifeGauge::GaugeWords;
    CHECK(CoopLifeGauge::addr::kGaugeShownLife == 1872);
    CHECK(CoopLifeGauge::addr::kGaugeLife == 1876);
    CHECK(CoopLifeGauge::addr::kGaugeShownMax == 1880);
    CHECK(CoopLifeGauge::addr::kGaugeMax == 1884);
    CHECK(CoopLifeGauge::addr::kGaugeFlags == 1920);
    GaugeWords link;  // Link's 3 hearts on the gauge, flag bits 0x10 and 0x100 set
    link.life = 12;
    link.max = 12;
    link.shown_life = 12.0f;
    link.shown_max = 12.0f;
    link.flags = 0x0110;
    const auto w = FormWords(link, FormPair{2, 2});  // a Stalchild: half a heart
    REQUIRE(w);
    CHECK(w->life == 2);
    CHECK(w->max == 2);
    CHECK(w->shown_life == 2.0f);
    CHECK(w->shown_max == 2.0f);
    CHECK(w->flags == 0x0121);  // 0x30 cleared, 0x21 set, the rest kept
    CHECK_FALSE(FormWords(*w, FormPair{2, 2}));  // already shown: nothing written
    GaugeWords hit = *w;
    CHECK(FormWords(hit, FormPair{1, 2}));  // the form lost life: written again
    GaugeWords refreshed = *w;  // the game's own refresh ran (a heart pickup): Link's pair back
    refreshed.life = 12;
    refreshed.max = 12;
    CHECK(FormWords(refreshed, FormPair{2, 2}));
    GaugeWords max_only = *w;  // only the max differs
    max_only.max = 12;
    CHECK(FormWords(max_only, FormPair{2, 2}));
}

TEST_CASE("life gauge: form damage D1: the form's pair handed over, the refresh asked once at its end") {
    CoopLifeGauge::FormGauge g;
    CHECK_FALSE(g.Pair());
    CHECK_FALSE(g.Set(std::nullopt));  // no form, none before: nothing to give back
    CHECK_FALSE(g.Set(CoopLifeGauge::FormPair{18, 18}));
    REQUIRE(g.Pair());
    CHECK(g.Pair()->life == 18);
    CHECK_FALSE(g.Set(CoopLifeGauge::FormPair{16, 18}));
    CHECK(g.Set(std::nullopt));        // the form ended: the refresh once (Link's hearts back)
    CHECK_FALSE(g.Set(std::nullopt));  // once
    CHECK_FALSE(g.Pair());
}
