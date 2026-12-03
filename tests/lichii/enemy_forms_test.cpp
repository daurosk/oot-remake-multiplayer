// Tests for enemy forms' pure part (lichii/hook/coop_enemy_forms.cpp, row 342).
#include <doctest/doctest.h>

#include <cmath>
#include <cstring>
#include <optional>
#include <ostream>
#include <set>
#include <string>

#include "coop_enemy_forms.h"
#include "coop_enemy_forms_game.h"
#include "coop_puppet.h"

using namespace CoopEnemyForms;

TEST_CASE("enemy forms: out of 0.13.0, no variable turns them on (forms-off-0131)") {
    // The default build (no -DCOOP_ENEMY_FORMS_BUILT=ON, as the tests and every normal kit are built) has no forms.
    static_assert(kBuilt == (COOP_ENEMY_FORMS_BUILT != 0));
#if !COOP_ENEMY_FORMS_BUILT
    static_assert(!kBuilt, "enemy forms are out of 0.13.0 (owner 2026-12-01); the row 342 redo's P-ON turns this on");
    CHECK_FALSE(SwitchOn(nullptr));
    CHECK_FALSE(SwitchOn(""));
    CHECK_FALSE(SwitchOn("1"));
    CHECK_FALSE(SwitchOn("on"));
#endif
    CHECK_FALSE(SwitchOn("0"));
}

TEST_CASE("enemy forms: when built, on by default and LICHII_COOP_ENEMY_FORMS=0 turns them off") {
    CHECK(SwitchOn(nullptr, true));
    CHECK(SwitchOn("", true));
    CHECK(SwitchOn("1", true));
    CHECK_FALSE(SwitchOn("0", true));
}

TEST_CASE("enemy forms: the game's verb and attention numbers") {
    // The verbs our merged code already proved in a game, from the same enum (coop_enemy_forms.h top).
    CHECK(verb::kWalk == 1);
    CHECK(verb::kWait == 40);
    CHECK(verb::kBasicAttack == 112);
    CHECK(verb::kInterruptSmallHit == 134);
    CHECK(verb::kInterruptDie == 141);
    CHECK(action::kCrawl == 14);  // issue 337's kDoActionCrawl
    CHECK(SendsBackToLink(action::kOpenDoor));
    CHECK(SendsBackToLink(action::kOpenShutter));
    CHECK(SendsBackToLink(action::kClimb));
    CHECK(SendsBackToLink(action::kCrawl));
    CHECK(SendsBackToLink(action::kTalk));
    CHECK_FALSE(SendsBackToLink(action::kNone));
    CHECK_FALSE(SendsBackToLink(3));  // Lift: not a door, ladder, crawlspace or talk
}

TEST_CASE("enemy forms: the form actor only when the pack has it, else plain Link") {
    const std::string with =
        R"({"actors": ["CoopPuppet_Child"], "forms": [{"actor": "CoopForm_Stalchild", "from": "Enemy_Stalchild"}]})";
    const auto forms = PackFormsIn(with);
    CHECK(forms == std::set<std::string>{"CoopForm_Stalchild"});
    CHECK(FormActorFor("Enemy_Stalchild", forms) == std::optional<std::string_view>("CoopForm_Stalchild"));
    CHECK_FALSE(FormActorFor("Enemy_Moblin", forms));
    // A pack from before forms, or made with them off: no "forms" key.
    CHECK(PackFormsIn(R"({"actors": ["CoopPuppet_Child"]})").empty());
    CHECK_FALSE(FormActorFor("Enemy_Stalchild", PackFormsIn(R"({"actors": []})")));
    // The name before the key does not count.
    CHECK(PackFormsIn(R"({"note": "CoopForm_Stalchild", "forms": []})").empty());
}

TEST_CASE("enemy forms: D-pad Down held half a second toggles once a hold") {
    HoldToggle t;
    CHECK_FALSE(t.Step(true, 1000));
    CHECK_FALSE(t.Step(true, 1499));
    CHECK(t.Step(true, 1500));
    CHECK_FALSE(t.Step(true, 1600));  // still the same hold
    CHECK_FALSE(t.Step(true, 5000));
    CHECK_FALSE(t.Step(false, 5016));
    // A short press is the game's.
    CHECK_FALSE(t.Step(true, 6000));
    CHECK_FALSE(t.Step(false, 6100));
    CHECK_FALSE(t.Step(true, 6200));
    CHECK(t.Step(true, 6700));
}

TEST_CASE("enemy forms: the stick walks or runs toward a place ahead on the camera's ground") {
    Driver d;
    const std::array<float, 3> at{10, 0, 20};
    Pad p;
    CHECK_FALSE(d.Step(p, at, 0));  // standing: nothing asked
    p.stick_y = 0.5f;               // forward, camera facing +Z
    auto m = d.Step(p, at, 16);
    REQUIRE(m);
    CHECK(m->verb == verb::kWalk);
    REQUIRE(m->place);
    CHECK((*m->place)[0] == doctest::Approx(10));
    CHECK((*m->place)[2] == doctest::Approx(20 + Driver::kStrideM));
    d.Answer(true, 16);
    p.stick_y = 1.0f;
    p.camera_yaw = 1.5707963f;  // camera facing +X: forward is +X
    m = d.Step(p, at, 32);
    REQUIRE(m);
    CHECK(m->verb == verb::kRun);
    CHECK((*m->place)[0] == doctest::Approx(10 + Driver::kStrideM));
    CHECK((*m->place)[2] == doctest::Approx(20).epsilon(1e-3));
    d.Answer(true, 32);
    p = Pad{};
    m = d.Step(p, at, 48);  // let go: Wait once
    REQUIRE(m);
    CHECK(m->verb == verb::kWait);
    CHECK_FALSE(m->place);
    d.Answer(true, 48);
    CHECK_FALSE(d.Step(p, at, 64));
}

TEST_CASE("enemy forms: B attacks, the swing is not cut by the stick, a busy slot is asked again") {
    Driver d;
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.attack = true;
    auto m = d.Step(p, at, 0);
    REQUIRE(m);
    CHECK(m->verb == verb::kBasicAttack);
    CHECK_FALSE(m->start_over);
    d.Answer(false, 0);  // busy (3): the same next frame
    p.attack = false;
    m = d.Step(p, at, 16);
    REQUIRE(m);
    CHECK(m->verb == verb::kBasicAttack);
    d.Answer(true, 16);
    p.stick_y = 1;
    CHECK_FALSE(d.Step(p, at, 16 + Driver::kMoveCapFrames - 1));
    m = d.Step(p, at, 16 + Driver::kMoveCapFrames);
    REQUIRE(m);
    CHECK(m->verb == verb::kRun);
    d.Answer(true, 16 + Driver::kMoveCapFrames);
    // A second swing right after the first: start over.
    Driver e;
    p = Pad{};
    p.attack = true;
    e.Step(p, at, 0);
    e.Answer(true, 0);
    m = e.Step(p, at, Driver::kMoveCapFrames);
    REQUIRE(m);
    CHECK(m->start_over);
}

TEST_CASE("enemy forms: A sinks into the ground and brings it up, sunk the stick and B do nothing") {
    Driver d;
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.sink = true;
    auto m = d.Step(p, at, 0);
    REQUIRE(m);
    CHECK(m->verb == verb::kDisappear);
    d.Answer(true, 0);
    CHECK(d.Sunk());
    p = Pad{};
    p.stick_y = 1;
    p.attack = true;
    CHECK_FALSE(d.Step(p, at, Driver::kMoveCapFrames - 10));
    p = Pad{};
    p.sink = true;
    CHECK_FALSE(d.Step(p, at, Driver::kMoveCapFrames - 1));  // still sinking
    m = d.Step(p, at, Driver::kMoveCapFrames);
    REQUIRE(m);
    CHECK(m->verb == verb::kAppear);
    d.Answer(true, Driver::kMoveCapFrames);
    CHECK_FALSE(d.Sunk());
}

