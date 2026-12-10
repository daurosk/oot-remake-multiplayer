// SPDX-License-Identifier: GPL-3.0-or-later
//
// Difficulty: how much harder the enemies are in a session (docs/protocol.md,
// "Difficulty"). Values in percent of the game's own: enemy life, the damage
// enemies deal to players, how many enemies there are, and the bosses' life
// and damage (bosses and mini-bosses: life has its own player-count curve,
// fixed for a boss fight when it starts). The host picks a level (Easy, Normal, Hard, Custom) and whether it
// scales with the players; Normal with scaling until then. The server decides
// the values for everyone. The rules are here so the server and the games
// cannot differ.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace coop::protocol {

// The values in force, in percent (100: the game as it is).
struct DifficultyValues {
  std::uint16_t hp_pct = 100;      // enemy life
  std::uint16_t damage_pct = 100;  // damage enemies deal to players
  std::uint16_t count_pct = 100;   // enemies: 150 is one more for every second one
  std::uint16_t boss_hp_pct = 100;      // boss and mini-boss life
  std::uint16_t boss_damage_pct = 100;  // damage bosses and mini-bosses deal to players
  bool operator==(const DifficultyValues&) const = default;
};

// The level the host picks. `custom` is the host's own values.
enum class DifficultyPreset : std::uint8_t {
  easy = 0,
  normal = 1,
  hard = 2,
  custom = 3,
};
inline constexpr std::uint8_t kDifficultyPresets = 4;

// The sliders' ends and step. Enemies are never taken away (count from 100).
inline constexpr std::uint16_t kDifficultyStep = 25;
inline constexpr std::uint16_t kMinHpPct = 25;
inline constexpr std::uint16_t kMaxHpPct = 500;
inline constexpr std::uint16_t kMinDamagePct = 25;
inline constexpr std::uint16_t kMaxDamagePct = 400;
inline constexpr std::uint16_t kMinCountPct = 100;
inline constexpr std::uint16_t kMaxCountPct = 300;
// The bosses' values in force at most: life 1600 (Hard 200% x the scaler's
// 800%) and damage 400. The host's own boss values stay within the enemies' ends.
inline constexpr std::uint16_t kMaxBossHpPct = 1600;
inline constexpr std::uint16_t kMaxBossDamagePct = 400;

constexpr bool valid_difficulty(const DifficultyValues& v) {
  return v.hp_pct >= kMinHpPct && v.hp_pct <= kMaxHpPct && v.damage_pct >= kMinDamagePct &&
         v.damage_pct <= kMaxDamagePct && v.count_pct >= kMinCountPct &&
         v.count_pct <= kMaxCountPct && v.boss_hp_pct >= kMinHpPct && v.boss_hp_pct <= kMaxBossHpPct &&
         v.boss_damage_pct >= kMinDamagePct && v.boss_damage_pct <= kMaxBossDamagePct;
}

// A level without boss values of its own (a preset, the chat command): bosses as the other enemies.
constexpr DifficultyValues bosses_as_enemies(DifficultyValues v) {
  v.boss_hp_pct = v.hp_pct;
  v.boss_damage_pct = v.damage_pct;
  return v;
}

constexpr DifficultyValues clamp_difficulty(const DifficultyValues& v) {
  return {std::clamp(v.hp_pct, kMinHpPct, kMaxHpPct), std::clamp(v.damage_pct, kMinDamagePct, kMaxDamagePct),
          std::clamp(v.count_pct, kMinCountPct, kMaxCountPct),
          // The host's own boss values: within the enemies' ends (the scaling grows them from there).
          std::clamp(v.boss_hp_pct, kMinHpPct, kMaxHpPct),
          std::clamp(v.boss_damage_pct, kMinDamagePct, kMaxDamagePct)};
}

// A preset's values; `custom` has none of its own and gives normal's.
constexpr DifficultyValues preset_difficulty(DifficultyPreset preset) {
  switch (preset) {
    case DifficultyPreset::easy: return bosses_as_enemies({75, 50, 100});
    case DifficultyPreset::hard: return bosses_as_enemies({200, 150, 150});
    case DifficultyPreset::normal:
    case DifficultyPreset::custom: break;
  }
  return {100, 100, 100};
}

