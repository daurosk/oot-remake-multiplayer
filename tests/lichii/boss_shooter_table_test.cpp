// SPDX-License-Identifier: GPL-3.0-or-later
// Rows 222 and 286: the table that makes the owner's boss shots on a copy (coop_boss_shooter_table.h), with a fake
// guest memory.
#include <doctest/doctest.h>

#include <cstring>
#include <map>
#include <vector>

#include "coop_boss_shooter_table.h"

using namespace CoopBossShooter;

namespace {

constexpr std::uint64_t kMain = 0x8000000;
constexpr std::uint64_t kBoss = 0x1000000;
constexpr std::uint64_t kShooter = 0x1100000;
constexpr std::uint64_t kParams = 0x2000000;  // the game's own node's params (stack in the game)
constexpr std::uint64_t kBlock = 0x3000000;   // our block (the game's malloc)
constexpr std::uint32_t kLightBall = 0x22c6d8cd;  // Phantom Ganon's (reports/row-286-wake.md)
constexpr std::uint32_t kOther = 0x1234;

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
    // The boss's shooter as the game links it: [[actor + 0x270] + 0x3d8], whose maker at +0x18 is the actor.
    void Boss(std::uint64_t actor, std::uint64_t shooter) {
        Put<std::uint64_t>(actor + addr::kActorComponents, actor + 0x800);
        Put<std::uint64_t>(actor + 0x800 + addr::kComponentShooter, shooter);
        Put<std::uint64_t>(shooter + addr::kShooterOwner, actor);
    }
    // A prepare params block the boss's node built: key, the asked index and a tail word.
    void Prepare(std::uint64_t at, std::uint32_t key, std::int32_t asked, float x) {
        Put<std::uint32_t>(at + addr::kPrepareKey, key);
        Put<std::int32_t>(at + addr::kPrepareIndex, asked);
        Put<float>(at + addr::kPrepareTail, x);
        Put<std::uint64_t>(at + 0x40, at + 0x100);  // a pointer into itself (rebased on a copy)
    }
    std::map<std::uint64_t, std::uint8_t> bytes;
};

Reader ReaderOf(FakeGuest& g) {
    return [&g](std::uint64_t a, void* out, std::size_t n) { return g.Read(a, out, n); };
}

std::vector<Member> Part(Role role, std::uint8_t owner = 2) { return {Member{kBoss, role, owner, "Boss_Test"}}; }

// The game's own AI calls prepare (as the wrap sees it); returns the table's answer, and runs phase 1 with
// `answer` when the call ran.
Answer OwnPrepare(Table& t, FakeGuest& g, std::uint32_t key, std::uint64_t answer, std::uint64_t now_ms,
                  bool module_call = false) {
    g.Prepare(kParams, key, -1, 8.5f);
    Seen seen;
    const Answer a = t.OnCall(ReaderOf(g), Kind::prepare, kShooter, kParams, 0, module_call, &seen);
    if (!a.skip) {
        t.OnDone(seen, answer, now_ms);
    }
    return a;
}

Shots List(std::uint32_t seq, std::vector<Shot> recent) { return Shots{seq, std::move(recent)}; }

Shot PrepareShot(std::uint32_t seq, std::uint32_t key, std::int32_t index) {
    Shot s;
    s.seq = seq;
    s.kind = Kind::prepare;
    s.key = key;
    s.asked = -1;
    s.index = index;
    float x = 3.25f;
    std::memcpy(s.tail.data(), &x, sizeof x);
    return s;
}

Shot ShootShot(std::uint32_t seq, std::uint32_t key, std::int32_t index) {
    Shot s;
    s.seq = seq;
    s.kind = Kind::shoot;
    s.key = key;
    s.asked = index;
    s.index = index;
    return s;
}

}  // namespace

TEST_CASE("boss shooter table: the owner keeps the calls its game took, 3 s each, and sends seq 0 too") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::owner, 1));
    REQUIRE(t.OwnerShots(kBoss, 100));
    CHECK(t.OwnerShots(kBoss, 100)->seq == 0);  // an owner that shares shots, none yet
    CHECK_FALSE(OwnPrepare(t, g, kLightBall, 2, 1000).skip);
    CHECK_FALSE(OwnPrepare(t, g, kLightBall, ~std::uint64_t{0}, 1100).skip);  // refused by the game: not sent
    const auto shots = t.OwnerShots(kBoss, 1200);
    REQUIRE(shots);
    CHECK(shots->seq == 1);
    REQUIRE(shots->recent.size() == 1);
    CHECK(shots->recent[0].index == 2);
    CHECK(shots->recent[0].asked == -1);
    CHECK(shots->recent[0].key == kLightBall);
    float x = 0;
    std::memcpy(&x, shots->recent[0].tail.data(), sizeof x);
    CHECK(x == 8.5f);
    CHECK(t.GetCounts().owner_kept == 1);
    CHECK(t.GetCounts().owner_refused == 1);
    // Older than kKeepMs: only the seq goes out.
    const auto later = t.OwnerShots(kBoss, 1000 + Table::kKeepMs + 1);
    REQUIRE(later);
    CHECK(later->seq == 1);
    CHECK(later->recent.empty());
    // Not a boss part of the list (an enemy, a bullet's own shooter): nothing read, nothing kept.
    CHECK_FALSE(t.OwnerShots(kBoss + 0x10, 1200));
}

