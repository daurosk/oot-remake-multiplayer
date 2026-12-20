// SPDX-License-Identifier: GPL-3.0-or-later
//
// Fairies: each puppet (coop_puppet.h) gets a Navi that hovers by its
// shoulder and trails it (docs/puppet.md, Fairy).
//
// The fairy is an actor made the same way as the puppet: a second
// CoopPuppet::Director, registered with the svc cave as caller 20
// (CoopSvc::AddCaller), so it runs after the puppets each frame. Its targets
// come from a second CoopPuppet::Planner fed the same inputs as the puppet's,
// so each fairy follows exactly the puppet the player sees, the debug puppet
// included. The game's own Navi AI is not used: the director writes the
// fairy's pose every game frame, like the puppet's.
//
// Row 316: each fairy is where her player's own Navi is in their game. That
// game sends NAVI_SAMPLE (NaviSender: its Npc_Navi's place and turn in its
// Link's own frame, and whether she is out); the others put the fairy at the
// puppet plus that offset, turned with the puppet (NaviSamples, Follower). A
// player with no fresh sample (an older build or server) gets the shoulder
// place below, as before.
//
// Follower, NaviSender and NaviSamples are plain logic and are tested on
// their own; Publish and ShareNavi are the emulator glue (built only with
// LICHII_COOP).
#pragma once

#include <cstdint>
#include <functional>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop/protocol/messages/player.hpp"
#include "coop_puppet.h"
#include "coop_caller_orders.h"
#include "coop_navi_state.h"
#include "coop_rooms.h"

namespace coop::host {
class Session;
}
namespace coop::net {
struct Event;
}
namespace Core {
class System;
}

