// Tests for the difficulty rules: the scaler and presets every side shares
// (coop/protocol/difficulty.hpp) and the game's side of them
// (lichii/hook/coop_difficulty.cpp, no emulator code).
#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <set>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

#include "coop/protocol/difficulty.hpp"
#include "coop_difficulty.h"
#include "coop_enemy_forms_kinds.h"
#include "coop_joint_costs.h"
#include "coop_rogue_waves.h"

using CoopDifficulty::Choice;
using CoopDifficulty::Preset;
using CoopDifficulty::Slider;
using CoopDifficulty::Values;
namespace proto = coop::protocol;

TEST_CASE("difficulty: the automatic scaler grows with each further player and stops at its caps") {
  CHECK(proto::auto_difficulty(0) == Values{100, 100, 100, 100, 100});
  CHECK(proto::auto_difficulty(1) == Values{100, 100, 100, 100, 100});  // alone: the game as it is
  CHECK(proto::auto_difficulty(2) == Values{150, 105, 125, 160, 105});
  CHECK(proto::auto_difficulty(3) == Values{180, 110, 150, 220, 110});
  CHECK(proto::auto_difficulty(4) == Values{210, 115, 175, 270, 115});
  CHECK(proto::auto_difficulty(5) == Values{240, 120, 200, 320, 120});
  CHECK(proto::auto_difficulty(6) == Values{270, 125, 200, 370, 125});
  CHECK(proto::auto_difficulty(7) == Values{300, 125, 200, 420, 125});
  CHECK(proto::auto_difficulty(16) == Values{300, 125, 200, 800, 125});
  CHECK(proto::auto_difficulty(1000000) == Values{300, 125, 200, 800, 125});
  Values before = proto::auto_difficulty(1);
  for (std::size_t players = 2; players <= 16; ++players) {
    const Values now = proto::auto_difficulty(players);
    CHECK(proto::valid_difficulty(now));
    CHECK(now.hp_pct >= before.hp_pct);
    CHECK(now.damage_pct >= before.damage_pct);
    CHECK(now.count_pct >= before.count_pct);
    // Bosses: life grows with every further player up to the cap; damage as the enemies'.
    CHECK((now.boss_hp_pct > before.boss_hp_pct || now.boss_hp_pct == proto::kAutoMaxBossHpPct));
    CHECK(now.boss_hp_pct <= before.boss_hp_pct + proto::kAutoBossHpFirstStep);
    CHECK(now.boss_damage_pct == now.damage_pct);
    before = now;
  }
}

TEST_CASE("difficulty: our own Damage taken changes only what enemies take from our Link") {
  using CoopDifficulty::Kind;
  CHECK(CoopDifficulty::DamageTakenStep(100, 1) == 125);
  CHECK(CoopDifficulty::DamageTakenStep(150, 1) == 50);
  CHECK(CoopDifficulty::DamageTakenStep(80) == 75);
  auto kinds = std::make_unique<CoopDifficulty::Kinds>();
  constexpr std::uint64_t kEnemy = 0x30'0000'7000, kEnemyLife = 0x30'0000'8000, kLinkLife = 0x30'0000'9000;
  CHECK(kinds->Mark(kEnemy, Kind::enemy));
  CHECK(kinds->Mark(kEnemyLife, Kind::enemy_life));
  CHECK(kinds->Mark(kLinkLife, Kind::our_link_life));
  auto attacker_of = [&] { return kEnemy; };
  CHECK(kinds->Step(kLinkLife, 8, Values{}, 0, attacker_of, 50) == 4);
  CHECK(kinds->Step(kLinkLife, 8, Values{}, 0, attacker_of, 150) == 12);
  CHECK(kinds->Step(kEnemyLife, 8, Values{}, 0, attacker_of, 50) == 8);  // enemies' life: untouched
}

TEST_CASE("difficulty: a big enemy hit at Normal takes its full scaled damage") {
  auto kinds = std::make_unique<CoopDifficulty::Kinds>();
  constexpr std::uint64_t kLink = 0x1000, kEnemy = 0x2000;
  kinds->Mark(kLink, CoopDifficulty::Kind::our_link_life);
  kinds->Mark(kEnemy, CoopDifficulty::Kind::enemy);
  const auto enemy = [] { return kEnemy; };
  CHECK(kinds->Step(kLink, 16, Values{}, 0, enemy) == 16);  // 4 hearts, more than half of 3
  CHECK(kinds->Step(kLink, 16, proto::auto_difficulty(6), 0, enemy) == 20);  // 6 players: 125%
}

TEST_CASE("difficulty: without scaling the level is fixed, whatever the number of players") {
  Choice hard;
  hard.auto_scale = false;
  hard.preset = Preset::hard;
  Choice custom;
  custom.auto_scale = false;
  custom.preset = Preset::custom;
  custom.custom = proto::bosses_as_enemies({325, 75, 250});
  for (std::size_t players : {1u, 2u, 7u, 16u}) {
    CHECK(proto::difficulty_in_force(hard, players) == Values{200, 150, 150, 200, 150});
    CHECK(proto::difficulty_in_force(custom, players) == Values{325, 75, 250, 325, 75});
  }
  // The sliders do not change a preset, and are kept within their ends.
  hard.custom = {500, 400, 300};
  CHECK(proto::difficulty_in_force(hard, 2) == Values{200, 150, 150, 200, 150});
  custom.custom = proto::bosses_as_enemies({9999, 1, 50});
  CHECK(proto::difficulty_in_force(custom, 2) == Values{500, 25, 100, 500, 25});
}

TEST_CASE("difficulty: with scaling the level multiplies the player-count factor") {
  CHECK(proto::difficulty_in_force(Choice{}, 1) == Values{100, 100, 100});
  CHECK(proto::difficulty_in_force(Choice{}, 3) == proto::auto_difficulty(3));
  Choice level;
  for (std::size_t players = 1; players <= 16; ++players) {
    const Values normal = proto::difficulty_in_force(level, players);
    for (const Preset p : {Preset::easy, Preset::normal, Preset::hard}) {
      level.preset = p;
      const Values now = proto::difficulty_in_force(level, players);
      CHECK(proto::valid_difficulty(now));
      // Hard is never easier than Normal, nor Easy harder, at any number of players.
      if (p == Preset::hard) CHECK(now.boss_hp_pct >= normal.boss_hp_pct);
      if (p == Preset::easy) CHECK(now.boss_hp_pct <= normal.boss_hp_pct);
    }
    level.preset = Preset::normal;
  }
  level.preset = Preset::hard;
  CHECK(proto::difficulty_in_force(level, 1) == Values{200, 150, 150, 200, 150});
  const Values f = proto::auto_difficulty(2);
  CHECK(proto::difficulty_in_force(level, 2) == proto::scaled_difficulty(proto::preset_difficulty(Preset::hard), f));
  // Each product is kept within its ends.
  CHECK(proto::difficulty_in_force(level, 16).hp_pct == proto::kMaxHpPct);
  CHECK(proto::difficulty_in_force(level, 16).boss_hp_pct == proto::kMaxBossHpPct);
  // The list names the level; Normal, scaled, is the list's Automatic.
  CHECK(proto::listed_difficulty(Choice{}) == proto::ListedDifficulty::automatic);
  CHECK(proto::listed_difficulty(level) == proto::ListedDifficulty::hard);
}

TEST_CASE("difficulty: presets and slider ends are valid values") {
  for (const Preset p : {Preset::easy, Preset::normal, Preset::hard, Preset::custom}) {
    CHECK(proto::valid_difficulty(proto::preset_difficulty(p)));
  }
  CHECK(proto::preset_difficulty(Preset::normal) == Values{100, 100, 100});
  CHECK(proto::preset_difficulty(Preset::easy).damage_pct < 100);
  CHECK(proto::preset_difficulty(Preset::hard).hp_pct > 100);
  CHECK(proto::valid_difficulty({25, 25, 100}));
  CHECK(proto::valid_difficulty({500, 400, 300}));
  CHECK_FALSE(proto::valid_difficulty({24, 100, 100}));
  CHECK_FALSE(proto::valid_difficulty({100, 401, 100}));
  CHECK_FALSE(proto::valid_difficulty({100, 100, 99}));  // enemies are never taken away
  CHECK_FALSE(proto::valid_difficulty({100, 100, 301}));
}

TEST_CASE("difficulty: the level and the scaling are set apart, and a moved slider makes Custom") {
  const Choice start;
  CHECK(start.auto_scale);
  const Choice hard = CoopDifficulty::WithPreset(start, Preset::hard);
  CHECK(hard.auto_scale);
  CHECK(hard.preset == Preset::hard);
  CHECK_FALSE(CoopDifficulty::WithAuto(hard, false).auto_scale);
  CHECK(CoopDifficulty::WithAuto(hard, false).preset == Preset::hard);

  // A slider starts from the level's own values, not the scaled ones.
  Choice c = CoopDifficulty::WithSlider(hard, Slider::hp, +1);
  CHECK(c.auto_scale);
  CHECK(c.preset == Preset::custom);
  CHECK(c.custom == Values{225, 150, 150, 225, 150});
  c = CoopDifficulty::WithSlider(c, Slider::damage, -2);
  CHECK(c.custom == Values{225, 100, 150, 225, 100});
  c = CoopDifficulty::WithSlider(c, Slider::count, -1);
  CHECK(c.custom == Values{225, 100, 125, 225, 100});
  // The ends hold.
  CHECK(CoopDifficulty::WithSlider(start, Slider::hp, +100).custom.hp_pct == 500);
  CHECK(CoopDifficulty::WithSlider(start, Slider::hp, -100).custom.hp_pct == 25);
  CHECK(CoopDifficulty::WithSlider(start, Slider::damage, +100).custom.damage_pct == 400);
  CHECK(CoopDifficulty::WithSlider(start, Slider::damage, -100).custom.damage_pct == 25);
  CHECK(CoopDifficulty::WithSlider(start, Slider::count, +100).custom.count_pct == 300);
  CHECK(CoopDifficulty::WithSlider(start, Slider::count, -100).custom.count_pct == 100);
}

TEST_CASE("difficulty: the line for the chat and the menu") {
  CHECK(CoopDifficulty::Describe(Choice{}, proto::auto_difficulty(3), 3) ==
        "Normal (3 players): life 180%, damage 110%, enemies 150%; bosses: life 220%, damage 110%");
  CHECK(CoopDifficulty::Describe(Choice{}, proto::auto_difficulty(1), 1) ==
        "Normal (1 player): life 100%, damage 100%, enemies 100%; bosses: life 100%, damage 100%");
  const Choice hard = CoopDifficulty::WithAuto(CoopDifficulty::WithPreset(Choice{}, Preset::hard), false);
  CHECK(CoopDifficulty::Describe(hard, proto::preset_difficulty(Preset::hard), 3) ==
        "Hard: life 200%, damage 150%, enemies 150%");
  CHECK(CoopDifficulty::PresetName(Preset::easy) == "Easy");
  CHECK(CoopDifficulty::PresetName(Preset::custom) == "Custom");
}

TEST_CASE("difficulty: the notices of a change: the enemies' line, then the bosses' (A306)") {
  using Lines = std::vector<std::string>;
  CHECK(CoopDifficulty::Notices(Choice{}, proto::auto_difficulty(3), 3) ==
        Lines{"Difficulty: Normal, 3 players: life 180%, damage 110%, enemies 150%", "Bosses: life 220%, damage 110%"});
  CHECK(CoopDifficulty::Notices(Choice{}, proto::auto_difficulty(1), 1).front() ==
        "Difficulty: Normal, 1 player: life 100%, damage 100%, enemies 100%");
  const Choice hard = CoopDifficulty::WithAuto(CoopDifficulty::WithPreset(Choice{}, Preset::hard), false);
  CHECK(CoopDifficulty::Notices(hard, proto::preset_difficulty(Preset::hard), 3) ==
        Lines{"Difficulty: Hard: life 200%, damage 150%, enemies 150%"});
}

TEST_CASE("difficulty: the host's choice is kept as text and read back") {
  Choice c;
  c.auto_scale = false;
  c.preset = Preset::custom;
  c.custom = {325, 75, 250};
  const std::string text = CoopDifficulty::FormatChoice(c);
  CHECK(CoopDifficulty::ParseChoice(text) == c);
  // A file without boss lines: bosses as the enemies. The host's boss values are in force as set.
  const auto old_file = CoopDifficulty::ParseChoice("scale = 0\npreset = custom\nhp = 300\ndamage = 50\n");
  REQUIRE(old_file);
  CHECK(proto::level_difficulty(*old_file) == Values{300, 50, 100, 300, 50});
  Choice bosses = *old_file;
  bosses.custom.boss_damage_pct = 200;
  CHECK(proto::difficulty_in_force(bosses, 1) == Values{300, 50, 100, 300, 200});
  CHECK(CoopDifficulty::ParseChoice(CoopDifficulty::FormatChoice(bosses)) == bosses);
  CHECK(CoopDifficulty::ParseChoice(CoopDifficulty::FormatChoice(Choice{})) == Choice{});
  const Choice easy = CoopDifficulty::WithPreset(Choice{}, Preset::easy);
  CHECK(CoopDifficulty::ParseChoice(CoopDifficulty::FormatChoice(easy)) == easy);
  // Windows line ends, comments and blank lines; keys left out keep their defaults.
  CHECK(CoopDifficulty::ParseChoice("; mine\r\n\r\nscale = 0\r\npreset=hard\r\n") ==
        CoopDifficulty::WithAuto(CoopDifficulty::WithPreset(Choice{}, Preset::hard), false));
  // A file from before the levels scaled: "auto = 1" was Normal by the players, whatever preset it kept.
  CHECK(CoopDifficulty::ParseChoice("auto = 1\npreset = hard\n") == Choice{});
  CHECK(CoopDifficulty::ParseChoice("auto = 0\npreset = hard\n") ==
        CoopDifficulty::WithAuto(CoopDifficulty::WithPreset(Choice{}, Preset::hard), false));
  // Anything else is no choice at all.
  CHECK_FALSE(CoopDifficulty::ParseChoice(""));
  CHECK_FALSE(CoopDifficulty::ParseChoice("# nothing\n"));
  CHECK_FALSE(CoopDifficulty::ParseChoice("auto = yes\n"));
  CHECK_FALSE(CoopDifficulty::ParseChoice("preset = brutal\n"));
  CHECK_FALSE(CoopDifficulty::ParseChoice("hp = 9999\n"));
  CHECK_FALSE(CoopDifficulty::ParseChoice("hp = 20x\n"));
  CHECK_FALSE(CoopDifficulty::ParseChoice("count = 50\n"));
  CHECK_FALSE(CoopDifficulty::ParseChoice("speed = 2\n"));
  CHECK_FALSE(CoopDifficulty::ParseChoice("auto\n"));
}

