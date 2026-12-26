// Tests for the Trial of Courage arsenal table (lichii/hook/coop_rogue_arsenal.h): the table's own rules,
// lookups and levels (design-rogue-arsenal appendix A1 / A2, phase P0a: one live row).
#include <doctest/doctest.h>

#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "coop_rogue_arsenal.h"
#include "coop_rogue_combos.h"
#include "coop_rogue_items.h"
#include "coop_rogue_level.h"

namespace ra = CoopRogueArsenal;

namespace {
// design-trial-cool-abilities-0152 P2: the new rows, appended after the item rows (no id above moves).
constexpr std::string_view kCoolP2[]{"storm_call",  "frost_nova",      "fire_trail",    "spin_tempest",
                                     "farores_step", "boomerang_orbit", "fairy_guardian",
                                     // P3's combos
                                     "avalanche", "thunderclap", "blazing_stride",
                                     // design-trial-momentum-0153 P2
                                     "goron_tumble", "full_stride", "sure_footing"};
// design-trial-six-merge-0153: the stubs, last, in the merge's one order.
constexpr std::string_view kSixMerge[]{"kit_sword", "kit_seeds",  "kit_arrows",  "kit_bombs",  "kit_stick",
                                       "kit_hammer", "kit_magic", "power_flash", "power_ember"};
bool IsCoolP2(std::string_view id) {
    for (const std::string_view c : kCoolP2) {
        if (c == id) return true;
    }
    return false;
}
}  // namespace

TEST_CASE("rogue arsenal: the table keeps its rules, and P0a has bomb_bloom live") {
    CHECK(ra::TableOk());
    const ra::Row* bloom = ra::Find("bomb_bloom");
    REQUIRE(bloom != nullptr);
    CHECK(bloom->live);
    CHECK(bloom->block == ra::Block::make);
    CHECK(bloom->thing == "Item_Bomb");
    CHECK(bloom->set_off);
    CHECK(bloom->ages == ra::Ages::both);
    CHECK(ra::Find("nope") == nullptr);
    CHECK(ra::Find("") == nullptr);
}

TEST_CASE("rogue arsenal: levels clamp to the row's own, values by level") {
    const ra::Row& r = *ra::Find("bomb_bloom");
    CHECK(ra::ClampLevel(r, 0) == 1);
    CHECK(ra::ClampLevel(r, -3) == 1);
    CHECK(ra::ClampLevel(r, 3) == 3);
    CHECK(ra::ClampLevel(r, 9) == ra::kMaxLevel);
    // balance sheet (appendix A5): 5.0/1/150, 4.75/1/200, 4.25/1/250, 3.75/2/150, 3.5/2/200
    CHECK(ra::At(r, r.cooldown_ms, 1) == 5000);
    CHECK(ra::At(r, r.cooldown_ms, 5) == 3500);
    CHECK(ra::At(r, r.count, 1) == 1);
    CHECK(ra::At(r, r.count, 3) == 1);
    CHECK(ra::At(r, r.count, 4) == 2);
    CHECK(ra::At(r, r.count, 5) == 2);
    CHECK(ra::At(r, r.pct, 1) == 150);
    CHECK(ra::At(r, r.pct, 4) == 150);
    CHECK(ra::At(r, r.pct, 7) == 200);
}

TEST_CASE("rogue arsenal: RowOk refuses broken rows") {
    ra::Row good = *ra::Find("bomb_bloom");
    CHECK(ra::RowOk(good));
    ra::Row r = good;
    r.id = "";
    CHECK_FALSE(ra::RowOk(r));
    r = good;
    r.thing = "";
    CHECK_FALSE(ra::RowOk(r));  // a make row names its actor
    r = good;
    r.cooldown_ms[2] = 6000;
    CHECK_FALSE(ra::RowOk(r));  // a cooldown never grows with the level
    r = good;
    r.count[4] = 0;
    CHECK_FALSE(ra::RowOk(r));
    r = good;
    r.pct[1] = 90;
    CHECK_FALSE(ra::RowOk(r));  // same count, smaller percent: the fire shrinks
    r = good;
    r.pct[3] = 120;  // L3 1 x 250 -> L4 2 x 120: the fire shrinks though each bomb is more
    CHECK_FALSE(ra::RowOk(r));
    r = good;
    r.pct[3] = 125;  // 2 x 125 == 1 x 250: a level whose count rises may cut each bomb's percent
    CHECK(ra::RowOk(r));
    r = good;
    r.max_level = 0;
    CHECK_FALSE(ra::RowOk(r));
    r = good;
    r.kind = ra::Kind::combo;
    r.max_level = 1;
    r.partner_a = "bomb_bloom";
    r.partner_b = "missing";
    CHECK_FALSE(ra::RowOk(r));  // a combo's partners are in the table
    r.partner_b = "bomb_bloom";
    CHECK(ra::RowOk(r));
}

TEST_CASE("rogue arsenal: P0b's make rows are live by the area carrier (design-trial-cool-abilities-0152 P1), appendix A2 / sheet values") {
    struct Want {
        const char* id;
        const char* thing;
        ra::Aim aim;
        std::uint32_t cd1, cd5, n1, n5, p1, p5, lift, stagger;
    };
    for (const Want w : {Want{"megaton_tremor", "PlayerShockWave", ra::Aim::at_link, 4000, 2400, 1, 2, 100, 200, 0, 400},
                         Want{"dins_ember", "ExpandFireField", ra::Aim::at_link, 9000, 5500, 1, 1, 67, 133, 0, 0},  // sheet
                         Want{"nut_burst", "Item_DekuNut", ra::Aim::ring, 7000, 5000, 1, 5, 100, 100, 10, 0},
                         Want{"chu_pack", "Item_Bombchu", ra::Aim::toward_foe, 8000, 5000, 1, 3, 300, 200, 0, 0}}) {  // sheet
        CAPTURE(w.id);
        const ra::Row* r = ra::Find(w.id);
        REQUIRE(r != nullptr);
        CHECK_FALSE(r->trial);   // (P1: rewritten from "trial": the carrier makes what the game drives, F2-F5)
        CHECK(r->live);
        CHECK_FALSE(r->set_off);  // the table keeps the row's own actor; the carrier sets off what it carries
        CHECK(r->block == ra::Block::make);
        CHECK(r->thing == w.thing);
        CHECK(r->aim == w.aim);
        CHECK(ra::At(*r, r->cooldown_ms, 1) == w.cd1);
        CHECK(ra::At(*r, r->cooldown_ms, 5) == w.cd5);
        CHECK(ra::At(*r, r->count, 1) == w.n1);
        CHECK(ra::At(*r, r->count, 5) == w.n5);
        CHECK(ra::At(*r, r->pct, 1) == w.p1);
        CHECK(ra::At(*r, r->pct, 5) == w.p5);
        CHECK(r->lift_dm == w.lift);
        CHECK(r->stagger_ms == w.stagger);
    }
    const ra::Row& bloom = *ra::Find("bomb_bloom");
    CHECK(bloom.aim == ra::Aim::at_foe);  // P0a's row unchanged
    CHECK_FALSE(bloom.trial);
    CHECK(bloom.lift_dm == 0);
    CHECK(bloom.stagger_ms == 0);
    ra::Row both = bloom;
    both.trial = true;
    CHECK_FALSE(ra::RowOk(both));  // never live and trial at once
}

