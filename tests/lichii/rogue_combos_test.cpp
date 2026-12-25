// Trial of Courage P2 (lichii/hook/coop_rogue_combos.h; design-rogue-arsenal appendix A3 / A4): the combo rows, their
// parts and rules, the Runner's ward gates and the Link side's combo rows.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "coop_cond_proofs.h"
#include "coop_rogue_arsenal.h"
#include "coop_rogue_combos.h"
#include "coop_rogue_effects.h"
#include "coop_rogue_effects_link.h"

namespace ra = CoopRogueArsenal;
namespace rc = CoopRogueCombos;
namespace re = CoopRogueEffects;
namespace rl = CoopRogueEffectsLink;

TEST_CASE("rogue combos: appendix A4 rows, partners at level 5, no pair twice, live only without an open N-line") {
    std::set<std::pair<std::string_view, std::string_view>> pairs;
    int combos = 0;
    for (const auto& r : ra::kRows) {
        if (r.kind != ra::Kind::combo) {
            continue;
        }
        CAPTURE(r.id);
        ++combos;
        const ra::Row* a = ra::Find(r.partner_a);
        const ra::Row* b = ra::Find(r.partner_b);
        REQUIRE(a != nullptr);
        REQUIRE(b != nullptr);
        CHECK(a->max_level == 5);
        CHECK(b->max_level == 5);
        CHECK(r.max_level == 1);
        const auto key = r.partner_a < r.partner_b ? std::pair{r.partner_a, r.partner_b} : std::pair{r.partner_b, r.partner_a};
        CHECK(pairs.insert(key).second);
        // a combo whose partner is still a trial row (N1 / N2) is a trial row itself
        CHECK(r.trial == (a->trial || b->trial));
        CHECK(r.live == !r.trial);
        if (r.block == ra::Block::make) {
            CHECK(rc::Count(r) == r.count[0]);
        }
    }
    CHECK(combos == 13);  // appendix A4's ten (shatter's partner: the granted ice arrow, a row of the table since a4)
                          // and design-trial-cool-abilities-0152 P3's three
    REQUIRE(ra::Find("shatter") != nullptr);
    CHECK(ra::Find("shatter")->live);   // (design-trial-cool-abilities-0152 P1: megaton_tremor live by the area carrier)
    for (const char* id : {"fairy_fountain", "embrace", "iron_hide"}) {
        CHECK(ra::Find(id)->live);
    }
    for (const char* id : {"magnet", "swiftness"}) {
        CHECK(ra::Find(id)->trial);  // N5 guesses: never offered
    }
}

TEST_CASE("rogue combos: shatter and its partner ice_arrow (build-rogue-arsenal-a4-0144)") {
    const ra::Row& ice = *ra::Find("ice_arrow");
    CHECK(ice.kind == ra::Kind::upgrade);
    CHECK(ice.block == ra::Block::scale);
    CHECK(ice.max_level == 5);
    CHECK(ice.ages == ra::Ages::adult);
    CHECK(ice.live);
    const ra::Row& sh = *ra::Find("shatter");
    CHECK(sh.partner_a == "megaton_tremor");
    CHECK(sh.partner_b == "ice_arrow");
    CHECK(sh.block == ra::Block::make);
    CHECK(sh.thing == "PlayerShockWave");
    CHECK(sh.frozen_pct == 400);   // appendix A4
    const ra::Row& tremor = *ra::Find("megaton_tremor");
    CHECK(sh.cooldown_ms[0] == tremor.cooldown_ms[4]);   // megaton_tremor L5's own tremor
    CHECK(sh.count[0] == tremor.count[4]);
    CHECK(sh.pct[0] == tremor.pct[4]);
    // the two rows were appended: every id before them is where it was (the levelup ids are the index + 1); the
    // item upgrade rows (design-rogue-item-upgrades-0144) came after them, so they are the last two before those
    std::size_t first_item = ra::kRows.size();
    for (std::size_t i = 0; i < ra::kRows.size(); ++i) {
        if (ra::kRows[i].kind == ra::Kind::item) {
            first_item = i;
            break;
        }
    }
    REQUIRE(first_item >= 2);
    CHECK(ra::kRows[first_item - 2].id == "ice_arrow");
    CHECK(ra::kRows[first_item - 1].id == "shatter");
    for (const auto& r : ra::kRows) {
        CAPTURE(r.id);
        CHECK((r.frozen_pct == 0 || r.id == "shatter" || r.id == "avalanche"));
    }
    // the Link side: ice_arrow's level is our own hits' percent on a frozen enemy
    rl::Loadout l;
    CHECK(l.mods().frost_pct == 100);
    REQUIRE(l.Arm("ice_arrow", 1) == rl::Loadout::Armed::ok);
    CHECK(l.mods().frost_pct == 110);
    REQUIRE(l.Arm("ice_arrow", 5) == rl::Loadout::Armed::ok);
    CHECK(l.mods().frost_pct == 175);
    CHECK(l.mods().might_pct == 100);
    CHECK(l.Arm("shatter", 1) == rl::Loadout::Armed::make);   // (its tremor is the Runner's)
}

