// SPDX-License-Identifier: GPL-3.0-or-later
//
// fix-twinrova-beam: a boss copy's bones turn at what its owner's boss turns them at. The game's look-IK (LookIK) bends
// a bone toward a place while an AI node asks for it (ExecuteLookIKActivateAndSetLookTarget, main+0x2727bb0). Koume and
// Kotake aim their broom so (controller `Broom`), and their beam is bound to the broom's tip: it flies where the broom
// points. A copy's own AI is held, so nothing asked there: its broom kept the bare animation's fixed pitch and its beam
// hit the floor halfway. Volvagia's fire breath turns his head by the same node (controller `Default`; not sent yet, SendsLook).
//
// The owner reads its actor's look-IK slots and sends the ones an AI node gave a place (component 45 `look_ik`); the
// copy makes the node's own three calls: activate when the owner's turns on, the place every frame, deactivate with the
// owner's own mode when it ends. Read in the game's code (main+):
//   the component      [[actor+0x270]+0x2d8] (its getter 0xc714e0); +0x138 bit 0: usable
//   activate           0xc71a20(component, params), as the node's Enter 0x2727900
//   set the place      0x767dc0(component, params), as its Update 0x2727a10
//   deactivate         0x890ef0(component, {u32 controller, u32 mode, u32 arbiter index}), as its Leave 0x2727aa0
//   the slots          +0x128 u32 count, +0x130 -> 16 bytes per arbiter index {u32 controllers, ptr -> 0x38 bytes each}
//                      (made by main+0xa646e0 from 0x2e55380: always 9 indexes, whatever the body; the node uses 3 or 4)
//   the update         0x804760(component): for every slot that is on, the place goes into its controller's entry, which the
//                      bones' solver (0x2edf60) turns them by. The actor's calc leaves the update out while its model set has
//                      the warp bits (+0x228 bits 0-1, main+0x2c1ea74), and our place setter for a copy (main+0x4c6580) sets
//                      them every frame; they are cleared later in the same calc (main+0x2c211e4). So a placed copy's calls
//                      above never turned a bone: the Table writes the entry of the controllers it holds itself, as the update.
// A slot that follows a target slot of its own game (kind other than 0x10, ExecuteLookIKArbiterActivateByTargetSlot) is
// not sent: it holds no place.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages/objects.hpp"
#include "coop_caller_orders.h"
#include "coop_puppet.h"

