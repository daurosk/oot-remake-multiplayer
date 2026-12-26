// Tests for things a player makes (lichii/hook/coop_spawn.cpp): the sync's
// messages and copies, and the director's calls at the cave.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <variant>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_link_sound.h"  // row 343: NoteOurCastField
#include "coop_frame_clock.h"
#include "coop_spawn.h"
#include "coop_weapon_look.h"
#include "coop_ride.h"

namespace proto = coop::protocol;
using CoopSpawn::Act;
using CoopSpawn::Copy;
using CoopSpawn::Seen;

namespace {

constexpr std::uint64_t kMs = 1000;
const std::string kScene = "Spot_GraveYard";

Seen Made(std::uint64_t address, float x, std::string name = "Item_Bomb") {
    Seen s;
    s.address = address;
    s.name = std::move(name);
    s.position = {x, 1.0f, 2.0f};
    return s;
}

// Encoded and decoded, as the server would pass it on.
proto::Message Wire(proto::Message m, std::uint8_t from) {
    std::visit([&](auto& v) {
        if constexpr (requires { v.player_number; }) {
            v.player_number = from;
        }
    }, m);
    const auto bytes = proto::encode(m);
    REQUIRE(bytes);
    proto::Message out;
    REQUIRE(proto::decode(*bytes, out) == proto::Error::none);
    return out;
}

template <typename T>
std::vector<T> Of(const std::vector<proto::Message>& send) {
    std::vector<T> out;
    for (const auto& m : send) {
        if (const auto* v = std::get_if<T>(&m)) {
            out.push_back(*v);
        }
    }
    return out;
}

class FakeGuest : public CoopPuppet::Guest {
public:
    void Map(std::uint64_t address, std::size_t size) {
        for (std::uint64_t p = address & ~0xfffULL; p < address + size; p += 0x1000) {
            pages_[p];
        }
    }
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        if (forbidden_.count(address & ~0xfffULL) != 0) {
            forbidden_read = true;  // design-copy-giveup-retry-0141: a request a load ended is never read again
        }
        auto* o = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = pages_.find((address + i) & ~0xfffULL);
            if (it == pages_.end()) return false;
            o[i] = it->second[(address + i) & 0xfff];
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = pages_.find((address + i) & ~0xfffULL);
            if (it == pages_.end()) return false;
            it->second[(address + i) & 0xfff] = p[i];
        }
        return true;
    }
    template <typename T>
    T Get(std::uint64_t address) {
        T v{};
        REQUIRE(Read(address, &v, sizeof(T)));
        return v;
    }
    template <typename T>
    void Set(std::uint64_t address, const T& v) {
        REQUIRE(Write(address, &v, sizeof(T)));
    }
    void Forbid(std::uint64_t address) { forbidden_.insert(address & ~0xfffULL); }
    bool forbidden_read = false;

private:
    std::map<std::uint64_t, std::array<std::uint8_t, 0x1000>> pages_;
    std::set<std::uint64_t> forbidden_;
};

} // namespace

TEST_CASE("spawn: our bomb is spawned, sampled and removed as exploded") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;

    // On the list when we came: not ours to share.
    sync.Tick(kScene, 1, now, {Made(0x5000, 0.0f)}, none, send, copies);
    CHECK(send.empty());

    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Made(0x5000, 0.0f), Made(0x6000, 3.0f)}, none, send, copies);
    auto spawns = Of<proto::ObjectSpawn>(send);
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].actor == "Item_Bomb");
    CHECK(spawns[0].id.kind == proto::ObjectKind::made);
    CHECK(spawns[0].id.maker == 1);
    CHECK(spawns[0].flags == proto::object_spawn::projectile);
    CHECK((*spawns[0].state.position)[0] == doctest::Approx(3.0f));
    CHECK(proto::encode(send[0]));
    const proto::ObjectId id = spawns[0].id;

    send.clear();
    now += 40 * kMs;
    sync.Tick(kScene, 1, now, {Made(0x5000, 0.0f), Made(0x6000, 4.0f)}, none, send, copies);
    auto samples = Of<proto::ObjectSample>(send);
    REQUIRE(samples.size() == 1);
    CHECK(samples[0].id == id);
    CHECK((*samples[0].state.position)[0] == doctest::Approx(4.0f));
    CHECK((*samples[0].state.velocity)[0] == doctest::Approx(25.0f));

    // The fuse burns (a bomb lasts a few seconds) without moving.
    now += 3'000 * kMs;
    sync.Tick(kScene, 1, now, {Made(0x5000, 0.0f), Made(0x6000, 4.0f)}, none, send, copies);

    // Gone for two walks: removed, exploded, where it was last.
    send.clear();
    sync.Tick(kScene, 1, now + 33 * kMs, {Made(0x5000, 0.0f)}, none, send, copies);
    CHECK(Of<proto::ObjectRemove>(send).empty());
    sync.Tick(kScene, 1, now + 66 * kMs, {Made(0x5000, 0.0f)}, none, send, copies);
    auto removes = Of<proto::ObjectRemove>(send);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].id == id);
    CHECK(removes[0].reason == proto::RemoveReason::exploded);
    CHECK(removes[0].position[0] == doctest::Approx(4.0f));
    CHECK(sync.Mine() == 0);
}

TEST_CASE("spawn: a bomb gone within a second did not explode") {
    // Taking out a bomb the first time makes one that lasts about 0.1 s while
    // the game shows its help box: the copy must not blow up.
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Made(0x6000, 3.0f)}, none, send, copies);
    REQUIRE(Of<proto::ObjectSpawn>(send).size() == 1);
    sync.Tick(kScene, 1, now + 33 * kMs, {}, none, send, copies);
    sync.Tick(kScene, 1, now + 66 * kMs, {}, none, send, copies);
    const auto removes = Of<proto::ObjectRemove>(send);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].reason == proto::RemoveReason::gone);
}

TEST_CASE("spawn: Trial of Courage P1b: the Runner's bomb is sent as an effect and removed as exploded however young") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    // The director's live list: our Runner's bomb (kRogueKeyBit) beside another copy.
    const std::map<std::uint64_t, std::uint64_t> live{{CoopSpawn::Director::kRogueKeyBit | 1, 0x6000}, {7, 0x7000}};
    const auto runner = CoopSpawn::Director::RogueAddresses(live);
    CHECK(runner == std::set<std::uint64_t>{0x6000});
    sync.SetRunnerMade(runner);
    sync.Tick(kScene, 1, now, {Made(0x6000, 3.0f), Made(0x6100, 5.0f)}, none, send, copies);
    const auto spawns = Of<proto::ObjectSpawn>(send);
    REQUIRE(spawns.size() == 2);
    const auto& effect = spawns[0].state.position->at(0) == 3.0f ? spawns[0] : spawns[1];
    const auto& thrown = spawns[0].state.position->at(0) == 3.0f ? spawns[1] : spawns[0];
    CHECK((effect.flags & proto::object_spawn::effect) != 0);
    CHECK((thrown.flags & proto::object_spawn::effect) == 0);
    const auto back = Wire(effect, 1);  // the bit goes over the wire
    REQUIRE(std::holds_alternative<proto::ObjectSpawn>(back));
    CHECK((std::get<proto::ObjectSpawn>(back).flags & proto::object_spawn::effect) != 0);
    send.clear();
    // Both gone within 66 ms: the thrown one did not explode (kExplodeMinUs), the Runner's did.
    sync.Tick(kScene, 1, now + 33 * kMs, {}, none, send, copies);
    sync.Tick(kScene, 1, now + 66 * kMs, {}, none, send, copies);
    const auto removes = Of<proto::ObjectRemove>(send);
    REQUIRE(removes.size() == 2);
    for (const auto& r : removes) {
        CHECK(r.reason == (r.id == effect.id ? proto::RemoveReason::exploded : proto::RemoveReason::gone));
    }
}

TEST_CASE("spawn: Trial of Courage P1b: a copy of another player's effect actor is listed for the Life step (N4)") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    std::map<std::uint64_t, std::uint64_t> live;
    std::uint64_t now = 5'000'000;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    for (const bool effect : {true, false}) {
        proto::ObjectSpawn spawn;
        spawn.id = {proto::ObjectKind::made, 1, effect ? 77u : 78u};
        spawn.actor = "Item_Bomb";
        spawn.flags = proto::object_spawn::projectile | (effect ? proto::object_spawn::effect : 0);
        spawn.state.time = {4'990'000, 0};
        spawn.state.position = proto::Vec3{effect ? 10.0f : 20.0f, 1.0f, 2.0f};
        spawn.state.velocity = proto::Vec3{0.0f, 0.0f, 0.0f};
        sync.Receive(Wire(spawn, 1));
    }
    now += 33 * kMs;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    REQUIRE(copies.size() == 2);
    CHECK(copies[0].actor == "Item_Bomb");  // the game's own bomb (its blast here is in Blasts: no damage event)
    CHECK(sync.EffectCopyAddresses().empty());  // (not made yet)
    for (const auto& c : copies) {
        live[c.key] = c.position[0] == doctest::Approx(10.0f) ? 0x9000 : 0x9100;
    }
    copies.clear();
    now += 33 * kMs;
    sync.Tick(kScene, 2, now, {Made(0x9000, 10.0f), Made(0x9100, 20.0f)}, live, send, copies);
    CHECK(Of<proto::ObjectSpawn>(send).empty());  // copies are never sent back
    CHECK(sync.EffectCopyAddresses() == std::set<std::uint64_t>{0x9000});
}

TEST_CASE("spawn: a seed is removed as gone, and other actors are not shared") {
    CHECK(CoopSpawn::IsShared("Shootable_DekuSeed"));
    CHECK_FALSE(CoopSpawn::IsShared("Enemy_Stalchild"));
    CHECK_FALSE(CoopSpawn::Explodes("Item_DekuNut"));
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    sync.Tick(kScene, 2, 1'000'000, {}, none, send, copies);
    sync.Tick(kScene, 2, 1'033'000, {Made(0x7000, 0.0f, "Shootable_DekuSeed")}, none, send, copies);
    sync.Tick(kScene, 2, 1'066'000, {}, none, send, copies);
    sync.Tick(kScene, 2, 1'099'000, {}, none, send, copies);
    const auto removes = Of<proto::ObjectRemove>(send);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].reason == proto::RemoveReason::gone);
    CHECK(removes[0].id.maker == 2);
}

TEST_CASE("spawn: a seed's flight is summed up when it goes (issue 158)") {
    // Nocked in the sling at x 0, then shot: 1 m and 2 m on in 33 ms steps.
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    for (int i = 0; i < 3; ++i) {
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {Made(0x7000, 0.0f, "Shootable_DekuSeed")}, none, send, copies);
        CHECK(sync.Flights().empty());
    }
    for (float x : {1.0f, 2.0f}) {
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {Made(0x7000, x, "Shootable_DekuSeed")}, none, send, copies);
    }
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    CHECK(sync.Flights().empty());  // missed once: not gone yet
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    REQUIRE(sync.Flights().size() == 1);
    const auto& f = sync.Flights()[0];
    CHECK(f.name == "Shootable_DekuSeed");
    CHECK(f.far == doctest::Approx(2.0f));
    CHECK(f.top_speed == doctest::Approx(1.0f / 0.033f).epsilon(0.01));
    CHECK(f.lived_us == 6 * 33 * kMs);
    CHECK(f.reason == proto::RemoveReason::hit);
    CHECK(f.last_at[0] == doctest::Approx(2.0f));  // fix-pvp-copy-drop-line-0144: its last place
    CHECK_FALSE(f.over_feet.has_value());          // no Link read: no height over its feet
    REQUIRE(Of<proto::ObjectRemove>(send).size() == 1);
    CHECK(Of<proto::ObjectRemove>(send)[0].id == f.id);
    // Told once.
    sync.Tick(kScene, 1, now + 33 * kMs, {}, none, send, copies);
    CHECK(sync.Flights().empty());
}

TEST_CASE("spawn: a gone flight says its last place and its height over our Link's feet (fix-pvp-copy-drop-line-0144)") {
    // An arrow at y 1 (Made) that came to rest on a floor 0.6 m under it, our Link standing at y 0.4: +0.6 m.
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    sync.SetLink(proto::Vec3{0.0f, 0.4f, 0.0f});
    std::uint64_t now = 1'000'000;
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    for (float x : {0.0f, 3.0f, 5.5f}) {
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {Made(0x7200, x, "NormalArrow")}, none, send, copies);
    }
    for (int i = 0; i < 2; ++i) {
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {}, none, send, copies);
    }
    REQUIRE(sync.Flights().size() == 1);
    const auto& f = sync.Flights()[0];
    CHECK(f.last_at[0] == doctest::Approx(5.5f));
    CHECK(f.last_at[1] == doctest::Approx(1.0f));
    CHECK(f.last_at[2] == doctest::Approx(2.0f));
    REQUIRE(f.over_feet.has_value());
    CHECK(*f.over_feet == doctest::Approx(0.6f));
}

TEST_CASE("spawn: a boomerang's flight keeps where it turned, its hit for a boss copy (row 164 follow-up)") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    // Out to x 6 (the stem), then back to the hand.
    for (float x : {0.0f, 2.0f, 4.0f, 6.0f, 4.0f, 2.0f, 0.5f}) {
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {Made(0x7100, x, "Weapon_Boomerang")}, none, send, copies);
    }
    for (int i = 0; i < 2; ++i) {
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {}, none, send, copies);
    }
    REQUIRE(sync.Flights().size() == 1);
    const auto& f = sync.Flights()[0];
    CHECK(f.turn_seen);  // read while it flew (below), not again when gone
    CHECK(CoopSpawn::IsReturnShot(f.name));
    CHECK(f.far == doctest::Approx(6.0f));
    CHECK(f.far_at[0] == doctest::Approx(6.0f));
    CHECK(f.far >= CoopSpawn::kReturnShotMinFarM);
    CHECK_FALSE(CoopSpawn::IsReturnShot("Shootable_DekuSeed"));  // a seed ends where it hit: its own end counts
    CHECK(CoopSpawn::IsReturnShot("Shootable_HookLong"));
}

TEST_CASE("spawn: a boomerang's or hookshot's turn is read on the walk it happens, not when it is gone (row 164 follow-up)") {
    const std::map<std::uint64_t, std::uint64_t> none;
    // The boomerang: out to x 6, then the first walk it comes back gives its turn at x 6, once.
    {
        CoopSpawn::Sync sync;
        std::vector<proto::Message> send;
        std::vector<Copy> copies;
        std::uint64_t now = 1'000'000;
        sync.Tick(kScene, 1, now, {}, none, send, copies);
        std::size_t turns = 0;
        for (float x : {0.0f, 2.0f, 4.0f, 6.0f}) {
            now += 33 * kMs;
            sync.Tick(kScene, 1, now, {Made(0x7100, x, "Weapon_Boomerang")}, none, send, copies);
            turns += sync.ReturnTurns().size();
        }
        CHECK(turns == 0);
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {Made(0x7100, 5.0f, "Weapon_Boomerang")}, none, send, copies);
        REQUIRE(sync.ReturnTurns().size() == 1);
        CHECK(sync.ReturnTurns()[0][0] == doctest::Approx(6.0f));
        for (float x : {3.0f, 1.0f}) {
            now += 33 * kMs;
            sync.Tick(kScene, 1, now, {Made(0x7100, x, "Weapon_Boomerang")}, none, send, copies);
            CHECK(sync.ReturnTurns().empty());
        }
    }
    // The hookshot's tip held in a target at x 5 (stands): its turn after kReturnShotStoodSteps walks.
    {
        CoopSpawn::Sync sync;
        std::vector<proto::Message> send;
        std::vector<Copy> copies;
        std::uint64_t now = 1'000'000;
        sync.Tick(kScene, 1, now, {}, none, send, copies);
        for (float x : {0.0f, 2.5f, 5.0f}) {
            now += 33 * kMs;
            sync.Tick(kScene, 1, now, {Made(0x7200, x, "Shootable_Hook")}, none, send, copies);
        }
        std::size_t turns = 0;
        for (unsigned i = 0; i < CoopSpawn::kReturnShotStoodSteps; ++i) {
            CHECK(turns == 0);
            now += 33 * kMs;
            sync.Tick(kScene, 1, now, {Made(0x7200, 5.0f, "Shootable_Hook")}, none, send, copies);
            turns += sync.ReturnTurns().size();
        }
        CHECK(turns == 1);
    }
    // A seed is no return shot: it ends where it hit, its remove counts.
    {
        CoopSpawn::Sync sync;
        std::vector<proto::Message> send;
        std::vector<Copy> copies;
        std::uint64_t now = 1'000'000;
        sync.Tick(kScene, 1, now, {}, none, send, copies);
        for (float x : {0.0f, 3.0f, 6.0f, 6.0f, 6.0f, 6.0f, 4.0f}) {
            now += 33 * kMs;
            sync.Tick(kScene, 1, now, {Made(0x7300, x, "Shootable_DekuSeed")}, none, send, copies);
            CHECK(sync.ReturnTurns().empty());
        }
    }
}

namespace {

// A nocked seed at x, turned `rotation`.
Seen Nocked(float x, const CoopPuppet::Mat3& rotation) {
    Seen s = Made(0x7000, x, "Shootable_DekuSeed");
    s.rotation = rotation;
    return s;
}

}  // namespace

TEST_CASE("spawn: a shot seed whose place stays in the sling gets a made-up flight (issue 158)") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    const CoopPuppet::Mat3 turn{1, 0, 0, 0, 1, 0, 0, 0, 1};  // +z is (0, 0, 1)
    std::uint64_t now = 1'000'000;
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    CHECK_FALSE(sync.Shot("Shootable_DekuSeed", now));  // nothing nocked yet
    for (int i = 0; i < 3; ++i) {
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {Nocked(0.0f, turn)}, none, send, copies);
    }
    REQUIRE(sync.Shot("Shootable_DekuSeed", now));
    const std::uint64_t shot = now;
    send.clear();
    // Its place does not move. Within the grace nothing is made up...
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Nocked(0.0f, turn)}, none, send, copies);
    CHECK(sync.MadeUpFlights().empty());
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Nocked(0.0f, turn)}, none, send, copies);
    CHECK(sync.MadeUpFlights().empty());
    // ...then it is: along +z at the seed's speed, from the sling.
    now += 40 * kMs;
    sync.Tick(kScene, 1, now, {Nocked(0.0f, turn)}, none, send, copies);
    REQUIRE(sync.MadeUpFlights().size() == 1);
    const float speed = CoopProjectiles::ShotSpeed(CoopProjectiles::Kind::seed);
    CHECK(sync.MadeUpFlights()[0].velocity[2] == doctest::Approx(speed));
    auto samples = Of<proto::ObjectSample>(send);
    REQUIRE_FALSE(samples.empty());
    const auto& last = samples.back();
    const float t = float(now - shot) / 1e6f;
    CHECK((*last.state.position)[0] == doctest::Approx(0.0f));
    CHECK((*last.state.position)[2] == doctest::Approx(2.0f + speed * t));  // Made puts z at 2
    CHECK((*last.state.velocity)[2] == doctest::Approx(speed));
    // Past kShotFlightUs it holds at the end of its flight.
    send.clear();
    now = shot + CoopSpawn::Sync::kShotFlightUs + 50 * kMs;
    sync.Tick(kScene, 1, now, {Nocked(0.0f, turn)}, none, send, copies);
    samples = Of<proto::ObjectSample>(send);
    REQUIRE(samples.size() == 1);
    const float end = 2.0f + speed * float(CoopSpawn::Sync::kShotFlightUs) / 1e6f;
    CHECK((*samples[0].state.position)[2] == doctest::Approx(end));
    CHECK((*samples[0].state.velocity)[2] == doctest::Approx(0.0f));
    // Gone: removed at the end of its flight, and said so.
    send.clear();
    sync.Tick(kScene, 1, now + 33 * kMs, {}, none, send, copies);
    sync.Tick(kScene, 1, now + 66 * kMs, {}, none, send, copies);
    const auto removes = Of<proto::ObjectRemove>(send);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].position[2] == doctest::Approx(end));
    // A guessed end: the copies are not held there (issue 166).
    CHECK(removes[0].reason == proto::RemoveReason::gone);
    REQUIRE(sync.Flights().size() == 1);
    CHECK(sync.Flights()[0].shot);
    CHECK(sync.Flights()[0].made_up);
}

TEST_CASE("spawn: a shot seed whose place flies is sent as it flies") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    const CoopPuppet::Mat3 turn{1, 0, 0, 0, 1, 0, 0, 0, 1};
    std::uint64_t now = 1'000'000;
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Nocked(0.0f, turn)}, none, send, copies);
    REQUIRE(sync.Shot("Shootable_DekuSeed", now));
    send.clear();
    for (float x : {1.0f, 2.0f, 3.0f, 4.0f}) {
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {Nocked(x, turn)}, none, send, copies);
        CHECK(sync.MadeUpFlights().empty());
    }
    const auto samples = Of<proto::ObjectSample>(send);
    REQUIRE_FALSE(samples.empty());
    CHECK((*samples.back().state.position)[0] == doctest::Approx(4.0f));
}

TEST_CASE("spawn: the axis a made-up shot flies along") {
    const float s = std::sqrt(0.5f);
    const proto::Quat yaw90{0, s, 0, s};  // 90 degrees about y: +z turns to +x
    const auto z = CoopSpawn::ShotAxis(yaw90, 2);
    CHECK(z[0] == doctest::Approx(1.0f));
    CHECK(z[2] == doctest::Approx(0.0f).epsilon(1e-4));
    const auto back = CoopSpawn::ShotAxis(yaw90, 5);
    CHECK(back[0] == doctest::Approx(-1.0f));
    const auto x = CoopSpawn::ShotAxis({0, 0, 0, 1}, 0);
    CHECK(x[0] == doctest::Approx(1.0f));
}

TEST_CASE("shots: the ammo watch tells a drop once") {
    CoopProjectiles::AmmoWatch w;
    using CoopProjectiles::Kind;
    CHECK_FALSE(w.Dropped(Kind::seed, 30));  // the first read is no drop
    CHECK_FALSE(w.Dropped(Kind::seed, std::nullopt));  // unreadable: kept
    CHECK(w.Dropped(Kind::seed, 29));
    CHECK_FALSE(w.Dropped(Kind::seed, 29));
    CHECK_FALSE(w.Dropped(Kind::arrow, 10));  // kinds apart
    CHECK_FALSE(w.Dropped(Kind::seed, 30));   // picked up
    CHECK(w.Dropped(Kind::seed, 29));
    CHECK_FALSE(w.Dropped(Kind::seed, 20));  // a save load, not a shot
    CHECK(w.Dropped(Kind::seed, 19));
    w.Reset();
    CHECK_FALSE(w.Dropped(Kind::seed, 5));
    CHECK(CoopProjectiles::AmmoFlag(Kind::seed) == 0x5fadf7fcu);
    CHECK(CoopProjectiles::AmmoFlag(Kind::bomb) == 0u);
}

TEST_CASE("spawn: another player's bomb becomes a copy that is never sent back") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    std::map<std::uint64_t, std::uint64_t> live;
    std::uint64_t now = 5'000'000;
    sync.Tick(kScene, 2, now, {}, live, send, copies);

    proto::ObjectSpawn spawn;
    spawn.id = {proto::ObjectKind::made, 1, 77};
    spawn.actor = "Item_Bomb";
    spawn.state.time = {4'990'000, 0};
    spawn.state.position = proto::Vec3{10.0f, 1.0f, 2.0f};
    spawn.state.velocity = proto::Vec3{0.0f, 0.0f, 0.0f};
    sync.Receive(Wire(spawn, 1));
    now += 33 * kMs;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].actor == "Item_Bomb");
    CHECK(copies[0].act == Act::show);
    CHECK(copies[0].position[0] == doctest::Approx(10.0f));
    const std::uint64_t key = copies[0].key;

    // The copy shows up on our list before the director says so: claimed.
    copies.clear();
    now += 33 * kMs;
    sync.Tick(kScene, 2, now, {Made(0x9000, 10.2f)}, live, send, copies);
    CHECK(send.empty());

    // The owner's sample moves it: the copy is shown 100 ms late on the
    // server clock (as the puppet is), between the two samples around then.
    proto::ObjectSample sample;
    sample.id = spawn.id;
    sample.state.time = {5'100'000, 1};
    sample.state.position = proto::Vec3{12.0f, 0.0f, 0.0f};
    sample.state.velocity = proto::Vec3{10.0f, 0.0f, 0.0f};
    sync.Receive(Wire(sample, 1));
    live[key] = 0x9000;
    copies.clear();
    now += 33 * kMs;
    sync.Tick(kScene, 2, now, {Made(0x9000, 12.0f)}, live, send, copies);
    CHECK(send.empty());
    REQUIRE(copies.size() == 1);
    // 4.999 s: 9 of the 110 ms from 4.99 s (x 10) to 5.1 s (x 12).
    CHECK(copies[0].position[0] == doctest::Approx(10.0f + 2.0f * 9.0f / 110.0f));
    REQUIRE(copies[0].velocity);
    copies.clear();
    now += 100 * kMs;
    sync.Tick(kScene, 2, now, {Made(0x9000, 12.0f)}, live, send, copies);
    CHECK(copies[0].position[0] == doctest::Approx(10.0f + 2.0f * 109.0f / 110.0f));
    // Row 392: with the speed it is shown moving at ((2, -1, -2) m in 110 ms), so the director follows it each
    // game frame.
    REQUIRE(copies[0].velocity);
    CHECK((*copies[0].velocity)[0] == doctest::Approx(2.0f / 0.11f).epsilon(0.01));
    CHECK((*copies[0].velocity)[1] == doctest::Approx(-1.0f / 0.11f).epsilon(0.01));
    CHECK((*copies[0].velocity)[2] == doctest::Approx(-2.0f / 0.11f).epsilon(0.01));
    copies.clear();
    now += 100 * kMs;
    sync.Tick(kScene, 2, now, {Made(0x9000, 12.0f)}, live, send, copies);
    // Past the newest sample: carried on by its velocity (99 ms at 10 m/s).
    CHECK(copies[0].position[0] == doctest::Approx(12.99f));
    REQUIRE(copies[0].velocity);
    CHECK((*copies[0].velocity)[0] == doctest::Approx(10.0f).epsilon(0.01));

    // The owner's bomb exploded: so does the copy, at the owner's place.
    proto::ObjectRemove remove;
    remove.id = spawn.id;
    remove.reason = proto::RemoveReason::exploded;
    remove.position = {14.0f, 0.0f, 0.0f};
    sync.Receive(Wire(remove, 1));
    copies.clear();
    now += 33 * kMs;
    sync.Tick(kScene, 2, now, {Made(0x9000, 12.0f)}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].act == Act::explode);
    CHECK(copies[0].position[0] == doctest::Approx(14.0f));
    CHECK_FALSE(copies[0].velocity);  // row 392: it goes off right at the owner's place (not followed)
    CHECK(send.empty());

    // A new scene forgets it.
    copies.clear();
    sync.Tick("Spot_Other", 2, now + 33 * kMs, {}, {}, send, copies);
    CHECK(copies.empty());
}

TEST_CASE("spawn: the director creates a copy, moves it and explodes it") {
    namespace addr = CoopPuppet::addr;
    constexpr std::uint64_t base = 0x8000000;
    constexpr std::uint64_t manager = 0x20000000;
    constexpr std::uint64_t block = 0x30000000;
    constexpr std::uint64_t actor = 0x40000000;
    constexpr std::uint64_t request = 0x50000000;
    constexpr std::uint64_t table = 0x60000000, life = 0x61000000, value = 0x62000000;
    FakeGuest guest;
    guest.Map(base + addr::kActorManagerPtr, 8);
    guest.Map(base + addr::kGotCreateDefault, 8);
    guest.Set(base + addr::kActorManagerPtr, manager);
    guest.Set(base + addr::kGotCreateDefault, std::uint64_t{0x1234});
    guest.Map(block, CoopSpawn::Director::kSlots * CoopSpawn::Director::kSlotSize);
    guest.Map(actor, 0x600);
    guest.Map(request, 0x10);
    guest.Map(table, 0x1000);
    guest.Map(life, 0x2000);
    guest.Map(value, 0x10);
    guest.Set(actor, std::uint64_t{0xabc});  // vtable
    guest.Set(actor + addr::kActorState, std::uint32_t{addr::kStatePresent});
    guest.Set(actor + 0x270, table);
    guest.Set(table + 0x2b8, life);
    guest.Set(life + 0x1c10, value);
    guest.Set(value + 8, std::int32_t{1});

    std::vector<std::string> said;
    CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
    Copy copy;
    copy.key = 1;
    copy.actor = "Item_Bomb";
    copy.position = {1.0f, 2.0f, 3.0f};
    d.SetInput(base, {copy});

    auto c = d.Step(guest, false, 0, 0);
    REQUIRE(c);
    CHECK(c->function == base + addr::kMalloc);
    c = d.Step(guest, true, block, 0);
    REQUIRE(c);
    CHECK(c->function == base + addr::kCreate);
    CHECK(c->x[0] == manager);
    CHECK(guest.Get<float>(c->x[2]) == doctest::Approx(1.0f));
    char name[10]{};
    std::uint64_t text = guest.Get<std::uint64_t>(c->x[1]);
    REQUIRE(guest.Read(text, name, 9));
    CHECK(std::string(name) == "Item_Bomb");
    const std::uint64_t handle = c->x[3];
    CHECK_FALSE(d.Step(guest, true, 0, 0));

    // The request is ready the next frame: taken.
    guest.Set(handle, request);
    guest.Set(request, std::uint32_t{addr::kRequestReady});
    c = d.Step(guest, false, 0, 16);
    REQUIRE(c);
    CHECK(c->function == base + addr::kTakeCreated);
    CHECK(c->x[0] == request);
    CHECK_FALSE(d.Step(guest, true, actor, 16));
    CHECK(guest.Get<std::uint64_t>(handle) == 0);

    // Live: moved every frame, and the director says where it is.
    copy.position = {5.0f, 6.0f, 7.0f};
    d.SetInput(base, {copy});
    CHECK_FALSE(d.Step(guest, false, 0, 33));
    CHECK(guest.Get<float>(actor + addr::kActorPosition) == doctest::Approx(5.0f));
    CHECK(d.Live().at(1) == actor);

    // Row 392: a copy shown moving (Copy::velocity) is followed to each game frame: a frame with no new present
    // carries it on by its speed (it was written at the same place again, then jumped at the next present).
    copy.velocity = proto::Vec3{10.0f, 0.0f, 0.0f};
    d.SetInput(base, {copy});
    const std::uint64_t t0 = CoopFrameClock::SteadyUs() / 1000;
    CHECK_FALSE(d.Step(guest, false, 0, t0));
    CHECK(guest.Get<float>(actor + addr::kActorPosition) == doctest::Approx(5.0f).epsilon(0.05));
    const float first = guest.Get<float>(actor + addr::kActorPosition);
    CHECK_FALSE(d.Step(guest, false, 0, t0 + 33));
    // (on the Cadence's even time: this director's earlier frames were ~17 ms apart, so less than 33 ms of it)
    CHECK(guest.Get<float>(actor + addr::kActorPosition) - first > 0.1f);
    CHECK(guest.Get<float>(actor + addr::kActorPosition) - first < 0.4f);
    CHECK(guest.Get<float>(actor + addr::kActorPosition + 4) == doctest::Approx(6.0f));
    copy.velocity.reset();

    // Exploded by the owner: life 0, never created again.
    copy.act = Act::explode;
    d.SetInput(base, {copy});
    CHECK_FALSE(d.Step(guest, false, 0, 50));
    CHECK(guest.Get<std::int32_t>(value + 8) == 0);

    // Its game removed it: no copy is made again for the same key.
    guest.Set(actor + addr::kActorState, std::uint32_t{8});
    CHECK_FALSE(d.Step(guest, false, 0, 66));
    CHECK(d.Live().empty());
}

