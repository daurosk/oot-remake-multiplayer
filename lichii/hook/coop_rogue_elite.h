// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue), P2 build-rogue-elites-0144: elites and champion waves (coord
// reports/design-rogue-hordes.md phase 2, appendix B "P2 elites" / "P2 champion wave"). Pure: no game, no emulator,
// no clock of its own (every call is given its time), tested in tests/lichii/rogue_elite_test.cpp.
// - Elite: from wave kEliteFirstWave on, make-list entry i of wave w is an elite when
//   EliteRoll(seed, w, i) % 100 < min(5 + w, 25) and the budget left covers cost x 3 (an elite spends cost x 3 of it).
//   An elite's life percent is its wave's x 3, its damage percent its wave's x 1.5, each capped as the wave's
//   (protocol kMaxHpPct 500 / kMaxDamagePct 400); its kill gives x 3 its plain XP (CoopRogueWaves::XpOf).
// - Champion wave: w % 5 == 0: the wave's first entry is one champion (a Tier::champion kind whose first wave is
//   reached; its cost from the budget), the rest as usual. The wave clock holds until it is dead, at most
//   kChampionHoldMostMs after the wave began (ChampionClock); a champion wave is never shorter than a wave.
// - The tell (design N4, build-rogue-p2-elites-0145): a lasting effect key of the kind's own ELink user (romfs
//   ELink2/elink2.Product.110.belnk, the user named by its ActorInfo row's ELinkUserName), played once on the enemy
//   with the game's own search and emit (CoopSpawn::Copy::effect) on the maker's game at its ask and on every
//   other game's copy (the made id's kRogueEliteBit). A key is a tell when it is a top-level key of that user whose
//   emitters are a state's (an eye light that holds: PointLight / Wait), not the kind's always-on look (the Freezard's
//   always-on cold air key), not a status (Chemical_*, Condition_*, Petrified, Stun), an attack, its warning (Shout_Omen,
//   OmenLv*, GuardBreak_Omen, AttackSign) or a move's dust, splash or trail. Scan (lane romfs 2026-12-18):
//     Enemy_TorchSlug  Eye_Red        Enm_TorchSlug_PointLight_eye_00 at Eye_4_R, tinted red
//     Enemy_Gibdo      EyeLight_Omen  Enm_ReDead_Omen_WaitEyeLight_00 at Head (its wait's eye glow; the scream's
//     Enemy_ReDead     EyeLight_Omen  warning is the other key Shout_Omen, so it still shows)
//   Every other kind has none and is NEVER an elite (Plan, HasTell): Stalchild, BabyDodongo, Tektite_Red/_Blue,
//   Moblin, Wolfos, Dodongo, Stalfos, Dinolfos, Wolfos_White, Freezard, LikeLike (champions never are).
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace CoopRogueElite {

inline constexpr unsigned kEliteFirstWave = 6;
inline constexpr unsigned kEliteBaseChancePct = 5;   // min(5 + w, 25)
inline constexpr unsigned kEliteMostChancePct = 25;
inline constexpr unsigned kEliteCostTimes = 3;       // the budget an elite takes: cost x 3
inline constexpr unsigned kEliteLifeTimes = 3;       // life x 3
inline constexpr unsigned kEliteDamageTenths = 15;   // damage x 1.5
inline constexpr unsigned kChampionEvery = 5;        // w % 5 == 0
inline constexpr std::uint32_t kChampionHoldMostMs = 90'000;
// design-rogue-bosses B1: a boss wave (CoopRogueWaves::BossWave, boss waves on) holds for its boss this long at most.
inline constexpr std::uint32_t kBossHoldMostMs = 180'000;

// The chance in percent that an entry of wave w is an elite (0 before kEliteFirstWave).
unsigned EliteChancePct(unsigned wave);
// The roll of entry i of wave w (its own splitmix64 draw, apart from Plan's kind stream).
std::uint64_t EliteRoll(std::uint64_t seed, unsigned wave, std::uint32_t index);
// Whether entry i (cost 'cost', 'left' of the budget before it) is an elite.
bool IsElite(std::uint64_t seed, unsigned wave, std::uint32_t index, unsigned cost, unsigned left);
// The budget an entry takes.
inline unsigned Spend(unsigned cost, bool elite) { return elite ? cost * kEliteCostTimes : cost; }

// Whether wave w opens with a champion.
bool ChampionWave(unsigned wave);

// An enemy's percents in the Life step: its wave's (CoopRogueWaves::LifePct / DamagePct), an elite's multiplied.
struct Percents {
    std::uint16_t life = 100;
    std::uint16_t damage = 100;
    bool operator==(const Percents&) const = default;
};
Percents PercentsOf(unsigned wave, bool elite);

// N4: the effect key an elite of 'actor' plays as its tell (the scan's table above); none: never an elite.
std::optional<std::string_view> TellKey(std::string_view actor);
inline bool HasTell(std::string_view actor) { return TellKey(actor).has_value(); }

// The run's wave clock with the champion hold (the run's owner only; a mirror takes the wave from the run state).
// Tick(elapsed) gives the wave: a wave lasts wave_ms; a champion wave until its champion is dead (but at least
// wave_ms) or kChampionHoldMostMs, whichever comes first.
class ChampionClock {
public:
    // A run's clock from its start (wave 1 at elapsed 0).
    void Reset();
    // A new owner (host change) or a clock out of step: 'wave' began at 'elapsed_ms' (no champion seen dead).
    void Resume(std::uint16_t wave, std::uint32_t elapsed_ms);
    std::uint16_t Tick(std::uint32_t elapsed_ms);
    // The champion of 'wave' died (or was given up) at 'elapsed_ms': a hold of that wave ends. Other waves: nothing.
    // design-rogue-bosses B1: 'of' deaths end it (a pair boss: 2), counted per wave.
    void ChampionDone(std::uint16_t wave, std::uint32_t elapsed_ms, unsigned of = 1);
    // design-rogue-bosses B1: the run's boss waves on (trial_run flags): a boss wave holds up to kBossHoldMostMs.
    void SetBosses(bool on) { bosses_ = on; }
    // The longest hold of the current wave.
    std::uint32_t HoldMostMs() const;
    std::uint16_t Wave() const { return wave_; }
    std::uint32_t WaveStartMs() const { return start_ms_; }
    // Whether the current wave is held past its length by a live champion at 'elapsed_ms'.
    bool Holding(std::uint32_t elapsed_ms) const;

private:
    std::uint32_t EndMs() const;
    std::uint16_t wave_ = 1;
    std::uint32_t start_ms_ = 0;
    std::optional<std::uint32_t> done_ms_;
    unsigned downs_ = 0;   // ChampionDone calls this wave
    bool bosses_ = false;  // SetBosses
};

}  // namespace CoopRogueElite
