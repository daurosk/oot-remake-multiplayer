// SPDX-License-Identifier: GPL-3.0-or-later
//
// World objects shared like enemies (docs/world.md): the breakables. Pots,
// crates, liftable and breakable rocks, grass, signs, cracked walls and the
// rest have the same Life and Death components as enemies (their packs'
// LifeRef, DeathRef and DestructionRef), so the enemy sharing in
// coop_objects_sync.cpp carries them: one owner, a break on a copy goes to
// the owner as DAMAGE, and the owner's life 0 reaches every copy, where the
// game's own death breaks it. No emulator code.

#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "coop/host/flags.hpp"
#include "coop/protocol/messages.hpp"
#include "coop_objects_sync.h"
#include "coop_puppet.h"

namespace CoopWorld {

// True for the breakable world objects (by actor name). False for a gold twin.
bool IsBreakable(std::string_view name);

// A fruit bound to its palm (Desert Colossus). A breakable like a pot, but its sway and its fall are its own game's
// and never sent as moves: only its break is shared, so its drop is its owner's one roll.
bool IsHungFruit(std::string_view name);

// A randomizer gold twin (OOTRR `<breakable>_Gold`, pot_slice/twin.rs KINDS +
// SUFFIX): the shuffled pot, crate, beehive, lift rock or grass tuft that
// always respawns and makes its check's pickup when broken (row 484). Not
// IsBreakable (the objects sync and its deletes keep away), but a world
// object: WorldSync shares its carry and break and keeps the break while
// anyone is in the scene, breaking it only natively (life 0), never deleting
// it, so its pickup shows (fix-gold-twin-look-sync-0144). Whether its check is
// taken goes by the seed's flag + pick key (row 471).
// Obj_Token_Gold and Enemy_Skulltula_Gold are not twins.
bool IsGoldTwin(std::string_view name);

// True for the objects a player moves without breaking them: push and pull
// blocks of every dungeon (the MovableBox family, the Armos statue that is
// one, the slider box), and the placed rolling boulders (IsRoller).
bool IsMovable(std::string_view name);
// A grave Link pulls or pushes (a movable; owner retest R7, 2026-11-14).
bool IsGravestone(std::string_view name);

// The placed boulders that roll on their own (issue 84: the Kokiri Sword
// crawlspace's Obj_Kokiri_RollingRock_A_01; the Fire Temple, Gerudo Training
// Ground, Spirit Temple, Water Temple and Ganon's Castle ones; 22 placements
// in all). Every game rolls its own, so they drift apart; shared as a
// movable: the game nearest to it that moves it first (the lower player
// number if two) sends its rolls, the others follow. Never "carried". Not
// the spawned Death Mountain Trail rocks (no placement hash) nor the
// RollingRockArea scenery.
bool IsRoller(std::string_view name);

// A door's lock (Obj_DoorChainLock_*, Obj_SpiritTemple_DoorChainLock_*; a door
// set places one on each side): it goes when opened and the opener's game
// saves that, so its break is kept (docs/dungeon.md, "Locked doors"). Not the
// Market shops' night locks; the boss doors' (ChainLockLocator_BossDoor) are no
// Obj_ actor. A lock that needs no small key gives none back: a key goes back
// only against our own SmallKeyNum drop.
bool IsLock(std::string_view name);

// The flag of `scene`'s small key count, DungeonInfo.<scene>.SmallKeyNum, or 0
// for a scene with no keys.
std::uint32_t SmallKeyFlag(std::string_view scene);

// Signs a sword cuts (their life never drops: WORLD_HIT shares the swing).
bool IsSign(std::string_view name);

// The anchor actor a push block keeps at its base (Obj_MovableBox_BasePosAnchor:
// no model, a dummy physics body, never placed in a map, so made by the
// block). Not a movable itself; moved with its block (issue 147).
bool IsBlockAnchor(std::string_view name);

// The push blocks whose own rest place a followed push fixes (issue 147):
// the MovableBox family and the slider box, not the Armos statue.
bool IsPushBlock(std::string_view name);

// build-sync-world-0144 P3: a movable our Link pushes or pulls (blocks, statues, graves; not a roller, which moves by
// itself): its move is sent only by the game whose Link is at it when it starts (the pusher's game owns it).
bool IsPushedByLink(std::string_view name);

// Grass that is an actor: a tuft that is cut is deleted at once in the other
// games (writing life 0 did not remove it, run of 2026-11-09).
bool IsGrassActor(std::string_view name);

// Things a hit makes fall and that then stay, as ground or a bridge: the Fire
// Temple's and the Gerudo Training Ground's hammer pillars (the same actors,
// Obj_FireTemple_HammerSlipPillar_*, life
// Obj_HammerSlipPillar, destruction FallingRock). Shared by WorldSync like a
// breakable, but never moved and never deleted: another game's break writes
// life 0 so the game drops it here too (breakables, sync-coverage P1). Not
// IsBreakable: the enemy-style object sharing leaves them alone. The falling
// icicles (Obj_FallingIcicle_*) too: their break is shared, their fall never.
bool IsFaller(std::string_view name);

// A small key lying in a dungeon or the Gerudo Fortress (Obj_Dungeon_SmallKey*,
// not the minigame's). The game keeps no 64-bit key for these, so taking
// one is shared as a WORLD_BREAK: the others delete theirs at once, and a
// game that loads the room later gets the server's break (issue 102).
bool IsLyingKey(std::string_view name);

// The Gold Skulltula's token (Obj_Token_Gold, issue 89): made by the game
// where its Skulltula dies, with no placement. Its taking is shared like a
// lying key's, under TokenId(the Skulltula's placement hash): the token
// that appears within kTokenNearM of a Gold Skulltula we saw, or where a
// token of this scene was before (a room loaded again: its Skulltula is
// gone, the game makes the token again), or, failing those, that appears
// within kTokenAfterUs of a Gold Skulltula leaving our walk dead (last seen
// with life 0) and within kTokenFarM of where it was, whose token is not
// known yet (a Skulltula knocked away as it died, a token that fell:
// items-sync).
bool IsGoldToken(std::string_view name);
// audit-rando-coop-locations-0152: a randomizer seed's Gold Skulltula drop in place of the token (OOTRR
// shuffle_skulltulas: "Obj_<pickup>_GS", "Obj_<pickup>_GH"); IsGoldToken holds for it too.
bool IsSeedGoldDrop(std::string_view name);
// True for the placement hash of a Gold Skulltula (gold_skulltula_keys).
bool IsGoldSkulltulaKey(std::uint64_t hash);
// The Gold Skulltula placement a taken key names: the placement for its own key
// and for its second key (coop::host::gold_skulltula_twin: bit 1 flipped; a token pickup sets both,
// docs/items.md), 0 for any other key (skulltula-0118: a take that reached us as the twin only took
// nothing).
std::uint64_t GoldPlacementOfKey(std::uint64_t key);
// The placement a token's id came from (TokenId the other way): 0 when `id`
// is no Gold Skulltula's.
std::uint64_t PlacementOfTokenId(std::uint64_t id);
std::uint64_t TokenId(std::uint64_t skulltula_hash);
inline constexpr const char* kTokenCount = "PouchData.Item_Token_Gold.StockNum";

// A path piece that moves or tilts when hit and stays so, with no life to
// write: the Fire Temple's hammer drop floors, drop pillars and stair, the
// Deku Tree's falling ladder and its falling floors (the keyed ones too:
// IsFallTaken), the Shadow
// Temple's unkeyed falling floor. Its new pose goes to the others as
// WORLD_PLACE (a move by a turn too, and from any game within reach), and
// the others hold it there, also a game that loads the room later (the
// server keeps the place).
bool IsShifter(std::string_view name);
// A capstan turned in place by a pushed bar (a shifter that is never held): IsCapstan.
bool IsCapstan(std::string_view name);
// A keyed piece taken by another game's key whose fall or break should
// show here before it is removed: falling floors and web parts.
bool IsFallTaken(std::string_view name);
// Not a world object (fable-g3-objects, issue 196): the Deku Tree basement's
// Obj_Deku_MoveFloor_*. _A_01 is in one placement group with its
// GroundControlActor_WaveLoop (a 4 m, 18 s wave), which moves it in every game;
// _A_02 has no group and never moves. Its place used to be sent and held here
// ("gimmick mover") while the follower's own wave moved it too: two masters.
// Only the wave's phase differs between games (coop_platforms.h).
// A shifter held for good at a place another game gave (its AI would put it
// back); the rest settle as blocks do.
bool HoldsPlace(std::string_view name);

// Everything WorldSync tracks: breakables, movables, fallers, lying keys and
// shifters. The objects walk hands these to it (coop_objects.cpp).
bool IsWorldObject(std::string_view name);

// The `DungeonInfo.<dungeon>.SmallKeyNum` count of the dungeon a scene is
// in ("ShadowTemple", "GerudoFortress_Adult"), or nothing.
std::optional<std::string> KeyCountOf(std::string_view scene);

// Give-backs (WorldSync::Out::give_back, count names) from the objects'
// thread to the frame that writes the game's flags (coop_hook.cpp). Thread
// safe.
void QueueGiveBack(std::string count);
std::vector<std::string> TakeGiveBacks();
// A Gold Skulltula's placement whose key this game wrote 1 for another player
// (coop_hook.cpp, from FlagWatcher::take_written_for_others): the world sync
// takes that Skulltula and its token away. Thread safe.
void QueueTakenPlacement(std::uint64_t placement);
std::vector<std::uint64_t> TakeTakenPlacements();

// One back in the count item `count` (KeyCountOf's, kTokenCount), never
// below 0 (the frame that writes flags). The flag watcher sends the -1 like
// any change, so the group's count rose once. Returns the log line.
std::string GiveBack(coop::host::FlagStore& game, std::string_view count);
// Row 63: the placements of tokens we made and our player took (WorldSync::Out::token_keys), from the
// objects' thread to the frame that writes the game's flags. Thread safe.
// `tries`: the writes done before (a retry).
struct TokenKeyJob {
    std::uint64_t placement = 0;
    int tries = 0;
};
void QueueTokenKeys(std::uint64_t placement, int tries = 0);
std::vector<TokenKeyJob> TakeTokenKeys();
// A write the game refused (its queue busy, issue 175) is tried again on the next frames, up to this many
// writes in all (about 5 s): without the key the Skulltula would come back after a reload (review of f36a8852).
inline constexpr int kTokenKeyTries = 300;
// Writes 1 to the placement's key and to its twin (gold_skulltula_twin) where not 1 yet (the frame that writes
// flags). A failed write queues the job again (QueueTokenKeys, tries + 1) until kTokenKeyTries; a key the store
// cannot read while its queue has room is not the game's key and is not asked again (one line names it). The log
// line: empty for a retry that failed again (no line each frame).
std::string WriteTokenKeys(coop::host::FlagStore& game, TokenKeyJob job);

// Research for signs (issue 90; docs/world.md, "Signs: the probe"). A sign's
// cut is not in its life and its pack keeps no flag for it, and whether the
// replayed hit (WORLD_HIT) cuts the others' sign has not been seen. The probe
// answers both in one run: for each sign near our Link it keeps a copy of
// the actor (+0..+0x600), its component table (+0..+0x300) and the first
// 0x200 bytes of each component, taken again every second while nothing hit
// it. Words that change between two such copies are counters and are left
// out. When the sign is hit (our own swing passed it, or another player's
// hit was given to it), it logs every other word that changed, 0.5 s and
// 2 s later. The game that cut it and the game that got the hit should log
// the same words if the replay cuts; those words are the cut state.
class SignProbe {
public:
    using ReadWord = std::function<std::optional<std::uint64_t>(std::uint64_t)>;

