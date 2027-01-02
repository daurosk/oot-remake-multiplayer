// SPDX-License-Identifier: GPL-3.0-or-later
//
// Ganon's first half in a multiplayer fight (coop_ganon_arrows.h): what lays him down after a light arrow is the game's own
// light shock on his body. While several players' arrows are needed it is switched off there, by the bit his own AI has for
// that (CoopStatus::kSwitchedOff): the game's start check refuses it, and nothing else of him changes. The object walk says
// on which body, the game thread writes it, and only a bit we set is ever cleared.
#pragma once

#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "coop_puppet.h"
#include "coop_status.h"
#include "coop_stun_start.h"

namespace CoopGanonArrows {

class Shock {
public:
    // The body it is switched off on; 0: none (the next Run puts it back).
    void Want(std::uint64_t body) {
        std::lock_guard lock(mutex_);
        want_ = body;
    }

    // The game thread, each frame. `alive`: this actor is still there (a gone one is left alone).
    template <class Alive>
    std::vector<std::string> Run(CoopPuppet::Guest& guest, const Alive& alive) {
        std::lock_guard lock(mutex_);
        std::vector<std::string> lines;
        constexpr std::uint32_t kBit = 1u << CoopStunStart::kLightShock;
        if (ours_ != 0 && ours_ != want_) {
            const auto component = alive(ours_) ? CoopStatus::ComponentOf(guest, ours_) : std::nullopt;
            const bool put = component && guest.Fetch32(*component + CoopStatus::kSwitchedOff, 0, kBit, nullptr);
            lines.push_back(std::string("ganon: a light arrow works on him as in the game again (") +
                            (put ? "put back)" : "he is gone)"));
            ours_ = 0;
        }
        if (want_ == 0 || !alive(want_)) {
            return lines;
        }
        const auto component = CoopStatus::ComponentOf(guest, want_);
        std::uint32_t off = 0;
        if (!component || !guest.Read(*component + CoopStatus::kSwitchedOff, &off, sizeof off)) {
            if (!said_) lines.push_back("ganon: no Condition component: one light arrow lays him down, as in the game");
            said_ = true;
            return lines;
        }
        if ((off & kBit) != 0) {
            return lines;  // (ours already, or his own AI has it off now: then not ours to put back)
        }
        if (guest.Fetch32(*component + CoopStatus::kSwitchedOff, kBit, 0, nullptr)) {
            if (ours_ != want_) lines.push_back("ganon: light arrows are counted now, one alone does not lay him down");
            ours_ = want_;
        }
        return lines;
    }

private:
    std::mutex mutex_;
    std::uint64_t want_ = 0;
    std::uint64_t ours_ = 0;  // the body whose bit we set
    bool said_ = false;
};
inline Shock& TheShock() {
    static Shock s;
    return s;
}

}  // namespace CoopGanonArrows
