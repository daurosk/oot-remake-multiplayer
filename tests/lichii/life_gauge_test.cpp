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

// Owner 12-09 (owner8 "when i form swap hp becomes weird"): the gauge's words are read, never written; Holds says
// whether they carry a pair (the shown floats may still ease toward it: the game's own update draws that).
TEST_CASE("life gauge: owner8: the gauge's words are only compared, life and max") {
    using CoopLifeGauge::FormPair;
    using CoopLifeGauge::GaugeWords;
    using CoopLifeGauge::Holds;
    CHECK(CoopLifeGauge::addr::kGaugeShownLife == 1872);
    CHECK(CoopLifeGauge::addr::kGaugeLife == 1876);
    CHECK(CoopLifeGauge::addr::kGaugeShownMax == 1880);
    CHECK(CoopLifeGauge::addr::kGaugeMax == 1884);
    CHECK(CoopLifeGauge::addr::kGaugeFlags == 1920);
    GaugeWords link;  // Link's 20 hearts
    link.life = 80;
    link.max = 80;
    link.shown_life = 80.0f;
    link.shown_max = 80.0f;
    CHECK(Holds(link, FormPair{80, 80}));
    CHECK_FALSE(Holds(link, FormPair{2, 2}));   // a Tektite: half a heart
    GaugeWords easing = link;                   // the update took the form's pair in; shown still easing
    easing.life = 2;
    easing.max = 2;
    CHECK(Holds(easing, FormPair{2, 2}));
    GaugeWords max_only = easing;
    max_only.max = 80;
    CHECK_FALSE(Holds(max_only, FormPair{2, 2}));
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

// design-fix-496 G1/G2 (row 496): patch 0074's intake hooks take the form's pair from FormGauge::Intake; only site 1's
// first call (the per-frame update, SeeUpdate) turns the run-time switch on, never a refresh site's (no hook: Hooked()
// false, so no pair is ever published and Link's hearts stay).
TEST_CASE("life gauge: fix-496: the intake hook gets the form's pair while one is on, Link's untouched otherwise") {
    CoopLifeGauge::FormGauge g;
    CHECK_FALSE(g.Hooked());  // the Lichii emulator / an older Hookshot: never called
    std::int32_t life = 12, max = 16;
    CHECK_FALSE(g.Intake(&life, &max));  // a refresh site (18), no form: Link's pair goes in untouched
    CHECK(life == 12);
    CHECK(max == 16);
    CHECK_FALSE(g.Hooked());  // a refresh call never turns it on
    CHECK(g.SeeUpdate());     // site 1 (17): on, logged once
    CHECK_FALSE(g.SeeUpdate());
    CHECK(g.Hooked());  // the forms caller may publish a pair now
    g.Set(CoopLifeGauge::FormPair{9, 9});  // a Wolfos: 2 and a quarter hearts
    CHECK(g.Intake(&life, &max));          // the first substituted call of the form (one log line)
    CHECK(life == 9);
    CHECK(max == 9);
    life = 12;
    max = 16;
    CHECK_FALSE(g.Intake(&life, &max));  // later calls: substituted, not logged again
    CHECK(life == 9);
    CHECK(max == 9);
    g.Set(CoopLifeGauge::FormPair{7, 9});  // a hit: the next intake hands the lower life to the game's own drain
    CHECK_FALSE(g.Intake(&life, &max));
    CHECK(life == 7);
    CHECK(g.Set(std::nullopt));  // the form ended
    life = 12;
    max = 16;
    CHECK_FALSE(g.Intake(&life, &max));  // Link's pair again
    CHECK(life == 12);
    CHECK(max == 16);
    CHECK_FALSE(g.Intake(nullptr, &max));
    g.Set(CoopLifeGauge::FormPair{2, 2});  // the next form logs its first call again
    CHECK(g.Intake(&life, &max));
}

// G3: at once at both ends; the end owes ONE write of Link's pair, cancelled by a new form.
TEST_CASE("life gauge: fix-496: a form's end owes one at-once write of Link's pair") {
    CoopLifeGauge::FormGauge g;
    CHECK_FALSE(g.EndPending());
    g.Set(CoopLifeGauge::FormPair{9, 9});
    CHECK_FALSE(g.EndPending());
    CHECK(g.Set(std::nullopt));
    CHECK(g.EndPending());
    CHECK(g.TakeEnd());
    CHECK_FALSE(g.TakeEnd());  // once
    g.Set(CoopLifeGauge::FormPair{9, 9});
    g.Set(std::nullopt);
    g.Set(CoopLifeGauge::FormPair{34, 34});  // a new form before the end was written: no Link write
    CHECK_FALSE(g.EndPending());
}

namespace {
CoopLifeGauge::GaugeWords Words(std::int32_t life, std::int32_t max) {
    CoopLifeGauge::GaugeWords w;
    w.life = life;
    w.max = max;
    w.shown_life = static_cast<float>(life);
    w.shown_max = static_cast<float>(max);
    return w;
}
}  // namespace

TEST_CASE("life gauge: owner8: a start, a max change, a hit and an end are the game's update's: nothing asked") {
    using W = CoopLifeGauge::FormGaugeSteps::Write;
    CoopLifeGauge::FormGaugeSteps s;
    CHECK(s.Decide(Words(80, 80), {18, 18}) == W::kNone);  // the form starts: the update takes 18 of 18 in itself
    CHECK(s.Decide(Words(80, 80), {18, 18}) == W::kNone);  // (the containers may still rest a frame)
    for (int i = 0; i < 10; ++i) CHECK(s.Decide(Words(18, 18), {18, 18}) == W::kNone);
    // A hit: the form's life drops; the gauge still holds 18 until the game's update takes the 16 in (patch 0074).
    CHECK(s.Decide(Words(18, 18), {16, 18}) == W::kNone);
    CHECK(s.Decide(Words(18, 18), {16, 18}) == W::kNone);
    CHECK(s.Decide(Words(16, 18), {16, 18}) == W::kNone);
    CHECK(s.Decide(Words(16, 18), {16, 24}) == W::kNone);  // a max change: the update's too
    for (int i = 0; i < 10; ++i) CHECK(s.Decide(Words(16, 24), {16, 24}) == W::kNone);
    CHECK(s.Heals() == 0);
    s.Reset();                                             // the form ended (Link's pair: the update's)
    CHECK(s.Decide(Words(80, 80), {2, 2}) == W::kNone);    // the next form's start
}

TEST_CASE("life gauge: owner8: a gauge another intake keeps on Link's pair gets the game's refresh, then STILL FOUGHT once") {
    using W = CoopLifeGauge::FormGaugeSteps::Write;
    CoopLifeGauge::FormGaugeSteps s;
    int refreshes = 0, fought = 0;
    for (int i = 0; i < 60; ++i) {
        const W w = s.Decide(Words(80, 80), {18, 18});  // something keeps Link's pair on the gauge
        if (w == W::kRefresh) ++refreshes;
        if (s.TakeFought()) ++fought;
        if (i < CoopLifeGauge::FormGaugeSteps::kSettleFrames) CHECK(w == W::kNone);
    }
    CHECK(refreshes > CoopLifeGauge::FormGaugeSteps::kFoughtWrites);
    CHECK(refreshes <= 60 / CoopLifeGauge::FormGaugeSteps::kSettleFrames);  // one ask, then frames to take it in
    CHECK(fought == 1);
    s.Reset();
    CHECK(s.Heals() == 0);
}

// fix-form-hp-0140 (owner 12-10 "hit player one while they were a form: their max HP became 3"): the game's update
// changes the containers only at full shown life or while its container timer runs, and refuses every new pair while
// the shown max differs from the max. Containers it cannot change by itself get the game's own refresh asked.
TEST_CASE("life gauge: fix-form-hp-0140: a form that died below its max leaves stuck containers: the refresh is asked") {
    using W = CoopLifeGauge::FormGaugeSteps::Write;
    using S = CoopLifeGauge::FormGaugeSteps;
    CHECK(CoopLifeGauge::addr::kGaugeContainerTimer == 1916);
    S s;
    // A Wolfos (9 of 9): hit down to 0 by player 2 (the game's update takes each hit in: nothing asked).
    for (int i = 0; i < 20; ++i) CHECK(s.Decide(Words(9, 9), {9, 9}) == W::kNone);
    CoopLifeGauge::GaugeWords dead = Words(0, 9);
    for (int i = 0; i < 20; ++i) CHECK(s.Decide(dead, {0, 9}) == W::kNone);  // 3 containers = the form's own max
    // The form ended (owner log 2989): the update took Link's 80 of 80 in, the shown floats kept 0 of 9.
    s.StartEndWatch();
    CHECK(s.Watching());
    CoopLifeGauge::GaugeWords stuck;
    stuck.life = 80;
    stuck.max = 80;
    stuck.shown_life = 0.0f;
    stuck.shown_max = 9.0f;
    CHECK(S::ContainersOff(stuck));
    int asked = 0, first = -1;
    for (int i = 0; i < 40; ++i) {
        stuck.shown_life = i < 9 ? static_cast<float>(i) : 80.0f;  // the update's refill past 9, then at rest
        if (s.DecideEnd(stuck) == W::kRefresh) {
            ++asked;
            if (first < 0) first = i;
        }
    }
    CHECK(first == 9 + S::kStuckFrames);  // only once the shown floats stood still kStuckFrames frames
    CHECK(asked >= 1);
    CHECK(asked <= 40 / S::kStuckFrames);  // throttled
    // The refresh ran: its container timer runs (shown max moving): nothing more asked; then settled.
    CoopLifeGauge::GaugeWords growing = stuck;
    growing.container_timer = 60.0f;
    for (int i = 0; i < 30; ++i) CHECK(s.DecideEnd(growing) == W::kNone);
    for (int i = 0; i < 30; ++i) CHECK(s.DecideEnd(Words(80, 80)) == W::kNone);
    // The watch ends after kEndWatchFrames frames: solo / idle never watched again.
    for (int i = 0; i < S::kEndWatchFrames; ++i) s.DecideEnd(Words(80, 80));
    CHECK_FALSE(s.Watching());
    CHECK(s.DecideEnd(stuck) == W::kNone);
}

TEST_CASE("life gauge: fix-form-hp-0140: a form started while Link is hurt: Link's containers kept: the refresh is asked") {
    using W = CoopLifeGauge::FormGaugeSteps::Write;
    using S = CoopLifeGauge::FormGaugeSteps;
    S s;
    // Link 46 of 80 becomes a Wolfos: the update took 9 of 9 in (words hold it), the shown max stays 80, shown life
    // eases 46 -> 9 and rests: 20 containers, and the form's hits refused for good.
    CoopLifeGauge::GaugeWords g;
    g.life = 9;
    g.max = 9;
    g.shown_max = 80.0f;
    int first = -1;
    for (int i = 0; i < 60; ++i) {
        g.shown_life = i < 37 ? 46.0f - static_cast<float>(i) : 9.0f;
        if (s.Decide(g, {9, 9}) == W::kRefresh && first < 0) first = i;
    }
    CHECK(first == 37 + S::kStuckFrames);
    // A normal start (Link full: the update changes the containers itself, shown max moving): nothing asked.
    S t;
    for (int i = 0; i < 60; ++i) {
        CoopLifeGauge::GaugeWords n = Words(9, 9);
        n.shown_max = i < 20 ? 80.0f - static_cast<float>(i) * 3.55f : 9.0f;
        n.shown_life = n.shown_max;
        CHECK(t.Decide(n, {9, 9}) == W::kNone);
    }
    // A container change the game is still timing (container timer > 0) is never asked over.
    CoopLifeGauge::GaugeWords timed = g;
    timed.container_timer = 30.0f;
    CHECK_FALSE(S::ContainersOff(timed));
}

// review fix-form-hp-0140 CHANGE 1: the end watch's asks must not carry over to the next form.
TEST_CASE("life gauge: fix-form-hp-0140: a new form after an end watch with asks starts with fresh counters") {
    using W = CoopLifeGauge::FormGaugeSteps::Write;
    using S = CoopLifeGauge::FormGaugeSteps;
    S s;
    for (int i = 0; i < 5; ++i) s.Decide(Words(9, 9), {9, 9});
    s.StartEndWatch();
    // A refresh that never takes: stuck all through the watch.
    CoopLifeGauge::GaugeWords stuck;
    stuck.life = 80;
    stuck.max = 80;
    stuck.shown_life = 80.0f;
    stuck.shown_max = 9.0f;
    int asked = 0;
    for (int i = 0; i < 100; ++i) asked += s.DecideEnd(stuck) == W::kRefresh;
    CHECK(asked > S::kFoughtWrites);
    CHECK(s.Heals() == asked);
    CHECK(s.Watching());
    // The next form starts: fresh counters, no false STILL FOUGHT, the end watch over.
    CHECK(s.Decide(Words(9, 9), {9, 9}) == W::kNone);
    CHECK(s.Heals() == 0);
    CHECK_FALSE(s.TakeFought());
    CHECK_FALSE(s.Watching());
    // A max change inside the same form keeps its counters (not a new form).
    for (int i = 0; i < 4; ++i) s.Decide(Words(80, 80), {9, 9});  // another intake: one refresh asked
    const int heals = s.Heals();
    CHECK(heals == 1);
    s.Decide(Words(6, 6), {6, 6});
    CHECK(s.Heals() == heals);
}

// owner5b U5 (symptom 7): the magic gauge's half only for a co-op write of a magic flag.
TEST_CASE("life gauge: the refresh says whether a magic flag was written") {
    CoopLifeGauge::Refresher r;
    r.SetInPlay(true);
    r.Want(100, CoopLifeGauge::kLife);
    REQUIRE(r.Due(100 + kDelayMs));
    CHECK(r.DueMagic() == 0u);  // life only: the magic gauge is left alone
    r.Want(1000);               // Link's component / a form's end
    REQUIRE(r.Due(1000 + kDelayMs));
    CHECK(r.DueMagic() == 0u);
    r.Want(2000, CoopLifeGauge::kMP);
    r.Want(2010, CoopLifeGauge::kMaxLife);  // a later hearts write keeps the magic one
    CHECK_FALSE(r.Due(2000 + kDelayMs));
    REQUIRE(r.Due(2010 + kDelayMs));
    CHECK(r.DueMagic() == CoopLifeGauge::kMP);
    r.Want(3000, CoopLifeGauge::kMaxLife);  // handed on once
    REQUIRE(r.Due(3000 + kDelayMs));
    CHECK(r.DueMagic() == 0u);
    r.Want(4000, CoopLifeGauge::kMPMax);
    REQUIRE(r.Due(4000 + kDelayMs));
    CHECK(r.DueMagic() == CoopLifeGauge::kMPMax);
}

TEST_CASE("life gauge runner: a refresh for hearts only never calls the magic gauge") {
    Runner r;
    REQUIRE(r.Frame(true, true, false) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStart);
    CHECK_FALSE(r.UsesMagic());
    REQUIRE(r.Returned(0) == Call::kNone);  // no magic start: the start half done
    CHECK(r.TakeEvent() == Event::kStarted);
    REQUIRE(r.Frame(false, true) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStep);  // the magic gauge is there and unchanged
    CHECK(r.Returned(1) == Call::kNone);                           // ends with the hearts step, no magic step
    CHECK(r.TakeEvent() == Event::kEnded);
    CHECK(r.MagicFrames() == 0);
    CHECK(r.Idle());
}

TEST_CASE("life gauge runner: a magic want while a hearts-only run steps starts again with the magic half") {
    Runner r;
    REQUIRE(r.Frame(true, true, false) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStart);
    REQUIRE(r.Returned(0) == Call::kNone);
    REQUIRE(r.Frame(true, true, true) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStart);
    CHECK(r.UsesMagic());
    REQUIRE(r.Returned(0) == Call::kMagicStart);
    REQUIRE(r.Returned(0) == Call::kNone);
    REQUIRE(r.Frame(false, true) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStep);
    REQUIRE(r.Returned(1) == Call::kMagicStep);
    CHECK(r.Returned(1) == Call::kNone);
    CHECK(r.TakeEvent() == Event::kEnded);
}

TEST_CASE("life gauge runner: a hearts-only want after the magic start keeps the magic step (it alone ends that mode)") {
    Runner r;
    Start(r);  // with the magic half
    REQUIRE(r.Frame(true, true, false) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStart);
    CHECK(r.UsesMagic());
    REQUIRE(r.Returned(0) == Call::kMagicStart);
    REQUIRE(r.Returned(0) == Call::kNone);
    REQUIRE(r.Frame(false, true) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStep);
    REQUIRE(r.Returned(1) == Call::kMagicStep);
    CHECK(r.Returned(1) == Call::kNone);
    CHECK(r.TakeEvent() == Event::kEnded);
    // The next run, for hearts only, has no magic half again.
    REQUIRE(r.Frame(true, true, false) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStart);
    CHECK_FALSE(r.UsesMagic());
}

TEST_CASE("life gauge runner: a magic want whose start ran out mid-frame keeps the magic half") {
    Runner r;
    REQUIRE(r.Frame(true, true, true) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStart);
    // the frame's calls ran out here: the start half again next frame, still with magic
    REQUIRE(r.Frame(false, true) == Call::kFind);
    REQUIRE(r.Found(kHud, kHearts, kMagic) == Call::kHeartsStart);
    CHECK(r.Returned(0) == Call::kMagicStart);
}

TEST_CASE("life gauge: the magic watch says each change, then only bounces") {
    CoopLifeGauge::MagicWatch w;
    const auto first = w.See(240, 480, 1000);
    REQUIRE(first);
    CHECK(*first == "magic: MP 240 of 480 (first reading)");
    CHECK_FALSE(w.See(240, 480, 1016));  // unchanged: nothing
    const auto spent = w.See(228, 480, 2000);
    REQUIRE(spent);
    CHECK(*spent == "magic: MP 240 of 480 -> 228 of 480 (change 1)");
    // A value fought over: 4 changes inside one second is a bounce, said once that second.
    CHECK(w.See(240, 480, 5000));
    CHECK(w.See(228, 480, 5016));
    CHECK(w.See(240, 480, 5032));
    const auto bounce = w.See(228, 480, 5048);
    REQUIRE(bounce);
    CHECK(bounce->find("magic: BOUNCING: 4 changes in 1 s") == 0);
    const auto again = w.See(240, 480, 5064);  // the same second: a plain change line, not a second bounce
    REQUIRE(again);
    CHECK(again->find("BOUNCING") == std::string::npos);
    // After kChangeLines plain lines only bounces are said.
    for (int i = 0; i < CoopLifeGauge::MagicWatch::kChangeLines; ++i) w.See(i, 480, 100000 + 2000 * i);
    CHECK_FALSE(w.See(1, 480, 900000));
}

TEST_CASE("life gauge: a life over 20 hearts shows its share of a full row") {
    using CoopLifeGauge::FormPair;
    using CoopLifeGauge::RowPair;
    CHECK(RowPair({9, 9}) == FormPair{9, 9});
    CHECK(RowPair({72, 80}) == FormPair{72, 80});
    CHECK(RowPair({200, 200}) == FormPair{80, 80});
    CHECK(RowPair({100, 200}) == FormPair{40, 80});
    CHECK(RowPair({1, 200}) == FormPair{1, 80});  // alive: never an empty row
    CHECK(RowPair({0, 200}) == FormPair{0, 80});
}