TEST_CASE("enemy forms: what sends the player back to Link") {
    World w;
    CHECK(LeaveFor(w) == Leave::none);
    w.toggle = true;
    CHECK(LeaveFor(w) == Leave::button);
    w = World{};
    w.a_pressed = true;  // (P2: A at the prompt)
    w.do_action = action::kOpenDoor;
    CHECK(LeaveFor(w) == Leave::do_action);
    w.do_action = action::kClimb;
    CHECK(LeaveFor(w) == Leave::do_action);
    w.do_action = action::kCrawl;
    CHECK(LeaveFor(w) == Leave::do_action);
    w = World{};
    w.link_life = 0;
    w.toggle = true;
    CHECK(LeaveFor(w) == Leave::link_dead);
    w = World{};
    w.scene_changed = true;
    CHECK(LeaveFor(w) == Leave::scene);
    w = World{};
    w.event = true;
    CHECK(LeaveFor(w) == Leave::event);
    w = World{};
    w.void_out = true;
    CHECK(LeaveFor(w) == Leave::void_out);
    w = World{};
    w.form_live = false;
    CHECK(LeaveFor(w) == Leave::form_gone);
    w = World{};
    w.switch_on = false;
    CHECK(LeaveFor(w) == Leave::switch_off);
    for (Leave l : {Leave::none, Leave::button, Leave::link_dead, Leave::form_gone, Leave::do_action, Leave::event,
                    Leave::scene, Leave::void_out, Leave::switch_off}) {
        CHECK(LeaveName(l) != "?");
    }
}

TEST_CASE("enemy forms: a form starts only from plain play, as a child, with the pack's actor") {
    StartWorld s;
    s.form_in_pack = true;
    s.link_life = 12;
    CHECK(CanStart(s) == NoStart::none);
    auto t = s;
    t.form_in_pack = false;
    CHECK(CanStart(t) == NoStart::not_in_pack);
    t = s;
    t.child = false;
    CHECK(CanStart(t) == NoStart::adult);
    t = s;
    t.event = true;
    CHECK(CanStart(t) == NoStart::event);
    t = s;
    t.menu = true;
    CHECK(CanStart(t) == NoStart::menu);
    t = s;
    t.on_ground = false;
    CHECK(CanStart(t) == NoStart::in_air);
    t = s;
    t.link_life.reset();
    CHECK(CanStart(t) == NoStart::dead);
    t = s;
    t.switch_on = false;
    CHECK(CanStart(t) == NoStart::switch_off);
    t = s;
    t.killed = false;  // forms-gate-342: no enemy of this kind killed on this save
    CHECK(CanStart(t) == NoStart::not_killed);
    CHECK(NoStartName(NoStart::not_killed) != "?");
    t.form_in_pack = false;  // (the pack's actor is checked first)
    CHECK(CanStart(t) == NoStart::not_in_pack);
}

TEST_CASE("enemy forms: a held walk is asked again every kReaskFrames or at once on a turn") {
    Driver d;
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.stick_y = 0.5f;
    auto m = d.Step(p, at, 0);
    REQUIRE(m);
    d.Answer(true, 0);
    CHECK_FALSE(d.Step(p, at, 1));                         // the same walk goes on
    p.stick_x = 0.5f;                                      // a 45 degree turn: asked at once
    m = d.Step(p, at, 2);
    REQUIRE(m);
    CHECK(m->verb == verb::kWalk);
    d.Answer(true, 2);
    CHECK_FALSE(d.Step(p, at, 3));
    CHECK_FALSE(d.Step(p, at, 2 + Driver::kReaskFrames - 1));
    p.speed = 5.0f;                                        // the form's own speed: the place goes farther
    m = d.Step(p, at, 2 + Driver::kReaskFrames);           // asked again before it gets there
    REQUIRE(m);
    REQUIRE(m->place);
    const float reach = std::hypot((*m->place)[0], (*m->place)[2]);
    CHECK(reach == doctest::Approx(Driver::kStrideM + 5.0f));
    CHECK(reach > p.speed * 1.0f);
    CHECK_FALSE(m->start_over);
    d.Answer(true, 2 + Driver::kReaskFrames);
    p.speed = 500.0f;  // a push or placement read as a dash: clamped (review-0140-d)
    m = d.Step(p, at, 2 + 2 * Driver::kReaskFrames);
    REQUIRE(m);
    CHECK(std::hypot((*m->place)[0], (*m->place)[2]) == doctest::Approx(Driver::kStrideM + Driver::kMaxSpeed));
    d.Answer(true, 2 + 2 * Driver::kReaskFrames);
    // A walk the game answered busy is asked again the next frame, throttle or not.
    Driver e;
    p = Pad{};
    p.stick_y = 0.5f;
    REQUIRE(e.Step(p, at, 0));
    e.Answer(false, 0);
    CHECK(e.Step(p, at, 1));
}

TEST_CASE("enemy forms: D-pad Down: every press reaches the game at once, only a toggled hold's rest is held back") {
    DownButton b;
    // A short tap: the game's the same read it comes and while held, nothing after it is let go (never late).
    auto o = b.Step(true, 0);
    CHECK(o.down);
    CHECK_FALSE(o.toggle);
    CHECK(b.Step(true, 100).down);
    o = b.Step(false, 116);
    CHECK_FALSE(o.down);
    CHECK_FALSE(o.toggle);
    CHECK_FALSE(b.Step(false, 132).down);
    // A hold: the game's until it lasts kHoldMs, then one toggle and the rest of it kept (the form change).
    int toggles = 0;
    std::uint64_t last_down = 0;
    for (std::uint64_t t = 2000; t <= 3000; t += 16) {
        o = b.Step(true, t);
        toggles += o.toggle;
        if (o.down) {
            last_down = t;
        }
        if (o.toggle) {
            CHECK_FALSE(o.down);
        }
    }
    CHECK(toggles == 1);
    CHECK(last_down >= 2000 + HoldToggle::kHoldMs - 16);
    CHECK(last_down < 2000 + HoldToggle::kHoldMs);
    for (std::uint64_t t = 3016; t <= 3200; t += 16) {
        o = b.Step(false, t);
        CHECK_FALSE(o.down);
        CHECK_FALSE(o.toggle);
    }
    // The next press is the game's again at once.
    CHECK(b.Step(true, 3300).down);
}

TEST_CASE("enemy forms: the stick on the ground as the camera sees it (the bridge's MoveAxes axes)") {
    // A camera looking along +Z with +X to the right: w row (12..15) = (0,0,1,0), x row (0..3) = (1,0,0,0).
    std::array<float, 16> m{};
    m[0] = 1;
    m[14] = 1;
    auto s = StickOnGround(m, 0, 1);
    REQUIRE(s);
    CHECK(s->yaw == doctest::Approx(0));
    CHECK(s->length == doctest::Approx(1));
    s = StickOnGround(m, 1, 0);  // right on the screen = +X
    REQUIRE(s);
    CHECK(s->yaw == doctest::Approx(1.5707963f));
    // The same camera mirrored (right = -X): the stick's right follows the screen, not a fixed handedness.
    m[0] = -1;
    s = StickOnGround(m, 1, 0);
    REQUIRE(s);
    CHECK(s->yaw == doctest::Approx(-1.5707963f));
    s = StickOnGround(m, 0.3f, 0.4f);
    REQUIRE(s);
    CHECK(s->length == doctest::Approx(0.5f));
    std::array<float, 16> none{};
    CHECK_FALSE(StickOnGround(none, 0, 1));
    m[3] = NAN;
    CHECK_FALSE(StickOnGround(m, 0, 1));
}

