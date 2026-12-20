// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage P2: the combos' shared rules (coop_rogue_combos.h).
#include "coop_rogue_combos.h"

#include <algorithm>
#include <cmath>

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

std::vector<PartOrder> Orders(const Row& row, const Vec3& link, std::optional<float> facing_yaw,
                              const std::vector<Vec3>& foes, std::uint32_t most) {
    std::vector<PartOrder> out;
    const auto parts = Parts(row.id);
    if (parts.empty()) {
        for (const auto& o : CoopRogueEffects::Orders(row, link, facing_yaw, foes, most)) {
            out.push_back(PartOrder{o, row.thing, row.set_off});
        }
        return out;
    }
    for (const Part& p : parts) {
        if (out.size() >= most) {
            break;
        }
        Row r = row;
        r.thing = p.thing;
        r.aim = p.aim;
        r.set_off = p.set_off;
        r.lift_dm = p.lift_dm;
        r.stagger_ms = p.stagger_ms;
        const auto n = std::min<std::uint32_t>(p.count, most - static_cast<std::uint32_t>(out.size()));
        for (auto o : CoopRogueEffects::Orders(r, link, facing_yaw, foes, n)) {
            o.delay_ms += p.delay_ms;
            out.push_back(PartOrder{o, p.thing, p.set_off});
        }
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
