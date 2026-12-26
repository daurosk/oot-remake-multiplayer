// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage item upgrades (design-rogue-item-upgrades-0144 P1a): Attribute, Gate, the block order, no blast
// chains, the target rule and the dev command, with fake hits (coop_rogue_items.h).
#include <doctest/doctest.h>

#include <cmath>

#include "coop_rogue_effects.h"
#include "coop_hit_taken.h"
#include "coop_rogue_items.h"

namespace ri = CoopRogueItems;
namespace ra = CoopRogueArsenal;
using ri::Item;

namespace {
ri::Hit Shot(std::uint8_t cause) {
    ri::Hit h;
    h.target_enemy = true;
    h.shot_cause = cause;
    return h;
}
ri::Hit Held(std::uint32_t weapon) {
    ri::Hit h;
    h.target_enemy = true;
    h.by_our_link = true;
    h.weapon = weapon;
    return h;
}
}  // namespace

TEST_CASE("rogue items: Attribute names the item of our shot's cause or our Link's held weapon") {
    CHECK(ri::Attribute(Shot(9)) == Item::boomerang);
    CHECK(ri::Attribute(Shot(2)) == Item::bow);
    CHECK(ri::Attribute(Shot(3)) == Item::bow);   // fire, ice and light arrows: the bow too
    CHECK(ri::Attribute(Shot(4)) == Item::bow);
    CHECK(ri::Attribute(Shot(5)) == Item::bow);
    CHECK(ri::Attribute(Shot(6)) == Item::slingshot);
    CHECK(ri::Attribute(Shot(7)) == Item::bombs);   // a bomb and a bombchu (CauseOf: bomb)
    CHECK(ri::Attribute(Shot(8)) == Item::nuts);
    CHECK(ri::Attribute(Shot(10)) == Item::hookshot);
    CHECK(ri::Attribute(Shot(12)) == Item::dins_fire);
    CHECK(ri::Attribute(Shot(0)) == Item::none);
    CHECK(ri::Attribute(Shot(13)) == Item::none);
    CHECK(ri::Attribute(Held(1)) == Item::sword);   // Kokiri
    CHECK(ri::Attribute(Held(2)) == Item::sword);   // Master
    CHECK(ri::Attribute(Held(4)) == Item::sword);   // Giant's
    CHECK(ri::Attribute(Held(5)) == Item::sword);   // broken
    CHECK(ri::Attribute(Held(6)) == Item::hammer);
    CHECK(ri::Attribute(Held(7)) == Item::stick);
    CHECK(ri::Attribute(Held(0)) == Item::none);    // not known: the sword rows do nothing (design P1a fallback)
    // A shot wins over the Link (a shot names itself; our Link is never its attacker).
    ri::Hit both = Shot(9);
    both.by_our_link = true;
    both.weapon = 6;
    CHECK(ri::Attribute(both) == Item::boomerang);
}

TEST_CASE("rogue items: no chains, enemies only") {
    ri::Hit h = Shot(7);
    h.runner_made = true;    // a Runner-made bomb's blast (Judge: enemy_hit): never an item hit
    CHECK(ri::Attribute(h) == Item::none);
    h = Shot(9);
    h.target_enemy = false;  // a player, a _Pvp copy, our form: no item row acts
    CHECK(ri::Attribute(h) == Item::none);
    h = Held(1);
    h.target_enemy = false;
    CHECK(ri::Attribute(h) == Item::none);
    CHECK(ri::Attribute(ri::Hit{}) == Item::none);   // nobody we know
}

TEST_CASE("rogue items: the seeded roll") {
    const std::uint64_t a = ri::Seed(7, 1, 0x1000, 55);
    CHECK(a == ri::Seed(7, 1, 0x1000, 55));
    CHECK(a != ri::Seed(7, 2, 0x1000, 55));
    CHECK(a != ri::Seed(7, 1, 0x1008, 55));
    CHECK(a != ri::Seed(7, 1, 0x1000, 56));
    int hits = 0;
    for (std::uint64_t i = 0; i < 2000; ++i) {
        const std::uint64_t s = ri::Seed(1, 1, i, i * 3);
        CHECK(ri::Roll(s, 1, 100));
        CHECK_FALSE(ri::Roll(s, 1, 0));
        hits += ri::Roll(s, 1, 34) ? 1 : 0;
    }
    CHECK(hits > 2000 * 28 / 100);   // about a third
    CHECK(hits < 2000 * 40 / 100);
}

TEST_CASE("rogue items: Loadout arms live rows, trial rows only by the dev command") {
    ri::Loadout l;
    CHECK(l.Arm("razor_boomerang", 2, false) == ri::Loadout::Armed::ok);
    CHECK(l.Level("razor_boomerang") == 2);
    CHECK(l.Arm("razor_boomerang", 9, false) == ri::Loadout::Armed::ok);
    CHECK(l.Level("razor_boomerang") == 3);   // (its own 3 levels)
    // (frost_hook waits on U2 too: trial whatever the condition proofs say; frost_boomerang follows PROOF COND1)
    CHECK(l.Arm("frost_hook", 1, false) == ri::Loadout::Armed::not_live);
    CHECK(l.Arm("frost_boomerang", 1, false) ==
          (CoopCondProofs::kFrozenLive ? ri::Loadout::Armed::ok : ri::Loadout::Armed::not_live));
    CHECK(l.Arm("frost_hook", 1, true) == ri::Loadout::Armed::ok);
    CHECK(l.Arm("might", 1, true) == ri::Loadout::Armed::not_item);
    CHECK(l.Arm("nothing", 1, true) == ri::Loadout::Armed::unknown);
    CHECK(l.Show() == (CoopCondProofs::kFrozenLive ? "razor_boomerang 3, frost_boomerang 1, frost_hook 1"
                                                   : "razor_boomerang 3, frost_hook 1"));
    l.Disarm();
    CHECK_FALSE(l.Any());
}

