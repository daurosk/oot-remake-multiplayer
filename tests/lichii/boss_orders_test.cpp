// SPDX-License-Identifier: GPL-3.0-or-later
// Row 222: one battle manager decides for every game (coop_boss_orders.h).
#include <doctest/doctest.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <optional>
#include <ostream>  // (doctest prints a TileMask)
#include <string>
#include <vector>

#include "coop_boss_orders.h"

using namespace CoopBossOrders;

namespace {

constexpr std::uint64_t kMain = 0x80020000;
constexpr std::uint64_t kKotake = 0x1000000;
constexpr std::uint64_t kKoume = 0x1100000;
constexpr std::uint64_t kNodeKotake = 0x4000000;
constexpr std::uint64_t kNodeKoume = 0x4100000;
constexpr std::uint64_t kBlock = 0x3000000;

class FakeGuest : public CoopPuppet::Guest {
public:
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes.find(address + i);
            o[i] = it == bytes.end() ? 0 : it->second;
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* b = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) {
            bytes[address + i] = b[i];
        }
        return true;
    }
    template <typename T>
    void Put(std::uint64_t address, T value) {
        Write(address, &value, sizeof value);
    }
    template <typename T>
    T Get(std::uint64_t address) {
        T v{};
        Read(address, &v, sizeof v);
        return v;
    }
    // A receive node of `actor`, as the game links it: [[[node + 8] + 8] + 0x1f0].
    void Node(std::uint64_t node, std::uint64_t actor) {
        Put<std::uint64_t>(node + addr::kNodeContext, node + 0x100);
        Put<std::uint64_t>(node + 0x100 + addr::kContextOwner, node + 0x200);
        Put<std::uint64_t>(node + 0x200 + addr::kOwnerActor, actor);
    }
    std::map<std::uint64_t, std::uint8_t> bytes;
};

Payload PayloadOf(std::uint8_t state) {
    Payload p{};
    p[0] = state;
    p[0x14] = 1;  // IsMainMove
    return p;
}

BossOrder Order(std::uint32_t seq, std::uint32_t type, std::uint8_t state) {
    return BossOrder{seq, type, PayloadOf(state)};
}

// Runs one frame of the caller as the runtime does; returns the calls made (each answered with `result`).
std::vector<CoopPuppet::Call> Frame(Table& t, FakeGuest& g, std::uint64_t malloc_result = kBlock) {
    std::vector<CoopPuppet::Call> made;
    auto call = t.Step(g, false, 0, kMain);
    while (call) {
        made.push_back(*call);
        const std::uint64_t result = call->function == kMain + addr::kMalloc ? malloc_result : 1;
        call = t.Step(g, true, result, kMain);
    }
    return made;
}

std::vector<Member> Sisters(Role kotake, Role koume, std::uint8_t owner) {
    return {Member{kKotake, kotake, owner, "Enemy_Kotake"}, Member{kKoume, koume, owner, "Enemy_Koume"}};
}

}  // namespace

TEST_CASE("only the manager's two orders are taken") {
    CHECK(IsOrder(0x70210000u));
    CHECK(IsOrder(0x70210001u));
    CHECK_FALSE(IsOrder(0x70210002u));
    CHECK_FALSE(IsOrder(0x3ddc000eu));  // the sisters' own EnemyCoopWriteBlackboard messages
}

TEST_CASE("the owner's game runs its manager's orders and keeps them for the part's samples") {
    Table t;
    t.SetOn(true);
    const auto members = Sisters(Role::owner, Role::owner, 1);
    t.Publish(members);
    CHECK_FALSE(t.OwnerOrders(kKotake));
    CHECK_FALSE(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(3), false));
    CHECK_FALSE(t.OnReceive(kNodeKotake, kKotake, addr::kTypeInterval, PayloadOf(0), false));
    CHECK_FALSE(t.OnReceive(kNodeKotake, kKotake, 0x3ddc000eu, PayloadOf(9), false));  // not an order: not kept
    const auto mine = t.OwnerOrders(kKotake);
    REQUIRE(mine);
    CHECK(mine->seq == 2);
    REQUIRE(mine->recent.size() == 2);
    CHECK(mine->recent[0] == Order(1, addr::kTypeState, 3));
    CHECK(mine->recent[1].type == addr::kTypeInterval);
    CHECK_FALSE(t.OwnerOrders(kKoume));  // none given yet
    // The newest kMaxBossOrders only.
    for (int i = 0; i < 10; ++i) {
        (void)t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(static_cast<std::uint8_t>(i)), false);
    }
    CHECK(t.OwnerOrders(kKotake)->seq == 12);
    CHECK(t.OwnerOrders(kKotake)->recent.size() == coop::protocol::kMaxBossOrders);
    CHECK(t.OwnerOrders(kKotake)->recent.front().seq == 12 - coop::protocol::kMaxBossOrders + 1);
    CHECK(t.GetCounts().owner_kept == 12);
}

TEST_CASE("off, solo or an unknown actor: every order runs, nothing kept") {
    Table t;
    CHECK_FALSE(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(1), false));  // off
    t.SetOn(true);
    CHECK_FALSE(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(1), false));  // not listed
    CHECK(t.GetCounts().unknown == 1);
    CHECK_FALSE(t.OwnerOrders(kKotake));
}