TEST_CASE("boss shooter table: a copy's own AI shoots until the owner's list comes, then it is answered") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    CHECK_FALSE(OwnPrepare(t, g, kLightBall, 1, 100).skip);  // an older owner: today's behaviour
    CHECK(t.GetCounts().copy_own_ran == 1);
    CHECK_FALSE(t.OwnerShots(kBoss, 100));  // a copy sends none
    t.Receive(kBoss, List(0, {}));
    const Answer a = OwnPrepare(t, g, kLightBall, 1, 200);
    CHECK(a.skip);
    CHECK(static_cast<std::int32_t>(a.x0) == -1);  // the game's "no record free"
    Seen seen;
    const Answer shoot = t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen);
    CHECK(shoot.skip);
    CHECK(shoot.x0 == 0);  // false
    CHECK(t.GetCounts().copy_skipped == 2);
    // A module call that is not our caller's (the native boss sync's brain call, inside which the AI shoots) is a
    // copy's own call too.
    CHECK(OwnPrepare(t, g, kLightBall, 1, 300, true).skip);
}

TEST_CASE("boss shooter table: the owner's prepare runs on a copy over its own node's block") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    OwnPrepare(t, g, kLightBall, 0, 100);  // this game's AI built the key's block once
    t.Receive(kBoss, List(4, {}));
    t.Receive(kBoss, List(5, {PrepareShot(5, kLightBall, 2)}));
    auto call = t.Step(g, false, 0, kMain, 1000);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kMalloc);
    CHECK(call->x[0] == kBlockSize);
    call = t.Step(g, true, kBlock, kMain, 1000);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kPrepare);
    CHECK(call->x[0] == kShooter);
    CHECK(call->x[1] == kBlock);
    CHECK(g.Get<std::uint32_t>(kBlock + addr::kPrepareKey) == kLightBall);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kPrepareIndex) == -1);  // what the owner's caller asked
    CHECK(g.Get<float>(kBlock + addr::kPrepareTail) == 3.25f);       // the owner's place
    CHECK(g.Get<std::uint64_t>(kBlock + 0x40) == kBlock + 0x100);    // rebased into our block
    // The game runs it: the wrap lets our caller's call through.
    Seen seen;
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::prepare, kShooter, kBlock, 0, true, &seen).skip);
    CHECK_FALSE(seen.valid);  // not an owner's own call: nothing kept
    call = t.Step(g, true, 7, kMain, 1000);  // the game took record 7
    CHECK_FALSE(call);
    CHECK(t.GetCounts().made == 1);
    // The owner's shoot of its record 2 names ours, 7.
    t.Receive(kBoss, List(6, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, 2)}));
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    {
        Seen own;
        // This game's AI built the shoot block before the owner's came (a copy keeps templates of skipped calls).
        CHECK(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &own).skip);
    }
    call = t.Step(g, false, 0, kMain, 1100);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kShoot);
    CHECK(call->x[1] == kBlock + addr::kPrepareSize);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kPrepareSize + addr::kShootIndex) == 7);
    CHECK_FALSE(t.Step(g, true, 1, kMain, 1100));
    CHECK(t.GetCounts().made == 2);
}

TEST_CASE("boss shooter table: an owner's shot with no block here waits, then counts as no template") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    t.Receive(kBoss, List(1, {}));
    t.Receive(kBoss, List(2, {PrepareShot(2, kOther, 0)}));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1000));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1000 + Table::kWaitMs - 1));
    CHECK(t.GetCounts().no_template == 0);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1000 + Table::kWaitMs));
    CHECK(t.GetCounts().no_template == 1);
}

TEST_CASE("boss shooter table: on a hand-over, a record prepared and never shot is put back with the game's sleep") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    OwnPrepare(t, g, kLightBall, 0, 100);
    t.Receive(kBoss, List(1, {}));
    t.Receive(kBoss, List(2, {PrepareShot(2, kLightBall, 4)}));
    REQUIRE(t.Step(g, false, 0, kMain, 1000));               // malloc
    REQUIRE(t.Step(g, true, kBlock, kMain, 1000));           // prepare
    CHECK_FALSE(t.Step(g, true, 9, kMain, 1000));            // record 9 taken, not shot yet
    t.Publish(Part(Role::owner, 1));                         // ours now
    auto call = t.Step(g, false, 0, kMain, 1100);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kSleep);
    CHECK(call->x[0] == kShooter);
    CHECK(call->x[1] == kLightBall);
    CHECK(static_cast<std::int32_t>(call->x[2]) == 9);
    // Our own put-back runs through the wrap and is not sent as the new owner's.
    Seen seen;
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::sleep, kShooter, kLightBall, 9, true, &seen).skip);
    CHECK_FALSE(seen.valid);
    CHECK_FALSE(t.Step(g, true, 1, kMain, 1100));
    CHECK(t.GetCounts().put_back == 1);
    CHECK(t.OwnerShots(kBoss, 1100)->seq == 0);  // the new owner counts from 0
    // The new owner's own AI shoots and sends.
    CHECK_FALSE(OwnPrepare(t, g, kLightBall, 1, 1200).skip);
    CHECK(t.OwnerShots(kBoss, 1200)->seq == 1);
}

TEST_CASE("boss shooter table: a part whose shooter is gone drops its queue") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    OwnPrepare(t, g, kLightBall, 0, 100);
    t.Receive(kBoss, List(1, {}));
    t.Receive(kBoss, List(3, {PrepareShot(2, kLightBall, 0), PrepareShot(3, kLightBall, 1)}));
    g.Put<std::uint64_t>(kShooter + addr::kShooterOwner, kBoss + 0x10);  // the record went to another actor
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1000));
    CHECK(t.GetCounts().dropped == 2);
    CHECK(t.GetCounts().made == 0);
}