namespace {
Session::In PlainIn() {
    Session::In in;
    in.start.form_in_pack = true;
    in.start.link_life = 12;
    in.scene = std::string("Field");
    in.link = {1, 2, 3};
    in.link_known = true;
    return in;
}
}  // namespace

TEST_CASE("enemy forms: the session makes the form at Link's place and drives it once its AI names a node") {
    Session s;
    Session::In in = PlainIn();
    CHECK_FALSE(s.Step(in, 0).want);  // no hold: nothing
    in.toggle = true;
    auto o = s.Step(in, 10);
    CHECK(o.want);
    CHECK(o.epoch == 1);
    CHECK(o.at == std::array<float, 3>{1, 2, 3});
    in.toggle = false;
    in.link = {9, 9, 9};  // Link moves (carried): the form's place is where it was made
    o = s.Step(in, 20);
    CHECK(o.want);
    CHECK(o.at == std::array<float, 3>{1, 2, 3});
    in.form_live = true;
    in.node = true;
    o = s.Step(in, 30);
    CHECK(o.want);
    // The hold again: back to Link.
    in.toggle = true;
    o = s.Step(in, 40);
    CHECK_FALSE(o.want);
    CHECK(o.left == Leave::button);
    CHECK_FALSE(s.On());
    // The next form is a new copy.
    o = s.Step(in, 50);
    CHECK(o.want);
    CHECK(o.epoch == 2);
}

TEST_CASE("enemy forms: every missing part ends in plain Link") {
    Session::In in = PlainIn();
    {
        Session s;  // the form never made
        in.toggle = true;
        REQUIRE(s.Step(in, 0).want);
        in.toggle = false;
        CHECK(s.Step(in, Session::kMakeMs - 1).want);
        const auto o = s.Step(in, Session::kMakeMs);
        CHECK_FALSE(o.want);
        CHECK(o.left == Leave::not_made);
    }
    {
        Session s;  // made, but its AI never named a node
        in.toggle = true;
        REQUIRE(s.Step(in, 0).want);
        in.toggle = false;
        in.form_live = true;
        CHECK(s.Step(in, Session::kMakeMs + Session::kNodeMs - 1).want);
        CHECK(s.Step(in, Session::kMakeMs + Session::kNodeMs).left == Leave::no_driver);
    }
    {
        Session s;  // driven, then the form went
        in.toggle = true;
        in.form_live = false;
        REQUIRE(s.Step(in, 0).want);
        in.toggle = false;
        in.form_live = true;
        in.node = true;
        REQUIRE(s.Step(in, 10).want);
        in.form_live = false;
        CHECK(s.Step(in, 20).left == Leave::form_gone);
    }
    {
        Session s;  // a loading zone, a door, an event, Link's death
        for (int k = 0; k < 4; ++k) {
            Session::In i = PlainIn();
            i.toggle = true;
            REQUIRE(s.Step(i, 0).want);
            i.toggle = false;
            i.form_live = i.node = true;
            REQUIRE(s.Step(i, 10).want);
            Leave want = Leave::none;
            if (k == 0) i.scene = std::string("LonLon"), want = Leave::scene;
            if (k == 1) i.do_action = action::kOpenDoor, i.a_pressed = true, want = Leave::do_action;  // (A at it: P2)
            if (k == 2) i.start.event = true, want = Leave::event;
            if (k == 3) i.start.link_life = 0, want = Leave::link_dead;
            CHECK(s.Step(i, 20).left == want);
            CHECK_FALSE(s.On());
        }
    }
    {
        Session s;  // refused: adult, no form in the pack, Link not read (a load)
        Session::In i = PlainIn();
        i.toggle = true;
        i.start.child = false;
        auto o = s.Step(i, 0);
        CHECK_FALSE(o.want);
        CHECK(o.refused == NoStart::adult);
        i = PlainIn();
        i.toggle = true;
        i.start.form_in_pack = false;
        CHECK(s.Step(i, 0).refused == NoStart::not_in_pack);
        i = PlainIn();
        i.toggle = true;
        i.link_known = false;
        CHECK_FALSE(s.Step(i, 0).want);
        CHECK_FALSE(s.On());
    }
}

TEST_CASE("enemy forms: D-pad Down is the game's as it comes while unarmed (a menu's held scroll), held too") {
    DownButton b;
    for (std::uint64_t t = 0; t <= 2000; t += 16) {
        const auto o = b.Step(true, t, false);
        CHECK(o.down);
        CHECK_FALSE(o.toggle);
    }
    CHECK_FALSE(b.Step(false, 2016, false).down);
    // A hold that began unarmed stays the game's when armed meanwhile, no toggle, nothing at its release.
    DownButton c;
    CHECK(c.Step(true, 0, false).down);
    int toggles = 0;
    for (std::uint64_t t = 16; t <= 1500; t += 16) {
        const auto o = c.Step(true, t, true);
        CHECK(o.down);
        toggles += o.toggle;
    }
    CHECK(toggles == 0);
    CHECK_FALSE(c.Step(false, 1516, true).down);
    // Then a hold that starts armed toggles as usual.
    for (std::uint64_t t = 2000; t <= 2600; t += 16) {
        toggles += c.Step(true, t, true).toggle;
    }
    CHECK(toggles == 1);
}

TEST_CASE("enemy forms: D-pad Down is watched only while a form could start or is on") {
    ArmWorld w;
    w.form_in_pack = true;
    w.in_play = true;
    CHECK(DownArmed(w));  // Link not read yet (before the first hold): armed
    w.link_known = true;
    w.child = true;
    w.link_life = 12;
    CHECK(DownArmed(w));
    ArmWorld t = w;
    t.child = false;
    CHECK_FALSE(DownArmed(t));  // adult Link
    t = w;
    t.link_life = 0;
    CHECK_FALSE(DownArmed(t));
    t = w;
    t.menu = true;
    CHECK_FALSE(DownArmed(t));
    t = w;
    t.event = true;
    CHECK_FALSE(DownArmed(t));
    t = w;
    t.form_in_pack = false;
    CHECK_FALSE(DownArmed(t));
    t = w;
    t.in_play = false;
    CHECK_FALSE(DownArmed(t));
    t = w;
    t.killed = false;  // forms-gate-342: none of the kind killed on this save: D-pad Down stays the game's
    CHECK_FALSE(DownArmed(t));
    t.form_on = true;  // (a form already on is still watched: the hold back to Link)
    CHECK(DownArmed(t));
    t = w;
    t.switch_on = false;
    CHECK_FALSE(DownArmed(t));
    t.form_on = true;  // a form on: always watched (the hold back to Link)
    t.menu = true;
    CHECK(DownArmed(t));
}

TEST_CASE("enemy forms: before Link is read, the player reading's age and life decide (an adult's held Down stays his)") {
    ArmWorld w;
    w.form_in_pack = true;
    w.in_play = true;
    w.reading_adult = true;
    CHECK_FALSE(DownArmed(w));
    w.reading_adult = false;
    CHECK(DownArmed(w));
    w.reading_life = 0;
    CHECK_FALSE(DownArmed(w));
    w.reading_life = 12;
    CHECK(DownArmed(w));
    w.reading_adult.reset();
    w.reading_life.reset();
    CHECK(DownArmed(w));  // nothing read: armed, the first hold reads Link
    w.reading_adult = true;
    DownButton b;
    for (std::uint64_t t = 0; t <= 1500; t += 16) {
        const auto o = b.Step(true, t, DownArmed(w));
        CHECK(o.down);
        CHECK_FALSE(o.toggle);
    }
}

