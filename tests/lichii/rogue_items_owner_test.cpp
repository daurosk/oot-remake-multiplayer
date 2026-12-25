// SPDX-License-Identifier: GPL-3.0-or-later
//
// design-rogue-item-upgrades-0144 P2: COND by the enemy's owner (coop_rogue_items_owner.h): the cause a hit sends,
// the picks' rows, the roll of a hitter's cond rows on the owner's enemy, the due queue.
#include <doctest/doctest.h>

#include <initializer_list>
#include <iterator>
#include <set>
#include <string_view>
#include <vector>

#include "../../lichii/hook/coop_rogue_items_owner.h"

namespace ro = CoopRogueItemsOwner;
namespace ri = CoopRogueItems;
namespace ra = CoopRogueArsenal;
namespace lv = CoopRogueLevel;

namespace {
std::uint8_t IdOf(std::string_view id) {
    for (std::size_t i = 0; i < ra::kRows.size(); ++i) {
        if (ra::kRows[i].id == id) return static_cast<std::uint8_t>(i + 1);
    }
    return 0;
}
}  // namespace

TEST_CASE("rogue items owner P2: the cause our hit sends is the item's own DamageCause") {
    ri::Hit shot;
    shot.target_enemy = true;
    shot.shot_cause = std::uint8_t{9};
    CHECK(ro::WireCause(shot, ri::Attribute(shot)) == 9);   // boomerang
    ri::Hit sword;
    sword.target_enemy = true;
    sword.by_our_link = true;
    sword.weapon = ri::kWeaponKokiri;
    CHECK(ro::WireCause(sword, ri::Attribute(sword)) == 1);
    sword.weapon = ri::kWeaponHammer;
    CHECK(ro::WireCause(sword, ri::Attribute(sword)) == 11);
    sword.weapon = ri::kWeaponStick;
    CHECK(ro::WireCause(sword, ri::Attribute(sword)) == 0);   // (no stick cause: its rows act on our own enemies)
    ri::Hit made = shot;
    made.runner_made = true;
    CHECK(ro::WireCause(made, ri::Attribute(made)) == 0);     // (a Runner-made actor's hit is never an item hit)
    ri::Hit player = shot;
    player.target_enemy = false;
    CHECK(ro::WireCause(player, ri::Attribute(player)) == 0); // (nothing acts on a player)
}

TEST_CASE("rogue items owner P2: a cause is sent only for an item a cond row covers") {
    const std::vector<ri::Owned> razor{{ra::Find("razor_boomerang"), 2}};
    CHECK_FALSE(ro::HasCond(razor, ri::Item::boomerang, ri::kWeaponNone));
    const std::vector<ri::Owned> frost{{ra::Find("razor_boomerang"), 2}, {ra::Find("frost_boomerang"), 1}};
    CHECK(ro::HasCond(frost, ri::Item::boomerang, ri::kWeaponNone));
    CHECK_FALSE(ro::HasCond(frost, ri::Item::bow, ri::kWeaponNone));
    const std::vector<ri::Owned> guard{{ra::Find("frost_guard"), 3}};   // (on_attacker: P4)
    CHECK_FALSE(ro::HasCond(guard, ri::Item::shield, ri::kWeaponNone));
}

TEST_CASE("rogue items owner P2: a player's picks own their live item rows only") {
    lv::Picks p;
    p.rows = {{IdOf("razor_boomerang"), 7}, {IdOf("frost_boomerang"), 2}, {IdOf("bomb_bloom"), 3}, {lv::kFillerHeart, 1},
              {0xFF, 1}};
    const auto owned = ro::OwnedOf(p);
    const bool frost_live = ra::Find("frost_boomerang")->live;
    REQUIRE(owned.size() == (frost_live ? 2u : 1u));   // (bomb_bloom: no item row; filler and unknown: left out)
    CHECK(owned[0].row->id == "razor_boomerang");
    CHECK(owned[0].level == 3);   // (clamped to its 3 levels)
    if (frost_live) CHECK(owned[1].row->id == "frost_boomerang");
}

