// Tests for projectiles (lichii/hook/coop_projectiles.cpp) and how the spawn
// sync, its director and the objects sync use them.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <map>
#include <ostream>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_objects_sync.h"
#include "coop_projectiles.h"
#include "coop_spawn.h"

namespace proto = coop::protocol;
namespace shots = CoopProjectiles;
using CoopSpawn::Act;
using CoopSpawn::Copy;

namespace {

constexpr std::uint64_t kMs = 1000;
const std::string kScene = "Spot_GraveYard";

CoopSpawn::Seen Made(std::uint64_t address, float x, std::string name,
                     std::optional<CoopPuppet::Mat3> rotation = std::nullopt) {
    CoopSpawn::Seen s;
    s.address = address;
    s.name = std::move(name);
    s.position = {x, 1.0f, 2.0f};
    s.rotation = rotation;
    return s;
}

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

// A turn of 90 degrees about y, as the actor holds it (rows).
constexpr CoopPuppet::Mat3 kTurned{0, 0, 1, 0, 1, 0, -1, 0, 0};

class FakeGuest : public CoopPuppet::Guest {
public:
    void Map(std::uint64_t address, std::size_t size) {
        for (std::uint64_t p = address & ~0xfffULL; p < address + size; p += 0x1000) {
            pages_[p];
        }
    }
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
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

private:
    std::map<std::uint64_t, std::array<std::uint8_t, 0x1000>> pages_;
};

} // namespace

TEST_CASE("shots: every projectile kind is known, with its cause") {
    for (const char* name : {"Item_Bomb", "Item_Bombchu", "Item_DekuNut", "Shootable_DekuSeed",
                             "NormalArrow", "Weapon_Boomerang", "Shootable_Hook",
                             "Shootable_HookLong"}) {
        CAPTURE(name);
        REQUIRE(shots::Find(name) != nullptr);
        CHECK(CoopSpawn::IsShared(name));  // the spawn sync shares the same list
    }
    CHECK(shots::Find("Enemy_Stalchild") == nullptr);
    CHECK(shots::Find("Obj_Bomb") == nullptr);  // a pickup, not a thrown bomb
    CHECK(shots::Find("Item_Bomb")->fused);
    CHECK_FALSE(shots::Find("Item_Bombchu")->fused);
    CHECK(shots::Find("Item_Bombchu")->blasts);
    CHECK(shots::Find("NormalArrow")->ballistic);
    CHECK_FALSE(shots::Find("Weapon_Boomerang")->ballistic);  // it homes: samples only

    CHECK(shots::ElementOf("Item_Arrow_Fire") == shots::Element::fire);
    CHECK(shots::ElementOf("Item_Arrow_Ice") == shots::Element::ice);
    CHECK(shots::ElementOf("Item_Arrow_Light") == shots::Element::light);
    CHECK(shots::ElementOf("Item_Arrow_Normal") == shots::Element::none);
    CHECK(shots::ElementOf("") == shots::Element::none);
    CHECK(shots::CauseOf(shots::Kind::arrow, shots::Element::fire) == proto::DamageCause::fire_arrow);
    CHECK(shots::CauseOf(shots::Kind::arrow, shots::Element::ice) == proto::DamageCause::ice_arrow);
    CHECK(shots::CauseOf(shots::Kind::arrow, shots::Element::light) == proto::DamageCause::light_arrow);
    CHECK(shots::CauseOf(shots::Kind::arrow) == proto::DamageCause::arrow);
    CHECK(shots::CauseOf(shots::Kind::bombchu) == proto::DamageCause::bomb);
    CHECK(shots::CauseOf(shots::Kind::hook_long) == proto::DamageCause::hookshot);
    CHECK(shots::CauseOf(shots::Kind::seed) == proto::DamageCause::seed);
    CHECK(std::string(shots::NameOf(shots::Kind::boomerang)) == "boomerang");
    CHECK(std::string(shots::NameOf(shots::Element::ice)) == "ice");
}