TEST_CASE("rogue arsenal: item rows (design-rogue-item-upgrades-0144 appendix A2) appended last, live as their proof") {
    // The levelup ids are the index + 1: the last row before them keeps its place.
    REQUIRE(ra::Find("shatter") != nullptr);
    const auto at = [](std::string_view id) {
        for (std::size_t i = 0; i < ra::kRows.size(); ++i) {
            if (ra::kRows[i].id == id) return i;
        }
        return ra::kRows.size();
    };
    CHECK(at("shatter") == 26);
    CHECK(at("razor_boomerang") == 27);
    std::size_t items = 0;
    for (std::size_t i = 0; i < ra::kRows.size(); ++i) {
        const ra::Row& r = ra::kRows[i];
        if (r.kind != ra::Kind::item) {
            CHECK(r.item == ra::Item::none);
            CHECK(r.on_hit.block == ra::HitBlock::none);
            // (no item row before a row of another kind, but the cool-abilities P2 rows APPENDED after them)
            CHECK((items == 0 || IsCoolP2(r.id) || i + std::size(kSixMerge) >= ra::kRows.size()));
            continue;
        }
        INFO(r.id);
        if (r.kit != 0) continue;   // (a kit's bonus row: its own test below)
        ++items;
        CHECK((r.max_level == 3 || (r.item == ra::Item::effect && r.max_level == 2)));   // (W2: Big Bloom & co: 2)
        CHECK(r.live != r.trial);
    }
    CHECK(items == 50);   // design-rogue-weapon-upgrades-0144 W1a: + 11 weapon rows; W2: + 5 effect rows; W3: + 7
    // P1a's live rows: the scale and make blocks (no open proof); every cond row is a trial row (U10 / U1 / U2).
    for (const std::string_view id :
         {"razor_boomerang", "keen_arrows", "bomb_arrows", "blast_seeds", "twin_blast", "spin_burst", "heavy_hammer"}) {
        INFO(id);
        REQUIRE(ra::Find(id) != nullptr);
        CHECK(ra::Find(id)->live);
        CHECK(ra::Find(id)->on_hit.block != ra::HitBlock::cond);
    }
    // P2 / P3: a cond row is live exactly when its type's proof passed (coop_cond_proofs.h); one that also waits on
    // U2 (P4: hook, nut, shield, Nayru's Love) stays trial whatever the type.
    for (const ra::Row& r : ra::kRows) {
        if (r.on_hit.block == ra::HitBlock::cond) {
            INFO(r.id);
            const bool u2 = r.proof.find("U2") != std::string_view::npos;
            CHECK(r.live == ((!u2 || CoopCondProofs::kZeroTakeLive) && ra::CondLive(r.on_hit.cond_type) &&
                             (r.of.empty() || ra::Find(r.of)->live)));
            CHECK(r.trial == !r.live);
        }
    }
    for (const std::string_view id : {"frost_boomerang", "frost_arrows", "frost_seeds", "frost_bombs", "frost_blade",
                                      "frost_hammer"}) {
        INFO(id);
        CHECK(ra::Find(id)->live == CoopCondProofs::Live(CoopCondProofs::kFrozen));
    }
    // design-rogue-weapon-upgrades-0144 W3: the seven element rows, each on its type's switch, one element per family.
    struct W3 {
        std::string_view id;
        ra::Item item;
        ra::Element element;
        int type;
        std::uint32_t l1, l3;
    };
    for (const W3& w : {W3{"flame_hammer", ra::Item::hammer, ra::Element::flame, 0, 40, 100},
                        W3{"storm_hammer", ra::Item::hammer, ra::Element::storm, 6, 40, 100},
                        W3{"frost_stick", ra::Item::stick, ra::Element::frost, 1, 20, 50},
                        W3{"storm_arrows", ra::Item::bow, ra::Element::storm, 6, 20, 50},
                        W3{"storm_seeds", ra::Item::slingshot, ra::Element::storm, 6, 20, 50},
                        W3{"frost_bloom", ra::Item::effect, ra::Element::frost, 1, 30, 70},
                        W3{"flame_bloom", ra::Item::effect, ra::Element::flame, 0, 30, 70}}) {
        INFO(w.id);
        const ra::Row* r = ra::Find(w.id);
        REQUIRE(r != nullptr);
        CHECK(r->item == w.item);
        CHECK(r->element == w.element);
        CHECK(r->on_hit.block == ra::HitBlock::cond);
        CHECK(r->on_hit.cond_type == w.type);
        CHECK(ra::At(*r, r->on_hit.chance, 1) == w.l1);
        CHECK(ra::At(*r, r->on_hit.chance, 3) == w.l3);
        CHECK(r->live == CoopCondProofs::Live(w.type));
        CHECK(r->of == (w.item == ra::Item::effect ? "bomb_bloom" : ""));
    }
    const ra::Row& razor = *ra::Find("razor_boomerang");
    CHECK(razor.item == ra::Item::boomerang);
    CHECK(razor.ages == ra::Ages::child);
    CHECK(ra::At(razor, razor.on_hit.pct, 1) == 250);
    CHECK(ra::At(razor, razor.on_hit.pct, 3) == 600);
    CHECK(ra::At(razor, razor.on_hit.pct, 5) == 600);  // (clamped to its 3 levels)
    const ra::Row& arrows = *ra::Find("bomb_arrows");
    CHECK(arrows.on_hit.thing == "Item_Bomb");
    CHECK(arrows.on_hit.set_off);
    CHECK(ra::At(arrows, arrows.on_hit.chance, 2) == 67);
    const ra::Row& twin = *ra::Find("twin_blast");
    CHECK(ra::At(twin, twin.on_hit.count, 3) == 3);
    CHECK(twin.on_hit.ring_dm == 20);
    CHECK(twin.on_hit.delay_ms == 500);
    CHECK(ra::Find("spin_burst")->on_hit.spin_only);
    CHECK(ra::Find("frost_boomerang")->on_hit.cond_type == 1);
    CHECK(ra::Find("flame_blade")->on_hit.cond_type == 0);
    CHECK(ra::Find("storm_hook")->on_hit.cond_type == 6);
    // design-rogue-conditions-0144: no row asks for ElectricShock (2: no enemy takes it); every storm row asks for the
    // game's stun (6) and is live by its proof (thunder_nut / storm_hook stay trial on U2).
    for (const ra::Row& r : ra::kRows) {
        INFO(r.id);
        CHECK(r.on_hit.cond_type != 2);
        if (r.element == ra::Element::storm && r.on_hit.block == ra::HitBlock::cond) {
            CHECK(r.on_hit.cond_type == CoopCondProofs::kStun);
            CHECK(r.caption.find("shock") == std::string_view::npos);
        }
    }
    CHECK(ra::Find("thunder_nut")->trial);
    // design-rogue-stun-burn-0145 S1: PROOF COND6 passed: the storm rows are live (offered), thunder_nut stays trial.
    CHECK(CoopCondProofs::kStunLive);
    for (const char* id : {"storm_boomerang", "storm_blade", "storm_hammer", "storm_arrows", "storm_seeds"}) {
        INFO(id);
        CHECK(ra::Find(id)->live);
        CHECK_FALSE(ra::Find(id)->trial);
        CHECK(ra::Find(id)->caption.find("stun") != std::string_view::npos);
    }
    CHECK_FALSE(ra::Find("thunder_nut")->live);
    CHECK_FALSE(ra::Find("storm_hook")->live);
    CHECK(ra::Find("frost_stick")->caption.find("or stun") != std::string_view::npos);   // frost's fallback said
    CHECK(ra::Find("frost_guard")->on_hit.on_attacker);
    CHECK(ra::Find("storm_blade")->element == ra::Element::storm);
    CHECK(ra::Find("blast_hook")->on_hit.cooldown_ms[2] == 2000);
}

