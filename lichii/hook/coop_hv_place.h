// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains setup, Phase 2 (design-hv-setup-menu-0144): the place. The host's Place row keeps hv_place (one of
// coop::protocol::kHvPlaces, or the whole world); the server copies it into its HV_SETUP at the Start, and each game,
// once per setup number, sends its Link to that dungeon's entrance by the game's own map change event
// (CoopTeleport::MapChange: Dm_SY_BancChangeGo, as an entrance does it). The pure part: the floors flag a row is read
// by, and the Mover that decides when to ask. No emulator code (tests/lichii/hv_place_test.cpp).
//
// When the Mover asks: Link in play (a scene read), no event running and no game menu in front, for kSettleMs in a row
// (the first frames after a load are not asked: design Not proven 3). After an ask it waits kWaitMs for the scene (the
// map change asks itself for 5 s, then the load); not there by then, it asks again once settled, kTries times at most,
// then one chat line (GiveUpLine: "could not move you to <place>: ..."). No second mover.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/heroes_villains.hpp"
#include "coop/protocol/messages.hpp"

namespace CoopHvPlace {

// The chat line when the move gave up (kTries, or the map change refused): "Heroes vs Villains: could not move you to
// <name>: ..." with what this player does instead (the host has no host to /teleport to).
std::string GiveUpLine(std::string_view name, bool host);
// The host's /round start (and the Start round row) while a started setup's place is not where the host stands: the
// server drops that round (its rounds are played there only), so the chat says why. "" when the round may start: no
// place, or the host there, or no scene read (the server decides then).
std::string RoundOutsideLine(std::string_view place, std::string_view scene, std::string_view name);

inline constexpr int kTries = 3;
inline constexpr std::uint64_t kSettleMs = 1000;
inline constexpr std::uint64_t kWaitMs = 15000;

// DungeonInfo.<scene>.EnteredFloorBit of kHvPlaces[row] (a UInt; not 0: this save entered that dungeon).
std::string FloorsFlag(std::size_t row);

// The entered bits (bit i: kHvPlaces[i]) from a reader of each row's floors (nothing when unreadable): nothing when no
// row could be read (no save in play).
template <typename ReadFloors>
std::optional<std::uint16_t> Entered(ReadFloors read) {
    std::uint16_t bits = 0;
    bool any = false;
    for (std::size_t i = 0; i < coop::protocol::kHvPlaces.size(); ++i) {
        const std::optional<std::uint32_t> v = read(i);
        if (!v) continue;
        any = true;
        if (*v != 0) bits = static_cast<std::uint16_t>(bits | (1u << i));
    }
    return any ? std::optional<std::uint16_t>(bits) : std::nullopt;
}

class Mover {
public:
    // The server's HV_SETUP: a started setup with a place is the target (once per number); anything else drops it.
    // host: this game is the session's host (its give-up line cannot send it to the host).
    void Setup(const coop::protocol::HvSetup& s, bool host = false);
    // A new session (WELCOME): setup numbers start again, so none counts as done.
    void NewSession();
    // The connection lost: the waiting move dropped, the moved number kept (a rejoin's HV_SETUP, the same number,
    // moves nobody again).
    void Drop();

    struct Facts {
        bool in_play = false;          // Link in a scene (a reading with a scene)
        bool busy = false;             // an event runs or a game menu is in front
        // rca-trial-start-warp-0144: our Link's actor exists (PlayerReading::link_actor). The scene outlives him after
        // a load (the GameUI copy, issue #341): with no Link the map change event has nobody to bind, so no ask.
        bool link = false;
        std::string scene;             // our scene ("" none)
        std::uint64_t now_ms = 0;
    };
    struct Step {
        bool ask = false;              // ask CoopTeleport::MapChange(scene, start) now
        std::string scene, start;
        std::vector<std::string> log;  // "hv place: ..." lines (without "coop: ")
        std::string chat;              // a line for our chat ("" none)
    };
    Step Frame(const Facts& f);
    // The ask was not taken (MapChange false: teleport or its map change event off, no start point; or our Link stands
    // in a boss rematch stage, CoopTeleport::LentGearScene): no more tries. `why` ends the log line.
    Step Refused(std::string_view why = "the map change is off here");
    bool Waiting() const { return target_.has_value(); }

private:
    struct Target {
        std::uint32_t number = 0;
        std::string scene, start;
        bool host = false;
    };
    std::optional<Target> target_;
    std::optional<std::uint32_t> done_;   // the last setup number moved (or given up)
    int tries_ = 0;
    bool asked_ = false;
    bool taken_ = false;                  // left play after the ask (the load)
    std::uint64_t asked_ms_ = 0;
    std::optional<std::uint64_t> settled_since_;
    void Finish();
};

}  // namespace CoopHvPlace
