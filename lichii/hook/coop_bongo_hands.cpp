// SPDX-License-Identifier: GPL-3.0-or-later
// Bongo Bongo's small hands in a multiplayer fight: the rules. Pure.
#include "coop_bongo_hands.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace CoopBongoHands {
namespace {
float Flat(const Point& a, const Point& b) { return std::hypot(a[0] - b[0], a[2] - b[2]); }

float Nearest(const Point& at, const std::vector<Point>& to) {
    float best = std::numeric_limits<float>::max();
    for (const Point& p : to) {
        best = std::min(best, Flat(at, p));
    }
    return best;
}

// Always on the drum's skin. Round the player, clear of everyone: of those the one nearest the drum's middle. None is
// clear (a full drum, or the player is off it): the clearest place on the drum.
Point Spot(const Point& player, const std::vector<Point>& players, const std::vector<Point>& hands, const Point& drum) {
    constexpr int kTurns = 12;
    const auto round = [&drum](const Point& about, float r, int i) {
        const float turn = 6.2831853f * static_cast<float>(i) / static_cast<float>(kTurns);
        return Point{about[0] + r * std::cos(turn), drum[1], about[2] + r * std::sin(turn)};
    };
    Point best = drum, clearest = drum;
    float best_d = std::numeric_limits<float>::max();
    float most = std::min(Nearest(drum, players), Nearest(drum, hands));
    for (int i = 0; i < kTurns; ++i) {
        const Point near = round(player, Hands::kFromPlayerM, i);
        const float middle = Flat(near, drum);
        if (middle <= Hands::kDrumM && middle < best_d && Nearest(near, players) >= Hands::kClearM &&
            Nearest(near, hands) >= Hands::kApartM) {
            best_d = middle;
            best = near;
        }
        for (const Point& at : {round(drum, Hands::kDrumM * 0.5f, i), round(drum, Hands::kDrumM * 0.99f, i)}) {
            if (const float clear = std::min(Nearest(at, players), Nearest(at, hands)); clear > most) {
                most = clear;
                clearest = at;
            }
        }
    }
    return best_d != std::numeric_limits<float>::max() ? best : clearest;
}
}  // namespace

Rules For(bool on, unsigned players) {
    if (!on || players < 2) {
        return {};
    }
    struct Row {
        unsigned players, most;
    };
    static constexpr std::array<Row, 4> kRows{{{2, 1}, {4, 3}, {8, 5}, {16, 8}}};
    const unsigned n = std::min(players, kRows.back().players);
    std::size_t hi = 1;
    while (kRows[hi].players < n) {
        ++hi;
    }
    const Row& a = kRows[hi - 1];
    const Row& b = kRows[hi];
    const float t = static_cast<float>(n - a.players) / static_cast<float>(b.players - a.players);
    const float most = static_cast<float>(a.most) + t * static_cast<float>(b.most - a.most);
    const unsigned wave = (n + 1) / 2;
    return {wave, std::max(wave, static_cast<unsigned>(std::lround(most)))};
}

bool Near(const Point& at, const Point& drum) {
    return Flat(at, drum) <= kRoomM && at[1] >= drum[1] - 4.5f && at[1] <= drum[1] + 17.5f;
}

unsigned Hands::Plan(const Rules& rules, bool ours, bool open, const std::vector<Seen>& seen,
                     const std::vector<Point>& players, const Point& drum, std::uint64_t now_ms) {
    if (!started_) {
        started_ = true;
        next_ms_ = now_ms + kFirstMs;
    }
    for (Made& m : made_) {
        if (m.address == 0 && !m.gone && now_ms - m.asked_ms > kBindWaitMs) {
            m.gone = true;
        }
    }
    std::set<std::uint64_t> alive;
    std::vector<Point> hands;
    for (const Seen& s : seen) {
        if (s.dead) {
            continue;
        }
        alive.insert(s.address);
        hands.push_back(s.at);
        if (!known_.contains(s.address)) {
            next_ms_ = std::max(next_ms_, now_ms + kGapMs);
        }
    }
    known_ = std::move(alive);
    for (const Made& m : made_) {
        if (!m.gone && !known_.contains(m.address) && m.address == 0) {
            hands.push_back(m.at);
        }
    }
    if (open) {
        calm_until_ms_ = now_ms + kCalmMs;
    }
    if (!ours || open || players.empty() || now_ms < calm_until_ms_ || now_ms < next_ms_) {
        return 0;
    }
    next_ms_ = now_ms + kGapMs;
    const auto there = static_cast<unsigned>(hands.size());
    const unsigned n = there >= rules.most_alive ? 0 : std::min(rules.wave, rules.most_alive - there);
    std::vector<Point> left;
    for (unsigned i = 0; i < n; ++i) {
        if (left.empty()) {
            left = players;
        }
        // The player furthest from any hand is next, each player once before anyone twice.
        const auto next = std::max_element(left.begin(), left.end(), [&](const Point& a, const Point& b) {
            return Nearest(a, hands) < Nearest(b, hands);
        });
        const Point at = Spot(*next, players, hands, drum);
        left.erase(next);
        hands.push_back(at);
        made_.push_back({next_key_++, at, now_ms, 0, false});
    }
    return n;
}

std::vector<std::uint64_t> Hands::LetGo(const std::vector<Seen>& seen, bool over, std::uint64_t now_ms) {
    std::vector<std::uint64_t> out;
    std::map<std::uint64_t, std::uint64_t> held, told;
    for (const Seen& s : seen) {
        if (!s.ours || s.dead) {
            continue;
        }
        bool due = over;
        if (s.no_hit) {
            const auto it = held_.find(s.address);
            const std::uint64_t since = it == held_.end() ? now_ms : it->second;
            held[s.address] = since;
            due = due || now_ms - since >= kHoldMs;
        }
        const auto was = told_.find(s.address);
        if (was != told_.end()) {
            told[s.address] = was->second;
        }
        if (due && (was == told_.end() || now_ms - was->second >= kAgainMs)) {
            if (was != told_.end()) again_.insert(s.address);
            told[s.address] = now_ms;
            out.push_back(s.address);
        }
    }
    held_ = std::move(held);
    told_ = std::move(told);
    std::erase_if(again_, [this](std::uint64_t a) { return !told_.contains(a); });
    return out;
}

std::vector<std::uint64_t> Hands::Bind(const std::map<std::uint64_t, std::uint64_t>& live) {
    std::vector<std::uint64_t> out;
    for (Made& m : made_) {
        if (m.address != 0 || m.gone) {
            continue;
        }
        if (const auto it = live.find(m.key); it != live.end() && it->second != 0) {
            m.address = it->second;
            out.push_back(m.address);
        }
    }
    return out;
}

void Hands::Keep(const std::vector<std::uint64_t>& actors) {
    for (Made& m : made_) {
        if (m.address != 0 && std::find(actors.begin(), actors.end(), m.address) == actors.end()) {
            m.gone = true;
        }
    }
    std::erase_if(made_, [](const Made& m) { return m.gone; });
}

bool Hands::Waiting() const {
    return std::any_of(made_.begin(), made_.end(), [](const Made& m) { return m.address == 0 && !m.gone; });
}

}  // namespace CoopBongoHands