TEST_CASE("rogue arsenal: RowOk refuses broken item rows") {
    ra::Row r = *ra::Find("razor_boomerang");
    CHECK(ra::RowOk(r));
    ra::Row bad = r;
    bad.item = ra::Item::none;
    CHECK_FALSE(ra::RowOk(bad));                 // an item row names its item
    bad = r;
    bad.kind = ra::Kind::upgrade;
    CHECK_FALSE(ra::RowOk(bad));                 // ... and only an item row does
    bad = r;
    bad.on_hit.pct = ra::Levels{250, 100, 600};
    CHECK_FALSE(ra::RowOk(bad));                 // a scale row raises the hit at every level
    bad = r;
    bad.on_hit.chance = ra::Levels{100, 50, 100};
    CHECK_FALSE(ra::RowOk(bad));                 // the chance never falls
    bad = r;
    bad.cooldown_ms = ra::Levels{1000, 1000, 1000};
    CHECK_FALSE(ra::RowOk(bad));                 // none of the Runner's columns
    bad = r;
    bad.element = ra::Element::frost;
    CHECK_FALSE(ra::RowOk(bad));                 // an element only on a cond row
    ra::Row cond = *ra::Find("frost_blade");
    CHECK(ra::RowOk(cond));
    cond.on_hit.cond_type = 17;
    CHECK_FALSE(ra::RowOk(cond));                // the game's 17 types
    ra::Row make = *ra::Find("bomb_arrows");
    make.on_hit.thing = {};
    CHECK_FALSE(ra::RowOk(make));                // a make row names its actor
    make = *ra::Find("bomb_arrows");
    make.on_hit.spin_only = true;
    CHECK_FALSE(ra::RowOk(make));                // spin_only: the sword's
}

TEST_CASE("rogue arsenal: rows of every phase read back by field name (P0a, P0b, P1a, P1c sheet)") {
    // A field added to Row must never shift another field's numbers (rows are filled by designated initializers).
    const ra::Row& bomb = *ra::Find("bomb_bloom");  // P0a, P1c sheet levels
    CHECK(bomb.set_off);
    CHECK(bomb.aim == ra::Aim::at_foe);
    CHECK(bomb.cooldown_ms[1] == 4750);
    CHECK(bomb.pct[2] == 250);
    CHECK(bomb.amount[0] == 0);
    CHECK_FALSE(bomb.trial);
    const ra::Row& tremor = *ra::Find("megaton_tremor");  // P0b
    CHECK(tremor.aim == ra::Aim::at_link);
    CHECK(tremor.stagger_ms == 400);
    CHECK(tremor.lift_dm == 0);
    CHECK_FALSE(tremor.trial);   // (design-trial-cool-abilities-0152 P1: live by the area carrier)
    CHECK(tremor.live);
    CHECK(tremor.area_cond == -1);   // (a make row: its area is its carrier's)
    CHECK(tremor.pct[4] == 200);
    const ra::Row& nut = *ra::Find("nut_burst");  // P0b
    CHECK(nut.aim == ra::Aim::ring);
    CHECK(nut.lift_dm == 10);
    CHECK(nut.count[4] == 5);
    const ra::Row& ember = *ra::Find("dins_ember");  // P0b row, P1c sheet levels
    CHECK(ember.cooldown_ms[4] == 5500);
    CHECK(ember.pct[0] == 67);
    CHECK(ember.live);
    const ra::Row& chu = *ra::Find("chu_pack");  // P0b row, P1c sheet levels
    CHECK(chu.aim == ra::Aim::toward_foe);
    CHECK(chu.pct[1] == 350);
    CHECK(chu.count[4] == 3);
    const ra::Row& ward = *ra::Find("nayrus_ward");  // P1a, sheet levels
    CHECK(ward.block == ra::Block::key);
    CHECK(ward.thing == "NayruLove");
    CHECK(ward.cooldown_ms[4] == 12000);
    CHECK(ward.amount[4] == 3000);
    CHECK(ward.pct[4] == 0);
    CHECK_FALSE(ward.trial);
    CHECK(ward.stagger_ms == 0);
    const ra::Row& gift = *ra::Find("great_fairys_gift");  // P1a
    CHECK(gift.amount[4] == 100);
    CHECK(gift.ward_ms[2] == 1000);
    CHECK(gift.cooldown_ms[0] == 0);
    const ra::Row& favor = *ra::Find("fairys_favor");  // P1a
    CHECK(favor.cooldown_ms[3] == 8000);
    CHECK(favor.amount[4] == 3);
    CHECK(ra::Find("might")->pct[0] == 115);    // P1a, appendix A3
    CHECK(ra::Find("haste")->amount[0] == 920);  // P1a, appendix A3
    CHECK(ra::Find("bloom")->count[0] == 1);     // P1a row, sheet levels
    CHECK(ra::Find("bloom")->amount[4] == 850);
    CHECK(ra::Find("fortitude")->amount[3] == 62);
    CHECK(ra::Find("heart_vessel")->amount[4] == 6);
    CHECK(ra::Find("magic_font")->cooldown_ms[0] == 2000);
    CHECK(ra::Find("magic_font")->ward_ms[0] == 0);
}