TEST_CASE("rogue items: Effects in block order scale, make, cond, only the item's own") {
    ri::Loadout l;
    l.Arm("frost_blade", 1, true);
    l.Arm("spin_burst", 1, false);
    l.Arm("bomb_arrows", 1, false);
    l.Arm("keen_arrows", 1, false);
    const auto bow = ri::Effects(l.All(), Item::bow);
    REQUIRE(bow.size() == 2);
    CHECK(bow[0].row->id == "keen_arrows");   // scale first though armed last
    CHECK(bow[1].row->id == "bomb_arrows");
    const auto sword = ri::Effects(l.All(), Item::sword);
    REQUIRE(sword.size() == 2);
    CHECK(sword[0].row->id == "spin_burst");  // make before cond
    CHECK(sword[1].row->id == "frost_blade");
    CHECK(ri::Effects(l.All(), Item::hammer).empty());
    CHECK(ri::Effects(l.All(), Item::none).empty());
    CHECK(ri::Strikes(l.All(), Item::bow));
    CHECK_FALSE(ri::Strikes(l.All(), Item::hammer));
}

TEST_CASE("rogue items: a sword throws its element row's condition") {
    ri::Loadout l;
    l.Arm("finisher_edge", 1, true);
    CHECK_FALSE(ri::WaveOf(l.All(), CoopRogueArsenal::kHeldMaster));  // (no element)
    l.Arm("frost_hammer", 1, true);
    CHECK_FALSE(ri::WaveOf(l.All(), CoopRogueArsenal::kHeldMaster));  // (not a sword's)
    l.Arm("storm_blade", 3, true);
    for (const std::uint32_t weapon : {CoopRogueArsenal::kHeldKokiri, CoopRogueArsenal::kHeldMaster}) {
        const auto w = ri::WaveOf(l.All(), weapon);
        REQUIRE(w);
        CHECK(w->row->id == "storm_blade");
        CHECK(w->chance == 30);
        CHECK(w->row->on_hit.cond_type == 6);
    }
}

TEST_CASE("rogue items: SCALE on the item's hit only, a sum of 0 stays 0 (U5)") {
    ri::Loadout l;
    l.Arm("razor_boomerang", 1, false);
    l.Arm("heavy_hammer", 3, false);
    std::vector<const ra::Row*> said;
    CHECK(ri::Scale(l.All(), Item::boomerang, 1, &said) == CoopRogueEffects::Scaled(1, 250));
    REQUIRE(said.size() == 1);
    CHECK(said[0]->id == "razor_boomerang");
    CHECK(ri::Scale(l.All(), Item::boomerang, 0) == 0);    // the boomerang's 0 on an enemy that takes none (U5)
    CHECK(ri::Scale(l.All(), Item::hammer, 4) == 12);       // Titan's Hammer L3: 300 %
    CHECK(ri::Scale(l.All(), Item::sword, 4) == 4);         // no sword row
    CHECK(ri::Scale(l.All(), Item::bow, 4) == 4);
    l.Arm("razor_boomerang", 3, false);
    CHECK(ri::Scale(l.All(), Item::boomerang, 2) == 12);    // 600 %
}

TEST_CASE("rogue items: Plan rolls each make / cond row, spin rows only on a spin") {
    ri::Loadout l;
    l.Arm("spin_burst", 2, false);
    l.Arm("twin_blast", 3, false);
    l.Arm("heavy_hammer", 1, false);
    auto p = ri::Plan(l.All(), Item::sword, ri::Blow{}, 123);
    CHECK(p.Empty());                          // a plain slash: no spin burst
    p = ri::Plan(l.All(), Item::sword, ri::Blow{1, ri::kSpinStrength}, 123);
    REQUIRE(p.makes.size() == 1);
    CHECK(p.makes[0].row->id == "spin_burst");
    CHECK(p.makes[0].count == 2);              // L2: two enemies a spin
    p = ri::Plan(l.All(), Item::bombs, ri::Blow{}, 9);
    REQUIRE(p.makes.size() == 1);
    CHECK(p.makes[0].count == 3);              // twin blast L3: three more blasts
    CHECK(ri::Plan(l.All(), Item::hammer, ri::Blow{6, 0}, 9).Empty());   // a scale row asks nothing after SCALE
    // A 20 % cond row comes up on about a fifth of the seeds.
    ri::Loadout f;
    f.Arm("frost_seeds", 1, true);
    int conds = 0;
    for (std::uint64_t s = 1; s <= 1000; ++s) {
        const auto q = ri::Plan(f.All(), Item::slingshot, ri::Blow{}, ri::Seed(5, 1, s, s));
        if (!q.conds.empty()) {
            ++conds;
            CHECK(q.conds[0].type == 1);
        }
    }
    CHECK(conds > 140);
    CHECK(conds < 260);
}

