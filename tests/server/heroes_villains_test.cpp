// SPDX-License-Identifier: GPL-3.0-or-later
// Heroes vs Villains in the server (server/heroes_villains.hpp, docs/heroes-villains.md "Rules").
#include <doctest/doctest.h>

#include <optional>
#include <vector>

#include "coop/protocol/heroes_villains.hpp"
#include "heroes_villains.hpp"

using namespace coop::protocol;
using coop::server::HeroesVillains;
using coop::server::HvResult;
using coop::server::HvTarget;

namespace {
constexpr std::uint64_t kS = 1'000'000;
const ObjectId kEnemy{ObjectKind::placed, 0, 7};
const ObjectId kOther{ObjectKind::placed, 0, 8};
const HvTarget kFine{true, false, false, true, false};

template <typename T>
std::vector<T> all_of(const HvResult& r, std::uint8_t to = 0) {
  std::vector<T> out;
  for (const auto& o : r.out) {
    if (o.to != to) continue;
    if (const auto* m = std::get_if<T>(&o.message)) out.push_back(*m);
  }
  return out;
}

std::optional<SideEntry> entry(const SideState& s, std::uint8_t player) {
  for (const SideEntry& e : s.players) {
    if (e.player == player) return e;
  }
  return std::nullopt;
}

HvSettings on(std::uint8_t villains = 1) {
  HvSettings s;
  s.on = true;
  s.villains = villains;
  return s;
}

// Players 1 to n in, the mode on with `s`.
HeroesVillains with(std::uint8_t n, const HvSettings& s) {
  HeroesVillains hv;
  for (std::uint8_t p = 1; p <= n; ++p) hv.join(p, 0);
  hv.set_settings(s, 0);
  hv.start(0, 0);  // (design-hv-setup-menu-0144: staged, then the host's Start)
  return hv;
}

PossessState from_game(PossessStatus status, std::uint8_t killer = 0, const ObjectId& id = kEnemy) {
  return PossessState{0, id, 0, status, PossessReason::none, killer, 0};
}
}  // namespace

TEST_CASE("heroes villains: the host's settings from MOD_SETTINGS, defaults, ranges and back") {
  CHECK(hv_settings_of({}) == HvSettings{});
  CHECK(hv_hero_respawns(HvSettings{}) == kHvUnlimited);
  HvSettings rounds;
  rounds.rounds = true;
  CHECK(hv_hero_respawns(rounds) == kHvRoundRespawns);
  const HvSettings s = hv_settings_of({{"coop", "heroes_villains", "on"}, {"coop", "hv_villains", "40"},
                                       {"coop", "hv_villain_lives", "unlimited"}, {"coop", "hv_hero_respawns", "0"},
                                       {"coop", "hv_bonus_pct", "250"}, {"coop", "hv_round_min", "1"},
                                       {"coop", "hv_eject_s", "x"}, {"coop", "hv_round_goal", "banish"},
                                       {"other", "hv_leave_s", "9"}});
  CHECK(s.on);
  CHECK(s.villains == kMaxPlayers - 1);  // clamped
  CHECK(s.villain_lives == kHvUnlimited);
  CHECK(hv_hero_respawns(s) == 0);       // 0 is a number here: no respawn
  CHECK(s.bonus_pct == 250);
  CHECK(s.round_min == 2);               // clamped
  CHECK(s.eject_s == 10);                // not a number: the default
  CHECK(s.goal == RoundGoal::banish);
  CHECK(s.leave_s == 3);                 // another mod's key is not ours
  CHECK(s.hop_s == 3);                   // not sent: the default
  const HvSettings zero = hv_settings_of({{"coop", "hv_eject_s", "0"}, {"coop", "hv_leave_s", "0"},
                                          {"coop", "hv_hop_s", "0"}, {"coop", "hv_near_m", "99"}});
  CHECK(zero.eject_s == 0);              // every wait can be off
  CHECK(zero.leave_s == 0);
  CHECK(zero.hop_s == 0);
  CHECK(zero.near_m == 30);              // clamped
  CHECK(hv_settings_of(hv_setting_entries(zero)) == zero);
  CHECK(hv_settings_of(hv_setting_entries(s)) == s);
  CHECK(hv_kind("Enemy_Stalchild"));
  CHECK_FALSE(hv_kind("Enemy_Gohma"));
  // design-hv-villain-world-0143 V3: the phase 3 kinds and the White Wolfos; never a mini-boss (Nabooru's Iron Knuckle
  // is one), nor an enemy with no forms row.
  for (const char* k : {"Enemy_Wolfos_White", "Enemy_TorchSlug", "Enemy_ReDead", "Enemy_Gibdo", "Enemy_Dodongo",
                        "Enemy_BabyDodongo", "Enemy_Freezard", "Enemy_Tektite_Blue", "Enemy_Tektite_Red",
                        // design-form-kinds-families-0143 phases 4-7 (the mini-bosses Dark Link and Meg are not).
                        "Enemy_Octorok", "Enemy_Dekubaba", "Enemy_Stinger", "Enemy_Skulltula", "Enemy_Poe_Joelle",
                        // design-forms-missing-kinds-0152 phase 1.
                        "Enemy_IronKnuckle_Black", "Enemy_IronKnuckle_Silver", "Enemy_IronKnuckle_White",
                        "Enemy_LikeLike",
                        // design-forms-missing-kinds-0152 phase 2.
                        "Enemy_Poe_Sharp", "Enemy_Poe_Flat",
                        // design-forms-missing-kinds-0152 phase 3.
                        "Enemy_Bubble_Green_Big", "Enemy_Bari",
                        // design-forms-missing-kinds-0152 phase 4.
                        "Enemy_DeadHand"}) {
    CHECK_MESSAGE(hv_kind(k), k);
  }
  for (const char* k : {"Enemy_MiddleBoss_Lizalfos", "Enemy_MiddleBoss_BigOcto", "Enemy_MiddleBoss_IronKnuckle_Nabooru",
                        "Enemy_MiddleBoss_DarkLink", "Enemy_MiddleBoss_Poe_Meg", "Enemy_Poe_Big", "Enemy_Poe_Hyrule", "Enemy_SkullKid", "Enemy_Scrub_Mad", "Enemy_Peahat", "Enemy_DekuBaba", ""}) {
    CHECK_FALSE_MESSAGE(hv_kind(k), k);
  }
}

TEST_CASE("heroes villains: sides, the host's number, a switch, a downed Hero, lowering and mode off") {
  HeroesVillains off;
  off.join(1, 0);
  HvResult r = off.pick(1, 1, 0);
  REQUIRE(all_of<SideState>(r, 1).size() == 1);
  CHECK(entry(all_of<SideState>(r, 1)[0], 1)->reason == SideReason::mode_off);
  CHECK(off.side(1) == HvSide::hero);

  HeroesVillains hv = with(3, on(1));
  r = hv.pick(2, 1, 0);
  CHECK(hv.side(2) == HvSide::villain);
  REQUIRE(all_of<SideState>(r).size() == 1);  // to all
  r = hv.pick(3, kHvSideOther, 0);
  CHECK(hv.side(3) == HvSide::hero);
  CHECK(entry(all_of<SideState>(r, 3)[0], 3)->reason == SideReason::villains_full);
  hv.pick(2, kHvSideOther, 0);  // back to Hero: a place frees
  CHECK(hv.side(2) == HvSide::hero);

  // A downed Hero switches once up.
  hv.dbno(3, DbnoState::downed, 0);
  r = hv.pick(3, 1, 0);
  CHECK(entry(all_of<SideState>(r, 3)[0], 3)->reason == SideReason::downed);
  CHECK(hv.side(3) == HvSide::hero);
  hv.dbno(3, DbnoState::up, 0);
  CHECK(hv.side(3) == HvSide::villain);

  // The host lowers the number: the newest Villain goes, its possession released.
  HvSettings two = on(2);
  hv.set_settings(two, 0);
  hv.pick(1, 1, 0);  // newest
  hv.took(1, kEnemy, 4, 0);
  r = hv.set_settings(on(1), 0);
  CHECK(hv.side(1) == HvSide::hero);
  CHECK(hv.side(3) == HvSide::villain);
  CHECK(entry(all_of<SideState>(r)[0], 1)->reason == SideReason::lowered);
  CHECK(r.unlock == std::vector<ObjectId>{kEnemy});
  REQUIRE(all_of<PossessState>(r).size() == 1);
  CHECK(all_of<PossessState>(r)[0].status == PossessStatus::released);

  // Mode off: every Villain a Hero, every possession released.
  hv.took(3, kOther, 2, 0);
  r = hv.set_settings(HvSettings{}, 0);
  CHECK(hv.side(3) == HvSide::hero);
  CHECK(r.unlock == std::vector<ObjectId>{kOther});
  CHECK(all_of<PossessState>(r)[0].reason == PossessReason::mode_off);
  CHECK(entry(all_of<SideState>(r)[0], 3)->reason == SideReason::mode_off);
}

