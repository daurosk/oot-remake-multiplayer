// Tests for the Trial of Courage Effect Runner's pure rules (lichii/hook/coop_rogue_effects.cpp): timers, holds,
// the live cap, places, scaling, attribution by the hit record's attacker (N3 / N4) and the dev command.
#include <doctest/doctest.h>

#include <cmath>
#include <optional>

#include "coop_rogue_effects.h"

namespace re = CoopRogueEffects;

TEST_CASE("rogue effects: LiveCap is max(1, 12 / max(1, players - 1))") {
    CHECK(re::LiveCap(0) == 12);
    CHECK(re::LiveCap(1) == 12);
    CHECK(re::LiveCap(2) == 12);
    CHECK(re::LiveCap(3) == 6);
    CHECK(re::LiveCap(5) == 3);
    CHECK(re::LiveCap(13) == 1);
    CHECK(re::LiveCap(16) == 1);
}

TEST_CASE("rogue effects: the Runner fires at once, then every cooldown, holds keep the timer") {
    re::Runner r;
    CHECK_FALSE(r.On());
    CHECK_FALSE(r.Step(0, {}, 0, 12));  // nothing armed
    CHECK(r.Arm("nope", 1) == re::Runner::Armed::unknown);
    REQUIRE(r.Arm("bomb_bloom", 1) == re::Runner::Armed::ok);
    CHECK(r.On());
    auto f = r.Step(1000, {}, 0, 12);
    REQUIRE(f);
    CHECK(f->row->id == "bomb_bloom");
    CHECK(f->count == 1);
    CHECK(f->pct == 150);
    CHECK_FALSE(r.Step(5999, {}, 0, 12));  // L1: 5000 ms
    re::Hold menu;
    menu.menu = true;
    CHECK_FALSE(r.Step(6000, menu, 0, 12));  // held: no fire, the timer kept
    re::Hold down;
    down.downed = true;
    CHECK_FALSE(r.Step(6500, down, 0, 12));
    CHECK(r.Step(7000, {}, 0, 12));  // free again: due at once (kept, not reset)
}

// design-rogue-core-p2-rows-0145 phase C: an enemy form is no blanket hold; each row of the arsenal asks FiresInForm.
TEST_CASE("rogue effects phase C: FiresInForm over every row of the arsenal") {
    std::size_t fire = 0, rest = 0;
    for (const re::Row& row : CoopRogueArsenal::kRows) {
        CAPTURE(row.id);
        const bool want = row.kind != CoopRogueArsenal::Kind::item &&
                          (row.block == CoopRogueArsenal::Block::make || row.block == CoopRogueArsenal::Block::vitals ||
                           row.block == CoopRogueArsenal::Block::area);  // (cool-abilities 4.4: centred on the form)
        CHECK(re::FiresInForm(row) == want);
        (want ? fire : rest) += 1;
        re::Hold form;
        form.in_form = true;
        CHECK(form.Holds(row) == !want);
        CHECK_FALSE(form.Any());   // (no blanket hold)
        CHECK_FALSE(re::Hold{}.Holds(row));
    }
    CHECK(fire != 0);
    CHECK(rest != 0);
    // By name: Link's own items and body rest; made actors and vitals fire.
    for (const char* id : {"bomb_bloom", "megaton_tremor", "dins_ember", "nut_burst", "chu_pack", "mountain_roar",
                           "goddess_wrath", "shatter", "fairys_favor", "great_fairys_gift", "heart_vessel",
                           "magic_font", "fairy_fountain", "embrace"}) {
        CAPTURE(id);
        REQUIRE(CoopRogueArsenal::Find(id) != nullptr);
        CHECK(re::FiresInForm(*CoopRogueArsenal::Find(id)));
    }
    for (const char* id : {"nayrus_ward", "might", "haste", "bloom", "fortitude", "magnet", "swiftness", "iron_hide",
                           "ice_arrow", "razor_boomerang", "keen_arrows", "bomb_arrows", "blast_seeds", "twin_blast"}) {
        CAPTURE(id);
        REQUIRE(CoopRogueArsenal::Find(id) != nullptr);
        CHECK_FALSE(re::FiresInForm(*CoopRogueArsenal::Find(id)));
    }
}