TEST_CASE("difficulty: a new host offers its kept choice once, and only when nobody chose") {
  const std::optional<Choice> hard = CoopDifficulty::WithPreset(Choice{}, Preset::hard);
  CHECK(CoopDifficulty::OffersKept(true, 0, hard, false, Choice{}));
  CHECK(CoopDifficulty::OffersKept(true, 0, CoopDifficulty::WithAuto(Choice{}, false), false, Choice{}));
  CHECK_FALSE(CoopDifficulty::OffersKept(false, 0, hard, false, Choice{}));  // a guest never
  CHECK_FALSE(CoopDifficulty::OffersKept(true, 2, hard, false, Choice{}));   // the host before chose
  CHECK_FALSE(CoopDifficulty::OffersKept(true, 0, hard, true, Choice{}));    // once
  CHECK_FALSE(CoopDifficulty::OffersKept(true, 0, std::nullopt, false, Choice{}));
  CHECK_FALSE(CoopDifficulty::OffersKept(true, 0, Choice{}, false, Choice{}));  // the default already
  // the lobby was made with a difficulty (Host page / coop_server --difficulty): the server says it
  CHECK_FALSE(CoopDifficulty::OffersKept(true, 0, hard, false, *hard));
}

TEST_CASE("difficulty: enemy life is how much of each hit an enemy takes") {
  using CoopDifficulty::EnemyTakes;
  std::int32_t carry = 0;
  CHECK(EnemyTakes(4, 100, carry) == 4);
  CHECK(carry == 0);
  CHECK(EnemyTakes(6, 300, carry) == 2);  // a third
  CHECK(carry == 0);
  CHECK(EnemyTakes(0, 300, carry) == 0);   // no damage this frame
  CHECK(EnemyTakes(-3, 300, carry) == -3);  // a heal is not scaled
  CHECK(carry == 0);
  // A one-life Keese at 200% takes two hits, at 300% three.
  for (std::uint16_t pct : {200, 300, 500}) {
    carry = 0;
    int hits = 0;
    std::int32_t life = 1;
    while (life > 0) {
      life -= EnemyTakes(1, pct, carry);
      ++hits;
    }
    CHECK(hits == pct / 100);
  }
  // At less than 100% a hit takes more: 75% is four thirds.
  carry = 0;
  CHECK(EnemyTakes(3, 75, carry) == 4);
  CHECK(carry == 0);
  CHECK(EnemyTakes(1, 75, carry) == 1);  // 1.33
  CHECK(EnemyTakes(1, 75, carry) == 1);  // 1.33 + .33
  CHECK(EnemyTakes(1, 75, carry) == 2);  // the parts add up to one more
  // Many small hits take what one big one does, at every slider mark.
  for (std::uint16_t pct = coop::protocol::kMinHpPct; pct <= coop::protocol::kMaxHpPct;
       pct += coop::protocol::kDifficultyStep) {
    std::int32_t small_carry = 0;
    std::int32_t big_carry = 0;
    std::int32_t small = 0;
    for (int hit = 0; hit < 600; ++hit) {
      small += EnemyTakes(1, pct, small_carry);
      CHECK(small_carry >= 0);
      CHECK(small_carry < pct);
    }
    CHECK(small == EnemyTakes(600, pct, big_carry));
    CHECK(small == 600 * 100 / pct);
  }
  // A carry out of range (another value's) cannot make a hit take more.
  carry = 99999;
  CHECK(EnemyTakes(1, 300, carry) == 1);  // (299 + 100) / 300
  carry = -5;
  CHECK(EnemyTakes(1, 300, carry) == 0);
  CHECK(EnemyTakes(INT32_MAX, 25, carry) == INT32_MAX);  // no overflow
}

TEST_CASE("difficulty: an enemy's hits to kill are its life times the setting, rounded to the nearest hit") {
  // Player report 2026-11-24 (2 players, automatic: enemy life 140%, count 125%): "at 125% mobs took way
  // more hits". The carry started at 0, so the first hit always rounded down: a one-life enemy took two
  // sword hits at 125% and 140%, as at 200%. Now it starts at half the first hit (kEnemyFirstCarry).
  using CoopDifficulty::Kind;
  using CoopDifficulty::Kinds;
  const auto none = [] { return std::uint64_t{0}; };
  const auto hits_to_kill = [&](Kind kind, std::int32_t life, std::int32_t hit, const Values& values) {
    auto kinds = std::make_unique<Kinds>();
    constexpr std::uint64_t kLife = 0x40'0000'1000;
    REQUIRE(kinds->Mark(kLife, kind));
    int hits = 0;
    while (life > 0 && hits < 1000) {
      life -= kinds->Step(kLife, hit, values, 0, none);
      ++hits;
    }
    return hits;
  };
  const auto enemy = [&](std::int32_t life, std::int32_t hit, std::uint16_t pct) {
    return hits_to_kill(Kind::enemy_life, life, hit, Values{pct, 100, 100});
  };
  struct Row {
    std::int32_t life, hit;
    std::uint16_t pct;
    int hits;
  };
  for (const Row r : {
           // a 1-life Keese or Skulltula with the Kokiri Sword (1 a hit)
           Row{1, 1, 100, 1}, Row{1, 1, 125, 1}, Row{1, 1, 140, 1}, Row{1, 1, 150, 1}, Row{1, 1, 175, 2},
           Row{1, 1, 200, 2}, Row{1, 1, 300, 3},
           // a 2-life Deku Baba
           Row{2, 1, 100, 2}, Row{2, 1, 125, 2}, Row{2, 1, 140, 3}, Row{2, 1, 150, 3}, Row{2, 1, 200, 4},
           // an 8-life enemy (a Lizalfos): 8 hits at 100%, 10 at 125%, 12 at 150%
           Row{8, 1, 100, 8}, Row{8, 1, 125, 10}, Row{8, 1, 140, 11}, Row{8, 1, 150, 12}, Row{8, 1, 175, 14},
           Row{8, 1, 200, 16},
           // the Master Sword (2 a hit)
           Row{1, 2, 125, 1}, Row{1, 2, 200, 1}, Row{2, 2, 200, 2}, Row{8, 2, 100, 4}, Row{8, 2, 125, 5},
           Row{8, 2, 140, 6}, Row{8, 2, 150, 6}, Row{8, 2, 200, 8},
       }) {
    CAPTURE(r.life);
    CAPTURE(r.hit);
    CAPTURE(r.pct);
    CHECK(enemy(r.life, r.hit, r.pct) == r.hits);
  }
  // At every slider mark, for lives 1..24 and hits 1..4 of one size: never further than half a hit from
  // life * pct / 100 / hit, and never fewer hits than at 100% (a big hit at a small step cannot kill sooner).
  for (std::uint16_t pct = coop::protocol::kMinHpPct; pct <= coop::protocol::kMaxHpPct;
       pct += coop::protocol::kDifficultyStep) {
    for (std::int32_t life = 1; life <= 24; ++life) {
      for (std::int32_t hit = 1; hit <= 4; ++hit) {
        CAPTURE(pct);
        CAPTURE(life);
        CAPTURE(hit);
        const int hits = enemy(life, hit, pct);
        const double exact = static_cast<double>(life) * pct / 100.0 / hit;
        if (50 * hit < pct) {  // (half the hit fits under one life point)
          CHECK(std::abs(hits - exact) <= 0.5);
        }
        CHECK(hits >= 1);
        if (pct >= 100) {
          CHECK(hits >= enemy(life, hit, 100));
        }
      }
    }
  }
  // The same rule for enemies folded in a dungeon (life x count) and bosses. Automatic, 2 players: enemies
  // 150%, count 125% (a no-spot enemy with its one extra folds to 300%), bosses 160%.
  const Values two = proto::auto_difficulty(2);
  CHECK(two.hp_pct == 150);
  CHECK(two.count_pct == 125);
  CHECK(two.boss_hp_pct == 160);
  CHECK(hits_to_kill(Kind::enemy_life, 1, 1, two) == 1);         // was 2
  CHECK(hits_to_kill(Kind::folded_enemy_life, 1, 1, two) == 2);  // a Treatment::fold enemy: 187% (1.87 hits)
  CHECK(hits_to_kill(Kind::boss_life, 1, 1, two) == 2);
  // Gohma (life 21, the Kokiri Sword's 1 a hit on her eye, 2 players): 34 hits, as at 160%.
  CHECK(hits_to_kill(Kind::boss_life, 21, 1, two) == 34);
  CHECK(hits_to_kill(Kind::boss_life, 21, 1, Values{}) == 21);
}

TEST_CASE("difficulty: enemy damage on Link carries the parts of a quarter heart") {
  using CoopDifficulty::LinkTakes;
  std::int32_t carry = 0;
  CHECK(LinkTakes(4, 100, carry) == 4);
  CHECK(LinkTakes(4, 150, carry) == 6);
  CHECK(LinkTakes(4, 200, carry) == 8);
  CHECK(LinkTakes(0, 200, carry) == 0);
  CHECK(LinkTakes(-2, 200, carry) == -2);  // a heal is not damage
  // Quarter-heart hits at 120%: every fifth costs one more.
  carry = 0;
  int total = 0;
  for (int hit = 0; hit < 10; ++hit) {
    total += LinkTakes(1, 120, carry);
  }
  CHECK(total == 12);
  // At 50% every second one is free; ten cost five.
  carry = 0;
  CHECK(LinkTakes(1, 50, carry) == 0);
  CHECK(LinkTakes(1, 50, carry) == 1);
  // Many small hits cost what one big one does.
  for (std::uint16_t pct = coop::protocol::kMinDamagePct; pct <= coop::protocol::kMaxDamagePct;
       pct += coop::protocol::kDifficultyStep) {
    std::int32_t small_carry = 0;
    std::int32_t big_carry = 0;
    int sum = 0;
    for (int hit = 0; hit < 100; ++hit) {
      sum += LinkTakes(1, pct, small_carry);
    }
    CHECK(sum == LinkTakes(100, pct, big_carry));
    CHECK(sum == pct);
  }
  CHECK(LinkTakes(INT32_MAX, 400, carry) == INT32_MAX);  // no overflow
}

TEST_CASE("difficulty: enemies are Enemy_ actors and their shots") {
  CHECK(CoopDifficulty::IsEnemy("Enemy_Keese", false));
  CHECK(CoopDifficulty::IsEnemy("Enemy_DungeonBoss_Gohma", false));
  CHECK(CoopDifficulty::IsEnemy("Octorok_Bullet", true));
  CHECK_FALSE(CoopDifficulty::IsEnemy("Player_Child", false));
  CHECK_FALSE(CoopDifficulty::IsEnemy("Animal_Cucco", false));
  CHECK_FALSE(CoopDifficulty::IsEnemy("Obj_Pot", false));
}

TEST_CASE("difficulty: the Life step scales enemies' hits, and enemies' hits on our Link only") {
  using CoopDifficulty::Kind;
  constexpr std::uint64_t kNow = 1000;
  auto kinds = std::make_unique<CoopDifficulty::Kinds>();
  constexpr std::uint64_t kKeeseLife = 0x10'0000'1000, kKeese = 0x10'0000'2000;
  constexpr std::uint64_t kLinkLife = 0x10'0000'3000, kOctorokShot = 0x10'0000'4000;
  constexpr std::uint64_t kPot = 0x10'0000'5000, kCopyLife = 0x10'0000'6000;
  CHECK(kinds->Mark(kKeeseLife, Kind::enemy_life));
  CHECK(kinds->Mark(kKeese, Kind::enemy));
  CHECK(kinds->Mark(kOctorokShot, Kind::enemy));
  CHECK(kinds->Mark(kLinkLife, Kind::our_link_life));
  CHECK_FALSE(kinds->Mark(0, Kind::enemy));
  CHECK(kinds->Of(kKeese) == Kind::enemy);
  CHECK(kinds->Of(kPot) == Kind::none);
  CHECK(kinds->Of(0) == Kind::none);

  const Values hard{300, 200, 100};
  std::uint64_t attacker = kKeese;
  int asked = 0;
  auto attacker_of = [&] {
    ++asked;
    return attacker;
  };
  // An enemy: a third of each hit, the parts carried (from half its first hit: 150, 250, 350).
  CHECK(kinds->Step(kKeeseLife, 1, hard, kNow, attacker_of) == 0);
  CHECK(kinds->Step(kKeeseLife, 1, hard, kNow, attacker_of) == 0);
  CHECK(kinds->Step(kKeeseLife, 1, hard, kNow, attacker_of) == 1);
  CHECK(kinds->Step(kKeeseLife, -1, hard, kNow, attacker_of) == -1);
  CHECK(asked == 0);  // an enemy's attacker is never read
  CHECK(kinds->EnemyHits() == 3);
  // A component the walk did not mark (another player's copy not seen yet, a pot): as the game has it.
  CHECK(kinds->Step(kCopyLife, 5, hard, kNow, attacker_of) == 5);
  // Our Link: double from an enemy and from an enemy's shot...
  CHECK(kinds->Step(kLinkLife, 4, hard, kNow, attacker_of) == 8);
  attacker = kOctorokShot;
  CHECK(kinds->Step(kLinkLife, 2, hard, kNow, attacker_of) == 4);
  CHECK(kinds->LinkHits() == 2);
  // ...but not from anything else: a fall, fire, a PvP hit (our own Link stands in as its attacker).
  attacker = 0;
  CHECK(kinds->Step(kLinkLife, 4, hard, kNow, attacker_of) == 4);
  attacker = kLinkLife;
  CHECK(kinds->Step(kLinkLife, 4, hard, kNow, attacker_of) == 4);
  attacker = kPot;
  CHECK(kinds->Step(kLinkLife, 4, hard, kNow, attacker_of) == 4);
  CHECK(kinds->LinkHits() == 2);
  // At 100% nothing changes and nothing is counted.
  attacker = kKeese;
  const Values normal{};
  CHECK(kinds->Step(kLinkLife, 3, normal, kNow, attacker_of) == 3);
  CHECK(kinds->Step(kKeeseLife, 3, normal, kNow, attacker_of) == 3);
  CHECK(kinds->EnemyHits() == 3);
  CHECK(kinds->LinkHits() == 2);
  // A carry made at other values is dropped: at 200% the Keese starts afresh.
  CHECK(kinds->Step(kKeeseLife, 1, hard, kNow, attacker_of) == 0);  // carry 150 at 300
  CHECK(kinds->Step(kKeeseLife, 1, Values{200, 100, 100}, kNow, attacker_of) == 0);  // 150 / 200, not 250 / 200
  CHECK(kinds->Step(kKeeseLife, 1, Values{200, 100, 100}, kNow, attacker_of) == 1);
  // Marked again as something else (the address is another actor's now): its carry goes.
  CHECK(kinds->Step(kKeeseLife, 1, hard, kNow, attacker_of) == 0);
  CHECK(kinds->Mark(kKeeseLife, Kind::our_link_life));
  CHECK(kinds->Of(kKeeseLife) == Kind::our_link_life);
  // A new scene forgets everything.
  kinds->Clear();
  CHECK(kinds->Of(kKeese) == Kind::none);
  CHECK(kinds->Step(kKeeseLife, 3, hard, kNow, attacker_of) == 3);
}

