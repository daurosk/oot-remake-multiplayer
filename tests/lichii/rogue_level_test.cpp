// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage: the level rules (lichii/hook/coop_rogue_level.h; reports/design-rogue-levelup.md 4.0, phase P0).
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <set>
#include <vector>

#include "coop_cheat_give.h"
#include "coop_rogue_arsenal.h"
#include "coop_rogue_grants.h"
#include "coop_rogue_level.h"
#include "coop_rogue_waves.h"

namespace {

namespace lv = CoopRogueLevel;
using lv::Kind;

// A 6-row fake table (P0 only; the real one is coop_rogue_arsenal.h + P3's grant rows) and its 3 fillers.
constexpr std::array<lv::Row, 9> kTable{{
    {1, Kind::weapon, 5, lv::kAgesBoth, 0, 0, 0, false, "Bomb Bloom"},
    {2, Kind::weapon, 5, lv::kAgeAdult, 0, 0, 0, false, "Fire Arrow"},
    {3, Kind::ability, 3, lv::kAgesBoth, 0, 0, 0, false, "Nayru Shell"},
    {4, Kind::combo, 1, lv::kAgesBoth, 0, 1, 3, false, "Bomb Shell"},
    {5, Kind::grant, 1, lv::kAgesBoth, 2, 0, 0, false, "Heart Container"},
    {6, Kind::grant, 1, lv::kAgeChild, 1, 0, 0, false, "Slingshot"},
    {7, Kind::grant, 1, lv::kAgesBoth, 0, 0, 0, true, "Heart Refill"},
    {8, Kind::grant, 1, lv::kAgesBoth, 0, 0, 0, true, "Magic Refill"},
    {9, Kind::grant, 1, lv::kAgesBoth, 0, 0, 0, true, "Ammo Refill"},
}};

std::uint32_t Formula(int l, int p) {
    const int b = 6 + 5 * (l - 1) + ((l - 1) * (l - 1)) / 2;
    return static_cast<std::uint32_t>(b * (10 + 6 * (p - 1)) / 10) * lv::NeedTenthsFor(l) / 10;
}

std::vector<std::uint8_t> Ids(const std::vector<lv::Offer>& o) {
    std::vector<std::uint8_t> v;
    for (const auto& x : o) v.push_back(x.id);
    return v;
}

}  // namespace

TEST_CASE("rogue level: the curve L1..30 for 1, 2, 4 and 16 players") {
    // build-trial-xp-strength-0152: the curve x 2 to leave L1-L2 (as before, review-0144-kw), ramping to x 10.9 from L11
    // (kills give cost x tier x LifePct, which grows with the wave).
    CHECK(lv::NeedTenthsFor(0) == 20);
    CHECK(lv::NeedTenthsFor(2) == 20);
    CHECK(lv::NeedTenthsFor(3) == 24);
    CHECK(lv::NeedTenthsFor(10) == 96);
    CHECK(lv::NeedTenthsFor(11) == 109);
    CHECK(lv::NeedTenthsFor(30) == 109);
    for (int l = 2; l <= 30; ++l) CHECK(lv::NeedTenthsFor(l) >= lv::NeedTenthsFor(l - 1));
    CHECK(lv::NeedFor(1, 1) == 6 * 2);
    CHECK(lv::NeedFor(2, 1) == 11 * 2);
    CHECK(lv::NeedFor(3, 1) == 18 * 24 / 10);   // 43
    CHECK(lv::NeedFor(10, 1) == 91 * 96 / 10);
    CHECK(lv::NeedFor(30, 1) == 571 * 109 / 10);
    CHECK(lv::NeedFor(1, 2) == 9 * 2);
    CHECK(lv::NeedFor(1, 4) == 16 * 2);
    CHECK(lv::NeedFor(1, 16) == 60 * 2);
    CHECK(lv::NeedFor(30, 16) == 5710 * 109 / 10);
    for (int p : {1, 2, 4, 16}) {
        for (int l = 1; l <= 30; ++l) {
            CHECK(lv::NeedFor(l, p) == Formula(l, p));
            if (l > 1) CHECK(lv::NeedFor(l, p) > lv::NeedFor(l - 1, p));
        }
    }
    CHECK(lv::NeedFor(0, 0) == lv::NeedFor(1, 1));     // (clamped)
    CHECK(lv::NeedFor(1, 99) == lv::NeedFor(1, 16));
}

TEST_CASE("rogue level: XP carries over and several levels fall due at once") {
    lv::Progress p;
    CHECK(lv::AddXp(p, 5, 1) == 0);
    CHECK(p.level == 1);
    CHECK(p.xp_into == 5);
    CHECK(lv::AddXp(p, 7 + 22 + 43 + 6, 1) == 3);    // 12, 22, 43 needed (x 2, x 2, x 2.4)
    CHECK(p.level == 4);
    CHECK(p.xp_into == 6);
    // the party size taken when a level begins
    lv::Progress q;
    CHECK(lv::AddXp(q, lv::NeedFor(1, 1), 2) == 1);
    CHECK(q.party == 2);
    CHECK(lv::AddXp(q, lv::NeedFor(2, 2) - 1, 1) == 0);   // (level 2 began with 2 players: its need is the 2-player one)
    CHECK(lv::AddXp(q, 1, 1) == 1);
    CHECK(q.party == 1);
}

TEST_CASE("rogue level: the same seed gives the same offers, another player, level or reroll others") {
    lv::Me me;
    const auto a = lv::Roll(42, 1, 3, 0, me, kTable);
    CHECK(a == lv::Roll(42, 1, 3, 0, me, kTable));
    REQUIRE(a.size() == 3);
    const std::set<std::uint8_t> distinct{a[0].id, a[1].id, a[2].id};
    CHECK(distinct.size() == 3);
    int differ = 0;
    for (std::uint64_t seed = 1; seed < 40; ++seed) {
        if (Ids(lv::Roll(seed, 1, 3, 0, me, kTable)) != Ids(lv::Roll(seed, 2, 3, 0, me, kTable))) ++differ;
        if (Ids(lv::Roll(seed, 1, 3, 0, me, kTable)) != Ids(lv::Roll(seed, 1, 3, 1, me, kTable))) ++differ;
    }
    CHECK(differ > 20);
    CHECK(lv::Seed(7, 2, 3, 1) == (7ull ^ (2ull * lv::kGolden) ^ (3ull << 8) ^ 1ull));
}

