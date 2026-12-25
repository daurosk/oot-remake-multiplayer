// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Effect Runner's pure rules (coop_rogue_effects.h).
#include "coop_rogue_effects.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace CoopRogueEffects {

std::size_t LiveCap(std::size_t players) {
    const std::size_t others = players > 1 ? players - 1 : 1;
    return std::max<std::size_t>(1, kCapAll / others);
}

Runner::Armed Runner::Arm(std::string_view id, int level) {
    const Row* row = CoopRogueArsenal::Find(id);
    if (row == nullptr) {
        return Armed::unknown;
    }
    if (!(row->live || row->trial) ||
        (row->block != CoopRogueArsenal::Block::make && row->block != CoopRogueArsenal::Block::area)) {
        return Armed::not_live;  // (P0a / P0b: only make (P1: and area) rows the table marks live, or trial for their proof)
    }
    for (Entry& e : armed_) {
        if (e.row == row) {
            e.level = CoopRogueArsenal::ClampLevel(*row, level);  // (its timer runs on)
            return Armed::ok;
        }
    }
    if (armed_.size() >= kMakeSlots) {
        return Armed::full;
    }
    armed_.push_back(Entry{row, CoopRogueArsenal::ClampLevel(*row, level), std::nullopt});
    return Armed::ok;
}

void Runner::Disarm() {
    armed_.clear();
    next_ = 0;
}

void Runner::Disarm(std::string_view id) {
    std::erase_if(armed_, [id](const Entry& e) { return e.row->id == id; });
    if (next_ >= armed_.size()) {
        next_ = 0;
    }
}

std::uint32_t Runner::Cooldown(std::string_view id) const {
    for (const Entry& e : armed_) {
        if (e.row->id == id) {
            return static_cast<std::uint32_t>(
                static_cast<std::uint64_t>(CoopRogueArsenal::At(*e.row, e.row->cooldown_ms, e.level)) *
                cooldown_permille_ / 1000);
        }
    }
    return 0;
}

int Runner::Level(std::string_view id) const {
    for (const Entry& e : armed_) {
        if (e.row->id == id) {
            return e.level;
        }
    }
    return 0;
}

bool Runner::Wants(std::uint32_t Row::*pct) const {
    return std::any_of(armed_.begin(), armed_.end(), [pct](const Entry& e) { return e.row->*pct != 0; });
}

std::string Runner::Show() const {
    std::string out;
    for (const Entry& e : armed_) {
        out += (out.empty() ? "" : ", ") + std::string(e.row->id) + " " + std::to_string(e.level);
    }
    return out;
}

void Runner::Poke() {
    for (Entry& e : armed_) {
        if (e.row->on_ward_hit) {
            e.poked = true;
        }
    }
}

void Runner::Rearm(std::uint64_t now_ms) {
    for (Entry& e : armed_) {
        e.last = now_ms;
    }
}

void Runner::Retry(std::string_view id, std::uint64_t now_ms) {
    const std::uint64_t cooldown = Cooldown(id);
    for (Entry& e : armed_) {
        if (e.row->id == id && cooldown > kRetryMs) {
            const std::uint64_t back = cooldown - kRetryMs;
            e.last = now_ms - std::min(now_ms, back);
        }
    }
}