TEST_CASE("spawn: a seed copy the owner removed is deleted") {
    namespace addr = CoopPuppet::addr;
    constexpr std::uint64_t base = 0x8000000;
    constexpr std::uint64_t block = 0x30000000;
    constexpr std::uint64_t actor = 0x40000000;
    constexpr std::uint64_t request = 0x50000000;
    FakeGuest guest;
    guest.Map(base + addr::kActorManagerPtr, 8);
    guest.Map(base + addr::kGotCreateDefault, 8);
    guest.Set(base + addr::kActorManagerPtr, std::uint64_t{0x20000000});
    guest.Map(block, CoopSpawn::Director::kSlots * CoopSpawn::Director::kSlotSize);
    guest.Map(actor, 0x600);
    guest.Map(request, 0x10);
    guest.Set(actor, std::uint64_t{0xabc});
    guest.Set(actor + addr::kActorState, std::uint32_t{addr::kStatePresent});

    CoopSpawn::Director d;
    Copy copy;
    copy.key = 3;
    copy.actor = "Shootable_DekuSeed";
    d.SetInput(base, {copy});
    REQUIRE(d.Step(guest, false, 0, 0));
    auto c = d.Step(guest, true, block, 0);
    REQUIRE(c);
    const std::uint64_t handle = c->x[3];
    d.Step(guest, true, 0, 0);
    guest.Set(handle, request);
    guest.Set(request, std::uint32_t{addr::kRequestReady});
    REQUIRE(d.Step(guest, false, 0, 16));
    d.Step(guest, true, actor, 16);

    copy.act = Act::remove;
    d.SetInput(base, {copy});
    c = d.Step(guest, false, 0, 33);
    REQUIRE(c);
    CHECK(c->function == base + addr::kRequestDelete);
    CHECK(c->x[0] == actor);
    CHECK_FALSE(d.Step(guest, true, 0, 33));
    CHECK(d.Live().empty());

    // Wanted again under its key: never made twice. A336: made again when its delete said so (Copy::forget).
    copy.act = Act::show;
    d.SetInput(base, {copy});
    CHECK_FALSE(d.Step(guest, false, 0, 50));
    copy.act = Act::remove;
    copy.forget = true;
    d.SetInput(base, {copy});
    CHECK_FALSE(d.Step(guest, false, 0, 66));
    copy.act = Act::show;
    copy.forget = false;
    d.SetInput(base, {copy});
    CHECK(d.Step(guest, false, 0, 83));
}

// Row 479 (design-forms-0433 F3): the last list emptied (a form ended) must delete its live body, not forget it.
TEST_CASE("spawn: row 479: a form list emptied deletes its live body, with base 0 too, and keeps the block with the base") {
    namespace addr = CoopPuppet::addr;
    constexpr std::uint64_t base = 0x8000000;
    constexpr std::uint64_t block = 0x30000000;
    constexpr std::uint64_t actor = 0x40000000;
    constexpr std::uint64_t request = 0x50000000;
    for (const bool zero : {true, false}) {
        CAPTURE(zero);
        FakeGuest guest;
        guest.Map(base + addr::kActorManagerPtr, 8);
        guest.Map(base + addr::kGotCreateDefault, 8);
        guest.Set(base + addr::kActorManagerPtr, std::uint64_t{0x20000000});
        guest.Map(block, CoopSpawn::Director::kSlots * CoopSpawn::Director::kSlotSize);
        guest.Map(actor, 0x600);
        guest.Map(request, 0x10);
        guest.Set(actor, std::uint64_t{0xabc});
        guest.Set(actor + addr::kActorState, std::uint32_t{addr::kStatePresent});

        std::vector<std::string> said;
        CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
        Copy form;
        form.key = 7;
        form.actor = "Enemy_Wolfos";
        d.SetForms(base, {form});
        auto c = d.Step(guest, false, 0, 0);
        REQUIRE(c);
        CHECK(c->function == base + addr::kMalloc);
        c = d.Step(guest, true, block, 0);
        REQUIRE(c);
        CHECK(c->function == base + addr::kCreate);
        const std::uint64_t handle = c->x[3];
        d.Step(guest, true, 0, 0);
        guest.Set(handle, request);
        guest.Set(request, std::uint32_t{addr::kRequestReady});
        REQUIRE(d.Step(guest, false, 0, 16));
        d.Step(guest, true, actor, 16);
        CHECK_FALSE(d.Step(guest, false, 0, 25));
        CHECK(d.Live().at(7) == actor);

        // The form ends: its list is emptied (alone in the world: no other list has a base).
        d.SetForms(zero ? 0 : base, {});
        c = d.Step(guest, false, 0, 33);
        REQUIRE(c);
        CHECK(c->function == base + addr::kRequestDelete);
        CHECK(c->x[0] == actor);
        CHECK_FALSE(d.Step(guest, true, 0, 33));
        CHECK(d.Live().empty());
        CHECK(std::count(said.begin(), said.end(), "spawn: Enemy_Wolfos: copy 7 deleted") == 1);
        CHECK_FALSE(d.Step(guest, false, 0, 50));  // with base 0 the wipe comes now, no slot in use

        // The next form: with the real base the block is kept (no second malloc); after base 0 it is made anew.
        form.key = 8;
        d.SetForms(base, {form});
        c = d.Step(guest, false, 0, 66);
        REQUIRE(c);
        CHECK(c->function == base + (zero ? addr::kMalloc : addr::kCreate));
    }
}

// fix-hv-combat-0152: a player's form keeps one key for the whole form. Its copy went (they were not heard for 12 s) and
// was wanted again under the same key: it was never made, so our Link had no body to strike.
TEST_CASE("spawn: hv combat: a form copy no longer wanted is made again when its key is wanted again") {
    namespace addr = CoopPuppet::addr;
    constexpr std::uint64_t base = 0x8000000;
    constexpr std::uint64_t block = 0x30000000;
    constexpr std::uint64_t actor = 0x40000000;
    constexpr std::uint64_t request = 0x50000000;
    // The second case: wanted again while its first create is still loading: that create is kept, no second one.
    for (const bool loading : {false, true}) {
        CAPTURE(loading);
        FakeGuest guest;
        guest.Map(base + addr::kActorManagerPtr, 8);
        guest.Map(base + addr::kGotCreateDefault, 8);
        guest.Set(base + addr::kActorManagerPtr, std::uint64_t{0x20000000});
        guest.Map(block, CoopSpawn::Director::kSlots * CoopSpawn::Director::kSlotSize);
        guest.Map(actor, 0x600);
        guest.Map(request, 0x10);
        guest.Set(actor, std::uint64_t{0xabc});
        guest.Set(actor + addr::kActorState, std::uint32_t{addr::kStatePresent});

        CoopSpawn::Director d;
        Copy foe;
        foe.key = CoopSpawn::Director::kFormCopyKeyBit | (1ull << 40) | (2ull << 32) | 5;
        foe.actor = "CoopFormFoe_Tektite_Blue";
        d.SetFormCopies(base, {foe});
        REQUIRE(d.Step(guest, false, 0, 0));
        auto c = d.Step(guest, true, block, 0);
        REQUIRE(c);
        REQUIRE(c->function == base + addr::kCreate);
        const std::uint64_t handle = c->x[3];
        d.Step(guest, true, 0, 0);
        if (loading) {
            d.SetFormCopies(base, {});
            CHECK_FALSE(d.Step(guest, false, 0, 8));
            d.SetFormCopies(base, {foe});
            CHECK_FALSE(d.Step(guest, false, 0, 12));  // no second create
        }
        guest.Set(handle, request);
        guest.Set(request, std::uint32_t{addr::kRequestReady});
        REQUIRE(d.Step(guest, false, 0, 16));
        d.Step(guest, true, actor, 16);
        CHECK_FALSE(d.Step(guest, false, 0, 25));
        CHECK(d.Live().count(foe.key) == 1);
        if (loading) {
            continue;
        }
        d.SetFormCopies(base, {});
        c = d.Step(guest, false, 0, 33);
        REQUIRE(c);
        CHECK(c->function == base + addr::kRequestDelete);
        CHECK_FALSE(d.Step(guest, true, 0, 33));
        CHECK_FALSE(d.Step(guest, false, 0, 50));

        d.SetFormCopies(base, {foe});  // heard again, the same form
        c = d.Step(guest, false, 0, 66);
        REQUIRE(c);
        if (c->function == base + addr::kMalloc) {
            c = d.Step(guest, true, block, 66);
            REQUIRE(c);
        }
        CHECK(c->function == base + addr::kCreate);
    }
}

TEST_CASE("spawn: enemy copies never take the shot lane: a shot is made with 16 of them live (fix-longshot-water-unmade-0144)") {
    // A v0.14.3 Water Temple session: every Longshot of another player was "drawn 0 ms" (never made) while the
    // shared enemies' and drops' copies held every slot ("16 busy: 0 being made, 16 live" in other v0.14.3 logs).
    namespace addr = CoopPuppet::addr;
    using D = CoopSpawn::Director;
    constexpr std::uint64_t base = 0x8000000;
    constexpr std::uint64_t block = 0x30000000;
    constexpr std::uint64_t request = 0x50000000;
    FakeGuest guest;
    guest.Map(base + addr::kActorManagerPtr, 8);
    guest.Map(base + addr::kGotCreateDefault, 8);
    guest.Set(base + addr::kActorManagerPtr, std::uint64_t{0x20000000});
    guest.Map(block, D::kSlots * D::kSlotSize);
    guest.Map(request, 0x10);

    std::vector<std::string> said;
    D d([&](const std::string& s) { said.push_back(s); });
    std::vector<Copy> enemies;
    for (std::uint64_t i = 1; i <= D::kSlots; ++i) {  // more than their share
        Copy e;
        e.key = (1ULL << 63) | i;
        e.actor = "Enemy_Tektite_Blue";
        e.place = false;
        enemies.push_back(e);
    }
    d.SetEnemies(base, enemies);

    std::uint64_t now_ms = 0;
    std::uint64_t actor = 0x40000000;
    std::uint64_t next_request = request;
    std::vector<std::pair<std::uint64_t, std::uint64_t>> asked;  // (handle, request) the game fills next frame
    std::vector<std::string> created;
    // One game frame: the requests asked last frame are ready; every call the director makes is answered.
    const auto frame = [&] {
        now_ms += 33;
        for (const auto& [handle, req] : asked) {
            guest.Set(handle, req);
            guest.Set(req, std::uint32_t{addr::kRequestReady});
        }
        asked.clear();
        auto c = d.Step(guest, false, 0, now_ms);
        for (int n = 0; c && n < 16; ++n) {
            std::uint64_t result = 0;
            if (c->function == base + addr::kMalloc) {
                result = block;
            } else if (c->function == base + addr::kCreate) {
                char name[0x40]{};
                REQUIRE(guest.Read(guest.Get<std::uint64_t>(c->x[1]), name, sizeof name - 1));
                created.push_back(name);
                next_request += 0x100;
                guest.Map(next_request, 0x10);
                asked.emplace_back(c->x[3], next_request);
            } else if (c->function == base + addr::kTakeCreated) {
                actor += 0x1000;
                guest.Map(actor, 0x600);
                guest.Set(actor, std::uint64_t{0xabc});
                guest.Set(actor + addr::kActorState, std::uint32_t{addr::kStatePresent});
                result = actor;
            }
            c = d.Step(guest, true, result, now_ms);
        }
    };
    const auto count = [&](const std::string& name) { return std::count(created.begin(), created.end(), name); };

    // fix-trial-slots-full-counts-prop-copies-0153: another game's pots (an enemy key, as the sync gives them) are no
    // busy enemy slots: 8 of them and 8 enemies leave room for enemies.
    constexpr std::size_t kPots = 8;
    std::vector<Copy> pots;
    for (std::uint64_t i = 1; i <= kPots; ++i) {
        Copy p;
        p.key = (1ULL << 63) | (1000 + i);
        p.actor = "Obj_Pot_A_01";
        p.place = false;
        p.real = true;
        p.prop = true;
        pots.push_back(p);
    }
    REQUIRE(enemies.size() > D::kCopySlots - D::kShotSlots);
    std::vector<Copy> few(enemies.begin(), enemies.begin() + 8);
    few.insert(few.end(), pots.begin(), pots.end());
    d.SetEnemies(base, few);
    for (int i = 0; i < 60; ++i) frame();
    REQUIRE(d.Live().size() == 8 + kPots);
    CHECK_FALSE(d.EnemySlotsFull());
    enemies.insert(enemies.end(), pots.begin(), pots.end());
    d.SetEnemies(base, enemies);
    bool while_made = false;  // full as soon as the last one is asked for, not only once it stands
    for (int i = 0; i < 150; ++i) {  // 5 s: the long wait is said once
        frame();
        const bool all_asked = count("Enemy_Tektite_Blue") == int(D::kCopySlots - D::kShotSlots);
        CHECK(d.EnemySlotsFull() == all_asked);
        while_made |= all_asked && d.Live().size() < D::kCopySlots - D::kShotSlots + kPots;
    }
    CHECK(while_made);
    CHECK(count("Enemy_Tektite_Blue") == int(D::kCopySlots - D::kShotSlots));  // the long-lived kinds keep their 16
    CHECK(d.Live().size() == D::kCopySlots - D::kShotSlots + kPots);
    CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
        return s.find("copies wait for a free slot") != std::string::npos &&
               s.find(std::to_string(D::kShotSlots) + " kept for shots") != std::string::npos;
    }));

    // Another player's Longshot now: made at once in a kept slot (before the fix it waited for ever: drawn 0 ms).
    Copy shot;
    shot.key = 7;
    shot.actor = "Shootable_HookLong";
    shot.position = {1.0f, 2.0f, 3.0f};
    d.SetInput(base, {shot});
    for (int i = 0; i < 3; ++i) frame();
    CHECK(count("Shootable_HookLong") == 1);
    CHECK(d.Live().count(7) == 1);
    // ... and the enemies still never take the rest of the lane.
    for (int i = 0; i < 30; ++i) frame();
    CHECK(count("Enemy_Tektite_Blue") == int(D::kCopySlots - D::kShotSlots));
    // fix-trial-prop-base-run-faults-0152: the Trial's props have slots of their own while the enemies fill theirs, at
    // most kPropSlots, and leave the shot lane alone.
    for (std::uint64_t i = kPots + 1; i <= D::kPropSlots + 2; ++i) {
        Copy p;
        p.key = (1ULL << 63) | (1000 + i);
        p.actor = "Obj_Pot_A_01";
        p.place = false;
        p.real = true;
        p.prop = true;
        enemies.push_back(p);
    }
    d.SetEnemies(base, enemies);
    for (int i = 0; i < 150; ++i) frame();
    CHECK(count("Obj_Pot_A_01") == int(D::kPropSlots));
    CHECK(count("Enemy_Tektite_Blue") == int(D::kCopySlots - D::kShotSlots));
    std::vector<Copy> shots(D::kShotSlots, shot);
    for (std::size_t i = 0; i < shots.size(); ++i) shots[i].key = 7 + i;
    d.SetInput(base, shots);
    for (int i = 0; i < 30; ++i) frame();
    CHECK(count("Shootable_HookLong") == int(D::kShotSlots));
    // fix-trial-powers-0152: with every enemy, prop and shot slot busy, what the powers make, a drop and a form come at
    // once, each at most its own share, and take none of the others'.
    const auto more = [&](std::uint64_t bit, const char* actor, std::size_t n) {
        std::vector<Copy> out;
        for (std::uint64_t i = 1; i <= n; ++i) {
            Copy c;
            c.key = bit | i;
            c.actor = actor;
            c.place = false;
            c.real = true;
            out.push_back(c);
        }
        return out;
    };
    d.SetRogue(base, more(D::kRogueKeyBit, "Item_Bomb", D::kRunnerSlots + 2));
    d.SetDrops(base, more(1ULL << 62, "Obj_Heart", D::kDropSlots + 2));
    d.SetForms(base, more(D::kFormKeyBit, "CoopForm_Stalfos", 1));
    for (int i = 0; i < 150; ++i) frame();
    CHECK(count("Item_Bomb") == int(D::kRunnerSlots));
    CHECK(count("Obj_Heart") == int(D::kDropSlots));
    CHECK(count("CoopForm_Stalfos") == 1);
    CHECK(count("Enemy_Tektite_Blue") == int(D::kCopySlots - D::kShotSlots));
    CHECK(d.EnemySlotsFull());
    CHECK(D::LaneOf(D::kRogueKeyBit | 1, false) == D::Lane::runner);
    CHECK(D::LaneOf((1ULL << 63) | (1ULL << 61) | 1, false) == D::Lane::enemy);  // (the hordes')
    CHECK(D::LaneOf((1ULL << 63) | (1ULL << 56) | 1, false) == D::Lane::enemy);
    CHECK(D::LaneOf((1ULL << 61) | 1, false) == D::Lane::body);
    CHECK(D::LaneOf(D::kFormCopyKeyBit | 1, false) == D::Lane::body);
    CHECK(D::ShotLane(7));
    CHECK_FALSE(D::ShotLane((1ULL << 63) | 1));
    CHECK_FALSE(D::ShotLane((1ULL << 62) | 1));  // drops
    CHECK_FALSE(D::ShotLane(D::kRogueKeyBit | 1));
    CHECK_FALSE(D::ShotLane((1ULL << 63) | (1ULL << 56) | 1));  // rogue enemies
    // fix-spawn-slots-full-thread-0153: still full with the shots and props in, and room again once the enemies are gone.
    CHECK(d.EnemySlotsFull());
    d.SetEnemies(base, pots);
    for (int i = 0; i < 60; ++i) frame();
    CHECK_FALSE(d.EnemySlotsFull());
}

TEST_CASE("spawn: a rolled enemy copy that went by itself is made again, at most remakes times") {
    // Issue 124: a Stalchild copy sank into the ground by its own AI 2 s after
    // it was made, while the decider's one still fought, and was never made again.
    namespace addr = CoopPuppet::addr;
    constexpr std::uint64_t base = 0x8000000;
    constexpr std::uint64_t block = 0x30000000;
    constexpr std::uint64_t request = 0x50000000;
    FakeGuest guest;
    guest.Map(base + addr::kActorManagerPtr, 8);
    guest.Map(base + addr::kGotCreateDefault, 8);
    guest.Set(base + addr::kActorManagerPtr, std::uint64_t{0x20000000});
    guest.Map(block, CoopSpawn::Director::kSlots * CoopSpawn::Director::kSlotSize);
    guest.Map(request, 0x10);

    std::vector<std::string> said;
    CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
    Copy copy;
    copy.key = (1ULL << 63) | 1;
    copy.actor = "Enemy_Stalchild";
    copy.place = false;
    copy.remakes = 2;
    d.SetEnemies(base, {copy});

    // Creates the copy as `actor` at now_ms; true when it was made.
    const auto make = [&](std::uint64_t actor, std::uint64_t now_ms) {
        guest.Map(actor, 0x600);
        guest.Set(actor, std::uint64_t{0xabc});
        guest.Set(actor + addr::kActorState, std::uint32_t{addr::kStatePresent});
        auto c = d.Step(guest, false, 0, now_ms);
        if (c && c->function == base + addr::kMalloc) {
            c = d.Step(guest, true, block, now_ms);
        }
        if (!c || c->function != base + addr::kCreate) {
            return false;
        }
        const std::uint64_t handle = c->x[3];
        CHECK_FALSE(d.Step(guest, true, 0, now_ms));
        guest.Set(handle, request);
        guest.Set(request, std::uint32_t{addr::kRequestReady});
        c = d.Step(guest, false, 0, now_ms + 16);
        REQUIRE(c);
        CHECK(c->function == base + addr::kTakeCreated);
        CHECK_FALSE(d.Step(guest, true, actor, now_ms + 16));
        CHECK_FALSE(d.Step(guest, false, 0, now_ms + 33));  // Live() is set at a new frame
        return d.Live().count(copy.key) == 1 && d.Live().at(copy.key) == actor;
    };

    REQUIRE(make(0x40000000, 0));
    // Its own AI deletes it: gone, and not made again at once.
    guest.Set(std::uint64_t{0x40000000} + addr::kActorState, std::uint32_t{8});
    CHECK_FALSE(d.Step(guest, false, 0, 2000));
    CHECK(d.Live().empty());
    CHECK_FALSE(d.Step(guest, false, 0, 2500));
    // A second later it is made again.
    REQUIRE(make(0x41000000, 3000));
    CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
        return s.find("went by itself; made again (1 of 2)") != std::string::npos;
    }));

    guest.Set(std::uint64_t{0x41000000} + addr::kActorState, std::uint32_t{8});
    CHECK_FALSE(d.Step(guest, false, 0, 4000));
    REQUIRE(make(0x42000000, 5000));

    // The third time it stays gone.
    guest.Set(std::uint64_t{0x42000000} + addr::kActorState, std::uint32_t{8});
    CHECK_FALSE(d.Step(guest, false, 0, 6000));
    CHECK_FALSE(make(0x43000000, 8000));
    CHECK(d.Live().empty());
    CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
        return s.find("not made again") != std::string::npos;
    }));
}

TEST_CASE("spawn: a copy without remakes that went by itself is not made again") {
    namespace addr = CoopPuppet::addr;
    constexpr std::uint64_t base = 0x8000000;
    constexpr std::uint64_t block = 0x30000000;
    constexpr std::uint64_t actor = 0x40000000;
    constexpr std::uint64_t request = 0x50000000;
    FakeGuest guest;
    guest.Map(base + addr::kActorManagerPtr, 8);
    guest.Map(base + addr::kGotCreateDefault, 8);
    guest.Set(base + addr::kActorManagerPtr, std::uint64_t{0x20000000});
    guest.Map(block, CoopSpawn::Director::kSlots * CoopSpawn::Director::kSlotSize);
    guest.Map(actor, 0x600);
    guest.Map(request, 0x10);
    guest.Set(actor, std::uint64_t{0xabc});
    guest.Set(actor + addr::kActorState, std::uint32_t{addr::kStatePresent});

    CoopSpawn::Director d;
    Copy copy;
    copy.key = (1ULL << 63) | 2;
    copy.actor = "Enemy_Stalchild";
    copy.place = false;
    d.SetEnemies(base, {copy});
    REQUIRE(d.Step(guest, false, 0, 0));
    auto c = d.Step(guest, true, block, 0);
    REQUIRE(c);
    const std::uint64_t handle = c->x[3];
    d.Step(guest, true, 0, 0);
    guest.Set(handle, request);
    guest.Set(request, std::uint32_t{addr::kRequestReady});
    REQUIRE(d.Step(guest, false, 0, 16));
    d.Step(guest, true, actor, 16);
    CHECK_FALSE(d.Step(guest, false, 0, 33));
    REQUIRE(d.Live().count(copy.key) == 1);

    guest.Set(actor + addr::kActorState, std::uint32_t{8});
    CHECK_FALSE(d.Step(guest, false, 0, 100));
    CHECK_FALSE(d.Step(guest, false, 0, 5000));
    CHECK(d.Live().empty());
}

TEST_CASE("spawn: a copy waiting to be made again is not made once the input says remakes 0") {
    // Review of issue 124: a copy killed here is gone for the director at once,
    // while Sync sends remakes 0 only after two missed walks.
    namespace addr = CoopPuppet::addr;
    constexpr std::uint64_t base = 0x8000000;
    constexpr std::uint64_t block = 0x30000000;
    constexpr std::uint64_t actor = 0x40000000;
    constexpr std::uint64_t request = 0x50000000;
    FakeGuest guest;
    guest.Map(base + addr::kActorManagerPtr, 8);
    guest.Map(base + addr::kGotCreateDefault, 8);
    guest.Set(base + addr::kActorManagerPtr, std::uint64_t{0x20000000});
    guest.Map(block, CoopSpawn::Director::kSlots * CoopSpawn::Director::kSlotSize);
    guest.Map(actor, 0x600);
    guest.Map(request, 0x10);
    guest.Set(actor, std::uint64_t{0xabc});
    guest.Set(actor + addr::kActorState, std::uint32_t{addr::kStatePresent});

    std::vector<std::string> said;
    CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
    Copy copy;
    copy.key = (1ULL << 63) | 3;
    copy.actor = "Enemy_Stalchild";
    copy.place = false;
    copy.remakes = 3;
    d.SetEnemies(base, {copy});
    REQUIRE(d.Step(guest, false, 0, 0));
    auto c = d.Step(guest, true, block, 0);
    REQUIRE(c);
    const std::uint64_t handle = c->x[3];
    d.Step(guest, true, 0, 0);
    guest.Set(handle, request);
    guest.Set(request, std::uint32_t{addr::kRequestReady});
    REQUIRE(d.Step(guest, false, 0, 16));
    d.Step(guest, true, actor, 16);
    CHECK_FALSE(d.Step(guest, false, 0, 33));
    REQUIRE(d.Live().count(copy.key) == 1);

    // Killed here: gone while the input still says 3, so a remake is planned.
    guest.Set(actor + addr::kActorState, std::uint32_t{8});
    CHECK_FALSE(d.Step(guest, false, 0, 100));
    CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
        return s.find("made again (1 of 3)") != std::string::npos;
    }));
    // Two walks later Sync knows it died: remakes 0. Nothing is made, then or later.
    copy.remakes = 0;
    d.SetEnemies(base, {copy});
    CHECK_FALSE(d.Step(guest, false, 0, 200));
    CHECK_FALSE(d.Step(guest, false, 0, 1200));
    CHECK_FALSE(d.Step(guest, false, 0, 5000));
    CHECK(d.Live().empty());
}

namespace {

// A guest with a director's block and one actor ready to be taken.
struct StandInRig {
    static constexpr std::uint64_t base = 0x8000000;
    static constexpr std::uint64_t block = 0x30000000;
    static constexpr std::uint64_t actor = 0x40000000;
    static constexpr std::uint64_t request = 0x50000000;
    FakeGuest guest;
    StandInRig() {
        namespace addr = CoopPuppet::addr;
        guest.Map(base + addr::kActorManagerPtr, 8);
        guest.Map(base + addr::kGotCreateDefault, 8);
        guest.Set(base + addr::kActorManagerPtr, std::uint64_t{0x20000000});
        guest.Map(block, CoopSpawn::Director::kSlots * CoopSpawn::Director::kSlotSize);
        guest.Map(actor, 0x600);
        guest.Map(request, 0x10);
        guest.Set(actor, std::uint64_t{0xabc});
        guest.Set(actor + addr::kActorState, std::uint32_t{addr::kStatePresent});
    }
    // The name a create call asks for.
    std::string Name(const CoopPuppet::Call& c) {
        char name[32]{};
        REQUIRE(guest.Read(guest.Get<std::uint64_t>(c.x[1]), name, 31));
        return name;
    }
};

} // namespace

// Issue 85: a seed, arrow or hookshot copy is made from our stand-in pack (the
// game's own shootable made without a shooter is never drawn), placed as the
// puppet is (place and the pending transform, no setter call).
TEST_CASE("spawn: a seed copy is the stand-in the pack has, placed as the puppet is") {
    namespace addr = CoopPuppet::addr;
    using R = StandInRig;
    CHECK(std::string(CoopSpawn::StandIn("Shootable_DekuSeed")) == "CoopShot_Seed");
    CHECK(std::string(CoopSpawn::StandIn("NormalArrow")) == "CoopShot_Arrow");
    CHECK(std::string(CoopSpawn::StandIn("Shootable_Hook")) == "CoopShot_Hook");
    CHECK(std::string(CoopSpawn::StandIn("Shootable_HookLong")) == "CoopShot_HookLong");
    CHECK(CoopSpawn::StandIn("Item_Bomb").empty());
    CHECK(CoopSpawn::StandIn("Item_DekuNut").empty());
    CHECK(std::string(CoopSpawn::StandIn("Weapon_Boomerang")) == "CoopShot_Boomerang");

    StandInRig rig;
    CoopSpawn::Director d;
    d.SetStandIns({"CoopShot_Seed"});
    Copy copy;
    copy.key = 7;
    copy.actor = "Shootable_DekuSeed";
    copy.position = {1.0f, 2.0f, 3.0f};
    copy.rotation = std::array<float, 9>{0, 0, 1, 0, 1, 0, -1, 0, 0};
    copy.setter = true;
    d.SetInput(R::base, {copy});
    REQUIRE(d.Step(rig.guest, false, 0, 0));  // malloc
    auto c = d.Step(rig.guest, true, R::block, 0);
    REQUIRE(c);
    REQUIRE(c->function == R::base + addr::kCreate);
    CHECK(rig.Name(*c) == "CoopShot_Seed");
    const std::uint64_t handle = c->x[3];
    d.Step(rig.guest, true, 0, 0);
    rig.guest.Set(handle, R::request);
    rig.guest.Set(R::request, std::uint32_t{addr::kRequestReady});
    REQUIRE(d.Step(rig.guest, false, 0, 16));  // take
    d.Step(rig.guest, true, R::actor, 16);

    // Live: the place and the pending transform are written, the setter is not called.
    copy.position = {5.0f, 6.0f, 7.0f};
    d.SetInput(R::base, {copy});
    CHECK_FALSE(d.Step(rig.guest, false, 0, 33));
    CHECK(rig.guest.Get<float>(R::actor + addr::kActorPosition) == doctest::Approx(5.0f));
    CHECK(rig.guest.Get<float>(R::actor + addr::kActorPositionRequest + 8) == doctest::Approx(7.0f));
    CHECK(rig.guest.Get<float>(R::actor + addr::kActorRotationRequest + 8) == doctest::Approx(1.0f));
    CHECK(d.Live().at(7) == R::actor);
}

