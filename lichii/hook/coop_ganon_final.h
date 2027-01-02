// SPDX-License-Identifier: GPL-3.0-or-later
//
// Ganon's last stage in a multiplayer fight (raid): three downs instead of the game's one. In the game his broken third
// eye lays him down for good: that action (interruptweakpointhitatsecondhalfbattle) has no time that ends it, only his
// death. Here one down takes a third of his life at most (coop_boss_down.h kRest) and lasts an opening; then the game that
// runs him asks his own jump attack, which gets him up, and his eye is whole again, to be broken for the next down.
// Should he stay down after all: this down may take the rest of his life, so the fight can always end.
//
// Pure: tested in tests/lichii/ganon_final_test.cpp. Threads: the objects walk (See) and the calc thread (UpDue, Asked).
#pragma once

#include <cstdint>
#include <mutex>

#include "coop_ganon_raid.h"

namespace CoopGanonFinal {

struct Numbers {
    std::uint64_t again_ms = 1'500;  // asked again after this long
    int asks = 3;                    // this many times, then it is his last down
    std::uint64_t gap_ms = 1'000;    // no down animation for this long: he is up (one goes into the next)
    std::uint64_t whole_ms = 2'000;  // up this long with a broken eye: it is made whole
    std::uint64_t fresh_ms = 1'500;  // a look older than this says nothing
};
inline constexpr Numbers kNumbers{};

struct Look {
    std::uint64_t actor = 0;
    std::int32_t life = 0;
    bool eye_stage = false;  // his last stage
    bool eye_broken = false;
    bool down = false;       // he plays a down animation
    bool reaction = false;   // ... or a hit reaction (a down goes on with it, none begins)
    bool ours = false;
    bool fight = false;      // a multiplayer fight
    bool on = false;         // ... and another player is up (seen once in a down, it holds for all of it)
};

enum class Said : std::uint8_t { nothing, down, up, stays };

class Downs {
public:
    // One walk, in every game: what changed now.
    Said See(const Look& look, std::uint64_t now_ms);
    // The boss to be asked up now (0: none).
    std::uint64_t UpDue(std::uint64_t now_ms) const;
    void Asked(std::uint64_t now_ms);
    // He stands, his eye still broken: the game that runs him makes it whole (asked again until it is: with a broken eye
    // and no down left nothing could hurt him).
    bool WholeDue(std::uint64_t now_ms) const;
    bool Lifted() const;  // he stays down: this down may take it all
    int Count() const;    // his downs so far
    void Reset();

private:
    mutable std::mutex mutex_;
    Look look_{};
    std::uint64_t seen_ms_ = 0;
    bool lies_ = false;
    std::uint64_t since_ms_ = 0;  // the down began
    std::uint64_t last_ms_ = 0;   // last seen down
    std::int32_t start_ = 0;      // his life then
    int downs_ = 0;
    int asks_ = 0;
    std::uint64_t asked_ms_ = 0;
    bool lifted_ = false;
    bool others_ = false;  // others were up in this down: his share limits it (CoopBossDown), so he must get up from it
    std::uint64_t broken_ms_ = 0;  // he stands with a broken eye since then (0: not)
    bool Over(std::uint64_t now_ms) const;
};
Downs& TheDowns();

}  // namespace CoopGanonFinal
