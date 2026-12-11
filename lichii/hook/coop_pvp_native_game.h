// SPDX-License-Identifier: GPL-3.0-or-later
//
// PvP on real bodies, the hook's side (coop_pvp_native.h has the rules;
// docs/native-puppets.md section 5). On by default since row 309 (LICHII_COOP_PVP_NATIVE=0 turns it off;
// CoopPvpNative::GlueOn); it still does nothing while PvP is off, without a pvp pack, or with an older peer.
//
// It says our PVP_NATIVE (glue on and a pvp pack), keeps the other games'
// PVP_NATIVE, and picks which players' copies are the _Pvp actor (Wants). The
// attacker: our game's own hit on a _Pvp copy (the object walk reads its Life
// record: NoteCopyHit) becomes a PVP_STRIKE when it is ours. The victim: path
// B (coop_pvp_native.h DecidePathB; the game's own hit on our Link through
// CoopObjects::HurtOurLinkNative, never a life write) and PVP_RESULT. Every
// other game: a landed result is replayed on its copy of the victim. Path B
// takes the game's own count (CoopPvpNative::CountPathB); today's sword
// PVP_HIT of every item from a native attacker is dropped once its strikes are
// seen (DropsLegacy), and we stop sending 242 to a victim once it answered one
// of our strikes (SendsLegacy): one hit path for every item (gap 8).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "coop/host/player_reader.hpp"
#include "coop_pvp_native.h"

namespace coop::host {
class Session;
}
namespace coop::net {
class Client;
struct Event;
}

namespace CoopPvpNativeGame {

// The glue is on (LICHII_COOP_PVP_NATIVE not 0/off: CoopPvpNative::GlueOn), read once.
bool On();
// Once, at configure time: the puppet pack's manifests say "pvp": true.
void SetPackPvp(bool on);
// Network thread, from the session's on_event (the network lock is held).
void OnEvent(const coop::net::Event& event, coop::net::Client& client);
// Present thread, once per frame. `session` null when not connected.
void Frame(const std::optional<std::string>& scene, const std::optional<coop::host::PlayerReading>& reading,
           coop::host::Session* session, std::uint64_t server_now_us);
// Any thread: player `number`'s copy is to be the _Pvp actor now.
bool Wants(std::uint8_t number);
// Any thread: today's PVP_HIT (242) of `cause` (CoopPvpNative::KeyOfCause: every weapon, shot, blast and magic,
// per item kind) from player `number` is dropped (coop_pvp_game.cpp) because our game judges that player's hits
// of that item as strikes: its copy is the _Pvp actor, path B takes life, and a strike of that item has come in
// this connection (until then 242 keeps hurting, so an item whose copy hits are never seen loses no PvP). A hit
// never counts twice (proof 9).
bool DropsLegacy(std::uint8_t number, std::uint8_t cause);
// Row 388 (present thread): our game took `amount` for player `number`'s old PVP_HIT of `cause` at server time
// `server_us`; the same swing's strike settles it instead of taking again (LegacyLedger::Took).
void NoteLegacyTaken(std::uint8_t number, std::uint8_t cause, std::int32_t amount, std::uint64_t server_us);
// Any thread: false once victim `number` answered one of our strikes of `cause`'s item kind (PVP_RESULT) in this
// connection: its game judges those hits natively, so our 242 of it is not sent any more. True before that.
bool SendsLegacy(std::uint8_t number, std::uint8_t cause);
// sweep-fix-b1 (any thread): the life native attacker `number`'s old melee PVP_HIT of `cause` takes here, its
// weapon's own count (CoopPvpNative::LegacyMeleeAmount); nothing: not a native attacker's melee 242 (the 242's own
// amount stays).
std::optional<std::int32_t> MeleeAmount(std::uint8_t number, std::uint8_t cause);
// The object walk (coop_objects.cpp ReadPvpCopies): our game's own new hit on a _Pvp copy, for the next Frame.
void NoteCopyHit(const CoopPvpNative::CopyHit& hit);
// design-owner5c-u10 (the object walk): a form's contact on player `victim`'s copy that our game zeroed (former 0: our
// own form; n: player n's Foe copy), with its kind words and place: what a PVP_HURT of that former on that victim
// replays (CoopPvpNative::FormSwings).
void NoteFormSwing(std::uint8_t former, std::uint8_t victim, const coop::protocol::PvpKind& kind,
                   const CoopPvpNative::Vec3& at);

// Gap 4 (native hits on the victim; reports/pvp-native-hit.md, coop_pvp_native.h "Native hits on the victim").
// Any thread: bit n set while player n's copy's sword may hit our Link (CoopPvpNative::GateOpen), set by Frame.
std::uint32_t BladesOpen();
// The calc thread (coop_objects.cpp PvpBladeCaller): the other players' live _Pvp bodies and their swords, and bit n
// while one of n's swords may still be on the enemy layer (CoopPvpNative::BladeGate::Hot).
void SetNativeBodies(std::vector<CoopPvpNative::NativeBody> bodies, std::uint32_t hot);
// The game thread, our Link's Life step (hookshot, patch 0007), once per NEW hit id: the record's attacker word and
// attacker place, the frame's damage `sum` and our life before it. Returns the damage the game takes (the sum, or 0
// when a copy's sword hit while its gate is closed) and queues a credit for Frame.
// `strength`: the record's strength word (design-form-damage D3: the Foe hit line).
std::int32_t OnOurLinkStep(std::uint64_t attacker, const CoopPvpNative::Vec3& from, std::int32_t sum,
                           std::optional<std::int32_t> life_before, std::uint32_t strength = 0);
// fix-pvp-gate-closed-hits-0142: player `number`'s owed path-B take (CoopPvpNative::OwedTakes) is settled another
// way: its replay was taken (the game thread, our Link's Life step; 0: every player's, the replay names nobody) or its
// life written (CoopObjects' pvp_ loop). Any thread.
void OwedSettled(std::uint8_t number);

} // namespace CoopPvpNativeGame