TEST_CASE("rogue items owner P2: the hitter's cond rows are rolled by the hit's cause, once per row") {
    // (a trial row armed by the dev command acts here as a live one would: the owner rolls what the hitter owns)
    const std::vector<ri::Owned> owned{{ra::Find("frost_boomerang"), 3}, {ra::Find("razor_boomerang"), 3},
                                       {ra::Find("frost_hammer"), 3}, {ra::Find("frost_blade"), 3},
                                       {ra::Find("frost_guard"), 3}};
    const auto boomerang = ro::Conds(owned, 9, 1234);
    REQUIRE(boomerang.size() == 1);   // (L3 100 %: always; razor is no cond row)
    CHECK(boomerang[0].row->id == "frost_boomerang");
    CHECK(boomerang[0].type == 1);
    const auto hammer = ro::Conds(owned, 11, 99);
    REQUIRE(hammer.size() == 1);
    CHECK(hammer[0].row->id == "frost_hammer");
    CHECK(ro::Conds(owned, 2, 5).empty());     // (an arrow: no bow cond row owned)
    CHECK(ro::Conds(owned, 0, 5).empty());     // (unknown: an older game, or no cond row of the hitter's)
    CHECK(ro::Conds(owned, 13, 5).empty());    // (killed)
    int frozen = 0;
    for (std::uint64_t seed = 1; seed <= 200; ++seed) frozen += ro::Conds(owned, 1, seed).empty() ? 0 : 1;
    CHECK(frozen > 30);    // frost_blade L3 30 %: some, not all
    CHECK(frozen < 100);
    // the same seed, the same answer (one roll per hit)
    CHECK(ro::Conds(owned, 1, 77).size() == ro::Conds(owned, 1, 77).size());
}

TEST_CASE("rogue items owner W3: Bomb Bloom's element rows by its made actor (ours only, no cause)") {
    const std::vector<ri::Owned> owned{{ra::Find("frost_bloom"), 3}, {ra::Find("frost_bombs"), 3}};
    int frozen = 0;
    for (std::uint64_t seed = 1; seed <= 200; ++seed) {
        const auto c = ro::Conds(owned, 0, seed, "bomb_bloom");
        if (c.empty()) continue;
        ++frozen;
        REQUIRE(c.size() == 1);
        CHECK(c[0].row->id == "frost_bloom");   // (never the player's own bombs' row)
        CHECK(c[0].type == 1);
    }
    CHECK(frozen > 100);   // L3 70 %
    CHECK(frozen < 200);
    CHECK(ro::Conds(owned, 0, 3, "dins_ember").empty());   // (no row of that weapon)
    CHECK(ro::Conds(owned, 7, 3).size() == 1);             // (our own bomb: frost_bombs, L3 100 %)
    CHECK(ro::Conds(owned, 7, 3)[0].row->id == "frost_bombs");
    CHECK(ro::HasCond(owned, ri::Item::effect, ri::kWeaponNone, "bomb_bloom"));
    CHECK_FALSE(ro::HasCond(owned, ri::Item::effect, ri::kWeaponNone, "chu_pack"));
    ro::Clear();
    ro::Note(1, 0, 0x4000, false, "bomb_bloom");   // (another player's made hit: never)
    ro::Note(1, 0, 0x4000, true, "no_such_row");
    CHECK_FALSE(ro::Pending());
    ro::Note(1, 0, 0x4000, true, "bomb_bloom");
    const auto due = ro::Take(0);
    REQUIRE(due.size() == 1);
    CHECK(due[0].of == "bomb_bloom");
    CHECK(due[0].ours);
}

TEST_CASE("rogue items owner P2: the due queue: item causes only, taken once, old ones dropped") {
    ro::Clear();
    CHECK_FALSE(ro::Pending());
    ro::Note(2, 0, 0x1000, false);     // (unknown cause)
    ro::Note(2, 13, 0x1000, false);    // (killed)
    ro::Note(2, 9, 0, false);          // (no actor)
    CHECK_FALSE(ro::Pending());
    ro::Note(2, 9, 0x1000, false);
    ro::Note(1, 1, 0x2000, true);
    CHECK(ro::Pending());
    const auto now = ro::Take(~0ull >> 1);   // (far later: all dropped)
    CHECK(now.empty());
    CHECK_FALSE(ro::Pending());
    for (int i = 0; i < 40; ++i) ro::Note(3, 7, 0x3000 + static_cast<std::uint64_t>(i), false);
    const auto due = ro::Take(0);   // (a clock before them: kept)
    REQUIRE(due.size() == ro::kMaxDue);
    CHECK(due.front().actor == 0x3000 + 8);   // (the oldest dropped)
    CHECK(due.back().player == 3);
    CHECK_FALSE(due.back().ours);
    CHECK(ro::Take(0).empty());
}

