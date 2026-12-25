// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage: the run's pots (design-trial-pots-and-drops-0153, on design-trial-six-merge-0153): a few of
// the game's own pots stand in the arena and come back every third wave. What falls out of one is the game's own drop:
// rupees and hearts, and what each player is short of (seen in the two game run: reports/run-trial-props-0152.md NP3),
// shared or each player's own as any pot's (coop_drops.h). Now and then one holds a power besides: a fairy, a Deku
// flash or Din's flare, that helps everyone in the run at once.
//
//   who       The run's owner makes the pots (the prop helper, coop_rogue_prop_game.h: shared, so every game has a real
//             one, breaks it, lifts it and throws it), and tells which are broken in the run's "pots" value
//             (docs/protocol.md).
//   by whom   The sync names a breaker by the last hit, else by who stood near: a guess when a pot broke by itself. A pot
//             gone before it settled (kSettleMs) is nobody's and is made again elsewhere.
//   a power   At most one a set, none in the first (PowerPot: from the seed, so a new owner knows it too). Only a player's
//             own hit or throw sets it off, by the game's records (CoopRoguePropGame::Gone::struck), never the guess
//             above. The owner decides which it is as it breaks (PowerOf) and tells it with the break (Broken::content);
//             every game then does its own part (TakeGifts, hookshot/src/coop_rogue_pots_game.cpp).
//   when      Wave 1 and every third after (4, 7, ...); one that falls on a boss wave waits for the next. Only the pots
//             that are gone are made again, at fresh places.
//   where     The arena's floor markers when it has enough of them, else the learned floor points too; off the players and
//             off every other prop.
// Pure but for the props it is handed: no emulator code. hookshot/src/coop_rogue_pots_game.cpp runs it as a feature of
// the run. Test: tests/lichii/rogue_pots_test.cpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_rogue_prop.h"
#include "coop_rogue_prop_game.h"
#include "coop_rogue_run.h"

namespace CoopRoguePots {

using CoopRogueProp::Marker;
using CoopRogueProp::Point;

// ---- the numbers ----
inline constexpr std::size_t kPotsRoom = 4;      // a sealed room
inline constexpr std::size_t kPotsField = 8;     // a circle in the field
inline constexpr unsigned kRefillEvery = 3;
inline constexpr float kOffPlayerM = 6.0f;       // no pot comes nearer to a player
inline constexpr float kFieldInM = 45.0f;        // of the circle's middle
inline constexpr unsigned kPowerOneIn = 12;      // a pot holds a power (at most one a set)

// The wave the set standing in 'wave' was due at (never a boss wave); 0: none yet.
unsigned SetOf(unsigned wave);

struct Ground {
    std::span<const Marker> floor{};   // the arena's markers first, then the learned points
    std::size_t table = 0;             // how many are markers
    std::span<const Point> players{};
    float centre_x = 0.0f, centre_z = 0.0f;
    bool circle = false;
};
// At most 'n' places in an order the seed and the set give; the same input, the same places.
std::vector<Point> PotPlaces(std::uint64_t seed, unsigned set, const Ground& ground, CoopRogueProp::Places taken,
                             std::size_t n);

// ---- the powers ----
enum class Power : std::uint8_t {   // (on the wire: Broken::content; a newer game's unknown one does nothing here)
    none = 0,
    fairy = 1,   // every player standing in the run: full life
    flash = 2,   // the enemies near the breaker: stunned (the arsenal's power_flash)
    ember = 3,   // ... alight (power_ember)
};
const char* PowerName(Power p);
// Which of the 'n' pots of a set holds its power; none: none of them, and never in the run's first set.
std::optional<std::size_t> PowerPot(std::uint64_t seed, unsigned set, std::size_t n);
// What it is: a fairy when anyone standing has at most half his life, else a flash or a flare by the seed.
Power PowerOf(std::uint64_t seed, unsigned set, bool hurt);
struct Gift {
    Power what = Power::none;
    std::uint8_t by = 0;   // the player who broke it (solo: 0)
    bool ours = false;     // our Link did
    bool operator==(const Gift&) const = default;
};

// ---- the "pots" value, after the head ----
inline constexpr std::size_t kBody = 20;
inline constexpr std::size_t kEvents = 3;
struct Broken {
    std::uint8_t seq = 0;   // 1 to 255 and round again; 0: none
    std::uint8_t pot = 0;
    std::uint8_t by = 0;
    std::uint8_t content = 0;   // the Power it set off (0: none)
    bool operator==(const Broken&) const = default;
};
struct Wire {
    std::uint16_t set = 0;       // the wave its set was made for
    std::uint8_t made = 0;       // pots of the set
    std::uint16_t broken = 0;    // a bit a pot
    std::uint8_t powers = 0;     // powers left in the set
    std::uint8_t seq = 0;        // the newest event
    std::array<Broken, kEvents> events{};
    bool operator==(const Wire&) const = default;
};
std::vector<std::uint8_t> PackBody(const Wire& w);
std::optional<Wire> UnpackBody(std::span<const std::uint8_t> body);
// Whether event 'seq' is newer than 'last' (0: before the first).
bool Newer(std::uint8_t seq, std::uint8_t last);

// ---- one game's side of the run's pots ----
struct Frame {
    CoopRogue::RunInfo run{};
    bool owner = false;
    bool in_arena = false;
    bool session = false;
    bool props = true;             // every game in the run knows the props
    bool hurt = false;             // the owner: a player standing in the arena has at most half his life
    std::uint8_t self = 0;         // our player number (solo: 0)
    std::uint64_t now_ms = 0;
    std::vector<Point> mates{};    // the other players drawn here
    std::size_t table = 0;         // the arena's markers in the look's floor
    bool circle = false;
    float centre_x = 0.0f, centre_z = 0.0f;
};

class Pots {
public:
    static constexpr std::uint64_t kPlaceEveryMs = 500;   // a pot with no free place is tried again
    static constexpr std::uint64_t kWordMs = 1000;        // (a session) the sync's word on who broke it, at the latest
    static constexpr std::uint64_t kSettleMs = 3000;      // gone sooner than this after it was made: by itself
    static constexpr unsigned kRemakes = 3;               // so often in one set, then it waits for the next
    // An event stays in the value this long at least: a value goes out about once a second when every key has one.
    static constexpr std::uint64_t kEventMs = 1200;

