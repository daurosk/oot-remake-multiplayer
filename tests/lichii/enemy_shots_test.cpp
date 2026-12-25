// Tests for enemy shots (lichii/hook/coop_enemy_shots.cpp) and how the spawn
// sync and its director use them.
#include <doctest/doctest.h>

#include <algorithm>

#include <array>
#include <map>
#include <string>
#include <tuple>
#include <variant>
#include <vector>

#include "coop/protocol/messages.hpp"
#include "coop_enemy_shots.h"
#include "coop_objects_sync.h"
#include "coop_spawn.h"

namespace proto = coop::protocol;
namespace es = CoopEnemyShots;
using es::Owner;
using es::Shooter;
using es::Verdict;

namespace {

constexpr std::uint64_t kMs = 1000;
const std::string kScene = "Field_Hyrule";

CoopSpawn::Seen Shot(std::uint64_t address, float x, std::string name = "SkullKid_Bullet") {
    CoopSpawn::Seen s;
    s.address = address;
    s.name = std::move(name);
    s.position = {x, 1.0f, 2.0f};
    s.vtable = 0xbeef;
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

TEST_CASE("enemy shots: Ganondorf's own shots name him as a maker (native boss sync)") {
    // His pack makes DungeonBossGanondrof_Bullet_* (shared with Phantom Ganon) and
    // Ganondorf_Bullet_Thunder_Shockwave: only the owner's Ganondorf fires them.
    for (const char* name : {"DungeonBossGanondrof_Bullet_ChargeLightBall", "Ganondorf_Bullet_Thunder_Shockwave"}) {
        CAPTURE(name);
        const auto makers = es::MakersOf(name);
        CHECK(std::find(makers.begin(), makers.end(), "Enemy_DungeonBoss_Ganondorf") != makers.end());
    }
    const auto pg = es::MakersOf("DungeonBossGanondrof_Bullet_LightBall");
    CHECK(std::find(pg.begin(), pg.end(), "Enemy_DungeonBoss_PhantomGanon") != pg.end());
}

TEST_CASE("enemy shots: row 211: the rally balls are the boss balls a sword sends back") {
    using CoopEnemyShots::IsRallyBall;
    CHECK(IsRallyBall("DungeonBossGanondrof_Bullet_LightBall"));
    CHECK(IsRallyBall("DungeonBossGanondrof_Bullet_ChargeLightBall"));
    CHECK(IsRallyBall("DungeonBossPhantomGanon_Bullet_LightBall"));
    CHECK_FALSE(IsRallyBall("DungeonBossGanondrof_Bullet_ShockWave"));
    CHECK_FALSE(IsRallyBall("PhantomGanon_Bullet_Thunder"));
    CHECK_FALSE(IsRallyBall("SkullKid_Bullet"));
    CHECK_FALSE(IsRallyBall("Twinrova_Bullet_IceBeam"));
    CHECK_FALSE(IsRallyBall("SomeOther_LightBall"));  // (no enemy shot)
}

TEST_CASE("enemy shots: the names are known, with their makers") {
    for (const char* name :
         {"SkullKid_Bullet", "Dodongo_Bullet_Fire", "DungeonBossDodongo_Bullet_Fire",
          "DungeonBossDodongo_Bullet_StrongFire", "ScrubDeku_DekuNut",
          "SkullKid_Bullet", "PoeHyrule_Bullet_FireBall", "FlareDancer_Bullet_FireBall",
          "DungeonBossGanondrof_Bullet_LightBall", "DungeonBossPhantomGanon_Bullet_LightBall",
          "PhantomGanon_Bullet_Thunder", "Twinrova_Bullet_FireBullet",
          "KotakeKoumeTwinrova_Bullet_GuardBreakIce", "Ganon_Bullet_Thunder",
          "Ganondorf_Bullet_Thunder_Shockwave", "Enemy_MoblinClub_ShockWave"}) {
        CAPTURE(name);
        CHECK(es::IsEnemyShot(name));
        CHECK_FALSE(es::MakersOf(name).empty());
        CHECK(CoopSpawn::IsShared(name));  // the spawn sync carries them
        CHECK(CoopSpawn::Flies(name));
        CHECK_FALSE(CoopSpawn::Explodes(name));
        CHECK_FALSE(CoopObjects::IsShared(name));  // not an enemy of the objects sync
    }
    for (const char* name : {"Enemy_SkullKid", "Shootable_DekuSeed", "Item_DekuNut", "BeamosBeam",
                             "Twinrova_Bullet_FireBeam_MirrorShieldReflect",
                             "MirrorShield_Bullet_FireChargeBeam", "Enemy_Scrub_Deku",
                             "Enemy_Scrub_Business_Seed"}) {
        CAPTURE(name);
        CHECK_FALSE(es::IsEnemyShot(name));
    }
    CHECK(CoopObjects::IsShared("Enemy_SkullKid"));
    CHECK(es::MakerRange("SkullKid_Bullet") == doctest::Approx(10.0f));
    CHECK(es::MakerRange("DungeonBossDodongo_Bullet_Fire") == doctest::Approx(30.0f));
}

TEST_CASE("enemy shots: the nearest maker's owner decides") {
    const std::vector<Shooter> shooters{
        {"Enemy_SkullKid", {0.0f, 1.0f, 2.0f}, Owner::ours},
        {"Enemy_SkullKid", {6.0f, 1.0f, 2.0f}, Owner::theirs},
        {"Enemy_Keese", {1.0f, 1.0f, 2.0f}, Owner::theirs},  // nearer, but no Octorok
        {"Enemy_Scrub_Deku", {40.0f, 1.0f, 2.0f}, Owner::unknown},
    };
    CHECK(es::Decide("SkullKid_Bullet", {1.5f, 1.0f, 2.0f}, shooters) == Verdict::send);
    CHECK(es::Decide("SkullKid_Bullet", {5.0f, 1.0f, 2.0f}, shooters) == Verdict::hide);
    // Too far from every Octorok: no maker, left alone.
    CHECK(es::Decide("SkullKid_Bullet", {20.0f, 1.0f, 2.0f}, shooters) == Verdict::keep);
    // A maker with no owner known yet: left alone, not sent.
    CHECK(es::Decide("ScrubDeku_DekuNut", {41.0f, 1.0f, 2.0f}, shooters) == Verdict::keep);
    // No shooters at all (objects sync off): each game its own.
    CHECK(es::Decide("SkullKid_Bullet", {0.0f, 1.0f, 2.0f}, {}) == Verdict::keep);
    // The Flare Dancer's fireballs are split shots too (enemy survey): each game keeps its own, from far off too.
    const std::vector<Shooter> boss{{"Enemy_MiddleBoss_FlareDancer", {0.0f, 0.0f, 0.0f}, Owner::theirs}};
    CHECK(es::Decide("FlareDancer_Bullet_Fire", {20.0f, 0.0f, 0.0f}, boss) == Verdict::keep);
    // King Dodongo's fire is a split shot: each game keeps its own.
    const std::vector<Shooter> king{{"Enemy_DungeonBoss_Dodongo", {0.0f, 0.0f, 0.0f}, Owner::theirs}};
    CHECK(es::Decide("DungeonBossDodongo_Bullet_Fire", {20.0f, 0.0f, 0.0f}, king) == Verdict::keep);
    // The Lost Woods stage scrubs are each game's own (not shared): kept.
    const std::vector<Shooter> stage{{"Enemy_Scrub_Deku", {0.0f, 0.0f, 0.0f}, Owner::theirs}};
    CHECK(es::Decide("ScrubForestStage_DekuNut", {1.0f, 0.0f, 0.0f}, stage) == Verdict::keep);
}

TEST_CASE("enemy shots: the shooters noted by the objects sync go stale") {
    es::NoteShooters({{"Enemy_SkullKid", {}, Owner::ours}}, 10'000'000);
    CHECK(es::Shooters(10'500'000).size() == 1);
    CHECK(es::Shooters(10'000'000 + es::kFreshUs + 1).empty());
    CHECK(es::Shooters(9'000'000).empty());
    es::NoteShooters({}, 0);
}

TEST_CASE("enemy shots: a copy enemy's own shot is stopped at the game's create request (Hookshot)") {
    const std::uint64_t before = es::StoppedAtCreate();
    es::NoteShooters({{"Enemy_SkullKid", {10.0f, 0.0f, 0.0f}, Owner::theirs},
                      {"Enemy_SkullKid", {60.0f, 0.0f, 0.0f}, Owner::ours},
                      {"Enemy_SkullKid", {120.0f, 0.0f, 0.0f}, Owner::unknown}},
                     5'000'000);
    CHECK(es::StopAtCreate("SkullKid_Bullet", {11.0f, 0.0f, 0.5f}));        // the copy's: never made here
    CHECK_FALSE(es::StopAtCreate("SkullKid_Bullet", {61.0f, 0.0f, 0.0f}));  // ours: made and sent
    CHECK_FALSE(es::StopAtCreate("SkullKid_Bullet", {121.0f, 0.0f, 0.0f})); // no owner known: left alone
    CHECK_FALSE(es::StopAtCreate("SkullKid_Bullet", {300.0f, 0.0f, 0.0f})); // no maker near
    CHECK_FALSE(es::StopAtCreate("SkullKid_Bullet", {0.0f, 0.0f, 0.0f}));   // the place was not read
    CHECK_FALSE(es::StopAtCreate("Item_Bomb", {11.0f, 0.0f, 0.5f}));       // no enemy shot
    CHECK(es::StoppedAtCreate() == before + 1);
    es::NoteShooters({}, 6'000'000);  // (a new scene's walk: nobody)
    CHECK_FALSE(es::StopAtCreate("SkullKid_Bullet", {11.0f, 0.0f, 0.5f}));
}

TEST_CASE("enemy shots: the trail's rolling rocks have one maker, the lowest player on the trail (issue 84)") {
    CHECK(es::IsTrailRock("Obj_RollingRock_A_02"));
    CHECK(es::IsTrailRock("Obj_RollingRock_A_03"));
    CHECK_FALSE(es::IsTrailRock("Obj_RollingRock_A_01"));         // placed: the world sync's movable
    CHECK_FALSE(es::IsTrailRock("Obj_Kokiri_RollingRock_A_01"));  // the crawlspace boulder
    CHECK_FALSE(es::IsTrailRock("RollingRockSpawnActor_DeathMountainTrail"));
    CHECK_FALSE(es::IsEnemyShot("Obj_RollingRock_A_02"));  // its own rule, never an enemy's shot
    CHECK(es::IsRockScene("DeathMountainTrail_Adult"));
    CHECK(es::IsRockScene("DeathMountainTrail_Child"));
    CHECK_FALSE(es::IsRockScene("DeathMountainCrater_Adult"));
    CHECK(es::DecideRock(1, 1) == Verdict::send);  // ours: sent
    CHECK(es::DecideRock(2, 1) == Verdict::hide);  // P1's: our own held
    CHECK(es::DecideRock(2, 0) == Verdict::keep);  // no owner known: each game its own
    CHECK(es::DecideRock(0, 1) == Verdict::keep);
    es::NoteRockOwner(2, 1, 20'000'000);
    CHECK(es::RockOwner(20'500'000) == 1);
    CHECK(es::RockOwner(20'000'000 + es::kFreshUs + 1) == 0);  // stale
    CHECK(es::RockOwner(19'000'000) == 0);
}

TEST_CASE("enemy shots: a trail rock is stopped at the create only where another player owns the rocks") {
    const std::uint64_t before = es::StoppedAtCreate();
    es::NoteShooters({}, 30'000'000);  // no shooters: rocks do not need them
    es::NoteRockOwner(2, 1, 30'000'000);
    CHECK(es::StopAtCreate("Obj_RollingRock_A_02", {1.0f, 2.0f, 3.0f}));  // P1 owns: ours never made
    CHECK(es::StopAtCreate("Obj_RollingRock_A_03", {0.0f, 0.0f, 0.0f}));  // place not needed
    CHECK_FALSE(es::StopAtCreate("Obj_RollingRock_A_01", {1.0f, 2.0f, 3.0f}));
    es::NoteRockOwner(1, 1, 30'100'000);
    CHECK_FALSE(es::StopAtCreate("Obj_RollingRock_A_02", {1.0f, 2.0f, 3.0f}));  // ours: made and sent
    es::NoteRockOwner(2, 0, 30'200'000);
    CHECK_FALSE(es::StopAtCreate("Obj_RollingRock_A_02", {1.0f, 2.0f, 3.0f}));  // off the trail: each its own
    CHECK(es::StoppedAtCreate() == before + 2);
}

TEST_CASE("enemy shots: every enemy *_Bullet_* actor of the game is a known shot, Gohma makes none") {
    // The game's Pack/Actor (romfs dump, 2026-11-24): every actor with _Bullet in its name that an enemy makes.
    // Left out: Bubble_Green_Bullet_Aura (an aura that follows its maker), MirrorShield_Bullet_* and the
    // *_MirrorShieldReflect beams (Link's, sent back), Item_/Pouch_BulletBag (seed bags).
    for (const char* name :
         {"Dodongo_Bullet_Fire", "DungeonBossDodongo_Bullet_Fire", "DungeonBossDodongo_Bullet_StrongFire",
          "DungeonBossGanon_Bullet_ShockWave", "DungeonBossGanondrof_Bullet_ChargeLightBall",
          "DungeonBossGanondrof_Bullet_LightBall", "DungeonBossGanondrof_Bullet_ShockWave",
          "DungeonBossGanondrof_Bullet_StrongShockWave", "DungeonBossPhantomGanon_Bullet_LightBall",
          "FlareDancer_Bullet_FireBall", "FlareDancer_Bullet_FireDanceBall", "Ganon_Bullet_ShockSquirt",
          "Ganon_Bullet_ShockSquirt_Weak", "Ganon_Bullet_StrongShockSquirt", "Ganon_Bullet_Thunder",
          "Ganondorf_Bullet_Thunder_Shockwave", "KotakeKoumeTwinrova_Bullet_GuardBreakFire",
          "KotakeKoumeTwinrova_Bullet_GuardBreakIce", "SkullKid_Bullet", "PhantomGanon_Bullet_Thunder",
          "PhantomGanon_Bullet_Thunder_Shockwave", "PoeHyrule_Bullet_FireBall", "SkullKid_Bullet",
          "Twinrova_Bullet_FireBeam", "Twinrova_Bullet_FireBullet", "Twinrova_Bullet_FireField",
          "Twinrova_Bullet_GuardBreakFire", "Twinrova_Bullet_GuardBreakIce", "Twinrova_Bullet_IceBeam",
          "Twinrova_Bullet_IceBullet", "Twinrova_Bullet_IceField"}) {
        CAPTURE(name);
        CHECK(es::IsEnemyShot(name));
    }
    // Queen Gohma has no spit: her ActorHolderParam holds only Enemy_DungeonBoss_Gohma_Egg (made minions, from
    // the boss owner only), and no _Bullet actor is hers.
    for (const char* name : {"Enemy_DungeonBoss_Gohma_Egg", "Enemy_Gohma_Egg", "Enemy_Gohma_Larva"}) {
        CAPTURE(name);
        CHECK_FALSE(es::IsEnemyShot(name));
        CHECK_FALSE(es::IsSplitShot(name));
    }
}

TEST_CASE("enemy shots: Phantom Ganon's thunder is a split shot: every game keeps its own") {
    CHECK(es::IsSplitShot("PhantomGanon_Bullet_Thunder"));
    CHECK(es::IsSplitShot("PhantomGanon_Bullet_Thunder_Shockwave"));
    CHECK(es::IsSplitShot("Ganondorf_Bullet_Spread"));                   // every boss shot, each game's own
    CHECK(es::IsSplitShot("FlareDancer_Bullet_FireBall"));               // the Flare Dancer's (enemy survey)
    CHECK(es::IsSplitShot("FlareDancer_Bullet_FireDanceBall"));
    CHECK(es::IsSplitShot("PoeHyrule_Bullet_FireBall"));  // the Poe's fireball, each game's own
    CHECK_FALSE(es::IsSplitShot("SkullKid_Bullet"));
    CHECK(es::IsSplitShot("Dodongo_Bullet_Fire"));                 // audit: Dodongo's breath is in
    CHECK_FALSE(es::IsSplitShot("Enemy_DungeonBoss_Barinade_Beam"));  // a beam that lasts, not a shot
    CHECK_FALSE(es::IsSplitShot("Item_Bomb"));                         // the bomb thrown in is Link's
    CHECK_FALSE(es::IsSplitShot("SkullKid_Bullet"));     // sent back by the player shot at: shared
    CHECK_FALSE(es::IsSplitShot("ScrubDeku_DekuNut"));
    CHECK(es::IsSplitShot("Twinrova_Bullet_IceBeam"));
    CHECK(es::IsSplitShot("KotakeKoumeTwinrova_Bullet_GuardBreakFire"));
    CHECK(es::IsSplitShot("Ganon_Bullet_ShockSquirt_Weak"));
    CHECK(es::IsSplitShot("DungeonBossGanon_Bullet_ShockWave"));
    CHECK(es::IsSplitShot("DungeonBossDodongo_Bullet_StrongFire"));
    CHECK(es::IsSplitShot("Enemy_MoblinClub_ShockWave"));               // a mob's ground wave too
    CHECK_FALSE(es::IsSplitShot("Twinrova_Bullet_IceBeam_MirrorShieldReflect"));  // Link's, sent back
    CHECK_FALSE(es::IsSplitShot("SkullKid_Bullet"));
    CHECK_FALSE(es::IsSplitShot("Item_Bomb"));
    const std::vector<es::Shooter> theirs{{"Enemy_DungeonBoss_PhantomGanon", {0.0f, 5.0f, 0.0f}, Owner::theirs, 0x1000}};
    const std::vector<es::Shooter> ours{{"Enemy_DungeonBoss_PhantomGanon", {0.0f, 5.0f, 0.0f}, Owner::ours, 0x1000}};
    // A copy's bolt and shockwaves: kept (not deleted), never stopped at their create.
    CHECK(es::Decide("PhantomGanon_Bullet_Thunder", {1.0f, 5.0f, 0.0f}, theirs) == Verdict::keep);
    es::NoteShooters(theirs, 9'000'000);
    CHECK_FALSE(es::StopAtCreate("PhantomGanon_Bullet_Thunder", {1.0f, 5.0f, 0.0f}, 0x1000));
    CHECK_FALSE(es::StopAtCreate("PhantomGanon_Bullet_Thunder_Shockwave", {1.0f, 0.0f, 0.0f}, 0x1000));
    // The owner's: kept, not sent (the others make their own).
    CHECK(es::Decide("PhantomGanon_Bullet_Thunder_Shockwave", {1.0f, 0.0f, 0.0f}, ours) == Verdict::keep);
    // A shot that is no split shot is still one, shared: the copy's stopped, the owner's sent.
    const std::vector<es::Shooter> octo{{"Enemy_SkullKid", {0.0f, 0.0f, 0.0f}, Owner::theirs, 0x2000}};
    es::NoteShooters(octo, 9'200'000);
    CHECK(es::StopAtCreate("SkullKid_Bullet", {0.5f, 0.0f, 0.0f}, 0x2000));
    es::NoteShooters({}, 9'500'000);
}

TEST_CASE("enemy shots: the shooter the game's shoot code names decides, not the place") {
    // Two Octoroks side by side, ours nearer the shot's place than the copy that fires it.
    es::NoteShooters({{"Enemy_SkullKid", {10.0f, 0.0f, 0.0f}, Owner::theirs, 0x1000},
                      {"Enemy_SkullKid", {11.0f, 0.0f, 0.0f}, Owner::ours, 0x2000},
                      {"Enemy_SkullKid", {12.0f, 0.0f, 0.0f}, Owner::unknown, 0x3000}},
                     7'000'000);
    const proto::Vec3 at{11.1f, 0.0f, 0.0f};
    CHECK_FALSE(es::StopAtCreate("SkullKid_Bullet", at));     // by place: ours is nearest
    CHECK(es::StopAtCreate("SkullKid_Bullet", at, 0x1000));   // the copy fired it: never made
    CHECK_FALSE(es::StopAtCreate("SkullKid_Bullet", at, 0x2000));  // ours fired it
    CHECK_FALSE(es::StopAtCreate("SkullKid_Bullet", at, 0x3000));  // no owner known: left alone
    // A shooter that is not a shared enemy here: the place decides, as before.
    CHECK(es::StopAtCreate("SkullKid_Bullet", {9.9f, 0.0f, 0.0f}, 0x9999));
    // The copy's shot is stopped even when its place was not read.
    CHECK(es::StopAtCreate("SkullKid_Bullet", {0.0f, 0.0f, 0.0f}, 0x1000));
    CHECK_FALSE(es::StopAtCreate("Item_Bomb", at, 0x1000));  // no enemy shot
    es::NoteShooters({}, 8'000'000);
}

TEST_CASE("enemy shots: the owner's game sends its enemy's shot") {
    CoopSpawn::Sync sync;
    sync.SetShooters({{"Enemy_SkullKid", {0.0f, 1.0f, 2.0f}, Owner::ours}});
    std::vector<proto::Message> send;
    std::vector<CoopSpawn::Copy> copies;
    sync.Tick(kScene, 1, 1'000 * kMs, {}, {}, send, copies);  // first walk: nothing new
    sync.Tick(kScene, 1, 1'033 * kMs, {Shot(0x1000, 1.0f)}, {}, send, copies);
    const auto spawns = Of<proto::ObjectSpawn>(send);
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].actor == "SkullKid_Bullet");
    CHECK((spawns[0].flags & proto::object_spawn::projectile) != 0);
    REQUIRE(sync.EnemyShotsDecided().size() == 1);
    CHECK(sync.EnemyShotsDecided()[0].verdict == Verdict::send);
    CHECK(sync.Mine() == 1);
    CHECK(sync.Doom().empty());

    // It flies: samples follow, and its end is a remove.
    send.clear();
    sync.Tick(kScene, 1, 1'066 * kMs, {Shot(0x1000, 2.0f)}, {}, send, copies);
    CHECK(Of<proto::ObjectSample>(send).size() == 1);
    CHECK(sync.EnemyShotsDecided().empty());  // decided once
    send.clear();
    for (int i = 0; i < 3; ++i) {
        sync.Tick(kScene, 1, (1'100 + 33 * i) * kMs, {}, {}, send, copies);
    }
    CHECK(Of<proto::ObjectRemove>(send).size() == 1);
}

TEST_CASE("enemy shots: a copy enemy's own shot is not sent and is deleted") {
    CoopSpawn::Sync sync;
    sync.SetShooters({{"Enemy_SkullKid", {0.0f, 1.0f, 2.0f}, Owner::theirs}});
    std::vector<proto::Message> send;
    std::vector<CoopSpawn::Copy> copies;
    sync.Tick(kScene, 2, 1'000 * kMs, {}, {}, send, copies);
    sync.Tick(kScene, 2, 1'033 * kMs, {Shot(0x2000, 1.0f)}, {}, send, copies);
    CHECK(send.empty());
    REQUIRE(sync.EnemyShotsDecided().size() == 1);
    CHECK(sync.EnemyShotsDecided()[0].verdict == Verdict::hide);
    CHECK(sync.Doom().empty());  // one walk only: could be a copy not reported yet
    sync.Tick(kScene, 2, 1'066 * kMs, {Shot(0x2000, 1.5f)}, {}, send, copies);
    REQUIRE(sync.Doom().size() == 1);
    CHECK(sync.Doom()[0].address == 0x2000);
    CHECK(sync.Doom()[0].vtable == 0xbeef);
    sync.Tick(kScene, 2, 1'100 * kMs, {Shot(0x2000, 2.0f)}, {}, send, copies);
    CHECK(sync.Doom().empty());  // once
    CHECK(send.empty());
    CHECK(sync.Mine() == 0);

    // With the hide off it stays, still not sent.
    CoopSpawn::Sync keep;
    keep.SetHide(false);
    keep.SetShooters({{"Enemy_SkullKid", {0.0f, 1.0f, 2.0f}, Owner::theirs}});
    keep.Tick(kScene, 2, 1'000 * kMs, {}, {}, send, copies);
    for (int i = 1; i < 4; ++i) {
        keep.Tick(kScene, 2, (1'000 + 33 * i) * kMs, {Shot(0x2000, 1.0f)}, {}, send, copies);
        CHECK(keep.Doom().empty());
    }
    CHECK(send.empty());
}

TEST_CASE("enemy shots: with no owner known a shot is left alone") {
    CoopSpawn::Sync sync;
    std::vector<proto::Message> send;
    std::vector<CoopSpawn::Copy> copies;
    sync.Tick(kScene, 1, 1'000 * kMs, {}, {}, send, copies);
    for (int i = 1; i < 4; ++i) {
        sync.Tick(kScene, 1, (1'000 + 33 * i) * kMs, {Shot(0x3000, 1.0f)}, {}, send, copies);
        CHECK(sync.Doom().empty());
    }
    CHECK(send.empty());
    CHECK(sync.Mine() == 0);
}

TEST_CASE("enemy shots: the owner's shot is shown as a copy, and our own shot is not taken for it") {
    CoopSpawn::Sync sync;
    sync.SetShooters({{"Enemy_SkullKid", {0.0f, 1.0f, 2.0f}, Owner::theirs}});
    std::vector<proto::Message> send;
    std::vector<CoopSpawn::Copy> copies;
    sync.Tick(kScene, 2, 1'000 * kMs, {}, {}, send, copies);

    proto::ObjectSpawn spawn;
    spawn.player_number = 1;
    spawn.id = {proto::ObjectKind::made, 1, 77};
    spawn.actor = "SkullKid_Bullet";
    spawn.flags = proto::object_spawn::projectile;
    spawn.state.time = {1'010 * kMs, 0};
    spawn.state.position = proto::Vec3{1.0f, 1.0f, 2.0f};
    spawn.state.velocity = proto::Vec3{10.0f, 0.0f, 0.0f};
    sync.Receive(spawn);
    copies.clear();
    // Our copy Octorok fired too, at the same spot: not claimed as the copy.
    sync.Tick(kScene, 2, 1'033 * kMs, {Shot(0x2000, 1.1f)}, {}, send, copies);
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].actor == "SkullKid_Bullet");
    CHECK(copies[0].act == CoopSpawn::Act::show);
    CHECK(copies[0].position[0] >= 1.0f);  // on the owner's path
    const std::uint64_t key = copies[0].key;
    copies.clear();
    // The director made the copy at 0x4000 and says so: ours is still doomed,
    // the copy never is.
    sync.Tick(kScene, 2, 1'066 * kMs, {Shot(0x2000, 1.2f), Shot(0x4000, 1.5f)}, {{key, 0x4000}},
              send, copies);
    REQUIRE(sync.Doom().size() == 1);
    CHECK(sync.Doom()[0].address == 0x2000);
    CHECK(send.empty());
}

TEST_CASE("enemy shots: the director deletes a doomed shot only if it is still that actor") {
    namespace addr = CoopPuppet::addr;
    constexpr std::uint64_t base = 0x8000000;
    constexpr std::uint64_t shot = 0x40000000, other = 0x41000000;
    FakeGuest guest;
    guest.Map(shot, 0x600);
    guest.Map(other, 0x600);
    guest.Set(shot, std::uint64_t{0xbeef});
    guest.Set(shot + 0x538 + 0x10, shot);  // on the list: its node's owner is itself
    guest.Set(other, std::uint64_t{0xcafe});  // another actor took the address
    guest.Set(other + 0x538 + 0x10, other);

    std::vector<std::string> said;
    CoopSpawn::Director d([&](const std::string& s) { said.push_back(s); });
    d.SetInput(base, {});
    d.SetDoomed({{shot, 0xbeef}, {other, 0xbeef}, {0x50000000, 0xbeef}});
    auto c = d.Step(guest, false, 0, 0);
    REQUIRE(c);
    CHECK(c->function == base + addr::kRequestDelete);
    CHECK(c->x[0] == shot);
    CHECK_FALSE(d.Step(guest, true, 0, 0));  // the others are not that actor any more
    CHECK(d.Deleted() == 1);
    // Not twice.
    d.SetDoomed({{shot, 0xbeef}});
    CHECK_FALSE(d.Step(guest, false, 0, 16));
    CHECK(d.Deleted() == 1);
}

TEST_CASE("enemy shots: design-boss-rally-0151 P-A: the rally balls are shooter balls: never split, never sent or stopped") {
    // rc-0151-2 host log: "enemy shot DungeonBossPhantomGanon_Bullet_LightBall ...: kept here (a split shot: each
    // game's own, never sent)". Now each game's copy boss makes the owner's shot with its own Shooter
    // (coop_boss_shooter_table.h), so the spawn sync leaves the ball alone in every game.
    for (const char* ball : {"DungeonBossPhantomGanon_Bullet_LightBall", "DungeonBossGanondrof_Bullet_LightBall",
                             "DungeonBossGanondrof_Bullet_ChargeLightBall", "Ganondorf_Bullet_LightBall"}) {
        CAPTURE(ball);
        CHECK(es::IsRallyBall(ball));
        CHECK_FALSE(es::IsSplitShot(ball));
        CHECK(es::IsShooterBall(ball));
    }
    // What nobody returns stays each game's own (review R1: the prefixes stay on the list).
    CHECK(es::IsSplitShot("PhantomGanon_Bullet_Thunder"));
    CHECK(es::IsSplitShot("PhantomGanon_Bullet_Thunder_Shockwave"));
    CHECK(es::IsSplitShot("DungeonBossGanondrof_Bullet_ShockWave"));
    CHECK(es::IsSplitShot("Ganondorf_Bullet_Spread"));
    CHECK(es::IsSplitShot("Ganondorf_Bullet_ShockWave"));
    CHECK_FALSE(es::IsShooterBall("PhantomGanon_Bullet_Thunder"));
    CHECK_FALSE(es::IsShooterBall("SkullKid_Bullet"));
    const std::vector<es::Shooter> theirs{{"Enemy_DungeonBoss_PhantomGanon", {0.0f, 5.0f, 0.0f}, Owner::theirs, 0x1000}};
    const std::vector<es::Shooter> ours{{"Enemy_DungeonBoss_PhantomGanon", {0.0f, 5.0f, 0.0f}, Owner::ours, 0x1000}};
    // Neither sent (the owner's) nor deleted (a copy's: it is the owner's shot, made by our copy's Shooter).
    CHECK(es::Decide("DungeonBossPhantomGanon_Bullet_LightBall", {1.0f, 5.0f, 0.0f}, ours) == Verdict::keep);
    CHECK(es::Decide("DungeonBossPhantomGanon_Bullet_LightBall", {1.0f, 5.0f, 0.0f}, theirs) == Verdict::keep);
    es::NoteShooters(theirs, 9'600'000);
    CHECK_FALSE(es::StopAtCreate("DungeonBossPhantomGanon_Bullet_LightBall", {1.0f, 5.0f, 0.0f}, 0x1000));
    CHECK_FALSE(es::StopAtCreate("DungeonBossGanondrof_Bullet_ChargeLightBall", {1.0f, 5.0f, 0.0f}, 0x1000));
    es::NoteShooters({}, 9'700'000);
}

TEST_CASE("enemy shots: a shot a shield sends back is made by every game's own Shooter, never sent or stopped") {
    // rc4 lane 12-24: the nut's placed copy never touched our Link's shield (its hit lists stayed empty), so a player
    // who did not own the scrub could not send it back.
    const std::vector<es::Shooter> theirs{{"Enemy_Octorok", {0.0f, 0.0f, 0.0f}, Owner::theirs, 0x1000},
                                          {"Enemy_Scrub_Deku", {20.0f, 0.0f, 0.0f}, Owner::theirs, 0x2000}};
    const std::vector<es::Shooter> ours{{"Enemy_Octorok", {0.0f, 0.0f, 0.0f}, Owner::ours, 0x1000},
                                        {"Enemy_Scrub_Deku", {20.0f, 0.0f, 0.0f}, Owner::ours, 0x2000}};
    es::NoteShooters(theirs, 40'000'000);
    for (const auto& [shot, at, maker] : {std::tuple{"Octorok_Bullet", proto::Vec3{1.0f, 0.0f, 0.0f}, 0x1000},
                                          std::tuple{"ScrubDeku_DekuNut", proto::Vec3{21.0f, 0.0f, 0.0f}, 0x2000}}) {
        CAPTURE(shot);
        CHECK(es::IsGuardBall(shot));
        CHECK(es::IsShooterBall(shot));
        CHECK_FALSE(es::IsRallyBall(shot));
        CHECK_FALSE(es::IsSplitShot(shot));
        CHECK(es::Decide(shot, at, ours) == Verdict::keep);
        CHECK(es::Decide(shot, at, theirs) == Verdict::keep);
        CHECK_FALSE(es::StopAtCreate(shot, at, static_cast<std::uint64_t>(maker)));
    }
    es::NoteShooters({}, 41'000'000);
    CHECK_FALSE(es::IsGuardBall("ScrubForestStage_DekuNut"));  // each game's own show already
    CHECK_FALSE(es::IsGuardBall("Octorok_Bullet_Enemy_A"));    // a seed's clone: by its own row
    CHECK_FALSE(es::IsGuardBall("SkullKid_Bullet"));
    CHECK(es::FiresGuardBall("Enemy_Octorok"));
    CHECK(es::FiresGuardBall("Enemy_Scrub_Deku"));
    CHECK(es::FiresGuardBall("Enemy_Scrub_Deku_Brothers"));
    CHECK_FALSE(es::FiresGuardBall("Enemy_Scrub_ForestStage"));
    CHECK_FALSE(es::FiresGuardBall("Enemy_SkullKid"));
    CHECK_FALSE(es::FiresGuardBall("Enemy_DungeonBoss_PhantomGanon"));
}