    static constexpr std::size_t kActorWords = 0x600 / 8;
    static constexpr std::size_t kTableWords = 0x300 / 8;
    static constexpr std::size_t kComponentWords = 0x200 / 8;
    static constexpr std::uint64_t kActorTable = 0x270;    // as coop_objects.cpp
    static constexpr std::uint64_t kBaseEveryUs = 1'000'000;
    static constexpr std::uint64_t kBaseAgeUs = 250'000;   // our swing is read this late at most
    static constexpr std::uint64_t kFirstReportUs = 500'000;
    static constexpr std::uint64_t kLastReportUs = 2'000'000;
    static constexpr float kNearM = 12.0f;
    static constexpr std::size_t kMaxSigns = 3;            // read per look, the nearest
    static constexpr std::size_t kMaxShown = 24;           // changes per line
    static constexpr int kMaxLines = 200;                  // per session

    struct Sign {
        std::uint64_t address = 0;
        std::uint64_t hash = 0;
        std::string name;
        coop::protocol::Vec3 position{};
    };

    // A hit on this sign: `ours` when our swing passed it, else another
    // player's hit given to it.
    void Hit(const Sign& sign, bool ours, std::uint64_t now_us);

    // Our own cut of a sign (the first lines after the hit): the words it
    // changed, for SIGN_CUT.
    struct Cut {
        std::uint64_t address = 0;
        std::uint64_t hash = 0;
        std::vector<coop::protocol::SignWord> words;
    };

    // Once per objects walk with the signs the walk saw. Returns log lines;
    // our cuts go to `cuts` when given.
    std::vector<std::string> Look(const ReadWord& read, const std::vector<Sign>& signs,
                                  const std::optional<coop::protocol::Vec3>& player,
                                  std::uint64_t now_us, std::vector<Cut>* cuts = nullptr);

    void Reset();

    // Where a word was read, for logs: actor+0x.., table+0x.., c+0x2b8+0x...
    static std::string Where(std::uint64_t key);

    // The sign's component table and the component in table entry `entry`,
    // as the probe's latest copy of this sign has them (it read the whole
    // 0x200 bytes of that component): nothing when it has no such copy.
    struct Part {
        std::uint64_t table = 0;
        std::uint64_t component = 0;
    };
    std::optional<Part> PartOf(std::uint64_t address, std::uint64_t hash, std::uint64_t entry) const;
    bool Copied(std::uint64_t address, std::uint64_t hash) const;  // the probe has a copy

    using Snapshot = std::map<std::uint64_t, std::uint64_t>;  // key (Where) -> word
    // The actor's words, its component table and the first 0x200 bytes of
    // each component (keys as Where). Empty when the actor is not there.
    static Snapshot Read(const ReadWord& read, std::uint64_t address);

private:
    struct Base {
        std::uint64_t time_us = 0;
        Snapshot words;
    };
    struct Event {
        bool ours = false;
        std::uint64_t time_us = 0;
        int reported = 0;  // 0, 1 (first), 2 (last)
        std::optional<Base> base;
    };
    struct State {
        std::uint64_t hash = 0;
        std::string name;
        std::deque<Base> bases;  // newest last, at most 3
        std::set<std::uint64_t> noisy;
        std::optional<Event> event;
        std::uint64_t quiet_from_us = 0;  // a base taken from here on may add noise
    };

    const Snapshot* CopyOf(std::uint64_t address, std::uint64_t hash) const;
    // What of a cut can be written into another game's sign: component
    // words (not the Life hit record, not counters seen before the hit),
    // no heap pointers, no transforms of the pieces.
    static std::vector<coop::protocol::SignWord> CutWords(const Snapshot& before, const Snapshot& now,
                                                          const std::set<std::uint64_t>& noisy);
    std::string Report(const State& s, const Event& e, const Snapshot& now, std::uint64_t after_us);

    std::map<std::uint64_t, State> signs_;  // by actor address
    int lines_ = 0;
};

// Another player's cut word may go into our sign over `current` (what our
// sign has there now): never a heap pointer either way, never over a
// transform (two real floats), and two real floats only into an empty word.
bool SignWordWritable(std::uint64_t current, std::uint64_t value);

// The words a sign's cut changes (docs/world.md, "Signs: the cut words",
// from the run of 2026-11-10), as SIGN_CUT keys: only these are sent and
// written, into components the probe has read 0x200 bytes of.
bool SignCutKeyAllowed(std::uint64_t key);

// A dungeon gimmick: a switch, a water plane, a shutter, a torch, a lift or
// a moving floor (docs/dungeon.md "Live dungeon actions"); for the
// probe also the push blocks and their base anchor (issue 147), the falling
// ladder, its pillar and the falling floors (issue 129).
bool IsGimmick(std::string_view name);

// Probe for dungeon gimmicks (docs/dungeon.md "Live dungeon actions").
// A held floor switch, a timed switch or a water plane keeps its state in
// the actor, not in a flag, so it can only be shared live once the words
// that hold it are known. This finds them in a run, the way the sign probe
// found a sign's cut: every kEveryUs it copies the nearest gimmicks (as
// SignProbe::Read) and logs each word that stepped: equal in the two copies
// before, different now. A word that steps often (a timer, a counter, a
// moving part's transform) is muted after kNoisySteps steps. It only reads.
class GimmickProbe {
public:
    static constexpr std::uint64_t kEveryUs = 500'000;
    static constexpr float kNearM = 15.0f;
    static constexpr std::size_t kMaxGimmicks = 4;   // the nearest, per look
    static constexpr std::size_t kMaxShown = 16;     // steps per line
    static constexpr int kNoisySteps = 6;            // steps of one word before it is muted
    static constexpr int kMaxLines = 400;            // per session