// downed-move-0130-2: the game's own actor with no physics body (the downed child's CrawlAnchor, a SimpleActor) is
// placed with the engine's pending transform too, as the setter main+0xc6fd60 stores it for such an actor: with the
// place alone its calc put it back where it was made. One with a body gets the place only, as before.
TEST_CASE("spawn: a real copy with no body is placed with the pending transform, one with a body is not") {
    namespace addr = CoopPuppet::addr;
    using R = StandInRig;
    for (const bool body : {false, true}) {
        CAPTURE(body);
        StandInRig rig;
        constexpr std::uint64_t parts = 0x60000000;
        rig.guest.Map(parts, 0x100);
        rig.guest.Set(R::actor + addr::kActorParts, parts);
        rig.guest.Set(parts + addr::kPartsPhysics, std::uint64_t{body ? 0x61000000u : 0u});
        CoopSpawn::Director d;
        Copy copy;
        copy.key = 9;
        copy.actor = "CrawlAnchor";
        copy.real = true;
        copy.position = {1.0f, 2.0f, 3.0f};
        copy.rotation = std::array<float, 9>{1, 0, 0, 0, 1, 0, 0, 0, 1};
        d.SetInput(R::base, {copy});
        REQUIRE(d.Step(rig.guest, false, 0, 0));  // malloc
        auto c = d.Step(rig.guest, true, R::block, 0);
        REQUIRE(c);
        REQUIRE(c->function == R::base + addr::kCreate);
        CHECK(rig.Name(*c) == "CrawlAnchor");
        const std::uint64_t handle = c->x[3];
        d.Step(rig.guest, true, 0, 0);
        rig.guest.Set(handle, R::request);
        rig.guest.Set(R::request, std::uint32_t{addr::kRequestReady});
        REQUIRE(d.Step(rig.guest, false, 0, 16));  // take
        d.Step(rig.guest, true, R::actor, 16);

        // Our Link slid: the anchor is wanted elsewhere, turned.
        copy.position = {5.0f, 6.0f, 7.0f};
        copy.rotation = std::array<float, 9>{0, 0, 1, 0, 1, 0, -1, 0, 0};
        d.SetInput(R::base, {copy});
        d.Step(rig.guest, false, 0, 33);
        REQUIRE(d.Live().count(9) == 1);
        CHECK(d.Live().at(9) == R::actor);
        CHECK(rig.guest.Get<float>(R::actor + addr::kActorPosition) == doctest::Approx(5.0f));
        CHECK(rig.guest.Get<float>(R::actor + addr::kActorRotation + 8) == doctest::Approx(1.0f));
        CHECK(rig.guest.Get<float>(R::actor + addr::kActorPositionRequest) == doctest::Approx(body ? 0.0f : 5.0f));
        CHECK(rig.guest.Get<float>(R::actor + addr::kActorPositionRequest + 8) == doctest::Approx(body ? 0.0f : 7.0f));
        CHECK(rig.guest.Get<float>(R::actor + addr::kActorRotationRequest + 8) == doctest::Approx(body ? 0.0f : 1.0f));
    }
}

// A name the pack does not list is never asked for (an old pack, or no pack):
// straight to the game's own actor.
TEST_CASE("spawn: without the stand-in in the pack, the copy is the game's own seed") {
    using R = StandInRig;
    namespace addr = CoopPuppet::addr;
    CHECK(CoopSpawn::StandInsIn("{\"actors\": [], \"sound\": true}").empty());
    CHECK(CoopSpawn::StandInsIn("{\"shots\": [{\"actor\": \"CoopShot_Seed\"}, {\"actor\": \"CoopShot_Hook\"}]}") ==
          std::set<std::string>{"CoopShot_Hook", "CoopShot_Seed"});
    CHECK(CoopSpawn::StandInsIn("CoopShot_SeedX").empty());
    // Issue 166: the impact actors of the pack's "impacts".
    CHECK(CoopSpawn::StandInsIn("{\"impacts\": [{\"actor\": \"CoopHit_SeedSpark\"}, "
                                "{\"actor\": \"CoopHit_ArrowSound\"}]}") ==
          std::set<std::string>{"CoopHit_SeedSpark", "CoopHit_ArrowSound"});

    for (const bool listed_other : {false, true}) {
        StandInRig rig;
        CoopSpawn::Director d;
        if (listed_other) {
            d.SetStandIns({"CoopShot_Arrow"});
        }
        Copy copy;
        copy.key = 1;
        copy.actor = "Shootable_DekuSeed";
        d.SetInput(R::base, {copy});
        REQUIRE(d.Step(rig.guest, false, 0, 0));
        auto c = d.Step(rig.guest, true, R::block, 0);
        REQUIRE(c);
        REQUIRE(c->function == R::base + addr::kCreate);
        CHECK(rig.Name(*c) == "Shootable_DekuSeed");
    }
}

// A stand-in that never becomes an actor (failed, timed out, dropped, or the
// take gave none) is made again; only kStandInTries failures in a row turn it
// off for the session.
TEST_CASE("spawn: a failed stand-in is tried again, then the game's own actor is used") {
    using R = StandInRig;
    namespace addr = CoopPuppet::addr;
    StandInRig rig;
    constexpr std::uint64_t failed = 0x51000000;
    rig.guest.Map(failed, 0x10);
    rig.guest.Set(failed, std::uint32_t{5});
    std::vector<std::string> said;
    CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
    d.SetStandIns({"CoopShot_Seed"});
    Copy copy;
    copy.key = 1;
    copy.actor = "Shootable_DekuSeed";
    d.SetInput(R::base, {copy});
    REQUIRE(d.Step(rig.guest, false, 0, 0));  // malloc
    auto c = d.Step(rig.guest, true, R::block, 0);
    std::uint64_t now = 0;
    std::vector<std::string> asked;
    // Each create of the stand-in fails a different way: state 5, a drop, no actor.
    for (int round = 0; round < 4 && c && c->function == R::base + addr::kCreate; ++round) {
        asked.push_back(rig.Name(*c));
        const std::uint64_t handle = c->x[3];
        d.Step(rig.guest, true, 0, now);
        now += 16;
        if (round == 0) {
            rig.guest.Set(handle, failed);
            c = d.Step(rig.guest, false, 0, now);  // failure seen, made again at once
        } else if (round == 1) {
            rig.guest.Set(handle, R::request);
            rig.guest.Set(R::request, std::uint32_t{addr::kRequestDrop});
            c = d.Step(rig.guest, false, 0, now);  // the drop call
            REQUIRE(c);
            REQUIRE(c->function == R::base + addr::kDropCreate);
            d.Step(rig.guest, true, 0, now);
            now += 16;
            CHECK_FALSE(d.Step(rig.guest, false, 0, now));  // (the scene's create gate: fix-create-oom-guard-v4-0152)
            now += CoopCreateGate::kFirstWaitMs;
            c = d.Step(rig.guest, false, 0, now);
        } else {
            rig.guest.Set(handle, R::request);
            rig.guest.Set(R::request, std::uint32_t{addr::kRequestReady});
            c = d.Step(rig.guest, false, 0, now);  // the take
            REQUIRE(c);
            REQUIRE(c->function == R::base + addr::kTakeCreated);
            d.Step(rig.guest, true, 0, now);  // it gave no actor
            now += 16;
            c = d.Step(rig.guest, false, 0, now);
        }
        now += 16;
    }
    REQUIRE(asked.size() == 4);
    CHECK(asked[0] == "CoopShot_Seed");
    CHECK(asked[1] == "CoopShot_Seed");
    CHECK(asked[2] == "CoopShot_Seed");
    CHECK(asked[3] == "Shootable_DekuSeed");
    CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
        return s.find("could not be made 3 times in a row") != std::string::npos;
    }));
}

// Issue 151 (fishing-2): another player's cast lure is seen, as a model-only
// stand-in no fish can bite; never as the game's own lure.
TEST_CASE("spawn: a lure copy is only ever its stand-in") {
    using R = StandInRig;
    namespace addr = CoopPuppet::addr;
    for (const char* lure : {"Weapon_Lure", "Weapon_SinkingLure"}) {
        CHECK_MESSAGE(CoopSpawn::IsShared(lure), lure);
        CHECK_MESSAGE(CoopSpawn::StandInOnly(lure), lure);
        CHECK_FALSE(CoopSpawn::Explodes(lure));
    }
    CHECK(std::string(CoopSpawn::StandIn("Weapon_Lure")) == "CoopShot_Lure");
    CHECK(std::string(CoopSpawn::StandIn("Weapon_SinkingLure")) == "CoopShot_SinkingLure");
    CHECK_FALSE(CoopSpawn::StandInOnly("Shootable_DekuSeed"));
    CHECK_FALSE(CoopSpawn::IsShared("Weapon_FishingRod"));
    CHECK_FALSE(CoopSpawn::IsShared("Obj_SinkingLure"));  // the one lying in the pond
    CHECK(CoopSpawn::StandInsIn("{\"shots\": [{\"actor\": \"CoopShot_Lure\"}]}") ==
          std::set<std::string>{"CoopShot_Lure"});

    // In the pack: made as the stand-in.
    {
        StandInRig rig;
        CoopSpawn::Director d;
        d.SetStandIns({"CoopShot_Lure"});
        Copy copy;
        copy.key = 1;
        copy.actor = "Weapon_Lure";
        d.SetInput(R::base, {copy});
        REQUIRE(d.Step(rig.guest, false, 0, 0));
        auto c = d.Step(rig.guest, true, R::block, 0);
        REQUIRE(c);
        REQUIRE(c->function == R::base + addr::kCreate);
        CHECK(rig.Name(*c) == "CoopShot_Lure");
    }
    // Not in the pack: no copy at all (a real lure here would draw the fish).
    {
        StandInRig rig;
        CoopSpawn::Director d;
        d.SetStandIns({"CoopShot_Seed"});
        Copy copy;
        copy.key = 1;
        copy.actor = "Weapon_Lure";
        d.SetInput(R::base, {copy});
        auto c = d.Step(rig.guest, false, 0, 0);
        if (c && c->function != R::base + addr::kCreate) {
            c = d.Step(rig.guest, true, R::block, 0);  // the slots' malloc
        }
        CHECK_FALSE((c && c->function == R::base + addr::kCreate));
        for (std::uint64_t ms = 16; ms < 200; ms += 16) {
            c = d.Step(rig.guest, false, 0, ms);
            CHECK_FALSE((c && c->function == R::base + addr::kCreate));
        }
        CHECK(d.Live().empty());
    }
}

// Issue 166, the native way: a seed copy is the stand-in that keeps the seed's own
// effect user, and where it lands the game's own search and emit play the seed's
// hit effect on it. No actor of ours is made for the effect.
namespace {
struct FxRig : StandInRig {
    static constexpr std::uint64_t table = 0x41000000;
    static constexpr std::uint64_t xlink = 0x41001000;
    static constexpr std::uint64_t user = 0x41002000;
    static constexpr std::uint64_t resource = 0x41003000;
    static constexpr std::uint64_t accessor = 0x41004000;
    static constexpr std::uint64_t found = 0x41005000;  // what the game's search names
    static constexpr std::uint64_t kSearch = 0x43db00;  // (read from the game's code, coop_spawn.cpp)
    static constexpr std::uint64_t kEmit = 0x440630;
    FxRig() {
        using D = CoopSpawn::Director;
        guest.Map(block + D::kSlots * D::kSlotSize, D::kNameCells * D::kNameCell);
        for (const std::uint64_t page : {table, xlink, user, resource}) {
            guest.Map(page, 0x100);
        }
        guest.Set(actor + 0x270, table);
        guest.Set(table + 0x68, xlink);
        guest.Set(xlink + 0x70, user);
        guest.Set(user + 0x58, resource);
        guest.Set(resource + 0x18, accessor);
    }
    // A seed copy with the effect stand-in, made and live as R::actor.
    void MakeLive(CoopSpawn::Director& d, Copy& copy) {
        namespace addr = CoopPuppet::addr;
        d.SetInput(base, {copy});
        REQUIRE(d.Step(guest, false, 0, 0));  // malloc
        auto c = d.Step(guest, true, block, 0);
        REQUIRE(c);
        REQUIRE(c->function == base + addr::kCreate);
        CHECK(Name(*c) == "CoopShotFx_Seed");
        const std::uint64_t handle = c->x[3];
        d.Step(guest, true, 0, 0);
        guest.Set(handle, request);
        guest.Set(request, std::uint32_t{addr::kRequestReady});
        REQUIRE(d.Step(guest, false, 0, 16));  // take
        d.Step(guest, true, actor, 16);
    }
};
} // namespace

TEST_CASE("spawn: a landed seed copy plays its hit effect through the game's own search and emit") {
    using R = FxRig;
    CHECK(std::string(CoopSpawn::EffectStandIn("Shootable_DekuSeed")) == "CoopShotFx_Seed");
    CHECK(std::string(CoopSpawn::EffectStandIn("NormalArrow")) == "CoopShotFx_Arrow");
    CHECK(CoopSpawn::EffectStandIn("Shootable_Hook").empty());
    CHECK(CoopSpawn::StandInsIn("{\"shots\": [{\"actor\": \"CoopShot_Seed\"}, {\"actor\": \"CoopShotFx_Seed\"}]}")
              .count("CoopShotFx_Seed") == 1);

    FxRig rig;
    std::vector<std::string> said;
    CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
    d.SetStandIns({"CoopShot_Seed", "CoopShotFx_Seed"});
    Copy copy;
    copy.key = 7;
    copy.actor = "Shootable_DekuSeed";
    copy.position = {1.0f, 2.0f, 3.0f};
    rig.MakeLive(d, copy);

    // Flying: nothing is asked of the effect system.
    d.SetInput(R::base, {copy});
    CHECK_FALSE(d.Step(rig.guest, false, 0, 33));
    // Landed: the search for the key in the seed's own table, then the emit with what it named.
    copy.effect = "Hit_AdditionalAttacker";
    d.SetInput(R::base, {copy});
    auto c = d.Step(rig.guest, false, 0, 50);
    REQUIRE(c);
    REQUIRE(c->function == R::base + R::kSearch);
    CHECK(c->x[0] == R::accessor);
    char key[32]{};
    REQUIRE(rig.guest.Read(c->x[2], key, 31));
    CHECK(std::string(key) == "Hit_AdditionalAttacker");
    const std::uint64_t locator = c->x[1];
    CHECK(rig.guest.Get<std::uint64_t>(locator) == 0);
    rig.guest.Set(locator, R::found);  // (the game's search fills it and answers true)
    c = d.Step(rig.guest, true, 1, 50);
    REQUIRE(c);
    REQUIRE(c->function == R::base + R::kEmit);
    CHECK(c->x[0] == R::user);
    CHECK(c->x[1] == locator);
    CHECK(c->x[2] != 0);
    CHECK(c->x[2] != locator);
    CHECK(c->x[3] == 0);
    CHECK_FALSE(d.Step(rig.guest, true, 0, 50));
    // Once for a copy.
    for (std::uint64_t ms = 66; ms < 200; ms += 16) {
        d.SetInput(R::base, {copy});
        CHECK_FALSE(d.Step(rig.guest, false, 0, ms));
    }
    CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
        return s.find("played its hit effect through the game's own emit") != std::string::npos;
    }));
}

TEST_CASE("spawn: a landed seed copy plays its landing sound on its sound user after its hit effect") {
    using R = FxRig;
    constexpr std::uint64_t sound_user = 0x41006000;
    constexpr std::uint64_t sound_resource = 0x41007000;
    constexpr std::uint64_t sound_accessor = 0x41008000;
    FxRig rig;
    rig.guest.Map(sound_user, 0x100);
    rig.guest.Map(sound_resource, 0x100);
    rig.guest.Set(R::xlink + 0x78, sound_user);  // the stand-in's SLink user (ReactionHit)
    rig.guest.Set(sound_user + 0x58, sound_resource);
    rig.guest.Set(sound_resource + 0x18, sound_accessor);
    std::vector<std::string> said;
    CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
    d.SetStandIns({"CoopShot_Seed", "CoopShotFx_Seed"});
    Copy copy;
    copy.key = 7;
    copy.actor = "Shootable_DekuSeed";
    rig.MakeLive(d, copy);
    copy.effect = "Hit_AdditionalAttacker";
    copy.sound = "Hit_SlingShot_Bullet";
    d.SetInput(R::base, {copy});
    // The effect first: search and emit on the ELink user, as ever.
    auto c = d.Step(rig.guest, false, 0, 50);
    REQUIRE(c);
    REQUIRE(c->function == R::base + R::kSearch);
    CHECK(c->x[0] == R::accessor);
    rig.guest.Set(c->x[1], R::found);
    c = d.Step(rig.guest, true, 1, 50);
    REQUIRE(c);
    REQUIRE(c->function == R::base + R::kEmit);
    CHECK(c->x[0] == R::user);
    // Then the sound: the same search and emit, on the SLink user with its key.
    c = d.Step(rig.guest, true, 0, 50);
    REQUIRE(c);
    REQUIRE(c->function == R::base + R::kSearch);
    CHECK(c->x[0] == sound_accessor);
    char key[32]{};
    REQUIRE(rig.guest.Read(c->x[2], key, 31));
    CHECK(std::string(key) == "Hit_SlingShot_Bullet");
    rig.guest.Set(c->x[1], R::found);
    c = d.Step(rig.guest, true, 1, 50);
    REQUIRE(c);
    REQUIRE(c->function == R::base + R::kEmit);
    CHECK(c->x[0] == sound_user);
    CHECK(c->x[3] == 0);
    CHECK_FALSE(d.Step(rig.guest, true, 0, 50));
    // Once for a copy.
    for (std::uint64_t ms = 66; ms < 200; ms += 16) {
        d.SetInput(R::base, {copy});
        CHECK_FALSE(d.Step(rig.guest, false, 0, ms));
    }
    CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
        return s.find("played its landing sound through the game's own emit") != std::string::npos;
    }));
    CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
        return s.find("played its hit effect through the game's own emit") != std::string::npos;
    }));
}

TEST_CASE("spawn: a copy with no sound user still plays its hit effect, and says why it has no sound") {
    using R = FxRig;
    FxRig rig;  // (no SLink user at xlink + 0x78)
    std::vector<std::string> said;
    CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
    d.SetStandIns({"CoopShot_Seed", "CoopShotFx_Seed"});
    Copy copy;
    copy.key = 7;
    copy.actor = "Shootable_DekuSeed";
    rig.MakeLive(d, copy);
    copy.effect = "Hit_AdditionalAttacker";
    copy.sound = "Hit_SlingShot_Bullet";
    d.SetInput(R::base, {copy});
    auto c = d.Step(rig.guest, false, 0, 50);
    REQUIRE(c);
    REQUIRE(c->function == R::base + R::kSearch);
    CHECK_FALSE(d.Step(rig.guest, true, 0, 50));  // the effect's search answered false; no sound user
    CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
        return s.find("has no sound user; no landing sound") != std::string::npos;
    }));
    d.SetInput(R::base, {copy});
    CHECK_FALSE(d.Step(rig.guest, false, 0, 66));  // and neither is asked again
}

TEST_CASE("spawn: no emit when the game's search does not know the key, or the copy has no effect user") {
    using R = FxRig;
    {
        FxRig rig;
        CoopSpawn::Director d;
        d.SetStandIns({"CoopShot_Seed", "CoopShotFx_Seed"});
        Copy copy;
        copy.key = 7;
        copy.actor = "Shootable_DekuSeed";
        rig.MakeLive(d, copy);
        copy.effect = "Hit_AdditionalAttacker";
        d.SetInput(R::base, {copy});
        auto c = d.Step(rig.guest, false, 0, 50);
        REQUIRE(c);
        REQUIRE(c->function == R::base + R::kSearch);
        CHECK_FALSE(d.Step(rig.guest, true, 0, 50));  // the search answered false
        d.SetInput(R::base, {copy});
        CHECK_FALSE(d.Step(rig.guest, false, 0, 66));  // and it is not asked again
    }
    {
        FxRig rig;
        rig.guest.Set(R::xlink + 0x70, std::uint64_t{0});  // a plain stand-in: no ELink user
        std::vector<std::string> said;
        CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
        d.SetStandIns({"CoopShot_Seed", "CoopShotFx_Seed"});
        Copy copy;
        copy.key = 7;
        copy.actor = "Shootable_DekuSeed";
        rig.MakeLive(d, copy);
        copy.effect = "Hit_AdditionalAttacker";
        d.SetInput(R::base, {copy});
        CHECK_FALSE(d.Step(rig.guest, false, 0, 50));
        CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
            return s.find("has no effect user") != std::string::npos;
        }));
    }
}

TEST_CASE("spawn: an effect stand-in the game will not make gives way to the plain stand-in") {
    using R = StandInRig;
    namespace addr = CoopPuppet::addr;
    StandInRig rig;
    constexpr std::uint64_t failed = 0x51000000;
    rig.guest.Map(failed, 0x10);
    rig.guest.Set(failed, std::uint32_t{5});
    std::vector<std::string> said;
    CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
    d.SetStandIns({"CoopShot_Seed", "CoopShotFx_Seed"});
    Copy copy;
    copy.key = 1;
    copy.actor = "Shootable_DekuSeed";
    d.SetInput(R::base, {copy});
    REQUIRE(d.Step(rig.guest, false, 0, 0));  // malloc
    auto c = d.Step(rig.guest, true, R::block, 0);
    std::uint64_t now = 0;
    std::vector<std::string> asked;
    for (int round = 0; round < 4 && c && c->function == R::base + addr::kCreate; ++round) {
        asked.push_back(rig.Name(*c));
        const std::uint64_t handle = c->x[3];
        d.Step(rig.guest, true, 0, now);
        now += 16;
        rig.guest.Set(handle, failed);         // create failed (state 5)
        c = d.Step(rig.guest, false, 0, now);  // seen, made again at once
        now += 16;
    }
    REQUIRE(asked.size() == 4);
    CHECK(asked[0] == "CoopShotFx_Seed");
    CHECK(asked[1] == "CoopShotFx_Seed");
    CHECK(asked[2] == "CoopShotFx_Seed");
    CHECK(asked[3] == "CoopShot_Seed");  // seen as before, with no hit effect
    CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
        return s.find("the plain stand-in is used") != std::string::npos;
    }));
}

// Issue 198 (row 8): the seed copy with its trail is asked for first; a game that will not make it
// gets the copy as before row 8 (CoopShotFx_Seed, still with its hit effect), said once.
TEST_CASE("spawn: a trail stand-in the game will not make gives way to the effect stand-in") {
    using R = StandInRig;
    namespace addr = CoopPuppet::addr;
    CHECK(std::string(CoopSpawn::TrailStandIn("Shootable_DekuSeed")) == "CoopShotTrail_Seed");
    CHECK(CoopSpawn::TrailStandIn("NormalArrow").empty());
    CHECK(CoopSpawn::StandInsIn("{\"shots\": [{\"actor\": \"CoopShotFx_Seed\"}, {\"actor\": \"CoopShotTrail_Seed\"}]}")
              .count("CoopShotTrail_Seed") == 1);
    CHECK(CoopSpawn::StandInsIn("{\"shots\": [{\"actor\": \"CoopShotFx_Seed\"}]}").count("CoopShotTrail_Seed") == 0);
    StandInRig rig;
    constexpr std::uint64_t failed = 0x51000000;
    rig.guest.Map(failed, 0x10);
    rig.guest.Set(failed, std::uint32_t{5});
    std::vector<std::string> said;
    CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
    d.SetStandIns({"CoopShot_Seed", "CoopShotFx_Seed", "CoopShotTrail_Seed"});
    Copy copy;
    copy.key = 1;
    copy.actor = "Shootable_DekuSeed";
    d.SetInput(R::base, {copy});
    REQUIRE(d.Step(rig.guest, false, 0, 0));  // malloc
    auto c = d.Step(rig.guest, true, R::block, 0);
    std::uint64_t now = 0;
    std::vector<std::string> asked;
    for (int round = 0; round < 5 && c && c->function == R::base + addr::kCreate; ++round) {
        asked.push_back(rig.Name(*c));
        const std::uint64_t handle = c->x[3];
        d.Step(rig.guest, true, 0, now);
        now += 16;
        rig.guest.Set(handle, failed);         // create failed
        c = d.Step(rig.guest, false, 0, now);  // seen, made again at once
        now += 16;
    }
    REQUIRE(asked.size() == 5);
    CHECK(asked[0] == "CoopShotTrail_Seed");
    CHECK(asked[1] == "CoopShotTrail_Seed");
    CHECK(asked[2] == "CoopShotTrail_Seed");
    CHECK(asked[3] == "CoopShotFx_Seed");  // the copy as before: hit effect, no trail
    CHECK(asked[4] == "CoopShotFx_Seed");  // (its own failures count from 0)
    CHECK(std::count_if(said.begin(), said.end(), [](const std::string& s) {
              return s.find("no seed trail this session") != std::string::npos;
          }) == 1);
    CHECK(std::none_of(said.begin(), said.end(), [](const std::string& s) {
        return s.find("the plain stand-in is used") != std::string::npos;
    }));
}

// Issue 166, the test route (LICHII_COOP_SHOT_EFFECTS=real): where a seed copy lands, the game's own seed is made there
// (Copy::real: never the pack's stand-in) and the game's own search and emit play the
// seed's hit effect on it. Nothing from the puppet pack.
namespace {
struct EffectRig : StandInRig {
    static constexpr std::uint64_t table = 0x41000000;
    static constexpr std::uint64_t xlink = 0x41001000;
    static constexpr std::uint64_t user = 0x41002000;
    static constexpr std::uint64_t resource = 0x41003000;
    static constexpr std::uint64_t accessor = 0x41004000;
    static constexpr std::uint64_t found = 0x41005000;  // what the game's search names
    static constexpr std::uint64_t kSearch = 0x43db00;  // (read from the game's code, coop_spawn.cpp)
    static constexpr std::uint64_t kEmit = 0x440630;
    EffectRig() {
        using D = CoopSpawn::Director;
        guest.Map(block + D::kSlots * D::kSlotSize, D::kNameCells * D::kNameCell);
        for (const std::uint64_t page : {table, xlink, user, resource}) {
            guest.Map(page, 0x100);
        }
        guest.Set(actor + 0x270, table);
        guest.Set(table + 0x68, xlink);
        guest.Set(xlink + 0x70, user);
        guest.Set(user + 0x58, resource);
        guest.Set(resource + 0x18, accessor);
    }
    static Copy Carrier() {
        Copy copy;
        copy.key = 7;
        copy.actor = "Shootable_DekuSeed";
        copy.position = {1.0f, 2.0f, 3.0f};
        copy.place = false;
        copy.real = true;
        return copy;
    }
    // The game's own seed for the effect, made and live as R::actor.
    void MakeLive(CoopSpawn::Director& d, const Copy& copy) {
        namespace addr = CoopPuppet::addr;
        d.SetInput(base, {copy});
        REQUIRE(d.Step(guest, false, 0, 0));  // malloc
        auto c = d.Step(guest, true, block, 0);
        REQUIRE(c);
        REQUIRE(c->function == base + addr::kCreate);
        CHECK(Name(*c) == "Shootable_DekuSeed");  // the game's own, though the pack has a stand-in
        const std::uint64_t handle = c->x[3];
        d.Step(guest, true, 0, 0);
        guest.Set(handle, request);
        guest.Set(request, std::uint32_t{addr::kRequestReady});
        REQUIRE(d.Step(guest, false, 0, 16));  // take
        d.Step(guest, true, actor, 16);
    }
};
} // namespace

TEST_CASE("spawn: the game's own seed made where a copy landed plays its hit effect through the game's search and emit") {
    using R = EffectRig;
    EffectRig rig;
    std::vector<std::string> said;
    CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
    d.SetStandIns({"CoopShot_Seed"});
    Copy copy = R::Carrier();
    rig.MakeLive(d, copy);

    // Made ahead of the moment: nothing is asked of the effect system, and it is left where it was made.
    d.SetInput(R::base, {copy});
    CHECK_FALSE(d.Step(rig.guest, false, 0, 33));
    // The moment: the search for the key in the seed's own table, then the emit with what it named.
    copy.effect = "Hit_AdditionalAttacker";
    d.SetInput(R::base, {copy});
    auto c = d.Step(rig.guest, false, 0, 50);
    REQUIRE(c);
    REQUIRE(c->function == R::base + R::kSearch);
    CHECK(c->x[0] == R::accessor);
    char key[32]{};
    REQUIRE(rig.guest.Read(c->x[2], key, 31));
    CHECK(std::string(key) == "Hit_AdditionalAttacker");
    const std::uint64_t locator = c->x[1];
    CHECK(rig.guest.Get<std::uint64_t>(locator) == 0);
    rig.guest.Set(locator, R::found);  // (the game's search fills it and answers true)
    c = d.Step(rig.guest, true, 1, 50);
    REQUIRE(c);
    REQUIRE(c->function == R::base + R::kEmit);
    CHECK(c->x[0] == R::user);
    CHECK(c->x[1] == locator);
    CHECK(c->x[2] != 0);
    CHECK(c->x[2] != locator);
    CHECK(c->x[3] == 0);
    CHECK_FALSE(d.Step(rig.guest, true, 0, 50));
    // Once for it.
    for (std::uint64_t ms = 66; ms < 200; ms += 16) {
        d.SetInput(R::base, {copy});
        CHECK_FALSE(d.Step(rig.guest, false, 0, ms));
    }
    CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
        return s.find("played its hit effect through the game's own emit") != std::string::npos;
    }));
    // Its short life over: deleted with the game's delete request.
    d.SetInput(R::base, {});
    c = d.Step(rig.guest, false, 0, 800);
    REQUIRE(c);
    CHECK(c->function == R::base + CoopPuppet::addr::kRequestDelete);
    CHECK(c->x[0] == R::actor);
}

TEST_CASE("spawn: no emit when the game's search does not know the key, or the actor has no effect user") {
    using R = EffectRig;
    {
        EffectRig rig;
        CoopSpawn::Director d;
        Copy copy = R::Carrier();
        rig.MakeLive(d, copy);
        copy.effect = "Hit_AdditionalAttacker";
        d.SetInput(R::base, {copy});
        auto c = d.Step(rig.guest, false, 0, 50);
        REQUIRE(c);
        REQUIRE(c->function == R::base + R::kSearch);
        CHECK_FALSE(d.Step(rig.guest, true, 0, 50));  // the search answered false
        d.SetInput(R::base, {copy});
        CHECK_FALSE(d.Step(rig.guest, false, 0, 66));  // and it is not asked again
    }
    {
        EffectRig rig;
        std::vector<std::string> said;
        CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
        Copy copy = R::Carrier();
        rig.MakeLive(d, copy);
        copy.effect = "Hit_AdditionalAttacker";
        d.SetInput(R::base, {copy});
        auto c = d.Step(rig.guest, false, 0, 50);
        REQUIRE(c);
        REQUIRE(c->function == R::base + R::kSearch);
        CHECK_FALSE(d.Step(rig.guest, true, 1, 50));  // true, but the locator stayed empty: said, no emit
        CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
            return s.find("named nothing") != std::string::npos;
        }));
    }
    {
        EffectRig rig;
        rig.guest.Set(R::xlink + 0x70, std::uint64_t{0});  // no ELink user
        std::vector<std::string> said;
        CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
        Copy copy = R::Carrier();
        rig.MakeLive(d, copy);
        copy.effect = "Hit_AdditionalAttacker";
        d.SetInput(R::base, {copy});
        CHECK_FALSE(d.Step(rig.guest, false, 0, 50));
        CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
            return s.find("has no effect user") != std::string::npos;
        }));
    }
}