TEST_CASE("rogue effects phase C: the Runner fires a make row in a form, other holds still hold, the timer kept") {
    re::Runner r;
    REQUIRE(r.Arm("bomb_bloom", 1) == re::Runner::Armed::ok);
    re::Hold form;
    form.in_form = true;
    auto f = r.Step(1000, form, 0, 12);
    REQUIRE(f);
    CHECK(f->row->id == "bomb_bloom");
    CHECK(f->count == 1);
    CHECK_FALSE(r.Step(5999, form, 0, 12));   // its cooldown as outside a form
    re::Hold menu = form;
    menu.menu = true;
    CHECK_FALSE(r.Step(6000, menu, 0, 12));   // a form in a menu: held
    re::Hold down = form;
    down.downed = true;
    CHECK_FALSE(r.Step(6100, down, 0, 12));
    CHECK(r.Step(6200, form, 0, 12));          // kept: due at once
}

TEST_CASE("rogue effects phase C: a fire starts at the form's place and facing, never our hidden Link's") {
    const re::Vec3 link{1, 2, 3};
    const re::Vec3 form{40, 5, -7};
    auto f = re::FireFrom(false, link, 0.5f, form, 1.5f);
    REQUIRE(f);
    CHECK(f->at == link);
    CHECK(f->yaw == std::optional<float>(0.5f));
    f = re::FireFrom(true, link, 0.5f, form, 1.5f);
    REQUIRE(f);
    CHECK(f->at == form);
    CHECK(f->yaw == std::optional<float>(1.5f));
    f = re::FireFrom(true, link, 0.5f, form, std::nullopt);
    REQUIRE(f);
    CHECK_FALSE(f->yaw);                                       // (no forward read: the create's own)
    CHECK_FALSE(re::FireFrom(true, link, 0.5f, std::nullopt, 1.5f));   // form unread: no fire this frame
    CHECK_FALSE(re::FireFrom(true, link, 0.5f, re::Vec3{NAN, 0, 0}, 1.5f));
    // The orders of an at_link row (the tremor) go at the form's feet.
    const re::Row& tremor = *CoopRogueArsenal::Find("megaton_tremor");
    f = re::FireFrom(true, link, 0.5f, form, 1.5f);
    const auto orders = re::Orders(tremor, f->at, f->yaw, {}, 1);
    REQUIRE(orders.size() == 1);
    CHECK(std::fabs(orders[0].at[0] - form[0]) < 0.01f);
    CHECK(std::fabs(orders[0].at[2] - form[2]) < 0.01f);
}

TEST_CASE("rogue effects: over the cap a fire is skipped and its timer kept ready, count cut to the room") {
    re::Runner r;
    REQUIRE(r.Arm("bomb_bloom", 5) == re::Runner::Armed::ok);  // L5: 2 bombs, 200 %
    CHECK_FALSE(r.Step(0, {}, 1, 1));                          // full
    auto f = r.Step(10, {}, 11, 12);                           // ready: room for 1
    REQUIRE(f);
    CHECK(f->count == 1);
    CHECK(f->pct == 200);
    CHECK(f->level == 5);
    CHECK_FALSE(r.Step(3509, {}, 0, 12));
    CHECK(r.Step(3510, {}, 0, 12));
}

TEST_CASE("rogue effects: a scene swap re-arms at a full cooldown, Disarm stops") {
    re::Runner r;
    REQUIRE(r.Arm("bomb_bloom", 9) == re::Runner::Armed::ok);
    CHECK(r.level() == 5);
    r.Rearm(100);
    CHECK_FALSE(r.Step(100, {}, 0, 12));
    CHECK_FALSE(r.Step(3599, {}, 0, 12));  // L5: 3500 ms
    CHECK(r.Step(3600, {}, 0, 12));
    r.Disarm();
    CHECK_FALSE(r.On());
    CHECK_FALSE(r.Step(99999, {}, 0, 12));
}

TEST_CASE("rogue effects: places: 1.5 m in front of the nearest enemy within 12 m, else 2 m ahead of Link") {
    const re::Vec3 link{0, 0, 0};
    // no enemy near: 2 m along Link's forward (+z with no yaw)
    auto p = re::Places(link, std::nullopt, {}, 1);
    REQUIRE(p.size() == 1);
    CHECK(p[0][0] == doctest::Approx(0));
    CHECK(p[0][2] == doctest::Approx(2));
    // facing +x
    p = re::Places(link, std::atan2(1.0f, 0.0f), {}, 1);
    CHECK(p[0][0] == doctest::Approx(2));
    CHECK(p[0][2] == doctest::Approx(0).epsilon(0.001));
    // an enemy 13 m away does not count; one 10 m away does, the place 1.5 m toward Link
    const std::vector<re::Vec3> foes{{13, 0, 0}, {0, 1, 10}};
    p = re::Places(link, std::nullopt, foes, 1);
    CHECK(p[0][0] == doctest::Approx(0));
    CHECK(p[0][1] == doctest::Approx(1));
    CHECK(p[0][2] == doctest::Approx(8.5));
    const auto t = re::Targets(link, foes, 3);
    REQUIRE(t.size() == 3);
    CHECK(t[0] == 1);
    CHECK(t[2] == 1);
    CHECK(re::Targets(link, {}, 2) == std::vector<int>{-1, -1});
    // nearest first, the next actor at the next enemy
    const std::vector<re::Vec3> two{{0, 0, 6}, {0, 0, -3}};
    p = re::Places(link, std::nullopt, two, 2);
    CHECK(p[0][2] == doctest::Approx(-1.5));
    CHECK(p[1][2] == doctest::Approx(4.5));
    // an enemy on Link's own feet: behind it on Link's backward, never NaN
    p = re::Places(link, std::nullopt, {{0, 0, 0}}, 1);
    CHECK(std::isfinite(p[0][0]));
    CHECK(std::isfinite(p[0][2]));
}

