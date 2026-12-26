// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// design-boss-copies-0152 P0: what the player who does not own a boss really sees, in numbers for the 10 s
// "boss copy anim" line (coop_objects.cpp). Before, the line counted every draw past the newest sample
// ("extrapolated"), a resting boss's too, so it said nothing about choppiness.
//   Steps: every place and turn put on one boss copy, one a game frame. A frame is judged against the other frames
//     of the same move, kWindowMs before and after it: choppy = a step over kJumpFactor x the even step, or a frame
//     that stands while the copy moved the same way just before and just after it. A rest, a start, a stop, a turn
//     back and a teleport (over kTeleportM) are not choppy.
//   Lead: how far the animation is ahead of the place it is shown at, when a play of the owner's is put on.
// Counters only: nothing is sent, nothing in play changes; solo has no copy, so none is made. Pure: tested in
// tests/lichii/boss_smooth_test.cpp.

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <optional>
#include <utility>

namespace CoopBossSmooth {

using Vec3 = std::array<float, 3>;
using Mat3 = std::array<float, 9>;  // rows of 3

inline constexpr double kWindowMs = 250.0;
inline constexpr double kBreakMs = 150.0;     // two puts further apart: not one move
inline constexpr float kTeleportM = 6.0f;     // as blend.hpp's kBlendMaxBossM: shown at once on purpose
inline constexpr float kJumpFactor = 1.5f;
inline constexpr float kStandFactor = 0.2f;   // under this much of the even step a frame stands
inline constexpr std::array<float, 2> kMovingRate{0.05f, 3.0f};  // metres, degrees a second: under it, at rest
inline constexpr std::array<float, 2> kStepSlack{0.01f, 0.5f};   // metres, degrees: never seen

struct Counts {
    std::size_t moving = 0;
    std::size_t resting = 0;
    std::size_t jumps = 0;
    std::size_t stands = 0;
    float worst = 0.0f;  // the biggest jump, x the even step
    std::size_t Choppy() const { return jumps + stands; }
    std::size_t ChoppyPercent() const {
        const std::size_t all = moving + resting;
        return all != 0 ? (100 * Choppy() + all - 1) / all : 0;  // (rounded up: 0 is none at all)
    }
};

// The turn from `a` to `b`: its axis times its degrees.
inline Vec3 TurnOf(const Mat3& a, const Mat3& b) {
    Mat3 r{};  // b * transpose(a)
    for (std::size_t i = 0; i < 3; ++i) {
        for (std::size_t j = 0; j < 3; ++j) {
            for (std::size_t k = 0; k < 3; ++k) {
                r[3 * i + j] += b[3 * i + k] * a[3 * j + k];
            }
        }
    }
    const Vec3 axis{r[7] - r[5], r[2] - r[6], r[3] - r[1]};  // 2 sin(angle) times the axis
    const float twice_sin = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    const float degrees = std::atan2(twice_sin, r[0] + r[4] + r[8] - 1.0f) * 57.29578f;
    if (!(twice_sin > 1e-6f) || !std::isfinite(degrees)) {
        return {};  // none (or exactly half a turn: no axis to tell)
    }
    return {axis[0] / twice_sin * degrees, axis[1] / twice_sin * degrees, axis[2] / twice_sin * degrees};
}

class Steps {
public:
    // The copy is put at `at` (`turn`: unset when its own is kept) in the game frame at `now_ms`.
    void Put(const Vec3& at, const std::optional<Mat3>& turn, double now_ms) {
        if (have_ && now_ms <= last_ms_) {
            return;  // (the same frame)
        }
        Frame f;
        f.ms = now_ms;
        bool joined = have_ && now_ms - last_ms_ <= kBreakMs;
        if (joined) {
            f.dt_ms = now_ms - last_ms_;
            for (std::size_t i = 0; i < 3; ++i) {
                f.step[0][i] = at[i] - at_[i];
            }
            if (turn && turn_) {
                f.step[1] = TurnOf(*turn_, *turn);
            }
            joined = Length(f.step[0]) <= kTeleportM;  // (not a number: not joined either)
        }
        have_ = true;
        last_ms_ = now_ms;
        at_ = at;
        turn_ = turn;
        if (!joined) {
            Flush();
            return;
        }
        for (std::size_t c = 0; c < 2; ++c) {
            f.size[c] = Length(f.step[c]);
        }
        frames_.push_back(f);
        while (judged_ < frames_.size() && frames_.back().ms - frames_[judged_].ms > kWindowMs) {
            Judge(judged_++);
        }
        while (judged_ > 0 && frames_[judged_].ms - frames_.front().ms > kWindowMs) {
            frames_.pop_front();
            --judged_;
        }
    }
    // The frames judged since the last ask (the last kWindowMs come with the next).
    Counts Take() { return std::exchange(counts_, {}); }

private:
    struct Frame {
        double ms = 0.0;
        double dt_ms = 1.0;
        std::array<Vec3, 2> step{};     // place, turn
        std::array<float, 2> size{};
        float Rate(std::size_t c) const { return size[c] * 1000.0f / static_cast<float>(dt_ms); }
    };
    static float Length(const Vec3& v) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

