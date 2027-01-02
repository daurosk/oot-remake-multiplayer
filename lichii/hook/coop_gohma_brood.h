// SPDX-License-Identifier: GPL-3.0-or-later
//
// Queen Gohma's brood in a multiplayer fight (docs/boss-multiplayer.md, "Queen Gohma"): more eggs a drop, and larvae
// that move faster and rest less, by how many players the fight started with (CoopEnhance::ForFight). Solo, the option
// off or one player: nothing here does anything.
//
// The extra eggs are the game's own Enemy_DungeonBoss_Gohma_Egg, made by the spawn director in the game that runs her,
// beside the eggs she lays. The minion rule of coop_objects_sync.cpp shares them as it does hers, so every game has the
// same ones. Speed and rest are the larva's own parameters, scaled from what they are now and put back after.
//
// Pure. Tests: tests/lichii/gohma_brood_test.cpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace CoopGohmaBrood {

using Point = std::array<float, 3>;

inline constexpr std::string_view kGohma = "Enemy_DungeonBoss_Gohma";
inline constexpr std::string_view kEgg = "Enemy_DungeonBoss_Gohma_Egg";
inline constexpr std::string_view kLarva = "Enemy_Gohma_Larva";
inline constexpr std::uint8_t kRoom = 0;  // CoopBoss::Rooms(): her room

struct Rules {
    unsigned eggs = 3;           // a drop, hers and ours
    unsigned most_alive = 0;     // eggs and larvae alive at once, over which none of ours is made (0: ours never)
    unsigned speed_pct = 100;    // the larva's move speeds
    unsigned rest_pct = 100;     // the larva's rest between attacks
    bool operator==(const Rules&) const = default;
};
// 2 / 4 / 8 / 16 players, a straight line between them. `on` false or one player: the original fight.
Rules For(bool on, unsigned players);

// The extra eggs. Fed by every game in the room; only the one that runs her makes any.
class Brood {
public:
    static constexpr unsigned kHers = 3;                   // she lays this many a drop (her holder's MaxActors)
    static constexpr std::uint64_t kDropGapMs = 20'000;    // an egg later than this after the last starts a new drop
    static constexpr std::uint64_t kBindWaitMs = 4'000;    // one not made by then is given up
    static constexpr std::uint64_t kGoGapMs = 250;         // she is dead: from one that goes to the next (their sounds)
    static constexpr std::uint64_t kAgainMs = 2'000;       // one told to go that is still there is told again
    static constexpr float kNearM = 1.5f, kFarM = 2.5f;    // from her egg
    static constexpr float kApartM = 1.1f;                 // from every other egg

    struct Seen {
        std::uint64_t address = 0;
        Point at{};
        bool egg = false;       // else a larva
        bool awake = false;     // the actor's state: hers wait asleep in her holder
        bool dead = false;
        bool made_here = false;  // its shared id was made by this game
        bool ours = false;       // this game runs it, and its life is read
        bool extra = false;      // one of the extra ones, by its shared id (Sync::kExtraBit): any player's
    };
    struct Made {
        std::uint64_t key = 0;
        Point at{};
        std::uint64_t asked_ms = 0;
        std::uint64_t address = 0;  // once the director made it
        bool gone = false;
    };

    // One walk. `ours`: this game runs her. `players`: where the players stand (each extra egg falls on the side of the
    // next one, so that the larvae start at different players). Answers how many were added.
    unsigned Plan(const Rules& rules, bool ours, const std::vector<Seen>& seen, const std::vector<Point>& players,
                  std::uint64_t now_ms);
    // The director's actors, key to actor. Answers those bound now, to be shared as extra ones.
    std::vector<std::uint64_t> Bind(const std::map<std::uint64_t, std::uint64_t>& live);
    // An egg that may be one asked for and not bound yet: not to be shared as hers before that is known.
    bool Asked(const Seen& egg) const { return egg.egg && !Ours(egg.address) && Waiting(egg) != nullptr; }
    // `over`: she is dead. The extra eggs and larvae this game runs that are to go now, one at a time. Hers never.
    std::vector<std::uint64_t> LetGo(const std::vector<Seen>& seen, bool over, std::uint64_t now_ms);
    // One LetGo answered had been told before and is still there: it did not take the hit it was told with.
    bool ToldAgain(std::uint64_t address) const { return again_.contains(address); }
    void Keep(const std::vector<std::uint64_t>& actors);            // the whole walk: one of ours not in it is gone
    bool Ours(std::uint64_t address) const;
    const std::vector<Made>& All() const { return made_; }
    void Reset() { *this = {}; }

private:
    const Made* Waiting(const Seen& egg) const;  // the one asked for and not bound yet that this egg must be
    Point Spot(const Point& egg, const std::vector<Point>& players, const std::vector<Point>& apart);

