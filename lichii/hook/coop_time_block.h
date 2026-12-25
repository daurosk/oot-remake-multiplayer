// SPDX-License-Identifier: GPL-3.0-or-later
//
// time-block-live: a Song of Time block another player's song moved, moved here while its room is loaded.
//
// A block (Obj_SongOfTimeBlock_A_01) follows its sign (Obj_SongOfTimeSign_A_01). Read from the sign's AI and main 1.1.1:
//   - the sign reads its saved Bool (IsSongOfTimeSymbolChangeState.<Hash>) in the Enter of its root state only. While it
//     is loaded, its blackboard's isActive changes only in ExecuteSongOfTimeSymbolControl (vtable main+0x49d8868), on a
//     message. So the shared Bool (coop_dungeon.h SongOfTimeFlag) alone moved nothing until the room was loaded again;
//   - the song sends the sign 0x33db0001 (switch, and pass it on to the signs linked to this one); a linked sign gets
//     0x33db0002 (switch). On either the sign turns isActive over and sends its blocks 0x33db0003 / 0x33db0004 (on /
//     off), and they play their own appear or vanish, with its effect and sound, and push a player out of the way.
//     A once-only sign that has switched (isEnd) takes no more.
// Here: a loaded sign whose isActive is not what its shared Bool says gets the linked sign's message, 0x33db0002, once.
// Not 0x33db0001: a linked sign has its own shared Bool. The send is the game's own (main+0x285aa60, the shape of
// coop_scrubs.h's), as the sign to itself. Nothing is written into an actor.
//
// Solo: the sign writes the Bool in the update that switches it, so the two agree and nothing is sent.
// LICHII_COOP_TIME_BLOCK=0 sends nothing. Tests: tests/lichii/time_block_test.cpp.
#pragma once

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

#include "coop_puppet.h"

namespace CoopTimeBlock {

namespace addr {
inline constexpr std::uint64_t kSend = 0x285aa60;       // (sender, -, header, payload): the sign's and block's send
inline constexpr std::uint64_t kTransceiver = 0x3e0;    // actor + : its transceiver (the sender)
inline constexpr std::uint64_t kTransceiverId = 0x3e8;  // actor + : its id (u32; -1: none)
inline constexpr std::uint32_t kSwitchMessage = 0x33db0002;  // switch, not passed on
inline constexpr std::uint64_t kHeader = 0x00;          // in our block: u32 receiver id, u32 type, u8 0
inline constexpr std::uint64_t kPayload = 0x10;         // in our block: u8 0
inline constexpr std::uint64_t kBlockSize = 0x20;
}  // namespace addr

// One sign, from the Banc files.
struct Sign {
    std::uint64_t hash;   // its placement's Hash
    std::uint32_t flag;   // the shared Bool that tells its state
    bool starts_active;   // isDefaultActive: its state while the Bool is false
    bool on_rise;         // Spirit Temple room 22: no saved state. Its room sets the Bool when the sign turns active and
                          // never clears it, and nothing reads it: only its change to true while we are here counts
};
std::span<const Sign> Signs();  // 13
const Sign* FindSign(std::uint64_t hash);

// A loaded sign of the last objects walk.
struct Seen {
    std::uint64_t address = 0;
    std::uint64_t hash = 0;
    std::optional<bool> flag;  // its shared Bool now
};

// The bool `isActive` of the actor's blackboard, or nothing (not there).
std::optional<bool> IsActive(CoopPuppet::Guest& guest, std::uint64_t actor);

class Switcher {
public:
    // The sign and its Bool must disagree this long: our own switch writes one just before the other.
    static constexpr std::uint64_t kSettleMs = 1000;
    static constexpr std::uint64_t kLookEveryMs = 100;
    // A sign that did not switch is told again, this many times in all.
    static constexpr std::uint64_t kAgainMs = 3000;
    static constexpr int kMaxSends = 5;
    static constexpr std::uint64_t kWantMs = 2000;  // no walk this long (a load): nothing is sent

    // Present thread, each objects walk. `event`: an event runs in our game (our own song): held until after it.
    void Want(const std::vector<Seen>& signs, bool event, std::uint64_t main, std::uint64_t now_ms);
    // The svc caller (CoopCallers contract, as CoopObstacleEnd::Ender).
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t now_ms);
    // The signs told since the last call (for the log): hash, the state they go to.
    struct Told {
        std::uint64_t hash = 0;
        bool active = false;
    };
    std::vector<Told> TakeTold();

private:
    struct State {
        Seen seen;
        bool rose = false;               // on_rise: its Bool turned true while it was loaded here
        std::uint64_t differs_ms = 0;    // since when the two disagree (0: they agree)
        std::uint64_t sent_ms = 0;
        int sends = 0;
    };
    std::mutex mutex_;  // everything
    std::map<std::uint64_t, State> signs_;  // by actor
    std::vector<Told> told_;
    bool event_ = false;
    std::uint64_t main_ = 0;
    std::uint64_t wanted_ms_ = 0;
    std::uint64_t looked_ms_ = 0;
    std::uint64_t block_ = 0;
    bool asked_malloc_ = false;
    bool failed_ = false;
};

Switcher& TheSwitcher();

}  // namespace CoopTimeBlock