// Issue 166: an impact actor (the spark or sound where a copy landed) is made
// by its own name, and only from a pack that lists it.
TEST_CASE("spawn: an impact actor is made only when the pack has it") {
    using R = StandInRig;
    namespace addr = CoopPuppet::addr;
    {
        StandInRig rig;
        CoopSpawn::Director d;
        d.SetStandIns({"CoopShot_Seed", "CoopHit_SeedSpark"});
        Copy copy;
        copy.key = 1;
        copy.actor = "CoopHit_SeedSpark";
        copy.place = false;
        d.SetInput(R::base, {copy});
        REQUIRE(d.Step(rig.guest, false, 0, 0));
        auto c = d.Step(rig.guest, true, R::block, 0);
        REQUIRE(c);
        REQUIRE(c->function == R::base + addr::kCreate);
        CHECK(rig.Name(*c) == "CoopHit_SeedSpark");
    }
    {
        StandInRig rig;
        CoopSpawn::Director d;
        d.SetStandIns({"CoopShot_Seed"});  // a pack built before the impacts
        Copy copy;
        copy.key = 1;
        copy.actor = "CoopHit_SeedSpark";
        copy.place = false;
        d.SetInput(R::base, {copy});
        auto c = d.Step(rig.guest, false, 0, 0);
        if (c && c->function != R::base + addr::kCreate) {
            c = d.Step(rig.guest, true, R::block, 0);  // the slots' malloc
        }
        CHECK_FALSE((c && c->function == R::base + addr::kCreate));
        for (std::uint64_t ms = 16; ms < 200; ms += 16) {
            c = d.Step(rig.guest, false, 0, ms);
            CHECK_FALSE((c && c->function == R::base + addr::kCreate));
        }
        CHECK(d.Live().empty());
    }
}

// Issue 198: the game dropped every create of the impact actors (built with an effect AI)
// so far. After kStandInTries drops in a row, none of that actor is asked for again.
TEST_CASE("spawn: an impact actor the game keeps dropping is not asked for again") {
    using R = StandInRig;
    namespace addr = CoopPuppet::addr;
    StandInRig rig;
    std::vector<std::string> said;
    CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
    d.SetStandIns({"CoopShot_Seed", "CoopHit_SeedSpark"});
    std::uint64_t now = 0;
    int created = 0;
    bool malloced = false;
    for (std::uint64_t key = 1; key <= 5; ++key) {
        Copy copy;
        copy.key = key;
        copy.actor = "CoopHit_SeedSpark";
        copy.place = false;
        d.SetInput(R::base, {copy});
        auto c = d.Step(rig.guest, false, 0, now);
        if (!malloced && c && c->function != R::base + addr::kCreate) {
            c = d.Step(rig.guest, true, R::block, now);  // the slots' malloc
            malloced = true;
        }
        now += 16;
        if (!(c && c->function == R::base + addr::kCreate)) {
            continue;
        }
        ++created;
        CHECK(rig.Name(*c) == "CoopHit_SeedSpark");
        const std::uint64_t handle = c->x[3];
        d.Step(rig.guest, true, 0, now);  // the create call returned
        rig.guest.Set(handle, R::request);
        rig.guest.Set(R::request, std::uint32_t{addr::kRequestDrop});
        c = d.Step(rig.guest, false, 0, now);  // the game dropped it: our drop call
        REQUIRE(c);
        REQUIRE(c->function == R::base + addr::kDropCreate);
        d.Step(rig.guest, true, 0, now);
        now += 16;
        d.Step(rig.guest, false, 0, now);  // the slot is let go and counted
        now += CoopCreateGate::kMaxWaitMs;  // (the scene's create gate: fix-create-oom-guard-v4-0152)
    }
    CHECK(created == 3);
    CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
        return s.find("CoopHit_SeedSpark: could not be made 3 times in a row; no more of it") != std::string::npos;
    }));
}

// Row 2571 (fix-create-oom-guard-v4-0152): shot copies the game dropped (no actor memory) were asked again at once, each
// another try at the game's unchecked effect-user path. A drop now starts the scene's one wait, shared with the bodies.
TEST_CASE("spawn: a dropped create holds every copy for the scene's wait, whoever's drop it was") {
    using R = StandInRig;
    namespace addr = CoopPuppet::addr;
    StandInRig rig;
    const auto gate = std::make_shared<CoopCreateGate::Gate>();
    CoopSpawn::Director d([](const std::string&) {});
    d.SetCreateGate(gate);
    d.SetScene("Market");
    d.SetStandIns({"CoopShot_Seed", "CoopForm_Stalfos"});
    Copy copy;
    copy.key = 1;
    copy.actor = "Shootable_DekuSeed";
    Copy other = copy;
    other.key = 2;
    d.SetInput(R::base, {copy, other});
    REQUIRE(d.Step(rig.guest, false, 0, 0));  // malloc
    auto c = d.Step(rig.guest, true, R::block, 0);
    const auto created = [&] { return c && c->function == R::base + addr::kCreate; };
    std::uint64_t now = 100;
    const auto drop = [&] {
        rig.guest.Set(c->x[3], R::request);
        rig.guest.Set(R::request, std::uint32_t{addr::kRequestDrop});
        d.SetInput(R::base, {copy});  // (one request answered at a time: the rig has one)
        auto e = d.Step(rig.guest, true, 0, now);
        if (!e) e = d.Step(rig.guest, false, 0, now);
        REQUIRE(e);
        REQUIRE(e->function == R::base + addr::kDropCreate);
        c = d.Step(rig.guest, true, 0, now);
    };
    REQUIRE(created());
    drop();
    CHECK(gate->DropsHere() == 1);
    d.SetInput(R::base, {copy, other});
    for (const std::uint64_t at : {now, now + 16, now + CoopCreateGate::kFirstWaitMs - 1}) {
        CHECK_FALSE(created());
        c = d.Step(rig.guest, false, 0, at);
    }
    CHECK_FALSE(created());
    now += CoopCreateGate::kFirstWaitMs;
    c = d.Step(rig.guest, false, 0, now);
    REQUIRE(created());
    drop();
    CHECK(gate->WaitLeft("Market", now) == CoopCreateGate::kMaxWaitMs);  // (twice in a row: the longer wait)
    now += CoopCreateGate::kMaxWaitMs;
    gate->Dropped("Market", now);  // another player's body, its own Director
    d.SetInput(R::base, {copy, other});
    c = d.Step(rig.guest, false, 0, now + 16);
    CHECK_FALSE(created());
    // Our own form is asked once a press: it does not wait.
    Copy form;
    form.key = CoopSpawn::Director::kFormKeyBit | 1;
    form.actor = "CoopForm_Stalfos";
    d.SetInput(R::base, {copy, form});
    c = d.Step(rig.guest, false, 0, now + 32);
    REQUIRE(created());
    CHECK(rig.Name(*c) == "CoopForm_Stalfos");
}

TEST_CASE("spawn: our cast lure's place is known for the fish rules") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    sync.Tick(kScene, 1, 0, {}, {}, send, copies);
    CHECK(sync.OwnLures().empty());
    sync.Tick(kScene, 1, 33 * kMs, {Made(0x100, 4.0f, "Weapon_Lure"), Made(0x200, 9.0f)}, {}, send,
              copies);
    auto lures = sync.OwnLures();
    REQUIRE(lures.size() == 1);
    CHECK(lures[0][0] == doctest::Approx(4.0f));
    sync.Tick(kScene, 1, 66 * kMs, {Made(0x100, 5.0f, "Weapon_Lure")}, {}, send, copies);
    lures = sync.OwnLures();
    REQUIRE(lures.size() == 1);
    CHECK(lures[0][0] == doctest::Approx(5.0f));
    // Reeled in: gone from the walk, so no longer ours to count.
    sync.Tick(kScene, 1, 99 * kMs, {}, {}, send, copies);
    CHECK(sync.OwnLures().empty());
}

// ---------------------------------------------------------------- issue 169

namespace {

Seen Bomb(std::uint64_t address, proto::Vec3 at, const char* animation = nullptr) {
    Seen s;
    s.address = address;
    s.name = "Item_Bomb";
    s.position = at;
    if (animation != nullptr) {
        s.animation = proto::Animation{animation, 4.0f, 1.0f};
    }
    return s;
}

bool HeldBit(const proto::ObjectState& s) {
    return s.state && (*s.state & proto::object_state::held) != 0;
}

} // namespace

TEST_CASE("spawn: our bomb over our Link is sent held, then let go when thrown (issue 169)") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.SetLink(proto::Vec3{0.0f, 0.0f, 0.0f});
    sync.Tick(kScene, 1, now, {}, none, send, copies);

    // Pulled out of the bag: over Link's head, playing Lifted.
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Bomb(0x6000, {0.2f, 1.3f, 0.0f}, "Lifted")}, none, send, copies);
    auto spawns = Of<proto::ObjectSpawn>(send);
    REQUIRE(spawns.size() == 1);
    CHECK(HeldBit(spawns[0].state));
    REQUIRE(spawns[0].state.animation);
    CHECK(spawns[0].state.animation->name == "Lifted");
    CHECK(proto::encode(send[0]));
    CHECK(sync.HeldMine() == 1);

    // Held still: sampled anyway (the fuse's frames), held.
    send.clear();
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Bomb(0x6000, {0.2f, 1.3f, 0.0f}, "Bomb_Blink")}, none, send, copies);
    auto samples = Of<proto::ObjectSample>(send);
    REQUIRE(samples.size() == 1);
    CHECK(HeldBit(samples[0].state));
    REQUIRE(samples[0].state.animation);
    CHECK(samples[0].state.animation->name == "Bomb_Blink");

    // Thrown: its own animation says so, and it goes at once.
    send.clear();
    now += 10 * kMs;
    sync.Tick(kScene, 1, now, {Bomb(0x6000, {0.5f, 1.4f, 0.0f}, "Thrown")}, none, send, copies);
    samples = Of<proto::ObjectSample>(send);
    REQUIRE(samples.size() == 1);
    REQUIRE(samples[0].state.state);
    CHECK_FALSE(HeldBit(samples[0].state));
    CHECK(sync.HeldMine() == 0);
}

TEST_CASE("spawn: a bomb out of our Link's hands for two walks is let go, and none is held without Link") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.SetLink(proto::Vec3{0.0f, 0.0f, 0.0f});
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Bomb(0x6000, {0.0f, 1.3f, 0.0f})}, none, send, copies);
    CHECK(sync.HeldMine() == 1);
    // Out of the box (no animation read): still held for one walk.
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Bomb(0x6000, {0.5f, 1.3f, 2.0f})}, none, send, copies);
    CHECK(sync.HeldMine() == 1);
    send.clear();
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Bomb(0x6000, {0.5f, 1.3f, 3.0f})}, none, send, copies);
    CHECK(sync.HeldMine() == 0);
    auto samples = Of<proto::ObjectSample>(send);
    REQUIRE(samples.size() == 1);
    CHECK_FALSE(HeldBit(samples[0].state));

    // Our Link not known: nothing is held.
    CoopSpawn::Sync other;
    other.SetLink(std::nullopt);
    other.Tick(kScene, 1, now, {}, none, send, copies);
    other.Tick(kScene, 1, now + 33 * kMs, {Bomb(0x7000, {0.0f, 1.3f, 0.0f})}, none, send, copies);
    CHECK(other.HeldMine() == 0);
}

TEST_CASE("spawn: row 390: our Lifter holding our bomb keeps it held however its place jumps, let go by the Lifter") {
    // rc4 A: 'bombs held: 1 of ours' / '0 of ours' flipped within one carry (our Link's lift said carrying all
    // along; the put-away's top speed 20 m/s): each flip made B swap the held stand-in and the bomb copy.
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.SetLink(proto::Vec3{0.0f, 0.0f, 0.0f});
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    auto bomb = [](proto::Vec3 at) {
        Seen s = Bomb(0x6000, at);
        s.actor_id = 0x42;
        return s;
    };
    CoopLiftPlayer::GameHeld holds;
    holds.state = 1;
    holds.id = 0x42;
    sync.SetOurHeld(holds);
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {bomb({0.0f, 1.3f, 0.0f})}, none, send, copies);
    REQUIRE(sync.HeldMine() == 1);
    // Its place jumps out of the box (and fast) for three walks: still held, never a sample saying let go.
    for (const float z : {2.0f, 0.1f, 3.0f}) {
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {bomb({0.5f, 1.3f, z})}, none, send, copies);
        CHECK(sync.HeldMine() == 1);
    }
    for (const auto& s : Of<proto::ObjectSample>(send)) {
        CHECK(HeldBit(s.state));
    }
    // The Lifter holds something else (or nothing): let go after kLeaveHandsWalks, even inside the box.
    CoopLiftPlayer::GameHeld other;
    other.state = 1;
    other.id = 0x77;
    sync.SetOurHeld(other);
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {bomb({0.0f, 1.3f, 0.0f})}, none, send, copies);
    CHECK(sync.HeldMine() == 1);
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {bomb({0.0f, 1.3f, 0.0f})}, none, send, copies);
    CHECK(sync.HeldMine() == 0);
    // The Lifter not read (or the bomb's id not read): the box decides, as before.
    CHECK(CoopBombShare::LifterSays(std::nullopt, 0x42) == CoopBombShare::Lift::unknown);
    CHECK(CoopBombShare::LifterSays(holds, CoopLiftPlayer::held::kNoId) == CoopBombShare::Lift::unknown);
    CHECK(CoopBombShare::LifterSays(holds, 0x42) == CoopBombShare::Lift::holds);
    CHECK(CoopBombShare::LifterSays(CoopLiftPlayer::GameHeld{}, 0x42) == CoopBombShare::Lift::not_it);
}

TEST_CASE("spawn: row 390: our own bomb put away after its first second is picked up, not exploded, nor a fuse") {
    // rc4 A: #0x389ffac7 put away after 3398 ms was sent 'reason 2' (B: 'copy 6 exploded'), and the put-aways'
    // lives (1.88-3.40 s) were taught to the fuse clock (1.99 s) while thrown bombs lived ~5.1 s.
    for (const bool rose : {true, false}) {
        CAPTURE(rose);
        CoopSpawn::Sync sync;  // the share off: the put-away is the game's own all the same
        std::vector<proto::Message> send;
        std::vector<Copy> copies;
        const std::map<std::uint64_t, std::uint64_t> none;
        std::uint64_t now = 1'000'000;
        sync.SetLink(proto::Vec3{0.0f, 0.0f, 0.0f});
        sync.Tick(kScene, 1, now, {}, none, send, copies);
        sync.SetPouch(10, now);
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {Bomb(0x6000, {0.0f, 1.3f, 0.0f}, "Lifted")}, none, send, copies);
        now += 3'400 * kMs;
        sync.Tick(kScene, 1, now, {Bomb(0x6000, {0.0f, 1.3f, 0.0f}, "Lifted")}, none, send, copies);
        sync.SetPouch(rose ? 11 : 10, now + 10 * kMs);
        send.clear();
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {}, none, send, copies);
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {}, none, send, copies);
        const auto removes = Of<proto::ObjectRemove>(send);
        REQUIRE(removes.size() == 1);
        if (rose) {
            CHECK(removes[0].reason == proto::RemoveReason::picked_up);
            CHECK_FALSE(sync.Fuse().Fuse());
        } else {
            CHECK(removes[0].reason == proto::RemoveReason::exploded);
            CHECK(sync.Fuse().Fuse());
        }
    }
    // Only Item_Bomb is stashed; never a bomb flower's fruit, never without the rise.
    CHECK(CoopBombShare::Stashed("Item_Bomb", false, true));
    CHECK_FALSE(CoopBombShare::Stashed("Item_Bomb", true, true));
    CHECK(CoopBombShare::Stashed("Item_Bombchu", false, true));  // fix-owner5b-u4: by its own pouch's word
    CHECK_FALSE(CoopBombShare::Stashed("Item_Bombchu", false, false));
    CHECK_FALSE(CoopBombShare::Stashed("Item_Bomb", false, false));
}

TEST_CASE("spawn: another player's held bomb is the held stand-in in the puppet's hands, then the bomb") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    std::map<std::uint64_t, std::uint64_t> live;
    sync.Tick(kScene, 2, 4'900'000, {}, live, send, copies);

    proto::ObjectSpawn spawn;
    spawn.id = {proto::ObjectKind::made, 1, 77};
    spawn.actor = "Item_Bomb";
    spawn.state.time = {5'000'000, 0};
    spawn.state.position = proto::Vec3{10.0f, 1.0f, 2.0f};
    spawn.state.velocity = proto::Vec3{0.0f, 0.0f, 0.0f};
    spawn.state.state = proto::object_state::held;
    spawn.state.animation = proto::Animation{"Bomb_Blink", 10.0f, 1.0f};
    sync.Receive(Wire(spawn, 1));
    proto::ObjectSample sample;
    sample.id = spawn.id;
    sample.state.time = {5'100'000, 1};
    sample.state.position = proto::Vec3{12.0f, 1.0f, 2.0f};
    sample.state.velocity = proto::Vec3{20.0f, 0.0f, 0.0f};
    sample.state.state = proto::object_state::held;
    sync.Receive(Wire(sample, 1));

    // Shown as late as the puppet, between the two samples, not carried on.
    sync.Tick(kScene, 2, 5'150'000, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].held);
    CHECK(copies[0].act == Act::show);
    CHECK(copies[0].position[0] == doctest::Approx(11.0f));
    REQUIRE(copies[0].animation);
    CHECK(copies[0].animation->name == "Bomb_Blink");
    CHECK(copies[0].animation->frame == doctest::Approx(10.0f + 30.0f * 0.05f));
    CHECK(sync.HeldCopies() == 1);
    const std::uint64_t held_key = copies[0].key;
    live[held_key] = 0x9000;

    // Thrown: a new key (the stand-in goes, the game's bomb is made), placed
    // along the owner's flight as late as when held, so it does not jump.
    sample.state.time = {5'200'000, 2};
    sample.state.position = proto::Vec3{13.0f, 2.0f, 2.0f};
    sample.state.velocity = proto::Vec3{10.0f, 0.0f, 0.0f};
    sample.state.state = std::uint8_t{0};
    sync.Receive(Wire(sample, 1));
    copies.clear();
    sync.Tick(kScene, 2, 5'200'000, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK_FALSE(copies[0].held);
    CHECK(copies[0].key != held_key);
    CHECK(copies[0].position[0] == doctest::Approx(12.0f));
    CHECK(sync.HeldCopies() == 0);
    CHECK(send.empty());
}

TEST_CASE("spawn: a bomb that goes off in its owner's hands is made as the bomb, then blown up") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    std::map<std::uint64_t, std::uint64_t> live;
    sync.Tick(kScene, 2, 4'900'000, {}, live, send, copies);
    proto::ObjectSpawn spawn;
    spawn.id = {proto::ObjectKind::made, 1, 78};
    spawn.actor = "Item_Bomb";
    spawn.state.time = {5'000'000, 0};
    spawn.state.position = proto::Vec3{10.0f, 1.0f, 2.0f};
    spawn.state.state = proto::object_state::held;
    sync.Receive(Wire(spawn, 1));
    sync.Tick(kScene, 2, 5'050'000, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].held);
    const std::uint64_t held_key = copies[0].key;
    live[held_key] = 0x9000;  // the stand-in is live

    proto::ObjectRemove remove;
    remove.id = spawn.id;
    remove.reason = proto::RemoveReason::exploded;
    remove.position = {10.0f, 1.0f, 2.0f};
    sync.Receive(Wire(remove, 1));
    copies.clear();
    sync.Tick(kScene, 2, 5'100'000, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].key != held_key);
    CHECK_FALSE(copies[0].held);
    CHECK(copies[0].act == Act::show);  // made first
    CHECK(copies[0].position[0] == doctest::Approx(10.0f));
    const std::uint64_t bomb_key = copies[0].key;

    live.erase(held_key);
    live[bomb_key] = 0xa000;
    copies.clear();
    sync.Tick(kScene, 2, 5'133'000, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].key == bomb_key);
    CHECK(copies[0].act == Act::explode);
}

TEST_CASE("spawn: a held copy is the bomb stand-in, and the owner's animation is played on it") {
    namespace addr = CoopPuppet::addr;
    using R = StandInRig;
    CHECK(std::string(CoopSpawn::HeldStandIn("Item_Bomb")) == "CoopShot_Bomb");
    CHECK(std::string(CoopSpawn::HeldStandIn("Item_Bombchu")) == "CoopShot_Bombchu");  // fix-owner5c-u6
    CHECK(CoopSpawn::StandInsIn("{\"shots\": [{\"actor\": \"CoopShot_Bomb\"}]}") ==
          std::set<std::string>{"CoopShot_Bomb"});
    CHECK(CoopSpawn::StandInsIn("{\"shots\": [{\"actor\": \"CoopShot_Bomb\"}, {\"actor\": \"CoopShot_Bombchu\"}]}") ==
          std::set<std::string>{"CoopShot_Bomb", "CoopShot_Bombchu"});

    StandInRig rig;
    CoopSpawn::Director d;
    d.SetStandIns({"CoopShot_Bomb"});
    Copy copy;
    copy.key = 9;
    copy.actor = "Item_Bomb";
    copy.position = {1.0f, 2.0f, 3.0f};
    copy.setter = true;
    copy.held = true;
    copy.animation = proto::Animation{"Bomb_Blink", 10.0f, 1.0f};
    d.SetInput(R::base, {copy});
    REQUIRE(d.Step(rig.guest, false, 0, 0));  // malloc
    auto c = d.Step(rig.guest, true, R::block, 0);
    REQUIRE(c);
    REQUIRE(c->function == R::base + addr::kCreate);
    CHECK(rig.Name(*c) == "CoopShot_Bomb");
    const std::uint64_t handle = c->x[3];
    d.Step(rig.guest, true, 0, 0);
    rig.guest.Set(handle, R::request);
    rig.guest.Set(R::request, std::uint32_t{addr::kRequestReady});
    REQUIRE(d.Step(rig.guest, false, 0, 16));  // take
    d.Step(rig.guest, true, R::actor, 16);

    // Its animations: [[[actor + 0x270] + 0x40] + 0x18] + 0x18, slot 0 Bomb_Wait.
    constexpr std::uint64_t table = 0x60000000, as = 0x61000000, inner = 0x62000000,
                            controller = 0x63000000, array = 0x64000000, slot0 = 0x65000000,
                            names = 0x66000000;
    for (const std::uint64_t a : {table, as, inner, controller, array, slot0, names}) {
        rig.guest.Map(a, 0x200);
    }
    rig.guest.Set(R::actor + 0x270, table);
    rig.guest.Set(table + 0x40, as);
    rig.guest.Set(as + 0x18, inner);
    rig.guest.Set(inner + 0x18, controller);
    rig.guest.Set(controller + addr::kSlotCount, std::int32_t{1});
    rig.guest.Set(controller + addr::kSlots, array);
    rig.guest.Set(array, slot0);
    REQUIRE(rig.guest.Write(names, "Bomb_Wait", 10));
    REQUIRE(rig.guest.Write(names + 0x20, "Bomb_Blink", 11));
    rig.guest.Set(slot0 + addr::kSlotName, names);
    rig.guest.Set(slot0 + addr::kSlotFrame, 0.0f);

    // Another command in slot 0: the owner's is played (no setter: a stand-in).
    c = d.Step(rig.guest, false, 0, 33);
    REQUIRE(c);
    CHECK(c->function == R::base + addr::kPlayAs);
    CHECK(rig.guest.Get<std::uint64_t>(c->x[0]) == R::actor);
    char played[16]{};
    REQUIRE(rig.guest.Read(rig.guest.Get<std::uint64_t>(c->x[0] + 8), played, 15));
    CHECK(std::string(played) == "Bomb_Blink");
    CHECK(rig.guest.Get<float>(c->x[0] + 0x14) == doctest::Approx(1.0f));
    CHECK_FALSE(d.Step(rig.guest, true, 0, 33));
    CHECK(rig.guest.Get<float>(R::actor + addr::kActorPositionRequest) == doctest::Approx(1.0f));

    // Playing it, frames off: the frame is set.
    rig.guest.Set(slot0 + addr::kSlotName, names + 0x20);
    c = d.Step(rig.guest, false, 0, 66);
    REQUIRE(c);
    CHECK(c->function == R::base + addr::kSetAsFrame);
    CHECK(c->x[0] == controller);
    CHECK(c->s0 == doctest::Approx(10.0f));
    CHECK_FALSE(d.Step(rig.guest, true, 0, 66));

    // On the owner's frame: nothing to do.
    rig.guest.Set(slot0 + addr::kSlotFrame, 11.0f);
    CHECK_FALSE(d.Step(rig.guest, false, 0, 100));

    // Not held: the game's own bomb.
    CoopSpawn::Director plain;
    plain.SetStandIns({"CoopShot_Bomb"});
    StandInRig rig2;
    copy.key = 10;
    copy.held = false;
    plain.SetInput(R::base, {copy});
    REQUIRE(plain.Step(rig2.guest, false, 0, 0));
    c = plain.Step(rig2.guest, true, R::block, 0);
    REQUIRE(c);
    CHECK(rig2.Name(*c) == "Item_Bomb");
}

// ---------------------------------------------------------------- issue 85

TEST_CASE("spawn: a boomerang copy is its stand-in, never the game's homing boomerang (issue 85)") {
    CHECK(CoopSpawn::StandInsIn("{\"shots\": [{\"actor\": \"CoopShot_Boomerang\"}]}") ==
          std::set<std::string>{"CoopShot_Boomerang"});
    using R = StandInRig;
    StandInRig rig;
    CoopSpawn::Director d;
    d.SetStandIns({"CoopShot_Boomerang"});
    Copy copy;
    copy.key = 9;
    copy.actor = "Weapon_Boomerang";
    copy.position = {1.0f, 2.0f, 3.0f};
    d.SetInput(R::base, {copy});
    REQUIRE(d.Step(rig.guest, false, 0, 0));  // malloc
    auto c = d.Step(rig.guest, true, R::block, 0);
    REQUIRE(c);
    CHECK(rig.Name(*c) == "CoopShot_Boomerang");
}

TEST_CASE("spawn: our hookshot tip sends its animation (the chain), a seed does not (issue 85)") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.Tick(kScene, 1, now, {}, none, send, copies);

    auto seen = [](std::uint64_t address, const char* name, float z, const char* animation) {
        Seen s;
        s.address = address;
        s.name = name;
        s.position = {0.0f, 1.0f, z};
        s.animation = proto::Animation{animation, 2.0f, 1.0f};
        return s;
    };
    now += 33 * kMs;
    sync.Tick(kScene, 1, now,
              {seen(0x7000, "Shootable_Hook", 0.5f, "HookshotShootHook"),
               seen(0x7100, "Shootable_DekuSeed", 0.5f, "Anything")},
              none, send, copies);
    auto spawns = Of<proto::ObjectSpawn>(send);
    REQUIRE(spawns.size() == 2);
    for (const auto& s : spawns) {
        if (s.actor == "Shootable_Hook") {
            REQUIRE(s.state.animation);
            CHECK(s.state.animation->name == "HookshotShootHook");
            CHECK_FALSE(s.state.fuse);
        } else {
            CHECK_FALSE(s.state.animation);
        }
    }

    send.clear();
    now += 40 * kMs;
    sync.Tick(kScene, 1, now,
              {seen(0x7000, "Shootable_Hook", 3.0f, "HookshotChainExtend"),
               seen(0x7100, "Shootable_DekuSeed", 3.0f, "Anything")},
              none, send, copies);
    auto samples = Of<proto::ObjectSample>(send);
    REQUIRE_FALSE(samples.empty());
    int hooks = 0;
    for (const auto& s : samples) {
        if (s.state.animation) {
            ++hooks;
            CHECK(s.state.animation->name == "HookshotChainExtend");
            CHECK_FALSE(s.state.state);  // never the bomb's held bit
        }
    }
    CHECK(hooks == 1);
}

// fix-hookshot-shot-other-games-0152 (issue 85): the whole made-things path, owner A to watcher B, for a hookshot and a
// Longshot: B makes the tip's stand-in (its model is the chain, driven by A's poses), follows A's path to the same end
// point, keeps it while it holds there, brings it back and ends it on A's end, then says the proof line.
TEST_CASE("spawn: a hookshot fired in A is drawn in B from hand to end point and ends on A's end (issue 85)") {
    for (const char* actor : {"Shootable_Hook", "Shootable_HookLong"}) {
        CAPTURE(actor);
        const bool longshot = std::string(actor) == "Shootable_HookLong";
        const float reach = longshot ? 20.0f : 10.0f;
        const std::map<std::uint64_t, std::uint64_t> none;
        CoopSpawn::Sync a;
        CoopSpawn::Sync b;
        std::vector<proto::Message> a_send;
        std::vector<proto::Message> b_send;
        std::vector<Copy> a_copies;
        std::vector<Copy> b_copies;
        std::map<std::uint64_t, std::uint64_t> b_live;
        std::uint64_t now = 1'000'000;
        a.Tick(kScene, 1, now, {}, none, a_send, a_copies);
        b.Tick(kScene, 2, now, {}, b_live, b_send, b_copies);

        // A's tip: out to its end point in 10 walks, held there 10 walks (A's Link pulled), back in 10, gone.
        std::vector<float> path;
        for (int i = 0; i <= 10; ++i) path.push_back(reach * float(i) / 10.0f);
        for (int i = 0; i < 10; ++i) path.push_back(reach);
        for (int i = 9; i >= 0; --i) path.push_back(reach * float(i) / 10.0f);
        path.push_back(-1.0f);  // gone
        std::optional<std::uint64_t> key;
        float b_far = 0.0f;
        bool b_removed = false;
        std::size_t b_shown = 0;
        std::vector<std::string> notes;  // the sync's notes are this walk's only
        // Ticks past the end, so B (shown later than A, as the puppet is) plays out A's end too.
        for (std::size_t step = 0; step < path.size() + 30; ++step) {
            now += 33 * kMs;
            std::vector<Seen> a_seen;
            if (step < path.size() && path[step] >= 0.0f) {
                Seen s = Made(0x7200, path[step], actor);
                s.animation = proto::Animation{"HookshotChainExtend", 0.0f, 1.0f};
                a_seen.push_back(std::move(s));
            }
            a_send.clear();
            a_copies.clear();
            a.Tick(kScene, 1, now, a_seen, none, a_send, a_copies);
            CHECK(a_copies.empty());  // A never copies its own shot
            for (const auto& m : a_send) {
                b.Receive(Wire(m, 1));
            }
            b_copies.clear();
            b.Tick(kScene, 2, now, {}, b_live, b_send, b_copies);
            notes.insert(notes.end(), b.BombNotes().begin(), b.BombNotes().end());
            for (const Copy& c : b_copies) {
                if (c.actor != actor) continue;
                if (!key) key = c.key;
                CHECK(c.key == *key);  // one copy for its whole life
                CHECK(c.pose_of == 1);  // its chain takes A's poses
                if (c.act == Act::show) {
                    ++b_shown;
                    b_live[c.key] = 0x9200;  // the director made it
                    b_far = std::max(b_far, c.position[0]);
                    CHECK(c.position[0] <= reach + 0.01f);  // never past A's end point
                } else if (c.act == Act::remove) {
                    b_removed = true;
                    b_live.erase(c.key);
                }
            }
        }
        CHECK(b_send.empty());  // B never sends A's shot back
        REQUIRE(key);
        CHECK(b_shown > 20);
        CHECK(b_far == doctest::Approx(reach).epsilon(0.01));
        CHECK(b_removed);
        const std::string want = std::string("seen: shot ") + (longshot ? "longshot" : "hook") + " of p1 drawn ";
        const auto it = std::find_if(notes.begin(), notes.end(),
                                     [&](const std::string& n) { return n.find(want) != std::string::npos; });
        REQUIRE(it != notes.end());
        CHECK(it->find(longshot ? "reach 20.0 m" : "reach 10.0 m") != std::string::npos);
    }
}

