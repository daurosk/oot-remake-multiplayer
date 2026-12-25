// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue): the props a run puts into its arena, the game's own torch, chests and pots, made
// by name. One helper for all three (coord reports/design-trial-six-merge-0153.md section 3): what a prop is, how many
// may stand, where one may stand, and the list of the ones this game asked for. Pure: no game, no emulator, no clock of
// its own; coop_rogue_prop_game.h runs it in the rogue walk. Test: tests/lichii/rogue_prop_test.cpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_difficulty.h"

namespace CoopRogueProp {

using Point = CoopDifficulty::Point;
using Marker = CoopDifficulty::Marker;

// The value is what a shared prop's made id carries (KindBits), so it never changes. pickup: a supply lying on the
// floor for our own Link, only ever local.
enum class Kind : std::uint8_t { none = 0, chest = 1, pot = 2, torch = 3, pickup = 4 };
// local: this game's own, no other game is told and neither sync takes it. shared: made by the run's owner, every game
// of the arena gets a real copy (the objects sync's made id).
enum class Mode : std::uint8_t { local = 0, shared = 1 };

inline constexpr std::string_view kTorch = "Obj_CandleStick_A_02";
inline constexpr std::string_view kChestSmall = "Obj_TBox_A_01";
inline constexpr std::string_view kChestBig = "Obj_TBox_A_02";
inline constexpr std::string_view kPot = "Obj_Pot_A_01";
// The kind of a prop's actor; none: no actor of ours (a pickup has any of the drops' names).
Kind KindOfActor(std::string_view actor);
std::string_view KindName(Kind kind);

// ---- the made id (coop_objects_sync.h: a made id is its maker's counter, under 2^32, with bits above it) ----
// Bit 40 is a run's elite and bit 41 a Villain's raise (design-hv-open-options-0152), so the kind sits in bits 42-43.
inline constexpr unsigned kIdShift = 42;
inline constexpr std::uint64_t kKindMask = std::uint64_t{3} << kIdShift;  // the bits KindBits can set
constexpr std::uint64_t KindBits(Kind kind) {
    return (static_cast<std::uint64_t>(kind) & 3u) << kIdShift;
}
constexpr Kind KindOfId(std::uint64_t made_value) { return static_cast<Kind>((made_value >> kIdShift) & 3u); }

// ---- who may have shared props ----
// The trial_me version of a game that knows the props' rules. An older game would show a chest or a pot it has no rules
// for: while one is in, the run's owner makes none.
inline constexpr std::uint8_t kPropsMeVersion = 2;
// The versions of the other players in the arena (none: alone).
bool PropsAllowed(std::span<const std::uint8_t> me_versions);

// ---- places ----
inline constexpr float kApartM = 4.0f;    // between any two props
inline constexpr float kEnemyOffM = 1.5f; // the spawner's enemies keep this off a prop
inline constexpr float kSnapM = 3.0f;     // Snap looks this far
struct Taken {
    Point point{};
    float radius = kApartM;
    Kind kind = Kind::none;
};
float Flat(const Point& a, const Point& b);
// Whether `at` is on floor the arena is known to have: a floor point within kFloorNearM (flat) and kFloorOffM (height)
// of it. A pot is pushed by the game's physics: past the edge it falls out of the world. No point known at all: true.
inline constexpr float kFloorNearM = 1.5f;
inline constexpr float kFloorOffM = 1.0f;
bool OnFloor(const Point& at, std::span<const Marker> floor);
class Places {
public:
    // Free: farther (flat) than the wider of the two radii from every taken place.
    bool Free(const Point& at, float radius = kApartM) const;
    // Takes it when it is free.
    bool Claim(const Taken& t);
    // The free place for something that must stand at `at` (a chest where its elite fell): `at` itself, else the nearest
    // free floor point within kSnapM of it, else nothing.
    std::optional<Point> Snap(const Point& at, std::span<const Marker> floor) const;
    void Clear() { taken_.clear(); }
    const std::vector<Taken>& All() const { return taken_; }

private:
    std::vector<Taken> taken_;
};
// Takes the floor points within kEnemyOffM (flat) of a prop out of the spawner's candidates; `table`, how many of the
// first ones are the arena table's (CoopRogueSpawn::SpotRules::table), is kept true.
void KeepEnemiesOff(std::vector<Marker>& candidates, std::size_t& table, std::span<const Taken> taken);
// The floor point for the arena probe: out of our Link's view (behind him, or 25 m off) and the farthest from him; none
// out of view: the farthest.
std::optional<Point> OutOfView(std::span<const Marker> floor, const Point& link, float fx, float fz);

// ---- the list ----
// How many of a kind a game may have standing or being made (the dev command and the probe are outside it).
std::size_t CapOf(Kind kind);

struct Prop {
    std::uint64_t key = 0;  // unique for this game run, never used again
    Kind kind = Kind::none;
    Mode mode = Mode::local;
    std::string actor;
    Point at{};             // where it was asked for
    std::uint64_t asked_ms = 0;
    std::uint64_t address = 0;  // its actor, once bound
    std::uint64_t delete_ms = 0;  // when its delete was last asked of the game
    bool seen = false;      // on a walk once
    std::uint8_t missed = 0;  // walks in a row without it
    bool deleting = false;  // Delete was called
    bool extra = false;     // the dev command's or the probe's: outside the cap
    bool lit = false;       // a torch: wanted lit
    // A shared one: the others may be told of it. A pot not before it lies still (List::Rested).
    bool told = false;
    Point rest{};                  // where it was last seen to move to
    std::uint64_t rest_ms = 0;     // ... and since when it has not moved (0: not looked at yet)
    std::uint64_t moving_ms = 0;   // the first look
};

struct Event {
    enum class What : std::uint8_t {
        bound,    // the game made it
        refused,  // not made within kBindWaitMs
        gone,     // left the walk, not by our delete (a pot broke, the game took it)
        deleted,  // left the walk (or never came) after Delete
    };
    What what = What::bound;
    Prop prop;
};

class List {
public:
    static constexpr std::uint64_t kBindWaitMs = 8000;   // (the run's enemies are asked of the same director)
    // Gone only when two walks in a row miss it, as the objects sync has it (Sync::kMissedWalks): an actor drops out of
    // the game's list for a moment when a Link lifts it.
    static constexpr std::uint8_t kMissedWalks = 2;
    static constexpr std::uint64_t kDeleteAgainMs = 2500;  // a delete the game did not take is asked again
    // fix-trial-guest-pot-breaks-landing-0152: the arena's floor points are up to 0.3 m over its floor and the game breaks
    // a pot that falls from 0.35 m, so about one landing in twenty broke it. Each game's own copy was made where ours was
    // made and fell for itself: one broke in one game only. So the others hear of a pot once it lies on the floor, and
    // make theirs there. One that never lies still is told after kRestMaxMs.
    static constexpr std::uint64_t kRestMs = 300;
    static constexpr std::uint64_t kRestMaxMs = 3000;
    static constexpr float kRestM = 0.01f;
    // Asks for one; 0: refused (the cap, no name). The key says which one from here on.
    std::uint64_t Make(Kind kind, Mode mode, std::string_view actor, const Point& at, std::uint64_t now_ms,
                       bool extra = false);
    // The shared ones the others may be told of from now on, once each. place: where an actor is (nothing: not read).
    // hurry: our Link's hand or hit is on it, it is told as it is. held: the world waits, nothing falls.
    std::vector<Prop> Rested(const std::function<std::optional<Point>(std::uint64_t)>& place,
                             const std::function<bool(std::uint64_t)>& hurry, bool held, std::uint64_t now_ms);
    bool Delete(std::uint64_t key);
    void DeleteAll();
    // Another scene than the list's: its unload took the actors, the list is forgotten. True then.
    bool Scene(std::string_view scene);
    // Our game loaded since the last walk, maybe the same scene again: forgotten with no event (nobody broke or took
    // them) but for the ones `still` says stand there. How many went.
    std::size_t Loaded(const std::function<bool(const Prop&)>& still);
    // The director's live actors by our key: the ones bound now.
    std::vector<Prop> Bind(const std::map<std::uint64_t, std::uint64_t>& live);
    // A whole walk. held: a pause holds the world (the game lists no new actor meanwhile): nothing times out, and a
    // bound one never listed has not left.
    void Keep(const std::set<std::uint64_t>& actors, bool held, std::uint64_t now_ms);
    // The actors to ask the game's delete for now.
    std::vector<std::uint64_t> TakeDeletes(std::uint64_t now_ms);
    std::vector<Event> TakeEvents() { return std::exchange(events_, {}); }

    // An actor of this name on the walk, made at run time, may be one of ours not bound yet.
    bool Waits(std::string_view actor) const;
    const Prop* Find(std::uint64_t key) const;
    const Prop* At(std::uint64_t address) const;
    bool Light(std::uint64_t key, bool on);
    const std::vector<Prop>& All() const { return props_; }
    std::size_t Count(Kind kind) const;  // inside the cap
    bool Empty() const { return props_.empty(); }
    void Reset() {
        props_.clear();
        events_.clear();
    }

private:
    std::string scene_;
    std::vector<Prop> props_;  // the ones not gone
    std::vector<Event> events_;
    std::uint64_t next_key_ = 0;
};

}  // namespace CoopRogueProp
