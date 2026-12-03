// Tests for the enemy forms strip's pure part (lichii/hook/coop_enemy_forms_ui.cpp, row 342 phase 2).
#include <doctest/doctest.h>

#include <array>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "coop_enemy_forms_ui.h"

using namespace CoopEnemyFormsUi;

namespace {

const std::vector<Entry> kKinds{{"Enemy_Stalchild", "CoopForm_Stalchild"},
                                {"Enemy_Moblin", "CoopForm_Moblin"},
                                {"Enemy_Stalfos", "CoopForm_Stalfos"}};

// forms-gate-342's unlock, as a stub: the kinds killed on this save.
UnlockedFn Killed(std::set<std::string> kinds) {
    return [kinds = std::move(kinds)](std::string_view enemy) { return kinds.count(std::string(enemy)) != 0; };
}

StripPad Down() {
    StripPad p;
    p.down = true;
    return p;
}

}  // namespace

TEST_CASE("the strip lists Link first, then each kind both in the pack and unlocked, in the table's order") {
    const std::set<std::string> pack{"CoopForm_Stalchild", "CoopForm_Moblin", "CoopForm_Stalfos"};
    const auto all = StripEntries(kKinds, pack, Killed({"Enemy_Stalfos", "Enemy_Stalchild", "Enemy_Moblin"}));
    REQUIRE(all.size() == 4);
    CHECK(all[0].IsLink());
    CHECK(all[1].enemy == "Enemy_Stalchild");
    CHECK(all[2].enemy == "Enemy_Moblin");
    CHECK(all[3].enemy == "Enemy_Stalfos");

    SUBCASE("a kind the player has not killed is not listed") {
        const auto some = StripEntries(kKinds, pack, Killed({"Enemy_Stalfos"}));
        REQUIRE(some.size() == 2);
        CHECK(some[1].actor == "CoopForm_Stalfos");
    }
    SUBCASE("a kind the pack has no actor for (an old pack, a kind that failed its pack checks) is not listed") {
        const auto some = StripEntries(kKinds, {"CoopForm_Moblin"}, Killed({"Enemy_Stalchild", "Enemy_Moblin"}));
        REQUIRE(some.size() == 2);
        CHECK(some[1].enemy == "Enemy_Moblin");
    }
    SUBCASE("no unlock function, nothing unlocked or an empty pack: Link alone") {
        CHECK(StripEntries(kKinds, pack, nullptr).size() == 1);
        CHECK(StripEntries(kKinds, pack, Killed({})).size() == 1);
        CHECK(StripEntries(kKinds, {}, Killed({"Enemy_Stalchild"})).size() == 1);
        CHECK(StripEntries({}, pack, Killed({"Enemy_Stalchild"})).size() == 1);
    }
    SUBCASE("a Link row or a kind twice in the table is listed once, Link stays first") {
        std::vector<Entry> kinds{{}, {"Enemy_Stalchild", "CoopForm_Stalchild"},
                                 {"Enemy_Stalchild", "CoopForm_Stalchild"}};
        const auto e = StripEntries(kinds, pack, Killed({"Enemy_Stalchild"}));
        REQUIRE(e.size() == 2);
        CHECK(e[0].IsLink());
    }
    SUBCASE("each kind's name is the game's own message label, Link has none") {
        CHECK(NameLabel(all[1]) == "Enemy_Stalchild_Name");
        CHECK(NameLabel(all[3]) == "Enemy_Stalfos_Name");
        CHECK(NameLabel(all[0]).empty());
    }
    SUBCASE("IndexOf: the player's slot, Link for none or a kind not listed") {
        CHECK(IndexOf(all, "") == 0);
        CHECK(IndexOf(all, "Enemy_Moblin") == 2);
        CHECK(IndexOf(all, "Enemy_Wolfos") == 0);
    }
}

TEST_CASE("plain Link: a tap of D-pad Down is the game's on the let go, a hold opens the strip on Link") {
    Strip s;
    // A tap: held back while it may become the strip's, then the game's from the let go for kTapMs; no pick.
    auto o = s.Step(Down(), 0, true, 3, false, 0);
    CHECK_FALSE(o.down_to_game);
    CHECK_FALSE(o.open);
    o = s.Step({}, 100, true, 3, false, 0);
    CHECK(o.down_to_game);
    CHECK_FALSE(o.pick);
    CHECK_FALSE(o.closed);
    CHECK(s.Step({}, 100 + Strip::kTapMs - 1, true, 3, false, 0).down_to_game);
    CHECK_FALSE(s.Step({}, 100 + Strip::kTapMs, true, 3, false, 0).down_to_game);
    CHECK_FALSE(s.Step({}, 400, true, 3, false, 0).down_to_game);

    // A hold: never the game's (forms-strip-fix: rc17's Navi talk under the strip), the strip's from kOpenMs.
    o = s.Step(Down(), 1000, true, 3, false, 0);
    CHECK_FALSE(o.down_to_game);
    o = s.Step(Down(), 1000 + Strip::kOpenMs - 1, true, 3, false, 0);
    CHECK_FALSE(o.down_to_game);
    CHECK_FALSE(o.open);
    o = s.Step(Down(), 1000 + Strip::kOpenMs, true, 3, false, 0);
    CHECK(o.opened);
    CHECK(o.open);
    CHECK(o.eat);
    CHECK(o.cursor == 0);
    CHECK_FALSE(o.down_to_game);
    // forms-p0-452: let go, it stays open and stays ours; A on Link closes it, no pick (Link is what the player is).
    o = s.Step({}, 1700, true, 3, false, 0);
    CHECK_FALSE(o.closed);
    CHECK_FALSE(o.pick);
    CHECK(o.open);
    CHECK(o.eat);
    CHECK_FALSE(o.down_to_game);
    StripPad a;
    a.select = true;
    o = s.Step(a, 1716, true, 3, false, 0);
    CHECK(o.closed);
    CHECK(std::string(o.closed_by) == "A");
    CHECK_FALSE(o.pick);
    CHECK_FALSE(o.open);
    o = s.Step({}, 1732, true, 3, false, 0);
    CHECK_FALSE(o.eat);
    CHECK(o.eat_mask == 0);
}

