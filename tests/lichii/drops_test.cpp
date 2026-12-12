// Tests for shared drops (lichii/hook/coop_drops.cpp): which roll stays, the
// pickups and the late joiner, the remover's calls at the cave, and the spawn
// director letting go of a copy.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_drops.h"
#include "coop_spawn.h"

namespace proto = coop::protocol;
using CoopDrops::Create;
using CoopDrops::Remove;
using CoopDrops::Seen;
using CoopDrops::Sync;
using proto::Vec3;

namespace {

constexpr std::uint64_t kMs = 1000;
const std::string kScene = "Spot_GraveYard";
const std::string kGreen = "Obj_Rupee_Green";
const std::string kHeart = "Obj_Heart";
const std::string kBlue = "Obj_Rupee_Blue";  // not a supply kind: one roll for all (row 168)
const std::string kStick = "Obj_DekuStick";

Seen Lying(std::uint64_t address, float x, std::string name = kGreen) {
    return Seen{address, std::move(name), {x, 0.0f, 0.0f}};
}

proto::ObjectId Id(std::uint8_t maker, std::uint64_t value) {
    return {proto::ObjectKind::made, maker, value};
}

proto::DropSpawn Told(std::uint8_t maker, std::uint64_t value, float x, std::uint64_t time_us,
                      std::string name = kGreen, std::uint8_t flags = 0) {
    proto::DropSpawn s;
    s.player_number = maker;
    s.id = Id(maker, value);
    s.scene = kScene;
    s.actor = std::move(name);
    s.position = {x, 0.0f, 0.0f};
    s.time_us = time_us;
    s.flags = flags;
    return s;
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

// One game: a sync and what its last walk gave.
struct Game {
    Sync sync;
    std::uint8_t self = 1;
    std::uint64_t now = 1'000'000;
    std::vector<Seen> seen;
    std::optional<Vec3> player = Vec3{100.0f, 0.0f, 0.0f};
    std::vector<Vec3> owned;
    std::map<std::uint64_t, std::uint64_t> made;
    std::vector<proto::Message> send;
    std::vector<Create> creates;
    std::vector<Remove> removes;
    std::map<std::uint64_t, Vec3> actors;  // the other actors on the list (given while a quiet kill waits)

    explicit Game(std::uint8_t number) : self(number) {}

    void Tick(std::uint64_t ms = 33) {
        now += ms * kMs;
        send.clear();
        creates.clear();
        removes.clear();
        if (sync.Watching()) {
            sync.Actors(actors);
        }
        sync.Tick(kScene, self, now, seen, player, owned, made, send, creates, removes);
    }
    void Gone(std::uint64_t address) {
        std::erase_if(seen, [&](const Seen& s) { return s.address == address; });
    }
};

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
    void Set(std::uint64_t address, const T& v) {
        REQUIRE(Write(address, &v, sizeof(T)));
    }

private:
    std::map<std::uint64_t, std::array<std::uint8_t, 0x1000>> pages_;
};

} // namespace

TEST_CASE("drops: which actors are drops") {
    CHECK(CoopDrops::IsDrop("Obj_Rupee_Green"));
    CHECK(CoopDrops::IsDrop("Obj_Heart"));
    CHECK(CoopDrops::IsDrop("Obj_ArrowBundle_Small"));
    CHECK(CoopDrops::IsDrop("Obj_MagicJar_Large"));
    CHECK_FALSE(CoopDrops::IsDrop("Obj_Heart_Piece"));
    CHECK_FALSE(CoopDrops::IsDrop("Obj_RupeeToken"));
    CHECK(CoopDrops::IsDrop("Obj_Fairy"));  // breakables, issue 102
    CHECK_FALSE(CoopDrops::IsDrop("Obj_Fairy_HidingHole_FairyFountain"));
    CHECK_FALSE(CoopDrops::IsDrop("Obj_FairySpirit"));
    CHECK_FALSE(CoopDrops::IsDrop("Enemy_ReDead"));
    CHECK_FALSE(CoopDrops::IsDrop("Item_Bomb"));
    // Placed ones: bush and grass loot is shared, a placed silver rupee is
    // the dungeon key path's.
    CHECK(CoopDrops::SharesPlacedPickup("Obj_Heart"));
    CHECK(CoopDrops::SharesPlacedPickup("Obj_Rupee_Green"));
    CHECK_FALSE(CoopDrops::SharesPlacedPickup("Obj_Rupee_Silver"));
    CHECK_FALSE(CoopDrops::SharesPlacedPickup("Enemy_ReDead"));
}

TEST_CASE("drops: the supply kinds are rolled from each player's own stock (row 168)") {
    for (const char* n : {"Obj_DekuStick", "Obj_DekuNut", "Obj_DekuSeed", "Obj_ArrowBundle_Small",
                          "Obj_ArrowBundle_Large", "Obj_Arrow_Fire", "Obj_Bomb", "Obj_Bombchu", "Obj_MagicJar_Small",
                          "Obj_MagicJar_Large", "Obj_Heart", "Obj_Heart_InWater", "Obj_Heart_Shootable"}) {
        CHECK(CoopDrops::IsSupply(n));
    }
    for (const char* n : {"Obj_Rupee_Green", "Obj_Rupee_Blue", "Obj_Rupee_Silver", "Obj_Fairy", "Obj_Heart_Piece",
                          "Obj_Heart_Container", "Item_Bomb", "Enemy_ReDead"}) {
        CHECK_FALSE(CoopDrops::IsSupply(n));
    }
}

TEST_CASE("drops: a new scene asks, our game's drop is told once") {
    Game a(1);
    a.seen = {Lying(0x1000, 50.0f)};  // lay there when we came
    a.Tick();
    REQUIRE(Of<proto::DropAsk>(a.send).size() == 1);
    CHECK(Of<proto::DropAsk>(a.send)[0].scene == kScene);
    CHECK(Of<proto::DropSpawn>(a.send).empty());

    a.seen.push_back(Lying(0x2000, 5.0f));
    a.Tick();
    const auto told = Of<proto::DropSpawn>(a.send);
    REQUIRE(told.size() == 1);
    CHECK(told[0].actor == kGreen);
    CHECK(told[0].scene == kScene);
    CHECK(told[0].id.maker == 1);
    CHECK(told[0].position[0] == doctest::Approx(5.0f));
    CHECK(told[0].time_us == a.now);
    CHECK(told[0].flags == 0);
    CHECK(a.sync.IdOf(0x2000) == told[0].id);
    CHECK(a.creates.empty());

    a.Tick();
    CHECK(a.send.empty());
    CHECK(a.sync.Live() == 1);
}

TEST_CASE("drops: our roll at a kill from before we came is deleted, not told (NEXT2-72)") {
    // A returner's game kills its fresh copy of an enemy killed while it was away: that kill's drop was rolled
    // in the killer's game long ago. The quiet kill comes before our first walk of the scene.
    Game a(1);
    a.actors[0x900] = {5.0f, 0.0f, 0.0f};  // the enemy's actor
    a.sync.Quiet(0x900, {5.0f, 0.0f, 0.0f}, a.now);
    a.Tick();  // the scene's first walk
    a.Tick(1000);  // it dies
    // Its end: the actor leaves the list and the game's roll comes in that walk.
    a.actors.erase(0x900);
    a.seen.push_back(Lying(0x2000, 5.5f, "Obj_DekuNut"));
    a.Tick();
    CHECK(Of<proto::DropSpawn>(a.send).empty());
    CHECK(a.removes == std::vector<Remove>{{0x2000, "Obj_DekuNut"}});
    CHECK(a.sync.Quieted() == 1);
    CHECK(a.sync.Live() == 0);
    a.Gone(0x2000);
    a.Tick();
    CHECK_FALSE(a.sync.Watching());
    // Further away, or later: a roll of its own, told as before.
    a.seen.push_back(Lying(0x3000, 12.0f));
    a.Tick();
    CHECK(Of<proto::DropSpawn>(a.send).size() == 1);
    a.seen.push_back(Lying(0x4000, 5.0f));
    a.Tick(7000);
    CHECK(Of<proto::DropSpawn>(a.send).size() == 1);
    CHECK(a.sync.Quieted() == 1);
}

