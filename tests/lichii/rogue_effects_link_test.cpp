// Tests for the Trial of Courage Link-side rows (lichii/hook/coop_rogue_effects_link.cpp, design-rogue-arsenal phase
// P1a): the table's P1a rows, the Loadout's timers, holds, ward, heals, wave gift, magic, Heart Vessel, the upgrades'
// numbers, the carried percent, and the Runner's Tune by Haste and Bloom.
#include <doctest/doctest.h>

#include <algorithm>
#include <optional>
#include <string_view>
#include <vector>

#include "coop_rogue_arsenal.h"
#include "coop_rogue_effects.h"
#include "coop_rogue_effects_link.h"

namespace ra = CoopRogueArsenal;
namespace re = CoopRogueEffects;
namespace rl = CoopRogueEffectsLink;

namespace {

rl::Vitals V(std::int32_t life, std::int32_t max, std::optional<std::int32_t> mp = std::nullopt,
             std::optional<std::int32_t> mp_max = std::nullopt) {
    rl::Vitals v;
    v.life = life;
    v.max = max;
    v.mp = mp;
    v.mp_max = mp_max;
    return v;
}

bool Has(const rl::Orders& o, std::string_view key) {
    return std::find(o.keys.begin(), o.keys.end(), key) != o.keys.end();
}

bool Heard(const rl::Orders& o, std::string_view key) {
    return std::find(o.sounds.begin(), o.sounds.end(), key) != o.sounds.end();
}

}  // namespace

TEST_CASE("rogue link: P1a's rows are in the one table, live, with appendix A2 / A3 numbers") {
    for (const char* id : {"nayrus_ward", "fairys_favor", "great_fairys_gift", "might", "bloom", "haste", "heart_vessel",
                           "magic_font", "fortitude"}) {
        const ra::Row* r = ra::Find(id);
        REQUIRE_MESSAGE(r != nullptr, id);
        CHECK(r->live);
        CHECK(r->block != ra::Block::make);
        CHECK(ra::RowOk(*r));
    }
    CHECK(ra::Find("magnet")->trial);     // N5: P2c's guess, never offered
    CHECK(ra::Find("swiftness")->trial);  // N5: P2c's guess, never offered
    CHECK(ra::Find("nayrus_ward")->thing == "NayruLove");
    CHECK(ra::Find("nayrus_ward")->kind == ra::Kind::ability);
    CHECK(ra::Find("might")->kind == ra::Kind::upgrade);
    // A key row names its key; a set_off on anything but a make row is refused.
    ra::Row bad = *ra::Find("nayrus_ward");
    bad.thing = {};
    CHECK_FALSE(ra::RowOk(bad));
    bad = *ra::Find("might");
    bad.set_off = true;
    CHECK_FALSE(ra::RowOk(bad));
}

TEST_CASE("rogue link: arming, levels and what the upgrades make of the numbers") {
    rl::Loadout l;
    CHECK_FALSE(l.On());
    CHECK(l.Arm("nope", 1) == rl::Loadout::Armed::unknown);
    CHECK(l.Arm("bomb_bloom", 1) == rl::Loadout::Armed::make);  // the Runner's
    CHECK(l.mods().might_pct == 100);
    CHECK(l.mods().MakePermille() == 1000);
    REQUIRE(l.Arm("might", 9) == rl::Loadout::Armed::ok);  // clamped to 5
    CHECK(l.Level("might") == 5);
    CHECK(l.mods().might_pct == 200);
    REQUIRE(l.Arm("might", 2) == rl::Loadout::Armed::ok);  // owned: the new level
    CHECK(l.mods().might_pct == 130);
    l.Arm("fortitude", 5);
    l.Arm("haste", 2);
    l.Arm("bloom", 5);
    l.Arm("heart_vessel", 5);
    l.Arm("magic_font", 3);
    const rl::Mods m = l.mods();
    CHECK(m.fortitude_pct == 55);
    CHECK(m.haste_permille == 850);
    CHECK(m.bloom_extra == 3);        // the balance sheet's bloom (appendix A5 kBloomAdd / kBloomTimer)
    CHECK(m.bloom_permille == 850);
    CHECK(m.MakePermille() == 722);  // 850 x 850 / 1000
    CHECK(m.Cooldown(10000) == 8500);
    CHECK(m.vessel_quarters == 24);
    CHECK(m.font_pct == 3);
    CHECK(m.font_every_ms == 2000);
    CHECK(l.Show() == "might 2, fortitude 5, haste 2, bloom 5, heart_vessel 5, magic_font 3");
    l.Disarm();
    CHECK_FALSE(l.On());
    CHECK(l.mods().might_pct == 100);
    // cool-abilities P3: blazing_stride replaces haste and keeps its level 5 timers on every effect
    l.Arm("haste", 5);
    const std::uint32_t haste = l.mods().haste_permille;
    l.Disarm("haste");
    CHECK(l.mods().haste_permille == 1000);
    REQUIRE(l.Arm("blazing_stride", 1) == rl::Loadout::Armed::ok);
    CHECK(l.mods().haste_permille == haste);
    CHECK(l.mods().MakePermille() == 650);
    // chu_stampede replaces haste too: the same timers stay, for the made effects and the Link side's
    l.Disarm();
    CHECK(l.mods().haste_permille == 1000);
    REQUIRE(l.Arm("chu_stampede", 1) == rl::Loadout::Armed::ok);
    CHECK(l.mods().haste_permille == haste);
    CHECK(l.mods().MakePermille() == 650);
    CHECK(l.mods().Cooldown(10000) == 6500);
}