TEST_CASE("forms-strip-fix: no D-pad press reaches the game under the strip, before it opens or after it closes") {
    using namespace CoopEnemyFormsUi::pad;
    Strip s;
    // rc17: D-pad Down + Right pressed together opened Navi's talk. From the hold's first read the whole D-pad is
    // kept from the game, Down too, while the hold may become the strip's.
    auto p = Down();
    p.right = true;
    auto o = s.Step(p, 0, true, 4, false, 0);
    CHECK_FALSE(o.down_to_game);
    CHECK((o.eat_mask & kDpad) == kDpad);
    CHECK((o.eat_mask & b) == 0);           // (B is the game's until the strip opens: Link may swing meanwhile)
    p.right = false;
    p.up = true;
    p.left = true;
    o = s.Step(p, 200, true, 4, false, 0);
    CHECK((o.eat_mask & kDpad) == kDpad);
    // Open: B, the D-pad and the stick are the strip's.
    o = s.Step(Down(), Strip::kOpenMs, true, 4, false, 0);
    REQUIRE(o.open);
    CHECK((o.eat_mask & kEatenWhileOpen) == kEatenWhileOpen);
    // D-pad Right steps to the Stalchild; D-pad Down let go and A pressed with Right still held: the pick, and Right
    // stays kept from the game until it is let go (no new press for the game: Navi's talk).
    p = Down();
    p.right = true;
    o = s.Step(p, Strip::kOpenMs + 16, true, 4, false, 0);
    CHECK(o.cursor == 1);
    p.down = false;
    p.select = true;
    o = s.Step(p, Strip::kOpenMs + 32, true, 4, false, 0);
    REQUIRE(o.pick);
    CHECK(*o.pick == 1);
    CHECK_FALSE(o.down_to_game);            // (a strip's hold is never a tap for the game)
    CHECK((o.eat_mask & right) != 0);
    for (std::uint64_t t = Strip::kOpenMs + 48; t < Strip::kOpenMs + 2000; t += 16) {
        o = s.Step(p, t, true, 4, false, 0);
        CHECK((o.eat_mask & right) != 0);
        CHECK_FALSE(o.down_to_game);
    }
    o = s.Step({}, Strip::kOpenMs + 2016, true, 4, false, 0);
    CHECK(o.eat_mask == 0);
    // A new press of Right is the game's again.
    StripPad r;
    r.right = true;
    CHECK(s.Step(r, Strip::kOpenMs + 2032, true, 4, false, 0).eat_mask == 0);
}

TEST_CASE("give-revive-0130: a held-back tap reaches the game as the whole press, after reads without it") {
    // rc17s: a tap was given to the game for a fixed kTapMs from the let go, so a press held longer (the game's D-pad
    // Down item, read while held) reached it cut short. Now the game gets the press as long as it was held.
    Strip s;
    // Held 300 ms (under kOpenMs): nothing for the game while held, then 300 ms of D-pad Down from the let go.
    for (std::uint64_t t = 0; t < 300; t += 16) {
        const auto o = s.Step(Down(), 1000 + t, true, 3, false, 0);
        CHECK_FALSE(o.down_to_game);   // (the reads before the replay are without it: a new press edge for the game)
        CHECK_FALSE(o.open);
    }
    CHECK(s.Step({}, 1300, true, 3, false, 0).down_to_game);
    CHECK(s.Step({}, 1300 + 299, true, 3, false, 0).down_to_game);
    CHECK_FALSE(s.Step({}, 1300 + 300, true, 3, false, 0).down_to_game);
    // A very short tap (one read): still at least kTapMs.
    s.Step(Down(), 3000, true, 3, false, 0);
    CHECK(s.Step({}, 3016, true, 3, false, 0).down_to_game);
    CHECK(s.Step({}, 3016 + Strip::kTapMs - 1, true, 3, false, 0).down_to_game);
    CHECK_FALSE(s.Step({}, 3016 + Strip::kTapMs, true, 3, false, 0).down_to_game);
    // A new press during a replay ends it (held back again: it may be the strip's), and is a tap of its own after.
    s.Step(Down(), 5000, true, 3, false, 0);
    CHECK(s.Step({}, 5400, true, 3, false, 0).down_to_game);
    CHECK_FALSE(s.Step(Down(), 5450, true, 3, false, 0).down_to_game);
    CHECK(s.Step({}, 5500, true, 3, false, 0).down_to_game);
    CHECK_FALSE(s.Step({}, 5500 + Strip::kTapMs, true, 3, false, 0).down_to_game);
    // A hold of kOpenMs is the strip's, never a replay.
    s.Step(Down(), 7000, true, 3, false, 0);
    CHECK(s.Step(Down(), 7000 + Strip::kOpenMs, true, 3, false, 0).open);
    CHECK_FALSE(s.Step({}, 7000 + Strip::kOpenMs + 16, true, 3, false, 0).down_to_game);
}