TEST_CASE("drops: a quiet kill takes one drop only, another enemy killed beside it keeps its own (NEXT2-72)") {
    Game a(1);
    a.Tick();  // the scene's first walk
    a.actors[0x900] = {5.0f, 0.0f, 0.0f};
    a.sync.Quiet(0x900, {5.0f, 0.0f, 0.0f}, a.now);
    a.Tick();
    // The quiet kill's drop: two actors of one roll, in the walk its actor ends, both deleted.
    a.actors.erase(0x900);
    a.seen.push_back(Lying(0x2000, 5.5f, "Obj_DekuNut"));
    a.seen.push_back(Lying(0x2100, 4.6f, "Obj_DekuNut"));
    a.Tick(500);
    CHECK(Of<proto::DropSpawn>(a.send).empty());
    CHECK(a.sync.Quieted() == 2);
    // Another enemy killed beside it right after (within 3 m): its drop is told.
    a.seen.push_back(Lying(0x3000, 5.2f, kHeart));
    a.Tick();
    CHECK(Of<proto::DropSpawn>(a.send).size() == 1);
    CHECK(a.sync.Quieted() == 2);
}

TEST_CASE("drops: a quiet kill that rolled nothing leaves a pot's drop beside it alone (review PR 406)") {
    Game a(1);
    a.Tick();
    a.actors[0x900] = {5.0f, 0.0f, 0.0f};  // the enemy
    a.actors[0x950] = {6.0f, 0.0f, 0.0f};  // a pot beside it
    a.sync.Quiet(0x900, {5.0f, 0.0f, 0.0f}, a.now);
    a.Tick();
    a.actors.erase(0x900);  // its end, with no roll
    a.Tick();
    a.Tick(CoopDrops::Sync::kQuietAfterUs / kMs + 100);
    CHECK_FALSE(a.sync.Watching());  // ended long before the 6 s
    // A second later Link breaks the pot: its drop is the pot's, told.
    a.actors.erase(0x950);
    a.seen.push_back(Lying(0x2000, 5.8f));
    a.Tick(1000);
    CHECK(Of<proto::DropSpawn>(a.send).size() == 1);
    CHECK(a.removes.empty());
    CHECK(a.sync.Quieted() == 0);
}

TEST_CASE("drops: a pot that breaks as the quiet kill ends keeps its drop, the enemy's goes (review PR 406)") {
    Game a(1);
    a.Tick();
    a.actors[0x900] = {5.0f, 0.0f, 0.0f};  // the enemy
    a.actors[0x950] = {7.5f, 0.0f, 0.0f};  // a pot 2.5 m from it
    a.sync.Quiet(0x900, {5.0f, 0.0f, 0.0f}, a.now);
    a.Tick();
    // Both end in one walk, each with its roll at its own place.
    a.actors.clear();
    a.seen.push_back(Lying(0x2000, 5.2f, "Obj_DekuNut"));
    a.seen.push_back(Lying(0x2100, 7.4f));
    a.Tick();
    CHECK(a.removes == std::vector<Remove>{{0x2000, "Obj_DekuNut"}});
    CHECK(Of<proto::DropSpawn>(a.send).size() == 1);
    CHECK(Of<proto::DropSpawn>(a.send)[0].actor == kGreen);
    CHECK(a.sync.Quieted() == 1);
}

TEST_CASE("drops: a roll beside a quiet kill still dying waits for its end (NEXT2-72)") {
    Game a(1);
    a.Tick();
    a.actors[0x900] = {5.0f, 0.0f, 0.0f};
    a.sync.Quiet(0x900, {5.0f, 0.0f, 0.0f}, a.now);
    a.Tick();
    // The roll is listed a walk before the actor leaves: held, not told, not deleted.
    a.actors[0x900] = {5.5f, 0.0f, 0.0f};  // it moved while dying
    a.seen.push_back(Lying(0x2000, 6.0f, "Obj_DekuNut"));
    a.Tick();
    CHECK(Of<proto::DropSpawn>(a.send).empty());
    CHECK(a.removes.empty());
    a.actors.erase(0x900);
    a.Tick();
    CHECK(a.removes == std::vector<Remove>{{0x2000, "Obj_DekuNut"}});
    CHECK(a.sync.Quieted() == 1);
}

TEST_CASE("drops: a roll beside a quiet kill that does not end is told after the hold (NEXT2-72)") {
    Game a(1);
    a.Tick();
    a.actors[0x900] = {5.0f, 0.0f, 0.0f};
    a.sync.Quiet(0x900, {5.0f, 0.0f, 0.0f}, a.now);
    a.Tick();
    a.seen.push_back(Lying(0x2000, 6.0f));  // grass cut beside it (the grass does not leave the list)
    a.Tick();
    CHECK(Of<proto::DropSpawn>(a.send).empty());
    a.Tick(CoopDrops::Sync::kQuietHoldUs / kMs + 33);
    CHECK(Of<proto::DropSpawn>(a.send).size() == 1);
    CHECK(a.sync.Quieted() == 0);
}

TEST_CASE("drops: two quiet kills ending in one walk each take only their own roll (NEXT2-72)") {
    Game a(1);
    a.Tick();
    a.actors[0x900] = {5.0f, 0.0f, 0.0f};  // two enemies 2 m apart, both killed before we came
    a.actors[0x901] = {7.0f, 0.0f, 0.0f};
    a.sync.Quiet(0x900, {5.0f, 0.0f, 0.0f}, a.now);
    a.sync.Quiet(0x901, {7.0f, 0.0f, 0.0f}, a.now);
    a.Tick();
    a.actors.clear();  // both end in one walk, each with its roll at its own place
    a.seen.push_back(Lying(0x2000, 5.2f, "Obj_DekuNut"));
    a.seen.push_back(Lying(0x2100, 7.1f));
    a.Tick();
    CHECK(Of<proto::DropSpawn>(a.send).empty());
    CHECK(a.removes.size() == 2);
    CHECK(a.sync.Quieted() == 2);
    // A pot broken beside them a second later keeps its drop.
    a.Gone(0x2000);
    a.Gone(0x2100);
    a.Tick(1000);
    a.seen.push_back(Lying(0x3000, 6.0f));
    a.Tick();
    CHECK(Of<proto::DropSpawn>(a.send).size() == 1);
    CHECK(a.sync.Quieted() == 2);
}

TEST_CASE("drops: a drop beside something we own is told as its owner's") {
    Game a(2);
    a.Tick();
    a.owned = {Vec3{6.0f, 0.0f, 0.0f}};
    a.Tick();
    a.owned.clear();  // the enemy died and left the list
    a.Tick(2000);
    a.seen = {Lying(0x2000, 5.0f)};
    a.Tick();
    const auto told = Of<proto::DropSpawn>(a.send);
    REQUIRE(told.size() == 1);
    CHECK(told[0].flags == proto::drop_spawn::owned);

    // Long after, or far from it, it is nobody's.
    a.Tick(6000);
    a.seen.push_back(Lying(0x3000, 6.0f, kHeart));
    a.Tick();
    REQUIRE(Of<proto::DropSpawn>(a.send).size() == 1);
    CHECK(Of<proto::DropSpawn>(a.send)[0].flags == 0);
}