// The player-count factor: one player plays the level as it is. The second
// player adds 50 life and each further one 30, up to 300 (7 players). The
// damage to a player grows much less: 5 for each further player, up to 125
// (6 players), because a hit does not get weaker with more swords around.
// Enemies grow by 25 for each further player, up to 200 (5 players).
// Bosses and mini-bosses: the second and third player add 60 life each and
// each further one 50, up to 800, because not every sword can reach a boss at
// once. Their damage grows as the enemies'. In a boss room the count is the
// players in that room when the boss takes its first hit (BOSS_DIFFICULTY).
inline constexpr std::uint16_t kAutoHpFirstStep = 50;
inline constexpr std::uint16_t kAutoHpStep = 30;
inline constexpr std::uint16_t kAutoDamageStep = 5;
inline constexpr std::uint16_t kAutoCountStep = 25;
inline constexpr std::uint16_t kAutoMaxHpPct = 300;
inline constexpr std::uint16_t kAutoMaxDamagePct = 125;
inline constexpr std::uint16_t kAutoMaxCountPct = 200;
inline constexpr std::uint16_t kAutoBossHpFirstStep = 60;  // the second and third player
inline constexpr std::uint16_t kAutoBossHpStep = 50;       // each further one
inline constexpr std::uint16_t kAutoMaxBossHpPct = 800;

constexpr DifficultyValues auto_difficulty(std::size_t players) {
  // More than 10 further players change nothing (every cap is reached by 6).
  const auto extra = static_cast<std::uint16_t>(std::min<std::size_t>(players > 0 ? players - 1 : 0, 10));
  auto grown = [extra](std::uint16_t first, std::uint16_t step, std::uint16_t most) {
    const unsigned add = extra == 0 ? 0u : first + step * (extra - 1u);
    return static_cast<std::uint16_t>(std::min<unsigned>(100u + add, most));
  };
  const unsigned further = players > 0 ? static_cast<unsigned>(std::min<std::size_t>(players - 1, 100)) : 0u;
  const unsigned boss_add = kAutoBossHpFirstStep * std::min(further, 2u) +
                            kAutoBossHpStep * (further > 2u ? further - 2u : 0u);
  const std::uint16_t damage = grown(kAutoDamageStep, kAutoDamageStep, kAutoMaxDamagePct);
  return {grown(kAutoHpFirstStep, kAutoHpStep, kAutoMaxHpPct), damage,
          grown(kAutoCountStep, kAutoCountStep, kAutoMaxCountPct),
          static_cast<std::uint16_t>(std::min<unsigned>(100u + boss_add, kAutoMaxBossHpPct)), damage};
}

// What a session's difficulty is set to: Normal, scaled with the players (the
// menus once called that Automatic), until the host chooses.
struct DifficultyChoice {
  bool auto_scale = true;  // the level is multiplied by the player-count factor
  DifficultyPreset preset = DifficultyPreset::normal;  // the level
  DifficultyValues custom;                             // when the level is custom
  bool operator==(const DifficultyChoice&) const = default;
};

// The level's own values: what one player gets.
constexpr DifficultyValues level_difficulty(const DifficultyChoice& choice) {
  if (choice.preset == DifficultyPreset::custom) return clamp_difficulty(choice.custom);
  return preset_difficulty(choice.preset);
}

// `level` times `factor` (both in percent), each kept within its ends.
constexpr DifficultyValues scaled_difficulty(const DifficultyValues& level, const DifficultyValues& factor) {
  auto times = [](std::uint16_t a, std::uint16_t b, std::uint16_t least, std::uint16_t most) {
    const unsigned to = static_cast<unsigned>(a) * b / 100u;
    return static_cast<std::uint16_t>(std::clamp<unsigned>(to, least, most));
  };
  return {times(level.hp_pct, factor.hp_pct, kMinHpPct, kMaxHpPct),
          times(level.damage_pct, factor.damage_pct, kMinDamagePct, kMaxDamagePct),
          times(level.count_pct, factor.count_pct, kMinCountPct, kMaxCountPct),
          times(level.boss_hp_pct, factor.boss_hp_pct, kMinHpPct, kMaxBossHpPct),
          times(level.boss_damage_pct, factor.boss_damage_pct, kMinDamagePct, kMaxBossDamagePct)};
}

// The values in force for `choice` with `players` in the session: the level,
// times the player-count factor when it scales. Without scaling, whoever
// joins or leaves changes nothing.
constexpr DifficultyValues difficulty_in_force(const DifficultyChoice& choice, std::size_t players) {
  if (!choice.auto_scale) return level_difficulty(choice);
  return scaled_difficulty(level_difficulty(choice), auto_difficulty(players));
}