TEST_CASE("forms-strip-fix: a B held through a closed strip stays kept until let go, a D-pad held over a tap too") {
    using namespace CoopEnemyFormsUi::pad;
    Strip s;
    s.Step(Down(), 0, true, 3, false, 0);
    REQUIRE(s.Step(Down(), Strip::kOpenMs, true, 3, false, 0).open);
    auto p = Down();
    p.cancel = true;
    auto o = s.Step(p, Strip::kOpenMs + 16, true, 3, false, 0);
    REQUIRE(o.closed);
    p.down = false;   // (Down let go, B still held: no sword swing for the game)
    o = s.Step(p, Strip::kOpenMs + 32, true, 3, false, 0);
    CHECK((o.eat_mask & b) != 0);
    CHECK_FALSE(o.pick);
    CHECK(s.Step({}, Strip::kOpenMs + 48, true, 3, false, 0).eat_mask == 0);

    // A tap of Down with Left (the ocarina) held: Left was kept while the tap could be the strip's, so it stays
    // kept until let go; the tap itself is the game's.
    p = Down();
    p.left = true;
    s.Step(p, 5000, true, 3, false, 0);
    p.down = false;
    o = s.Step(p, 5100, true, 3, false, 0);
    CHECK(o.down_to_game);
    CHECK((o.eat_mask & left) != 0);
    CHECK(s.Step({}, 5300, true, 3, false, 0).eat_mask == 0);
}

TEST_CASE("open: D-pad Right / Left and the stick move the cursor, stopping at the ends, A takes it") {
    Strip s;
    s.Step(Down(), 0, true, 3, false, 0);
    REQUIRE(s.Step(Down(), Strip::kOpenMs, true, 3, false, 0).open);
    std::uint64_t t = Strip::kOpenMs;

    auto p = Down();
    p.right = true;
    auto o = s.Step(p, t += 16, true, 3, false, 0);
    CHECK(o.moved);
    CHECK(o.cursor == 1);
    // Held: no step again before kRepeatFirstMs, then one every kRepeatMs; it stops at the last slot.
    o = s.Step(p, t + Strip::kRepeatFirstMs - 1, true, 3, false, 0);
    CHECK_FALSE(o.moved);
    o = s.Step(p, t + Strip::kRepeatFirstMs, true, 3, false, 0);
    CHECK(o.moved);
    CHECK(o.cursor == 2);
    o = s.Step(p, t + Strip::kRepeatFirstMs + Strip::kRepeatMs, true, 3, false, 0);
    CHECK_FALSE(o.moved);
    CHECK(o.cursor == 2);
    t += Strip::kRepeatFirstMs + Strip::kRepeatMs;

    // The stick: one step per push past kStickOn, again only after it came back under kStickOff.
    p = Down();
    p.stick_x = -0.8f;
    o = s.Step(p, t += 16, true, 3, false, 0);
    CHECK(o.cursor == 1);
    o = s.Step(p, t += 16, true, 3, false, 0);
    CHECK(o.cursor == 1);
    p.stick_x = -0.4f;  // between the two: still out
    s.Step(p, t += 16, true, 3, false, 0);
    p.stick_x = -0.8f;
    o = s.Step(p, t += 16, true, 3, false, 0);
    CHECK(o.cursor == 1);
    p.stick_x = 0;
    s.Step(p, t += 16, true, 3, false, 0);
    p.stick_x = -0.8f;
    o = s.Step(p, t += 16, true, 3, false, 0);
    CHECK(o.cursor == 0);
    o = s.Step(p, t += 16, true, 3, false, 0);
    CHECK(o.cursor == 0);  // (the first slot: it stops)
    p.stick_x = 0;
    s.Step(p, t += 16, true, 3, false, 0);
    p.left = false;
    p.right = true;
    o = s.Step(p, t += 16, true, 3, false, 0);
    CHECK(o.cursor == 1);

    // forms-p0-452: letting go of Down keeps it open on the slot; A takes it.
    o = s.Step({}, t += 16, true, 3, false, 0);
    CHECK_FALSE(o.closed);
    CHECK_FALSE(o.pick);
    CHECK(o.open);
    StripPad a;
    a.select = true;
    o = s.Step(a, t += 16, true, 3, false, 0);
    CHECK(o.closed);
    REQUIRE(o.pick);
    CHECK(*o.pick == 1);
}

TEST_CASE("open: what is held when it opens does not step, B closes it with no pick and keeps the hold") {
    Strip s;
    auto p = Down();
    p.right = true;
    p.stick_x = 1.0f;
    s.Step(p, 0, true, 3, false, 0);
    auto o = s.Step(p, Strip::kOpenMs, true, 3, false, 0);
    REQUIRE(o.opened);
    CHECK(o.cursor == 0);
    o = s.Step(p, Strip::kOpenMs + 16, true, 3, false, 0);
    CHECK(o.cursor == 0);

    p = Down();
    p.cancel = true;
    o = s.Step(p, Strip::kOpenMs + 32, true, 3, false, 0);
    CHECK(o.closed);
    CHECK_FALSE(o.open);
    CHECK(o.eat);  // (the rest of this hold, B too, is not the game's)
    CHECK_FALSE(o.down_to_game);
    o = s.Step(Down(), Strip::kOpenMs + 2000, true, 3, false, 0);
    CHECK_FALSE(o.open);  // (not again in the same hold)
    CHECK_FALSE(o.down_to_game);
    o = s.Step({}, Strip::kOpenMs + 2016, true, 3, false, 0);
    CHECK_FALSE(o.pick);
    CHECK_FALSE(o.closed);
    // The next press counts again: held back (it may be the strip's), the game's as a tap on the let go.
    CHECK_FALSE(s.Step(Down(), Strip::kOpenMs + 3000, true, 3, false, 0).down_to_game);
    CHECK(s.Step({}, Strip::kOpenMs + 3100, true, 3, false, 0).down_to_game);
}