TEST_CASE("rogue effects: Scaled rounds, keeps a positive sum at least 1, leaves 0 and below") {
    CHECK(re::Scaled(4, 100) == 4);
    CHECK(re::Scaled(4, 125) == 5);
    CHECK(re::Scaled(4, 175) == 7);
    CHECK(re::Scaled(1, 10) == 1);
    CHECK(re::Scaled(0, 175) == 0);
    CHECK(re::Scaled(-2, 175) == -2);
    CHECK(re::Scaled(2000000000, 175) == 2147483647);
}

TEST_CASE("rogue effects: attribution by the hit record's attacker (N3, N4)") {
    re::Attribution a;
    constexpr std::uint64_t bomb = 0x1000, enemy_life = 0x2000, link_life = 0x3000, octorok = 0x4000;
    a.Made(bomb, 7, 150);
    a.Made(0, 8, 100);  // (no actor: nothing)
    CHECK(a.Size() == 1);
    // our bomb on an enemy: the row's percent, counted for its fire
    auto j = a.Judge(enemy_life, bomb, 4, link_life, false);
    CHECK(j.why == re::Judged::Why::enemy_hit);
    CHECK(j.sum == 6);
    CHECK(j.fire == 7);
    // our bomb on our own Link: dropped (no self-damage) ...
    j = a.Judge(link_life, bomb, 8, link_life, false);
    CHECK(j.why == re::Judged::Why::self_dropped);
    CHECK(j.sum == 0);
    // ... unless PvP is on: the game's own hit
    j = a.Judge(link_life, bomb, 8, link_life, true);
    CHECK(j.why == re::Judged::Why::pvp);
    CHECK(j.sum == 8);
    // an enemy's hit on Link in the same frames: untouched (no window immunity)
    j = a.Judge(link_life, octorok, 8, link_life, false);
    CHECK(j.why == re::Judged::Why::not_ours);
    CHECK(j.sum == 8);
    // Link's sword on an enemy: untouched; an unreadable record (0): untouched
    CHECK(a.Judge(enemy_life, 0, 3, link_life, false).sum == 3);
    CHECK(a.Judge(enemy_life, octorok, 3, link_life, false).why == re::Judged::Why::not_ours);
    // no damage: nothing
    CHECK(a.Judge(enemy_life, bomb, 0, link_life, false).why == re::Judged::Why::not_ours);
    // our Link unknown (0): a bomb's hit is never taken for his
    CHECK(a.Judge(0, bomb, 4, 0, false).why == re::Judged::Why::enemy_hit);
    a.Gone(bomb);
    CHECK_FALSE(a.Holds(bomb));
    CHECK(a.Judge(enemy_life, bomb, 4, link_life, false).sum == 4);
    a.Made(bomb, 9, 100);
    a.Clear();
    CHECK(a.Size() == 0);
}

