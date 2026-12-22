// SPDX-License-Identifier: GPL-3.0-or-later
// Heroes vs Villains step 3 (docs/heroes-villains.md "Possession"): the take in the game. A Villain who touches an
// enemy asks the server (POSSESS_ASK); on "possessed" the enemy is hidden (brain verb 62) and the Villain form
// (CoopFormVillain_<X>) is made at its place; the hidden enemy is carried with the form. The form's end puts the
// enemy back at the form's place (released); the form's death kills it there through the game's hit path (died,
// with the last Hero who hit it). Every other game hides its copy of that enemy while it is possessed.
#pragma once

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages/objects.hpp"
#include "coop_hv_raise.h"

namespace coop::net {
class Client;
struct Event;
}  // namespace coop::net
namespace coop::host {
class Session;
}  // namespace coop::host

namespace CoopHvGame {

// One live enemy of the objects walk (present thread), with its shared id (none: not shared, never taken).
struct Seen {
    std::uint64_t actor = 0;
    std::string name;
    std::array<float, 3> at{};
    std::int32_t life = 0;
    std::optional<coop::protocol::ObjectId> id;
};

// The mode is on (any thread): the walk then collects the enemies for NoteEnemies.
bool On() noexcept;
// The objects walk, each walk while On: the game's main base, the living enemies and our Link's place.
void NoteEnemies(std::uint64_t main, std::vector<Seen> enemies, const std::array<float, 3>* link);
// The Malice raise (coop_hv_raise.h). A spirit's Y (`said` false) or `/raise`: one more of the nearest enemy asked of
// the server. Any thread.
void AskRaise(bool said);
// The objects walk, the mode on or off (what was raised stays): the scene, before the walk's actors; then the actors and
// the director's live ones by our keys. Answers those newly made (to share as ours) and the names still being made (an
// unknown actor of such a name is not shared until it is known whose it is).
struct RaiseWalk {
    std::vector<CoopHvRaise::Made> bound;
    std::vector<std::string> waiting;
};
void RaiseScene(std::string_view scene);
RaiseWalk OnRaiseWalk(const std::vector<std::uint64_t>& actors, const std::map<std::uint64_t, std::uint64_t>& live);
// Those to have on the director's list.
std::vector<CoopHvRaise::Made> Raised();
// A new game process: its actors are gone.
void ForgetRaised();
// A chat line: true when it was `/malice` (its answer, our Malice meter, shows as a chat line) or `/raise`. Any thread.
bool OnChat(std::string_view text);
// Network thread (the session's on_event): POSSESS_STATE, MALICE_STATE, the connection's end.
void OnEvent(const coop::net::Event& event, coop::net::Client& client);
// Present thread, each frame: our POSSESS_ASK and POSSESS_STATE sent (`session` null: not connected).
void Frame(coop::host::Session* session);
// Any thread: the chat lines for our player since the last call (a refused take and why).
std::vector<std::string> TakeLines();
// Any thread: player `player` struck our form (the killer if it dies within 5 s).
void NoteFormHit(std::uint8_t player) noexcept;
// Any thread: the enemy our form holds hidden (0: none). NEXT2-13 row 6: the form's own swing hit it where it is
// carried (on the form's place) and killed it, which ended the possession; its Life step takes nothing while held.
std::uint64_t HeldActor() noexcept;

}  // namespace CoopHvGame