    struct Gimmick {
        std::uint64_t address = 0;
        std::uint64_t hash = 0;
        std::string name;
        coop::protocol::Vec3 position{};
    };

    // Once per objects walk. Returns log lines.
    std::vector<std::string> Look(const SignProbe::ReadWord& read, const std::vector<Gimmick>& gimmicks,
                                  const std::optional<coop::protocol::Vec3>& player, std::uint64_t now_us);
    void Reset();

private:
    struct State {
        std::uint64_t hash = 0;
        std::string name;
        std::deque<SignProbe::Snapshot> copies;  // newest last, at most 2 kept before the new one
        std::map<std::uint64_t, int> steps;      // per word
    };
    std::map<std::uint64_t, State> states_;  // by actor address
    std::uint64_t last_us_ = 0;
    int lines_ = 0;
};
// Issue 147: a block another game pushed is warped to its new rest place
// here, but its push node still holds where it rested before, so our
// player's next push snaps it back there (below). NodeRestWords tells
// whether the node holds the old place (each axis within kRestMatchM).
// (Patch 0029: the earlier search of the actor, its components and its
// physics root for the old place, RestWords and LICHII_COOP_BLOCK_REST, is
// gone: the place is in the node, docs/world.md.)
struct RestWrite {
    std::uint64_t address = 0;
    std::uint32_t value = 0;  // f32 bits
};
struct RestScan {
    std::vector<RestWrite> writes;  // non-empty: the node holds the old place (never written)
    std::vector<std::string> where;  // node+0xfc, node+0x108
    bool busy = false;  // only one of the push node's places is the old one
};
inline constexpr float kRestMatchM = 0.02f;

// Issue 147, world-objects-2: the push block's own AI node, the AINB node
// ExecuteMovableBoxControl (main of build e0f3ccfaf50065ae, read from the
// code; docs/world.md "The block's push node"):
//   [node] = main + kVtable (its constructor 0xe5a870 stores it; the two
//   classes built on it have their own, kVtables);
//   its actor = [[[node + 8] + 8] + 0x1f0] (enter 0x2751790 reads the
//   actor's place +0x31c through that chain);
//   +0x40 the grid base (from the link MovableBox_BasePosAnchor, else the
//   actor's place), +0x4c the goal (link Gimmick_AnswerPosAnchor), both NaN
//   when unset; +0xfc the place the push goes to and +0x108 the place it
//   starts from, both copies of the actor's place when the node starts;
//   the next step's target is figured from them (0xd6ef80, PushPerBlock).
// A follower's block is warped by the setter, but its node keeps +0xfc and
// +0x108 at the old rest place, so its player's next push starts there and
// the block and its pusher snap back. The game names the node itself: patch
// 0029's world event HOS_COOP_WORLD_NODE_START (hookshot/src/hos_coop_nodes.h)
// gives each started node with its actor, kept in TheNodeStarts(), and
// FindBlockNode takes this actor's newest one there, only when its vtable is
// one of kVtables and its owner chain still ends at this actor (no heap
// search: the old breadth-first walk from the actor's components spent its
// 2048-object cap before it reached the node, so it never found one, and
// it knew one node class of the three). NodeRestWords then tells
// (non-empty `writes`, never written: deku-visuals-b) whether +0xfc and
// +0x108 both still hold the old place (each axis within kRestMatchM); only
// one of them: the node is mid-push here and `busy` is set. When both do,
// the glue runs the node's own start (kStartFn) again instead of writing:
// it runs only when the node is entered, not at each push (checked on
// Longshot v3.0.0-rc.3, docs/world.md).
namespace BlockNode {
// The node classes whose Enter (vtable slot 29) runs kStartFn: ExecuteMovableBoxControl
// (its Enter is kStartFn itself) and the two built on it whose Enter calls it first
// (main+0x26db2a0, main+0x2872580). Read from main of build e0f3ccfaf50065ae.
inline constexpr std::uint64_t kVtable = 0x49ae6f8;
inline constexpr std::array<std::uint64_t, 3> kVtables{kVtable, 0x499dfd0, 0x49dd0f0};
inline bool IsNodeVtable(std::uint64_t vtable, std::uint64_t main) {
    for (const std::uint64_t v : kVtables) {
        if (main != 0 && vtable == main + v) return true;
    }
    return false;
}
inline constexpr std::uint64_t kOwner = 0x8;          // [node + 8] -> [+8] -> [+0x1f0] = actor
inline constexpr std::uint64_t kOwnerActor = 0x1f0;
inline constexpr std::uint64_t kBase = 0x40;
inline constexpr std::uint64_t kGoal = 0x4c;
inline constexpr std::uint64_t kTarget = 0xfc;
inline constexpr std::uint64_t kStart = 0x108;
// deku-visuals-b: the node's own start, (node, enter args): it sets +0x40,
// +0x4c and the push's start and target from the block's place and links.
// It is reached only through the three classes' Enter (kVtables), so the
// game runs it when the node is entered, not at each push (read from
// Longshot v3.0.0-rc.3's lifted f_82771790, main at 0x80020000 there).
inline constexpr std::uint64_t kStartFn = 0x2751790;
// Row 244: the start has two ends. With a goal (+0x4c) and its block's logic bool under the key at +0xec true, it
// aims +0xfc at the goal and asks the block's body onto the answer spot (+0x129 = 1); else +0xfc is a grid cell.
// The key is Murmur3("ForceOnState") (0x304b4e37): the block's logic input plug, which the room graph feeds from
// the room's "puzzle cleared" GameData flag (HoldGameDataGetBoolSimple, e.g. InsideTheDekuTree_Level_RoomH_
// ClearBlock, set by TriggerGameDataSetBoolTrue once the block reaches its answer area). So that end is the room
// load of a cleared puzzle: its block comes in on its answer. The start reads it with kLogicBoolFn(logic, key),
// logic = [[actor + 0x270] + 0x118] (CoopLogicProbe::addr), a u8 result (bit 0).
inline constexpr std::uint64_t kAnswerKey = 0xec;
inline constexpr std::uint64_t kLogicBoolFn = 0x3db7c0;
inline constexpr float kOnAnswerM = 0.1f;  // a rest this near its goal (across) is on its answer
} // namespace BlockNode

// Patch 0029 (hos_coop_nodes.h): HOS_COOP_WORLD_NODE_START's started nodes,
// on whichever game thread ran the start, in our own memory: the count goes
// up, then the pair goes at count % kSlots. No lock (the game thread never
// waits): a torn pair (one slot's node with another's actor) fails the
// owner-chain check of whoever uses it, as the pause counters' ring.
// Generic: any hooked node start comes here; NewestFor gives an actor's
// nodes newest first.
class NodeStarts {
public:
    static constexpr std::size_t kSlots = 256;
    void Push(std::uint64_t node, std::uint64_t actor) noexcept {
        if (node == 0 || actor == 0) {
            return;
        }
        const std::uint32_t n = count_.fetch_add(1, std::memory_order_acq_rel);
        Slot& s = slots_[n % kSlots];
        s.node.store(node, std::memory_order_release);
        s.actor.store(actor, std::memory_order_release);
    }
    // `actor`'s started nodes, newest first, each once.
    std::vector<std::uint64_t> NewestFor(std::uint64_t actor) const {
        std::vector<std::uint64_t> out;
        if (actor == 0) {
            return out;
        }
        const std::uint32_t count = count_.load(std::memory_order_acquire);
        const std::size_t n = std::min<std::size_t>(count, kSlots);
        for (std::size_t i = 0; i < n; ++i) {
            const Slot& s = slots_[(count - 1 - i) % kSlots];
            if (s.actor.load(std::memory_order_acquire) != actor) {
                continue;
            }
            const std::uint64_t node = s.node.load(std::memory_order_acquire);
            if (node != 0 && std::find(out.begin(), out.end(), node) == out.end()) {
                out.push_back(node);
            }
        }
        return out;
    }
    std::uint32_t Count() const noexcept { return count_.load(std::memory_order_acquire); }
    void Clear() noexcept {  // (a new game boot: the old nodes are another heap's)
        for (auto& s : slots_) {
            s.node.store(0, std::memory_order_relaxed);
            s.actor.store(0, std::memory_order_relaxed);
        }
    }

private:
    struct Slot {
        std::atomic<std::uint64_t> node{0};
        std::atomic<std::uint64_t> actor{0};
    };
    std::atomic<std::uint32_t> count_{0};
    std::array<Slot, kSlots> slots_{};
};
inline NodeStarts& TheNodeStarts() {
    static NodeStarts starts;
    return starts;
}

// The push node of `actor` among `starts`' nodes for it (newest first): its
// vtable one of BlockNode::kVtables and [[[node + 8] + 8] + 0x1f0] == actor.
// Reads only; nothing when the start was never seen (no patch 0029, or the
// node has not been entered since the boot).
std::optional<std::uint64_t> FindBlockNode(
    const std::function<std::optional<std::uint64_t>(std::uint64_t)>& read, std::uint64_t actor,
    std::uint64_t main, const NodeStarts& starts);
// Row 166: `untouched` (our player never moved the block during this follow: its room loaded after another
// player's push, or only the other game pushed it): no push of ours can be under way, so the node is stale unless
// both its places already hold `to`. A block whose room loads late is first seen where the map put it, its node
// started there with the grid target at +0xfc: one of the two matched `from`, which read as mid-push, so the start
// never ran again and our player's next push started from the map's place (the 0.11.6 Dodongo playtest).
RestScan NodeRestWords(const std::function<std::optional<std::uint64_t>(std::uint64_t)>& read,
                       std::uint64_t node, const coop::protocol::Vec3& from,
                       const coop::protocol::Vec3& to, bool untouched = false);

// Row 244: right after the node's own start ran on a followed block, where its push now goes. The start sets the
// target (+0xfc) to a cell of the grid from its base (0xd6ef80), not to the place: a block another player left
// between cells (a push or pull let go mid-step: the Deku basement block at z 44.85 between the cells 44.1 and 45.6
// of its base 47.1, hs-block-grip) gets a target up to half a cell away, and the node then slides it there by itself
// in our game only ("jumped back toward its old rest"; under our Link's grip in piscesgamer97's Dodongo's Cavern
// block room). Non-empty `writes`: the start and target words to set to `to` so the node is idle where the block
// rests (both places at `to`, as a node entered there); `where` names the moved one(s). Empty: already there.
RestScan NodeTargetAtRest(const std::function<std::optional<std::uint64_t>(std::uint64_t)>& read,
                          std::uint64_t node, const coop::protocol::Vec3& to);

// Row 244: whether a followed block's push node may run its own start again (BlockNode::kStartFn) for the rest
// `to` another player left it at. Not when its ForceOnState is on (`force_on`: its room's puzzle is cleared) and
// `to` is off its goal (`goal`, node +0x4c; NaN when it has none): the start would take its room-load end and put
// the block back on its answer, in our game only, while in the mover's game it stays where it was pulled to (that
// game's node never starts again mid-visit; pisces' Dodongo's Cavern and hs-block-grip's Deku basement: "jumped
// back toward its old rest"). Then only its places go to the rest (NodeTargetAtRest), as the mover's node is.
bool NodeMayStartAgain(bool force_on, const coop::protocol::Vec3& goal, const coop::protocol::Vec3& to);

// Breaks and moves of placed world objects, shared by placement hash
// (docs/world.md, "Broken for everyone" and "Moved for everyone"). Beside the
// enemy sharing, which still carries a breakable's life: this adds what that
// cannot do.
// - WORLD_BREAK: a break seen here (life read at 0, or the object gone next
//   to our Link) is sent once; the server keeps it for the scene. A game
//   that gets one writes life 0 into its copy and deletes the copy if it
//   still stands after a wait; a copy first seen after the break (a player
//   who came later, an area loaded later) is deleted quietly.
// - WORLD_MOVE / WORLD_PLACE: the game whose own Link moves an object (a
//   block pushed, a pot or rock carried or thrown) sends where it is; the
//   others put their copy there. One mover at a time: while another game's
//   moves come in, ours are not sent, and when two start at once the lower
//   player number keeps it.
// No emulator code. Tested in tests/lichii/world_test.cpp.
class WorldSync {
public:
    static constexpr std::uint64_t kStaleUs = 1'500'000;      // a break this soon after we first saw the object is older than our sight of it
    static constexpr std::uint64_t kDeleteGrassUs = 400'000;  // life 0 written, still there: delete
    static constexpr std::uint64_t kDeleteUs = 6'000'000;     // (a crate takes 4.6 s to go)
    static constexpr std::uint64_t kFallerRetryUs = 1'000'000;  // a faller's life 0, again
    static constexpr float kLiftedM = 0.3f;      // a key this far from where it lay is being picked up
    static constexpr float kTokenNearM = 3.0f;    // a new token this near a Gold Skulltula is its
    static constexpr float kTokenSpotM = 1.5f;    // a token this near a known token spot is that one
    static constexpr float kTokenFarM = 12.0f;    // a token this near a Skulltula that just left is its
    static constexpr std::uint64_t kTokenAfterUs = 5'000'000;  // "just left": not in the walk this long
    static constexpr float kShiftTurnRad = 0.05f;  // a shifter turned this far from its rest: moved
    static constexpr int kFallerTries = 10;  // then one "did not fall" line, and no more writes
    static constexpr std::uint64_t kGoneHoldUs = 700'000;     // a gone-near-Link break waits this long
    static constexpr std::uint64_t kRespawnUs = 3'000'000;    // back this long after it went: put back by the game
    static constexpr std::uint64_t kEchoUs = 2'000'000;       // our break this soon before theirs was theirs
    static constexpr int kMissedWalks = 2;
    static constexpr float kLockHoldM = 2.5f;  // another's lock this near our Link: not deleted
    // door-unlock: a lock another player opened that our Link stands at gets
    // one key lent, so our player can open it too (LentKey below).
    static constexpr std::uint64_t kLendWaitUs = 1'000'000;   // at the lock this long: the key is lent
    static constexpr std::uint64_t kLendQuietUs = 3'000'000;  // after a lent key was used: no new one
    // This far from the lock with the key unused: taken back. 3 m (was 6 m, dungeon-sync-b): our Link has left
    // that door, so the lent key can never pay for another lock (a key is only lent within kLockHoldM).
    static constexpr float kLendAwayM = 3.0f;
    static constexpr int kMaxLends = 8;        // per lock, until our Link was away from it kLendResetUs
    static constexpr std::uint64_t kLendResetUs = 10'000'000;  // away from a lock this long: lends count again
    static constexpr std::uint64_t kOwnDropUs = 8'000'000;  // a key spent this recently can go back
    static constexpr float kBreakNearM = 8.0f;   // as CoopObjects::Sync
    static constexpr float kBreakReachM = 3.0f;
    static constexpr int kUnloadCount = 4;       // this many gone together, one of them far: unloaded
    static constexpr float kMoverReachM = 15.0f; // only an object this near our Link is ours to move
    static constexpr float kShifterReachM = 40.0f; // a shifter (moved by its AI when hit): a room across
    static constexpr float kBlockStartM = 0.05f; // moved this far from where it rested: being moved
    static constexpr float kLooseStartM = 0.15f; // the same for pots and rocks (they settle a little)
    static constexpr std::uint64_t kMoveEveryUs = 50'000;
    static constexpr std::uint64_t kRestUs = 400'000;        // still this long: at rest
    static constexpr std::uint64_t kRemoteHoldUs = 600'000;  // no move this long: the mover stopped
    static constexpr std::uint64_t kSettleUs = 500'000;      // a rest place is held this long
    // Row 305: a move stamped later than this before we got the mover's rest place was sent after that place (the
    // mover sends its place only kRestUs after its last move; kClockSlackUs covers the two games' server clocks):
    // it took the object again, so that old place is dropped and our copy follows its moves.
    static constexpr std::uint64_t kClockSlackUs = 100'000;
    static constexpr std::uint64_t kPlaceStaleUs = kRestUs - kClockSlackUs;
    // Row 305 part 2 (a late re-claim, a one-way delay over 300 ms): the same in the mover's own clock. Its place
    // follows its last move by kRestUs when it stood still (stirred, coop_world.cpp Tick), so a move stamped more than
    // kRestUs - kStampSlackUs after the newest move we had from it when the place came was sent after that place,
    // whatever the delay. kStampSlackUs: one send period (its server-time estimate may step a little).
    static constexpr std::uint64_t kStampSlackUs = kMoveEveryUs;
    static constexpr std::uint64_t kPlaceAfterUs = kRestUs - kStampSlackUs;
    static constexpr std::uint64_t kQuietUs = 1'500'000;     // after following: no claim while it settles
    static constexpr float kAtBlockM = 2.0f;                  // push diagnostics: our Link this near a block
    // build-sync-world-0144 P3: a block, statue or grave Link pushes or pulls is owned by the pusher's game: its move
    // is ours to send only when it starts with our Link at it (across, not up: a block is up to ~2 m wide).
    static constexpr float kPusherM = 3.0f;
    static constexpr std::uint64_t kSelfMoveNoteUs = 10'000'000;  // "moved by itself here": said at most this often
    static constexpr std::uint64_t kAtBlockNoteUs = 10'000'000;
    static constexpr std::uint64_t kBehindUs = 100'000;      // copies show the mover this late
    static constexpr float kSeedNearM = 2.0f;  // a new run of moves starts from our copy this near its first move
    static constexpr std::size_t kKeepSamples = 24;  // row 392: > the longest show delay (static_assert in .cpp)
    static constexpr float kSignReachM = 1.5f;  // a swing this near a sign (level) is sent
    static constexpr float kSignHighM = 2.5f;   // and no more than this above or below its foot
    static constexpr std::uint64_t kHitEveryUs = 300'000;  // per sign
    static constexpr std::uint64_t kHitWaitUs = 300'000;   // a sign just loaded is hit this late
    static constexpr std::uint64_t kCutAfterHitUs = 200'000;  // cut words this long after its hit
    static constexpr float kAnchorNearM = 0.5f;          // a block's base anchor is this near its old rest
    static constexpr std::uint64_t kAnchorHoldUs = 1'000'000;  // the anchor is put at the new rest this long
    // deku-visuals-b (0.10.1 playtest: a block pushed by the second player
    // jumped to a place between its old rest and where the first left it):
    // after a followed push, a jump of our block this far in one walk, to
    // nearer its rest from before that push than to where it was left, is
    // our game's push starting from the stale place (BlockFix::snap, a log
    // line). A real push slides a few cm a walk; if the walks are ever made
    // much slower, a fast push back toward the old cell could pass this.
    static constexpr float kSnapM = 0.5f;
    static constexpr std::uint64_t kSnapWatchUs = 120'000'000;  // watched this long after the hand-over