    void Flush() {
        while (judged_ < frames_.size()) {
            Judge(judged_++);
        }
        frames_.clear();
        judged_ = 0;
    }

    void Judge(std::size_t at) {
        const Frame& f = frames_[at];
        bool moving = false;
        bool jump = false;
        bool stand = false;
        for (std::size_t c = 0; c < 2; ++c) {
            const float rate = f.Rate(c);
            moving = moving || rate > kMovingRate[c];
            float sum = 0.0f;  // the even step: the other moving frames' mean rate
            std::size_t n = 0;
            for (std::size_t i = 0; i < frames_.size(); ++i) {
                if (i != at && std::fabs(frames_[i].ms - f.ms) <= kWindowMs && frames_[i].Rate(c) > kMovingRate[c]) {
                    sum += frames_[i].Rate(c);
                    ++n;
                }
            }
            if (n < 2) {
                continue;  // no move around it
            }
            const float even = sum / static_cast<float>(n);
            const float even_step = even * static_cast<float>(f.dt_ms) / 1000.0f;
            if (f.size[c] > kJumpFactor * even_step + kStepSlack[c]) {
                jump = true;
                counts_.worst = std::max(counts_.worst, f.size[c] / even_step);
            } else if (rate < kStandFactor * even) {
                const Frame* before = nullptr;
                const Frame* after = nullptr;
                for (std::size_t i = at; i-- > 0 && !before && f.ms - frames_[i].ms <= kWindowMs;) {
                    before = frames_[i].Rate(c) >= 0.5f * even ? &frames_[i] : nullptr;
                }
                for (std::size_t i = at + 1; i < frames_.size() && !after && frames_[i].ms - f.ms <= kWindowMs; ++i) {
                    after = frames_[i].Rate(c) >= 0.5f * even ? &frames_[i] : nullptr;
                }
                if (before && after) {  // (turned back between the two: its own end point, not a hitch)
                    const Vec3& a = before->step[c];
                    const Vec3& b = after->step[c];
                    stand = stand || a[0] * b[0] + a[1] * b[1] + a[2] * b[2] > 0.0f;
                }
            }
        }
        ++(moving || stand ? counts_.moving : counts_.resting);
        counts_.jumps += jump ? 1 : 0;
        counts_.stands += stand && !jump ? 1 : 0;
    }

    bool have_ = false;
    double last_ms_ = 0.0;
    Vec3 at_{};
    std::optional<Mat3> turn_;
    std::deque<Frame> frames_;
    std::size_t judged_ = 0;  // frames_ before this one are judged, kept for their neighbours
    Counts counts_;
};

// The owner's plays put on a copy whose start its samples showed.
struct Lead {
    std::size_t n = 0;
    std::int64_t sum_us = 0;
    std::int64_t max_us = 0;       // the one furthest from 0
    std::size_t waited = 0;        // plays already kWaitedMs old in the first sample that told of them
    // `ahead_us`: the owner's time the play starts at less the time the copy's place is shown at, as it is put on.
    void Play(std::int64_t ahead_us, float waited_ms) {
        ++n;
        sum_us += ahead_us;
        if (std::llabs(ahead_us) > std::llabs(max_us)) {
            max_us = ahead_us;
        }
        waited += waited_ms > kWaitedMs ? 1 : 0;
    }
    std::int64_t AvgMs() const { return n != 0 ? sum_us / static_cast<std::int64_t>(n) / 1000 : 0; }
    static constexpr float kWaitedMs = 100.0f;
};

} // namespace CoopBossSmooth
