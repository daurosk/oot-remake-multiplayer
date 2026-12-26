// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Lanes (build-sync-net-lanes-0144 P1): every message type belongs to one lane, a kind of traffic with its own
// numbers and its own place in line when a game sends more than its cap allows.
//
// - SendBudget: one KB/s cap for all a game sends (ClientConfig::send_cap_bytes_per_second, the kit's
//   LICHII_COOP_NET_SEND_KBS). Everything is charged to it; a lane of shed tier 1 to 3 is skipped (counted) while
//   the budget is below its floor, so the least needed goes first: Navi and a Link's sounds, then poses and object
//   samples, then the player's own place, input and voice last. Tier 0 (session, flags, ownership, hits, world
//   events) is never skipped: a lost one would leave the games apart.
// - RingCheck: a receiver's side of EVENT_RING (coop/protocol messages.hpp): for each other player and ring lane,
//   how many came against how many that player says it sent, while both were in one scene.
// - LaneTable and lane_lines: the 30 s "coop: net lane" lines (KB/s each way, skipped, lost).

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages.hpp"

namespace coop::net {

enum class Lane : std::uint8_t {
  session = 0,  // the rest of channel 0: join, names, status, chat, saves, mods, lobby
  flags,        // channel 1: shared flags, the host, boss alive
  owners,       // channel 2 but hits: who runs what, spawns, drops, lifts, bombs
  hits,         // damage, PvP, horse hits, kill credits
  world,        // world breaks/places/hits, grass, signs, doors, dungeon events, switches, bosses' rooms and scenes
  player,       // PLAYER_SAMPLE, PLAYER_RIDE, LOCAL_SAMPLE, LIFT_PLACE, FORM_MOVES, TEST_PAYLOAD
  pose,         // PLAYER_POSE, OBJECT_POSE
  input,        // PLAYER_INPUT
  objects,      // OBJECT_SAMPLE, WORLD_MOVE, PLATFORM_CLOCK, PLATFORM_COUNTER
  sounds,       // LINK_SOUND, LINK_EFFECT, EMOTE, the ocarina
  navi,         // NAVI_SAMPLE, NAVI_STATE, MIRROR_BODY
  voice,        // VOICE_FRAME
};
inline constexpr std::size_t kLanes = 12;

Lane lane_of(protocol::MessageType type);
Lane lane_of_type(std::uint16_t type);  // a number this build does not name: session
std::string_view lane_name(Lane lane);
// 0: never skipped; 1 to 3: skipped while the budget is below kShedFloor[tier] of a second's worth.
std::uint8_t shed_tier(Lane lane);
inline constexpr std::array<double, 4> kShedFloor{0.0, 0.0, 0.25, 0.5};
// This message may be skipped over the cap (its lane's tier is not 0, and it is not the end of a held Link effect,
// which would leave the loop playing on the copy).
bool sheddable(const protocol::Message& message);

// The ring lane a lane's ring counts are kept under, if any.
std::optional<protocol::RingLane> ring_of(Lane lane);
Lane lane_of_ring(protocol::RingLane ring);

// The cap from the kit's LICHII_COOP_NET_SEND_KBS (nullptr: unset): KB/s (1000 bytes) as a whole number, 0 for no
// cap; unset, empty or not a number: kDefaultSendKbs. At most kMaxSendKbs.
inline constexpr std::uint32_t kDefaultSendKbs = 200;
inline constexpr std::uint32_t kMaxSendKbs = 100000;
std::uint32_t send_cap_from_kbs(const char* text);

class SendBudget {
 public:
  explicit SendBudget(std::uint32_t cap_bytes_per_second = 0) : cap_(cap_bytes_per_second), tokens_(cap_) {}
  std::uint32_t cap() const { return cap_; }
  // Whether a message of this tier may go now (always with no cap, or for tier 0).
  bool allow(std::uint8_t tier, std::uint64_t now_us);
  // What went: taken off the budget (down to minus a second's worth).
  void charge(std::size_t bytes, std::uint64_t now_us);

 private:
  void refill(std::uint64_t now_us);
  std::uint32_t cap_;
  double tokens_;
  std::uint64_t last_us_ = 0;
};

// One lane's numbers since the last take.
struct LaneCounts {
  std::uint64_t out_bytes = 0;
  std::uint64_t in_bytes = 0;
  std::uint64_t skipped = 0;  // not sent: over the cap (SendBudget)
  std::uint64_t lost = 0;     // sent to us and never came (RingCheck); ring lanes only
  std::uint64_t off = 0;      // not sent or not taken: its sync switch is off (sync_switches.hpp, P2)
  bool operator==(const LaneCounts&) const = default;
};
struct LaneTraffic {
  Lane lane = Lane::session;
  LaneCounts counts;
  bool operator==(const LaneTraffic&) const = default;
};

class LaneTable {
 public:
  void sent(Lane lane, std::size_t bytes) { by_lane_[index(lane)].out_bytes += bytes; }
  void received(Lane lane, std::size_t bytes) { by_lane_[index(lane)].in_bytes += bytes; }
  void skipped(Lane lane) { ++by_lane_[index(lane)].skipped; }
  void lost(Lane lane, std::uint64_t n) { by_lane_[index(lane)].lost += n; }
  void off(Lane lane) { ++by_lane_[index(lane)].off; }
  // The lanes with anything since the last take, in lane order; clears them.
  std::vector<LaneTraffic> take();

 private:
  static std::size_t index(Lane lane) { return static_cast<std::size_t>(lane); }
  std::array<LaneCounts, kLanes> by_lane_{};
};

// "pose: out 45.0 KB/s, in 60.1 KB/s, skipped 0, lost -": one line per lane with traffic (lost only for a ring
// lane; ", off N" after it when a sync switch kept N back). KB = 1000 bytes, over `ms` (at least a second).
std::vector<std::string> lane_lines(const std::vector<LaneTraffic>& lanes, std::uint64_t ms);

// A receiver's ring check, by sender (1 to kMaxPlayers) and ring lane.
class RingCheck {
 public:
  // A message of this ring lane came from this player.
  void received(std::uint8_t player, protocol::RingLane lane);
  // That player's scene, or ours (player 0), as its newest sample names it: a change means the server sent its
  // events elsewhere for a while, so the two windows around it count nothing.
  void scene(std::uint8_t player, std::string_view scene);
  // Its EVENT_RING: returns how many of each ring lane never came since its last ring.
  std::array<std::uint64_t, protocol::kRingLanes> ring(const protocol::EventRing& ring);
  // That player left (or we did): its numbers start again.
  void forget(std::uint8_t player);
  void clear();

 private:
  struct Lanes {
    std::uint32_t received = 0;
    std::uint32_t base_sent = 0;
    std::uint32_t base_received = 0;
    std::int64_t ahead = 0;  // came before its ring counted it (a sound passes a ring held in the server's queue)
    bool based = false;
  };
  struct Player {
    std::array<Lanes, protocol::kRingLanes> lanes{};
    std::string scene;
    std::uint8_t unsure = 0;  // windows still to skip after a scene change
  };
  bool together(std::uint8_t player) const;
  std::array<Player, protocol::kMaxPlayers + 1> players_{};  // [0]: our own scene
};

}  // namespace coop::net