// A lobby's difficulty on the relay's room list (docs/protocol.md, "Difficulty"): the host picks it when making
// the lobby, and the listing carries it so joiners see it before they join. The relay repeats a listing's
// version u16 as given (the public bit, messages.hpp kPublicListingBit, rides the same way), so the choice goes in
// bits 8 to 10 of it and the relay needs no change: 0 is a listing that says none (an older host), then
// automatic (Normal, scaled), easy, normal (not scaled), hard, custom. Bit 11 is set when the level does not scale
// with players, so the list tells a fixed Easy, Hard or Custom from a scaled one. The protocol version is the low byte.
inline constexpr std::uint16_t kListingDifficultyShift = 8;
inline constexpr std::uint16_t kListingDifficultyMask = 0x0700;
inline constexpr std::uint16_t kListingProtocolMask = 0x00FF;
inline constexpr std::uint16_t kListingNotScaledBit = 0x0800;
enum class ListedDifficulty : std::uint8_t { none = 0, automatic = 1, easy = 2, normal = 3, hard = 4, custom = 5 };

constexpr ListedDifficulty listed_difficulty(const DifficultyChoice& choice) {
  switch (choice.preset) {
    case DifficultyPreset::easy: return ListedDifficulty::easy;
    case DifficultyPreset::hard: return ListedDifficulty::hard;
    case DifficultyPreset::custom: return ListedDifficulty::custom;
    case DifficultyPreset::normal: break;
  }
  return choice.auto_scale ? ListedDifficulty::automatic : ListedDifficulty::normal;
}
// `version` (the protocol, with the public bit or not) with `choice` in it.
constexpr std::uint16_t with_listed_difficulty(std::uint16_t version, const DifficultyChoice& choice) {
  return static_cast<std::uint16_t>((version & ~(kListingDifficultyMask | kListingNotScaledBit)) |
                                    (static_cast<std::uint16_t>(listed_difficulty(choice)) << kListingDifficultyShift) |
                                    (choice.auto_scale ? 0 : kListingNotScaledBit));
}
constexpr bool listing_not_scaled(std::uint16_t version) { return (version & kListingNotScaledBit) != 0; }
// What a listing's version says; a code past custom (a later kit's) is none.
constexpr ListedDifficulty listing_difficulty(std::uint16_t version) {
  const auto code = static_cast<std::uint8_t>((version & kListingDifficultyMask) >> kListingDifficultyShift);
  return code <= static_cast<std::uint8_t>(ListedDifficulty::custom) ? static_cast<ListedDifficulty>(code)
                                                                     : ListedDifficulty::none;
}
constexpr std::uint16_t listing_protocol(std::uint16_t version) { return version & kListingProtocolMask; }
static_assert(listing_protocol(with_listed_difficulty(0x8000 | 17, {false, DifficultyPreset::hard, {}})) == 17);
static_assert(listing_difficulty(with_listed_difficulty(17, {})) == ListedDifficulty::automatic);
static_assert(listing_difficulty(17) == ListedDifficulty::none);

// (Navi) New Game+ (lichii/hook/coop_ngplus.h): each level after Ganon is
// beaten multiplies the values in force, on top of the players' or the
// host's: enemy and boss life by 1 + 0.5 x level, the damage they deal by
// 1 + 0.25 x level; the number of enemies stays. Kept within every end
// (valid_difficulty), so the codec takes it. Level 0: unchanged.
inline constexpr std::uint8_t kMaxNgPlus = 9;
inline constexpr std::uint16_t kNgPlusHpStep = 50;
inline constexpr std::uint16_t kNgPlusDamageStep = 25;

constexpr DifficultyValues ngplus_difficulty(DifficultyValues v, std::uint8_t level) {
  if (level == 0) return v;
  const unsigned l = level < kMaxNgPlus ? level : kMaxNgPlus;
  auto grown = [l](std::uint16_t pct, unsigned step, std::uint16_t least, std::uint16_t most) {
    const unsigned to = static_cast<unsigned>(pct) * (100u + step * l) / 100u;
    return static_cast<std::uint16_t>(std::clamp<unsigned>(to, least, most));
  };
  v.hp_pct = grown(v.hp_pct, kNgPlusHpStep, kMinHpPct, kMaxHpPct);
  v.damage_pct = grown(v.damage_pct, kNgPlusDamageStep, kMinDamagePct, kMaxDamagePct);
  v.boss_hp_pct = grown(v.boss_hp_pct, kNgPlusHpStep, kMinHpPct, kMaxBossHpPct);
  v.boss_damage_pct = grown(v.boss_damage_pct, kNgPlusDamageStep, kMinDamagePct, kMaxBossDamagePct);
  return v;
}
static_assert(ngplus_difficulty({100, 100, 100, 100, 100}, 1) == DifficultyValues{150, 125, 100, 150, 125});
static_assert(ngplus_difficulty({300, 200, 200, 400, 160}, 9) == DifficultyValues{500, 400, 200, 1600, 400});
static_assert(ngplus_difficulty({75, 50, 100, 75, 50}, 0) == DifficultyValues{75, 50, 100, 75, 50});

}  // namespace coop::protocol