TEST_CASE("drops: another game's drop is made here, then let go of") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    CHECK(b.creates.empty());  // our own roll may still come
    b.Tick(CoopDrops::Sync::kAdoptWaitUs / kMs);
    REQUIRE(b.creates.size() == 1);
    CHECK(b.creates[0].name == kGreen);
    CHECK(b.creates[0].position[0] == doctest::Approx(5.0f));
    CHECK_FALSE(b.creates[0].release);
    const std::uint64_t key = b.creates[0].key;

    // The director made it; it is on our list too. Never told back.
    b.made[key] = 0x7000;
    b.seen = {Lying(0x7000, 5.0f)};
    b.Tick();
    REQUIRE(b.creates.size() == 1);
    CHECK(b.creates[0].release);
    CHECK(b.sync.IdOf(0x7000) == Id(1, 7));
    CHECK(Of<proto::DropSpawn>(b.send).empty());

    // The director let go: nothing more to ask of it.
    b.made.clear();
    b.Tick();
    CHECK(b.creates.empty());
    CHECK(b.removes.empty());
    CHECK(b.sync.Live() == 1);

    // Told again (another player came in): known, nothing happens.
    b.sync.Receive(Told(1, 7, 5.0f, b.now, kGreen, proto::drop_spawn::again));
    b.Tick(1000);
    CHECK(b.creates.empty());
}

TEST_CASE("drops: a copy seen on the list before the director reports it is not our roll") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    b.Tick(600);
    REQUIRE(b.creates.size() == 1);
    const std::uint64_t key = b.creates[0].key;
    b.seen = {Lying(0x7000, 5.2f)};
    b.Tick();
    CHECK(Of<proto::DropSpawn>(b.send).empty());
    CHECK(b.sync.IdOf(0x7000) == Id(1, 7));
    REQUIRE(b.creates.size() == 1);
    CHECK_FALSE(b.creates[0].release);  // kept until the director says so
    b.made[key] = 0x7000;
    b.Tick();
    REQUIRE(b.creates.size() == 1);
    CHECK(b.creates[0].release);
    CHECK(b.sync.Adopted() == 0);
}

TEST_CASE("drops: both games rolled: the lower number's stays, the same kind is kept in place") {
    Game a(1), b(2);
    a.Tick();
    b.Tick();
    a.seen = {Lying(0x1000, 5.0f)};
    b.seen = {Lying(0x2000, 5.5f)};
    a.Tick();
    b.Tick();
    const auto from_a = Of<proto::DropSpawn>(a.send);
    const auto from_b = Of<proto::DropSpawn>(b.send);
    REQUIRE(from_a.size() == 1);
    REQUIRE(from_b.size() == 1);

    auto to_b = from_a[0];
    to_b.player_number = 1;
    auto to_a = from_b[0];
    to_a.player_number = 2;
    a.sync.Receive(to_a);
    b.sync.Receive(to_b);
    a.Tick();
    b.Tick();
    // A keeps its own and makes nothing for B's.
    CHECK(a.sync.IdOf(0x1000) == from_a[0].id);
    CHECK(a.removes.empty());
    a.Tick(1000);
    CHECK(a.creates.empty());
    CHECK(a.sync.Live() == 1);
    // B's own rupee is now A's drop: nothing deleted, nothing made.
    CHECK(b.sync.IdOf(0x2000) == from_a[0].id);
    CHECK(b.removes.empty());
    b.Tick(1000);
    CHECK(b.creates.empty());
    CHECK(b.sync.Live() == 1);
}

TEST_CASE("drops: both games rolled another kind: the loser's is deleted and the winner's made") {
    Game b(2);
    b.Tick();
    b.seen = {Lying(0x2000, 5.5f, kBlue)};
    b.Tick();
    REQUIRE(Of<proto::DropSpawn>(b.send).size() == 1);
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    REQUIRE(b.removes.size() == 1);
    CHECK(b.removes[0] == Remove{0x2000, kBlue});
    REQUIRE(b.creates.size() == 1);  // at once: our own roll was already there
    CHECK(b.creates[0].name == kGreen);
    // Still on the list until the game deletes it: not a new roll.
    b.Tick();
    CHECK(Of<proto::DropSpawn>(b.send).empty());
    CHECK(b.removes.empty());
    CHECK(b.sync.Live() == 1);
}

TEST_CASE("drops: our stick that loses to another kind stays ours, the winner's is made beside it (row 168)") {
    // Dodongo's Cavern, the stair room's pot: our game (P3, out of sticks) rolled a stick, P1's a rupee, both
    // flagged owned; P1's stays for everyone. Our stick was deleted at once (player log 2026-11-20).
    Game c(3);
    c.Tick();
    c.owned = {Vec3{5.0f, 0.0f, 0.0f}};
    c.Tick();
    c.seen = {Lying(0x3000, 5.2f, kStick)};
    c.Tick();
    REQUIRE(Of<proto::DropSpawn>(c.send).size() == 1);
    c.sync.Receive(Told(1, 7, 5.0f, c.now, kGreen, proto::drop_spawn::owned));
    c.Tick();
    CHECK(c.removes.empty());  // our stick is not deleted
    CHECK_FALSE(c.sync.IdOf(0x3000));  // and no longer shared
    CHECK(c.sync.KeptOwn() == 1);
    c.Tick(600);
    REQUIRE(c.creates.size() == 1);  // P1's rupee is made here too
    CHECK(c.creates[0].name == kGreen);
    // Still listed: never told again as a new roll, never deleted.
    c.Tick();
    c.Tick(1000);
    CHECK(Of<proto::DropSpawn>(c.send).empty());
    CHECK(c.removes.empty());
    // Picked up here: nothing is told (only our player had it).
    c.player = Vec3{5.2f, 0.0f, 0.0f};
    c.Gone(0x3000);
    c.Tick();
    c.Tick();
    c.Tick(600);
    CHECK(Of<proto::DropTake>(c.send).empty());
}

TEST_CASE("drops: our stick rolled after another kind's winner is known stays ours (row 168)") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick(100);
    b.seen = {Lying(0x2000, 5.5f, kStick)};
    b.Tick(100);
    CHECK(Of<proto::DropSpawn>(b.send).empty());
    CHECK(b.removes.empty());
    CHECK_FALSE(b.sync.IdOf(0x2000));
    CHECK(b.sync.KeptOwn() == 1);
    CHECK(b.sync.Refused() == 0);
    b.Tick(1000);
    REQUIRE(b.creates.size() == 1);  // the rupee is still made
    CHECK(b.creates[0].name == kGreen);
    CHECK(b.removes.empty());
}

TEST_CASE("drops: a stick against a stick is still one drop for all (row 168)") {
    Game b(2);
    b.Tick();
    b.seen = {Lying(0x2000, 5.5f, kStick)};
    b.Tick();
    REQUIRE(Of<proto::DropSpawn>(b.send).size() == 1);
    b.sync.Receive(Told(1, 7, 5.0f, b.now, kStick));
    b.Tick();
    CHECK(b.sync.IdOf(0x2000) == Id(1, 7));  // kept as the winner's
    CHECK(b.removes.empty());
    CHECK(b.sync.KeptOwn() == 0);
    b.Tick(1000);
    CHECK(b.creates.empty());
}

TEST_CASE("drops: another game's stick that loses to our rupee is not made here (row 168)") {
    // The other side of the first case: P1 (us) rolled a rupee, P3 a stick for its own player.
    Game a(1);
    a.Tick();
    a.owned = {Vec3{5.0f, 0.0f, 0.0f}};
    a.Tick();
    a.seen = {Lying(0x1000, 5.0f)};
    a.Tick();
    a.sync.Receive(Told(3, 9, 5.2f, a.now, kStick, proto::drop_spawn::owned));
    a.Tick();
    a.Tick(1000);
    CHECK(a.creates.empty());
    CHECK(a.removes.empty());
    CHECK(a.sync.Live() == 1);
}