TEST_CASE("heroes villains: every refused take, the lock's release, cooldowns, a death and its kill") {
  HvSettings s = on(2);
  s.villain_lives = 2;
  HeroesVillains hv = with(3, s);
  CHECK(HeroesVillains{}.check_take(1, kEnemy, "Enemy_Stalchild", kFine, 0) == PossessReason::mode_off);
  CHECK(hv.check_take(2, kEnemy, "Enemy_Stalchild", kFine, 0) == PossessReason::not_villain);
  hv.pick(2, 1, 0);
  hv.pick(3, 1, 0);
  CHECK(hv.check_take(2, kEnemy, "Enemy_Gohma", kFine, 0) == PossessReason::kind);
  CHECK(hv.check_take(2, kEnemy, "Enemy_Stalchild", HvTarget{}, 0) == PossessReason::dead_or_gone);
  CHECK(hv.check_take(2, kEnemy, "Enemy_Stalchild", {true, true, false, true, false}, 0) ==
        PossessReason::dead_or_gone);
  CHECK(hv.check_take(2, kEnemy, "Enemy_Stalchild", {true, false, true, true, false}, 0) ==
        PossessReason::boss_or_group);
  CHECK(hv.check_take(2, kEnemy, "Enemy_Stalchild", {true, false, false, false, false}, 0) == PossessReason::range);
  CHECK(hv.check_take(2, kEnemy, "Enemy_Stalchild", {true, false, false, true, true}, 0) ==
        PossessReason::event_or_boss_room);
  REQUIRE(hv.check_take(2, kEnemy, "Enemy_Stalchild", kFine, 0) == PossessReason::none);
  HvResult r = hv.took(2, kEnemy, 5, 0);
  CHECK(all_of<PossessState>(r)[0] == PossessState{2, kEnemy, 5, PossessStatus::possessed, PossessReason::none, 0, 0});
  CHECK(hv.check_take(3, kEnemy, "Enemy_Stalchild", kFine, 0) == PossessReason::taken);  // another Villain's
  CHECK(hv.check_take(2, kOther, "Enemy_Stalchild", kFine, 0) == PossessReason::taken);  // one at a time

  // Not its possession: dropped.
  CHECK_FALSE(hv.from_owner(2, from_game(PossessStatus::released, 0, kOther), 0, r));
  CHECK_FALSE(hv.from_owner(3, from_game(PossessStatus::released), 0, r));

  // A leave: the leave cooldown (3 s).
  r = {};
  REQUIRE(hv.from_owner(2, from_game(PossessStatus::released), 10 * kS, r));
  CHECK(r.unlock == std::vector<ObjectId>{kEnemy});
  CHECK(all_of<PossessState>(r)[0].cooldown_tenths == 30);
  CHECK(hv.check_take(2, kEnemy, "Enemy_Stalchild", kFine, 12 * kS) == PossessReason::cooldown);
  r = hv.refused(2, kEnemy, PossessReason::cooldown, 12 * kS);
  CHECK(all_of<PossessState>(r, 2)[0].cooldown_tenths == 10);

  // A death: a life spent, the eject cooldown (10 s), the Hero's kill; a Villain's kill is nobody's.
  hv.took(2, kEnemy, 6, 13 * kS);
  r = {};
  REQUIRE(hv.from_owner(2, from_game(PossessStatus::died, 1), 14 * kS, r));
  CHECK(all_of<PossessState>(r)[0].killer == 1);
  CHECK(all_of<PossessState>(r)[0].cooldown_tenths == 100);
  CHECK(hv.left(2) == 1);
  CHECK(all_of<RoundState>(r).size() == 1);  // the count changed
  hv.took(2, kEnemy, 7, 30 * kS);
  r = {};
  REQUIRE(hv.from_owner(2, from_game(PossessStatus::died, 3), 31 * kS, r));
  CHECK(all_of<PossessState>(r)[0].killer == 0);
  CHECK(hv.check_take(2, kEnemy, "Enemy_Stalchild", kFine, 60 * kS) == PossessReason::lives_spent);

  // A leaver's possession is released, its enemy unlocked; a gone enemy too.
  hv.took(3, kOther, 2, 60 * kS);
  r = hv.leave(3, 60 * kS);
  CHECK(r.unlock == std::vector<ObjectId>{kOther});
}

TEST_CASE("heroes villains: no take of an enemy near a Hero, by the host's metres") {
  HvTarget near = kFine;
  near.hero_m = 6.0;
  HvSettings s = on(1);
  HeroesVillains hv = with(2, s);
  hv.pick(2, 1, 0);
  CHECK(hv.check_take(2, kEnemy, "Enemy_Stalchild", near, 0) == PossessReason::near_hero);
  near.hero_m = 6.5;
  CHECK(hv.check_take(2, kEnemy, "Enemy_Stalchild", near, 0) == PossessReason::none);
  near.engaged = true;  // far enough, but fighting
  CHECK(hv.check_take(2, kEnemy, "Enemy_Stalchild", near, 0) == PossessReason::engaged);
  near.engaged = false;
  s.near_m = 0;  // off
  hv.set_settings(s, 0);
  near.hero_m = 0.0;
  CHECK(hv.check_take(2, kEnemy, "Enemy_Stalchild", near, 0) == PossessReason::none);
}