TEST_CASE("a copy runs its own orders until the owner's come, then skips them and gets the owner's in order") {
    Table t;
    FakeGuest g;
    g.Node(kNodeKotake, kKotake);
    g.Put<std::uint32_t>(kNodeKotake + addr::kNodeLastSender, 0x1234);
    t.SetOn(true);
    const auto members = Sisters(Role::copy, Role::copy, 2);
    t.Publish(members);
    // Before the owner's: its own manager's order runs (and names its node).
    CHECK_FALSE(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(1), false));
    CHECK(t.GetCounts().copy_own_ran == 1);
    CHECK(Frame(t, g).empty());
    // The owner's come: delivered through the game's handler, the oldest first, each once.
    t.Receive(kKotake, BossOrders{2, {Order(1, addr::kTypeState, 5), Order(2, addr::kTypeInterval, 0)}});
    CHECK(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(1), false));  // its own: skipped now
    CHECK(t.GetCounts().copy_skipped == 1);
    auto calls = Frame(t, g);
    REQUIRE(calls.size() == 3);  // the block's malloc, then the two orders
    CHECK(calls[0].function == kMain + addr::kMalloc);
    CHECK(calls[1].function == kMain + addr::kReceive);
    CHECK(calls[1].x[0] == kNodeKotake);
    CHECK(calls[1].x[1] == kBlock);
    CHECK(calls[1].copy_game);
    // The message as the game's handler reads it (the last one written: the interval order).
    CHECK(g.Get<std::uint32_t>(kBlock + addr::kMessageSender) == 0x1234);
    CHECK(g.Get<std::uint32_t>(kBlock + addr::kMessageType) == addr::kTypeInterval);
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kMessagePayload) == kBlock + addr::kBlockPayload);
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kBlockPayload + 0x14) == 1);
    CHECK(t.GetCounts().delivered == 2);
    // The same samples again: nothing more. A newer one: only it.
    t.Receive(kKotake, BossOrders{2, {Order(1, addr::kTypeState, 5), Order(2, addr::kTypeInterval, 0)}});
    CHECK(Frame(t, g).empty());
    t.Receive(kKotake, BossOrders{3, {Order(2, addr::kTypeInterval, 0), Order(3, addr::kTypeState, 7)}});
    calls = Frame(t, g);
    REQUIRE(calls.size() == 1);
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kBlockPayload) == 7);
    CHECK(g.Get<std::uint32_t>(kBlock + addr::kMessageType) == addr::kTypeState);
    // Our own call goes through the wrap and runs.
    CHECK_FALSE(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(7), true));
}

TEST_CASE("a copy whose node is not seen yet waits, one whose node is gone drops its queue") {
    Table t;
    FakeGuest g;
    t.SetOn(true);
    const auto members = Sisters(Role::copy, Role::copy, 2);
    t.Publish(members);
    t.Receive(kKoume, BossOrders{1, {Order(1, addr::kTypeState, 4)}});
    CHECK(Frame(t, g).empty());  // no node yet
    g.Node(kNodeKoume, kKoume);
    CHECK(t.OnReceive(kNodeKoume, kKoume, addr::kTypeState, PayloadOf(1), false));  // names it, skipped
    CHECK(Frame(t, g).size() == 2);  // malloc + the order
    t.Receive(kKoume, BossOrders{2, {Order(1, addr::kTypeState, 4), Order(2, addr::kTypeState, 6)}});
    g.Put<std::uint64_t>(kNodeKoume + 0x200 + addr::kOwnerActor, 0x9999);  // the node now belongs to another actor
    CHECK(Frame(t, g).empty());
    CHECK(t.GetCounts().dropped == 1);
}

TEST_CASE("Plan: everything newer when the list reaches back, else the newest of each type") {
    const BossOrders owner{9, {Order(5, addr::kTypeState, 1), Order(6, addr::kTypeInterval, 0),
                               Order(7, addr::kTypeState, 2), Order(8, addr::kTypeState, 3),
                               Order(9, addr::kTypeInterval, 0)}};
    auto p = Plan(owner, 6);
    REQUIRE(p.size() == 3);
    CHECK(p[0].seq == 7);
    CHECK(p[2].seq == 9);
    p = Plan(owner, 4);  // (reaches back exactly: 5 follows 4)
    CHECK(p.size() == 5);
    p = Plan(owner, 0);  // a start: the newest state (8) and the newest interval (9), in order
    REQUIRE(p.size() == 2);
    CHECK(p[0].seq == 8);
    CHECK(p[1].seq == 9);
    p = Plan(owner, 2);  // a gap (3 and 4 are gone): the same
    REQUIRE(p.size() == 2);
    CHECK(p[0].seq == 8);
    CHECK(Plan(owner, 9).empty());
    CHECK(Plan(BossOrders{}, 0).empty());
}

TEST_CASE("hand-over: made ours, its own manager decides, made a copy, it starts from the new owner's newest") {
    Table t;
    FakeGuest g;
    g.Node(kNodeKotake, kKotake);
    t.SetOn(true);
    auto members = Sisters(Role::copy, Role::copy, 2);
    t.Publish(members);
    CHECK_FALSE(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(1), false));
    t.Receive(kKotake, BossOrders{1, {Order(1, addr::kTypeState, 5)}});
    CHECK(Frame(t, g).size() == 2);
    // Ours now: our own manager's orders run and are kept for our samples.
    members = Sisters(Role::owner, Role::owner, 1);
    t.Publish(members);
    CHECK_FALSE(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(2), false));
    REQUIRE(t.OwnerOrders(kKotake));
    CHECK(t.OwnerOrders(kKotake)->seq == 1);
    t.Receive(kKotake, BossOrders{4, {Order(4, addr::kTypeState, 9)}});  // (an old owner's late sample: ignored)
    CHECK(Frame(t, g).empty());
    // Player 3's now: our own run until its orders come, then its newest of each type.
    members = Sisters(Role::copy, Role::copy, 3);
    t.Publish(members);
    CHECK_FALSE(t.OwnerOrders(kKotake));
    CHECK_FALSE(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(3), false));
    t.Receive(kKotake, BossOrders{30, {Order(28, addr::kTypeInterval, 0), Order(29, addr::kTypeState, 1),
                                       Order(30, addr::kTypeState, 8)}});
    const auto calls = Frame(t, g);
    REQUIRE(calls.size() == 2);  // the interval (28), then the newest state (30)
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kBlockPayload) == 8);
    CHECK(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(3), false));
    // The owner's count going back (another game's, before the walk saw the hand-over): it starts again.
    t.Receive(kKotake, BossOrders{2, {Order(1, addr::kTypeInterval, 0), Order(2, addr::kTypeState, 6)}});
    CHECK(t.GetCounts().restarts == 1);
    CHECK(Frame(t, g).size() == 2);
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kBlockPayload) == 6);
}

