// SPDX-License-Identifier: GPL-3.0-or-later
// Rows 222 and 286: the table that makes the owner's boss shots on a copy (coop_boss_shooter_table.h), with a fake
// guest memory.
#include <doctest/doctest.h>

#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <string>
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
    OwnPrepare(t, g, kLightBall, ~std::uint64_t{0}, 100);  // the key's block (refused: no record of ours held)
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
    OwnPrepare(t, g, kLightBall, ~std::uint64_t{0}, 100);  // the key's block (refused: no record of ours held)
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
    OwnPrepare(t, g, kLightBall, ~std::uint64_t{0}, 100);  // the key's block (refused: no record of ours held)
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
    OwnPrepare(t, g, kLightBall, ~std::uint64_t{0}, 100);  // the key's block (refused: no record of ours held)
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
    OwnPrepare(t, g, kLightBall, ~std::uint64_t{0}, 100);  // the key's block (refused: no record of ours held)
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
    OwnPrepare(t, g, kLightBall, ~std::uint64_t{0}, 100);  // the key's block (refused: no record of ours held)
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
    OwnPrepare(t, g, kLightBall, ~std::uint64_t{0}, 100);  // the key's block (refused: no record of ours held)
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
    CHECK_FALSE(prepare(kKotakeShooter, ~std::uint64_t{0}, 100).skip);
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

// Row 1005 (also 695, 739): Ganon's, Ganondorf's and Phantom Ganon's prepare refused on a copy, from the owner's
// seq 1 on. A record a copy's own AI prepared before the owner's first list came was never tracked: its node held it
// awake, its own sleep was answered false from then on, so it used up the key's records and the owner's prepare
// found none free. The first two fail on 62867fc72 (the owner's prepare is made and refused; 5 is never put back).
TEST_CASE("row 1005: a copy's own record from before the owner's list: the owner's prepare of that key takes it") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    CHECK_FALSE(OwnPrepare(t, g, kLightBall, 5, 100).skip);  // its node holds our record 5
    t.Receive(kBoss, List(1, {PrepareShot(1, kLightBall, 2)}));
    CHECK(t.GetCounts().before_list_kept == 1);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 200));  // taken by our 5: no prepare made (it would find none free)
    CHECK(t.GetCounts().orphan_taken == 1);
    CHECK(t.GetCounts().refused == 0);
    // The owner's shoot of its 2 is carried by our node's own shoot, of our 5.
    t.Receive(kBoss, List(2, {PrepareShot(1, kLightBall, 2), ShootShot(2, kLightBall, 2)}));
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    g.Put<std::int32_t>(kParams + addr::kShootIndex, 5);
    Seen seen;
    const Answer a = t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen, WriterOf(g));
    CHECK_FALSE(a.skip);
    REQUIRE(seen.carry);
    CHECK(g.Get<std::int32_t>(kParams + addr::kShootIndex) == 5);
    t.OnDone(seen, 1, 300);
    CHECK(t.GetCounts().made == 1);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 300 + Table::kOrphanMs));  // nothing left to put back
    CHECK(t.GetCounts().orphan_put_back == 0);
}

TEST_CASE("row 1005: a copy's own record from before the owner's list, unclaimed: put back, so the key's records are free") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    OwnPrepare(t, g, kLightBall, 5, 100);
    t.Receive(kBoss, List(0, {}));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 200));
    const auto call = t.Step(g, false, 0, kMain, 200 + Table::kOrphanMs);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kSleep);
    CHECK(call->x[1] == kLightBall);
    CHECK(static_cast<std::int32_t>(call->x[2]) == 5);
    CHECK_FALSE(t.Step(g, true, 1, kMain, 200 + Table::kOrphanMs));
    CHECK(t.GetCounts().orphan_put_back == 1);
}

TEST_CASE("row 1005: what a copy's own AI shot or slept before the owner's list is not kept") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    OwnPrepare(t, g, kLightBall, 5, 100);
    OwnPrepare(t, g, kOther, 6, 110);
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    g.Put<std::int32_t>(kParams + addr::kShootIndex, -1);  // "the first prepared one"
    Seen seen;
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen).skip);
    t.OnDone(seen, 1, 120);
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::sleep, kShooter, kOther, 6, false, &seen).skip);
    t.OnDone(seen, 1, 130);
    OwnPrepare(t, g, kOther, ~std::uint64_t{0}, 140);  // refused by the game: nothing held
    t.Receive(kBoss, List(0, {}));
    CHECK(t.GetCounts().before_list_kept == 0);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 200 + Table::kOrphanMs));
    CHECK(t.GetCounts().orphan_put_back == 0);
}

TEST_CASE("row 1005: a copy's own shoot begun before the owner's list and done after it: its record is not kept") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    OwnPrepare(t, g, kLightBall, 5, 100);
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    g.Put<std::int32_t>(kParams + addr::kShootIndex, 5);
    Seen seen;
    CHECK_FALSE(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen).skip);
    t.Receive(kBoss, List(0, {}));  // the list comes between the game's shoot and its end
    CHECK(t.GetCounts().before_list_kept == 1);
    t.OnDone(seen, 1, 120);  // shot: record 5 is free again
    CHECK_FALSE(t.Step(g, false, 0, kMain, 200 + Table::kOrphanMs));  // no put-back sleep of a freed record
    CHECK(t.GetCounts().orphan_put_back == 0);
}

TEST_CASE("row 1005: a copy made ours before the owner's list came keeps its own records as ours (not put back)") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    OwnPrepare(t, g, kLightBall, 5, 100);
    t.Publish(Part(Role::copy, 4), 150);  // another owner, still no list: its node keeps it
    CHECK(t.GetCounts().orphan_kept == 0);
    t.Publish(Part(Role::owner, 3), 200);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 200 + Table::kOrphanMs));
    CHECK(t.GetCounts().put_back == 0);
    // Handed on after: what our own AI holds waits as an orphan for the new owner's prepare (boss-3p G3).
    t.Publish(Part(Role::copy, 4), 300);
    CHECK(t.GetCounts().orphan_kept == 1);
}

// design-ganon-copy-shots-0144: the owner sends what differs in a shot's params, the copy builds them itself.
namespace {

constexpr std::uint32_t kGround = 0x0bc1f107;       // Ganon_Bullet_ShockSquirt
constexpr std::uint32_t kWave = 0x3aee7206;         // DungeonBossGanon_Bullet_ShockWave
constexpr std::uint64_t kNameText = 0x2100000;      // a node's bone name (main's own text in the game)
constexpr std::uint64_t kTableA = 0x4981588;        // main+ (read from main: the two shoot classes' vtables)
constexpr std::uint64_t kTableB = 0x49df468;
constexpr std::uint64_t kPlace = kParams + 0x8000;  // another place for a node's block

// The overwrite list as the game's nodes set it up (main+0x284fca4 to 0x284ffdc), written out by hand.
void NodeList(FakeGuest& g, std::uint64_t list) {
    g.Put<std::uint32_t>(list, 0x20);
    g.Put<std::uint64_t>(list + 8, list + 0x18);
    g.Put<std::uint32_t>(list + 0x10, 0);
    for (std::uint64_t i = 0; i < 32; ++i) {
        const std::uint64_t entry = list + 0x18 + i * 0xc8;
        g.Put<std::uint64_t>(entry + 8, entry + 0x14);
        g.Put<std::uint32_t>(entry + 0x10, 0x80);
    }
}

template <typename T>
void NodeValue(FakeGuest& g, std::uint64_t list, std::uint32_t type, const char* name, T value) {
    const auto n = g.Get<std::uint32_t>(list + 0x10);
    const std::uint64_t entry = list + 0x18 + n * 0xc8;
    g.Put<std::uint32_t>(entry, type);
    g.Write(entry + 0x14, name, std::strlen(name) + 1);
    g.Put<T>(entry + 0x98, value);
    g.Put<std::uint32_t>(list + 0x10, n + 1);
}

void Clear(FakeGuest& g, std::uint64_t at) { g.bytes.erase(g.bytes.lower_bound(at), g.bytes.lower_bound(at + 0x2000)); }

void NodePrepare(FakeGuest& g, std::uint64_t at, std::uint32_t key, std::uint64_t name, float x) {
    Clear(g, at);
    g.Put<std::uint32_t>(at, key);
    g.Put<std::uint64_t>(at + 8, name);
    g.Put<std::int32_t>(at + 0x14, -1);
    NodeList(g, at + 0x18);
    NodeValue<std::int32_t>(g, at + 0x18, 2, "AttackSignFrame", 12);
    NodeValue<std::array<float, 3>>(g, at + 0x18, 5, "CenterPos", {1.0f, 2.0f, 3.0f});
    g.Put<float>(at + 0x1930, x);
    g.Put<std::uint32_t>(at + 0x1960, 0x7fc00000u);
    g.Put<std::uint8_t>(at + 0x1970, 1);
}

// way: the shot's vector the game takes when the shoot starts (+0x1964).
void NodeShoot(FakeGuest& g, std::uint64_t at, std::uint64_t table, std::uint32_t key, std::int32_t index, float way) {
    Clear(g, at);
    g.Put<std::uint64_t>(at, kMain + table);
    NodeList(g, at + 8);
    NodeValue<std::uint8_t>(g, at + 8, 4, "LightBall_IsStrong", 1);
    g.Put<std::uint32_t>(at + 0x1920, 0x12);
    g.Put<std::uint32_t>(at + 0x1928, key);
    g.Put<std::int32_t>(at + 0x192c, index);
    g.Put<float>(at + 0x1934, 1.0f);
    g.Put<std::uint8_t>(at + 0x1939, 0x1b);
    g.Put<std::uint32_t>(at + 0x193c, 0x7fc00000u);
    g.Put<float>(at + 0x1964, way);
    if (table == kTableB) {
        g.Put<float>(at + 0x1994, way + 1.0f);
    }
}

Answer Own(Table& t, FakeGuest& g, Kind kind, std::uint64_t answer, std::uint64_t now_ms) {
    Seen seen;
    const Writer write = [&g](std::uint64_t a, const void* in, std::size_t n) { return g.Write(a, in, n); };
    const Answer a = t.OnCall(ReaderOf(g), kind, kShooter, kParams, 0, false, &seen, write, kMain);
    if (!a.skip) {
        t.OnDone(seen, answer, now_ms);
    }
    return a;
}

// An owner's game and a copy's.
struct Two {
    Table owner;
    Table copy;
    FakeGuest og;
    FakeGuest cg;
    Two() {
        for (Table* t : {&owner, &copy}) {
            t->SetOn(true);
        }
        og.Boss(kBoss, kShooter);
        cg.Boss(kBoss, kShooter);
        og.Write(kNameText, "Wrist_R", 8);
        owner.Publish(Part(Role::owner, 1));
        copy.Publish(Part(Role::copy));
        copy.Receive(kBoss, *owner.OwnerShots(kBoss, 0));
    }
    void Calls(std::uint64_t now) { copy.Receive(kBoss, *owner.OwnerShots(kBoss, now)); }
    void Bodies(std::uint64_t now) {
        if (const auto b = owner.OwnerBodies(kBoss, now)) {
            copy.ReceiveBodies(kBoss, *b);
        }
    }
    // The copy's next game call, our block given when asked for.
    std::optional<CoopPuppet::Call> Next(std::uint64_t now) {
        auto c = copy.Step(cg, false, 0, kMain, now);
        if (c && c->function == kMain + addr::kMalloc) {
            CHECK(c->x[0] == 0x1978 + 0x1998 + 16 * 64);
            c = copy.Step(cg, true, kBlock, kMain, now);
        }
        return c;
    }
};

bool Noted(Table& t, const char* text) {
    for (const std::string& n : t.TakeNotes()) {
        if (n.find(text) != std::string::npos) {
            return true;
        }
    }
    return false;
}

}  // namespace