TEST_CASE("rogue level: slot, age, cap and max-level rules") {
    lv::Me child;
    CHECK(lv::Weight(kTable[1], child, kTable) == 0);   // Fire Arrow: adult only
    CHECK(lv::Weight(kTable[5], child, kTable) == 10);  // Slingshot: child
    lv::Me adult;
    adult.age = lv::kAgeAdult;
    CHECK(lv::Weight(kTable[1], adult, kTable) == 10);
    CHECK(lv::Weight(kTable[5], adult, kTable) == 0);
    lv::Me full;
    full.weapon_slots = 1;
    full.owned = {{1, 2}};
    CHECK(lv::Weight(kTable[1], full, kTable) == 0);    // no free weapon slot for a new one
    full.age = lv::kAgeAdult;
    CHECK(lv::Weight(kTable[1], full, kTable) == 0);
    CHECK(lv::Weight(kTable[0], full, kTable) == 20);   // an upgrade of mine: x2
    lv::Me maxed;
    maxed.owned = {{1, 5}, {5, 2}};
    CHECK(lv::Weight(kTable[0], maxed, kTable) == 0);   // at max level
    CHECK(lv::Weight(kTable[4], maxed, kTable) == 0);   // grant at its cap
    lv::Me low;
    low.hearts_low = true;
    CHECK(lv::Weight(kTable[4], low, kTable) == 20);    // grant x2 at or below half hearts
    CHECK(lv::Weight(kTable[0], low, kTable) == 10);
    for (int i = 6; i < 9; ++i) CHECK(lv::Weight(kTable[i], low, kTable) == 0);   // fillers never drawn
}

TEST_CASE("rogue level: dev '/rogue offer' puts a row in slot 1 only where the roll's rules allow it") {
    lv::Me child;
    auto offers = lv::Roll(7, 1, 2, 0, child, lv::Table());
    REQUIRE(offers.size() == 3);
    const auto rolled = offers;
    CHECK(lv::ForceFirst(offers, lv::kGrantFairy, child, lv::Table()).empty());   // (no fairy held: offered)
    REQUIRE(offers.size() == 3);
    CHECK(offers[0].id == lv::kGrantFairy);
    CHECK(offers[0].weight == 10);
    CHECK(offers[1] == rolled[0]);   // (the rolled others after it, the last dropped)
    CHECK(offers[2] == rolled[1]);
    std::vector<lv::Offer> has{{lv::kGrantFairy, 10}, {1, 10}, {2, 10}};   // (rolled already: moved, not twice)
    std::vector<lv::Offer> two{{1, 10}, {lv::kGrantFairy, 10}, {2, 10}};
    CHECK(lv::ForceFirst(two, lv::kGrantFairy, child, lv::Table()).empty());
    CHECK(two == has);
    lv::Me held;   // (a fairy in a bottle now: the roll offers none, nor does the dev command)
    held.owned = {{lv::kGrantFairy, 1}};
    auto keep = rolled;
    CHECK(lv::ForceFirst(keep, lv::kGrantFairy, held, lv::Table()).find("held now") != std::string::npos);
    CHECK(keep == rolled);
    CHECK(lv::ForceFirst(keep, lv::kGrantBow, child, lv::Table()) == "not for this age");   // (Bow: adult only)
    CHECK(lv::ForceFirst(keep, lv::kFillerHeart, child, lv::Table()).find("no card row") == 0);
    CHECK(lv::ForceFirst(keep, 0, child, lv::Table()).find("no card row") == 0);
    CHECK(keep == rolled);
}

TEST_CASE("rogue level: combo weight and the combo row itself") {
    lv::Me me;
    me.owned = {{1, 1}};
    CHECK(lv::Weight(kTable[2], me, kTable) == 30);     // Nayru Shell pairs with my Bomb Bloom: x3
    CHECK(lv::Weight(kTable[0], me, kTable) == 20);     // owned x2 (its partner is not mine)
    CHECK(lv::Weight(kTable[3], me, kTable) == 0);      // the combo needs both partners
    me.owned = {{1, 1}, {3, 1}};
    CHECK(lv::Weight(kTable[0], me, kTable) == 60);     // owned x2, pairs with my Nayru Shell x3
    CHECK(lv::Weight(kTable[3], me, kTable) == 0);      // appendix A4: both partners at max level first
    me.owned = {{1, 5}, {3, 2}};
    CHECK(lv::Weight(kTable[3], me, kTable) == 0);
    me.owned = {{1, 5}, {3, 3}};
    CHECK(lv::Weight(kTable[3], me, kTable) == 10);
}

TEST_CASE("rogue level: a combo I own replaced its partners (appendix A4)") {
    lv::Me me;
    me.age = lv::kAgeAdult;
    me.weapon_slots = 1;
    me.owned = {{1, 4}, {3, 3}, {4, 1}};               // Bomb Bloom below max, but Bomb Shell replaced it
    CHECK(lv::Weight(kTable[0], me, kTable) == 0);      // never offered again (it would arm beside the combo)
    CHECK(lv::Weight(kTable[2], me, kTable) == 0);
    CHECK(lv::Weight(kTable[1], me, kTable) == 10);     // its weapon slot is free again
    me.owned = {{1, 4}, {3, 3}};
    CHECK(lv::Weight(kTable[1], me, kTable) == 0);      // without the combo Bomb Bloom holds the one slot
}

TEST_CASE("rogue level: fillers fill a short roll in table order, auto-pick takes the highest weight") {
    lv::Me me;
    me.age = lv::kAgeAdult;
    me.owned = {{1, 5}, {2, 5}, {3, 3}, {5, 2}};       // only the combo is left
    const auto o = lv::Roll(9, 1, 2, 0, me, kTable);
    REQUIRE(o.size() == 3);
    CHECK(o[0] == lv::Offer{4, 10});
    CHECK(o[1] == lv::Offer{7, 0});
    CHECK(o[2] == lv::Offer{8, 0});
    me.owned = {{1, 5}, {2, 5}, {3, 3}, {4, 1}, {5, 2}};
    CHECK(Ids(lv::Roll(9, 1, 2, 0, me, kTable)) == std::vector<std::uint8_t>{7, 8, 9});
    const std::vector<lv::Offer> ties{{1, 10}, {2, 30}, {3, 30}};
    CHECK(lv::AutoPick(ties) == 1);
    CHECK(lv::AutoPick(std::vector<lv::Offer>{}) == -1);
    CHECK(lv::AutoPick(std::vector<lv::Offer>{{7, 0}, {8, 0}}) == 0);
}