TEST_CASE("rogue combos: the frozen read (InterruptFrozen in any action slot)") {
    CHECK(rc::kInterruptFrozen == 148);
    const std::array<std::int32_t, 5> calm{40, 0, 0, 0, 0};
    const std::array<std::int32_t, 5> frozen{40, 0, 148, 0, 0};
    const std::array<std::int32_t, 5> hit{134, 0, 0, 0, 0};
    CHECK(rc::FrozenSlot(calm) == -1);
    CHECK(rc::FrozenSlot(frozen) == 2);
    CHECK(rc::FrozenSlot(hit) == -1);
    CHECK(rc::FrozenSlot(std::span<const std::int32_t>{}) == -1);
    // cool-abilities P3: or the Frozen condition alone (our own freeze, a copy); another condition is not it
    CHECK(rc::Frozen(frozen, 0));
    CHECK(rc::Frozen(calm, 1u << CoopCondProofs::kFrozen));
    CHECK_FALSE(rc::Frozen(calm, 1u << CoopCondProofs::kStun));
    CHECK_FALSE(rc::Frozen(calm, 0));
}

// ---- design-trial-cool-abilities-0152 P3 ----

TEST_CASE("rogue combos P3: avalanche, thunderclap, blazing_stride: partners, the partners' level 5 numbers, live") {
    struct Want {
        const char* id;
        const char* a;
        const char* b;
        int cond;
    };
    for (const Want& w : {Want{"avalanche", "frost_nova", "bomb_bloom", 1},
                          Want{"thunderclap", "storm_call", "megaton_tremor", 6},
                          Want{"blazing_stride", "fire_trail", "haste", 0}}) {
        CAPTURE(w.id);
        const ra::Row* r = ra::Find(w.id);
        REQUIRE(r != nullptr);
        CHECK(r->kind == ra::Kind::combo);
        CHECK(r->block == ra::Block::area);
        CHECK(r->partner_a == w.a);
        CHECK(r->partner_b == w.b);
        CHECK(r->area_cond == w.cond);
        CHECK(r->live == CoopCondProofs::Live(w.cond));
        CHECK(ra::RowOk(*r));
        CHECK(rc::Ready(*r, 5, 5));
        CHECK_FALSE(rc::Ready(*r, 5, 4));
        // never less than the condition partner's level 5: its enemies, its reach, its timer, its look
        const ra::Row& a = *ra::Find(w.a);
        CHECK(r->count[0] >= a.count[4]);
        CHECK(r->radius_dm[0] >= a.radius_dm[4]);
        CHECK(r->cooldown_ms[0] <= a.cooldown_ms[4]);
        CHECK(r->look == a.look);
        const auto areas = rc::Areas(*r, 1);
        REQUIRE(areas.size() == 1);
        CHECK(areas[0].cond == w.cond);
        CHECK(areas[0].most == r->count[0]);
        CHECK(areas[0].radius_dm == r->radius_dm[0]);
        re::Runner run;
        CHECK(run.Arm(w.id, 1) == re::Runner::Armed::ok);
        CHECK(run.Wants(&ra::Row::frozen_pct) == (r->id == "avalanche"));
        CHECK(run.Wants(&ra::Row::stunned_pct) == (r->id == "thunderclap"));
    }
    const ra::Row& bloom = *ra::Find("bomb_bloom");
    const ra::Row& avalanche = *ra::Find("avalanche");
    CHECK(avalanche.cooldown_ms[0] == bloom.cooldown_ms[4]);
    CHECK(avalanche.pct[0] == bloom.pct[4]);
    CHECK(rc::Count(avalanche) == bloom.count[4]);
    CHECK(avalanche.frozen_pct == 400);
    const ra::Row& tremor = *ra::Find("megaton_tremor");
    const ra::Row& clap = *ra::Find("thunderclap");
    CHECK(clap.cooldown_ms[0] == tremor.cooldown_ms[4]);
    CHECK(clap.pct[0] == tremor.pct[4]);
    CHECK(clap.stunned_pct == 200);
    const ra::Row& stride = *ra::Find("blazing_stride");
    CHECK(stride.count[0] == 5);
    CHECK(stride.radius_dm[0] == 35);
    CHECK(stride.moving_only);
    CHECK(stride.look_gap_ms == 4000);
}