namespace CoopBossLook {

namespace addr {
inline constexpr std::uint64_t kActorComponents = 0x270;
inline constexpr std::uint64_t kLookIk = 0x2d8;      // [actor+0x270]: the look-IK component
inline constexpr std::uint64_t kModel = 0x50;        // [actor+0x270]: the model component
inline constexpr std::uint64_t kModelBones = 0x20;   // model component: what holds the look-IK controllers (+0x1c8)
inline constexpr std::uint64_t kOwner = 0x10;        // component: its actor
inline constexpr std::uint64_t kEnabled = 0x138;     // component: u8, bit 0
inline constexpr std::uint64_t kSetCount = 0x128;    // component: u32, arbiter indexes
inline constexpr std::uint64_t kSets = 0x130;        // component: -> kSetSize each {u32 count, u64 slots}
inline constexpr std::uint64_t kSetSize = 0x10;
inline constexpr std::uint64_t kSetSlots = 0x08;
inline constexpr std::uint64_t kSlotSize = 0x38;
inline constexpr std::uint64_t kSlotFlags = 0x34;    // u8: kSlotOn; bits 1 and 2 last until the next update only
// Bit 0: on, what the update (main+0x804760) aims by. Activate sets bits 0 and 1, the update clears bits 1 and 2 of every
// slot each frame, and only deactivate clears bit 0. Read after the update, bit 1 is never set.
inline constexpr std::uint8_t kSlotOn = 1;
inline constexpr std::uint64_t kActivate = 0xc71a20;    // main+: (component, params)
inline constexpr std::uint64_t kSetTarget = 0x767dc0;   // main+: (component, params)
inline constexpr std::uint64_t kDeactivate = 0x890ef0;  // main+: (component, leave params)
inline constexpr std::uint64_t kStop = 0xc72590;        // main+: (component, on, {value, class, controller}): a controller's stops
inline constexpr std::uint32_t kFrameStop = 2;          // the class the update (left out here) drops and its animation sets anew each frame
// What the update writes: [[set+0x1c8]+0x10] -> pointers to {.., +8 u32 name, +0x10 controller}, and in the controller
// one entry for each arbiter index.
inline constexpr std::uint64_t kControllers = 0x1c8;     // model set: -> {.., +8 u32 count, +0x10 -> the pointers}
inline constexpr std::uint64_t kListCount = 0x08;
inline constexpr std::uint64_t kListItems = 0x10;
inline constexpr std::uint64_t kItemName = 0x08;
inline constexpr std::uint64_t kItemController = 0x10;
inline constexpr std::uint64_t kControllerFlags = 0x09;  // u8, bit 6: made (the update asks it too)
inline constexpr std::uint64_t kSolverPlace = 0x24;      // 3 x f32: where its solver turned to last
inline constexpr std::uint64_t kEntryCount = 0x128;      // u32
inline constexpr std::uint64_t kEntries = 0x130;         // -> kEntrySize each
inline constexpr std::uint64_t kStopCount = 0x220;       // u32: while any is there the solver turns nothing
inline constexpr std::uint64_t kEntrySize = 0x30;
inline constexpr std::uint64_t kEntryOn = 0x00;          // u8
inline constexpr std::uint64_t kEntryWord = 0x04;        // u32
inline constexpr std::uint64_t kEntryPlace = 0x0c;       // 3 x f32, the world
inline constexpr std::uint64_t kEntryVariation = 0x18;   // u32
inline constexpr std::uint64_t kEntryName = 0x20;        // -> a variation's name, read by the solver when the u32 above is 0
inline constexpr std::uint64_t kNoName = 0x4c7dad0;      // main+: -> the game's empty name, which the update puts there each frame
inline constexpr std::uint64_t kEntryKeep = 0x28;        // u8 0; +0x29 u8 0 (the place is the world's); +0x2a u8 1 (set this frame)
inline constexpr std::uint64_t kMalloc = 0x14c6c90;     // main+, as coop_boss_shooter_table.h
}  // namespace addr

// The params of activate and set, as the node keeps them (+0x20 of it). A slot has the same first 0x30 bytes.
struct Params {
    std::uint32_t controller = 0;      // the controller's name (Murmur3)
    std::uint32_t variation = 0;       // its parameter variation (0: keep)
    std::uint32_t word = 0;
    std::array<float, 3> at{};         // where it looks (the world)
    std::array<float, 3> offset{};
    std::uint32_t index = 0;           // arbiter index
    std::uint32_t kind = 0x10;         // 0x10: the place above (the node's constructor sets it, main+0xeb3b60)
    std::uint32_t kind2 = 4;           // 4: none (the same)
};
static_assert(sizeof(Params) == 0x30);
inline constexpr std::uint32_t kKindPlace = 0x10;

// fix-twinrova-beam-guest-0152: whose look its owner sends: the sisters' only. Before that fix no boss's look was ever
// sent, so nothing else changes until it was seen in a game: Volvagia's (his fire breath, the same node) comes next.
// Never Barinade's: her copy's own AI runs her beam's aim in every game, so the owner's place and end would cut into it.
bool SendsLook(std::string_view name);

// An actor's look-IK slots an AI node gave a place, on or ended (nullopt: it has none, or none was ever used). More than
// the wire holds: those that are on come first.
std::optional<coop::protocol::BossLookIk> ReadSlots(CoopPuppet::Guest& guest, std::uint64_t actor);

class Table {
public:
    static constexpr int kCallerOrder = CoopCallerOrders::kBossLook;
    static constexpr std::uint32_t kSayFrames = 20;  // held this long, one line says where the game's solver turned it
    static constexpr std::uint64_t kEaseMs = 100;  // from one place received to the next (samples: 20 a second)
    struct Want {
        std::uint64_t actor = 0;
        std::optional<coop::protocol::BossLookIk> look;  // a copy: its owner's newest; ours or none heard: nullopt
    };
    struct Counts {
        std::uint64_t starts = 0;
        std::uint64_t ends = 0;
        std::uint64_t calls = 0;
    };

    // Present thread: every boss and part the walk knows; one left out is gone (never touched again).
    void Set(const std::vector<Want>& wants, std::uint64_t now_ms);
    // Present thread: the session ended with our game still in its scene: every look held is let go by the game's own
    // end call. Forgotten with it still on (Set of nothing), the bone stays turned at the last place.
    void EndSession();
    // Object walk: what our own boss's bones turn at now, for one line per start and end (the owner's half of the copy's).
    void NoteOurs(std::uint64_t actor, std::string_view name, const std::optional<coop::protocol::BossLookIk>& look);
    void SetOn(bool on);
    bool On() const;
    // The caller (coop_callers.h): one call at a time.
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t main_base, std::uint64_t now_ms);
    std::vector<std::string> TakeNotes();
    Counts Totals() const;
    void Reset();

private:
    struct Aim {
        coop::protocol::LookIkSlot slot;  // the owner's, newest
        bool wanted = false;              // the owner's is on
        bool held = false;                // our activate was made and not ended
        bool heard = false;               // its log line is said (received, whether or not the call is made)
        std::array<float, 3> from{};
        std::uint64_t since = 0;
        std::uint64_t frame = 0;          // the frame its call was made in
        std::uint32_t frames = 0;         // held for this many frames
        bool unstop = false;              // a stop left on its controller: dropped by the game's own call next frame
    };
    using Key = std::pair<std::uint32_t, std::uint8_t>;  // controller, arbiter index
    static std::array<float, 3> Place(const Aim& a, std::uint64_t now_ms);
    // Our look into its controller's entry, as the game's update (left out for a placed copy). Notes once what came of it.
    void Turn(CoopPuppet::Guest& guest, std::uint64_t actor, Aim& a, const std::array<float, 3>& at);  // (needs main_base_)

    mutable std::mutex mutex_;
    bool on_ = true;
    std::map<std::uint64_t, std::map<Key, Aim>> actors_;
    std::map<std::uint64_t, std::set<Key>> ours_on_;  // NoteOurs: the slots of ours that are on
    std::uint64_t main_base_ = 0;
    std::uint64_t block_ = 0;
    bool allocating_ = false;
    bool no_block_ = false;
    std::uint64_t frame_ = 0;
    std::vector<std::string> notes_;
    Counts counts_;
};

Table& TheTable();

}  // namespace CoopBossLook