    // Each frame of the run. The lines are for the log.
    std::vector<std::string> Step(CoopRoguePropGame::Props& props, const Frame& f);
    std::vector<std::uint8_t> Pack() const { return wire_.set == 0 ? std::vector<std::uint8_t>{} : PackBody(wire_); }
    // The owner's value as a guest has it; empty: cleared.
    void OnValue(std::span<const std::uint8_t> body);
    // The run is ours from here: what stands and the last value go on.
    void TakeOver() { adopt_ = true; }
    void End();

    unsigned BrokenByMe() const { return by_me_; }   // in this run
    unsigned PowerTaken() const { return powers_me_; }   // the powers our player set off, in this run
    // The powers set off since the last call, once each, for our game's part of them.
    std::vector<Gift> TakeGifts() { return std::exchange(gifts_, {}); }

private:
    enum class Is : std::uint8_t { gone, wanted, asked, stands, left };
    struct Slot {
        Is is = Is::gone;
        std::uint64_t key = 0;       // the prop helper's (0: one handed to us)
        std::uint64_t address = 0;
        unsigned remakes = 0;        // in this set, after it went by itself
        std::uint64_t bound_ms = 0;
        std::uint64_t left_ms = 0;
        bool again = false;          // left, and a refill came before the word on who broke it
    };

    void Own(CoopRoguePropGame::Props& props, const std::vector<CoopRoguePropGame::Shared>& standing, const Frame& f,
             std::vector<std::string>& lines);
    void Adopt(CoopRoguePropGame::Props& props, const std::vector<CoopRoguePropGame::Shared>& standing);
    void Refill(const Frame& f, std::vector<std::string>& lines);
    void Place(CoopRoguePropGame::Props& props, const Frame& f);
    // A pot of ours is gone; by whom ('known'), or nobody can say. 'hit': by his own hit or throw, not by a guess.
    void Settle(std::size_t i, std::uint8_t by, bool known, bool hit, const Frame& f, std::vector<std::string>& lines);
    void Tell(std::uint64_t now);

    Wire wire_{};                    // ours, or the owner's as last heard
    std::vector<Slot> slots_{};      // the owner's
    std::array<std::uint64_t, kEvents> told_ms_{};
    std::deque<Broken> untold_{};    // events that wait for room in the value
    std::vector<Broken> heard_{};    // a guest: new ones, for the next step
    bool heard_any_ = false;         // a value was heard: what comes after it is news
    bool adopt_ = false;
    std::optional<unsigned> loads_{};          // Props::Loads as last seen
    std::uint64_t loaded_ms_ = 0;    // our game loaded the arena again (0: not in this run)
    std::uint64_t place_ms_ = 0;
    unsigned shuffle_ = 0;           // other places after one that was no good
    unsigned by_me_ = 0;
    unsigned powers_me_ = 0;
    std::vector<Gift> gifts_{};
};

}  // namespace CoopRoguePots
