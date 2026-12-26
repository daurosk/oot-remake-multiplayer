// SPDX-License-Identifier: GPL-3.0-or-later
// A dungeon boss beaten by the group, given to a game that did not see it die (G2, player report #241; docs/sync-coverage.md
// D9, docs/dungeons-boss.md "Beaten by the group").
//
// D9 keeps a boss's end state each game's own: every game in the boss's area runs the boss's own death setting
// itself (coop_boss_scenes.h), which sets that game's flags, quest step and warp exactly as a solo kill does. A game
// that did not (its player was elsewhere in the world or in the dungeon, or it is an old build) still holds the boss
// alive while the shared heart container is taken, and a reload brings the fight back with no container to win.
//
// So the group's boss death, only a proven one (ProvenDeath: never BOSS_ROOM `defeated`, which a game also sends on a
// guess), is kept in Record() (the server keeps it for players who join later and forgets it when the host loads a
// save), and Apply gives a game
// whose own flags lack it the boss's whole beaten set: what that boss's death setting writes in the dungeon, read from
// the game's romfs (tools/puppet_pack/boss_beaten.py, coop_boss_beaten.inc). One way only: each Bool is written to
// its beaten value when it is not there, and the dungeon quest is raised to the step the death moves it to only from
// a step before it (a finished dungeon, Complete, is never stepped back). Never in the boss's own scene (its room's
// logic is loaded there, maybe a fight): only while our Link stands in another scene, so the dungeon loads next as a
// beaten save's: no boss, the blue warp there. Pure: the hook reads and writes the flags.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/protocol/messages.hpp"