TEST_CASE("heroes villains: no leave just after a hit, a left enemy's death costs the life, shielded Heroes") {
  constexpr std::uint64_t kS = 1'000'000;
  HvSettings s = on(1);
  s.villain_lives = 3;
  s.near_m = 0;
  HeroesVillains hv = with(2, s);
  hv.pick(2, 1, 0);
  const auto had = hv.left(2);
  hv.took(2, kEnemy, 1, 0);
  hv.hit(2, 10 * kS);
  HvResult r;
  CHECK(hv.from_owner(2, from_game(PossessStatus::released), 12 * kS, r));
  CHECK(hv.possessing(2));  // refused: still in, and only that game is told
  REQUIRE(all_of<PossessState>(r, 2).size() == 1);
  CHECK(all_of<PossessState>(r, 2)[0].status == PossessStatus::possessed);
  CHECK(all_of<PossessState>(r).empty());
  CHECK(hv.from_owner(2, from_game(PossessStatus::released), 13 * kS, r));
  CHECK_FALSE(hv.possessing(2));
  hv.removed(kEnemy, 22 * kS);  // 9 s after the leave
  CHECK(hv.left(2) == had - 1);
  hv.removed(kEnemy, 22 * kS);  // once
  CHECK(hv.left(2) == had - 1);
  hv.took(2, kOther, 1, 30 * kS);
  hv.from_owner(2, from_game(PossessStatus::released, 0, kOther), 30 * kS, r);
  hv.removed(kOther, 41 * kS);  // too late to count
  CHECK(hv.left(2) == had - 1);

  // A Hero in a text box, downed, or just back up: no hit from a Villain and no take near them.
  hv.took(2, kEnemy, 2, 50 * kS);
  CHECK(hv.hit_allowed(2, 1, 50 * kS));
  hv.status(1, status::in_cutscene, 50 * kS);
  CHECK_FALSE(hv.hit_allowed(2, 1, 50 * kS));
  CHECK(hv.hit_allowed(1, 2, 50 * kS));  // their own hits still land
  hv.status(1, 0, 51 * kS);
  hv.dbno(1, DbnoState::downed, 60 * kS);
  CHECK_FALSE(hv.hit_allowed(2, 1, 61 * kS));
  hv.dbno(1, DbnoState::up, 70 * kS);
  CHECK_FALSE(hv.hit_allowed(2, 1, 74 * kS));
  CHECK(hv.hit_allowed(2, 1, 75 * kS));
  hv.from_owner(2, from_game(PossessStatus::released), 80 * kS, r);
  HvTarget t = kFine;
  t.shielded_m = 5.0;
  CHECK(hv.check_take(2, kEnemy, "Enemy_Stalfos", t, 90 * kS) == PossessReason::near_hero);
  t.shielded_m = 7.0;
  CHECK(hv.check_take(2, kEnemy, "Enemy_Stalfos", t, 90 * kS) == PossessReason::none);
}

TEST_CASE("heroes villains: a leave the game forces is taken at once, even just after a hit") {
  constexpr std::uint64_t kS = 1'000'000;
  HeroesVillains hv = with(2, on(1));
  hv.pick(2, 1, 0);
  hv.took(2, kEnemy, 1, 0);
  hv.hit(2, 10 * kS);
  PossessState m = from_game(PossessStatus::released);
  m.reason = PossessReason::forced;
  HvResult r;
  CHECK(hv.from_owner(2, m, 11 * kS, r));
  CHECK_FALSE(hv.possessing(2));
  REQUIRE(r.unlock.size() == 1);
  REQUIRE(all_of<PossessState>(r).size() == 1);
  CHECK(all_of<PossessState>(r)[0].reason == PossessReason::forced);
}

TEST_CASE("heroes villains: a player joining mid-take is told who is in what") {
  HeroesVillains hv = with(2, on(1));
  hv.pick(2, 1, 0);
  CHECK(all_of<PossessState>(hv.join(3, 0), 3).empty());
  hv.took(2, kEnemy, 4, 0);
  const auto told = all_of<PossessState>(hv.join(4, 0), 4);
  REQUIRE(told.size() == 1);
  CHECK(told[0] == PossessState{2, kEnemy, 4, PossessStatus::possessed, PossessReason::none, 0, 0});
  // A hit lands: everyone is told once, and a later joiner too.
  const auto revealed = all_of<PossessState>(hv.reveal(2));
  REQUIRE(revealed.size() == 1);
  CHECK(revealed[0].revealed);
  CHECK(all_of<PossessState>(hv.reveal(2)).empty());
  const auto late = all_of<PossessState>(hv.join(5, 0), 5);
  REQUIRE(late.size() == 1);
  CHECK(late[0].revealed);
}

TEST_CASE("heroes villains: Show Villain names, the old switch included") {
  const auto names = [](const char* v) { return hv_settings_of({{"coop", "hv_show_names", v}}).show_names; };
  CHECK(HvSettings{}.show_names == HvNames::after_hit);
  CHECK(names("on") == HvNames::always);
  CHECK(names("off") == HvNames::never);
  CHECK(names("never") == HvNames::never);
  CHECK(names("x") == HvNames::after_hit);
  HvSettings s;
  s.show_names = HvNames::always;
  CHECK(hv_settings_of(hv_setting_entries(s)) == s);
}

TEST_CASE("heroes villains: who may hit whom") {
  HeroesVillains off;
  CHECK(off.hit_allowed(1, 2, 0));  // mode off: the session's PvP rules
  HvSettings s = on(2);
  HeroesVillains hv = with(4, s);
  hv.pick(3, 1, 0);
  hv.pick(4, 1, 0);
  CHECK_FALSE(hv.hit_allowed(1, 2, 0));  // Hero to Hero, friendly fire off
  CHECK_FALSE(hv.hit_allowed(1, 3, 0));  // to a spirit
  CHECK_FALSE(hv.hit_allowed(3, 1, 0));  // from a spirit
  hv.took(3, kEnemy, 1, 0);
  hv.took(4, kOther, 1, 0);
  CHECK(hv.hit_allowed(3, 1, 0));
  CHECK(hv.hit_allowed(1, 3, 0));
  CHECK_FALSE(hv.hit_allowed(3, 4, 0));  // Villain to Villain: never
  s.friendly_fire = true;
  hv.set_settings(s, 0);
  CHECK(hv.hit_allowed(1, 2, 0));
}

TEST_CASE("heroes villains: rounds start and stop by the host, end each way, refill, and tell every 10 s") {
  HvSettings s = on(1);
  s.rounds = true;
  s.hero_respawns = 1;
  s.round_min = 2;
  HeroesVillains hv = with(2, s);
  hv.pick(2, 1, 0);
  HvResult r;
  CHECK_FALSE(hv.round_from(false, 1, 0, r));  // not the host
  REQUIRE(hv.round_from(true, 1, 0, r));
  REQUIRE(all_of<RoundState>(r).size() == 1);
  CHECK(all_of<RoundState>(r)[0].phase == RoundPhase::running);
  CHECK(all_of<RoundState>(r)[0].seconds_left == 120);
  CHECK(hv.left(1) == 1);
  CHECK(all_of<RoundState>(hv.tick(5 * kS)).empty());
  CHECK(all_of<RoundState>(hv.tick(10 * kS)).size() == 1);

  // A setting changed mid-round waits for the next round.
  HvSettings more = s;
  more.hero_respawns = 5;
  hv.set_settings(more, 11 * kS);
  CHECK(hv.left(1) == 1);

  // The Hero is taken out twice with 1 respawn: the Villains win.
  hv.took(2, kEnemy, 1, 12 * kS);
  hv.dbno(1, DbnoState::downed, 12 * kS);
  hv.dbno(1, DbnoState::spectating, 13 * kS);
  CHECK(hv.left(1) == 0);
  CHECK(hv.phase() == RoundPhase::running);  // the respawn brings it back
  hv.dbno(1, DbnoState::up, 14 * kS);
  r = hv.dbno(1, DbnoState::downed, 15 * kS);
  CHECK(hv.phase() == RoundPhase::ended);
  REQUIRE_FALSE(all_of<RoundState>(r).empty());
  CHECK(all_of<RoundState>(r).back().winner == RoundWinner::villains);
  CHECK(r.unlock == std::vector<ObjectId>{kEnemy});  // every possession released
  CHECK(hv.left(1) == 5);                             // refilled, by the settings now

  // Survive: the time runs out with a Hero up.
  hv.dbno(1, DbnoState::up, 16 * kS);
  r = {};
  REQUIRE(hv.round_from(true, 1, 20 * kS, r));
  r = hv.tick(20 * kS + 120 * kS);
  CHECK(all_of<RoundState>(r).back().winner == RoundWinner::heroes);

  // The host stops one: no winner.
  r = {};
  hv.round_from(true, 1, 200 * kS, r);
  r = {};
  REQUIRE(hv.round_from(true, 0, 201 * kS, r));
  CHECK(all_of<RoundState>(r).back().phase == RoundPhase::ended);
  CHECK(all_of<RoundState>(r).back().winner == RoundWinner::none);

  // Banish: every Villain's lives spent.
  HvSettings banish = s;
  banish.goal = RoundGoal::banish;
  banish.villain_lives = 1;
  hv.set_settings(banish, 300 * kS);
  r = {};
  hv.round_from(true, 1, 300 * kS, r);
  hv.took(2, kEnemy, 2, 301 * kS);
  r = {};
  REQUIRE(hv.from_owner(2, from_game(PossessStatus::died, 1), 302 * kS, r));
  CHECK(all_of<RoundState>(r).back().winner == RoundWinner::heroes);

  // Rounds off: the host's start is dropped.
  hv.set_settings(on(1), 400 * kS);
  r = {};
  CHECK_FALSE(hv.round_from(true, 1, 400 * kS, r));
}

