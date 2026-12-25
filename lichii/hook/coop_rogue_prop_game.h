// SPDX-License-Identifier: GPL-3.0-or-later
//
// Trial of Courage (code prefix rogue): the props' side in the rogue walk (coord reports/design-trial-six-merge-0153.md
// section 3). coop_objects.cpp calls Props::Step once a walk (RogueProps) and OnEliteDeath where an elite or a champion
// died; the features (shrines, chests, pots) call the rest from the present thread and never touch coop_objects.cpp.
//
//   making    Make asks the spawn director for the game's own actor by name. A local one (a torch, a pickup, the
//             probe's) stays out of the objects sync and out of the drops; a shared one (a chest, a pot) becomes a made
//             id of ours with its kind in it (CoopRogueProp::KindBits) once bound, and every game gets a real copy.
//             Only the run's owner makes shared ones, and none while an older game is in (PropsAllowed).
//   state     Light: a torch burns while asked, by the game's own ignite and extinguish (coop_torch_flame.h). Its
//             Burning plug is only an output of that fire, so nothing is written to it.
//   leaving   Delete: the game's delete request. The run's end deletes all of ours; another scene forgets them.
//             A load of the same scene (an age pick, a death) takes them too (Walk::loaded): no event says so, Find
//             just does not know them any more, and a session's server takes the host's from every game.
//   standing  Standing: every shared prop in this game whoever made it, so a new owner finds the ones handed to it.
//   the probe at each run's arrival in the arena one of each actor is made out of view and deleted: "rogue: prop probe
//             <name> <scene> ok|refused". A refused one is off in that arena (Works), with one notice when a feature
//             said it uses it (Use).
//   /trial props   the owner's one hand test: a torch, a small and a big chest and 4 pots by our Link, and "rogue: prop
//             ..." lines for what the three designs could not prove by reading. /trial props clear takes them away.
// No emulator code: what it reads of the game comes in with the walk. Test: tests/lichii/rogue_prop_test.cpp.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_rogue_director.h"
#include "coop_rogue_prop.h"
#include "coop_rogue_spawn.h"

namespace CoopRoguePropGame {

using CoopRogueProp::Event;
using CoopRogueProp::Kind;
using CoopRogueProp::Marker;
using CoopRogueProp::Mode;
using CoopRogueProp::Point;
using CoopRogueProp::Prop;

// A shared prop standing in this game: ours, or another player's as the objects sync made it here.
struct Shared {
    std::uint64_t address = 0;
    Kind kind = Kind::none;
    std::string actor;
    std::uint64_t made = 0;   // its made id: the value, and who made it
    std::uint8_t maker = 0;
    std::uint8_t owner = 0;   // whose game answers for it now (0: not known; solo: us)
    Point at{};
};
// A shared prop of ours that left the game (the objects sync's word, once each).
struct Gone {
    Kind kind = Kind::none;
    std::string actor;
    std::uint64_t made = 0;
    std::uint8_t maker = 0;
    Point at{};
    std::uint8_t by = 0;      // the player whose hit reached it last (0: nobody's known)
    bool broken = false;      // its life was 0, or a player's hit took it (never one we deleted ourselves)
    std::uint64_t address = 0;
    // The player whose own hit or throw broke it, by the game's own records (0: nobody's: 'by' alone may be a guess by
    // who stood near). What is given for a break asks this (design-trial-pots-and-drops-0153 phase 2).
    std::uint8_t struck = 0;
};
// Whose the last hit an actor's life took was (its hit record's attacker).
enum class Hit : std::uint8_t {
    none,    // no hit, or the attacker is gone
    ours,    // our Link, a piece he holds, a shot or bomb of his, our enemy form
    itself,  // it fell
    other,   // an enemy, another player's copy, an effect
};

// What the walk hands in. The functions read the game at an actor's address; nothing: not read.
struct Walk {
    std::string scene;
    std::uint64_t now_ms = 0;
    bool session = false;
    std::uint8_t self = 0;    // our player number (solo: 0)
    bool loaded = false;      // our game was without its Link since the last walk: a load, maybe of the same scene
    bool held = false;        // a pause holds the world
    bool event = false;       // our Link is in an event
    CoopRogueDirector::RunView run{};
    std::set<std::uint64_t> actors;                 // the whole walk
    std::map<std::uint64_t, std::uint64_t> live;    // the director's actors by our key
    std::optional<CoopRogueSpawn::Player> link;
    std::uint64_t link_actor = 0;
    std::vector<std::pair<std::uint64_t, Point>> enemies;
    std::vector<Marker> floor;                      // the arena's markers, then the learned points
    std::vector<Shared> shared;                     // the sync's (a session)
    std::vector<Gone> gone;                         // the sync's (a session)
    std::function<std::optional<std::string>(std::uint64_t)> animation;
    std::function<std::optional<std::int32_t>(std::uint64_t)> life;
    std::function<std::optional<Point>(std::uint64_t)> place;
    std::function<std::string(std::uint64_t)> name;
    std::function<std::optional<bool>(std::uint64_t)> burns;
    std::function<Hit(std::uint64_t)> last_hit;
    std::function<bool(std::uint64_t)> lifted;     // our Link holds it (his Lifter's own word)
};

struct Out {
    struct Ask {
        std::uint64_t key = 0;
        std::string actor;
        Point at{};
        bool bound = false;  // the director lets go of it (it is the game's now)
    };
    struct Share {
        std::uint64_t address = 0;
        std::string actor;
        Kind kind = Kind::none;
    };
    std::vector<Ask> asks;                  // the director's list
    std::vector<std::uint64_t> doomed;      // to delete now
    std::vector<Share> share;               // to tell the others of from now on: a made id each
    std::vector<std::uint64_t> lit;         // torches that burn
    std::set<std::uint64_t> struck;         // the pots here our Link's own hit or throw reached (each game's own)
    std::set<std::uint64_t> fell;           // ... and those their own fall broke, in nobody's hands
    std::vector<std::string> lines;
    std::vector<std::string> notices;
};

// An elite or a champion of the run died (the run's owner's count).
struct EliteDeath {
    Point at{};
    std::uint64_t key = 0;
    bool champion = false;
};

// Where our Link stands and the arena's floor points (its markers, then the learned ones).
struct Look {
    std::string scene;
    std::optional<CoopRogueSpawn::Player> link;
    std::vector<Marker> floor;
};

class Props {
public:
    // A pot is made this far over its floor and settles by its own physics. The game breaks a pot that falls from
    // 0.35 m (ImpactIntensityParam WeakObject, WeakIntensityFallHeight): made 0.5 m up, 34 of 54 broke as they landed.
    static constexpr float kDropM = 0.05f;
    // A pot this far under both its place and our Link fell out of the arena: it is taken away.
    static constexpr float kLostM = 10.0f;
    // It fell from where it was made when it is still this near over the ground plan: that place is no floor.
    static constexpr float kStraightDownM = 1.0f;
    static constexpr std::uint64_t kProofMs = 180'000;  // /trial props: gone by themselves after this

