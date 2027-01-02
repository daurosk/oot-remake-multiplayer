// SPDX-License-Identifier: GPL-3.0-or-later
//
// Raid: both arms of Ganon's second half are to be broken together (docs/boss-multiplayer.md). In a multiplayer fight the
// first broken arm waits kWindowMs for the other one; else it heals partway (Table::Heal) and can be hit again. Every game
// runs this from its own blackboard and shows its own notices; only his owner's game heals. Alone: the game's own arms.
// Pure: tested in tests/lichii/ganon_arms_test.cpp.
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_ganon_parts.h"

namespace CoopGanonArms {

inline constexpr std::uint64_t kWindowMs = 20'000;
// The last hit on the other arm may still be on its way from another player's game.
inline constexpr std::uint64_t kGraceMs = 500;
// What a healed arm has of its full life.
inline constexpr unsigned kHealPct = 50;

class Pair {
public:
    struct Look {
        std::uint64_t actor = 0;
        bool arms = false;  // his arm phase (CoopGanonParts::kArmSequence), both lives read
        std::int32_t left = 0;
        std::int32_t right = 0;
        bool on = false;  // a multiplayer fight, and another player up
    };
    enum class Said : std::uint8_t { nothing, broke, healed, both };

    // One walk. Said::broke: the first arm (First()) broke now.
    Said See(const Look& look, std::uint64_t now_ms) {
        if (look.actor != actor_) {  // (another body: a retry)
            actor_ = look.actor;
            first_ = 0;
        }
        if (!look.arms) {  // (his arm phase ends only with both broken)
            return std::exchange(first_, 0) != 0 && look.on ? Said::both : Said::nothing;
        }
        const bool left = look.left <= 0;
        const bool right = look.right <= 0;
        if (left && right) {  // (both 0 with none broken first: not filled yet, or broken by one hit)
            return std::exchange(first_, 0) != 0 && look.on ? Said::both : Said::nothing;
        }
        if (!left && !right) {
            const std::uint32_t was = std::exchange(first_, 0);
            if (was == 0 || !look.on) return Said::nothing;
            lines_.push_back("His " + std::string(CoopGanonParts::NameOf(was)) + " healed! Break both arms together!");
            return Said::healed;
        }
        const std::uint32_t part = left ? CoopGanonParts::kLeftHand : CoopGanonParts::kRightHand;
        if (!look.on) {  // (alone for now: it stays broken, and a player who is back has the whole time again)
            first_ = part;
            since_ = now_ms;
            return Said::nothing;
        }
        if (first_ == part) return Said::nothing;
        first_ = part;
        since_ = now_ms;
        lines_.push_back(left ? "Left arm broken! Break the other one!" : "Right arm broken! Break the other one!");
        return Said::broke;
    }
    // The broken arm whose time is over; 0: none. His owner's game heals it; asked again each walk until it is whole.
    std::uint32_t Due(std::uint64_t now_ms) const {
        return first_ != 0 && now_ms >= since_ + kWindowMs + kGraceMs ? first_ : 0;
    }
    std::uint32_t First() const { return first_; }
    std::vector<std::string> TakeLines() { return std::exchange(lines_, {}); }

private:
    std::uint64_t actor_ = 0;
    std::uint32_t first_ = 0;
    std::uint64_t since_ = 0;
    std::vector<std::string> lines_;
};

struct Shared {
    std::mutex mutex;
    Pair pair;
};
inline Shared& TheArms() {
    static Shared shared;
    return shared;
}

}  // namespace CoopGanonArms