TEST_CASE("rogue arsenal: the held weapons' rows (design-rogue-weapon-upgrades-0144 section 4, W1a)") {
    CHECK(ra::FamilyOf(ra::Item::kokiri_sword) == ra::Item::sword);
    CHECK(ra::FamilyOf(ra::Item::master_sword) == ra::Item::sword);
    CHECK(ra::FamilyOf(ra::Item::great_sword) == ra::Item::sword);
    CHECK(ra::FamilyOf(ra::Item::hammer) == ra::Item::hammer);
    // Covers per held weapon id (Kokiri 1, Master 2, Biggoron 3, Giant 4, Broken 5, Hammer 6, Stick 7).
    for (std::uint32_t w = 0; w <= 7; ++w) {
        INFO("weapon " << w);
        CHECK(ra::Covers(ra::Item::sword, ra::Item::sword, w));
        CHECK(ra::Covers(ra::Item::kokiri_sword, ra::Item::sword, w) == (w == 1));
        CHECK(ra::Covers(ra::Item::master_sword, ra::Item::sword, w) == (w == 2));
        CHECK(ra::Covers(ra::Item::great_sword, ra::Item::sword, w) == (w == 3 || w == 4));
        CHECK_FALSE(ra::Covers(ra::Item::kokiri_sword, ra::Item::hammer, w));
        CHECK_FALSE(ra::Covers(ra::Item::sword, ra::Item::hammer, w));
        CHECK(ra::Covers(ra::Item::hammer, ra::Item::hammer, w));
        CHECK_FALSE(ra::Covers(ra::Item::none, ra::Item::none, w));
    }
    struct Want {
        std::string_view id;
        ra::Item item;
        ra::Ages ages;
        ra::HitBlock block;
        std::array<std::uint32_t, 3> numbers;  // scale: pct; make: chance
        bool finisher_only;
        bool spin_only;
    };
    using I = ra::Item;
    using A = ra::Ages;
    using B = ra::HitBlock;
    for (const Want& w : {Want{"kokiri_edge", I::kokiri_sword, A::child, B::scale, {200, 300, 400}, false, false},
                          Want{"master_edge", I::master_sword, A::adult, B::scale, {150, 200, 250}, false, false},
                          Want{"great_edge", I::great_sword, A::adult, B::scale, {125, 150, 175}, false, false},
                          Want{"finisher_edge", I::sword, A::both, B::scale, {200, 300, 400}, true, false},
                          Want{"spin_edge", I::sword, A::both, B::scale, {200, 300, 400}, false, true},
                          Want{"finish_blast", I::sword, A::both, B::make, {34, 67, 100}, true, false},
                          Want{"blast_hammer", I::hammer, A::adult, B::make, {50, 75, 100}, false, false},
                          Want{"stick_edge", I::stick, A::child, B::scale, {150, 200, 300}, false, false},
                          Want{"blast_stick", I::stick, A::child, B::make, {34, 50, 67}, false, false},
                          Want{"hard_seeds", I::slingshot, A::child, B::scale, {200, 300, 400}, false, false},
                          Want{"heavy_bombs", I::bombs, A::both, B::scale, {150, 200, 300}, false, false},
                          Want{"keen_arrows", I::bow, A::adult, B::scale, {150, 200, 250}, false, false}}) {
        INFO(w.id);
        const ra::Row* r = ra::Find(w.id);
        REQUIRE(r != nullptr);
        CHECK(r->kind == ra::Kind::item);
        CHECK(r->live);
        CHECK_FALSE(r->trial);
        CHECK(r->max_level == 3);
        CHECK(r->item == w.item);
        CHECK(r->ages == w.ages);
        CHECK(r->element == ra::Element::none);
        CHECK(r->on_hit.block == w.block);
        CHECK(r->on_hit.finisher_only == w.finisher_only);
        CHECK(r->on_hit.spin_only == w.spin_only);
        CHECK_FALSE(r->caption.empty());
        CHECK(r->caption.size() <= 53);
        for (int l = 1; l <= 3; ++l) {
            const auto i = static_cast<std::size_t>(l - 1);
            if (w.block == B::scale) {
                CHECK(ra::At(*r, r->on_hit.pct, l) == w.numbers[i]);
                CHECK(ra::At(*r, r->on_hit.chance, l) == 100);
            } else {
                CHECK(ra::At(*r, r->on_hit.chance, l) == w.numbers[i]);
                CHECK(ra::At(*r, r->on_hit.count, l) == 1);
                CHECK(r->on_hit.thing == "Item_Bomb");
                CHECK(r->on_hit.set_off);
            }
        }
    }
}

TEST_CASE("rogue arsenal: RowOk refuses finisher_only / spin_only off the sword family, and both at once") {
    ra::Row r = *ra::Find("finisher_edge");
    CHECK(ra::RowOk(r));
    r.item = ra::Item::master_sword;
    CHECK(ra::RowOk(r));            // a named sword is of the family
    r.item = ra::Item::hammer;
    CHECK_FALSE(ra::RowOk(r));
    r = *ra::Find("finisher_edge");
    r.on_hit.spin_only = true;
    CHECK_FALSE(ra::RowOk(r));      // never both
    r = *ra::Find("spin_edge");
    r.item = ra::Item::stick;
    CHECK_FALSE(ra::RowOk(r));
    r = *ra::Find("kokiri_edge");
    r.item = ra::Item::effect;      // effect rows come with W2's .of
    CHECK_FALSE(ra::RowOk(r));
}

