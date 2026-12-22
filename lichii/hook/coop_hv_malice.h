// SPDX-License-Identifier: GPL-3.0-or-later
// Heroes vs Villains, the Malice meter (docs/heroes-villains.md "Malice"; design-hv-open-options-0152 M1): what the
// server last said of ours (MALICE_STATE) and the chat lines it makes. Pure: coop_heroes_villains_game.cpp keeps one
// under its mutex. Test: tests/lichii/hv_malice_test.cpp.
#pragma once

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/heroes_villains.hpp"
#include "coop_hv_possess.h"

namespace CoopHvMalice {

namespace proto = coop::protocol;

// "/malice" and "/raise" (case, and spaces around them, as the other commands; "/malicex" is not ours).
inline constexpr std::string_view kMaliceWord = "/malice";
inline constexpr std::string_view kRaiseWord = "/raise";
inline bool IsCommand(std::string_view text, std::string_view word = kMaliceWord) {
    const auto space = [](char c) { return std::isspace(static_cast<unsigned char>(c)) != 0; };
    while (!text.empty() && space(text.front())) text.remove_prefix(1);
    if (text.size() < word.size() || (text.size() > word.size() && !space(text[word.size()]))) return false;
    for (std::size_t i = 0; i < word.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(text[i])) != word[i]) return false;
    }
    return true;
}

inline std::string MeterLine(std::uint16_t points) {
    const int raises = points / proto::kHvMaliceRaise;
    return "Malice: " + std::to_string(raises) + (raises == 1 ? " raise" : " raises");
}

inline std::string RefusedLine(proto::PossessReason why) {
    const char* text = why == proto::PossessReason::mode_off ? "Malice spawns are off"
                       : why == proto::PossessReason::taken  ? "you are in an enemy"
                                                             : CoopHvPossess::ReasonText(why);
    return std::string("No raise: ") + text;
}

class Meter {
public:
    void Reset() { points_.reset(); }
    // MALICE_STATE: the line for our chat (none: another player's). The server sends one with ask 0 only when there is
    // something to say (a new meter, another number of raises); an allowed ask's shows what is left.
    std::optional<std::string> On(const proto::MaliceState& m, std::uint8_t self) {
        if (self == 0 || m.player_number != self) return std::nullopt;
        points_ = m.points;
        return m.reason == proto::PossessReason::none ? MeterLine(m.points) : RefusedLine(m.reason);
    }
    // The answer to /malice.
    std::string Line(const proto::HvSettings& hv, bool villain) const {
        if (!hv.on) return "Malice: Heroes vs Villains is off";
        if (!hv.malice) return "Malice: the host has Malice spawns off";
        if (!villain) return "Malice: only a Villain has it";
        return points_ ? MeterLine(*points_) : "Malice: nothing heard from the server yet";
    }

private:
    std::optional<std::uint16_t> points_;
};

}  // namespace CoopHvMalice
