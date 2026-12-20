// SPDX-License-Identifier: GPL-3.0-or-later
// design-door-open-seen-0142 phase 1 + 2, build-sync-world-0144 P1: a door another player opens is open here too, as
// that player's door (the opener's game owns the door's open state while it is open).
//
// The opener's game watches the doors within kNearM of its own Link. When one leaves its rest for an opening command
// (Push_*), or an opening it sent goes on to its shutting command (Close_*), it sends DOOR_PLAY (placement hash,
// command hash). Each other game in the scene plays that command on its own door of that placement through the game's
// play call (the objects Mover's PlayWish, as the chest lid: docs/items.md "The lid opens"), an opening only over the
// door's rest, a shutting only over the opening we played. Nothing is written to the door's logic, lock or collision.
//
// The door table is read from the romfs (reports/design-door-open-seen-0142-appendix.md): the actor's ASRef names
// AS/Door or AS/DoorKokiri, whose 13 commands are Wait (rest), Push_L/_R and Close_L/_R, each also _ByNpc and
// _ByPlayer; AS/DoorDungeon(Big) has Push_L/_R and Close_L/_R only, no Wait (its rest is a finished Close_* or nothing).
// The table: every door a player opens by hand whose AS is one of those (appendix): the Kokiri, Kakariko, Lake, Lon Lon
// Ranch and Graveyard doors and the Forest, Shadow and Fire Temple and Market shop dungeon doors. Never a room-flag
// shutter (*_SwitchShutter_*: it follows the shared flags), a gate with its own AS, or an NPC-only door.
//
// Owner state (build-sync-world-0144 P1): while its door stays open, the opener's game sends its opening again every
// kResendUs, so the opener's open state is what the others hold. A door that shuts itself here while the opener's is
// still open (its opening heard within kOwnerLiveUs) is opened again, at most kMaxReopens times a play; then it is left
// to the door until the opener's door has been at rest. The opener stops resending a door that never comes back to
// rest within kNeverRestUs (the others then shut theirs when its word lapses). The door's collision is its kinematic
// body (Ptm_KinematicDoor_01), moved by the same command's animation: nothing is written to its logic, lock or body.
//
// Pure logic: the glue (coop_objects.cpp) gives it the doors it walked and takes its messages and plays.
// LICHII_COOP_DOOR_SEEN=0 turns it off (on by default since build-sync-world-0144 P1, design phase 2).
#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages/world.hpp"

namespace CoopDoorSeen {

inline constexpr std::string_view kRest = "Wait";

// The AS of a door actor this table knows ("Door", "DoorKokiri"), or empty: not a door that is shown.
std::string_view AsOf(std::string_view actor);
// FNV-1a 32 of the command name; never 0 for a name of the table.
std::uint32_t CommandHash(std::string_view name);
// The table's command with that hash, or empty.
std::string_view CommandOf(std::uint32_t hash);
bool IsOpening(std::string_view command);   // Push_*
bool IsShutting(std::string_view command);  // Close_*
// Rest: the rest command, a shutting (its end is the shut door) or nothing playing.
bool AtRest(std::string_view command);
// The shutting command that ends an opening: Push_R_ByPlayer -> Close_R_ByPlayer; empty when not an opening.
std::string ShuttingOf(std::string_view opening);

// A door of the table, as the walk saw it now.
struct Door {
    std::uint64_t address = 0;
    std::uint64_t placement = 0;  // placement hash
    std::string name;             // actor name
    std::string command;          // AS slot 0's command now ("" when nothing)
    coop::protocol::Vec3 at{};
};

// A play for the Mover: `command` on the door at `address`, only over a slot 0 name holding one of `only_over`
// ('|'-split, PlayWish::only_over).
struct Play {
    std::uint64_t address = 0;
    std::uint64_t placement = 0;
    std::string command;
    std::string only_over;
    std::uint64_t since_us = 0;  // also the PlayWish's sample: one play, never framed again
    bool shown = false;          // the door showed it once
    std::uint64_t heard_us = 0;  // the opener's latest word for this door (its opening sent again while open)
    int reopens = 0;             // times the door shut itself here while the opener's stayed open
};

class DoorSeen {
public:
    static constexpr float kNearM = 4.0f;                        // our Link within this of the door: ours may open it
    static constexpr std::uint64_t kEchoUs = 1'500'000;          // a command we played is not sent back for this long
    static constexpr std::uint64_t kSendWindowUs = 1'000'000;    // at most kSendsPerWindow sends in this window
    static constexpr std::size_t kSendsPerWindow = 2;
    static constexpr std::uint64_t kTakeUs = 1'000'000;          // a play not shown within this is given up
    static constexpr std::uint64_t kResendUs = 1'000'000;        // the opener sends an open door's opening again
    static constexpr std::uint64_t kOwnerLiveUs = 2'500'000;     // no word from the opener this long: its door is shut
    static constexpr std::uint64_t kNeverRestUs = 10'000'000;    // an opening not back at rest by then: no longer sent
    static constexpr int kMaxReopens = 3;                        // a door that shuts itself here: opened again at most
    static constexpr std::uint64_t kPendingUs = 2'000'000;       // a message for a door not loaded is kept this long
    static constexpr std::uint64_t kWatchUs = 5'000'000;         // slot 0 logged this long after each play (proof)
    static constexpr std::size_t kMaxPending = 32;
    static constexpr int kMaxOpenerLines = 20;                  // our Link's command at an opening (proof), per run

