// Tests for the Trial of Courage arsenal table (lichii/hook/coop_rogue_arsenal.h): the table's own rules,
// lookups and levels (design-rogue-arsenal appendix A1 / A2, phase P0a: one live row).
#include <doctest/doctest.h>

#include "coop_rogue_arsenal.h"

namespace ra = CoopRogueArsenal;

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

TEST_CASE("rogue arsenal: P0b's make rows are trial rows (armable for their proof, never live), appendix A2 / sheet values") {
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
        CHECK(r->trial);
        CHECK_FALSE(r->live);
        CHECK_FALSE(r->set_off);  // each runs and ends by itself (design N1 / N2)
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
            CHECK(items == 0);  // (no item row before a row of another kind)
            continue;
        }
        INFO(r.id);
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
    CHECK(tremor.trial);
    CHECK_FALSE(tremor.live);
    CHECK(tremor.pct[4] == 200);
    const ra::Row& nut = *ra::Find("nut_burst");  // P0b
    CHECK(nut.aim == ra::Aim::ring);
    CHECK(nut.lift_dm == 10);
    CHECK(nut.count[4] == 5);
    const ra::Row& ember = *ra::Find("dins_ember");  // P0b row, P1c sheet levels
    CHECK(ember.cooldown_ms[4] == 5500);
    CHECK(ember.pct[0] == 67);
    CHECK(ember.trial);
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
        CHECK((r.item == ra::Item::effect) != r.of.empty());
        if (r.of.empty()) continue;
        ++effects;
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
        CHECK(ra::Find(id)->trial);   // (their weapons' proofs are open: arsenal N1 / N2)
    }
    ra::Row r = *ra::Find("bloom_powder");
    r.of = "might";                    // an upgrade row makes no actors
    CHECK_FALSE(ra::RowOk(r));
    r.of = "dins_ember";               // a trial weapon: the effect row cannot be live
    CHECK_FALSE(ra::RowOk(r));
    r.live = false;
    r.trial = true;
    CHECK(ra::RowOk(r));
    r = *ra::Find("bloom_powder");
    r.of = "nothing_here";
    CHECK_FALSE(ra::RowOk(r));
    r = *ra::Find("heavy_bombs");
    r.of = "bomb_bloom";               // .of only on an effect row
    CHECK_FALSE(ra::RowOk(r));
}