// Issue 85's arrow point: an arrow's turn goes with it (the walk reads every shared shot's 3x3) and its copy wears it.
TEST_CASE("spawn: an arrow's copy carries its owner's rotation in flight (issue 85)") {
    const std::map<std::uint64_t, std::uint64_t> none;
    CoopSpawn::Sync a;
    CoopSpawn::Sync b;
    std::vector<proto::Message> a_send;
    std::vector<proto::Message> b_send;
    std::vector<Copy> a_copies;
    std::vector<Copy> b_copies;
    std::uint64_t now = 1'000'000;
    a.Tick(kScene, 1, now, {}, none, a_send, a_copies);
    b.Tick(kScene, 2, now, {}, none, b_send, b_copies);
    // Pointing along +x, tipped 30 degrees down.
    const float c30 = std::cos(0.5235988f);
    const float s30 = std::sin(0.5235988f);
    const CoopPuppet::Mat3 turn{c30, -s30, 0.0f, s30, c30, 0.0f, 0.0f, 0.0f, 1.0f};
    std::optional<CoopPuppet::Mat3> got;
    for (int i = 0; i < 12; ++i) {
        now += 33 * kMs;
        Seen s = Made(0x7300, float(i), "NormalArrow");
        s.rotation = turn;
        a_send.clear();
        a.Tick(kScene, 1, now, {s}, none, a_send, a_copies);
        for (const auto& m : a_send) {
            b.Receive(Wire(m, 1));
        }
        b_copies.clear();
        b.Tick(kScene, 2, now, {}, none, b_send, b_copies);
        for (const Copy& c : b_copies) {
            if (c.actor == "NormalArrow" && c.rotation) got = c.rotation;
        }
    }
    REQUIRE(got);
    for (std::size_t i = 0; i < 9; ++i) {
        CHECK((*got)[i] == doctest::Approx(turn[i]).epsilon(0.01));
    }
}

// Issue 199: another player's horse (coop_ride.h, SetRides) is only ever the
// stand-in CoopRide_Epona: the game's own Epona here would run on her own AI.
TEST_CASE("spawn: a ridden horse copy is only ever its stand-in") {
    using R = StandInRig;
    namespace addr = CoopPuppet::addr;
    CHECK(std::string(CoopSpawn::StandIn("Animal_Epona_Adult")) == "CoopRide_Epona");
    CHECK(CoopSpawn::StandInOnly("Animal_Epona_Adult"));
    CHECK_FALSE(CoopSpawn::IsShared("Animal_Epona_Adult"));  // not a thing a player makes
    CHECK(CoopSpawn::StandInsIn("{\"shots\": [{\"actor\": \"CoopRide_Epona\"}]}") ==
          std::set<std::string>{"CoopRide_Epona"});
    Copy copy;
    copy.key = (1ull << 61) | (2ull << 32) | 1;
    copy.actor = "Animal_Epona_Adult";
    copy.position = {1.0f, 2.0f, 3.0f};
    {
        StandInRig rig;
        CoopSpawn::Director d;
        d.SetStandIns({"CoopRide_Epona"});
        d.SetRides(R::base, {copy});
        REQUIRE(d.Step(rig.guest, false, 0, 0));
        auto c = d.Step(rig.guest, true, R::block, 0);
        REQUIRE(c);
        REQUIRE(c->function == R::base + addr::kCreate);
        CHECK(rig.Name(*c) == "CoopRide_Epona");
    }
    {
        StandInRig rig;
        CoopSpawn::Director d;
        d.SetStandIns({"CoopShot_Seed"});  // a pack built before the horse
        d.SetRides(R::base, {copy});
        auto c = d.Step(rig.guest, false, 0, 0);
        if (c && c->function != R::base + addr::kCreate) {
            c = d.Step(rig.guest, true, R::block, 0);  // the slots' malloc
        }
        CHECK_FALSE((c && c->function == R::base + addr::kCreate));
        for (std::uint64_t ms = 16; ms < 200; ms += 16) {
            c = d.Step(rig.guest, false, 0, ms);
            CHECK_FALSE((c && c->function == R::base + addr::kCreate));
        }
        CHECK(d.Live().empty());
    }
}

// design-epona-p4-fail-0144 P1 (fault 2): through the real Director. It makes one actor per key and never twice: the
// key of a horse copy deleted as the watcher left is spent. Rides gives her a new key when she is shown again, so a
// watcher who comes back while the rider never stopped riding gets her made again.
TEST_CASE("spawn: a ridden horse shown, gone and shown again is made twice (epona-p4-fail P1)") {
    using R = StandInRig;
    namespace addr = CoopPuppet::addr;
    StandInRig rig;
    CoopSpawn::Director d;
    d.SetStandIns({"CoopRide_Epona"});
    CoopRide::Rides rides;
    proto::PlayerRide on;
    on.player_number = 2;
    on.flags = proto::kRideRiding;
    on.horse = "Animal_Epona_Adult";
    on.offset = {0.0f, -1.1f, 0.0f};
    CoopPuppet::Remote rider;
    rider.number = 2;
    rider.scene = "HyruleField";
    rider.position = {1.0f, 2.0f, 3.0f};
    rider.rotation = CoopPuppet::Quat{0.0f, 0.0f, 0.0f, 1.0f};
    rider.adult = true;
    rider.anim = CoopPuppet::Anim{"HorseMove", 0.0f, 1.0f};
    std::uint64_t now_us = 1'000'000;
    std::uint64_t ms = 0;
    int creates = 0;
    bool malloced = false;
    bool taking = false;
    // Frames of the Director: the slots' malloc, a create (its request made ready at once), its take, deletes.
    auto frames = [&](const std::vector<Copy>& copies) {
        d.SetRides(R::base, copies);
        for (int i = 0; i < 12; ++i) {
            ms += 16;
            auto c = d.Step(rig.guest, false, 0, ms);
            if (!c) {
                continue;
            }
            if (c->function == R::base + addr::kCreate) {
                ++creates;
                const std::uint64_t handle = c->x[3];
                d.Step(rig.guest, true, 0, ms);
                rig.guest.Set(handle, R::request);
                rig.guest.Set(R::request, std::uint32_t{addr::kRequestReady});
                taking = true;
            } else if (!malloced) {
                malloced = true;
                d.Step(rig.guest, true, R::block, ms);
            } else if (taking) {
                taking = false;
                d.Step(rig.guest, true, R::actor, ms);
            } else {
                d.Step(rig.guest, true, 0, ms);
            }
        }
    };
    const std::optional<std::string> field = std::string("HyruleField");
    auto plan = [&](const std::optional<std::string>& scene) {
        now_us += 33'000;
        rides.Receive(on, now_us);
        return rides.Plan(scene, false, {rider}, 1u << 2, now_us + 5'000);
    };
    const auto shown = plan(field);
    REQUIRE(shown.size() == 1);
    frames(shown);
    CHECK(creates == 1);
    CHECK(d.Live().count(shown[0].key) == 1);
    // We go to Kakariko: the copy is deleted; the rider's PLAYER_RIDE never stops.
    const auto away = plan(std::string("KakarikoVillage"));
    CHECK(away.empty());
    frames(away);
    CHECK(d.Live().count(shown[0].key) == 0);
    // The cause: the same key again is never made again.
    frames(shown);
    CHECK(creates == 1);
    frames({});
    // Back in the field: Rides gives a new key, and the Director makes her again.
    const auto again = plan(field);
    REQUIRE(again.size() == 1);
    CHECK(again[0].key != shown[0].key);
    frames(again);
    CHECK(creates == 2);
}

// Native puppets phase 2 (coop_bomb_share.h, LICHII_COOP_BOMB_SHARE=1): a
// bomb changes hands through the spawn sync.
namespace {

struct BombRun {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    std::map<std::uint64_t, std::uint64_t> live;
    std::uint64_t now = 5'000'000;
    std::uint8_t self = 2;

    BombRun() { sync.SetLink(proto::Vec3{10.0f, 0.0f, 2.0f}); }  // beside BombAt's copies

    void Tick(std::vector<Seen> seen = {}) {
        send.clear();
        copies.clear();
        now += 33 * kMs;
        sync.Tick(kScene, self, now, seen, live, send, copies);
    }
    const Copy* CopyOf(std::uint64_t key) const {
        for (const Copy& c : copies) {
            if (c.key == key) {
                return &c;
            }
        }
        return nullptr;
    }
};

const proto::ObjectId kTheirs{proto::ObjectKind::made, 1, 77};

Seen BombAt(std::uint64_t address, const char* animation, std::uint64_t vtable = 0xB0B) {
    Seen s = Bomb(address, {10.0f, 1.0f, 2.0f}, animation);
    s.vtable = vtable;
    return s;
}

// P1's bomb put down (not held), fuse `fuse` (none: unlit), as a copy here
// made by the director at 0x9000. Returns its key.
std::uint64_t TheirBomb(BombRun& run, std::optional<float> fuse = 3.0f) {
    proto::ObjectSpawn spawn;
    spawn.id = kTheirs;
    spawn.actor = "Item_Bomb";
    spawn.flags = proto::object_spawn::projectile;
    spawn.state.time = {run.now, 0};
    spawn.state.position = proto::Vec3{10.0f, 1.0f, 2.0f};
    spawn.state.velocity = proto::Vec3{0.0f, 0.0f, 0.0f};
    spawn.state.fuse = fuse;
    spawn.state.state = std::uint8_t{0};
    run.sync.Receive(Wire(spawn, 1));
    run.Tick();
    REQUIRE(run.copies.size() == 1);
    const std::uint64_t key = run.copies[0].key;
    run.live[key] = 0x9000;
    run.Tick({BombAt(0x9000, "Bomb_Blink")});
    return key;
}

proto::HandoverState HandedTo(std::uint64_t at, std::optional<float> fuse, std::uint16_t epoch = 1) {
    proto::HandoverState h;
    h.id = kTheirs;
    h.epoch = epoch;
    h.state.time = {at, 9};
    h.state.position = proto::Vec3{10.0f, 1.0f, 2.0f};
    h.state.fuse = fuse;
    return h;
}

}  // namespace

namespace {
// P1's kTheirs a walk later: 8 m/s towards the boss (at -z of it), thrown up and falling.
proto::Vec3 FlightAt(float s) { return {10.0f, 1.0f + 2.0f * s, 2.0f - 8.0f * s}; }
void Fly(BombRun& run, float s, std::uint16_t sequence, bool held = false) {
    proto::ObjectSample p;
    p.id = kTheirs;
    p.state.time = {run.now, sequence};
    p.state.position = FlightAt(s);
    p.state.velocity = proto::Vec3{0.0f, 0.0f, sequence % 2 == 0 ? 0.0f : -16.0f};  // one walk's own: 0 or twice the speed
    p.state.state = held ? proto::object_state::held : std::uint8_t{0};
    p.state.fuse = 0.5f;
    run.sync.Receive(Wire(p, 1));
}
}  // namespace

// Lane run gb0b-kd, 0 of 6 eaten: the taken bomb was no longer placed and its body had no speed: it fell 2.1-2.3 m from
// the hands and was blown on a guessed 0.5 s fuse. Now it flies on until it is ours, then at its flight's speed.
TEST_CASE("weak point: a bomb taken in flight keeps flying: placed until it is ours, then let go at its speed") {
    BombRun run;
    run.sync.SetLink(proto::Vec3{40.0f, 0.0f, 2.0f});
    run.sync.SetBombShare(true);
    run.Tick();
    const std::uint64_t key = TheirBomb(run, 0.6f);
    run.sync.SetMouth(CoopWeakPoint::Mouth{{10.0f, 0.0f, -8.0f}, {0.0f, 0.0f, 1.0f}});
    std::size_t takes = 0;
    float s = 0.033f;  // (TheirBomb's two walks: 0.066 s at the first sample below)
    std::uint16_t n = 2;
    while (takes == 0 && s < 0.4f) {
        s += 0.033f;
        Fly(run, s, n++);
        run.Tick({BombAt(0x9000, "Bomb_Blink")});
        takes += Of<proto::BombTake>(run.send).size();
        REQUIRE(run.CopyOf(key) != nullptr);
        CHECK(run.CopyOf(key)->place);
    }
    REQUIRE(takes == 1);
    s += 0.033f;
    const proto::Vec3 let_go = FlightAt(s);
    proto::HandoverState handed = HandedTo(run.now, 0.4f);
    handed.state.position = let_go;
    handed.state.velocity = proto::Vec3{0.0f, 0.0f, 0.0f};  // (a walk that saw no move)
    run.sync.Receive(Wire(handed, 1));
    const Copy* c = nullptr;
    int walks = 0;
    for (; walks < 12; ++walks) {
        run.Tick({BombAt(0x9000, "Bomb_Blink")});
        c = run.CopyOf(key);
        REQUIRE(c != nullptr);
        if (c->act == Act::release) break;
        CHECK(c->act == Act::show);  // not blown on the guessed fuse
        CHECK(c->place);
    }
    REQUIRE(c->act == Act::release);
    CHECK(walks >= 2);  // shown as late as ever: it does not jump to its newest place
    REQUIRE(c->launch);
    CHECK((*c->launch)[2] == doctest::Approx(-8.0f).epsilon(0.15));
    CHECK((*c->launch)[1] == doctest::Approx(2.0f).epsilon(0.15));
    CHECK(run.sync.Mine() == 1);
    const auto samples = Of<proto::ObjectSample>(run.send);
    REQUIRE(samples.size() == 1);
    REQUIRE(samples[0].state.fuse);
    CHECK(*samples[0].state.fuse > 1.5f);  // time to reach him
    CoopBombShare::TheOwnBombs().Clear();
}

TEST_CASE("weak point: a bomb taken for his mouth is named for his bomb slot, asked for and then ours") {
    // fix-king-dodongo-bomb-eaten-0152: his inhale pulls only the bomb in his own bomb slot (coop_weak_point.h).
    BombRun run;
    run.sync.SetLink(proto::Vec3{40.0f, 0.0f, 2.0f});
    run.sync.SetBombShare(true);
    run.Tick();
    const std::uint64_t key = TheirBomb(run, 0.6f);
    CHECK(run.sync.MouthBombs().empty());  // theirs, not asked for: his slot is left alone
    run.sync.SetMouth(CoopWeakPoint::Mouth{{10.0f, 0.0f, -8.0f}, {0.0f, 0.0f, 1.0f}});
    std::size_t takes = 0;
    float s = 0.033f;
    std::uint16_t n = 2;
    while (takes == 0 && s < 0.4f) {
        s += 0.033f;
        Fly(run, s, n++);
        run.Tick({BombAt(0x9000, "Bomb_Blink")});
        takes += Of<proto::BombTake>(run.send).size();
    }
    REQUIRE(takes == 1);
    auto bombs = run.sync.MouthBombs();
    REQUIRE(bombs.size() == 1);
    CHECK(bombs[0].actor == 0x9000);
    CHECK(bombs[0].id == kTheirs.value);
    CHECK_FALSE(bombs[0].ours);
    s += 0.033f;
    proto::HandoverState handed = HandedTo(run.now, 0.4f);
    handed.state.position = FlightAt(s);
    run.sync.Receive(Wire(handed, 1));
    const Copy* c = nullptr;
    for (int walks = 0; walks < 12; ++walks) {
        run.Tick({BombAt(0x9000, "Bomb_Blink")});
        c = run.CopyOf(key);
        REQUIRE(c != nullptr);
        REQUIRE(run.sync.MouthBombs().size() == 1);  // never out of the list between the two
        if (c->act == Act::release) break;
    }
    REQUIRE(c->act == Act::release);
    bombs = run.sync.MouthBombs();
    REQUIRE(bombs.size() == 1);
    CHECK(bombs[0].actor == 0x9000);
    CHECK(bombs[0].ours);
    CoopBombShare::TheOwnBombs().Clear();
}

TEST_CASE("weak point: a bomb our Link lifted, or one refused, is not named for his bomb slot") {
    const CoopWeakPoint::Mouth mouth{{10.0f, 0.0f, -4.0f}, {0.0f, 0.0f, 1.0f}};
    {
        BombRun run;
        run.sync.SetBombShare(true);
        run.Tick();
        TheirBomb(run);
        run.now += 500 * kMs;
        run.sync.SetMouth(mouth);
        run.Tick({BombAt(0x9000, "Bomb_Blink")});
        REQUIRE(Of<proto::BombTake>(run.send).size() == 1);
        run.Tick({BombAt(0x9000, "Lifted")});
        run.sync.Receive(Wire(HandedTo(run.now, 2.0f), 1));
        run.Tick({BombAt(0x9000, "Lifted")});
        CHECK(run.sync.Mine() == 1);
        CHECK(run.sync.MouthBombs().empty());  // in our Link's hands: his own throw makes it his brain's pick
        CoopBombShare::TheOwnBombs().Clear();
    }
    {
        BombRun run;
        run.sync.SetBombShare(true);
        run.Tick();
        TheirBomb(run);
        run.now += 500 * kMs;
        run.sync.SetMouth(mouth);
        run.Tick({BombAt(0x9000, "Bomb_Blink")});
        REQUIRE(Of<proto::BombTake>(run.send).size() == 1);
        proto::BombAnswer no;
        no.id = kTheirs;
        no.refusal = proto::BombRefusal::kept;
        run.sync.Receive(no);
        run.Tick({BombAt(0x9000, "Bomb_Blink")});
        CHECK(run.sync.MouthBombs().empty());
    }
}

TEST_CASE("weak point: a bomb is not asked for before its flight was seen, one lying still is") {
    BombRun run;
    run.sync.SetBombShare(true);
    run.Tick();
    TheirBomb(run);
    run.sync.SetMouth(CoopWeakPoint::Mouth{{10.0f, 0.0f, -4.0f}, {0.0f, 0.0f, 1.0f}});
    run.Tick({BombAt(0x9000, "Bomb_Blink")});
    CHECK(Of<proto::BombTake>(run.send).empty());
    std::size_t takes = 0;
    for (int i = 0; i < 16; ++i) {
        run.Tick({BombAt(0x9000, "Bomb_Blink")});
        takes += Of<proto::BombTake>(run.send).size();
    }
    CHECK(takes == 1);
}

// design-boss-weak-points-0153 phase 1.
TEST_CASE("weak point: our inhaling boss takes another player's bomb once, it is ours, in nobody's hands, one explosion") {
    const CoopWeakPoint::Mouth mouth{{10.0f, 0.0f, -4.0f}, {0.0f, 0.0f, 1.0f}};
    BombRun run;
    run.sync.SetLink(proto::Vec3{40.0f, 0.0f, 2.0f});  // our Link is nowhere near
    run.sync.SetBombShare(true);
    run.Tick();
    const std::uint64_t key = TheirBomb(run);
    run.now += 500 * kMs;  // its flight was seen
    CHECK(Of<proto::BombTake>(run.send).empty());  // he does not inhale
    run.sync.SetMouth(mouth);
    run.Tick({BombAt(0x9000, "Bomb_Blink")});
    REQUIRE(Of<proto::BombTake>(run.send).size() == 1);
    REQUIRE(run.CopyOf(key) != nullptr);
    CHECK(run.CopyOf(key)->place);  // it flies on until it is ours
    run.Tick({BombAt(0x9000, "Bomb_Blink")});
    CHECK(Of<proto::BombTake>(run.send).empty());  // once
    const std::uint64_t handed_at = run.now;
    run.sync.Receive(Wire(HandedTo(handed_at, 2.0f), 1));
    for (int i = 0; i < 12 && run.sync.Mine() == 0; ++i) {
        run.Tick({BombAt(0x9000, "Bomb_Blink")});
    }
    CHECK(run.sync.Mine() == 1);
    CHECK(run.CopyOf(key)->act == Act::release);
    CHECK_FALSE(run.CopyOf(key)->launch);  // it lay still
    const auto samples = Of<proto::ObjectSample>(run.send);
    REQUIRE(samples.size() == 1);
    REQUIRE(samples[0].state.state);
    CHECK((*samples[0].state.state & proto::object_state::held) == 0);
    // Eaten: it leaves the list, one remove, exploded.
    run.live.erase(key);
    std::size_t removes = 0;
    for (int i = 0; i < 6; ++i) {
        run.Tick();
        for (const auto& r : Of<proto::ObjectRemove>(run.send)) {
            ++removes;
            CHECK(r.reason == proto::RemoveReason::exploded);
        }
    }
    CHECK(removes == 1);
    CoopBombShare::TheOwnBombs().Clear();
}

TEST_CASE("weak point: no take from behind him, of a held bomb, with the share off, or twice after a refusal") {
    const CoopWeakPoint::Mouth mouth{{10.0f, 0.0f, -4.0f}, {0.0f, 0.0f, 1.0f}};
    {
        BombRun run;
        run.sync.SetBombShare(true);
        run.Tick();
        TheirBomb(run);
        run.now += 500 * kMs;  // its flight was seen
        run.sync.SetMouth(CoopWeakPoint::Mouth{mouth.at, {0.0f, 0.0f, -1.0f}});
        run.Tick({BombAt(0x9000, "Bomb_Blink")});
        CHECK(Of<proto::BombTake>(run.send).empty());
    }
    {
        BombRun run;  // (share off)
        run.Tick();
        TheirBomb(run);
        run.now += 500 * kMs;  // its flight was seen
        run.sync.SetMouth(mouth);
        run.Tick({BombAt(0x9000, "Bomb_Blink")});
        CHECK(run.send.empty());
    }
    {
        BombRun run;
        run.sync.SetBombShare(true);
        run.Tick();
        const std::uint64_t key = TheirBomb(run);
        run.now += 500 * kMs;  // its flight was seen
        run.sync.SetMouth(mouth);
        run.Tick({BombAt(0x9000, "Bomb_Blink")});
        REQUIRE(Of<proto::BombTake>(run.send).size() == 1);
        proto::BombAnswer no;
        no.id = kTheirs;
        no.refusal = proto::BombRefusal::kept;
        run.sync.Receive(no);
        run.Tick({BombAt(0x9000, "Bomb_Blink")});
        REQUIRE(run.CopyOf(key) != nullptr);
        CHECK(run.CopyOf(key)->place);  // back at its thrower's place
        run.Tick({BombAt(0x9000, "Bomb_Blink")});
        CHECK(Of<proto::BombTake>(run.send).empty());
    }
    {
        // Pulled out and still in its thrower's hands: theirs.
        BombRun run;
        run.sync.SetBombShare(true);
        run.Tick();
        const std::uint64_t key = TheirBomb(run);
        run.now += 500 * kMs;  // its flight was seen
        proto::ObjectSample held;
        held.id = kTheirs;
        held.state.time = {run.now, 1};
        held.state.position = proto::Vec3{10.0f, 1.0f, 2.0f};
        held.state.state = proto::object_state::held;
        run.sync.Receive(Wire(held, 1));
        run.live.erase(key);
        run.sync.SetMouth(mouth);
        run.Tick();
        for (const Copy& c : run.copies) run.live[c.key] = 0x9100;
        run.Tick({BombAt(0x9100, "Bomb_Blink")});
        CHECK(Of<proto::BombTake>(run.send).empty());
    }
}

TEST_CASE("weak point: a copy that went off here before its owner's remove came is not asked for") {
    BombRun run;
    run.sync.SetBombShare(true);
    run.Tick();
    const std::uint64_t key = TheirBomb(run);
    run.now += 500 * kMs;  // its flight was seen
    run.live.erase(key);  // it went by itself: its place is still in front of him
    run.sync.SetMouth(CoopWeakPoint::Mouth{{10.0f, 0.0f, -4.0f}, {0.0f, 0.0f, 1.0f}});
    run.Tick();
    run.Tick();
    CHECK(Of<proto::BombTake>(run.send).empty());
}

TEST_CASE("weak point: our Link lifts a bomb our boss had asked for: it is held") {
    BombRun run;
    run.sync.SetBombShare(true);
    run.Tick();
    TheirBomb(run);
    run.now += 500 * kMs;  // its flight was seen
    run.sync.SetMouth(CoopWeakPoint::Mouth{{10.0f, 0.0f, -4.0f}, {0.0f, 0.0f, 1.0f}});
    run.Tick({BombAt(0x9000, "Bomb_Blink")});
    REQUIRE(Of<proto::BombTake>(run.send).size() == 1);
    run.Tick({BombAt(0x9000, "Lifted")});
    CHECK(Of<proto::BombTake>(run.send).empty());  // asked once
    run.sync.Receive(Wire(HandedTo(run.now, 2.0f), 1));
    run.Tick({BombAt(0x9000, "Lifted")});
    CHECK(run.sync.Mine() == 1);
    const auto samples = Of<proto::ObjectSample>(run.send);
    REQUIRE(samples.size() == 1);
    REQUIRE(samples[0].state.state);
    CHECK((*samples[0].state.state & proto::object_state::held) != 0);
    CoopBombShare::TheOwnBombs().Clear();
}

TEST_CASE("weak point: a taken bomb that went off at its thrower's first is blown here at once, as without the take") {
    BombRun run;
    run.sync.SetBombShare(true);
    run.Tick();
    const std::uint64_t key = TheirBomb(run);
    run.now += 500 * kMs;  // its flight was seen
    run.sync.SetMouth(CoopWeakPoint::Mouth{{10.0f, 0.0f, -4.0f}, {0.0f, 0.0f, 1.0f}});
    run.Tick({BombAt(0x9000, "Bomb_Blink")});
    REQUIRE(Of<proto::BombTake>(run.send).size() == 1);
    proto::ObjectRemove gone;
    gone.id = kTheirs;
    gone.reason = proto::RemoveReason::exploded;
    gone.position = proto::Vec3{10.0f, 1.0f, 2.0f};
    run.sync.Receive(Wire(gone, 1));
    run.Tick({BombAt(0x9000, "Bomb_Blink")});
    REQUIRE(run.CopyOf(key) != nullptr);
    CHECK(run.CopyOf(key)->act == Act::explode);
    CHECK(run.CopyOf(key)->place);
}

TEST_CASE("bomb share: off (the default), a lifted copy asks for nothing and hand-overs are left alone") {
    BombRun run;
    run.Tick();
    CHECK(run.send.empty());  // no BOMB_SHARE
    const std::uint64_t key = TheirBomb(run);
    run.Tick({BombAt(0x9000, "Lifted")});
    CHECK(run.send.empty());
    REQUIRE(run.CopyOf(key) != nullptr);
    CHECK(run.CopyOf(key)->place);
    run.sync.Receive(Wire(HandedTo(run.now, 2.0f), 1));
    run.Tick({BombAt(0x9000, "Lifted")});
    CHECK(run.sync.Mine() == 0);
    CHECK(run.sync.Copies() == 1);
    CHECK(run.send.empty());
    CHECK(run.sync.BombNotes().empty());
    CHECK_FALSE(CoopBombShare::TheOwnBombs().Has(kTheirs));
}

TEST_CASE("bomb share: a lifted copy is asked for once, made ours by the hand-over and blown once on its fuse") {
    BombRun run;
    run.sync.SetBombShare(true);
    run.Tick();
    CHECK(Of<proto::BombShare>(run.send).size() == 1);  // step 9
    const std::uint64_t key = TheirBomb(run);

    // Its owner's animation is played on it, and it is placed: no ask.
    CHECK(Of<proto::BombTake>(run.send).empty());
    // Row 308: but the director leaves it to our lift while its slot 0 plays Lifted.
    REQUIRE(run.CopyOf(key) != nullptr);
    CHECK(run.CopyOf(key)->place);
    CHECK(run.CopyOf(key)->yields_to_lift);
    // Our Link lifts it (step 2): one BOMB_TAKE, and the copy is no longer
    // placed or animated over the lift.
    run.Tick({BombAt(0x9000, "Lifted")});
    auto takes = Of<proto::BombTake>(run.send);
    REQUIRE(takes.size() == 1);
    CHECK(takes[0].id == kTheirs);
    CHECK(takes[0].epoch == 0);
    REQUIRE(run.CopyOf(key) != nullptr);
    CHECK_FALSE(run.CopyOf(key)->place);
    CHECK_FALSE(run.CopyOf(key)->setter);
    CHECK_FALSE(run.CopyOf(key)->animation);
    CHECK_FALSE(run.CopyOf(key)->yields_to_lift);  // taking: placing is off already
    run.Tick({BombAt(0x9000, "Lifted")});
    CHECK(Of<proto::BombTake>(run.send).empty());  // once per lift

    // Step 3: the server's yes, 2 s of fuse left at the state's time.
    const std::uint64_t handed_at = run.now;
    run.sync.Receive(Wire(HandedTo(handed_at, 2.0f), 1));
    run.Tick({BombAt(0x9000, "Lifted")});
    CHECK(run.sync.Mine() == 1);
    CHECK(run.sync.Copies() == 0);
    CHECK(CoopBombShare::TheOwnBombs().Has(kTheirs));
    REQUIRE(run.CopyOf(key) != nullptr);
    CHECK(run.CopyOf(key)->act == Act::release);  // forgotten, not deleted
    // Step 4: sampled as ours at the new epoch, with the fuse handed over.
    auto samples = Of<proto::ObjectSample>(run.send);
    REQUIRE(samples.size() == 1);
    CHECK(samples[0].id == kTheirs);
    CHECK(samples[0].epoch == 1);
    REQUIRE(samples[0].state.fuse);
    CHECK(*samples[0].state.fuse == doctest::Approx(2.0f - 0.033f).epsilon(0.01));
    CHECK(Of<proto::ObjectSpawn>(run.send).empty());  // not a new bomb of ours
    // Released while the director still lists it; then no more.
    run.Tick({BombAt(0x9000, "Lifted")});
    CHECK(run.CopyOf(key) != nullptr);
    run.live.erase(key);
    run.Tick({BombAt(0x9000, "Lifted")});
    CHECK(run.CopyOf(key) == nullptr);
    CHECK(run.sync.BlowOwn().empty());

    // Step 5: the fuse runs out: blown once, through the director.
    while (run.now < handed_at + 2'000'000) {
        run.Tick({BombAt(0x9000, "Bomb_Blink")});
    }
    REQUIRE(run.sync.BlowOwn().size() == 1);
    CHECK(run.sync.BlowOwn()[0].address == 0x9000);
    CHECK(run.sync.BlowOwn()[0].vtable == 0xB0B);
    run.Tick({BombAt(0x9000, "Explode")});
    CHECK(run.sync.BlowOwn().empty());
    // Step 7: gone: one remove, exploded, at our epoch; no longer ours.
    run.Tick();
    run.Tick();
    auto removes = Of<proto::ObjectRemove>(run.send);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].reason == proto::RemoveReason::exploded);
    CHECK(removes[0].epoch == 1);
    CHECK(run.sync.Mine() == 0);
    CHECK_FALSE(CoopBombShare::TheOwnBombs().Has(kTheirs));
    // Our own bombs' fuse clock did not learn from it.
    CHECK_FALSE(run.sync.Fuse().Fuse());
}

