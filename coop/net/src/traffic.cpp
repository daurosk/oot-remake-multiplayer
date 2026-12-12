// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop/net/traffic.hpp"

#include <algorithm>
#include <cstdio>

#include "coop/protocol/messages.hpp"

namespace coop::net {

std::vector<KindTraffic> TrafficTable::take() {
  std::vector<KindTraffic> out;
  for (std::size_t type = 0; type < kTypes; ++type) {
    Count& c = by_type_[type];
    if (c.messages == 0) continue;
    out.push_back({static_cast<std::uint16_t>(type), c.messages, c.bytes});
    c = Count{};
  }
  return out;
}

namespace {

std::string kb_per_s(std::uint64_t bytes, std::uint64_t ms) {
  const double seconds = static_cast<double>(std::max<std::uint64_t>(ms, 1000)) / 1000.0;
  char text[32];
  std::snprintf(text, sizeof text, "%.1f", static_cast<double>(bytes) / 1000.0 / seconds);
  return text;
}

std::string direction(const char* name, const std::vector<KindTraffic>& kinds, std::uint64_t ms) {
  std::vector<KindTraffic> sorted = kinds;
  std::stable_sort(sorted.begin(), sorted.end(),
                   [](const KindTraffic& a, const KindTraffic& b) { return a.bytes > b.bytes; });
  std::uint64_t total = 0;
  for (const auto& k : sorted) total += k.bytes;
  std::string out = std::string(name) + " " + kb_per_s(total, ms) + " KB/s";
  if (sorted.empty()) return out;
  out += " (";
  std::uint64_t other = 0;
  for (std::size_t i = 0; i < sorted.size(); ++i) {
    if (i >= kTopKinds) {
      other += sorted[i].bytes;
      continue;
    }
    if (i != 0) out += ", ";
    out += protocol::type_name(sorted[i].type) + " " + kb_per_s(sorted[i].bytes, ms);
  }
  if (sorted.size() > kTopKinds) out += ", other " + kb_per_s(other, ms);
  return out + ")";
}

}  // namespace

std::string traffic_line(const Traffic& traffic, const TrafficLineExtras& extras) {
  std::string out = std::to_string((extras.ms + 500) / 1000) + " s: ";
  out += direction("out", traffic.sent, extras.ms) + ", " + direction("in", traffic.received, extras.ms);
  out += ", refused " + std::to_string(traffic.refused) + ", skipped " + std::to_string(traffic.skipped);
  out += ", waiting " + std::to_string(extras.waiting_bytes) + " B, queued " + std::to_string(extras.queued_bytes) + " B";
  out += ", round trip " + (extras.round_trip_ms ? std::to_string(*extras.round_trip_ms) + " ms" : std::string("-"));
  out += ", late";
  if (extras.late.empty()) out += " -";
  for (const auto& l : extras.late) {
    out += " P" + std::to_string(l.number) + " " + (l.ms ? std::to_string(*l.ms) + " ms" : std::string("-"));
  }
  return out;
}

}  // namespace coop::net
