// SPDX-License-Identifier: GPL-3.0-or-later
// Queen Gohma's brood in a multiplayer fight: the rules. Pure.
#include "coop_gohma_brood.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace CoopGohmaBrood {

Rules For(bool on, unsigned players) {
    if (!on || players < 2) {
        return {};
    }
    struct Row {
        unsigned players;
        std::array<float, 4> v;  // eggs, most alive, speed %, rest %
    };
    // Eggs and most alive are the same for any number of players: a guest has 16 copy slots for all shared enemies
    // (coop_spawn.h), and the server takes 16 spawns at once from one maker, then 2 a second (spawn_guard.cpp).
    static constexpr std::array<Row, 4> kRows{{
        {2, {8, 12, 115, 85}},
        {4, {8, 12, 125, 70}},
        {8, {8, 12, 135, 60}},
        {16, {8, 12, 140, 50}},
    }};
    const unsigned n = std::min(players, kRows.back().players);
    std::size_t hi = 1;
    while (kRows[hi].players < n) {
        ++hi;
    }
    const Row &a = kRows[hi - 1], &b = kRows[hi];
    const float t = static_cast<float>(n - a.players) / static_cast<float>(b.players - a.players);
    const auto at = [&](std::size_t i) {
        return static_cast<unsigned>(std::lround(a.v[i] + (b.v[i] - a.v[i]) * t));
    };
    return {at(0), at(1), at(2), at(3)};
}

unsigned Brood::Plan(const Rules& rules, bool ours, const std::vector<Seen>& seen, const std::vector<Point>& players,
                     std::uint64_t now_ms) {
    unsigned alive = 0;
    std::vector<Point> apart;
    std::vector<const Seen*> laid;
    std::map<std::uint64_t, bool> eggs;
    std::set<std::uint64_t> there;  // ours not bound yet, but in the walk: counted already
    for (const Seen& s : seen) {
        const bool living = s.awake && !s.dead;
        if (living) {
            ++alive;
            apart.push_back(s.at);
        }
        if (!s.egg || Ours(s.address)) {
            continue;
        }
        const auto before = eggs_.find(s.address);
        // One of ours the director made and has not told us yet: it is not hers, now or when it is given up.
        if (before == eggs_.end()) {
            if (const Made* m = Waiting(s); m != nullptr) {
                eggs[s.address] = true;
                if (living) {
                    there.insert(m->key);
                }
                continue;
            }
        }
        // Laid now: it woke in her holder, or she made it awake in this game. (One the old owner laid before a
        // hand-over is neither, so its share is not made twice.)
        if (living && (before != eggs_.end() ? !before->second : s.made_here)) {
            laid.push_back(&s);
        } else if (s.awake && before == eggs_.end()) {
            continue;  // awake with no id of ours: another game's, or its id comes with a later walk
        }
        eggs[s.address] = s.awake;
    }
    eggs_ = std::move(eggs);
    for (Made& m : made_) {
        if (m.address != 0 || m.gone) {
            continue;
        }
        if (!ours || now_ms - m.asked_ms > kBindWaitMs) {
            m.gone = true;  // (never made, or she is another game's now)
            continue;
        }
        if (!there.contains(m.key)) {
            ++alive;
        }
        apart.push_back(m.at);
    }
    if (!ours || rules.eggs <= kHers) {
        in_drop_ = 0;
        return 0;
    }
    unsigned added = 0;
    const unsigned extra = rules.eggs - kHers;
    for (const Seen* egg : laid) {
        if (in_drop_ >= kHers || now_ms - last_laid_ms_ > kDropGapMs) {
            in_drop_ = 0;
        }
        last_laid_ms_ = now_ms;
        const unsigned share = (in_drop_ + 1) * extra / kHers - in_drop_ * extra / kHers;
        ++in_drop_;
        for (unsigned i = 0; i < share && alive < rules.most_alive; ++i, ++alive, ++added) {
            Made m;
            m.key = next_key_++;
            m.at = Spot(egg->at, players, apart);
            m.asked_ms = now_ms;
            apart.push_back(m.at);
            made_.push_back(m);
        }
    }
    return added;
}

