// SPDX-License-Identifier: GPL-3.0-or-later
// fix-twinrova-field: the ice or fire a Twinrova shot leaves lies where the owner's lies (coop_boss_fields.h), with a
// fake guest memory.
#include <set>
#include <doctest/doctest.h>

#include <array>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_boss_fields.h"
#include "coop_shot_reflect.h"

using namespace CoopBossFields;
namespace sh = CoopBossShooter::addr;
namespace rf = CoopShotReflect::addr;

namespace {

constexpr std::uint64_t kMain = 0x8000000;
constexpr std::uint64_t kPart = 0x1000000, kPartShooter = 0x1100000, kRecords = 0x1200000;
constexpr std::uint64_t kBeam = 0x1300000, kBeamShooter = 0x1400000, kHandle = 0x1500000;
constexpr std::uint64_t kParams = 0x2000000, kBlock = 0x3000000;
constexpr std::uint32_t kIceBeam = 0x5555;
constexpr std::uint64_t kAreaRecords = 0x1600000;  // the fields of the beam's own Shooter

struct FakeGuest : CoopPuppet::Guest {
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
        for (std::size_t i = 0; i < size; ++i) bytes[address + i] = b[i];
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
    void Actor(std::uint64_t actor, std::uint64_t shooter) {
        Put<std::uint64_t>(actor + sh::kActorComponents, actor + 0x800);
        Put<std::uint64_t>(actor + 0x800 + sh::kComponentShooter, shooter);
        Put<std::uint64_t>(shooter + sh::kShooterOwner, actor);
    }
    std::map<std::uint64_t, std::uint8_t> bytes;
};

// Kotake with two records of her beam; the one at `index` flies.
struct Game {
    explicit Game(Role role, std::int32_t index) {
        g.Actor(kPart, kPartShooter);
        g.Actor(kBeam, kBeamShooter);
        g.Put<std::uint64_t>(kPartShooter + rf::kShooterMap, kPartShooter + 0x100);
        g.Put<std::uint32_t>(kPartShooter + rf::kShooterSlots, 1);
        g.Put<std::uint32_t>(kPartShooter + 0x100, kIceBeam);
        g.Put<std::uint32_t>(kPartShooter + 0x100 + rf::kEntryCount, 2);
        g.Put<std::uint64_t>(kPartShooter + 0x100 + rf::kEntryRecords, kRecords);
        record = kRecords + static_cast<std::uint64_t>(index) * rf::kRecordSize;
        g.Put<std::uint64_t>(record + rf::kRecordShot + rf::kHandleHolder, kHandle);
        g.Put<std::uint64_t>(kHandle + rf::kHolderActor, kBeam);
        g.Put<std::uint64_t>(kBeamShooter + rf::kShooterMap, kBeamShooter + 0x100);
        g.Put<std::uint32_t>(kBeamShooter + rf::kShooterSlots, 1);
        g.Put<std::uint32_t>(kBeamShooter + 0x100, kChemicalArea);
        g.Put<std::uint32_t>(kBeamShooter + 0x100 + rf::kEntryCount, 8);
        g.Put<std::uint64_t>(kBeamShooter + 0x100 + rf::kEntryRecords, kAreaRecords);
        State(2);
        t.Publish(std::vector<Member>{{kPart, role, 2, "Enemy_DungeonBoss_Kotake"}});
    }
    void State(std::uint8_t state) { g.Put<std::uint8_t>(record + rf::kRecordState, state); }
    // A field of the beam's own Shooter: 2 up, 0 asleep.
    void Area(std::int32_t index, std::uint8_t state) {
        g.Put<std::uint8_t>(kAreaRecords + static_cast<std::uint64_t>(index) * rf::kRecordSize + rf::kRecordState, state);
    }
    void Decides(std::uint8_t player, Role role) {
        t.Publish(std::vector<Member>{{kPart, role, player, "Enemy_DungeonBoss_Kotake"}});
    }
    CoopBossShooter::Answer Call(Kind kind, std::uint64_t result, bool module_call = false) {
        const Reader read = [this](std::uint64_t a, void* out, std::size_t n) { return g.Read(a, out, n); };
        Seen seen;
        const auto a = t.OnCall(read, kind, kBeamShooter, kParams, module_call, kMain, &seen);
        if (!a.skip) t.OnDone(seen, result, 1000);
        return a;
    }
    // The beam's own node leaves a field at x: prepare, then shoot.
    std::array<CoopBossShooter::Answer, 2> OwnField(float x) {
        std::array<CoopBossShooter::Answer, 2> out;
        g.bytes.erase(g.bytes.lower_bound(kParams), g.bytes.lower_bound(kParams + sh::kPrepareSize));
        g.Put<std::uint32_t>(kParams + sh::kPrepareKey, kChemicalArea);
        g.Put<std::int32_t>(kParams + sh::kPrepareIndex, -1);
        g.Put<float>(kParams + sh::kPrepareTail, x);
        out[0] = Call(Kind::prepare, 0);
        g.bytes.erase(g.bytes.lower_bound(kParams), g.bytes.lower_bound(kParams + sh::kPrepareSize));
        g.Put<std::uint64_t>(kParams, kMain + sh::kShootTableB);
        g.Put<std::uint32_t>(kParams + sh::kShootList, sh::kListCapacity);
        g.Put<std::uint64_t>(kParams + sh::kShootList + sh::kListEntries, kParams + sh::kShootList + sh::kListFirst);
        g.Put<std::uint32_t>(kParams + sh::kShootList + sh::kListCount, values);
        for (std::uint32_t i = 0; i < values; ++i) {  // 3 floats each, with a long name
            const std::uint64_t entry = kParams + sh::kShootList + sh::kListFirst + i * sh::kEntrySize;
            g.Put<std::uint32_t>(entry, static_cast<std::uint32_t>(coop::protocol::ShooterValueType::vec3));
            g.Put<std::uint64_t>(entry + sh::kEntryName, entry + sh::kEntryText);
            g.Put<std::uint32_t>(entry + sh::kEntryNameRoom, sh::kEntryTextRoom);
            const std::string name(60, static_cast<char>('a' + i));
            g.Write(entry + sh::kEntryText, name.data(), name.size());
        }
        g.Put<std::uint32_t>(kParams + sh::kShootKey, kChemicalArea);
        g.Put<float>(kParams + 0x198c, x);
        out[1] = Call(Kind::shoot, 1);
        return out;
    }
    std::optional<CoopPuppet::Call> Step(bool after, std::uint64_t result, std::uint64_t now) {
        return t.Step(
            g, after, result, kMain, now, [this](std::uint64_t, std::uint32_t, std::int32_t) { return local; },
            [this](std::uint64_t actor) { return !destroyed.contains(actor); });
    }
    FakeGuest g;
    Table t;
    std::uint64_t record = 0;
    std::optional<std::int32_t> local;
    std::set<std::uint64_t> destroyed;  // no longer actors, their bytes left as they were
    std::uint32_t values = 0;  // in the shoot call's list
};

Fields OwnersField(float x) {
    Game owner(Role::owner, 0);
    CHECK_FALSE(owner.OwnField(x)[0].skip);  // the owner's own runs
    return *owner.t.OwnerFields(kPart, 1100);
}

}  // namespace