namespace CoopFairy {

using CoopPuppet::Vec3;

struct Settings {
    // Dm_Npc_Navi: the cutscene Navi. Its own model and glow, a simple actor
    // logic, no NPC name of its own (Npc_Navi is the player's partner, with an
    // AI that follows the player and a name the game looks up).
    std::string actor = "Dm_Npc_Navi";
    // Where it hovers, in the puppet's own frame (x right, y up, z forward),
    // in game units (about metres): by the right shoulder, a little behind.
    Vec3 offset{0.35f, 1.05f, -0.25f};
    // An adult puppet (actor name ending in _Adult) is taller: the offset is
    // scaled by this, so the fairy stays by its shoulder.
    float adult_scale = 1.45f;
    float bob = 0.06f;          // up and down, units
    float bob_hz = 0.7f;
    float circle = 0.08f;       // a small loop in the horizontal plane, units
    float circle_hz = 0.35f;
    float follow_rate = 5.0f;   // 1/s: how fast it closes on where it should be
    float snap = 4.0f;          // farther than this (units) it jumps there
    // Issue 145: in a dungeon, a fairy is parked while her player is in
    // another room than ours (coop_rooms.h), unless the two Links are within
    // room_near units (a doorway, or a room guessed wrong). Off: false.
    bool rooms = true;
    float room_near = 8.0f;
    // Row 395: her player's body made again (a stand-in swapped) keeps her out this long after its last live frame.
    std::uint64_t remake_hold_ms = 1000;
    // A call (/here, CoopEmote::Def::heard): the caller's Navi flies up over
    // their head and bobs there quickly for call_ms, as the game's own Navi
    // hovers over what she points at. That is the ping's marker: the game's
    // own fairy, nothing drawn. Offset in the puppet's frame, scaled for an
    // adult as `offset` is.
    Vec3 call_offset{0.0f, 2.1f, 0.1f};
    float call_bob = 0.14f;
    float call_bob_hz = 2.2f;
    std::uint64_t call_ms = 5000;
    // Row 316: the puppet pack's copies of `actor` (look_items Dm_Npc_Navi, `<actor>_Look<k>`: textures of their
    // own). Your own Navi's colours are painted on the game's Navi textures, which the game's Dm_Npc_Navi shares, so
    // with copies every fairy wears one (FairyActorFor): her player's painted copy (copy_of: CoopLookShare::CopyOf),
    // else the neutral copy (the game's colours). look_copies 0 (an older pack, LICHII_COOP_LOOK_ITEMS=0, the
    // emulator's pack without them): `actor` as it is.
    std::size_t look_copies = 0;
    std::size_t look_neutral = 0;   // (LookItems::neutral; 0 none)
    std::function<std::optional<std::size_t>(std::uint8_t number)> copy_of;
    // fix-fairy-no-pack-0142: true once the game is known not to make the copies here (CoopPuppet::Director::
    // LookCopiesOff: it kept refusing them, none ever made): every fairy is `actor` itself, the game's own, from then.
    std::function<bool()> copies_off;
};

// Row 316: the actor player `number`'s fairy is made as (Settings::look_copies), given their worn copy `copy`.
std::string FairyActorFor(const Settings& settings, std::optional<std::size_t> copy);

// The svc cave's order for the fairy director (puppets first, CoopSpawn 10).
inline constexpr int kCallerOrder = CoopCallerOrders::kFairy;

// Row 316, our side: our own Navi (the game's Npc_Navi) as read this frame.
struct NaviSeen {
    bool present = false;  // on the actor list and present (state 4): she is out
    Vec3 position{};
    CoopPuppet::Mat3 rotation{1, 0, 0, 0, 1, 0, 0, 0, 1};
};

// What to send of her (NAVI_SAMPLE): about 30 a second while she or our Link
// moves, about 7 while both are still, and the same while she is not out (so
// the others' fallback, after NaviSamples::kStaleMs, never shows a fairy we
// do not have). A change of out/not out is sent at once.
class NaviSender {
public:
    static constexpr std::uint64_t kEveryMs = 33;
    static constexpr std::uint64_t kStillEveryMs = 150;
    static constexpr float kStillM = 0.01f;
    // build-sync-net-lanes-0144 P3: the rate falls with the nearest other player in our place (EveryMs). Up to kNearM
    // the rates above; up to kMidM at most every kMidEveryMs; up to kFarM every kStillEveryMs; past it, or with nobody
    // here, every kFarEveryMs (under NaviSamples::kStaleMs, so a copy never falls back to its guess).
    static constexpr float kNearM = 8.0f;
    static constexpr float kMidM = 20.0f;
    static constexpr float kFarM = 40.0f;
    static constexpr std::uint64_t kMidEveryMs = 66;
    static constexpr std::uint64_t kFarEveryMs = 400;
    static std::uint64_t EveryMs(bool moved, std::optional<float> nearest_m);

    // `link_rotation` unset: identity. Our Link's place unread: nothing sent
    // (her place would be a guess). Returns the message to send now, if any.
    // `nearest_m`: the nearest other player in our place, metres (none: nobody here); 0, the default: the full rate.
    std::optional<coop::protocol::NaviSample> Tick(const NaviSeen& navi,
                                                   const std::optional<Vec3>& link_position,
                                                   const std::optional<CoopPuppet::Quat>& link_rotation,
                                                   std::uint64_t now_ms, std::optional<float> nearest_m = 0.0f);
    void Reset() { *this = NaviSender{}; }

private:
    bool sent_ = false;
    std::uint64_t last_ms_ = 0;
    coop::protocol::NaviSample last_{};
    Vec3 link_at_{};
};

// build-sync-net-lanes-0144 P3: the nearest other player's copy in our place (its target, number not 0) from our Link,
// metres; none when nobody is here or our place is unread. Follower::Follow keeps it (SetNearestOther) for ShareNavi.
std::optional<float> NearestOther(const std::vector<CoopPuppet::Target>& targets, const std::optional<Vec3>& local);
void SetNearestOther(std::optional<float> metres);
std::optional<float> NearestOtherM();

// Theirs: the last NAVI_SAMPLE of each player. Receive and Forget on the
// network thread, Fresh on the present thread.
class NaviSamples {
public:
    // Older than this, a player's sample is not used (the samples channel is
    // unreliable, and a player whose build sends none must still get a fairy).
    static constexpr std::uint64_t kStaleMs = 600;