TEST_CASE("rogue items: Places on the hit, or evenly round it") {
    const ri::Vec3 at{10.0f, 2.0f, -4.0f};
    auto p = ri::Places(at, 1, 0);
    REQUIRE(p.size() == 1);
    CHECK(p[0] == at);
    p = ri::Places(at, 3, 20);
    REQUIRE(p.size() == 3);
    for (const auto& v : p) {
        CHECK(std::hypot(v[0] - at[0], v[2] - at[2]) == doctest::Approx(2.0f));
        CHECK(v[1] == at[1]);
    }
    CHECK(p[0][0] == doctest::Approx(12.0f));
}

TEST_CASE("rogue items: Gate: a cond once per enemy per 3 s and never while active, a make once a shot") {
    ri::Gate g;
    CHECK_FALSE(g.Cond(0x10, true, 1000));     // already frozen: skipped
    CHECK(g.Cond(0x10, false, 1000));
    CHECK_FALSE(g.Cond(0x10, false, 1000 + ri::kCondCooldownMs - 1));
    CHECK(g.Cond(0x20, false, 1001));          // another enemy
    CHECK(g.Cond(0x10, false, 1000 + ri::kCondCooldownMs));
    {   // the cooldown counts from the end: a stun on until 5450 holds the next start back until 5450 + the cooldown
        ri::Gate h;
        CHECK(h.Cond(0x30, false, 1000));
        int reads = 0;
        h.Held(5450, [&](std::uint64_t) { ++reads; return std::optional<bool>(true); });
        CHECK(reads == 1);
        CHECK_FALSE(h.Cond(0x30, false, 5451));
        CHECK_FALSE(h.Cond(0x30, false, 5450 + ri::kCondCooldownMs - 1));
        CHECK(h.Cond(0x30, false, 5450 + ri::kCondCooldownMs));
        h.Held(9000 + ri::kCondCooldownMs, [](std::uint64_t) { return std::optional<bool>(false); });   // over: forgotten
        h.Held(20000, [&](std::uint64_t) { ++reads; return std::optional<bool>(true); });
        CHECK(reads == 1);   // no entry: no read
        CHECK(h.Cond(0x40, false, 30000));
        h.Held(30001, [](std::uint64_t) { return std::nullopt; });   // gone: forgotten
        CHECK(h.Cond(0x40, false, 30002));
    }
    // bomb_arrows: one blast an arrow, however many enemies it touches
    CHECK(g.Make("bomb_arrows", 0xa0, 1, 0, 5000));
    CHECK_FALSE(g.Make("bomb_arrows", 0xa0, 1, 0, 5010));
    CHECK(g.Make("bomb_arrows", 0xa8, 1, 0, 5020));   // the next arrow
    // spin_burst L2: two enemies a spin
    CHECK(g.Make("spin_burst", 1, 2, 0, 6000));
    CHECK(g.Make("spin_burst", 1, 2, 0, 6001));
    CHECK_FALSE(g.Make("spin_burst", 1, 2, 0, 6002));
    // blast_hook: its own cooldown
    CHECK(g.Make("blast_hook", 0xb0, 1, 3000, 7000));
    CHECK_FALSE(g.Make("blast_hook", 0xb8, 1, 3000, 9000));
    CHECK(g.Make("blast_hook", 0xc0, 1, 3000, 10000));
    // a shot's count is forgotten kShotKeepMs after its last hit (its address may be reused)
    CHECK(g.Make("bomb_arrows", 0xa0, 1, 0, 5010 + ri::kShotKeepMs + 1));
    g.Clear();
    CHECK(g.Cond(0x10, false, 10001));
}

TEST_CASE("rogue items: Spins: hits within the gap are one spin") {
    ri::Spins s;
    const auto a = s.Key(1000);
    CHECK(s.Key(1000 + ri::kSpinGapMs) == a);
    CHECK(s.Key(1000 + 2 * ri::kSpinGapMs) == a);   // (the gap runs from the last hit)
    CHECK(s.Key(1000 + 4 * ri::kSpinGapMs) != a);
}

// design-rogue-weapon-upgrades-0144 W1a.
namespace {
constexpr std::uint32_t kPlain = 0x03010102;     // Weak + Normal (a plain slash; a jump attack too, W4)
constexpr std::uint32_t kFinisher = 0x03010302;  // Strong + Normal
}  // namespace

TEST_CASE("rogue weapons: the strength word's masks (the weapon's kind byte never counts)") {
    CHECK(ri::IsSpin(ri::kSpinStrength));
    CHECK(ri::IsSpin(0x03020307));       // another +0x2d0 kind byte, same strike
    CHECK(ri::IsSpin(0xff020300));
    CHECK(ri::IsFinisher(kFinisher));
    CHECK(ri::IsFinisher(0x00010305));
    CHECK_FALSE(ri::IsSpin(kFinisher));
    CHECK_FALSE(ri::IsFinisher(ri::kSpinStrength));
    CHECK_FALSE(ri::IsSpin(kPlain));
    CHECK_FALSE(ri::IsFinisher(kPlain));
    CHECK_FALSE(ri::IsFinisher(0));
}

