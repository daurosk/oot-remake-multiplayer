// SPDX-License-Identifier: GPL-3.0-or-later
//
// Issue 129 (docs/dungeon.md "Live events"): a room gimmick's event
// that another player's game played is started in ours while we are in that
// room, so its result (the Deku Tree ladder falling) happens live here too.
// On unless LICHII_COOP_LIVE_EVENTS=0 (dungeon-switches, issue 176, a player
// test): started only while our Link is near the place that asks for the
// event (Places()), so the room it moves is loaded.
//
// The game's own way, read from main (build e0f3ccfaf50065ae), as the AI
// node SeqOneShotRequestEvent (execute at 0x32db1a0) does it:
//   request = a 0x1b20-byte EventRequestArg; 0xd79f10(request) builds it;
//   its event name is a 0x80-byte buffer: pointer at +0x1a90, capacity
//   (u32) at +0x1a98; the node copies its input string there;
//   0xd7a820(manager, request), manager = [[main + 0x4c7e090]];
//   then the two string members at +0x1968 and +0x1950 get the base vtable
//   (main + 0x4974b20) and 0x20b6f0(member) frees each.
// The cave calls them in that order on the game's calc thread; the block
// comes from the game's malloc once and is kept for the run.
// No emulator code here: tested in tests/lichii/live_events_test.cpp.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/host/bounded_queue.hpp"
#include "coop_puppet.h"