namespace CoopBossBeaten {

struct BeatenBool {
    std::uint32_t hash;  // flag_hash of the name
    bool value;          // what the boss's death writes
    const char* name;
};

struct BeatenSet {
    std::uint8_t room;  // BOSS_SCENE's boss index: CoopBoss::Rooms() index (BOSS_ROOM's room) for 0 to 7; 8 Ganondorf, 9 Ganon
    const char* boss;
    std::uint32_t quest;  // the dungeon quest's Enum (GameDataList)
    const char* quest_name;
    std::uint32_t step;  // flag_hash of the step the death moves the quest to
    const char* step_name;
    std::span<const std::uint32_t> below;  // the quest's steps before it: NotReady up to the boss step
    std::span<const BeatenBool> bools;
};

// The ten bosses' sets, by boss index: the eight dungeon bosses (their room) and, with no room in CoopBoss::Rooms(),
// Ganondorf (8: Defeat_Ganon to Step06) and Ganon (9: to Complete). Defeat_Ganon is each game's own (coop_quests.cpp),
// so a player who was not in the final fights got none of it before.
std::span<const BeatenSet> Sets();
const BeatenSet* ForRoom(std::uint8_t room);

// A randomizer seed with Boss Shuffle (OOTRR after v0.9.1, boss_shuffle/arena.rs): a boss that moved behind another
// dungeon's door is still fought in its own room, but that room reads and writes four Bools of its own
// (OOTRR_Boss<name>_Entered, _Met, _Dead, _Done) instead of its home dungeon's quest and flags. The dungeon whose door
// led there is the one its blue warp ends (that quest is shared as ever). So a moved boss's beaten set is its _Dead
// and its room's own Bools, without the home quest and flags: those would finish the wrong dungeon. The Bools exist only for a moved boss: with none readable
// (`read` gives nothing: the plain game, every other seed) this gives nothing and the generated set is used.
struct MovedBoss {
    const char* dead_name;
    std::uint32_t dead_hash;
    const char* done_name;  // its blue warp ran
    std::uint32_t done_hash;
};
const MovedBoss* Moved(std::uint8_t room, const std::function<std::optional<std::uint32_t>(std::uint32_t)>& read);

// The scene the boss dies in (BOSS_SCENE's scene of its proven death): a room's dungeon scene for 0 to 7,
// InsideGanonCastle for Ganondorf, FinalBattleField for Ganon. Nothing for another index.
std::optional<std::string_view> DeathScene(std::uint8_t room);
// Whether `scene` is one the boss's set is never given in: its dungeon scene for 0 to 7 (its room's logic is loaded,
// maybe a fight); for Ganondorf and Ganon the whole end sequence, InsideGanonCastle, CrumblingGanonCastle (the
// escape, which reads Defeat_Ganon's step live) and FinalBattleField.
bool KeptScene(std::uint8_t room, std::string_view scene);
// Whether `scene` is dungeon boss `room`'s own dungeon scene (0 to 7 only; Ganondorf and Ganon have no room): where
// Apply gives the set live, outside the boss's area (rows 136/137).
bool InDungeon(std::uint8_t room, std::string_view scene);

// The room whose boss `m` proves dead, or nothing. The same rule as the server's (server/session.cpp):
// a BOSS_SCENE outro_start or outro_end: a game took the boss's death event itself (its own death setting or
// Dm_<Dungeon>_BossOut, by name; a copy's game only once its owner died) and, for outro_end, that game's death event
// ended (every game whose own death event ended sends it: bsc-scenes-ledger). In that boss's DeathScene (not the boss rush, GanondorfStage or
// GanonStage). Its boss index 0 to 7 is the room (coop_boss_scenes.cpp kBosses), 8 and 9 are Ganondorf and Ganon. The server keeps the outro_starts and tells a joiner each as an
// outro_end from the same player (its cutscene rules do nothing with an end of a death they never saw).
// BOSS_ROOM defeated is never one: it only says that player's fight is over (maybe a guess: a long event, no
// reading). Our own game's proof is also Sync's beaten_here (the walk read the boss gone).
std::optional<std::uint8_t> ProvenDeath(const coop::protocol::Message& m);

// The rooms whose boss the group beat this session. BOSS_ROOM messages come on the network thread; the hook's frame
// reads. Cleared when the host loads a save and when we leave the session (the server tells a joiner again).
class Record {
public:
    // True when `room` is new (a boss room of the table).
    bool Add(std::uint8_t room);
    // Row 159: the rooms whose bit is set in `mask` (BOSS_ALIVE: alive in the host's save) are no longer beaten.
    void Remove(std::uint16_t mask);
    // The host loaded a save: no boss beaten now. As a guest taking the host's FLAG_RESET (keep_after_reset), those
    // told after it came in (MarkReset) stay: they died after that load. Our own load as host clears all (a mark left
    // from our guest time is dropped either way). What died this session is still known (SeenMask).
    void Clear(bool keep_after_reset = false);
    // fix-rejoin-stale-save-0143 round 2: a FLAG_RESET came in (network thread). Deaths added from now on outlive the
    // frame's Clear for it: the server tells a rejoiner the load it missed, then the deaths since.
    void MarkReset();
    // Out of the session: both.
    void ForgetSession();
    std::vector<std::uint8_t> Rooms() const;
    // Row 159: bit N for each boss that died this session (every Add since ForgetSession, a host reset kept). A
    // BOSS_ALIVE rewinds only these: a boss a guest's own save beat before the session stays that game's own.
    std::uint16_t SeenMask() const;

private:
    mutable std::mutex mutex_;
    std::vector<std::uint8_t> rooms_;
    std::uint16_t seen_ = 0;
    bool marked_ = false;               // a FLAG_RESET came in, its Clear not yet run
    std::vector<std::uint8_t> after_;  // rooms added since MarkReset
};
Record& TheRecord();

// fix-527-boss phase 1: a bit per boss room (BeatenSet::room < 32) whose beaten set the hook wrote in our game
// (coop_hook.cpp, "was beaten by the group, not in this game"); coop_boss_game clears its room's bit at a boss-room
// entry and reads it for the entry line.
inline std::atomic<std::uint32_t>& TheGivenRooms() {
    static std::atomic<std::uint32_t> rooms{0};
    return rooms;
}

// Row 159 (BOSS_ALIVE): on the host, after its own save load, what its game holds for each boss: `known` bit N
// when boss N's quest reads, `alive` bit N when that step is before the boss's death (in its set's `below`).
struct AliveBits {
    std::uint16_t known = 0;
    std::uint16_t alive = 0;
};
AliveBits AliveInSave(const std::function<std::optional<std::uint32_t>(std::uint32_t)>& read);
// fix-gohma-guest-pulled-0152: whether boss `room`'s quest reads past its death in our game now (Local::beaten).
// Nothing: no such set, unread, or no step of that quest (a value read in the middle of a load).
std::optional<bool> BeatenInGame(std::uint8_t room,
                                 const std::function<std::optional<std::uint32_t>(std::uint32_t)>& read_enum);

// Row 1949 ("Cannot exit right now." at every continue): a save whose shared dungeon quest is at one of its own
// (fight) steps (CoopQuests::OutOfFight), which the game never saves itself (a boss fight's GameSafety section has
// saving off) but an older co-op build shared into every game's GameData and the host's autosave kept. Loaded, the
// game's ChallengeMgr has a fight with our Link outside its room, and GameSafetyMgr warps him into the boss room
// (OutOfNoEscapeArea) each time. The step to put it at: the one the boss's death sets when its death or outro was
// played in this save (a HavePlayedEvent Bool of its set, not the intro), else the step before the fight. A256: also the
// steps on the way to a boss at which the game refuses to save (GoToBossRoom, Step07), with the same look at the boss's
// death: no beaten boss comes back. Nothing for any other step or an unread quest. `read`: an Enum's value (the quest) or a Bool's 0/1, by hash.
std::optional<std::uint32_t> SavedFightStep(std::uint32_t quest,
                                            const std::function<std::optional<std::uint32_t>(std::uint32_t)>& read);

// A256: the flags (hashes) to set to 0 as `quest` is put at `step`, with its boss alive there: Gohma's door trap (the
// only setter of GoToBossRoom) is asked only while InsideTheDekuTree_BossArea_ShutIn is 0; its event's played flag goes
// with it, as in a save made before her room. Nothing for a boss with no such flag (CoopBoss::ShutInFlag), a step past
// the boss, or a flag that is 0 or unread.
std::vector<std::uint32_t> TrapFlagsToClear(std::uint32_t quest, std::uint32_t step,
                                            const std::function<std::optional<std::uint32_t>(std::uint32_t)>& read);

// fix-boss-retry-cannot-exit-0152 ("Cannot exit right now." after Try Again at a boss): the save that came in holds
// `saved` for `quest`, a step out of the fight (the autosave at the boss door), while the game's
// ChallengeMgr still sits at `live`, one of the quest's own (fight) steps (CoopQuests::OutOfFight): the fight our Link
// died in. Its GameSafety section stays armed, our Link restarts outside its box (Gohma: the door's autosave is 0.7 m
// before the box) and GameSafetyMgr asks OutOfNoEscapeArea. The step to move the manager to: the save's. Nothing when
// the manager is at no fight step, the save holds a fight step too (SavedFightStep's case), they agree, or one is
// unread.
std::optional<std::uint32_t> KeptFightStep(std::uint32_t quest, std::optional<std::uint32_t> saved,
                                           std::optional<std::uint32_t> live);

// The same fix: from our save load until its quests were read once and a kept fight was moved out (SavedFights,
// coop_saved_fights.h), the game's OutOfNoEscapeArea request is refused (the event request wrap): GameSafetyMgr asks
// again every frame it is not taken (design-fix-509 1a), so a real one passes as soon as the check is over. Never
// longer than kLoadCheckUs after the load, or after the read when a fight was kept. Any thread.
inline constexpr std::uint64_t kLoadCheckUs = 15'000'000;
void ArmLoadCheck(std::uint64_t now_us);
void EndLoadCheck();
bool LoadCheckOpen(std::uint64_t now_us);
bool RefuseNoEscape(std::string_view event, std::uint64_t now_us);
// An event of our Link's after the quests were read ends the check and its asks (a boss's intro: a real fight), but
// not while the check is open and the manager `still` sits at the kept fight: that event is the load's own
// (DefaultBootEvent comes after the first frames our Link stands, and the no-escape ask on the frame after it).
bool EventEndsCheck(bool still, std::uint64_t now_us);

// Row 669 (fix-boss-alive-send-lost-0141): the host's BOSS_ALIVE is due from its own save load until a send is
// taken. A refused one (the connection dropped: Client::send while not connected) is asked again on later frames
// with the bits read then (a second load meanwhile: one send, the newest bits), said once, never sent twice.
class AliveDue {
public:
    enum class Step { none, sent, refused_first, refused_again };
    void Arm() {
        due_ = true;
        said_ = false;
    }
    void Drop() {
        due_ = false;
        said_ = false;
    }
    bool Due() const { return due_; }
    // `bits`: read now; `send` true when the client took it. Nothing while not due or no quest reads yet.
    template <typename Send>
    Step Try(const AliveBits& bits, Send&& send) {
        if (!due_ || bits.known == 0) {
            return Step::none;
        }
        if (send(bits)) {
            Drop();
            return Step::sent;
        }
        return std::exchange(said_, true) ? Step::refused_again : Step::refused_first;
    }

private:
    bool due_ = false;
    bool said_ = false;  // "not sent" logged for this due one
};

// The host's BOSS_ALIVE, from the network thread to the hook's frame (the newest one wins).
class HostAliveBox {
public:
    void Put(const coop::protocol::BossAlive& m);
    std::optional<coop::protocol::BossAlive> Take();
    void Clear();

private:
    std::mutex mutex_;
    std::optional<coop::protocol::BossAlive> pending_;
};
HostAliveBox& TheHostAlive();

// One write to our game: a Bool (`is_enum` false, `value` 0 or 1) or the quest's Enum (`value` a step's hash).
struct Write {
    std::uint8_t room;
    std::uint32_t hash;
    bool is_enum;
    std::uint32_t value;
    const char* name;
    bool revert = false;  // #138 (4): a Bool put back to its alive value after the host's older save (HostReset)
};

// Row 159 (dungeon-sweep-0118-2): whether our own save load clears the record at once, when the save is in
// (FlagWatcher's save load, before the new scene is read), not at the FLAG_RESET when the load window ends: on the
// host its own save decides, so the group's beaten set must never reach it in between. A guest's load keeps the
// record (the group beat the boss: its save gets the set); Game Over's Try Again too (the group's values come back).
bool OwnLoadClears(bool hosting, bool save_load, bool retry);

// Row 159 (dungeon-sweep-0118-2): how the hook reads and writes a set's flags in the game. A set names Bools and
// one quest Enum; the flag store (GameFlagStore) reads and writes Bools, Ints and shared UInts but no Enum, so a
// quest read through it alone was always "unread": the host never sent BOSS_ALIVE (AliveInSave knew no quest),
// HostReset's and HostAlive's put-backs waited for ever, and the beaten quest step was never written. The Enum goes
// through the game's own Enum getter and setter (GameFlags::get_enum / set_enum), as every other quest of ours.
struct GameIo {
    std::function<std::optional<std::uint32_t>(std::uint32_t)> read_bool;  // the flag store: 0 or 1, or nothing
    std::function<std::optional<std::uint32_t>(std::uint32_t)> read_enum;  // the game's Enum getter: a step's hash
    std::function<bool(std::uint32_t, bool)> write_bool;
    std::function<bool(std::uint32_t, std::uint32_t)> write_enum;
};
// A flag a set names: the Bool when the store has one by that hash, else the Enum.
std::optional<std::uint32_t> Read(const GameIo& io, std::uint32_t hash);
// One of Check's writes: an Enum write (`is_enum`) through the Enum setter, a Bool through the store.
bool WriteTo(const GameIo& io, const Write& w);

// design-final-castle-escape-0152 phase 2: `room`'s whole beaten set as writes, now, whatever the scene (what a flag
// already holds is left out; the quest only from a step before the death's). For the one who follows the party out of
// Ganondorf's castle (coop_end_stage.h): KeptScene keeps the set out of that scene for everyone else, and this game
// leaves it with the very next map change, as his death setting sets the step and then reserves the escape.
std::vector<Write> GiveNow(std::uint8_t room, const std::function<std::optional<std::uint32_t>(std::uint32_t)>& read);

// U14 (Discord 532: a player could not take the warp after a temple): what an area wait holds on (Apply::Check's
// `why`), and whether it ends by itself (an event playing in our game: the death cutscene) or may hold for ever
// (unread state, the boss director's own state, an outro_start never taken).
struct WaitWhy {
    std::string_view hold;
    bool ends_itself = false;
};

class Apply {
public:
    // U14: a wait in the boss's area (the beaten set, a put-back) is named in the log once it held kWaitNoteUs, and
    // ends (the set is given, as when no death of ours can run) once it held kHoldGiveUpUs on a hold that may last
    // for ever, or kEventGiveUpUs on one that ends by itself. The room's logic then makes the warp from the flags.
    static constexpr std::uint64_t kWaitNoteUs = 15'000'000;
    static constexpr std::uint64_t kHoldGiveUpUs = 15'000'000;
    static constexpr std::uint64_t kEventGiveUpUs = 90'000'000;
    // At each hook frame: `scene` nothing while loading; `place_known` once Link's position reads. Only at a scene
    // load (boss-away-crash, review of c78d17c4): the rooms `beaten` holds when a scene is first seen are the ones
    // given in it, each once, once Link's place reads, in a scene that is not the boss's. A boss beaten while we stand
    // in a scene waits for the next load: some of the set is read live outside the dungeon (Gohma_DefeatBoss by
    // Kokiri Forest's Npc_Kokiri_011, HavePlayedEvent.Dm_DodongoCave_BossOut by Death Mountain Trail's
    // DeathMountainTrail_Child_Prefab_6f34, SageOfForest_IsBefore_Step08 by Kokiri Forest's Level_All_01 and
    // Level_Area_01), and in the game alone those never change while such a scene is loaded: a kill is always in
    // another scene. `read(hash)` is the flag's value now (nothing: unread, left alone). Returns what to write.
    //
    // Rows 136/137 (boss-away-0115): in a dungeon boss's own scene (0 to 7) the set is given LIVE, as soon as the
    // record has it and our Link is not in that boss's area (`near(room)`: the room and the room before its door,
    // CoopBossScenes::InArea). Read from the romfs: the boss room's logic holds its flags live and acts on them
    // (Gohma's Logic/InsideTheDekuTree_Level_Room_L_Common_865f: Create_WarpPrefab <- Gohma_DefeatBoss, Delete_Gohma <-
    // Get_StoneOfForest_IsAfter_DefeatBoss_Exp, the container while the shared InsideTheDekuTree_Heart_Container_Obtained
    // is 0), as it does when the game's own death setting writes them in that scene. Waiting for another scene's
    // load left a player who was in the dungeon at the kill with the shared quest past DefeatBoss (the boss deleted)
    // and no Gohma_DefeatBoss (no warp): a boss room with no boss, no warp and no way out, and a reload into the
    // dungeon never gave it (#136). In the area D9 runs the boss's own death there.
    //
    // Row 136 (boss-warp-136): in the area the set waits only while our game's own death of that boss may still run
    // (`death_here(room)`: D9 asked it, it plays, it waits for our copy to read dead, an outro_start not yet taken,
    // or any event runs; CoopBoss::DeathMayRun). D9 asks the death only of a game in the area when the death
    // starts, so a game that came into the area after it (walked in during the others' death cutscene, fell into
    // Gohma's room later, joined the session there, Game Over / a load into the room) or whose ask was refused (the
    // death flow alone: no quest step, no warp) had nothing to run it and waited for a walk out of a room whose only
    // way out is the warp. Read from the romfs (as above), the room's logic makes the warp and the container from
    // the flags live, as when the boss's own death setting writes them in that room: once no death of ours can run,
    // the set is given there too. With no `death_here` (empty) the area always waits (the older rule).
    std::vector<Write> Check(const std::optional<std::string>& scene, bool place_known,
                             std::span<const std::uint8_t> beaten,
                             const std::function<std::optional<std::uint32_t>(std::uint32_t)>& read,
                             const std::function<bool(std::uint8_t)>& near,
                             const std::function<bool(std::uint8_t)>& death_here = {}, std::uint64_t now_us = 0,
                             const std::function<WaitWhy(std::uint8_t)>& why = {});
    // Row 138 (4): the host loaded a save. The beaten set's Bools are each game's own, so its FLAG_RESET never sets
    // them back, while a boss's quest that is shared (`quests_shared`: CoopQuests, Get_StoneOfForest,
    // Get_StoneOfFire, Get_StoneOfWater, SageOfForest, SageOfFire, and since fix-quests-sage-sync SageOfWater,
    // SageOfShadow, SageOfSpirit) is written to the host's step. A guest that held
    // the boss beaten (its own kill, D9 or this class's set) then had Gohma deleted by nothing and the blue warp
    // up, or the warp AND Gohma: the room's logic reads both live. So for each such boss, at the next Check where
    // the set would be given (in its own dungeon: out of its area, or in it once no death of ours can run there,
    // `death_here`, row 159: a guest at the warp when the host reloaded; anywhere else at once) and the quest now reads a
    // step in `below` (the boss alive in the host's save) and the record does not have it again: each Bool the death
    // raises (true) and the game holds goes back to false, and a `<quest>_IsBefore_<Step>` Bool the death clears goes
    // back to true when the quest is before that step. Left alone: the boss's intro (`..._BossIn`: a save from after
    // the intro has it), Bools the death clears with no rule for their value before (King Dodongo's BossAppear).
    // Quests each game keeps (Defeat_Ganon) are not reset by the host: the
    // guest's boss stays as its own save has it, quest and Bools together (no mixed room). On the host its own save
    // holds the alive values: nothing to write.
    void HostReset(bool quests_shared);
    // Row 159 (B #38): the host's BOSS_ALIVE. A boss whose quest the host's FLAG_RESET does not set for us (each
    // game's own: Defeat_Ganon; every boss when `quests_shared` is false; Morpha, Bongo Bongo and Twinrova were
    // until fix-quests-sage-sync)
    // stayed beaten in a guest's game while the host fights it again, and its room's logic makes the boss, the warp
    // and the container from our own quest (romfs: WaterTemple_Level_Room_23, ShadowTemple_Level_Room_B3FB4F_Q,
    // SpiritTemple_Level_Room_34: Create_WarpPrefab and the boss's Delete from `<Quest>_IsAfter_<step>_Exp`), while
    // the container's taken key, shared, went back to 0 with the host's save: a second container in our beaten
    // room (a repeat). So for each boss the host holds alive, at the next Check where a put-back may run (as
    // HostReset's; Ganondorf and Ganon never in their end sequence, KeptScene), when our quest reads the step the
    // boss's death set, or a later one no further than the quest's last boss (Defeat_Ganon Step06 to Complete for
    // Ganondorf): the quest goes back to the step just before the death (`below`'s last, the fight's own) and its
    // Bools as HostReset's. Quest, Bools and container together: no warp and no container until it dies again. A
    // quest past that (we took the warp on: the sage, the next dungeon) is left as ours.
    void HostAlive(std::uint16_t known, std::uint16_t alive, bool quests_shared);
    void Reset();
    // Lines for the log: why a put-back waits (once per boss and reason after each host reset).
    std::vector<std::string> TakeNotes();

private:
    void Note(std::uint8_t room, std::uint8_t reason, std::string line);
    // U14: one more frame of an area wait for `room`; true once ONE hold held its limit (the wait ends: give). The clock
    // starts again whenever the hold changes (an event ends and the boss director's state holds, the next part of a
    // multi-part death begins, the director catches up a tick late): 15 s means 15 s on one hold that never ends, so
    // time spent on a playing death event never counts toward it. No clock (now_us 0): waits, the older rule.
    // `what` names the wait, `key` its two note keys (key: still waits, key+1: given).
    bool WaitedOut(std::uint8_t room, std::uint8_t key, const std::string& what, std::uint64_t now_us,
                   const std::function<WaitWhy(std::uint8_t)>& why);
    void Unwait(std::uint8_t room);
    struct Wait {
        std::uint8_t room = 0;
        std::uint64_t began = 0;  // the first wait frame (for the log)
        std::uint64_t since = 0;  // when the current hold began (the limit counts from here)
        std::string hold;         // the current hold's name
        bool ends_itself = false;
    };
    std::vector<Wait> waits_;  // U14: one per room whose area wait runs
    std::vector<std::string> notes_;
    std::vector<std::uint16_t> noted_;
    std::vector<std::uint8_t> reverts_;  // HostReset's rooms not yet checked
    std::vector<std::uint8_t> rewinds_;  // HostAlive's rooms not yet checked (row 159)
    std::vector<std::uint8_t> moved_only_;  // those of rewinds_ only for a moved boss (their quest is shared)
    std::optional<std::string> scene_;
    std::vector<std::uint8_t> loaded_;   // the record's rooms when this scene was first seen: the only ones given here
    std::vector<std::uint8_t> checked_;  // rooms done since this scene load
};

} // namespace CoopBossBeaten