TEST_CASE("rca-frost-real-hit-0144: an arrow of our Link's, sword in hand, sends the arrow's cause and rolls only the arrow row") {
    const std::vector<ri::Owned> owned{{ra::Find("frost_blade"), 3}, {ra::Find("frost_arrows"), 3}};
    REQUIRE(owned[0].row != nullptr);
    REQUIRE(owned[1].row != nullptr);
    ri::Hit h;
    h.target_enemy = true;
    h.by_our_link = true;
    h.weapon = 2;   // (the Master Sword in hand)
    h.shot_cause = ri::ShotCauseOfWord(0x03010106);
    const ri::Item item = ri::Attribute(h);
    CHECK(item == ri::Item::bow);
    const std::uint8_t cause = ro::WireCause(h, item);
    CHECK(cause == 2);
    CHECK(ro::HasCond(owned, item, ri::kWeaponNone));
    ro::Clear();
    ro::Note(2, cause, 0x5000, false);
    CHECK(ro::Pending());
    const auto due = ro::Take(0);
    REQUIRE(due.size() == 1);
    CHECK_FALSE(ro::Pending());
    int hits = 0;
    for (std::uint64_t seed = 1; seed <= 2000; ++seed) {
        const auto rolls = ro::CondRolls(owned, due[0].cause, seed);
        REQUIRE(rolls.size() == 1);
        CHECK(rolls[0].cond.row->id == "frost_arrows");
        CHECK(rolls[0].chance == 50);
        hits += rolls[0].hit ? 1 : 0;
        CHECK(ro::Conds(owned, due[0].cause, seed).size() == (rolls[0].hit ? 1u : 0u));
    }
    CHECK(hits >= 900);    // 45 %
    CHECK(hits <= 1100);   // 55 %
    // seeds the same way: frost_seeds only
    const std::vector<ri::Owned> seeds{{ra::Find("frost_blade"), 3}, {ra::Find("frost_seeds"), 3}};
    const auto s = ro::CondRolls(seeds, *ri::ShotCauseOfWord(0x0301010e), 5);
    REQUIRE(s.size() == 1);
    CHECK(s[0].cond.row->id == "frost_seeds");
}

TEST_CASE("rca-frost-real-hit-0144: the sleeping owner wakes for a due hit, keeps it until main is known, then sleeps") {
    ro::Clear();
    CHECK_FALSE(ro::StepRuns(false, false, ro::Pending()));   // solo idle / nothing armed: asleep
    ro::Note(3, 2, 0x6000, false);
    CHECK(ro::StepRuns(false, false, ro::Pending()));         // one due: the step runs
    // a wake's first step (or a scene swap's) with no main: not taken, only old ones dropped
    CHECK_FALSE(ro::TakesDue(0));
    ro::Expire(0);
    CHECK(ro::Pending());
    CHECK(ro::TakesDue(0x1000));
    const auto due = ro::Take(0);
    REQUIRE(due.size() == 1);
    CHECK(due[0].actor == 0x6000);
    CHECK_FALSE(ro::StepRuns(false, false, ro::Pending()));   // asleep again
    ro::Note(3, 2, 0x6000, false);
    ro::Expire(~0ull >> 1);                                    // (far later, still no main: dropped, asleep)
    CHECK_FALSE(ro::Pending());
}

TEST_CASE("rca-frost-real-hit-0144: each refusal of the owner's roll has its own word") {
    using O = ro::Outcome;
    const O all[] = {O::started, O::miss, O::not_living, O::takes_neither, O::already_on,
                     O::cooldown, O::no_component, O::no_picks, O::no_row};
    std::set<std::string_view> words;
    for (O o : all) words.insert(ro::OutcomeWord(o));
    CHECK(words.size() == std::size(all));
    CHECK(std::string_view(ro::OutcomeWord(O::not_living)).starts_with("not living"));
}

// ---- design-cool-abilities-owner-request-0152: another player's area ability on its copy of our enemy ----

TEST_CASE("rogue items owner-request: an area ask is due with its condition type, and wakes the owner") {
    ro::Clear();
    ro::NoteArea(2, 0, 0);        // (no actor)
    ro::NoteArea(2, 2, 0x7000);   // (no area condition)
    ro::NoteArea(2, -1, 0x7000);
    CHECK_FALSE(ro::Pending());
    ro::NoteArea(2, 0, 0x7000);
    ro::NoteArea(3, 1, 0x7000);
    ro::NoteArea(3, 6, 0x7100);
    ro::Note(2, 9, 0x7200, false);
    CHECK(ro::StepRuns(false, false, ro::Pending()));
    const auto due = ro::Take(0);
    REQUIRE(due.size() == 4);
    CHECK(due[0].area == 0);
    CHECK(due[0].player == 2);
    CHECK(due[0].cause == 0);
    CHECK_FALSE(due[0].ours);
    CHECK(due[1].area == 1);
    CHECK(due[2].area == 6);
    CHECK(due[2].actor == 0x7100);
    CHECK(due[3].area == -1);     // (a hit)
}