TEST_CASE("a malloc that gave nothing is asked again next frame, a frame whose call was not made keeps the order") {
    Table t;
    FakeGuest g;
    g.Node(kNodeKotake, kKotake);
    t.SetOn(true);
    const auto members = Sisters(Role::copy, Role::copy, 2);
    t.Publish(members);
    (void)t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(1), false);
    t.Receive(kKotake, BossOrders{1, {Order(1, addr::kTypeState, 5)}});
    auto calls = Frame(t, g, 0);  // the malloc failed
    CHECK(calls.size() == 1);
    // The deliver asked but not made (the frame's calls ran out): asked again next frame.
    calls = Frame(t, g);
    REQUIRE(calls.size() == 2);
    auto again = t.Step(g, false, 0, kMain);
    CHECK_FALSE(again);  // (delivered already)
    t.Receive(kKotake, BossOrders{2, {Order(1, addr::kTypeState, 5), Order(2, addr::kTypeState, 6)}});
    auto call = t.Step(g, false, 0, kMain);
    REQUIRE(call);
    // Not made: the next frame asks it again.
    call = t.Step(g, false, 0, kMain);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kReceive);
    CHECK_FALSE(t.Step(g, true, 1, kMain));
    CHECK(t.GetCounts().delivered == 2);
}

TEST_CASE("made ours: our manager's skipped orders go into its sister first, and are sent as ours") {
    Table t;
    FakeGuest g;
    g.Node(kNodeKotake, kKotake);
    t.SetOn(true);
    auto members = Sisters(Role::copy, Role::copy, 2);
    t.Publish(members);
    (void)t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(1), false);  // its own, before the owner's
    t.Receive(kKotake, BossOrders{1, {Order(1, addr::kTypeState, 5)}});
    CHECK(Frame(t, g).size() == 2);
    // Our manager goes on in our game; its orders are skipped (the newest of each type kept).
    CHECK(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(2), false));
    CHECK(t.OnReceive(kNodeKotake, kKotake, addr::kTypeInterval, PayloadOf(0), false));
    CHECK(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(3), false));
    members = Sisters(Role::owner, Role::owner, 1);
    t.Publish(members);
    const auto calls = Frame(t, g);
    REQUIRE(calls.size() == 2);  // the interval, then the newest state (the order our manager gave them)
    CHECK(calls[0].x[0] == kNodeKotake);
    CHECK(g.Get<std::uint32_t>(kBlock + addr::kMessageType) == addr::kTypeState);
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kBlockPayload) == 3);
    CHECK(t.GetCounts().replayed == 2);
    const auto mine = t.OwnerOrders(kKotake);
    REQUIRE(mine);
    CHECK(mine->seq == 2);
    CHECK(mine->recent[0].type == addr::kTypeInterval);
    CHECK(mine->recent[1].payload[0] == 3);
    CHECK(Frame(t, g).empty());
    // A copy made a copy of another owner keeps nothing of it.
    members = Sisters(Role::copy, Role::copy, 3);
    t.Publish(members);
    CHECK(Frame(t, g).empty());
}

TEST_CASE("a new game drops the block, the parts and a call in flight, and Reset does the same") {
    constexpr std::uint64_t kMain2 = 0x90020000;
    Table t;
    FakeGuest g;
    g.Node(kNodeKotake, kKotake);
    t.SetOn(true);
    t.Publish(Sisters(Role::copy, Role::copy, 2));
    (void)t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(1), false);
    t.Receive(kKotake, BossOrders{1, {Order(1, addr::kTypeState, 5)}});
    REQUIRE(Frame(t, g).size() == 2);  // the block's malloc, then the order
    // A newer order is being put in when the game changes: its result is the old game's, not counted.
    t.Receive(kKotake, BossOrders{2, {Order(1, addr::kTypeState, 5), Order(2, addr::kTypeState, 6)}});
    auto call = t.Step(g, false, 0, kMain);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kReceive);
    CHECK_FALSE(t.Step(g, true, 1, kMain2));
    CHECK(t.GetCounts().delivered == 1);
    // The new game's sisters: the old block is never written again, a new one is asked first.
    g.bytes.clear();
    g.Node(kNodeKotake, kKotake);
    t.Publish(Sisters(Role::copy, Role::copy, 2));
    (void)t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(1), false);
    t.Receive(kKotake, BossOrders{1, {Order(1, addr::kTypeState, 9)}});
    call = t.Step(g, false, 0, kMain2);
    REQUIRE(call);
    CHECK(call->function == kMain2 + addr::kMalloc);
    constexpr std::uint64_t kBlock2 = 0x3100000;
    call = t.Step(g, true, kBlock2, kMain2);
    REQUIRE(call);
    CHECK(call->function == kMain2 + addr::kReceive);
    CHECK(call->x[1] == kBlock2);
    CHECK(g.Get<std::uint32_t>(kBlock + addr::kMessageType) == 0);  // (nothing written to the old block)
    // Reset (a new game process): the same, and the counts start again.
    t.Reset();
    CHECK(t.GetCounts().delivered == 0);
    t.Publish(Sisters(Role::copy, Role::copy, 2));
    (void)t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(1), false);
    t.Receive(kKotake, BossOrders{1, {Order(1, addr::kTypeState, 9)}});
    call = t.Step(g, false, 0, kMain2);
    REQUIRE(call);
    CHECK(call->function == kMain2 + addr::kMalloc);
}

// ---- Ganondorf's floor tiles (P3, design-boss-sync-adult2 r4-r6) ----