TEST_CASE("heroes villains: in a round no side changes until it ends, and a lowered number waits") {
  HvSettings s = on(2);
  s.rounds = true;
  HeroesVillains hv = with(3, s);
  HvResult r;
  CHECK_FALSE(hv.round_from(true, 1, 0, r));  // no Villain: none could join once it runs
  hv.pick(2, 1, 0);
  hv.pick(3, 1, 0);
  REQUIRE(hv.round_from(true, 1, 0, r));
  r = hv.pick(2, 0, kS);
  CHECK(entry(all_of<SideState>(r, 2)[0], 2)->reason == SideReason::round_running);
  CHECK(hv.side(2) == HvSide::villain);
  // A lowered number waits for the end too.
  HvSettings one = s;
  one.villains = 1;
  hv.set_settings(one, kS);
  CHECK(hv.side(3) == HvSide::villain);
  r = {};
  REQUIRE(hv.round_from(true, 0, 2 * kS, r));
  CHECK(hv.side(2) == HvSide::hero);     // its asked switch, which also meets the lowered number
  CHECK(hv.side(3) == HvSide::villain);
}

TEST_CASE("heroes villains: a switch asked in a round is made at its end, never mid-round") {
  HvSettings s = on(1);
  s.rounds = true;
  HeroesVillains hv = with(2, s);
  hv.pick(2, 1, 0);
  hv.dbno(1, DbnoState::downed, 0);
  hv.pick(1, 1, 0);  // downed: for later (the Villain place is full: dropped when it comes)
  hv.dbno(1, DbnoState::up, 0);
  HvResult r;
  REQUIRE(hv.round_from(true, 1, 0, r));
  hv.pick(2, 0, kS);
  CHECK(hv.side(2) == HvSide::villain);
  r = {};
  REQUIRE(hv.round_from(true, 0, 2 * kS, r));
  CHECK(hv.side(2) == HvSide::hero);
  REQUIRE_FALSE(all_of<SideState>(r).empty());

  // Rounds off: the running round ends, no winner, and the host's stop is never refused.
  hv.pick(2, 1, 3 * kS);
  r = {};
  REQUIRE(hv.round_from(true, 1, 3 * kS, r));
  HvSettings free_play = s;
  free_play.rounds = false;
  r = hv.set_settings(free_play, 4 * kS);
  CHECK(hv.phase() == RoundPhase::ended);
  CHECK(all_of<RoundState>(r).back().winner == RoundWinner::none);
  r = {};
  CHECK(hv.round_from(true, 0, 5 * kS, r));
  CHECK_FALSE(hv.round_from(true, 1, 5 * kS, r));

  // The last Villain leaves: the round is over, no winner.
  hv.set_settings(s, 6 * kS);
  r = {};
  REQUIRE(hv.round_from(true, 1, 6 * kS, r));
  r = hv.leave(2, 7 * kS);
  CHECK(hv.phase() == RoundPhase::ended);
  CHECK(all_of<RoundState>(r).back().winner == RoundWinner::none);
}

TEST_CASE("heroes villains: a host sends only heroes_villains while off, else what differs from the defaults") {
  HvSettings s;
  s.villains = 5;
  CHECK(hv_wire_entries(s) == std::vector<ModSetting>{{"coop", "heroes_villains", "off"}});
  s.on = true;
  CHECK(hv_wire_entries(s).size() == 2);
  s.hero_respawns = 0;  // 0 is a choice, not "by mode"
  CHECK(hv_wire_entries(s).size() == 3);
  CHECK(hv_settings_of(hv_wire_entries(s)) == s);
}

TEST_CASE("heroes villains: nothing is takeable in a boss room") {
  HeroesVillains hv = with(2, on(1));
  hv.pick(2, 1, 0);
  HvTarget t = kFine;
  t.boss_room = true;
  for (const char* kind : {"Enemy_DungeonBoss_Gohma", "Enemy_Stalfos", "Enemy_Gohma_Larva"}) {
    CHECK(hv.check_take(2, kEnemy, kind, t, 0) == PossessReason::event_or_boss_room);
  }
}

TEST_CASE("heroes villains: the host assigns the sides, past the number, in a round, downed and joining late") {
  HvSettings s = on(1);
  s.rounds = true;
  s.host_sides = true;
  CHECK(hv_settings_of(hv_setting_entries(s)).host_sides);
  HeroesVillains hv = with(3, s);
  HvResult r = hv.pick(2, 1, 0);  // a player's own pick: refused
  CHECK(hv.side(2) == HvSide::hero);
  CHECK(entry(all_of<SideState>(r, 2)[0], 2)->reason == SideReason::host_picks);
  hv.assign(2, 1, 0);
  hv.assign(3, 1, 0);  // past the number
  CHECK(hv.side(2) == HvSide::villain);
  CHECK(hv.side(3) == HvSide::villain);
  REQUIRE(hv.round_from(true, 1, 0, r));
  hv.assign(3, kHvSideOther, 0);  // the host changes it in the round
  CHECK(hv.side(3) == HvSide::hero);
  hv.join(4, 0);
  hv.assign(4, 1, 0);  // a late joiner
  CHECK(hv.side(4) == HvSide::villain);
  hv.dbno(3, DbnoState::downed, 0);
  hv.assign(3, 1, 0);  // downed: once up
  CHECK(hv.side(3) == HvSide::hero);
  hv.dbno(3, DbnoState::up, 0);
  CHECK(hv.side(3) == HvSide::villain);
  // Back to Players pick: after the round the number counts again, and assign does nothing.
  s.host_sides = false;
  hv.set_settings(s, 0);
  r = HvResult{};
  REQUIRE(hv.round_from(true, 0, 0, r));
  hv.set_settings(s, 0);
  CHECK(hv.assign(1, 1, 0).out.empty());
  CHECK((hv.side(3) == HvSide::hero || hv.side(4) == HvSide::hero));
}