    std::vector<Made> made_;
    std::map<std::uint64_t, bool> eggs_;  // her eggs in the walk: awake when last seen
    unsigned in_drop_ = 0;                // eggs laid in this drop
    std::uint64_t last_laid_ms_ = 0;
    std::size_t next_player_ = 0;
    std::uint64_t next_key_ = 1;
    std::map<std::uint64_t, std::uint64_t> told_;  // LetGo: told to go, when
    std::set<std::uint64_t> again_;                // ... more than once
    std::uint64_t last_go_ms_ = 0;                 // LetGo: the last one told (0: none yet)
};

// The larva's parameters (main+ addresses). Each is a parameter object (first word: its vtable) whose fields are f32,
// each with a "set" byte. Read from the game's own code: the move speeds as the MovementParam getter (main+0x2612d30)
// finds them, the rest as the attack interval's roll (main+0xf2f4b0) does. The two vtable values are the parameter
// object's first word as read in a running game (a log build, a larva and a ReDead). The values first worked out from
// the code were 0x10 higher, so neither lookup ever found anything.
namespace addr {
inline constexpr std::uint64_t kComponents = 0x270;           // actor
inline constexpr std::uint64_t kParams = 0xa8;                // component table: the BSA parameters
inline constexpr std::uint64_t kParamCount = 0x30, kParamList = 0x38;  // u32; sorted {u32 class hash, +8 resource}*
inline constexpr std::uint64_t kGameBalanceClient = 0x248;    // component table
inline constexpr std::uint64_t kIntervalTimer = 0x68;         // client
inline constexpr std::uint64_t kIntervalNow = 0x48;           // timer: the interval in use, a pointer to its resource
inline constexpr std::uint64_t kResourceParam = 0x150;        // a resource's parameter object
inline constexpr std::uint32_t kMovementHash = 0x1159c320;    // game__bsa__MovementParam
inline constexpr std::uint64_t kMovementVtable = 0x4b38100;   // main+, game__bsa__MovementParam
inline constexpr std::uint64_t kIntervalVtable = 0x4b72f18;   // main+, game__gamebalance__AttackInterval
}  // namespace addr

// No speed or wait of the game is near this: a value over it is not what we think it is, and is not written.
inline constexpr float kMostPlausible = 10000.0f;

struct Field {
    std::uint32_t value, set;
};
// WalkSpeed, JogSpeed, RunSpeed, DashSpeed.
inline constexpr std::array<Field, 4> kSpeedFields{{{0xec, 0xf8}, {0x70, 0xfd}, {0xbc, 0x101}, {0x50, 0x105}}};
// Short, medium, long: min and max.
inline constexpr std::array<Field, 6> kRestFields{
    {{0x4c, 0x50}, {0x48, 0x51}, {0x44, 0x52}, {0x40, 0x53}, {0x3c, 0x54}, {0x38, 0x55}}};

using Read = std::function<bool(std::uint64_t, void*, std::size_t)>;
using Write = std::function<bool(std::uint64_t, float)>;

// A larva's parameter objects; 0: not found.
std::uint64_t MovementOf(std::uint64_t larva, std::uint64_t main, const Read& read);
std::uint64_t IntervalOf(std::uint64_t larva, std::uint64_t main, const Read& read);

// Parameters scaled from the values they had, and put back. The game may have freed or loaded one again since: a field
// is put back only while the object is still there with exactly what we wrote.
class Scaler {
public:
    // Answers whether it wrote. The same object at the same percent again: nothing.
    bool Scale(std::uint64_t object, const Field* fields, std::size_t count, unsigned pct, const Read& read,
               const Write& write);
    // All of them; how many objects were put back.
    std::size_t Restore(const Read& read, const Write& write);
    bool Any() const { return !objects_.empty(); }
    // The first field written in this object: what it was and what it is now. For the log.
    std::optional<std::pair<float, float>> Changed(std::uint64_t object) const {
        const auto it = objects_.find(object);
        if (it == objects_.end()) return std::nullopt;
        return std::pair{it->second.fields.front().was, it->second.fields.front().wrote};
    }
    void Forget() { objects_.clear(); }

private:
    struct Entry {
        std::uint32_t at = 0;
        float was = 0, wrote = 0;
    };
    struct Object {
        std::uint64_t vtable = 0;
        unsigned pct = 100;
        std::vector<Entry> fields;
    };
    static bool Intact(std::uint64_t address, const Object& o, const Read& read);
    std::map<std::uint64_t, Object> objects_;
};

}  // namespace CoopGohmaBrood
