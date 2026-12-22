// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// design-sync-smoothness-0152 P0: one "coop: smooth:" line beside each "coop: net: 30 s" line while joined
// (coop_hook.cpp LogNetLine), so every later smoothness phase cites a before and an after from a real game log:
//   coop: smooth: 30 s: clock moved N (max M ms, held H ms); copies draws D: run-on R %, starved S %,
//   blends B (max X m), jumps J (max Y m); first sample after seen N avg A max M ms (over 10 s L);
//   platforms writes W, glided G frames (max drift Z s)
// clock: the shared clock estimate (coop/net/clock_watch.hpp, design C1).
// copies: every copy place the enemy sharing draws (CoopObjects Place, all PoseWrites): run-on = drawn past its
//   newest sample (PoseWrite::past_newest), starved = that while it moves (PoseWrite::starved) (C3); blends = a
//   target jump taken up by an offset (P3, coop/presence/blend.hpp JumpBlend); jumps = a place drawn further from
//   the one drawn the frame before than its own speed x the frame time + kJumpSlackM (a hop or a snap: C3, C4).
// first sample: from our game first seeing a shared object (Sync::Tick makes its record) to its owner's first sample
//   (Sync::Apply), copies only, never one that was ours before (C6); over kFirstMaxUs it was asleep or nobody's
//   first: counted apart, not in avg/max.
// platforms: shared-clock words written in one go to follow the clock (a step to the eye), frames one was nudged
//   toward it instead (Write::glide, P4), and the largest drift either was fixing (C5).
// Counters only: nothing is sent and nothing in play changes. Solo: nothing is drawn or written, and no line is
// written (not joined). Pure but for the one instance: tested in tests/lichii/smooth_stats_test.cpp.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>

#include "coop/net/clock_watch.hpp"
#include "coop/protocol/messages.hpp"

