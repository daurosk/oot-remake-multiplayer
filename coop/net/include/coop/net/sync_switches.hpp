// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Sync switches (build-sync-net-lanes-0144 P2): one coop-options.ini line per sync feature, on unless set to 0 or
// off, so a player can turn a broken one off in the field (every player should use the same switches). A feature
// that is only messages is switched off at the network: the client neither sends nor takes its types (counted as
// "off" in its lane line). A feature that also has a step in the game is switched off there too (carry: our Link
// refuses every lift, lichii/hook/coop_lift_player_game.cpp; boss pull-in: lichii/hook/coop_boss.h Sync::SetPullIn).
// Shared enemies and objects keep their own switch (LICHII_COOP_OBJECTS, lichii/hook/coop_core_switches.h).

#include <array>
#include <cstdint>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages.hpp"

namespace coop::net {

enum class SyncFeature : std::uint8_t { horses = 0, doors, sounds, navi, carry, boss_pull };
inline constexpr std::size_t kSyncFeatures = 6;

struct SyncSwitch {
  SyncFeature feature;
  std::string_view name;  // for the log line
  std::string_view env;   // the coop-options.ini line
};
inline constexpr std::array<SyncSwitch, kSyncFeatures> kSyncSwitches{{
    {SyncFeature::horses, "horses", "LICHII_COOP_SYNC_HORSES"},
    {SyncFeature::doors, "doors", "LICHII_COOP_SYNC_DOORS"},
    {SyncFeature::sounds, "sounds", "LICHII_COOP_SYNC_SOUNDS"},
    {SyncFeature::navi, "navi", "LICHII_COOP_FAIRY"},  // the older line: no Navi on the other players
    {SyncFeature::carry, "carry", "LICHII_COOP_SYNC_CARRY"},
    {SyncFeature::boss_pull, "boss pull-in", "LICHII_COOP_SYNC_BOSS_PULL"},
}};

// A switch's value (nullptr: unset): on unless "0" or "off" (any case).
bool switch_on(const char* value);

// The message types a switched-off feature neither sends nor takes (none for one that is only a step in the game).
std::span<const protocol::MessageType> types_of(SyncFeature feature);

class SyncSwitches {
 public:
  using Env = std::function<const char*(const char*)>;
  static SyncSwitches from(const Env& env);
  bool on(SyncFeature f) const { return on_[static_cast<std::size_t>(f)]; }
  void set(SyncFeature f, bool on) { on_[static_cast<std::size_t>(f)] = on; }
  // Every type of every switched-off feature.
  std::vector<std::uint16_t> off_types() const;
  // "horses on, doors on, sounds off, navi on, carry on, boss pull-in on"
  std::string line() const;

 private:
  std::array<bool, kSyncFeatures> on_{true, true, true, true, true, true};
};

}  // namespace coop::net