TEST_CASE("drops: another game's winning stick against our rupee is its player's own: our rupee stays (row 168)") {
    // The mirror case: the needy player's stick beats our rupee (owned, or a lower number). Before, our rupee was
    // deleted and their stick made here as shared, so our pickup took it from them.
    Game b(2);
    b.Tick();
    b.seen = {Lying(0x2000, 5.5f)};
    b.Tick();
    const auto told = Of<proto::DropSpawn>(b.send);
    REQUIRE(told.size() == 1);
    b.sync.Receive(Told(1, 7, 5.0f, b.now, kStick, proto::drop_spawn::owned));
    b.Tick();
    CHECK(b.removes.empty());                    // our rupee is not deleted
    CHECK(b.sync.IdOf(0x2000) == told[0].id);   // and stays the shared drop
    b.Tick(1000);
    CHECK(b.creates.empty());                    // their stick is never made here
    CHECK(b.sync.Live() == 1);
    // Their stick taken in their game: nothing of ours goes.
    proto::DropTake take;
    take.player_number = 1;
    take.id = Id(1, 7);
    b.sync.Receive(take);
    b.Tick();
    CHECK(b.removes.empty());
    CHECK(b.sync.IdOf(0x2000) == told[0].id);
}

TEST_CASE("drops: our rupee rolled after another game's stick is known stays, the stick is not made (row 168)") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now, kStick, proto::drop_spawn::owned));
    b.Tick(100);
    b.seen = {Lying(0x2000, 5.5f)};
    b.Tick(100);
    const auto told = Of<proto::DropSpawn>(b.send);
    REQUIRE(told.size() == 1);  // ours is the shared one
    CHECK(b.sync.IdOf(0x2000) == told[0].id);
    CHECK(b.removes.empty());
    b.Tick(1000);
    CHECK(b.creates.empty());
}

TEST_CASE("drops: a third game makes the rupee, never the needy player's stick (row 168)") {
    const auto stick = Told(1, 7, 5.0f, 1'000'000, kStick, proto::drop_spawn::owned);
    const auto rupee = Told(2, 9, 5.5f, 1'100'000);
    for (int order = 0; order < 2; ++order) {
        Game c(3);
        c.Tick();
        c.sync.Receive(order == 0 ? stick : rupee);
        c.Tick();
        c.Tick(700);
        REQUIRE(c.creates.size() == 1);  // the first one heard is made
        const std::uint64_t key = c.creates[0].key;
        const std::string first = c.creates[0].name;
        c.made[key] = 0x7000;
        c.seen = {Lying(0x7000, 5.0f, first)};
        c.Tick();
        c.sync.Receive(order == 0 ? rupee : stick);
        c.Tick();
        std::vector<Create> later = c.creates;
        c.Tick(700);
        later.insert(later.end(), c.creates.begin(), c.creates.end());
        CHECK(c.sync.Live() == 1);
        CHECK(std::none_of(later.begin(), later.end(), [](const Create& k) { return k.name == kStick; }));
        if (order == 0) {
            // The stick copy is no longer the drop (the director deletes it); the rupee is made.
            CHECK_FALSE(c.sync.IdOf(0x7000));
            CHECK(std::any_of(later.begin(), later.end(),
                              [&](const Create& k) { return k.name == kGreen && k.key != key; }));
        } else {
            CHECK(c.sync.IdOf(0x7000) == rupee.id);  // the rupee stays
        }
    }
}

TEST_CASE("drops: a stick against a nut: each player keeps their own, nothing is made (row 168)") {
    Game b(2);
    b.Tick();
    b.seen = {Lying(0x2000, 5.5f, kStick)};
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now, "Obj_DekuNut"));
    b.Tick();
    b.Tick(1000);
    CHECK(b.removes.empty());
    CHECK(b.creates.empty());
    CHECK(b.sync.KeptOwn() == 1);
    CHECK(b.sync.Live() == 0);
}

TEST_CASE("drops: the owner's roll beats a lower player number") {
    // P1 rolled without owning the thing; P2, its owner, rolled too.
    Game a(1);
    a.Tick();
    a.seen = {Lying(0x1000, 5.0f)};
    a.Tick();
    const auto mine = Of<proto::DropSpawn>(a.send);
    REQUIRE(mine.size() == 1);
    a.sync.Receive(Told(2, 9, 5.5f, a.now, kGreen, proto::drop_spawn::owned));
    a.Tick();
    CHECK(a.sync.IdOf(0x1000) == Id(2, 9));
    CHECK(a.removes.empty());

    // And P2 itself keeps its own against P1's.
    Game b(2);
    b.Tick();
    b.owned = {Vec3{5.0f, 0.0f, 0.0f}};
    b.Tick();
    b.sync.Receive(Told(1, 3, 5.0f, b.now));
    b.Tick();
    b.seen = {Lying(0x2000, 5.5f)};
    b.Tick();
    const auto told = Of<proto::DropSpawn>(b.send);
    REQUIRE(told.size() == 1);
    CHECK(told[0].flags == proto::drop_spawn::owned);
    CHECK(b.sync.IdOf(0x2000) == told[0].id);
    b.Tick(1000);
    CHECK(b.creates.empty());
    CHECK(b.removes.empty());
}

TEST_CASE("drops: our roll that comes after the winner's copy was made is deleted") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    b.Tick(600);
    REQUIRE(b.creates.size() == 1);
    b.made[b.creates[0].key] = 0x7000;
    b.seen = {Lying(0x7000, 5.0f)};
    b.Tick();
    b.made.clear();
    // Now our own game rolls for the same thing.
    b.seen.push_back(Lying(0x2000, 5.5f, kBlue));
    b.Tick();
    CHECK(Of<proto::DropSpawn>(b.send).empty());
    REQUIRE(b.removes.size() == 1);
    CHECK(b.removes[0] == Remove{0x2000, kBlue});
    CHECK(b.sync.Refused() == 1);
}

TEST_CASE("drops: our roll within the wait is kept as the winner's") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick(100);
    b.seen = {Lying(0x2000, 5.5f)};
    b.Tick(100);
    CHECK(Of<proto::DropSpawn>(b.send).empty());
    CHECK(b.sync.IdOf(0x2000) == Id(1, 7));
    CHECK(b.sync.Adopted() == 1);
    b.Tick(1000);
    CHECK(b.creates.empty());
    CHECK(b.removes.empty());
}

TEST_CASE("drops: rolls far apart in place or time are different things") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    b.Tick(600);
    b.seen = {Lying(0x2000, 5.0f + CoopDrops::Sync::kMatchM + 1.0f)};
    b.Tick();
    CHECK(Of<proto::DropSpawn>(b.send).size() == 1);
    b.Tick(CoopDrops::Sync::kMatchUs / kMs);
    b.seen.push_back(Lying(0x3000, 5.5f, kHeart));
    // (the copy of P1's was never made here; its create is still asked)
    b.Tick();
    CHECK(Of<proto::DropSpawn>(b.send).size() == 1);
    CHECK(b.removes.empty());
}

TEST_CASE("drops: a third game ends with the same drop whatever order the rolls came in") {
    const auto low = Told(1, 7, 5.0f, 1'000'000);
    const auto high = Told(2, 9, 5.5f, 1'200'000, kHeart);
    for (int order = 0; order < 2; ++order) {
        Game c(3);
        c.Tick();
        c.sync.Receive(order == 0 ? low : high);
        c.Tick();
        c.Tick(700);
        // The first one's copy is made.
        REQUIRE(c.creates.size() == 1);
        const std::uint64_t key = c.creates[0].key;
        const std::string first = c.creates[0].name;
        c.made[key] = 0x7000;
        c.seen = {Lying(0x7000, 5.0f, first)};
        c.Tick();
        c.sync.Receive(order == 0 ? high : low);
        c.Tick();
        c.Tick();
        c.Tick(700);
        CHECK(c.sync.Live() == 1);
        if (order == 0) {
            // The lower number's copy stays; nothing is made for the other.
            CHECK(c.sync.IdOf(0x7000) == low.id);
            CHECK(c.creates.size() == 1);  // still held by the director: released
            CHECK(c.creates[0].release);
        } else {
            // The heart copy goes (no longer listed: the director deletes it),
            // the rupee is made.
            CHECK_FALSE(c.sync.IdOf(0x7000));
            REQUIRE(c.creates.size() == 1);
            CHECK(c.creates[0].name == kGreen);
            CHECK(c.creates[0].key != key);
            CHECK(c.removes.empty());
        }
    }
}