    // ---- the walk ----
    Out Step(const Walk& walk);
    // Ours are listed, asked, or a command waits: the walk goes on for them with no run too.
    bool Busy() const;
    // The objects sync leaves this actor alone this walk: a local one of ours, a pot of ours still falling, or one that
    // may be ours and is not bound yet (made at run time, no placement).
    bool KeepsFromSync(std::uint64_t address, std::string_view actor) const;
    // A new game run: its actors are gone.
    void Reset();

    // ---- the features ----
    // 0: refused (the cap, too near another prop, not the owner's to make, an older game in, refused by this arena; a pot
    // with no known floor under it).
    std::uint64_t Make(Kind kind, Mode mode, std::string_view actor, const Point& at);
    bool Delete(std::uint64_t key);
    // A shared one of another maker that is ours to answer for since a hand-over (Standing's address).
    bool DeleteStanding(std::uint64_t address);
    bool Light(std::uint64_t key, bool on);
    std::optional<Prop> Find(std::uint64_t key) const;
    std::vector<Shared> Standing() const;
    // How often our game loaded the arena again: what stood in it went with that, on no list of ours or not.
    unsigned Loads() const;
    // Our own pickups on the floor or being made (address 0): the shared drops leave them alone.
    std::vector<Prop> LocalPickups() const;
    // Where props stand or are being made: Places::Free and ::Snap over it, and the spawner's enemies keep off it.
    CoopRogueProp::Places Places() const;
    // Works: nothing: not known yet (the probe runs). Use: a feature that needs this kind is in the run.
    std::optional<bool> Works(std::string_view actor) const;
    void Use(Kind kind);
    // The other players' trial_me versions, whenever they change (the run's module). Until it said, a session has none.
    void SetVersions(std::vector<std::uint8_t> versions);
    bool Allowed() const;
    // Of one kind, the others' left for their own feature (none: every kind).
    std::vector<Event> TakeEvents(Kind only = Kind::none);
    std::vector<Gone> TakeGone(Kind only = Kind::none);
    void OnEliteDeath(const Point& at, std::uint64_t key, bool champion);
    std::vector<EliteDeath> TakeEliteDeaths();
    // Whether our Link's own hit or throw reached the pot at 'address', also a few seconds after it left (solo: there is no
    // Gone; in a session Gone::struck says it for everyone).
    bool Struck(std::uint64_t address) const;
    static constexpr std::uint64_t kThrownMs = 3000;     // a pot is our Link's throw this long after it left his hands
    static constexpr std::uint64_t kTouchKeepMs = 5000;  // one that left is still answered for
    // The last walk as a feature places by it (the module's frame is not the walk's).
    Look LastLook() const;

