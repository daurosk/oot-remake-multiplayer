// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string_view>
// Row 287 (Phantom Ganon falls through the floor after a hand-over): the game's own change of a boss's CCT move
// state, called by the module for a boss that was a copy and is made ours. No emulator code: tested in
// tests/lichii/move_state_test.cpp. Not wired into the boss sync yet (reports: shooter-287-222).
//
// The call is OneShotPhysicsCctChangeMoveState's execute, main+0x28fff10 (build e0f3cc, read in the instructions):
//   x0 = node; actor = [[[node + 8] + 8] + 0x1f0]; NextMoveState = u32 at [[node + 0x20] & ~3];
//   it walks the chain of coop_move_probe.h to the machine, and when the current state is another one it ends that
//   state (its vtable + 0x38), zeroes the state's +0x14 (u32) and +0x18 (u8), keeps the old index in machine + 0x5c
//   and writes the new one to machine + 0x58; then it writes its result word to node + 0x18 (top bits 10 = done,
//   11 = a link of the chain was missing). It reads nothing else of the node.
// So the node can be a block of ours: 0x38 bytes, with three pointers into itself. The third one points 0x1f0 below
// the word that holds the actor; the game reads only that word through it.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace CoopMoveState {

constexpr std::uint64_t kChangeExecute = 0x28fff10;  // main+
constexpr std::size_t kBlockBytes = 0x38;

namespace block {
constexpr std::size_t kHolder = 0x08;   // node + 8: -> the block's 0x20
constexpr std::size_t kValue = 0x10;    // u32 NextMoveState (node + 0x10 is not read by the game)
constexpr std::size_t kResult = 0x18;   // u32, written by the game
constexpr std::size_t kValuePtr = 0x20; // node + 0x20: -> kValue
constexpr std::size_t kInner = 0x28;    // [[node + 8] + 8]: -> kActor - 0x1f0
constexpr std::size_t kActor = 0x30;    // the actor
constexpr std::uint64_t kActorSlot = 0x1f0;
}  // namespace block

// The node block for `actor` and move state `next`, as it must stand at guest address `base` (8-byte aligned).
// Nothing when base is 0, not aligned, or below 0x1f0 (the inner pointer would wrap).
std::optional<std::array<std::uint8_t, kBlockBytes>> Block(std::uint64_t base, std::uint64_t actor,
                                                           std::uint32_t next);

// What the game left in the block's result word: true when it ran to the end (a missing link of the chain: false).
bool Done(std::uint32_t result);

// A boss made ours: the move state to ask the game for, or nothing when none is needed. `ours_now` is the state
// its body is in in our game (the copy's own AI left it there); `owners` is the state it was in in the game that
// owned it until now. Both known and different: the owner's. A state the game has no slot for (3 and above) is
// never asked.
std::optional<std::uint32_t> AtMadeOurs(std::optional<std::uint32_t> ours_now, std::optional<std::uint32_t> owners);
// Row 287 (fall guard): the move state a boss fights in, which the game's own return to its battle place sets
// (ExecuteDungeonBossGanondorfReturnToBattleBasePosition, the only NextMoveState 2 of Phantom Ganon's pack:
// reports/phantom-ganon-287.md 3; his CCT stood in 2 the whole fight on both games, offline/phantom-ganon-287-4
// run-182cd53b move probe). Put back at its fight start, the boss is put in this state too: the put-back moves its
// body only, and a body left in the knock-down's state 1 fell again (tester-01111 log: fell, fell, "again: left").
// Nothing for a boss whose battle state is not read (no guess).
std::optional<std::uint32_t> BattleState(std::string_view boss);
// fix-gohma-walls-0144 (owner 12-16 "gohma going through walls and bugging out"; player-reports rows 323, 361): the
// bosses whose COPY follows its owner's CCT move state, through the same change of the game's (kChangeExecute).
// Their move state is changed by their brain (skipped on a copy once the owner's verbs came), not by the action
// verbs a copy is asked, so a copy's body stayed in the state it was in when the owner's verbs came: Queen Gohma's
// copies read Coop_PhysicsCctMoveState=2 (her ceiling state) the whole fight while her owner's went 2 -> 1 -> 0 -> 2
// (ceiling, climb, ground, ceiling; bubba000-20261215 longshot_log.txt 13456..23883 copy rows vs 23921..24091 owner
// rows, fish-20261215 the same). Her body then met the room in the wrong surface's state under its owner's place
// (through walls, into the ceiling), and a game made her owner from it ran her AI on that state ("no move state came
// from its old owner: our own stays").
// fix-boss-copy-body-0151 (owner 12-20, non-leaders: King Dodongo inside the floor and not moving, a Twinrova sister
// and Phantom Ganon unseen or spazzing): that held for EVERY boss, not Gohma alone. Since the one-owner fight
// (design-boss-owner-model-0144 P1a, v0.15.0) a non-leader's boss is a copy for the whole fight and is never made
// ours, so the made-ours put-in (AtMadeOurs) that used to bring each game's body into its owner's state at its turn
// never comes: the copy's body keeps the state it had when the owner's verbs came (its appear / intro state) while
// the Mover writes the owner's place. So every boss and part copy follows; a mirror boss (Dark Link, its own body in
// every game) never.
bool CopyFollowsOwner(std::string_view boss);
// design-boss-rally-0151 phase B (coop_cct_gate.h): a gated copy's ask of the game's change (kChangeExecute) is refused
// when it is its own (not inside the module's own call), the copy is not made ours (lifted) and it names a state other
// than its owner's newest. An owner's state the game has no slot for (3 and above) gates nothing. A mirror boss is never
// handed in (CopyFollowsOwner).
bool CopyRefuses(std::uint32_t owners, std::uint32_t asked, bool own_call, bool lifted);
// The node's result word a refused ask leaves (design review R3): what the function's own end writes when it ran
// (main+0x28fffb0..c4: top bits 10 = done, its low 30 bits kept), so the copy's OneShot ends and its module goes on.
std::uint32_t DoneWord(std::uint32_t was);

}  // namespace CoopMoveState