TEST_CASE("rogue link: Nayru's Ward is up its time every cooldown (Haste), ends on time even while held") {
    rl::Loadout l;
    REQUIRE(l.Arm("nayrus_ward", 1) == rl::Loadout::Armed::ok);
    auto o = l.Step(1000, {}, V(12, 12));
    REQUIRE(o.ward_up_ms);
    CHECK(*o.ward_up_ms == 2000);
    CHECK(l.WardOn());
    CHECK(l.WardUntil() == 3000);
    CHECK_FALSE(l.Step(2999, {}, V(12, 12)).ward_end);
    re::Hold menu;
    menu.menu = true;
    o = l.Step(3000, menu, V(12, 12));
    CHECK(o.ward_end);  // held: still down on time
    CHECK_FALSE(l.WardOn());
    CHECK_FALSE(l.Step(14999, {}, V(12, 12)).ward_up_ms);  // L1: every 14 s from the start
    CHECK_FALSE(l.Step(15000, menu, V(12, 12)).ward_up_ms);  // due but held: kept ready
    REQUIRE(l.Step(15100, {}, V(12, 12)).ward_up_ms);
    // Zora's Haste L5: 0.65 x 14 s.
    l.Arm("haste", 5);
    CHECK_FALSE(l.Step(15100 + 9099, {}, V(12, 12)).ward_up_ms);
    CHECK(l.Step(15100 + 9100, {}, V(12, 12)).ward_up_ms);
    // A scene swap: the ward ends, the timer starts again at a full cooldown.
    l.Rearm(30000);
    o = l.Step(30000, {}, V(12, 12));
    CHECK(o.ward_end);
    CHECK_FALSE(o.ward_up_ms);
    CHECK(l.Step(30000 + 9100, {}, V(12, 12)).ward_up_ms);
    // The dev command's off: a ward up ends at the next step; nothing left to do then.
    l.Disarm();
    CHECK(l.Busy());
    CHECK(l.Step(30000 + 9200, {}, V(12, 12)).ward_end);
    CHECK_FALSE(l.Busy());
}

TEST_CASE("rogue link: Fairy's Favor mends its quarters, waits at full life, says Healing_HP_Full when it fills") {
    rl::Loadout l;
    l.Arm("fairys_favor", 3);  // 2 quarters every 10 s
    auto o = l.Step(0, {}, V(12, 12));
    CHECK_FALSE(o.life);  // full: waits, timer kept ready
    o = l.Step(100, {}, V(8, 12));
    REQUIRE(o.life);
    CHECK(*o.life == 10);
    CHECK(Has(o, rl::kHealKey));
    CHECK_FALSE(l.Step(10099, {}, V(10, 12)).life);
    o = l.Step(10100, {}, V(11, 12));
    REQUIRE(o.life);
    CHECK(*o.life == 12);  // never past the most
    CHECK(Has(o, rl::kHealFullKey));
    re::Hold down;
    down.downed = true;
    CHECK_FALSE(l.Step(30000, down, V(0, 12)).life);  // downed: no heal (no revive by a fairy's light)
    CHECK_FALSE(l.Step(30000, {}, std::nullopt).life);  // no Life read: nothing
}