TEST_CASE("in a form: a tap is back to Link, a hold opens on the form, the D-pad Down is never the game's") {
    Strip s;
    auto o = s.Step(Down(), 0, true, 3, true, 2);
    CHECK_FALSE(o.down_to_game);
    o = s.Step({}, 200, true, 3, true, 2);
    REQUIRE(o.pick);
    CHECK(*o.pick == 0);

    s.Step(Down(), 1000, true, 3, true, 2);
    o = s.Step(Down(), 1000 + Strip::kOpenMs, true, 3, true, 2);
    REQUIRE(o.open);
    CHECK(o.cursor == 2);
    // Let go: still open (no tap back to Link); A on the form it is: no pick.
    o = s.Step({}, 1600, true, 3, true, 2);
    CHECK(o.open);
    CHECK_FALSE(o.pick);
    StripPad a;
    a.select = true;
    o = s.Step(a, 1616, true, 3, true, 2);
    CHECK(o.closed);
    CHECK_FALSE(o.pick);
}

TEST_CASE("nothing to take: plain Link's hold stays the game's, a form with nothing else turns back on the hold") {
    Strip s;
    s.Step(Down(), 0, true, 1, false, 0);
    auto o = s.Step(Down(), Strip::kOpenMs + 100, true, 1, false, 0);
    CHECK_FALSE(o.open);
    CHECK(o.down_to_game);
    CHECK_FALSE(s.Step({}, 900, true, 1, false, 0).pick);

    // (a form on while the strip has only Link: its unlock went away)
    s.Step(Down(), 2000, true, 1, true, 1);
    o = s.Step(Down(), 2000 + Strip::kOpenMs, true, 1, true, 1);
    REQUIRE(o.pick);
    CHECK(*o.pick == 0);
    CHECK(o.eat);
    CHECK_FALSE(s.Step({}, 2700, true, 1, false, 0).pick);  // (no second pick on the let go)
}

TEST_CASE("not armed: D-pad Down as it comes, an open strip closes with no pick, a hold begun unarmed never counts") {
    Strip s;
    s.Step(Down(), 0, true, 3, false, 0);
    REQUIRE(s.Step(Down(), Strip::kOpenMs, true, 3, false, 0).open);
    auto o = s.Step(Down(), Strip::kOpenMs + 16, false, 3, false, 0);  // (a menu or an event came)
    CHECK(o.closed);
    CHECK_FALSE(o.open);
    CHECK_FALSE(o.pick);
    CHECK(o.down_to_game);
    // Armed again with the same hold: it does not open.
    o = s.Step(Down(), Strip::kOpenMs + 2000, true, 3, false, 0);
    CHECK_FALSE(o.open);
    CHECK(o.down_to_game);
    o = s.Step({}, Strip::kOpenMs + 2016, true, 3, false, 0);
    CHECK_FALSE(o.pick);
    // Unarmed: never a pick, never open, the button is the game's.
    for (std::uint64_t t = 5000; t < 6000; t += 16) {
        o = s.Step(Down(), t, false, 3, false, 0);
        CHECK(o.down_to_game);
        CHECK_FALSE(o.open);
    }
    CHECK_FALSE(s.Step({}, 6000, false, 3, false, 0).pick);
}

TEST_CASE("the strip shrinking while open keeps the cursor on a slot, a bad current slot is Link") {
    Strip s;
    s.Step(Down(), 0, true, 4, true, 3);
    auto o = s.Step(Down(), Strip::kOpenMs, true, 4, true, 3);
    REQUIRE(o.cursor == 3);
    o = s.Step(Down(), Strip::kOpenMs + 16, true, 2, true, 1);
    CHECK(o.cursor == 1);
    o = s.Step({}, Strip::kOpenMs + 32, true, 2, true, 1);
    CHECK_FALSE(o.pick);
    CHECK(o.open);
    CHECK(o.cursor == 1);

    Strip t;
    t.Step(Down(), 0, true, 2, true, 9);
    o = t.Step(Down(), Strip::kOpenMs, true, 2, true, 9);
    CHECK(o.cursor == 0);
    CHECK(t.Step(Down(), 0, true, 0, false, 0).open);  // (a count of 0 is Link alone: still open, cursor 0)
}

TEST_CASE("a form that is not listed (its unlock went away): the strip opens on Link and A there is a pick") {
    Strip s;
    s.Step(Down(), 0, true, 3, true, 0);
    auto o = s.Step(Down(), Strip::kOpenMs, true, 3, true, 0);
    REQUIRE(o.open);
    CHECK(o.cursor == 0);
    CHECK_FALSE(o.down_to_game);
    o = s.Step({}, Strip::kOpenMs + 16, true, 3, true, 0);
    CHECK_FALSE(o.pick);
    StripPad a;
    a.select = true;
    o = s.Step(a, Strip::kOpenMs + 32, true, 3, true, 0);
    REQUIRE(o.pick);
    CHECK(*o.pick == 0);
}