namespace CoopSmoothStats {

// As P3's own slack (blend.hpp kJumpSlackM): a step this much over speed x time is a jump.
inline constexpr float kJumpSlackM = 0.05f;
// Two draws of one copy further apart than this are not two frames (it was away): no jump is judged.
inline constexpr std::uint64_t kNextFrameUs = 100'000;
inline constexpr std::uint64_t kFirstMaxUs = 10'000'000;
inline constexpr std::size_t kMaxTracked = 1024;  // copies remembered for the jump check (cleared past it)

struct Counts {
    std::uint64_t draws = 0;
    std::uint64_t run_on = 0;
    std::uint64_t starved = 0;
    std::uint64_t blends = 0;
    float blend_max_m = 0.0f;
    std::uint64_t jumps = 0;
    float jump_max_m = 0.0f;
    std::uint64_t firsts = 0;
    std::uint64_t first_sum_us = 0;
    std::uint64_t first_max_us = 0;
    std::uint64_t firsts_late = 0;  // over kFirstMaxUs
    std::uint64_t platform_writes = 0;
    std::uint64_t platform_glides = 0;
    float platform_drift_max_s = 0.0f;
};

class Stats {
public:
    // One copy place drawn at `now_us` (server time). `still`: held still on purpose (carried): no jump judged.
    void Draw(std::uint64_t address, const coop::protocol::Vec3& position,
              const std::optional<coop::protocol::Vec3>& velocity, bool run_on, bool starved, bool still,
              std::uint64_t now_us) {
        std::lock_guard lock(mutex_);
        ++counts_.draws;
        counts_.run_on += run_on ? 1 : 0;
        counts_.starved += starved ? 1 : 0;
        const float speed = Speed(velocity);
        if (last_.size() >= kMaxTracked && !last_.contains(address)) {
            last_.clear();
        }
        Last& l = last_[address];
        if (l.seen && !still && now_us > l.time_us && now_us - l.time_us <= kNextFrameUs) {
            float d2 = 0.0f;
            for (std::size_t i = 0; i < 3; ++i) {
                const float d = position[i] - l.position[i];
                d2 += d * d;
            }
            const float step = std::sqrt(d2);
            const float allowed =
                std::max(speed, l.speed) * (static_cast<float>(now_us - l.time_us) / 1e6f) + kJumpSlackM;
            if (std::isfinite(step) && step > allowed) {
                ++counts_.jumps;
                counts_.jump_max_m = std::max(counts_.jump_max_m, step);
            }
        }
        l = Last{true, position, speed, now_us};
    }
    // A target jump taken up by an offset (design P3), of `m` metres.
    void Blend(float m) {
        std::lock_guard lock(mutex_);
        ++counts_.blends;
        if (std::isfinite(m)) counts_.blend_max_m = std::max(counts_.blend_max_m, m);
    }
    // A copy's first owner sample `waited_us` after our game first saw it.
    void FirstSample(std::uint64_t waited_us) {
        std::lock_guard lock(mutex_);
        if (waited_us > kFirstMaxUs) {
            ++counts_.firsts_late;
            return;
        }
        ++counts_.firsts;
        counts_.first_sum_us += waited_us;
        counts_.first_max_us = std::max(counts_.first_max_us, waited_us);
    }
    // A shared-clock word written to follow the clock, `drift_s` seconds off: in one go, or one frame's nudge (glide).
    void PlatformWrite(float drift_s, bool glide) {
        std::lock_guard lock(mutex_);
        ++(glide ? counts_.platform_glides : counts_.platform_writes);
        if (std::isfinite(drift_s)) counts_.platform_drift_max_s = std::max(counts_.platform_drift_max_s, drift_s);
    }
    // What came since the last Take, and clears it (the copies' last places stay for the next jump check).
    Counts Take() {
        std::lock_guard lock(mutex_);
        const Counts out = counts_;
        counts_ = {};
        return out;
    }
    void Forget() {
        std::lock_guard lock(mutex_);
        counts_ = {};
        last_.clear();
    }

private:
    struct Last {
        bool seen = false;
        coop::protocol::Vec3 position{};
        float speed = 0.0f;
        std::uint64_t time_us = 0;
    };
    static float Speed(const std::optional<coop::protocol::Vec3>& v) {
        if (!v) return 0.0f;
        const float s = std::sqrt((*v)[0] * (*v)[0] + (*v)[1] * (*v)[1] + (*v)[2] * (*v)[2]);
        return std::isfinite(s) ? s : 0.0f;
    }
    std::mutex mutex_;
    Counts counts_;
    std::unordered_map<std::uint64_t, Last> last_;
};

inline Stats& Instance() {
    static Stats stats;
    return stats;
}

// The line after "coop: smooth: " for `ms` of play.
inline std::string Line(const Counts& c, const coop::net::ClockMoves& clock, std::uint64_t ms) {
    const auto pct = [&c](std::uint64_t n) {
        return c.draws != 0 ? 100.0 * static_cast<double>(n) / static_cast<double>(c.draws) : 0.0;
    };
    char text[512];
    std::snprintf(text, sizeof text,
                  "%llu s: clock moved %u (max %llu ms, held %llu ms); copies draws %llu: run-on %.1f %%, starved "
                  "%.1f %%, blends %llu (max %.2f m), jumps %llu (max %.2f m); first sample after seen %llu avg %llu "
                  "max %llu ms (over 10 s %llu); platforms writes %llu, glided %llu frames (max drift %.3f s)",
                  static_cast<unsigned long long>(ms / 1000), clock.moves,
                  static_cast<unsigned long long>(clock.max_move_us / 1000),
                  static_cast<unsigned long long>(clock.held_us / 1000), static_cast<unsigned long long>(c.draws),
                  pct(c.run_on), pct(c.starved), static_cast<unsigned long long>(c.blends),
                  static_cast<double>(c.blend_max_m), static_cast<unsigned long long>(c.jumps),
                  static_cast<double>(c.jump_max_m), static_cast<unsigned long long>(c.firsts),
                  static_cast<unsigned long long>(c.firsts != 0 ? c.first_sum_us / c.firsts / 1000 : 0),
                  static_cast<unsigned long long>(c.first_max_us / 1000),
                  static_cast<unsigned long long>(c.firsts_late), static_cast<unsigned long long>(c.platform_writes),
                  static_cast<unsigned long long>(c.platform_glides),
                  static_cast<double>(c.platform_drift_max_s));
    return text;
}

}  // namespace CoopSmoothStats
