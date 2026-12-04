// SPDX-License-Identifier: GPL-3.0-or-later
//
// Enemy forms in co-op (row 342 P3), the game's side. The rules are in coop_form_copies.h; this file hands them the
// game and the session:
// - our form (coop_enemy_forms_game.cpp tells SetOurs each frame and OurMoveTaken for each move the game took) is
//   sent as PLAYER_FORM and FORM_MOVES (Frame, present thread, only in a session);
// - the others' messages (OnEvent, network thread) become copies: Frame asks the copy director for each wanted
//   CoopFormCopy_<X> at that player's sampled place (CoopSpawn::Director::SetFormCopies, the game's own create);
// - the caller (calc thread, CoopCallerOrders::kFormCopies) asks each live copy the sender's moves at once through
//   the game's request action verb with no AI node (design-forms-native-463 P1 (a): the copy has no AI, so it asks
//   as the game's own node-less ask and our own form do, CoopEnemyFormsGame::kNoNode), sets every rigid body of it to
//   layer mask 0 by the game's own setter (it pushes nobody: coop_form_copies.h Body) and so puts it on the player's
//   sampled place every frame through the game's physics-aware setter (it has no world contact of its own);
// - the action and brain verb wraps (hookshot, any game thread): a copy's own AI's asks are answered as taken (no
//   node learnt), its own brain changes refused; the world's (fall, land, hit reactions, death) stay the game's;
// - the puppet glue (coop_fairy.cpp Publish) hides the Link copy of every player whose form copy is live.
// Forms off (LICHII_COOP_ENEMY_FORMS=0), no session, or a pack without the copy: nothing is sent or made.
#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages.hpp"
#include "coop_boss_native.h"

namespace coop::host {
class Session;
}
namespace coop::net {
struct Event;
}

namespace CoopFormCopiesGame {


// coop_enemy_forms_game.cpp, present thread, each frame: our form now (on: its Session's epoch and enemy kind).
void SetOurs(bool on, std::uint64_t epoch, std::string_view kind);
// coop_enemy_forms_game.cpp, calc thread: a move our form's game took (the request action verb answered taken).
void OurMoveTaken(const coop::protocol::BossAction& action, std::string_view variant = {});

// Network thread (coop_hook.cpp's event loop).
void OnEvent(const coop::net::Event& event);
// Present thread, each frame, before the puppets are planned. session null: not connected.
void Frame(std::uint64_t main_base, const std::optional<std::string>& scene, coop::host::Session* session,
           std::uint64_t server_now_us);
// Present thread (coop_fairy.cpp Publish): the players whose Link copy is hidden (their form's copy is live).
std::set<std::uint8_t> HideLinkOf();
// design-form-attack A3m (NC1), any thread: the player whose live Foe copy (CoopFormFoe_<X>) `actor` is; nothing
// for any other actor. A hit on our Link by it is the game's own hit (the enemy's swing).
std::optional<std::uint8_t> FoeCopyOf(std::uint64_t actor) noexcept;
// design-form-damage D3 step 3, the game's Life step (any game thread): a hit on our Link (`on_form` false) or on our
// form whose attacker is a live Foe copy is queued for PVP_HURT; true when `attacker` is one (whatever the sum).
bool NoteFoeStepHit(std::uint64_t attacker, std::int32_t sum, std::optional<std::int32_t> life_after,
                    std::uint32_t strength, bool on_form);
// The present thread (CoopPvpNativeGame's Frame): the PVP_HURTs of the Foe hits queued since the last call, each
// logged ("form foe: ...", CoopFormCopies::FoeHitLine).
std::vector<coop::protocol::PvpHurt> TakeFoeHurts();


// The wraps (any game thread).
bool IsCopy(std::uint64_t bsa) noexcept;
bool OnBrainVerb(std::uint64_t bsa, bool own, std::int32_t now) noexcept;  // (as CoopEnemyFormsGame::OnBrainVerb)
bool OnRequest(std::uint64_t bsa, const CoopBossNative::Request& request, bool own, std::uint64_t* answer,
               std::optional<std::int32_t> brain);  // (as CoopEnemyFormsGame::OnRequest)

}  // namespace CoopFormCopiesGame