TEST_CASE("rogue arsenal W2: an effect row names a weapon row (.of), is live only with it, and nothing chains") {
    int effects = 0;
    for (const ra::Row& r : ra::kRows) {
        INFO(r.id);
        if (r.kit == 0) CHECK((r.item == ra::Item::effect) != r.of.empty());
        if (r.of.empty()) continue;
        effects += r.kit == 0 ? 1 : 0;   // (kit_bombs: beside its own item, the six-merge test)
        const ra::Row* of = ra::Find(r.of);
        REQUIRE(of != nullptr);
        CHECK(of->kind == ra::Kind::weapon);   // (never an item row: an item row's blast is never an effect row's hit)
        if (r.live) CHECK(of->live);
    }
    CHECK(effects == 7);   // (W3: + Frost Bloom, Fire Bloom)
    CHECK(ra::Find("bloom_powder")->live);
    CHECK(ra::Find("bloom_echo")->live);
    for (const std::string_view id : {"ember_heart", "chu_powder", "aftershock"}) {
        INFO(id);
        CHECK(ra::Find(id)->live);   // (design-trial-cool-abilities-0152 P1: their weapons are live by the carrier)
    }
    ra::Row r = *ra::Find("bloom_powder");
    r.of = "might";                    // an upgrade row makes no actors
    CHECK_FALSE(ra::RowOk(r));
    r.of = "magnet_weapon_stand_in";   // (no such weapon row)
    CHECK_FALSE(ra::RowOk(r));
    r.of = "dins_ember";               // a live weapon (P1): the effect row may be live
    CHECK(ra::RowOk(r));
    r.live = false;
    r.trial = true;
    CHECK(ra::RowOk(r));
    r = *ra::Find("bloom_powder");
    r.of = "nothing_here";
    CHECK_FALSE(ra::RowOk(r));
    r = *ra::Find("heavy_bombs");
    r.of = "bomb_bloom";               // .of only on an effect row (or a kit's bonus)
    CHECK_FALSE(ra::RowOk(r));
}

// ---- design-trial-cool-abilities-0152 P1: the AREA carrier ----

TEST_CASE("rogue arsenal P1: N1 rows are live through the area carrier (16 live, the 8 owner-list rows stay trial)") {
    for (const std::string_view id :
         {"megaton_tremor", "mountain_roar", "ward_breaker", "shatter", "quake_hammer", "aftershock", "dins_ember",
          "goddess_wrath", "dins_echo", "ember_heart", "nut_burst", "sunburst", "forest_ambush", "chu_pack",
          "chu_stampede", "chu_powder"}) {
        INFO(id);
        const ra::Row* r = ra::Find(id);
        REQUIRE(r != nullptr);
        CHECK(r->live);
        CHECK_FALSE(r->trial);
        CHECK(ra::RowOk(*r));
    }
    // design 3: NOT cut, one owner hand list (P3): N5 guesses and the PROOF ZERO rows keep their switch.
    for (const std::string_view id : {"magnet", "swiftness", "blast_hook", "storm_hook", "frost_hook", "thunder_nut",
                                      "frost_guard", "nayrus_rebuke"}) {
        INFO(id);
        REQUIRE(ra::Find(id) != nullptr);
        CHECK(ra::Find(id)->trial);
        CHECK_FALSE(ra::Find(id)->live);
    }
    int trial = 0;
    for (const ra::Row& r : ra::kRows) {
        INFO(r.id);
        CHECK_FALSE((r.live && r.trial));
        trial += r.trial ? 1 : 0;
    }
    CHECK(trial == 11);   // (was 24: design F1; the 8 above + P2's fairy_guardian, N6 + the six-merge's 2 stubs, a pot's)
}

TEST_CASE("rogue arsenal P1: Carrier swaps PlayerShockWave to Item_Bomb + cond 6 while kBareShootableLive false") {
    static_assert(!CoopCondProofs::kBareShootableLive);   // (true only after the owner's N1 hand check)
    constexpr ra::Carried wave = ra::CarrierOf("PlayerShockWave", false);
    static_assert(wave.thing == "Item_Bomb" && wave.set_off && wave.at_foes);
    CHECK(wave.cond == CoopCondProofs::kStun);
    CHECK(wave.radius_dm == ra::kShockAreaDm);
    const ra::Carried dome = ra::CarrierOf("ExpandFireField", false);
    CHECK(dome.thing.empty());   // (nothing made: the burn on the area)
    CHECK(dome.cond == CoopCondProofs::kBurning);
    CHECK(dome.radius_dm == ra::kFireAreaDm);
    const ra::Carried nut = ra::CarrierOf("Item_DekuNut", false);
    CHECK(nut.thing == "Item_DekuNut");   // (the nut as before, F3) ...
    CHECK_FALSE(nut.at_foes);
    CHECK(nut.cond == CoopCondProofs::kStun);   // ... plus the area's stun
    const ra::Carried chu = ra::CarrierOf("Item_Bombchu", false);
    CHECK(chu.thing == "Item_Bombchu");
    CHECK(chu.fuse);
    CHECK(chu.cond == -1);
    const ra::Carried bomb = ra::CarrierOf("Item_Bomb", true);   // anything else: as it is
    CHECK(bomb.thing == "Item_Bomb");
    CHECK(bomb.set_off);
    CHECK(bomb.cond == -1);
    CHECK(bomb.radius_dm == 0);
    CHECK_FALSE(bomb.fuse);
    // a row: its own thing through CarrierOf; no row is renamed
    const ra::Row& tremor = *ra::Find("megaton_tremor");
    CHECK(tremor.thing == "PlayerShockWave");
    CHECK(ra::Carrier(tremor, 1).thing == "Item_Bomb");
    CHECK(ra::Carrier(*ra::Find("dins_ember"), 3).cond == CoopCondProofs::kBurning);
    CHECK(ra::Carrier(*ra::Find("bomb_bloom"), 1).cond == -1);
    CHECK(ra::AreaMost(tremor, 4, 2) == ra::kAreaFoesPerActor);   // (a ring row: the second actor is a second ring)
    // an item row's ON-HIT make goes through the same carrier
    CHECK(ra::CarrierOf(ra::Find("quake_hammer")->on_hit.thing, false).thing == "Item_Bomb");
    CHECK(ra::CarrierOf(ra::Find("dins_echo")->on_hit.thing, false).cond == CoopCondProofs::kBurning);
}