TEST_CASE("the owner sends the field its Twinrova shot left, with the shot and the place") {
    Game owner(Role::owner, 1);
    REQUIRE(owner.t.OwnerFields(kPart, 900));
    CHECK(*owner.t.OwnerFields(kPart, 900) == Fields{});  // it says that it sends them
    owner.OwnField(12.5f);
    const Fields f = *owner.t.OwnerFields(kPart, 1100);
    CHECK(f.seq == 1);
    REQUIRE(f.recent.size() == 1);
    CHECK(f.recent[0].shot_key == kIceBeam);
    CHECK(f.recent[0].shot_index == 1);
    CHECK(coop::protocol::ValidShotField(f.recent[0]));
    CHECK(owner.t.OwnerFields(kPart, 1000 + kKeepMs)->recent.empty());
    CHECK(owner.t.OwnerFields(kPart, 1000 + kKeepMs)->seq == 1);
}

TEST_CASE("a copy's Twinrova shot leaves the owner's field at the owner's place, once, and none of its own") {
    Game copy(Role::copy, 1);
    // Until its owner says that it sends them (an older one): its own, as before.
    CHECK_FALSE(copy.OwnField(3.0f)[0].skip);
    copy.t.Receive(kPart, Fields{}, 1000);
    const auto own = copy.OwnField(3.0f);
    CHECK(own[0].skip);
    CHECK(own[0].x0 == 0);  // as taken: the shot's AI goes on
    CHECK(own[1].skip);
    CHECK(own[1].x0 == 1);
    CHECK(copy.t.GetCounts().kept_out == 1);
    CHECK_FALSE(copy.Step(false, 0, 1000));

    const Fields sent = OwnersField(12.5f);  // (the owner's record 0 is our 1)
    copy.local = 1;
    copy.State(1);
    copy.t.Receive(kPart, sent, 1100);
    copy.t.Receive(kPart, sent, 1110);
    CHECK_FALSE(copy.Step(false, 0, 1120));  // prepared, not shot yet: it waits
    copy.State(2);
    auto c = copy.Step(false, 0, 1130);
    REQUIRE(c);
    CHECK(c->function == kMain + sh::kMalloc);
    c = copy.Step(true, kBlock, 1130);
    REQUIRE(c);
    CHECK(c->function == kMain + sh::kPrepare);
    CHECK(c->x[0] == kBeamShooter);
    CHECK(copy.g.Get<std::uint32_t>(c->x[1] + sh::kPrepareKey) == kChemicalArea);
    CHECK(copy.g.Get<float>(c->x[1] + sh::kPrepareTail) == 12.5f);
    // Our own call goes through.
    copy.g.Put<std::uint32_t>(kParams + sh::kPrepareKey, kChemicalArea);
    CHECK_FALSE(copy.Call(Kind::prepare, 0, true).skip);
    c = copy.Step(true, 4, 1130);
    REQUIRE(c);
    CHECK(c->function == kMain + sh::kShoot);
    CHECK(copy.g.Get<std::int32_t>(c->x[1] + sh::kShootIndex) == 4);
    CHECK(copy.g.Get<float>(c->x[1] + 0x198c) == 12.5f);
    CHECK_FALSE(copy.Step(true, 1, 1130));
    CHECK(copy.t.GetCounts().made == 1);
    CHECK_FALSE(copy.Step(false, 0, 1140));  // once
}

