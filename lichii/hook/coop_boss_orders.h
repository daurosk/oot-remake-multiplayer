// SPDX-License-Identifier: GPL-3.0-or-later
//
// One battle manager decides for every game (row 222, Twinrova; docs/dungeons-boss.md "Battle manager orders").
// No emulator code: tested in tests/lichii/boss_orders_test.cpp.
//
// Twinrova's fight is run by a third actor, Enemy_KotakeKoumeBattleManager (the group's root; no BSA, no Life). Its
// AI node ExecuteKotakeKoumeBattleManagerAI picks the fight from its own game's Link and tells each sister what to do
// through the game's message manager (main+0x379740): message 0x70210000 (battle state, roll type, attack start
// place, main move) and 0x70210001 (under the interval threshold). Each sister's ExecuteKotakeKoumeReceiveMessageProc
// takes them in its message handler, main+0x2723f80 (x0 the node, x1 the message), and writes them into its
// blackboard; the sisters' action sequences branch on those keys. So in every game the sisters' battle state came
// from that game's own manager, and the native boss sync (coop_boss_native.h) carried only their verbs: a copy's
// verbs were the owner's but its battle state its own manager's, and after a hand-over the new owner's sisters
// could start an attack that waited for an order their manager never gave (held in the attack).
//
// The handler is wrapped (Hookshot's hook table, HOS_COOP_WRAP_BOSS_ORDER, patch 0036):
// - the owner's game lets each order run and keeps it here; it goes out in that sister's own samples
//   (OBJECT_SAMPLE component 23, coop::protocol::BossOrders);
// - a copy game skips its own manager's orders once the owner's first has come, and puts the owner's orders
//   into its sister through the same handler, called by our caller on the game's calc thread, in the owner's
//   order, each once. Its sisters then live the owner's battle state.
// Until the owner's first order comes (a new copy, an older owner) the copy's own orders run, as before.
// Hand-over: the new owner's own manager decides from then on. Its own orders were skipped while it was a copy, so it
// believes its sisters took orders they never did (its next order may wait for a state it thinks it gave): made
// ours, its newest skipped order of each type is put into its sister first (and sent, as any order of ours), so the
// sisters stand where the manager that now decides thinks they do. A game that became a copy starts again from the
// new owner's newest order of each type.
//
// Ganondorf's floor tiles (P3, design-boss-sync-adult2 r4-r6) ride the same carrier with a meaning of their own: his
// entry is a tiles entry (never mixed with orders). His MetaAI marks every floor tile at his enter (a sweep: ranks by
// placement hash, the same in every game) and drops some of them on its own (each game's MetaAI picks near its own
// Link). The tile handler is wrapped (patch 0081, wrap 11): the owner's falls run and set their bit in one mask, sent as
// his one order (the newest mask is a superset); a copy takes the newest mask whose sweep (n, fold) is its own, skips
// its own falls from then on and puts each tile of the mask in through the tile's handler, once. A sweep that is not
// sound (no tile, more than 160, a zero or a twice-seen hash) is not synced: every game's own falls run, as before.
#pragma once

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/messages.hpp"
#include "coop_caller_orders.h"
#include "coop_puppet.h"