    struct Out {
        std::vector<coop::protocol::Message> send;
        // Small keys to give back to our game: the flag of the dungeon's
        // SmallKeyNum, once per lock this game opened after another already
        // had (docs/dungeon.md, "Locked doors").
        std::vector<std::uint32_t> key_refunds;
        // dungeon-sync-b: a key lent at a lock another player opened (the
        // SmallKeyNum flag) and an unused lent key taken back. The hook keeps
        // both in our game only (coop::host::LentKeys): the group never sees
        // them, nor our player's spend of the lent key.
        std::vector<std::uint32_t> key_lends;
        std::vector<std::uint32_t> lend_returns;
        std::vector<CoopObjects::LifeWrite> lives;
        // Another player's sword hits to give our copies (signs), through
        // the game's own damage call.
        struct Hit {
            std::uint64_t address = 0;
            coop::protocol::Vec3 at{};
            coop::protocol::Vec3 from{};
        };
        std::vector<Hit> hits;
        // Words of another player's cut to write into our sign (SIGN_CUT):
        // component table entry (key >> 32) - 2, byte offset key & 0xffffffff.
        struct Word {
            std::uint64_t address = 0;  // the actor
            std::uint64_t hash = 0;
            std::uint64_t key = 0;
            std::uint64_t value = 0;
            SignProbe::Part part;       // as the probe saw them
        };
        std::vector<Word> words;
        // Counts where we and another player took the same lying key or
        // token at once and theirs reached the server first: one goes back
        // each (KeyCountOf's, kTokenCount), so the shared count rose once.
        std::vector<std::string> give_back;
        // Issue 147: a block another game moved has come to rest here. Its
        // memory still holds `from` (RestWords puts `to` there); `anchor`,
        // when not 0, is its base anchor actor found at `from`, which Poses
        // now puts at `to`.
        struct BlockFix {
            std::uint64_t address = 0;
            std::uint64_t hash = 0;
            std::string name;
            coop::protocol::Vec3 from{};
            coop::protocol::Vec3 to{};
            std::uint64_t anchor = 0;
            // deku-visuals-b: a push here started from `from`, the place it
            // rested before another game moved it (the stale push start):
            // logged only: the fix is the node start at the hand-over
            // (BlockNode::kStartFn); no anchor, no wide search.
            bool snap = false;
            // Row 166: our player never moved it during this follow (Object::contested unset): see NodeRestWords.
            bool untouched = false;
            int tries = 0;  // the glue's: walks its push node was not found or busy
        };
        std::vector<BlockFix> blocks;
        // Row 63: Gold Skulltula placements whose token we made (OweToken) and our player took: the hook
        // writes their two keys (the placement and its twin, as the game's own pickup does) in our game, so the
        // flag sync shares the take and every save keeps it (QueueTokenKeys).
        std::vector<std::uint64_t> token_keys;
        std::vector<std::string> notes;  // log lines
    };