    // ---- the hand test ----
    // "/trial props", "/trial props clear": queued, the answer. Nothing: another line. Any thread.
    std::optional<std::string> OnChat(std::string_view text);

private:
    struct Probe {
        std::uint32_t run_id = 0;
        std::size_t next = 0;      // into the actors probed; past the end: done
        unsigned tries = 0;
        std::uint64_t key = 0;
        bool deleting = false;
    };
    enum class Torch : std::uint8_t { off, lighting, on, ending };
    struct Tested {  // one of /trial props
        std::uint64_t key = 0;
        std::string label;
        Kind kind = Kind::none;
        std::uint64_t bound_ms = 0;
        bool said_stands = false;
        std::uint64_t last_ms = 0;  // the last walk it was on, and where
        std::optional<Point> last_at;
        Torch torch = Torch::off;
        unsigned torch_round = 0;
        std::uint64_t torch_ms = 0;  // in this step since
    };
    struct Opening {  // a chest that left its first pose
        std::uint64_t since_ms = 0;
        bool event_seen = false;
        std::string link_poses;
        std::string link_last;
        std::optional<std::int32_t> link_life;
        std::vector<std::pair<std::uint64_t, Point>> enemies;
    };
    struct ChestSeen {
        std::string pose;
        std::optional<Opening> opening;
        bool opened = false;  // it opens once: its lid coming to rest is no second opening
        bool said = false;
    };
    struct Break {  // a pot broke: is there a drop of the game's own?
        Point at{};
        std::uint64_t since_ms = 0;
        std::uint64_t stood_ms = 0;  // the last walk that had the pot: a drop is its own only when it came after
        std::string label;
        bool found = false;
    };
    struct Came {  // an actor of the walk while /trial props looks for drops
        std::uint64_t since_ms = 0;
        bool drop = false;     // one of the shared drops' names, not counted for a pot yet
        std::optional<Point> at;  // where it was first seen
    };

    struct Touch {
        std::uint64_t seen_ms = 0;
        std::uint64_t lifted_ms = 0;  // our Link held it last (0: never)
        bool struck = false;
        bool fell = false;
    };

    bool AllowedLocked() const;
    void Touches(const Walk& walk, Out& out);
    CoopRogueProp::Places PlacesLocked() const;
    std::uint64_t MakeLocked(Kind kind, Mode mode, std::string_view actor, const Point& at, bool extra);
    void ProbeStep(const Walk& walk, const std::vector<Event>& events, Out& out);
    void ProofStart(const Walk& walk, Out& out);
    void ProofStep(const Walk& walk, const std::vector<Event>& events, Out& out);
    void WatchChests(const Walk& walk, Out& out);
    void WatchBreaks(const Walk& walk, Out& out);
    void AfterLoad(const Walk& walk, Out& out);

    mutable std::mutex mutex_;
    CoopRogueProp::List list_;
    std::vector<Shared> standing_;
    Look look_;
    std::vector<Point> no_floor_;  // where a pot fell straight through in this scene: no place for another
    std::vector<std::uint64_t> doom_standing_;
    struct Leaving {
        std::string actor;
        std::uint64_t asked_ms = 0;  // when its delete was last asked of the game
    };
    // Off our list but still standing (AfterLoad): the director may drop a delete (one of its creates was under way), so
    // it is asked again until the actor went, as List::TakeDeletes does.
    std::map<std::uint64_t, Leaving> leaving_;
    std::set<std::uint64_t> doomed_;  // (a session) asked of the game's delete, the sync's Gone not here yet
    std::vector<Event> events_;
    std::vector<Gone> gone_;
    std::map<std::uint64_t, Touch> touches_;   // the pots here, and those that just left
    std::vector<EliteDeath> elites_;
    std::optional<std::vector<std::uint8_t>> versions_;
    std::map<std::string, bool, std::less<>> works_;  // in this arena
    std::set<Kind> used_;
    std::uint64_t now_ms_ = 0;
    unsigned loads_ = 0;
    bool session_ = false;
    bool run_on_ = false;
    bool owner_ = true;
    bool was_owner_ = true;
    Probe probe_;
    std::vector<Tested> tested_;
    std::uint64_t tested_ms_ = 0;
    bool pickup_tried_ = false;
    std::uint64_t pickup_key_ = 0;
    std::map<std::uint64_t, ChestSeen> chests_;
    std::vector<Break> breaks_;
    std::map<std::uint64_t, Came> came_;
    bool ask_proof_ = false;
    bool ask_clear_ = false;
};

Props& TheProps();

}  // namespace CoopRoguePropGame