TEST_CASE("open: a B already held when the strip opens does not close it, a new press does (review-a105-4)") {
    Strip s;
    auto p = Down();
    p.cancel = true;
    s.Step(p, 0, true, 3, false, 0);
    auto o = s.Step(p, Strip::kOpenMs, true, 3, false, 0);
    REQUIRE(o.opened);
    o = s.Step(p, Strip::kOpenMs + 16, true, 3, false, 0);
    CHECK(o.open);
    p.cancel = false;
    o = s.Step(p, Strip::kOpenMs + 32, true, 3, false, 0);
    CHECK(o.open);
    p.cancel = true;
    o = s.Step(p, Strip::kOpenMs + 48, true, 3, false, 0);
    CHECK(o.closed);
    CHECK_FALSE(o.open);
}

TEST_CASE("forms-p0-452 (row 452): the strip stays open after the let go, the stick moves it and repeats when held") {
    using namespace CoopEnemyFormsUi::pad;
    Strip s;
    s.Step(Down(), 0, true, 4, false, 0);
    REQUIRE(s.Step(Down(), Strip::kOpenMs, true, 4, false, 0).opened);
    // Let go: still open, no pick, A / B / the D-pad / the stick stay the strip's (the glue zeroes the stick on eat).
    std::uint64_t t = Strip::kOpenMs + 16;
    auto o = s.Step({}, t, true, 4, false, 0);
    CHECK(o.open);
    CHECK_FALSE(o.closed);
    CHECK_FALSE(o.pick);
    CHECK(o.eat);
    CHECK((o.eat_mask & kEatenWhileOpen) == kEatenWhileOpen);
    CHECK_FALSE(o.down_to_game);
    // Still open long after, every read eaten.
    for (t += 16; t < Strip::kOpenMs + 5000; t += 16) {
        o = s.Step({}, t, true, 4, false, 0);
        CHECK(o.open);
        CHECK(o.eat);
        CHECK((o.eat_mask & kEatenWhileOpen) == kEatenWhileOpen);
    }
    // The stick right past kStickOn: +1 at once; held: +1 after kRepeatFirstMs, then every kRepeatMs; it stops at the end.
    StripPad st;
    st.stick_x = 0.6f;
    const std::uint64_t t0 = t;
    o = s.Step(st, t0, true, 4, false, 0);
    CHECK(o.moved);
    CHECK(o.cursor == 1);
    CHECK(o.eat);
    o = s.Step(st, t0 + Strip::kRepeatFirstMs - 1, true, 4, false, 0);
    CHECK_FALSE(o.moved);
    CHECK(o.cursor == 1);
    o = s.Step(st, t0 + Strip::kRepeatFirstMs, true, 4, false, 0);
    CHECK(o.moved);
    CHECK(o.cursor == 2);
    st.stick_x = 0.4f;  // (between kStickOff and kStickOn: still held)
    o = s.Step(st, t0 + Strip::kRepeatFirstMs + Strip::kRepeatMs - 1, true, 4, false, 0);
    CHECK_FALSE(o.moved);
    o = s.Step(st, t0 + Strip::kRepeatFirstMs + Strip::kRepeatMs, true, 4, false, 0);
    CHECK(o.moved);
    CHECK(o.cursor == 3);
    o = s.Step(st, t0 + Strip::kRepeatFirstMs + 2 * Strip::kRepeatMs, true, 4, false, 0);
    CHECK_FALSE(o.moved);  // (the last slot)
    CHECK(o.cursor == 3);
    // Back to the centre, then left: -1.
    t = t0 + 2000;
    st.stick_x = 0.1f;
    o = s.Step(st, t, true, 4, false, 0);
    CHECK_FALSE(o.moved);
    st.stick_x = -0.9f;
    o = s.Step(st, t += 16, true, 4, false, 0);
    CHECK(o.moved);
    CHECK(o.cursor == 2);
    st.stick_x = 0;
    s.Step(st, t += 16, true, 4, false, 0);
    // A short tap of D-pad Down while open: nothing (not a close, not back to Link, not the game's).
    o = s.Step(Down(), t += 16, true, 4, false, 0);
    CHECK(o.open);
    CHECK_FALSE(o.down_to_game);
    o = s.Step({}, t += 100, true, 4, false, 0);
    CHECK(o.open);
    CHECK_FALSE(o.pick);
    CHECK_FALSE(o.down_to_game);
    // A takes the slot under the cursor.
    StripPad a;
    a.select = true;
    o = s.Step(a, t += 16, true, 4, false, 0);
    CHECK(o.closed);
    CHECK(std::string(o.closed_by) == "A");
    REQUIRE(o.pick);
    CHECK(*o.pick == 2);
    CHECK((o.eat_mask & pad::a) != 0);  // (A kept from the game until let go)
    o = s.Step(a, t += 16, true, 4, false, 0);
    CHECK((o.eat_mask & pad::a) != 0);
    CHECK(s.Step({}, t += 16, true, 4, false, 0).eat_mask == 0);
}

