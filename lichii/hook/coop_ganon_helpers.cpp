// SPDX-License-Identifier: GPL-3.0-or-later
#include "coop_ganon_helpers.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace CoopGanonHelpers {
namespace {
float Flat(const Point& a, const Point& b) { return std::hypot(a[0] - b[0], a[2] - b[2]); }
float Far(const Point& a, const Point& b) { return std::hypot(Flat(a, b), a[1] - b[1]); }

float Nearest(const Point& at, const std::vector<Point>& to) {
    float best = std::numeric_limits<float>::max();
    for (const Point& p : to) {
        best = std::min(best, Flat(at, p));
    }
    return best;
}

std::uint64_t Mix(std::uint64_t x) {  // splitmix64
    x += 0x9e3779b97f4a7c15;
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9;
    x = (x ^ (x >> 27)) * 0x94d049bb133111eb;
    return x ^ (x >> 31);
}

bool IsMob(Kind k) { return k != Kind::keese; }
}  // namespace

std::optional<Kind> KindOf(std::string_view name) {
    for (std::size_t i = 0; i < kNames.size(); ++i) {
        if (kNames[i] == name) return static_cast<Kind>(i);
    }
    return std::nullopt;
}

Amounts For(bool on, unsigned players, Stage stage) {
    if (!on || players < 2) {
        return {};
    }
    const Table& table = stage == Stage::tail ? kTailTable : stage == Stage::arms ? kArmsTable : kEyeTable;
    return table[std::min<std::size_t>(players - 2, table.size() - 1)];
}

unsigned WalkPct(bool on, unsigned players) { return !on || players < 2 ? 100 : kNumbers.walk_pct; }
unsigned AttackPct(bool on, unsigned players) { return !on || players < 2 ? 100 : kNumbers.attack_pct; }

bool IsHelperAttack(std::string_view command) {
    static constexpr std::array<std::string_view, 6> kAttacks{"WeaponAttackChance", "WeaponTripleAttackChance", "JumpAttack",
                                                              "Attack_Start", "Attack_Loop", "Attack_End"};
    return std::find(kAttacks.begin(), kAttacks.end(), command) != kAttacks.end();
}

std::optional<float> HelperRate(std::string_view command, float rate, unsigned pct) {
    if (rate != 1.0f || pct <= 100 || !IsHelperAttack(command)) {
        return std::nullopt;
    }
    return static_cast<float>(pct) / 100.0f;
}

FastHelpers& TheFastHelpers() {
    static FastHelpers fast;
    return fast;
}

std::int32_t LifeOf(Kind k) {
    return k == Kind::stalfos ? kNumbers.stalfos_life : k == Kind::redead ? kNumbers.redead_life : 0;
}

std::uint32_t Held(const std::vector<Point>& grabbing, const std::vector<std::pair<std::uint8_t, Point>>& players) {
    std::uint32_t bits = 0;
    for (const auto& [number, at] : players) {
        if (number < 32 && std::any_of(grabbing.begin(), grabbing.end(), [&](const Point& g) { return Far(g, at) <= kHeldM; })) {
            bits |= 1u << number;
        }
    }
    return bits;
}

void Trail::See(const Point& at) {
    const std::pair<int, int> cell{static_cast<int>(std::floor(at[0] / kCellM)),
                                   static_cast<int>(std::floor(at[2] / kCellM))};
    const auto it = cells_.find(cell);
    if (it == cells_.end()) {
        if (cells_.size() < kMost) {
            cells_.emplace(cell, at);
        }
    } else if (at[1] < it->second[1]) {
        it->second = at;
    }
}

// A new try: nothing of the last one counts. The ground stays known.
void Helpers::Restart(std::uint64_t now_ms) {
    queue_.clear();
    was_open_ = started_ = false;
    open_ms_ = 0;
    closed_ms_ = now_ms;
    stage_ = Stage::tail;
    keese_ms_ = stalfos_next_ = stalfos_last_ = all_due_ = step_next_ = spot_since_ = 0;
}

void Helpers::Enter(Stage stage, std::uint64_t now_ms) {
    stage_ = stage;
    queue_.clear();
    started_ = true;  // (also for a game that saw no opening: one who joins now, a new owner)
    if (stage == Stage::arms) {
        stalfos_next_ = now_ms + kNumbers.second_half_ms;
    } else if (stage == Stage::eye) {
        all_due_ = now_ms + kNumbers.after_down_ms;
    }
}

