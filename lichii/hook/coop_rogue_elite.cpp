// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, elites and champion waves (coop_rogue_elite.h; design-rogue-hordes P2).
#include "coop_rogue_elite.h"

#include <algorithm>

#include "coop_rogue_waves.h"

namespace CoopRogueElite {

unsigned EliteChancePct(unsigned wave) {
    if (wave < kEliteFirstWave) {
        return 0;
    }
    return std::min(kEliteBaseChancePct + wave, kEliteMostChancePct);
}

std::uint64_t EliteRoll(std::uint64_t seed, unsigned wave, std::uint32_t index) {
    std::uint64_t state = seed ^ (static_cast<std::uint64_t>(wave) * 0x9E3779B97F4A7C15ull) ^
                          ((static_cast<std::uint64_t>(index) + 1) * 0xD1B54A32D192ED03ull);
    return CoopRogueWaves::SplitMix64(state);
}

bool IsElite(std::uint64_t seed, unsigned wave, std::uint32_t index, unsigned cost, unsigned left) {
    const unsigned chance = EliteChancePct(wave);
    if (chance == 0 || cost * kEliteCostTimes > left) {
        return false;
    }
    return EliteRoll(seed, wave, index) % 100 < chance;
}

bool ChampionWave(unsigned wave) { return wave >= kChampionEvery && wave % kChampionEvery == 0; }

Percents PercentsOf(unsigned wave, bool elite) {
    unsigned life = CoopRogueWaves::LifePct(wave);
    unsigned damage = CoopRogueWaves::DamagePct(wave);
    if (elite) {
        life = std::min(life * kEliteLifeTimes, CoopRogueWaves::kWaveRules.life_most_pct);
        damage = std::min(damage * kEliteDamageTenths / 10, CoopRogueWaves::kWaveRules.damage_most_pct);
    }
    return {static_cast<std::uint16_t>(life), static_cast<std::uint16_t>(damage)};
}

namespace {
// The N4 scan's tells (coop_rogue_elite.h): the kind's actor, its own ELink user's key.
struct Tell {
    std::string_view actor;
    std::string_view key;
};
constexpr Tell kTells[] = {
    {"Enemy_TorchSlug", "Eye_Red"},
    {"Enemy_Gibdo", "EyeLight_Omen"},
    {"Enemy_ReDead", "EyeLight_Omen"},
};
}  // namespace

std::optional<std::string_view> TellKey(std::string_view actor) {
    for (const Tell& t : kTells) {
        if (t.actor == actor) {
            return t.key;
        }
    }
    return std::nullopt;
}

void ChampionClock::Reset() {
    const bool bosses = bosses_;
    *this = ChampionClock{};
    bosses_ = bosses;  // (the run's setting, not the clock's)
}

std::uint32_t ChampionClock::HoldMostMs() const {
    return bosses_ && CoopRogueWaves::BossWave(wave_) ? kBossHoldMostMs : kChampionHoldMostMs;
}

void ChampionClock::Resume(std::uint16_t wave, std::uint32_t elapsed_ms) {
    wave_ = std::max<std::uint16_t>(wave, 1);
    start_ms_ = elapsed_ms;
    done_ms_.reset();
    downs_ = 0;
}

std::uint32_t ChampionClock::EndMs() const {
    const auto wave_ms = static_cast<std::uint32_t>(CoopRogueWaves::kWaveRules.wave_ms);
    const std::uint32_t plain = start_ms_ + wave_ms;
    if (!ChampionWave(wave_)) {
        return plain;
    }
    const std::uint32_t most = start_ms_ + HoldMostMs();
    if (done_ms_) {
        return std::min(std::max(plain, *done_ms_), most);
    }
    return most;
}

std::uint16_t ChampionClock::Tick(std::uint32_t elapsed_ms) {
    while (wave_ < 0xffff && elapsed_ms >= EndMs()) {
        start_ms_ = EndMs();
        ++wave_;
        done_ms_.reset();
        downs_ = 0;
    }
    return wave_;
}

void ChampionClock::ChampionDone(std::uint16_t wave, std::uint32_t elapsed_ms, unsigned of) {
    if (wave == wave_ && ChampionWave(wave_) && !done_ms_ && ++downs_ >= of) {
        done_ms_ = elapsed_ms;
    }
}

bool ChampionClock::Holding(std::uint32_t elapsed_ms) const {
    const auto wave_ms = static_cast<std::uint32_t>(CoopRogueWaves::kWaveRules.wave_ms);
    return ChampionWave(wave_) && !done_ms_ && elapsed_ms >= start_ms_ + wave_ms && elapsed_ms < EndMs();
}

}  // namespace CoopRogueElite