TEST_CASE("rogue effects: the dev command") {
    CHECK_FALSE(re::ParseCommand("hello"));
    CHECK_FALSE(re::ParseCommand("/roguex effect bomb_bloom"));
    CHECK_FALSE(re::ParseCommand(""));
    auto c = re::ParseCommand("/rogue");
    REQUIRE(c);
    CHECK(c->kind == re::Command::Kind::show);
    c = re::ParseCommand("/rogue effect bomb_bloom");
    REQUIRE(c);
    CHECK(c->kind == re::Command::Kind::effect);
    CHECK(c->id == "bomb_bloom");
    CHECK(c->level == 1);
    c = re::ParseCommand("  /rogue   effect  bomb_bloom 4 ");
    REQUIRE(c);
    CHECK(c->kind == re::Command::Kind::effect);
    CHECK(c->level == 4);
    CHECK(re::ParseCommand("/rogue effect bomb_bloom 6")->kind == re::Command::Kind::bad);
    CHECK(re::ParseCommand("/rogue effect bomb_bloom 0")->kind == re::Command::Kind::bad);
    CHECK(re::ParseCommand("/rogue effect bomb_bloom x")->kind == re::Command::Kind::bad);
    CHECK(re::ParseCommand("/rogue effect")->kind == re::Command::Kind::bad);
    CHECK(re::ParseCommand("/rogue effect a 1 2")->kind == re::Command::Kind::bad);
    CHECK(re::ParseCommand("/rogue jump")->kind == re::Command::Kind::bad);
    CHECK(re::ParseCommand("/rogue effect off")->kind == re::Command::Kind::off);
    CHECK(re::ParseCommand("/rogue off")->kind == re::Command::Kind::off);
    CHECK(re::Usage().find("bomb_bloom") != std::string::npos);
}

namespace {
float Flat(const re::Vec3& a, const re::Vec3& b) {
    return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[2] - b[2]) * (a[2] - b[2]));
}
}  // namespace

TEST_CASE("rogue effects: P1b the Runner holds every owned make row, each on its own timer, taking turns") {
    re::Runner r;
    REQUIRE(r.Arm("bomb_bloom", 1) == re::Runner::Armed::ok);   // 5000 ms
    REQUIRE(r.Arm("chu_pack", 1) == re::Runner::Armed::ok);     // 8000 ms
    CHECK(r.Size() == 2);
    CHECK(r.Show() == "bomb_bloom 1, chu_pack 1");
    auto f = r.Step(0, {}, 0, 12);
    REQUIRE(f);
    CHECK(f->row->id == "bomb_bloom");
    f = r.Step(0, {}, 1, 12);  // the next row in turn, the same frame
    REQUIRE(f);
    CHECK(f->row->id == "chu_pack");
    CHECK_FALSE(r.Step(4999, {}, 0, 12));
    f = r.Step(5000, {}, 0, 12);
    REQUIRE(f);
    CHECK(f->row->id == "bomb_bloom");
    // A row armed again takes the new level; its timer runs on.
    REQUIRE(r.Arm("bomb_bloom", 3) == re::Runner::Armed::ok);
    CHECK(r.Size() == 2);
    CHECK(r.Level("bomb_bloom") == 3);
    f = r.Step(9249, {}, 0, 12);  // chu_pack is due (8000 ms); bomb_bloom not yet (L3: 4250 ms from 5000)
    REQUIRE(f);
    CHECK(f->row->id == "chu_pack");
    CHECK_FALSE(r.Step(9249, {}, 1, 12));
    f = r.Step(9250, {}, 1, 12);
    REQUIRE(f);
    CHECK(f->row->id == "bomb_bloom");
    // Four slots (appendix A1), then full.
    REQUIRE(r.Arm("megaton_tremor", 1) == re::Runner::Armed::ok);
    REQUIRE(r.Arm("nut_burst", 1) == re::Runner::Armed::ok);
    CHECK(r.Arm("dins_ember", 1) == re::Runner::Armed::full);
    CHECK(r.Size() == re::kMakeSlots);
    r.Disarm("chu_pack");
    CHECK(r.Level("chu_pack") == 0);
    CHECK(r.Arm("dins_ember", 1) == re::Runner::Armed::ok);
    // The cap holds every row back, the timers kept ready.
    re::Runner cap;
    REQUIRE(cap.Arm("bomb_bloom", 1) == re::Runner::Armed::ok);
    REQUIRE(cap.Arm("chu_pack", 1) == re::Runner::Armed::ok);
    CHECK_FALSE(cap.Step(0, {}, 3, 3));
    CHECK(cap.Step(1, {}, 2, 3));
    cap.Rearm(100);
    CHECK_FALSE(cap.Step(100, {}, 0, 12));
    cap.Disarm();
    CHECK_FALSE(cap.On());
}

TEST_CASE("rogue effects: P0b trial rows arm (dev command), the Usage names them") {
    for (const char* id : {"megaton_tremor", "dins_ember", "nut_burst", "chu_pack"}) {
        CAPTURE(id);
        re::Runner r;
        REQUIRE(r.Arm(id, 1) == re::Runner::Armed::ok);
        const auto f = r.Step(0, {}, 0, 12);
        REQUIRE(f);
        CHECK(f->row->id == id);
        CHECK(re::Usage().find(id) != std::string::npos);
    }
    re::Runner r;
    REQUIRE(r.Arm("nut_burst", 5) == re::Runner::Armed::ok);
    auto f = r.Step(0, {}, 9, 12);
    REQUIRE(f);
    CHECK(f->count == 3);  // L5: 5 nuts, cut to the room under the cap
}