TEST_CASE("boss shooter table: off, nothing is read or answered") {
    Table t;
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    t.Receive(kBoss, List(1, {}));
    CHECK_FALSE(OwnPrepare(t, g, kLightBall, 0, 100).skip);
    CHECK_FALSE(t.OwnerShots(kBoss, 100));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 100));
}

namespace {

Writer WriterOf(FakeGuest& g) {
    return [&g](std::uint64_t a, const void* in, std::size_t n) { return g.Write(a, in, n); };
}

// A copy that has made the owner's prepare of kLightBall (the owner's record 2 is our record 7).
void CopyWithPrepared(Table& t, FakeGuest& g) {
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    OwnPrepare(t, g, kLightBall, 0, 100);  // the key's block (refused or run: an older owner's time)
    t.Receive(kBoss, List(4, {}));
    t.Receive(kBoss, List(5, {PrepareShot(5, kLightBall, 2)}));
    REQUIRE(t.Step(g, false, 0, kMain, 1000));      // malloc
    REQUIRE(t.Step(g, true, kBlock, kMain, 1000));  // prepare
    REQUIRE_FALSE(t.Step(g, true, 7, kMain, 1000)); // record 7
}

}  // namespace

TEST_CASE("twinrova-fix-222: a copy's own prepare takes the record made for the owner, once") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    // Its Prepare node stores what prepare answers when >= 0 (main+0x28500cc): our record 7, so its AI goes on.
    Answer a = OwnPrepare(t, g, kLightBall, 0, 1010);
    CHECK(a.skip);
    CHECK(static_cast<std::int32_t>(a.x0) == 7);
    CHECK(t.GetCounts().own_given == 1);
    // The same record is not given twice; another key gets none.
    a = OwnPrepare(t, g, kLightBall, 0, 1020);
    CHECK(a.skip);
    CHECK(static_cast<std::int32_t>(a.x0) == -1);
    a = OwnPrepare(t, g, kOther, 0, 1030);
    CHECK(static_cast<std::int32_t>(a.x0) == -1);
    CHECK(t.GetCounts().own_given == 1);
}

TEST_CASE("twinrova-fix-222: a copy's own shoot carries the owner's next shoot of that key") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    Shot shoot = ShootShot(6, kLightBall, 2);
    float y = 4.5f;
    std::memcpy(shoot.tail.data() + 0x10, &y, sizeof y);
    t.Receive(kBoss, List(6, {PrepareShot(5, kLightBall, 2), shoot}));
    // This game's AI reaches its Shoot node: its own params, the node's own key and record.
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    g.Put<std::int32_t>(kParams + addr::kShootIndex, 3);
    Seen seen;
    const Answer a = t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, WriterOf(g));
    CHECK_FALSE(a.skip);  // the game's own shoot runs ...
    CHECK(seen.carry);
    CHECK(g.Get<std::int32_t>(kParams + addr::kShootIndex) == 7);            // ... of our record for the owner's 2
    CHECK(g.Get<float>(kParams + addr::kShootTail + 0x10) == 4.5f);          // at the owner's place
    t.OnDone(seen, 1, 1040);
    CHECK(t.GetCounts().made == 2);
    CHECK(t.GetCounts().own_carried == 1);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1050));  // made once: nothing left for our caller
    CHECK(t.GetCounts().no_template == 0);
    // The record is shot: the copy's next own prepare gets no stale record.
    CHECK(static_cast<std::int32_t>(OwnPrepare(t, g, kLightBall, 0, 1060).x0) == -1);
}

TEST_CASE("twinrova-fix-222: with no shoot block yet, the owner's shoot is made by its copy's own call, not lost") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);  // no shoot block was ever kept here (its AI never reached its Shoot node before)
    t.Receive(kBoss, List(6, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, 2)}));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1100));  // waits for a block
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    Seen seen;
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, WriterOf(g)).skip);
    t.OnDone(seen, 1, 1200);
    CHECK(t.GetCounts().own_carried == 1);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1100 + Table::kWaitMs + 1));
    CHECK(t.GetCounts().no_template == 0);
}

TEST_CASE("twinrova-fix-222: a record our caller shot for the owner answers the copy's own shoot of it") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    g.Put<std::int32_t>(kParams + addr::kShootIndex, 7);
    {
        Seen own;  // the shoot block, kept from an earlier refused call (no owner's shoot queued then)
        CHECK(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &own, WriterOf(g)).skip);
    }
    t.Receive(kBoss, List(6, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, 2)}));
    auto call = t.Step(g, false, 0, kMain, 1100);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kShoot);
    // While our caller's shoot is in flight, the copy's own shoot does not take the same one.
    Seen seen;
    CHECK(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, WriterOf(g)).skip);
    CHECK_FALSE(seen.carry);
    CHECK_FALSE(t.Step(g, true, 1, kMain, 1100));  // the game shot it
    const Answer a = t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, WriterOf(g));
    CHECK(a.skip);
    CHECK(a.x0 == 1);  // as the game answered ours: its AI goes on as the owner's did
    CHECK(t.GetCounts().own_shot == 1);
    // Once only.
    CHECK(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, WriterOf(g)).x0 == 0);
}