TEST_CASE("boss shooter table: ganon-copy-shots: a copy whose own AI never shot makes the owner's shots from their bodies") {
    Two two;
    NodePrepare(two.og, kParams, kWave, kNameText, 7.0f);
    CHECK_FALSE(Own(two.owner, two.og, Kind::prepare, 2, 1000).skip);
    NodeShoot(two.og, kParams, kTableB, kWave, 2, 0.5f);
    CHECK_FALSE(Own(two.owner, two.og, Kind::shoot, 1, 1100).skip);
    two.Calls(1100);
    two.Bodies(1100);
    auto c = two.Next(1100);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kPrepare);
    CHECK(c->x[0] == kShooter);
    CHECK(c->x[1] == kBlock);
    // The very bytes a node would have built there, but its name in our own area.
    const std::uint64_t name = two.cg.Get<std::uint64_t>(kBlock + 8);
    CHECK(name == kBlock + 0x1978 + 0x1998);
    char text[8]{};
    two.cg.Read(name, text, 8);
    CHECK(std::string(text) == "Wrist_R");
    FakeGuest hand;
    NodePrepare(hand, kBlock, kWave, name, 7.0f);
    std::vector<std::uint8_t> want(0x1978);
    std::vector<std::uint8_t> got(0x1978);
    hand.Read(kBlock, want.data(), want.size());
    two.cg.Read(kBlock, got.data(), got.size());
    CHECK(got == want);
    // Our record 5 for the owner's 2, then its shoot.
    c = two.copy.Step(two.cg, true, 5, kMain, 1110);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kShoot);
    CHECK(c->x[1] == kBlock + 0x1978);
    NodeShoot(hand, kBlock + 0x1978, kTableB, kWave, 5, 0.5f);
    want.resize(0x1998);
    got.resize(0x1998);
    hand.Read(kBlock + 0x1978, want.data(), want.size());
    two.cg.Read(kBlock + 0x1978, got.data(), got.size());
    CHECK(got == want);
    CHECK_FALSE(two.copy.Step(two.cg, true, 1, kMain, 1120));
    const Counts n = two.copy.GetCounts();
    CHECK(n.made == 2);
    CHECK(n.body_made == 2);
    CHECK(n.no_template == 0);
    CHECK(n.not_prepared == 0);
    CHECK(Noted(two.copy, "made from the owner's body"));
    // The same list again: each once.
    two.Calls(1150);
    two.Bodies(1150);
    CHECK_FALSE(two.Next(1150));
}

TEST_CASE("boss shooter table: ganon-copy-shots: a copy with a block of its own shoots the owner's way") {
    Two two;
    NodePrepare(two.cg, kParams, kGround, 0, 1.0f);
    CHECK(Own(two.copy, two.cg, Kind::prepare, 0, 900).skip);
    NodeShoot(two.cg, kParams, kTableA, kGround, 0, -9.0f);
    CHECK(Own(two.copy, two.cg, Kind::shoot, 0, 900).skip);  // (our AI's own blocks kept: its own last vector)
    NodePrepare(two.og, kParams, kGround, kMain + 0x3ee4f8c, 7.0f);
    Own(two.owner, two.og, Kind::prepare, 2, 1000);
    NodeShoot(two.og, kParams, kTableA, kGround, 2, 0.25f);
    Own(two.owner, two.og, Kind::shoot, 1, 1000);
    two.Calls(1000);
    two.Bodies(1000);
    auto c = two.Next(1000);
    REQUIRE(c);
    CHECK(two.cg.Get<std::uint64_t>(kBlock + 8) == kMain + 0x3ee4f8c);  // "": main's own
    c = two.copy.Step(two.cg, true, 4, kMain, 1000);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kShoot);
    CHECK(two.cg.Get<float>(kBlock + 0x1978 + 0x1964) == 0.25f);
    CHECK(two.cg.Get<std::int32_t>(kBlock + 0x1978 + 0x192c) == 4);
    CHECK_FALSE(two.copy.Step(two.cg, true, 1, kMain, 1000));
}

TEST_CASE("boss shooter table: ganon-copy-shots: a shoot our own AI carries goes the owner's way when its class is the same") {
    for (const std::uint64_t table : {kTableA, kTableB}) {
        CAPTURE(table);
        Two two;
        NodePrepare(two.og, kParams, kGround, 0x2100007, 7.0f);  // (the text's end: "")
        Own(two.owner, two.og, Kind::prepare, 2, 1000);
        two.Calls(1000);
        two.Bodies(1000);
        REQUIRE(two.Next(1000));
        CHECK_FALSE(two.copy.Step(two.cg, true, 4, kMain, 1000));
        NodeShoot(two.og, kParams, kTableA, kGround, 2, 0.25f);
        Own(two.owner, two.og, Kind::shoot, 1, 1010);
        two.Calls(1010);
        two.Bodies(1010);
        NodeShoot(two.cg, kParams, table, kGround, -1, -9.0f);  // our own AI's node comes first
        CHECK_FALSE(Own(two.copy, two.cg, Kind::shoot, 1, 1010).skip);
        CHECK(two.cg.Get<float>(kParams + 0x1964) == (table == kTableA ? 0.25f : -9.0f));  // another class: not written
        CHECK(two.cg.Get<std::int32_t>(kParams + 0x192c) == 4);                             // our record
        CHECK(two.cg.Get<std::uint32_t>(kParams + 0x1928) == kGround);
        CHECK(two.cg.Get<std::uint64_t>(kParams) == kMain + table);
        if (table == kTableB) {
            CHECK(two.cg.Get<float>(kParams + 0x1994) == -8.0f);
        }
        CHECK(two.copy.GetCounts().own_carried == 1);
        CHECK(two.copy.GetCounts().body_carried == (table == kTableA ? 1 : 0));
    }
}

TEST_CASE("boss shooter table: ganon-copy-shots: a body that comes after its call is used, one that never comes is today's path") {
    Two two;
    NodePrepare(two.og, kParams, kGround, kNameText, 7.0f);
    Own(two.owner, two.og, Kind::prepare, 2, 1000);
    two.Calls(1000);
    CHECK_FALSE(two.Next(1000));  // waits
    two.Bodies(1100);
    two.Calls(1100);
    const auto c = two.Next(1100);
    REQUIRE(c);
    CHECK(c->function == kMain + addr::kPrepare);
    CHECK_FALSE(two.copy.Step(two.cg, true, 4, kMain, 1100));
    CHECK(two.copy.GetCounts().made == 1);
    // Never: kWaitMs, then no template.
    Own(two.owner, two.og, Kind::prepare, 3, 2000);
    two.Calls(2000);
    CHECK_FALSE(two.owner.OwnerBodies(kBoss, 2000 + Table::kBodyMs + 1));  // sent no longer
    CHECK_FALSE(two.Next(2000));
    CHECK_FALSE(two.Next(2000 + Table::kWaitMs));
    CHECK(two.copy.GetCounts().no_template == 1);
    CHECK(Noted(two.copy, "no prepare block of key"));
    // A new owner's count: the old owner's body of the same seq is not used for its shot.
    two.Bodies(2000);
    two.copy.Publish(Part(Role::copy, 3));
    two.copy.Receive(kBoss, List(2, {PrepareShot(1, kOther, 0), PrepareShot(2, kOther, 1)}));
    const auto back = two.Next(5000);  // the old owner's record goes back first
    REQUIRE(back);
    CHECK(back->function == kMain + addr::kSleep);
    CHECK_FALSE(two.copy.Step(two.cg, true, 1, kMain, 5000));
}