TEST_CASE("rogue effects: create orders of each Aim (P0b)") {
    const re::Vec3 link{10.0f, 5.0f, 20.0f};
    const std::vector<re::Vec3> foes{{10.0f, 5.0f, 26.0f}};  // 6 m ahead (+z)

    // bomb_bloom (at_foe): the same places and targets as P0a's Places / Targets.
    const auto& bloom = *CoopRogueArsenal::Find("bomb_bloom");
    auto o = re::Orders(bloom, link, std::nullopt, foes, 2);
    const auto p = re::Places(link, std::nullopt, foes, 2);
    REQUIRE(o.size() == 2);
    for (std::size_t i = 0; i < 2; ++i) {
        CHECK(o[i].at == p[i]);
        CHECK(o[i].target == 0);
        CHECK(o[i].delay_ms == 0);
        CHECK_FALSE(o[i].yaw);
    }

    // megaton_tremor (at_link): on Link's feet, the second ring 0.4 s later.
    const auto& tremor = *CoopRogueArsenal::Find("megaton_tremor");
    o = re::Orders(tremor, link, 0.5f, foes, 2);
    REQUIRE(o.size() == 2);
    CHECK(o[0].at == link);
    CHECK(o[1].at == link);
    CHECK(o[0].delay_ms == 0);
    CHECK(o[1].delay_ms == 400);
    CHECK(o[0].target == -1);

    // dins_ember (at_link): one dome on Link.
    o = re::Orders(*CoopRogueArsenal::Find("dins_ember"), link, std::nullopt, {}, 1);
    REQUIRE(o.size() == 1);
    CHECK(o[0].at == link);

    // nut_burst (ring): evenly 2 m round Link, the first ahead of him, 1 m up.
    const auto& nut = *CoopRogueArsenal::Find("nut_burst");
    o = re::Orders(nut, link, 0.0f, foes, 4);
    REQUIRE(o.size() == 4);
    for (const auto& n : o) {
        CHECK(Flat(n.at, link) == doctest::Approx(2.0f).epsilon(1e-4));
        CHECK(n.at[1] == doctest::Approx(6.0f));
        CHECK(n.delay_ms == 0);
    }
    CHECK(o[0].at[0] == doctest::Approx(10.0f));
    CHECK(o[0].at[2] == doctest::Approx(22.0f));  // ahead (+z)
    CHECK(o[2].at[2] == doctest::Approx(18.0f));  // behind
    CHECK(Flat(o[0].at, o[1].at) == doctest::Approx(2.0f * std::sqrt(2.0f)).epsilon(1e-4));

    // chu_pack (toward_foe): 1 m toward the nearest enemy, turned to face it; none near: ahead of Link.
    const auto& chu = *CoopRogueArsenal::Find("chu_pack");
    const std::vector<re::Vec3> side{{16.0f, 5.0f, 20.0f}};  // 6 m to +x
    o = re::Orders(chu, link, 0.0f, side, 1);
    REQUIRE(o.size() == 1);
    CHECK(o[0].at[0] == doctest::Approx(11.0f));
    CHECK(o[0].at[2] == doctest::Approx(20.0f));
    CHECK(o[0].target == 0);
    REQUIRE(o[0].yaw);
    CHECK(*o[0].yaw == doctest::Approx(std::atan2(1.0f, 0.0f)));
    o = re::Orders(chu, link, 0.0f, {}, 3);
    REQUIRE(o.size() == 3);
    CHECK(o[0].at[2] == doctest::Approx(21.0f));
    CHECK(o[0].target == -1);
    CHECK(o[1].at[0] != doctest::Approx(o[2].at[0]));  // spread side by side
    for (const auto& c : o) {
        REQUIRE(c.yaw);
        CHECK(*c.yaw == doctest::Approx(0.0f));
    }
}

TEST_CASE("rogue effects: YawMatrix's forward column reads back as the yaw Link's facing is read with") {
    for (const float yaw : {0.0f, 0.7f, -2.0f, 3.0f}) {
        const auto m = re::YawMatrix(yaw);
        CHECK(std::atan2(m[2], m[8]) == doctest::Approx(yaw));
        CHECK(m[4] == 1.0f);
        CHECK(m[0] * m[8] - m[2] * m[6] == doctest::Approx(1.0f));  // a pure turn (det of the flat part)
    }
}
