// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue), P0 build-rogue-p0-spawn (coord reports/design-rogue-hordes.md "Phase 0" and
// appendix C): where a made enemy rises (PickSpot over the arena table + learned points), the made list (asks, bind,
// give-up, live count, clear) and the hidden dev command "/rogue make <N 1-32> <kind>" / "/rogue clear". Pure: no game,
// no emulator; coop_objects.cpp feeds it the walk and hands its copies to the spawn director (CoopSpawn::Director::
// SetEnemies, Copy{actor = the kind, place = false, real = true, remakes = 0}, act show until bound, then release).
// Mode off (LICHII_COOP_ROGUE_DEV unset): nothing here is reached; the chat line is plain chat.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_difficulty.h"
#include "coop_joint_costs.h"
#include "coop_rogue_waves.h"

namespace CoopRogueSpawn {

using Point = CoopDifficulty::Point;
using Marker = CoopDifficulty::Marker;  // a game-proven floor point; a facing (fx, fz) marks a door's landing

// Appendix C.
inline constexpr float kNearM = 8.0f;     // never within this of a standing player
inline constexpr float kStepM = 3.0f;     // never over this above or below every standing player (another floor)
inline constexpr float kConeCos = 0.5f;   // the view cone: 60 degrees each side of the facing ...
inline constexpr float kConeM = 25.0f;    // ... to 25 m
inline constexpr float kAimM = 15.0f;     // outside the cones, the spot whose nearest player is closest to this
// P0 step 2: learned points.
inline constexpr float kLearnEveryM = 2.5f;
inline constexpr std::size_t kLearnedMost = 64;
// build-trial-spots-0144 (rca-trial-no-spot-0144 fix 1): a run's ladder. Rung 1: no farther than kFarM from every
// standing player (past it nothing senses Link and the game sinks or deletes ours); rung 2: near kNearLastM, nearest
// first; rung 3: kFarM off. Never relaxed: apart_m, and the floor step in a sealed room.
inline constexpr float kFarM = 40.0f;
inline constexpr float kNearLastM = 4.0f;
// Fix 2: a body's place is floor once its height held this long (CoopTeleport::Grounded's rule).
inline constexpr std::uint64_t kSteadyMs = 300;
inline constexpr float kSteadyDyM = 0.1f;

struct Player {
    Point at{};
    float fx = 0.0f, fz = 0.0f;  // the way it faces (x, z; unit), or 0, 0: no cone
    bool down = false;           // downed: not kept away from, its cone ignored
};

// Appendix C: among the candidates (table markers first, then learned points; never a point between two), the spot
// for an enemy that keeps apart_m from every point of "apart" (the live enemies and the spots taken this pulse).
// Refused: within kNearM of a standing player; within apart_m of "apart"; over kStepM above or below every standing
// player; a door's landing with no standing player in front of it. Order: outside every standing player's cone
// first, the one whose nearest standing player is closest to kAimM; all in a cone: the farthest from every standing
// player. Ties by candidate order. No standing player or no spot: nullopt (the ask waits for the next pulse).
// A run (build-trial-spots-0144) picks on the ladder (kFarM): the first 'table' candidates are the arena table's
// markers (no door-facing rule: one room or one circle), 'circle' drops the floor step (an open hill). Not a run: the
// rules above, as the dev command has them.
struct SpotRules {
    bool run = false;
    bool circle = false;
    std::size_t table = 0;
    // A circle arena's edge (review-0144-gq): a run never picks past it on any rung (a learned point from before the
    // run, a teammate or an enemy outside R); counted as 'far'. r_m 0: no edge.
    float centre_x = 0.0f;
    float centre_z = 0.0f;
    float r_m = 0.0f;
    // fix-trial-spawns-powers-0152. each_player: one game makes the whole wave for a party in one room: a spot is the
    // standing player's it is nearest to, and the player with the fewest enemies nearest to them gets the next one (the
    // cone rule alone kept every spot in front of the maker's Link, a teammate's whole side of the room, for last).
    // buried: the kind waits under the ground (KindRow::buried): the nearest spot of each rung, no cone (nothing shows).
    bool each_player = false;
    bool buried = false;
};
// Why the last rung tried took no candidate (each counted once, by its first refusal); 'holders' the indices into
// "apart" that held a candidate.
struct Refusals {
    unsigned near = 0, floor = 0, facing = 0, held = 0, far = 0;
    std::vector<std::size_t> holders;
};
// "near N, floor N, facing N, held N (ids), far N"; ids by holder index (0: an ask not made yet), at most 4.
std::string RefusalText(const Refusals& why, std::span<const std::uint64_t> apart_ids);
std::optional<Point> PickSpot(std::span<const Marker> candidates, std::span<const Player> players,
                              const std::vector<Point>& apart, float apart_m, const SpotRules& rules = {},
                              Refusals* why = nullptr);

// P1: the arena table (coop_rogue_spots.inc, tools/puppet_pack/rogue_spots.py): the floor markers of a run's arena
// scene; none for another scene (or an arena the tool found no markers in: learned points only, design 6 P1).
struct RogueArenaSpots {
    std::string_view scene;
    std::size_t begin = 0;
    std::size_t end = 0;
};
std::span<const Marker> ArenaSpots(std::string_view scene);
// design-rogue-field-arena F1: the field scenes' exit actors (x, z) of the same table, for the circle's exit test
// (tests/lichii/rogue_arena_test.cpp); empty until the tool ran on a romfs.
struct RogueFieldExit {
    std::string_view scene;
    float x = 0.0f;
    float z = 0.0f;
};
std::vector<RogueFieldExit> FieldExits();

// P0 step 2: where our Link stood on the floor in this scene (fed the game's grounded place, coop_objects.cpp), one
// point each kLearnEveryM (a place learned before is only the newest again), the newest kLearnedMost kept; another scene forgets them.
class Spots {
public:
    // Each walk, before the points are read: another scene's are forgotten, also while nothing is learned yet.
    void Scene(std::string_view scene);
    // (Learn, Watch: only while our Link stands in 'scene', CoopTeleport::LinkHome: a load names the new scene while
    // the old one still stands.)
    void Learn(std::string_view scene, const Point& grounded);
    // The arena table's markers (none in P0) then the learned points.
    std::vector<Marker> Candidates(std::span<const Marker> table = {}) const;
    std::size_t Learned() const { return learned_.size(); }
    // The learned points, oldest first (field arena F0: the pull-back's target, PullCheck::Target).
    const std::deque<Point>& Points() const { return learned_; }
    // Fix 2 (a run): a body standing in this scene each walk (our bound run enemy, the game's own night roll, a
    // teammate; 'id' its key): once its height held kSteadyMs, its place is a learned point when no learned point is
    // within kLearnEveryM and, with 'from' (ours: its make point), it stands kLearnEveryM from there. A key not
    // watched for kForgetMs is forgotten.
    static constexpr std::uint64_t kForgetMs = 2000;
    // True when 'at' was learned now (the caller's line: 'rogue: spot learned ...').
    bool Watch(std::string_view scene, std::uint64_t id, const Point& at, std::uint64_t now_ms,
               const std::optional<Point>& from = std::nullopt);
    void Reset();

private:
    struct Track {
        float y = 0.0f;
        std::uint64_t steady_ms = 0;  // its height held since
        std::uint64_t seen_ms = 0;
    };
    std::string scene_;
    std::deque<Point> learned_;
    std::map<std::uint64_t, Track> tracks_;
};

// The wall time between frames (P0's frame cost check, design N2): Note() once a frame.
class FrameMeter {
public:
    static constexpr std::uint64_t kKeepMs = 20'000;
    static constexpr std::uint64_t kNoFrameMs = 250;  // a longer step is no frame (a load, a held core)
    void Note(std::uint64_t now_ms);
    // The mean step (ms) of the frames that ended in [from_ms, to_ms]; nothing without one.
    std::optional<double> Mean(std::uint64_t from_ms, std::uint64_t to_ms) const;

private:
    std::uint64_t last_ms_ = 0;
    std::deque<std::pair<std::uint64_t, std::uint64_t>> steps_;  // (end, length)
};

// The dev command (P0 step 4).
struct Command {
    // boss: design-rogue-bosses B0; test_kill: build-trial-counts-0144 (7), never parsed from chat (QueueTestKill)
    enum class Kind : std::uint8_t { make, clear, bad, boss, test_kill };
    Kind kind = Kind::bad;
    unsigned count = 0;
    const CoopRogueWaves::KindRow* row = nullptr;
    std::string error;  // bad: the answer
};
inline constexpr unsigned kMostPerCommand = 32;
// "/rogue make <N 1-32> <kind>", "/rogue boss <kind>" (design-rogue-bosses B0: one of kBossKinds, count 1) or
// "/rogue clear"; any other text (other /rogue lines too): nothing, it goes on.
std::optional<Command> Parse(std::string_view text);
std::string Usage();

// Any thread (the chat box): a parsed command, queued for the objects' frame. Answers the chat line; nothing: not ours.
std::optional<std::string> OnChat(std::string_view text);
// Test only (build-trial-counts-0144, fix 7): the play-test bridge's "trialkill" step queues a test_kill command: the
// objects' frame kills the nearest bound run enemy of ours as the run counts a kill ('rogue: kill'), then deletes it.
// No chat line makes one (Parse never answers test_kill).
void QueueTestKill();
// Present thread: the queued commands, oldest first.
std::vector<Command> TakeCommands();
// Whether a command waits (one atomic load).
bool CommandsWaiting();

// The made list (P0 steps 2-5), present thread.
class Spawner {
public:
    static constexpr std::uint64_t kBindWaitMs = 4000;   // an ask not bound this long is given up (Horde's)
    static constexpr std::uint64_t kPulseMs = 500;       // P0: a pulse every 500 ms ...
    static constexpr unsigned kPerPulse = 4;             // ... of at most 4 asks (Director::kMaxCallsPerFrame)
    static constexpr std::size_t kMostLive = 32;         // never more live in P0 (Extras::kMost)
    static constexpr std::uint64_t kSayMadeMs = 5000;    // the made line, this long after the last bind or give-up
    static constexpr std::uint64_t kAliveCheckMs = 60'000;
    static constexpr std::uint64_t kFrameBeforeMs = 3000;