    // puppet-smooth-405-2 (owner rc7 field run: B 'fairy ... P1 target jump 1.0-3.7 m', 111 in one session): her
    // offset is in her Link's frame as it was when sent, but it was put on the puppet's turn as SHOWN, a show delay
    // (CoopShowDelay, 100 ms and up) older, and only the newest sample was kept: each quick turn of their Link swung
    // her round the puppet by up to twice her distance, once when the sample came and back when the puppet turned.
    // The samples are kept by arrival for kKeepMs, and Fresh gives each player's offset as of `now_ms - delay`
    // (that player's show delay, the puppet's own lateness), between the two samples around it.
    static constexpr std::uint64_t kKeepMs = 1000;
    static constexpr std::size_t kKeepMax = 64;  // 30 a second for kKeepMs, and room
    using DelayMs = std::function<std::uint64_t(std::uint8_t)>;

    void Receive(const coop::protocol::NaviSample& m, std::uint64_t now_ms);
    void Forget(std::uint8_t number);
    // No `delay`: the newest sample (as before).
    std::map<std::uint8_t, coop::protocol::NaviSample> Fresh(std::uint64_t now_ms, const DelayMs& delay = {}) const;

private:
    struct Kept {
        coop::protocol::NaviSample m;
        std::uint64_t ms = 0;
    };
    mutable std::mutex mutex_;
    std::map<std::uint8_t, std::deque<Kept>> kept_;  // guarded; by arrival, oldest first
};

// Turns the puppets' targets into fairy targets. The present thread only.
class Follower {
public:
    using Log = std::function<void(const std::string&)>;
    // `rooms`: the dungeon room table (coop_rooms.txt from the puppet pack);
    // empty: no room rule. `log`: one line when a fairy is parked or shown
    // again for the room rule, naming both rooms.
    explicit Follower(Settings settings = {}, CoopRooms::Table rooms = {}, Log log = {})
        : settings_(std::move(settings)), rooms_(std::move(rooms)), log_(std::move(log)) {}

    // `puppets` is what the puppet planner gives for this frame. Returns the
    // same input with each target a fairy beside its puppet (same numbers).
    // `live`: CoopPuppet::LivePuppets(), bit n while puppet n's actor is live
    // and not parked; a fairy whose puppet is not (still being made, refused,
    // gone) is parked under the floor (issue 145).
    // `local`: our Link's position; with it, a fairy whose player is in
    // another room of our dungeon is parked too (Settings::rooms).
    // `navis` (row 316): each player's fresh NAVI_SAMPLE (NaviSamples::Fresh).
    // A player in it gets her place and turn from their game, at the puppet
    // (no bob, circle or adult scale: their game's Navi already sits by an
    // adult's shoulder), and is parked while their Navi is not out. A player
    // not in it gets Goal below (one log line each time that changes).
    // `on_player` (design-navi-target phase 2): each player whose Navi is locked on a player (fresh NAVI_STATE with a
    // target): her place over that player's body as shown here (CoopNaviState::Place), or nothing when that body has
    // no place here (then her NAVI_SAMPLE place, as before; one log line each time that changes). A place given puts
    // her there, closing at follow_rate (a jump over `snap`), turned as her sample says; a call still comes first.
    using OnPlayer = std::map<std::uint8_t, std::pair<std::uint8_t, std::optional<Vec3>>>;  // player -> target, place
    CoopPuppet::Input Follow(const CoopPuppet::Input& puppets, std::uint64_t now_ms,
                             std::uint32_t live = ~0u,
                             const std::optional<Vec3>& local = std::nullopt,
                             const std::map<std::uint8_t, coop::protocol::NaviSample>& navis = {},
                             const OnPlayer& on_player = {});