TEST_CASE("enemy forms: a hit on the form takes Link's hearts, the form's life is put back") {
    Hearts h;
    CHECK_FALSE(h.Step(std::nullopt).write_form);  // not read: nothing
    auto o = h.Step(4);                             // the Stalchild's own life: raised first
    REQUIRE(o.write_form);
    CHECK(*o.write_form == Hearts::kFormLife);
    CHECK(o.hurt_link == 0);
    o = h.Step(255);  // the game kept 255 of it (its max): the base, no hurt
    CHECK_FALSE(o.write_form);
    CHECK(o.hurt_link == 0);
    o = h.Step(255);
    CHECK_FALSE(o.write_form);
    CHECK(o.hurt_link == 0);
    o = h.Step(251);  // a hit of 4 (one heart)
    CHECK(o.hurt_link == 4);
    REQUIRE(o.write_form);
    CHECK(*o.write_form == 255);
    o = h.Step(255);
    CHECK(o.hurt_link == 0);
    o = h.Step(-20);  // a hit past its life: all of it to Link, never more than the base
    CHECK(o.hurt_link == 255);
    h.Reset();
    o = h.Step(4);
    CHECK(o.write_form);
}

TEST_CASE("enemy forms: Link's body hidden by the game's model-visible bit, only our bits set again") {
    BodyHide b;
    b.Hidden(0x1234 | BodyHide::kModelVisibleBit | BodyHide::kShownBit);  // both were on: both ours
    CHECK(b.Ours() == BodyHide::kBits);
    b.Hidden(0x1234);  // already off (our clear): nothing new
    CHECK(b.Ours() == BodyHide::kBits);
    CHECK(b.Back() == BodyHide::kBits);  // leaving: both set again
    CHECK(b.Back() == 0u);               // nothing of ours left

    // The game had the model hidden itself (an event): only the shown bit is ours, the model bit stays off.
    BodyHide e;
    e.Hidden(0x10 | BodyHide::kShownBit);
    CHECK(e.Back() == BodyHide::kShownBit);

    // Solo, no form: never hidden, nothing set on leave.
    BodyHide n;
    CHECK(n.Back() == 0u);
}

namespace {
// Guest::Fetch32's default (fakes): one step, old word out, a word with nothing to change not written.
struct WordGuest final : CoopPuppet::Guest {
    std::uint32_t word = 0;
    int writes = 0;
    bool Read(std::uint64_t, void* out, std::size_t n) override {
        std::memcpy(out, &word, n);
        return true;
    }
    bool Write(std::uint64_t, const void* in, std::size_t n) override {
        std::memcpy(&word, in, n);
        ++writes;
        return true;
    }
};
}  // namespace

TEST_CASE("enemy forms: Guest::Fetch32 sets and clears in one step") {
    WordGuest g;
    g.word = 0x00810001;
    std::uint32_t before = 0;
    REQUIRE(g.Fetch32(0x4ac, 0, BodyHide::kBits, &before));
    CHECK(before == 0x00810001u);
    CHECK(g.word == 0x1u);
    REQUIRE(g.Fetch32(0x4ac, 0, BodyHide::kBits, &before));
    CHECK(g.writes == 1);  // nothing to change: not written
    REQUIRE(g.Fetch32(0x4ac, BodyHide::kModelVisibleBit, 0, nullptr));
    CHECK(g.word == (0x1u | BodyHide::kModelVisibleBit));
}

TEST_CASE("enemy forms: Link's sensor bodies no-hit by the game's own requester bits, ours only") {
    NoHit n;
    CHECK(n.Marked(0x100, 0));              // value was 0: the game's setter (body, 1) is called
    CHECK_FALSE(n.Marked(0x200, 0x2));      // the Life's invincibility (bit 1) already holds it: no call
    CHECK_FALSE(n.Marked(0x100, NoHit::kOurBit));  // next frame, already ours: no call, kept once
    CHECK(n.Count() == 2);
    CHECK(n.Ours(0x100));
    CHECK_FALSE(n.Ours(0x300));
    // Leaving: our bit was all that held 0x100: (body, 0); 0x200 still held by the game's bit 1: no call.
    CHECK(NoHit::Unmarked(NoHit::kOurBit));
    CHECK_FALSE(NoHit::Unmarked(NoHit::kOurBit | 0x2));
    CHECK_FALSE(NoHit::Unmarked(0x1));  // not ours (the game cleared nothing of ours): no call
    n.Reset();
    CHECK(n.Count() == 0);
    // Solo, no form: nothing marked, nothing to clear.
    NoHit s;
    CHECK(s.Count() == 0);
    CHECK_FALSE(s.Ours(0x100));
}

// P2 kinds (coop_enemy_forms_kinds.h, forms-kinds-342).
namespace {
const Kind& Row(std::string_view actor) {
    const Kind* k = KindOf(actor);
    REQUIRE(k != nullptr);
    return *k;
}
}  // namespace

TEST_CASE("enemy forms kinds: one row per kind, row 0 is P1's Stalchild, kForms the same rows") {
    REQUIRE(kKinds.size() == kForms.size());
    std::set<std::string> actors;
    for (std::size_t i = 0; i < kKinds.size(); ++i) {
        const Kind& k = kKinds[i];
        CHECK(kForms[i].enemy == k.enemy);
        CHECK(kForms[i].actor == k.actor);
        // CoopForm_<the enemy's name less Enemy_> (tools/puppet_pack/enemy_forms.py KINDS)
        REQUIRE(k.enemy.substr(0, 6) == "Enemy_");
        CHECK(k.actor == "CoopForm_" + std::string(k.enemy.substr(6)));
        CHECK(actors.insert(std::string(k.actor)).second);
        CHECK(k.attack != 0);
        CHECK(KindOf(k.actor) == &k);
        CHECK(FormActorFor(k.enemy, {std::string(k.actor)}) == k.actor);
    }
    CHECK(KindOf("CoopForm_Nothing") == nullptr);
    const Kind& s = kKinds[0];
    CHECK(s.actor == "CoopForm_Stalchild");
    CHECK(s.age == Age::child);
    CHECK(s.a_press == APress::hide);
    CHECK_FALSE(s.places);
    CHECK(Driver().kind().actor == "CoopForm_Stalchild");
    // Verbs (the game's enum, coop_enemy_forms_kinds.h top): each is one the enemy's own AI asks.
    CHECK(KindOf("CoopForm_Moblin_Club") == nullptr);  // none of its AI asks Walk or Run
    CHECK(s.run == verb::kRun);                         // P1 as shipped (enemy_forms.py P1_KEPT)
    CHECK(Row("CoopForm_Moblin").attack == 116);       // RushAttack
    CHECK(Row("CoopForm_Moblin").a_verb == 118);       // DodgeAttack
    CHECK(Row("CoopForm_Moblin").run == 0);            // no Run asked
    CHECK(Row("CoopForm_Stalfos").walk == verb::kRun);  // no Walk asked: the stick runs
    CHECK(Row("CoopForm_Stalfos").run == 0);
    CHECK(Row("CoopForm_Wolfos").run == verb::kRun);
    CHECK(Row("CoopForm_Stalfos").a_verb == 13);       // Jump
    CHECK(Row("CoopForm_Stalfos").r_verb == 9);        // BackStep
    CHECK(Row("CoopForm_Wolfos").a_verb == 13);        // Jump
    CHECK(Row("CoopForm_Wolfos").r_verb == 10);        // BackFlip
}

TEST_CASE("enemy forms kinds: the pack lists only the kinds it made") {
    const auto in = PackFormsIn(R"({"forms": [{"actor": "CoopForm_Stalfos", "from": "Enemy_Stalfos"}]})");
    CHECK(in == std::set<std::string>{"CoopForm_Stalfos"});
    CHECK(FormActorFor("Enemy_Stalfos", in) == std::string_view("CoopForm_Stalfos"));
    CHECK_FALSE(FormActorFor("Enemy_Wolfos", in));
    CHECK_FALSE(FormActorFor("Enemy_Stalchild", in));
}

