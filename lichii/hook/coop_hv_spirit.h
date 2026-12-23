// SPDX-License-Identifier: GPL-3.0-or-later
//
// Heroes vs Villains (docs/heroes-villains.md "The spirit: a fairy" and "The spirit's movement"), the pure part: when
// the spirit goes to a Hero, the hop button, the hearts held for a Villain, its flight, its way through doors and what
// its A reaches. No game: the glue (MVP step 3, not built) feeds each frame in, ends the form on `release`, moves our
// Link with CoopTeleport::Beside(hop_to) and writes `set_life` back. The fairy is drawn where our hidden Link is: his
// own controller flies, so the game's walls and floors hold the spirit as they do Link.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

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

// The forms button as Spirit::Step reads it (Input::button): seen in an enemy too, or the press that leaves the enemy,
// still down when the spirit comes on, looks like a new press and also hops (fix-hv-stuck-form).
inline bool ButtonSeen(bool villain, bool formed, bool active, bool yielding, bool held) {
    return held && ((villain && formed) || (active && !yielding));
}

// The spirit's fairy for the other games (CoopFormCopiesGame::SetOurs, sent as PLAYER_FORM): on while the spirit is
// on; off once, on the frame the spirit ends, unless an enemy form took over (the forms' frame says ours then). With
// Enemy forms off the forms' frame does not run, so nothing else turns the fairy off: without the off the others
// keep our Link hidden behind a fairy that is gone (fix-hv-reshow).
enum class FairyOurs { leave, on, off };
inline FairyOurs FairyOursStep(bool active, bool was_active, bool formed) {
    if (active) return FairyOurs::on;
    if (was_active && !formed) return FairyOurs::off;
    return FairyOurs::leave;
}

struct Input {
    std::uint64_t now_ms = 0;
    bool villain = false;    // our side, with the mode on
    bool formed = false;     // in an enemy
    bool free = false;       // can be moved now: our Link in the game, no event, menu, load or trip under way
    bool button = false;     // the forms button (CoopEnemyForms::OpenerNow: a stick pressed in), as held
    bool thrown_out = false; // one frame: the enemy we were in died
    bool void_out = false;   // one frame: our Link fell out of the world
    bool boss_room_alone = false;  // our Link is in a boss room that no Hero is in
    std::optional<std::int32_t> life;  // our Link's
    bool life_owed = false;  // down but not out still has his life (CoopDbno::OurLifeOwed): not one to hold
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

// Why a spirit's own press hopped nowhere.
enum class HopRefused : std::uint8_t { none, wait, no_hero };

struct Output {
    bool release = false;       // leave the enemy now
    std::uint8_t hop_to = 0;    // move our Link beside this player now (0: nobody)
    std::uint32_t wait_ms = 0;  // the button was pressed during a wait (hop, or leaving after a hit): how long is left
    HopRefused refused = HopRefused::none;  // a spirit's press that moves nobody: said in the chat (HopLine)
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
    // design-hv-villain-world-0143 V1 (Q3, row 941 "enemies in the room respawn"): the move owed is the side pick's
    // own. A Hero in our scene then: nobody moves (a move into another dungeon room loads it and drops ours, whose
    // enemies the game makes again). A throw-out, a fall, a held press or a boss room owe a real move all the same.
    bool pick_ = false;
    // Our Link's life when we became a Villain. A Villain has no life of his own (his life is the enemy's he is in), so
    // any change of it is put back, in an enemy or not, after a loaded save too, and once more on being a Hero again.
    std::optional<std::int32_t> held_life_;
    std::uint8_t at_ = 0;
};

// design-hv-villain-world-0143 V1 (rows 941 942): the spirit YIELDS while the game owns our Link: in an event or a
// menu (a text box, a shop, a pickup's text: closed with the game's own A / B) and during one of Link's own acts
// started by A at a Climb or Crawl prompt (a ladder, a vine, a crawlspace). Yielding, the whole pad goes to the game,
// his controller is not in the Free move state, his gravity is 1 and no speed is written; Link stays hidden and no-hit,
// the fairy rides along. An act lasts until his main verb has been one of the ground's (CoopBoss::MovableVerb) for
// kActGroundFrames frames after leaving it, or kActNeverMs when it never left the ground (the climb did not start).
inline constexpr int kActGroundFrames = 10;
inline constexpr std::uint64_t kActNeverMs = 1000;
enum class YieldWhy : std::uint8_t { none, event_or_menu, act };
std::string_view YieldName(YieldWhy why);
struct YieldInput {
    std::uint64_t now_ms = 0;
    bool spirit = false;    // a spirit this frame (SpiritOn)
    bool free = false;      // no event, no menu (the frame's own `free`)
    bool a_act = false;     // A pressed (an edge) while the game's A would climb or crawl (AReachesGame)
    bool movable = true;    // our Link's main verb is one of the ground's (CoopBoss::MovableVerb; unread: true)
    bool void_out = false;  // one frame: our Link fell out of the world
};
class Yield {
public:
    YieldWhy Step(const YieldInput& in);
    bool InAct() const { return act_; }

private:
    bool act_ = false;
    bool left_ground_ = false;
    int ground_frames_ = 0;
    std::uint64_t act_from_ms_ = 0;
};

// The chat line a player gets on becoming a spirit (Q5: no automatic rise on stairs or ledges, X rises).
inline constexpr std::string_view kButtonsLine =
    "Spirit: stick flies, X up, B down, A at a ladder or crawlspace, left stick press hops to a Hero";
// After it, with Malice spawns on (design-hv-open-options-0152 M2).
inline constexpr std::string_view kRaiseLine = "Spirit: Y beside an enemy raises one more of it (Malice)";
inline constexpr std::uint64_t kButtonsLineGapMs = 30000;  // (not again this soon: every possession's end is one)

// The chat line of a refused press (fix-hv-spirit-hop-silent-0152); empty: none. At most one in kHopLineGapMs.
std::string HopLine(const Output& out);
inline constexpr std::uint64_t kHopLineGapMs = 1000;

// design-hv-villain-world-0143 L2 (row 941: what a side change did), said once kSideLineMs after it.
inline constexpr std::uint64_t kSideLineMs = 2000;
struct SideMove {
    std::uint8_t player = 0;
    float distance_m = 0.0f;
    bool same_scene = false;
};
std::string SideLine(bool villain, const std::optional<SideMove>& moved, std::size_t count_before,
                     std::size_t count_after, std::size_t enemies_before, std::size_t enemies_after);

// The speed the stick (x right, y forward, each -1..1), X (`up`) and B (`down`) ask for, in m/s. `forward_x`,
// `forward_z`: the camera's way along the ground, length 1.
CoopDbno::Vec3 Velocity(float stick_x, float stick_y, float forward_x, float forward_z, bool up, bool down);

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
