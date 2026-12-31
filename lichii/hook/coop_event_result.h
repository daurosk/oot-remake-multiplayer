// SPDX-License-Identifier: GPL-3.0-or-later
//
// Row 98(2) result only (owner 07:40 UTC 2026-11-17): a room gimmick event another player played is never replayed in
// our game (a replay binds our Link: "movement stuck"); our room gets its RESULT only. Story scenes keep the replay
// (coop_shared_scenes.h).
//
// Where an event's result lives, read from the romfs room graphs by tools/puppet_pack/eye_switches.py --results (every
// asker, EventRequestActor or EventProxyRequestActor, of every event with a live place, coop_live_places.cpp):
// - class live: every room result of the asker reaches our room through a shared flag the room graph reads live, so
//   the other player's flags landing IS the result. Such an event's played flag is not held at all
//   (coop_dungeon.h HeldIn; it replaces the hand-made list of test 6: the Deku basement water and torches).
// - leftovers (17 lines, "inert" in the table's comments): the asker has no trigger wired and no output read, so the game
//   never asks its event; the line stays with no outputs. Its room's own graph carries what the event was made for, by
//   shared flags or the switch share (docs/dungeon.md "Leftover askers").
// - class asker: a result hangs on our asker's own outputs (EventBool, EventBoolEX1/EX2, EventFinish: what the event
//   flow's EventTriggerSetEventBool sets): an actor input, an unshared flag, or a flag the room reads only at its load
//   (UpdateOnce: the Deku ladder's RoomC_Cleared). Our asker's outputs are set with the game's own set-bool
//   (ExecuteLogicSetBool, coop_logic_set.h; the eye switch path's shape, coop_eye_switch.h), one output at a time in
//   table order, each until it reads back 1 for kApplyFrames frames. Then the event's held flags land (Hold below).
//   Asker not found, or an output that never stays 1 within kTryMs: tried again kRetryGapMs later, kSetTries tries in
//   all (fix-owner-deku-blocks-resync-0152: one miss used to hold the flags, and the follow keepers of the event's
//   block, for the whole visit: the Deku basement block stayed unmoved for the partner); after the last, the flags stay
//   held until we leave the dungeon or load (the safe floor of issue 129), one log line. A save load (the title, Game
//   Over's Try Again) is a new visit (Setter::Leave): the room loads again.
// - performer plays (row 165): an event flow's EventPlayAS on a room actor whose Logic_Delete reads the event's played
//   state (Dodongo's broken stair, the Forest Temple's box puzzle boxes, Ganon's Castle's lift rock). The room swaps
//   that actor for its end actor only when it loads with the event played, so the other player's played flag changes
//   nothing in our loaded room (run hs-dc-break: the up stair stayed): the event's own AS on its performer is the live
//   result. Such an asker is class asker: our performer (the one of its name at its placement) plays that AS through
//   the game's AS play request (0x2022a0, as the object sync's copies), once each, before our asker's outputs are set.
//   A performer not in our room (already its end state, or moved away) is skipped with a log line.
// - performer swaps (row 335): the AS alone moves the model, not the room: the performer keeps its own collision and
//   its end actor is not made (the partner saw the stair lowered and could not walk up it). Its room makes that swap
//   only at load because the graph node between the played flag and the performer is fixed after the room's first
//   frames: OperateORFixInputTrue (main+0x31eec20) keeps a state at node+0x60 (0 open, 1 seen, 2 fixed) and, fixed,
//   never writes its outputs again (Dodongo's stair: #3 = ORFix(NOT played), pillar Logic_Delete <- #3.False, down
//   stair Logic_Create <- #3.False); HoldGameDataGetBoolSimple has no such latch (main+0x831a80 looks the flag up each time it
//   runs), but the live flag alone still deleted nothing (the Forest Temple boxes' and Ganon's Castle lift rock's
//   Logic_Delete <- #N.Bool; run hs-dc-break). That fixed output is
//   one byte: the node writes it through one pointer and every reader's input plug points at it (their value address);
//   the game's placement check (vtable main+0x4c5b0c8 slots 4/5, main+0x3acceb0/0x3accf40) reads Logic_Create and
//   Logic_Delete through it each time it asks (main+0x3ace170). So once the AS is done (slot 0 no longer shows it, or
//   kSwapAfterMs), we write 1 into the byte our performer's Logic_Delete input points at: the game deletes the
//   performer and makes its end actor itself, live, as its load would (the room's own graph, no replay, no spawn).
//   Refused when that address is not a node's (no address, a change-marked plug, or in the game's static image).
// - flag swaps (census-families-rest p14): the same write for a swap keyed by a shared flag, not an event: a gate with
//   UpdateOnce reads the flag at the room's load only, and the object that set it moved by its own AI in the game of the
//   player who set it. One in the romfs: the Shadow Temple's falling floor (room 26, node 25 = AND once(FloorFalled):
//   the upper floor's Logic_Delete and the lower one's Logic_Create). Before, the partner kept the upper floor until a
//   reload. With our flag on and our upper floor still at its placement, its gate's byte is set 1, once a visit; not
//   while our Link is over it (it falls under him by its own AI).
// - result guards: a shared flag that deletes a class-asker asker (Logic_Delete, read live). The other player's game
//   sets it during or at the end of its event; landing first, it would delete our asker before our result is set (the
//   Deku ladder never fell). It waits in its scene until our result is set this visit or our game played the event.
//
// Only in a session (the hold and the decider exist only there); nothing runs with co-op idle.
// No emulator code: tests/lichii/event_result_test.cpp.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "coop_eye_switch.h"
#include "coop_logic_probe.h"
#include "coop_puppet.h"