TEST_CASE("boss shooter table: ganon-copy-shots: what is not exactly the layout we know has no body, noted once") {
    Two two;
    const auto sent = [&two] { return two.owner.OwnerBodies(kBoss, 1000).has_value(); };
    NodeShoot(two.og, kParams, 0x4b49508, kGround, 2, 0.5f);  // the third class
    Own(two.owner, two.og, Kind::shoot, 1, 1000);
    CHECK_FALSE(sent());
    CHECK(two.owner.OwnerShots(kBoss, 1000)->seq == 1);  // the call itself is sent as before
    CHECK(Noted(two.owner, "its class main+0x4b49508 is not one we know"));
    Own(two.owner, two.og, Kind::shoot, 1, 1000);
    CHECK_FALSE(Noted(two.owner, "no body"));
    // 13 values; a list that is not the block's own; another type; a name that is not read or too long; a NaN value.
    const auto prepare = [&two](std::uint32_t key, auto&& change) {
        NodePrepare(two.og, kParams, key, kNameText, 7.0f);
        change();
        Own(two.owner, two.og, Kind::prepare, 2, 1000);
    };
    prepare(1, [&two] {
        for (int i = 0; i < 11; ++i) {
            NodeValue<std::int32_t>(two.og, kParams + 0x18, 2, "More", i);
        }
    });
    CHECK_FALSE(sent());
    prepare(2, [&two] { two.og.Put<std::uint64_t>(kParams + 0x20, kPlace); });
    CHECK_FALSE(sent());
    prepare(3, [&two] { two.og.Put<std::uint32_t>(kParams + 0x30, 6); });
    CHECK_FALSE(sent());
    prepare(4, [&two] { two.og.Put<std::uint64_t>(kParams + 8, 0); });
    CHECK_FALSE(sent());
    prepare(5, [&two] {
        const std::string longer(64, 'a');
        two.og.Write(kPlace, longer.c_str(), longer.size() + 1);
        two.og.Put<std::uint64_t>(kParams + 8, kPlace);
    });
    CHECK_FALSE(sent());
    prepare(6, [&two] { NodeValue<std::uint32_t>(two.og, kParams + 0x18, 3, "Bad", 0x7fc00000u); });
    CHECK_FALSE(sent());
    CHECK(two.owner.GetCounts().owner_kept == 8);
    prepare(7, [] {});
    CHECK(sent());
    // Switched off: neither sent nor used.
    two.Calls(1000);
    two.Bodies(1000);
    two.owner.SetBodies(false);
    CHECK_FALSE(sent());
    two.copy.SetBodies(false);
    CHECK_FALSE(two.Next(1000));
}

TEST_CASE("boss shooter table: ganon-copy-shots: the 17th name is not made (said once), known names still are") {
    Two two;
    std::uint64_t first = 0;
    for (std::uint32_t i = 0; i < 18; ++i) {
        CAPTURE(i);
        const std::string name = "Bone_" + std::to_string(i);
        two.og.Write(kNameText, name.c_str(), name.size() + 1);
        NodePrepare(two.og, kParams, kGround, kNameText, 7.0f);
        Own(two.owner, two.og, Kind::prepare, i, 1000 + i);
        two.Calls(1000 + i);
        two.Bodies(1000 + i);
        const auto c = two.Next(1000 + i);
        CHECK(c.has_value() == (i < 16));
        if (c) {
            if (i == 0) {
                first = two.cg.Get<std::uint64_t>(kBlock + 8);
            }
            CHECK(two.cg.Get<std::uint64_t>(kBlock + 8) == first + i * 64);
            CHECK_FALSE(two.copy.Step(two.cg, true, i, kMain, 1000 + i));
        }
    }
    CHECK(two.copy.GetCounts().dropped == 2);
    int said = 0;
    for (const std::string& n : two.copy.TakeNotes()) {
        said += n.find("no room for the name") != std::string::npos ? 1 : 0;
    }
    CHECK(said == 1);
    char text[8]{};
    two.cg.Read(first, text, 7);
    CHECK(std::string(text) == "Bone_0");  // never changed
}

// design-boss-rally-0151 P-A part 2: a rally ball sent back by any player, made by the owner, followed by its copies.
#include "coop_shot_reflect.h"

namespace {

constexpr std::uint64_t kBall = 0x5000000;

// Record `index` of `key` in the boss's shooter map holds the shot `ball` (as coop_shot_reflect.h reads it).
void MapRecord(FakeGuest& g, std::uint32_t key, std::int32_t index, std::uint64_t ball) {
    namespace R = CoopShotReflect::addr;
    constexpr std::uint64_t kMap = 0x4000000, kRecords = 0x4100000, kHolder = 0x4200000;
    g.Put<std::uint64_t>(kShooter + R::kShooterMap, kMap);
    g.Put<std::uint32_t>(kShooter + R::kShooterSlots, 1);
    g.Put<std::uint32_t>(kMap, key);
    g.Put<std::uint32_t>(kMap + R::kEntryCount, 16);
    g.Put<std::uint64_t>(kMap + R::kEntryRecords, kRecords);
    g.Put<std::uint64_t>(kRecords + static_cast<std::uint64_t>(index) * R::kRecordSize + R::kRecordShot +
                             R::kHandleHolder,
                         kHolder);
    g.Put<std::uint64_t>(kHolder + R::kHolderActor, ball);
}

void At(FakeGuest& g, std::uint64_t actor, float x) {
    g.Put<std::array<float, 3>>(actor + addr::kActorPosition, {x, 0.0f, 0.0f});
}

// An owner whose own AI prepared and shot record 2 (the shoot is its seq 2).
void OwnerShot(Table& t, FakeGuest& g) {
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::owner, 1));
    REQUIRE_FALSE(OwnPrepare(t, g, kLightBall, 2, 1000).skip);
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    g.Put<std::int32_t>(kParams + addr::kShootIndex, 2);
    Seen seen;
    REQUIRE_FALSE(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &seen).skip);
    t.OnDone(seen, 1, 1100);
}

// A copy whose caller made the owner's prepare (seq 5) and shoot (seq 6) of its record 2, our 7.
void CopyShot(Table& t, FakeGuest& g) {
    CopyWithPrepared(t, g);
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    g.Put<std::int32_t>(kParams + addr::kShootIndex, 7);
    {
        Seen own;
        CHECK(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &own, WriterOf(g)).skip);
    }
    t.Receive(kBoss, List(6, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, 2)}));
    REQUIRE(t.Step(g, false, 0, kMain, 1100));
    CHECK_FALSE(t.Step(g, true, 1, kMain, 1100));
}

}  // namespace

TEST_CASE("boss rally P-A: the owner makes one return per shot, from the aimed player or near the ball") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    OwnerShot(t, g);
    // P3 swings 6 m from a ball flying at P2: refused.
    CHECK(t.ApplyReturn(kBoss, {kLightBall, 2, 2, 6.0f}, 3, 2, 2000) == Table::Verdict::too_far);
    CHECK(t.ApplyReturn(kBoss, {kLightBall, 2, 1, 0.5f}, 3, 2, 2000) == Table::Verdict::stale);  // an older shoot
    // fix-audit-low-0152: hit 1.9 m from his feet, read a walk later at 20 fps (19.2 m/s for 0.1 s): counts.
    CHECK(t.ApplyReturn(kBoss, {kLightBall, 2, 2, 1.9f + 1.92f}, 3, 2, 2000) == Table::Verdict::applied);
    CHECK(t.ApplyReturn(kBoss, {kLightBall, 2, 2, 0.0f}, 2, 2, 2001) == Table::Verdict::repeat);  // the first won
    // P-C R2: the reflect waits for the next pick in slot 0 (Picked).
    CHECK_FALSE(t.Step(g, false, 0, kMain, 2010));
    t.Picked(kBoss);
    const auto call = t.Step(g, false, 0, kMain, 2010);
    REQUIRE(call);
    CHECK(call->function == kMain + CoopShotReflect::addr::kRequestChangeStateReflected);
    CHECK(call->x[0] == kShooter);
    CHECK(call->x[1] == kLightBall);
    CHECK(call->x[2] == 2);
    CHECK_FALSE(t.Step(g, true, 1, kMain, 2010));
    CHECK(t.GetCounts().reflect_made == 1);
    const auto shots = t.OwnerShots(kBoss, 2020);
    REQUIRE(shots);
    REQUIRE_FALSE(shots->recent.empty());
    CHECK(shots->recent.back().kind == Kind::reflect);
    CHECK(shots->recent.back().asked == 2);
    // The game's own view of that ball (our walk): listed once already, not again.
    MapRecord(g, kLightBall, 2, kBall);
    CHECK_FALSE(t.OurReturn(g, kBall, 0.0f, 2030));
    // A copy never decides one.
    Table c;
    c.SetOn(true);
    c.Publish(Part(Role::copy));
    CHECK(c.ApplyReturn(kBoss, {kLightBall, 2, 2, 0.0f}, 3, std::nullopt, 2000) == Table::Verdict::not_owner);
}

TEST_CASE("boss rally P-C R2: with no next pick the owner's reflect goes after kPickWaitMs") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    OwnerShot(t, g);
    CHECK(t.ApplyReturn(kBoss, {kLightBall, 2, 2, 1.0f}, 3, std::nullopt, 2000) == Table::Verdict::applied);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 2000 + Table::kPickWaitMs - 1));
    const auto call = t.Step(g, false, 0, kMain, 2000 + Table::kPickWaitMs);
    REQUIRE(call);
    CHECK(call->function == kMain + CoopShotReflect::addr::kRequestChangeStateReflected);
}