// ---- P1 (build-rogue-levelup-p1) ----

TEST_CASE("rogue level P1: the one table is the arsenal's live rows by index + 1, P3's grant rows, the three fillers") {
    const auto table = lv::Table();
    std::size_t live = 0;
    for (const auto& a : CoopRogueArsenal::kRows) live += a.live && !a.trial ? 1 : 0;   // (P1b: item rows too)
    REQUIRE(table.size() == live + 15 + 3);   // (P3's nine grant rows, the weapon upgrades' four arms, P2's fairy,
                                              // build-trial-child-start-0144's Adult Link)
    std::set<std::uint8_t> ids;
    for (const auto& r : table) {
        CHECK(ids.insert(r.id).second);   // (unique)
        CHECK_FALSE(r.name.empty());
        if (r.filler || r.kind == lv::Kind::grant) continue;
        const auto& a = CoopRogueArsenal::kRows[r.id - 1u];
        CHECK(a.live);
        CHECK_FALSE(a.trial);
        CHECK(lv::ArsenalId(r.id) == a.id);
        CHECK(r.name == a.name);
        CHECK(r.max_level == a.max_level);
    }
    CHECK(lv::Find(1) != nullptr);                 // bomb_bloom: the first row, live
    CHECK(lv::ArsenalId(1) == "bomb_bloom");
    CHECK(lv::Find(2) != nullptr);                 // megaton_tremor: live by the area carrier (design-trial-cool-abilities-0152 P1)
    CHECK(lv::ArsenalId(2) == "megaton_tremor");
    CHECK(table[table.size() - 3].id == lv::kFillerHeart);
    CHECK(table[table.size() - 2].id == lv::kFillerMagic);
    CHECK(table[table.size() - 1].id == lv::kFillerAmmo);
    CHECK(lv::Find(lv::kFillerHeart)->filler);
    CHECK(lv::ArsenalId(lv::kFillerHeart).empty());
    CHECK(lv::Find(0) == nullptr);
    CHECK(lv::Find(200) == nullptr);
    // A roll from the real table: three distinct rows, none of them a trial row.
    lv::Me me;
    const auto offers = lv::Roll(42, 1, 2, 0, me, table);
    REQUIRE(offers.size() == 3);
    CHECK(std::set<std::uint8_t>{offers[0].id, offers[1].id, offers[2].id}.size() == 3);
    for (const auto& o : offers) CHECK(lv::Find(o.id) != nullptr);
}

TEST_CASE("rogue level P1: the picks value round trip at 30 rows, and bad bytes") {
    lv::Picks p;
    p.choosing = true;
    p.answered = 31;
    for (int i = 0; i < 30; ++i) p.rows.emplace_back(static_cast<std::uint8_t>(i + 1), static_cast<std::uint8_t>(i % 5 + 1));
    const auto b = lv::PackPicks(p);
    CHECK(b.size() == 63);   // (design 3: at most 63 bytes)
    CHECK(b[0] == lv::kPicksVersion);
    CHECK(b[1] == lv::kPicksChoosing);
    CHECK(b[2] == 31);
    const auto back = lv::UnpackPicks(b);
    REQUIRE(back.has_value());
    CHECK(*back == p);
    lv::Picks more = p;
    more.rows.emplace_back(77, 1);   // a 31st row is left out
    CHECK(lv::PackPicks(more).size() == 63);
    lv::Picks none;
    const auto e = lv::PackPicks(none);
    CHECK(e == std::vector<std::uint8_t>{1, 0, 1});
    CHECK(*lv::UnpackPicks(e) == none);
    CHECK_FALSE(lv::UnpackPicks({}).has_value());                                     // cleared
    CHECK_FALSE(lv::UnpackPicks(std::vector<std::uint8_t>{1, 0}).has_value());        // short
    CHECK_FALSE(lv::UnpackPicks(std::vector<std::uint8_t>{1, 0, 2, 5}).has_value());  // odd
    CHECK_FALSE(lv::UnpackPicks(std::vector<std::uint8_t>{0, 0, 2}).has_value());     // version 0
    std::vector<std::uint8_t> big(3 + 2 * 31, 1);
    CHECK_FALSE(lv::UnpackPicks(big).has_value());                                    // past 30 rows
    CHECK(lv::UnpackPicks(std::vector<std::uint8_t>{1, 0, 0})->answered == 1);
}

TEST_CASE("rogue level P1: a pick takes its row one level up, a filler is not kept, the watchers' gains") {
    lv::Picks p;
    CHECK(lv::Take(p, 1) == 1);
    CHECK(lv::Take(p, 1) == 2);
    CHECK(lv::Take(p, lv::kFillerHeart) == 1);
    CHECK(p.rows.size() == 1);
    CHECK(p.Level(1) == 2);
    const lv::Row* bomb = lv::Find(1);
    REQUIRE(bomb != nullptr);
    for (int i = 0; i < 10; ++i) lv::Take(p, 1);
    CHECK(p.Level(1) == bomb->max_level);   // (never past the row's max)
    CHECK(lv::Take(p, 200) == 1);           // (an unknown id: nothing kept)
    CHECK(p.rows.size() == 1);
    lv::Picks was;
    was.rows = {{1, 2}, {6, 1}};
    lv::Picks now;
    now.rows = {{1, 3}, {6, 1}, {9, 1}};
    const auto g = lv::Gained(was, now);
    REQUIRE(g.size() == 2);
    CHECK(g[0] == std::pair<std::uint8_t, std::uint8_t>{1, 3});
    CHECK(g[1] == std::pair<std::uint8_t, std::uint8_t>{9, 1});
    CHECK(lv::Gained(now, now).empty());
    const lv::Me me = lv::MeOf(now, lv::kAgeAdult, true);
    CHECK(me.age == lv::kAgeAdult);
    CHECK(me.hearts_low);
    CHECK(me.Owned(1) == 3);
    CHECK(me.Owned(9) == 1);
}