// fix-extra-bomb-at-throw-0152: P`from`'s bomb `id` at x, moving at `speed` m/s; a spawn or a later sample of it.
proto::ObjectState FlyingState(const BombRun& run, float x, float speed, bool held, std::uint32_t sequence) {
    proto::ObjectState state;
    state.time = {run.now, sequence};
    state.position = proto::Vec3{x, 1.0f, 2.0f};
    state.velocity = proto::Vec3{speed, 0.0f, 0.0f};
    state.fuse = 5.0f;
    state.state = held ? proto::object_state::held : std::uint8_t{0};
    return state;
}

void FlyingSpawn(BombRun& run, float x, float speed, bool held, std::string actor = "Item_Bomb", std::uint8_t from = 1) {
    proto::ObjectSpawn spawn;
    spawn.id = {proto::ObjectKind::made, from, 77};
    spawn.actor = std::move(actor);
    spawn.flags = proto::object_spawn::projectile;
    spawn.state = FlyingState(run, x, speed, held, 0);
    run.sync.Receive(Wire(spawn, from));
}

void FlyingSample(BombRun& run, float x, float speed, bool held, std::uint32_t sequence, std::uint8_t from = 1) {
    proto::ObjectSample sample;
    sample.id = {proto::ObjectKind::made, from, 77};
    sample.state = FlyingState(run, x, speed, held, sequence);
    run.sync.Receive(Wire(sample, from));
}

TEST_CASE("spawn: a thrown bomb's copy made behind its owner's newest place is never sent as ours") {
    for (const char* actor : {"Item_Bomb", "Item_Bombchu"}) {
        CAPTURE(actor);
        BombRun run;
        run.Tick();
        FlyingSpawn(run, 10.0f, 30.0f, false, actor);
        run.Tick();
        REQUIRE(run.copies.size() == 1);
        const std::uint64_t key = run.copies[0].key;
        const float asked = run.copies[0].position[0];
        for (std::uint32_t i = 1; i <= 5; ++i) {
            FlyingSample(run, 10.0f + 1.0f * float(i), 30.0f, false, i);
            run.Tick();
        }
        // On the game's list where it was asked for, 5 m behind the newest place; the director has not said so yet.
        run.Tick({Made(0x9000, asked, actor)});
        CHECK(Of<proto::ObjectSpawn>(run.send).empty());
        CHECK(run.sync.Mine() == 0);
        run.live[key] = 0x9000;
        run.Tick({Made(0x9000, asked + 1.0f, actor)});
        CHECK(Of<proto::ObjectSpawn>(run.send).empty());
        CHECK(run.sync.Mine() == 0);
        CHECK(run.sync.Copies() == 1);
    }
}

TEST_CASE("spawn: thrown at once after the pull, the held copy still in the making is not ours either") {
    BombRun run;
    run.Tick();
    FlyingSpawn(run, 10.0f, 0.0f, true);
    run.Tick();
    REQUIRE(run.copies.size() == 1);
    const std::uint64_t held = run.copies[0].key;
    const float hands = run.copies[0].position[0];
    for (std::uint32_t i = 1; i <= 5; ++i) {
        FlyingSample(run, 10.0f + 1.0f * float(i), 30.0f, false, i);
        run.Tick();
    }
    REQUIRE(run.copies.size() == 1);
    const std::uint64_t thrown = run.copies[0].key;
    const float at = run.copies[0].position[0];
    REQUIRE(thrown != held);
    // Both come on the list before the director's word: the one asked for in the hands, and the thrown one.
    run.Tick({Made(0x9000, hands), Made(0xA000, at)});
    CHECK(Of<proto::ObjectSpawn>(run.send).empty());
    run.live[held] = 0x9000;
    run.live[thrown] = 0xA000;
    run.Tick({Made(0x9000, hands), Made(0xA000, at)});
    CHECK(Of<proto::ObjectSpawn>(run.send).empty());
    run.live.erase(held);
    run.Tick({Made(0x9000, hands), Made(0xA000, at)});  // deleted by the director, still on the list a walk
    CHECK(Of<proto::ObjectSpawn>(run.send).empty());
    CHECK(run.sync.Mine() == 0);
}

TEST_CASE("spawn: a copy whose owner's bomb went before it was made is not ours when it comes") {
    BombRun run;
    run.Tick();
    FlyingSpawn(run, 10.0f, 0.0f, false);
    run.Tick();
    REQUIRE(run.copies.size() == 1);
    proto::ObjectRemove gone;
    gone.id = kTheirs;
    gone.reason = proto::RemoveReason::gone;
    gone.position = proto::Vec3{10.0f, 1.0f, 2.0f};
    run.sync.Receive(Wire(gone, 1));
    for (int i = 0; i < 70; ++i) {  // past the 2 s its Remote is kept
        run.Tick();
    }
    REQUIRE(run.sync.Copies() == 0);
    run.Tick({Made(0x9000, 10.0f)});
    CHECK(Of<proto::ObjectSpawn>(run.send).empty());
}

TEST_CASE("spawn: our own bomb taken for a copy in the making is ours once the director names the copy's actor") {
    BombRun run;
    run.Tick();
    FlyingSpawn(run, 10.0f, 0.0f, false);
    run.Tick();
    REQUIRE(run.copies.size() == 1);
    const std::uint64_t key = run.copies[0].key;
    run.Tick({Made(0xB000, 10.5f)});  // ours, right beside it
    CHECK(Of<proto::ObjectSpawn>(run.send).empty());
    run.live[key] = 0x9000;
    run.Tick({Made(0xB000, 10.5f), Made(0x9000, 10.0f)});
    CHECK(Of<proto::ObjectSpawn>(run.send).size() == 1);
    CHECK(run.sync.Mine() == 1);
}

TEST_CASE("spawn: another player's arrow copy made and gone here takes no arrow of ours for itself") {
    BombRun run;
    run.Tick();
    FlyingSpawn(run, 10.0f, 0.0f, false, "NormalArrow");
    run.Tick();
    REQUIRE(run.copies.size() == 1);
    run.live[run.copies[0].key] = 0x9000;
    run.Tick({Made(0x9000, 10.0f, "NormalArrow")});
    run.live.clear();  // it hit something here, its owner's word is still on the way
    run.Tick();
    run.Tick();
    REQUIRE(run.sync.Copies() == 1);
    run.Tick({Made(0xB000, 10.5f, "NormalArrow")});
    CHECK(Of<proto::ObjectSpawn>(run.send).size() == 1);
    CHECK(run.sync.Mine() == 1);
}

TEST_CASE("bomb share: our own bomb in our hands, taken for a copy in the making, asks for nobody's bomb") {
    BombRun run;
    run.sync.SetBombShare(true);
    run.Tick();
    FlyingSpawn(run, 10.0f, 0.0f, false);
    run.Tick();
    REQUIRE(run.copies.size() == 1);
    const std::uint64_t key = run.copies[0].key;
    run.Tick({BombAt(0xB000, "Lifted")});
    run.Tick({BombAt(0xB000, "Lifted")});
    CHECK(Of<proto::BombTake>(run.send).empty());
    run.live[key] = 0x9000;
    run.Tick({BombAt(0xB000, "Lifted"), Made(0x9000, 10.0f)});
    CHECK(Of<proto::BombTake>(run.send).empty());
    CHECK(Of<proto::ObjectSpawn>(run.send).size() == 1);
    CHECK(run.sync.Mine() == 1);
}

TEST_CASE("spawn: our own bomb taken for a copy in the making and gone, the copy is still not ours when it comes") {
    BombRun run;
    run.Tick();
    FlyingSpawn(run, 10.0f, 0.0f, false);
    run.Tick();
    REQUIRE(run.copies.size() == 1);
    run.Tick({Made(0xB000, 10.5f)});
    run.Tick();
    run.Tick();
    run.Tick({Made(0x9000, 10.0f)});
    CHECK(Of<proto::ObjectSpawn>(run.send).empty());
    CHECK(run.sync.Mine() == 0);
}

TEST_CASE("spawn: two players' thrown bombs in the making at once, neither is ours") {
    BombRun run;
    run.self = 3;
    run.Tick();
    FlyingSpawn(run, 10.0f, 30.0f, false, "Item_Bomb", 1);
    FlyingSpawn(run, 11.0f, 30.0f, false, "Item_Bomb", 2);
    run.Tick();
    REQUIRE(run.copies.size() == 2);
    const Copy one = run.copies[0], two = run.copies[1];
    for (std::uint32_t i = 1; i <= 5; ++i) {
        FlyingSample(run, 10.0f + 1.0f * float(i), 30.0f, false, i, 1);
        FlyingSample(run, 11.0f + 1.0f * float(i), 30.0f, false, i, 2);
        run.Tick();
    }
    const std::vector<Seen> both{Made(0xA000, two.position[0]), Made(0x9000, one.position[0])};
    run.Tick(both);
    CHECK(Of<proto::ObjectSpawn>(run.send).empty());
    run.live[one.key] = 0x9000;  // one is named first
    run.Tick(both);
    CHECK(Of<proto::ObjectSpawn>(run.send).empty());
    run.live[two.key] = 0xA000;
    run.Tick(both);
    CHECK(Of<proto::ObjectSpawn>(run.send).empty());
    CHECK(run.sync.Mine() == 0);
}

TEST_CASE("bomb share: a refused or unanswered lift gives the copy back, and is not asked again until let go") {
    BombRun run;
    run.sync.SetBombShare(true);
    run.Tick();
    const std::uint64_t key = TheirBomb(run);
    run.Tick({BombAt(0x9000, "Lifted")});
    REQUIRE(Of<proto::BombTake>(run.send).size() == 1);

    proto::BombAnswer no;
    no.id = kTheirs;
    no.epoch = 0;
    no.refusal = proto::BombRefusal::busy;
    run.sync.Receive(Wire(no, 0));
    run.Tick({BombAt(0x9000, "Lifted")});
    REQUIRE(run.CopyOf(key) != nullptr);
    CHECK(run.CopyOf(key)->place);  // back to the owner's place
    CHECK(Of<proto::BombTake>(run.send).empty());
    run.Tick({BombAt(0x9000, "Lifted")});
    CHECK(Of<proto::BombTake>(run.send).empty());
    // Let go, lifted again: a new ask.
    run.Tick({BombAt(0x9000, "Bomb_Blink")});
    run.Tick({BombAt(0x9000, "Lifted")});
    REQUIRE(Of<proto::BombTake>(run.send).size() == 1);

    // No answer within kAnswerWaitUs: dropped, given back.
    const std::uint64_t asked = run.now;
    while (run.now < asked + CoopBombShare::kAnswerWaitUs) {
        run.Tick({BombAt(0x9000, "Lifted")});
    }
    REQUIRE(run.CopyOf(key) != nullptr);
    CHECK(run.CopyOf(key)->place);
    CHECK(run.sync.Mine() == 0);
    // A late yes from the server still makes it ours (the server decides).
    run.sync.Receive(Wire(HandedTo(run.now, 1.0f), 1));
    run.Tick({BombAt(0x9000, "Lifted")});
    CHECK(run.sync.Mine() == 1);
    CoopBombShare::TheOwnBombs().Clear();
}

TEST_CASE("bomb share: our bomb is handed over unless held, then deleted here and shown as the new owner's copy") {
    BombRun run;
    run.self = 1;
    run.sync.SetBombShare(true);
    run.sync.SetLink(proto::Vec3{0.0f, 0.0f, 0.0f});
    run.Tick();
    // Held over our Link's head.
    Seen held = Bomb(0x7000, {0.2f, 1.3f, 0.0f}, "Lifted");
    held.vtable = 0xB0B;
    run.Tick({held});
    auto spawns = Of<proto::ObjectSpawn>(run.send);
    REQUIRE(spawns.size() == 1);
    const proto::ObjectId ours = spawns[0].id;
    CHECK(CoopBombShare::TheOwnBombs().Has(ours));
    run.Tick({held});
    REQUIRE(run.sync.HeldMine() == 1);
    run.sync.Receive(Wire(proto::HandoverAsk{ours, 0, 2}, 0));
    run.Tick({held});
    CHECK(Of<proto::HandoverState>(run.send).empty());  // kept: the server answers "kept"
    REQUIRE(run.sync.BombNotes().size() == 1);

    // Put down, away from Link.
    run.sync.SetLink(proto::Vec3{5.0f, 0.0f, 0.0f});
    Seen down = Bomb(0x7000, {0.2f, 0.0f, 0.0f}, "Bomb_Blink");
    down.vtable = 0xB0B;
    for (int i = 0; i < 4; ++i) {
        run.Tick({down});
    }
    REQUIRE(run.sync.HeldMine() == 0);
    run.sync.Receive(Wire(proto::HandoverAsk{ours, 0, 2}, 0));
    run.Tick({down});
    auto answers = Of<proto::HandoverState>(run.send);
    REQUIRE(answers.size() == 1);
    CHECK(answers[0].id == ours);
    CHECK(answers[0].epoch == 0);
    REQUIRE(answers[0].state.position);
    CHECK((*answers[0].state.position)[0] == doctest::Approx(0.2f));

    // Step 6: P2 has it now.
    proto::ObjectOwner owner;
    owner.id = ours;
    owner.owner = 2;
    owner.epoch = 1;
    run.sync.Receive(Wire(owner, 0));
    run.Tick({down});
    REQUIRE(run.sync.Doom().size() == 1);
    CHECK(run.sync.Doom()[0].address == 0x7000);
    CHECK(run.sync.Doom()[0].vtable == 0xB0B);
    CHECK(run.sync.Mine() == 0);
    CHECK(Of<proto::ObjectRemove>(run.send).empty());  // no explosion sent: the new owner's word counts
    CHECK_FALSE(CoopBombShare::TheOwnBombs().Has(ours));
    // Next walk: the copy for P2's bomb, held (P2 lifted it); our dying
    // actor is not taken for a new bomb of ours.
    run.Tick({down});
    CHECK(Of<proto::ObjectSpawn>(run.send).empty());
    REQUIRE(run.copies.size() == 1);
    CHECK(run.copies[0].actor == "Item_Bomb");
    CHECK(run.copies[0].held);
    CHECK(run.sync.Copies() == 1);
}

TEST_CASE("bomb share: a taken unlit bomb gone as the pouch rose by one is a stash, otherwise not") {
    for (const bool rose : {true, false}) {
        CAPTURE(rose);
        BombRun run;
        run.sync.SetBombShare(true);
        run.Tick();
        TheirBomb(run, std::nullopt);
        run.Tick({BombAt(0x9000, "Lifted")});
        run.sync.Receive(Wire(HandedTo(run.now, std::nullopt), 1));
        run.Tick({BombAt(0x9000, "Lifted")});
        REQUIRE(run.sync.Mine() == 1);
        run.sync.SetPouch(10, run.now);
        run.Tick({BombAt(0x9000, "Lifted")});
        run.sync.SetPouch(rose ? 11 : 10, run.now + 33 * kMs);
        run.Tick();
        run.Tick();
        auto removes = Of<proto::ObjectRemove>(run.send);
        REQUIRE(removes.size() == 1);
        CHECK(removes[0].epoch == 1);
        if (rose) {
            CHECK(removes[0].reason == proto::RemoveReason::picked_up);
        } else {
            CHECK(removes[0].reason != proto::RemoveReason::picked_up);
        }
        CHECK(run.sync.BlowOwn().empty());
    }
}

TEST_CASE("bomb share: a lit taken bomb put away before its fuse ran out is a stash (row 308)") {
    // Every copy carries the owner's fuse once its game has seen one bomb go
    // off: the put-away of such a bomb is the owner's +1 want, never a blast.
    BombRun run;
    run.sync.SetBombShare(true);
    run.Tick();
    TheirBomb(run);
    run.Tick({BombAt(0x9000, "Lifted")});
    run.sync.Receive(Wire(HandedTo(run.now, 2.5f), 1));
    run.Tick({BombAt(0x9000, "Lifted")});
    REQUIRE(run.sync.Mine() == 1);
    run.sync.SetPouch(10, run.now);
    run.sync.SetPouch(11, run.now + 10 * kMs);
    run.Tick();
    run.Tick();
    auto removes = Of<proto::ObjectRemove>(run.send);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].reason == proto::RemoveReason::picked_up);
    CHECK(run.sync.BlowOwn().empty());
}

TEST_CASE("bomb share: bomb-putaway-0131: our Lifter holding the copy is the take, and its put-away a stash") {
    // owner-final3: B lifted, carried and put away P1's bomb while the copy's slot 0 never said Lifted (it played
    // the owner's Bomb_Blink): no BOMB_TAKE, so it stayed P1's and blew on P1's fuse on both games.
    BombRun run;
    run.sync.SetBombShare(true);
    run.Tick();
    const std::uint64_t key = TheirBomb(run);
    // Before the fix's input: the animation alone, Bomb_Blink, asks for nothing (the bug's path).
    run.Tick({BombAt(0x9000, "Bomb_Blink")});
    CHECK(Of<proto::BombTake>(run.send).empty());
    // The game's own word: our Link's Lifter holds this copy (Director::LiftedByUs), our Link's place not even
    // read: one BOMB_TAKE, and the copy is left to the game's lift.
    run.sync.SetLink(std::nullopt);
    run.sync.SetLiftedByUs({key});
    run.Tick({BombAt(0x9000, "Bomb_Blink")});
    auto takes = Of<proto::BombTake>(run.send);
    REQUIRE(takes.size() == 1);
    CHECK(takes[0].id == kTheirs);
    REQUIRE(run.CopyOf(key) != nullptr);
    CHECK_FALSE(run.CopyOf(key)->place);
    CHECK_FALSE(run.CopyOf(key)->animation);
    run.Tick({BombAt(0x9000, "Bomb_Blink")});
    CHECK(Of<proto::BombTake>(run.send).empty());  // once per lift
    // The hand-over (2.5 s left), then the game's put-away: gone, the pouch up by one: picked up, never blown.
    run.sync.Receive(Wire(HandedTo(run.now, 2.5f), 1));
    run.Tick({BombAt(0x9000, "Bomb_Blink")});
    REQUIRE(run.sync.Mine() == 1);
    CHECK(run.sync.Copies() == 0);
    run.sync.SetLiftedByUs({});
    run.sync.SetPouch(10, run.now);
    run.sync.SetPouch(11, run.now + 10 * kMs);
    run.Tick();
    run.Tick();
    auto removes = Of<proto::ObjectRemove>(run.send);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].reason == proto::RemoveReason::picked_up);
    CHECK(removes[0].epoch == 1);
    CHECK(run.sync.BlowOwn().empty());
}

TEST_CASE("bomb share: bomb-putaway-0131: a copy its owner holds is never our take, Lifter or not") {
    BombRun run;
    run.sync.SetBombShare(true);
    run.Tick();
    proto::ObjectSpawn spawn;
    spawn.id = kTheirs;
    spawn.actor = "Item_Bomb";
    spawn.flags = proto::object_spawn::projectile;
    spawn.state.time = {run.now, 0};
    spawn.state.position = proto::Vec3{10.0f, 1.0f, 2.0f};
    spawn.state.fuse = 3.0f;
    spawn.state.state = proto::object_state::held;
    run.sync.Receive(Wire(spawn, 1));
    run.Tick();
    REQUIRE(run.copies.size() == 1);
    const std::uint64_t key = run.copies[0].key;
    run.live[key] = 0x9000;
    run.sync.SetLiftedByUs({key});
    run.Tick({BombAt(0x9000, "Lifted")});
    run.Tick({BombAt(0x9000, "Lifted")});
    CHECK(Of<proto::BombTake>(run.send).empty());
}

TEST_CASE("bomb share: a taken bomb whose fuse ran out went off, even with the pouch up") {
    BombRun run;
    run.sync.SetBombShare(true);
    run.Tick();
    TheirBomb(run);
    run.Tick({BombAt(0x9000, "Lifted")});
    run.sync.Receive(Wire(HandedTo(run.now, 0.1f), 1));
    run.Tick({BombAt(0x9000, "Lifted")});
    REQUIRE(run.sync.Mine() == 1);
    const std::uint64_t until = run.now + 500 * kMs;
    while (run.now < until && run.sync.BlowOwn().empty()) {
        run.Tick({BombAt(0x9000, "Lifted")});
    }
    REQUIRE_FALSE(run.sync.BlowOwn().empty());  // fuse out: blown here (the list holds one tick's)
    run.sync.SetPouch(10, run.now);
    run.sync.SetPouch(11, run.now + 10 * kMs);
    run.Tick();
    run.Tick();
    auto removes = Of<proto::ObjectRemove>(run.send);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].reason == proto::RemoveReason::exploded);
}

TEST_CASE("bomb share: a bomb handed on when its owner left is adopted, as the game's own bomb first if held") {
    BombRun run;
    run.sync.SetBombShare(true);
    run.Tick();
    proto::ObjectSpawn spawn;
    spawn.id = kTheirs;
    spawn.actor = "Item_Bomb";
    spawn.state.time = {run.now, 0};
    spawn.state.position = proto::Vec3{10.0f, 1.0f, 2.0f};
    spawn.state.fuse = 3.0f;
    spawn.state.state = proto::object_state::held;
    run.sync.Receive(Wire(spawn, 1));
    run.Tick();
    REQUIRE(run.copies.size() == 1);
    CHECK(run.copies[0].held);  // the stand-in
    const std::uint64_t stand_in = run.copies[0].key;
    run.live[stand_in] = 0x9100;
    run.Tick();
    run.sync.Receive(Wire(HandedTo(run.now, 2.0f), 1));
    run.Tick();
    CHECK(run.sync.Mine() == 0);  // the stand-in cannot go off
    REQUIRE(run.copies.size() == 1);
    CHECK_FALSE(run.copies[0].held);
    CHECK(run.copies[0].key != stand_in);
    run.live.erase(stand_in);
    run.live[run.copies[0].key] = 0x9000;
    run.Tick({BombAt(0x9000, "Bomb_Blink")});
    CHECK(run.sync.Mine() == 1);
    CHECK(Of<proto::BombTake>(run.send).empty());
    CoopBombShare::TheOwnBombs().Clear();
}

TEST_CASE("bomb share: a Lifted copy away from our Link, or with our Link not read, asks for nothing") {
    BombRun run;
    run.sync.SetBombShare(true);
    run.Tick();
    TheirBomb(run);
    // Our Link's place not read (a load): no take.
    run.sync.SetLink(std::nullopt);
    run.Tick({BombAt(0x9000, "Lifted")});
    CHECK(Of<proto::BombTake>(run.send).empty());
    // Read, but far from the copy: no take.
    run.sync.SetLink(proto::Vec3{40.0f, 0.0f, 2.0f});
    run.Tick({BombAt(0x9000, "Lifted")});
    CHECK(Of<proto::BombTake>(run.send).empty());
    // Beside it: one take.
    run.sync.SetLink(proto::Vec3{10.0f, 0.0f, 2.0f});
    run.Tick({BombAt(0x9000, "Lifted")});
    CHECK(Of<proto::BombTake>(run.send).size() == 1);
}

// Row 332: another player's bomb flower was never seen picked. The fruit is a placed actor (on the list from
// the first walk), so it is ours only from our Link's lift, and goes out as an Item_Bomb.
namespace {
Seen Flower(float x, const char* animation) {
    Seen s = Made(0x8000, x);
    s.flower = true;  // the walk names it Item_Bomb (Obj_BombFlower_A_01)
    s.animation = proto::Animation{animation, 0.0f, 1.0f};
    return s;
}
} // namespace

TEST_CASE("spawn: a bomb flower is shared from our Link's lift until it goes off (row 332)") {
    CHECK(CoopSpawn::IsBombFlower("Obj_BombFlower_A_01"));
    CHECK(CoopSpawn::IsBombFlower("Obj_BombFlower_A_04"));
    CHECK(CoopSpawn::IsBombFlower("Obj_BombFlower_Fruit_For_Break_Obj_DeathMtTrail_BrokenRock_A_01"));
    CHECK_FALSE(CoopSpawn::IsBombFlower("Obj_BombFlower_Grass_For_Break_Obj_DeathMtTrail_BrokenRock_A_01"));
    CHECK_FALSE(CoopSpawn::IsBombFlower("BombFlowerChainExplosionManager"));
    CHECK(CoopSpawn::FlowerEnd("Explode") == proto::RemoveReason::exploded);
    CHECK(CoopSpawn::FlowerEnd("Regrow") == proto::RemoveReason::exploded);
    CHECK_FALSE(CoopSpawn::FlowerEnd("Thrown").has_value());
    CHECK_FALSE(CoopSpawn::FlowerEnd("Bomb_Blink").has_value());

    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.SetLink(proto::Vec3{0.0f, 0.0f, 2.0f});

    // On its plant: nobody's.
    sync.Tick(kScene, 1, now, {Flower(0.0f, "Wait")}, none, send, copies);
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Flower(0.0f, "Wait")}, none, send, copies);
    CHECK(send.empty());
    // Lifted, but far from our Link (another Link's in this game: a puppet never lifts): not ours.
    sync.SetLink(proto::Vec3{20.0f, 0.0f, 2.0f});
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Flower(0.0f, "Lifted")}, none, send, copies);
    CHECK(send.empty());
    // Our Link lifts it: one spawn of an Item_Bomb, held.
    sync.SetLink(proto::Vec3{0.0f, 0.0f, 2.0f});
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Flower(0.0f, "Lifted")}, none, send, copies);
    auto spawns = Of<proto::ObjectSpawn>(send);
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].actor == "Item_Bomb");
    CHECK(spawns[0].id.maker == 1);
    CHECK(spawns[0].state.state == proto::object_state::held);
    const proto::ObjectId id = spawns[0].id;
    // Thrown: sampled as it flies.
    send.clear();
    now += 40 * kMs;
    sync.Tick(kScene, 1, now, {Flower(1.0f, "Thrown")}, none, send, copies);
    auto samples = Of<proto::ObjectSample>(send);
    REQUIRE(samples.size() == 1);
    CHECK(samples[0].id == id);
    CHECK(Of<proto::ObjectSpawn>(send).empty());
    // It goes off: removed as exploded where it is.
    send.clear();
    now += 40 * kMs;
    sync.Tick(kScene, 1, now, {Flower(3.0f, "Explode")}, none, send, copies);
    auto removes = Of<proto::ObjectRemove>(send);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].id == id);
    CHECK(removes[0].reason == proto::RemoveReason::exploded);
    CHECK(removes[0].position[0] == doctest::Approx(3.0f));
    CHECK(sync.Mine() == 0);
    // Grown back on its plant: nothing more, until the next lift.
    send.clear();
    for (const char* a : {"Explode", "Regrow", "Wait"}) {
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {Flower(0.0f, a)}, none, send, copies);
    }
    CHECK(send.empty());
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Flower(0.0f, "Lifted")}, none, send, copies);
    REQUIRE(Of<proto::ObjectSpawn>(send).size() == 1);
    CHECK(Of<proto::ObjectSpawn>(send)[0].id != id);
}

// Row 343 (owner 11-29): Din's Fire's dome is its own actor (ExpandFireField), not a key of the Link's user.
TEST_CASE("spawn: our Din's Fire dome goes out as our Link's DinFire start, and its end when it goes (row 343)") {
    CHECK(CoopSpawn::CastFieldKey("ExpandFireField") == "DinFire");
    CHECK(CoopSpawn::CastFieldKey("CoopFx_DinFire").empty());  // another player's dome shown here: never sent back
    CHECK(CoopSpawn::CastFieldStandIn("DinFire") == "CoopFx_DinFire");
    CHECK(CoopSpawn::CastFieldStandIn("DinTrigger_00").empty());  // the Link's own keys stay row 310's
    CHECK_FALSE(CoopSpawn::IsShared("ExpandFireField"));  // never a shot copy (the real field burns and hits)
    using CoopLinkSound::EffectOut;
    CoopLinkSound::TakeCaughtEffects();
    CoopSpawn::Sync sync;
    sync.CastFields({Made(0x9000, 0.0f, "ExpandFireField")});
    CHECK(CoopLinkSound::TakeCaughtEffects().empty());  // our Link's place not known: not ours to send
    sync.SetLink(CoopSpawn::Vec3{0.0f, 1.0f, 2.0f});
    sync.CastFields({Made(0x9000, 10.0f, "ExpandFireField")});
    CHECK(CoopLinkSound::TakeCaughtEffects().empty());  // made 10 m from our Link: not our cast
    sync.CastFields({Made(0x9000, 0.0f, "ExpandFireField")});
    CHECK(CoopLinkSound::TakeCaughtEffects() == std::vector<EffectOut>{{"DinFire", false, 0}});
    sync.CastFields({Made(0x9000, 0.5f, "ExpandFireField")});
    CHECK(CoopLinkSound::TakeCaughtEffects().empty());  // the same one: once
    sync.CastFields({});
    CHECK(CoopLinkSound::TakeCaughtEffects() == std::vector<EffectOut>{{"DinFire", true, 0}});
    sync.CastFields({Made(0x9100, 0.0f, "ExpandFireField")});
    CoopLinkSound::TakeCaughtEffects();
    sync.Reset();  // our scene changed: the field went with it
    CHECK(CoopLinkSound::TakeCaughtEffects() == std::vector<EffectOut>{{"DinFire", true, 0}});
}

TEST_CASE("spawn: another player's DinFire is shown as the stand-in at their puppet, its key played once (row 343)") {
    CoopSpawn::TakeFieldCasts();
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    const auto fields = [&copies] {
        std::vector<Copy> out;
        for (const Copy& c : copies) {
            if (c.actor == "CoopFx_DinFire") {
                out.push_back(c);
            }
        }
        return out;
    };
    CoopSpawn::PushFieldCast({3, "DinTrigger_00", false, {1.0f, 2.0f, 3.0f}});  // not a field key: nothing
    CoopSpawn::PushFieldCast({3, "DinFire", false, {4.0f, 5.0f, 6.0f}});
    sync.Tick(kScene, 2, 1'000'000, {}, none, send, copies);
    REQUIRE(fields().size() == 1);
    CHECK(fields()[0].effect == "DinFire");
    CHECK_FALSE(fields()[0].place);  // made where the puppet stood, left there
    CHECK(fields()[0].position == CoopPuppet::Vec3{4.0f, 5.0f, 6.0f});
    CHECK(sync.FieldsShown() == 1);
    copies.clear();
    sync.Tick(kScene, 2, 1'033'000, {}, none, send, copies);
    REQUIRE(fields().size() == 1);  // kept while the caster's dome lives
    CoopSpawn::PushFieldCast({3, "DinFire", true, {}});
    copies.clear();
    sync.Tick(kScene, 2, 1'066'000, {}, none, send, copies);
    CHECK(fields().empty());  // the caster's ended: the director deletes it
    CHECK(send.empty());      // nothing sent for another player's cast
    CoopSpawn::PushFieldCast({4, "DinFire", false, {0.0f, 0.0f, 0.0f}});
    copies.clear();
    sync.Tick(kScene, 2, 2'000'000, {}, none, send, copies);
    REQUIRE(fields().size() == 1);
    copies.clear();
    sync.Tick(kScene, 2, 2'000'000 + CoopSpawn::kFieldLifeUs, {}, none, send, copies);
    CHECK(fields().empty());  // a lost end: gone after kFieldLifeUs
    CHECK(CoopSpawn::StandInsIn("{\"shots\": [{\"actor\": \"CoopFx_DinFire\"}]}") ==
          std::set<std::string>{"CoopFx_DinFire"});
}