TEST_CASE("forms-p0-452: open after the let go, B closes with no pick, a second Down hold closes with no change") {
    Strip s;
    s.Step(Down(), 0, true, 3, false, 0);
    REQUIRE(s.Step(Down(), Strip::kOpenMs, true, 3, false, 0).open);
    REQUIRE(s.Step({}, Strip::kOpenMs + 16, true, 3, false, 0).open);
    StripPad b;
    b.cancel = true;
    auto o = s.Step(b, Strip::kOpenMs + 32, true, 3, false, 0);
    CHECK(o.closed);
    CHECK(std::string(o.closed_by) == "B");
    CHECK_FALSE(o.pick);
    CHECK_FALSE(o.open);
    CHECK((o.eat_mask & pad::b) != 0);
    CHECK(s.Step({}, Strip::kOpenMs + 48, true, 3, false, 0).eat_mask == 0);

    // Open again (in a form), move, let go; a new hold of D-pad Down for kOpenMs closes it, no pick, the hold ours.
    s.Step(Down(), 2000, true, 3, true, 1);
    REQUIRE(s.Step(Down(), 2000 + Strip::kOpenMs, true, 3, true, 1).open);
    StripPad r;
    r.right = true;
    CHECK(s.Step(r, 2600, true, 3, true, 1).cursor == 2);
    REQUIRE(s.Step({}, 2616, true, 3, true, 1).open);
    o = s.Step(Down(), 3000, true, 3, true, 1);
    CHECK(o.open);
    o = s.Step(Down(), 3000 + Strip::kOpenMs - 1, true, 3, true, 1);
    CHECK(o.open);
    o = s.Step(Down(), 3000 + Strip::kOpenMs, true, 3, true, 1);
    CHECK(o.closed);
    CHECK(std::string(o.closed_by) == "a new D-pad Down hold");
    CHECK_FALSE(o.pick);
    CHECK(o.eat);
    CHECK_FALSE(o.down_to_game);
    o = s.Step(Down(), 3000 + Strip::kOpenMs + 600, true, 3, true, 1);
    CHECK_FALSE(o.open);  // (not again in the same hold)
    o = s.Step({}, 3000 + Strip::kOpenMs + 616, true, 3, true, 1);
    CHECK_FALSE(o.pick);  // (the let go of that hold is not a tap back to Link)
    CHECK_FALSE(o.open);
    // Then a tap in the form is back to Link again, as before.
    s.Step(Down(), 6000, true, 3, true, 1);
    o = s.Step({}, 6100, true, 3, true, 1);
    REQUIRE(o.pick);
    CHECK(*o.pick == 0);
}

TEST_CASE("forms-p0-452: unarmed while open after the let go closes it with no pick, the D-pad and stick repeat as one") {
    Strip s;
    s.Step(Down(), 0, true, 4, false, 0);
    REQUIRE(s.Step(Down(), Strip::kOpenMs, true, 4, false, 0).open);
    REQUIRE(s.Step({}, Strip::kOpenMs + 16, true, 4, false, 0).open);
    auto o = s.Step({}, Strip::kOpenMs + 32, false, 4, false, 0);
    CHECK(o.closed);
    CHECK(std::string(o.closed_by) == "not armed");
    CHECK_FALSE(o.pick);
    CHECK_FALSE(o.eat);

    // The stick held right, then the D-pad Right pressed too: one direction, no extra step.
    s.Step(Down(), 2000, true, 4, false, 0);
    REQUIRE(s.Step(Down(), 2000 + Strip::kOpenMs, true, 4, false, 0).open);
    StripPad p;
    p.stick_x = 1.0f;
    o = s.Step(p, 2600, true, 4, false, 0);
    CHECK(o.cursor == 1);
    p.right = true;
    o = s.Step(p, 2616, true, 4, false, 0);
    CHECK_FALSE(o.moved);
    CHECK(o.cursor == 1);
    // The D-pad Left wins over the stick held right: a new direction, -1.
    p.right = false;
    p.left = true;
    o = s.Step(p, 2632, true, 4, false, 0);
    CHECK(o.cursor == 0);
}

TEST_CASE("the banner line: the cursor's slot in brackets with its neighbours and where it is") {
    const std::vector<Entry> e{{}, {"Enemy_Stalchild", "CoopForm_Stalchild"}, {"Enemy_Moblin", "CoopForm_Moblin"}};
    CHECK(BannerLine(e, 0) == "[ Link ]  Stalchild  1/3");
    CHECK(BannerLine(e, 1) == "Link  [ Stalchild ]  Moblin  2/3");
    CHECK(BannerLine(e, 2) == "Stalchild  [ Moblin ]  3/3");
    CHECK(BannerLine(e, 3).empty());
    CHECK(BannerLine({}, 0).empty());
    CHECK(ShownName({"Enemy_Wolfos", ""}) == "Wolfos");
}

TEST_CASE("the banner line puts each slot's word through the i18n (review-a105-4 c), the frame stays as it is") {
    const std::vector<Entry> e{{}, {"Enemy_Stalchild", "CoopForm_Stalchild"}, {"Enemy_Moblin", "CoopForm_Moblin"}};
    std::vector<std::string> asked;
    const auto word = [&](std::string_view en) {
        asked.emplace_back(en);
        return en == "Stalchild" ? std::string("Stalkind") : std::string(en);
    };
    CHECK(BannerLine(e, 1, word) == "Link  [ Stalkind ]  Moblin  2/3");
    CHECK(asked == std::vector<std::string>{"Link", "Stalchild", "Moblin"});
    CHECK(BannerLine(e, 1, nullptr) == BannerLine(e, 1));
}