namespace {

constexpr std::uint64_t kGanon = 0x2000000;
constexpr std::uint64_t kNodeGanon = 0x4200000;

std::uint64_t TileNode(std::size_t i) { return 0x5000000 + i * 0x1000; }
std::uint64_t TileActor(std::size_t i) { return 0x6000000 + i * 0x1000; }

Member Ganon(Role role, std::uint8_t owner) { return Member{kGanon, role, owner, std::string(kTileBoss)}; }

// His enter: a mark to every tile (in `hashes` order: tile i has hashes[i]), then a frame fixes the ranks.
void Sweep(Table& t, FakeGuest& g, const std::vector<std::uint64_t>& hashes) {
    for (std::size_t i = 0; i < hashes.size(); ++i) {
        g.Node(TileNode(i), TileActor(i));
        CHECK_FALSE(t.OnTileReceive(TileNode(i), TileActor(i), addr::kTypeTileMark, hashes[i], false));
    }
    (void)Frame(t, g);
}

std::vector<std::uint64_t> Hashes(std::size_t n) {  // tile i has hash 0x1000 + i: rank i
    std::vector<std::uint64_t> h;
    for (std::size_t i = 0; i < n; ++i) {
        h.push_back(0x1000 + i);
    }
    return h;
}

bool Fall(Table& t, std::size_t i, bool own_call = false) {
    return t.OnTileReceive(TileNode(i), TileActor(i), addr::kTypeTileFall, 0, own_call);
}

TileMask MaskOf(std::initializer_list<std::size_t> bits) {
    TileMask m;
    for (const std::size_t b : bits) {
        m.set(b);
    }
    return m;
}

TileMask MaskOf(const BossOrders& o) {
    std::uint8_t n = 0;
    std::uint8_t fold = 0;
    TileMask m;
    TileOfPayload(o.recent.back().payload, n, fold, m);
    return m;
}

// The owner's order as a game with the same sweep sends it.
BossOrders TileOrders(std::uint32_t seq, const std::vector<std::uint64_t>& hashes, const TileMask& mask) {
    std::vector<std::uint64_t> sorted = hashes;
    std::sort(sorted.begin(), sorted.end());
    std::uint8_t fold = 0;
    for (const std::uint64_t h : sorted) {
        for (int b = 0; b < 8; ++b) {
            fold = static_cast<std::uint8_t>(fold ^ (h >> (8 * b)));
        }
    }
    BossOrders o;
    o.seq = seq;
    o.recent.push_back(BossOrder{seq, addr::kTypeTileFall,
                                 TilePayload(static_cast<std::uint8_t>(hashes.size()), fold, mask)});
    return o;
}

// The tiles a frame put in (by rank: tile i has rank i with Hashes()).
std::vector<std::uint64_t> TileCalls(const std::vector<CoopPuppet::Call>& calls) {
    std::vector<std::uint64_t> nodes;
    for (const CoopPuppet::Call& c : calls) {
        if (c.function == kMain + addr::kTileReceive) {
            nodes.push_back(c.x[0]);
        }
    }
    return nodes;
}

bool AnyNote(Table& t, const std::string& part) {
    for (const std::string& n : t.TakeNotes()) {
        if (n.find(part) != std::string::npos) {
            return true;
        }
    }
    return false;
}

}  // namespace

TEST_CASE("floor tiles: the mask's 22 bytes are n, fold and 160 bits") {
    const TileMask m = MaskOf({0, 7, 8, 159});
    const Payload p = TilePayload(160, 0xab, m);
    CHECK(p[0] == 160);
    CHECK(p[1] == 0xab);
    CHECK(p[2] == 0x81);
    CHECK(p[3] == 0x01);
    CHECK(p[21] == 0x80);
    std::uint8_t n = 0;
    std::uint8_t fold = 0;
    TileMask back;
    TileOfPayload(p, n, fold, back);
    CHECK(n == 160);
    CHECK(fold == 0xab);
    CHECK(back == m);
    CHECK(IsTileMessage(addr::kTypeTileFall));
    CHECK(IsTileMessage(addr::kTypeTileMark));
    CHECK_FALSE(IsTileMessage(addr::kTypeState));
    CHECK_FALSE(IsOrder(addr::kTypeTileFall));
}

TEST_CASE("floor tiles: ranks by hash, not by mark order, the owner's fall runs, sets its bit and sends the mask") {
    Table t;
    FakeGuest g;
    t.SetOn(true);
    const std::vector<Member> members{Ganon(Role::owner, 1)};
    t.Publish(members);
    Sweep(t, g, {50, 10, 40, 20, 30});  // ranks: tile 1 (10) 0, tile 3 (20) 1, tile 4 (30) 2, tile 2 (40) 3, tile 0 4
    CHECK_FALSE(t.OwnerOrders(kGanon));
    CHECK_FALSE(Fall(t, 3));
    auto mine = t.OwnerOrders(kGanon);
    REQUIRE(mine);
    CHECK(mine->seq == 1);
    REQUIRE(mine->recent.size() == 1);
    CHECK(mine->recent[0].type == addr::kTypeTileFall);
    CHECK(mine->recent[0].payload[0] == 5);
    CHECK(MaskOf(*mine) == MaskOf({1}));
    CHECK_FALSE(Fall(t, 3));  // the same tile again: nothing new
    CHECK(t.OwnerOrders(kGanon)->seq == 1);
    CHECK_FALSE(Fall(t, 0));
    mine = t.OwnerOrders(kGanon);
    CHECK(mine->seq == 2);
    CHECK(mine->recent.size() == 1);  // replaced, not appended: the newest is a superset
    CHECK(MaskOf(*mine) == MaskOf({1, 4}));
    CHECK(t.GetCounts().owner_kept == 2);
    CHECK_FALSE(t.OnTileReceive(TileNode(9), TileActor(9), addr::kTypeTileFall, 0, false));  // not swept: runs
    CHECK(t.OwnerOrders(kGanon)->seq == 2);
}