TEST_CASE("rogue weapons: SCALE by the sword in hand, finisher and spin rows by the word, in arming order") {
    ri::Loadout l;
    REQUIRE(l.Arm("kokiri_edge", 1, false) == ri::Loadout::Armed::ok);
    REQUIRE(l.Arm("master_edge", 1, false) == ri::Loadout::Armed::ok);
    REQUIRE(l.Arm("finisher_edge", 1, false) == ri::Loadout::Armed::ok);
    REQUIRE(l.Arm("spin_edge", 1, false) == ri::Loadout::Armed::ok);
    const auto scale = [&](std::uint32_t weapon, std::uint32_t word, std::int32_t sum) {
        return ri::Scale(l.All(), Item::sword, sum, nullptr, ri::Blow{weapon, word});
    };
    CHECK(scale(1, kPlain, 1) == 2);                // Forest Edge L1 200 %: the Kokiri Sword's 1 -> 2
    CHECK(scale(1, kFinisher, 1) == 4);             // then Final Cut 200 %
    CHECK(scale(1, ri::kSpinStrength, 1) == 4);     // then Whirling Blade 200 %
    CHECK(scale(2, kPlain, 2) == 3);                // Sage's Edge L1 150 %: the Master Sword's 2 -> 3
    CHECK(scale(2, kFinisher, 2) == 6);
    CHECK(scale(3, kPlain, 4) == 4);                // Biggoron's Sword: no Goron Temper owned
    CHECK(scale(5, kFinisher, 1) == 2);             // a broken knife: only the family rows
    CHECK(scale(0, kFinisher, 1) == 2);             // weapon not known: no named sword, the family rows only (the
                                                    // game never asks: ItemOfWeapon(0) is no sword hit)
    CHECK(ri::Scale(l.All(), Item::sword, 1) == 1); // no word read: neither finisher nor spin
    CHECK(ri::Scale(l.All(), Item::hammer, 3, nullptr, ri::Blow{6, kFinisher}) == 3);
    l.Arm("great_edge", 3, false);
    CHECK(scale(3, kPlain, 4) == 7);                // Goron Temper L3 175 %: 4 -> 7
    CHECK(scale(4, kPlain, 4) == 7);                // the Giant's Knife too
    CHECK(ri::NeedsWord(l.All(), Item::sword, 1));
    CHECK_FALSE(ri::NeedsWord(l.All(), Item::hammer, 6));
    ri::Loadout k;
    k.Arm("kokiri_edge", 1, false);
    CHECK_FALSE(ri::NeedsWord(k.All(), Item::sword, 1));   // no finisher / spin row: the word is never read
    CHECK(ri::Effects(k.All(), Item::sword, 1).size() == 1);
    CHECK(ri::Effects(k.All(), Item::sword, 2).empty());
}

TEST_CASE("rogue weapons: every SCALE level adds at least +1 life on its weapon's plain hit (W1, W2)") {
    struct Case {
        std::string_view id;
        Item item;
        std::uint32_t weapon;
        std::uint32_t word;
        std::int32_t base;
    };
    for (const Case& c : {Case{"kokiri_edge", Item::sword, 1, kPlain, 1}, Case{"master_edge", Item::sword, 2, kPlain, 2},
                          Case{"great_edge", Item::sword, 3, kPlain, 4}, Case{"great_edge", Item::sword, 4, kPlain, 4},
                          Case{"finisher_edge", Item::sword, 1, kFinisher, 1},
                          Case{"spin_edge", Item::sword, 1, ri::kSpinStrength, 1},
                          Case{"stick_edge", Item::stick, 7, kPlain, 2}, Case{"hard_seeds", Item::slingshot, 0, 0, 1},
                          Case{"heavy_bombs", Item::bombs, 0, 0, 2}, Case{"keen_arrows", Item::bow, 0, 0, 2}}) {
        INFO(c.id << " weapon " << c.weapon);
        std::int32_t was = c.base;
        for (int level = 1; level <= 3; ++level) {
            ri::Loadout l;
            REQUIRE(l.Arm(c.id, level, false) == ri::Loadout::Armed::ok);
            const std::int32_t now = ri::Scale(l.All(), c.item, c.base, nullptr, ri::Blow{c.weapon, c.word});
            CHECK(now >= was + 1);
            was = now;
        }
    }
}

TEST_CASE("rogue weapons: Plan: Blast Finish only on a finisher, Volcano Hammer / Powder Stick on any blow") {
    ri::Loadout l;
    l.Arm("finish_blast", 3, false);
    l.Arm("blast_hammer", 3, false);
    l.Arm("blast_stick", 3, false);
    CHECK(ri::Plan(l.All(), Item::sword, ri::Blow{1, kPlain}, 7).Empty());
    CHECK(ri::Plan(l.All(), Item::sword, ri::Blow{1, ri::kSpinStrength}, 7).Empty());
    auto p = ri::Plan(l.All(), Item::sword, ri::Blow{2, kFinisher}, 7);
    REQUIRE(p.makes.size() == 1);
    CHECK(p.makes[0].row->id == "finish_blast");
    CHECK(p.makes[0].count == 1);
    p = ri::Plan(l.All(), Item::hammer, ri::Blow{6, kPlain}, 7);
    REQUIRE(p.makes.size() == 1);
    CHECK(p.makes[0].row->id == "blast_hammer");
    CHECK(ri::Strikes(l.All(), Item::hammer, 6));
    CHECK(ri::Strikes(l.All(), Item::sword, 1));
    CHECK(ri::NeedsWord(l.All(), Item::sword, 1));
    CHECK_FALSE(ri::NeedsWord(l.All(), Item::stick, 7));
    // Powder Stick L3: 67 % of the blows.
    int makes = 0;
    for (std::uint64_t s = 1; s <= 1000; ++s) {
        makes += ri::Plan(l.All(), Item::stick, ri::Blow{7, kPlain}, ri::Seed(3, 1, s, s)).makes.empty() ? 0 : 1;
    }
    CHECK(makes > 600);
    CHECK(makes < 740);
}