namespace CoopLiveEvents {

namespace addr {
inline constexpr std::uint64_t kMalloc = 0x14c6c90;        // as coop_puppet.h
inline constexpr std::uint64_t kArgBuild = 0xd79f10;       // EventRequestArg(this)
inline constexpr std::uint64_t kRequest = 0xd7a820;        // (manager, arg)
inline constexpr std::uint64_t kManagerPtr = 0x4c7e090;    // [[main + this]] = the manager
inline constexpr std::uint64_t kStringFree = 0x20b6f0;     // (member)
inline constexpr std::uint64_t kStringVtable = 0x4974b20;  // the base vtable put back first
inline constexpr std::uint64_t kArgSize = 0x1b20;
inline constexpr std::uint64_t kArgName = 0x1a90;          // char* (inline buffer)
inline constexpr std::uint64_t kArgNameCap = 0x1a98;       // u32
inline constexpr std::uint64_t kArgMember1 = 0x1968;       // freed first, as the node does
inline constexpr std::uint64_t kArgMember2 = 0x1950;
// An event's arguments, as the game's QueryBancChangeEventRequestArg (0x29bf380) fills them for a map change: an
// array of 200-byte entries at +kArgEntries (capacity u32 at +0, count u32 at +kArgCount). Entry: +0 its type (1 a
// string pointer, 4 a bool), +8 its name's buffer, +16 that buffer's size, +152 the value. A string value is a
// pointer the request does not copy, so ours live after the arg in our own block (kArgStrings).
inline constexpr std::uint64_t kArgCapacity = 0x0;         // u32
inline constexpr std::uint64_t kArgEntries = 0x8;          // -> entries
inline constexpr std::uint64_t kArgCount = 0x10;           // u32
inline constexpr std::uint64_t kArgEntrySize = 200;
inline constexpr std::uint64_t kEntryType = 0;             // u32
inline constexpr std::uint64_t kEntryName = 8;             // char*
inline constexpr std::uint64_t kEntryNameCap = 16;         // u32
inline constexpr std::uint64_t kEntryValue = 152;
inline constexpr std::uint32_t kTypeString = 1;
inline constexpr std::uint32_t kTypeBool = 4;
inline constexpr std::uint64_t kArgStrings = kArgSize;     // our strings, in the block after the arg
inline constexpr std::uint64_t kStringsSize = 0x200;
// The event's starter actor: 0x2bc440(arg + kArgMember2, actor, 0) links it, as the game's
// OneShotEventMemberRequestEventByEventName does; the frees after the request let it go again.
inline constexpr std::uint64_t kSetLink = 0x2bc440;
// deku-sync-fix: an actor's own event request, as the room graph's ActorLogicEventRequestActor node (0xbd1670) and the
// performer AI nodes (0x2beedc, 0x2bf064) make it: 0x4aa890(performer, &name) builds the arg on its own stack, links
// the performer's actor (+kPerformerActor) as the starter, asks the manager (via 0xf61460) and, when it took it, sets
// the performer's state (+kPerformerState) to 1: the event is then that actor's own, so the flow's EventRequestActor
// is bound to it and its EventTriggerSetEventBool reaches the room graph (the 0.11 run: with the link alone A's asker
// was never bound, its lifts stayed down, and it was not deleted at the event's end as B's was). `name` is the address
// of a char* (the game passes a SafeString's buffer pointer). The performer is [[actor + 0x270] + kPerformerSlot].
inline constexpr std::uint64_t kPerformerRequest = 0x4aa890;
inline constexpr std::uint64_t kPerformerSlot = 0x88;      // as 0xbd1670 and 0x2beedc read it
inline constexpr std::uint64_t kPerformerSlotAlt = 0x90;   // as 0xc70560 reads it (the player's)
inline constexpr std::uint64_t kPerformerActor = 16;       // the performer's actor
inline constexpr std::uint64_t kPerformerState = 40;       // u32; 3: busy (0x27fe410 does not ask then)
inline constexpr std::uint64_t kEventStatePtr = 0x4e94840;  // as coop_boss_game.cpp
inline constexpr std::uint64_t kEventSession = 0x68;        // set while an event runs
inline constexpr std::uint64_t kSessionCount = 0xeb0;       // u32, as coop_boss_game.cpp
inline constexpr std::uint64_t kSessionEvents = 0xeb8;      // -> event pointers
inline constexpr std::uint64_t kSessionCurrent = 0xf18;     // u32
inline constexpr std::uint64_t kScanSession = 0x1000;       // bytes of the session searched
inline constexpr std::uint64_t kScanEvent = 0x400;          // bytes of the current event searched
inline constexpr std::uint64_t kScanInner = 0x100;          // bytes of what the event's words point to
} // namespace addr

// Where an event is asked for in its dungeon (coop_live_places.cpp, read
// from the Banc files): x, height, z of the placement.
struct Place {
    std::string_view event;
    std::string_view scene;
    float x, y, z;
    // deku-ladder: the room the place is in (its asker's room graph: the room most of the graph's placements carry;
    // tools/puppet_pack/place_rooms.py), or -1 when not known (then guessed from the nearest placement, as a
    // player's room is). The guess put 46 of the 204 places in another room (an asker high on a wall is nearer
    // another room's placements: Jabu-Jabu's room-1 switch asker guessed in room 5, it is in room 17), and the
    // decider then waited forever for our Link to be in that room.
    int room = -1;
};
std::span<const Place> Places();

// design-boss-door-entry-0142 phase 0 (docs/dungeons-boss.md "Boss doors"): each boss room's entry door, read from
// the Banc files by tools/puppet_pack/boss_doors.py (generated rows; run the tool again, do not edit). Kept apart
// from Places() on purpose: a door entry is one game's own, never a shared played event (HavePlayedEvent), so these
// events must never reach the shared decider. The door actors are Obj_<Dungeon>_SwitchShutter_* (no "Boss" in the
// name): find the door by its place, as a spirit does (CoopHvSpiritGame::BossRoomBehind).
struct BossDoor {
    std::uint8_t boss;                // CoopBoss::Rooms() index (BOSS_SCENE boss 0-7)
    std::string_view scene;           // Banc folder
    std::uint64_t door;               // the door placement's Hash (a locked one: IsChainLockDoorOpen.<door>)
    float x, y, z;                    // its Translate
    float forward_x, forward_z;       // its forward on the ground, from its Rotate
    int room;                         // its DefaultDungeonRoomIndex
    std::string_view shutter_event;   // ShutterEvent, "" none
    std::string_view normal_event;    // NomralEvent (the game's spelling), "" none
    std::string_view chain_event;     // OpenChainShutterEvent (asked while its lock is on), "" none
    std::uint64_t lock;               // its boss lock placement (CoopDungeon::LockDoorOf), 0 none
    std::string_view appear;          // the boss's appear setting, "" for a placed boss (Gohma)
    bool door_asks_appear;            // the door's own event is the appear setting (Jabu-Jabu)
    float asker_x, asker_y, asker_z;  // else: the room's EventRequestActor that asks it
};
std::span<const BossDoor> BossDoors();
// The row of a boss room (CoopBoss::Rooms() index), or null.
const BossDoor* BossDoorOf(std::uint8_t boss);

// How near our Link must be to one of the event's places for it to start
// here. The Deku Tree's slingshot room: its door and the chest ledge are
// 11 and 17 m from the ladder's asker; the compass room's asker is 20 m
// from that door, so that room's event waits until we are in it.
inline constexpr float kNearM = 18.0f;

// deku-ladder (Water Temple): an event asked from places farther apart than this in one scene is asked from more
// than one room under ONE played flag (WaterTemple_EyeSwitch_Focus, a camera shot asked by the eye in room 0 and in
// room 21; WaterTemple_DarkLink_DoorMovement, the two doors of the Dark Link room). The flag is shared as the game
// keeps it (one flag), but the decider never starts such an event here: which room's eye or door played it is not
// known, and starting it near ours plays the other room's camera or door in the wrong room. Each room's own state
// has its own flags (WaterTemple_Room00_ShootSwitchOnce, WaterTemple_Room21_OpenShutterBySwitch), shared as usual.
// With both places' rooms known (Place::room) their rooms decide instead; the distance is for a place of room -1.
inline constexpr float kOneRoomM = 20.0f;  // same-room pairs: 13.8 m (GTG room 10), 11.2 m (Spirit room 19)
bool SpansRooms(std::string_view event, std::string_view scene);

// The actors that ask a room's gimmick event (the Banc placements of Places() are these): the room graph's
// ActorLogicEventRequestActor / ActorLogicEventProxyRequestActor. An actor stands where it is placed, so it is
// within kAskerNearM of the place (the table rounds to 0.1 m).
inline constexpr std::string_view kAskerNames[] = {"EventRequestActor", "EventProxyRequestActor"};
inline constexpr float kAskerNearM = 1.0f;

// The present actor whose name is one of `names` nearest `at` (x, height, z), within `max_m`; 0 none. Walks the
// game's actor list (CoopFairy::WalkActors); the actor's place at CoopPuppet::addr::kActorPosition. The calc thread
// (or a test).
std::uint64_t NearestActor(CoopPuppet::Guest& guest, std::uint64_t main, std::span<const std::string_view> names,
                           const std::array<float, 3>& at, float max_m);

// The dungeon room a place of the scene is in, if known (coop_rooms.h).
using RoomOf = std::function<std::optional<int>(const std::array<float, 3>&)>;

// Which held gimmick events to start here, and when. Pure.
class Decider {
public:
    // Events allowed: empty means every gimmick event that has a place (the
    // default); a named event with no place starts anywhere in its scene.
    explicit Decider(std::set<std::string> allowed = {}) : allowed_(std::move(allowed)) {}

