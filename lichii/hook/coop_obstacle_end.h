// SPDX-License-Identifier: GPL-3.0-or-later
//
// fix-taken-obstacle-native-break-0152 (issue 177): an obstacle another player burnt, broke, melted or dropped ends here
// by its own end, not by a delete.
//
// The objects sync (Sync::Tick, a taken key) decides which loaded obstacle ends; this file asks the obstacle itself, with
// the call its own AI makes, from the svc caller. Read from the actors' packs and main 1.1.1:
//   - burn (a spider web, Spiderweb_Wall / DgnObj_Spiderweb_Ground): OneShotChemicalRequestIgnite (coop_torch_flame.h).
//     The burning web's AI then plays its Burn, tells its web parts to burn, lets Link through and dies as burnt;
//   - burst (cracked walls and floors, bomb rocks; every one a child of WallCrack: a life, no AI): OneShotDeathRequestDeath
//     with the reason a life of 0 has (LifeDepleted), whose procedure is the fracture;
//   - melt (red ice, Obj_RedIce_A_01.root): the blue fire's message to it (OneShotMessageBlueFireSendMessage), on which its
//     AI plays Melt_RedIce, hides and dies. The message must carry the ice's own instance name, or "" when it has
//     none (all red ice but three of the Ice Cavern's);
//   - thaw (the Forest Temple's Obj_Ice_A_01): its Melt played (Sync::Plays), then the death request its AI ends with;
//   - fall (the Deku Tree's bridge, Obj_InsideTheDekuTree_FallingFloor_A_01 / _A_02): the message one falling piece sends
//     the next (OneShotInsideTheDekuFallingFloorSendFallMessage): it shakes, falls and breaks where it lands;
//   - part (a web's visible parts): nothing asked, the burning web tells them.
// Each execute reads its actor at [[[node + 8] + 8] + 0x1f0] and its inputs from the node; the node block is ours. Nothing
// is written into the obstacle. An end that does not come is the objects sync's to see (it then deletes, as before).
//
// Solo: nothing is taken elsewhere, so nothing is asked. LICHII_COOP_OBSTACLE_END=0 asks nothing. No emulator code
// (tests/lichii/obstacle_end_test.cpp).
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop_puppet.h"

namespace CoopObstacleEnd {

enum class End : std::uint8_t { none, burn, burst, melt, thaw, fall, part };

// The end the actor `name` has of its own when its key is taken, or none (chests, pickups, a floor with no AI).
End EndOf(std::string_view name);
const char* EndName(End end);  // for the log

namespace addr {
inline constexpr std::uint64_t kDeath = 0xc705f0;        // OneShotDeathRequestDeath's execute
inline constexpr std::uint64_t kDeathVtable = 0x49f9878;
inline constexpr std::uint64_t kFall = 0x28e6100;        // OneShotInsideTheDekuFallingFloorSendFallMessage's execute
inline constexpr std::uint64_t kFallVtable = 0x4a09fd8;
inline constexpr std::uint64_t kBlueFire = 0x28eafb0;    // OneShotMessageBlueFireSendMessage's execute
inline constexpr std::uint64_t kBlueFireVtable = 0x4a0c8f0;
inline constexpr std::uint64_t kIgniteVtable = 0x49f6a10;  // (its execute: CoopTorchFlame::addr::kIgnite)
inline constexpr std::uint64_t kActorTransceiver = 0x3e8;  // actor: u32, its message receiver's id (-1: none)
inline constexpr std::uint64_t kActorPlacement = 0x3d8;    // actor: its placement
inline constexpr std::uint64_t kPlacementName = 0xf8;      // placement: char*, its instance name (main+0x3ad06d0)
// The node block (our own game malloc). Inputs are pointers to values, except the fall message's receiver id.
inline constexpr std::uint64_t kNodeOwner = 0x08;   // -> owner; [owner + 8] -> holder; [holder + 0x1f0] = actor
inline constexpr std::uint64_t kNodeFlags = 0x18;   // bit 0: already entered (the fall message: its receiver is known)
inline constexpr std::uint64_t kNodeInputs = 0x20;
inline constexpr std::uint64_t kNodeFixed = 0x48;     // blue fire: -> bool IsFixedTarget
inline constexpr std::uint64_t kNodePriority = 0x50;  // blue fire: -> f32 Priority
inline constexpr std::uint64_t kValues = 0x80;
inline constexpr std::uint64_t kOwner = 0xc0;
inline constexpr std::uint64_t kHolder = 0x100;
inline constexpr std::uint64_t kHolderActor = 0x1f0;
inline constexpr std::uint64_t kEmptyName = kHolder + kHolderActor + 8;  // "", for a thing placed with no name
inline constexpr std::uint64_t kBlockSize = kHolder + kHolderActor + 0x10;
}  // namespace addr

inline constexpr std::uint32_t kLifeDepleted = 10;            // the death reason (main+0x3ef8090's list, from 0)
inline constexpr std::uint32_t kBlueFireMessage = 0x35170003;  // what Obj_RedIce_A_01's AI waits for
inline constexpr float kInSightM = 40.0f;  // a room across, as CoopWorld's kShifterReachM: near enough to hear, or turn to
inline constexpr std::uint64_t kAskEveryMs = 100;  // an obstacle still asked for is asked again (a far one's AI may rest)
inline constexpr std::uint64_t kWantMs = 2000;     // no walk this long (a load): nothing is asked

struct Ask {
    std::uint64_t address = 0;
    End end = End::none;
    std::array<float, 3> at{};
    std::uint64_t hash = 0;  // its key, for the log
    bool operator==(const Ask&) const = default;
};

class Ender {
public:
    // Present thread, each objects walk: every obstacle to ask now.
    void Want(const std::vector<Ask>& asks, std::uint64_t main, std::uint64_t now_ms);
    // The svc caller (CoopCallers contract, as CoopTorchFlame::Flame).
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t now_ms);

    // Present thread: what was asked, or could not be, once per obstacle.
    std::vector<std::string> TakeNotes();

private:
    std::optional<CoopPuppet::Call> Make(CoopPuppet::Guest& guest, const Ask& ask) const;
    void Say(const Ask& ask, bool sent);

    std::mutex mutex_;  // everything
    std::vector<Ask> asks_;
    std::map<std::uint64_t, std::uint64_t> asked_ms_;  // by actor
    std::map<std::uint64_t, std::uint8_t> said_;       // by actor: 1 asked, 2 could not be
    std::vector<std::string> notes_;
    std::deque<Ask> frame_;                            // still to look at this frame
    std::uint64_t main_ = 0;
    std::uint64_t wanted_ms_ = 0;
    std::uint64_t block_ = 0;
    bool asked_malloc_ = false;
    bool failed_ = false;
};

Ender& TheEnder();

}  // namespace CoopObstacleEnd
