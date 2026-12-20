// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, design-rogue-bosses B0 (coop_rogue_boss.h).
#include "coop_rogue_boss.h"

#include <algorithm>

#include "coop/protocol/spawn_guard.hpp"
#include "coop_boss_watch.h"

namespace CoopRogueBoss {

bool IsTrialBoss(std::string_view actor) { return coop::protocol::spawn_guard::IsTrialBoss(actor); }

void Registry::Publish(std::vector<Live> bosses) {
    std::lock_guard lock(mutex_);
    bosses_ = std::move(bosses);
    any_.store(!bosses_.empty(), std::memory_order_release);
}

void Registry::Say(const std::string& actor, std::string_view setting, std::string_view why) {
    const std::string tag = actor + "/" + std::string(setting);
    std::uint32_t& n = said_[tag];
    if ((++n <= 3 || n % 100 == 0) && lines_.size() < 64) {
        lines_.push_back("rogue: boss " + actor + " request '" + std::string(setting) + "' refused (" +
                         std::string(why) + ", " + std::to_string(n) + "x)");
    }
}

std::optional<std::string> Registry::Refuses(std::span<const Starter> starters, std::string_view setting) {
    if (!Any()) return std::nullopt;
    std::lock_guard lock(mutex_);
    for (const Live& b : bosses_) {
        for (const Starter& s : starters) {
            if (s.unit != 0 && s.unit == b.unit && s.id == b.id && s.id != 0xffffffffu) {
                Say(b.actor, setting, "its own ask");
                return b.actor;
            }
        }
    }
    for (const Live& b : bosses_) {
        if (CoopBossWatch::SceneOf(b.actor, setting)) {
            Say(b.actor, setting, "its kind's scene");
            return b.actor;
        }
    }
    return std::nullopt;
}

bool Registry::RefusesScene(std::string_view setting) const {
    if (!Any()) return false;
    std::lock_guard lock(mutex_);
    return std::any_of(bosses_.begin(), bosses_.end(),
                       [&](const Live& b) { return CoopBossWatch::SceneOf(b.actor, setting).has_value(); });
}

std::vector<std::string> Registry::TakeLines() {
    std::lock_guard lock(mutex_);
    return std::exchange(lines_, {});
}

void Registry::Clear() {
    std::lock_guard lock(mutex_);
    bosses_.clear();
    said_.clear();
    lines_.clear();
    any_.store(false, std::memory_order_release);
}

Registry& TheRegistry() {
    static Registry registry;
    return registry;
}

Watch::Out Watch::Step(const std::vector<Seen>& ours, const std::set<std::uint64_t>& walk, std::uint64_t now_ms) {
    Out out;
    for (const Seen& s : ours) {
        auto [it, fresh] = seen_.try_emplace(s.address);
        Entry& e = it->second;
        if (fresh || e.actor != s.actor) {
            e = Entry{s.actor, now_ms};
            out.lines.push_back("rogue: boss " + s.actor + " risen");
        }
        if (s.dead && e.dead_ms == 0) e.dead_ms = std::max<std::uint64_t>(now_ms, 1);
    }
    for (auto it = seen_.begin(); it != seen_.end();) {
        Entry& e = it->second;
        const bool here = walk.contains(it->first);
        const bool owned = std::any_of(ours.begin(), ours.end(), [&](const Seen& s) { return s.address == it->first; });
        if (!here) {
            if (e.deleted) {
                out.lines.push_back("rogue: boss " + e.actor + " died (deleted)");
            } else if (e.dead_ms != 0) {
                out.lines.push_back("rogue: boss " + e.actor + " died (self, " + std::to_string(now_ms - e.dead_ms) +
                                    " ms after life 0)");
            } else {
                out.lines.push_back("rogue: boss " + e.actor + " gone (left the walk alive)");
            }
            it = seen_.erase(it);
            continue;
        }
        if (!owned && e.dead_ms == 0) {
            it = seen_.erase(it);  // another owner now (the boss model's hand-over): its own game follows it
            continue;
        }
        if (e.dead_ms == 0 && !e.said_alive && now_ms - e.first_ms >= kAliveCheckMs) {
            e.said_alive = true;
            out.lines.push_back("rogue: boss " + e.actor + " alive after 60 s");
        }
        if (e.dead_ms != 0 && !e.deleted && now_ms - e.dead_ms >= kDeleteAfterMs) {
            e.deleted = true;
            out.remove.push_back(it->first);
            out.lines.push_back("rogue: boss " + e.actor + " still here 10 s after life 0: the delete request");
        }
        ++it;
    }
    return out;
}

}  // namespace CoopRogueBoss
