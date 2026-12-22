// SPDX-License-Identifier: GPL-3.0-or-later
// fix-client-disconnect-why-0152: one log line each time this game's link to the host's server ends, saying why
// ("coop: link ended: <cause> (<detail>; up <s> s; last packet <ms> ms ago; path <way>)"), one per failed automatic
// rejoin try ("coop: rejoin try <n> failed: ..."), and a warning when the same cause ends the link again and again
// (LinkEndLoop). Text only: the game logs it (lichii/hook/coop_hook.cpp Log), problem-report carries it.
#pragma once

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <utility>

#include "coop/net/client.hpp"

namespace coop::net {

// The short cause of an end (also the loop count's key): "timeout", "kicked", "host closed their game", ...
// Empty for an event that ends nothing (a refusal of the player's first join, any other kind).
std::string link_end_cause(const Event& event);

// The line for an end: disconnected, refused after a WELCOME or on the way back in. nullopt for any other event.
std::optional<std::string> link_end_line(const Event& event);

// The line for a failed automatic rejoin try (connect_failed after a WELCOME), and for the try that got back in
// (reconnected). nullopt for any other event (the player's own first join's tries are the join's).
std::optional<std::string> rejoin_try_line(const Event& event);

// The line for this game's own end of a connected link (Leave, another Host or Join, the game's exit).
std::string link_left_line(std::uint32_t up_ms, const std::string& way);

// "direct (LAN)", "relay", "steam": the way's name in a line (ClientConfig::first_way, or "Steam").
std::string way_text(const std::string& way);

// The same cause ending the link kLoopEnds times within kLoopWindowMs: one warning, then none for that cause until
// a window passes without it reaching the count again.
class LinkEndLoop {
 public:
  static constexpr std::size_t kLoopEnds = 3;
  static constexpr std::uint64_t kLoopWindowMs = 5 * 60 * 1000;
  // The warning line to log now, if this end makes a loop.
  std::optional<std::string> note(const std::string& cause, std::uint64_t now_ms);

 private:
  std::deque<std::pair<std::string, std::uint64_t>> ends_;
  std::deque<std::pair<std::string, std::uint64_t>> warned_;
};

}  // namespace coop::net
