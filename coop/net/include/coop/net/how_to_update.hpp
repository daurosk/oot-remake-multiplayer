// SPDX-License-Identifier: GPL-3.0-or-later
// How a player brings this kit to the newest release, in words for a message in the game
// (fix-refusal-text-in-game-0152). The kit's start file offers the update: Windows' in its window (play.ps1), Linux'
// only from a terminal (linux-longshot/scripts/start.sh), so the Linux words name the file and the terminal.
#pragma once

#include <string_view>

namespace coop::net {

#ifdef _WIN32
inline constexpr bool kOnLinux = false;
#else
inline constexpr bool kOnLinux = true;
#endif

constexpr std::string_view how_to_update(bool on_linux = kOnLinux) {
  return on_linux ? "close the game, start start-squadala.sh from a terminal and say yes to the update"
                  : "close the game, start Squadala again and say yes to the update";
}

}  // namespace coop::net