TEST_CASE("enemy forms kinds: Stalfos: B attacks, A jumps, R steps back, each toward a place ahead") {
    const Kind& k = Row("CoopForm_Stalfos");
    Driver d(k);
    const std::array<float, 3> at{10, 1, 20};
    Pad p;
    // No walk yet, the stick let go: aimed along the camera's forward (face_yaw 0 = +Z).
    p.face_yaw = 0.0f;
    p.attack = true;
    auto m = d.Step(p, at, 0);
    REQUIRE(m);
    CHECK(m->verb == 112);
    REQUIRE(m->place);
    CHECK((*m->place)[0] == doctest::Approx(10));
    CHECK((*m->place)[1] == doctest::Approx(1));
    CHECK((*m->place)[2] == doctest::Approx(20 + k.reach_m));
    d.Answer(true, 0);
    p = Pad{};
    p.sink = true;
    CHECK_FALSE(d.Step(p, at, Driver::kMoveCapFrames - 1));  // the swing still plays
    m = d.Step(p, at, Driver::kMoveCapFrames);
    REQUIRE(m);
    CHECK(m->verb == 13);
    CHECK_FALSE(d.Sunk());
    REQUIRE(m->place);
    CHECK((*m->place)[2] == doctest::Approx(20));  // no yaw known (no face_yaw, no walk): its own place
    d.Answer(true, Driver::kMoveCapFrames);
    CHECK_FALSE(d.Sunk());  // A is a move for the Stalfos, never a sink
    p = Pad{};
    p.second = true;
    p.stick_x = 1;  // the stick out: aimed along it (+X with the camera at 0)
    m = d.Step(p, at, Driver::kMoveCapFrames + Driver::kMoveCapFrames);
    REQUIRE(m);
    CHECK(m->verb == 9);
    REQUIRE(m->place);
    CHECK((*m->place)[0] == doctest::Approx(10 + k.reach_m));
    d.Answer(true, Driver::kMoveCapFrames + Driver::kMoveCapFrames);
    p = Pad{};
    p.stick_y = 0.5f;
    const std::uint64_t t = Driver::kMoveCapFrames + Driver::kMoveCapFrames + Driver::kMoveCapFrames;
    CHECK_FALSE(d.Step(p, at, t - 1));
    m = d.Step(p, at, t);
    REQUIRE(m);
    CHECK(m->verb == verb::kRun);  // (the Stalfos' stick move)
}

TEST_CASE("enemy forms kinds: the last walk's way aims the next move, a busy move is asked again") {
    const Kind& k = Row("CoopForm_Wolfos");
    Driver d(k);
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.stick_x = 1;  // run to +X
    auto m = d.Step(p, at, 0);
    REQUIRE(m);
    CHECK(m->verb == verb::kRun);
    d.Answer(true, 0);
    p = Pad{};
    p.face_yaw = 0.0f;  // (the camera looks to +Z; the walk's way wins)
    p.second = true;
    m = d.Step(p, at, 16);
    REQUIRE(m);
    CHECK(m->verb == 10);  // BackFlip
    REQUIRE(m->place);
    CHECK((*m->place)[0] == doctest::Approx(k.reach_m));
    CHECK((*m->place)[2] == doctest::Approx(0).epsilon(1e-4));
    d.Answer(false, 16);  // busy
    p = Pad{};
    m = d.Step(p, at, 32);
    REQUIRE(m);
    CHECK(m->verb == 10);
    d.Answer(true, 32);
    // The same move again right after: start over.
    p.second = true;
    m = d.Step(p, at, 32 + Driver::kMoveCapFrames);
    REQUIRE(m);
    CHECK(m->verb == 10);
    CHECK(m->start_over);
}

TEST_CASE("enemy forms kinds: a kind without an R move ignores R, the Moblin's rush aims farther") {
    const Kind& club = Row("CoopForm_Stalfos");  // (aims at the default reach)
    Driver d(Row("CoopForm_Moblin"));
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.second = true;
    CHECK_FALSE(d.Step(p, at, 0));  // the Moblin has no R move; the stick let go, already waiting
    const Kind& spear = Row("CoopForm_Moblin");
    Driver e(spear);
    p = Pad{};
    p.attack = true;
    p.stick_y = 1;
    auto m = e.Step(p, at, 0);
    REQUIRE(m);
    CHECK(m->verb == 116);
    REQUIRE(m->place);
    CHECK((*m->place)[2] == doctest::Approx(spear.reach_m));
    CHECK(spear.reach_m > club.reach_m);
}

TEST_CASE("enemy forms kinds: adult Link may start a kind for any age, never the Stalchild") {
    StartWorld s;
    s.form_in_pack = true;
    s.link_life = 12;
    s.child = false;
    CHECK(CanStart(s) == NoStart::adult);
    s.adult_ok = Row("CoopForm_Stalfos").age == Age::any;
    CHECK(CanStart(s) == NoStart::none);
    CHECK(AgeFits(Row("CoopForm_Wolfos"), false));
    CHECK_FALSE(AgeFits(kKinds[0], false));
    CHECK(AgeFits(kKinds[0], true));
    ArmWorld a;
    a.form_in_pack = true;
    a.in_play = true;
    a.link_known = true;
    a.child = false;
    a.link_life = 12;
    CHECK_FALSE(DownArmed(a));
    a.adult_ok = true;
    CHECK(DownArmed(a));
    a.link_known = false;
    a.reading_adult = true;
    a.reading_life = 12;
    CHECK(DownArmed(a));
    a.adult_ok = false;
    CHECK_FALSE(DownArmed(a));
}

TEST_CASE("enemy forms kinds P4: each new kind maps only moves its own AI asks (coop_enemy_forms_kinds.h top)") {
    CHECK(kKinds.size() >= 10);  // (P5 adds rows after them)
    const Kind& dino = Row("CoopForm_Dinolfos");
    CHECK(dino.walk == verb::kWalk);
    CHECK(dino.run == verb::kRun);
    CHECK(dino.attack == 116);  // RushAttack (no BasicAttack asked)
    CHECK(dino.a_verb == 13);   // Jump
    CHECK(dino.r_verb == 9);    // BackStep
    const Kind& iron = Row("CoopForm_IronKnuckle_Black");
    CHECK(iron.run == verb::kRun);
    CHECK(iron.attack == verb::kBasicAttack);
    CHECK(iron.a_verb == 118);  // DodgeAttack
    CHECK(iron.r_verb == 0);
    CHECK(Row("CoopForm_TorchSlug").run == verb::kRun);
    for (const char* walker : {"CoopForm_LikeLike", "CoopForm_ReDead", "CoopForm_Gibdo"}) {
        CAPTURE(walker);
        const Kind& k = Row(walker);
        CHECK(k.walk == verb::kWalk);
        CHECK(k.run == 0);  // no Run asked: the stick walks at every length
        CHECK(k.attack == verb::kBasicAttack);
        CHECK(k.a_verb == 0);
        CHECK(k.r_verb == 0);
    }
    for (std::size_t i = 4; i < 10; ++i) {  // the P4 rows
        CAPTURE(kKinds[i].actor);
        CHECK(kKinds[i].age == Age::any);
        CHECK(kKinds[i].a_press == APress::move);
        CHECK(kKinds[i].places);
        CHECK(kKinds[i].camera_radius_m > 0);
    }
    CHECK(KindOf("CoopForm_Lizalfos") == nullptr);  // no game name label for the strip
}