TEST_CASE("heroes villains: Infection, a Hero taken out joins the Villains until the round ends") {
  HvSettings s = on(1);
  s.rounds = true;
  s.infection = true;
  s.hero_respawns = 1;
  CHECK(hv_settings_of(hv_setting_entries(s)).infection);
  HeroesVillains hv = with(3, s);
  hv.pick(1, 1, 0);
  HvResult r;
  REQUIRE(hv.round_from(true, 1, 0, r));
  // A respawn left: a Hero still. The second time there is none.
  hv.dbno(2, DbnoState::spectating, kS);
  CHECK(hv.side(2) == HvSide::hero);
  hv.dbno(2, DbnoState::up, 2 * kS);
  hv.dbno(2, DbnoState::downed, 3 * kS);
  CHECK(hv.side(2) == HvSide::hero);  // a teammate may still revive them
  r = hv.dbno(2, DbnoState::spectating, 4 * kS);
  CHECK(hv.side(2) == HvSide::villain);
  CHECK(entry(all_of<SideState>(r).back(), 2)->reason == SideReason::infected);
  CHECK(hv.phase() == RoundPhase::running);
  // Joining mid-round: a Hero, one more to take out. The infected take no Villain place from the pick.
  hv.join(4, 5 * kS);
  CHECK(hv.side(4) == HvSide::hero);
  hv.dbno(2, DbnoState::up, 6 * kS);  // their game got them up
  hv.dbno(3, DbnoState::spectating, 7 * kS);
  hv.dbno(3, DbnoState::up, 8 * kS);
  hv.dbno(3, DbnoState::spectating, 9 * kS);
  CHECK(hv.side(3) == HvSide::villain);
  CHECK(hv.phase() == RoundPhase::running);
  hv.dbno(4, DbnoState::spectating, 10 * kS);
  hv.dbno(4, DbnoState::up, 11 * kS);
  r = hv.dbno(4, DbnoState::spectating, 12 * kS);  // the last Hero
  CHECK(hv.phase() == RoundPhase::ended);
  CHECK(all_of<RoundState>(r).back().winner == RoundWinner::villains);
  CHECK(hv.side(1) == HvSide::villain);  // picked: stays
  for (std::uint8_t p : {2, 3, 4}) CHECK(hv.side(p) == HvSide::hero);

  // No respawns at all: the first downing turns; the time then runs out with a Hero up.
  s.hero_respawns = 0;
  hv.set_settings(s, 20 * kS);
  for (std::uint8_t p : {2, 3, 4}) hv.dbno(p, DbnoState::up, 20 * kS);
  r = {};
  REQUIRE(hv.round_from(true, 1, 20 * kS, r));
  hv.dbno(2, DbnoState::downed, 21 * kS);
  CHECK(hv.side(2) == HvSide::villain);
  r = hv.tick(20 * kS + 600 * kS);
  CHECK(all_of<RoundState>(r).back().winner == RoundWinner::heroes);
  CHECK(hv.side(2) == HvSide::hero);
}

TEST_CASE("heroes villains: Infection, back by the host, a Villain asked for, and no Hero to take out") {
  HvSettings s = on(1);
  s.rounds = true;
  s.infection = true;
  s.hero_respawns = 0;
  s.host_sides = true;
  HeroesVillains hv = with(3, s);
  for (std::uint8_t p : {1, 2, 3}) hv.assign(p, 1, 0);
  HvResult r;
  CHECK_FALSE(hv.round_from(true, 1, 0, r));  // everyone a Villain
  hv.assign(2, 0, 0);
  hv.assign(3, 0, 0);
  REQUIRE(hv.round_from(true, 1, 0, r));
  // Spectating when infected, then moved back by the host: a Hero in play, not a lost one.
  hv.dbno(2, DbnoState::spectating, kS);
  REQUIRE(hv.side(2) == HvSide::villain);
  hv.dbno(2, DbnoState::up, 2 * kS);
  hv.assign(2, 0, 3 * kS);
  hv.dbno(3, DbnoState::downed, 4 * kS);  // the other one is taken out: player 2 still holds the round
  CHECK(hv.side(2) == HvSide::hero);
  CHECK(hv.phase() == RoundPhase::running);
  r = {};
  REQUIRE(hv.round_from(true, 0, 5 * kS, r));

  // A Hero who asked to be a Villain next round, then taken out: still one after the round.
  s.host_sides = false;
  s.villains = 2;
  hv.set_settings(s, 6 * kS);
  for (std::uint8_t p : {1, 2, 3}) hv.dbno(p, DbnoState::up, 6 * kS);
  hv.pick(2, 0, 6 * kS);
  hv.pick(3, 0, 6 * kS);
  REQUIRE(hv.side(1) == HvSide::villain);
  r = {};
  REQUIRE(hv.round_from(true, 1, 7 * kS, r));
  hv.pick(2, 1, 8 * kS);
  hv.dbno(2, DbnoState::downed, 9 * kS);
  REQUIRE(hv.side(2) == HvSide::villain);
  r = {};
  REQUIRE(hv.round_from(true, 0, 10 * kS, r));
  CHECK(hv.side(2) == HvSide::villain);
}

TEST_CASE("heroes villains: the Malice meter is told to its Villain alone, on a new meter and on each whole raise") {
  HvSettings s = on();
  HeroesVillains hv = with(3, s);
  const auto told = [&](std::uint64_t now) { return all_of<MaliceState>(hv.tick(now), 2); };
  CHECK(hv.tick(0).out.empty());  // no Villain, nothing to tell
  hv.pick(2, 1, 0);
  CHECK(told(0) == std::vector<MaliceState>{{2, 100, 0, PossessReason::none}});
  CHECK(told(kS).empty());
  CHECK(told(119 * kS).empty());
  CHECK(told(120 * kS) == std::vector<MaliceState>{{2, 200, 0, PossessReason::none}});
  CHECK(all_of<MaliceState>(hv.tick(240 * kS), 0).empty());  // to nobody else (this tick told 2 its third)
  CHECK(told(1000 * kS).empty());                            // full: no more
  // A Hero again, then a Villain: a new meter.
  hv.pick(2, 0, 1000 * kS);
  CHECK(told(1000 * kS).empty());
  hv.pick(2, 1, 1001 * kS);
  CHECK(told(1001 * kS) == std::vector<MaliceState>{{2, 100, 0, PossessReason::none}});
  // A round's start gives every Villain a new one, told though it is one raise again.
  s.rounds = true;
  hv.set_settings(s, 1002 * kS);
  HvResult r;
  REQUIRE(hv.round_from(true, 1, 1003 * kS, r));
  CHECK(told(1003 * kS) == std::vector<MaliceState>{{2, 100, 0, PossessReason::none}});
  // Malice spawns off: nothing told; on again: told.
  r = {};
  REQUIRE(hv.round_from(true, 0, 1004 * kS, r));
  s.malice = false;
  hv.set_settings(s, 1004 * kS);
  CHECK(told(1004 * kS).empty());
  s.malice = true;
  hv.set_settings(s, 1005 * kS);
  CHECK(told(1005 * kS).size() == 1);
  hv.stop(1006 * kS);
  CHECK(told(1300 * kS).empty());
}