TEST_CASE("an owner's field is not made late, not replayed to a newcomer, and solo shots are the game's own") {
    const Fields sent = OwnersField(12.5f);
    Game late(Role::copy, 0);
    late.t.Receive(kPart, sent, 1000);  // the first list: from before we came
    CHECK_FALSE(late.Step(false, 0, 1000));

    Game gone(Role::copy, 0);
    gone.t.Receive(kPart, Fields{}, 1000);
    gone.State(0);  // its shot is back asleep
    gone.t.Receive(kPart, sent, 1000);
    CHECK_FALSE(gone.Step(false, 0, 1100));
    CHECK_FALSE(gone.Step(false, 0, 1001 + kWaitMs));
    CHECK(gone.t.GetCounts().missed == 1);
    // Made ours: our own shots leave their own again, and our count starts.
    gone.State(2);
    gone.t.Publish(std::vector<Member>{{kPart, Role::owner, 1, "Enemy_DungeonBoss_Kotake"}});
    CHECK_FALSE(gone.OwnField(1.0f)[0].skip);
    CHECK(gone.t.OwnerFields(kPart, 1000)->seq == 1);
    // No session: nothing kept, nothing held back.
    gone.t.Publish({});
    CHECK_FALSE(gone.OwnField(1.0f)[1].skip);
    CHECK_FALSE(gone.t.OwnerFields(kPart, 1000));
}