TEST_CASE("enemy forms kinds P4: a walker with only B (ReDead) walks at a full push, ignores A and R") {
    const Kind& k = Row("CoopForm_ReDead");
    Driver d(k);
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.stick_y = 1;  // full push: still Walk (no Run)
    auto m = d.Step(p, at, 0);
    REQUIRE(m);
    CHECK(m->verb == verb::kWalk);
    d.Answer(true, 0);
    p = Pad{};
    p.sink = true;
    p.second = true;  // A and R: nothing; the stick let go: Wait
    m = d.Step(p, at, 16);
    REQUIRE(m);
    CHECK(m->verb == verb::kWait);
    d.Answer(true, 16);
    p = Pad{};
    p.attack = true;
    m = d.Step(p, at, 32);
    REQUIRE(m);
    CHECK(m->verb == verb::kBasicAttack);
    REQUIRE(m->place);
    CHECK((*m->place)[2] == doctest::Approx(k.reach_m));  // along the last walk (+Z)
    d.Answer(true, 32);
    CHECK_FALSE(d.Sunk());
}

TEST_CASE("enemy forms kinds P4: Iron Knuckle: A dodge-attacks, the swing holds the stick for its busy time") {
    const Kind& k = Row("CoopForm_IronKnuckle_Black");
    Driver d(k);
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.face_yaw = 0.0f;
    p.attack = true;
    auto m = d.Step(p, at, 0);
    REQUIRE(m);
    CHECK(m->verb == verb::kBasicAttack);
    d.Answer(true, 0);
    p = Pad{};
    p.stick_x = 1;
    CHECK_FALSE(d.Step(p, at, Driver::kMoveCapFrames - 1));
    p = Pad{};
    p.sink = true;
    m = d.Step(p, at, Driver::kMoveCapFrames);
    REQUIRE(m);
    CHECK(m->verb == 118);
    CHECK_FALSE(d.Sunk());
}

TEST_CASE("enemy forms: the fight brain verb is the game's enum number, set only after its own first (rc17f/rc17j)") {
    // The BSA keeps the game's BrainVerb enum number (LandBattle 12: every kind's brain root has that case,
    // enemy_forms.check_form); 860217336 is the bgyml's murmur3 of the name, which no brain root handles: forcing it
    // walked the selector's Alert child, a null node in a release game (the crash, own form and every copy).
    CHECK(kFightBrainVerb == 12);  // (coop_enemy_forms_game.h kDrivenBrainVerb is it: test_enemy_forms.py)
    // Its BSA at 0 (its brain root not walked yet): its own first set runs, ours waits.
    CHECK_FALSE(RefuseOwnBrainVerb(true, false, 0));
    CHECK_FALSE(SetDrivenBrainVerbNow(0));
    // In its own first verb (Wolfos: SpringOutAppear 56, Wait 1): ours is set; its own changes still run (the game's,
    // every one a case of its brain root).
    for (const std::int32_t own : {1, 16, 18, 44, 56, 62}) {
        CHECK(SetDrivenBrainVerbNow(own));
        CHECK_FALSE(RefuseOwnBrainVerb(true, false, own));
    }
    // In the fight verb: its own changes are refused, ours is not set again (re-pick, a late copy, a reload: each new
    // form or copy starts from its own BSA's verb again).
    CHECK(RefuseOwnBrainVerb(true, false, kFightBrainVerb));
    CHECK_FALSE(SetDrivenBrainVerbNow(kFightBrainVerb));
    // Our caller's own call and every other actor's: the game's.
    CHECK_FALSE(RefuseOwnBrainVerb(true, true, kFightBrainVerb));
    CHECK_FALSE(RefuseOwnBrainVerb(false, false, kFightBrainVerb));
}

TEST_CASE("enemy forms: the ask node is learnt only from an ask in the fight brain verb (rc17j)") {
    // rc17j: Wolfos' own first verb SpringOutAppear asked Appear 95 from its own container; that node was learnt as the
    // fight's. Only an ask made while the BSA is in the fight verb names the node our moves are asked with.
    CHECK(LearnsNodeIn(kFightBrainVerb));
    CHECK_FALSE(LearnsNodeIn(56));
    CHECK_FALSE(LearnsNodeIn(1));
    CHECK_FALSE(LearnsNodeIn(0));
    CHECK_FALSE(LearnsNodeIn(860217336));
    CHECK_FALSE(LearnsNodeIn(std::nullopt));  // (its brain verb not read)
}

TEST_CASE("enemy forms kinds P5: each new kind maps only moves its own AI asks (coop_enemy_forms_kinds.h top)") {
    REQUIRE(kKinds.size() >= 15);
    for (const char* iron : {"CoopForm_IronKnuckle_Silver", "CoopForm_IronKnuckle_White"}) {
        CAPTURE(iron);
        const Kind& k = Row(iron);
        const Kind& black = Row("CoopForm_IronKnuckle_Black");
        CHECK(k.walk == black.walk);
        CHECK(k.run == black.run);
        CHECK(k.attack == black.attack);
        CHECK(k.a_verb == 118);  // DodgeAttack
        CHECK(k.r_verb == 0);
    }
    const Kind& white = Row("CoopForm_Wolfos_White");
    CHECK(white.run == verb::kRun);
    CHECK(white.attack == verb::kBasicAttack);
    CHECK(white.a_verb == 13);   // Jump
    CHECK(white.r_verb == 10);   // BackFlip
    const Kind& dodongo = Row("CoopForm_Dodongo");
    CHECK(dodongo.walk == verb::kWalk);
    CHECK(dodongo.run == 0);       // no Run asked
    CHECK(dodongo.attack == verb::kBasicAttack);
    CHECK(dodongo.a_press == APress::move);
    CHECK(dodongo.a_verb == 117);  // SpinAttack
    const Kind& baby = Row("CoopForm_BabyDodongo");
    CHECK(baby.a_press == APress::hide);
    CHECK(baby.a_verb == 93);  // Dive
    CHECK(baby.a_back == verb::kAppear);
    for (std::size_t i = 10; i < 15; ++i) {
        CAPTURE(kKinds[i].actor);
        CHECK(kKinds[i].age == Age::any);
        CHECK(kKinds[i].places);
        CHECK(kKinds[i].camera_radius_m > 0);
    }
    for (const char* out : {"CoopForm_Stalfos_Weak", "CoopForm_Stalchild_Big", "CoopForm_Leever", "CoopForm_Leever_Big",
                            "CoopForm_Poe", "CoopForm_Biri"}) {
        CAPTURE(out);
        CHECK(KindOf(out) == nullptr);
    }
}

TEST_CASE("enemy forms kinds P5: Baby Dodongo dives on A and comes up with Appear") {
    const Kind& k = Row("CoopForm_BabyDodongo");
    Driver d(k);
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.sink = true;
    auto m = d.Step(p, at, 0);
    REQUIRE(m);
    CHECK(m->verb == 93);
    d.Answer(true, 0);
    CHECK(d.Sunk());
    m = d.Step(p, at, Driver::kMoveCapFrames);
    REQUIRE(m);
    CHECK(m->verb == verb::kAppear);
    d.Answer(true, Driver::kMoveCapFrames);
    CHECK_FALSE(d.Sunk());
}