    struct Made {
        std::uint64_t key = 0;  // the director's key (1 on, unique for this game run)
        std::string name;
        Point position{};
        std::uint64_t asked_ms = 0;
        std::uint64_t address = 0;  // its actor, once bound
        bool gone = false;          // left the walk, died, or given up: never made again
        bool given_up = false;
        bool died = false;          // gone with its life at 0 in the walk (P1: a kill)
        bool seen = false;          // its actor was on a walk once (Keep; fix-rogue-lost-kinds-0152)
        bool lying = false;         // gone, but its actor is still on the walk (dead, or its delete not done yet)
        unsigned joints = 0;        // the physics joints it takes (coop_joint_costs.h)
        std::size_t batch = 0;
    };
    struct Batch {
        const CoopRogueWaves::KindRow* row = nullptr;
        unsigned count = 0;        // asked for by the command
        unsigned waiting = 0;      // not asked of the director yet (no spot, live cap)
        unsigned made = 0;         // bound
        unsigned given_up = 0;
        std::uint64_t command_ms = 0;
        std::uint64_t last_ms = 0;        // the last bind or give-up
        std::uint64_t first_bind_ms = 0;
        std::optional<double> before_ms;  // the mean frame over kFrameBeforeMs before the command
        bool said_made = false;
        bool said_alive = false;
        // P1 (coop_rogue_director.h): one entry of a run's wave, no lines of its own; its bind, give-up and death go
        // back to the director by its tag (TakeRunEvents).
        bool run = false;
        std::uint64_t tag = 0;
    };
    struct RunEvent {
        enum class Kind : std::uint8_t { bound, given_up, died, lost };
        Kind kind = Kind::bound;
        std::uint64_t tag = 0;
        std::uint64_t address = 0;
        bool operator==(const RunEvent&) const = default;
    };

