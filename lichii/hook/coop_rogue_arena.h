// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage, the arena rows (coord reports/design-rogue-field-arena.md 2 "The ONE mechanism", phase F1).
// An arena is a sealed room (the run's first arenas) or a play circle in an open scene (Hyrule Field): the circle's
// edge rule keeps a player inside by a notice line, then a place move onto a floor point he stood on. Pure: no game,
// no emulator; tests/lichii/rogue_arena_test.cpp.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <optional>
#include <map>
#include <span>
#include <string_view>
#include <vector>

namespace CoopRogueArena {

using Point = std::array<float, 3>;  // x, y (height), z

// One arena (its id is trial_run's u8 and coop_rogue_run.h kArenas' index; coop-options.ini's trial_arena is its name).
struct Row {
    std::string_view name;         // trial_arena's value, the records' key (coop_rogue_run.h kArenas)
    std::string_view scene_child;  // the scene by the run file's age
    std::string_view scene_adult;
    std::string_view start;        // the map change's start point ("": the scene's own)
    float centre_x = 0.0f;         // a circle's middle (flat: x, z)
    float centre_z = 0.0f;
    Point land{};                  // a floor point the game proves near the middle: the pull with no learned point
    float r_m = 0.0f;              // a circle's radius; 0: sealed
    bool Circle() const { return r_m > 0.0f; }
};

// design F1 / 2 rule 1: R 60 m. Past R a notice; past R+12 m for 1.5 s, or past R+25 m at once, the pull back onto
// the newest learned point at least 5 m inside R (none: the row's land point).
inline constexpr float kFieldR = 60.0f;
inline constexpr float kPullPastM = 12.0f;
inline constexpr std::uint64_t kPullHeldMs = 1500;
inline constexpr float kPullAtOnceM = 25.0f;
inline constexpr float kPullInsideM = 5.0f;
// A pull-back whose place move was not asked: tried again this much later (its line once per streak).
inline constexpr std::uint64_t kPullRetryMs = 3000;
// Every exit, loading zone or hole of a circle's scene lies at least this far past R (design 4.4 "Edges").
inline constexpr float kExitPastM = 30.0f;

// Hyrule Field (design F4 candidate: the east field's middle near x 100, z 100, the game's own Stalchild area; the
// owner's "/trial here" point replaces it). land: the nearest floor marker the game itself places (a child-age
// marker of tools/puppet_pack/extra_spots.py, coop_difficulty_spots.inc, 15.6 m from the middle; one Banc holds both
// ages' field: the same point is taken for the adult scene).
inline constexpr std::array<Row, 4> kRows{{
    {"BarinadeStage", "BarinadeStage", "BarinadeStage", "", 0.0f, 0.0f, {}, 0.0f},
    {"GanondorfStage", "GanondorfStage", "GanondorfStage", "", 0.0f, 0.0f, {}, 0.0f},
    {"StalfosWeakStage", "StalfosWeakStage", "StalfosWeakStage", "", 0.0f, 0.0f, {}, 0.0f},
    {"HyruleField", "HyruleField_Child", "HyruleField_Adult", "HyruleField_FrontOfMarket", 100.0f, 100.0f,
     {93.304f, 148.669f, 85.942f}, kFieldR},
}};

// The row of an arena id (an unknown id: the first, as coop_rogue_run.h ArenaName).
const Row& RowOf(std::uint8_t id);
std::optional<std::uint8_t> IdOf(std::string_view name);
std::string_view SceneOf(const Row& row, bool adult);
// Whether 'scene' is the row's scene at either age.
bool InScene(const Row& row, std::string_view scene);

// Flat distance from a circle's middle.
float FromCentre(const Row& row, const Point& at);

enum class Edge : std::uint8_t { none, warn, pull };
// Whether the edge rule runs this walk (build-trial-edge-gate-0144): a run on, OUR trip in the arena (not the run
// file's load, which may stand in the field arena's scene with a Link the place move cannot find), a circle row,
// its scene, our Link read.
bool EdgeOn(bool run_on, bool in_arena, const Row& row, std::string_view scene, bool link);

// The edge rule (design 2 rule 1) on our Link's place, each walk. A sealed row: always none.
class EdgeWatch {
public:
    Edge Step(const Row& row, const Point& at, std::uint64_t now_ms);
    void Reset() { *this = EdgeWatch{}; }
    // A pull-back whose place move was not asked: true the first time of a streak (its line), and no try before
    // kPullRetryMs later. A move asked (Asked) or Reset ends the streak.
    bool Failed(std::uint64_t now_ms);
    void Asked() { fail_said_ = false, retry_at_ = 0; }
    bool MayTry(std::uint64_t now_ms) const { return now_ms >= retry_at_; }

private:
    std::uint64_t past_since_ = 0;  // since when past R + kPullPastM (0: not)
    bool warned_ = false;           // the notice said for this walk out (again only after he came back inside R)
    bool fail_said_ = false;        // the failed line said for this streak
    std::uint64_t retry_at_ = 0;    // no pull try before this
};

// Where the pull puts him: the newest learned point (oldest first in 'learned') within R - kPullInsideM of the
// middle, else the row's land point.
Point PullTarget(const Row& row, const std::deque<Point>& learned);

// Every exit point (x, z) at least R + kExitPastM from a circle's middle (a sealed row: true).
struct Flat {
    float x = 0.0f;
    float z = 0.0f;
};
bool ExitsClear(const Row& row, std::span<const Flat> exits);

// design 2 rule 4: in a circle arena with a run on, the game's own night roll of an appendix A kind is a run enemy
// (Enemy_Stalchild; a big roll, Enemy_Stalchild_Big, stays the game's own). Off (no run, a sealed arena): never.
bool RollIsRogue(bool run_on, std::uint8_t arena, std::string_view actor);

// The field arena's start refusal (design core 4.4 + F1): the game pins its clock while HyruleField_ArriveEntrance
// (0x804aec99) is 0 or HrlField_HasEnteredFirstTime_Adult (0x8592aa82) is 1 (docs/time.md "Clock gate"): such a
// file has not reached the field and cannot use it.
inline constexpr std::uint32_t kArriveEntranceHash = 0x804aec99u;
inline constexpr std::uint32_t kEnteredFirstAdultHash = 0x8592aa82u;
bool FieldReached(std::optional<std::uint32_t> arrive_entrance, std::optional<std::uint32_t> entered_first_adult);

// The run's dusk (design 4.4 "Time"): the owner sets the clock once at the countdown in a circle arena.
inline constexpr unsigned kDuskHour = 19;

// ---- phase F2 (design 2 rules 2 and 3) ----
// Shares: the wave's plan stays one pure list (the host's seed, wave, party); in a circle arena with players together
// entry i is made by the game of rank i mod n, the roster being the standing players at the wave's start by player
// number. rank == n: not in the roster (we make nothing this wave). Solo and a sealed room: {0, 1} = every entry.
struct Share {
    std::uint8_t rank = 0;
    std::uint8_t n = 1;
    bool operator==(const Share&) const = default;
};
inline bool Mine(std::uint32_t index, const Share& s) { return s.n != 0 && s.rank < s.n && index % s.n == s.rank; }
// The roster (player numbers, any order, repeats ignored) and our number -> our share. Empty roster: solo {0, 1}.
Share ShareOf(std::span<const std::uint8_t> roster, std::uint8_t self);

// Night: the game's night (18:00 to 06:00), when its own Stalchild rise. A run's dusk (19:00) keeps it night to about
// wave 12 (one in-game hour a 30 s wave).
inline constexpr std::uint32_t kNightFromS = 18u * 3600u;
inline constexpr std::uint32_t kNightToS = 6u * 3600u;
inline bool IsNight(std::uint32_t seconds) { return seconds >= kNightFromS || seconds < kNightToS; }
// Appendix A as amended (section 8): Stalchild is night-only in a circle arena; with players together its copies sink
// on the other games (docs/objects.md :158-159), so co-op leans on the next kind of its cost there too (section 5 way 1).
inline bool NightOnly(std::string_view actor) { return actor == "Enemy_Stalchild"; }
// Whether a night-only kind is swapped at make time: always in a sealed room (build-trial-spots-0144 fix 4: its
// floor has no night, the game sinks a Stalchild made there in 2-4 s); in a circle arena by day (a known clock) or
// with players together.
inline bool SwapNightKind(bool circle, std::optional<std::uint32_t> clock_s, std::uint8_t share_n) {
    return !circle || (clock_s && !IsNight(*clock_s)) || share_n >= 2;
}

// Rule 3, recycle: an enemy its owner sees asleep (state 6, far from its Link) this long is deleted by the owner and
// its entry goes back to the front of that game's share (it rises again in the ring).
inline constexpr std::uint64_t kRecycleAsleepMs = 10'000;
inline bool Recycle(std::uint64_t asleep_ms) { return asleep_ms >= kRecycleAsleepMs; }
// The owner's watch over its own run enemies: each step every one (its key, asleep now); answers the keys asleep
// kRecycleAsleepMs without a waking (each once). A key not in a step is forgotten.
class AsleepWatch {
public:
    struct Seen {
        std::uint64_t key = 0;
        bool asleep = false;
    };
    std::vector<std::uint64_t> Step(std::span<const Seen> seen, std::uint64_t now_ms);
    void Reset() { since_.clear(); }
    std::size_t Asleep() const { return since_.size(); }

private:
    std::map<std::uint64_t, std::uint64_t> since_;  // key -> asleep since
};

}  // namespace CoopRogueArena