TEST_CASE("drops: picked up, blinked out, unloaded") {
    Game a(1);
    a.Tick();
    a.seen = {Lying(0x1000, 5.0f), Lying(0x2000, 30.0f), Lying(0x3000, 60.0f)};
    a.Tick();
    const auto told = Of<proto::DropSpawn>(a.send);
    REQUIRE(told.size() == 3);

    // Link walks onto the first: gone from the list.
    a.player = Vec3{5.5f, 0.0f, 0.0f};
    a.Gone(0x1000);
    a.Tick();
    CHECK(Of<proto::DropTake>(a.send).empty());  // one walk without it is not enough
    a.Tick();
    CHECK(Of<proto::DropTake>(a.send).empty());  // held a moment
    a.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    auto takes = Of<proto::DropTake>(a.send);
    REQUIRE(takes.size() == 1);
    CHECK(takes[0].id == told[0].id);
    CHECK(takes[0].reason == proto::DropTakeReason::picked_up);
    CHECK(a.removes.empty());

    // The second goes with Link 10 m away: it blinked out.
    a.player = Vec3{20.0f, 0.0f, 0.0f};
    a.Gone(0x2000);
    a.Tick();
    a.Tick();
    a.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    takes = Of<proto::DropTake>(a.send);
    REQUIRE(takes.size() == 1);
    CHECK(takes[0].id == told[1].id);
    CHECK(takes[0].reason == proto::DropTakeReason::gone);

    // The third goes with Link far away: unloaded here, nothing told.
    a.Gone(0x3000);
    a.Tick();
    a.Tick();
    CHECK(a.send.empty());
    CHECK(a.sync.Live() == 0);
}

TEST_CASE("drops: many gone at once, or no Link, is an unload, near 0 tells pickups only") {
    Game a(1);
    a.Tick();
    a.seen = {Lying(0x1000, 5.0f), Lying(0x2000, 6.0f), Lying(0x3000, 7.0f)};
    a.Tick();
    a.player = Vec3{5.0f, 0.0f, 0.0f};
    a.seen.clear();
    a.Tick();
    a.Tick();
    CHECK(Of<proto::DropTake>(a.send).empty());
    a.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    CHECK(Of<proto::DropTake>(a.send).empty());

    Game b(1);
    b.Tick();
    b.seen = {Lying(0x1000, 5.0f)};
    b.Tick();
    b.player.reset();
    b.seen.clear();
    b.Tick();
    b.Tick();
    CHECK(Of<proto::DropTake>(b.send).empty());

    Game c(1);
    c.sync.SetNear(0.0f);
    c.Tick();
    c.seen = {Lying(0x1000, 5.0f), Lying(0x2000, 30.0f)};
    c.Tick();
    c.player = Vec3{12.0f, 0.0f, 0.0f};
    c.Gone(0x1000);
    c.Tick();
    c.Tick();
    CHECK(Of<proto::DropTake>(c.send).empty());
    c.player = Vec3{30.5f, 0.0f, 0.0f};
    c.Gone(0x2000);
    c.Tick();
    c.Tick();
    c.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    CHECK(Of<proto::DropTake>(c.send).size() == 1);
}

TEST_CASE("drops: taken in another game: ours is deleted, and never told as taken by us") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    b.Tick(600);
    REQUIRE(b.creates.size() == 1);
    b.made[b.creates[0].key] = 0x7000;
    b.seen = {Lying(0x7000, 5.0f)};
    b.Tick();
    b.made.clear();
    b.Tick();

    b.player = Vec3{5.0f, 0.0f, 0.0f};  // we stand on it too
    b.sync.Receive(proto::DropTake{1, Id(1, 7), proto::DropTakeReason::picked_up});
    b.Tick();
    REQUIRE(b.removes.size() == 1);
    CHECK(b.removes[0] == Remove{0x7000, kGreen});
    b.seen.clear();
    b.Tick();
    b.Tick();
    b.Tick();
    CHECK(b.send.empty());
    CHECK(b.sync.Live() == 0);

    // Told again late by a third game: stays gone.
    b.sync.Receive(Told(1, 7, 5.0f, b.now, kGreen, proto::drop_spawn::again));
    b.Tick(1000);
    CHECK(b.creates.empty());
}

TEST_CASE("drops: a take that comes before the drop keeps it from being made") {
    Game b(2);
    b.Tick();
    b.sync.Receive(proto::DropTake{1, Id(1, 7), proto::DropTakeReason::picked_up});
    b.Tick();
    b.sync.Receive(Told(3, 7, 5.0f, b.now, kGreen, proto::drop_spawn::again));  // another id: made
    b.sync.Receive(Told(1, 7, 9.0f, b.now, kGreen, proto::drop_spawn::again));
    b.Tick();
    REQUIRE(b.creates.size() == 1);
    CHECK(b.creates[0].position[0] == doctest::Approx(5.0f));
}

TEST_CASE("drops: taken while its copy is being made: the late copy is not our roll") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    b.Tick(600);
    REQUIRE(b.creates.size() == 1);
    b.sync.Receive(proto::DropTake{1, Id(1, 7), proto::DropTakeReason::picked_up});
    b.Tick();
    CHECK(b.creates.empty());  // not listed: the director deletes it once made
    b.seen = {Lying(0x7000, 5.0f)};
    b.Tick();
    CHECK(Of<proto::DropSpawn>(b.send).empty());
    CHECK(b.removes.empty());
}

TEST_CASE("drops: a create the director gave up is away (copy-giveup-retry P2)") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    b.Tick(600);
    REQUIRE(b.creates.size() == 1);
    b.sync.SetGivenUp({b.creates[0].key});
    b.Tick(100);
    CHECK(b.creates.empty());
    CHECK(b.sync.Live() == 0);
}

// design-copy-giveup-retry-0141 phase 2: the director asks again after a failed create; the drop waits for it.
TEST_CASE("drops: a create the director retries for 8 s is not away, and is live once made (copy-giveup-retry P2)") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    b.Tick(600);
    REQUIRE(b.creates.size() == 1);
    const std::uint64_t key = b.creates[0].key;
    for (int i = 0; i < 80; ++i) {
        b.Tick(100);
        REQUIRE(b.creates.size() == 1);  // still asked: the director's retry
    }
    CHECK(b.sync.Live() == 1);
    b.made[key] = 0x7000;
    b.seen = {Lying(0x7000, 5.0f)};
    b.Tick();
    CHECK(b.sync.IdOf(0x7000) == Id(1, 7));
}

TEST_CASE("drops: a drop told during our load is asked once our Link is in the world (row 583)") {
    Game b(2);
    b.player.reset();  // loading: no Link on the list
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now, kGreen, proto::drop_spawn::again));
    for (int i = 0; i < 100; ++i) {  // a long load: walks without our Link
        b.Tick(100);
        CHECK(b.creates.empty());
    }
    b.Tick(60'000);  // and a gap with no walk at all
    CHECK(b.creates.empty());
    CHECK(b.sync.Live() == 1);
    b.player = Vec3{100.0f, 0.0f, 0.0f};
    b.Tick();
    REQUIRE(b.creates.size() == 1);
    const std::uint64_t key = b.creates[0].key;
    b.made[key] = 0x7000;
    b.seen = {Lying(0x7000, 5.0f)};
    b.Tick();
    CHECK(b.sync.IdOf(0x7000) == Id(1, 7));
}