TEST_CASE("difficulty: a full kinds table marks nothing more and scales nothing it does not know") {
  using CoopDifficulty::Kind;
  auto kinds = std::make_unique<CoopDifficulty::Kinds>();
  std::size_t marked = 0;
  for (std::uint64_t i = 1; i <= 4 * CoopDifficulty::Kinds::kSlots; ++i) {
    if (kinds->Mark(i << 4, Kind::enemy_life)) {
      ++marked;
    }
  }
  CHECK(marked >= CoopDifficulty::Kinds::kSlots / 2);
  CHECK(marked <= CoopDifficulty::Kinds::kSlots);
  // Everything marked is found again; nothing else is.
  std::size_t found = 0;
  for (std::uint64_t i = 1; i <= 4 * CoopDifficulty::Kinds::kSlots; ++i) {
    found += kinds->Of(i << 4) == Kind::enemy_life ? 1 : 0;
  }
  CHECK(found == marked);
  CHECK(kinds->Of(0x7777'0000'0000) == Kind::none);
  // The refused ones of a walk are counted when it ends (for the log), with what the table holds.
  CHECK(kinds->Unmarked() == 0);
  kinds->Sweep();
  CHECK(kinds->Unmarked() == 4 * CoopDifficulty::Kinds::kSlots - marked);
  CHECK(kinds->Held() == marked);
  kinds->Sweep();  // (a walk that refused nothing)
  CHECK(kinds->Unmarked() == 0);
  kinds->Clear();
  CHECK(kinds->Unmarked() == 0);
  CHECK(kinds->Held() == 0);
}

TEST_CASE("difficulty: an address the walk no longer marks gives its slot back (row 270)") {
  using CoopDifficulty::Kind;
  using CoopDifficulty::Kinds;
  auto kinds = std::make_unique<Kinds>();
  const std::uint64_t kLink = 0x5000'0010;
  // One scene, never left: 40 enemies alive at a time (an actor and a Life component each), and every few
  // seconds they are other ones at other addresses (a night's Stalchildren, a boss's shots). Far more
  // addresses than slots pass through; none is ever refused, and each one alive is scaled.
  const std::uint64_t kAlive = 40;
  const std::uint64_t kWaves = 200;  // 200 * 80 = 16000 addresses through 1024 slots
  for (std::uint64_t wave = 0; wave < kWaves; ++wave) {
    const std::uint64_t base = 0x6000'0000 + wave * 0x10000;
    for (std::uint64_t walk = 0; walk < Kinds::kKeepWalks + 10; ++walk) {
      CHECK(kinds->Mark(kLink, Kind::our_link_life));
      for (std::uint64_t i = 0; i < kAlive; ++i) {
        CHECK(kinds->Mark(base + i * 0x200, Kind::enemy));
        CHECK(kinds->Mark(base + i * 0x200 + 0x100, Kind::enemy_life));
      }
      kinds->Sweep();
      CHECK(kinds->Unmarked() == 0);
    }
    CHECK(kinds->Of(base) == Kind::enemy);
    CHECK(kinds->Of(base + 0x100) == Kind::enemy_life);
    CHECK(kinds->Of(kLink) == Kind::our_link_life);
    CHECK(kinds->Held() <= 1 + 4 * kAlive);  // this wave's and at most the one before's
    if (wave > 0) {
      CHECK(kinds->Of(base - 0x10000) == Kind::none);  // the wave before: gone, its slots free
    }
  }
}

TEST_CASE("difficulty: a slot is kept while its address is marked, and through a few walks that miss it") {
  using CoopDifficulty::Kind;
  using CoopDifficulty::Kinds;
  auto kinds = std::make_unique<Kinds>();
  const CoopDifficulty::Values hard{150, 150, 100};
  const auto none = [] { return std::uint64_t{0}; };
  const std::uint64_t kLife = 0x7000'0100;
  CHECK(kinds->Mark(kLife, Kind::enemy_life));
  CHECK(kinds->Step(kLife, 1, hard, 0, none) == 1);  // 1 at 150% life, from half a point: 1 now, none carried
  for (std::uint64_t walk = 0; walk + 1 < Kinds::kKeepWalks; ++walk) {
    kinds->Sweep();  // (walks that do not read it: a load, a missed read)
  }
  CHECK(kinds->Of(kLife) == Kind::enemy_life);
  CHECK(kinds->Mark(kLife, Kind::enemy_life));  // read again: the same slot, its carry kept
  CHECK(kinds->Step(kLife, 1, hard, 0, none) == 0);  // 100 / 150 (afresh it would take 1 again)
  for (std::uint64_t walk = 0; walk < Kinds::kKeepWalks; ++walk) {
    kinds->Sweep();
  }
  CHECK(kinds->Of(kLife) == Kind::enemy_life);  // (its own walk and kKeepWalks - 1 more: still held)
  kinds->Sweep();
  CHECK(kinds->Of(kLife) == Kind::none);  // gone for good: freed
  CHECK(kinds->Step(kLife, 3, hard, 0, none) == 3);
  CHECK(kinds->Held() == 0);
}

