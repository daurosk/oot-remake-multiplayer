// SPDX-License-Identifier: GPL-3.0-or-later
// fix-phantom-ganon-rally-0152: a player's real-Player copy a boss aims at is not deleted under him.
//
// A boss's target slot 0 names an actor. When that copy was deleted (its player went down and was made again, gave up,
// left or lost the connection), slot 0 held nobody, the boss's own brain left its fight, and a slot filled again 3 s
// later did not bring it back: he hovered and never attacked again (two owner logs, 12-23). So the copy's delete waits
// while a boss still names it, the aim walk (CoopBoss::AimFrame) sees that it leaves and moves slot 0 to another player
// at once, and only then does it go. Bounded: kHoldMs, whatever the boss does.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <span>
#include <vector>

namespace CoopAimLeave {

inline constexpr std::uint64_t kHoldMs = 500;   // a delete waits this long at most
inline constexpr std::uint64_t kFreshMs = 200;  // older words (no boss read, no delete asked) count as none
inline constexpr std::uint64_t kAgainMs = 1000; // a delete asked this long after the last one is a new one

// Any thread.
class Leaving {
public:
    // The aim walk, each frame: the actors the steered bosses' slot 0 names (ours and copies).
    void Aimed(std::span<const std::uint64_t> actors, std::uint64_t now_ms) {
        std::lock_guard lock(mutex_);
        aimed_.assign(actors.begin(), actors.end());
        aimed_ms_ = now_ms;
        std::erase_if(asked_, [now_ms](const auto& a) { return now_ms - a.second.last_ms > kAgainMs; });
    }
    // The puppets: `actor` is about to be deleted. True: not yet, a boss names it (asked again next frame).
    bool Hold(std::uint64_t actor, std::uint64_t now_ms) {
        std::lock_guard lock(mutex_);
        if (actor == 0 || now_ms - aimed_ms_ > kFreshMs ||
            std::find(aimed_.begin(), aimed_.end(), actor) == aimed_.end()) {
            return false;
        }
        auto [it, fresh] = asked_.try_emplace(actor, Asked{now_ms, now_ms});
        if (!fresh && now_ms - it->second.last_ms > kAgainMs) {
            it->second.first_ms = now_ms;  // (another actor at that address)
        }
        it->second.last_ms = now_ms;
        return now_ms - it->second.first_ms < kHoldMs;
    }
    // The aim walk: `actor`'s delete waits: no boss goes at it.
    bool Leaves(std::uint64_t actor, std::uint64_t now_ms) const {
        std::lock_guard lock(mutex_);
        const auto it = asked_.find(actor);
        return it != asked_.end() && now_ms - it->second.last_ms <= kFreshMs;
    }

private:
    struct Asked {
        std::uint64_t first_ms = 0;
        std::uint64_t last_ms = 0;
    };
    mutable std::mutex mutex_;
    std::vector<std::uint64_t> aimed_;
    std::uint64_t aimed_ms_ = 0;
    std::map<std::uint64_t, Asked> asked_;
};

inline Leaving& TheLeaving() {
    static Leaving leaving;
    return leaving;
}

// The one clock of both sides.
inline std::uint64_t NowMs() {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                          std::chrono::steady_clock::now().time_since_epoch())
                                          .count());
}

}  // namespace CoopAimLeave