// One came, made here or seen: the clock goes by it.
void Helpers::Came(Kind kind, std::uint64_t now_ms) {
    const Numbers& n = kNumbers;
    started_ = true;
    if (stage_ == Stage::arms && kind == Kind::stalfos) {
        if (stalfos_last_ == 0 || now_ms - stalfos_last_ >= n.stalfos_gap_ms / 2) {  // the first of a wave
            stalfos_next_ = std::max(stalfos_next_, now_ms + n.stalfos_gap_ms);
        }
        stalfos_last_ = now_ms;
    }
}

// Of the ground known: the clear place nearest to the player who has the fewest helpers near them (a ReDead: the fewest
// ReDeads). Nothing: no place yet.
std::optional<Point> Helpers::Place(const Look& look, Kind kind, const std::vector<Seen>& there,
                                    std::uint64_t roll) const {
    const Numbers& n = kNumbers;
    std::vector<unsigned> load(look.up.size(), 0);
    std::vector<Point> others, redeads;
    for (const Seen& s : there) {
        others.push_back(s.at);
        if (s.kind == Kind::redead) {
            redeads.push_back(s.at);
        }
        if (look.up.empty() || (kind == Kind::redead && s.kind != Kind::redead)) {
            continue;
        }
        const auto near = std::min_element(look.up.begin(), look.up.end(), [&](const Point& a, const Point& b) {
            return Flat(a, s.at) < Flat(b, s.at);
        });
        ++load[static_cast<std::size_t>(near - look.up.begin())];
    }
    std::size_t to = 0;
    for (std::size_t i = 1; i < load.size(); ++i) {
        if (load[i] < load[to] || (load[i] == load[to] && Mix(roll + i) < Mix(roll + to))) {
            to = i;
        }
    }
    if (load.empty()) {
        return std::nullopt;
    }
    for (const float clear : {n.clear_m, n.clear_least_m}) {
        std::optional<Point> best;
        float best_m = std::numeric_limits<float>::max();
        for (const auto& [cell, at] : trail_.All()) {
            if (std::fabs(at[1] - look.at[1]) > n.height_m || Flat(at, look.at) < clear ||
                Nearest(at, look.all) < clear || Nearest(at, look.rings) < n.ring_m || Nearest(at, others) < n.apart_m ||
                (kind == Kind::redead && Nearest(at, redeads) < n.redead_apart_m)) {
                continue;
            }
            if (const float m = Flat(at, look.up[to]); m < best_m) {
                best_m = m;
                best = at;
            }
        }
        if (best) {
            if (kind == Kind::keese) {
                (*best)[1] += n.keese_up_m;
            }
            return best;
        }
    }
    return std::nullopt;
}

void Helpers::Leash(const Look& look, const std::vector<Seen>& seen, std::uint64_t now_ms, Did& did) {
    const Numbers& n = kNumbers;
    std::map<std::uint64_t, Track> tracks;
    for (const Seen& s : seen) {
        if (s.dead) {
            continue;  // (another game's keeps what we knew of it as it died: lost_)
        }
        const std::uint64_t early = s.ours ? 0 : n.mark_ms;
        const auto was = tracks_.find(s.address);
        Track t = was == tracks_.end() ? Track{now_ms, now_ms, 0, s.at, now_ms} : was->second;
        float near = std::numeric_limits<float>::max();
        for (const Point& p : look.up) {
            near = std::min(near, Far(p, s.at));
        }
        if (look.up.empty() || near <= n.leash_m) {
            t.near_ms = now_ms;
        }
        if (look.up.empty() || near <= n.reach_m) {
            t.reach_ms = now_ms;
            t.anew_ms = 0;
        }
        if (Far(t.stood, s.at) > n.stuck_m || near <= n.reach_m) {
            t.stood = s.at;
            t.stood_ms = now_ms;
        }
        bool go = false;
        if (s.kind == Kind::keese) {
            if (t.anew_ms != 0) {
                go = now_ms - t.anew_ms + early >= n.leash_go_ms;
            } else if (now_ms - t.near_ms >= n.leash_ms || now_ms - t.reach_ms >= n.leash_ms) {
                t.anew_ms = now_ms;
                if (s.ours) {
                    did.anew.push_back(s.address);
                }
            }
        } else {
            // (a ReDead stands still until somebody is near: no fault of its own)
            go = now_ms - t.near_ms + early >= n.mob_leash_ms ||
                 (s.kind == Kind::stalfos && now_ms - t.stood_ms + early >= n.mob_leash_ms);
        }
        if (!s.ours) {
            // Its own game takes it away by the same rule, a moment from now.
            if (go) {
                lost_.insert(s.address);
            } else {
                lost_.erase(s.address);
            }
        } else if (go && !told_.contains(s.address)) {
            told_[s.address] = now_ms;
            did.go.push_back(s.address);
            did.why = s.kind == Kind::keese ? "it reached nobody" : "too far off or stuck: made anew";
            if (IsMob(s.kind) && look.ours) {
                if (queue_.empty()) {
                    spot_since_ = now_ms;
                }
                queue_.push_back({s.kind, false});
            }
        }
        tracks[s.address] = t;
    }
    tracks_ = std::move(tracks);
}