TEST_CASE("rogue combos P3: the condition first, then the blasts on the nearest enemies, cut to the room") {
    const re::Vec3 link{0.0f, 0.0f, 0.0f};
    std::vector<re::Vec3> foes;
    for (int k = 1; k <= 10; ++k) foes.push_back({0.0f, 0.0f, 0.5f * static_cast<float>(k)});
    const ra::Row& avalanche = *ra::Find("avalanche");
    const auto ice = rc::Orders(avalanche, link, 0.0f, foes, avalanche.count[0]);
    REQUIRE(ice.size() == 2);
    for (std::size_t k = 0; k < ice.size(); ++k) {
        CHECK(ice[k].thing == "Item_Bomb");
        CHECK(ice[k].set_off);
        CHECK(ice[k].order.target == static_cast<int>(k));
        CHECK(ice[k].order.delay_ms == 400);
    }
    const ra::Row& clap = *ra::Find("thunderclap");
    const auto rings = rc::Orders(clap, link, 0.0f, foes, clap.count[0]);
    REQUIRE(rings.size() == 6);
    for (std::size_t k = 0; k < rings.size(); ++k) {
        CHECK(rings[k].order.target == static_cast<int>(k % 3));
        CHECK(rings[k].order.delay_ms == (k < 3 ? 400 : 800));
    }
    CHECK(rc::Orders(clap, link, 0.0f, {foes[0]}, clap.count[0]).size() == 2);   // (one enemy takes both rings)
    CHECK(rc::Orders(clap, link, 0.0f, foes, 4).size() == 4);                    // (LiveCap's room)
    CHECK(rc::Orders(clap, link, 0.0f, {re::Vec3{0.0f, 0.0f, 9.0f}}, 6).empty());   // (none in reach)
    CHECK(rc::Orders(*ra::Find("blazing_stride"), link, 0.0f, foes, 5).empty());    // (the burn alone)
}

TEST_CASE("rogue combos P3: stunned_pct: a hit on a stunned enemy takes twice the row's percent, no other row's") {
    CHECK(rc::Stunned(1u << CoopCondProofs::kStun, 0.0f));
    CHECK(rc::Stunned(0, 0.4f));   // (a copy: its owner's blue look)
    CHECK_FALSE(rc::Stunned(1u << CoopCondProofs::kFrozen | 1u << CoopCondProofs::kBurning, 0.0f));
    re::Attribution a;
    constexpr std::uint64_t clap = 0x1000, plain = 0x2000, enemy = 0x30, link = 0x40;
    const ra::Row& row = *ra::Find("thunderclap");
    a.Made(clap, 1, row.pct[0], row.frozen_pct, row.stunned_pct);
    a.Made(plain, 2, 200, 400);
    auto j = a.Judge(enemy, clap, 2, link, false, false, true);
    CHECK(j.why == re::Judged::Why::enemy_hit);
    CHECK(j.stunned);
    CHECK_FALSE(j.shattered);
    CHECK(j.sum == 8);
    j = a.Judge(enemy, clap, 2, link, false, true, false);   // (frozen, not stunned)
    CHECK_FALSE(j.stunned);
    CHECK(j.sum == 4);
    j = a.Judge(enemy, plain, 2, link, false, false, true);  // (a row without the rule)
    CHECK_FALSE(j.stunned);
    CHECK(j.sum == 4);
    j = a.Judge(link, clap, 2, link, false, false, true);    // (our own Link: dropped as ever)
    CHECK(j.sum == 0);
    ra::Row bad = *ra::Find("storm_call");
    bad.stunned_pct = 200;   // (nothing made: no hit for the rule)
    CHECK_FALSE(ra::RowOk(bad));
}

