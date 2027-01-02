// SPDX-License-Identifier: GPL-3.0-or-later
//
// Ganon's helpers (docs/boss-multiplayer.md, "Ganon's helpers"): in a multiplayer fight with two or more players the
// game that runs him makes Stalfos, ReDeads and Fire Keese, one after the other, away from everyone. They are ordinary
// shared enemies with a mark in their id (Sync::kExtraBit), so any game that runs one later still knows it for his.
//
// Every game keeps the same clock by his downs and the helpers it sees, so a new owner makes no wave twice. Every number
// of the design is in kTable or kNumbers.
//
// Pure. Tests: tests/lichii/ganon_helpers_test.cpp. The game's side: PlanGanonHelpers in coop_objects.cpp.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_boss_pieces.h"

namespace CoopGanonHelpers {

using Point = std::array<float, 3>;

inline constexpr std::string_view kScene = "FinalBattleField";
inline constexpr std::string_view kGanon = "Enemy_DungeonBoss_Ganon";
inline constexpr std::string_view kGanonSecond = "Enemy_DungeonBoss_Ganon_SecondHalfBattle";
constexpr bool IsGanon(std::string_view name) { return name == kGanon || name == kGanonSecond; }

enum class Kind : std::uint8_t { stalfos, redead, keese };
inline constexpr std::array<std::string_view, 3> kNames{"Enemy_Stalfos", "Enemy_ReDead", "Enemy_Keese_Fire"};
constexpr std::string_view NameOf(Kind k) { return kNames[static_cast<std::size_t>(k)]; }
std::optional<Kind> KindOf(std::string_view name);

// How many of each at once, by the players in the fight. The most alive too: a wave only fills up what is missing.
struct Amounts {
    unsigned stalfos = 0;
    unsigned redead = 0;
    unsigned keese = 0;
    unsigned Of(Kind k) const { return k == Kind::stalfos ? stalfos : k == Kind::redead ? redead : keese; }
    bool operator==(const Amounts&) const = default;
};
// His stages as they are played: his first body; his second until both arms are broken and his sword is gone (also while
// its phase is not read); his last one, where his third eye is open.
enum class Stage : std::uint8_t { tail = 1, arms = 2, eye = 3 };
using Table = std::array<Amounts, 15>;  // 2 players to 16
inline constexpr Table kTailTable{{  // Fire Keese only
    {0, 0, 6}, {0, 0, 8}, {0, 0, 9}, {0, 0, 10}, {0, 0, 12}, {0, 0, 13}, {0, 0, 14}, {0, 0, 15},
    {0, 0, 16}, {0, 0, 17}, {0, 0, 18}, {0, 0, 19}, {0, 0, 20}, {0, 0, 21}, {0, 0, 22}}};
inline constexpr Table kArmsTable{{  // Stalfos only
    {3, 0, 0}, {4, 0, 0}, {4, 0, 0}, {5, 0, 0}, {6, 0, 0}, {7, 0, 0}, {8, 0, 0}, {9, 0, 0},
    {10, 0, 0}, {10, 0, 0}, {11, 0, 0}, {12, 0, 0}, {13, 0, 0}, {13, 0, 0}, {14, 0, 0}}};
inline constexpr Table kEyeTable{{  // all three together
    {2, 1, 4}, {3, 2, 5}, {3, 2, 6}, {4, 2, 7}, {5, 3, 8}, {5, 3, 9}, {6, 3, 10}, {7, 3, 10},
    {8, 3, 10}, {8, 3, 10}, {9, 4, 10}, {10, 4, 10}, {11, 4, 10}, {11, 4, 10}, {12, 4, 10}}};
inline constexpr unsigned kMostAlive = 26;  // the last row's sum: the director's slots for them (kHelperSlots)
Amounts For(bool on, unsigned players, Stage stage);

struct Numbers {
    // Tail stage: a wave this long after the fight is open (no movie, two players or more), or once a down before that is
    // over; the next this long after the last of a wave is gone, for every group. The
    // counted light arrows stay counted when one comes.
    std::uint64_t first_ms = 10'000;
    std::uint64_t keese_gap_ms = 15'000;
    std::uint64_t stalfos_gap_ms = 70'000;  // arms stage: from one wave to the next, which fills up what is missing
    // (eye stage: one wave as it begins, one after each of his downs)
    std::uint64_t step_ms = 1'500;          // one enemy at a time
    std::uint64_t step_many_ms = 750;       // from `many` players on
    unsigned many = 8;
    std::uint64_t rage_gap_ms = 35'000;     // last stage: the same, half of the time
    std::uint64_t after_down_ms = 2'000;    // none this soon after he is up again
    std::uint64_t second_half_ms = 10'000;  // none this soon after his second half begins
    std::uint64_t spot_wait_ms = 10'000;    // no place found for this long: the rest of the wave is dropped
    std::uint64_t bind_wait_ms = 4'000;     // one the game did not make by then is given up
    std::uint64_t again_ms = 2'000;         // one told to go that is still there is told again
    std::uint64_t absent_ms = 2'000;        // he is not in the walk for this long: gone
    std::uint64_t forget_ms = 5'000;        // ... and this long: this game is in no fight of his (Helpers::met_)
    std::uint64_t few_ms = 3'000;           // fewer than two players for this long: the helpers go
    std::uint64_t dive_gap_ms = 1'000;      // from the start of a dive at a player to the next Keese's at the same one
    unsigned keese_a_player = 3;            // at most, of the players who are up
    // The leash.
    float leash_m = 12.0f;                  // a Keese further than this from everyone who is up ...
    float reach_m = 2.5f;                   // ... or not this near to anyone (an attack) ...
    std::uint64_t leash_ms = 8'000;         // ... for this long: its player is chosen anew
    std::uint64_t leash_go_ms = 10'000;     // still nothing after this long more: it goes
    std::uint64_t mob_leash_ms = 15'000;    // a Stalfos or ReDead that far off, or a Stalfos that is stuck: made anew
    float stuck_m = 0.5f;
    std::uint64_t mark_ms = 1'000;          // another game's is known to go this long before it is due (Told)
    // The place.
    float clear_m = 8.0f;                   // from every player and from him
    float clear_least_m = 5.0f;             // when no place is that clear
    float ring_m = 5.5f;                    // from a ring's middle
    float apart_m = 2.5f;                   // from another helper
    float redead_apart_m = 6.0f;            // a ReDead from another
    float height_m = 3.0f;                  // a place's height off his
    float keese_up_m = 2.0f;                // a Keese comes this far over the ground
    // Their life when they come (a Keese has 1 in the game).
    std::int32_t stalfos_life = 8;          // the game's own: 18
    std::int32_t redead_life = 8;           // the game's own: 12
    // How fast they walk (a Keese: flies), of the game's own speeds.
    unsigned walk_pct = 120;
    // How fast a Stalfos and a Keese attack: the attack's animation, its hits with it, and the wait to the next one
    // (100 / 1.2 of the game's own). A ReDead's attack and wait are the game's own.
    unsigned attack_pct = 120;
};
inline constexpr Numbers kNumbers{};
// An effect of the kind's own, played once where it comes (its own ELink user's key).
constexpr std::string_view ArrivalKey(Kind k) {
    return k == Kind::stalfos ? "Appear" : k == Kind::redead ? "EyeLight_Omen" : "Fire_AttackEnd";
}
std::int32_t LifeOf(Kind k);  // 0: as the game made it
// The percent of their own walking speeds (MovementParam: coop_gohma_brood.h) the helpers go at. 100: the game's own.
unsigned WalkPct(bool on, unsigned players);
// The same for their attacks, and the percent of the game's own wait between two of them.
unsigned AttackPct(bool on, unsigned players);
constexpr unsigned WaitPct(unsigned attack_pct) { return attack_pct == 0 ? 100 : (10'000 + attack_pct / 2) / attack_pct; }
constexpr bool AttacksFaster(Kind k) { return k != Kind::redead; }
// An AS command of a Stalfos or a Fire Keese that is an attack and may play faster. Not the Stalfos' jump up and through
// the air (JumpAttack_St, _Lp): played faster it could land short, as Ganon's (coop_boss_pieces.h). Its strike is.
bool IsHelperAttack(std::string_view command);
// As CoopBossPieces::GanonRate: only the game's own 1, so an owner's rate on a copy is not raised again. None: leave it.
std::optional<float> HelperRate(std::string_view command, float rate, unsigned pct);
// The helpers this game runs whose attacks play faster now: the object walk writes it, the game's play request reads it.
using FastHelpers = CoopBossPieces::FastActors<32>;  // (the server lets one game have 32)
FastHelpers& TheFastHelpers();
inline constexpr std::size_t kWalkFields = 3;  // WalkSpeed, JogSpeed, RunSpeed; not DashSpeed

// Where a player stood in this fight is ground one can walk on: the places a helper may come at. No question to the game.
class Trail {
public:
    static constexpr float kCellM = 1.5f;
    static constexpr std::size_t kMost = 4000;
    void See(const Point& at);  // (the lowest of a cell is kept: a jump is higher)
    const std::map<std::pair<int, int>, Point>& All() const { return cells_; }
    void Reset() { cells_.clear(); }

private:
    std::map<std::pair<int, int>, Point> cells_;
};

struct Look {
    bool on = false;        // multiplayer fights are on for him
    bool ours = false;      // this game runs him
    bool here = false;      // he is in the walk, alive
    bool dead = false;      // he is in the walk, with no life
    bool closed = true;     // helpers may come now: he is not down and his tail is not open
    bool event = false;     // a movie or a talk runs in this game: the fight is not open yet
    std::uint64_t body = 0; // his actor
    bool rush = false;      // his sword moment (coop_ganon_sword.h): the Stalfos come at once
    bool fresh = false;     // his first half at full life: a new try when the actor is another
    Stage stage = Stage::tail;
    Point at{};
    unsigned players = 0;            // in the fight, the downed too
    std::vector<Point> up;           // who stands
    std::vector<Point> all;          // everyone's place
    std::vector<Point> rings;        // the middles of the rings there
};

// A player in the fight: a downed one counts, one who is out does not.
struct Player {
    Point at{};
    bool up = false;
    bool out = false;
};
// Counts the players into `look` (players, up, all), then the percent for that many. One function, so the percent is
// never read before the count (it was: the helpers never walked faster).
inline unsigned CountPlayers(Look& look, const std::vector<Player>& players) {
    for (const Player& p : players) {
        look.all.push_back(p.at);
        if (!p.out) ++look.players;
        if (p.up) look.up.push_back(p.at);
    }
    return WalkPct(look.here && look.on, look.players);
}

class Helpers {
public:
    struct Seen {
        std::uint64_t address = 0;
        Kind kind = Kind::stalfos;
        Point at{};
        bool dead = false;
        bool ours = false;  // this game runs it
    };
    struct Made {
        std::uint64_t key = 0;
        Kind kind = Kind::stalfos;
        Point at{};
        bool drops = false;  // the one of its wave that may leave something
        std::uint64_t asked_ms = 0;
        std::uint64_t address = 0;  // once the director made it
        bool gone = false;
    };
    struct Did {
        unsigned wave = 0;                  // this many are to come from now on
        const char* what = "";              // ... of these
        std::vector<std::uint64_t> go;      // ours that are to go now
        std::vector<std::uint64_t> anew;    // Keese of ours whose player is to be chosen anew
        const char* why = "";               // for `go`
        bool dropped = false;               // no place was found: the rest of the wave is off
    };

    // One walk, in every game of the fight. `roll`: any number, for the order and ties.
    Did Walk(const Look& look, const std::vector<Seen>& seen, std::uint64_t roll, std::uint64_t now_ms);
    // The director's actors, key to actor: answers those bound just now.
    std::vector<Made> Bind(const std::map<std::uint64_t, std::uint64_t>& live);
    void Keep(const std::vector<std::uint64_t>& actors);  // the whole walk: one of ours not in it is gone
    bool Waiting(std::string_view name) const;            // one of this name is asked and not bound yet
    // Co-op takes it away, here or in the game that runs it (every game knows the same rules): it leaves nothing.
    bool Told(std::uint64_t address) const { return told_.contains(address) || lost_.contains(address); }
    // ... told before and still there: the hit it was told with was not taken (a ReDead that sits takes none).
    bool ToldAgain(std::uint64_t address) const { return again_.contains(address); }
    const std::vector<Made>& All() const { return made_; }
    bool Over() const { return over_; }
    void Reset() { *this = {}; }

private:
    struct Track {
        std::uint64_t near_ms = 0;     // last within the leash
        std::uint64_t reach_ms = 0;    // last within reach
        std::uint64_t anew_ms = 0;     // its player was chosen anew then
        Point stood{};
        std::uint64_t stood_ms = 0;    // since when it has not moved
    };
    struct Next {
        Kind kind = Kind::stalfos;
        bool drops = false;
    };
    void Restart(std::uint64_t now_ms);
    void Came(Kind kind, std::uint64_t now_ms);
    void Enter(Stage stage, std::uint64_t now_ms);
    std::optional<Point> Place(const Look& look, Kind kind, const std::vector<Seen>& there, std::uint64_t roll) const;
    void Leash(const Look& look, const std::vector<Seen>& seen, std::uint64_t now_ms, Did& did);

    Trail trail_;
    std::vector<Made> made_;
    std::vector<Next> queue_;
    std::set<std::uint64_t> known_;
    std::map<std::uint64_t, Track> tracks_;
    std::map<std::uint64_t, std::uint64_t> told_;  // told to go: when last
    std::set<std::uint64_t> again_;                // ... more than once
    std::set<std::uint64_t> lost_;                 // another game's, about to be told to go there (or gone so)
    std::uint64_t next_key_ = 1;
    std::uint64_t body_ = 0;
    std::uint64_t here_ms_ = 0;
    std::uint64_t enough_ms_ = 0;   // last with two players or more
    // This game has seen him in this fight. One that has not (still in his intro, a late joiner) knows no end of it: it
    // took every helper it was given off all screens at once (fix-ganon-intro-guest-black-0152).
    bool met_ = false;
    bool over_ = false;
    bool was_open_ = false;
    bool started_ = false;          // the first wave may come
    std::uint64_t open_ms_ = 0;     // since when the fight is open (0: not)
    std::uint64_t closed_ms_ = 0;   // since when helpers may come
    Stage stage_ = Stage::tail;
    bool rush_ = false;
    std::uint64_t keese_ms_ = 0;    // tail: when a Keese was last there, or a wave found no place (0: none yet)
    std::uint64_t stalfos_next_ = 0;  // arms: the next wave
    std::uint64_t stalfos_last_ = 0;  // ... and when one last came
    std::uint64_t all_due_ = 0;     // eye: the wave of all three is due then (0: none is)
    std::uint64_t step_next_ = 0;
    std::uint64_t spot_since_ = 0;
};

// The players a ReDead holds, by its attack: bit n for the n-th of `players`. (One it froze says so itself:
// CoopPuppet::FightStanceOf.) Its catch is run in the held player's game; the others see its animation and place.
inline constexpr float kHeldM = 2.5f;
std::uint32_t Held(const std::vector<Point>& grabbing, const std::vector<std::pair<std::uint8_t, Point>>& players);

// Not all at once: a Keese's dive at a player another one began to dive at less than dive_gap_ms ago waits. Its AI's ask for
// the dive (verb BasicAttack, the wrap of the action request) is answered "slot busy", so it flies on and asks again; a
// dive that runs is never touched. The dives of the Keese other games run count by their copies here.
// Threads: the objects walk (Walk) and the wrap (Holds, any game thread) take one lock.
class Dives {
public:
    static constexpr std::int32_t kDive = 112;  // BasicAttack
    struct Keese {
        std::uint64_t address = 0;
        std::uint64_t bsa = 0;
        std::optional<std::uint8_t> player;  // whom it goes at: their number
        bool ours = false;                   // this game runs it
        bool diving = false;
    };
    void Walk(const std::vector<Keese>& keese, std::uint64_t now_ms);  // none: no fight, nothing is held
    bool Holds(std::uint64_t bsa, std::int32_t verb, std::int32_t running, std::uint64_t now_ms);
    bool Any() const { return any_.load(std::memory_order_acquire); }
    std::uint64_t Held() const;  // asks held back since the start (log)

private:
    struct Dive {
        std::uint64_t keese = 0;
        std::uint64_t ms = 0;
    };
    mutable std::mutex mutex_;
    std::atomic<bool> any_{false};
    std::vector<Keese> keese_;
    std::map<std::uint8_t, Dive> last_;  // by player: the newest dive's start
    std::uint64_t held_ = 0;
};
Dives& TheDives();

}  // namespace CoopGanonHelpers