TEST_CASE("rogue link: Great Fairy's Gift at a wave: magic back, its looks, a short ward from level 3") {
    rl::Loadout l;
    l.Wave();
    CHECK(l.Step(0, {}, V(12, 12)).keys.empty());  // not owned: the wave is gone
    CHECK_FALSE(l.WavePending());
    l.Arm("great_fairys_gift", 3);  // 60 %, ward 1 s
    l.Wave();
    re::Hold event;
    event.event = true;
    CHECK(l.Step(10, event, V(12, 12, 10, 100)).keys.empty());  // held: waits
    CHECK(l.WavePending());
    auto o = l.Step(20, {}, V(12, 12, 10, 100));
    REQUIRE(o.mp);
    CHECK(*o.mp == 70);
    CHECK(Has(o, rl::kMagicFullKey));
    CHECK(o.keys.size() == 1);  // (its other key is drawn only in the fairy fountains' cutscenes)
    CHECK(Heard(o, rl::kMagicFullSound));
    CHECK(o.sounds.size() == 1);  // (its short ward is silent)
    REQUIRE(o.ward_up_ms);
    CHECK(*o.ward_up_ms == 1000);
    l.Wave();
    o = l.Step(30, {}, V(12, 12, 90, 100));
    CHECK(*o.mp == 100);  // capped at the most
    l.Wave();
    o = l.Step(40, {}, V(12, 12));  // no magic known: the looks only
    CHECK_FALSE(o.mp);
    CHECK(Has(o, rl::kMagicFullKey));
}

// design-rogue-core-p2-rows-0145 phase C: in an enemy form vitals keep mending Link's life (the form's Mirror shows
// it), a row on Link's own body (Nayru's Ward) rests with its timer kept, and no ward starts (one would take the form
// death's lethal loss).
TEST_CASE("rogue link phase C: in a form vitals fire, Nayru's Ward rests, no ward starts") {
    re::Hold form;
    form.in_form = true;
    rl::Loadout l;
    REQUIRE(l.Arm("nayrus_ward", 1) == rl::Loadout::Armed::ok);
    REQUIRE(l.Arm("fairys_favor", 3) == rl::Loadout::Armed::ok);
    auto o = l.Step(1000, form, V(8, 12));
    CHECK_FALSE(o.ward_up_ms);   // the ward rests
    REQUIRE(o.life);
    CHECK(*o.life == 10);        // the heal fires
    o = l.Step(1100, {}, V(10, 12));
    CHECK(o.ward_up_ms);         // back as Link: the ward was kept ready
    rl::Loadout g;
    g.Arm("great_fairys_gift", 3);  // 60 %, ward 1 s
    g.Wave();
    o = g.Step(20, form, V(12, 12, 10, 100));
    REQUIRE(o.mp);
    CHECK(*o.mp == 70);          // the gift's magic in a form
    CHECK_FALSE(o.ward_up_ms);   // its ward not
    rl::Loadout h;
    h.Arm("heart_vessel", 1);
    o = h.Step(0, form, V(12, 12));
    REQUIRE(o.max);
    CHECK(*o.max > 12);          // a vessel picked while formed is Link's at once
}

TEST_CASE("rogue link: Magic Font gives its percent every 2 s, never past the most, nothing with no magic") {
    rl::Loadout l;
    l.Arm("magic_font", 5);  // 6 %
    CHECK_FALSE(l.Step(0, {}, V(12, 12, 0, 50)).mp);  // counts from the pick
    CHECK_FALSE(l.Step(1999, {}, V(12, 12, 0, 50)).mp);
    auto o = l.Step(2000, {}, V(12, 12, 0, 50));
    REQUIRE(o.mp);
    CHECK(*o.mp == 3);  // 6 % of 50
    CHECK(Has(o, rl::kMagicKey));  // (each fill: the game's magic glow on our Link)
    l.Arm("magic_font", 1);  // 1 % of 50 is less than 1: at least 1
    o = l.Step(4000, {}, V(12, 12, 3, 50));
    CHECK(*o.mp == 4);
    CHECK_FALSE(l.Step(6000, {}, V(12, 12, 50, 50)).mp);  // full
    CHECK(l.Step(6001, {}, V(12, 12, 50, 50)).keys.empty());  // (no fill: no look)
    CHECK_FALSE(l.Step(8000, {}, V(12, 12, 0, 0)).mp);    // no magic (the run's kit: MPMax 0)
}

TEST_CASE("rogue link: Heart Vessel adds its hearts filled, follows the level, goes back on off, capped") {
    rl::Loadout l;
    l.Arm("heart_vessel", 1);
    re::Hold menu;
    menu.menu = true;
    CHECK_FALSE(l.Step(0, menu, V(5, 12)).max);  // the pick screen: waits
    auto o = l.Step(10, {}, V(5, 12));
    REQUIRE(o.max);
    CHECK(*o.max == 16);
    CHECK(*o.life == 16);  // filled on the pick
    CHECK(Has(o, rl::kHealFullKey));  // (the fill: the game's full-heal look)
    CHECK_FALSE(l.Step(20, {}, V(16, 16)).max);  // once
    l.Arm("heart_vessel", 3);  // +3 hearts in all: 2 more
    o = l.Step(30, {}, V(10, 16));
    CHECK(*o.max == 24);
    CHECK(*o.life == 24);
    l.Disarm();
    o = l.Step(40, {}, V(20, 24));
    CHECK(*o.max == 12);
    CHECK(o.keys.empty());  // (taken back: no look)
    CHECK(*o.life == 12);
    CHECK_FALSE(l.Busy());
    // Near the most: only what fits is added, and only that is taken back.
    rl::Loadout k;
    k.Arm("heart_vessel", 5);
    o = k.Step(0, {}, V(70, 72));
    CHECK(*o.max == rl::kMostQuarters);
    k.Disarm();
    o = k.Step(10, {}, V(80, 80));
    CHECK(*o.max == 72);
}

