// SPDX-License-Identifier: GPL-3.0-or-later
// Row 11 G1 (docs/native-player.md "Guard plan"): which component tables belong to another player's real Player
// (a remote native copy), so the game's contact and step-switch queries never take a copy for the player.
//
// One word per player 1-16 (hookshot/src/hos_coop_native_guard.h, HOS_COOP_NATIVE_GUARD_SLOTS): that player's copy's
// component table ([actor+0x270]), 0 = none. Written by the puppet director (Set while a remote copy is present,
// Clear when it is gone or plain) and by the native player's frame (Clear for every player without a live copy);
// read by Hookshot's patch 0053 guard on any game thread. A local co-op player's copy is never listed (it plays at
// this PC: its switches are real), nor our own Link's table.
#pragma once

#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace CoopNativeGuard {

inline constexpr std::size_t kSlots = 16;  // = HOS_COOP_NATIVE_GUARD_SLOTS

// Lists player `number`'s copy table. False (nothing listed, the slot cleared) for a number outside 1-16, a table
// of 0, or our own Link's table `local_table`. Any thread.
bool Set(std::uint8_t number, std::uint64_t table, std::uint64_t local_table);
// Player `number` has no listed copy. Any thread.
void Clear(std::uint8_t number);
void ClearAll();
// Whether `table` is a listed copy's (0 never is). Any thread.
bool IsCopy(std::uint64_t table);
// The kSlots words for Hookshot (hos_coop_native_copies). Valid for the module's life.
const std::uint64_t* Words();

// Row 353 (rc8: both Links stuck in a wake pose, "event began" every ~4 s at Kakariko): a copy never STARTS a game
// event. The parked copy (500 m under its place, gravity 0) ran the Player's own fall-out code and asked for the
// game's void-out scene (DmF_SY_FallDown, its EventMember's request state 1 then 3) in the viewer's game; that scene
// holds the viewer's Link (the respawn's wake-up pose), the other game saw that player "in their cutscene", parked
// its copy of them, which asked for the same there: a loop. The same goes for every event a shown copy's own Player
// code would ask with its player's input (talk, signs, chests, doors, item gets).
// Every event request goes through the manager's request main+0xd7a820 (Hookshot wrap HOS_COOP_WRAP_EVENT_REQUEST,
// x1 the EventRequestArg). Each asker links its own actor as the starter with main+0x2bc440 (link, actor, flags) at
// arg + kArgStarter: the performer's request main+0x4aa890 (the Player's code calls it from 0x27dcb00-0x28140d0),
// the component asker main+0xfe40f0 (also at arg + kArgStarter2), the room graph's 0xbd1670, 0x280a01c, 0x27091b8.
// A link (read from main+0x2bc440) keeps the actor's unit [actor + kActorUnit] at +kLinkUnit and its u32 id
// [actor + kActorId] at +kLinkId (an empty link: id 0xffffffff).
inline constexpr std::uint64_t kActorId = 0x18;     // u32
inline constexpr std::uint64_t kActorUnit = 0x1b0;  // u64
inline constexpr std::uint64_t kArgStarter = 0x1950;
inline constexpr std::uint64_t kArgStarter2 = 0x1968;
inline constexpr std::uint64_t kLinkUnit = 0x8;
inline constexpr std::uint64_t kLinkId = 0x10;

// Player `number`'s listed copy's starter key (its unit and id, read by the Director with its table). Kept only
// while its table is listed; cleared with it (Clear, ClearAll, a Set that lists nothing). A unit of 0 lists nothing.
// Any thread.
// review-c123-29: a key equal to our Link's (local_unit, local_id) or to another listed copy's is never listed
// (the pair might not be unique per actor), so our own events are never refused.
enum class Starter { none, listed, ours, shared };
Starter SetStarter(std::uint8_t number, std::uint64_t unit, std::uint32_t id, std::uint64_t local_unit = 0,
                   std::uint32_t local_id = 0);
// The player (1-16) whose listed copy has this key, 0 when none. Any thread.
std::uint8_t CopyStarter(std::uint64_t unit, std::uint32_t id);

// The player whose copy starts the event request `arg` (either link), 0 when none or unreadable.
// `read(address, out, size)` reads guest memory (false when it cannot). Any thread, nothing allocated.
template <typename Read>
std::uint8_t RequestStarter(const Read& read, std::uint64_t arg) {
    if (arg == 0) return 0;
    for (const std::uint64_t link : {arg + kArgStarter, arg + kArgStarter2}) {
        std::uint64_t unit = 0;
        std::uint32_t id = 0;
        if (!read(link + kLinkUnit, &unit, sizeof unit) || !read(link + kLinkId, &id, sizeof id)) continue;
        if (const std::uint8_t n = CopyStarter(unit, id)) return n;
    }
    return 0;
}

// design-native-veto: the event manager's veto signal (main+0x4e947c0) asks every Player's slot main+0xe559b0
// "is this Player busy" before an NPC talk, sign or chest, and refuses the event if ANY answers true. A remote copy
// (parked 500 m up, or busy as its player is in THEIR game) answered "busy", so every such event in our game was
// refused (probe v6, lane 2). Hookshot wrap HOS_COOP_WRAP_EVENT_VETO (patch 0069) asks this at phase 0 with x0, the
// Player component that connected the slot: [comp + kCompActor] is its actor, [actor + kActorTable] its component
// table. The player (1-16) whose listed copy's Player this is, so its vote is dropped (answered "not busy"); 0 keeps
// the game's own answer: a failed read, a 0 table, a table nobody lists, and ALWAYS our own Link's table
// `local_table` (carry-design-a 12:13: even if listed by a reuse slip, our Link's vote is never silenced). A copy being
// deleted stays listed until the Director sees it gone (coop_puppet.cpp), so its lingering body's vote is dropped
// too. Any thread, nothing allocated.
inline constexpr std::uint64_t kCompActor = 0x18;
inline constexpr std::uint64_t kActorTable = 0x270;
// The listed slot (1-16) whose word is `table`, 0 when none (0 never is). Any thread.
std::uint8_t CopyOf(std::uint64_t table);
template <typename Read>
std::uint8_t DropVetoVote(const Read& read, std::uint64_t comp, std::uint64_t local_table) {
    if (comp == 0) return 0;
    std::uint64_t actor = 0;
    std::uint64_t table = 0;
    if (!read(comp + kCompActor, &actor, sizeof actor) || actor == 0) return 0;
    if (!read(actor + kActorTable, &table, sizeof table) || table == 0 || table == local_table) return 0;
    return CopyOf(table);
}
// One log line for a dropped vote: the first of each player's (since the last ClearAll), then every kRefusedEvery-th;
// taken with the refusals (TakeRefusedLines). Any thread (the same short lock).
void NoteVetoDropped(std::uint8_t number);

// The wrap's refusals, for the log (the native player's frame takes them): the first of each player's event name,
// then every kRefusedEvery-th. Any thread (a short lock of our own; nothing the game waits on).
inline constexpr std::uint64_t kRefusedEvery = 600;
void NoteRefused(std::uint8_t number, std::string_view event);
std::vector<std::string> TakeRefusedLines();

}  // namespace CoopNativeGuard