TEST_CASE("rogue level P1: what a player owes: a joiner at most 5 picks, the older dropped") {
    lv::Ledger host;
    CHECK(host.Due(1).empty());
    CHECK(host.Due(2) == std::vector<int>{2});
    CHECK(host.Due(2).empty());
    CHECK(host.Due(5) == std::vector<int>{3, 4, 5});   // (several at once: one pick each)
    CHECK(host.Dropped() == 0);
    lv::Ledger late;
    CHECK(late.Due(4) == std::vector<int>{2, 3, 4});   // joined at level 4: 3 owed
    CHECK(late.Dropped() == 0);
    lv::Ledger later;
    CHECK(later.Due(9) == std::vector<int>{5, 6, 7, 8, 9});   // level 9: 8 owed, capped at 5 (the newest)
    CHECK(later.Dropped() == 3);
    CHECK(later.Due(10) == std::vector<int>{10});
    lv::Ledger edge;
    CHECK(edge.Due(6) == std::vector<int>{2, 3, 4, 5, 6});
    CHECK(edge.Dropped() == 0);
}

TEST_CASE("trial-midrun P4: a rejoin of the same run keeps my picks and owes only later levels") {
    lv::Kept kept;
    CHECK_FALSE(kept.For(0));   // (nothing kept)
    CHECK_FALSE(kept.For(77));
    kept.run_id = 77;
    CHECK(kept.For(77));
    CHECK_FALSE(kept.For(78));   // (another run)
    kept.picks.rows = {{lv::kGrantHeart, 2}};
    CHECK(kept.Began(77));
    CHECK(kept.Began(77));   // (the first rejoin was given up on its way: the next one still has my picks)
    CHECK(kept.picks.Level(lv::kGrantHeart) == 2);
    CHECK_FALSE(kept.Began(78));
    CHECK_FALSE(kept.For(77));   // (another run began: dropped)
    CHECK(kept.picks.rows.empty());
    lv::Ledger same{6};
    CHECK(same.Due(6).empty());   // (rejoined at the level answered: nothing owed)
    CHECK(same.Dropped() == 0);
    CHECK(same.Due(7) == std::vector<int>{7});
    lv::Ledger later{6};
    CHECK(later.Due(9) == std::vector<int>{7, 8, 9});
    CHECK(later.Dropped() == 0);
    lv::Ledger long_away{6};
    CHECK(long_away.Due(14) == std::vector<int>{10, 11, 12, 13, 14});   // (the cap of 5 holds)
    CHECK(long_away.Dropped() == 3);
    lv::Ledger none{1};   // (left before any pick: as a joiner)
    CHECK(none.Due(4) == std::vector<int>{2, 3, 4});
}

TEST_CASE("trial-midrun P4: the gifts my kept picks stand for: every grant level from 1, arsenal rows none") {
    std::uint8_t ice = 0, other = 0;
    for (const lv::Row& r : lv::Table()) {
        if (lv::ArsenalId(r.id) == "ice_arrow") ice = r.id;
        else if (other == 0 && !lv::ArsenalId(r.id).empty()) other = r.id;
    }
    REQUIRE(ice != 0);
    REQUIRE(other != 0);
    lv::Picks p;
    p.rows = {{lv::kGrantHeart, 2}, {other, 3}, {lv::kGrantBombs, 3}, {ice, 2}, {lv::kGrantAdult, 1}};
    const std::vector<std::pair<std::uint8_t, int>> want{
        {lv::kGrantHeart, 1}, {lv::kGrantHeart, 2}, {lv::kGrantBombs, 1},    {lv::kGrantBombs, 2},
        {lv::kGrantBombs, 3}, {lv::kGrantIceArrow, 1}, {lv::kGrantAdult, 1}};
    CHECK(lv::GiftsOf(p) == want);
    CHECK(lv::GiftsOf(lv::Picks{}).empty());
}

TEST_CASE("rogue level P1: the shield takes an enemy's hit on my Link while my pick is open, nothing else") {
    CHECK(lv::ShieldTakes(8, true, true, true) == 0);
    CHECK(lv::ShieldTakes(8, false, true, true) == 8);    // pick closed
    CHECK(lv::ShieldTakes(8, true, false, true) == 8);    // not my Link
    CHECK(lv::ShieldTakes(8, true, true, false) == 8);    // a player's hit (PvP)
    CHECK(lv::ShieldTakes(-4, true, true, true) == -4);   // a heal
}

// ---- design-rogue-item-upgrades P1b: item rows in the roll ----

namespace {

// Fake item rows (numbers here are the test's own: boomerang 3, bow 5) and one weapon row.
constexpr std::uint8_t kBoomerang = 3, kBow = 5;
constexpr std::array<lv::Row, 6> kItemTable{{
    {1, Kind::weapon, 5, lv::kAgesBoth, 0, 0, 0, false, "Bomb Bloom", lv::kNoItem, lv::kNoElement},
    {10, Kind::item, 3, lv::kAgeChild, 0, 0, 0, false, "Razor Boomerang", kBoomerang, lv::kNoElement},
    {11, Kind::item, 3, lv::kAgesBoth, 0, 0, 0, false, "Frost Boomerang", kBoomerang, 1},
    {12, Kind::item, 3, lv::kAgesBoth, 0, 0, 0, false, "Flame Boomerang", kBoomerang, 2},
    {13, Kind::item, 3, lv::kAgesBoth, 0, 0, 0, false, "Bomb Arrows", kBow, lv::kNoElement},
    {14, Kind::item, 3, lv::kAgeAdult, 0, 0, 0, false, "Hawkeye Arrows", kBow, lv::kNoElement},
}};

}  // namespace