TEST_CASE("rogue link: Taken carries the parts of a point (Fortitude on quarter-heart hits)") {
    std::int32_t carry = 0;
    int total = 0;
    for (int i = 0; i < 100; ++i) {
        total += rl::Taken(1, 55, carry);
    }
    CHECK(total == 55);
    carry = 0;
    CHECK(rl::Taken(8, 100, carry) == 8);
    CHECK(rl::Taken(-4, 55, carry) == -4);  // a heal passes
    CHECK(rl::Taken(0, 55, carry) == 0);
    carry = 0;
    CHECK(rl::Taken(10, 62, carry) == 6);
    CHECK(carry == 20);
    CHECK(rl::Taken(10, 0, carry) == 0);  // a ward's 0
}

TEST_CASE("rogue link: a Bonus (Momentum) makes the picks' timers shorter, a ward's only to its floor") {
    rl::Loadout l;
    l.SetBonus(rl::Source::momentum, {.haste_permille = 850});
    CHECK(l.mods().Cooldown(1000) == 850);
    CHECK(l.mods().MakePermille() == 850);
    CHECK(l.mods().WardCooldown(1000) == 850);
    REQUIRE(l.Arm("haste", 5) == rl::Loadout::Armed::ok);  // 650
    CHECK(l.mods().Cooldown(10000) == 5520);
    CHECK(l.mods().WardCooldown(12000) == 7500);
    REQUIRE(l.Arm("bloom", 5) == rl::Loadout::Armed::ok);  // 850
    CHECK(l.mods().MakePermille() == 469);
    l.Disarm();
    CHECK(l.mods().Cooldown(1000) == 850);  // (not a row: it stays until it is set)
    l.SetBonus(rl::Source::momentum, {});
    CHECK(l.mods().Cooldown(1000) == 1000);
    // The ward's timer in the Step: up again after 14000 x 0.85.
    rl::Loadout w;
    w.SetBonus(rl::Source::momentum, {.haste_permille = 850});
    REQUIRE(w.Arm("nayrus_ward", 1) == rl::Loadout::Armed::ok);
    CHECK(w.Step(0, {}, V(12, 12)).ward_up_ms);
    CHECK_FALSE(w.Step(11899, {}, V(12, 12)).ward_up_ms);
    CHECK(w.Step(11900, {}, V(12, 12)).ward_up_ms);
}

TEST_CASE("rogue link: Bonuses multiply with the rows and each other, then the caps (design-trial-six-merge-0153)") {
    rl::Loadout l;
    l.SetBonus(rl::Source::momentum, {.haste_permille = 850});
    l.SetBonus(rl::Source::shrine, {.might_pct = 120, .fortitude_pct = 90, .haste_permille = 900, .stride_pct = 110,
                                    .vessel_quarters = 4});
    rl::Mods m = l.mods();
    CHECK(m.might_pct == 120);
    CHECK(m.fortitude_pct == 90);
    CHECK(m.haste_permille == 765);
    CHECK(m.stride_pct == 110);
    CHECK(m.vessel_quarters == 4);
    l.Arm("haste", 5);
    CHECK(l.mods().haste_permille == 500);  // 650 x 0.85 x 0.9 = 496
    l.Arm("might", 5);
    l.Arm("fortitude", 5);
    l.SetBonus(rl::Source::spare_a, {.might_pct = 150, .fortitude_pct = 50, .stride_pct = 200, .vessel_quarters = 20});
    m = l.mods();
    CHECK(m.might_pct == rl::kMightMostPct);
    CHECK(m.fortitude_pct == rl::kFortitudeLeastPct);
    CHECK(m.stride_pct == rl::kStrideMostPct);
    CHECK(m.vessel_quarters == rl::kBonusVesselMost);
    // Hearts of a Bonus alone: the Step is still asked for, adds them and takes them back.
    rl::Loadout h;
    CHECK_FALSE(h.Busy());
    h.SetBonus(rl::Source::shrine, {.vessel_quarters = 4});
    CHECK(h.Busy());
    CHECK(h.Step(0, {}, V(8, 12)).max == 16);
    h.SetBonus(rl::Source::shrine, {});
    CHECK(h.Busy());
    CHECK(h.Step(100, {}, V(16, 16)).max == 12);
    CHECK_FALSE(h.Busy());
    // No row's own number is past a cap (a row sets its number, rows never multiply), so a run with no Bonus plays as
    // before: read from the table, as mods() is capped already.
    int seen = 0;
    for (const ra::Row& r : ra::kRows) {
        const bool might = r.id == "might" || r.id == "iron_hide";
        const bool fortitude = r.id == "fortitude" || r.id == "iron_hide";
        const bool haste = r.id == "haste" || r.id == "blazing_stride" || r.id == "chu_stampede";
        if (!might && !fortitude && !haste && r.id != "bloom" && r.id != "swiftness") continue;
        ++seen;
        for (int level = 1; level <= r.max_level; ++level) {
            INFO(r.id);
            INFO(level);
            rl::Loadout one;
            REQUIRE(one.Arm(r.id, level) == rl::Loadout::Armed::ok);
            const rl::Mods n = one.mods();
            const std::uint32_t amount = ra::At(r, r.amount, level);
            if (might) CHECK(n.might_pct == ra::At(r, r.pct, level));
            if (fortitude) CHECK(n.fortitude_pct == amount);  // (iron_hide is at the cap: 40)
            if (haste) {
                CHECK(n.haste_permille == amount);
                CHECK(n.WardCooldown(1000) == amount);  // (nor under the wards' floor)
            }
            if (r.id == "bloom") CHECK(n.bloom_permille == amount);
            if (r.id == "swiftness") CHECK(n.stride_pct == amount);
        }
    }
    CHECK(seen == 8);
}