TEST_CASE("unarmed with the button held (the banner went or came back mid-hold): no open, no pick, the next hold counts") {
    Strip s;
    s.Step(Down(), 0, true, 3, false, 0);
    REQUIRE(s.Step(Down(), Strip::kOpenMs, true, 3, false, 0).open);
    auto o = s.Step(Down(), Strip::kOpenMs + 16, false, 3, false, 0);   // (the banner went)
    CHECK(o.closed);
    CHECK_FALSE(o.pick);
    o = s.Step(Down(), Strip::kOpenMs + 2000, true, 3, false, 0);        // (it came back, same hold)
    CHECK_FALSE(o.open);
    o = s.Step({}, Strip::kOpenMs + 2016, true, 3, false, 0);
    CHECK_FALSE(o.pick);
    s.Step(Down(), 9000, true, 3, false, 0);
    CHECK(s.Step(Down(), 9000 + Strip::kOpenMs, true, 3, false, 0).open);
}

TEST_CASE("form names: the pack's coop_form_names.txt lines are read, anything else is skipped") {
    const auto n = ParseFormNames("CoopForm_IronKnuckle_Black\tUSen\tIron Fist\r\n"
                                  "CoopForm_IronKnuckle_Black\tEUde\tEisenfaust\n"
                                  "CoopForm_LikeLike\tUSen\tLike Two\n"
                                  "no tabs here\n"
                                  "\tUSen\tno actor\n"
                                  "CoopForm_X\t\tno code\n"
                                  "CoopForm_X\tUSen\t\n"
                                  "CoopForm_X\tUSen\ta\tb\n"
                                  "CoopForm_TorchSlug\tJPja\tUTF-8 \xe3\x82\xb9");  // (no line end at the end)
    REQUIRE(n.size() == 3);
    CHECK(n.at("CoopForm_IronKnuckle_Black").at("USen") == "Iron Fist");  // (the CR dropped)
    CHECK(n.at("CoopForm_IronKnuckle_Black").at("EUde") == "Eisenfaust");
    CHECK(n.at("CoopForm_LikeLike").size() == 1);
    CHECK(n.at("CoopForm_TorchSlug").at("JPja") == "UTF-8 \xe3\x82\xb9");
    CHECK(n.count("CoopForm_X") == 0);
    CHECK(ParseFormNames("").empty());
}

TEST_CASE("form names: the game's language code picks its Mals archive") {
    CHECK(MalsFor("en") == "USen");
    CHECK(MalsFor("en-US") == "USen");
    CHECK(MalsFor("en-GB") == "EUen");
    CHECK(MalsFor("ja") == "JPja");
    CHECK(MalsFor("FR") == "EUfr");
    CHECK(MalsFor("fr-CA") == "USfr");
    CHECK(MalsFor("fr-FR") == "EUfr");  // (its first part)
    CHECK(MalsFor("es-419") == "USes");
    CHECK(MalsFor("pt-BR") == "USpt");
    CHECK(MalsFor("ko") == "KRko");
    CHECK(MalsFor("zh-Hans") == "CNzh");
    CHECK(MalsFor("zh-Hans-CN") == "CNzh");  // (its first two parts)
    CHECK(MalsFor("zh_TW") == "TWzh");
    CHECK(MalsFor("zh-Hant") == "TWzh");
    CHECK(MalsFor("xx").empty());
    CHECK(MalsFor("").empty());
}

TEST_CASE("form names: the game's name in its language, else its English one, else none") {
    const auto n = ParseFormNames("CoopForm_IronKnuckle_Black\tUSen\tIron Fist\n"
                                  "CoopForm_IronKnuckle_Black\tEUde\tEisenfaust\n"
                                  "CoopForm_Gibdo\tEUen\tWrapped\n");
    CHECK(GameName(n, "CoopForm_IronKnuckle_Black", "de") == "Eisenfaust");
    CHECK(GameName(n, "CoopForm_IronKnuckle_Black", "ja") == "Iron Fist");  // (no JPja line: USen)
    CHECK(GameName(n, "CoopForm_IronKnuckle_Black", "xx") == "Iron Fist");
    CHECK(GameName(n, "CoopForm_Gibdo", "en-US") == "Wrapped");            // (no USen line: EUen)
    CHECK(GameName(n, "CoopForm_LikeLike", "en").empty());                 // (not named: the word)
    CHECK(GameName({}, "CoopForm_Gibdo", "en").empty());
}

TEST_CASE("the banner line shows each kind by the game's name, never through the i18n, unnamed ones keep their word") {
    const std::vector<Entry> e{{},
                               {"Enemy_IronKnuckle_Black", "CoopForm_IronKnuckle_Black"},
                               {"Enemy_LikeLike", "CoopForm_LikeLike"}};
    const auto n = ParseFormNames("CoopForm_IronKnuckle_Black\tUSen\tIron Fist\n"
                                  "CoopForm_IronKnuckle_Black\tEUde\tEisenfaust\n");
    std::vector<std::string> asked;
    const auto word = [&](std::string_view en) {
        asked.emplace_back(en);
        return "~" + std::string(en);
    };
    CHECK(BannerLine(e, 1, word, n, "de") == "~Link  [ Eisenfaust ]  ~LikeLike  2/3");
    CHECK(asked == std::vector<std::string>{"Link", "LikeLike"});
    CHECK(BannerLine(e, 1, nullptr, n, "en-US") == "Link  [ Iron Fist ]  LikeLike  2/3");
    CHECK(BannerLine(e, 1, nullptr, {}, "de") == BannerLine(e, 1));  // (an older pack: as before)
}

