// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-rally-0151 P-C (header).
#include "coop_boss_rally.h"
#include <algorithm>
#include <utility>

namespace CoopBossRally {

std::uint8_t NextPick(std::span<const std::uint8_t> fit, std::uint8_t returner, std::uint32_t random) {
    return fit.empty() ? returner : fit[random % fit.size()];
}

bool HasRally(std::string_view boss) {
    return boss == "Enemy_DungeonBoss_PhantomGanon" || boss == "Enemy_DungeonBoss_Ganondorf";
}

void FirstPick::Ball(std::uint64_t boss) { state_[boss] = {}; }

std::optional<std::uint8_t> FirstPick::Of(std::uint64_t boss, std::span<const std::uint8_t> fit,
                                          std::optional<bool> attacking, std::uint32_t random) {
    State& s = state_[boss];
    const bool ended = s.attacked && attacking == false;
    if (attacking) {
        s.attacked = *attacking;
    }
    if (ended || !s.player || std::find(fit.begin(), fit.end(), *s.player) == fit.end()) {
        s.player = fit.empty() ? std::nullopt : std::optional(fit[random % fit.size()]);
    }
    return s.player;
}

void FirstPick::Keep(std::span<const std::uint64_t> bosses) {
    std::erase_if(state_, [bosses](const auto& e) {
        return std::find(bosses.begin(), bosses.end(), e.first) == bosses.end();
    });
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