    // carry-fable (owner rc14, game-out-A 12165-12202: P2's Navi copy jumped 18-27 m at every lift and at its end):
    // while our Link holds a player's copy, the director leaves that copy to the game (in our Link's hands), and the
    // planner's target for it (their own game's place of their Link) is not where it is drawn. `held_place(n)`: the
    // place the game has player n's copy while our Link holds it (nothing: not held); her fairy is put beside THAT.
    using HeldPlace = std::function<std::optional<Vec3>(std::uint8_t number)>;
    void SetHeldPlace(HeldPlace held_place) { held_place_ = std::move(held_place); }
    // Row 482 (owner 0140b: a held player's Navi very choppy): `held(n)` true while player n is carried by anyone
    // (the lift's carried mask, a third player's carry included, or our Link's hold). While held, and for
    // kAfterHeldMs after, her place is neither their game's (NAVI_SAMPLE: their Navi chases a Link moved in network
    // steps) nor over a player (NAVI_STATE: their game auto-targets the carrier and flips) but Goal, our own shoulder
    // offset, beside the copy as shown (the held place when our Link holds it), eased at follow_rate. A held place
    // lost for a moment is kept kHeldKeepMs while still held, so she never drops to the far planner place.
    using Held = std::function<bool(std::uint8_t number)>;
    void SetHeld(Held held) { held_ = std::move(held); }
    static constexpr std::uint64_t kHeldKeepMs = 500;
    static constexpr std::uint64_t kAfterHeldMs = 500;

    const Settings& settings() const { return settings_; }

    // Player `number` called (CoopEmote::TakeCalls) at `now_ms`: their fairy
    // hovers over their head until now_ms + call_ms (a new call restarts it).
    void Call(std::uint8_t number, std::uint64_t now_ms);
    bool Calling(std::uint8_t number, std::uint64_t now_ms) const;

    // Where the fairy should be with no trailing: the puppet's position plus
    // the offset turned by its rotation, plus the bob at `t` seconds. While
    // `calling`, call_offset and the call's quicker bob instead.
    Vec3 Goal(const CoopPuppet::Target& puppet, float t, std::uint8_t number, bool calling = false) const;