    struct Out {
        std::vector<coop::protocol::DoorPlay> send;
        std::vector<std::string> notes;
    };

    // Network thread's messages, queued by the glue and handed over on the share step.
    void Receive(const coop::protocol::DoorPlay& message, std::uint64_t now_us);

    // Every share step. `doors`: the table's doors loaded now. `link`: our Link's place (none: not known).
    // `others`: the other players' places in our scene (fresh samples). `link_command`: our Link's AS slot 0 now.
    void Tick(std::uint64_t now_us, const std::vector<Door>& doors, const std::optional<coop::protocol::Vec3>& link,
              const std::vector<coop::protocol::Vec3>& others, std::string_view link_command, Out& out);

    // The plays the Mover keeps on wanting (one per door at most).
    const std::vector<Play>& Plays() const { return plays_; }

    // A scene change: the doors are new.
    void Reset();

    std::size_t Sent() const { return sent_; }
    std::size_t Played() const { return played_; }

private:
    struct Pending {
        coop::protocol::DoorPlay message;
        std::uint64_t at_us = 0;
    };
    struct Watch {
        std::string played;
        std::string last;
        std::uint64_t until_us = 0;
        std::uint64_t since_us = 0;
    };
    void Take(const Pending& p, const Door& door, std::uint64_t now_us, Out& out);
    void Note(Out& out, std::string line) { out.notes.push_back(std::move(line)); }

    std::deque<Pending> pending_;
    std::map<std::uint64_t, std::string> last_;               // placement -> command at the last tick
    struct Opened {
        std::string command;     // the opening we sent (until it shuts)
        std::uint64_t since_us = 0;
        std::uint64_t sent_us = 0;
        bool quiet = false;      // never came back to rest: no longer sent
    };
    std::map<std::uint64_t, Opened> sent_open_;               // placement -> our open door
    std::map<std::uint64_t, std::uint64_t> left_;             // placement -> the opener's last word, for a door left
                                                              // to itself here (it kept shutting, never took, or ours)
    std::map<std::uint64_t, std::pair<std::string, std::uint64_t>> echo_;  // placement -> command we played, when
    std::map<std::uint64_t, Watch> watch_;
    std::deque<std::uint64_t> sends_;                          // times of the last sends
    std::vector<Play> plays_;
    std::size_t sent_ = 0;
    std::size_t played_ = 0;
    int opener_lines_ = 0;
};

}  // namespace CoopDoorSeen