TEST_CASE("rogue combos: a shatter tremor's hit on a frozen enemy takes 400 %, else its own") {
    re::Attribution a;
    constexpr std::uint64_t tremor = 0x1000, plain = 0x2000, enemy = 0x30, link = 0x40;
    a.Made(tremor, 1, 200, 400);
    a.Made(plain, 2, 200);
    auto j = a.Judge(enemy, tremor, 10, link, false, true);
    CHECK(j.why == re::Judged::Why::enemy_hit);
    CHECK(j.shattered);
    CHECK(j.sum == 40);
    j = a.Judge(enemy, tremor, 10, link, false, false);
    CHECK_FALSE(j.shattered);
    CHECK(j.sum == 20);
    j = a.Judge(enemy, plain, 10, link, false, true);   // (a row without the rule: frozen or not, its pct)
    CHECK_FALSE(j.shattered);
    CHECK(j.sum == 20);
    j = a.Judge(link, tremor, 10, link, false, true);   // (our own Link: dropped as ever)
    CHECK(j.why == re::Judged::Why::self_dropped);
    CHECK(j.sum == 0);
}

TEST_CASE("rogue combos: Ready at both partners' max level only") {
    CHECK(rc::Ready(5, 5, 3, 3));
    CHECK_FALSE(rc::Ready(5, 5, 2, 3));
    CHECK_FALSE(rc::Ready(0, 0, 0, 0));
    CHECK(rc::Ready(*ra::Find("shatter"), 5, 5));
    CHECK_FALSE(rc::Ready(*ra::Find("shatter"), 5, 4));
    const ra::Row& roar = *ra::Find("mountain_roar");
    CHECK(rc::Ready(roar, 5, 5));
    CHECK_FALSE(rc::Ready(roar, 5, 4));
    CHECK_FALSE(rc::Ready(roar, 1, 5));
    CHECK_FALSE(rc::Ready(*ra::Find("bomb_bloom"), 5, 5));
}

TEST_CASE("rogue combos: mountain_roar is a tremor then six blasts round the ring, cut to the room under the cap") {
    // design-trial-cool-abilities-0152 P1: the tremor part goes through its carrier: a set-off bomb on each enemy
    // within 4 m (at most 3), none with no enemy in reach; the six ring blasts as before.
    const ra::Row& roar = *ra::Find("mountain_roar");
    const re::Vec3 link{10.0f, 0.0f, 20.0f};
    const auto all = rc::Orders(roar, link, 0.0f, {}, 99);
    REQUIRE(all.size() == 6);
    for (std::size_t k = 0; k < all.size(); ++k) {
        CAPTURE(k);
        CHECK(all[k].thing == "Item_Bomb");
        CHECK(all[k].set_off);
        CHECK(all[k].order.delay_ms == 150 * (k + 1));
        CHECK(std::hypot(all[k].order.at[0] - link[0], all[k].order.at[2] - link[2]) == doctest::Approx(2.0f).epsilon(0.05));
    }
    const std::vector<re::Vec3> foes{{10.0f, 0.0f, 23.0f}};   // (3 m ahead)
    const auto with = rc::Orders(roar, link, 0.0f, foes, 99);
    REQUIRE(with.size() == 7);
    CHECK(with[0].thing == "Item_Bomb");
    CHECK(with[0].set_off);
    CHECK(with[0].order.at == foes[0]);
    CHECK(with[0].order.target == 0);
    CHECK(with[0].order.delay_ms == 0);
    const auto cut = rc::Orders(roar, link, 0.0f, foes, 3);
    REQUIRE(cut.size() == 3);
    CHECK(cut[0].order.at == foes[0]);
    CHECK(cut[2].order.delay_ms == 300);
}

TEST_CASE("rogue combos: a pot's Deku flash makes its nuts 1 m over the enemies in reach, so they fall and land") {
    const ra::Row& flash = *ra::Find("power_flash");
    const std::vector<re::Vec3> foes{{0.0f, 2.0f, 3.0f}, {20.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 40.0f}};
    const auto nuts = rc::Orders(flash, {0.0f, 0.0f, 0.0f}, 0.0f, foes, 9);
    REQUIRE(nuts.size() == 2);   // (the third is out of reach)
    for (const auto& n : nuts) {
        CHECK(n.thing == "Item_DekuNut");
        CHECK_FALSE(n.set_off);
        CHECK(n.order.at[1] == doctest::Approx(foes[static_cast<std::size_t>(n.order.target)][1] + 1.0f));
    }
}

