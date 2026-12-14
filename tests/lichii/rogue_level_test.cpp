// SPDX-License-Identifier: GPL-3.0-or-later
// Trial of Courage: the level rules (lichii/hook/coop_rogue_level.h; reports/design-rogue-levelup.md 4.0, phase P0).
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <set>
#include <vector>

#include "coop_rogue_arsenal.h"
#include "coop_rogue_level.h"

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
    return static_cast<std::uint32_t>(b * (10 + 6 * (p - 1)) / 10);
}

std::vector<std::uint8_t> Ids(const std::vector<lv::Offer>& o) {
    std::vector<std::uint8_t> v;
    for (const auto& x : o) v.push_back(x.id);
    return v;
}

}  // namespace

TEST_CASE("rogue level: the curve L1..30 for 1, 2, 4 and 16 players") {
    CHECK(lv::NeedFor(1, 1) == 6);
    CHECK(lv::NeedFor(2, 1) == 11);
    CHECK(lv::NeedFor(3, 1) == 18);
    CHECK(lv::NeedFor(10, 1) == 91);
    CHECK(lv::NeedFor(30, 1) == 571);
    CHECK(lv::NeedFor(1, 2) == 9);
    CHECK(lv::NeedFor(1, 4) == 16);
    CHECK(lv::NeedFor(1, 16) == 60);
    CHECK(lv::NeedFor(30, 16) == 5710);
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
    CHECK(lv::AddXp(p, 1 + 11 + 18 + 3, 1) == 3);      // 6, 11, 18 needed
    CHECK(p.level == 4);
    CHECK(p.xp_into == 3);
    // the party size taken when a level begins
    lv::Progress q;
    CHECK(lv::AddXp(q, 6, 2) == 1);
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

TEST_CASE("rogue level: combo weight and the combo row itself") {
    lv::Me me;
    me.owned = {{1, 1}};
    CHECK(lv::Weight(kTable[2], me, kTable) == 30);     // Nayru Shell pairs with my Bomb Bloom: x3
    CHECK(lv::Weight(kTable[0], me, kTable) == 20);     // owned x2 (its partner is not mine)
    CHECK(lv::Weight(kTable[3], me, kTable) == 0);      // the combo needs both partners
    me.owned = {{1, 1}, {3, 1}};
    CHECK(lv::Weight(kTable[0], me, kTable) == 60);     // owned x2, pairs with my Nayru Shell x3
    CHECK(lv::Weight(kTable[3], me, kTable) == 10);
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
    for (const auto& a : CoopRogueArsenal::kRows) live += a.live && !a.trial ? 1 : 0;
    REQUIRE(table.size() == live + 9 + 3);   // (P3: nine grant rows)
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
    CHECK(lv::Find(2) == nullptr);                 // megaton_tremor: a trial row, never offered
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

TEST_CASE("rogue level P1: the shield takes an enemy's hit on my Link while my pick is open, nothing else") {
    CHECK(lv::ShieldTakes(8, true, true, true) == 0);
    CHECK(lv::ShieldTakes(8, false, true, true) == 8);    // pick closed
    CHECK(lv::ShieldTakes(8, true, false, true) == 8);    // not my Link
    CHECK(lv::ShieldTakes(8, true, true, false) == 8);    // a player's hit (PvP)
    CHECK(lv::ShieldTakes(-4, true, true, true) == -4);   // a heal
}