TEST_CASE("boss rally: a held return ends the ball on the owner and every copy, no reflect") {
    // Another player's return, then our own Link's: the same end.
    for (const bool ours : {false, true}) {
        CAPTURE(ours);
        Table t;
        t.SetOn(true);
        FakeGuest g;
        OwnerShot(t, g);
        MapRecord(g, kLightBall, 2, kBall);
        if (ours) {
            CHECK(t.OurReturn(g, kBall, 0.0f, 2000, true));
        } else {
            CHECK(t.ApplyReturn(kBoss, {kLightBall, 2, 2, 1.0f}, 3, 3, 2000, true) == Table::Verdict::applied);
        }
        const auto call = t.Step(g, false, 0, kMain, 2001);  // at once: no wait for the next pick
        REQUIRE(call);
        CHECK(call->function == kMain + addr::kSleep);
        CHECK(call->x[1] == kLightBall);
        CHECK(call->x[2] == 2);
        CHECK_FALSE(t.Step(g, true, 1, kMain, 2001));
        CHECK(t.GetCounts().returns_held == 1);
        CHECK(t.GetCounts().reflect_made == 0);
        CHECK_FALSE(t.OurReturn(g, kBall, 0.0f, 2010));  // (the same shoot: taken once)
        const auto shots = t.OwnerShots(kBoss, 2020);
        REQUIRE(shots);
        REQUIRE_FALSE(shots->recent.empty());
        CHECK(shots->recent.back().kind == Kind::sleep);
        CHECK(shots->recent.back().asked == 2);
        CHECK(std::none_of(shots->recent.begin(), shots->recent.end(),
                           [](const Shot& s) { return s.kind == Kind::reflect; }));
    }
}

TEST_CASE("boss rally: a held return the game refuses to end is asked again, then given back") {
    for (const bool ours : {false, true}) {
        CAPTURE(ours);
        Table t;
        t.SetOn(true);
        FakeGuest g;
        OwnerShot(t, g);
        MapRecord(g, kLightBall, 2, kBall);
        const auto send_back = [&](std::uint64_t now_ms) {
            return ours ? t.OurReturn(g, kBall, 0.0f, now_ms, true)
                        : t.ApplyReturn(kBoss, {kLightBall, 2, 2, 1.0f}, 3, 3, now_ms, true) == Table::Verdict::applied;
        };
        REQUIRE(send_back(2000));
        REQUIRE(t.Step(g, false, 0, kMain, 2001));
        CHECK_FALSE(t.Step(g, true, 0, kMain, 2001));  // refused: not again in the same frame
        CHECK_FALSE(send_back(2010));                  // (still counted once)
        const auto again = t.Step(g, false, 0, kMain, 2001 + Table::kHeldAgainMs);
        REQUIRE(again);
        CHECK(again->function == kMain + addr::kSleep);
        CHECK(again->x[2] == 2);
        // Refused to the end: the ball flies on, so the count is given back and it may be returned again.
        const std::uint64_t late = 2000 + Table::kHeldKeepMs;
        CHECK(t.TakeUnheld().empty());
        CHECK_FALSE(t.Step(g, true, 0, kMain, late));
        const auto unheld = t.TakeUnheld();
        REQUIRE(unheld.size() == 1);
        CHECK(unheld[0].actor == kBoss);
        CHECK(unheld[0].from == (ours ? 0 : 3));
        CHECK_FALSE(t.Step(g, false, 0, kMain, late + 100));
        // Returned again, refused, then his own AI ends the ball: over, the return stays counted, no later ball slept.
        REQUIRE(send_back(late + 200));
        REQUIRE(t.Step(g, false, 0, kMain, late + 200));
        CHECK_FALSE(t.Step(g, true, 0, kMain, late + 200));
        Seen seen;
        REQUIRE_FALSE(t.OnCall(ReaderOf(g), Kind::sleep, kShooter, kLightBall, 2, false, &seen).skip);
        t.OnDone(seen, 1, late + 210);
        CHECK_FALSE(t.Step(g, false, 0, kMain, late + 300));
        CHECK(t.TakeUnheld().empty());
    }
}

TEST_CASE("boss rally P-A: a copy says its Link's return with the owner's record and seq, once") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyShot(t, g);  // the owner's record 2 is our 7
    MapRecord(g, kLightBall, 7, kBall);
    CHECK_FALSE(t.SentBackByOwner(g, kBall));
    CHECK(t.OurReturn(g, kBall, 3.0f, 1200));
    CHECK_FALSE(t.OurReturn(g, kBall, 3.0f, 1210));  // said already
    const auto out = t.TakeReturns();
    REQUIRE(out.size() == 1);
    CHECK(out[0].actor == kBoss);
    CHECK(out[0].rally.key == kLightBall);
    CHECK(out[0].rally.index == 2);
    CHECK(out[0].rally.seq == 6);
    CHECK(out[0].rally.link_distance == 3.0f);
    CHECK(t.GetCounts().returns_sent == 1);
}

TEST_CASE("boss rally P-A: a copy makes the owner's reflect, ends it at its boss, and runs no shot of its own") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyShot(t, g);
    Shot reflect = ShootShot(7, kLightBall, 2);
    reflect.kind = Kind::reflect;
    t.Receive(kBoss, List(7, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, 2), reflect}));
    auto call = t.Step(g, false, 0, kMain, 1100);
    REQUIRE(call);
    CHECK(call->function == kMain + CoopShotReflect::addr::kRequestChangeStateReflected);
    CHECK(call->x[2] == 7);  // our record of the owner's 2
    CHECK_FALSE(t.Step(g, true, 1, kMain, 1100));
    CHECK(t.GetCounts().reflect_made == 1);
    // Our own AI's sleep or shoot of that ball is not run (PA-3).
    Seen seen;
    CHECK(t.OnCall(ReaderOf(g), Kind::sleep, kShooter, kLightBall, 7, false, &seen).skip);
    CHECK(t.GetCounts().own_reflected_refused == 1);
    // Our walk's return of the owner's ball is not said back to it.
    MapRecord(g, kLightBall, 7, kBall);
    CHECK_FALSE(t.OurReturn(g, kBall, 0.0f, 1150));
    CHECK(t.SentBackByOwner(g, kBall));  // fix-phantom-ganon-rally-0152: its hit is not ours
    // Still 4 m out: flies on. At 1 m from the boss: ended here with its sleep.
    At(g, kBoss, 0.0f);
    At(g, kBall, 4.0f);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1200));
    At(g, kBall, 1.0f);
    call = t.Step(g, false, 0, kMain, 1300);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kSleep);
    CHECK(call->x[2] == 7);
    CHECK_FALSE(t.Step(g, true, 1, kMain, 1300));
    CHECK(t.GetCounts().reflect_ended == 1);
    // The owner's later sleep of it: done already.
    Shot sleep = ShootShot(8, kLightBall, 2);
    sleep.kind = Kind::sleep;
    t.Receive(kBoss, List(8, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, 2), reflect, sleep}));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1400));
}

// fix/boss-rally-fable-0152: the returner's own ball flew through the boss copy and out of the arena: it was ended only
// after the owner's reflect had come, and only within 1.5 m of his root, while the ball flies at his body 2 m higher.
TEST_CASE("boss rally: the ball our own Link sent back ends at our boss copy, with no reflect of the owner's") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyShot(t, g);  // the owner's record 2 is our 7
    MapRecord(g, kLightBall, 7, kBall);
    At(g, kBoss, 0.0f);
    At(g, kBall, 12.0f);
    CHECK(t.OurReturn(g, kBall, 1.0f, 1200));
    CHECK_FALSE(t.SentBackByOwner(g, kBall));  // ours: its hit on the copy stays our hit
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1210));
    At(g, kBall, 4.0f);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1300));
    At(g, kBall, 1.0f);
    const auto call = t.Step(g, false, 0, kMain, 1400);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kSleep);
    CHECK(call->x[2] == 7);
    CHECK_FALSE(t.Step(g, true, 1, kMain, 1400));
    CHECK(t.GetCounts().reflect_ended == 1);
}

// review-fable-boss-rally-0152: his parry shoots the same record again with no prepare (game run pg-548b: one ball actor
// through three parries).
TEST_CASE("boss rally: the owner's parry of a ball we ended at our boss makes it again here") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyShot(t, g);  // the owner's record 2 is our 7
    MapRecord(g, kLightBall, 7, kBall);
    At(g, kBoss, 0.0f);
    At(g, kBall, 1.0f);
    CHECK(t.OurReturn(g, kBall, 1.0f, 1200));
    REQUIRE(t.Step(g, false, 0, kMain, 1210));  // ended at our boss
    CHECK_FALSE(t.Step(g, true, 1, kMain, 1210));
    t.Receive(kBoss, List(7, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, 2), ShootShot(7, kLightBall, 2)}));
    std::optional<CoopPuppet::Call> call;
    for (std::uint64_t ms = 1300; !call && ms < 1400; ms += 10) {
        call = t.Step(g, false, 0, kMain, ms);
    }
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kPrepare);
    call = t.Step(g, true, 7, kMain, 1400);  // our record 7 again
    if (!call) {
        call = t.Step(g, false, 0, kMain, 1410);
    }
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kShoot);
    CHECK_FALSE(t.Step(g, true, 1, kMain, 1410));
    // It flies away from him: not ended. Our Link's next return of it is said, with the new shoot's seq.
    At(g, kBall, 3.0f);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1500));
    (void)t.TakeReturns();
    CHECK(t.OurReturn(g, kBall, 1.0f, 1600));
    const auto out = t.TakeReturns();
    REQUIRE(out.size() == 1);
    CHECK(out[0].rally.seq == 7);
}

TEST_CASE("boss rally: a parry's shoot of a ball still flying here lets it go at a player, not ended as past the boss") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyShot(t, g);
    MapRecord(g, kLightBall, 7, kBall);
    At(g, kBoss, 0.0f);
    At(g, kBall, 3.0f);
    CHECK(t.OurReturn(g, kBall, 1.0f, 1200));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1210));
    t.Receive(kBoss, List(7, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, 2), ShootShot(7, kLightBall, 2)}));
    const auto call = t.Step(g, false, 0, kMain, 1300);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kShoot);
    CHECK_FALSE(t.Step(g, true, 1, kMain, 1300));
    At(g, kBall, 5.0f);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1400));
    CHECK(t.OurReturn(g, kBall, 1.0f, 1500));  // said again
}