const Brood::Made* Brood::Waiting(const Seen& egg) const {
    for (const Made& m : made_) {
        if (m.address != 0 || m.gone || std::hypot(egg.at[0] - m.at[0], egg.at[2] - m.at[2]) >= kApartM / 2) {
            continue;
        }
        // (awake it falls from there; asleep it is still in its place)
        const float up = egg.at[1] - m.at[1];
        if (egg.awake ? up < kApartM / 2 : std::fabs(up) < kApartM / 2) {
            return &m;
        }
    }
    return nullptr;
}

Point Brood::Spot(const Point& egg, const std::vector<Point>& players, const std::vector<Point>& apart) {
    float toward = static_cast<float>(next_player_) * 2.4f;  // (nobody known: around her egg)
    if (!players.empty()) {
        const Point& p = players[next_player_ % players.size()];
        if (std::hypot(p[0] - egg[0], p[2] - egg[2]) > 0.1f) {
            toward = std::atan2(p[0] - egg[0], p[2] - egg[2]);
        }
    }
    ++next_player_;
    Point best = egg;
    float best_gap = -1.0f;
    for (const float r : {kNearM, kFarM}) {
        for (const int step : {0, 1, -1, 2, -2, 3, -3, 4}) {
            const float a = toward + static_cast<float>(step) * 0.785398f;
            const Point at{egg[0] + r * std::sin(a), egg[1], egg[2] + r * std::cos(a)};
            float gap = 1e9f;
            for (const Point& o : apart) {
                gap = std::min(gap, std::hypot(o[0] - at[0], o[1] - at[1], o[2] - at[2]));
            }
            if (gap >= kApartM) {
                return at;
            }
            if (gap > best_gap) {
                best_gap = gap;
                best = at;
            }
        }
    }
    return best;
}

std::vector<std::uint64_t> Brood::LetGo(const std::vector<Seen>& seen, bool over, std::uint64_t now_ms) {
    std::map<std::uint64_t, std::uint64_t> told;
    std::vector<std::uint64_t> out;
    for (const Seen& s : seen) {
        if (!over || !s.extra || !s.ours || s.dead) {
            continue;
        }
        const auto was = told_.find(s.address);
        if (was != told_.end()) {
            told[s.address] = was->second;
        }
        if (out.empty() && (was == told_.end() || now_ms - was->second >= kAgainMs) &&
            (last_go_ms_ == 0 || now_ms - last_go_ms_ >= kGoGapMs)) {
            if (was != told_.end()) again_.insert(s.address);
            told[s.address] = last_go_ms_ = now_ms;
            out.push_back(s.address);
        }
    }
    told_ = std::move(told);
    std::erase_if(again_, [this](std::uint64_t a) { return !told_.contains(a); });
    return out;
}

std::vector<std::uint64_t> Brood::Bind(const std::map<std::uint64_t, std::uint64_t>& live) {
    std::vector<std::uint64_t> out;
    for (Made& m : made_) {
        const auto it = live.find(m.key);
        if (m.address == 0 && !m.gone && it != live.end()) {
            m.address = it->second;
            out.push_back(m.address);
        }
    }
    return out;
}

void Brood::Keep(const std::vector<std::uint64_t>& actors) {
    for (Made& m : made_) {
        if (m.address != 0 && std::find(actors.begin(), actors.end(), m.address) == actors.end()) {
            m.address = 0;
            m.gone = true;
        }
    }
    std::erase_if(made_, [](const Made& m) { return m.gone; });  // (keys are never used again)
}

bool Brood::Ours(std::uint64_t address) const {
    return address != 0 &&
           std::any_of(made_.begin(), made_.end(), [&](const Made& m) { return m.address == address; });
}