TEST_CASE("rogue level P1b: an item row is offered only while my inventory has its item") {
    lv::Me me;   // (child, no items)
    for (std::size_t i = 1; i < kItemTable.size(); ++i) CHECK(lv::Weight(kItemTable[i], me, kItemTable) == 0);
    me.items = 1u << kBoomerang;
    CHECK(lv::Weight(kItemTable[1], me, kItemTable) == 10);
    CHECK(lv::Weight(kItemTable[2], me, kItemTable) == 10);
    CHECK(lv::Weight(kItemTable[4], me, kItemTable) == 0);   // Bomb Arrows: no bow, never offered
    CHECK(me.HasItem(kBoomerang));
    CHECK_FALSE(me.HasItem(kBow));
    CHECK_FALSE(me.HasItem(lv::kNoItem));
    // A roll on many seeds: never a bow row without a bow.
    for (std::uint64_t seed = 1; seed < 200; ++seed) {
        for (const auto& o : lv::Roll(seed, 1, 2, 0, me, kItemTable)) {
            CHECK(o.id != 13);
            CHECK(o.id != 14);
        }
    }
    // Lost the item (bombs spent, a bag gone): an owned row is not offered again.
    me.items = 0;
    me.owned = {{10, 1}};
    CHECK(lv::Weight(kItemTable[1], me, kItemTable) == 0);
}

TEST_CASE("rogue level P1b: one element per item, x2 for another row of the same item, no slot, ages") {
    lv::Me me;
    me.items = (1u << kBoomerang) | (1u << kBow);
    me.owned = {{11, 1}};   // Frost Boomerang
    CHECK(lv::Weight(kItemTable[2], me, kItemTable) == 20);   // its own upgrade: x2 (no other row of the item)
    CHECK(lv::Weight(kItemTable[3], me, kItemTable) == 0);    // Flame Boomerang: the boomerang has its element
    CHECK(lv::Weight(kItemTable[1], me, kItemTable) == 20);   // Razor: another row of my boomerang x2
    CHECK(lv::Weight(kItemTable[4], me, kItemTable) == 10);   // Bomb Arrows: another item, plain
    me.owned = {{10, 1}, {11, 2}};
    CHECK(lv::Weight(kItemTable[1], me, kItemTable) == 40);   // owned x2, the item's other row x2
    CHECK(lv::Weight(kItemTable[3], me, kItemTable) == 0);
    me.owned = {{10, 3}};
    CHECK(lv::Weight(kItemTable[1], me, kItemTable) == 0);    // at max level
    CHECK(lv::Weight(kItemTable[2], me, kItemTable) == 20);   // an element row after a plain one: allowed
    // Item rows hold no weapon/ability slot.
    lv::Me full;
    full.items = 1u << kBoomerang;
    full.weapon_slots = 0;
    full.ability_slots = 0;
    CHECK(lv::Weight(kItemTable[0], full, kItemTable) == 0);
    CHECK(lv::Weight(kItemTable[1], full, kItemTable) == 10);
    // Ages: Hawkeye Arrows adult, Razor Boomerang child.
    lv::Me adult;
    adult.age = lv::kAgeAdult;
    adult.items = (1u << kBoomerang) | (1u << kBow);
    CHECK(lv::Weight(kItemTable[5], adult, kItemTable) == 10);
    CHECK(lv::Weight(kItemTable[1], adult, kItemTable) == 0);
    lv::Me child;
    child.items = adult.items;
    CHECK(lv::Weight(kItemTable[5], child, kItemTable) == 0);
    // MeOf carries the items.
    const lv::Me m = lv::MeOf(lv::Picks{}, lv::kAgeChild, false, {}, 1u << kBow);
    CHECK(m.HasItem(kBow));
}

TEST_CASE("rogue level P1b: the real table's item rows: live ones by index + 1 with their item, trial ones never") {
    namespace ar = CoopRogueArsenal;
    int items = 0;
    for (std::size_t i = 0; i < ar::kRows.size(); ++i) {
        const auto& a = ar::kRows[i];
        if (a.kind != ar::Kind::item) continue;
        ++items;
        const lv::Row* r = lv::Find(static_cast<std::uint8_t>(i + 1));
        // Every item row's item is one my inventory can be read for (coop_rogue_grants ItemFlagsOf).
        // (W2 effect rows: no item; they go by their .of row, tested below)
        if (a.item != ar::Item::effect) {
            CHECK_MESSAGE(!CoopRogueGrants::ItemFlagsOf(static_cast<std::uint8_t>(a.item)).empty(), std::string(a.id));
        }
        if (!a.live || a.trial) {
            CHECK_MESSAGE(r == nullptr, std::string(a.id));
            continue;
        }
        REQUIRE_MESSAGE(r != nullptr, std::string(a.id));
        CHECK(r->kind == lv::Kind::item);
        CHECK(r->item == static_cast<std::uint8_t>(a.item));
        CHECK((r->element == lv::kNoElement) == (a.element == ar::Element::none));
    }
    CHECK(items > 0);
    // Owner check P1b: Bomb Arrows is offered with a bow (adult), never without one.
    const lv::Row* bomb_arrows = nullptr;
    for (const auto& r : lv::Table()) {
        if (lv::ArsenalId(r.id) == "bomb_arrows") bomb_arrows = &r;
    }
    REQUIRE(bomb_arrows != nullptr);
    lv::Me adult;
    adult.age = lv::kAgeAdult;
    CHECK(lv::Weight(*bomb_arrows, adult, lv::Table()) == 0);
    adult.items = 1u << static_cast<int>(ar::Item::bow);
    CHECK(lv::Weight(*bomb_arrows, adult, lv::Table()) == 10);
}

TEST_CASE("rogue level P1b: every item's inventory flag is an item flag of game_items") {
    int known = 0;
    for (int item = 0; item < lv::kMostItems; ++item) {
        for (const auto n : CoopRogueGrants::ItemFlagsOf(static_cast<std::uint8_t>(item))) {
            CHECK_MESSAGE(CoopCheatGive::IsItemFlag(n), std::string(n));
            ++known;
        }
    }
    CHECK(known >= 12);
    CHECK(CoopRogueGrants::ItemFlagsOf(lv::kNoItem).empty());
}

// ---- design-rogue-weapon-upgrades W1b: the arms, the sword family, full picks, captions ----

namespace {

const lv::Row& ByArsenal(std::string_view id) {
    for (const auto& r : lv::Table()) {
        if (lv::ArsenalId(r.id) == id) return r;
    }
    FAIL("not in the table: ", std::string(id));
    return lv::Table().front();
}

std::uint32_t Bit(CoopRogueArsenal::Item i) { return 1u << static_cast<int>(i); }

}  // namespace

