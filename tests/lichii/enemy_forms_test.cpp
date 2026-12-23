// Tests for enemy forms' pure part (lichii/hook/coop_enemy_forms.cpp, row 342).
#include <doctest/doctest.h>
#include "coop_test_paths.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <tuple>
#include <ostream>
#include <set>
#include <string>
#include <vector>

#include "coop_enemy_forms.h"
#include "coop_enemy_forms_game.h"
#include "coop_form_swap_effect.h"
#include "coop_puppet.h"

using namespace CoopEnemyForms;

TEST_CASE("enemy forms: out of 0.13.0, no variable turns them on (forms-off-0131)") {
    // The default build (no -DCOOP_ENEMY_FORMS_BUILT=ON, as the tests and every normal kit are built) has no forms.
    static_assert(kBuilt == (COOP_ENEMY_FORMS_BUILT != 0));
#if !COOP_ENEMY_FORMS_BUILT
    static_assert(!kBuilt, "enemy forms are out of 0.13.0 (owner 2026-12-01); the row 342 redo's P-ON turns this on");
    CHECK_FALSE(SwitchOn(nullptr, true));
    CHECK_FALSE(SwitchOn("", true));
    CHECK_FALSE(SwitchOn("1", true));
    CHECK_FALSE(SwitchOn("on", true));
#endif
    CHECK_FALSE(SwitchOn("0", true));
}

TEST_CASE("enemy forms: a Heroes vs Villains possession's form runs with Enemy forms off (fix-hv-forms)") {
    // Lane NEXT150: the switch off (the default), the Villain's take was granted and the enemy hidden, but the form
    // engine's frame went by the switch alone, so StartFor's ask was never seen and the enemy was put back after 5 s.
    CHECK(FormRuns(false, true, true));                         // the take's form, the switch off
    CHECK(FormRuns(SwitchOn(nullptr, false, true), true, true));  // (the switch as the default leaves it)
    CHECK(FormRuns(true, false, true));                          // the player's own forms: the switch
    CHECK_FALSE(FormRuns(false, false, true));                   // off and no possession: nothing runs
    CHECK_FALSE(FormRuns(true, true, false));                    // not built: never
}

TEST_CASE("enemy forms: when built, OFF by default, the Mods tab's Enemy forms turns them on (forms-default-off-0140)") {
    // The tab's value (default off; in co-op the host's) decides when the variable is unset, empty or anything else.
    CHECK_FALSE(SwitchOn(nullptr, false, true));
    CHECK_FALSE(SwitchOn("", false, true));
    CHECK_FALSE(SwitchOn("yes", false, true));
    CHECK(SwitchOn(nullptr, true, true));
    CHECK(SwitchOn("", true, true));
    // LICHII_COOP_ENEMY_FORMS over it (lanes and tests): "0" off, "1" / "on" on.
    CHECK_FALSE(SwitchOn("0", true, true));
    CHECK(SwitchOn("1", false, true));
    CHECK(SwitchOn("on", false, true));
    // Not built: never.
    CHECK_FALSE(SwitchOn("1", true, false));
    // The module's value, off until it is set (the emulator's own runs: off unless the variable says "1").
    CHECK_FALSE(TabSwitch());
    SetTabSwitch(true);
    CHECK(TabSwitch());
    SetTabSwitch(false);
    CHECK_FALSE(TabSwitch());
    // design-form-kill-gate-on-0143: Unlock forms, By kills until the module sets it (phase 3 default)
    CHECK_FALSE(AllOpenTab());
    SetAllOpen(true);
    CHECK(AllOpenTab());
    SetAllOpen(false);
    CHECK_FALSE(AllOpenTab());
}

TEST_CASE("enemy forms: switched off with a form on, the form ends back to Link (Leave::switch_off)") {
    World w;
    w.switch_on = false;
    w.toggle = true;  // (whatever else this frame has: the switch comes first)
    CHECK(LeaveFor(w) == Leave::switch_off);
    CHECK(LeaveName(Leave::switch_off) == "forms turned off");
    Session s;
    Session::In in;
    in.toggle = true;
    in.link_known = true;
    in.start.switch_on = false;   // off: the hold starts nothing
    CHECK(s.Step(in, 0).refused == NoStart::switch_off);
    CHECK_FALSE(s.On());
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

TEST_CASE("enemy forms: carry-form: a form hides Link's action prompt but where A sends back to Link") {
    CHECK_FALSE(HidesPrompt(false, action::kNone));
    CHECK_FALSE(HidesPrompt(false, 3));
    CHECK_FALSE(HidesPrompt(false, action::kOpenDoor));
    CHECK(HidesPrompt(true, action::kNone));
    CHECK(HidesPrompt(true, 3));  // Lift: the carry prompt (owner 12-04)
    for (std::uint32_t a : {action::kTalk, action::kOpenDoor, action::kOpenShutter, action::kCrawl,
                            action::kOpenForEvent, action::kTalkOnRide, action::kClimb, action::kOpen}) {
        CHECK(SendsBackToLink(a));
        CHECK_FALSE(HidesPrompt(true, a));
    }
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

TEST_CASE("enemy forms: the forms button held half a second toggles once a hold") {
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
    // design-form-damage D1: the form's own death: nothing of the player's ends it before its end; then form_dead.
    w = World{};
    w.form_died = true;
    w.toggle = true;
    w.do_action = action::kOpenDoor;
    w.a_pressed = true;
    CHECK(LeaveFor(w) == Leave::none);  // the death plays (no button, no door, no talk)
    w.form_die_done = true;
    CHECK(LeaveFor(w) == Leave::form_dead);
    w = World{};
    w.form_died = true;
    w.form_live = false;  // the actor went after its death
    CHECK(LeaveFor(w) == Leave::form_dead);
    for (int k = 0; k < 3; ++k) {
        w = World{};
        w.form_died = true;
        if (k == 0) w.void_out = true;
        if (k == 1) w.scene_changed = true;
        if (k == 2) w.event = true;
        CHECK(LeaveFor(w) == Leave::form_dead);  // the death cannot finish there: still the form's death
    }
    w = World{};
    w.form_died = true;
    w.link_life = 0;
    CHECK(LeaveFor(w) == Leave::link_dead);  // Link's own death first
    w.link_life.reset();
    w.switch_on = false;
    CHECK(LeaveFor(w) == Leave::switch_off);
    for (Leave l : {Leave::none, Leave::button, Leave::link_dead, Leave::form_gone, Leave::do_action, Leave::event,
                    Leave::scene, Leave::void_out, Leave::switch_off, Leave::form_dead}) {
        CHECK(LeaveName(l) != "?");
    }
}

TEST_CASE("enemy forms: a form starts only from plain play, as a child, with the pack's actor") {
    StartWorld s;
    s.form_in_pack = true;
    s.link_life = 12;
    CHECK(CanStart(s) == NoStart::none);
    auto t = s;
    t.link_life = 0;  // Heroes vs Villains: a possession goes by no heart of Link's
    t.downed = true;
    CHECK(CanStart(t) != NoStart::none);
    PossessionWorld(t);
    CHECK(CanStart(t) == NoStart::none);
    t = s;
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
    t.link = LinkAt::air;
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
    // carry-form: no form while carried or holding something; dead still wins
    t = s;
    t.carried = true;
    CHECK(CanStart(t) == NoStart::carried);
    t = s;
    t.lifting = true;
    CHECK(CanStart(t) == NoStart::carrying);
    t.carried = true;
    CHECK(CanStart(t) == NoStart::carried);
    t.link_life = 0;
    CHECK(CanStart(t) == NoStart::dead);
    t = s;
    t.lifting = true;
    t.link_life.reset();
    CHECK(CanStart(t) == NoStart::dead);
    // design-form-grab phase 1 (n4): a held Link (riding a grab, not a horse) cannot swap; dead and carried still win
    t = s;
    t.held_riding = true;
    CHECK(CanStart(t) == NoStart::held);
    t.lifting = true;
    CHECK(CanStart(t) == NoStart::held);
    t.carried = true;
    CHECK(CanStart(t) == NoStart::carried);
    t.link_life = 0;
    CHECK(CanStart(t) == NoStart::dead);
    // design-pvp-nut-stun S2: no form while a PvP stun holds our Link; dead and carried still win
    t = s;
    t.stunned = true;
    CHECK(CanStart(t) == NoStart::stunned);
    t.carried = true;
    CHECK(CanStart(t) == NoStart::carried);
    t = s;
    t.stunned = true;
    t.link_life = 0;
    CHECK(CanStart(t) == NoStart::dead);
    t = s;
    t.stunned = false;
    CHECK(CanStart(t) == NoStart::none);
    // fix-form-held-pack-0141 (row 576): the module holds the form's actor this run: no swap; pack and kills first
    t = s;
    t.pack_held = true;
    CHECK(CanStart(t) == NoStart::pack_held);
    t.killed = false;
    CHECK(CanStart(t) == NoStart::not_killed);
    t.form_in_pack = false;
    CHECK(CanStart(t) == NoStart::not_in_pack);
    t = s;
    t.pack_held = true;
    t.event = true;  // (held wins over a passing state: the hold lasts the run)
    CHECK(CanStart(t) == NoStart::pack_held);
    for (NoStart n : {NoStart::none, NoStart::switch_off, NoStart::not_in_pack, NoStart::not_killed, NoStart::event,
                      NoStart::menu, NoStart::in_air, NoStart::adult, NoStart::dead, NoStart::carrying,
                      NoStart::carried, NoStart::held, NoStart::stunned, NoStart::downed, NoStart::pack_held,
                      NoStart::swimming, NoStart::climbing, NoStart::crawling, NoStart::riding, NoStart::busy}) {
        CHECK(NoStartName(n) != "?");
        // fix-form-refused-pick-silent-0153: each has its chat line, but none and the hold (its own line)
        CHECK(NoStartSays(n).empty() == (n == NoStart::none || n == NoStart::pack_held));
    }
    CHECK(NoStartSays(NoStart::carrying) == "You can't change form while you hold something.");
    CHECK(NoStartName(NoStart::held) == "held by an enemy (riding its grab)");
    CHECK(NoStartName(NoStart::carrying) == "holding something");
    CHECK(NoStartName(NoStart::carried) == "being carried");
}

TEST_CASE("design-form-start-link-states-0153: a form starts from plain ground play only, by Link's main verb") {
    struct Row { LinkAt at; NoStart why; std::vector<std::int32_t> verbs; };
    const std::vector<Row> rows = {
        {LinkAt::ride, NoStart::riding, {24, 27, 28}},
        {LinkAt::climb, NoStart::climbing, {25, 29, 68, 70, 71}},
        {LinkAt::crawl, NoStart::crawling, {234}},
        {LinkAt::swim, NoStart::swimming, {18, 84}},
        {LinkAt::air, NoStart::in_air, {13, 33, 34, 35, 36, 82, 114}},
        {LinkAt::busy, NoStart::busy, {5, 52, 105, 121, 156, 159, 175, 220, 235, 238, 243, 244, 245, 247, 258}},
    };
    StartWorld s;
    s.form_in_pack = true;
    s.link_life = 12;
    std::set<std::int32_t> refused;
    for (const Row& r : rows) {
        for (const std::int32_t v : r.verbs) {
            CAPTURE(v);
            CHECK(LinkStateOf(v) == r.at);
            StartWorld t = s;
            t.link = LinkStateOf(v);
            CHECK(CanStart(t) == r.why);
            refused.insert(v);
        }
    }
    // A deny list: every other verb (Wait 40, Walk 1, the lock-on, the shield 12, a roll, the sword, ...) and an unread
    // one start as before.
    for (std::int32_t v = -1; v < 400; ++v) {
        CAPTURE(v);
        CHECK((LinkStateOf(v) == LinkAt::ground) == !refused.contains(v));
    }
    CHECK(LinkStateOf(std::nullopt) == LinkAt::ground);
    // The Rider on a horse is a ride whatever the verb reads.
    StartWorld t = s;
    t.riding_horse = true;
    CHECK(CanStart(t) == NoStart::riding);
    t.link = LinkAt::busy;
    CHECK(CanStart(t) == NoStart::riding);
    // The order: every earlier reason wins over Link's state, and his state over the age.
    t = s;
    t.link = LinkAt::swim;
    t.child = false;
    CHECK(CanStart(t) == NoStart::swimming);
    t.menu = true;
    CHECK(CanStart(t) == NoStart::menu);
    t.event = true;
    CHECK(CanStart(t) == NoStart::event);
    t.lifting = true;
    CHECK(CanStart(t) == NoStart::carrying);
    t.stunned = true;
    CHECK(CanStart(t) == NoStart::stunned);
    t.held_riding = true;
    CHECK(CanStart(t) == NoStart::held);
    t.carried = true;
    CHECK(CanStart(t) == NoStart::carried);
    t.downed = true;
    CHECK(CanStart(t) == NoStart::downed);
    t.link_life = 0;
    CHECK(CanStart(t) == NoStart::dead);
    // Each has its own chat line.
    std::set<std::string_view> said;
    for (const Row& r : rows) {
        said.insert(NoStartSays(r.why));
    }
    CHECK(said.size() == rows.size());
    CHECK(NoStartSays(NoStart::swimming) == "You can't change form while you swim.");
    CHECK(NoStartName(NoStart::riding) == "riding");
    // As Link the Session refuses the press and stays off; the same press on the ground starts.
    Session session;
    Session::In i;
    i.link_known = true;
    i.toggle = true;
    i.start = s;
    i.start.link = LinkAt::climb;
    CHECK(session.Step(i, 0).refused == NoStart::climbing);
    CHECK_FALSE(session.On());
    i.start.link = LinkAt::ground;
    CHECK(session.Step(i, 10).want);
}

TEST_CASE("enemy forms: the forms button (left stick in): an armed press is kept from the game, a hold toggles once") {
    StickButton b;
    // A short tap: kept from the game while held (no game action reads it in free play), nothing after the let go.
    auto o = b.Step(true, 0);
    CHECK_FALSE(o.to_game);
    CHECK_FALSE(o.toggle);
    CHECK_FALSE(b.Step(true, 100).to_game);
    o = b.Step(false, 116);
    CHECK_FALSE(o.to_game);
    CHECK_FALSE(o.toggle);
    // A hold: one toggle once it lasts kHoldMs, never the game's.
    int toggles = 0;
    for (std::uint64_t t = 2000; t <= 3000; t += 16) {
        o = b.Step(true, t);
        toggles += o.toggle;
        CHECK_FALSE(o.to_game);
        if (o.toggle) {
            CHECK(t >= 2000 + HoldToggle::kHoldMs);
            CHECK(t < 2000 + HoldToggle::kHoldMs + 16);
        }
    }
    CHECK(toggles == 1);
    for (std::uint64_t t = 3016; t <= 3200; t += 16) {
        o = b.Step(false, t);
        CHECK_FALSE(o.to_game);
        CHECK_FALSE(o.toggle);
    }
    // The next hold toggles again.
    toggles = 0;
    for (std::uint64_t t = 4000; t <= 4600; t += 16) {
        toggles += b.Step(true, t).toggle;
    }
    CHECK(toggles == 1);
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
        Session s;  // design-form-damage D1: the form died; its death plays, then form_dead once
        Session::In i = PlainIn();
        i.toggle = true;
        REQUIRE(s.Step(i, 0).want);
        i.toggle = false;
        i.form_live = i.node = true;
        REQUIRE(s.Step(i, 10).want);
        i.form_died = true;
        i.toggle = true;  // a hold during the death: ignored
        auto o = s.Step(i, 20);
        CHECK(o.want);
        CHECK(o.left == Leave::none);
        i.toggle = false;
        i.form_die_done = true;
        CHECK(s.Step(i, 30).left == Leave::form_dead);
        CHECK_FALSE(s.On());
        CHECK(s.Step(i, 40).left == Leave::none);  // once (off: nothing more)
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
    {
        Session s;  // carry-form: holding something / being carried refuses a toggle, the form stays off
        Session::In i = PlainIn();
        i.toggle = true;
        i.start.lifting = true;
        auto o = s.Step(i, 0);
        CHECK_FALSE(o.want);
        CHECK(o.refused == NoStart::carrying);
        CHECK_FALSE(s.On());
        i = PlainIn();
        i.toggle = true;
        i.start.carried = true;
        o = s.Step(i, 0);
        CHECK_FALSE(o.want);
        CHECK(o.refused == NoStart::carried);
        CHECK_FALSE(s.On());
        i = PlainIn();  // design-pvp-nut-stun S2: a stunned Link's forms button starts no form
        i.toggle = true;
        i.start.stunned = true;
        o = s.Step(i, 0);
        CHECK_FALSE(o.want);
        CHECK(o.refused == NoStart::stunned);
        CHECK_FALSE(s.On());
    }
    {
        Session s;  // fix-form-held-pack-0141 (row 576): a held actor starts no form: no making, no 4 s, no not_made
        Session::In i = PlainIn();
        i.toggle = true;
        i.start.pack_held = true;
        auto o = s.Step(i, 0);
        CHECK_FALSE(o.want);
        CHECK(o.refused == NoStart::pack_held);
        CHECK_FALSE(s.On());
        i.toggle = false;
        o = s.Step(i, Session::kMakeMs + 1);
        CHECK(o.left == Leave::none);  // (never started: nothing to leave)
        i = PlainIn();
        i.toggle = true;  // the hold gone (a restart): the same press starts it
        CHECK(s.Step(i, Session::kMakeMs + 2).want);
        CHECK(s.On());
    }
}

TEST_CASE("enemy forms: the stick press is the game's as it comes while unarmed (an event's held press), held too") {
    StickButton b;
    for (std::uint64_t t = 0; t <= 2000; t += 16) {
        const auto o = b.Step(true, t, false);
        CHECK(o.to_game);
        CHECK_FALSE(o.toggle);
    }
    CHECK_FALSE(b.Step(false, 2016, false).to_game);
    // A hold that began unarmed stays the game's when armed meanwhile, no toggle, nothing at its release.
    StickButton c;
    CHECK(c.Step(true, 0, false).to_game);
    int toggles = 0;
    for (std::uint64_t t = 16; t <= 1500; t += 16) {
        const auto o = c.Step(true, t, true);
        CHECK(o.to_game);
        toggles += o.toggle;
    }
    CHECK(toggles == 0);
    CHECK_FALSE(c.Step(false, 1516, true).to_game);
    // Then a hold that starts armed toggles as usual.
    for (std::uint64_t t = 2000; t <= 2600; t += 16) {
        toggles += c.Step(true, t, true).toggle;
    }
    CHECK(toggles == 1);
    CHECK_FALSE(c.Step(false, 2616, true).to_game);
    // B0: a hold begun armed stays kept from the game when arming ends under it (an event would hide its text box),
    // and is never a toggle when armed again.
    StickButton d;
    CHECK_FALSE(d.Step(true, 0, true).to_game);
    toggles = 0;
    for (std::uint64_t t = 16; t <= 1000; t += 16) {
        const auto o = d.Step(true, t, t < 200 || t > 600);
        CHECK_FALSE(o.to_game);
        toggles += o.toggle;
    }
    CHECK(toggles == 0);
    CHECK_FALSE(d.Step(false, 1016, false).to_game);
    CHECK(d.Step(true, 1100, false).to_game);  // (a new unarmed press: the game's)
}

TEST_CASE("enemy forms: R3 on the fallback: the right stick in before the toggle makes the hold the game's") {
    StickButton b;
    CHECK_FALSE(b.Step(true, 0, true).to_game);
    int toggles = 0;
    auto o = b.Step(true, 200, true, true);  // (both sticks in: OOTRR's Spawn enemies chord)
    CHECK(o.to_game);
    for (std::uint64_t t = 216; t <= 1500; t += 16) {
        o = b.Step(true, t, true, t < 400);  // (the right stick let go, the left one still in)
        CHECK(o.to_game);
        toggles += o.toggle;
    }
    CHECK(toggles == 0);
    CHECK_FALSE(b.Step(false, 1516, true).to_game);
    // The next hold toggles; the right stick pressed after the toggle changes nothing.
    for (std::uint64_t t = 2000; t <= 2600; t += 16) {
        toggles += b.Step(true, t, true).toggle;
    }
    CHECK(toggles == 1);
    o = b.Step(true, 2616, true, true);
    CHECK_FALSE(o.to_game);
    CHECK_FALSE(o.toggle);
}

TEST_CASE("design-form-buttons-0143: the forms button is one value: the setting's text, its bits, its names") {
    CHECK(OpenerOf("stick_l") == Opener::stick_l);
    CHECK(OpenerOf("stick_r") == Opener::stick_r);
    CHECK(OpenerOf("") == Opener::stick_l);         // (no value saved yet)
    CHECK(OpenerOf("dpad_down") == Opener::stick_l);  // (anything unknown: the default)
    CHECK(OpenerBit(Opener::stick_l) == (1ull << 4));
    CHECK(OpenerBit(Opener::stick_r) == (1ull << 5));
    CHECK(OtherStickBit(Opener::stick_l) == (1ull << 5));
    CHECK(OtherStickBit(Opener::stick_r) == (1ull << 4));
    CHECK(OpenerName(Opener::stick_l) == "left stick (hold)");
    CHECK(OpenerName(Opener::stick_r) == "right stick (hold)");
    CHECK(OpenerNow() == Opener::stick_l);  // (until the module sets it)
    SetOpener(Opener::stick_r);
    CHECK(OpenerNow() == Opener::stick_r);
    SetOpener(Opener::stick_l);
    CHECK(OpenerNow() == Opener::stick_l);
}

TEST_CASE("design-form-buttons-0143 R2: an unused tap of the right stick opener is the game's press for kPulseMs") {
    // A tap kept from the game on every read, let go before anything: the game gets it from the let go for 100 ms.
    TapPass t;
    CHECK_FALSE(t.Step(true, true, false, true, 0));
    CHECK_FALSE(t.Step(true, true, false, true, 50));
    CHECK(t.Step(false, false, false, true, 66));
    CHECK(t.Step(false, false, false, true, 66 + TapPass::kPulseMs - 1));
    CHECK_FALSE(t.Step(false, false, false, true, 66 + TapPass::kPulseMs));
    CHECK_FALSE(t.Step(false, false, false, true, 1000));  // (once: never doubles)
    // A hold the forms used (the strip opened / the toggle fired): nothing at the let go.
    TapPass u;
    u.Step(true, true, false, true, 0);
    u.Step(true, true, true, true, 500);
    CHECK_FALSE(u.Step(false, false, false, true, 600));
    // A hold the game saw on some read (unarmed then, or the other stick's chord): no second press.
    TapPass g;
    g.Step(true, true, false, true, 0);
    g.Step(true, false, false, true, 100);
    CHECK_FALSE(g.Step(false, false, false, true, 200));
    // Not enabled (the left stick opener, a form on, not armed): never, row 483's rule for L3.
    TapPass l;
    l.Step(true, true, false, false, 0);
    CHECK_FALSE(l.Step(false, false, false, false, 50));
    // Arming ends under the pulse: it ends at once; the button back: its own press, the pulse ends.
    TapPass e;
    e.Step(true, true, false, true, 0);
    CHECK(e.Step(false, false, false, true, 50));
    CHECK_FALSE(e.Step(false, false, false, false, 60));
    CHECK_FALSE(e.Step(false, false, false, true, 70));
    TapPass b;
    b.Step(true, true, false, true, 0);
    CHECK(b.Step(false, false, false, true, 50));
    CHECK_FALSE(b.Step(true, true, false, true, 60));
}

TEST_CASE("design-form-buttons-0143 R6: the chat box with text unarms the forms button, an empty open box does not") {
    ArmWorld w;
    w.switch_on = w.form_in_pack = w.in_play = true;
    REQUIRE(StickArmed(w));
    w.typing = true;  // (CoopHook::Typing(): the box has text)
    CHECK_FALSE(StickArmed(w));
    w.form_on = true;  // (in a form too: the key types)
    CHECK_FALSE(StickArmed(w));
    w.typing = false;  // (the box open but empty, or closed)
    CHECK(StickArmed(w));
}

TEST_CASE("design-form-buttons-0143 R3: the revive hold counting unarms the forms button, plain Link and in a form") {
    ArmWorld w;
    w.switch_on = w.form_in_pack = w.in_play = true;
    REQUIRE(StickArmed(w));
    w.reviving = true;
    CHECK_FALSE(StickArmed(w));
    w.form_on = true;
    CHECK_FALSE(StickArmed(w));
    w.reviving = false;
    CHECK(StickArmed(w));
}

TEST_CASE("enemy forms: the forms button is watched only while a form could start or is on") {
    ArmWorld w;
    w.form_in_pack = true;
    w.in_play = true;
    CHECK(StickArmed(w));  // Link not read yet (before the first hold): armed
    w.link_known = true;
    w.child = true;
    w.link_life = 12;
    CHECK(StickArmed(w));
    ArmWorld t = w;
    t.child = false;
    CHECK_FALSE(StickArmed(t));  // adult Link
    t = w;
    t.link_life = 0;
    CHECK_FALSE(StickArmed(t));
    t = w;
    t.menu = true;
    CHECK_FALSE(StickArmed(t));
    t = w;
    t.event = true;
    CHECK_FALSE(StickArmed(t));
    t = w;
    t.form_in_pack = false;
    CHECK_FALSE(StickArmed(t));
    t = w;
    t.in_play = false;
    CHECK_FALSE(StickArmed(t));
    t = w;
    t.killed = false;  // forms-gate-342: none of the kind killed on this save: the stick press stays the game's
    CHECK_FALSE(StickArmed(t));
    t.form_on = true;  // (a form already on is still watched: the hold back to Link)
    CHECK(StickArmed(t));
    t = w;
    t.switch_on = false;
    CHECK_FALSE(StickArmed(t));
    t.form_on = true;  // a form on: watched (the hold back to Link) ...
    CHECK(StickArmed(t));
    t.menu = true;     // ... but never under a menu (fix-form-leave-under-menu-0144: the hold would end the form)
    CHECK_FALSE(StickArmed(t));
    t.menu = false;
    t.event = true;    // ... nor an event
    CHECK_FALSE(StickArmed(t));
}

// fix-form-leave-under-menu-0144 (a): with no banner (can_show false, P1's hold toggle) a form on under the + / - menu
// used to be armed, so a held forms button toggled the form off. Now unarmed: no toggle, and the hold carried over the
// menu's close is still no toggle until let go.
TEST_CASE("form leave under menu: the hold toggle never fires under a menu, nor from a hold carried over its close") {
    ArmWorld w;
    w.form_on = true;
    w.menu = true;
    StickButton b;
    std::uint64_t t = 0;
    for (int i = 0; i < 200; ++i, t += 16) {
        const auto o = b.Step(true, t, StickArmed(w));
        CHECK_FALSE(o.toggle);
        CHECK(o.to_game);  // (the menu's, as it comes)
    }
    w.menu = false;  // the menu closes, the button still held
    REQUIRE(StickArmed(w));
    for (int i = 0; i < 200; ++i, t += 16) CHECK_FALSE(b.Step(true, t, StickArmed(w)).toggle);
    CHECK_FALSE(b.Step(false, t, StickArmed(w)).toggle);  // let go
    bool fired = false;
    for (int i = 0; i < 200 && !fired; ++i, t += 16) fired = b.Step(true, t, StickArmed(w)).toggle;
    CHECK(fired);  // a new hold with no menu: as before
}

// fix-form-leave-under-menu-0144 (b): the Heroes vs Villains possession's one-press leave under a menu / event.
TEST_CASE("form leave under menu: a possession's leave press is not taken under a menu, nor over its close") {
    PossessLeave l;
    auto o = l.Step(true, true, true);  // pressed under the menu
    CHECK_FALSE(o.leave);
    CHECK_FALSE(o.eat);
    o = l.Step(true, true, false);      // the menu closed, still held: no new press
    CHECK_FALSE(o.leave);
    CHECK_FALSE(o.eat);
    o = l.Step(false, true, false);     // let go
    o = l.Step(true, true, false);      // a new press with no menu: leaves, as before
    CHECK(o.leave);
    CHECK(o.eat);
    o = l.Step(true, true, true);       // a menu opening under a press that already left: still ours, no second leave
    CHECK_FALSE(o.leave);
    CHECK(o.eat);
    PossessLeave n;
    o = n.Step(true, true);             // (no menu: byte for byte as before)
    CHECK(o.leave);
    CHECK(o.eat);
}


TEST_CASE("enemy forms: before Link is read, the player reading's age and life decide (an adult's held press stays his)") {
    ArmWorld w;
    w.form_in_pack = true;
    w.in_play = true;
    w.reading_adult = true;
    CHECK_FALSE(StickArmed(w));
    w.reading_adult = false;
    CHECK(StickArmed(w));
    w.reading_life = 0;
    CHECK_FALSE(StickArmed(w));
    w.reading_life = 12;
    CHECK(StickArmed(w));
    w.reading_adult.reset();
    w.reading_life.reset();
    CHECK(StickArmed(w));  // nothing read: armed, the first hold reads Link
    w.reading_adult = true;
    StickButton b;
    for (std::uint64_t t = 0; t <= 1500; t += 16) {
        const auto o = b.Step(true, t, StickArmed(w));
        CHECK(o.to_game);
        CHECK_FALSE(o.toggle);
    }
}

TEST_CASE("enemy forms: form damage D1: the form's own life is read, never written, its death ends once") {
    FormLife f;
    auto o = f.Step(std::nullopt, std::nullopt, std::nullopt, true, 0);  // not read: nothing
    CHECK_FALSE(o.life);
    CHECK_FALSE(o.first);
    o = f.Step(18, 18, verb::kWait, true, 10);  // a Stalfos: 18 of 18 (N8: the max word read)
    CHECK(o.first);
    CHECK_FALSE(o.max_from_life);
    CHECK(*o.life == 18);
    CHECK(o.max == 18);
    CHECK_FALSE(o.lost);
    o = f.Step(16, 18, verb::kInterruptSmallHit, true, 20);  // a hit of 2: the enemy's own reaction plays
    CHECK(o.lost);
    CHECK(o.lost_by == 2);
    CHECK(o.before == 18);
    CHECK(*o.life == 16);
    CHECK_FALSE(f.Died());
    o = f.Step(-4, 18, verb::kInterruptSmallHit, true, 30);  // past its life: 0, the death starts
    CHECK(*o.life == 0);
    CHECK(o.lost_by == 16);
    CHECK(o.died_now);
    CHECK(f.Died());
    CHECK_FALSE(f.Done());
    o = f.Step(0, 18, verb::kInterruptDie, true, 40);  // the game asks its Die
    CHECK_FALSE(o.died_now);  // once
    CHECK_FALSE(o.done_now);
    o = f.Step(0, 18, verb::kInterruptDie, true, 500);
    CHECK_FALSE(o.done_now);
    o = f.Step(0, 18, verb::kWait, true, 900);  // the Die verb ended
    CHECK(o.done_now);
    CHECK(f.Done());
    CHECK(std::string(o.done_by) == "its Die verb ended");
    o = f.Step(0, 18, verb::kWait, true, 1000);
    CHECK_FALSE(o.done_now);  // once

    FormLife g;  // the actor goes at the end of its death
    g.Step(2, 2, verb::kWait, true, 0);
    CHECK(g.Step(0, 2, verb::kInterruptDie, true, 10).died_now);
    o = g.Step(std::nullopt, std::nullopt, std::nullopt, false, 300);
    CHECK(o.done_now);
    CHECK(std::string(o.done_by) == "the actor went");

    FormLife h;  // NC7 fallback: a death that never ends
    h.Step(9, 9, verb::kWait, true, 0);
    h.Step(0, 9, verb::kInterruptDie, true, 100);
    CHECK_FALSE(h.Step(0, 9, verb::kInterruptDie, true, 100 + FormLife::kDieMostMs - 1).done_now);
    CHECK(h.Step(0, 9, verb::kInterruptDie, true, 100 + FormLife::kDieMostMs).done_now);

    FormLife m;  // N8: no max word: the first life read stands for it
    o = m.Step(12, std::nullopt, verb::kWait, true, 0);
    CHECK(o.max_from_life);
    CHECK(o.max == 12);
    FormLife z;  // a first read of 0 is no death (the life not set up yet)
    z.Step(0, 4, verb::kWait, true, 0);
    CHECK_FALSE(z.Died());
    FormLife r;  // a heal (a refill) moves the life up, no loss
    r.Step(4, 8, verb::kWait, true, 0);
    o = r.Step(6, 8, verb::kWait, true, 10);
    CHECK_FALSE(o.lost);
    CHECK(*o.life == 6);
    r.Reset();
    CHECK(r.Step(4, 8, verb::kWait, true, 20).first);
}

TEST_CASE("enemy forms: form damage D1 (G1): a dying form is asked no move") {
    FormLife f;
    CHECK(FormMayMove(f));  // not read yet: the pad drives it
    f.Step(4, 4, verb::kWait, true, 0);
    CHECK(FormMayMove(f));
    f.Step(2, 4, verb::kInterruptSmallHit, true, 10);
    CHECK(FormMayMove(f));  // hurt, alive
    f.Step(0, 4, verb::kInterruptSmallHit, true, 20);
    CHECK_FALSE(FormMayMove(f));  // life 0: its death plays, nothing asked
    f.Step(0, 4, verb::kWait, true, 30);  // (the Die verb not seen yet: still nothing asked)
    CHECK_FALSE(FormMayMove(f));
    f.Reset();
    CHECK(FormMayMove(f));  // the next form
}

TEST_CASE("enemy forms: form damage D1: Link's lethal loss once, after he is shown again") {
    LethalLoss l;
    CHECK_FALSE(l.Due(true));  // nothing wanted
    l.Dead();
    CHECK_FALSE(l.Due(false));  // the form still drawn on him (his no-hit bit on)
    CHECK_FALSE(l.Due(true));   // shown: Show's no-hit calls run this frame
    CHECK(l.Due(true));         // then the loss, once
    CHECK_FALSE(l.Due(true));
    l.Dead();
    CHECK_FALSE(l.Due(true));
    CHECK_FALSE(l.Due(false));  // hidden again: counts again
    CHECK_FALSE(l.Due(true));
    CHECK(l.Due(true));
}

// design-rogue-core-p2-rows-0145 phase C: in a Trial of Courage run a form is no possession: its death owes Link's
// lethal loss (once, after he is shown), and down but not out takes it from there (dbno_test "phase C").
TEST_CASE("enemy forms phase C: in a run the form's death owes Link's lethal loss, a possession's never") {
    World w;
    w.form_died = true;
    w.form_die_done = true;
    const Leave l = LeaveFor(w);
    CHECK(l == Leave::form_dead);
    CHECK(OwesLethalLoss(l, false));
    CHECK_FALSE(OwesLethalLoss(l, true));   // (a Villain's possession: the taken enemy dies in its place)
    for (Leave other : {Leave::button, Leave::link_dead, Leave::form_gone, Leave::scene, Leave::void_out}) {
        CHECK_FALSE(OwesLethalLoss(other, false));
    }
    LethalLoss loss;
    loss.Dead();
    CHECK_FALSE(loss.Due(true));   // shown this frame
    CHECK(loss.Due(true));         // then the loss, once
    CHECK_FALSE(loss.Due(true));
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
        CHECK(!k.attack.Empty());
        CHECK(KindOf(k.actor) == &k);
        CHECK(FormActorFor(k.enemy, {std::string(k.actor)}) == k.actor);
    }
    CHECK(KindOf("CoopForm_Nothing") == nullptr);
    const Kind& s = kKinds[0];
    CHECK(s.actor == "CoopForm_Stalchild");
    CHECK(s.age == Age::child);
    CHECK(s.Hides());
    CHECK_FALSE(s.places);
    CHECK(Driver().kind().actor == "CoopForm_Stalchild");
    // Verbs (the game's enum, coop_enemy_forms_kinds.h top): each is one the enemy's own AI asks.
    // The Moblin with club: none of its AI asks Walk or Run; a turret since design-form-kinds-families-0143 phase 4.
    CHECK(Row("CoopForm_Moblin_Club").walk == 22);
    CHECK(s.run == 0);  // design-form-move P1 (3) R1: no Run clip in its AS (enemy_forms.py P1_KEPT now empty)
    CHECK(Row("CoopForm_Moblin").attack.verb == 116);  // RushAttack (its only attack, T1)
    CHECK(Row("CoopForm_Moblin").special.verb == 118);  // DodgeAttack (ZR on both kinds that have it, T1)
    CHECK(Row("CoopForm_Moblin").run == 0);            // no Run asked
    CHECK(Row("CoopForm_Stalfos").walk == verb::kRun);  // no Walk asked: the stick runs
    CHECK(Row("CoopForm_Stalfos").run == 0);
    CHECK(Row("CoopForm_Wolfos").run == verb::kRun);
    CHECK(Row("CoopForm_Stalfos").jump.verb == 13);    // Jump
    CHECK(Row("CoopForm_Stalfos").evade.verb == 9);    // BackStep
    CHECK(Row("CoopForm_Wolfos").jump.verb == 13);     // Jump
    CHECK(Row("CoopForm_Wolfos").evade_back.verb == 10);  // BackFlip (R + back, T1)
}

TEST_CASE("enemy forms kinds: the pack lists only the kinds it made") {
    const auto in = PackFormsIn(R"({"forms": [{"actor": "CoopForm_Stalfos", "from": "Enemy_Stalfos"}]})");
    CHECK(in == std::set<std::string>{"CoopForm_Stalfos"});
    CHECK(FormActorFor("Enemy_Stalfos", in) == std::string_view("CoopForm_Stalfos"));
    CHECK_FALSE(FormActorFor("Enemy_Wolfos", in));
    CHECK_FALSE(FormActorFor("Enemy_Stalchild", in));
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
    CHECK_FALSE(StickArmed(a));
    a.adult_ok = true;
    CHECK(StickArmed(a));
    a.link_known = false;
    a.reading_adult = true;
    a.reading_life = 12;
    CHECK(StickArmed(a));
    a.adult_ok = false;
    CHECK_FALSE(StickArmed(a));
}

TEST_CASE("enemy forms kinds P4: each new kind maps only moves its own AI asks (coop_enemy_forms_kinds.h top)") {
    CHECK(kKinds.size() >= 10);  // (P5 adds rows after them)
    const Kind& dino = Row("CoopForm_Dinolfos");
    CHECK(dino.walk == verb::kWalk);
    CHECK(dino.run == verb::kRun);
    CHECK(dino.attack == Ask{.verb = 112, .root_only = true});  // its plain swing (T1: root-only, N3)
    CHECK(dino.special.verb == 116);  // RushAttack: the charge on ZR (T1 slot rule)
    CHECK(dino.jump.verb == 13);      // Jump
    CHECK(dino.evade.verb == 9);      // BackStep
    const Kind& iron = Row("CoopForm_IronKnuckle_Black");
    CHECK(iron.run == verb::kRun);
    CHECK(iron.attack.verb == verb::kBasicAttack);
    CHECK(iron.special.verb == 118);  // DodgeAttack
    CHECK(iron.evade.Empty());
    CHECK(Row("CoopForm_TorchSlug").walk == verb::kRun);  // design-form-move P1 (3) R2: its Walk is a wander
    CHECK(Row("CoopForm_TorchSlug").run == 0);
    for (const char* walker : {"CoopForm_LikeLike", "CoopForm_ReDead", "CoopForm_Gibdo"}) {
        CAPTURE(walker);
        const Kind& k = Row(walker);
        CHECK(k.walk == verb::kWalk);
        CHECK(k.run == 0);  // no Run asked: the stick walks at every length
        CHECK(k.attack.verb == verb::kBasicAttack);
        CHECK(k.jump.Empty());
        CHECK(k.evade.Empty());
    }
    for (std::size_t i = 4; i < 10; ++i) {  // the P4 rows
        CAPTURE(kKinds[i].actor);
        CHECK(kKinds[i].age == Age::any);
        CHECK_FALSE(kKinds[i].Hides());
        CHECK(kKinds[i].places);
        CHECK(kKinds[i].camera_radius_m > 0);
    }
    CHECK(KindOf("CoopForm_Lizalfos") == nullptr);  // no game name label for the strip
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
        CHECK(k.attack2 == black.attack2);
        CHECK(k.special.verb == 118);  // DodgeAttack
        CHECK(k.poses == black.poses);
    }
    const Kind& white = Row("CoopForm_Wolfos_White");
    CHECK(white.run == verb::kRun);
    CHECK(white.attack.verb == verb::kBasicAttack);
    CHECK(white.jump.verb == 13);         // Jump
    CHECK(white.evade_back.verb == 10);   // BackFlip
    const Kind& dodongo = Row("CoopForm_Dodongo");
    CHECK(dodongo.walk == verb::kWalk);
    CHECK(dodongo.run == 0);       // no Run asked
    CHECK(dodongo.attack.verb == verb::kBasicAttack);
    CHECK_FALSE(dodongo.Hides());
    CHECK(dodongo.attack2.verb == 117);  // SpinAttack: the tail on X (T1)
    const Kind& baby = Row("CoopForm_BabyDodongo");
    CHECK(baby.Hides());
    CHECK(baby.sink == 93);  // Dive
    CHECK(baby.rise == verb::kAppear);
    for (std::size_t i = 10; i < 15; ++i) {
        CAPTURE(kKinds[i].actor);
        CHECK(kKinds[i].age == Age::any);
        CHECK(kKinds[i].places);
        CHECK(kKinds[i].camera_radius_m > 0);
    }
    // (Poe, Biri: rows since design-form-kinds-families-0143 phase 2)
    for (const char* out : {"CoopForm_Stalfos_Weak", "CoopForm_Stalchild_Big", "CoopForm_Leever", "CoopForm_Leever_Big"}) {
        CAPTURE(out);
        CHECK(KindOf(out) == nullptr);
    }
}