TEST_CASE("rogue items owner-request: the asking player's picks must hold a live row whose area starts that type") {
    const auto row = [](std::initializer_list<std::string_view> ids, int type) -> std::string_view {
        lv::Picks p;
        for (const auto id : ids) p.rows.emplace_back(IdOf(id), 1);
        const auto owned = ro::AllOwnedOf(p);
        const ra::Row* const r = ro::AreaCondRow(owned, type);
        return r != nullptr ? r->id : std::string_view{};
    };
    CHECK(row({"bomb_bloom", "dins_ember"}, 0) == "dins_ember");
    CHECK(row({"dins_ember"}, 6).empty());
    CHECK(row({"megaton_tremor"}, 6) == "megaton_tremor");
    CHECK(row({"nut_burst"}, 6) == "nut_burst");
    CHECK(row({"sunburst"}, 0) == "sunburst");      // (a combo's parts)
    CHECK(row({"sunburst"}, 6) == "sunburst");
    CHECK(row({"dins_echo"}, 0) == "dins_echo");    // (an item row's on-hit make)
    CHECK(row({"quake_hammer"}, 6) == "quake_hammer");
    CHECK(row({"bomb_bloom", "might", "nayrus_ward", "spin_burst"}, 0).empty());
    CHECK(row({"flame_blade"}, 0).empty());         // (its cond comes with a hit, never as an area)
    // fix-trial-powers-0152: the rows whose hit sends no cause are asked as an area
    CHECK(row({"ember_stick"}, 0) == "ember_stick");
    CHECK(row({"frost_stick"}, 1) == "frost_stick");
    CHECK(row({"frost_bloom"}, 1) == "frost_bloom");
    CHECK(row({"flame_bloom"}, 0) == "flame_bloom");
    CHECK(row({"frost_bloom"}, 0).empty());
    CHECK(ro::HitterStarts(CoopRogueItems::Item::stick, false));
    CHECK(ro::HitterStarts(CoopRogueItems::Item::effect, true));
    CHECK_FALSE(ro::HitterStarts(CoopRogueItems::Item::effect, false));   // (ours: its Due names the row)
    CHECK_FALSE(ro::HitterStarts(CoopRogueItems::Item::sword, true));     // (its cause goes with the hit)
    // design-trial-cool-abilities-0152 P2: the area rows, and the orbit's touch (a make row with its own condition)
    CHECK(row({"storm_call"}, 6) == "storm_call");
    CHECK(row({"frost_nova"}, 1) == "frost_nova");
    CHECK(row({"fire_trail"}, 0) == "fire_trail");
    CHECK(row({"spin_tempest"}, 6) == "spin_tempest");
    CHECK(row({"boomerang_orbit"}, 6) == "boomerang_orbit");
    CHECK(row({"boomerang_orbit"}, 0).empty());
    CHECK(row({"avalanche"}, 1) == "avalanche");   // (P3's combos)
    CHECK(row({"thunderclap"}, 6) == "thunderclap");
    CHECK(row({"blazing_stride"}, 0) == "blazing_stride");
    CHECK(row({"farores_step", "fairy_guardian"}, 6).empty());
    CHECK(row({"goron_tumble"}, 6) == "goron_tumble");   // (design-trial-momentum-0153: what a roll touches)
    CHECK(row({"goron_tumble", "full_stride"}, 1).empty());
    CHECK(row({}, 0).empty());
    CHECK(row({"dins_ember"}, -1).empty());
}

TEST_CASE("rogue items owner-request: one enemy is asked at most once per cooldown (a 500 ms timer)") {
    ri::Gate gate;
    int asks = 0;
    for (std::uint64_t t = 10000; t < 10000 + 2 * ri::kCondCooldownMs; t += 500) asks += gate.Cond(0x10, false, t) ? 1 : 0;
    CHECK(asks == 2);
    CHECK_FALSE(gate.Cond(0x20, true, 10000));   // (it shows on our copy: not asked)
}