namespace CoopBossOrders {

using coop::protocol::BossOrder;
using coop::protocol::BossOrders;
using Payload = std::array<std::uint8_t, coop::protocol::kBossOrderPayload>;

namespace addr {
// The sisters' message handler (ExecuteKotakeKoumeReceiveMessageProc, vtable main+0x49a8568, slot 39), build e0f3ccfa.
inline constexpr std::uint64_t kReceive = 0x2723f80;  // main+
// The message it reads: +0 the sender's actor id (u32), +4 the type, +0x10 a pointer to the payload.
inline constexpr std::uint64_t kMessageSender = 0x0;
inline constexpr std::uint64_t kMessageType = 0x4;
inline constexpr std::uint64_t kMessagePayload = 0x10;
// Our block in guest memory (made once with the game's malloc): the message, then the payload after it.
inline constexpr std::uint64_t kBlockPayload = 0x20;
inline constexpr std::size_t kBlockSize = 0x40;
inline constexpr std::uint64_t kMalloc = 0x14c6c90;  // main+, as coop_boss_native.h
// The node's actor: [[[node + 8] + 8] + 0x1f0] (main+0x974b10, the AI node's actor getter).
inline constexpr std::uint64_t kNodeContext = 0x8;
inline constexpr std::uint64_t kContextOwner = 0x8;
inline constexpr std::uint64_t kOwnerActor = 0x1f0;
// The sender id the handler kept from the last message (main+0x2fa43d0 writes node+0x40+8).
inline constexpr std::uint64_t kNodeLastSender = 0x48;
// The two orders (main+0x2fa43d0 takes both: type & ~1).
inline constexpr std::uint32_t kTypeState = 0x70210000;
inline constexpr std::uint32_t kTypeInterval = 0x70210001;
// Ganondorf's floor tiles (P3): the tile node ExecuteInsideGanonCastleBrokenFloorAI (vtable main+0x49a6db8, slot 39)
// takes his MetaAI's messages here (ExecuteDungeonBossGanondorfMetaAI sends both). x0 the tile's node, x1 the message.
// 0x57ce0001 (mark, once per tile at his enter, main+0x2698b60): node+0x4c = 1, the payload u32 to the actor. 0x57ce0000
// (fall, from his update, main+0x2699bb0): only while node+0x4c <= 1, reads nothing of the message but +4 (main+0x2718fa0:
// effect, 'Alert', timer 60 + 5 * rand of the game's global xorshift, node+0x4c = 2); its update then drops the tile.
// The tile node's actor is [[[node + 8] + 8] + 0x1f0], as the sisters' (main+0x2718fc0).
inline constexpr std::uint64_t kTileReceive = 0x2718ee0;  // main+
inline constexpr std::uint32_t kTypeTileFall = 0x57ce0000;
inline constexpr std::uint32_t kTypeTileMark = 0x57ce0001;
// A tile's placement hash, as the walk reads it (coop_objects.cpp kActorPlacement / kPlacementHash).
inline constexpr std::uint64_t kActorPlacement = 0x3d8;
inline constexpr std::uint64_t kPlacementHash = 0x88;
}  // namespace addr

constexpr bool IsOrder(std::uint32_t type) { return (type & ~1u) == addr::kTypeState; }
constexpr bool IsTileMessage(std::uint32_t type) { return (type & ~1u) == addr::kTypeTileFall; }

// The one boss whose comp 23 carries the floor tiles (his entry is a tiles entry; every other one carries orders).
inline constexpr std::string_view kTileBoss = "Enemy_DungeonBoss_Ganondorf";

// The fallen tiles of one sweep as one order (type kTypeTileFall; the wire's 22 bytes, format unchanged):
// byte 0 n (tiles in the owner's sweep, 1..160), byte 1 fold (XOR of every byte of the sorted hashes), bytes 2-21 the
// mask, bit i = the tile of hash rank i fell in the owner's game.
inline constexpr std::size_t kMaxTiles = 160;
using TileMask = std::bitset<kMaxTiles>;
Payload TilePayload(std::uint8_t n, std::uint8_t fold, const TileMask& mask);
void TileOfPayload(const Payload& p, std::uint8_t& n, std::uint8_t& fold, TileMask& mask);

enum class Role : std::uint8_t { owner, copy };

// A boss part the walk saw this round (coop_objects.cpp, with the native boss list).
// S4 (design-boss-part-targets): the deciding game is the part's ROOT's owner's. `role` and `owner` are the
// decider's (the root's owner when the walk found its root, OrdersRoot; else the part's own), `part_role` the part's
// own. Today every part's owner is its root's, so the two roles agree; an own_owner part (phase 4) can be ours while
// its root is a copy: its own manager's orders are then skipped once the root owner's have come (ReceiveRoot).
struct Member {
    std::uint64_t actor = 0;
    Role role = Role::owner;
    std::uint8_t owner = 0;  // the deciding player's number (a new one: the copy starts again)
    std::string name;
    Role part_role = Role::owner;               // the part's own role (the probe line's "part ours|copy")
    std::uint64_t root = 0;                     // its root's actor in the walk (0: none found)
    std::optional<std::uint8_t> part_index{};   // its place in the root's part-name list (OrdersPartIndex)
};

struct Counts {
    std::uint64_t owner_kept = 0;     // orders our own manager gave our part (sent)
    std::uint64_t copy_skipped = 0;   // a copy's own manager's orders not run (the owner's come)
    std::uint64_t copy_own_ran = 0;   // a copy's own orders run before the owner's first came
    std::uint64_t delivered = 0;      // owner's orders put into a copy
    std::uint64_t dropped = 0;        // owner's orders dropped (too many queued, or the part's node is gone)
    std::uint64_t restarts = 0;       // a copy started again from the owner's newest orders (new owner, or a gap)
    std::uint64_t unknown = 0;        // an order to an actor that is no synced part (solo, or not seen yet): ran
    std::uint64_t replayed = 0;       // made ours: our manager's skipped orders put into its sister (and sent)
};

// The planner, without game memory: which of the owner's orders a copy puts in next (tested).
// `delivered`: the newest seq already put in (0: none since a start). Returns the orders to put in, in order: all
// newer than `delivered` when the owner's list reaches back to it, else (a start, or a gap the list no longer
// covers) the newest order of each type, so the copy takes the owner's current battle state once.
std::vector<BossOrder> Plan(const BossOrders& owner, std::uint32_t delivered);

class Table {
public:
    static constexpr int kCallerOrder = CoopCallerOrders::kBossOrders;
    static constexpr std::size_t kMaxQueued = 16;