TEST_CASE("rogue link: the rows on Momentum give their numbers by level (design-trial-momentum-0153)") {
    rl::Loadout l;
    CHECK(l.mods().hit_levels == 0);
    CHECK(l.mods().full_stride_ms == 0);
    CHECK(l.mods().tumble_ms == 0);
    REQUIRE(l.Arm("sure_footing", 3) == rl::Loadout::Armed::ok);
    REQUIRE(l.Arm("full_stride", 2) == rl::Loadout::Armed::ok);
    REQUIRE(l.Arm("goron_tumble", 5) == rl::Loadout::Armed::ok);
    CHECK(l.mods().hit_levels == 2);
    CHECK(l.mods().full_stride_ms == 5000);
    CHECK(l.mods().tumble_ms == 1500);
    CHECK(l.mods().tumble_dm == 10);
}

TEST_CASE("rogue link: the Runner's make rows take Haste x Bloom (cooldown) and Bloom's count, under the cap") {
    re::Runner r;
    REQUIRE(r.Arm("bomb_bloom", 1) == re::Runner::Armed::ok);  // 5000 ms, 1 bomb
    r.Tune(765, 2);
    auto f = r.Step(0, {}, 0, 12);
    REQUIRE(f);
    CHECK(f->count == 3);
    CHECK_FALSE(r.Step(3824, {}, 0, 12));
    f = r.Step(3825, {}, 10, 12);
    REQUIRE(f);
    CHECK(f->count == 2);  // cut to the room under the cap
    r.Tune(0, 0);          // (0: as 1000)
    CHECK_FALSE(r.Step(3825 + 4999, {}, 0, 12));
    CHECK(r.Step(3825 + 5000, {}, 0, 12));
}

TEST_CASE("rogue link: Full Stride's one more actor a fire, never one more circling copy (design-trial-momentum-0153)") {
    re::Runner r;
    REQUIRE(r.Arm("bomb_bloom", 1) == re::Runner::Armed::ok);
    r.Tune(1000, 1, 1);
    auto f = r.Step(0, {}, 0, 12);
    REQUIRE(f);
    CHECK(f->count == 3);
    re::Runner o;
    REQUIRE(o.Arm("boomerang_orbit", 1) == re::Runner::Armed::ok);
    o.Tune(1000, 1, 1);
    f = o.Step(0, {}, 0, 12);
    REQUIRE(f);
    CHECK(f->count == 2);  // (Kokiri Bloom's only)
}

TEST_CASE("rogue link: /rogue wave") {
    const auto c = re::ParseCommand("/rogue wave");
    REQUIRE(c);
    CHECK(c->kind == re::Command::Kind::wave);
    CHECK(re::ParseCommand("/rogue wave 2")->kind == re::Command::Kind::bad);
    CHECK(re::Usage().find("nayrus_ward") != std::string::npos);
}