TEST_CASE("drops: a create asked just before a load is not given up over the load (row 583)") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    b.Tick(600);
    REQUIRE(b.creates.size() == 1);
    const std::uint64_t key = b.creates[0].key;
    b.player.reset();
    for (int i = 0; i < 100; ++i) {
        b.Tick(100);
    }
    b.Tick(30'000);  // no walk for 30 s
    b.player = Vec3{100.0f, 0.0f, 0.0f};
    b.Tick();
    REQUIRE(b.creates.size() == 1);  // still asked
    CHECK(b.creates[0].key == key);
    b.made[key] = 0x7000;
    b.seen = {Lying(0x7000, 5.0f)};
    b.Tick();
    CHECK(b.sync.IdOf(0x7000) == Id(1, 7));
}

TEST_CASE("drops: a create the director gave up leaves a ghost: its late actor is not our roll") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    b.Tick(600);
    REQUIRE(b.creates.size() == 1);
    for (int i = 0; i < 55; ++i) {
        b.Tick(100);
    }
    REQUIRE(b.creates.size() == 1);  // no clock of ours: still asked after 5.5 s of play
    b.sync.SetGivenUp({b.creates[0].key});
    b.Tick(100);
    CHECK(b.creates.empty());
    CHECK(b.sync.Live() == 0);
    bool noted = false;
    for (const auto& n : b.sync.TakeNotes()) {
        noted = noted || n.find("could not be made here") != std::string::npos;
    }
    CHECK(noted);
    b.seen = {Lying(0x7000, 5.0f)};  // the director's actor came late: a ghost (it deletes it), never told
    b.Tick();
    b.Tick();
    CHECK(Of<proto::DropSpawn>(b.send).empty());
    CHECK(b.sync.Live() == 0);
}

TEST_CASE("drops: a player who comes in is told the drops still lying, where they are now") {
    Game a(1);
    a.Tick();
    a.seen = {Lying(0x1000, 5.0f), Lying(0x2000, 30.0f, kHeart)};
    a.Tick();
    REQUIRE(Of<proto::DropSpawn>(a.send).size() == 2);
    const std::uint64_t made_at = a.now;
    a.seen[0].position[0] = 6.0f;  // it rolled
    a.player = Vec3{30.0f, 0.0f, 0.0f};
    a.Gone(0x2000);  // we picked the heart up
    a.Tick();
    a.Tick();
    a.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    CHECK(Of<proto::DropTake>(a.send).size() == 1);

    a.sync.Receive(proto::DropAsk{2, "Another_Scene"});
    a.Tick(1000);
    CHECK(a.send.empty());
    a.sync.Receive(proto::DropAsk{2, kScene});
    a.Tick();
    CHECK(a.send.empty());
    a.Tick(CoopDrops::Sync::kTellAfterUs / kMs);
    const auto again = Of<proto::DropSpawn>(a.send);
    REQUIRE(again.size() == 1);
    CHECK(again[0].actor == kGreen);
    CHECK(again[0].flags == proto::drop_spawn::again);
    CHECK(again[0].position[0] == doctest::Approx(6.0f));
    CHECK(again[0].time_us == made_at);

    // The newcomer makes it at once.
    Game b(2);
    b.Tick();
    auto got = again[0];
    got.player_number = 1;
    b.sync.Receive(got);
    b.Tick();
    REQUIRE(b.creates.size() == 1);
    CHECK(b.creates[0].position[0] == doctest::Approx(6.0f));
}

TEST_CASE("drops: drops of another scene are not ours, a new scene forgets") {
    Game b(2);
    b.Tick();
    auto other = Told(1, 7, 5.0f, b.now);
    other.scene = "Another_Scene";
    b.sync.Receive(other);
    b.sync.Receive(Told(1, 8, 5.0f, b.now, "Enemy_ReDead"));  // not a drop: never made
    b.Tick(1000);
    CHECK(b.creates.empty());
    CHECK(b.sync.Known() == 0);

    b.sync.Receive(Told(1, 9, 5.0f, b.now));
    b.Tick();
    CHECK(b.sync.Known() == 1);
    std::vector<proto::Message> send;
    std::vector<Create> creates;
    std::vector<Remove> removes;
    b.sync.Tick("Another_Scene", 2, b.now + 33'000, {}, b.player, {}, {}, send, creates, removes);
    CHECK(b.sync.Known() == 0);
    CHECK(Of<proto::DropAsk>(send).size() == 1);
}

TEST_CASE("drops: at most 20 messages a second leave") {
    Game a(1);
    a.Tick();
    for (std::uint64_t i = 0; i < 50; ++i) {
        a.seen.push_back(Lying(0x1000 + i * 0x100, 10.0f * float(i)));
    }
    a.Tick();
    std::size_t sent = a.send.size();
    CHECK(sent <= CoopDrops::Sync::kSendsPerSecond);
    for (int i = 0; i < 30; ++i) {  // one second
        a.Tick();
        sent += a.send.size();
    }
    CHECK(sent <= 2 * CoopDrops::Sync::kSendsPerSecond + 1);
    for (int i = 0; i < 60; ++i) {
        a.Tick();
        sent += a.send.size();
    }
    CHECK(sent == 50);
}

TEST_CASE("drops: the remover deletes a live actor of that name, once") {
    namespace addr = CoopPuppet::addr;
    constexpr std::uint64_t base = 0x8000000;
    constexpr std::uint64_t actor = 0x40000000, other = 0x41000000, text = 0x50000000;
    FakeGuest guest;
    guest.Map(actor, 0x600);
    guest.Map(other, 0x600);
    guest.Map(text, 0x100);
    REQUIRE(guest.Write(text, "Obj_Rupee_Green", 16));
    REQUIRE(guest.Write(text + 0x40, "Obj_Rupee_Green_Big", 20));
    for (const std::uint64_t a : {actor, other}) {
        guest.Set(a + addr::kActorState, std::uint32_t{4});
        guest.Set(a + 0x538 + 0x10, a);
    }
    guest.Set(actor + 0x260, text);
    guest.Set(other + 0x260, text + 0x40);  // the address holds something else now

    CoopDrops::Remover remover;
    CHECK_FALSE(remover.Step(guest, false, 0, 0));
    remover.Want(base, {{other, kGreen}, {actor, kGreen}, {0x99000000, kGreen}});
    auto c = remover.Step(guest, false, 0, 0);
    REQUIRE(c);
    CHECK(c->function == base + addr::kRequestDelete);
    CHECK(c->x[0] == actor);
    CHECK(c->x[1] == 0);
    CHECK_FALSE(remover.Step(guest, true, 0, 0));
    CHECK(remover.TakeCount() == 1);
    // Still wanted the next frame: not asked twice.
    CHECK_FALSE(remover.Step(guest, false, 0, 16));

    // Not alive yet is looked at again.
    guest.Set(other + 0x260, text);
    guest.Set(other + addr::kActorState, std::uint32_t{3});
    CHECK_FALSE(remover.Step(guest, false, 0, 33));
    guest.Set(other + addr::kActorState, std::uint32_t{4});
    c = remover.Step(guest, false, 0, 50);
    REQUIRE(c);
    CHECK(c->x[0] == other);
    CHECK(remover.TakeCount() == 1);
}

TEST_CASE("drops: the director lets go of a released copy without deleting it") {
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
    guest.Set(actor + addr::kActorPosition, 9.0f);

    CoopSpawn::Director d;
    CoopSpawn::Copy copy;
    copy.key = (std::uint64_t{1} << 62) | 5;
    copy.actor = kGreen;
    copy.position = {1.0f, 2.0f, 3.0f};
    copy.place = false;
    d.SetDrops(base, {copy});
    REQUIRE(d.Step(guest, false, 0, 0));  // malloc
    auto c = d.Step(guest, true, block, 0);
    REQUIRE(c);
    CHECK(c->function == base + addr::kCreate);
    const std::uint64_t handle = c->x[3];
    d.Step(guest, true, 0, 0);
    guest.Set(handle, request);
    guest.Set(request, std::uint32_t{addr::kRequestReady});
    REQUIRE(d.Step(guest, false, 0, 16));
    d.Step(guest, true, actor, 16);
    CHECK_FALSE(d.Step(guest, false, 0, 33));
    CHECK(d.Live().at(copy.key) == actor);
    float x = 0.0f;
    REQUIRE(guest.Read(actor + addr::kActorPosition, &x, 4));
    CHECK(x == doctest::Approx(9.0f));  // not placed: it lies where it fell

    copy.act = CoopSpawn::Act::release;
    d.SetDrops(base, {copy});
    CHECK_FALSE(d.Step(guest, false, 0, 50));  // no delete call
    CHECK(d.Live().empty());
    // No longer listed at all: still nothing to delete, and never made again.
    d.SetDrops(base, {});
    CHECK_FALSE(d.Step(guest, false, 0, 66));
    copy.act = CoopSpawn::Act::show;
    d.SetDrops(base, {copy});
    CHECK_FALSE(d.Step(guest, false, 0, 83));
}

TEST_CASE("drops: a take held while the scene changes is never told") {
    Game a(1);
    a.Tick();
    a.seen = {Lying(0x1000, 5.0f)};
    a.Tick();
    a.player = Vec3{5.0f, 0.0f, 0.0f};
    a.Gone(0x1000);  // the door: actors unload first
    a.Tick();
    a.Tick();
    CHECK(Of<proto::DropTake>(a.send).empty());
    // Then the scene name changes.
    a.send.clear();
    a.creates.clear();
    a.removes.clear();
    a.now += 100 * kMs;
    a.sync.Tick("Another_Scene", 1, a.now, {}, a.player, {}, {}, a.send, a.creates, a.removes);
    for (int i = 0; i < 30; ++i) {
        a.now += 33 * kMs;
        a.send.clear();
        a.sync.Tick("Another_Scene", 1, a.now, {}, a.player, {}, {}, a.send, a.creates, a.removes);
        CHECK(Of<proto::DropTake>(a.send).empty());
    }
}

TEST_CASE("drops: drops going one after another within the hold are an unload") {
    Game a(1);
    a.Tick();
    a.seen = {Lying(0x1000, 5.0f), Lying(0x2000, 7.0f), Lying(0x3000, 9.0f)};
    a.Tick();
    a.player = Vec3{7.0f, 0.0f, 0.0f};
    a.Gone(0x1000);
    a.Tick();
    a.Tick();
    a.Gone(0x2000);
    a.Tick();
    a.Tick();
    a.Gone(0x3000);
    a.Tick();
    a.Tick();
    for (int i = 0; i < 30; ++i) {
        a.Tick();
        CHECK(Of<proto::DropTake>(a.send).empty());
    }
    CHECK(a.sync.Live() == 0);
}

TEST_CASE("drops: a take in the walk after the director let go still deletes the copy") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    b.Tick(600);
    REQUIRE(b.creates.size() == 1);
    const std::uint64_t key = b.creates[0].key;
    b.made[key] = 0x7000;
    b.seen = {Lying(0x7000, 5.0f)};
    b.Tick();
    REQUIRE(b.creates.size() == 1);
    CHECK(b.creates[0].release);
    // The director let go; in this same walk the take arrives.
    b.made.clear();
    b.sync.Receive(proto::DropTake{1, Id(1, 7), proto::DropTakeReason::picked_up});
    b.Tick();
    REQUIRE(b.removes.size() == 1);  // asked of the remover, not left to the director
    CHECK(b.removes[0] == Remove{0x7000, kGreen});
}