TEST_CASE("difficulty: an address past a freed slot is still found, and marked again in its own slot") {
  using CoopDifficulty::Kind;
  using CoopDifficulty::Kinds;
  auto kinds = std::make_unique<Kinds>();
  // Enough addresses that many share a probe run; the even ones are then left to go.
  const std::uint64_t kCount = 600;
  const auto address = [](std::uint64_t i) { return 0x8000'0000 + i * 0x130; };
  std::vector<bool> in(kCount, false);
  for (std::uint64_t i = 0; i < kCount; ++i) {
    in[i] = kinds->Mark(address(i), Kind::enemy);
  }
  kinds->Sweep();
  for (std::uint64_t walk = 0; walk < Kinds::kKeepWalks; ++walk) {
    for (std::uint64_t i = 1; i < kCount; i += 2) {
      if (in[i]) {
        CHECK(kinds->Mark(address(i), Kind::enemy));
      }
    }
    kinds->Sweep();
  }
  std::uint64_t odd = 0;
  for (std::uint64_t i = 0; i < kCount; ++i) {
    if (i % 2 == 0) {
      CHECK(kinds->Of(address(i)) == Kind::none);
    } else if (in[i]) {
      ++odd;
      CHECK(kinds->Of(address(i)) == Kind::enemy);
    }
  }
  CHECK(kinds->Held() == odd);
  // A kept address marked again takes no second slot; new addresses take the freed ones.
  for (std::uint64_t i = 1; i < kCount; i += 2) {
    if (in[i]) {
      CHECK(kinds->Mark(address(i), Kind::folded_enemy));
    }
  }
  for (std::uint64_t i = 0; i < kCount; i += 2) {
    CHECK(kinds->Mark(0x9000'0000 + i * 0x130, Kind::boss));
  }
  kinds->Sweep();
  CHECK(kinds->Unmarked() == 0);
  CHECK(kinds->Held() == odd + kCount / 2);
  for (std::uint64_t i = 1; i < kCount; i += 2) {
    if (in[i]) {
      CHECK(kinds->Of(address(i)) == Kind::folded_enemy);
    }
  }
}

TEST_CASE("difficulty: a reused address is no enemy any more once the walk sees another actor there") {
  using CoopDifficulty::Kind;
  auto kinds = std::make_unique<CoopDifficulty::Kinds>();
  constexpr std::uint64_t kKeese = 0x20'0000'1000, kLinkLife = 0x20'0000'2000, kKeeseLife = 0x20'0000'3000;
  constexpr std::uint64_t kNow = 1000;
  CHECK(kinds->Mark(kKeese, Kind::enemy));
  CHECK(kinds->Mark(kKeeseLife, Kind::enemy_life));
  CHECK(kinds->Mark(kLinkLife, Kind::our_link_life));
  const CoopDifficulty::Values hard{300, 200, 100};
  std::uint64_t attacker = kKeese;
  auto attacker_of = [&] { return attacker; };
  CHECK(kinds->Step(kLinkLife, 2, hard, kNow, attacker_of) == 4);
  // The Keese died; our own bomb is at its address now: its blast is not the enemies' damage.
  kinds->Forget(kKeese);
  CHECK(kinds->Of(kKeese) == Kind::none);
  CHECK(kinds->Step(kLinkLife, 2, hard, kNow, attacker_of) == 2);
  // A pot's Life component where the Keese's was: taken as the game has it.
  kinds->Forget(kKeeseLife);
  CHECK(kinds->Step(kKeeseLife, 3, hard, kNow, attacker_of) == 3);
  // Forgetting what is no enemy (our Link, an address never marked) changes nothing and adds nothing.
  kinds->Forget(kLinkLife);
  kinds->Forget(0x20'0000'9000);
  CHECK(kinds->Of(kLinkLife) == Kind::our_link_life);
  CHECK(kinds->Of(0x20'0000'9000) == Kind::none);
  // An enemy there again: marked again.
  CHECK(kinds->Mark(kKeese, Kind::enemy));
  CHECK(kinds->Step(kLinkLife, 2, hard, kNow, attacker_of) == 4);
}

TEST_CASE("difficulty: another player's replayed hit is not scaled a second time") {
  using CoopDifficulty::Kind;
  using CoopDifficulty::Kinds;
  auto kinds = std::make_unique<Kinds>();
  constexpr std::uint64_t kLife = 0x30'0000'1000, kUnknown = 0x30'0000'2000;
  const CoopDifficulty::Values hard{200, 100, 100};
  auto none = [] { return std::uint64_t{0}; };
  CHECK(kinds->Mark(kLife, Kind::enemy_life));
  // The dealer's game scaled it (4 of 8 at 200%); the replay of 4 here takes 4.
  kinds->Pass(kLife, 4, 1000);
  CHECK(kinds->Step(kLife, 4, hard, 1010, none) == 4);
  CHECK(kinds->EnemyHits() == 0);
  // Our own hit after it is scaled again.
  CHECK(kinds->Step(kLife, 4, hard, 1020, none) == 2);
  // A replay and our own hit in the same frame: the replay whole, ours halved.
  kinds->Pass(kLife, 2, 2000);
  CHECK(kinds->Step(kLife, 6, hard, 2010, none) == 2 + 2);
  // Two replays before one step add up.
  kinds->Pass(kLife, 1, 3000);
  kinds->Pass(kLife, 2, 3005);
  CHECK(kinds->Step(kLife, 3, hard, 3010, none) == 3);
  // A replay the game never took as a hit (written as life after 400 ms) does not let a later hit through.
  kinds->Pass(kLife, 4, 4000);
  CHECK(kinds->Step(kLife, 4, hard, 4000 + Kinds::kPassMs, none) == 2);
  CHECK(kinds->Step(kLife, 4, hard, 4000 + Kinds::kPassMs + 10, none) == 2);
  // An old pass is not added to a new one.
  kinds->Pass(kLife, 4, 5000);
  kinds->Pass(kLife, 1, 5000 + Kinds::kPassMs);
  CHECK(kinds->Step(kLife, 5, hard, 5000 + Kinds::kPassMs + 1, none) == 1 + 2);
  // Nothing for an unmarked component or a non-positive amount; marked again, the pass goes.
  kinds->Pass(kUnknown, 4, 6000);
  CHECK(kinds->Step(kUnknown, 4, hard, 6001, none) == 4);
  kinds->Pass(kLife, -3, 6000);
  kinds->Pass(kLife, 4, 6000);
  CHECK(kinds->Mark(kLife, Kind::our_link_life));
  CHECK(kinds->Mark(kLife, Kind::enemy_life));
  CHECK(kinds->Step(kLife, 4, hard, 6001, none) == 2);
}

TEST_CASE("difficulty: extra enemies are picked by the placement key alone") {
  using CoopDifficulty::ExtraCount;
  for (std::uint64_t key = 0; key < 50; ++key) {
    CHECK(ExtraCount(key, 100) == 0);
    CHECK(ExtraCount(key, 99) == 0);
    CHECK(ExtraCount(key, 200) == 1);
    CHECK(ExtraCount(key, 300) == 2);
    // Raising the count only ever adds.
    CHECK(ExtraCount(key, 125) <= ExtraCount(key, 150));
    CHECK(ExtraCount(key, 150) <= ExtraCount(key, 175));
    CHECK(ExtraCount(key, 175) <= ExtraCount(key, 200));
    CHECK(ExtraCount(key, 250) >= 1);
    CHECK(ExtraCount(key, 250) <= 2);
  }
  // About the asked share, over many keys (keys of one room differ in few bits).
  for (std::uint16_t pct : {125, 150, 175, 250}) {
    unsigned extra = 0;
    for (std::uint64_t i = 0; i < 4000; ++i) {
      extra += ExtraCount(0x5a17c0de00000000ULL + i * 0x10, pct);
    }
    const double share = extra / 4000.0;
    CHECK(share > (pct - 100) / 100.0 - 0.04);
    CHECK(share < (pct - 100) / 100.0 + 0.04);
  }
}

TEST_CASE("difficulty: which placed enemies get extras") {
  using CoopDifficulty::GetsExtras;
  constexpr std::uint64_t kPlaced = 0x1234'5678'9abc'def0ULL;
  CHECK(GetsExtras("Enemy_Keese", kPlaced, true, false));
  CHECK(GetsExtras("Enemy_Dekubaba", kPlaced, true, false));
  CHECK_FALSE(GetsExtras("Enemy_Octorok", kPlaced, true, false));  // water: its weight (no land spot)
  CHECK_FALSE(GetsExtras("Enemy_Keese", 0, true, false));  // made by the game, not placed
  CHECK_FALSE(GetsExtras("Enemy_Keese", ~std::uint64_t{0}, true, false));
  CHECK_FALSE(GetsExtras("Enemy_Keese", kPlaced, false, false));  // no life read: a helper
  CHECK_FALSE(GetsExtras("Enemy_Keese", kPlaced, true, true));    // the sync's own kind
  CHECK_FALSE(GetsExtras("Animal_Cucco", kPlaced, true, false));
  CHECK_FALSE(GetsExtras("Npc_Kokiri", kPlaced, true, false));
  for (const char* never : {"Enemy_DungeonBoss_Gohma", "Enemy_MiddleBoss_DarkLink", "Enemy_Dodongo_Attention",
                            "Enemy_FlockGuayManager", "Enemy_Guay_Flock", "Enemy_Skullwalltula",
                            "Enemy_DeadHand_Hand", "Enemy_Gohma_Larva", "Enemy_BabyDodongo", "Enemy_Gohma_Egg",
                            "Enemy_Skulltula_Gold", "Enemy_Scrub_Business_Seed", "Enemy_Open_DodongoCave_01",
                            "Enemy_PhantomGanonHorse", "Enemy_Peahat_AircraftCarrier", "Enemy_MoblinClub_ShockWave",
                            "Enemy_Stalchild_LandBattle", "Enemy_KotakeKoumeBattleManager"}) {
    CHECK_MESSAGE(!GetsExtras(never, kPlaced, true, false), std::string(never));
  }
}

namespace {
using CoopDifficulty::Point;
float Flat(const Point& a, const Point& b) { return std::hypot(a[0] - b[0], a[2] - b[2]); }

// Placement data for the planning tests: areas of placed enemies and their floor markers.
struct World {
  struct Data {
    std::string name;
    std::vector<CoopDifficulty::AreaEnemy> enemies;
    std::vector<CoopDifficulty::Marker> ground;
  };
  std::vector<std::unique_ptr<Data>> areas;
  Data& Add(std::string name) {
    areas.push_back(std::make_unique<Data>());
    areas.back()->name = std::move(name);
    return *areas.back();
  }
  // `n` enemies named `name` (ids first on) on a 12 m grid, each with a floor marker 3 m away on four sides.
  Data& Grid(std::string area, std::string_view name, std::uint64_t first, int n) {
    Data& d = Add(std::move(area));
    for (int i = 0; i < n; ++i) {
      const Point at{12.0f * float(i % 10), 0.0f, 12.0f * float(i / 10)};
      d.enemies.push_back({first + std::uint64_t(i), name, at});
      for (const auto& [dx, dz] : {std::pair{3.0f, 0.0f}, {0.0f, 3.0f}, {-3.0f, 0.0f}, {0.0f, -3.0f}}) {
        d.ground.push_back({at[0] + dx, at[1], at[2] + dz});
      }
    }
    return d;
  }
  CoopDifficulty::Extras::Lookup Lookup() const {
    return [this](std::uint64_t hash) -> std::optional<CoopDifficulty::Area> {
      for (const auto& d : areas) {
        for (const auto& e : d->enemies) {
          if (e.hash == hash) {
            return CoopDifficulty::Area{d->name, d->enemies, d->ground};
          }
        }
      }
      return std::nullopt;
    };
  }
};

std::vector<CoopDifficulty::Extras::Original> Walk(const World::Data& d) {
  std::vector<CoopDifficulty::Extras::Original> walk;
  for (const auto& e : d.enemies) {
    walk.push_back({std::string(e.name), e.hash});
  }
  return walk;
}
}  // namespace

TEST_CASE("difficulty: an extra's placement id is the same in every game") {
  using CoopDifficulty::ExtraHash;
  std::set<std::uint64_t> ids;
  for (std::uint64_t hash : {1ULL, 2ULL, 0x8000'0000'0000'0000ULL, 0x1234'5678'9abc'def0ULL}) {
    for (unsigned i = 0; i < 3; ++i) {
      const std::uint64_t id = ExtraHash(hash, i);
      CHECK(id == ExtraHash(hash, i));
      CHECK(id != 0);
      CHECK(id != ~std::uint64_t{0});
      CHECK(id != hash);
      ids.insert(id);
    }
  }
  CHECK(ids.size() == 12);  // all different
}

TEST_CASE("difficulty: an extra stands only on a floor marker, apart from every enemy") {
  using CoopDifficulty::ApartFor;
  using CoopDifficulty::FindSpot;
  CHECK(ApartFor("Enemy_Moblin") == 3.5f);
  CHECK(ApartFor("Enemy_Keese") == 2.0f);
  CHECK(ApartFor("Enemy_Deku_Something") == 2.5f);
  const Point from{0.0f, 5.0f, 0.0f};
  CHECK_FALSE(FindSpot(from, "Enemy_Stalfos", {}, {}).has_value());  // no marker: no spot
  // Markers too far, on another floor, or too near the enemy itself: none.
  const std::vector<CoopDifficulty::Marker> useless{{9.0f, 5.0f, 0.0f},    // beyond kSpotReachM
                                   {5.0f, 6.5f, 0.0f},    // 1.5 m up
                                   {0.0f, 3.9f, 5.0f},    // 1.1 m down (a pit's floor)
                                   {2.0f, 5.0f, 2.0f}};   // under 3.5 m from it
  CHECK_FALSE(FindSpot(from, "Enemy_Stalfos", useless, {}).has_value());
  // Two good ones: the nearer first, exactly the marker (never a point worked out between two).
  std::vector<CoopDifficulty::Marker> ground = useless;
  ground.push_back({0.0f, 5.5f, -7.0f});
  ground.push_back({4.0f, 4.5f, 0.0f});
  const auto spot = FindSpot(from, "Enemy_Stalfos", ground, {});
  REQUIRE(spot.has_value());
  CHECK(*spot == Point{4.0f, 4.5f, 0.0f});
  // Taken (another extra), or another enemy stands within 3.5 m of it: the other marker.
  CHECK(FindSpot(from, "Enemy_Stalfos", ground, {*spot}) == Point{0.0f, 5.5f, -7.0f});
  CHECK(FindSpot(from, "Enemy_Stalfos", ground, {{5.0f, 4.5f, 2.0f}}) == Point{0.0f, 5.5f, -7.0f});
  CHECK_FALSE(FindSpot(from, "Enemy_Stalfos", ground, {*spot, {0.0f, 5.5f, -6.0f}}).has_value());
  // A smaller enemy may stand nearer: 2 m for a Keese.
  CHECK(FindSpot(from, "Enemy_Keese", ground, {}) == Point{2.0f, 5.0f, 2.0f});
  // Equal distance: the first marker (the table's order, the same in every game).
  const std::vector<CoopDifficulty::Marker> twins{{0.0f, 5.0f, 4.0f}, {4.0f, 5.0f, 0.0f}};
  CHECK(FindSpot(from, "Enemy_Stalfos", twins, {}) == twins[0].at);
}

TEST_CASE("difficulty: a door's landing is a spot only for an enemy on its side of the door") {
  using CoopDifficulty::FindSpot;
  using CoopDifficulty::Marker;
  // A door at x = 0: its landing in the room at x < 0 faces -x, the one in the room at x > 0 faces +x.
  const std::vector<Marker> door{{-1.0f, 0.0f, 0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f, 0.0f}};
  const Point west{-5.0f, 0.0f, 0.0f}, east{5.0f, 0.0f, 0.0f};
  CHECK(FindSpot(west, "Enemy_Keese", door, {}) == Point{-1.0f, 0.0f, 0.0f});  // never the east one, though in reach
  CHECK(FindSpot(east, "Enemy_Keese", door, {}) == Point{1.0f, 0.0f, 0.0f});
  CHECK_FALSE(FindSpot(west, "Enemy_Keese", {&door[1], 1}, {}).has_value());  // only the far side's: none
  // Beside the landing, not in front: not taken either (it may be the other room's wall).
  CHECK_FALSE(FindSpot({-1.0f, 0.0f, 4.0f}, "Enemy_Keese", {&door[1], 1}, {}).has_value());
  // A marker with no facing (grass, a start) serves either side.
  const std::vector<Marker> grass{{-2.0f, 0.0f, 3.0f}};
  CHECK(FindSpot(east, "Enemy_Keese", grass, {}).has_value());
}

TEST_CASE("difficulty: an area's extras come from its placement data, all of an enemy's or none") {
  World w;
  World::Data& d = w.Add("Room");
  constexpr std::uint64_t kLone = 0x10e0'0000'0001ULL, kPair = 0x10e0'0000'0002ULL, kOther = 0x10e0'0000'0003ULL;
  constexpr std::uint64_t kPatrol = 0x1671480c27778737ULL;  // the Sacred Forest Meadow Moblin: on a rail
  d.enemies = {{kLone, "Enemy_Stalfos", {100.0f, 0.0f, 100.0f}},
               {kPair, "Enemy_Stalfos", {0.0f, 0.0f, 0.0f}},
               {kOther, "Enemy_Stalfos", {0.0f, 0.0f, -6.0f}},  // placed, maybe not loaded: still kept apart from
               {kPatrol, "Enemy_Moblin", {50.0f, 0.0f, 50.0f}},
               {0x10e0'0000'0005ULL, "Enemy_Stalchild", {60.0f, 0.0f, 60.0f}}};  // rolled: the sync's own
  d.ground = {{4.0f, 0.0f, 0.0f}, {-4.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -2.0f},  // the last too near kOther
              {54.0f, 0.0f, 50.0f}, {64.0f, 0.0f, 60.0f}};
  const auto area = w.Lookup()(kPair);
  REQUIRE(area.has_value());
  const auto special = [](std::string_view n) { return n == "Enemy_Stalchild"; };
  // 200%: one each where there is ground; the lone one has none: its weight instead.
  auto plan = CoopDifficulty::PlanArea(*area, 200, special, 32);
  CHECK(plan.no_spot == std::set<std::uint64_t>{kLone});
  REQUIRE(plan.spots.contains(kPair));
  CHECK(plan.spots[kPair] == std::vector<Point>{{4.0f, 0.0f, 0.0f}});
  CHECK(plan.spots[kOther] == std::vector<Point>{{-4.0f, 0.0f, 0.0f}});  // the nearest one left, apart from kPair
  // A patrol and a rolled kind get no copies and are not folded here either (they have their own rules).
  CHECK_FALSE(plan.spots.contains(kPatrol));
  CHECK_FALSE(plan.no_spot.contains(kPatrol));
  CHECK_FALSE(plan.spots.contains(0x10e0'0000'0005ULL));
  // 300%: two each: kPair takes both its markers; never one of two (all or nothing).
  plan = CoopDifficulty::PlanArea(*area, 300, special, 32);
  CHECK(plan.spots[kPair] == std::vector<Point>{{4.0f, 0.0f, 0.0f}, {-4.0f, 0.0f, 0.0f}});
  CHECK(plan.no_spot.contains(kOther));
  // The same data, the same plan, every time.
  CHECK(CoopDifficulty::PlanArea(*area, 300, special, 32).spots == plan.spots);
}

TEST_CASE("difficulty: an area's cap takes the same enemies in every game, the rest their weight") {
  World w;
  const World::Data& d = w.Grid("Field", "Enemy_Keese", 0x4ee5'0000'0000ULL, 40);
  const auto area = w.Lookup()(d.enemies[0].hash);
  REQUIRE(area.has_value());
  const auto plan = CoopDifficulty::PlanArea(*area, 200, nullptr, 10);
  CHECK(plan.spots.size() == 10);
  for (std::size_t i = 0; i < 40; ++i) {
    CHECK(plan.spots.contains(d.enemies[i].hash) == (i < 10));  // placement id order, never sight order
    CHECK(plan.no_spot.contains(d.enemies[i].hash) == (i >= 10));
  }
}

namespace {
// The joints of an area's placed enemies and of its plan's copies.
std::pair<unsigned, unsigned> JointsOf(const CoopDifficulty::Area& area, const CoopDifficulty::AreaPlan& plan) {
  unsigned copies = 0;
  for (const auto& e : area.enemies) {
    const auto it = plan.spots.find(e.hash);
    copies += it == plan.spots.end() ? 0 : static_cast<unsigned>(it->second.size()) * CoopJoints::JointCost(e.name);
  }
  return {CoopDifficulty::PlacedJoints(area), copies};
}
}  // namespace

TEST_CASE("difficulty: no area's extras pass the physics joint budget, at any count") {
  const auto areas = CoopDifficulty::Areas();
  REQUIRE(areas.size() > 50);
  unsigned most = 0;
  for (const auto& area : areas) {
    for (const std::uint16_t count : {101, 150, 200, 250, 300}) {
      const auto plan = CoopDifficulty::PlanArea(area, count, nullptr, CoopDifficulty::Extras::kMost);
      const auto [placed, copies] = JointsOf(area, plan);
      CAPTURE(std::string(area.name));
      CAPTURE(count);
      CHECK(placed <= CoopJoints::kJointBudget);  // the game's own are inside it everywhere
      CHECK(placed + copies <= CoopJoints::kJointBudget);
      most = std::max(most, placed + copies);
    }
  }
  // The floor markers of today's table keep every plan far under it (the most: adult Hyrule Field's own 1445), so the
  // budget takes no copy away anywhere; more markers one day would meet it here, not in the game.
  CHECK(most < CoopJoints::kJointBudget - 2 * 117);
  CHECK_FALSE(CoopDifficulty::AreaNamed("NoSuchScene").has_value());
}

TEST_CASE("difficulty: an enemy past the joint budget gets its weight, a lighter one after it its copies") {
  World w;
  World::Data& d = w.Add("Heavy");
  for (std::uint64_t i = 0; i < 31; ++i) {  // 31 x 78 = 2418 placed: room for 82
    d.enemies.push_back({0x10e0'0000'1000ULL + i, "Enemy_Dekubaba", {20.0f * static_cast<float>(i), 0.0f, 0.0f}});
    d.ground.push_back({20.0f * static_cast<float>(i) + 4.0f, 0.0f, 0.0f});
  }
  d.enemies.push_back({0x10e0'0000'2000ULL, "Enemy_Keese", {0.0f, 0.0f, 100.0f}});  // 19: 2437 placed
  d.ground.push_back({4.0f, 0.0f, 100.0f});
  const auto area = w.Lookup()(0x10e0'0000'2000ULL);
  REQUIRE(area.has_value());
  const auto plan = CoopDifficulty::PlanArea(*area, 200, nullptr, 64);
  CHECK(plan.no_spot.size() == 31);
  CHECK(plan.spots.size() == 1);
  CHECK(plan.spots.contains(0x10e0'0000'2000ULL));
}

TEST_CASE("difficulty: with a randomizer seed an area gets at most 4 extras, the rest their weight") {
  for (const auto& area : CoopDifficulty::Areas()) {
    for (const std::uint16_t count : {150, 200, 300}) {
      CAPTURE(std::string(area.name));
      CAPTURE(count);
      const auto plain = CoopDifficulty::PlanArea(area, count, nullptr, 1000);
      const auto plan = CoopDifficulty::PlanArea(area, count, nullptr, CoopDifficulty::Extras::kMost, true);
      std::size_t copies = 0;
      for (const auto& [hash, spots] : plan.spots) copies += spots.size();
      CHECK(copies <= 4);
      for (const auto& [hash, spots] : plain.spots) {  // none forgotten: its copies or its weight
        CHECK(plan.spots.contains(hash) != plan.no_spot.contains(hash));
      }
    }
  }
  // Through a visit's plan: the same field, with and without a seed.
  World w;
  const World::Data& d = w.Grid("Field", "Enemy_Keese", 0x4ee5'0000'0000ULL, 10);
  CoopDifficulty::Extras seeded(w.Lookup()), base(w.Lookup());
  CHECK(seeded.Plan("Field", Walk(d), 200, false, 1000, true) == 4);
  CHECK(seeded.NoSpots() == 6);
  CHECK(base.Plan("Field", Walk(d), 200, false, 1000) == 10);
}

TEST_CASE("difficulty: every enemy kind co-op can add has its physics joints in the table") {
  CHECK(CoopJoints::JointCost("Enemy_DeadHand") == 117);
  CHECK(CoopJoints::JointCost("Enemy_Dekubaba") == 78);
  CHECK(CoopJoints::JointCost("Obj_Pot") == 0);
  CHECK(std::is_sorted(std::begin(CoopJoints::kJointRows), std::end(CoopJoints::kJointRows),
                       [](const auto& a, const auto& b) { return a.actor < b.actor; }));
  std::set<std::string_view> names;
  for (const auto& area : CoopDifficulty::Areas()) {
    for (const auto& e : area.enemies) names.insert(e.name);
  }
  for (const auto& k : CoopRogueWaves::kKinds) names.insert(k.actor);
  for (const auto& b : CoopRogueWaves::kBossKinds) names.insert(b.kind.actor);
  for (const auto& f : CoopEnemyForms::kKinds) names.insert(f.enemy);
  for (const std::string_view n : names) {
    // Fails for a new kind: give it a row in tools/puppet_pack/joint_costs.tsv (0 for a body with no ragdoll).
    CHECK_MESSAGE(CoopJoints::FindJointCost(n).has_value(), std::string(n));
  }
}

TEST_CASE("difficulty: water enemies get their weight, never a land spot") {
  using CoopDifficulty::Treatment;
  for (const char* water : {"Enemy_Stinger", "Enemy_Stinger_UnderWater", "Enemy_ShellBlade", "Enemy_Octorok"}) {
    CHECK_MESSAGE(CoopDifficulty::TreatmentOf(water, 0x1234'5678'9abc'def0ULL) == Treatment::fold, std::string(water));
    CHECK(CoopDifficulty::TreatmentWhy(water, 0x1234'5678'9abc'def0ULL).starts_with("water"));
  }
}

TEST_CASE("difficulty: a dungeon's enemies get extras like the overworld's (player report 111)") {
  // Report 111's buried Deku Baba extra was the give-back ping-pong of report
  // 109 (a copy's own wake put back to the owner's rest), not the extra's
  // dungeon room: the same Babas plan the same extras in the Deku Tree as in
  // the same layout outside, and only an enemy with no spot gets its weight.
  World w;
  const World::Data& d = w.Grid("InsideTheDekuTree", "Enemy_Dekubaba", 0x0dec'0000'0000ULL, 12);
  World w2;
  const World::Data& d2 = w2.Grid("Lake", "Enemy_Dekubaba", 0x0dec'0000'0000ULL, 12);
  for (const std::uint16_t pct : {std::uint16_t{125}, std::uint16_t{200}}) {
    CoopDifficulty::Extras in(w.Lookup());
    CoopDifficulty::Extras out(w2.Lookup());
    const std::size_t made = in.Plan("InsideTheDekuTree", Walk(d), pct, false, 0);
    CHECK(made > 0);
    CHECK(made == out.Plan("Lake", Walk(d2), pct, false, 0));
    CHECK(in.NoSpots() == out.NoSpots());
    for (const auto& o : Walk(d)) {
      CHECK(in.NoSpot(o.hash) == out.NoSpot(o.hash));
    }
  }
}

TEST_CASE("difficulty: every game plans the same extras whatever it has loaded and wherever its enemies walked") {
  World w;
  const World::Data& d =
      w.Grid("Lake", "Enemy_Tektite_Red", 0x0c70'0000'0000ULL, 2 * int(CoopDifficulty::Extras::kMost));
  auto walk = Walk(d);
  std::vector<CoopDifficulty::Extras::Original> reversed(walk.rbegin(), walk.rend());
  std::vector<CoopDifficulty::Extras::Original> part(walk.begin(), walk.begin() + 10);  // the rest not loaded yet
  CoopDifficulty::Extras a(w.Lookup()), b(w.Lookup()), c(w.Lookup());
  a.Plan("Lake", walk, 200, false, 0);
  b.Plan("Lake", reversed, 200, false, 0);
  c.Plan("Lake", part, 200, false, 0);
  REQUIRE(a.All().size() == CoopDifficulty::Extras::kMost);
  REQUIRE(b.All().size() == a.All().size());
  for (std::size_t i = 0; i < a.All().size(); ++i) {
    CHECK(a.All()[i].hash == b.All()[i].hash);
    CHECK(a.All()[i].position == b.All()[i].position);
  }
  // The game that has loaded only some: the same spots for those, and later the same for the rest.
  for (const auto& e : c.All()) {
    const auto same = std::find_if(a.All().begin(), a.All().end(), [&](const auto& x) { return x.hash == e.hash; });
    REQUIRE(same != a.All().end());
    CHECK(same->position == e.position);
  }
}

TEST_CASE("difficulty: a scene's extras are planned with the server's count for it, an older server's session count") {
  CoopDifficulty::SceneEnemies s;
  // A server that never says a scene's count: the session's now, for any scene, as before SCENE_ENEMIES.
  CHECK(s.Count("Dungeon", 125) == 125);
  CHECK(s.Count("Lake", 150) == 150);
  s.Take("", 0);  // this server says them: nothing is planned before it does
  CHECK(s.Count("Dungeon", 125) == 0);
  s.Take("Dungeon", 125);
  CHECK(s.Count("Dungeon", 150) == 125);  // whatever the session's is since
  CHECK(s.Count("Lake", 150) == 0);       // another scene: not told yet
  s.Take("Lake", 0);
  CHECK(s.Count("Lake", 150) == 0);
  CHECK(s.Count("Dungeon", 150) == 0);
  s.Reset();  // connected again, to an older server
  CHECK(s.Count("Dungeon", 125) == 125);
  // Nothing told marks nothing: the number that comes later plans the visit.
  World w;
  const World::Data& keese = w.Grid("Dungeon", "Enemy_Keese", 0x5a17c0de00000001ULL, 4);
  CoopDifficulty::Extras x(w.Lookup());
  CHECK(x.Plan("Dungeon", Walk(keese), 0, false, 0) == 0);
  CHECK(x.NoSpots() == 0);
  CHECK(x.Plan("Dungeon", Walk(keese), 200, false, 100) == 4);
}

TEST_CASE("difficulty: a scene visit's extras are planned once, bound to their actors, and forgotten after it") {
  World w;
  const World::Data& keese = w.Grid("Dungeon", "Enemy_Keese", 0x5a17c0de00000001ULL, 4);
  const World::Data& octoroks = w.Grid("Dungeon2", "Enemy_Tektite_Red", 0x0c70'0000'0000ULL, 60);
  CoopDifficulty::Extras x(w.Lookup());
  const auto walk = Walk(keese);
  CHECK(x.Plan("Dungeon", walk, 100, false, 0) == 0);  // the game as it is
  CHECK(x.Plan("Dungeon", walk, 200, true, 0) == 0);   // a boss here: none
  CHECK(x.All().empty());
  CHECK(x.Plan("Dungeon", walk, 200, false, 1000) == 4);  // one each
  CHECK(x.Plan("Dungeon", walk, 200, false, 1100) == 0);  // once
  REQUIRE(x.All().size() == 4);
  for (std::size_t i = 0; i < 4; ++i) {
    CHECK(x.All()[i].name == "Enemy_Keese");
    CHECK(x.All()[i].hash == CoopDifficulty::ExtraHash(walk[i].hash, 0));
    CHECK(Flat(x.All()[i].position, keese.enemies[i].at) == doctest::Approx(3.0f));  // on its marker
  }
  // Raised to 300 in the same visit: none more (decided for the visit); lowered: none taken away.
  CHECK(x.Plan("Dungeon", walk, 300, false, 1200) == 0);
  CHECK(x.Plan("Dungeon", walk, 150, false, 1300) == 0);
  CHECK(x.All().size() == 4);
  // Until the director made it, a made Keese may be one of ours.
  CHECK(x.Holds("Enemy_Keese", 2000));
  CHECK_FALSE(x.Holds("Enemy_Octorok", 2000));
  CHECK_FALSE(x.Holds("Enemy_Keese", 1000 + CoopDifficulty::Extras::kBindWaitMs));  // waited long enough
  std::map<std::uint64_t, std::uint64_t> live;
  for (const auto& e : x.All()) {
    live[e.key] = 0x7000 + e.key * 0x10;
  }
  live[999] = 0x9999;  // another copy of the director's
  x.Bind(live);
  CHECK_FALSE(x.Holds("Enemy_Keese", 2000));
  CHECK(x.HashOf(0x7000 + x.All()[2].key * 0x10, "Enemy_Keese") == x.All()[2].hash);
  CHECK_FALSE(x.HashOf(0x9999, "Enemy_Keese").has_value());
  // At most kMost in an area (the first enemies by placement id), never part of one enemy's copies;
  // the ones past the cap get their weight.
  x.Plan("Dungeon", Walk(octoroks), 300, false, 3000);
  CHECK(x.All().size() == 4 + CoopDifficulty::Extras::kMost);
  CHECK_FALSE(x.NoSpot(octoroks.enemies[15].hash));
  CHECK(x.NoSpot(octoroks.enemies[16].hash));
  // Another scene: the old ones are forgotten (gone with their scene).
  CHECK(x.Plan("Field", {}, 300, false, 4000) == 0);
  CHECK(x.All().empty());
  CHECK_FALSE(x.HashOf(0x7000 + 1 * 0x10, "Enemy_Keese").has_value());
  // Back in the first scene: its enemies get their extras again, with the same ids, at the count now.
  CHECK(x.Plan("Dungeon", walk, 300, false, 5000) == 8);
  CHECK(x.All()[0].hash == CoopDifficulty::ExtraHash(walk[0].hash, 0));
}

namespace {
// A visit with one extra for each of four Keese, all bound to their actors (0x7000 on).
struct ReloadedVisit {
  World w;
  const World::Data& keese = w.Grid("Dungeon", "Enemy_Keese", 0x5a17c0de00000001ULL, 4);
  CoopDifficulty::Extras x{w.Lookup()};
  std::vector<CoopDifficulty::Extras::Original> walk = At(0x100);

  ReloadedVisit() {
    REQUIRE(x.Plan("Dungeon", walk, 200, false, 1000) == 4);
    Bind(0x7000);
    x.Plan("Dungeon", walk, 200, false, 1100);
  }
  // The four Keese as they stand on a walk, their actors from base on.
  std::vector<CoopDifficulty::Extras::Original> At(std::uint64_t base) const {
    auto out = Walk(keese);
    for (std::size_t i = 0; i < out.size(); ++i) out[i].address = base + i * 0x10;
    return out;
  }
  void Bind(std::uint64_t base) {
    std::map<std::uint64_t, std::uint64_t> live;
    for (const auto& e : x.All()) live[e.key] = base + e.key * 0x10;
    x.Bind(live);
  }
  void Load(bool still = false) {
    x.Loaded([still](const auto&) { return still; });
  }
};
}  // namespace

TEST_CASE("difficulty: the same scene loaded again makes its extras again, the same ones") {
  ReloadedVisit v;
  const auto before = v.x.All();
  SUBCASE("all gone with the load: each asked again once, same ids and spots, new keys") {
    v.x.Keep({});
    CHECK(v.x.Plan("Dungeon", v.At(0x900), 200, false, 1200) == 0);
    CHECK(v.x.Remade() == 0);  // (no load: one that died is not made again)
    v.Load();
    CHECK(v.x.Plan("Dungeon", v.At(0xa00), 200, false, 1300) == 0);  // none new: the visit's own
    CHECK(v.x.Remade() == 4);
    REQUIRE(v.x.All().size() == 4);
    for (std::size_t i = 0; i < 4; ++i) {
      const auto& e = v.x.All()[i];
      CHECK(e.hash == before[i].hash);
      CHECK(e.position == before[i].position);
      CHECK(e.key > before.back().key);
      CHECK(e.address == 0);
      CHECK_FALSE(e.gone);
    }
    CHECK(v.x.Holds("Enemy_Keese", 1400));
    v.Bind(0x8000);
    CHECK_FALSE(v.x.Holds("Enemy_Keese", 1400));  // all bound
    v.x.Plan("Dungeon", v.At(0xa00), 200, false, 1500);
    CHECK(v.x.Remade() == 0);  // once
  }
  SUBCASE("an address the heap gave to another actor is no extra's any more") {
    std::vector<std::uint64_t> actors;
    for (const auto& e : before) actors.push_back(e.address);
    v.Load(false);
    v.x.Keep(actors);
    CHECK_FALSE(v.x.HashOf(actors[0], "Enemy_Keese").has_value());
    v.x.Plan("Dungeon", v.At(0x900), 200, false, 1200);
    CHECK(v.x.Remade() == 4);
  }
  SUBCASE("one still there is never made twice") {
    v.Load(true);
    v.x.Keep({before[1].address});
    v.x.Plan("Dungeon", v.At(0x900), 200, false, 1200);
    CHECK(v.x.Remade() == 3);
    CHECK(v.x.All()[1].key == before[1].key);
    CHECK(v.x.HashOf(before[1].address, "Enemy_Keese") == before[1].hash);
  }
  SUBCASE("an original not on the walk yet: its extra waits for it, also past a moment without our Link") {
    v.Load();
    v.x.Keep({});
    auto later = v.At(0x900);
    const auto last = later.back();
    later.pop_back();
    v.x.Plan("Dungeon", later, 200, false, 1200);
    CHECK(v.x.Remade() == 3);
    v.Bind(0x8000);
    v.Load(true);  // no load: the same actors after it
    v.x.Plan("Dungeon", later, 200, false, 1300);
    CHECK(v.x.Remade() == 0);
    later.push_back(last);
    v.x.Plan("Dungeon", later, 200, false, 1400);
    CHECK(v.x.Remade() == 1);
  }
  SUBCASE("only our Link was away: an extra killed before stays dead") {
    v.x.Keep({before[0].address, before[1].address, before[2].address});  // the fourth killed
    v.Load(true);
    v.x.Plan("Dungeon", v.walk, 200, false, 1200);
    CHECK(v.x.Remade() == 0);
    v.x.Plan("Dungeon", v.At(0x900), 200, false, 1300);  // (a room later: no load of ours)
    CHECK(v.x.Remade() == 0);
  }
  SUBCASE("the scene has another number since (everyone had left it): the visit is planned anew") {
    v.Load();
    v.x.Keep({});
    CHECK(v.x.Plan("Dungeon", v.At(0x900), 300, false, 1200) == 8);
    CHECK(v.x.All().size() == 8);
    CHECK(v.x.Remade() == 0);
    CHECK(v.x.All()[0].key > before.back().key);
  }
}

TEST_CASE("difficulty: the originals with no ground for copies stay the same over a load of the scene") {
  World w;
  const World::Data& many = w.Grid("Lake", "Enemy_Tektite_Red", 0x0c70'0000'0000ULL, 100);
  CoopDifficulty::Extras x(w.Lookup());
  auto walk = Walk(many);
  for (std::size_t i = 0; i < walk.size(); ++i) walk[i].address = 0x100 + i * 0x10;
  x.Plan("Lake", walk, 200, false, 0);
  const std::size_t folded = x.NoSpots();
  REQUIRE(folded > 0);
  const std::size_t extras = x.All().size();
  x.Loaded([](const auto&) { return false; });
  for (auto& o : walk) o.address += 0x10000;
  CHECK(x.Plan("Lake", walk, 200, false, 100) == 0);
  CHECK(x.NoSpots() == folded);
  CHECK(x.All().size() == extras);
}

TEST_CASE("difficulty: a placed enemy with no ground for its copies gets their weight, and keeps it in the visit") {
  World w;
  World::Data& d = w.Add("Room");
  constexpr std::uint64_t kLone = 0x10e0'0000'0001ULL;
  d.enemies = {{kLone, "Enemy_Stalfos", {0.0f, 0.0f, 0.0f}}};
  CoopDifficulty::Extras x(w.Lookup());
  using CoopDifficulty::Kind;
  const std::vector<CoopDifficulty::Extras::Original> walk{{"Enemy_Stalfos", kLone}};
  CHECK(x.Plan("Room", walk, 200, false, 0) == 0);
  CHECK(x.NoSpot(kLone));
  CHECK(x.NoSpots() == 1);
  // (kLone is a test hash; the kinds see a placement of the baked table, which a no-spot enemy always is.)
  constexpr std::uint64_t kBaked = 0xadd2ec76107dc677ULL;
  CHECK(CoopDifficulty::LifeKind("Enemy_Stalfos", kBaked, true) == Kind::folded_enemy_life);
  CHECK(CoopDifficulty::AttackerKind("Enemy_Stalfos", kBaked, true) == Kind::folded_enemy);
  CHECK(CoopDifficulty::LifeKind("Enemy_Stalfos", kBaked, false) == Kind::enemy_life);
  // A marker appears (another age's data, a test) and the count rises: still no copy on top of the weight.
  d.ground = {{4.0f, 0.0f, 0.0f}, {-4.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 4.0f}};
  CHECK(x.Plan("Room", walk, 400, false, 100) == 0);
  CHECK(x.All().empty());
  CHECK(x.NoSpot(kLone));
  // A new visit decides again.
  CHECK(x.Plan("Field", {}, 200, false, 200) == 0);
  CHECK_FALSE(x.NoSpot(kLone));
  CHECK(x.Plan("Room", walk, 200, false, 300) == 1);
  // A placement the data does not have (a mod's added enemy): no copies and no fold, its own weight.
  constexpr std::uint64_t kUnknown = 0x7777'0000'0001ULL;
  CHECK(x.Plan("Room", {{"Enemy_Stalfos", kUnknown}}, 200, false, 400) == 0);
  CHECK_FALSE(x.NoSpot(kUnknown));
}

TEST_CASE("difficulty: an extra's address is its own only while its actor is there") {
  World w;
  const World::Data& d = w.Grid("Dungeon", "Enemy_Keese", 0x5a17'0000'0001ULL, 2);
  CoopDifficulty::Extras x(w.Lookup());
  const auto walk = Walk(d);
  REQUIRE(x.Plan("Dungeon", walk, 200, false, 0) == 2);
  const auto first = x.All()[0];
  const auto second = x.All()[1];
  constexpr std::uint64_t kFirst = 0x8000, kSecond = 0x8100;
  x.Bind({{first.key, kFirst}, {second.key, kSecond}});
  x.Keep({kFirst, kSecond, 0x1234});
  CHECK(x.HashOf(kFirst, "Enemy_Keese") == first.hash);
  // Another actor at that address now (a drop, a shot): not the extra.
  CHECK_FALSE(x.HashOf(kFirst, "Item_Heart").has_value());
  // The first one died: a whole walk no longer has it. Its address is no extra's,
  // even when the heap gives it to another Keese, and it is not bound again.
  x.Keep({kSecond, 0x1234});
  CHECK_FALSE(x.HashOf(kFirst, "Enemy_Keese").has_value());
  CHECK(x.HashOf(kSecond, "Enemy_Keese") == second.hash);
  x.Bind({{first.key, kFirst}, {second.key, kSecond}});
  x.Keep({kFirst, kSecond});
  CHECK_FALSE(x.HashOf(kFirst, "Enemy_Keese").has_value());
  CHECK(x.All()[0].gone);
  CHECK_FALSE(x.All()[1].gone);
  CHECK_FALSE(x.Holds("Enemy_Keese", 10));  // a gone one is not waited for
  // Not made yet: nothing to keep or forget.
  CoopDifficulty::Extras y(w.Lookup());
  REQUIRE(y.Plan("Dungeon", walk, 200, false, 0) == 2);
  y.Keep({});
  CHECK_FALSE(y.All()[0].gone);
}

TEST_CASE("difficulty: an extra our game only put to sleep is the same extra when it is back on the walk") {
  // fix-enemy-double-on-return-0152: forgotten, it was shared as a new enemy and stood double for a player who stayed.
  World w;
  const World::Data& d = w.Grid("Dungeon", "Enemy_Dekubaba", 0x5a17'0000'0001ULL, 2);
  CoopDifficulty::Extras x(w.Lookup());
  auto walk = Walk(d);
  for (std::size_t i = 0; i < walk.size(); ++i) walk[i].address = 0x100 + i * 0x10;
  REQUIRE(x.Plan("Dungeon", walk, 200, false, 0) == 2);
  const auto first = x.All()[0];
  const auto second = x.All()[1];
  constexpr std::uint64_t kFirst = 0x8000, kSecond = 0x8100;
  std::map<std::uint64_t, CoopActorLive::Body> bodies{{kFirst, {0x9000, 7}}, {kSecond, {0x9100, 8}}};
  const auto body_at = [&](std::uint64_t a) -> std::optional<CoopActorLive::Body> {
    const auto it = bodies.find(a);
    return it != bodies.end() ? std::optional(it->second) : std::nullopt;
  };
  x.Bind({{first.key, kFirst}, {second.key, kSecond}});
  x.Keep({kFirst, kSecond}, body_at);
  x.Keep({}, body_at);  // our Link went far: both off the list, still live
  x.Keep({}, body_at);
  CHECK_FALSE(x.HashOf(kFirst, "Enemy_Dekubaba").has_value());
  SUBCASE("awake again: the same ids, each its own, as often as it happens") {
    for (int i = 0; i < 3; ++i) {
      x.Keep({kFirst, kSecond}, body_at);
      CHECK(x.HashOf(kFirst, "Enemy_Dekubaba") == first.hash);
      CHECK(x.HashOf(kSecond, "Enemy_Dekubaba") == second.hash);
      CHECK_FALSE(x.All()[0].gone);
      x.Keep({}, body_at);
    }
  }
  SUBCASE("deleted while away: the address is no extra's, whoever gets it") {
    bodies.erase(kFirst);
    x.Keep({}, body_at);
    bodies[kFirst] = {0x9000, 7};
    x.Keep({kFirst, kSecond}, body_at);
    CHECK_FALSE(x.HashOf(kFirst, "Enemy_Dekubaba").has_value());
    CHECK(x.HashOf(kSecond, "Enemy_Dekubaba") == second.hash);
  }
  SUBCASE("another actor there when we are back: not the extra") {
    bodies[kFirst].generation = 9;
    x.Keep({kFirst, kSecond}, body_at);
    CHECK_FALSE(x.HashOf(kFirst, "Enemy_Dekubaba").has_value());
  }
  SUBCASE("a load at another number with one still asleep: not forgotten") {
    x.Loaded([](const auto&) { return false; });
    for (auto& o : walk) o.address += 0x1000;
    x.Keep({}, body_at);
    x.Plan("Dungeon", walk, 300, false, 1100);
    x.Keep({kFirst, kSecond}, body_at);
    CHECK(x.HashOf(kFirst, "Enemy_Dekubaba") == first.hash);
    CHECK(x.HashOf(kSecond, "Enemy_Dekubaba") == second.hash);
  }
  SUBCASE("a load: one still asleep is not made a second time, one that went with it is") {
    x.Plan("Dungeon", walk, 200, false, 1000);
    x.Loaded([](const auto&) { return false; });
    bodies.erase(kSecond);
    x.Keep({}, body_at);
    for (auto& o : walk) o.address += 0x1000;
    x.Plan("Dungeon", walk, 200, false, 1100);
    CHECK(x.Remade() == 1);
    CHECK(x.All()[0].key == first.key);
    CHECK(x.All()[1].key != second.key);
    x.Keep({kFirst}, body_at);
    CHECK(x.HashOf(kFirst, "Enemy_Dekubaba") == first.hash);
  }
}

TEST_CASE("difficulty: the game's own spots table is well formed") {
  // A placement it has: its area holds it, every marker is near one of its enemies.
  constexpr std::uint64_t kMeadowMoblin = 0x1671480c27778737ULL;
  const auto area = CoopDifficulty::AreaOf(kMeadowMoblin);
  REQUIRE(area.has_value());
  CHECK(area->name == "SacredForestMeadow_Adult");
  CHECK(std::any_of(area->enemies.begin(), area->enemies.end(), [](const auto& e) { return e.hash == kMeadowMoblin; }));
  CHECK(std::is_sorted(area->enemies.begin(), area->enemies.end(),
                       [](const auto& a, const auto& b) { return a.hash < b.hash; }));
  for (const auto& g : area->ground) {
    CHECK(std::any_of(area->enemies.begin(), area->enemies.end(), [&](const auto& e) {
      return Flat(g.at, e.at) <= CoopDifficulty::kSpotReachM + 1e-3f && std::fabs(g.at[1] - e.at[1]) <= 1.0f + 1e-3f;
    }));
    const float facing = std::hypot(g.fx, g.fz);  // a door's landing faces one way (unit, to 3 places), the rest none
    CHECK((facing == 0.0f || facing == doctest::Approx(1.0f).epsilon(0.01)));
  }
  CHECK_FALSE(CoopDifficulty::AreaOf(0x1234'5678'9abc'def0ULL).has_value());
}

TEST_CASE("difficulty: the game's placement data keeps copies off designed encounters") {
  using CoopDifficulty::Treatment;
  using CoopDifficulty::TreatmentOf;
  using CoopDifficulty::TreatmentWhy;
  // From coop_difficulty_placements.inc (the game's Banc placements).
  constexpr std::uint64_t kMeadowMoblin = 0x1671480c27778737ULL;    // on a rail: a patrol
  constexpr std::uint64_t kCastleStalfos = 0x42e984907f639cadULL;   // a shutter waits for it
  constexpr std::uint64_t kSpiritDinolfos = 0x0df91796e703e5bbULL;  // linked with another Dinolfos
  constexpr std::uint64_t kStageWolfos = 0x173a1753b8898689ULL;     // drops a key
  constexpr std::uint64_t kBongoHand = 0x032aee3737186d25ULL;       // listed, but a boss's part
  constexpr std::uint64_t kPlain = 0x1234'5678'9abc'def0ULL;
  CHECK(TreatmentOf("Enemy_Moblin", kMeadowMoblin) == Treatment::fold);
  CHECK(TreatmentWhy("Enemy_Moblin", kMeadowMoblin).starts_with("rail"));
  CHECK(TreatmentOf("Enemy_Stalfos", kCastleStalfos) == Treatment::fold);
  CHECK(TreatmentWhy("Enemy_Stalfos", kCastleStalfos).starts_with("shutter"));
  CHECK(TreatmentOf("Enemy_Dinolfos", kSpiritDinolfos) == Treatment::fold);
  CHECK(TreatmentWhy("Enemy_Dinolfos", kSpiritDinolfos).starts_with("group"));
  CHECK(TreatmentOf("Enemy_Wolfos", kStageWolfos) == Treatment::fold);
  CHECK(TreatmentWhy("Enemy_Wolfos", kStageWolfos).starts_with("drop"));
  // A boss or a part stays as placed whatever its links say.
  CHECK(TreatmentOf("Enemy_DungeonBoss_BongoBongo_RightHand", kBongoHand) == Treatment::as_placed);
  CHECK(TreatmentWhy("Enemy_DungeonBoss_BongoBongo_RightHand", kBongoHand) == "boss");
  // The same kinds elsewhere, with no such links, get copies (a beat-them-all room's
  // Obj_EnemyCounter counts only its own linked placements, never a copy).
  CHECK(TreatmentOf("Enemy_Moblin", kPlain) == Treatment::copies);
  CHECK(TreatmentOf("Enemy_Stalfos", kPlain) == Treatment::copies);
  CHECK(TreatmentWhy("Enemy_Stalfos", kPlain).empty());
  CHECK_FALSE(CoopDifficulty::GetsExtras("Enemy_Moblin", kMeadowMoblin, true, false));
  CHECK(CoopDifficulty::GetsExtras("Enemy_Moblin", kPlain, true, false));
}

TEST_CASE("difficulty: puzzle and set-piece kinds get their weight, never copies") {
  using CoopDifficulty::Treatment;
  using CoopDifficulty::TreatmentOf;
  constexpr std::uint64_t kPlain = 0x1234'5678'9abc'def0ULL;
  for (const char* fold :
       {"Enemy_Amos", "Enemy_Amos_AlwaysRespawn", "Enemy_Beamos", "Enemy_Beamos_For_High_Place", "Enemy_LikeLike",
        "Enemy_Wallmaster", "Enemy_Floormaster", "Enemy_Floormaster_Little", "Enemy_Floormaster_Truth",
        "Enemy_DeadHand", "Enemy_Poe_Big", "Enemy_Poe_Amy", "Enemy_Poe_Beth", "Enemy_Poe_Joelle", "Enemy_Poe_Meg",
        "Enemy_Poe_Sharp", "Enemy_Poe_Flat", "Enemy_Shabom", "Enemy_Shabom_AlwaysRespawn", "Enemy_ReDead",
        "Enemy_ReDead_ClimaxOnly", "Enemy_TorchSlug", "Enemy_Anubis", "Enemy_IronKnuckle_Black", "Enemy_Keese_Truth",
        "Enemy_Skulltula_Truth", "Enemy_Stalfos_AlwaysRespawn", "Enemy_Guay_Boss", "Enemy_Moblin_Club",
        "Enemy_FlyingPot_ShadowTemple"}) {
    CHECK_MESSAGE(TreatmentOf(fold, kPlain) == Treatment::fold, std::string(fold));
    CHECK_MESSAGE(!CoopDifficulty::TreatmentWhy(fold, kPlain).empty(), std::string(fold));
  }
  for (const char* placed :
       {"Enemy_DungeonBoss_Gohma", "Enemy_MiddleBoss_DarkLink", "Enemy_KotakeKoumeBattleManager",
        "Enemy_DeadHand_Hand", "Enemy_Anubis_MagicField", "Enemy_Shabom_BigOctoChild", "Enemy_Skullwalltula",
        "Enemy_Skulltula_Gold", "Enemy_Scrub_Business", "Enemy_Stalfos_Haribote", "Enemy_Amos_Dictionary",
        "Enemy_GhostPicturePerformer_Poe_Meg", "Enemy_CrazyFloorTile", "Enemy_TrickyDoor", "Enemy_SkullKid",
        "Enemy_Peahat_Larva_Independent", "Npc_Gerudo_FortressGuard", "Animal_Cucco"}) {
    CHECK_MESSAGE(TreatmentOf(placed, kPlain) == Treatment::as_placed, std::string(placed));
  }
  for (const char* copies : {"Enemy_Keese", "Enemy_Keese_Fire", "Enemy_Biri", "Enemy_Stalfos", "Enemy_Wolfos",
                             "Enemy_Tektite_Red", "Enemy_Lizalfos", "Enemy_Dekubaba", "Enemy_Gibdo", "Enemy_Leever"}) {
    CHECK_MESSAGE(TreatmentOf(copies, kPlain) == Treatment::copies, std::string(copies));
  }
}

TEST_CASE("difficulty: an enemy that gets no copies has the enemy count folded into its life and damage") {
  using CoopDifficulty::Folded;
  using CoopDifficulty::Kind;
  CHECK(Folded(100, 100) == 100);
  CHECK(Folded(150, 80) == 150);  // a count at or below 100% leaves it as it is
  CHECK(Folded(100, 200) == 200);
  CHECK(Folded(200, 150) == 300);
  CHECK(Folded(500, 300) == 1500);
  CHECK(Folded(60000, 300) == 0xffff);

  constexpr std::uint64_t kNow = 1000;
  auto kinds = std::make_unique<CoopDifficulty::Kinds>();
  constexpr std::uint64_t kPoeLife = 0x20'0000'1000, kPoe = 0x20'0000'2000;
  constexpr std::uint64_t kKeese = 0x20'0000'3000, kLinkLife = 0x20'0000'4000;
  CHECK(kinds->Mark(kPoeLife, Kind::folded_enemy_life));
  CHECK(kinds->Mark(kPoe, Kind::folded_enemy));
  CHECK(kinds->Mark(kKeese, Kind::enemy));
  CHECK(kinds->Mark(kLinkLife, Kind::our_link_life));
  std::uint64_t attacker = kPoe;
  auto attacker_of = [&] { return attacker; };
  // Enemies at 200%, life and damage as the game has them: the folded one takes half and hits twice as hard.
  const Values count_only{100, 100, 200};
  CHECK(kinds->Step(kPoeLife, 4, count_only, kNow, attacker_of) == 2);
  CHECK(kinds->Step(kLinkLife, 4, count_only, kNow, attacker_of) == 8);
  attacker = kKeese;  // an enemy with copies keeps the plain damage
  CHECK(kinds->Step(kLinkLife, 4, count_only, kNow, attacker_of) == 4);
  // On top of life and damage: life 200% and enemies 200% make 400% for it.
  const Values hard{200, 150, 200};
  CHECK(kinds->Step(kPoeLife, 4, hard, kNow, attacker_of) == 1);
  attacker = kPoe;
  CHECK(kinds->Step(kLinkLife, 2, hard, kNow, attacker_of) == 6);  // 150% * 2
  // A reused address is forgotten as for any enemy.
  kinds->Forget(kPoe);
  CHECK(kinds->Of(kPoe) == Kind::none);
}

TEST_CASE("difficulty: an enemy with no ground for its copies folds by the extras it would have had") {
  using CoopDifficulty::ExtraCount;
  using CoopDifficulty::FoldCount;
  using CoopDifficulty::Kind;
  CHECK(FoldCount(0, 150) == 150);  // a patrol (Treatment::fold): the whole count
  CHECK(FoldCount(0x1234, 100) == 100);
  CHECK(FoldCount(0x1234, 80) == 80);
  // Placement keys with 0 and with 1 extra at 150% and at 125%.
  for (const std::uint16_t pct : {std::uint16_t(125), std::uint16_t(150), std::uint16_t(200), std::uint16_t(300)}) {
    std::uint64_t none = 0, one = 0;
    unsigned total = 0, extras = 0;
    for (std::uint64_t k = 1; k <= 400; ++k) {
      const unsigned e = ExtraCount(k, pct);
      CHECK(FoldCount(k, pct) == 100 * (1 + e));
      total += FoldCount(k, pct);
      extras += 100 * (1 + e);
      if (e == pct / 100u - 1u && none == 0 && pct % 100 != 0) none = k;
      if (e == pct / 100u && one == 0) one = k;
    }
    CHECK(total == extras);  // the folded strength is exactly what the extras would add
    if (pct % 100 == 0) {
      continue;
    }
    REQUIRE(none != 0);
    REQUIRE(one != 0);
    // Life and damage of each, as the Life step scales them.
    auto kinds = std::make_unique<CoopDifficulty::Kinds>();
    constexpr std::uint64_t kLifeNone = 0x30'0000'1000, kLifeOne = 0x30'0000'2000;
    constexpr std::uint64_t kNone = 0x30'0000'3000, kOne = 0x30'0000'4000, kLinkLife = 0x30'0000'5000;
    CHECK(kinds->Mark(kLifeNone, Kind::folded_enemy_life, none));
    CHECK(kinds->Mark(kLifeOne, Kind::folded_enemy_life, one));
    CHECK(kinds->Mark(kNone, Kind::folded_enemy, none));
    CHECK(kinds->Mark(kOne, Kind::folded_enemy, one));
    CHECK(kinds->Mark(kLinkLife, Kind::our_link_life));
    std::uint64_t attacker = kNone;
    auto attacker_of = [&] { return attacker; };
    const Values count_only{100, 100, pct};
    CHECK(kinds->Step(kLifeNone, 4, count_only, 1000, attacker_of) == 4);  // x1: it would have had none
    CHECK(kinds->Step(kLifeOne, 4, count_only, 1000, attacker_of) == 2);   // x2: itself and its one extra
    CHECK(kinds->Step(kLinkLife, 4, count_only, 1000, attacker_of) == 4);
    attacker = kOne;
    CHECK(kinds->Step(kLinkLife, 4, count_only, 1000, attacker_of) == 8);
  }
}

namespace {
// The game's own rolls seen earlier in this visit, risen on a ring 4 m around `at`
// (at 100% enemies: no horde of theirs): where the horde may rise.
void Rises(CoopDifficulty::Horde& h, const std::string& scene, const CoopDifficulty::Point& at,
           std::uint64_t first = 0xf000, std::uint64_t now_ms = 0) {
  std::vector<CoopDifficulty::Horde::Roll> ring;
  for (int i = 0; i < 8; ++i) {
    const float a = 0.785398f * float(i);
    ring.push_back({first + std::uint64_t(i), "Enemy_Stalchild",
                    {at[0] + 4.0f * std::cos(a), at[1], at[2] + 4.0f * std::sin(a)}, 1});
  }
  h.Plan(scene, ring, 0, {}, 100, now_ms);
}
}  // namespace

TEST_CASE("difficulty: the night horde grows with the players near a roll") {
  using CoopDifficulty::Horde;
  CHECK(Horde::PerRoll(4, 100) == 0);  // the game as it is
  CHECK(Horde::PerRoll(1, 300) == 0);  // alone at the roll: the game's own
  CHECK(Horde::PerRoll(2, 125) == 1);
  CHECK(Horde::PerRoll(3, 150) == 2);
  CHECK(Horde::PerRoll(8, 200) == Horde::kPerRollMost);

  Horde h;
  using Roll = Horde::Roll;
  std::vector<Roll> rolls{{0xa000, "Enemy_Stalchild", {10.0f, 0.0f, 10.0f}, 2}};
  Rises(h, "HyruleField_Child", {10.0f, 0.0f, 10.0f});
  // A roll is ours to grow only once it has settled (never one the director is still making).
  CHECK(h.Plan("HyruleField_Child", rolls, 1, {}, 150, 0) == 0);
  CHECK(h.Plan("HyruleField_Child", rolls, 1, {}, 150, Horde::kSettleMs - 1) == 0);
  CHECK(h.Plan("HyruleField_Child", rolls, 1, {}, 150, Horde::kSettleMs) == 1);
  CHECK(h.Plan("HyruleField_Child", rolls, 1, {}, 150, Horde::kSettleMs + 100) == 0);  // once
  REQUIRE(h.All().size() == 1);
  CHECK(h.All()[0].name == "Enemy_Stalchild");
  const auto& at = h.All()[0].position;
  CHECK(std::hypot(at[0] - 10.0f, at[2] - 10.0f) == doctest::Approx(4.0f));  // where an earlier roll rose
  // With no rise but its own (a new visit), none: never a point worked out beside it.
  {
    Horde fresh;
    std::vector<Roll> one{{0xa000, "Enemy_Stalchild", {10.0f, 0.0f, 10.0f}, 2}};
    fresh.Plan("HyruleField_Child", one, 1, {}, 150, 0);
    CHECK(fresh.Plan("HyruleField_Child", one, 1, {}, 150, Horde::kSettleMs) == 0);
    CHECK(fresh.All().empty());
  }
  // A third player comes near: one more for the same roll.
  rolls[0].players_near = 3;
  CHECK(h.Plan("HyruleField_Child", rolls, 2, {}, 150, 2000) == 1);
  CHECK(h.All().size() == 2);
  // Made and bound: ours, never grown itself.
  h.Bind({{h.All()[0].key, 0xb000}, {h.All()[1].key, 0xb100}});
  CHECK(h.Ours(0xb000));
  rolls.push_back({0xb000, "Enemy_Stalchild", {}, 4});
  CHECK(h.Plan("HyruleField_Child", rolls, 3, {}, 150, 5000) == 0);
  // Gone from the walk: no longer ours, never made again.
  h.Keep({0xa000, 0xb100});
  CHECK_FALSE(h.Ours(0xb000));
  CHECK(h.All()[0].gone);
  // The cap: never more than kMostAlive rolled enemies in our walk at once.
  std::vector<Roll> many;
  for (std::uint64_t i = 0; i < 20; ++i) {
    many.push_back({0xc000 + i, "Enemy_Stalchild", {}, 8});
  }
  Rises(h, "HyruleField_Child", {}, 0xf100, 10000);
  CHECK(h.Plan("HyruleField_Child", many, 16, {}, 300, 10000) == 0);  // (settling)
  CHECK(h.Plan("HyruleField_Child", many, 16, {}, 300, 12000) == 2);  // 16 alive: two more fill it
  CHECK(h.Plan("HyruleField_Child", many, 16, {}, 300, 12100) == 0);  // those two still being made count
  CHECK(h.All().size() <= Horde::kMost);
  // Another scene forgets them.
  CHECK(h.Plan("Graveyard", {}, 0, {}, 300, 13000) == 0);
  CHECK(h.All().empty());
}

TEST_CASE("difficulty: the night horde goes when the spawner takes its roll away, and fights on when it was killed") {
  using CoopDifficulty::Horde;
  using Roll = Horde::Roll;
  const std::string field = "HyruleField_Adult";
  Horde h;
  std::vector<Roll> rolls{{0xa000, "Enemy_Stalchild", {}, 2}, {0xa100, "Enemy_Stalchild", {}, 2}};
  Rises(h, field, {});
  h.Plan(field, rolls, 2, {}, 200, 0);
  CHECK(h.Plan(field, rolls, 2, {}, 200, Horde::kSettleMs) == 2);  // one beside each
  REQUIRE(h.All().size() == 2);
  h.Bind({{h.All()[0].key, 0xb000}, {h.All()[1].key, 0xb100}});
  h.Keep({0xa000, 0xa100, 0xb000, 0xb100});
  CHECK(h.Removes().empty());

  // The first roll is killed (life 0) and leaves: ours beside it stays and joins the living one.
  rolls[0].dead = true;
  h.Plan(field, rolls, 4, {}, 200, 2000);
  h.Keep({0xa100, 0xb000, 0xb100});
  CHECK(h.Removes().empty());
  rolls.erase(rolls.begin());
  h.Plan(field, rolls, 3, {}, 200, 2100);
  CHECK(h.All()[0].roll == 0xa100);  // adopted

  // Dawn: the spawner takes the living roll away (it leaves alive): both of ours go with the game's delete.
  h.Keep({0xb000, 0xb100});
  auto removes = h.Removes();
  std::sort(removes.begin(), removes.end());
  CHECK(removes == std::vector<std::uint64_t>{0xb000, 0xb100});
  h.Plan(field, {}, 2, {}, 200, 3000);  // asked again while still there
  CHECK(h.Removes().size() == 2);
  h.Keep({});  // deleted
  CHECK(h.Removes().empty());
  CHECK(h.All()[0].gone);
  CHECK(h.All()[1].gone);
}

TEST_CASE("difficulty: the night horde's orphans go by day, and a refused one stops counting") {
  using CoopDifficulty::Horde;
  using Roll = Horde::Roll;
  const std::string field = "HyruleField_Adult";
  Horde h;
  std::vector<Roll> rolls{{0xa000, "Enemy_Stalchild", {}, 3}};
  Rises(h, field, {});
  h.Plan(field, rolls, 1, {}, 200, 0);
  CHECK(h.Plan(field, rolls, 1, {}, 200, Horde::kSettleMs) == 2);
  // The director makes only the first; the other is given up after kBindWaitMs and never made.
  h.Bind({{h.All()[0].key, 0xb000}});
  h.Keep({0xa000, 0xb000});
  h.Plan(field, rolls, 2, {}, 200, Horde::kSettleMs + Horde::kBindWaitMs);
  CHECK(h.All()[1].gone);
  // The roll is killed: ours is an orphan; with no living roll for kOrphanMs (day) it goes too.
  rolls[0].dead = true;
  h.Plan(field, rolls, 2, {}, 200, 6000);
  h.Keep({0xb000});
  constexpr std::uint64_t kT = 7000;
  h.Plan(field, {}, 1, {}, 200, kT);
  h.Plan(field, {}, 1, {}, 200, kT + Horde::kOrphanMs - 1);
  CHECK(h.Removes().empty());
  h.Plan(field, {}, 1, {}, 200, kT + Horde::kOrphanMs);
  CHECK(h.Removes() == std::vector<std::uint64_t>{0xb000});
}

TEST_CASE("difficulty: bosses and mini-bosses scale by the boss values") {
  using CoopDifficulty::Kind;
  CHECK(CoopDifficulty::ScalesAsBoss("Enemy_DungeonBoss_Gohma"));
  CHECK(CoopDifficulty::ScalesAsBoss("Enemy_DungeonBoss_BongoBongo_LeftHand"));
  CHECK(CoopDifficulty::ScalesAsBoss("Enemy_MiddleBoss_IronKnuckle_Nabooru"));
  CHECK(CoopDifficulty::ScalesAsBoss("Enemy_KotakeKoumeBattleManager"));
  CHECK_FALSE(CoopDifficulty::ScalesAsBoss("Enemy_DungeonBoss_Gohma_Dictionary"));  // picture book
  CHECK_FALSE(CoopDifficulty::ScalesAsBoss("Enemy_DeadHand"));                       // a set piece: folded
  CHECK_FALSE(CoopDifficulty::ScalesAsBoss("Enemy_Keese"));
  constexpr std::uint64_t kPlain = 0x1234'5678'9abc'def0ULL;
  CHECK(CoopDifficulty::LifeKind("Enemy_DungeonBoss_Gohma", kPlain) == Kind::boss_life);
  CHECK(CoopDifficulty::AttackerKind("Enemy_DungeonBoss_Gohma", kPlain) == Kind::boss);
  CHECK(CoopDifficulty::LifeKind("Enemy_DeadHand", 0) == Kind::folded_enemy_life);  // a made one: no placement
  // A placement our table does not have (a mod's added enemy) is plain whatever its kind; a baked one folds.
  CHECK(CoopDifficulty::LifeKind("Enemy_DeadHand", kPlain) == Kind::enemy_life);
  CHECK(CoopDifficulty::AttackerKind("Enemy_ReDead", kPlain) == Kind::enemy);
  CHECK(CoopDifficulty::AttackerKind("Enemy_ReDead", kPlain, true) == Kind::enemy);
  constexpr std::uint64_t kBakedReDead = 0xadd2ec76107dc677ULL;
  CHECK(CoopDifficulty::AttackerKind("Enemy_ReDead", kBakedReDead) == Kind::folded_enemy);
  CHECK(CoopDifficulty::LifeKind("Enemy_LikeLike", 0xb45720bb25faeb7eULL) == Kind::folded_enemy_life);
  CHECK(CoopDifficulty::AttackerKind("Enemy_Keese", kPlain) == Kind::enemy);

  auto kinds = std::make_unique<CoopDifficulty::Kinds>();
  constexpr std::uint64_t kBossLife = 0x30'0000'1000, kBoss = 0x30'0000'2000, kLinkLife = 0x30'0000'3000;
  CHECK(kinds->Mark(kBossLife, Kind::boss_life));
  CHECK(kinds->Mark(kBoss, Kind::boss));
  CHECK(kinds->Mark(kLinkLife, Kind::our_link_life));
  auto attacker_of = [&] { return kBoss; };
  // Automatic, 4 players: enemies life 210%, bosses 270% and damage 115%.
  const Values four = proto::auto_difficulty(4);
  CHECK(kinds->Step(kBossLife, 8, four, 0, attacker_of) == 3);
  // Traced apart for the log (boss life scaling): one step, 8 in, 3 taken.
  CHECK(kinds->BossSteps() == 1);
  CHECK(kinds->BossDamageIn() == 8);
  CHECK(kinds->BossDamageTaken() == 3);
  CHECK(kinds->Step(kLinkLife, 20, four, 0, attacker_of) == 23);  // 20 x 1.15
  // 16 players, the most: 800% life (an eighth of each hit), 125% damage; no overflow.
  const Values sixteen = proto::auto_difficulty(16);
  CHECK(sixteen.boss_hp_pct == proto::kAutoMaxBossHpPct);
  CHECK(kinds->Step(kBossLife, 16, sixteen, 0, attacker_of) == 2);
  CHECK(kinds->Step(kLinkLife, 80, sixteen, 0, attacker_of) == 100);
  std::int32_t carry = 0;
  CHECK(CoopDifficulty::EnemyTakes(std::numeric_limits<std::int32_t>::max(), proto::kMaxBossHpPct, carry) > 0);
  // The host's own choice: bosses as the other enemies.
  const Values hard = proto::preset_difficulty(Preset::hard);
  CHECK(hard.boss_hp_pct == hard.hp_pct);
  CHECK(hard.boss_damage_pct == hard.damage_pct);
  kinds->Forget(kBoss);
  CHECK(kinds->Of(kBoss) == Kind::none);
}

TEST_CASE("difficulty: the word the Life step reads keeps the boss values (issue 55)") {
  using CoopDifficulty::Kind;
  using CoopDifficulty::PackValues;
  using CoopDifficulty::UnpackValues;
  // Every value the host can be in: the automatic scaler for 1..16 players, each preset, the slider ends.
  for (std::size_t players = 1; players <= 16; ++players) {
    const Values v = proto::auto_difficulty(players);
    CHECK(UnpackValues(PackValues(v)) == v);
  }
  for (const Preset p : {Preset::easy, Preset::normal, Preset::hard}) {
    const Values v = proto::preset_difficulty(p);
    CHECK(UnpackValues(PackValues(v)) == v);
  }
  Values ends;
  ends.hp_pct = proto::kMaxHpPct;
  ends.damage_pct = proto::kMinDamagePct;
  ends.count_pct = proto::kMaxCountPct;
  ends.boss_hp_pct = proto::kMaxBossHpPct;
  ends.boss_damage_pct = proto::kMaxBossDamagePct;
  CHECK(UnpackValues(PackValues(ends)) == ends);
  CHECK(UnpackValues(PackValues(Values{})) == Values{});
  // A value past 12 bits (never valid) is kept at 4095, not wrapped into its neighbour.
  Values big;
  big.boss_hp_pct = 0xffff;
  const Values kept = UnpackValues(PackValues(big));
  CHECK(kept.boss_hp_pct == 0xfff);
  CHECK(kept.boss_damage_pct == 100);
  CHECK(kept.count_pct == 100);

  // Seed N2BTEYKM: 3 players, boss life 220%; Gohma's eye hits of 1 each. Through the word (as Now() gives
  // them to the Life step), not every hit is taken.
  const Values three = UnpackValues(PackValues(proto::auto_difficulty(3)));
  CHECK(three.boss_hp_pct == 220);
  auto kinds = std::make_unique<CoopDifficulty::Kinds>();
  constexpr std::uint64_t kGohmaLife = 0x30'0000'4000, kGohma = 0x30'0000'5000, kLinkLife = 0x30'0000'6000;
  CHECK(kinds->Mark(kGohmaLife, Kind::boss_life));
  CHECK(kinds->Mark(kGohma, Kind::boss));
  CHECK(kinds->Mark(kLinkLife, Kind::our_link_life));
  auto attacker_of = [&] { return kGohma; };
  std::int32_t taken = 0;
  for (int hit = 0; hit < 21; ++hit) {
    taken += kinds->Step(kGohmaLife, 1, three, 0, attacker_of);
  }
  CHECK(taken == 9);
  CHECK(kinds->BossSteps() == 21);
  CHECK(kinds->BossDamageTaken() == 9);
  // Her hits on our Link at the boss damage, 110%: 20 quarter hearts become 22.
  CHECK(kinds->Step(kLinkLife, 20, three, 0, attacker_of) == 22);
}

TEST_CASE("difficulty: a Trial of Courage enemy scales by its own percents, not the session's (design-rogue-hordes P1)") {
  using CoopDifficulty::Kind;
  static_assert(CoopDifficulty::RogueHpPct(CoopDifficulty::RoguePercents(190, 145)) == 190);
  static_assert(CoopDifficulty::RogueDamagePct(CoopDifficulty::RoguePercents(190, 145)) == 145);
  static_assert(CoopDifficulty::RogueHpPct(CoopDifficulty::RoguePercents(500, 400)) == 500);
  // The rogue one at 200 / 150 against a plain one under a session's values at 200 / 150: the same steps, while
  // the session's values in force for the rogue one say 100 / 100.
  auto rogue = std::make_unique<CoopDifficulty::Kinds>();
  auto plain = std::make_unique<CoopDifficulty::Kinds>();
  constexpr std::uint64_t kLife = 0x40'0000'1000, kEnemy = 0x40'0000'2000, kLinkLife = 0x40'0000'3000;
  CHECK(rogue->Mark(kLife, Kind::rogue_enemy_life, CoopDifficulty::RoguePercents(200, 150)));
  CHECK(rogue->Mark(kEnemy, Kind::rogue_enemy, CoopDifficulty::RoguePercents(200, 150)));
  CHECK(rogue->Mark(kLinkLife, Kind::our_link_life));
  CHECK(plain->Mark(kLife, Kind::enemy_life));
  CHECK(plain->Mark(kEnemy, Kind::enemy));
  CHECK(plain->Mark(kLinkLife, Kind::our_link_life));
  const Values normal = proto::auto_difficulty(1);  // alone: all 100
  Values scaled = normal;
  scaled.hp_pct = 200;
  scaled.damage_pct = 150;
  auto attacker_of = [&] { return kEnemy; };
  for (const std::int32_t hit : {1, 2, 3, 8, 20}) {
    CHECK(rogue->Step(kLife, hit, normal, 0, attacker_of) == plain->Step(kLife, hit, scaled, 0, attacker_of));
    CHECK(rogue->Step(kLinkLife, hit, normal, 0, attacker_of) == plain->Step(kLinkLife, hit, scaled, 0, attacker_of));
  }
  // "Damage taken" still applies on top (each player's own).
  CHECK(rogue->Step(kLinkLife, 40, normal, 0, attacker_of, 50) == 30);  // 40 x 1.5 x 0.5
  rogue->Forget(kLife);
  rogue->Forget(kEnemy);
  CHECK(rogue->Of(kLife) == Kind::none);
  CHECK(rogue->Of(kEnemy) == Kind::none);
}

TEST_CASE("difficulty: PctFor is the percent the Life step takes each life Kind at (enemy hearts P2)") {
  using CoopDifficulty::Kind;
  auto kinds = std::make_unique<CoopDifficulty::Kinds>();
  constexpr std::uint64_t kEnemy = 0x20'0000'1000, kBoss = 0x20'0000'2000, kFolded = 0x20'0000'3000;
  constexpr std::uint64_t kRogue = 0x20'0000'4000, kLink = 0x20'0000'5000, kActor = 0x20'0000'6000;
  CHECK(kinds->Mark(kEnemy, Kind::enemy_life));
  CHECK(kinds->Mark(kBoss, Kind::boss_life));
  CHECK(kinds->Mark(kFolded, Kind::folded_enemy_life, 0));
  CHECK(kinds->Mark(kRogue, Kind::rogue_enemy_life, CoopDifficulty::RoguePercents(450, 120)));
  CHECK(kinds->Mark(kLink, Kind::our_link_life));
  CHECK(kinds->Mark(kActor, Kind::enemy));
  Values v{};
  v.hp_pct = 200;
  v.boss_hp_pct = 1600;
  v.count_pct = 300;
  CHECK(kinds->PctFor(kEnemy, v) == 200);
  CHECK(kinds->PctFor(kBoss, v) == 1600);
  CHECK(kinds->PctFor(kFolded, v) == CoopDifficulty::Folded(200, CoopDifficulty::FoldCount(0, 300)));
  CHECK(kinds->PctFor(kRogue, v) == 450);
  CHECK(kinds->PctFor(kLink, v) == 100);   // not an enemy's life
  CHECK(kinds->PctFor(kActor, v) == 100);  // an actor, not a Life component
  CHECK(kinds->PctFor(0x99, v) == 100);    // never marked (solo, no Kind)
  // The same percent Step scales by: an enemy at 200% takes half of each hit.
  auto none = [] { return std::uint64_t{0}; };
  std::int32_t took = 0;
  for (int i = 0; i < 10; ++i) took += kinds->Step(kEnemy, 4, v, 1000, none);
  CHECK(took == 20);
  // 1..16 players' auto scaling and every level up to 1600: PctFor follows Values as given.
  for (std::uint16_t pct : {100, 150, 300, 800, 1600}) {
    v.hp_pct = pct;
    v.boss_hp_pct = pct;
    CHECK(kinds->PctFor(kEnemy, v) == pct);
    CHECK(kinds->PctFor(kBoss, v) == pct);
  }
}

// build-unhide-trial-0144: one list of the attackers whose hit on Link is an enemy's. The pick screen's Shield
// (coop_rogue_levels.cpp) had its own list without rogue_enemy, so a solo run's enemies still hurt Link under it.
TEST_CASE("difficulty: HitsAsEnemy names every enemy kind, a run's enemies too, and no player or life kind") {
    using K = CoopDifficulty::Kind;
    CHECK(CoopDifficulty::HitsAsEnemy(K::enemy));
    CHECK(CoopDifficulty::HitsAsEnemy(K::folded_enemy));
    CHECK(CoopDifficulty::HitsAsEnemy(K::boss));
    CHECK(CoopDifficulty::HitsAsEnemy(K::rogue_enemy));   // (the Shield's miss)
    for (const K k : {K::none, K::our_link_life, K::enemy_life, K::folded_enemy_life, K::boss_life,
                      K::rogue_enemy_life}) {
        CHECK_FALSE(CoopDifficulty::HitsAsEnemy(k));
    }
}