// ---- design-trial-cool-abilities-0152 P2 ----
TEST_CASE("rogue link P2: farores_step drops one hit a cooldown, then its ward and Farore's look") {
    rl::Loadout l;
    CHECK(l.Arm("storm_call", 1) == rl::Loadout::Armed::make);       // an area row is the Runner's
    CHECK(l.Arm("boomerang_orbit", 1) == rl::Loadout::Armed::make);
    REQUIRE(l.Arm("farores_step", 1) == rl::Loadout::Armed::ok);
    CHECK_FALSE(l.StepReady());
    auto o = l.Step(0, {}, V(12, 12));
    CHECK(l.StepReady());  // ready from its pick
    CHECK_FALSE(o.ward_up_ms);
    l.Stepped();  // the Life step dropped an enemy hit
    o = l.Step(100, {}, V(12, 12));
    REQUIRE(o.ward_up_ms);
    CHECK(*o.ward_up_ms == 1000);
    CHECK(Has(o, rl::kStepKey));
    CHECK_FALSE(l.StepReady());  // its 12 s from the dodge
    o = l.Step(100 + 11999, {}, V(12, 12));
    CHECK_FALSE(l.StepReady());
    o = l.Step(100 + 12000, {}, V(12, 12));
    CHECK(l.StepReady());
    // held (a menu) or in a form: no hit dropped
    rl::Hold menu;
    menu.menu = true;
    l.Step(20000, menu, V(12, 12));
    CHECK_FALSE(l.StepReady());
    rl::Hold form;
    form.in_form = true;
    l.Step(20001, form, V(12, 12));
    CHECK_FALSE(l.StepReady());
    l.Step(20002, {}, V(12, 12));
    CHECK(l.StepReady());
    // Haste shortens it; level 5's ward is 1.5 s
    rl::Loadout h;
    h.Arm("farores_step", 5);
    h.Arm("haste", 5);  // 650 thousandths
    h.Step(0, {}, V(12, 12));
    h.Stepped();
    o = h.Step(10, {}, V(12, 12));
    REQUIRE(o.ward_up_ms);
    CHECK(*o.ward_up_ms == 1500);
    h.Step(10 + 5199, {}, V(12, 12));
    CHECK_FALSE(h.StepReady());
    h.Step(10 + 5200, {}, V(12, 12));  // 8000 x 0.65
    CHECK(h.StepReady());
    h.Disarm("farores_step");
    CHECK_FALSE(h.StepReady());
}

TEST_CASE("rogue link P2: fairy_guardian's heal is the Link side's (its fairy the Runner's)") {
    rl::Loadout l;
    REQUIRE(l.Arm("fairy_guardian", 3) == rl::Loadout::Armed::ok);  // trial: the dev command's
    auto o = l.Step(0, {}, V(8, 12));
    REQUIRE(o.life);
    CHECK(*o.life == 10);  // 2 quarter hearts at level 3
    CHECK(Has(o, rl::kHealKey));
    o = l.Step(11999, {}, V(10, 12));
    CHECK_FALSE(o.life);  // its 12 s
    o = l.Step(12000, {}, V(10, 12));
    REQUIRE(o.life);
    CHECK(*o.life == 12);
    CHECK(Has(o, rl::kHealFullKey));
}

TEST_CASE("rogue link P2: one ready farores_step drops one hit, published again or not (fix-audit-low-0152)") {
    rl::StepGate g;
    CHECK_FALSE(g.Take());
    g.Publish(true);
    CHECK(g.Ready());
    CHECK(g.Take());
    g.Publish(true);  // the Loadout has not seen the hit yet: still ready there
    CHECK_FALSE(g.Ready());
    CHECK_FALSE(g.Take());
    g.Publish(false);
    CHECK(g.TakeUsed());  // the Step sees the hit, once
    CHECK_FALSE(g.TakeUsed());
    g.Publish(true);  // the cooldown passed
    CHECK(g.Take());
    CHECK(g.TakeUsed());
    g.Publish(true);
    g.Publish(false);  // the row went
    CHECK_FALSE(g.Take());
}

TEST_CASE("owner-trial-pick-while-downed-0152: Heart Vessel picked while downed fills once we are up") {
    rl::Loadout l;
    l.Arm("heart_vessel", 1);
    re::Hold down;
    down.downed = re::LinkDowned(false, 1);
    auto o = l.Step(0, down, V(1, 12));   // (down but not out: a downed Link's life is 1)
    CHECK_FALSE(o.max);
    CHECK_FALSE(o.life);
    o = l.Step(10, {}, V(4, 12));   // revived
    REQUIRE(o.max);
    CHECK(*o.max == 16);
    CHECK(*o.life == 16);
    l.Disarm();
    o = l.Step(20, down, V(1, 16));   // (the run over: taken back also while down)
    REQUIRE(o.max);
    CHECK(*o.max == 12);
}