    // Network thread: WORLD_BREAK, WORLD_MOVE, WORLD_PLACE. Others ignored.
    void Receive(const coop::protocol::Message& message);

    // Present thread, before Tick: our own game lowered this count (the
    // SmallKeyNum flag's hash; FlagWatcher::take_own_count_drops).
    void OwnCountDrop(std::uint32_t key_flag, std::uint64_t now_us);
    // Row 73 phase 2 (reports/design-locked-door.md): the door Bool of this lock placement
    // (CoopDungeon::LockDoorOf) came true from another game (the flag sync's received list: live,
    // the join snapshot or a host save load). The lock AI reads that Bool only when its room loads,
    // so a lock already in our walk stays shut: it is made here as another game's WORLD_BREAK with
    // `kept` makes it (a kept break record), only when there is none yet, the lock is in our walk and
    // the open is not ours. Our Link at it then gets a key lent (Lend), the game's own way to open it
    // (the door set unlocks only on the lock's ReceiveDoAttention pulse, player report #75). Present
    // thread, before Tick and after ForgetKept.
    void DoorOpenedElsewhere(std::uint64_t lock, std::uint8_t from, std::uint64_t now_us);
    // Row 98(2) trigger guards (coop_event_result.h, Trigger::follow): the placement hashes whose following waits
    // (CoopEventResult::FollowKeepers: a world object that would raise our own asker's trigger, for an event our game
    // has not played). Another game's moves, rest place and break (a hammer switch's press, a pillar's fall) of a
    // keeper are not made here; they land once it is no keeper. Our own push or hit of it goes out as usual. Present
    // thread, before Tick.
    void SetTriggerKeepers(std::set<std::uint64_t> hashes) { trigger_keepers_ = std::move(hashes); }
    // fix-deku-blocks-0152 (3.1, handout: a block tied to a puzzle jingle did not move for the other player): the step
    // switch a keeper may rest on. Such a keeper follows another game's moves and rest places that stay more than
    // kTriggerSpotM across from it; only the stretch onto the switch waits for the event, as before.
    void SetTriggerSpots(std::map<std::uint64_t, std::array<float, 3>> spots) { trigger_spots_ = std::move(spots); }
    static constexpr float kTriggerSpotM = 2.5f;
    // The actors ending here by their own end for another player's take (CoopObjects::Sync::Endings): their break is
    // not made a second time, never deleted, and their fall neither follows the other game's moves nor is sent. Present
    // thread, before Tick.
    void SetEnding(std::set<std::uint64_t> actors) { ending_ = std::move(actors); }
    // Present thread: the host loaded a save (host-save's FLAG_RESET): kept
    // breaks (locks) are forgotten, so our locks come back with their rooms.
    void ForgetKept();

