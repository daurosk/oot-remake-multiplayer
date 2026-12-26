// SPDX-License-Identifier: GPL-3.0-or-later
//
// sync-holes p6 (design-sync-holes-sweep-0152 phase 6): the flame of a torch another player lit, on our own torch.
//
// The switch share (coop_switch_share.h) holds a follower's torch plug (Burning) at 1 while the lighter's burns. The
// plug is only an output: the flame is the torch's chemistry fire. So for each held fire plug this file asks the
// torch's own chemistry to catch fire, with the function the torch's own AI uses, and to go out when the hold ends:
//   - ignite: the execute of the AI node OneShotChemicalRequestIgnite, main+0x28bfd90 (its vtable main+0x49f6a10,
//     slot 0x138): the chemistry component [[actor + 0x270] + 0x198], then 0x2ddf540(component, 2, -1), which marks an
//     ignite request on each of its elements;
//   - extinguish: the twin node's, main+0x8d7a40 (OneShotChemicalRequestExtinguish, vtable main+0x49f68c0).
// Both read only the actor at [[[node + 8] + 8] + 0x1f0] and write the node's own result word (node + 0x18), so the node
// block of coop_logic_set.h serves; both check the two pointers for null. Nothing is written into the torch by us.
//
// What the torch then does is its own AI (Obj_CandleStick_TimeExtinguish_A_01.root.ainb): burning makes it leave its
// "out" state, play its flame and run its own 15 s, exactly as if a Link had lit it. The chemistry's update writes the
// Burning plug from the element's state every time (main+0x2ddc6f4 - 0x2ddc774), so a torch that really burns also
// keeps the plug at 1 by itself.
//
// Rules (Flame::Next):
//   - a held torch that does not burn is lit, until its element says it burns (kAskMs at most: a torch that takes no
//     fire is left alone for this hold);
//   - a held torch that already burns is our own player's: never lit, never put out;
//   - a torch we lit that went out by its own timer while the hold stays on: the lighter lit theirs again. Ours is lit
//     again after kRelightMs (not at once: ours and theirs end within the network lag of each other, and "off" is on
//     its way);
//   - the hold ends: a torch we lit is put out, until its element says so (kAskMs at most);
//   - a spike board (isBurning) burns once and burns away: lit once a hold, never put out;
//   - while the room's graph drives the torch (its input ForceControl is on) neither call is made: the flame is the
//     room's.
//
// Solo: no hold, nothing wanted, nothing read or called. LICHII_COOP_TORCH_FLAME=0 turns only the flame off. No emulator
// code (tests/lichii/torch_flame_test.cpp).
#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "coop_puppet.h"
#include "coop_room_objects.h"