TEST_CASE("boss rally: a ball is at the boss near his root, over it, or once it flies past him") {
    const std::array<float, 3> him{10.0f, 70.0f, -60.0f};
    const auto at = [&him](float dx, float dy, float dz) {
        return std::array<float, 3>{him[0] + dx, him[1] + dy, him[2] + dz};
    };
    float nearest = 1.0e9f;
    CHECK_FALSE(Table::AtBoss(at(12.0f, 2.0f, 0.0f), him, nearest));
    CHECK_FALSE(Table::AtBoss(at(7.0f, 2.0f, 0.0f), him, nearest));
    CHECK(Table::AtBoss(at(1.0f, 0.5f, 0.0f), him, nearest));  // near his root
    nearest = 1.0e9f;
    CHECK(Table::AtBoss(at(0.5f, 2.5f, 1.0f), him, nearest));  // over his root, at his body (2.7 m from the root)
    nearest = 1.0e9f;
    CHECK_FALSE(Table::AtBoss(at(0.5f, 6.0f, 0.0f), him, nearest));  // far over him
    CHECK_FALSE(Table::AtBoss(at(0.5f, -2.0f, 0.0f), him, nearest)); // under the floor he stands on
    // It flies past him 3 m to the side: ended when it is farther again.
    nearest = 1.0e9f;
    CHECK_FALSE(Table::AtBoss(at(4.0f, 2.0f, 3.0f), him, nearest));
    CHECK_FALSE(Table::AtBoss(at(0.0f, 2.0f, 3.0f), him, nearest));
    CHECK_FALSE(Table::AtBoss(at(-0.5f, 2.0f, 3.0f), him, nearest));
    CHECK(Table::AtBoss(at(-2.0f, 2.0f, 3.0f), him, nearest));
    // A ball that never came near (it flies at a player 10 m from him) is not ended.
    nearest = 1.0e9f;
    CHECK_FALSE(Table::AtBoss(at(8.0f, 0.0f, 0.0f), him, nearest));
    CHECK_FALSE(Table::AtBoss(at(10.0f, 0.0f, 0.0f), him, nearest));
    float nan = 1.0e9f;
    CHECK_FALSE(Table::AtBoss({std::nanf(""), 0.0f, 0.0f}, him, nan));
}

// fix-shield-nut-not-back-0152: a plain enemy's shot a shield sends back (a Deku Scrub's nut, an Octorok's rock).
namespace {
std::vector<Member> GuardPart(Role role, std::uint8_t owner = 2) {
    return {Member{kBoss, role, owner, "Enemy_Scrub_Deku", true}};
}
}  // namespace

TEST_CASE("guard shot: the ball our own Link sent back flies on into our copy, whatever the owner's does") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyShot(t, g);  // the owner's record 2 is our 7
    t.Publish(GuardPart(Role::copy));
    MapRecord(g, kLightBall, 7, kBall);
    At(g, kBoss, 0.0f);
    At(g, kBall, 4.0f);
    CHECK(t.OurReturn(g, kBall, 1.0f, 1200));
    REQUIRE(t.TakeReturns().size() == 1);
    Shot reflect = ShootShot(7, kLightBall, 2);
    reflect.kind = Kind::reflect;
    Shot sleep = ShootShot(8, kLightBall, 2);
    sleep.kind = Kind::sleep;
    t.Receive(kBoss, List(8, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, 2), reflect, sleep}));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1210));
    At(g, kBall, 1.0f);  // at the scrub: its hit on our copy is the one that counts
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1300));
    CHECK_FALSE(t.SentBackByOwner(g, kBall));
    CHECK(t.GuardCopyOf(g, kBall) == kBoss);  // the copy that answers the hit (fix-shield-nut-r3-0152)
    CHECK(t.GuardCopyOf(g, kBall + 0x10) == 0);
    t.Publish(std::vector<Member>{Member{kBoss, Role::copy, 2, "Enemy_Scrub_Deku_Brothers", true}});
    CHECK(t.GuardCopyOf(g, kBall) == 0);  // (coop_scrubs gives their hit to our manager)
    CHECK(t.GetCounts().reflect_ended == 0);
}

TEST_CASE("guard shot: the owner's ball another player sent back flies back and ends before the enemy") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    OwnerShot(t, g);
    t.Publish(GuardPart(Role::owner, 1));
    MapRecord(g, kLightBall, 2, kBall);
    namespace R = CoopShotReflect::addr;
    const std::uint64_t record = g.Get<std::uint64_t>(g.Get<std::uint64_t>(kShooter + R::kShooterMap) + R::kEntryRecords) +
                                 2 * R::kRecordSize;
    g.Put<std::uint8_t>(record + R::kRecordState, 2);  // in flight
    CHECK(t.ApplyReturn(kBoss, {kLightBall, 2, 2, 1.0f}, 3, std::nullopt, 2000) == Table::Verdict::applied);
    t.Picked(kBoss);
    auto call = t.Step(g, false, 0, kMain, 2010);
    REQUIRE(call);
    CHECK(call->function == kMain + CoopShotReflect::addr::kRequestChangeStateReflected);
    CHECK(t.SentBackByOwner(g, kBall));  // (asked, its answer not read yet)
    CHECK_FALSE(t.Step(g, true, 1, kMain, 2010));
    CHECK(t.SentBackByOwner(g, kBall));  // its hit is not our own Link's
    CHECK(t.GuardCopyOf(g, kBall) == 0);  // (our own enemy: its own AI runs anyway)
    g.Put<std::uint8_t>(record + R::kRecordState, 4);
    g.Put<std::uint8_t>(record + R::kRecordAsked, 0);
    g.Put<std::uint8_t>(record + R::kRecordHasAsked, 0);
    At(g, kBoss, 0.0f);
    At(g, kBall, 8.0f);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 2100));
    At(g, kBall, 1.0f);
    g.Put<std::uint8_t>(record + R::kRecordState, 2);  // the enemy's next shot in that record: never ended
    CHECK_FALSE(t.Step(g, false, 0, kMain, 2200));
    g.Put<std::uint8_t>(record + R::kRecordState, 4);
    call = t.Step(g, false, 0, kMain, 2300);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kSleep);
    CHECK(call->x[2] == 2);
    CHECK_FALSE(t.Step(g, true, 1, kMain, 2300));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 2310));  // once
    const auto shots = t.OwnerShots(kBoss, 2320);
    REQUIRE(shots);
    CHECK(shots->recent.back().kind == Kind::sleep);  // the copies' end with it
}

// Row 2207 (Barinade: "the game refused our prepare of key 0xf9cc0b80"; the same for every boss with a Shooter).
namespace {

// What the game's record `index` of kLightBall is now: its state, and one asked for (< 0: none).
void RecordIs(FakeGuest& g, std::int32_t index, std::uint8_t state, int asked = -1) {
    namespace R = CoopShotReflect::addr;
    MapRecord(g, kLightBall, index, kBall);
    const std::uint64_t record = g.Get<std::uint64_t>(g.Get<std::uint64_t>(kShooter + R::kShooterMap) + R::kEntryRecords) +
                                 static_cast<std::uint64_t>(index) * R::kRecordSize;
    g.Put<std::uint8_t>(record + R::kRecordState, state);
    g.Put<std::uint8_t>(record + R::kRecordAsked, static_cast<std::uint8_t>(asked < 0 ? 0 : asked));
    g.Put<std::uint8_t>(record + R::kRecordHasAsked, asked < 0 ? 0 : 1);
}

constexpr std::uint64_t kNone = ~std::uint64_t{0};  // prepare's -1

}  // namespace

// fix-phantom-only-flies-r4-0152 (581b5f208, B owner: '- ...LightBall' at 21038, the return 'made' at 21072, then no
// attack in 5.5 min): the game's reflect request writes its asked state into any record (main+0x3036470), also one
// whose ball has gone to sleep, and his attack is picked only while his one ball is at rest. A return that comes
// after its ball ended asks nothing of the record; it is still listed, so a copy whose ball flies sends it back.
TEST_CASE("fix-rally-ball-waits-for-player-0152: a copy says once that the owner's ball ended here unreturned") {
    for (const bool returned : {false, true}) {
        CAPTURE(returned);
        Table t;
        t.SetOn(true);
        FakeGuest g;
        CopyShot(t, g);  // the owner's record 2 is our 7, its shoot seq 6
        MapRecord(g, kLightBall, 7, kBall);
        RecordIs(g, 7, 2, -1);
        CHECK_FALSE(t.Step(g, false, 0, kMain, 1200));
        CHECK(t.TakeReturns().empty());  // in flight
        if (returned) {
            RecordIs(g, 7, 4, -1);
            CHECK(t.OurReturn(g, kBall, 1.0f, 1210));
            const auto back = t.TakeReturns();
            REQUIRE(back.size() == 1);
            CHECK_FALSE(back[0].over);
        }
        RecordIs(g, 7, 0, -1);  // the ball is over
        t.Step(g, false, 0, kMain, 1300);
        const auto out = t.TakeReturns();
        REQUIRE(out.size() == (returned ? 0 : 1));
        if (!returned) {
            CHECK(out[0].over);
            CHECK(out[0].actor == kBoss);
            CHECK(out[0].ball == kBall);
            CHECK(out[0].rally.key == kLightBall);
            CHECK(out[0].rally.index == 2);
            CHECK(out[0].rally.seq == 6);
        }
        t.Step(g, false, 0, kMain, 1400);
        CHECK(t.TakeReturns().empty());  // once
    }
}