TEST_CASE("shots: a track is carried on along the velocity, with the fall the samples show") {
    shots::Track t;
    CHECK(t.Empty());
    REQUIRE(t.Add({1'000'000, {0, 10, 0}, {20, 0, 0}}));
    // No gravity known from one sample.
    CHECK(t.At(1'100'000, true)[0] == doctest::Approx(2.0f));
    CHECK(t.At(1'100'000, true)[1] == doctest::Approx(10.0f));
    // Before the sample's time: where the sample was.
    CHECK(t.At(900'000, true)[0] == doctest::Approx(0.0f));

    // Velocity y fell by 1 m/s in 100 ms: 10 m/s^2.
    REQUIRE(t.Add({1'100'000, {2, 10, 0}, {20, -1, 0}}));
    CHECK(t.Gravity() == doctest::Approx(10.0f));
    const auto at = t.At(1'200'000, true);
    CHECK(at[0] == doctest::Approx(4.0f));
    CHECK(at[1] == doctest::Approx(10.0f - 0.1f - 0.05f));
    // Not ballistic: a straight line.
    CHECK(t.At(1'200'000, false)[1] == doctest::Approx(9.9f));
    // Carried at most 250 ms: then held.
    CHECK(t.At(3'000'000, false)[0] == doctest::Approx(2.0f + 20.0f * 0.25f));

    // Older, equal and broken samples are dropped.
    CHECK_FALSE(t.Add({1'100'000, {9, 9, 9}, {}}));
    CHECK_FALSE(t.Add({1'000'000, {9, 9, 9}, {}}));
    CHECK_FALSE(t.Add({1'300'000, {NAN, 0, 0}, {}}));
    CHECK(t.Last().position[0] == doctest::Approx(2.0f));

    // Thrown upwards it slows the same way; a rise never counts as negative
    // gravity, and a huge change is capped.
    shots::Track up;
    up.Add({0, {}, {0, -5, 0}});
    up.Add({50'000, {}, {0, 5, 0}});
    CHECK(up.Gravity() == doctest::Approx(0.0f));
    up.Add({100'000, {}, {0, 1, 0}});  // 80 m/s^2
    CHECK(up.Gravity() == doctest::Approx(shots::Track::kGravityMax));
    // Two samples too close in time leave the gravity as it was.
    up.Add({110'000, {}, {0, 0, 0}});
    CHECK(up.Gravity() == doctest::Approx(shots::Track::kGravityMax));

    // Stopped where the owner said it ended: no more carrying on.
    t.Stop({7, 8, 9});
    CHECK(t.Stopped());
    CHECK(t.At(5'000'000, true)[0] == doctest::Approx(7.0f));
    CHECK(t.At(5'000'000, true)[1] == doctest::Approx(8.0f));
}

TEST_CASE("shots: a copy is shown as late as the puppet, between the owner's samples") {
    shots::Track t;
    CHECK(t.Shown(1'000'000, true)[0] == doctest::Approx(0.0f));  // nothing yet
    REQUIRE(t.Add({1'000'000, {0, 10, 0}, {30, 0, 0}}));
    // Before the first sample's time (shown 100 ms late): where it was made.
    CHECK(t.Shown(1'050'000, true)[0] == doctest::Approx(0.0f));
    REQUIRE(t.Add({1'033'000, {1, 10, 0}, {30, 0, 0}}));
    REQUIRE(t.Add({1'066'000, {2, 9.9f, 0}, {30, -3, 0}}));
    // Halfway between two samples: halfway between their places.
    const auto mid = t.Shown(1'000'000 + shots::Track::kBehindUs + 16'500, true);
    CHECK(mid[0] == doctest::Approx(0.5f));
    CHECK(mid[1] == doctest::Approx(10.0f));
    CHECK(t.Shown(1'166'000, true)[1] == doctest::Approx(9.9f));
    // Past the newest: carried on from it as At() does.
    CHECK(t.Shown(1'266'000, false)[0] == doctest::Approx(t.At(1'166'000, false)[0]));

    // A hit: the copy goes on to where it struck, a walk after the last
    // sample, and stays there.
    t.Stop({2.5f, 9.8f, 0});
    const std::uint64_t stop = 1'066'000 + shots::Track::kStopAfterUs;
    CHECK(t.Shown(stop + shots::Track::kBehindUs, true)[0] == doctest::Approx(2.5f));
    CHECK(t.Shown(5'000'000, true)[0] == doctest::Approx(2.5f));
    CHECK(t.Shown(1'066'000 + shots::Track::kBehindUs, true)[0] == doctest::Approx(2.0f));
    // A later sample takes the place of the made-up stop.
    REQUIRE(t.Add({1'200'000, {4, 9, 0}, {}}));
    CHECK_FALSE(t.Stopped());
    CHECK(t.Shown(1'200'000 + shots::Track::kBehindUs, true)[0] == doctest::Approx(4.0f));
    CHECK(t.Shown(1'133'000 + shots::Track::kBehindUs, true)[0] == doctest::Approx(3.0f));
}

TEST_CASE("shots: over a slow line a copy is shown as late as its shooter's puppet (#239)") {
    // At 300 ms ping the owner's samples come ~300 ms old: shown 100 ms late the copy was always past the
    // newest one (carried on, held, then jumped at each sample). Shown at the shooter's delay it stays between two.
    shots::Track t;
    for (std::uint64_t i = 0; i <= 10; ++i) {
        REQUIRE(t.Add({1'000'000 + i * 33'000, {static_cast<float>(i), 10, 0}, {30, 0, 0}}));
    }
    constexpr std::uint64_t kSlow = 350'000;
    // The newest sample is at 1.33 s; at 1.6 s it is 270 ms old. Halfway between samples 7 and 8:
    const auto at = t.Shown(1'000'000 + 7 * 33'000 + 16'500 + kSlow, true, kSlow);
    CHECK(at[0] == doctest::Approx(7.5f));
    // The default stays the LAN's 100 ms.
    CHECK(t.Shown(1'000'000 + 3 * 33'000 + shots::Track::kBehindUs, true)[0] == doctest::Approx(3.0f));
}

TEST_CASE("shots: a copy flies in even steps where carrying on stepped") {
    // The owner's seed flies at 30 m/s along x. Its game moves it 30 times
    // a second; the owner walks 60 times a second and sends a sample at most
    // each 33 ms, with the velocity from the change since the walk before:
    // 0 or 60 m/s by turns. This screen draws 60 frames a second and gets
    // each sample at once (no delay).
    constexpr std::uint64_t kWalk = 16'667;
    const auto place = [](std::uint64_t us) {
        return 30.0f * float(us / 33'334) * 0.033334f;  // the game's frame
    };
    shots::Track fresh;  // fed as the samples come
    std::uint64_t sent = 0;
    float before = 0.0f, old_at = 0.0f, new_at = 0.0f;
    float old_short = 1e9f, old_long = 0.0f, new_short = 1e9f, new_long = 0.0f;
    for (std::uint64_t walk = 1; walk <= 40; ++walk) {
        const std::uint64_t us = walk * kWalk;
        const float x = place(us);
        if (walk == 1 || us - sent >= 33'000) {
            fresh.Add({us, {x, 0, 0}, {(x - before) / (kWalk / 1e6f), 0, 0}});
            sent = us;
        }
        before = x;
        const float o = fresh.At(us, false)[0];
        const float n = fresh.Shown(us, false)[0];
        if (walk > 12) {  // the shot is under way (shown 100 ms late)
            old_short = std::min(old_short, o - old_at);
            old_long = std::max(old_long, o - old_at);
            new_short = std::min(new_short, n - new_at);
            new_long = std::max(new_long, n - new_at);
        }
        old_at = o;
        new_at = n;
    }
    // 30 m/s is 0.5 m a frame. Carried on from the latest sample it stood
    // still or jumped; between the samples it moves the same each frame.
    CHECK((old_short < 0.1f || old_long > 0.9f));
    CHECK(new_short > 0.4f);
    CHECK(new_long < 0.6f);
}

TEST_CASE("shots: the fuse is learnt from our own bombs") {
    shots::FuseClock f;
    CHECK_FALSE(f.Fuse());
    CHECK_FALSE(f.Left(0));
    f.Lived(100'000);      // the help-box bomb: not a fuse
    f.Lived(60'000'000);   // something odd
    CHECK_FALSE(f.Fuse());
    f.Lived(3'000'000);
    CHECK(*f.Fuse() == 3'000'000);
    f.Lived(3'200'000);
    f.Lived(9'000'000);  // held under water? one odd life does not move it far
    CHECK(*f.Fuse() == 3'200'000);
    CHECK(*f.Left(1'200'000) == doctest::Approx(2.0f));
    CHECK_FALSE(f.Left(3'200'000));
    for (int i = 0; i < 10; ++i) {
        f.Lived(4'000'000);
    }
    CHECK(*f.Fuse() == 4'000'000);  // only the last kKeep count
}

TEST_CASE("shots: why an owner's projectile left the list") {
    using R = proto::RemoveReason;
    CHECK(shots::GoneReason(*shots::Find("Item_Bomb"), 3'000'000, 0) == R::exploded);
    CHECK(shots::GoneReason(*shots::Find("Item_Bomb"), 100'000, 0) == R::gone);
    CHECK(shots::GoneReason(*shots::Find("Item_Bombchu"), 2'000'000, 8) == R::exploded);
    CHECK(shots::GoneReason(*shots::Find("NormalArrow"), 400'000, 30) == R::hit);
    CHECK(shots::GoneReason(*shots::Find("NormalArrow"), 9'000'000, 0) == R::gone);  // stuck, then gone
    CHECK(shots::GoneReason(*shots::Find("Shootable_DekuSeed"), 300'000, 20) == R::hit);
    CHECK(shots::GoneReason(*shots::Find("Weapon_Boomerang"), 2'000'000, 15) == R::gone);  // caught
    CHECK(shots::GoneReason(*shots::Find("Shootable_Hook"), 900'000, 10) == R::gone);
    // #248: a nut bursts where it stops, slowed by its bounce or not: hit, so the copies burst too.
    CHECK(shots::GoneReason(*shots::Find("Item_DekuNut"), 300'000, 0.5f) == R::hit);
    CHECK(shots::GoneReason(*shots::Find("Item_DekuNut"), 300'000, 12) == R::hit);
}

TEST_CASE("shots: a bomb's moment on the server clock") {
    CHECK(*shots::BlowAt(1'000'000, 2.5f) == 3'500'000);
    CHECK_FALSE(shots::BlowAt(1'000'000, std::nullopt));
    CHECK_FALSE(shots::BlowAt(1'000'000, 0.0f));
    CHECK_FALSE(shots::BlowAt(1'000'000, -1.0f));
    CHECK_FALSE(shots::BlowAt(1'000'000, NAN));
    CHECK_FALSE(shots::BlowAt(1'000'000, 60.0f));
}

TEST_CASE("shots: a copy's blast covers drops near it in place and time") {
    shots::Blasts b;
    b.Add({0, 0, 0}, 10'000'000);
    CHECK(b.Near({3, 0, 3}, 10'500'000));
    CHECK(b.Near({0, 0, 0}, 9'900'000));  // read just before: clocks and walks
    CHECK_FALSE(b.Near({0, 0, 0}, 9'000'000));
    CHECK_FALSE(b.Near({0, 0, 0}, 11'300'000));
    CHECK_FALSE(b.Near({7, 0, 0}, 10'100'000));
    for (int i = 0; i < 40; ++i) {
        b.Add({100.0f + i, 0, 0}, 20'000'000);
    }
    CHECK(b.Size() == shots::Blasts::kKeep);
    CHECK_FALSE(b.Near({0, 0, 0}, 10'100'000));  // the oldest went
    b.Reset();
    CHECK(b.Size() == 0);
}

TEST_CASE("shots: our arrow is sent turned, a fast one gone was a hit") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Made(0x6000, 0.0f, "NormalArrow", kTurned)}, none, send, copies);
    auto spawns = Of<proto::ObjectSpawn>(send);
    REQUIRE(spawns.size() == 1);
    REQUIRE(spawns[0].state.rotation);
    CHECK_FALSE(spawns[0].state.fuse);  // not a bomb
    // The quaternion goes back to the same turn.
    const auto m = CoopPuppet::QuatToMatrix(*spawns[0].state.rotation);
    for (std::size_t i = 0; i < 9; ++i) {
        CHECK(m[i] == doctest::Approx(kTurned[i]).epsilon(1e-4));
    }
    CHECK(proto::encode(spawns[0]));

    send.clear();
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Made(0x6000, 1.0f, "NormalArrow", kTurned)}, none, send, copies);
    auto samples = Of<proto::ObjectSample>(send);
    REQUIRE(samples.size() == 1);
    CHECK(samples[0].state.rotation);
    CHECK(proto::encode(samples[0]));

    send.clear();
    sync.Tick(kScene, 1, now + 33 * kMs, {}, none, send, copies);
    sync.Tick(kScene, 1, now + 66 * kMs, {}, none, send, copies);
    const auto removes = Of<proto::ObjectRemove>(send);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].reason == proto::RemoveReason::hit);  // 30 m/s when it went
}

TEST_CASE("shots: once our bomb went off, the next one carries its fuse") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    // The first bomb: no fuse known.
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Made(0x6000, 0.0f, "Item_Bomb")}, none, send, copies);
    REQUIRE(Of<proto::ObjectSpawn>(send).size() == 1);
    CHECK_FALSE(Of<proto::ObjectSpawn>(send)[0].state.fuse);
    // It lasts 3 s and goes off.
    now += 3'000 * kMs;
    sync.Tick(kScene, 1, now, {Made(0x6000, 0.0f, "Item_Bomb")}, none, send, copies);
    sync.Tick(kScene, 1, now + 33 * kMs, {}, none, send, copies);
    sync.Tick(kScene, 1, now + 66 * kMs, {}, none, send, copies);
    REQUIRE(sync.Fuse().Fuse());
    CHECK(*sync.Fuse().Fuse() == 3'066'000);

    // The second one says how long it has left, at the spawn and in samples.
    send.clear();
    now += 1'000 * kMs;
    sync.Tick(kScene, 1, now, {Made(0x7000, 0.0f, "Item_Bomb")}, none, send, copies);
    auto spawns = Of<proto::ObjectSpawn>(send);
    REQUIRE(spawns.size() == 1);
    REQUIRE(spawns[0].state.fuse);
    CHECK(*spawns[0].state.fuse == doctest::Approx(3.066f));
    send.clear();
    now += 1'000 * kMs;
    sync.Tick(kScene, 1, now, {Made(0x7000, 2.0f, "Item_Bomb")}, none, send, copies);
    auto samples = Of<proto::ObjectSample>(send);
    REQUIRE(samples.size() == 1);
    REQUIRE(samples[0].state.fuse);
    CHECK(*samples[0].state.fuse == doctest::Approx(2.066f));
    CHECK(proto::encode(samples[0]));
}

TEST_CASE("shots: a bomb copy goes off at the owner's fuse, before its remove") {
    shots::TheBlasts().Reset();
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    std::map<std::uint64_t, std::uint64_t> live;
    std::uint64_t now = 10'000'000;
    sync.Tick(kScene, 2, now, {}, live, send, copies);

    proto::ObjectSpawn spawn;
    spawn.id = {proto::ObjectKind::made, 1, 5};
    spawn.actor = "Item_Bomb";
    spawn.flags = proto::object_spawn::projectile;
    spawn.state.time = {now, 0};
    spawn.state.position = proto::Vec3{4.0f, 0.0f, 0.0f};
    spawn.state.velocity = proto::Vec3{};
    spawn.state.rotation = proto::Quat{0, 0, 0, 1};
    spawn.state.fuse = 3.0f;
    sync.Receive(Wire(spawn, 1));
    now += 50 * kMs;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].act == Act::show);
    CHECK(copies[0].setter);
    REQUIRE(copies[0].rotation);
    CHECK((*copies[0].rotation)[0] == doctest::Approx(1.0f));
    live[copies[0].key] = 0x9000;

    // A sample says 1 s is left (a held bomb's fuse still burns).
    proto::ObjectSample sample;
    sample.id = spawn.id;
    sample.state.time = {now + 1'950 * kMs, 1};
    sample.state.position = proto::Vec3{6.0f, 0.0f, 0.0f};
    sample.state.fuse = 1.0f;
    sync.Receive(Wire(sample, 1));
    copies.clear();
    now += 1'960 * kMs;
    sync.Tick(kScene, 2, now, {Made(0x9000, 6.0f, "Item_Bomb")}, live, send, copies);
    CHECK(copies[0].act == Act::show);

    // At the owner's moment, with no remove yet: it goes off here too, and
    // its blast is noted for the objects sync.
    copies.clear();
    now += 1'000 * kMs;
    sync.Tick(kScene, 2, now, {Made(0x9000, 6.0f, "Item_Bomb")}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].act == Act::explode);
    CHECK(sync.BlownOnTime() == 1);
    CHECK(shots::TheBlasts().Near({6.0f, 0.0f, 0.0f}, now + 100 * kMs));

    // The owner's remove comes later: still exploded, counted once.
    proto::ObjectRemove remove;
    remove.id = spawn.id;
    remove.reason = proto::RemoveReason::exploded;
    remove.position = {6.0f, 0.0f, 0.0f};
    sync.Receive(Wire(remove, 1));
    copies.clear();
    now += 60 * kMs;
    sync.Tick(kScene, 2, now, {Made(0x9000, 6.0f, "Item_Bomb")}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].act == Act::explode);
    CHECK(sync.BlownOnTime() == 1);
    CHECK(shots::TheBlasts().Size() == 1);
    CHECK(send.empty());
    shots::TheBlasts().Reset();
}

TEST_CASE("shots: an arrow copy flies the owner's arc on the server clock") {
    CoopSpawn::Sync sync;
    sync.SetImpacts(false);  // the copy alone here (impacts: their own test)
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> live;
    std::uint64_t now = 10'000'000;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    proto::ObjectSpawn spawn;
    spawn.id = {proto::ObjectKind::made, 1, 9};
    spawn.actor = "NormalArrow";
    spawn.state.time = {now, 0};
    spawn.state.position = proto::Vec3{0.0f, 5.0f, 0.0f};
    spawn.state.velocity = proto::Vec3{30.0f, 0.0f, 0.0f};
    sync.Receive(Wire(spawn, 1));
    proto::ObjectSample sample;
    sample.id = spawn.id;
    sample.state.time = {now + 100 * kMs, 1};
    sample.state.position = proto::Vec3{3.0f, 5.0f, 0.0f};
    sample.state.velocity = proto::Vec3{30.0f, -2.0f, 0.0f};  // 20 m/s^2 down
    sync.Receive(Wire(sample, 1));
    // Shown 100 ms late on the server clock (as the puppet): 60 of the
    // 100 ms from the spawn to the sample.
    now += 160 * kMs;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].position[0] == doctest::Approx(3.0f * 0.6f));
    CHECK(copies[0].position[1] == doctest::Approx(5.0f));
    // No newer sample: 60 ms past it (shown late), carried on along the arc.
    copies.clear();
    now += 100 * kMs;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].position[0] == doctest::Approx(3.0f + 30.0f * 0.06f));
    CHECK(copies[0].position[1] == doctest::Approx(5.0f - 2.0f * 0.06f - 0.5f * 20.0f * 0.06f * 0.06f));
    CHECK_FALSE(copies[0].rotation);  // none sent: the create's default

    // It hit something: the copy stops there, sticks a moment (issue 166)
    // and goes.
    proto::ObjectRemove remove;
    remove.id = spawn.id;
    remove.reason = proto::RemoveReason::hit;
    remove.position = {5.0f, 4.8f, 0.0f};
    sync.Receive(Wire(remove, 1));
    copies.clear();
    sync.Tick(kScene, 2, now + 33 * kMs, {}, live, send, copies);
    REQUIRE(copies.size() == 1);  // (no actor is made for the effect: the copy plays it)
    CHECK(copies[0].act == Act::show);
    CHECK(copies[0].position[0] == doctest::Approx(5.0f));
    CHECK(sync.Landed() == 1);
    CHECK(copies[0].effect.empty());  // (not shown at the spot yet)
    CHECK_FALSE(copies[0].real);
    // Held its full time after it is shown reaching the spot (100 ms late).
    copies.clear();
    const std::uint64_t got = now + 33 * kMs;
    const std::uint64_t hold = shots::LandHoldUs(shots::Kind::arrow) + shots::Track::kBehindUs;
    sync.Tick(kScene, 2, got + hold - kMs, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].act == Act::show);
    // Issue 166: at the spot the copy itself plays the arrow's own hit effect (the director emits it once).
    CHECK(copies[0].effect == "Hit_AdditionalAttacker");
    // ... and the wall-hit sound on its own sound user (the stand-in's ReactionHit).
    CHECK(copies[0].sound == "Hit_Bow_Arrow");
    CHECK_FALSE(copies[0].real);
    CHECK(sync.HitEffects() == 1);
    CHECK(shots::HitEffect(shots::Kind::seed) == "Hit_AdditionalAttacker");
    CHECK(shots::HitEffect(shots::Kind::bomb).empty());
    CHECK(shots::HitSound(shots::Kind::seed) == "Hit_SlingShot_Bullet");
    CHECK(shots::HitSound(shots::Kind::arrow) == "Hit_Bow_Arrow");
    CHECK(shots::HitSound(shots::Kind::bomb).empty());
    copies.clear();
    sync.Tick(kScene, 2, got + hold, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].act == Act::remove);
    CHECK(copies[0].position[0] == doctest::Approx(5.0f));
    CHECK(sync.Landed() == 1);  // counted once
}

TEST_CASE("shots: a nut copy bursts where the owner's nut burst (#248)") {
    CoopSpawn::Sync sync;
    sync.SetImpacts(false);
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> live;
    std::uint64_t now = 10'000'000;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    proto::ObjectSpawn spawn;
    spawn.id = {proto::ObjectKind::made, 1, 11};
    spawn.actor = "Item_DekuNut";
    spawn.state.time = {now, 0};
    spawn.state.position = proto::Vec3{0.0f, 1.0f, 0.0f};
    spawn.state.velocity = proto::Vec3{10.0f, 0.0f, 0.0f};
    sync.Receive(Wire(spawn, 1));
    now += 50 * kMs;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    // The owner's nut burst after its bounce, slow: the sender's reason is hit now.
    proto::ObjectRemove remove;
    remove.id = spawn.id;
    remove.reason = shots::GoneReason(*shots::Find("Item_DekuNut"), 300'000, 0.5f);
    remove.position = {2.0f, 0.0f, 0.0f};
    sync.Receive(Wire(remove, 1));
    const std::uint64_t got = now + 33 * kMs;
    copies.clear();
    sync.Tick(kScene, 2, got, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].act == Act::show);  // not deleted at the remove (the old bug)
    CHECK(copies[0].effect.empty());    // not at the spot yet (shown kBehindUs late)
    // Shown reaching the spot: it plays the nut's own burst there, once.
    copies.clear();
    sync.Tick(kScene, 2, got + shots::Track::kBehindUs, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].act == Act::show);
    CHECK(copies[0].position[0] == doctest::Approx(2.0f));
    CHECK(copies[0].effect == "Chemical_Light");
    CHECK(copies[0].sound == "Chemical_Light");  // (its AI plays the key on both users)
    CHECK(sync.HitEffects() == 1);
    // Then gone, as on the owner's screen.
    copies.clear();
    sync.Tick(kScene, 2, got + shots::Track::kBehindUs + shots::LandHoldUs(shots::Kind::nut), {}, live, send,
              copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].act == Act::remove);
    CHECK(sync.HitEffects() == 1);  // counted once
    CHECK(shots::HitEffect(shots::Kind::nut) == "Chemical_Light");
    // Caught or reeled in, never burst: no end effect for the boomerang and the hook tips.
    CHECK(shots::HitEffect(shots::Kind::boomerang).empty());
    CHECK(shots::HitEffect(shots::Kind::hook).empty());
    CHECK(shots::HitEffect(shots::Kind::hook_long).empty());
    CHECK(shots::HitSound(shots::Kind::nut) == "Chemical_Light");
    CHECK(shots::HitSound(shots::Kind::boomerang).empty());
    CHECK(shots::HitSound(shots::Kind::hook).empty());
    CHECK(shots::HitSound(shots::Kind::hook_long).empty());
}

TEST_CASE("shots: a bounce is a turn of over 45 degrees at speed") {
    CHECK(shots::Bounced({20, 0, 0}, {-15, 2, 0}));   // off a wall
    CHECK(shots::Bounced({10, -10, 0}, {10, 8, 0}));  // off the floor
    CHECK_FALSE(shots::Bounced({20, 0, 0}, {19, -3, 0}));  // its arc
    CHECK_FALSE(shots::Bounced({20, 0, 0}, {0, 0, 0}));    // stopped: no bounce
    CHECK_FALSE(shots::Bounced({1, 0, 0}, {-1, 0, 0}));    // too slow to tell
    CHECK_FALSE(shots::Bounced({0, 0, 0}, {30, 0, 0}));    // the shot itself
    CHECK(shots::LandHoldUs(shots::Kind::seed) > 0);
    CHECK(shots::LandHoldUs(shots::Kind::arrow) > shots::LandHoldUs(shots::Kind::seed));
    CHECK(shots::LandHoldUs(shots::Kind::nut) > 0);  // #248: it bursts there, then goes
    CHECK(shots::LandHoldUs(shots::Kind::bomb) == 0);

    // A copy's track keeps its fall across a bounce: the turn is no gravity.
    shots::Track t;
    t.Add({0, {0, 5, 0}, {20, 0, 0}});
    t.Add({100'000, {2, 5, 0}, {20, -1, 0}});
    CHECK(t.Gravity() == doctest::Approx(10.0f));
    t.Add({150'000, {3, 5, 0}, {-15, -1.5f, 0}});  // off a wall
    CHECK(t.Gravity() == doctest::Approx(10.0f));
}

TEST_CASE("shots: our seed's bounce is sent at once, and the log counts it") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> none;
    std::uint64_t now = 1'000'000;
    sync.Tick(kScene, 1, now, {}, none, send, copies);
    now += 33 * kMs;
    sync.Tick(kScene, 1, now, {Made(0x7000, 0.0f, "Shootable_DekuSeed")}, none, send, copies);
    REQUIRE(Of<proto::ObjectSpawn>(send).size() == 1);
    // Flying at 30 m/s along x, one sample each 33 ms.
    float x = 0.0f;
    for (int i = 0; i < 2; ++i) {
        send.clear();
        now += 33 * kMs;
        x += 1.0f;
        sync.Tick(kScene, 1, now, {Made(0x7000, x, "Shootable_DekuSeed")}, none, send, copies);
        CHECK(Of<proto::ObjectSample>(send).size() == 1);
    }
    // Next frame (16 ms, under the 33 ms gap) it came back off a wall: sent
    // now, not a sample later.
    send.clear();
    now += 16 * kMs;
    x -= 0.4f;
    sync.Tick(kScene, 1, now, {Made(0x7000, x, "Shootable_DekuSeed")}, none, send, copies);
    auto samples = Of<proto::ObjectSample>(send);
    REQUIRE(samples.size() == 1);
    CHECK((*samples[0].state.velocity)[0] < 0.0f);
    // Straight on again 16 ms later: the usual gap holds.
    send.clear();
    now += 16 * kMs;
    x -= 0.4f;
    sync.Tick(kScene, 1, now, {Made(0x7000, x, "Shootable_DekuSeed")}, none, send, copies);
    CHECK(Of<proto::ObjectSample>(send).empty());

    send.clear();
    sync.Tick(kScene, 1, now + 33 * kMs, {}, none, send, copies);
    sync.Tick(kScene, 1, now + 66 * kMs, {}, none, send, copies);
    REQUIRE(sync.Flights().size() == 1);
    CHECK(sync.Flights()[0].bounces == 1);
    CHECK(Of<proto::ObjectRemove>(send).size() == 1);
}

// Issue 166, the test route (LICHII_COOP_SHOT_EFFECTS=real): the game's own shot made at the spot. It is
// on our own actor list as a seed or an arrow, and must never be sent as a shot of this game's.
TEST_CASE("shots: the game's own shot made for a hit effect is never taken for a shot of ours") {
    for (const std::string actor : {"Shootable_DekuSeed", "NormalArrow"}) {
        CoopSpawn::Sync sync;
        sync.SetHitEffects(CoopSpawn::Sync::HitEffectMode::real);
        sync.SetImpacts(false);  // (the hook's default: no impact actors beside it)
        std::vector<proto::Message> send;
        std::vector<Copy> copies;
        std::map<std::uint64_t, std::uint64_t> live;
        std::uint64_t now = 10'000'000;
        sync.Tick(kScene, 2, now, {}, live, send, copies);
        proto::ObjectSpawn spawn;
        spawn.id = {proto::ObjectKind::made, 1, 77};
        spawn.actor = actor;
        spawn.state.time = {now, 0};
        spawn.state.position = proto::Vec3{0.0f, 5.0f, 0.0f};
        spawn.state.velocity = proto::Vec3{40.0f, 0.0f, 0.0f};
        sync.Receive(Wire(spawn, 1));
        now += 33 * kMs;
        copies.clear();
        sync.Tick(kScene, 2, now, {}, live, send, copies);
        REQUIRE(copies.size() == 1);
        // The director made the copy (a stand-in: not on the shared names' list) and reported it, so the
        // copy record has its actor and cannot claim another one by place.
        live[copies[0].key] = 0x8800;
        proto::ObjectRemove remove;
        remove.id = spawn.id;
        remove.reason = proto::RemoveReason::hit;
        remove.position = {4.0f, 5.0f, 0.0f};
        sync.Receive(Wire(remove, 1));
        now += 33 * kMs;
        copies.clear();
        sync.Tick(kScene, 2, now, {}, live, send, copies);
        // With the copy, the game's own shot is asked for at the spot, ahead of the moment.
        REQUIRE(copies.size() == 2);
        CHECK(copies[1].actor == actor);
        CHECK(copies[1].real);  // never the pack's stand-in
        CHECK_FALSE(copies[1].place);
        CHECK(copies[1].position[0] == doctest::Approx(4.0f));
        CHECK(copies[1].effect.empty());
        CHECK(sync.HitEffects() == 1);
        const std::uint64_t got = now;
        // It shows up on our own list at the spot before the director reports it: claimed by its place.
        CoopSpawn::Seen made;
        made.address = 0x9900;
        made.name = actor;
        made.position = {4.0f, 5.0f, 0.0f};
        send.clear();
        copies.clear();
        now += 16 * kMs;
        sync.Tick(kScene, 2, now, {made}, live, send, copies);
        CHECK(Of<proto::ObjectSpawn>(send).empty());
        CHECK(sync.Mine() == 0);
        // The copy reaches the spot: the effect is asked for on it now.
        copies.clear();
        sync.Tick(kScene, 2, got + shots::Track::kBehindUs, {made}, live, send, copies);
        REQUIRE(copies.size() == 2);
        CHECK(copies[1].effect == "Hit_AdditionalAttacker");
        CHECK(Of<proto::ObjectSpawn>(send).empty());
        // A second one of that name far from the spot is a shot of this game's, as ever.
        CoopSpawn::Seen ours = made;
        ours.address = 0xa000;
        ours.position = {40.0f, 5.0f, 0.0f};
        copies.clear();
        sync.Tick(kScene, 2, got + shots::Track::kBehindUs + 16 * kMs, {made, ours}, live, send, copies);
        CHECK(Of<proto::ObjectSpawn>(send).size() == 1);
        // Its short life over: no longer asked for (the director deletes it).
        copies.clear();
        sync.Tick(kScene, 2, got + shots::Track::kBehindUs + shots::kImpactLifeUs, {made, ours}, live, send, copies);
        for (const Copy& c : copies) {
            CHECK_FALSE(c.real);
        }
    }
}

TEST_CASE("shots: a new scene drops the game's own shots made for hit effects") {
    CoopSpawn::Sync sync;
    sync.SetHitEffects(CoopSpawn::Sync::HitEffectMode::real);
    sync.SetImpacts(false);  // (the hook's default: no impact actors beside it)
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> live;
    std::uint64_t now = 10'000'000;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    proto::ObjectSpawn spawn;
    spawn.id = {proto::ObjectKind::made, 1, 78};
    spawn.actor = "Shootable_DekuSeed";
    spawn.state.time = {now, 0};
    spawn.state.position = proto::Vec3{0.0f, 5.0f, 0.0f};
    sync.Receive(Wire(spawn, 1));
    proto::ObjectRemove remove;
    remove.id = spawn.id;
    remove.reason = proto::RemoveReason::hit;
    remove.position = {4.0f, 5.0f, 0.0f};
    sync.Receive(Wire(remove, 1));
    now += 33 * kMs;
    copies.clear();
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    CHECK(std::any_of(copies.begin(), copies.end(), [](const Copy& c) { return c.real; }));
    // Another scene: nothing of the old one is asked for.
    copies.clear();
    sync.Tick("Another_Scene", 2, now + 16 * kMs, {}, live, send, copies);
    CHECK(copies.empty());
    sync.Reset();
    copies.clear();
    sync.Tick(kScene, 2, now + 33 * kMs, {}, live, send, copies);
    CHECK(copies.empty());
}

TEST_CASE("shots: rapid hits keep at most kMaxImpacts impact actors, the newest (issue 166)") {
    CoopSpawn::Sync sync;
    sync.SetHitEffects(CoopSpawn::Sync::HitEffectMode::off);  // (the earlier way alone: LICHII_COOP_SHOT_IMPACTS=1)
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> live;
    std::uint64_t now = 10'000'000;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    // Five seeds that all hit, one walk apart: ten impacts asked for.
    for (std::uint64_t value = 1; value <= 5; ++value) {
        proto::ObjectSpawn spawn;
        spawn.id = {proto::ObjectKind::made, 1, value};
        spawn.actor = "Shootable_DekuSeed";
        spawn.state.time = {now, 0};
        spawn.state.position = proto::Vec3{0.0f, 5.0f, static_cast<float>(value)};
        spawn.state.velocity = proto::Vec3{40.0f, 0.0f, 0.0f};
        sync.Receive(Wire(spawn, 1));
        proto::ObjectRemove remove;
        remove.id = spawn.id;
        remove.reason = proto::RemoveReason::hit;
        remove.position = {4.0f, 5.0f, static_cast<float>(value)};
        sync.Receive(Wire(remove, 1));
        now += 10 * kMs;
        copies.clear();
        sync.Tick(kScene, 2, now, {}, live, send, copies);  // taken in
        now += shots::Track::kBehindUs;
        copies.clear();
        sync.Tick(kScene, 2, now, {}, live, send, copies);  // the copy reaches the spot
        std::size_t count = 0;
        for (const Copy& c : copies) {
            if (shots::IsImpact(c.actor)) {
                ++count;
            }
        }
        CHECK(count <= shots::kMaxImpacts);
    }
    CHECK(sync.Impacts() == 10);  // all asked for; only the newest kept
    std::vector<Copy> kept;
    for (const Copy& c : copies) {
        if (shots::IsImpact(c.actor)) {
            kept.push_back(c);
        }
    }
    REQUIRE(kept.size() == shots::kMaxImpacts);
    for (const Copy& c : kept) {
        CHECK(c.position[2] >= 4.0f);  // the last two seeds' sparks and sounds
    }
    // And all gone once their short life is over.
    copies.clear();
    sync.Tick(kScene, 2, now + shots::kImpactLifeUs, {}, live, send, copies);
    for (const Copy& c : copies) {
        CHECK_FALSE(shots::IsImpact(c.actor));
    }
}

TEST_CASE("shots: where a seed copy lands, its spark and sound are made once (issue 166)") {
    // Double parentheses: compared as a bool, so doctest never prints the vectors.
    CHECK((shots::ImpactActors(shots::Kind::seed) ==
           std::vector<std::string_view>{"CoopHit_SeedSpark", "CoopHit_SeedSound"}));
    CHECK((shots::ImpactActors(shots::Kind::arrow) ==
           std::vector<std::string_view>{"CoopHit_Arrow", "CoopHit_ArrowSound"}));
    CHECK(shots::ImpactActors(shots::Kind::nut).empty());
    CHECK(shots::ImpactActors(shots::Kind::bomb).empty());
    CHECK(shots::IsImpact("CoopHit_ArrowSound"));
    CHECK_FALSE(shots::IsImpact("CoopShot_Seed"));

    for (const bool on : {true, false}) {
        CoopSpawn::Sync sync;
        sync.SetImpacts(on);
        sync.SetHitEffects(CoopSpawn::Sync::HitEffectMode::off);  // (the earlier way alone)
        std::vector<proto::Message> send;
        std::vector<Copy> copies;
        const std::map<std::uint64_t, std::uint64_t> live;
        std::uint64_t now = 10'000'000;
        sync.Tick(kScene, 2, now, {}, live, send, copies);
        auto shoot = [&](std::uint64_t value, proto::RemoveReason reason) {
            proto::ObjectSpawn spawn;
            spawn.id = {proto::ObjectKind::made, 1, value};
            spawn.actor = "Shootable_DekuSeed";
            spawn.state.time = {now, 0};
            spawn.state.position = proto::Vec3{0.0f, 5.0f, 0.0f};
            spawn.state.velocity = proto::Vec3{40.0f, 0.0f, 0.0f};
            sync.Receive(Wire(spawn, 1));
            proto::ObjectRemove remove;
            remove.id = spawn.id;
            remove.reason = reason;
            remove.position = {4.0f, 5.0f, 0.0f};
            sync.Receive(Wire(remove, 1));
        };
        shoot(1, proto::RemoveReason::hit);
        shoot(2, proto::RemoveReason::gone);  // no spark for a shot that hit nothing
        now += 100 * kMs;
        const std::uint64_t got = now;
        copies.clear();
        sync.Tick(kScene, 2, now, {}, live, send, copies);
        CHECK(copies.size() == 2);  // the copy is shown 100 ms late: not there yet
        CHECK(sync.Impacts() == 0);

        auto impacts = [&] {
            std::vector<Copy> out;
            for (const Copy& c : copies) {
                if (shots::IsImpact(c.actor)) {
                    out.push_back(c);
                }
            }
            return out;
        };
        copies.clear();
        sync.Tick(kScene, 2, got + shots::Track::kBehindUs, {}, live, send, copies);
        auto made = impacts();
        if (!on) {
            CHECK(made.empty());
            CHECK(sync.Impacts() == 0);
            continue;
        }
        REQUIRE(made.size() == 2);
        CHECK(made[0].actor == "CoopHit_SeedSpark");
        CHECK(made[1].actor == "CoopHit_SeedSound");
        for (const Copy& c : made) {
            CHECK(c.act == Act::show);
            CHECK_FALSE(c.place);  // made there and left alone
            CHECK_FALSE(c.setter);
            CHECK(c.position[0] == doctest::Approx(4.0f));
            CHECK(c.position[1] == doctest::Approx(5.0f));
        }
        CHECK(made[0].key != made[1].key);
        CHECK(sync.Impacts() == 2);

        // Kept (same keys) while the seed copy goes, then dropped: deleted.
        copies.clear();
        sync.Tick(kScene, 2, got + shots::Track::kBehindUs + shots::LandHoldUs(shots::Kind::seed), {},
                  live, send, copies);
        auto later = impacts();
        REQUIRE(later.size() == 2);
        CHECK(later[0].key == made[0].key);
        CHECK(sync.Impacts() == 2);  // asked for once
        copies.clear();
        sync.Tick(kScene, 2, got + shots::Track::kBehindUs + shots::kImpactLifeUs, {}, live, send, copies);
        CHECK(impacts().empty());
        CHECK(sync.Impacts() == 2);
    }
}

TEST_CASE("shots: a seed copy is seen landing where the owner's hit, a gone one goes after its flight") {
    CoopSpawn::Sync sync;
    sync.SetImpacts(false);  // the copies alone here (impacts: their own test)
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> live;
    std::uint64_t now = 10'000'000;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    auto shoot = [&](std::uint64_t value, proto::RemoveReason reason) {
        proto::ObjectSpawn spawn;
        spawn.id = {proto::ObjectKind::made, 1, value};
        spawn.actor = "Shootable_DekuSeed";
        spawn.state.time = {now, 0};
        spawn.state.position = proto::Vec3{0.0f, 5.0f, 0.0f};
        spawn.state.velocity = proto::Vec3{40.0f, 0.0f, 0.0f};
        sync.Receive(Wire(spawn, 1));
        proto::ObjectRemove remove;
        remove.id = spawn.id;
        remove.reason = reason;
        remove.position = {4.0f, 5.0f, 0.0f};
        sync.Receive(Wire(remove, 1));
    };
    shoot(1, proto::RemoveReason::hit);
    shoot(2, proto::RemoveReason::gone);
    copies.clear();
    now += 100 * kMs;
    const std::uint64_t got = now;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    REQUIRE(copies.size() == 2);
    // Keyed in the order made: the hit one first. Shown 100 ms late, both
    // are still at the start of their flight.
    CHECK(copies[0].act == Act::show);
    CHECK(copies[0].position[0] == doctest::Approx(0.0f));
    CHECK(copies[1].act == Act::show);
    CHECK(sync.Landed() == 1);

    // Shown reaching the end: the hit one at the spot (not carried on past
    // it), the gone one goes.
    copies.clear();
    sync.Tick(kScene, 2, got + shots::Track::kBehindUs + 33 * kMs, {}, live, send, copies);
    REQUIRE(copies.size() == 2);
    CHECK(copies[0].act == Act::show);
    CHECK(copies[0].position[0] == doctest::Approx(4.0f));
    CHECK(copies[1].act == Act::remove);

    copies.clear();
    sync.Tick(kScene, 2, got + shots::Track::kBehindUs + shots::LandHoldUs(shots::Kind::seed), {},
              live, send, copies);
    REQUIRE(copies.size() == 2);
    CHECK(copies[0].act == Act::remove);
    CHECK(copies[0].position[0] == doctest::Approx(4.0f));
}

TEST_CASE("shots: a nut copy that hit something reaches the spot before it goes") {
    // Before, its copy was removed as the remove came, while shown 100 ms
    // late it was still in flight. #248: it then bursts there for its land
    // hold (the nut's own Chemical_Light) before it goes.
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    const std::map<std::uint64_t, std::uint64_t> live;
    shots::TheShotHits().Reset();
    const std::uint64_t t0 = 10'000'000;
    sync.Tick(kScene, 2, t0, {}, live, send, copies);
    proto::ObjectSpawn spawn;
    spawn.id = {proto::ObjectKind::made, 1, 31};
    spawn.actor = "Item_DekuNut";
    spawn.state.time = {t0, 0};
    spawn.state.position = proto::Vec3{0.0f, 1.0f, 0.0f};
    spawn.state.velocity = proto::Vec3{30.0f, 0.0f, 0.0f};
    sync.Receive(Wire(spawn, 1));
    proto::ObjectSample sample;
    sample.id = spawn.id;
    sample.state.time = {t0 + 33 * kMs, 1};
    sample.state.position = proto::Vec3{1.0f, 1.0f, 0.0f};
    sample.state.velocity = proto::Vec3{30.0f, 0.0f, 0.0f};
    sync.Receive(Wire(sample, 1));
    proto::ObjectRemove remove;
    remove.id = spawn.id;
    remove.reason = proto::RemoveReason::hit;
    remove.position = {2.0f, 1.0f, 0.0f};
    sync.Receive(Wire(remove, 1));
    const std::uint64_t got = t0 + 70 * kMs;  // a walk after its last sample, and the net
    sync.Tick(kScene, 2, got, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].act == Act::show);
    CHECK(copies[0].position[0] < 1.0f);  // still in flight here
    copies.clear();
    sync.Tick(kScene, 2, got + shots::Track::kBehindUs - kMs, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].act == Act::show);
    CHECK(copies[0].position[0] == doctest::Approx(2.0f));  // at the wall
    copies.clear();
    sync.Tick(kScene, 2, got + shots::Track::kBehindUs, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].act == Act::show);  // reached the spot: it bursts there
    CHECK(copies[0].position[0] == doctest::Approx(2.0f));
    CHECK(copies[0].effect == "Chemical_Light");
    // ai-stuns: where another player's shot hit here is kept: a stun beside it is that player's, not ours.
    CHECK(shots::TheShotHits().Size() == 1);
    CHECK(shots::TheShotHits().Near({2.0f, 1.0f, 0.0f}, got + shots::Track::kBehindUs + 100 * kMs));
    copies.clear();
    sync.Tick(kScene, 2, got + shots::Track::kBehindUs + shots::LandHoldUs(shots::Kind::nut), {}, live, send,
              copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].act == Act::remove);
    CHECK(shots::TheShotHits().Size() == 1);  // once
    shots::TheShotHits().Reset();
}

TEST_CASE("shots: a bomb copy that went off by itself is noted as a blast") {
    shots::TheBlasts().Reset();
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    std::map<std::uint64_t, std::uint64_t> live;
    std::uint64_t now = 10'000'000;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    proto::ObjectSpawn spawn;
    spawn.id = {proto::ObjectKind::made, 1, 6};
    spawn.actor = "Item_Bombchu";
    spawn.state.time = {now, 0};
    spawn.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
    sync.Receive(Wire(spawn, 1));
    now += 33 * kMs;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    live[copies[0].key] = 0x9000;
    now += 33 * kMs;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    CHECK(shots::TheBlasts().Size() == 0);
    // The director lost it: our bombchu hit something here.
    live.clear();
    now += 33 * kMs;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    CHECK(shots::TheBlasts().Size() == 1);
    CHECK(shots::TheBlasts().Near({1.0f, 0.0f, 0.0f}, now));
    // Once only.
    sync.Tick(kScene, 2, now + 33 * kMs, {}, live, send, copies);
    CHECK(shots::TheBlasts().Size() == 1);
    shots::TheBlasts().Reset();
}

TEST_CASE("shots: the director writes a copy's turn and calls the game's setter") {
    namespace addr = CoopPuppet::addr;
    constexpr std::uint64_t base = 0x8000000;
    constexpr std::uint64_t manager = 0x20000000;
    constexpr std::uint64_t block = 0x30000000;
    constexpr std::uint64_t actor = 0x40000000;
    constexpr std::uint64_t request = 0x50000000;
    constexpr std::uint64_t vtable = 0x9000000;  // inside main
    FakeGuest guest;
    guest.Map(base + addr::kActorManagerPtr, 8);
    guest.Map(base + addr::kGotCreateDefault, 8);
    guest.Set(base + addr::kActorManagerPtr, manager);
    guest.Set(base + addr::kGotCreateDefault, std::uint64_t{0x1234});
    guest.Map(block, CoopSpawn::Director::kSlots * CoopSpawn::Director::kSlotSize);
    guest.Map(actor, 0x600);
    guest.Map(request, 0x10);
    guest.Map(vtable, 0x400);
    guest.Set(actor, vtable);
    guest.Set(vtable + 0x218, base + 0x4c6580);
    guest.Set(actor + addr::kActorState, std::uint32_t{addr::kStatePresent});

    CoopSpawn::Director d;
    Copy copy;
    copy.key = 1;
    copy.actor = "Item_DekuNut";  // seeds, arrows and hook tips are stand-ins (no setter)
    copy.position = {1.0f, 2.0f, 3.0f};
    copy.rotation = kTurned;
    copy.setter = true;
    d.SetInput(base, {copy});

    auto c = d.Step(guest, false, 0, 0);
    REQUIRE(c);
    CHECK(c->function == base + addr::kMalloc);
    c = d.Step(guest, true, block, 0);
    REQUIRE(c);
    CHECK(c->function == base + addr::kCreate);
    // Created facing the owner's way.
    std::array<float, 9> made{};
    REQUIRE(guest.Read(c->x[2] + 0x0c, made.data(), sizeof(made)));
    CHECK(made == kTurned);
    const std::uint64_t handle = c->x[3];
    CHECK_FALSE(d.Step(guest, true, 0, 0));
    guest.Set(handle, request);
    guest.Set(request, std::uint32_t{addr::kRequestReady});
    c = d.Step(guest, false, 0, 16);
    REQUIRE(c);
    CHECK(c->function == base + addr::kTakeCreated);
    CHECK_FALSE(d.Step(guest, true, actor, 16));

    // Live: place and turn written as one block, then the setter.
    copy.position = {5.0f, 6.0f, 7.0f};
    d.SetInput(base, {copy});
    c = d.Step(guest, false, 0, 33);
    REQUIRE(c);
    CHECK(c->function == base + 0x4c6580);
    CHECK(c->x[0] == actor);
    CHECK(c->x[1] == 0);
    CHECK(guest.Get<float>(actor + addr::kActorPosition) == doctest::Approx(5.0f));
    std::array<float, 9> turn{};
    REQUIRE(guest.Read(actor + addr::kActorRotation, turn.data(), sizeof(turn)));
    CHECK(turn == kTurned);
    CHECK_FALSE(d.Step(guest, true, 0, 33));  // one setter a copy a frame

    // A vtable whose slot points outside main gets no call.
    guest.Set(vtable + 0x218, std::uint64_t{0x1000});
    CHECK_FALSE(d.Step(guest, false, 0, 50));
    // Setter off: none either.
    guest.Set(vtable + 0x218, base + 0x4c6580);
    copy.setter = false;
    d.SetInput(base, {copy});
    CHECK_FALSE(d.Step(guest, false, 0, 66));
}

namespace {

CoopObjects::Seen Enemy(std::uint64_t address, std::int32_t life, float x = 0.0f) {
    CoopObjects::Seen s;
    s.address = address;
    s.name = "Enemy_Stalchild";
    s.hash = 0x11;
    s.life = proto::ObjectLife{life, 8};
    s.position = {x, 0.0f, 0.0f};
    return s;
}

struct ObjStep {
    std::vector<proto::Message> send;
    std::vector<CoopObjects::LifeWrite> writes;
};

ObjStep Tick(CoopObjects::Sync& sync, std::uint64_t now, std::int32_t life, std::uint8_t self) {
    ObjStep step;
    sync.Tick(kScene, self, now, {Enemy(0x100, life)}, step.send, step.writes);
    return step;
}

} // namespace

TEST_CASE("shots: a copy bomb's blast on an enemy copy is not sent to the owner") {
    shots::Blasts blasts;
    CoopObjects::Sync sync;
    sync.SetBlastNear([&](const proto::Vec3& at, std::uint64_t now) { return blasts.Near(at, now); });
    Tick(sync, 0, 8, 2);
    const proto::ObjectId id = *sync.IdOf(0x100);
    sync.Receive(proto::ObjectOwner{id, 1, 0, 0});
    Tick(sync, 10 * kMs, 8, 2);

    // Player 1's bomb copy went off here beside it: the drop is the owner's
    // own bomb's hit, which its game deals itself.
    blasts.Add({2.0f, 0.0f, 0.0f}, 20 * kMs);
    Tick(sync, 40 * kMs, 6, 2);
    auto step = Tick(sync, 200 * kMs, 6, 2);
    CHECK(Of<proto::Damage>(step.send).empty());
    CHECK(sync.BlastDrops() == 1);

    // A sword hit later, with no blast near: sent as before.
    Tick(sync, 3'000 * kMs, 5, 2);
    step = Tick(sync, 3'200 * kMs, 5, 2);
    const auto damage = Of<proto::Damage>(step.send);
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].amount == 1);
}

TEST_CASE("shots: the owner takes a hit once when a copy bomb and the DAMAGE both bring it") {
    shots::Blasts blasts;
    CoopObjects::Sync sync;
    sync.SetBlastNear([&](const proto::Vec3& at, std::uint64_t now) { return blasts.Near(at, now); });
    Tick(sync, 0, 8, 1);
    const proto::ObjectId id = *sync.IdOf(0x100);
    sync.Receive(proto::ObjectOwner{id, 1, 0, 0});
    Tick(sync, 10 * kMs, 8, 1);

    // Player 2 threw a bomb at our enemy: our copy of it went off and took 2.
    blasts.Add({0.0f, 0.0f, 0.0f}, 20 * kMs);
    Tick(sync, 40 * kMs, 6, 1);
    CHECK(sync.BlastDrops() == 1);

    // Then player 2's DAMAGE for the same bomb comes: already taken.
    proto::Damage d;
    d.player_number = 2;
    d.id = id;
    d.amount = 2;
    sync.Receive(d);
    auto step = Tick(sync, 120 * kMs, 6, 1);
    CHECK(step.writes.empty());

    // A bigger DAMAGE than the credit left: only the rest is taken.
    blasts.Add({0.0f, 0.0f, 0.0f}, 500 * kMs);
    Tick(sync, 520 * kMs, 5, 1);
    d.amount = 3;
    sync.Receive(d);
    step = Tick(sync, 600 * kMs, 5, 1);
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 3);

    // The credit runs out after 2 s: a later DAMAGE is taken whole.
    blasts.Add({0.0f, 0.0f, 0.0f}, 3'000 * kMs);
    Tick(sync, 3'020 * kMs, 2, 1);
    d.amount = 1;
    sync.Receive(d);
    step = Tick(sync, 6'000 * kMs, 2, 1);
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 1);
}

TEST_CASE("shots: a copy blast after the thrower's DAMAGE is no hit of ours (an enemy is not written up)") {
    shots::Blasts blasts;
    CoopObjects::Sync sync;
    sync.SetBlastNear([&](const proto::Vec3& at, std::uint64_t now) { return blasts.Near(at, now); });
    Tick(sync, 0, 8, 1);
    const proto::ObjectId id = *sync.IdOf(0x100);
    sync.Receive(proto::ObjectOwner{id, 1, 0, 0});
    Tick(sync, 10 * kMs, 8, 1);

    // Player 2's first bomb (no fuse known): its DAMAGE comes first.
    proto::Damage d;
    d.player_number = 2;
    d.id = id;
    d.amount = 2;
    sync.Receive(d);
    auto step = Tick(sync, 50 * kMs, 8, 1);
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 6);
    Tick(sync, 60 * kMs, 6, 1);

    // Then our copy goes off at the remove and the game takes 2 again.
    blasts.Add({0.0f, 0.0f, 0.0f}, 120 * kMs);
    step = Tick(sync, 140 * kMs, 4, 1);
    CHECK(step.writes.empty());  // an enemy keeps what its game took (the native rule): never written back up
    CHECK(sync.BlastDrops() == 1);
    // Nothing is left as credit: the next DAMAGE is taken whole.
    Tick(sync, 160 * kMs, 4, 1);
    d.amount = 1;
    sync.Receive(d);
    step = Tick(sync, 200 * kMs, 4, 1);
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 3);
}

TEST_CASE("shots: a bomb copy the owner removed as gone is no blast") {
    shots::TheBlasts().Reset();
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<Copy> copies;
    std::map<std::uint64_t, std::uint64_t> live;
    std::uint64_t now = 10'000'000;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    proto::ObjectSpawn spawn;
    spawn.id = {proto::ObjectKind::made, 1, 7};
    spawn.actor = "Item_Bomb";
    spawn.state.time = {now, 0};
    spawn.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
    sync.Receive(Wire(spawn, 1));
    now += 33 * kMs;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    live[copies[0].key] = 0x9000;
    now += 33 * kMs;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    // The help-box bomb: gone within a second; the director deletes ours.
    proto::ObjectRemove remove;
    remove.id = spawn.id;
    remove.reason = proto::RemoveReason::gone;
    remove.position = {1.0f, 0.0f, 0.0f};
    sync.Receive(Wire(remove, 1));
    copies.clear();
    now += 33 * kMs;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].act == Act::show);  // shown to its end first (100 ms late)
    copies.clear();
    now += shots::Track::kBehindUs;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].act == Act::remove);
    live.clear();
    now += 33 * kMs;
    sync.Tick(kScene, 2, now, {}, live, send, copies);
    CHECK(shots::TheBlasts().Size() == 0);
}

// Issue 169: a bomb in its owner's hands.
TEST_CASE("shots: a bomb over Link, moving with him, is in his hands") {
    const proto::Vec3 link{10.0f, 0.0f, 5.0f};
    CHECK(shots::InHands({10.2f, 1.3f, 5.1f}, link, 0.0f));    // over a child's head
    CHECK(shots::InHands({10.0f, 2.2f, 5.0f}, link, 1.0f));    // an adult's raised arms
    CHECK_FALSE(shots::InHands({10.0f, 0.1f, 5.0f}, link, 0.0f));  // at his feet
    CHECK_FALSE(shots::InHands({11.5f, 1.3f, 5.0f}, link, 0.0f));  // beside him
    CHECK_FALSE(shots::InHands({10.0f, 3.5f, 5.0f}, link, 0.0f));  // thrown up high
    CHECK_FALSE(shots::InHands({10.2f, 1.3f, 5.1f}, link, 8.0f));  // flying past
    CHECK_FALSE(shots::InHands({NAN, 1.3f, 5.1f}, link, 0.0f));
    CHECK(shots::HeldByAnimation("Lifted") == true);
    CHECK(shots::HeldByAnimation("Thrown") == false);
    CHECK_FALSE(shots::HeldByAnimation("Bomb_Blink").has_value());
}

TEST_CASE("shots: a held bomb's path is read between two samples, never carried on") {
    shots::HeldPath path;
    CHECK(path.Empty());
    path.Add({1'000'000, {0.0f, 1.0f, 0.0f}, {}});
    path.Add({1'100'000, {1.0f, 1.0f, 0.0f}, {}});
    path.Add({1'050'000, {9.0f, 9.0f, 9.0f}, {}});  // older: dropped
    path.Add({1'200'000, {NAN, 1.0f, 0.0f}, {}});   // not finite: dropped
    CHECK(path.At(900'000)[0] == doctest::Approx(0.0f));
    CHECK(path.At(1'050'000)[0] == doctest::Approx(0.5f));
    CHECK(path.At(1'500'000)[0] == doctest::Approx(1.0f));
    for (std::uint64_t t = 2'000'000; t < 2'000'000 + (shots::HeldPath::kKeep + 4) * 33'000; t += 33'000) {
        path.Add({t, {float(t) / 1e6f, 1.0f, 0.0f}, {}});
    }
    CHECK(path.At(0)[0] > 2.0f);  // only the newest kKeep are kept
    path.Clear();
    CHECK(path.Empty());
}

TEST_CASE("shots: issue 133, our own hit on a copy beside a copy bomb's blast is still sent") {
    shots::Blasts blasts;
    CoopObjects::Sync sync;
    sync.SetBlastNear([&](const proto::Vec3& at, std::uint64_t now) { return blasts.Near(at, now); });
    Tick(sync, 0, 8, 2);
    const proto::ObjectId id = *sync.IdOf(0x100);
    sync.Receive(proto::ObjectOwner{id, 1, 0, 0});
    Tick(sync, 10 * kMs, 8, 2);

    // Player 1's bomb copy went off beside it, but the enemy's own hit record names our Link: our hit.
    blasts.Add({2.0f, 0.0f, 0.0f}, 20 * kMs);
    std::vector<proto::Message> send;
    std::vector<CoopObjects::LifeWrite> writes;
    CoopObjects::Seen hit = Enemy(0x100, 8);
    hit.hit_ours = true;
    sync.Tick(kScene, 2, 30 * kMs, {hit}, send, writes);
    Tick(sync, 40 * kMs, 6, 2);
    auto step = Tick(sync, 200 * kMs, 6, 2);
    const auto damage = Of<proto::Damage>(step.send);
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].amount == 2);
    CHECK(sync.BlastDrops() == 0);

    // A hit record naming someone else (not ours): the blast's, as before.
    blasts.Add({2.0f, 0.0f, 0.0f}, 3'000 * kMs);
    hit = Enemy(0x100, 6);
    hit.hit_ours = false;
    sync.Tick(kScene, 2, 3'010 * kMs, {hit}, send, writes);
    Tick(sync, 3'020 * kMs, 4, 2);
    step = Tick(sync, 3'200 * kMs, 4, 2);
    CHECK(Of<proto::Damage>(step.send).empty());
    CHECK(sync.BlastDrops() == 1);
}

TEST_CASE("shots: issue 133, a hit counts as ours from our Link or our own projectile, also just after it went") {
    shots::OwnShots own;
    const std::uint64_t link = 0x5000;
    CHECK(shots::HitIsOurs(link, link, own, 0));
    CHECK_FALSE(shots::HitIsOurs(0, link, own, 0));
    CHECK_FALSE(shots::HitIsOurs(0x7000, link, own, 0));
    own.Note(0x7000, 1'000'000);  // our seed
    CHECK(shots::HitIsOurs(0x7000, link, own, 1'000'000 + shots::OwnShots::kKeepUs));
    CHECK_FALSE(shots::HitIsOurs(0x7000, link, own, 1'000'001 + shots::OwnShots::kKeepUs));
    CHECK_FALSE(shots::HitIsOurs(0x7100, link, own, 1'000'000));  // a copy's, or another actor's
    own.Note(0x7000, 5'000'000);  // seen again: kept from then
    CHECK(shots::HitIsOurs(0x7000, link, own, 6'000'000));
    for (std::uint64_t a = 1; a <= shots::OwnShots::kKeep; ++a) {
        own.Note(0x9000 + a, 6'000'000);
    }
    CHECK_FALSE(own.Was(0x7000, 6'000'000));  // the oldest went first
    own.Reset();
    CHECK_FALSE(own.Was(0x9001 + 1, 6'000'000));
}

TEST_CASE("shots: PvP gap 8, our shot's address names its made object, a blast, or our cast") {
    shots::OwnShots own;
    const proto::ObjectId arrow{proto::ObjectKind::made, 1, 41};
    own.Note(0x7000, 1'000'000, shots::OwnShots::Shot{arrow, false, false, 2});
    own.Note(0x7100, 1'000'000, shots::OwnShots::Shot{proto::ObjectId{proto::ObjectKind::made, 1, 42}, true, false, 7});
    own.Note(0x7200, 1'000'000, shots::OwnShots::Shot{std::nullopt, false, true, 0});  // Din's Fire's dome
    const auto a = own.Find(0x7000, 1'500'000);
    REQUIRE(a);
    CHECK(a->made == arrow);
    CHECK_FALSE(a->blast);
    CHECK(a->cause == static_cast<std::uint8_t>(proto::DamageCause::arrow));
    const auto b = own.Find(0x7100, 1'500'000);
    REQUIRE(b);
    CHECK(b->blast);
    const auto c = own.Find(0x7200, 1'500'000);
    REQUIRE(c);
    CHECK(c->cast);
    CHECK_FALSE(c->made);
    // A cast is no projectile: issue 133's whose-hit for enemies is as before.
    CHECK_FALSE(own.Was(0x7200, 1'500'000));
    CHECK(own.Was(0x7000, 1'500'000));
    CHECK_FALSE(own.Find(0x7000, 1'000'001 + shots::OwnShots::kKeepUs));
    CHECK_FALSE(own.Find(0x7300, 1'500'000));
    CHECK_FALSE(own.Find(0, 1'500'000));
    own.Note(0x7400, 2'000'000);  // the old call: a projectile with no id
    const auto d = own.Find(0x7400, 2'000'000);
    REQUIRE(d);
    CHECK_FALSE(d->made);
    CHECK_FALSE(d->cast);
}

TEST_CASE("shots: design-pvp-nut-stun fact 16, the newest of our nuts names the nut flash's strike") {
    shots::OwnShots own;
    const auto nut_cause = static_cast<std::uint8_t>(proto::DamageCause::nut);
    const auto arrow_cause = static_cast<std::uint8_t>(proto::DamageCause::arrow);
    CHECK(shots::CauseOf(shots::Kind::nut) == proto::DamageCause::nut);
    CHECK_FALSE(own.NewestOf(nut_cause, 1'000'000));  // none thrown
    const proto::ObjectId nut1{proto::ObjectKind::made, 1, 40};
    const proto::ObjectId nut2{proto::ObjectKind::made, 1, 41};
    own.Note(0x7000, 1'000'000, shots::OwnShots::Shot{nut1, false, false, nut_cause});
    own.Note(0x7100, 1'100'000, shots::OwnShots::Shot{proto::ObjectId{proto::ObjectKind::made, 1, 50}, false, false,
                                                      arrow_cause});
    own.Note(0x7200, 1'200'000, shots::OwnShots::Shot{nut2, false, false, nut_cause});
    own.Note(0x7300, 1'300'000, shots::OwnShots::Shot{std::nullopt, false, false, nut_cause});  // no id: never named
    const auto n = own.NewestOf(nut_cause, 1'400'000);
    REQUIRE(n);
    CHECK(n->made == nut2);
    // The spawn sync notes a nut every frame it lives: the one noted last is the newest.
    own.Note(0x7000, 1'500'000, shots::OwnShots::Shot{nut1, false, false, nut_cause});
    CHECK(own.NewestOf(nut_cause, 1'500'000)->made == nut1);
    // Kept as Find keeps it (kKeepUs after it was last seen), then nothing.
    CHECK(own.NewestOf(nut_cause, 1'500'000 + shots::OwnShots::kKeepUs));
    CHECK_FALSE(own.NewestOf(nut_cause, 1'500'001 + shots::OwnShots::kKeepUs));
    CHECK_FALSE(own.NewestOf(0, 1'500'000));
    // An arrow's hit word is one for every element: the newest of any of them, with its own cause.
    const proto::ObjectId fire{proto::ObjectKind::made, 1, 51};
    const auto fire_cause = static_cast<std::uint8_t>(proto::DamageCause::fire_arrow);
    const std::uint32_t arrows = 1u << arrow_cause | 1u << fire_cause;
    CHECK(own.NewestIn(arrows, 1'500'000)->cause == arrow_cause);
    own.Note(0x7400, 1'450'000, shots::OwnShots::Shot{fire, false, false, fire_cause});
    CHECK(own.NewestIn(arrows, 1'500'000)->made == fire);
    CHECK(own.NewestIn(arrows, 1'500'000)->cause == fire_cause);
    CHECK_FALSE(own.NewestIn(0, 1'500'000));
}

TEST_CASE("objects: issue 133, a lifeless enemy's death here is a kill only when it is ours") {
    using CoopObjects::LifelessKillHere;
    CHECK(LifelessKillHere("Enemy_Scrub_Deku_Leaf", true, false, true, "Wait", false));
    CHECK(LifelessKillHere("Enemy_Tailpasaran", true, false, true, "", false));
    CHECK_FALSE(LifelessKillHere("Enemy_Tailpasaran", true, true, true, "", false));     // its life falls: hits go
    CHECK_FALSE(LifelessKillHere("Enemy_Tailpasaran", true, false, false, "", false));   // no death of its own here
    CHECK_FALSE(LifelessKillHere("Enemy_Tailpasaran", true, false, true, "Die", false)); // the owner's death
    CHECK_FALSE(LifelessKillHere("Enemy_Tailpasaran", true, false, true, "", true));     // the owner said dead
    CHECK_FALSE(LifelessKillHere("Obj_Pot", false, false, true, "", false));             // not an enemy
    CHECK_FALSE(LifelessKillHere("Enemy_DungeonBoss_Gohma", true, false, true, "", false));
}

namespace {

CoopObjects::Seen Lifeless(std::uint64_t address, const char* animation) {
    CoopObjects::Seen s;
    s.address = address;
    s.name = "Enemy_Tailpasaran";
    s.hash = 0x22;
    s.position = {0.0f, 0.0f, 0.0f};
    s.animation = proto::Animation{animation, 0.0f, 1.0f};
    return s;
}

} // namespace

TEST_CASE("objects: issue 133, a lifeless enemy's copy that died here sends the kill and its owner says it dead") {
    // The hitter (player 2): its copy of player 1's enemy plays its own death, then leaves the walk.
    CoopObjects::Sync hitter;
    std::vector<proto::Message> send;
    std::vector<CoopObjects::LifeWrite> writes;
    hitter.Tick(kScene, 2, 0, {Lifeless(0x200, "Wait")}, send, writes);
    const proto::ObjectId id = *hitter.IdOf(0x200);
    hitter.Receive(proto::ObjectOwner{id, 1, 0, 0});
    hitter.Tick(kScene, 2, 10 * kMs, {Lifeless(0x200, "Wait")}, send, writes);
    hitter.Tick(kScene, 2, 100 * kMs, {Lifeless(0x200, "Dead_Fall")}, send, writes);
    send.clear();
    for (std::uint64_t t = 200; t <= 400; t += 100) {
        hitter.Tick(kScene, 2, t * kMs, {}, send, writes);
    }
    const auto damage = Of<proto::Damage>(send);
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].id == id);
    CHECK(damage[0].amount == 1);
    CHECK(damage[0].cause == static_cast<std::uint8_t>(proto::DamageCause::killed));

    // A copy that only left (no death of its own here) sends nothing.
    CoopObjects::Sync other;
    other.Tick(kScene, 2, 0, {Lifeless(0x200, "Wait")}, send, writes);
    other.Receive(proto::ObjectOwner{id, 1, 0, 0});
    other.Tick(kScene, 2, 10 * kMs, {Lifeless(0x200, "Wait")}, send, writes);
    send.clear();
    for (std::uint64_t t = 200; t <= 400; t += 100) {
        other.Tick(kScene, 2, t * kMs, {}, send, writes);
    }
    CHECK(Of<proto::Damage>(send).empty());

    // The owner (player 1): the kill comes for its enemy with no life to read: said dead to everyone.
    CoopObjects::Sync owner;
    owner.Tick(kScene, 1, 0, {Lifeless(0x200, "Wait")}, send, writes);
    owner.Receive(proto::ObjectOwner{id, 1, 0, 0});
    owner.Tick(kScene, 1, 10 * kMs, {Lifeless(0x200, "Wait")}, send, writes);
    proto::Damage kill = damage[0];
    kill.player_number = 2;
    owner.Receive(kill);
    send.clear();
    owner.Tick(kScene, 1, 50 * kMs, {Lifeless(0x200, "Wait")}, send, writes);
    const auto removes = Of<proto::ObjectRemove>(send);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].id == id);
    CHECK(removes[0].reason == proto::RemoveReason::dead);

    // Any other DAMAGE on it (no kill) changes nothing.
    CoopObjects::Sync plain;
    plain.Tick(kScene, 1, 0, {Lifeless(0x200, "Wait")}, send, writes);
    plain.Receive(proto::ObjectOwner{id, 1, 0, 0});
    plain.Tick(kScene, 1, 10 * kMs, {Lifeless(0x200, "Wait")}, send, writes);
    kill.cause = static_cast<std::uint8_t>(proto::DamageCause::sword);
    plain.Receive(kill);
    send.clear();
    plain.Tick(kScene, 1, 50 * kMs, {Lifeless(0x200, "Wait")}, send, writes);
    CHECK(Of<proto::ObjectRemove>(send).empty());
}

TEST_CASE("objects: row 175, a Poe sister's painting that died here sends the kill at once and keeps its own death") {
    using CoopObjects::PictureDeathHere;
    CHECK(PictureDeathHere("Enemy_GhostPicturePerformer_Poe_Amy", false, true, "Pct_Die", "Pct_Wait"));
    CHECK_FALSE(PictureDeathHere("Enemy_GhostPicturePerformer_Poe_Amy", false, false, "Pct_Die", "Pct_Wait"));  // ours
    CHECK_FALSE(PictureDeathHere("Enemy_GhostPicturePerformer_Poe_Amy", false, true, "Pct_Die", "Pct_Die"));  // owner's
    CHECK_FALSE(PictureDeathHere("Enemy_GhostPicturePerformer_Poe_Amy", false, true, "Pct_Wait", "Pct_Wait"));
    CHECK_FALSE(PictureDeathHere("Enemy_GhostPicturePerformer_Poe_Amy", true, true, "Pct_Die", "Pct_Wait"));  // a life
    CHECK_FALSE(PictureDeathHere("Enemy_GhostPicturePerformer_PhantomGanon", false, true, "Die", "Wait"));  // the boss's
    CHECK_FALSE(PictureDeathHere("Enemy_Tailpasaran", false, true, "Die", "Wait"));  // issue 133's (on leaving)

    const auto painting = [](const char* animation) {
        CoopObjects::Seen s;
        s.address = 0x300;
        s.name = "Enemy_GhostPicturePerformer_Poe_Amy";
        s.hash = 0x29b1;
        s.position = {66.66f, 119.18f, 0.43f};
        s.animation = proto::Animation{animation, 0.0f, 1.0f};
        return s;
    };
    // The hitter (player 1): its copy of player 2's painting dies here and stays in the walk.
    CoopObjects::Sync hitter;
    std::vector<proto::Message> send;
    std::vector<CoopObjects::LifeWrite> writes;
    hitter.Tick(kScene, 1, 0, {painting("Pct_Wait")}, send, writes);
    const proto::ObjectId id = *hitter.IdOf(0x300);
    hitter.Receive(proto::ObjectOwner{id, 2, 0, 0});
    hitter.Tick(kScene, 1, 10 * kMs, {painting("Pct_Wait")}, send, writes);
    send.clear();
    for (std::uint64_t t = 100; t <= 400; t += 100) {
        hitter.Tick(kScene, 1, t * kMs, {painting("Pct_Die")}, send, writes);
    }
    const auto damage = Of<proto::Damage>(send);
    REQUIRE(damage.size() == 1);  // once, while it is still in the walk
    CHECK(damage[0].id == id);
    CHECK(damage[0].cause == static_cast<std::uint8_t>(proto::DamageCause::killed));

    // Run 20261119-232719: an owner's play already on its way cut our death off: its own death is played again,
    // over what it shows now, and no more once it shows its death.
    hitter.Tick(kScene, 1, 450 * kMs, {painting("Pct_Wait")}, send, writes);
    std::vector<CoopObjects::PlayWish> plays;
    hitter.Plays(460 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].address == 0x300);
    CHECK(plays[0].name == "Pct_Die");
    CHECK(plays[0].frame == 0.0f);
    hitter.Tick(kScene, 1, 470 * kMs, {painting("Pct_Die")}, send, writes);
    plays.clear();
    hitter.Plays(480 * kMs, plays);
    CHECK(plays.empty());
    // Review of bd5fab5c: played again once. What it shows after that death (its end, inside kPictureReplayUs) is
    // its own: no second replay.
    hitter.Tick(kScene, 1, 490 * kMs, {painting("Pct_Wait")}, send, writes);
    plays.clear();
    hitter.Plays(500 * kMs, plays);
    CHECK(plays.empty());
    send.clear();

    // The owner says it dead: ours is not deleted (its own death runs the room logic here).
    proto::ObjectRemove dead;
    dead.id = id;
    dead.player_number = 2;
    dead.reason = proto::RemoveReason::dead;
    hitter.Receive(dead);
    send.clear();
    for (std::uint64_t t = 500; t <= 5000; t += 500) {
        hitter.Tick(kScene, 1, t * kMs, {painting("Pct_Die")}, send, writes);
        CHECK(hitter.Removes().empty());
    }
    CHECK(Of<proto::Damage>(send).empty());  // no second kill
    // ...nor when it leaves the walk after its death.
    for (std::uint64_t t = 5500; t <= 6000; t += 100) {
        hitter.Tick(kScene, 1, t * kMs, {}, send, writes);
    }
    CHECK(Of<proto::Damage>(send).empty());
}

