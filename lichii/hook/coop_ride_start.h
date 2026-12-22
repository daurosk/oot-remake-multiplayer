// SPDX-License-Identifier: GPL-3.0-or-later
//
// The Shadow Temple ship leaves for everyone in its room together (design-census-ship-0152).
//
// The cause: the ship's graph reads one thing, the flag ShadowTemple_RoomB3FB4FJ_Departure: its rise 0 -> 1 boots the
// ship, deletes the song spot and arms the way back. That flag is a per-visit flag (ResetTypeValue 9) each game
// clears itself, so it is not in the shared list: one player's song moved only their own ship.
//
// The share is the START, not the flag: a game whose flag rises by its own play sends the flag's name once
// (DUNGEON_EVENT: relayed to the sender's scene, never kept, so a later joiner finds their ship at the dock). A game
// that gets it sets its OWN flag to 1 once, by the game's own flag setter, only when its Link is in the ship's room, its flag
// is 0 and its ship is at home. All that follows (the ride, the sinking, the ship's return, the flag's clear) is
// each game's own.
//
// The played event HavePlayedEvent.ShadowTemple_Gimmick_Departure stays out of every list: it is saved, rises once,
// and names an asker nothing is wired to.
//
// LICHII_COOP_RIDE_START=0 turns it off (each player rides their own ship). No emulator code
// (tests/lichii/ride_start_test.cpp).
#pragma once

#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopRideStart {

using Vec3 = std::array<float, 3>;

struct Ride {
    std::string_view scene;
    std::string_view flag;   // the per-visit Bool whose rise starts the ride; its name goes on the wire
    std::uint32_t hash;      // flag_hash(flag)
    std::string_view actor;  // what leaves
    Vec3 home;               // its placement
    int room;                // the dungeon room it is in (CoopRooms' number)
};

// The ship counts as at home this near its placement.
inline constexpr float kHomeM = 1.0f;
// A rise this soon after our own write is that write's, however late the game took it.
inline constexpr std::uint64_t kWroteMs = 2000;

std::span<const Ride> Rides();
// The ride a DUNGEON_EVENT names, or nullptr (any other event).
const Ride* RideOf(std::string_view scene, std::string_view name);
// The ride of a scene, or nullptr.
const Ride* RideIn(std::string_view scene);
// An actor that is a ride's ship.
bool IsRideActor(std::string_view name);

enum class Verdict { set, flag_unknown, already_left, other_room, not_home };
// The words of a drop, for the log.
std::string_view Why(Verdict v);

// One ride's start in one game. The hook's frame thread only.
class Decider {
public:
    // The scene of this frame: a change forgets what was read.
    void Visit(std::string_view scene);
    // Our flag this frame; nothing when it was not read (nobody else in the scene, no memory). True once for each
    // rise 0 -> 1 that is our own play's: the first value read is only where we start from.
    bool Local(std::optional<bool> flag_now, std::uint64_t now_ms);
    // Another player's start: set, or why it is dropped.
    Verdict Remote(std::optional<bool> flag_now, bool in_room, bool ship_home, std::uint64_t now_ms) const;
    // We set our flag for another player's start: its rise is not sent back.
    void Wrote(std::uint64_t now_ms);

private:
    bool Pending(std::uint64_t now_ms) const { return wrote_until_ms_ && now_ms <= *wrote_until_ms_; }

    std::string scene_;
    std::optional<bool> was_;
    std::optional<std::uint64_t> wrote_until_ms_;
};

// Where the rides' ships are in our game: the objects walk writes all it saw, the hook's frame reads.
class Ships {
public:
    using Seen = std::vector<std::pair<std::string, Vec3>>;
    void Set(Seen seen);
    // The ride's ship is there and within kHomeM of its placement.
    bool AtHome(const Ride& ride) const;

private:
    mutable std::mutex mutex_;
    Seen seen_;
};
Ships& TheShips();

}  // namespace CoopRideStart
