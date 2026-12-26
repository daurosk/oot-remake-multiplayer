// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue), the wave rules (coord reports/design-rogue-hordes.md section 3 and appendix
// A + B; P0 build-rogue-p0-spawn). Pure: no game, no emulator, no clock. One table of kinds (kKinds) and one of the
// wave numbers (kWaveRules); everything else is worked out from those two, the same in every game:
// - Budget(w, p) = round((6 + 2 w) x (1 + 0.5 (p - 1))) x horde_times (build-trial-horde-5x-0144: 5, the owner's
//   "about 5x the enemies" of rc-0144-3).
// - Plan(seed, w, p): the make list of wave w, a splitmix64 stream of (seed ^ w x golden): pick uniformly among the
//   kinds whose first wave is <= w and whose cost fits what is left, until nothing fits. The list's order is the make
//   order (made_index counts into it).
// - LifePct / DamagePct of an enemy made in wave w, XpOf a kill (cost x tier x LifePct, elite x 3).
// P0 only uses the kinds (the dev command "/rogue make <N> <kind>"); P1's director uses the rest.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

namespace CoopRogueWaves {

enum class Tier : std::uint8_t { small, medium, heavy, champion, boss };

// One row of appendix A. phase 1: a v1 kind; phase 2: added by P2 (build-rogue-elites-0144: the three medium kinds
// and the three champions). Plan uses both from first_wave on (InPlan); champions only as a champion wave's first.
// phase 0: a kind kept for its index and the dev command only, never planned (no wave, no DayKind swap).
struct KindRow {
    std::string_view actor;  // the game's actor name (Pack/Actor/<actor>.pack)
    std::uint16_t cost = 1;
    std::uint16_t first_wave = 1;
    Tier tier = Tier::small;
    float apart_m = 2.0f;  // ApartFor: the least distance to any other enemy or spot taken this pulse
    std::uint8_t phase = 1;
    // fix-trial-spawns-powers-0152: it waits under the ground (its 'WaitUnderGround') until a Link comes near. Made kAimM
    // (15 m) away it stays there and holds a place of the live cap: PickSpot takes the nearest allowed spot for it.
    bool buried = false;
};

// Appendix A (design-rogue-hordes-appendix.md "A. Kinds"), in its order.
inline constexpr std::array<KindRow, 18> kKinds{{
    {"Enemy_Stalchild", 1, 1, Tier::small, 2.0f, 1},
    {"Enemy_BabyDodongo", 1, 1, Tier::small, 2.0f, 1, true},
    {"Enemy_Tektite_Red", 1, 2, Tier::small, 2.5f, 1},
    {"Enemy_Tektite_Blue", 2, 4, Tier::small, 2.5f, 1},
    {"Enemy_TorchSlug", 2, 3, Tier::medium, 2.5f, 1},
    // fix-trial-guards-idle-0144: phase 0, never planned. The spear Moblin is the game's rail guard (Sacred Forest
    // Meadow): its brain (Moblin.brain.Patrol.module) starts its only attack, the rush, when the player is within
    // MoblinParam TargetOnRailDistance (2 m) of its patrol rail (QueryActorGetNearestPointOnRail /
    // QueryMathCalcSquaredDistancePointToLine). One made by name has no rail, so it stood in Wait for the whole wave.
    // The row stays (indices are on the wire; "/rogue make Moblin" still makes one).
    {"Enemy_Moblin", 3, 3, Tier::medium, 3.5f, 0},
    {"Enemy_Wolfos", 3, 4, Tier::medium, 3.5f, 1},
    {"Enemy_Dodongo", 3, 5, Tier::medium, 3.5f, 1},
    {"Enemy_Gibdo", 3, 6, Tier::medium, 3.5f, 1},
    {"Enemy_Stalfos", 5, 6, Tier::heavy, 3.5f, 1},
    {"Enemy_Dinolfos", 5, 8, Tier::heavy, 3.5f, 1},
    {"Enemy_Wolfos_White", 4, 9, Tier::heavy, 3.5f, 1},
    {"Enemy_ReDead", 3, 7, Tier::medium, 2.5f, 2},
    {"Enemy_Freezard", 3, 8, Tier::medium, 2.5f, 2},
    {"Enemy_LikeLike", 3, 9, Tier::medium, 2.5f, 2},
    {"Enemy_IronKnuckle_Black", 10, 5, Tier::champion, 3.5f, 2},
    {"Enemy_IronKnuckle_Silver", 10, 10, Tier::champion, 3.5f, 2},
    {"Enemy_IronKnuckle_White", 10, 15, Tier::champion, 3.5f, 2},
}};

// design-rogue-bosses: a boss wave's mini-boss (a real game mini-boss made by name, run by the boss owner model;
// spawn_guard kTrialBosses holds the same names). kind.first_wave: its first boss wave; pair: the game's own pair
// fight (two of it make one entry, one budget); arenas: bit (1 << CoopRogueArena id) of each arena it may rise in.
inline constexpr std::uint32_t kAllArenas = 0xffffffffu;
struct BossRow {
    KindRow kind;
    bool pair = false;
    std::uint32_t arenas = kAllArenas;
    bool arena_boss = false;  // B3: the arena's own dungeon boss (PlanOptions::arena_boss only, in place of the others)
};
// The B0 candidates (coord reports/design-rogue-bosses.md section 2 "Kinds"); a kind the owner's B0 check fails is
// taken out here (and from spawn_guard kTrialBosses). Big Octo is bound to its water arena (it circles a centre its own
// query computes): no Trial arena holds that water, so it rises in none until B0 proves otherwise.
// B3 (optional proof, off by default): BarinadeStage's and GanondorfStage's own dungeon boss, made by name at the
// stage's start area with no boot event (no intro, no death scene: coop_rogue_boss.h), from wave 30 in its arena only.
inline constexpr std::array<BossRow, 6> kBossKinds{{
    {{"Enemy_MiddleBoss_Lizalfos", 10, 10, Tier::boss, 6.0f, 3}, true, kAllArenas, false},
    {{"Enemy_MiddleBoss_FlareDancer", 12, 20, Tier::boss, 6.0f, 3}, false, kAllArenas, false},
    {{"Enemy_MiddleBoss_Poe_Meg", 12, 30, Tier::boss, 6.0f, 3}, false, kAllArenas, false},
    {{"Enemy_MiddleBoss_BigOcto", 15, 30, Tier::boss, 8.0f, 3}, false, 0u, false},
    {{"Enemy_DungeonBoss_Barinade", 20, 30, Tier::boss, 10.0f, 3}, false, 1u << 0, true},
    {{"Enemy_DungeonBoss_Ganondorf", 20, 30, Tier::boss, 10.0f, 3}, false, 1u << 1, true},
}};
// The boss row of an actor name, or of a dev command's kind ("FlareDancer", "MiddleBoss_FlareDancer"); any case.
const BossRow* FindBoss(std::string_view name);

// B1: one index space for a make list entry (Make::kind, the director's kind): kKinds' rows, then kBossKinds' from
// kBossIndex0 on.
inline constexpr std::size_t kBossIndex0 = kKinds.size();
inline constexpr std::size_t kAllKinds = kKinds.size() + kBossKinds.size();
static_assert(kAllKinds <= 255, "a kind index is a u8");
inline constexpr bool IsBossIndex(std::uint8_t kind) { return kind >= kBossIndex0 && kind < kAllKinds; }
// The row of an index (nothing past kAllKinds), its boss row (a boss index only).
const KindRow* RowAt(std::uint8_t kind);
const BossRow* BossAt(std::uint8_t kind);
// The index of an actor name: a wave kind or a boss (nothing for any other).
std::optional<std::uint8_t> IndexOf(std::string_view actor);
// design-rogue-bosses: the boss waves' numbers (tuned only here).
struct BossRules {
    unsigned every = 10;           // B1: a boss wave every 10th wave (10, 20, ...)
    unsigned second_wave = 20;     // B2: a second boss from this boss wave on ...
    unsigned second_players = 3;   // ... with at least this many players (3-4)
    std::size_t most = 2;          // B2: never more boss entries in a wave (the server's trial_boss live cap)
    // build-trial-xp-strength-0152: a boss kill gives cost x 10 x LifePct(wave) / 100 (XpOf; was cost x 3).
    unsigned xp = 10;
};
inline constexpr BossRules kBossRules{};
inline constexpr unsigned kBossEvery = kBossRules.every;
inline constexpr bool BossWave(unsigned wave) { return wave >= kBossEvery && wave % kBossEvery == 0; }

// Appendix B, the design numbers (tuned only here).
struct WaveRules {
    std::uint64_t wave_ms = 30'000;      // a wave's length; the clock never waits for kills (but a champion wave)
    // build-trial-horde-5x-0144: 1.5 s (was 3 s): 5x the entries are asked over the same 30 s wave, still at most
    // per_pulse a pulse (so never more creates a frame), up to 80 a wave a game.
    std::uint64_t pulse_ms = 1'500;      // a run's pulse (P1; P0's dev command pulses every 500 ms)
    unsigned per_pulse = 4;              // asks a pulse (CoopSpawn::Director::kMaxCallsPerFrame)
    // build-trial-horde-5x-0144: the awake caps are the spawn code's own live caps (CoopRogueSpawn::Spawner::kMostLive
    // 32 in a sealed room, kMostLiveField 48 in Hyrule Field, F1), not the night horde's 18 (Horde::kMostAlive).
    std::size_t live_cap = 32;           // a sealed room
    std::size_t live_cap_field = 48;     // a field (circle) arena
    unsigned horde_times = 5;            // Budget x 5 (build-trial-horde-5x-0144)
    unsigned life_step_pct = 10;         // LifePct: +10 a wave
    unsigned life_most_pct = 500;        // protocol kMaxHpPct
    unsigned damage_step_pct = 5;        // DamagePct: +5 a wave
    unsigned damage_most_pct = 400;      // protocol kMaxDamagePct
    // build-trial-xp-strength-0152 (owner 12-20: "harder enemies should give more xp than weaker ones"): XpOf a kill =
    // cost x tier_xp[tier] x LifePct(wave) / 100 (rounded, at least 1) x elite_xp for an elite (bosses: BossRules::xp).
    std::array<unsigned, 4> tier_xp{1, 2, 4, 6};  // small, medium, heavy, champion
    unsigned elite_xp = 3;               // an elite: x 3 (was cost x 5 flat)
};
inline constexpr WaveRules kWaveRules{};

// Whether Plan makes a row (phase 1 and P2's phase 2 rows).
inline constexpr bool InPlan(const KindRow& k) { return k.phase == 1 || k.phase == 2; }

// The row of an actor name ("Enemy_Moblin"), or of a P0 command's kind without the prefix ("Moblin"); any case.
const KindRow* FindKind(std::string_view name);

// Appendix B: round((6 + 2 w) x (1 + 0.5 (p - 1))) x horde_times; w and p below 1 count as 1.
unsigned Budget(unsigned wave, unsigned players);

struct Make {
    std::uint8_t kind = 0;  // index into kKinds (or a boss index, RowAt)
    bool elite = false;     // P2 (coop_rogue_elite.h): life x 3, damage x 1.5, cost x 3 of the budget, xp x 3 (XpOf)
};
// design-rogue-bosses B1: the host's run (trial_run flags kFlagBosses) and its arena; every game plans with the same.
struct PlanOptions {
    bool bosses = false;    // boss waves on
    std::uint8_t arena = 0; // CoopRogueArena id (a boss rises only in its arenas mask)
    bool arena_boss = false;  // B3: the arena's own dungeon boss on its boss waves (trial_run flags kFlagArenaBoss)
};
// The wave's make list (appendix B "Plan"); never over Budget (an elite counts cost x 3), never a kind before its
// first wave; a champion wave (CoopRogueElite::ChampionWave) opens with one champion, which no other entry is.
// B1: with bosses on, a boss wave (BossWave) opens with a boss instead (one picked by the seed among kBossKinds whose
// first wave is reached and whose arenas mask holds the arena; a pair kind is two entries of one cost); no boss fits:
// the champion as before. B2: from kBossRules.second_wave with second_players or more, a second boss (another kind
// when one fits, else the same; its cost from the budget too) unless the first is a pair: at most kBossRules.most.
// B3: with arena_boss on, a boss wave whose arena has its own dungeon boss (first wave reached) brings it alone.
std::vector<Make> Plan(std::uint64_t seed, unsigned wave, unsigned players, PlanOptions options = {});
// How many of a plan's first entries are its bosses.
std::size_t BossEntries(const std::vector<Make>& plan);

// splitmix64 (the stream Plan draws from).
std::uint64_t SplitMix64(std::uint64_t& state);

unsigned LifePct(unsigned wave);
unsigned DamagePct(unsigned wave);
// A kill's XP: the kind's cost x its tier's times x the life of its wave (an enemy made in wave w has LifePct(w)), x 3
// an elite. The same rule for every seat (the director's Kill counts every death, host and guests alike).
unsigned XpOf(const KindRow& kind, bool elite, unsigned wave);

}  // namespace CoopRogueWaves