    // A command in this scene; another scene than the list's forgets the list first.
    void Add(std::string_view scene, const CoopRogueWaves::KindRow& row, unsigned count, std::uint64_t now_ms,
             std::optional<double> frame_before_ms);
    // P1: one entry of a run's wave (the director's tag), asked at the next pulses like a command's.
    void AddRun(std::string_view scene, const CoopRogueWaves::KindRow& row, std::uint64_t tag, std::uint64_t now_ms);
    // P1: what happened to the run's entries since the last call (bound, given up, died in the walk, left it).
    std::vector<RunEvent> TakeRunEvents() { return std::exchange(run_events_, {}); }
    // P1: the run's bound live ones (address, tag), for their percents in the Life step.
    std::vector<std::pair<std::uint64_t, std::uint64_t>> RunBound() const;
    // The scene this frame: another one forgets the list (the scene unload removed its actors). Answers how many
    // were live then (0: same scene).
    std::size_t Scene(std::string_view scene, std::uint64_t now_ms);
    // Every kPulseMs: up to kPerPulse waiting asks get a spot (PickSpot from the candidates, apart from "apart", from
    // the asks not made yet and from each other) while fewer than kMostLive are live. Answers how many were asked.
    // build-trial-spots-0144: 'rules' the ladder of a run (PickSpot); 'apart_ids' the walk's ids of "apart" (by
    // index, may be short): a pulse that found no spot keeps why (LastRefusals).
    std::size_t Pulse(std::uint64_t now_ms, std::span<const Marker> candidates, std::span<const Player> players,
                      std::vector<Point> apart, const SpotRules& rules = {},
                      std::vector<std::uint64_t> apart_ids = {});
    // The last pulse that found no spot for a waiting ask: why, as RefusalText ("" none since the last spot found).
    const std::string& LastRefusals() const { return refusals_; }
    // The director's live actors (the list's own keys to actors): the newly bound ones' (address, name) answered.
    std::vector<std::pair<std::uint64_t, std::string>> Bind(const std::map<std::uint64_t, std::uint64_t>& live,
                                                             std::uint64_t now_ms);
    // A whole walk's actors and the dead among them: a bound one not among them, or dead, is gone; an ask not bound
    // kBindWaitMs after it was asked is given up.
    // fix-rogue-lost-kinds-0152: a bound one that was never on a walk is not gone while the world is held (WorldHeld).
    void Keep(const std::vector<std::uint64_t>& actors, const std::set<std::uint64_t>& dead, std::uint64_t now_ms);
    // fix-rogue-lost-kinds-0152: the game's world is held now (the party's pause while a player picks a card, or a
    // menu that stops the world: the same GamePause holds, CoopPauseWorld::g_run_world_held). The game still makes the
    // actor we ask for but puts it on its actor list only when the world runs again, so Keep read each new one as 'left our walk alive': recycled, deleted by our own withdrawn ask, made
    // again every pulse, and after 3 times its entry was dropped (owner log 12-20: all 33 recycles and 7 drops of the
    // run lie inside the two long pick pauses, none outside). While held, and kHeldGraceMs after (the first frames
    // list them): Pulse asks nothing, and Keep waits for a bound one that was never on a walk.
    static constexpr std::uint64_t kHeldGraceMs = 1000;
    void WorldHeld(bool held, std::uint64_t now_ms) {
        if (held) {
            held_ = true;
            held_ms_ = now_ms;
        } else if (held_ && now_ms - held_ms_ >= kHeldGraceMs) {
            held_ = false;
        }
    }
    bool Held() const { return held_; }
    // The bound ones not gone that no walk has shown yet (the hold's line).
    std::size_t Unseen() const {
        std::size_t n = 0;
        for (const Made& m : made_) {
            n += !m.gone && m.address != 0 && !m.seen ? 1 : 0;
        }
        return n;
    }
    // Whether a made actor of this name with no actor bound yet may be one of ours (the walk keeps it out of the
    // sync until it is bound, as Extras::Holds).
    bool Holds(std::string_view name, std::uint64_t now_ms) const;
    bool Ours(std::uint64_t address) const;
    // Bound and not gone, plus asks still within kBindWaitMs.
    std::size_t Live(std::uint64_t now_ms) const;
    // Field arena F2: the asks still within kBindWaitMs and not bound (they stand in every cap until they bind).
    std::size_t Unbound(std::uint64_t now_ms) const;
    // A run's entries with no spot yet: not asked of the director. They stand in the caps too, so a Link who stood
    // still for some waves does not meet them all at once when he moves (rca-trial-no-enemies-0144).
    std::size_t Waiting() const;
    // F2 rule 3: a bound run one at 'address' its owner (we) deletes asleep: off the list now with no event (the
    // director re-queues it by the tag answered). Nothing for an address not a live run one of ours.
    std::optional<std::uint64_t> Recycle(std::uint64_t address);
    // "/rogue clear": the bound live actors to delete (the game's delete request); the list is forgotten.
    std::vector<std::uint64_t> Clear();
    // The log lines due now (P0 step 5), each once: "rogue: made M of N kind K, frame ms before B after A",
    // "rogue: kind K alive a of M after 60 s".
    std::vector<std::string> Says(std::uint64_t now_ms, const FrameMeter& meter);
    const std::vector<Made>& All() const { return made_; }
    // P2 (N4 tell): the director's tag of a run's ask (none: a dev command's).
    std::optional<std::uint64_t> RunTagOf(const Made& m) const {
        return m.batch < batches_.size() && batches_[m.batch].run ? std::optional(batches_[m.batch].tag) : std::nullopt;
    }
    const std::vector<Batch>& Batches() const { return batches_; }
    // Anything asked, live or still to say.
    bool Active() const;
    // Field arena F0 (F3, ring fill): what the last pulse did, taken once: its asks, the binds since the pulse
    // before, the asks still waiting after it (no spot or the live cap). Nothing when no pulse ran since.
    struct RingFill {
        std::size_t asked = 0;
        unsigned made = 0;
        unsigned waited = 0;
    };
    std::optional<RingFill> TakeRingFill() { return std::exchange(ring_, std::nullopt); }
    // The live cap in this list's scene: kMostLive, kMostLiveField in a field scene (F1's 48).
    std::size_t MostLive() const;
    // design-joint-budget-0153 phase 2: the physics joints ours may take together, beside the live cap (JointRoom): an
    // ask that would pass it waits for the next pulse, in order.
    void SetJointRoom(unsigned joints) { joint_room_ = joints; }
    // The joints ours hold: the live ones (Live), and each dead or deleted one until its actor has left the walk.
    unsigned Joints(std::uint64_t now_ms) const;
    // Whether the actor at 'address' is counted in Joints (Ours, or one of ours gone and still lying).
    bool Holding(std::uint64_t address) const;
    void Reset();

private:
    std::string scene_;
    std::vector<Made> made_;
    std::vector<Batch> batches_;
    std::uint64_t next_key_ = 1;
    std::uint64_t pulse_ms_ = 0;
    std::vector<RunEvent> run_events_;
    unsigned bound_since_pulse_ = 0;
    bool held_ = false;              // WorldHeld
    std::uint64_t held_ms_ = 0;      // the last step the world was held
    std::optional<RingFill> ring_;
    std::string refusals_;
    unsigned joint_room_ = CoopJoints::kJointBudget;
};

// design-joint-budget-0153 phase 2: what the budget leaves our made enemies in 'scene': kJointBudget less the enemies the
// game places there and less 'others' (the bodies the other players' games and the game's own rolls have in our walk).
// A circle arena counts the placed ones within CoopJoints::kJointReachM of the circle (rules' centre and r_m; flat): the
// rest of an open field is not in the world while the players are in the circle. No circle: the whole area's.
unsigned JointRoom(std::string_view scene, const SpotRules& rules, unsigned others);

// ---- design-rogue-field-arena phase F0 (measure only; LICHII_COOP_ROGUE_DEV / LICHII_COOP_TRIAL_DEV, solo) ----
// The four logs that answer F1-F5 and F7 in HyruleField_Child / _Adult; nothing here changes play.
// F1: the dev command's live cap in a field scene (N = 8, 16, 24, 32, 48: two commands for 48).
inline constexpr std::size_t kMostLiveField = 48;
// The server's OBJECT_SAMPLE limit per player (channel 4, docs/objects.md :465).
inline constexpr double kServerSamplesPerS = 240.0;
// A Hyrule Field scene ("HyruleField_Child", "HyruleField_Adult").
bool IsFieldScene(std::string_view scene);
// "/trial time <h>": the hour 0-23 (one or two digits); nothing for anything else.
std::optional<unsigned> ParseHour(std::string_view text);
// F4: "rogue: field centre <scene> x y z".
std::string CentreLine(std::string_view scene, const Point& at);
// F3: "rogue: ring fill asked A made M waited W".
std::string RingLine(const Spawner::RingFill& r);

// F1: "rogue: field live N frame ms F samples/s S dropped D" every kEveryMs while made enemies are live in a field
// scene. S: our OBJECT_SAMPLEs sent a second over the window (0 solo); D: those over kServerSamplesPerS in the window
// (the client's count of what the server would refuse; the server's own drop count is not read).
class FieldWatch {
public:
    static constexpr std::uint64_t kEveryMs = 5000;
    // Each step: live made enemies, the frame meter, our running count of samples sent. The line when due; the first
    // call after Reset (or after live was 0) only starts the window.
    std::optional<std::string> Step(std::uint64_t now_ms, std::size_t live, const FrameMeter& meter,
                                    std::uint64_t samples_total);
    void Reset() { start_ms_ = 0; }

private:
    std::uint64_t start_ms_ = 0;
    std::uint64_t start_samples_ = 0;
};

// F6 (receive side): the OBJECT_SAMPLEs this game took a second, all and the rogue ids' among them, every kEveryMs
// while a run is on (or the dev command's enemies live) in a field scene in a session:
// "rogue: samples in/s N (rogue R)".
std::string SamplesInLine(double all_per_s, double rogue_per_s);
class InWatch {
public:
    static constexpr std::uint64_t kEveryMs = 5000;
    // Each step: the running counts. The line when due; the first call after Reset only starts the window.
    std::optional<std::string> Step(std::uint64_t now_ms, std::uint64_t all_total, std::uint64_t rogue_total);
    void Reset() { start_ms_ = 0; }

private:
    std::uint64_t start_ms_ = 0;
    std::uint64_t start_all_ = 0;
    std::uint64_t start_rogue_ = 0;
};

// F2: what a made enemy does once our Link is far: the counts of the made list's bound enemies.
struct FarCount {
    unsigned awake = 0;   // on the walk, any state but asleep (a state not read counts here)
    unsigned asleep = 0;  // on the walk in state `asleep_state` (6)
    unsigned gone = 0;    // off the walk with no death of its own (the game deleted it)
};
FarCount CountFar(const std::vector<Spawner::Made>& made, const std::map<std::uint64_t, std::uint32_t>& states,
                  std::uint32_t asleep_state);
// "rogue: far check awake a asleep s gone g".
std::string FarLine(const FarCount& c);
// The far check's clock: armed at a make in a field scene where our Link stands; once he is kOffM (flat) from there,
// a line every kEveryMs for kForMs, then done (the next make arms it again).
class FarCheck {
public:
    static constexpr float kOffM = 60.0f;
    static constexpr std::uint64_t kEveryMs = 5000;
    static constexpr std::uint64_t kForMs = 60'000;
    // A make: armed at `at` unless a check is armed already.
    void Arm(const Point& at);
    // Each step: our Link's place; true when a line is due now.
    bool Due(const Point& link, std::uint64_t now_ms);
    bool Armed() const { return origin_.has_value(); }
    void Reset();

private:
    std::optional<Point> origin_;
    std::uint64_t started_ms_ = 0;
    std::uint64_t next_ms_ = 0;
};

// F7: the pull-back's place move (CoopBoss::MoveLink) tried once by "/trial here", onto a learned point.
class PullCheck {
public:
    static constexpr float kAwayM = 5.0f;          // a target this far from Link at least (a real move)...
    static constexpr float kNearM = 2.0f;          // ... reached when Link stands this near it ...
    static constexpr std::uint64_t kWaitMs = 2000; // ... within this
    // The newest learned point at least kAwayM (flat) from `at`, else the newest; nothing with none.
    static std::optional<Point> Target(const Spots& spots, const Point& at);
    void Asked(const Point& to, std::uint64_t now_ms);
    // Each step: our Link's place (nothing: not read). The line once: "rogue: edge pull-back <player> ok" when he
    // stands within kNearM of the target, "... failed (...)" after kWaitMs.
    std::optional<std::string> Step(const std::optional<Point>& link, std::uint64_t now_ms, std::string_view player);
    bool Waiting() const { return to_.has_value(); }

private:
    std::optional<Point> to_;
    std::uint64_t asked_ms_ = 0;
};

}  // namespace CoopRogueSpawn