TEST_CASE("rogue weapons: swing keys (W8): one swing on 3 enemies = one make, two blows 600 ms apart = two") {
    ri::Spins swings{ri::kSwingGapMs};
    ri::Gate g;
    const auto blow = [&](std::uint64_t at) { return g.Make("blast_hammer", swings.Key(at), 1, 0, at); };
    CHECK(blow(1000));
    CHECK_FALSE(blow(1001));   // the same swing's second enemy
    CHECK_FALSE(blow(1016));   // and third
    CHECK(blow(1600));         // the next blow
    CHECK_FALSE(blow(1610));
    CHECK(blow(2200));
    // The keep that used to swallow every later blow (one address, renewed each try) is gone: ten blows, ten makes.
    int made = 0;
    for (std::uint64_t t = 10000; t < 16000; t += 600) made += blow(t) ? 1 : 0;
    CHECK(made == 10);
}

TEST_CASE("rogue weapons: a spin inside a running combo is a new spin (Key only on spin hits)") {
    ri::Spins spins;
    ri::Spins finishers;
    ri::Spins swings{ri::kSwingGapMs};
    const auto a = spins.Key(1000);
    CHECK(spins.Key(1100) == a);           // the same spin's next enemy
    // A combo's plain slashes and its finisher go to their own keys; the spin's key is not renewed by them.
    for (std::uint64_t t = 1400; t <= 2400; t += 250) swings.Key(t);
    const auto f = finishers.Key(2600);
    CHECK(finishers.Key(2610) == f);
    CHECK(spins.Key(2700) != a);           // the next spin, though sword hits ran on all along
    CHECK(finishers.Key(4000) != f);       // the next combo's finisher
}

TEST_CASE("rogue items: the dev command") {
    auto c = ri::ParseCommand("/rogue item bomb_arrows 3");
    REQUIRE(c);
    CHECK(c->kind == ri::Command::Kind::item);
    CHECK(c->id == "bomb_arrows");
    CHECK(c->level == 3);
    c = ri::ParseCommand("/rogue item razor_boomerang");
    REQUIRE(c);
    CHECK(c->level == 1);
    CHECK(ri::ParseCommand("/rogue item razor_boomerang 4")->kind == ri::Command::Kind::bad);
    CHECK(ri::ParseCommand("/rogue item")->kind == ri::Command::Kind::bad);
    CHECK(ri::ParseCommand("/rogue item off")->kind == ri::Command::Kind::off);
    c = ri::ParseCommand("/rogue cond 2");
    REQUIRE(c);
    CHECK(c->kind == ri::Command::Kind::cond);
    CHECK(c->type == 2);
    CHECK(ri::ParseCommand("/rogue cond 17")->kind == ri::Command::Kind::bad);
    CHECK(ri::ParseCommand("/rogue cond")->kind == ri::Command::Kind::bad);
    CHECK_FALSE(ri::ParseCommand("/rogue effect bomb_bloom"));   // the effects' own
    CHECK_FALSE(ri::ParseCommand("/rogue"));
    CHECK_FALSE(ri::ParseCommand("/rogueitem x"));
    CHECK(ri::Usage().find("frost_hook (trial)") != std::string::npos);   // (U2: trial whatever the proofs)
}

TEST_CASE("fix-rogue-cond-walk-0144: a cond ask waits for main, runs once it is known, gives up after the wait") {
    using A = ri::CondAsk;
    CHECK(ri::CondAskStep(false, 0) == A::wait);
    CHECK(ri::CondAskStep(false, ri::kCondWaitSteps - 1) == A::wait);
    CHECK(ri::CondAskStep(false, ri::kCondWaitSteps) == A::give_up);
    CHECK(ri::CondAskStep(false, ri::kCondWaitSteps + 5) == A::give_up);
    for (const int n : {0, 1, 60, ri::kCondWaitSteps - 1, ri::kCondWaitSteps, ri::kCondWaitSteps + 5})
        CHECK(ri::CondAskStep(true, n) == A::run);
    static_assert(ri::kCondWaitSteps == 120);
}

