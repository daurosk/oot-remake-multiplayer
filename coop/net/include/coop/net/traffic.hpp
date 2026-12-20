// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// A game's traffic by message type, for its log (design-net-stats-line, 0.14.2). Client counts every message it sends
// (send_packet: all paths, the HELLO too) and receives (on_receive), plain, header included, before sealing and after
// opening; Client::traffic() hands the counts over and clears them. The hook layer writes traffic_line() every 30 s
// while joined: "coop: net: 30 s: out 14.2 KB/s (PLAYER_POSE 11.0, ...), in ...". Nothing is sent anywhere: the log
// reaches us with collect-logs.

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "coop/net/lanes.hpp"

namespace coop::net {

// One message type's count.
struct KindTraffic {
  std::uint16_t type = 0;
  std::uint64_t messages = 0;
  std::uint64_t bytes = 0;
  bool operator==(const KindTraffic&) const = default;
};

// Counts by the u16 type at the front of a plain message (docs/protocol.md "Encoding": u16 type, u16 length, little
// endian). A fixed table: counting allocates nothing. A type of kTrafficTypes or more (none today; the largest is
// 630) and a message shorter than its type count under type 0, which no message has ("type 0" in the line).
class TrafficTable {
 public:
  static constexpr std::size_t kTypes = 1024;

  void add(std::span<const std::uint8_t> plain) {
    std::size_t type = plain.size() >= 2 ? (std::size_t{plain[0]} | (std::size_t{plain[1]} << 8)) : 0;
    if (type >= kTypes) type = 0;
    ++by_type_[type].messages;
    by_type_[type].bytes += plain.size();
  }
  // The types counted since the last take, by type number; clears them.
  std::vector<KindTraffic> take();

 private:
  struct Count {
    std::uint64_t messages = 0;
    std::uint64_t bytes = 0;
  };
  std::array<Count, kTypes> by_type_{};
};

// What Client::traffic() hands over: since its last call.
struct Traffic {
  std::vector<KindTraffic> sent;      // by type number
  std::vector<KindTraffic> received;  // by type number, refused ones too (they came)
  std::uint64_t refused = 0;  // received and dropped (rejected_count())
  std::uint64_t skipped = 0;  // unreliable messages not queued over a backlog (LinkInfo::unreliable_skipped)
  std::vector<LaneTraffic> lanes;  // by lane (lanes.hpp): bytes each way, skipped over the send cap, lost
};

// The rest of the line, read by the hook layer.
struct TrafficLineExtras {
  std::uint64_t ms = 0;  // the time the counts cover
  std::optional<std::uint32_t> round_trip_ms;
  std::uint32_t waiting_bytes = 0;  // LinkInfo::waiting_bytes
  std::uint32_t queued_bytes = 0;   // LinkInfo::outgoing_bytes
  struct Late {
    std::uint8_t number = 0;
    std::optional<std::uint32_t> ms;  // how old their newest sample is (the lobby tab's number); none: no sample yet
  };
  std::vector<Late> late;  // every other player
};

// "30 s: out 14.2 KB/s (PLAYER_POSE 11.0, PLAYER_SAMPLE 1.9, NAVI_SAMPLE 0.6, other 0.7), in 27.9 KB/s (...),
// refused 0, skipped 0, waiting 0 B, queued 0 B, round trip 48 ms, late P2 112 ms P3 240 ms": the kTopKinds biggest
// kinds by bytes each way by name (coop/protocol type_name), the rest as "other". KB = 1000 bytes.
inline constexpr std::size_t kTopKinds = 3;
std::string traffic_line(const Traffic& traffic, const TrafficLineExtras& extras);

}  // namespace coop::net