TEST_CASE("objects: fix-forest-painting-enemies-0144, a painting killed in another game dies here by its own death") {
    using CoopObjects::IsPicturePerformer;
    CHECK(IsPicturePerformer("Enemy_GhostPicturePerformer_Poe_Beth"));
    CHECK(IsPicturePerformer("Enemy_GhostPicturePerformer_Poe_Joelle"));
    CHECK_FALSE(IsPicturePerformer("Enemy_GhostPicturePerformer_PhantomGanon"));  // the boss's fight
    CHECK_FALSE(IsPicturePerformer("Enemy_Poe_Beth"));                            // the sister out of it

    const auto painting = [](const char* animation) {
        CoopObjects::Seen s;
        s.address = 0x300;
        s.name = "Enemy_GhostPicturePerformer_Poe_Beth";
        s.hash = 0xfa5d;
        s.position = {34.26f, 137.42f, -60.40f};
        s.animation = proto::Animation{animation, 0.0f, 1.0f};
        return s;
    };
    std::vector<proto::Message> send;
    std::vector<CoopObjects::LifeWrite> writes;

    // A copy (player 1 here) of player 2's painting; player 2's arrow kills it there.
    CoopObjects::Sync copy;
    copy.Tick(kScene, 1, 0, {painting("Pct_Wait")}, send, writes);
    const proto::ObjectId id = *copy.IdOf(0x300);
    copy.Receive(proto::ObjectOwner{id, 2, 0, 0});
    copy.Tick(kScene, 1, 10 * kMs, {painting("Pct_Wait")}, send, writes);
    proto::ObjectRemove dead;
    dead.id = id;
    dead.player_number = 2;
    dead.reason = proto::RemoveReason::dead;
    copy.Receive(dead);
    copy.Tick(kScene, 1, 100 * kMs, {painting("Pct_Wait")}, send, writes);
    std::vector<CoopObjects::PlayWish> plays;
    copy.Plays(110 * kMs, plays);
    REQUIRE(plays.size() == 1);  // its own death, over what it shows (before: deleted 3 s on, no death here)
    CHECK(plays[0].address == 0x300);
    CHECK(plays[0].name == "Pct_Die");
    CHECK(plays[0].frame == 0.0f);
    copy.Tick(kScene, 1, 200 * kMs, {painting("Pct_Die")}, send, writes);
    plays.clear();
    copy.Plays(210 * kMs, plays);
    CHECK(plays.empty());  // it shows its death: played once
    for (std::uint64_t t = 500; t <= 9500; t += 500) {
        copy.Tick(kScene, 1, t * kMs, {painting("Pct_Die")}, send, writes);
        CHECK(copy.Removes().empty());  // its own death ends it, not the 3 s delete
    }
    CHECK(Of<proto::Damage>(send).empty());  // no kill sent back
    copy.Tick(kScene, 1, 10200 * kMs, {painting("Pct_Die")}, send, writes);
    CHECK(copy.Removes().size() == 1);  // still here past kPictureDeathGraceUs: the fallback delete

    // The owner (player 1 here) of a painting player 3's arrow killed in player 3's game: said dead to all, and our
    // own one dies by its own death too (before: only player 3's room went on).
    CoopObjects::Sync owner;
    send.clear();
    owner.Tick(kScene, 1, 0, {painting("Pct_Wait")}, send, writes);
    const proto::ObjectId mine = *owner.IdOf(0x300);
    owner.Receive(proto::ObjectOwner{mine, 1, 0, 0});
    owner.Tick(kScene, 1, 10 * kMs, {painting("Pct_Wait")}, send, writes);
    send.clear();
    proto::Damage kill;
    kill.id = mine;
    kill.amount = 1;
    kill.player_number = 3;
    kill.cause = static_cast<std::uint8_t>(proto::DamageCause::killed);
    owner.Receive(kill);
    owner.Tick(kScene, 1, 100 * kMs, {painting("Pct_Wait")}, send, writes);
    const auto said = Of<proto::ObjectRemove>(send);
    REQUIRE(said.size() == 1);
    CHECK(said[0].reason == proto::RemoveReason::dead);
    plays.clear();
    owner.Plays(110 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Pct_Die");
    for (std::uint64_t t = 500; t <= 3500; t += 500) {
        owner.Tick(kScene, 1, t * kMs, {painting("Pct_Die")}, send, writes);
        CHECK(owner.Removes().empty());
    }
}

TEST_CASE("objects: row 175, a play never covers the copy's own death or a boss copy's own stun in slot 0") {
    using CoopObjects::CoversOwnReaction;
    using CoopObjects::DeathReadFromAnimation;
    CoopObjects::PlayWish wish;
    wish.name = "Pct_Wait";
    wish.keep_own_death = true;
    CHECK(CoversOwnReaction(wish, "Pct_Die"));        // runs 20261120-142219, -135153: our hit's death, kept
    CHECK_FALSE(CoversOwnReaction(wish, "Pct_Wait"));  // nothing of its own
    CHECK_FALSE(CoversOwnReaction(wish, ""));
    wish.name = "Pct_Die";
    CHECK_FALSE(CoversOwnReaction(wish, "Pct_Die"));  // the owner's own death is played as usual
    wish.name = "Pct_Wait";
    wish.slot = 1;
    CHECK_FALSE(CoversOwnReaction(wish, "Pct_Die"));  // only slot 0 is its own AI's
    wish.slot = 0;
    wish.keep_own_death = false;
    CHECK_FALSE(CoversOwnReaction(wish, "Pct_Die"));  // a copy whose death goes by its life
    CoopObjects::PlayWish boss;
    boss.name = "Walk";
    boss.keep_own_stun = true;
    CHECK(CoversOwnReaction(boss, "Stun_Loop"));  // row 169: its own stun stays on screen
    boss.name = "Stun_Loop";
    CHECK_FALSE(CoversOwnReaction(boss, "Stun_Loop"));
    // Which copies' deaths are read from their own animation.
    CHECK(DeathReadFromAnimation("Enemy_GhostPicturePerformer_Poe_Joelle", false, false));
    CHECK(DeathReadFromAnimation("Enemy_GhostPicturePerformer_Poe_Beth", false, false));
    CHECK(DeathReadFromAnimation("Enemy_GhostPicturePerformer_Poe_Amy", false, false));
    CHECK(DeathReadFromAnimation("Enemy_GhostPicturePerformer_Poe_Meg", false, false));
    CHECK_FALSE(DeathReadFromAnimation("Enemy_GhostPicturePerformer_Poe_Amy", false, true));  // a life
    CHECK(DeathReadFromAnimation("Enemy_Tailpasaran", true, false));        // issue 133
    CHECK_FALSE(DeathReadFromAnimation("Enemy_Tailpasaran", false, false));  // does not react
    CHECK_FALSE(DeathReadFromAnimation("Enemy_Tailpasaran", true, true));
    CHECK_FALSE(DeathReadFromAnimation("Enemy_DungeonBoss_PhantomGanon", true, false));  // a boss
}

TEST_CASE("objects: row 175, the Mover's report of a painting's own death marks it before any walk sees it") {
    const auto painting = [](const char* animation) {
        CoopObjects::Seen s;
        s.address = 0x300;
        s.name = "Enemy_GhostPicturePerformer_Poe_Amy";
        s.hash = 0x29b1;
        s.position = {66.66f, 119.18f, 0.43f};
        s.animation = proto::Animation{animation, 0.0f, 1.0f};
        return s;
    };
    CoopObjects::Sync hitter;
    std::vector<proto::Message> send;
    std::vector<CoopObjects::LifeWrite> writes;
    hitter.Tick(kScene, 1, 0, {painting("Pct_Wait")}, send, writes);
    const proto::ObjectId id = *hitter.IdOf(0x300);
    hitter.Receive(proto::ObjectOwner{id, 2, 0, 0});
    proto::ObjectSample pose;
    pose.id = id;
    pose.player_number = 2;
    pose.state.time = {5 * kMs, 1};
    pose.state.position = proto::Vec3{66.66f, 119.18f, 0.43f};
    pose.state.animation = proto::Animation{"Pct_Wait", 100.0f, 1.0f};
    hitter.Receive(pose);
    hitter.Tick(kScene, 1, 10 * kMs, {painting("Pct_Wait")}, send, writes);
    std::vector<CoopObjects::PlayWish> plays;
    hitter.Plays(20 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Pct_Wait");
    CHECK(plays[0].keep_own_death);  // the owner's idle never covers its own death
    CHECK_FALSE(plays[0].keep_own_stun);  // design-enemy-sync phase 4: a plain enemy's stun is its owner's
    send.clear();

    // The Mover saw its own 'Pct_Die' in slot 0 and did not cover it; the walk has not seen it yet.
    hitter.NoteOwnDeath(0x300, 30 * kMs, "Pct_Wait");  // not a death: nothing
    hitter.NoteOwnDeath(0x300, 31 * kMs, "Pct_Die");
    plays.clear();
    hitter.Plays(32 * kMs, plays);
    // The owner's animation waits; only its own death is asked for (the replay-once, a no-op over its death).
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Pct_Die");
    hitter.Tick(kScene, 1, 40 * kMs, {painting("Pct_Die")}, send, writes);
    plays.clear();
    hitter.Plays(45 * kMs, plays);
    CHECK(plays.empty());  // the walk sees its death: nothing more
    hitter.Tick(kScene, 1, 140 * kMs, {painting("Pct_Die")}, send, writes);
    const auto damage = Of<proto::Damage>(send);
    REQUIRE(damage.size() == 1);  // the kill goes to its owner, once
    CHECK(damage[0].id == id);
    CHECK(damage[0].cause == static_cast<std::uint8_t>(proto::DamageCause::killed));

    // A copy nobody owns elsewhere (ours, or solo): the report changes nothing.
    CoopObjects::Sync own;
    own.Tick(kScene, 1, 0, {painting("Pct_Wait")}, send, writes);
    own.Receive(proto::ObjectOwner{*own.IdOf(0x300), 1, 0, 0});
    send.clear();
    own.NoteOwnDeath(0x300, 30 * kMs, "Pct_Die");
    own.Tick(kScene, 1, 40 * kMs, {painting("Pct_Die")}, send, writes);
    CHECK(Of<proto::Damage>(send).empty());
    own.NoteOwnDeath(0x999, 50 * kMs, "Pct_Die");  // not in the walk: ignored
}

TEST_CASE("shots: pvp-attacker-handle, a hit whose attacker is our Link's sword piece is ours") {
    // The game's attacker of a sword hit (CoopHitReplay::ResolveAttacker) may be the sword actor, not its wielder.
    shots::OwnShots own;
    const std::uint64_t link = 0x5000;
    const std::uint64_t sword = 0x5800;
    CHECK(shots::HitIsOurs(sword, link, own, 0, sword));
    CHECK(shots::HitIsOurs(link, link, own, 0, sword));
    CHECK_FALSE(shots::HitIsOurs(sword, link, own, 0));         // no sword known: not ours
    CHECK_FALSE(shots::HitIsOurs(0x7100, link, own, 0, sword));  // a copy's sword
    CHECK_FALSE(shots::HitIsOurs(0, link, own, 0, 0));           // no attacker, no sword: never ours
}