Helpers::Did Helpers::Walk(const Look& look, const std::vector<Seen>& seen, std::uint64_t roll, std::uint64_t now_ms) {
    const Numbers& n = kNumbers;
    Did did;
    for (Made& m : made_) {
        if (m.address == 0 && !m.gone && now_ms - m.asked_ms > n.bind_wait_ms) {
            m.gone = true;
        }
    }
    std::erase_if(made_, [](const Made& m) { return m.gone; });

    // Is there a fight for them?
    if (look.here) {
        // (a new try can put him at the same address: then he was away in between)
        const bool back = now_ms - here_ms_ >= n.absent_ms;
        here_ms_ = now_ms;
        if (look.body != body_ || back) {
            if (look.fresh) {
                Restart(now_ms);
            }
            body_ = look.body;
            closed_ms_ = now_ms;
        }
        if (look.stage > stage_) {  // (never back in one fight: a phase not read for a moment is no new one)
            Enter(look.stage, now_ms);
        }
    }
    if (look.players >= 2) {
        enough_ms_ = now_ms;
    }
    const bool fight = look.here && look.on && look.players >= 2;
    if (look.here || look.dead) {
        met_ = true;
    } else if (met_ && now_ms - here_ms_ >= n.forget_ms) {
        met_ = false;   // (a new try: the others may be in it already, their helpers are not ours to end)
        lost_.clear();
    }
    const bool ended = met_ && (look.dead || !look.on || now_ms - here_ms_ >= n.absent_ms);
    const bool over = ended || now_ms - enough_ms_ >= n.few_ms;
    over_ = over && !fight;

    // Who is there. Those asked for and not seen yet count too.
    std::set<std::uint64_t> alive;
    std::vector<Seen> there;
    for (const Seen& s : seen) {
        if (s.dead) {
            continue;
        }
        alive.insert(s.address);
        there.push_back(s);
        const bool ours = std::any_of(made_.begin(), made_.end(), [&](const Made& m) { return m.address == s.address; });
        if (!known_.contains(s.address) && !ours && !over_) {
            Came(s.kind, now_ms);
        }
    }
    const std::set<std::uint64_t> before = std::exchange(known_, std::move(alive));
    for (const Made& m : made_) {
        if (!known_.contains(m.address)) {
            there.push_back({m.address, m.kind, m.at, false, true});
        }
    }
    const auto gone = [&](std::uint64_t address) {
        return std::none_of(seen.begin(), seen.end(), [&](const Seen& s) { return s.address == address; });
    };
    std::erase_if(told_, [&](const auto& t) { return gone(t.first); });
    std::erase_if(again_, gone);
    std::erase_if(lost_, gone);

    if (over_) {
        queue_.clear();
        did.why = "the fight is over";
        for (const Seen& s : seen) {
            if (!s.ours) {
                lost_.insert(s.address);  // (also one that died just now: its game knew first)
            }
            if (!s.ours || s.dead) {
                continue;
            }
            const auto was = told_.find(s.address);
            if (was == told_.end() || now_ms - was->second >= n.again_ms) {
                if (was != told_.end()) again_.insert(s.address);
                told_[s.address] = now_ms;
                did.go.push_back(s.address);
            }
        }
        return did;
    }
    if (!fight) {
        open_ms_ = 0;
        return did;
    }
    if (look.event) {
        open_ms_ = 0;
    } else if (open_ms_ == 0) {
        open_ms_ = now_ms;
    }
    for (const Point& p : look.up) {
        trail_.See(p);
    }

    // His downs.
    if (!look.closed) {
        was_open_ = true;
    } else if (was_open_) {
        was_open_ = false;
        closed_ms_ = now_ms;
        started_ = true;
        if (stage_ == Stage::eye) {
            all_due_ = now_ms + n.after_down_ms;
        }
    }
    if (!started_ && look.closed && open_ms_ != 0 && now_ms - open_ms_ >= n.first_ms) {
        started_ = true;
    }
    Leash(look, seen, now_ms, did);
    for (const Seen& s : seen) {  // told, and still there
        if (const auto t = told_.find(s.address); !s.dead && s.ours && t != told_.end() && now_ms - t->second >= n.again_ms) {
            t->second = now_ms;
            again_.insert(s.address);
            did.go.push_back(s.address);
            did.why = "told before and still there";
        }
    }

    Amounts want = For(true, look.players, stage_);
    for (const Seen& s : seen) {  // the stage before had them, this one does not
        if (want.Of(s.kind) != 0 || told_.contains(s.address) || (s.dead && !before.contains(s.address))) {
            continue;
        }
        if (!s.ours) {
            lost_.insert(s.address);
        } else if (!s.dead) {
            told_[s.address] = now_ms;
            did.go.push_back(s.address);
            did.why = "this stage has none of them";
        }
    }
    want.keese = std::min(want.keese, n.keese_a_player * static_cast<unsigned>(look.up.size()));
    const auto count = [&](Kind k) {
        return static_cast<unsigned>(std::count_if(there.begin(), there.end(), [&](const Seen& s) {
            return s.kind == k && !told_.contains(s.address);
        }));
    };
    // (a player went down: more Keese than those still up may have)
    if (!look.up.empty()) {
        unsigned have = count(Kind::keese);
        for (const Seen& s : seen) {
            if (have > n.keese_a_player * look.up.size() && s.kind == Kind::keese && s.ours && !s.dead &&
                !told_.contains(s.address)) {
                told_[s.address] = now_ms;
                did.go.push_back(s.address);
                did.why = "too many for those who are up";
                --have;
            }
        }
        // Another game's: which of them go is its own choice, so none of them leaves anything meanwhile.
        const auto here = [&](const Seen& s) {
            return s.kind == Kind::keese && (!s.dead || before.contains(s.address)) && !told_.contains(s.address);
        };
        if (static_cast<std::size_t>(std::count_if(seen.begin(), seen.end(), here)) > n.keese_a_player * look.up.size()) {
            for (const Seen& s : seen) {
                if (!s.ours && here(s)) {
                    lost_.insert(s.address);
                }
            }
        }
    }
    if (count(Kind::keese) != 0) {
        keese_ms_ = now_ms;
    }
    if (!look.closed || !started_ || now_ms - closed_ms_ < n.after_down_ms || look.up.empty()) {
        return did;
    }

    // What is due. Every game's clock goes on; the one that runs him makes them.
    const auto fill = [&](std::initializer_list<Kind> kinds) {
        std::vector<Next> wave;
        for (const Kind k : kinds) {
            for (unsigned i = count(k); i < want.Of(k); ++i) {
                wave.push_back({k, false});
            }
        }
        for (std::size_t i = wave.size(); i > 1; --i) {
            std::swap(wave[i - 1], wave[Mix(roll + i) % i]);
        }
        if (!wave.empty()) {
            wave.front().drops = true;
        }
        return wave;
    };
    if (look.rush && !rush_) {
        stalfos_next_ = now_ms;
    }
    rush_ = look.rush;
    if (queue_.empty()) {
        if (stage_ == Stage::tail) {
            // (a wave that is there is not filled up: the players clear it, then have the gap)
            if (count(Kind::keese) == 0 && (keese_ms_ == 0 || now_ms - keese_ms_ >= n.keese_gap_ms)) {
                queue_ = fill({Kind::keese});
                did.what = "Fire Keese";
            }
        } else if (stage_ == Stage::arms) {
            if (now_ms >= stalfos_next_) {
                stalfos_next_ = now_ms + n.stalfos_gap_ms;
                queue_ = fill({Kind::stalfos});
                did.what = "Stalfos";
                if (!queue_.empty()) {
                    stalfos_last_ = now_ms;
                }
            }
        } else if (all_due_ != 0 && now_ms >= all_due_) {
            all_due_ = now_ms + n.rage_gap_ms;
            queue_ = fill({Kind::stalfos, Kind::redead, Kind::keese});
            did.what = "Stalfos, ReDeads and Fire Keese";
        }
        if (look.ours) {
            did.wave = static_cast<unsigned>(queue_.size());
        }
        step_next_ = now_ms;
        spot_since_ = now_ms;
    }
    if (!look.ours) {
        queue_.clear();
        return did;
    }
    if (queue_.empty() || now_ms < step_next_) {
        return did;
    }
    const Next next = queue_.front();
    if (count(next.kind) >= want.Of(next.kind)) {  // (players went, or another game's came)
        queue_.erase(queue_.begin());
        return did;
    }
    const auto at = Place(look, next.kind, there, roll);
    if (!at) {
        if (now_ms - spot_since_ >= n.spot_wait_ms) {
            queue_.clear();
            keese_ms_ = now_ms;  // (tail: tried again after the gap)
            did.dropped = true;
        }
        return did;
    }
    queue_.erase(queue_.begin());
    made_.push_back({next_key_++, next.kind, *at, next.drops, now_ms, 0, false});
    spot_since_ = now_ms;
    step_next_ = now_ms + (look.players >= n.many ? n.step_many_ms : n.step_ms);
    if (stage_ == Stage::arms) {
        stalfos_last_ = now_ms;
    }
    return did;
}