std::optional<Fire> Runner::Step(std::uint64_t now_ms, const Hold& hold, std::size_t live, std::size_t cap,
                                 std::size_t orbit) {
    if (armed_.empty() || hold.Any()) {
        return std::nullopt;
    }
    const std::size_t shared_room = Room(live, orbit, cap);
    const std::size_t circle_room = kCapAll - std::min(live - std::min(orbit, live), kCapAll);
    for (std::size_t n = 0; n < armed_.size(); ++n) {
        const std::size_t i = (next_ + n) % armed_.size();
        Entry& e = armed_[i];
        const Row& row = *e.row;
        const auto cooldown = static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(CoopRogueArsenal::At(row, row.cooldown_ms, e.level)) * cooldown_permille_ / 1000);
        if ((row.on_ward && !ward_) || (row.on_ward_hit && !e.poked) || (e.last && now_ms - *e.last < cooldown) ||
            hold.Holds(row)) {
            continue;  // (P2: a ward combo waits on its ward; a poke waits out the least gap; phase C: a row that
                       // rests in a form; each kept)
        }
        const std::size_t room = row.aim == CoopRogueArsenal::Aim::orbit ? circle_room : shared_room;
        if (room == 0 && CoopRogueArsenal::Carrier(row, e.level).cond < 0) {
            continue;  // (over the cap: skipped, its timer kept ready; P1: a condition row fires, its make skipped)
        }
        e.poked = false;
        Fire f;
        f.row = e.row;
        f.level = e.level;
        f.count = std::min<std::uint32_t>(CoopRogueArsenal::At(row, row.count, e.level) + extra_ +
                                              (row.aim == CoopRogueArsenal::Aim::orbit ? 0 : burst_),
                                          static_cast<std::uint32_t>(room));
        f.pct = CoopRogueArsenal::At(row, row.pct, e.level);
        e.last = now_ms;
        next_ = (i + 1) % armed_.size();
        return f;
    }
    return std::nullopt;
}

std::optional<From> FireFrom(bool in_form, const Vec3& link, std::optional<float> link_yaw,
                             const std::optional<Vec3>& form, std::optional<float> form_yaw) {
    if (!in_form) {
        return From{link, link_yaw};
    }
    if (!form || !std::isfinite((*form)[0]) || !std::isfinite((*form)[1]) || !std::isfinite((*form)[2])) {
        return std::nullopt;  // (never our hidden Link's place while formed)
    }
    return From{*form, form_yaw};
}

namespace {

float Dist(const Vec3& a, const Vec3& b) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

bool Finite(const Vec3& v) {
    return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]);
}

// Foes within kAimRangeM of `link`, nearest first (ties: list order): their indices.
std::vector<int> Near(const Vec3& link, const std::vector<Vec3>& foes) {
    std::vector<std::pair<float, int>> in;
    for (std::size_t i = 0; i < foes.size(); ++i) {
        if (!Finite(foes[i])) {
            continue;
        }
        const float d = Dist(link, foes[i]);
        if (d <= kAimRangeM) {
            in.emplace_back(d, static_cast<int>(i));
        }
    }
    std::stable_sort(in.begin(), in.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<int> out;
    out.reserve(in.size());
    for (const auto& p : in) {
        out.push_back(p.second);
    }
    return out;
}

// The k-th side step: 0, +1, -1, +2, -2 ... spreads.
float Side(std::uint32_t round) {
    if (round == 0) {
        return 0.0f;
    }
    const float step = static_cast<float>((round + 1) / 2) * kSpreadM;
    return (round % 2 == 1) ? step : -step;
}

}  // namespace

std::vector<int> Targets(const Vec3& link, const std::vector<Vec3>& foes, std::uint32_t count) {
    const std::vector<int> near = Near(link, foes);
    std::vector<int> out;
    for (std::uint32_t k = 0; k < count; ++k) {
        out.push_back(near.empty() ? -1 : near[k % near.size()]);
    }
    return out;
}