TEST_CASE("twinrova-fix-222: only a copy's own shoot writes, only the shot's key, record and place") {
    std::vector<std::pair<std::uint64_t, std::size_t>> wrote;
    FakeGuest g;
    const Writer write = [&wrote, &g](std::uint64_t a, const void* in, std::size_t n) {
        wrote.emplace_back(a, n);
        return g.Write(a, in, n);
    };
    g.Boss(kBoss, kShooter);
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    g.Put<std::int32_t>(kParams + addr::kShootIndex, 3);
    Seen seen;
    {
        // The owner's own calls, and a copy's before the owner's list (an older owner): never written.
        Table owner;
        owner.SetOn(true);
        owner.Publish(Part(Role::owner, 1));
        CHECK_FALSE(owner.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, write).skip);
        Table early;
        early.SetOn(true);
        early.Publish(Part(Role::copy));
        CHECK_FALSE(early.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, write).skip);
        CHECK(wrote.empty());
    }
    Table t;
    t.SetOn(true);
    CopyWithPrepared(t, g);
    t.Receive(kBoss, List(6, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, 2)}));
    // A copy's own prepare takes the owner's record by its answer alone.
    CHECK(OwnPrepare(t, g, kLightBall, 0, 1010).skip);
    CHECK(wrote.empty());
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, write).skip);
    CHECK(seen.carry);
    REQUIRE(wrote.size() == 3);
    CHECK(wrote[0] == std::pair<std::uint64_t, std::size_t>{kParams + addr::kShootKey, 4});
    CHECK(wrote[1] == std::pair<std::uint64_t, std::size_t>{kParams + addr::kShootIndex, 4});
    CHECK(wrote[2] == std::pair<std::uint64_t, std::size_t>{kParams + addr::kShootTail, kShootTailSize});
}

// twinrova-222 (rows 222, 286): who holds a record at a hand-over. The Prepare node (update main+0x2850170) asks again
// only while it has no record; with one it waits for the game's ready check (main+0x2eb4460: the record awake), which
// the sleep ends.
TEST_CASE("twinrova-222: made ours, the record our own AI holds stays with it, the rest is put back") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);  // our record 7 for the owner's 2
    // A second owner's prepare, made too, not given to our AI.
    t.Receive(kBoss, List(6, {PrepareShot(5, kLightBall, 2), PrepareShot(6, kLightBall, 3)}));
    REQUIRE(t.Step(g, false, 0, kMain, 1000));
    REQUIRE_FALSE(t.Step(g, true, 8, kMain, 1000));  // record 8
    REQUIRE(static_cast<std::int32_t>(OwnPrepare(t, g, kLightBall, 0, 1010).x0) == 7);  // our node holds 7
    t.Publish(Part(Role::owner, 1), 1100);  // a stun by our Link: ours now
    auto call = t.Step(g, false, 0, kMain, 1100);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kSleep);
    CHECK(static_cast<std::int32_t>(call->x[2]) == 8);  // only the one nobody holds
    CHECK_FALSE(t.Step(g, true, 1, kMain, 1100));       // and nothing more: 7 is not slept
    CHECK(t.GetCounts().put_back == 1);
    CHECK(t.GetCounts().kept_given == 1);
    // Our own AI's Shoot node shoots 7: it runs and is sent as the new owner's.
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    g.Put<std::int32_t>(kParams + addr::kShootIndex, 7);
    Seen seen;
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, WriterOf(g)).skip);
    t.OnDone(seen, 1, 1200);
    const auto mine = t.OwnerShots(kBoss, 1200);
    REQUIRE(mine);
    // twinrova-286: our first list holds the kept record's prepare (ours: 7, the old owner's place), then its shoot.
    REQUIRE(mine->recent.size() == 2);
    CHECK(mine->recent[0].kind == Kind::prepare);
    CHECK(mine->recent[0].index == 7);
    CHECK(mine->recent[0].asked == -1);
    float x = 0;
    std::memcpy(&x, mine->recent[0].tail.data(), sizeof x);
    CHECK(x == 3.25f);
    CHECK(mine->recent[1].kind == Kind::shoot);
    CHECK(mine->recent[1].asked == 7);
    CHECK(t.GetCounts().kept_sent == 1);
    // Shot: handed on again, nothing of ours is left to put back.
    t.Publish(Part(Role::copy, 3));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1300));
    CHECK(t.GetCounts().own_put_back == 0);
}

TEST_CASE("twinrova-222: a kept record our AI never shoots goes back when the part is handed on") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    REQUIRE(static_cast<std::int32_t>(OwnPrepare(t, g, kLightBall, 0, 1010).x0) == 7);
    t.Publish(Part(Role::owner, 1));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1100));  // 7 kept
    t.Publish(Part(Role::copy, 3));                  // handed on before our AI shot it
    // boss-3p G3: our node may still hold it: it waits kOrphanMs for the new owner's prepare of that key.
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1200));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1200 + Table::kOrphanMs - 1));
    const auto call = t.Step(g, false, 0, kMain, 1200 + Table::kOrphanMs);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kSleep);
    CHECK(static_cast<std::int32_t>(call->x[2]) == 7);
    CHECK_FALSE(t.Step(g, true, 1, kMain, 1200));
    CHECK(t.GetCounts().own_put_back == 1);
}

