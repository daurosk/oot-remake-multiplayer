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
// and Zelda) stays each game's own.
//
// The escape's last gate opens for one game's own Link and Zelda, so the first player through it stood on the last field
// alone and started Ganon alone. Once a party member stands on FinalBattleField, a game still in the escape (or in the
// castle, Ganondorf dead) makes the gate's own scene change: FinalBattleField_Entrance with its arrival event
// Defeat_Ganon:InsideGanonCaslte_Dungeon_Escape, which sets Step07 and the restart point itself. The proof is that
// player's scene, not Ganon's intro (BOSS_SCENE): the server keeps no intro for a player who joins later or whose game
// restarts its escape. To let everyone finish their own run instead, drop Follow's party_on_field line.
//
// What that change skips (fix-final-follow-escape-complete-0152): the gate is an entrance actor (BackEntrance,
// FieldAndDungeonEntranceEventRequestActor) that first plays EscapeFromCrumblingGanonCastle:
// CrumblingGanonCastle_EscapeComplete, the only setter of the escape's quest to Complete
// (EventExecuteProgressChallengeStep), and only then changes the scene. A follower from the escape therefore stood on
// the last field with that quest still at the step it had run to (Reset, Step01..Step13), and each of those steps
// names Npc_Hylia_Zelda_Adult as its participant with an escape schedule (RSDB Challenge), while the field's own Zelda
// is the one Ganon's appearance waits for (Defeat_Ganon:InsideGanonCastle_Dungeon_BossAppear_2, EventAIScheduleWarpToAnchor
// IsWaitEnd). So on the last field such a game gets the gate's own result: the quest's GameData step and, through the
// game's own ChallengeMgr::setStep (CoopQuest::Challenges, what the event's node asks and what an NPC's schedule
// follows), the manager's entry go to Complete. On the field, not with the ask: an ask the game does not take would
// leave a game in the escape with its escape marked done. A game at Ready (straight from the castle), NotReady or
// Complete (its own gate) is left alone, and so is every game outside the story's end.
// Pure: the hook reads the game, writes the set and asks the change.
#pragma once

#include <array>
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
inline constexpr std::string_view kField = "FinalBattleField";
inline constexpr std::string_view kFieldStart = "FinalBattleField_Entrance";  // the escape's last gate's

enum class Stage : std::uint8_t { none, escape, field };

// The stage the party has proven past the one `scene` is in, or none. Ganon dead too: the party's end is over, a walk
// back into the castle takes nobody anywhere.
Stage Follow(std::string_view scene, bool ganondorf_dead, bool ganon_dead, bool party_on_field);

// Our game, one frame.
struct Local {
    std::optional<std::string> scene;  // nothing while loading
    bool free = false;                 // our Link stands in play: no event, no menu, not downed, Link's actor there
    bool ganondorf_dead = false;       // the group's record (boss 8, boss 9)
    bool ganon_dead = false;
    bool party_on_field = false;  // another player of the session stands on kField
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
    // Free this long before the last field is asked: our own last gate's event is over a moment before its own scene
    // change shows, and an ask in between would load the field a second time.
    static constexpr std::uint64_t kSettleUs = 2'000'000;

    struct Step {
        bool ask = false;            // ask the scene change to `scene` at `start`
        bool give_set = false;       // with it: give Ganondorf's beaten set (we stand in his castle)
        std::string_view scene;
        std::string_view start;
        std::string_view drop;       // we left the scene we asked this one from: an ask still held is not made any more
        std::string log;             // a line for the log, or empty
    };
    Step Tick(const Local& local, std::uint64_t now_us);
    void Reset() { *this = Follower{}; }

private:
    std::string_view NewVisit();  // a new visit begins; the scene the last one asked for ("" none)

    std::string scene_;             // this visit's scene ("" none)
    bool ran_before_ = false;       // death_ran already held when this visit began: an older fight's
    std::uint64_t since_ = 0;       // the stage proven and we stand before it (0: no)
    std::uint64_t free_since_ = 0;  // our Link free with nothing of ours running (0: not)
    std::uint64_t asked_ = 0;
    std::string_view asked_scene_;  // kEscape or kField, this visit's last ask
    bool said_ = false;
};

// fix-final-follow-escape-complete-0152 (above): the escape's quest. Murmur3 of the names, as the game's.
inline constexpr std::string_view kEscapeQuestName = "EscapeFromCrumblingGanonCastle";
inline constexpr std::uint32_t kEscapeQuest = 0x4661f050u;      // GameData Enum Step_EscapeFromCrumblingGanonCastle
inline constexpr std::uint32_t kEscapeChallenge = 0x85d427a2u;  // its ChallengeMgr entry: the name
inline constexpr std::uint32_t kEscapeDone = 0x4c0a63f4u;       // Complete
// The steps the manager is moved from, in the Enum's order, for CoopQuest::StepWant: NotReady first (never moved
// from), then the escape's run, then Complete. Ready is left out on purpose: a step not listed is left alone, so a
// game that never began its escape keeps its own Ready.
inline constexpr std::array<std::uint32_t, 16> kEscapeRun{
    0x57b849f0u,  // NotReady
    0x58723ce1u,  // Reset
    0xeb62add9u, 0x0e5afad8u, 0x6f917dfeu, 0x27f660feu, 0x5cde171fu, 0x21d6fa38u, 0xee867c27u,  // Step01..Step07
    0xa594ed54u, 0x5daeca58u, 0x0be69809u, 0x02428c32u, 0xc25a29d8u, 0x2f0ed242u,               // Step08..Step13
    kEscapeDone,
};
// Whether `step` (the GameData Enum's value) is a step of the escape's run: Reset, Step01..Step13.
bool EscapeRunning(std::optional<std::uint32_t> step);

// Whether our game stands on the last field in the story's end, as the frame that reads the scene last saw it: the
// quest catch-up (once a second, elsewhere in the frame) gives the gate's result while this holds.
class GateLeft {
public:
    static constexpr std::uint64_t kFreshUs = 3'000'000;  // a sight older than this is no sight (that frame part stopped)
    void See(bool on_field_in_story, std::uint64_t now_us) {
        seen_ = on_field_in_story ? (now_us == 0 ? 1 : now_us) : 0;
    }
    bool Owed(std::uint64_t now_us) const { return seen_ != 0 && now_us >= seen_ && now_us - seen_ < kFreshUs; }

private:
    std::uint64_t seen_ = 0;
};

} // namespace CoopEndStage
