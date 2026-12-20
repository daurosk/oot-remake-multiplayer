// SPDX-License-Identifier: MIT
// squadala-steam-link: a separate program, MIT-licensed (steam_link/LICENSE), not part of the GPL co-op code.
// --selftest: phase 0's check on two PCs. The first makes an invisible tagged lobby and echoes probes; the second
// enters it with the printed code and sends probes of 1100, 1200 and 1400 bytes through the relays, counting echoes.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "steam_port.hpp"

namespace sqsl {

struct SelftestConfig {
  std::string code;   // empty: be the first PC (make the lobby)
  std::uint64_t seconds = 120;
  std::function<void(const std::string&)> print;
  std::function<std::uint64_t()> now_ms;
  std::function<void()> wait;   // between rounds (sleep ~1 ms)
  std::function<std::string()> relay_state;   // optional
};

// 0: probes went both ways (the second PC) or the time ran out (the first PC); 1: failed.
int run_selftest(SteamPort& steam, const SelftestConfig& config);

constexpr int kSelftestChannel = 2;
constexpr const char* kSelftestTag = "squadala_selftest";

}  // namespace sqsl
