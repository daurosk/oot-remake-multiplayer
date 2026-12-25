// SPDX-License-Identifier: GPL-3.0-or-later
//
// Native puppets phase 3: lifting another player, the hook's side (coop_lift_player.h has the rules;
// docs/native-puppets.md "Lifting another player"). On by default since row 317 (0.13.0); LICHII_COOP_LIFT_PLAYER=0: off, nothing
// here runs, nothing is sent, and the director, the object walk and the input check are as before. Not connected
// (solo, co-op idle): nothing is watched or sent either.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>

#include "coop/host/player_reader.hpp"
#include "coop_lift_player.h"

namespace coop::host {
class Session;
}
namespace coop::net {
class Client;
struct Event;
}

namespace CoopLiftPlayerGame {

// Any thread: the switch (on unless LICHII_COOP_LIFT_PLAYER=0, read once).
bool On();

// Network thread, from the session's on_event (the network lock is held): LIFT_ASK, LIFT_ANSWER and LIFT_PLACE.
void OnEvent(const coop::net::Event& event, coop::net::Client& client);

// Present thread, once per frame, after the puppets and the object walk. `session` null when not connected.
void Frame(const std::optional<std::string>& scene, const std::optional<coop::host::PlayerReading>& reading,
           coop::host::Session* session, std::uint64_t server_now_us);

// Any thread (the input-off wrap): another player's Link holds ours, so our Link's own input check answers
// "off" (the game's check main+0x3025850, wrap 18).
bool OurInputOff();
// throw-fable-2: thrown, flying and out of the carrier's hands: our Link's buttons are NOT held off (its sticks are):
// the game's own jump attack out of Fall. Only meaningful while OurInputOff(). Any thread.
bool OurFlightButtons();
// design-carry-free-actions P1, any thread: our Link is held in the carrier's hands and free to act (its items, sword
// and shield; it never moves: CoopLiftPlayer::HeldVerb at the action-verb wrap). CoopLiftPlayer::HeldFreeRule without
// its menu term: the hookshot sites add CoopPauseWorld::OurInputOff. Always on (P3 removed the P1-P2 kill switch).
bool HeldFree();
// LICHII_COOP_CARRY_FREE_AIMSTICK=1 (off by default; design N5): the move stick passes while our held Link aims
// (CoopLiftPlayer::AimStickPass), and then is no struggle (CoopLiftPlayer::StruggleMask). Any thread.
bool CarryFreeAimStick();
// Game threads (the action-verb wrap): one main-slot ask of our held Link and what HeldVerb made of it; counted, the
// present thread logs each passed verb once per hold and the counts at the hold's end.
void NoteHeldAsk(std::int32_t asked, CoopLiftPlayer::HeldAsk what, std::int32_t main_now);
// Game threads: the input-off wrap (wrap 18) ran for a check while our Link was held free (expected never: it is dead).
void NoteHeldWrap18();


// Read()'s step (coop_hook.cpp): the probe of what our lifted Link plays (logged once per change). The reading is
// sent unchanged (design-carry-free-actions P3: no carried mark any more; its copies play what it plays).
void CarriedPose(const std::optional<coop::host::PlayerReading>& reading);

// Any thread: our Link is lifted now (asked yes, not thrown). Off: false.
bool Carried();

// Any thread: our Link holds another player now (Lifter::Held). Off: false.
bool Lifting();
// warp-held-softlock, any thread: a map change of ours waits: the next lift frame ends the lift our Link is in, outside
// any event. Held: freed, as by a struggle (the carrier is told). Holding another player: the lift ends as when we go
// down (Lifter::EndOurDown). Thrown: nothing, the flight ends by its own landing. No lift: nothing.
void LetGo();

// fix-carry-hookshot-pull, game thread (coop_objects.cpp HookStateCaller): our held Link's hook state as the game's own
// query answered it this frame (CoopLiftPlayer::hook_state), or none (not read, not carried, not the shot). The lift
// frame reads it while fresh (InputOffFresh) and frees the carry when the hook pulls (CoopLiftPlayer::HookPulls).
void SetOurHookState(std::optional<std::int32_t> state);

// Break free (coop_lift_player.h Victim::Struggle): player 1's struggle bits (face buttons and the stick's four
// directions) at each pad read, from hos_coop_pad (any thread). Counts new presses only while our Link is lifted.
void NotePad(std::uint64_t struggle_bits);

} // namespace CoopLiftPlayerGame
