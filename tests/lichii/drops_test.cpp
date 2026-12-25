// Tests for shared drops (lichii/hook/coop_drops.cpp): which roll stays, the
// pickups and the late joiner, the remover's calls at the cave, and the spawn
// director letting go of a copy.
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <optional>
#include <set>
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
    std::map<std::uint64_t, std::uint64_t> made;
    // design-drop-owner-roll-0142: what the create wrap says of each new own drop actor. By default our game is the
    // roller of every drop it rolls (the old tests' "our roll"); `unshared` ones have no shared maker (rule 1) and
    // `not_roller` ones are supply rolls for a thing another game rolls, by source.
    std::set<std::uint64_t> rolled, unshared;
    bool no_maker = false;  // fix-regress-lichii-0144: no roll gets a source (the maker never found, or the switch off)
    std::map<std::uint64_t, proto::ObjectId> not_roller;
    std::map<std::uint64_t, proto::ObjectId> source_of;  // a chosen source (default: one per actor)
    std::vector<proto::Message> send;
    std::vector<Create> creates;
    std::vector<Remove> removes;

    explicit Game(std::uint8_t number) : self(number) {}

    void Tick(std::uint64_t ms = 33) {
        now += ms * kMs;
        send.clear();
        creates.clear();
        removes.clear();
        std::vector<CoopDrops::RollSource> rolls;
        for (const Seen& s : seen) {
            const bool copy = std::any_of(made.begin(), made.end(), [&](const auto& m) { return m.second == s.address; });
            if (s.hash != 0 || copy || !rolled.insert(s.address).second || unshared.contains(s.address) ||
            no_maker) {
                continue;
            }
            CoopDrops::RollSource r{s.name, s.position, {proto::ObjectKind::placed, 0, 0x5000 + s.address}, 0};
            if (const auto it = source_of.find(s.address); it != source_of.end()) r.source = it->second;
            if (const auto it = not_roller.find(s.address); it != not_roller.end()) {
                r.source = it->second;
                r.roller = false;
            }
            rolls.push_back(r);
        }
        sync.AddRolls(std::move(rolls));
        sync.Tick(kScene, self, now, seen, player, made, send, creates, removes);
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
    CHECK(told[0].flags == proto::drop_spawn::sourced);  // design-drop-owner-roll-0142: we rolled it, with its source
    CHECK(a.sync.IdOf(0x2000) == told[0].id);
    CHECK(a.creates.empty());

    a.Tick();
    CHECK(a.send.empty());
    CHECK(a.sync.Live() == 1);
}

TEST_CASE("drops: a pickup made for our own player alone is never told") {
    Game g(1);
    g.Tick();
    g.sync.SetLocalPickups({{0, kHeart, {5.0f, 0.0f, 0.0f}}});  // asked, its actor not known yet
    g.seen = {Lying(0x100, 5.5f, kHeart), Lying(0x200, 50.0f, kHeart)};
    for (int i = 0; i < 3; ++i) {
        g.Tick();
        for (const auto& s : Of<proto::DropSpawn>(g.send)) CHECK(s.position[0] == 50.0f);  // a roll elsewhere is told
    }
    CHECK_FALSE(g.sync.IdOf(0x100));
    CHECK(g.sync.IdOf(0x200));
    g.sync.SetLocalPickups({{0x100, kHeart, {5.0f, 0.0f, 0.0f}}});
    g.Tick();
    g.sync.SetLocalPickups({});  // the list lets go of it as it leaves: still ours
    g.Tick();
    CHECK_FALSE(g.sync.IdOf(0x100));
    g.player = Vec3{5.0f, 0.0f, 0.0f};
    g.seen = {Lying(0x200, 50.0f, kHeart)};  // our Link took it: nobody is told
    for (int i = 0; i < 40; ++i) {
        g.Tick();
        CHECK(Of<proto::DropTake>(g.send).empty());
    }
}