    // Row 316: where her player's game has her: the puppet's position plus the
    // sample's offset turned by the puppet's rotation; her turn the puppet's
    // turned by the sample's.
    static Vec3 SampledGoal(const CoopPuppet::Target& puppet, const coop::protocol::NaviSample& m);
    static CoopPuppet::Mat3 SampledTurn(const CoopPuppet::Target& puppet, const coop::protocol::NaviSample& m);

private:
    struct Track {
        Vec3 at{};
        std::uint64_t ms = 0;
    };
    Settings settings_;
    std::map<std::uint8_t, Track> tracks_;
    std::map<std::uint8_t, std::uint64_t> calls_;  // per player: the call's end (steady ms)
    std::string scene_;
    CoopRooms::Tracker rooms_;
    Log log_;
    HeldPlace held_place_;  // carry-fable (SetHeldPlace)
    Held held_;             // row 482 (SetHeld)
    std::map<std::uint8_t, Track> held_kept_;        // row 482, per player: the last held place and its time
    std::map<std::uint8_t, std::uint64_t> held_until_;  // row 482, per player: Goal + easing until (after a hold)
    std::map<std::uint8_t, bool> held_logged_;       // row 482, per player: placed as held, as last logged
    std::map<std::uint8_t, bool> room_parked_;  // per player: parked by the room rule (for the log)
    std::map<std::uint8_t, std::uint64_t> live_ms_;  // per player: her puppet's last live frame while wanted shown
    std::set<std::uint8_t> called_logged_;      // per player: this call's log line written
    std::map<std::uint8_t, bool> sampled_logged_;  // row 316, per player: placed from a sample, as last logged
    std::map<std::uint8_t, std::pair<std::uint8_t, bool>> over_logged_;  // phase 2, per player: target, placed over it
    std::set<std::uint8_t> plain_said_;  // fix-fairy-no-pack-0142, per player: 'the game's own fairy' said
    static constexpr std::uint32_t kLocalKey = 0x100;  // our Link in rooms_
};

// The game's live actor list (coop_objects.cpp reads the same, build
// e0f3ccfaf50065ae): main + kManagerPtr -> manager; manager + kLists ->
// lists; the list head is lists + kListHead, a ring of nodes, each node's
// owner at node + kNodeOwner, and an actor's own node at actor + kActorNode.
namespace addr {
inline constexpr std::uint64_t kManagerPtr = 0x4e91888;
inline constexpr std::uint64_t kLists = 0x118;
inline constexpr std::uint64_t kListHead = 0x670;
inline constexpr std::uint64_t kNodeOwner = 0x10;
inline constexpr std::uint64_t kActorNode = 0x538;
inline constexpr std::uint64_t kActorName = 0x260;  // -> the actor's name, a C string
inline constexpr std::uint64_t kActorState = 0x2c;  // 4: present
inline constexpr std::uint32_t kStatePresent = 4;
inline constexpr std::size_t kMaxWalk = 8192;
}  // namespace addr

// The first present actor called `name` on the actor list; 0 none. The calc
// thread (or a test).
std::uint64_t FindActor(CoopPuppet::Guest& guest, std::uint64_t main_base, std::string_view name);

// The game's live actor list walked once: `visit` gets each actor the list owns (owner + kActorNode is its node), in
// list order, and returns true to stop there. Returns the actor it stopped at, or 0. The calc thread (or a test).
std::uint64_t WalkActors(CoopPuppet::Guest& guest, std::uint64_t main_base,
                         const std::function<bool(std::uint64_t actor)>& visit);
// The actor is present (state kStatePresent) / its name is exactly `name` (read at that length and its 0).
bool ActorPresent(CoopPuppet::Guest& guest, std::uint64_t actor);
bool ActorNamed(CoopPuppet::Guest& guest, std::uint64_t actor, std::string_view name);

// The actor an actor id names (the u32 at actor + 0x18, CoopFormAnchor::addr::kActorId, the id ActorLink::Set stores):
// the actor list is walked (WalkActors) once per new id, the actor found is then kept and checked each frame (present,
// its id still the same); while none is found it is looked for again every `every` frames (`frame`: the caller's
// frame count). Our forms' lock-on place (coop_enemy_forms_game.cpp LockPlace) and the enemy hearts
// (hookshot/src/coop_enemy_hp.h, design-enemy-health-display) share this one find. The calc thread (or a test).
class IdActor {
public:
    struct Got {
        std::uint64_t actor = 0;  // the actor found or kept (0: none on the list)
        bool walked = false;      // the list was walked this call
    };
    Got Find(CoopPuppet::Guest& guest, std::uint64_t main_base, std::uint32_t id, std::uint64_t frame,
             std::uint64_t every);
    std::uint64_t Actor() const { return actor_; }

private:
    std::uint64_t actor_ = 0;
    std::uint32_t id_ = 0;
};

// The wing beat: the fairy actor (Dm_Npc_Navi) plays no animation of its own.
// Row 316 (navi-316-gap): each frame a fairy takes her player's own Navi pose,
// sent by their game (CoopPose::WriteNavi: her wait, talk, attention, lock-on
// as their Navi plays it). Until one comes (an older build, a stream that
// stopped) the local player's own Navi's skeleton pose is copied onto her
// (CoopPose::CopySkeleton), as before. The calc thread only.
class Wings {
public:
    using Log = std::function<void(const std::string&)>;
    explicit Wings(std::string source = "Npc_Navi", Log log = {})
        : source_(std::move(source)), log_(std::move(log)) {}

    // Once a frame with the live fairy actors: (her player's number, actor).
    // Looks for the local Navi at most every kSearchMs while she is not found
    // and a fairy needs the fallback.
    void Frame(CoopPuppet::Guest& guest, std::uint64_t main_base,
               const std::vector<std::pair<std::uint8_t, std::uint64_t>>& fairies, std::uint64_t now_ms);

    std::uint64_t navi() const { return navi_; }
    unsigned copies() const { return copies_; }  // fairy frames copied from the local Navi, all told
    unsigned theirs() const { return theirs_; }  // fairy frames in their own player's Navi pose, all told

    static constexpr std::uint64_t kSearchMs = 500;

private:
    bool StillNavi(CoopPuppet::Guest& guest);
    void Say(const std::string& text) const {
        if (log_) log_(text);
    }

