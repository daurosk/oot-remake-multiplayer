// SPDX-License-Identifier: GPL-3.0-or-later
// A listed game of another co-op version, in words a player can act on (player report 12-10, fix-join-rows-blocked):
// which release it runs, not just "Other version". Header only: the title's list, the pause tab's list, the games on
// this network and the relay's room cells all say it the same way.
#pragma once

#include <string>

#include "coop/net/how_to_update.hpp"

namespace CoopVersionNames {

// The last release of each past protocol (coop::protocol::kProtocolVersion at each tag), nullptr for one never
// released. A protocol bump adds the release that had the protocol before it (tests/hookshot/lan_test.cpp checks it).
inline const char* ReleaseOf(int protocol) {
    switch (protocol) {
    case 31: return "0.15.2";   // (31: test builds before 0.15.2, which ships 32: design-boss-copies-0152 P5, a boss's bones)
    case 30: return "0.15.2";   // (30: test builds before 0.15.2, which ships 31: design-enhanced-enemies-squadala-side-0153, the enemy files)
    case 29: return "0.15.2";   // (29: test builds before 0.15.2 too; 30: design-hv-open-options-0152 M1)
    case 28: return "0.15.1";   // (29: design-boss-rally-0151 P-D, start_in_ms)
    case 27: return "0.15.0";   // (0.15.1 ships 28: design-boss-copy-smooth-0151 P1)
    case 26: return "0.14.3";   // (0.15.0 ships 27: design-reset-fence-seq-0144)
    case 25: return "0.14.2";   // (0.14.2: the randomizer hotfix off 0.14.1, still 25; 0.14.3 ships 26)
    case 24: return "0.14.1";   // (22 to 24: test builds before 0.14.1, which ships 25)
    case 23: return "0.14.1";
    case 22: return "0.14.1";
    case 21: return "0.14.0";
    case 20: return "0.13.7";
    case 19: return "0.13.1";
    case 18: return "0.12.0";
    case 16: return "0.11.12";
    case 15: return "0.11.11";
    case 14: return "0.11.5";
    case 12: return "0.11.4";
    case 11: return "0.10.1";
    default: return nullptr;
    }
}

// A game's short value when its protocol is not ours: "Runs 0.13.7" (an older release, named), "Older version" (one
// too old to name), "Newer version" (a release after this kit's).
inline std::string Value(int protocol, int mine) {
    if (protocol > mine) return "Newer version";
    const char* r = ReleaseOf(protocol);
    return r != nullptr ? std::string("Runs ") + r : std::string("Older version");
}

// The same inside a row's brackets: "(runs 0.13.7)", "(newer version)".
inline std::string Cell(int protocol, int mine) {
    std::string v = Value(protocol, mine);
    if (!v.empty() && v[0] >= 'A' && v[0] <= 'Z') v[0] = static_cast<char>(v[0] - 'A' + 'a');
    return " (" + v + ")";
}

// Why it cannot be joined, and what to do (the row's help; "Not now." goes before it when it is pressed).
inline std::string Why(int protocol, int mine) {
    if (protocol > mine) return "This game runs a newer version of co-op. Update yours to join it: " +
                                std::string(coop::net::how_to_update()) + ".";
    const char* r = ReleaseOf(protocol);
    return r != nullptr ? std::string("This game runs co-op ") + r +
                              ", an older version. Its host needs to update before you can join."
                        : std::string("This game runs an older version of co-op. Its host needs to update before "
                                      "you can join.");
}

// The help of a full game.
inline constexpr const char* kFullWhy = "This game is full. Try again when someone leaves.";

}  // namespace CoopVersionNames
