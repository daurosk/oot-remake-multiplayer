// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the arena rows (coop_rogue_arena.h; design-rogue-field-arena F1).
#include "coop_rogue_arena.h"

#include <algorithm>
#include <cmath>

namespace CoopRogueArena {

const Row& RowOf(std::uint8_t id) { return id < kRows.size() ? kRows[id] : kRows[0]; }

std::optional<std::uint8_t> IdOf(std::string_view name) {
    for (std::size_t i = 0; i < kRows.size(); ++i) {
        if (kRows[i].name == name) return static_cast<std::uint8_t>(i);
    }
    return std::nullopt;
}

std::string_view SceneOf(const Row& row, bool adult) { return adult ? row.scene_adult : row.scene_child; }

bool InScene(const Row& row, std::string_view scene) { return scene == row.scene_child || scene == row.scene_adult; }

bool EdgeOn(bool run_on, bool in_arena, const Row& row, std::string_view scene, bool link) {
    return run_on && in_arena && row.Circle() && InScene(row, scene) && link;
}

float FromCentre(const Row& row, const Point& at) {
    return std::hypot(at[0] - row.centre_x, at[2] - row.centre_z);
}

Edge EdgeWatch::Step(const Row& row, const Point& at, std::uint64_t now_ms) {
    if (!row.Circle()) return Edge::none;
    const float d = FromCentre(row, at);
    if (d <= row.r_m) {
        past_since_ = 0;
        warned_ = false;
        return Edge::none;
    }
    const bool held = d > row.r_m + kPullPastM;
    if (!held) past_since_ = 0;
    if (held && past_since_ == 0) past_since_ = now_ms == 0 ? 1 : now_ms;
    if (d > row.r_m + kPullAtOnceM || (held && now_ms - past_since_ >= kPullHeldMs)) {
        past_since_ = 0;   // (a new walk out; a failed streak stays: Failed / Asked)
        warned_ = false;
        return Edge::pull;
    }
    if (!warned_) {
        warned_ = true;
        return Edge::warn;
    }
    return Edge::none;
}

bool EdgeWatch::Failed(std::uint64_t now_ms) {
    retry_at_ = now_ms + kPullRetryMs;
    const bool say = !fail_said_;
    fail_said_ = true;
    return say;
}

Point PullTarget(const Row& row, const std::deque<Point>& learned) {
    for (auto it = learned.rbegin(); it != learned.rend(); ++it) {
        if (FromCentre(row, *it) <= row.r_m - kPullInsideM) return *it;
    }
    return row.land;
}

bool ExitsClear(const Row& row, std::span<const Flat> exits) {
    if (!row.Circle()) return true;
    for (const Flat& e : exits) {
        if (std::hypot(e.x - row.centre_x, e.z - row.centre_z) < row.r_m + kExitPastM) return false;
    }
    return true;
}

bool RollIsRogue(bool run_on, std::uint8_t arena, std::string_view actor) {
    return run_on && RowOf(arena).Circle() && actor == "Enemy_Stalchild";
}

bool FieldReached(std::optional<std::uint32_t> arrive_entrance, std::optional<std::uint32_t> entered_first_adult) {
    return arrive_entrance.value_or(0) != 0 && entered_first_adult.value_or(0) != 1;
}

Share ShareOf(std::span<const std::uint8_t> roster, std::uint8_t self) {
    std::vector<std::uint8_t> sorted(roster.begin(), roster.end());
    std::sort(sorted.begin(), sorted.end());
    sorted.erase(std::unique(sorted.begin(), sorted.end()), sorted.end());
    if (sorted.empty()) return {0, 1};
    const auto n = static_cast<std::uint8_t>(std::min<std::size_t>(sorted.size(), 255));
    const auto it = std::find(sorted.begin(), sorted.end(), self);
    if (it == sorted.end()) return {n, n};
    return {static_cast<std::uint8_t>(it - sorted.begin()), n};
}

std::vector<std::uint64_t> AsleepWatch::Step(std::span<const Seen> seen, std::uint64_t now_ms) {
    std::vector<std::uint64_t> due;
    std::map<std::uint64_t, std::uint64_t> next;
    for (const Seen& s : seen) {
        if (!s.asleep) continue;
        const auto it = since_.find(s.key);
        const std::uint64_t since = it != since_.end() ? it->second : now_ms;
        if (Recycle(now_ms - since)) {
            due.push_back(s.key);   // (forgotten: a new sleep counts from 0)
            continue;
        }
        next[s.key] = since;
    }
    since_ = std::move(next);
    return due;
}

}  // namespace CoopRogueArena
