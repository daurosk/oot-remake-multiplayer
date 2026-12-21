// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-rally-0151 P-C (header).
#include "coop_boss_rally.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace CoopBossRally {

namespace {
float Distance(const coop::protocol::Vec3& a, const coop::protocol::Vec3& b) {
    float d2 = 0.0f;
    for (std::size_t i = 0; i < 3; ++i) {
        d2 += (a[i] - b[i]) * (a[i] - b[i]);
    }
    return std::sqrt(d2);
}
}  // namespace

std::uint8_t NextPick(const coop::protocol::Vec3& boss, std::span<const Fit> fit, std::uint8_t returner) {
    std::optional<std::uint8_t> best;
    float best_m = kPickM;
    for (const Fit& f : fit) {
        const float m = Distance(f.at, boss);
        if (f.player == returner || !std::isfinite(m) || m > kFarM || m > best_m) {
            continue;
        }
        if (!best || m < best_m || (m == best_m && f.player < *best)) {
            best = f.player;
            best_m = m;
        }
    }
    return best.value_or(returner);
}

bool Rally::Locked(const State& s, std::uint64_t now_ms) {
    return s.ball_ms != 0 && now_ms - s.ball_ms < kLockKeepMs;
}

void Rally::Balls(std::span<const std::string_view> makers, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    for (auto& entry : bosses_) {  // (only bosses Steer has seen: ours)
        const std::string_view name = entry.first;
        if (std::any_of(makers.begin(), makers.end(), [name](std::string_view m) { return name.starts_with(m); })) {
            entry.second.ball_ms = now_ms;
        }
    }
}

bool Rally::Returned(std::string_view boss, std::uint8_t player, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    bool any = false;
    for (auto& [name, s] : bosses_) {
        if (!std::string_view(name).starts_with(boss) || now_ms - s.steered_ms > kSteeredKeepMs) {
            continue;
        }
        s.ball_ms = now_ms;  // (the ball flies on: the lock holds through the parry)
        s.returner = player;
        any = true;
    }
    return any;
}

Rally::Frame Rally::See(std::string_view boss, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    auto it = bosses_.find(boss);
    if (it == bosses_.end()) {
        it = bosses_.emplace(std::string(boss), State{}).first;
    }
    State& s = it->second;
    s.steered_ms = now_ms;
    Frame f;
    f.locked = Locked(s, now_ms);
    if (!f.locked) {
        s.flying = false;
        s.returner.reset();
        return f;
    }
    if (!s.flying) {
        s.flying = true;
        s.leg_ms = now_ms;
        f.fresh = true;
    }
    f.target = s.target;
    f.returner = s.returner;
    f.leg_ms = s.leg_ms;
    return f;
}

void Rally::Aimed(std::string_view boss, std::uint8_t player, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    const auto it = bosses_.find(boss);
    if (it == bosses_.end()) {
        return;
    }
    State& s = it->second;
    s.target = player;
    if (s.flying && s.returner) {
        s.returner.reset();
        s.leg_ms = now_ms;
        if (picked_.size() < 16) {
            picked_.emplace_back(boss);
        }
    }
}

std::vector<std::string> Rally::TakePicked() {
    std::lock_guard lock(mutex_);
    return std::exchange(picked_, {});
}

std::optional<std::uint8_t> Rally::Target(std::string_view boss, std::uint64_t now_ms) const {
    std::lock_guard lock(mutex_);
    const auto it = bosses_.find(boss);
    if (it == bosses_.end() || !Locked(it->second, now_ms)) {
        return std::nullopt;
    }
    return it->second.target;
}

void Rally::Forget() {
    std::lock_guard lock(mutex_);
    bosses_.clear();
    picked_.clear();
}

Rally& TheRally() {
    static Rally rally;
    return rally;
}

}  // namespace CoopBossRally