TEST_CASE("spawn: row 390: only a bomb's copy is blown on the owner's fuse, a bombchu's never (it has none)") {
    for (const char* actor : {"Item_Bomb", "Item_Bombchu"}) {
        CAPTURE(actor);
        BombRun run;
        run.Tick();
        proto::ObjectSpawn spawn;
        spawn.id = kTheirs;
        spawn.actor = actor;
        spawn.flags = proto::object_spawn::projectile;
        spawn.state.time = {run.now, 0};
        spawn.state.position = proto::Vec3{10.0f, 1.0f, 2.0f};
        spawn.state.velocity = proto::Vec3{0.0f, 0.0f, 0.0f};
        spawn.state.fuse = 0.2f;  // an older peer's bomb fuse on a bombchu
        spawn.state.state = std::uint8_t{0};
        run.sync.Receive(Wire(spawn, 1));
        for (int i = 0; i < 12; ++i) {  // 0.4 s: past the 0.2 s
            run.Tick();
        }
        CHECK((run.sync.BlownOnTime() > 0) == (std::string_view(actor) == "Item_Bomb"));
    }
    // Our own bombchu never carries our bombs' fuse, once one is known.
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    sync.Tick(kScene, 1, now += 33 * kMs, {Bomb(0x5000, {0.0f, 0.0f, 9.0f})}, none, send, copies);
    sync.Tick(kScene, 1, now += 5'000 * kMs, {Bomb(0x5000, {0.0f, 0.0f, 9.0f})}, none, send, copies);
    sync.Tick(kScene, 1, now += 33 * kMs, {}, none, send, copies);
    sync.Tick(kScene, 1, now += 33 * kMs, {}, none, send, copies);  // went off: 5 s learnt
    REQUIRE(sync.Fuse().Fuse());
    send.clear();
    Seen chu = Bomb(0x6000, {0.0f, 0.0f, 0.0f});
    chu.name = "Item_Bombchu";
    sync.Tick(kScene, 1, now += 33 * kMs, {chu, Bomb(0x7000, {0.0f, 0.0f, 5.0f})}, none, send, copies);
    const auto spawns = Of<proto::ObjectSpawn>(send);
    REQUIRE(spawns.size() == 2);
    for (const auto& sp : spawns) {
        CHECK(static_cast<bool>(sp.state.fuse) == (sp.actor == "Item_Bomb"));
    }
}

// design-farore-puppet: Farore's Wind's point (FaroreWindWarpPoint) is a shared actor of the spawn sync.
namespace {
const std::string kPoint = "FaroreWindWarpPoint";

proto::ObjectSpawn PointSpawn(std::uint8_t flags, std::string actor = kPoint) {
    proto::ObjectSpawn spawn;
    spawn.id = {proto::ObjectKind::made, 1, 91};
    spawn.actor = std::move(actor);
    spawn.flags = flags;
    spawn.state.time = {4'990'000, 0};
    spawn.state.position = proto::Vec3{10.0f, 1.0f, 2.0f};
    spawn.state.velocity = proto::Vec3{0.0f, 0.0f, 0.0f};
    return spawn;
}

// The copy a received spawn becomes, one walk later.
Copy CopyOf(const proto::ObjectSpawn& spawn) {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    sync.Tick(kScene, 2, 5'000'000, {}, none, send, copies);
    sync.Receive(Wire(spawn, 1));
    sync.Tick(kScene, 2, 5'033'000, {}, none, send, copies);
    REQUIRE(copies.size() == 1);
    return copies[0];
}

// What our first walk of a scene sends for the actors on it, our Link at `link` (none: not known).
std::vector<proto::ObjectSpawn> FirstWalk(const std::vector<Seen>& seen, std::optional<proto::Vec3> link,
                                          const std::map<std::uint64_t, std::uint64_t>& live = {}) {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    sync.SetLink(link);
    sync.Tick(kScene, 1, 1'000'000, seen, live, send, copies);
    return Of<proto::ObjectSpawn>(send);
}
}  // namespace

TEST_CASE("farore point: shared, own-made, sent with the projectile bit") {
    CHECK(CoopSpawn::IsShared(kPoint));
    CHECK(CoopSpawn::Flies(kPoint));
    CHECK_FALSE(CoopSpawn::Explodes(kPoint));
    CHECK(CoopSpawn::OwnMade(kPoint));
    CHECK_FALSE(CoopSpawn::OwnMade("Item_Bomb"));
    CHECK(CoopSpawn::StandIn(kPoint).empty());
    CHECK(CoopSpawn::HeldStandIn(kPoint).empty());
    CHECK(CoopSpawn::EffectStandIn(kPoint).empty());
    CHECK_FALSE(CoopSpawn::StandInOnly(kPoint));
}

TEST_CASE("farore point: on the first walk it is sent as already there, another shared actor is not") {
    const auto spawns = FirstWalk({Made(0x5000, 0.0f), Made(0x6000, 20.0f, kPoint)}, std::nullopt);
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].actor == kPoint);
    CHECK(spawns[0].flags == (proto::object_spawn::projectile | proto::object_spawn::settled));
    CHECK((*spawns[0].state.position)[0] == doctest::Approx(20.0f));
}

TEST_CASE("farore point: at the first walk beside our Link it is where we came out of a warp") {
    // Made() puts it at (x, 1, 2).
    const auto near = FirstWalk({Made(0x6000, 2.0f, kPoint)}, proto::Vec3{0.0f, 1.0f, 2.0f});
    REQUIRE(near.size() == 1);
    CHECK(near[0].flags == (proto::object_spawn::projectile | proto::object_spawn::arrived));
    const auto far = FirstWalk({Made(0x6000, 5.0f, kPoint)}, proto::Vec3{0.0f, 1.0f, 2.0f});
    REQUIRE(far.size() == 1);
    CHECK(far[0].flags == (proto::object_spawn::projectile | proto::object_spawn::settled));
}

TEST_CASE("farore point: first seen on a later walk it is just set (neither bit)") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    sync.SetLink(proto::Vec3{0.0f, 1.0f, 2.0f});
    sync.Tick(kScene, 1, 1'000'000, {}, none, send, copies);
    sync.Tick(kScene, 1, 1'033'000, {Made(0x6000, 1.0f, kPoint)}, none, send, copies);
    const auto spawns = Of<proto::ObjectSpawn>(send);
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].flags == proto::object_spawn::projectile);
    // Still: sampled every half second, never sent again as new.
    send.clear();
    sync.Tick(kScene, 1, 1'600'000, {Made(0x6000, 1.0f, kPoint)}, none, send, copies);
    CHECK(Of<proto::ObjectSpawn>(send).empty());
    CHECK(Of<proto::ObjectSample>(send).size() == 1);
}

TEST_CASE("farore point: made again by the game after the first walk, away from our Link, it is already there") {
    // fix-farore-point-far-0152: back in by the entrance, the game's WarpMgr makes the point some frames later.
    const auto later = [](std::optional<proto::Vec3> link, float x) {
        CoopSpawn::Sync sync;
        std::vector<proto::Message> send;
        std::vector<Copy> copies;
        const std::map<std::uint64_t, std::uint64_t> none;
        sync.SetLink(link);
        sync.Tick(kScene, 1, 1'000'000, {}, none, send, copies);
        sync.Tick(kScene, 1, 1'033'000, {Made(0x6000, x, kPoint)}, none, send, copies);
        const auto spawns = Of<proto::ObjectSpawn>(send);
        REQUIRE(spawns.size() == 1);
        return spawns[0].flags;
    };
    const proto::Vec3 link{0.0f, 1.0f, 2.0f};
    CHECK(later(link, 150.0f) == (proto::object_spawn::projectile | proto::object_spawn::settled));
    CHECK(later(std::nullopt, 1.0f) == (proto::object_spawn::projectile | proto::object_spawn::settled));
    CHECK(later(link, 5.0f) == proto::object_spawn::projectile);  // just set
}

TEST_CASE("farore point: a copy the director still has after a reset is not taken for ours") {
    const std::map<std::uint64_t, std::uint64_t> live{{7, 0x6000}};
    CHECK(FirstWalk({Made(0x6000, 20.0f, kPoint)}, std::nullopt, live).empty());
    // The same scene again after a reset: the sync's own copy set is empty, the director's word is enough.
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    sync.Tick(kScene, 1, 1'000'000, {}, {}, send, copies);
    sync.Reset();
    sync.Tick(kScene, 1, 1'033'000, {Made(0x6000, 20.0f, kPoint), Made(0x7000, 30.0f, kPoint)}, live, send, copies);
    const auto spawns = Of<proto::ObjectSpawn>(send);
    REQUIRE(spawns.size() == 1);
    CHECK((*spawns[0].state.position)[0] == doctest::Approx(30.0f));
}

TEST_CASE("farore point: the copy plays the set or arrive flash once, none when already there") {
    using namespace proto::object_spawn;
    CHECK(CopyOf(PointSpawn(projectile)).effect == "Farore_WarpMarker_Set");
    CHECK(CopyOf(PointSpawn(projectile | arrived)).effect == "Farore_WarpMarker_Arrive");
    CHECK(CopyOf(PointSpawn(projectile | settled)).effect.empty());
    CHECK(CopyOf(PointSpawn(projectile | settled | arrived)).effect.empty());
    const Copy point = CopyOf(PointSpawn(projectile));
    CHECK(point.actor == kPoint);
    CHECK(point.act == Act::show);
    CHECK(point.sound.empty());
    // The bits on any other shared actor change nothing.
    CHECK(CopyOf(PointSpawn(projectile, "Item_Bomb")).effect.empty());
    CHECK(CopyOf(PointSpawn(projectile | arrived, "Item_Bomb")).effect.empty());
    CHECK(CoopSpawn::OwnMadeEffect("Item_Bomb", 0).empty());
}

TEST_CASE("farore point: the owner's remove deletes the copy") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 5'000'000;
    sync.Tick(kScene, 2, now, {}, none, send, copies);
    const auto spawn = PointSpawn(proto::object_spawn::projectile | proto::object_spawn::settled);
    sync.Receive(Wire(spawn, 1));
    now += 33 * kMs;
    sync.Tick(kScene, 2, now, {}, none, send, copies);
    REQUIRE(copies.size() == 1);
    proto::ObjectRemove remove;
    remove.id = spawn.id;
    remove.reason = proto::RemoveReason::gone;
    remove.position = {10.0f, 1.0f, 2.0f};
    sync.Receive(Wire(remove, 1));
    bool removed = false;
    for (int i = 0; i < 30 && !removed; ++i) {
        copies.clear();
        now += 33 * kMs;
        sync.Tick(kScene, 2, now, {}, none, send, copies);
        removed = copies.empty() || copies[0].act == Act::remove;
    }
    CHECK(removed);
    CHECK(Of<proto::ObjectSpawn>(send).empty());  // never sent back
}

// anim-sync-all P2 (coord reports/design-anim-sync-all.md "Phase 2: shot poses"): our shots the others draw as a
// stand-in are pose sources while they are on the list (newest first); another player's are pose targets of theirs.
TEST_CASE("anim-sync-all P2: our hookshot tips are pose sources while they live, newest first, other shots never") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    CHECK(sync.PoseSources().empty());
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Made(0x7200, 0.0f, "Shootable_Hook"), Made(0x7300, 1.0f, "Item_Bomb")}, none, send,
              copies);
    CHECK(sync.PoseSources() == std::vector<std::uint64_t>{0x7200});
    now += 33 * kMs;
    // A seed, an arrow, a lure and the boomerang are on the list too: stand-in shots, but no pose source (their
    // bones would all be sent though none moves, in the chain's share).
    const std::vector<Seen> others{Made(0x7300, 1.0f, "Item_Bomb"), Made(0x7400, 0.5f, "Weapon_Boomerang"),
                                   Made(0x7500, 3.0f, "Shootable_DekuSeed"), Made(0x7600, 4.0f, "NormalArrow"),
                                   Made(0x7700, 5.0f, "Weapon_Lure"), Made(0x7800, 6.0f, "Weapon_SinkingLure")};
    auto with = others;
    with.push_back(Made(0x7200, 2.0f, "Shootable_Hook"));
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, with, none, send, copies);
    CHECK(sync.PoseSources() == std::vector<std::uint64_t>{0x7200});
    now += 33 * kMs;
    with.push_back(Made(0x7900, 7.0f, "Shootable_HookLong"));
    sync.Tick(kScene, 1, now, with, none, send, copies);
    CHECK(sync.PoseSources() == std::vector<std::uint64_t>{0x7900, 0x7200});  // the newest first (B2)
    // The tips back in the hand (off the list): no source left.
    for (int i = 0; i < 3; ++i) {
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, others, none, send, copies);
    }
    CHECK(sync.PoseSources().empty());
}

TEST_CASE("anim-sync-all P2: another player's hook copy takes that player's poses, other shot copies do not") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    std::map<std::uint64_t, std::uint64_t> live;
    std::uint64_t now = 5'000'000;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    std::uint32_t n = 0;
    for (const char* actor : {"Shootable_HookLong", "Item_Bomb", "Shootable_DekuSeed", "NormalArrow", "Weapon_Lure",
                              "Weapon_SinkingLure", "Weapon_Boomerang"}) {
        proto::ObjectSpawn spawn;
        spawn.id = {proto::ObjectKind::made, 3, ++n};
        spawn.actor = actor;
        spawn.state.time = {4'990'000, 0};
        spawn.state.position = proto::Vec3{10.0f, 1.0f, 2.0f};
        spawn.state.velocity = proto::Vec3{0.0f, 0.0f, 0.0f};
        sync.Receive(Wire(spawn, 3));
    }
    now += 33 * kMs;
    copies.clear();
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    REQUIRE(copies.size() == 7);
    std::map<std::uint64_t, std::uint8_t> pose_of;
    for (const Copy& c : copies) {
        CHECK(c.pose_of == (c.actor == "Shootable_HookLong" ? 3 : 0));
        if (c.pose_of != 0) pose_of[c.key] = c.pose_of;
        live[c.key] = 0x9000 + c.key;
    }
    const auto targets = CoopSpawn::PoseTargetsOf(pose_of, live);
    REQUIRE(targets.size() == 1);
    CHECK(targets[0].number == 3);
    CHECK(targets[0].actor == live[targets[0].order]);
    // Not made yet (no actor): no target.
    CHECK(CoopSpawn::PoseTargetsOf(pose_of, {}).empty());
}

// fix-owner5b-u4-3 (review CHANGES 1): a bombchu is not liftable, so a read Lifter (holding nothing, or something
// else) is no word on it: held by the box, let go out of the box after kLeaveHandsWalks. A bomb still goes by the Lifter.
TEST_CASE("spawn: fix-owner5b-u4-3: a read Lifter does not let our held bombchu go, the box does") {
    for (const bool lifter_other : {false, true}) {  // false: the Lifter holds nothing; true: something else
        CAPTURE(lifter_other);
        CoopSpawn::Sync sync;
        std::vector<proto::Message> send;
        std::vector<Copy> copies;
        const std::map<std::uint64_t, std::uint64_t> none;
        std::uint64_t now = 1'000'000;
        sync.SetLink(proto::Vec3{0.0f, 0.0f, 0.0f});
        sync.Tick(kScene, 1, now, {}, none, send, copies);
        CoopLiftPlayer::GameHeld held;  // state 0: holds nothing
        if (lifter_other) {
            held.state = 1;
            held.id = 0x77;
        }
        sync.SetOurHeld(held);
        auto chu = [](proto::Vec3 at) {
            Seen s = Bomb(0x6000, at);
            s.name = "Item_Bombchu";
            s.actor_id = 0x42;  // Explodes() gives a bombchu its id too
            return s;
        };
        for (int walk = 0; walk < 6; ++walk) {
            now += 33 * kMs;
            sync.Tick(kScene, 1, now, {chu({0.0f, 1.3f, 0.0f})}, none, send, copies);
            CHECK(sync.HeldMine() == 1);
        }
        for (const auto& s : Of<proto::ObjectSample>(send)) {
            CHECK(HeldBit(s.state));
        }
        // Out of the box: let go after kLeaveHandsWalks.
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {chu({0.0f, 1.3f, 3.0f})}, none, send, copies);
        CHECK(sync.HeldMine() == 1);
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {chu({0.0f, 1.3f, 3.0f})}, none, send, copies);
        CHECK(sync.HeldMine() == 0);
    }
    // A bomb with the same read Lifter is let go (row 390 unchanged).
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.SetLink(proto::Vec3{0.0f, 0.0f, 0.0f});
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    sync.SetOurHeld(CoopLiftPlayer::GameHeld{});
    Seen bomb = Bomb(0x6000, {0.0f, 1.3f, 0.0f});
    bomb.actor_id = 0x42;
    for (int walk = 0; walk < 3; ++walk) {
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {bomb}, none, send, copies);
    }
    CHECK(sync.HeldMine() == 0);
}

// fix-owner5b-u4 (owner5b symptom 3): P1 26206 our bombchu in the hands sent not held, P2 40271 its copy made free (it
// fell through the hands), P1 26506 put away after 5049 ms sent as exploded, P2 41230 "copy 7 exploded".
TEST_CASE("spawn: fix-owner5b-u4: our bombchu in the hands is sent held, and put away it is picked up by its own pouch") {
    for (const int which : {0, 1, 2}) {  // 0: the bombchu pouch rose; 1: only the bomb pouch rose; 2: neither
        CAPTURE(which);
        CoopSpawn::Sync sync;
        std::vector<proto::Message> send;
        std::vector<Copy> copies;
        const std::map<std::uint64_t, std::uint64_t> none;
        std::uint64_t now = 1'000'000;
        sync.SetLink(proto::Vec3{0.0f, 0.0f, 0.0f});
        sync.Tick(kScene, 1, now, {}, none, send, copies);
        sync.SetPouch(10, now);
        sync.SetChuPouch(5, now);
        Seen chu = Bomb(0x6000, {0.0f, 1.3f, 0.0f});
        chu.name = "Item_Bombchu";
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {chu}, none, send, copies);
        const auto spawns = Of<proto::ObjectSpawn>(send);
        REQUIRE(spawns.size() == 1);
        CHECK(spawns[0].actor == "Item_Bombchu");
        CHECK(HeldBit(spawns[0].state));
        CHECK(sync.HeldMine() == 1);
        now += 5'000 * kMs;
        sync.Tick(kScene, 1, now, {chu}, none, send, copies);
        CHECK(sync.HeldMine() == 1);
        sync.SetChuPouch(which == 0 ? 6 : 5, now + 10 * kMs);
        sync.SetPouch(which == 1 ? 11 : 10, now + 10 * kMs);
        send.clear();
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {}, none, send, copies);
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {}, none, send, copies);
        const auto removes = Of<proto::ObjectRemove>(send);
        REQUIRE(removes.size() == 1);
        if (which == 0) {
            CHECK(removes[0].reason == proto::RemoveReason::picked_up);
        } else {
            CHECK(removes[0].reason == proto::RemoveReason::exploded);
        }
    }
}

TEST_CASE("spawn: fix-owner5b-u4: another player's held bombchu is not made here until it is let go") {
    BombRun run;
    run.Tick();
    proto::ObjectSpawn spawn;
    spawn.id = kTheirs;
    spawn.actor = "Item_Bombchu";
    spawn.flags = proto::object_spawn::projectile;
    spawn.state.time = {run.now, 0};
    spawn.state.position = proto::Vec3{10.0f, 1.3f, 2.0f};
    spawn.state.velocity = proto::Vec3{0.0f, 0.0f, 0.0f};
    spawn.state.state = proto::object_state::held;
    run.sync.Receive(Wire(spawn, 1));
    run.Tick();
    CHECK(run.copies.empty());  // no game bombchu falling through the puppet's hands
    CHECK(run.sync.HeldCopies() == 1);
    run.Tick();
    CHECK(run.copies.empty());
    proto::ObjectSample let_go;
    let_go.id = kTheirs;
    let_go.state.time = {run.now, 1};
    let_go.state.position = proto::Vec3{10.0f, 0.0f, 3.0f};
    let_go.state.velocity = proto::Vec3{0.0f, 0.0f, 0.0f};
    let_go.state.state = std::uint8_t{0};
    run.sync.Receive(Wire(let_go, 1));
    run.Tick();
    REQUIRE(run.copies.size() == 1);
    CHECK(run.copies[0].actor == "Item_Bombchu");
    CHECK_FALSE(run.copies[0].held);
    CHECK(run.copies[0].act == Act::show);
    CHECK(run.sync.HeldCopies() == 0);
    // A bomb is still made in the hands (the stand-in or the game's bomb).
    CHECK_FALSE(CoopBombShare::HiddenWhileHeld("Item_Bomb", true, false));
    CHECK_FALSE(CoopBombShare::HiddenWhileHeld("Item_Bombchu", false, false));
    CHECK(CoopBombShare::HiddenWhileHeld("Item_Bombchu", true, false));
    CHECK_FALSE(CoopBombShare::HiddenWhileHeld("Item_Bombchu", true, true));  // fix-owner5c-u6: the stand-in
}

TEST_CASE("spawn: fix-owner5c-u6: another player's held bombchu is made in their hands when the pack has its stand-in") {
    BombRun run;
    run.sync.SetHeldChuStandIn(true);
    run.Tick();
    proto::ObjectSpawn spawn;
    spawn.id = kTheirs;
    spawn.actor = "Item_Bombchu";
    spawn.flags = proto::object_spawn::projectile;
    spawn.state.time = {run.now, 0};
    spawn.state.position = proto::Vec3{10.0f, 1.3f, 2.0f};
    spawn.state.velocity = proto::Vec3{0.0f, 0.0f, 0.0f};
    spawn.state.state = proto::object_state::held;
    run.sync.Receive(Wire(spawn, 1));
    run.Tick();
    REQUIRE(run.copies.size() == 1);
    CHECK(run.copies[0].actor == "Item_Bombchu");
    CHECK(run.copies[0].held);  // the director makes it as CoopShot_Bombchu (HeldStandIn)
    CHECK(run.copies[0].act == Act::show);
}

TEST_CASE("spawn: another player's bombchu is a stand-in without a blast while our own bowling round runs") {
    CHECK(coop::protocol::flag_hash("MiniGame_BombchuBowling") == CoopBombShare::kBowling);
    CHECK(coop::protocol::flag_hash("Playing") == CoopBombShare::kBowlingPlaying);
    CHECK(CoopBombShare::OwnBowlingRound(coop::protocol::flag_hash("Playing")));
    CHECK_FALSE(CoopBombShare::OwnBowlingRound(coop::protocol::flag_hash("Ready")));
    CHECK_FALSE(CoopBombShare::OwnBowlingRound(std::nullopt));
    const auto thrown = [](BombRun& run, const char* actor) {
        proto::ObjectSpawn spawn;
        spawn.id = kTheirs;
        spawn.actor = actor;
        spawn.flags = proto::object_spawn::projectile;
        spawn.state.time = {run.now, 0};
        spawn.state.position = proto::Vec3{10.0f, 0.0f, 2.0f};
        spawn.state.velocity = proto::Vec3{0.0f, 0.0f, 0.0f};
        spawn.state.state = std::uint8_t{0};
        run.sync.Receive(Wire(spawn, 1));
    };
    const auto exploded = [](BombRun& run) {
        proto::ObjectRemove gone;
        gone.id = kTheirs;
        gone.reason = proto::RemoveReason::exploded;
        run.sync.Receive(Wire(gone, 1));
        bool blown = false;
        for (int i = 0; i < 120; ++i) {
            run.Tick();
            for (const Copy& c : run.copies) blown = blown || c.act == Act::explode;
        }
        return blown;
    };
    for (const bool stand_in : {true, false}) {
        CAPTURE(stand_in);
        BombRun run;
        run.sync.SetHeldChuStandIn(stand_in);
        CHECK_FALSE(run.sync.HasBombchuCopy());
        run.Tick();
        thrown(run, "Item_Bombchu");
        run.Tick();
        REQUIRE(run.copies.size() == 1);
        CHECK(run.sync.HasBombchuCopy());
        CHECK_FALSE(run.copies[0].held);  // no round of ours: the game's own bombchu, as before
        const auto real = run.copies[0].key;
        run.sync.SetOwnBowling(true);
        run.Tick();
        if (stand_in) {
            REQUIRE(run.copies.size() == 1);
            CHECK(run.copies[0].held);        // made as CoopShot_Bombchu
            CHECK(run.copies[0].key != real);  // the director deletes the real one
        } else {
            CHECK(run.copies.empty());  // no stand-in in the pack: not made at all
        }
        CHECK_FALSE(exploded(run));
        CHECK(run.copies.empty());
    }
    // The stand-in made by the director, then deleted once its owner's went off: that is no blast either (a noted one
    // keeps back our own hits beside it, CoopProjectiles::Blasts).
    CoopProjectiles::TheBlasts().Reset();
    BombRun drawn;
    drawn.sync.SetHeldChuStandIn(true);
    drawn.sync.SetOwnBowling(true);
    drawn.Tick();
    thrown(drawn, "Item_Bombchu");
    drawn.Tick();
    REQUIRE(drawn.copies.size() == 1);
    drawn.live[drawn.copies[0].key] = 0x9000;
    drawn.Tick();
    proto::ObjectRemove off;
    off.id = kTheirs;
    off.reason = proto::RemoveReason::exploded;
    drawn.sync.Receive(Wire(off, 1));
    drawn.Tick();
    drawn.live.clear();
    drawn.Tick();
    drawn.Tick();
    CHECK(CoopProjectiles::TheBlasts().Size() == 0);
    // Thrown and gone before our next frame: no blast either.
    BombRun quick;
    quick.sync.SetHeldChuStandIn(true);
    quick.sync.SetOwnBowling(true);
    quick.Tick();
    thrown(quick, "Item_Bombchu");
    CHECK_FALSE(exploded(quick));
    // The round ends while it still runs: the game's own bombchu again, which goes off.
    BombRun after;
    after.sync.SetHeldChuStandIn(true);
    after.sync.SetOwnBowling(true);
    after.Tick();
    thrown(after, "Item_Bombchu");
    after.Tick();
    REQUIRE(after.copies.size() == 1);
    CHECK(after.copies[0].held);
    after.sync.SetOwnBowling(false);
    after.Tick();
    REQUIRE(after.copies.size() == 1);
    CHECK_FALSE(after.copies[0].held);
    CHECK(exploded(after));
    // A bomb is not a bombchu: as before.
    BombRun bomb;
    bomb.sync.SetOwnBowling(true);
    bomb.Tick();
    thrown(bomb, "Item_Bomb");
    bomb.Tick();
    REQUIRE(bomb.copies.size() == 1);
    CHECK_FALSE(bomb.copies[0].held);
}

TEST_CASE("spawn: fix-owner5c-u6: a held bombchu copy is created as CoopShot_Bombchu, never the game's own one") {
    using R = StandInRig;
    CHECK_FALSE(CoopSpawn::Director{}.HeldStandInReady("Item_Bombchu"));  // pack list not read: none
    StandInRig rig;
    CoopSpawn::Director d;
    d.SetStandIns({"CoopShot_Bomb", "CoopShot_Bombchu"});
    CHECK(d.HeldStandInReady("Item_Bombchu"));
    CHECK(d.HeldStandInReady("Item_Bomb"));
    CHECK_FALSE(d.HeldStandInReady("Item_DekuNut"));
    Copy copy;
    copy.key = 9;
    copy.actor = "Item_Bombchu";
    copy.position = {1.0f, 2.0f, 3.0f};
    copy.setter = true;
    copy.held = true;
    d.SetInput(R::base, {copy});
    REQUIRE(d.Step(rig.guest, false, 0, 0));  // malloc
    auto c = d.Step(rig.guest, true, R::block, 0);
    REQUIRE(c);
    REQUIRE(c->function == R::base + CoopPuppet::addr::kCreate);
    CHECK(rig.Name(*c) == "CoopShot_Bombchu");
}

TEST_CASE("spawn: fix-owner5b-u4: our bombchu that touches another player's puppet is blown there, its remove exploded") {
    for (const bool near : {true, false}) {
        CAPTURE(near);
        CoopSpawn::Sync sync;
        std::vector<proto::Message> send;
        std::vector<Copy> copies;
        const std::map<std::uint64_t, std::uint64_t> none;
        std::uint64_t now = 1'000'000;
        sync.SetLink(proto::Vec3{0.0f, 0.0f, 0.0f});
        sync.Tick(kScene, 1, now, {}, none, send, copies);
        Seen chu = Bomb(0x6000, {0.0f, 0.0f, 3.0f});  // on the ground, out of the hands
        chu.name = "Item_Bombchu";
        chu.vtable = 0xC4C;
        sync.SetPuppetPlaces({{std::uint8_t{2}, proto::Vec3{0.0f, 0.0f, near ? 3.3f : 6.0f}}});
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {chu}, none, send, copies);
        CHECK(sync.HeldMine() == 0);
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {chu}, none, send, copies);
        if (near) {
            REQUIRE(sync.BlowOwn().size() == 1);
            CHECK(sync.BlowOwn()[0].address == 0x6000);
            CHECK(sync.BlowOwn()[0].vtable == 0xC4C);
        } else {
            CHECK(sync.BlowOwn().empty());
        }
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {chu}, none, send, copies);
        CHECK(sync.BlowOwn().empty());  // once
        send.clear();
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {}, none, send, copies);
        now += 33 * kMs;
        sync.Tick(kScene, 1, now, {}, none, send, copies);
        const auto removes = Of<proto::ObjectRemove>(send);
        REQUIRE(removes.size() == 1);
        // Under a second: exploded only when blown at the puppet (else the help-box rule: gone).
        CHECK((removes[0].reason == proto::RemoveReason::exploded) == near);
    }
    // Held in our hands, a puppet beside us is no touch.
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.SetLink(proto::Vec3{0.0f, 0.0f, 0.0f});
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    Seen held = Bomb(0x6100, {0.0f, 1.3f, 0.0f});
    held.name = "Item_Bombchu";
    held.vtable = 0xC4C;
    sync.SetPuppetPlaces({{std::uint8_t{2}, proto::Vec3{0.3f, 0.0f, 0.0f}}});
    sync.Tick(kScene, 1, now += 33 * kMs, {held}, none, send, copies);
    sync.Tick(kScene, 1, now += 33 * kMs, {held}, none, send, copies);
    CHECK(sync.HeldMine() == 1);
    CHECK(sync.BlowOwn().empty());
    // The touch's reach; a bomb is never blown by a touch (its fuse).
    CHECK(CoopBombShare::ChuTouches({0.0f, 0.0f, 0.0f}, {0.5f, 0.0f, 0.0f}));
    CHECK_FALSE(CoopBombShare::ChuTouches({0.0f, 0.0f, 0.0f}, {0.7f, 0.0f, 0.0f}));
    CHECK_FALSE(CoopBombShare::ChuTouches({0.0f, 2.5f, 0.0f}, {0.0f, 0.0f, 0.0f}));
    CHECK(CoopBombShare::ChuTouches({0.0f, 1.5f, 0.2f}, {0.0f, 0.0f, 0.0f}));
}