    // Once a frame: the events (names without "HavePlayedEvent.") another
    // player played that our game holds back now, our scene, whether an
    // event runs here, and our Link's position (x, height, z) if read.
    // Returns the one to start now, if any: never while an event runs, only
    // near one of its places in our scene, each at most once per visit of
    // the scene. `room_of` (if given): a place near our Link but known to be
    // in another room than Link does not count (18 m reaches through walls,
    // and an event started for a room that is not loaded here shows a black
    // picture until it ends); it waits until we are in that room.
    std::optional<std::string> Next(const std::vector<std::string>& held, const std::string& scene,
                                    bool event_running,
                                    std::optional<std::array<float, 3>> link = std::nullopt,
                                    const RoomOf* room_of = nullptr);

    // deku-dungeon-2 (DUNGEON_EVENT): another player's game started `name` in
    // `scene` just now. If it is our scene and not asked yet this visit, Next
    // offers it as if its played flag were held here (the same near-place and
    // once-a-visit rules), before that flag comes at the end of their event.
    void Started(const std::string& name, const std::string& scene);
    // Our own game started `name` in `scene` (StartWatch): never asked here
    // again this visit, also when its flag or another player's start comes later.
    void Ours(const std::string& name, const std::string& scene);
    // fix-owner-deku-blocks-resync-0152: our game is on the title or loads a save: the visit ends (its room loads
    // again), so the next Next or Started starts a new one, also in the same scene: each held event is asked again.
    void Leave() { scene_.clear(); }

private:
    void Visit(const std::string& scene);
    std::set<std::string> allowed_;
    std::string scene_;
    std::set<std::string> asked_;  // this visit of scene_
    std::set<std::string> early_;  // Started, not asked yet (this visit)
};

// deku-dungeon-2: which gimmick event our own game just started, read from the
// game's event session ([[main + kEventStatePtr] + kEventSession]; its event
// list at +kSessionEvents, count +kSessionCount, current +kSessionCurrent, as
// coop_boss_game.cpp reads them). Where the running event keeps its name is
// not known, so the current event (kScanEvent bytes) and the session
// (kScanSession) are searched for one of `names`: as a whole C string in them,
// or as the string one of their words points to; then the same one step
// further from the event's words (kScanInner bytes each). Pure over `read`.
using Reader = bool (*)(void* context, std::uint64_t address, void* out, std::size_t size);
std::optional<std::string> FindRunningEvent(Reader read, void* context, std::uint64_t main,
                                            const std::vector<std::string_view>& names);
// The gimmick events with a place in `scene` (Places()), each once.
std::vector<std::string_view> EventsIn(std::string_view scene);

// Once a frame: when an event starts, look for its name (FindRunningEvent) on
// its 1st, 2nd, 4th, 8th and 16th frame (kTries searches: every event in a
// dungeon starts one, doors too, so not every frame); at most one name per event.
class StartWatch {
public:
    static constexpr int kTries = 5;
    // `find` is called only on those frames of a running event, until a name is found.
    template <typename Find>
    std::optional<std::string> Frame(bool running, Find&& find) {
        if (!running) {
            frame_ = 0;
            done_ = false;
            return std::nullopt;
        }
        const int f = frame_++;
        if (done_ || f >= (1 << (kTries - 1)) || (f != 0 && (f & (f + 1)) != 0)) {
            return std::nullopt;  // tries on frames 0, 1, 3, 7, 15 (counted from 0)
        }
        std::optional<std::string> name = find();
        done_ = name.has_value();
        return name;
    }

private:
    int frame_ = 0;
    bool done_ = false;
};

// LICHII_COOP_LIVE_EVENT_NAMES: "a,b,c" (spaces trimmed, empty parts
// dropped), or exactly "all" for every held gimmick event (an empty set,
// as Decider takes it). Nothing when the text names no event (" , "): then
// no live events at all.
std::optional<std::set<std::string>> ParseNames(std::string_view text);

// The cave side: starts the asked events, one at a time. Pure over Guest.
class Requester {
public:
    // `scene`: where it was decided (empty: any); `at_us` when; `max_age_us`
    // how long it may wait for a free moment (0: no limit). See Expire.
    // `room`: cutscene-bleed (#251) the dungeon room our Link was in when it was decided (the decider's and the joiner's
    // "same room" check), if known; it is not asked while our Link is clearly in another room (see Expire).
    void Want(std::string name, std::string scene = {}, std::uint64_t at_us = 0, std::uint64_t max_age_us = 0,
              std::optional<int> room = std::nullopt);
    // One argument of an event: a string (text) or a bool.
    struct Arg {
        std::string name;
        std::optional<std::string> text;  // a string argument; none: a bool
        bool flag = false;
    };
    // As Want, for an event that takes arguments and a starter actor (0: none): the game's map change is the
    // event Dm_SY_BancChangeGo with NextBanc, NextStartPos, BootEventName and IsCheckAir, started by Link
    // (coop_teleport_game.cpp). The arguments are written into the request after the game built it.
    // `again`: the game's own request, refused before and asked again as it was (HeldAsks). A room's asker (kAskerNames)
    // asks through its own performer, as its room graph does; its starter gone: not asked (by name alone the flow may
    // wait for it for ever).
    void WantWith(std::string name, std::vector<Arg> args, std::uint64_t starter, bool again = false);
    // design-boss-door-entry-0142: a boss door's own event for our game alone, with `starter` linked (our Link or
    // the door): asked even when HavePlayedEvent.<name> is set (that flag may be another game's, through the shared
    // flags; a door entry is per player and never the shared played-event path). Bound to its scene and dropped after
    // `max_age_us` (Expire), so an ask its door entry gave up on is never asked later elsewhere with a stale starter.
    void WantOwn(std::string name, std::string scene, std::uint64_t at_us, std::uint64_t max_age_us,
                 std::uint64_t starter);
    // fix-ganon-p2-starter-0144 P1: an event whose flow finds its anchor through its STARTER's links (Ganon's
    // GetMasterSword: #66 EventDmLocatorWarpToStarterLinkAnchor, IsWaitEnd, linked by Enemy_DungeonBoss_Ganon in the
    // stage files): asked by name alone it waits there for ever and the screen stays black. Asked here through the
    // performer of our own actor named `body` (kPerformerRequest, as the boss's own StartEvent does), found when it is
    // picked, in the same Step as the call: present and named `body`, else NOT asked (by name alone is that black),
    // one note. Its performer busy (state 3): kept, tried again each Step (one note), until `max_age_us` (Expire).
    // Asked exactly once: no build, no link, no by-name fallback.
    void WantByBody(std::string name, std::string scene, std::uint64_t at_us, std::uint64_t max_age_us,
                    std::string body);
    // design-ruto-meeting-under-way-0153: a story scene our game was held back from (coop_scene_hold.h), asked through
    // the performer of the EventRequestActor within kAskerNearM of `place`, as WantByBody: its flow warps the player to an
    // anchor it finds through the starter's links, so never by name alone. None there: not asked. Unlike WantByBody's it
    // is dropped by Expire's `played` (the hook answers for these names with the flag that ends the scene's areas).
    void WantByAsker(std::string name, std::string scene, std::uint64_t at_us, std::uint64_t max_age_us,
                     std::array<float, 3> place);
    // deku-switches-b (0.10.1 playtest, Deku Tree): a room gimmick event started by our room's own asker. The room
    // graph acts on the asker's outputs, not on the event: the compass room's lifts rise from
    // `EventRequestActor.EventBool` (IsOn <- OR(EventBool, flag AND plate)), the slingshot ladder falls from it, the web
    // room's torch burns from it, and the event sets that bool only on the actor that asked it
    // (EventTriggerSetEventBool on its `EventRequestActor` member). Asked by name alone, the event plays its camera
    // and nothing in the room moves. So when the event is asked, the asker (an actor named in kAskerNames, within
    // kAskerNearM of one of the event's places in `scene`, Places()) is linked as its starter, as the game's own
    // member request does (kSetLink). None found: not asked at all (dungeon-sync-b), and a note says so: a start
    // by name only plays the camera, and it can keep the event system busy when the room needs it.
    // deku-platforms-b21 (proven for the Deku Tree compass room): linked or asked through the asker's performer, the
    // event STILL plays its camera only. The asker's own AI (AI/EventRequestActor.root.ainb) writes EventBool,
    // EventBoolEX1 and EventFinish 0 every tick until its own EventRequestTrigger rises, so the flow's
    // EventTriggerSetEventBool does not reach the room graph: the lifts never go on and the asker is not deleted.
    // Held gimmick events no longer come here (row 98(2), coop_event_result.h); the eye switch's fallbacks still do.
    void WantFromRoom(std::string name, std::string scene, std::optional<int> room = std::nullopt);
    // review-p11-interactions: one requester takes gimmick and story events,
    // and an event waits while another runs. Once a frame, under the same
    // lock as Step: drops each name still waiting (not one being asked now)
    // that was decided in another scene than `scene` (empty: not known, kept),
    // that is older than its max age, or that `played(name)` says our game has
    // played already (HavePlayedEvent.<name>).
    //
    // cutscene-bleed (#251, #197): every "may it start here" rule (the decider's room and near-place check, the
    // joiner's same-room check, "no event runs") is checked when a start is decided, but it is asked later, at the
    // first frame no event runs. A door is an event: a start that waited behind the door we walked through was asked
    // the moment the door's event ended, with our Link already in the next room, so the event played for a room that
    // is not loaded here (its actors absent), never ended, and held our Link and our room (its enemies did not come
    // out). So a start decided in a room (Wanted::room) WAITS while `away(room)` says our Link is in another room, and
    // is asked once our Link is back in it (review-0116-c item 1: dropping it lost it for the visit, as the decider
    // and the joiner start each event once per visit). `away` keeps CoopRooms::kMargin slack (no flicker in a door).
    // Scene, age and played rules are unchanged: a held start still goes when we leave the scene, when it gets too
    // old (story joins: kJoinUs) or once our game has it played.
    template <typename Played>
    void Expire(const std::string& scene, std::uint64_t now_us, Played&& played) {
        Expire(scene, now_us, std::forward<Played>(played), [](int) { return false; });
    }
    template <typename Played, typename Away>
    void Expire(const std::string& scene, std::uint64_t now_us, Played&& played, Away&& away) {
        for (auto it = wanted_.begin(); it != wanted_.end();) {
            const char* why = nullptr;
            if (!scene.empty() && !it->scene.empty() && it->scene != scene) {
                why = "we left its scene";
            } else if (it->max_age_us != 0 && now_us >= it->at_us + it->max_age_us) {
                why = "it waited too long behind another event";
            } else if (!it->own && played(it->name)) {
                why = "our game has it played already";
            }
            if (why == nullptr) {
                const bool held = it->room.has_value() && away(*it->room);
                if (held != it->held) {
                    notes_.push_back("live event " + it->name +
                                     (held ? " waits: our Link is in another room than the one it was decided in "
                                             "(asked once our Link is back there)"
                                           : " may be asked again: our Link is back in the room it was decided in"));
                    it->held = held;
                }
                ++it;
                continue;
            }
            notes_.push_back("live event " + it->name + " dropped before it was asked (" + why + ")");
            it = wanted_.erase(it);
        }
    }
    std::size_t Waiting() const { return wanted_.size(); }
    // Drops the events still waiting (not the one being asked now: its
    // calls finish and free the block as usual).
    void Clear() { wanted_.clear(); }
    // cutscene-bleed (#197): while `on` (our /teleport trip under way: travelling, settling, asking again) no waiting
    // start is asked (an event asked then would take the game's event system from the map change, or play in the
    // scene we arrive in). They are kept: on arrival Expire drops those of the scene we left and holds those of
    // another room; one of our room is asked as usual (review-0116-c item 1: a same-scene trip must not lose them for
    // the visit). The one being asked now finishes its calls.
    void Pause(bool on) {
        if (on != paused_) {
            notes_.push_back(on ? "live events paused: our teleport is under way"
                                : "live events resume: teleport done");
            paused_ = on;
        }
    }
    // CoopSvc::Caller's contract: asked once a frame with after_call false,
    // then again after each call it returned, with the call's x0.
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t main);
    // Log lines since the last call.
    std::vector<std::string> TakeNotes();
    std::uint64_t Block() const { return block_; }
    // G1: called with the event's name on the calc thread when the game took one of our asks
    // (the hook logs it). Not set: no call (the teleport's own trip).
    void OnTaken(std::function<void(const std::string&)> taken) { on_taken_ = std::move(taken); }


private:
    enum class Next { none, malloc, build, link, request, free1, free2, own_request };
    // deku-sync-fix: the asker's performer (its actor at +kPerformerActor), 0 when it has none we can trust.
    static std::uint64_t PerformerOf(CoopPuppet::Guest& guest, std::uint64_t actor);
    // The current event's arguments into the built request; false when one does not fit.
    bool WriteArgs(CoopPuppet::Guest& guest);
    // The request call itself (after the build, and the starter's link if any); the frees when there is no manager.
    std::optional<CoopPuppet::Call> Ask(CoopPuppet::Guest& guest, std::uint64_t main);
    // The two string members' frees, as the node does them; every path after
    // a build goes through them, so the reused block is never built over
    // live members.
    std::optional<CoopPuppet::Call> FreeFirst(CoopPuppet::Guest& guest, std::uint64_t main);
    static bool EventRunning(CoopPuppet::Guest& guest, std::uint64_t main);
    struct Wanted {
        std::string name;
        std::string scene;
        std::uint64_t at_us = 0;
        std::uint64_t max_age_us = 0;
        std::vector<Arg> args;
        std::uint64_t starter = 0;
        bool room_asker = false;  // WantFromRoom: the starter is found when it is asked
        std::optional<int> room;  // cutscene-bleed: our Link's room when it was decided, if known
        bool held = false;        // cutscene-bleed: our Link is in another room now (Expire): not asked yet
        bool own = false;         // WantOwn, WantByBody: never dropped as played
        std::string body = {};    // WantByBody: asked through this actor's performer only
        bool again = false;       // WantWith: the game's own request once more, only by its starter as it was
        bool busy_noted = false;  // WantByBody: its performer's busy note given
        std::optional<std::array<float, 3>> asker_at = std::nullopt;  // WantByAsker: `body` is the one placed there
    };
    bool paused_ = false;  // cutscene-bleed (#197): our teleport is under way (Pause)
    bool current_room_asker_ = false;  // current_starter_ is a room asker: checked again just before the link
    // WantFromRoom's asker for `name` in `scene`, read on the calc thread when the event is asked; 0 none.
    static std::uint64_t FindAsker(CoopPuppet::Guest& guest, std::uint64_t main, const std::string& name,
                                   const std::string& scene, std::string& where);
    std::deque<Wanted> wanted_;
    std::string current_;
    std::vector<Arg> current_args_;
    std::uint64_t current_starter_ = 0;
    std::string current_body_;  // fix-ganon-p2-starter-0144: current_ asked through this body's performer
    std::uint64_t block_ = 0;
    Next next_ = Next::none;  // the call made last, whose return comes next
    bool malloc_failed_ = false;
    std::vector<std::string> notes_;
    std::function<void(const std::string&)> on_taken_;
};