TEST_CASE("a clock read a moment before the field came loses no field") {
    Game owner(Role::owner, 0);
    owner.OwnField(12.5f);  // at 1000
    CHECK(owner.t.OwnerFields(kPart, 999)->recent.size() == 1);
    Game copy(Role::copy, 1);
    copy.local = 1;
    copy.t.Receive(kPart, Fields{}, 1000);
    copy.t.Receive(kPart, OwnersField(12.5f), 1101);
    const auto c = copy.Step(false, 0, 1100);
    REQUIRE(c);
    CHECK(c->function == kMain + sh::kMalloc);
    CHECK(copy.t.GetCounts().missed == 0);
}

TEST_CASE("a field whose shot does not fly here does not hold back the next one of the same boss") {
    Game copy(Role::copy, 1);  // our record 1 flies, 0 is asleep
    copy.t.Receive(kPart, Fields{}, 1000);
    Fields sent = OwnersField(12.5f);  // of record 0
    Field second = sent.recent[0];
    second.seq = second.shoot.seq = sent.seq = 2;
    sent.live = {1, 2};
    second.shot_index = 1;
    const float x = 20.0f;
    std::memcpy(second.tail.data(), &x, sizeof x);
    sent.recent.push_back(second);
    copy.t.Receive(kPart, sent, 1000);
    const auto live = [](std::uint64_t) { return true; };
    const auto same = [](std::uint64_t, std::uint32_t, std::int32_t index) { return std::optional(index); };
    REQUIRE(copy.t.Step(copy.g, false, 0, kMain, 1010, same, live));  // (its block)
    const auto c = copy.t.Step(copy.g, true, kBlock, kMain, 1010, same, live);
    REQUIRE(c);
    CHECK(c->function == kMain + sh::kPrepare);
    CHECK(copy.g.Get<float>(c->x[1] + sh::kPrepareTail) == x);
    // The first is still waited for, then left out.
    REQUIRE(copy.t.Step(copy.g, true, 0, kMain, 1010, same, live));
    CHECK_FALSE(copy.t.Step(copy.g, true, 1, kMain, 1010, same, live));
    CHECK(copy.t.GetCounts().made == 1);
    CHECK_FALSE(copy.t.Step(copy.g, false, 0, kMain, 1001 + kWaitMs, same, live));
    CHECK(copy.t.GetCounts().missed == 1);
}

TEST_CASE("fields too large for one sample: the oldest are left out, the boss's sample still goes") {
    Game owner(Role::owner, 0);
    owner.values = coop::protocol::kMaxShooterBodyValues;
    for (float x : {1.0f, 2.0f, 3.0f}) owner.OwnField(x);
    coop::protocol::ObjectSample s;
    s.id = {coop::protocol::ObjectKind::placed, 0, 0x1234};
    s.epoch = 3;
    s.state.time = {100, 1};
    s.state.shot_fields = owner.t.OwnerFields(kPart, 1100);
    REQUIRE(s.state.shot_fields);
    CHECK(s.state.shot_fields->seq == 3);
    REQUIRE_FALSE(s.state.shot_fields->recent.empty());
    CHECK(s.state.shot_fields->recent.back().seq == 3);
    CHECK(s.state.shot_fields->recent.back().shoot.list.size() == coop::protocol::kMaxShooterBodyValues);
    std::vector<std::uint8_t> bytes;
    CHECK(coop::protocol::encode(s, bytes) == coop::protocol::Error::none);
}