TEST_CASE("drops: a delete that never comes true is asked of the remover, never our roll") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    b.Tick(600);
    REQUIRE(b.creates.size() == 1);
    const std::uint64_t key = b.creates[0].key;
    b.made[key] = 0x7000;
    b.seen = {Lying(0x7000, 5.0f)};
    b.Tick();
    // Taken while the director still holds it: left to the director.
    b.sync.Receive(proto::DropTake{1, Id(1, 7), proto::DropTakeReason::picked_up});
    b.Tick();
    CHECK(b.removes.empty());
    // But it stays (the director had let go after all).
    b.made.clear();
    bool asked = false;
    for (int i = 0; i < 120; ++i) {
        b.Tick();
        CHECK(Of<proto::DropSpawn>(b.send).empty());
        asked = asked || !b.removes.empty();
    }
    CHECK(asked);
}

TEST_CASE("drops: after a short loss of the session the drops lying here are kept, not doubled") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    b.Tick(600);
    REQUIRE(b.creates.size() == 1);
    b.made[b.creates[0].key] = 0x7000;
    b.seen = {Lying(0x7000, 5.0f), Lying(0x2000, 20.0f, kHeart)};
    b.Tick();
    REQUIRE(Of<proto::DropSpawn>(b.send).size() == 1);  // our own heart
    const auto own = Of<proto::DropSpawn>(b.send)[0];
    b.made.clear();
    b.Tick();

    // The session drops and comes back: everything is forgotten.
    b.sync.Reset();
    b.Tick();
    REQUIRE(Of<proto::DropAsk>(b.send).size() == 1);
    // The others tell both again: ours (the heart) and P1's rupee.
    auto again_own = own;
    again_own.player_number = 1;
    again_own.flags = proto::drop_spawn::again;
    b.sync.Receive(again_own);
    b.sync.Receive(Told(1, 7, 5.0f, b.now, kGreen, proto::drop_spawn::again));
    b.Tick();
    CHECK(b.creates.empty());  // nothing made twice
    CHECK(b.sync.IdOf(0x7000) == Id(1, 7));
    CHECK(b.sync.IdOf(0x2000) == own.id);
    // And a pickup of the old rupee is still shared.
    b.player = Vec3{5.0f, 0.0f, 0.0f};
    b.Gone(0x7000);
    b.Tick();
    b.Tick();
    b.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    REQUIRE(Of<proto::DropTake>(b.send).size() == 1);
    CHECK(Of<proto::DropTake>(b.send)[0].id == Id(1, 7));
}

TEST_CASE("drops: a server time that steps back does not end the waits") {
    Game b(2);
    b.now = 10'000'000;
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    b.Tick(600);
    REQUIRE(b.creates.size() == 1);
    // The clock offset is measured again: two seconds back.
    b.now -= 2'000'000;
    b.Tick();
    REQUIRE(b.creates.size() == 1);  // still asked, not given up
    CHECK(b.sync.Live() == 1);
}

// ---------------------------------------------------------------- placed loot (#102)

namespace {

constexpr std::uint64_t kBushHash = 0x3e4fb463e9948383ULL;  // a Kokiri Forest bush's, from a player log

Seen Placed(std::uint64_t address, float x, std::uint64_t hash, std::string name = kHeart) {
    return Seen{address, std::move(name), {x, 0.0f, 0.0f}, hash};
}

proto::ObjectId PlacedId(std::uint64_t hash) {
    return {proto::ObjectKind::placed, 0, hash};
}

} // namespace

TEST_CASE("drops: a bush's placed loot is never rolled, its pickup is told by hash") {
    Game a(1);
    a.Tick();
    a.seen = {Placed(0x1000, 100.5f, kBushHash)};  // Link stands at 100
    a.Tick();
    CHECK(a.send.empty());  // every game has it: no DROP_SPAWN
    CHECK(a.creates.empty());
    CHECK(a.sync.Live() == 0);

    a.Gone(0x1000);
    a.Tick();
    a.Tick();
    CHECK(Of<proto::DropTake>(a.send).empty());  // held a moment
    a.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    const auto takes = Of<proto::DropTake>(a.send);
    REQUIRE(takes.size() == 1);
    CHECK(takes[0].id == PlacedId(kBushHash));
    CHECK(takes[0].reason == proto::DropTakeReason::picked_up);

    // The bush grows back with it while we stay: picked up already, it goes.
    a.seen = {Placed(0x5000, 100.5f, kBushHash)};
    a.Tick();
    REQUIRE(a.removes.size() == 1);
    CHECK(a.removes[0] == Remove{0x5000, kHeart});
    CHECK(Of<proto::DropTake>(a.send).empty());
}

