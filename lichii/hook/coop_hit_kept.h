// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// guest-stun-3 (lane 12-23: a guest's hits on Barinade read as "types 0, no attacker"): our game's own hits, kept for the
// walk. The game clears a hit's record soon after its Life step took it (CoopHitReplay::Emptied) and the walk looks every
// second frame: it often found the emptied record, and the hit was lost (no Link or shot of ours its attacker). The
// LIFE_STEP hook sees every step with the record still whole, so it keeps the hit here until the walk has it. Pure: no
// game reads.

#include <cstdint>
#include <mutex>
#include <optional>
#include <unordered_map>

#include "coop_hit_replay.h"

namespace CoopHitReplay {

struct KeptHit {
    Record record{};             // as the walk reads it: no attacker, id or present flag (words 0 to 3 are 0)
    std::uint64_t attacker = 0;  // ResolveLifeAttacker at that step
    std::uint64_t named = 0;     // NamedLifeAttacker at that step (an arrow going away)
};

class KeptHits {
public:
    static constexpr std::uint64_t kKeepMs = 500;

    // Game thread, every Life step. `copy`: the step's copy now; `replay`: this step took a replay of ours;
    // `who(hit)` fills the attackers, asked only for a new hit.
    template <typename Who>
    void Note(std::uint64_t life, const TakenCopy& copy, bool replay, std::uint64_t now_ms, Who&& who) {
        const std::uint64_t print = Fingerprint(copy);
        std::lock_guard lock(mutex_);
        const auto [it, fresh] = lives_.try_emplace(life);
        Life& l = it->second;
        if (!fresh && l.print == print) {
            return;
        }
        l.print = print;
        if (Emptied(copy)) {
            l.walked = kNoPrint;  // the same hit once more is a new one
            return;
        }
        if (fresh || replay || l.walked == print) {
            return;  // (first sight: an old take)
        }
        KeptHit hit;
        for (std::size_t i = 0; i < kTakenWords; ++i) {
            hit.record[kRecKind + i] = copy[i];
        }
        who(hit);
        l.hit = hit;
        l.hit_print = print;
        l.at_ms = now_ms;
    }

    // The walk read this take with its record whole: it is not given out again.
    void Walked(std::uint64_t life, std::uint64_t print) {
        std::lock_guard lock(mutex_);
        if (const auto it = lives_.find(life); it != lives_.end()) {
            it->second.walked = print;
            if (it->second.hit_print == print) {
                it->second.hit.reset();
            }
        }
    }

    // The walk came to an emptied record: the hit it missed (once); nullopt: none, the clearing itself was the change.
    std::optional<KeptHit> Take(std::uint64_t life, std::uint64_t now_ms) {
        std::lock_guard lock(mutex_);
        const auto it = lives_.find(life);
        if (it == lives_.end() || !it->second.hit) {
            return std::nullopt;
        }
        const KeptHit hit = *it->second.hit;
        it->second.hit.reset();
        return now_ms < it->second.at_ms + kKeepMs ? std::optional<KeptHit>(hit) : std::nullopt;
    }

    // A new scene.
    void Forget() {
        std::lock_guard lock(mutex_);
        lives_.clear();
    }

private:
    struct Life {
        std::uint64_t print = kNoPrint;   // the copy at its last step
        std::uint64_t walked = kNoPrint;  // the take the walk has
        std::optional<KeptHit> hit;
        std::uint64_t hit_print = kNoPrint;
        std::uint64_t at_ms = 0;
    };
    std::mutex mutex_;
    std::unordered_map<std::uint64_t, Life> lives_;
};

} // namespace CoopHitReplay