    // Present thread, every frame: a Gold Skulltula's placement key our game
    // now holds at 1 (the game wrote it, or the flag list brought another
    // game's). The Skulltula and the token it made go here, so a token taken
    // once cannot be taken again — issue 89, 2026-11-17: 4090 killed and took
    // a token in one run, ROGX never saw the token through its walk (it lived
    // less than a walk), so no break was ever sent and ROGX's token stayed to
    // be taken a second time (41 -> 42). The key is the fact that crosses
    // every game; the token's actor is what it removes.
    void TakenKey(std::uint64_t placement);
    // A randomizer's Gold Skulltula item we delete with nothing saved (coop_gs_item.h, the NET): its going is not sent as
    // taken, or its Skulltula, back with the scene, would give nothing any more.
    void NotTaken(std::uint64_t address);
    // Row 63, Gold Skulltulas Shared (coop_gold_mode.h): another game's player killed this placement's
    // Gold Skulltula, whose copy was here at `at`. Its token is owed to our game: if no token of it shows
    // in our walk within kTokenOwedUs (our copy's death did not run: far, asleep, or deleted after the
    // objects sync's grace), MadeTokens asks for one there, made by the game's own create. A token of it
    // our game makes itself in that time settles it; a second one of the same id is deleted, so the
    // group sees one. Not when the placement is taken, or in Not shared mode.
    // fix-rando-owed-token-item-0152: in a seed that moves the tokens, the Skulltula leaves the seed's item, and which
    // one only a game that has it lying there knows. That game names it (TellDrops: DROP_SPAWN, sourced by the
    // Skulltula's placement; again for each DROP_ASK), and the owed one is made as that actor; never without the name.
    void OweToken(std::uint64_t placement, const coop::protocol::Vec3& at, std::uint64_t now_us);
    struct MadeToken {
        std::uint64_t placement = 0;
        coop::protocol::Vec3 at{};
        std::uint64_t actor = 0;  // the director's actor once made (BindMadeToken), else 0
        std::string name = "Obj_Token_Gold";  // the actor to make: the token, or the seed's item there
    };
    // The tokens to make or that we made in this scene (the objects' frame hands them to the director).
    std::vector<MadeToken> MadeTokens() const;
    void BindMadeToken(std::uint64_t placement, std::uint64_t actor);
    // The owed tokens against our walk (Tick): made, settled by our game's own, or deduplicated.
    void SettleOwed(std::uint64_t now_us, Out& out);
    static constexpr std::uint64_t kTokenOwedUs = 4'000'000;  // past the objects sync's 3 s grace
    // Whether this token id / Gold Skulltula placement is one the group has
    // taken (the sets TakenKey fills): its actor is never "back from the dead".
    bool IsTokenTaken(std::uint64_t token_id) const {
        return taken_token_ids_.contains(token_id);
    }
    bool IsSkulltulaTaken(std::uint64_t placement) const {
        return taken_skulltulas_.contains(placement);
    }
    // The place a taken Skulltula stood at, and whether `at` is that place:
    // a token's id is a guess, its place is not.
    void RememberTakenPlace(const coop::protocol::Vec3& at);
    bool NearTakenPlace(const coop::protocol::Vec3& at) const;

    // Present thread, once per walk, with every breakable and movable the
    // walk saw. `player` is our own Link, when the walk saw him.
    void Tick(const std::string& scene, std::uint8_t self, std::uint64_t now_us,
              const std::vector<CoopObjects::Seen>& seen,
              const std::optional<coop::protocol::Vec3>& player, Out& out);

    // Present thread, after Tick: one sword swing of our own Link, as the
    // game queued it for the grass (GrassSync::Look; sweep points NaN when
    // it was no sword). A sign it passed gets WORLD_HIT.
    void Swing(const coop::protocol::GrassCut& cut,
               const std::optional<coop::protocol::Vec3>& player, std::uint64_t now_us, Out& out);

    // Present thread, every frame: where the copies another game moves go.
    void Poses(std::uint64_t now_us, std::vector<CoopObjects::PoseWrite>& out) const;
    // This actor's place is ours to decide: the enemy sharing must not place it.
    bool Places(std::uint64_t address) const { return objects_.contains(address); }
    // fix-rock-midair-0140: our own Link moves this actor (carried or thrown): another game's life for it is not
    // written (its copy broke on its own: a stand-in's drop lands before our throw does).
    bool MovesHere(std::uint64_t address) const {
        const auto it = objects_.find(address);
        return it != objects_.end() && it->second.ours;
    }
    // design-drop-owner-roll-0142 P1: another game's live moves placed this actor within kQuietUs (its mover's game is
    // where it lands and breaks: the roller of its drop).
    bool MovedByOther(std::uint64_t address, std::uint64_t now_us) const {
        const auto it = objects_.find(address);
        return it != objects_.end() && !it->second.ours && it->second.followed_us != 0 &&
               now_us - it->second.followed_us < kQuietUs;
    }
    // design-drop-owner-roll-0142 P1: a break from elsewhere (its mover's or owner's WORLD_BREAK) is being made here.
    bool BreakWritten(std::uint64_t address) const {
        const auto it = objects_.find(address);
        return it != objects_.end() && it->second.life_written_us != 0;
    }
    // Issue 194: Poses moves this actor (a world object, or a moved block's base anchor):
    // no event's partner, so its pose goes on while our Link is in an event.
    bool Follows(std::uint64_t address) const {
        return objects_.contains(address) || anchor_holds_.contains(address);
    }
    // The copies to delete (broken elsewhere).
    std::vector<std::uint64_t> Removes() const;

    // Present thread, after Swing: the sign probe (SignProbe) on the signs of
    // the last Tick. Our own cut's words go out as SIGN_CUT.
    void ProbeSigns(const SignProbe::ReadWord& read, std::uint64_t now_us, Out& out);

    void Reset();

    // Where one of another player's cut words goes in our sign, read again
    // just before the write: nothing unless the actor is still that sign,
    // its table and component are the ones the probe saw (pointers), the
    // key is on the list and the word may be written (SignWordWritable).
    // `why` (if given) says which check failed, for the log (issue 90: in
    // the run of 2026-11-10 two of the cut words were refused unexplained).
    std::optional<std::uint64_t> SignWordTarget(const SignProbe::ReadWord& read,
                                                const Out::Word& w,
                                                std::string* why = nullptr) const;

