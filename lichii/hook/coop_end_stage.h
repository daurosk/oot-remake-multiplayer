// SPDX-License-Identifier: GPL-3.0-or-later
// The end of the game as a party (design-final-castle-escape-0152): a game that was not in the event that opens the next
// stage follows into it.
//
// The end is three scenes, InsideGanonCastle, CrumblingGanonCastle (the escape) and FinalBattleField, and each is entered
// only by one game's own event: Ganondorf's death setting (Defeat_Ganon:InsideGanonCastle_Dungeon_BossDie_1) reserves the
// escape at CrumblingGanonCastle_StartPos with the arrival event CrumblingGanonCastle_Arrive. A game whose player was
// elsewhere in the castle never made Ganondorf (Room_26 makes him at that game's own Step05), so it took no death event
// and stayed behind alone. Here: once the group's Ganondorf is proven dead (CoopBossBeaten::Record, boss 8) and our Link
// stands in his castle with no death of our own to run, our game gets his beaten set and asks that same scene change with
// that same arrival event, which starts the escape as it does for the final hitter. The escape itself (its steps, gates
// and Zelda) stays each game's own. Pure: the hook reads the game, writes the set and asks the change.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace CoopEndStage {

inline constexpr std::uint8_t kGanondorf = 8;  // CoopBossBeaten::BeatenSet::room
inline constexpr std::uint8_t kGanon = 9;
inline constexpr std::string_view kCastle = "InsideGanonCastle";
inline constexpr std::string_view kEscape = "CrumblingGanonCastle";
inline constexpr std::string_view kEscapeStart = "CrumblingGanonCastle_StartPos";  // the death setting's NextStartPos

enum class Stage : std::uint8_t { none, escape };

// The stage the party has proven past the one `scene` is in, or none. Ganon dead too: the party's end is over, a walk
// back into the castle takes nobody anywhere.
Stage Follow(std::string_view scene, bool ganondorf_dead, bool ganon_dead);

// Our game, one frame.
struct Local {
    std::optional<std::string> scene;  // nothing while loading
    bool free = false;                 // our Link stands in play: no event, no menu, not downed, Link's actor there
    bool ganondorf_dead = false;       // the group's record (boss 8, boss 9)
    bool ganon_dead = false;
    bool death_may_run = false;   // our own death setting of him may still run (CoopBoss::DeathMayRun)
    bool death_ran = false;       // our game ran it in this fight (Director::OutroRan): its own scene change comes
    bool boss_here = false;       // our game has him, ours or a copy: his death here asks the setting itself
    bool hitter_watching = false; // another player's death scene of him still plays (Director phase outro)
    bool asking = false;          // a map change is held or asked already (any of ours)
};

class Follower {
public:
    // The final hitter's death scene, at most (no end heard: they left the session in it).
    static constexpr std::uint64_t kDeathSceneUs = 90'000'000;
    // Our own death event, or our own Ganondorf, takes us there by itself; free this long all the same: it did not.
    static constexpr std::uint64_t kOwnWayUs = 30'000'000;
    static constexpr std::uint64_t kAgainUs = 15'000'000;  // between two asks (the first not taken)
    static constexpr std::uint64_t kSayUs = 60'000'000;    // a wait this long is said in the log, once a visit

    struct Step {
        bool ask = false;  // give Ganondorf's beaten set, then ask the scene change to kEscape at kEscapeStart
        std::string log;   // a line for the log, or empty
    };
    Step Tick(const Local& local, std::uint64_t now_us);
    void Reset() { *this = Follower{}; }

private:
    std::string scene_;             // this visit's scene ("" none)
    bool ran_before_ = false;       // death_ran already held when this visit began: an older fight's
    std::uint64_t since_ = 0;       // the stage proven and we stand before it (0: no)
    std::uint64_t free_since_ = 0;  // our Link free with nothing of ours running (0: not)
    std::uint64_t asked_ = 0;
    bool said_ = false;
};

} // namespace CoopEndStage