TEST_CASE("heroes villains: a raise is refused by each rule and paid only when allowed") {
  HvSettings s = on();
  s.villain_lives = 1;
  HeroesVillains hv = with(3, s);
  const auto why = [&](const HvTarget& t, std::string_view kind = "Enemy_Moblin", std::uint8_t who = 2,
                       std::uint64_t now = 0) { return hv.check_raise(who, kind, t, now); };
  HvTarget here;  // (a raise names no enemy: known and dead are not read)
  here.in_reach = true;
  hv.pick(2, 1, 0);
  hv.tick(0);
  CHECK(why(here) == PossessReason::none);
  CHECK(why(here, "Enemy_Moblin", 1) == PossessReason::not_villain);
  CHECK(why(here, "Enemy_Moblin", 9) == PossessReason::not_villain);
  CHECK(why(here, "Enemy_DungeonBoss_PhantomGanon") == PossessReason::kind);
  HvTarget t = here;
  t.in_reach = false;
  CHECK(why(t) == PossessReason::range);
  for (bool HvTarget::* flag : {&HvTarget::outside, &HvTarget::boss_room, &HvTarget::busy}) {
    t = here;
    t.*flag = true;
    CHECK(why(t) == PossessReason::event_or_boss_room);
  }
  t = here;
  t.hero_m = 6.0;
  CHECK(why(t) == PossessReason::near_hero);
  t.hero_m = 6.1;
  CHECK(why(t) == PossessReason::none);
  t.shielded_m = 5.0;
  CHECK(why(t) == PossessReason::near_hero);

  // Allowed: 100 points, told by the answer alone.
  CHECK(all_of<MaliceState>(hv.raise_answer(2, 7, PossessReason::none, 60 * kS), 2) ==
        std::vector<MaliceState>{{2, 50, 7, PossessReason::none}});
  CHECK(hv.tick(60 * kS).out.empty());
  CHECK(why(here, "Enemy_Moblin", 2, 60 * kS) == PossessReason::no_malice);
  // A refusal costs nothing, and an allowed one with no points left is a refusal.
  CHECK(all_of<MaliceState>(hv.raise_answer(2, 8, PossessReason::range, 60 * kS), 2) ==
        std::vector<MaliceState>{{2, 50, 8, PossessReason::range}});
  CHECK(all_of<MaliceState>(hv.raise_answer(2, 9, PossessReason::none, 60 * kS), 2) ==
        std::vector<MaliceState>{{2, 50, 9, PossessReason::no_malice}});
  CHECK(all_of<MaliceState>(hv.tick(120 * kS), 2) == std::vector<MaliceState>{{2, 100, 0, PossessReason::none}});

  // One a second; a dropped one does not push the next back.
  CHECK(hv.raise_due(2, 130 * kS));
  CHECK_FALSE(hv.raise_due(2, 130 * kS + kS / 2));
  CHECK(hv.raise_due(2, 131 * kS));
  CHECK_FALSE(hv.raise_due(9, 131 * kS));

  hv.took(2, kEnemy, 1, 140 * kS);
  CHECK(why(here, "Enemy_Moblin", 2, 140 * kS) == PossessReason::taken);
  HvResult r;
  REQUIRE(hv.from_owner(2, from_game(PossessStatus::died, 1), 141 * kS, r));
  CHECK(why(here, "Enemy_Moblin", 2, 200 * kS) == PossessReason::lives_spent);
  s.malice = false;
  hv.set_settings(s, 200 * kS);
  CHECK(why(here, "Enemy_Moblin", 2, 200 * kS) == PossessReason::mode_off);
  hv.stop(201 * kS);
  CHECK(why(here, "Enemy_Moblin", 2, 201 * kS) == PossessReason::mode_off);
}

TEST_CASE("heroes villains: Malice starts with a raise, grows with time, losses and hits, and pays for a raise") {
  HvSettings s = on();
  HeroesVillains hv = with(2, s);
  CHECK(hv.malice(1, 0) == 0);  // a Hero has none
  hv.pick(2, 1, 0);
  CHECK(hv.malice(2, 0) == kHvMaliceRaise);
  CHECK(hv.malice(2, 60 * kS) == 150);  // half a raise in half of 120 s
  CHECK(hv.malice(2, 3600 * kS) == kHvMaliceMax);
  hv.hurt(2, 1, 60 * kS);
  hv.hurt(1, 2, 60 * kS);  // a Hero's hit earns nothing
  CHECK(hv.malice(2, 60 * kS) == 175);
  for (int i = 0; i < 20; ++i) hv.hurt(2, 1, 60 * kS + kS / 2);  // a flood within the second earns nothing
  CHECK(hv.malice(2, 60 * kS) == 175);
  CHECK(hv.spend_malice(2, 60 * kS));
  CHECK_FALSE(hv.spend_malice(2, 60 * kS));
  hv.took(2, kEnemy, 1, 60 * kS);
  HvResult r;
  CHECK(hv.from_owner(2, from_game(PossessStatus::died, 1), 60 * kS, r));
  CHECK(hv.malice(2, 60 * kS) == 125);
  s.malice_s = 0;  // a new rate counts from now
  hv.set_settings(s, 90 * kS);
  CHECK(hv.malice(2, 900 * kS) == 150);
  s.malice = false;
  hv.set_settings(s, 900 * kS);
  CHECK(hv.malice(2, 900 * kS) == 0);
  CHECK_FALSE(hv.spend_malice(2, 900 * kS));

  const HvSettings read = hv_settings_of({{"coop", "hv_malice", "9,45,x"}});
  CHECK(read.malice);
  CHECK(read.malice_start == 3);
  CHECK(read.malice_s == 45);
  CHECK(read.malice_loss_pct == 50);
  CHECK(read.malice_hit_pct == 25);
  CHECK_FALSE(hv_settings_of({{"coop", "hv_malice", "off"}}).malice);
  HvSettings mine = on();
  mine.malice_hit_pct = 50;
  CHECK(hv_settings_of(hv_wire_entries(mine)) == mine);
}

TEST_CASE("heroes villains: by default one Villain for every two Heroes, and nobody is put out when one leaves") {
  HvSettings s;
  s.on = true;
  HeroesVillains hv = with(6, s);
  hv.pick(2, 1, 0);
  hv.pick(3, 1, 0);
  hv.pick(4, 1, 0);
  CHECK(hv.side(2) == HvSide::villain);
  CHECK(hv.side(3) == HvSide::villain);
  CHECK(hv.side(4) == HvSide::hero);  // 6 players: 2 Villains, 4 Heroes
  hv.leave(6, 0);
  CHECK(hv.side(3) == HvSide::villain);
  CHECK(hv_settings_of({{"coop", "hv_villains", "auto"}}).villains == 0);
  CHECK(hv_settings_of({{"coop", "hv_villains", "4"}}).villains == 4);
}

TEST_CASE("heroes villains: the hv_more words") {
  CHECK(hv_settings_of({{"coop", "hv_more", "new,navi"}}).navi_look);  // a word not known is skipped
  HvSettings s = on();
  s.navi_look = true;
  CHECK(hv_settings_of(hv_wire_entries(s)) == s);
}

TEST_CASE("heroes villains: a round bound to an area, a Hero away too long is out, and the sides swap after it") {
  HvSettings s = on();
  s.rounds = true;
  s.round_area = true;
  s.swap_sides = true;
  HeroesVillains hv = with(3, s);
  hv.pick(2, 1, 0);
  for (std::uint8_t p = 1; p <= 3; ++p) hv.place(p, "FireTemple");
  HvResult r;
  REQUIRE(hv.round_from(true, 1, 0, r, "FireTemple"));
  CHECK(hv.area() == "FireTemple");
  hv.place(1, "HyruleField");
  hv.tick(kS);
  hv.place(1, "FireTemple");  // back in time: the clock starts again
  hv.tick(20 * kS);
  hv.place(1, "HyruleField");
  hv.tick(21 * kS);
  hv.tick(40 * kS);
  hv.place(3, "HyruleField");
  hv.tick(41 * kS);
  hv.tick(52 * kS);  // 1 is out, 3 still has time
  CHECK(hv.phase() == RoundPhase::running);
  hv.tick(72 * kS);
  CHECK(hv.phase() == RoundPhase::ended);  // both Heroes are out: the Villains win
  CHECK(hv.area().empty());
  CHECK(hv.side(1) == HvSide::villain);  // never one, the lowest number first
  CHECK(hv.side(2) == HvSide::hero);
  CHECK(hv.side(3) == HvSide::hero);
  REQUIRE(hv.round_from(true, 1, 80 * kS, r, "FireTemple"));
  hv.round_from(true, 0, 81 * kS, r);  // stopped, no winner: no swap
  CHECK(hv.side(1) == HvSide::villain);

  CHECK(hv_settings_of(hv_wire_entries(s)) == s);
}