TEST_CASE("fix-rally-ball-waits-for-player-0152: the owner takes 'over' for the ball in flight alone") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    OwnerShot(t, g);  // record 2, its shoot seq 2
    MapRecord(g, kLightBall, 2, kBall);
    RecordIs(g, 2, 2, -1);
    CHECK(Table::Flies(g, kBoss, kLightBall, 2));
    CHECK(t.OverBall(g, kBoss, {kLightBall, 2, 1, 0.0f}) == 0);  // an older shoot
    CHECK(t.OverBall(g, kBoss, {kLightBall, 2, 2, 0.0f}) == kBall);
    CHECK(t.ApplyReturn(kBoss, {kLightBall, 2, 2, 1.0f}, 3, 3, 2000) == Table::Verdict::applied);
    CHECK(t.OverBall(g, kBoss, {kLightBall, 2, 2, 0.0f}) == 0);  // sent back: that word is of no use any more
    RecordIs(g, 2, 4, -1);
    CHECK(Table::Flies(g, kBoss, kLightBall, 2));
    for (const std::uint8_t rest : {0, 1}) {
        RecordIs(g, 2, rest, -1);
        CHECK_FALSE(Table::Flies(g, kBoss, kLightBall, 2));
    }
}

TEST_CASE("fix-phantom-only-flies-r4-0152: a return whose ball is not in flight asks no reflect of its record") {
    struct Case {
        std::uint8_t state = 0;
        int asked = -1;
        bool flies = false;
    };
    for (const Case& k : {Case{0, -1, false}, Case{1, -1, false}, Case{2, 0, false}, Case{2, -1, true},
                          Case{4, -1, true}}) {
        CAPTURE(static_cast<int>(k.state));
        CAPTURE(k.asked);
        Table t;
        t.SetOn(true);
        FakeGuest g;
        OwnerShot(t, g);
        RecordIs(g, 2, k.state, k.asked);
        CHECK(t.ApplyReturn(kBoss, {kLightBall, 2, 2, 1.0f}, 3, 2, 2000) == Table::Verdict::applied);
        t.Picked(kBoss);
        const auto call = t.Step(g, false, 0, kMain, 2010);
        if (k.flies) {
            REQUIRE(call);
            CHECK(call->function == kMain + CoopShotReflect::addr::kRequestChangeStateReflected);
            CHECK(t.GetCounts().reflect_not_flying == 0);
            continue;
        }
        CHECK_FALSE(call);
        CHECK(t.GetCounts().reflect_not_flying == 1);
        CHECK(t.GetCounts().reflect_made == 0);
        CHECK_FALSE(t.Step(g, false, 0, kMain, 2020));  // not asked later either
        const auto shots = t.OwnerShots(kBoss, 2030);
        REQUIRE(shots);
        REQUIRE_FALSE(shots->recent.empty());
        CHECK(shots->recent.back().kind == Kind::reflect);  // the copies still get the return
        CHECK(t.ApplyReturn(kBoss, {kLightBall, 2, 2, 1.0f}, 2, 2, 2040) == Table::Verdict::repeat);
    }
}

// A copy: the owner's reflect of a record with no ball in flight here is not asked of the game either.
TEST_CASE("fix-phantom-only-flies-r4-0152: a copy asks no reflect of a record whose ball does not fly here") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyShot(t, g);  // the owner's record 2 is our 7
    RecordIs(g, 7, 0);
    Shot reflect = ShootShot(7, kLightBall, 2);
    reflect.kind = Kind::reflect;
    t.Receive(kBoss, List(7, {reflect}));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1100));
    CHECK(t.GetCounts().reflect_not_flying == 1);
    CHECK(t.GetCounts().reflect_made == 0);
}

TEST_CASE("row 2207: a refused prepare is asked again once a frame, its shoot waits, another record's call does not") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);  // the owner's 2 is our 7
    t.Receive(kBoss, List(8, {PrepareShot(5, kLightBall, 2), PrepareShot(6, kLightBall, 1), ShootShot(7, kLightBall, 1),
                              ShootShot(8, kLightBall, 2)}));
    auto call = t.Step(g, false, 0, kMain, 2000);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kPrepare);
    // Refused: in the same frame only the calls of other records go on; its own shoot waits behind it.
    call = t.Step(g, true, kNone, kMain, 2000);
    CHECK_FALSE(call);
    CHECK(t.GetCounts().asked_again == 1);
    CHECK(t.GetCounts().refused == 0);
    call = t.Step(g, false, 0, kMain, 2016);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kPrepare);
    const auto made = t.GetCounts().made;
    t.Step(g, true, 4, kMain, 2016);
    CHECK(t.GetCounts().made == made + 1);
    CHECK(t.GetCounts().asked_again == 1);
}

TEST_CASE("row 2207: calls of another key behind a refused prepare's own shoot do not wait for it") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    OwnPrepare(t, g, kOther, kNone, 1100);  // the other key's block
    t.Receive(kBoss, List(8, {PrepareShot(5, kLightBall, 2), PrepareShot(6, kLightBall, 1), ShootShot(7, kLightBall, 1),
                              PrepareShot(8, kOther, 0)}));
    REQUIRE(t.Step(g, false, 0, kMain, 2000));
    const auto other = t.Step(g, true, kNone, kMain, 2000);
    REQUIRE(other);
    CHECK(other->function == kMain + addr::kPrepare);
    CHECK(g.Get<std::uint32_t>(other->x[1] + addr::kPrepareKey) == kOther);
    CHECK_FALSE(t.Step(g, true, 0, kMain, 2000));
    const auto again = t.Step(g, false, 0, kMain, 2016);
    REQUIRE(again);
    CHECK(g.Get<std::uint32_t>(again->x[1] + addr::kPrepareKey) == kLightBall);
    CHECK_FALSE(t.Step(g, true, 1, kMain, 2016));  // made; its shoot is still behind it (no shoot block here)
    CHECK(t.GetCounts().not_prepared == 0);
    CHECK(t.GetCounts().refused == 0);
}

TEST_CASE("row 2207: a call of another record goes on past a refused prepare") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    Shot sleep = ShootShot(7, kLightBall, 2);
    sleep.kind = Kind::sleep;
    t.Receive(kBoss, List(7, {PrepareShot(5, kLightBall, 2), PrepareShot(6, kLightBall, 1), sleep}));
    REQUIRE(t.Step(g, false, 0, kMain, 2000));
    const auto call = t.Step(g, true, kNone, kMain, 2000);  // the owner's sleep of its 2 (our 7): it frees a record
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kSleep);
    CHECK(static_cast<std::int32_t>(call->x[2]) == 7);
    CHECK_FALSE(t.Step(g, true, 1, kMain, 2000));  // not asked again in the same frame
    const auto again = t.Step(g, false, 0, kMain, 2016);
    REQUIRE(again);
    CHECK(again->function == kMain + addr::kPrepare);
}

TEST_CASE("row 2207: a prepare refused for kRetryMs is given up, counted once, with the records' states") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    t.TakeNotes();
    RecordIs(g, 7, 1);
    t.Receive(kBoss, List(7, {PrepareShot(5, kLightBall, 2), PrepareShot(6, kLightBall, 1), ShootShot(7, kLightBall, 1)}));
    for (std::uint64_t now = 2000; now <= 2000 + Table::kRetryMs; now += 100) {
        REQUIRE(t.Step(g, false, 0, kMain, now));
        CHECK_FALSE(t.Step(g, true, kNone, kMain, now));
    }
    CHECK(t.GetCounts().refused == 1);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 4000));  // its shoot is of no record of ours: not made
    CHECK(t.GetCounts().not_prepared == 1);
    bool said = false;
    for (const std::string& n : t.TakeNotes()) {
        said = said || n.find("record states 0 0 0 0 0 0 0 1") != std::string::npos;
    }
    CHECK(said);
}

TEST_CASE("row 2207: a refused prepare the owner put back meanwhile is not made") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    Shot sleep = ShootShot(7, kLightBall, 1);
    sleep.kind = Kind::sleep;
    t.Receive(kBoss, List(7, {PrepareShot(5, kLightBall, 2), PrepareShot(6, kLightBall, 1), sleep}));
    REQUIRE(t.Step(g, false, 0, kMain, 2000));
    CHECK_FALSE(t.Step(g, true, kNone, kMain, 2000));
    CHECK(t.GetCounts().prepare_over == 1);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 2016));
    CHECK(t.GetCounts().refused == 0);
}

TEST_CASE("row 2207: ours: a prepared record the game put back with its attack is sent as a sleep, once") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::owner, 1));
    OwnPrepare(t, g, kLightBall, 2, 1000);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1010));  // its records cannot be read: nothing guessed
    CHECK(t.OwnerShots(kBoss, 1010)->seq == 1);
    RecordIs(g, 2, 0, 1);  // asked prepared, not taken over yet
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1020));
    CHECK(t.OwnerShots(kBoss, 1020)->seq == 1);
    RecordIs(g, 2, 1);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1030));
    CHECK(t.OwnerShots(kBoss, 1030)->seq == 1);
    RecordIs(g, 2, 1, 0);  // OneShotPrapreShooterSleep
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1040));
    RecordIs(g, 2, 0);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1050));
    const auto shots = t.OwnerShots(kBoss, 1050);
    REQUIRE(shots);
    CHECK(shots->seq == 2);
    CHECK(shots->recent.back().kind == Kind::sleep);
    CHECK(shots->recent.back().asked == 2);
    CHECK(shots->recent.back().key == kLightBall);
}

TEST_CASE("row 2207: a copy's game puts back a record the owner still holds: prepared again, once") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    RecordIs(g, 7, 1);
    CHECK_FALSE(t.Step(g, false, 0, kMain, 2000));
    RecordIs(g, 7, 1, 0);
    const auto call = t.Step(g, false, 0, kMain, 2010);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kPrepare);
    RecordIs(g, 7, 0, 1);
    CHECK_FALSE(t.Step(g, true, 7, kMain, 2010));
    CHECK(t.GetCounts().remade == 1);
    RecordIs(g, 7, 0);  // and again: not a second time
    CHECK_FALSE(t.Step(g, false, 0, kMain, 2020));
    CHECK(t.GetCounts().remade == 1);
}