    // For tests and logs.
    std::size_t Count() const { return objects_.size(); }
    bool Broken(std::uint64_t hash) const { return broken_.contains(hash); }
    std::uint8_t MoverOf(std::uint64_t hash) const;  // 0: nobody

private:
    struct Break {
        std::uint64_t got_us = 0;   // when we learned of it
        bool local = false;         // broken in this game
        bool kept = false;          // a lock: lasts, never put back
        bool refunded = false;      // our second key for it went back
        bool paid = false;          // opened here: one of our key drops paid for it
        bool lent = false;          // a key lent for it is out (not used, not taken back)
        int lends = 0;              // keys lent for it so far (kMaxLends)
        std::uint64_t at_us = 0;    // last time our Link stood at it (kLendResetUs)
        bool seen_go = false;       // our own copy went (or never came) after it
        std::uint64_t gone_us = 0;  // when our copy went
        bool key = false;           // a lying key or token we took
        std::string count;          // its count, to give one back (may be empty)
        std::uint8_t player = 0;    // who broke it (another game's break; 0: ours or not known)
    };
    struct Sample {
        std::uint64_t time_us = 0;
        coop::protocol::Vec3 position{};
        coop::protocol::Quat rotation{0.0f, 0.0f, 0.0f, 1.0f};
    };
    struct Remote {  // another game's moves of one object
        std::uint8_t player = 0;
        std::uint64_t got_us = 0;  // our time of the latest move
        std::deque<Sample> samples;
        std::optional<Sample> place;  // its rest place (time_us: when we got it)
        std::uint32_t place_serial = 0;  // counts the rest places
        // Row 305 part 2: the newest move's time we had (its mover's clock, kept when the samples are cleared), and
        // from the place on, the mover's time after which a move is a new claim (unset: no move of the placer was
        // had before its place, e.g. the server's replay on entering; then only kPlaceStaleUs counts).
        std::uint64_t newest_move_us = 0;
        std::uint8_t newest_mover = 0;
        std::optional<std::uint64_t> place_after_us;
        bool seed = false;  // fix-box-sync-0144: a new run of moves: our copy's place goes first (WorldSync::Move)
    };
    struct Object {
        std::uint64_t address = 0;
        std::uint64_t hash = 0;
        std::string name;
        bool breakable = false;
        bool grass = false;
        bool sign = false;
        bool faller = false;  // IsFaller: falls and stays, never moved or deleted
        bool hung = false;    // IsHungFruit: a breakable whose sway and fall are never a move
        bool twin = false;    // IsGoldTwin: broken here only by life 0, never deleted, never "back"
        bool key = false;     // IsLyingKey or IsGoldToken: its taking is a break
        bool named = false;   // TellDrops named it to the other games
        bool not_taken = false;  // NotTaken: gone is no break
        std::string count;    // the count it adds to (KeyCountOf, kTokenCount)
        bool shifter = false; // IsShifter
        bool hold = false;    // HoldsPlace: a given place is held for good
        std::optional<CoopObjects::Mat3> rest_rotation;  // with `rest`
        std::uint64_t hit_sent_us = 0;
        std::uint64_t hit_given_us = 0;
        std::optional<std::int32_t> life;
        coop::protocol::Vec3 position{};
        std::optional<CoopObjects::Mat3> rotation;
        coop::protocol::Vec3 first_position{};
        std::uint64_t first_us = 0;
        int missed = 0;
        bool sent_break = false;
        bool kept = false;  // a small-key door's lock (IsLock)
        std::uint64_t held_us = 0;  // since when our Link stands at it, opened elsewhere (0: not)
        // A break from elsewhere being made here.
        std::uint64_t life_written_us = 0;
        int faller_tries = 0;  // life 0 writes to a faller or a gold twin (kFallerTries)
        bool remove = false;
        // Moves.
        coop::protocol::Vec3 rest{};       // where it last rested for everyone
        bool ours = false;                 // we are sending its moves
        std::uint64_t moved_us = 0;        // last time it moved while ours
        std::uint64_t sent_us = 0;
        coop::protocol::Vec3 sent_position{};
        bool following = false;            // another game's moves are placed
        // fix-rock-midair-0140: the last walk another game's live move placed it. A break our copy shows this soon
        // after is held (HeldBreaks): the mover's own game decides it first (its rock may still fly there).
        std::uint64_t followed_us = 0;
        bool stirred = false;              // moved since the walk before
        bool roller = false;               // IsRoller: rolls on its own
        std::uint32_t place_seen = 0;      // the rest place we last took (Remote::place_serial)
        std::optional<coop::protocol::Vec3> follow_from;  // where it rested before another game moved it
        // fix-deku-blocks-0152: the last place it rested at in this follow (where it started, or a rest place of the
        // mover taken since). A trigger keeper whose last stretch waits goes back there, held until back_until (0: not),
        // so it never stops off its push grid in the middle of a push.
        std::optional<Sample> follow_rest;
        std::uint64_t back_until = 0;
        // The proof line of this follow (coop_seen.h): where and when it started, and whose move it is.
        coop::protocol::Vec3 seen_from{};
        std::uint64_t seen_from_us = 0;
        std::uint8_t seen_player = 0;
        bool contested = false;            // row 166: our own move of it gave way to another game's (this follow)
        std::uint64_t at_it_noted_us = 0;  // our Link at it while it follows another's move: last noted (push diagnostics)
        std::uint64_t self_moved_noted_us = 0;  // P3: it moved here with no Link of ours at it: last noted
        std::uint64_t settle_us = 0;       // when we took it
        std::uint64_t quiet_until = 0;
        // deku-visuals-b: where it rested before the last followed push
        // (stale_from) and where that push left it (agreed), watched for a
        // snap back until stale_until; and its place at the walk before.
        std::optional<coop::protocol::Vec3> stale_from;
        coop::protocol::Vec3 agreed{};
        std::uint64_t stale_until = 0;
        std::optional<coop::protocol::Vec3> last_walk;
    };
    struct Gone {  // left the walk near our Link: a break unless it was an unload
        Object object;
        std::uint64_t at_us = 0;
        bool refund = false;  // another game's lock we held: our second key, if we spent one
    };

    void Drain(std::uint64_t now_us);
    // Whether another game's state of `o` waits (SetTriggerKeepers); `what` names it for the log, once per keeper.
    bool KeepsForTrigger(const Object& o, const char* what, Out& out);
    // Row 175: the anchor near `from` that is this block's own (0: none); `shared`
    // is set when one near it belongs to another block or a shared grid base.
    std::uint64_t OwnAnchor(const Object& o, const coop::protocol::Vec3& from, bool& shared);
    std::set<std::uint64_t> trigger_keepers_;
    std::set<std::uint64_t> ending_;  // by address (SetEnding)
    std::set<std::uint64_t> trigger_said_;  // keepers logged
    std::map<std::uint64_t, std::array<float, 3>> trigger_spots_;  // SetTriggerSpots
    std::set<std::uint64_t> trigger_spot_said_;  // keepers logged as followed away from their switch
    // A lying small key we took that has not gone out as our break yet.
    std::optional<std::string> TookKey(std::uint64_t hash) const;  // its count
    // A token's id (TokenId) from where it is, or 0: not known.
    std::uint64_t IdentifyToken(const coop::protocol::Vec3& at, std::uint64_t now_us);
    // Another player's break of a token we know: its spot is kept, and our own
    // token at that place (or with that id) is taken away. No 64-bit key is set
    // here: the placement key is the game's to write at the pickup, and it comes
    // in through the flag list.
    void Token(const coop::protocol::WorldBreak& b);
    // `held`: a held break (HeldBreaks) going out now: no second hold.
    void LocalBreak(Object& o, std::uint64_t now_us, const char* how, Out& out, bool held = false);
    // fix-rock-midair-0140: a break of our copy while another game moved it live waits here for the mover's word.
    struct Held {
        Object object;
        std::uint64_t at_us = 0;
        std::uint32_t place_serial = 0;  // the mover's rest places when it broke (Remote::place_serial)
        std::string how;
    };
    // Drops a held break when the mover's break or a new rest place came; sends it once the mover stopped.
    void HeldBreaks(std::uint64_t now_us, Out& out);
    std::map<std::uint64_t, Held> held_breaks_;  // by placement hash, this scene
    void MakeBreak(Object& o, Break& b, std::uint64_t now_us, Out& out);
    void TwinBreak(Object& o, const Break& b, std::uint64_t now_us, Out& out);  // a gold twin: life 0 only
    // One small key back to our game for a lock opened twice (marks `b`),
    // only against a drop of our own key count in the last kOwnDropUs (that
    // drop is then used up).
    void Refund(Break& b, std::uint64_t hash, std::uint64_t now_us, const char* why);
    // Takes one of our own key drops for this scene out (it paid for a lock).
    bool TakeOwnDrop(std::uint64_t now_us);
    // door-unlock: another player opened this lock and our Link stands at it
    // with the lock still shut here. One small key is lent to our game (+1,
    // Out::key_lends), so our player opens it as the game does; that spend
    // is the lent key, nothing more goes back. One lent key at a time; taken
    // back (-1, Out::lend_returns) when our Link leaves without using it.
    void Lend(Object& o, Break& b, std::uint64_t now_us, Out& out);
    void TakeBack(Break& b, std::uint64_t hash, std::uint64_t now_us, const char* why);
    // The lock we lent a key for went next to our Link: used (true) when a key
    // of ours was spent, else taken back.
    void LentGone(Break& b, std::uint64_t hash, std::uint64_t now_us);
    void Move(Object& o, std::uint8_t self, std::uint64_t now_us,
              const std::optional<coop::protocol::Vec3>& player, Out& out);
    // `velocity` (if given): how fast the shown place moves, metres a second (0 when held at a sample or place).
    std::optional<Sample> PoseAt(const Remote& r, std::uint64_t now_us,
                                 coop::protocol::Vec3* velocity = nullptr) const;

