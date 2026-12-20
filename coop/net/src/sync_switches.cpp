// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop/net/sync_switches.hpp"

#include <cctype>
#include <string>

namespace coop::net {

namespace proto = coop::protocol;
using proto::MessageType;

bool switch_on(const char* value) {
  if (value == nullptr) return true;
  std::string v(value);
  for (char& c : v) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return v != "0" && v != "off";
}

std::span<const MessageType> types_of(SyncFeature feature) {
  static constexpr MessageType kHorses[] = {MessageType::player_ride, MessageType::horse_hit};
  static constexpr MessageType kDoors[] = {MessageType::door_play};
  static constexpr MessageType kSounds[] = {MessageType::link_sound, MessageType::link_effect,
                                            MessageType::enemy_sound};
  static constexpr MessageType kNavi[] = {MessageType::navi_sample, MessageType::navi_state};
  switch (feature) {
    case SyncFeature::horses: return kHorses;
    case SyncFeature::doors: return kDoors;
    case SyncFeature::sounds: return kSounds;
    case SyncFeature::navi: return kNavi;
    case SyncFeature::carry:      // a step in the game: our Link refuses every lift (the carrier's game is told)
    case SyncFeature::boss_pull:  // a step in the game: no pull into a boss room
      return {};
  }
  return {};
}

SyncSwitches SyncSwitches::from(const Env& env) {
  SyncSwitches s;
  for (const SyncSwitch& w : kSyncSwitches) {
    s.set(w.feature, switch_on(env(std::string(w.env).c_str())));
  }
  return s;
}

std::vector<std::uint16_t> SyncSwitches::off_types() const {
  std::vector<std::uint16_t> out;
  for (const SyncSwitch& w : kSyncSwitches) {
    if (on(w.feature)) continue;
    for (const MessageType t : types_of(w.feature)) out.push_back(static_cast<std::uint16_t>(t));
  }
  return out;
}

std::string SyncSwitches::line() const {
  std::string out;
  for (const SyncSwitch& w : kSyncSwitches) {
    if (!out.empty()) out += ", ";
    out += std::string(w.name) + (on(w.feature) ? " on" : " off");
  }
  return out;
}

}  // namespace coop::net