    void SetOn(bool on);
    bool On() const;

    // The walk's parts this round. A part no longer listed is forgotten; a role or owner change starts it again.
    void Publish(std::span<const Member> members);

    // The wrap (phase 0) of the handler, on the game's thread: `node` is x0, `actor` its actor (0: not read),
    // `type` and `payload` the message's. True: skip it (the game's handler does not run; x0 1). `own_call`: our
    // caller's own delivery (always runs).
    bool OnReceive(std::uint64_t node, std::uint64_t actor, std::uint32_t type, const Payload& payload,
                   bool own_call);

    // Ours: the orders our manager gave this part, for its samples (nothing: none, or not ours). Component 23: sent
    // while the part is ours too (a part's samples are its owner's), so an older reader loses nothing.
    std::optional<BossOrders> OwnerOrders(std::uint64_t actor) const;
    // S4: a root of ours: the orders our game gave each of its parts (those with a part_index, never a tiles entry),
    // for the root's samples (component 32). Nothing: no such part has an order.
    std::optional<coop::protocol::BossPartOrders> RootOrders(std::uint64_t root) const;
    // S4: a root's copy: its owner's orders to its parts (component 32), each to the part of that root with that
    // part_index, as Receive (the same seqs as component 23: taking both is taking one).
    void ReceiveRoot(std::uint64_t root, const coop::protocol::BossPartOrders& orders);

    // The tile wrap (phase 0, patch 0081 wrap 11) of a floor tile's handler: `node` x0, `actor` the tile's actor,
    // `hash` its placement hash (read for a mark only). A mark always runs and feeds this game's sweep. A fall: ours
    // (the owner's game) runs and sets the tile's bit; a copy's own fall is skipped (true) once a matching owner mask
    // came, else it runs. Our own delivery (own_call), an unknown boss or an unswept tile: runs.
    bool OnTileReceive(std::uint64_t node, std::uint64_t actor, std::uint32_t type, std::uint64_t hash, bool own_call);
    // A copy's: the owner's orders from its samples (coop_objects_sync.cpp BossOrdersIn).
    void Receive(std::uint64_t actor, const BossOrders& orders);

    // The caller (coop_callers.h contract): the owner's orders put into our copies, through the game's handler.
    std::optional<CoopPuppet::Call> Step(CoopPuppet::Guest& guest, bool after_call, std::uint64_t result,
                                         std::uint64_t main_base);

    // A new game process (coop_objects.cpp, as the boss table's): every part, the block (its heap's) and any call
    // in flight are dropped. Step does the same itself when main_base changes.
    void Reset();