namespace CoopTorchFlame {

namespace addr {
inline constexpr std::uint64_t kIgnite = 0x28bfd90;      // OneShotChemicalRequestIgnite's execute (node)
inline constexpr std::uint64_t kExtinguish = 0x8d7a40;   // OneShotChemicalRequestExtinguish's execute (node)
inline constexpr std::uint64_t kActorParts = 0x270;      // actor: its parts
inline constexpr std::uint64_t kPartsChemistry = 0x198;  // parts: the chemistry component
inline constexpr std::uint64_t kChemActor = 0x18;        // component: its actor
// The component's elements, a ring: the head node at +0x40, its next at +0x48, the node's place in its holder at +0x54
// (s32); a node's next at +8, its holder's element at [node - place + 0x10] (main+0x2ddc6b8 - 0x2ddc6ec).
inline constexpr std::uint64_t kChemHead = 0x40;
inline constexpr std::uint64_t kChemNodeOffset = 0x54;
inline constexpr std::uint64_t kNodeNext = 0x08;
inline constexpr std::uint64_t kHolderElement = 0x10;
// An element burns when bit 2 of its flags is on, bits 2 and 4 of its state word are off and its state byte is 1: the
// test the game's own Burning plug is made with.
inline constexpr std::uint64_t kElementFlags = 0x268;
inline constexpr std::uint64_t kElementStateWord = 0x44;
inline constexpr std::uint64_t kElementState = 0x35;
// Bit 0 of the state word: the element is in use (the request loops below skip one that is not). The extinguish
// request itself is one byte, 0 = asked, 0xff = nothing asked: 0x8d7ab0 (kExtinguish's own call) writes it at
// main+0x8d7ba0, the element's update reads it before it lets the element catch or go on burning (main+0x72c5ec,
// 0x72dde4, 0x72dfa8) and sets it back to 0xff at its end (main+0x72c644, 0x72e004).
inline constexpr std::uint16_t kElementInUse = 1;
inline constexpr std::uint64_t kElementExtinguish = 0x3c;
}  // namespace addr

inline constexpr std::uint64_t kAskMs = 1000;      // a request not answered this long is given up
inline constexpr std::uint64_t kRelightMs = 1500;  // a torch of ours out this long under a hold is lit again
inline constexpr std::uint64_t kWantMs = 2000;     // no walk this long (a load): the holds are over
inline constexpr std::size_t kMaxElements = 16;    // of one component, at most

// A held fire plug: the torch and its line (CoopRoomObjects::FireLine).
struct Torch {
    std::uint64_t address = 0;
    const CoopRoomObjects::SwitchPlug* line = nullptr;
    bool operator==(const Torch&) const = default;
};

// Whether the actor's chemistry burns now, as the game reads it for the Burning plug; nothing when it has none (or the
// component is not this actor's). Reads only.
std::optional<bool> Burns(CoopPuppet::Guest& guest, std::uint64_t actor);
// Whether the room's graph drives the torch now (its input ForceControl is on). Reads only.
bool RoomDrives(CoopPuppet::Guest& guest, std::uint64_t actor);

// Asks the game's own extinguish of each element of the actor's chemistry for its next update, so none of them catches
// fire in it. The update forgets the request, so it is asked every frame for as long as the actor may take no fire
// (a request after the fire is too late for a thing that burns away in a frame, as the Deku Shield). The request byte
// only: no call, nothing else of the actor written. Returns how many elements were asked; 0 when it has none.
std::size_t RefuseFire(CoopPuppet::Guest& guest, std::uint64_t actor);

class Flame {
public:
    // Present thread, each objects walk: every fire plug held now, whatever its value.
    void Want(const std::vector<Torch>& held, std::uint64_t main, std::uint64_t now_ms);
    // The svc caller (CoopCallers contract, as CoopSwitchShare::Setter).
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t now_ms);
    std::vector<std::string> TakeNotes();

private:
    struct State {
        const CoopRoomObjects::SwitchPlug* line = nullptr;
        bool held = false;
        bool ours = false;              // we asked for this fire (not our player's)
        bool seen = false;              // looked at since the hold began
        bool burned = false;            // it burned since we asked
        bool gave_up = false;           // it took no fire this hold
        std::uint64_t asked_ms = 0;     // the first request of this fire, or of this putting out
        std::uint64_t out_since_ms = 0; // out under the hold since then
        std::uint64_t release_ms = 0;
    };
    enum class Act : std::uint8_t { none, ignite, extinguish, forget };
    Act Decide(CoopPuppet::Guest& guest, std::uint64_t actor, State& s, std::uint64_t now_ms);
    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, std::uint64_t now_ms);
    void Note(const State& s, const char* what);

    std::mutex mutex_;  // everything
    std::map<std::uint64_t, State> torches_;  // by actor
    std::uint64_t main_ = 0;
    std::uint64_t wanted_ms_ = 0;  // the last walk
    std::vector<std::string> notes_;
    std::deque<std::uint64_t> frame_;  // still to look at this frame
    std::uint64_t block_ = 0;
    bool asked_malloc_ = false;
    bool failed_ = false;
};

Flame& TheFlame();

}  // namespace CoopTorchFlame