TEST_CASE("heroes villains: a round's score follows its end, and the reward switches travel") {
  HvSettings s = on();
  s.rounds = true;
  HeroesVillains hv = with(3, s);
  hv.pick(2, 1, 0);
  HvResult r;
  REQUIRE(hv.round_from(true, 1, 0, r));
  hv.took(2, kEnemy, 1, 0);
  CHECK(hv.from_owner(2, from_game(PossessStatus::died, 1), kS, r));
  hv.dbno(3, DbnoState::downed, 2 * kS);
  hv.dbno(3, DbnoState::spectating, 3 * kS);
  HvResult end;
  hv.round_from(true, 0, 4 * kS, end);
  const auto score = all_of<HvScore>(end);
  REQUIRE(score.size() == 1);
  CHECK(score[0].players == std::vector<ScoreEntry>{{1, 1, 0}, {3, 0, 1}});

  s.score = s.banish_hearts = s.fanfare = false;
  CHECK(hv_settings_of(hv_wire_entries(s)) == s);
  hv.set_settings(s, 5 * kS);
  HvResult again;
  REQUIRE(hv.round_from(true, 1, 6 * kS, again));
  hv.dbno(3, DbnoState::up, 6 * kS);
  hv.dbno(3, DbnoState::spectating, 7 * kS);
  HvResult quiet;
  hv.round_from(true, 0, 8 * kS, quiet);
  CHECK(all_of<HvScore>(quiet).empty());
}

TEST_CASE("heroes villains setup: a place is fixed at the Start, its rounds are played there only") {
  HvSettings s = on(1);
  s.rounds = true;
  s.place = "FireTemple";
  HeroesVillains hv;
  for (std::uint8_t p = 1; p <= 2; ++p) hv.join(p, 0);
  hv.set_settings(s, 0);
  CHECK(hv.kept_place() == "FireTemple");
  CHECK(hv.place().empty());  // staged: no place yet
  hv.start(0, 0);
  CHECK(hv.place() == "FireTemple");
  hv.pick(2, 1, 0);
  s.place = "WaterTemple";  // a new place while running counts at the next Start
  hv.set_settings(s, 0);
  CHECK(hv.place() == "FireTemple");
  HvResult r;
  CHECK_FALSE(hv.round_from(true, 1, 0, r, "DeathMountainCrater_Adult"));  // the host is not there
  REQUIRE(hv.round_from(true, 1, 0, r, "FireTemple"));
  CHECK(hv.area() == "FireTemple");
  hv.stop(0);
  CHECK(hv.place().empty());
  hv.start(0, 0);
  CHECK(hv.place() == "WaterTemple");
  s.on = false;
  hv.set_settings(s, 0);
  CHECK(hv.place().empty());
}

TEST_CASE("heroes villains: Open world, the Heroes' win is told once, not after a reload nor to a joiner") {
  HeroesVillains hv = with(3, on(1));
  hv.pick(2, 1, 0);
  HvResult r;
  CHECK_FALSE(hv.beaten(false, 2, kS, r));  // a Villain's word is not enough
  CHECK(r.out.empty());
  REQUIRE(hv.beaten(false, 3, kS, r));
  auto told = all_of<RoundState>(r);
  REQUIRE(told.size() == 2);
  CHECK(told[0].phase == RoundPhase::ended);
  CHECK(told[0].winner == RoundWinner::heroes);
  CHECK(told[1].phase == RoundPhase::none);
  // The host's game saw it too, or the save is loaded and the boss beaten again.
  r = {};
  CHECK(hv.beaten(true, 1, 60 * kS, r));
  CHECK(r.out.empty());
  // A player who joins after it hears of no win.
  r = hv.join(4, 61 * kS);
  for (const auto& o : r.out) {
    if (const auto* m = std::get_if<RoundState>(&o.message)) CHECK(m->phase == RoundPhase::none);
  }
  // A new match tells its own. Rounds and the mode off tell none.
  hv.stop(70 * kS);
  r = {};
  CHECK_FALSE(hv.beaten(true, 1, 71 * kS, r));
  hv.start(0, 72 * kS);
  CHECK(hv.beaten(true, 1, 73 * kS, r));
  CHECK(all_of<RoundState>(r).size() == 2);
  HvSettings rounds = on(1);
  rounds.rounds = true;
  HeroesVillains timed = with(2, rounds);
  r = {};
  CHECK_FALSE(timed.beaten(true, 1, 0, r));
}

TEST_CASE("heroes villains: Open world, the Villains stop the Heroes when no respawn is left, and the match goes on") {
  HvSettings s = on(1);
  s.hero_respawns = 0;
  HeroesVillains hv = with(3, s);
  hv.pick(3, 1, 0);
  const auto stops = [](const HvResult& r) {
    int n = 0;
    for (const RoundState& m : all_of<RoundState>(r)) n += m.phase == RoundPhase::ended && m.winner == RoundWinner::villains;
    return n;
  };
  for (int again = 0; again < 2; ++again) {  // the respawns are full again after it: it can happen again
    const std::uint64_t t = std::uint64_t(again) * 100 * kS;
    int n = stops(hv.dbno(1, DbnoState::downed, t));
    n += stops(hv.dbno(2, DbnoState::downed, t + kS));
    CHECK(n == 0);  // both down: the Game Over comes first
    n += stops(hv.dbno(1, DbnoState::out, t + 2 * kS));
    n += stops(hv.dbno(2, DbnoState::out, t + 2 * kS));
    CHECK(n == 1);
    CHECK(stops(hv.dbno(1, DbnoState::up, t + 30 * kS)) == 0);
    CHECK(stops(hv.dbno(2, DbnoState::up, t + 31 * kS)) == 0);
    CHECK(hv.phase() == RoundPhase::none);
  }
  // Unlimited respawns (the default): never.
  HeroesVillains free = with(2, on(1));
  free.pick(2, 1, 0);
  CHECK(stops(free.dbno(1, DbnoState::downed, 0)) == 0);
  CHECK(stops(free.dbno(1, DbnoState::out, kS)) == 0);
}

TEST_CASE("heroes villains: a Villain's lives are unlimited in every preset") {
  for (int p = 0; p < 3; ++p) CHECK(hv_preset(p, on(1)).villain_lives == kHvUnlimited);
}

TEST_CASE("heroes villains: Open world, a Hero who drops and rejoins neither hides nor repeats the Villains' win") {
  HvSettings s = on(1);
  s.hero_respawns = 0;
  HeroesVillains hv = with(3, s);
  hv.pick(3, 1, 0);
  const auto stops = [](const HvResult& r) {
    int n = 0;
    for (const RoundState& m : all_of<RoundState>(r)) n += m.phase == RoundPhase::ended && m.winner == RoundWinner::villains;
    return n;
  };
  // Player 2 drops at the Game Over and is back in it: told when its game says so.
  CHECK(stops(hv.dbno(2, DbnoState::out, 1 * kS)) == 0);
  hv.away(2, 2 * kS);
  hv.back(2, 3 * kS);
  CHECK(stops(hv.dbno(1, DbnoState::out, 4 * kS)) == 0);
  CHECK(stops(hv.dbno(2, DbnoState::out, 5 * kS)) == 1);
  // The same again after the win: not told twice.
  CHECK(stops(hv.away(2, 6 * kS)) == 0);
  hv.back(2, 7 * kS);
  CHECK(stops(hv.dbno(2, DbnoState::out, 8 * kS)) == 0);
  // Back up, which its game does not tell: the next time all are out is a new win.
  hv.away(2, 9 * kS);
  hv.back(2, 10 * kS);
  CHECK(stops(hv.dbno(2, DbnoState::downed, 60 * kS)) == 0);
  CHECK(stops(hv.dbno(2, DbnoState::out, 61 * kS)) == 1);
  // A Hero who is up holds it off while its place is kept; the hold's end tells it.
  hv.dbno(1, DbnoState::up, 100 * kS);
  hv.away(1, 101 * kS);
  CHECK(stops(hv.dbno(2, DbnoState::up, 102 * kS)) == 0);
  CHECK(stops(hv.dbno(2, DbnoState::out, 103 * kS)) == 0);
  CHECK(stops(hv.leave(1, 131 * kS)) == 1);
}