std::vector<int> AreaTargets(const Vec3& at, const std::vector<Vec3>& foes, float radius_m, std::uint32_t most) {
    std::vector<std::pair<float, int>> in;
    for (std::size_t i = 0; i < foes.size(); ++i) {
        if (!Finite(foes[i]) || !Finite(at)) {
            continue;
        }
        const float d = Dist(at, foes[i]);
        if (d <= radius_m) {
            in.emplace_back(d, static_cast<int>(i));
        }
    }
    std::stable_sort(in.begin(), in.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<int> out;
    for (const auto& p : in) {
        if (out.size() >= most) {
            break;
        }
        out.push_back(p.second);
    }
    return out;
}

std::vector<Vec3> Places(const Vec3& link, std::optional<float> facing_yaw, const std::vector<Vec3>& foes,
                         std::uint32_t count) {
    const std::vector<int> near = Near(link, foes);
    const float yaw = facing_yaw && std::isfinite(*facing_yaw) ? *facing_yaw : 0.0f;
    const float fx = std::sin(yaw), fz = std::cos(yaw);  // Link's forward (rows[2], rows[8])
    std::vector<Vec3> out;
    out.reserve(count);
    for (std::uint32_t k = 0; k < count; ++k) {
        if (near.empty()) {
            // Ahead of Link's feet; more than one: side by side across his forward.
            const float side = Side(k);
            out.push_back({link[0] + fx * kAheadM + fz * side, link[1], link[2] + fz * kAheadM - fx * side});
            continue;
        }
        const Vec3& foe = foes[static_cast<std::size_t>(near[k % near.size()])];
        const auto round = static_cast<std::uint32_t>(k / near.size());
        // Toward Link from the enemy (flat); an enemy on Link's feet: Link's own backward.
        float dx = link[0] - foe[0], dz = link[2] - foe[2];
        float flat = std::sqrt(dx * dx + dz * dz);
        if (flat < 1e-3f) {
            dx = -fx;
            dz = -fz;
            flat = 0.0f;
        } else {
            dx /= flat;
            dz /= flat;
        }
        const float front = std::min(kInFrontM, flat);
        const float side = Side(round);
        out.push_back({foe[0] + dx * front + dz * side, foe[1], foe[2] + dz * front - dx * side});
    }
    return out;
}

Vec3 OrbitAt(const Vec3& centre, float phase, std::uint64_t ms) {
    const float a = phase + 6.28318530718f * static_cast<float>(ms % kOrbitTurnMs) / static_cast<float>(kOrbitTurnMs);
    return {centre[0] + std::sin(a) * kOrbitM, centre[1], centre[2] + std::cos(a) * kOrbitM};
}

std::vector<Circle> CirclesOf(std::uint8_t player, const std::vector<std::pair<const Row*, int>>& owned,
                              std::uint32_t extra) {
    std::vector<Circle> out;
    for (const auto& [row, level] : owned) {
        if (row == nullptr || level <= 0 || row->block != CoopRogueArsenal::Block::make ||
            row->aim != CoopRogueArsenal::Aim::orbit || row->thing == "Obj_Fairy") {
            continue;
        }
        const std::uint32_t count = std::min<std::uint32_t>(CoopRogueArsenal::At(*row, row->count, level) + extra,
                                                            static_cast<std::uint32_t>(kCapAll));
        if (count != 0) {
            out.push_back(Circle{player, row, count});
        }
    }
    return out;
}

std::vector<CircleCopy> CircleCopies(const std::vector<Circle>& circles, std::size_t most) {
    std::vector<CircleCopy> out;
    for (std::uint32_t k = 0; k < kCapAll; ++k) {
        for (const Circle& c : circles) {
            if (k < c.count && out.size() < most) {
                out.push_back(CircleCopy{c.player, c.row, k, c.count});
            }
        }
    }
    return out;
}

bool Moved(const Vec3& before, const Vec3& now) {
    const float x = now[0] - before[0], z = now[2] - before[2];
    const float d = std::sqrt(x * x + z * z);
    return std::isfinite(d) && d >= kMovedLeastM && d <= kMovedMostM;
}

std::vector<int> Touches::Due(const std::vector<Vec3>& copies, const std::vector<Vec3>& foes,
                              const std::vector<std::uint64_t>& keys, float touch_m, std::uint32_t gap_ms,
                              std::uint64_t now_ms) {
    std::erase_if(last_, [now_ms](const auto& kv) { return now_ms - kv.second > kForgetMs; });
    std::vector<int> out;
    for (std::size_t i = 0; i < foes.size() && i < keys.size(); ++i) {
        const bool near = std::any_of(copies.begin(), copies.end(),
                                      [&](const Vec3& c) { return Dist(c, foes[i]) <= touch_m; });
        if (!near) {
            continue;
        }
        if (const auto it = last_.find(keys[i]); it != last_.end() && now_ms - it->second < gap_ms) {
            continue;  // (touched within its gap)
        }
        last_[keys[i]] = now_ms;
        out.push_back(static_cast<int>(i));
    }
    return out;
}

std::array<float, 9> YawMatrix(float yaw) {
    const float s = std::sin(yaw), c = std::cos(yaw);
    return {c, 0.0f, s, 0.0f, 1.0f, 0.0f, -s, 0.0f, c};
}

std::vector<MakeOrder> Orders(const Row& row, const Vec3& link, std::optional<float> facing_yaw,
                          const std::vector<Vec3>& foes, std::uint32_t count) {
    using CoopRogueArsenal::Aim;
    const float yaw = facing_yaw && std::isfinite(*facing_yaw) ? *facing_yaw : 0.0f;
    std::vector<MakeOrder> out(count);
    switch (row.aim) {
    case Aim::at_foe: {
        const auto places = Places(link, facing_yaw, foes, count);
        const auto targets = Targets(link, foes, count);
        for (std::uint32_t k = 0; k < count; ++k) {
            out[k].at = places[k];
            out[k].target = targets[k];
        }
        break;
    }
    case Aim::at_link:
        for (MakeOrder& o : out) {
            o.at = link;
        }
        break;
    case Aim::ring:
        for (std::uint32_t k = 0; k < count; ++k) {
            const float a = yaw + 6.28318530718f * static_cast<float>(k) / static_cast<float>(count);
            out[k].at = {link[0] + std::sin(a) * kRingM, link[1], link[2] + std::cos(a) * kRingM};
        }
        break;
    case Aim::orbit:
        // P2: evenly round the circle, the first ahead of Link (the Runner turns them each frame: OrbitAt).
        for (std::uint32_t k = 0; k < count; ++k) {
            out[k].phase = yaw + 6.28318530718f * static_cast<float>(k) / static_cast<float>(count);
            out[k].at = OrbitAt(link, out[k].phase, 0);
        }
        break;
    case Aim::toward_foe: {
        const std::vector<int> near = Near(link, foes);
        for (std::uint32_t k = 0; k < count; ++k) {
            float dx = std::sin(yaw), dz = std::cos(yaw);
            std::uint32_t round = k;
            if (!near.empty()) {
                const int t = near[k % near.size()];
                round = static_cast<std::uint32_t>(k / near.size());
                const Vec3& foe = foes[static_cast<std::size_t>(t)];
                const float fx = foe[0] - link[0], fz = foe[2] - link[2];
                const float flat = std::sqrt(fx * fx + fz * fz);
                if (flat >= 1e-3f) {
                    dx = fx / flat;
                    dz = fz / flat;
                }
                out[k].target = t;
            }
            const float side = Side(round);
            out[k].at = {link[0] + dx * kOutM + dz * side, link[1], link[2] + dz * kOutM - dx * side};
            out[k].yaw = std::atan2(dx, dz);
        }
        break;
    }
    }
    for (std::uint32_t k = 0; k < count; ++k) {
        out[k].at[1] += static_cast<float>(row.lift_dm) / 10.0f;
        out[k].delay_ms = k * row.stagger_ms;
    }
    return out;
}

std::int32_t Scaled(std::int32_t sum, std::uint32_t pct) {
    if (sum <= 0 || pct == 100) {
        return sum;
    }
    const double v = std::floor(static_cast<double>(sum) * pct / 100.0 + 0.5);
    const double capped = std::min(v, 2147483647.0);
    return std::max<std::int32_t>(1, static_cast<std::int32_t>(capped));
}

void Attribution::Made(std::uint64_t actor, std::uint64_t fire, std::uint32_t pct, std::uint32_t frozen_pct,
                       std::uint32_t stunned_pct) {
    if (actor != 0) {
        made_[actor] = Entry{fire, pct, frozen_pct, stunned_pct};
    }
}

void Attribution::Gone(std::uint64_t actor) {
    made_.erase(actor);
}

Judged Attribution::Judge(std::uint64_t life, std::uint64_t attacker, std::int32_t sum, std::uint64_t our_link_life,
                          bool pvp, bool frozen, bool stunned) const {
    Judged j;
    j.sum = sum;
    if (attacker == 0 || sum <= 0) {
        return j;
    }
    const auto it = made_.find(attacker);
    if (it == made_.end()) {
        return j;  // an enemy's (or anything else's) hit: the game's own, untouched
    }
    j.fire = it->second.fire;
    if (life != 0 && life == our_link_life) {
        if (pvp) {
            j.why = Judged::Why::pvp;  // PvP on: our blast is a native hit like any bomb (design 4.4)
            return j;
        }
        j.why = Judged::Why::self_dropped;
        j.sum = 0;
        return j;
    }
    j.why = Judged::Why::enemy_hit;
    j.shattered = frozen && it->second.frozen_pct != 0;  // (P2c shatter: a frozen enemy takes the row's frozen_pct)
    std::uint32_t pct = j.shattered ? it->second.frozen_pct : it->second.pct;
    if (stunned && it->second.stunned_pct != 0) {  // (P3 thunderclap; one rounding, as every row's percent)
        j.stunned = true;
        pct = pct * it->second.stunned_pct / 100;
    }
    j.sum = Scaled(sum, pct);
    return j;
}

namespace {

std::vector<std::string_view> Words(std::string_view text) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < text.size()) {
        while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
        std::size_t j = i;
        while (j < text.size() && text[j] != ' ' && text[j] != '\t') ++j;
        if (j > i) out.push_back(text.substr(i, j - i));
        i = j;
    }
    return out;
}

}  // namespace