TEST_CASE("enemy forms kinds P6: each new kind maps only moves its own AI asks (coop_enemy_forms_kinds.h top)") {
    CHECK(kKinds.size() >= 19);
    const Kind& freezard = Row("CoopForm_Freezard");
    CHECK(freezard.walk == verb::kRun);  // no Walk asked: the stick runs
    CHECK(freezard.run == 0);
    CHECK(freezard.attack == verb::kBasicAttack);
    CHECK(freezard.a_press == APress::hide);
    CHECK(freezard.a_verb == verb::kDisappear);
    CHECK(freezard.a_back == verb::kAppear);
    const Kind& liz = Row("CoopForm_MiddleBoss_Lizalfos");
    CHECK(liz.walk == verb::kWalk);
    CHECK(liz.run == verb::kRun);
    CHECK(liz.attack == verb::kBasicAttack);
    CHECK(liz.a_press == APress::move);
    CHECK(liz.a_verb == 13);  // Jump
    CHECK(liz.r_verb == 0);
    for (const char* tek : {"CoopForm_Tektite_Blue", "CoopForm_Tektite_Red"}) {
        CAPTURE(tek);
        const Kind& k = Row(tek);
        CHECK(k.walk == verb::kWalk);
        CHECK(k.run == verb::kRun);
        CHECK(k.attack == 13);  // Jump: no attack asked, B jumps
        CHECK(k.a_verb == 0);
        CHECK(k.r_verb == 0);
    }
    for (std::size_t i = 15; i < 19; ++i) {
        CAPTURE(kKinds[i].actor);
        CHECK(kKinds[i].age == Age::any);
        CHECK(kKinds[i].places);
        CHECK(kKinds[i].camera_radius_m > 0);
    }
    for (const char* out : {"CoopForm_Lizalfos", "CoopForm_Freezard_Fixed"}) {
        CAPTURE(out);
        CHECK(KindOf(out) == nullptr);
    }
}

TEST_CASE("enemy forms kinds P6: a Tektite jumps on B toward a place ahead, A and R do nothing") {
    const Kind& k = Row("CoopForm_Tektite_Blue");
    Driver d(k);
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.sink = true;
    p.second = true;
    auto m = d.Step(p, at, 0);
    CHECK_FALSE(m);  // A and R map nothing (standing: no Wait asked again)
    p = Pad{};
    p.attack = true;
    m = d.Step(p, at, 100);
    REQUIRE(m);
    CHECK(m->verb == 13);
    CHECK(m->place);
    d.Answer(true, 100);
    p = Pad{};
    CHECK_FALSE(d.Step(p, at, 100 + Driver::kMoveCapFrames - 1));  // the jump still plays
    m = d.Step(p, at, 100 + Driver::kMoveCapFrames);
    REQUIRE(m);
    CHECK(m->verb == verb::kWait);  // then it stands
}

TEST_CASE("enemy forms kinds P6: Freezard sinks on A and comes up with Appear") {
    const Kind& k = Row("CoopForm_Freezard");
    Driver d(k);
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.sink = true;
    auto m = d.Step(p, at, 0);
    REQUIRE(m);
    CHECK(m->verb == verb::kDisappear);
    d.Answer(true, 0);
    CHECK(d.Sunk());
    m = d.Step(p, at, Driver::kMoveCapFrames);
    REQUIRE(m);
    CHECK(m->verb == verb::kAppear);
    d.Answer(true, Driver::kMoveCapFrames);
    CHECK_FALSE(d.Sunk());
}

TEST_CASE("enemy forms kinds P7: Big Octo maps only moves its own AI asks (coop_enemy_forms_kinds.h top)") {
    CHECK(kKinds.size() == 20);
    const Kind& octo = Row("CoopForm_MiddleBoss_BigOcto");
    CHECK(octo.walk == verb::kWalk);
    CHECK(octo.run == 0);  // no Run asked: the stick walks
    CHECK(octo.attack == 117);  // SpinAttack
    CHECK(octo.a_press == APress::move);
    CHECK(octo.a_verb == 13);  // Jump
    CHECK(octo.r_verb == 0);
    CHECK(octo.age == Age::any);
    CHECK(octo.places);
    CHECK(octo.camera_radius_m > 0);
    // Left out: their AI starts an event or writes GameData (enemy_forms.py FORM_REFUSED_NODES), or the reasons at
    // the top of coop_enemy_forms_kinds.h.
    for (const char* out : {"CoopForm_MiddleBoss_IronKnuckle_Nabooru", "CoopForm_MiddleBoss_GerudoThief",
                            "CoopForm_Leever_Big", "CoopForm_MiddleBoss_DarkLink", "CoopForm_MiddleBoss_FlareDancer",
                            "CoopForm_MiddleBoss_Poe_Meg", "CoopForm_Poe", "CoopForm_Keese", "CoopForm_Stinger"}) {
        CAPTURE(out);
        CHECK(KindOf(out) == nullptr);
    }
}

TEST_CASE("enemy forms kinds P7: Big Octo walks at a full push, stops with Wait, spins on B") {
    const Kind& k = Row("CoopForm_MiddleBoss_BigOcto");
    Driver d(k);
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.stick_y = 1.0f;  // a full push: walk (no Run asked)
    auto m = d.Step(p, at, 0);
    REQUIRE(m);
    CHECK(m->verb == verb::kWalk);
    d.Answer(true, 0);
    p = Pad{};
    m = d.Step(p, at, 10);
    REQUIRE(m);
    CHECK(m->verb == verb::kWait);
    p.attack = true;
    d.Answer(true, 10);
    m = d.Step(p, at, 20);
    REQUIRE(m);
    CHECK(m->verb == 117);  // B spins
    CHECK(m->place);
}

// design-forms-control-452 P2: the game ends a move (the main slot's verb), counted in frames.
namespace {
Slot In(std::int32_t v, bool world = false) { return Slot{v, world}; }
}  // namespace

TEST_CASE("enemy forms P2: a move plays until the game moves the slot on, then the stick walks") {
    Driver d(Row("CoopForm_Wolfos"));
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.attack = true;
    p.stick_y = 0.5f;
    auto m = d.Step(p, at, 0, In(verb::kWait));
    REQUIRE(m);
    CHECK(m->verb == verb::kBasicAttack);
    d.Answer(true, 0);
    p.attack = false;
    for (std::uint64_t f = 1; f <= 100; ++f) {
        CHECK_FALSE(d.Step(p, at, f, In(verb::kBasicAttack)));  // the stick held: nothing asked while it plays
    }
    CHECK(d.Playing());
    m = d.Step(p, at, 101, In(verb::kWait));  // the game moved on
    REQUIRE(m);
    CHECK(m->verb == verb::kWalk);
    const auto e = d.TakeEnded();
    REQUIRE(e);
    CHECK(e->verb == verb::kBasicAttack);
    CHECK(e->frames == 101);
    CHECK(e->by == verb::kWait);
    CHECK_FALSE(d.TakeEnded());
}

TEST_CASE("enemy forms P2: a move the slot never ends is over at the cap") {
    Driver d(Row("CoopForm_Wolfos"));
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.attack = true;
    REQUIRE(d.Step(p, at, 0, In(verb::kWait)));
    d.Answer(true, 0);
    p.attack = false;
    p.stick_y = 0.5f;
    CHECK_FALSE(d.Step(p, at, Driver::kMoveCapFrames - 1, In(verb::kBasicAttack)));
    auto m = d.Step(p, at, Driver::kMoveCapFrames, In(verb::kBasicAttack));
    REQUIRE(m);
    CHECK(m->verb == verb::kWalk);
    const auto e = d.TakeEnded();
    REQUIRE(e);
    CHECK_FALSE(e->by);
    CHECK(e->seen);
    // Not yet in the slot on the frames after the ask (the game takes it at its next update): still playing.
    Driver q(Row("CoopForm_Wolfos"));
    p = Pad{};
    p.attack = true;
    REQUIRE(q.Step(p, at, 0, In(verb::kWait)));
    q.Answer(true, 0);
    p.attack = false;
    CHECK_FALSE(q.Step(p, at, 1, In(verb::kWait)));
    CHECK(q.Playing());
}