    std::string scene_;
    std::uint64_t scene_since_ = 0;
    std::map<std::uint64_t, Object> objects_;  // by actor address
    std::map<std::uint64_t, Break> broken_;    // by placement hash, this scene
    std::vector<std::uint32_t> refunds_;       // keys to give back, for the next Out
    std::vector<std::string> refund_notes_;
    std::vector<std::pair<std::uint32_t, std::uint64_t>> own_drops_;  // (key flag, when)
    bool no_key_logged_ = false;
    bool twins_said_ = false;  // the scene's gold twins logged once
    bool seed_drops_said_ = false;  // audit-rando-coop-locations-0152: the scene's seed Skulltula drops logged once
    std::uint64_t lent_hash_ = 0;         // the lock a lent key is out for (0: none)
    std::uint32_t lent_key_ = 0;            // its count's flag, to take it back
    std::vector<std::uint32_t> lend_back_;  // lent keys to take back, for this Tick's Out::lend_returns
    std::uint64_t lend_quiet_until_ = 0;    // kLendQuietUs
    std::map<std::uint64_t, Remote> remote_;   // by placement hash, this scene
    std::vector<Gone> gone_;
    std::vector<std::string> give_back_;  // from Drain, for the next Tick's Out
    // Token ids whose Skulltula's key this save holds at 1 (TakenKey): a token the
    // game makes for one of them is taken away as the walk sees it.
    std::set<std::uint64_t> taken_token_ids_;
    // The Gold Skulltula placements whose key is 1 (the same): the Skulltula a
    // walk makes for one of them goes as well.
    std::set<std::uint64_t> taken_skulltulas_;
    // Where those Skulltula stood, by scene: the token our game makes for one
    // carries a guess of its own, and this is the place that finds it.
    std::map<std::string, std::vector<coop::protocol::Vec3>> taken_places_;
    // Gold Skulltulas of this scene by placement hash: where we saw them last.
    std::map<std::uint64_t, coop::protocol::Vec3> skulltulas_;
    std::map<std::uint64_t, std::uint64_t> skulltulas_seen_us_;  // and when, in the last walk it was in
    std::set<std::uint64_t> skulltulas_dead_;  // last seen with life 0 (or none readable)
    // OweToken, by placement: this scene only.
    struct Owed {
        coop::protocol::Vec3 at{};
        std::uint64_t due_us = 0;
        bool made = false;          // asked of the director
        std::uint64_t actor = 0;    // BindMadeToken
        std::string name;           // what is made
    };
    std::map<std::uint64_t, Owed> owed_;
    // A seed's item at each Gold Skulltula of this scene, by placement, as another game named it.
    std::map<std::uint64_t, std::string> seed_items_;
    // Names the seed's items lying at Gold Skulltulas here for the other games, once each and again when asked.
    void TellDrops(std::uint64_t now_us, Out& out);
    // Tokens by scene, then id: where they were. Kept across scene changes,
    // so a token the game makes again on a reload is known.
    std::map<std::string, std::map<std::uint64_t, coop::protocol::Vec3>> token_spots_;
    struct Anchor {
        std::uint64_t address = 0;
        coop::protocol::Vec3 position{};
    };
    std::vector<Anchor> anchors_;  // block base anchors in the last walk
    struct AnchorHold {
        coop::protocol::Vec3 to{};
        std::uint64_t until_us = 0;
    };
    std::map<std::uint64_t, AnchorHold> anchor_holds_;  // by actor address
    // Row 175: block hash by anchor address, once an anchor was found to be that
    // block's own (OwnAnchor); an anchor of another block or a shared grid base
    // is never moved for a block's rest.
    std::map<std::uint64_t, std::uint64_t> anchor_of_;
    // Hits for signs, until our copy is there to take them (by hash).
    std::map<std::uint64_t, std::vector<std::pair<coop::protocol::Vec3, coop::protocol::Vec3>>> hits_;
    // Another player's cut words for signs (SIGN_CUT), until our copy is there (by hash).
    std::map<std::uint64_t, std::vector<coop::protocol::SignWord>> cuts_;
    std::vector<std::pair<std::uint64_t, bool>> went_;  // (time, far) of everything that left lately
    std::vector<coop::protocol::Message> early_;  // for a scene we are not in yet
    std::uint8_t self_ = 0;
    std::optional<coop::protocol::Vec3> player_;  // our Link at the last Tick
    SignProbe probe_;

    mutable std::mutex inbox_mutex_;
    std::vector<coop::protocol::Message> inbox_;
};
// Research, not sync (docs/world.md, "Field grass"): the grass that is not an
// actor is drawn by game::foliage, and its shader reads a buffer named
// SsboGrassCut. Look() follows main+0x4e22540 -> +0xf0 -> +0x338 (the foliage
// scene, as the game's own 0x2c013c0 does) and returns a log line for every
// word that changed in the scene header and in what its SsboGrassCut field
// (scene+0x58, 0x30 bytes) points to, two pointers deep, with where our Link
// stood. Called under LICHII_COOP_DEBUG_OBJECTS only.
// Field grass cuts (docs/world.md, "Field grass"). Every cut the game makes,
// a sword swing or an AI's OneshotTryCutFoliage, is a 0x3c-byte slot it
// queues on the foliage scene (main+0x4e22540 -> +0xf0 -> +0x338): slots at
// scene+0x48, the queue at scene+0x20 (u32 capacity, entries of 16 bytes at
// +0x28: slot pointer, sequence; u64 write index at +0x38). Look() sends our
// new slots as GRASS_CUT. Every game in the same scene makes the others'
// cuts through the game's own queueing call, 0xb80800(module, request),
// which copies the request into a free slot: Step() does that from the svc
// cave. A cut we made comes back in our own queue; it is not sent again.
inline constexpr std::uint64_t kFoliageModule = 0x4e22540;  // main + this: Module*
inline constexpr std::uint64_t kCutFoliage = 0xb80800;      // main + this
inline constexpr std::size_t kCutSlotSize = 0x3c;

class GrassSync {
public:
    using ReadWord = std::function<std::optional<std::uint64_t>(std::uint64_t)>;
    using Slot = std::array<std::uint8_t, kCutSlotSize>;

    // The slot <-> message (the 0.3 at +0x10 is the game's, set on each cut).
    static coop::protocol::GrassCut ToMessage(const Slot& slot, const std::string& scene);
    static Slot ToSlot(const coop::protocol::GrassCut& cut);

    // Objects walk: our own new cuts since the last look, as messages. The
    // first look in a foliage scene only notes where the queue is.
    std::vector<coop::protocol::GrassCut> Look(const ReadWord& read, std::uint64_t main,
                                               const std::string& scene, std::uint64_t now_ms);

    // Network thread: another game's cut, kept to be made while our scene is
    // the same (the scene is set by Look). The server keeps each scene's cuts
    // and sends them again to a game that enters it (docs/world.md).
    void Receive(const coop::protocol::GrassCut& cut);

    // Svc cave (coop_svc.h AddCaller): makes the received cuts, at most
    // kCutsPerFrame a frame. Mallocs its request buffer once.
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call,
                                         std::uint64_t result, std::uint64_t now_ms);

    std::uint64_t Made() const;
    std::vector<std::string> TakeNotes();

private:
    static constexpr std::size_t kCutsPerFrame = 8;
    static constexpr std::size_t kMaxWaiting = coop::protocol::kMaxGrassCuts;
    static constexpr std::uint64_t kEchoMs = 3000;
    static constexpr std::uint64_t kSettleMs = 2000;

    std::optional<CoopPuppet::Call> Next(CoopPuppet::Guest& guest, std::uint64_t now_ms);
    void SetReady(bool ready);

    struct Waiting {
        std::string scene;
        Slot slot;
    };

    mutable std::mutex mutex_;
    // Look's side
    std::uint64_t scene_address_ = 0;
    std::optional<std::uint64_t> last_index_;
    std::string settle_scene_;
    std::uint64_t settle_ms_ = 0;
    // shared
    std::string scene_;
    std::uint64_t main_ = 0;
    std::deque<Waiting> waiting_;
    bool ready_ = false;  // the walk sees our scene's foliage queue
    std::deque<std::pair<std::uint64_t, Slot>> made_;  // (time ms, slot) for the echo
    std::uint64_t made_count_ = 0;
    std::vector<std::string> notes_;
    // Step's side
    std::uint64_t block_ = 0;
    bool allocating_ = false;
    std::uint64_t retry_ms_ = 0;
    std::size_t this_frame_ = 0;
};

class FoliageProbe {
public:
    // Reads 8 bytes of the game's memory; nothing when the address is bad.
    using ReadWord = std::function<std::optional<std::uint64_t>(std::uint64_t)>;

    std::vector<std::string> Look(const ReadWord& read, std::uint64_t main,
                                  const std::optional<std::array<float, 3>>& link);

private:
    struct Block {
        std::uint64_t address = 0;
        std::vector<std::uint64_t> words;
        std::vector<int> changes;  // per word; a word that changes all the time is left out
        int lines = 0;
    };
    void Compare(const ReadWord& read, const std::string& key, std::uint64_t address,
                 std::size_t count, const std::string& where, std::vector<std::string>& out);

    std::uint64_t scene_ = 0;
    std::map<std::string, Block> blocks_;
    int lines_ = 0;
    int calls_ = 0;
};

} // namespace CoopWorld
