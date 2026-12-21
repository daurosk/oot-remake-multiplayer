// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, design-trial-upgrade-aura-0144 phase 1: the upgrade looks (coop_rogue_aura.h) on our own Link.
// The Link side (coop_rogue_effects_link_game.cpp) steps this once a frame inside the rogue caller, after its own
// calls, with the kinds our Loadout owns (0 in an enemy form). The calls are the game's own (F4): find main+0x37416c0,
// search main+0x43db00, emit main+0x440630, kill main+0x7cc120, on our Link's effect user [[[link + 0x270] + 0x68] +
// 0x70]. The asset cell sits in our own block (the game's malloc, once), named to the emit wrap
// (CoopLinkSound::SetAuraBlock) so these leaves are never caught for LINK_EFFECT nor answered by the form mute: each
// other game shows them from PLAYER_EQUIP (phase 2). Idle (no run, no kind, nothing playing): no call, no block.
#pragma once

#include <cstdint>
#include <optional>

#include "coop_rogue_aura.h"

namespace CoopPuppet {
class Guest;
struct Call;
}  // namespace CoopPuppet

namespace CoopRogueAuraGame {

struct Here {
    std::uint64_t main = 0;    // 0: no game
    std::uint64_t link = 0;    // our Link's actor (0: none now: a load)
    CoopRogueAura::Kinds want = 0;
    bool held = false;         // a menu, an event, downed: no call, what plays stays
    std::uint64_t now_ms = 0;
};

// The calc thread (the rogue caller): once a frame, then After for the call it or After gave (the caller routes it).
std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, const Here& here);
std::optional<CoopPuppet::Call> After(CoopPuppet::Guest& guest, std::uint64_t result);
// Something wanted or still playing (the rogue caller keeps stepping).
bool Busy();
// The kinds shown on our Link now (phase 2 sends them as PLAYER_EQUIP component 20).
CoopRogueAura::Kinds Shown();

}  // namespace CoopRogueAuraGame