TEST_CASE("fix-trial-perks-while-downed-0153: a downed Link gets no heal and no ward, at once again when up") {
    rl::Loadout l;
    l.Arm("fairys_favor", 1);
    l.Arm("nayrus_ward", 1);
    re::Hold down;
    down.downed = re::LinkDowned(false, 1);
    auto o = l.Step(100000, down, V(1, 12));
    CHECK_FALSE(o.life);
    CHECK_FALSE(o.ward_up_ms);
    CHECK(o.keys.empty());
    re::Hold up;
    up.downed = re::LinkDowned(true, 4);
    o = l.Step(100001, up, V(4, 12));  // the revive's frame
    CHECK(o.life);
    CHECK(o.ward_up_ms);
}

TEST_CASE("fix-trial-perks-while-downed-0153: hearts taken back while down take nothing else with them") {
    rl::Loadout l;
    l.Arm("heart_vessel", 1);
    l.Arm("fairys_favor", 1);
    REQUIRE(l.Step(0, {}, V(12, 12)).max);
    l.Disarm("heart_vessel");
    re::Hold down;
    down.downed = re::LinkDowned(false, 1);
    re::Hold menu = down;
    menu.menu = true;
    CHECK_FALSE(l.Step(100000, menu, V(1, 16)).max);  // a menu with it: all waits
    CHECK_FALSE(l.Step(100000, down, V(0, 16)).max);  // dead: all waits
    const auto o = l.Step(100000, down, V(1, 16));
    REQUIRE(o.max);
    CHECK(*o.max == 12);
    REQUIRE(o.life);
    CHECK(*o.life == 1);  // no heal
}

TEST_CASE("rogue link: the Magic kit's bonus gives magic back as Magic Font does, both together their sum") {
    CHECK(CoopRogueArsenal::Find("kit_magic")->cooldown_ms == CoopRogueArsenal::Find("magic_font")->cooldown_ms);
    rl::Loadout l;
    l.Arm("kit_magic", 2);
    CHECK(l.mods().font_pct == 3);
    CHECK(l.mods().font_every_ms == 2000);
    CHECK_FALSE(l.Step(0, {}, V(12, 12, 0, 240)).mp);
    const auto o = l.Step(2000, {}, V(12, 12, 0, 240));
    REQUIRE(o.mp);
    CHECK(*o.mp == 7);
    l.Arm("magic_font", 5);
    CHECK(l.mods().font_pct == 9);
    CHECK(l.mods().font_every_ms == 2000);
}

TEST_CASE("fix-trial-spawns-powers-0152: Nayru's Ward waits for the end of the party's pause, one that is up keeps its time") {
    re::Hold pick;
    pick.party = true;
    CHECK(pick.Any());
    CHECK_FALSE(pick.OnlyDowned());
    rl::Loadout l;
    REQUIRE(l.Arm("nayrus_ward", 1) == rl::Loadout::Armed::ok);
    CHECK_FALSE(l.Step(1000, pick, V(12, 12)).ward_up_ms);  // (before: up here, and down before the pause's end)
    CHECK_FALSE(l.Step(15000, pick, V(12, 12)).ward_up_ms);
    REQUIRE(l.Step(15100, {}, V(12, 12)).ward_up_ms);
    CHECK(l.WardUntil() == 17100);
    // A teammate picks while it is up: the 1.5 s it had left are there after the pause.
    CHECK_FALSE(l.Step(15600, {}, V(12, 12)).ward_moved);
    auto o = l.Step(20600, pick, V(12, 12));
    CHECK(o.ward_moved);
    CHECK_FALSE(o.ward_end);
    CHECK(l.WardUntil() == 22100);
    CHECK_FALSE(l.Step(22099, {}, V(12, 12)).ward_end);
    CHECK(l.Step(22100, {}, V(12, 12)).ward_end);
    // A scene swap in the pause still ends it.
    rl::Loadout r;
    REQUIRE(r.Arm("nayrus_ward", 1) == rl::Loadout::Armed::ok);
    REQUIRE(r.Step(1000, {}, V(12, 12)).ward_up_ms);
    r.Rearm(1100);
    CHECK(r.Step(1200, pick, V(12, 12)).ward_end);
}