namespace {

// The owner's field made in a copy's game, as its record 4.
void MakeField(Game& copy, const Fields& sent) {
    copy.local = 1;
    copy.State(2);
    copy.t.Receive(kPart, Fields{}, 1000);
    copy.t.Receive(kPart, sent, 1100);
    REQUIRE(copy.Step(false, 0, 1100));  // the block
    REQUIRE(copy.Step(true, kBlock, 1100));  // prepare
    REQUIRE(copy.Step(true, 4, 1100));  // shoot
    copy.Area(4, 2);
    CHECK_FALSE(copy.Step(true, 1, 1100));
}

void CheckSleeps(const std::optional<CoopPuppet::Call>& c) {
    REQUIRE(c);
    CHECK(c->function == kMain + sh::kSleep);
    CHECK(c->x[0] == kBeamShooter);
    CHECK(c->x[1] == kChemicalArea);
    CHECK(c->x[2] == 4);
}

}  // namespace

TEST_CASE("the owner lists its fields that are still up") {
    Game owner(Role::owner, 1);
    owner.OwnField(1.0f);  // its record 0
    owner.Area(0, 2);
    CHECK_FALSE(owner.Step(false, 0, 1100));
    CHECK(owner.t.OwnerFields(kPart, 1100)->live == std::vector<std::uint32_t>{1});
    CHECK(owner.t.OwnerFields(kPart, 9000)->live == std::vector<std::uint32_t>{1});  // long after `recent` let it go
    owner.Area(0, 0);  // it caught the owner's Link, or its time is up
    CHECK_FALSE(owner.Step(false, 0, 1200));
    CHECK(owner.t.OwnerFields(kPart, 1200)->live.empty());
}

TEST_CASE("a copy's field sleeps when the owner's is over") {
    Game copy(Role::copy, 1);
    Fields sent = OwnersField(12.5f);
    MakeField(copy, sent);
    copy.t.Receive(kPart, sent, 1200);
    CHECK_FALSE(copy.Step(false, 0, 1200));  // still up there
    sent.live.clear();
    copy.t.Receive(kPart, sent, 1300);
    CheckSleeps(copy.Step(false, 0, 1300));
    CHECK_FALSE(copy.Step(true, 0, 1300));
    CHECK_FALSE(copy.Step(false, 0, 1350));  // asked once
}

TEST_CASE("a copy's field sleeps when the owner's news stops or another player decides the boss") {
    const Fields sent = OwnersField(12.5f);
    Game lost(Role::copy, 1);
    MakeField(lost, sent);
    CHECK_FALSE(lost.Step(false, 0, 1100 + kLostMs));
    CheckSleeps(lost.Step(false, 0, 1101 + kLostMs));
    Game moved(Role::copy, 1);
    MakeField(moved, sent);
    moved.Decides(3, Role::copy);
    CheckSleeps(moved.Step(false, 0, 1200));
    Game gone(Role::copy, 1);
    MakeField(gone, sent);
    gone.t.Publish({});
    CheckSleeps(gone.Step(false, 0, 1200));
    Game asleep(Role::copy, 1);  // ended here already (it caught our Link): no call
    MakeField(asleep, sent);
    asleep.Area(4, 0);
    asleep.Decides(3, Role::copy);
    CHECK_FALSE(asleep.Step(false, 0, 1200));
}

TEST_CASE("no sleep is asked of a Shooter that is gone") {
    const Fields sent = OwnersField(12.5f);
    for (const std::uint64_t gone : {kPart, kBeam}) {
        Game copy(Role::copy, 1);
        MakeField(copy, sent);
        copy.destroyed.insert(gone);  // its bytes still read 2
        copy.t.Publish({});
        CHECK_FALSE(copy.Step(false, 0, 1200));
        CHECK(copy.t.GetCounts().ended == 0);
    }
}

TEST_CASE("a field over at the owner before its copy's shot flies is not made") {
    Game copy(Role::copy, 1);
    Fields sent = OwnersField(12.5f);
    copy.local = 1;
    copy.State(1);
    copy.t.Receive(kPart, Fields{}, 1000);
    copy.t.Receive(kPart, sent, 1100);
    CHECK_FALSE(copy.Step(false, 0, 1100));
    sent.live.clear();
    copy.t.Receive(kPart, sent, 1200);
    copy.State(2);
    CHECK_FALSE(copy.Step(false, 0, 1200));
}
