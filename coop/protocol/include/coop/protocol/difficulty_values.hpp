#pragma once

// The difficulty's values and levels as DIFFICULTY carries them (docs/protocol.md,
// "Difficulty"). The rules (ends, presets, the player-count curve) are in
// difficulty.hpp; the message headers need only these types.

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

}  // namespace coop::protocol