TEST_CASE("the banner line too wide drops the left neighbour, then the right one, never the cursor's slot") {
    const std::vector<Entry> e{{}, {"Enemy_Stalchild", "CoopForm_Stalchild"}, {"Enemy_Moblin", "CoopForm_Moblin"}};
    const auto upto = [](std::size_t n) {
        return [n](std::string_view line) { return line.size() <= n; };
    };
    const std::string full = BannerLine(e, 1);
    CHECK(BannerLine(e, 1, nullptr, {}, "", upto(full.size())) == full);
    CHECK(BannerLine(e, 1, nullptr, {}, "", upto(full.size() - 1)) == "[ Stalchild ]  Moblin  2/3");
    CHECK(BannerLine(e, 1, nullptr, {}, "", upto(10)) == "[ Stalchild ]  2/3");
    CHECK(BannerLine(e, 0, nullptr, {}, "", upto(0)) == "[ Link ]  1/3");
}

TEST_CASE("P-MENU: a new press of A takes the slot under the cursor and closes, an A held at the open does not") {
    Strip s;
    StripPad held = Down();
    held.select = true;  // (A already held when the strip opens)
    s.Step(held, 0, true, 3, false, 0);
    auto o = s.Step(held, Strip::kOpenMs, true, 3, false, 0);
    REQUIRE(o.opened);
    CHECK((o.eat_mask & pad::a) == pad::a);   // (A is not the game's while open)
    StripPad right = Down();
    right.right = true;
    o = s.Step(right, Strip::kOpenMs + 16, true, 3, false, 0);   // (A let go; the cursor steps to slot 1)
    CHECK(o.moved);
    CHECK(o.open);
    o = s.Step(Down(), Strip::kOpenMs + 32, true, 3, false, 0);
    StripPad a = Down();
    a.select = true;
    o = s.Step(a, Strip::kOpenMs + 48, true, 3, false, 0);
    CHECK(o.closed);
    CHECK_FALSE(o.open);
    REQUIRE(o.pick.has_value());
    CHECK(*o.pick == 1);
    CHECK(o.eat);                             // (the rest of the hold is ours)
    CHECK((o.eat_mask & pad::a) == pad::a);
    // Down let go after: no second pick; A still held stays kept from the game until let go.
    StripPad just_a;
    just_a.select = true;
    o = s.Step(just_a, Strip::kOpenMs + 64, true, 3, false, 0);
    CHECK_FALSE(o.pick.has_value());
    CHECK((o.eat_mask & pad::a) == pad::a);
    CHECK(s.Step({}, Strip::kOpenMs + 80, true, 3, false, 0).eat_mask == 0);
}

TEST_CASE("P-MENU: A on the current slot closes with no pick") {
    Strip s;
    s.Step(Down(), 0, true, 3, true, 2);
    auto o = s.Step(Down(), Strip::kOpenMs, true, 3, true, 2);
    REQUIRE(o.opened);
    CHECK(o.cursor == 2);
    StripPad a = Down();
    a.select = true;
    o = s.Step(a, Strip::kOpenMs + 16, true, 3, true, 2);
    CHECK(o.closed);
    CHECK_FALSE(o.pick.has_value());
}

TEST_CASE("P-MENU: the swap screen's slots: the cursor's entry in the middle, its neighbours each side") {
    using A = std::array<int, kSwapSlots>;
    CHECK(SwapWindow(3, 0) == A{-1, -1, -1, 0, 1, 2, -1});
    CHECK(SwapWindow(3, 2) == A{-1, 0, 1, 2, -1, -1, -1});
    CHECK(SwapWindow(21, 10) == A{7, 8, 9, 10, 11, 12, 13});
    CHECK(SwapWindow(21, 20) == A{17, 18, 19, 20, -1, -1, -1});
    CHECK(SwapWindow(1, 0) == A{-1, -1, -1, 0, -1, -1, -1});
    CHECK(SwapWindow(0, 0) == A{-1, -1, -1, -1, -1, -1, -1});
    CHECK(SwapWindow(3, 3) == A{-1, -1, -1, -1, -1, -1, -1});
}

TEST_CASE("P-MENU: the swap view: every entry's name as the strip words it, its actor, the cursor and the slots") {
    const std::vector<Entry> e{Entry{}, kKinds[0], kKinds[2]};
    FormNames names;
    names["CoopForm_Stalfos"]["USen"] = "Stalfos";
    names["CoopForm_Stalfos"]["JPja"] = "\xe3\x82\xb9\xe3\x82\xbf\xe3\x83\xab\xe3\x83\x95\xe3\x82\xa9\xe3\x82\xb9";
    const auto upper = [](std::string_view w) { return "<" + std::string(w) + ">"; };
    const SwapView v = MakeSwapView(e, 1, upper, names, "ja");
    CHECK(v.cursor == 1);
    CHECK(v.names == std::vector<std::string>{"<Link>", "<Stalchild>", names["CoopForm_Stalfos"]["JPja"]});
    CHECK(v.actors == std::vector<std::string>{"", "CoopForm_Stalchild", "CoopForm_Stalfos"});
    CHECK(v.slots == SwapWindow(3, 1));
    CHECK(SlotName(kKinds[2], nullptr, names, "en-US") == "Stalfos");
    CHECK(SlotName(kKinds[1], nullptr, names, "en-US") == "Moblin");
}