TEST_CASE("rogue level W1b: the arms are offered at weight 20 until held, to their age, and open their upgrades") {
    using I = CoopRogueArsenal::Item;
    const auto table = lv::Table();
    struct Arm {
        std::uint8_t id, age;
    };
    for (const Arm a : {Arm{lv::kGrantBiggoron, lv::kAgeAdult}, Arm{lv::kGrantHammer, lv::kAgeAdult},
                        Arm{lv::kGrantSticks, lv::kAgeChild}, Arm{lv::kGrantBoomerang, lv::kAgeChild}}) {
        const lv::Row* r = lv::Find(a.id);
        REQUIRE(r != nullptr);
        CHECK(r->kind == lv::Kind::grant);
        CHECK(r->max_level == 1);
        lv::Me me;
        me.age = a.age;
        CHECK(lv::Weight(*r, me, table) == lv::kArmWeight);
        me.owned = {{a.id, 1}};
        CHECK(lv::Weight(*r, me, table) == 0);
        lv::Me other;
        other.age = a.age == lv::kAgeChild ? lv::kAgeAdult : lv::kAgeChild;
        CHECK(lv::Weight(*r, other, table) == 0);
    }
    lv::Me adult;
    adult.age = lv::kAgeAdult;
    for (const char* id : {"heavy_hammer", "blast_hammer"}) {
        adult.items = 0;
        CHECK(lv::Weight(ByArsenal(id), adult, table) == 0);
        adult.items = Bit(I::hammer);
        CHECK(lv::Weight(ByArsenal(id), adult, table) == 10);
    }
    lv::Me child;
    for (const char* id : {"stick_edge", "blast_stick"}) {
        child.items = 0;
        CHECK(lv::Weight(ByArsenal(id), child, table) == 0);
        child.items = Bit(I::stick);
        CHECK(lv::Weight(ByArsenal(id), child, table) == 10);
    }
}

TEST_CASE("rogue level W1b: the swords are one family: x2 across them, one element") {
    using I = CoopRogueArsenal::Item;
    const auto table = lv::Table();
    lv::Me me;
    me.age = lv::kAgeAdult;
    me.items = Bit(I::sword) | Bit(I::master_sword);
    CHECK(lv::Weight(ByArsenal("master_edge"), me, table) == 10);
    CHECK(lv::Weight(ByArsenal("great_edge"), me, table) == 0);   // (no two-handed sword)
    CHECK(lv::Weight(ByArsenal("kokiri_edge"), me, table) == 0);
    me.owned = {{ByArsenal("master_edge").id, 1}};
    CHECK(lv::Weight(ByArsenal("finisher_edge"), me, table) == 20);   // (a named sword's row builds the sword's)
    CHECK(lv::Weight(ByArsenal("spin_burst"), me, table) == 20);
    me.items |= Bit(I::great_sword);
    CHECK(lv::Weight(ByArsenal("great_edge"), me, table) == 20);
    // One element a family (fake rows: none of the sword's element rows is live yet).
    const auto sword = static_cast<std::uint8_t>(I::sword), master = static_cast<std::uint8_t>(I::master_sword);
    const auto fake_row = [](std::uint8_t id, std::uint8_t item, std::uint8_t element) {
        lv::Row r;
        r.id = id;
        r.kind = Kind::item;
        r.max_level = 3;
        r.item = item;
        r.element = element;
        return r;
    };
    const std::vector<lv::Row> swords = [&] {   // (frost sword, flame Master Sword, plain Master Sword)
        std::vector<lv::Row> v;
        v.push_back(fake_row(1, sword, 1));
        v.push_back(fake_row(2, master, 2));
        v.push_back(fake_row(3, master, lv::kNoElement));
        return v;
    }();
    lv::Me fake;
    fake.items = Bit(I::sword) | Bit(I::master_sword);
    CHECK(lv::Weight(swords[1], fake, swords) == 10);
    fake.owned = {{1, 1}};
    CHECK(lv::Weight(swords[1], fake, swords) == 0);
    CHECK(lv::Weight(swords[2], fake, swords) == 20);
}

TEST_CASE("rogue level W3: Bomb Bloom's element rows: one element per .of, only with Bomb Bloom owned") {
    using I = CoopRogueArsenal::Item;
    const auto effect = static_cast<std::uint8_t>(I::effect), bombs = static_cast<std::uint8_t>(I::bombs);
    const auto fake_row = [](std::uint8_t id, Kind kind, std::uint8_t item, std::uint8_t element, std::uint8_t of) {
        lv::Row r;
        r.id = id;
        r.kind = kind;
        r.max_level = kind == Kind::weapon ? 5 : 3;
        r.item = item;
        r.element = element;
        r.of = of;
        r.ages = lv::kAgesBoth;
        return r;
    };
    // (fake rows as the real ones: no element row is live before its proof; bloom 1, Frost Bloom 2, Fire Bloom 3,
    // Frost Bombs 4, another weapon 5 with an element row of its own 6)
    const std::vector<lv::Row> rows{fake_row(1, Kind::weapon, lv::kNoItem, lv::kNoElement, 0),
                                    fake_row(2, Kind::item, effect, 1, 1), fake_row(3, Kind::item, effect, 2, 1),
                                    fake_row(4, Kind::item, bombs, 1, 0),
                                    fake_row(5, Kind::weapon, lv::kNoItem, lv::kNoElement, 0),
                                    fake_row(6, Kind::item, effect, 2, 5)};
    lv::Me me;
    me.age = lv::kAgeChild;
    me.items = 0xFFFFFFFFu;
    CHECK(lv::Weight(rows[1], me, rows) == 0);    // (no Bomb Bloom)
    me.owned = {{1, 1}};
    CHECK(lv::Weight(rows[1], me, rows) == 10);
    CHECK(lv::Weight(rows[2], me, rows) == 10);
    me.owned = {{1, 1}, {2, 1}};
    CHECK(lv::Weight(rows[2], me, rows) == 0);    // (Frost Bloom owned: no Fire Bloom)
    CHECK(lv::Weight(rows[3], me, rows) == 10);   // (Frost Bombs: the bombs' family, not Bomb Bloom's)
    me.owned = {{1, 1}, {2, 1}, {5, 1}};
    CHECK(lv::Weight(rows[5], me, rows) == 10);   // (another weapon's element row: its own .of)
}