TEST_CASE("rogue weapons W2: effect rows act only on their .of row's made actors, an echo's blast never echoes") {
    ri::Loadout l;
    REQUIRE(l.Arm("bloom_powder", 2, false) == ri::Loadout::Armed::ok);
    REQUIRE(l.Arm("bloom_echo", 3, false) == ri::Loadout::Armed::ok);
    REQUIRE(l.Arm("ember_heart", 2, false) == ri::Loadout::Armed::ok);   // (live by the area carrier, P1)
    const ri::Blow bloom{ri::kWeaponNone, 0, "bomb_bloom"};
    CHECK(ri::Scale(l.All(), Item::effect, 3, nullptr, bloom) == CoopRogueEffects::Scaled(3, 150));
    CHECK(ri::Scale(l.All(), Item::effect, 3, nullptr, ri::Blow{ri::kWeaponNone, 0, "dins_ember"}) ==
          CoopRogueEffects::Scaled(3, 150));
    CHECK(ri::Scale(l.All(), Item::effect, 3, nullptr, ri::Blow{ri::kWeaponNone, 0, "chu_pack"}) == 3);
    CHECK(ri::Scale(l.All(), Item::effect, 3, nullptr, ri::Blow{ri::kWeaponNone, 0, "bloom_echo"}) == 3);  // no chain
    CHECK(ri::Scale(l.All(), Item::effect, 3, nullptr, ri::Blow{}) == 3);
    CHECK(ri::Scale(l.All(), Item::bombs, 3, nullptr, bloom) == 3);   // (our own bombs: not Bomb Bloom's)
    CHECK(ri::Effects(l.All(), Item::bombs).empty());
    const auto plan = ri::Plan(l.All(), Item::effect, bloom, 11);
    REQUIRE(plan.makes.size() == 1);
    CHECK(plan.makes[0].row->id == "bloom_echo");
    CHECK(plan.makes[0].row->on_hit.delay_ms == 400);
    CHECK(ri::Plan(l.All(), Item::effect, ri::Blow{ri::kWeaponNone, 0, "bloom_echo"}, 11).Empty());
    CHECK(ri::Plan(l.All(), Item::effect, ri::Blow{ri::kWeaponNone, 0, "twin_blast"}, 11).Empty());
    CHECK(ri::Strikes(l.All(), Item::effect, ri::kWeaponNone, "bomb_bloom"));
    CHECK_FALSE(ri::Strikes(l.All(), Item::effect, ri::kWeaponNone, "dins_ember"));
    CHECK_FALSE(ri::Strikes(l.All(), Item::bombs));
    CHECK_FALSE(ri::NeedsWord(l.All(), Item::effect, ri::kWeaponNone));
    // Once per bomb: the gate keyed by the made actor's address (one blast whatever it hits).
    ri::Gate g;
    CHECK(g.Make("bloom_echo", 0x1000, 1, 0, 100));
    CHECK_FALSE(g.Make("bloom_echo", 0x1000, 1, 0, 120));
    CHECK(g.Make("bloom_echo", 0x2000, 1, 0, 130));
    // Second Bloom L1: about 34 % of the hits.
    ri::Loadout one;
    one.Arm("bloom_echo", 1, false);
    int makes = 0;
    for (std::uint64_t s = 1; s <= 1000; ++s) {
        makes += ri::Plan(one.All(), Item::effect, bloom, ri::Seed(5, 1, s, s)).makes.empty() ? 0 : 1;
    }
    CHECK(makes > 270);
    CHECK(makes < 410);
}

TEST_CASE("design-rogue-stun-burn-0145 S1: a probe made this call is not read this call, on at act5 = watched to its end") {
    using Say = ri::CondWatch::Say;
    ri::CondWatch w;
    w.made_ms = 1000;
    CHECK(w.Next(true, false, 1000) == Say::none);   // the start's own call: the game has not run
    CHECK_FALSE(w.first);
    CHECK(w.Next(true, true, 1016) == Say::none);    // frame 1: after one game update
    CHECK(w.first);
    for (int f = 2; f < ri::CondWatch::kFrames; ++f) {
        CHECK(w.Next(true, true, 1000 + 16 * f) == Say::none);
        CHECK_FALSE(w.first);
    }
    CHECK(w.Next(true, true, 1080) == Say::act5);
    CHECK(w.watching);
    CHECK(w.Next(true, true, 3000) == Say::none);
    CHECK(w.Next(true, false, 5450) == Say::ended);
    CHECK(w.Ms(5450) == 4450);
    // Off at act5: no watch. The component gone at frame 1: act5 at once (act1 read there). Never ending: let go.
    ri::CondWatch off;
    off.Next(true, false, 0);
    for (int f = 1; f < ri::CondWatch::kFrames; ++f) off.Next(true, false, 0);
    CHECK(off.Next(true, false, 0) == Say::act5);
    CHECK_FALSE(off.watching);
    ri::CondWatch gone;
    gone.Next(true, false, 0);
    CHECK(gone.Next(false, false, 16) == Say::act5);
    CHECK(gone.first);
    ri::CondWatch stuck;
    for (int f = 0; f <= ri::CondWatch::kFrames; ++f) stuck.Next(true, true, 0);
    REQUIRE(stuck.watching);
    CHECK(stuck.Next(true, true, ri::CondWatch::kWatchMs) == Say::none);
    CHECK(stuck.Next(true, true, ri::CondWatch::kWatchMs + 1) == Say::lost);
    CHECK(stuck.Next(false, false, 1) == Say::lost);
}

TEST_CASE("design-rogue-conditions-0144: CondFor asks only what the enemy's own setting takes") {
    const auto by = [](std::optional<bool> frozen, std::optional<bool> stun, std::optional<bool> burn) {
        return [=](int t) -> std::optional<bool> {
            return t == 1 ? frozen : t == 6 ? stun : t == 0 ? burn : std::optional<bool>(false);
        };
    };
    CHECK(ri::CondFor(1, by(true, true, true)) == 1);              // takes ice: frozen
    // ice cannot hold it: the game's stun, once the stun is proven (COND6); before that nothing
    const std::optional<int> stun = CoopCondProofs::Live(CoopCondProofs::kStun) ? std::optional<int>(6) : std::nullopt;
    CHECK(ri::CondFor(1, by(false, true, true)) == stun);
    CHECK(ri::CondFor(1, by(std::nullopt, true, true)) == stun);   // (unreadable ice: the stun if that reads yes)
    CHECK_FALSE(ri::CondFor(1, by(false, false, true)));           // neither: nothing asked
    CHECK_FALSE(ri::CondFor(1, by(false, std::nullopt, true)));
    CHECK(ri::CondFor(0, by(false, true, true)) == 0);
    CHECK_FALSE(ri::CondFor(0, by(true, true, false)));            // burn refused: no stun fallback
    CHECK_FALSE(ri::CondFor(0, by(true, true, std::nullopt)));
    CHECK(ri::CondFor(6, by(false, true, false)) == 6);
    CHECK_FALSE(ri::CondFor(6, by(true, false, true)));
    CHECK_FALSE(ri::CondFor(2, by(true, true, true)));             // ElectricShock: refused (the fake says no)
}