TEST_CASE("twinrova-222: handed to another player, our own AI's prepared and unshot records are put back") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::owner, 1));
    CHECK_FALSE(OwnPrepare(t, g, kLightBall, 3, 100).skip);  // record 3: shot below
    CHECK_FALSE(OwnPrepare(t, g, kLightBall, 4, 110).skip);  // record 4: never shot
    CHECK_FALSE(OwnPrepare(t, g, kOther, 0, 120).skip);      // record 0 of another key: slept below
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    g.Put<std::int32_t>(kParams + addr::kShootIndex, 3);
    Seen seen;
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen).skip);
    t.OnDone(seen, 1, 130);
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::sleep, kShooter, kOther, 0, false, &seen).skip);
    t.OnDone(seen, 1, 140);
    t.Publish(Part(Role::copy, 2));  // the owner is now player 2
    // boss-3p G3: our node may hold 4: it waits kOrphanMs for the new owner's prepare of that key, unclaimed it goes.
    CHECK_FALSE(t.Step(g, false, 0, kMain, 200));
    auto call = t.Step(g, false, 0, kMain, 200 + Table::kOrphanMs);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kSleep);
    CHECK(call->x[1] == kLightBall);
    CHECK(static_cast<std::int32_t>(call->x[2]) == 4);
    // Our put-back runs through the wrap as our caller's and is not counted as a copy's own call.
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::sleep, kShooter, kLightBall, 4, true, &seen).skip);
    CHECK_FALSE(t.Step(g, true, 1, kMain, 200));
    CHECK(t.GetCounts().own_put_back == 1);
    CHECK(t.GetCounts().copy_skipped == 0);
}

TEST_CASE("boss-3p G3: a gap in the owner's list (still a copy) keeps the record our AI was given for the owner") {
    // Before: put back, so our node waited on a sleeping record for good (nothing re-enters it while the owner's
    // move goes on). Now the owner's open prepare of that key takes it and our node shoots it for the owner.
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    REQUIRE(static_cast<std::int32_t>(OwnPrepare(t, g, kLightBall, 0, 1010).x0) == 7);
    t.Receive(kBoss, List(40, {PrepareShot(40, kLightBall, 5)}));  // seq 6 to 39 never came
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1100));  // no sleep of 7, and no prepare made: 5 is our 7
    CHECK(t.GetCounts().put_back == 0);
    CHECK(t.GetCounts().orphan_taken == 1);
    t.Receive(kBoss, List(41, {PrepareShot(40, kLightBall, 5), ShootShot(41, kLightBall, 5)}));
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    g.Put<std::int32_t>(kParams + addr::kShootIndex, 7);
    Seen seen;
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, WriterOf(g)).skip);
    CHECK(seen.carry);
    CHECK(g.Get<std::int32_t>(kParams + addr::kShootIndex) == 7);
    t.OnDone(seen, 1, 1200);
    CHECK(t.GetCounts().own_carried == 1);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1200 + Table::kOrphanMs));  // nothing left to put back
}

// twinrova-286 (row 286 rest): attacks not seen on a copy with no hand-over, and a new owner's first shot of a kept
// record. Each case fails on 0d0ce2a17.
namespace {

// A copy with the key's prepare block, started on an empty list at seq `seq`.
void StartedCopy(Table& t, FakeGuest& g, std::uint32_t seq) {
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    OwnPrepare(t, g, kLightBall, 0, 100);
    t.Receive(kBoss, List(seq, {}));
}

// Our caller's next call, run by the game with `result` (the malloc first, when asked).
std::optional<CoopPuppet::Call> RunNext(Table& t, FakeGuest& g, std::uint64_t result, std::uint64_t now_ms) {
    auto call = t.Step(g, false, 0, kMain, now_ms);
    if (call && call->function == kMain + addr::kMalloc) {
        call = t.Step(g, true, kBlock, kMain, now_ms);
    }
    if (call) {
        t.Step(g, true, result, kMain, now_ms);
    }
    return call;
}

}  // namespace

TEST_CASE("twinrova-286: a copy that comes while the owner holds a bullet awake makes it, then its shoot") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    OwnPrepare(t, g, kLightBall, 0, 100);
    // The owner's first list here: its prepare of record 2 (seq 4, still open), before it an older shot.
    t.Receive(kBoss, List(4, {ShootShot(3, kOther, 0), PrepareShot(4, kLightBall, 2)}));
    auto call = RunNext(t, g, 7, 1000);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kPrepare);  // made: our record 7
    CHECK(t.GetCounts().open_made == 1);
    // Its shoot of record 2 now finds ours.
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    {
        Seen own;
        t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &own);  // this game's shoot block
    }
    t.Receive(kBoss, List(5, {ShootShot(3, kOther, 0), PrepareShot(4, kLightBall, 2), ShootShot(5, kLightBall, 2)}));
    call = RunNext(t, g, 1, 1100);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kShoot);
    CHECK(g.Get<std::int32_t>(kBlock + addr::kPrepareSize + addr::kShootIndex) == 7);
    CHECK(t.GetCounts().made == 2);
    CHECK(t.GetCounts().not_prepared == 0);
}

TEST_CASE("twinrova-286: a new owner's first shot of a kept record is made on the copies") {
    // The new owner: our AI held record 7 (the old owner's 2) when the part was made ours; it shoots it.
    Table owner;
    owner.SetOn(true);
    FakeGuest og;
    CopyWithPrepared(owner, og);
    REQUIRE(static_cast<std::int32_t>(OwnPrepare(owner, og, kLightBall, 0, 1010).x0) == 7);
    owner.Publish(Part(Role::owner, 1), 1100);
    og.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    og.Put<std::int32_t>(kParams + addr::kShootIndex, 7);
    Seen seen;
    owner.OnCall(ReaderOf(og), Kind::shoot, kShooter, kParams, 0, false, &seen);
    owner.OnDone(seen, 1, 1200);
    const auto list = owner.OwnerShots(kBoss, 1200);
    REQUIRE(list);
    // A third game (or the old owner): a copy of player 1 from now on, its first list from player 1.
    Table copy;
    copy.SetOn(true);
    FakeGuest cg;
    StartedCopy(copy, cg, 0);
    {
        Seen own;
        cg.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
        copy.OnCall(ReaderOf(cg), Kind::shoot, kShooter, kParams, 0, false, &own);  // its shoot block
    }
    copy.Publish(Part(Role::copy, 1));  // the owner is player 1 now
    copy.Receive(kBoss, *list);
    auto call = RunNext(copy, cg, 5, 1300);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kPrepare);
    CHECK(cg.Get<float>(kBlock + addr::kPrepareTail) == 3.25f);  // the old owner's place
    call = RunNext(copy, cg, 1, 1300);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kShoot);
    CHECK(cg.Get<std::int32_t>(kBlock + addr::kPrepareSize + addr::kShootIndex) == 5);  // our record for its 7
    CHECK(copy.GetCounts().made == 2);
    CHECK(copy.GetCounts().not_prepared == 0);
}

