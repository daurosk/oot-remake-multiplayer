// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <functional>
#include <tuple>
#include <limits>
#include <map>
#include <string>
#include <thread>

#include "../../lichii/hook/coop_morpha_ride.h"
#include "coop_boss_native.h"
#include "coop_boss_tail.h"
#include "coop_boss_watch.h"
#include "coop_hit_window.h"

using namespace CoopBossNative;

namespace {

constexpr std::uint64_t kMain = 0x80020000;
constexpr std::uint64_t kActor = 0x1000000;
constexpr std::uint64_t kBsa = 0x2000000;
constexpr std::uint64_t kBlock = 0x3000000;
constexpr std::uint64_t kNode = 0x4000000;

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
    T Get(std::uint64_t address) {
        T v{};
        Read(address, &v, sizeof v);
        return v;
    }
    std::map<std::uint64_t, std::uint8_t> bytes;
};

// A request as the game's ExecuteBSASetActionVerb node makes it.
Request GameRequest(std::int32_t verb, std::uint64_t node, bool place = true) {
    Request r{};
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float p0[3] = {place ? 10.0f : nan, 2.0f, -3.0f};
    std::memcpy(r.data() + addr::kReqPlaces, p0, 12);
    std::memcpy(r.data() + addr::kReqPlaces + 12, &nan, 4);
    std::memcpy(r.data() + addr::kReqPlaces + 24, &nan, 4);
    const std::uint32_t k1 = addr::kKind, k2 = addr::kKind2, k3 = addr::kKind3;
    std::memcpy(r.data() + addr::kReqKind, &k1, 4);
    std::memcpy(r.data() + addr::kReqKind2, &k2, 4);
    std::memcpy(r.data() + addr::kReqExtra, &nan, 4);
    std::memcpy(r.data() + addr::kReqExtra + 4, &nan, 4);
    std::memcpy(r.data() + addr::kReqKind3, &k3, 4);
    const std::int32_t slot = 0;
    const std::uint16_t flags = 0x100;
    std::memcpy(r.data() + addr::kReqSlot, &slot, 4);
    std::memcpy(r.data() + addr::kReqVerb, &verb, 4);
    std::memcpy(r.data() + addr::kReqFlags, &flags, 2);
    std::memcpy(r.data() + addr::kReqNode, &node, 8);
    return r;
}

Boss Gohma(Role role, std::uint8_t owner = 2) {
    return Boss{kActor, kBsa, role, "Enemy_DungeonBoss_Gohma", owner};
}

} // namespace

TEST_CASE("native boss: a request turns into the protocol's action and back") {
    const Request r = GameRequest(7, kNode);
    bool plug = true;
    const auto a = ActionFromRequest(r, &plug);
    REQUIRE(a);
    CHECK_FALSE(plug);
    CHECK(a->verb == 7);
    CHECK(a->flags == 0x100);
    REQUIRE(a->places[0]);
    CHECK((*a->places[0])[0] == 10.0f);
    CHECK_FALSE(a->places[1]);
    CHECK_FALSE(a->extra);
    // Back: the same bytes as the game's, with the node we name.
    const Request back = RequestFromAction(*a, kNode);
    CHECK(ActionFromRequest(back) == a);
    CHECK(std::memcmp(back.data() + addr::kReqKind, r.data() + addr::kReqKind, 0x58 - addr::kReqKind) == 0);
    std::uint64_t node = 0;
    std::memcpy(&node, back.data() + addr::kReqNode, 8);
    CHECK(node == kNode);
    // Not the game's request words: nothing.
    Request odd = r;
    odd[addr::kReqKind] = 5;
    CHECK_FALSE(ActionFromRequest(odd));
}

TEST_CASE("native boss: the owner keeps its changes and sends them") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::owner)});
    CHECK_FALSE(t.OwnerState(kActor));  // nothing before its first change
    CHECK_FALSE(t.OnBrainVerb(kBsa, 3, false, false));  // the owner's game always runs its own
    auto s = t.OwnerState(kActor);
    REQUIRE(s);
    CHECK(s->brain_verb == 3);
    CHECK(s->seq == 1);
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false));
    s = t.OwnerState(kActor);
    REQUIRE(s);
    CHECK(s->seq == 2);
    REQUIRE(s->action);
    CHECK(s->action->verb == 9);
    // Not a boss: left alone.
    CHECK_FALSE(t.OnBrainVerb(kBsa + 8, 1, false, false));
    CHECK(t.Totals().owner_brain == 1);
    CHECK(t.Totals().owner_action == 1);
}

TEST_CASE("native boss: a copy runs as before until the owner's state comes, then takes only the owner's") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    CHECK_FALSE(t.OnBrainVerb(kBsa, 2, false, false));  // no owner's state yet
    t.Receive(kActor, BossBsa{5, 4, std::nullopt, {}});
    CHECK(t.OnBrainVerb(kBsa, 2, false, false));   // its own: skipped
    CHECK_FALSE(t.OnBrainVerb(kBsa, 4, true, true));  // our call: runs
    CHECK(t.Totals().copy_skipped == 1);
    // The caller puts the owner's brain verb in through the game's function.
    FakeGuest g;
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[0] == kBsa);
    CHECK(c->x[1] == 4);
    CHECK(c->x[2] == 1);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.Totals().brain_applied == 1);
    const std::int32_t took = 4;  // (the game took it; left at 0, row 523's zero rule would put it again)
    g.Write(kBsa + addr::kBsaBrainVerb, &took, 4);
    // The same state again (each sample has it): nothing new.
    t.Receive(kActor, BossBsa{5, 4, std::nullopt, {}});
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    // Already at that verb in the game: no call.
    const std::int32_t at = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    t.Receive(kActor, BossBsa{6, 6, std::nullopt, {}});
    CHECK_FALSE(t.Step(g, false, 0, kMain));
}

// design-copy-no-node-ask-0142: a copy whose own AI names no node waits kNoNodeGraceSteps from its first wait, then
// asks the owner's move with node 0 (the game's own node-less ask, main+0xc3290); a node it names later is used.
TEST_CASE("native boss: a copy's action waits the grace for its own node, then asks with node 0, then with its node") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    BossAction a = *ActionFromRequest(GameRequest(11, 0xdead));
    t.Receive(kActor, BossBsa{1, 2, a, {}});
    FakeGuest g;
    const std::int32_t verb = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &verb, 4);  // (brain verb already the owner's)
    for (std::uint64_t i = 0; i < Table::kNoNodeGraceSteps; ++i) {
        CHECK_FALSE(t.Step(g, false, 0, kMain));  // no node of its own seen yet: waits
    }
    CHECK(t.Totals().action_waiting == Table::kNoNodeGraceSteps);
    CHECK(t.Totals().action_no_node == 0);
    auto c = t.Step(g, false, 0, kMain);  // the grace is over: a block for the request
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kMalloc);
    c = t.Step(g, true, kBlock, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 11);
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == addr::kNoNode);  // node 0, never the owner's
    CHECK(t.Totals().action_no_node == 1);
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    CHECK(t.Totals().action_applied == 1);
    int said = 0;
    for (const std::string& n : t.TakeNotes()) {
        said += n.find("asked as the game's node-less ask") != std::string::npos ? 1 : 0;
    }
    CHECK(said == 1);
    // The owner's next move goes in at once (the grace was paid), still node 0: no wait.
    const std::uint64_t waited = t.Totals().action_waiting;
    BossAction b = *ActionFromRequest(GameRequest(13, 0xdead));
    t.Receive(kActor, BossBsa{2, 2, b, {BossChange{2, b}}});
    c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 13);
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == addr::kNoNode);
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    CHECK(t.Totals().action_waiting == waited);
    CHECK(t.Totals().action_no_node == 2);
    for (const std::string& n : t.TakeNotes()) {
        CHECK(n.find("asked as the game's node-less ask") == std::string::npos);  // noted once per entry
    }
    // Its AI names a node: the next move asks with it.
    CHECK(t.OnActionVerb(kBsa, GameRequest(12, kNode), true, false));
    a = *ActionFromRequest(GameRequest(11, 0xdead));
    t.Receive(kActor, BossBsa{3, 2, a, {BossChange{3, a}}});
    c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == kNode);
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    CHECK(t.Totals().action_no_node == 2);
}

TEST_CASE("native boss: a copy's action waits for its own node, then is asked with the owner's values") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    BossAction a = *ActionFromRequest(GameRequest(11, 0xdead));
    t.Receive(kActor, BossBsa{1, 2, a, {}});
    FakeGuest g;
    const std::int32_t verb = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &verb, 4);  // (brain verb already the owner's)
    CHECK_FALSE(t.Step(g, false, 0, kMain));  // no node of its own seen yet (within the grace)
    CHECK(t.Totals().action_waiting == 1);
    // design-copy-no-node-ask-0142: a node learnt within the grace goes in with that node (as before).
    for (std::uint64_t i = 0; i + 2 < Table::kNoNodeGraceSteps; ++i) {
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    // The copy's own AI asks (skipped): its node is learnt.
    CHECK(t.OnActionVerb(kBsa, GameRequest(12, kNode), true, false));
    auto c = t.Step(g, false, 0, kMain);  // first a block for the request
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kMalloc);
    CHECK(c->x[0] == addr::kBlockSize);
    c = t.Step(g, true, kBlock, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(c->x[0] == kBsa);
    CHECK(c->x[1] == kBlock);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 11);
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == kNode);  // the copy's own node, not the owner's
    CHECK(std::isnan(g.Get<float>(kBlock + addr::kReqPlaces + 12)));
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.Totals().action_applied == 1);
    CHECK(t.Totals().action_no_node == 0);
}

TEST_CASE("native boss: a hand-over keeps the state, and switches off leave the game alone") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{8, 4, std::nullopt, {}});
    t.Publish({Gohma(Role::owner)});  // the boss is ours now
    CHECK_FALSE(t.OnBrainVerb(kBsa, 5, false, false));  // our game runs it
    auto s = t.OwnerState(kActor);
    REQUIRE(s);
    CHECK(s->seq == 9);  // counts on from the owner's: the others see it as new
    CHECK(s->brain_verb == 5);
    // Back to a copy: waits for the new owner's state again.
    t.Publish({Gohma(Role::copy)});
    CHECK_FALSE(t.OnBrainVerb(kBsa, 1, false, false));
    // A boss gone from the walk is forgotten.
    t.Publish({});
    CHECK_FALSE(t.OwnerState(kActor));
    // Off: nothing kept, nothing skipped.
    Table off;
    off.SetOn(false, true);
    off.Publish({Gohma(Role::owner)});
    off.OnBrainVerb(kBsa, 3, false, false);
    CHECK_FALSE(off.OwnerState(kActor));
    CHECK_FALSE(off.ActionsOn());
    // Brain verbs on, actions off: actions are neither kept nor skipped.
    Table brain;
    brain.SetOn(true, false);
    brain.Publish({Gohma(Role::copy)});
    brain.Receive(kActor, BossBsa{1, 2, std::nullopt, {}});
    CHECK_FALSE(brain.OnActionVerb(kBsa, GameRequest(3, kNode), true, false));
    CHECK(brain.OnBrainVerb(kBsa, 3, false, false));
}

TEST_CASE("native boss: the request block is asked again for a new game, not for a new scene") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.OnActionVerb(kBsa, GameRequest(12, kNode), true, false);  // (its node; no owner's state yet: runs)
    t.Receive(kActor, BossBsa{1, 2, *ActionFromRequest(GameRequest(11, 0)), {}});
    FakeGuest g;
    const std::int32_t verb = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &verb, 4);
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kMalloc);
    REQUIRE(t.Step(g, true, kBlock, kMain));  // the action, from the block
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    // A new owner's action in the same game: the same block.
    t.Receive(kActor, BossBsa{2, 2, *ActionFromRequest(GameRequest(13, 0)), {}});
    c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(c->x[1] == kBlock);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    // Another game (main moved): a block of its own first.
    t.Receive(kActor, BossBsa{3, 2, *ActionFromRequest(GameRequest(14, 0)), {}});
    c = t.Step(g, false, 0, kMain + 0x100000);
    REQUIRE(c);
    CHECK(c->function == kMain + 0x100000 + addr::kMalloc);
    CHECK(addr::kActionTaken == 0);  // (a skipped request answers as a taken one: hookshot's wrap 5)
}

TEST_CASE("native boss (probe 3 f-19): the wraps wait for a busy table, never let a copy's own change run") {
    // The walk's Publish, Receive and our caller's Step hold the table on other threads. A wrap that gave up on a
    // busy table let the copy's own AI ask run (Twinrova's copy left the owner's fire attack for its own Fly_Start)
    // and left an owner's change unsent.
    Table copy;
    copy.SetOn(true, true);
    copy.Publish({Gohma(Role::copy)});
    copy.Receive(kActor, BossBsa{1, 4, std::nullopt, {}});
    Table owner;
    owner.SetOn(true, true);
    owner.Publish({Gohma(Role::owner)});
    std::atomic<bool> done{false};
    std::thread other([&] {
        std::uint32_t seq = 2;
        while (!done.load()) {
            copy.Receive(kActor, BossBsa{seq++, 4, std::nullopt, {}});
            (void)copy.Totals();
            (void)owner.Totals();
        }
    });
    constexpr int kAsks = 2000;
    int copy_ran = 0, owner_skipped = 0;
    for (int i = 0; i < kAsks; ++i) {
        copy_ran += copy.OnActionVerb(kBsa, GameRequest(12, kNode), i == 0, false) ? 0 : 1;
        copy_ran += copy.OnBrainVerb(kBsa, 2, false, false) ? 0 : 1;
        copy_ran += copy.CopyMakes("Enemy_DungeonBoss_Gohma") ? 0 : 1;
        owner_skipped += owner.OnActionVerb(kBsa, GameRequest(12, kNode), i == 0, false) ? 1 : 0;
    }
    done = true;
    other.join();
    CHECK(copy_ran == 0);  // every own change of the copy skipped, every own minion stopped
    CHECK(owner_skipped == 0);
    CHECK(copy.Totals().copy_skipped == 2u * kAsks);
    CHECK(owner.Totals().owner_action == static_cast<std::uint64_t>(kAsks));  // every owner's ask kept to send
}

TEST_CASE("native boss: a boss body dead before its outro runs its own death on a copy (Twinrova's sisters)") {
    // Probe 3 run 20261123-092928: Koume and Kotake died mid-fight (no outro); their copies' own death flow (which
    // starts the fusion event) was skipped, so neither game fused.
    Table t;
    t.SetOn(true, true);
    Boss koume{kActor, kBsa, Role::copy, "Enemy_DungeonBoss_Koume", 2};
    t.Publish({koume});
    t.Receive(kActor, BossBsa{1, 4, std::nullopt, {}});
    CHECK(t.OnActionVerb(kBsa, GameRequest(141, kNode), true, false));  // alive: its own change skipped
    koume.own_death = PlainDeath(0, true);
    t.Publish({koume});
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(141, kNode), false, false));  // dead here: its own death runs
    CHECK_FALSE(t.OnBrainVerb(kBsa, 7, true, false));
    t.SetDying({});  // (the room's outro list, empty: not the fight's end) keeps it
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(141, kNode), false, false));
    CHECK(t.Totals().body_deaths == 1);
    const auto notes = t.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) { return n.find("dead here") != n.npos; }));
    // Back from life 0 (a part that grows back): the owner's verbs again, after a short own time.
    koume.own_death = false;
    t.Publish({koume});
    CHECK(t.Totals().body_deaths == 1);
    // A boss we own that dies: nothing changes for the wraps (our game runs it anyway).
    Table ours;
    ours.SetOn(true, true);
    Boss own{kActor, kBsa, Role::owner, "Enemy_DungeonBoss_Koume", 2};
    own.own_death = true;
    ours.Publish({own});
    CHECK_FALSE(ours.OnActionVerb(kBsa, GameRequest(141, kNode), true, false));
    CHECK(ours.Totals().body_deaths == 0);
}

TEST_CASE("native boss: a boss body back from its death (a Bongo Bongo hand) takes the owner's verbs and is held again") {
    constexpr std::uint64_t kLife = 0x7000000;
    Table t;
    t.SetOn(true, true);
    Boss hand{kActor, kBsa, Role::copy, "Enemy_DungeonBoss_BongoBongo_LeftHand", 2, kLife};
    t.Publish({hand});
    t.Receive(kActor, BossBsa{1, 4, std::nullopt, {}});
    CHECK(t.HeldLifeStep(kLife, 3, 5) == 2);  // alive: never dies of our hits
    hand.owner_dead = true;  // the owner's hand down (its life 0 in the owner's samples)
    hand.own_death = PlainDeath(0, true);
    t.Publish({hand});
    CHECK(t.HeldLifeStep(kLife, 3, 5) == 5);  // released: dies with the owner's
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false));  // its own fall and regrowth run
    hand.owner_dead = false;  // grown back in the owner's game
    hand.own_death = PlainDeath(3, false);
    t.Publish({hand});
    CHECK(t.HeldLifeStep(kLife, 3, 5) == 2);  // held again, not finished by its next hit
    CHECK(t.HeldLifeStep(kLife, 3, 1) == 1);
    // After a short own time (kAfterEventSteps) it takes the owner's verbs again.
    FakeGuest g;
    for (std::uint64_t i = 0; i <= Table::kAfterEventSteps; ++i) {
        (void)t.Step(g, false, 0, kMain);
    }
    CHECK(t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false));
}

TEST_CASE("native boss: every boss and mini-boss body dead here runs its own death on a copy") {
    for (const char* name : {"Enemy_DungeonBoss_Kotake", "Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_Volvagia",
                             "Enemy_DungeonBoss_Barinade_Jellyfish", "Enemy_MiddleBoss_Stalfos",
                             "Enemy_MiddleBoss_Lizalfos"}) {
        CAPTURE(name);
        Table t;
        t.SetOn(true, true);
        Boss b{kActor, kBsa, Role::copy, name, 2};
        t.Publish({b});
        t.Receive(kActor, BossBsa{1, 4, std::nullopt, {}});
        FakeGuest g;
        for (std::uint64_t i = 0; i <= Table::kStartSteps; ++i) {
            (void)t.Step(g, false, 0, kMain);  // (the owner's state put in: phase 6, no own start)
        }
        CHECK(t.OnBrainVerb(kBsa, 9, true, false));
        b.own_death = PlainDeath(0, false);  // its life 0 read here
        t.Publish({b});
        CHECK_FALSE(t.OnBrainVerb(kBsa, 9, true, false));
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(141, kNode), true, false));
        CHECK(t.Totals().body_deaths == 1);
    }
}

TEST_CASE("native boss: a copy boss's own minion is not made, the owner's own is") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Boss{kActor, kBsa, Role::copy, "Enemy_DungeonBoss_Dodongo"}});
    CHECK_FALSE(t.CopyMakes("Enemy_DungeonBoss_Dodongo"));  // no owner's verbs yet: as before
    t.Receive(kActor, BossBsa{1, 2, std::nullopt, {}});
    CHECK(t.CopyMakes("Enemy_DungeonBoss_Dodongo"));
    CHECK_FALSE(t.CopyMakes("Enemy_DungeonBoss_Gohma"));
    CHECK_FALSE(t.CopyMakes(""));  // (no minion)
    CHECK(t.Totals().minions_stopped == 1);
    t.Publish({Boss{kActor, kBsa, Role::owner, "Enemy_DungeonBoss_Dodongo"}});
    CHECK_FALSE(t.CopyMakes("Enemy_DungeonBoss_Dodongo"));
}

namespace {

BossBsa WithRecent(std::uint32_t from, std::uint32_t to) {
    // The owner's changes from..to, brain verbs 100 + seq (the state: the last).
    BossBsa s;
    s.seq = to;
    s.brain_verb = static_cast<std::int32_t>(100 + to);
    for (std::uint32_t q = from; q <= to; ++q) {
        s.recent.push_back(BossChange{q, BossBrain{static_cast<std::int32_t>(100 + q), false}});
    }
    return s;
}

std::vector<std::uint64_t> BrainCalls(Table& t, FakeGuest& g) {
    std::vector<std::uint64_t> verbs;
    for (auto c = t.Step(g, false, 0, kMain); c; c = t.Step(g, true, 0, kMain)) {
        REQUIRE(c->function == kMain + addr::kSetBrainVerb);
        verbs.push_back(c->x[1]);
        const auto v = static_cast<std::int32_t>(c->x[1]);  // (the game takes it: row 523's zero rule sees no 0)
        g.Write(kBsa + addr::kBsaBrainVerb, &v, 4);
    }
    return verbs;
}

} // namespace

TEST_CASE("native boss: the owner sends its newest changes in order, the action's changed bit with them") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::owner)});
    t.OnBrainVerb(kBsa, 1, true, false);
    t.OnActionVerb(kBsa, GameRequest(5, kNode), false, false);
    auto s = t.OwnerState(kActor);
    REQUIRE(s);
    REQUIRE(s->recent.size() == 2);
    CHECK(s->recent[0].seq == 1);
    CHECK(std::get<BossBrain>(s->recent[0].what) == BossBrain{1, true});
    CHECK(s->recent[1].seq == 2);
    CHECK(std::get<BossAction>(s->recent[1].what).verb == 5);
    CHECK_FALSE(std::get<BossAction>(s->recent[1].what).changed);
    CHECK_FALSE(s->action->changed);
    // Only the newest kMaxBossChanges are held.
    for (int i = 0; i < 20; ++i) {
        t.OnBrainVerb(kBsa, 10 + i, false, false);
    }
    s = t.OwnerState(kActor);
    REQUIRE(s);
    CHECK(s->seq == 22);
    REQUIRE(s->recent.size() == coop::protocol::kMaxBossChanges);
    CHECK(s->recent.front().seq == 22 - coop::protocol::kMaxBossChanges + 1);
    CHECK(s->recent.back().seq == 22);
    CHECK(s->brain_verb == 29);
}

TEST_CASE("native boss: a copy makes every owner's change once, in order, across lost samples") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    FakeGuest g;
    t.Receive(kActor, WithRecent(1, 1));
    CHECK(BrainCalls(t, g) == std::vector<std::uint64_t>{101});  // first: the state now
    t.Receive(kActor, WithRecent(1, 3));
    CHECK(BrainCalls(t, g) == std::vector<std::uint64_t>{102, 103});
    // Samples with 4 and 5 were lost; this one still holds them.
    t.Receive(kActor, WithRecent(2, 6));
    CHECK(BrainCalls(t, g) == std::vector<std::uint64_t>{104, 105, 106});
    // An older sample after a newer one: nothing again.
    t.Receive(kActor, WithRecent(1, 5));
    CHECK(BrainCalls(t, g).empty());
    CHECK(t.Totals().resyncs == 0);
    // More lost than a sample holds: from the state now, once.
    t.Receive(kActor, WithRecent(12, 19));
    CHECK(BrainCalls(t, g) == std::vector<std::uint64_t>{119});
    CHECK(t.Totals().resyncs == 1);
    // A new owner (player 3 after 2), its count smaller: from its state now.
    t.Publish({Gohma(Role::copy, 3)});
    t.Receive(kActor, WithRecent(1, 2));
    CHECK(BrainCalls(t, g) == std::vector<std::uint64_t>{102});
    CHECK(t.Totals().resyncs == 1);  // (a new owner's first state, not a resync)
}

TEST_CASE("native boss: an action waits for the copy's node and the changes after it wait with it") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    FakeGuest g;
    const std::int32_t verb = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &verb, 4);
    BossBsa s;
    s.seq = 3;
    s.brain_verb = 7;
    BossAction a = *ActionFromRequest(GameRequest(11, 0));
    a.changed = false;
    s.action = a;
    s.recent = {BossChange{1, BossBrain{2, false}}, BossChange{2, a}, BossChange{3, BossBrain{7, false}}};
    t.Receive(kActor, BossBsa{0, 2, std::nullopt, {}});  // (first: the state now, verb 2: already so)
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    t.Receive(kActor, s);
    // The owner's own call of verb 2 is made though the copy has it (it was a call there too).
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[1] == 2);
    CHECK_FALSE(t.Step(g, true, 0, kMain));  // the action: no node of its own yet, and 7 waits behind it
    CHECK(t.OnActionVerb(kBsa, GameRequest(12, kNode), true, false));
    c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kMalloc);
    c = t.Step(g, true, kBlock, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(c->x[2] == 0);  // the owner's "changed" bit
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 11);
    c = t.Step(g, true, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[1] == 7);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
}

TEST_CASE("native boss: a copy's phase that differs for long is put back to the owner's") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    FakeGuest g;
    const std::int32_t owner = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &owner, 4);
    t.Receive(kActor, BossBsa{1, 4, std::nullopt, {}});
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    const std::int32_t other = 9;  // the game changed it where no wrap sees it
    g.Write(kBsa + addr::kBsaBrainVerb, &other, 4);
    for (int i = 1; i < Table::kDriftSteps; ++i) {
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    CHECK_FALSE(t.Step(g, false, 0, kMain));  // the step that queues it
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->x[1] == 4);
    CHECK(t.Totals().drift_fixes == 1);
    // rca-lizalfos-end-died-verb-drift-0144: the watch's put-back count of this copy.
    REQUIRE(t.CopyBrainVerbs().size() == 1);
    CHECK(t.CopyBrainVerbs()[0].put_backs == 1);
    CHECK(t.CopyBrainVerbs()[0].owner == 4);
    // Back to the owner's: no more.
    g.Write(kBsa + addr::kBsaBrainVerb, &owner, 4);
    for (int i = 0; i < 2 * Table::kDriftSteps; ++i) {
        CHECK_FALSE(t.Step(g, true, 0, kMain));
    }
    CHECK(t.Totals().drift_fixes == 1);
    // A verb the game keeps refusing: put back kMaxDriftFixes times, then left alone.
    g.Write(kBsa + addr::kBsaBrainVerb, &other, 4);
    for (int i = 0; i < 20 * Table::kDriftSteps; ++i) {
        t.Step(g, true, 0, kMain);
    }
    CHECK(t.Totals().drift_fixes == Table::kMaxDriftFixes);
    // The owner's next state: put back again.
    t.Receive(kActor, BossBsa{2, 4, std::nullopt, {BossChange{2, BossBrain{4, true}}}});
    for (int i = 0; i < 3 * Table::kDriftSteps; ++i) {
        t.Step(g, true, 0, kMain);
    }
    CHECK(t.Totals().drift_fixes > Table::kMaxDriftFixes);
    REQUIRE(t.CopyBrainVerbs().size() == 1);
    CHECK(t.CopyBrainVerbs()[0].put_backs == t.Totals().drift_fixes);  // every put-back counted, none reset
}

TEST_CASE("native boss: a new owner sends the phase its own game's boss is in, not one it had not made") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    FakeGuest g;
    const std::int32_t here = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &here, 4);
    t.Receive(kActor, BossBsa{1, 4, std::nullopt, {}});
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    // The old owner's change to 6 comes, and the boss is ours before it is made here.
    t.Receive(kActor, BossBsa{2, 6, std::nullopt, {BossChange{2, BossBrain{6, false}}}});
    t.Publish({Gohma(Role::owner)});
    // ours: nothing of the old owner's made; its AI chooses again from the verb our game's boss is in (row 149)
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[1] == 4);
    CHECK_FALSE(t.OnBrainVerb(kBsa, here, true, true));
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    t.OnActionVerb(kBsa, GameRequest(11, kNode), true, false);  // a change of ours: the state goes out
    const auto s = t.OwnerState(kActor);
    REQUIRE(s);
    CHECK(s->brain_verb == 4);
    CHECK(s->seq == 4);  // (3: its re-chosen brain verb, sent to every copy)
}

// boss-fix (player reports #30, #31): the copy's own game runs its events and its own hit reactions.

TEST_CASE("native boss: during our event a copy runs its own changes, then takes the owner's state again") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));  // (already the owner's verb)
    // The intro starts: the event's own brain verb and move run in our game.
    t.SetEvent(true);
    CHECK_FALSE(t.OnBrainVerb(kBsa, 9, true, false));
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(21, kNode), true, false));
    CHECK(t.Totals().copy_own_run == 2);
    CHECK(t.Totals().copy_skipped == 0);
    // The owner's changes wait: none put in, no put-back, while the event runs.
    t.Receive(kActor, BossBsa{4, 5, std::nullopt, {BossChange{4, BossBrain{5, false}}}});
    for (int i = 0; i < Table::kDriftSteps + 5; ++i) {
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    // Over: its own still runs for a moment (boss-copy-b: a hand-over to us
    // may be on its way), then from the owner's state (its brain verb).
    t.SetEvent(false);
    CHECK_FALSE(t.OnBrainVerb(kBsa, 9, false, false));
    CHECK(t.Totals().copy_own_run == 3);
    std::optional<CoopPuppet::Call> c;
    std::uint64_t steps = 0;
    while (!c && steps <= Table::kAfterEventSteps) {
        c = t.Step(g, false, 0, kMain);
        ++steps;
    }
    REQUIRE(c);
    CHECK(steps >= Table::kAfterEventSteps);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[1] == 5);
    // And its own changes are skipped again.
    CHECK(t.OnBrainVerb(kBsa, 9, false, false));
}

TEST_CASE("native boss: a copy's own change skipped just before our event is made late") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    // An old skip (long before) and one in the frame the event began.
    CHECK(t.OnBrainVerb(kBsa, 7, false, false));
    for (std::uint64_t i = 0; i < Table::kLookBackSteps + 2; ++i) {
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    CHECK(t.OnBrainVerb(kBsa, 9, true, false));
    t.SetEvent(true);
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[1] == 9);  // only the recent one
    CHECK(c->x[2] == 1);  // with its own force
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.Totals().copy_own_late == 1);
}

TEST_CASE("native boss: phase 6: our own hit runs nothing of the copy's own, made ours soon after, its asks since are made late") {
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    const auto copy_hit = [&](Table& t) {
        t.SetOn(true, true);
        t.Publish({Gohma(Role::copy)});
        t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        // The stun's action was asked in the frame of the hit, before the walk saw the hit: skipped.
        CHECK(t.OnActionVerb(kBsa, GameRequest(30, kNode), true, false));
        t.NoteOwnHit(kActor);
        t.NoteOwnHit(kActor + 8);  // an actor it does not know: nothing
        // No own time: nothing made late, its next asks skipped too, the objects layer keeps gating it.
        CHECK(t.CopiesRunningOwn().empty());
        CHECK(t.CopiesLeavingPlace().empty());
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK(t.OnBrainVerb(kBsa, 12, false, false));
        CHECK(t.Totals().copy_own_run == 0);
        CHECK(t.Totals().copy_own_late == 0);
    };
    SUBCASE("made ours within kHitLateSteps (its stun's DAMAGE 0): its asks since the hit are made, no re-choice") {
        Table t;
        copy_hit(t);
        for (std::uint64_t i = 0; i + 1 < Table::kHitLateSteps; ++i) {
            CHECK_FALSE(t.Step(g, false, 0, kMain));
        }
        t.Publish({Gohma(Role::owner)});
        CHECK(t.Totals().made_ours_late == 1);
        auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kMalloc);
        c = t.Step(g, true, kBlock, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kRequestActionVerb);
        CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 30);
        CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == kNode);
        c = t.Step(g, true, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(c->x[1] == 12);
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.Totals().copy_own_late == 2);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK(t.Totals().owner_rechosen == 0);  // (row 149's re-choice would cut the reaction)
    }
    SUBCASE("made ours later: nothing of then made, its AI chooses again (row 149, as before)") {
        Table t;
        copy_hit(t);
        for (std::uint64_t i = 0; i <= Table::kHitLateSteps; ++i) {
            CHECK_FALSE(t.Step(g, false, 0, kMain));
        }
        t.Publish({Gohma(Role::owner)});
        CHECK(t.Totals().made_ours_late == 0);
        auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(c->x[1] == 4);  // (the brain verb it is in, set again)
        CHECK(t.Totals().copy_own_late == 0);
    }
    SUBCASE("hits in a row keep it: the asks since the first are made") {
        Table t;
        copy_hit(t);
        for (int k = 0; k < 3; ++k) {
            for (std::uint64_t i = 0; i + 10 < Table::kHitLateSteps; ++i) {
                CHECK_FALSE(t.Step(g, false, 0, kMain));
            }
            t.NoteOwnHit(kActor);
        }
        t.Publish({Gohma(Role::owner)});
        CHECK(t.Totals().made_ours_late == 1);
        CHECK(t.Step(g, false, 0, kMain));  // (the stun's action first: its block)
    }
}

TEST_CASE("native boss: whether our own hit took life (row 138)") {
    using CoopBossNative::OwnHitTookLife;
    CHECK(OwnHitTookLife(20, 18));
    CHECK_FALSE(OwnHitTookLife(20, 20));        // a stun, a guard, a weak-point hit: no life taken
    CHECK_FALSE(OwnHitTookLife(18, 20));        // raised meanwhile (its owner's life)
    CHECK_FALSE(OwnHitTookLife(std::nullopt, 18));  // not read the walk before: unknown, its own reaction as before
    CHECK_FALSE(OwnHitTookLife(20, std::nullopt));
    // fix-copy-asleep-hit-doubled-0144: a fall its Life step explains by a kept change it took (the owner's) is
    // no hit of ours taking life: NoteOwnDamage is not called for it, no copy hit goes to the owner.
    CHECK_FALSE(OwnHitTookLife(2, 1, 1));
    CHECK_FALSE(OwnHitTookLife(3, 1, 2));
    CHECK(OwnHitTookLife(3, 1, 1));  // a real own hit beside it: ours
    CHECK(OwnHitTookLife(20, 18, 0));
}

TEST_CASE("native boss: our own hit that took life leaves the reaction to the owner (row 138 (2)(7), #238)") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    // Its own flinch was asked in the frame of the hit: skipped, and it stays skipped (nothing made late).
    CHECK(t.OnActionVerb(kBsa, GameRequest(30, kNode), true, false));
    t.NoteOwnDamage(kActor);
    CHECK(t.Totals().copy_hits_to_owner == 1);
    CHECK(t.CopiesRunningOwn().empty());  // the objects layer keeps putting the owner's place on it
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    // What its own brain asks next is still skipped: one brain, the owner's, whoever hits.
    CHECK(t.OnBrainVerb(kBsa, 12, false, false));
    CHECK(t.OnActionVerb(kBsa, GameRequest(31, kNode), true, false));
    CHECK(t.Totals().copy_own_run == 0);
    CHECK(t.Totals().copy_own_late == 0);
    // design-enemy-sync phase 6: a hit that took no life (a stun) runs none of its own either.
    t.NoteOwnHit(kActor);
    CHECK(t.CopiesRunningOwn().empty());
    t.NoteOwnDamage(kActor);
    CHECK(t.Totals().copy_hits_to_owner == 2);
    CHECK(t.CopiesRunningOwn().empty());
}

TEST_CASE("native boss: our own hit that took life on a boss we own changes nothing (solo, owner)") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::owner)});
    t.NoteOwnDamage(kActor);
    t.NoteOwnDamage(kActor + 8);  // an actor it does not know
    CHECK(t.Totals().copy_hits_to_owner == 0);
    CHECK(t.CopiesRunningOwn().empty());
    CHECK_FALSE(t.OnBrainVerb(kBsa, 12, false, false));  // an owner's own brain always runs
}

TEST_CASE("native boss: our shot's end beside a copy (no hit id moved) is kept as our hit, issue 150, phase 6") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    const coop::protocol::Vec3 gohma{18.5f, 60.0f, 67.8f};
    // Nothing shot yet, or a shot far off (a wall across the room): not near.
    CHECK_FALSE(t.OwnShotNear(gohma));
    t.NoteOwnShotEnd({18.5f, 60.0f, 67.8f + Table::kShotNearBoss + 1.0f});
    CHECK_FALSE(t.OwnShotNear(gohma));
    // A place the game cannot have (NaN) is not kept.
    t.NoteOwnShotEnd({std::nanf(""), 60.0f, 67.8f});
    CHECK_FALSE(t.OwnShotNear(gohma));
    // The seed in her eye: the stun's action was asked in the frame of the hit and skipped (her copy).
    CHECK(t.OnActionVerb(kBsa, GameRequest(30, kNode), true, false));
    t.NoteOwnShotEnd({19.0f, 62.5f, 68.0f});
    CHECK(t.OwnShotNear(gohma));
    // The walk's reading: kept as our hit (phase 6: no own time; her own stun, read from its animation, asks the
    // hand-over, and made ours the skipped stun is made then).
    t.NoteOwnHit(kActor, true);
    CHECK(t.Totals().copy_shot_hits == 1);
    CHECK(t.CopiesRunningOwn().empty());
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.OnBrainVerb(kBsa, 12, false, false));
    // A second walk soon after counts no second shot hit.
    t.NoteOwnHit(kActor, true);
    CHECK(t.Totals().copy_shot_hits == 1);
    // The end is kept a few frames only.
    for (std::uint64_t i = 0; i <= Table::kShotEndKeepSteps; ++i) {
        (void)t.Step(g, false, 0, kMain);
    }
    CHECK_FALSE(t.OwnShotNear(gohma));
    // Forgotten with the rest.
    t.NoteOwnShotEnd(gohma);
    t.Reset();
    CHECK_FALSE(t.OwnShotNear(gohma));
}

TEST_CASE("native boss: our shot's end beside a boss we own changes nothing (solo, owner)") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::owner)});
    t.NoteOwnShotEnd({18.5f, 60.0f, 67.8f});
    CHECK(t.OwnShotNear({18.5f, 60.0f, 67.8f}));
    t.NoteOwnHit(kActor, true);  // the walk calls it for every boss: an owner's is no copy
    CHECK(t.Totals().copy_shot_hits == 0);
    CHECK(t.CopiesRunningOwn().empty());
    // Our own boss's changes are its own game's: never skipped.
    CHECK_FALSE(t.OnBrainVerb(kBsa, 9, false, false));
}

TEST_CASE("native boss: the owner keeps none of its event's changes and sends its verb when it is over") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::owner)});
    CHECK_FALSE(t.OnBrainVerb(kBsa, 3, false, false));
    REQUIRE(t.OwnerState(kActor));
    CHECK(t.OwnerState(kActor)->seq == 1);
    t.SetEvent(true);
    CHECK_FALSE(t.OnBrainVerb(kBsa, 9, true, false));  // the game runs it, nothing kept
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(21, kNode), true, false));
    FakeGuest g;
    std::int32_t at = 9;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.OwnerState(kActor)->seq == 1);
    CHECK(t.OwnerState(kActor)->brain_verb == 3);  // not the cutscene's verb
    // The intro leaves her in her battle verb: sent as a change.
    at = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    t.SetEvent(false);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    const auto s = t.OwnerState(kActor);
    REQUIRE(s);
    CHECK(s->seq == 2);
    CHECK(s->brain_verb == 6);
    REQUIRE_FALSE(s->recent.empty());
    CHECK(std::get<BossBrain>(s->recent.back().what) == BossBrain{6, true});
}

TEST_CASE("native boss: a copy's own Life step holds it at 1 until the owner's dies") {
    constexpr std::uint64_t kLife = 0x7700'0000;
    Table t;
    t.SetOn(true, true);
    Boss copy = Gohma(Role::copy);
    copy.life_component = kLife;
    t.Publish({copy});
    CHECK(t.Watches(kLife));
    CHECK_FALSE(t.Watches(kLife + 0x10));
    CHECK(t.HeldLifeStep(kLife, 30, 10) == 10);  // a hit that leaves life: as the game has it
    CHECK(t.HeldLifeStep(kLife, 5, 21) == 4);    // a killing hit of its own: life 1 stays
    CHECK(t.HeldLifeStep(kLife, 1, 3) == 0);
    CHECK(t.HeldLifeStep(kLife + 0x10, 5, 21) == 21);  // another actor's: untouched
    CHECK(t.Totals().copy_life_held == 2);
    CHECK_FALSE(t.Finishes(kLife));  // held: its own stops stay (its death is not its owner's yet)
    // The owner's died: the same step lets ours die, past its own life stops.
    copy.owner_dead = true;
    t.Publish({copy});
    CHECK(t.Finishes(kLife));
    CHECK_FALSE(t.Finishes(kLife + 0x10));
    CHECK(t.HeldLifeStep(kLife, 1, 1) == 1);
    CHECK(t.Totals().copy_killed == 1);
    const auto notes = t.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(),
                      [](const std::string& n) { return n.find("lets it die now") != std::string::npos; }));
}

TEST_CASE("native boss: the owner's own boss and a forgotten copy are never held") {
    constexpr std::uint64_t kLife = 0x7700'0000;
    Table t;
    t.SetOn(true, true);
    Boss owner = Gohma(Role::owner);
    owner.life_component = kLife;
    t.Publish({owner});
    CHECK_FALSE(t.Watches(kLife));
    CHECK_FALSE(t.Finishes(kLife));  // our own boss: every stop is its game's
    CHECK(t.HeldLifeStep(kLife, 5, 21) == 21);
    Boss copy = Gohma(Role::copy);
    copy.life_component = kLife;
    t.Publish({copy});
    CHECK(t.HeldLifeStep(kLife, 5, 21) == 4);
    t.Publish({});  // gone from the walk (its owner's ObjectRemove dead: nobody's now)
    CHECK_FALSE(t.Watches(kLife));
    CHECK(t.HeldLifeStep(kLife, 5, 21) == 21);
    t.Publish({copy});
    t.Reset();
    CHECK_FALSE(t.Watches(kLife));
}

TEST_CASE("native boss: phase 6: a mid-boss copy runs no own start, new or handed over in its appear") {
    // Issue 62 and #238 gave it kStartSteps (up to kStartMaxSteps) of its own AI, then the owner's state snapped in.
    // design-enemy-sync phase 6: held from the owner's first state (phase 2); the owner's appear put in as any move.
    auto liz = [](Role role, std::uint8_t owner, std::string anim) {
        return Boss{kActor, kBsa, role, "Enemy_MiddleBoss_Lizalfos", owner, 0, false, false, false, std::move(anim)};
    };
    FakeGuest g;
    const std::int32_t at = 60;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    SUBCASE("a new copy in its appear: the owner's state at once") {
        Table t;
        t.SetOn(true, true);
        t.Publish({liz(Role::copy, 1, "Appear")});
        t.Receive(kActor, BossBsa{3, 62, std::nullopt, {}});
        CHECK(t.CopiesRunningOwn().empty());
        CHECK(t.OnBrainVerb(kBsa, 61, false, false));
        CHECK(t.OnActionVerb(kBsa, GameRequest(5, kNode), true, false));
        auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(c->x[1] == 62);
    }
    SUBCASE("ours handed over just after it was made, in its appear: the new owner's state at once") {
        Table t;
        t.SetOn(true, true);
        t.Publish({liz(Role::owner, 3, "Appear")});
        for (int i = 0; i < 20; ++i) {
            (void)t.Step(g, false, 0, kMain);
        }
        t.Publish({liz(Role::copy, 1, "Appear")});
        t.Receive(kActor, BossBsa{3, 62, std::nullopt, {}});
        CHECK(t.CopiesRunningOwn().empty());
        CHECK(t.OnBrainVerb(kBsa, 61, false, false));
        const auto notes = t.TakeNotes();
        CHECK(std::none_of(notes.begin(), notes.end(),
                           [](const std::string& n) { return n.find("own start") != std::string::npos; }));
    }
}

// Player report #105: a black screen after Gohma's death in the host's game. The death setting our game is asked
// (InsideTheDekuTree_BossDie) runs her own death in our copy; past the event the copy rules skipped its own
// changes again and its Life step held her at 1, so the death never finished (no fade back, no warp).
TEST_CASE("native boss: once its death has begun, a copy runs all its own and its Life is not held") {
    constexpr std::uint64_t kLife = 0x7700'0000;
    Table t;
    t.SetOn(true, true);
    Boss copy = Gohma(Role::copy);
    copy.life_component = kLife;
    t.Publish({copy});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.OnBrainVerb(kBsa, 9, true, false));  // a moment before: skipped (still a copy)
    CHECK(t.HeldLifeStep(kLife, 5, 21) == 4);
    // The owner's death is heard: its own death plays here, the skipped change made late.
    CHECK_FALSE(t.Finishes(kLife));
    t.SetDying({"Enemy_DungeonBoss_Gohma"});
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->x[1] == 9);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.Watches(kLife));
    CHECK(t.Finishes(kLife));  // its death has begun: past its own stops (Gohma's at 1, hs-gohma-death 20261115)
    CHECK(t.HeldLifeStep(kLife, 1, 1) == 1);  // dies of its own
    CHECK(t.HeldLifeStep(kLife, 5, 1) == 5);  // her own rules let 1 through: the step ends her all the same
    CHECK(t.Totals().copy_finished == 1);
    // Long after our event is over and with the owner's (fight) state still coming: never skipped, never put back.
    t.SetEvent(true);
    t.SetEvent(false);
    t.Receive(kActor, BossBsa{4, 5, std::nullopt, {BossChange{4, BossBrain{5, false}}}});
    for (std::uint64_t i = 0; i < Table::kAfterEventSteps + Table::kDriftSteps + 10; ++i) {
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    CHECK_FALSE(t.OnBrainVerb(kBsa, 12, false, false));
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(21, kNode), true, false));
    // A walk's next publish keeps both (the dying list is the glue's, every frame).
    t.Publish({copy});
    CHECK_FALSE(t.OnBrainVerb(kBsa, 13, false, false));
    CHECK(t.HeldLifeStep(kLife, 5, 21) == 21);
    // The owner's dead remove takes her off the owned list: her Life step still ends her while she is dying.
    t.Publish({});
    CHECK(t.Watches(kLife));
    CHECK(t.HeldLifeStep(kLife, 5, 2) == 5);
    CHECK(t.Finishes(kLife));  // (off the owned list, still dying)
    t.SetDying({});
    CHECK_FALSE(t.Watches(kLife));
    CHECK_FALSE(t.Finishes(kLife));
    CHECK(t.HeldLifeStep(kLife, 5, 2) == 2);
    const auto notes = t.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(),
                      [](const std::string& n) { return n.find("its death has begun") != std::string::npos; }));
}

TEST_CASE("native boss: a death list for another boss, or none, leaves a copy a copy") {
    constexpr std::uint64_t kLife = 0x7700'0000;
    Table t;
    t.SetOn(true, true);
    Boss copy = Gohma(Role::copy);
    copy.life_component = kLife;
    t.Publish({copy});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    t.SetDying({"Enemy_DungeonBoss_Dodongo"});
    CHECK(t.OnBrainVerb(kBsa, 9, false, false));
    CHECK(t.HeldLifeStep(kLife, 5, 21) == 4);
    // Her death, then a new fight (the host loaded a save: the list empties): a copy again after a moment.
    t.SetDying({"Enemy_DungeonBoss_Gohma"});
    CHECK_FALSE(t.OnBrainVerb(kBsa, 9, false, false));
    t.SetDying({});
    t.Publish({copy});
    CHECK(t.HeldLifeStep(kLife, 5, 21) == 4);
    FakeGuest g;
    for (std::uint64_t i = 0; i <= Table::kAfterEventSteps; ++i) {
        t.Step(g, false, 0, kMain);
        t.Step(g, true, 0, kMain);
    }
    CHECK(t.OnBrainVerb(kBsa, 9, false, false));
    // Reset forgets the list too.
    t.SetDying({"Enemy_DungeonBoss_Gohma"});
    t.Reset();
    t.Publish({copy});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    CHECK(t.OnBrainVerb(kBsa, 9, false, false));
}

// The enemies' brain path (fable-g4-enemies; always on since enemy-sync phase 7): a plain enemy as Boss::plain.
namespace {

Boss Baba(Role role) {
    Boss b{kActor, kBsa, role, "Enemy_Dekubaba", 2};
    b.plain = true;
    return b;
}

} // namespace

// fix-shield-nut-r3-0152 (lane i856): the guest's shield sent the scrub's nut back. Its hit reaction (134) was refused, its
// AI was in 'Found' (51) before the enemy was the guest's, and 134 made late was replaced by 51 in the same frame.
TEST_CASE("native boss: a scrub copy answers the nut our Link sent back itself and goes on when it is made ours") {
    const auto scrub = [](Role role) {
        Boss b{kActor, kBsa, role, "Enemy_Scrub_Deku", 2};
        b.plain = true;
        return b;
    };
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({scrub(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.OnActionVerb(kBsa, GameRequest(104, kNode), true, false));  // a copy's own ask: skipped, as ever

    SUBCASE("the reaction runs at the hit and nothing cuts it at the hand-over") {
        t.NoteOurReturn(kActor);  // the nut flies back
        CHECK(t.AnswersOurReturn(kActor));
        CHECK(t.CopiesRunningOwn() == std::vector<std::uint64_t>{kActor});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(134, kNode), true, false));  // the hit: the game runs it
        t.NoteOwnHit(kActor);
        for (int i = 0; i < 7; ++i) {
            CHECK_FALSE(t.Step(g, false, 0, kMain));
            CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(134, kNode), false, false));
        }
        t.Publish({scrub(Role::owner)});
        CHECK(t.AnswersOurReturn(kActor));  // (its own state stays: CoopBrainState Member::keeps_own)
        CHECK(t.RunsOwnMoveWhenOurs(kActor));  // (no older refused play over it)
        CHECK(t.Totals().made_ours_late == 0);
        CHECK_FALSE(t.Step(g, false, 0, kMain));  // nothing made late, chosen again or started over
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(11, kNode), true, false));  // 'Escape'
        const auto sent = t.OwnerState(kActor);
        REQUIRE(sent);
        REQUIRE(sent->action);
        CHECK(sent->action->verb == 11);
    }
    SUBCASE("another player takes it back within that time: its new owner's moves at once") {
        t.NoteOurReturn(kActor);
        t.NoteOwnHit(kActor);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        t.Publish({scrub(Role::owner)});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        t.Publish({scrub(Role::copy)});
        CHECK_FALSE(t.AnswersOurReturn(kActor));
        CHECK(t.CopiesRunningOwn().empty());
        t.Receive(kActor, BossBsa{9, 4, std::nullopt, {}});
        CHECK(t.OnActionVerb(kBsa, GameRequest(104, kNode), true, false));
    }
    SUBCASE("no hand-over: the owner's state again kHitLateSteps after the hit") {
        t.NoteOurReturn(kActor);
        for (std::uint64_t i = 0; i + 1 < Table::kHitLateSteps; ++i) {
            CHECK_FALSE(t.Step(g, false, 0, kMain));
        }
        t.NoteOwnHit(kActor);  // (the hit starts the wait anew)
        for (std::uint64_t i = 0; i + 1 < Table::kHitLateSteps; ++i) {
            CHECK_FALSE(t.Step(g, false, 0, kMain));
        }
        CHECK(t.CopiesRunningOwn().size() == 1);
        for (int i = 0; i < 3; ++i) {
            (void)t.Step(g, false, 0, kMain);
        }
        CHECK(t.CopiesRunningOwn().empty());
        CHECK_FALSE(t.AnswersOurReturn(kActor));
        CHECK(t.OnActionVerb(kBsa, GameRequest(104, kNode), true, false));
    }
    SUBCASE("any other hit of ours, an enemy of ours and a boss: as before") {
        t.NoteOwnHit(kActor);
        CHECK(t.CopiesRunningOwn().empty());
        CHECK(t.OnActionVerb(kBsa, GameRequest(134, kNode), true, false));
        t.Publish({scrub(Role::owner)});
        CHECK(t.Totals().made_ours_late == 1);
        t.NoteOurReturn(kActor);
        CHECK_FALSE(t.AnswersOurReturn(kActor));
        Table b;
        b.SetOn(true, true);
        b.Publish({Gohma(Role::copy)});
        b.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
        b.NoteOurReturn(kActor);
        CHECK(b.CopiesRunningOwn().empty());
    }
}

TEST_CASE("native boss: a plain enemy copy skips its own brain, takes the owner's and tells what its own wanted") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Baba(Role::copy)});
    CHECK_FALSE(t.OnBrainVerb(kBsa, 2, false, false));  // no owner's state yet: as before
    CHECK(t.TakeOwnWants().empty());
    t.Receive(kActor, BossBsa{5, 4, std::nullopt, {}});
    CHECK(t.OnBrainVerb(kBsa, 2, false, false));  // its own, another phase than the owner's: skipped and told
    CHECK(t.OnBrainVerb(kBsa, 2, false, false));  // (told once)
    CHECK(t.OnBrainVerb(kBsa, 4, false, false));  // its own, the owner's phase: skipped, nothing to tell
    const auto wants = t.TakeOwnWants();
    REQUIRE(wants.size() == 1);
    CHECK(wants[0] == kActor);
    CHECK(t.TakeOwnWants().empty());
    CHECK(t.Totals().copy_skipped == 3);
    CHECK(t.Totals().plain_wants == 2);
    FakeGuest g;
    const auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[0] == kBsa);
    CHECK(c->x[1] == 4);
    // A boss's own other phase is never told: the Sync's chase rule is the plain enemies'.
    Table b;
    b.SetOn(true, true);
    b.Publish({Gohma(Role::copy)});
    b.Receive(kActor, BossBsa{5, 4, std::nullopt, {}});
    CHECK(b.OnBrainVerb(kBsa, 2, false, false));
    CHECK(b.TakeOwnWants().empty());
}

TEST_CASE("native boss: fix-gohma-start-0144: a boss copy's own other brain verb is told as a find, the owner's not") {
    Table b;
    b.SetOn(true, true);
    b.Publish({Gohma(Role::copy)});
    CHECK_FALSE(b.OnBrainVerb(kBsa, 2, false, false));  // no owner's state yet: runs, nothing told
    CHECK(b.TakeOwnFinds().empty());
    b.Receive(kActor, BossBsa{5, 4, std::nullopt, {}});
    CHECK(b.OnBrainVerb(kBsa, 4, false, false));  // the owner's phase (her ceiling wait): skipped, no find
    CHECK(b.TakeOwnFinds().empty());
    CHECK(b.OnBrainVerb(kBsa, 2, false, false));  // its own other phase (our Link looked up): skipped and told
    CHECK(b.OnBrainVerb(kBsa, 2, false, false));  // (told once)
    const auto finds = b.TakeOwnFinds();
    REQUIRE(finds.size() == 1);
    CHECK(finds[0] == kActor);
    CHECK(b.TakeOwnFinds().empty());
    CHECK(b.TakeOwnWants().empty());  // the plain enemies' wants stay theirs
    // A plain enemy's other phase is a want, never a find.
    Table p;
    p.SetOn(true, true);
    p.Publish({Baba(Role::copy)});
    p.Receive(kActor, BossBsa{5, 4, std::nullopt, {}});
    CHECK(p.OnBrainVerb(kBsa, 2, false, false));
    CHECK(p.TakeOwnFinds().empty());
    // Our own boss: its verbs are sent, nothing told.
    Table o;
    o.SetOn(true, true);
    o.Publish({Gohma(Role::owner)});
    CHECK_FALSE(o.OnBrainVerb(kBsa, 2, false, false));
    CHECK(o.TakeOwnFinds().empty());
}

TEST_CASE("native boss: the owner's brain verbs a copy is given are counted, also the ones it was in already") {
    // g4-enemies probe: Deku Tree copies showed 0 brain verbs put in; a resync whose verb the copy is in makes
    // no call, so the count alone could not tell 'never came' from 'came, already so'.
    Table t;
    t.SetOn(true, true);
    t.Publish({Baba(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});  // first state: a resync to brain 4
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));  // already in 4: no call
    CHECK(t.Totals().brain_came == 1);
    CHECK(t.Totals().brain_already == 1);
    CHECK(t.Totals().brain_applied == 0);
    // The owner's next change, joined to the last: queued and put in.
    t.Receive(kActor, BossBsa{4, 6, std::nullopt, {BossChange{4, BossBrain{6, false}}}});
    const auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->x[1] == 6);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.Totals().brain_came == 2);
    CHECK(t.Totals().brain_already == 1);
    CHECK(t.Totals().brain_applied == 1);
}

TEST_CASE("native boss: a first state queued in our event and replaced after it is counted once") {
    // g4-enemies-2 probe (Deku Tree): 'given 33' for 16 copies, all 'already so' after the event: the first
    // state's resync came in our event and the one after the event replaced it; both were counted.
    Table t;
    t.SetOn(true, true);
    t.Publish({Baba(Role::copy)});
    t.SetEvent(true);
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));  // our event: its own runs
    t.SetEvent(false);
    for (std::uint64_t i = 0; i <= Table::kAfterEventSteps + 1; ++i) {
        CHECK_FALSE(t.Step(g, false, 0, kMain));  // then the owner's state: already so
    }
    CHECK(t.Totals().brain_came == 1);
    CHECK(t.Totals().brain_already == 1);
}

TEST_CASE("native boss: a change whose call was not made is asked again, not lost") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    t.Receive(kActor, BossBsa{4, 6, std::nullopt, {BossChange{4, BossBrain{6, false}}}});
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->x[1] == 6);
    // The runtime could not make it (the frame's calls ran out): the next frame asks the same change.
    c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[1] == 6);
    CHECK(c->copy_game);  // (#189: what the copy's game makes inside it is judged as its own)
    CHECK_FALSE(t.Step(g, true, 0, kMain));  // made: out of the queue
    CHECK(t.Totals().brain_applied == 1);
    CHECK(t.Totals().brain_came == 2);  // (the first state, already so, and 6 once though asked twice)
    const std::int32_t six = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &six, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));  // nothing left
    // An action not made: asked again with the same values.
    CHECK(t.OnActionVerb(kBsa, GameRequest(5, kNode), true, false));  // its own ask, skipped: its node seen
    const BossAction a = *ActionFromRequest(GameRequest(11, 0));
    t.Receive(kActor, BossBsa{5, 6, a, {BossChange{5, a}}});
    c = t.Step(g, false, 0, kMain);  // the request block first
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kMalloc);
    CHECK_FALSE(c->copy_game);  // (our own block)
    c = t.Step(g, true, kBlock, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(c->copy_game);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.Totals().action_applied == 1);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
}

TEST_CASE("native boss: a copy's own late change whose call was not made is asked again") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.OnBrainVerb(kBsa, 9, true, false));
    t.SetEvent(true);
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->x[1] == 9);
    c = t.Step(g, false, 0, kMain);  // not made
    REQUIRE(c);
    CHECK(c->x[1] == 9);
    CHECK(c->copy_game);
    CHECK(t.Totals().copy_own_late == 0);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.Totals().copy_own_late == 1);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
}

TEST_CASE("native boss: a plain enemy copy's Life is never held and its death runs its own") {
    constexpr std::uint64_t kLife = 0x7700'0000;
    CHECK(PlainDeath(0, false));
    CHECK(PlainDeath(-3, false));
    CHECK(PlainDeath(5, true));
    CHECK(PlainDeath(std::nullopt, true));
    CHECK_FALSE(PlainDeath(5, false));
    CHECK_FALSE(PlainDeath(std::nullopt, false));
    Table t;
    t.SetOn(true, true);
    Boss copy = Baba(Role::copy);
    copy.life_component = kLife;
    t.Publish({copy});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    CHECK_FALSE(t.Watches(kLife));
    CHECK(t.HeldLifeStep(kLife, 5, 21) == 21);  // a killing hit of ours kills it (the Sync shares the kill)
    CHECK(t.Totals().copy_life_held == 0);
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.OnBrainVerb(kBsa, 20, false, false));  // its death's first change, before the walk saw life 0
    copy.own_death = true;
    t.Publish({copy});
    const auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[1] == 20);  // made late
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK_FALSE(t.OnBrainVerb(kBsa, 21, false, false));  // all its own from now on
    t.Publish({copy});
    CHECK(t.Totals().plain_deaths == 1);
    // A boss list's death names leave a plain enemy alone.
    Table d;
    d.SetOn(true, true);
    d.Publish({Baba(Role::copy)});
    d.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    d.SetDying({"Enemy_Dekubaba"});
    CHECK(d.OnBrainVerb(kBsa, 9, false, false));
}

TEST_CASE("native boss: many copies take turns at the one call a frame") {
    Table t;
    t.SetOn(true, true);
    Boss a = Baba(Role::copy);
    Boss b = Baba(Role::copy);
    b.actor = kActor + 0x100;
    b.bsa = kBsa + 0x100;
    t.Publish({a, b});
    t.Receive(a.actor, BossBsa{5, 4, std::nullopt, {}});
    t.Receive(b.actor, BossBsa{5, 6, std::nullopt, {}});
    FakeGuest g;
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->x[0] == a.bsa);
    CHECK(c->x[1] == 4);
    // The first one has a change again at once: the other's turn comes first.
    t.Receive(a.actor, BossBsa{6, 7, std::nullopt, {}});
    c = t.Step(g, true, 0, kMain);
    REQUIRE(c);
    CHECK(c->x[0] == b.bsa);
    CHECK(c->x[1] == 6);
    c = t.Step(g, true, 0, kMain);
    REQUIRE(c);
    CHECK(c->x[0] == a.bsa);
    CHECK(c->x[1] == 7);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.Totals().brain_applied == 3);
}

// Row 130 (two players entering Gohma's room together; only one could beat her). The second game's own appear event
// ran with a copy Gohma the objects layer kept putting into its owner's animation (C01 at frame 1 over her own
// Pre_Battle_Ceiling_Find) every frame: the event waited for her for good. The table now names the copies that run
// their own, and the objects layer puts none of their owner's motion on them meanwhile.
TEST_CASE("native boss: the copies that run their own now are named for the objects layer (row 130)") {
    constexpr std::uint64_t kOwned = kActor + 0x100;
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy), Boss{kOwned, kBsa + 0x100, Role::owner, "Enemy_MiddleBoss_Stalfos", 1}});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    using V = std::vector<std::uint64_t>;
    CHECK(t.CopiesRunningOwn().empty());  // a copy taking its owner's verbs; our own boss is never named

    SUBCASE("our event, and kAfterEventSteps after it") {
        t.SetEvent(true);
        CHECK(t.CopiesRunningOwn() == V{kActor});
        t.SetEvent(false);
        CHECK(t.CopiesRunningOwn() == V{kActor});
        for (std::uint64_t i = 0; i < Table::kAfterEventSteps + 1; ++i) {
            (void)t.Step(g, false, 0, kMain);
        }
        CHECK(t.CopiesRunningOwn().empty());
    }
    SUBCASE("our own hit: none (phase 6)") {
        t.NoteOwnHit(kActor);
        t.NoteOwnHit(kActor, true, true);  // (its own stun too)
        CHECK(t.CopiesRunningOwn().empty());
    }
    SUBCASE("its death") {
        t.SetDying({"Enemy_DungeonBoss_Gohma"});
        CHECK(t.CopiesRunningOwn() == V{kActor});
    }
    SUBCASE("a new mid-boss copy: no own start (phase 6)") {
        Table m;
        m.SetOn(true, true);
        m.Publish({Boss{kActor, kBsa, Role::copy, "Enemy_MiddleBoss_Lizalfos", 2}});
        CHECK(m.CopiesRunningOwn().empty());
    }
    SUBCASE("native sync off: none (the owner's motion is the only sync)") {
        t.SetEvent(true);
        t.SetOn(false, false);
        CHECK(t.CopiesRunningOwn().empty());
    }
}

// Dodongo-roll-0131 (Arc, Dodongo's Cavern, 2 players: King Dodongo rolling in the centre for good; a fight begun
// while one player came in late). A late arrival's own intro (skipped) and kAfterEventSteps after it, the copy runs
// its own (its body is the event's). CopyInOwnEvent names that time so the game says it is not ready to own the
// boss; a hit's reaction, a start or a death is no event of ours and keeps the game ready.
TEST_CASE("native boss: a copy in our event is named, so our game is not ready to own it (dodongo-roll-0131)") {
    constexpr std::uint64_t kOwned = kActor + 0x100;
    const std::array<std::string_view, 1> gohma{"Enemy_DungeonBoss_Gohma"};
    const std::array<std::string_view, 1> dodongo{"Enemy_DungeonBoss_Dodongo"};
    const std::array<std::string_view, 1> stalfos{"Enemy_MiddleBoss_Stalfos"};
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy), Boss{kOwned, kBsa + 0x100, Role::owner, "Enemy_MiddleBoss_Stalfos", 1}});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK_FALSE(t.CopyInOwnEvent(gohma));  // a copy taking its owner's verbs: ready as before

    SUBCASE("our event, then kAfterEventSteps after it, then ready again") {
        t.SetEvent(true);
        CHECK(t.CopyInOwnEvent(gohma));
        CHECK_FALSE(t.CopyInOwnEvent(dodongo));  // another room's boss: not named
        CHECK_FALSE(t.CopyInOwnEvent(stalfos));  // our own boss in our event: the server's cutscene rule's
        CHECK(t.CopiesInOwnEvent() == std::vector<std::uint64_t>{kActor});  // by actor: the copy only
        t.SetEvent(false);
        for (std::uint64_t i = 0; i < Table::kAfterEventSteps - 1; ++i) {
            (void)t.Step(g, false, 0, kMain);
        }
        CHECK(t.CopyInOwnEvent(gohma));  // its own still runs after the event: still no owner
        CHECK(t.CopiesInOwnEvent().size() == 1);
        (void)t.Step(g, false, 0, kMain);
        (void)t.Step(g, false, 0, kMain);
        CHECK_FALSE(t.CopyInOwnEvent(gohma));
        CHECK(t.CopiesInOwnEvent().empty());
    }
    SUBCASE("its death is no event of ours") {
        t.SetDying({"Enemy_DungeonBoss_Gohma"});
        CHECK_FALSE(t.CopyInOwnEvent(gohma));
    }
    SUBCASE("made ours: never named (an owner is not unready by its event here)") {
        t.SetEvent(true);
        t.Publish({Gohma(Role::owner)});
        CHECK_FALSE(t.CopyInOwnEvent(gohma));
    }
    SUBCASE("native sync off: never") {
        t.SetEvent(true);
        t.SetOn(false, false);
        CHECK_FALSE(t.CopyInOwnEvent(gohma));
    }
}

namespace {

Boss Dodongo(Role role, std::string animation, std::optional<std::int32_t> life, std::uint8_t owner = 2) {
    Boss b{kActor, kBsa, role, "Enemy_DungeonBoss_Dodongo", owner};
    b.animation = std::move(animation);
    b.life = life;
    return b;
}

// Steps of our own King Dodongo in one move (its AI asking the roll's action each frame, as in the row 138 log)
// until the table asks a call or `steps` ran out; its life 20 from step `life_at` on (a hit).
std::optional<CoopPuppet::Call> HoldMove(Table& t, FakeGuest& g, std::uint64_t steps,
                                         std::string animation = "Rolling_Loop", bool asks = true,
                                         std::uint64_t life_at = ~0ull) {
    for (std::uint64_t i = 0; i < steps; ++i) {
        if (asks) {
            CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(5, kNode), false, false));
        }
        t.Publish({Dodongo(Role::owner, animation, i >= life_at ? 20 : 24)});
        if (auto c = t.Step(g, false, 0, kMain)) {
            return c;
        }
    }
    return std::nullopt;
}

} // namespace

TEST_CASE("native boss: ganondorf-hang-0153: with no way to change the request the reaction that never ends is left out") {
    const auto boss = [](std::string name, Role role, std::string animation) {
        Boss b{kActor, kBsa, role, std::move(name), 2};
        b.animation = std::move(animation);
        b.life = 14;
        return b;
    };
    for (const char* name : {"Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_Twinrova"}) {
        CAPTURE(name);
        Table t;
        t.SetOn(true, true);
        t.Publish({boss(name, Role::owner, "BasicAttack_Loop")});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false));  // its own move
        std::uint64_t answer = 99;
        CHECK(t.OnActionVerb(kBsa, GameRequest(134, kNode), true, false, std::nullopt, nullptr, &answer));
        CHECK(answer == addr::kActionTaken);
        CHECK(t.OnActionVerb(kBsa, GameRequest(135, kNode), true, false));
        CHECK(t.Totals().endless_reactions == 2);
        // No copy is told of it: its move is still the last one sent.
        const auto s = t.OwnerState(kActor);
        REQUIRE(s);
        REQUIRE(s->action);
        CHECK(s->action->verb == 9);
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(10, kNode), true, false));  // it fights on
        // Down: the reaction runs as before.
        t.Publish({boss(name, Role::owner, "DownTimeReaction_Loop")});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(134, kNode), true, false));
        CHECK(t.Totals().endless_reactions == 2);
    }
    // Animation not read, a boss that has the animation, and the switch off: the game's own.
    Table t;
    t.SetOn(true, true);
    t.Publish({boss("Enemy_DungeonBoss_Ganondorf", Role::owner, "")});
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(134, kNode), true, false));
    Table phantom;
    phantom.SetOn(true, true);
    phantom.Publish({boss("Enemy_DungeonBoss_PhantomGanon", Role::owner, "Run")});
    CHECK_FALSE(phantom.OnActionVerb(kBsa, GameRequest(134, kNode), true, false));
    Table off;
    off.Publish({boss("Enemy_DungeonBoss_Ganondorf", Role::owner, "BasicAttack_Loop")});
    CHECK_FALSE(off.OnActionVerb(kBsa, GameRequest(134, kNode), true, false));
    // A copy made ours (owner change) while he flies: ruled the same from its first frame as ours.
    Table taken;
    taken.SetOn(true, true);
    taken.Publish({boss("Enemy_DungeonBoss_Ganondorf", Role::copy, "BasicAttack_Loop")});
    taken.Publish({boss("Enemy_DungeonBoss_Ganondorf", Role::owner, "BasicAttack_Loop")});
    CHECK(taken.OnActionVerb(kBsa, GameRequest(134, kNode), true, false));
}

TEST_CASE("native boss: ganondorf-hang-0153: a late hit does not cut the knock-down we asked, and is his Provoke after it") {
    const auto ganondorf = [](std::string animation) {
        Boss b{kActor, kBsa, Role::owner, "Enemy_DungeonBoss_Ganondorf", 2};
        b.animation = std::move(animation);
        b.life = 14;
        return b;
    };
    FakeGuest g;
    Table t;
    t.SetOn(true, true);
    t.Publish({ganondorf("Fly")});
    std::optional<Request> renamed;
    std::uint64_t answer = addr::kActionTaken;
    const auto hit = [&](bool changed) {
        renamed.reset();
        return t.OnActionVerb(kBsa, GameRequest(134, kNode), changed, false, std::nullopt, &renamed, &answer);
    };
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
    CHECK_FALSE(hit(true));  // hit before it: his Provoke
    REQUIRE(renamed);
    // The knock-down waits: the hit's repeat is held as any ask of his AI.
    REQUIRE(t.KnockDown(kActor));
    CHECK(hit(false));
    CHECK(answer == addr::kActionSlotBusy);
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    if (c->function == kMain + addr::kMalloc) {
        c = t.Step(g, true, kBlock, kMain);
        REQUIRE(c);
    }
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == addr::kInterruptWeakPointHit);
    (void)t.Step(g, true, addr::kActionTaken, kMain);
    REQUIRE(t.Totals().knock_taken == 1);
    // Taken, his fall not seen yet: no Provoke, and not dropped: the game gets the fall's own repeat every frame, also
    // for the game's own reaction, which carries its interrupt flag.
    for (int i = 0; i < 4; ++i) {
        CAPTURE(i);
        Request ask = GameRequest(134, kNode);
        const std::uint16_t flags = i < 2 ? 0 : addr::kReqInterrupt;
        std::memcpy(ask.data() + addr::kReqFlags, &flags, sizeof flags);
        std::optional<Request> replaced;
        renamed.reset();
        CHECK_FALSE(t.OnActionVerb(kBsa, ask, i == 0, false, std::nullopt, &renamed, &answer, std::nullopt, &replaced));
        CHECK_FALSE(renamed);
        REQUIRE(replaced);
        std::int32_t given = 0;
        std::uint16_t given_flags = 1;
        std::memcpy(&given, replaced->data() + addr::kReqVerb, sizeof given);
        std::memcpy(&given_flags, replaced->data() + addr::kReqFlags, sizeof given_flags);
        CHECK(given == addr::kInterruptWeakPointHit);
        CHECK(given_flags == 0);
        (void)t.Step(g, false, 0, kMain);
    }
    // With no wrap to give it by: left out.
    CHECK(hit(false));
    CHECK_FALSE(renamed);
    // In his fall: never his Provoke.
    t.Publish({ganondorf("LightBallDamage_Loop")});
    std::optional<Request> fall;
    renamed.reset();
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(134, kNode), true, false, std::nullopt, &renamed, &answer,
                               std::nullopt, &fall));
    CHECK_FALSE(renamed);
    CHECK(fall);  // (his fall's repeat, as for every other ask of his AI)
    // Past it: his Provoke.
    t.Publish({ganondorf("Fly")});
    CHECK_FALSE(hit(true));
    REQUIRE(renamed);
    std::int32_t verb = 0;
    std::memcpy(&verb, renamed->data() + addr::kReqVerb, sizeof verb);
    CHECK(verb == addr::kVerbProvoke);
}

TEST_CASE("native boss: ganondorf-hang-0153: a hit past the down is his Provoke, a move that ends") {
    const auto boss = [](std::string name, std::string animation) {
        Boss b{kActor, kBsa, Role::owner, std::move(name), 2};
        b.animation = std::move(animation);
        b.life = 14;
        return b;
    };
    const auto verb_of = [](const std::optional<Request>& r) {
        std::int32_t v = 0;
        std::memcpy(&v, r->data() + addr::kReqVerb, sizeof v);
        return v;
    };
    // One ask of his AI: the verb the game is given (nothing: left out).
    const auto ask = [&](Table& t, std::int32_t verb, bool changed) -> std::optional<std::int32_t> {
        std::optional<Request> renamed;
        if (t.OnActionVerb(kBsa, GameRequest(verb, kNode), changed, false, std::nullopt, &renamed)) {
            return std::nullopt;
        }
        return renamed ? verb_of(renamed) : verb;
    };
    const auto notes = [](Table& t) {
        int n = 0;
        for (const auto& line : t.TakeNotes()) {
            n += line.find("never ends") != std::string::npos ? 1 : 0;
        }
        return n;
    };
    for (const char* name : {"Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_Twinrova"}) {
        CAPTURE(name);
        // Hit in the air, asked every frame: Provoke each time, one note, one change sent to the copies.
        Table t;
        FakeGuest g;
        t.SetOn(true, true);
        t.Publish({boss(name, "BasicAttack_Loop")});
        CHECK(ask(t, 7, true) == 7);
        const std::uint32_t seq = t.OwnerState(kActor)->seq;
        (void)notes(t);
        CHECK(ask(t, 134, true) == 80);
        for (int i = 0; i < 60; ++i) {
            CHECK(ask(t, 134, false) == 80);
        }
        CHECK(notes(t) == 1);
        CHECK(t.Totals().endless_reactions == 61);
        auto s = t.OwnerState(kActor);
        REQUIRE(s);
        REQUIRE(s->action);
        CHECK(s->action->verb == 80);
        CHECK(s->action->changed);
        CHECK(ask(t, 7, true) == 7);  // it fights on
        // Taken in the first frame after a down (the animation still names it), then he flies: the repeats are
        // his Provoke, sent as a new move.
        t.Publish({boss(name, "DownTimeReaction_End")});
        CHECK(ask(t, 134, true) == 134);
        t.Publish({boss(name, "Fly")});
        CHECK(ask(t, 134, false) == 80);
        CHECK(ask(t, 134, false) == 80);
        s = t.OwnerState(kActor);
        CHECK(s->action->verb == 80);
        CHECK(s->action->changed);
        CHECK(s->seq > seq);
        CHECK(ask(t, 7, true) == 7);
        // The down's name stays (the reaction plays nothing): swapped once it is clearly stuck.
        t.Publish({boss(name, "DownTimeReaction_End")});
        CHECK(ask(t, 134, true) == 134);
        for (std::uint64_t i = 0; i + 1 < 180; ++i) {
            t.Step(g, false, 0, kMain);
            CHECK(ask(t, 134, false) == 134);
        }
        t.Step(g, false, 0, kMain);
        CHECK(ask(t, 134, false) == 80);
        CHECK(ask(t, 7, true) == 7);
        // His down just asked, its animation not read yet: the reaction must not take its place.
        t.Publish({boss(name, "BasicAttack_Loop")});
        CHECK(ask(t, 137, true) == 137);
        CHECK_FALSE(ask(t, 134, true));
        CHECK(t.OwnerState(kActor)->action->verb == 137);
    }
    // Asked every frame past the stall time: counted as asks, so he chooses again.
    Table t;
    FakeGuest g;
    t.SetOn(true, true);
    const std::int32_t brain = 14;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    t.Publish({boss("Enemy_DungeonBoss_Ganondorf", "BasicAttack_Loop")});
    CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
    std::optional<CoopPuppet::Call> c;
    for (std::uint64_t i = 0; i < 1510 && !c; ++i) {
        (void)t.OnActionVerb(kBsa, GameRequest(134, kNode), i == 0, false);
        t.Publish({boss("Enemy_DungeonBoss_Ganondorf", "BasicAttack_Loop")});
        c = t.Step(g, false, 0, kMain);
    }
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[1] == 14);
}

TEST_CASE("native boss: row 149: our boss stuck in one move with no hit chooses again, sent to every copy") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    const std::int32_t brain = 12;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    t.Publish({Dodongo(Role::owner, "Rolling_Loop", 24)});
    CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
    // Short of the stall: nothing (a real roll ends at a wall within seconds).
    CHECK_FALSE(HoldMove(t, g, Table::kStallSteps - 2));
    auto c = HoldMove(t, g, 4);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[0] == kBsa);
    CHECK(c->x[1] == 12);  // the brain verb it is in, again
    CHECK(c->x[2] == 1);   // forced
    CHECK(t.Totals().owner_stalls == 1);
    // The call runs the wrap as our caller's: kept and sent as any change of ours.
    const std::uint32_t seq = t.OwnerState(kActor)->seq;
    CHECK_FALSE(t.OnBrainVerb(kBsa, brain, true, true));
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.Totals().owner_rechosen == 1);
    const auto s = t.OwnerState(kActor);
    REQUIRE(s);
    CHECK(s->seq == seq + 1);
    REQUIRE(std::holds_alternative<BossBrain>(s->recent.back().what));
    CHECK(std::get<BossBrain>(s->recent.back().what).verb == 12);
    CHECK(std::get<BossBrain>(s->recent.back().what).force);
    // Asked once: the next frame makes no call.
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    bool noted = false;
    for (const std::string& n : t.TakeNotes()) {
        noted = noted || n.find("held 'Rolling_Loop'") != std::string::npos;
    }
    CHECK(noted);
    // Still stuck: again, at most kMaxStallRechoices times in the one move (then the server's hand-over).
    int more = 0;
    for (int i = 0; i < Table::kMaxStallRechoices + 1; ++i) {
        if (HoldMove(t, g, Table::kStallSteps + 2)) {
            ++more;
            CHECK_FALSE(t.Step(g, true, 0, kMain));
        }
    }
    CHECK(more == Table::kMaxStallRechoices - 1);
    // A new move: counted from it, re-chosen again if it sticks too.
    CHECK(HoldMove(t, g, Table::kStallSteps + 2, "Rolling_Start"));
}

TEST_CASE("native boss: row 149: the stall count goes on through the re-choice's own short move, to 3 of 3") {
    // Run 20261120-184021: Phantom Ganon stuck in 'Run' (verb 40); each re-choice made his AI ask verb 96 for 22
    // frames and then 40 again, and the count started over: "1 of 3" four times.
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    const std::int32_t brain = 12;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    t.Publish({Dodongo(Role::owner, "Rolling_Loop", 24)});
    CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
    const auto said = [&](const char* text) {
        bool found = false;
        for (const std::string& n : t.TakeNotes()) {
            found = found || n.find(text) != std::string::npos;
        }
        return found;
    };
    const auto rechosen = [&] {  // the re-choice's call runs, then its short other move
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK_FALSE(HoldMove(t, g, 22, "Rolling_Start"));
    };
    REQUIRE(HoldMove(t, g, Table::kStallSteps + 2));
    CHECK(said("(1 of 3)"));
    rechosen();
    REQUIRE(HoldMove(t, g, Table::kStallSteps + 2));
    CHECK(said("(2 of 3)"));
    rechosen();
    REQUIRE(HoldMove(t, g, Table::kStallSteps + 2));
    CHECK(said("(3 of 3)"));
    rechosen();
    // No fourth: left to the server's hand-over (boss_stall_us).
    CHECK_FALSE(HoldMove(t, g, Table::kStallSteps * 2));
    CHECK(t.Totals().owner_stalls == 3);
    SUBCASE("a hit that took life forgets it: the same move stuck later is judged anew") {
        CHECK_FALSE(HoldMove(t, g, 2, "Rolling_Loop", true, 0));  // life 20
        t.TakeNotes();
        std::optional<CoopPuppet::Call> c;
        for (std::uint64_t i = 0; i < Table::kStallSteps + 2 && !c; ++i) {
            CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(5, kNode), false, false));
            t.Publish({Dodongo(Role::owner, "Rolling_Loop", 20)});
            c = t.Step(g, false, 0, kMain);
        }
        CHECK(c);
        CHECK(said("(1 of 3)"));
    }
    SUBCASE("another move that sticks is counted from 1") {
        REQUIRE(HoldMove(t, g, Table::kStallSteps + 2, "Rolling_Start"));
        CHECK(said("(1 of 3)"));
    }
}

TEST_CASE("native boss: row 189: a boss whose fight has not begun here is never judged stuck, until it is hit") {
    // Geno's four-player run: nobody had played Gohma's intro, the server's last resort gave her to a game outside
    // her room, and her wait there read "stuck, its AI chooses again" twice.
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    const std::int32_t brain = 12;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
    t.SetNotBegun({"Enemy_DungeonBoss_Dodongo"});
    CHECK_FALSE(HoldMove(t, g, Table::kStallSteps * 2, "Pre_Battle_Ceiling_Wait"));
    CHECK(t.Totals().owner_stalls == 0);
    SUBCASE("its fight begins (the list empties): a stuck move is judged again") {
        t.SetNotBegun({});
        CHECK(HoldMove(t, g, Table::kStallSteps + 2, "Pre_Battle_Ceiling_Wait"));
    }
    SUBCASE("it lost life in our sight: in its fight whatever the list says") {
        CHECK_FALSE(HoldMove(t, g, 4, "Pre_Battle_Ceiling_Wait", true, 2));  // 24 -> 20
        std::optional<CoopPuppet::Call> c;
        for (std::uint64_t i = 0; i < Table::kStallSteps + 2 && !c; ++i) {
            CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(5, kNode), false, false));
            t.Publish({Dodongo(Role::owner, "Rolling_Loop", 20)});
            c = t.Step(g, false, 0, kMain);
        }
        CHECK(c);
    }
    SUBCASE("another boss's name on the list changes nothing") {
        t.SetNotBegun({"Enemy_DungeonBoss_Gohma"});
        CHECK(HoldMove(t, g, Table::kStallSteps + 2, "Pre_Battle_Ceiling_Wait"));
    }
}

TEST_CASE("native boss: boss turns: after a reaction the attack sequence stays on until its own next attack ends") {
    // Phantom Ganon, run 20261120-184021: RideJumpAttack 115 (Attack), SmallDamage 134 (0x6, Interrupt), 'Run' 40
    // (0), the ride 96 (0).
    constexpr std::uint64_t kAttack = 0x800000000001, kReaction = 0x6, kPlain = 0, kRun = 0x800000000000;
    {
        // An attack that ends by itself: the sequence falls at its end (the turn's edge).
        addr::AttackSequence s;
        CHECK_FALSE(addr::InAttackSequence(s, kPlain, true));
        CHECK(addr::InAttackSequence(s, kAttack, true));
        CHECK_FALSE(addr::InAttackSequence(s, kPlain, true));
    }
    {
        // An attack cut by a hit: on through the reaction, its tail and the plain moves after, until the next
        // attack; the edge is that attack's end.
        addr::AttackSequence s;
        CHECK(addr::InAttackSequence(s, kAttack, true));
        CHECK(addr::InAttackSequence(s, kReaction, true));
        CHECK(addr::InAttackSequence(s, kPlain, true));  // 'Run' after SmallDamage: no edge (the 184021 hand-over)
        CHECK(addr::InAttackSequence(s, kRun, true));
        CHECK(addr::InAttackSequence(s, kPlain, true));
        CHECK(addr::InAttackSequence(s, kAttack, true));
        CHECK_FALSE(addr::InAttackSequence(s, kPlain, true));
        CHECK_FALSE(addr::InAttackSequence(s, kRun, true));
    }
    {
        // Hit between attacks (no attack cut): the same.
        addr::AttackSequence s;
        CHECK_FALSE(addr::InAttackSequence(s, kPlain, true));
        CHECK(addr::InAttackSequence(s, kReaction, true));
        CHECK(addr::InAttackSequence(s, kPlain, true));
        CHECK(addr::InAttackSequence(s, kAttack, true));
        CHECK(addr::InAttackSequence(s, kReaction, true));  // cut again
        CHECK(addr::InAttackSequence(s, kPlain, true));
    }
    {
        // A plain enemy: no memory, so its quiet time after a hit reads as quiet (the server's idle turn).
        addr::AttackSequence s;
        CHECK(addr::InAttackSequence(s, kReaction, false));
        CHECK_FALSE(addr::InAttackSequence(s, kPlain, false));
        CHECK(addr::InAttackSequence(s, kAttack, false));
        CHECK_FALSE(addr::InAttackSequence(s, kPlain, false));
    }
}

TEST_CASE("native boss: row 149: a hit, an idle boss, our event, no life read or a copy never stall") {
    FakeGuest g;
    const std::int32_t brain = 12;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    {
        // A hit that took life halfway: counted again from it.
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
        CHECK_FALSE(HoldMove(t, g, Table::kStallSteps + 2, "Rolling_Loop", true, Table::kStallSteps / 2));
    }
    {
        // Its AI asks no action (Gohma waiting on the ceiling): no stall.
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
        CHECK_FALSE(HoldMove(t, g, Table::kStallSteps * 2, "Wait", false));
        CHECK(t.Totals().owner_stalls == 0);
    }
    {
        // Our event (its cutscene holds one animation): no stall.
        Table t;
        t.SetOn(true, true);
        t.SetEvent(true);
        CHECK_FALSE(HoldMove(t, g, Table::kStallSteps * 2));
    }
    {
        // No life read: nothing to judge by.
        Table t;
        t.SetOn(true, true);
        for (std::uint64_t i = 0; i < Table::kStallSteps * 2; ++i) {
            (void)t.OnActionVerb(kBsa, GameRequest(5, kNode), false, false);
            t.Publish({Dodongo(Role::owner, "Rolling_Loop", std::nullopt)});
            CHECK_FALSE(t.Step(g, false, 0, kMain));
        }
    }
    {
        // A copy: its owner's game judges.
        Table t;
        t.SetOn(true, true);
        t.Publish({Dodongo(Role::copy, "Rolling_Loop", 24)});
        t.Receive(kActor, BossBsa{3, 12, std::nullopt, {}});
        for (std::uint64_t i = 0; i < Table::kStallSteps * 2; ++i) {
            t.Publish({Dodongo(Role::copy, "Rolling_Loop", 24)});
            CHECK_FALSE(t.Step(g, false, 0, kMain));
        }
        CHECK(t.Totals().owner_stalls == 0);
    }
    {
        // Native sync off (the switches): nothing at all.
        Table t;
        for (std::uint64_t i = 0; i < Table::kStallSteps * 2; ++i) {
            t.Publish({Dodongo(Role::owner, "Rolling_Loop", 24)});
            CHECK_FALSE(t.Step(g, false, 0, kMain));
        }
    }
}

TEST_CASE("fix-deadhand-wait-stall-0141: a wait its AI chose, asked again every frame, is never judged stuck") {
    // Row 628: Dead Hand (ours) under the ground, 'Wait_UnderGround' (brain 40, action 40), its AI asking that
    // wait each frame until a hand has caught someone: re-chosen at 25 s as if stuck.
    FakeGuest g;
    const std::int32_t brain = 40;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    const auto hold = [&](Table& t, std::uint64_t steps, std::optional<bool> attacking) {
        std::optional<CoopPuppet::Call> c;
        for (std::uint64_t i = 0; i < steps && !c; ++i) {
            CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(40, kNode), false, false));
            Boss b = Dodongo(Role::owner, "Wait_UnderGround", 45);
            b.own_attack = attacking;  // (fix-boss-stall-waits-0143: the move's own Attack attribute)
            b.attacking = attacking;
            t.Publish({b});
            c = t.Step(g, false, 0, kMain);
        }
        return c;
    };
    {
        // Neither an attack nor a reaction's tail (its own game's attributes): a wait, held as long as the players
        // keep away.
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
        CHECK_FALSE(hold(t, Table::kStallSteps * 4, false));
        CHECK(t.Totals().owner_stalls == 0);
    }
    {
        // The same move read as an attack: stuck, re-chosen as before (row 149).
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
        auto c = hold(t, Table::kStallSteps + 4, true);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(t.Totals().owner_stalls == 1);
    }
    {
        // Not read: judged, as before.
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
        CHECK(hold(t, Table::kStallSteps + 4, std::nullopt));
    }
    {
        // A wait that turns into an attack held as long: counted from the attack's start.
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
        CHECK_FALSE(hold(t, Table::kStallSteps * 2, false));
        CHECK_FALSE(hold(t, Table::kStallSteps - 2, true));
        CHECK(hold(t, 4, true));
    }
    using CoopBossNative::StallJudged;
    CHECK_FALSE(StallJudged("Wait_UnderGround", 45, false));
    CHECK(StallJudged("Wait_UnderGround", 45, true));
    CHECK(StallJudged("Wait_UnderGround", 45, std::nullopt));
    CHECK_FALSE(StallJudged("Die", 45, true));  // (the other rules stand)
}

namespace {

// fix-boss-stall-waits-0143: one member of a boss in our walk (number n: its own actor and BSA; n 0 = kActor/kBsa).
Boss Member(std::uint64_t n, std::string name, std::string animation, std::int32_t life, std::optional<bool> own_attack,
            std::optional<bool> attacking = true) {
    Boss b{kActor + n * 0x1000, kBsa + n * 0x1000, Role::owner, std::move(name), 2};
    b.animation = std::move(animation);
    b.life = life;
    b.own_attack = own_attack;
    b.attacking = attacking;  // (the carried sequence: on after a reaction, as in the logs)
    return b;
}

// Steps of our walk, the member at kBsa asking its move's action each frame, until the table asks a call.
std::optional<CoopPuppet::Call> HoldWalk(Table& t, FakeGuest& g, std::uint64_t steps, const std::vector<Boss>& walk) {
    for (std::uint64_t i = 0; i < steps; ++i) {
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(5, kNode), false, false));
        t.Publish(walk);
        if (auto c = t.Step(g, false, 0, kMain)) {
            return c;
        }
    }
    return std::nullopt;
}

constexpr const char* kBongo = "Enemy_DungeonBoss_BongoBongo";
constexpr const char* kLeft = "Enemy_DungeonBoss_BongoBongo_LeftHand";
constexpr const char* kRight = "Enemy_DungeonBoss_BongoBongo_RightHand";

}  // namespace

TEST_CASE("fix-boss-stall-waits-0143: a wait after a reaction reads its own Attack attribute, not the carried one") {
    using CoopBossNative::StallJudged;
    // Rows 1008/1009 (Bongo Bongo), 999 (Dodongo's spawner), 892-973 (Flare Dancer): each held move's verb has no
    // Attack attribute (13: 0x9000800000000000, 40: 0x0, the 'turns:' lines of earlier fights), but the sequence
    // carried after a hit read attacking = true: judged before (StallJudged on that value), not now.
    struct StallLine {
        const char* name;
        const char* animation;
        std::int32_t life;
    };
    for (const StallLine& l :
         {StallLine{kRight, "DamageLp", 100}, StallLine{kLeft, "CrushLp", 100}, StallLine{kRight, "Drumming_Wait", 100},
          StallLine{kBongo, "Attack", 22}, StallLine{"Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo", "WaitUnderGround", 1},
          StallLine{"Enemy_MiddleBoss_FlareDancer", "Wait", 30}}) {
        CAPTURE(l.name);
        CAPTURE(l.animation);
        CHECK(StallJudged(l.animation, l.life, true));  // before: the carried sequence's value
        CHECK_FALSE(StallJudged(l.animation, l.life, false));
        Table t;
        t.SetOn(true, true);
        FakeGuest g;
        CHECK_FALSE(HoldWalk(t, g, Table::kStallSteps * 3, {Member(0, l.name, l.animation, l.life, false)}));
        CHECK(t.Totals().owner_stalls == 0);
    }
}

TEST_CASE("fix-boss-stall-waits-0143 review: own_attack is this frame's addr::IsAttack of the logged verb words") {
    // Bongo Bongo's 'turns:' lines: 112/131/116 = 0x1 (Attack), 40/109 = 0x0, 13 = 0x9000800000000000 (a hand stunned
    // or pressing), the body's reaction 134 = 0x400000000000006 (Interrupt: a reaction running now stays judged).
    CHECK(addr::IsAttack(0x1));
    CHECK(addr::IsAttack(0x400000000000006));
    CHECK_FALSE(addr::IsAttack(0x0));
    CHECK_FALSE(addr::IsAttack(0x9000800000000000));
}

TEST_CASE("fix-boss-stall-waits-0143: an order group's member waiting on another member is not stuck") {
    using CoopBossNative::OrderGroupOf;
    CHECK(OrderGroupOf(kLeft) == kBongo);
    CHECK(OrderGroupOf(kRight) == kBongo);
    CHECK(OrderGroupOf(kBongo) == kBongo);
    CHECK(OrderGroupOf("Enemy_DungeonBoss_Dodongo").empty());
    CHECK(OrderGroupOf("Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo").empty());
    FakeGuest g;
    for (std::uint64_t n = 0; n < 3; ++n) {
        // rca-brain-root-null-c9a58-0144: each member in a brain verb (LandBattle), as in the game: a re-choice sets it
        // again, never 0.
        const std::int32_t battle = 12;
        g.Write(kBsa + n * 0x1000 + addr::kBsaBrainVerb, &battle, sizeof battle);
    }
    SUBCASE("row 1008: the left hand's drum wait in its attack verb (112) while the right hand is stunned") {
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(HoldWalk(t, g, Table::kStallSteps * 3,
                             {Member(0, kLeft, "Drumming_Wait", 100, true), Member(1, kRight, "DamageLp", 100, false),
                              Member(2, kBongo, "Wait", 56, false)}));
        CHECK(t.Totals().owner_stalls == 0);
    }
    SUBCASE("row 1008: the body holds its crush order (112) while the left hand presses a player") {
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(HoldWalk(t, g, Table::kStallSteps * 3,
                             {Member(0, kBongo, "HandAttack_Crush_L_Start", 56, true),
                              Member(1, kLeft, "CrushLp", 100, false), Member(2, kRight, "Drumming_Wait", 100, false)}));
        CHECK(t.Totals().owner_stalls == 0);
    }
    SUBCASE("another member changing its move keeps the count at 0") {
        Table t;
        t.SetOn(true, true);
        for (int i = 0; i < 6; ++i) {
            CHECK_FALSE(HoldWalk(t, g, Table::kStallSteps / 2,
                                 {Member(0, kLeft, "Drumming_Wait", 100, true),
                                  Member(1, kRight, i % 2 ? "Punch" : "Swipe", 100, true),
                                  Member(2, kBongo, "Attack", 56, true)}));
        }
        CHECK(t.Totals().owner_stalls == 0);
    }
    SUBCASE("the whole group held in attacks of its own: stuck, re-chosen (row 149's rule)") {
        Table t;
        t.SetOn(true, true);
        CHECK(HoldWalk(t, g, Table::kStallSteps + 4,
                       {Member(0, kLeft, "Drumming_Wait", 100, true), Member(1, kRight, "Punch", 100, true),
                        Member(2, kBongo, "HandAttack_Crush_L_Start", 56, true)}));
        CHECK(t.Totals().owner_stalls == 1);
    }
    SUBCASE("alone in the walk (its other members gone or dead out of it): judged by its own move") {
        Table t;
        t.SetOn(true, true);
        CHECK(HoldWalk(t, g, Table::kStallSteps + 4, {Member(0, kLeft, "Drumming_Wait", 100, true)}));
    }
    SUBCASE("row 149 kept: King Dodongo's stuck roll is judged while his spawner waits under the ground") {
        Table t;
        t.SetOn(true, true);
        CHECK(HoldWalk(t, g, Table::kStallSteps + 4,
                       {Member(0, "Enemy_DungeonBoss_Dodongo", "Rolling_Loop", 24, true),
                        Member(1, "Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo", "WaitUnderGround", 1, false)}));
        CHECK(t.Totals().owner_stalls == 1);
    }
}

TEST_CASE("boss-die-0116: the stall check judges only fight moves: never a death, life 0 or a cutscene") {
    using CoopBossNative::StallJudged;
    // Row 149's moves (King Dodongo's roll, Gohma's ceiling walk, a Barinade spin): judged.
    for (const char* move : {"Rolling_Loop", "Rolling_Start", "CeilingMove", "Climb_All", "Down_Loop", "Spin_Loop",
                             "Attack", "Wait", "AttackEnd_Hit", "Pre_Battle_Ceiling_Wait"}) {
        CAPTURE(std::string(move));
        CHECK(StallJudged(move, 24));
    }
    // Deaths (an own death move before the Director's outro, at any life the revive left) and cuts: never.
    for (const char* not_a_move : {"Die", "Die_Start", "Dead", "Dead_Fall", "Damage_Death", "Death2",
                                   "C01-Enemy_DungeonBoss_Gohma-A-0", "C03_00-Enemy_DungeonBoss_Gohma-A-0",
                                   "AS-C02_00-Enemy_DungeonBoss_Gohma-A-0",
                                   "AS-C10-Dm_FireTemple_BossIn_Enemy_DungeonBoss_Volvagia-A-0",
                                   "Dm_Deku_BossOut_Gohma"}) {
        CAPTURE(std::string(not_a_move));
        CHECK_FALSE(StallJudged(not_a_move, 1));
        CHECK_FALSE(StallJudged(not_a_move, 24));
    }
    // Life 0 whatever plays (a Bongo Bongo hand down), and nothing read.
    CHECK_FALSE(StallJudged("Wait", 0));
    CHECK_FALSE(StallJudged("Wait", -2));
    CHECK_FALSE(StallJudged("Wait", std::nullopt));
    CHECK_FALSE(StallJudged("", 24));
    // Words only as words: a move with them inside another word stays a move.
    CHECK(StallJudged("Diet_Wait", 24));
    CHECK(StallJudged("Undead_Walk", 24));
    CHECK(StallJudged("Cry", 24));
    // The sleep a boss waits in for its intro: never a held move (Gohma re-chosen twice before anyone came in).
    CHECK_FALSE(StallJudged("Sleep", 21));
    // fix-crash-barinade-tentacle-unbind-0152: Barinade's look, held in her attack with nobody hitting her: no stall
    CHECK_FALSE(StallJudged("Body_All_Material_Anime", 15, true));
    CHECK_FALSE(StallJudged("Body_All_Material_Anime", 15));
}

TEST_CASE("boss-die-0116: every boss and part held in its death or a cut never chooses again, a live stuck move does") {
    FakeGuest g;
    const std::int32_t brain = 8;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    // Steps of our own boss `name` in one held animation at one life, its AI asking each frame.
    const auto hold = [&](Table& t, std::string_view name, std::string_view animation, std::int32_t life,
                          std::uint64_t steps) {
        std::optional<CoopPuppet::Call> call;
        for (std::uint64_t i = 0; i < steps && !call; ++i) {
            CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(141, kNode), false, false));
            Boss b{kActor, kBsa, Role::owner, std::string(name), 2};
            b.animation = std::string(animation);
            b.life = life;
            t.Publish({b});
            call = t.Step(g, false, 0, kMain);
        }
        return call;
    };
    for (const char* name : {"Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_Dodongo", "Enemy_DungeonBoss_Barinade",
                             "Enemy_DungeonBoss_PhantomGanon", "Enemy_DungeonBoss_Volvagia", "Enemy_DungeonBoss_Morpha",
                             "Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_LeftHand",
                             "Enemy_DungeonBoss_BongoBongo_RightHand", "Enemy_DungeonBoss_Kotake",
                             "Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Twinrova", "Enemy_DungeonBoss_Ganon",
                             "Enemy_DungeonBoss_Ganon_SecondHalfBattle"}) {
        CAPTURE(std::string(name));
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
        // Its death move held at the life the revive left (Gohma's test kill, LANE2 06:47 UTC), at life 0, a cut.
        CHECK_FALSE(hold(t, name, "Die", 1, Table::kStallSteps * 2));
        CHECK_FALSE(hold(t, name, "Dead_Loop", 0, Table::kStallSteps * 2));
        CHECK_FALSE(hold(t, name, "Wait", 0, Table::kStallSteps * 2));
        CHECK_FALSE(hold(t, name, "C01-Enemy_DungeonBoss_Gohma-A-0", 20, Table::kStallSteps * 2));
        CHECK(t.Totals().owner_stalls == 0);
        // The skip hides no live stuck move: the same boss then stuck in a fight move chooses again.
        const auto c = hold(t, name, "Rolling_Loop", 20, Table::kStallSteps + 4);
        REQUIRE(c);
        CHECK(c->x[1] == 8);
        CHECK(t.Totals().owner_stalls == 1);
    }
}

TEST_CASE("native boss: row 149: a copy made ours chooses again unless its own AI ran its body (our stun)") {
    FakeGuest g;
    const std::int32_t brain = 12;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    {
        // Its body ran the owner's roll while its own AI's requests were skipped: once ours, its AI chooses again.
        Table t;
        t.SetOn(true, true);
        t.Publish({Dodongo(Role::copy, "Rolling_Loop", 24)});
        t.Receive(kActor, BossBsa{3, 12, std::nullopt, {}});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        t.Publish({Dodongo(Role::owner, "Rolling_Loop", 24)});
        auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(c->x[1] == 12);
        // Not made that frame (the runtime could not): asked again, not lost.
        c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK_FALSE(t.OnBrainVerb(kBsa, brain, true, true));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.Totals().owner_rechosen == 1);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    {
        // Handed to us at our stun (our own hit: its own reaction runs its body): left as it is.
        Table t;
        t.SetOn(true, true);
        t.Publish({Dodongo(Role::copy, "Down", 24)});
        t.Receive(kActor, BossBsa{3, 12, std::nullopt, {}});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        t.NoteOwnHit(kActor);
        t.Publish({Dodongo(Role::owner, "Down", 24)});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK(t.Totals().owner_rechosen == 0);
    }
    {
        // Ours from the start (solo, or the first owner): nothing.
        Table t;
        t.SetOn(true, true);
        t.Publish({Dodongo(Role::owner, "Wait", 24)});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
}

TEST_CASE("native boss: row 169, phase 6: a copy's own stun is no own time, a hand-over during it keeps the stun") {
    FakeGuest g;
    const std::int32_t brain = 12;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    {
        // King Dodongo swallowed our bomb: his own interrupt laid the copy 'Down' with no hit and no shot read.
        // The stun's DAMAGE of 0 hands him to us: the asks his AI made since are made late, no re-choose (it cut
        // the stun short: 'Down' for good at life 1).
        Table t;
        t.SetOn(true, true);
        t.Publish({Dodongo(Role::copy, "Down", 1)});
        t.Receive(kActor, BossBsa{3, 12, std::nullopt, {}});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        t.NoteOwnHit(kActor, false, true);
        t.NoteOwnHit(kActor, false, true);  // (every walk while it lies there: counted once)
        CHECK(t.Totals().copy_own_stuns == 1);
        // No own time: its own changes skipped (its body plays its own stun: the gate lets it through, bounded).
        CHECK(t.CopiesRunningOwn().empty());
        CHECK(t.CopiesLeavingPlace().empty());
        CHECK(t.OnBrainVerb(kBsa, 13, false, false));
        t.Publish({Dodongo(Role::owner, "Down", 1)});
        CHECK(t.Totals().made_ours_late == 1);
        auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(c->x[1] == 13);  // the stun's end asked its next move: made now, as ours
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK(t.Totals().owner_rechosen == 0);
    }
    {
        // Not a copy (ours already, or no owner's state yet): nothing.
        Table t;
        t.SetOn(true, true);
        t.Publish({Dodongo(Role::owner, "Down", 1)});
        t.NoteOwnHit(kActor, false, true);
        Table u;
        u.SetOn(true, true);
        u.Publish({Dodongo(Role::copy, "Down", 1)});
        u.NoteOwnHit(kActor, false, true);
        CHECK(t.Totals().copy_own_stuns == 0);
        CHECK(u.Totals().copy_own_stuns == 0);
    }
    {
        // Without its own stun (the row 149 case) a copy made ours still chooses again.
        Table t;
        t.SetOn(true, true);
        t.Publish({Dodongo(Role::copy, "Rolling_Loop", 24)});
        t.Receive(kActor, BossBsa{3, 12, std::nullopt, {}});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        t.Publish({Dodongo(Role::owner, "Rolling_Loop", 24)});
        auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(t.Totals().made_ours_late == 0);
    }
}

TEST_CASE("fix-king-dodongo-roll-hits-0152: made ours by our own hit in his stun he stays open until it is over") {
    // Row 169: our own interrupt runs its chance time on, the only time a hit takes life: closed at the hand-over, no
    // player could hit him for the rest of it.
    struct Case {
        const char* at;    // the hand-over
        bool hit;          // ... soon after our own hit
        const char* next;  // what he plays after the stun
        bool now;          // closed at the hand-over
        bool later;        // closed once `next` plays
    };
    for (const Case& c : {Case{"Down", true, "Walk_Start", false, true}, Case{"BombEat", true, "Walk_Start", false, true},
                          Case{"Down", true, "Inhale_Start", false, false},  // (his inhale's own Leave closes him)
                          Case{"Down", false, "Walk_Start", true, false}}) {
        CAPTURE(std::string(c.at));
        CAPTURE(std::string(c.next));
        CAPTURE(c.hit);
        FakeGuest g;
        const std::int32_t brain = 12;
        g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
        Table t;
        t.SetOn(true, true);
        t.Publish({Dodongo(Role::copy, c.at, 1)});
        t.Receive(kActor, BossBsa{3, 12, std::nullopt, {}});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        if (c.hit) {
            t.NoteOwnHit(kActor, false, true);
            CHECK(t.OnBrainVerb(kBsa, 13, false, false));
        }
        t.Publish({Dodongo(Role::owner, c.at, 1)});
        CHECK(t.TakeBoardPuts().size() == (c.now ? 1u : 0u));
        t.Publish({Dodongo(Role::owner, "Down", 1)});
        CHECK(t.TakeBoardPuts().empty());
        t.Publish({Dodongo(Role::owner, c.next, 1)});
        const auto puts = t.TakeBoardPuts();
        REQUIRE(puts.size() == (c.later ? 1u : 0u));
        if (c.later) {
            CHECK(puts[0].actor == kActor);
            CHECK(puts[0].close);
            CHECK_FALSE(puts[0].corner);
        }
        t.Publish({Dodongo(Role::owner, "Walk_Loop", 1)});
        CHECK(t.TakeBoardPuts().empty());
    }
}

TEST_CASE("fix-boss-guards-follow-owner-0152: every boss with a guard is put at rest when made ours, after our own stun if our hit made it") {
    struct Case {
        const char* name;
        const char* at;    // the hand-over
        bool hit;          // ... soon after our own hit
        const char* mid;   // what it plays next, still in that stun
        bool now;          // put at rest at the hand-over
    };
    for (const Case& c : {Case{"Enemy_DungeonBoss_BongoBongo", "Down", true, "Damage", false},
                          Case{"Enemy_DungeonBoss_BongoBongo", "Down", false, "Damage", true},
                          Case{"Enemy_DungeonBoss_BongoBongo", "WaitOpen", false, "WaitOpen", true},
                          Case{"Enemy_DungeonBoss_BongoBongo_LeftHand", "Punch", false, "Punch", true},
                          Case{"Enemy_DungeonBoss_BongoBongo_RightHand", "Punch", false, "Punch", true},
                          Case{"Enemy_MiddleBoss_BigOcto", "Stun_R_Lp", true, "Stun_R_Damage", false},
                          Case{"Enemy_MiddleBoss_BigOcto", "Stun_R_Lp", false, "Stun_R_Damage", true}}) {
        CAPTURE(std::string(c.name));
        CAPTURE(std::string(c.at));
        CAPTURE(c.hit);
        const auto boss = [&c](Role role, const char* animation) {
            Boss b = Dodongo(role, animation, 9);
            b.name = c.name;
            return b;
        };
        FakeGuest g;
        const std::int32_t brain = 12;
        g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
        Table t;
        t.SetOn(true, true);
        t.Publish({boss(Role::copy, c.at)});
        t.Receive(kActor, BossBsa{3, 12, std::nullopt, {}});
        (void)t.Step(g, false, 0, kMain);
        if (c.hit) {
            t.NoteOwnHit(kActor, false, true);
            CHECK(t.OnBrainVerb(kBsa, 13, false, false));
        }
        CHECK(t.TakeBoardPuts().empty());  // (a copy: never)
        t.Publish({boss(Role::owner, c.at)});
        CHECK(t.TakeBoardPuts().size() == (c.now ? 1u : 0u));
        t.Publish({boss(Role::owner, c.mid)});
        CHECK(t.TakeBoardPuts().empty());
        t.Publish({boss(Role::owner, "Wait")});
        const auto puts = t.TakeBoardPuts();
        REQUIRE(puts.size() == (c.now ? 0u : 1u));
        if (!c.now) {
            CHECK(puts[0].close);
            CHECK_FALSE(puts[0].corner);
        }
        t.Publish({boss(Role::owner, "Wait")});
        CHECK(t.TakeBoardPuts().empty());
    }
}

TEST_CASE("native boss: row 149, phase 6: after our hit a copy runs no move of its own, the owner's stays put in") {
    FakeGuest g;
    const std::int32_t brain = 12;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    const auto roll = ActionFromRequest(GameRequest(5, kNode));
    REQUIRE(roll);
    // The owner's roll put into the copy (its node learnt from its own skipped ask).
    const auto start = [&](Table& t) {
        t.Publish({Dodongo(Role::copy, "Rolling_Loop", 24)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(8, kNode), false, false));  // (no owner's state: runs)
        t.Receive(kActor, BossBsa{3, 12, roll, {}});
        auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kMalloc);
        c = t.Step(g, true, kBlock, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kRequestActionVerb);
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.Totals().action_applied == 1);
    };
    {
        // A sword hit with no stun: no own time (phase 6): the roll goes on, nothing asked again.
        Table t;
        t.SetOn(true, true);
        start(t);
        t.NoteOwnHit(kActor);
        for (std::uint64_t i = 0; i <= Table::kReactSteps + 2; ++i) {
            CHECK_FALSE(t.Step(g, false, 0, kMain));
        }
        CHECK(t.Totals().action_applied == 1);
    }
    {
        // Its own AI asks a move of its own after the hit (Inhale): skipped (before phase 6 it ran, and the owner's
        // roll was then asked again over it: the slide back the owner saw).
        Table t;
        t.SetOn(true, true);
        start(t);
        t.NoteOwnHit(kActor);
        CHECK(t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false));
        for (std::uint64_t i = 0; i <= Table::kReactSteps + 2; ++i) {
            CHECK_FALSE(t.Step(g, false, 0, kMain));
        }
        CHECK(t.Totals().action_applied == 1);
        CHECK(t.Totals().copy_own_run == 0);
    }
    {
        // A new owner whose state names another move: asked.
        Table t;
        t.SetOn(true, true);
        start(t);
        t.Publish({Dodongo(Role::copy, "Rolling_Loop", 24, 3)});
        const auto inhale = ActionFromRequest(GameRequest(9, kNode));
        t.Receive(kActor, BossBsa{4, 12, inhale, {}});
        auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kRequestActionVerb);
        CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 9);
    }
    {
        // A new owner whose state names the move our copy runs (its old owner's): not asked again.
        Table t;
        t.SetOn(true, true);
        start(t);
        t.Publish({Dodongo(Role::copy, "Rolling_Loop", 24, 3)});
        t.Receive(kActor, BossBsa{4, 12, roll, {}});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK(t.Totals().moves_kept == 1);
    }
}

// Row 149, every native boss: the stall check is not King Dodongo's alone. Barinade, Morpha, Bongo Bongo, Volvagia
// and Gohma run the same Table path (their names only label the boss here; the animation names are test names): one
// held move with no hit is re-chosen, a move that changes animation (Barinade's spin cycle, Bongo Bongo's hand
// slams) or a hit taken is never judged stuck.
TEST_CASE("native boss: row 149: Barinade, Morpha, Bongo Bongo, Volvagia and Gohma stuck in one move choose again") {
    const std::int32_t brain = 7;
    for (const char* name : {"Enemy_DungeonBoss_Barinade", "Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_BongoBongo",
                             "Enemy_DungeonBoss_Volvagia", "Enemy_DungeonBoss_Gohma"}) {
        CAPTURE(name);
        const auto boss = [name](std::string animation, std::int32_t life) {
            Boss b{kActor, kBsa, Role::owner, name, 2};
            b.animation = std::move(animation);
            b.life = life;
            return b;
        };
        // Steps of one move (its AI asking an action each frame); the call asked, if any.
        const auto hold = [&](Table& t, FakeGuest& g, std::uint64_t steps, auto&& animation_at, auto&& life_at) {
            for (std::uint64_t i = 0; i < steps; ++i) {
                CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(5, kNode), false, false));
                t.Publish({boss(animation_at(i), life_at(i))});
                if (auto c = t.Step(g, false, 0, kMain)) {
                    return std::optional<CoopPuppet::Call>(std::move(c));
                }
            }
            return std::optional<CoopPuppet::Call>{};
        };
        const auto same = [](std::uint64_t) { return std::string("Held_Loop"); };
        const auto full = [](std::uint64_t) { return 24; };
        {
            Table t;
            t.SetOn(true, true);
            FakeGuest g;
            g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
            t.Publish({boss("Held_Loop", 24)});
            CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
            const auto c = hold(t, g, Table::kStallSteps + 4, same, full);
            REQUIRE(c);
            CHECK(c->function == kMain + addr::kSetBrainVerb);
            CHECK(c->x[1] == static_cast<std::uint32_t>(brain));
            CHECK(c->x[2] == 1);
            CHECK(t.Totals().owner_stalls == 1);
        }
        {
            // A move whose animation changes every 2 s (a spin cycle, hand slams): never judged.
            Table t;
            t.SetOn(true, true);
            FakeGuest g;
            g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
            t.Publish({boss("Phase_A", 24)});
            CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
            const auto cycle = [](std::uint64_t i) { return std::string((i / 120) % 2 ? "Phase_B" : "Phase_A"); };
            CHECK_FALSE(hold(t, g, 3 * Table::kStallSteps, cycle, full));
            CHECK(t.Totals().owner_stalls == 0);
        }
        {
            // Hit every 10 s in one held animation (a long legitimate move under fire): never judged.
            Table t;
            t.SetOn(true, true);
            FakeGuest g;
            g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
            t.Publish({boss("Held_Loop", 24)});
            CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
            const auto hits = [](std::uint64_t i) { return 24 - static_cast<std::int32_t>(i / 600); };
            CHECK_FALSE(hold(t, g, 3 * Table::kStallSteps, same, hits));
            CHECK(t.Totals().owner_stalls == 0);
        }
    }
}

TEST_CASE("native boss: row 177, a copy names its own node of the owner's move (Phantom Ganon's appear)") {
    constexpr std::uint64_t kAppearNode = 0x4000100;  // its own AI's node that asks Appear (verb 4)
    constexpr std::uint64_t kRunNode = 0x4000200;     // the one that asks Run (verb 8), its last ask
    constexpr std::uint64_t kPlug = 0x5000000;
    Table t;
    t.SetOn(true, true);
    t.Publish({Boss{kActor, kBsa, Role::copy, "Enemy_DungeonBoss_PhantomGanon", 2}});
    Request appear = GameRequest(4, kAppearNode, false);
    std::memcpy(appear.data() + addr::kReqPlug, &kPlug, 8);
    appear[addr::kReqHasPlug] = 1;
    t.OnActionVerb(kBsa, appear, true, false);  // (no owner's state yet: its own runs)
    t.OnActionVerb(kBsa, GameRequest(8, kRunNode), true, false);
    // The owner's Appear asked through a plug (no place sent), then asked again.
    BossAction a = *ActionFromRequest(GameRequest(4, 0, false));
    a.changed = true;
    t.Receive(kActor, BossBsa{1, 2, a, {}});
    FakeGuest g;
    const std::int32_t verb = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &verb, 4);
    REQUIRE(t.Step(g, false, 0, kMain));  // the block
    auto c = t.Step(g, true, kBlock, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    // Named as its own AI asks Appear: that node and its plug (not Run's node, its last ask).
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == kAppearNode);
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqPlug) == kPlug);
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kReqHasPlug) == 1);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 4);
}

// fix-phantom-guest-invisible-0152: the game's rule for a move (main+0xc0f44): another verb, or "changed", starts it; the
// same verb asked again runs its module one update. His Appear shows him in its second update; his Disappear and his
// hurt move hide him.
namespace {
struct SkyGame {
    Table t;
    FakeGuest g;
    std::int32_t verb = 0;
    int updates = 0;
    int appears = 0;  // Appears started
    bool seen = false;
    bool took = false;    // the slot took a request this frame
    int busy_frames = 0;  // frames another holder has the slot
    int hide_updates = 1;  // the update of his Disappear that hides him
    explicit SkyGame(const char* name = "Enemy_DungeonBoss_PhantomGanon", Role role = Role::copy) {
        t.SetOn(true, true);
        t.Publish({Boss{kActor, kBsa, role, name, 2}});
        const std::int32_t brain = 2;
        g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    }
    std::uint64_t Ask(std::int32_t v, bool changed) {
        if (took || busy_frames > 0) {
            return addr::kActionSlotBusy;
        }
        took = true;
        if (changed || v != verb) {
            verb = v;
            updates = 1;
            appears += v == 95 ? 1 : 0;
        } else {
            ++updates;
        }
        if (verb == 95 && updates >= 2) {
            seen = true;
        } else if ((verb == 96 && updates >= hide_updates) || verb == 134) {
            seen = false;
        }
        return addr::kActionTaken;
    }
    void Owner(std::uint32_t seq, std::int32_t v) {
        BossAction a = *ActionFromRequest(GameRequest(v, 0, false));
        a.changed = true;
        t.Receive(kActor, BossBsa{seq, 2, a, {}});
    }
    // Frames of the game: the copy's own AI asks `own` each frame, then our caller's calls.
    void Run(int frames, std::int32_t own, bool own_changed = false) {
        for (int i = 0; i < frames; ++i) {
            took = false;
            if (!t.OnActionVerb(kBsa, GameRequest(own, kNode, false), own_changed, false)) {
                Ask(own, own_changed);
            }
            auto c = t.Step(g, false, 0, kMain);
            for (int n = 0; c && n < 8; ++n) {
                std::uint64_t answer = 0;
                if (c->function == kMain + addr::kMalloc) {
                    answer = kBlock;
                } else if (c->function == kMain + addr::kRequestActionVerb) {
                    answer = Ask(g.Get<std::int32_t>(kBlock + addr::kReqVerb), c->x[2] != 0);
                }
                c = t.Step(g, true, answer, kMain);
            }
            busy_frames = std::max(0, busy_frames - 1);
        }
    }
};
}  // namespace

TEST_CASE("native boss: fix-phantom-owner-floor-0152: his controller body is due its contact in the ball half's Fly only") {
    for (const Role role : {Role::copy, Role::owner}) {
        CAPTURE(static_cast<int>(role));
        SkyGame s("Enemy_DungeonBoss_PhantomGanon", role);
        const auto due = [&s](std::int32_t brain, std::int32_t verb) {
            s.g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
            s.g.Write(addr::ActionVerbAt(kBsa, 0), &verb, 4);
            s.t.Step(s.g, false, 0, kMain);
            return s.t.FloorBodies() == std::vector<std::uint64_t>{kActor};
        };
        CHECK_FALSE(due(12, 4));     // he rides in his paintings: no contact, as the game wants it
        CHECK_FALSE(due(12, 134));   // his hurt move
        CHECK_FALSE(due(14, 134));   // ... and its PhaseChange, whose own step comes here
        CHECK(due(14, 7));           // the ball half
        CHECK_FALSE(due(14, 139));   // his fall and his rush sweep with that body: the game's own requests
        CHECK_FALSE(due(14, 116));
        CHECK(due(14, 7));           // (each Fly again: made ours in the middle of any move, A -> B -> A)
        // Handed over while he flies: still due, in both directions.
        s.t.Publish({Boss{kActor, kBsa, role == Role::copy ? Role::owner : Role::copy, "Enemy_DungeonBoss_PhantomGanon", 2}});
        CHECK(due(14, 7));
        s.t.SetDying({"Enemy_DungeonBoss_PhantomGanon"});
        CHECK_FALSE(due(14, 7));     // his death is the game's
    }
    SkyGame dorf("Enemy_DungeonBoss_Ganondorf");
    const std::int32_t brain = 14, fly = 7;
    dorf.g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    dorf.g.Write(addr::ActionVerbAt(kBsa, 0), &fly, 4);
    dorf.t.Step(dorf.g, false, 0, kMain);
    CHECK(dorf.t.FloorBodies().empty());  // (no move of another boss leaves that body without its contact)
}

TEST_CASE("native boss: fix-phantom-guest-invisible-0152: the owner's Appear runs past its first step on a copy") {
    SkyGame s;
    s.Owner(1, 96);
    s.Run(5, 4);
    CHECK_FALSE(s.seen);
    s.Owner(2, 95);
    s.Run(10, 4);  // (its own AI rides on: another verb than the owner's, skipped)
    CHECK(s.seen);
    CHECK(s.verb == 95);
    CHECK(s.appears == 1);  // asked on, never started again
    CHECK(s.t.Totals().shows_owners == 1);
    CHECK(s.t.Totals().shows_ours == 0);
}

TEST_CASE("native boss: fix-phantom-guest-invisible-0152: a copy in the ball half is shown once, then flies on") {
    for (const std::int32_t own : {4, 7}) {  // its own AI asks another move, or the owner's Fly itself (held meanwhile)
        CAPTURE(own);
        SkyGame s;
        SUBCASE("a late joiner: the first state is the ball half's") { s.Owner(1, 7); }
        SUBCASE("the phase change's hit came one frame after his Appear") {
            s.Owner(1, 95);
            s.Run(1, own);
            s.Owner(2, 134);
            s.Run(20, own);
            CHECK_FALSE(s.seen);
            s.Owner(3, 7);
        }
        SUBCASE("the slot is busy for a while") {
            s.Owner(1, 7);
            s.Run(3, own);
            s.busy_frames = 8;
        }
        s.Run(30, own);
        CHECK(s.seen);
        CHECK(s.verb == 7);
        CHECK(s.t.Totals().shows_ours == 1);
        const int appears = s.appears;
        // His next moves of the ball half start no other show.
        s.Owner(10, 112);
        s.Run(10, own);
        CHECK(s.verb == 112);
        s.Owner(11, 7);
        s.Run(30, own);
        CHECK(s.verb == 7);
        CHECK(s.appears == appears);
        CHECK(s.t.Totals().shows_ours == 1);
        // Nor does verb 40, which he asks for a frame or two between two flights (g445-pgB, the owner's log).
        s.Owner(12, 40);
        s.Run(2, own);
        s.Owner(13, 112);
        s.Run(10, own);
        s.Owner(14, 7);
        s.Run(30, own);
        CHECK(s.verb == 7);
        CHECK(s.appears == appears);
        CHECK(s.t.Totals().shows_ours == 1);
    }
}

TEST_CASE("native boss: fix-phantom-guest-invisible-0152: a show cut by the owner's next move is made later, another owner's copy is shown again") {
    SkyGame s;
    s.Owner(1, 112);  // joined in a throw: not shown over it
    s.Run(10, 4);
    CHECK(s.verb == 112);
    CHECK_FALSE(s.seen);
    s.Owner(2, 7);
    s.busy_frames = 6;
    s.Run(4, 4);
    s.Owner(3, 112);
    s.Run(20, 4);
    CHECK(s.verb == 112);
    s.Owner(4, 7);
    s.Run(30, 4);
    CHECK(s.seen);
    CHECK(s.verb == 7);
    // Another owner: the copy is shown again.
    s.t.Publish({Boss{kActor, kBsa, Role::copy, "Enemy_DungeonBoss_PhantomGanon", 3}});
    s.seen = false;
    s.Owner(5, 7);
    s.Run(30, 4);
    CHECK(s.seen);
    CHECK(s.verb == 7);
}

TEST_CASE("native boss: fix-phantom-guest-invisible-0152: a slot that never frees gives the show up, no other boss gets one") {
    SkyGame s;
    s.Owner(1, 7);
    s.Run(3, 4);
    s.busy_frames = 1000;
    s.Run(300, 4);
    CHECK(s.t.Totals().shows_lost <= 3);
    SkyGame dorf("Enemy_DungeonBoss_Ganondorf");
    dorf.Owner(1, 7);
    dorf.Run(30, 4);
    CHECK(dorf.verb == 7);
    CHECK(dorf.appears == 0);
}

// fix-boss-hits-one-player-0153: what opens these bosses is a later step of their stun's module; the copy's own AI, not
// stunned, asks another move every frame (skipped).
TEST_CASE("native boss: fix-boss-hits-one-player-0153: the owner's stun runs on in a copy whose own AI is not stunned") {
    struct Case {
        const char* name;
        std::int32_t verb;
        const char* before;  // the animation before its down
        const char* down;
        const char* hurt;  // hit while it is down
        std::uint64_t open_ms;
    };
    for (const Case& k : {Case{"Enemy_DungeonBoss_Dodongo", 139, "BombEat", "Down", "Down", 3800},
                          Case{"Enemy_DungeonBoss_Volvagia", 134, "Hover", "ChanceTimeDamageStart", "SmallDamage", 3500},
                          Case{"Enemy_DungeonBoss_BongoBongo", 134, "Float", "Down", "Damage", 3000}}) {
        CAPTURE(k.name);
        CHECK(StunOpenMs(k.name, k.verb) == k.open_ms);
        SkyGame s(k.name);
        std::uint64_t now = 1000;
        s.t.SetClock([&now] { return now; });
        const auto shows = [&](const char* ours, const char* owners) {
            Boss b{kActor, kBsa, Role::copy, k.name, 2};
            b.animation = ours;
            b.owner_animation = owners;
            s.t.Publish({b});
        };
        const auto frames = [&](int n, std::int32_t own) {
            for (int i = 0; i < n; ++i) {
                now += 33;
                s.Run(1, own);
            }
        };
        shows(k.before, k.before);
        s.Owner(1, 112);
        frames(10, 4);
        CHECK(s.verb == 112);
        CHECK(s.updates == 1);  // (any other move of the owner's: put in once, as before)
        s.Owner(2, k.verb);
        frames(60, 4);
        CHECK(s.verb == k.verb);
        CHECK(s.updates >= 50);
        shows(k.down, k.down);
        frames(20, 4);
        const int opened = s.updates;
        shows(k.hurt, k.hurt);
        frames(20, 4);
        CHECK(s.updates >= opened + 19);
        // It stops before the module's own chance time is over, and the copy stays as it is: open.
        frames(static_cast<int>(k.open_ms / 33) + 5, 4);
        const int last = s.updates;
        frames(60, 4);
        CHECK(s.updates == last);
        CHECK(s.verb == k.verb);
        CHECK(s.t.Totals().stuns_run_on == 1);
        // The owner's next move ends it; a new stun runs on again, until the owner's boss gets up.
        s.Owner(3, 7);
        frames(10, 4);
        CHECK(s.verb == 7);
        CHECK(s.updates == 1);
        shows(k.before, k.before);
        s.Owner(4, k.verb);
        frames(30, 4);
        shows(k.down, k.down);
        frames(10, 4);
        CHECK(s.updates >= 35);
        shows(k.down, "Damage_End");
        frames(2, 4);
        const int up = s.updates;
        frames(30, 4);
        CHECK(s.updates == up);
        CHECK(s.t.Totals().stuns_run_on == 2);
        // Its own AI is stunned here too: its own asks run the move, ours stay out.
        s.Owner(5, 7);
        shows(k.before, k.before);
        frames(5, 4);
        const std::uint64_t asks = s.t.Totals().stun_asks;
        s.Owner(6, k.verb);
        frames(30, k.verb);
        CHECK(s.updates >= 28);
        CHECK(s.t.Totals().stun_asks == asks);
        // Another owner's copy: nothing of the old owner's stun is asked on.
        s.Owner(7, 7);
        frames(5, 4);
        s.Owner(8, k.verb);
        frames(5, 4);
        s.t.Publish({Boss{kActor, kBsa, Role::copy, k.name, 3}});
        const std::uint64_t before = s.t.Totals().stun_asks;
        frames(10, 4);
        CHECK(s.t.Totals().stun_asks == before);
    }
    CHECK(StunOpenMs("Enemy_DungeonBoss_Dodongo", 134) == 0);  // (a small hit: no opening)
    // The others keep the owner's stun as it was put in.
    for (const char* name : {"Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_PhantomGanon", "Enemy_DungeonBoss_Ganondorf"}) {
        CAPTURE(name);
        CHECK(StunOpenMs(name, 139) == 0);
        SkyGame s(name);
        s.Owner(1, 139);
        s.Run(30, 4);
        CHECK(s.verb == 139);
        CHECK(s.updates == 1);
    }
}

// fix-phantom-ganon-paintings-0153: his Disappear hides him after 37 frames; the copy's own AI asks another move (4).
TEST_CASE("native boss: fix-phantom-ganon-paintings-0153: a copy hides at the end of his ride into a painting") {
    SkyGame s;
    s.hide_updates = 38;
    std::uint64_t now = 1000;
    s.t.SetClock([&now] { return now; });
    const auto frames = [&](int n, std::int32_t own) {
        for (int i = 0; i < n; ++i) {
            now += 33;
            s.Run(1, own);
        }
    };
    s.Owner(1, 95);
    frames(10, 4);
    REQUIRE(s.seen);
    SUBCASE("the owner's next move comes a frame early: it waits for the hide") {
        s.Owner(2, 96);
        frames(36, 4);
        CHECK(s.verb == 96);
        CHECK(s.seen);
        s.Owner(3, 40);  // (with no changes before it: a resync, as after lost messages)
        frames(12, 4);
        CHECK_FALSE(s.seen);
        CHECK(s.verb == 40);
        CHECK(s.t.Totals().hides_run_on == 1);
        CHECK(s.t.Totals().stuns_run_on == 0);
        s.Owner(4, 95);  // out of the next painting: seen again
        frames(10, 4);
        CHECK(s.seen);
    }
    SUBCASE("the owner's next move comes late: the asks stop after the hide") {
        s.Owner(2, 96);
        frames(60, 4);
        CHECK_FALSE(s.seen);
        const int last = s.updates;
        CHECK(last < 50);
        frames(30, 4);
        CHECK(s.updates == last);
        s.Owner(3, 40);
        frames(2, 4);
        CHECK(s.verb == 40);
    }
    SUBCASE("a hit on the way in is not held up") {
        s.Owner(2, 96);
        frames(10, 4);
        s.Owner(3, 134);
        frames(2, 4);
        CHECK(s.verb == 134);
    }
    SUBCASE("its own AI rides in too: its own asks run the move, ours stay out") {
        const std::uint64_t asks = s.t.Totals().stun_asks;
        s.Owner(2, 96);
        frames(45, 96);
        CHECK_FALSE(s.seen);
        CHECK(s.t.Totals().stun_asks == asks);
    }
    SUBCASE("made ours on the way: nothing more is asked on") {
        s.Owner(2, 96);
        frames(5, 4);
        const std::uint64_t asks = s.t.Totals().stun_asks;
        s.t.Publish({Boss{kActor, kBsa, Role::owner, "Enemy_DungeonBoss_PhantomGanon", 1}});
        frames(10, 4);
        CHECK(s.t.Totals().stun_asks == asks);
    }
    CHECK(HidesLate("Enemy_DungeonBoss_PhantomGanon", 0, 96, ""));
    CHECK_FALSE(HidesLate("Enemy_DungeonBoss_PhantomGanon", 0, 96, "BackwardsMove"));
    CHECK_FALSE(HidesLate("Enemy_DungeonBoss_PhantomGanon", 0, 40, ""));
    CHECK_FALSE(HidesLate("Enemy_DungeonBoss_Ganondorf", 0, 96, ""));
}

TEST_CASE("native boss: fix-phantom-ganon-paintings-0153: a copy on his horse after the paintings is said once a change") {
    static constexpr std::uint64_t kTable = 0x7100000, kRider = 0x7200000;
    SkyGame s;
    const auto ride = [&s](std::int32_t state, std::int32_t mount, std::int32_t brain) {
        s.g.Write(kActor + addr::kActorComponents, &kTable, sizeof kTable);
        s.g.Write(kTable + addr::kComponentRider, &kRider, sizeof kRider);
        s.g.Write(kRider + addr::kRiderState, &state, sizeof state);
        s.g.Write(kRider + addr::kRiderMount, &mount, sizeof mount);
        s.g.Write(kBsa + addr::kBsaBrainVerb, &brain, sizeof brain);
    };
    const auto said = [&s](std::string_view what) {
        s.Run(3, 4);
        int n = 0;
        for (const std::string& line : s.t.TakeNotes()) {
            n += line.find(what) != std::string::npos ? 1 : 0;
        }
        return n;
    };
    s.Owner(1, 7);
    ride(1, 5, 2);  // he rides in the painting half: nothing to say
    CHECK(said(": ride: ") == 0);
    ride(1, 5, kSkyBrainVerb);
    CHECK(said("still SITS on his horse (mount 5") == 1);
    CHECK(said(": ride: ") == 0);
    ride(0, -1, kSkyBrainVerb);
    CHECK(said("is off his horse (mount none") == 1);
}

TEST_CASE("native boss: row 177, the node for a move its own AI never asked: the slot's, else its last") {
    constexpr std::uint64_t kSlotNode = 0x4000300;
    const std::map<std::pair<std::int32_t, std::int32_t>, OwnAsk> by_move{{{0, 8}, OwnAsk{kSlotNode, 0x77, true}}};
    const std::map<std::int32_t, OwnAsk> by_slot{{0, OwnAsk{kSlotNode, 0x77, true}}};
    BossAction a;
    a.slot = 0;
    a.verb = 8;
    REQUIRE(AskFor(by_move, by_slot, kNode, a));
    CHECK(*AskFor(by_move, by_slot, kNode, a) == OwnAsk{kSlotNode, 0x77, true});
    a.verb = 3;  // another move of the slot: its node, never another move's plug
    CHECK(*AskFor(by_move, by_slot, kNode, a) == OwnAsk{kSlotNode});
    a.slot = 1;  // a slot it never asked: its last ask
    CHECK(*AskFor(by_move, by_slot, kNode, a) == OwnAsk{kNode});
    CHECK_FALSE(AskFor({}, {}, 0, a));  // none yet
    // A plug only when the owner's action names no place (its own places come from that plug).
    a.places[0] = coop::protocol::Vec3{1.0f, 2.0f, 3.0f};
    const Request placed = RequestFromAction(a, OwnAsk{kSlotNode, 0x77, true});
    CHECK(placed[addr::kReqHasPlug] == 0);
    a.places[0].reset();
    const Request plugged = RequestFromAction(a, OwnAsk{kSlotNode, 0x77, true});
    CHECK(plugged[addr::kReqHasPlug] == 1);
    std::uint64_t node = 0;
    std::memcpy(&node, plugged.data() + addr::kReqNode, 8);
    CHECK(node == kSlotNode);
}

TEST_CASE("native boss: row 177, the action stream log says each change of kind once, with the run before") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::owner)});
    t.TakeNotes();
    for (int i = 0; i < 5; ++i) {
        t.OnActionVerb(kBsa, GameRequest(4, kNode), i == 0, false);
    }
    t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false);
    const auto notes = t.TakeNotes();
    const auto has = [&](const std::string& s) {
        return std::any_of(notes.begin(), notes.end(), [&](const std::string& n) { return n.find(s) != std::string::npos; });
    };
    CHECK(has("action stream: ours asks slot 0 verb 4 (changed 1)"));
    CHECK(has("action stream: ours asks slot 0 verb 4 (changed 0) after 1 x ours asks slot 0 verb 4 (changed 1)"));
    CHECK(has("action stream: ours asks slot 0 verb 9 (changed 1) after 4 x ours asks slot 0 verb 4 (changed 0)"));
}

TEST_CASE("native boss: row 177 review, a brain change forgets the copy's kept nodes (its action sequence's go)") {
    constexpr std::uint64_t kAppearNode = 0x4000100;  // its own AI's node that asked Appear (verb 4), then gone
    constexpr std::uint64_t kRunNode = 0x4000200;     // its last ask
    Table t;
    t.SetOn(true, true);
    t.Publish({Boss{kActor, kBsa, Role::copy, "Enemy_DungeonBoss_PhantomGanon", 2}});
    t.OnActionVerb(kBsa, GameRequest(4, kAppearNode), true, false);  // (no owner's state yet: its own runs)
    t.OnActionVerb(kBsa, GameRequest(8, kRunNode), true, false);
    BossAction a = *ActionFromRequest(GameRequest(4, 0));
    a.changed = true;
    t.Receive(kActor, BossBsa{1, 3, a, {}});  // the owner's new brain verb 3 (ours is 2), then Appear
    FakeGuest g;
    const std::int32_t verb = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &verb, 4);
    bool brain = false;
    std::optional<CoopPuppet::Call> action;
    std::optional<CoopPuppet::Call> c = t.Step(g, false, 0, kMain);
    for (int i = 0; i < 8 && c && !action; ++i) {
        if (c->function == kMain + addr::kSetBrainVerb) {
            brain = true;
            const std::int32_t set = 3;  // (the game's function writes it at once)
            g.Write(kBsa + addr::kBsaBrainVerb, &set, 4);
        } else if (c->function == kMain + addr::kRequestActionVerb) {
            action = c;
            break;
        }
        c = t.Step(g, true, c->function == kMain + addr::kSetBrainVerb ? 0 : kBlock, kMain);
        if (!c) {
            c = t.Step(g, false, 0, kMain);
        }
    }
    CHECK(brain);
    REQUIRE(action);
    // Appear's node was its old sequence's: not named any more; its last ask stands in until it asks again.
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == kRunNode);
}

namespace {

Boss Phantom(Role role, std::optional<float> y = std::nullopt, std::uint8_t owner = 2) {
    Boss b{kActor, kBsa, role, "Enemy_DungeonBoss_PhantomGanon", owner};
    b.animation = "SpearAttack_Turn";
    b.life = 7;
    if (y) {
        b.position = coop::protocol::Vec3{1.0f, *y, 2.0f};
    }
    return b;
}

} // namespace

TEST_CASE("native boss: row 178: a copy made ours mid-move starts that move over as ours, not a brain re-choice") {
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto rush = ActionFromRequest(GameRequest(9, 0));
    REQUIRE(rush);
    rush->flags = 0;  // (the owner's ask as it went on: the start-over bit is ours to add)
    Table t;
    t.SetOn(true, true);
    t.Publish({Phantom(Role::copy)});
    // Its own AI asks the rush itself (skipped, its node kept), then the owner's rush is put in.
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false));
    t.Receive(kActor, BossBsa{3, 6, rush, {}});
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kMalloc);
    c = t.Step(g, true, kBlock, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    // Its owner goes down: the server hands him to us mid-rush.
    t.Publish({Phantom(Role::owner)});
    g.bytes.erase(kBlock + addr::kReqVerb);  // (the block is written again)
    c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);  // never kSetBrainVerb: the module starts over
    CHECK(c->x[0] == kBsa);
    CHECK(c->x[1] == kBlock);
    CHECK(c->x[2] == 1);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 9);
    CHECK((g.Get<std::uint16_t>(kBlock + addr::kReqFlags) & addr::kReqStartOver) != 0);
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == kNode);  // the node its own AI names for the rush
    // Not made that frame: asked again, not lost.
    c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.Totals().owner_restarted == 1);
    CHECK(t.Totals().owner_rechosen == 0);
    CHECK_FALSE(t.Step(g, false, 0, kMain));  // once
    // Our ask goes through the wrap as any of ours: every copy starts the move over too.
    CHECK_FALSE(t.OnActionVerb(kBsa, g.Get<Request>(kBlock), true, true));
    CHECK(t.Totals().owner_action == 1);
}

TEST_CASE("native boss: row 178: a hand-over right after our hit starts the move over once, back to a copy nothing") {
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    const auto rush = ActionFromRequest(GameRequest(9, 0));
    REQUIRE(rush);
    const auto copy_in_rush = [&](Table& t) {
        t.Publish({Phantom(Role::copy)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false));
        t.Receive(kActor, BossBsa{3, 6, rush, {}});
        REQUIRE(t.Step(g, false, 0, kMain));
        REQUIRE(t.Step(g, true, kBlock, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
    };
    {
        // Made ours right after our own hit with nothing asked since the hit: as any take-over mid-rush
        // (design-boss-takeover-stuck-0153 P2; before: nothing, and his body held the old owner's rush).
        Table t;
        t.SetOn(true, true);
        copy_in_rush(t);
        for (std::uint64_t i = 0; i <= 60; ++i) {
            CHECK_FALSE(t.Step(g, false, 0, kMain));  // (his own ask of before the hit is no reaction to it)
        }
        t.NoteOwnHit(kActor);
        t.Publish({Phantom(Role::owner)});
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kRequestActionVerb);
        CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 9);
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.Totals().owner_restarted == 1);
        CHECK_FALSE(t.Step(g, false, 0, kMain));  // once
    }
    {
        // Made ours, then a copy again before the call was made: nothing asked as a copy's.
        Table t;
        t.SetOn(true, true);
        copy_in_rush(t);
        t.Publish({Phantom(Role::owner)});
        t.Publish({Phantom(Role::copy, std::nullopt, 3)});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK(t.Totals().owner_restarted == 0);
    }
    {
        // Actions off (brain only): no move to start over, its AI chooses again as before.
        Table t;
        t.SetOn(true, false);
        t.Publish({Phantom(Role::copy)});
        t.Receive(kActor, BossBsa{3, 6, rush, {}});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        t.Publish({Phantom(Role::owner)});
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
    }
}

TEST_CASE("native boss: a boss resumed between moves gets the play its own AI waits on back (Volvagia in her hole)") {
    // Lane NEXT2-218: Volvagia's own AI had asked 'Appear' as a copy (refused by the copy gate) while the owner's body
    // was still in 'InGroundWait'. Made ours there she never came out: nothing played 'Appear' again.
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    const auto move = [](std::int32_t verb) {
        auto a = ActionFromRequest(GameRequest(verb, 0));
        REQUIRE(a);
        a->flags = 0;
        return a;
    };
    const auto boss = [](Role role, bool attacking) {
        Boss b = Phantom(role);
        b.attacking = attacking;
        b.animation = "InGroundWait";
        return b;
    };
    const auto copy_in = [&](Table& t) {
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({boss(Role::copy, false)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
        t.Receive(kActor, BossBsa{3, 6, move(7), {}});
        REQUIRE(t.Step(g, false, 0, kMain));
        REQUIRE(t.Step(g, true, kBlock, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        t.NoteRefusedPlay(kActor, "Appear");
    };
    {
        Table t;
        copy_in(t);
        t.NoteRefusedPlay(kActor + 8, "Other");  // (not in the table)
        t.Publish({boss(Role::owner, false)});
        const auto plays = t.TakeStartPlays();
        REQUIRE(plays.size() == 1);
        CHECK(plays[0].actor == kActor);
        CHECK(plays[0].command == "Appear");
        CHECK(plays[0].slot == 0);
        CHECK(t.Totals().refused_plays_given == 1);
        t.Publish({boss(Role::owner, false)});
        CHECK(t.TakeStartPlays().empty());  // (once)
    }
    {
        // The session ends there: the same.
        Table t;
        copy_in(t);
        t.EndSession();
        const auto plays = t.TakeStartPlays();
        REQUIRE(plays.size() == 1);
        CHECK(plays[0].command == "Appear");
    }
    {
        // Each AS slot's last refused play (the gate refuses a boss copy's every slot).
        Table t;
        copy_in(t);
        t.NoteRefusedPlay(kActor, "Hand_Open", 2);
        t.NoteRefusedPlay(kActor, "Hand_Close", 2);
        t.Publish({boss(Role::owner, false)});
        const auto plays = t.TakeStartPlays();
        REQUIRE(plays.size() == 2);
        CHECK(plays[0].command == "Appear");
        CHECK(plays[1].command == "Hand_Close");
        CHECK(plays[1].slot == 2);
    }
    {
        // Mid-attack its move starts over as ours: no play over it (row 178, Phantom Ganon's fall).
        Table t;
        copy_in(t);
        t.Publish({boss(Role::owner, true)});
        CHECK(t.TakeStartPlays().empty());
    }
    {
        // The owner's next move was put in since: the old move's play is over.
        Table t;
        copy_in(t);
        CHECK(t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false));
        t.Receive(kActor, BossBsa{4, 6, move(9), {}});
        REQUIRE(t.Step(g, false, 0, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        t.Publish({boss(Role::owner, false)});
        CHECK(t.TakeStartPlays().empty());
    }
}

TEST_CASE("fix-pr-511-handover-r2-0152: a covered play, a late read ask, and the stuck watch play it, never an older move's") {
    FakeGuest g;
    const std::int32_t brain = 12;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    const auto move = [](std::int32_t verb) {
        auto a = ActionFromRequest(GameRequest(verb, 0));
        REQUIRE(a);
        a->flags = 0;
        return a;
    };
    const auto boss = [](Role role, const char* animation = "InGroundWait") {
        Boss b = Phantom(role);
        b.name = "Enemy_DungeonBoss_Volvagia";
        b.attacking = false;
        b.animation = animation;
        b.position = coop::protocol::Vec3{1.0f, 2.0f, 3.0f};
        b.life = 60;
        return b;
    };
    const auto put = [&](Table& t, std::uint32_t seq, std::int32_t verb) {
        t.Receive(kActor, BossBsa{seq, 12, move(verb), {}});
        for (int i = 0; i < 4; ++i) {
            if (auto c = t.Step(g, false, 0, kMain)) {
                (void)t.Step(g, true, kBlock, kMain);
                (void)t.Step(g, true, 0, kMain);
            }
        }
    };
    const auto copy_in = [&](Table& t, const char* before = "InGroundWait") {
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({boss(Role::copy, before)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(95, kNode), true, false));  // (no owner's state yet: it runs)
        put(t, 3, 95);
    };
    {
        // The second player leaves too (A 34303-36598): her AI played 'Appear' itself, the owner's went over it.
        Table t;
        copy_in(t);
        t.NoteCoveredPlay(kActor, "Appear");
        t.NoteCoveredPlay(kActor + 8, "Other");  // (not in the table)
        t.Publish({boss(Role::owner)});
        const auto plays = t.TakeStartPlays();
        REQUIRE(plays.size() == 1);
        CHECK(plays[0].command == "Appear");
        CHECK(plays[0].given_back);
        CHECK(plays[0].over.empty());
    }
    {
        // Covered before the same move was put in: her module goes on, the play stays known.
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({boss(Role::copy)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(95, kNode), true, false));
        t.NoteCoveredPlay(kActor, "Appear");
        put(t, 3, 95);
        t.Publish({boss(Role::owner)});
        CHECK(t.TakeStartPlays().size() == 1);
    }
    {
        // What was left on the body from the move before the put one is over.
        Table t;
        copy_in(t, "Dive");
        t.Publish({boss(Role::copy, "Dive")});
        CHECK(t.OnActionVerb(kBsa, GameRequest(96, kNode), true, false));
        put(t, 4, 96);
        t.NoteCoveredPlay(kActor, "Dive");
        t.NoteCoveredPlay(kActor, "Breath", 2);
        t.Publish({boss(Role::owner)});
        CHECK(t.TakeStartPlays().empty());
    }
    {
        // Her body is a step ahead of her AI (A 54318-54374): the owner's 'InGroundWait' was shown, 'Appear' runs.
        // Nothing is played over it. Another slot's is its own; a play shown in the move before counts no more.
        Table t;
        copy_in(t);
        t.NoteShownPlay(kActor, "InGroundWait");
        t.NoteShownPlay(kActor, "InGroundWait");
        t.NoteShownPlay(kActor, "Appear");
        t.NoteRefusedPlay(kActor, "InGroundWait");
        t.NoteRefusedPlay(kActor, "Appear", 2);
        t.Publish({boss(Role::owner, "Appear")});
        const auto plays = t.TakeStartPlays();
        REQUIRE(plays.size() == 1);
        CHECK(plays[0].slot == 2);
        Table u;
        copy_in(u);
        u.NoteShownPlay(kActor, "Appear");
        CHECK(u.OnActionVerb(kBsa, GameRequest(96, kNode), true, false));
        put(u, 4, 96);
        u.NoteRefusedPlay(kActor, "Appear");
        u.Publish({boss(Role::owner)});
        CHECK(u.TakeStartPlays().size() == 1);
    }
    {
        // Refused before the lift, read after she became ours: given back in the next frame. Much later: none.
        Table t;
        copy_in(t);
        t.Publish({boss(Role::owner)});
        CHECK(t.TakeStartPlays().empty());
        t.NoteRefusedPlay(kActor, "Appear");
        const auto plays = t.TakeStartPlays();
        REQUIRE(plays.size() == 1);
        CHECK(plays[0].given_back);
        for (std::uint64_t i = 0; i <= Table::kReleasedSteps; ++i) {
            (void)t.Step(g, false, 0, kMain);
        }
        t.NoteRefusedPlay(kActor, "Appear");
        CHECK(t.TakeStartPlays().empty());
    }
    for (const bool shown : {false, true}) {
        // Still down 3 s later: the play that never showed goes first, once, over that animation only; then the
        // re-choice. A body that showed it is not played over again.
        CAPTURE(shown);
        Table t;
        copy_in(t);
        t.NoteRefusedPlay(kActor, "Appear");
        t.Publish({boss(Role::owner)});
        CHECK(t.TakeStartPlays().size() == 1);
        (void)t.TakeNotes();
        if (shown) {
            t.Publish({boss(Role::owner, "Appear")});
        }
        std::vector<Table::StartPlay> plays;
        bool brain_set = false;
        const auto run = [&](std::uint64_t frames) {
            for (std::uint64_t i = 0; i < frames; ++i) {
                t.Publish({boss(Role::owner)});
                for (auto& p : t.TakeStartPlays()) {
                    plays.push_back(p);
                }
                if (const auto c = t.Step(g, false, 0, kMain)) {
                    brain_set = brain_set || c->function == kMain + addr::kSetBrainVerb;
                    (void)t.Step(g, true, 0, kMain);
                }
            }
        };
        run(Table::kTakeoverStillSteps + 4);
        CHECK(plays.size() == (shown ? 0u : 1u));
        if (!shown) {
            CHECK(plays[0].command == "Appear");
            CHECK(plays[0].over == "InGroundWait");
            CHECK_FALSE(plays[0].given_back);
            CHECK_FALSE(brain_set);
            run(Table::kTakeoverStillSteps + 4);
            CHECK(plays.size() == 1);
            CHECK(brain_set);
        }
    }
}

TEST_CASE("fix-pr-511-handover-r3-0152: made ours in the wait its old owner's brain went to, a boss fights on") {
    // jv-2304 B 21994-23054 (A 33318-33929 the same, the other way round): the owner's Link is put outside while she is
    // down. Her brain leaves its fight (12) for its wait (1), she comes up into 'Wait' (verb 40), then she is ours. Our
    // Link is in her slot 0 already, so her wait never ends, and set again (10 s, 18 s) it started nothing.
    FakeGuest g;
    std::int32_t brain = 12;
    const auto set_brain = [&](std::int32_t verb) {
        brain = verb;
        g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    };
    const auto move = [](std::int32_t verb) {
        auto a = ActionFromRequest(GameRequest(verb, 0));
        REQUIRE(a);
        a->flags = 0;
        return a;
    };
    std::string name;
    const auto boss = [&](Role role, const char* animation) {
        Boss b = Phantom(role);
        b.name = name;
        b.attacking = false;
        b.animation = animation;
        b.position = coop::protocol::Vec3{1.0f, 2.0f, 3.0f};
        b.life = 60;
        return b;
    };
    // The brain verbs our caller sets, made in the game as they are asked.
    std::vector<std::int32_t> set;
    const auto step = [&](Table& t) {
        auto c = t.Step(g, false, 0, kMain);
        for (int i = 0; c && i < 4; ++i) {
            std::uint64_t result = 0;
            if (c->function == kMain + addr::kSetBrainVerb) {
                set.push_back(static_cast<std::int32_t>(c->x[1]));
                set_brain(set.back());
            } else if (c->function == kMain + addr::kMalloc) {
                result = kBlock;
            }
            c = t.Step(g, true, result, kMain);
        }
    };
    const auto put = [&](Table& t, std::uint32_t seq, std::int32_t owner_brain, std::int32_t verb) {
        t.Receive(kActor, BossBsa{seq, owner_brain, move(verb), {}});
        for (int i = 0; i < 4; ++i) {
            step(t);
        }
    };
    const auto start = [&](Table& t) {
        set_brain(12);
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({boss(Role::copy, "InGroundWait")});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(95, kNode), true, false));
        put(t, 3, 12, 95);
    };
    // The owner's Link leaves: its wait comes; her own AI asks that move too and its 'Appear' was refused.
    const auto old_owner_leaves = [&](Table& t) {
        t.NoteRefusedPlay(kActor, "Appear");
        t.Publish({boss(Role::copy, "Appear")});
        put(t, 4, 1, 40);
        REQUIRE(brain == 1);
        CHECK(t.OnActionVerb(kBsa, GameRequest(40, kNode), true, false));  // (in that wait: the plan would be 'resume')
        t.Publish({boss(Role::copy, "Wait")});
        t.NoteRefusedPlay(kActor, "Appear");
        set.clear();
        (void)t.TakeStartPlays();
        (void)t.TakeNotes();
    };
    for (const char* who : {"Enemy_DungeonBoss_Volvagia", "Enemy_DungeonBoss_Dodongo", "Enemy_DungeonBoss_Morpha",
                            "Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_LeftHand", "Enemy_DeadHand",
                            "Enemy_MiddleBoss_GerudoThief_02"}) {
        for (const bool asked : {false, true}) {
            // Whether or not her own brain had asked its fight as a copy (skipped, answered as taken: never again).
            CAPTURE(who);
            CAPTURE(asked);
            name = who;
            Table t;
            start(t);
            old_owner_leaves(t);
            if (asked) {
                CHECK(t.OnBrainVerb(kBsa, 12, false, false));
            }
            t.Publish({boss(Role::owner, "Wait")});
            CHECK(t.TakeStartPlays().empty());  // (her fight plays its own)
            for (int i = 0; i < 10; ++i) {
                step(t);
                t.Publish({boss(Role::owner, "Wait")});
            }
            CHECK(set == std::vector<std::int32_t>{12});  // (once)
            CHECK(t.Totals().made_ours_lost_fight == 1);
            CHECK(t.Totals().fight_put_back == 1);
        }
    }
    {
        // The session ends in that wait: the same.
        name = "Enemy_DungeonBoss_Volvagia";
        Table t;
        start(t);
        old_owner_leaves(t);
        t.EndSession();
        CHECK(t.TakeStartPlays().empty());
        step(t);
        CHECK(set == std::vector<std::int32_t>{12});
    }
    {
        // Before the owner's wait comes ('InGroundWait', brain 12): r2's way, the refused play is given back.
        Table t;
        start(t);
        t.NoteRefusedPlay(kActor, "Appear");
        set.clear();
        (void)t.TakeStartPlays();
        t.Publish({boss(Role::owner, "InGroundWait")});
        CHECK(t.TakeStartPlays().size() == 1);
        step(t);
        CHECK(set.empty());
    }
    {
        // Resumed in her fight, then her own brain falls into its wait: the stuck watch sets the fight, not that wait.
        Table t;
        start(t);
        t.Publish({boss(Role::owner, "Wait")});
        step(t);
        set_brain(1);
        set.clear();
        for (std::uint64_t i = 0; i < Table::kTakeoverStillSteps + 4; ++i) {
            t.Publish({boss(Role::owner, "Wait")});
            step(t);
        }
        CHECK(set == std::vector<std::int32_t>{12});
    }
    {
        // A copy that never saw her fight (joined in that wait) is only freed by the watch, not at the hand-over.
        Table t;
        set_brain(1);
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({boss(Role::copy, "Wait")});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(40, kNode), true, false));
        put(t, 3, 1, 40);
        set.clear();
        t.Publish({boss(Role::owner, "Wait")});
        step(t);
        CHECK(set.empty());
        CHECK(t.Totals().made_ours_lost_fight == 0);
        for (std::uint64_t i = 0; i < Table::kTakeoverStillSteps + 4; ++i) {
            t.Publish({boss(Role::owner, "Wait")});
            step(t);
        }
        CHECK(set == std::vector<std::int32_t>{12});
    }
    {
        // Gohma's brain has no such wait: as before.
        name = "Enemy_DungeonBoss_Gohma";
        Table t;
        start(t);
        old_owner_leaves(t);
        t.Publish({boss(Role::owner, "Wait")});
        step(t);
        CHECK(std::find(set.begin(), set.end(), 12) == set.end());
        CHECK(t.Totals().made_ours_lost_fight == 0);
    }
    static_assert(CoopBossNative::FightBrainOf("Enemy_DungeonBoss_Ganondorf") == 14);
    static_assert(!CoopBossNative::FightBrainOf("Enemy_DungeonBoss_Barinade"));
}

TEST_CASE("fix-flare-lizalfos-takeover-wait-0152: a mid-boss made ours in its wait: woken if it found a player, else left") {
    namespace A = CoopBossWatch::aim_addr;
    constexpr std::uint64_t kTable = 0x7100000, kTarget = 0x7200000, kRecord = 0x7300000, kLink = 0x7400000;
    struct Run {
        std::vector<std::int32_t> set = {};
        std::uint64_t stuck = 0, wakes = 0, lost = 0;
    };
    // `owner_was`: the old owner's brain before its wait; `ask`: what the copy's own brain asked there (0: nothing).
    const auto run = [&](const char* name, std::int32_t owner_was, std::int32_t wait, std::int32_t ask, bool in_slot,
                         std::uint64_t steps) {
        FakeGuest g;
        const auto write = [&g](std::uint64_t at, const auto& v) { g.Write(at, &v, sizeof v); };
        const std::uint32_t generation = 5;
        write(kActor + A::kActorComponents, kTable);
        write(kTable + A::kComponentTarget, kTarget);
        write(kTarget + A::kSlots + A::kSlotKind, std::uint8_t{2});
        write(kTarget + A::kSlots + A::kSlotAffiliation, std::uint8_t{3});
        write(kTarget + A::kSlots + A::kSlotLinkRecord, in_slot ? kRecord : std::uint64_t{0});
        write(kTarget + A::kSlots + A::kSlotLinkGeneration, generation);
        write(kRecord + A::kRecordGeneration, generation);
        write(kRecord + A::kRecordActor, kLink);
        write(kBsa + addr::kBsaBrainVerb, wait);
        Run r;
        const auto step = [&](Table& t) {
            auto c = t.Step(g, false, 0, kMain);
            for (int i = 0; c && i < 4; ++i) {
                std::uint64_t result = 0;
                if (c->function == kMain + addr::kSetBrainVerb) {
                    r.set.push_back(static_cast<std::int32_t>(c->x[1]));
                    write(kBsa + addr::kBsaBrainVerb, r.set.back());
                } else if (c->function == kMain + addr::kMalloc) {
                    result = kBlock;
                }
                c = t.Step(g, true, result, kMain);
            }
        };
        const auto boss = [&](Role role) {
            Boss b = Phantom(role);
            b.name = name;
            b.attacking = false;
            b.animation = "Wait";
            b.position = coop::protocol::Vec3{1.0f, 2.0f, 3.0f};
            b.life = 60;
            return b;
        };
        const auto move = [] {
            auto a = ActionFromRequest(GameRequest(40, 0));
            REQUIRE(a);
            a->flags = 0;
            return a;
        };
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({boss(Role::copy)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(40, kNode), true, false));
        std::uint32_t seq = 3;
        for (const std::int32_t brain : {owner_was, wait}) {
            t.Receive(kActor, BossBsa{seq++, brain, move(), {}});
            for (int i = 0; i < 4; ++i) {
                step(t);
            }
        }
        if (ask != 0) {
            CHECK(t.OnBrainVerb(kBsa, ask, false, false, wait));  // (skipped)
        }
        r.set.clear();
        for (std::uint64_t i = 0; i < steps; ++i) {
            t.Publish({boss(Role::owner)});
            step(t);
        }
        r.stuck = t.Totals().takeover_stuck;
        r.wakes = t.Totals().old_target_wakes;
        r.lost = t.Totals().made_ours_lost_fight;
        return r;
    };
    using Set = std::vector<std::int32_t>;
    struct Kind {
        const char* name;
        std::int32_t wait, fight;
    };
    for (const Kind& k : {Kind{"Enemy_MiddleBoss_FlareDancer", 1, 12}, Kind{"Enemy_MiddleBoss_Lizalfos", 1, 56},
                          Kind{"Enemy_MiddleBoss_Lizalfos", 18, 56}, Kind{"Enemy_DeadHand", 18, 12},
                          Kind{"Enemy_MiddleBoss_GerudoThief", 18, 12}, Kind{"Enemy_MiddleBoss_BigOcto", 1, 12}}) {
        CAPTURE(k.name);
        CAPTURE(k.wait);
        // Its own search as a copy found our Link: that ask, skipped, is made at the hand-over.
        const Run asked = run(k.name, k.wait, k.wait, k.fight, true, 10);
        CHECK(asked.set == Set{k.fight});
        CHECK(asked.lost == 1);
        // Nobody came near yet (the reports' Flare Dancer: 'Wait', owner 1, brain ?): it waits on, nothing restarted.
        const Run early = run(k.name, k.wait, k.wait, 0, false, Table::kTakeoverWatchSteps + 60);
        CHECK(early.set.empty());
        CHECK(early.stuck == 0);
        CHECK(early.wakes == 0);
        // It holds a player with no ask seen (found in our event): woken after 3 s, once.
        const Run held = run(k.name, k.wait, k.wait, 0, true, kOldTargetSteps + 20);
        CHECK(held.set == Set{k.fight});
        CHECK(held.wakes == 1);
        CHECK(held.stuck == 0);
    }
    // A Lizalfos whose fight was lost while it was the waiting half (20).
    CHECK(run("Enemy_MiddleBoss_Lizalfos", kBrainStandby, 1, 0, true, 10).set == Set{56});
    // Not theirs: Meg goes by her own rules, a dungeon boss rests nowhere in 18.
    CHECK_FALSE(WaitsForTarget("Enemy_MiddleBoss_Poe_Meg", 1));
    CHECK_FALSE(WaitsForTarget("Enemy_DungeonBoss_Volvagia", kBrainWander));
}

TEST_CASE("fix-flare-lizalfos-takeover-wait-0152: a Lizalfos standing by for its fighting partner is not stuck after 3 s") {
    constexpr std::uint64_t kActor2 = 0x7500000, kBsa2 = 0x7600000;
    const auto stuck_after = [&](std::int32_t brain, std::int32_t partner, std::int32_t partner_life, std::uint64_t steps) {
        FakeGuest g;
        g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
        g.Write(kBsa2 + addr::kBsaBrainVerb, &partner, 4);
        const auto pair = [&](Role role) {
            Boss b = Phantom(role);
            b.name = "Enemy_MiddleBoss_Lizalfos";
            b.attacking = false;
            b.animation = "Provoke";
            b.position = coop::protocol::Vec3{1.0f, 2.0f, 3.0f};
            b.life = 60;
            Boss p = b;
            p.actor = kActor2;
            p.bsa = kBsa2;
            p.animation = "Run";
            p.life = partner_life;
            return std::vector<Boss>{b, p};
        };
        Table t;
        t.SetOn(true, true);
        t.Publish(pair(Role::copy));
        (void)t.Step(g, false, 0, kMain);
        for (std::uint64_t i = 0; i < steps; ++i) {
            auto bosses = pair(Role::owner);
            bosses[1].position = coop::protocol::Vec3{static_cast<float>(i), 2.0f, 3.0f};
            t.Publish(bosses);
            auto c = t.Step(g, false, 0, kMain);
            for (int n = 0; c && n < 4; ++n) {
                c = t.Step(g, true, 0, kMain);
            }
        }
        return t.Totals().takeover_stuck;
    };
    const std::uint64_t soon = Table::kTakeoverStillSteps + 20, late = Table::kTakeoverEnteredSteps + 20;
    CHECK(stuck_after(kBrainStandby, 12, 60, soon) == 0);
    CHECK(stuck_after(kBrainStandby, 12, 60, late) == 1);  // a real hang is still freed
    CHECK(stuck_after(kBrainInaccessible, 12, 60, soon) == 0);
    CHECK(stuck_after(kBrainStandby, 12, 0, soon) == 1);  // its partner is dead: nobody calls it
    CHECK(stuck_after(kBrainStandby, kBrainStandby, 60, soon) == 1);
    CHECK(stuck_after(12, 12, 60, soon) == 1);
}

TEST_CASE("native boss: row 178: a boss on the brain path gets no issue-157 animation replay, a plain enemy does") {
    Table t;
    t.Publish({Phantom(Role::copy)});
    CHECK_FALSE(t.RunsOwnMoveWhenOurs(kActor));  // (brain path off: the Mover's old way)
    t.SetOn(true, true);
    t.Publish({Phantom(Role::copy)});
    CHECK(t.RunsOwnMoveWhenOurs(kActor));
    CHECK_FALSE(t.RunsOwnMoveWhenOurs(kActor + 8));  // (not on the path)
    Boss baba{kActor, kBsa, Role::copy, "Enemy_DekuBaba", 2};
    baba.plain = true;
    t.Publish({baba});
    CHECK_FALSE(t.RunsOwnMoveWhenOurs(kActor));
}

TEST_CASE("native boss: row 178: every boss keeps our Link as a replayed hit's attacker, a plain enemy does not") {
    Table t;
    CHECK_FALSE(t.KeepsLinkAsAttacker(kActor));  // (not in the table)
    t.Publish({Phantom(Role::owner)});
    CHECK(t.KeepsLinkAsAttacker(kActor));  // (brain path off too)
    t.SetOn(true, true);
    t.Publish({Phantom(Role::owner)});
    CHECK(t.KeepsLinkAsAttacker(kActor));
    CHECK_FALSE(t.KeepsLinkAsAttacker(kActor + 8));
    Boss baba{kActor, kBsa, Role::owner, "Enemy_DekuBaba", 2};
    baba.plain = true;
    t.Publish({baba});
    CHECK_FALSE(t.KeepsLinkAsAttacker(kActor));
}

TEST_CASE("native boss: row 178: the game's own no-hit state (invincible or every body no-hit) refuses a hit") {
    using CoopBossNative::HitGuard;
    HitGuard g;
    CHECK_FALSE(g.TakesNoHit());  // (unread: nothing known)
    g.read = true;
    CHECK_FALSE(g.TakesNoHit());
    g.invincible_names = 1;  // ExecuteInvincible's name list
    CHECK(g.TakesNoHit());
    g.life_flags = 0x40;  // its damage step lets a hit through then
    CHECK_FALSE(g.TakesNoHit());
    g.life_flags = 0x3f;
    CHECK(g.TakesNoHit());
    g = {};
    g.read = true;
    g.invincible_other = 2;
    CHECK(g.TakesNoHit());
    g.invincible_other = 0;
    g.bodies = 3;
    g.no_hit_bodies = 2;  // one body still takes a hit
    CHECK_FALSE(g.TakesNoHit());
    g.no_hit_bodies = 3;  // OneshotChangeForceNoHitMode on all of them
    CHECK(g.TakesNoHit());
    g.read = false;
    CHECK_FALSE(g.TakesNoHit());
}

TEST_CASE("native boss: fix-boss-copy-nonleader-0151: component 38 says an invincibility apart from no contact") {
    using CoopBossNative::HitGuard;
    namespace og = coop::protocol::object_guard;
    HitGuard g;
    CHECK(g.GuardBits() == 0);  // (unread)
    g.read = true;
    g.bodies = 54;
    CHECK(g.GuardBits() == 0);
    g.invincible_names = 1;  // a sister in her invincible flight: refuses the life, keeps contact
    CHECK(g.TakesNoHit());
    CHECK_FALSE(g.NoContact());
    CHECK(g.GuardBits() == og::takes_no_hit);
    g.invincible_names = 0;
    g.no_hit_bodies = 53;
    CHECK(g.GuardBits() == 0);
    g.no_hit_bodies = 54;  // OneshotChangeForceNoHitMode on every body: no contact
    CHECK(g.NoContact());
    CHECK(g.GuardBits() == (og::takes_no_hit | og::bodies_no_hit));
}

TEST_CASE("native boss: row 178: a boss of ours whose game takes no hit now is out of reach of another's hit") {
    HitGuard refused;
    refused.read = true;
    refused.invincible_names = 1;
    const HitGuard takes{true};
    Table t;
    t.SetOn(true, true);
    CHECK_FALSE(t.OutOfReach(kActor, refused));  // (not in the table)
    CHECK_FALSE(t.OurBossMove(kActor));
    Boss riding = Phantom(Role::owner);
    riding.animation = "Run";
    t.Publish({riding});
    CHECK(t.OutOfReach(kActor, refused));
    CHECK_FALSE(t.OutOfReach(kActor, takes));  // the move's name alone says nothing: its game does
    CHECK_FALSE(t.OutOfReach(kActor + 8, refused));
    REQUIRE(t.OurBossMove(kActor));
    CHECK(*t.OurBossMove(kActor) == "Run");
    for (const char* other : {"Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_Dodongo", "Enemy_DungeonBoss_Ganondorf"}) {
        Boss b{kActor, kBsa, Role::owner, other, 2};
        t.Publish({b});
        CHECK(t.OutOfReach(kActor, refused));  // every boss of the table, no move list
        CHECK_FALSE(t.OutOfReach(kActor, takes));
    }
    Boss copy = Phantom(Role::copy);
    t.Publish({copy});
    CHECK_FALSE(t.OutOfReach(kActor, refused));  // a copy's hits go to its owner, who judges them
    CHECK_FALSE(t.OurBossMove(kActor));
    Boss baba{kActor, kBsa, Role::owner, "Enemy_DekuBaba", 2};
    baba.plain = true;
    t.Publish({baba});
    CHECK_FALSE(t.OutOfReach(kActor, refused));  // a plain enemy: as before
    t.Publish({riding});
    t.SetDying({"Enemy_DungeonBoss_PhantomGanon"});
    t.Publish({riding});
    CHECK_FALSE(t.OutOfReach(kActor, refused));  // his death: as before
}

TEST_CASE("native boss: row 178: Phantom Ganon and Ganondorf fight the Player only, the puppets are unseen while here") {
    CHECK(Table::FightsPlayerOnly("Enemy_DungeonBoss_PhantomGanon"));
    CHECK(Table::FightsPlayerOnly("Enemy_DungeonBoss_Ganondorf"));
    for (const char* other : {"Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_Dodongo", "Enemy_DungeonBoss_Barinade",
                              "Enemy_DungeonBoss_Volvagia", "Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_BongoBongo",
                              "Enemy_DungeonBoss_Twinrova", "Enemy_DungeonBoss_Ganon", "Enemy_DekuBaba"}) {
        CHECK_FALSE(Table::FightsPlayerOnly(other));
    }
    Table t;
    CHECK_FALSE(t.PlayerOnlyBoss());  // (no boss)
    t.Publish({Phantom(Role::copy)});
    REQUIRE(t.PlayerOnlyBoss());  // a copy too: its game's perception picks a target as well
    CHECK(*t.PlayerOnlyBoss() == "Enemy_DungeonBoss_PhantomGanon");
    t.SetDying({"Enemy_DungeonBoss_PhantomGanon"});
    CHECK_FALSE(t.PlayerOnlyBoss());  // his death: the puppets are seen again
    t.SetDying({});
    t.Publish({Boss{kActor, kBsa, Role::owner, "Enemy_DungeonBoss_Gohma", 2}});
    CHECK_FALSE(t.PlayerOnlyBoss());  // Gohma still turns to the nearer player (issue 150)
    t.Publish({});
    CHECK_FALSE(t.PlayerOnlyBoss());  // he left our walk (another scene)
}

TEST_CASE("native boss: row 178: our boss fallen far below its fight start chooses again, once per fall") {
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Phantom(Role::owner, 10.0f)});
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    // A dive within its room: nothing.
    t.Publish({Phantom(Role::owner, 10.0f - Table::kFallBelowStart + 1.0f)});
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    // Out of its room: its brain verb set again through the game's own function.
    t.Publish({Phantom(Role::owner, -40.0f)});
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[1] == 6);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.Totals().owner_fell == 1);
    // Still falling: once per fall.
    t.Publish({Phantom(Role::owner, -400.0f)});
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.Totals().owner_fell == 1);
    // Back up, fallen again: again, up to kMaxFallRechoices; then left.
    for (int i = 1; i < Table::kMaxFallRechoices; ++i) {
        t.Publish({Phantom(Role::owner, 10.0f)});
        t.Publish({Phantom(Role::owner, -40.0f)});
        REQUIRE(t.Step(g, false, 0, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
    }
    t.Publish({Phantom(Role::owner, 10.0f)});
    t.Publish({Phantom(Role::owner, -40.0f)});
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.Totals().owner_rechosen == static_cast<std::uint64_t>(Table::kMaxFallRechoices));
    {
        // A copy below (the owner's place): its owner's game guards it.
        Table c2;
        c2.SetOn(true, true);
        c2.Publish({Phantom(Role::copy, 10.0f)});
        c2.Publish({Phantom(Role::copy, -400.0f)});
        CHECK(c2.Totals().owner_fell == 0);
    }
    {
        // No place read (solo walk without one): nothing.
        Table s;
        s.SetOn(true, true);
        s.Publish({Phantom(Role::owner)});
        s.Publish({Phantom(Role::owner)});
        CHECK_FALSE(s.Step(g, false, 0, kMain));
        CHECK(s.Totals().owner_fell == 0);
    }
}

TEST_CASE("native boss: row 287: the fall guard counts falls in a row, a calm stretch guards it anew") {
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Phantom(Role::owner, 10.0f)});
    for (int i = 0; i < Table::kMaxFallRechoices; ++i) {
        t.Publish({Phantom(Role::owner, 10.0f)});
        t.Publish({Phantom(Role::owner, -40.0f)});
        REQUIRE(t.Step(g, false, 0, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.TakeReturns().size() == 1);
    }
    // The next fall in a row: left.
    t.Publish({Phantom(Role::owner, 10.0f)});
    t.Publish({Phantom(Role::owner, -40.0f)});
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.TakeReturns().empty());
    // In its room one walk short of the calm stretch, then a fall: still left (and the stretch starts over).
    for (int i = 0; i < Table::kFallCalmWalks - 1; ++i) {
        t.Publish({Phantom(Role::owner, 10.0f)});
    }
    t.Publish({Phantom(Role::owner, -40.0f)});
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.TakeReturns().empty());
    // A whole calm stretch: the next fall is put back and chosen again as the first was.
    for (int i = 0; i < Table::kFallCalmWalks; ++i) {
        t.Publish({Phantom(Role::owner, 10.0f)});
    }
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    t.Publish({Phantom(Role::owner, -40.0f)});
    REQUIRE(t.Step(g, false, 0, kMain));
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.TakeReturns().size() == 1);
    CHECK(t.Totals().owner_rechosen == static_cast<std::uint64_t>(Table::kMaxFallRechoices) + 1);
}

TEST_CASE("native boss: row 178: our fallen boss is also put back at its fight start, each fall") {
    // The Forest playtest: Phantom Ganon fell ~3 km; a new AI choice alone does not bring a falling body back up.
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Phantom(Role::owner, 10.0f)});
    CHECK(t.TakeReturns().empty());
    t.Publish({Phantom(Role::owner, 10.0f - Table::kFallBelowStart + 1.0f)});  // a dive within its room
    CHECK(t.TakeReturns().empty());
    t.Publish({Phantom(Role::owner, -40.0f)});
    auto back = t.TakeReturns();
    REQUIRE(back.size() == 1);
    CHECK(back[0].first == kActor);
    CHECK(back[0].second == coop::protocol::Vec3{1.0f, 10.0f, 2.0f});  // its first seen place
    CHECK(t.TakeReturns().empty());  // taken once
    t.Publish({Phantom(Role::owner, -400.0f)});  // still below: once per fall
    CHECK(t.TakeReturns().empty());
    bool said = false;
    for (const auto& n : t.TakeNotes()) {
        said = said || n.find("put back at its fight start, its AI chooses again") != std::string::npos;
    }
    CHECK(said);
    // Made ours by a hand-over (a down): the start is where our copy was first seen, in the room.
    Table h;
    h.SetOn(true, true);
    h.Publish({Phantom(Role::copy, 12.0f)});
    h.Publish({Phantom(Role::owner, -3000.0f, 1)});
    back = h.TakeReturns();
    REQUIRE(back.size() == 1);
    CHECK(back[0].second[1] == doctest::Approx(12.0f));
    // A copy below is its owner's to guard: nothing put back here.
    Table c;
    c.SetOn(true, true);
    c.Publish({Phantom(Role::copy, 10.0f)});
    c.Publish({Phantom(Role::copy, -400.0f)});
    CHECK(c.TakeReturns().empty());
}

TEST_CASE("native boss (row 190): the game's answer to an owner's move is counted and said, 3 named as a busy slot") {
    // main+0xc08f0 answers 3 when the slot already took a request since the BSA's last update (one per slot a
    // frame) and 2 when the slot has no record; both were counted as applied, unseen.
    for (const std::uint64_t answer : {addr::kActionTaken, addr::kActionSlotBusy, addr::kActionNoSlot}) {
        Table t;
        t.SetOn(true, true);
        t.Publish({Gohma(Role::copy)});
        BossAction a = *ActionFromRequest(GameRequest(11, 0xdead));
        t.Receive(kActor, BossBsa{1, 2, a, {}});
        FakeGuest g;
        const std::int32_t verb = 2;
        g.Write(kBsa + addr::kBsaBrainVerb, &verb, 4);
        CHECK(t.OnActionVerb(kBsa, GameRequest(12, kNode), true, false));
        auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        c = t.Step(g, true, kBlock, kMain);
        REQUIRE(c);
        REQUIRE(c->function == kMain + addr::kRequestActionVerb);
        t.TakeNotes();
        CHECK_FALSE(t.Step(g, true, answer, kMain));
        const Counts n = t.Totals();
        // A refusal is not asked again; a busy slot (none of ours taken this frame) is, next frame (row 211).
        CHECK(n.action_applied == (answer == addr::kActionSlotBusy ? 0u : 1u));
        CHECK(n.action_busy_again == (answer == addr::kActionSlotBusy ? 1u : 0u));
        CHECK(n.action_slot_busy == (answer == addr::kActionSlotBusy ? 1u : 0u));
        CHECK(n.action_refused == (answer == addr::kActionNoSlot ? 1u : 0u));
        bool said = false;
        for (const std::string& line : t.TakeNotes()) {
            said = said || line.find("was not taken by the game (" + std::to_string(answer)) != std::string::npos;
        }
        CHECK(said == (answer != addr::kActionTaken));
    }
}

TEST_CASE("native boss (row 211): an owner's move answered busy is asked again next frame, not in the same one, "
          "at most kBusyAsks times") {
    // A hand-over's first frame: the copy's own AI asked its slot before the owner's verbs came, so the owner's
    // first move (Ganondorf's shot, verb 112) was answered 3 and dropped: the copy never fired its own ball.
    for (const int busy_frames : {1, 3, 4}) {
        CAPTURE(busy_frames);
        Table t;
        t.SetOn(true, true);
        t.Publish({Gohma(Role::copy)});
        BossAction a = *ActionFromRequest(GameRequest(11, 0xdead));
        t.Receive(kActor, BossBsa{1, 2, a, {}});
        FakeGuest g;
        const std::int32_t verb = 2;
        g.Write(kBsa + addr::kBsaBrainVerb, &verb, 4);
        CHECK(t.OnActionVerb(kBsa, GameRequest(12, kNode), true, false));
        auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        c = t.Step(g, true, kBlock, kMain);  // (the block) -> the move
        REQUIRE(c);
        REQUIRE(c->function == kMain + addr::kRequestActionVerb);
        int asked = 1;
        for (int frame = 0; frame < 8; ++frame) {
            const bool busy = frame < busy_frames;
            // The answer; in the same frame the move is not asked again.
            CHECK_FALSE(t.Step(g, true, busy ? addr::kActionSlotBusy : addr::kActionTaken, kMain));
            c = t.Step(g, false, 0, kMain);  // next frame
            if (!c) {
                break;
            }
            REQUIRE(c->function == kMain + addr::kRequestActionVerb);
            ++asked;
        }
        const Counts n = t.Totals();
        const int again = std::min(busy_frames, Table::kBusyAsks);
        CHECK(asked == 1 + again);
        CHECK(n.action_busy_again == static_cast<std::uint64_t>(again));
        CHECK(n.action_applied == 1);  // taken once, or given up after kBusyAsks
    }
}

TEST_CASE("native boss: boss turns: the attributes of the BSA's action verbs, as the game's own method reads them") {
    // main+0x507be0: five action slots' s32 verbs from +0x54, each verb's u64 at +0x1a40 + 16 x verb + 8 (below 282).
    CHECK(addr::ActionVerbAt(kBsa, 0) == kBsa + 0x54);
    CHECK(addr::ActionVerbAt(kBsa, 4) == kBsa + 0x64);
    CHECK(addr::ActionAttributesAt(kBsa, 0) == kBsa + 0x1a40 + 8);
    CHECK(addr::ActionAttributesAt(kBsa, 103) == kBsa + 0x1a40 + 103 * 16 + 8);
    CHECK(addr::ActionAttributesAt(kBsa, 281) == kBsa + 0x1a40 + 281 * 16 + 8);
    CHECK(addr::ActionAttributesAt(kBsa, 282) == kBsa + 0x1a40 + 8);  // (past the table: the first entry)
    CHECK(addr::ActionAttributesAt(kBsa, -1) == kBsa + 0x1a40 + 8);
    // The brain verb table (63 x 16 from +0x1650, bit 0 Battle) ends where the action verb table starts.
    CHECK(0x1650 + 63 * 16 == addr::kBsaActionAttributes);
    // Attack is attribute 0 (AttributeFlag 1; 513 = Attack and attribute 9 together).
    CHECK(addr::IsAttack(1));
    CHECK(addr::IsAttack(513));
    CHECK_FALSE(addr::IsAttack(0));
    CHECK(addr::IsAttack(2));    // Interrupt alone: a reaction that cut a move is still its attack sequence
    CHECK(addr::IsAttack(6));    // Phantom Ganon's verb 134 after a cut RideJumpAttack (run 20261120-180245)
    CHECK_FALSE(addr::IsAttack(0x800000000000));  // his verb 4 ('Run' in the painting): a plain move
    CHECK_FALSE(addr::IsAttack(4));  // attribute 2 alone
    CHECK(TurnsSwitch(""));
    CHECK(TurnsSwitch("1"));
    CHECK_FALSE(TurnsSwitch("0"));
}

TEST_CASE("native boss: boss turns: a copy made ours between moves resumes, mid-attack or unread it restarts as before") {
    using CoopBossNative::MadeOurs;
    CHECK(PlanMadeOurs(true, false, true, true, true) == MadeOurs::resume);
    CHECK(PlanMadeOurs(true, false, true, true, false) == MadeOurs::resume);  // (its own ask is the same move)
    CHECK(PlanMadeOurs(true, true, true, true, true) == MadeOurs::restart_move);  // mid-attack: row 178
    CHECK(PlanMadeOurs(true, std::nullopt, true, true, true) == MadeOurs::restart_move);  // not read
    CHECK(PlanMadeOurs(true, false, true, false, false) == MadeOurs::rechoose);  // (row 325, no node either)
    CHECK(PlanMadeOurs(true, true, true, false, true) == MadeOurs::restart_move);  // an attack still starts over
    CHECK(PlanMadeOurs(true, false, true, false, true) == MadeOurs::rechoose);  // row 325: no attack, its own AI elsewhere
    CHECK(PlanMadeOurs(true, false, false, false, false) == MadeOurs::rechoose);   // row 149
    CHECK(PlanMadeOurs(false, false, true, true, true) == MadeOurs::restart_move);  // turns off: as before
    CHECK(PlanMadeOurs(false, false, false, false, true) == MadeOurs::rechoose);
    // Row 287: in his painting ride it never goes on (its own ask the same or not); an attack still starts over.
    CHECK(PlanMadeOurs(true, false, true, true, true, false, true) == MadeOurs::rechoose);
    CHECK(PlanMadeOurs(true, false, true, true, false, false, true) == MadeOurs::rechoose);
    CHECK(PlanMadeOurs(true, true, true, true, true, false, true) == MadeOurs::restart_move);
    CHECK(PlanMadeOurs(false, false, true, true, true, false, true) == MadeOurs::restart_move);  // turns off: as before
}

TEST_CASE("native boss: row 287: Phantom Ganon's ride steps that must start in his owner's own game") {
    using CoopBossNative::RideStartsInOwnGame;
    constexpr const char* kPg = "Enemy_DungeonBoss_PhantomGanon";
    CHECK(RideStartsInOwnGame(kPg, "RideJumpAttack_End"));  // his Disappear (verb 96)
    CHECK(RideStartsInOwnGame(kPg, "Run"));                 // the ride in the painting (verb 40)
    CHECK_FALSE(RideStartsInOwnGame(kPg, "Appear"));
    CHECK_FALSE(RideStartsInOwnGame(kPg, "RideJumpAttack_Start"));
    CHECK_FALSE(RideStartsInOwnGame(kPg, "RideJumpAttack_Attack"));
    CHECK_FALSE(RideStartsInOwnGame(kPg, "Fly"));
    CHECK_FALSE(RideStartsInOwnGame(kPg, "Wait"));
    CHECK_FALSE(RideStartsInOwnGame("Enemy_DungeonBoss_Ganondorf", "Run"));
    CHECK_FALSE(RideStartsInOwnGame("Enemy_PhantomGanonHorse", "Run"));
}

TEST_CASE("fix-boss-guards-follow-owner-0152: a hand of Bongo Bongo's that goes on in its move keeps its guards, a move started over puts them at rest first") {
    struct Case {
        const char* name;
        bool attacking;  // (false: made ours between moves, its own AI goes on; true: its move starts over)
        std::size_t puts;
    };
    for (const Case& c : {Case{"Enemy_DungeonBoss_BongoBongo_LeftHand", false, 0u},
                          Case{"Enemy_DungeonBoss_BongoBongo_RightHand", false, 0u},
                          Case{"Enemy_DungeonBoss_BongoBongo_RightHand", true, 1u},
                          Case{"Enemy_DungeonBoss_BongoBongo", false, 1u},
                          Case{"Enemy_MiddleBoss_BigOcto", false, 1u}}) {
        for (const bool ends : {false, true}) {  // (by a hand-over; by the session's end)
            CAPTURE(std::string(c.name));
            CAPTURE(c.attacking);
            CAPTURE(ends);
            FakeGuest g;
            const std::int32_t brain = 6;
            g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
            auto move = ActionFromRequest(GameRequest(7, 0));
            REQUIRE(move);
            move->flags = 0;
            const auto boss = [&c](Role role) {
                Boss b = Phantom(role);
                b.name = c.name;
                b.animation = "Hide";
                b.attacking = c.attacking;
                return b;
            };
            Table t;
            t.SetOn(true, true);
            t.SetTurns(true);
            t.Publish({boss(Role::copy)});
            CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));  // (its own AI asks it too)
            t.Receive(kActor, BossBsa{3, 6, move, {}});
            REQUIRE(t.Step(g, false, 0, kMain));
            REQUIRE(t.Step(g, true, kBlock, kMain));
            CHECK_FALSE(t.Step(g, true, 0, kMain));
            if (ends) {
                (void)t.EndSession();
            } else {
                t.Publish({boss(Role::owner)});
            }
            CHECK(t.TakeBoardPuts().size() == c.puts);
        }
    }
}

TEST_CASE("native boss: boss turns: handed to us between moves, its own brain goes on (no brain verb, no start over)") {
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto fly = ActionFromRequest(GameRequest(7, 0));
    REQUIRE(fly);
    fly->flags = 0;
    const auto copy_in_fly = [&](Table& t) {
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({Phantom(Role::copy)});
        // Its own AI asks the same move (Fly) itself; the owner's Fly is put in.
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
        t.Receive(kActor, BossBsa{3, 6, fly, {}});
        REQUIRE(t.Step(g, false, 0, kMain));
        REQUIRE(t.Step(g, true, kBlock, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
    };
    {
        Table t;
        copy_in_fly(t);
        Boss ours = Phantom(Role::owner);
        ours.attacking = false;  // its game: the move its body runs is no attack
        t.Publish({ours});
        CHECK_FALSE(t.Step(g, false, 0, kMain));  // nothing asked: its own AI goes on from its phase and move
        CHECK(t.Totals().owner_restarted == 0);
        CHECK(t.Totals().owner_rechosen == 0);
        // Its own next ask is ours now: it goes through and is sent to every copy.
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(103, kNode), true, true));
        CHECK(t.Totals().owner_action == 1);
    }
    {
        // Row 287 (run-probe-8bf5f256 game-out-A.txt:7486): the same hand-over in his painting ride ('Run' after his
        // ride-jump's Disappear, which ran in the old owner's game only): its brain chooses again, it never goes on.
        Table t;
        copy_in_fly(t);
        Boss ours = Phantom(Role::owner);
        ours.attacking = false;
        ours.animation = "Run";
        t.Publish({ours});
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(c->x[0] == kBsa);
        CHECK(c->x[1] == 6u);
        CHECK(t.Totals().owner_restarted == 0);
        bool said = false;
        for (const std::string& note : t.TakeNotes()) {
            said = said || note.find("made ours in his painting ride ('Run')") != std::string::npos;
        }
        CHECK(said);
    }
    {
        // The same hand-over mid-attack: the row 178 start-over, unchanged.
        Table t;
        copy_in_fly(t);
        Boss ours = Phantom(Role::owner);
        ours.attacking = true;
        t.Publish({ours});
        g.bytes.erase(kBlock + addr::kReqVerb);
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kRequestActionVerb);
        CHECK((g.Get<std::uint16_t>(kBlock + addr::kReqFlags) & addr::kReqStartOver) != 0);
    }
}

TEST_CASE("native boss: fix-enemy-frozen-until-hit-0144: a plain copy whose own brain asked another phase is never resumed") {
    // Owner rc-0144-3 (Trial of Courage): a Moblin and an Iron Knuckle made ours "between moves" kept 'Wait' / 'Sit'
    // until a hit. As copies their own brains had asked another phase (their wake for our Link, skipped and told);
    // going on left each brain in a phase its body never entered. Its AI chooses again (the row 149 call) instead.
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto wait = ActionFromRequest(GameRequest(40, 0));
    REQUIRE(wait);
    wait->flags = 0;
    const auto copy_waiting = [&](Table& t, bool asked_other_phase) {
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({Baba(Role::copy)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(40, kNode), true, false));  // its own AI asks the same move
        t.Receive(kActor, BossBsa{3, 6, wait, {}});
        REQUIRE(t.Step(g, false, 0, kMain));
        REQUIRE(t.Step(g, true, kBlock, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        if (asked_other_phase) {
            CHECK(t.OnBrainVerb(kBsa, 9, false, false));  // its wake for our Link: skipped and told
            CHECK(t.TakeOwnWants().size() == 1);
        }
    };
    {
        Table t;
        copy_waiting(t, true);
        Boss ours = Baba(Role::owner);
        ours.attacking = false;
        t.Publish({ours});
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);  // (before the fix: nothing asked, its brain stayed in the skipped phase)
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(c->x[0] == kBsa);
        CHECK(c->x[1] == 6u);
        CHECK(t.Totals().made_ours_brain_elsewhere == 1);
        bool said = false;
        for (const std::string& note : t.TakeNotes()) {
            said = said || note.find("its own brain asked phase 9 as a copy") != std::string::npos;
        }
        CHECK(said);
    }
    {
        // Its brain asked the owner's phase again since: it is where its body is, it goes on (resume, as before).
        Table t;
        copy_waiting(t, true);
        CHECK(t.OnBrainVerb(kBsa, 6, false, false));
        Boss ours = Baba(Role::owner);
        ours.attacking = false;
        t.Publish({ours});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK(t.Totals().made_ours_brain_elsewhere == 0);
    }
    {
        // No other phase asked (the near rule handed it over): it goes on, as before.
        Table t;
        copy_waiting(t, false);
        Boss ours = Baba(Role::owner);
        ours.attacking = false;
        t.Publish({ours});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK(t.Totals().made_ours_brain_elsewhere == 0);
    }
    CHECK(PlainBrainElsewhere(true, 9, 6));
    CHECK_FALSE(PlainBrainElsewhere(true, 6, 6));
    CHECK_FALSE(PlainBrainElsewhere(true, std::nullopt, 6));
    CHECK_FALSE(PlainBrainElsewhere(false, 9, 6));  // a boss: never judged here
}

TEST_CASE("native boss: fix-scrub-brother-stays-down-0152: a copy's skipped wake is made when it becomes ours") {
    // Deku Tree, lane i856: made ours in the wait phase (1) after their own brains had asked the fight (12) as copies,
    // the Scrub Brothers' wait phase was set again. The verb it is in enters no phase, so their search kept our Link as
    // its (not new) target: none woke for 82 to 105 s, one later went in alone, and the last one stayed down.
    FakeGuest g;
    const auto set_brain = [&](std::int32_t v) { g.Write(kBsa + addr::kBsaBrainVerb, &v, 4); };
    auto wait = ActionFromRequest(GameRequest(40, 0));
    REQUIRE(wait);
    wait->flags = 0;
    Boss ours = Baba(Role::owner);
    ours.name = "Enemy_Scrub_Deku_Brothers";
    ours.attacking = false;
    const auto copy_of = [&](Table& t, bool plain, bool same_move) {
        set_brain(kBrainWait);
        t.SetOn(true, true);
        t.SetTurns(true);
        Boss copy = ours;
        copy.role = Role::copy;
        copy.plain = plain;
        t.Publish({copy});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(same_move ? 40 : 90, kNode), true, false));
        t.Receive(kActor, BossBsa{3, kBrainWait, wait, {}});
        REQUIRE(t.Step(g, false, 0, kMain));
        REQUIRE(t.Step(g, true, kBlock, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
    };
    for (const bool same_move : {true, false}) {
        // Between moves (its own AI asked the owner's move) and mid-move (row 325: two of the three brothers).
        CAPTURE(same_move);
        Table t;
        copy_of(t, true, same_move);
        CHECK(t.OnBrainVerb(kBsa, kBrainLandBattle, false, false));  // it found our Link: skipped
        t.Publish({ours});
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(c->x[0] == kBsa);
        CHECK(c->x[1] == static_cast<std::uint32_t>(kBrainLandBattle));  // (before the fix: 1, its wait again)
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.Totals().made_ours_wakes == 1);
        CHECK_FALSE(t.Step(g, false, 0, kMain));  // once
    }
    {
        // It found nobody as a copy: its own wait phase goes on or is set again, never a fight.
        Table t;
        copy_of(t, true, false);
        t.Publish({ours});
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->x[1] == static_cast<std::uint32_t>(kBrainWait));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.Totals().made_ours_wakes == 0);
    }
    {
        // It lost him again as a copy (its own brain asked its wait phase): no wake.
        Table t;
        copy_of(t, true, false);
        CHECK(t.OnBrainVerb(kBsa, kBrainLandBattle, false, false));
        CHECK(t.OnBrainVerb(kBsa, kBrainWait, false, false));
        t.Publish({ours});
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->x[1] == static_cast<std::uint32_t>(kBrainWait));
    }
    {
        // Its own AI started again since (brain 0: its targets are cleared): that old wake is over.
        Table t;
        copy_of(t, true, false);
        CHECK(t.OnBrainVerb(kBsa, kBrainLandBattle, false, false, kBrainWait));
        CHECK_FALSE(t.OnBrainVerb(kBsa, kBrainWait, false, false, 0));
        t.Publish({ours});
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->x[1] == static_cast<std::uint32_t>(kBrainWait));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.Totals().made_ours_wakes == 0);
    }
    {
        // Whether its move is an attack was not read: its wake is made, its wait move is not started over (row 178).
        Table t;
        copy_of(t, true, true);
        CHECK(t.OnBrainVerb(kBsa, kBrainLandBattle, false, false));
        Boss unread = ours;
        unread.attacking.reset();
        t.Publish({unread});
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(c->x[1] == static_cast<std::uint32_t>(kBrainLandBattle));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.Totals().made_ours_wakes == 1);
    }
    {
        // Its owner fought and went back to waiting since: the copy entered its wait phase anew (targets cleared).
        Table t;
        copy_of(t, true, false);
        CHECK(t.OnBrainVerb(kBsa, kBrainLandBattle, false, false));
        for (const std::int32_t verb : {kBrainLandBattle, kBrainWait}) {
            const std::uint32_t seq = verb == kBrainLandBattle ? 4 : 5;
            t.Receive(kActor, BossBsa{seq, verb, wait, {BossChange{seq, BossBrain{verb, true}}}});
            const auto put = t.Step(g, false, 0, kMain);
            REQUIRE(put);
            CHECK(put->function == kMain + addr::kSetBrainVerb);
            CHECK(put->x[1] == static_cast<std::uint32_t>(verb));
            set_brain(verb);
            (void)t.Step(g, true, 0, kMain);
        }
        t.Publish({ours});
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->x[1] == static_cast<std::uint32_t>(kBrainWait));
    }
    {
        // Its body already left the wait phase when the call is made: that phase, as before.
        Table t;
        copy_of(t, true, false);
        CHECK(t.OnBrainVerb(kBsa, kBrainLandBattle, false, false));
        t.Publish({ours});
        set_brain(20);
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->x[1] == 20u);
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.Totals().made_ours_wakes == 0);
    }
    {
        // The session ends with it as a copy: the same.
        Table t;
        copy_of(t, true, false);
        CHECK(t.OnBrainVerb(kBsa, kBrainLandBattle, false, false));
        t.EndSession();
        t.Publish({});
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(c->x[1] == static_cast<std::uint32_t>(kBrainLandBattle));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.Totals().made_ours_wakes == 1);
        CHECK(t.Totals().session_end_copies == 1);
    }
    {
        // The session ends and it had found nobody: left to its own AI, as before.
        Table t;
        copy_of(t, true, false);
        t.EndSession();
        t.Publish({});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK(t.Totals().session_end_copies == 0);
    }
    CHECK(IsSkippedWake(true, kBrainLandBattle, kBrainWait));
    CHECK(IsSkippedWake(true, kBrainLandBattle, kBrainWander));  // fix-stalfos-stops-for-good-0152: the same wait
    CHECK_FALSE(IsSkippedWake(false, kBrainLandBattle, kBrainWait));  // a boss: its own rules
    CHECK_FALSE(IsSkippedWake(true, kBrainLandBattle, 16));           // its owner's goes home: not a wake
    CHECK_FALSE(IsSkippedWake(true, kBrainWait, kBrainWait));
}

TEST_CASE("native boss: fix-stalfos-stops-for-good-0152: a Stalfos handed over in its wait 18 is woken") {
    // Lane pg496-0250: "its own brain asked phase 12 as a copy (the owner's 18)", three times, and no wake.
    for (const bool session_ends : {false, true}) {
        CAPTURE(session_ends);
        FakeGuest g;
        const std::int32_t wander = kBrainWander;
        g.Write(kBsa + addr::kBsaBrainVerb, &wander, 4);
        auto wait = ActionFromRequest(GameRequest(40, 0));
        REQUIRE(wait);
        wait->flags = 0;
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        Boss b = Baba(Role::copy);
        b.name = "Enemy_Stalfos";
        b.attacking = false;
        t.Publish({b});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(40, kNode), true, false));
        t.Receive(kActor, BossBsa{3, kBrainWander, wait, {}});
        REQUIRE(t.Step(g, false, 0, kMain));
        REQUIRE(t.Step(g, true, kBlock, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.OnBrainVerb(kBsa, kBrainLandBattle, false, false));
        b.role = Role::owner;
        if (session_ends) {
            t.EndSession();
            t.Publish({});
        } else {
            t.Publish({b});
        }
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(c->x[1] == static_cast<std::uint32_t>(kBrainLandBattle));  // (before the fix: 18 again, or no call)
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.Totals().made_ours_wakes == 1);
    }
}

TEST_CASE("native boss: fix-stalfos-stops-for-good-0152: ours, in its wait 18 after a fight with a player still in slot 0") {
    namespace A = CoopBossWatch::aim_addr;
    constexpr std::uint64_t kTable = 0x7100000, kTarget = 0x7200000, kRecord = 0x7300000, kLink = 0x7400000;
    std::string name = "Enemy_Stalfos";
    const auto run = [&](std::int32_t first, std::int32_t then, bool plain, std::uint8_t kind, std::uint8_t side,
                         int steps, std::vector<std::uint32_t>& verbs) {
        FakeGuest g;
        const std::uint32_t generation = 5;
        const auto put = [&g](std::uint64_t at, const auto& v) { g.Write(at, &v, sizeof v); };
        put(kActor + A::kActorComponents, kTable);
        put(kTable + A::kComponentTarget, kTarget);
        put(kTarget + A::kSlots + A::kSlotKind, kind);
        put(kTarget + A::kSlots + A::kSlotAffiliation, side);
        put(kTarget + A::kSlots + A::kSlotLinkRecord, kRecord);
        put(kTarget + A::kSlots + A::kSlotLinkGeneration, generation);
        put(kRecord + A::kRecordGeneration, generation);
        put(kRecord + A::kRecordActor, kLink);
        Table t;
        t.SetOn(true, true);
        Boss b = Baba(Role::owner);
        b.name = name;
        b.plain = plain;
        put(kBsa + addr::kBsaBrainVerb, first);
        t.Publish({b});
        (void)t.Step(g, false, 0, kMain);
        put(kBsa + addr::kBsaBrainVerb, then);
        bool made = false;
        for (int i = 0; i < steps; ++i) {
            const auto c = t.Step(g, made, 0, kMain);
            made = c.has_value();
            if (c && c->function == kMain + addr::kSetBrainVerb) verbs.push_back(static_cast<std::uint32_t>(c->x[1]));
        }
        return t.Totals().old_target_wakes;
    };
    const int soon = static_cast<int>(kOldTargetSteps) - 10, late = static_cast<int>(kOldTargetSteps) + 20;
    std::vector<std::uint32_t> verbs;
    CHECK(run(12, kBrainWander, true, 2, 3, soon, verbs) == 0);  // its own search has its time first
    CHECK(verbs.empty());
    CHECK(run(12, kBrainWander, true, 2, 3, late, verbs) == 1);
    CHECK(verbs == std::vector<std::uint32_t>{static_cast<std::uint32_t>(kBrainLandBattle)});
    verbs.clear();
    // It stays in that wait: again, but not before kOldTargetAgainSteps.
    CHECK(run(12, kBrainWander, true, 2, 3, late + static_cast<int>(kOldTargetAgainSteps), verbs) == 2);
    verbs.clear();
    const int longer = static_cast<int>(kLongWanderSteps) + 20;
    CHECK(run(12, kBrainWander, true, 0, 3, longer, verbs) == 0);           // nobody in the slot
    CHECK(run(12, kBrainWander, true, 2, 1, longer, verbs) == 0);           // another enemy (a leader)
    CHECK(run(12, kBrainWait, true, 2, 3, longer, verbs) == 0);             // home: the wait it is made for
    CHECK(run(12, 16, true, 2, 3, longer, verbs) == 0);                     // on its way home
    CHECK(run(kBrainWait, kBrainWander, true, 2, 3, longer, verbs) == 0);   // it never fought
    CHECK(run(12, kBrainWander, false, 2, 3, longer, verbs) == 0);          // a boss: its own rules
    for (const char* rests : {"Enemy_Poe", "Enemy_Keese_Fire", "Enemy_Floormaster_Little", "Enemy_Stinger", "Enemy_TorchSlug",
                              "Enemy_Biri", "Enemy_Guay_Flock", "Enemy_Dodongo", "Enemy_Moblin"}) {
        CAPTURE(rests);
        name = rests;
        CHECK(run(12, kBrainWander, true, 2, 3, longer, verbs) == 0);  // 18 is where this kind rests
    }
    CHECK_FALSE(RestsInWander("Enemy_Moblin_Club"));
    CHECK_FALSE(RestsInWander("Enemy_BabyDodongo"));
    CHECK(verbs.empty());
}

TEST_CASE("native boss: row 361: resumed between moves only when its own AI's LAST ask is the owner's move") {
    // Row 361 (3-player Phantom Ganon hovering in his phase-2 Fly, no light ball, no turn on): a copy's own asks of
    // other moves are skipped and answered as taken. Its AI had asked Fly once (learnt), then his spear (116) or ball
    // (112), while the owner's Fly was put in: made ours there it went on as if in Fly, its brain waiting for the end
    // of a move its body never ran. Only a last ask of the same move resumes; else its AI chooses again (row 149).
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto fly = ActionFromRequest(GameRequest(7, 0));
    REQUIRE(fly);
    fly->flags = 0;
    const auto put_fly = [&](Table& t, std::uint32_t seq) {
        t.Receive(kActor, BossBsa{seq, 6, fly, {}});
        if (seq == 3) {
            REQUIRE(t.Step(g, false, 0, kMain));  // (the first put: its block is asked first)
            REQUIRE(t.Step(g, true, kBlock, kMain));
        } else {
            (void)t.Step(g, false, 0, kMain);  // (a new owner's same Fly is not asked again: its body runs it)
        }
        CHECK_FALSE(t.Step(g, true, 0, kMain));
    };
    const auto made_ours = [&](Table& t) {
        Boss ours = Phantom(Role::owner);
        ours.attacking = false;  // Fly: no attack
        ours.animation = "Fly";
        t.Publish({ours});
        return t.Step(g, false, 0, kMain);
    };
    const auto rechosen = [&](const std::optional<CoopPuppet::Call>& c) {
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(c->x[0] == kBsa);
        CHECK(c->x[1] == 6u);
        CHECK(c->x[2] == 1u);
    };
    {
        // 2 players: Fly asked, then his spear asked (skipped) while the owner's Fly runs: chooses again.
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({Phantom(Role::copy)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
        put_fly(t, 3);
        CHECK(t.OnActionVerb(kBsa, GameRequest(116, kNode), true, false));  // skipped: answered as taken
        rechosen(made_ours(t));
        CHECK(t.Totals().owner_restarted == 0);
    }
    {
        // Its spear asked, then Fly asked again (its brain back in the owner's move): it goes on, nothing asked.
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({Phantom(Role::copy)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
        put_fly(t, 3);
        CHECK(t.OnActionVerb(kBsa, GameRequest(116, kNode), true, false));
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), false, false));  // the owner's Fly on: the game runs it
        CHECK_FALSE(made_ours(t));
        CHECK(t.Totals().owner_rechosen == 0);
    }
    {
        // 3 players (turns 1 -> 2 -> 3 -> 1): ours once, then a copy of the next owner and of the one after. It
        // asked Fly in its first copy time only; in this copy time its AI asked nothing in that slot, or only its
        // ball (112): the old learnt Fly says nothing of where its brain is now. It chooses again.
        for (const bool ball : {false, true}) {
            CAPTURE(ball);
            Table t;
            t.SetOn(true, true);
            t.SetTurns(true);
            t.Publish({Phantom(Role::copy)});
            CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
            put_fly(t, 3);
            CHECK_FALSE(made_ours(t));  // its first turn: last ask Fly, it goes on
            t.Publish({Phantom(Role::copy, std::nullopt, 3)});  // a turn to player 3
            put_fly(t, 4);
            t.Publish({Phantom(Role::copy, std::nullopt, 1)});  // ... and on to player 1
            put_fly(t, 5);
            if (ball) {
                CHECK(t.OnActionVerb(kBsa, GameRequest(112, kNode), true, false));
            }
            rechosen(made_ours(t));
        }
    }
}

TEST_CASE("native boss: row 149: resumed between moves, then its old owner's move state differed: it chooses again") {
    // KD proof r2 round 3 (run 20261125-080748): B's game reloaded (a fresh King Dodongo, its own stale corner), was
    // made his owner between moves (its own walk, verb 1: resume) and only then got the old owner's corner put in
    // (coop_brain_state.h: 1 put in). The walk its AI went on with was chosen from the stale corner: across the lava
    // pit; his next roll from inside the pit never ended. A resume whose move state then differs chooses again.
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto walk = ActionFromRequest(GameRequest(1, 0));
    REQUIRE(walk);
    walk->flags = 0;
    const auto resumed = [&](Table& t) {
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({Phantom(Role::copy)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(1, kNode), true, false));  // its own AI asks the same walk
        t.Receive(kActor, BossBsa{3, 6, walk, {}});
        REQUIRE(t.Step(g, false, 0, kMain));
        REQUIRE(t.Step(g, true, kBlock, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        Boss ours = Phantom(Role::owner);
        ours.attacking = false;
        t.Publish({ours});
        CHECK_FALSE(t.Step(g, false, 0, kMain));  // resume: nothing asked
    };
    {
        Table t;
        resumed(t);
        t.StateChanged(kActor);
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);  // its brain chooses again from the values put in
        CHECK(c->x[0] == kBsa);
        CHECK(c->x[1] == 6u);
        CHECK(c->x[2] == 1u);
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        t.StateChanged(kActor);  // (once per hand-over)
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    {
        // Its move state came long after the hand-over: its AI chose since; nothing.
        Table t;
        resumed(t);
        for (std::uint64_t i = 0; i <= Table::kStartSteps; ++i) {
            CHECK_FALSE(t.Step(g, false, 0, kMain));
        }
        t.StateChanged(kActor);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
}

TEST_CASE("native boss: row 325: made ours mid-move that is no attack: its AI chooses again, nothing started over") {
    // Run 20261123-043946: King Dodongo's turn after a roll (verb 104) and his walk (verb 1), handed over while the
    // copy's own AI had asked another move, were started over (row 178): the turn became a roll on in his old facing to
    // the far wall, the walk ended at once, and his next roll, aimed at Link from there, went into the lava pit where
    // no roll ends. With one game (kd-pit-solo-325) every roll ended. Same rule for every boss on the native table.
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto turn = ActionFromRequest(GameRequest(104, 0));
    REQUIRE(turn);
    turn->flags = 0;
    for (const bool attacking : {false, true}) {
        CAPTURE(attacking);
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({Phantom(Role::copy)});
        // Its own AI asked ANOTHER move (walk, skipped, its node kept); the owner's turn is put in.
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(1, kNode), true, false));
        t.Receive(kActor, BossBsa{3, 6, turn, {}});
        REQUIRE(t.Step(g, false, 0, kMain));
        REQUIRE(t.Step(g, true, kBlock, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        Boss ours = Phantom(Role::owner);
        ours.attacking = attacking;
        t.Publish({ours});
        g.bytes.erase(kBlock + addr::kReqVerb);
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        if (attacking) {
            CHECK(c->function == kMain + addr::kRequestActionVerb);  // an attack: row 178's start-over, unchanged
            CHECK((g.Get<std::uint16_t>(kBlock + addr::kReqFlags) & addr::kReqStartOver) != 0);
        } else {
            CHECK(c->function == kMain + addr::kSetBrainVerb);  // its own brain chooses from what its body does
            CHECK(c->x[0] == kBsa);
            CHECK(c->x[1] == 6u);
            CHECK(c->x[2] == 1u);
            CHECK_FALSE(g.bytes.contains(kBlock + addr::kReqVerb));  // the turn is not asked again
        }
    }
}

TEST_CASE("build-twinrova-sisters-idle-0144: a sister made ours mid-move, no attack: her lock is cleared before her AI chooses") {
    // The old owner's circling move had set her lock flag; it does not run here, so nothing cleared it and her battle
    // manager gave no order any more. The flag's clear is asked once, and her brain verb waits for it.
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto turn = ActionFromRequest(GameRequest(104, 0));
    REQUIRE(turn);
    turn->flags = 0;
    for (const char* name : {"Enemy_DungeonBoss_Kotake", "Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Twinrova",
                             "Enemy_DungeonBoss_PhantomGanon"}) {
        CAPTURE(name);
        const bool sister = IsTwinrovaSister(name);
        const auto boss = [&](Role role) {
            Boss b = Phantom(role);
            b.name = name;
            b.animation = "Wait";
            b.attacking = false;
            return b;
        };
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({boss(Role::copy)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(1, kNode), true, false));
        t.Receive(kActor, BossBsa{3, 6, turn, {}});
        REQUIRE(t.Step(g, false, 0, kMain));
        REQUIRE(t.Step(g, true, kBlock, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.TakeLockClears().empty());  // a copy: nothing
        t.Publish({boss(Role::owner)});
        CHECK(t.TakeLockClears() == (sister ? std::vector<std::uint64_t>{kActor} : std::vector<std::uint64_t>{}));
        t.Publish({boss(Role::owner)});
        CHECK(t.TakeLockClears().empty());  // once
        int frames = 0;
        std::optional<CoopPuppet::Call> c;
        while (!c && frames < 10) {
            ++frames;
            c = t.Step(g, false, 0, kMain);
        }
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(frames == (sister ? static_cast<int>(Table::kUnlockWaitSteps) : 1));  // any other boss: at once, as before
    }
}

TEST_CASE("native boss: row 361: King Dodongo made ours mid-roll rolls on: nothing chosen again or started over") {
    // Row 361 (meeshmouse, 3 players): his owner loaded (a lava void-out), left or was handed past mid-roll; the new
    // owner's AI chose again from mid-arena (row 325's re-choice) and its roll went across the lava pit, where no wall
    // ends it. Now his roll goes on to the place the old owner's was heading for (CoopBrainState puts it in first).
    using CoopBossNative::MadeOurs;
    using CoopBossNative::RollsOnToItsWall;
    for (const char* a : {"Rolling", "Rolling_Start", "Rolling_Loop_Start", "Rolling_Loop", "Rolling_Impact",
                          "Rolling_End", "Rolling_End_Turn", "Rolling_Sub"}) {
        CHECK(RollsOnToItsWall("Enemy_DungeonBoss_Dodongo", a));
    }
    CHECK_FALSE(RollsOnToItsWall("Enemy_DungeonBoss_Dodongo", "Walk"));
    CHECK_FALSE(RollsOnToItsWall("Enemy_DungeonBoss_Dodongo", "RollingX"));
    CHECK_FALSE(RollsOnToItsWall("Enemy_DungeonBoss_Barinade", "Rolling_Loop"));  // (KD's roll only)
    // The plan: mid-roll with the owner's move put in, always rolls on (attack or not, own ask or not, turns or not).
    CHECK(PlanMadeOurs(true, false, true, false, true, false, false, true) == MadeOurs::roll_on);
    CHECK(PlanMadeOurs(true, true, true, false, true, false, false, true) == MadeOurs::roll_on);
    CHECK(PlanMadeOurs(true, std::nullopt, true, true, true, false, false, true) == MadeOurs::roll_on);
    CHECK(PlanMadeOurs(false, false, true, false, true, false, false, true) == MadeOurs::roll_on);
    CHECK(PlanMadeOurs(true, false, false, false, false, false, false, true) == MadeOurs::rechoose);  // (nothing put in)
    CHECK(PlanMadeOurs(true, false, true, false, true) == MadeOurs::rechoose);  // not rolling: row 325 as before

    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto roll = ActionFromRequest(GameRequest(105, 0));
    REQUIRE(roll);
    roll->flags = 0;
    for (const bool attacking : {false, true}) {
      for (const bool own_roll : {false, true}) {
        CAPTURE(attacking);
        CAPTURE(own_roll);
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        Boss copy{kActor, kBsa, Role::copy, "Enemy_DungeonBoss_Dodongo", 2};
        copy.animation = "Rolling_Loop";
        t.Publish({copy});
        // Its own AI asked another move (skipped, its node kept); the owner's roll is put in.
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(1, kNode), true, false));
        t.Receive(kActor, BossBsa{3, 6, roll, {}});
        // own_roll: its own AI's last ask as a copy was the roll itself (its brain is in it).
        (void)t.OnActionVerb(kBsa, GameRequest(own_roll ? 105 : 1, kNode), true, false);
        REQUIRE(t.Step(g, false, 0, kMain));
        REQUIRE(t.Step(g, true, kBlock, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        (void)t.TakeNotes();
        Boss ours = copy;
        ours.role = Role::owner;
        ours.attacking = attacking;
        t.Publish({ours});
        g.bytes.erase(kBlock + addr::kReqVerb);
        CHECK_FALSE(t.Step(g, false, 0, kMain));  // no brain set (re-choice), no start-over: its roll goes on
        CHECK_FALSE(g.bytes.contains(kBlock + addr::kReqVerb));
        CHECK(t.Totals().made_ours_mid_roll == 1);
        const auto notes = t.TakeNotes();
        CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) {
            return n.find("made ours mid-roll ('Rolling_Loop'") != std::string::npos && n.find("(row 361)") != std::string::npos;
        }));
        // A changed move state put in after it (the corner) asks no re-choice of the roll either (row 149's is for a
        // resumed move only).
        t.StateChanged(kActor);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        // The roll's end at its wall: still a roll, nothing.
        ours.animation = "Rolling_End";
        t.Publish({ours});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        // Over (review-a105-1): a brain whose last ask was another move chooses again from there (row 149's cause);
        // one whose last ask was the roll goes on by itself.
        ours.animation = "Walk";
        t.Publish({ours});
        const auto after = t.Step(g, false, 0, kMain);
        CHECK(t.Totals().mid_roll_rechosen == (own_roll ? 0u : 1u));
        if (own_roll) {
            CHECK_FALSE(after);
        } else {
            REQUIRE(after);
            CHECK(after->function == kMain + addr::kSetBrainVerb);
            CHECK(after->x[0] == kBsa);
            CHECK(after->x[1] == 6u);
        }
        t.Publish({ours});
        (void)t.Step(g, true, 0, kMain);
        CHECK(t.Totals().mid_roll_rechosen == (own_roll ? 0u : 1u));  // (once)
      }
    }
}

TEST_CASE("native boss: fix-king-dodongo-roll-hits-0152: made ours in the turn after his roll, no second corner is chosen") {
    // Owner rc-0152-4 (profileB log 9358-9820): player 1's game loaded in his 'Rolling_End_Turn' (corner 0 chosen, he
    // stood at corner 1). Ours went on in its own roll module, still before 'Rolling_End': it chose corner 3, and his next
    // roll went from there across the lava pit for good. Made ours in that turn, his AI chooses again instead.
    using CoopBossNative::MadeOurs;
    using CoopBossNative::RollIsDone;
    constexpr char kKing[] = "Enemy_DungeonBoss_Dodongo";
    CHECK(RollIsDone(kKing, "Rolling_End_Turn", ""));
    CHECK(RollIsDone(kKing, "Rolling_End_Turn", "Rolling_End_Turn"));
    CHECK(RollIsDone(kKing, "Rolling_End", "Rolling_End_Turn"));  // (our copy shows him late)
    CHECK(RollIsDone(kKing, "Rolling_End", "Walk_Loop"));
    CHECK_FALSE(RollIsDone(kKing, "Rolling_End", "Rolling_End"));  // (its corner is not chosen yet)
    CHECK_FALSE(RollIsDone(kKing, "Rolling_Loop", "Rolling_Loop"));
    CHECK_FALSE(RollIsDone(kKing, "Rolling_Loop", ""));
    CHECK_FALSE(RollIsDone(kKing, "Walk_Loop", "Walk_Loop"));
    CHECK_FALSE(RollIsDone("Enemy_DungeonBoss_Barinade", "Rolling_End_Turn", ""));
    CHECK(CoopBossNative::GuardCloses(kKing, "Down"));
    CHECK_FALSE(CoopBossNative::GuardCloses(kKing, "Inhale_Loop"));  // (its own Leave closes him)
    CHECK_FALSE(CoopBossNative::GuardCloses("Enemy_DungeonBoss_Gohma", "Down"));
    for (const bool attacking : {false, true}) {
        for (const bool own_same : {false, true}) {
            CHECK(PlanMadeOurs(true, attacking, true, own_same, true, false, false, true, false, true) ==
                  MadeOurs::rechoose);
        }
    }

    FakeGuest g;
    const std::int32_t brain = 12;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto roll = ActionFromRequest(GameRequest(117, 0));
    REQUIRE(roll);
    roll->flags = 0;
    struct Case {
        const char* shown;
        const char* owner_shown;
        bool done;
    };
    for (const Case& c : {Case{"Rolling_End_Turn", "Rolling_End_Turn", true}, Case{"Rolling_End", "Rolling_End_Turn", true},
                          Case{"Rolling_End", "Rolling_End", false}, Case{"Rolling_Loop", "Rolling_Loop", false}}) {
        for (const bool session_ends : {false, true}) {
            CAPTURE(std::string(c.shown));
            CAPTURE(std::string(c.owner_shown));
            CAPTURE(session_ends);
            Table t;
            t.SetOn(true, true);
            t.SetTurns(true);
            Boss copy{kActor, kBsa, Role::copy, kKing, 2};
            copy.animation = c.shown;
            copy.owner_animation = c.owner_shown;
            copy.attacking = true;  // (as the log: the roll's verb 117 is an attack there)
            t.Publish({copy});
            CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(1, kNode), true, false));
            t.Receive(kActor, BossBsa{3, 12, roll, {}});
            (void)t.OnActionVerb(kBsa, GameRequest(117, kNode), true, false);  // its own AI is in the roll too
            REQUIRE(t.Step(g, false, 0, kMain));
            REQUIRE(t.Step(g, true, kBlock, kMain));
            CHECK_FALSE(t.Step(g, true, 0, kMain));
            t.Publish({copy});
            (void)t.TakeNotes();
            g.bytes.erase(kBlock + addr::kReqVerb);
            if (session_ends) {
                (void)t.EndSession();
            } else {
                Boss ours = copy;
                ours.role = Role::owner;
                ours.owner_animation.clear();
                t.Publish({ours});
                CHECK(t.Totals().made_ours_roll_done == (c.done ? 1u : 0u));
                CHECK(t.Totals().made_ours_mid_roll == (c.done ? 0u : 1u));
            }
            const auto call = t.Step(g, false, 0, kMain);
            CHECK_FALSE(g.bytes.contains(kBlock + addr::kReqVerb));  // the roll is never started over
            if (c.done) {
                REQUIRE(call);
                CHECK(call->function == kMain + addr::kSetBrainVerb);
                CHECK(call->x[0] == kBsa);
            } else {
                CHECK_FALSE(call);
            }
            // His guard is closed at the take-over; the corner goes in again once his next move plays, not before.
            auto puts = t.TakeBoardPuts();
            REQUIRE(puts.size() == 1);
            CHECK(puts[0].actor == kActor);
            CHECK(puts[0].close);
            CHECK_FALSE(puts[0].corner);
            if (!session_ends) {
                Boss ours = copy;
                ours.role = Role::owner;
                ours.animation = "Rolling_End_Turn";
                t.Publish({ours});
                CHECK(t.TakeBoardPuts().empty());
                ours.animation = "Rolling_Start";
                t.Publish({ours});
                puts = t.TakeBoardPuts();
                CHECK(puts.size() == (c.done ? 1u : 0u));
                if (c.done && !puts.empty()) {
                    CHECK(puts[0].corner);
                    CHECK_FALSE(puts[0].close);
                }
                t.Publish({ours});
                CHECK(t.TakeBoardPuts().empty());
            }
        }
    }
}

TEST_CASE("native boss: fix-kd-down-stall-0144: made ours in its old owner's stun, its AI chooses again") {
    // Rows 1114 1116 1138 1139: King Dodongo 'Down' (brain 12, action 117) 25 s at one life, until the stall check's
    // re-choice. His 'Down' is his owner's own interrupt (the bomb: interruptweakpointhit, its chance time counter);
    // a game made his owner there never ran it. Before: the old owner's attack (put in, its node known) started over
    // under the stun (row 178's plan), or went on: nothing ended the 'Down'. Now its AI chooses again at once.
    using CoopBossNative::MadeOurs;
    for (const bool turns : {false, true}) {
        for (const bool own_same : {false, true}) {
            CHECK(PlanMadeOurs(turns, true, true, own_same, true, false, false, false, true) == MadeOurs::rechoose);
            CHECK(PlanMadeOurs(turns, false, true, own_same, true, false, false, false, true) == MadeOurs::rechoose);
            CHECK(PlanMadeOurs(turns, false, true, own_same, true, true, false, false, true) == MadeOurs::rechoose);
        }
    }
    CHECK(PlanMadeOurs(true, true, true, false, true, false, false, true, true) == MadeOurs::roll_on);  // (a roll)
    CHECK(PlanMadeOurs(true, true, true, false, true) == MadeOurs::restart_move);  // no stun: row 178 as before

    FakeGuest g;
    const std::int32_t brain = 12;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto move = ActionFromRequest(GameRequest(117, 0));
    REQUIRE(move);
    move->flags = 1;  // (Attack)
    for (const char* stun : {"Down", "Stun_L_Ed"}) {
        CAPTURE(std::string(stun));
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        Boss copy{kActor, kBsa, Role::copy, "Enemy_DungeonBoss_Dodongo", 2};
        copy.animation = stun;
        copy.life = 19;
        t.Publish({copy});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(117, kNode), true, false));
        t.Receive(kActor, BossBsa{3, 12, move, {}});
        REQUIRE(t.Step(g, false, 0, kMain));
        REQUIRE(t.Step(g, true, kBlock, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        (void)t.TakeNotes();
        Boss ours = copy;
        ours.role = Role::owner;
        ours.attacking = true;
        t.Publish({ours});
        g.bytes.erase(kBlock + addr::kReqVerb);
        const auto call = t.Step(g, false, kBlock, kMain);
        REQUIRE(call);
        CHECK(call->function == kMain + addr::kSetBrainVerb);  // chosen again, not the old attack started over
        CHECK(call->x[0] == kBsa);
        CHECK_FALSE(g.bytes.contains(kBlock + addr::kReqVerb));
        CHECK(t.Totals().made_ours_mid_stun == 1);
        const auto notes = t.TakeNotes();
        CHECK(std::any_of(notes.begin(), notes.end(), [&](const std::string& n) {
            return n.find(std::string("made ours in its old owner's stun ('") + stun) != std::string::npos;
        }));
    }
    // Not a stun: the old owner's attack starts over as before (row 178). Nor Twinrova's 'Fall', a move of her own.
    for (const auto& [name, plays] : {std::pair{"Enemy_DungeonBoss_Dodongo", "Attack"},
                                      std::pair{"Enemy_DungeonBoss_Twinrova", "Fall"}}) {
        CAPTURE(std::string(name));
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        Boss copy{kActor, kBsa, Role::copy, name, 2};
        copy.animation = plays;
        copy.life = 19;
        t.Publish({copy});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(117, kNode), true, false));
        t.Receive(kActor, BossBsa{3, 12, move, {}});
        REQUIRE(t.Step(g, false, 0, kMain));
        REQUIRE(t.Step(g, true, kBlock, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        Boss ours = copy;
        ours.role = Role::owner;
        ours.attacking = true;
        t.Publish({ours});
        CHECK(t.Totals().made_ours_mid_stun == 0);
    }
}

TEST_CASE("native boss: boss turns: every boss fights the Player only (puppets unseen, our Link the attacker)") {
    // review-charsel-0118 M1: a boss whose own perception picked a puppet never attacks (the attack permission is the
    // Player's), so it never reaches an attack end and never takes a turn. With turns on, every boss of every
    // dungeon and every mid-boss names PlayerOnlyBoss (each game's boss sees only that game's Link) and keeps our
    // Link as a replayed hit's attacker; the turns give it to each player in their own game.
    for (const char* name :
         {"Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_Dodongo", "Enemy_DungeonBoss_Barinade",
          "Enemy_DungeonBoss_PhantomGanon", "Enemy_DungeonBoss_Volvagia", "Enemy_DungeonBoss_Morpha",
          "Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_Twinrova", "Enemy_DungeonBoss_Kotake",
          "Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_Ganon",
          "Enemy_MiddleBoss_DarkLink", "Enemy_MiddleBoss_Lizalfos", "Enemy_MiddleBoss_FlareDancer",
          "Enemy_MiddleBoss_BigOcto", "Enemy_MiddleBoss_GerudoThief", "Enemy_MiddleBoss_Poe_Meg"}) {
        CAPTURE(std::string(name));
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({Boss{kActor, kBsa, Role::copy, name, 2}});
        CHECK(t.PlayerOnlyBoss() == std::optional<std::string>(name));
        CHECK(t.KeepsLinkAsAttacker(kActor));
        t.SetTurns(false);  // off: only Phantom Ganon and Ganondorf (row 178), as before
        CHECK(t.PlayerOnlyBoss().has_value() == Table::FightsPlayerOnly(name));
    }
    // A plain enemy is never one (it keeps issue 150's perceived puppets).
    Table t;
    t.SetTurns(true);
    Boss baba{kActor, kBsa, Role::owner, "Enemy_DekuBaba", 2};
    baba.plain = true;
    t.Publish({baba});
    CHECK_FALSE(t.PlayerOnlyBoss());
    CHECK_FALSE(t.KeepsLinkAsAttacker(kActor));
}

namespace {

// Row 222 part 2: a request an AI asks by plug (no place), its plug at `plug`.
Request PlugRequest(std::int32_t verb, std::uint64_t node, std::uint64_t plug) {
    Request r = GameRequest(verb, node, false);
    std::memcpy(r.data() + addr::kReqPlug, &plug, 8);
    r[addr::kReqHasPlug] = 1;
    return r;
}

Boss Twinrova(Role role, std::uint8_t owner = 2) {
    return Boss{kActor, kBsa, role, "Enemy_DungeonBoss_Twinrova", owner};
}

std::string CString(FakeGuest& g, std::uint64_t at) {
    std::string s;
    for (char ch = g.Get<char>(at); ch != '\0' && s.size() < 64; ch = g.Get<char>(at + s.size())) {
        s.push_back(ch);
    }
    return s;
}

} // namespace

TEST_CASE("native boss: row 222 part 2, a plug's variation name: a short printable C string, else none") {
    FakeGuest g;
    constexpr std::uint64_t kIce = 0x6000000;
    g.Write(kIce, "Ice", 4);
    const auto read = [&g](std::uint64_t a, void* out, std::size_t n) { return g.Read(a, out, n); };
    CHECK(VariantName(read, kIce) == std::optional<std::string>("Ice"));
    CHECK_FALSE(VariantName(read, 0));
    g.Write(kIce + 0x100, "", 1);
    CHECK_FALSE(VariantName(read, kIce + 0x100));  // empty: not a plug name
    g.Write(kIce + 0x200, "Fire Ice", 9);
    CHECK_FALSE(VariantName(read, kIce + 0x200));  // a space: not one we send
    const std::string longer(coop::protocol::kMaxBossVariantChars + 1, 'a');
    g.Write(kIce + 0x300, longer.c_str(), longer.size() + 1);
    CHECK_FALSE(VariantName(read, kIce + 0x300));  // no end within kMaxBossVariantChars
    const std::string longest(coop::protocol::kMaxBossVariantChars, 'b');
    g.Write(kIce + 0x400, longest.c_str(), longest.size() + 1);
    CHECK(VariantName(read, kIce + 0x400) == std::optional<std::string>(longest));
    // A bulk read that fails (a page's end after the name): read byte by byte up to its end.
    const auto edge = [&g](std::uint64_t a, void* out, std::size_t n) { return n == 1 && g.Read(a, out, n); };
    CHECK(VariantName(edge, kIce) == std::optional<std::string>("Ice"));
    const auto none = [](std::uint64_t, void*, std::size_t) { return false; };
    CHECK_FALSE(VariantName(none, kIce));
}

TEST_CASE("native boss: row 222 part 2, the owner keeps its actions' variations by seq") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::owner, 1)});
    constexpr std::uint64_t kPlug = 0x5000000;
    std::optional<BossVariants> v;
    CHECK_FALSE(t.OwnerState(kActor, &v));
    t.OnActionVerb(kBsa, PlugRequest(121, kNode, kPlug), true, false, "Ice");         // seq 1
    t.OnActionVerb(kBsa, GameRequest(121, kNode), true, false);                       // seq 2: plain (Fire)
    t.OnActionVerb(kBsa, PlugRequest(121, kNode, kPlug), true, false);                // seq 3: a plug not read
    t.OnActionVerb(kBsa, PlugRequest(121, kNode, kPlug), true, false, "Fire Ice");    // seq 4: not a name we send
    t.OnActionVerb(kBsa, PlugRequest(121, kNode, kPlug), true, false, "1FeintFire");  // seq 5
    auto s = t.OwnerState(kActor, &v);
    REQUIRE(s);
    CHECK(s->seq == 5);
    REQUIRE(v);
    CHECK(v->recent == std::vector<BossVariant>{{1, "Ice"}, {2, ""}, {5, "1FeintFire"}});
    CHECK(t.Totals().owner_variants == 3);
    // Eight brain changes push every action out of recent: its action now's variation still goes (older than recent).
    for (int i = 0; i < 8; ++i) {
        t.OnBrainVerb(kBsa, 3 + i, true, false);
    }
    s = t.OwnerState(kActor, &v);
    REQUIRE(s);
    CHECK(s->recent.front().seq == 6);
    REQUIRE(v);
    CHECK(v->recent == std::vector<BossVariant>{{5, "1FeintFire"}});
    CHECK(ActionVariantOf(*s, v) == std::optional<std::string>("1FeintFire"));
    // An action whose plug could not be read: its action now has no variation known (none sent for it).
    t.OnActionVerb(kBsa, PlugRequest(121, kNode, kPlug), true, false);
    s = t.OwnerState(kActor, &v);
    REQUIRE(s);
    CHECK_FALSE(v);
    CHECK_FALSE(ActionVariantOf(*s, v));
    // More named actions than a sample holds: the newest kMaxBossVariants.
    for (int i = 0; i < 10; ++i) {
        t.OnActionVerb(kBsa, PlugRequest(121, kNode, kPlug), true, false, "Ice");
    }
    s = t.OwnerState(kActor, &v);
    REQUIRE(s);
    REQUIRE(v);
    CHECK(v->recent.size() == coop::protocol::kMaxBossVariants);
    CHECK(v->recent.back().seq == s->seq);
    // A copy has none to send.
    Table copy;
    copy.SetOn(true, true);
    copy.Publish({Twinrova(Role::copy)});
    CHECK_FALSE(copy.OwnerState(kActor, &v));
    CHECK_FALSE(v);
}

TEST_CASE("native boss: row 222 part 2, a copy asks the owner's variation, not its own AI's last plug") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::copy)});
    FakeGuest g;
    constexpr std::uint64_t kOwnIce = 0x5000000;  // its own AI's plug string 'Ice'
    g.Write(kOwnIce, "Ice", 4);
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    t.OnActionVerb(kBsa, PlugRequest(121, kNode, kOwnIce), true, false, "Ice");  // its own AI chose Ice
    BossAction a = *ActionFromRequest(GameRequest(121, 0, false));  // the owner's, by plug: no place
    a.changed = true;
    BossBsa s{1, 2, a, {BossChange{1, a}}};
    t.Receive(kActor, s, BossVariants{{{1, "1FeintFire"}}});
    REQUIRE(t.Step(g, false, 0, kMain));  // the block
    auto c = t.Step(g, true, kBlock, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    const std::uint64_t pooled = g.Get<std::uint64_t>(kBlock + addr::kReqPlug);
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kReqHasPlug) == 1);
    CHECK(pooled == kBlock + addr::kRequestSize);  // the pool's first slot, after the request
    CHECK(CString(g, pooled) == "1FeintFire");     // the owner's feint, not its own 'Ice'
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == kNode);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    // The owner's plain ask with no place: no plug, though its own AI's last for this move was 'Ice'.
    s = BossBsa{2, 2, a, {BossChange{1, a}, BossChange{2, a}}};
    t.Receive(kActor, s, BossVariants{{{1, "1FeintFire"}, {2, ""}}});
    REQUIRE(t.Step(g, false, 0, kMain));
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kReqHasPlug) == 0);
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqPlug) == 0);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    // The feint again: the same pooled string (written once, never moved).
    s = BossBsa{3, 2, a, {BossChange{1, a}, BossChange{2, a}, BossChange{3, a}}};
    t.Receive(kActor, s, BossVariants{{{1, "1FeintFire"}, {2, ""}, {3, "1FeintFire"}}});
    REQUIRE(t.Step(g, false, 0, kMain));
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqPlug) == pooled);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    // Another name: the next slot.
    s = BossBsa{4, 2, a, {BossChange{1, a}, BossChange{2, a}, BossChange{3, a}, BossChange{4, a}}};
    t.Receive(kActor, s, BossVariants{{{2, ""}, {3, "1FeintFire"}, {4, "Ice"}}});
    REQUIRE(t.Step(g, false, 0, kMain));
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqPlug) == pooled + addr::kVariantSlotSize);
    CHECK(CString(g, pooled + addr::kVariantSlotSize) == "Ice");
    CHECK(CString(g, pooled) == "1FeintFire");  // (the first slot kept)
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    // An older owner (no variations sent): its own AI's plug for this move, as before.
    s = BossBsa{5, 2, a, {BossChange{4, a}, BossChange{5, a}}};
    t.Receive(kActor, s);
    REQUIRE(t.Step(g, false, 0, kMain));
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqPlug) == kOwnIce);
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kReqHasPlug) == 1);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    const Counts n = t.Totals();
    CHECK(n.variant_named == 3);
    CHECK(n.variant_plain == 1);
    CHECK(n.variant_unknown == 1);
    CHECK(n.variant_pool_full == 0);
    CHECK(n.action_applied == 5);
}

namespace {

// Row 222 part 2: the owner's next action change with the variation `name` (its recent list capped as the sample's),
// put in by the copy `bsa`. A new name pool first when `pool` is not 0 (the game's malloc answers `pool`). Returns
// the plug address the request named (0: none).
std::uint64_t PutInNamed(Table& t, FakeGuest& g, std::uint64_t actor, std::uint32_t seq, std::vector<BossChange>& recent,
                         const std::string& name, std::uint64_t pool) {
    const BossAction a = *ActionFromRequest(GameRequest(121, 0, false));
    recent.push_back(BossChange{seq, a});
    if (recent.size() > coop::protocol::kMaxBossChanges) {
        recent.erase(recent.begin());
    }
    t.Receive(actor, BossBsa{seq, 2, a, recent}, BossVariants{{{seq, name}}});
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    if (pool != 0) {
        CHECK(c->function == kMain + addr::kMalloc);  // another pool from the game's heap first
        CHECK(c->x[0] == addr::kPoolSize);
        c = t.Step(g, true, pool, kMain);
        REQUIRE(c);
    }
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    return g.Get<std::uint8_t>(kBlock + addr::kReqHasPlug) == 1 ? g.Get<std::uint64_t>(kBlock + addr::kReqPlug) : 0;
}

} // namespace

TEST_CASE("native boss: row 222 part 2, more names than a pool, across two bosses: another pool, every one named") {
    constexpr std::uint64_t kActor2 = 0x1100000;
    constexpr std::uint64_t kBsa2 = 0x2100000;
    constexpr std::uint64_t kPool = 0x6000000;
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::copy), Boss{kActor2, kBsa2, Role::copy, "Enemy_DungeonBoss_Gohma", 2}});
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    g.Write(kBsa2 + addr::kBsaBrainVerb, &brain, 4);
    t.OnActionVerb(kBsa, GameRequest(121, kNode), true, false);
    t.OnActionVerb(kBsa2, GameRequest(121, kNode + 0x100), true, false);
    // Twinrova: the first pool (after the request in our block) filled.
    std::vector<BossChange> recent;
    const BossAction a = *ActionFromRequest(GameRequest(121, 0, false));
    recent.push_back(BossChange{1, a});
    t.Receive(kActor, BossBsa{1, 2, a, recent}, BossVariants{{{1, "V1"}}});
    REQUIRE(t.Step(g, false, 0, kMain));  // the block
    REQUIRE(t.Step(g, true, kBlock, kMain));
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    const std::uint64_t first = kBlock + addr::kRequestSize;
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqPlug) == first);
    for (std::uint32_t seq = 2; seq <= addr::kVariantSlots; ++seq) {
        CHECK(PutInNamed(t, g, kActor, seq, recent, "V" + std::to_string(seq), 0) ==
              first + (seq - 1) * addr::kVariantSlotSize);
    }
    // Another boss later in the run, new names: a second pool, not its own plug.
    std::vector<BossChange> recent2;
    CHECK(PutInNamed(t, g, kActor2, 1, recent2, "W1", kPool) == kPool);
    CHECK(CString(g, kPool) == "W1");
    CHECK(PutInNamed(t, g, kActor2, 2, recent2, "W2", 0) == kPool + addr::kVariantSlotSize);
    // A name of the first pool: the same string (written once, never moved).
    CHECK(PutInNamed(t, g, kActor2, 3, recent2, "V5", 0) == first + 4 * addr::kVariantSlotSize);
    CHECK(CString(g, first + 4 * addr::kVariantSlotSize) == "V5");
    const Counts n = t.Totals();
    CHECK(n.variant_named == addr::kVariantSlots + 3);
    CHECK(n.variant_pool_full == 0);
}

TEST_CASE("native boss: row 222 part 2, past the last pool a name asks as before") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::copy)});
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    t.OnActionVerb(kBsa, GameRequest(121, kNode), true, false);  // (its node; no plug of its own)
    std::vector<BossChange> recent;
    const BossAction a = *ActionFromRequest(GameRequest(121, 0, false));
    recent.push_back(BossChange{1, a});
    t.Receive(kActor, BossBsa{1, 2, a, recent}, BossVariants{{{1, "V1"}}});
    REQUIRE(t.Step(g, false, 0, kMain));  // the block
    REQUIRE(t.Step(g, true, kBlock, kMain));
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    const auto names = static_cast<std::uint32_t>(addr::kMaxVariantPools * addr::kVariantSlots);
    for (std::uint32_t seq = 2; seq <= names; ++seq) {
        const bool new_pool = (seq - 1) % addr::kVariantSlots == 0;
        const std::uint64_t pool = 0x6000000 + ((seq - 1) / addr::kVariantSlots) * 0x1000;
        const std::uint64_t at = PutInNamed(t, g, kActor, seq, recent, "V" + std::to_string(seq), new_pool ? pool : 0);
        if (seq > addr::kVariantSlots) {
            CHECK(at == pool + ((seq - 1) % addr::kVariantSlots) * addr::kVariantSlotSize);
        }
    }
    // Every pool full: no more allocations, the name asked with the copy's own plug (none here).
    CHECK(PutInNamed(t, g, kActor, names + 1, recent, "Last", 0) == 0);
    const Counts n = t.Totals();
    CHECK(n.variant_named == names);
    CHECK(n.variant_pool_full == 1);
}

TEST_CASE("native boss: row 222 part 2, a resync's action takes the variation of the owner's action now") {
    BossAction a;
    a.verb = 121;
    BossBsa s{7, 2, a, {BossChange{5, a}, BossChange{6, BossBrain{3, true}}, BossChange{7, BossBrain{4, true}}}};
    CHECK(ActionVariantOf(s, BossVariants{{{4, "Ice"}, {5, "1FeintIce"}}}) == std::optional<std::string>("1FeintIce"));
    CHECK_FALSE(ActionVariantOf(s, BossVariants{{{4, "Ice"}}}));  // its action change has none: not known
    CHECK_FALSE(ActionVariantOf(s, std::nullopt));                 // an older owner
    s.recent = {BossChange{6, BossBrain{3, true}}, BossChange{7, BossBrain{4, true}}};
    CHECK(ActionVariantOf(s, BossVariants{{{2, "Ice"}, {5, ""}}}) == std::optional<std::string>(""));
    s.action.reset();
    CHECK_FALSE(ActionVariantOf(s, BossVariants{{{5, "Ice"}}}));
    CHECK(VariantOf(BossVariants{{{5, "Ice"}}}, 5) == std::optional<std::string>("Ice"));
    CHECK_FALSE(VariantOf(BossVariants{{{5, "Ice"}}}, 6));
    CHECK_FALSE(VariantOf(BossVariants{{{5, "Ice"}}}, 0));
}

namespace {
template <class T>
T ReqAt(const Request& r, std::size_t at) {
    T v{};
    std::memcpy(&v, r.data() + at, sizeof v);
    return v;
}
}  // namespace

TEST_CASE("native boss: row 222, an ask by plug names its places, they go with its variation, not in bsa's action") {
    constexpr std::uint64_t kPlug = 0x5000000;
    Request ice = GameRequest(121, kNode, true);  // the owner's 'Ice' (diag run 20261123-160338): placed AND by plug
    std::memcpy(ice.data() + addr::kReqPlug, &kPlug, 8);
    ice[addr::kReqHasPlug] = 1;
    const auto places = PlacesOf(ice);
    REQUIRE(places[0]);
    CHECK((*places[0])[0] == 10.0f);
    CHECK_FALSE(places[1]);  // (first float NaN: no place, the game's rule)
    bool plug = false;
    auto a = ActionFromRequest(ice, &plug);
    REQUIRE(a);
    CHECK(plug);
    CHECK_FALSE(a->places[0]);  // (bsa's action: none for a plug ask, as older copies expect)
    // The owner's named ask records its places with its variation (component 24).
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::owner, 1)});
    t.OnActionVerb(kBsa, ice, true, false, std::string("Ice"));
    t.OnActionVerb(kBsa, GameRequest(121, kNode, true), true, false, std::string{});  // plain: bsa has its places
    std::optional<BossVariants> v;
    REQUIRE(t.OwnerState(kActor, &v));
    REQUIRE(v);
    REQUIRE(v->recent.size() == 2);
    CHECK(v->recent[0].name == "Ice");
    REQUIRE(v->recent[0].places[0]);
    CHECK((*v->recent[0].places[0])[0] == 10.0f);
    CHECK_FALSE(v->recent[1].places[0]);
    // Put in with the owner's variation by name: its places AND the named plug.
    a->places = places;
    const Request named = RequestFromAction(*a, OwnAsk{kNode, 0x6000000, true, true});
    CHECK(named[addr::kReqHasPlug] == 1);
    CHECK(ReqAt<std::uint64_t>(named, addr::kReqPlug) == 0x6000000);
    CHECK(ReqAt<float>(named, addr::kReqPlaces) == 10.0f);
    // Our own AI's plug (an older owner, no variation sent) with the owner's places: no plug, as before.
    const Request own = RequestFromAction(*a, OwnAsk{kNode, 0x6000000, true});
    CHECK(own[addr::kReqHasPlug] == 0);
    CHECK(ReqAt<float>(own, addr::kReqPlaces) == 10.0f);
}

TEST_CASE("native boss: row 222, the owner's move never goes through a node that chose another variation of it") {
    constexpr std::uint64_t kShotNode = 0x4000100;   // asks the ranged attack (121): its own last plain (Fire)
    constexpr std::uint64_t kStartNode = 0x4000200;  // asked StartBattle (65)
    constexpr std::uint64_t kFlyNode = 0x4000300;    // asked Fly (4), the slot's last
    BossAction a;
    a.slot = 0;
    a.verb = 121;
    const std::map<std::pair<std::int32_t, std::int32_t>, OwnAsk> by_move{{{0, 121}, OwnAsk{kShotNode}},
                                                                         {{0, 65}, OwnAsk{kStartNode, 0x77, true}},
                                                                         {{0, 4}, OwnAsk{kFlyNode}}};
    const std::map<std::int32_t, OwnAsk> by_slot{{0, OwnAsk{kFlyNode}}};
    OwnVariants own;
    own.choices[{kShotNode, 0, 121}] = "";
    own.choices[{kStartNode, 0, 65}] = "StartBattle";
    own.choices[{kFlyNode, 0, 4}] = "";
    // 'Ice' while its shot node chose plain: the slot's last node (no choice of this move), not the shot node.
    AskRule rule = AskRule::own;
    CHECK(AskFor(by_move, by_slot, kFlyNode, a, own, std::string("Ice"), &rule)->node == kFlyNode);
    CHECK(rule == AskRule::slot);
    // Plain while it chose plain: the shot node and its own ask, as before.
    CHECK(*AskFor(by_move, by_slot, kFlyNode, a, own, std::string{}, &rule) == OwnAsk{kShotNode});
    CHECK(rule == AskRule::own);
    // Not known (an older owner): as before.
    CHECK(*AskFor(by_move, by_slot, kFlyNode, a, own, std::nullopt) == OwnAsk{kShotNode});
    // Its shot node chose Ice: 'Ice' goes there, plain goes elsewhere (Koume's fire after Kotake's ice, either way).
    own.choices[{kShotNode, 0, 121}] = "Ice";
    CHECK(AskFor(by_move, by_slot, kFlyNode, a, own, std::string("Ice"))->node == kShotNode);
    CHECK(AskFor(by_move, by_slot, kFlyNode, a, own, std::string{})->node == kFlyNode);
    // The slot's last and the last node are the shot node too: another node of its own.
    const std::map<std::int32_t, OwnAsk> shot_slot{{0, OwnAsk{kShotNode}}};
    CHECK(AskFor(by_move, shot_slot, kShotNode, a, own, std::string{}, &rule)->node != kShotNode);
    CHECK(rule == AskRule::other);
    // Only the shot node: the move's own (nothing better), said as such.
    OwnVariants only;
    only.choices[{kShotNode, 0, 121}] = "Ice";
    CHECK(AskFor(by_move, shot_slot, kShotNode, a, only, std::string{}, &rule)->node == kShotNode);
    CHECK(rule == AskRule::all_conflict);
    // Review-01112-h: a node keeps its choice of each move. The shot node chose Fire (plain) for 121, then asked
    // another move (Fly, verb 4): its 121 choice still stands, so 'Ice' does not go through it.
    OwnVariants kept;
    kept.choices[{kShotNode, 0, 121}] = "";
    kept.choices[{kShotNode, 0, 4}] = "";
    kept.choices[{kStartNode, 0, 65}] = "StartBattle";
    CHECK(AskFor(by_move, shot_slot, kShotNode, a, kept, std::string("Ice"), &rule)->node == kStartNode);
    CHECK(rule == AskRule::other);
    // A plug not read as a name differs from every name.
    CHECK(OwnAskVariant(GameRequest(121, kNode), "Ice").empty());
    CHECK(OwnAskVariant(PlugRequest(121, kNode, 0x77), std::nullopt) == "?");
    CHECK(OwnAskVariant(PlugRequest(121, kNode, 0x77), std::string("Ice")) == "Ice");
}

TEST_CASE("native boss: row 222, a copy puts the owner's 'Ice' in through a node that did not choose Fire, with its places") {
    constexpr std::uint64_t kShotNode = 0x4000100;
    constexpr std::uint64_t kStartNode = 0x4000200;
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::copy)});
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    constexpr std::uint64_t kOwnStart = 0x5000000;
    g.Write(kOwnStart, "StartBattle", 12);
    t.OnActionVerb(kBsa, PlugRequest(65, kStartNode, kOwnStart), true, false, "StartBattle");
    t.OnActionVerb(kBsa, GameRequest(121, kShotNode), true, false, std::string{});  // its own AI: the plain shot
    // The owner's 'Ice', asked by plug with its places (Link's).
    Request owner = GameRequest(121, 0, true);
    owner[addr::kReqHasPlug] = 1;
    BossAction a = *ActionFromRequest(owner);
    CHECK_FALSE(a.places[0]);  // (bsa's action: none; they come with the variation)
    a.changed = true;
    t.Receive(kActor, BossBsa{1, 2, a, {BossChange{1, a}}}, BossVariants{{BossVariant{1, "Ice", PlacesOf(owner)}}});
    REQUIRE(t.Step(g, false, 0, kMain));  // the block
    auto c = t.Step(g, true, kBlock, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == kStartNode);  // (its shot node chose Fire)
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kReqHasPlug) == 1);
    CHECK(CString(g, g.Get<std::uint64_t>(kBlock + addr::kReqPlug)) == "Ice");
    CHECK(g.Get<float>(kBlock + addr::kReqPlaces) == 10.0f);  // the owner's place: it aims as the owner's did
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    // The owner's plain shot next: through its shot node, which chose plain.
    BossAction b = *ActionFromRequest(GameRequest(121, 0, true));
    b.changed = true;
    t.Receive(kActor, BossBsa{2, 2, b, {BossChange{1, a}, BossChange{2, b}}}, BossVariants{{{1, "Ice"}, {2, ""}}});
    REQUIRE(t.Step(g, false, 0, kMain));
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == kShotNode);
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kReqHasPlug) == 0);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
}

TEST_CASE("native boss: a feint and the plain swing after it are named by the same seq in the owner's and the copy's log") {
    constexpr std::uint64_t kPlug = 0x5000000;
    const auto lines = [](Table& t) {
        std::vector<std::string> out;
        for (const std::string& n : t.TakeNotes()) {
            if (const auto at = n.find(": variation "); at != std::string::npos) out.push_back(n.substr(at + 2));
        }
        return out;
    };
    Table owner;
    owner.SetOn(true, true);
    owner.Publish({Boss{kActor, kBsa, Role::owner, "Enemy_IronKnuckle_White", 1}});
    owner.OnActionVerb(kBsa, GameRequest(112, kNode), true, false);                    // seq 1: no name seen yet
    owner.OnActionVerb(kBsa, PlugRequest(112, kNode, kPlug), true, false, "Feint");    // seq 2
    owner.OnActionVerb(kBsa, GameRequest(112, kNode), true, false);                    // seq 3
    CHECK(lines(owner) == std::vector<std::string>{"variation sent: verb 112 'Feint' (seq 2)",
                                                   "variation sent: verb 112 plain (seq 3)"});

    Table copy;
    copy.SetOn(true, true);
    copy.Publish({Boss{kActor, kBsa, Role::copy, "Enemy_IronKnuckle_White", 1}});
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    copy.OnActionVerb(kBsa, GameRequest(112, kNode), true, false, std::string{});      // its own AI: the plain swing
    BossAction a = *ActionFromRequest(GameRequest(112, 0));
    a.changed = true;
    copy.Receive(kActor, BossBsa{2, 2, a, {BossChange{2, a}}}, BossVariants{{{2, "Feint"}}});
    REQUIRE(copy.Step(g, false, 0, kMain));  // the block
    REQUIRE(copy.Step(g, true, kBlock, kMain));
    CHECK(CString(g, g.Get<std::uint64_t>(kBlock + addr::kReqPlug)) == "Feint");
    CHECK_FALSE(copy.Step(g, true, 0, kMain));
    copy.Receive(kActor, BossBsa{3, 2, a, {BossChange{2, a}, BossChange{3, a}}}, BossVariants{{{2, "Feint"}, {3, ""}}});
    REQUIRE(copy.Step(g, false, 0, kMain));
    CHECK_FALSE(copy.Step(g, true, 0, kMain));
    CHECK(lines(copy) == std::vector<std::string>{"variation put in: verb 112 'Feint' (seq 2)",
                                                  "variation put in: verb 112 plain (seq 3)"});

    // A joiner's first state is newer than the move (a brain verb came after it): still the owner's "sent" seq.
    Table late;
    late.SetOn(true, true);
    late.Publish({Boss{kActor, kBsa, Role::copy, "Enemy_IronKnuckle_White", 1}});
    FakeGuest g2;
    g2.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    late.OnActionVerb(kBsa, GameRequest(112, kNode), true, false, std::string{});
    late.Receive(kActor, BossBsa{3, 2, a, {BossChange{2, a}, BossChange{3, BossBrain{2, true}}}},
                 BossVariants{{{2, "Feint"}}});
    REQUIRE(late.Step(g2, false, 0, kMain));  // the block
    REQUIRE(late.Step(g2, true, kBlock, kMain));
    CHECK_FALSE(late.Step(g2, true, 0, kMain));
    CHECK(lines(late) == std::vector<std::string>{"variation put in: verb 112 'Feint' (seq 2)"});
}

TEST_CASE("native boss: plain starts in a row have one variation line, and every feint after them its own") {
    constexpr std::uint64_t kPlug = 0x5000000;
    std::vector<std::string> out;
    const auto take = [&out](Table& t) {
        for (const std::string& n : t.TakeNotes()) {
            if (const auto at = n.find(": variation "); at != std::string::npos) out.push_back(n.substr(at + 2));
        }
    };
    Table t;
    t.SetOn(true, true);
    t.Publish({Boss{kActor, kBsa, Role::owner, "Enemy_IronKnuckle_Black", 1}});
    const auto plain = [&](std::int32_t verb) {
        t.OnActionVerb(kBsa, GameRequest(verb, kNode), true, false);
        take(t);
    };
    const auto feint = [&](std::int32_t verb, const char* name) {
        t.OnActionVerb(kBsa, PlugRequest(verb, kNode, kPlug), true, false, name);
        take(t);
    };
    feint(112, "Feint");                    // seq 1
    for (int i = 0; i < 5; ++i) plain(112);  // seq 2-6
    feint(112, "Feint2");                   // seq 7: a new name after repeats
    plain(112);                             // seq 8: a new run
    CHECK(out == std::vector<std::string>{"variation sent: verb 112 'Feint' (seq 1)",
                                          "variation sent: verb 112 plain (seq 2)",
                                          "variation sent: verb 112 'Feint2' (seq 7) after 4 more plain",
                                          "variation sent: verb 112 plain (seq 8)"});
    // Two moves asked in turns: each verb has its own run.
    out.clear();
    feint(113, "Low");                      // seq 9
    for (int i = 0; i < 10; ++i) {
        plain(112);
        plain(113);
    }
    CHECK(out == std::vector<std::string>{"variation sent: verb 113 'Low' (seq 9)",
                                          "variation sent: verb 113 plain (seq 11)"});
    // Handed over and back: the first plain move after it has its line, though no feint came between.
    out.clear();
    t.Publish({Boss{kActor, kBsa, Role::copy, "Enemy_IronKnuckle_Black", 2}});
    t.Publish({Boss{kActor, kBsa, Role::owner, "Enemy_IronKnuckle_Black", 1}});
    take(t);
    for (int i = 0; i < 5; ++i) plain(112);
    CHECK(out.size() == 1);
    CHECK(std::count_if(out.begin(), out.end(), [](const std::string& l) {
              return l.starts_with("variation sent: verb 112 plain");
          }) == 1);
    // 30 minutes of plain asks every frame, a feint every 5 s: every feint has its line.
    out.clear();
    for (int i = 0; i < 30 * 60 * 30; ++i) {
        if (i % 150 == 0) {
            feint(112, "Feint");
        } else {
            plain(112);
        }
    }
    CHECK(std::count_if(out.begin(), out.end(),
                        [](const std::string& l) { return l.find("'Feint'") != std::string::npos; }) == 360);
    CHECK(out.size() == 720);
}

TEST_CASE("native boss: the variation lines and their cap start again with each session") {
    constexpr std::uint64_t kPlug = 0x5000000;
    const auto run = [](Table& t, int asks) {
        t.SetOn(true, true);
        t.Publish({Boss{kActor, kBsa, Role::owner, "Enemy_IronKnuckle_White", 1}});
        int n = 0;
        const auto count = [&] {
            for (const std::string& line : t.TakeNotes()) n += line.find(": variation sent") != std::string::npos ? 1 : 0;
        };
        for (int i = 0; i < asks; ++i) {
            t.OnActionVerb(kBsa, PlugRequest(112, kNode, kPlug), true, false, i % 2 == 0 ? "FeintA" : "FeintB");
            count();
        }
        return n;
    };
    Table t;
    CHECK(run(t, 2100) == 2000);  // the cap
    t.Reset();
    CHECK(run(t, 3) == 3);
    t.Reset();
    t.SetOn(true, true);
    t.Publish({Boss{kActor, kBsa, Role::owner, "Enemy_IronKnuckle_White", 1}});
    t.OnActionVerb(kBsa, GameRequest(112, kNode), true, false);  // plain, no name seen in this session: no line
    for (const std::string& line : t.TakeNotes()) CHECK(line.find(": variation ") == std::string::npos);
}

TEST_CASE("native boss: row 222, a named move made ours mid-move starts over with its places (row 178 restart)") {
    // Review-01112-h: put_action has no places for a named ask (bsa leaves them out), so the restart dropped them.
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Request owner = GameRequest(9, 0, true);
    owner[addr::kReqHasPlug] = 1;
    auto rush = ActionFromRequest(owner);  // the owner's ask by plug: bsa's action has no place
    REQUIRE(rush);
    CHECK_FALSE(rush->places[0]);
    rush->flags = 0;
    Table t;
    t.SetOn(true, true);
    t.Publish({Phantom(Role::copy)});
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false));
    t.Receive(kActor, BossBsa{3, 6, rush, {BossChange{3, *rush}}}, BossVariants{{BossVariant{3, "Charge", PlacesOf(owner)}}});
    REQUIRE(t.Step(g, false, 0, kMain));  // the block
    REQUIRE(t.Step(g, true, kBlock, kMain));
    CHECK(g.Get<float>(kBlock + addr::kReqPlaces) == 10.0f);  // put in with the owner's place
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    // Made ours mid-move: it starts over with the same variation AND its places.
    t.Publish({Phantom(Role::owner)});
    g.bytes.erase(kBlock + addr::kReqVerb);
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK((g.Get<std::uint16_t>(kBlock + addr::kReqFlags) & addr::kReqStartOver) != 0);
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kReqHasPlug) == 1);
    CHECK(CString(g, g.Get<std::uint64_t>(kBlock + addr::kReqPlug)) == "Charge");
    CHECK(g.Get<float>(kBlock + addr::kReqPlaces) == 10.0f);
}

TEST_CASE("native boss: row 222, a node that chose Fire and then asked another move still holds its Fire") {
    // Review-01112-h: the choice is kept per (node, slot, verb), not only the node's last ask.
    constexpr std::uint64_t kShotNode = 0x4000100;
    constexpr std::uint64_t kStartNode = 0x4000200;
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::copy)});
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    t.OnActionVerb(kBsa, PlugRequest(65, kStartNode, 0x77), true, false, std::string("StartBattle"));
    t.OnActionVerb(kBsa, GameRequest(121, kShotNode), true, false, std::string{});  // its shot node: plain (Fire)
    t.OnActionVerb(kBsa, GameRequest(4, kShotNode), true, false, std::string{});    // then Fly from the same node
    Request owner = GameRequest(121, 0, true);
    owner[addr::kReqHasPlug] = 1;
    BossAction a = *ActionFromRequest(owner);
    a.changed = true;
    t.Receive(kActor, BossBsa{1, 2, a, {BossChange{1, a}}}, BossVariants{{BossVariant{1, "Ice", PlacesOf(owner)}}});
    REQUIRE(t.Step(g, false, 0, kMain));
    REQUIRE(t.Step(g, true, kBlock, kMain));
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == kStartNode);  // never the node that chose Fire
    CHECK(t.Totals().variant_node_moved == 1);
    CHECK(t.Totals().variant_node_conflict == 0);
    const auto notes = t.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) {
        return n.find("another node of its own") != n.npos || n.find("its slot's last node") != n.npos;
    }));
}

namespace {
Request WithKind(Request r, std::uint32_t kind) {
    std::memcpy(r.data() + addr::kReqKind3, &kind, 4);
    return r;
}
} // namespace

TEST_CASE("native boss: row 222, the owner's places go in with the owner's place kind (run 20261124-011531)") {
    // The game's request function keeps the request's word at 0x34 with the move's places. Twinrova's 121 node asks
    // with 0; a put-in with the owner's places under the default 0x10 gave the copy no FireBullet and no IceBullet.
    BossAction a;
    a.slot = 0;
    a.verb = 121;
    const std::map<std::pair<std::int32_t, std::int32_t>, OwnAsk> none;
    const std::map<std::pair<std::int32_t, std::int32_t>, OwnAsk> by_move{{{0, 121}, OwnAsk{kNode, 0, false, false, 0}}};
    CHECK(KindFor(0x10u, by_move, a) == 0x10);         // the owner's kind first
    CHECK(KindFor(std::nullopt, by_move, a) == 0);     // else the copy's own AI's for this move
    CHECK(KindFor(std::nullopt, none, a) == addr::kKind3);  // else the game's default
    a.places[0] = coop::protocol::Vec3{1.0f, 2.0f, 3.0f};
    CHECK(ReqAt<std::uint32_t>(RequestFromAction(a, OwnAsk{kNode}, 0), addr::kReqKind3) == 0);
    CHECK(ReqAt<std::uint32_t>(RequestFromAction(a, OwnAsk{kNode}), addr::kReqKind3) == addr::kKind3);

    // The owner records each ask's kind with its variation (plain and named).
    {
        Table t;
        t.SetOn(true, true);
        t.Publish({Twinrova(Role::owner, 1)});
        Request ice = WithKind(GameRequest(121, kNode, true), 0x10);
        ice[addr::kReqHasPlug] = 1;
        t.OnActionVerb(kBsa, ice, true, false, std::string("Ice"));
        t.OnActionVerb(kBsa, WithKind(GameRequest(121, kNode, true), 0), true, false, std::string{});
        std::optional<BossVariants> v;
        REQUIRE(t.OwnerState(kActor, &v));
        REQUIRE(v);
        REQUIRE(v->recent.size() == 2);
        CHECK(v->recent[0].kind == 0x10);
        CHECK(v->recent[1].kind == 0);
    }

    // A copy: its own shot node asked plain with kind 0; the owner's plain shot (kind 0, places) and the owner's
    // 'Ice' from another node (kind 0x10) each go in with the owner's own kind.
    constexpr std::uint64_t kShotNode = 0x4000100;
    constexpr std::uint64_t kStartNode = 0x4000200;
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::copy)});
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    t.OnActionVerb(kBsa, WithKind(PlugRequest(65, kStartNode, 0x77), 0), true, false, std::string("StartBattle"));
    t.OnActionVerb(kBsa, WithKind(GameRequest(121, kShotNode), 0), true, false, std::string{});
    const Request owner_plain = WithKind(GameRequest(121, 0, true), 0);
    BossAction b = *ActionFromRequest(owner_plain);
    b.changed = true;
    BossVariant plain{1, ""};
    plain.kind = 0;
    t.Receive(kActor, BossBsa{1, 2, b, {BossChange{1, b}}}, BossVariants{{plain}});
    REQUIRE(t.Step(g, false, 0, kMain));  // the block
    REQUIRE(t.Step(g, true, kBlock, kMain));
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == kShotNode);
    CHECK(g.Get<float>(kBlock + addr::kReqPlaces) == 10.0f);
    CHECK(g.Get<std::uint32_t>(kBlock + addr::kReqKind3) == 0);  // was 0x10: no shot
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    Request owner_ice = WithKind(GameRequest(121, 0, true), 0x10);
    owner_ice[addr::kReqHasPlug] = 1;
    BossAction c = *ActionFromRequest(owner_ice);
    c.changed = true;
    BossVariant ice{2, "Ice", PlacesOf(owner_ice)};
    ice.kind = 0x10;
    t.Receive(kActor, BossBsa{2, 2, c, {BossChange{1, b}, BossChange{2, c}}}, BossVariants{{plain, ice}});
    REQUIRE(t.Step(g, false, 0, kMain));
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kReqHasPlug) == 1);
    CHECK(g.Get<float>(kBlock + addr::kReqPlaces) == 10.0f);
    CHECK(g.Get<std::uint32_t>(kBlock + addr::kReqKind3) == 0x10);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
}

TEST_CASE("native boss: row 222, with no owner's kind a put-in takes its own AI's kind of the move") {
    // An owner whose variation is not known (a plug not read as a name: no component 24 entry).
    constexpr std::uint64_t kShotNode = 0x4000100;
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::copy)});
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    t.OnActionVerb(kBsa, WithKind(GameRequest(121, kShotNode), 0), true, false, std::string{});
    BossAction b = *ActionFromRequest(GameRequest(121, 0, true));
    b.changed = true;
    t.Receive(kActor, BossBsa{1, 2, b, {BossChange{1, b}}}, std::nullopt);
    REQUIRE(t.Step(g, false, 0, kMain));
    REQUIRE(t.Step(g, true, kBlock, kMain));
    CHECK(g.Get<std::uint32_t>(kBlock + addr::kReqKind3) == 0);
}

TEST_CASE("native boss: row 222, a move made ours mid-move starts over with the owner's place kind") {
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Request owner = WithKind(GameRequest(9, 0, true), 0);
    owner[addr::kReqHasPlug] = 1;
    auto rush = ActionFromRequest(owner);
    REQUIRE(rush);
    rush->flags = 0;
    Table t;
    t.SetOn(true, true);
    t.Publish({Phantom(Role::copy)});
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false));  // its own AI: kind 0x10
    BossVariant charge{3, "Charge", PlacesOf(owner)};
    charge.kind = 0;
    t.Receive(kActor, BossBsa{3, 6, rush, {BossChange{3, *rush}}}, BossVariants{{charge}});
    REQUIRE(t.Step(g, false, 0, kMain));
    REQUIRE(t.Step(g, true, kBlock, kMain));
    CHECK(g.Get<std::uint32_t>(kBlock + addr::kReqKind3) == 0);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    t.Publish({Phantom(Role::owner)});
    g.bytes.erase(kBlock + addr::kReqVerb);
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK((g.Get<std::uint16_t>(kBlock + addr::kReqFlags) & addr::kReqStartOver) != 0);
    CHECK(g.Get<std::uint32_t>(kBlock + addr::kReqKind3) == 0);
}

TEST_CASE("native boss: row 222 (tw-222), a copy's own asks of the owner's move run, with the owner's variation") {
    // Twinrova's copy fired no Fire/IceBullet while the other game owned her: its own AI's per-frame asks of the
    // owner's ranged attack were skipped, and the owner's sparse put-ins alone never took the move to its shot.
    constexpr std::uint64_t kShotNode = 0x4000100;
    constexpr std::uint64_t kStartNode = 0x4000200;
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::copy)});
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    t.OnActionVerb(kBsa, PlugRequest(65, kStartNode, 0x77), true, false, std::string("StartBattle"));
    t.OnActionVerb(kBsa, GameRequest(121, kShotNode), true, false, std::string{});
    Request owner = GameRequest(121, 0, true);
    owner[addr::kReqHasPlug] = 1;
    BossAction a = *ActionFromRequest(owner);
    a.changed = true;
    t.Receive(kActor, BossBsa{1, 2, a, {BossChange{1, a}}}, BossVariants{{BossVariant{1, "Ice", PlacesOf(owner)}}});
    REQUIRE(t.Step(g, false, 0, kMain));  // the block
    REQUIRE(t.Step(g, true, kBlock, kMain));  // the owner's 'Ice' put in
    const std::uint64_t ice = g.Get<std::uint64_t>(kBlock + addr::kReqPlug);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    // Its own AI asks the ranged attack plain (Fire) next frame: the game runs it, renamed to the owner's 'Ice'.
    std::optional<Request> renamed;
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(121, kShotNode), false, false, std::string{}, &renamed));
    REQUIRE(renamed);
    CHECK((*renamed)[addr::kReqHasPlug] == 1);
    CHECK(ReqAt<std::uint64_t>(*renamed, addr::kReqPlug) == ice);
    CHECK(ReqAt<std::uint64_t>(*renamed, addr::kReqNode) == kShotNode);  // its own node, places and kind
    // An own ask already 'Ice': runs as it is.
    renamed.reset();
    CHECK_FALSE(t.OnActionVerb(kBsa, PlugRequest(121, kShotNode, ice), false, false, std::string("Ice"), &renamed));
    CHECK_FALSE(renamed);
    CHECK(t.Totals().copy_own_move == 2);
    // Its own AI starting the move again (changed 1) is skipped: the owner's next start would fire a second shot.
    renamed.reset();
    CHECK(t.OnActionVerb(kBsa, GameRequest(121, kShotNode), true, false, std::string{}, &renamed));
    CHECK_FALSE(renamed);
    CHECK(t.Totals().copy_own_move == 2);
    // The owner's repeat of the move is left out; another own move is still skipped.
    BossAction again = a;
    again.changed = false;
    t.Receive(kActor, BossBsa{2, 2, again, {BossChange{1, a}, BossChange{2, again}}},
              BossVariants{{{1, "Ice"}, {2, "Ice"}}});
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.Totals().owner_move_left == 1);
    CHECK(t.OnActionVerb(kBsa, GameRequest(4, kShotNode), true, false, std::string{}));
}

TEST_CASE("native boss: row 222 (tw-222), the owner's next move still goes in while the copy runs its own asks") {
    // The known risk: the copy's own asks must never hold the owner's next move (a new verb, changed 1) out.
    constexpr std::uint64_t kShotNode = 0x4000100;
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::copy)});
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    t.OnActionVerb(kBsa, GameRequest(121, kShotNode), true, false, std::string{});
    t.OnActionVerb(kBsa, GameRequest(4, kShotNode), true, false, std::string{});
    BossAction a = *ActionFromRequest(GameRequest(121, 0, true));
    a.changed = true;
    t.Receive(kActor, BossBsa{1, 2, a, {BossChange{1, a}}}, BossVariants{{BossVariant{1, ""}}});
    REQUIRE(t.Step(g, false, 0, kMain));
    REQUIRE(t.Step(g, true, kBlock, kMain));
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(121, kShotNode), false, false, std::string{}));  // runs
    BossAction fly = *ActionFromRequest(GameRequest(4, 0, true));
    fly.changed = true;
    t.Receive(kActor, BossBsa{2, 2, fly, {BossChange{1, a}, BossChange{2, fly}}}, BossVariants{{{1, ""}, {2, ""}}});
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 4);
    // Now the owner's move is Fly: the copy's own 121 is skipped again.
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.OnActionVerb(kBsa, GameRequest(121, kShotNode), false, false, std::string{}));
}

namespace {

// Steps the table until it asks nothing more; the action verbs put in, in order (their nodes in `nodes`).
std::vector<std::int32_t> PutIns(Table& t, FakeGuest& g, std::vector<std::uint64_t>* nodes = nullptr) {
    std::vector<std::int32_t> verbs;
    std::optional<CoopPuppet::Call> c = t.Step(g, false, 0, kMain);
    for (int i = 0; i < 32 && c; ++i) {
        std::uint64_t block = 0;
        if (c->function == kMain + addr::kMalloc) {
            block = kBlock;
        } else if (c->function == kMain + addr::kRequestActionVerb) {
            verbs.push_back(g.Get<std::int32_t>(kBlock + addr::kReqVerb));
            if (nodes != nullptr) {
                nodes->push_back(g.Get<std::uint64_t>(kBlock + addr::kReqNode));
            }
        } else if (c->function == kMain + addr::kSetBrainVerb) {
            const auto set = static_cast<std::int32_t>(c->x[1]);  // (as the game's function, at once)
            g.Write(c->x[0] + addr::kBsaBrainVerb, &set, 4);
        }
        c = t.Step(g, true, block, kMain);
        if (!c) {
            c = t.Step(g, false, 0, kMain);
        }
    }
    return verbs;
}

} // namespace

TEST_CASE("native boss: Twinrova resumed between moves gets the play of the move her body runs, none with her own start held") {
    constexpr std::uint64_t kShotNode = 0x4000100;
    BossAction a = *ActionFromRequest(GameRequest(121, 0, true));
    a.changed = true;
    const auto begin = [&](Table& t, FakeGuest& g) {
        const std::int32_t brain = 2;
        g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({Twinrova(Role::copy)});
        (void)t.OnActionVerb(kBsa, GameRequest(121, kShotNode), true, false, std::string{});
        t.Receive(kActor, BossBsa{1, 2, a, {BossChange{1, a}}}, BossVariants{{BossVariant{1, ""}}});
        CHECK(PutIns(t, g) == std::vector<std::int32_t>{121});
        t.NoteRefusedPlay(kActor, "Attack_End");
    };
    for (const bool session_end : {false, true}) {
        for (const bool attacking : {true, false}) {
            CAPTURE(session_end);
            CAPTURE(attacking);
            const auto ours = [&](Table& t) {
                if (session_end) {
                    t.EndSession();
                } else {
                    Boss b = Twinrova(Role::owner);
                    b.attacking = attacking;
                    t.Publish({b});
                }
                return t.TakeStartPlays();
            };
            {
                // Her AI's start of Fly (80) held, answered busy: it asks again and plays its own.
                FakeGuest g;
                Table t;
                begin(t, g);
                std::uint64_t answer = addr::kActionTaken;
                CHECK(t.OnActionVerb(kBsa, GameRequest(80, kShotNode), true, false, std::string{}, nullptr, &answer));
                CHECK(answer == addr::kActionSlotBusy);
                CHECK(ours(t).empty());
            }
            if (attacking) {
                // Answered taken (past the hold): nothing asks again, her body's move waits on its play.
                FakeGuest g;
                Table t;
                begin(t, g);
                CHECK(t.OnActionVerb(kBsa, GameRequest(80, kShotNode), true, false, std::string{}));
                const auto plays = ours(t);
                REQUIRE(plays.size() == 1);
                CHECK(plays[0].command == "Attack_End");
            }
        }
    }
}

TEST_CASE("native boss: Twinrova hand-over, a former owner's nodes are not the copy's (NEXT36)") {
    // NEXT36: a copy that kept the nodes its own AI named while it was the owner put the owner's Attack_R in through
    // them, and the attack fired no bullet (0 of 3). A role change forgets them; the copy's next own asks name them.
    constexpr std::uint64_t kOwnerNode = 0x4000300;  // its AI's node of the attack while it was the owner
    constexpr std::uint64_t kCopyNode = 0x4000400;   // its own ask as a copy (Fly, verb 4)
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::owner)});
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(121, kOwnerNode), true, false));  // ours: Attack
    t.Publish({Twinrova(Role::copy)});  // handed to player 2
    t.Receive(kActor, BossBsa{1, 6, std::nullopt, {}});
    CHECK(t.OnActionVerb(kBsa, GameRequest(4, kCopyNode), true, false));  // its own ask as a copy: skipped
    PutIns(t, g);
    BossAction attack = *ActionFromRequest(GameRequest(121, 0));
    attack.changed = true;
    t.Receive(kActor, BossBsa{2, 6, attack, {BossChange{2, attack}}});
    std::vector<std::uint64_t> nodes;
    CHECK(PutIns(t, g, &nodes) == std::vector<std::int32_t>{121});
    REQUIRE(nodes.size() == 1);
    CHECK(nodes[0] == kCopyNode);  // its node as a copy, not the one it had as the owner
}

TEST_CASE("native boss: Twinrova hand-over, a copy that stays a copy keeps its attack's node (NEXT29)") {
    // NEXT29: the owner changed from player 1 to player 3; our copy forgot its own asks and put the attack in
    // through Fly's node: no bullet. A copy that stays a copy keeps them.
    constexpr std::uint64_t kAttackNode = 0x4000300;
    constexpr std::uint64_t kFlyNode = 0x4000400;
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::copy)});
    t.Receive(kActor, BossBsa{1, 6, std::nullopt, {}});
    CHECK(t.OnActionVerb(kBsa, GameRequest(121, kAttackNode), true, false));
    CHECK(t.OnActionVerb(kBsa, GameRequest(4, kFlyNode), true, false));
    PutIns(t, g);
    t.Publish({Twinrova(Role::copy, 3)});  // handed from player 1 to player 3
    BossAction attack = *ActionFromRequest(GameRequest(121, 0));
    attack.changed = true;
    t.Receive(kActor, BossBsa{9, 6, attack, {BossChange{9, attack}}});
    std::vector<std::uint64_t> nodes;
    CHECK(PutIns(t, g, &nodes) == std::vector<std::int32_t>{121});
    REQUIRE(nodes.size() == 1);
    CHECK(nodes[0] == kAttackNode);  // its own node of the attack, not Fly's
}

TEST_CASE("native boss: Twinrova hand-over, a copy that was the owner for a while keeps its copy nodes (NEXT36b)") {
    // NEXT36b: B went copy -> owner -> copy; its nodes learnt as a copy were forgotten at the change back, and the
    // owner's Attack_L went in through its slot's last node (another move's): no IceBullet.
    constexpr std::uint64_t kAttackNode = 0x4000300;
    constexpr std::uint64_t kFlyNode = 0x4000400;
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::copy)});
    t.Receive(kActor, BossBsa{1, 6, std::nullopt, {}});
    CHECK(t.OnActionVerb(kBsa, GameRequest(121, kAttackNode), true, false));
    CHECK(t.OnActionVerb(kBsa, GameRequest(4, kFlyNode), true, false));
    PutIns(t, g);
    t.Publish({Twinrova(Role::owner)});  // a stun hands her to us
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(4, 0x4000500), true, false));  // ours: learnt as nothing
    t.Publish({Twinrova(Role::copy)});  // and back
    BossAction attack = *ActionFromRequest(GameRequest(121, 0));
    attack.changed = true;
    t.Receive(kActor, BossBsa{9, 6, attack, {BossChange{9, attack}}});
    std::vector<std::uint64_t> nodes;
    CHECK(PutIns(t, g, &nodes) == std::vector<std::int32_t>{121});
    REQUIRE(nodes.size() == 1);
    CHECK(nodes[0] == kAttackNode);  // its own node of the attack as a copy
}

TEST_CASE("native boss: Twinrova hand-over, a copy back in a brain verb names that verb's own nodes (NEXT48)") {
    // NEXT48: copy A's brain went 28 -> 65 and back; the change forgot its own asks, and the owner's next Attack_R
    // went in through its slot's last node (another move's): no bullet. Each brain verb keeps its own asks.
    constexpr std::uint64_t kAttackNode = 0x4000300;  // its own node of the attack, in brain 6
    constexpr std::uint64_t kFlyNode = 0x4000400;     // its own node of Fly, in brain 6
    constexpr std::uint64_t kOtherNode = 0x4000500;   // its own node of Fly, in brain 7
    FakeGuest g;
    std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::copy)});
    t.Receive(kActor, BossBsa{1, 6, std::nullopt, {}});
    CHECK(t.OnActionVerb(kBsa, GameRequest(121, kAttackNode), true, false));
    CHECK(t.OnActionVerb(kBsa, GameRequest(4, kFlyNode), true, false));
    PutIns(t, g);
    t.Receive(kActor, BossBsa{2, 7, std::nullopt, {BossChange{2, BossBrain{7, false}}}});  // the owner's brain 7
    PutIns(t, g);
    brain = 7;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    CHECK(t.OnActionVerb(kBsa, GameRequest(4, kOtherNode), true, false));  // learnt in brain 7
    BossAction fly = *ActionFromRequest(GameRequest(4, 0));
    fly.changed = true;
    t.Receive(kActor, BossBsa{3, 7, fly, {BossChange{3, fly}}});
    std::vector<std::uint64_t> nodes;
    CHECK(PutIns(t, g, &nodes) == std::vector<std::int32_t>{4});
    REQUIRE(nodes.size() == 1);
    CHECK(nodes[0] == kOtherNode);  // brain 7's own node, never brain 6's (row 177)
    t.Receive(kActor, BossBsa{4, 6, fly, {BossChange{4, BossBrain{6, false}}}});  // back to brain 6
    PutIns(t, g);
    brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    BossAction attack = *ActionFromRequest(GameRequest(121, 0));
    attack.changed = true;
    t.Receive(kActor, BossBsa{5, 6, attack, {BossChange{5, attack}}});
    nodes.clear();
    CHECK(PutIns(t, g, &nodes) == std::vector<std::int32_t>{121});
    REQUIRE(nodes.size() == 1);
    CHECK(nodes[0] == kAttackNode);  // brain 6's own node of the attack, not Fly's
}

TEST_CASE("native boss: Twinrova hand-over, the new copy makes every move the new owner made, not only its last") {
    // NEXT29: copy B logged 4 attacks while owner A logged 6. At a hand-over the new copy started again from the new
    // owner's first state (only its move now), so the moves it had made since its last state never played here.
    constexpr std::uint64_t kAttackNode = 0x4000300;
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::owner)});
    t.OnActionVerb(kBsa, GameRequest(121, kAttackNode), true, false);  // ours: Attack (seq 1)
    t.OnActionVerb(kBsa, GameRequest(4, kAttackNode), true, false);    // Fly (seq 2)
    auto ours = t.OwnerState(kActor);
    REQUIRE(ours);
    REQUIRE(ours->seq == 2);
    t.Publish({Twinrova(Role::copy)});  // handed to player 2
    t.OnActionVerb(kBsa, GameRequest(4, kAttackNode), true, false);  // its own AI asks as a copy: its node
    // Player 2 had both of ours, then made Attack_L (verb 122) and Attack_R (verb 121) before its first state came.
    BossAction left = *ActionFromRequest(GameRequest(122, 0));
    left.changed = true;
    BossAction right = *ActionFromRequest(GameRequest(121, 0));
    right.changed = true;
    BossBsa theirs = *ours;
    theirs.recent.push_back(BossChange{3, left});
    theirs.recent.push_back(BossChange{4, right});
    theirs.seq = 4;
    theirs.action = right;
    CHECK(ContinuesChain(*ours, theirs));
    t.Receive(kActor, theirs);
    CHECK(PutIns(t, g) == std::vector<std::int32_t>{122, 121});  // both attacks, in order
    // A new owner that had not had all of ours (its seq 2 is its own move): not this chain, a resync as before.
    BossBsa other = theirs;
    other.recent[1] = BossChange{2, left};
    CHECK_FALSE(ContinuesChain(*ours, other));
    BossBsa older = theirs;
    older.recent.erase(older.recent.begin() + 1);  // (its newest of ours missing)
    CHECK_FALSE(ContinuesChain(*ours, older));
}

TEST_CASE("native boss: Twinrova hand-over, made ours mid-move with its own AI already in another move goes on (NEXT49)") {
    // NEXT49 A 9588: made ours mid-attack, its own AI had asked Fly (80) as a copy. The attack started over as ours
    // went to every copy, then its own AI's Fly took the boss on: the copies played an attack never made (no shot).
    constexpr std::uint64_t kShotNode = 0x4000100;
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::copy)});
    (void)t.OnActionVerb(kBsa, GameRequest(121, kShotNode), true, false, std::string{});  // its node of the attack
    BossAction a = *ActionFromRequest(GameRequest(121, 0, true));
    a.changed = true;
    t.Receive(kActor, BossBsa{1, 2, a, {BossChange{1, a}}}, BossVariants{{BossVariant{1, ""}}});
    CHECK(PutIns(t, g) == std::vector<std::int32_t>{121});
    // Its AI starts Fly (80): held (answered busy, as the wrap passes `answer`), its AI waits there.
    std::uint64_t answer = addr::kActionTaken;
    CHECK(t.OnActionVerb(kBsa, GameRequest(80, kShotNode), true, false, std::string{}, nullptr, &answer));
    CHECK(answer == addr::kActionSlotBusy);
    t.Publish({Twinrova(Role::owner)});
    CHECK(PutIns(t, g).empty());  // nothing started over
    CHECK(t.Totals().owner_restarted == 0);
    CHECK(t.Totals().made_ours_own_other == 1);
    // Its own AI still in the owner's move: started over as before (row 178).
    Table same;
    same.SetOn(true, true);
    same.Publish({Twinrova(Role::copy)});
    (void)same.OnActionVerb(kBsa, GameRequest(121, kShotNode), true, false, std::string{});
    same.Receive(kActor, BossBsa{1, 2, a, {BossChange{1, a}}}, BossVariants{{BossVariant{1, ""}}});
    CHECK(PutIns(same, g) == std::vector<std::int32_t>{121});
    same.Publish({Twinrova(Role::owner)});
    CHECK(PutIns(same, g) == std::vector<std::int32_t>{121});
    CHECK(same.Totals().owner_restarted == 1);
    CHECK(PlanMadeOurs(false, std::nullopt, true, true, true, true) == MadeOurs::resume);
    CHECK(PlanMadeOurs(false, std::nullopt, true, true, true, false) == MadeOurs::restart_move);
    // Its AI's last ask taken (not held, e.g. past the cap) and another move: goes on too.
    Table taken;
    taken.SetOn(true, true);
    taken.Publish({Twinrova(Role::copy)});
    (void)taken.OnActionVerb(kBsa, GameRequest(121, kShotNode), true, false, std::string{});
    taken.Receive(kActor, BossBsa{1, 2, a, {BossChange{1, a}}}, BossVariants{{BossVariant{1, ""}}});
    CHECK(PutIns(taken, g) == std::vector<std::int32_t>{121});
    CHECK(taken.OnActionVerb(kBsa, GameRequest(80, kShotNode), true, false, std::string{}));
    taken.Publish({Twinrova(Role::owner)});
    CHECK(PutIns(taken, g).empty());
    CHECK(taken.Totals().made_ours_own_other == 1);
    // Another boss (Phantom Ganon mid RushAttack, row 178): its own AI's last ask of another move restarts as before.
    Table phantom;
    phantom.SetOn(true, true);
    phantom.Publish({Phantom(Role::copy)});
    (void)phantom.OnActionVerb(kBsa, GameRequest(9, kNode), true, false);
    BossAction rush = *ActionFromRequest(GameRequest(9, 0, true));
    rush.changed = true;
    phantom.Receive(kActor, BossBsa{1, 2, rush, {BossChange{1, rush}}});
    CHECK(PutIns(phantom, g) == std::vector<std::int32_t>{9});
    CHECK(phantom.OnActionVerb(kBsa, GameRequest(5, kNode), true, false, std::nullopt, nullptr, &answer));
    CHECK(answer == addr::kActionTaken);
    phantom.Publish({Phantom(Role::owner)});
    CHECK(PutIns(phantom, g) == std::vector<std::int32_t>{9});
    CHECK(phantom.Totals().owner_restarted == 1);
    CHECK(phantom.Totals().made_ours_own_other == 0);
}

TEST_CASE("native boss: Twinrova hand-over, a copy's own start of another move than the owner's waits (NEXT49)") {
    // NEXT49: after hand-overs the copy's own AI ran out of step: it never asked the owner's attack in the owner's
    // window, so the attack had no own asks and fired nothing. Its own start of another move is answered busy.
    constexpr std::uint64_t kShotNode = 0x4000100;
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::copy)});
    t.OnActionVerb(kBsa, GameRequest(121, kShotNode), true, false, std::string{});
    BossAction fly = *ActionFromRequest(GameRequest(80, 0, true));
    fly.changed = true;
    t.Receive(kActor, BossBsa{1, 2, fly, {BossChange{1, fly}}}, BossVariants{{BossVariant{1, ""}}});
    CHECK(PutIns(t, g) == std::vector<std::int32_t>{80});
    // The owner flies; its own AI starts the attack early: held.
    std::uint64_t answer = addr::kActionTaken;
    CHECK(t.OnActionVerb(kBsa, GameRequest(121, kShotNode), true, false, std::string{}, nullptr, &answer));
    CHECK(answer == addr::kActionSlotBusy);
    CHECK_FALSE(t.Step(g, false, 0, kMain));  // (a frame)
    CHECK(t.OnActionVerb(kBsa, GameRequest(121, kShotNode), true, false, std::string{}, nullptr, &answer));
    CHECK(answer == addr::kActionSlotBusy);
    CHECK(t.Totals().own_starts_held == 1);
    CHECK(t.Totals().own_start_reasks == 1);
    // The owner's attack comes: its start is taken now, and its own asks of the attack run (row 222).
    BossAction a = *ActionFromRequest(GameRequest(121, 0, true));
    a.changed = true;
    t.Receive(kActor, BossBsa{2, 2, a, {BossChange{1, fly}, BossChange{2, a}}}, BossVariants{{{1, ""}, {2, ""}}});
    CHECK(PutIns(t, g) == std::vector<std::int32_t>{121});
    CHECK(t.OnActionVerb(kBsa, GameRequest(121, kShotNode), true, false, std::string{}, nullptr, &answer));
    CHECK(answer == addr::kActionTaken);
    CHECK(t.Totals().own_start_holds_met == 1);
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(121, kShotNode), false, false, std::string{}, nullptr, &answer));
    // A hold never stalls it: past kOwnStartHoldSteps its start is taken as before.
    CHECK(t.OnActionVerb(kBsa, GameRequest(4, kShotNode), true, false, std::string{}, nullptr, &answer));
    CHECK(answer == addr::kActionSlotBusy);
    for (std::uint64_t i = 0; i < Table::kOwnStartHoldSteps; ++i) {
        (void)t.Step(g, false, 0, kMain);
    }
    CHECK(t.OnActionVerb(kBsa, GameRequest(4, kShotNode), true, false, std::string{}, nullptr, &answer));
    CHECK(answer == addr::kActionTaken);
    CHECK(t.Totals().own_start_holds_capped == 1);
    // Another boss's copy is not held.
    Table other;
    other.SetOn(true, true);
    other.Publish({Phantom(Role::copy)});
    other.OnActionVerb(kBsa, GameRequest(9, kNode), true, false);
    BossAction rush = *ActionFromRequest(GameRequest(9, 0, true));
    rush.changed = true;
    other.Receive(kActor, BossBsa{1, 6, rush, {BossChange{1, rush}}});
    (void)PutIns(other, g);
    CHECK(other.OnActionVerb(kBsa, GameRequest(5, kNode), true, false, std::nullopt, nullptr, &answer));
    CHECK(answer == addr::kActionTaken);
}

TEST_CASE("native boss: Twinrova hand-over, the own asks follow the brain verb the game is in, also in its own time") {
    // (Phase 6: the own time here is our event's after-time; design-boss-rally-0151 P-A took the rally's answer out.)
    constexpr std::uint64_t kAttackNode = 0x4000300;  // its own node of the attack, in brain 6
    constexpr std::uint64_t kFlyNode = 0x4000400;
    constexpr std::uint64_t kStunNode = 0x4000500;  // a node of brain 65 that asks the same verb
    FakeGuest g;
    std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::copy)});
    t.Receive(kActor, BossBsa{1, 6, std::nullopt, {}});
    CHECK(t.OnActionVerb(kBsa, GameRequest(121, kAttackNode), true, false, std::nullopt, nullptr, nullptr, 6));
    PutIns(t, g);
    // Its own time: its own AI goes to brain 65 and asks the verb there through another node (run by the game).
    t.SetEvent(true);
    t.SetEvent(false);
    brain = 65;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(121, kStunNode), true, false, std::nullopt, nullptr, nullptr, 65));
    PutIns(t, g);
    brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    for (std::uint64_t i = 0; i <= Table::kAfterEventSteps; ++i) {
        PutIns(t, g);
    }
    BossAction attack = *ActionFromRequest(GameRequest(121, 0));
    attack.changed = true;
    t.Receive(kActor, BossBsa{2, 6, attack, {BossChange{2, attack}}});
    std::vector<std::uint64_t> nodes;
    CHECK(PutIns(t, g, &nodes) == std::vector<std::int32_t>{121});
    REQUIRE(nodes.size() == 1);
    CHECK(nodes[0] == kAttackNode);  // brain 6's own, not brain 65's
    // As the owner: a brain request the game puts off (main+0x6733b0, not forced) is no change.
    CHECK(t.OnActionVerb(kBsa, GameRequest(4, kFlyNode), true, false, std::nullopt, nullptr, nullptr, 6));
    t.Publish({Twinrova(Role::owner)});
    CHECK_FALSE(t.OnBrainVerb(kBsa, 7, false, false));  // (the game stays in 6)
    PutIns(t, g);
    t.Publish({Twinrova(Role::copy)});
    BossAction fly = *ActionFromRequest(GameRequest(4, 0));
    fly.changed = true;
    t.Receive(kActor, BossBsa{20, 6, fly, {BossChange{20, fly}}});
    PutIns(t, g);
    nodes.clear();
    t.Receive(kActor, BossBsa{21, 6, attack, {BossChange{20, fly}, BossChange{21, attack}}});
    CHECK(PutIns(t, g, &nodes) == std::vector<std::int32_t>{121});
    REQUIRE(nodes.size() == 1);
    CHECK(nodes[0] == kAttackNode);  // not its last ask's (Fly)
}

TEST_CASE("native boss: Twinrova hand-over, a held start its AI left is no hold any more") {
    constexpr std::uint64_t kShotNode = 0x4000100;
    BossAction a = *ActionFromRequest(GameRequest(121, 0, true));
    a.changed = true;
    const auto begin = [&](Table& t, FakeGuest& g) {
        const std::int32_t brain = 2;
        g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
        t.SetOn(true, true);
        t.Publish({Twinrova(Role::copy)});
        (void)t.OnActionVerb(kBsa, GameRequest(121, kShotNode), true, false, std::string{});
        t.Receive(kActor, BossBsa{1, 2, a, {BossChange{1, a}}}, BossVariants{{BossVariant{1, ""}}});
        CHECK(PutIns(t, g) == std::vector<std::int32_t>{121});
        std::uint64_t answer = addr::kActionTaken;
        CHECK(t.OnActionVerb(kBsa, GameRequest(80, kShotNode), true, false, std::string{}, nullptr, &answer));
        CHECK(answer == addr::kActionSlotBusy);
        CHECK(t.Totals().own_starts_held == 1);
    };
    std::uint64_t answer = addr::kActionTaken;
    {
        // Its AI asks the owner's move on: made ours, that move starts over (row 178), as with no hold.
        FakeGuest g;
        Table t;
        begin(t, g);
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(121, kShotNode), false, false, std::string{}, nullptr, &answer));
        t.Publish({Twinrova(Role::owner)});
        CHECK(PutIns(t, g) == std::vector<std::int32_t>{121});
        CHECK(t.Totals().made_ours_own_other == 0);
    }
    {
        // The owner's new brain verb: what its AI waited to start in the old one says nothing.
        FakeGuest g;
        Table t;
        begin(t, g);
        const BossChange brain3{2, BossBrain{3, true}};
        t.Receive(kActor, BossBsa{2, 3, a, {BossChange{1, a}, brain3}}, BossVariants{{BossVariant{1, ""}}});
        CHECK(PutIns(t, g).empty());
        CHECK(g.Get<std::int32_t>(kBsa + addr::kBsaBrainVerb) == 3);
        t.Publish({Twinrova(Role::owner)});
        CHECK(PutIns(t, g) == std::vector<std::int32_t>{121});
        CHECK(t.Totals().made_ours_own_other == 0);
    }
    {
        // Asked no more, and the same start much later: held anew, not answered by the old hold's cap.
        FakeGuest g;
        Table t;
        begin(t, g);
        for (std::uint64_t i = 0; i < Table::kOwnStartLapseSteps + 2; ++i) {
            PutIns(t, g);
        }
        CHECK(t.OnActionVerb(kBsa, GameRequest(80, kShotNode), true, false, std::string{}, nullptr, &answer));
        CHECK(answer == addr::kActionSlotBusy);
        CHECK(t.Totals().own_starts_held == 2);
        CHECK(t.Totals().own_start_holds_capped == 0);
    }
}

TEST_CASE("native boss: phase 6: a hit, a shot and a stun keep the owner's place, our event and a death leave it (row 347)") {
    using V = std::vector<std::uint64_t>;
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.CopiesLeavingPlace().empty());
    // A seed or nut near her, a hit that took no life, her own stun here: no own time, her place her owner's.
    t.NoteOwnHit(kActor, true);
    t.NoteOwnHit(kActor);
    t.NoteOwnHit(kActor, false, true);
    CHECK(t.CopiesRunningOwn().empty());
    CHECK(t.CopiesLeavingPlace().empty());
    // Our event: both, and for its short time after.
    t.SetEvent(true);
    CHECK(t.CopiesLeavingPlace() == V{kActor});
    t.SetEvent(false);
    CHECK(t.CopiesLeavingPlace() == V{kActor});
    for (std::uint64_t i = 0; i <= Table::kAfterEventSteps; ++i) {
        (void)t.Step(g, false, 0, kMain);
    }
    CHECK(t.CopiesLeavingPlace().empty());
    // Its death: both.
    t.SetDying({"Enemy_DungeonBoss_Gohma"});
    CHECK(t.CopiesLeavingPlace() == V{kActor});
    CHECK(t.CopiesRunningOwn() == V{kActor});
    // Our own boss is never named.
    Table mine;
    mine.SetOn(true, true);
    mine.Publish({Gohma(Role::owner)});
    mine.NoteOwnHit(kActor, false, true);
    CHECK(mine.CopiesLeavingPlace().empty());
    CHECK(mine.CopiesRunningOwn().empty());
}

TEST_CASE("native boss: boss-3p G1: the session ends mid-fight: each copy is made ours as a hand-over, not left waiting") {
    // boss-3p-audit G1: the session ended with our game in its scene (we left, the server dropped, the host's game
    // crashed: every guest). Publish({}) dropped every copy with no plan: a copy whose own AI's last ask was another
    // move (skipped, answered as taken) kept waiting for the end of a move its body never ran (row 149, row 361).
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto fly = ActionFromRequest(GameRequest(7, 0));
    REQUIRE(fly);
    fly->flags = 0;
    const auto copy = [](bool attacking) {
        Boss b = Phantom(Role::copy);
        b.attacking = attacking;
        b.animation = "Fly";
        return b;
    };
    const auto put_fly = [&](Table& t) {
        t.Receive(kActor, BossBsa{3, 6, fly, {}});
        REQUIRE(t.Step(g, false, 0, kMain));  // (its block first)
        REQUIRE(t.Step(g, true, kBlock, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
    };
    const auto session_end = [](Table& t) {
        t.EndSession();
        t.Publish({});  // (coop_objects.cpp's Share: the second Publish({}) keeps what is still to call)
    };
    {
        // Its AI asked Fly, then its spear (skipped) while the owner's Fly ran: it chooses again, once, then is gone.
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({copy(false)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
        put_fly(t);
        CHECK(t.OnActionVerb(kBsa, GameRequest(116, kNode), true, false));  // skipped: answered as taken
        session_end(t);
        auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(c->x[0] == kBsa);
        CHECK(c->x[1] == 6u);
        CHECK(c->x[2] == 1u);
        CHECK_FALSE(t.OnBrainVerb(kBsa, brain, true, true));  // (our own call: the game runs it)
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.Totals().owner_rechosen == 1);
        CHECK(t.Totals().session_end_copies == 1);
        CHECK_FALSE(t.Step(g, false, 0, kMain));  // forgotten: nothing more
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(116, kNode), true, false));  // its own AI runs it now
    }
    {
        // Its AI's last ask was the owner's Fly (no attack, boss turns): it goes on, nothing asked.
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({copy(false)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
        put_fly(t);
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), false, false));
        session_end(t);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK(t.Totals().session_end_copies == 0);
    }
    {
        // Mid-attack, its own node known: the move starts over as ours (row 178), then it is gone.
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({copy(true)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
        put_fly(t);
        session_end(t);
        auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kRequestActionVerb);
        CHECK(c->x[0] == kBsa);
        CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
        CHECK(t.Totals().owner_restarted == 1);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    {
        // Its own time (our event's after-time; phase 6: no more our hit's): its own AI ran its body: left as it is.
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({copy(false)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
        put_fly(t);
        t.SetEvent(true);
        t.SetEvent(false);
        session_end(t);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK(t.Totals().session_end_copies == 0);
    }
    {
        // Its call never made (the frame's calls ran out, or its game left the scene): dropped after a moment.
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({copy(false)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
        put_fly(t);
        CHECK(t.OnActionVerb(kBsa, GameRequest(116, kNode), true, false));
        session_end(t);
        std::uint64_t asked = 0;
        for (std::uint64_t i = 0; i < Table::kReleasedSteps + 5; ++i) {
            if (t.Step(g, false, 0, kMain)) {
                ++asked;
            }
        }
        CHECK(asked >= 1);
        CHECK(asked <= Table::kReleasedSteps + 1);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK(t.Totals().owner_rechosen == 0);
    }
}
// Twinrova hand-over (coop_boss_shots.h): her bullets' wakes are read, sent by the owner and counted by a copy. Nothing
// of the game is written.
#include "coop_boss_shots.h"

namespace {

namespace bs = CoopBossShots;

constexpr std::uint64_t kShotMain = 0x80020000;
constexpr std::uint64_t kTwinrova = 0x1000000;
constexpr std::uint64_t kRequestOff = 0x1000, kActorOff = 0x2000, kNameOff = 0x3000;
constexpr const char* kFire = "Twinrova_Bullet_FireBullet";
constexpr const char* kIce = "Twinrova_Bullet_IceBullet";
constexpr const char* kTwinScene = "TwinrovaStage";

template <typename T>
void PutAt(FakeGuest& g, std::uint64_t at, T v) {
    g.Write(at, &v, sizeof v);
}

void PutState(FakeGuest& g, std::uint64_t actor, std::uint32_t state) {
    PutAt(g, actor + bs::addr::kActorState, state);
}

void PutActor(FakeGuest& g, std::uint64_t actor, const std::string& name, std::uint32_t state) {
    PutAt(g, actor, kShotMain + CoopPuppet::addr::kActorVtable);
    PutAt(g, actor + CoopPuppet::addr::kActorName, actor + kNameOff);
    g.Write(actor + kNameOff, name.c_str(), name.size() + 1);
    PutState(g, actor, state);
}

// A kept bullet as the game makes it: its handle at `handle` names a request whose +8 is the actor, state 3.
std::uint64_t PutBullet(FakeGuest& g, bs::Table& t, std::uint64_t handle, const char* name) {
    const std::uint64_t request = handle + kRequestOff, actor = handle + kActorOff;
    PutAt(g, handle, request);
    PutAt(g, request + bs::addr::kRequestActor, actor);
    PutActor(g, actor, name, bs::addr::kStateKept);
    t.KeepBullet(handle, name);
    return actor;
}

// A frame: no call is asked and nothing of the game is written, whatever it finds.
void Frame(bs::Table& t, FakeGuest& g, std::uint64_t now_us) {
    const auto before = g.bytes;
    CHECK_FALSE(t.Step(g, false, 0, kShotMain, now_us));
    CHECK((g.bytes == before));
}

bs::Member TwinMember(bs::Role role, std::uint8_t owner, std::uint16_t epoch = 1) {
    return {kTwinrova, role, owner, "Enemy_DungeonBoss_Twinrova", epoch};
}

void List(bs::Table& t, const bs::Member& m, std::string_view scene = kTwinScene) { t.Publish({&m, 1}, scene); }

bs::BossShots Shots(std::uint32_t seq, std::vector<std::pair<std::uint32_t, const char*>> awake) {
    bs::BossShots out;
    out.seq = seq;
    for (const auto& [s, name] : awake) {
        out.recent.push_back({s, name, {1.0f, 2.0f, 3.0f}});
    }
    return out;
}

}  // namespace

TEST_CASE("boss shots: a woken bullet counts as a shot") {
    bs::Table t;
    t.SetOn(true);
    FakeGuest g;
    const std::uint64_t fire = PutBullet(g, t, 0x7000000, kFire);
    PutBullet(g, t, 0x7100000, kIce);
    List(t, TwinMember(bs::Role::owner, 1));
    Frame(t, g, 1000);
    CHECK_FALSE(t.OwnerShots(kTwinrova, 1000));  // (kept bullets: no shot yet)
    // Her AI wakes the kept fire bullet (state 3 to 4), with no create: one shot, sent with its place.
    PutState(g, fire, bs::addr::kStateAwake);
    const coop::protocol::Vec3 at{8.5f, 151.0f, -149.5f};
    g.Write(fire + bs::addr::kActorPosition, at.data(), sizeof at);
    Frame(t, g, 2000);
    Frame(t, g, 3000);  // (still awake: the same shot)
    auto shots = t.OwnerShots(kTwinrova, 3000);
    REQUIRE(shots);
    CHECK(shots->seq == 1);
    REQUIRE(shots->recent.size() == 1);
    CHECK(shots->recent[0] == bs::BossShot{1, kFire, at});
    CHECK(t.GetCounts().owner_kept == 1);
    // It ends (asleep, 6): an empty list for kKeepUs, then nothing. Woken again from there, a second shot.
    PutState(g, fire, bs::addr::kStateAsleep);
    Frame(t, g, 4000);
    shots = t.OwnerShots(kTwinrova, 4000 + bs::Table::kKeepUs);
    REQUIRE(shots);
    CHECK(shots->recent.empty());
    CHECK_FALSE(t.OwnerShots(kTwinrova, 4001 + bs::Table::kKeepUs));
    PutState(g, fire, bs::addr::kStateAwake);
    Frame(t, g, 900000);
    shots = t.OwnerShots(kTwinrova, 900000);
    REQUIRE(shots);
    CHECK(shots->recent.at(0).seq == 2);
    CHECK(t.GetCounts().owner_kept == 2);
}

// #374 (check-376-374-v4): a bullet asleep after its flight (state 6) is the game's own to wake again. On every side it
// counts as a new shot each time it wakes from 3 or from 6, and nothing is left waiting on it.
TEST_CASE("check-376-374: a bullet woken again from asleep (6) is a new shot on the owner and on a copy, every time") {
    for (const bs::Role role : {bs::Role::owner, bs::Role::copy}) {
        CAPTURE(static_cast<int>(role));
        bs::Table t;
        t.SetOn(true);
        FakeGuest g;
        const std::uint64_t ice = PutBullet(g, t, 0x7000000, kIce);
        List(t, TwinMember(role, role == bs::Role::owner ? 1 : 2));
        std::uint64_t now = 1000;
        Frame(t, g, now);
        std::uint32_t seq = 0;
        for (int flight = 1; flight <= 4; ++flight) {
            PutState(g, ice, bs::addr::kStateAwake);  // 3 the first time, 6 after
            Frame(t, g, now += 1000);
            if (role == bs::Role::copy) {
                ++seq;
                t.Receive(kTwinrova, Shots(seq, {{seq, kIce}}), now += 1000);
            }
            PutState(g, ice, bs::addr::kStateAsleep);
            Frame(t, g, now += 1000);
        }
        Frame(t, g, now += bs::Table::kPairUs + 1);
        const bs::Counts c = t.GetCounts();
        CHECK(t.Bullets() == 1);
        CHECK(c.lost == 0);
        if (role == bs::Role::owner) {
            CHECK(c.owner_kept == 4);
            const auto shots = t.OwnerShots(kTwinrova, now - bs::Table::kPairUs);
            REQUIRE(shots);
            CHECK(shots->seq == 4);
            CHECK(shots->recent.empty());  // asleep: no bullet of ours in flight
        } else {
            CHECK(c.own == 4);
            CHECK(c.seen == 4);
            CHECK(c.paired == 4);
            CHECK(c.missing == 0);
            CHECK(c.extra == 0);
        }
    }
}

TEST_CASE("check-376-374: the probe notes each state change of a bullet while she is listed, with its side") {
    const auto probes = [](bs::Table& t) {
        std::vector<std::string> out;
        for (std::string& n : t.TakeNotes()) {
            if (n.starts_with("twinrova bullet ")) {
                out.push_back(std::move(n));
            }
        }
        return out;
    };
    bs::Table t;
    t.SetOn(true);
    FakeGuest g;
    PutBullet(g, t, 0x7000000, kFire);
    const std::uint64_t ice = PutBullet(g, t, 0x7100000, kIce);
    // Not listed yet (her intro, or solo): read, never noted.
    Frame(t, g, 1000);
    PutState(g, ice, bs::addr::kStateAwake);
    Frame(t, g, 2000);
    CHECK(probes(t).empty());
    List(t, TwinMember(bs::Role::copy, 2));
    Frame(t, g, 3000);  // (no change since the last read: nothing)
    CHECK(probes(t).empty());
    PutState(g, ice, bs::addr::kStateAsleep);
    Frame(t, g, 4000);
    PutState(g, ice, bs::addr::kStateAwake);
    Frame(t, g, 5000);
    CHECK(probes(t) == std::vector<std::string>{
                           "twinrova bullet id=2 name=Twinrova_Bullet_IceBullet state=6 side=copy",
                           "twinrova bullet id=2 name=Twinrova_Bullet_IceBullet state=4 side=copy"});
    // Made ours: the side follows. A bullet whose actor is another's now is noted gone, once.
    List(t, TwinMember(bs::Role::owner, 1, 2));
    PutState(g, ice, bs::addr::kStateAsleep);
    Frame(t, g, 6000);
    g.Write(ice + kNameOff, "Enemy_Other", 12);
    Frame(t, g, 7000);
    Frame(t, g, 8000);
    CHECK(probes(t) == std::vector<std::string>{
                           "twinrova bullet id=2 name=Twinrova_Bullet_IceBullet state=6 side=owner",
                           "twinrova bullet id=2 name=Twinrova_Bullet_IceBullet state=gone side=owner"});
    CHECK(t.Bullets() == 1);
}

TEST_CASE("boss shots: a copy counts the owner's shots against its own AI's wakes, and writes nothing") {
    bs::Table t;
    t.SetOn(true);
    FakeGuest g;
    const std::uint64_t ice = PutBullet(g, t, 0x7000000, kIce);
    const std::uint64_t fire = PutBullet(g, t, 0x7100000, kFire);
    List(t, TwinMember(bs::Role::copy, 2));
    // Our AI first, the owner's first sample 0.1 s later: one pair. (Frame checks that nothing is written.)
    Frame(t, g, 1000);
    PutState(g, fire, bs::addr::kStateAwake);
    Frame(t, g, 2000);
    CHECK(t.GetCounts().own == 1);
    t.Receive(kTwinrova, Shots(1, {{1, kFire}}), 100000);
    CHECK(t.GetCounts().seen == 1);
    CHECK(t.GetCounts().paired == 1);
    // The same list at every walk, and it in flight: nothing more.
    t.Receive(kTwinrova, Shots(1, {{1, kFire}}), 110000);
    Frame(t, g, 120000);
    CHECK(t.GetCounts().seen == 1);
    // The owner's first, ours within kPairUs: a pair too. Another name is not one.
    PutState(g, fire, bs::addr::kStateAsleep);
    Frame(t, g, 200000);
    t.Receive(kTwinrova, Shots(2, {{2, kFire}}), 300000);
    PutState(g, ice, bs::addr::kStateAwake);
    Frame(t, g, 400000);
    CHECK(t.GetCounts().paired == 1);
    PutState(g, fire, bs::addr::kStateAwake);
    Frame(t, g, 500000);
    CHECK(t.GetCounts().paired == 2);
    // The ice bullet had no shot of the owner's. The owner's third has no bullet here, and its fourth began and ended
    // between two samples.
    Frame(t, g, 400001 + bs::Table::kPairUs);
    CHECK(t.GetCounts().extra == 1);
    t.Receive(kTwinrova, Shots(4, {{3, kIce}}), 3000000);
    CHECK(t.GetCounts().unseen == 1);
    Frame(t, g, 3000000 + bs::Table::kPairUs);
    CHECK(t.GetCounts().missing == 0);
    Frame(t, g, 3000001 + bs::Table::kPairUs);
    CHECK(t.GetCounts().missing == 1);
    CHECK(t.GetCounts().own == 3);
    CHECK(t.GetCounts().owner_kept == 0);
    CHECK_FALSE(t.OwnerShots(kTwinrova, 3000001));
}

TEST_CASE("boss shots: a copy of an owner that sends none counts none of its own as extra") {
    bs::Table t;
    t.SetOn(true);
    FakeGuest g;
    const std::uint64_t fire = PutBullet(g, t, 0x7000000, kFire);
    List(t, TwinMember(bs::Role::copy, 2));
    Frame(t, g, 1000);
    PutState(g, fire, bs::addr::kStateAwake);
    Frame(t, g, 2000);
    Frame(t, g, 2001 + bs::Table::kPairUs);
    CHECK(t.GetCounts().own == 1);
    CHECK(t.GetCounts().extra == 0);
}

TEST_CASE("boss shots: a list that comes late doubles no shot") {
    bs::Table t;
    t.SetOn(true);
    FakeGuest g;
    PutBullet(g, t, 0x7000000, kFire);
    List(t, TwinMember(bs::Role::copy, 2));
    t.Receive(kTwinrova, Shots(5, {{5, kFire}}), 1000);  // (a late join: what it fired before is past)
    CHECK(t.GetCounts().seen == 1);
    CHECK(t.GetCounts().unseen == 0);
    t.Receive(kTwinrova, Shots(6, {{5, kFire}, {6, kFire}}), 2000);
    CHECK(t.GetCounts().seen == 2);
    t.Receive(kTwinrova, Shots(5, {{5, kFire}}), 3000);
    t.Receive(kTwinrova, Shots(6, {{6, kFire}}), 4000);
    CHECK(t.GetCounts().seen == 2);
    CHECK(t.GetCounts().restarts == 0);
    // Another ownership counts from its own first list, lower or not, also of the same player.
    List(t, TwinMember(bs::Role::copy, 2, 3));
    CHECK(t.GetCounts().restarts == 1);
    t.Receive(kTwinrova, Shots(1, {{1, kFire}}), 5000);
    CHECK(t.GetCounts().seen == 3);
}

TEST_CASE("boss shots: a hand-over starts again and the seq never goes back") {
    bs::Table t;
    t.SetOn(true);
    FakeGuest g;
    const std::uint64_t fire = PutBullet(g, t, 0x7000000, kFire);
    // A bullet named something else, or a create with no handle, is not kept.
    t.KeepBullet(0x7300000, "Enemy_Keese");
    t.KeepBullet(0, kIce);
    CHECK(t.Bullets() == 1);
    List(t, TwinMember(bs::Role::copy, 2));
    Frame(t, g, 1000);
    PutState(g, fire, bs::addr::kStateAwake);
    Frame(t, g, 2000);
    // Ours now. The bullet in flight finishes on its own and is no shot. The next wake is.
    List(t, TwinMember(bs::Role::owner, 1, 2));
    CHECK(t.GetCounts().restarts == 1);
    Frame(t, g, 3000);
    CHECK_FALSE(t.OwnerShots(kTwinrova, 3000));
    PutState(g, fire, bs::addr::kStateAsleep);
    Frame(t, g, 4000);
    CHECK_FALSE(t.OwnerShots(kTwinrova, 4000));
    PutState(g, fire, bs::addr::kStateAwake);
    Frame(t, g, 5000);
    auto shots = t.OwnerShots(kTwinrova, 5000);
    REQUIRE(shots);
    CHECK(shots->recent.at(0).seq == 1);
    // Away and back: the next wake is the second, and the list never holds a seq above its own.
    List(t, TwinMember(bs::Role::copy, 2, 3));
    List(t, TwinMember(bs::Role::owner, 1, 4));
    Frame(t, g, 6000);
    CHECK_FALSE(t.OwnerShots(kTwinrova, 6000));
    PutState(g, fire, bs::addr::kStateAsleep);
    Frame(t, g, 7000);
    PutState(g, fire, bs::addr::kStateAwake);
    Frame(t, g, 8000);
    shots = t.OwnerShots(kTwinrova, 8000);
    REQUIRE(shots);
    CHECK(shots->seq == 2);
    CHECK(shots->recent.at(0).seq == 2);
    // A new game process drops every bullet.
    t.Reset();
    CHECK(t.Bullets() == 0);
    List(t, TwinMember(bs::Role::owner, 1));
    Frame(t, g, 9000);
    CHECK(t.GetCounts().owner_kept == 2);
}

TEST_CASE("boss shots: an actor that is not the bullet is never used") {
    bs::Table t;
    t.SetOn(true);
    FakeGuest g;
    List(t, TwinMember(bs::Role::owner, 1));
    const std::uint64_t handle = 0x7000000, actor = handle + kActorOff;
    // Kept, then awake, twice: a shot each time if it were taken for hers.
    const auto counted = [&] {
        for (int i = 0; i < 2; ++i) {
            PutState(g, actor, bs::addr::kStateKept);
            Frame(t, g, 1000);
            PutState(g, actor, bs::addr::kStateAwake);
            Frame(t, g, 2000);
        }
        return t.GetCounts().owner_kept;
    };
    // At the create, the slot still names another actor: another name, a longer one, another class, none yet.
    PutBullet(g, t, handle, kFire);
    PutActor(g, actor, "Enemy_Keese", bs::addr::kStateAwake);
    CHECK(counted() == 0);
    PutActor(g, actor, "Twinrova_Bullet_FireBulletX", bs::addr::kStateAwake);
    CHECK(counted() == 0);
    PutActor(g, actor, kFire, bs::addr::kStateAwake);
    PutAt(g, actor, kShotMain + 0x1234);
    CHECK(counted() == 0);
    PutActor(g, actor, kFire, bs::addr::kStateAwake);
    PutAt(g, actor + CoopPuppet::addr::kActorName, std::uint64_t{0});
    CHECK(counted() == 0);
    CHECK(t.Bullets() == 1);  // (looked for all along)
    // Then itself.
    PutActor(g, actor, kFire, bs::addr::kStateKept);
    CHECK(counted() == 2);
    // Kept, then its memory is another actor's, live (every live actor is in state 4): dropped, for good.
    PutState(g, actor, bs::addr::kStateKept);
    Frame(t, g, 3000);
    PutActor(g, actor, "Enemy_Keese", bs::addr::kStateAwake);
    Frame(t, g, 4000);
    CHECK(t.Bullets() == 0);
    CHECK(t.GetCounts().lost == 1);
    PutActor(g, actor, kFire, bs::addr::kStateKept);
    CHECK(counted() == 2);
    // Being deleted, freed, or of another class: dropped as well, and one in flight ends.
    for (int way = 0; way < 3; ++way) {
        CAPTURE(way);
        bs::Table u;
        u.SetOn(true);
        FakeGuest h;
        const std::uint64_t a = PutBullet(h, u, handle, kFire);
        List(u, TwinMember(bs::Role::owner, 1));
        Frame(u, h, 1000);
        PutState(h, a, bs::addr::kStateAwake);
        Frame(u, h, 2000);
        REQUIRE(u.OwnerShots(kTwinrova, 2000));
        if (way == 0) {
            PutState(h, a, bs::addr::kStateGoneFirst);
        } else if (way == 1) {
            PutAt(h, a, std::uint64_t{0});
        } else {
            PutAt(h, a, kShotMain + 0x1234);
        }
        Frame(u, h, 3000);
        CHECK(u.Bullets() == 0);
        const auto shots = u.OwnerShots(kTwinrova, 3000);
        REQUIRE(shots);
        CHECK(shots->recent.empty());
    }
}

TEST_CASE("boss shots: a create whose actor never comes is dropped") {
    bs::Table t;
    t.SetOn(true);
    FakeGuest g;
    t.KeepBullet(0x7000000, kFire);
    Frame(t, g, 1000);
    Frame(t, g, 1000 + bs::Table::kReadUs);
    CHECK(t.Bullets() == 1);
    Frame(t, g, 1001 + bs::Table::kReadUs);
    CHECK(t.Bullets() == 0);
}

TEST_CASE("boss shots: one slot used for two bullets keeps both, and one actor is one bullet") {
    bs::Table t;
    t.SetOn(true);
    FakeGuest g;
    const std::uint64_t handle = 0x7000000;
    const std::uint64_t first = PutBullet(g, t, handle, kFire);
    List(t, TwinMember(bs::Role::owner, 1));
    Frame(t, g, 1000);
    // The same slot for the next create, which names the first one's actor until the game writes it.
    t.KeepBullet(handle, kFire);
    CHECK(t.Bullets() == 2);
    Frame(t, g, 2000);
    PutState(g, first, bs::addr::kStateAwake);
    Frame(t, g, 3000);
    CHECK(t.GetCounts().owner_kept == 1);
    const std::uint64_t second = 0x7800000;
    PutActor(g, second, kFire, bs::addr::kStateKept);
    PutAt(g, handle + kRequestOff + bs::addr::kRequestActor, second);
    Frame(t, g, 4000);
    PutState(g, second, bs::addr::kStateAwake);
    Frame(t, g, 5000);
    CHECK(t.GetCounts().owner_kept == 2);
    const auto shots = t.OwnerShots(kTwinrova, 5000);
    REQUIRE(shots);
    CHECK(shots->recent.size() == 2);
}

TEST_CASE("boss shots: her room left in either phase drops its bullets") {
    for (const char* boss : {"Enemy_DungeonBoss_Twinrova", "Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Kotake"}) {
        CAPTURE(boss);
        bs::Table t;
        t.SetOn(true);
        FakeGuest g;
        PutBullet(g, t, 0x7000000, kFire);
        List(t, bs::Member{0x2000000, bs::Role::copy, 2, boss, 1});
        Frame(t, g, 1000);
        // None listed for a while in the same scene (the merge, a walk that missed her): they stay.
        t.Publish({}, kTwinScene);
        CHECK(t.Bullets() == 1);
        // Another scene: the old room's go, though their memory still reads as bullets. One made since stays.
        const std::uint64_t made = PutBullet(g, t, 0x7400000, kFire);
        t.Publish({}, "OtherStage");
        CHECK(t.Bullets() == 1);
        List(t, TwinMember(bs::Role::owner, 1), "OtherStage");
        Frame(t, g, 2000);
        PutState(g, made, bs::addr::kStateAwake);
        PutState(g, 0x7000000 + kActorOff, bs::addr::kStateAwake);
        Frame(t, g, 3000);
        CHECK(t.GetCounts().owner_kept == 1);
    }
    // A boss of another room is none of hers.
    bs::Table t;
    t.SetOn(true);
    FakeGuest g;
    PutBullet(g, t, 0x7000000, kFire);
    List(t, bs::Member{0x2000000, bs::Role::copy, 2, "Enemy_DungeonBoss_Gohma", 1}, "Elsewhere");
    t.Publish({}, kTwinScene);
    CHECK(t.Bullets() == 1);
}

TEST_CASE("boss shots: a leave and a rejoin in her room keep the bullets and forget the shots") {
    bs::Table t;
    t.SetOn(true);
    FakeGuest g;
    const std::uint64_t fire = PutBullet(g, t, 0x7000000, kFire);
    const std::uint64_t ice = PutBullet(g, t, 0x7100000, kIce);
    List(t, TwinMember(bs::Role::owner, 1));
    Frame(t, g, 1000);
    PutState(g, fire, bs::addr::kStateAwake);
    Frame(t, g, 2000);
    REQUIRE(t.OwnerShots(kTwinrova, 2000));
    t.Leave();
    CHECK_FALSE(t.OwnerShots(kTwinrova, 2000));
    // Solo in her room: her AI fires, nothing is counted.
    PutState(g, fire, bs::addr::kStateAsleep);
    Frame(t, g, 3000);
    PutState(g, ice, bs::addr::kStateAwake);
    Frame(t, g, 4000);
    CHECK(t.GetCounts().owner_kept == 1);
    // Back in the same room: no new creates. The ice bullet in flight is no shot. The next wake is, with a seq above
    // the last session's.
    List(t, TwinMember(bs::Role::owner, 1));
    Frame(t, g, 5000);
    CHECK_FALSE(t.OwnerShots(kTwinrova, 5000));
    PutState(g, fire, bs::addr::kStateAwake);
    Frame(t, g, 6000);
    const auto shots = t.OwnerShots(kTwinrova, 6000);
    REQUIRE(shots);
    CHECK(shots->seq == 2);
    REQUIRE(shots->recent.size() == 1);
    CHECK(shots->recent[0].name == kFire);
    // Left in solo instead: the actors go, and the bullets with them.
    t.Leave();
    PutState(g, fire, bs::addr::kStateGoneFirst);
    PutAt(g, ice, std::uint64_t{0});
    Frame(t, g, 7000);
    CHECK(t.Bullets() == 0);
    // A rejoin as a copy starts with the owner's first list.
    const std::uint64_t again = PutBullet(g, t, 0x7200000, kFire);
    List(t, TwinMember(bs::Role::copy, 2));
    Frame(t, g, 8000);
    t.Receive(kTwinrova, Shots(9, {{9, kFire}}), 8000);
    CHECK(t.GetCounts().seen == 1);
    CHECK(t.GetCounts().unseen == 0);
    PutState(g, again, bs::addr::kStateAwake);
    Frame(t, g, 9000);
    CHECK(t.GetCounts().paired == 1);
}

TEST_CASE("boss shots: a bullet's actor is read before she is listed, while its slot still names it") {
    // The game's take of a made actor clears the create's slot (docs/addresses.md, kRequestActor), and her
    // bullets are made in the intro, before she is listed: the actor is read at once, the slot not again.
    bs::Table t;
    t.SetOn(true);
    FakeGuest g;
    const std::uint64_t ice = PutBullet(g, t, 0x7100000, kIce);
    Frame(t, g, 1000);
    PutAt(g, std::uint64_t{0x7100000}, std::uint64_t{0});  // (taken: the slot cleared)
    List(t, TwinMember(bs::Role::owner, 1));
    Frame(t, g, 2000);
    PutState(g, ice, bs::addr::kStateAwake);
    Frame(t, g, 3000);
    CHECK(t.GetCounts().owner_kept == 1);
    // Off: nothing is known.
    t.SetOn(false);
    CHECK(t.Bullets() == 0);
    CHECK_FALSE(t.OwnerShots(kTwinrova, 3000));
}

// ---- B3 (design-b3-skulltula): a repeat is not a change, a copy with no node is a joiner ----
namespace {

// The game AI's own ask (flags 0, no kReqStartOver: the 9 callers of main+0xc08f0 set 0x100 only on a node's restart
// inputs, carry-rca-rc13 01:00 12-03 from dump/main.plain).
Request PlainAsk(std::int32_t verb, std::uint64_t node) {
    Request r = GameRequest(verb, node);
    const std::uint16_t flags = 0;
    std::memcpy(r.data() + addr::kReqFlags, &flags, 2);
    return r;
}

BossAction PlainAction(std::int32_t verb, bool changed) {
    BossAction a = *ActionFromRequest(PlainAsk(verb, 0));
    a.changed = changed;
    return a;
}

constexpr std::uint64_t kRefused = 1;  // (an answer that is neither taken nor busy)

// A copy (brain verb 2 already) whose node is learnt and whose owner's move `verb` (seq 2) is put in, answered `result`.
void PutIn(Table& t, FakeGuest& g, std::int32_t verb, std::uint64_t result) {
    t.Publish({Gohma(Role::copy)});
    CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(12, kNode), true, false));  // its node (no owner's state: runs)
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    const BossAction a = PlainAction(verb, true);
    t.Receive(kActor, BossBsa{2, 2, a, {BossChange{2, a}}});
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kMalloc);
    c = t.Step(g, true, kBlock, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == verb);
    CHECK_FALSE(t.Step(g, true, result, kMain));
}

// Frames until the table asks the owner's move again (none within `steps`: 0).
std::uint64_t FramesToAsk(Table& t, FakeGuest& g, std::uint64_t steps) {
    for (std::uint64_t i = 1; i <= steps; ++i) {
        if (auto c = t.Step(g, false, 0, kMain)) {
            CHECK(c->function == kMain + addr::kRequestActionVerb);
            return i;
        }
    }
    return 0;
}

} // namespace

TEST_CASE("native boss: B3: IsRepeat is an equal ask with changed 0 and no start-over") {
    const BossAction last = PlainAction(40, true);
    const std::optional<std::string> plain = std::string{};
    CHECK(IsRepeat(last, plain, PlainAction(40, false), plain));  // (last.changed is not read)
    CHECK(IsRepeat(PlainAction(40, false), std::nullopt, PlainAction(40, false), std::nullopt));
    CHECK_FALSE(IsRepeat(last, plain, PlainAction(40, true), plain));  // changed 1
    BossAction over = PlainAction(40, false);
    over.flags = addr::kReqStartOver;
    BossAction last_over = last;
    last_over.flags = addr::kReqStartOver;
    CHECK_FALSE(IsRepeat(last_over, plain, over, plain));  // asked again on purpose
    CHECK_FALSE(IsRepeat(last, plain, PlainAction(41, false), plain));  // another verb
    BossAction slot = PlainAction(40, false);
    slot.slot = 1;
    CHECK_FALSE(IsRepeat(last, plain, slot, plain));  // another slot
    BossAction moved = PlainAction(40, false);
    (*moved.places[0])[0] += 0.5f;
    CHECK_FALSE(IsRepeat(last, plain, moved, plain));  // one place moved (Twinrova's aim)
    BossAction bit0 = PlainAction(40, false);
    bit0.flags = 1;
    CHECK_FALSE(IsRepeat(last, plain, bit0, plain));  // other flags
    CHECK_FALSE(IsRepeat(last, plain, PlainAction(40, false), std::string("Ice")));  // another variation
    CHECK_FALSE(IsRepeat(last, plain, PlainAction(40, false), std::nullopt));
}

TEST_CASE("native boss: B3: the owner records its AI's repeats of a move once, not every frame") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::owner)});
    CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(40, kNode), true, false));
    REQUIRE(t.OwnerState(kActor));
    const std::uint32_t seq = t.OwnerState(kActor)->seq;
    for (int i = 0; i < 100; ++i) {
        CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(40, kNode), false, false));
    }
    auto s = t.OwnerState(kActor);
    REQUIRE(s);
    CHECK(s->seq == seq);
    CHECK(std::count_if(s->recent.begin(), s->recent.end(),
                        [](const BossChange& c) { return std::holds_alternative<BossAction>(c.what); }) == 1);
    CHECK(t.Totals().owner_repeats == 100);
    CHECK(t.Totals().owner_action == 1);
    // Another verb with changed 0, or the same with kReqStartOver: changes.
    CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(41, kNode), false, false));
    CHECK(t.OwnerState(kActor)->seq == seq + 1);
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(41, kNode), false, false));  // (0x100)
    CHECK(t.OwnerState(kActor)->seq == seq + 2);
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(41, kNode), false, false));  // (0x100 again: still a change)
    CHECK(t.OwnerState(kActor)->seq == seq + 3);
}

TEST_CASE("native boss: fix-boss-change-window-0144: an owner's moves in two slots at once are recorded once each") {
    // Ganon (row 1465): its main and sub moves (action verbs 41 134 0 0 0) asked every frame, alternately. Each slot's
    // repeat is no change: the owner's seq rises by the two moves only, and a copy taking its samples joins the stream
    // (no resync) and plays them in order.
    const auto in_slot = [](std::int32_t verb, std::int32_t slot) {
        Request r = PlainAsk(verb, kNode);
        std::memcpy(r.data() + addr::kReqSlot, &slot, 4);
        return r;
    };
    Table owner;
    owner.SetOn(true, true);
    owner.Publish({Gohma(Role::owner)});
    Table copy;
    copy.SetOn(true, true);
    copy.Publish({Gohma(Role::copy)});
    std::uint32_t first = 0;
    std::vector<std::uint32_t> sent;
    for (int sample = 0; sample < 20; ++sample) {
        // A real change every 4th sample (the sub move goes from 134 to 135 and back), else the same two moves.
        const std::int32_t sub = 134 + (sample / 4) % 2;
        for (int frame = 0; frame < 5; ++frame) {  // ~5 frames a sample: 10 asks
            CHECK_FALSE(owner.OnActionVerb(kBsa, in_slot(41, 0), sample == 0 && frame == 0, false));
            CHECK_FALSE(owner.OnActionVerb(kBsa, in_slot(sub, 1), frame == 0 && sample % 4 == 0, false));
        }
        const auto s = owner.OwnerState(kActor);
        REQUIRE(s);
        if (sample == 0) {
            first = s->seq;
        }
        sent.push_back(s->seq);
        copy.Receive(kActor, *s);
    }
    // 2 moves at the start, then one change per 4 samples (4 more), never one per ask.
    CHECK(sent.back() == first + 4);
    CHECK(owner.Totals().owner_repeats == 200 - 6);
    CHECK(copy.Totals().resyncs == 0);
}

TEST_CASE("native boss: fix-boss-change-window-0144: a slot's repeat after another slot's ask is no change") {
    const auto in_slot = [](std::int32_t verb, std::int32_t slot) {
        Request r = PlainAsk(verb, kNode);
        std::memcpy(r.data() + addr::kReqSlot, &slot, 4);
        return r;
    };
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::owner)});
    CHECK_FALSE(t.OnActionVerb(kBsa, in_slot(41, 0), true, false));
    CHECK_FALSE(t.OnActionVerb(kBsa, in_slot(134, 1), true, false));
    const std::uint32_t seq = t.OwnerState(kActor)->seq;
    CHECK_FALSE(t.OnActionVerb(kBsa, in_slot(41, 0), false, false));
    CHECK_FALSE(t.OnActionVerb(kBsa, in_slot(134, 1), false, false));
    CHECK(t.OwnerState(kActor)->seq == seq);
    // Another move in slot 0, a start-over, or the old move back in slot 0: changes.
    CHECK_FALSE(t.OnActionVerb(kBsa, in_slot(42, 0), false, false));
    CHECK(t.OwnerState(kActor)->seq == seq + 1);
    CHECK_FALSE(t.OnActionVerb(kBsa, in_slot(41, 0), false, false));
    CHECK(t.OwnerState(kActor)->seq == seq + 2);
    CHECK_FALSE(t.OnActionVerb(kBsa, in_slot(134, 1), false, false));  // slot 1 still asks its move: no change
    CHECK(t.OwnerState(kActor)->seq == seq + 2);
    // Made a copy and ours again: our first ask in each slot is a change again.
    t.Publish({Gohma(Role::copy)});
    t.Publish({Gohma(Role::owner)});
    const std::uint32_t again = t.OwnerState(kActor) ? t.OwnerState(kActor)->seq : 0;
    CHECK_FALSE(t.OnActionVerb(kBsa, in_slot(134, 1), false, false));
    REQUIRE(t.OwnerState(kActor));
    CHECK(t.OwnerState(kActor)->seq == again + 1);
}

TEST_CASE("native boss: A253: a plain enemy taken over in a fight is listed for a target, a sitting one is not") {
    const auto enemy = [](Role role, std::optional<bool> attacking) {
        Boss b = Gohma(role);
        b.name = "Enemy_IronKnuckle_Black";
        b.plain = true;
        b.attacking = attacking;
        return b;
    };
    const BossAction a = PlainAction(112, true);
    for (const bool fought : {true, false}) {
        CAPTURE(fought);
        Table t;
        t.SetOn(true, true);
        t.Publish({enemy(Role::copy, fought)});
        t.Receive(kActor, BossBsa{8, 4, a, {BossChange{8, a}}}, BossVariants{{BossVariant{8, ""}}});
        FakeGuest g;
        (void)t.Step(g, false, 0, kMain);
        CHECK(t.OurFights().empty());  // a copy
        CHECK(t.OurEnemies().empty());
        t.Publish({enemy(Role::owner, false)});
        CHECK(t.OurFights().size() == (fought ? 1u : 0u));
        CHECK(t.OurEnemies().size() == 1);  // (NEXT2-274: in a fight or not)
        CHECK(t.OurEnemies()[0].fights == fought);
        if (!fought) continue;
        CHECK(t.OurFights()[0].actor == kActor);
        CHECK(t.OurFights()[0].taken);
        // A minute later it is its own AI's: one that went home is not sent at a Link who walks by.
        for (std::uint64_t i = 0; i < Table::kTakenSteps; ++i) (void)t.Step(g, false, 0, kMain);
        CHECK(t.OurFights().size() == 1);
        (void)t.Step(g, false, 0, kMain);
        CHECK(t.OurFights().empty());
    }
    // A261: ours from the start: in a fight while it attacked in the last kFoughtSteps, never a taken-over one.
    Table own;
    own.SetOn(true, true);
    own.Publish({enemy(Role::owner, true)});
    REQUIRE(own.OurFights().size() == 1);
    CHECK_FALSE(own.OurFights()[0].taken);
    own.Publish({enemy(Role::owner, false)});
    FakeGuest g;
    for (std::uint64_t i = 0; i < Table::kFoughtSteps; ++i) (void)own.Step(g, false, 0, kMain);
    CHECK(own.OurFights().size() == 1);
    (void)own.Step(g, false, 0, kMain);
    CHECK(own.OurFights().empty());
}

// repeat-window: the owner's AI asks its move again with changed 0 while the place it aims at moves (each a change).
Request MovedAsk(std::int32_t verb, float x, std::int32_t slot = 0) {
    Request r = PlainAsk(verb, kNode);
    std::memcpy(r.data() + addr::kReqPlaces, &x, 4);
    std::memcpy(r.data() + addr::kReqSlot, &slot, 4);
    return r;
}

std::vector<std::uint32_t> SeqsOf(const BossBsa& s) {
    std::vector<std::uint32_t> out;
    for (const BossChange& c : s.recent) {
        out.push_back(c.seq);
    }
    return out;
}

TEST_CASE("native boss: repeat-window: a start stays in the sample while its place moves 20 times") {
    Table owner;
    owner.SetOn(true, true);
    owner.Publish({Gohma(Role::owner)});
    Table copy;
    copy.SetOn(true, true);
    copy.Publish({Gohma(Role::copy)});
    FakeGuest g;
    CHECK_FALSE(owner.OnActionVerb(kBsa, PlainAsk(40, kNode), true, false));  // seq 1
    CHECK_FALSE(copy.OnActionVerb(kBsa, PlainAsk(40, kNode), true, false));   // (its own AI's: its node)
    CHECK_FALSE(copy.OnActionVerb(kBsa, PlainAsk(41, kNode), true, false));
    copy.Receive(kActor, *owner.OwnerState(kActor));
    PutIns(copy, g);
    CHECK_FALSE(owner.OnActionVerb(kBsa, GameRequest(41, kNode), true, false));  // seq 2: a bite, and no sample yet
    for (int i = 1; i <= 20; ++i) {
        CHECK_FALSE(owner.OnActionVerb(kBsa, MovedAsk(41, 10.0f + static_cast<float>(i)), false, false));
    }
    const auto s = owner.OwnerState(kActor);
    REQUIRE(s);
    CHECK(s->seq == 22);
    CHECK(SeqsOf(*s) == std::vector<std::uint32_t>{1, 2, 22});  // the start, and only the newest place
    REQUIRE(s->recent.size() >= 2);
    const auto* start = std::get_if<BossAction>(&s->recent[1].what);
    REQUIRE(start != nullptr);
    CHECK(start->changed);
    const auto* newest = std::get_if<BossAction>(&s->recent.back().what);
    REQUIRE(newest != nullptr);
    REQUIRE(newest->places[0]);
    CHECK((*newest->places[0])[0] == 30.0f);
    REQUIRE(s->action);
    CHECK(*s->action == *newest);
    // The copy, which had only seq 1, joins over the gap: the bite is made, no start from the state now.
    copy.Receive(kActor, *s);
    CHECK(copy.Totals().resyncs == 0);
    const auto made = PutIns(copy, g);
    REQUIRE_FALSE(made.empty());
    CHECK(made.front() == 41);
    // A second, equal bite is a change of its own and stays too, with its own newest place.
    CHECK_FALSE(owner.OnActionVerb(kBsa, GameRequest(41, kNode), true, false));  // seq 23
    for (int i = 1; i <= 20; ++i) {
        CHECK_FALSE(owner.OnActionVerb(kBsa, MovedAsk(41, 50.0f + static_cast<float>(i)), false, false));
    }
    CHECK(SeqsOf(*owner.OwnerState(kActor)) == std::vector<std::uint32_t>{1, 2, 22, 23, 43});
    copy.Receive(kActor, *owner.OwnerState(kActor));
    CHECK(copy.Totals().resyncs == 0);
}

TEST_CASE("native boss: repeat-window: two slots whose places move in turn keep both starts and both newest places") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Twinrova(Role::owner)});
    const auto start = [](std::int32_t verb, std::int32_t slot) {
        Request r = GameRequest(verb, kNode);
        std::memcpy(r.data() + addr::kReqSlot, &slot, 4);
        return r;
    };
    t.OnActionVerb(kBsa, start(41, 0), true, false);   // seq 1
    t.OnActionVerb(kBsa, start(134, 1), true, false);  // seq 2
    for (int i = 1; i <= 20; ++i) {
        t.OnActionVerb(kBsa, MovedAsk(41, 100.0f + static_cast<float>(i), 0), false, false);
        t.OnActionVerb(kBsa, MovedAsk(134, 200.0f + static_cast<float>(i), 1), false, false);
    }
    const auto s = t.OwnerState(kActor);
    REQUIRE(s);
    REQUIRE(SeqsOf(*s) == std::vector<std::uint32_t>{1, 2, 41, 42});
    CHECK((*std::get<BossAction>(s->recent[2].what).places[0])[0] == 120.0f);
    CHECK((*std::get<BossAction>(s->recent[3].what).places[0])[0] == 220.0f);
    // A brain change between two places stays, and in its order.
    t.OnBrainVerb(kBsa, 18, false, false);  // seq 43
    t.OnActionVerb(kBsa, MovedAsk(41, 130.0f, 0), false, false);
    CHECK(SeqsOf(*t.OwnerState(kActor)) == std::vector<std::uint32_t>{1, 2, 42, 43, 44});
}

TEST_CASE("native boss: repeat-window: a replaced place takes its variation entry with it") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::owner)});
    std::optional<BossVariants> v;
    t.OnActionVerb(kBsa, GameRequest(41, kNode), true, false);  // seq 1
    for (int i = 1; i <= 20; ++i) {
        t.OnActionVerb(kBsa, MovedAsk(41, 10.0f + static_cast<float>(i)), false, false);
    }
    const auto s = t.OwnerState(kActor, &v);
    REQUIRE(s);
    REQUIRE(v);
    std::vector<std::uint32_t> seqs;
    for (const BossVariant& x : v->recent) {
        seqs.push_back(x.seq);
    }
    CHECK(seqs == SeqsOf(*s));
    CHECK(seqs == std::vector<std::uint32_t>{1, 21});
    CHECK(ActionVariantOf(*s, v) == std::string{});
}

TEST_CASE("native boss: repeat-window: a new owner never replaces the old owner's changes") {
    Table a;
    a.SetOn(true, true);
    a.Publish({Gohma(Role::owner)});
    a.OnActionVerb(kBsa, GameRequest(41, kNode), true, false);  // seq 1
    for (int i = 1; i <= 5; ++i) {
        a.OnActionVerb(kBsa, MovedAsk(41, 10.0f + static_cast<float>(i)), false, false);  // up to seq 6
    }
    const auto ours = a.OwnerState(kActor);
    REQUIRE(ours);
    Table b;
    b.SetOn(true, true);
    b.Publish({Gohma(Role::copy)});
    b.Receive(kActor, *ours);
    b.Publish({Gohma(Role::owner)});
    for (int i = 1; i <= 20; ++i) {
        b.OnActionVerb(kBsa, MovedAsk(41, 50.0f + static_cast<float>(i)), false, false);
    }
    const auto theirs = b.OwnerState(kActor);
    REQUIRE(theirs);
    // The old owner's two, the new owner's first ask (always a change) and its newest place.
    CHECK(SeqsOf(*theirs) == std::vector<std::uint32_t>{1, 6, 7, 26});
    CHECK(ContinuesChain(*ours, *theirs));
    a.Publish({Gohma(Role::copy)});
    a.Receive(kActor, *theirs);
    CHECK(a.Totals().resyncs == 0);
}

TEST_CASE("native boss: repeat-window: a hand-over goes on when only our newest place was replaced since") {
    // Player 3 held the old owner's seq 22 (a place), the new owner had its seq 24 (22 and 23 replaced), then moved on.
    BossAction start = PlainAction(41, true);
    start.flags = addr::kReqStartOver;
    const auto place = [](float x) {
        BossAction a = PlainAction(41, false);
        (*a.places[0])[0] = x;
        return a;
    };
    BossBsa ours;
    ours.seq = 22;
    ours.action = place(1.0f);
    ours.recent = {BossChange{20, start}, BossChange{22, place(1.0f)}};
    BossBsa theirs;
    theirs.seq = 25;
    theirs.action = PlainAction(42, true);
    theirs.recent = {BossChange{20, start}, BossChange{24, place(2.0f)}, BossChange{25, PlainAction(42, true)}};
    CHECK(ContinuesChain(ours, theirs));
    // No newer place of that move, or nothing of ours in it: not this chain.
    BossBsa none = theirs;
    none.recent.erase(none.recent.begin() + 1);
    CHECK_FALSE(ContinuesChain(ours, none));
    BossBsa other = theirs;
    other.recent.front().seq = 19;
    CHECK_FALSE(ContinuesChain(ours, other));
    // It had only seq 21 of the old owner's: 21 and its own first ask (22) are none of ours.
    BossBsa behind = theirs;
    behind.recent = {BossChange{20, start}, BossChange{21, start}, BossChange{24, place(2.0f)}};
    CHECK_FALSE(ContinuesChain(ours, behind));
    // Our newest was a start: it is never replaced, so they did not have it.
    BossBsa begun = ours;
    begun.recent.back().what = start;
    CHECK_FALSE(ContinuesChain(begun, theirs));
}

TEST_CASE("native boss: B3: an owner's repeats still count as its AI acting (row 149's stall check)") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    const std::int32_t brain = 12;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    t.Publish({Dodongo(Role::owner, "Rolling_Loop", 24)});
    CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
    std::optional<CoopPuppet::Call> c;
    for (std::uint64_t i = 0; i < Table::kStallSteps + 2 && !c; ++i) {
        CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(5, kNode), i == 0, false));
        t.Publish({Dodongo(Role::owner, "Rolling_Loop", 24)});
        c = t.Step(g, false, 0, kMain);
    }
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(t.Totals().owner_stalls == 1);
    CHECK(t.Totals().owner_repeats > 0);
}

TEST_CASE("native boss: B3: a copy made ours records its first ask, also when it is the old owner's move") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    const BossAction a = PlainAction(9, true);
    t.Receive(kActor, BossBsa{8, 4, a, {BossChange{8, a}}}, BossVariants{{BossVariant{8, ""}}});
    t.Publish({Gohma(Role::owner)});  // ours now: mine is the old owner's state
    CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(9, kNode), false, false));
    REQUIRE(t.OwnerState(kActor));
    CHECK(t.OwnerState(kActor)->seq == 9);  // recorded: our game asked it
    CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(9, kNode), false, false));
    CHECK(t.OwnerState(kActor)->seq == 9);  // its repeat: not
    CHECK(t.Totals().owner_repeats == 1);
}

TEST_CASE("native boss: B3: a copy leaves out an older owner's repeats of the move the game took") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    PutIn(t, g, 40, addr::kActionTaken);
    for (std::uint32_t seq = 3; seq < 53; ++seq) {
        const BossAction r = PlainAction(40, false);
        t.Receive(kActor, BossBsa{seq, 2, r, {BossChange{seq, r}}});
    }
    CHECK_FALSE(t.Step(g, false, 0, kMain));  // 50 repeats: no call, the queue empty in one step
    CHECK(t.Totals().owner_repeat_left == 50);
    CHECK(t.Totals().action_applied == 1);
    // The owner's next move goes in at once (nothing queued before it).
    const BossAction next = PlainAction(41, true);
    t.Receive(kActor, BossBsa{53, 2, next, {BossChange{53, next}}});
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 41);
    // A taken move is never asked again by the heal.
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    CHECK(FramesToAsk(t, g, 200) == 0);
    CHECK(t.Totals().heal_asks == 0);
}

TEST_CASE("native boss: B3: after its own time a copy is put in the owner's move again") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    PutIn(t, g, 40, addr::kActionTaken);
    t.SetEvent(true);  // (phase 6: our event's after-time is own time; a hit is not)
    t.SetEvent(false);
    CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(9, kNode), true, false));  // its own move runs (own time)
    const BossAction r = PlainAction(40, false);
    t.Receive(kActor, BossBsa{3, 2, r, {BossChange{3, r}}});
    const std::uint64_t at = FramesToAsk(t, g, Table::kAfterEventSteps + 10);
    CHECK(at > 0);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 40);
}

TEST_CASE("native boss: B3: an owner's move not taken is asked again every kHealSteps, at most kHealTries") {
    SUBCASE("taken on the heal: never again") {
        Table t;
        t.SetOn(true, true);
        FakeGuest g;
        PutIn(t, g, 40, kRefused);
        const std::uint64_t at = FramesToAsk(t, g, Table::kHealSteps + 5);
        CHECK(at >= Table::kHealSteps - 2);
        CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 40);
        CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
        CHECK(FramesToAsk(t, g, 10 * Table::kHealSteps) == 0);
        CHECK(t.Totals().heal_asks == 1);
    }
    SUBCASE("busy past kBusyAsks: healed too") {
        Table t;
        t.SetOn(true, true);
        FakeGuest g;
        PutIn(t, g, 40, addr::kActionSlotBusy);
        for (int i = 0; i < Table::kBusyAsks; ++i) {  // (row 211: asked again next frame, kBusyAsks times)
            REQUIRE(FramesToAsk(t, g, 2) > 0);
            CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
        }
        CHECK(FramesToAsk(t, g, Table::kHealSteps + 5) > 0);
        CHECK(t.Totals().heal_asks == 1);
    }
    SUBCASE("refused every time: asked 3 times, then left until the owner's next change") {
        Table t;
        t.SetOn(true, true);
        FakeGuest g;
        PutIn(t, g, 40, kRefused);
        int asks = 0;
        for (std::uint64_t i = 0; i < 20 * Table::kHealSteps; ++i) {
            if (t.Step(g, false, 0, kMain)) {
                ++asks;
                CHECK_FALSE(t.Step(g, true, kRefused, kMain));
            }
        }
        CHECK(asks == Table::kHealTries);
        CHECK(t.Totals().heal_given_up == 1);
        bool said = false;
        for (const std::string& n : t.TakeNotes()) {
            said = said || n.find("asked again 3 times, not taken") != std::string::npos;
        }
        CHECK(said);
        // The owner's next state: asked (a change), and the heal's count starts again.
        const BossAction next = PlainAction(41, true);
        t.Receive(kActor, BossBsa{3, 2, next, {BossChange{3, next}}});
        CHECK(FramesToAsk(t, g, 2) > 0);
        CHECK_FALSE(t.Step(g, true, kRefused, kMain));
        CHECK(FramesToAsk(t, g, Table::kHealSteps + 5) > 0);
    }
}

TEST_CASE("native boss: B3: a copy with no node holds the owner's state now, not a backlog") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    BossAction a = PlainAction(40, true);
    t.Receive(kActor, BossBsa{1, 2, a, {BossChange{1, a}}});
    // 200 changes of the owner's (moves and brain verbs), none put in: no node of its own.
    for (std::uint32_t seq = 2; seq <= 201; ++seq) {
        const bool brain_change = seq == 201;
        if (brain_change) {
            t.Receive(kActor, BossBsa{seq, 7, a, {BossChange{seq, BossBrain{7, true}}}});
        } else {
            a = PlainAction(40 + static_cast<std::int32_t>(seq % 5), true);
            t.Receive(kActor, BossBsa{seq, 2, a, {BossChange{seq, a}}});
        }
    }
    // One step: the state now (its brain verb 7 goes in at once; the action waits for a node).
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[1] == 7);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    const std::int32_t now = 7;
    g.Write(kBsa + addr::kBsaBrainVerb, &now, 4);
    // design-copy-no-node-ask-0142: no node of its own: the action waits the grace, then the state-now move goes in
    // with node 0 (the game's node-less ask), and only that one.
    int calls = 0;
    for (int i = 0; i < static_cast<int>(Table::kNoNodeGraceSteps) + 5 && calls == 0; ++i) {
        c = t.Step(g, false, 0, kMain);
        calls += c ? 1 : 0;
    }
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kMalloc);
    c = t.Step(g, true, kBlock, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == a.verb);
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == addr::kNoNode);
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    CHECK(FramesToAsk(t, g, 5) == 0);
    CHECK(t.Totals().action_applied == 1);
    CHECK(t.Totals().action_no_node == 1);
}

TEST_CASE("native boss: B3: a copy learns its AI's asks made before its entry, so the owner's first move goes in") {
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    const BossAction a = PlainAction(95, true);
    SUBCASE("added as a copy: its node at once, nothing waits") {
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(40, kNode), false, false, std::nullopt, nullptr, nullptr, 2));
        t.Publish({Gohma(Role::copy)});
        CHECK(t.Totals().early_asks_learnt == 1);
        t.Receive(kActor, BossBsa{1, 2, a, {BossChange{1, a}}});
        auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kMalloc);
        c = t.Step(g, true, kBlock, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kRequestActionVerb);
        CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 95);
        CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == kNode);
        CHECK(t.Totals().action_waiting == 0);
    }
    SUBCASE("added as ours: dropped") {
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(40, kNode), false, false));
        t.Publish({Gohma(Role::owner)});
        t.Publish({Gohma(Role::copy)});  // (a role change later: not a new entry)
        CHECK(t.Totals().early_asks_learnt == 0);
        t.Receive(kActor, BossBsa{1, 2, a, {BossChange{1, a}}});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK(t.Totals().action_waiting == 1);
    }
    SUBCASE("node 0: not kept") {
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(40, 0), false, false));
        t.Publish({Gohma(Role::copy)});
        CHECK(t.Totals().early_asks_learnt == 0);
    }
    SUBCASE("older than kEarlySteps, or the same BSA another actor's after it: not learnt") {
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(40, kNode), false, false));
        for (std::uint64_t i = 0; i <= Table::kEarlySteps; ++i) {
            CHECK_FALSE(t.Step(g, false, 0, kMain));
        }
        t.Publish({Boss{kActor + 0x10, kBsa, Role::copy, "Enemy_DungeonBoss_Gohma", 2}});
        CHECK(t.Totals().early_asks_learnt == 0);
    }
    SUBCASE("within kEarlySteps: learnt") {
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(40, kNode), false, false));
        for (std::uint64_t i = 0; i + 1 < Table::kEarlySteps; ++i) {
            CHECK_FALSE(t.Step(g, false, 0, kMain));
        }
        t.Publish({Gohma(Role::copy)});
        CHECK(t.Totals().early_asks_learnt == 1);
    }
    SUBCASE("full: the oldest BSA is evicted for the new one") {
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(40, kNode), false, false));  // the oldest
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        for (std::uint64_t i = 1; i <= Table::kMaxEarly; ++i) {  // (the 65th BSA is the last)
            CHECK_FALSE(t.OnActionVerb(kBsa + 0x1000 * i, PlainAsk(40, kNode + i), false, false));
        }
        t.Publish({Gohma(Role::copy), Boss{kActor + 0x10, kBsa + 0x1000, Role::copy, "Enemy_DungeonBoss_Gohma", 2}});
        CHECK(t.Totals().early_asks_learnt == 1);  // the second BSA's; the first's was evicted
    }
    SUBCASE("a scene clear empties them") {
        Table t;
        t.SetOn(true, true);
        CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(40, kNode), false, false));
        t.Reset();
        t.SetOn(true, true);
        t.Publish({Gohma(Role::copy)});
        CHECK(t.Totals().early_asks_learnt == 0);
    }
}

TEST_CASE("native boss: a copy whose AI names no node says so once, at its first node-0 ask") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    BossAction a = PlainAction(95, true);
    t.Receive(kActor, BossBsa{1, 2, a, {BossChange{1, a}}});
    int asked = 0;
    for (std::uint64_t i = 0; i < 600; ++i) {
        if (auto c = t.Step(g, false, 0, kMain)) {
            if (c->function == kMain + addr::kMalloc) {
                c = t.Step(g, true, kBlock, kMain);
                REQUIRE(c);
            }
            CHECK(c->function == kMain + addr::kRequestActionVerb);
            CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
            ++asked;
        }
        if (i == 300) {
            a = PlainAction(96, true);
            t.Receive(kActor, BossBsa{2, 2, a, {BossChange{2, a}}});
        }
    }
    CHECK(asked == 2);
    CHECK(t.Totals().action_no_node == 2);
    int said = 0;
    for (const std::string& n : t.TakeNotes()) {
        said += n.find("its own AI named no node: asked as the game's node-less ask") != std::string::npos ? 1 : 0;
        CHECK(n.find("the owner's move waits") == std::string::npos);
    }
    CHECK(said == 1);
}

TEST_CASE("native boss: a copy's own late ask with no node goes in with node 0 (not dropped)") {
    // design-copy-no-node-ask-0142: Ask() with own_node 0: its own AI asked node-less, so node 0 is what its game asked.
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.OnActionVerb(kBsa, GameRequest(30, 0), true, false));  // its stun's ask, node-less: skipped
    t.NoteOwnHit(kActor);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    t.Publish({Gohma(Role::owner)});  // made ours within kHitLateSteps: its asks since the hit are made
    CHECK(t.Totals().made_ours_late == 1);
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kMalloc);
    c = t.Step(g, true, kBlock, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 30);
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == addr::kNoNode);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.Totals().copy_own_late == 1);
}

TEST_CASE("native boss: B3: a busy scene's per-frame asks keep one early ask per BSA, the copy's among them") {
    // review-design-342 01:11: the wrap sees every actor's ask, each asked again every frame.
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    for (int frame = 0; frame < 5; ++frame) {
        for (std::uint64_t i = 0; i < 100; ++i) {
            CHECK_FALSE(t.OnActionVerb(kBsa + 0x1000 * i, PlainAsk(40, kNode + i), false, false, std::nullopt, nullptr,
                                       nullptr, 2));
        }
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    CHECK(t.EarlyBsas() == 100);
    t.Publish({Boss{kActor, kBsa + 0x1000 * 57, Role::copy, "Enemy_DungeonBoss_Gohma", 2}});
    CHECK(t.Totals().early_asks_learnt == 1);  // its list held 1 ask
    CHECK(t.EarlyBsas() == 99);
}

// enemy-sync phase 2 (reports/design-enemy-sync.md, 'held from the first frame').
TEST_CASE("native boss: enemy-sync phase 2, the owner sends its state now from its first step, before any change") {
    Table t;
    t.SetOn(true, true);
    CHECK(t.HeldFromFirstOn());  // on by default
    Boss baba{kActor, kBsa, Role::owner, "Enemy_DekuBaba", 2};
    baba.plain = true;
    t.Publish({baba});
    FakeGuest g;
    const std::int32_t now = 7;
    g.Write(kBsa + addr::kBsaBrainVerb, &now, 4);
    CHECK_FALSE(t.OwnerState(kActor));  // (not stepped yet)
    CHECK_FALSE(t.Step(g, false, 0, kMain));  // nothing to call
    auto s = t.OwnerState(kActor);
    REQUIRE(s);  // no change of its AI kept, its state now goes out all the same (no have_mine needed)
    CHECK(s->seq == 0);
    CHECK(s->brain_verb == 7);
    CHECK(s->recent.empty());
    CHECK_FALSE(s->action);
    CHECK(t.Totals().owner_state_now == 1);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.Totals().owner_state_now == 1);  // (once)
    // Its first change joins on as seq 1.
    CHECK_FALSE(t.OnBrainVerb(kBsa, 3, false, false));
    s = t.OwnerState(kActor);
    REQUIRE(s);
    CHECK(s->seq == 1);
    REQUIRE(s->recent.size() == 1);
    CHECK(s->recent.front().seq == 1);
}

TEST_CASE("native boss: enemy-sync phase 2, no state now in our event or with the kill switch off") {
    FakeGuest g;
    const std::int32_t now = 7;
    g.Write(kBsa + addr::kBsaBrainVerb, &now, 4);
    {
        Table t;
        t.SetOn(true, true);
        t.Publish({Gohma(Role::owner)});
        t.SetEvent(true);  // our event's verbs are its cutscene's
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK_FALSE(t.OwnerState(kActor));
    }
    {
        Table t;
        t.SetOn(true, true);
        t.SetHeldFromFirst(false);  // the old order (no kill switch since enemy-sync phase 7; the table keeps the flag)
        CHECK_FALSE(t.HeldFromFirstOn());
        t.Publish({Gohma(Role::owner)});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        CHECK_FALSE(t.OwnerState(kActor));
        CHECK(t.Totals().owner_state_now == 0);
    }
}

TEST_CASE("native boss: enemy-sync phase 2, a copy is held at the owner's state now, then makes its changes in order") {
    Table t;
    t.SetOn(true, true);
    Boss baba{kActor, kBsa, Role::copy, "Enemy_DekuBaba", 2};
    baba.plain = true;
    t.Publish({baba});
    FakeGuest g;
    const std::int32_t here = 7;
    g.Write(kBsa + addr::kBsaBrainVerb, &here, 4);
    CHECK_FALSE(t.OnBrainVerb(kBsa, 2, false, false));  // before any owner's sample: its own, as before
    t.Receive(kActor, BossBsa{0, 7, std::nullopt, {}});  // the owner's state now (seq 0, nothing recent)
    CHECK(t.OnBrainVerb(kBsa, 2, false, false));  // held: its own change is skipped
    CHECK(t.Totals().held_first == 1);
    bool noted = false;
    for (const std::string& line : t.TakeNotes()) {
        noted = noted || line.find("held from the owner's first state") != std::string::npos;
    }
    CHECK(noted);
    CHECK_FALSE(t.Step(g, false, 0, kMain));  // already in the owner's brain verb: no call
    // Every sample carries the same state: nothing new.
    t.Receive(kActor, BossBsa{0, 7, std::nullopt, {}});
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    // The owner's first change (seq 1) joins on and is made through the game's function.
    t.Receive(kActor, BossBsa{1, 3, std::nullopt, {BossChange{1, BossBrain{3, false}}}});
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[1] == 3);
    // Forced as every owner's change a copy makes (StepOne: "force: the change is the owner's, already decided");
    // it is the owner's seq-1 change joined on in order, not a resync (resyncs stays 0, and the next frame asks nothing).
    CHECK(c->x[2] == 1);
    CHECK(t.Totals().resyncs == 0);
    CHECK_FALSE(t.OnBrainVerb(kBsa, 3, true, true));  // our call runs
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.Totals().brain_applied == 1);
    // A new owner's first state: held again, but said once per copy.
    baba.owner = 3;
    t.Publish({baba});
    t.Receive(kActor, BossBsa{0, 3, std::nullopt, {}});
    CHECK(t.Totals().held_first == 1);
}

// Rows 523/524 (design-fix-523): a held copy's brain started again by its game, and an owner's entry made again.
namespace {

// One game frame: the calls the table makes (each one made), their brain verbs. `take`: the game takes a brain verb
// set (the BSA is in it after the call); else it refuses (the BSA stays).
std::vector<std::uint64_t> Frame523(Table& t, FakeGuest& g, bool take = true) {
    std::vector<std::uint64_t> verbs;
    for (auto c = t.Step(g, false, 0, kMain); c; c = t.Step(g, true, 0, kMain)) {
        if (c->function == kMain + addr::kSetBrainVerb) {
            verbs.push_back(c->x[1]);
            if (take) {
                const auto v = static_cast<std::int32_t>(c->x[1]);
                g.Write(kBsa + addr::kBsaBrainVerb, &v, 4);
            }
        }
    }
    return verbs;
}

void SetVerb523(FakeGuest& g, std::int32_t verb) {
    g.Write(kBsa + addr::kBsaBrainVerb, &verb, 4);
}

std::size_t NotesWith523(const std::vector<std::string>& notes, std::string_view what) {
    return static_cast<std::size_t>(
        std::count_if(notes.begin(), notes.end(), [&](const std::string& n) { return n.find(what) != n.npos; }));
}

// A copy held from the owner's state (brain 18), in it.
void HeldCopy523(Table& t, FakeGuest& g) {
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    SetVerb523(g, 18);
    t.Receive(kActor, BossBsa{3, 18, std::nullopt, {}});
    CHECK(Frame523(t, g).empty());  // (the resync's 18: so already)
}

} // namespace

TEST_CASE("native boss: row 523 a held copy's own brain start (verb 0) runs, then the owner's state again") {
    Table t;
    FakeGuest g;
    HeldCopy523(t, g);
    // Not a start: skipped as before (a read 18, and a failed read: nothing).
    CHECK(t.OnBrainVerb(kBsa, 12, false, false, 18));
    CHECK(t.OnBrainVerb(kBsa, 12, false, false));
    CHECK(t.OnBrainVerb(kBsa, 12, false, false, std::nullopt));
    CHECK(t.Totals().copy_own_start == 0);
    // The game started its brain again (the flock re-formed): verb 0, the root's Enter set (1) runs.
    SetVerb523(g, 0);
    CHECK_FALSE(t.OnBrainVerb(kBsa, 1, false, false, 0));
    CHECK(t.Totals().copy_own_start == 1);
    SetVerb523(g, 1);  // (the game's set made)
    // The next step takes the owner's state again: 18 put.
    CHECK(Frame523(t, g) == std::vector<std::uint64_t>{18});
    const auto notes = t.TakeNotes();
    CHECK(NotesWith523(notes, "its own AI started again (brain 0)") == 1);
    CHECK(NotesWith523(notes, "the copy takes the owner's state again") == 1);
    // A second start of the same entry: runs, said once.
    SetVerb523(g, 0);
    CHECK_FALSE(t.OnBrainVerb(kBsa, 1, false, false, 0));
    CHECK(t.Totals().copy_own_start == 2);
    CHECK(NotesWith523(t.TakeNotes(), "its own AI started again") == 0);
    // A failed read with the BSA at 0 is not a start: skipped as today.
    CHECK(t.OnBrainVerb(kBsa, 1, false, false, std::nullopt));
    CHECK(t.Totals().copy_own_start == 2);
}

TEST_CASE("native boss: row 523 a copy left in verb 0 gets the owner's verb on the 2nd frame in a row") {
    Table t;
    FakeGuest g;
    HeldCopy523(t, g);
    // 0 for one frame, then 18 again: nothing.
    SetVerb523(g, 0);
    CHECK(Frame523(t, g, false).empty());
    SetVerb523(g, 18);
    CHECK(Frame523(t, g, false).empty());
    SetVerb523(g, 0);
    CHECK(Frame523(t, g, false).empty());  // (1st frame: zero_steps 1 again, not 2)
    CHECK(t.Totals().zero_fixes == 0);
    // The 2nd frame in a row at 0: the owner's 18 is put.
    CHECK(Frame523(t, g, false) == std::vector<std::uint64_t>{18});
    CHECK(t.Totals().zero_fixes == 1);
    CHECK(t.Totals().drift_fixes == 1);
    // Steps within one frame count once (StepOne runs again after each call).
    CHECK(t.Step(g, false, 0, kMain) == std::nullopt);
    CHECK(t.Step(g, true, 0, kMain) == std::nullopt);
    CHECK(t.Step(g, true, 0, kMain) == std::nullopt);
    CHECK(t.Totals().zero_fixes == 1);
    // The game refuses (stays 0): put at most kMaxDriftFixes times per owner state, then left.
    for (int i = 0; i < 40; ++i) {
        Frame523(t, g, false);
    }
    CHECK(t.Totals().drift_fixes == Table::kMaxDriftFixes);
    CHECK(t.Totals().zero_fixes == Table::kMaxDriftFixes);
    // The owner's next state: puts again.
    t.Receive(kActor, BossBsa{4, 18, std::nullopt, {BossChange{4, BossBrain{18, false}}}});
    CHECK(Frame523(t, g, false) == std::vector<std::uint64_t>{18});  // (its change, refused: 0 counted this frame)
    CHECK(Frame523(t, g, false) == std::vector<std::uint64_t>{18});  // (2nd frame at 0: put)
    CHECK(t.Totals().zero_fixes == Table::kMaxDriftFixes + 1);
}

TEST_CASE("native boss: row 523 no zero put for an owner's verb 0, a dying copy or a released entry") {
    {
        Table t;
        FakeGuest g;
        t.SetOn(true, true);
        t.Publish({Gohma(Role::copy)});
        t.Receive(kActor, BossBsa{3, 0, std::nullopt, {}});  // the owner's own verb is 0
        for (int i = 0; i < 5; ++i) {
            CHECK(Frame523(t, g).empty());
        }
        CHECK(t.Totals().zero_fixes == 0);
    }
    {
        Table t;
        FakeGuest g;
        HeldCopy523(t, g);
        t.SetDying({"Enemy_DungeonBoss_Gohma"});
        SetVerb523(g, 0);
        for (int i = 0; i < 5; ++i) {
            Frame523(t, g);
        }
        CHECK(t.Totals().zero_fixes == 0);
    }
    {
        Table t;
        FakeGuest g;
        HeldCopy523(t, g);
        t.EndSession();
        SetVerb523(g, 0);
        for (int i = 0; i < 5; ++i) {
            Frame523(t, g);
        }
        CHECK(t.Totals().zero_fixes == 0);
    }
}

TEST_CASE("native boss: rca-brain-root-null-c9a58 a set of ours with no node (verb 0 or below) is refused") {
    Table t;
    FakeGuest g;
    HeldCopy523(t, g);
    // A re-made owner entry (a reconnect) whose state and change say 0: never put (the root would walk a null node).
    t.Receive(kActor, BossBsa{4, 0, std::nullopt, {BossChange{4, BossBrain{0, true}}}});
    for (int i = 0; i < 3; ++i) {
        CHECK(Frame523(t, g).empty());
    }
    CHECK(t.Totals().brain_refused >= 1);
    auto notes = t.TakeNotes();
    CHECK(NotesWith523(notes, "brain verb 0 set refused: no node") == 1);
    // Another refused one: said once per entry.
    t.Receive(kActor, BossBsa{5, -1, std::nullopt, {BossChange{5, BossBrain{-1, true}}}});
    CHECK(Frame523(t, g).empty());
    CHECK(NotesWith523(t.TakeNotes(), "set refused") == 0);
    // The owner's next real verb: put as before.
    t.Receive(kActor, BossBsa{6, 12, std::nullopt, {BossChange{6, BossBrain{12, true}}}});
    CHECK(Frame523(t, g) == std::vector<std::uint64_t>{12});
    CHECK(addr::BrainVerbSettable(1));
    CHECK(addr::BrainVerbSettable(62));
    CHECK_FALSE(addr::BrainVerbSettable(0));
    CHECK_FALSE(addr::BrainVerbSettable(-1));
}

TEST_CASE("native boss: row 523 a copy's verb that is not the owner's is said once per verb") {
    Table t;
    FakeGuest g;
    HeldCopy523(t, g);
    CHECK(t.OnBrainVerb(kBsa, 12, false, false, 18));  // (one own set skipped)
    t.TakeNotes();
    SetVerb523(g, 0);
    Frame523(t, g);
    SetVerb523(g, 18);
    Frame523(t, g);
    SetVerb523(g, 0);
    Frame523(t, g);
    SetVerb523(g, 5);
    Frame523(t, g);
    Frame523(t, g);
    const auto notes = t.TakeNotes();
    CHECK(NotesWith523(notes, "a copy's brain verb is 0, the owner's 18 (own sets skipped 1, started 0)") == 1);
    CHECK(NotesWith523(notes, "a copy's brain verb is 5, the owner's 18") == 1);
}

TEST_CASE("native boss: row 524 an owner's entry made again goes on above every seq it sent") {
    FakeGuest g;
    {
        // A fresh table's first entry: seq 0 (its state now), its first change 1, as before.
        Table t;
        t.SetOn(true, true);
        t.Publish({Gohma(Role::owner)});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        auto s = t.OwnerState(kActor);
        REQUIRE(s);
        CHECK(s->seq == 0);
        t.OnBrainVerb(kBsa, 3, false, false);
        s = t.OwnerState(kActor);
        REQUIRE(s);
        CHECK(s->seq == 1);
        // Two more changes (seq 3), then off our list for a Publish and back: seq 4, nothing recent; next change 5.
        t.OnBrainVerb(kBsa, 4, false, false);
        t.OnBrainVerb(kBsa, 5, false, false);
        t.Publish({});
        t.Publish({Gohma(Role::owner)});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        s = t.OwnerState(kActor);
        REQUIRE(s);
        CHECK(s->seq == 4);
        CHECK(s->recent.empty());
        t.OnBrainVerb(kBsa, 6, false, false);
        s = t.OwnerState(kActor);
        REQUIRE(s);
        CHECK(s->seq == 5);
    }
    {
        // Made ours from a copy at seq 40, made again: 41.
        Table t;
        t.SetOn(true, true);
        t.Publish({Gohma(Role::copy)});
        t.Receive(kActor, BossBsa{40, 0, std::nullopt, {}});
        t.Publish({Gohma(Role::owner)});
        t.Publish({});
        t.Publish({Gohma(Role::owner)});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        const auto s = t.OwnerState(kActor);
        REQUIRE(s);
        CHECK(s->seq == 41);
    }
}

TEST_CASE("native boss: row 524 a copy takes the owner's re-made entry's state and its next change") {
    Table owner;
    Table copy;
    FakeGuest og;
    FakeGuest cg;
    owner.SetOn(true, true);
    copy.SetOn(true, true);
    owner.Publish({Gohma(Role::owner)});
    copy.Publish({Gohma(Role::copy)});
    CHECK_FALSE(owner.Step(og, false, 0, kMain));
    for (std::int32_t v : {18, 12, 18}) {
        owner.OnBrainVerb(kBsa, v, false, false);
    }
    copy.Receive(kActor, *owner.OwnerState(kActor));
    CHECK(Frame523(copy, cg) == std::vector<std::uint64_t>{18});
    SetVerb523(cg, 18);
    // The flock leaves and re-forms on the owner's game: its entry is made again; the copy's lived through.
    owner.Publish({});
    owner.Publish({Gohma(Role::owner)});
    const std::int32_t walk = 1;
    og.Write(kBsa + addr::kBsaBrainVerb, &walk, 4);
    CHECK_FALSE(owner.Step(og, false, 0, kMain));
    copy.Receive(kActor, *owner.OwnerState(kActor));
    CHECK(Frame523(copy, cg) == std::vector<std::uint64_t>{1});  // its state now (seq 4), not dropped
    CHECK(copy.Totals().resyncs == 1);
    CHECK(NotesWith523(copy.TakeNotes(), "started again from the owner's state (seq 4)") == 1);
    SetVerb523(cg, 1);
    owner.OnBrainVerb(kBsa, 18, false, false);  // seq 5: joins in order
    copy.Receive(kActor, *owner.OwnerState(kActor));
    CHECK(Frame523(copy, cg) == std::vector<std::uint64_t>{18});
    CHECK(copy.Totals().resyncs == 1);
    CHECK(copy.Totals().seq_restarts == 0);
}

TEST_CASE("native boss: row 524 an owner whose seq went back for good is taken after kSeqBackStates states") {
    Table t;
    FakeGuest g;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, WithRecent(1, 9));
    Frame523(t, g);
    // One late state (8) between newer ones: dropped, its count starts over.
    t.Receive(kActor, WithRecent(8, 8));
    t.Receive(kActor, WithRecent(9, 10));
    CHECK(Frame523(t, g) == std::vector<std::uint64_t>{110});
    // The owner's game started again (seq from 1): 29 lower states dropped, the 30th taken as a first.
    for (int i = 1; i < Table::kSeqBackStates; ++i) {
        t.Receive(kActor, WithRecent(1, 1));
        CHECK(Frame523(t, g).empty());
    }
    CHECK(t.Totals().seq_restarts == 0);
    t.Receive(kActor, WithRecent(1, 1));
    CHECK(t.Totals().seq_restarts == 1);
    CHECK(Frame523(t, g) == std::vector<std::uint64_t>{101});
    CHECK(NotesWith523(t.TakeNotes(), "the owner's seq started again (10 -> 1)") == 1);
    // Its next change joins in order.
    t.Receive(kActor, WithRecent(1, 2));
    CHECK(Frame523(t, g) == std::vector<std::uint64_t>{102});
    // The same seq again is not a lower one.
    for (int i = 0; i < 2 * Table::kSeqBackStates; ++i) {
        t.Receive(kActor, WithRecent(1, 2));
    }
    CHECK(t.Totals().seq_restarts == 1);
}

TEST_CASE("native boss: fix-discord-u16-b1: a copy whose part is dying here takes its owner's next phase once it is gone") {
    // run cf386d5d (Barinade, a guest crash): the owner's Phase3 came 5 lines after our last phase-2 jellyfish began
    // dying here; her Unstick then ran over that jellyfish once the game had deleted it (a null ModelBind).
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    t.SetPartsDying({kActor});
    t.Receive(kActor, BossBsa{4, 5, std::nullopt, {BossChange{4, BossBrain{5, false}}}});
    for (int i = 0; i < 100; ++i) {
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    CHECK(t.CopiesHeldForParts() == std::vector<std::uint64_t>{kActor});
    CHECK(t.Totals().part_holds == 1);
    // The part is gone (its own death deleted it): the owner's phase goes in.
    t.SetPartsDying({});
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->x[1] == 5);
    CHECK(t.CopiesHeldForParts().empty());
    const auto notes = t.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(),
                      [](const std::string& n) { return n.find("a part of it is dying here") != std::string::npos; }));
}

TEST_CASE("native boss: fix-discord-u16-b1: the part hold is bounded, and another boss's part holds nothing") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    t.SetPartsDying({kActor + 0x1000});  // another boss's part
    t.Receive(kActor, BossBsa{4, 5, std::nullopt, {BossChange{4, BossBrain{5, false}}}});
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->x[1] == 5);
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    g.Write(kBsa + addr::kBsaBrainVerb, &c->x[1], 4);
    // A part that stays at life 0 (never deleted): held kPartHoldSteps at most, then the owner's changes go in.
    t.SetPartsDying({kActor});
    t.Receive(kActor, BossBsa{5, 6, std::nullopt, {BossChange{5, BossBrain{6, false}}}});
    for (std::uint64_t i = 0; i + 1 < Table::kPartHoldSteps; ++i) {
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    std::optional<CoopPuppet::Call> late;
    for (int i = 0; i < 3 && !late; ++i) {
        late = t.Step(g, false, 0, kMain);
    }
    REQUIRE(late);
    CHECK(late->x[1] == 6);
    CHECK(t.CopiesHeldForParts().empty());
    CHECK(t.Totals().part_holds == 1);
}

TEST_CASE("native boss: fix-discord-u16-b1-3: its own game going to the held owner's verb ends the hold, not forced again") {
    // Review note 2: during a hold the copy's own game may itself go to the next phase (as the owner's did); forced
    // again (SetBrainVerb with force) that phase would start a second time (another wave of jellyfish).
    // Note 1: this is also how a part left at life 0 as a step of the fight (Twinrova's fusion) costs no lag.
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    t.SetPartsDying({kActor});
    t.Receive(kActor, BossBsa{5, 6, std::nullopt,
                              {BossChange{4, BossBrain{5, false}}, BossChange{5, BossBrain{6, false}}}});
    for (int i = 0; i < 10; ++i) {
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    // Another verb of its own (not one of the owner's held ones): still held.
    at = 7;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.CopiesHeldForParts() == std::vector<std::uint64_t>{kActor});
    CHECK(t.CopiesKeepingOwnKeys() == std::vector<std::uint64_t>{kActor});
    at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    // Its own game goes to 5, the owner's next phase, with the part still dying: the hold ends, 5 is left out as
    // already so, and the owner's 6 after it goes in.
    at = 5;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->x[1] == 6);
    CHECK(t.Totals().part_hold_own == 1);
    CHECK(t.Totals().part_held_already == 1);
    CHECK(t.CopiesHeldForParts().empty());
    CHECK(t.CopiesKeepingOwnKeys().empty());
    CHECK(t.Totals().part_holds == 1);
}

TEST_CASE("native boss: fix-discord-u16-b1-3: a held owner's verb the copy is not in still goes in once the part is gone") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    t.SetPartsDying({kActor});
    t.Receive(kActor, BossBsa{4, 5, std::nullopt, {BossChange{4, BossBrain{5, false}}}});
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    t.SetPartsDying({});
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->x[1] == 5);
    CHECK(t.Totals().part_held_already == 0);
    CHECK(t.Totals().part_hold_own == 0);
}

namespace {

// fix-boss-hold-multiverb: a copy at brain verb 4 whose part is dying here, its owner's verbs `held` queued (seqs from
// 4), then its own game goes to `own` with the part still dying. Returns the SetBrainVerb verbs called after that
// (each one taken by the game) over 20 steps.
std::vector<std::uint32_t> HeldChainThenOwn(Table& t, const std::vector<std::int32_t>& held, std::int32_t own) {
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    t.SetPartsDying({kActor});
    std::vector<BossChange> recent;
    std::uint32_t seq = 4;
    for (const std::int32_t v : held) {
        recent.push_back(BossChange{seq++, BossBrain{v, false}});
    }
    t.Receive(kActor, BossBsa{seq - 1, held.back(), std::nullopt, recent});
    for (int i = 0; i < 10; ++i) {
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    CHECK(t.CopiesHeldForParts() == std::vector<std::uint64_t>{kActor});
    at = own;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    std::vector<std::uint32_t> called;
    bool made = false;
    for (int i = 0; i < 20; ++i) {
        auto c = t.Step(g, std::exchange(made, false), 0, kMain);
        if (c) {
            called.push_back(c->x[1]);
            at = static_cast<std::int32_t>(c->x[1]);
            g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);  // (the game took it)
            made = true;
        }
    }
    CHECK(t.CopiesHeldForParts().empty());
    CHECK(t.Totals().part_hold_own == 1);
    return called;
}

}  // namespace

TEST_CASE("native boss: fix-boss-hold-multiverb: 2 held owner's verbs, its own game at the last: neither forced") {
    // Review watch (review-fix-discord-u16-b1-3 note 2): held 5 then 6, its own game goes to 6 by itself. Before:
    // 5 was forced (back a phase), then 6 forced again (that phase started a second time).
    Table t;
    CHECK(HeldChainThenOwn(t, {5, 6}, 6).empty());
    CHECK(t.Totals().part_held_already == 2);
}

TEST_CASE("native boss: fix-boss-hold-multiverb: 3 held owner's verbs, its own game at the middle: only the last goes in") {
    Table t;
    CHECK(HeldChainThenOwn(t, {5, 6, 7}, 6) == std::vector<std::uint32_t>{7});
    CHECK(t.Totals().part_held_already == 2);
}

TEST_CASE("native boss: fix-boss-hold-multiverb: 3 held owner's verbs, its own game at the last: none forced") {
    Table t;
    CHECK(HeldChainThenOwn(t, {5, 6, 7}, 7).empty());
    CHECK(t.Totals().part_held_already == 3);
}

TEST_CASE("native boss: fix-boss-hold-multiverb: its own game at the first of 2: the owner's later one still goes in once") {
    Table t;
    CHECK(HeldChainThenOwn(t, {5, 6}, 5) == std::vector<std::uint32_t>{6});
    CHECK(t.Totals().part_held_already == 1);
}

TEST_CASE("native boss: fix-boss-hold-multiverb: an owner's chain back to the same verb: only up to the first is passed") {
    // 5, 6, 5 with its own game at 5: it reached the first 5 only; the owner's 6 and its 5 after are new to it.
    Table t;
    CHECK(HeldChainThenOwn(t, {5, 6, 5}, 5) == std::vector<std::uint32_t>{6, 5});
    CHECK(t.Totals().part_held_already == 1);
}

// fix-enemy-move-not-taken-0141 (rows 543, 548): a copy whose own AI asks the put move on (changed 0) takes the slot
// first every frame (OnActionVerb lets that repeat through, the game runs it), so our put of the same move was answered
// busy on every retry and every heal: "asked again 3 times, not taken" while the copy ran it.
TEST_CASE("native boss: fix-enemy-move-not-taken: its own AI asks the owner's move on: no heal, nothing given up") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    PutIn(t, g, 235, addr::kActionSlotBusy);
    for (int i = 0; i < Table::kBusyAsks; ++i) {  // (row 211's retries, all busy: put_action is 235, not taken)
        REQUIRE(FramesToAsk(t, g, 2) > 0);
        CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
    }
    int asks = 0;
    for (std::uint64_t i = 0; i < 10 * Table::kHealSteps; ++i) {
        CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(235, kNode), false, false));  // its repeat: the game runs it
        if (t.Step(g, false, 0, kMain)) {
            ++asks;
            CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
        }
    }
    CHECK(asks == 0);
    CHECK(t.Totals().heal_asks == 0);
    CHECK(t.Totals().heal_given_up == 0);
    CHECK(t.Totals().heal_own_runs == 1);
}

TEST_CASE("native boss: fix-enemy-move-not-taken: a heal answered busy by its own ask of that move is taken, not said") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    PutIn(t, g, 235, addr::kActionSlotBusy);
    for (int i = 0; i < Table::kBusyAsks; ++i) {
        REQUIRE(FramesToAsk(t, g, 2) > 0);
        CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
    }
    t.TakeNotes();
    REQUIRE(FramesToAsk(t, g, Table::kHealSteps + 5) > 0);  // the heal (its AI asked nothing for 30 frames)
    CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(235, kNode), false, false));  // this frame its AI asks it on first
    CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
    CHECK(t.Totals().action_busy_own_runs == 1);
    CHECK(FramesToAsk(t, g, 10 * Table::kHealSteps) == 0);  // taken: never asked again
    CHECK(t.Totals().heal_given_up == 0);
    for (const std::string& n : t.TakeNotes()) {
        CHECK(n.find("not taken") == std::string::npos);
    }
}

TEST_CASE("native boss: fix-enemy-move-not-taken: the owner's next move answered busy by its repeat of the old one "
          "goes in next frame") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    PutIn(t, g, 40, addr::kActionTaken);
    CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(40, kNode), false, false));  // its repeat of the put move runs
    const BossAction next = PlainAction(41, true);
    t.Receive(kActor, BossBsa{3, 2, next, {BossChange{3, next}}});
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 41);
    CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));  // its repeat of 40 took the slot this frame
    CHECK(t.Totals().action_busy_own_runs == 0);                   // (another move: not running)
    // Next frame its repeat of 40 waits (answered taken, the game not called), and 41 goes in.
    CHECK(t.OnActionVerb(kBsa, PlainAsk(40, kNode), false, false));
    CHECK(t.Totals().own_repeats_held == 1);
    c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 41);
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    // Taken: its repeats of 41 run again, nothing held.
    CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(41, kNode), false, false));
    CHECK(t.Totals().own_repeats_held == 1);
    CHECK(FramesToAsk(t, g, 10 * Table::kHealSteps) == 0);
}

// fix-enemy-late-move-busy-0141: a copy's own move made late, answered busy because its own AI's ask of that frame
// took the slot first (the game runs every ask of a copy in its own time, or of one made ours).
namespace {
enum class LateAsk { same, other, none };
void LateMoveBusy(bool made_ours, LateAsk ai) {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.OnActionVerb(kBsa, GameRequest(30, kNode), true, false));  // its reaction, skipped as a copy
    if (made_ours) {
        t.NoteOwnHit(kActor);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        t.Publish({Gohma(Role::owner)});
        REQUIRE(t.Totals().made_ours_late == 1);
    } else {
        t.SetEvent(true);
    }
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kMalloc);
    t.TakeNotes();
    // This frame its AI asks first (the game runs it), then our late call of 30.
    if (ai != LateAsk::none) {
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(ai == LateAsk::same ? 30 : 31, kNode), false, false));
    }
    c = t.Step(g, true, kBlock, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 30);
    CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
    CHECK(t.Totals().copy_own_late == 1);
    bool said = false;
    for (const std::string& n : t.TakeNotes()) {
        said = said || n.find("its own move made late was not taken") != std::string::npos;
    }
    CHECK_FALSE(said);  // (residual-0142: an unknown taker: asked again first, said only at the bound)
    CHECK(t.Totals().late_busy_own_runs == (ai == LateAsk::same ? 1 : 0));
    CHECK(t.Totals().late_busy_stale == (ai == LateAsk::other ? 1 : 0));
    CHECK(t.Totals().late_busy_again == (ai == LateAsk::none ? 1 : 0));
    CHECK(t.Totals().action_slot_busy == 0);
    if (ai == LateAsk::none) {
        // fix-enemy-late-move-busy-residual-0142: the late move must still run: asked again next frame, kBusyAsks
        // times (never twice in one frame), then said once and dropped.
        for (int i = 0; i < Table::kBusyAsks; ++i) {
            auto n = t.Step(g, false, 0, kMain);
            REQUIRE(n);
            CHECK(n->function == kMain + addr::kRequestActionVerb);
            CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 30);
            CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
        }
        CHECK(t.Totals().late_busy_again == Table::kBusyAsks);
        CHECK(t.Totals().action_slot_busy == 1);
        for (const std::string& n : t.TakeNotes()) {
            said = said || n.find("its own move made late was not taken") != std::string::npos;
        }
        CHECK(said);
    }
    // Out of its queue either way: 30 is never asked again.
    for (int i = 0; i < 5; ++i) {
        if (auto n = t.Step(g, false, 0, kMain)) {
            CHECK(n->function != kMain + addr::kRequestActionVerb);
            CHECK_FALSE(t.Step(g, true, 0, kMain));
        }
    }
}
}  // namespace

TEST_CASE("native boss: fix-enemy-late-move-busy: late move busy by its AI's same ask is taken, not said") {
    SUBCASE("our event (own time)") { LateMoveBusy(false, LateAsk::same); }
    SUBCASE("made ours after our hit (phase 6)") { LateMoveBusy(true, LateAsk::same); }
}

TEST_CASE("native boss: fix-enemy-late-move-busy: late move busy by its AI's newer ask of another move is stale, "
          "dropped quietly") {
    SUBCASE("our event (own time)") { LateMoveBusy(false, LateAsk::other); }
    SUBCASE("made ours after our hit (phase 6)") { LateMoveBusy(true, LateAsk::other); }
}

TEST_CASE("native boss: fix-enemy-late-move-busy: late move busy with no taker seen is asked again kBusyAsks frames, "
          "then said") {
    SUBCASE("our event (own time)") { LateMoveBusy(false, LateAsk::none); }
    SUBCASE("made ours after our hit (phase 6)") { LateMoveBusy(true, LateAsk::none); }
}

// fix-enemy-late-move-busy-residual-0142 (row 777): two late moves for one slot. Several calls go out a frame and the
// round serves the same enemy again, so the second late move is asked in the frame the first one took the slot: the
// game answers it busy, with no ask of its AI in game_asks. The same verb (its AI's repeat, kept skipped): the game runs
// it, taken, not said. Another verb (a death after a hit reaction): it is the newer ask, so it goes in next frame.
namespace {
void TwoLateOneFrame(bool made_ours, bool same) {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    FakeGuest g;
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    const std::int32_t second = same ? 30 : 31;
    CHECK(t.OnActionVerb(kBsa, GameRequest(30, kNode), true, false));      // its reaction, skipped as a copy
    CHECK(t.OnActionVerb(kBsa, GameRequest(second, kNode), true, false));  // and its next ask, skipped too
    if (made_ours) {
        t.NoteOwnHit(kActor);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        t.Publish({Gohma(Role::owner)});
        REQUIRE(t.Totals().made_ours_late == 1);
    } else {
        t.SetEvent(true);
    }
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kMalloc);
    t.TakeNotes();
    c = t.Step(g, true, kBlock, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 30);
    c = t.Step(g, true, addr::kActionTaken, kMain);  // the same frame: the round serves it again
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == second);
    CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));  // our late 30 took the slot this frame
    CHECK(t.Totals().late_busy_own_runs == (same ? 1 : 0));
    CHECK(t.Totals().late_busy_again == (same ? 0 : 1));
    CHECK(t.Totals().late_busy_stale == 0);
    CHECK(t.Totals().action_slot_busy == 0);
    if (!same) {
        c = t.Step(g, false, 0, kMain);  // next frame: 31 goes in
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kRequestActionVerb);
        CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 31);
        CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    }
    bool said = false;
    for (const std::string& n : t.TakeNotes()) {
        said = said || n.find("its own move made late was not taken") != std::string::npos;
    }
    CHECK_FALSE(said);
    CHECK(t.Totals().copy_own_late == (same ? 2 : 3));
    for (int i = 0; i < 5; ++i) {  // (both out of its queue)
        if (auto n = t.Step(g, false, 0, kMain)) {
            CHECK(n->function != kMain + addr::kRequestActionVerb);
            CHECK_FALSE(t.Step(g, true, 0, kMain));
        }
    }
}
}  // namespace

TEST_CASE("native boss: fix-enemy-late-move-busy-residual: a late move busy by our own late move of that frame") {
    SUBCASE("same verb, our event") { TwoLateOneFrame(false, true); }
    SUBCASE("same verb, made ours") { TwoLateOneFrame(true, true); }
    SUBCASE("another verb, our event: next frame") { TwoLateOneFrame(false, false); }
    SUBCASE("another verb, made ours: next frame") { TwoLateOneFrame(true, false); }
}

// fix-enemy-move-heal-giveup-0141 (row 604): the owner's move answered busy, and healed, with no own ask of it seen
// (own_moves stale or never written: a request our wraps never saw filled the slot). The game's own record of the slot
// (ActionVerbAt, BSA +0x54) says whether the copy's body runs that verb.
namespace {
void SlotVerb(FakeGuest& g, std::int32_t verb) {
    g.Write(addr::ActionVerbAt(kBsa, 0), &verb, 4);
}
void BusyPastRetries(Table& t, FakeGuest& g) {
    for (int i = 0; i < Table::kBusyAsks; ++i) {  // (row 211: a new start, retried kBusyAsks times, all busy)
        REQUIRE(FramesToAsk(t, g, 2) > 0);
        CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
    }
}
}  // namespace

TEST_CASE("native boss: fix-enemy-move-heal-giveup: its slot runs the owner's verb: no heal, nothing given up") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    PutIn(t, g, 235, addr::kActionSlotBusy);
    BusyPastRetries(t, g);
    t.TakeNotes();
    SlotVerb(g, 235);  // (its AI asked nothing we saw: own_moves holds no 235)
    CHECK(FramesToAsk(t, g, 10 * Table::kHealSteps) == 0);
    CHECK(t.Totals().heal_asks == 0);
    CHECK(t.Totals().heal_given_up == 0);
    CHECK(t.Totals().heal_slot_runs == 1);
    for (const std::string& n : t.TakeNotes()) {
        CHECK(n.find("not taken") == std::string::npos);
    }
}

TEST_CASE("native boss: fix-enemy-move-heal-giveup: a heal answered busy while its slot runs the verb is taken, not said") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    PutIn(t, g, 235, addr::kActionSlotBusy);
    BusyPastRetries(t, g);
    t.TakeNotes();
    SlotVerb(g, 40);
    REQUIRE(FramesToAsk(t, g, Table::kHealSteps + 5) > 0);  // the heal: its slot runs another verb
    SlotVerb(g, 235);  // its slot runs 235 (a request we never saw took the slot this frame)
    const auto again = t.Totals().action_busy_again;
    CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
    CHECK(t.Totals().action_busy_slot_runs == 1);
    CHECK(t.Totals().action_busy_own_runs == 0);
    CHECK(t.Totals().action_busy_again == again);  // (not retried)
    CHECK(FramesToAsk(t, g, 10 * Table::kHealSteps) == 0);  // the heal reads 235 again: taken, never asked again
    CHECK(t.Totals().heal_slot_runs == 1);
    CHECK(t.Totals().heal_given_up == 0);
    for (const std::string& n : t.TakeNotes()) {
        CHECK(n.find("not taken") == std::string::npos);
    }
}

TEST_CASE("native boss: fix-enemy-move-heal-giveup: busy while its slot runs the verb, then the update runs another: healed") {
    // review: +0x54 is the verb before this frame's request; the request that took the slot may be another move.
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    PutIn(t, g, 235, addr::kActionSlotBusy);
    BusyPastRetries(t, g);
    SlotVerb(g, 40);
    REQUIRE(FramesToAsk(t, g, Table::kHealSteps + 5) > 0);  // the heal
    SlotVerb(g, 235);
    CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
    CHECK(t.Totals().action_busy_slot_runs == 1);
    SlotVerb(g, 40);  // the game's update ran the unseen request: another move
    const auto asks = t.Totals().heal_asks;
    REQUIRE(FramesToAsk(t, g, Table::kHealSteps + 5) > 0);  // not left: healed again
    CHECK(t.Totals().heal_asks == asks + 1);
    CHECK(t.Totals().heal_slot_runs == 0);
}

TEST_CASE("native boss: fix-enemy-move-heal-giveup: the owner's new start busy while its slot runs the verb is asked again") {
    // A new start (changed 1) must go in (its bite starts over): row 211's retries, as before.
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    SlotVerb(g, 235);
    PutIn(t, g, 235, addr::kActionSlotBusy);
    CHECK(t.Totals().action_busy_slot_runs == 0);
    CHECK(t.Totals().action_busy_again == 1);
    REQUIRE(FramesToAsk(t, g, 2) > 0);
}

TEST_CASE("native boss: fix-enemy-move-heal-giveup: given up, the line says what was there instead") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    SlotVerb(g, 40);
    PutIn(t, g, 235, addr::kActionSlotBusy);
    BusyPastRetries(t, g);
    t.TakeNotes();
    // (fix-enemy-move-heal-residual-0142: verb 40 holds the slot past kHealHoldSteps: the tries go on, said)
    for (std::uint64_t i = 0; i < Table::kHealHoldSteps + 10 * Table::kHealSteps; ++i) {
        if (t.Step(g, false, 0, kMain)) {
            CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
        }
    }
    CHECK(t.Totals().heal_given_up == 1);
    bool said = false;
    for (const std::string& n : t.TakeNotes()) {
        if (n.find("asked again 3 times, not taken") != std::string::npos) {
            said = true;
            CHECK(n.find("; slot runs verb 40, own run none, its AI's last ask verb 12 old, variation not known)") != std::string::npos);
        }
    }
    CHECK(said);
    CHECK(t.Totals().heal_held == 1);
}

// (the heal's tests ask verb 235 for "a move of the owner's"; the rows' own verb, 233, is the game's far-distance one:
// never asked since fix-enemy-verb233-cause-0153, its tests below.)
// fix-enemy-move-heal-residual-0142 (row 822, v0.14.1): Withered Deku Baba's slot runs verb 40, its AI's last ask there
// is the owner's 235 (old), and every ask of 235 is answered busy: verb 40 holds the slot. The heal waits for it to end
// and asks then: taken, nothing given up.
namespace {
void Busy(Table& t, FakeGuest& g) {  // (a heal's ask answered busy, and row 211's kBusyAsks retries)
    CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
    BusyPastRetries(t, g);
}
void Row822(Table& t, FakeGuest& g) {
    PutIn(t, g, 235, addr::kActionTaken);
    CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(235, kNode), false, false));  // its AI asks 235 on: the game runs it
    CHECK(FramesToAsk(t, g, 2 * Table::kOwnMoveSteps) == 0);
    const BossAction run = PlainAction(40, true);  // the owner's usual swap: 40, then 235 again
    t.Receive(kActor, BossBsa{3, 2, run, {BossChange{3, run}}});
    REQUIRE(FramesToAsk(t, g, 2) > 0);
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    SlotVerb(g, 40);
    const BossAction back = PlainAction(235, true);
    t.Receive(kActor, BossBsa{4, 2, back, {BossChange{4, back}}});
    REQUIRE(FramesToAsk(t, g, 2) > 0);
    Busy(t, g);
    t.TakeNotes();
    REQUIRE(FramesToAsk(t, g, Table::kHealSteps + 5) > 0);  // the heal's first try
    Busy(t, g);
}
}  // namespace

TEST_CASE("native boss: fix-enemy-move-heal-residual: verb 40 holds the slot: the owner's 235 asked once it ends") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    Row822(t, g);
    CHECK(FramesToAsk(t, g, 10 * Table::kHealSteps) == 0);  // held: no try spent inside it, nothing said
    CHECK(t.Totals().heal_held == 1);
    CHECK(t.Totals().heal_given_up == 0);
    SlotVerb(g, 12);  // verb 40 ended (its idle)
    REQUIRE(FramesToAsk(t, g, 2) > 0);  // asked at once
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 235);
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    CHECK(t.Totals().heal_hold_ended == 1);
    CHECK(FramesToAsk(t, g, Table::kHealHoldSteps + 10 * Table::kHealSteps) == 0);  // taken: never asked again
    CHECK(t.Totals().heal_asks == 2);
    CHECK(t.Totals().heal_given_up == 0);
    for (const std::string& n : t.TakeNotes()) {
        CHECK(n.find("asked again 3 times") == std::string::npos);
    }
}

TEST_CASE("native boss: fix-enemy-move-heal-residual: the last try spent on a hold is asked again when it ends") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    SlotVerb(g, 40);
    PutIn(t, g, 235, addr::kActionSlotBusy);
    BusyPastRetries(t, g);
    // Every try answered busy; verb 40 holds past kHealHoldSteps (two tries), then verb 41 from the last try on.
    for (std::uint64_t i = 0; i < Table::kHealHoldSteps + 10 * Table::kHealSteps; ++i) {
        if (t.Step(g, false, 0, kMain)) {
            Busy(t, g);
            if (t.Totals().heal_asks == Table::kHealTries - 1) {
                break;  // (the second try answered)
            }
        }
    }
    REQUIRE(t.Totals().heal_asks == Table::kHealTries - 1);  // (the first hold ran past kHealHoldSteps)
    SlotVerb(g, 41);  // another move holds it from the last try on
    REQUIRE(FramesToAsk(t, g, Table::kHealSteps + 5) > 0);
    Busy(t, g);
    CHECK(FramesToAsk(t, g, 5 * Table::kHealSteps) == 0);  // not given up: held
    CHECK(t.Totals().heal_given_up == 0);
    SlotVerb(g, 12);
    REQUIRE(FramesToAsk(t, g, 2) > 0);  // the last try, given back, asked now
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    CHECK(FramesToAsk(t, g, 10 * Table::kHealSteps) == 0);
    CHECK(t.Totals().heal_asks == Table::kHealTries + 1);
    CHECK(t.Totals().heal_given_up == 0);
}

TEST_CASE("native boss: fix-enemy-move-heal-residual: a last-try hold that ends with nothing running is asked again") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    SlotVerb(g, 40);
    PutIn(t, g, 235, addr::kActionSlotBusy);
    BusyPastRetries(t, g);
    for (std::uint64_t i = 0; i < Table::kHealHoldSteps + 10 * Table::kHealSteps; ++i) {
        if (t.Step(g, false, 0, kMain)) {
            Busy(t, g);
            if (t.Totals().heal_asks == Table::kHealTries - 1) {
                break;
            }
        }
    }
    REQUIRE(t.Totals().heal_asks == Table::kHealTries - 1);
    SlotVerb(g, 41);
    REQUIRE(FramesToAsk(t, g, Table::kHealSteps + 5) > 0);
    Busy(t, g);
    CHECK(FramesToAsk(t, g, 5 * Table::kHealSteps) == 0);  // held
    SlotVerb(g, 0);  // the move ended, the slot runs nothing
    REQUIRE(FramesToAsk(t, g, 2) > 0);  // the last try, given back, asked now (not given up)
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    CHECK(t.Totals().heal_hold_ended == 1);
    CHECK(t.Totals().heal_given_up == 0);
}


// fix-enemy-move-same-verb-0143 (rows 837-888, v0.14.1/v0.14.2): Blue Tektite's owner asks verb 40 by plug (a named
// variation; Keese 40, Guay and Poe 1 too). The copy's slot runs verb 40 already, but SlotRuns cannot tell the
// variation, and every ask of the owner's is answered busy: the run holds the slot. Held like another verb, asked when
// it ends; its AI asking the owner's variation on is the owner's move (taken, nothing said).
namespace {
constexpr std::uint64_t kJump = 0x5100000;  // its own AI's plug string, the owner's variation's name
void PutInNamed(Table& t, FakeGuest& g, std::int32_t verb, std::uint64_t result) {
    t.Publish({Gohma(Role::copy)});
    CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(12, kNode), true, false));  // its node (no owner's state: runs)
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    BossAction a = *ActionFromRequest(GameRequest(verb, 0, false));  // the owner's, by plug: no place
    a.changed = true;
    t.Receive(kActor, BossBsa{2, 2, a, {BossChange{2, a}}}, BossVariants{{{2, "Jump"}}});
    REQUIRE(t.Step(g, false, 0, kMain));  // the block
    auto c = t.Step(g, true, kBlock, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == verb);
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kReqHasPlug) == 1);
    CHECK_FALSE(t.Step(g, true, result, kMain));
}
std::size_t NotTakenNotes(Table& t) {  // (the give-up line; a busy answer's own note is said as before)
    std::size_t n = 0;
    for (const std::string& s : t.TakeNotes()) {
        n += s.find("asked again 3 times, not taken") != std::string::npos ? 1 : 0;
    }
    return n;
}
}  // namespace

TEST_CASE("native boss: fix-enemy-move-same-verb: its slot runs the owner's verb in another variation: held, asked at its end") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    SlotVerb(g, 40);
    PutInNamed(t, g, 40, addr::kActionSlotBusy);
    BusyPastRetries(t, g);
    CHECK(t.Totals().action_busy_slot_runs == 0);  // (a named variation: the slot's verb does not say taken)
    t.TakeNotes();
    REQUIRE(FramesToAsk(t, g, Table::kHealSteps + 5) > 0);  // the heal's first try
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kReqHasPlug) == 1);
    Busy(t, g);
    CHECK(FramesToAsk(t, g, 10 * Table::kHealSteps) == 0);  // held: no try spent inside it, nothing said
    CHECK(t.Totals().heal_held == 1);
    CHECK(t.Totals().heal_held_same_verb == 1);
    CHECK(t.Totals().heal_slot_runs == 0);
    CHECK(t.Totals().heal_given_up == 0);
    SlotVerb(g, 12);  // its run of 40 ended
    REQUIRE(FramesToAsk(t, g, 2) > 0);  // asked at once, in the owner's variation
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 40);
    CHECK(g.Get<std::uint8_t>(kBlock + addr::kReqHasPlug) == 1);
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    SlotVerb(g, 40);  // the owner's jump runs
    CHECK(t.Totals().heal_hold_ended == 1);
    CHECK(FramesToAsk(t, g, Table::kHealHoldSteps + 10 * Table::kHealSteps) == 0);  // taken: never asked again
    CHECK(t.Totals().heal_asks == 2);
    CHECK(t.Totals().heal_given_up == 0);
    CHECK(NotTakenNotes(t) == 0);
}

TEST_CASE("native boss: fix-enemy-move-same-verb: its AI asks the owner's variation on: taken, nothing said") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    g.Write(kJump, "Jump", 5);
    SlotVerb(g, 40);
    PutInNamed(t, g, 40, addr::kActionSlotBusy);
    BusyPastRetries(t, g);
    t.TakeNotes();
    CHECK_FALSE(t.OnActionVerb(kBsa, PlugRequest(40, kNode, kJump), false, false, "Jump"));  // the game runs it
    CHECK(FramesToAsk(t, g, Table::kHealHoldSteps + 10 * Table::kHealSteps) == 0);
    CHECK(t.Totals().heal_own_runs == 1);
    CHECK(t.Totals().heal_asks == 0);
    CHECK(t.Totals().heal_held == 0);
    CHECK(t.Totals().heal_given_up == 0);
    CHECK(NotTakenNotes(t) == 0);
}

// fix-enemy-heal-hold-verb40-0144 (row 1218, v0.14.3): row 822's shape, but its game does not update the copy: slot 0's
// record keeps kRecordTookRequest past kHealHoldSteps. The heal waits (no try, no give-up), says it once per kind, and
// asks the owner's 235 the moment the copy updates (the bit cleared).
namespace {
constexpr std::uint64_t kRecord = 0x5000000;
void RecordTook(FakeGuest& g, bool took) {
    const std::uint64_t record = kRecord;
    g.Write(kBsa + addr::kBsaActionRecords, &record, sizeof record);
    const std::uint8_t flags = took ? 0x0b : 0x09;  // (bit 0 a move, bit 3 as the accept path sets it)
    g.Write(kRecord + addr::kRecordFlags, &flags, sizeof flags);
}
}  // namespace

// fix-enemy-late-move-busy-r2-0152: a late move whose slot took a request before the enemy's last update. Only that
// update frees the slot, and our steps go on without it: the tries were all spent on one old request.
namespace {
void LateMove(Table& t, FakeGuest& g, bool made_ours) {  // its late 30 is due from the next step on
    t.SetOn(true, true);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    const std::int32_t at = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &at, 4);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK(t.OnActionVerb(kBsa, GameRequest(30, kNode), true, false));
    if (made_ours) {
        t.NoteOwnHit(kActor);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        t.Publish({Gohma(Role::owner)});
        REQUIRE(t.Totals().made_ours_late == 1);
    } else {
        t.SetEvent(true);
    }
    t.TakeNotes();
}
void ActorReads(FakeGuest& g, std::uint32_t state, std::uint32_t mask) {
    const std::uint64_t actor = kActor;
    g.Write(kBsa + addr::kBsaActor, &actor, sizeof actor);
    g.Write(kActor + addr::kActorState, &state, sizeof state);
    g.Write(kActor + addr::kActorRequestMask, &mask, sizeof mask);
}
int LateNotTaken(Table& t) {
    int n = 0;
    for (const std::string& s : t.TakeNotes()) {
        n += s.find("its own move made late was not taken") != std::string::npos ? 1 : 0;
    }
    return n;
}
// The step (1 on) our caller asks the action function, the block's allocation answered on the way; 0: not asked.
std::uint64_t StepsToLate(Table& t, FakeGuest& g, std::uint64_t steps) {
    for (std::uint64_t i = 1; i <= steps; ++i) {
        auto c = t.Step(g, false, 0, kMain);
        if (c && c->function == kMain + addr::kMalloc) {
            c = t.Step(g, true, kBlock, kMain);
        }
        if (c) {
            CHECK(c->function == kMain + addr::kRequestActionVerb);
            return i;
        }
    }
    return 0;
}
void LateWhileStopped(bool made_ours, std::uint32_t state, std::uint32_t mask) {
    Table t;
    FakeGuest g;
    LateMove(t, g, made_ours);
    RecordTook(g, true);
    ActorReads(g, state, mask);
    CHECK(StepsToLate(t, g, 3 * Table::kLateHoldSteps) == 0);  // no try spent, however long it is not updated
    CHECK(t.Totals().late_held == 1);
    const auto said = [&t](const char* what) {
        int n = 0;
        for (const std::string& s : t.TakeNotes()) {
            n += s.find(what) != std::string::npos ? 1 : 0;
        }
        return n;
    };
    CHECK(said("its own move made late (verb 30) waits") == 1);  // (once; and no "not taken" line, below)
    CHECK(t.Totals().action_slot_busy == 0);
    ActorReads(g, 4, 0);
    RecordTook(g, false);  // it updates again
    REQUIRE(StepsToLate(t, g, 1) == 1);
    CHECK(said("its own move made late (verb 30) goes in now: its slot is free after") == 1);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 30);
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    CHECK(t.Totals().late_busy_again == 0);
    CHECK(LateNotTaken(t) == 0);
}
}  // namespace

TEST_CASE("native boss: fix-enemy-late-move-busy-r2: a late move waits while its game does not update the enemy") {
    SUBCASE("our event, its update gated") { LateWhileStopped(false, 4, 0x80); }
    SUBCASE("made ours, its update gated") { LateWhileStopped(true, 4, 0x80); }
    SUBCASE("made ours, a far model") { LateWhileStopped(true, 4, 0x1); }
    SUBCASE("made ours, asleep") { LateWhileStopped(true, 6, 0); }
}

TEST_CASE("native boss: fix-enemy-late-move-busy-r2: a slot always taken by a holder never seen: tried, then said once") {
    Table t;
    FakeGuest g;
    LateMove(t, g, true);
    RecordTook(g, true);
    ActorReads(g, 4, 0);  // (updated: no sign of a stop)
    CHECK(StepsToLate(t, g, Table::kLateHoldSteps) == 0);
    for (int i = 0; i <= Table::kBusyAsks; ++i) {
        REQUIRE(StepsToLate(t, g, 1) == 1);
        CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
    }
    CHECK(LateNotTaken(t) == 1);
    CHECK(StepsToLate(t, g, 5) == 0);  // (out of its queue)
}

TEST_CASE("native boss: fix-enemy-late-move-busy-r2: its AI's own choice as it updates again: the waiting one is stale") {
    Table t;
    FakeGuest g;
    LateMove(t, g, true);
    RecordTook(g, true);
    ActorReads(g, 4, 0x80);
    CHECK(StepsToLate(t, g, 40) == 0);
    ActorReads(g, 4, 0);
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(31, kNode), true, false));  // its update: its AI's 31 takes the slot
    REQUIRE(StepsToLate(t, g, 1) == 1);
    CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
    CHECK(t.Totals().late_busy_stale == 1);
    CHECK(LateNotTaken(t) == 0);
    CHECK(StepsToLate(t, g, 5) == 0);
}

TEST_CASE("native boss: fix-enemy-late-move-busy-r2: its move started over as ours waits while its game does not update it") {
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto rush = ActionFromRequest(GameRequest(9, 0));
    REQUIRE(rush);
    rush->flags = 0;
    Table t;
    t.SetOn(true, true);
    t.Publish({Phantom(Role::copy)});
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false));
    t.Receive(kActor, BossBsa{3, 6, rush, {}});
    REQUIRE(StepsToLate(t, g, 1) == 1);
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    t.Publish({Phantom(Role::owner)});
    RecordTook(g, true);
    ActorReads(g, 4, 0x80);
    CHECK(StepsToLate(t, g, 60) == 0);
    CHECK(t.Totals().owner_restarted == 0);
    RecordTook(g, false);
    REQUIRE(StepsToLate(t, g, 1) == 1);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 9);
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    CHECK(t.Totals().owner_restarted == 1);
}

TEST_CASE("native boss: fix-enemy-late-move-busy-r2: a waiting late move is gone once another player's game runs the enemy") {
    Table t;
    FakeGuest g;
    LateMove(t, g, true);
    RecordTook(g, true);
    ActorReads(g, 4, 0x80);
    CHECK(StepsToLate(t, g, 40) == 0);
    t.Publish({Gohma(Role::copy)});  // the enemy we are far from: the player near it takes it over
    t.Receive(kActor, BossBsa{9, 4, std::nullopt, {}});
    ActorReads(g, 4, 0);
    RecordTook(g, false);
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    SUBCASE("our event later: the old move does not play") {
        t.SetEvent(true);
        CHECK(StepsToLate(t, g, 5) == 0);
    }
    SUBCASE("made ours again after our hit, nothing asked since: not taken for a late move of that hit") {
        t.NoteOwnHit(kActor);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        t.Publish({Gohma(Role::owner)});
        CHECK(t.Totals().made_ours_late == 1);  // (the first time only)
    }
}

TEST_CASE("native boss: fix-enemy-late-move-busy-r2: the far-distance move in its slot does not make a late move stale") {
    Table t;
    FakeGuest g;
    LateMove(t, g, true);
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(addr::kVerbModelOnlyLod, kNode), true, false));
    RecordTook(g, true);
    ActorReads(g, 4, 0);
    CHECK(StepsToLate(t, g, 3) == 0);
    RecordTook(g, false);
    REQUIRE(StepsToLate(t, g, 1) == 1);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 30);
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    CHECK(t.Totals().late_busy_stale == 0);
}

TEST_CASE("native boss: fix-enemy-heal-hold-verb40: no update holds verb 40 past kHealHoldSteps: waits, asks once it updates") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    Row822(t, g);
    RecordTook(g, true);
    const std::uint64_t actor = kActor;
    g.Write(kBsa + addr::kBsaActor, &actor, sizeof actor);
    const std::uint32_t mask = 0x80;  // (a gate request on the copy's actor)
    g.Write(kActor + addr::kActorRequestMask, &mask, sizeof mask);
    CHECK(FramesToAsk(t, g, Table::kHealHoldSteps + 10 * Table::kHealSteps) == 0);  // no try, no give-up
    CHECK(t.Totals().heal_given_up == 0);
    CHECK(t.Totals().heal_update_held == 1);
    int said = 0;
    for (const std::string& n : t.TakeNotes()) {
        CHECK(n.find("asked again 3 times") == std::string::npos);
        if (n.find("verb 235) waits for its game to update it: its slot (verb 40)") != std::string::npos) {
            ++said;
            CHECK(n.find("(its update: gated (requests ") != std::string::npos);
        }
    }
    CHECK(said == 1);
    CHECK(FramesToAsk(t, g, Table::kHealHoldSteps + 10 * Table::kHealSteps) == 0);
    CHECK(t.TakeNotes().empty());  // (said once per kind)
    RecordTook(g, false);  // the copy updated
    REQUIRE(FramesToAsk(t, g, 2) > 0);  // asked at once
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 235);
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    CHECK(t.Totals().heal_hold_ended == 1);
    CHECK(FramesToAsk(t, g, Table::kHealHoldSteps + 10 * Table::kHealSteps) == 0);  // taken: never asked again
    CHECK(t.Totals().heal_given_up == 0);
}

TEST_CASE("native boss: fix-enemy-heal-hold-verb40: a free slot record (updated, took nothing) is asked, not waited for") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    Row822(t, g);
    RecordTook(g, false);
    REQUIRE(FramesToAsk(t, g, Table::kHealSteps + 5) > 0);  // the next try is made
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 235);
    CHECK(t.Totals().heal_held == 0);
    CHECK(t.Totals().heal_update_held == 0);
}

// fix-enemy-verb233-residual-0152 (rows 2056-2099): the give-up line carries why the last try was let go, its slot's
// record, its update and our Link's distance band, so the next player log tells which HealHeld exit spent the tries.
namespace {
std::string GiveUpLine(Table& t, FakeGuest& g) {
    for (std::uint64_t i = 0; i < Table::kHealHoldSteps + 10 * Table::kHealSteps; ++i) {
        if (t.Step(g, false, 0, kMain)) {
            CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
        }
    }
    std::string line;
    for (const std::string& n : t.TakeNotes()) {
        if (n.find("asked again 3 times, not taken") != std::string::npos) {
            line = n;
        }
    }
    return line;
}
}  // namespace

TEST_CASE("native boss: fix-enemy-verb233-residual: a free record answered busy: the give-up says so") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    Row822(t, g);
    RecordTook(g, false);
    const std::string line = GiveUpLine(t, g);
    INFO(line);
    CHECK(t.Totals().heal_given_up == 1);
    CHECK(line.find("not taken (let go: record free; record free; update ") != std::string::npos);
    CHECK(line.find("; our Link not known; slot runs verb 40, ") != std::string::npos);
}

TEST_CASE("native boss: fix-enemy-verb233-residual: a hold past its end with no record read: the give-up says so") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    Row822(t, g);
    const std::string line = GiveUpLine(t, g);
    CHECK(t.Totals().heal_given_up == 1);
    CHECK(line.find("not taken (let go: hold ended; record not known; update ") != std::string::npos);
}

TEST_CASE("native boss: fix-enemy-verb233-residual: the problem report's 300-char cut keeps the give-up's facts") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    Row822(t, g);
    const std::string note = GiveUpLine(t, g);
    REQUIRE(!note.empty());
    // As the report cuts it (problem-report.ps1 Get-ProblemLineCut: 300), behind the longest thread name seen there: the
    // new facts with room for longer values, and all but the owner's variation, said last, even with nothing known.
    const std::string line = "[hos Presentation Thread] coop: bosses: " + note;
    const std::size_t facts = line.find("; slot runs verb ");
    REQUIRE(facts != std::string::npos);
    INFO(line);
    CHECK(facts + 60 <= 300);
    CHECK(line.find(", variation ") <= 300);
}

TEST_CASE("native boss: fix-enemy-heal-hold-verb40: a new session (Reset) says the update wait again") {
    Table t;
    t.SetOn(true, true);
    for (int session = 0; session < 2; ++session) {
        FakeGuest g;
        Row822(t, g);
        RecordTook(g, true);
        CHECK(FramesToAsk(t, g, Table::kHealHoldSteps + 10 * Table::kHealSteps) == 0);
        CHECK(t.Totals().heal_update_held == 1);  // (counts_ start over with the session)
        t.Reset();
        t.SetOn(true, true);
    }
}

TEST_CASE("native boss: fix-enemy-move-same-verb: a same-verb hold past kHealHoldSteps is said with the variation") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    SlotVerb(g, 40);
    PutInNamed(t, g, 40, addr::kActionSlotBusy);
    BusyPastRetries(t, g);
    t.TakeNotes();
    for (std::uint64_t i = 0; i < Table::kHealHoldSteps + 10 * Table::kHealSteps; ++i) {
        if (t.Step(g, false, 0, kMain)) {
            CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
        }
    }
    CHECK(t.Totals().heal_given_up == 1);
    CHECK(t.Totals().heal_held_same_verb == 1);
    bool said = false;
    for (const std::string& n : t.TakeNotes()) {
        if (n.find("asked again 3 times, not taken") != std::string::npos) {
            said = true;
            CHECK(n.find("; slot runs verb 40, ") != std::string::npos);
            CHECK(n.find(", variation Jump)") != std::string::npos);
        }
    }
    CHECK(said);
}

// design-150-darklink-mirror-0141 phase 1: each game's Dark Link mirrors its own Link (one life, one death).
TEST_CASE("native boss: design-150: the mirror boss is Dark Link (and his parts), the switch is on unless 0") {
    CHECK(CoopBossMirror::MirrorsOwnLink("Enemy_MiddleBoss_DarkLink"));
    CHECK(CoopBossMirror::MirrorsOwnLink("Enemy_MiddleBoss_DarkLink_EffectLocater"));
    CHECK_FALSE(CoopBossMirror::MirrorsOwnLink("Enemy_MiddleBoss_DarkLinkX"));
    CHECK_FALSE(CoopBossMirror::MirrorsOwnLink("Enemy_MiddleBoss_Lizalfos"));
    CHECK_FALSE(CoopBossMirror::MirrorsOwnLink("Enemy_MiddleBoss_Poe_Meg"));
    CHECK_FALSE(CoopBossMirror::MirrorsOwnLink("Enemy_IronKnuckle"));
    CHECK(MirrorSwitch(""));
    CHECK(MirrorSwitch("1"));
    CHECK_FALSE(MirrorSwitch("0"));
    Table t;
    CHECK(t.MirrorOn());  // default on
    CHECK(t.Mirrors("Enemy_MiddleBoss_DarkLink"));
    t.SetMirror(false);
    CHECK_FALSE(t.Mirrors("Enemy_MiddleBoss_DarkLink"));
}

namespace {
Boss DarkLink(Role role, std::uint8_t owner = 2, std::uint64_t life = 0) {
    return Boss{kActor, kBsa, role, "Enemy_MiddleBoss_DarkLink", owner, life};
}
bool Has(const std::vector<std::uint64_t>& v, std::uint64_t a) { return std::find(v.begin(), v.end(), a) != v.end(); }
bool Said(Table& t, std::string_view what) {
    const std::vector<std::string> notes = t.TakeNotes();
    return std::any_of(notes.begin(), notes.end(), [&](const std::string& n) { return n.find(what) != std::string::npos; });
}
} // namespace

TEST_CASE("native boss: design-150: a mirror copy runs its own AI the whole fight, nothing of the owner's is put in") {
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({DarkLink(Role::copy)});
    CHECK(Said(t, "Enemy_MiddleBoss_DarkLink: a copy mirrors its own Link (mirror per game)"));
    const BossAction a = PlainAction(95, true);
    t.Receive(kActor, BossBsa{1, 4, a, {BossChange{1, a}}});
    t.Receive(kActor, BossBsa{2, 6, std::nullopt, {BossChange{2, BossBrain{6, true}}}});
    CHECK_FALSE(t.OnBrainVerb(kBsa, 3, false, false));                     // its own brain change runs (wrap 1)
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false)); // its own action runs (wrap 2)
    for (int i = 0; i < 400; ++i) {
        CHECK_FALSE(t.Step(g, false, 0, kMain));  // nothing put in: no brain verb, no action, no put-back, no heal
    }
    const Counts c = t.Totals();
    CHECK(c.mirror_states_dropped == 2);
    CHECK(c.mirror_own_steps == 2);
    CHECK(c.copy_skipped == 0);
    CHECK(c.brain_applied == 0);
    CHECK(c.action_applied == 0);
    CHECK(c.resyncs == 0);
    CHECK(c.drift_fixes == 0);
    CHECK_FALSE(Said(t, "held from the owner's first state"));
    // Its own animation, its own place, its own blackboard keys (the objects layer reads these lists).
    CHECK(Has(t.CopiesRunningOwn(), kActor));
    CHECK(Has(t.CopiesLeavingPlace(), kActor));
    CHECK(Has(t.CopiesKeepingOwnKeys(), kActor));
    // Our hit that took life goes whole to the owner (the Sync's DAMAGE): counted for the proof line.
    t.NoteOwnDamage(kActor);
    CHECK(t.Totals().mirror_hits_sent == 1);
}

TEST_CASE("native boss: design-150: a mirror copy's hand-overs take no made-ours branch and no re-choice") {
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.SetTurns(true);
    t.Publish({DarkLink(Role::copy)});
    (void)t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false);  // its own AI in a move
    t.Receive(kActor, BossBsa{1, 4, PlainAction(95, true), {}});
    t.Publish({DarkLink(Role::owner)});  // copy -> owner (the life judge moved here)
    t.StateChanged(kActor);
    for (int i = 0; i < 5; ++i) {
        (void)t.Step(g, false, 0, kMain);
    }
    t.Publish({DarkLink(Role::copy, 3)});  // owner -> copy of another player
    t.Publish({DarkLink(Role::copy, 2)});  // copy of a new owner
    const Counts c = t.Totals();
    CHECK(c.owner_rechosen == 0);
    CHECK(c.owner_restarted == 0);
    CHECK(c.made_ours_late == 0);
    CHECK(c.mirror_owner_changes == 3);
    CHECK(Has(t.CopiesRunningOwn(), kActor));  // a copy again: still its own
}

TEST_CASE("fix-darklink-takeover-restart-0152: a Dark Link made ours is never restarted while he waits") {
    // Both games of one session: "take-over stuck: restarted ('DarkWait' 180 frames in one place with no hit, 3 s after
    // it was made ours)": his own AI had run all along and waited on a Link who stood still.
    const auto wait_for = [](bool mirror, std::uint64_t steps, bool attacks) {
        FakeGuest g;
        const std::int32_t brain = 2;
        g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
        Table t;
        t.SetOn(true, true);
        t.SetMirror(mirror);
        Boss b = DarkLink(Role::copy);
        b.animation = "DarkWait";
        b.life = 20;
        b.position = coop::protocol::Vec3{1.0f, 0.0f, 2.0f};
        b.own_attack = attacks;
        t.Publish({b});
        t.Receive(kActor, BossBsa{1, 2, std::nullopt, {}});
        (void)t.Step(g, false, 0, kMain);
        b.role = Role::owner;
        b.owner = 1;
        int calls = 0;
        for (std::uint64_t i = 0; i < steps; ++i) {
            t.Publish({b});
            (void)t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false);  // (its AI asks its wait again)
            if (t.Step(g, false, 0, kMain)) {  // (a brain verb put in: made, so the next one can come)
                ++calls;
                (void)t.OnBrainVerb(kBsa, brain, true, true);
                (void)t.Step(g, true, 0, kMain);
            }
        }
        const Counts c = t.Totals();
        return std::array<std::uint64_t, 4>{c.takeover_stuck, c.idle_stuck, c.owner_stalls,
                                            static_cast<std::uint64_t>(calls)};
    };
    const std::array<std::uint64_t, 4> none{0, 0, 0, 0};
    CHECK(wait_for(true, Table::kTakeoverStillSteps * 3, false) == none);
    // Nor by the idle watch (20 s) or row 149's stall check (25 s), whatever his move's attribute reads.
    CHECK(wait_for(true, Table::kStallSteps * 2, true) == none);
    // LICHII_COOP_DARKLINK_MIRROR=0: he played the owner's mirror as a copy: watched as any boss.
    CHECK(wait_for(false, Table::kTakeoverStillSteps * 3, false)[0] >= 1);
}

TEST_CASE("native boss: design-150: a mirror copy's early asks are not learnt") {
    Table t;
    t.SetOn(true, true);
    CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(40, kNode), false, false, std::nullopt, nullptr, nullptr, 2));
    t.Publish({DarkLink(Role::copy)});
    CHECK(t.Totals().early_asks_learnt == 0);
    CHECK(t.EarlyBsas() == 0);  // (erased)
}

TEST_CASE("native boss: design-150: a mirror copy is held at life 1 and dies with the owner's (one death)") {
    constexpr std::uint64_t kLife = 0x7000000;
    Table t;
    t.SetOn(true, true);
    Boss dl = DarkLink(Role::copy, 2, kLife);
    t.Publish({dl});
    CHECK(t.HeldLifeStep(kLife, 3, 5) == 2);  // never dies of its own (NP1: held at 1)
    CHECK(t.HeldLifeStep(kLife, 3, 2) == 2);  // a smaller hit takes its life (the owner's lower life too)
    CHECK(t.Totals().copy_life_held == 1);
    (void)t.TakeNotes();
    dl.owner_dead = true;  // the owner's Dark Link at life 0
    t.Publish({dl});
    CHECK(Said(t, "dark link mirror: the owner's death taken (released life)"));
    CHECK(t.HeldLifeStep(kLife, 3, 5) == 5);  // released: ours dies with it
    CHECK(t.Totals().copy_killed == 1);
    CHECK_FALSE(t.OnBrainVerb(kBsa, 7, false, false));  // its own death's brain changes run
}

TEST_CASE("native boss: design-150: other mid-bosses unchanged, the switch off = the code before") {
    for (const char* name : {"Enemy_MiddleBoss_Lizalfos", "Enemy_MiddleBoss_Poe_Meg", "Enemy_IronKnuckle"}) {
        CAPTURE(std::string(name));
        Table t;
        t.SetOn(true, true);
        t.Publish({Boss{kActor, kBsa, Role::copy, name, 2}});
        t.Receive(kActor, BossBsa{1, 4, std::nullopt, {}});
        CHECK(t.OnBrainVerb(kBsa, 3, false, false));  // skipped: the owner's verbs (it holds the owner's state)
        CHECK_FALSE(Has(t.CopiesRunningOwn(), kActor));
        CHECK_FALSE(Has(t.CopiesLeavingPlace(), kActor));
        CHECK(t.Totals().mirror_states_dropped == 0);
    }
    Table off;
    off.SetOn(true, true);
    off.SetMirror(false);
    off.Publish({DarkLink(Role::copy)});
    CHECK_FALSE(Said(off, "mirrors its own Link"));
    off.Receive(kActor, BossBsa{1, 4, std::nullopt, {}});
    CHECK(off.OnBrainVerb(kBsa, 3, false, false));
    CHECK_FALSE(Has(off.CopiesRunningOwn(), kActor));
    CHECK_FALSE(Has(off.CopiesLeavingPlace(), kActor));
    CHECK(off.Totals().mirror_own_steps == 0);
}

// fix-enemy-group-glitch-0144 (owner play 2026-12-14, 5 players: "fighting enemies in a large group makes the enemies
// glitch out"): an event in our game held every entry once one of them was held (BossEventHolds): any event, another
// player's door replayed here too, gave every copy of a big fight its own AI for the event and kAfterEventSteps after
// it, then eased it back to its owner's place, and every owner stopped sending. Per actor now.

namespace {

constexpr std::size_t kGroup = 12;

std::vector<Boss> BigFight(Role role) {
    std::vector<Boss> out;
    for (std::size_t i = 0; i < kGroup; ++i) {
        Boss b{kActor + 0x1000 * i, kBsa + 0x1000 * i, role, i % 2 == 0 ? "Enemy_Dekubaba" : "Enemy_Skulltula",
               static_cast<std::uint8_t>(2 + i % 4)};
        b.plain = true;
        out.push_back(b);
    }
    return out;
}

void Frames(Table& t, FakeGuest& g, int n, bool event, const std::function<bool(std::uint64_t)>& keeps) {
    for (int i = 0; i < n; ++i) {
        t.SetEvent(event, keeps);
        if (t.Step(g, false, 0, kMain)) t.Step(g, true, 0, kMain);
    }
}

} // namespace

TEST_CASE("native boss: fix-enemy-group-glitch-0144: 12 copies of a big fight stay on their owners' changes in an event that leaves them running") {
    Table t;
    t.SetOn(true, true);
    t.Publish(BigFight(Role::copy));
    for (std::size_t i = 0; i < kGroup; ++i) {
        t.Receive(kActor + 0x1000 * i, BossBsa{3, 4, std::nullopt, {}});
    }
    FakeGuest g;
    Frames(t, g, 3, false, {});
    // Another player's door opens here: the game runs every enemy on (its gate refused their pause) but the one the
    // event's camera looks at (its cast).
    const std::uint64_t cast = kActor + 0x1000 * 5;
    const auto keeps = [=](std::uint64_t a) { return a != cast; };  // ([=]: clang -Wunused-lambda-capture on [cast])
    Frames(t, g, 30, true, keeps);
    const auto own = t.CopiesRunningOwn();
    REQUIRE(own.size() == 1);
    CHECK(own[0] == cast);
    CHECK(t.CopiesLeavingPlace().size() == 1);
    CHECK(t.Totals().event_left_running == kGroup - 1);
    // The others' own AI is still skipped (their owners' changes run), the cast's runs.
    for (std::size_t i = 0; i < kGroup; ++i) {
        const bool skipped = t.OnBrainVerb(kBsa + 0x1000 * i, 9, true, false);
        CHECK(skipped == (kActor + 0x1000 * i != cast));
    }
    // Its end: only the cast runs its own a moment longer; none of the others is eased back.
    Frames(t, g, 1, false, keeps);
    const auto after = t.CopiesRunningOwn();
    REQUIRE(after.size() == 1);
    CHECK(after[0] == cast);
    Frames(t, g, static_cast<int>(Table::kAfterEventSteps) + 1, false, keeps);
    CHECK(t.CopiesRunningOwn().empty());
    CHECK(t.Totals().event_left_running == kGroup - 1);  // (once per entry and event)
}

TEST_CASE("native boss: fix-enemy-group-glitch-0144: an event that holds every enemy still gives each its own time, after the settle") {
    Table t;
    t.SetOn(true, true);
    t.Publish(BigFight(Role::copy));
    for (std::size_t i = 0; i < kGroup; ++i) {
        t.Receive(kActor + 0x1000 * i, BossBsa{3, 4, std::nullopt, {}});
    }
    FakeGuest g;
    Frames(t, g, 3, false, {});
    const auto none = [](std::uint64_t) { return false; };  // the option off: the game pauses them all
    Frames(t, g, 1, true, none);
    CHECK(t.CopiesRunningOwn().empty());  // (kEventSettleSteps: a refusal named a frame late keeps it on its owner's)
    Frames(t, g, static_cast<int>(Table::kEventSettleSteps), true, none);
    CHECK(t.CopiesRunningOwn().size() == kGroup);
    CHECK(t.Totals().event_left_running == 0);
    // A refusal that came late: that one goes back to its owner's changes while the event runs.
    const auto late = [](std::uint64_t a) { return a == kActor; };
    Frames(t, g, 1, true, late);
    CHECK(t.CopiesRunningOwn().size() == kGroup - 1);
    CHECK(t.Totals().event_left_running == 1);
    Frames(t, g, 1, false, late);
    CHECK(t.CopiesRunningOwn().size() == kGroup - 1);  // (the held ones' moment after the event)
}

TEST_CASE("native boss: fix-enemy-group-glitch-0144: owners of a big fight go on sending in an event that leaves their enemies running") {
    Table t;
    t.SetOn(true, true);
    t.Publish(BigFight(Role::owner));
    FakeGuest g;
    const std::uint64_t cast = kActor + 0x1000 * 3;
    const auto keeps = [=](std::uint64_t a) { return a != cast; };  // ([=]: clang -Wunused-lambda-capture on [cast])
    Frames(t, g, 3, true, keeps);
    for (std::size_t i = 0; i < kGroup; ++i) {
        CHECK_FALSE(t.OnBrainVerb(kBsa + 0x1000 * i, 7, true, false));
    }
    for (std::size_t i = 0; i < kGroup; ++i) {
        const auto s = t.OwnerState(kActor + 0x1000 * i);
        if (kActor + 0x1000 * i == cast) {
            CHECK_FALSE(s);  // its event's verb, not the fight's (sent when the event is over)
        } else {
            REQUIRE(s);
            CHECK(s->brain_verb == 7);
        }
    }
}

TEST_CASE("native boss: fix-enemy-group-glitch-0144: SetEvent without a test holds every entry at once, as before") {
    Table t;
    t.SetOn(true, true);
    t.Publish(BigFight(Role::copy));
    t.SetEvent(true);
    CHECK(t.CopiesRunningOwn().size() == kGroup);
    // A copy first seen during the event is held as well.
    Boss late{kActor + 0x100000, kBsa + 0x100000, Role::copy, "Enemy_Dekubaba", 2};
    late.plain = true;
    auto group = BigFight(Role::copy);
    group.push_back(late);
    t.Publish(group);
    CHECK(t.CopiesRunningOwn().size() == kGroup + 1);
}

// build-sync-enemies-0144 P1: a plain enemy made ours gets the same start as a boss's (its AI ran none of its body as a
// copy), and a short stall watch after the hand-over.
namespace {

Boss PlainOwnerIn(std::string animation, std::int32_t life) {
    Boss b = Baba(Role::owner);
    b.animation = std::move(animation);
    b.life = life;
    return b;
}

std::optional<CoopPuppet::Call> HoldPlain(Table& t, FakeGuest& g, std::uint64_t steps, std::string animation = "Attack") {
    for (std::uint64_t i = 0; i < steps; ++i) {
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(5, kNode), false, false));
        t.Publish({PlainOwnerIn(animation, 4)});
        if (auto c = t.Step(g, false, 0, kMain)) {
            return c;
        }
    }
    return std::nullopt;
}

} // namespace

TEST_CASE("build-sync-enemies-0144 P1: a plain enemy copy made ours chooses again, as a boss does") {
    FakeGuest g;
    const std::int32_t brain = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Baba(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    while (t.Step(g, false, 0, kMain)) {
        CHECK_FALSE(t.Step(g, true, 0, kMain));  // (the owner's first state put in)
    }
    t.Publish({PlainOwnerIn("Attack", 4)});
    const auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[0] == kBsa);
    CHECK(c->x[1] == 4);
    CHECK(c->x[2] == 1);
    CHECK_FALSE(t.OnBrainVerb(kBsa, brain, true, true));
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK(t.Totals().owner_rechosen == 1);
}

TEST_CASE("build-sync-enemies-0144 P1: a plain enemy stuck in one move soon after it was made ours chooses again, once") {
    FakeGuest g;
    const std::int32_t brain = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Baba(Role::copy)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    while (t.Step(g, false, 0, kMain)) {
        CHECK_FALSE(t.Step(g, true, 0, kMain));
    }
    t.Publish({PlainOwnerIn("Attack", 4)});
    REQUIRE(t.Step(g, false, 0, kMain));  // (the hand-over's own re-choice)
    CHECK_FALSE(t.OnBrainVerb(kBsa, brain, true, true));
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK_FALSE(HoldPlain(t, g, Table::kPlainStallSteps - 2));
    const auto c = HoldPlain(t, g, 4);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(t.Totals().owner_stalls == 1);
    CHECK_FALSE(t.OnBrainVerb(kBsa, brain, true, true));
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    // Once per held move: still stuck, it is left (the server's rules hand it on).
    CHECK_FALSE(HoldPlain(t, g, Table::kPlainStallSteps * 2));
    CHECK(t.Totals().owner_stalls == 1);
}

TEST_CASE("build-sync-enemies-0144 P1: a plain enemy ours from the start, or long after its hand-over, is never judged") {
    FakeGuest g;
    const std::int32_t brain = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({PlainOwnerIn("Attack", 4)});
    CHECK_FALSE(HoldPlain(t, g, Table::kStallSteps + 10));
    CHECK(t.Totals().owner_stalls == 0);
    // Made ours, then kept moving past the watch: a move held after it is its own AI's, not judged.
    Table u;
    u.SetOn(true, true);
    u.Publish({Baba(Role::copy)});
    u.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    while (u.Step(g, false, 0, kMain)) {
        CHECK_FALSE(u.Step(g, true, 0, kMain));
    }
    u.Publish({PlainOwnerIn("Attack", 4)});
    REQUIRE(u.Step(g, false, 0, kMain));
    CHECK_FALSE(u.OnBrainVerb(kBsa, brain, true, true));
    CHECK_FALSE(u.Step(g, true, 0, kMain));
    for (std::uint64_t i = 0; i < Table::kPlainWatchSteps; i += 60) {
        CHECK_FALSE(HoldPlain(u, g, 60, i % 120 == 0 ? "Walk" : "Attack"));
    }
    CHECK_FALSE(HoldPlain(u, g, Table::kPlainStallSteps * 2));
    CHECK(u.Totals().owner_stalls == 0);
}

TEST_CASE("native boss: the crash note names each entry, the copies first, its lines whole within the cap") {
    // tooling-crash-record-boss-brains-0144 (row 1313): the record's coop_note lines
    Table t;
    CHECK(t.CrashNote(1536).empty());  // no entry: no note
    t.SetOn(true, true);
    Boss guay{kActor + 0x100, kBsa + 0x100, Role::owner, "Enemy_Guay", 1};
    t.Publish({guay, Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{5, 18, std::nullopt, {}});
    CHECK(t.OnBrainVerb(kBsa, 2, false, false));  // its own set: skipped
    const std::string note = t.CrashNote(1536);
    const std::string copy_line = "Enemy_DungeonBoss_Gohma copy=2 bsa=0x2000000 actor=0x1000000 brain=? wanted=18 "
                                  "starts=0 skipped=1 zero=0 drift_fixes=0\n";
    const std::string owner_line = "Enemy_Guay ours bsa=0x2000100 actor=0x1000100 brain=? wanted=- starts=0 skipped=0 "
                                   "zero=0 drift_fixes=0\n";
    CHECK(note == "bosses n=2 step=0 zero_fixes=0\n" + copy_line + owner_line);
    CHECK(note.find(':') == std::string::npos);
    CHECK(note.find('/') == std::string::npos);
    // A cap with room for the head and one line: the copy's line, then how many were left out.
    const std::string cut = t.CrashNote(std::string("bosses n=2 step=0 zero_fixes=0\n").size() + copy_line.size() + 16);
    CHECK(cut == "bosses n=2 step=0 zero_fixes=0\n" + copy_line + "+1 more\n");
    CHECK(t.CrashNote(10).empty());  // not even the head: none
}

// design-150-darklink-mirror-0141 phase 2 (build-boss-rooms-0144): an unfit Link's own Dark Link.
TEST_CASE("native boss: design-150 phase 2: our Link unfit: the copy is held idle, the log answers 'copy attacks?'") {
    CHECK(CoopBossMirror::UnfitGateSwitch(""));
    CHECK_FALSE(CoopBossMirror::UnfitGateSwitch("0"));
    Table t;
    t.SetOn(true, true);
    Boss b = DarkLink(Role::copy);
    b.attacking = false;
    t.Publish({b});
    (void)t.TakeNotes();
    CHECK(t.CopiesGatedIdle().empty());  // fit: his own AI, nothing held
    t.SetOurUnfit("downed");
    t.Publish({b});
    CHECK(Has(t.CopiesGatedIdle(), kActor));
    CHECK(Said(t, "dark link mirror: our Link unfit (downed): gated idle"));
    b.attacking = true;  // his AI still swings at our downed Link: the guess holds
    t.Publish({b});
    t.Publish({b});
    std::vector<std::string> notes = t.TakeNotes();
    CHECK(std::count_if(notes.begin(), notes.end(), [](const std::string& n) {
              return n == "dark link mirror: our Link unfit (downed): copy attacks? yes";
          }) == 1);  // once per unfit spell
    t.SetOurUnfit("");
    t.Publish({b});
    CHECK(t.CopiesGatedIdle().empty());
    notes = t.TakeNotes();
    CHECK(std::find(notes.begin(), notes.end(), "dark link mirror: our Link fit again: own AI") != notes.end());
    CHECK(std::none_of(notes.begin(), notes.end(), [](const std::string& n) { return n.find("attacks? no") != std::string::npos; }));
    // Nothing of the owner's is put in meanwhile (still a mirror copy, its own place and keys).
    CHECK(Has(t.CopiesRunningOwn(), kActor));
}

TEST_CASE("native boss: design-150 phase 2: no attack while unfit says 'no', the switch off only logs, owner never held") {
    Table t;
    t.SetOn(true, true);
    Boss b = DarkLink(Role::copy);
    b.attacking = false;
    t.SetOurUnfit("form");
    t.Publish({b});
    CHECK(Has(t.CopiesGatedIdle(), kActor));
    t.SetOurUnfit("");
    t.Publish({b});
    CHECK(Said(t, "dark link mirror: our Link unfit (form): copy attacks? no"));

    Table off;
    off.SetOn(true, true);
    off.SetUnfitGate(false);
    off.SetOurUnfit("downed");
    b.attacking = true;
    off.Publish({b});
    CHECK(off.CopiesGatedIdle().empty());
    CHECK(Said(off, "dark link mirror: our Link unfit (downed): copy attacks? yes"));

    Table own;
    own.SetOn(true, true);
    own.SetOurUnfit("downed");
    own.Publish({DarkLink(Role::copy)});
    CHECK(Has(own.CopiesGatedIdle(), kActor));
    own.Publish({DarkLink(Role::owner)});  // made ours: never left held
    CHECK(own.CopiesGatedIdle().empty());

    Table mirror_off;
    mirror_off.SetOn(true, true);
    mirror_off.SetMirror(false);
    mirror_off.SetOurUnfit("downed");
    mirror_off.Publish({DarkLink(Role::copy)});
    CHECK(mirror_off.CopiesGatedIdle().empty());  // =0: today's code (the owner's mirror), nothing held

    Table liz;
    liz.SetOn(true, true);
    liz.SetOurUnfit("downed");
    liz.Publish({Boss{kActor, kBsa, Role::copy, "Enemy_MiddleBoss_Lizalfos", 2, 0}});
    CHECK(liz.CopiesGatedIdle().empty());  // other mid-bosses unchanged
}

// build-rush-end-p1-0144 (design-rush-no-end-0144 P1): a downed partner's Dark Link whose death is on plays it.
TEST_CASE("native boss: rush end P1: our Link downed: a copy whose death is on is never held idle") {
    // (a) its owner died: let out of the hold, said once
    Table a;
    a.SetOn(true, true);
    a.SetOurUnfit("downed");
    Boss b = DarkLink(Role::copy);
    a.Publish({b});
    REQUIRE(Has(a.CopiesGatedIdle(), kActor));
    (void)a.TakeNotes();
    b.owner_dead = true;
    a.Publish({b});
    CHECK(a.CopiesGatedIdle().empty());
    CHECK(Said(a, "Enemy_MiddleBoss_DarkLink: its death is on: not held"));
    a.Publish({b});
    CHECK(a.CopiesGatedIdle().empty());
    CHECK(a.MirrorBoss().here);
    CHECK(a.MirrorBoss().dead);
    // (b) its life read 0 here (the owner's own body, or a copy's released life)
    Table z;
    z.SetOn(true, true);
    z.SetOurUnfit("form");
    Boss c = DarkLink(Role::copy);
    c.life = 3;
    z.Publish({c});
    REQUIRE(Has(z.CopiesGatedIdle(), kActor));
    c.life = 0;
    z.Publish({c});
    CHECK(z.CopiesGatedIdle().empty());
    // (c) alive: still held, and not dead for the rush end
    Table l;
    l.SetOn(true, true);
    l.SetOurUnfit("downed");
    Boss d = DarkLink(Role::copy);
    d.life = 1;
    l.Publish({d});
    l.Publish({d});
    CHECK(Has(l.CopiesGatedIdle(), kActor));
    CHECK(l.MirrorBoss().here);
    CHECK_FALSE(l.MirrorBoss().dead);
    l.Publish({});
    CHECK_FALSE(l.MirrorBoss().here);
}

namespace {

Boss KdOwnerAt(std::string animation, float x, std::int32_t life = 19) {
    Boss b{kActor, kBsa, Role::owner, "Enemy_DungeonBoss_Dodongo", 1};
    b.animation = std::move(animation);
    b.life = life;
    b.position = coop::protocol::Vec3{x, 0.0f, 0.0f};
    return b;
}

// A King Dodongo copy made ours, its hand-over's own re-choice taken: the take-over watch's start.
void KdMadeOurs(Table& t, FakeGuest& g) {
    t.SetOn(true, true);
    Boss copy{kActor, kBsa, Role::copy, "Enemy_DungeonBoss_Dodongo", 2};
    copy.animation = "Walk";
    copy.life = 19;
    copy.position = coop::protocol::Vec3{0.0f, 0.0f, 0.0f};
    t.Publish({copy});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    while (t.Step(g, false, 0, kMain)) {
        CHECK_FALSE(t.Step(g, true, 0, kMain));
    }
    t.Publish({KdOwnerAt("Walk", 0.0f)});
    if (t.Step(g, false, 0, kMain)) {
        CHECK_FALSE(t.OnBrainVerb(kBsa, 4, true, true));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
    }
}

// Frames of our boss in one state; the first call Step gives back.
std::optional<CoopPuppet::Call> KdFor(Table& t, FakeGuest& g, std::uint64_t steps, const char* animation,
                                      float x0, float dx = 0.0f, std::int32_t life = 19) {
    for (std::uint64_t i = 0; i < steps; ++i) {
        t.Publish({KdOwnerAt(animation, x0 + dx * static_cast<float>(i), life)});
        if (auto c = t.Step(g, false, 0, kMain)) {
            return c;
        }
    }
    return std::nullopt;
}

}  // namespace

TEST_CASE("design-boss-owner-model-0144 P1c: a boss made ours held still in one move chooses again, logged") {
    CHECK(TakeoverWatchSwitch(""));
    CHECK(TakeoverWatchSwitch("1"));
    CHECK_FALSE(TakeoverWatchSwitch("0"));
    CHECK_FALSE(TakeoverWatchSwitch("off"));
    FakeGuest g;
    const std::int32_t brain = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    CHECK(t.TakeoverWatchOn());
    KdMadeOurs(t, g);
    (void)t.TakeNotes();
    // King Dodongo walking into a wall: 'Walk', the same place, no hit.
    CHECK_FALSE(KdFor(t, g, Table::kTakeoverStillSteps - 1, "Walk", 3.0f));
    const auto c = KdFor(t, g, 3, "Walk", 3.0f);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(c->x[0] == kBsa);
    CHECK(t.Totals().takeover_stuck == 1);
    const auto notes = t.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) {
        return n.find("take-over stuck: restarted") != std::string::npos;
    }));
    CHECK_FALSE(t.OnBrainVerb(kBsa, brain, true, true));
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    // Still stuck: once more, then left (row 149's check and the server's rules are next).
    REQUIRE(KdFor(t, g, Table::kTakeoverStillSteps + 2, "Walk", 3.0f));
    CHECK_FALSE(t.OnBrainVerb(kBsa, brain, true, true));
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    CHECK_FALSE(KdFor(t, g, Table::kTakeoverStillSteps * 2, "Walk", 3.0f));
    CHECK(t.Totals().takeover_stuck == 2);
}

TEST_CASE("meg-wipe-0153: Meg made ours with her doubles alive goes home first, then fights") {
    // NEXT2-256, the guest's game: made ours in verb 3 (no attack) in brain 12, 12 set again: verb 40 for good. Then
    // made ours in brain 16 with no target: 16 set again twice, she never fought.
    FakeGuest g;
    const auto meg = [](Role role, const char* animation) {
        Boss b{kActor, kBsa, role, "Enemy_MiddleBoss_Poe_Meg", 1};
        b.animation = animation;
        b.life = 30;
        b.position = coop::protocol::Vec3{0.0f, 100.0f, 0.0f};
        b.own_attack = false;
        b.attacking = false;
        b.owner = role == Role::owner ? 1 : 2;
        return b;
    };
    BossAction walk;
    walk.slot = 0;
    walk.verb = 3;
    const auto brain = [&g](std::int32_t v) { g.Write(kBsa + addr::kBsaBrainVerb, &v, 4); };
    const auto next = [&](Table& t, const char* animation, std::uint64_t frames) -> std::optional<std::uint64_t> {
        for (std::uint64_t i = 0; i < frames; ++i) {
            t.Publish({meg(Role::owner, animation)});
            const auto c = t.Step(g, false, 0, kMain);
            if (!c) continue;
            if (c->function != kMain + addr::kSetBrainVerb) return std::nullopt;
            CHECK_FALSE(t.OnBrainVerb(kBsa, static_cast<std::int32_t>(c->x[1]), true, true));
            brain(static_cast<std::int32_t>(c->x[1]));
            CHECK_FALSE(t.Step(g, true, 0, kMain));
            return c->x[1];
        }
        return std::nullopt;
    };
    for (const std::int32_t in : {12, 16}) {
        CAPTURE(in);
        Table t;
        t.SetOn(true, true);
        brain(in);
        t.Publish({meg(Role::copy, "SideWalk")});
        t.Receive(kActor, BossBsa{3, 12, walk, {}});
        for (int i = 0; i < 8; ++i) {
            t.Publish({meg(Role::copy, "SideWalk")});
            if (t.Step(g, false, 0, kMain)) (void)t.Step(g, true, 0, kMain);
        }
        brain(in);
        CHECK(next(t, "Wait", Table::kTakeoverEnteredSteps + 10) == std::optional<std::uint64_t>(16));
        // Still nothing: the fight, not 16 again.
        CHECK(next(t, "Wait", Table::kTakeoverEnteredSteps + 10) == std::optional<std::uint64_t>(12));
    }
    const auto copied = [&](Table& t) {
        t.SetOn(true, true);
        brain(12);
        t.Publish({meg(Role::copy, "SideWalk")});
        t.Receive(kActor, BossBsa{3, 12, walk, {}});
        for (int i = 0; i < 8; ++i) {
            t.Publish({meg(Role::copy, "SideWalk")});
            if (t.Step(g, false, 0, kMain)) (void)t.Step(g, true, 0, kMain);
        }
        brain(12);
    };
    {
        // She left 16 by herself and fights with new doubles: the next re-choice is her way home, never 12.
        Table t;
        copied(t);
        CHECK(next(t, "Wait", 10) == std::optional<std::uint64_t>(16));
        brain(12);
        CHECK_FALSE(next(t, "SideWalk", 5));
        REQUIRE(t.ChooseAgain(kActor));
        CHECK(next(t, "SideWalk", 10) == std::optional<std::uint64_t>(16));
    }
    // The session ends mid-fight (no walk any more): 16, then 12 only while she is still home and in the scene.
    const auto alone = [&](Table& t, std::uint64_t frames) -> std::optional<std::uint64_t> {
        for (std::uint64_t i = 0; i < frames; ++i) {
            const auto c = t.Step(g, false, 0, kMain);
            if (!c) continue;
            CHECK(c->function == kMain + addr::kSetBrainVerb);
            brain(static_cast<std::int32_t>(c->x[1]));
            CHECK_FALSE(t.Step(g, true, 0, kMain));
            return c->x[1];
        }
        return std::nullopt;
    };
    for (const int then : {0, 1, 2}) {  // 0: she stays home; 1: she fights by herself; 2: our game left the scene
        CAPTURE(then);
        Table t;
        copied(t);
        t.EndSession();
        t.Publish({});
        CHECK(alone(t, 10) == std::optional<std::uint64_t>(16));
        if (then == 1) brain(12);
        if (then == 2) t.DropReleased();
        CHECK(alone(t, kMegHomeSteps + 10) == (then == 0 ? std::optional<std::uint64_t>(12) : std::nullopt));
        CHECK_FALSE(alone(t, kMegHomeSteps * 2));  // forgotten: nothing more
    }
    {
        // Ours already and sent home when the session ends: her fight still comes.
        Table t;
        copied(t);
        CHECK(next(t, "Wait", 10) == std::optional<std::uint64_t>(16));
        t.EndSession();
        t.Publish({});
        CHECK(alone(t, kMegHomeSteps + 10) == std::optional<std::uint64_t>(12));
        CHECK_FALSE(alone(t, kMegHomeSteps * 2));
        // The log shows when her brain verb changed, counted from her way home.
        const auto notes = t.TakeNotes();
        const auto noted = [&](const char* what) {
            return std::any_of(notes.begin(), notes.end(),
                               [&](const std::string& n) { return n.find(what) != std::string::npos; });
        };
        CHECK(noted("verbs 0 frames after her way home: brain 12 -> 16"));
        CHECK(noted("brain 16 -> 12"));
    }
    {
        // Made ours, and the session ends before her way home was asked: both still come.
        Table t;
        copied(t);
        t.Publish({meg(Role::owner, "Wait")});
        t.EndSession();
        t.Publish({});
        CHECK(alone(t, 10) == std::optional<std::uint64_t>(16));
        CHECK(alone(t, kMegHomeSteps + 10) == std::optional<std::uint64_t>(12));
    }
    {
        // fix-meg-no-start-0152 (retries 5 and 10): made ours before her fight, no target. Her fight falls back to 16 on
        // the next frame and she stands home (40) for good: her start wait goes in, once, and her own search goes on.
        const auto move = [&g](std::int32_t v) { g.Write(addr::ActionVerbAt(kBsa, 0), &v, 4); };
        Table t;
        copied(t);
        move(40);
        CHECK(next(t, "Wait", 10) == std::optional<std::uint64_t>(16));
        CHECK(next(t, "Wait", kMegHomeSteps + 10) == std::optional<std::uint64_t>(12));
        brain(16);
        move(96);  // still on her way: nothing yet
        CHECK_FALSE(next(t, "Wait", kMegHomeIdleSteps + 10));
        move(40);
        CHECK_FALSE(next(t, "Wait", kMegHomeIdleSteps - 5));
        CHECK(next(t, "Wait", 10) == std::optional<std::uint64_t>(1));
        // The take-over watch may set that wait again (as in the retries that worked), never 12 or 16, and it ends.
        for (int i = 0; i < 4; ++i) {
            CHECK(next(t, "Wait", Table::kTakeoverEnteredSteps + 10).value_or(1) == 1);
        }
        CHECK_FALSE(next(t, "Wait", Table::kTakeoverEnteredSteps + 10));
        // The same when the session ended: she is not forgotten before it is seen that her fight took.
        Table s;
        copied(s);
        s.EndSession();
        s.Publish({});
        CHECK(alone(s, 10) == std::optional<std::uint64_t>(16));
        CHECK(alone(s, kMegHomeSteps + 10) == std::optional<std::uint64_t>(12));
        brain(16);
        CHECK(alone(s, kMegHomeIdleSteps + 10) == std::optional<std::uint64_t>(1));
        CHECK_FALSE(alone(s, kMegHomeSteps * 2));
        // Ours already, and the session ends right after her fight was set, or while she stands home: the same.
        for (const std::uint64_t home : {0u, 30u}) {
            CAPTURE(home);
            Table m;
            copied(m);
            CHECK(next(m, "Wait", 10) == std::optional<std::uint64_t>(16));
            CHECK(next(m, "Wait", kMegHomeSteps + 10) == std::optional<std::uint64_t>(12));
            brain(16);
            if (home != 0) {
                CHECK_FALSE(next(m, "Wait", static_cast<int>(home)));
            }
            m.EndSession();
            m.Publish({});
            CHECK(alone(m, kMegHomeIdleSteps + 10) == std::optional<std::uint64_t>(1));
            CHECK_FALSE(alone(m, kMegHomeSteps * 2));
        }
        move(0);
    }
    CHECK_FALSE(IsMegHomeIdle("Enemy_Poe_Sisters_Amy", 16, 40));
    CHECK_FALSE(IsMegHomeIdle("Enemy_MiddleBoss_Poe_Meg", 12, 40));
    // Every other boss, and Meg outside her fight: the verb it is in, as before.
    CHECK(RechooseVerb("Enemy_DungeonBoss_Dodongo", 12) == 12);
    CHECK(RechooseVerb("Enemy_MiddleBoss_Poe_Meg", 16) == 16);
    CHECK(RechooseVerb("Enemy_MiddleBoss_Poe_Meg", 18) == 18);
}

TEST_CASE("fix-phantom-ride-handover-0152: Phantom Ganon's wait for a painting is not stuck after 3 s, a real hang is") {
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    Boss b = Phantom(Role::copy, 5.0f);
    b.animation = "Run";
    t.Publish({b});
    t.Receive(kActor, BossBsa{3, 6, std::nullopt, {}});
    while (t.Step(g, false, 0, kMain)) {
        CHECK_FALSE(t.Step(g, true, 0, kMain));
    }
    b.role = Role::owner;
    b.owner = 1;
    int asked = 0;
    const auto run = [&](std::uint64_t steps) {
        for (std::uint64_t i = 0; i < steps; ++i) {
            t.Publish({b});
            if (t.Step(g, false, 0, kMain)) {
                ++asked;
                CHECK_FALSE(t.OnBrainVerb(kBsa, brain, true, true));
                CHECK_FALSE(t.Step(g, true, 0, kMain));
            }
        }
    };
    run(Table::kRideStillSteps - 5);
    CHECK(asked == 1);  // the hand-over's own (row 287)
    CHECK(t.Totals().takeover_stuck == 0);
    run(10);
    CHECK(t.Totals().takeover_stuck == 1);
    CHECK(asked == 2);
}

TEST_CASE("design-boss-takeover-stuck-0153 P0: the stuck line names the plan, the hand-over and both brains") {
    FakeGuest g;
    const std::int32_t brain = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    const auto copy = [](const char* animation) {
        Boss b = KdOwnerAt(animation, 0.0f);
        b.role = Role::copy;
        b.owner = 2;
        return b;
    };
    const auto start = [&](Table& t, const char* animation) {
        t.SetOn(true, true);
        t.Publish({copy(animation)});
        t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
        while (t.Step(g, false, 0, kMain)) {
            CHECK_FALSE(t.Step(g, true, 0, kMain));
        }
    };
    const auto ours = [&](Table& t, const char* animation) {
        t.Publish({KdOwnerAt(animation, 0.0f)});
        if (t.Step(g, false, 0, kMain)) {
            CHECK_FALSE(t.OnBrainVerb(kBsa, 4, true, true));
            CHECK_FALSE(t.Step(g, true, 0, kMain));
        }
        (void)t.TakeNotes();
    };
    const auto line = [](Table& t) {
        for (const std::string& n : t.TakeNotes()) {
            if (n.find("take-over stuck: restarted") != std::string::npos) {
                return n;
            }
        }
        return std::string{};
    };
    {
        Table t;  // no hit, its own AI asked no brain verb as a copy, attacking not read
        start(t, "Walk");
        ours(t, "Walk");
        REQUIRE(KdFor(t, g, Table::kTakeoverStillSteps + 2, "Walk", 3.0f));
        CHECK(line(t) == "Enemy_DungeonBoss_Dodongo: take-over stuck: restarted ('Walk' 180 frames in one place with no "
                         "hit, 3 s after it was made ours; plan rechoose, 0 late, handed in same, held from 0 s, brain ? "
                         "owner 4, attacking ?): its AI chooses again from its root (1 of 2)");
    }
    {
        Table t;  // our own hit just before, nothing asked since: planned as any take-over (P2, design cause C2)
        start(t, "Walk");
        t.NoteOwnHit(kActor, false, true);
        ours(t, "Walk");
        REQUIRE(KdFor(t, g, Table::kTakeoverStillSteps + 2, "Walk", 3.0f));
        CHECK(line(t).find("; plan rechoose, 0 late, handed in same, held from 0 s,") != std::string::npos);
    }
    {
        Table t;  // its own AI's brain ask as a copy; then another move, entered as ours 2 s later, held (cause C3)
        start(t, "Walk");
        CHECK(t.OnBrainVerb(kBsa, 7, true, false));
        ours(t, "Walk");
        CHECK_FALSE(KdFor(t, g, 125, "Walk", 1.0f, 0.5f));
        REQUIRE(KdFor(t, g, Table::kTakeoverEnteredSteps + 2, "DownDamage", 80.0f));
        const std::string n = line(t);
        CAPTURE(n);
        CHECK(n.find("('DownDamage' 480 frames") != std::string::npos);
        CHECK(n.find("; plan rechoose, 0 late, handed in 'Walk', held from 2 s, brain 7 owner 4, attacking ?)") !=
              std::string::npos);
    }
    {
        Table t;  // handed over in its old owner's stun, attacking read; a long name and move: all in a report's 300
        const auto ganon = [](Role role, const char* animation) {
            Boss b = KdOwnerAt(animation, 3.0f);
            b.role = role;
            b.owner = role == Role::owner ? 1 : 2;
            b.name = "Enemy_DungeonBoss_Ganon_SecondHalfBattle";
            b.attacking = false;
            b.own_attack = true;
            return b;
        };
        t.SetOn(true, true);
        t.Publish({ganon(Role::copy, "Down_Start")});
        t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
        while (t.Step(g, false, 0, kMain)) {
            CHECK_FALSE(t.Step(g, true, 0, kMain));
        }
        std::string n;
        for (std::uint64_t i = 0; i < Table::kTakeoverEnteredSteps + 5 && n.empty(); ++i) {
            t.Publish({ganon(Role::owner, i == 0 ? "Down_Start" : "LightArrowDown_Start")});
            if (t.Step(g, false, 0, kMain)) {
                CHECK_FALSE(t.OnBrainVerb(kBsa, 4, true, true));
                CHECK_FALSE(t.Step(g, true, 0, kMain));
            }
            n = line(t);
        }
        CAPTURE(n);
        const std::string proof = "; plan stun, 0 late, handed in 'Down_Start', held from 0 s, brain ? owner 4, attacking 0";
        REQUIRE(n.find(proof) != std::string::npos);
        CHECK(std::string("[hos Presentation Thread] coop: bosses: ").size() + n.find(proof) + proof.size() <= 300);
    }
    CHECK(std::string(TakeoverPlanName(TakeoverPlan::none)) == "none");
    CHECK(std::string(TakeoverPlanName(TakeoverPlan::resume)) == "resume");
    CHECK(std::string(TakeoverPlanName(TakeoverPlan::restart)) == "restart");
    CHECK(std::string(TakeoverPlanName(TakeoverPlan::roll_on)) == "roll_on");
    CHECK(std::string(TakeoverPlanName(TakeoverPlan::event)) == "event");
}

TEST_CASE("design-boss-takeover-stuck-0153 P2: made ours after our own hit with nothing asked since, it is planned") {
    FakeGuest g;
    const std::int32_t brain = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    const auto at = [](Role role, const char* animation, std::int32_t life, bool plain = false) {
        Boss b = KdOwnerAt(animation, 0.0f, life);
        b.role = role;
        b.owner = role == Role::owner ? 1 : 2;
        b.name = plain ? "Enemy_IronKnuckle_White" : "Enemy_MiddleBoss_Lizalfos";
        b.plain = plain;
        b.attacking = false;
        b.own_attack = false;
        return b;
    };
    const auto has = [](const std::vector<std::string>& notes, const char* text) {
        return std::any_of(notes.begin(), notes.end(),
                           [&](const std::string& n) { return n.find(text) != std::string::npos; });
    };
    const auto hit_then_ours = [&](Table& t, const Boss& copy, const Boss& ours) {
        t.SetOn(true, true);
        t.Publish({copy});
        t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
        for (int i = 0; i < 5; ++i) {
            if (t.Step(g, false, 0, kMain)) {
                CHECK_FALSE(t.Step(g, true, 0, kMain));
            }
        }
        t.NoteOwnHit(kActor);
        (void)t.TakeNotes();
        t.Publish({ours});
    };
    {
        Table t;  // a guarded hit on a waiting Lizalfos: its AI chooses at once, and goes on
        hit_then_ours(t, at(Role::copy, "Wait", 10), at(Role::owner, "Wait", 10));
        CHECK(t.Totals().made_ours_late == 0);
        CHECK(has(t.TakeNotes(), "it asked nothing since, planned as any take-over"));
        const auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK_FALSE(t.OnBrainVerb(kBsa, brain, true, true));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.Totals().owner_rechosen == 1);
        // A living AI: 'Wait' and 'Walk' in turns, no stuck line in the whole watch.
        for (std::uint64_t i = 0; i < Table::kTakeoverWatchSteps; ++i) {
            t.Publish({at(Role::owner, (i / 100) % 2 == 0 ? "Wait" : "Walk", 10)});
            CHECK_FALSE(t.Step(g, false, 0, kMain));
        }
        CHECK(t.Totals().takeover_stuck == 0);
    }
    {
        Table t;  // our finishing hit: nothing chosen, its death goes on
        hit_then_ours(t, at(Role::copy, "Wait", 10), at(Role::owner, "Wait", 0));
        CHECK(t.Totals().made_ours_late == 1);
        CHECK(has(t.TakeNotes(), "0 of its own asks since made late, nothing chosen again"));
        CHECK(t.Totals().owner_rechosen == 0);
    }
    {
        Table t;  // a plain enemy: as before
        hit_then_ours(t, at(Role::copy, "Wait", 10, true), at(Role::owner, "Wait", 10, true));
        CHECK(t.Totals().made_ours_late == 1);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    {
        Table t;  // our finishing hit, its life not read yet: its death goes on
        Boss dead = at(Role::owner, "Wait", 10);
        dead.own_death = true;
        hit_then_ours(t, at(Role::copy, "Wait", 10), dead);
        CHECK(t.Totals().made_ours_late == 1);
        CHECK(t.Totals().owner_rechosen == 0);
    }
    // Our own stun lies there and asks only at its end (row 169): left alone, whatever the boss's word for it.
    for (const char* stun : {"Down", "StunA", "ShortStun_L", "LightArrowDown_Start", "LightBallDamage_Loop",
                             "ChanceTime", "DownTimeReaction_Start"}) {
        CAPTURE(stun);
        Table t;
        hit_then_ours(t, at(Role::copy, stun, 10), at(Role::owner, stun, 10));
        CHECK(t.Totals().made_ours_late == 1);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
}

TEST_CASE("design-boss-takeover-stuck-0153 P3: 3 s for the hold it was handed over in, 8 s for one it entered as ours") {
    FakeGuest g;
    const std::int32_t brain = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    const auto taken = [&](Table& t) {
        CHECK_FALSE(t.OnBrainVerb(kBsa, brain, true, true));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
    };
    {
        Table t;  // reports 2204, 2218: a knock-down entered 1 s after, held 400 frames, then up again
        KdMadeOurs(t, g);
        CHECK_FALSE(KdFor(t, g, 60, "Walk", 0.0f, 0.5f));
        CHECK_FALSE(KdFor(t, g, 400, "DownDamage", 40.0f));
        CHECK_FALSE(KdFor(t, g, 200, "Walk", 40.0f, 0.5f));
        CHECK(t.Totals().takeover_stuck == 0);
    }
    {
        Table t;  // report 2150: a wait entered as ours that never ends: freed at 8 s, at most twice
        KdMadeOurs(t, g);
        CHECK_FALSE(KdFor(t, g, 60, "Walk", 0.0f, 0.5f));
        CHECK_FALSE(KdFor(t, g, Table::kTakeoverEnteredSteps - 1, "Wait", 40.0f));
        REQUIRE(KdFor(t, g, 3, "Wait", 40.0f));
        CHECK(t.Totals().takeover_stuck == 1);
        taken(t);
        REQUIRE(KdFor(t, g, Table::kTakeoverEnteredSteps + 2, "Wait", 40.0f));
        CHECK(t.Totals().takeover_stuck == 2);
        taken(t);
        CHECK_FALSE(KdFor(t, g, Table::kTakeoverEnteredSteps * 2, "Wait", 40.0f));
        CHECK(t.Totals().takeover_stuck == 2);
    }
    {
        Table t;  // begun just inside the 10 s: judged to its own 8 s, past the watch's end
        KdMadeOurs(t, g);
        CHECK_FALSE(KdFor(t, g, Table::kTakeoverWatchSteps - 20, "Walk", 0.0f, 0.5f));
        CHECK_FALSE(KdFor(t, g, Table::kTakeoverEnteredSteps - 1, "Wait", 400.0f));
        REQUIRE(KdFor(t, g, 3, "Wait", 400.0f));
        CHECK(t.Totals().takeover_stuck == 1);
    }
    {
        Table t;  // begun after the 10 s: the idle watch's 20 s, as before
        KdMadeOurs(t, g);
        CHECK_FALSE(KdFor(t, g, Table::kTakeoverWatchSteps + 5, "Walk", 0.0f, 0.5f));
        CHECK_FALSE(KdFor(t, g, Table::kTakeoverEnteredSteps + 100, "Wait", 400.0f));
        CHECK(t.Totals().takeover_stuck == 0);
    }
    {
        Table t;  // report 2135: still in the move it was handed over in, 3 s as before
        t.SetOn(true, true);
        Boss copy = KdOwnerAt("Rolling_Start", 3.0f);
        copy.role = Role::copy;
        copy.owner = 2;
        t.Publish({copy});
        t.Receive(kActor, BossBsa{3, brain, std::nullopt, {}});
        while (t.Step(g, false, 0, kMain)) {
            CHECK_FALSE(t.Step(g, true, 0, kMain));
        }
        t.Publish({KdOwnerAt("Rolling_Start", 3.0f)});
        if (t.Step(g, false, 0, kMain)) {
            taken(t);
        }
        CHECK_FALSE(KdFor(t, g, Table::kTakeoverStillSteps - 1, "Rolling_Start", 3.0f));
        REQUIRE(KdFor(t, g, 3, "Rolling_Start", 3.0f));
        CHECK(t.Totals().takeover_stuck == 1);
    }
}

TEST_CASE("fix-boss-gohma-intro-0151: a boss made ours in its pre-battle wait is never restarted as stuck") {
    // rc-0151-2, the owner's game: Gohma made ours in 'Pre_Battle_Ceiling_Wait' (the intro not played anywhere),
    // 'take-over stuck: restarted' twice, then she left the ceiling with no intro and walked into a wall.
    FakeGuest g;
    const std::int32_t brain = 8;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    const auto at = [](Role role, const char* animation, std::uint8_t player) {
        Boss b{kActor, kBsa, role, "Enemy_DungeonBoss_Gohma", player};
        b.animation = animation;
        b.life = 21;
        b.position = coop::protocol::Vec3{17.0f, 30.0f, 67.8f};
        return b;
    };
    for (const char* wait : {"Pre_Battle_Ceiling_Wait", "Pre_Battle_Ceiling_Turn", "Pre_Battle_Ceiling_Find"}) {
        Table t;
        t.SetOn(true, true);
        t.Publish({at(Role::copy, wait, 2)});
        t.Receive(kActor, BossBsa{3, brain, std::nullopt, {}});
        while (t.Step(g, false, 0, kMain)) {
            CHECK_FALSE(t.Step(g, true, 0, kMain));
        }
        t.Publish({at(Role::owner, wait, 1)});
        if (t.Step(g, false, 0, kMain)) {
            CHECK_FALSE(t.OnBrainVerb(kBsa, brain, true, true));
            CHECK_FALSE(t.Step(g, true, 0, kMain));
        }
        (void)t.TakeNotes();
        for (std::uint64_t i = 0; i < Table::kTakeoverStillSteps * 3; ++i) {
            t.Publish({at(Role::owner, wait, 1)});
            CHECK_FALSE(t.Step(g, false, 0, kMain));
        }
        CHECK(t.Totals().takeover_stuck == 0);
        const auto notes = t.TakeNotes();
        CHECK_FALSE(std::any_of(notes.begin(), notes.end(), [](const std::string& n) {
            return n.find("take-over stuck: restarted") != std::string::npos;
        }));
    }
}

TEST_CASE("design-boss-owner-model-0144 P1c: moving, hit, stunned, past the watch or switched off: never judged") {
    FakeGuest g;
    const std::int32_t brain = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    {
        Table t;  // a walk that goes somewhere
        KdMadeOurs(t, g);
        CHECK_FALSE(KdFor(t, g, Table::kTakeoverStillSteps * 2, "Walk", 0.0f, 0.05f));
        CHECK(t.Totals().takeover_stuck == 0);
    }
    {
        Table t;  // his own stun: 'Down' is 180 frames of his chance time
        KdMadeOurs(t, g);
        CHECK_FALSE(KdFor(t, g, Table::kTakeoverStillSteps * 2, "Down", 1.0f));
        CHECK(t.Totals().takeover_stuck == 0);
    }
    {
        Table t;  // a hit takes life: its fight goes on, counted anew
        KdMadeOurs(t, g);
        CHECK_FALSE(KdFor(t, g, Table::kTakeoverStillSteps - 10, "Walk", 1.0f, 0.0f, 19));
        CHECK_FALSE(KdFor(t, g, Table::kTakeoverStillSteps - 10, "Walk", 1.0f, 0.0f, 17));
        CHECK(t.Totals().takeover_stuck == 0);
    }
    {
        Table t;  // still only after the watch's 10 s: the idle watch's 20 s, not 180 frames
        KdMadeOurs(t, g);
        CHECK_FALSE(KdFor(t, g, Table::kTakeoverWatchSteps, "Walk", 0.0f, 0.05f));
        CHECK_FALSE(KdFor(t, g, Table::kIdleStillSteps - 5, "Walk", 1.0f));
        CHECK(t.Totals().takeover_stuck == 0);
        CHECK(t.Totals().idle_stuck == 0);
    }
    {
        Table t;  // the fallback key
        t.SetTakeoverWatch(false);
        KdMadeOurs(t, g);
        CHECK_FALSE(KdFor(t, g, Table::kTakeoverStillSteps * 2, "Walk", 3.0f));
        CHECK(t.Totals().takeover_stuck == 0);
    }
    {
        Table t;  // ours from the start: no take-over to watch, only the idle watch's 20 s
        t.SetOn(true, true);
        CHECK_FALSE(KdFor(t, g, Table::kTakeoverStillSteps * 2, "Walk", 3.0f));
        CHECK(t.Totals().takeover_stuck == 0);
    }
}

namespace {

Boss KotakeAt(Role role, std::string animation, bool attacking, float x = 8.0f) {
    Boss b{kActor, kBsa, role, "Enemy_DungeonBoss_Kotake", static_cast<std::uint8_t>(role == Role::owner ? 1 : 2)};
    b.animation = std::move(animation);
    b.life = 12;
    b.attacking = attacking;
    b.own_attack = attacking;
    b.position = coop::protocol::Vec3{x, 147.0f, -137.0f};
    return b;
}

// Kotake made ours in `animation` (her copy's move), its hand-over's own calls taken: the take-over watch's start.
void KotakeMadeOurs(Table& t, FakeGuest& g, const char* animation, bool attacking) {
    t.SetOn(true, true);
    t.Publish({KotakeAt(Role::copy, animation, attacking)});
    t.Receive(kActor, BossBsa{3, 4, std::nullopt, {}});
    while (t.Step(g, false, 0, kMain)) {
        CHECK_FALSE(t.Step(g, true, 0, kMain));
    }
    // Her hand-over's own re-choice (a sister's lock cleared first: kUnlockWaitSteps), taken while she drifts.
    for (std::uint64_t i = 0; i <= Table::kUnlockWaitSteps + 2; ++i) {
        t.Publish({KotakeAt(Role::owner, animation, attacking, 8.0f + static_cast<float>(i))});
        if (t.Step(g, false, 0, kMain)) {
            (void)t.OnBrainVerb(kBsa, 4, true, true);
            CHECK_FALSE(t.Step(g, true, 0, kMain));
        }
    }
    (void)t.TakeNotes();
}

// Frames of Kotake as ours in one state, still; true when a call came (a re-choice).
bool KotakeFor(Table& t, FakeGuest& g, std::uint64_t steps, const char* animation, bool attacking) {
    for (std::uint64_t i = 0; i < steps; ++i) {
        t.Publish({KotakeAt(Role::owner, animation, attacking)});
        if (t.Step(g, false, 0, kMain)) {
            return true;
        }
    }
    return false;
}

}  // namespace

TEST_CASE("fix-twinrova-watch-cuts-beam-0144: a beam her own AI starts after the take-over is never cut as stuck") {
    // ip18 (keep-ip18-twinrova-ask B:13904-14241): Kotake made ours between moves ('Stop', verb 104, no attack), her
    // own AI asked verb 121 4 s later ("attack starts"), and the take-over watch cut her 'BeamAttack_Loop' as stuck
    // 180 frames later, 277 frames into a beam that runs 296-325 frames natively (14 owner-side beams, same logs).
    FakeGuest g;
    const std::int32_t brain = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    KotakeMadeOurs(t, g, "Stop", false);
    CHECK_FALSE(KotakeFor(t, g, 51, "Stop", false));  // (her verb-104 wait, moving in place: still, short)
    t.Publish({KotakeAt(Role::owner, "BeamAttack_Charge_Loop", true)});
    const auto notes = t.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) {
        return n.find("Enemy_DungeonBoss_Kotake: its own AI started an attack as ours ") != std::string::npos &&
               n.find("('BeamAttack_Charge_Loop'): alive, the take-over watch ends") != std::string::npos;
    }));
    CHECK_FALSE(t.Step(g, false, 0, kMain));
    CHECK_FALSE(KotakeFor(t, g, 60, "BeamAttack_Charge_Loop", true));
    // Her whole native beam's loop held still with no hit (here longer than any native one): never cut.
    CHECK_FALSE(KotakeFor(t, g, Table::kTakeoverStillSteps * 2, "BeamAttack_Loop", true));
    CHECK(t.Totals().takeover_stuck == 0);
    CHECK(t.Totals().idle_stuck == 0);
    // The idle watch still stands behind it: still 20 s in one attack with no hit (an AI that lost its fight).
    CHECK(KotakeFor(t, g, Table::kIdleStillSteps, "BeamAttack_Loop", true));
    CHECK(t.Totals().idle_stuck == 1);
}

TEST_CASE("fix-twinrova-watch-cuts-beam-0144: the move she was taken over in, held still, is still freed") {
    // run 18 B:14477 (rca-twinrova-first-takeover-0144): her beam taken over in 'BeamAttack_Charge_Loop', her asks
    // since verb 104 (no attack) x182, her body never left it: 'take-over stuck: restarted ... (1 of 2)'.
    FakeGuest g;
    const std::int32_t brain = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    for (const bool asks_attack : {false, true}) {
        CAPTURE(asks_attack);
        Table t;
        KotakeMadeOurs(t, g, "BeamAttack_Charge_Loop", true);
        // (attacking on from the copy: no attack of hers starts as ours, the copied state is judged)
        CHECK_FALSE(KotakeFor(t, g, Table::kTakeoverStillSteps - 2, "BeamAttack_Charge_Loop", asks_attack));
        CHECK(KotakeFor(t, g, 4, "BeamAttack_Charge_Loop", asks_attack));
        CHECK(t.Totals().takeover_stuck == 1);
        const auto notes = t.TakeNotes();
        CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) {
            return n.find("Enemy_DungeonBoss_Kotake: take-over stuck: restarted ('BeamAttack_Charge_Loop'") !=
                   std::string::npos;
        }));
    }
}

namespace {

// fix-twinrova-hostquit-koume-hangs-0144: the first call that is no sister's after-attack put (each put answered
// taken), with the frames stepped and the puts made before it; nothing in 10 frames: no call.
struct AfterPuts {
    int frames = 0;
    int puts = 0;
    std::optional<CoopPuppet::Call> call;
};
AfterPuts FirstCallAfterPuts(Table& t, FakeGuest& g) {
    AfterPuts r;
    while (r.frames < 10) {
        ++r.frames;
        r.call = t.Step(g, false, 0, kMain);
        if (!r.call) {
            continue;
        }
        std::int32_t verb = 0;
        g.Read(kBlock + addr::kReqVerb, &verb, 4);
        if (r.call->function == kMain + addr::kRequestActionVerb && verb == Table::kSisterAfterAttackVerb) {
            ++r.puts;
            CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
            g.bytes.erase(kBlock + addr::kReqVerb);
            r.call.reset();
            continue;
        }
        break;
    }
    return r;
}

// build-twinrova-midbeam-0144: a sister (Koume by default) as the ip20 A excerpt shows her.
Boss SisterAt(Role role, const char* animation, bool attacking, float x, const char* name = "Enemy_DungeonBoss_Koume",
              std::uint64_t actor = kActor, std::uint64_t bsa = kBsa) {
    Boss b{actor, bsa, role, name, static_cast<std::uint8_t>(role == Role::owner ? 1 : 2)};
    b.animation = animation;
    b.life = 12;
    b.attacking = attacking;
    b.own_attack = attacking;
    b.position = coop::protocol::Vec3{x, 147.0f, -166.0f};
    return b;
}

struct MidBeamSister {
    const char* name;
    std::uint64_t actor;
    std::uint64_t bsa;
};

// Her copy in 'BeamAttack_Loop', verb 121 put in (its own node known), attacking on: the mid-attack plan's start.
void SistersMidBeamCopies(Table& t, FakeGuest& g, const std::vector<MidBeamSister>& sisters) {
    auto beam = ActionFromRequest(GameRequest(121, 0));
    REQUIRE(beam);
    beam->flags = 0;
    t.SetOn(true, true);
    t.SetTurns(true);
    std::vector<Boss> copies;
    for (const auto& s : sisters) {
        copies.push_back(SisterAt(Role::copy, "BeamAttack_Loop", true, 15.0f, s.name, s.actor, s.bsa));
    }
    t.Publish(copies);
    for (const auto& s : sisters) {
        const std::int32_t brain = 6;
        g.Write(s.bsa + addr::kBsaBrainVerb, &brain, 4);
        CHECK_FALSE(t.OnActionVerb(s.bsa, GameRequest(121, kNode), true, false));
        t.Receive(s.actor, BossBsa{3, 6, beam, {}});
        REQUIRE(t.Step(g, false, 0, kMain));
        if (t.Step(g, true, kBlock, kMain)) {  // (the block: made for the first one, written again for the next)
            CHECK_FALSE(t.Step(g, true, 0, kMain));
        }
        g.bytes.erase(kBlock + addr::kReqVerb);
    }
    (void)t.TakeNotes();
}

// One frame of ours: published, its call made and answered. What the frame gave.
struct MidBeamFrame {
    std::vector<std::uint64_t> clears;
    std::vector<std::uint64_t> calls;  // (the BSA each call was made for)
    std::vector<std::uint64_t> functions;
    std::vector<std::string> notes;
};
MidBeamFrame MidBeamStep(Table& t, FakeGuest& g, const std::vector<Boss>& bosses) {
    MidBeamFrame f;
    t.Publish(bosses);
    f.clears = t.TakeLockClears();
    // (each answer may give the next entry's call: both sisters' in one frame)
    for (auto c = t.Step(g, false, 0, kMain); c;) {
        f.calls.push_back(c->x[0]);
        f.functions.push_back(c->function);
        const bool brain = c->function == kMain + addr::kSetBrainVerb;  // (row 178's start-over: its action request)
        c = t.Step(g, true, brain ? 0 : addr::kActionTaken, kMain);
        REQUIRE(f.calls.size() < 4);
    }
    f.notes = t.TakeNotes();
    return f;
}

bool HasNote(const std::vector<std::string>& notes, const std::string& part) {
    return std::any_of(notes.begin(), notes.end(), [&](const std::string& n) { return n.find(part) != std::string::npos; });
}

// Koume made ours mid-beam (the take-over frame: still attacking, as A:409), then her re-choice answered.
void KoumeMadeOursMidBeam(Table& t, FakeGuest& g) {
    SistersMidBeamCopies(t, g, {{"Enemy_DungeonBoss_Koume", kActor, kBsa}});
    const auto f = MidBeamStep(t, g, {SisterAt(Role::owner, "BeamAttack_Loop", true, 15.0f)});
    CHECK(HasNote(f.notes, "Enemy_DungeonBoss_Koume: made ours mid-attack (verb 121)"));
    CHECK(f.clears == std::vector<std::uint64_t>{kActor});
}

}  // namespace

TEST_CASE("build-twinrova-midbeam-0144: a sister made ours mid-beam, flying under the copied loop, is freed (ip20 A)") {
    // ip20 A:408-1163: Koume made ours mid-attack (verb 121), her attack ends the next frame (A:416), her AI chooses
    // again (A:422) and asks verb 4 (Fly) for 46 s under 'BeamAttack_Loop', lock back at 1: only the 45-s net freed her.
    FakeGuest g;
    Table t;
    KoumeMadeOursMidBeam(t, g);
    float x = 15.0f;
    int frame = 0;
    std::vector<int> stuck_at, call_at, clear_at, put_at;
    std::vector<std::string> stuck_notes;
    std::uint64_t last_stuck = 0;
    for (; frame < 2700; ++frame) {
        x += 0.05f;  // (her Fly move carries her)
        const auto f = MidBeamStep(t, g, {SisterAt(Role::owner, "BeamAttack_Loop", false, x)});
        for (const std::uint64_t fn : f.functions) {
            if (fn == kMain + addr::kSetBrainVerb) {
                call_at.push_back(frame);
            } else {
                CHECK(fn == kMain + addr::kRequestActionVerb);  // (fix-twinrova-hostquit-koume-hangs-0144: verb 40 first)
                put_at.push_back(frame);
            }
        }
        if (!f.clears.empty()) {
            CHECK(f.clears == std::vector<std::uint64_t>{kActor});
            clear_at.push_back(frame);
        }
        if (t.Totals().takeover_stuck != last_stuck) {
            last_stuck = t.Totals().takeover_stuck;
            stuck_at.push_back(frame);
            for (const auto& n : f.notes) stuck_notes.push_back(n);
        }
    }
    CAPTURE(stuck_at);
    CAPTURE(call_at);
    // Her take-over's own re-choice waits kUnlockWaitSteps for its lock clear (taken at the take-over).
    // (fix-twinrova-hostquit-koume-hangs-0144: each re-choice after kAfterAttackSteps puts of verb 40; after the cap
    // her start play and one more round: a 4th re-choice, a 3rd restart.)
    REQUIRE(call_at.size() == 4);
    CHECK(put_at.size() == 4 * Table::kAfterAttackSteps);
    CHECK(call_at[0] < static_cast<int>(Table::kUnlockWaitSteps));
    // kTakeoverStillSteps frames in the copied loop with no attack of hers, counted from her re-choice's answer.
    REQUIRE(stuck_at.size() == 3);
    CHECK(stuck_at[0] - call_at[0] == static_cast<int>(Table::kTakeoverStillSteps));
    CHECK(clear_at == std::vector<int>{stuck_at[0], stuck_at[1], stuck_at[2]});
    // (her brain verb waits for the clear and her after-attack puts: the stuck frame's own Step reads her own ask,
    // then kAfterAttackSteps frames of puts)
    CHECK(call_at[1] - stuck_at[0] == static_cast<int>(Table::kAfterAttackSteps) + 1);
    CHECK(stuck_at[1] - call_at[1] == static_cast<int>(Table::kTakeoverStillSteps));
    CHECK(call_at[2] - stuck_at[1] == static_cast<int>(Table::kAfterAttackSteps) + 1);
    CHECK(t.Totals().takeover_stuck == 3);  // (the cap, a start play, one more round; then the sisters' 45-s net)
    CHECK(t.Totals().takeover_start_plays == 2);
    CHECK(t.Totals().idle_stuck == 0);
    CHECK(HasNote(stuck_notes, "Enemy_DungeonBoss_Koume: take-over stuck: restarted ('BeamAttack_Loop' held 180 "
                               "frames since it was made ours mid-attack, no attack of her own, "));
    // (design-boss-takeover-stuck-0153 P0: this watch's line says its hand-over too)
    CHECK(HasNote(stuck_notes, "; plan rechoose, 0 late, handed in same, held from "));
    CHECK(HasNote(stuck_notes, ", attacking 0): lock cleared, "));
    CHECK(HasNote(stuck_notes, "lock cleared, its after-attack verb 40 goes in first, its AI chooses again (1 of 2)"));
    CHECK(HasNote(stuck_notes, "lock cleared, its after-attack verb 40 goes in first, its AI chooses again (2 of 2)"));
}

TEST_CASE("build-twinrova-midbeam-0144: her own beam in the copied loop is never cut, still or moving") {
    for (const bool moving : {false, true}) {
        for (const char* own : {"BeamAttack_Loop", "BeamAttack_Charge_Loop"}) {
            CAPTURE(moving);
            CAPTURE(own);
            FakeGuest g;
            Table t;
            KoumeMadeOursMidBeam(t, g);
            float x = 15.0f;
            std::vector<std::string> notes;
            for (int frame = 0; frame < 30 + 325 + 400; ++frame) {
                x += moving ? 0.05f : 0.0f;
                const bool beam = frame >= 30 && frame < 30 + 325;
                const char* animation = beam ? own : "BeamAttack_Loop";
                const auto f = MidBeamStep(t, g, {SisterAt(Role::owner, frame < 30 ? "BeamAttack_Loop" : animation,
                                                           beam, x)});
                notes.insert(notes.end(), f.notes.begin(), f.notes.end());
            }
            CHECK(t.Totals().takeover_stuck == 0);
            CHECK(HasNote(notes, "Enemy_DungeonBoss_Koume: its own AI started an attack as ours 0 s after it was made "
                                 "ours ('" + std::string(own) + "'): alive, the take-over watch ends"));
        }
    }
}

TEST_CASE("build-twinrova-midbeam-0144: her animation changes once: over for this take-over") {
    FakeGuest g;
    Table t;
    KoumeMadeOursMidBeam(t, g);
    float x = 15.0f;
    for (int frame = 0; frame < 100 + 1 + 400; ++frame) {
        x += 0.05f;
        MidBeamStep(t, g, {SisterAt(Role::owner, frame == 100 ? "Fly_Start" : "BeamAttack_Loop", false, x)});
    }
    CHECK(t.Totals().takeover_stuck == 0);
}

TEST_CASE("build-twinrova-midbeam-0144: handed away and back mid-beam: counted anew, tries from 0") {
    FakeGuest g;
    Table t;
    KoumeMadeOursMidBeam(t, g);
    float x = 15.0f;
    for (int frame = 0; frame < 120; ++frame) {
        x += 0.05f;
        MidBeamStep(t, g, {SisterAt(Role::owner, "BeamAttack_Loop", false, x)});
    }
    CHECK(t.Totals().takeover_stuck == 0);
    // Away to the other game (a copy again) and back, mid-attack again: the role change arms it anew.
    t.Publish({SisterAt(Role::copy, "BeamAttack_Loop", true, x)});
    (void)t.Step(g, false, 0, kMain);
    auto beam = ActionFromRequest(GameRequest(121, 0));
    REQUIRE(beam);
    beam->flags = 0;
    t.Receive(kActor, BossBsa{4, 6, beam, {}});
    while (auto c = t.Step(g, false, 0, kMain)) {
        (void)c;
        CHECK_FALSE(t.Step(g, true, kBlock, kMain));
    }
    g.bytes.erase(kBlock + addr::kReqVerb);
    (void)t.TakeNotes();
    const auto back = MidBeamStep(t, g, {SisterAt(Role::owner, "BeamAttack_Loop", true, x)});
    CHECK(HasNote(back.notes, "made ours mid-attack (verb 121)"));
    int first = -1, answered = -1;
    for (int frame = 0; frame < 2700 && first < 0; ++frame) {
        x += 0.05f;
        const auto f = MidBeamStep(t, g, {SisterAt(Role::owner, "BeamAttack_Loop", false, x)});
        if (answered < 0 && std::count(f.functions.begin(), f.functions.end(), kMain + addr::kSetBrainVerb) > 0) {
            answered = frame;  // (her re-choice; fix-twinrova-hostquit-koume-hangs-0144: after her verb-40 puts)
        }
        if (t.Totals().takeover_stuck == 1) {
            first = frame;
            CHECK(HasNote(f.notes, "(1 of 2)"));
        }
    }
    REQUIRE(answered >= 0);
    CHECK(first - answered == static_cast<int>(Table::kTakeoverStillSteps));
}

TEST_CASE("build-twinrova-midbeam-0144: both sisters made ours mid-beam in one list: each freed on her own") {
    constexpr std::uint64_t kActor2 = 0x1100000;
    constexpr std::uint64_t kBsa2 = 0x2100000;
    FakeGuest g;
    Table t;
    SistersMidBeamCopies(t, g, {{"Enemy_DungeonBoss_Koume", kActor, kBsa}, {"Enemy_DungeonBoss_Kotake", kActor2, kBsa2}});
    const auto both = [&](bool attacking, float x) {
        return std::vector<Boss>{SisterAt(Role::owner, "BeamAttack_Loop", attacking, x),
                                 SisterAt(Role::owner, "BeamAttack_Loop", attacking, -x, "Enemy_DungeonBoss_Kotake",
                                          kActor2, kBsa2)};
    };
    const auto f0 = MidBeamStep(t, g, both(true, 15.0f));
    CHECK(f0.clears == std::vector<std::uint64_t>{kActor, kActor2});
    std::vector<std::uint64_t> clears;
    float x = 15.0f;
    for (int frame = 0; frame < 300; ++frame) {
        x += 0.05f;
        const auto f = MidBeamStep(t, g, both(false, x));
        clears.insert(clears.end(), f.clears.begin(), f.clears.end());
    }
    CHECK(t.Totals().takeover_stuck == 2);
    std::sort(clears.begin(), clears.end());
    CHECK(clears == std::vector<std::uint64_t>{kActor, kActor2});
}

TEST_CASE("build-twinrova-midbeam-0144: inside an event she waits, then 180 frames after it ends") {
    FakeGuest g;
    Table t;
    KoumeMadeOursMidBeam(t, g);
    float x = 15.0f;
    for (int frame = 0; frame < 20; ++frame) {
        x += 0.05f;
        MidBeamStep(t, g, {SisterAt(Role::owner, "BeamAttack_Loop", false, x)});
    }
    t.SetEvent(true);
    for (int frame = 0; frame < 300; ++frame) {
        x += 0.05f;
        MidBeamStep(t, g, {SisterAt(Role::owner, "BeamAttack_Loop", false, x)});
    }
    CHECK(t.Totals().takeover_stuck == 0);
    t.SetEvent(false);
    int fired = -1;
    for (int frame = 0; frame < 400 && fired < 0; ++frame) {
        x += 0.05f;
        MidBeamStep(t, g, {SisterAt(Role::owner, "BeamAttack_Loop", false, x)});
        if (t.Totals().takeover_stuck == 1) {
            fired = frame;
        }
    }
    CAPTURE(fired);
    CHECK(fired >= static_cast<int>(Table::kTakeoverStillSteps) - 2);
    CHECK(fired <= static_cast<int>(Table::kTakeoverStillSteps) + 2);
}

TEST_CASE("build-twinrova-midbeam-0144: merged Twinrova, Phantom Ganon, Gohma keep row 178 and are never armed") {
    for (const char* name : {"Enemy_DungeonBoss_Twinrova", "Enemy_DungeonBoss_PhantomGanon", "Enemy_DungeonBoss_Gohma"}) {
        CAPTURE(name);
        FakeGuest g;
        Table t;
        SistersMidBeamCopies(t, g, {{name, kActor, kBsa}});
        float x = 15.0f;
        std::vector<std::string> notes;
        auto f = MidBeamStep(t, g, {SisterAt(Role::owner, "BeamAttack_Loop", true, x, name)});
        notes = f.notes;
        for (int frame = 0; frame < 600; ++frame) {
            x += 0.05f;
            f = MidBeamStep(t, g, {SisterAt(Role::owner, "BeamAttack_Loop", false, x, name)});
            notes.insert(notes.end(), f.notes.begin(), f.notes.end());
        }
        CHECK(HasNote(notes, "starts over as ours (row 178)"));
        CHECK(t.Totals().takeover_stuck == 0);
        CHECK_FALSE(HasNote(notes, "take-over stuck"));
        CHECK(t.Totals().after_attack_puts == 0);  // (fix-twinrova-hostquit-koume-hangs-0144: sisters only)
        CHECK(t.TakeStartPlays().empty());
    }
}

TEST_CASE("design-boss-owner-model-0144 P1c: a boss of ours idle 20 s in one place with no hit chooses again (Ganondorf)") {
    // bubba000 12-15: Ganondorf in 'Wait' for ~3 min hitting nobody; only a ground pound under him woke his AI.
    FakeGuest g;
    const std::int32_t brain = 14;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    const auto dorf = [](float x, std::int32_t life = 30) {
        Boss b{kActor, kBsa, Role::owner, "Enemy_DungeonBoss_Ganondorf", 1};
        b.animation = "Wait";
        b.life = life;
        b.position = coop::protocol::Vec3{x, 2.0f, 0.0f};
        b.own_attack = false;  // verb 103, attributes 0x0 (bubba000 12-15 host log)
        return b;
    };
    const auto hold = [&](Table& t, std::uint64_t steps, float x, std::int32_t life = 30) {
        for (std::uint64_t i = 0; i < steps; ++i) {
            t.Publish({dorf(x, life)});
            if (auto c = t.Step(g, false, 0, kMain)) {
                return std::optional<CoopPuppet::Call>(c);
            }
        }
        return std::optional<CoopPuppet::Call>();
    };
    Table t;
    t.SetOn(true, true);
    CHECK_FALSE(hold(t, Table::kIdleStillSteps - 1, 0.0f));
    (void)t.TakeNotes();
    const auto c = hold(t, 3, 0.0f);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kSetBrainVerb);
    CHECK(t.Totals().idle_stuck == 1);
    const auto notes = t.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(),
                      [](const std::string& n) { return n.find("idle: restarted ('Wait'") != std::string::npos; }));
    CHECK_FALSE(t.OnBrainVerb(kBsa, brain, true, true));
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    // Still idle: again every 20 s, up to 3 times in one still stretch; then left.
    for (int i = 0; i < 2; ++i) {
        REQUIRE(hold(t, Table::kIdleStillSteps + 2, 0.0f));
        CHECK_FALSE(t.OnBrainVerb(kBsa, brain, true, true));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
    }
    CHECK_FALSE(hold(t, Table::kIdleStillSteps * 2, 0.0f));
    CHECK(t.Totals().idle_stuck == 3);
    // Moved: a new stretch, judged again.
    CHECK_FALSE(hold(t, 2, 4.0f));
    REQUIRE(hold(t, Table::kIdleStillSteps + 2, 4.0f));
    CHECK(t.Totals().idle_stuck == 4);
    // Off: never.
    Table off;
    off.SetOn(true, true);
    off.SetTakeoverWatch(false);
    CHECK_FALSE(hold(off, Table::kIdleStillSteps * 2, 0.0f));
    CHECK(off.Totals().idle_stuck == 0);
}

TEST_CASE("design-boss-owner-model-0144 P1c: the idle watch never re-chooses a wait on the players (review-0144-bq)") {
    // Barinade spinning while her jellyfish fight (any boss's no-attack phase: Phantom Ganon in his paintings,
    // Volvagia burrowed, Dead Hand under the ground): one animation, one place, no hit, no Attack attribute.
    CHECK(IdleWaitJudged("Enemy_DungeonBoss_Ganondorf"));
    CHECK_FALSE(IdleWaitJudged("Enemy_DungeonBoss_Barinade"));
    CHECK_FALSE(IdleWaitJudged("Enemy_DungeonBoss_PhantomGanon"));
    FakeGuest g;
    const std::int32_t brain = 4;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    const auto bari = [](std::optional<bool> own_attack) {
        Boss b{kActor, kBsa, Role::owner, "Enemy_DungeonBoss_Barinade", 1};
        b.animation = "Spin";
        b.life = 24;
        b.position = coop::protocol::Vec3{0.0f, 1.0f, 0.0f};
        b.own_attack = own_attack;
        return b;
    };
    const auto hold = [&](Table& t, std::uint64_t steps, std::optional<bool> own_attack) {
        for (std::uint64_t i = 0; i < steps; ++i) {
            t.Publish({bari(own_attack)});
            if (auto c = t.Step(g, false, 0, kMain)) {
                return std::optional<CoopPuppet::Call>(c);
            }
        }
        return std::optional<CoopPuppet::Call>();
    };
    {
        Table t;  // a wait (no Attack attribute) or nothing read: never judged
        t.SetOn(true, true);
        CHECK_FALSE(hold(t, Table::kIdleStillSteps * 2, false));
        CHECK_FALSE(hold(t, Table::kIdleStillSteps * 2, std::nullopt));
        CHECK(t.Totals().idle_stuck == 0);
    }
    {
        Table t;  // a fight move held as long: judged, as Ganondorf's wait
        t.SetOn(true, true);
        REQUIRE(hold(t, Table::kIdleStillSteps + 2, true));
        CHECK(t.Totals().idle_stuck == 1);
    }
}


namespace {

// design-boss-softlocks-0144 P3: the throne room's White knuckle as Publish gets it from CoopObjects (plain, on the
// brain path; throne_partner_dead from Sync::ThronePartnerDead: its Black dead, our Link near).
Boss ThroneWhite(Role role, const char* animation, bool partner_dead) {
    Boss b{kActor, kBsa, role, "Enemy_IronKnuckle_White", static_cast<std::uint8_t>(role == Role::owner ? 1 : 2)};
    b.plain = true;
    b.animation = animation;
    b.life = 30;
    b.position = coop::protocol::Vec3{-4.756f, 149.647f, -28.654f};
    b.throne_partner_dead = partner_dead;
    return b;
}

// Frames of it in one state: how many brain verb 12 sets (the stand-up) Step gave; every call is made.
int ThroneStands(Table& t, FakeGuest& g, std::uint64_t frames, const Boss& b) {
    int n = 0;
    for (std::uint64_t i = 0; i < frames; ++i) {
        t.Publish({b});
        if (const auto c = t.Step(g, false, 0, kMain)) {
            if (c->function == kMain + addr::kSetBrainVerb && c->x[0] == kBsa && c->x[1] == 12 && c->x[2] == 1) {
                ++n;
                CHECK_FALSE(t.OnBrainVerb(kBsa, 12, true, true));  // (our caller's call: kept, sent to the copies)
            }
            t.Step(g, true, 0, kMain);
        }
    }
    return n;
}

}  // namespace

TEST_CASE("design-boss-softlocks-0144 P3: our seated knuckle with its partner dead stands up (brain verb 12), logged") {
    FakeGuest g;
    const std::int32_t sit_verb = 3;
    g.Write(kBsa + addr::kBsaBrainVerb, &sit_verb, 4);
    Table t;
    t.SetOn(true, true);
    const Boss sits = ThroneWhite(Role::owner, "Sit", true);
    CHECK(ThroneStands(t, g, Table::kThroneSitSteps - 1, sits) == 0);  // (2 s of Sit first)
    auto notes = t.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) {
        return n.find("Enemy_IronKnuckle_White: sits after its partner's death: partner actor found 0, its life ?") !=
               std::string::npos;
    }));
    CHECK(ThroneStands(t, g, 5, sits) == 1);
    CHECK(t.Totals().throne_stood == 1);
    notes = t.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) {
        return n.find("Enemy_IronKnuckle_White: its partner is dead and it still sits: stood up") != std::string::npos;
    }));
    // Still in Sit: again once per 5 s, at most 5 times.
    CHECK(ThroneStands(t, g, Table::kThroneStandEverySteps - 10, sits) == 0);
    CHECK(ThroneStands(t, g, 10, sits) == 1);
    CHECK(ThroneStands(t, g, Table::kThroneStandEverySteps * 10, sits) == 3);
    CHECK(t.Totals().throne_stood == Table::kMaxThroneStands);
}

TEST_CASE("design-boss-softlocks-0144 P3 (review): a stand-up call the frame could not make is asked again, not lost") {
    FakeGuest g;
    const std::int32_t sit_verb = 3;
    g.Write(kBsa + addr::kBsaBrainVerb, &sit_verb, 4);
    Table t;
    t.SetOn(true, true);
    const Boss sits = ThroneWhite(Role::owner, "Sit", true);
    CHECK(ThroneStands(t, g, Table::kThroneSitSteps - 1, sits) == 0);
    std::optional<CoopPuppet::Call> c;
    for (int i = 0; i < 5 && !c; ++i) {
        t.Publish({sits});
        c = t.Step(g, false, 0, kMain);  // (due within these frames: asked)
    }
    REQUIRE(c);
    CHECK(c->x[1] == 12);
    t.Publish({sits});
    const auto again = t.Step(g, false, 0, kMain);  // (last frame's call not made: asked again at once)
    REQUIRE(again);
    CHECK(again->function == kMain + addr::kSetBrainVerb);
    CHECK(again->x[1] == 12);
    t.Step(g, true, 0, kMain);
    CHECK(ThroneStands(t, g, 30, sits) == 0);  // (made: no more until kThroneStandEverySteps)
    CHECK(t.Totals().throne_stood == 1);
    CHECK(t.Totals().owner_rechosen == 0);
}

TEST_CASE("design-boss-softlocks-0144 P3: partner alive, standing up, standing, a copy or event held: nothing") {
    FakeGuest g;
    const std::int32_t sit_verb = 3;
    g.Write(kBsa + addr::kBsaBrainVerb, &sit_verb, 4);
    {
        Table t;  // its partner alive (or unloaded, or our Link elsewhere: the Sync sets nothing)
        t.SetOn(true, true);
        CHECK(ThroneStands(t, g, Table::kThroneSitSteps * 5, ThroneWhite(Role::owner, "Sit", false)) == 0);
        CHECK(t.Totals().throne_stood == 0);
    }
    {
        Table t;  // its own StandUp runs, then it fights: nothing asked
        t.SetOn(true, true);
        CHECK(ThroneStands(t, g, Table::kThroneSitSteps * 2, ThroneWhite(Role::owner, "StandUp", true)) == 0);
        CHECK(ThroneStands(t, g, Table::kThroneSitSteps * 2, ThroneWhite(Role::owner, "Walk", true)) == 0);
        CHECK(t.Totals().throne_stood == 0);
    }
    {
        Table t;  // stood up once, then leaves Sit: never again
        t.SetOn(true, true);
        CHECK(ThroneStands(t, g, Table::kThroneSitSteps + 5, ThroneWhite(Role::owner, "Sit", true)) == 1);
        CHECK(ThroneStands(t, g, 30, ThroneWhite(Role::owner, "StandUp", true)) == 0);
        CHECK(ThroneStands(t, g, Table::kThroneStandEverySteps * 3, ThroneWhite(Role::owner, "Walk", true)) == 0);
        CHECK(t.Totals().throne_stood == 1);
    }
    {
        Table t;  // a copy: the owner's game stands it up (its verb comes to us); ours never asks
        t.SetOn(true, true);
        CHECK(ThroneStands(t, g, Table::kThroneSitSteps * 3, ThroneWhite(Role::copy, "Sit", true)) == 0);
        CHECK(t.Totals().throne_stood == 0);
    }
}

TEST_CASE("design-boss-softlocks-0144 P3: an owner change after the death: the NEW owner stands it up") {
    // bubba000 12-15 / pisces 138347: the Black dead, the White handed over; its Sit starts again in the new owner's
    // game with no partner to remember and waits for good.
    FakeGuest g;
    const std::int32_t sit_verb = 3;
    g.Write(kBsa + addr::kBsaBrainVerb, &sit_verb, 4);
    Table t;
    t.SetOn(true, true);
    CHECK(ThroneStands(t, g, Table::kThroneSitSteps * 3, ThroneWhite(Role::copy, "Sit", true)) == 0);
    CHECK(ThroneStands(t, g, Table::kThroneSitSteps + 5, ThroneWhite(Role::owner, "Sit", true)) == 1);
    CHECK(t.Totals().throne_stood == 1);
}

TEST_CASE("build-twinrova-idle-2-0144: a sister made ours by resume or by row 178's start-over: her lock is cleared too") {
    // 12-17 (rca-twinrova-idle-2-0144 (1)): every sister take-over took the resume or the row-178 branch, which set no
    // `rechoose`, so the clear (P1) ran in no try. Now every take-over of a sister mid-fight clears it, once.
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto turn = ActionFromRequest(GameRequest(104, 0));
    REQUIRE(turn);
    turn->flags = 0;
    for (const bool resume : {true, false}) {
        for (const char* name : {"Enemy_DungeonBoss_Kotake", "Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Twinrova",
                                 "Enemy_DungeonBoss_PhantomGanon"}) {
            CAPTURE(resume);
            CAPTURE(name);
            const bool sister = IsTwinrovaSister(name);
            const auto boss = [&](Role role) {
                Boss b = Phantom(role);
                b.name = name;
                b.animation = "Wait";
                b.attacking = !resume;  // (resume: between moves; row 178: mid-attack)
                return b;
            };
            Table t;
            t.SetOn(true, true);
            t.SetTurns(true);
            t.Publish({boss(Role::copy)});
            // resume: its own AI asked the owner's move itself; row 178: another one, naming its node
            CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(resume ? 104 : 1, kNode), true, false));
            t.Receive(kActor, BossBsa{3, 6, turn, {}});
            REQUIRE(t.Step(g, false, 0, kMain));
            REQUIRE(t.Step(g, true, kBlock, kMain));
            CHECK_FALSE(t.Step(g, true, 0, kMain));
            (void)t.TakeNotes();
            t.Publish({boss(Role::owner)});
            std::string notes;
            for (const auto& n : t.TakeNotes()) notes += n + " | ";
            CAPTURE(notes);
            // (resume: between moves; else row 178's start-over, or Twinrova whose own AI had left the move: goes on)
            CHECK((notes.find(resume ? "made ours between moves" : "starts over as ours (row 178)") != std::string::npos ||
                   (!resume && notes.find("its own AI already in verb") != std::string::npos) ||
                   (!resume && sister && notes.find("made ours mid-attack (verb 104)") != std::string::npos)));
            CHECK(t.TakeLockClears() == (sister ? std::vector<std::uint64_t>{kActor} : std::vector<std::uint64_t>{}));
            t.Publish({boss(Role::owner)});
            CHECK(t.TakeLockClears().empty());  // once
        }
    }
}

TEST_CASE("build-twinrova-idle-2-0144: a sister of ours counts her attack starts, a copy or another boss: none") {
    for (const char* name : {"Enemy_DungeonBoss_Kotake", "Enemy_DungeonBoss_PhantomGanon"}) {
        for (const Role role : {Role::owner, Role::copy}) {
            CAPTURE(name);
            const bool counts = IsTwinrovaSister(name) && role == Role::owner;
            Table t;
            t.SetOn(true, true);
            Boss b = Phantom(role);
            b.name = name;
            b.animation = "Wait";
            b.position = coop::protocol::Vec3{10.4f, -2.0f, 300.6f};
            for (const std::optional<bool> a : {std::optional<bool>(false), std::optional<bool>(true),
                                                std::optional<bool>(true), std::optional<bool>(),
                                                std::optional<bool>(false), std::optional<bool>(true)}) {
                b.attacking = a;
                t.Publish({b});
            }
            CHECK(t.TakeSisterAttackStarts() == (counts ? 2u : 0u));
            CHECK(t.TakeSisterAttackStarts() == 0u);
            CHECK(t.OwnsFight(kActor) == (role == Role::owner));
            CHECK(t.StateLine(kActor).find(std::string(role == Role::owner ? "ours" : "a copy") + ", brain ") == 0);
            CHECK(t.StateLine(kActor).find("'Wait' at (10, -2, 301)") != std::string::npos);
            CHECK(t.StateLine(0x9900000) == "not listed");
        }
    }
}

TEST_CASE("build-twinrova-sister-rechoose-0144: a sister made ours mid-attack chooses again, never row 178's start-over") {
    // rca-twinrova-first-takeover-0144 fix 1: a sister's attack is her old owner's manager's order. Started over as
    // ours (row 178) it was cut the next frame and left her in 'BeamAttack_Charge_Loop' (0 beams in 5 tries). Now she
    // chooses again (her lock cleared first, in a session); merged Twinrova and every other boss keep row 178.
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto beam = ActionFromRequest(GameRequest(121, 0));
    REQUIRE(beam);
    beam->flags = 0;
    for (const bool session_end : {false, true}) {
        for (const char* name : {"Enemy_DungeonBoss_Kotake", "Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Twinrova",
                                 "Enemy_DungeonBoss_PhantomGanon", "Enemy_DungeonBoss_Gohma"}) {
            CAPTURE(session_end);
            CAPTURE(name);
            const bool sister = IsTwinrovaSister(name);
            const auto boss = [&](Role role) {
                Boss b = Phantom(role);
                b.name = name;
                b.animation = "BeamAttack_Charge_Loop";
                b.attacking = true;
                return b;
            };
            Table t;
            t.SetOn(true, true);
            t.SetTurns(true);
            t.Publish({boss(Role::copy)});
            CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(121, kNode), true, false));  // (its own node known)
            t.Receive(kActor, BossBsa{3, 6, beam, {}});
            REQUIRE(t.Step(g, false, 0, kMain));
            REQUIRE(t.Step(g, true, kBlock, kMain));
            CHECK_FALSE(t.Step(g, true, 0, kMain));
            (void)t.TakeNotes();
            if (session_end) {
                t.EndSession();
                t.Publish({});
            } else {
                t.Publish({boss(Role::owner)});
            }
            std::string notes;
            for (const auto& n : t.TakeNotes()) notes += n + " | ";
            CAPTURE(notes);
            CHECK((notes.find("starts over as ours (row 178)") != std::string::npos) == !sister);
            CHECK((notes.find("made ours mid-attack (verb 121): her attack was her old manager's order, its after-attack "
                              "verb 40 goes in first, then its AI chooses again") != std::string::npos) == sister);
            CHECK(t.TakeLockClears() ==
                  (sister && !session_end ? std::vector<std::uint64_t>{kActor} : std::vector<std::uint64_t>{}));
            g.bytes.erase(kBlock + addr::kReqVerb);  // (the block is written again)
            const auto [frames, puts, c] = FirstCallAfterPuts(t, g);
            REQUIRE(c);
            CHECK(c->function == kMain + (sister ? addr::kSetBrainVerb : addr::kRequestActionVerb));
            CHECK(c->x[0] == kBsa);
            // (her brain verb waits for the lock clear, as row 325's; fix-boss-takeover-edges-0145: at a session's end
            // too, its clear then handed out by EndSession itself, so TakeLockClears is empty above;
            // fix-twinrova-hostquit-koume-hangs-0144: and for her after-attack verb's kAfterAttackSteps puts)
            CHECK(puts == (sister ? static_cast<int>(Table::kAfterAttackSteps) : 0));
            CHECK(frames == (sister ? static_cast<int>(Table::kAfterAttackSteps) + 2 : 1));
            CHECK_FALSE(t.Step(g, true, sister ? 0 : addr::kActionTaken, kMain));
            CHECK(t.Totals().owner_rechosen == (sister ? 1u : 0u));
            CHECK(t.Totals().owner_restarted == (sister ? 0u : 1u));
            notes.clear();
            for (const auto& n : t.TakeNotes()) notes += n + " | ";
            CHECK((notes.find("her AI chose again (brain verb set again) in 'BeamAttack_Charge_Loop'") !=
                   std::string::npos) == sister);
            CHECK_FALSE(t.Step(g, false, 0, kMain));  // once
        }
    }
}

TEST_CASE("build-twinrova-sister-rechoose-0144: a boss made ours inside our own event: the note, no plan, no clear") {
    // rca-twinrova-first-takeover-0144 fix 2: in our event its own AI ran it all along (OwnTime): nothing is taken
    // over, now said in one line (both 12-17 first hand-overs landed in the new owner's intro).
    FakeGuest g;
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto beam = ActionFromRequest(GameRequest(121, 0));
    REQUIRE(beam);
    beam->flags = 0;
    for (const char* name : {"Enemy_DungeonBoss_Kotake", "Enemy_DungeonBoss_PhantomGanon"}) {
        CAPTURE(name);
        const auto boss = [&](Role role) {
            Boss b = Phantom(role);
            b.name = name;
            b.animation = "BeamAttack_Charge_Loop";
            b.attacking = true;
            return b;
        };
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({boss(Role::copy)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(121, kNode), true, false));
        t.Receive(kActor, BossBsa{3, 6, beam, {}});
        REQUIRE(t.Step(g, false, 0, kMain));
        REQUIRE(t.Step(g, true, kBlock, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        t.SetEvent(true);
        (void)t.TakeNotes();
        t.Publish({boss(Role::owner)});
        std::string notes;
        for (const auto& n : t.TakeNotes()) notes += n + " | ";
        CAPTURE(notes);
        CHECK(notes.find(std::string(name) +
                         ": made ours inside our own event: our game's AI already runs it, nothing to take over") !=
              std::string::npos);
        CHECK(notes.find("row 178") == std::string::npos);
        CHECK(notes.find("mid-attack") == std::string::npos);
        CHECK(t.TakeLockClears().empty());
        for (int i = 0; i < 10; ++i) {
            if (auto c = t.Step(g, false, 0, kMain)) {
                CHECK(c->function != kMain + addr::kSetBrainVerb);
                CHECK(c->function != kMain + addr::kRequestActionVerb);
                (void)t.Step(g, true, 0, kMain);
            }
        }
        CHECK(t.Totals().owner_rechosen == 0u);
        CHECK(t.Totals().owner_restarted == 0u);
    }
}


// fix-boss-takeover-edges-0145 ------------------------------------------------------------------------------------

namespace {

// A sister copy (or another boss) in her old owner's beam, verb 121 put in with its node known, as the tests above.
void SisterCopyMidBeam(Table& t, FakeGuest& g, const char* name, const std::function<Boss(Role)>& boss) {
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    auto beam = ActionFromRequest(GameRequest(121, 0));
    REQUIRE(beam);
    beam->flags = 0;
    (void)name;
    t.SetOn(true, true);
    t.SetTurns(true);
    t.Publish({boss(Role::copy)});
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(121, kNode), true, false));
    t.Receive(kActor, BossBsa{3, 6, beam, {}});
    REQUIRE(t.Step(g, false, 0, kMain));
    REQUIRE(t.Step(g, true, kBlock, kMain));
    CHECK_FALSE(t.Step(g, true, 0, kMain));
    (void)t.TakeNotes();
}

// One frame of ours: the walk's list, then the caller's step (a call answered at once). The brain verb calls made.
int OwnFrame(Table& t, FakeGuest& g, const Boss& b) {
    t.Publish({b});
    if (auto c = t.Step(g, false, 0, kMain)) {
        const bool brain = c->function == kMain + addr::kSetBrainVerb;
        (void)t.Step(g, true, 0, kMain);
        return brain ? 1 : 0;
    }
    return 0;
}

} // namespace

TEST_CASE("fix-boss-takeover-edges-0145: a sister copy mid-beam at the session's end: one lock clear, none left queued") {
    for (const char* name : {"Enemy_DungeonBoss_Kotake", "Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_PhantomGanon"}) {
        CAPTURE(name);
        const bool sister = IsTwinrovaSister(name);
        const auto boss = [&](Role role) {
            Boss b = Phantom(role);
            b.name = name;
            b.animation = "BeamAttack_Charge_Loop";
            b.attacking = true;
            return b;
        };
        FakeGuest g;
        Table t;
        SisterCopyMidBeam(t, g, name, boss);
        // Before: EndSession queued no clear and nothing ran TakeLockClears with no session: her flag stayed.
        const std::vector<std::uint64_t> clears = t.EndSession();
        t.Publish({});
        CHECK(clears == (sister ? std::vector<std::uint64_t>{kActor} : std::vector<std::uint64_t>{}));
        CHECK(t.TakeLockClears().empty());  // (delivered by the caller now: nothing left for the next session)
        std::string notes;
        for (const auto& n : t.TakeNotes()) notes += n + " | ";
        CAPTURE(notes);
        CHECK(notes.find("the session ended mid-fight") != std::string::npos);
        // Her re-choice waits for the clear (kUnlockWaitSteps), then is made once.
        g.bytes.erase(kBlock + addr::kReqVerb);
        const auto [frames, puts, c] = FirstCallAfterPuts(t, g);
        REQUIRE(c);
        CHECK(puts == (sister ? static_cast<int>(Table::kAfterAttackSteps) : 0));  // (fix-twinrova-hostquit-koume-hangs-0144)
        CHECK(frames == (sister ? static_cast<int>(Table::kAfterAttackSteps) + 2 : 1));
        CHECK_FALSE(t.Step(g, true, sister ? 0 : addr::kActionTaken, kMain));
        for (int i = 0; i < 5; ++i) CHECK_FALSE(t.Step(g, false, 0, kMain));
        // The next session: a fresh take-over queues its own, nothing from before.
        t.Publish({boss(Role::copy)});
        t.Publish({boss(Role::owner)});
        CHECK(t.TakeLockClears() == (sister ? std::vector<std::uint64_t>{kActor} : std::vector<std::uint64_t>{}));
        CHECK(t.TakeLockClears().empty());
    }
}

TEST_CASE("fix-boss-takeover-edges-0145: made ours inside a short event of ours: planned once after it, lock cleared") {
    for (const char* name : {"Enemy_DungeonBoss_Kotake", "Enemy_DungeonBoss_PhantomGanon"}) {
        for (const bool attack_after : {false, true}) {
            CAPTURE(name);
            CAPTURE(attack_after);
            const bool sister = IsTwinrovaSister(name);
            const auto boss = [&](Role role) {
                Boss b = Phantom(role);
                b.name = name;
                b.animation = "BeamAttack_Charge_Loop";
                b.attacking = true;
                return b;
            };
            FakeGuest g;
            Table t;
        SisterCopyMidBeam(t, g, name, boss);
            t.SetEvent(true);  // (a revive: run 18 B:15573-15919, 2.7-3.4 s)
            t.Publish({boss(Role::owner)});
            std::string notes;
            for (const auto& n : t.TakeNotes()) notes += n + " | ";
            CHECK(notes.find("made ours inside our own event") != std::string::npos);
            CHECK(t.TakeLockClears().empty());
            Boss after = boss(Role::owner);
            after.animation = attack_after ? "BeamAttack_Charge_Loop" : "Fly_Loop";  // (its own AI's, in the event)
            after.attacking = attack_after;
            int brain_calls = 0;
            for (int i = 0; i < 180; ++i) brain_calls += OwnFrame(t, g, after);
            t.SetEvent(false);
            int planned_at = -1;
            int clears = 0;
            for (int i = 0; i < static_cast<int>(Table::kAfterEventSteps) + 30; ++i) {
                brain_calls += OwnFrame(t, g, after);
                const auto now = t.TakeLockClears();
                clears += static_cast<int>(now.size());
                for (const auto& n : t.TakeNotes()) {
                    if (n.find("made ours inside our short event (3 s), now over") != std::string::npos) {
                        CHECK(planned_at == -1);  // once
                        planned_at = i;
                    }
                }
            }
            CHECK(planned_at >= static_cast<int>(Table::kAfterEventSteps) - 1);
            CHECK(planned_at <= static_cast<int>(Table::kAfterEventSteps) + 1);
            CHECK(clears == (sister && !attack_after ? 1 : 0));
            CHECK(brain_calls == (attack_after ? 0 : 1));  // (an attack its own AI runs is never cut)
        }
    }
}

TEST_CASE("fix-boss-takeover-edges-0145: made ours inside a long event of ours (an intro): the note only, no plan") {
    const char* name = "Enemy_DungeonBoss_Kotake";
    const auto boss = [&](Role role) {
        Boss b = Phantom(role);
        b.name = name;
        b.animation = "BeamAttack_Charge_Loop";
        b.attacking = true;
        return b;
    };
    FakeGuest g;
    Table t;
        SisterCopyMidBeam(t, g, name, boss);
    t.SetEvent(true);
    t.Publish({boss(Role::owner)});
    Boss after = boss(Role::owner);
    after.animation = "Fly_Loop";
    after.attacking = false;
    int brain_calls = 0;
    for (int i = 0; i < 77 * 60; ++i) brain_calls += OwnFrame(t, g, after);
    t.SetEvent(false);
    std::string notes;
    (void)t.TakeNotes();
    int clears = 0;
    for (int i = 0; i < static_cast<int>(Table::kAfterEventSteps) + 30; ++i) {
        brain_calls += OwnFrame(t, g, after);
        clears += static_cast<int>(t.TakeLockClears().size());
        for (const auto& n : t.TakeNotes()) notes += n + " | ";
    }
    CAPTURE(notes);
    CHECK(notes.find("made ours inside our own event of 77 s: its own AI ran its fight there, no plan") !=
          std::string::npos);
    CHECK(notes.find("short event") == std::string::npos);
    CHECK(clears == 0);
    CHECK(brain_calls == 0);
}

TEST_CASE("fix-boss-takeover-edges-0145 (rca-enemy-watch-pairs 3.B): our King Dodongo walking is no stall, in place it is") {
    for (const bool walks : {true, false}) {
      for (const bool watch : {true, false}) {
        CAPTURE(walks);
        CAPTURE(watch);
        Table t;
        t.SetOn(true, true);
        t.SetTakeoverWatch(watch);  // (on: in place the idle watch frees him first, at 20 s)
        FakeGuest g;
        const std::int32_t brain = 12;
        g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
        const auto kd = [&](std::uint64_t i) {
            Boss b = Dodongo(Role::owner, "Walk_Loop", 24);
            b.own_attack = true;  // (his walk carries the Attack attribute)
            b.position = coop::protocol::Vec3{walks ? 0.05f * static_cast<float>(i) : 0.0f, 0.0f, 3.0f};
            return b;
        };
        t.Publish({kd(0)});
        CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
        std::optional<CoopPuppet::Call> c;
        for (std::uint64_t i = 1; i < Table::kStallSteps + 60 && !c; ++i) {
            CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(117, kNode), false, false));
            t.Publish({kd(i)});
            c = t.Step(g, false, 0, kMain);
        }
        CHECK(c.has_value() == !walks);
        CHECK(t.Totals().owner_stalls == (walks || watch ? 0u : 1u));
        std::string notes;
        for (const auto& n : t.TakeNotes()) notes += n + " | ";
        CAPTURE(notes);
        CHECK((notes.find("'Walk_Loop' (brain 12, action") != std::string::npos) == (!walks && !watch));
        CHECK((notes.find("with no hit, moved 0.0 m: stuck") != std::string::npos) == (!walks && !watch));
        CHECK((notes.find("idle: restarted") != std::string::npos) == (!walks && watch));
      }
    }
}

// build-enemy-copy-asleep-0145 (rca-enemy-watch-pairs-0145 plan A): a copy our game does not update (asleep, actor
// state 6, ~25 m or more from our Link) answers every ask busy. It is asked nothing while it sleeps; on its wake the
// owner's state now goes in once (never the moves the owner left meanwhile); the line is said once per kind.
namespace {
constexpr std::uint64_t kSleepPool = 0x6800000;
Boss SleepyCopy(bool awake) {
    Boss b = Gohma(Role::copy);
    b.awake = awake;
    b.actor_state = awake ? 4u : 6u;
    b.apart = awake ? 12.0f : 41.0f;
    return b;
}
struct Drove {
    std::vector<std::int32_t> verbs;  // the action verbs asked
    std::vector<std::string> plugs;   // their plug names ("": none)
    int brains = 0;                   // brain verbs set
    int calls = 0;
};
Drove Drive(Table& t, FakeGuest& g, std::uint64_t frames) {
    Drove d;
    for (std::uint64_t i = 0; i < frames; ++i) {
        auto c = t.Step(g, false, 0, kMain);
        for (int n = 0; c && n < 8; ++n) {
            ++d.calls;
            std::uint64_t result = 0;
            if (c->function == kMain + addr::kMalloc) {
                result = c->x[0] == addr::kPoolSize ? kSleepPool : kBlock;
            } else if (c->function == kMain + addr::kRequestActionVerb) {
                d.verbs.push_back(g.Get<std::int32_t>(kBlock + addr::kReqVerb));
                d.plugs.push_back(g.Get<std::uint8_t>(kBlock + addr::kReqHasPlug) == 1
                                      ? CString(g, g.Get<std::uint64_t>(kBlock + addr::kReqPlug))
                                      : std::string{});
                result = addr::kActionTaken;
            } else if (c->function == kMain + addr::kSetBrainVerb) {
                ++d.brains;
            }
            c = t.Step(g, true, result, kMain);
        }
    }
    return d;
}
struct SleepNotes {
    int asleep = 0;      // the asleep line
    int not_taken = 0;   // the give-up line
    int waits = 0;       // the update-wait line
    std::string asleep_text;
    int present = 0;     // build-enemy-copy-awake-p0c-0145: the present-but-not-updated line
    std::string present_text;
};
SleepNotes ReadSleepNotes(Table& t) {
    SleepNotes s;
    for (const std::string& n : t.TakeNotes()) {
        if (n.find(": asleep in our game (") != std::string::npos) {
            ++s.asleep;
            s.asleep_text = n;
        }
        s.not_taken += n.find("asked again 3 times, not taken") != std::string::npos ? 1 : 0;
        s.waits += n.find("waits for its game to update it") != std::string::npos ? 1 : 0;
        if (n.find(": present but not updated in our game (") != std::string::npos) {
            ++s.present;
            s.present_text = n;
        }
    }
    return s;
}
// The copy, awake: its node learnt, brain 2, the owner's 235 (seq 2) put in and taken; then asleep in our game.
void FallAsleep(Table& t, FakeGuest& g) {
    PutIn(t, g, 235, addr::kActionTaken);
    t.TakeNotes();
    t.Publish({SleepyCopy(false)});
}
// Its owner moves on meanwhile: A 40 ('Jump'), B 41 ('Hop'), C 42 ('Wander'), each by plug.
void OwnerMovesOn(Table& t, std::uint64_t frames_between, FakeGuest& g, Drove& d) {
    std::vector<BossChange> recent;
    BossVariants names;
    const std::pair<std::int32_t, const char*> moves[] = {{40, "Jump"}, {41, "Hop"}, {42, "Wander"}};
    std::uint32_t seq = 3;
    for (const auto& [verb, name] : moves) {
        BossAction a = *ActionFromRequest(GameRequest(verb, 0, false));
        a.changed = true;
        recent.push_back(BossChange{seq, a});
        names.recent.push_back(BossVariant{seq, name});
        t.Receive(kActor, BossBsa{seq, 2, a, recent}, names);
        const Drove part = Drive(t, g, frames_between);
        d.verbs.insert(d.verbs.end(), part.verbs.begin(), part.verbs.end());
        d.plugs.insert(d.plugs.end(), part.plugs.begin(), part.plugs.end());
        d.brains += part.brains;
        d.calls += part.calls;
        ++seq;
    }
}
}  // namespace

TEST_CASE("native boss: copy asleep: the owner's A, B, C are not asked while it sleeps") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    FallAsleep(t, g);
    Drove d;
    OwnerMovesOn(t, Table::kHealHoldSteps + 4 * Table::kHealSteps, g, d);
    CHECK(d.calls == 0);  // no call at all: no ask, no heal, no brain put
    CHECK(t.Totals().heal_asks == 0);
    CHECK(t.Totals().heal_given_up == 0);
    CHECK(t.Totals().asleep_skips >= 3);
    const SleepNotes s = ReadSleepNotes(t);
    CHECK(s.not_taken == 0);
    CHECK(s.waits == 0);
    CHECK(s.asleep == 1);
    CAPTURE(s.asleep_text);
    CHECK(s.asleep_text.find("Enemy_DungeonBoss_Gohma: asleep in our game (state 6, 41 m from our Link): its owner's "
                             "moves wait, its move now is asked when it wakes") != std::string::npos);
}

TEST_CASE("native boss: copy asleep: the line says why the game sleeps it (build-enemy-copy-awake p0a)") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    PutIn(t, g, 235, addr::kActionTaken);
    t.TakeNotes();
    Boss b = SleepyCopy(false);
    b.sleep.mask = 0x008;
    b.sleep.range_bits = 0x308;
    b.sleep.placement_flags = 0x40;
    b.sleep.group_object = true;
    t.Publish({b});
    (void)Drive(t, g, 4);
    const SleepNotes s = ReadSleepNotes(t);
    CHECK(s.asleep == 1);
    CAPTURE(s.asleep_text);
    CHECK(s.asleep_text.find("Enemy_DungeonBoss_Gohma: asleep in our game (state 6, sleep mask 0x008 (reasons 3), "
                             "range bits 0x308 (actor +0x4a8), placement flags 0x00000040 (+0x98), group object yes "
                             "([+0x3d8]+0x80), 41 m from our Link): its owner's moves wait") != std::string::npos);
    CHECK(s.present == 0);  // (build-enemy-copy-awake-p0c-0145: a copy in state 6 gets only this line)
}

// build-enemy-copy-awake-p0c-0145 (design-enemy-copy-awake-0145 phase 0c): a copy read PRESENT (state 4) whose slot
// never takes the owner's move (tester ip26: Enemy_Skulltula 'CeilingWait', 6 give-ups) gets, with its give-up line, a
// line of what our game reads of it, once per kind; a state not read (or an owner's entry) gets the give-up line only.
namespace {
SleepNotes GiveUpNotes(const Boss& b, Table::RequestsReader reader = nullptr) {
    Table t;
    t.SetOn(true, true);
    t.SetRequestsReader(reader);  // (build-enemy-copy-awake-p2-0145)
    FakeGuest g;
    SlotVerb(g, 40);
    PutIn(t, g, 235, addr::kActionSlotBusy);
    t.Publish({b});
    BusyPastRetries(t, g);
    for (std::uint64_t i = 0; i < Table::kHealHoldSteps + 10 * Table::kHealSteps; ++i) {
        if (t.Step(g, false, 0, kMain)) {
            CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
        }
    }
    CHECK(t.Totals().heal_given_up == 1);
    return ReadSleepNotes(t);
}
Boss PresentCopy() {
    Boss b = Gohma(Role::copy);
    b.awake = true;
    b.actor_state = 4u;
    b.apart = 14.2f;
    b.animation = "CeilingWait";
    b.sleep.word = 0x00010000;
    b.sleep.mask = 0;
    b.sleep.range_bits = 0x200;
    b.sleep.placement_flags = 0x40;
    b.sleep.group_object = false;
    b.sleep.lod_flags = 0x0116;  // (p2: [[+0x270]+0xb0]+0xc4: bits 1, 2 and 4, the two "far" tests)
    return b;
}
std::uint64_t g_requests_actor = 0;
std::string FakeRequests(CoopPuppet::Guest&, std::uint64_t actor) {
    g_requests_actor = actor;
    return "248e9a85:00000201 69eb5887:0002e040";
}
}  // namespace

TEST_CASE("native boss: build-enemy-copy-awake p0c: a present copy's give-up names what our game reads of it") {
    const SleepNotes s = GiveUpNotes(PresentCopy());
    CHECK(s.not_taken == 1);
    CHECK(s.asleep == 0);
    REQUIRE(s.present == 1);
    CAPTURE(s.present_text);
    CHECK(s.present_text ==
          "Enemy_DungeonBoss_Gohma: present but not updated in our game (state 4, word +0x30 0x00010000, sleep mask "
          "0x000 (no reason), range bits 0x200 (actor +0x4a8), placement flags 0x00000040 (+0x98), group object no "
          "([+0x3d8]+0x80), LOD flags 0x0116 ([+0x270]+0xb0 +0xc4), 14 m from our Link, animation 'CeilingWait'): its "
          "slot stays busy (said once per kind)");
}

// build-enemy-copy-awake-p2-0145: the present line reads the LOD flags from the component at table +0xb0 (ReadSleep)
// and the actor's request tree through the walk's reader, once, when it is said (none set: no requests part).
TEST_CASE("native boss: build-enemy-copy-awake p2: the present line names the LOD flags and the requests") {
    g_requests_actor = 0;
    const Boss b = PresentCopy();
    const SleepNotes s = GiveUpNotes(b, &FakeRequests);
    REQUIRE(s.present == 1);
    CAPTURE(s.present_text);
    CHECK(g_requests_actor == b.actor);
    CHECK(s.present_text.find("LOD flags 0x0116 ([+0x270]+0xb0 +0xc4), requests 248e9a85:00000201 69eb5887:0002e040, "
                              "14 m from our Link") != std::string::npos);
    CHECK(s.present_text.find("BSA flags") == std::string::npos);
}

TEST_CASE("native boss: build-enemy-copy-awake p0c: a give-up with no state read gets no present line") {
    Boss b = PresentCopy();
    b.actor_state = std::nullopt;  // (awake as before: CopyAwake)
    const SleepNotes s = GiveUpNotes(b);
    CHECK(s.not_taken == 1);
    CHECK(s.present == 0);
}

TEST_CASE("native boss: build-enemy-copy-awake p0c: the present line is said once per kind (a second give-up: none)") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    SlotVerb(g, 40);
    PutIn(t, g, 235, addr::kActionSlotBusy);
    t.Publish({PresentCopy()});
    // Every call the table makes is answered: a block for its malloc, busy for its asks (verb 40 holds slot 0).
    const auto drive = [&](std::uint64_t given_up) {
        bool answered = false;
        std::uint64_t result = 0;
        for (std::uint64_t i = 0; i < 50 * (Table::kHealHoldSteps + 10 * Table::kHealSteps) &&
                                  t.Totals().heal_given_up < given_up;
             ++i) {
            const auto c = t.Step(g, answered, result, kMain);
            answered = c.has_value();
            result = c && c->function == kMain + addr::kMalloc ? kBlock : addr::kActionSlotBusy;
        }
    };
    drive(1);
    REQUIRE(t.Totals().heal_given_up == 1);
    // The owner's next change of the same copy, never taken either: a second give-up, no second present line.
    const BossAction a = PlainAction(234, true);
    t.Receive(kActor, BossBsa{3, 3, a, {BossChange{3, a}}});
    drive(2);
    REQUIRE(t.Totals().heal_given_up == 2);
    const SleepNotes s = ReadSleepNotes(t);
    CHECK(s.not_taken == 2);
    CHECK(s.present == 1);
}

TEST_CASE("native boss: copy asleep: on its wake the owner's move now (C, 'Wander') is asked once, A and B never") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    FallAsleep(t, g);
    Drove asleep;
    OwnerMovesOn(t, 3, g, asleep);
    REQUIRE(asleep.calls == 0);
    t.Publish({SleepyCopy(true)});
    const Drove d = Drive(t, g, Table::kHealHoldSteps + 10 * Table::kHealSteps);
    REQUIRE(d.verbs.size() == 1);
    CHECK(d.verbs[0] == 42);
    CHECK(d.plugs[0] == "Wander");
    CHECK(d.brains == 0);  // (its brain verb is the owner's already)
    CHECK(t.Totals().wake_resyncs == 1);
    CHECK(t.Totals().heal_asks == 0);
    // Asleep again later: nothing asked, the line not said again (once per kind).
    t.TakeNotes();
    t.Publish({SleepyCopy(false)});
    CHECK(Drive(t, g, 10).calls == 0);
    CHECK(ReadSleepNotes(t).asleep == 0);
}

TEST_CASE("native boss: copy asleep: falls asleep in the middle of a heal: no give-up, no update-wait line") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    Row822(t, g);  // (the heal's first try made, answered busy; verb 40 holds slot 0)
    t.Publish({SleepyCopy(false)});
    CHECK(Drive(t, g, Table::kHealHoldSteps + 10 * Table::kHealSteps).calls == 0);
    CHECK(t.Totals().heal_given_up == 0);
    CHECK(t.Totals().heal_update_held == 0);
    const SleepNotes s = ReadSleepNotes(t);
    CHECK(s.not_taken == 0);
    CHECK(s.waits == 0);
    CHECK(s.asleep == 1);
    // Its wake: the owner's 235 (seq 4) asked at once, as the owner's state now.
    t.Publish({SleepyCopy(true)});
    SlotVerb(g, 0);
    const Drove d = Drive(t, g, 2);
    REQUIRE(d.verbs.size() == 1);
    CHECK(d.verbs[0] == 235);
}

TEST_CASE("native boss: copy asleep: a taken move is not asked again on wake, also when it flips at the range edge") {
    // review-0144-hl: the owner's 235 was put in and taken before it slept and the owner is still in it: each wake
    // resyncs once (its brain verb is the owner's already) and asks nothing (no restart of the running move).
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    FallAsleep(t, g);
    int calls = 0;
    for (int flip = 0; flip < 20; ++flip) {
        t.Publish({SleepyCopy(flip % 2 == 1)});
        calls += Drive(t, g, 3).calls;
    }
    t.Publish({SleepyCopy(true)});
    calls += Drive(t, g, Table::kHealHoldSteps + 4 * Table::kHealSteps).calls;
    CHECK(calls == 0);
    CHECK(t.Totals().wake_resyncs == 10);
    CHECK(t.Totals().heal_asks == 0);
    CHECK(ReadSleepNotes(t).asleep == 1);
}

TEST_CASE("native boss: copy asleep: a Guay-shaped named run (verb 1 'Circle') is not counted as a same-verb hold") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    SlotVerb(g, 1);
    t.Publish({Gohma(Role::copy)});
    CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(12, kNode), true, false));  // its node
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    BossAction a = *ActionFromRequest(GameRequest(1, 0, false));
    a.changed = true;
    t.Receive(kActor, BossBsa{2, 2, a, {BossChange{2, a}}}, BossVariants{{{2, "Circle"}}});
    REQUIRE(t.Step(g, false, 0, kMain));  // the block
    auto c = t.Step(g, true, kBlock, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
    BusyPastRetries(t, g);
    t.Publish({SleepyCopy(false)});
    CHECK(Drive(t, g, Table::kHealHoldSteps + 10 * Table::kHealSteps).calls == 0);
    CHECK(t.Totals().heal_held_same_verb == 0);
    CHECK(t.Totals().heal_held == 0);
    CHECK(t.Totals().heal_given_up == 0);
    CHECK(ReadSleepNotes(t).not_taken == 0);
}

TEST_CASE("native boss: copy asleep: a new session (Reset) says the asleep line again") {
    Table t;
    t.SetOn(true, true);
    for (int session = 0; session < 2; ++session) {
        FakeGuest g;
        FallAsleep(t, g);
        CHECK(Drive(t, g, 10).calls == 0);
        CHECK(ReadSleepNotes(t).asleep == 1);
        t.Reset();
        t.SetOn(true, true);
    }
}

TEST_CASE("native boss: copy asleep: an owner entry read as asleep runs as today, solo has nothing") {
    const auto run = [](bool awake) {
        Table t;
        t.SetOn(true, true);
        FakeGuest g;
        Boss b = Gohma(Role::owner);
        b.awake = awake;  // (the feeder reads copies only; an owner's is never consulted)
        b.actor_state = awake ? 4u : 6u;
        b.apart = 41.0f;
        t.Publish({b});
        CHECK_FALSE(t.OnBrainVerb(kBsa, 3, false, false));
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(9, kNode), true, false));
        const std::int32_t brain = 3;
        g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
        const Drove d = Drive(t, g, 50);
        const auto s = t.OwnerState(kActor);
        REQUIRE(s);
        std::string notes;
        for (const std::string& n : t.TakeNotes()) {
            notes += n + "|";
        }
        return std::tuple{s->seq, s->brain_verb, s->action ? s->action->verb : -1, d.calls, notes,
                          t.Totals().asleep_skips, t.Totals().wake_resyncs};
    };
    const auto awake = run(true);
    const auto asleep = run(false);
    CHECK(awake == asleep);
    CHECK(std::get<5>(asleep) == 0u);
    CHECK(std::get<4>(asleep).find("asleep in our game") == std::string::npos);
    CHECK(std::get<4>(awake).find("present but not updated") == std::string::npos);  // (p0c: an owner's: none)
    Table solo;
    solo.SetOn(true, true);
    FakeGuest g;
    solo.Publish({});
    CHECK(Drive(solo, g, 50).calls == 0);
    CHECK(solo.TakeNotes().empty());
}


// fix-twinrova-hostquit-koume-hangs-0144 (rca-twinrova-hostquit-koume-hangs-0144, logs keep-ip33-twinrova).
namespace {

struct HangFrame {
    std::vector<std::uint64_t> functions;
    std::vector<std::int32_t> put_verbs;  // (the verb each action request wrote)
    std::vector<std::uint64_t> clears;
    std::vector<Table::StartPlay> plays;
    std::vector<std::string> notes;
};

HangFrame HangStep(Table& t, FakeGuest& g, const Boss& b) {
    HangFrame f;
    t.Publish({b});
    f.clears = t.TakeLockClears();
    f.plays = t.TakeStartPlays();
    for (auto c = t.Step(g, false, 0, kMain); c;) {
        f.functions.push_back(c->function);
        const bool brain = c->function == kMain + addr::kSetBrainVerb;
        if (!brain) {
            std::int32_t verb = 0;
            g.Read(kBlock + addr::kReqVerb, &verb, 4);
            f.put_verbs.push_back(verb);
        }
        c = t.Step(g, true, brain ? 0 : addr::kActionTaken, kMain);
        REQUIRE(f.functions.size() < 4);
    }
    f.notes = t.TakeNotes();
    return f;
}

// hostquit-game-out-B.txt:15795-15801: Koume's copy in 'BeamAttack_Charge_Loop', verb 121 put in, attacking on; made
// ours, her attack ends, her own AI asks verb 4 (Fly, changed 1 by plug) in the take-over frame.
HangFrame KoumeMadeOursFlying(Table& t, FakeGuest& g) {
    SistersMidBeamCopies(t, g, {{"Enemy_DungeonBoss_Koume", kActor, kBsa}});
    HangFrame f = HangStep(t, g, SisterAt(Role::owner, "BeamAttack_Charge_Loop", true, 15.0f));
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(4, kNode), true, false));
    return f;
}

}  // namespace

TEST_CASE("fix-twinrova-hostquit-koume-hangs-0144: made ours mid-beam, her own AI flying: verb 40 goes in first (B:15795)") {
    FakeGuest g;
    Table t;
    const HangFrame takeover = KoumeMadeOursFlying(t, g);
    CHECK(HasNote(takeover.notes, "Enemy_DungeonBoss_Koume: made ours mid-attack (verb 121): her attack was her old "
                                  "manager's order, its after-attack verb 40 goes in first, then its AI chooses again"));
    CHECK(takeover.functions.empty());
    CHECK(takeover.clears == std::vector<std::uint64_t>{kActor});
    // (frame, call): what each frame after the take-over called, the animation left copied (B:15813 on).
    std::vector<std::pair<int, std::int32_t>> calls;  // (verb put in; -1: the brain call)
    for (int frame = 1; frame < 12; ++frame) {
        const HangFrame f = HangStep(t, g, SisterAt(Role::owner, "BeamAttack_Charge_Loop", false, 15.0f));
        std::size_t put = 0;
        for (const std::uint64_t fn : f.functions) {
            calls.emplace_back(frame, fn == kMain + addr::kSetBrainVerb ? -1 : f.put_verbs.at(put++));
        }
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(4, kNode), false, false));
    }
    CAPTURE(calls);
    REQUIRE(calls.size() == 3);
    // Her after-attack verb in two frames (kAfterAttackSteps), then her re-choice (her lock clear's wait is over).
    CHECK(calls[0].second == Table::kSisterAfterAttackVerb);
    CHECK(calls[1].second == Table::kSisterAfterAttackVerb);
    CHECK(calls[1].first == calls[0].first + 1);
    CHECK(calls[2].second == -1);
    CHECK(calls[2].first == calls[1].first + 1);
    CHECK(calls[2].first >= static_cast<int>(Table::kUnlockWaitSteps));
    CHECK(t.Totals().after_attack_puts == 2);
    CHECK(t.Totals().owner_restarted == 0);
}

TEST_CASE("fix-twinrova-hostquit-koume-hangs-0144: her animation leaves the copied move: the put ends, re-choice next") {
    FakeGuest g;
    Table t;
    KoumeMadeOursFlying(t, g);
    std::vector<std::pair<int, std::int32_t>> calls;
    for (int frame = 1; frame < 8; ++frame) {
        // ('Wait' after the first put, as B:17752: the game took verb 40)
        const bool waited = !calls.empty();
        const HangFrame f = HangStep(t, g, SisterAt(Role::owner, waited ? "Wait" : "BeamAttack_Charge_Loop", false, 15.0f));
        std::size_t put = 0;
        for (const std::uint64_t fn : f.functions) {
            calls.emplace_back(frame, fn == kMain + addr::kSetBrainVerb ? -1 : f.put_verbs.at(put++));
        }
    }
    CAPTURE(calls);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].second == Table::kSisterAfterAttackVerb);
    CHECK(calls[1] == std::pair<int, std::int32_t>{calls[0].first + 1, -1});
    CHECK(t.Totals().after_attack_puts == 1);
}

TEST_CASE("fix-twinrova-hostquit-koume-hangs-0144: the copied move never changes: verb 40 each round, then one start play") {
    FakeGuest g;
    Table t;
    KoumeMadeOursFlying(t, g);
    std::vector<int> brain_at, put_at, play_at;
    std::vector<std::string> notes;
    auto run = [&](int from, int to) {
        for (int frame = from; frame < to; ++frame) {
            const HangFrame f = HangStep(t, g, SisterAt(Role::owner, "BeamAttack_Charge_Loop", false, 15.0f + frame * 0.05f));
            for (const std::uint64_t fn : f.functions) {
                (fn == kMain + addr::kSetBrainVerb ? brain_at : put_at).push_back(frame);
            }
            for (const std::int32_t v : f.put_verbs) {
                CHECK(v == Table::kSisterAfterAttackVerb);
            }
            for (const auto& p : f.plays) {
                CHECK(p.actor == kActor);
                CHECK(p.command == "Fly_Start");
                play_at.push_back(frame);
            }
            notes.insert(notes.end(), f.notes.begin(), f.notes.end());
            CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(4, kNode), false, false));
        }
    };
    run(1, 600);
    CAPTURE(brain_at);
    CAPTURE(put_at);
    CAPTURE(play_at);
    // The take-over's re-choice and 2 restarts, each after its two verb-40 puts; then exactly one start play.
    REQUIRE(brain_at.size() == 3);
    REQUIRE(put_at.size() == 6);
    for (std::size_t i = 0; i < brain_at.size(); ++i) {
        CHECK(put_at[2 * i] + 1 == put_at[2 * i + 1]);
        CHECK(put_at[2 * i + 1] + 1 == brain_at[i]);
    }
    CHECK(t.Totals().takeover_stuck == 2);
    REQUIRE(play_at.size() == 1);
    CHECK(play_at[0] - brain_at[2] == static_cast<int>(Table::kTakeoverStillSteps));
    CHECK(t.Totals().takeover_start_plays == 1);
    CHECK(HasNote(notes, "lock cleared, its after-attack verb 40 goes in first, its AI chooses again (2 of 2)"));
    CHECK(HasNote(notes, "Enemy_DungeonBoss_Koume: take-over stuck: its copied move ended by its start play (after 2 re-choices)"));
    // One more round: a re-choice (verb 40 first) and one more start play, then the watch ends with a line.
    run(600, 1400);
    CHECK(t.Totals().takeover_stuck == 3);
    REQUIRE(brain_at.size() == 4);
    CHECK(put_at.size() == 8);
    REQUIRE(play_at.size() == 2);
    CHECK(play_at[1] - brain_at[3] == static_cast<int>(Table::kTakeoverStillSteps));
    CHECK(HasNote(notes, "Enemy_DungeonBoss_Koume: take-over stuck: 'BeamAttack_Charge_Loop' still held after 2 "
                         "re-choices and 2 start plays: the take-over watch ends (the sisters' net is next)"));
}

TEST_CASE("fix-twinrova-hostquit-koume-hangs-0144: her own AI asks her beam at the take-over: nothing put, never cut (A:25254)") {
    FakeGuest g;
    Table t;
    SistersMidBeamCopies(t, g, {{"Enemy_DungeonBoss_Koume", kActor, kBsa}});
    HangFrame takeover = HangStep(t, g, SisterAt(Role::owner, "BeamAttack_Charge_Loop", true, 15.0f));
    CHECK(takeover.functions.empty());
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(121, kNode), false, false));  // (A:25254: changed 0)
    std::vector<std::string> notes;
    std::size_t puts = 0;
    std::size_t plays = 0;
    for (int frame = 1; frame < 700; ++frame) {
        // A:25260 'BeamAttack_Start' (ours), her own beam; then her Fly after her re-choice (A:25271).
        const HangFrame f = HangStep(t, g, SisterAt(Role::owner, frame < 40 ? "BeamAttack_Start" : "Fly_Start", frame < 40, 15.0f + frame * 0.05f));
        puts += f.put_verbs.size();
        plays += f.plays.size();
        notes.insert(notes.end(), f.notes.begin(), f.notes.end());
    }
    CHECK(puts == 0);
    CHECK(plays == 0);
    CHECK(HasNote(notes, "Enemy_DungeonBoss_Koume: her own AI asks her attack itself (verb 121): nothing put in first"));
    CHECK_FALSE(HasNote(notes, "take-over stuck"));
    CHECK(t.Totals().after_attack_puts == 0);
    CHECK(t.Totals().takeover_start_plays == 0);
}


// fix-twinrova-takeover-wait-idle-0144 R3 (rca-twinrova-takeover-wait-idle-0144, keep-ip36-twinrova).
namespace {

// A:12573-12583: a sister's copy after her beam: the owner's after-attack verb 40 put in, 'Wait', no attack; her
// copy's own AI asked `own` (a copy's: skipped).
void SisterCopyAfterBeam(Table& t, FakeGuest& g, std::int32_t own, const char* name) {
    auto after = ActionFromRequest(GameRequest(Table::kSisterAfterAttackVerb, 0));
    REQUIRE(after);
    after->flags = 0;
    t.SetOn(true, true);
    t.SetTurns(true);
    t.Publish({SisterAt(Role::copy, "Wait", false, 15.0f, name)});
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    (void)t.OnActionVerb(kBsa, GameRequest(own, kNode), true, false);
    t.Receive(kActor, BossBsa{3, 6, after, {}});
    REQUIRE(t.Step(g, false, 0, kMain));
    if (t.Step(g, true, kBlock, kMain)) {
        CHECK_FALSE(t.Step(g, true, 0, kMain));
    }
    g.bytes.erase(kBlock + addr::kReqVerb);
    (void)t.TakeNotes();
}

struct WaitRun {
    std::vector<int> brain_at, put_at, play_at;
    std::vector<std::string> notes;
};

// Frames [from, to) of her as ours in `anim` (`anim_after` from frame `change` on), her own AI asking `ask` each
// frame (changed at `from` only; none when < 0).
void WaitFrames(Table& t, FakeGuest& g, WaitRun& r, int from, int to, std::int32_t ask, const char* name,
                const char* anim = "Wait", int change = 1 << 30, const char* anim_after = "Fly_Start") {
    for (int frame = from; frame < to; ++frame) {
        const HangFrame f = HangStep(t, g, SisterAt(Role::owner, frame >= change ? anim_after : anim, false, 15.0f, name));
        std::size_t put = 0;
        for (const std::uint64_t fn : f.functions) {
            if (fn == kMain + addr::kSetBrainVerb) {
                r.brain_at.push_back(frame);
            } else {
                CHECK(f.put_verbs.at(put++) == Table::kSisterAfterAttackVerb);
                r.put_at.push_back(frame);
            }
        }
        for (const auto& p : f.plays) {
            CHECK(p.command == "Fly_Start");
            r.play_at.push_back(frame);
        }
        r.notes.insert(r.notes.end(), f.notes.begin(), f.notes.end());
        if (ask >= 0) {
            (void)t.OnActionVerb(kBsa, GameRequest(ask, kNode), frame == from, false);
        }
    }
}

}  // namespace

TEST_CASE("fix-twinrova-takeover-wait-idle-0144 R3: made ours in 'Wait' after her beam, her AI flies, her body never moves") {
    for (const std::int32_t copy_own : {Table::kSisterFlyVerb, Table::kSisterAfterAttackVerb}) {
        for (const char* name : {"Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Kotake"}) {
            CAPTURE(copy_own);
            CAPTURE(name);
            FakeGuest g;
            Table t;
            SisterCopyAfterBeam(t, g, copy_own, name);
            WaitRun r;
            WaitFrames(t, g, r, 0, 600, Table::kSisterFlyVerb, name);
            CAPTURE(r.brain_at);
            CAPTURE(r.put_at);
            CAPTURE(r.play_at);
            CAPTURE(r.notes);
            // Made ours (row 325 from A:12585; 'between moves' when her copy's own AI asked verb 40, B:12909).
            CHECK((HasNote(r.notes, "made ours mid-move (verb 40, no attack)") ||
                   HasNote(r.notes, "made ours between moves (verb 40, no attack)")));
            // Two F1 rounds, each two verb-40 puts then the brain call, kTakeoverStillSteps after the last call;
            // then F2's start play at the cap, as for a mid-attack take-over.
            REQUIRE(r.put_at.size() == 4);
            REQUIRE(r.brain_at.size() >= 2);
            const std::size_t first = r.brain_at.size() - 2;  // (row 325's own re-choice before them, if any)
            for (std::size_t i = 0; i < 2; ++i) {
                CHECK(r.put_at[2 * i] + 1 == r.put_at[2 * i + 1]);
                CHECK(r.put_at[2 * i + 1] + 1 == r.brain_at[first + i]);
            }
            CHECK(r.put_at[0] >= static_cast<int>(Table::kTakeoverStillSteps));
            CHECK(HasNote(r.notes, std::string(name) + ": made ours 3 s ago and still in 'Wait' while its AI flies: "
                                   "its after-attack verb 40 goes in first, its AI chooses again (1 of 2)"));
            CHECK(HasNote(r.notes, "while its AI flies: its after-attack verb 40 goes in first, its AI chooses again (2 of 2)"));
            REQUIRE(r.play_at.size() == 1);
            CHECK(r.play_at[0] - r.brain_at.back() == static_cast<int>(Table::kTakeoverStillSteps));
            CHECK(t.Totals().after_attack_puts == 4);
            CHECK(t.Totals().takeover_start_plays == 1);
        }
    }
}

TEST_CASE("fix-twinrova-takeover-wait-idle-0144 R3: unchanged: she leaves 'Wait', no Fly ask, a non-sister, her own beam") {
    const auto run = [](const char* name, std::int32_t ask, int change, const char* anim_after = "Fly_Start") {
        FakeGuest g;
        Table t;
        SisterCopyAfterBeam(t, g, Table::kSisterFlyVerb, name);
        WaitRun r;
        WaitFrames(t, g, r, 0, 600, ask, name, "Wait", change, anim_after);
        CAPTURE(r.notes);
        CHECK_FALSE(HasNote(r.notes, "while its AI flies"));
        return r;
    };
    // Her Fly starts within 180 frames: no round, no verb 40.
    CHECK(run("Enemy_DungeonBoss_Koume", Table::kSisterFlyVerb, 170).put_at.empty());
    // Her own AI never asks Fly (a wait of her cycle): no round.
    CHECK(run("Enemy_DungeonBoss_Koume", 104, 1 << 30).put_at.empty());
    // Her own AI asks her beam itself (the pass path, A:25254): nothing put in.
    CHECK(run("Enemy_DungeonBoss_Koume", 121, 100, "BeamAttack_Start").put_at.empty());
    // Not a sister: no watch, no verb 40 (row 325 as before).
    CHECK(run("Enemy_DungeonBoss_Twinrova", Table::kSisterFlyVerb, 1 << 30).put_at.empty());
}

TEST_CASE("fix-twinrova-takeover-wait-idle-0144 R3: the sisters' net: her 'choose again' in that state is the F1 form") {
    for (const bool stuck : {true, false}) {
        CAPTURE(stuck);
        FakeGuest g;
        Table t;
        SisterCopyAfterBeam(t, g, Table::kSisterFlyVerb, "Enemy_DungeonBoss_Koume");
        WaitRun r;
        WaitFrames(t, g, r, 0, 20, Table::kSisterFlyVerb, "Enemy_DungeonBoss_Koume", "Wait", stuck ? 1 << 30 : 10);
        const std::size_t puts = r.put_at.size();
        REQUIRE(t.ChooseAgain(kActor));
        WaitFrames(t, g, r, 20, 30, Table::kSisterFlyVerb, "Enemy_DungeonBoss_Koume", stuck ? "Wait" : "Fly_Start");
        CAPTURE(r.notes);
        CHECK(r.put_at.size() - puts == (stuck ? 2u : 0u));
        CHECK(HasNote(r.notes, "while its AI flies: its after-attack verb 40 goes in first, its AI chooses again (the "
                               "sisters' net)") == stuck);
    }
}

TEST_CASE("review-0144-jt R3: made ours while she flies (her Fly move's own animation, A:12330): no watch, no verb 40") {
    for (const char* anim : {"Fly", "Fly_OneTime", "Move_Attack_Charge", "Fly_Start"}) {
        for (const std::int32_t copy_own : {Table::kSisterFlyVerb, Table::kSisterAfterAttackVerb}) {
            CAPTURE(anim);
            CAPTURE(copy_own);
            FakeGuest g;
            Table t;
            SisterCopyAfterBeam(t, g, copy_own, "Enemy_DungeonBoss_Kotake");
            WaitRun r;
            WaitFrames(t, g, r, 0, 900, Table::kSisterFlyVerb, "Enemy_DungeonBoss_Kotake", anim);
            CAPTURE(r.notes);
            CHECK(HasNote(r.notes, "made ours"));
            CHECK_FALSE(HasNote(r.notes, "while its AI flies"));
            CHECK(r.put_at.empty());
            CHECK(r.play_at.empty());
            CHECK(t.Totals().after_attack_puts == 0);
            CHECK(t.Totals().takeover_start_plays == 0);
        }
    }
}

// fix-enemy-verb233-cause-0153 phase 1: verb 233 (ModelOnlyLOD) is each game's own far-distance move, asked by the
// actor's pre-calc with node 0 for what that game's Link sees: an owner's is not sent, a copy's own runs, an older
// owner's is not put in, and a copy whose slot ran its own gets the owner's move again, once.
namespace {
constexpr std::int32_t kLod = addr::kVerbModelOnlyLod;
bool GameAsksLod(Table& t) { return t.OnActionVerb(kBsa, PlainAsk(kLod, addr::kNoNode), true, false); }
int LodNotes(const std::vector<std::string>& notes) {
    int n = 0;
    for (const std::string& s : notes) {
        n += s.find(": its far-distance move (ModelOnlyLOD, verb 233) is each game's own: not synced") !=
                     std::string::npos
                 ? 1
                 : 0;
    }
    return n;
}
}  // namespace

TEST_CASE("native boss: fix-enemy-verb233-cause: an owner's far-distance move is not recorded or sent") {
    Table t;
    t.SetOn(true, true);
    t.Publish({Gohma(Role::owner)});
    CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(40, kNode), true, false));
    const auto before = t.OwnerState(kActor);
    REQUIRE(before);
    t.TakeNotes();
    CHECK_FALSE(GameAsksLod(t));  // (the game runs it)
    const auto after = t.OwnerState(kActor);
    REQUIRE(after);
    CHECK(after->seq == before->seq);
    REQUIRE(after->action);
    CHECK(after->action->verb == 40);
    CHECK(after->recent.size() == before->recent.size());
    CHECK(t.Totals().owner_action == 1);
    CHECK(t.Totals().lod_asks_ours == 1);
    const auto notes = t.TakeNotes();
    CHECK(LodNotes(notes) == 1);
    for (const std::string& n : notes) {
        CHECK(n.find("ours asks slot 0 verb 233") == std::string::npos);
    }
}

TEST_CASE("native boss: fix-enemy-verb233-cause: a copy's own far-distance move reaches the game, nothing kept") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    PutIn(t, g, 40, addr::kActionTaken);
    SlotVerb(g, 40);
    const std::uint64_t skipped = t.Totals().copy_skipped;
    (void)t.TakeOwnFinds();
    CHECK_FALSE(GameAsksLod(t));
    CHECK(t.Totals().copy_skipped == skipped);
    CHECK(t.Totals().lod_asks_copy == 1);
    CHECK(t.TakeOwnFinds().empty());
    // Our event right after: nothing of it is made late.
    t.SetEvent(true);
    CHECK(FramesToAsk(t, g, 5) == 0);
}

TEST_CASE("native boss: fix-enemy-verb233-cause: an older owner's far-distance move is never put in, healed or given up") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    PutIn(t, g, 40, addr::kActionTaken);
    SlotVerb(g, 40);
    const BossAction wait = PlainAction(40, true);
    const BossAction lod = PlainAction(kLod, true);
    t.Receive(kActor, BossBsa{3, 2, lod, {BossChange{2, wait}, BossChange{3, lod}}});
    CHECK(FramesToAsk(t, g, 300 + Table::kHealHoldSteps) == 0);
    // Its next sample holds a later brain change only: the far one is still its action, older than its changes.
    t.Receive(kActor, BossBsa{4, 2, lod, {BossChange{4, BossBrain{2, true}}}});
    (void)Drive(t, g, 1);  // (the same brain verb, a change: set)
    CHECK(Drive(t, g, 300 + Table::kHealHoldSteps).verbs.empty());
    CHECK(t.Totals().lod_moves_dropped == 1);
    CHECK(t.Totals().heal_asks == 0);
    CHECK(t.Totals().heal_given_up == 0);
    for (const std::string& n : t.TakeNotes()) {
        CHECK(n.find("asked again 3 times") == std::string::npos);
    }
    // Its real move after it goes in as before.
    const BossAction next = PlainAction(96, true);
    t.Receive(kActor, BossBsa{5, 2, next, {BossChange{5, next}}});
    const Drove d = Drive(t, g, 3);
    REQUIRE(d.verbs.size() == 1);
    CHECK(d.verbs[0] == 96);
}

TEST_CASE("native boss: fix-enemy-verb233-cause: a first state in the far-distance move puts the owner's last real one") {
    const auto first = [](const BossBsa& state, const std::optional<BossVariants>& names) {
        Table t;
        t.SetOn(true, true);
        FakeGuest g;
        t.Publish({Gohma(Role::copy)});
        CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(12, kNode), true, false));  // its node
        const std::int32_t brain = 2;
        g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
        t.Receive(kActor, state, names);
        CHECK(t.Totals().lod_moves_dropped == 1);
        return Drive(t, g, 5);
    };
    BossAction jump = *ActionFromRequest(GameRequest(41, 0, false));  // (by plug)
    jump.changed = true;
    const BossAction lod = PlainAction(kLod, true);
    const Drove with = first(BossBsa{3, 2, lod, {BossChange{2, jump}, BossChange{3, lod}}},
                             BossVariants{{{2, "Jump"}, {3, ""}}});
    REQUIRE(with.verbs.size() == 1);
    CHECK(with.verbs[0] == 41);
    CHECK(with.plugs[0] == "Jump");
    CHECK(first(BossBsa{3, 2, lod, {BossChange{3, lod}}}, std::nullopt).verbs.empty());  // (none known: none asked)
}

TEST_CASE("native boss: fix-enemy-verb233-cause: a resync in the far-distance move keeps the move put in, with its variation") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    PutInNamed(t, g, 41, addr::kActionTaken);
    const BossAction lod = PlainAction(kLod, true);
    // More changes missed than a sample holds, its last action older than them: a resync.
    t.Receive(kActor, BossBsa{20, 2, lod, {BossChange{20, BossBrain{2, true}}}}, BossVariants{{{12, ""}}});
    CHECK(t.Totals().resyncs == 1);
    CHECK(Drive(t, g, 4 * Table::kHealSteps).verbs.empty());
    CHECK(t.Totals().moves_kept == 1);
}

TEST_CASE("native boss: fix-enemy-verb233-cause: the owner's move goes in again once its game's far-distance one ran") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    SlotVerb(g, 40);
    PutIn(t, g, 40, addr::kActionTaken);
    RecordTook(g, false);
    for (int far = 1; far <= 3; ++far) {
        CHECK_FALSE(GameAsksLod(t));
        RecordTook(g, true);  // its request waits for the BSA's next update; the slot still says 40
        CHECK(FramesToAsk(t, g, Table::kHealHoldSteps + 10 * Table::kHealSteps) == 0);
        RecordTook(g, false);
        SlotVerb(g, kLod);  // our game runs it again: the update applied the far-distance move
        const Drove d = Drive(t, g, 3);
        REQUIRE(d.verbs.size() == 1);
        CHECK(d.verbs[0] == 40);
        SlotVerb(g, 40);
        CHECK(Drive(t, g, 10 * Table::kHealSteps).calls == 0);
        CHECK(t.Totals().wake_lod_asks == static_cast<std::uint64_t>(far));
    }
    CHECK(t.Totals().heal_given_up == 0);
    CHECK(LodNotes(t.TakeNotes()) == 1);  // (said once per kind)
}

TEST_CASE("native boss: fix-enemy-verb233-cause: no owner's move to put over it: its AI's own next ask runs, then none") {
    // (review: a copy walked up to with nothing to ask again stayed in the far stand-in, its AI's asks all answered)
    BossAction sub = PlainAction(7, true);
    sub.slot = 1;
    for (const bool other_slot : {false, true}) {
        CAPTURE(other_slot);
        Table t;
        t.SetOn(true, true);
        FakeGuest g;
        t.Publish({Gohma(Role::copy)});
        CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(12, kNode), true, false));  // its node
        const std::int32_t brain = 2;
        g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
        SlotVerb(g, 40);
        RecordTook(g, false);
        if (other_slot) {
            t.Receive(kActor, BossBsa{3, 2, sub, {BossChange{3, sub}}});
        } else {
            t.Receive(kActor, BossBsa{0, 2, std::nullopt, {}});  // (the owner's state now, no change of its yet)
        }
        Drive(t, g, 5);
        CHECK(t.OnActionVerb(kBsa, PlainAsk(40, kNode), false, false));  // (held as any copy's)
        CHECK_FALSE(GameAsksLod(t));
        RecordTook(g, true);
        Drive(t, g, 100);
        RecordTook(g, false);
        SlotVerb(g, kLod);
        Drive(t, g, 5);
        CHECK(t.Totals().wake_lod_asks == 0);
        CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(40, kNode), false, false));  // the game runs it
        SlotVerb(g, 40);
        Drive(t, g, 1);
        CHECK(t.OnActionVerb(kBsa, PlainAsk(40, kNode), false, false));  // held again
    }
}

TEST_CASE("native boss: fix-enemy-verb233-cause: ours in the far-distance move given to another player: not left in it") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    const std::int32_t brain = 2;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    t.Publish({Gohma(Role::owner)});
    CHECK_FALSE(GameAsksLod(t));
    RecordTook(g, false);
    SlotVerb(g, kLod);
    t.Publish({Gohma(Role::copy)});
    t.Receive(kActor, BossBsa{5, 2, std::nullopt, {}});
    Drive(t, g, 5);
    CHECK_FALSE(t.OnActionVerb(kBsa, PlainAsk(40, kNode), false, false));  // the game runs it
    SlotVerb(g, 40);
    Drive(t, g, 1);
    CHECK(t.OnActionVerb(kBsa, PlainAsk(40, kNode), false, false));
}

TEST_CASE("native boss: fix-enemy-verb233-cause: another move in its slot after the far-distance one: not asked again") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    PutIn(t, g, 40, addr::kActionTaken);
    RecordTook(g, true);
    CHECK_FALSE(GameAsksLod(t));
    RecordTook(g, false);
    SlotVerb(g, 40);
    CHECK(FramesToAsk(t, g, 10 * Table::kHealSteps) == 0);
    SlotVerb(g, kLod);  // (no ask of our game before it: judged once per ask)
    CHECK(FramesToAsk(t, g, 10 * Table::kHealSteps) == 0);
    CHECK(t.Totals().wake_lod_asks == 0);
}

TEST_CASE("native boss: fix-enemy-verb233-cause: a hold is not let go by the game's far-distance ask") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    Row822(t, g);
    RecordTook(g, true);
    CHECK(FramesToAsk(t, g, 5) == 0);
    CHECK_FALSE(GameAsksLod(t));
    CHECK(FramesToAsk(t, g, Table::kHealHoldSteps + 10 * Table::kHealSteps) == 0);
    CHECK(t.Totals().heal_given_up == 0);
}

TEST_CASE("native boss: fix-enemy-verb233-cause: the line is said once for two enemies of one kind, again after Reset") {
    Table t;
    for (int session = 0; session < 2; ++session) {
        t.SetOn(true, true);
        Boss a = Gohma(Role::owner);
        Boss b = Gohma(Role::copy);
        b.actor = kActor + 0x10000;
        b.bsa = kBsa + 0x10000;
        t.Publish({a, b});
        t.TakeNotes();
        CHECK_FALSE(GameAsksLod(t));
        CHECK_FALSE(t.OnActionVerb(b.bsa, PlainAsk(kLod, addr::kNoNode), true, false));
        CHECK(LodNotes(t.TakeNotes()) == 1);
        t.Reset();
    }
}

// fix-enemy-verb233-cause-0153 phase 2: a copy PRESENT (state 4) that our game shows as a far model (its request mask
// skips its calc or gates its BSA update) is asked nothing, as one asleep, and gets the owner's state now once it runs.
namespace {
constexpr std::uint32_t kFarMask = 0x2e241;  // (the tester's Enemy_Skulltula: the calc skip 0x201 | the level's 0x2e040)
Boss MaskedCopy(std::optional<std::uint32_t> mask) {
    Boss b = Gohma(Role::copy);
    b.actor_state = 4u;
    b.apart = 21.0f;
    b.sleep.request_mask = mask;
    b.awake = CopyAwake(b.actor_state, b.sleep.request_mask);  // (as the feeder)
    return b;
}
}  // namespace

TEST_CASE("native boss: fix-enemy-verb233-cause p2: CopyAwake by the state and the request mask") {
    CHECK(CopyAwake(4u, 0u));
    CHECK(CopyAwake(4u, std::nullopt));  // (not read: by the state alone)
    CHECK(CopyAwake(std::nullopt, std::nullopt));
    CHECK(CopyAwake(4u, 0x28000u));  // (the animation and level tiers: it is updated)
    CHECK_FALSE(CopyAwake(4u, kFarMask));
    CHECK_FALSE(CopyAwake(4u, 0x1u));
    CHECK_FALSE(CopyAwake(4u, 0x2e040u));  // (the level's gate alone)
    CHECK_FALSE(CopyAwake(6u, 0u));
    CHECK_FALSE(CopyAwake(6u, std::nullopt));
    // A boss: the calc skip only (a gate alone may be a pause; its changes wait in order).
    CHECK_FALSE(CopyAwake(4u, kFarMask, true));
    CHECK(CopyAwake(4u, 0x2e040u, true));
    CHECK_FALSE(CopyAwake(6u, 0u, true));
}

TEST_CASE("native boss: fix-enemy-verb233-cause p2: ReadSleep reads the request mask") {
    const auto get32 = [](std::uint64_t a) -> std::optional<std::uint32_t> {
        return a == kActor + addr::kActorRequestMask ? std::optional<std::uint32_t>(kFarMask) : std::nullopt;
    };
    const auto get64 = [](std::uint64_t) -> std::optional<std::uint64_t> { return std::nullopt; };
    const SleepRead s = ReadSleep(kActor, get32, get64);
    REQUIRE(s.request_mask);
    CHECK(*s.request_mask == kFarMask);
}

TEST_CASE("native boss: fix-enemy-verb233-cause p2: a far model is asked nothing, the owner's move now once it runs") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    SlotVerb(g, 40);
    PutIn(t, g, 40, addr::kActionTaken);
    t.TakeNotes();
    t.Publish({MaskedCopy(kFarMask)});
    const BossAction dive = PlainAction(93, true);  // (row 2218: Scrub_Mad's own move under verb 40)
    t.Receive(kActor, BossBsa{3, 2, dive, {BossChange{3, dive}}});
    CHECK(Drive(t, g, 2000).calls == 0);
    CHECK(t.Totals().asleep_skips == 1);
    CHECK(t.Totals().heal_given_up == 0);
    const SleepNotes s = ReadSleepNotes(t);
    CHECK(s.not_taken == 0);
    CHECK(s.asleep == 1);
    CAPTURE(s.asleep_text);
    CHECK(s.asleep_text.find("asleep in our game (state 4, requests 0x0002e241 (+0x464), 21 m from our Link)") !=
          std::string::npos);
    t.Publish({MaskedCopy(0u)});
    const Drove d = Drive(t, g, Table::kHealHoldSteps + 10 * Table::kHealSteps);
    REQUIRE(d.verbs.size() == 1);
    CHECK(d.verbs[0] == 93);
    CHECK(t.Totals().wake_resyncs == 1);
}

TEST_CASE("native boss: fix-enemy-verb233-cause p2: its wake after its own far-distance move asks the taken move once") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    SlotVerb(g, 40);
    PutIn(t, g, 40, addr::kActionTaken);
    CHECK_FALSE(GameAsksLod(t));  // (the pre-calc: the calc skip and this ask in one frame)
    RecordTook(g, true);
    t.Publish({MaskedCopy(kFarMask)});
    CHECK(Drive(t, g, 1000).calls == 0);
    t.Publish({MaskedCopy(0u)});
    CHECK(Drive(t, g, 1).calls == 0);  // (its request not applied yet)
    RecordTook(g, false);
    SlotVerb(g, kLod);
    const Drove d = Drive(t, g, 3);
    REQUIRE(d.verbs.size() == 1);
    CHECK(d.verbs[0] == 40);
    SlotVerb(g, 40);
    CHECK(Drive(t, g, Table::kHealHoldSteps).calls == 0);
    CHECK(t.Totals().wake_lod_asks == 1);
    CHECK(t.Totals().wake_resyncs == 1);
}

TEST_CASE("native boss: fix-enemy-verb233-cause p2: flips at the far edge restart nothing, an unread mask is awake") {
    Table t;
    t.SetOn(true, true);
    FakeGuest g;
    SlotVerb(g, 40);
    PutIn(t, g, 40, addr::kActionTaken);
    int calls = 0;
    for (int flip = 0; flip < 20; ++flip) {
        t.Publish({MaskedCopy(flip % 2 == 0 ? std::optional<std::uint32_t>(kFarMask) : std::nullopt)});
        calls += Drive(t, g, 3).calls;
    }
    CHECK(calls == 0);
    CHECK(t.Totals().wake_resyncs == 10);
    CHECK(t.Totals().wake_lod_asks == 0);
}

// fix-phantom-return-stall-0152: the stall check sees his flight again (Hold: permission_wait).
TEST_CASE("native boss: fix-phantom-return-stall-0152: Phantom Ganon flying with no attack is judged though he travels") {
    const auto flying = [](float x, const char* animation) {
        Boss b = Phantom(Role::owner);
        b.animation = animation;
        b.own_attack = false;  // a wait its AI chose
        b.position = coop::protocol::Vec3{x, 80.0f, 2.0f};
        return b;
    };
    const auto run = [&](const char* animation) {
        Table t;
        t.SetOn(true, true);
        FakeGuest g;
        const std::int32_t brain = 14;
        g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
        t.Publish({flying(0.0f, animation)});
        CHECK_FALSE(t.OnBrainVerb(kBsa, brain, false, false));
        std::optional<CoopPuppet::Call> c;
        for (std::uint64_t i = 0; i < Table::kStallSteps + 4 && !c; ++i) {
            CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), false, false));
            t.Publish({flying(static_cast<float>(i % 40), animation)});  // he circles: metres from where he began
            c = t.Step(g, false, 0, kMain);
        }
        return std::pair{c, t.Totals().owner_stalls};
    };
    const auto fly = run("Fly");
    REQUIRE(fly.first);
    CHECK(fly.first->function == kMain + addr::kSetBrainVerb);  // its AI chooses again
    CHECK(fly.second == 1);
    // His ride in stage 1 ('Run') stays a wait its AI chose, and one that travels: not judged, as before.
    const auto ride = run("Run");
    CHECK_FALSE(ride.first);
    CHECK(ride.second == 0);
}

// fix-phantom-return-stall-0152: KnockDown's ask reaches a free slot (Entry::knock_waits).
namespace {
// A field of a request as the game reads it (fix-phantom-only-flies-r4-0152: what the wrap writes for the game).
template <typename V>
V ReqGet(const Request& r, std::size_t at) {
    V v{};
    std::memcpy(&v, r.data() + at, sizeof v);
    return v;
}
}  // namespace

TEST_CASE("native boss: fix-phantom-return-stall-0152: a knock-down holds its AI's asks, asks again after busy, gives the move back") {
    FakeGuest g;
    const std::int32_t brain = 14;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Phantom(Role::owner)});
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
    REQUIRE(t.KnockDown(kActor));
    // Its AI's ask of that slot in this frame: answered busy and not given to the game, so ours finds the slot free.
    std::uint64_t answer = addr::kActionTaken;
    CHECK(t.OnActionVerb(kBsa, GameRequest(7, kNode), false, false, std::nullopt, nullptr, &answer));
    CHECK(answer == addr::kActionSlotBusy);
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    if (c->function == kMain + addr::kMalloc) {
        c = t.Step(g, true, kBlock, kMain);
        REQUIRE(c);
    }
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    // The game answers busy all the same (a holder our wrap did not see): asked again NEXT frame (one request per
    // slot a frame: fix-phantom-return-fall-r2-0152), its AI still held.
    CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
    CHECK(t.OnActionVerb(kBsa, GameRequest(7, kNode), false, false, std::nullopt, nullptr, &answer));
    c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == addr::kInterruptWeakPointHit);
    CHECK(t.Totals().knock_taken == 0);
    // Taken: his fall plays. Its AI's repeats of another move wait too (fix-phantom-return-fall-r3-0152: the game
    // starts any other verb, whatever "changed" says), and so does a new start.
    (void)t.Step(g, true, addr::kActionTaken, kMain);
    CHECK(t.Totals().knock_taken == 1);
    Boss down = Phantom(Role::owner);
    down.animation = "DownTimeReaction_Start";
    t.Publish({down});
    // (fix-phantom-only-flies-r4-0152: not kept from the game any more, but given to it as his fall's own repeat)
    for (const auto& [verb, changed] : {std::pair{7, false}, std::pair{112, true}}) {
        std::optional<Request> replaced;
        answer = addr::kActionTaken;
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(verb, kNode), changed, false, std::nullopt, nullptr, &answer,
                                   std::nullopt, &replaced));
        REQUIRE(replaced);
        CHECK(ReqGet<std::int32_t>(*replaced, addr::kReqVerb) == addr::kInterruptWeakPointHit);
        CHECK(answer == addr::kActionTaken);
    }
    // His fall is over: the move its AI still asks (a repeat) starts over as ours.
    Boss up = Phantom(Role::owner);
    up.animation = "Fly";
    t.Publish({up});
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), false, false, std::nullopt, nullptr, &answer));
    std::optional<CoopPuppet::Call> again;
    for (int i = 0; i < 4 && !again; ++i) {
        again = t.Step(g, false, 0, kMain);
    }
    REQUIRE(again);
    CHECK(again->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 7);
    CHECK((g.Get<std::uint16_t>(kBlock + addr::kReqFlags) & addr::kReqStartOver) != 0);
    // A new start after the fall goes to the game as always.
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(112, kNode), true, false, std::nullopt, nullptr, &answer));
}

// fix-phantom-return-fall-r2-0152: the game's own order (g173-pg B 55405-55407, 8 of 8): its AI's ask of the frame went
// to the game BEFORE the knock-down was armed, so ours of that frame is answered busy. It must not be asked again in
// that frame (the slot stays taken until the BSA's update) nor given up: next frame its AI's ask is held and ours goes in.
TEST_CASE("native boss: fix-phantom-return-fall-r2-0152: a knock-down armed after its AI's ask of the frame lands next frame") {
    FakeGuest g;
    const std::int32_t brain = 14;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Phantom(Role::owner)});
    std::uint64_t answer = addr::kActionTaken;
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
    // Frame 1: its AI's repeat reaches the game (slot taken), then the returned ball arms the knock-down.
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), false, false, std::nullopt, nullptr, &answer));
    REQUIRE(t.KnockDown(kActor));
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    if (c->function == kMain + addr::kMalloc) {
        c = t.Step(g, true, kBlock, kMain);
        REQUIRE(c);
    }
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));  // no second ask in the frame whose slot is taken
    CHECK(t.Totals().knock_lost == 0);
    CHECK(t.Totals().knock_busy_waits == 1);
    // Frame 2: its AI's ask is held, ours is the slot's one request.
    CHECK(t.OnActionVerb(kBsa, GameRequest(7, kNode), false, false, std::nullopt, nullptr, &answer));
    CHECK(answer == addr::kActionSlotBusy);
    c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == addr::kInterruptWeakPointHit);
    CHECK_FALSE(t.Step(g, true, addr::kActionTaken, kMain));
    CHECK(t.Totals().knock_taken == 1);
    CHECK(t.Totals().knock_lost == 0);
}

// A slot that stays busy though its AI's asks are held (a holder our wrap does not see): one ask a frame, given up
// after kBusyAsks such frames, never two asks in one frame, and its AI goes on.
TEST_CASE("native boss: fix-phantom-return-fall-r2-0152: a slot busy with its AI held is given up after three frames, one ask each") {
    FakeGuest g;
    const std::int32_t brain = 14;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Phantom(Role::owner)});
    std::uint64_t answer = addr::kActionTaken;
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
    REQUIRE(t.KnockDown(kActor));
    int asks = 0;
    for (int frame = 0; frame < 8 && t.Totals().knock_lost == 0; ++frame) {
        CAPTURE(frame);
        CHECK(t.OnActionVerb(kBsa, GameRequest(7, kNode), false, false, std::nullopt, nullptr, &answer));
        auto c = t.Step(g, false, 0, kMain);
        REQUIRE(c);
        if (c->function == kMain + addr::kMalloc) {
            c = t.Step(g, true, kBlock, kMain);
            REQUIRE(c);
        }
        REQUIRE(c->function == kMain + addr::kRequestActionVerb);
        ++asks;
        CHECK_FALSE(t.Step(g, true, addr::kActionSlotBusy, kMain));
    }
    CHECK(asks == 4);  // kBusyAsks frames asked again, then given up
    CHECK(t.Totals().knock_lost == 1);
    CHECK(t.Totals().knock_taken == 0);
    answer = addr::kActionTaken;
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), false, false, std::nullopt, nullptr, &answer));
    CHECK(answer == addr::kActionTaken);  // its AI is held no more
}

// fix-phantom-return-fall-r3-0152: what the game was seen to do (gpg-B, owner log 36068-36076): the knock-down was TAKEN
// ('attack starts (action verbs 139'), and in the very next frame its AI's repeat of its own move ('ours asks slot 0
// verb 7 (changed 0)') reached the game, which put that verb in the slot: anim 'Fly', no fall, 4 of 4. The game's
// request function starts any other verb whatever its "changed" argument (main+0xc0f44 -> 0xc120c). So while his fall
// plays no ask of its AI for another move may reach the game, a repeat as little as a new start.
TEST_CASE("native boss: fix-phantom-return-fall-r3-0152: its AI's repeat of another move does not cut his asked fall") {
    FakeGuest g;
    const std::int32_t brain = 14;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Phantom(Role::owner)});
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
    REQUIRE(t.KnockDown(kActor));
    std::uint64_t answer = addr::kActionTaken;
    CHECK(t.OnActionVerb(kBsa, GameRequest(7, kNode), false, false, std::nullopt, nullptr, &answer));
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    if (c->function == kMain + addr::kMalloc) {
        c = t.Step(g, true, kBlock, kMain);
        REQUIRE(c);
    }
    REQUIRE(c->function == kMain + addr::kRequestActionVerb);
    (void)t.Step(g, true, addr::kActionTaken, kMain);
    REQUIRE(t.Totals().knock_taken == 1);
    // True: the game does not get that ask of another move (round 3: kept from it; fix-phantom-only-flies-r4-0152:
    // it gets his fall's own repeat in its place, which no other verb can be).
    const auto ai_asks = [&](std::int32_t verb, bool changed) {
        answer = addr::kActionTaken;
        std::optional<Request> replaced;
        const bool kept = t.OnActionVerb(kBsa, GameRequest(verb, kNode), changed, false, std::nullopt, nullptr, &answer,
                                         std::nullopt, &replaced);
        CHECK(kept == (answer == addr::kActionSlotBusy));
        CHECK_FALSE((kept && replaced));
        if (replaced) {
            CHECK(ReqGet<std::int32_t>(*replaced, addr::kReqVerb) == addr::kInterruptWeakPointHit);
        }
        return kept || replaced.has_value();
    };
    // The frame after the take: his animation is still the old one, and its AI repeats Fly (changed 0). Given to the
    // game, this is the ask that replaced verb 139.
    CHECK(ai_asks(7, false));
    // The whole fall: repeats and new starts of other moves are kept from the game.
    for (const char* a : {"DownTimeReaction_Start", "DownTimeReaction_Fall", "DownTimeReaction_Landing",
                          "DownTimeReaction_Loop", "DownTimeReaction_Damage", "DownTimeReaction_End_Start",
                          "DownTimeReaction_End_Rise"}) {
        CAPTURE(a);
        Boss down = Phantom(Role::owner);
        down.animation = a;
        t.Publish({down});
        CHECK(ai_asks(7, false));
        CHECK(ai_asks(112, true));
    }
    // The fall's last animation: its AI's ask goes to the game, and the move starts over as ours.
    Boss last = Phantom(Role::owner);
    last.animation = "DownTimeReaction_End";
    t.Publish({last});
    CHECK_FALSE(ai_asks(7, false));
    std::optional<CoopPuppet::Call> again;
    for (int i = 0; i < 4 && !again; ++i) {
        again = t.Step(g, false, 0, kMain);
    }
    REQUIRE(again);
    CHECK(again->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == 7);
    (void)t.Step(g, true, addr::kActionTaken, kMain);
    // He goes on: nothing of its AI is kept after the fall.
    CHECK_FALSE(ai_asks(7, false));
    CHECK_FALSE(ai_asks(112, true));
    CHECK_FALSE(ai_asks(112, false));
}

// fix-phantom-only-flies-r4-0152: what the game was seen to do on 581b5f208 (B owner; the same with A as owner): the
// knock-down was taken, 'DownTimeReaction_Start' played, and then NOTHING for 901 frames: no _Fall, _Landing, _Loop or
// _End, his move state 2 and his place 4.1 m above the floor throughout, ended by the 900 frame limit. The game runs a
// move's module only inside its request function, when the slot's own verb is asked again (main+0xc0f44 -> 0xc100c ->
// bl main+0xc2090); round 3 kept every ask from it. The fake below is that rule: the fall goes on one step for each
// ask of verb 139 that reaches the game, any other verb that reaches it replaces the fall, an ask kept runs nothing.
TEST_CASE("native boss: fix-phantom-only-flies-r4-0152: his asked fall runs on, one frame for each ask of its AI") {
    FakeGuest g;
    const std::int32_t brain = 14;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Phantom(Role::owner)});
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
    REQUIRE(t.KnockDown(kActor));
    std::uint64_t answer = addr::kActionTaken;
    CHECK(t.OnActionVerb(kBsa, GameRequest(7, kNode), false, false, std::nullopt, nullptr, &answer));
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    if (c->function == kMain + addr::kMalloc) {
        c = t.Step(g, true, kBlock, kMain);
        REQUIRE(c);
    }
    REQUIRE(c->function == kMain + addr::kRequestActionVerb);
    const std::uint64_t taken_node = g.Get<std::uint64_t>(kBlock + addr::kReqNode);
    (void)t.Step(g, true, addr::kActionTaken, kMain);
    REQUIRE(t.Totals().knock_taken == 1);
    // The fall's module as the game runs it: the animation it is at after that many of its own frames.
    struct Stage {
        int from = 0;
        const char* animation = "";
    };
    const Stage stages[] = {{0, "DownTimeReaction_Start"},     {40, "DownTimeReaction_Fall"},
                            {70, "DownTimeReaction_Landing"},  {100, "DownTimeReaction_Loop"},
                            {400, "DownTimeReaction_End_Start"}, {430, "DownTimeReaction_End_Rise"},
                            {480, "DownTimeReaction_End"}};
    int ran = 0;       // frames his fall's module ran
    bool cut = false;  // another verb reached the game while his fall played
    bool over = false;
    int frames = 0;
    std::int32_t ai_verb = 7;
    for (; frames < 1200 && !over && !cut; ++frames) {
        CAPTURE(frames);
        const char* animation = stages[0].animation;
        for (const Stage& s : stages) {
            if (ran >= s.from) {
                animation = s.animation;
            }
        }
        Boss now = Phantom(Role::owner);
        now.animation = animation;
        t.Publish({now});
        if (frames == 200) {
            ai_verb = 112;  // its action sequence moves on meanwhile: a new start of another move
        }
        const bool changed = frames == 200;
        std::optional<Request> replaced;
        answer = addr::kActionTaken;
        const Request asked = GameRequest(ai_verb, kNode);
        const bool kept = t.OnActionVerb(kBsa, asked, changed, false, std::nullopt, nullptr, &answer, std::nullopt,
                                         &replaced);
        if (kept) {
            continue;  // nothing reaches the game: nothing runs
        }
        const Request& game = replaced ? *replaced : asked;
        if (ReqGet<std::int32_t>(game, addr::kReqVerb) != addr::kInterruptWeakPointHit) {
            // Another verb in the slot: before his last animation it cuts the fall, at it his AI goes on.
            (std::string_view(animation) == "DownTimeReaction_End" ? over : cut) = true;
            continue;
        }
        // His fall's own repeat: the same slot and node as the taken ask, nothing that starts it over.
        CHECK(ReqGet<std::int32_t>(game, addr::kReqSlot) == 0);
        CHECK(ReqGet<std::uint16_t>(game, addr::kReqFlags) == 0);
        CHECK(ReqGet<std::uint64_t>(game, addr::kReqNode) == taken_node);
        CHECK(game[addr::kReqHasPlug] == 0);
        ++ran;
    }
    CHECK_FALSE(cut);
    CHECK(over);
    CHECK(ran >= 480);     // every stage ran: he fell, lay there and got up
    CHECK(frames < 600);   // by his last animation, far from the 900 frame limit
    // He goes on: its AI's asks are the game's again, unchanged.
    std::optional<Request> replaced;
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(112, kNode), false, false, std::nullopt, nullptr, &answer, std::nullopt,
                               &replaced));
    CHECK_FALSE(replaced);
}

// The repeat itself: his knock-down's verb for slot 0 by the given node; nothing that starts the move over (the game
// would play the fall from its start every frame) and not the game's interrupt flag (from outside it lasts one update).
TEST_CASE("native boss: fix-phantom-only-flies-r4-0152: his fall's repeat is its own verb, with no start over") {
    const Request r = KnockFallRepeat(0x1234);
    CHECK(ReqGet<std::int32_t>(r, addr::kReqVerb) == addr::kInterruptWeakPointHit);
    CHECK(ReqGet<std::int32_t>(r, addr::kReqSlot) == 0);
    CHECK((ReqGet<std::uint16_t>(r, addr::kReqFlags) & (addr::kReqStartOver | addr::kReqInterrupt)) == 0);
    CHECK(ReqGet<std::uint64_t>(r, addr::kReqNode) == 0x1234);
    CHECK(ActionFromRequest(r).has_value());
}

// The game's own reaction (an ask with the interrupt flag, as EnemyCommon.interruptseq.root makes it), the knock-down's
// own verb and his death are never kept from the game while he lies there.
TEST_CASE("native boss: fix-phantom-return-fall-r3-0152: the game's own reaction passes while his asked fall plays") {
    CHECK(KnockFallPasses(addr::kInterruptWeakPointHit, 0));
    CHECK(KnockFallPasses(addr::kInterruptDie, 0));
    CHECK(KnockFallPasses(134, addr::kReqInterrupt));
    CHECK(KnockFallPasses(134, addr::kReqInterrupt | addr::kReqStartOver));
    CHECK_FALSE(KnockFallPasses(7, 0));
    CHECK_FALSE(KnockFallPasses(7, addr::kReqStartOver));
    CHECK_FALSE(KnockFallPasses(112, addr::kReqStartOver));
    CHECK(KnockDownLastAnimation("DownTimeReaction_End"));
    CHECK(KnockDownLastAnimation("LightBallDamage_End"));  // Ganondorf's
    CHECK_FALSE(KnockDownLastAnimation("DownTimeReaction_End_Start"));
    CHECK_FALSE(KnockDownLastAnimation("DownTimeReaction_End_Rise"));
    CHECK_FALSE(KnockDownLastAnimation("DownTimeReaction_Loop"));
    CHECK_FALSE(KnockDownLastAnimation("LightBallDamage_Loop"));
    CHECK_FALSE(KnockDownLastAnimation("Fly"));

    FakeGuest g;
    const std::int32_t brain = 14;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Phantom(Role::owner)});
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
    REQUIRE(t.KnockDown(kActor));
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    if (c->function == kMain + addr::kMalloc) {
        c = t.Step(g, true, kBlock, kMain);
        REQUIRE(c);
    }
    (void)t.Step(g, true, addr::kActionTaken, kMain);
    REQUIRE(t.Totals().knock_taken == 1);
    Boss down = Phantom(Role::owner);
    down.animation = "DownTimeReaction_Loop";
    t.Publish({down});
    std::uint64_t answer = addr::kActionTaken;
    Request reaction = GameRequest(134, kNode);
    const std::uint16_t flags = addr::kReqInterrupt;
    std::memcpy(reaction.data() + addr::kReqFlags, &flags, sizeof flags);
    CHECK_FALSE(t.OnActionVerb(kBsa, reaction, true, false, std::nullopt, nullptr, &answer));
    CHECK(answer == addr::kActionTaken);
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(addr::kInterruptWeakPointHit, kNode), false, false, std::nullopt, nullptr,
                               &answer));
    CHECK(answer == addr::kActionTaken);
    // ... and its AI's other moves still wait.
    CHECK(t.OnActionVerb(kBsa, GameRequest(7, kNode), false, false, std::nullopt, nullptr, &answer));
    CHECK(answer == addr::kActionSlotBusy);
}

// Killed while the knock-down waits, or while he lies there: his death's move is never held or cut by ours.
TEST_CASE("native boss: fix-phantom-return-stall-0152: his death's move ends a knock-down") {
    FakeGuest g;
    const std::int32_t brain = 14;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    const auto next_ask = [&](Table& t) {
        auto c = t.Step(g, false, 0, kMain);
        if (c && c->function == kMain + addr::kMalloc) {
            c = t.Step(g, true, kBlock, kMain);
        }
        return c;
    };
    std::uint64_t answer = addr::kActionTaken;
    for (const bool lies : {false, true}) {
        CAPTURE(lies);
        Table t;
        t.SetOn(true, true);
        t.Publish({Phantom(Role::owner)});
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
        REQUIRE(t.KnockDown(kActor));
        if (lies) {
            REQUIRE(next_ask(t));
            (void)t.Step(g, true, addr::kActionTaken, kMain);
            REQUIRE(t.Totals().knock_taken == 1);
            Boss down = Phantom(Role::owner);
            down.animation = "DownTimeReaction_Loop";
            t.Publish({down});
        }
        CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(addr::kInterruptDie, kNode), true, false, std::nullopt, nullptr,
                                   &answer));
        CHECK_FALSE(next_ask(t));  // nothing of ours over his death
    }
}

TEST_CASE("native boss: fix-phantom-return-stall-0152: a knock-down does not outlive its owner") {
    FakeGuest g;
    const std::int32_t brain = 14;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Phantom(Role::owner)});
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
    REQUIRE(t.KnockDown(kActor));
    auto c = t.Step(g, false, 0, kMain);
    if (c && c->function == kMain + addr::kMalloc) {
        c = t.Step(g, true, kBlock, kMain);
    }
    REQUIRE(c);
    (void)t.Step(g, true, addr::kActionTaken, kMain);
    REQUIRE(t.Totals().knock_taken == 1);
    t.Publish({Phantom(Role::copy)});  // another player's game owns him now
    t.Publish({Phantom(Role::owner)});  // and ours again
    std::uint64_t answer = addr::kActionTaken;
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(112, kNode), true, false, std::nullopt, nullptr, &answer));
    CHECK(answer == addr::kActionTaken);  // its AI's start is not held
}

// fix-phantom-ganon-rally-0152: the returned ball's knock-down, asked of our own boss as the game asks a move.
TEST_CASE("native boss: fix-phantom-ganon-rally-0152: a knock-down asks InterruptWeakPointHit of our own boss alone") {
    FakeGuest g;
    const std::int32_t brain = 14;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    Table t;
    t.SetOn(true, true);
    t.Publish({Phantom(Role::owner)});
    CHECK_FALSE(t.KnockDown(kActor));  // its AI asked nothing yet: no node to name
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
    CHECK_FALSE(t.KnockDown(kActor + 8));
    REQUIRE(t.KnockDown(kActor));
    auto c = t.Step(g, false, 0, kMain);
    REQUIRE(c);
    if (c->function == kMain + addr::kMalloc) {
        c = t.Step(g, true, kBlock, kMain);
        REQUIRE(c);
    }
    CHECK(c->function == kMain + addr::kRequestActionVerb);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kReqVerb) == addr::kInterruptWeakPointHit);
    CHECK(g.Get<std::uint64_t>(kBlock + addr::kReqNode) == kNode);
    CHECK((g.Get<std::uint16_t>(kBlock + addr::kReqFlags) & addr::kReqStartOver) != 0);
    // fix-phantom-ball-wrong-player-0152: the wrap sees that call of ours: not recorded and not sent, so no copy
    // plays a fall our own boss may not play (the copy fell, ours stayed in Wait: pg-f424b).
    const std::uint64_t sent = t.Totals().owner_action;
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(addr::kInterruptWeakPointHit, kNode), true, true));
    CHECK(t.Totals().owner_action == sent);

    Table copy;
    copy.SetOn(true, true);
    copy.Publish({Phantom(Role::copy)});
    CHECK_FALSE(copy.OnActionVerb(kBsa, GameRequest(7, kNode), true, false));
    CHECK_FALSE(copy.KnockDown(kActor));
}

TEST_CASE("native boss: fix-brothers-guest-hit-lost-0152: a given hit's answer is made in the brother's fight") {
    // Deku Tree, lane k1: 10 of 10 hits by the player who does not own the Scrub Brothers reached the owner's manager
    // while they fought (brain 12). The manager's answer lay in the blackboard; only the wait phase (1) looks at it.
    constexpr std::uint64_t kComponents = 0x5000000, kHolder = 0x5001000, kBoard = 0x5002000, kNames = 0x5003000,
                            kValues = 0x5004000, kTexts = 0x5005000;
    constexpr std::uint32_t kFight = 12, kAnswer = 20;
    FakeGuest g;
    const auto put64 = [&](std::uint64_t at, std::uint64_t v) { g.Write(at, &v, sizeof v); };
    const auto put32 = [&](std::uint64_t at, std::int32_t v) { g.Write(at, &v, sizeof v); };
    const auto set_brain = [&](std::uint32_t v) { put32(kBsa + addr::kBsaBrainVerb, static_cast<std::int32_t>(v)); };
    const auto set_key = [&](std::uint64_t i, bool v) {
        const std::uint8_t byte = v ? 1 : 0;
        g.Write(kValues + i, &byte, 1);
    };
    put64(kActor + 0x270, kComponents);
    put64(kComponents, kHolder);
    put64(kHolder + 0x10, kBoard);
    put32(kBoard + 0x188, 3);
    put64(kBoard + 0x190, kNames);
    put32(kBoard + 0x198, 3);
    put64(kBoard + 0x1a0, kValues);
    const std::array<std::string, 3> keys{"ScrubDekuBrothers_IsReceivedStunRequestX",  // (a longer key is not it)
                                          "ScrubDekuBrothers_IsReceivedStunRequest",
                                          "ScrubDekuBrothers_IsReceivedEscapeRequest"};
    for (std::size_t i = 0; i < keys.size(); ++i) {
        put64(kNames + 8 * i, kTexts + 0x100 * i);
        g.Write(kTexts + 0x100 * i, keys[i].c_str(), keys[i].size() + 1);
    }
    Boss ours = Baba(Role::owner);
    ours.name = "Enemy_Scrub_Deku_Brothers";
    ours.plain = true;
    ours.animation = "Attack";
    const auto start = [&](Table& t, std::uint32_t brain) {
        for (std::uint64_t i = 0; i < 3; ++i) set_key(i, false);
        set_brain(brain);
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({ours});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    };
    const auto is_answer = [&](const std::optional<CoopPuppet::Call>& c) {
        REQUIRE(c);
        CHECK(c->function == kMain + addr::kSetBrainVerb);
        CHECK(c->x[0] == kBsa);
        CHECK(c->x[1] == kAnswer);
        CHECK(c->x[2] == 1);
    };
    for (const std::uint64_t key : {1, 2}) {  // stunned; the last one runs
        CAPTURE(key);
        Table t;
        start(t, kFight);
        t.NoteGivenHit(kActor);
        CHECK_FALSE(t.Step(g, false, 0, kMain));  // the manager has not answered yet
        set_key(key, true);
        is_answer(t.Step(g, false, 0, kMain));
        is_answer(t.Step(g, false, 0, kMain));  // (that call was not made: asked again)
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK(t.Totals().given_hits_answered == 1);
        set_brain(kAnswer);
        CHECK_FALSE(t.Step(g, false, 0, kMain));  // once
    }
    {
        // No given hit: a really hit brother's own reaction goes there by itself.
        Table t;
        start(t, kFight);
        set_key(1, true);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        // Given while he is really hit too: his reaction is not cut.
        t.NoteGivenHit(kActor);
        Boss hit = ours;
        hit.animation = "Paralysis_Start";
        t.Publish({hit});
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    {
        // Waiting (1), his own AI looks at the answer; the longer key alone is no answer.
        Table t;
        start(t, 1);
        t.NoteGivenHit(kActor);
        set_key(1, true);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        Table u;
        start(u, kFight);
        u.NoteGivenHit(kActor);
        set_key(0, true);
        CHECK_FALSE(u.Step(g, false, 0, kMain));
    }
    {
        // An old answer is no new hit's.
        Table t;
        start(t, kFight);
        t.NoteGivenHit(kActor);
        for (std::uint64_t i = 0; i <= Table::kGivenHitSteps; ++i) CHECK_FALSE(t.Step(g, false, 0, kMain));
        set_key(1, true);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
    {
        // An event of our game begins right after the hit and outlasts that time: answered once it is over.
        Table t;
        start(t, kFight);
        t.NoteGivenHit(kActor);
        t.SetEvent(true);
        set_key(1, true);
        for (std::uint64_t i = 0; i <= Table::kGivenHitSteps; ++i) CHECK_FALSE(t.Step(g, false, 0, kMain));
        t.SetEvent(false);
        is_answer(t.Step(g, false, 0, kMain));
    }
    {
        // Given while he was a copy, ours right after (a hand-over): made as ours, never on a copy.
        Table t;
        for (std::uint64_t i = 0; i < 3; ++i) set_key(i, false);
        set_brain(kFight);
        t.SetOn(true, true);
        t.SetTurns(true);
        Boss copy = ours;
        copy.role = Role::copy;
        t.Publish({copy});
        t.NoteGivenHit(kActor);
        set_key(1, true);
        CHECK_FALSE(t.Step(g, false, 0, kMain));
        t.Publish({ours});
        is_answer(t.Step(g, false, 0, kMain));
        CHECK_FALSE(t.Step(g, true, 0, kMain));
        CHECK_FALSE(t.Step(g, false, 0, kMain));
    }
}

// ---- design-boss-copies-0152 P7: our own hit on a copy (coop_hit_window.h)

namespace {

constexpr std::uint64_t kHitUs = 50'000'000;            // when our hit was seen, the server's clock
constexpr std::uint64_t kAnswerUs = kHitUs + 180'000;   // its owner's reaction to it
constexpr std::uint64_t kWindowSteps = CoopHitWindow::Steps(CoopHitWindow::kWindowUs);

// A copy of another player's enemy in our game, its owner's moves and our game's frames.
struct HitCopy {
    Table t;
    FakeGuest g;
    std::uint32_t seq = 3;
    std::vector<std::int32_t> put{};  // the owner's moves our game was asked, in order

    explicit HitCopy(bool on = true, const char* name = "Enemy_DungeonBoss_Gohma") {
        const std::int32_t brain = 4;
        g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
        t.SetOn(true, true);
        t.SetHitWindow(on);
        Publish(Role::copy, 2, name);
        t.OnActionVerb(kBsa, GameRequest(1, kNode), true, false);  // (its AI names its node)
        Owner(11, kHitUs - 1'000'000);
        Frames(3);
        CHECK(put == std::vector<std::int32_t>{11});
        put.clear();
    }
    ~HitCopy() { t.Reset(); }
    void Publish(Role role, std::uint8_t owner = 2, const char* name = "Enemy_DungeonBoss_Gohma") {
        t.Publish({Boss{kActor, kBsa, role, name, owner}});
    }
    // The owner's game starts a move, in a sample of that time.
    void Owner(std::int32_t verb, std::uint64_t at_us) {
        auto a = ActionFromRequest(GameRequest(verb, kNode));
        REQUIRE(a);
        a->changed = true;
        ++seq;
        t.Receive(kActor, BossBsa{seq, 4, *a, {BossChange{seq, *a}}}, std::nullopt, at_us);
    }
    void Frames(std::uint64_t n) {
        for (std::uint64_t i = 0; i < n; ++i) {
            auto c = t.Step(g, false, 0, kMain);
            while (c) {
                if (c->function == kMain + addr::kRequestActionVerb) {
                    put.push_back(g.Get<std::int32_t>(kBlock + addr::kReqVerb));
                }
                c = t.Step(g, true, c->function == kMain + addr::kMalloc ? kBlock : 0, kMain);
            }
        }
    }
    // Its own AI asks a move: true when our game runs it.
    bool Asks(std::int32_t verb, bool changed) {
        return !t.OnActionVerb(kBsa, GameRequest(verb, kNode), changed, false);
    }
    // Frames in which its AI goes on with its reaction.
    bool Reacts(std::uint64_t n, std::int32_t verb = addr::kVerbSmallHit) {
        bool runs = true;
        for (std::uint64_t i = 0; i < n; ++i) {
            runs = Asks(verb, false) && runs;
            Frames(1);
        }
        return runs;
    }
    void Hit(std::uint64_t at_us = kHitUs, std::optional<std::int32_t> life = 10) {
        t.NoteOwnDamage(kActor);
        t.NoteOurHit(kActor, life, at_us, CoopHitWindow::kWindowUs);
    }
    bool Shows() const { return CoopHitWindow::ThePlaying().Has(kActor); }
};

} // namespace

TEST_CASE("hit window: our hit on a copy shows one reaction, at once, and its owner's is not played again") {
    for (const char* name : {"Enemy_DungeonBoss_Gohma", "Enemy_Lizalfos"}) {
        HitCopy c(true, name);
        // The frame of the hit: its AI asks before the walk saw the hit. Skipped, answered as taken; its repeat runs.
        CHECK_FALSE(c.Asks(addr::kVerbSmallHit, true));
        c.Hit();
        CHECK_FALSE(c.Shows());
        CHECK(c.Asks(addr::kVerbSmallHit, false));
        CHECK(c.Shows());
        // Nothing else of its AI runs, and the place is no own time of its.
        CHECK_FALSE(c.Asks(30, true));
        CHECK(c.t.OnBrainVerb(kBsa, 9, false, false));
        CHECK(c.t.CopiesRunningOwn().empty());
        CHECK(c.t.CopiesLeavingPlace().empty());
        CHECK(c.Reacts(12));
        // Its owner's move and reaction come: neither is put in, the copy's goes on as the owner's.
        c.Owner(12, kHitUs + 20'000);
        CHECK(c.Reacts(3));
        c.Owner(addr::kVerbMediumHit, kAnswerUs);
        CHECK(c.Reacts(10));
        CHECK(c.put.empty());
        CHECK(c.Shows());
        CHECK(c.t.Totals().hit_answers_left == 1);
        // The owner's next move ends it at once.
        c.Owner(13, kAnswerUs + 400'000);
        c.Frames(2);
        CHECK(c.put == std::vector<std::int32_t>{13});
        CHECK_FALSE(c.Shows());
        CHECK_FALSE(c.Asks(addr::kVerbSmallHit, false));
        CHECK(c.t.Totals().hit_reactions == 1);
    }
}

TEST_CASE("hit window: off, or with no hit of ours, the reaction is the owner's as before") {
    {
        HitCopy c(false);
        c.Hit();
        CHECK_FALSE(c.Asks(addr::kVerbSmallHit, true));
        c.Owner(addr::kVerbSmallHit, kAnswerUs);
        c.Frames(2);
        CHECK(c.put == std::vector<std::int32_t>{addr::kVerbSmallHit});
        CHECK_FALSE(c.Shows());
    }
    {
        HitCopy c;
        CHECK_FALSE(c.Asks(addr::kVerbSmallHit, true));
        c.Owner(addr::kVerbSmallHit, kAnswerUs);
        c.Frames(2);
        CHECK(c.put == std::vector<std::int32_t>{addr::kVerbSmallHit});
        CHECK(c.t.Totals().hit_windows == 0);
    }
}

TEST_CASE("hit window: none when its life here is 0, its owner shows a reaction already, or it never ends") {
    {
        HitCopy c;
        c.Hit(kHitUs, 0);
        CHECK_FALSE(c.Asks(addr::kVerbSmallHit, true));
    }
    for (const std::int32_t verb : {addr::kVerbSmallHit, addr::kInterruptWeakPointHit, addr::kInterruptDie}) {
        HitCopy c;
        c.Owner(verb, kHitUs - 100'000);
        c.Frames(2);
        c.Hit();
        CHECK(c.t.Totals().hit_windows == 0);
    }
    {
        HitCopy c(true, "Enemy_DungeonBoss_Ganondorf");
        c.Hit();
        CHECK_FALSE(c.Asks(addr::kVerbSmallHit, true));
    }
    {
        // Ours: no copy, no window (solo, the owner).
        HitCopy c;
        c.Publish(Role::owner, 1);
        c.Hit();
        CHECK(c.t.Totals().hit_windows == 0);
        CHECK(c.Asks(addr::kVerbSmallHit, true));
        CHECK_FALSE(c.Shows());
    }
}

TEST_CASE("hit window: its owner does not react: the owner's move goes in again when the time is over") {
    HitCopy c;
    c.Hit();
    CHECK(c.Asks(addr::kVerbSmallHit, true));
    c.Owner(12, kHitUs + 20'000);
    CHECK(c.Reacts(kWindowSteps - 2));
    CHECK(c.put.empty());
    c.Frames(4);
    CHECK_FALSE(c.Shows());
    CHECK(c.put == std::vector<std::int32_t>{12});
    CHECK_FALSE(c.Asks(addr::kVerbSmallHit, false));
}

TEST_CASE("hit window: another player's hit meanwhile is shown, and the answer to ours after it is not a third") {
    HitCopy c;
    c.Hit();
    CHECK(c.Asks(addr::kVerbSmallHit, true));
    CHECK(c.Reacts(3));
    // Stamped before our DAMAGE can have left: another player's.
    c.Owner(addr::kVerbSmallHit, kHitUs + 30'000);
    c.Frames(2);
    CHECK_FALSE(c.Shows());
    CHECK(c.put == std::vector<std::int32_t>{addr::kVerbSmallHit});
    CHECK(c.t.Totals().hit_windows_yielded == 1);
    c.Owner(addr::kVerbSmallHit, kAnswerUs);
    c.Frames(2);
    CHECK(c.put == std::vector<std::int32_t>{addr::kVerbSmallHit});
    c.Owner(13, kAnswerUs + 300'000);
    c.Frames(2);
    CHECK(c.put == std::vector<std::int32_t>{addr::kVerbSmallHit, 13});
}

TEST_CASE("hit window: two hits of ours are two reactions here, and both answers are left out") {
    HitCopy c;
    c.Hit();
    CHECK(c.Asks(addr::kVerbSmallHit, true));
    CHECK(c.Reacts(15));
    c.Hit(kHitUs + 250'000);
    CHECK(c.Asks(addr::kVerbSmallHit, true));
    CHECK(c.Reacts(2));
    c.Owner(addr::kVerbSmallHit, kAnswerUs);
    CHECK(c.Reacts(8));
    c.Owner(addr::kVerbSmallHit, kAnswerUs + 250'000);
    CHECK(c.Reacts(8));
    CHECK(c.put.empty());
    CHECK(c.Shows());
    CHECK(c.t.Totals().hit_reactions == 2);
    CHECK(c.t.Totals().hit_answers_left == 2);
    // A third of the owner's, with no hit of ours left: another player's.
    c.Owner(addr::kVerbSmallHit, kAnswerUs + 350'000);
    c.Frames(2);
    CHECK(c.put == std::vector<std::int32_t>{addr::kVerbSmallHit});
    CHECK_FALSE(c.Shows());
}

TEST_CASE("hit window: a down or the death of its owner's cuts it at once") {
    for (const std::int32_t verb : {addr::kVerbDownFirst, addr::kInterruptWeakPointHit, addr::kInterruptDie}) {
        HitCopy c;
        c.Hit();
        CHECK(c.Asks(addr::kVerbSmallHit, true));
        c.Owner(verb, kAnswerUs);
        c.Frames(2);
        CHECK(c.put == std::vector<std::int32_t>{verb});
        CHECK_FALSE(c.Shows());
    }
}

TEST_CASE("hit window: both still in the reaction when the time is over: it may end by itself, for a bound") {
    HitCopy c;
    c.Hit();
    CHECK(c.Asks(addr::kVerbSmallHit, true));
    c.Owner(addr::kVerbSmallHit, kAnswerUs);
    CHECK(c.Reacts(kWindowSteps + 10));
    CHECK(c.Shows());
    CHECK(c.Reacts(CoopHitWindow::kFinishSteps));
    CHECK_FALSE(c.Shows());
    CHECK(c.put.empty());  // (the owner's motion again, nothing started over)

    HitCopy d;
    d.Hit();
    CHECK(d.Asks(addr::kVerbSmallHit, true));
    d.Owner(addr::kVerbSmallHit, kAnswerUs);
    CHECK(d.Reacts(20));
    d.Frames(kWindowSteps);  // (ours ended: its AI asks it no more)
    CHECK_FALSE(d.Shows());
    CHECK(d.put.empty());
}

TEST_CASE("hit window: handed to us in the middle of it, its reaction goes on and nothing is started over it") {
    HitCopy c;
    c.t.SetTurns(true);
    CHECK_FALSE(c.Asks(30, true));  // (a move its AI wanted before the hit)
    c.Hit();
    CHECK(c.Asks(addr::kVerbSmallHit, true));
    CHECK(c.Reacts(5));
    c.Publish(Role::owner, 1);
    CHECK_FALSE(c.Shows());
    CHECK(c.Asks(addr::kVerbSmallHit, false));
    c.Frames(5);
    CHECK(c.put.empty());
    CHECK(c.t.Totals().owner_rechosen == 0);
}

TEST_CASE("hit window: the session ends in the middle of it: its reaction goes on, nothing is started over it") {
    HitCopy c;
    c.t.SetTurns(true);
    c.Hit();
    CHECK(c.Asks(addr::kVerbSmallHit, true));
    CHECK(c.Reacts(5));
    (void)c.t.EndSession();
    CHECK_FALSE(c.Shows());
    CHECK(c.t.Totals().session_end_copies == 0);
    CHECK(c.Asks(addr::kVerbSmallHit, false));
    c.Frames(5);
    CHECK(c.put.empty());
}

TEST_CASE("hit window: two hits of one DAMAGE have one answer: the owner's next move after it is not kept waiting") {
    HitCopy c;
    c.Hit();
    CHECK(c.Asks(addr::kVerbSmallHit, true));
    c.Hit(kHitUs + 50'000);
    CHECK(c.Asks(addr::kVerbSmallHit, true));
    CHECK(c.Reacts(5));
    c.Owner(addr::kVerbSmallHit, kAnswerUs);
    CHECK(c.Reacts(5));
    CHECK(c.put.empty());
    c.Owner(13, kAnswerUs + 200'000);
    c.Frames(2);
    CHECK(c.put == std::vector<std::int32_t>{13});
    CHECK_FALSE(c.Shows());
}

TEST_CASE("hit window: another owner, our event, or a boss gone ends it") {
    {
        HitCopy c;
        c.Hit();
        CHECK(c.Asks(addr::kVerbSmallHit, true));
        c.Publish(Role::copy, 3);
        CHECK_FALSE(c.Shows());
    }
    {
        HitCopy c;
        c.Hit();
        CHECK(c.Asks(addr::kVerbSmallHit, true));
        c.t.SetEvent(true);
        c.Frames(1);
        CHECK_FALSE(c.Shows());
    }
    {
        HitCopy c;
        c.Hit();
        CHECK(c.Asks(addr::kVerbSmallHit, true));
        c.t.Publish({});
        CHECK_FALSE(c.Shows());
    }
}

// NEXT2-158 step 3: Morpha taken over between two attacks never attacked again (coop_morpha_ride.h).
namespace {

constexpr std::uint64_t kRideBlock = 0x5000000;

std::uint64_t RideRecord(std::size_t i) {
    return kRideBlock + CoopMorphaRide::addr::kRecords + CoopMorphaRide::addr::kRecordSize * i;
}

// Her actor's blackboard with two native blocks, hers the second.
void WriteMorphaBoard(FakeGuest& g) {
    const auto put = [&g](std::uint64_t at, auto v) { g.Write(at, &v, sizeof v); };
    const auto text = [&g](std::uint64_t at, std::string_view t) { g.Write(at, t.data(), t.size()); };
    put(kActor + CoopMorphaRide::addr::kActorComponents, std::uint64_t{0x5100000});
    put(0x5100000, std::uint64_t{0x5200000});
    put(0x5200000 + CoopMorphaRide::addr::kHolderBlackboard, std::uint64_t{0x5300000});
    put(0x5300000 + CoopMorphaRide::addr::kBlockNameCount, std::int32_t{2});
    put(0x5300000 + CoopMorphaRide::addr::kBlockNames, std::uint64_t{0x5400000});
    put(0x5300000 + CoopMorphaRide::addr::kBlockCount, std::int32_t{2});
    put(0x5300000 + CoopMorphaRide::addr::kBlocks, std::uint64_t{0x5500000});
    put(0x5400000, std::uint64_t{0x5600000});
    put(0x5400008, std::uint64_t{0x5600100});
    text(0x5600000, "SomeOtherBlock");
    text(0x5600100, CoopMorphaRide::kBlockName);
    put(0x5500000, std::uint64_t{0x5700000});
    put(0x5500008, kRideBlock);
}

void SetRide(FakeGuest& g, std::size_t i, std::int32_t state, bool ridden) {
    const std::uint8_t flag = ridden ? 1 : 0;
    g.Write(RideRecord(i) + CoopMorphaRide::addr::kLastState, &state, 4);
    g.Write(RideRecord(i) + CoopMorphaRide::addr::kState, &state, 4);
    g.Write(RideRecord(i) + CoopMorphaRide::addr::kRidden, &flag, 1);
}

Boss Morpha(Role role) {
    Boss b = Phantom(role);
    b.name = "Enemy_DungeonBoss_Morpha";
    b.animation = "Swim";
    b.attacking = false;
    return b;
}

void SetVerb(FakeGuest& g, std::int32_t verb) { g.Write(addr::ActionVerbAt(kBsa, 0), &verb, 4); }

// A copy of her whose owner's last move was `verb`; its own AI last asked `own`.
void MorphaCopyIn(Table& t, FakeGuest& g, std::int32_t verb, std::int32_t own) {
    const std::int32_t brain = 6;
    g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
    WriteMorphaBoard(g);
    auto move = ActionFromRequest(GameRequest(verb, 0));
    REQUIRE(move);
    move->flags = 0;
    t.SetOn(true, true);
    t.SetTurns(true);
    t.Publish({Morpha(Role::copy)});
    CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(own, kNode), true, false));
    t.Receive(kActor, BossBsa{3, 6, move, {}});
    REQUIRE(t.Step(g, false, 0, kMain));
    REQUIRE(t.Step(g, true, kBlock, kMain));
    CHECK_FALSE(t.Step(g, true, 0, kMain));
}

std::string RideText(FakeGuest& g) { return CoopMorphaRide::Text(*CoopMorphaRide::Read(g, kRideBlock)); }

} // namespace

TEST_CASE("Morpha hand-over: made ours between attacks, her stale ride is cleared before her AI chooses") {
    // The run's moves after her last attack, and the ride itself. {owner's move, own ask}: another ask is the
    // re-choice (row 325), the same ask is 'its own AI goes on'.
    for (const std::int32_t verb : {4, 96, 188, 24}) {
        for (const std::int32_t own : {verb, 1}) {
            CAPTURE(verb);
            CAPTURE(own);
            FakeGuest g;
            Table t;
            MorphaCopyIn(t, g, verb, own);
            SetRide(g, 3, 1, true);   // flagged by her copied attack, its tentacle gone since
            SetRide(g, 5, 2, false);  // another one's last message
            t.Publish({Morpha(Role::owner)});
            CHECK(RideText(g) == "3:1r 5:2");
            const auto c = t.Step(g, false, 0, kMain);
            CHECK(RideText(g) == "none");  // before the brain's call runs
            CHECK(c.has_value() == (own != verb));
            if (c) {
                CHECK(c->function == kMain + addr::kSetBrainVerb);
            }
            CHECK(t.Totals().rides_cleared == 1);
            // Once: what her own attack flags from now on is hers.
            SetRide(g, 2, 1, true);
            t.Step(g, true, 0, kMain);
            CHECK(RideText(g) == "2:1r");
        }
    }
}

TEST_CASE("Morpha hand-over: a ride that can go on is kept, a flag left behind another move is not") {
    for (const std::int32_t verb : {24, 4}) {
        CAPTURE(verb);
        FakeGuest g;
        Table t;
        MorphaCopyIn(t, g, verb, 1);
        SetRide(g, 3, 2, true);
        t.Publish({Morpha(Role::owner)});
        t.Step(g, false, 0, kMain);
        CHECK(RideText(g) == (verb == 24 ? "3:2r" : "none"));
        CHECK(t.Totals().rides_kept == (verb == 24 ? 1u : 0u));
    }
}

TEST_CASE("Morpha hand-over: the session's end clears the stale ride too, also when her own AI goes on") {
    for (const std::int32_t own : {4, 1}) {
        CAPTURE(own);
        FakeGuest g;
        Table t;
        MorphaCopyIn(t, g, 4, own);
        SetRide(g, 3, 2, true);
        t.EndSession();
        t.Publish({});
        const auto c = t.Step(g, false, 0, kMain);
        CHECK(RideText(g) == "none");
        CHECK(c.has_value() == (own == 1));
    }
}

TEST_CASE("Morpha hand-over: a copy's records and another boss's memory are left alone") {
    FakeGuest g;
    Table t;
    MorphaCopyIn(t, g, 4, 1);
    SetRide(g, 3, 2, true);
    t.Step(g, false, 0, kMain);
    CHECK(RideText(g) == "3:2r");  // still a copy
    Table other;
    other.SetOn(true, true);
    other.SetTurns(true);
    other.Publish({Phantom(Role::copy)});
    other.Publish({Phantom(Role::owner)});
    other.Step(g, false, 0, kMain);
    CHECK(RideText(g) == "3:2r");
}

TEST_CASE("our Morpha waiting for a ride that cannot start: her AI chooses again after kRideWaitMs of asking, no other wait") {
    // fast: a frame cap of 120 or more; no_ask: the host's menu stands the world still.
    enum class Case { stuck, fast, no_ask, ready, no_flag, other_move, event };
    for (const Case k : {Case::stuck, Case::fast, Case::no_ask, Case::ready, Case::no_flag, Case::other_move,
                         Case::event}) {
        CAPTURE(static_cast<int>(k));
        FakeGuest g;
        const std::int32_t brain = 6;
        g.Write(kBsa + addr::kBsaBrainVerb, &brain, 4);
        WriteMorphaBoard(g);
        Table t;
        t.SetOn(true, true);
        t.SetTurns(true);
        t.Publish({Morpha(Role::owner)});
        if (k == Case::event) {
            t.SetEvent(true);
        }
        SetVerb(g, k == Case::other_move ? 4 : 24);
        SetRide(g, 3, k == Case::ready ? 2 : 1, k != Case::no_flag);
        SetRide(g, 5, 2, false);
        int calls = 0;
        std::uint64_t at = 0;
        std::uint64_t now = 1000;
        t.SetClock([&now] { return now; });
        const std::uint64_t frame = k == Case::fast ? 5 : 16;
        while (now <= 1000 + Table::kRideWaitMs + 10 * frame) {
            now += frame;
            if (k != Case::no_ask) {
                CHECK_FALSE(t.OnActionVerb(kBsa, GameRequest(k == Case::other_move ? 4 : 24, kNode), false, false));
            }
            if (const auto c = t.Step(g, false, 0, kMain); c && c->function == kMain + addr::kSetBrainVerb) {
                ++calls;
                at = now;
                t.Step(g, true, 0, kMain);
            }
        }
        const bool frees = k == Case::stuck || k == Case::fast;
        CHECK(calls == (frees ? 1 : 0));
        CHECK(t.Totals().rides_stuck == (frees ? 1u : 0u));
        if (frees) {
            CHECK(at - 1000 >= Table::kRideWaitMs);
            CHECK(RideText(g) == "none");
        }
    }
}

TEST_CASE("Phantom Ganon's painting ride is known by its move: 'Wait' in it is not stuck after 3 s, other waits are (PR 497)") {
    CHECK_FALSE(RidesByMove("Enemy_DungeonBoss_Morpha", 12, 40));
    CHECK_FALSE(RidesByMove("Enemy_DungeonBoss_PhantomGanon", 14, 40));  // his ball half: no ride
    CHECK_FALSE(RidesByMove("Enemy_DungeonBoss_PhantomGanon", 12, std::nullopt));
    struct Case {
        const char* held;
        std::int32_t verb;
        std::int32_t brain;
        bool freed;
    };
    for (const Case& k : {Case{"Wait", 40, 12, false}, Case{"RideJumpAttack_End", 96, 12, false}, Case{"Wait", 103, 12, true},
                          Case{"Wait", 40, 14, true}}) {
        CAPTURE(k.held);
        CAPTURE(k.verb);
        CAPTURE(k.brain);
        FakeGuest g;
        g.Write(kBsa + addr::kBsaBrainVerb, &k.brain, 4);
        SetVerb(g, k.verb);
        Table t;
        t.SetOn(true, true);
        Boss b = Phantom(Role::copy, 5.0f);
        b.animation = k.held;
        b.attacking = false;
        t.Publish({b});
        t.Receive(kActor, BossBsa{3, k.brain, std::nullopt, {}});
        while (t.Step(g, false, 0, kMain)) {
            CHECK_FALSE(t.Step(g, true, 0, kMain));
        }
        b.role = Role::owner;
        b.owner = 1;
        for (std::uint64_t i = 0; i < Table::kTakeoverStillSteps + 60; ++i) {
            t.Publish({b});
            if (t.Step(g, false, 0, kMain)) {
                t.OnBrainVerb(kBsa, k.brain, true, true);
                t.Step(g, true, 0, kMain);
            }
        }
        CHECK((t.Totals().takeover_stuck != 0) == k.freed);
    }
}

// ganon-stands-still-580: the bounce word on him makes his own Life step ask InterruptGuard again and again, which cut
// his attacks. That one ask is left out while his tail is closed; nothing else, and not at any other time.
TEST_CASE("native boss: Ganon's guard move is left out only while his tail is closed") {
    const auto now_ms = [] {
        return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::steady_clock::now().time_since_epoch())
                                              .count());
    };
    for (const Role role : {Role::owner, Role::copy}) {
        CoopBossTail::TheTail().Forget();
        Table t;
        t.SetOn(true, true);
        Boss ganon = Gohma(role);
        ganon.name = std::string{CoopBossTail::kBoss};
        t.Publish({ganon});
        const auto ask = [&](std::int32_t verb, std::uint64_t* answer) {
            return t.OnActionVerb(kBsa, GameRequest(verb, kNode), true, false, std::nullopt, nullptr, answer);
        };
        std::uint64_t answer = addr::kActionSlotBusy;
        if (role == Role::owner) CHECK_FALSE(ask(addr::kInterruptGuard, &answer));  // no fight of ours: the game's own
        CoopBossTail::Tail::Look look{0x1000, 0x2000, 36, false, false, false, true, true};
        CoopBossTail::TheTail().See(look, now_ms());
        REQUIRE(CoopBossTail::TailNow() == CoopBossTail::State::closed);
        CHECK(ask(addr::kInterruptGuard, &answer));
        CHECK(answer == addr::kActionTaken);
        if (role == Role::owner) CHECK_FALSE(ask(114, &answer));  // his jump attack
        CoopBossTail::TheTail().Forget();
        if (role == Role::owner) CHECK_FALSE(ask(addr::kInterruptGuard, &answer));
    }
}

