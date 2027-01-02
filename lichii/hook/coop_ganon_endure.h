// SPDX-License-Identifier: GPL-3.0-or-later
// Raid: how long Ganon endures with both arms broken (coop_ganon_sword.h holds him until the moment is over).
//
// His brain (Enemy_DungeonBoss_Ganon.brain.root) names the time ForceSeqProgressCounter, but the number is not on its
// board: the game's getter of a board's float (main+0x99fc70) goes by the name's bind first, and a bind may hold a pointer
// to a number kept elsewhere (bind +8), read anew each time. So a write there reaches a brain that already runs. It should
// be his own parameters' (game__enemy__DungeonBossGanon: f32 at +0x1cc): we write only in an object with that class's vtable.
//
// That object is his kind's and outlives his body: after Try Again the next Ganon would endure on and on, alone too. So it
// is put back by the object itself, whether or not he is still there.
#ifndef COOP_GANON_ENDURE_H
#define COOP_GANON_ENDURE_H

#include <cstdint>
#include <string>

#include "coop_boss_pieces.h"

namespace CoopGanonEndure {

using Read = CoopBossPieces::Read;
using Write = CoopBossPieces::Write;

inline constexpr std::uint64_t kParamVtable = 0x4b58130;  // main+: game__enemy__DungeonBossGanon
inline constexpr std::uint64_t kParamTime = 0x1cc;        // f32, frames of 1/30 s (the game's: 300)

class Keeper {
public:
    enum class Did : std::uint8_t { nothing, set, not_found };
    // While he is to endure, each walk. `to`: frames.
    Did Set(std::uint64_t ganon, std::uint64_t main, float to, std::uint64_t now_ms, const Read& read, const Write& write);
    // Puts the game's own back while ours is still there. Whether it did.
    bool Restore(const Read& read, const Write& write);
    bool Any() const { return at_ != 0; }
    float Was() const { return was_; }    // the game's own number
    float Now() const { return now_; }    // read back through his brain after the write
    const std::string& Why() const { return why_; }  // not found: what was there instead
    static constexpr std::uint64_t kRetryMs = 500;  // (a brain not made yet: looked for again in a while)
    static constexpr std::uint64_t kSayMs = 5'000;  // not found for this long: said, once a body

private:
    bool Ours(const Read& read) const;
    std::uint64_t at_ = 0;
    std::uint64_t object_ = 0, vtable_ = 0;  // it is still the same object
    float was_ = 0, wrote_ = 0, now_ = 0;
    std::uint64_t missed_ = 0, missed_ms_ = 0, looked_ms_ = 0;
    bool said_ = false;
    std::string why_;
};

}  // namespace CoopGanonEndure

#endif