TEST_CASE("twinrova-286: a copy's own prepare carries the owner's, with no prepare block here") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    t.Receive(kBoss, List(1, {}));
    t.Receive(kBoss, List(2, {PrepareShot(2, kLightBall, 4)}));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1000));  // no block: our caller cannot make it
    // This game's AI reaches its Prepare node: its own params carry the owner's asked record and place.
    g.Prepare(kParams, kLightBall, 3, 8.5f);
    Seen seen;
    const Answer a = t.OnCall(ReaderOf(g), Kind::prepare, kShooter, kParams, 0, false, &seen, WriterOf(g));
    CHECK_FALSE(a.skip);  // the game's own prepare runs
    CHECK(seen.carry);
    CHECK(g.Get<std::int32_t>(kParams + addr::kPrepareIndex) == -1);  // what the owner's caller asked
    CHECK(g.Get<float>(kParams + addr::kPrepareTail) == 3.25f);       // the owner's place
    t.OnDone(seen, 9, 1010);                                           // the node holds record 9
    CHECK(t.GetCounts().prepare_carried == 1);
    CHECK(t.GetCounts().made == 1);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1000 + Table::kWaitMs + 1));  // nothing left: no "no template"
    CHECK(t.GetCounts().no_template == 0);
    // The owner's shoot of its 4 is ours, 9, carried by the node's own shoot.
    t.Receive(kBoss, List(3, {PrepareShot(2, kLightBall, 4), ShootShot(3, kLightBall, 4)}));
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    g.Put<std::int32_t>(kParams + addr::kShootIndex, 9);
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, WriterOf(g)).skip);
    CHECK(seen.carry);
    CHECK(g.Get<std::int32_t>(kParams + addr::kShootIndex) == 9);
    t.OnDone(seen, 1, 1100);
    CHECK(t.GetCounts().own_carried == 1);
    CHECK(t.GetCounts().made == 2);
    // Not given twice: the node holds it already.
    CHECK(static_cast<std::int32_t>(OwnPrepare(t, g, kLightBall, 0, 1200).x0) == -1);
}

TEST_CASE("twinrova-286: a shoot with no block waits off the queue for our own AI, the next prepare goes on") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);  // our 7 for the owner's 2; no shoot block here
    t.Receive(kBoss,
              List(7, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, 2), PrepareShot(7, kLightBall, 3)}));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1100));  // waits for a block
    // After kWaitMs it is parked (we hold its record), and the owner's next prepare is made.
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1100 + Table::kWaitMs));
    CHECK(t.GetCounts().parked == 1);
    auto call = RunNext(t, g, 8, 1100 + Table::kWaitMs);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kPrepare);
    CHECK(t.GetCounts().no_template == 0);
    // Our own AI, given 7, reaches its Shoot node: it carries the parked shoot.
    REQUIRE(static_cast<std::int32_t>(OwnPrepare(t, g, kLightBall, 0, 2700).x0) == 7);
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    g.Put<std::int32_t>(kParams + addr::kShootIndex, 7);
    Seen seen;
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, WriterOf(g)).skip);
    REQUIRE(seen.carry);
    CHECK(seen.owner.seq == 6);
    t.OnDone(seen, 1, 2800);
    CHECK(t.GetCounts().own_carried == 1);
    CHECK(t.GetCounts().made == 3);
}

TEST_CASE("twinrova-286: a parked shoot not carried in kKeepMs counts as no template") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    t.Receive(kBoss, List(6, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, 2)}));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1100));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1100 + Table::kWaitMs));  // parked
    CHECK(t.GetCounts().parked == 1);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1100 + Table::kWaitMs + Table::kKeepMs));
    CHECK(t.GetCounts().no_template == 0);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1100 + Table::kWaitMs + Table::kKeepMs + 1));
    CHECK(t.GetCounts().no_template == 1);
}

TEST_CASE("twinrova-286: a shoot that asks the first record ends the record we hold for it") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);  // our 7 for the owner's 2
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    {
        Seen own;
        t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &own);  // the shoot block
    }
    t.Receive(kBoss, List(6, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, -1)}));
    REQUIRE(RunNext(t, g, 1, 1100));
    CHECK(t.GetCounts().made == 2);
    // 7 is shot: our own AI's next prepare is not given it.
    CHECK(static_cast<std::int32_t>(OwnPrepare(t, g, kLightBall, 0, 1200).x0) == -1);
}