namespace CoopEventResult {

// One asker of an event (generated). `outputs` is "" for class live, else the outputs to set joined by '+'.
struct Result {
    std::string_view event;  // without "HavePlayedEvent."
    std::string_view scene;
    std::array<float, 3> at;  // the asker's placement (x, height, z); 0,0,0 for an event a field asks (class live)
    std::string_view outputs;
};
std::span<const Result> Results();

// One performer's AS of an event (generated, row 165).
struct Play {
    std::string_view event;
    std::string_view scene;
    std::string_view actor;  // the performer's name
    std::array<float, 3> at; // its placement
    std::string_view as;     // the AS the event plays on it
};
std::span<const Play> Plays();
// The plays of `event` in `scene`, in table order.
std::vector<const Play*> PlaysOf(std::string_view event, std::string_view scene);
// A performer is the actor of its name within this of its placement.
inline constexpr float kPerformerAtM = 1.5f;
// The longest AS name a play cell holds (with its 0).
inline constexpr std::size_t kPlayNameCell = 0x40;
// Play requests per performer at most (the AS did not show in its slot 0 after the first).
inline constexpr int kMaxPlayCalls = 2;

// One object its room swaps for another only at its load, by a shared flag (p14).
struct FlagSwap {
    std::string_view flag;
    std::string_view scene;
    std::string_view actor;      // the one the flag deletes
    std::array<float, 3> at;     // its placement
    std::array<float, 2> half;   // its half size in the world (x, z) with a step of margin: our Link over it waits
};
std::span<const FlagSwap> FlagSwaps();
// Whether `link` stands on, or is in the air just over, the object of `s` at its placement.
bool OverSwap(const FlagSwap& s, const std::array<float, 3>& link);
// fix-block-waits-room-event-0152: a shared flag that an asker's own result sets and that deletes the asker's whole
// module (PrefabAllDelete, not the asker's own Logic_Delete: no result guard holds it). The other player's flag lands
// first and our asker is gone before our set: on, our room has that result already, and the event counts as set.
struct Gone {
    std::string_view flag;
    std::string_view scene;
    std::string_view event;
};
std::span<const Gone> Gones();

// How often an object of a landed flag is looked for (its room may not be loaded yet, or it is gone already).
inline constexpr std::uint64_t kSwapLookMs = 1000;

struct Guard {
    std::string_view flag;
    std::string_view scene;
    std::string_view event;
};
std::span<const Guard> Guards();

// Every class-asker line of `event` in `scene` (outputs to set, or plays of the event there), nearest asker place to
// `link` first (table order without `link`).
std::vector<const Result*> AskerLines(std::string_view event, std::string_view scene,
                                      const std::optional<std::array<float, 3>>& link = std::nullopt);
// Whether every asker of `event` is class live (and it has at least one line): its played flag is not held.
bool IsLive(std::string_view event);
// fix-forest-0013-sets-0014-played-0153: an event whose `HavePlayedEvent.<event>` flag ANOTHER event's asker also
// sets in a room graph (a TriggerGameDataSetBoolTrue on that asker's output). Another game's 1 of that flag is then no
// proof that the event ran there, and our game's 1 no proof that it ran here: the Forest Temple's painting scene
// Dm_ForestTemple_0013 sets Dm_ForestTemple_0014's (room 16 graph 90d8: asker f1e7 EventFinish -> OR 39 -> node 29),
// where it means "the box puzzle is set up" (the boxes, the puzzle manager and the picture read it), and the Ice
// Cavern's blue fire scene sets the room 6 silver rupee unlock's (room 07 graph 73b1: asker af08 EventBool -> node
// 7), where it makes the blue fire. Read as "played", the first game through the other scene solved the puzzle, or
// opened the room, for everybody near it. For these the event's mark, everywhere this module or the hook asks
// "played?" or holds "its played flag", is `flag`: what the event's OWN asker's EventFinish sets (the same graphs:
// asker 3be8 -> node 18, asker ebe8 -> node 1). The HavePlayedEvent flag itself is a plain room flag: never held,
// and never an event's name for the live decider. Listed by eye_switches.py --played-writers.
struct PlayedMarker {
    std::string_view event;
    std::string_view scene;
    std::string_view flag;    // the event's played mark
    std::string_view writer;  // the other event whose asker sets HavePlayedEvent.<event>
};
std::span<const PlayedMarker> PlayedMarkers();
const PlayedMarker* MarkerOf(std::string_view event);
// The flag that says `event` was played: its marker's, else "HavePlayedEvent.<event>"; and its hash.
std::string PlayedFlag(std::string_view event);
std::uint32_t PlayedHash(std::string_view event);
// Row 336: a class-asker event that is class asker ONLY for a shutter's lock (eye_switches.py lock_only; class live in
// 0.12.0). Its set has a bounded fallback: given up (not set, or not set within kLockFallbackMs of another player's
// played flag waiting here), its played flag and result guards land as a class-live event's did, never worse.
bool IsLockOnly(std::string_view event);
inline constexpr std::uint64_t kLockFallbackMs = 10000;
// Owner 06:06 UTC 2026-12-15 (option A, an exception to row 98(2); plates and switches stay result only): a lock-only
// event whose room locks until all its enemies are dead (generated kClears, eye_switches.py enemy_clear: every actor its
// trigger reads is an enemy, or none and an enemy counter drives its doors: the Flare Dancers', Dead Hand's rooms).
// Every game runs the room's own clear, camera and all: none of its triggers waits (TriggerWaits: its kills and shared
// trigger flags land live, so our own asker asks the event), and no result of ours is set (Setter::Want: false). Before,
// our result's EventFinish raised the clear flag, which deleted our last enemy (its kill kept) and our asker before the
// room counted the death: the locks stayed until a load (Forest Temple room 4, owner play 2026-12-14). Its played flag
// and result guards (the clear flag) still wait until our game played it; the row 336 fallback for these is
// kClearFallbackMs, started again while our Link is in an event (a kill near it waits then: issue 144).
bool IsEnemyClear(std::string_view event);
inline constexpr std::uint64_t kClearFallbackMs = 30000;
// Own clears (design-boss-darklink-morpha-0144 B1; eye_switches.py OWN_CLEARS, generated into kClears): a clear whose
// trigger reads ONE enemy's IsDeathEventPlay and whose clear flag deletes that enemy, not lock-only (it also sets a
// quest step): WaterTempleRoom22Clear (Dark Link). Before, another game's result raised WaterTemple_Room22_Cleared,
// which deleted our living Dark Link (its kill kept): nobody saw him die here. Now it is an enemy clear like the
// others: his kill lands (each game's copy dies by itself), our asker plays the room's clear (doors, flag, quest step);
// its kClearFallbackMs fallback (Setter::GivenUp) lets a player in the temple who has no Dark Link have its flags.
//
// Dark Link's room lock (B1 item 2): WaterTemple_DarkLinkRoom_Locked is shared; the first player to step to the room's
// middle (WaterTempleRoom22Close) sets it in every game, both doors lock, and a player still outside could not walk
// in (and at the kill got the clear without a fight). So another game's value waits (HoldFor, `fight`) while our Link
// is in WaterTemple but not well inside room 22 (InFightRoom): inside, it lands, the doors shut behind him and his
// own Dark Link is made. Our game's own 1 never waits, so a 0 (a clear) always lands; our clear played or given up
// drops the wait.
inline constexpr std::string_view kFightLock = "WaterTemple_DarkLinkRoom_Locked";
inline constexpr std::string_view kFightClear = "WaterTempleRoom22Clear";
// Well inside room 22: between its two doors (WaterTemple_DarkLink_DoorMovement, coop_live_places.cpp: x -77.9,
// z -87.2 and -36.2), at least 2.5 m past either, within 20 m of the line between them, and at its floor (y 120 to
// 145.5: room 21 lies under it, y 102 to 114; placements read from the game's Banc files).
bool InFightRoom(const std::array<float, 3>& link);
struct FightHere {
    std::array<float, 3> link{};  // our Link's place
    bool our_lock = false;        // our game's WaterTemple_DarkLinkRoom_Locked now
};
// The names in `outputs` ("EventBool+EventFinish"), in order.
std::vector<std::string_view> SplitOutputs(std::string_view outputs);

// Trigger guards (review-a38-5): the game's OWN asker of an event asks it when its EventRequestTrigger rises, and
// shared state can raise it: the other player's game plays the event and its state comes here (its shared flags, its
// keys, its kills), our asker asks the event too = a replay that binds our Link. Generated from every asker's trigger
// leaves (both classes; eye_switches.py --results, which also prints why every other leaf cannot rise from shared
// state). Each waits in its scene until our game has played the event (`HavePlayedEvent.<event>`: our asker is then
// disarmed; for class asker it lands once our result is set, for class live it lands live).
// - flag: a shared flag the trigger reads (not negated).
// - key: a trigger actor's shared placement key (a silver rupee counter's own key, an ice block's).
// - token: a key the counter `group` counts (its tokens). A split collection still works: only the LARGEST token
//   still missing here waits, the others land, so shared keys alone never complete our counter (no same-frame race:
//   the one that waits does not depend on which arrive). Our Link taking that token itself completes it: our own play.
// - kill: an actor whose death (Dead, IsDeadNotDelay, IsDeathEventPlay, a negated Logic_Alive) the trigger reads; the
//   object sync's kill or remove of the LARGEST live one of the event waits (KillKeepers), the others die.
// - follow: a world object coop_world follows (review of 70ba0763): the trigger actor itself (a hammer switch's press,
//   a hammer pillar's fall, a statue's or block's stop), a block, statue or rolling rock that can rest on a press
//   switch the trigger reads (one in the switch's room: each waits), or a block a trigger actor links (`group` = that
//   actor's placement hash: the Forest Temple box puzzle's four corners: only the LARGEST waits, the others land, so
//   another game's pushes alone never complete it; our Link pushing it is our own play). Another game's move, rest
//   place and fall of a keeper wait in coop_world (FollowKeepers) and land once our game has played the event.
struct Trigger {
    enum Kind : std::uint8_t { flag, key, token, kill, follow };
    Kind kind;
    std::string_view scene;
    std::string_view event;
    std::string_view name;  // kind flag: the flag's name
    std::uint64_t id;       // key, token: the placement key; kill, follow: the actor's placement hash
    std::uint64_t group;    // token: its counter's key; follow: the linking actor's hash (0: this one waits)
};
std::span<const Trigger> Triggers();

// What the flag hold does this frame (pure): `released` lands although held otherwise (the played flag, the result
// guards and the eye switch guards of every event whose result we set this visit); `waiting` is held (the result
// guards of `scene` whose event's result is not set here this visit and that our game has not played; the flag
// triggers of `scene` whose event our game has not played); `waiting_keys` are placement keys held (the key triggers
// and each counter's largest missing token, by `have_key`: our game's value of a key; none given: every token counts
// as missing).
struct Hold {
    std::vector<std::uint32_t> released;
    std::vector<std::uint32_t> waiting;
    std::vector<std::uint64_t> waiting_keys;
    bool Releases(std::uint32_t hash) const;
    bool Waits(std::uint32_t hash) const;
    bool WaitsKey(std::uint64_t key) const;
};
// `given_up` (row 336, Setter::GivenUp): lock-only events and enemy clears whose set was given up this visit: released
// like `applied`. `fight`: our Link's place and lock, for Dark Link's room lock (kFightLock; none: it never waits).
Hold HoldFor(std::string_view scene, const std::set<std::string>& applied,
             const std::function<bool(const std::string&)>& played,
             const std::function<bool(std::uint64_t)>& have_key = nullptr,
             const std::set<std::string>& given_up = {}, const std::optional<FightHere>& fight = std::nullopt);

// The kill triggers' keepers in `scene` (pure): for each event our game has not played, the largest placement hash
// of its kill actors that `alive` says is alive in our walk and that our game does not own (`ours`). The object sync
// keeps a kill or remove of a keeper until it is no keeper any more (the event played here, or a scene change).
// Rows 160/161 (dc-doors-0118, Dodongo's Cavern's second Lizalfos room, 0.11.6): each enemy has one owner, whose game
// alone decides its death (a mid-boss copy is held at life 1 until its owner's dies). With the two Lizalfos owned by
// two games, each game kept the other owner's kill (the largest live one was always a copy there), so no game had both
// dead, nobody played the event and the room stayed shut for everyone. So: a kill of an enemy our game owns is never
// kept (it is the group's death of it: the remote player's last hit, landed through our game), and while one of the
// event's live kill actors is ours, no copy is the last one here, so nothing of that event is kept. The game that
// owns the event's last enemy plays the event; every other game keeps that one kill until the event's flags come.
// The keeper is only needed for the LAST one (#611): among the event's live copies one whose kill has not come
// (`state` standing) is chosen before one whose kill waits or is coming, and that before one whose kill already landed
// here. So the first of two kills lands at once, and the last enemy standing is the one that is held. With no `state`
// every one counts as standing.
enum class KillState : std::uint8_t { landed, coming, standing };
std::set<std::uint64_t> KillKeepers(std::string_view scene, const std::function<bool(std::uint64_t)>& alive,
                                    const std::function<bool(const std::string&)>& played,
                                    const std::function<bool(std::uint64_t)>& ours = nullptr,
                                    const std::function<KillState(std::uint64_t)>& state = nullptr);

// #611: a kept kill's copy is dead for its owner and only stands here until the event is played: what it still does to
// anyone takes nothing (the Life step drops a hit whose attacker it is). The object sync sets the actors each walk; a
// set not renewed within kHarmlessUs is over (the session or the scene ended).
inline constexpr std::uint64_t kHarmlessUs = 1'000'000;
class HarmlessActors {
public:
    void Set(const std::set<std::uint64_t>& actors, std::uint64_t now_us);
    // What the game takes of `sum`. Any game thread; `attacker` is read only while something is held.
    std::int32_t Taken(std::int32_t sum, std::uint64_t now_us, const std::function<std::uint64_t()>& attacker) const;

private:
    std::array<std::atomic<std::uint64_t>, 8> actors_{};
    std::atomic<std::uint64_t> until_us_{0};
};
HarmlessActors& TheHarmlessActors();

// Crossing last kills (review-dc-0118): two owners each kill their own last enemy of an event within one round trip,
// so each game has no owned enemy alive when the other's kill lands, and both keep it (nobody plays the event). The
// tiebreak (pure): another game's kill of `keeper` kept here for `kept_for_us` lands anyway once it was kept
// kCrossingUs, if one of the same event's kill actors that our game owned died here within kCrossingGapUs of that
// kill being kept (`ours_died`, the caller's check: a crossing, not one kill long after the other) and our player
// number is below the keeper's owner's. So exactly one of the crossing owners (the lowest) plays the event and the
// others get its flags; a game that owned none of them, or whose own enemy died long before, still only waits (in a
// kill after kill the last enemy's owner plays it). kCrossingUs is longer than a room event plays, so the playing
// game's flags have come by then in every case that is no crossing.
// The owner gone (`owner_here` false: its game no longer in our scene, or out of the session, by its samples): it
// cannot play the event any more, so after kCrossingUs the kill lands in the one game that decides for our scene
// (`we_decide`: Sync::DeciderOf, the lowest player number in it), whatever it owned; the others get its flags.
// The cost: in a crossing (or with the owner gone) the shutters open kCrossingUs late, in the deciding game first and
// in the others when its flags come. Before, they never opened until a reload.
// `keeper_owner` is Sync::OwnerOrDeathOwnerOf: the dead ObjectRemove that brings such a kill forgets the owner.
inline constexpr std::uint64_t kCrossingUs = 15'000'000;
inline constexpr std::uint64_t kCrossingGapUs = 2'000'000;
bool CrossingKillLands(std::string_view scene, std::uint64_t keeper, std::uint64_t kept_for_us, std::uint8_t self,
                       std::optional<std::uint8_t> keeper_owner, const std::function<bool(std::uint64_t)>& ours_died,
                       bool owner_here = true, bool we_decide = false);

// Row 160 (dungeon-sweep-0118-8, run 20261120-132403): a kept kill's owner whose Link is downed, spectating or out
// (DBNO), dead or in a load (a void-out's respawn, a Try Again: PLAYER_STATUS dead / loading) cannot play the event
// either, though its samples still say our scene. Before, such an owner counted as 'here', so the other games kept its
// kill and waited for an event nobody could play. `in_our_scene`: Sync::InOurScene; `link_up`: the player's DBNO state
// is up (always so with DBNO off); `status`: the player's PLAYER_STATUS flags. A cutscene (the room event itself) or a
// pause keeps the owner able: it plays the event once it is back.
bool AbleToPlay(bool in_our_scene, bool link_up, std::uint8_t status);
// The one game that decides for our scene among those that can play an event (pure): the lowest player number in
// `in_scene` (`self` included) that `able` says can play; 0 when none can (nobody lands a kept kill then: the first
// game whose Link is up again does).
std::uint8_t DeciderAmongAble(std::uint8_t self, std::span<const std::uint8_t> in_scene,
                              const std::function<bool(std::uint8_t)>& able);

// Row 160 (run 20261120-132403: our Link revived by a reload, which re-made the room): the kill actors of a room event
// to kill again once re-made in the same scene visit (pure). For each kill event in `scene` our game has not played,
// if every one of its kill actors is in `dead` (seen dead here in this visit) or `kept` (another game's kill kept
// here) and at least one is in `kept`, all of them: the group killed the whole room, so the re-made room is clear too
// and our game plays its event. An event with any kill actor never killed is left as the game made it (a native
// refight of the room), and so is one that only our own game killed (no kept kill): a solo game or a host alone in
// the room (co-op idle) that reloads before its event played fights the room again, as the game does.
std::set<std::uint64_t> KillsToRedo(std::string_view scene, const std::set<std::uint64_t>& dead,
                                    const std::set<std::uint64_t>& kept,
                                    const std::function<bool(const std::string&)>& played);
// The room event whose kill actor in `scene` is `hash` (pure); none: no kill line names it.
std::optional<std::string_view> KillEventOf(std::string_view scene, std::uint64_t hash);

// fix-owner-dodongo-lizalfos-chest-0152 (log only; owner play 2026-12-21: the Dodongo's Cavern Lizalfos room cleared in
// the host's game, and the guests got no chest and a shut door). Under option A a guest's door and chest come only from
// its own room's clear, whose trigger reads the Dead of each of its own kill actors (IsEnemyClear: every game runs it).
// What our walk shows of each kill actor of an enemy clear in `scene` that our game has not played (pure): `seen(hash)`
// gives nothing when it is not in our walk, true when alive, false when dead (life 0 here). coop_objects
// (KeepTriggerKills) says each change once a visit, so the next log names the step our clear stops at: the enemy never
// in our walk (no line at all), alive on after its owner's death, or gone from our walk with no death seen here.
enum class ClearFoe : std::uint8_t { absent, alive, dead };
struct ClearFoeSeen {
    std::string_view event;
    std::uint64_t hash = 0;
    ClearFoe state = ClearFoe::absent;
};
std::vector<ClearFoeSeen> EnemyClearFoes(std::string_view scene,
                                         const std::function<std::optional<bool>(std::uint64_t)>& seen,
                                         const std::function<bool(const std::string&)>& played);
// The line for one kill actor's state `now` after `before` (none: not said yet this visit) (pure). Nothing when no line
// is worth it: still absent, or gone after its death here (its Dead was counted).
std::optional<std::string> ClearFoeLine(const ClearFoeSeen& now, std::optional<ClearFoe> before);

// fix-lockroom-clear-0152 (3.5, dauro's rule: when every enemy in a lock room is dead, the room clear replays for
// everyone). The enemy clears of `foes` (EnemyClearFoes) every kill actor of which died here: dead in our walk now, or
// gone from it after it was dead there (`died_here`: placement hashes seen dead this visit, not alive again since). One
// that left our walk alive (unloaded) did not die here (pure). The object sync publishes them each walk (SetAllDead); the hook passes them to Setter::GivenUp.
std::set<std::string> ClearsAllDead(const std::vector<ClearFoeSeen>& foes, const std::set<std::uint64_t>& died_here);
void SetAllDead(const std::string& scene, std::set<std::string> events);
std::set<std::string> AllDead(const std::string& scene);
// fix-lizalfos-room-clear-guest-0152: what the walk knows besides about the deaths of another player's enemies (a copy
// here) of an enemy clear. `standing`: the ones dead for the group whose body still stands in our walk. `copies`: the
// clears (every trigger of which is a kill) with such a death: their clear may never come from the game that made it.
struct StandingDead {
    std::string event;
    std::uint64_t hash = 0;
    std::uint64_t actor = 0;
    std::string name;
    std::array<float, 3> at{};
};
struct DeadCopies {
    std::vector<StandingDead> standing;
    std::set<std::string> copies;
};
void SetDeadCopies(const std::string& scene, DeadCopies dead);
DeadCopies DeadCopiesOf(const std::string& scene);
// Whether every trigger of `event` is a kill (pure): all of them dead is all the room waits for.
bool OnlyKills(std::string_view event);
// How long every enemy of a held enemy clear must stay dead in our walk, with no clear of our room's own and our Link
// in no event, before our asker's result is set (our own clear, when its kills landed, starts well within it: the
// death, then its camera).
inline constexpr std::uint64_t kClearReplayMs = 5000;

// Row 160 (b) (run 20261120-132403): a kept kill's copy (another game killed it, the kill waits here for the event)
// played its owner's death and then stood at full life, and our Link could hit it again. While its kill is kept its
// Life holds our key in the game's own no-reaction invincibility (main+0x8d75e0, as our downed Link's: nothing is
// taken, no reaction), and the key comes out before the kill lands. Which calls to make (pure): `want` the Life
// components of the kept kills' actors now, `live` every Life component in our walk (a key is only taken out of a
// component that is still there; one that went took our key with it).
inline constexpr std::uint32_t kKeptShieldKey = 0xC0DB0D03u;  // ours (dbno ...01, PvP copies ...02)
inline constexpr unsigned kKeptShieldTries = 3;               // calls per component and way before it is given up
inline constexpr std::uint64_t kKeptShieldWaitUs = 1'000'000; // a landing kill waits this long for the key's removal
class KeptShield {
public:
    struct Step {
        std::uint64_t life = 0;
        bool on = false;  // add our key (true) or take it out
        bool operator==(const Step&) const = default;
    };
    std::optional<Step> Next(const std::set<std::uint64_t>& want, const std::set<std::uint64_t>& live);
    void Called(const Step& s, bool ok);
    bool On(std::uint64_t life) const { return on_.contains(life); }
    bool GivenUp(const Step& s) const;
    void Reset() {
        on_.clear();
        tries_.clear();
    }

private:
    std::set<std::uint64_t> on_;
    std::map<std::pair<std::uint64_t, bool>, unsigned> tries_;
};

// The follow triggers' keepers in `scene` (pure): for each event our game has not played, its follow actors of group
// 0 and the largest of each linked group. coop_world (WorldSync::SetTriggerKeepers) keeps another game's move, rest
// place and fall of a keeper until it is no keeper any more (the event played here, or a scene change).
std::set<std::uint64_t> FollowKeepers(std::string_view scene, const std::function<bool(const std::string&)>& played);
// fix-deku-blocks-0152 (3.1): the step switch each follow keeper of `scene` may rest on, by keeper, from the event's
// switch line (coop_eye_switch.h). A keeper not here (a hammer switch, a pillar, a switch with no line) is held whole.
std::map<std::uint64_t, std::array<float, 3>> FollowSpots(std::string_view scene);

// fix-lizalfos-room-clear-guest-0152 (player log 12-23, the second Lizalfos room: the owner's killing hit was refused by
// the copy, its life was given to its own Life step, and the body stood dead for over 8 s: its Dead never rose, so our
// room never asked its clear). kClearReplayMs after the last death a dead copy's body still standing gets its own Dead
// output set (the plug the room's trigger reads), so our room asks and plays its own clear: camera, chest, doors. Only
// when that did not start it within kCountedMs is our asker's result set.
inline constexpr std::uint64_t kCountedMs = 3000;
inline constexpr float kStandingDeadM = 5.0f;  // the actor is looked for again this near its place in the last walk
// The same log's room and the Forest Temple's room 4: EventFinish raises the clear flag, which deletes our asker, and a
// lock whose asker went some frames after its EventBool stayed shut. In the event's own flow seconds lie between them,
// so a lock room's EventFinish waits this long while its other outputs are kept at 1.
inline constexpr std::uint64_t kFinishHoldMs = 2000;

// Frames an output must read back 1 (after our set, or already) to count as set; and how long one event is tried.
inline constexpr int kApplyFrames = 3;
// Row 335: the latest swap after a performer's AS showed (it may hold its last frame in slot 0), and how long a swap
// waits for the performer's logic (its Logic_Delete input) or for the game to delete it after our write.
inline constexpr std::uint64_t kSwapAfterMs = 6000;
inline constexpr std::uint64_t kSwapWaitMs = 4000;
// Row 335: why the byte `plug` (our performer's Logic_Delete input) reads is not a room graph node's output we may
// set, or nullptr when it is. `main` is the game's image base.
const char* SwapByteNot(const CoopLogicProbe::Plug& plug, std::uint64_t main);
inline constexpr std::uint64_t kTryMs = 3000;
// fix-owner-deku-blocks-resync-0152: a set that ended unset (our asker not found yet, an output that did not stay 1) is
// tried again this long after, kSetTries tries in all, before its flags stay held for the visit.
inline constexpr int kSetTries = 3;
inline constexpr std::uint64_t kRetryGapMs = 5000;

// The svc caller: one event's result at a time.
class Setter {
public:
    explicit Setter(CoopEyeSwitch::Finder find = CoopEyeSwitch::FindActors) : find_(std::move(find)) {}
    // The hook thread: set our asker's result of `event` in `scene`; `link` picks the nearest asker. False: no class
    // asker line (class live: its flags are the whole result; nothing to set).
    bool Want(const std::string& event, const std::string& scene,
              std::optional<std::array<float, 3>> link = std::nullopt);
    // Issue 194 (fix-194-asker-repulse): another player pressed again a switch whose event's result we set this visit,
    // and our asker survived that set (the Deku Tree room D lifts: ORPulse(asker.EventBool, AND(flag, plate)); our
    // load guard keeps the plate unheld while our asker lives, since a hold would make it ask = a replay). The room
    // moves again only on a new rising edge of our asker's outputs: each is set to 0 (read back 0 for kApplyFrames),
    // then to 1 (read back 1 for kApplyFrames), with the same set-bool. Result only, no replay (outputs, not the
    // trigger). False: nothing to re-pulse (no class asker line, or its result not set this visit: the played-flag
    // path gives the first press). A re-pulse is never dropped for our game having played the event (it has, by now).
    bool Repulse(const std::string& event, const std::string& scene,
                 std::optional<std::array<float, 3>> link = std::nullopt);
    // The hook thread, once a frame: a new scene is a new visit (nothing set yet); a wanted event of another scene, or
    // one `played(event)` says our game has played, is dropped.
    void Visit(const std::string& scene, const std::function<bool(const std::string&)>& played = nullptr);
    // The hook thread, once a frame after Visit: the flag swaps (FlagSwaps) of this visit's scene whose flag is `on` in
    // our game are wanted, each once a visit; and which events' askers are gone by their own result (Gones).
    // `link`: our Link's place (none: not known, every flag swap waits).
    void Flags(const std::function<bool(std::string_view)>& on, const std::optional<std::array<float, 3>>& link);
    // fix-owner-deku-blocks-resync-0152: our game is on the title or loads a save: the visit ends (the room loads again,
    // nothing of ours is set in it); the next Visit starts a new one, also in the same scene.
    void Leave();
    // The events whose result was set this visit.
    std::set<std::string> Applied();
    // Row 336 (pure but for the clock): the lock-only events (IsLockOnly) of this visit whose set is given up: ended
    // without a set, or `held` (their played flag waits here: another player played them) for kLockFallbackMs from the
    // first frame seen held without a set. Each is noted once ("its flags land as a class-live event's").
    // An enemy clear (IsEnemyClear) waits kClearFallbackMs instead, its clock stopped while `in_event` (not started
    // again: every short talk or item scene of our Link's gave a shut room 30 s more).
    // fix-lockroom-clear-0152: an enemy clear is not given up at once then: our asker's result is set (the room clear
    // replays here: door, chest), kClearReplayMs after every one of its enemies is dead in our walk (`all_dead`,
    // AllDead) or at the kClearFallbackMs fallback; only a set that ends without landing gives it up (its flags land).
    // fix-lizalfos-room-clear-guest-0152: `copies` (DeadCopiesOf): a dead copy still standing then is counted first
    // (kCountedMs); and a clear with a copy's death that no player's played flag came for (its owner left or dropped)
    // replays kClearFallbackMs after the last death.
    std::set<std::string> GivenUp(const std::vector<std::string>& held, std::uint64_t now_ms, bool in_event = false,
                                  const std::set<std::string>& all_dead = {},
                                  std::optional<std::array<float, 3>> link = std::nullopt,
                                  const DeadCopies& copies = {});
    // The events waiting to be set or being set now (Want, Repulse, GivenUp's clear replays), front first.
    std::vector<std::string> Wanted();
    // The calc thread (CoopSvc caller contract).
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t main, std::uint64_t now_ms);
    std::vector<std::string> TakeNotes();

private:
    struct Try {
        std::string event;
        std::string scene;
        std::optional<std::array<float, 3>> link;
        std::uint64_t until_ms = 0;  // 0: not begun
        std::uint64_t waited_from_ms = 0;  // issue 194: an event of ours holds the set since then (0: none)
        std::uint64_t asker = 0;     // our asker, once found
        std::size_t output = 0;      // the output being set
        int ones = 0;                // frames it read 1 in a row
        int sets = 0;                // our set-bools of this output
        int zeros_after_set = 0;     // frames it read 0 after one of our sets (something rewrites it)
        std::size_t play = 0;        // the performer play being done (PlaysOf order), before the outputs
        int play_calls = 0;          // our play requests of it
        int play_ones = 0;           // frames its slot 0 showed the AS in a row
        bool repulse = false;        // issue 194: a re-pulse of a result set this visit (Repulse)
        bool zeroed = false;         // repulse: this output read 0 for kApplyFrames (its falling edge is in)
        int zero_sets = 0;           // repulse: our set-bools of 0 on this output
        int tries = 0;               // fix-owner-deku-blocks-resync-0152: tries that ended unset (kSetTries)
        std::uint64_t retry_at_ms = 0;  // the next try waits until then (0: none waiting)
        std::uint64_t finish_from_ms = 0;  // a lock room's EventFinish waits since then (kFinishHoldMs; 0: not yet)
        bool left = false;           // Leave: ends with the old visit, counted nowhere
    };
    // Row 335: one performer to swap for its end actor once its AS is done.
    struct Swap {
        std::string event;
        std::string_view actor_name;
        std::array<float, 3> at{};
        std::string_view as;
        std::uint64_t actor = 0;
        std::uint64_t since_ms = 0;    // its AS showed (or our plays gave up)
        std::uint64_t written_ms = 0;  // our 1 went in (0: not yet)
        const FlagSwap* line = nullptr;  // p14: a flag swap (event = the flag; actor 0 until our object is found)
        std::uint64_t look_ms = 0;       // p14: not looked for before
    };
    std::optional<CoopPuppet::Call> PlayStep(CoopPuppet::Guest& guest, Try& t, std::uint64_t main,
                                             std::uint64_t now_ms);
    void SwapStep(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t now_ms);
    std::optional<CoopPuppet::Call> Frame(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t now_ms);
    // One dead copy to count (its Dead output set, kClearReplayMs after its room's last death).
    struct Count {
        StandingDead foe;
        std::uint64_t until_ms = 0;  // 0: not begun
        int ones = 0;
        int sets = 0;
    };
    std::optional<CoopPuppet::Call> CountStep(CoopPuppet::Guest& guest, std::uint64_t main, std::uint64_t now_ms);
    void ForgetCounts();
    void End(const std::string& why, bool applied);
    static bool EventRunning(CoopPuppet::Guest& guest, std::uint64_t main);