TEST_CASE("rogue arsenal P1: a Block::area row's rules (its reach, its cond or thing, area_cond only there)") {
    ra::Row r{.id = "area_probe", .name = "Area Probe", .kind = ra::Kind::ability, .block = ra::Block::area,
              .cooldown_ms = ra::Levels{6000, 5500, 5000, 4500, 4000}, .count = ra::Levels{2, 3, 4, 5, 6},
              .radius_dm = ra::Levels{40, 45, 50, 55, 60}, .live = true, .look = "Coop_Power_Storm",
              .caption = "Stuns within {area} every {cd}", .area_cond = 6};
    CHECK(ra::RowOk(r));
    const ra::Carried c = ra::Carrier(r, 3);
    CHECK(c.cond == 6);
    CHECK(c.radius_dm == 50);
    CHECK(c.thing.empty());
    CHECK(ra::AreaMost(r, 3, 99) == 4);   // (an area row: its own count)
    ra::Row bad = r;
    bad.radius_dm = ra::Levels{40, 45, 0, 55, 60};
    CHECK_FALSE(ra::RowOk(bad));   // (no reach at a level)
    bad = r;
    bad.area_cond = -1;
    CHECK_FALSE(ra::RowOk(bad));   // (neither a cond nor a thing)
    bad.thing = "Item_Bomb";
    bad.set_off = true;
    CHECK(ra::RowOk(bad));         // (a thing alone: made at the foes)
    CHECK(ra::Carrier(bad, 1).at_foes);
    bad = r;
    bad.area_cond = 17;
    CHECK_FALSE(ra::RowOk(bad));
    bad = *ra::Find("bomb_bloom");
    bad.area_cond = 6;
    CHECK_FALSE(ra::RowOk(bad));   // (area_cond only on an area row, or P2's touching orbit copies)
}

TEST_CASE("trial powers P1b: no row asks for a look the game draws only in water, a cutscene, a spin or on the adult") {
    // The pack's keys (tools/puppet_pack/power_looks.py): five have a big one too.
    const std::vector<std::string_view> pack{"Coop_Power_Quake", "Coop_Power_Storm", "Coop_Power_Frost",
                                             "Coop_Power_FireFeet", "Coop_Power_Spin", "Coop_Power_Sun"};
    std::size_t looks = 0;
    for (const ra::Row& r : ra::kRows) {
        CAPTURE(r.id);
        for (const std::string_view key : {r.look, r.look_big, r.ward_looks[0], r.ward_looks[1]}) {
            for (const std::string_view dead : {"ChargeAttack_Splash", "NayruTrigger", "Dm_FairyFountain_Power_Up",
                                                "RotationCut_ChargeFull", "ShockWave_Ground"}) {
                CHECK(key != dead);
            }
        }
        if (r.look.empty()) {
            CHECK(r.sound.empty());
            continue;
        }
        ++looks;
        const bool ours = std::find(pack.begin(), pack.end(), r.look) != pack.end();
        CHECK((ours || r.look == "DinTrigger"));  // (Din's dome is the design's P1c)
        CHECK((r.look_big.empty() || r.look_big == std::string(r.look) + "_Big"));
        // A sound with every look, but the fire at the feet (twice a second).
        CHECK(r.sound.empty() == (r.look == "Coop_Power_FireFeet"));
        CHECK(ra::LookOf(r, 1) == (r.kind == ra::Kind::combo && !r.look_big.empty() ? r.look_big : r.look));
        CHECK(ra::LookOf(r, 5) == (r.look_big.empty() ? r.look : r.look_big));
    }
    CHECK(looks == 16);
    const ra::Row& storm = *ra::Find("storm_call");
    CHECK(ra::LookOf(storm, 3) == "Coop_Power_Storm");
    CHECK(ra::LookOf(storm, 4) == "Coop_Power_Storm_Big");
    CHECK(ra::LookOf(*ra::Find("thunderclap"), 1) == "Coop_Power_Storm_Big");
    // A big look or a sound without a look is refused.
    ra::Row bad = *ra::Find("bomb_bloom");
    bad.sound = "JumpAttack";
    CHECK_FALSE(ra::RowOk(bad));
    bad.sound = {};
    bad.look_big = "Coop_Power_Quake_Big";
    CHECK_FALSE(ra::RowOk(bad));
}