TEST_CASE("rca-frost-real-hit-0144: our Link's arrow, seed and nut hits are told by the strength byte, not the held sword") {
    constexpr std::uint32_t kMaster = 2;   // (CoopPvpNative::kWeaponMaster)
    const auto link_hit = [&](std::uint32_t word) {
        ri::Hit h;
        h.target_enemy = true;
        h.by_our_link = true;
        h.weapon = kMaster;
        h.shot_cause = ri::ShotCauseOfWord(word);
        return ri::Attribute(h);
    };
    CHECK(link_hit(0x03010106) == ri::Item::bow);
    CHECK(link_hit(0x0301010e) == ri::Item::slingshot);
    CHECK(link_hit(0x03000001) == ri::Item::nuts);
    CHECK(link_hit(0x03010102) == ri::Item::sword);   // a plain slash
    CHECK(link_hit(0x03010302) == ri::Item::sword);   // a finisher
    CHECK(link_hit(0x03020302) == ri::Item::sword);   // a spin
    CHECK(link_hit(0x03010103) == ri::Item::sword);   // an unknown byte: the held weapon, as before
    CHECK_FALSE(ri::ShotCauseOfWord(0).has_value());
    CHECK(ri::IsBoomerangKind(0x00000001, 0x00000100));
    CHECK_FALSE(ri::IsBoomerangKind(0x00060001, 0x40040000));
    CHECK(ri::CauseMaskOf(2) == (1u << 2 | 1u << 3 | 1u << 4 | 1u << 5));   // every arrow
    CHECK(ri::CauseMaskOf(6) == 1u << 6);
    CHECK(ri::CauseMaskOf(0) == 0);
    // MAKE keys: an arrow's own address; none known: the hit's time (two arrows 600 ms apart: two keys), never a
    // held weapon's key or a shot's address
    CHECK(ri::ShotKey(0x1234, 1000) == 0x1234);
    CHECK(ri::ShotKey(0, 1000) != ri::ShotKey(0, 1600));
    const std::uint64_t top = ri::ShotKey(0, 1000) >> 60;
    CHECK(top == 4);
}

// design-rogue-item-upgrades-0144 P4 (U2): a hit the game counts 0 is told by the Life step's copy of the record it took
// (Life+0x1b20, a fake one here), never by the sum alone: a frame with no hit and the frame after a counted hit keep
// the copy, so they are no zero take.
TEST_CASE("rogue items P4: ZeroTakes tells a zero take from a frame with no hit by the step's taken copy") {
    namespace hr = CoopHitReplay;
    hr::TakenCopy before{};
    before[0] = 0x00060001;   // a kind word
    before[11] = 0xc21085f6;  // the hit place's x (record +0x27c)
    const auto print = [](const hr::TakenCopy& c) { return hr::Fingerprint(c); };
    constexpr std::uint64_t kEnemy = 0x7000001000, kOther = 0x7000002000;
    ri::ZeroTakes z;
    CHECK_FALSE(z.Took(kEnemy, print(before), 0));   // the first look only learns the copy
    CHECK_FALSE(z.Took(kEnemy, print(before), 0));   // a frame with no hit: the same copy
    hr::TakenCopy hook = before;
    hook[11] ^= 0x00001234u;                         // the hook's tip bit elsewhere: a new record
    CHECK(z.Took(kEnemy, print(hook), 0));           // ... the game counts it 0: a zero take
    CHECK_FALSE(z.Took(kEnemy, print(hook), 0));     // the next frame keeps it: once only
    hr::TakenCopy slash = hook;
    slash[11] ^= 0x00100000u;
    CHECK_FALSE(z.Took(kEnemy, print(slash), 3));    // a hit the game counts: no zero take, but learned
    CHECK_FALSE(z.Took(kEnemy, print(slash), 0));    // the frame after it: the same copy, no zero take
    hr::TakenCopy replay = slash;
    replay[0] ^= 1u;
    CHECK_FALSE(z.Took(kEnemy, print(replay), 0, true));   // a replay of ours (another player's hit): not ours
    CHECK_FALSE(z.Took(kEnemy, print(replay), 0));          // ... and learned
    CHECK_FALSE(z.Took(kEnemy, hr::kNoPrint, 0));           // not read: nothing learned
    CHECK(z.Took(kEnemy, print(before), -1));               // a new copy with a negative sum counts 0 too
    // each Life component on its own
    CHECK_FALSE(z.Took(kOther, print(hook), 0));
    CHECK(z.Took(kOther, print(slash), 0));
    CHECK_FALSE(z.Took(0, print(hook), 0));
    // bounded: past kMaxLives all are forgotten and learn again (no false take after it)
    for (std::uint64_t i = 1; i <= ri::ZeroTakes::kMaxLives + 1; ++i) z.Took(0x100 * i, print(before), 0);
    CHECK(z.Size() <= ri::ZeroTakes::kMaxLives);
    CHECK_FALSE(z.Took(kEnemy, print(hook), 0));
}

