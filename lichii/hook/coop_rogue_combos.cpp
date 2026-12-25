// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage P2: the combos' shared rules (coop_rogue_combos.h).
#include "coop_rogue_combos.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace CoopRogueCombos {

std::span<const Part> Parts(std::string_view id) {
    for (auto parts : {PartsA(id), PartsB(id), PartsC(id)}) {
        if (!parts.empty()) {
            return parts;
        }
    }
    return {};
}

std::uint32_t Count(const Row& row) {
    const auto parts = Parts(row.id);
    if (parts.empty()) {
        return CoopRogueArsenal::At(row, row.count, 1);
    }
    std::uint32_t n = 0;
    for (const Part& p : parts) {
        n += p.count;
    }
    return n;
}

namespace {

// A combo's part as a row of its own (its thing, aim and times; the combo's pct).
Row PartRow(const Row& row, const Part& p) {
    Row r = row;
    r.thing = p.thing;
    r.aim = p.aim;
    r.set_off = p.set_off;
    r.lift_dm = p.lift_dm;
    r.stagger_ms = p.stagger_ms;
    if (row.block == CoopRogueArsenal::Block::area) {
        r.count.fill(p.count);  // (P3: an area row's own count is the enemies its condition takes, a part's its bombs)
    }
    return r;
}

// P1: one part's (or a part-less row's) orders through its carrier. 'count': its own actors; 'most': the room left.
// design-cool-abilities-owner-request-0152 4: a carried thing at the foes with a stagger makes 'count' RINGS, the k-th
// k x stagger_ms later on the same nearest enemies; without one, one bomb on each enemy of the area.
void Carry(const Row& r, int level, const Vec3& link, std::optional<float> facing_yaw, const std::vector<Vec3>& foes,
           std::uint32_t count, std::uint32_t most, std::uint32_t delay_ms, std::vector<PartOrder>& out) {
    const CoopRogueArsenal::Carried c = CoopRogueArsenal::Carrier(r, level);
    if (c.thing.empty() || most == 0) {
        return;  // (a condition-only carrier: nothing made)
    }
    if (c.at_foes) {
        // One on each enemy of the area (never at Link: design 7 "area bombs near Link"); none in reach: none.
        const auto targets = CoopRogueEffects::AreaTargets(link, foes, static_cast<float>(c.radius_dm) / 10.0f,
                                                           CoopRogueArsenal::AreaMost(r, level, count));
        const std::uint32_t rings = CoopRogueArsenal::Rings(r, c) ? count : 1;
        std::uint32_t made = 0;
        for (std::uint32_t ring = 0; ring < rings; ++ring) {
            for (const int t : targets) {
                if (made == most) {
                    return;
                }
                CoopRogueEffects::MakeOrder o;
                o.at = foes[static_cast<std::size_t>(t)];
                o.at[1] += static_cast<float>(r.lift_dm) / 10.0f;
                o.target = t;
                o.delay_ms = delay_ms + ring * r.stagger_ms;
                out.push_back(PartOrder{o, c.thing, c.set_off, c.fuse});
                ++made;
            }
        }
        return;
    }
    Row made = r;
    made.thing = c.thing;
    made.set_off = c.set_off;
    for (auto o : CoopRogueEffects::Orders(made, link, facing_yaw, foes, std::min(most, count))) {
        o.delay_ms += delay_ms;
        out.push_back(PartOrder{o, c.thing, c.set_off, c.fuse});
    }
}

std::uint32_t Room(std::uint32_t most, const std::vector<PartOrder>& out) {
    return most > out.size() ? most - static_cast<std::uint32_t>(out.size()) : 0;
}

}  // namespace

std::vector<PartOrder> Orders(const Row& row, const Vec3& link, std::optional<float> facing_yaw,
                              const std::vector<Vec3>& foes, std::uint32_t most, int level) {
    std::vector<PartOrder> out;
    const auto parts = Parts(row.id);
    if (parts.empty()) {
        // (at the foes: AreaMost enemies, by rings with a stagger; else the fire's count by the row's Aim)
        // (the caller cuts the orders to the room under LiveCap: CoopRogueEffectsGame's fire)
        const bool at_foes = CoopRogueArsenal::Carrier(row, level).at_foes;
        Carry(row, level, link, facing_yaw, foes, most, at_foes ? std::numeric_limits<std::uint32_t>::max() : most, 0, out);
        return out;
    }
    for (const Part& p : parts) {
        if (out.size() >= most) {
            break;
        }
        Carry(PartRow(row, p), level, link, facing_yaw, foes, p.count, Room(most, out), p.delay_ms, out);
    }
    return out;
}

std::vector<Area> Areas(const Row& row, int level, std::uint32_t of_pct) {
    std::vector<Area> out;
    const auto add = [&out](const CoopRogueArsenal::Carried& c, std::uint32_t most) {
        if (c.cond < 0 || c.radius_dm == 0 || most == 0) {
            return;
        }
        for (Area& a : out) {
            if (a.cond == c.cond) {
                a.radius_dm = std::max(a.radius_dm, c.radius_dm);
                a.most = std::max(a.most, most);
                return;
            }
        }
        out.push_back(Area{c.cond, c.radius_dm, most});
    };
    const auto parts = Parts(row.id);
    if (parts.empty() || row.block == CoopRogueArsenal::Block::area) {  // (P3: an area row's condition is its own)
        add(CoopRogueArsenal::Carrier(row, level, of_pct),
            CoopRogueArsenal::AreaMost(row, level, CoopRogueArsenal::At(row, row.count, level), of_pct));
        return out;
    }
    for (const Part& p : parts) {
        const Row r = PartRow(row, p);
        add(CoopRogueArsenal::Carrier(r, level, of_pct), CoopRogueArsenal::AreaMost(r, level, p.count, of_pct));
    }
    return out;
}

bool Ready(const Row& combo, int level_a, int level_b) {
    if (combo.kind != CoopRogueArsenal::Kind::combo) {
        return false;
    }
    const Row* a = CoopRogueArsenal::Find(combo.partner_a);
    const Row* b = CoopRogueArsenal::Find(combo.partner_b);
    return a != nullptr && b != nullptr && Ready(level_a, a->max_level, level_b, b->max_level);
}

Saved Embrace(std::int32_t life, std::int32_t took) {
    if (life <= 0 || took < life) {
        return Saved{took, false};
    }
    return Saved{std::max(0, life - kEmbraceQuarters), true};
}

bool IronDrops(std::uint64_t n, std::uint32_t every) {
    return every != 0 && n != 0 && n % every == 0;
}

std::optional<Vec3> Pull(const Vec3& drop, const Vec3& link, float reach_m, float step_m) {
    const float dx = link[0] - drop[0], dy = link[1] - drop[1], dz = link[2] - drop[2];
    const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!std::isfinite(d) || d > reach_m || d <= kMagnetNearM) {
        return std::nullopt;
    }
    const float t = std::min(step_m, d - kMagnetNearM) / d;
    return Vec3{drop[0] + dx * t, drop[1] + dy * t, drop[2] + dz * t};
}

Vec3 Stride(const Vec3& before, const Vec3& now, std::uint32_t pct) {
    const float dx = now[0] - before[0], dz = now[2] - before[2];
    const float d = std::sqrt(dx * dx + dz * dz);
    if (pct <= 100 || !std::isfinite(d) || d < kStrideLeastM || d > kStrideMostM) {
        return Vec3{0.0f, 0.0f, 0.0f};
    }
    const float k = static_cast<float>(pct - 100) / 100.0f;
    return Vec3{dx * k, 0.0f, dz * k};
}

}  // namespace CoopRogueCombos
