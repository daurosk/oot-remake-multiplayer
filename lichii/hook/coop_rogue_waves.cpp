// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the wave rules (coop_rogue_waves.h).
#include "coop_rogue_waves.h"

#include <algorithm>
#include <cctype>

#include "coop_rogue_elite.h"

namespace CoopRogueWaves {

namespace {

bool SameNoCase(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y));
           });
}

}  // namespace

const KindRow* FindKind(std::string_view name) {
    constexpr std::string_view kPrefix = "Enemy_";
    for (const KindRow& k : kKinds) {
        if (SameNoCase(name, k.actor) || SameNoCase(name, k.actor.substr(kPrefix.size()))) {
            return &k;
        }
    }
    return nullptr;
}

const BossRow* FindBoss(std::string_view name) {
    constexpr std::string_view kPrefix = "Enemy_";
    for (const BossRow& b : kBossKinds) {
        const std::string_view actor = b.kind.actor;
        const std::string_view bare = actor.substr(actor.find('_', kPrefix.size()) + 1);  // (no Enemy_*Boss_)
        if (SameNoCase(name, actor) || SameNoCase(name, actor.substr(kPrefix.size())) || SameNoCase(name, bare)) {
            return &b;
        }
    }
    return nullptr;
}

const KindRow* RowAt(std::uint8_t kind) {
    if (kind < kKinds.size()) return &kKinds[kind];
    if (IsBossIndex(kind)) return &kBossKinds[kind - kBossIndex0].kind;
    return nullptr;
}

const BossRow* BossAt(std::uint8_t kind) { return IsBossIndex(kind) ? &kBossKinds[kind - kBossIndex0] : nullptr; }

std::optional<std::uint8_t> IndexOf(std::string_view actor) {
    for (std::size_t i = 0; i < kKinds.size(); ++i) {
        if (kKinds[i].actor == actor) return static_cast<std::uint8_t>(i);
    }
    for (std::size_t i = 0; i < kBossKinds.size(); ++i) {
        if (kBossKinds[i].kind.actor == actor) return static_cast<std::uint8_t>(kBossIndex0 + i);
    }
    return std::nullopt;
}

std::size_t BossEntries(const std::vector<Make>& plan) {
    std::size_t n = 0;
    while (n < plan.size() && IsBossIndex(plan[n].kind)) ++n;
    return n;
}

unsigned Budget(unsigned wave, unsigned players) {
    const unsigned w = std::max(1u, wave);
    const unsigned p = std::max(1u, players);
    // (6 + 2 w) is even, so (6 + 2 w)(p + 1) / 2 is exact: the round() of the design's formula.
    return (6 + 2 * w) * (p + 1) / 2 * kWaveRules.horde_times;
}

