// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the wave director (coop_rogue_director.h; design-rogue-hordes P1).
#include "coop_rogue_director.h"

#include "coop_rogue_elite.h"
#include "coop_rogue_spawn.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <utility>

namespace CoopRogueDirector {

namespace {

struct Shared {
    std::mutex mutex;
    RunView view;
    std::atomic<bool> on{false};
    std::vector<Kill> kills;
    std::uint32_t driven_run = 0;   // NoteDriven
    std::uint64_t driven_ms = 0;
};
Shared& TheShared() {
    static Shared shared;
    return shared;
}

std::string Short(std::uint8_t kind) {
    const CoopRogueWaves::KindRow* row = CoopRogueWaves::RowAt(kind);
    if (row == nullptr) {
        return "?";
    }
    constexpr std::string_view kPrefix = "Enemy_";
    return std::string(row->actor.substr(kPrefix.size()));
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

void NoteDriven(std::uint32_t run_id, std::uint64_t now_ms) {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    s.driven_run = run_id;
    s.driven_ms = now_ms;
}

std::optional<std::uint64_t> DrivenAt(std::uint32_t run_id) {
    Shared& s = TheShared();
    std::lock_guard lock(s.mutex);
    if (s.driven_ms == 0 || s.driven_run != run_id) {
        return std::nullopt;
    }
    return s.driven_ms;
}

std::optional<std::string> DriveWatch::Step(std::uint32_t run_id, std::uint16_t wave, std::uint64_t now_ms,
                                            std::optional<std::uint64_t> driven_ms) {
    if (run_id != run_id_ || since_ms_ == 0) {
        run_id_ = run_id;
        since_ms_ = now_ms;
        said_wave_ = 0;
    }
    if (driven_ms) {
        since_ms_ = std::max(since_ms_, *driven_ms);
    }
    if (now_ms < since_ms_ + kStaleMs || said_wave_ == wave) {
        return std::nullopt;
    }
    said_wave_ = wave;
    return "wave " + std::to_string(wave) + ": no enemies: the spawn step does not run (co-op off / no walk)";
}

std::uint16_t WaveAt(std::uint32_t elapsed_ms) {
    const std::uint64_t w = 1 + elapsed_ms / CoopRogueWaves::kWaveRules.wave_ms;
    return static_cast<std::uint16_t>(std::min<std::uint64_t>(w, 0xffff));
}

// build-trial-horde-5x-0144: the awake caps are the spawn code's own (one actor budget for the run and the dev command).
static_assert(kAwakeCap == CoopRogueSpawn::Spawner::kMostLive, "a sealed room's awake cap is the spawner's live cap");
static_assert(kAwakeCapField == CoopRogueSpawn::kMostLiveField, "the field's awake cap is the spawner's field cap");
static_assert(kOwnCap <= kTotalCap && kAwakeCapField <= kTotalCap, "no one game's cap is over the session's");
static_assert(OwnSamplesMost(kOwnCap) < CoopRogueSpawn::kServerSamplesPerS, "an owner stays under the server's rate");

Caps CapsFor(bool session, bool field) {
    const std::size_t awake = field ? kAwakeCapField : kAwakeCap;
    if (!session) {
        return {awake, awake, awake};
    }
    return {awake, kOwnCap, kTotalCap};
}

void Director::Start(std::uint32_t run_id, std::uint64_t seed, unsigned players) {
    const auto options = options_;  // (design-rogue-bosses B1: the run's plan options outlive the reset)
    const bool owner = owner_;
    *this = Director{};
    SetPlanOptions(options, owner);
    running_ = true;
    run_id_ = run_id;
    seed_ = seed;
    (void)players;   // (the first wave is planned by the first Tick with the players then)
}

void Director::Resume(std::uint32_t run_id, std::uint64_t seed, std::uint16_t wave, std::uint32_t made_index,
                      unsigned players) {
    const auto options = options_;
    const bool owner = owner_;
    *this = Director{};
    SetPlanOptions(options, owner);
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
    const auto plan = CoopRogueWaves::Plan(seed_, wave, players, options_);
    // design-rogue-bosses B1: the boss entries (the plan's first) are the run owner's; the rest share by their index
    // after them (the same shares as a wave with no boss: a guest's share never makes a boss).
    const std::size_t bosses = CoopRogueWaves::BossEntries(plan);
    WaveCount& c = waves_[wave];
    c.budget = CoopRogueWaves::Budget(wave, players);
    c.share = share;
    share_ = share;
    c.planned = 0;
    for (std::size_t i = 0; i < plan.size(); ++i) {
        if (i < bosses ? !owner_ : !CoopRogueArena::Mine(static_cast<std::uint32_t>(i - bosses), share)) {
            continue;   // (F2: another game's share; a boss: the run owner's)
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
    if (c.carried != 0) {
        line += " (+" + std::to_string(c.carried) + " carried made)";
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
    if (wave > wave_ || wave_ms_ == 0) {
        wave_ms_ = now_ms;
        wave_binds_ = 0;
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
    ++wave_binds_;
    if (it->second.wave == wave_) {
        ++made_index_;
    }
    // P2 (coop_rogue_elite.h): an elite or a champion says so once at its bind, with its tell (N4's key; a champion
    // has none).
    if (const std::uint8_t kind = it->second.kind; kind < CoopRogueWaves::kKinds.size()) {
        const bool champion = CoopRogueWaves::kKinds[kind].tier == CoopRogueWaves::Tier::champion;
        if (it->second.elite || champion) {
            const auto pct = CoopRogueElite::PercentsOf(it->second.wave, it->second.elite);
            const auto tell = CoopRogueElite::TellKey(CoopRogueWaves::kKinds[kind].actor);
            lines_.push_back(std::string("rogue: ") + (champion ? "champion " : "elite ") + Short(kind) + " of wave " +
                             std::to_string(it->second.wave) + " up: life " + std::to_string(pct.life) +
                             "% damage " + std::to_string(pct.damage) + "%, tell " +
                             (tell && !champion ? std::string(*tell) : std::string("none")));
        }
    }
    // design-rogue-bosses B1: a boss says so at its bind (the B-N lines follow it: coop_rogue_boss.h Watch).
    if (CoopRogueWaves::IsBossIndex(it->second.kind)) {
        const CoopRogueWaves::BossRow* boss = CoopRogueWaves::BossAt(it->second.kind);
        const bool pair = boss != nullptr && boss->pair;
        if (!pair || pair_up_.insert({it->second.wave, it->second.kind}).second) {
            const auto pct = CoopRogueElite::PercentsOf(it->second.wave, false);
            lines_.push_back("rogue: boss " + Short(it->second.kind) + " of wave " + std::to_string(it->second.wave) +
                             " up: life " + std::to_string(pct.life) + "% damage " + std::to_string(pct.damage) + "%" +
                             (pair ? " (a pair: one boss)" : ""));
        }
    }
    if (const auto c = waves_.find(it->second.wave); c != waves_.end()) {
        ++c->second.made;
    } else if (const auto now = waves_.find(wave_); now != waves_.end()) {
        ++now->second.carried;  // (build-trial-spots-0144 fix 6: an older wave's entry, its line said already)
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
    const CoopRogueWaves::KindRow* row = CoopRogueWaves::RowAt(e.kind);
    if (row == nullptr) {
        return std::nullopt;
    }
    Kill k{e.kind, e.elite, e.wave, CoopRogueWaves::XpOf(*row, e.elite, e.wave)};
    if (const CoopRogueWaves::BossRow* boss = CoopRogueWaves::IsBossIndex(e.kind) ? CoopRogueWaves::BossAt(e.kind)
                                                                                    : nullptr;
        boss != nullptr && boss->pair && ++pair_downs_[{e.wave, e.kind}] < 2) {
        k.xp = 0;  // (the pair is one boss: its xp at the second down; this down still reaches the wave clock)
        lines_.push_back("rogue: boss " + Short(e.kind) + " of wave " + std::to_string(e.wave) +
                         ": one of its pair down (its xp at the second)");
    }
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

bool Director::Recycle(std::uint64_t tag, unsigned most) {
    const auto it = asked_.find(tag);
    if (it == asked_.end() || !it->second.bound) {
        return false;
    }
    Entry e = it->second;
    asked_.erase(it);
    if (most != 0 && e.recycles >= most) {
        ++dropped_;
        lines_.push_back("rogue: kind " + Short(e.kind) + " of wave " + std::to_string(e.wave) + " lost " +
                         std::to_string(e.recycles + 1) + " times: dropped");
        return false;
    }
    ++e.recycles;
    e.bound = false;
    e.tries = 0;
    queue_.push_front(e);
    ++recycled_;
    // build-trial-counts-0144 (6a): the entry is back in the queue, so its bind is taken back: its next bind counts it
    // again ('made 13 of 8' was 8 binds + 5 re-binds of recycled ones), and a new host makes it again (made_index).
    if (const auto c = waves_.find(e.wave); c != waves_.end()) {
        ++c->second.recycled;
        if (c->second.made > 0) {
            --c->second.made;
        }
    }
    if (e.wave == wave_ && made_index_ > 0) {
        --made_index_;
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

bool Director::EliteOf(std::uint64_t tag) const {
    const auto it = asked_.find(tag);
    return it != asked_.end() && it->second.elite;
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

std::optional<BarrenWave> Director::Barren(std::uint64_t now_ms, const WaveFacts& facts) {
    if (facts.held) {
        barren_from_ms_ = now_ms;
        return std::nullopt;
    }
    const auto wave = waves_.find(wave_);
    if (!running_ || wave_ == 0 || barren_said_ == wave_ || wave_binds_ != 0 || wave == waves_.end() ||
        wave->second.planned == 0 || wave->second.made != 0 || now_ms < std::max(wave_ms_, barren_from_ms_) + kBarrenMs) {
        return std::nullopt;
    }
    barren_said_ = wave_;
    BarrenWave out;
    std::string why;
    out.notice = "The trial could not bring its enemies.";
    if (!facts.link) {
        why = "Link not read";
    } else if (facts.waiting != 0) {
        char at[64];
        std::snprintf(at, sizeof(at), "%.1f %.1f %.1f", static_cast<double>((*facts.link)[0]),
                      static_cast<double>((*facts.link)[1]), static_cast<double>((*facts.link)[2]));
        why = "no spot (" + std::to_string(facts.candidates) + " candidates, our Link at " + at +
              (facts.refusals.empty() ? std::string() : "; " + facts.refusals) + ")";
        out.notice = "No room for enemies here: move around.";
    } else if (facts.counts.slots_full) {
        why = "no free slot (the other games' enemies hold them all)";
        out.notice.clear();
    } else if (!queue_.empty() && !MayMake(facts.counts, facts.caps)) {
        const auto of = [](std::size_t n, std::size_t most) { return std::to_string(n) + "/" + std::to_string(most); };
        why = "cap awake " + of(facts.counts.awake, facts.caps.awake) + " own " + of(facts.counts.own, facts.caps.own) +
              " total " + of(facts.counts.total, facts.caps.total);
        if (facts.counts.own > facts.ours_alive) {
            why += " (own counts " + std::to_string(facts.counts.own) + ", ours alive " +
                   std::to_string(facts.ours_alive) + ", ids " + (facts.own_ids.empty() ? "none" : facts.own_ids) + ")";
        }
        out.notice.clear();
    } else {
        why = "asked, not made";
    }
    out.line = "rogue: wave " + std::to_string(wave_) + ": 0 of " + std::to_string(wave->second.planned) + " made: " + why;
    return out;
}

std::vector<std::string> Director::TakeLines() { return std::exchange(lines_, {}); }

}  // namespace CoopRogueDirector