TEST_CASE("row 2207: an owner that prepares a record we still hold for it: ours goes back first, then it is made") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    t.Receive(kBoss, List(6, {PrepareShot(5, kLightBall, 2), PrepareShot(6, kLightBall, 2)}));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 2000));
    auto call = t.Step(g, false, 0, kMain, 2016);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kSleep);
    CHECK(static_cast<std::int32_t>(call->x[2]) == 7);
    call = t.Step(g, true, 1, kMain, 2016);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kPrepare);
    CHECK(t.GetCounts().reclaimed == 1);
}

TEST_CASE("row 2207: the same with our own AI's node waiting on it: the node keeps it, no call is made") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyWithPrepared(t, g);
    CHECK(OwnPrepare(t, g, kLightBall, 0, 1500).x0 == 7);  // given to our node
    t.Receive(kBoss, List(6, {PrepareShot(5, kLightBall, 2), PrepareShot(6, kLightBall, 2)}));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 2000));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 2016));
    CHECK(t.GetCounts().reclaimed == 1);
    CHECK(t.GetCounts().refused == 0);
}

TEST_CASE("row 2207: a prepare our own AI's node carried and the game refused is asked again") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    t.Receive(kBoss, List(0, {}));
    t.Receive(kBoss, List(1, {PrepareShot(1, kLightBall, 2)}));
    for (const std::uint64_t answer : {kNone, std::uint64_t{3}}) {
        g.Prepare(kParams, kLightBall, -1, 8.5f);
        Seen seen;
        const Answer a = t.OnCall(ReaderOf(g), Kind::prepare, kShooter, kParams, 0, false, &seen, WriterOf(g));
        CHECK_FALSE(a.skip);
        REQUIRE(seen.carry);
        t.OnDone(seen, answer, 1000);
    }
    CHECK(t.GetCounts().prepare_carried == 1);
    CHECK(t.GetCounts().refused == 0);
    CHECK(t.GetCounts().asked_again == 1);
}

// Row 2297 (Ganondorf: "refused our prepare of key 0x22c6d8cd ... 0 held for the owner ... record states 2"): the light
// ball has one record, and the last ball still flew here after it had ended in the owner's game.
namespace {

// The light ball's records here: `states`, no more.
void Records(FakeGuest& g, const std::vector<std::uint8_t>& states) {
    namespace R = CoopShotReflect::addr;
    for (std::size_t i = 0; i < states.size(); ++i) {
        RecordIs(g, static_cast<std::int32_t>(i), states[i]);
    }
    const std::uint64_t slot = g.Get<std::uint64_t>(kShooter + R::kShooterMap);
    g.Put<std::uint32_t>(slot + R::kEntryCount, static_cast<std::uint32_t>(states.size()));
}

// A copy that shot the owner's ball (its record 0, our `local`): it flies here.
void CopyFlying(Table& t, FakeGuest& g, std::uint64_t local) {
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    OwnPrepare(t, g, kLightBall, kNone, 100);  // the key's prepare block
    t.Receive(kBoss, List(0, {}));
    g.Put<std::uint32_t>(kParams + addr::kShootKey, kLightBall);
    Seen own;
    REQUIRE(t.OnCall(ReaderOf(g), Kind::shoot, kShooter, kParams, 0, false, &own).skip);  // and its shoot block
    t.Receive(kBoss, List(2, {PrepareShot(1, kLightBall, 0), ShootShot(2, kLightBall, 0)}));
    REQUIRE(t.Step(g, false, 0, kMain, 1000));           // malloc
    REQUIRE(t.Step(g, true, kBlock, kMain, 1000));       // prepare
    REQUIRE(t.Step(g, true, local, kMain, 1000));        // shoot
    REQUIRE_FALSE(t.Step(g, true, 1, kMain, 1000));
    REQUIRE(t.GetCounts().made == 2);
}

}  // namespace

TEST_CASE("row 2297: the owner's next prepare of a record whose last shot still flies here ends it, then is made") {
    for (const std::uint8_t state : {std::uint8_t{2}, std::uint8_t{4}}) {
        Table t;
        t.SetOn(true);
        FakeGuest g;
        CopyFlying(t, g, 0);
        Records(g, {state});
        CHECK_FALSE(t.Step(g, false, 0, kMain, 1500));  // nothing asked for: the ball flies on
        t.Receive(kBoss, List(4, {PrepareShot(3, kLightBall, 0), ShootShot(4, kLightBall, 0)}));
        REQUIRE(t.Step(g, false, 0, kMain, 2000));
        CHECK_FALSE(t.Step(g, true, kNone, kMain, 2000));  // refused: its one record is in the air
        auto call = t.Step(g, false, 0, kMain, 2016);
        REQUIRE(call);
        CHECK(call->function == kMain + addr::kSleep);
        CHECK(call->x[1] == kLightBall);
        CHECK(static_cast<std::int32_t>(call->x[2]) == 0);
        RecordIs(g, 0, state, 0);  // asked to sleep
        call = t.Step(g, true, 1, kMain, 2016);
        REQUIRE(call);
        CHECK(call->function == kMain + addr::kPrepare);
        CHECK_FALSE(t.Step(g, true, kNone, kMain, 2016));  // its bullet sleeps in a later frame
        RecordIs(g, 0, 0);
        call = t.Step(g, false, 0, kMain, 2032);
        REQUIRE(call);
        CHECK(call->function == kMain + addr::kPrepare);
        call = t.Step(g, true, 0, kMain, 2032);
        REQUIRE(call);  // and the ball the player missed before
        CHECK(call->function == kMain + addr::kShoot);
        CHECK_FALSE(t.Step(g, true, 1, kMain, 2032));
        CHECK(t.GetCounts().old_shot_ended == 1);
        CHECK(t.GetCounts().refused == 0);
        CHECK(t.GetCounts().made == 4);
    }
}

TEST_CASE("row 2297: a shot from before this owner's list is ended only after kUnnamedMs, another live one never") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyFlying(t, g, 1);      // the owner's 0 is our 1
    Records(g, {2, 2});       // our 0 flies too: no owner's record
    t.Receive(kBoss, List(3, {PrepareShot(3, kLightBall, 1)}));  // the owner's other record
    REQUIRE(t.Step(g, false, 0, kMain, 2000));
    CHECK_FALSE(t.Step(g, true, kNone, kMain, 2000));
    auto call = t.Step(g, false, 0, kMain, 2016);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kPrepare);
    CHECK_FALSE(t.Step(g, true, kNone, kMain, 2016));
    call = t.Step(g, false, 0, kMain, 2000 + Table::kUnnamedMs);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kSleep);
    CHECK(static_cast<std::int32_t>(call->x[2]) == 0);
}

TEST_CASE("row 2297: no shot is ended while a record is free or held, or when the game would refuse the sleep") {
    const std::vector<std::vector<std::uint8_t>> cases{{2, 0}, {1}, {5}};
    for (const auto& states : cases) {
        Table t;
        t.SetOn(true);
        FakeGuest g;
        CopyFlying(t, g, 0);
        Records(g, states);
        t.Receive(kBoss, List(3, {PrepareShot(3, kLightBall, 0)}));
        for (std::uint64_t now = 2000; now <= 2000 + Table::kRetryMs; now += 100) {
            const auto call = t.Step(g, false, 0, kMain, now);
            REQUIRE(call);
            CHECK(call->function == kMain + addr::kPrepare);
            CHECK_FALSE(t.Step(g, true, kNone, kMain, now));
        }
        CHECK(t.GetCounts().old_shot_ended == 0);
        CHECK(t.GetCounts().refused == 1);
    }
}

TEST_CASE("row 2297: a prepare our own AI carried into a sent back ball's record is a new ball, not that one") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    CopyShot(t, g);
    Shot reflect = ShootShot(7, kLightBall, 2);
    reflect.kind = Kind::reflect;
    t.Receive(kBoss, List(7, {reflect}));
    REQUIRE(t.Step(g, false, 0, kMain, 1100));
    REQUIRE_FALSE(t.Step(g, true, 1, kMain, 1100));
    REQUIRE(t.GetCounts().reflect_made == 1);
    // That ball ended unsaid; our node's own prepare carries the owner's next one into the same record.
    t.Receive(kBoss, List(8, {PrepareShot(8, kLightBall, 2)}));
    g.Prepare(kParams, kLightBall, -1, 8.5f);
    Seen seen;
    REQUIRE_FALSE(t.OnCall(ReaderOf(g), Kind::prepare, kShooter, kParams, 0, false, &seen, WriterOf(g)).skip);
    REQUIRE(seen.carry);
    t.OnDone(seen, 7, 1200);
    RecordIs(g, 7, 1);
    At(g, kBoss, 0.0f);
    At(g, kBall, 1.0f);  // charged at the boss
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1300));
    CHECK(t.GetCounts().reflect_ended == 0);
}

TEST_CASE("row 2297: our record made for another of the owner's records is no more its old one's") {
    IndexMap m;
    m.Took(kLightBall, 0, 7);
    m.Took(kLightBall, 1, 7);
    CHECK_FALSE(m.Local(kLightBall, 0));
    CHECK(m.Local(kLightBall, 1) == 7);
    CHECK(m.Owner(kLightBall, 7) == 1);
}