TEST_CASE("rogue combos: sunburst's dome follows its flash, forest_ambush's blasts land on the nuts' spots") {
    const re::Vec3 link{0.0f, 5.0f, 0.0f};
    const auto sun = rc::Orders(*ra::Find("sunburst"), link, 0.0f, {}, 99);
    REQUIRE(sun.size() == 1);   // (P1: the dome is carried as the burn on the area, CoopRogueCombos::Areas)
    CHECK(sun[0].thing == "Item_DekuNut");
    CHECK(sun[0].order.at[1] == doctest::Approx(6.0f));  // made 1 m up, lands on Link's spot
    const auto ambush = rc::Orders(*ra::Find("forest_ambush"), link, 0.0f, {}, 99);
    REQUIRE(ambush.size() == 10);
    for (std::size_t k = 0; k < 5; ++k) {
        CAPTURE(k);
        CHECK(ambush[k].thing == "Item_DekuNut");
        CHECK(ambush[k + 5].thing == "Item_Bomb");
        CHECK(ambush[k + 5].set_off);
        CHECK(ambush[k + 5].order.delay_ms == 700);
        CHECK(ambush[k + 5].order.at[0] == doctest::Approx(ambush[k].order.at[0]));
        CHECK(ambush[k + 5].order.at[2] == doctest::Approx(ambush[k].order.at[2]));
    }
    // a combo with no parts is its own one part (the fire's count, as the Runner gives it)
    const auto chus = rc::Orders(*ra::Find("chu_stampede"), link, 0.0f, {re::Vec3{0.0f, 5.0f, 6.0f}}, 5);
    REQUIRE(chus.size() == 5);
    for (const auto& o : chus) {
        CHECK(o.thing == "Item_Bombchu");
        CHECK_FALSE(o.set_off);
    }
}

TEST_CASE("rogue combos: embrace, iron_hide, magnet and swiftness rules") {
    CHECK_FALSE(rc::Embrace(20, 5).saved);
    CHECK(rc::Embrace(20, 5).took == 5);
    CHECK(rc::Embrace(20, 20).saved);
    CHECK(rc::Embrace(20, 20).took == 8);   // left at 3 hearts
    CHECK(rc::Embrace(8, 30).took == 0);    // at or below 3 hearts: the blow is dropped (the fill follows)
    CHECK_FALSE(rc::Embrace(0, 4).saved);   // (already down)
    CHECK_FALSE(rc::IronDrops(9, 10));
    CHECK(rc::IronDrops(10, 10));
    CHECK(rc::IronDrops(20, 10));
    CHECK_FALSE(rc::IronDrops(10, 0));
    const re::Vec3 link{0.0f, 0.0f, 0.0f};
    const auto pulled = rc::Pull(re::Vec3{3.0f, 0.0f, 0.0f}, link, 4.5f);
    REQUIRE(pulled);
    CHECK((*pulled)[0] == doctest::Approx(3.0f - rc::kMagnetStepM));
    CHECK_FALSE(rc::Pull(re::Vec3{5.0f, 0.0f, 0.0f}, link, 4.5f));   // out of reach
    CHECK_FALSE(rc::Pull(re::Vec3{0.2f, 0.0f, 0.0f}, link, 4.5f));   // at his feet: the game's pickup
    const auto last = rc::Pull(re::Vec3{0.4f, 0.0f, 0.0f}, link, 4.5f);
    REQUIRE(last);
    CHECK((*last)[0] == doctest::Approx(rc::kMagnetNearM));          // never past his feet
    const auto extra = rc::Stride(re::Vec3{0.0f, 0.0f, 0.0f}, re::Vec3{0.1f, 0.3f, 0.0f}, 125);
    CHECK(extra[0] == doctest::Approx(0.025f));
    CHECK(extra[1] == 0.0f);
    CHECK(rc::Stride(link, link, 125)[0] == 0.0f);                              // standing
    CHECK(rc::Stride(link, re::Vec3{2.0f, 0.0f, 0.0f}, 125)[0] == 0.0f);        // a warp or a load
    CHECK(rc::Stride(link, re::Vec3{0.1f, 0.0f, 0.0f}, 100)[0] == 0.0f);
}