TEST_CASE("floor tiles T1: Ganondorf's entry carries only tiles, an order to it runs, the sisters' list is theirs") {
    Table t;
    FakeGuest g;
    t.SetOn(true);
    std::vector<Member> members = Sisters(Role::owner, Role::owner, 1);
    members.push_back(Ganon(Role::owner, 1));
    t.Publish(members);
    Sweep(t, g, Hashes(4));
    CHECK_FALSE(Fall(t, 2));
    (void)t.TakeNotes();
    for (int i = 0; i < 6; ++i) {
        CHECK_FALSE(t.OnReceive(kNodeGanon, kGanon, addr::kTypeState, PayloadOf(1), false));
    }
    CHECK(t.GetCounts().unknown == 6);
    int said = 0;
    for (const std::string& n : t.TakeNotes()) {
        said += n.find("an order to a tile entry: ran") != std::string::npos ? 1 : 0;
    }
    CHECK(said == 1);
    const auto mine = t.OwnerOrders(kGanon);
    REQUIRE(mine);
    CHECK(mine->seq == 1);
    REQUIRE(mine->recent.size() == 1);
    CHECK(mine->recent[0].type == addr::kTypeTileFall);
    for (int i = 0; i < 12; ++i) {
        (void)t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(static_cast<std::uint8_t>(i)), false);
    }
    const auto sister = t.OwnerOrders(kKotake);
    REQUIRE(sister);
    CHECK(sister->seq == 12);
    CHECK(sister->recent.size() == coop::protocol::kMaxBossOrders);
    for (const BossOrder& o : sister->recent) {
        CHECK(o.type == addr::kTypeState);
    }
}

TEST_CASE("floor tiles T2: a copy takes the owner's mask without Plan, skips its own falls, puts a burst of 12 in") {
    Table t;
    FakeGuest g;
    t.SetOn(true);
    const std::vector<Member> members{Ganon(Role::copy, 2)};
    t.Publish(members);
    const auto hashes = Hashes(16);
    Sweep(t, g, hashes);
    CHECK_FALSE(Fall(t, 14));  // before the owner's: our own runs
    CHECK(t.GetCounts().copy_own_ran == 1);
    t.Receive(kGanon, TileOrders(3, hashes, MaskOf({0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11})));
    CHECK(t.GetCounts().restarts == 0);
    CHECK(Fall(t, 15));  // now our own MetaAI's fall is skipped
    CHECK_FALSE(Fall(t, 15, true));  // our own delivery always runs
    const auto calls = Frame(t, g);
    REQUIRE(calls.size() == 13);  // the block's malloc, then all 12 (old Plan: 1 or none)
    CHECK(calls[0].function == kMain + addr::kMalloc);
    const auto nodes = TileCalls(calls);
    REQUIRE(nodes.size() == 12);
    for (std::size_t i = 0; i < 12; ++i) {
        CHECK(nodes[i] == TileNode(i));
    }
    for (const CoopPuppet::Call& c : calls) {
        if (c.function == kMain + addr::kTileReceive) {
            CHECK(c.copy_game);  // the own-call mark: the wrap lets it run
            CHECK(c.x[1] == kBlock);
        }
    }
    CHECK(TileCalls(Frame(t, g)).empty());  // each once
    CHECK(t.GetCounts().delivered == 12);
    // An order to the sisters' handler is never made for him.
    for (const CoopPuppet::Call& c : calls) {
        CHECK(c.function != kMain + addr::kReceive);
    }
}

TEST_CASE("floor tiles: a mark always runs, and a fall with no Ganondorf listed runs") {
    Table t;
    FakeGuest g;
    t.SetOn(true);
    Sweep(t, g, Hashes(3));
    CHECK_FALSE(Fall(t, 1));
    CHECK(t.GetCounts().unknown == 1);
    const std::vector<Member> members{Ganon(Role::copy, 2)};
    t.Publish(members);
    t.Receive(kGanon, TileOrders(1, Hashes(3), MaskOf({0})));
    CHECK(Fall(t, 2));
    CHECK_FALSE(t.OnTileReceive(TileNode(0), TileActor(0), addr::kTypeTileMark, 0x1000, false));  // (a new sweep)
}

TEST_CASE("floor tiles T3: the owner's count going back restarts, delivered is kept, a new sweep takes it again") {
    Table t;
    FakeGuest g;
    t.SetOn(true);
    const std::vector<Member> members{Ganon(Role::copy, 2)};
    t.Publish(members);
    const auto hashes = Hashes(8);
    Sweep(t, g, hashes);
    t.Receive(kGanon, TileOrders(40, hashes, MaskOf({0, 1, 2, 3, 4, 5})));
    CHECK(TileCalls(Frame(t, g)).size() == 6);
    (void)t.TakeNotes();
    t.Receive(kGanon, TileOrders(1, hashes, MaskOf({2})));
    CHECK(t.GetCounts().restarts == 1);
    CHECK(AnyNote(t, "count went back"));
    CHECK(TileCalls(Frame(t, g)).empty());  // 2 fell already
    t.Receive(kGanon, TileOrders(40, hashes, MaskOf({0, 1, 2, 3, 4, 5})));  // 40 > 1: taken; all delivered
    CHECK(TileCalls(Frame(t, g)).empty());
    CHECK(t.GetCounts().restarts == 1);
    t.Receive(kGanon, TileOrders(41, hashes, MaskOf({0, 1, 2, 3, 4, 5, 6})));
    CHECK(TileCalls(Frame(t, g)) == std::vector<std::uint64_t>{TileNode(6)});
    t.Receive(kGanon, TileOrders(41, hashes, MaskOf({0, 1, 2, 3, 4, 5, 6, 7})));  // the same seq: nothing
    CHECK(TileCalls(Frame(t, g)).empty());
    Sweep(t, g, hashes);  // his next enter: a new gen (tile_seq 0, delivered cleared)
    t.Receive(kGanon, TileOrders(41, hashes, MaskOf({0, 1, 2, 3, 4, 5, 6})));
    CHECK(TileCalls(Frame(t, g)).size() == 7);
}