TEST_CASE("drops: another game's drop is made here, then let go of") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    // fix-regress-lichii-0144: an unsourced drop waits kAdoptWaitUs for our own roll of the same thing (v0.14.3)
    CHECK(b.creates.empty());
    b.Tick(600);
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
    CHECK(again[0].flags == (proto::drop_spawn::again | proto::drop_spawn::sourced));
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
    b.sync.Tick("Another_Scene", 2, b.now + 33'000, {}, b.player, {}, send, creates, removes);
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
    a.sync.Tick("Another_Scene", 1, a.now, {}, a.player, {}, a.send, a.creates, a.removes);
    for (int i = 0; i < 30; ++i) {
        a.now += 33 * kMs;
        a.send.clear();
        a.sync.Tick("Another_Scene", 1, a.now, {}, a.player, {}, a.send, a.creates, a.removes);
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

TEST_CASE("fix-boss-end-black-0153: drops: a new session's clock starts low: all our drops are still told") {
    Game a(1);
    a.now = 840'000'000;  // the first hosting's clock
    a.Tick();
    a.sync.Reset();
    a.now = 1'000'000;  // the next server's starts again
    a.Tick();
    // More than one second's worth of messages: the rest needs the clock to go on.
    constexpr std::size_t kDrops = 60;
    for (std::size_t i = 0; i < kDrops; ++i) {
        a.seen.push_back(Lying(0x2000 + i * 0x100, static_cast<float>(i) * 20.0f, kBlue));
    }
    std::size_t told = 0;
    for (int i = 0; i < 100; ++i) {
        a.Tick(100);
        told += Of<proto::DropSpawn>(a.send).size();
    }
    CHECK(told == kDrops);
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
    a.sync.Tick("Another_Scene", a.self, a.now, {}, a.player, {}, a.send, a.creates, a.removes);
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
    a.rolled.erase(0x1000);           // (a new create, so a new roll)
    a.Tick();
    CHECK(Of<proto::DropSpawn>(a.send).size() == 1);
}

// design-shared-pickups-0143 P2: the drops our own Link picked up, for the item pickup share.
TEST_CASE("drops: TakePicked names our own fresh pickups only, when their take is told") {
    Game a(1);
    a.Tick();
    a.seen = {Lying(0x1000, 5.0f), Lying(0x2000, 30.0f)};
    a.Tick();
    const std::uint64_t seen_at = a.now;  // the last walk the first lay on the list
    REQUIRE(Of<proto::DropSpawn>(a.send).size() == 2);

    // Made drop, Link on it: named once its DROP_TAKE is told (after the hold), with when it was last seen.
    a.player = Vec3{5.5f, 0.0f, 0.0f};
    a.Gone(0x1000);
    a.Tick();
    a.Tick();
    CHECK(a.sync.TakePicked().empty());  // held: an unload could still call it off
    a.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    REQUIRE(Of<proto::DropTake>(a.send).size() == 1);
    auto picked = a.sync.TakePicked();
    REQUIRE(picked.size() == 1);
    CHECK(picked[0] == Sync::Picked{kGreen, seen_at});
    CHECK(a.sync.TakePicked().empty());  // taken once

    // A blink-out (reason gone) is no pickup of ours.
    a.player = Vec3{20.0f, 0.0f, 0.0f};
    a.Gone(0x2000);
    a.Tick();
    a.Tick();
    a.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    REQUIRE(Of<proto::DropTake>(a.send).size() == 1);
    CHECK(Of<proto::DropTake>(a.send)[0].reason == proto::DropTakeReason::gone);
    CHECK(a.sync.TakePicked().empty());

    // Placed loot our Link stood on: named too.
    a.player = Vec3{100.0f, 0.0f, 0.0f};
    a.seen = {Placed(0x3000, 100.5f, kBushHash)};
    a.Tick();
    const std::uint64_t placed_at = a.now;
    a.Gone(0x3000);
    a.Tick();
    a.Tick();
    a.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    REQUIRE(Of<proto::DropTake>(a.send).size() == 1);
    picked = a.sync.TakePicked();
    REQUIRE(picked.size() == 1);
    CHECK(picked[0] == Sync::Picked{kHeart, placed_at});

    // A player comes in: the placed take is told again (an old pickup), never named again.
    a.sync.Receive(proto::DropAsk{3, kScene});
    a.Tick();
    a.Tick(CoopDrops::Sync::kTellAfterUs / kMs);
    CHECK_FALSE(Of<proto::DropTake>(a.send).empty());
    CHECK(a.sync.TakePicked().empty());

    // Another game's take is not ours.
    a.sync.Receive(proto::DropTake{2, PlacedId(0x7777), proto::DropTakeReason::picked_up});
    a.Tick();
    CHECK(a.sync.TakePicked().empty());
}

TEST_CASE("drops: TakePicked names nothing for a take called off (an unload, Link gone, a new scene)") {
    Game a(1);
    a.Tick();
    a.seen = {Lying(0x1000, 100.5f), Lying(0x2000, 101.0f), Lying(0x3000, 101.5f), Placed(0x4000, 100.2f, kBushHash)};
    a.Tick();
    // Three of ours gone in one walk beside Link: an unload, not pickups.
    a.Gone(0x1000);
    a.Gone(0x2000);
    a.Gone(0x3000);
    a.Tick();
    a.Tick();
    a.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    CHECK(Of<proto::DropTake>(a.send).empty());
    CHECK(a.sync.TakePicked().empty());
    // The placed one gone, then Link gone within the hold: called off.
    a.Gone(0x4000);
    a.Tick();
    a.Tick();
    a.player.reset();
    a.Tick(CoopDrops::Sync::kTakeHoldUs / kMs);
    CHECK(Of<proto::DropTake>(a.send).empty());
    CHECK(a.sync.TakePicked().empty());
}

// design-drop-owner-roll-0142 phase 1: the owner's roll is the drop.
TEST_CASE("drops: the roller verdict, one rule each (design-drop-owner-roll-0142 P1)") {
    using CoopDrops::MakerRow;
    using CoopDrops::Verdict;
    using CoopDrops::VerdictOf;
    using CoopDrops::Stops;
    // 1. no shared thing (solo, an unshared actor): the game's own roll passes.
    CHECK(VerdictOf(nullptr) == Verdict::unshared);
    CHECK_FALSE(Stops(Verdict::unshared));
    MakerRow r;
    r.id = {proto::ObjectKind::placed, 0, 0x99};
    // 7. a copy (killed by the owner's write, by its own hand, a crate, a Mover-missed own death): stopped.
    CHECK(VerdictOf(&r) == Verdict::copy);
    CHECK(Stops(VerdictOf(&r)));
    // 6. a lifeless copy dies by our hand: we roll.
    r.lifeless = true;
    CHECK(VerdictOf(&r) == Verdict::lifeless);
    CHECK_FALSE(Stops(VerdictOf(&r)));
    // 5. ours: we roll.
    r.lifeless = false;
    r.owned = true;
    CHECK(VerdictOf(&r) == Verdict::owned);
    CHECK_FALSE(Stops(VerdictOf(&r)));
    // 4. another game's Link moves it (a thrown pot), even when we own it: stopped, the mover rolls where it lands.
    r.moved_by_other = true;
    CHECK(VerdictOf(&r) == Verdict::moved_elsewhere);
    CHECK(Stops(VerdictOf(&r)));
    // 3. our Link moves it: we roll.
    r.moved_by_us = true;
    CHECK(VerdictOf(&r) == Verdict::moved_here);
    CHECK_FALSE(Stops(VerdictOf(&r)));
    // 2. its roller's word said it dead first (an owner's OBJECT_REMOVE dead, a mover's break): stopped, before rule 6.
    r = MakerRow{};
    r.lifeless = true;
    r.died_by_word = true;
    CHECK(VerdictOf(&r) == Verdict::by_word);
    CHECK(Stops(VerdictOf(&r)));
}

// census-families-rest-0152 p12: a break written into one of our actors is the roller's word unless the actor was ours
// and nobody else moved it (design-drop-owner-roll-0142 rule 2: a copy's break told to its owner is rule 5's).
TEST_CASE("drops: a copy's break told to the owner leaves the owner's roll (census p12)") {
    using CoopDrops::MakerRow;
    using CoopDrops::Verdict;
    CoopDrops::BreakWords words;
    const auto verdict = [&words](std::uint64_t at, bool written, bool owned, bool moved_by_other) {
        MakerRow r;
        r.owned = owned;
        r.moved_by_other = moved_by_other;
        r.died_by_word = words.IsWord(at, written, owned, moved_by_other);
        return CoopDrops::VerdictOf(&r);
    };
    // A pot or a palm fruit of ours that a copy's player broke in place: we roll, and only we.
    CHECK(verdict(0x100, false, true, false) == Verdict::owned);
    CHECK(verdict(0x100, true, true, false) == Verdict::owned);
    CHECK(verdict(0x100, true, true, false) == Verdict::owned);
    // Ours, but another player threw it: it broke and rolled there, also once their moves are old.
    CHECK(verdict(0x200, true, true, true) == Verdict::by_word);
    CHECK(verdict(0x200, true, true, false) == Verdict::by_word);
    // The owner broke its own; the id is handed to us while our crate is still breaking: no second roll.
    CHECK(verdict(0x300, true, false, false) == Verdict::by_word);
    CHECK(verdict(0x300, true, true, false) == Verdict::by_word);
    // The actor left the walk: its address starts afresh.
    words.Keep({});
    CHECK(verdict(0x300, true, true, false) == Verdict::owned);
    // The break was put back (restored): afresh too.
    CHECK(verdict(0x200, false, true, false) == Verdict::owned);
}

TEST_CASE("drops: the maker is the shared thing nearest the create argument in its caller's frame (P1 guess)") {
    std::map<std::uint64_t, std::uint64_t> words;  // a fake stack, u64 words
    const auto read = [&words](std::uint64_t at, void* out, std::size_t size) {
        auto* w = static_cast<std::uint64_t*>(out);
        for (std::size_t i = 0; i < size / 8; ++i) {
            const auto it = words.find(at + i * 8);
            w[i] = it == words.end() ? 0 : it->second;
        }
        return true;
    };
    CoopDrops::Makers makers;
    const std::uint64_t arg = 0x7f0000100;
    words[arg + 0x40] = 0x1111000;   // a pot we own, 0x40 above
    words[arg - 0x18] = 0x2222000;   // an enemy copy, 0x18 below: nearer
    words[arg + 0x8] = 0x3333000;    // not a shared thing
    std::map<std::uint64_t, CoopDrops::MakerRow> rows;
    rows[0x1111000].owned = true;
    rows[0x2222000].id = {proto::ObjectKind::placed, 0, 0x22};
    makers.Publish(rows);
    const auto found = makers.InFrame(read, arg);
    REQUIRE(found);
    CHECK(found->address == 0x2222000);
    CHECK(found->offset == -0x18);
    CHECK(CoopDrops::Stops(CoopDrops::VerdictOf(&found->row)));
    words.erase(arg - 0x18);
    REQUIRE(makers.InFrame(read, arg));
    CHECK(makers.InFrame(read, arg)->address == 0x1111000);
    makers.Clear();
    CHECK_FALSE(makers.InFrame(read, arg));  // nothing published: the game's own roll (rule 1)
}

TEST_CASE("drops: our roller's common roll is told with its source, never paired by place (P1)") {
    Game a(1);
    a.Tick();
    const proto::ObjectId pot{proto::ObjectKind::placed, 0, 0x55};
    a.source_of[0x100] = pot;
    a.seen = {Lying(0x100, 2.2f, kBlue)};
    a.Tick();
    const auto told = Of<proto::DropSpawn>(a.send);
    REQUIRE(told.size() == 1);
    CHECK((told[0].flags & proto::drop_spawn::sourced) != 0);
    CHECK(told[0].source == pot);
    CHECK(a.sync.Sourced() == 1);
    // Another game's unsourced roll beside it (an older pairing) never takes its place.
    a.sync.Receive(Told(2, 9, 2.0f, a.now, kBlue, proto::drop_spawn::owned));
    a.Tick();
    CHECK(a.removes.empty());
}

TEST_CASE("drops: the roller's sourced drop is made at once, and beats our own for the same source (P1)") {
    const proto::ObjectId pot{proto::ObjectKind::placed, 0, 0x55};
    // A copy here: our own roll was stopped at the create; the roller's drop is made with no adopt wait.
    Game b(2);
    b.Tick();
    proto::DropSpawn theirs = Told(1, 7, 3.0f, b.now, kBlue, proto::drop_spawn::sourced);
    theirs.source = pot;
    b.sync.Receive(theirs);
    b.Tick();
    REQUIRE(b.creates.size() == 1);
    CHECK(b.creates[0].name == kBlue);
    // A race: we rolled for the same source too and told it; the roller's came first (the server withheld ours).
    Game c(3);
    c.Tick();
    c.source_of[0x300] = pot;
    c.seen = {Lying(0x300, 3.0f, kBlue)};
    c.Tick();
    REQUIRE(Of<proto::DropSpawn>(c.send).size() == 1);
    c.sync.Receive(theirs);
    c.Tick();
    // Ours is kept as theirs (the same kind) or deleted: never two.
    CHECK(c.sync.Live() == 1);
}

TEST_CASE("drops: two things side by side in one walk leave two drops for everyone (P2)") {
    Game a(1);
    Game b(2);
    a.Tick();
    b.Tick();
    a.seen = {Lying(0x100, 2.0f, kBlue), Lying(0x101, 3.0f, kBlue)};  // two pots 1 m apart, broken together
    a.Tick();
    const auto told = Of<proto::DropSpawn>(a.send);
    REQUIRE(told.size() == 2);
    CHECK(told[0].source != told[1].source);
    for (const auto& m : told) b.sync.Receive(m);
    b.Tick();
    CHECK(b.creates.size() == 2);
}

TEST_CASE("drops: our supply roll of the roller's kind for the same source is that drop (P2)") {
    const proto::ObjectId bokoblin{proto::ObjectKind::placed, 0, 0x77};
    Game b(2);
    b.Tick();
    // The roller's heart for it comes first: never made here by itself ...
    proto::DropSpawn theirs = Told(1, 7, 3.0f, b.now, kHeart, proto::drop_spawn::sourced);
    theirs.source = bokoblin;
    b.sync.Receive(theirs);
    b.Tick();
    CHECK(b.creates.empty());
    // ... but our own heart for the same thing is kept as it: one actor, its pickup shared.
    b.not_roller[0x200] = bokoblin;
    b.seen = {Lying(0x200, 3.2f, kHeart)};
    b.Tick();
    CHECK(Of<proto::DropSpawn>(b.send).empty());
    CHECK(b.sync.IdOf(0x200) == theirs.id);
    CHECK(b.sync.Adopted() == 1);
    // The other order: ours waits for theirs.
    Game c(3);
    c.Tick();
    c.not_roller[0x300] = bokoblin;
    c.seen = {Lying(0x300, 3.0f, kHeart)};
    c.Tick();
    CHECK_FALSE(c.sync.IdOf(0x300));
    c.sync.Receive(theirs);
    c.Tick();
    CHECK(c.sync.IdOf(0x300) == theirs.id);
    CHECK(c.removes.empty());
}

TEST_CASE("drops: a non-roller's lone supply roll stays its player's own, the roller's other kind is not made (P2)") {
    const proto::ObjectId bokoblin{proto::ObjectKind::placed, 0, 0x77};
    Game b(2);
    b.Tick();
    b.not_roller[0x200] = bokoblin;
    b.seen = {Lying(0x200, 3.0f, kStick)};
    b.Tick();
    b.Tick(600);  // past kAdoptWaitUs: no roller's stick came
    CHECK(b.sync.KeptOwn() == 1);
    CHECK_FALSE(b.sync.IdOf(0x200));
    proto::DropSpawn theirs = Told(1, 7, 3.0f, b.now, kHeart, proto::drop_spawn::sourced);
    theirs.source = bokoblin;
    b.sync.Receive(theirs);
    b.Tick();
    CHECK(b.creates.empty());  // the roller's heart is its player's own
    CHECK(b.removes.empty());  // our stick stays
    // Its pickup is never told.
    b.Gone(0x200);
    b.player = Vec3{3.0f, 0.0f, 0.0f};
    b.Tick();
    b.Tick();
    b.Tick(600);
    CHECK(Of<proto::DropTake>(b.send).empty());
}

TEST_CASE("drops: a roll with no shared maker found is told with no source and paired, never kept apart (fix-regress-lichii-0144)") {
    // Before the fix: kept here only and never told, so each game kept its own drop for the same kill.
    Game a(1), b(2);
    a.Tick();
    b.Tick();
    a.unshared.insert(0x100);
    b.unshared.insert(0x200);
    a.seen = {Lying(0x100, 2.0f, kGreen)};
    b.seen = {Lying(0x200, 2.4f, kBlue)};
    a.Tick();
    b.Tick();
    const auto from_a = Of<proto::DropSpawn>(a.send);
    const auto from_b = Of<proto::DropSpawn>(b.send);
    REQUIRE(from_a.size() == 1);
    REQUIRE(from_b.size() == 1);
    CHECK((from_a[0].flags & proto::drop_spawn::sourced) == 0);
    CHECK(a.sync.Paired() == 1);
    CHECK(a.sync.KeptOwn() == 0);
    a.sync.Receive(from_b[0]);
    b.sync.Receive(from_a[0]);
    a.Tick();
    b.Tick();
    // One winner shown everywhere: P1's green. B's blue goes, the green is made there.
    CHECK(a.removes.empty());
    REQUIRE(b.removes.size() == 1);
    CHECK(b.removes[0] == Remove{0x200, kBlue});
    REQUIRE(b.creates.size() == 1);
    CHECK(b.creates[0].name == kGreen);
    a.Tick(1000);
    CHECK(a.creates.empty());
    CHECK(a.sync.Live() == 1);
}

TEST_CASE("drops: the roller's sourced drop beats a missed maker's unsourced roll of the same thing (fix-regress-lichii-0144)") {
    const proto::ObjectId pot{proto::ObjectKind::placed, 0, 0x55};
    proto::DropSpawn theirs = Told(1, 7, 3.0f, 0, kBlue, proto::drop_spawn::sourced);
    theirs.source = pot;
    // B's create wrap missed the maker: its copy's roll was not stopped. Theirs first: ours is it.
    Game b(2);
    b.Tick();
    theirs.time_us = b.now;
    b.sync.Receive(theirs);
    b.unshared.insert(0x200);
    b.seen = {Lying(0x200, 3.3f, kBlue)};
    b.Tick();
    CHECK(Of<proto::DropSpawn>(b.send).empty());
    CHECK(b.sync.IdOf(0x200) == theirs.id);
    CHECK(b.removes.empty());
    // Ours first (told unsourced), theirs after: ours is kept as theirs, nothing more made.
    Game c(3);
    c.Tick();
    c.unshared.insert(0x300);
    c.seen = {Lying(0x300, 3.3f, kBlue)};
    c.Tick();
    const auto from_c = Of<proto::DropSpawn>(c.send);
    REQUIRE(from_c.size() == 1);
    theirs.time_us = c.now;
    c.sync.Receive(theirs);
    c.Tick();
    CHECK(c.sync.IdOf(0x300) == theirs.id);
    CHECK(c.removes.empty());
    c.Tick(1000);
    CHECK(c.creates.empty());
    CHECK(c.sync.Live() == 1);
    // The roller keeps its own and makes nothing for C's.
    Game a(1);
    a.Tick();
    a.source_of[0x100] = pot;
    a.seen = {Lying(0x100, 3.0f, kBlue)};
    a.Tick();
    auto to_a = from_c[0];
    to_a.time_us = a.now;
    a.sync.Receive(to_a);
    a.Tick();
    a.Tick(1000);
    CHECK(a.removes.empty());
    CHECK(a.creates.empty());
    CHECK(a.sync.Live() == 1);
}

TEST_CASE("drops: another game's unsourced lone roll is made here after the adopt wait (fix-regress-lichii-0144)") {
    Game b(2);
    b.Tick();
    b.sync.Receive(Told(1, 7, 5.0f, b.now));
    b.Tick();
    CHECK(b.creates.empty());  // (our own roll for it may still come: kAdoptWaitUs)
    b.Tick(600);
    REQUIRE(b.creates.size() == 1);
    CHECK(b.creates[0].name == kGreen);
}

TEST_CASE("drops: no maker found: both games rolled: the lower number's stays, the same kind is kept in place (v0.14.3 pairing, fix-regress-lichii-0144)") {
    Game a(1), b(2);
    a.no_maker = b.no_maker = true;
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

TEST_CASE("drops: no maker found: both games rolled another kind: the loser's is deleted and the winner's made (v0.14.3 pairing, fix-regress-lichii-0144)") {
    Game b(2);
    b.no_maker = true;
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

TEST_CASE("drops: no maker found: a stick against a nut: each player keeps their own, nothing is made (row 168) (v0.14.3 pairing, fix-regress-lichii-0144)") {
    Game b(2);
    b.no_maker = true;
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

TEST_CASE("drops: no maker found: a third game ends with the same drop whatever order the rolls came in (v0.14.3 pairing, fix-regress-lichii-0144)") {
    const auto low = Told(1, 7, 5.0f, 1'000'000);
    const auto high = Told(2, 9, 5.5f, 1'200'000, kHeart);
    for (int order = 0; order < 2; ++order) {
        Game c(3);
        c.no_maker = true;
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

TEST_CASE("drops: no maker found: our roll within the wait is kept as the winner's (v0.14.3 pairing, fix-regress-lichii-0144)") {
    Game b(2);
    b.no_maker = true;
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

TEST_CASE("drops: no maker found: rolls far apart in place or time are different things (v0.14.3 pairing, fix-regress-lichii-0144)") {
    Game b(2);
    b.no_maker = true;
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

TEST_CASE("drops: no maker found: our roll that comes after the winner's copy was made is deleted (v0.14.3 pairing, fix-regress-lichii-0144)") {
    Game b(2);
    b.no_maker = true;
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

TEST_CASE("drops: no maker found: a stick against a stick is still one drop for all (row 168) (v0.14.3 pairing, fix-regress-lichii-0144)") {
    Game b(2);
    b.no_maker = true;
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

// fix-drops-own-number-rejoin-0153: the other games kept a drop we made while we were away and tell it again when we
// come back, under our own number.
TEST_CASE("drops: a drop we made and left lying is made here again when we come back") {
    Game a(1);
    a.Tick();
    a.seen = {Lying(0x1000, 5.0f, kBlue)};
    a.Tick();
    REQUIRE(Of<proto::DropSpawn>(a.send).size() == 1);
    proto::DropSpawn told = Of<proto::DropSpawn>(a.send)[0];
    REQUIRE(told.id.maker == 1);

    // We leave: the scene's drops are forgotten here. Back in, nothing of it lies here.
    std::vector<proto::Message> send;
    std::vector<Create> creates;
    std::vector<Remove> removes;
    a.sync.Tick("Another_Scene", 1, a.now + 33 * kMs, {}, a.player, {}, send, creates, removes);
    a.seen.clear();
    a.Tick(5000);
    CHECK(Of<proto::DropAsk>(a.send).size() == 1);

    told.player_number = 2;  // the game that still shows it
    told.flags |= proto::drop_spawn::again;
    a.sync.Receive(told);
    a.Tick();
    REQUIRE(a.creates.size() == 1);
    CHECK(a.creates[0].name == kBlue);
    a.made[a.creates[0].key] = 0x7000;
    a.seen = {Lying(0x7000, 5.0f, kBlue)};
    a.Tick();
    CHECK(a.sync.IdOf(0x7000) == told.id);
    CHECK(Of<proto::DropSpawn>(a.send).empty());  // the same drop, no new roll

    // Taken in the other game: gone here too.
    a.made.clear();
    proto::DropTake take{2, told.id, proto::DropTakeReason::picked_up};
    a.sync.Receive(take);
    a.Tick();
    REQUIRE(a.removes.size() == 1);
    CHECK(a.removes[0] == Remove{0x7000, kBlue});
}

TEST_CASE("drops: all the drops one thing of ours left come back, not only the last one told") {
    Game a(1);
    a.Tick();
    const proto::ObjectId pot{proto::ObjectKind::placed, 0, 0x77};
    for (std::uint64_t n = 1; n <= 3; ++n) {
        proto::DropSpawn s = Told(1, n, 5.0f * static_cast<float>(n), 500'000, kBlue,
                                  proto::drop_spawn::sourced | proto::drop_spawn::again);
        s.player_number = 2;
        s.source = pot;
        a.sync.Receive(s);
    }
    a.Tick();
    CHECK(a.creates.size() == 3);
    CHECK(a.removes.empty());
}

TEST_CASE("drops: our own supply roll another game kept is made here when we come back") {
    Game a(1);
    a.Tick();
    proto::DropSpawn s = Told(1, 7, 5.0f, 500'000, kHeart, proto::drop_spawn::sourced | proto::drop_spawn::again);
    s.player_number = 2;
    s.source = {proto::ObjectKind::placed, 0, 0x77};
    a.sync.Receive(s);
    // Another player's stays that player's own.
    proto::DropSpawn other = Told(3, 8, 30.0f, 500'000, kHeart, proto::drop_spawn::sourced | proto::drop_spawn::again);
    other.player_number = 2;
    other.source = {proto::ObjectKind::placed, 0, 0x78};
    a.sync.Receive(other);
    a.Tick();
    REQUIRE(a.creates.size() == 1);
    CHECK(a.creates[0].position[0] == doctest::Approx(5.0f));
}

TEST_CASE("drops: our own drop that still lies here after the line dropped is kept, no second one is made") {
    Game a(1);
    a.Tick();
    a.seen = {Lying(0x1000, 5.0f, kBlue)};
    a.Tick();
    REQUIRE(Of<proto::DropSpawn>(a.send).size() == 1);
    proto::DropSpawn told = Of<proto::DropSpawn>(a.send)[0];
    a.sync.Reset();
    a.Tick();
    told.player_number = 2;
    told.flags |= proto::drop_spawn::again;
    a.sync.Receive(told);
    a.Tick();
    CHECK(a.creates.empty());
    CHECK(a.removes.empty());
    CHECK(a.sync.IdOf(0x1000) == told.id);
}
