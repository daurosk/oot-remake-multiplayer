// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the wave director (coop_rogue_director.h; design-rogue-hordes P1).
#include "coop_rogue_director.h"

#include <algorithm>
#include <atomic>
#include <mutex>
#include <utility>

namespace CoopRogueDirector {

namespace {

struct Shared {
    std::mutex mutex;
    RunView view;
    std::atomic<bool> on{false};
    std::vector<Kill> kills;
};
Shared& TheShared() {
    static Shared shared;
    return shared;
}

std::string Short(std::uint8_t kind) {
    if (kind >= CoopRogueWaves::kKinds.size()) {
        return "?";
    }
    constexpr std::string_view kPrefix = "Enemy_";
    return std::string(CoopRogueWaves::kKinds[kind].actor.substr(kPrefix.size()));
}

}  // namespace

void Publish(const RunView& view) {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    s.view = view;
    s.on.store(view.on, std::memory_order_release);
}

RunView Current() {
    Shared& s = TheShared();
    if (!s.on.load(std::memory_order_acquire)) {
        return {};
    }
    std::lock_guard lock(s.mutex);
    return s.view;
}

bool RunOn() { return TheShared().on.load(std::memory_order_acquire); }

void PostKill(const Kill& kill) {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    s.kills.push_back(kill);
}

std::vector<Kill> TakeKills() {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    return std::exchange(s.kills, {});
}

void DropKills() {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    s.kills.clear();
}

std::uint16_t WaveAt(std::uint32_t elapsed_ms) {
    const std::uint64_t w = 1 + elapsed_ms / CoopRogueWaves::kWaveRules.wave_ms;
    return static_cast<std::uint16_t>(std::min<std::uint64_t>(w, 0xffff));
}

Caps CapsFor(bool session) {
    if (!session) {
        return {kAwakeCap, kAwakeCap, kAwakeCap};
    }
    return {kAwakeCap, kOwnCap, kTotalCap};
}

void Director::Start(std::uint32_t run_id, std::uint64_t seed, unsigned players) {
    *this = Director{};
    running_ = true;
    run_id_ = run_id;
    seed_ = seed;
    (void)players;   // (the first wave is planned by the first Tick with the players then)
}

void Director::Resume(std::uint32_t run_id, std::uint64_t seed, std::uint16_t wave, std::uint32_t made_index,
                      unsigned players) {
    *this = Director{};
    running_ = true;
    run_id_ = run_id;
    seed_ = seed;
    if (wave >= 1) {
        PlanWave(wave, players, made_index);
        made_index_ = std::min<std::uint32_t>(made_index, waves_[wave].planned);
        waves_[wave].made = made_index_;
        lines_.push_back("rogue: host change: wave " + std::to_string(wave) + " goes on from made_index " +
                         std::to_string(made_index_) + ", " + std::to_string(queue_.size()) + " to make");
    }
}

std::uint8_t DayKind(std::uint8_t kind, std::uint16_t wave) {
    const auto& kinds = CoopRogueWaves::kKinds;
    if (kind >= kinds.size()) {
        return kind;
    }
    for (std::size_t step = 1; step < kinds.size(); ++step) {
        const std::size_t i = (kind + step) % kinds.size();
        const CoopRogueWaves::KindRow& k = kinds[i];
        if (k.cost == kinds[kind].cost && k.phase == 1 && k.first_wave <= std::max<std::uint16_t>(wave, 1) &&
            !CoopRogueArena::NightOnly(k.actor)) {
            return static_cast<std::uint8_t>(i);
        }
    }
    return kind;
}

void Director::PlanWave(std::uint16_t wave, unsigned players, std::uint32_t skip, CoopRogueArena::Share share) {
    const auto plan = CoopRogueWaves::Plan(seed_, wave, players);
    WaveCount& c = waves_[wave];
    c.budget = CoopRogueWaves::Budget(wave, players);
    c.share = share;
    share_ = share;
    c.planned = 0;
    for (std::size_t i = 0; i < plan.size(); ++i) {
        if (!CoopRogueArena::Mine(static_cast<std::uint32_t>(i), share)) {
            continue;   // (F2: another game's share)
        }
        ++c.planned;
        if (i >= skip) {
            queue_.push_back(Entry{plan[i].kind, plan[i].elite, wave, 0, false});
        }
    }
    wave_ = wave;
    made_index_ = 0;
}

void Director::SayWave(std::uint16_t wave) {
    const auto it = waves_.find(wave);
    if (it == waves_.end()) {
        return;
    }
    const WaveCount& c = it->second;
    std::string line = "rogue: wave " + std::to_string(wave) + " budget " + std::to_string(c.budget) + " made " +
                       std::to_string(c.made) + " of " + std::to_string(c.planned);
    if (c.share.n != 1 || c.share.rank != 0) {
        line += " (share " + std::to_string(c.share.rank) + " of " + std::to_string(c.share.n) + ")";
    }
    if (c.recycled != 0) {
        line += ", recycled " + std::to_string(c.recycled);
    }
    if (c.swapped != 0) {
        line += ", night kinds swapped " + std::to_string(c.swapped);
    }
    lines_.push_back(std::move(line));
    waves_.erase(it);
}

std::vector<Ask> Director::Tick(std::uint64_t now_ms, std::uint16_t wave, unsigned players, const Counts& live,
                                const Caps& caps, CoopRogueArena::Share share, bool swap_night) {
    std::vector<Ask> asks;
    if (!running_ || wave == 0) {
        return asks;
    }
    if (wave > wave_) {
        const std::uint16_t was = wave_;
        if (was != 0) {
            SayWave(was);
        }
        // Carried in front: the last wave's unasked entries only (one wave's worth); older ones dropped.
        std::size_t drop = 0;
        std::deque<Entry> keep;
        for (Entry& e : queue_) {
            if (e.wave + 1 >= wave) {
                keep.push_back(e);
            } else {
                ++drop;
            }
        }
        if (drop != 0) {
            dropped_ += static_cast<std::uint32_t>(drop);
            lines_.push_back("rogue: wave " + std::to_string(wave) + ": dropped " + std::to_string(drop) +
                             " unmade from older waves");
        }
        queue_ = std::move(keep);
        PlanWave(wave, players, 0, share);
    }
    if (pulsed_ && now_ms - pulse_ms_ < CoopRogueWaves::kWaveRules.pulse_ms) {
        return asks;
    }
    pulsed_ = true;
    pulse_ms_ = now_ms;
    Counts n = live;
    while (asks.size() < CoopRogueWaves::kWaveRules.per_pulse && !queue_.empty() && MayMake(n, caps)) {
        Entry e = queue_.front();
        queue_.pop_front();
        if (swap_night && e.kind < CoopRogueWaves::kKinds.size() &&
            CoopRogueArena::NightOnly(CoopRogueWaves::kKinds[e.kind].actor)) {
            if (const std::uint8_t day = DayKind(e.kind, e.wave); day != e.kind) {
                e.kind = day;   // (counted as the kind it is made as)
                if (const auto c = waves_.find(e.wave); c != waves_.end()) {
                    ++c->second.swapped;
                }
            }
        }
        const std::uint64_t tag = next_tag_++;
        asks.push_back(Ask{tag, e.kind, e.elite, e.wave});
        asked_[tag] = e;
        ++n.awake;
        ++n.own;
        ++n.total;
    }
    return asks;
}

void Director::Bound(std::uint64_t tag) {
    const auto it = asked_.find(tag);
    if (it == asked_.end() || it->second.bound) {
        return;
    }
    it->second.bound = true;
    if (it->second.wave == wave_) {
        ++made_index_;
    }
    if (const auto c = waves_.find(it->second.wave); c != waves_.end()) {
        ++c->second.made;
    }
}

void Director::GaveUp(std::uint64_t tag) {
    const auto it = asked_.find(tag);
    if (it == asked_.end() || it->second.bound) {
        return;
    }
    Entry e = it->second;
    asked_.erase(it);
    if (e.tries < kRetries) {
        ++e.tries;
        queue_.push_front(e);
        return;
    }
    ++dropped_;
    lines_.push_back("rogue: kind " + Short(e.kind) + " of wave " + std::to_string(e.wave) + " given up " +
                     std::to_string(e.tries + 1) + " times: dropped");
}

std::optional<Kill> Director::KillOf(const Entry& e) {
    if (e.kind >= CoopRogueWaves::kKinds.size()) {
        return std::nullopt;
    }
    Kill k{e.kind, e.elite, e.wave, CoopRogueWaves::XpOf(CoopRogueWaves::kKinds[e.kind], e.elite)};
    ++kills_;
    xp_ += k.xp;
    return k;
}

std::optional<Kill> Director::Died(std::uint64_t tag) {
    const auto it = asked_.find(tag);
    if (it == asked_.end() || !it->second.bound || !counted_.insert(tag).second) {
        return std::nullopt;
    }
    const Entry e = it->second;
    asked_.erase(it);
    return KillOf(e);
}

bool Director::Recycle(std::uint64_t tag) {
    const auto it = asked_.find(tag);
    if (it == asked_.end() || !it->second.bound) {
        return false;
    }
    Entry e = it->second;
    asked_.erase(it);
    e.bound = false;
    e.tries = 0;
    queue_.push_front(e);
    ++recycled_;
    if (const auto c = waves_.find(e.wave); c != waves_.end()) {
        ++c->second.recycled;
    }
    return true;
}

std::optional<Kill> Director::DiedKey(std::uint64_t key, std::uint8_t kind, bool elite, std::uint16_t wave) {
    constexpr std::uint64_t kKeyBit = std::uint64_t{1} << 63;
    if (!running_ || !counted_.insert(key | kKeyBit).second) {
        return std::nullopt;
    }
    return KillOf(Entry{kind, elite, wave, 0, true});
}

std::optional<std::uint16_t> Director::WaveOf(std::uint64_t tag) const {
    const auto it = asked_.find(tag);
    if (it == asked_.end()) {
        return std::nullopt;
    }
    return it->second.wave;
}

void Director::End() {
    if (!running_) {
        return;
    }
    if (wave_ != 0) {
        SayWave(wave_);
    }
    lines_.push_back("rogue: run " + std::to_string(run_id_) + " director end: wave " + std::to_string(wave_) +
                     ", kills " + std::to_string(kills_) + ", xp " + std::to_string(xp_) + ", unmade " +
                     std::to_string(queue_.size()) + ", dropped " + std::to_string(dropped_) + ", recycled " +
                     std::to_string(recycled_));
    std::vector<std::string> lines = std::move(lines_);
    *this = Director{};
    lines_ = std::move(lines);
}

std::vector<std::string> Director::TakeLines() { return std::exchange(lines_, {}); }

}  // namespace CoopRogueDirector