TEST_CASE("floor tiles T4 + hand-over: made ours, the copy's mask is sent at once (seq on) and the rest put in") {
    Table t;
    FakeGuest g;
    t.SetOn(true);
    std::vector<Member> members{Ganon(Role::owner, 1)};
    t.Publish(members);
    const auto hashes = Hashes(10);
    Sweep(t, g, hashes);
    for (std::size_t i = 0; i < 7; ++i) {
        CHECK_FALSE(Fall(t, i));
    }
    CHECK(t.OwnerOrders(kGanon)->seq == 7);
    members = {Ganon(Role::copy, 2)};
    t.Publish(members);  // made a copy: the new owner's mask is put in whole
    CHECK_FALSE(t.OwnerOrders(kGanon));
    t.Receive(kGanon, TileOrders(1, hashes, MaskOf({0, 1})));
    CHECK(TileCalls(Frame(t, g)).size() == 2);
    t.Receive(kGanon, TileOrders(2, hashes, MaskOf({0, 1, 2, 3, 4, 5, 6, 7})));
    (void)t.TakeNotes();
    members = {Ganon(Role::owner, 2)};
    t.Publish(members);  // made ours before 2..7 were put in
    const auto mine = t.OwnerOrders(kGanon);
    REQUIRE(mine);
    CHECK(mine->seq == 8);  // mine.seq + 1, not 1
    CHECK(mine->recent.size() == 1);
    CHECK(MaskOf(*mine) == MaskOf({0, 1, 2, 3, 4, 5, 6, 7}));
    const auto nodes = TileCalls(Frame(t, g));
    REQUIRE(nodes.size() == 6);  // put in here as the owner
    CHECK(nodes.front() == TileNode(2));
    CHECK(nodes.back() == TileNode(7));
    CHECK_FALSE(Fall(t, 9));  // ours: our own falls run and are sent
    CHECK(MaskOf(*t.OwnerOrders(kGanon)) == MaskOf({0, 1, 2, 3, 4, 5, 6, 7, 9}));
    CHECK(t.OwnerOrders(kGanon)->seq == 9);
}

TEST_CASE("floor tiles: made ours with another sweep's mask keeps only what fell here") {
    Table t;
    FakeGuest g;
    t.SetOn(true);
    std::vector<Member> members{Ganon(Role::copy, 2)};
    t.Publish(members);
    Sweep(t, g, Hashes(6));
    CHECK_FALSE(Fall(t, 4));  // own, before the owner's
    t.Receive(kGanon, TileOrders(3, Hashes(7), MaskOf({0, 1})));  // its sweep is not ours
    CHECK(AnyNote(t, "sweep differs"));
    CHECK(TileCalls(Frame(t, g)).empty());
    CHECK_FALSE(Fall(t, 5));  // not taken: our own still run
    members = {Ganon(Role::owner, 2)};
    t.Publish(members);
    CHECK(MaskOf(*t.OwnerOrders(kGanon)) == MaskOf({4, 5}));
    CHECK(TileCalls(Frame(t, g)).empty());  // they fell here already
}

TEST_CASE("floor tiles: a sweep that is not sound is not synced (161 tiles, a zero hash, a twice-seen hash)") {
    for (int kind = 0; kind < 3; ++kind) {
        CAPTURE(kind);
        Table t;
        FakeGuest g;
        t.SetOn(true);
        std::vector<Member> members{Ganon(Role::owner, 1)};
        t.Publish(members);
        std::vector<std::uint64_t> hashes = Hashes(kind == 0 ? 161 : 5);
        if (kind == 1) {
            hashes[2] = 0;
        } else if (kind == 2) {
            hashes[3] = hashes[1];
        }
        Sweep(t, g, hashes);
        CHECK(AnyNote(t, "sweep fault"));
        for (std::size_t i = 0; i < 4; ++i) {
            CHECK_FALSE(Fall(t, i));
        }
        CHECK_FALSE(t.OwnerOrders(kGanon));  // no tile order ever
        // A copy with that sweep given a valid-looking order: nothing put in, its own falls run.
        members = {Ganon(Role::copy, 2)};
        t.Publish(members);
        t.Receive(kGanon, TileOrders(5, hashes, MaskOf({0, 1})));
        CHECK(TileCalls(Frame(t, g)).empty());
        CHECK_FALSE(Fall(t, 0));
    }
}

TEST_CASE("floor tiles: a new sweep ends the old mask (owner and copy), a call in flight of the old one sets nothing") {
    Table t;
    FakeGuest g;
    t.SetOn(true);
    std::vector<Member> members{Ganon(Role::owner, 1)};
    t.Publish(members);
    const auto hashes = Hashes(5);
    Sweep(t, g, hashes);
    CHECK_FALSE(Fall(t, 3));
    CHECK(t.OwnerOrders(kGanon)->seq == 1);
    Sweep(t, g, hashes);  // his next enter
    CHECK_FALSE(t.OwnerOrders(kGanon));  // the old mask never rides the new sweep's samples
    CHECK_FALSE(Fall(t, 1));
    CHECK(t.OwnerOrders(kGanon)->seq == 2);  // the count goes on
    CHECK(MaskOf(*t.OwnerOrders(kGanon)) == MaskOf({1}));
    // A copy: the tile in flight when the next sweep starts.
    members = {Ganon(Role::copy, 2)};
    t.Publish(members);
    t.Receive(kGanon, TileOrders(9, hashes, MaskOf({0})));
    auto call = t.Step(g, false, 0, kMain);
    REQUIRE(call);
    call = t.Step(g, true, kBlock, kMain);  // the malloc's answer: now the tile
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kTileReceive);
    const auto before = t.GetCounts().delivered;
    CHECK_FALSE(t.OnTileReceive(TileNode(0), TileActor(0), addr::kTypeTileMark, hashes[0], false));  // new sweep
    CHECK_FALSE(t.Step(g, true, 1, kMain));  // (the new sweep is not fixed yet)
    CHECK(t.GetCounts().delivered == before);
    for (std::size_t i = 1; i < hashes.size(); ++i) {
        (void)t.OnTileReceive(TileNode(i), TileActor(i), addr::kTypeTileMark, hashes[i], false);
    }
    (void)Frame(t, g);
    t.Receive(kGanon, TileOrders(9, hashes, MaskOf({0})));  // taken again in the new sweep
    CHECK(TileCalls(Frame(t, g)) == std::vector<std::uint64_t>{TileNode(0)});
}

