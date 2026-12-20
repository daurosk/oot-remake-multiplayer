// SPDX-License-Identifier: GPL-3.0-or-later
//
// fix-title-stuck-quiet-0144: the always-on "actors made" count (CoopObjects::MadeLately). The share scan
// (Objects::Collect, every share_every_ in a session) lists the live actors; each address not in the last good scan is
// one actor made. A first scan, a gap, or another scene only SEEDS the list (a load is not hundreds of makes).
// Pure: no game reads, no allocation after warm-up (the two vectors keep their capacity).

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace CoopMadeDiff {

inline constexpr std::uint64_t kSeedGapMs = 500;   // a scan more than this after the last good one seeds

// How many addresses of `now` (sorted, unique) are not in `last` (sorted, unique); 0 when the scan seeds: no last
// scan (`first`), `gap_ms` > kSeedGapMs, or not `same_scene`.
inline int Made(std::span<const std::uint64_t> last, std::span<const std::uint64_t> now, std::uint64_t gap_ms,
                bool same_scene, bool first) {
    if (first || gap_ms > kSeedGapMs || !same_scene) return 0;
    int n = 0;
    std::size_t i = 0;
    for (const std::uint64_t a : now) {
        while (i < last.size() && last[i] < a) ++i;
        if (i == last.size() || last[i] != a) ++n;
    }
    return n;
}

// The scan to scan state: the last good scan's addresses and its time and scene.
class Tracker {
public:
    // A good scan at `now_ms` (steady), `same_scene`: the scene the last scan had. Returns the actors made.
    int Scan(std::span<const std::uint64_t> actors, std::uint64_t now_ms, bool same_scene) {
        now_.assign(actors.begin(), actors.end());
        std::sort(now_.begin(), now_.end());
        now_.erase(std::unique(now_.begin(), now_.end()), now_.end());
        const bool first = !have_;
        const std::uint64_t gap = now_ms >= last_ms_ ? now_ms - last_ms_ : ~std::uint64_t{0};
        const int n = Made(last_, now_, gap, same_scene, first);
        last_.swap(now_);
        last_ms_ = now_ms, have_ = true;
        return n;
    }
    void Reset() { last_.clear(), have_ = false, last_ms_ = 0; }

private:
    std::vector<std::uint64_t> last_, now_;
    std::uint64_t last_ms_ = 0;
    bool have_ = false;
};

}  // namespace CoopMadeDiff