    Counts GetCounts() const;
    std::vector<std::string> TakeNotes();

private:
    enum class Kind : std::uint8_t { orders, tiles };
    struct Entry {
        Member member;
        Kind kind = Kind::orders;         // fixed when the entry is made: tiles for kTileBoss, else orders
        std::uint64_t node = 0;           // its receive node, as the wrap saw it (0: not seen yet)
        BossOrders mine;                  // ours: what our manager gave it (seq never goes back in this game)
        bool owner_came = false;          // a copy: the owner's orders have come (its own are skipped)
        std::uint32_t delivered = 0;      // a copy: the newest owner seq put in (0: start again)
        std::uint32_t queued_up_to = 0;   // a copy: the newest owner seq queued
        std::deque<BossOrder> queue;      // a copy: the owner's orders to put in, oldest first
        std::vector<BossOrder> own_skipped;  // a copy: our own manager's newest skipped order of each type, in order
        std::deque<BossOrder> replay;     // made ours: those, to put in (and keep as ours) before anything else
        // A tiles entry (all of it belongs to (entry, tile_gen); cleared on a new sweep gen and on a hand-over):
        std::uint32_t tile_gen = 0;       // the sweep gen the state below is of
        std::uint32_t tile_seq = 0;       // a copy: the seq of the owner's last tile order taken (0: none)
        bool tile_came = false;           // a copy: a matching owner mask came (our own falls are skipped)
        TileMask mine_mask;               // ours: the tiles fallen here (sent as one order)
        TileMask recv;                    // a copy: the owner's newest mask taken
        TileMask tiles_done;              // put in through the tile's handler
        TileMask own_ran;                 // a copy: our own falls that ran before tile_came
        TileMask carry;                   // made ours: what we had and had not put in yet (delivered as owner)
        TileMask lost;                    // the tile's node was no longer its: not tried again
        bool noted_tile_order = false;    // "an order to a tile entry" said
        bool noted_tile_type = false;     // "a type other than the fall" said
        bool noted_differs = false;       // (per gen)
        bool noted_lost = false;          // (per gen)
        std::uint8_t noted_verbs = 0;     // S4: the Verbs whose probe line was said (cleared when a role changes)
    };
    // This game's sweep of the floor tiles (the marks of one enter of Ganondorf), owning the masks' lifetime.
    struct Tile {
        std::uint64_t node = 0;
        std::uint64_t actor = 0;
        std::uint64_t hash = 0;
    };
    struct Sweep {
        enum class Status : std::uint8_t { building, ok, fault };
        std::uint32_t gen = 0;
        std::vector<Tile> tiles;  // ok: sorted by hash (index = rank)
        Status status = Status::building;
        std::uint8_t n = 0;
        std::uint8_t fold = 0;
        std::uint64_t last_mark_frame = 0;
        bool noted_fault = false;
    };
    void Note(std::string text);
    // S4's probe line, `orders: <part> root <ours|copy> part <ours|copy>: <what>`, once per entry, verb and roles.
    enum Verb : std::uint8_t { kKept = 1, kSkipped = 2, kPutIn = 4 };
    void NoteVerb(Entry& e, Verb verb);
    void ReceiveEntry(Entry& e, const BossOrders& orders);  // (mutex_ held)
    void Forget(Entry& e);
    void DropGame();  // (mutex_ held)
    static bool NodeIsOf(CoopPuppet::Guest& guest, std::uint64_t node, std::uint64_t actor);
    // Tiles (mutex_ held).
    void MarkTile(std::uint64_t node, std::uint64_t actor, std::uint64_t hash);
    void FinishSweep();
    void NewSweep();  // gen + 1, table cleared
    void SyncGen(Entry& e);
    void ClearTiles(Entry& e);
    void PushTiles(Entry& e);
    void ReceiveTiles(Entry& e, const BossOrders& orders);
    void TileHandOver(Entry& e, const Member& m);
    Entry* TileEntry();
    int RankOf(std::uint64_t node) const;
    std::optional<CoopPuppet::Call> MallocCall(std::uint64_t main_base);
    bool WriteBlock(CoopPuppet::Guest& guest, std::uint32_t sender, std::uint32_t type, const Payload& payload);

    mutable std::mutex mutex_;
    bool on_ = false;
    std::map<std::uint64_t, Entry> entries_;  // by actor
    Counts counts_{};
    std::vector<std::string> notes_;
    // Our block in guest memory and the call in flight.
    std::uint64_t main_base_ = 0;  // the game our block and nodes are of
    std::uint64_t block_ = 0;
    bool allocating_ = false;
    bool malloc_failed_ = false;  // this frame's malloc gave nothing: asked again next frame
    enum class Pending : std::uint8_t { none, malloc, deliver, tile } pending_ = Pending::none;
    std::uint64_t pending_actor_ = 0;
    bool pending_replay_ = false;
    std::uint32_t pending_tile_gen_ = 0;
    std::size_t pending_tile_bit_ = 0;
    Sweep sweep_;
    std::uint64_t frame_ = 0;  // Step's frames (a sweep's ranks are fixed the frame after its last mark)
    bool noted_no_tile_entry_ = false;
};

Table& TheTable();

}  // namespace CoopBossOrders