TEST_CASE("floor tiles: death/continue or the room entered again: new tile nodes with the same hashes are a new sweep, cleared") {
    // Review CHANGE 1 (049ddc3c9 kept the old tiles: every hash twice, "sweep fault", the retried fight never synced).
    Table t;
    FakeGuest g;
    t.SetOn(true);
    std::vector<Member> members{Ganon(Role::copy, 2)};
    t.Publish(members);
    const auto hashes = Hashes(4);
    Sweep(t, g, hashes);  // nodes A, ranks fixed
    (void)t.TakeNotes();
    const auto node_b = [](std::size_t i) { return TileNode(i) + 0x800; };
    const auto actor_b = [](std::size_t i) { return TileActor(i) + 0x800; };
    for (std::size_t i = 0; i < hashes.size(); ++i) {  // the reloaded room: new actors, the same placement hashes
        g.Node(node_b(i), actor_b(i));
        CHECK_FALSE(t.OnTileReceive(node_b(i), actor_b(i), addr::kTypeTileMark, hashes[i], false));
    }
    (void)Frame(t, g);
    CHECK_FALSE(AnyNote(t, "sweep fault"));
    t.Receive(kGanon, TileOrders(1, hashes, MaskOf({0, 2})));  // the owner's (4, fold): ours again
    CHECK(TileCalls(Frame(t, g)) == std::vector<std::uint64_t>{node_b(0), node_b(2)});
    CHECK(t.GetCounts().restarts == 0);

    // The heap gives a new tile an old tile's node: the first mark still clears, so nothing old mixes in.
    for (std::size_t i = 0; i < hashes.size(); ++i) {
        const std::uint64_t node = i == 1 ? node_b(3) : TileNode(i) + 0x400;  // tile 1 at an old node of tile 3
        const std::uint64_t actor = TileActor(i) + 0x400;
        g.Node(node, actor);
        CHECK_FALSE(t.OnTileReceive(node, actor, addr::kTypeTileMark, hashes[i], false));
    }
    (void)Frame(t, g);
    CHECK_FALSE(AnyNote(t, "sweep fault"));
    t.Receive(kGanon, TileOrders(2, hashes, MaskOf({1})));
    CHECK(TileCalls(Frame(t, g)) == std::vector<std::uint64_t>{node_b(3)});

    // The owner: the retried fight's falls are synced (a mask of the new sweep's n and fold).
    members = {Ganon(Role::owner, 1)};
    t.Publish(members);
    for (std::size_t i = 0; i < hashes.size(); ++i) {
        g.Node(TileNode(i), TileActor(i));
        CHECK_FALSE(t.OnTileReceive(TileNode(i), TileActor(i), addr::kTypeTileMark, hashes[i], false));
    }
    (void)Frame(t, g);
    CHECK_FALSE(AnyNote(t, "sweep fault"));
    CHECK_FALSE(Fall(t, 2));
    const auto mine = t.OwnerOrders(kGanon);
    REQUIRE(mine);
    std::uint8_t n = 0;
    std::uint8_t fold = 0;
    TileMask m;
    TileOfPayload(mine->recent.back().payload, n, fold, m);
    CHECK(n == 4);
    CHECK(m == MaskOf({2}));
    CHECK(mine->recent.back().payload == TileOrders(mine->seq, hashes, MaskOf({2})).recent.back().payload);
}

TEST_CASE("floor tiles T5: put in through the tile's own node and actor, a node no longer its is dropped") {
    Table t;
    FakeGuest g;
    t.SetOn(true);
    const std::vector<Member> members{Ganon(Role::copy, 2)};
    t.Publish(members);
    const auto hashes = Hashes(4);
    Sweep(t, g, hashes);
    g.Put<std::uint32_t>(TileNode(1) + addr::kNodeLastSender, 0x1234);  // (the sisters' layout: never read here)
    g.Node(TileNode(0), 0x7777000);  // tile 0's node is another actor's now
    t.Receive(kGanon, TileOrders(2, hashes, MaskOf({0, 1})));
    (void)t.TakeNotes();
    CHECK(Frame(t, g).empty());  // tile 0: lost, no call; the next bit next frame
    const auto calls = Frame(t, g);
    const auto nodes = TileCalls(calls);
    REQUIRE(nodes == std::vector<std::uint64_t>{TileNode(1)});  // without Ganondorf's own node ever seen
    CHECK(t.GetCounts().dropped == 1);
    CHECK(AnyNote(t, "floor tile node gone"));
    CHECK(g.Get<std::uint32_t>(kBlock + addr::kMessageSender) == 0xffffffffu);
    CHECK(g.Get<std::uint32_t>(kBlock + addr::kMessageType) == addr::kTypeTileFall);
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kMessagePayload) == kBlock + addr::kBlockPayload);
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kBlockPayload) == 0);
    for (const CoopPuppet::Call& c : calls) {
        if (c.function == kMain + addr::kTileReceive) {
            CHECK(c.x[0] == TileNode(1));
            CHECK(c.copy_game);
        }
    }
    CHECK(TileCalls(Frame(t, g)).empty());  // the lost one is not tried again
    // The wrap sees our own call (copy_game -> t_own_call) and lets the handler run.
    CHECK_FALSE(Fall(t, 1, true));
}

TEST_CASE("floor tiles: an old copy's Plan takes nothing of a tile order") {
    BossOrders o;
    o.seq = 1;
    o.recent.push_back(BossOrder{1, addr::kTypeTileFall, TilePayload(3, 0, MaskOf({0}))});
    CHECK(Plan(o, 0).empty());
}

// design-boss-part-targets S4 (phase 3): the deciding game is the part's ROOT's owner's.
namespace {
constexpr std::uint64_t kManager = 0x1200000;
Member PartOf(std::uint64_t actor, const char* name, Role root_role, Role part_role, std::uint8_t root_owner,
              std::uint8_t index) {
    return Member{actor, root_role, root_owner, name, part_role, kManager, index};
}
}  // namespace