TEST_CASE("boss-3p G2: the session ends: records prepared for the old owner go back, the one our AI holds stays") {
    // boss-3p-audit G2: Publish({}) at the session's end dropped every copy part with its held records awake for
    // good (the queue that would sleep them gone): our own AI found no free record and the boss stopped shooting.
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);  // our record 7 for the owner's 2
    t.Receive(kBoss, List(6, {PrepareShot(5, kLightBall, 2), PrepareShot(6, kLightBall, 3)}));
    REQUIRE(t.Step(g, false, 0, kMain, 1000));
    REQUIRE_FALSE(t.Step(g, true, 8, kMain, 1000));  // record 8
    REQUIRE(static_cast<std::int32_t>(OwnPrepare(t, g, kLightBall, 0, 1010).x0) == 7);  // our node holds 7
    t.EndSession();
    t.Publish({}, 1100);  // (coop_objects.cpp's Share: Publish({}) right after keeps the leftover)
    // No synced shooter any more: the game's own calls run as they are.
    Seen seen;
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    g.Put<std::int32_t>(kParams + addr::kShootIndex, 7);
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, WriterOf(g)).skip);
    CHECK_FALSE(seen.valid);
    auto call = t.Step(g, false, 0, kMain, 1100);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kSleep);
    CHECK(call->x[0] == kShooter);
    CHECK(static_cast<std::int32_t>(call->x[2]) == 8);  // only the one nobody holds
    CHECK_FALSE(t.Step(g, true, 1, kMain, 1100));       // and nothing more: 7 is not slept
    CHECK(t.GetCounts().put_back == 1);
    CHECK(t.GetCounts().kept_given == 1);
    CHECK(t.GetCounts().session_end_put_back == 1);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1200));      // the leftover is gone
}

// boss-3p G3 (boss-3p-audit): with 3+ players an A->B hand-over while we (C) stay a copy slept the record our own
// AI's Prepare node held; the node waited for good, and a later made-ours resume (B leaves or goes down) went on with
// it stuck: row 222's hang. Each case fails on c679113ee.
TEST_CASE("boss-3p G3: A->B while we stay a copy: the record our node holds stays, B's prepare takes it, made ours it is ours") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);  // player 2 (A) owns it; our record 7 for A's 2
    REQUIRE(static_cast<std::int32_t>(OwnPrepare(t, g, kLightBall, 0, 1010).x0) == 7);  // our node holds 7
    t.Publish(Part(Role::copy, 4), 1100);  // A -> B (player 4); we stay a copy
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1100));  // 7 is not slept
    CHECK(t.GetCounts().put_back == 0);
    CHECK(t.GetCounts().orphan_kept == 1);
    // Before B's list came, our node's own shoot of 7 does not run (B decides that bullet).
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    g.Put<std::int32_t>(kParams + addr::kShootIndex, 7);
    Seen seen;
    Answer a = t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, WriterOf(g));
    CHECK(a.skip);
    CHECK(a.x0 == 0);
    // B's first list: the prepare of the record B's own AI kept (its 9, A's place).
    t.Receive(kBoss, List(1, {PrepareShot(1, kLightBall, 9)}));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1150));  // taken by our 7: no prepare made
    CHECK(t.GetCounts().orphan_taken == 1);
    // B leaves: ours now. 7 stays with our node (not slept) and our first list holds its prepare.
    t.Publish(Part(Role::owner, 3), 1200);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1200));
    CHECK(t.GetCounts().put_back == 0);
    CHECK(t.GetCounts().kept_given == 1);
    a = t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, WriterOf(g));
    CHECK_FALSE(a.skip);  // our own shoot of 7 runs and is sent
    t.OnDone(seen, 1, 1250);
    const auto mine = t.OwnerShots(kBoss, 1250);
    REQUIRE(mine);
    REQUIRE(mine->recent.size() == 2);
    CHECK(mine->recent[0].kind == Kind::prepare);
    CHECK(mine->recent[0].index == 7);
    CHECK(mine->recent[1].kind == Kind::shoot);
    CHECK(mine->recent[1].asked == 7);
}

TEST_CASE("boss-3p G3: A->B, then made ours before B's list came: the record our node holds is kept for it") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    REQUIRE(static_cast<std::int32_t>(OwnPrepare(t, g, kLightBall, 0, 1010).x0) == 7);
    t.Publish(Part(Role::copy, 4), 1100);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1100));
    t.Publish(Part(Role::owner, 3), 1150);  // B went down at once
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1150 + Table::kOrphanMs));  // never slept
    CHECK(t.GetCounts().put_back == 0);
    CHECK(t.GetCounts().kept_given == 1);
    const auto mine = t.OwnerShots(kBoss, 1150);
    REQUIRE(mine);
    REQUIRE(mine->recent.size() == 1);  // its prepare, A's place, for the copies
    CHECK(mine->recent[0].index == 7);
}

TEST_CASE("boss-3p G3: our own AI asks prepare of that key again: the orphan it no longer holds goes back") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    REQUIRE(static_cast<std::int32_t>(OwnPrepare(t, g, kLightBall, 0, 1010).x0) == 7);
    t.Publish(Part(Role::copy, 4), 1100);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1100));
    OwnPrepare(t, g, kOther, 0, 1110);  // another key: nothing
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1110));
    OwnPrepare(t, g, kLightBall, 0, 1120);  // its node entered again (B's move put in): it holds no record
    const auto call = t.Step(g, false, 0, kMain, 1120);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kSleep);
    CHECK(static_cast<std::int32_t>(call->x[2]) == 7);
    CHECK_FALSE(t.Step(g, true, 1, kMain, 1120));
    CHECK(t.GetCounts().orphan_put_back == 1);
    // Made ours now: nothing of it is kept.
    t.Publish(Part(Role::owner, 3), 1200);
    CHECK(t.GetCounts().kept_given == 0);
}