TEST_CASE("rogue arsenal P2 (cool abilities): the new rows, 5 levels each, live / trial as the design table") {
    // appended after the last item row: the levelup ids (index + 1) of every row before them stay where they were
    std::size_t last_item = 0;
    for (std::size_t i = 0; i < ra::kRows.size(); ++i) {
        if (ra::kRows[i].kind == ra::Kind::item && ra::kRows[i].kit == 0) last_item = i;
    }
    for (std::size_t k = 0; k < std::size(kCoolP2); ++k) {
        INFO(kCoolP2[k]);
        REQUIRE(last_item + 1 + k < ra::kRows.size());
        CHECK(ra::kRows[last_item + 1 + k].id == kCoolP2[k]);
    }
    CHECK(ra::kRows.size() == last_item + 1 + std::size(kCoolP2) + std::size(kSixMerge));
    struct Want {
        std::string_view id;
        ra::Block block;
        ra::Kind kind;
        int cond;
        std::string_view look;
        std::string_view thing;
        bool live;
        ra::Levels cooldown;
        ra::Levels count;
        ra::Levels radius;
    };
    for (const Want& w : {
             Want{"storm_call", ra::Block::area, ra::Kind::weapon, 6, "Coop_Power_Storm", "", true,
                  {6000, 5500, 5000, 4500, 4000}, {2, 3, 4, 5, 6}, {40, 45, 50, 55, 60}},
             Want{"frost_nova", ra::Block::area, ra::Kind::weapon, 1, "Coop_Power_Frost", "", true,
                  {10000, 9500, 9000, 8000, 7000}, {3, 4, 5, 6, 8}, {35, 40, 45, 50, 55}},
             Want{"fire_trail", ra::Block::area, ra::Kind::weapon, 0, "Coop_Power_FireFeet", "", true,
                  {500, 500, 500, 500, 500}, {2, 2, 3, 3, 4}, {25, 25, 30, 30, 35}},
             Want{"spin_tempest", ra::Block::area, ra::Kind::weapon, 6, "Coop_Power_Spin", "Item_Bomb", true,
                  {8000, 7500, 7000, 6500, 6000}, {1, 2, 2, 3, 4}, {30, 30, 35, 35, 40}},
             Want{"farores_step", ra::Block::scale, ra::Kind::ability, -1, "", "", true,
                  {12000, 11000, 10000, 9000, 8000}, {}, {}},
             Want{"boomerang_orbit", ra::Block::make, ra::Kind::weapon, 6, "", "CoopShot_Boomerang", true,
                  {3000, 2750, 2500, 2250, 2000}, {1, 1, 2, 2, 3}, {}},
             Want{"fairy_guardian", ra::Block::make, ra::Kind::weapon, -1, "", "Obj_Fairy", false,
                  {15000, 13500, 12000, 10500, 9000}, {1, 1, 1, 1, 1}, {}},
         }) {
        INFO(w.id);
        const ra::Row* r = ra::Find(w.id);
        REQUIRE(r != nullptr);
        CHECK(ra::RowOk(*r));
        CHECK(r->max_level == ra::kMaxLevel);
        CHECK(r->block == w.block);
        CHECK(r->kind == w.kind);
        CHECK(r->area_cond == w.cond);
        CHECK(r->look == w.look);
        CHECK(r->thing == w.thing);
        CHECK(r->live == w.live);
        CHECK(r->trial == !w.live);  // (never both; fairy_guardian: trial, N6)
        CHECK_FALSE(r->caption.empty());
        CHECK(r->ages == ra::Ages::both);
        for (std::size_t i = 0; i < 5; ++i) {
            CHECK(r->cooldown_ms[i] == w.cooldown[i]);
            CHECK(r->count[i] == w.count[i]);
            CHECK(r->radius_dm[i] == w.radius[i]);
        }
    }
    // the cond rows' live follows their condition type's proof (one switch per type)
    CHECK(ra::Find("storm_call")->live == CoopCondProofs::Live(6));
    CHECK(ra::Find("frost_nova")->live == CoopCondProofs::Live(1));
    CHECK(ra::Find("fire_trail")->live == CoopCondProofs::Live(0));
    // fire_trail: only on the move, the fire at the feet once a 1 s
    CHECK(ra::Find("fire_trail")->moving_only);
    CHECK(ra::Find("fire_trail")->look_gap_ms == 1000);
    // spin_tempest: Item_Bomb set off at the foes, the balance sheet's percents
    const ra::Row& spin = *ra::Find("spin_tempest");
    CHECK(spin.set_off);
    CHECK(spin.pct == ra::Levels{250, 150, 200, 150, 150});
    const ra::Carried sc = ra::Carrier(spin, 3);
    CHECK(sc.thing == "Item_Bomb");
    CHECK(sc.at_foes);
    CHECK(sc.cond == 6);
    CHECK(sc.radius_dm == 35);
    // boomerang_orbit: orbiting copies, a touch stuns within 1 m; its make is not carried (no area at the fire)
    const ra::Row& orbit = *ra::Find("boomerang_orbit");
    CHECK(orbit.aim == ra::Aim::orbit);
    CHECK(orbit.touch_dm == 10);
    CHECK(orbit.lift_dm == 8);
    CHECK(ra::Carrier(orbit, 1).cond == -1);
    CHECK_FALSE(ra::LinkSideToo(orbit));
    // fairy_guardian: the fairy 1.2 m up circling Link; the heal (quarter hearts) is the Link side's
    const ra::Row& fairy = *ra::Find("fairy_guardian");
    CHECK(fairy.aim == ra::Aim::orbit);
    CHECK(fairy.lift_dm == 12);
    CHECK(fairy.amount == ra::Levels{1, 1, 2, 2, 3});
    CHECK(ra::LinkSideToo(fairy));
    CHECK(ra::LinkSideToo(*ra::Find("blazing_stride")));   // (P3: haste's timers)
    CHECK(ra::LinkSideToo(*ra::Find("chu_stampede")));     // (haste's timers too)
    CHECK_FALSE(ra::LinkSideToo(*ra::Find("chu_pack")));
    CHECK_FALSE(ra::LinkSideToo(*ra::Find("avalanche")));
    // farores_step: its ward after a dodge
    CHECK(ra::Find("farores_step")->ward_ms == ra::Levels{1000, 1000, 1250, 1250, 1500});
}

TEST_CASE("rogue arsenal: the six-merge's rows come last in the one order: the kits' live, a pot's stubs (design-trial-six-merge-0153)") {
    const std::size_t from = ra::kRows.size() - std::size(kSixMerge);
    CHECK(ra::kRows[from - 1].id == "sure_footing");
    constexpr std::uint8_t kKit[]{1, 2, 2, 3, 4, 4, 5, 0, 0};
    for (std::size_t i = 0; i < std::size(kSixMerge); ++i) {
        const ra::Row& r = ra::kRows[from + i];
        INFO(r.id);
        CHECK(r.id == kSixMerge[i]);
        CHECK(ra::RowOk(r));
        CHECK(r.live == (kKit[i] != 0));   // (a kit's bonus: KitRows gives it, the roll never: rogue_level_test)
        CHECK(r.trial != r.live);
        CHECK(r.kit == kKit[i]);
        bool in_table = false;
        for (const auto& row : CoopRogueLevel::Table()) in_table = in_table || CoopRogueLevel::ArsenalId(row.id) == r.id;
        CHECK(in_table == r.live);
    }
    for (std::size_t i = 0; i < from; ++i) CHECK(ra::kRows[i].kit == 0);
    // .of beside an item only on a kit's bonus
    ra::Row bombs = *ra::Find("kit_bombs");
    CHECK(bombs.of == "bomb_bloom");
    bombs.kit = 0;
    CHECK_FALSE(ra::RowOk(bombs));
    for (const ra::Row& r : ra::kRows) CHECK(r.feat == 0);   // (no row waits for a feat yet)
    CHECK(ra::Find("power_flash")->area_cond == 6);
    CHECK(ra::Find("power_flash")->thing == "Item_DekuNut");   // (a nut's flash on each enemy it reaches)
    CHECK(ra::Find("power_ember")->area_cond == 0);
}