TEST_CASE("S4: root ours (part ours or a copy): our manager's orders run, kept per part, sent in the root's samples") {
    for (const Role part_role : {Role::owner, Role::copy}) {
        INFO(static_cast<int>(part_role));
        Table t;
        t.SetOn(true);
        const std::vector<Member> members{PartOf(kKotake, "Enemy_Kotake", Role::owner, part_role, 1, 1),
                                          PartOf(kKoume, "Enemy_Koume", Role::owner, part_role, 1, 0)};
        t.Publish(members);
        CHECK_FALSE(t.RootOrders(kManager));  // none given yet
        CHECK_FALSE(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(3), false));
        CHECK_FALSE(t.OnReceive(kNodeKoume, kKoume, addr::kTypeInterval, PayloadOf(0), false));
        CHECK_FALSE(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(4), false));
        const auto root = t.RootOrders(kManager);
        REQUIRE(root);
        REQUIRE(root->parts.size() == 2);
        CHECK(root->parts[0].to == 0);  // by part index
        CHECK(root->parts[0].orders.seq == 1);
        CHECK(root->parts[1].to == 1);
        CHECK(root->parts[1].orders.seq == 2);
        CHECK(root->parts[1].orders.recent.back() == Order(2, addr::kTypeState, 4));
        // Component 23 too (the part's own samples: sent only by the part's owner, as today).
        CHECK(t.OwnerOrders(kKotake));
        CHECK_FALSE(t.RootOrders(kKotake));  // a part is no root
        CHECK(t.GetCounts().owner_kept == 3);
        const auto notes = t.TakeNotes();
        const std::string want = std::string("orders: Enemy_Kotake root ours part ") +
                                 (part_role == Role::owner ? "ours" : "copy") + ": kept";
        CHECK(std::count(notes.begin(), notes.end(), want) == 1);  // once per entry, verb and roles
    }
}

TEST_CASE("S4: root a copy, part ours: our manager's orders run until the root owner's come, then those are put in") {
    Table t;
    FakeGuest g;
    g.Node(kNodeKotake, kKotake);
    t.SetOn(true);
    const std::vector<Member> members{PartOf(kKotake, "Enemy_Kotake", Role::copy, Role::owner, 2, 1)};
    t.Publish(members);
    CHECK_FALSE(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(1), false));  // before: ours runs
    CHECK_FALSE(t.OwnerOrders(kKotake));  // the decider is the root's game: nothing of ours is sent
    CHECK_FALSE(t.RootOrders(kManager));
    // Another root's orders, or another part index: not ours to take.
    t.ReceiveRoot(0x9999, coop::protocol::BossPartOrders{{{1, BossOrders{1, {Order(1, addr::kTypeState, 5)}}}}});
    t.ReceiveRoot(kManager, coop::protocol::BossPartOrders{{{0, BossOrders{1, {Order(1, addr::kTypeState, 5)}}}}});
    CHECK(Frame(t, g).empty());
    t.ReceiveRoot(kManager, coop::protocol::BossPartOrders{
                                {{0, BossOrders{1, {Order(1, addr::kTypeState, 9)}}},
                                 {1, BossOrders{2, {Order(1, addr::kTypeState, 5), Order(2, addr::kTypeInterval, 0)}}}}});
    CHECK(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(1), false));  // ours: skipped now
    auto calls = Frame(t, g);
    REQUIRE(calls.size() == 3);  // malloc + the two orders, in order
    CHECK(g.Get<std::uint32_t>(kBlock + addr::kMessageType) == addr::kTypeInterval);
    // The same orders by component 23 as well (a part whose owner is its root's): taking both is taking one.
    t.Receive(kKotake, BossOrders{2, {Order(1, addr::kTypeState, 5), Order(2, addr::kTypeInterval, 0)}});
    CHECK(Frame(t, g).empty());
    CHECK(t.GetCounts().delivered == 2);
    const auto notes = t.TakeNotes();
    CHECK(std::count(notes.begin(), notes.end(), std::string("orders: Enemy_Kotake root copy part ours: skipped")) == 1);
    CHECK(std::count(notes.begin(), notes.end(), std::string("orders: Enemy_Kotake root copy part ours: put in")) == 1);
}

TEST_CASE("S4: root a copy, part a copy: as today, by component 23 or the root's samples") {
    Table t;
    FakeGuest g;
    g.Node(kNodeKoume, kKoume);
    t.SetOn(true);
    const std::vector<Member> members{PartOf(kKoume, "Enemy_Koume", Role::copy, Role::copy, 2, 0)};
    t.Publish(members);
    CHECK_FALSE(t.OnReceive(kNodeKoume, kKoume, addr::kTypeState, PayloadOf(1), false));  // names its node, runs
    t.Receive(kKoume, BossOrders{1, {Order(1, addr::kTypeState, 5)}});
    t.ReceiveRoot(kManager, coop::protocol::BossPartOrders{{{0, BossOrders{1, {Order(1, addr::kTypeState, 5)}}}}});
    CHECK(Frame(t, g).size() == 2);  // malloc + the one order, once
    CHECK(t.OnReceive(kNodeKoume, kKoume, addr::kTypeState, PayloadOf(1), false));
}

TEST_CASE("S4: the decider changes with the root's owner: a hand-over of the root restarts the part's entry") {
    Table t;
    t.SetOn(true);
    std::vector<Member> members{PartOf(kKotake, "Enemy_Kotake", Role::owner, Role::owner, 1, 1)};
    t.Publish(members);
    CHECK_FALSE(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(1), false));
    REQUIRE(t.RootOrders(kManager));
    members[0] = PartOf(kKotake, "Enemy_Kotake", Role::copy, Role::owner, 2, 1);  // the root went to player 2
    t.Publish(members);
    CHECK_FALSE(t.RootOrders(kManager));  // no longer ours to send
    CHECK_FALSE(t.OnReceive(kNodeKotake, kKotake, addr::kTypeState, PayloadOf(1), false));  // runs until theirs come
}

TEST_CASE("S4: Ganondorf's tiles entry never goes into the root's part orders") {
    Table t;
    t.SetOn(true);
    const std::vector<Member> members{Member{0x2000000, Role::owner, 1, std::string(kTileBoss), Role::owner, kManager, 0}};
    t.Publish(members);
    CHECK_FALSE(t.OnReceive(0x5000000, 0x2000000, addr::kTypeState, PayloadOf(1), false));
    CHECK_FALSE(t.RootOrders(kManager));
}