// fix-rally-ball-origin-0152 (game run t22, Phantom Ganon, the other game's ball "at 0.00 0.00 0.00" after each parry):
// the owner's game makes his parry as prepare + shoot of the ball in flight, and that prepare names no socket and has
// no place (the game takes none for a bullet that is awake). Ours is asleep by then: the game would wake it at 0 0 0.
namespace {
constexpr std::uint64_t kNoName = 0x6000000;  // a name that is "" (the fake reads 0 there)

Shot ParryPrepare(std::uint32_t seq, std::uint32_t key, std::int32_t index) {
    Shot s = PrepareShot(seq, key, index);
    s.asked = index;
    s.tail.fill(0);
    return s;
}

// Our caller's calls for the next 100 ms, each answered with `result`.
std::vector<CoopPuppet::Call> Calls(Table& t, FakeGuest& g, std::uint64_t from_ms, std::uint64_t result) {
    std::vector<CoopPuppet::Call> out;
    for (std::uint64_t ms = from_ms; ms < from_ms + 100; ms += 10) {
        auto call = t.Step(g, false, 0, kMain, ms);
        while (call) {
            out.push_back(*call);
            call = t.Step(g, true, result, kMain, ms);
        }
    }
    return out;
}

std::array<float, 3> PlaceIn(FakeGuest& g, const CoopPuppet::Call& prepare) {
    return g.Get<std::array<float, 3>>(prepare.x[1] + addr::kPrepareTail);
}
}  // namespace

TEST_CASE("rally ball origin: PlaceUnset is a prepare at 0 0 0, SetPlace gives it a place and a plain 3x3") {
    Shot s = ParryPrepare(1, kLightBall, 0);
    CHECK(PlaceUnset(s));
    CHECK_FALSE(PlaceUnset(PrepareShot(1, kLightBall, 0)));  // 3.25
    CHECK_FALSE(PlaceUnset(ShootShot(1, kLightBall, 0)));
    SetPlace(s, {1.0f, 2.0f, 3.0f});
    CHECK_FALSE(PlaceUnset(s));
    std::array<float, 12> v{};
    std::memcpy(v.data(), s.tail.data(), sizeof v);
    CHECK(v == std::array<float, 12>{1.0f, 2.0f, 3.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f});
    // A 3x3 the owner set stays.
    Shot turned = ParryPrepare(1, kLightBall, 0);
    const float half = 0.5f;
    std::memcpy(turned.tail.data() + 12, &half, sizeof half);
    SetPlace(turned, {1.0f, 2.0f, 3.0f});
    std::memcpy(v.data(), turned.tail.data(), sizeof v);
    CHECK(v[3] == 0.5f);
    CHECK(v[7] == 0.0f);
}

TEST_CASE("rally ball origin: his parry's prepare of a ball we ended at our boss is made where it ended, not at 0 0 0") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Put<std::uint64_t>(kParams + addr::kPrepareName, kNoName);
    CopyShot(t, g);  // the owner's record 2 is our 7
    RecordIs(g, 7, 4);
    At(g, kBoss, 20.0f);
    At(g, kBall, 21.0f);
    CHECK(t.OurReturn(g, kBall, 1.0f, 1200));
    REQUIRE(t.Step(g, false, 0, kMain, 1210));  // ended at our boss
    CHECK_FALSE(t.Step(g, true, 1, kMain, 1210));
    RecordIs(g, 7, 0);
    At(g, kBall, 0.0f);  // (asleep: where the game keeps it says nothing)
    t.Receive(kBoss, List(8, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, 2), ParryPrepare(7, kLightBall, 2),
                              ShootShot(8, kLightBall, 2)}));
    const auto calls = Calls(t, g, 1300, 7);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].function == kMain + addr::kPrepare);
    CHECK(PlaceIn(g, calls[0]) == std::array<float, 3>{21.0f, 0.0f, 0.0f});
    CHECK(g.Get<float>(calls[0].x[1] + addr::kPrepareTail + 12) == 1.0f);  // the plain 3x3
    CHECK(calls[1].function == kMain + addr::kShoot);
    CHECK(t.GetCounts().placed == 1);
    CHECK(Noted(t, "no place of its own, made here at 21.00 0.00 0.00 (where it was last seen here at him)"));
}

TEST_CASE("rally ball origin: a ball that ended far from our boss is made at our boss for his parry") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Put<std::uint64_t>(kParams + addr::kPrepareName, kNoName);
    CopyShot(t, g);
    RecordIs(g, 7, 4);
    At(g, kBoss, 20.0f);
    At(g, kBall, 29.0f);  // sent back 9 m from him, and it bursts there in this game
    CHECK(t.OurReturn(g, kBall, 1.0f, 1200));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1210));
    RecordIs(g, 7, 0);
    t.Receive(kBoss, List(8, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, 2), ParryPrepare(7, kLightBall, 2),
                              ShootShot(8, kLightBall, 2)}));
    const auto calls = Calls(t, g, 1300, 7);
    REQUIRE_FALSE(calls.empty());
    CHECK(calls[0].function == kMain + addr::kPrepare);
    CHECK(PlaceIn(g, calls[0]) == std::array<float, 3>{20.0f, 0.0f, 0.0f});
    CHECK(Noted(t, "(our boss's place)"));
}

TEST_CASE("rally ball origin: a ball that burst here at the player is made where it left our boss, not at his root") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Put<std::uint64_t>(kParams + addr::kPrepareName, kNoName);
    CopyShot(t, g);
    RecordIs(g, 7, 2);
    At(g, kBoss, 20.0f);
    std::uint64_t ms = 1200;
    for (const float x : {22.0f, 24.0f, 29.0f}) {  // out from him, to the player
        At(g, kBall, x);
        CHECK_FALSE(t.Step(g, false, 0, kMain, ms += 10));
    }
    RecordIs(g, 7, 0);  // burst there before the owner's reflect came
    t.Receive(kBoss, List(8, {PrepareShot(5, kLightBall, 2), ShootShot(6, kLightBall, 2), ParryPrepare(7, kLightBall, 2),
                              ShootShot(8, kLightBall, 2)}));
    const auto calls = Calls(t, g, 1300, 7);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].function == kMain + addr::kPrepare);
    CHECK(PlaceIn(g, calls[0]) == std::array<float, 3>{22.0f, 0.0f, 0.0f});
}

TEST_CASE("rally ball origin: a copy that never saw the ball (joined in the volley) makes his parry's ball at our boss") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Put<std::uint64_t>(kParams + addr::kPrepareName, kNoName);
    StartedCopy(t, g, 6);
    At(g, kBoss, 20.0f);
    t.Receive(kBoss, List(8, {ParryPrepare(7, kLightBall, 2), ShootShot(8, kLightBall, 2)}));
    const auto call = RunNext(t, g, 7, 1300);
    REQUIRE(call);
    CHECK(call->function == kMain + addr::kPrepare);
    CHECK(PlaceIn(g, *call) == std::array<float, 3>{20.0f, 0.0f, 0.0f});
}

TEST_CASE("rally ball origin: a prepare with a place of its own, or on a named socket, is made as the owner sent it") {
    SUBCASE("its own place") {
        Table t;
        t.SetOn(true);
        FakeGuest g;
        g.Put<std::uint64_t>(kParams + addr::kPrepareName, kNoName);
        StartedCopy(t, g, 6);
        At(g, kBoss, 20.0f);
        t.Receive(kBoss, List(7, {PrepareShot(7, kLightBall, 2)}));
        const auto call = RunNext(t, g, 7, 1300);
        REQUIRE(call);
        CHECK(PlaceIn(g, *call) == std::array<float, 3>{3.25f, 0.0f, 0.0f});
        CHECK(t.GetCounts().placed == 0);
    }
    SUBCASE("a named socket: the game puts it there") {
        Table t;
        t.SetOn(true);
        FakeGuest g;
        g.Put<std::uint64_t>(kParams + addr::kPrepareName, kNoName);
        g.Put<char>(kNoName, 'H');
        StartedCopy(t, g, 6);
        At(g, kBoss, 20.0f);
        t.Receive(kBoss, List(7, {ParryPrepare(7, kLightBall, 2)}));
        const auto call = RunNext(t, g, 7, 1300);
        REQUIRE(call);
        CHECK(PlaceIn(g, *call) == std::array<float, 3>{0.0f, 0.0f, 0.0f});
        CHECK(t.GetCounts().placed == 0);
    }
}

TEST_CASE("rally ball origin: with no place read here either, the ball is not made") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Put<std::uint64_t>(kParams + addr::kPrepareName, kNoName);
    StartedCopy(t, g, 6);
    At(g, kBoss, std::numeric_limits<float>::quiet_NaN());
    t.Receive(kBoss, List(7, {ParryPrepare(7, kLightBall, 2)}));
    for (const auto& call : Calls(t, g, 1300, 7)) {
        CHECK(call.function != kMain + addr::kPrepare);
    }
    CHECK(t.GetCounts().not_placed == 1);
    CHECK(t.GetCounts().placed == 0);
    CHECK(Noted(t, "has no place and our boss's was not read: not made"));
}

TEST_CASE("rally ball origin: our own AI's prepare that carries the owner's gets the place too") {
    Table t;
    t.SetOn(true);
    FakeGuest g;
    g.Boss(kBoss, kShooter);
    t.Publish(Part(Role::copy));
    At(g, kBoss, 20.0f);
    t.Receive(kBoss, List(1, {}));
    t.Receive(kBoss, List(2, {ParryPrepare(2, kLightBall, 4)}));
    CHECK_FALSE(t.Step(g, false, 0, kMain, 1000));  // no block: our caller cannot make it
    g.Prepare(kParams, kLightBall, 3, 0.0f);
    g.Put<std::uint64_t>(kParams + addr::kPrepareName, kNoName);
    Seen seen;
    const Answer a = t.OnCall(ReaderOf(g), Kind::prepare, kShooter, kParams, 0, false, &seen, WriterOf(g));
    CHECK_FALSE(a.skip);
    CHECK(seen.carry);
    CHECK(g.Get<std::array<float, 3>>(kParams + addr::kPrepareTail) == std::array<float, 3>{20.0f, 0.0f, 0.0f});
    CHECK(t.GetCounts().placed == 1);
}