TEST_CASE("rogue level W1b: with 30 rows picked no new row is offered, my own still are") {
    const auto table = lv::Table();
    lv::Picks p;
    for (const auto& r : table) {   // (30 rows of mine, bomb_bloom the first; no combo: one replaces its partners)
        const auto* a = CoopRogueArsenal::Find(lv::ArsenalId(r.id));
        if (a != nullptr && a->kind == CoopRogueArsenal::Kind::combo) continue;
        if (!r.filler && p.rows.size() < lv::kMaxPickRows) p.rows.emplace_back(r.id, 1);
    }
    REQUIRE(p.rows.size() == lv::kMaxPickRows);
    const lv::Me full = lv::MeOf(p, lv::kAgeAdult, false, {}, 0xFFFFFFFFu);
    CHECK(full.rows_full);
    CHECK(lv::Weight(*lv::Find(1), full, table) > 0);
    for (const auto& r : table) {
        if (full.Owned(r.id) == 0 && !r.held_only) CHECK(lv::Weight(r, full, table) == 0);
    }
    // (a held_only row, the Bottled Fairy, is given on the pick and leveled by what I hold: offered even so)
    CHECK(lv::Weight(*lv::Find(lv::kGrantFairy), full, table) > 0);
    p.rows.pop_back();
    CHECK_FALSE(lv::MeOf(p, lv::kAgeAdult, false).rows_full);
}

TEST_CASE("rogue level W1b: an arsenal row's caption is the table row's") {
    for (const auto& r : lv::Table()) {
        const auto* a = CoopRogueArsenal::Find(lv::ArsenalId(r.id));
        // (a grant row has none, but Adult Link: its card says what it does, build-trial-child-start-0144)
        CHECK(r.caption == (a != nullptr ? a->caption : r.id == lv::kGrantAdult ? r.caption : std::string_view{}));
        if (r.kind == lv::Kind::item) CHECK_FALSE(r.caption.empty());
    }
}

TEST_CASE("rogue level W2: an effect row is offered only while I own its .of row and no combo of mine replaced it") {
    namespace ar = CoopRogueArsenal;
    const auto table = lv::Table();
    const lv::Row& powder = ByArsenal("bloom_powder");
    const lv::Row& echo = ByArsenal("bloom_echo");
    const lv::Row& bomb = ByArsenal("bomb_bloom");
    CHECK(powder.of == bomb.id);
    CHECK(echo.of == bomb.id);
    CHECK(powder.max_level == 2);
    for (const auto& r : table) {   // (design-trial-cool-abilities-0152 P1: their weapons are live, so they are offered)
        if (r.kind != lv::Kind::item || r.item != static_cast<std::uint8_t>(ar::Item::effect)) CHECK(r.of == 0);
    }
    CHECK(ByArsenal("ember_heart").of == ByArsenal("dins_ember").id);
    CHECK(ByArsenal("chu_powder").of == ByArsenal("chu_pack").id);
    CHECK(ByArsenal("aftershock").of == ByArsenal("megaton_tremor").id);
    lv::Me me;
    me.age = lv::kAgeChild;
    me.items = 0xFFFFFFFFu;            // (every item: an effect row never goes by them)
    CHECK(lv::Weight(powder, me, table) == 0);
    me.owned.emplace_back(bomb.id, 1);
    CHECK(lv::Weight(powder, me, table) == 10);
    me.owned.emplace_back(echo.id, 1);
    CHECK(lv::Weight(powder, me, table) == 20);   // (x2: another row of Bomb Bloom's)
    me.owned.emplace_back(powder.id, 2);
    CHECK(lv::Weight(powder, me, table) == 0);    // (at its max level 2)
    // A combo of mine replaced Bomb Bloom: its effect rows are offered no more.
    std::vector<lv::Row> with_combo(table.begin(), table.end());
    lv::Row combo;
    combo.id = 0xE0;
    combo.kind = lv::Kind::combo;
    combo.partner_a = bomb.id;
    combo.partner_b = ByArsenal("might").id;
    combo.name = "test combo";
    with_combo.push_back(combo);
    lv::Me replaced = me;
    replaced.owned = {{bomb.id, 5}, {combo.id, 1}};
    CHECK(lv::Weight(echo, me, with_combo) > 0);
    CHECK(lv::Weight(echo, replaced, with_combo) == 0);
    // Without items at all (a run that gave none) Bomb Bloom's rows still come, by Bomb Bloom alone.
    lv::Me bare;
    bare.age = lv::kAgeAdult;
    bare.owned = {{bomb.id, 3}};
    CHECK(lv::Weight(echo, bare, table) == 10);
}

TEST_CASE("build-trial-child-start-0144: Adult Link is offered to a child once, the adult rows wait for it") {
    const auto weight = [](std::uint8_t id, const lv::Me& me) {
        const lv::Row* r = lv::Find(id);
        REQUIRE(r != nullptr);
        return lv::Weight(*r, me, lv::Table());
    };
    lv::Me child;   // (a run starts as a child)
    REQUIRE(child.age == lv::kAgeChild);
    CHECK(weight(lv::kGrantAdult, child) == lv::kArmWeight);
    // the adult-only rows are not offered to a child, the child-only rows are
    for (const std::uint8_t id : {lv::kGrantBow, lv::kGrantMirrorShield, lv::kGrantBiggoron, lv::kGrantHammer}) {
        CHECK_MESSAGE(weight(id, child) == 0, int(id));
    }
    for (const std::uint8_t id : {lv::kGrantSlingshot, lv::kGrantDekuShield, lv::kGrantSticks, lv::kGrantBoomerang}) {
        CHECK_MESSAGE(weight(id, child) > 0, int(id));
    }
    // taken: never again (cap 1), also while the age change is still on its way
    lv::Picks picks;
    CHECK(lv::Take(picks, lv::kGrantAdult, 0) == 1);
    const lv::Me took = lv::MeOf(picks, lv::kAgeChild, false, {}, 0);
    CHECK(weight(lv::kGrantAdult, took) == 0);
    // adult now: the card never, the adult rows open, the child rows closed
    const lv::Me adult = lv::MeOf(picks, lv::kAgeAdult, false, {}, 0);
    CHECK(weight(lv::kGrantAdult, adult) == 0);
    for (const std::uint8_t id : {lv::kGrantBow, lv::kGrantMirrorShield, lv::kGrantBiggoron, lv::kGrantHammer}) {
        CHECK_MESSAGE(weight(id, adult) > 0, int(id));
    }
    for (const std::uint8_t id : {lv::kGrantSlingshot, lv::kGrantDekuShield, lv::kGrantSticks, lv::kGrantBoomerang}) {
        CHECK_MESSAGE(weight(id, adult) == 0, int(id));
    }
    // the arsenal's adult-only rows follow the same age rule
    for (const lv::Row& r : lv::Table()) {
        if (r.ages != lv::kAgeAdult) continue;
        CHECK_MESSAGE(lv::Weight(r, child, lv::Table()) == 0, std::string(r.name));
    }
}