std::vector<Helpers::Made> Helpers::Bind(const std::map<std::uint64_t, std::uint64_t>& live) {
    std::vector<Made> out;
    for (Made& m : made_) {
        if (m.address != 0 || m.gone) {
            continue;
        }
        if (const auto it = live.find(m.key); it != live.end() && it->second != 0) {
            m.address = it->second;
            out.push_back(m);
        }
    }
    return out;
}

void Helpers::Keep(const std::vector<std::uint64_t>& actors) {
    std::erase_if(made_, [&](const Made& m) {
        return m.address != 0 && std::find(actors.begin(), actors.end(), m.address) == actors.end();
    });
}

bool Helpers::Waiting(std::string_view name) const {
    return std::any_of(made_.begin(), made_.end(),
                       [&](const Made& m) { return m.address == 0 && !m.gone && NameOf(m.kind) == name; });
}

void Dives::Walk(const std::vector<Keese>& keese, std::uint64_t now_ms) {
    std::lock_guard lock(mutex_);
    for (const Keese& k : keese) {
        const auto was = std::find_if(keese_.begin(), keese_.end(), [&](const Keese& w) { return w.address == k.address; });
        // (ours are noted at their ask)
        if (!k.ours && k.diving && k.player && (was == keese_.end() || !was->diving)) {
            last_[*k.player] = {k.address, now_ms};
        }
    }
    keese_ = keese;
    if (keese_.empty()) {
        last_.clear();
    }
    any_.store(!keese_.empty(), std::memory_order_release);
}

bool Dives::Holds(std::uint64_t bsa, std::int32_t verb, std::int32_t running, std::uint64_t now_ms) {
    if (verb != kDive || running == kDive || bsa == 0) {
        return false;
    }
    std::lock_guard lock(mutex_);
    const auto k = std::find_if(keese_.begin(), keese_.end(), [bsa](const Keese& w) { return w.bsa == bsa && w.ours; });
    if (k == keese_.end() || !k->player) {
        return false;
    }
    const auto last = last_.find(*k->player);
    // (a clock read before the other's note: no time has passed)
    if (last != last_.end() && last->second.keese != k->address &&
        (now_ms < last->second.ms || now_ms - last->second.ms < kNumbers.dive_gap_ms)) {
        ++held_;
        return true;
    }
    last_[*k->player] = {k->address, now_ms};
    return false;
}

std::uint64_t Dives::Held() const {
    std::lock_guard lock(mutex_);
    return held_;
}

Dives& TheDives() {
    static Dives dives;
    return dives;
}

}  // namespace CoopGanonHelpers