    CoopEyeSwitch::Finder find_;
    std::mutex mutex_;
    std::deque<Try> wanted_;  // front: the one being set
    std::vector<Swap> swaps_;  // row 335: this visit's performers waiting for their swap
    std::set<std::string_view> flag_swaps_;       // p14: this visit's flags whose swap was wanted
    std::map<std::string, std::string_view> gone_;  // this scene's events whose Gones flag is on, and that flag
    std::optional<std::array<float, 3>> link_;    // p14: our Link's place (Flags)
    std::vector<std::string> notes_;
    std::string scene_;
    std::set<std::string> applied_;  // this visit
    std::set<std::string> ended_;    // this visit: tried and not set (asked again on the next visit)
    std::map<std::string, std::uint64_t> held_since_;  // this visit: a lock-only event first seen held (row 336)
    std::set<std::string> given_up_;                   // this visit: lock-only events given up (row 336)
    // fix-owner-dodongo-lizalfos-chest-0152: an enemy clear first seen held (never started again), and the ones whose
    // fallback our Link's event held back past kClearFallbackMs (said once each).
    std::map<std::string, std::uint64_t> clear_held_first_;
    std::set<std::string> clear_postponed_said_;
    // fix-lockroom-clear-0152: enemy clears whose result was asked this visit (GivenUp), and since when every enemy of
    // one has been dead in our walk.
    std::set<std::string> clear_replayed_;
    std::map<std::string, std::uint64_t> all_dead_since_;
    std::deque<Count> counts_;                         // fix-lizalfos-room-clear-guest-0152: front: being set
    std::map<std::string, std::uint64_t> counted_at_;  // this visit: the clears whose standing dead were counted
    std::uint64_t given_last_ms_ = 0;                  // GivenUp's last call (its clock stops in our Link's event)
    std::uint64_t block_ = 0;
    enum class Next { none, malloc, execute, play };
    Next next_ = Next::none;
    bool failed_ = false;  // the malloc gave nothing: nothing is set (the flags stay held)
};

}  // namespace CoopEventResult
