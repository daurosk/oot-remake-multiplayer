// SPDX-License-Identifier: GPL-3.0-or-later
// fix-client-disconnect-why-0152: link_end.hpp.

#include "coop/net/link_end.hpp"

#include <algorithm>

namespace coop::net {

namespace proto = coop::protocol;

namespace {

std::string seconds(std::uint32_t ms) { return std::to_string(ms / 1000); }

// The detail and cause of a refusal that ended a link.
std::pair<std::string, std::string> refused_parts(const Event& e) {
  switch (e.refuse_reason) {
    case proto::RefuseReason::kicked:
      return {"kicked", e.text.empty() ? std::string("by the host; no why sent") : e.text};
    case proto::RefuseReason::banned:
      return {"banned", e.text.empty() ? std::string("by the host; no why sent") : e.text};
    case proto::RefuseReason::host_ended:
      return {"host closed their game", "the host ended the session"};
    default:
      // After a WELCOME (up_ms): the server took this game out of the session (a public game's mods gate, ...).
      if (e.up_ms != 0) return {"taken out by the host's server", std::string(refuse_text(e))};
      return {"turned away on the way back in", std::string(refuse_text(e))};
  }
}

std::string drop_cause(const Event& e) {
  switch (e.drop_reason) {
    case DropReason::connection_lost: return e.silent ? "timeout" : "closed by the host's server";
    case DropReason::handshake_timeout: return "no answer to the join";
    case DropReason::no_route: return "no route to the host";
    case DropReason::small_path: return "large packets lost";
    case DropReason::backlog: return "too slow";
    case DropReason::send_refused: return "server could not send";
    case DropReason::none: break;
  }
  return "unknown";
}

std::string drop_detail(const Event& e) {
  switch (e.drop_reason) {
    case DropReason::connection_lost:
      return e.silent ? "nothing came from the host's server: its game closed or stood still, or the network dropped"
                      : "the host's server closed the link without a reason (it may have restarted, or no longer heard this game)";
    case DropReason::handshake_timeout: return "the host's server did not answer the join in time";
    case DropReason::no_route: return "the host's address could not be used";
    case DropReason::small_path: return "full-size packets did not get through; joining again with small ones";
    case DropReason::backlog: return "too much waited to go between this game and the server";
    case DropReason::send_refused: return "the server could not send this game a message";
    case DropReason::none: break;
  }
  return "no reason known";
}

std::string tail(const Event& e) {
  return "; up " + seconds(e.up_ms) + " s; last packet " + std::to_string(e.link.quiet_ms) + " ms ago; path " +
         way_text(e.way) + ")";
}

}  // namespace

std::string way_text(const std::string& way) {
  if (way == "room") return "relay";
  if (way == "Steam") return "steam";
  if (way.empty()) return "direct";
  return "direct (" + way + ")";
}

std::string link_end_cause(const Event& e) {
  if (e.kind == EventKind::disconnected) return drop_cause(e);
  if (e.kind == EventKind::refused && (e.up_ms != 0 || e.reconnecting)) return refused_parts(e).first;
  return {};
}

std::optional<std::string> link_end_line(const Event& e) {
  if (e.kind == EventKind::disconnected) {
    return "coop: link ended: " + drop_cause(e) + " (" + drop_detail(e) + tail(e);
  }
  if (e.kind == EventKind::refused && (e.up_ms != 0 || e.reconnecting)) {
    const auto [cause, detail] = refused_parts(e);
    return "coop: link ended: " + cause + " (" + detail + tail(e);
  }
  return std::nullopt;
}

std::optional<std::string> rejoin_try_line(const Event& e) {
  if (e.kind == EventKind::connect_failed && e.reconnecting) {
    return "coop: rejoin try " + std::to_string(e.tries) + " failed: " + drop_cause(e) + " (" + drop_detail(e) +
           "; last packet " + std::to_string(e.link.quiet_ms) + " ms ago; path " + way_text(e.way) + ")";
  }
  if (e.kind == EventKind::reconnected) {
    return "coop: rejoin try " + std::to_string(e.tries) + " got back in";
  }
  return std::nullopt;
}

std::string link_left_line(std::uint32_t up_ms, const std::string& way) {
  return "coop: link ended: left (this game stopped co-op: Leave, another Host or Join, or its exit; up " +
         seconds(up_ms) + " s; path " + way_text(way) + ")";
}

std::optional<std::string> LinkEndLoop::note(const std::string& cause, std::uint64_t now_ms) {
  if (cause.empty()) return std::nullopt;
  const auto old = [&](const auto& end) { return now_ms - std::min(now_ms, end.second) >= kLoopWindowMs; };
  while (!ends_.empty() && old(ends_.front())) ends_.pop_front();
  std::erase_if(warned_, old);
  ends_.emplace_back(cause, now_ms);
  const auto same = static_cast<std::size_t>(
      std::count_if(ends_.begin(), ends_.end(), [&](const auto& end) { return end.first == cause; }));
  if (same < kLoopEnds) return std::nullopt;
  if (std::any_of(warned_.begin(), warned_.end(), [&](const auto& w) { return w.first == cause; })) {
    return std::nullopt;
  }
  warned_.emplace_back(cause, now_ms);
  return "coop: link keeps ending: " + cause + ", " + std::to_string(same) + " times in " +
         std::to_string(kLoopWindowMs / 60000) + " min (the lines 'coop: link ended:' above say more)";
}

std::optional<LinkLoopRule::Loop> LinkLoopRule::note(std::uint32_t heard_ms, std::uint64_t now_ms) {
  std::lock_guard lock(mutex_);
  if (heard_ms >= kSteadyMs) {
    drops_.clear();
    return std::nullopt;
  }
  while (!drops_.empty() && now_ms - std::min(now_ms, drops_.front()) >= kWindowMs) drops_.pop_front();
  drops_.push_back(now_ms);
  if (drops_.size() < kDrops) return std::nullopt;
  const Loop loop{static_cast<std::uint32_t>(drops_.size()),
                  static_cast<std::uint32_t>(now_ms - std::min(now_ms, drops_.front()))};
  drops_.clear();
  return loop;
}

void LinkLoopRule::reset() {
  std::lock_guard lock(mutex_);
  drops_.clear();
}

std::string link_loop_text(const Event& e) { return std::string(kLinkLoopSays) + " (" + drop_cause(e) + ")"; }

std::string link_loop_line(const Event& e) {
  return "coop: link loop: stopped after " + std::to_string(e.tries) + " drops in " + seconds(e.loop_ms) + " s (" +
         drop_cause(e) + ")";
}

}  // namespace coop::net