    std::string source_;
    Log log_;
    std::uint64_t navi_ = 0;
    std::uint64_t search_ms_ = 0;
    bool searched_ = false;
    unsigned copies_ = 0;
    unsigned theirs_ = 0;
    std::map<std::uint64_t, std::string> notes_;  // per fairy actor: the last note logged
};

// CoopHook::OnFrame, right after CoopPuppet::Publish, with the same
// arguments. The first call reads the settings (on with the puppets;
// LICHII_COOP_FAIRY=0 off, LICHII_COOP_FAIRY_ACTOR another actor) and
// registers the fairy director with the cave. Each Navi shows, holds or
// hides as her puppet does (CoopPuppet::Collect, the same `local_event`).
// The dungeon room table from the puppet pack (coop_rooms.txt), read now;
// empty without one. Also for /teleport (coop_teleport.h CheckMove).
CoopRooms::Table RoomTable();

// The calc thread: `number`'s live fairy in our game (0: none).
std::uint64_t FairyActor(std::uint8_t number);

void Publish(std::uint64_t main_base, const std::optional<std::string>& scene,
             const std::optional<Vec3>& position, bool local_event,
             coop::host::Session* session, std::uint64_t server_now_us);

// Row 316, CoopHook::OnFrame after Publish: our own Npc_Navi read and sent as
// NAVI_SAMPLE (NaviSender) while we are in a session. `link_position` and
// `link_rotation`: our Link's, as the PLAYER sample has them. Runs with the
// fairies off too (the others may have them on). In every game (no session
// too) it finds our Npc_Navi and reads her LockingOn for OwnLockingOn.
void ShareNavi(Core::System& system, std::uint64_t main_base, coop::host::Session* session,
               const std::optional<Vec3>& link_position, const std::optional<CoopPuppet::Quat>& link_rotation);
// The network thread: NAVI_SAMPLE and NAVI_STATE kept, a player who left forgotten.
void OnEvent(const coop::net::Event& event);

// design-navi-target phase 1, any thread: player `number`'s Navi's attention type as their last fresh NAVI_STATE
// says (coop::protocol::kNaviAttentionNone when none, stale or never heard), for NaviGlowFrame's neutral rule.
std::uint8_t NaviAttention(std::uint8_t number);
// Any thread: our own Npc_Navi's attention type as last read for NAVI_STATE while we are in a session; nothing when
// not in a session (or LICHII_COOP_NAVI_SHARE / LICHII_COOP_NAVI_STATE off), for NaviGlowFrame's own-Navi rule.
std::optional<std::uint8_t> OwnNaviAttention();
// design-fix-493-2 phase 1, any thread: our own Npc_Navi's "locking on" XLink property (CoopNaviState::kLockingOn,
// 0 or 1) as ShareNavi last read it, in EVERY game (solo, NAVI_SHARE / NAVI_STATE off too); nothing when no Navi or
// unread. For the forms' live lock (CoopFormAnchor::LiveLock).
std::optional<std::int32_t> OwnLockingOn();
// fix-owner5b-u6-4: our own ZL held as ShareNavi last read it (false while no game is up or no pad is read).
bool OwnZlHeld();
// The lock-on (cursor) manager's target link id (CoopPvpNative::kCursorManagerSlot -> +kCursorLockLink +kLinkActorId):
// it names our own Link by default and another actor after a real lock (design-fix-493-2.md:14-26). For log lines
// only (the 'navi own:' line, design-form-lockon-enemies-0143's hold line); none: unread.
std::optional<std::uint32_t> CursorLockId(CoopPuppet::Guest& guest, std::uint64_t main_base);

// design-form-attack B1: every live body of the other players as our game has them (the shown and aim `_Pvp` bodies,
// parked twins / donors, lift spares; ids at actor + 0x18). Empty solo and with PvP off.
std::vector<CoopNaviState::Body> PlayerBodies(CoopPuppet::Guest& guest);
// design-form-attack B1, any thread: the player whose body our Navi's own manager targets (manager + 0xa78), 0 none;
// the one lock source of NAVI_STATE's target and the Enemy override. Logs "navi target: ..." once per change.
std::uint8_t NaviTargetNow(CoopPuppet::Guest& guest, std::uint64_t main_base);

} // namespace CoopFairy
