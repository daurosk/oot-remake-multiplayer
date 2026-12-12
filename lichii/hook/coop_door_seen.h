// SPDX-License-Identifier: GPL-3.0-or-later
// design-door-open-seen-0142 phase 1: a door another player opens is seen opening and shutting here.
//
// The opener's game watches the doors within kNearM of its own Link. When one leaves its rest for an opening command
// (Push_*), or an opening it sent goes on to its shutting command (Close_*), it sends DOOR_PLAY (placement hash,
// command hash). Each other game in the scene plays that command on its own door of that placement through the game's
// play call (the objects Mover's PlayWish, as the chest lid: docs/items.md "The lid opens"), an opening only over the
// door's rest, a shutting only over the opening we played. Nothing is written to the door's logic, lock or collision.
//
// The door table is read from the romfs (reports/design-door-open-seen-0142-appendix.md): the actor's ASRef names
// AS/Door or AS/DoorKokiri, whose 13 commands are Wait (rest), Push_L/_R and Close_L/_R, each also _ByNpc and
// _ByPlayer. Phase 1: the Kokiri Forest doors that open (Obj_Kokiri_Door_A_01, Obj_Kokiri_Door_A_03). The Deku Tree
// has no door a player opens by hand (only room-flag shutters and a gate: appendix), so it adds none.
//
// Pure logic: the glue (coop_objects.cpp) gives it the doors it walked and takes its messages and plays.
// LICHII_COOP_DOOR_SEEN: off unless 1 until the owner's hand check (design section 2, phase 1).
#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages.hpp"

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
};

class DoorSeen {
public:
    static constexpr float kNearM = 4.0f;                        // our Link within this of the door: ours may open it
    static constexpr std::uint64_t kEchoUs = 1'500'000;          // a command we played is not sent back for this long
    static constexpr std::uint64_t kSendWindowUs = 1'000'000;    // at most kSendsPerWindow sends in this window
    static constexpr std::size_t kSendsPerWindow = 2;
    static constexpr std::uint64_t kTakeUs = 1'000'000;          // a play not shown within this is given up
    static constexpr std::uint64_t kShutAfterUs = 5'000'000;     // an opening with no shutting after this: shut here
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
    std::map<std::uint64_t, std::string> sent_open_;          // placement -> the opening we sent (until it shuts)
    std::map<std::uint64_t, std::pair<std::string, std::uint64_t>> echo_;  // placement -> command we played, when
    std::map<std::uint64_t, Watch> watch_;
    std::deque<std::uint64_t> sends_;                          // times of the last sends
    std::vector<Play> plays_;
    std::size_t sent_ = 0;
    std::size_t played_ = 0;
    int opener_lines_ = 0;
};

}  // namespace CoopDoorSeen