// design-player-left-hold-0153 phase 3: a dropped player's place waits for its rejoin.
TEST_CASE("heroes villains: a dropped Villain keeps its side and lives, and holds the round") {
  HvSettings s = on();
  s.rounds = true;
  s.villain_lives = 3;
  HeroesVillains hv = with(3, s);
  hv.pick(3, 1, 0);
  HvResult r;
  REQUIRE(hv.round_from(true, 1, 0, r));
  hv.took(3, kEnemy, 1, 0);
  HvResult died;
  REQUIRE(hv.from_owner(3, from_game(PossessStatus::died, 1), 1 * kS, died));
  REQUIRE(hv.left(3) == 2);
  hv.took(3, kEnemy, 2, 10 * kS);

  r = hv.away(3, 12 * kS);
  REQUIRE(all_of<PossessState>(r).size() == 1);
  CHECK(all_of<PossessState>(r)[0].status == PossessStatus::released);
  CHECK(r.unlock == std::vector<ObjectId>{kEnemy});
  CHECK(all_of<SideState>(r).empty());   // (the sides did not change: no line in any chat)
  CHECK(hv.phase() == RoundPhase::running);
  r = hv.back(3, 30 * kS);
  CHECK(hv.side(3) == HvSide::villain);
  CHECK(hv.left(3) == 2);
  REQUIRE(all_of<SideState>(r).size() == 1);
  CHECK(all_of<RoundState>(r).size() == 1);

  // Not back: the hold's end is a leave, and the round has no Villain.
  hv.away(3, 40 * kS);
  CHECK(hv.phase() == RoundPhase::running);
  hv.leave(3, 70 * kS);
  CHECK(hv.phase() == RoundPhase::ended);
  // A player with no place kept comes in as any other.
  hv.back(3, 71 * kS);
  CHECK(hv.side(3) == HvSide::hero);
}

TEST_CASE("heroes villains: no round starts for a Villain who is not there") {
  HvSettings s = on();
  s.rounds = true;
  HeroesVillains hv = with(3, s);
  hv.pick(3, 1, 0);
  hv.away(3, 0);
  HvResult r;
  CHECK_FALSE(hv.round_from(true, 1, 1 * kS, r));
  hv.back(3, 2 * kS);
  CHECK(hv.round_from(true, 1, 3 * kS, r));
}

TEST_CASE("heroes villains: a dropped Hero comes back up, and pays for the state it dropped in once") {
  HvSettings s = on();
  s.rounds = true;
  s.hero_respawns = 2;
  HeroesVillains hv = with(3, s);
  hv.pick(3, 1, 0);
  HvResult r;
  REQUIRE(hv.round_from(true, 1, 0, r));
  REQUIRE(hv.left(2) == 2);

  // Dropped downed, back up: its game tells nothing, and it is up.
  hv.dbno(2, DbnoState::downed, 1 * kS);
  hv.away(2, 2 * kS);
  CHECK(hv.shielded(2, 3 * kS));
  hv.back(2, 5 * kS);
  hv.status(2, 0, 5 * kS);
  CHECK_FALSE(hv.shielded(2, 60 * kS));
  CHECK(hv.left(2) == 2);

  // Dropped downed, back spectating: one respawn.
  hv.dbno(2, DbnoState::downed, 61 * kS);
  hv.away(2, 62 * kS);
  hv.back(2, 63 * kS);
  hv.dbno(2, DbnoState::spectating, 63 * kS);
  CHECK(hv.left(2) == 1);

  // Dropped spectating (twice, before its game said a word), back spectating: paid already.
  hv.away(2, 64 * kS);
  hv.back(2, 65 * kS);
  hv.away(2, 66 * kS);
  hv.back(2, 67 * kS);
  hv.dbno(2, DbnoState::spectating, 67 * kS);
  CHECK(hv.left(2) == 1);
  // The next one is a new one.
  hv.dbno(2, DbnoState::up, 68 * kS);
  hv.dbno(2, DbnoState::spectating, 69 * kS);
  CHECK(hv.left(2) == 0);

  // Out (spectating with none left): out again when it says so, and with the other Hero out the Villains win.
  hv.dbno(2, DbnoState::up, 70 * kS);
  hv.dbno(2, DbnoState::spectating, 71 * kS);
  hv.away(2, 72 * kS);
  hv.back(2, 73 * kS);
  hv.dbno(1, DbnoState::spectating, 74 * kS);
  hv.dbno(1, DbnoState::up, 75 * kS);
  hv.dbno(1, DbnoState::spectating, 76 * kS);
  hv.dbno(1, DbnoState::up, 77 * kS);
  hv.dbno(1, DbnoState::spectating, 78 * kS);
  CHECK(hv.phase() == RoundPhase::running);
  hv.dbno(2, DbnoState::spectating, 79 * kS);
  CHECK(hv.phase() == RoundPhase::ended);
}

TEST_CASE("heroes villains: a dropped Hero is not up when the time runs out") {
  for (const bool returns : {true, false}) {
    CAPTURE(returns);
    HvSettings s = on();
    s.rounds = true;
    s.round_min = 5;
    HeroesVillains hv = with(2, s);
    hv.pick(2, 1, 0);
    HvResult r;
    REQUIRE(hv.round_from(true, 1, 0, r));
    hv.away(1, 290 * kS);
    if (returns) hv.back(1, 295 * kS);
    r = hv.tick(300 * kS);
    REQUIRE(all_of<RoundState>(r).size() == 1);
    CHECK(all_of<RoundState>(r)[0].winner == (returns ? RoundWinner::heroes : RoundWinner::villains));
  }
}

TEST_CASE("heroes villains: a dropped Villain earns no Malice, and is told its meter once back") {
  HvSettings s = on();
  s.malice = true;
  s.malice_start = 1;
  s.malice_s = 60;
  HeroesVillains hv = with(2, s);
  hv.pick(2, 1, 0);
  REQUIRE(all_of<MaliceState>(hv.tick(1 * kS), 2).size() == 1);
  const std::uint16_t before = hv.malice(2, 10 * kS);
  hv.away(2, 10 * kS);
  CHECK(all_of<MaliceState>(hv.tick(20 * kS), 2).empty());
  CHECK(hv.malice(2, 39 * kS) == before);
  hv.back(2, 39 * kS);
  CHECK(hv.malice(2, 39 * kS) == before);
  CHECK(all_of<MaliceState>(hv.tick(39 * kS), 2).size() == 1);
  CHECK(hv.malice(2, 69 * kS) > before);
}

TEST_CASE("heroes villains: a dropped Hero's time outside the round's area stands still") {
  HvSettings s = on();
  s.rounds = true;
  s.round_area = true;
  s.hero_respawns = 0;
  HeroesVillains hv = with(3, s);
  hv.pick(3, 1, 0);
  for (std::uint8_t p = 1; p <= 3; ++p) hv.place(p, "Temple");
  HvResult r;
  REQUIRE(hv.round_from(true, 1, 0, r, "Temple"));
  hv.dbno(2, DbnoState::spectating, 0);   // (player 1 decides the round)
  hv.place(1, "Field");
  hv.tick(1 * kS);
  hv.away(1, 11 * kS);        // 10 s outside
  hv.tick(36 * kS);
  hv.back(1, 40 * kS);
  hv.tick(41 * kS);
  hv.place(1, "Temple");      // back inside in time
  hv.tick(42 * kS);
  hv.place(1, "Field");
  hv.tick(43 * kS);
  hv.away(1, 44 * kS);
  hv.back(1, 70 * kS);
  hv.tick(98 * kS);
  CHECK(hv.phase() == RoundPhase::running);
  hv.tick(100 * kS);          // 30 s outside with the game in
  CHECK(hv.phase() == RoundPhase::ended);
}