TEST_CASE("enemy forms kinds P6: each new kind maps only moves its own AI asks (coop_enemy_forms_kinds.h top)") {
    CHECK(kKinds.size() >= 19);
    const Kind& freezard = Row("CoopForm_Freezard");
    CHECK(freezard.walk == verb::kRun);  // no Walk asked: the stick runs
    CHECK(freezard.run == 0);
    CHECK(freezard.attack.verb == verb::kBasicAttack);
    CHECK(freezard.Hides());
    CHECK(freezard.sink == verb::kDisappear);
    CHECK(freezard.rise == verb::kAppear);
    const Kind& liz = Row("CoopForm_MiddleBoss_Lizalfos");
    CHECK(liz.walk == verb::kWalk);
    CHECK(liz.run == verb::kRun);
    CHECK(liz.attack.verb == verb::kBasicAttack);
    CHECK_FALSE(liz.Hides());
    CHECK(liz.jump.verb == 13);  // Jump
    CHECK(liz.evade.Empty());
    CHECK(liz.evade_fwd.verb == 31);  // StepJump: its only hop (T1)
    for (const char* tek : {"CoopForm_Tektite_Blue", "CoopForm_Tektite_Red"}) {
        CAPTURE(tek);
        const Kind& k = Row(tek);
        CHECK(k.walk == verb::kRun);   // T2 a: its Run is its travelling hop, the stick asks Run only
        CHECK(k.run == 0);
        CHECK(k.hop);  // design-form-move P1 (3) C3: the stick's hop
        CHECK(k.attack.verb == verb::kWalk);  // T2 a: its Walk runs its JumpAttack module
        CHECK(k.jump.verb == 13);             // its first big jump
        CHECK(k.evade.Empty());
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

TEST_CASE("enemy forms kinds P7: Big Octo maps only moves its own AI asks (coop_enemy_forms_kinds.h top)") {
    CHECK(kKinds.size() == 50);  // (design-form-kinds-families-0143 phases 1-7 add 4 + 5 + 3 + 4 + 2 + 2 + 5 rows after them)
    const Kind& octo = Row("CoopForm_MiddleBoss_BigOcto");
    CHECK(octo.walk == verb::kWalk);
    CHECK(octo.run == 0);  // no Run asked: the stick walks
    CHECK(octo.attack.verb == 117);  // SpinAttack
    CHECK_FALSE(octo.Hides());
    CHECK(octo.jump.verb == 13);  // Jump
    CHECK(octo.special == Ask{.verb = 23, .needs_target = true});  // Warp (P3)
    CHECK(octo.evade.Empty());
    CHECK(octo.age == Age::any);
    CHECK(octo.places);
    CHECK(octo.camera_radius_m > 0);
    // Left out: their AI starts an event or writes GameData (enemy_forms.py FORM_REFUSED_NODES), or the reasons at
    // the top of coop_enemy_forms_kinds.h.
    for (const char* out : {"CoopForm_MiddleBoss_IronKnuckle_Nabooru", "CoopForm_MiddleBoss_GerudoThief",
                            "CoopForm_Leever_Big", "CoopForm_MiddleBoss_FlareDancer"}) {  // (Poe: phase 2's row)
        // (Flare Dancer: the core has no attack and its fire body runs in a circle, whatever place is asked)
        // (Keese: a row since design-form-kinds-families-0143 phase 1; Stinger phase 5; Dark Link and Meg phase 7)
        CAPTURE(out);
        CHECK(KindOf(out) == nullptr);
    }
}

TEST_CASE("enemy forms kinds families P1: the flyers ask their own Walk, swoop and Wait, nothing else") {
    // design-form-kinds-families-0143 phase 1 (appendix A): rows 20-23, after the 20 shipped ones (unchanged).
    REQUIRE(kKinds.size() == 50);
    CHECK(kKinds[19].actor == "CoopForm_MiddleBoss_BigOcto");
    const char* const flyers[] = {"CoopForm_Keese", "CoopForm_Keese_Fire", "CoopForm_Keese_Ice", "CoopForm_Guay"};
    for (std::size_t i = 0; i < 4; ++i) {
        const Kind& k = kKinds[20 + i];
        CAPTURE(k.actor);
        CHECK(k.actor == flyers[i]);
        CHECK(k.enemy == "Enemy_" + std::string(k.actor.substr(std::string_view("CoopForm_").size())));
        CHECK(k.air);
        CHECK(k.walk == verb::kWalk);
        CHECK(k.run == 0);
        CHECK(k.attack == Ask{.verb = verb::kBasicAttack});
        CHECK(k.attack2.Empty());
        CHECK(k.special.Empty());  // (Guay's PreparatoryOperation01 only if the owner asks)
        CHECK(k.jump.Empty());
        CHECK(k.jump_free.Empty());
        CHECK_FALSE(k.Hides());
        CHECK(k.evade.Empty());
        CHECK(k.PoseCount() == 0);
        CHECK(k.places);
        CHECK(k.appear == 0);  // (no Appear in a Keese's or Guay's root)
        CHECK_FALSE(k.drowns);  // (no InterruptDrown in their roots)
        CHECK_FALSE(k.hop);
        CHECK_FALSE(k.head_off);
        CHECK(k.age == Age::any);
        CHECK(AgeFits(k, false));
        CHECK(KindOf(k.actor) == &k);
        // Never Guay's Disappear 96 (deletes the actor) nor Land / Fly / Metamorphose.
        for (const Ask& a : {k.attack, k.attack2, k.special, k.jump, k.jump_free}) {
            CHECK(a.verb != verb::kDisappear);
            CHECK(a.verb != 32);
            CHECK(a.verb != 7);
            CHECK(a.verb != 201);
        }
    }
    CHECK(Row("CoopForm_Keese").camera_radius_m == 1.3f);
    CHECK(Row("CoopForm_Keese_Fire").camera_radius_m == 1.3f);
    CHECK(Row("CoopForm_Keese_Ice").camera_radius_m == 1.3f);
    CHECK(Row("CoopForm_Guay").camera_radius_m == 1.5f);
    for (std::size_t i = 0; i < 20; ++i) {
        CAPTURE(kKinds[i].actor);
        CHECK_FALSE(kKinds[i].air);  // (the shipped rows: no air line)
    }
}

TEST_CASE("enemy forms kinds families P2: the floaters ask their own Walk, attack and A / ZR move, nothing else") {
    // design-form-kinds-families-0143 phase 2 (appendix B): rows 24-28, after the flyers (unchanged).
    REQUIRE(kKinds.size() == 50);
    CHECK(kKinds[23].actor == "CoopForm_Guay");
    const char* const floaters[] = {"CoopForm_Bubble_Blue", "CoopForm_Bubble_White", "CoopForm_Bubble_Red",
                                    "CoopForm_Poe", "CoopForm_Biri"};
    for (std::size_t i = 0; i < 5; ++i) {
        const Kind& k = kKinds[24 + i];
        CAPTURE(k.actor);
        CHECK(k.actor == floaters[i]);
        CHECK(k.enemy == "Enemy_" + std::string(k.actor.substr(std::string_view("CoopForm_").size())));
        CHECK_FALSE(k.air);  // (the "form air:" line is the flyers' N1 check)
        CHECK(k.walk == verb::kWalk);
        CHECK(k.run == 0);
        CHECK(k.attack2.Empty());
        CHECK(k.jump_free.Empty());
        CHECK_FALSE(k.Hides());
        CHECK(k.evade.Empty());
        CHECK(k.PoseCount() == 0);
        CHECK(k.places);
        CHECK(k.appear == 0);  // (the Appear ask of new rows is design-form-swap-effect's)
        CHECK_FALSE(k.drowns);  // (no InterruptDrown in their roots)
        CHECK_FALSE(k.hop);
        CHECK_FALSE(k.head_off);
        CHECK(k.age == Age::any);
        CHECK(AgeFits(k, false));
        CHECK(KindOf(k.actor) == &k);
        // Never Vanish 101 (the Poe's reaches OneShotDeathRequestDeath), Fly 7 or a root-only ask.
        for (const Ask& a : {k.attack, k.attack2, k.special, k.jump, k.jump_free}) {
            CHECK(a.verb != 101);
            CHECK(a.verb != 7);
            CHECK_FALSE(a.root_only);
            CHECK_FALSE(a.needs_target);
        }
    }
    const Ask dash{.verb = 169, .variant = "Patrol"};
    CHECK(Row("CoopForm_Bubble_Blue").attack == Ask{.verb = verb::kBasicAttack});
    CHECK(Row("CoopForm_Bubble_White").attack == Ask{.verb = verb::kBasicAttack});
    CHECK(Row("CoopForm_Bubble_Red").attack == Ask{.verb = 114});  // JumpAttack: the only attack its AI asks
    for (const char* bubble : {"CoopForm_Bubble_Blue", "CoopForm_Bubble_White", "CoopForm_Bubble_Red"}) {
        CAPTURE(bubble);
        CHECK(Row(bubble).special == dash);
    }
    for (const char* bubble : {"CoopForm_Bubble_Blue", "CoopForm_Bubble_White"}) {
        CAPTURE(bubble);
        CHECK(Row(bubble).jump.Empty());  // (no jump among their asks)
        CHECK(Row(bubble).a_frames == 0);
    }
    CHECK(Row("CoopForm_Bubble_Red").jump == Ask{.verb = 114});  // (owner 12-09: a jump attack is on A too)
    const Kind& poe = Row("CoopForm_Poe");
    CHECK(poe.attack == Ask{.verb = verb::kBasicAttack});
    CHECK(poe.jump == Ask{.verb = 100});  // Transform: its fade
    CHECK(poe.special.Empty());
    const Kind& biri = Row("CoopForm_Biri");
    CHECK(biri.attack == Ask{.verb = verb::kBasicAttack});
    CHECK(biri.jump == Ask{.verb = 13});
    CHECK(biri.special.Empty());
    CHECK(Row("CoopForm_Bubble_Blue").camera_radius_m == 1.4f);
    CHECK(Row("CoopForm_Bubble_White").camera_radius_m == 1.4f);
    CHECK(Row("CoopForm_Bubble_Red").camera_radius_m == 1.5f);
    CHECK(poe.camera_radius_m == 1.8f);
    CHECK(biri.camera_radius_m == 1.4f);
}

TEST_CASE("enemy forms kinds families P3: the ground kinds ask their own walk and a root-only attack, no A") {
    // design-form-kinds-families-0143 phase 3 (appendix C): rows 29-31, after the floaters (unchanged).
    REQUIRE(kKinds.size() == 50);
    CHECK(kKinds[28].actor == "CoopForm_Biri");
    const char* const ground[] = {"CoopForm_Floormaster", "CoopForm_Gohma_Larva", "CoopForm_Amos"};
    for (std::size_t i = 0; i < 3; ++i) {
        const Kind& k = kKinds[29 + i];
        CAPTURE(k.actor);
        CHECK(k.actor == ground[i]);
        CHECK(k.enemy == "Enemy_" + std::string(k.actor.substr(std::string_view("CoopForm_").size())));
        CHECK_FALSE(k.air);
        CHECK(k.attack.root_only);  // (design F3: in the root, asked by none of its AI)
        CHECK_FALSE(k.attack.needs_target);
        CHECK(k.attack2.Empty());
        CHECK(k.special.Empty());
        CHECK(k.jump.Empty());  // (Floormaster's Hide ends the actor: no hide pair, no A)
        CHECK(k.jump_free.Empty());
        CHECK_FALSE(k.Hides());
        CHECK(k.evade.Empty());
        CHECK(k.places);
        CHECK(k.appear == 0);  // (the Appear ask of new rows is design-form-swap-effect's)
        CHECK_FALSE(k.drowns);  // (no InterruptDrown in their roots)
        CHECK_FALSE(k.hop);
        CHECK_FALSE(k.head_off);
        CHECK(k.age == Age::any);
        CHECK(AgeFits(k, false));
        CHECK(KindOf(k.actor) == &k);
    }
    const Kind& floor = Row("CoopForm_Floormaster");
    CHECK(floor.walk == verb::kWalk);
    CHECK(floor.run == verb::kRun);
    CHECK(floor.attack == Ask{.verb = 116, .root_only = true});  // RushAttack
    CHECK(floor.PoseCount() == 0);
    CHECK(floor.camera_radius_m == 1.9f);
    const Kind& larva = Row("CoopForm_Gohma_Larva");
    CHECK(larva.walk == verb::kWalk);
    CHECK(larva.run == 0);  // (its Run is in the root, asked by none of its AI)
    CHECK(larva.attack == Ask{.verb = verb::kBasicAttack, .root_only = true});  // its leap
    CHECK(larva.PoseCount() == 0);
    CHECK(larva.camera_radius_m == 1.7f);
    const Kind& armos = Row("CoopForm_Amos");
    CHECK(armos.walk == 203);  // BattleRun: its hop
    CHECK(armos.run == 0);
    CHECK(armos.attack == Ask{.verb = verb::kBasicAttack, .root_only = true});
    REQUIRE(armos.PoseCount() == 1);
    CHECK(armos.poses[0] == Pose{.ask = {.verb = 262}, .leave = {.verb = 90}});  // Rest (the statue), GetUp
    CHECK(armos.camera_radius_m == 2.0f);
    // The stick asks the Armos' BattleRun as any walk: every frame, at every stick length.
    Driver d(armos);
    CHECK(d.WantFor(0.5f) == 203);
    CHECK(d.WantFor(1.0f) == 203);
    // Left out: check_form refuses the Leevers (no EnemyAttack body sensor; Run on sand only; Disappear ends the actor).
    for (const char* out : {"CoopForm_Leever", "CoopForm_Leever_Big", "CoopForm_Floormaster_Little"}) {
        CAPTURE(out);
        CHECK(KindOf(out) == nullptr);
    }
}

TEST_CASE("enemy forms kinds families P4: the shooters and turrets turn with their own Turn and say their guess") {
    // design-form-kinds-families-0143 phase 4 (appendix D): rows 32-35, after the ground kinds (unchanged).
    REQUIRE(kKinds.size() >= 36);
    CHECK(kKinds[31].actor == "CoopForm_Amos");
    const char* const shooters[] = {"CoopForm_Octorok", "CoopForm_Moblin_Club", "CoopForm_Bubble_Green",
                                    "CoopForm_Dekubaba"};
    for (std::size_t i = 0; i < 4; ++i) {
        const Kind& k = kKinds[32 + i];
        CAPTURE(k.actor);
        CHECK(k.actor == shooters[i]);
        CHECK(k.enemy == "Enemy_" + std::string(k.actor.substr(std::string_view("CoopForm_").size())));
        CHECK(k.attack == Ask{.verb = verb::kBasicAttack});  // (asked by its own AI; the shot: the pack's, R3)
        CHECK(k.run == 0);
        CHECK(k.places);
        CHECK_FALSE(k.air);
        CHECK(k.appear == 0);
        CHECK_FALSE(k.hop);
        CHECK(k.age == Age::any);
        CHECK(KindOf(k.actor) == &k);
    }
    // A turret never walks (design Q3): its stick asks its own Turn 22.
    for (const char* turret : {"CoopForm_Octorok", "CoopForm_Moblin_Club", "CoopForm_Dekubaba"}) {
        CAPTURE(turret);
        const Kind& k = Row(turret);
        CHECK(k.walk == 22);
        Driver d(k);
        CHECK(d.WantFor(0.5f) == 22);
        CHECK(d.WantFor(1.0f) == 22);
    }
    const Kind& octo = Row("CoopForm_Octorok");
    CHECK(octo.Hides());
    CHECK(octo.sink == 92);  // Hide
    CHECK(octo.rise == verb::kWait);  // (its root has no Appear)
    CHECK(octo.camera_radius_m == 2.1f);
    const Kind& club = Row("CoopForm_Moblin_Club");
    REQUIRE(club.PoseCount() == 1);
    CHECK(club.poses[0] == Pose{.ask = {.verb = 73}});  // Search
    CHECK(club.camera_radius_m == 3.6f);
    const Kind& green = Row("CoopForm_Bubble_Green");
    CHECK(green.walk == verb::kWalk);
    CHECK(green.special == Ask{.verb = 169, .variant = "Patrol"});
    CHECK(green.camera_radius_m == 1.4f);
    const Kind& baba = Row("CoopForm_Dekubaba");
    CHECK(baba.jump == Ask{.verb = 93});  // Dive
    CHECK_FALSE(baba.Hides());
    CHECK(baba.camera_radius_m == 2.0f);
    // N4's guess is said by the three shooters only (the Deku Baba bites with its body); no older row has a guess.
    for (const Kind& k : kKinds) {
        CAPTURE(k.actor);
        const bool shoots = k.actor == "CoopForm_Octorok" || k.actor == "CoopForm_Moblin_Club" ||
                            k.actor == "CoopForm_Bubble_Green";
        if (shoots) {
            CHECK(k.guess == kShotGuess);
        } else if (&k < &kKinds[32]) {
            CHECK(k.guess.empty());
        }
    }
    CHECK(kShotGuess.starts_with("form shot guess: "));
    // Left out: check_form refuses the Peahat (its attack bodies are on AttackAll, not EnemyAttack).
    CHECK(KindOf("CoopForm_Peahat") == nullptr);
}

TEST_CASE("enemy forms kinds families P5: the water kinds ask their own Walk / Swim and say their guess") {
    // design-form-kinds-families-0143 phase 5 (appendix E): rows 36-37, after the shooters (unchanged).
    REQUIRE(kKinds.size() >= 38);
    CHECK(kKinds[35].actor == "CoopForm_Dekubaba");
    CHECK(kKinds[36].actor == "CoopForm_Stinger");
    CHECK(kKinds[37].actor == "CoopForm_ShellBlade");
    for (std::size_t i = 36; i < 38; ++i) {
        const Kind& k = kKinds[i];
        CAPTURE(k.actor);
        CHECK(k.attack == Ask{.verb = verb::kBasicAttack});
        CHECK(k.run == 0);
        CHECK(k.places);
        CHECK_FALSE(k.air);
        CHECK_FALSE(k.drowns);
        CHECK(k.age == Age::any);
        CHECK(k.guess == kWaterGuess);
        CHECK(KindOf(k.actor) == &k);
    }
    const Kind& stinger = Row("CoopForm_Stinger");
    CHECK(stinger.walk == verb::kWalk);
    CHECK(stinger.Hides());
    CHECK(stinger.sink == 93);  // Dive
    CHECK(stinger.rise == 91);  // JumpOut
    CHECK(stinger.camera_radius_m == 1.5f);
    const Kind& blade = Row("CoopForm_ShellBlade");
    CHECK(blade.walk == 84);  // Swim, its only travel move
    CHECK_FALSE(blade.Hides());
    CHECK(blade.jump == Ask{});
    CHECK(blade.camera_radius_m == 1.9f);
    CHECK(kWaterGuess.starts_with("form water guess: "));
}

TEST_CASE("enemy forms kinds families P6: the wall and thread kinds turn with their root's Turn and say their guess") {
    // design-form-kinds-families-0143 phase 6 (appendix F): rows 38-39, after the water kinds (unchanged).
    REQUIRE(kKinds.size() >= 40);
    CHECK(kKinds[37].actor == "CoopForm_ShellBlade");
    const char* const wall[] = {"CoopForm_Skullwalltula", "CoopForm_Skulltula"};
    for (std::size_t i = 0; i < 2; ++i) {
        const Kind& k = kKinds[38 + i];
        CAPTURE(k.actor);
        CHECK(k.actor == wall[i]);
        CHECK(k.walk == 22);  // Turn: a turret never walks (design Q3)
        Driver d(k);
        CHECK(d.WantFor(0.5f) == 22);
        CHECK(d.WantFor(1.0f) == 22);
        CHECK(k.attack == Ask{.verb = verb::kBasicAttack});
        REQUIRE(k.PoseCount() == 1);
        CHECK(k.poses[0] == Pose{.ask = {.verb = 65}});  // LockOnWait
        CHECK_FALSE(k.Hides());
        CHECK(k.jump == Ask{});
        CHECK(k.guess == kWallGuess);
        CHECK(KindOf(k.actor) == &k);
    }
    CHECK(Row("CoopForm_Skullwalltula").camera_radius_m == 1.3f);
    CHECK(Row("CoopForm_Skulltula").camera_radius_m == 2.2f);
    CHECK(kWallGuess.starts_with("form wall guess: "));
}

TEST_CASE("enemy forms kinds families P7: the mini-bosses ask their own moves, the root-only ones say their guess") {
    // design-form-kinds-families-0143 phase 7 (appendix G): rows 40-44, after the wall kinds (unchanged).
    REQUIRE(kKinds.size() == 50);
    CHECK(kKinds[39].actor == "CoopForm_Skulltula");
    const char* const bosses[] = {"CoopForm_MiddleBoss_DarkLink", "CoopForm_MiddleBoss_Poe_Meg", "CoopForm_Poe_Amy",
                                  "CoopForm_Poe_Beth", "CoopForm_Poe_Joelle"};
    for (std::size_t i = 0; i < 5; ++i) {
        const Kind& k = kKinds[40 + i];
        CAPTURE(k.actor);
        CHECK(k.actor == bosses[i]);
        CHECK(k.walk == verb::kWalk);
        CHECK(k.run == 0);
        CHECK(k.attack.verb == verb::kBasicAttack);
        CHECK_FALSE(k.Hides());  // (Meg's Disappear makes her dummies: not mapped)
        CHECK(k.age == Age::any);
        CHECK(KindOf(k.actor) == &k);
    }
    const Kind& dark = Row("CoopForm_MiddleBoss_DarkLink");
    CHECK(dark.attack == Ask{.verb = verb::kBasicAttack, .root_only = true});
    CHECK(dark.attack2 == Ask{.verb = 67, .root_only = true});    // Charge
    CHECK(dark.special == Ask{.verb = 169});                      // Dash (asked)
    CHECK(dark.jump == Ask{.verb = 114, .root_only = true});      // JumpAttack: every jump attack on A
    CHECK(dark.evade == Ask{.verb = 10, .root_only = true});      // BackFlip
    CHECK(dark.evade_left == Ask{.verb = 8, .variant = "Left", .root_only = true});  // SideStep:Left (as the Stalfos)
    CHECK(dark.evade_right == Ask{.verb = 8, .variant = "Right", .root_only = true});
    CHECK(dark.evade_fwd == Ask{.verb = 99});                     // Rolling (asked)
    CHECK(dark.guess == kRootGuess);
    const Kind& meg = Row("CoopForm_MiddleBoss_Poe_Meg");
    REQUIRE(meg.PoseCount() == 2);
    CHECK(meg.poses[0] == Pose{.ask = {.verb = 80}});  // Provoke
    CHECK(meg.poses[1] == Pose{.ask = {.verb = 89}});  // Cower
    CHECK(meg.jump == Ask{});
    CHECK(meg.guess == kRootGuess);
    const Kind& poe = Row("CoopForm_Poe");
    for (const char* sister : {"CoopForm_Poe_Amy", "CoopForm_Poe_Beth", "CoopForm_Poe_Joelle"}) {
        CAPTURE(sister);
        const Kind& k = Row(sister);
        CHECK(k.attack == poe.attack);
        CHECK(k.jump == poe.jump);  // Transform
        CHECK(k.guess.empty());
    }
    CHECK(Row("CoopForm_Poe_Amy").camera_radius_m == 1.4f);
    CHECK(kRootGuess.starts_with("form root guess: "));
    // Every guessed row names one of the four guesses; the rows before phase 4 guess nothing.
    for (const Kind& k : kKinds) {
        CAPTURE(k.actor);
        CHECK((k.guess.empty() || k.guess == kShotGuess || k.guess == kWaterGuess || k.guess == kWallGuess ||
               k.guess == kRootGuess));
    }
}

TEST_CASE("enemy forms missing kinds P2: Sharp and Flat ask the Poe's moves") {
    // design-forms-missing-kinds-0152 phase 2: rows 45-46, after the mini-bosses (unchanged).
    REQUIRE(kKinds.size() == 50);
    CHECK(kKinds[44].actor == "CoopForm_Poe_Joelle");
    CHECK(kKinds[45].actor == "CoopForm_Poe_Sharp");
    CHECK(kKinds[46].actor == "CoopForm_Poe_Flat");
    const Kind& poe = Row("CoopForm_Poe");
    for (std::size_t i = 45; i < 47; ++i) {
        const Kind& k = kKinds[i];
        CAPTURE(k.actor);
        CHECK(k.enemy == "Enemy_" + std::string(k.actor.substr(std::string_view("CoopForm_").size())));
        CHECK(k.walk == verb::kWalk);
        CHECK(k.run == 0);
        CHECK(k.attack == poe.attack);
        CHECK(k.jump == poe.jump);  // Transform
        CHECK(k.attack2.Empty());
        CHECK(k.special.Empty());
        CHECK(k.PoseCount() == 0);
        CHECK_FALSE(k.Hides());  // (Vanish ends the actor: never mapped)
        CHECK(k.guess.empty());
        CHECK(k.age == Age::any);
        CHECK(KindOf(k.actor) == &k);
    }
    CHECK(Row("CoopForm_Poe_Sharp").camera_radius_m == 2.2f);
    CHECK(Row("CoopForm_Poe_Flat").camera_radius_m == 2.3f);
    // No body sensor to hit with: not kinds (enemy_forms.py check_form refuses them).
    CHECK(KindOf("CoopForm_Poe_Big") == nullptr);
    CHECK(KindOf("CoopForm_Poe_Hyrule") == nullptr);
}

TEST_CASE("enemy forms missing kinds P3: the Big Green Bubble and the Bari ask their own moves") {
    // design-forms-missing-kinds-0152 phase 3: rows 47-48, after Sharp and Flat (unchanged).
    REQUIRE(kKinds.size() == 50);
    CHECK(kKinds[46].actor == "CoopForm_Poe_Flat");
    CHECK(kKinds[47].actor == "CoopForm_Bubble_Green_Big");
    CHECK(kKinds[48].actor == "CoopForm_Bari");
    for (std::size_t i = 47; i < 49; ++i) {
        const Kind& k = kKinds[i];
        CAPTURE(k.actor);
        CHECK(k.enemy == "Enemy_" + std::string(k.actor.substr(std::string_view("CoopForm_").size())));
        CHECK(k.walk == verb::kWalk);
        CHECK(k.run == 0);
        CHECK(k.evade.Empty());
        CHECK(k.places);
        CHECK(k.age == Age::any);
        CHECK(k.PoseCount() == 1);
        CHECK(k.r_frames != 0);  // (L's pose plays)
        CHECK(KindOf(k.actor) == &k);
    }
    const Kind& big = Row("CoopForm_Bubble_Green_Big");
    CHECK(big.attack == Ask{.verb = verb::kBasicAttack, .root_only = true});
    CHECK(big.attack2 == Ask{.verb = 116, .root_only = true});  // RushAttack
    CHECK(big.jump == Ask{.verb = 114, .root_only = true});     // JumpAttack: every jump attack on A
    CHECK(big.special == Ask{.verb = 169, .variant = "Patrol"});
    CHECK(big.poses[0].ask == Ask{.verb = 215});  // Tired
    CHECK_FALSE(big.Hides());                     // (its Vanish is never mapped)
    CHECK(big.appear == 0);
    CHECK(big.guess == kRootGuess);
    CHECK(big.camera_radius_m == 2.2f);
    const Kind& bari = Row("CoopForm_Bari");
    CHECK(bari.attack == Ask{.verb = verb::kBasicAttack});
    CHECK(bari.attack2.Empty());
    CHECK(bari.special.Empty());  // (its Shout hurts nobody: a pose, not an attack)
    CHECK(bari.jump.Empty());
    CHECK(bari.sink == verb::kDisappear);
    CHECK(bari.rise == verb::kAppear);
    CHECK(bari.appear == verb::kAppear);
    CHECK(bari.poses[0].ask == Ask{.verb = 207});  // Shout
    CHECK(bari.guess.empty());
    CHECK(bari.camera_radius_m == 2.1f);
    // Its only attack is a shot, on EnemyAttack by the code read: not a kind (coop_enemy_forms_kinds.h top).
    CHECK(KindOf("CoopForm_SkullKid") == nullptr);
}

TEST_CASE("enemy forms missing kinds P4: Dead Hand asks its walk, bite and crouch, never its Appear") {
    // design-forms-missing-kinds-0152 phase 4: row 49, after the Bari (unchanged).
    REQUIRE(kKinds.size() == 50);
    CHECK(kKinds[48].actor == "CoopForm_Bari");
    const Kind& k = kKinds[49];
    CHECK(k.actor == "CoopForm_DeadHand");
    CHECK(k.enemy == "Enemy_DeadHand");
    CHECK(k.age == Age::any);
    CHECK(k.walk == verb::kWalk);
    CHECK(k.run == 0);
    CHECK(k.attack == Ask{.verb = verb::kBasicAttack});
    CHECK(k.attack2.Empty());
    CHECK(k.special.Empty());
    CHECK(k.jump.Empty());
    CHECK(k.evade.Empty());
    REQUIRE(k.PoseCount() == 1);
    CHECK(k.poses[0].ask == Ask{.verb = verb::kWalk, .variant = "Crouch", .root_only = true});
    CHECK(k.poses[0].leave == Ask{.verb = 85});  // StandUp
    // Its Appear writes the save (OneShotSetGameDataBool): no button, no swap-in move and no hide pair asks it.
    CHECK_FALSE(k.Hides());
    CHECK(k.rise == 0);
    CHECK(k.appear == 0);
    CHECK(k.guess == kRootGuess);
    CHECK(k.camera_radius_m == 3.2f);
    CHECK(KindOf(k.actor) == &k);
    // Its only attack is a shot, as the Skull Kid's: not a kind (coop_enemy_forms_kinds.h top).
    CHECK(KindOf("CoopForm_Scrub_Mad") == nullptr);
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

// design-forms-control-452 P3 (row 456): ZL is Link's; design-form-move P1 (2): the left stick is the form's.
TEST_CASE("form move P1: in a form Link keeps the camera stick, ZL and the pause buttons only") {
    namespace gp = CoopEnemyFormsGame::pad;
    CHECK(gp::zl == (1ull << 8));  // hookshot/src/coop_pause_tab.h kPadZL
    const std::uint64_t all = gp::a | gp::b | gp::y | gp::r | gp::zl | gp::plus | gp::minus | gp::down |
                              gp::stick_l | gp::stick_r | gp::stick_l_dirs | gp::stick_r_dirs;
    CHECK(gp::LinkInForm(all) == (gp::zl | gp::plus | gp::minus | gp::stick_r_dirs));
    CHECK(gp::LinkInForm(gp::a | gp::b | gp::r) == 0);
    // design-ootrr-buttons: the forms button is the left stick press (Longshot B_LS = 4, B_RS = 5,
    // ls32-src/host/nn_hid.c:51); in a form neither press nor the D-pad reaches Link (B0 Not proven 2, rule R2).
    CHECK(gp::stick_l == (1ull << 4));
    CHECK(gp::stick_r == (1ull << 5));
    CHECK(gp::LinkInForm(gp::stick_l | gp::stick_r | gp::down) == 0);
}

// rca-form-menu-tab-0144 fix 1: under a menu or an event a form's pad is the game's as it came (our tab's R, the + menu's
// rows, the Map cursor, a talk's A); with no menu today's whitelist, byte for byte.
TEST_CASE("form menu pad: under a menu Link gets the pad whole, with none the form whitelist") {
    namespace gp = CoopEnemyFormsGame::pad;
    const std::uint64_t all = gp::a | gp::b | gp::x | gp::y | gp::l | gp::r | gp::zl | gp::zr | gp::plus | gp::minus |
                              gp::down | gp::stick_r | gp::stick_l_dirs | gp::stick_r_dirs;
    CHECK(gp::LinkInForm(all, true) == all);
    const std::uint64_t menu_keys = gp::r | gp::a | gp::l | gp::down | gp::stick_l_dirs;
    CHECK(gp::LinkInForm(menu_keys, true) == menu_keys);
    CHECK(gp::LinkInForm(menu_keys, false) == 0);
    CHECK(gp::LinkInForm(all, false) == (gp::zl | gp::plus | gp::minus | gp::stick_r_dirs));
    CHECK(gp::LinkInForm(all, false) == gp::LinkInForm(all));
}

// rca-form-menu-tab-0144 fix 2: no press is taken under a menu; a button held when it closes is no new press.
TEST_CASE("form menu pad: menu presses queue nothing, a button held at the close is no new press") {
    FormPress held;
    FormPress rab;
    rab.evade = rab.sink = rab.attack = true;  // R, A, B down under the menu
    FormPress e = FormPressStep(rab, held, false);
    CHECK_FALSE(e.attack);
    CHECK_FALSE(e.sink);   // (no a_leave)
    CHECK_FALSE(e.evade);
    CHECK(held.attack);
    CHECK(held.sink);
    FormPress b;
    b.attack = true;
    e = FormPressStep(b, held, true);  // menu closed, B still held
    CHECK_FALSE(e.attack);
    e = FormPressStep(FormPress{}, held, true);  // let go
    CHECK_FALSE(e.attack);
    e = FormPressStep(b, held, true);  // pressed again: the form's attack
    CHECK(e.attack);
    CHECK_FALSE(e.sink);
    FormPress a;
    a.sink = true;
    e = FormPressStep(a, held, true);  // no menu: A is a new press (the form's sink / leave) as before
    CHECK(e.sink);
    CHECK_FALSE(e.attack);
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
    CHECK_FALSE(out.want);  // the form is deleted the frame Link is given back (the Follow's Show, Begin(form 0))
}

// design-form-move P1: the enemy walks itself. The Driver asks the kind's Walk / Run EVERY frame the stick is held
// (changed 0, a place kLeadM from the body along the stick), Wait once on let go (M3), hops as abilities, and ends an
// ability by the form's own animation (unread here: the kind's frame count).
namespace {
// The stick at `stick` pointing along world yaw `yaw`, the body at the origin (Link carried on it, facing `yaw`).
Pad LinkPad(float stick, float yaw = 0.0f) {
    Pad p;
    p.stick = stick;  // 0: at rest, 0.5: walk, 1.0: run
    p.link_at = {0, 0, 0};
    p.facing_yaw = yaw;
    p.body_at = std::array<float, 3>{0, 0, 0};
    p.stick_yaw = yaw;
    return p;
}
// Steps frames [from, to] with the slot showing `slot` (0: the taken verb, `start` until the first), answering
// every ask as taken; the NEW asks made. design-forms-487 R1: a playing move's carry-on re-ask (AskedCarryOn) and
// the per-frame Wait at rest after a Wait are the same action asked again, not new asks: `carried` (when given)
// counts them; RunAll keeps every ask.
std::vector<Move> Run(Driver& d, const Pad& p, std::uint64_t from, std::uint64_t to, std::int32_t slot = 0,
                      std::int32_t start = verb::kWait, std::size_t* carried = nullptr, bool all = false) {
    std::vector<Move> asks;
    std::int32_t now = slot != 0 ? slot : start;
    bool last_wait = false;
    for (std::uint64_t f = from; f <= to; ++f) {
        auto m = d.Step(p, f, Slot{now, false});
        if (!m) {
            last_wait = false;
            continue;
        }
        const bool wait = m->verb == verb::kWait && !m->changed;
        const bool again = d.AskedCarryOn() || (wait && (last_wait || now == verb::kWait));
        last_wait = wait;
        if (again && carried) {
            ++*carried;
        }
        if (!again || all) {
            asks.push_back(*m);
        }
        d.Answer(true, f);
        if (slot == 0) {
            now = m->verb;
        }
    }
    return asks;
}
std::vector<Move> RunAll(Driver& d, const Pad& p, std::uint64_t from, std::uint64_t to, std::int32_t slot = 0) {
    return Run(d, p, from, to, slot, verb::kWait, nullptr, true);
}
// One Step that asks nothing NEW (nothing, or a carry-on of the playing move).
bool NoNewAsk(Driver& d, const Pad& p, std::uint64_t f, Slot slot) {
    const auto m = d.Step(p, f, slot);
    if (m && d.AskedCarryOn()) {
        d.Answer(true, f);
        return true;
    }
    return !m;
}
std::size_t Count(const std::vector<Move>& asks, std::int32_t v) {
    std::size_t n = 0;
    for (const Move& m : asks) {
        n += m.verb == v ? 1 : 0;
    }
    return n;
}
}  // namespace

TEST_CASE("form move P1: the stick picks the verb: the game's 0.75 run, left under 0.60, the module's dead zone") {
    CHECK(Driver::kRunStick == 0.75f);
    CHECK(Driver::kWalkStick == 0.60f);
    CHECK(Driver::kStickDeadZone == 0.25f);
    CHECK(Driver::kLeadM == 4.0f);
    Driver w(Row("CoopForm_Wolfos"));  // Walk 1, Run 4
    CHECK(w.WantFor(0.0f) == verb::kWait);
    CHECK(w.WantFor(Driver::kStickDeadZone) == verb::kWait);
    CHECK(w.WantFor(0.26f) == verb::kWalk);
    CHECK(w.WantFor(0.74f) == verb::kWalk);
    CHECK(w.WantFor(0.75f) == verb::kRun);
    CHECK(w.WantFor(1.0f) == verb::kRun);
    CHECK(w.WantFor(std::nanf("")) == verb::kWait);
    // Gate KA3: a held Run is left only under kWalkStick.
    CHECK(w.WantFor(0.70f, verb::kRun) == verb::kRun);
    CHECK(w.WantFor(0.60f, verb::kRun) == verb::kRun);
    CHECK(w.WantFor(0.59f, verb::kRun) == verb::kWalk);
    CHECK(w.WantFor(0.70f, verb::kWalk) == verb::kWalk);
    CHECK(Driver(Row("CoopForm_Moblin")).WantFor(1.0f) == verb::kWalk);  // no Run: walks at every stick
    CHECK(Driver(Row("CoopForm_Stalfos")).WantFor(0.5f) == verb::kRun);  // no Walk: its `walk` is Run
}

TEST_CASE("form move P1: at rest one Wait, held: Walk EVERY frame with changed 0 and a place 4 m along the stick") {
    Driver d(Row("CoopForm_Wolfos"));
    auto asks = Run(d, LinkPad(0.0f), 1, 300, 0, verb::kWalk);  // (the slot on our walk: M3's Wait, then nothing)
    REQUIRE(asks.size() == 1);
    CHECK(asks[0].verb == verb::kWait);
    CHECK_FALSE(asks[0].place);
    CHECK_FALSE(asks[0].changed);
    // Stick 0.5 straight along world yaw 0, the body at (3, 1, -7): Walk every frame, 4 m along +z from the body.
    Pad walk = LinkPad(0.5f);
    walk.body_at = std::array<float, 3>{3, 1, -7};
    asks = Run(d, walk, 301, 400);
    REQUIRE(asks.size() == 100);
    for (const Move& m : asks) {
        CHECK(m.verb == verb::kWalk);
        CHECK_FALSE(m.changed);
        CHECK_FALSE(m.start_over);
        REQUIRE(m.place);
        CHECK((*m.place)[0] == doctest::Approx(3.0f));
        CHECK((*m.place)[1] == doctest::Approx(1.0f));
        CHECK((*m.place)[2] == doctest::Approx(-3.0f));
    }
    // Let go: Wait that same frame, once.
    asks = Run(d, LinkPad(0.0f), 401, 401, 0, verb::kWalk);
    REQUIRE(asks.size() == 1);
    CHECK(asks[0].verb == verb::kWait);
    CHECK(Run(d, LinkPad(0.0f), 402, 600).empty());
}

TEST_CASE("form move P1: full stick asks each kind's own fastest move (R5 rows)") {
    const auto first = [](const char* actor, float stick) {
        Driver d(Row(actor));
        const auto asks = Run(d, LinkPad(stick), 1, 5);
        REQUIRE(!asks.empty());
        return asks.front().verb;
    };
    CHECK(first("CoopForm_Wolfos", 1.0f) == verb::kRun);
    CHECK(first("CoopForm_Moblin", 1.0f) == verb::kWalk);
    CHECK(first("CoopForm_Stalfos", 1.0f) == verb::kRun);  // verb 4
    CHECK(first("CoopForm_Stalchild", 1.0f) == verb::kWalk);  // R1: no Run
    CHECK(first("CoopForm_TorchSlug", 0.5f) == verb::kRun);  // R2: walk = 4
    CHECK(first("CoopForm_TorchSlug", 1.0f) == verb::kRun);
    CHECK(Row("CoopForm_Stalchild").run == 0);
    CHECK(Row("CoopForm_TorchSlug").walk == verb::kRun);
    CHECK(Row("CoopForm_TorchSlug").run == 0);
}

TEST_CASE("form move P1: Walk <-> Run switches after kHoldFrames, from rest at once") {
    Driver d(Row("CoopForm_Wolfos"));
    auto asks = Run(d, LinkPad(0.5f), 1, 10);
    REQUIRE(asks.size() == 10);
    CHECK(asks.front().verb == verb::kWalk);  // (from Wait: the first frame)
    asks = Run(d, LinkPad(1.0f), 11, 14);
    REQUIRE(asks.size() == 4);
    CHECK(asks[0].verb == verb::kWalk);
    CHECK(asks[2].verb == verb::kWalk);
    CHECK(asks[3].verb == verb::kRun);  // the 4th frame of the new want
    CHECK(Count(Run(d, LinkPad(0.7f), 15, 40), verb::kRun) == 26);  // 0.70 holds Run
    asks = Run(d, LinkPad(0.5f), 41, 44);
    CHECK(asks[2].verb == verb::kRun);
    CHECK(asks[3].verb == verb::kWalk);
}

TEST_CASE("form move P1: the camera's yaw turns the place, no yaw or no body place: no walk asked") {
    Driver d(Row("CoopForm_Wolfos"));
    auto asks = Run(d, LinkPad(0.5f, 1.5707964f), 1, 1);
    REQUIRE(asks.size() == 1);
    REQUIRE(asks[0].place);
    CHECK((*asks[0].place)[0] == doctest::Approx(4.0f));
    CHECK((*asks[0].place)[2] == doctest::Approx(0.0f).epsilon(1e-4));
    Driver e(Row("CoopForm_Wolfos"));
    Pad p = LinkPad(0.5f);
    p.stick_yaw.reset();
    asks = Run(e, p, 1, 30, 0, verb::kWalk);
    REQUIRE(asks.size() == 1);
    CHECK(asks[0].verb == verb::kWait);  // (a place on the body would be a zero-length direction, design N1)
    p = LinkPad(0.5f);
    p.body_at.reset();
    CHECK(Run(e, p, 31, 60).empty());
    // MoveYaw: a frame looking along +z with +x on the screen's right.
    std::array<float, 16> m{};
    m[0] = 1.0f;   // clip x grows with world x (right)
    m[14] = 1.0f;  // clip w grows with world z (forward)
    CHECK(*MoveYaw(std::nullopt, m, 0.0f, 1.0f) == doctest::Approx(0.0f));
    CHECK(*MoveYaw(std::nullopt, m, 1.0f, 0.0f) == doctest::Approx(1.5707964f));
    CHECK(*MoveYaw(1.0f, m, 0.0f, 1.0f) == doctest::Approx(1.0f));
    CHECK(*MoveYaw(1.0f, m, 1.0f, 0.0f) == doctest::Approx(2.5707964f));
    CHECK_FALSE(MoveYaw(1.0f, std::nullopt, 1.0f, 0.0f));
}

TEST_CASE("form move P1: a world verb in the slot: nothing asked, no Wait either") {
    Driver d(Row("CoopForm_Wolfos"));
    Run(d, LinkPad(0.5f), 1, 10);
    for (std::uint64_t f = 11; f <= 40; ++f) {
        CHECK(NoNewAsk(d, LinkPad(0.5f), f, Slot{33, true}));  // Fall
        CHECK(NoNewAsk(d, LinkPad(0.0f), f, Slot{33, true}));
    }
}

TEST_CASE("form OnRequest: InterruptDrown (157) is left to the game only for a kind whose action root has the move") {
    using CoopEnemyFormsGame::LeftToGame;
    // The Moblin (IsDrownWhenInWater, no Drown in its action root): its Drown ask never reaches the slot, so the
    // stick's Walk is taken in a deep stream. The Stalchild's root has the move: its Drown plays as the game's own.
    CHECK_FALSE(LeftToGame(verb::kInterruptDrown, Row("CoopForm_Moblin")));
    CHECK(LeftToGame(verb::kInterruptDrown, Row("CoopForm_Stalchild")));
    for (const auto& k : kKinds) {
        CAPTURE(k.actor);
        CHECK(k.drowns == (k.actor == "CoopForm_Stalchild"));
        CHECK(LeftToGame(verb::kInterruptSmallHit, k));  // (every other world verb still runs)
        CHECK(LeftToGame(33 /* Fall */, k));
        CHECK_FALSE(LeftToGame(verb::kWalk, k));
    }
    // The Driver keeps its rule: a world verb in the slot plays whole, nothing asked over it.
    Driver d(Row("CoopForm_Stalchild"));
    Run(d, LinkPad(0.0f), 1, 5);
    CHECK(NoNewAsk(d, LinkPad(0.5f), 6, Slot{verb::kInterruptDrown, true}));
}

TEST_CASE("form move P1 M3: strip / pause menu / text / cutscene turning on with the stick held: one Wait, no more") {
    for (const char* state : {"strip", "pause menu", "text", "cutscene"}) {
        CAPTURE(state);  // (each reaches the Driver as Pad::no_input)
        Driver d(Row("CoopForm_Wolfos"));
        Run(d, LinkPad(1.0f), 1, 20);
        Pad p = LinkPad(1.0f);
        p.no_input = true;
        auto asks = Run(d, p, 21, 21, 0, verb::kRun);
        REQUIRE(asks.size() == 1);
        CHECK(asks[0].verb == verb::kWait);
        CHECK(Run(d, p, 22, 200).empty());
    }
    // The slot on our walk with no ask this frame: Wait; on 33: nothing.
    Driver d(Row("CoopForm_Wolfos"));
    Run(d, LinkPad(0.0f), 1, 5);  // Wait taken
    auto m = d.Step(LinkPad(0.0f), 6, Slot{verb::kWalk, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kWait);
    d.Answer(true, 6);
    CHECK(NoNewAsk(d, LinkPad(0.0f), 7, Slot{33, true}));
    const auto again = d.Step(LinkPad(0.0f), 8, Slot{verb::kWait, false});  // (R1 (2): Wait asked every frame)
    REQUIRE(again);
    CHECK(again->verb == verb::kWait);
    CHECK_FALSE(again->changed);
}

// fable-gate-0140c-3 S3: a nut's stun on our form (pvp-nut-stun P2 FormHeld) reaches the Driver as Pad::no_input
// (coop_enemy_forms_game.cpp Move) with the stick still held: one Wait, no walk/run/hop; stun off: the want again.
TEST_CASE("form move P1 S3: a stunned form with the stick held: one Wait, nothing asked, stun off: it walks again") {
    for (const char* row : {"CoopForm_Wolfos", "CoopForm_Tektite_Blue"}) {
        CAPTURE(row);
        Driver d(Row(row));
        Run(d, LinkPad(1.0f), 1, 20);
        Pad stunned = LinkPad(1.0f);
        stunned.no_input = true;
        const std::int32_t moving = Row(row).hop ? verb::kWait : verb::kRun;
        auto asks = Run(d, stunned, 21, 21, 0, moving);
        if (Row(row).hop) {
            // (a Tektite hops as an ability: at rest in Wait between hops, nothing to stop)
            CHECK(Count(asks, verb::kWait) <= 1);
        } else {
            REQUIRE(asks.size() == 1);
            CHECK(asks[0].verb == verb::kWait);
        }
        const auto held = Run(d, stunned, 22, 200);
        // (R1: a hop playing at the stun runs to its end, then the per-frame Wait: at most that one new Wait, no move)
        CHECK(Count(held, verb::kWait) == held.size());
        CHECK(held.size() <= 1);
        const auto after = Run(d, LinkPad(1.0f), 201, 260);
        REQUIRE_FALSE(after.empty());
        CHECK(after[0].verb != verb::kWait);
    }
}

TEST_CASE("form move P1 C3: a Tektite's stick asks the hop as an ability, the next one only at the runner's end") {
    const Kind& k = Row("CoopForm_Tektite_Blue");
    REQUIRE(k.hop);
    REQUIRE(Row("CoopForm_Tektite_Red").hop);
    REQUIRE(k.walk == verb::kRun);
    REQUIRE(k.run == 0);
    for (const Kind& each : kKinds) {
        CAPTURE(each.actor);
        CHECK(each.hop == (each.actor == "CoopForm_Tektite_Blue" || each.actor == "CoopForm_Tektite_Red"));
    }
    Driver d(k);
    std::vector<Move> asks;
    std::uint64_t taken_at = 0;
    for (std::uint64_t f = 1; f <= 100; ++f) {  // (hop 1 at 1, hop 2 at 38, twice hop 2's count ends it at 182)
        Pad p = LinkPad(0.5f);
        if (d.Playing()) {
            // design-forms-0433 F1: the first hop's clip is Jump for 36 frames, then the rest clip Wait (the runner
            // ends it there, at 37); the second hop's stays Jump, so twice its kind's count (144) is its upper bound.
            const float at = static_cast<float>(f - taken_at);
            const bool landed = asks.size() == 1 && at > 36.0f;
            p.anim_command = std::string(landed ? "Wait" : "Jump");
            p.anim_rest = landed;
            p.anim_frame = 0.0f;  // (the slot-0 frame does not advance on form bodies)
        }
        if (auto m = d.Step(p, f, Slot{asks.empty() ? verb::kWait : verb::kRun, false})) {
            if (d.AskedCarryOn()) {
                d.Answer(true, f);  // (R1: the playing hop asked again)
                continue;
            }
            asks.push_back(*m);
            d.Answer(true, f);
            taken_at = f;
        }
    }
    REQUIRE(asks.size() == 2);
    CHECK(taken_at == 38);
    CHECK(Count(asks, verb::kRun) == 2);
    CHECK(Count(asks, verb::kWait) == 0);
    CHECK(asks[0].changed);  // (asked as an ability)
    CHECK(asks[1].start_over);
    REQUIRE(asks[1].place);
    CHECK((*asks[1].place)[2] == doctest::Approx(Driver::kLeadM));
    // Let go in a hop: no Wait until the runner ends it, then Wait.
    Driver e(k);
    REQUIRE(Run(e, LinkPad(0.5f), 1, 1).size() == 1);
    for (std::uint64_t f = 2; f <= 20; ++f) {
        Pad p = LinkPad(0.0f);
        p.anim_command = std::string("Jump");
        p.anim_frame = static_cast<float>(f);
        CHECK(NoNewAsk(e, p, f, Slot{verb::kRun, false}));
    }
    std::optional<Move> wait;
    std::uint64_t at = 0;
    for (std::uint64_t f = 21; f <= 30 && !wait; ++f) {
        Pad p = LinkPad(0.0f);
        p.anim_command = std::string("Wait");  // (landed: back on the rest clip)
        p.anim_rest = true;
        p.anim_frame = 0.0f;
        wait = e.Step(p, f, Slot{verb::kRun, false});
        at = f;
    }
    REQUIRE(wait);
    CHECK(wait->verb == verb::kWait);
    CHECK(at == 21);
}

// fix-hv-combat-0152: with the stick held the next travelling hop starts as the last one ends, so a press early in a hop
// was too old (kPressKeepFrames) at every hop's end: B / Y did nothing on a moving Tektite.
TEST_CASE("hv combat: a Tektite's B / Y pressed early in a travelling hop is asked when that hop ends") {
    const Kind& k = Row("CoopForm_Tektite_Blue");
    Driver d(k);
    std::optional<Move> next;
    std::uint64_t at = 0;
    for (std::uint64_t f = 1; f <= 80 && !next; ++f) {
        Pad p = LinkPad(1.0f);
        p.attack = f == 5;
        if (d.Playing()) {
            const bool landed = f > 58;  // (the hop's clip ran its 58 frames)
            p.anim_command = std::string(landed ? "Wait" : "Jump");
            p.anim_rest = landed;
            p.anim_frame = 0.0f;
        }
        const auto m = d.Step(p, f, Slot{d.Playing() ? k.walk : verb::kWait, false});
        if (m && !d.AskedCarryOn() && f > 5) {
            next = m;
            at = f;
        }
        d.Answer(true, f);
    }
    REQUIRE(next);
    CHECK(at == 59);
    CHECK(next->verb == k.attack.verb);
}

TEST_CASE("form move P1: no kind's locomotion ask carries more than its verb and place (no desired distance)") {
    for (const Kind& k : kKinds) {
        CAPTURE(k.actor);
        Driver d(k);
        for (const Move& m : Run(d, LinkPad(1.0f), 1, 10)) {
            if (k.hop) {
                CHECK(m.changed);
                continue;
            }
            CHECK_FALSE(m.changed);
            CHECK_FALSE(m.start_over);
            CHECK(m.place.has_value());
        }
    }
}

TEST_CASE("form move P1 N9: our verb at speed 0 for 30 frames with the stick held: the STALLED line once") {
    Stall s;
    for (int i = 1; i < 30; ++i) {
        CHECK_FALSE(s.Step(true, 0.0f));
    }
    CHECK(s.Step(true, 0.0f));
    for (int i = 0; i < 100; ++i) {
        CHECK_FALSE(s.Step(true, 0.0f));
    }
    CHECK_FALSE(s.Step(true, 5.5f));  // moving again starts it over
    for (int i = 1; i < 30; ++i) {
        CHECK_FALSE(s.Step(true, 0.0f));
    }
    CHECK(s.Step(true, 0.0f));
    Stall t;
    for (int i = 0; i < 60; ++i) {
        CHECK_FALSE(t.Step(false, 0.0f));  // stick at rest or not our verb: never
    }
}

TEST_CASE("form move P1: the copies hear a locomotion verb once per change, every ability") {
    SentVerb sent;
    int told = 0;
    for (int f = 0; f < 300; ++f) {
        told += sent.Take(verb::kWalk, true) ? 1 : 0;
    }
    CHECK(told == 1);
    CHECK(sent.Take(verb::kRun, true));
    CHECK_FALSE(sent.Take(verb::kRun, true));
    CHECK(sent.Take(verb::kBasicAttack, false));
    CHECK(sent.Take(verb::kBasicAttack, false));  // (a repeated press is a new move)
    CHECK(sent.Take(verb::kRun, true));            // (after an ability the walk is told again)
    sent.Reset();
    CHECK(sent.Take(verb::kRun, true));
}

TEST_CASE("NEXT2-15 row 4: the Moblin's RushAttack runs to a place kRushAheadM off, through a near lock-on foe") {
    Driver d(Row("CoopForm_Moblin"));
    Run(d, LinkPad(0.0f), 1, 9);
    Pad p = LinkPad(0.0f);
    p.attack = true;
    auto m = d.Step(p, 10, Slot{verb::kWait, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kRushAttack);
    REQUIRE(m->place);
    CHECK((*m->place)[2] == doctest::Approx(Driver::kRushAheadM));
    Driver e(Row("CoopForm_Moblin"));
    Run(e, LinkPad(0.0f), 1, 9);
    Pad q = LinkPad(0.0f);
    q.attack = true;
    q.lock_at = std::array<float, 3>{2.0f, 0.0f, 0.0f};  // a foe 2 m to the side
    m = e.Step(q, 10, Slot{verb::kWait, false});
    REQUIRE(m);
    REQUIRE(m->place);
    CHECK((*m->place)[0] == doctest::Approx(Driver::kRushAheadM));
    CHECK((*m->place)[2] == doctest::Approx(0.0f));
}

TEST_CASE("form move P1: an ability plays with no locomotion asked, then the want on its end frame") {
    const Kind& k = Row("CoopForm_Wolfos");
    REQUIRE(k.attack_frames == 60);
    Driver d(k);
    Run(d, LinkPad(0.0f), 1, 9);
    Pad p = LinkPad(0.0f);
    p.attack = true;
    auto m = d.Step(p, 10, Slot{verb::kWait, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kBasicAttack);
    CHECK(m->changed);
    CHECK_FALSE(m->start_over);
    REQUIRE(m->place);
    CHECK((*m->place)[2] == doctest::Approx(Driver::kAbilityAheadM));  // just ahead of his facing
    d.Answer(true, 10);
    CHECK(d.Playing());
    // The stick is held meanwhile (anim unread): nothing asked for its 60 frames.
    CHECK(Run(d, LinkPad(1.0f), 11, 69, verb::kBasicAttack).empty());
    m = d.Step(LinkPad(1.0f), 70, Slot{verb::kBasicAttack, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kRun);  // the want, at once (no Wait between)
    const auto ended = d.TakeEnded();
    REQUIRE(ended);
    CHECK(ended->verb == verb::kBasicAttack);
    CHECK(ended->frames == 60);
    CHECK(ended->by == Driver::EndBy::count);
    CHECK(ended->unread);  // (the caller's "form anim: UNREAD kind K" line)
    CHECK(ended->seen);
    d.Answer(true, 70);
    p = LinkPad(1.0f);
    p.attack = true;
    m = d.Step(p, 80, Slot{verb::kRun, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kBasicAttack);
    CHECK(m->start_over);
    // At a lock-on target, before his facing.
    Driver e(k);
    p = LinkPad(0.0f);
    p.attack = true;
    p.lock_at = std::array<float, 3>{-3, 0, 7};
    m = e.Step(p, 1);
    REQUIRE(m);
    CHECK(*m->place == std::array<float, 3>{-3, 0, 7});
    // A kind asked with no place (P1's Stalchild) stays so.
    Driver s;
    m = s.Step(p, 1);
    REQUIRE(m);
    CHECK(m->verb == verb::kBasicAttack);
    CHECK_FALSE(m->place);
}

TEST_CASE("enemy forms P2 native: one press kept for a move's end when at most kPressKeepFrames old") {
    const Kind& k = Row("CoopForm_Wolfos");
    for (const std::uint64_t at : {std::uint64_t{30}, std::uint64_t{60}}) {
        Driver d(k);
        Run(d, LinkPad(0.0f), 1, 9);
        Pad p = LinkPad(0.0f);
        p.attack = true;
        REQUIRE(d.Step(p, 10, Slot{verb::kWait, false}));
        d.Answer(true, 10);  // plays to 70
        CHECK(NoNewAsk(d, p, at, Slot{verb::kBasicAttack, false}));  // pressed while it plays
        CHECK(Run(d, LinkPad(0.0f), at + 1, 69, verb::kBasicAttack).empty());
        const auto m = d.Step(LinkPad(0.0f), 70, Slot{verb::kBasicAttack, false});
        REQUIRE(m);
        if (at == 60) {
            CHECK(m->verb == verb::kBasicAttack);  // 10 frames old: asked
            CHECK(m->start_over);
        } else {
            CHECK(m->verb == verb::kWait);  // 40 frames old: dropped, the want asked
        }
    }
}

TEST_CASE("enemy forms P2 native: a hide kind sinks on A, sunk no locomotion, rises on A") {
    const Kind& k = kKinds[0];  // the Stalchild: A sinks (96), A again rises (95)
    REQUIRE(k.a_frames == 72);
    Driver d(k);
    Run(d, LinkPad(0.0f), 1, 4);
    Pad p = LinkPad(0.0f);
    p.sink = true;
    auto m = d.Step(p, 5, Slot{verb::kWait, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kDisappear);
    CHECK_FALSE(m->place);
    d.Answer(true, 5);
    CHECK(d.Sunk());
    CHECK(Run(d, LinkPad(1.0f), 6, 79, verb::kDisappear).empty());  // sinking, then sunk: nothing asked
    Pad b = LinkPad(1.0f);
    b.attack = true;
    CHECK(NoNewAsk(d, b, 80, Slot{verb::kDisappear, false}));  // B does nothing sunk
    p = LinkPad(1.0f);
    p.sink = true;
    m = d.Step(p, 90, Slot{verb::kDisappear, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kAppear);
    d.Answer(true, 90);
    CHECK_FALSE(d.Sunk());
    CHECK(Run(d, LinkPad(1.0f), 91, 161, verb::kAppear).empty());
    m = d.Step(LinkPad(1.0f), 162, Slot{verb::kAppear, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kWalk);  // (R1: the Stalchild walks at full stick)
}

TEST_CASE("enemy forms P2 native: a hit reaction plays whole, nothing asked until it leaves") {
    Driver d(Row("CoopForm_Wolfos"));
    Run(d, LinkPad(0.0f), 1, 9);
    Pad p = LinkPad(1.0f);
    p.attack = true;
    for (std::uint64_t f = 10; f < 20; ++f) {
        CHECK(NoNewAsk(d, p, f, Slot{verb::kInterruptSmallHit, true}));
        p.attack = false;
    }
    const auto m = d.Step(LinkPad(1.0f), 20, Slot{verb::kWait, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kBasicAttack);  // the press kept for its end (10 frames old)
}

TEST_CASE("enemy forms P2 native: a made form asks its Appear first, it plays kAppearFrames, then the want") {
    const Kind& k = Row("CoopForm_Wolfos");
    REQUIRE(k.appear == verb::kAppear);
    Driver d(k);
    d.Start();
    auto m = d.Step(LinkPad(1.0f), 1, Slot{verb::kWait, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kAppear);
    d.Answer(false, 1);  // busy: asked again
    m = d.Step(LinkPad(1.0f), 2, Slot{verb::kWait, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kAppear);
    d.Answer(true, 2);
    CHECK(Run(d, LinkPad(1.0f), 3, 2 + Driver::kAppearFrames - 1, verb::kAppear).empty());
    m = d.Step(LinkPad(1.0f), 2 + Driver::kAppearFrames, Slot{verb::kAppear, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kRun);
    // A kind without Appear, at rest on a slot already on Wait: no Appear, only the per-frame Wait (R1 (2)).
    Driver r(Row("CoopForm_ReDead"));
    r.Start();
    const auto rest = r.Step(LinkPad(0.0f), 1, Slot{verb::kWait, false});
    REQUIRE(rest);
    CHECK(rest->verb == verb::kWait);
    // A refused Appear is dropped: the next Step asks the want.
    Driver e(k);
    e.Start();
    REQUIRE(e.Step(LinkPad(0.0f), 1)->verb == verb::kAppear);
    e.Refused();
    m = e.Step(LinkPad(0.0f), 2);
    REQUIRE(m);
    CHECK(m->verb == verb::kWait);
    CHECK_FALSE(e.Playing());
    for (const Kind& each : kKinds) {
        CHECK((each.appear == 0 || each.appear == verb::kAppear));
    }
}

// design-forms-pvp-hit P2: a PvP strike applied on our form asks its small-hit reaction once (Pad::hit), cutting an
// ability that plays; it plays kHitFrames with nothing asked, then the want. A kind whose root refused it never asks
// it again.
TEST_CASE("forms pvp hit P2: a hit on our form asks its small-hit reaction once, then the want") {
    const Kind& k = Row("CoopForm_Wolfos");
    Driver d(k);
    const auto running = Run(d, LinkPad(1.0f), 1, 20);
    CHECK(Count(running, verb::kRun) == running.size());  // (asked every frame)
    Pad hit = LinkPad(1.0f);
    hit.hit = true;
    auto m = d.Step(hit, 41, Slot{verb::kRun, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kInterruptSmallHit);
    CHECK_FALSE(m->place);  // (a reaction goes nowhere)
    d.Answer(true, 41);
    CHECK(d.Playing());
    CHECK(Run(d, LinkPad(1.0f), 42, 41 + Driver::kHitFrames - 1, verb::kInterruptSmallHit).empty());
    m = d.Step(LinkPad(1.0f), 41 + Driver::kHitFrames, Slot{verb::kInterruptSmallHit, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kRun);  // the want again
    d.Answer(true, 41 + Driver::kHitFrames);
    Pad attack = LinkPad(0.0f);
    attack.attack = true;
    const std::uint64_t f = 100;
    m = d.Step(attack, f, Slot{verb::kRun, false});
    REQUIRE(m);
    REQUIRE(m->verb == k.attack.verb);
    d.Answer(true, f);
    hit = LinkPad(0.0f);
    hit.hit = true;
    m = d.Step(hit, f + 3, Slot{k.attack.verb, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kInterruptSmallHit);
    const auto ended = d.TakeEnded();
    REQUIRE(ended);
    CHECK(ended->verb == k.attack.verb);
    CHECK(ended->by == Driver::EndBy::hit);

    // Refused by the game (its action root lacks it): never asked again for this form; the hearts path is the glue's.
    d.Refused();
    CHECK(d.HitRefused());
    m = d.Step(hit, f + 10, Slot{verb::kWait, false});
    CHECK((!m || m->verb != verb::kInterruptSmallHit));
}

// fix-torch-slug-glide-stuck-0144 F1: a reaction the game put in the slot over an ability (a Repelled, a real enemy's
// hit) ends it: never asked again over it (the carry-on re-asked 112 over 146 42 times); a press is kept for after.
TEST_CASE("forms glide-stuck F1: a reaction in the slot ends the playing ability, nothing asked, the press kept") {
    const Kind& k = Row("CoopForm_Wolfos");
    Driver d(k);
    Run(d, LinkPad(0.0f), 1, 5);
    Pad attack = LinkPad(0.0f);
    attack.attack = true;
    auto m = d.Step(attack, 10, Slot{verb::kWait, false});
    REQUIRE(m);
    REQUIRE(m->verb == k.attack.verb);
    d.Answer(true, 10);
    for (std::uint64_t f = 11; f <= 14; ++f) {
        m = d.Step(LinkPad(0.0f), f, Slot{k.attack.verb, false});
        REQUIRE(m);
        CHECK(d.AskedCarryOn());  // (carried on while it plays)
        d.Answer(true, f);
    }
    // Land / Fall during the ability (a jump move meets them by design): carried on as today.
    for (std::uint64_t f = 15; f <= 16; ++f) {
        m = d.Step(LinkPad(0.0f), f, Slot{f == 15 ? 33 : 32, true, false});
        REQUIRE(m);
        CHECK(d.AskedCarryOn());
        d.Answer(true, f);
    }
    CHECK(d.Playing());
    // The game's Repelled in the slot, a press made the same frame: ended by the world, nothing asked.
    attack.attack = true;
    CHECK_FALSE(d.Step(attack, 17, Slot{verb::kInterruptRepelled, true, true}));
    CHECK_FALSE(d.Playing());
    const auto ended = d.TakeEnded();
    REQUIRE(ended);
    CHECK(ended->verb == k.attack.verb);
    CHECK(ended->by == Driver::EndBy::world);
    // The reaction plays on (not finished): nothing asked, no carry-on, no Wait.
    for (std::uint64_t f = 18; f <= 40; ++f) {
        CHECK_FALSE(d.Step(LinkPad(1.0f), f, Slot{verb::kInterruptRepelled, true, true}));
    }
    // The slot left it by itself: the kept press is too old (kPressKeepFrames); the stick's run is asked.
    m = d.Step(LinkPad(1.0f), 41, Slot{verb::kWait, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kRun);
}

TEST_CASE("forms glide-stuck F1: our own small hit and a reaction there at the ask do not end the move") {
    const Kind& k = Row("CoopForm_Wolfos");
    Driver d(k);
    Run(d, LinkPad(0.0f), 1, 5);
    Pad hit = LinkPad(0.0f);
    hit.hit = true;
    auto m = d.Step(hit, 10, Slot{verb::kWait, false});
    REQUIRE(m);
    REQUIRE(m->verb == verb::kInterruptSmallHit);
    d.Answer(true, 10);
    for (std::uint64_t f = 11; f < 10 + Driver::kHitFrames; ++f) {
        CHECK_FALSE(d.Step(LinkPad(0.0f), f, Slot{verb::kInterruptSmallHit, true, true}));
        CHECK(d.Playing());
    }
    // An attack asked while a finished Repelled still holds the slot (F2): the 146 there at its ask does not end it.
    Driver e(k);
    Run(e, LinkPad(0.0f), 1, 5);
    Pad attack = LinkPad(0.0f);
    attack.attack = true;
    attack.world_done = true;
    m = e.Step(attack, 10, Slot{verb::kInterruptRepelled, true, true});
    REQUIRE(m);
    REQUIRE(m->verb == k.attack.verb);
    REQUIRE(e.LeftReaction() == std::optional<std::int32_t>(verb::kInterruptRepelled));
    e.Answer(true, 10);
    m = e.Step(LinkPad(0.0f), 11, Slot{verb::kInterruptRepelled, true, true});
    CHECK(e.Playing());
    CHECK((m && e.AskedCarryOn()));
    e.Answer(true, 11);
    m = e.Step(LinkPad(0.0f), 12, Slot{k.attack.verb, false});
    CHECK(e.Playing());
    e.Answer(true, 12);
    // Once its verb was seen, the same reaction again is a new one: ended.
    CHECK_FALSE(e.Step(LinkPad(0.0f), 13, Slot{verb::kInterruptRepelled, true, true}));
    CHECK_FALSE(e.Playing());
    const auto ended = e.TakeEnded();
    REQUIRE(ended);
    CHECK(ended->by == Driver::EndBy::world);
}

// fix-torch-slug-glide-stuck-0144 F2: a FINISHED reaction still in the slot (Pad::world_done) is left as after any
// ended move: Wait at rest (its slow-down: no glide), the stick's walk, a kept press; never after InterruptDie; not
// finished: nothing (today's rule).
TEST_CASE("forms glide-stuck F2: a finished reaction in the slot is left: Wait at rest, the walk, the press, never Die") {
    const Kind& k = Row("CoopForm_Wolfos");
    Driver d(k);
    Run(d, LinkPad(0.0f), 1, 5);
    const Slot repelled{verb::kInterruptRepelled, true, true};
    CHECK_FALSE(d.Step(LinkPad(0.0f), 6, repelled));
    CHECK_FALSE(d.LeftReaction());
    Pad done = LinkPad(0.0f);
    done.world_done = true;
    auto m = d.Step(done, 7, repelled);
    REQUIRE(m);
    CHECK(m->verb == verb::kWait);
    CHECK(d.LeftReaction() == std::optional<std::int32_t>(verb::kInterruptRepelled));
    d.Answer(true, 7);
    Pad walk = LinkPad(0.5f);
    walk.world_done = true;
    m = d.Step(walk, 8, repelled);
    REQUIRE(m);
    CHECK(m->verb == k.walk);
    d.Answer(true, 8);
    // A press kept while the reaction played is asked once it finished.
    Driver e(k);
    Run(e, LinkPad(0.0f), 1, 5);
    Pad attack = LinkPad(0.0f);
    attack.attack = true;
    CHECK_FALSE(e.Step(attack, 6, repelled));
    m = e.Step(done, 8, repelled);
    REQUIRE(m);
    CHECK(m->verb == k.attack.verb);
    // InterruptDie (even "finished") and Fall: never left.
    Driver f(k);
    Run(f, LinkPad(0.0f), 1, 5);
    CHECK_FALSE(f.Step(done, 6, Slot{verb::kInterruptDie, true, true}));
    CHECK_FALSE(f.LeftReaction());
    Pad fall = LinkPad(0.5f);
    fall.world_done = true;  // (review: Land / Fall are never left, even with a finished word)
    CHECK_FALSE(f.Step(fall, 7, Slot{33, true, false}));
    CHECK_FALSE(f.LeftReaction());
    CHECK_FALSE(f.Step(fall, 8, Slot{32, true, false}));
    CHECK_FALSE(f.LeftReaction());
}

// fix-hv-stuck-form: a Tektite form hit by a Hero stood in InterruptSmallHit for good. The game asks the hit each frame
// while it plays, its finished word shows for one frame, then nothing runs it (word 4): over all the same.
TEST_CASE("forms hit stuck: a hit nothing runs any more is over, and the form attacks again") {
    const Kind& k = Row("CoopForm_Tektite_Blue");
    const Slot hit{verb::kInterruptSmallHit, true, true};
    Driver d(k);
    Run(d, LinkPad(0.0f), 1, 5);
    ReactionEnd end;
    std::uint64_t frame = 6, asks = 0;
    const auto step = [&](std::uint32_t word, bool attack) {
        end.Step(hit.verb, word, asks);
        Pad p = LinkPad(0.0f);
        p.attack = attack;
        p.world_done = end.Done();
        return d.Step(p, frame++, hit);
    };
    for (int i = 0; i < 20; ++i) {
        ++asks;
        CHECK_FALSE(step(i % 2 == 0 ? 0 : 4, false));  // (playing: the game's asks go on)
    }
    CHECK_FALSE(step(2, false));
    for (std::uint64_t i = 2; i < ReactionEnd::kIdleFrames; ++i) {
        CHECK_FALSE(step(4, false));
    }
    const auto m = step(4, true);
    REQUIRE(m);
    CHECK(m->verb == k.attack.verb);
    // A new hit plays again; a freeze that stands still is the game's, not over.
    ++asks;
    CHECK_FALSE(step(0, false));
    ReactionEnd frozen;
    for (int i = 0; i < 100; ++i) frozen.Step(148, 4, 1);
    CHECK_FALSE(frozen.Done());
    // A Repelled whose finished word never shows on two frames in a row (4 / 2 by turns) is over too; not while asked.
    ReactionEnd repelled;
    std::uint64_t repels = 0;
    for (int i = 0; i < 100; ++i) repelled.Step(verb::kInterruptRepelled, i % 2 == 0 ? 4 : 2, ++repels);
    CHECK_FALSE(repelled.Done());
    for (std::uint64_t i = 0; i < ReactionEnd::kIdleFrames; ++i) {
        CHECK_FALSE(repelled.Done());
        repelled.Step(verb::kInterruptRepelled, i % 2 == 0 ? 4 : 2, repels);
    }
    CHECK(repelled.Done());
    // A death is never cut by the count.
    ReactionEnd dying;
    for (int i = 0; i < 100; ++i) dying.Step(verb::kInterruptDie, 4, 1);
    CHECK_FALSE(dying.Done());
}

// fix-torch-slug-glide-stuck-0144 F3: the victim's guard asks the Repelled once (Pad::repel), as Pad::hit asks the
// small hit: it cuts what plays, plays kHitFrames, then the want; refused for good: never asked again.
TEST_CASE("forms glide-stuck F3: AskRepelled asks the Repelled once, then the want, never once refused") {
    const Kind& k = Row("CoopForm_Wolfos");
    Driver d(k);
    Run(d, LinkPad(0.0f), 1, 5);
    Pad attack = LinkPad(0.0f);
    attack.attack = true;
    REQUIRE(d.Step(attack, 10, Slot{verb::kWait, false})->verb == k.attack.verb);
    d.Answer(true, 10);
    Pad repel = LinkPad(0.0f);
    repel.repel = true;
    auto m = d.Step(repel, 12, Slot{k.attack.verb, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kInterruptRepelled);
    CHECK_FALSE(m->place);
    const auto ended = d.TakeEnded();
    REQUIRE(ended);
    CHECK(ended->by == Driver::EndBy::hit);
    d.Answer(true, 12);
    for (std::uint64_t f = 13; f < 12 + Driver::kHitFrames; ++f) {
        CHECK_FALSE(d.Step(LinkPad(1.0f), f, Slot{verb::kInterruptRepelled, true, true}));  // (ours: no F1 end)
    }
    // Its count ends it with the game's Repelled finished in the slot (F2): the want.
    Pad after = LinkPad(1.0f);
    after.world_done = true;
    m = d.Step(after, 12 + Driver::kHitFrames, Slot{verb::kInterruptRepelled, true, true});
    REQUIRE(m);
    CHECK(m->verb == verb::kRun);
    // A hit the same frame goes first.
    Driver h(k);
    Run(h, LinkPad(0.0f), 1, 5);
    Pad both = LinkPad(0.0f);
    both.hit = true;
    both.repel = true;
    CHECK(h.Step(both, 6, Slot{verb::kWait, false})->verb == verb::kInterruptSmallHit);
    // Refused by the kind's root: never again.
    Driver e(k);
    Run(e, LinkPad(0.0f), 1, 5);
    REQUIRE(e.Step(repel, 6, Slot{verb::kWait, false})->verb == verb::kInterruptRepelled);
    e.Refused();
    CHECK(e.RepelRefused());
    m = e.Step(repel, 7, Slot{verb::kWait, false});
    CHECK((!m || m->verb != verb::kInterruptRepelled));
}

TEST_CASE("forms glide-stuck: a reaction is every Interrupt verb, never Land / Fall") {
    using CoopEnemyFormsGame::ReactionVerb;
    for (const auto v : CoopEnemyFormsGame::kInterruptVerbs) {
        CHECK(ReactionVerb(v));
    }
    CHECK_FALSE(ReactionVerb(32));
    CHECK_FALSE(ReactionVerb(33));
    CHECK_FALSE(ReactionVerb(verb::kWait));
    CHECK_FALSE(ReactionVerb(verb::kBasicAttack));
}

TEST_CASE("form move P1: a refused move is never asked every frame") {
    Driver e(Row("CoopForm_Wolfos"));
    Pad q = LinkPad(0.0f);
    q.attack = true;
    REQUIRE(e.Step(q, 1, Slot{verb::kWait, false})->verb == verb::kBasicAttack);
    e.Refused();
    const auto m = e.Step(LinkPad(0.0f), 2, Slot{verb::kWalk, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kWait);  // (the want, never the refused attack)
    // A refused Wait with the slot still on our walk: not asked again every frame.
    e.Refused();
    int asks = 0;
    for (std::uint64_t f = 3; f <= 40; ++f) {
        if (e.Step(LinkPad(0.0f), f, Slot{verb::kWalk, false})) {
            ++asks;
            e.Refused();
        }
    }
    CHECK(asks == 0);
}

TEST_CASE("enemy forms P2 native: every kind's moves have a frame count (design-form-actions-all P1: kept counts)") {
    for (const Kind& k : kKinds) {
        CAPTURE(k.actor);
        CHECK(k.attack_frames != 0);  // (Y always has a move; a 0 count of another button plays attack_frames)
        CHECK((k.Hides() ? k.a_frames != 0 : true));
        // (the old ms at 60 a second: whole frames between 0.5 s and 2 s)
        for (const std::uint64_t f : {k.attack_frames, k.a_frames, k.r_frames}) {
            CHECK((f == 0 || (f >= 30 && f <= 120)));
        }
        const Driver d(k);
        for (const auto b : {Driver::Button::attack, Driver::Button::attack2, Driver::Button::special,
                             Driver::Button::jump, Driver::Button::evade, Driver::Button::pose}) {
            CHECK(d.CountFor(b) >= 30);
        }
    }
}

// design-form-move P1 (5): an ability ends with the form's own animation (else its kind's count).
namespace {
// Takes Wolfos's attack (60 frames) at frame 10 after standing; the Driver.
Driver Attacking(float stick = 0.0f) {
    Driver d(Row("CoopForm_Wolfos"));
    Run(d, LinkPad(stick), 1, 9);
    Pad p = LinkPad(stick);
    p.attack = true;
    REQUIRE(d.Step(p, 10, Slot{verb::kWait, false}));
    d.Answer(true, 10);
    REQUIRE(d.Playing());
    return d;
}
Pad AnimPad(float stick, std::optional<std::string> command, std::optional<float> frame, bool rest = false) {
    Pad p = LinkPad(stick);
    p.anim_command = std::move(command);
    p.anim_frame = frame;
    p.anim_rest = rest;
    return p;
}
}  // namespace

// design-forms-0433 F1 (rows 478 + 477): the owner's build cut every move at 12 frames by "frame held"; the slot-0
// frame does not advance on form bodies. A move now ends back on a rest clip.
TEST_CASE("forms-0433 F1: a constant frame no longer ends a move, it ends when the clip is back on a rest clip") {
    Driver d = Attacking();
    // Frames 11..13 still the Wait clip (the ask settles), then the move's own clip with a frame that never moves.
    for (std::uint64_t f = 11; f <= 13; ++f) {
        CHECK(NoNewAsk(d, AnimPad(0.0f, "Wait", 0.0f, true), f, Slot{verb::kBasicAttack, false}));
    }
    for (std::uint64_t f = 14; f <= 54; ++f) {
        CAPTURE(f);
        CHECK(NoNewAsk(d, AnimPad(0.0f, "Attack", 7.0f), f, Slot{verb::kBasicAttack, false}));
    }
    const auto m = d.Step(AnimPad(0.0f, "Wait", 7.0f, true), 55, Slot{verb::kBasicAttack, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kWait);
    const auto ended = d.TakeEnded();
    REQUIRE(ended);
    CHECK(ended->by == Driver::EndBy::rest);
    CHECK(ended->frames == 45);
    CHECK_FALSE(ended->unread);
    REQUIRE(ended->command);
    CHECK(*ended->command == "Attack");
    REQUIRE(ended->frame);
    CHECK(*ended->frame == 7.0f);
}

TEST_CASE("forms-0433 F1: a move of several clips ends at the rest clip, not at its first clip change") {
    Driver d = Attacking();
    const char* clips[] = {"Jump_St", "JumpVertical", "Land"};
    for (std::uint64_t f = 11; f <= 40; ++f) {
        CAPTURE(f);
        CHECK(NoNewAsk(d, AnimPad(0.0f, clips[(f - 11) / 10], 0.0f), f, Slot{verb::kBasicAttack, false}));
    }
    REQUIRE(d.Step(AnimPad(0.0f, "Walk", 0.0f, true), 41, Slot{verb::kBasicAttack, false}));
    const auto ended = d.TakeEnded();
    REQUIRE(ended);
    CHECK(ended->by == Driver::EndBy::rest);
    CHECK(*ended->command == "Jump_St");
}

TEST_CASE("forms-0433 F1: never before 12 frames, a rest clip with no move clip seen does not end it") {
    {
        Driver d = Attacking();
        for (std::uint64_t f = 11; f <= 14; ++f) {
            CHECK(NoNewAsk(d, AnimPad(0.0f, "Attack", 0.0f), f, Slot{verb::kBasicAttack, false}));
        }
        for (std::uint64_t f = 15; f <= 21; ++f) {
            CAPTURE(f);
            CHECK(NoNewAsk(d, AnimPad(0.0f, "Wait", 0.0f, true), f, Slot{verb::kBasicAttack, false}));
        }
        REQUIRE(d.Step(AnimPad(0.0f, "Wait", 0.0f, true), 22, Slot{verb::kBasicAttack, false}));
        const auto ended = d.TakeEnded();
        CHECK(ended->by == Driver::EndBy::rest);
        CHECK(ended->frames == Driver::kAnimMinFrames);
    }
    {
        // Only the rest clip ever shows (the move's clip never reached slot 0): the kind's plain count (60) ends it
        // (design-forms-487 P1 (4) + review-0140-l B1: round 2's 2 x is gone).
        Driver d = Attacking();
        for (std::uint64_t f = 11; f <= 69; ++f) {
            CHECK(NoNewAsk(d, AnimPad(0.0f, "Wait", 0.0f, true), f, Slot{verb::kBasicAttack, false}));
        }
        REQUIRE(d.Step(AnimPad(0.0f, "Wait", 0.0f, true), 70, Slot{verb::kBasicAttack, false}));
        const auto ended = d.TakeEnded();
        CHECK(ended->by == Driver::EndBy::count);
        CHECK_FALSE(ended->unread);
        CHECK_FALSE(ended->command);
    }
}

TEST_CASE("forms-0433 F1 round 2: an empty command is neither rest nor non-rest") {
    Driver d = Attacking();
    // Empty names then the rest clip: no move clip was seen, so the rest clip does not end it.
    for (std::uint64_t f = 11; f <= 30; ++f) {
        CHECK(NoNewAsk(d, AnimPad(0.0f, "", 0.0f), f, Slot{verb::kBasicAttack, false}));
    }
    CHECK(NoNewAsk(d, AnimPad(0.0f, "Wait", 0.0f, true), 31, Slot{verb::kBasicAttack, false}));
    // The move's clip, an empty frame between, then the rest clip: ends at the rest clip.
    CHECK(NoNewAsk(d, AnimPad(0.0f, "Attack", 0.0f), 32, Slot{verb::kBasicAttack, false}));
    CHECK(NoNewAsk(d, AnimPad(0.0f, "", 0.0f), 33, Slot{verb::kBasicAttack, false}));
    REQUIRE(d.Step(AnimPad(0.0f, "Wait", 0.0f, true), 34, Slot{verb::kBasicAttack, false}));
    const auto ended = d.TakeEnded();
    CHECK(ended->by == Driver::EndBy::rest);
    CHECK(*ended->command == "Attack");
}

TEST_CASE("forms-0433 F1: the result word 2 / 3 ends a move from 12 frames") {
    Driver d = Attacking();
    for (std::uint64_t f = 11; f <= 21; ++f) {
        Pad p = AnimPad(0.0f, "Attack", 0.0f);
        p.result_done = f == 15;  // (too early: ignored)
        CHECK(NoNewAsk(d, p, f, Slot{verb::kBasicAttack, false}));
    }
    Pad p = AnimPad(0.0f, "Attack", 0.0f);
    p.result_done = true;
    REQUIRE(d.Step(p, 22, Slot{verb::kBasicAttack, false}));
    CHECK(d.TakeEnded()->by == Driver::EndBy::result);
}

TEST_CASE("forms-0433 F1 (row 477): a second press during a move gives exactly one more ask, after its end") {
    Driver d = Attacking();
    std::vector<Move> asks;
    for (std::uint64_t f = 11; f <= 110; ++f) {  // (the kept bite, from 51, shows only Wait: its count ends it at 111)
        const bool rest = f >= 51;  // (the bite's clip from 11 to 50, then Wait)
        Pad p = AnimPad(0.0f, rest ? "Wait" : "Attack", 3.0f, rest);
        p.attack = f == 20 || f == 35;  // (two more presses mid-bite: the newest is kept)
        if (auto m = d.Step(p, f, Slot{d.Playing() ? verb::kBasicAttack : verb::kWait, false})) {
            if (d.AskedCarryOn()) {
                d.Answer(true, f);  // (R1: the playing bite asked again)
                continue;
            }
            CAPTURE(f);
            CHECK(f >= 51);
            asks.push_back(*m);
            d.Answer(true, f);
        }
    }
    REQUIRE(asks.size() == 1);
    CHECK(asks[0].verb == verb::kBasicAttack);
    CHECK(asks[0].start_over);
}

TEST_CASE("form move P1: an unread animation and a read one both end by the kind's plain count (forms-487 B1)") {
    {
        Driver d = Attacking();
        for (std::uint64_t f = 11; f <= 69; ++f) {
            CAPTURE(f);
            CHECK(NoNewAsk(d, AnimPad(0.0f, "Attack", static_cast<float>(f)), f, Slot{verb::kBasicAttack, false}));
        }
        REQUIRE(d.Step(AnimPad(0.0f, "Attack", 70.0f), 70, Slot{verb::kBasicAttack, false}));
        const auto ended = d.TakeEnded();
        CHECK(ended->by == Driver::EndBy::count);
        CHECK_FALSE(ended->unread);
    }
    {
        Driver d = Attacking();
        CHECK(Run(d, LinkPad(0.0f), 11, 69, verb::kBasicAttack).empty());
        REQUIRE(d.Step(LinkPad(0.0f), 70, Slot{verb::kBasicAttack, false}));
        const auto ended = d.TakeEnded();
        REQUIRE(ended);
        CHECK(ended->by == Driver::EndBy::count);
        CHECK(ended->unread);
        CHECK_FALSE(ended->command);
    }
}

// design-forms-487 P1 (row 487): a move ends on the game's own "current command finished" flag (Pad::anim_done),
// after it read false once, true on Driver::kClipSettleFrames frames with no command change; else the plain count.
namespace {
Pad DonePad(const char* command, std::optional<bool> done) {
    Pad p = AnimPad(0.0f, std::string(command), 10.0f);
    p.anim_done = done;
    return p;
}
}  // namespace

TEST_CASE("forms-487 P1: flag false for 30 frames then true ends the move by the flag after the settle wait") {
    Driver d = Attacking();  // (asked at 10; Wolfos attack count 60)
    for (std::uint64_t f = 11; f <= 40; ++f) {
        CAPTURE(f);
        CHECK(NoNewAsk(d, DonePad("Attack", false), f, Slot{verb::kBasicAttack, false}));
    }
    // True from 41: the wait runs 41, 42; it ends at 43 (41 + kClipSettleFrames).
    static_assert(Driver::kClipSettleFrames == 2);
    CHECK(NoNewAsk(d, DonePad("Attack", true), 41, Slot{verb::kBasicAttack, false}));
    CHECK(NoNewAsk(d, DonePad("Attack", true), 42, Slot{verb::kBasicAttack, false}));
    const auto m = d.Step(DonePad("Attack", true), 43, Slot{verb::kBasicAttack, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kWait);  // (straight back to standing: no held pose)
    const auto ended = d.TakeEnded();
    REQUIRE(ended);
    CHECK(ended->by == Driver::EndBy::clip);
    CHECK(ended->frames == 33);
    REQUIRE(ended->clip_done);
    CHECK(*ended->clip_done);
    REQUIRE(ended->first_not_done);
    CHECK(*ended->first_not_done == 1);
    REQUIRE(ended->clips.size() == 1);
    CHECK(ended->clips[0] == "Attack");
}

TEST_CASE("forms-487 P1: a flag true from the ask on (the command before's) never ends it: plain count") {
    Driver d = Attacking();
    for (std::uint64_t f = 11; f <= 69; ++f) {
        CAPTURE(f);
        CHECK(NoNewAsk(d, DonePad("Attack", true), f, Slot{verb::kBasicAttack, false}));
    }
    REQUIRE(d.Step(DonePad("Attack", true), 70, Slot{verb::kBasicAttack, false}));
    const auto ended = d.TakeEnded();
    CHECK(ended->by == Driver::EndBy::count);
    CHECK(ended->frames == 60);
    CHECK_FALSE(ended->first_not_done);
}

TEST_CASE("forms-487 P1 + owner5c-u8 (2): an unread flag ends by the plain count, a flag false for ever by 4 x") {
    for (const std::optional<bool> done : {std::optional<bool>{}, std::optional<bool>{false}}) {
        const std::uint64_t count = done ? Driver::kHoldBoundTimes * 60 : 60;
        Driver d = Attacking();
        for (std::uint64_t f = 11; f < 10 + count; ++f) {
            CHECK(NoNewAsk(d, DonePad("Attack", done), f, Slot{verb::kBasicAttack, false}));
        }
        REQUIRE(d.Step(DonePad("Attack", done), 10 + count, Slot{verb::kBasicAttack, false}));
        const auto ended = d.TakeEnded();
        CHECK(ended->by == Driver::EndBy::count);
        CHECK(ended->frames == count);
        CHECK(ended->clip_done == done);
    }
}

TEST_CASE("row 4 2026-12-09: a move whose action still runs (result word 4, its own clip on) is not cut by the plain count") {
    // NEXT2-19/21: the Moblin's RushAttack ran Wait, Find, Run_St with result word 4 and was cut at its count (92
    // frames), before the charge. Flag true (unread before), result 4: the bound is kHoldBoundTimes x the count.
    Driver d = Attacking();
    const auto pad = [](const char* clip, std::optional<std::uint32_t> word) {
        Pad p = DonePad(clip, true);
        p.result_word = word;
        return p;
    };
    for (std::uint64_t f = 11; f < 10 + Driver::kHoldBoundTimes * 60; ++f) {
        CAPTURE(f);
        REQUIRE(NoNewAsk(d, pad(f < 40 ? "Find" : "Run_St", 4u), f, Slot{verb::kBasicAttack, false}));
    }
    REQUIRE(d.Step(pad("Run_St", 4u), 10 + Driver::kHoldBoundTimes * 60, Slot{verb::kBasicAttack, false}));
    const auto ended = d.TakeEnded();
    REQUIRE(ended);
    CHECK(ended->by == Driver::EndBy::count);
    CHECK(ended->frames == Driver::kHoldBoundTimes * 60);
    // Another result word (or none): the plain count, as before.
    Driver e = Attacking();
    for (std::uint64_t f = 11; f < 70; ++f) {
        REQUIRE(NoNewAsk(e, pad("Find", 1u), f, Slot{verb::kBasicAttack, false}));
    }
    REQUIRE(e.Step(pad("Find", 1u), 70, Slot{verb::kBasicAttack, false}));
    CHECK(e.TakeEnded()->frames == 60);
}

TEST_CASE("forms-487 P1: a flag true early (after a false) does not end the move before 12 frames") {
    Driver d = Attacking();
    CHECK(NoNewAsk(d, DonePad("Attack", false), 11, Slot{verb::kBasicAttack, false}));
    for (std::uint64_t f = 12; f <= 21; ++f) {  // (move frames 2..11)
        CAPTURE(f);
        CHECK(NoNewAsk(d, DonePad("Attack", true), f, Slot{verb::kBasicAttack, false}));
    }
    REQUIRE(d.Step(DonePad("Attack", true), 22, Slot{verb::kBasicAttack, false}));  // frame 12: waited long enough
    const auto ended = d.TakeEnded();
    CHECK(ended->by == Driver::EndBy::clip);
    CHECK(ended->frames == Driver::kAnimMinFrames);
}

TEST_CASE("forms-487 P1 step 8: a next clip within the settle wait restarts it, each change is told once") {
    Driver d = Attacking();
    for (std::uint64_t f = 11; f <= 30; ++f) {
        CHECK(NoNewAsk(d, DonePad("Jump_St", false), f, Slot{verb::kBasicAttack, false}));
    }
    CHECK_FALSE(d.TakeClipChange());
    CHECK(NoNewAsk(d, DonePad("Jump_St", true), 31, Slot{verb::kBasicAttack, false}));  // the start clip is over
    // The move's next clip comes one frame later (its flag false while it plays): no end.
    CHECK(NoNewAsk(d, DonePad("JumpVertical", false), 32, Slot{verb::kBasicAttack, false}));
    const auto change = d.TakeClipChange();
    REQUIRE(change);
    CHECK(change->from == "Jump_St");
    CHECK(change->to == "JumpVertical");
    CHECK(change->frame == 22);
    CHECK_FALSE(d.TakeClipChange());
    for (std::uint64_t f = 33; f <= 50; ++f) {
        CHECK(NoNewAsk(d, DonePad("JumpVertical", false), f, Slot{verb::kBasicAttack, false}));
    }
    CHECK(NoNewAsk(d, DonePad("JumpVertical", true), 51, Slot{verb::kBasicAttack, false}));
    CHECK(NoNewAsk(d, DonePad("JumpVertical", true), 52, Slot{verb::kBasicAttack, false}));
    REQUIRE(d.Step(DonePad("JumpVertical", true), 53, Slot{verb::kBasicAttack, false}));
    const auto ended = d.TakeEnded();
    CHECK(ended->by == Driver::EndBy::clip);
    REQUIRE(ended->clips.size() == 2);
    CHECK(ended->clips[1] == "JumpVertical");
    CHECK(*ended->command == "Jump_St");
}

TEST_CASE("forms-487 P1 step 8: a change on a true frame restarts the wait (the new clip's own finish)") {
    Driver d = Attacking();
    for (std::uint64_t f = 11; f <= 30; ++f) {
        CHECK(NoNewAsk(d, DonePad("A1", false), f, Slot{verb::kBasicAttack, false}));
    }
    CHECK(NoNewAsk(d, DonePad("A1", true), 31, Slot{verb::kBasicAttack, false}));
    CHECK(NoNewAsk(d, DonePad("A2", true), 32, Slot{verb::kBasicAttack, false}));  // (changed: wait from 32)
    CHECK(NoNewAsk(d, DonePad("A2", true), 33, Slot{verb::kBasicAttack, false}));
    REQUIRE(d.Step(DonePad("A2", true), 34, Slot{verb::kBasicAttack, false}));
    CHECK(d.TakeEnded()->by == Driver::EndBy::clip);
}

TEST_CASE("forms-487 P1: a hit reaction keeps its own count, the flag does not end it") {
    Driver d(Row("CoopForm_Wolfos"));
    Run(d, LinkPad(0.0f), 1, 9);
    Pad p = LinkPad(0.0f);
    p.hit = true;
    REQUIRE(d.Step(p, 10, Slot{verb::kWait, false}));
    d.Answer(true, 10);
    REQUIRE(d.Playing());
    CHECK(NoNewAsk(d, DonePad("Hit", false), 11, Slot{verb::kInterruptSmallHit, false}));
    for (std::uint64_t f = 12; f < 10 + Driver::kHitFrames; ++f) {
        CHECK(NoNewAsk(d, DonePad("Hit", true), f, Slot{verb::kInterruptSmallHit, false}));
    }
    REQUIRE(d.Step(DonePad("Hit", true), 10 + Driver::kHitFrames, Slot{verb::kInterruptSmallHit, false}));
    CHECK(d.TakeEnded()->by == Driver::EndBy::count);
}

// design-forms-487 R1 (rows 487 + 488): the game steps an action only in the frames it is asked.
TEST_CASE("forms-487 R1: a move is asked every frame until its end, start_over and changed only on the first") {
    Driver d(Row("CoopForm_Wolfos"));
    Run(d, LinkPad(0.0f), 1, 9);
    Pad p = LinkPad(0.0f);
    p.attack = true;
    const auto first = d.Step(p, 10, Slot{verb::kWait, false});
    REQUIRE(first);
    CHECK_FALSE(d.AskedCarryOn());
    CHECK(first->changed);
    d.Answer(true, 10);
    REQUIRE(d.Playing());
    for (std::uint64_t f = 11; f <= 32; ++f) {
        CAPTURE(f);
        const auto m = d.Step(DonePad("Attack", f <= 30 ? std::optional<bool>(false) : std::optional<bool>(true)), f,
                              Slot{verb::kBasicAttack, false});
        REQUIRE(m);
        CHECK(d.AskedCarryOn());
        CHECK(m->verb == first->verb);
        CHECK(m->variant == first->variant);
        CHECK(m->place == first->place);
        CHECK_FALSE(m->start_over);
        CHECK_FALSE(m->changed);
        d.Answer(true, f);
    }
    const auto end = d.Step(DonePad("Attack", true), 33, Slot{verb::kBasicAttack, false});
    REQUIRE(end);
    CHECK_FALSE(d.AskedCarryOn());
    CHECK(end->verb == verb::kWait);
    const auto ended = d.TakeEnded();
    REQUIRE(ended);
    CHECK(ended->by == Driver::EndBy::clip);
    CHECK(ended->asks == 23);  // (the first + 11..32)
}

TEST_CASE("forms-487 R1: a busy or refused carry-on is no end and marks nothing refused") {
    Driver d = Attacking();
    REQUIRE(d.Step(DonePad("Attack", false), 11, Slot{verb::kBasicAttack, false}));
    d.Answer(false, 11);  // (busy: dropped, asked again next frame)
    REQUIRE(d.Step(DonePad("Attack", false), 12, Slot{verb::kBasicAttack, false}));
    d.Refused();
    CHECK(d.Playing());
    REQUIRE(d.Step(DonePad("Attack", false), 13, Slot{verb::kBasicAttack, false}));
    CHECK(d.AskedCarryOn());
    d.Answer(true, 13);
    CHECK(d.AskOf(Driver::Button::attack, Dir::none));  // (the button is still live)
}

TEST_CASE("forms-487 R1: at rest Wait is asked every frame, not after the game refused it") {
    Driver d(Row("CoopForm_Wolfos"));
    const auto all = RunAll(d, LinkPad(0.0f), 1, 10);
    REQUIRE(all.size() == 10);
    for (const Move& m : all) {
        CHECK(m.verb == verb::kWait);
        CHECK_FALSE(m.changed);
        CHECK_FALSE(m.place);
    }
    Driver e(Row("CoopForm_Wolfos"));
    REQUIRE(e.Step(LinkPad(0.0f), 1, Slot{verb::kWalk, false}));
    e.Refused();
    for (std::uint64_t f = 2; f <= 30; ++f) {
        CHECK_FALSE(e.Step(LinkPad(0.0f), f, Slot{verb::kWalk, false}));
    }
    // A world verb in the slot (a hit, Fall) is never asked over.
    Driver w(Row("CoopForm_Wolfos"));
    for (std::uint64_t f = 1; f <= 10; ++f) {
        CHECK_FALSE(w.Step(LinkPad(0.0f), f, Slot{33, true}));
    }
}

// design-owner5c-u8 (1) + (2): no restart guard; the flag false now binds a move at 4 x its count, whatever "stepped".
TEST_CASE("owner5c-u8: a one-clip move with the flag false (result word 4) is carried on up to 4 x, every press") {
    Driver d = Attacking();  // (Wolfos attack count 60, asked at 10)
    static_assert(Driver::kHoldBoundTimes == 4);
    Pad p = DonePad("Attack", false);
    p.result_word = 4u;
    for (std::uint64_t f = 11; f <= 249; ++f) {
        CAPTURE(f);
        CHECK(NoNewAsk(d, p, f, Slot{verb::kBasicAttack, false}));
    }
    const auto m = d.Step(p, 250, Slot{verb::kBasicAttack, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kWait);
    d.Answer(true, 250);
    const auto ended = d.TakeEnded();
    REQUIRE(ended);
    CHECK(ended->by == Driver::EndBy::count);
    CHECK(ended->frames == 240);
    CHECK(ended->held_bound);
    CHECK_FALSE(ended->stepped);
    CHECK(ended->asks == 240);
    // The next bite is carried on too (the R1 guard would ask it once only).
    Pad q = LinkPad(0.0f);
    q.attack = true;
    REQUIRE(d.Step(q, 260, Slot{verb::kWait, false}));
    d.Answer(true, 260);
    REQUIRE(d.Playing());
    std::size_t carried = 0;
    for (std::uint64_t f = 261; f <= 300; ++f) {
        const auto c = d.Step(p, f, Slot{verb::kBasicAttack, false});
        if (c && d.AskedCarryOn()) {
            ++carried;
            d.Answer(true, f);
        }
    }
    CHECK(carried == 40);
}

TEST_CASE("owner5c-u8: the flag unread or true binds a move at its plain count") {
    for (const std::optional<bool> done : {std::optional<bool>(), std::optional<bool>(true)}) {
        CAPTURE(done.has_value());
        Driver d = Attacking();
        Pad p = DonePad("Attack", done);
        p.result_word = 1u;  // (stepped no longer stretches the bound)
        for (std::uint64_t f = 11; f <= 69; ++f) {
            CAPTURE(f);
            CHECK(NoNewAsk(d, p, f, Slot{verb::kBasicAttack, false}));
        }
        REQUIRE(d.Step(p, 70, Slot{verb::kBasicAttack, false}));
        const auto ended = d.TakeEnded();
        REQUIRE(ended);
        CHECK(ended->by == Driver::EndBy::count);
        CHECK(ended->frames == 60);
        CHECK_FALSE(ended->held_bound);
        CHECK(ended->stepped);
    }
}

TEST_CASE("owner5c-u8: a clip change with the flag false runs past 1 x up to 4 x") {
    Driver d = Attacking();
    for (std::uint64_t f = 11; f <= 249; ++f) {
        CAPTURE(f);
        CHECK(NoNewAsk(d, DonePad(f <= 20 ? "A1" : "A2", false), f, Slot{verb::kBasicAttack, false}));
    }
    REQUIRE(d.Step(DonePad("A2", false), 250, Slot{verb::kBasicAttack, false}));
    const auto ended = d.TakeEnded();
    REQUIRE(ended);
    CHECK(ended->by == Driver::EndBy::count);
    CHECK(ended->frames == 240);
    CHECK(ended->stepped);
}

// design-owner5c-u8 (3): the slot's root node by verb + variation.
TEST_CASE("owner5c-u8: ReDead Walk after Walk:Paralysis starts over with changed 1, then repeats with changed 0") {
    Driver d(Row("CoopForm_ReDead"));
    Run(d, LinkPad(0.0f), 1, 9);
    Pad p = LinkPad(0.0f);
    p.special = true;
    const auto scream = d.Step(p, 10, Slot{verb::kWait, false});
    REQUIRE(scream);
    CHECK(scream->verb == verb::kWalk);
    CHECK(scream->variant == "Paralysis");
    d.Answer(true, 10);
    CHECK(d.SlotVariant() == "Paralysis");
    std::optional<Move> walk;
    std::uint64_t f = 11;
    for (; f < 1000 && !walk; ++f) {
        const auto m = d.Step(LinkPad(0.5f), f, Slot{verb::kWalk, false});
        if (m && d.AskedCarryOn()) {
            d.Answer(true, f);
        } else if (m) {
            walk = m;
        }
    }
    REQUIRE(walk);
    CHECK(walk->verb == verb::kWalk);
    CHECK(walk->variant.empty());
    CHECK(walk->changed);
    CHECK(walk->start_over);
    d.Answer(true, f - 1);
    CHECK(d.SlotVariant().empty());
    const auto again = d.Step(LinkPad(0.5f), f, Slot{verb::kWalk, false});
    REQUIRE(again);
    CHECK(again->verb == verb::kWalk);
    CHECK_FALSE(again->changed);
    CHECK_FALSE(again->start_over);
}

TEST_CASE("owner5c-u8: Wolfos Jump kept during Jump:ToBehind starts over, Jump after Jump too") {
    Driver d(Row("CoopForm_Wolfos"));
    Run(d, LinkPad(0.0f), 1, 9);
    Pad s = LinkPad(0.0f);
    s.special = true;
    s.target_slot = true;
    s.lock_at = std::array<float, 3>{0, 0, 3};
    const auto behind = d.Step(s, 10, Slot{verb::kWait, false});
    REQUIRE(behind);
    CHECK(behind->verb == 13);
    CHECK(behind->variant == "ToBehind");
    d.Answer(true, 10);
    Pad j = LinkPad(0.0f);
    j.sink = true;  // (A: jump; fix-owner8-form-attacks: the plain Jump needs the target, ZL held on it)
    j.target_slot = true;
    j.lock_at = std::array<float, 3>{0, 0, 3};
    std::optional<Move> jump;
    std::uint64_t f = 11;
    for (; f < 1000 && !jump; ++f) {
        const auto m = d.Step(j, f, Slot{13, false});  // (A held: the press at the move's end is asked then)
        if (m && d.AskedCarryOn()) {
            d.Answer(true, f);
        } else if (m) {
            jump = m;
        }
    }
    REQUIRE(jump);
    CHECK(jump->verb == 13);
    CHECK(jump->variant.empty());
    CHECK(jump->start_over);
    d.Answer(true, f - 1);
    std::optional<Move> next;
    for (; f < 2000 && !next; ++f) {
        const auto m = d.Step(j, f, Slot{13, false});
        if (m && d.AskedCarryOn()) {
            d.Answer(true, f);
        } else if (m) {
            next = m;
        }
    }
    REQUIRE(next);
    CHECK(next->verb == 13);
    CHECK(next->start_over);
}

// design-owner5c-u8 (5): a momentary refusal (kActionNoSlot) of Wait is asked again next frame.
TEST_CASE("owner5c-u8: Wait refused momentarily is asked next frame, refused for good is not") {
    Driver d(Row("CoopForm_Wolfos"));
    REQUIRE(d.Step(LinkPad(0.0f), 1, Slot{verb::kWalk, false}));
    d.Refused(false);
    CHECK_FALSE(d.WaitRefused());
    const auto m = d.Step(LinkPad(0.0f), 2, Slot{verb::kWalk, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kWait);
    d.Refused(true);
    CHECK(d.WaitRefused());
    CHECK_FALSE(d.Step(LinkPad(0.0f), 3, Slot{verb::kWalk, false}));
}

// design-forms-487 P0 (row 488): the DRIFT line's maths.
TEST_CASE("forms-487 P0: a walk east reads heading 90, Link 0.05 m north reads bearing 0") {
    const auto east = BearingDeg(0.5f, 0.0f);
    REQUIRE(east);
    CHECK(*east == doctest::Approx(90.0f));
    const auto north = BearingDeg(0.0f, 0.05f);
    REQUIRE(north);
    CHECK(*north == doctest::Approx(0.0f));
    CHECK(*BearingDeg(0.0f, -1.0f) == doctest::Approx(180.0f));
    CHECK(*BearingDeg(-1.0f, 0.0f) == doctest::Approx(270.0f));
    CHECK_FALSE(BearingDeg(0.0f, 0.0f));
    CHECK_FALSE(BearingDeg(std::nanf(""), 1.0f));
    std::array<float, 9> rows{};
    rows[2] = 1.0f;  // facing +x
    rows[8] = 0.0f;
    CHECK(*FacingDeg(rows) == doctest::Approx(90.0f));
}

TEST_CASE("form move P1: StickLength is the pad's stick over its full deflection, clamped") {
    const float full = CoopEnemyFormsGame::pad::kStickMax;
    CHECK(StickLength(32767, 32767, full) == 1.0f);
    CHECK(StickLength(0, 0, full) == 0.0f);
    CHECK(StickLength(100, 0, 0.0f) == 0.0f);
    CHECK(Driver(Row("CoopForm_Stalfos")).WantFor(StickLength(32767, 0, full)) == verb::kRun);
}

namespace {
std::string Source(const char* file) {
    std::ifstream f(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii" / "hook" / file, std::ios::binary);
    REQUIRE(f);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
}  // namespace

// rca-form-menu-tab-0144: the menu / event branch stands before the held (stun / revive) branch and gives the pad whole.
TEST_CASE("form menu pad: the menu branch comes before FormFrozen in OnPad (source)") {
    const std::string game = Source("coop_enemy_forms_game.cpp");
    const auto on_pad = game.find("std::uint64_t OnPad(std::uint64_t buttons");
    REQUIRE(on_pad != std::string::npos);
    const auto menu = game.find("pad::LinkInForm(buttons, true)", on_pad);
    const auto frozen = game.find("CoopPadClaims::FormFrozen(", on_pad);
    REQUIRE(menu != std::string::npos);
    REQUIRE(frozen != std::string::npos);
    CHECK(menu < frozen);
    const auto branch = game.rfind("if (g_menu.load(std::memory_order_acquire) || g_event.load(", menu);
    REQUIRE(branch != std::string::npos);
    CHECK(branch > on_pad);
    CHECK(game.find("ef::FormPressStep(now, s.held, false);", branch) < menu);
}

TEST_CASE("form leave under menu: OnPad gives the possession leave the menu (source)") {
    const std::string game = Source("coop_enemy_forms_game.cpp");
    const auto on_pad = game.find("std::uint64_t OnPad(std::uint64_t buttons");
    REQUIRE(on_pad != std::string::npos);
    const auto step = game.find("s.possess_leave.Step(held, ", on_pad);
    REQUIRE(step != std::string::npos);
    const auto end = game.find(';', step);
    CHECK(game.substr(step, end - step).find("under_menu") != std::string::npos);
}

TEST_CASE("form move P1: no wall-clock speed, Link-drives code or form mask 0 is left in the forms path (source)") {
    const std::string game = Source("coop_enemy_forms_game.cpp");
    for (const char* gone : {"steady_clock", "LinkTrail", "link_speed_", "TopFor", "TopAfter", "kBsaSlotStatus",
                             "NoteStatus", "form speed", "kAheadM", "StickForLink", "stick_zero", "walk_only",
                             // (the removed Follow by its own names: the strip's ui::Follow, the cursor kept on a
                             // moved entry, design-form-unlock-counts phase 3, is another thing)
                             "CoopFormAnchor::Follow", "FirstFollow", "follow_"}) {
        CAPTURE(gone);
        CHECK(game.find(gone) == std::string::npos);
    }
    const std::string anchor = Source("coop_form_anchor.cpp");
    for (const char* gone : {"mask 0", "BodiesToClear", "WritePending", "ClearForm"}) {
        CAPTURE(gone);
        CHECK(anchor.find(gone) == std::string::npos);
    }
}

// design-fix-493-2 phase 1 (review-0140-n C1): the forms' live lock reads Navi's LockingOn with NO session check
// (ShareNavi reads it before its session / NAVI_SHARE early return), the forms path never reads the cursor link.
TEST_CASE("fix-493 P1: LockingOn read before ShareNavi's session check, forms use the live lock (source)") {
    const std::string fairy = Source("coop_fairy.cpp");
    const auto share = fairy.find("void ShareNavi(");
    REQUIRE(share != std::string::npos);
    const auto read = fairy.find("ReadOwnLockingOn(guest, s, now_ms);", share);
    const auto gate = fairy.find("if (off || session == nullptr) {", share);
    REQUIRE(read != std::string::npos);
    REQUIRE(gate != std::string::npos);
    CHECK(read < gate);
    const auto read_fn = fairy.find("void ReadOwnLockingOn(");
    REQUIRE(read_fn != std::string::npos);
    const std::string body = fairy.substr(read_fn, fairy.find("\n}\n", read_fn) - read_fn);
    for (const char* gate : {"session ==", "session !=", "Session*", "with_client"}) {  // (no session test or use)
        CAPTURE(gate);
        CHECK(body.find(gate) == std::string::npos);
    }
    CHECK(body.find("NaviStateOff") == std::string::npos);
    const std::string game = Source("coop_enemy_forms_game.cpp");
    CHECK(game.find("CoopFormAnchor::LiveLock(CoopFairy::OwnLockingOn()") != std::string::npos);
    const std::string anchor = Source("coop_form_anchor.cpp") + Source("coop_form_anchor.h");
    for (const char* gone : {"kLockManagerSlot", "kLockLinkId"}) {
        CAPTURE(gone);
        CHECK(anchor.find(gone) == std::string::npos);
    }
}

// design-form-actions-all phase 1: every native move on its button (coord reports/design-form-actions-all.md 4.3,
// appendix T1 = coop_enemy_forms_kinds.h rows).
namespace {
// One press of `b` (R: with the stick `dir`) at frame `f`, nothing playing, the slot in Wait.
std::optional<Move> Press(Driver& d, Driver::Button b, std::uint64_t f, Dir dir = Dir::none) {
    Pad p = LinkPad(0.0f);
    p.attack = b == Driver::Button::attack;
    p.attack2 = b == Driver::Button::attack2;
    p.special = b == Driver::Button::special;
    p.sink = b == Driver::Button::jump;
    p.evade = b == Driver::Button::evade;
    p.pose = b == Driver::Button::pose;
    p.dir = dir;
    return d.Step(p, f, Slot{verb::kWait, false});
}
}  // namespace

TEST_CASE("enemy forms actions P1: each button asks its row's Ask, verb and variation, an empty one nothing") {
    const Kind& k = Row("CoopForm_Stalfos");
    struct Want {
        Driver::Button b;
        std::int32_t verb;
        std::string_view variant;
    };
    for (const Want w : {Want{Driver::Button::attack, 112, ""}, Want{Driver::Button::attack2, 180, ""},
                         Want{Driver::Button::special, 114, "Chance"},
                         // fix-owner8-form-attacks: A with no lock-on target: its jump attack (the Jump needs one)
                         Want{Driver::Button::jump, 114, "Chance"},
                         Want{Driver::Button::evade, 9, ""}, Want{Driver::Button::pose, 80, ""}}) {
        CAPTURE(Driver::ButtonName(w.b));
        Driver d(k);
        const auto m = Press(d, w.b, 1);
        REQUIRE(m);
        CHECK(m->verb == w.verb);
        CHECK(m->variant == w.variant);
        CHECK(d.AskedButton() == w.b);
        REQUIRE(m->place);  // (at the lock-on target, else ahead: every ability as today)
        d.Answer(true, 1);
        CHECK(d.Playing());
        CHECK(Run(d, LinkPad(0.0f), 2, d.CountFor(w.b), w.verb).empty());  // plays its count whole
    }
    // The Like Like has only Y: X, ZR, A, R and L ask nothing (never another button's move), the stand-still want
    // is asked as without a press.
    for (const auto b : {Driver::Button::attack2, Driver::Button::special, Driver::Button::jump, Driver::Button::evade,
                         Driver::Button::pose}) {
        CAPTURE(Driver::ButtonName(b));
        Driver d(Row("CoopForm_LikeLike"));
        const auto m = Press(d, b, 1);
        CHECK((!m || (m->verb == verb::kWait && !d.AskedButton())));
    }
    // Same verb, another variation: the game's own variation of it (Dinolfos Y plain, X Fast): another root node, so
    // design-owner5c-u8 (3) starts it over (it was asked without start_over before).
    Driver d(Row("CoopForm_Dinolfos"));
    auto m = Press(d, Driver::Button::attack, 1);
    REQUIRE(m);
    CHECK(m->verb == verb::kBasicAttack);
    CHECK(m->variant.empty());
    d.Answer(true, 1);
    m = Press(d, Driver::Button::attack2, 1 + d.CountFor(Driver::Button::attack));
    REQUIRE(m);
    CHECK(m->verb == verb::kBasicAttack);
    CHECK(m->variant == "Fast");
    CHECK(m->start_over);
}

TEST_CASE("enemy forms actions P1: R by the stick: back step, back flip, side steps, step jump") {
    CHECK(DirFor(0.0f, 0.0f) == Dir::none);
    CHECK(DirFor(0.3f, 0.3f) == Dir::none);  // (under kDirMin)
    CHECK(DirFor(0.0f, 1.0f) == Dir::forward);
    CHECK(DirFor(0.1f, -0.9f) == Dir::back);
    CHECK(DirFor(-0.8f, 0.5f) == Dir::left);
    CHECK(DirFor(0.9f, -0.2f) == Dir::right);
    CHECK(DirFor(0.6f, 0.6f) == Dir::forward);  // (a tie: forward / back)
    CHECK(DirFor(std::nanf(""), 1.0f) == Dir::none);
    struct Want {
        const char* actor;
        Dir dir;
        std::int32_t verb;  // 0: nothing
        std::string_view variant;
    };
    for (const Want w : {Want{"CoopForm_Wolfos", Dir::none, 9, ""}, Want{"CoopForm_Wolfos", Dir::back, 10, ""},
                         Want{"CoopForm_Wolfos", Dir::forward, 31, ""}, Want{"CoopForm_Wolfos", Dir::left, 0, ""},
                         Want{"CoopForm_Stalfos", Dir::back, 9, ""},  // (no back flip: the back step)
                         Want{"CoopForm_Stalfos", Dir::left, 8, "Left"}, Want{"CoopForm_Stalfos", Dir::right, 8, "Right"},
                         Want{"CoopForm_Stalfos", Dir::forward, 0, ""}, Want{"CoopForm_Dinolfos", Dir::forward, 31, ""},
                         Want{"CoopForm_MiddleBoss_Lizalfos", Dir::none, 0, ""},
                         Want{"CoopForm_MiddleBoss_Lizalfos", Dir::forward, 31, ""}}) {
        CAPTURE(w.actor);
        CAPTURE(DirName(w.dir));
        Driver d(Row(w.actor));
        const auto m = Press(d, Driver::Button::evade, 1, w.dir);
        if (w.verb == 0) {
            CHECK((!m || !d.AskedButton()));  // (left / right / forward never fall to another hop)
        } else {
            REQUIRE(m);
            CHECK(m->verb == w.verb);
            CHECK(m->variant == w.variant);
        }
    }
    // The direction at the press is kept with a press made while a move plays.
    Driver d(Row("CoopForm_Stalfos"));
    REQUIRE(Press(d, Driver::Button::attack, 1));
    d.Answer(true, 1);
    const std::uint64_t end = 1 + d.CountFor(Driver::Button::attack);
    Pad p = LinkPad(0.0f);
    p.evade = true;
    p.dir = Dir::right;
    CHECK(NoNewAsk(d, p, end - 5, Slot{112, false}));
    const auto m = d.Step(LinkPad(0.0f), end, Slot{112, false});
    REQUIRE(m);
    CHECK(m->verb == 8);
    CHECK(m->variant == "Right");
}

TEST_CASE("enemy forms actions P3: a NEEDS TARGET special is asked only with a target and a slot for its place") {
    static_assert(Driver::kTargetSlotLive);
    for (const char* actor : {"CoopForm_Wolfos", "CoopForm_Wolfos_White", "CoopForm_MiddleBoss_Lizalfos",
                              "CoopForm_MiddleBoss_BigOcto"}) {
        CAPTURE(actor);
        const Kind& k = Row(actor);
        CHECK(k.special.needs_target);
        // No lock-on target (slot or not), or a target but slot 0 holds no place: the press does nothing.
        for (const bool lock : {false, true}) {
            for (const bool slot : {false, true}) {
                if (lock && slot) {
                    continue;
                }
                CAPTURE(lock);
                CAPTURE(slot);
                Driver d(k);
                Pad p = LinkPad(0.0f);
                p.special = true;
                if (lock) {
                    p.lock_at = std::array<float, 3>{0, 0, 5};
                }
                p.target_slot = slot;
                CHECK_FALSE(Driver::Aimed(p));
                const auto m = d.Step(p, 1, Slot{verb::kWait, false});
                CHECK((!m || !d.AskedButton()));
                CHECK_FALSE(d.AskedNeedsTarget());
                CHECK_FALSE(d.AskOf(Driver::Button::special, Dir::none, false));
            }
        }
        // ZL on a target and slot 0 holds a place: asked, at the target's place, marked for the caller's write.
        Driver d(k);
        Pad p = LinkPad(0.0f);
        p.special = true;
        p.lock_at = std::array<float, 3>{3, 0, 5};
        p.target_slot = true;
        CHECK(Driver::Aimed(p));
        CHECK(d.AskOf(Driver::Button::special, Dir::none, true));
        const auto m = d.Step(p, 1, Slot{verb::kWait, false});
        REQUIRE(m);
        CHECK(m->verb == k.special.verb);
        CHECK(m->variant == k.special.variant);
        REQUIRE(m->place);
        CHECK(*m->place == std::array<float, 3>{3, 0, 5});
        CHECK(d.AskedButton() == Driver::Button::special);
        CHECK(d.AskedNeedsTarget());
        // The caller's write did not land (slot emptied): dropped, the button stays live for the next press.
        d.Refused(false);
        CHECK(d.AskOf(Driver::Button::special, Dir::none, true));
    }
    // Any other button's move is no needs_target ask (no target needed, the write is only added when it can be).
    {
        Driver d(Row("CoopForm_Wolfos"));
        Pad p = LinkPad(0.0f);
        p.attack = true;
        const auto m = d.Step(p, 1, Slot{verb::kWait, false});
        REQUIRE(m);
        CHECK(m->verb == 112);
        CHECK_FALSE(d.AskedNeedsTarget());
    }
    // Only the three T2 c (2) specials are marked.
    int marked = 0;
    for (const Kind& k : kKinds) {
        for (const Ask* a : {&k.attack, &k.attack2, &k.special, &k.jump, &k.evade, &k.evade_back, &k.evade_left,
                             &k.evade_right, &k.evade_fwd}) {
            marked += a->needs_target ? 1 : 0;
        }
    }
    // (Wolfos, White Wolfos ToBehind; Lizalfos Bend; Big Octo Warp; fix-owner8-form-attacks: the plain Jump of the
    // Stalfos, both Wolfos, the Dinolfos and the Lizalfos)
    CHECK(marked == 9);
}

TEST_CASE("enemy forms actions P1: L cycles the poses, a Sit-type pose is left first by its stand-up") {
    // The Lizalfos: five plain poses, one per tap, wrapping.
    {
        const Kind& k = Row("CoopForm_MiddleBoss_Lizalfos");
        REQUIRE(k.PoseCount() == 5);
        Driver d(k);
        std::uint64_t f = 1;
        for (std::size_t i = 0; i < 6; ++i) {
            const auto m = Press(d, Driver::Button::pose, f);
            REQUIRE(m);
            CHECK(m->verb == k.poses[i % 5].ask.verb);
            d.Answer(true, f);
            f += d.CountFor(Driver::Button::pose);
            CHECK_FALSE(d.Posed());
            Run(d, LinkPad(0.0f), f, f + 2);  // (its end: Wait asked)
            f += 3;
        }
    }
    // The Iron Knuckle: Sit holds; at rest nothing is asked (it stays sitting); X first asks StandUp, then X's swing at
    // its end, whatever its age.
    const Kind& k = Row("CoopForm_IronKnuckle_Black");
    Driver d(k);
    auto m = Press(d, Driver::Button::pose, 1);
    REQUIRE(m);
    CHECK(m->verb == 189);
    d.Answer(true, 1);
    CHECK(d.Posed());
    const std::uint64_t n = d.CountFor(Driver::Button::pose);
    CHECK(Run(d, LinkPad(0.0f), 2, 1 + n + 60, 189).empty());  // (its count ended: still nothing asked, it sits)
    std::uint64_t f = 2 + n + 60;
    m = Press(d, Driver::Button::attack2, f);
    REQUIRE(m);
    CHECK(m->verb == 85);  // StandUp first
    d.Answer(true, f);
    CHECK_FALSE(d.Posed());
    CHECK(Run(d, LinkPad(0.0f), f + 1, f + n - 1, 85).empty());
    m = d.Step(LinkPad(0.0f), f + n, Slot{85, false});
    REQUIRE(m);
    CHECK(m->verb == 113);  // then X's LargeAttack (kept 108 frames: older than kPressKeepFrames, still asked)
    // L again while posed: only the stand-up (the next L asks the next pose).
    Driver e(k);
    REQUIRE(Press(e, Driver::Button::pose, 1));
    e.Answer(true, 1);
    m = Press(e, Driver::Button::pose, 1 + n + 5);
    REQUIRE(m);
    CHECK(m->verb == 85);
    e.Answer(true, 1 + n + 5);
    m = e.Step(LinkPad(0.0f), 1 + 2 * n + 5, Slot{85, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kWait);  // (no press kept: the stand-up only)
    // The stick while posed: the stand-up first, then the walk.
    Driver g(k);
    REQUIRE(Press(g, Driver::Button::pose, 1));
    g.Answer(true, 1);
    const auto asks = Run(g, LinkPad(5.0f), 1 + n, 1 + n + 10, 189);
    REQUIRE_FALSE(asks.empty());
    CHECK(asks[0].verb == 85);
    // A hit takes it out of the pose.
    Driver h(k);
    REQUIRE(Press(h, Driver::Button::pose, 1));
    h.Answer(true, 1);
    Pad hit = LinkPad(0.0f);
    hit.hit = true;
    REQUIRE(h.Step(hit, 5, Slot{189, false})->verb == verb::kInterruptSmallHit);
    CHECK_FALSE(h.Posed());
}

TEST_CASE("enemy forms missing kinds P4: Dead Hand's crouch is left by its stand-up, then it walks") {
    const Kind& k = Row("CoopForm_DeadHand");
    // The crouch is Walk's verb with a name: while it holds, the stick first asks StandUp, then the plain Walk.
    Driver d(k);
    auto m = Press(d, Driver::Button::pose, 1);
    REQUIRE(m);
    CHECK(m->verb == verb::kWalk);
    CHECK(m->variant == "Crouch");
    d.Answer(true, 1);
    CHECK(d.Posed());
    const std::uint64_t n = d.CountFor(Driver::Button::pose);
    m = d.Step(LinkPad(5.0f), n + 2, Slot{verb::kWalk, false});
    REQUIRE(m);
    CHECK(m->verb == 85);
    d.Answer(true, n + 2);
    CHECK_FALSE(d.Posed());
    m = d.Step(LinkPad(5.0f), 2 * n + 2, Slot{85, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kWalk);
    CHECK(m->variant.empty());
}

TEST_CASE("enemy forms actions P1: a refused row command leaves its button empty for this form") {
    Driver d(Row("CoopForm_Stalfos"));
    auto m = Press(d, Driver::Button::attack2, 1);
    REQUIRE(m);
    REQUIRE(m->verb == 180);
    d.Refused();
    CHECK_FALSE(d.AskOf(Driver::Button::attack2, Dir::none));
    m = Press(d, Driver::Button::attack2, 2);
    CHECK((!m || !d.AskedButton()));
    REQUIRE(Press(d, Driver::Button::attack, 3));  // (the other buttons still work)
    // NoSlot (kActionNoSlot, momentary) leaves the button live and the pose list where it was (review-0140-g).
    Driver n(Row("CoopForm_Stalfos"));
    REQUIRE(Press(n, Driver::Button::attack2, 1)->verb == 180);
    n.Refused(false);
    CHECK(n.AskOf(Driver::Button::attack2, Dir::none));
    m = Press(n, Driver::Button::attack2, 2);
    REQUIRE(m);
    CHECK(m->verb == 180);
    Driver q(Row("CoopForm_ReDead"));
    REQUIRE(Press(q, Driver::Button::pose, 1)->verb == 12);
    q.Refused(false);
    CHECK(q.PoseIndex() == 0);
    CHECK(Press(q, Driver::Button::pose, 2)->verb == 12);
    // A refused pose moves the list on.
    Driver e(Row("CoopForm_ReDead"));
    REQUIRE(Press(e, Driver::Button::pose, 1)->verb == 12);
    e.Refused();
    CHECK(e.PoseIndex() == 1);
    CHECK(Press(e, Driver::Button::pose, 2)->verb == 189);
}

TEST_CASE("enemy forms actions P1: a sunk burrower reads only A") {
    Driver d(Row("CoopForm_BabyDodongo"));
    auto m = Press(d, Driver::Button::jump, 1);
    REQUIRE(m);
    CHECK(m->verb == 93);
    d.Answer(true, 1);
    CHECK(d.Sunk());
    const std::uint64_t n = d.CountFor(Driver::Button::jump);
    Run(d, LinkPad(0.0f), 2, 1 + n, 93);
    for (const auto b : {Driver::Button::attack, Driver::Button::attack2, Driver::Button::special,
                         Driver::Button::evade, Driver::Button::pose}) {
        CHECK_FALSE(Press(d, b, 2 + n));
    }
    m = Press(d, Driver::Button::jump, 3 + n);
    REQUIRE(m);
    CHECK(m->verb == verb::kAppear);
}

TEST_CASE("enemy forms actions P1: a variation is asked by plug: has-plug 1 and the name in the block") {
    // Every row's variation has a slot; the table holds each once.
    for (const Kind& k : kKinds) {
        for (const Ask* a : {&k.attack, &k.attack2, &k.special, &k.evade_left, &k.evade_right}) {
            if (!a->variant.empty()) {
                CHECK(VariantIndex(a->variant));
            }
        }
    }
    CHECK(kVariants.count == 10);  // Chance, Left, Right, ToBehind, Fast, Appear, Paralysis, Bend, Patrol (Bubbles' Dash), Crouch (Dead Hand)
    CHECK_FALSE(VariantIndex(""));
    CHECK_FALSE(VariantIndex("Ice"));
    const auto pool = CoopEnemyFormsGame::VariantPoolBytes();
    const std::uint64_t block = 0x8000'1000;
    const auto plug = CoopEnemyFormsGame::VariantPlug(block, "Paralysis");
    REQUIRE(plug);
    const std::size_t at = *plug - block - CoopEnemyFormsGame::kVariantPoolAt;
    CHECK(std::string(reinterpret_cast<const char*>(pool.data() + at)) == "Paralysis");
    CHECK(*plug + CoopBossNative::addr::kVariantSlotSize <= block + CoopEnemyFormsGame::kRequestBlockSize);
    CHECK_FALSE(CoopEnemyFormsGame::VariantPlug(block, ""));
    CHECK_FALSE(CoopEnemyFormsGame::VariantPlug(0, "Paralysis"));
    CoopBossNative::Request r{};
    CoopEnemyFormsGame::PutPlug(r, plug);
    std::uint64_t got = 0;
    std::memcpy(&got, r.data() + CoopBossNative::addr::kReqPlug, sizeof got);
    CHECK(got == *plug);
    CHECK(r[CoopBossNative::addr::kReqHasPlug] == 1);
    CoopEnemyFormsGame::PutPlug(r, std::nullopt);  // (the plain command)
    std::memcpy(&got, r.data() + CoopBossNative::addr::kReqPlug, sizeof got);
    CHECK(got == 0);
    CHECK(r[CoopBossNative::addr::kReqHasPlug] == 0);
    // The ReDead's scream from ZR is that variation.
    Driver d(Row("CoopForm_ReDead"));
    const auto m = Press(d, Driver::Button::special, 1);
    REQUIRE(m);
    CHECK(m->verb == verb::kWalk);
    CHECK(m->variant == "Paralysis");
}

// review-0140-j: the ReDead / Gibdo scream (ZR) is Walk:Paralysis, the same verb as their walk: the copies hear the
// plain Walk after it (SentVerb keys on verb and variation), and the scream itself is told every press.
TEST_CASE("form actions P2: a ReDead scream then its walk, the walk is told to the copies") {
    const Kind& k = Row("CoopForm_ReDead");
    REQUIRE(k.walk == verb::kWalk);
    REQUIRE(k.special.verb == verb::kWalk);
    REQUIRE(k.special.variant == "Paralysis");
    SentVerb sent;
    CHECK(sent.Take(verb::kWalk, true));                 // walking
    CHECK_FALSE(sent.Take(verb::kWalk, true));           // (a per-frame repeat)
    CHECK(sent.Take(verb::kWalk, false, "Paralysis"));   // ZR: the scream (an ability)
    CHECK(sent.Take(verb::kWalk, true));                 // the walk again: a change, told
    CHECK_FALSE(sent.Take(verb::kWalk, true));
    CHECK(sent.Take(verb::kWalk, false, "Paralysis"));   // a second scream: a new move
    CHECK(sent.Take(verb::kWalk, false, "Paralysis"));
}

// design-fix-496 P1 (row 497): a downed Link (down but not out holds his life at 1) starts no form, the forms button
// is not armed, a form on a Link who goes down ends, and no pick / start lands around a death.
TEST_CASE("fix-497 F1: a downed Link starts no form and the forms button is not armed") {
    StartWorld s;
    s.form_in_pack = true;
    s.link_life = 1;  // (the DBNO guard's life while downed)
    REQUIRE(CanStart(s) == NoStart::none);
    s.downed = true;
    CHECK(CanStart(s) == NoStart::downed);
    CHECK(NoStartName(NoStart::downed) != "?");
    s.link_life = 0;
    CHECK(CanStart(s) == NoStart::dead);  // (no life still wins)

    ArmWorld w;
    w.form_in_pack = true;
    w.in_play = true;
    w.link_known = true;
    w.child = true;
    w.link_life = 1;
    REQUIRE(StickArmed(w));
    w.downed = true;
    CHECK_FALSE(StickArmed(w));
    w.link_known = false;  // (before the caller reads Link: still not armed)
    CHECK_FALSE(StickArmed(w));
    w.form_on = true;  // (a form on is still watched; F4 ends it the same frame)
    CHECK(StickArmed(w));
}

TEST_CASE("fix-497 F3: no start while Link's lethal loss is owed, allowed after it was given") {
    Session s;
    Session::In i;
    i.start.form_in_pack = true;
    i.start.link_life = 10;  // (the loss not given yet: his life still reads full)
    i.link_known = true;
    i.toggle = true;
    i.start.dying = true;
    auto out = s.Step(i, 0);
    CHECK(out.refused == NoStart::dead);
    CHECK_FALSE(out.want);
    CHECK_FALSE(s.On());
    i.start.dying = false;  // the loss given (solo: life 0 refuses it as dead; DBNO: downed refuses it)
    i.start.downed = true;
    i.start.link_life = 1;
    out = s.Step(i, 10);
    CHECK(out.refused == NoStart::downed);
    i.start.downed = false;  // revived
    i.start.link_life = 6;
    out = s.Step(i, 20);
    CHECK(out.refused == NoStart::none);
    CHECK(out.want);
}

TEST_CASE("fix-497 F3: a pick is dropped while the form dies or the loss is owed, a death ends the restart") {
    CHECK_FALSE(PickDropped(false, false, false));
    CHECK_FALSE(PickDropped(true, false, false));
    CHECK(PickDropped(true, true, false));    // the form's life 0, its Die playing
    CHECK_FALSE(PickDropped(false, true, false));  // (form_died left over from the last form, plain Link: a pick works)
    CHECK(PickDropped(false, false, true));   // after form_dead, before the lethal loss
    CHECK(DeathEndsRestart(Leave::form_dead));
    CHECK(DeathEndsRestart(Leave::link_dead));
    CHECK_FALSE(DeathEndsRestart(Leave::button));
    CHECK_FALSE(DeathEndsRestart(Leave::none));
}

TEST_CASE("fix-form-refused-pick-silent-0153: a refused form to form pick keeps the form that is on") {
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
    // As the game side does: the picked kind's start rules first, the toggle (the end of this form) only on none.
    const auto pick = [&](const StartWorld& next, std::uint64_t now) {
        const NoStart why = NextFormRefused(s.On(), false, next);
        i.start = next;
        i.toggle = why == NoStart::none;
        const auto out = s.Step(i, now);
        i.toggle = false;
        CHECK(out.want == (why != NoStart::none));
        CHECK(out.left == (why == NoStart::none ? Leave::button : Leave::none));
        return why;
    };
    const StartWorld fine = i.start;
    auto w = fine;
    w.stunned = true;
    CHECK(pick(w, 20) == NoStart::stunned);
    w = fine;
    w.carried = true;
    CHECK(pick(w, 30) == NoStart::carried);
    w = fine;
    w.killed = false;
    CHECK(pick(w, 40) == NoStart::not_killed);
    w = fine;
    w.pack_held = true;
    CHECK(pick(w, 50) == NoStart::pack_held);
    CHECK(s.On());
    CHECK(pick(fine, 60) == NoStart::none);
    CHECK_FALSE(s.On());
    // As Link the Session answers the press itself; a possession keeps its own rules.
    w = fine;
    w.stunned = true;
    CHECK(NextFormRefused(false, false, w) == NoStart::none);
    CHECK(NextFormRefused(true, true, w) == NoStart::none);
    i.start = w;
    i.toggle = true;
    CHECK(s.Step(i, 70).refused == NoStart::stunned);
    CHECK_FALSE(s.On());
}

TEST_CASE("fix-497 F4: Link downed while formed ends the form as link_dead, never during the form's own death") {
    World w;
    w.link_life = 1;
    w.link_downed = true;
    CHECK(LeaveFor(w) == Leave::link_dead);
    w.form_died = true;  // the form dying: its death runs to its end first
    CHECK(LeaveFor(w) == Leave::none);
    w.form_die_done = true;
    CHECK(LeaveFor(w) == Leave::form_dead);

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
    i.start.downed = true;  // a hazard reached our hidden Link: the guard holds his life at 1
    i.start.link_life = 1;
    const auto out = s.Step(i, 20);
    CHECK(out.left == Leave::link_dead);
    CHECK_FALSE(out.want);
}

TEST_CASE("enemy forms: row 510 F2: a Link gone clears every 'in a form' value at once") {
    // design-fix-510 C: NewFrame's early exits (no game, our Link not on the actor list) left form_live set, so our
    // Link's sounds were answered as the form's for ~1 s after a load. The same fields as the game glue's Shared.
    struct Fake {
        std::atomic<bool> form_live{true};
        std::atomic<std::uint64_t> form_bsa{0x1234};
        std::atomic<std::uint64_t> form_actor{0x5678};
        std::atomic<std::uint64_t> form_life{0x9abc};
        std::atomic<std::int32_t> form_life_now{12};
    } s;
    CoopEnemyForms::ClearFormShared(s);
    CHECK_FALSE(s.form_live.load());
    CHECK(s.form_bsa.load() == 0);  // (the emit wrap's form check: no bsa matches 0)
    CHECK(s.form_actor.load() == 0);
    CHECK(s.form_life.load() == 0);
    CHECK(s.form_life_now.load() == -1);
}

TEST_CASE("fix-form-moblin-rush-0143: the charge's Target slots get the lock-on target, a player or an enemy ahead") {
    namespace ef = CoopEnemyForms;
    constexpr std::int32_t kRush = ef::verb::kRushAttack;
    // The order: the live lock-on target, then the player the aim went at, then the nearest enemy along the aim.
    auto t = ef::ChargeTargetFor(kRush, 0x10, true, 0x20, 0x30);
    CHECK(t.actor == 0x10);
    CHECK(t.by == ef::ChargeBy::lock);
    t = ef::ChargeTargetFor(kRush, 0, true, 0x20, 0x30);
    CHECK(t.actor == 0x20);
    CHECK(t.by == ef::ChargeBy::player);
    // The aim went by the stick or the facing (not at the player): the enemy ahead, never the player beside.
    t = ef::ChargeTargetFor(kRush, 0, false, 0x20, 0x30);
    CHECK(t.actor == 0x30);
    CHECK(t.by == ef::ChargeBy::enemy);
    // Plain co-op, nothing ahead (the wall): no actor, a place only.
    t = ef::ChargeTargetFor(kRush, 0, false, 0, 0);
    CHECK(t.actor == 0);
    CHECK(t.by == ef::ChargeBy::none);
    // Any other verb: never an actor (the Target slots are written for the charge only).
    CHECK(ef::ChargeTargetFor(ef::verb::kBasicAttack, 0x10, true, 0x20, 0x30).actor == 0);
    CHECK(ef::ChargeByName(ef::ChargeBy::enemy) == "the nearest enemy along the aim");
}

TEST_CASE("design-form-moblin-rush-wall-0143: the charge with no actor gets the rush place for its Target slots") {
    namespace ef = CoopEnemyForms;
    constexpr std::int32_t kRush = ef::verb::kRushAttack;
    const std::optional<std::array<float, 3>> ahead = std::array<float, 3>{0.f, 0.f, 8.f};
    // Nothing ahead (a wall, open ground): the place.
    CHECK(ef::ChargePlaceFor(kRush, ef::ChargeTargetFor(kRush, 0, false, 0, 0), ahead) == ahead);
    // Lock-on, a player or an enemy wins: the actor path, no place target.
    CHECK_FALSE(ef::ChargePlaceFor(kRush, ef::ChargeTargetFor(kRush, 0x10, false, 0, 0), ahead).has_value());
    CHECK_FALSE(ef::ChargePlaceFor(kRush, ef::ChargeTargetFor(kRush, 0, true, 0x20, 0), ahead).has_value());
    CHECK_FALSE(ef::ChargePlaceFor(kRush, ef::ChargeTargetFor(kRush, 0, false, 0, 0x30), ahead).has_value());
    // Other verbs (every other move, every other kind): never.
    CHECK_FALSE(ef::ChargePlaceFor(ef::verb::kBasicAttack, ef::ChargeTargetFor(ef::verb::kBasicAttack, 0, false, 0, 0),
                                   ahead).has_value());
    // No place, or not finite: no write (the old run on the spot).
    CHECK_FALSE(ef::ChargePlaceFor(kRush, {}, std::nullopt).has_value());
    CHECK_FALSE(ef::ChargePlaceFor(kRush, {}, std::array<float, 3>{0.f, std::nanf(""), 0.f}).has_value());
}

TEST_CASE("fix-form-moblin-rush-0143: NearestAlong picks the nearest body within the aim's cone") {
    namespace ef = CoopEnemyForms;
    const std::array<float, 3> form{0.f, 0.f, 0.f};
    constexpr float kHalf = 0.7853982f;  // 45 degrees
    // Aim +z (yaw 0): a Stalchild 3 m ahead, one 2 m behind, one 1 m to the side (90 degrees off), one 20 m ahead.
    const std::vector<std::array<float, 3>> bodies{{0.f, 0.f, 3.f}, {0.f, 0.f, -2.f}, {1.f, 0.f, 0.f}, {0.f, 0.f, 20.f}};
    CHECK(ef::NearestAlong(form, 0.f, bodies, 8.f, kHalf) == std::optional<std::size_t>(0));
    // Aim -z (yaw pi): the one behind; aim +x (yaw pi/2): the side one.
    CHECK(ef::NearestAlong(form, 3.1415927f, bodies, 8.f, kHalf) == std::optional<std::size_t>(1));
    CHECK(ef::NearestAlong(form, 1.5707964f, bodies, 8.f, kHalf) == std::optional<std::size_t>(2));
    // Across the +-pi seam: yaw -3.1 still sees the body at bearing pi.
    CHECK(ef::NearestAlong(form, -3.1f, bodies, 8.f, kHalf) == std::optional<std::size_t>(1));
    // 40 degrees off is in, 50 out.
    const float r = 4.f;
    CHECK(ef::NearestAlong(form, 0.f, {{{r * std::sin(0.698f), 0.f, r * std::cos(0.698f)}}}, 8.f, kHalf).has_value());
    CHECK_FALSE(ef::NearestAlong(form, 0.f, {{{r * std::sin(0.873f), 0.f, r * std::cos(0.873f)}}}, 8.f, kHalf).has_value());
    // A body parked 500 m up, one on the form's own spot, no aim: none.
    CHECK_FALSE(ef::NearestAlong(form, 0.f, {{{0.f, 500.f, 3.f}}}, 8.f, kHalf).has_value());
    CHECK_FALSE(ef::NearestAlong(form, 0.f, {{{0.f, 0.f, 0.f}}}, 8.f, kHalf).has_value());
    CHECK_FALSE(ef::NearestAlong(form, std::nanf(""), bodies, 8.f, kHalf).has_value());
    // FlatMoved: the ground distance (the "form anim" end line's "moved"); height ignored.
    CHECK(ef::FlatMoved({0.f, 0.f, 0.f}, {3.f, 9.f, 4.f}) == doctest::Approx(5.f));
    CHECK(ef::FlatMoved({0.f, 0.f, 0.f}, {std::nanf(""), 0.f, 0.f}) == doctest::Approx(-1.f));
}

TEST_CASE("Row 4: with no lock-on the rush aims at the nearest other player in reach") {
    namespace ef = CoopEnemyForms;
    const std::array<float, 3> form{0.f, 0.f, 0.f};
    // NearestFoe: the nearest within reach on the ground; none past it.
    const std::vector<std::array<float, 3>> bodies{{6.f, 0.f, 0.f}, {0.f, 1.f, 3.f}, {20.f, 0.f, 0.f}};
    const auto foe = ef::NearestFoe(form, bodies, 8.f);
    REQUIRE(foe.has_value());
    CHECK((*foe)[2] == doctest::Approx(3.f));
    CHECK_FALSE(ef::NearestFoe(form, {{{20.f, 0.f, 0.f}}}, 8.f).has_value());
    // A parked twin 500 m up at the same x, z (nearer on the ground) is skipped.
    const auto live = ef::NearestFoe(form, {{{0.f, 500.f, 1.f}}, {{0.f, 0.f, 2.f}}}, 8.f);
    REQUIRE(live.has_value());
    CHECK((*live)[1] == doctest::Approx(0.f));
    // NearestFoeIndex names the body (its actor is the charge's target, NEXT2-32): the same pick as NearestFoe.
    CHECK(ef::NearestFoeIndex(form, bodies, 8.f) == std::optional<std::size_t>(1));
    CHECK(ef::NearestFoeIndex(form, {{{0.f, 500.f, 1.f}}, {{0.f, 0.f, 2.f}}}, 8.f) == std::optional<std::size_t>(1));
    CHECK_FALSE(ef::NearestFoeIndex(form, {}, 8.f).has_value());
    // The Moblin's RushAttack, a foe off Link's facing, no lock-on: the place goes through the foe, 8 m out.
    const ef::Kind& k = Row("CoopForm_Moblin");
    ef::Driver d(k);
    ef::Pad p = LinkPad(0.0f, 1.5707964f);  // (Link faces +x)
    p.attack = true;
    p.foe_at = std::array<float, 3>{0.f, 0.f, 3.f};
    const std::array<float, 3> at = p.link_at;
    auto m = d.Step(p, 1);
    REQUIRE(m);
    REQUIRE(m->place);
    CHECK((*m->place)[0] == doctest::Approx(at[0]).epsilon(0.001));
    CHECK((*m->place)[2] - at[2] == doctest::Approx(8.f));
    // A lock-on wins over the nearest player.
    ef::Driver e(k);
    p.lock_at = std::array<float, 3>{at[0] - 4.f, 0.f, at[2]};
    m = e.Step(p, 1);
    REQUIRE(m);
    REQUIRE(m->place);
    CHECK((*m->place)[0] - at[0] == doctest::Approx(-8.f));
}

// fix-owner8-form-attacks (owner 12-09: "All jumps/ jump attacks should be mapped to the jump button. jump takes
// priority if a form has both. just set the jump attack to smth else.")
TEST_CASE("fix-owner8-form-attacks: A is every form's jump, with no target the kind's own jump that needs none") {
    struct Want {
        const char* actor;
        std::int32_t free_verb;  // A with no lock-on target
        std::string_view free_variant;
        std::int32_t aimed_verb;  // A with ZL on a target
    };
    for (const Want w : {Want{"CoopForm_Stalfos", 114, "Chance", 13}, Want{"CoopForm_Wolfos", 31, "", 13},
                         Want{"CoopForm_Wolfos_White", 31, "", 13}, Want{"CoopForm_Dinolfos", 31, "", 13},
                         Want{"CoopForm_MiddleBoss_Lizalfos", 31, "", 13}, Want{"CoopForm_Tektite_Blue", 13, "", 13},
                         Want{"CoopForm_Tektite_Red", 13, "", 13}, Want{"CoopForm_MiddleBoss_BigOcto", 13, "", 13},
                         Want{"CoopForm_TorchSlug", 112, "", 112}}) {
        CAPTURE(w.actor);
        {
            Driver d(Row(w.actor));
            const auto m = Press(d, Driver::Button::jump, 1);
            REQUIRE(m);
            CHECK(m->verb == w.free_verb);
            CHECK(m->variant == w.free_variant);
            CHECK(d.AskedButton() == Driver::Button::jump);
            CHECK_FALSE(d.AskedNeedsTarget());
        }
        {
            Driver d(Row(w.actor));
            Pad p = LinkPad(0.0f);
            p.sink = true;
            p.target_slot = true;
            p.lock_at = std::array<float, 3>{0, 0, 3};
            const auto m = d.Step(p, 1, Slot{verb::kWait, false});
            REQUIRE(m);
            CHECK(m->verb == w.aimed_verb);
            CHECK(m->variant.empty());
            CHECK(d.AskedNeedsTarget() == (w.aimed_verb == 13 && w.free_verb != 13));
        }
    }
    // Every row with a jump (13), a jump attack (114) or a step jump (31) among its asks has one on A (a hide kind's
    // A is its hide pair, none of these).
    for (const Kind& k : kKinds) {
        CAPTURE(k.actor);
        bool jumps = false;
        for (const Ask* a : {&k.attack, &k.attack2, &k.special, &k.jump, &k.evade, &k.evade_back, &k.evade_left,
                             &k.evade_right, &k.evade_fwd}) {
            jumps = jumps || a->verb == 13 || a->verb == 114 || a->verb == 31;
        }
        if (jumps) {
            CHECK_FALSE(k.Hides());
            CHECK_FALSE(k.jump.Empty());
            CHECK((!k.jump.needs_target || !k.jump_free.Empty()));  // (never a dead A without ZL)
        }
    }
    // Jump wins A where a kind has both: the Stalfos' jump attack and the Wolfos' / Lizalfos' target jumps stay on ZR.
    CHECK(Row("CoopForm_Stalfos").special == Ask{.verb = 114, .variant = "Chance", .root_only = true});
    CHECK(Row("CoopForm_Wolfos").special.variant == "ToBehind");
    CHECK(Row("CoopForm_MiddleBoss_Lizalfos").special.variant == "Bend");
}

// owner8 form control P1 (design-owner8-form-control-2 build step 2, review rule B1): held, the walk's place is kLeadM
// along the head direction, never more than the kind's turn off the BODY's facing; at rest the stop is wanted every
// frame on the kind's rest verbs; an ability is busy (no call) and still cuts in; the Wait asks are unchanged.
TEST_CASE("form control P1: the place follows the head from the body's facing, the stop every rest frame") {
    namespace fd = CoopFormDrive;
    const Kind& k = Row("CoopForm_Stalfos");
    Driver d(k);
    constexpr float kPi = 3.14159265358979323846f;
    // Body faces +z (yaw 0), stick straight back (yaw pi): the place is 24 deg off the facing, not behind the body.
    Pad p = LinkPad(1.0f, kPi);
    p.body_facing_yaw = 0.0f;
    auto m = d.Step(p, 1, Slot{verb::kWait, false});
    REQUIRE(m);
    REQUIRE(m->place);
    const float place_yaw = std::atan2((*m->place)[0], (*m->place)[2]);
    CHECK(fd::AngleDeg(place_yaw, 0.0f) <= fd::kTurnDegPerFrame + 1e-3f);
    CHECK(std::hypot((*m->place)[0], (*m->place)[2]) == doctest::Approx(Driver::kLeadM));
    CHECK(d.Drive().want == fd::Want::head);
    CHECK(fd::AngleDeg(std::atan2(d.Drive().dir[0], d.Drive().dir[2]), place_yaw) < 0.01f);
    d.Answer(true, 1);
    // Facing unread: today's place along the stick, no call.
    Pad q = LinkPad(1.0f, kPi);
    m = d.Step(q, 2, Slot{k.walk, false});
    REQUIRE(m);
    CHECK((*m->place)[2] == doctest::Approx(-Driver::kLeadM));
    CHECK(d.Drive().want == fd::Want::none);
    d.Answer(true, 2);
    // Let go: the stop on every frame (100 of 100) while the slot holds Wait or the kind's walk; Wait asked as before.
    int stops = 0, waits = 0;
    for (std::uint64_t f = 3; f < 103; ++f) {
        Pad r = LinkPad(0.0f);
        r.body_facing_yaw = 0.0f;
        const auto w = d.Step(r, f, Slot{f == 3 ? k.walk : verb::kWait, false});
        stops += d.Drive().want == fd::Want::stop ? 1 : 0;
        waits += w && w->verb == verb::kWait ? 1 : 0;
        if (w) {
            d.Answer(true, f);
        }
    }
    CHECK(stops == 100);
    CHECK(waits == 100);
    // A world verb (Fall / Land) in the slot: nothing.
    Pad r = LinkPad(0.0f);
    r.body_facing_yaw = 0.0f;
    d.Step(r, 200, Slot{verb::kWait, true});
    CHECK(d.Drive().want == fd::Want::none);
    // An ability cuts in: busy, no call while it plays.
    Pad a = LinkPad(1.0f, 1.0f);
    a.body_facing_yaw = 0.0f;
    a.attack = true;
    m = d.Step(a, 201, Slot{verb::kWait, false});
    REQUIRE(m);
    CHECK(m->verb == k.attack.verb);
    CHECK(d.Drive().want == fd::Want::none);
    d.Answer(true, 201);
    a.attack = false;
    d.Step(a, 202, Slot{k.attack.verb, false});
    CHECK(d.Drive().want == fd::Want::none);
}

TEST_CASE("form control P1: hop and circle kinds are never headed, stopped at rest") {
    namespace fd = CoopFormDrive;
    for (const char* actor : {"CoopForm_Tektite_Red", "CoopForm_MiddleBoss_BigOcto"}) {
        const Kind& k = Row(actor);
        CHECK((k.hop || k.head_off));
        Driver d(k);
        Pad p = LinkPad(1.0f, 2.0f);
        p.body_facing_yaw = 0.0f;
        const auto m = d.Step(p, 1, Slot{verb::kWait, false});
        REQUIRE(m);
        CHECK((*m->place)[0] == doctest::Approx(Driver::kLeadM * std::sin(2.0f)));  // (today's place along the stick)
        CHECK(d.Drive().want == fd::Want::none);
        Driver e(k);
        Pad r = LinkPad(0.0f);
        e.Step(r, 1, Slot{verb::kWait, false});
        CHECK(e.Drive().want == fd::Want::stop);
    }
}

TEST_CASE("form hearts: a form takes Link's own life and max, and gives what it lost back (fix-form-hp-swap-0141)") {
    FormHearts h;
    // Link 80 of 80 (20 hearts) becomes a Wolfos (the enemy's own 9 of 9): the form gets 80 of 80, not 9.
    const auto want = h.Take(FormHearts::Pair{80, 80});
    REQUIRE(want);
    CHECK(want->life == 80);
    CHECK(want->max == 80);
    h.Held(true);
    CHECK(h.Asked());
    CHECK(h.Taken());
    CHECK_FALSE(h.Take(FormHearts::Pair{80, 80}));  // once a form
    CHECK_FALSE(h.Keep(80, 80));                      // the max held: nothing to write again
    // Hit for 3 hearts as the form, then swap back: Link 80 -> 68.
    CHECK(h.Back(68, false, 80, 80) == 68);
    // No loss: no write.
    CHECK_FALSE(h.Back(80, false, 80, 80));
    // A death is Link's lethal loss, never a hand-back.
    CHECK_FALSE(h.Back(0, true, 80, 80));
    CHECK_FALSE(h.Back(5, true, 80, 80));
    // Link healed by co-op while formed (life 80 -> 72 when taken, 76 now): the form's loss moves his life now.
    FormHearts g;
    REQUIRE(g.Take(FormHearts::Pair{72, 80}));
    g.Held(true);
    CHECK(g.Back(70, false, 76, 80) == 74);
    CHECK(g.Back(80, false, 76, 80) == 80);  // clamped to his max
    CHECK(g.Back(1, false, 20, 80) == 1);    // never 0 by a hand-back (the form lived)
}

TEST_CASE("form hearts: Link hurt keeps his hearts in the form, and a form after a form takes the hand-back") {
    FormHearts a;
    REQUIRE(a.Take(FormHearts::Pair{30, 80}));
    a.Held(true);
    const auto back = a.Back(22, false, 30, 80);
    REQUIRE(back == 22);
    FormHearts b;  // the next form starts from Link's 22
    const auto want = b.Take(FormHearts::Pair{*back, 80});
    REQUIRE(want);
    CHECK(want->life == 22);
    CHECK(want->max == 80);
    // A life above the max (never seen) is cut to it.
    FormHearts c;
    CHECK(c.Take(FormHearts::Pair{90, 80})->life == 80);
}

TEST_CASE("form hearts: no Link pair or a refused write keeps the enemy's own life and gives nothing back") {
    FormHearts h;
    for (int i = 0; i + 1 < FormHearts::kTakeFrames; ++i) {
        CHECK_FALSE(h.Take(std::nullopt));
        CHECK_FALSE(h.Asked());
    }
    CHECK_FALSE(h.Take(std::nullopt));
    CHECK(h.Asked());  // gave up
    CHECK_FALSE(h.Taken());
    CHECK_FALSE(h.Take(FormHearts::Pair{80, 80}));
    CHECK_FALSE(h.Back(5, false, 80, 80));
    FormHearts r;
    REQUIRE(r.Take(FormHearts::Pair{80, 80}));
    r.Held(false);
    CHECK_FALSE(r.Taken());
    CHECK_FALSE(r.Back(40, false, 80, 80));
    CHECK_FALSE(r.Keep(9, 9));
    // Link waits a few reads, then is read: taken.
    FormHearts w;
    CHECK_FALSE(w.Take(FormHearts::Pair{0, 80}));
    REQUIRE(w.Take(FormHearts::Pair{48, 80}));
}

TEST_CASE("form hearts: the enemy's set-up writing its max again gets Link's pair again, a few times at most") {
    FormHearts h;
    REQUIRE(h.Take(FormHearts::Pair{80, 80}));
    h.Held(true);
    for (int i = 0; i < FormHearts::kKeepWrites; ++i) {
        const auto again = h.Keep(9, 72);
        REQUIRE(again);
        CHECK(again->life == 72);
        CHECK(again->max == 80);
    }
    CHECK_FALSE(h.Keep(9, 72));  // given up: the form keeps the game's
    CHECK_FALSE(h.Taken());
    CHECK_FALSE(h.Back(5, false, 80, 80));
}

TEST_CASE("form hearts: Mirror moves a heal of Link's hidden word into the form (design-form-world-parity-0143 P1)") {
    FormHearts none;  // no take: nothing
    CHECK_FALSE(none.Mirror(12, 4, 12, false, false).form);
    CHECK_FALSE(none.Mirror(12, 4, 12, false, false).link);

    FormHearts h;
    REQUIRE(h.Take(FormHearts::Pair{12, 12}));  // swapped full
    h.Held(true);
    // the form lost to 4: Link's word follows it
    auto w = h.Mirror(12, 4, 12, false, false);
    CHECK_FALSE(w.form);
    REQUIRE(w.link);
    CHECK(*w.link == 4);
    CHECK(w.moved == 0);
    // a potion: Link 4 -> 8, the form gets it
    w = h.Mirror(8, 4, 12, false, false);
    REQUIRE(w.form);
    CHECK(*w.form == 8);
    CHECK_FALSE(w.link);  // (Link's word is 8 already)
    CHECK(w.moved == 4);
    // two heals in a row
    w = h.Mirror(10, 8, 12, false, false);
    CHECK(*w.form == 10);
    w = h.Mirror(11, 10, 12, false, false);
    CHECK(*w.form == 11);
    // a heal past the max clamps at 12
    w = h.Mirror(16, 11, 12, false, false);
    REQUIRE(w.form);
    CHECK(*w.form == 12);
    REQUIRE(w.link);
    CHECK(*w.link == 12);
    // the form full: no change
    w = h.Mirror(12, 12, 12, false, false);
    CHECK_FALSE(w.form);
    CHECK_FALSE(w.link);
    // Back after mirroring = the form's last life
    CHECK_FALSE(h.Back(12, false, 12, 12));  // (no change)
    REQUIRE(h.Back(7, false, 12, 12));
    CHECK(*h.Back(7, false, 12, 12) == 7);
}

TEST_CASE("form hearts: Mirror: a hidden-Link loss costs the form, never below 1, died, downed, life 0: no writes") {
    FormHearts h;
    REQUIRE(h.Take(FormHearts::Pair{8, 12}));
    h.Held(true);
    auto w = h.Mirror(6, 8, 12, false, false);  // his own rule: 8 -> 6
    REQUIRE(w.form);
    CHECK(*w.form == 6);
    CHECK(w.moved == -2);
    w = h.Mirror(1, 6, 12, false, false);  // a loss past the form's life leaves 1
    REQUIRE(w.form);
    CHECK(*w.form == 1);
    CHECK_FALSE(w.link);
    CHECK_FALSE(h.Mirror(5, 1, 12, true, false).form);   // died
    CHECK_FALSE(h.Mirror(5, 1, 12, false, true).form);   // downed
    CHECK_FALSE(h.Mirror(5, 0, 12, false, false).form);  // the form at 0 takes no heal
    CHECK_FALSE(h.Mirror(0, 1, 12, false, false).link);  // Link's word 0: none
}

TEST_CASE("form hearts: Back after a heal on the last frame keeps the heal, a mirror not held stops it") {
    FormHearts h;
    REQUIRE(h.Take(FormHearts::Pair{12, 12}));
    h.Held(true);
    REQUIRE(h.Mirror(12, 4, 12, false, false).link);  // Link's word 4
    // a potion lands on the last frame, unmirrored: Link 4 -> 8, the form still 4: Link keeps his 8 (no write)
    CHECK_FALSE(h.Back(4, false, 8, 12));
    REQUIRE(h.Back(3, false, 8, 12));  // (and a hit on that frame too: 8 + 3 - 4)
    CHECK(*h.Back(3, false, 8, 12) == 7);

    FormHearts f;  // the form's write not held: taken stays, the heal is still in Back's sum
    REQUIRE(f.Take(FormHearts::Pair{12, 12}));
    f.Held(true);
    REQUIRE(f.Mirror(12, 4, 12, false, false).link);
    REQUIRE(f.Mirror(8, 4, 12, false, false).form);
    f.MirrorNotHeld(false, 8);
    CHECK(f.MirrorStopped());
    CHECK_FALSE(f.Mirror(10, 4, 12, false, false).form);  // stopped
    CHECK_FALSE(f.Back(4, false, 8, 12));                // Link keeps the heal on his own word (8)
    CHECK(*f.Back(2, false, 8, 12) == 6);                // the form's later loss of 2 still counts

    FormHearts l;  // the form took it, Link's write not held: Back = the form's life
    REQUIRE(l.Take(FormHearts::Pair{12, 12}));
    l.Held(true);
    REQUIRE(l.Mirror(12, 4, 12, false, false).link);
    l.MirrorNotHeld(true, 12);  // (Link's word still 12)
    CHECK(*l.Back(4, false, 12, 12) == 4);
}

TEST_CASE("form pickup watch: N1 lines for a pickup near the form (design-form-world-parity-0143 P1)") {
    CHECK(IsFormPickup("Obj_Heart"));
    CHECK(IsFormPickup("Obj_Rupee_Green"));
    CHECK(IsFormPickup("Obj_MagicJar_Small"));
    CHECK(IsFormPickup("Item_Token_Gold"));
    CHECK_FALSE(IsFormPickup("Obj_Pot"));
    PickupWatch p;
    using S = PickupWatch::Seen;
    CHECK(p.Step({S{1, "Obj_Heart", 0.5f}, S{2, "Obj_Rupee_Blue", 3.0f}}, 0).empty());
    CHECK(p.Step({S{1, "Obj_Heart", 0.5f}, S{2, "Obj_Rupee_Blue", 3.0f}}, 24).empty());
    auto lines = p.Step({S{1, "Obj_Heart", 0.4f}, S{2, "Obj_Rupee_Blue", 0.8f}}, 30);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "form pickup: Obj_Heart at 0.40 m for 30 frames, still there");
    lines = p.Step({S{1, "Obj_Heart", 0.4f}}, 36);  // the rupee went while near
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "form pickup: Obj_Rupee_Blue went at 0.80 m");
    CHECK(p.Step({S{1, "Obj_Heart", 2.0f}}, 42).empty());  // walked off: no line
    CHECK(p.Step({}, 48).empty());                       // (not near any more: no "went")
}

TEST_CASE("link no-hit window: N2 counts bit 1 after a drop of Link's life outside a form") {
    NoHitWindow n;
    int bit_frames = 3;
    const auto bit = [&]() -> std::optional<bool> { return bit_frames-- > 0; };
    CHECK_FALSE(n.Step(12, true, bit).done);
    CHECK_FALSE(n.Watching());
    CHECK_FALSE(n.Step(10, true, bit).done);  // the drop: bit held (1)
    CHECK(n.Watching());
    CHECK_FALSE(n.Step(10, true, bit).done);  // (2)
    CHECK_FALSE(n.Step(10, true, bit).done);  // (3)
    auto out = n.Step(10, true, bit);         // cleared
    CHECK(out.done);
    CHECK(out.seen);
    CHECK(out.frames == 3);
    // a drop with no bit at all: done after kWaitFrames
    const auto never = []() -> std::optional<bool> { return false; };
    CHECK_FALSE(n.Step(8, true, never).done);
    for (int i = 1; i + 1 < NoHitWindow::kWaitFrames; ++i) CHECK_FALSE(n.Step(8, true, never).done);
    out = n.Step(8, true, never);
    CHECK(out.done);
    CHECK_FALSE(out.seen);
    // in a form: nothing watched
    CHECK_FALSE(n.Step(4, false, bit).done);
    CHECK_FALSE(n.Watching());
}

TEST_CASE("form attack aim: fix-form-attack-direction-0141, AimFor picks lock, else stick, else the body's facing") {
    Pad p = LinkPad(0.0f, 0.5f);  // (stick at rest: the stick's yaw is no aim)
    p.body_facing_yaw = 1.0f;
    auto [yaw, by] = Driver::AimFor(p);
    REQUIRE(yaw);
    CHECK(*yaw == doctest::Approx(1.0f));
    CHECK(by == Driver::AimBy::facing);
    p.stick = 1.0f;
    p.stick_yaw = -2.0f;
    std::tie(yaw, by) = Driver::AimFor(p);
    CHECK(*yaw == doctest::Approx(-2.0f));
    CHECK(by == Driver::AimBy::stick);
    p.no_input = true;  // (the strip / a menu has the stick: no stick aim)
    std::tie(yaw, by) = Driver::AimFor(p);
    CHECK(by == Driver::AimBy::facing);
    p.no_input = false;
    p.lock_at = std::array<float, 3>{3, 0, 0};  // due +x of the body at the origin
    std::tie(yaw, by) = Driver::AimFor(p);
    CHECK(*yaw == doctest::Approx(std::atan2(1.0f, 0.0f)));
    CHECK(by == Driver::AimBy::lock);
}

TEST_CASE("form attack aim: PR 389 row 4, the nearest player is below the stick and the lock, above the facing") {
    Pad p = LinkPad(0.0f, 0.5f);  // (stick at rest)
    p.body_facing_yaw = 1.0f;
    p.foe_at = std::array<float, 3>{0, 0, 3};  // due +z of the body at the origin
    auto [yaw, by] = Driver::AimFor(p);
    REQUIRE(yaw);
    CHECK(*yaw == doctest::Approx(0.0f));
    CHECK(by == Driver::AimBy::foe);
    p.stick = 1.0f;  // the stick held: it wins over the nearest player
    p.stick_yaw = -2.0f;
    std::tie(yaw, by) = Driver::AimFor(p);
    CHECK(*yaw == doctest::Approx(-2.0f));
    CHECK(by == Driver::AimBy::stick);
    p.lock_at = std::array<float, 3>{3, 0, 0};  // a lock-on wins over both
    std::tie(yaw, by) = Driver::AimFor(p);
    CHECK(by == Driver::AimBy::lock);
}

TEST_CASE("form attack aim: fix-form-attack-direction-0141, an attack is aimed along the stick and held while it plays") {
    const Kind& k = Row("CoopForm_Wolfos");
    Driver d(k);
    Run(d, LinkPad(0.0f), 1, 9);
    Pad p = LinkPad(1.0f, 1.5f);  // stick held toward yaw 1.5, the body (and Link) still facing 0
    p.facing_yaw = 0.0f;
    p.body_facing_yaw = 0.0f;
    p.attack = true;
    auto m = d.Step(p, 10, Slot{verb::kRun, false});
    REQUIRE(m);
    CHECK(m->verb == verb::kBasicAttack);
    REQUIRE(d.AimYaw());
    CHECK(*d.AimYaw() == doctest::Approx(1.5f));
    CHECK(d.AimSource() == Driver::AimBy::stick);
    REQUIRE(m->place);  // the ask's place ahead along the aim, not along the old facing
    CHECK((*m->place)[0] == doctest::Approx(Driver::kAbilityAheadM * std::sin(1.5f)));
    CHECK((*m->place)[2] == doctest::Approx(Driver::kAbilityAheadM * std::cos(1.5f)));
    d.Answer(true, 10);
    REQUIRE(d.Playing());
    // The stick swings and the body turns while it plays: the aim stays the press's.
    Pad later = LinkPad(1.0f, -1.0f);
    later.body_facing_yaw = 0.7f;
    d.Step(later, 11, Slot{verb::kBasicAttack, false});
    REQUIRE(d.AimYaw());
    CHECK(*d.AimYaw() == doctest::Approx(1.5f));
    // Its end: the locomotion ask drops the aim.
    for (std::uint64_t f = 12; f <= 200 && d.AimYaw(); ++f) {
        d.Step(LinkPad(1.0f), f, Slot{d.Playing() ? verb::kBasicAttack : verb::kRun, false});
        d.Answer(true, f);
    }
    CHECK_FALSE(d.AimYaw());
    CHECK(d.AimSource() == Driver::AimBy::none);
}

TEST_CASE("form attack aim: fix-form-attack-direction-0141 round 2, a Tektite's hop after an attack takes the stick's way, not the attack's") {
    const Kind& k = Row("CoopForm_Tektite_Blue");
    REQUIRE(k.hop);
    Driver d(k);
    Run(d, LinkPad(0.0f), 1, 9);
    Pad p = LinkPad(0.0f);
    p.body_facing_yaw = 0.0f;
    p.attack = true;
    auto m = d.Step(p, 10, Slot{verb::kWait, false});
    REQUIRE(m);
    REQUIRE(d.AimYaw());
    CHECK(*d.AimYaw() == doctest::Approx(0.0f));  // (stick at rest: the body's facing)
    d.Answer(true, 10);
    // The stick is held another way at once (no rest between: no Wait drops the attack's aim): the hop's own aim.
    std::optional<float> hop_aim;
    for (std::uint64_t f = 11; f <= 400 && !hop_aim; ++f) {
        Pad h = LinkPad(0.5f, 0.1f);  // held toward yaw 0.1 (within the head's turn of the facing 0)
        h.body_facing_yaw = 0.0f;
        const bool was_playing = d.Playing();
        if (auto a = d.Step(h, f, Slot{was_playing ? verb::kBasicAttack : verb::kWait, false})) {
            if (!d.AskedCarryOn() && a->verb == k.walk) {
                REQUIRE(d.AimYaw());
                hop_aim = d.AimYaw();
                CHECK(d.AimSource() == Driver::AimBy::stick);
            }
        }
        d.Answer(true, f);
    }
    REQUIRE(hop_aim);
    CHECK(*hop_aim == doctest::Approx(0.1f).epsilon(0.02));
}

TEST_CASE("form attack aim: fix-form-attack-direction-0141, R's evade is not aimed") {
    const Kind& k = Row("CoopForm_Wolfos");
    Driver d(k);
    Run(d, LinkPad(0.0f), 1, 9);
    Pad p = LinkPad(1.0f, 1.5f);
    p.evade = true;
    p.dir = Dir::back;
    d.Step(p, 10, Slot{verb::kRun, false});
    CHECK_FALSE(d.AimYaw());
}


// fix-form-place-move-0143: a place move asked for our Link while a form is on (CoopBoss::MoveLink's AskMove). The rule
// takes no move kind: the teleport, its arrival, the downed respawn, the boss pull and entry, the spirit's door and the
// test move all get the one answer of each row.
TEST_CASE("place move while formed: fix-form-place-move-0143, the table") {
    struct Row {
        const char* name;
        PlaceMoveWorld w;
        bool formed, move_form, hold_next;
    };
    const Row rows[] = {
        {"no form (solo, forms off, downed Link)", {false, false, false, false}, false, false, false},
        {"no form, a stale live flag", {false, false, true, false}, false, false, false},
        {"form on, live", {true, false, true, false}, true, true, false},
        {"form on, dying", {true, false, true, true}, true, true, false},
        {"form asked, not made yet", {true, false, false, false}, true, false, true},
        {"switch, old form still live", {true, true, true, false}, true, true, true},
        {"switch gap, no form live", {false, true, false, false}, true, false, true},
        {"switch, next form asked, not live", {true, true, false, false}, true, false, true},
    };
    const char* kinds[] = {"teleport to a player", "trip arrival", "entrance respawn", "boss pull", "boss entry",
                           "spirit door", "test move"};
    for (const Row& r : rows) {
        for (const char* kind : kinds) {
            CAPTURE(r.name);
            CAPTURE(kind);
            const PlaceMoveOut o = PlaceMoveFor(r.w);
            CHECK(o.formed == r.formed);
            CHECK(o.move_form == r.move_form);
            CHECK(o.hold_next == r.hold_next);
            // never both: the form moved (Link follows) or Link moved, one body each move
            CHECK_FALSE((o.move_form && !o.formed));
        }
    }
}

TEST_CASE("place move while formed: fix-form-place-move-0143, the log text and the held place") {
    PlaceMoveWorld live{true, false, true, false};
    CHECK(PlaceMoveText(live, PlaceMoveFor(live)) == "the form moved there (Link follows on it)");
    PlaceMoveWorld dying{true, false, true, true};
    CHECK(PlaceMoveText(dying, PlaceMoveFor(dying)).find("dying form moved there") != std::string::npos);
    PlaceMoveWorld making{true, false, false, false};
    CHECK(PlaceMoveText(making, PlaceMoveFor(making)) ==
          "no live form yet: Link moved; the form being made goes there at its first live frame");
    PlaceMoveWorld gap{false, true, false, false};
    CHECK(PlaceMoveText(gap, PlaceMoveFor(gap)).find("a switch runs") != std::string::npos);
    PlaceMoveWorld none{};
    CHECK(PlaceMoveText(none, PlaceMoveFor(none)) == "no form: Link moved");
    // The held place: only a next form made elsewhere, only within the hold.
    CHECK(HeldPlaceTaken(40.0f, 0));
    CHECK(HeldPlaceTaken(40.0f, kPlaceHoldMs));
    CHECK_FALSE(HeldPlaceTaken(40.0f, kPlaceHoldMs + 1));
    CHECK_FALSE(HeldPlaceTaken(kPlaceJumpM, 10));  // (made at the moved Link's place: stays)
    CHECK_FALSE(HeldPlaceTaken(0.2f, 10));
    CHECK(kPlaceHoldMs == 3000 + Session::kMakeMs);
}

// design-form-swap-effect-0143 phase 1: the swap effect's timing rule (coop_form_swap_effect.h).
TEST_CASE("form swap effect: in at the ask, the swirl again at a late first live frame, out at an effect leave") {
    namespace sw = CoopFormSwapEffect;
    using In = sw::Rule::In;
    sw::Rule r;
    CHECK(r.Step({}, 0).emit == sw::Emit::none);  // no body: nothing
    // A quick make: in at the ask (Link still shown), nothing more at live.
    CHECK(r.Step(In{.epoch = 1}, 1000).emit == sw::Emit::in);
    CHECK(r.Step(In{.epoch = 1}, 1016).emit == sw::Emit::none);
    auto o = r.Step(In{.epoch = 1, .live = true}, 1000 + sw::kCoverMs);
    CHECK(o.emit == sw::Emit::none);
    CHECK(o.went_live);
    CHECK(o.live_after_ms == sw::kCoverMs);
    CHECK_FALSE(r.Step(In{.epoch = 1, .live = true}, 3000).went_live);  // (once)
    // The player's own end: out the frame the body goes; a body that went quietly: nothing.
    CHECK(r.Step(In{.effect_leave = true}, 4000).emit == sw::Emit::out);
    CHECK(r.Step(In{.effect_leave = true}, 4016).emit == sw::Emit::none);  // (no body any more)
    CHECK(r.Step(In{.epoch = 2}, 5000).emit == sw::Emit::in);
    CHECK(r.Step(In{.effect_leave = false}, 5100).emit == sw::Emit::none);  // a death, event, scene...: quiet
    // A slow make: the swirl once more at the first live frame.
    CHECK(r.Step(In{.epoch = 3}, 6000).emit == sw::Emit::in);
    o = r.Step(In{.epoch = 3, .live = true}, 6000 + sw::kCoverMs + 1);
    CHECK(o.emit == sw::Emit::cover);
    CHECK(o.live_after_ms == sw::kCoverMs + 1);
    // Asked and live in one frame: the in only.
    sw::Rule q;
    CHECK(q.Step(In{.epoch = 9, .live = true}, 100).emit == sw::Emit::in);
}

TEST_CASE("form swap effect: quiet starts, form to form, and the leave reasons that show the out") {
    namespace sw = CoopFormSwapEffect;
    using In = sw::Rule::In;
    // A quiet start (a possession, a restore after a load): no in and no cover; its own end still shows when asked.
    sw::Rule r;
    CHECK(r.Step(In{.epoch = 1, .quiet_start = true}, 0).emit == sw::Emit::none);
    CHECK(r.Step(In{.epoch = 1, .live = true}, 2000).emit == sw::Emit::none);
    CHECK(r.Step(In{.effect_leave = true}, 3000).emit == sw::Emit::out);
    // Form to form on our screen: the old body's out, the next body starts quietly (the switch), its own end shows.
    CHECK(r.Step(In{.epoch = 2}, 4000).emit == sw::Emit::in);
    CHECK(r.Step(In{.epoch = 2, .live = true}, 4016).emit == sw::Emit::none);
    CHECK(r.Step(In{.effect_leave = true}, 5000).emit == sw::Emit::out);
    CHECK(r.Step(In{.epoch = 3, .quiet_start = true}, 5016).emit == sw::Emit::none);
    CHECK(r.Step(In{.epoch = 3, .live = true}, 6500).emit == sw::Emit::none);  // (no cover after a quiet start)
    // Another body the same frame (a watcher's new epoch): one out, no in, no cover.
    CHECK(r.Step(In{.epoch = 4, .effect_leave = true}, 7000).emit == sw::Emit::out);
    CHECK(r.Epoch() == 4);
    CHECK(r.Step(In{.epoch = 4, .live = true}, 9000).emit == sw::Emit::none);
    CHECK(r.Step(In{.effect_leave = true}, 9100).emit == sw::Emit::out);
    // The leave reasons (design 4.4): the player's own ends show it, every other end is quiet.
    CHECK(sw::EffectLeave(Leave::button));
    CHECK(sw::EffectLeave(Leave::do_action));
    for (const Leave l : {Leave::none, Leave::not_made, Leave::no_driver, Leave::link_dead, Leave::form_gone,
                          Leave::event, Leave::scene, Leave::void_out, Leave::switch_off, Leave::form_dead}) {
        CHECK_FALSE(sw::EffectLeave(l));
    }
    // The restore's quiet start is taken once.
    CHECK_FALSE(sw::TakeQuietNextStart());
    sw::QuietNextStart();
    CHECK(sw::TakeQuietNextStart());
    CHECK_FALSE(sw::TakeQuietNextStart());
}

// design-form-keep-over-load-0143 Phase 1: a form ended by a loading zone is taken again on arrival.
namespace {
StartWorld KeepOk() {
    StartWorld w;
    w.form_in_pack = true;
    w.link_life = 12;
    return w;
}
KeepSeen KeepHere() {
    KeepSeen s;
    s.reading = true;
    s.link_known = true;
    return s;
}
KeepSeen KeepLoad() {
    KeepSeen s;
    s.reading = false;
    s.link_known = false;
    return s;
}
}  // namespace

TEST_CASE("enemy forms keep: the again rule table") {
    struct KeepRuleRow { Leave l; Again plain; };
    const KeepRuleRow rows[] = {
        {Leave::scene, Again::on_arrival},     {Leave::form_gone, Again::if_load}, {Leave::void_out, Again::if_load},
        {Leave::event, Again::after_event},    {Leave::do_action, Again::never},   {Leave::button, Again::never},
        {Leave::link_dead, Again::never},      {Leave::form_dead, Again::never},   {Leave::switch_off, Again::never},
        {Leave::not_made, Again::never},       {Leave::no_driver, Again::never},   {Leave::none, Again::never},
    };
    for (const KeepRuleRow& r : rows) {
        CAPTURE(LeaveName(r.l));
        CHECK(AgainFor(r.l, false, false) == r.plain);
        CHECK(AgainFor(r.l, true, false) == Again::never);  // a possession is never owed
    }
    CHECK(AgainFor(Leave::do_action, false, true) == Again::after_act);  // (Phase 3, LICHII_COOP_FORM_KEEP_ACTS)

    // The verdict while owed, by what is seen (design 3.1's second table).
    CHECK(KeepVerdict(KeepOk(), KeepHere()).verdict == KeepWait::start);
    struct KeepCase { const char* what; StartWorld w; KeepSeen s; KeepWait want; };
    std::vector<KeepCase> vs;
    auto add = [&](const char* what, auto change_w, auto change_s, KeepWait want) {
        KeepCase v{what, KeepOk(), KeepHere(), want};
        change_w(v.w);
        change_s(v.s);
        vs.push_back(v);
    };
    const auto none_w = [](StartWorld&) {};
    const auto none_s = [](KeepSeen&) {};
    add("title", none_w, [](KeepSeen& s) { s.in_game = false; }, KeepWait::drop);
    add("switch off", [](StartWorld& w) { w.switch_on = false; }, none_s, KeepWait::drop);
    add("button / strip / pick", none_w, [](KeepSeen& s) { s.player_input = true; }, KeepWait::drop);
    add("a form on", none_w, [](KeepSeen& s) { s.form_on = true; }, KeepWait::drop);
    add("downed", [](StartWorld& w) { w.downed = true; }, none_s, KeepWait::drop);
    add("loss owed", [](StartWorld& w) { w.dying = true; }, none_s, KeepWait::drop);
    add("life 0", [](StartWorld& w) { w.link_life = 0; }, none_s, KeepWait::drop);
    add("adult", [](StartWorld& w) { w.child = false; }, none_s, KeepWait::drop);
    add("not killed", [](StartWorld& w) { w.killed = false; }, none_s, KeepWait::drop);
    add("not in pack", [](StartWorld& w) { w.form_in_pack = false; }, none_s, KeepWait::drop);
    add("pack held", [](StartWorld& w) { w.pack_held = true; }, none_s, KeepWait::drop);
    add("no reading", none_w, [](KeepSeen& s) { s.reading = false; }, KeepWait::wait);
    add("Link not found", none_w, [](KeepSeen& s) { s.link_known = false; }, KeepWait::wait);
    add("life unread", [](StartWorld& w) { w.link_life.reset(); }, none_s, KeepWait::wait);
    add("event", [](StartWorld& w) { w.event = true; }, none_s, KeepWait::wait);
    add("menu", [](StartWorld& w) { w.menu = true; }, none_s, KeepWait::wait);
    add("in air", [](StartWorld& w) { w.link = LinkAt::air; }, none_s, KeepWait::wait);
    add("swimming", [](StartWorld& w) { w.link = LinkAt::swim; }, none_s, KeepWait::wait);
    add("climbing", [](StartWorld& w) { w.link = LinkAt::climb; }, none_s, KeepWait::wait);
    add("crawling", [](StartWorld& w) { w.link = LinkAt::crawl; }, none_s, KeepWait::wait);
    add("riding", [](StartWorld& w) { w.link = LinkAt::ride; }, none_s, KeepWait::wait);
    add("on a horse", [](StartWorld& w) { w.riding_horse = true; }, none_s, KeepWait::wait);
    add("mid action", [](StartWorld& w) { w.link = LinkAt::busy; }, none_s, KeepWait::wait);
    add("carrying", [](StartWorld& w) { w.lifting = true; }, none_s, KeepWait::wait);
    add("carried", [](StartWorld& w) { w.carried = true; }, none_s, KeepWait::wait);
    add("held", [](StartWorld& w) { w.held_riding = true; }, none_s, KeepWait::wait);
    add("stunned", [](StartWorld& w) { w.stunned = true; }, none_s, KeepWait::wait);
    // a drop seen during the load is a drop (not waited out)
    add("downed in a load", [](StartWorld& w) { w.downed = true; }, [](KeepSeen& s) { s.reading = false; },
        KeepWait::drop);
    for (const KeepCase& v : vs) {
        CAPTURE(v.what);
        CHECK(KeepVerdict(v.w, v.s).verdict == v.want);
    }
    CHECK(KeepVerdict(KeepOk(), KeepLoad()).load);
    StartWorld held = KeepOk();
    held.pack_held = true;
    CHECK(KeepVerdict(held, KeepHere()).no_start == NoStart::pack_held);  // (its chat line)
}

TEST_CASE("enemy forms keep: taken on arrival, Link hidden 3 s at most") {
    Keep k;
    CHECK(k.Idle());
    CHECK_FALSE(k.Step(KeepOk(), KeepHere(), 0).start);  // no form ever on: nothing owed, nothing done
    // The zone: Leave::scene with no reading.
    auto o = k.Ended(Leave::scene, false, 3, false, 1000);
    CHECK(o.owed);
    CHECK(k.Kind() == 3);
    CHECK(k.Hide());  // the old Link stays hidden
    std::uint64_t t = 1000;
    for (int i = 0; i < 50; ++i) {  // the load
        t += 33;
        CHECK_FALSE(k.Step(KeepOk(), KeepLoad(), t).start);
        CHECK(k.Hide());
    }
    // The new Link is found: hidden, settle kArriveSettle frames, then one start.
    int frames = 0;
    bool started = false;
    while (!started && frames < 100) {
        t += 33;
        ++frames;
        started = k.Step(KeepOk(), KeepHere(), t).start;
        CHECK(k.Hide());
    }
    CHECK(started);
    CHECK(frames == Keep::kArriveSettle);
    // Being made: still hidden, then the live form ends the keep.
    KeepSeen making = KeepHere();
    making.form_on = true;
    t += 33;
    CHECK_FALSE(k.Step(KeepOk(), making, t).start);
    CHECK(k.Hide());
    making.form_live = true;
    t += 33;
    o = k.Step(KeepOk(), making, t);
    CHECK(o.taken);
    CHECK(o.found_after == 51);
    CHECK(o.live_after_ms == 66);
    CHECK(k.Idle());
    CHECK_FALSE(k.Hide());

    SUBCASE("the hide ends 3 s after Link is found, the kind stays owed") {
        Keep h;
        h.Ended(Leave::scene, false, 1, false, 0);
        h.Step(KeepOk(), KeepLoad(), 10);
        CHECK(h.Hide());
        h.Step(KeepOk(), KeepHere(), 20);  // found (settle 1)
        CHECK(h.Hide());
        h.Step(KeepOk(), KeepLoad(), 20 + Keep::kHideMostMs + 1);  // (no reading again: no change but the cap)
        CHECK_FALSE(h.Hide());
        CHECK_FALSE(h.Idle());
    }
    SUBCASE("an event on arrival shows Link at once, the kind is taken after it") {
        Keep h;
        h.Ended(Leave::scene, false, 1, false, 0);
        StartWorld ev = KeepOk();
        ev.event = true;
        h.Step(ev, KeepHere(), 10);
        CHECK_FALSE(h.Hide());
        bool s2 = false;
        for (int i = 0; i < Keep::kArriveSettle; ++i) {
            s2 = h.Step(KeepOk(), KeepHere(), 20 + i).start;
        }
        CHECK(s2);
    }
    SUBCASE("an arrival that drops Link in keeps him hidden to the ground, 3 s at most, and in the water he is shown") {
        Keep h;
        h.Ended(Leave::scene, false, 1, false, 0);
        StartWorld fall = KeepOk();
        fall.link = LinkAt::air;
        for (int i = 0; i < 20; ++i) {
            CHECK_FALSE(h.Step(fall, KeepHere(), 10 + i).start);
            CHECK(h.Hide());
        }
        Keep longer = h;
        CHECK_FALSE(longer.Step(fall, KeepHere(), 10 + Keep::kHideMostMs + 1).start);
        CHECK_FALSE(longer.Hide());
        CHECK_FALSE(longer.Idle());
        bool s2 = false;
        for (int i = 0; i < Keep::kArriveSettle; ++i) {
            CHECK_FALSE(s2);
            s2 = h.Step(KeepOk(), KeepHere(), 40 + i).start;
            CHECK(h.Hide());
        }
        CHECK(s2);
        Keep wet;
        wet.Ended(Leave::scene, false, 1, false, 0);
        StartWorld swim = KeepOk();
        swim.link = LinkAt::swim;
        CHECK_FALSE(wet.Step(swim, KeepHere(), 10).start);
        CHECK_FALSE(wet.Hide());
        CHECK_FALSE(wet.Idle());
    }
    SUBCASE("the player's own input drops it") {
        Keep h;
        h.Ended(Leave::scene, false, 1, false, 0);
        KeepSeen in = KeepHere();
        in.player_input = true;
        o = h.Step(KeepOk(), in, 10);
        CHECK(o.dropped);
        CHECK(h.Idle());
        CHECK_FALSE(h.Hide());
    }
    SUBCASE("no reading for 60 s drops it") {
        Keep h;
        h.Ended(Leave::scene, false, 1, false, 0);
        CHECK_FALSE(h.Step(KeepOk(), KeepLoad(), Keep::kLoadMostMs - 1).dropped);
        CHECK(h.Step(KeepOk(), KeepLoad(), Keep::kLoadMostMs).dropped);
    }
    SUBCASE("a child kind arriving as adult is dropped") {
        Keep h;
        h.Ended(Leave::scene, false, 1, false, 0);
        StartWorld adult = KeepOk();
        adult.child = false;
        o = h.Step(adult, KeepHere(), 10);
        CHECK(o.dropped);
        CHECK(o.no_start == NoStart::adult);
    }
}

TEST_CASE("enemy forms keep: one try") {
    Keep k;
    k.Ended(Leave::scene, false, 2, false, 0);
    std::uint64_t t = 0;
    bool started = false;
    for (int i = 0; i < Keep::kArriveSettle; ++i) {
        started = k.Step(KeepOk(), KeepHere(), t += 33).start;
    }
    REQUIRE(started);
    // The re-taken form is not made: dropped, never asked again.
    auto o = k.Ended(Leave::not_made, false, 2, true, t += 4000);
    CHECK(o.dropped);
    CHECK(k.Idle());
    for (int i = 0; i < 40; ++i) {
        CHECK_FALSE(k.Step(KeepOk(), KeepHere(), t += 33).start);
    }
    SUBCASE("a refused start drops it") {
        Keep h;
        h.Ended(Leave::scene, false, 2, false, 0);
        for (int i = 0; i < Keep::kArriveSettle; ++i) h.Step(KeepOk(), KeepHere(), 10 + i);
        o = h.Step(KeepOk(), KeepHere(), 100);  // the Session did not go on
        CHECK(o.dropped);
        CHECK(h.Idle());
    }
    SUBCASE("a possession's end is never owed") {
        Keep h;
        CHECK_FALSE(h.Ended(Leave::scene, true, 2, false, 0).owed);
        CHECK(h.Idle());
    }
    SUBCASE("form gone / void: owed only when a load follows within kGoneLoadMs") {
        for (Leave l : {Leave::form_gone, Leave::void_out}) {
            CAPTURE(LeaveName(l));
            Keep h;
            CHECK_FALSE(h.Ended(l, false, 2, true, 0).owed);
            CHECK_FALSE(h.Hide());  // (a reading is there: Link shown)
            CHECK(h.Step(KeepOk(), KeepLoad(), 500).owed);  // the load
            CHECK(h.Hide());
            Keep n;
            n.Ended(l, false, 2, true, 0);
            CHECK_FALSE(n.Step(KeepOk(), KeepHere(), Keep::kGoneLoadMs - 1).dropped);
            CHECK(n.Step(KeepOk(), KeepHere(), Keep::kGoneLoadMs).dropped);
            CHECK(n.Idle());
            Keep z;
            CHECK(z.Ended(l, false, 2, false, 0).owed);  // no reading at the end itself: it was a load
        }
    }
    SUBCASE("the button, a pick, a death: never owed") {
        for (Leave l : {Leave::button, Leave::link_dead, Leave::form_dead, Leave::switch_off, Leave::do_action}) {
            Keep h;
            CHECK_FALSE(h.Ended(l, false, 2, false, 0).owed);
            CHECK(h.Idle());
        }
    }
}

// design-form-keep-over-load-0143 Phase 2: Link plays the event (never hidden), the same kind kEventSettle frames after.
TEST_CASE("enemy forms keep: after an event, chained events take once") {
    StartWorld ev = KeepOk();
    ev.event = true;
    Keep k;
    auto o = k.Ended(Leave::event, false, 4, true, 0);
    CHECK(o.owed);
    CHECK(k.Mode() == Again::after_event);
    CHECK_FALSE(k.Hide());
    std::uint64_t t = 0;
    int starts = 0;
    // Two chained events with a 15-frame gap (shorter than the settle): no take in the gap.
    for (int i = 0; i < 30; ++i) starts += k.Step(ev, KeepHere(), t += 33).start;
    for (int i = 0; i < Keep::kEventSettle - 5; ++i) starts += k.Step(KeepOk(), KeepHere(), t += 33).start;
    for (int i = 0; i < 30; ++i) starts += k.Step(ev, KeepHere(), t += 33).start;
    CHECK(starts == 0);
    CHECK_FALSE(k.Hide());
    int frames = 0;
    bool started = false;
    while (!started && frames < 100) {
        ++frames;
        started = k.Step(KeepOk(), KeepHere(), t += 33).start;
        CHECK_FALSE(k.Hide());  // (Link is never hidden for an event)
    }
    CHECK(started);
    CHECK(frames == Keep::kEventSettle);
    KeepSeen live = KeepHere();
    live.form_on = live.form_live = true;
    CHECK(k.Step(KeepOk(), live, t += 33).taken);
    CHECK(k.Idle());

    SUBCASE("a load during the event (a zone's walk): taken as a scene change, Link hidden") {
        Keep h;
        h.Ended(Leave::event, false, 4, true, 0);
        CHECK_FALSE(h.Hide());
        h.Step(ev, KeepHere(), 10);
        h.Step(KeepOk(), KeepLoad(), 20);
        CHECK(h.Mode() == Again::on_arrival);
        CHECK(h.Hide());
        int n = 0;
        bool s2 = false;
        while (!s2 && n < 100) {
            ++n;
            s2 = h.Step(KeepOk(), KeepHere(), 30 + n).start;
        }
        CHECK(n == Keep::kArriveSettle);
    }
    SUBCASE("an event and a load in the same frame: a scene change") {
        Keep h;
        CHECK(h.Ended(Leave::event, false, 4, false, 0).owed);
        CHECK(h.Mode() == Again::on_arrival);
        CHECK(h.Hide());
    }
    SUBCASE("downed or the player's own input during the event drops it") {
        Keep h;
        h.Ended(Leave::event, false, 4, true, 0);
        StartWorld down = KeepOk();
        down.downed = true;
        CHECK(h.Step(down, KeepHere(), 10).dropped);
        Keep p;
        p.Ended(Leave::event, false, 4, true, 0);
        KeepSeen in = KeepHere();
        in.player_input = true;
        CHECK(p.Step(ev, in, 10).dropped);
    }
    SUBCASE("a possession's event end is never owed") {
        Keep h;
        CHECK_FALSE(h.Ended(Leave::event, true, 4, true, 0).owed);
        CHECK(h.Idle());
    }
}

// design-form-keep-over-load-0143 Phase 3 (guess: Q1 yes; NP3 the act is over = Link on the ground, LinkState 0, and
// his prompt no longer the one A was pressed at).
TEST_CASE("enemy forms keep: after Link's own act") {
    constexpr std::uint32_t kOpen = 33;
    constexpr std::uint32_t kClimb = 30;
    Keep off;
    CHECK_FALSE(off.Ended(Leave::do_action, false, 5, true, 0, false, kOpen).owed);  // the switch off: never
    CHECK(off.Idle());

    Keep k;
    CHECK(k.Ended(Leave::do_action, false, 5, true, 0, true, kClimb).owed);
    CHECK(k.Mode() == Again::after_act);
    CHECK_FALSE(k.Hide());
    std::uint64_t t = 0;
    KeepSeen climbing = KeepHere();
    climbing.link_state = 3;  // (on the ladder)
    climbing.do_action = action::kNone;
    for (int i = 0; i < 60; ++i) CHECK_FALSE(k.Step(KeepOk(), climbing, t += 33).start);
    KeepSeen still = KeepHere();
    still.link_state = 0;
    still.do_action = kClimb;  // (on the ground, still at the ladder's prompt)
    for (int i = 0; i < 60; ++i) CHECK_FALSE(k.Step(KeepOk(), still, t += 33).start);
    KeepSeen done = KeepHere();
    done.link_state = 0;
    done.do_action = action::kNone;
    int frames = 0;
    bool started = false;
    while (!started && frames < 100) {
        ++frames;
        started = k.Step(KeepOk(), done, t += 33).start;
        CHECK_FALSE(k.Hide());
    }
    CHECK(started);
    CHECK(frames == Keep::kEventSettle);

    SUBCASE("a door into another scene: the load makes it an arrival") {
        Keep h;
        h.Ended(Leave::do_action, false, 5, true, 0, true, kOpen);
        StartWorld ev = KeepOk();
        ev.event = true;
        h.Step(ev, climbing, 10);
        h.Step(KeepOk(), KeepLoad(), 20);
        CHECK(h.Mode() == Again::on_arrival);
        CHECK(h.Hide());
    }
    SUBCASE("an act not over in kActMostMs is dropped, a talk's text keeps it waiting") {
        Keep h;
        h.Ended(Leave::do_action, false, 5, true, 0, true, kOpen);
        StartWorld talk = KeepOk();
        talk.event = true;
        CHECK_FALSE(h.Step(talk, climbing, Keep::kActMostMs + 10).dropped);  // (the text box: the act runs on)
        CHECK_FALSE(h.Step(KeepOk(), climbing, Keep::kActMostMs + 20).dropped);
        CHECK(h.Step(KeepOk(), climbing, 2 * Keep::kActMostMs + 10).dropped);
        CHECK(h.Idle());
    }
    SUBCASE("a possession's act is never owed") {
        Keep h;
        CHECK_FALSE(h.Ended(Leave::do_action, true, 5, true, 0, true, kOpen).owed);
    }
}

// design-form-swap-effect-0143 phase 3: a button / strip leave of a sinking kind sinks first (Session's leaving state).
TEST_CASE("form swap effect: a sinking kind sinks before a button leave, then leaves with the same reason") {
    const auto live = [](Session& s, Session::In& in) {
        in.toggle = true;
        REQUIRE(s.Step(in, 0).want);
        in.toggle = false;
        in.form_live = true;
        in.node = true;
        REQUIRE(s.Step(in, 10).want);
    };
    Session::In in = PlainIn();
    in.sink_max_ms = 1200;
    {
        // Not a sinking kind (or already sunk, or a possession): the leave is at once, as before.
        Session s;
        live(s, in);
        in.toggle = true;
        const auto o = s.Step(in, 100);
        CHECK_FALSE(o.want);
        CHECK(o.left == Leave::button);
        in.toggle = false;
    }
    in.sink_first = true;
    {
        // The sink ends (the Driver says sunk, no move plays): the leave it waited for.
        Session s;
        live(s, in);
        const std::uint64_t epoch = s.Step(in, 20).epoch;
        in.toggle = true;
        auto o = s.Step(in, 100);
        CHECK(o.want);
        CHECK(o.sinking);
        CHECK(o.epoch == epoch);
        CHECK(o.left == Leave::none);
        CHECK(s.On());
        // The pad is not the player's meanwhile: another hold, A at a door do not end it.
        o = s.Step(in, 200);
        CHECK(o.sinking);
        in.toggle = false;
        in.a_pressed = true;
        in.do_action = action::kOpenDoor;
        o = s.Step(in, 300);
        CHECK(o.sinking);
        in.a_pressed = false;
        in.do_action = action::kNone;
        in.sink_done = true;
        o = s.Step(in, 800);
        CHECK_FALSE(o.want);
        CHECK_FALSE(o.sinking);
        CHECK(o.left == Leave::button);
        CHECK_FALSE(s.On());
        in.sink_done = false;
    }
    {
        // No word from the Driver (a refused sink): the leave after sink_max_ms at most.
        Session s;
        live(s, in);
        in.toggle = true;
        CHECK(s.Step(in, 100).sinking);
        in.toggle = false;
        CHECK(s.Step(in, 100 + 1199).sinking);
        const auto o = s.Step(in, 100 + 1200);
        CHECK_FALSE(o.want);
        CHECK(o.left == Leave::button);
    }
    {
        // Any other end cuts the sink at once with its own reason: an event, Link's death, the form's death.
        Session s;
        live(s, in);
        in.toggle = true;
        CHECK(s.Step(in, 100).sinking);
        in.toggle = false;
        in.start.event = true;
        auto o = s.Step(in, 150);
        CHECK_FALSE(o.want);
        CHECK(o.left == Leave::event);
        in.start.event = false;
        Session d;
        live(d, in);
        in.toggle = true;
        CHECK(d.Step(in, 100).sinking);
        in.toggle = false;
        in.start.link_life = 0;
        o = d.Step(in, 150);
        CHECK(o.left == Leave::link_dead);
        in.start.link_life = 12;
        Session f;
        live(f, in);
        in.toggle = true;
        CHECK(f.Step(in, 100).sinking);
        in.toggle = false;
        in.form_died = true;
        in.form_die_done = true;
        o = f.Step(in, 150);
        CHECK(o.left == Leave::form_dead);
        in.form_died = false;
        in.form_die_done = false;
    }
    {
        // A at a door / ladder / talk (do_action) never waits for a sink.
        Session s;
        live(s, in);
        in.a_pressed = true;
        in.do_action = action::kOpenDoor;
        REQUIRE(SendsBackToLink(in.do_action));
        const auto o = s.Step(in, 100);
        CHECK_FALSE(o.want);
        CHECK(o.left == Leave::do_action);
    }
}

TEST_CASE("form swap effect: Torch Slug, Gibdo and Lizalfos rise with their own Appear (phase 3, fact 11)") {
    for (const char* actor : {"CoopForm_TorchSlug", "CoopForm_Gibdo", "CoopForm_MiddleBoss_Lizalfos"}) {
        CAPTURE(actor);
        const Kind& k = Row(actor);
        CHECK(k.appear == verb::kAppear);
        Driver d(k);
        d.Start();
        const auto m = d.Step(LinkPad(0.0f), 1, Slot{verb::kWait, false});
        REQUIRE(m);
        CHECK(m->verb == verb::kAppear);
    }
    std::size_t rising = 0;
    for (const Kind& k : kKinds) {
        rising += k.appear != 0 ? 1 : 0;
    }
    CHECK(rising == 11);  // the 7 before, these 3 (design 4.4) and the Bari (design-forms-missing-kinds-0152 phase 3)
}

TEST_CASE("fix-form-drift-rest-0144 r2: only the game's own motion is busy, a tail, a swap-in push and a slope slide count") {
    using B = DriftBusy;
    {
        // A body just made, then pushed at 4.39 m/s with nothing busy (row 1139's LikeLike / Big Octo shape): a line
        // on its 10th frame, saying it came 0 frames after "made" (no window hides it any more).
        Drift d;
        CHECK_FALSE(d.Step(B::made, 0.0f));
        int said_at = 0;
        for (int f = 1; f <= 11; ++f) {
            if (d.Step(B::none, 4.39f)) said_at = f;
        }
        CHECK(said_at == static_cast<int>(Drift::kFrames));
        CHECK(d.after() == B::made);
        CHECK(d.since() == 0);
        CHECK_FALSE(d.Step(B::stick, 4.39f));  // (ended by the stick)
        CHECK(d.run == 0);
        CHECK_FALSE(d.said);
    }
    {
        // A move's tail (row 1131's Dinolfos): 3 quiet slow frames after the move, then 10 over kSpeed: said, "after
        // move 3f".
        Drift d;
        CHECK_FALSE(d.Step(B::move, 3.0f));
        for (int i = 0; i < 3; ++i) CHECK_FALSE(d.Step(B::none, 0.1f));
        for (std::uint64_t i = 1; i < Drift::kFrames; ++i) CHECK_FALSE(d.Step(B::none, 0.5f));
        CHECK(d.Step(B::none, 0.17f));
        CHECK(d.after() == B::move);
        CHECK(d.since() == 3);
        CHECK_FALSE(d.Step(B::none, 0.17f));  // once a run
        CHECK_FALSE(d.Step(B::none, 0.0f));   // stopped: said again after the next 10
        for (std::uint64_t i = 1; i < Drift::kFrames; ++i) CHECK_FALSE(d.Step(B::none, 0.4f));
        CHECK(d.Step(B::none, 0.4f));
        CHECK(d.since() == 15);  // (quiet since the move: 3 slow + 11 of the first run + 1 still)
    }
    {
        // The air and a world verb (a hit's reaction, Fall, Land) never count, however long; Reset is a new form.
        Drift d;
        for (int i = 0; i < 40; ++i) CHECK_FALSE(d.Step(B::air, 2.0f));
        for (int i = 0; i < 40; ++i) CHECK_FALSE(d.Step(B::world, 4.0f));
        CHECK(d.run == 0);
        d.Reset();
        CHECK(d.after() == B::made);
        CHECK(std::string(DriftBusyName(B::world)) == "world verb");
    }
}

TEST_CASE("fix-form-drift-rest-0144 r2: Drift::Air is the air by the frame's own step, never a walkable slope") {
    constexpr float kDt = 1.0f / 60.0f;
    // Round 1's proxy (|dy| > 5 mm a sample) hid a fast slope slide; a 4.4 m/s slide down 10 degrees is not air.
    const float step = 4.4f * kDt;
    CHECK_FALSE(Drift::Air(-step * std::tan(10.0f * 3.14159265f / 180.0f), step, kDt));
    // Down 45 degrees (a steep ramp still walked) at any speed: not air. A 250 ms sample of a slow slide: not air.
    CHECK_FALSE(Drift::Air(-0.05f, 0.05f, kDt));
    CHECK_FALSE(Drift::Air(-0.02f, 0.10f, 0.25f));
    // A still body's noise: not air.
    CHECK_FALSE(Drift::Air(0.004f, 0.0f, kDt));
    // A hop's fall / landing (row 1138, 0.16 m in 11 frames at 0.18 m/s): air. Straight up or down: air.
    CHECK(Drift::Air(-0.16f / 11.0f, 0.18f * kDt, kDt));
    CHECK(Drift::Air(0.05f, 0.0f, kDt));
    // Not known: air (not still).
    CHECK(Drift::Air(std::nanf(""), 0.0f, kDt));
    CHECK(Drift::Air(0.0f, 0.0f, 0.0f));
}

TEST_CASE("fix-form-drift-rest-0144 r2: the stop goes out on the frame a move ends while the slot still holds it") {
    namespace fd = CoopFormDrive;
    const Kind& k = Row("CoopForm_Stalfos");
    Driver d(k);
    Pad a = LinkPad(0.0f);
    a.body_facing_yaw = 0.0f;
    a.attack = true;
    auto m = d.Step(a, 1, Slot{verb::kWait, false});
    REQUIRE(m);
    REQUIRE(m->verb == k.attack.verb);
    d.Answer(true, 1);
    a.attack = false;
    // While it plays: busy, no call. The frame it ends (by its count here) the slot still holds the move's verb:
    // Wait is asked and the stop goes out with it (round 1: no call on that frame, the lunge left on the mover).
    std::uint64_t f = 2;
    for (; f < 2000 && d.Playing(); ++f) {
        const auto w = d.Step(a, f, Slot{k.attack.verb, false});
        if (d.Playing()) {
            CHECK(d.Drive().want == fd::Want::none);
        } else {
            REQUIRE(w);
            CHECK(w->verb == verb::kWait);
            CHECK(d.Drive().want == fd::Want::stop);
        }
        if (w) d.Answer(true, f);
    }
    CHECK_FALSE(d.Playing());
    // The Wait ask still not in the slot the next frame: the stop again.
    d.Step(a, f++, Slot{k.attack.verb, false});
    CHECK(d.Drive().want == fd::Want::stop);
    // In the slot: the stop as before. A world verb: nothing.
    d.Step(a, f++, Slot{verb::kWait, false});
    CHECK(d.Drive().want == fd::Want::stop);
    d.Step(a, f++, Slot{verb::kWait, true});
    CHECK(d.Drive().want == fd::Want::none);
    // Once the slot left the move's verb, that verb back in the slot is not ours to stop.
    d.Step(a, f++, Slot{k.attack.verb, false});
    CHECK(d.Drive().want == fd::Want::none);
}

TEST_CASE("fix-form-drift-rest-0144: the DRIFT line's cause guess from the logged readings") {
    CHECK(CompassGap(350.0f, 10.0f) == doctest::Approx(20.0f));
    CHECK(CompassGap(10.0f, 190.0f) == doctest::Approx(180.0f));
    // Tektite landing: the height changed.
    CHECK(GuessDrift(280.0f, 67.0f, 0.351f, 67.0f, 0.16f) == DriftCause::slope);
    // Along its own facing: a walk's or a move's speed left on the body.
    CHECK(GuessDrift(40.0f, 33.0f, 0.347f, 32.0f, 0.0f) == DriftCause::own_speed);
    // Away from our hidden Link (he stands kLeadM ahead along the facing) while he is near.
    CHECK(GuessDrift(215.0f, 33.0f, 0.347f, 32.0f, 0.0f) == DriftCause::link_push);
    // The same heading with Link out at the Z-target place (1.343 m, row 1138): not his push.
    CHECK(GuessDrift(215.0f, 33.0f, 1.343f, 32.0f, 0.0f) == DriftCause::outside);
    // Dinolfos (row 1131): 70 degrees off its facing, Link ahead: something outside.
    CHECK(GuessDrift(147.0f, 77.0f, 0.335f, 69.0f, 0.0f) == DriftCause::outside);
    CHECK(GuessDrift(std::nullopt, std::nullopt, std::nullopt, std::nullopt, 0.0f) == DriftCause::outside);
    CHECK(std::string(DriftCauseName(DriftCause::link_push)) == "Link's push");
}

TEST_CASE("form world parity P4: HitSpacing, on at a loss for Link's window, off after it, at a death, with no form") {
    HitSpacing h;
    CHECK(h.Frames() == HitSpacing::kGuessFrames);  // (the build's guess until the session measured Link's)
    CHECK_FALSE(h.FromLink());
    CHECK_FALSE(h.Step(false, false, true));  // no loss: off
    CHECK(h.Step(true, false, true));         // the loss frame
    for (int i = 1; i < h.Frames(); ++i) CHECK(h.Step(false, false, true));
    CHECK_FALSE(h.Step(false, false, true));  // after Frames() frames: off
    // A loss inside the window starts it again.
    h.Step(true, false, true);
    for (int i = 0; i < 5; ++i) h.Step(false, false, true);
    CHECK(h.Step(true, false, true));
    for (int i = 1; i < h.Frames(); ++i) CHECK(h.Step(false, false, true));
    CHECK_FALSE(h.Step(false, false, true));
    // Never on at a death; a death or the form's end clears it.
    CHECK_FALSE(h.Step(true, true, true));
    CHECK(h.Step(true, false, true));
    CHECK_FALSE(h.Step(false, true, true));
    CHECK_FALSE(h.Step(false, false, true));
    CHECK(h.Step(true, false, true));
    CHECK_FALSE(h.Step(false, false, false));
    CHECK_FALSE(h.Step(false, false, true));
}

TEST_CASE("form world parity P4: HitSpacing takes Link's measured window, clamped, kept over a new form") {
    HitSpacing h;
    CHECK_FALSE(h.Measured(0));
    CHECK(h.Measured(12));
    CHECK_FALSE(h.Measured(12));  // (no change)
    CHECK(h.FromLink());
    CHECK(h.Frames() == 12);
    CHECK(h.Measured(1000));
    CHECK(h.Frames() == HitSpacing::kMaxFrames);
    h.Measured(3);
    CHECK(h.Step(true, false, true));
    h.Reset();  // a new form: the window ends, the measured length stays
    CHECK_FALSE(h.Step(false, false, true));
    CHECK(h.Frames() == 3);
    CHECK(h.Step(true, false, true));
    CHECK(h.Step(false, false, true));
    CHECK(h.Step(false, false, true));
    CHECK_FALSE(h.Step(false, false, true));
}

TEST_CASE("form player lock-on 0144: AimFor with ZL held puts the player in reach before the stick") {
    Pad p = LinkPad(0.0f, 0.5f);
    p.body_facing_yaw = 1.0f;
    p.stick = 1.0f;
    p.stick_yaw = -2.0f;
    p.foe_at = std::array<float, 3>{0, 0, 3};  // due +z of the body at the origin
    auto [yaw, by] = Driver::AimFor(p);
    CHECK(by == Driver::AimBy::stick);  // no ZL: today's order (the stick before the player)
    p.zl = true;
    std::tie(yaw, by) = Driver::AimFor(p);
    REQUIRE(yaw);
    CHECK(*yaw == doctest::Approx(0.0f));
    CHECK(by == Driver::AimBy::foe);
    p.lock_at = std::array<float, 3>{3, 0, 0};  // a live lock still comes first
    std::tie(yaw, by) = Driver::AimFor(p);
    CHECK(by == Driver::AimBy::lock);
    p.lock_at.reset();
    p.foe_at.reset();  // ZL with no player in reach: the stick
    std::tie(yaw, by) = Driver::AimFor(p);
    CHECK(by == Driver::AimBy::stick);
    p.stick = 0.0f;  // no stick either: the facing
    std::tie(yaw, by) = Driver::AimFor(p);
    CHECK(by == Driver::AimBy::facing);
}

TEST_CASE("form player lock-on 0144: LockOrHold, the hold's place with ZL and no live lock") {
    const std::array<float, 3> live{1, 0, 0}, held{2, 0, 0}, foe{3, 0, 0};
    auto a = LockOrHold(live, true, held, 0x20, foe, 0x30);  // a live lock wins
    CHECK(a.at == std::optional(live));
    CHECK_FALSE(a.by_hold);
    a = LockOrHold(std::nullopt, true, held, 0x20, foe, 0x30);  // the hold player's place
    CHECK(a.at == std::optional(held));
    CHECK(a.actor == 0x20);
    CHECK(a.by_hold);
    a = LockOrHold(std::nullopt, true, std::nullopt, 0, foe, 0x30);  // else the ZL foe (searched with no live lock)
    CHECK(a.at == std::optional(foe));
    CHECK(a.actor == 0x30);
    CHECK(a.by_hold);
    a = LockOrHold(std::nullopt, true, std::nullopt, 0, std::nullopt, 0);  // nothing: none
    CHECK_FALSE(a.at);
    CHECK_FALSE(a.by_hold);
    a = LockOrHold(std::nullopt, false, held, 0x20, foe, 0x30);  // no ZL: today (no lock place)
    CHECK_FALSE(a.at);
    CHECK_FALSE(a.by_hold);
}

// design-form-move-p1b-0144 (P1b "turn first", N10): no Turn (22) ask of ours; the owner8 heading is the turn from rest.
namespace {
// Stick 1.0 straight behind a still body, 12 frames, the facing fed from the head; the asks and heads, per frame.
struct P1bFrame {
    std::optional<Move> ask;
    CoopFormDrive::Out drive;
    float facing = 0.0f;
};
std::vector<P1bFrame> P1bRun(const Kind& k) {
    constexpr float kBehind = 3.14159265f;
    Driver d(k);
    std::vector<P1bFrame> out;
    float facing = 0.0f;
    std::int32_t now = verb::kWait;
    for (std::uint64_t f = 1; f <= 12; ++f) {
        Pad p = LinkPad(1.0f, kBehind);
        p.body_facing_yaw = facing;
        P1bFrame fr;
        fr.facing = facing;
        fr.ask = d.Step(p, f, Slot{now, false});
        fr.drive = d.Drive();
        if (fr.ask) {
            d.Answer(true, f);
            now = fr.ask->verb;
        }
        if (fr.drive.want == CoopFormDrive::Want::head) {
            facing = std::atan2(fr.drive.dir[0], fr.drive.dir[2]);
        }
        out.push_back(fr);
    }
    return out;
}
}  // namespace

TEST_CASE("form move P1b: every walking kind from rest with the stick behind: never Turn (22), a place within turn_deg of the facing") {
    int walkers = 0;
    for (const Kind& k : kKinds) {
        if (k.hop || k.head_off || k.walk == verb::kTurn) {
            continue;   // (a turret's stick asks its own Turn 22: it never walks, design-form-kinds-families-0143 Q3)
        }
        CAPTURE(k.actor);
        ++walkers;
        const float cap = k.turn_deg > 0.0f ? k.turn_deg : CoopFormDrive::kTurnDegPerFrame;
        int asks = 0;
        for (const P1bFrame& fr : P1bRun(k)) {
            REQUIRE(fr.drive.want == CoopFormDrive::Want::head);
            CHECK(CoopFormDrive::AngleDeg(std::atan2(fr.drive.dir[0], fr.drive.dir[2]), fr.facing) <= cap + 1e-3f);
            if (!fr.ask) {
                continue;
            }
            ++asks;
            CHECK(fr.ask->verb != verb::kTurn);
            CHECK((fr.ask->verb == k.walk || fr.ask->verb == k.run));
            REQUIRE(fr.ask->place);
            const auto& pl = *fr.ask->place;  // (the body is at the origin)
            CHECK(std::hypot(pl[0], pl[2]) == doctest::Approx(Driver::kLeadM).epsilon(1e-3));
            CHECK(CoopFormDrive::AngleDeg(std::atan2(pl[0], pl[2]), fr.facing) <= cap + 0.05f);
        }
        CHECK(asks > 0);
    }
    CHECK(walkers > 0);
}

TEST_CASE("form move P1b: hop kinds and head_off kinds are never headed, and never asked Turn (22)") {
    int rows = 0;
    for (const Kind& k : kKinds) {
        if (!k.hop && !k.head_off) {
            continue;
        }
        CAPTURE(k.actor);
        ++rows;
        for (const P1bFrame& fr : P1bRun(k)) {
            CHECK(fr.drive.want != CoopFormDrive::Want::head);
            if (fr.ask) {
                CHECK(fr.ask->verb != verb::kTurn);
            }
        }
    }
    CHECK(rows >= 3);  // (two Tektites and the Big Octo)
}