// The game's own event requests, on Hookshot (docs/hookshot.md "World hooks", HOS_COOP_WRAP_EVENT_REQUEST): every
// event the game asks for goes through main + kRequest (manager, arg), with the event's name in the arg (kArgName)
// and x0 not 0 when the manager took it. The wrap hands each to Push on the game's thread; the hook's frame reads
// them. So which event our game started is known at the request, by name, with no search of the event session.
struct GameRequest {
    char name[0x80] = {};  // 0-terminated (the arg's buffer is 0x80 bytes)
    bool taken = false;    // the manager took the request
};

class GameRequests {
public:
    static constexpr std::size_t kKept = 64;  // the newest requests a reader can still get

    // Any thread (the game's): no lock, nothing allocated.
    void Push(std::string_view name, bool taken) {
        GameRequest r;
        const std::size_t n = (std::min)(name.size(), sizeof r.name - 1);
        std::memcpy(r.name, name.data(), n);
        r.taken = taken;
        seen_.fetch_add(1, std::memory_order_relaxed);
        // Full (no reader took any for a while: flags not shared, a long load): the oldest goes, so the ring always
        // holds the newest and never stays full.
        while (!ring_.push(r)) {
            GameRequest oldest;
            if (ring_.pop(oldest)) {
                dropped_.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }
    // True once any request came: the wrap is in this hookshot.exe and runs.
    bool Live() const {
        return seen_.load(std::memory_order_relaxed) != 0;
    }
    std::uint64_t Seen() const {
        return seen_.load(std::memory_order_relaxed);
    }
    // Requests that left the ring unread (it was full).
    std::uint64_t Dropped() const {
        return dropped_.load(std::memory_order_relaxed);
    }
    // One thread (the hook's frame). The requests after `cursor` (0 at first), oldest first; `cursor` moves past
    // them. Each reader keeps its own cursor, so two readers both get every request (of the newest kKept).
    std::vector<GameRequest> Since(std::uint64_t& cursor) {
        GameRequest r;
        while (ring_.pop(r)) {
            kept_.push_back(r);
            ++last_;
            if (kept_.size() > kKept) {
                kept_.pop_front();
            }
        }
        std::vector<GameRequest> out;
        const std::uint64_t first = last_ - kept_.size();  // the number before kept_.front()
        for (std::uint64_t n = (std::max)(cursor, first); n < last_; ++n) {
            out.push_back(kept_[static_cast<std::size_t>(n - first)]);
        }
        cursor = last_;
        return out;
    }

private:
    coop::host::BoundedQueue<GameRequest, 64> ring_;
    std::atomic<std::uint64_t> seen_{0}, dropped_{0};
    std::deque<GameRequest> kept_;  // the reader's side
    std::uint64_t last_ = 0;        // requests taken out of the ring so far
};

inline GameRequests& TheGameRequests() {
    static GameRequests requests;
    return requests;
}

// The first of `requests` the manager took that is one of `names`.
inline std::optional<std::string> RequestedOf(const std::vector<GameRequest>& requests,
                                              const std::vector<std::string_view>& names) {
    for (const GameRequest& r : requests) {
        if (!r.taken) {
            continue;
        }
        const std::string_view name(r.name);
        for (const std::string_view n : names) {
            if (n == name) {
                return std::string(name);
            }
        }
    }
    return std::nullopt;
}

// Whether the manager took a request for an event that is NOT one of `names` (a pickup's or a talk's event): then
// the event running now is that one, and a story name the search finds in the session is a leftover of another
// (intro-ocarina: a rupee's event in Kokiri Forest found Saria's gift Dm_Kokiri_0150 and sent it).
inline bool RequestedOtherOf(const std::vector<GameRequest>& requests, const std::vector<std::string_view>& names) {
    for (const GameRequest& r : requests) {
        if (!r.taken) {
            continue;
        }
        const std::string_view name(r.name);
        if (std::find(names.begin(), names.end(), name) == names.end()) {
            return true;
        }
    }
    return false;
}

// Which of `names` our game just started, once per start: by the game's own request when the wrap is there
// (`requested`: RequestedOf this frame's requests), else by StartWatch's search of the running event.
// With the wrap, the search gives a name only when this game's request named it in this scene (since the last
// Scene change or Reset: a save load, the title) and that start has not been given yet: a request the manager took
// whose event ran later than kForgetFrames. Any other name the search finds is a leftover in the event session
// (deku-sync-fix: after a reload the session still held the event of the previous load, FallingLadder, PlatformUp,
// CandleAndSpiderWeb, and a door's event "found" it and sent it): counted (ScanOnly), never given. When the request
// named another event (`other`: RequestedOtherOf), nothing of ours is given until that event is over (Refused).
// Without the wrap (the emulator) the search is the only way and gives what it finds.
class StartSource {
public:
    static constexpr int kForgetFrames = 1800;  // a request whose event never ran waits in pending_ after this
    static constexpr int kPendingFrames = 1800;  // ... for at most this long more, then it is dropped
    static constexpr int kTitleFrames = 90;      // no scene this long: the title (as OneWayKeeper)

    template <typename Find>
    std::optional<std::string> Frame(std::optional<std::string> requested, bool wrap_live, bool running, Find&& find) {
        return Frame(std::move(requested), false, wrap_live, running, std::forward<Find>(find));
    }
    template <typename Find>
    std::optional<std::string> Frame(std::optional<std::string> requested, bool other, bool wrap_live, bool running,
                                     Find&& find) {
        for (auto it = pending_.begin(); it != pending_.end();) {
            it = ++it->second > kPendingFrames ? pending_.erase(it) : std::next(it);  // too old: not ours any more
        }
        if (!by_request_.empty() || other_) {
            ran_ = ran_ || running;
            if (ran_ && !running) {
                by_request_.clear();  // its event is over
                other_ = false;
            } else if (++frames_ > kForgetFrames) {
                if (!by_request_.empty() && !ran_) {
                    pending_[by_request_] = 0;  // asked, never ran yet: the search may still give it, for a while
                }
                by_request_.clear();
                other_ = false;
            }
        }
        std::optional<std::string> found = watch_.Frame(running, std::forward<Find>(find));
        if (requested) {
            pending_.erase(*requested);
            by_request_ = *requested;
            other_ = false;
            ran_ = running;
            frames_ = 0;
            return requested;
        }
        if (other && wrap_live) {
            by_request_.clear();
            other_ = true;
            ran_ = running;
            frames_ = 0;
        }
        if (found && *found == by_request_) {
            return std::nullopt;  // the request said so already
        }
        if (found && other_) {
            ++refused_;
            return std::nullopt;  // another event runs: the name is a leftover in the session
        }
        if (found && wrap_live) {
            if (pending_.erase(*found) != 0) {
                return found;  // our request named it in this scene; its event ran late
            }
            ++scan_only_;
            return std::nullopt;  // no request of this game named it here: a leftover, not sent
        }
        return found;
    }
    // A new scene (the title is ""): the requests of the old one are forgotten.
    void Scene(std::string_view scene) {
        if (scene != scene_) {
            scene_ = std::string(scene);
            Reset();
        }
    }
    // Once a frame: whether a scene is loaded. None for kTitleFrames (the title) forgets everything once, as a
    // save load does; true on that frame.
    bool NoScene(bool scene_loaded) {
        if (scene_loaded) {
            no_scene_ = 0;
            return false;
        }
        if (++no_scene_ != kTitleFrames) {
            return false;
        }
        Reset();
        scene_.clear();
        return true;
    }
    // A save load, the title or a new co-op session (welcomed, reconnected): nothing asked before counts.
    void Reset() {
        by_request_.clear();
        pending_.clear();
        other_ = false;
        ran_ = false;
        frames_ = 0;
    }
    // Starts the search found that no request had named in this scene, while the wrap was there: not given.
    std::uint64_t ScanOnly() const {
        return scan_only_;
    }
    // Names the search found while the game's request had named another event: not given.
    std::uint64_t Refused() const {
        return refused_;
    }

private:
    StartWatch watch_;
    std::string scene_;
    std::string by_request_;          // the start the request named, until its event is over
    std::map<std::string, int> pending_;  // asked in this scene, its event not seen running in kForgetFrames: age
    int no_scene_ = 0;
    bool other_ = false;              // the request named an event not in the list, until its event is over
    bool ran_ = false;
    int frames_ = 0;
    std::uint64_t scan_only_ = 0;
    std::uint64_t refused_ = 0;
};

} // namespace CoopLiveEvents