TEST_CASE("rogue combos: the Runner's ward gates (goddess_wrath while up, ward_breaker on a poke)") {
    re::Runner r;
    REQUIRE(r.Arm("goddess_wrath", 1) == re::Runner::Armed::ok);
    CHECK_FALSE(r.Step(0, {}, 0, 12));
    r.SetWard(true);
    auto f = r.Step(0, {}, 0, 12);
    REQUIRE(f);
    CHECK(f->row->id == "goddess_wrath");
    CHECK_FALSE(r.Step(1499, {}, 0, 12));
    CHECK(r.Step(1500, {}, 0, 12));
    r.Disarm();
    REQUIRE(r.Arm("ward_breaker", 1) == re::Runner::Armed::ok);
    CHECK_FALSE(r.Step(0, {}, 0, 12));   // no hit taken yet
    r.Poke();
    f = r.Step(0, {}, 0, 12);
    REQUIRE(f);
    CHECK(f->row->id == "ward_breaker");
    CHECK_FALSE(r.Step(10, {}, 0, 12));  // one poke, one tremor
    r.Poke();
    CHECK_FALSE(r.Step(399, {}, 0, 12)); // the least gap; the poke is kept
    CHECK(r.Step(400, {}, 0, 12));
}

TEST_CASE("rogue combos: the Link side's combo rows") {
    rl::Vitals v;
    v.life = 20;
    v.max = 40;
    SUBCASE("fairy_fountain: a quarter every 4 s, a 0.5 s ward with each heal") {
        rl::Loadout l;
        REQUIRE(l.Arm("fairy_fountain", 1) == rl::Loadout::Armed::ok);
        auto o = l.Step(0, {}, v);
        REQUIRE(o.life);
        CHECK(*o.life == 21);
        REQUIRE(o.ward_up_ms);
        CHECK(*o.ward_up_ms == 500);
        v.life = 21;
        CHECK_FALSE(l.Step(3999, {}, v).life);
        CHECK(l.Step(4000, {}, v).life);
    }
    SUBCASE("embrace: ready once a wave, a turned blow brings a 3 s ward, the full-heal look and 3 hearts") {
        rl::Loadout l;
        REQUIRE(l.Arm("embrace", 1) == rl::Loadout::Armed::ok);
        CHECK(l.TakeEmbraceReady());
        CHECK_FALSE(l.TakeEmbraceReady());
        CHECK(l.mods().embrace);
        CHECK(l.mods().vessel_quarters == 24);  // the Heart Vessel's hearts stay
        (void)l.Step(0, {}, v);                 // (the vessel's hearts put in force)
        l.Embraced();
        v.life = 0;
        const auto o = l.Step(10, {}, v);
        REQUIRE(o.ward_up_ms);
        CHECK(*o.ward_up_ms == 3000);
        REQUIRE(o.life);
        CHECK(*o.life == rc::kEmbraceQuarters);
        CHECK(std::find(o.keys.begin(), o.keys.end(), rl::kHealFullKey) != o.keys.end());
        CHECK_FALSE(l.TakeEmbraceReady());
        l.Wave();
        (void)l.Step(20, {}, v);
        CHECK(l.TakeEmbraceReady());
    }
    SUBCASE("iron_hide: Might and Fortitude in one, every 10th hit") {
        rl::Loadout l;
        REQUIRE(l.Arm("iron_hide", 1) == rl::Loadout::Armed::ok);
        const auto m = l.mods();
        CHECK(m.might_pct == 230);
        CHECK(m.fortitude_pct == 40);
        CHECK(m.iron_every == 10);
    }
    SUBCASE("a make combo's own ward is the Link side's, with its looks, plain make rows are not") {
        rl::Loadout l;
        CHECK(l.Arm("mountain_roar", 1) == rl::Loadout::Armed::make);
        REQUIRE(l.Arm("goddess_wrath", 1) == rl::Loadout::Armed::ok);
        const auto o = l.Step(0, {}, v);
        REQUIRE(o.ward_up_ms);
        CHECK(*o.ward_up_ms == 3000);
        CHECK(std::find(o.keys.begin(), o.keys.end(), "NayruTrigger") != o.keys.end());
        CHECK(std::find(o.keys.begin(), o.keys.end(), "FaroreTrigger") != o.keys.end());
        CHECK_FALSE(l.Step(11999, {}, v).ward_up_ms);
        CHECK(l.Step(12000, {}, v).ward_up_ms);
    }
    SUBCASE("magnet and swiftness (trial guesses) arm by the dev command, Disarm(id) takes one row") {
        rl::Loadout l;
        REQUIRE(l.Arm("magnet", 2) == rl::Loadout::Armed::ok);
        REQUIRE(l.Arm("swiftness", 5) == rl::Loadout::Armed::ok);
        CHECK(l.mods().magnet_dm == 45);
        CHECK(l.mods().stride_pct == 125);
        l.Disarm("magnet");
        CHECK(l.Level("magnet") == 0);
        CHECK(l.Level("swiftness") == 5);
        CHECK(l.mods().magnet_dm == 0);
    }
}