TEST_CASE("drops: placed loot taken in another game is deleted here, also when it loads later") {
    Game b(2);
    b.Tick();
    b.seen = {Placed(0x1000, 40.0f, kBushHash), Placed(0x2000, 41.0f, 0x1234)};
    b.Tick();
    b.sync.Receive(proto::DropTake{1, PlacedId(kBushHash), proto::DropTakeReason::picked_up});
    b.Tick();
    REQUIRE(b.removes.size() == 1);
    CHECK(b.removes[0] == Remove{0x1000, kHeart});
    b.Tick();
    CHECK(b.removes.empty());  // asked once
    b.Tick(CoopDrops::Sync::kDeleteWaitUs / kMs + 1);
    CHECK(b.removes.size() == 1);  // a delete that never came true is asked again

    // Ours went: never told as a pickup of ours, wherever Link stands.
    b.player = Vec3{40.0f, 0.0f, 0.0f};
    b.Gone(0x1000);
    for (int i = 0; i < 30; ++i) {
        b.Tick();
        CHECK(Of<proto::DropTake>(b.send).empty());
    }

    // A take for loot not loaded here yet: it goes when it shows up.
    b.sync.Receive(proto::DropTake{1, PlacedId(0x9999), proto::DropTakeReason::picked_up});
    b.Tick();
    b.seen.push_back(Placed(0x3000, 80.0f, 0x9999));
    b.Tick();
    REQUIRE(b.removes.size() == 1);
    CHECK(b.removes[0].address == 0x3000);
}

TEST_CASE("drops: placed loot unloaded far away is not a pickup, a row of hearts taken at once is") {
    Game a(1);
    a.Tick();
    a.seen = {Placed(0x1000, 120.0f, 0x11), Placed(0x2000, 100.2f, 0x21), Placed(0x3000, 100.4f, 0x22),
              Placed(0x4000, 100.6f, 0x23)};
    a.Tick();
    a.Gone(0x1000);  // 20 m away: unloaded
    a.Tick();
    a.Tick();
    a.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    CHECK(Of<proto::DropTake>(a.send).empty());

    // Link runs through three hearts within one walk: three pickups.
    a.Gone(0x2000);
    a.Gone(0x3000);
    a.Gone(0x4000);
    a.Tick();
    a.Tick();
    a.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    CHECK(Of<proto::DropTake>(a.send).size() == 3);
}

TEST_CASE("drops: placed loot gone with no Link is not taken, and a new scene forgets the takes") {
    Game a(1);
    a.Tick();
    a.seen = {Placed(0x1000, 100.0f, kBushHash)};
    a.Tick();
    a.Gone(0x1000);
    a.Tick();
    a.Tick();
    a.player.reset();  // Link left the list within the hold: an unload
    a.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    CHECK(Of<proto::DropTake>(a.send).empty());
    a.player = Vec3{100.0f, 0.0f, 0.0f};
    a.seen = {Placed(0x5000, 100.0f, kBushHash)};
    a.Tick();
    CHECK(a.removes.empty());  // still ours to take

    a.sync.Receive(proto::DropTake{2, PlacedId(kBushHash), proto::DropTakeReason::picked_up});
    a.Tick();
    CHECK(a.removes.size() == 1);
    // Another scene and back: the game lays the bush's loot out again.
    a.now += 33 * kMs;
    a.sync.Tick("Another_Scene", a.self, a.now, {}, a.player, {}, {}, a.send, a.creates, a.removes);
    a.Tick();
    a.removes.clear();
    a.Tick();
    CHECK(a.removes.empty());
}

TEST_CASE("drops: a player who comes in is told the placed loot already taken") {
    Game a(1);
    a.Tick();
    a.sync.Receive(proto::DropTake{2, PlacedId(kBushHash), proto::DropTakeReason::picked_up});
    a.Tick();
    a.sync.Receive(proto::DropAsk{3, kScene});
    a.Tick();
    a.Tick(CoopDrops::Sync::kTellAfterUs / kMs);
    const auto takes = Of<proto::DropTake>(a.send);
    REQUIRE(takes.size() == 1);
    CHECK(takes[0].id == PlacedId(kBushHash));

    // The newcomer deletes its own when the game lays it out.
    Game c(3);
    c.Tick();
    auto told = takes[0];
    told.player_number = 1;
    c.sync.Receive(told);
    c.seen = {Placed(0x1000, 0.0f, kBushHash)};
    c.Tick();
    REQUIRE(c.removes.size() == 1);
    CHECK(c.removes[0].address == 0x1000);
}

TEST_CASE("drops: our drop unloaded here and listed again is the same drop, never told again (#40)") {
    Game a(1);
    a.Tick();
    a.seen = {Lying(0x1000, 60.0f)};
    a.Tick();
    const auto told = Of<proto::DropSpawn>(a.send);
    REQUIRE(told.size() == 1);
    // Link far away: it leaves our list (unloaded here), then the same actor is listed again, several times.
    for (int round = 0; round < 5; ++round) {
        a.Gone(0x1000);
        a.Tick();
        a.Tick();
        CHECK(a.sync.Live() == 0);
        a.seen = {Lying(0x1000, 60.0f)};
        a.Tick();
        CHECK(Of<proto::DropSpawn>(a.send).empty());  // no new roll, no new id
        CHECK(a.sync.IdOf(0x1000) == told[0].id);
        CHECK(a.sync.Live() == 1);
    }
    // Picked up later: told once, under its first id.
    a.player = Vec3{60.0f, 0.0f, 0.0f};
    a.Gone(0x1000);
    a.Tick();
    a.Tick();
    a.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    const auto takes = Of<proto::DropTake>(a.send);
    REQUIRE(takes.size() == 1);
    CHECK(takes[0].id == told[0].id);
}

TEST_CASE("drops: another game's copy unloaded here and listed again is not told as ours (#40)") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 60.0f, b.now));
    b.Tick();
    b.Tick(CoopDrops::Sync::kAdoptWaitUs / kMs);
    REQUIRE(b.creates.size() == 1);
    b.made[b.creates[0].key] = 0x7000;
    b.seen = {Lying(0x7000, 60.0f)};
    b.Tick();
    b.made.clear();  // the director let go
    b.Tick();
    b.Gone(0x7000);
    b.Tick();
    b.Tick();
    b.seen = {Lying(0x7000, 60.0f)};
    b.Tick();
    CHECK(Of<proto::DropSpawn>(b.send).empty());
    CHECK(b.sync.IdOf(0x7000) == Id(1, 7));
}

TEST_CASE("drops: a drop taken elsewhere while unloaded here is deleted when listed again (#40)") {
    Game a(1);
    a.Tick();
    a.seen = {Lying(0x1000, 60.0f)};
    a.Tick();
    const auto told = Of<proto::DropSpawn>(a.send);
    REQUIRE(told.size() == 1);
    a.Gone(0x1000);
    a.Tick();
    a.Tick();
    a.sync.Receive(proto::DropTake{2, told[0].id, proto::DropTakeReason::picked_up});
    a.Tick();
    a.seen = {Lying(0x1000, 60.0f)};
    a.Tick();
    CHECK(Of<proto::DropSpawn>(a.send).empty());
    REQUIRE(a.removes.size() == 1);
    CHECK(a.removes[0] == Remove{0x1000, kGreen});
}

TEST_CASE("drops: another drop at an unloaded drop's address but elsewhere is a new roll (#40)") {
    Game a(1);
    a.Tick();
    a.seen = {Lying(0x1000, 60.0f)};
    a.Tick();
    REQUIRE(Of<proto::DropSpawn>(a.send).size() == 1);
    a.Gone(0x1000);
    a.Tick();
    a.Tick();
    a.seen = {Lying(0x1000, 90.0f)};  // the game reused the address for a new rupee far from the old one
    a.Tick();
    CHECK(Of<proto::DropSpawn>(a.send).size() == 1);
}