TEST_CASE("trial powers P1b: Nayru's Ward has its cast look and sound once at its start and a sound at its end") {
    rl::Loadout l;
    REQUIRE(l.Arm("nayrus_ward", 1) == rl::Loadout::Armed::ok);
    // Picked in the party's pause: nothing before it ends, then the whole time.
    re::Hold pause;
    pause.party = true;
    for (std::uint64_t t = 1000; t <= 16000; t += 1000) {
        const auto held = l.Step(t, pause, V(12, 12));
        CHECK_FALSE(held.ward_up_ms);
        CHECK(held.sounds.empty());
    }
    auto o = l.Step(16100, {}, V(12, 12));
    REQUIRE(o.ward_up_ms);
    const std::uint32_t up = *o.ward_up_ms;
    CHECK(up == ra::At(*ra::Find("nayrus_ward"), ra::Find("nayrus_ward")->amount, 1));
    CHECK(std::count(o.keys.begin(), o.keys.end(), rl::kWardStartKey) == 1);
    CHECK(std::count(o.sounds.begin(), o.sounds.end(), rl::kWardStartSound) == 1);
    o = l.Step(16200, {}, V(12, 12));
    CHECK(o.keys.empty());
    CHECK(o.sounds.empty());
    o = l.Step(16100 + up, {}, V(12, 12));
    CHECK(o.ward_end);
    CHECK(Heard(o, rl::kWardEndSound));
    CHECK(l.Step(16200 + up, {}, V(12, 12)).sounds.empty());
    // A scene swap ends one with no sound.
    o = l.Step(60000, {}, V(12, 12));
    REQUIRE(o.ward_up_ms);
    l.Rearm(60100);
    o = l.Step(60100, {}, V(12, 12));
    CHECK(o.ward_end);
    CHECK(o.sounds.empty());
}

TEST_CASE("trial powers P1b: a combo's own ward sounds as Nayru's, a heal's and a dodge's have their own sound") {
    {
        rl::Loadout l;
        REQUIRE(l.Arm("goddess_wrath", 1) == rl::Loadout::Armed::ok);
        const auto o = l.Step(0, {}, V(12, 12));
        CHECK(Has(o, rl::kWardStartKey));
        CHECK(Has(o, "FaroreTrigger"));
        CHECK(Heard(o, rl::kWardStartSound));
        CHECK(Heard(l.Step(3000, {}, V(12, 12)), rl::kWardEndSound));
    }
    {
        rl::Loadout l;
        REQUIRE(l.Arm("farores_step", 1) == rl::Loadout::Armed::ok);
        (void)l.Step(0, {}, V(12, 12));
        l.Stepped();
        const auto o = l.Step(10, {}, V(12, 12));
        CHECK(Has(o, rl::kStepKey));
        CHECK_FALSE(Has(o, rl::kWardStartKey));
        CHECK(o.sounds == std::vector<std::string_view>{rl::kStepSound});
        CHECK(l.Step(1010, {}, V(12, 12)).sounds.empty());  // (that ward's end is silent)
    }
    {
        rl::Loadout l;
        REQUIRE(l.Arm("fairys_favor", 1) == rl::Loadout::Armed::ok);
        CHECK(l.Step(0, {}, V(4, 12)).sounds == std::vector<std::string_view>{rl::kHealSound});
    }
    {
        rl::Loadout l;
        REQUIRE(l.Arm("heart_vessel", 1) == rl::Loadout::Armed::ok);
        CHECK(l.Step(0, {}, V(12, 12)).sounds == std::vector<std::string_view>{rl::kHealFullSound});
    }
}

TEST_CASE("trial powers P1b: every started look is ended after 3 s, a sound after 1 s, a tune after 3 s") {
    CHECK(rl::LookLife("Coop_Power_Storm_Big") == 3000);
    CHECK(rl::LookLife("Coop_Power_FireFeet") == 1000);
    CHECK(rl::LookLife("Coop_Power_FireFeet_Big") == 1000);
    for (const char* key : {"Condition_ElectricShock", "Condition_Frozen", "RotationCut_ChargeFull", "JumpAttack",
                            "Guard_Player"}) {
        CHECK_MESSAGE(rl::SoundLife(key) == 1000, key);
    }
    for (const std::string_view key : {rl::kHealSound, rl::kHealFullSound, rl::kMagicFullSound, rl::kWardStartSound,
                                       rl::kWardEndSound, rl::kStepSound, std::string_view("DinFire_Shoot")}) {
        CHECK_MESSAGE(rl::SoundLife(key) == 3000, key);
    }
    rl::Handles<3> h;
    CHECK_FALSE(h.Any());
    CHECK_FALSE(h.Due(1'000'000));
    h.Started(h.Pick(), 100, 3000);
    h.Started(h.Pick(), 200, 1000);
    h.Started(h.Pick(), 300, 3000);
    CHECK_FALSE(h.Due(1199));
    CHECK(h.Due(1200) == 1u);
    CHECK(h.Pick() == 1);    // (all in use: the one nearest its end, still alive)
    CHECK(h.Alive(1));
    h.Killed(1);
    CHECK_FALSE(h.Alive(1));
    CHECK(h.Pick() == 1);
    CHECK_FALSE(h.Due(3099));
    CHECK(h.Due(3100) == 0u);
    h.Killed(0);
    CHECK(h.Due(3300) == 2u);
    h.Killed(2);
    CHECK_FALSE(h.Any());
}