TEST_CASE("rogue level: the cool-abilities P2 rows are offered (the trial one never) and their cards say the numbers") {
    namespace ar = CoopRogueArsenal;
    const auto row = [](std::string_view id) -> const lv::Row* {
        for (std::size_t i = 0; i < ar::kRows.size(); ++i) {
            if (ar::kRows[i].id == id) return lv::Find(static_cast<std::uint8_t>(i + 1));
        }
        return nullptr;
    };
    for (const char* id : {"storm_call", "frost_nova", "fire_trail", "spin_tempest", "farores_step", "boomerang_orbit"}) {
        INFO(id);
        const lv::Row* r = row(id);
        REQUIRE(r != nullptr);
        for (int l = 1; l <= 5; ++l) CHECK(lv::AboutOf(*r, l).find('{') == std::string::npos);
    }
    CHECK(row("fairy_guardian") == nullptr);
    // (the card starts with its level)
    CHECK(lv::AboutOf(*row("storm_call"), 2).find("Stuns up to 3 foes within 4.5 m every 5.5 s") != std::string::npos);
    CHECK(lv::AboutOf(*row("spin_tempest"), 1).find("Blasts and stuns 1 foe within 3 m every 8 s, 250% power") != std::string::npos);
    CHECK(lv::AboutOf(*row("avalanche"), 1).find("Freezes 8 foes, 400% blasts every 3.5 s") != std::string::npos);
    CHECK(lv::AboutOf(*row("thunderclap"), 1).find("Stuns 6 foes, 400% blasts every 2.4 s") != std::string::npos);
    CHECK(lv::AboutOf(*row("blazing_stride"), 1).find("Moving burns 5 foes; effects fire 35% sooner") != std::string::npos);
    CHECK(lv::AboutOf(*row("chu_stampede"), 1).find("5 Bombchus every 4 s; effects fire 35% sooner") != std::string::npos);
    CHECK(lv::AboutOf(*row("farores_step"), 5).find("Dodges one hit every 8 s, then a 1.5 s ward") != std::string::npos);
}

// build-trial-xp-strength-0152 (owner trial-plus 12-20: no slower level ups): the scripted waves 1-10 mix (every
// planned entry of each wave, bosses on, at most 20 to 40 kills a player a wave as the live caps allow) reaches within
// 15 % of the levels the old rule (cost only; elite x 5, champion / boss x 3; need x 2) reached, for 1 to 8 players.
TEST_CASE("build-trial-xp-strength-0152: the pace: every wave 1-20 levels as before, the first level up in wave 1") {
    // review-build-trial-xp-strength-0152: the new XP grows with the wave (wave 1 ~ the old, wave 10 ~5x), so the pace is
    // checked after EVERY wave, not only at the end: the average level reached is never really under the old rule's
    // (cost only, elite x 5, champion/boss x 3; need x 2), at most about one over it, and every seed has its first level up in wave 1.
    namespace rw = CoopRogueWaves;
    const auto old_xp = [](const rw::KindRow& k, bool elite) -> std::uint64_t {
        if (k.tier == rw::Tier::boss || k.tier == rw::Tier::champion) return k.cost * 3u;
        return k.cost * (elite ? 5u : 1u);
    };
    const auto old_levels = [](std::uint64_t xp, int party) {
        int l = 1;
        for (;;) {
            const std::uint64_t need = static_cast<std::uint64_t>(lv::BaseFor(l)) * (10 + 6 * (party - 1)) / 10 * 2;
            if (xp < need) return l;
            xp -= need;
            ++l;
        }
    };
    constexpr unsigned kWaves = 20;
    constexpr int kSeeds = 100;
    for (int party : {1, 2, 3, 4, 8}) {
        for (unsigned cap : {20u, 30u, 40u}) {
            std::array<double, kWaves + 1> before{}, after{};
            for (std::uint64_t seed = 1; seed <= kSeeds; ++seed) {
                std::uint64_t old_total = 0;
                lv::Progress now;
                for (unsigned w = 1; w <= kWaves; ++w) {
                    const auto plan = rw::Plan(seed, w, static_cast<unsigned>(party), rw::PlanOptions{true, 0});
                    for (std::size_t i = 0; i < plan.size() && i < cap * static_cast<unsigned>(party); ++i) {
                        const rw::KindRow* row = rw::RowAt(plan[i].kind);
                        REQUIRE(row != nullptr);
                        old_total += old_xp(*row, plan[i].elite);
                        lv::AddXp(now, rw::XpOf(*row, plan[i].elite, w), party);
                    }
                    if (w == 1) {
                        INFO("party " << party << " cap " << cap << " seed " << seed);
                        CHECK(now.level >= 2);   // the first level up comes in wave 1
                    }
                    before[w] += old_levels(old_total, party);
                    after[w] += now.level;
                }
            }
            for (unsigned w = 1; w <= kWaves; ++w) {
                INFO("party " << party << " cap " << cap << " wave " << w << " before " << before[w] / kSeeds << " after "
                              << after[w] / kSeeds);
                CHECK(after[w] / kSeeds >= before[w] / kSeeds - (w <= 10 ? 0.5 : 0.75));
                CHECK(after[w] / kSeeds <= before[w] / kSeeds + 1.05);
            }
            CHECK(after[10] >= before[10] * 0.85);   // (the end of wave 10 within +-15 %, the brief's line)
            CHECK(after[10] <= before[10] * 1.15);
        }
    }
}
