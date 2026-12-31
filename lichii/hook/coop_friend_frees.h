// SPDX-License-Identifier: GPL-3.0-or-later
//
// A friend's hit frees you (docs/boss-multiplayer.md, "A friend's hit frees you"): another player's hit on the Like
// Like, ReDead, Gibdo or Dead Hand's hand that holds our Link ends that (its AI is asked to choose again, and the game's
// own leaving step lets go), and it does not grab him again for 5 s. In a multiplayer fight a hit on the ReDead or Gibdo
// whose scream froze him wakes him too. Mashing the buttons works as ever. Solo: never. The option off
// (CoopEnhance::ForFight) or nobody else near: the Like Like only.
//
// All of it runs in the game of the player who is held: his Link is frozen there, and the one that grabs him is run
// there (an enemy grabs its own game's Link only). A frozen Link hits nothing, so a holder that loses life then was hit
// by a friend: this is seen on a copy as well, and no message is needed.
//
// Threads: the objects walk and the wrap of the action request take one lock. No game code. Tests:
// tests/lichii/friend_frees_test.cpp.
#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string_view>
#include <vector>

namespace CoopFriendFrees {

using Point = std::array<float, 3>;

inline constexpr std::int32_t kGrab = 112;    // BasicAttack: the ReDead's, the Gibdo's and the hand's grab
inline constexpr std::int32_t kFrozen = 239;  // our Link's InterruptSleepParalysis, the scream's reaction

bool Screams(std::string_view name);  // a ReDead or a Gibdo
bool Holds(std::string_view name);    // ... or Dead Hand's hand or a Like Like

inline constexpr std::uint64_t kMercyMs = 5'000;  // no new freeze or grab for this long after a friend's hit
inline constexpr std::uint64_t kAgainMs = 150;    // still frozen: woken again
inline constexpr std::uint64_t kLetGoMs = 250;    // the hit's own reaction has this long to end a grab
inline constexpr float kScreamM = 8.0f;           // the one that screamed is at most this far from our Link
inline constexpr float kHoldM = 2.5f;             // one that holds him

struct Holder {
    std::uint64_t address = 0;
    std::uint64_t bsa = 0;
    Point at{};
    std::int32_t life = 0;
    bool screams = false;  // Screams(name)
    bool shouting = false; // plays its 'Shout' now
    bool ours = false;     // this game runs it
    std::int32_t verb = 0; // its action now
    bool like = false;     // a Like Like: it holds only while our Link rides it, and needs no option
    bool rides = false;    // our Link rides it now (the game's own Rider)
};

enum class Ask : std::uint8_t {
    leave,  // goes on
    busy,   // not now: answered as a slot that is busy
    wait,   // becomes a Wait: it lets go
};

class Rescue {
public:
    struct Did {
        bool wake = false;            // ask our Link's Wait now
        std::uint64_t freed_by = 0;   // a screamer's address: a friend's hit on it woke him (once each)
        std::uint64_t let_go = 0;     // a holder a friend hit: its AI chooses again (once each)
        std::uint64_t ended = 0;      // that one holds him no more (once each)
        std::uint64_t kept = 0;       // ... or still does when the 5 s are over (once each)
        std::uint8_t by = 0;          // whose hit it was (player number), with let_go, ended and kept
    };
    // Once a frame: the holders there, our Link (nothing: down or not there) and whether he is frozen now.
    Did Walk(bool on, const std::vector<Holder>& holders, const std::optional<Point>& link, bool frozen,
             std::uint64_t now_ms);
    // One of ours that has our Link in its grab (or is about to), when a friend's hit comes in.
    bool Grabs(std::uint64_t address) const;
    // Player `by`'s hit goes into `address` now.
    void Hit(std::uint64_t address, std::uint8_t by, std::uint64_t now_ms);
    // An ask of an enemy we run: `running` its action now.
    Ask On(std::uint64_t bsa, std::int32_t verb, std::int32_t running, std::uint64_t now_ms) const;
    // Our Link's own ask: a new freeze is left out.
    bool Skips(std::int32_t link_verb, std::uint64_t now_ms) const;
    void Reset();

private:
    bool Mercy(std::uint64_t now_ms) const {
        return (on_ || like_free_) && freed_ms_ != 0 && now_ms < freed_ms_ + kMercyMs;
    }
    bool Has(const Holder& h) const;                 // it holds our Link now (mutex_ held)
    bool GrabsLocked(std::uint64_t address) const;

    mutable std::mutex mutex_;
    bool on_ = false;
    std::vector<Holder> holders_;
    std::optional<Point> link_;
    std::uint64_t screamer_ = 0;  // the one that froze him
    std::int32_t screamer_life_ = 0;
    std::uint64_t freed_ms_ = 0;
    std::uint64_t freed_by_ = 0;
    std::uint64_t woke_ms_ = 0;
    bool like_free_ = false;       // the last release was a Like Like's: its mercy needs no option
    std::uint64_t let_go_ = 0;     // to be told by the next Walk
    std::uint64_t watched_ = 0;    // told, not yet seen to let go
    std::uint64_t hit_ = 0;        // the holder the last friend's hit freed: its next grab ask is a Wait at once
    std::uint8_t by_ = 0;
};

Rescue& TheRescue();

}  // namespace CoopFriendFrees