namespace {
template <typename T>
T Get(const Read& read, std::uint64_t at) {
    T v{};
    return at != 0 && read(at, &v, sizeof v) ? v : T{};
}
std::uint64_t Next(const Read& read, std::uint64_t base, std::uint64_t offset) {
    return base != 0 ? Get<std::uint64_t>(read, base + offset) : 0;
}
std::uint64_t Checked(const Read& read, std::uint64_t resource, std::uint64_t vtable) {
    const std::uint64_t param = Next(read, resource, addr::kResourceParam);
    return param != 0 && Get<std::uint64_t>(read, param) == vtable ? param : 0;
}
}  // namespace

std::uint64_t MovementOf(std::uint64_t larva, std::uint64_t main, const Read& read) {
    const std::uint64_t params = Next(read, Next(read, larva, addr::kComponents), addr::kParams);
    const std::uint64_t list = Next(read, params, addr::kParamList);
    const std::uint32_t count = params != 0 ? Get<std::uint32_t>(read, params + addr::kParamCount) : 0;
    for (std::uint32_t i = 0; list != 0 && i < std::min(count, 64u); ++i) {
        const std::uint64_t entry = Next(read, list, 8ull * i);
        if (entry != 0 && Get<std::uint32_t>(read, entry) == addr::kMovementHash) {
            return Checked(read, Next(read, entry, 8), main + addr::kMovementVtable);
        }
    }
    return 0;
}

std::uint64_t IntervalOf(std::uint64_t larva, std::uint64_t main, const Read& read) {
    const std::uint64_t client = Next(read, Next(read, larva, addr::kComponents), addr::kGameBalanceClient);
    const std::uint64_t now = Next(read, Next(read, client, addr::kIntervalTimer), addr::kIntervalNow);
    return Checked(read, Next(read, now, 0), main + addr::kIntervalVtable);
}

bool Scaler::Intact(std::uint64_t address, const Object& o, const Read& read) {
    return Get<std::uint64_t>(read, address) == o.vtable &&
           std::all_of(o.fields.begin(), o.fields.end(),
                       [&](const Entry& e) { return Get<float>(read, address + e.at) == e.wrote; });
}

bool Scaler::Scale(std::uint64_t object, const Field* fields, std::size_t count, unsigned pct, const Read& read,
                   const Write& write) {
    if (object == 0) {
        return false;
    }
    if (const auto it = objects_.find(object); it != objects_.end()) {
        if (Intact(object, it->second, read)) {
            if (it->second.pct == pct) {
                return false;
            }
            for (const Entry& e : it->second.fields) {
                write(object + e.at, e.was);
            }
        }
        objects_.erase(it);  // (not intact: loaded again since, its values are the game's)
    }
    if (pct == 100) {
        return false;
    }
    Object o;
    o.vtable = Get<std::uint64_t>(read, object);
    o.pct = pct;
    for (std::size_t i = 0; i < count; ++i) {
        const float was = Get<float>(read, object + fields[i].value);
        if (Get<std::uint8_t>(read, object + fields[i].set) != 1 || !std::isfinite(was) || was <= 0.0f || was > kMostPlausible) {
            continue;  // (not set here: the game takes its parent's; or no speed or wait at all)
        }
        const float to = was * static_cast<float>(pct) / 100.0f;
        if (write(object + fields[i].value, to)) {
            o.fields.push_back({fields[i].value, was, to});
        }
    }
    if (o.fields.empty()) {
        return false;
    }
    objects_[object] = std::move(o);
    return true;
}

std::size_t Scaler::Restore(const Read& read, const Write& write) {
    std::size_t n = 0;
    for (const auto& [address, o] : objects_) {
        if (!Intact(address, o, read)) {
            continue;
        }
        for (const Entry& e : o.fields) {
            write(address + e.at, e.was);
        }
        ++n;
    }
    objects_.clear();
    return n;
}

}  // namespace CoopGohmaBrood