std::optional<Command> ParseCommand(std::string_view text) {
    const std::vector<std::string_view> w = Words(text);
    if (w.empty() || w[0] != "/rogue") {
        return std::nullopt;
    }
    Command c;
    if (w.size() == 1) {
        c.kind = Command::Kind::show;
        return c;
    }
    if (w[1] == "wave" && w.size() == 2) {
        c.kind = Command::Kind::wave;
        return c;
    }
    if (w[1] == "off" && w.size() == 2) {
        c.kind = Command::Kind::off;
        return c;
    }
    if (w[1] != "effect" || w.size() < 3 || w.size() > 4) {
        c.kind = Command::Kind::bad;
        return c;
    }
    if (w[2] == "off" && w.size() == 3) {
        c.kind = Command::Kind::off;
        return c;
    }
    c.kind = Command::Kind::effect;
    c.id = std::string(w[2]);
    if (w.size() == 4) {
        const std::string_view l = w[3];
        if (l.size() != 1 || l[0] < '1' || l[0] > '0' + CoopRogueArsenal::kMaxLevel) {
            c.kind = Command::Kind::bad;
            return c;
        }
        c.level = l[0] - '0';
    }
    return c;
}

std::string Usage() {
    return "rogue (dev): /rogue effect <id> [level 1-5], /rogue effect off, /rogue wave, /rogue pick, /rogue offer <card id>; ids: " + [] {
        std::string ids;
        for (const Row& r : CoopRogueArsenal::kRows) {
            if (r.live || r.trial) ids += (ids.empty() ? "" : ", ") + std::string(r.id) + (r.trial ? " (P0b trial)" : "");
        }
        return ids;
    }();
}

}  // namespace CoopRogueEffects