TEST_CASE("rogue arsenal: Momentum's rows (design-trial-momentum-0153)") {
    const ra::Row& tumble = *ra::Find("goron_tumble");
    CHECK(tumble.kind == ra::Kind::ability);
    CHECK(tumble.block == ra::Block::scale);
    CHECK(tumble.area_cond == 6);
    CHECK(tumble.touch_dm == 10);
    CHECK(tumble.live == CoopCondProofs::Live(6));
    CHECK(tumble.cooldown_ms == ra::Levels{3000, 2600, 2200, 1800, 1500});
    ra::Row r = tumble;
    r.cooldown_ms = {};
    CHECK_FALSE(ra::RowOk(r));  // a roll's touch has its gap
    r = tumble;
    r.area_cond = -1;
    CHECK_FALSE(ra::RowOk(r));
    for (const char* id : {"full_stride", "sure_footing"}) {
        INFO(id);
        const ra::Row& u = *ra::Find(id);
        CHECK(u.kind == ra::Kind::upgrade);
        CHECK(u.max_level == 3);
        CHECK(u.live);
        CHECK(ra::RowOk(u));
        CHECK_FALSE(ra::LinkSideToo(u));
    }
}

TEST_CASE("rogue arsenal P2: RowOk's new rules (touch on an orbit make only, moving_only on a fired row, a look gap needs a look)") {
    ra::Row r = *ra::Find("boomerang_orbit");
    REQUIRE(ra::RowOk(r));
    r.area_cond = -1;
    CHECK_FALSE(ra::RowOk(r));  // a touch starts a condition
    r = *ra::Find("boomerang_orbit");
    r.aim = ra::Aim::ring;
    CHECK_FALSE(ra::RowOk(r));  // touch_dm only with Aim::orbit
    r = *ra::Find("boomerang_orbit");
    r.touch_dm = 0;
    CHECK_FALSE(ra::RowOk(r));  // area_cond on a make row only through its touch
    r = *ra::Find("farores_step");
    r.moving_only = true;
    CHECK_FALSE(ra::RowOk(r));  // nothing fires to wait
    r = *ra::Find("storm_call");
    r.look = {};
    r.look_gap_ms = 1000;
    CHECK_FALSE(ra::RowOk(r));
    r = *ra::Find("fairy_guardian");
    r.live = true;
    CHECK_FALSE(ra::RowOk(r));  // live and trial at once
}

// ---- design-cool-abilities-owner-request-0152 ----

TEST_CASE("rogue arsenal owner-request: a condition-only area's power is its radius and its enemies") {
    const ra::Row& ember = *ra::Find("dins_ember");
    struct Want {
        int level;
        std::uint32_t of_pct, radius_dm, most;
    };
    for (const Want& w : {Want{1, 100, 34, 2}, Want{2, 100, 42, 2}, Want{3, 100, 50, 3}, Want{4, 100, 59, 4},
                          Want{5, 100, 67, 4}, Want{5, 125, 83, 5}, Want{5, 150, 100, 6}}) {
        CAPTURE(w.level);
        CAPTURE(w.of_pct);
        const auto areas = CoopRogueCombos::Areas(ember, w.level, w.of_pct);
        REQUIRE(areas.size() == 1);
        CHECK(areas[0].cond == CoopCondProofs::kBurning);
        CHECK(areas[0].radius_dm == w.radius_dm);
        CHECK(areas[0].most == w.most);
    }
    const auto wrath = CoopRogueCombos::Areas(*ra::Find("goddess_wrath"), 1);
    REQUIRE(wrath.size() == 1);
    CHECK(wrath[0].radius_dm == 67);
    CHECK(wrath[0].most == 4);
    // a carrier that makes something keeps its reach: its pct scales the made hit
    CHECK(ra::Carrier(*ra::Find("megaton_tremor"), 5, 150).radius_dm == ra::kShockAreaDm);
    CHECK(ra::Carrier(*ra::Find("nut_burst"), 1, 150).radius_dm == ra::kNutAreaDm);
    // the item row's dome (no pct): as it is
    CHECK(ra::CarrierOf(ra::Find("dins_echo")->on_hit.thing, false).radius_dm == ra::kFireAreaDm);
}

TEST_CASE("rogue arsenal owner-request: every live scale row on a weapon changes that weapon's fire") {
    for (const ra::Row& r : ra::kRows) {
        if (!r.live || r.of.empty() || r.on_hit.block != ra::HitBlock::scale) continue;
        const ra::Row& of = *ra::Find(r.of);
        for (int level = 1; level <= r.max_level; ++level) {
            const std::vector<CoopRogueItems::Owned> owned{{&r, level}};
            const std::uint32_t pct = CoopRogueItems::OfPct(owned, of.id);
            CHECK(pct == ra::At(r, r.on_hit.pct, level));
            CHECK(CoopRogueItems::OfPct(owned, "nayrus_ward") == 100);
            for (int l = 1; l <= of.max_level; ++l) {
                INFO(r.id << " " << level << " on " << of.id << " " << l);
                // (a made actor's hit takes the percent, OnMadeHit; a carrier that makes nothing must show it in its area)
                if (!ra::Carrier(of, l).thing.empty()) continue;
                const auto was = CoopRogueCombos::Areas(of, l), now = CoopRogueCombos::Areas(of, l, pct);
                REQUIRE(was.size() == 1);
                REQUIRE(now.size() == 1);
                CHECK(now[0].radius_dm > was[0].radius_dm);
                CHECK(now[0].most >= was[0].most);
            }
        }
    }
    CHECK(CoopRogueItems::OfPct({}, "dins_ember") == 100);
}

TEST_CASE("rogue arsenal owner-request: a row that makes nothing never promises a hit's power") {
    for (std::size_t i = 0; i < ra::kRows.size(); ++i) {
        const ra::Row& r = ra::kRows[i];
        if (!r.live) continue;
        for (int l = 1; l <= r.max_level; ++l) {
            const std::string about = CoopRogueLevel::ArsenalAbout(i, l);
            INFO(r.id << ": " << about);
            CHECK(about.find('{') == std::string::npos);   // (every token filled)
        }
        if (r.kind != ra::Kind::item && r.block == ra::Block::make && ra::Carrier(r, 1).thing.empty()) {
            INFO(r.id);
            CHECK(r.caption.find("{pct}") == std::string_view::npos);
        }
    }
    const auto about = [](std::string_view id, int level) {
        return CoopRogueLevel::ArsenalAbout(static_cast<std::size_t>(ra::Find(id) - ra::kRows.data()), level);
    };
    CHECK(about("dins_ember", 5) == "Lv 5: Sets up to 4 enemies within 6.7 m of Link alight every 5.5 s");
    CHECK(about("megaton_tremor", 4) ==
          "Lv 4: 2 stunning rings of blasts within 4 m of Link every 2.8 s, 160% power");
    CHECK(about("mountain_roar", 1).starts_with("Stunning blasts every 5 s, 200% power"));
}