// Row 622 (fix-spawn-create-giveup-0141): a create asked over a load was given up 3 s of WALL time later, before our
// game could make any actor, and never asked again: the copy (a green rupee) never showed here.
namespace {
struct GiveUpRig {
    static constexpr std::uint64_t base = 0x8000000;
    static constexpr std::uint64_t block = 0x30000000;
    static constexpr std::uint64_t request = 0x50000000;
    static constexpr std::uint64_t actor = 0x60000000;
    static constexpr std::uint64_t kForm = CoopSpawn::Director::kFormKeyBit | 1;
    FakeGuest guest;
    std::vector<std::string> said;
    CoopSpawn::Director d{[this](const std::string& s) { said.push_back(s); }};
    int creates = 0;
    std::vector<std::uint64_t> takes;  // the requests a take was asked for
    std::vector<std::uint64_t> deletes;
    CoopSpawn::Copy copy;
    bool form = false;
    explicit GiveUpRig(bool own_form = false) : form(own_form) {
        namespace addr = CoopPuppet::addr;
        guest.Map(base + addr::kActorManagerPtr, 8);
        guest.Map(base + addr::kGotCreateDefault, 8);
        guest.Set(base + addr::kActorManagerPtr, std::uint64_t{0x20000000});
        guest.Map(block, CoopSpawn::Director::kSlots * CoopSpawn::Director::kSlotSize);
        guest.Map(request, 0x10);
        guest.Map(actor, 0x10);
        guest.Set(actor, std::uint64_t{0x9000000});  // its vtable
        copy.key = form ? kForm : 7;
        copy.actor = form ? "CoopForm_Stalchild" : "Obj_Rupee_Green";
        copy.real = true;
        Want(true);
    }
    void Want(bool on) {
        if (form) {
            d.SetForms(base, on ? std::vector<CoopSpawn::Copy>{copy} : std::vector<CoopSpawn::Copy>{});
        } else {
            d.SetInput(base, on ? std::vector<CoopSpawn::Copy>{copy} : std::vector<CoopSpawn::Copy>{});
        }
    }
    void Ready(std::uint64_t handle, std::uint32_t state) {
        guest.Set(handle, request);
        guest.Set(request, state);
    }
    std::size_t Count(std::string_view what) const {
        return std::size_t(std::count_if(said.begin(), said.end(),
                                         [&](const std::string& s) { return s.find(what) != std::string::npos; }));
    }
    bool Said(std::string_view what) const {
        return std::any_of(said.begin(), said.end(),
                           [&](const std::string& s) { return s.find(what) != std::string::npos; });
    }
    // Frames every 16 ms from `from` to `to`; true when one of them asked a create (its handle in `handle`).
    bool Frames(std::uint64_t from, std::uint64_t to, std::uint64_t* handle = nullptr) {
        namespace addr = CoopPuppet::addr;
        bool asked = false;
        for (std::uint64_t t = from; t <= to; t += 16) {
            auto c = d.Step(guest, false, 0, t);
            for (int n = 0; c && n < 16; ++n) {
                std::uint64_t result = 0;
                if (c->function == base + addr::kMalloc) {
                    result = block;
                } else if (c->function == base + addr::kCreate) {
                    asked = true;
                    ++creates;
                    if (handle != nullptr) *handle = c->x[3];
                } else if (c->function == base + addr::kTakeCreated) {
                    takes.push_back(c->x[0]);
                    result = actor;  // the game gives the actor
                } else if (c->function == base + addr::kRequestDelete) {
                    deletes.push_back(c->x[0]);
                }
                c = d.Step(guest, true, result, t);
            }
        }
        return asked;
    }
};
}  // namespace

TEST_CASE("spawn: no create is asked while our Link is not in the world, it is once he is (row 622)") {
    GiveUpRig r;
    r.d.SetOurLink(0);  // a load, the title
    CHECK_FALSE(r.Frames(0, 2000));
    r.d.SetOurLink(0x7000000);
    std::uint64_t handle = 0;
    CHECK(r.Frames(2016, 2100, &handle));
    CHECK(handle != 0);
}

TEST_CASE("spawn: LinkToTell: a frame with no walk tells 0 with no scene, nothing in a session, the noted Link alone") {
    using CoopSpawn::LinkToTell;
    CHECK(LinkToTell(false, false, std::nullopt) == std::optional<std::uint64_t>{0});
    CHECK(LinkToTell(false, true, 0x7000000) == std::optional<std::uint64_t>{0});
    CHECK(LinkToTell(false, false, 0x7000000) == std::optional<std::uint64_t>{0});
    CHECK_FALSE(LinkToTell(true, true, 0x7000000).has_value());
    CHECK_FALSE(LinkToTell(true, true, std::nullopt).has_value());
    CHECK(LinkToTell(true, false, 0x7000000) == std::optional<std::uint64_t>{0x7000000});
    CHECK(LinkToTell(true, false, std::nullopt) == std::optional<std::uint64_t>{0});  // stale walk: still shut
}

TEST_CASE("spawn: a 0 told at the last load is forgotten once nobody tells: creates are asked (rca-trial-no-enemies-0144)") {
    GiveUpRig r;
    r.d.SetOurLink(0);  // a solo Trial run's last load, or a session's last frame with no scene
    CHECK_FALSE(r.Frames(0, 2000));
    r.d.ForgetOurLink();  // back in the story, no run: LocalFrameOff's NoTeller
    std::uint64_t handle = 0;
    CHECK(r.Frames(2016, 2100, &handle));
    CHECK(handle != 0);
}

TEST_CASE("spawn: creates due with our Link out of the world for 3 s are said once (rca-trial-no-enemies-0144)") {
    GiveUpRig r;
    r.d.SetOurLink(0);
    CHECK_FALSE(r.Frames(0, 2900));
    CHECK_FALSE(r.Said("our Link is not in the world"));
    CHECK_FALSE(r.Frames(2916, 10000));
    CHECK(std::count_if(r.said.begin(), r.said.end(), [](const std::string& s) {
              return s.find("copies wait: our Link is not in the world") != std::string::npos;
          }) == 1);
    r.d.SetOurLink(0x7000000);
    CHECK(r.Frames(10016, 10100));
}

TEST_CASE("spawn: a create asked before a load is not given up over the load, made after it (row 622)") {
    namespace addr = CoopPuppet::addr;
    GiveUpRig r;
    r.d.SetOurLink(0x7000000);
    std::uint64_t handle = 0;
    REQUIRE(r.Frames(0, 1000, &handle));
    // A load: the main thread held (one long gap), then frames with no Link for 10 s.
    r.d.SetOurLink(0);
    CHECK_FALSE(r.Frames(30000, 40000));
    // A held main thread with our Link still told: the 60 s gap is no play either.
    r.d.SetOurLink(0x7100000);
    CHECK_FALSE(r.Frames(100000, 101500));
    CHECK_FALSE(r.Said("timed out"));
    // The game answers: taken.
    r.guest.Set(handle, GiveUpRig::request);
    r.guest.Set(GiveUpRig::request, std::uint32_t{addr::kRequestReady});
    const auto c = r.d.Step(r.guest, false, 0, 101516);
    REQUIRE(c);
    CHECK(c->function == GiveUpRig::base + addr::kTakeCreated);
}

TEST_CASE("spawn: a real no-answer is said after 3 s of play and asked again 1 s later (row 622, copy-giveup-retry)") {
    GiveUpRig r;
    r.d.SetOurLink(0x7000000);
    REQUIRE(r.Frames(0, 2900));
    CHECK_FALSE(r.Said("timed out"));
    r.Frames(2916, 3200);
    CHECK(r.Said("Obj_Rupee_Green: create timed out (no request after 3 s of play): copy 7: the create made no "
                 "request (call returned 0"));
    CHECK(r.Said("asked again after 1 s of play (re-ask 1 of 3)"));
    CHECK(r.d.CreateState(7) == CoopSpawn::Director::Making::retrying);
    CHECK_FALSE(r.Frames(3216, 3900));
    CHECK(r.Frames(3916, 4400));  // the re-ask, in the same slot
    CHECK(r.creates == 2);
    CHECK(r.Said("Obj_Rupee_Green: create copy 7 (try 2, last: no request)"));
}

// design-copy-giveup-retry-0141 phase 0: the two causes of "no actor after 3 s" are told apart.
TEST_CASE("spawn: an empty cell and a request still loading give two different lines (copy-giveup-retry P0)") {
    GiveUpRig empty;
    empty.d.SetOurLink(0x7000000);
    empty.Frames(0, 3200);
    CHECK(empty.Said("the create made no request"));
    CHECK_FALSE(empty.Said("still loading"));

    GiveUpRig loading;
    loading.d.SetOurLink(0x7000000);
    std::uint64_t handle = 0;
    REQUIRE(loading.Frames(0, 0, &handle));
    loading.Ready(handle, 2);
    loading.Frames(16, 3200);
    CHECK(loading.Said("Obj_Rupee_Green: copy 7 still loading after 3 s of play (request state 2"));
    CHECK(loading.Said("our Link in an event: no"));
    CHECK_FALSE(loading.Said("timed out"));
    CHECK(loading.d.CreateState(7) == CoopSpawn::Director::Making::loading);
}

TEST_CASE("spawn: a request loading for 60 s of play is waited on and taken: one create (copy-giveup-retry P1)") {
    namespace addr = CoopPuppet::addr;
    GiveUpRig r;
    r.d.SetOurLink(0x7000000);
    std::uint64_t handle = 0;
    REQUIRE(r.Frames(0, 0, &handle));
    r.Ready(handle, 2);
    r.Frames(16, 60000);
    CHECK(r.creates == 1);
    CHECK(r.Count("still loading") == 2);  // at 3 s and 33 s of play
    r.guest.Set(GiveUpRig::request, std::uint32_t{addr::kRequestReady});
    r.Frames(60016, 60200);
    CHECK(r.creates == 1);
    REQUIRE(r.takes.size() == 1);
    CHECK(r.takes[0] == GiveUpRig::request);
    CHECK(r.d.CreateState(7) == CoopSpawn::Director::Making::live);
}

TEST_CASE("spawn: an empty cell is asked again after 1, 2, 4 s of play, then given up once (copy-giveup-retry P1)") {
    GiveUpRig r;
    r.d.SetScene("A");
    r.d.SetOurLink(0x7000000);
    r.Frames(0, 60000);
    CHECK(r.creates == 4);
    CHECK(r.Count("given up after 3 re-asks (last: no request)") == 1);
    CHECK(r.d.CreateState(7) == CoopSpawn::Director::Making::given_up);
    // A scene change: one fresh round.
    r.d.SetScene("B");
    CHECK(r.Frames(60016, 60100));
    CHECK(r.creates == 5);
    CHECK(r.Said("1 given-up copies asked again (the scene changed to B)"));
}

TEST_CASE("spawn: a request filled just before the re-ask is taken, no new create (copy-giveup-retry P1)") {
    namespace addr = CoopPuppet::addr;
    GiveUpRig r;
    r.d.SetOurLink(0x7000000);
    std::uint64_t handle = 0;
    REQUIRE(r.Frames(0, 3200, &handle));
    REQUIRE(r.Said("re-ask 1 of 3"));
    r.Ready(handle, addr::kRequestReady);
    r.Frames(3216, 8000);
    CHECK(r.creates == 1);
    CHECK(r.Said("its request came after all"));
    CHECK(r.takes.size() == 1);
}

TEST_CASE("spawn: a create the game refused (state 5) is asked again after 5 s of play (copy-giveup-retry P1)") {
    GiveUpRig r;
    r.d.SetOurLink(0x7000000);
    std::uint64_t handle = 0;
    REQUIRE(r.Frames(0, 0, &handle));
    r.Ready(handle, 5);
    r.Frames(16, 4900);
    CHECK(r.creates == 1);
    CHECK(r.Said("create failed (the game's request state 5"));
    CHECK(r.Said("asked again after 5 s of play (re-ask 1 of 3)"));
    CHECK(r.guest.Get<std::uint64_t>(handle) == 0);  // cleared
    r.Frames(4916, 5300);
    CHECK(r.creates == 2);
}

TEST_CASE("spawn: a copy that leaves the list while it waits is not asked again (copy-giveup-retry P1)") {
    GiveUpRig r;
    r.d.SetOurLink(0x7000000);
    r.Frames(0, 3200);
    REQUIRE(r.Said("re-ask 1 of 3"));
    r.Want(false);
    r.Frames(3216, 20000);
    CHECK(r.creates == 1);
    CHECK(r.Said("no longer wanted; not asked again"));
}

TEST_CASE("spawn: a copy that leaves while loading is taken and deleted when it lands (copy-giveup-retry P1)") {
    namespace addr = CoopPuppet::addr;
    GiveUpRig r;
    r.d.SetOurLink(0x7000000);
    std::uint64_t handle = 0;
    REQUIRE(r.Frames(0, 0, &handle));
    r.Ready(handle, 2);
    r.Frames(16, 5000);
    r.Want(false);
    r.guest.Set(GiveUpRig::request, std::uint32_t{addr::kRequestReady});
    r.Frames(5016, 5200);
    CHECK(r.creates == 1);
    CHECK(r.takes.size() == 1);
    REQUIRE(r.deletes.size() == 1);
    CHECK(r.deletes[0] == GiveUpRig::actor);
}

TEST_CASE("spawn: a scene change ends a creating copy, asked once in the new scene (copy-giveup-retry P1 rule E)") {
    namespace addr = CoopPuppet::addr;
    GiveUpRig r;
    r.d.SetScene("A");
    r.d.SetOurLink(0x7000000);
    std::uint64_t handle = 0;
    REQUIRE(r.Frames(0, 0, &handle));
    r.Ready(handle, 2);
    r.Frames(16, 1000);
    r.guest.Forbid(GiveUpRig::request);  // the load freed it
    r.d.SetScene("B");
    std::uint64_t again = 0;
    CHECK(r.Frames(1016, 1100, &again));
    CHECK(r.creates == 2);
    CHECK(r.Said("copy 7: asked in A, not made before the scene changed to B: the load ends its request; asked again here"));
    CHECK(r.guest.Get<std::uint64_t>(again) == 0);
    r.Frames(1116, 2000);
    CHECK_FALSE(r.guest.forbidden_read);
    CHECK(r.takes.empty());
}

TEST_CASE("spawn: an empty scene and back to the same one ends nothing (copy-giveup-retry P0/P1)") {
    namespace addr = CoopPuppet::addr;
    GiveUpRig r;
    r.d.SetScene("A");
    r.d.SetOurLink(0x7000000);
    std::uint64_t handle = 0;
    REQUIRE(r.Frames(0, 0, &handle));
    r.Ready(handle, 2);
    r.Frames(16, 500);
    r.d.SetScene("");
    r.Frames(516, 1000);
    r.d.SetScene("A");
    r.Frames(1016, 1500);
    CHECK(r.Said("the scene went unknown and came back as A while 1 copies were being made (Obj_Rupee_Green)"));
    r.guest.Set(GiveUpRig::request, std::uint32_t{addr::kRequestReady});
    r.Frames(1516, 1600);
    CHECK(r.creates == 1);
    CHECK(r.takes.size() == 1);
}

TEST_CASE("spawn: our Link gone 10 s inside one scene while loading: one create in total, taken (copy-giveup-retry)") {
    namespace addr = CoopPuppet::addr;
    GiveUpRig r;
    r.d.SetScene("A");
    r.d.SetOurLink(0x7000000);
    std::uint64_t handle = 0;
    REQUIRE(r.Frames(0, 0, &handle));
    r.Ready(handle, 2);
    r.Frames(16, 1000);
    r.d.SetOurLink(0);
    r.Frames(1016, 11000);
    CHECK(r.Said("our Link left the world in A while 1 copies were being made (Obj_Rupee_Green): waited on, not ended"));
    r.d.SetOurLink(0x7000000);
    r.Frames(11016, 12000);
    r.guest.Set(GiveUpRig::request, std::uint32_t{addr::kRequestReady});
    r.Frames(12016, 12100);
    CHECK(r.creates == 1);
    CHECK(r.takes.size() == 1);
    CHECK(r.Said("made after our Link left the world in the same scene"));
}

TEST_CASE("spawn: our Link gone and back in one scene with a create waiting: a line, nothing ended (copy-giveup-retry P0)") {
    GiveUpRig r;
    r.d.SetScene("A");
    r.d.SetOurLink(0x7000000);
    REQUIRE(r.Frames(0, 0));
    r.d.SetOurLink(0);
    CHECK_FALSE(r.Frames(16, 500));
    r.d.SetOurLink(0x7000000);
    CHECK_FALSE(r.Frames(516, 1000));
    CHECK(r.Said("our Link left the world in A"));
    CHECK(r.creates == 1);
    CHECK(r.d.CreateState(7) == CoopSpawn::Director::Making::asking);
}

TEST_CASE("spawn: a create asked with no scene told takes the first scene told, not ended (copy-giveup-retry P1)") {
    GiveUpRig r;
    r.d.SetOurLink(0x7000000);
    std::uint64_t handle = 0;
    REQUIRE(r.Frames(0, 0, &handle));
    r.Ready(handle, 2);
    r.d.SetScene("A");
    r.Frames(16, 1000);
    CHECK_FALSE(r.Said("not made before the scene changed"));
    CHECK(r.creates == 1);
}

// design-copy-giveup-retry-0141 4.4 Solo (review Change 2 + the builder rule): our own form's key keeps its one create.
TEST_CASE("spawn: our own form's create is never asked twice (copy-giveup-retry 4.4 Solo)") {
    namespace addr = CoopPuppet::addr;
    const std::uint64_t key = GiveUpRig::kForm;
    SUBCASE("empty cell 10 s") {
        GiveUpRig r(true);
        r.d.SetOurLink(0x7000000);
        r.Frames(0, 10000);
        CHECK(r.creates == 1);
        CHECK(r.Said("the create made no request"));
        CHECK(r.Said("own form: not asked again"));
        CHECK_FALSE(r.Said("given up"));
        CHECK(r.d.CreateState(key) == CoopSpawn::Director::Making::none);
    }
    SUBCASE("state 5") {
        GiveUpRig r(true);
        r.d.SetOurLink(0x7000000);
        std::uint64_t handle = 0;
        REQUIRE(r.Frames(0, 0, &handle));
        r.Ready(handle, 5);
        r.Frames(16, 20000);
        CHECK(r.creates == 1);
        CHECK(r.Said("own form: not asked again"));
    }
    SUBCASE("loading past 3 s, dropped from the list at 4 s, then ready") {
        GiveUpRig r(true);
        r.d.SetOurLink(0x7000000);
        std::uint64_t handle = 0;
        REQUIRE(r.Frames(0, 0, &handle));
        r.Ready(handle, 2);
        r.Frames(16, 4000);
        r.Want(false);
        r.Frames(4016, 4500);
        r.guest.Set(GiveUpRig::request, std::uint32_t{addr::kRequestReady});
        r.Frames(4516, 4700);
        CHECK(r.creates == 1);
        CHECK(r.takes.size() == 1);
        CHECK(r.deletes.size() == 1);
    }
    SUBCASE("scene A to B, no longer listed in B") {
        GiveUpRig r(true);
        r.d.SetScene("A");
        r.d.SetOurLink(0x7000000);
        std::uint64_t handle = 0;
        REQUIRE(r.Frames(0, 0, &handle));
        r.Ready(handle, 2);
        r.Frames(16, 500);
        r.Want(false);
        r.d.SetScene("B");
        r.Frames(516, 3000);
        CHECK(r.creates == 1);
        CHECK(r.guest.Get<std::uint64_t>(handle) == 0);
    }
    SUBCASE("scene A to B, still listed in B (builder rule: the key stays started)") {
        GiveUpRig r(true);
        r.d.SetScene("A");
        r.d.SetOurLink(0x7000000);
        std::uint64_t handle = 0;
        REQUIRE(r.Frames(0, 0, &handle));
        r.Ready(handle, 2);
        r.Frames(16, 500);
        r.d.SetScene("B");
        r.Frames(516, 10000);
        CHECK(r.creates == 1);
        CHECK(r.guest.Get<std::uint64_t>(handle) == 0);
        CHECK(r.Said("the load ends its request; own form: not asked again"));
    }
}

TEST_CASE("spawn: fix-hv-spirit-415-0141, a wanted copy not asked yet (our Link not in the world) is queued, then asking") {
    GiveUpRig r;
    r.d.SetOurLink(0);  // a load: no create is asked
    CHECK_FALSE(r.Frames(0, 2000));
    CHECK(r.d.CreateState(7) == CoopSpawn::Director::Making::queued);
    r.d.SetOurLink(0x7000000);
    CHECK(r.Frames(2016, 2100));
    CHECK(r.d.CreateState(7) == CoopSpawn::Director::Making::asking);
    r.Want(false);  // no longer wanted: nothing
    r.Frames(2116, 2200);
    CHECK(r.d.CreateState(7) != CoopSpawn::Director::Making::queued);
}

TEST_CASE("spawn: build-trial-spots-0144: a re-used address deleted again within 2 s is deleted (fix 5)") {
    namespace addr = CoopPuppet::addr;
    constexpr std::uint64_t base = 0x8000000;
    constexpr std::uint64_t manager = 0x20000000;
    constexpr std::uint64_t block = 0x30000000;
    constexpr std::uint64_t actor = 0x40000000;
    constexpr std::uint64_t request = 0x50000000;
    FakeGuest guest;
    guest.Map(base + addr::kActorManagerPtr, 8);
    guest.Map(base + addr::kGotCreateDefault, 8);
    guest.Set(base + addr::kActorManagerPtr, manager);
    guest.Set(base + addr::kGotCreateDefault, std::uint64_t{0x1234});
    guest.Map(block, CoopSpawn::Director::kSlots * CoopSpawn::Director::kSlotSize);
    guest.Map(actor, 0x600);
    guest.Map(request, 0x10);
    guest.Set(actor, std::uint64_t{0xabc});            // vtable
    guest.Set(actor + 0x538 + 0x10, actor);           // on the list
    guest.Set(actor + addr::kActorState, std::uint32_t{addr::kStatePresent});

    std::vector<std::string> said;
    CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
    d.SetInput(base, {});
    // The first one at this address is deleted (a trialkill or a recycle).
    d.SetDoomed({{actor, 0xabc}});
    auto c = d.Step(guest, false, 0, 100);
    REQUIRE(c);
    CHECK(c->function == base + addr::kRequestDelete);
    CHECK_FALSE(d.Step(guest, true, 0, 100));
    CHECK(d.Deleted() == 1);

    // The game re-uses the address for our next make; its maker takes it (release).
    Copy copy;
    copy.key = 1;
    copy.actor = "Enemy_BabyDodongo";
    copy.position = {1.0f, 2.0f, 3.0f};
    d.SetInput(base, {copy});
    c = d.Step(guest, false, 0, 200);
    REQUIRE(c);
    REQUIRE(c->function == base + addr::kMalloc);
    c = d.Step(guest, true, block, 200);
    REQUIRE(c);
    REQUIRE(c->function == base + addr::kCreate);
    const std::uint64_t handle = c->x[3];
    CHECK_FALSE(d.Step(guest, true, 0, 200));
    guest.Set(handle, request);
    guest.Set(request, std::uint32_t{addr::kRequestReady});
    c = d.Step(guest, false, 0, 216);
    REQUIRE(c);
    REQUIRE(c->function == base + addr::kTakeCreated);
    CHECK_FALSE(d.Step(guest, true, actor, 216));
    copy.act = Act::release;
    // design-boss-weak-points-0153: let go with a speed: one call of the game's own for its rigid body, then forgotten.
    copy.launch = proto::Vec3{1.0f, 2.0f, -8.0f};
    constexpr std::uint64_t body = 0x60000000;
    guest.Map(body, 0x4000);
    {
        namespace rb = CoopLiftPlayer::rigid_body_velocity;
        guest.Set(actor + rb::kChain[0], body + 0x1000);
        guest.Set(body + 0x1000 + rb::kChain[1], body + 0x2000);
        guest.Set(body + 0x2000 + rb::kChain[2], body + 0x3000);
        guest.Set(body + 0x3000 + rb::kChain[3], body);
        guest.Set(body, base + CoopLiftPlayer::carried_gravity::kMainDataStart + 0x10);
        d.SetInput(base, {copy});
        c = d.Step(guest, false, 0, 233);
        REQUIRE(c);
        CHECK(c->function == base + rb::kSetNextLinearVelocity);
        CHECK(c->x[0] == body);
        float z = 0.0f;
        REQUIRE(guest.Read(c->x[1] + 8, &z, 4));
        CHECK(z == -8.0f);
    }
    CHECK_FALSE(d.Step(guest, true, 0, 233));
    CHECK(d.Live().empty());

    // Killed 0.5 s after the first delete: the new actor's delete goes out (it was dropped as the old one's).
    d.SetDoomed({{actor, 0xabc}});
    c = d.Step(guest, false, 0, 600);
    REQUIRE(c);
    CHECK(c->function == base + addr::kRequestDelete);
    CHECK(c->x[0] == actor);
    CHECK_FALSE(d.Step(guest, true, 0, 600));
    CHECK(d.Deleted() == 2);

    // A third delete of the same actor 0.1 s later (no create between): dropped, and said.
    d.SetDoomed({{actor, 0xabc}});
    CHECK_FALSE(d.Step(guest, false, 0, 700));
    CHECK(d.Deleted() == 2);
    CHECK(std::any_of(said.begin(), said.end(),
                      [](const std::string& s) { return s.find(": delete dropped (deleted ") != std::string::npos; }));
}

// design-trial-weapon-looks-0144 P5: our shot carries its Trial look (component 40), a made one's comes a walk late,
// and another player's copy wears the same keys (only those its own user has).
TEST_CASE("spawn: weapon looks P5: our things carry their look, another player's copy gets the keys") {
    using namespace CoopWeaponLook;
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    std::array<std::uint8_t, 8> by_kind{};
    by_kind[static_cast<std::size_t>(CoopProjectiles::Kind::arrow)] = BitsOf(Element::frost) | kEdgeBit;
    const std::map<std::uint64_t, std::uint64_t> live{{CoopSpawn::Director::kRogueKeyBit | 1, 0x6000}};
    sync.SetRunnerMade(CoopSpawn::Director::RogueAddresses(live));
    sync.SetShotLooks(by_kind, {});  // (the made bomb's bits not known yet)
    sync.Tick(kScene, 1, now, {Made(0x5000, 3.0f, "NormalArrow"), Made(0x6000, 5.0f), Made(0x6100, 7.0f)}, none, send,
              copies);
    auto spawns = Of<proto::ObjectSpawn>(send);
    REQUIRE(spawns.size() == 3);
    for (const auto& s : spawns) {
        CAPTURE(s.actor);
        if (s.actor == "NormalArrow") {
            CHECK(s.state.shot_look == std::optional<std::uint8_t>(BitsOf(Element::frost) | kEdgeBit));
            const auto back = Wire(s, 1);  // (over the wire)
            CHECK(std::get<proto::ObjectSpawn>(back).state.shot_look == s.state.shot_look);
        } else {
            CHECK_FALSE(s.state.shot_look);  // (no bomb row; the made one's bits come later)
        }
    }
    send.clear();
    sync.SetShotLooks(by_kind, {{0x6000, BitsOf(Element::flame)}});  // (Flame Bloom: the Runner noted it)
    sync.Tick(kScene, 1, now + 200 * kMs, {Made(0x5000, 9.0f, "NormalArrow"), Made(0x6000, 5.5f), Made(0x6100, 7.5f)},
              none, send, copies);
    bool made_seen = false;
    for (const auto& m : Of<proto::ObjectSample>(send)) {
        if (m.state.shot_look == std::optional<std::uint8_t>(BitsOf(Element::flame))) made_seen = true;
    }
    CHECK(made_seen);

    // Another player's arrow, frost + Edge + Powder: its copy wears the three keys the arrow's user has.
    CoopSpawn::Sync other;
    std::vector<Copy> theirs;
    other.Tick(kScene, 2, now, {}, none, send, theirs);
    proto::ObjectSpawn spawn;
    spawn.id = {proto::ObjectKind::made, 1, 91u};
    spawn.actor = "NormalArrow";
    spawn.flags = proto::object_spawn::projectile;
    spawn.state.time = {now - 10'000, 0};
    spawn.state.position = proto::Vec3{1.0f, 1.0f, 1.0f};
    spawn.state.velocity = proto::Vec3{0.0f, 0.0f, 10.0f};
    spawn.state.shot_look = static_cast<std::uint8_t>(BitsOf(Element::frost) | kEdgeBit | kPowderBit);
    other.Receive(Wire(spawn, 1));
    // ... and a nut with flame (the nut's user has only the storm key: nothing).
    spawn.id = {proto::ObjectKind::made, 1, 92u};
    spawn.actor = "Item_DekuNut";
    spawn.state.shot_look = BitsOf(Element::flame);
    other.Receive(Wire(spawn, 1));
    theirs.clear();
    other.Tick(kScene, 2, now + 33 * kMs, {}, none, send, theirs);
    REQUIRE(theirs.size() == 2);
    for (const auto& c : theirs) {
        CAPTURE(c.actor);
        CHECK(c.look_keys == (c.actor == "NormalArrow" ? (kKeyFrost | kKeyEdge | kKeyPowder) : 0));
    }
}

TEST_CASE("spawn: weapon looks P5: a copy wears each of its look keys once, before its hit effect") {
    using R = FxRig;
    FxRig rig;
    std::vector<std::string> said;
    CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
    d.SetStandIns({"CoopShot_Seed", "CoopShotFx_Seed"});
    Copy copy;
    copy.key = 9;
    copy.actor = "Shootable_DekuSeed";
    copy.position = {1.0f, 2.0f, 3.0f};
    rig.MakeLive(d, copy);
    copy.look_keys = CoopWeaponLook::kKeyFrost | CoopWeaponLook::kKeyEdge;
    std::vector<std::string> keys;
    std::uint64_t ms = 50;
    d.SetInput(R::base, {copy});
    auto c = d.Step(rig.guest, false, 0, ms);
    for (int i = 0; i < 2; ++i) {  // (the second key's search follows the first one's emit at once)
        REQUIRE(c);
        REQUIRE(c->function == R::base + R::kSearch);
        CHECK(c->x[0] == R::accessor);
        char key[32]{};
        REQUIRE(rig.guest.Read(c->x[2], key, 31));
        keys.emplace_back(key);
        rig.guest.Set(c->x[1], R::found);
        c = d.Step(rig.guest, true, 1, ms);
        REQUIRE(c);
        CHECK(c->function == R::base + R::kEmit);
        CHECK(c->x[0] == R::user);
        c = d.Step(rig.guest, true, 0, ms);
    }
    CHECK_FALSE(c);
    ms += 16;
    CHECK(keys == std::vector<std::string>{"Coop_Look_Frost", "Coop_Look_Edge"});
    for (; ms < 200; ms += 16) {  // once each
        d.SetInput(R::base, {copy});
        CHECK_FALSE(d.Step(rig.guest, false, 0, ms));
    }
    CHECK(std::any_of(said.begin(), said.end(), [](const std::string& s) {
        return s.find("wears its owner's look Coop_Look_Edge") != std::string::npos;
    }));
}