TEST_CASE("boss-3p G3: our own AI's sleep of the record it held lets it go (the game's own sleep runs)") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    REQUIRE(static_cast<std::int32_t>(OwnPrepare(t, g, kLightBall, 0, 1010).x0) == 7);
    t.Publish(Part(Role::copy, 4), 1100);
    Seen seen;
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::sleep, kShooter, kLightBall, 7, false, &seen).skip);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1100 + Table::kOrphanMs));  // nothing left to put back
    CHECK(t.GetCounts().orphan_put_back == 0);
}

// #374 (check-376-374-v4): Twinrova has about one bullet per name, so the owner's game wakes the same bullet again after
// its flight (asleep, state 6) with the game's own prepare. A copy makes each of those prepares and shoots with the
// game's own verbs too (no state of a bullet is looked for or written), each once, and holds no record after a shoot.
TEST_CASE("check-376-374: the owner's same record prepared and shot again and again is made each time on a copy") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    OwnPrepare(t, g, kLightBall, 0, 100);  // this game's AI built the key's prepare block once
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    {
        Seen own;
        t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &own);  // and its shoot block
    }
    t.Receive(kBoss, List(0, {}));
    std::vector<Shot> recent;
    std::uint32_t seq = 0;
    std::uint64_t now = 1000;
    bool malloced = false;
    for (int flight = 1; flight <= 4; ++flight) {
        CAPTURE(flight);
        recent.push_back(PrepareShot(++seq, kLightBall, 2));  // the owner's record 2 each time
        recent.push_back(ShootShot(++seq, kLightBall, 2));
        t.Receive(kBoss, List(seq, recent));
        auto call = t.Step(g, false, 0, kMain, now);
        REQUIRE(call);
        if (!malloced) {
            CHECK(call->function == kMain + addr::kMalloc);
            call = t.Step(g, true, kBlock, kMain, now);
            REQUIRE(call);
            malloced = true;
        }
        CHECK(call->function == kMain + addr::kPrepare);
        call = t.Step(g, true, 7, kMain, now);  // the game gives our record 7 again (its bullet woken from 6)
        REQUIRE(call);
        CHECK(call->function == kMain + addr::kShoot);
        CHECK(g.Get<std::int32_t>(kBlock + addr::kPrepareSize + addr::kShootIndex) == 7);
        CHECK_FALSE(t.Step(g, true, 1, kMain, now));
        now += 500;
    }
    const Counts c = t.GetCounts();
    CHECK(c.made == 8);
    CHECK(c.refused == 0);
    CHECK(c.not_prepared == 0);
    CHECK(c.no_template == 0);
    CHECK(c.dropped == 0);
    // Handed to us now: no record prepared for the old owner is left to put back (each was shot).
    t.Publish(Part(Role::owner, 1));
    CHECK_FALSE(t.Step(g, false, 0, kMain, now));
    CHECK(t.GetCounts().put_back == 0);
}

TEST_CASE("bpt-4: Koume ours and Kotake a copy in one game: each side's calls go their own way (rows 222, 286)") {
    // design-boss-part-targets phase 4 (issue #150): each sister has a player of her own, so one game holds one
    // sister as owner and the other as a copy. The table is per actor: ours keeps and sends its calls, the copy's
    // own AI is answered by its owner's list and its owner's prepare is made on it, in the same game.
    constexpr std::uint64_t kKoume = kBoss;
    constexpr std::uint64_t kKotake = 0x1200000;
    constexpr std::uint64_t kKotakeShooter = 0x1300000;
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kKoume, kShooter);
    g.Boss(kKotake, kKotakeShooter);
    const std::vector<Member> both{Member{kKoume, Role::owner, 1, "Enemy_DungeonBoss_Koume"},
                                   Member{kKotake, Role::copy, 2, "Enemy_DungeonBoss_Kotake"}};
    t.Publish(both);
    const auto prepare = [&](std::uint64_t shooter, std::uint64_t answer, std::uint64_t now_ms) {
        g.Prepare(kParams, kLightBall, -1, 8.5f);
        Seen seen;
        const Answer a = t.OnCall(ReaderOf(g), Kind::prepare, shooter, kParams, 0, false, &seen);
        if (!a.skip) {
            t.OnDone(seen, answer, now_ms);
        }
        return a;
    };
    // Kotake's own AI before her owner's first list: today's behaviour (it runs, and gives the key's block).
    CHECK_FALSE(prepare(kKotakeShooter, 0, 100).skip);
    CHECK(t.GetCounts().copy_own_ran == 1);
    // Koume, ours: her call runs and is kept for her list; Kotake sends none.
    CHECK_FALSE(prepare(kShooter, 2, 1000).skip);
    CHECK(t.GetCounts().owner_kept == 1);
    const auto ours = t.OwnerShots(kKoume, 1100);
    REQUIRE(ours);
    REQUIRE(ours->recent.size() == 1);
    CHECK(ours->recent[0].index == 2);
    CHECK_FALSE(t.OwnerShots(kKotake, 1100));
    // Kotake's owner's lists come: her own AI's prepare is answered, the owner's prepare is made on her.
    t.Receive(kKotake, List(4, {}));
    CHECK(prepare(kKotakeShooter, 0, 1200).skip);
    CHECK(t.GetCounts().copy_skipped == 1);
    t.Receive(kKotake, List(5, {PrepareShot(5, kLightBall, 3)}));
    auto call = RunNext(t, g, 7, 1300);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kPrepare);
    CHECK(t.GetCounts().made == 1);
    // Koume's next call still runs as the owner's, untouched by Kotake's list.
    CHECK_FALSE(prepare(kShooter, 4, 1400).skip);
    CHECK(t.GetCounts().owner_kept == 2);
    CHECK(t.GetCounts().copy_skipped == 1);
}