std::uint64_t SplitMix64(std::uint64_t& state) {
    std::uint64_t z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

std::vector<Make> Plan(std::uint64_t seed, unsigned wave, unsigned players, PlanOptions options) {
    const unsigned w = std::max(1u, wave);
    std::uint64_t rng = seed ^ (static_cast<std::uint64_t>(w) * 0x9E3779B97F4A7C15ull);
    unsigned left = Budget(w, players);
    std::vector<Make> out;
    std::vector<std::uint8_t> fits;
    const auto pick_from = [&](bool champion) -> std::optional<std::uint8_t> {
        fits.clear();
        for (std::size_t i = 0; i < kKinds.size(); ++i) {
            const KindRow& k = kKinds[i];
            if (InPlan(k) && (k.tier == Tier::champion) == champion && k.first_wave <= w && k.cost <= left) {
                fits.push_back(static_cast<std::uint8_t>(i));
            }
        }
        if (fits.empty()) {
            return std::nullopt;
        }
        return fits[SplitMix64(rng) % fits.size()];
    };
    // design-rogue-bosses B1: a boss wave opens with its boss (a pair: two entries, one cost), in place of the champion.
    // Its own draw (another stream than the kinds'), so the rest of the wave is drawn as a champion wave's would be.
    bool boss = false;
    if (options.bosses && BossWave(w)) {
        std::uint64_t boss_rng = seed ^ (static_cast<std::uint64_t>(w) * 0xD1B54A32D192ED03ull);
        std::vector<std::uint8_t> bosses;
        const auto fits = [&](const BossRow& b) {
            return b.kind.first_wave <= w && b.kind.cost <= left && options.arena < 32 &&
                   (b.arenas & (1u << options.arena)) != 0;
        };
        // B3: the arena's own dungeon boss alone when it is on and fits; else the mini-bosses.
        for (std::size_t i = 0; options.arena_boss && i < kBossKinds.size(); ++i) {
            if (kBossKinds[i].arena_boss && fits(kBossKinds[i])) bosses.push_back(static_cast<std::uint8_t>(kBossIndex0 + i));
        }
        const bool arena_boss = !bosses.empty();
        for (std::size_t i = 0; !arena_boss && i < kBossKinds.size(); ++i) {
            if (!kBossKinds[i].arena_boss && fits(kBossKinds[i])) bosses.push_back(static_cast<std::uint8_t>(kBossIndex0 + i));
        }
        if (!bosses.empty()) {
            const std::uint8_t pick = bosses[SplitMix64(boss_rng) % bosses.size()];
            out.push_back({pick, false});
            if (BossAt(pick)->pair) out.push_back({pick, false});
            left -= RowAt(pick)->cost;
            boss = true;
            // B2: 3-4 players from wave 20: a second boss (another kind first), never over kBossRules.most.
            if (!arena_boss && out.size() < kBossRules.most && w >= kBossRules.second_wave &&
                std::max(1u, players) >= kBossRules.second_players) {
                std::vector<std::uint8_t> others;
                for (const std::uint8_t b : bosses) {
                    if (b != pick && !BossAt(b)->pair && RowAt(b)->cost <= left) others.push_back(b);
                }
                std::optional<std::uint8_t> second;
                if (!others.empty()) {
                    second = others[SplitMix64(boss_rng) % others.size()];
                } else if (RowAt(pick)->cost <= left) {
                    second = pick;
                }
                if (second) {
                    out.push_back({*second, false});
                    left -= RowAt(*second)->cost;
                }
            }
        }
    }
    // P2: a champion wave opens with one champion (its cost from the budget; never an elite).
    if (CoopRogueElite::ChampionWave(w) && !boss) {
        if (const auto champion = pick_from(true)) {
            out.push_back({*champion, false});
            left -= kKinds[*champion].cost;
        }
    }
    for (;;) {
        const auto pick = pick_from(false);
        if (!pick) {
            return out;
        }
        const unsigned cost = kKinds[*pick].cost;
        // N4: only a kind with a tell (its own lasting effect key) is ever an elite (coop_rogue_elite.h).
        const bool elite = CoopRogueElite::HasTell(kKinds[*pick].actor) &&
                           CoopRogueElite::IsElite(seed, w, static_cast<std::uint32_t>(out.size()), cost, left);
        out.push_back({*pick, elite});
        left -= CoopRogueElite::Spend(cost, elite);
    }
}

unsigned LifePct(unsigned wave) {
    const unsigned w = std::max(1u, wave);
    return std::min(100 + kWaveRules.life_step_pct * (w - 1), kWaveRules.life_most_pct);
}

unsigned DamagePct(unsigned wave) {
    const unsigned w = std::max(1u, wave);
    return std::min(100 + kWaveRules.damage_step_pct * (w - 1), kWaveRules.damage_most_pct);
}

unsigned XpOf(const KindRow& kind, bool elite, unsigned wave) {
    const unsigned tier = kind.tier == Tier::boss ? kBossRules.xp
                                                  : kWaveRules.tier_xp[static_cast<std::size_t>(kind.tier)];
    const unsigned times = (elite ? kWaveRules.elite_xp : 1u) * tier;
    const unsigned pct = kind.cost * times * LifePct(wave);
    return std::max(1u, (pct + 50) / 100);
}

}  // namespace CoopRogueWaves
