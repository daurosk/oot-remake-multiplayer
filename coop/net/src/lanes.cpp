// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop/net/lanes.hpp"

#include <algorithm>
#include <cstdio>
#include <variant>

namespace coop::net {

namespace proto = coop::protocol;
using proto::MessageType;

Lane lane_of(MessageType type) {
  switch (type) {
    case MessageType::player_sample:
    case MessageType::player_ride:
    case MessageType::local_sample:
    case MessageType::lift_place:
    case MessageType::form_moves:
    case MessageType::test_payload:
      return Lane::player;
    case MessageType::player_pose:
    case MessageType::object_pose:
      return Lane::pose;
    case MessageType::player_input:
      return Lane::input;
    case MessageType::navi_sample:
    case MessageType::navi_state:
    case MessageType::mirror_body:  // (design-boss-darklink-morpha-0144 B2: a body's place, like her)
      return Lane::navi;
    case MessageType::object_sample:
    case MessageType::world_move:
    case MessageType::platform_clock:
    case MessageType::platform_counter:
      return Lane::objects;
    case MessageType::voice_frame:
      return Lane::voice;
    case MessageType::link_sound:
    case MessageType::link_effect:
    case MessageType::enemy_sound:
    case MessageType::rogue_wave:  // (no ring: a lost one is a band not seen)
    case MessageType::emote:
    case MessageType::ocarina_note:
    case MessageType::ocarina_sound:
    case MessageType::ocarina_bend:
      return Lane::sounds;
    case MessageType::damage:
    case MessageType::pvp_hit:
    case MessageType::pvp_hurt:
    case MessageType::pvp_strike:
    case MessageType::pvp_result:
    case MessageType::pvp_native:
    case MessageType::horse_hit:
    case MessageType::kill_credit:
    case MessageType::kill_owed:
      return Lane::hits;
    case MessageType::world_break:
    case MessageType::world_place:
    case MessageType::world_hit:
    case MessageType::sign_cut:
    case MessageType::grass_cut:
    case MessageType::door_play:
    case MessageType::dungeon_event:
    case MessageType::switch_state:
    case MessageType::boss_room:
    case MessageType::boss_scene:
      return Lane::world;
    default:
      break;
  }
  switch (proto::channel_of(type)) {
    case proto::kChannelProgress: return Lane::flags;
    case proto::kChannelOwnership: return Lane::owners;
    default: return Lane::session;
  }
}

Lane lane_of_type(std::uint16_t type) { return lane_of(static_cast<MessageType>(type)); }

std::string_view lane_name(Lane lane) {
  switch (lane) {
    case Lane::session: return "session";
    case Lane::flags: return "flags";
    case Lane::owners: return "owners";
    case Lane::hits: return "hits";
    case Lane::world: return "world";
    case Lane::player: return "player";
    case Lane::pose: return "pose";
    case Lane::input: return "input";
    case Lane::objects: return "objects";
    case Lane::sounds: return "sounds";
    case Lane::navi: return "navi";
    case Lane::voice: return "voice";
  }
  return "?";
}

std::uint8_t shed_tier(Lane lane) {
  switch (lane) {
    case Lane::player:
    case Lane::input:
    case Lane::voice:
      return 1;
    case Lane::pose:
    case Lane::objects:
      return 2;
    case Lane::sounds:
    case Lane::navi:
      return 3;
    default:
      return 0;
  }
}

bool sheddable(const proto::Message& message) {
  const MessageType type = proto::type_of(message);
  if (shed_tier(lane_of(type)) == 0) return false;
  if (type == MessageType::test_payload) return false;  // the network tests' own load
  if (const auto* e = std::get_if<proto::LinkEffect>(&message)) return (e->flags & proto::kLinkEffectEnd) == 0;
  return true;
}

std::optional<proto::RingLane> ring_of(Lane lane) {
  if (lane == Lane::sounds) return proto::RingLane::sounds;
  if (lane == Lane::world) return proto::RingLane::world;
  return std::nullopt;
}

Lane lane_of_ring(proto::RingLane ring) { return ring == proto::RingLane::sounds ? Lane::sounds : Lane::world; }

std::uint32_t send_cap_from_kbs(const char* text) {
  if (text == nullptr || *text == '\0') return kDefaultSendKbs * 1000;
  std::uint64_t kbs = 0;
  for (const char* p = text; *p != '\0'; ++p) {
    if (*p < '0' || *p > '9') return kDefaultSendKbs * 1000;
    kbs = std::min<std::uint64_t>(kbs * 10 + static_cast<std::uint64_t>(*p - '0'), kMaxSendKbs);
  }
  return static_cast<std::uint32_t>(kbs * 1000);
}

void SendBudget::refill(std::uint64_t now_us) {
  if (last_us_ != 0 && now_us > last_us_) {
    tokens_ = std::min(static_cast<double>(cap_),
                       tokens_ + static_cast<double>(cap_) * static_cast<double>(now_us - last_us_) / 1e6);
  }
  last_us_ = now_us;
}

bool SendBudget::allow(std::uint8_t tier, std::uint64_t now_us) {
  if (cap_ == 0 || tier == 0) return true;
  refill(now_us);
  const double floor = kShedFloor[std::min<std::size_t>(tier, kShedFloor.size() - 1)] * cap_;
  return tokens_ > floor;
}

void SendBudget::charge(std::size_t bytes, std::uint64_t now_us) {
  if (cap_ == 0) return;
  refill(now_us);
  tokens_ = std::max(-static_cast<double>(cap_), tokens_ - static_cast<double>(bytes));
}

std::vector<LaneTraffic> LaneTable::take() {
  std::vector<LaneTraffic> out;
  for (std::size_t i = 0; i < kLanes; ++i) {
    LaneCounts& c = by_lane_[i];
    if (c == LaneCounts{}) continue;
    out.push_back({static_cast<Lane>(i), c});
    c = LaneCounts{};
  }
  return out;
}

std::vector<std::string> lane_lines(const std::vector<LaneTraffic>& lanes, std::uint64_t ms) {
  const double seconds = static_cast<double>(std::max<std::uint64_t>(ms, 1000)) / 1000.0;
  std::vector<std::string> out;
  for (const LaneTraffic& l : lanes) {
    char line[160];
    const std::string lost = ring_of(l.lane) ? std::to_string(l.counts.lost) : std::string("-");
    std::snprintf(line, sizeof line, "%s: out %.1f KB/s, in %.1f KB/s, skipped %llu, lost %s",
                  std::string(lane_name(l.lane)).c_str(), static_cast<double>(l.counts.out_bytes) / 1000.0 / seconds,
                  static_cast<double>(l.counts.in_bytes) / 1000.0 / seconds,
                  static_cast<unsigned long long>(l.counts.skipped), lost.c_str());
    out.emplace_back(line);
    if (l.counts.off != 0) out.back() += ", off " + std::to_string(l.counts.off);
  }
  return out;
}

void RingCheck::received(std::uint8_t player, proto::RingLane lane) {
  if (player == 0 || player > proto::kMaxPlayers) return;
  ++players_[player].lanes[static_cast<std::size_t>(lane)].received;
}

void RingCheck::scene(std::uint8_t player, std::string_view scene) {
  if (player > proto::kMaxPlayers || scene.empty()) return;
  if (players_[player].scene == scene) return;
  players_[player].scene = std::string(scene);
  // The change and the window after it: the server's view of the scene moves a little before or after ours.
  if (player == 0) {
    for (std::size_t p = 1; p < players_.size(); ++p) players_[p].unsure = 2;
  } else {
    players_[player].unsure = 2;
  }
}

bool RingCheck::together(std::uint8_t player) const {
  return !players_[0].scene.empty() && players_[player].scene == players_[0].scene;
}

std::array<std::uint64_t, proto::kRingLanes> RingCheck::ring(const proto::EventRing& ring) {
  std::array<std::uint64_t, proto::kRingLanes> lost{};
  const std::uint8_t p = ring.player_number;
  if (p == 0 || p > proto::kMaxPlayers) return lost;
  Player& player = players_[p];
  const bool counts = player.unsure == 0 && together(p);
  for (const proto::RingCount& c : ring.lanes) {
    if (c.lane >= proto::kRingLanes) continue;  // a newer build's lane
    Lanes& l = player.lanes[c.lane];
    if (l.based && counts) {
      // Signed: a count that went back (its game joined again) starts over, nothing counted.
      const std::int64_t sent = static_cast<std::int32_t>(c.sent - l.base_sent);
      const std::int64_t came = static_cast<std::int32_t>(l.received - l.base_received);
      const std::int64_t gap = sent - came + l.ahead;
      if (sent < 0) {
        l.ahead = 0;
      } else if (gap > 0) {
        lost[c.lane] = static_cast<std::uint64_t>(gap);
        l.ahead = 0;
      } else {
        l.ahead = gap;  // more came than it counted: the rest of them is in its next ring
      }
    } else {
      l.ahead = 0;
    }
    l.based = true;
    l.base_sent = c.sent;
    l.base_received = l.received;
  }
  if (player.unsure > 0) --player.unsure;
  return lost;
}

void RingCheck::forget(std::uint8_t player) {
  if (player == 0 || player > proto::kMaxPlayers) return;
  players_[player] = Player{};
}

void RingCheck::clear() { players_ = {}; }

}  // namespace coop::net
