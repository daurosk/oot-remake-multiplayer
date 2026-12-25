// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_enemy_forms_unlock.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <limits>
#include <mutex>
#include <string>
#include <utility>

namespace CoopEnemyFormsUnlock {

namespace {

const std::vector<Counter> kCounters = {
#include "coop_enemy_defeat_counters.inc"
};

const std::vector<Threshold> kThresholds = {
#include "coop_form_thresholds.inc"
};

struct Shared {
    std::mutex mutex;
    Book book;
    Credits credits;
    std::uint64_t next_read_ms = 0;
    // design-form-unlock-banner: the last baseline logged (kinds on, earned), so a long load logs it once.
    std::optional<std::pair<std::size_t, std::size_t>> said_baseline;
    // The last in-play Frame's rule (true: All open; the baseline line lists kinds on the way with it); none after a
    // frame with the forms off or no save (the next one takes it without a line).
    std::optional<bool> all;
    bool in_play = false;  // the last Frame had the forms on and a save in play
    bool save_in_play = false;  // the last Frame had a save in play, forms on or off
};

Shared& The() {
    static Shared s;
    return s;
}

std::string Count(const Progress& p) {
    return std::to_string(p.kills) + "/" + std::to_string(p.needed);
}

// "Enemy_Wolfos 8/8, Enemy_Moblin 4/4" (each kind with its kills/needed once read).
std::string Join(const std::vector<std::string>& kinds, const Book* book = nullptr) {
    std::string out;
    for (const auto& k : kinds) {
        out += (out.empty() ? "" : ", ") + k;
        if (const auto p = book ? book->ProgressOf(k) : std::nullopt) {
            out += " " + Count(*p);
        }
    }
    return out.empty() ? "none" : out;
}

}  // namespace

const std::vector<Counter>& Counters() {
    return kCounters;
}

const std::vector<Threshold>& Thresholds() {
    return kThresholds;
}

namespace {
std::atomic<bool> g_count_gate{false};
}  // namespace

void SetCountGate(bool on) {
    g_count_gate.store(on, std::memory_order_release);
}

bool CountGate() {
    return g_count_gate.load(std::memory_order_acquire);
}

bool SharedKill(std::string_view actor) {
    if (std::find(std::begin(kSharedKills), std::end(kSharedKills), actor) != std::end(kSharedKills)) {
        return CounterFor(actor).has_value();
    }
    if (!actor.starts_with("Enemy_DungeonBoss_") && !actor.starts_with("Enemy_MiddleBoss_")) {
        return false;
    }
    const auto c = CounterFor(actor);
    if (!c) {
        return false;
    }
    if (c->counter.starts_with("Enemy_DungeonBoss_")) {
        return true;  // (fix-seed-tracker-marks-0153: a dungeon's boss itself, not its eggs or baby Dodongos)
    }
    const auto it = std::lower_bound(kThresholds.begin(), kThresholds.end(), c->counter,
                                     [](const Threshold& t, std::string_view n) { return t.counter < n; });
    return it != kThresholds.end() && it->counter == c->counter && it->once && !it->endless;
}

bool SharedCounter(std::uint32_t hash) {
    return hash != 0 && std::any_of(kCounters.begin(), kCounters.end(), [hash](const Counter& c) {
        return c.hash == hash && SharedKill(c.actor);
    });
}

std::int32_t NeededFor(std::string_view kind) {
    const auto c = CounterFor(kind);
    if (!c) {
        return kNeededDefault;
    }
    const auto it = std::lower_bound(kThresholds.begin(), kThresholds.end(), c->counter,
                                     [](const Threshold& t, std::string_view n) { return t.counter < n; });
    if (it == kThresholds.end() || it->counter != c->counter) {
        return kNeededDefault;
    }
    return it->needed;
}

std::optional<Counter> CounterFor(std::string_view actor) {
    const auto it = std::lower_bound(kCounters.begin(), kCounters.end(), actor,
                                     [](const Counter& c, std::string_view a) { return c.actor < a; });
    if (it == kCounters.end() || it->actor != actor) {
        return std::nullopt;
    }
    return *it;
}

std::vector<Counter> CountersOf(std::string_view kind) {
    std::vector<Counter> out;
    const auto own = CounterFor(kind);
    if (!own) {
        return out;
    }
    out.push_back(*own);
    for (const Alias& a : kAliases) {
        if (a.kind != kind) {
            continue;
        }
        const auto c = CounterFor(a.actor);
        if (c && std::none_of(out.begin(), out.end(), [&](const Counter& o) { return o.hash == c->hash; })) {
            out.push_back(*c);  // (a counter already summed is never counted twice)
        }
    }
    return out;
}

bool IsCounter(std::uint32_t hash) {
    return hash != 0 &&
           std::any_of(kCounters.begin(), kCounters.end(), [hash](const Counter& c) { return c.hash == hash; });
}

bool Book::Read(const std::vector<std::string_view>& kinds, const ReadInt& read, bool all) {
    bool changed = false;
    std::vector<std::string> order;
    std::map<std::string, bool, std::less<>> now;
    for (const auto kind : kinds) {
        std::string k(kind);
        if (now.count(k) != 0) {
            continue;
        }
        bool on = all;  // (All open: every kind, counter or not)
        if (const auto counters = CountersOf(kind); !counters.empty()) {
            // (R-alias: the kind's own counter plus its aliases'; one failed read fails the whole sum, so a full queue
            // never shows a smaller count for a frame)
            std::optional<std::int32_t> n;
            if (read) {
                std::int64_t sum = 0;
                bool ok = true;
                for (const Counter& c : counters) {
                    const auto v = read(c.hash);
                    if (!v) {
                        ok = false;
                        break;
                    }
                    sum += *v;
                }
                if (ok) {
                    n = static_cast<std::int32_t>(std::clamp<std::int64_t>(sum, std::numeric_limits<std::int32_t>::min(),
                                                                           std::numeric_limits<std::int32_t>::max()));
                }
            }
            if (n) {
                const bool earned = *n >= NeededFor(kind);  // (design-form-unlock-counts: the kind's number)
                if (known_.count(k) != 0) {  // (the first read since Clear / Rebase is the baseline: nothing new)
                    const bool was = earned_.count(k) != 0 && earned_[k];
                    const bool fresh = !all && earned && !was;  // (All open: every form is open, none is new)
                    if (fresh && std::find(new_.begin(), new_.end(), k) == new_.end()) {
                        new_.push_back(k);
                    }
                } else {
                    known_.insert(k);
                    baseline_taken_ = true;
                }
                last_[k] = *n;
                earned_[k] = earned;
                on = all || earned;
            } else if (!all) {
                on = Unlocked(kind);  // (not read this time: as it was)
            }
        }
        order.push_back(k);
        now[k] = on;
    }
    for (const auto& [k, on] : now) {
        if (on != Unlocked(k)) {
            changed = true;
        }
    }
    for (const auto& [k, on] : unlocked_) {
        if (on && now.count(k) == 0) {
            changed = true;  // (a kind no longer listed)
        }
    }
    order_ = std::move(order);
    unlocked_ = std::move(now);
    if (changed) {
        ++generation_;
    }
    return changed;
}

bool Book::Clear() {
    const bool changed = std::any_of(unlocked_.begin(), unlocked_.end(), [](const auto& e) { return e.second; });
    unlocked_.clear();
    order_.clear();
    earned_.clear();
    last_.clear();
    known_.clear();
    new_.clear();
    baseline_taken_ = false;
    if (changed) {
        ++generation_;
    }
    return changed;
}

void Book::Rebase() {
    known_.clear();
}

std::size_t Book::Earned() const {
    return static_cast<std::size_t>(
        std::count_if(earned_.begin(), earned_.end(), [](const auto& e) { return e.second; }));
}

std::optional<Progress> Book::ProgressOf(std::string_view kind) const {
    const auto it = last_.find(kind);
    if (it == last_.end()) {
        return std::nullopt;
    }
    return Progress{it->second, NeededFor(kind)};
}

std::vector<std::pair<std::string, Progress>> Book::OnTheWay() const {
    std::vector<std::pair<std::string, Progress>> out;
    for (const auto& k : order_) {
        if (const auto p = ProgressOf(k); p && p->kills < p->needed) {
            out.emplace_back(k, *p);
        }
    }
    return out;
}

std::vector<std::string> Book::TakeNew() {
    return std::exchange(new_, {});
}

bool Book::Unlocked(std::string_view kind) const {
    const auto it = unlocked_.find(kind);
    return it != unlocked_.end() && it->second;
}

std::vector<std::string> Book::Kinds() const {
    std::vector<std::string> out;
    for (const auto& k : order_) {
        if (Unlocked(k)) {
            out.push_back(k);
        }
    }
    return out;
}

bool Credits::Add(std::uint32_t hash) {
    if (!IsCounter(hash) || waiting_.size() >= kMax) {
        return false;
    }
    waiting_.push_back(hash);
    return true;
}

std::size_t Credits::KeepShared() {
    return std::erase_if(waiting_, [](std::uint32_t hash) { return !SharedCounter(hash); });
}

std::vector<Credits::Added> Credits::Apply(const ReadInt& read, const WriteInt& write, bool gate) {
    // design-form-unlock-counts phase 2b, with the count gate (`gate`, Hookshot's patch 0070): each credit adds 1
    // ("read n, write n + 1"); k credits of one counter in one call are one write of n + k. The gate refuses our own
    // game's count of a copy's death here, so a credit is never a second count of one death.
    // Without it (the Lichii emulator, or a hookshot.exe without patch 0070; review-0140-k): a copy's own death here
    // already counted the kill (the game's own add, no killer check), so a credit only writes 1 while the counter is
    // still 0, as 0.13.x did: never a second count.
    std::vector<Added> done;
    std::deque<std::uint32_t> keep;
    std::vector<std::pair<std::uint32_t, std::int32_t>> order;  // each counter once, in the order it came, + its credits
    for (const auto hash : waiting_) {
        const auto it = std::find_if(order.begin(), order.end(), [hash](const auto& p) { return p.first == hash; });
        if (it == order.end()) {
            order.emplace_back(hash, 1);
        } else {
            ++it->second;
        }
    }
    for (const auto& [hash, k] : order) {
        const auto n = read ? read(hash) : std::nullopt;
        const std::int32_t from = n ? std::max(*n, 0) : 0;
        if (n && !gate && from > 0) {
            continue;  // (no gate: already counted by the game's own add here, or by an earlier credit: no write)
        }
        const std::int32_t to = gate ? from + k : 1;
        if (!n || !write || !write(hash, to)) {
            keep.insert(keep.end(), static_cast<std::size_t>(k), hash);  // (the game's queue was full: next call)
            continue;
        }
        done.push_back(Added{hash, from, to});
    }
    waiting_ = std::move(keep);
    return done;
}

namespace {
std::string CreditedLine(const Credits::Added& added) {
    std::string_view name = "?";
    for (const auto& c : kCounters) {
        if (c.hash == added.hash) {
            name = c.counter;
            break;
        }
    }
    return "a kill credited to us: DefeatedEnemyNum." + std::string(name) + " " + std::to_string(added.from) + " -> " +
           std::to_string(added.to);
}
}  // namespace

std::vector<std::string> Frame(bool switch_on, bool in_play, const std::vector<std::string_view>& kinds,
                               const ReadInt& read, const WriteInt& write, std::uint64_t now_ms, bool all_unlocked) {
    std::vector<std::string> lines;
    auto& s = The();
    std::lock_guard lock(s.mutex);
    s.in_play = switch_on && in_play;
    s.save_in_play = in_play;
    if (!switch_on || !in_play) {
        if (s.book.Clear()) {
            lines.push_back("no save in play: no kind unlocked");
        }
        s.said_baseline.reset();
        if (in_play) {
            // (forms off: a boss another player's hit killed is still beaten in our save. No gate, whatever CountGate
            // says: the gate counts nothing away while the forms are off, so our copy's own death may have counted)
            if (const auto dropped = s.credits.KeepShared(); dropped != 0) {
                lines.push_back("forms off: " + std::to_string(dropped) + " waiting kill credit(s) dropped");
            }
            for (const auto& added : s.credits.Apply(read, write, false)) {
                lines.push_back(CreditedLine(added) + " (a shared kill, forms off)");
            }
        } else if (s.credits.Waiting() != 0) {
            lines.push_back("no save in play: " + std::to_string(s.credits.Waiting()) +
                            " waiting kill credit(s) dropped (they were for the save that left)");
            s.credits.Clear();
        }
        s.next_read_ms = 0;
        s.all.reset();
        return lines;
    }
    if (s.all && *s.all != all_unlocked) {
        // design-form-kill-gate-on-0143: Unlock forms flipped (the player, or the host's value coming or going): the next
        // read is a baseline, so a form earned long ago is not announced now.
        s.book.Rebase();
        s.next_read_ms = 0;
        lines.push_back(std::string("unlock rule: ") + (all_unlocked ? "all open" : "by kills"));
    }
    s.all = all_unlocked;
    for (const auto& added : s.credits.Apply(read, write, CountGate())) {
        lines.push_back(CreditedLine(added));
        s.next_read_ms = 0;  // (read it back at once)
    }
    if (now_ms < s.next_read_ms) {
        return lines;
    }
    s.next_read_ms = now_ms + kReadMs;
    const auto before = s.book.Kinds();
    if (s.book.Read(kinds, read, all_unlocked)) {
        lines.push_back(std::string(all_unlocked ? "unlocked kinds (all forms open, no kill needed): "
                                                 : "unlocked kinds (kills/needed on this save): ") +
                        Join(s.book.Kinds(), &s.book) + " (were " + Join(before) + ")");
    }
    return lines;
}

bool Unlocked(std::string_view kind) {
    auto& s = The();
    std::lock_guard lock(s.mutex);
    return s.book.Unlocked(kind);
}

std::vector<std::string> UnlockedKinds() {
    auto& s = The();
    std::lock_guard lock(s.mutex);
    return s.book.Kinds();
}

std::uint64_t Generation() {
    auto& s = The();
    std::lock_guard lock(s.mutex);
    return s.book.Generation();
}

std::optional<Progress> ProgressOf(std::string_view kind) {
    auto& s = The();
    std::lock_guard lock(s.mutex);
    return s.book.ProgressOf(kind);
}

bool Credit(std::uint32_t counter_hash) {
    auto& s = The();
    std::lock_guard lock(s.mutex);
    return s.credits.Add(counter_hash);
}

bool InPlay() {
    auto& s = The();
    std::lock_guard lock(s.mutex);
    return s.in_play;
}

bool SaveInPlay() {
    auto& s = The();
    std::lock_guard lock(s.mutex);
    return s.save_in_play;
}

void Loading() {
    auto& s = The();
    std::lock_guard lock(s.mutex);
    s.book.Rebase();
}

std::vector<std::string> TakeNewlyEarned() {
    auto& s = The();
    std::lock_guard lock(s.mutex);
    return s.book.TakeNew();
}

std::optional<std::string> TakeBaselineLine() {
    auto& s = The();
    std::lock_guard lock(s.mutex);
    if (!s.book.TakeBaseline()) {
        return std::nullopt;
    }
    const std::pair<std::size_t, std::size_t> counts{s.book.Kinds().size(), s.book.Earned()};
    if (s.said_baseline == counts) {
        return std::nullopt;  // (a long load: the same baseline every read, said once)
    }
    s.said_baseline = counts;
    std::string line = "form unlock notice: baseline (" + std::to_string(counts.first) + " kinds on, " +
                       std::to_string(counts.second) + " earned)";
    if (s.all.value_or(false)) {  // (All open: every kind is on, so say where each one not yet earned stands)
        std::string way;
        for (const auto& [k, p] : s.book.OnTheWay()) {
            way += (way.empty() ? "" : ", ") + k + " " + Count(p);
        }
        line += "; would unlock at: " + (way.empty() ? std::string("none") : way);
    }
    return line;
}

}  // namespace CoopEnemyFormsUnlock