TEST_CASE("enemy forms P2: a hit reaction plays whole, nothing asked until it leaves") {
    Driver d(Row("CoopForm_Wolfos"));
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.attack = true;
    REQUIRE(d.Step(p, at, 0, In(verb::kWait)));
    d.Answer(true, 0);
    p.attack = false;
    p.stick_y = 1;
    CHECK_FALSE(d.Step(p, at, 1, In(verb::kBasicAttack)));
    CHECK_FALSE(d.Step(p, at, 2, In(verb::kInterruptSmallHit, true)));  // cut by a hit: the move is over ...
    CHECK_FALSE(d.Playing());
    for (std::uint64_t f = 3; f < 40; ++f) {
        CHECK_FALSE(d.Step(p, at, f, In(verb::kInterruptSmallHit, true)));  // ... and the reaction plays whole
    }
    auto m = d.Step(p, at, 40, In(verb::kWait));
    REQUIRE(m);
    CHECK(m->verb == verb::kRun);
}

TEST_CASE("enemy forms P2: a press near a move's end plays next, an early one is dropped") {
    Driver d(Row("CoopForm_Wolfos"));
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.attack = true;
    REQUIRE(d.Step(p, at, 0, In(verb::kWait)));
    d.Answer(true, 0);
    p.attack = false;
    for (std::uint64_t f = 1; f < 90; ++f) {
        d.Step(p, at, f, In(verb::kBasicAttack));
    }
    p.attack = true;  // pressed at frame 90 of a 100-frame swing
    CHECK_FALSE(d.Step(p, at, 90, In(verb::kBasicAttack)));
    p.attack = false;
    for (std::uint64_t f = 91; f <= 100; ++f) {
        CHECK_FALSE(d.Step(p, at, f, In(verb::kBasicAttack)));
    }
    auto m = d.Step(p, at, 101, In(verb::kWait));
    REQUIRE(m);
    CHECK(m->verb == verb::kBasicAttack);
    CHECK(m->start_over);
    d.Answer(true, 101);
    // Pressed at frame 10 of the next one: too old at its end, dropped; the stick free and the slot waiting: no ask.
    p.attack = true;
    CHECK_FALSE(d.Step(p, at, 111, In(verb::kBasicAttack)));
    p.attack = false;
    for (std::uint64_t f = 112; f <= 200; ++f) {
        CHECK_FALSE(d.Step(p, at, f, In(verb::kBasicAttack)));
    }
    CHECK_FALSE(d.Step(p, at, 201, In(verb::kWait)));
    CHECK_FALSE(d.Playing());
    CHECK_FALSE(d.Step(p, at, 202, In(verb::kWait)));
    // The slot still walking with the stick free: Wait asked.
    CHECK(d.Step(p, at, 203, In(verb::kWalk)));
}

TEST_CASE("enemy forms P2: a do-action prompt ends the form only with A") {
    World w;
    w.do_action = action::kTalk;
    CHECK(LeaveFor(w) == Leave::none);  // walking past Market people: you stay the enemy
    w.a_pressed = true;
    CHECK(LeaveFor(w) == Leave::do_action);
    w.do_action = action::kNone;
    CHECK(LeaveFor(w) == Leave::none);  // A with no prompt: the form's own A move
}

// design-forms-control-452 P3 (row 456): ZL is Link's, moves aim at his lock-on target.
TEST_CASE("enemy forms P3: in a form Link keeps ZL, the pause buttons and the camera stick only") {
    namespace gp = CoopEnemyFormsGame::pad;
    CHECK(gp::zl == (1ull << 8));  // hookshot/src/coop_pause_tab.h kPadZL
    const std::uint64_t all = gp::a | gp::b | gp::y | gp::r | gp::zl | gp::plus | gp::minus | gp::down |
                              gp::stick_l_dirs | gp::stick_r_dirs;
    CHECK(gp::LinkInForm(all) == (gp::zl | gp::plus | gp::minus | gp::stick_r_dirs));
    CHECK(gp::LinkInForm(gp::a | gp::b | gp::r) == 0);
}

TEST_CASE("enemy forms P3: a lock-on target is where the move goes, before the stick") {
    Driver d(Row("CoopForm_Wolfos"));
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.attack = true;
    p.stick_x = 1;  // the stick points +X ...
    p.lock_at = std::array<float, 3>{-3, 0, 7};  // ... the target is elsewhere: it wins
    auto m = d.Step(p, at, 0);
    REQUIRE(m);
    REQUIRE(m->place);
    CHECK(*m->place == std::array<float, 3>{-3, 0, 7});
    // No lock: the stick as before.
    Driver e(Row("CoopForm_Wolfos"));
    p.lock_at.reset();
    m = e.Step(p, at, 0);
    REQUIRE(m);
    CHECK((*m->place)[0] == doctest::Approx(Row("CoopForm_Wolfos").reach_m));
    // A kind asked with no place (P1's Stalchild) stays so.
    Driver s;
    p.lock_at = std::array<float, 3>{1, 2, 3};
    m = s.Step(p, at, 0);
    REQUIRE(m);
    CHECK_FALSE(m->place);
}

// design-forms-control-452 P4: a form made asks its kind's Appear first, and it plays whole.
TEST_CASE("enemy forms P4: the first ask of a made form is its Appear, then the pad") {
    const Kind& k = Row("CoopForm_Wolfos");
    REQUIRE(k.appear == verb::kAppear);
    Driver d(k);
    d.Start();
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.stick_y = 1;
    auto m = d.Step(p, at, 0, Slot{verb::kWait, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kAppear);
    d.Answer(false, 0);  // busy: asked again
    m = d.Step(p, at, 1, Slot{verb::kWait, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kAppear);
    d.Answer(true, 1);
    CHECK_FALSE(d.Step(p, at, 2, Slot{verb::kAppear, false}));  // it plays
    m = d.Step(p, at, 30, Slot{verb::kWait, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kRun);
    // A kind without Appear asks the pad's move at once.
    Driver r(Row("CoopForm_ReDead"));
    r.Start();
    m = r.Step(p, at, 0, Slot{verb::kWait, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kWalk);
    // Every kind's Appear is 95 or nothing.
    for (const Kind& each : kKinds) {
        CHECK((each.appear == 0 || each.appear == verb::kAppear));
    }
}

TEST_CASE("enemy forms P4: leaving, the Session stops wanting the form in the same Step") {
    Session s;
    Session::In i;
    i.start.form_in_pack = true;
    i.start.link_life = 12;
    i.link_known = true;
    i.toggle = true;
    REQUIRE(s.Step(i, 0).want);
    i.toggle = false;
    i.form_live = i.node = true;
    REQUIRE(s.Step(i, 10).want);
    i.toggle = true;  // the hold again
    const auto out = s.Step(i, 20);
    CHECK(out.left == Leave::button);
    CHECK_FALSE(out.want);  // the form is deleted the frame Link is given back (the Anchor's Show, Begin(form 0))
}

TEST_CASE("enemy forms P4: a refused Appear is dropped, the next Step follows the pad") {
    Driver d(Row("CoopForm_Wolfos"));
    d.Start();
    const std::array<float, 3> at{0, 0, 0};
    Pad p;
    p.stick_y = 1;
    auto m = d.Step(p, at, 0, Slot{verb::kWait, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kAppear);
    d.Refused();  // the game refused it (not busy)
    m = d.Step(p, at, 1, Slot{verb::kWait, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kRun);
    CHECK_FALSE(d.Playing());
    // A refused attack is not asked again either.
    Driver e(Row("CoopForm_Wolfos"));
    Pad q;
    q.attack = true;
    REQUIRE(e.Step(q, at, 0, Slot{verb::kWait, false}));
    e.Refused();
    q.attack = false;
    CHECK_FALSE(e.Step(q, at, 1, Slot{verb::kWait, false}));
}