TEST_CASE("rogue items P4: AttributeZero: our hook / nut on an enemy, an enemy's strike on our shield or Nayru's Love") {
    ri::ZeroHit hook;
    hook.target_enemy = true;
    hook.shot_cause = 10;
    CHECK(ri::AttributeZero(hook) == Item::hookshot);
    ri::ZeroHit nut = hook;
    nut.shot_cause = ri::ShotCauseOfWord(0x03000001);   // the nut's strength byte (it names our Link)
    CHECK(ri::AttributeZero(nut) == Item::nuts);
    ri::ZeroHit boomerang = hook;
    boomerang.shot_cause = 9;                            // a 0 boomerang hit stays as today (U5)
    CHECK(ri::AttributeZero(boomerang) == Item::none);
    ri::ZeroHit not_enemy = hook;
    not_enemy.target_enemy = false;                      // a player, a copy, a form: never
    CHECK(ri::AttributeZero(not_enemy) == Item::none);
    ri::ZeroHit unknown;
    unknown.target_enemy = true;                         // no shot of ours named
    CHECK(ri::AttributeZero(unknown) == Item::none);
    ri::ZeroHit guard;
    guard.on_our_link = true;
    guard.attacker_enemy = true;
    CHECK(ri::AttributeZero(guard) == Item::shield);
    guard.nayru_up = true;
    CHECK(ri::AttributeZero(guard) == Item::nayrus_love);
    guard.attacker_enemy = false;                        // a player's or copy's strike on our Link: never
    CHECK(ri::AttributeZero(guard) == Item::none);
    CHECK(ri::IsZeroItem(Item::hookshot));
    CHECK(ri::IsZeroItem(Item::shield));
    CHECK_FALSE(ri::IsZeroItem(Item::boomerang));
}

TEST_CASE("rogue items P4: zero rows arm by the dev command, are seen by AnyZeroRow, and plan on their item") {
    ri::Loadout l;
    CHECK(l.Arm("razor_boomerang", 1, false) == ri::Loadout::Armed::ok);
    CHECK_FALSE(ri::AnyZeroRow(l.All()));
    for (const std::string_view id : {"blast_hook", "storm_hook", "frost_hook", "thunder_nut", "frost_guard",
                                      "nayrus_rebuke"}) {
        INFO(id);
        CHECK(l.Arm(id, 1, false) == (ra::Find(id)->live ? ri::Loadout::Armed::ok : ri::Loadout::Armed::not_live));
        CHECK(l.Arm(id, 3, true) == ri::Loadout::Armed::ok);
    }
    CHECK(ri::AnyZeroRow(l.All()));
    // frost_guard at level 3 (100 %): a shield strike plans its freeze, on the attacker
    const ri::Strike guard = ri::Plan(l.All(), Item::shield, ri::Blow{}, 1);
    REQUIRE(guard.conds.size() == 1);
    CHECK(guard.conds[0].row->id == "frost_guard");
    CHECK(guard.conds[0].row->on_hit.on_attacker);
    // the hook: its blast and its element's cond (one element per item in a run; the dev arms both)
    const ri::Strike hook = ri::Plan(l.All(), Item::hookshot, ri::Blow{}, 1);
    CHECK(hook.makes.size() == 1);
    CHECK_FALSE(hook.conds.empty());
    for (const auto& c : hook.conds) CHECK_FALSE(c.row->on_hit.on_attacker);
}

TEST_CASE("design-trial-hero-kits-0153: a kit's bonus counts at every level, on hits of 1 too, and Bomb Bloom's bombs") {
    struct Case {
        std::string_view id;
        Item item;
        std::int32_t base;
    };
    for (const Case& c : {Case{"kit_sword", Item::sword, 1}, Case{"kit_seeds", Item::slingshot, 1},
                          Case{"kit_arrows", Item::bow, 2}, Case{"kit_bombs", Item::bombs, 2},
                          Case{"kit_stick", Item::stick, 2}, Case{"kit_hammer", Item::hammer, 4}}) {
        for (int level = 1; level <= 5; ++level) {
            CAPTURE(c.id);
            CAPTURE(level);
            ri::Loadout l;
            REQUIRE(l.Arm(c.id, level, false) == ri::Loadout::Armed::ok);
            std::uint32_t carry = 0;
            std::int64_t all = 0;
            for (int i = 0; i < 100; ++i) {
                const std::int32_t hit = ri::Scale(l.All(), c.item, c.base, nullptr, {}, &carry);
                CHECK(hit >= c.base);
                all += hit;
            }
            CHECK(all == c.base * (100 + 10 * level));
            CHECK(ri::Scale(l.All(), c.item, 0, nullptr, {}, &carry) == 0);
            CHECK(ri::Scale(l.All(), Item::boomerang, 7, nullptr, {}, &carry) == 7);
        }
    }
    ri::Loadout l;
    REQUIRE(l.Arm("kit_bombs", 5, false) == ri::Loadout::Armed::ok);
    CHECK(ri::Scale(l.All(), Item::effect, 4, nullptr, ri::Blow{ri::kWeaponNone, 0, "bomb_bloom"}) == 6);
    CHECK(ri::Scale(l.All(), Item::effect, 4, nullptr, ri::Blow{ri::kWeaponNone, 0, "chu_pack"}) == 4);
    CHECK(ri::Scale(l.All(), Item::effect, 4) == 4);
    // an ordinary row beside it rounds as before
    ri::Loadout seeds;
    seeds.Arm("hard_seeds", 1, false);
    std::uint32_t carry = 50;
    CHECK(ri::Scale(seeds.All(), Item::slingshot, 1, nullptr, {}, &carry) == 2);
    CHECK(carry == 50);
}
