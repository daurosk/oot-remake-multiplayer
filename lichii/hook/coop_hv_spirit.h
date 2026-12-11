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

// The rise and the sink (fix-hv-spirit, lane NEXT2-105: X and B never changed the spirit's height). The speed set each
// frame (Velocity's y through the controller's SetLinearVelocity) is taken over by our Link's own walk and fall, which
// set his speed again every frame: only the stick's walk moved him, along the ground. The height is moved by place
// instead, through the game's own setter (the door pass's CoopBoss::MoveLink), and held after: with gravity 0 nothing
// pulls him down, and the held height is put back when the walk drops him.
inline constexpr std::uint64_t kRiseStepMaxMs = 50;  // a longer frame (a hitch, a load) rises no more than this
inline constexpr float kHeightNearM = 0.05f;         // this close to the held height: no move
inline constexpr float kHeightJumpM = 3.0f;          // our Link moved this far in one frame (hop, door, load): held again from there
class Height {
public:
    // Each frame while a spirit and free: our Link's place `at`, X (`up`) and B (`down`) as held, the time since the last
    // step. The height to put our Link at now, or nothing (no move).
    std::optional<float> Step(const CoopDbno::Vec3& at, bool up, bool down, std::uint64_t dt_ms);
    // Not a spirit, or not free: nothing held; the next step starts at our Link's own height.
    void Reset() { held_.reset(), last_.reset(); }
    std::optional<float> Held() const { return held_; }

private:
    std::optional<float> held_;
    std::optional<CoopDbno::Vec3> last_;
};

// What a frame does with our own fairy (the PLAYER_FORM said and the copy on our game). A spirit whose place is not
// known this frame (a load) keeps both as they are: only leaving the spirit clears them.
enum class FairyStep : std::uint8_t { keep, show, clear };
inline FairyStep FairyStepOf(bool active, bool has_position, bool was_active) {
    if (active) return has_position ? FairyStep::show : FairyStep::keep;
    return was_active ? FairyStep::clear : FairyStep::keep;
}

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

// fix-hv-barrier2 (lane NEXT2-114: held at the z -85 wall with no "stuck at" line). Held is judged by the way made along
// the ask, not by standing still: pushed into a wall, our Link slides along it (x -3 to 4 there), so his place never
// stayed within 0.1 m and the old test never said anything. A window of kStuckMs that made less than kStuckShare of
// the asked way is said once, until a window makes its way again or the ask turns.
inline constexpr std::uint64_t kStuckMs = 1500;
inline constexpr float kStuckShare = 0.25f;
inline constexpr float kStuckTurn = 0.9f;  // the ask's way changed more than this (cosine): a new window
class Stuck {
public:
    // Each frame while a spirit: our Link's place and the speed asked (m/s: the stick along the ground, X or B as y).
    // The window's length in ms, the first time a window is held; nothing otherwise.
    std::optional<std::uint64_t> Step(std::uint64_t now_ms, const CoopDbno::Vec3& at, const CoopDbno::Vec3& asked);
    // No ask, not a spirit: the next ask starts a new window.
    void Reset() { from_.reset(), said_ = false; }

private:
    std::optional<CoopDbno::Vec3> from_;
    CoopDbno::Vec3 way_{};  // the ask's way, length 1
    float speed_ = 0.0f;
    std::uint64_t since_ms_ = 0;
    bool said_ = false;
};

}  // namespace CoopHvSpirit
