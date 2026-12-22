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

bool Rally::Done(const State& s, std::uint8_t player) {
    return std::find(s.done.begin(), s.done.end(), player) != s.done.end();
}

bool Rally::Waits(const State& s, std::uint64_t now_ms) {
    return s.final_volley && (s.done.empty() || now_ms <= s.counted_ms + kWaitForOthersMs);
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
        if (s.final_volley) {
            if (!Done(s, player)) {
                s.counted_ms = now_ms;  // (the same player again does not renew the wait)
            }
            s.done.push_back(player);
        }
        any = true;
    }
    return any;
}

void Rally::NotHeld(std::string_view boss, std::uint8_t player) {
    std::lock_guard lock(mutex_);
    const auto it = bosses_.find(boss);
    if (it == bosses_.end()) {
        return;
    }
    std::vector<std::uint8_t>& done = it->second.done;
    if (const auto one = std::find(done.begin(), done.end(), player); one != done.end()) {
        done.erase(one);  // (one ball's: another of theirs that was ended still counts)
    }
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

void Rally::Life(std::string_view boss, std::int32_t life, std::int32_t max) {
    std::lock_guard lock(mutex_);
    const auto it = bosses_.find(boss);
    if (it == bosses_.end()) {
        return;
    }
    State& s = it->second;
    s.final_volley = life > 0 && max > 0 && life * kFinalLifePart <= max;
    if (!s.final_volley) {
        s.done.clear();
    }
}

void Rally::Down(std::string_view boss) {
    std::lock_guard lock(mutex_);
    if (const auto it = bosses_.find(boss); it != bosses_.end()) {
        it->second.done.clear();
    }
}

std::vector<std::uint8_t> Rally::StillToReturn(std::string_view boss, std::span<const std::uint8_t> fit,
                                               std::uint64_t now_ms) const {
    std::vector<std::uint8_t> all(fit.begin(), fit.end());
    std::lock_guard lock(mutex_);
    const auto it = bosses_.find(boss);
    if (it == bosses_.end() || !Waits(it->second, now_ms)) {
        return all;
    }
    std::vector<std::uint8_t> left;
    for (const std::uint8_t player : all) {
        if (!Done(it->second, player)) {
            left.push_back(player);
        }
    }
    if (left.size() > 1) {
        std::erase(left, std::uint8_t{0});
    }
    return left.empty() ? all : left;
}

void Rally::Fit(std::string_view boss, std::vector<std::uint8_t> fit) {
    std::lock_guard lock(mutex_);
    if (const auto it = bosses_.find(boss); it != bosses_.end()) {
        it->second.fit = std::move(fit);
    }
}

bool Rally::Hold(std::string_view boss, std::uint8_t from, std::uint64_t now_ms) const {
    std::lock_guard lock(mutex_);
    return std::any_of(bosses_.begin(), bosses_.end(), [&](const auto& entry) {
        const State& s = entry.second;
        return std::string_view(entry.first).starts_with(boss) && now_ms - s.steered_ms <= kSteeredKeepMs &&
               Waits(s, now_ms) && std::any_of(s.fit.begin(), s.fit.end(), [&s, from](std::uint8_t player) {
                   return player != from && !Done(s, player);
               });
    });
}

std::optional<std::uint16_t> Rally::DoneMask(std::string_view boss, std::uint8_t self) const {
    std::lock_guard lock(mutex_);
    const auto it = bosses_.find(boss);
    std::uint16_t mask = 0;
    if (it != bosses_.end() && it->second.final_volley) {
        for (const std::uint8_t local : it->second.done) {
            const std::uint8_t player = local == 0 ? self : local;
            if (player >= 1 && player <= 16) {
                mask = static_cast<std::uint16_t>(mask | (1u << (player - 1)));
            }
        }
    }
    return mask == 0 ? std::nullopt : std::optional(mask);
}

void Rally::Handed(std::string_view boss, std::uint16_t mask, std::uint8_t self, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    auto it = bosses_.find(boss);
    if (it == bosses_.end()) {
        if (mask == 0) {
            return;
        }
        it = bosses_.emplace(std::string(boss), State{}).first;
    }
    std::vector<std::uint8_t> done;
    bool added = false;
    for (std::uint8_t player = 1; player <= 16; ++player) {
        if ((mask >> (player - 1)) & 1) {
            done.push_back(player == self ? std::uint8_t{0} : player);
            added = added || !Done(it->second, done.back());
        }
    }
    it->second.done = std::move(done);
    if (added) {
        it->second.counted_ms = now_ms;  // (said again on every sample: the wait goes on from the last new one)
    }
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
