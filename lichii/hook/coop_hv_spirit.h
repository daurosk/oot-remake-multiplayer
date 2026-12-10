// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains (docs/heroes-villains.md "The spirit: a fairy" and "The spirit's movement"), the pure part: when
// the spirit goes to a Hero, the hop button, what a fall costs it (nothing), its flight, its way through doors and what
// its A reaches. No game: the glue (MVP step 3, not built) feeds each frame in, ends the form on `release`, moves our
// Link with CoopTeleport::Beside(hop_to) and writes `set_life` back. The fairy is drawn where our hidden Link is: his
// own controller flies, so the game's walls and floors hold the spirit as they do Link.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>

#include "coop_dbno.h"

namespace CoopHvSpirit {

inline constexpr std::uint64_t kLeaveHitMs = 3000;  // no leave this soon after a hit (the server's rule too)
inline constexpr std::uint64_t kHoldMs = 500;    // the leaving press still held this long: also hop to a Hero
inline constexpr std::uint64_t kRetryMs = 2000;  // a move refused or failed (the Hero is busy): again after this
inline constexpr float kBesideM = 8.0f;          // this near a Hero in our scene, a spirit is beside one already
inline constexpr float kFlyMps = 7.0f;           // flight along the ground
inline constexpr float kRiseMps = 4.0f;          // flight up or down
inline constexpr float kStickDead = 0.15f;
// A door is flown through from this near its middle plane, this far to each side and this high over its foot.
inline constexpr float kDoorReachM = 1.2f;
inline constexpr float kDoorHalfM = 2.0f;
inline constexpr float kDoorHighM = 4.0f;
inline constexpr float kDoorOutM = 1.8f;         // put this far past the plane (over kDoorReachM: no pass back)

// The spirit is on for a Villain who is not in an enemy and not in a carry of players: carried (or our input still
// off from one), or our Link holding another player. As an enemy form refuses to start while carried
// (coop_enemy_forms_game.cpp), the spirit waits until the carry ends; once on, no lift starts (FormedForLift).
inline bool SpiritOn(bool villain, bool formed, bool carried, bool carrying) {
    return villain && !formed && !carried && !carrying;
}

struct Input {
    std::uint64_t now_ms = 0;
    bool villain = false;    // our side, with the mode on
    bool formed = false;     // in an enemy
    bool free = false;       // can be moved now: our Link in the game, no event, menu, load or trip under way
    bool button = false;     // the forms button (left stick pressed in), as held
    bool thrown_out = false; // one frame: the enemy we were in died
    bool void_out = false;   // one frame: our Link fell out of the world
    bool boss_room_alone = false;  // our Link is in a boss room that no Hero is in
    std::optional<std::int32_t> life;  // our Link's
    std::optional<std::uint64_t> hit_at_ms;  // when the enemy we are in last took a hit
    // How the last move asked went, once known (CoopTeleport::TakeRespawnMove).
    std::optional<bool> moved;
    std::uint32_t hop_wait_ms = 0;     // the host's "Wait between hops" (hv_hop_s)
    // The Heroes only (the caller leaves the Villains out).
    std::span<const CoopDbno::Teammate> heroes;
    std::optional<std::string> scene;
    CoopDbno::Vec3 position{};
    std::optional<coop::protocol::Age> age;
};

struct Output {
    bool release = false;       // leave the enemy now
    std::uint8_t hop_to = 0;    // move our Link beside this player now (0: nobody)
    std::uint32_t wait_ms = 0;  // the button was pressed during a wait (hop, or leaving after a hit): how long is left
    std::optional<std::int32_t> set_life;  // put our Link's life back to this
};

class Spirit {
public:
    Output Step(const Input& in);
    // The Hero we last went to (0: none).
    std::uint8_t At() const { return at_; }

private:
    bool was_villain_ = false;
    bool was_button_ = false;
    bool to_nearest_ = false;   // owed: a move to the nearest Hero (we start beside one)
    bool asked_auto_ = false;   // the move under way is such a one
    std::optional<std::uint64_t> hold_since_;  // the press that left the enemy is still down
    std::uint64_t retry_at_ = 0;
    std::optional<std::uint64_t> hopped_at_;   // the last hop: the wait runs from it
    std::optional<std::int32_t> held_life_;
    std::uint8_t at_ = 0;
};

// The speed the stick (x right, y forward, each -1..1), X (`up`) and B (`down`) ask for, in m/s. `forward_x`,
// `forward_z`: the camera's way along the ground, length 1.
CoopDbno::Vec3 Velocity(float stick_x, float stick_y, float forward_x, float forward_z, bool up, bool down);

struct Door {
    CoopDbno::Vec3 foot{};              // the middle of the doorway, at its floor
    float face_x = 0.0f, face_z = 1.0f; // through the doorway, along the ground, length 1
    bool boss = false;                  // a boss door, or a boss room beyond
};

// Where a spirit flying into `door` comes out, or nothing. `at`: our Link; `asked`: the speed the pad asks for (the
// closed door has stopped the real one). The door itself is never touched. A boss door lets it through only while a
// Hero is in that boss room.
std::optional<CoopDbno::Vec3> PassDoor(const Door& door, const CoopDbno::Vec3& at, const CoopDbno::Vec3& asked,
                                       bool hero_in_boss_room);

// Whether a spirit's A reaches the game, by what the game says A would do (CoopEnemyForms::action): a climb or a
// crawl only. Doors are flown through, never opened; never a talk, a chest, a lift or an event's door, and never a
// roll (no prompt), so a spirit uses no key and breaks nothing.
bool AReachesGame(std::uint32_t do_action);

}  // namespace CoopHvSpirit
