// Tests for the shared enemies' hook side (lichii/hook/coop_objects_sync.cpp).
// No emulator code: each walk is a list of actors.
#include <doctest/doctest.h>

#include <ostream>  // doctest prints string_view through it

#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <cstring>
#include <algorithm>
#include <array>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <variant>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop/protocol/heroes_villains.hpp"
#include "coop_actor_events.h"
#include "coop_bomb_share.h"
#include "coop_copy_gate.h"
#include "coop_boss_aim.h"
#include "coop_boss_fights.h"
#include "coop_deeds.h"
#include "coop_enemy_shots.h"
#include "coop_form_drive.h"
#include "coop_ganon_parts.h"
#include "coop_every.h"
#include "coop_boss.h"
#include "coop_boss_aim.h"
#include "coop_boss_ask.h"
#include "coop_every.h"
#include "coop_boss_native.h"  // (row 178: Table::kFallBelowStart)
#include "coop_gold_mode.h"
#include "coop_guard.h"
#include "coop_kill_gate.h"
#include "coop_kill_owed.h"
#include "coop_hold.h"
#include "coop_objects_sync.h"
#include "coop_stun_start.h"  // (kRecKind, the boomerang words)
#include "coop_rogue_items_owner.h"
#include "coop_sensor_claim.h"
#include "coop_shop_sale.h"  // kTreasurePrizeChest
#include "coop_smooth_stats.h"
#include "coop_test_paths.hpp"

namespace proto = coop::protocol;
using CoopObjects::LifeWrite;
using CoopObjects::PlayWish;
using CoopObjects::Seen;
using CoopObjects::Sync;
using CoopObjects::IsLateEncounter;
using CoopObjects::kEncounterNearM;
using CoopObjects::kEncounterWaitUs;
using CoopObjects::kEncounterStaleUs;
using CoopObjects::kPartDyingUs;

namespace {

constexpr std::uint64_t kMs = 1000;
const std::string kScene = "Spot_GraveYard";

Seen Enemy(std::uint64_t address, std::uint64_t hash, std::int32_t life, float x = 0.0f,
           std::string name = "Enemy_Stalchild") {
    Seen s;
    s.address = address;
    s.name = std::move(name);
    s.hash = hash;
    s.life = proto::ObjectLife{life, 2};
    s.position = {x, 0.0f, 0.0f};
    return s;
}

struct Step {
    std::vector<proto::Message> send;
    std::vector<LifeWrite> writes;
};

Step Tick(Sync& sync, std::uint64_t now, const std::vector<Seen>& seen, std::uint8_t self = 1,
          const std::string& scene = kScene) {
    Step step;
    sync.Tick(scene, self, now, seen, step.send, step.writes);
    return step;
}

template <typename T>
std::vector<T> All(const Step& step) {
    std::vector<T> out;
    for (const auto& m : step.send) {
        if (const auto* t = std::get_if<T>(&m)) {
            out.push_back(*t);
        }
    }
    return out;
}

void Own(Sync& sync, const proto::ObjectId& id, std::uint8_t owner, std::uint16_t epoch = 0) {
    sync.Receive(proto::ObjectOwner{id, owner, epoch, 0});
}

} // namespace

// design-drop-owner-roll-0142: the drop verdict's row for our actor at `address` says its roller's word killed it.
static bool DiedByWord(const Sync& sync, std::uint64_t address) {
    for (const auto& m : sync.DropMakers()) {
        if (m.address == address) return m.died_by_word;
    }
    return false;
}

TEST_CASE("objects: only enemies are shared") {
    CHECK(CoopObjects::IsShared("Enemy_Stalchild"));
    CHECK_FALSE(CoopObjects::IsShared("Item_Bomb"));
    CHECK_FALSE(CoopObjects::IsShared("Obj_Pot"));
}

TEST_CASE("objects: a MaxLife raised by another player raises our Link's max life (issue 88)") {
    using CoopObjects::RaisedMaxLife;
    CHECK(RaisedMaxLife(16, 20) == 20);  // a heart container: 4 hearts -> 5
    CHECK(RaisedMaxLife(16, 80) == 80);  // 20 hearts, the most
    CHECK_FALSE(RaisedMaxLife(16, 16).has_value());  // the same: nothing to write
    CHECK_FALSE(RaisedMaxLife(20, 16).has_value());  // never lowered
    CHECK_FALSE(RaisedMaxLife(16, 84).has_value());  // over 20 hearts: not a real value
    CHECK_FALSE(RaisedMaxLife(16, -1).has_value());  // the flag not readable
    CHECK_FALSE(RaisedMaxLife(0, 20).has_value());   // our Link's life not read yet
    CHECK_FALSE(RaisedMaxLife(-1, 20).has_value());
}

TEST_CASE("objects: a run's Link never takes the group's story MaxLife (fix-trial-host-maxlife-0145)") {
    using CoopObjects::RaisedMaxLife;
    using CoopObjects::WalkMaxLifeOf;
    // The reported case: a run game at the kit's 12, the watcher's group maximum still the story's 56.
    const auto run = WalkMaxLifeOf(12, 56, false, true);
    CHECK(run.max == 12);
    CHECK(run.held_story == 56);  // the 'held: a story value in a run' line
    CHECK_FALSE(RaisedMaxLife(12, *run.max).has_value());  // our Link stays at 12
    // Story play outside a run (row 218, issue 88): the group's higher maximum still raises our Link.
    const auto story = WalkMaxLifeOf(12, 16, false, false);
    CHECK(story.max == 16);
    CHECK_FALSE(story.held_story.has_value());
    CHECK(RaisedMaxLife(12, *story.max) == 16);
    // A run's own pick raises the run file's flag itself: the walk takes it (no group needed).
    CHECK(WalkMaxLifeOf(16, std::nullopt, false, true).max == 16);
    CHECK(WalkMaxLifeOf(16, 12, false, true).max == 16);  // a lower group value: nothing held
    CHECK_FALSE(WalkMaxLifeOf(16, 12, false, true).held_story.has_value());
    // Solo (no session: no group) and a hold lowering it (rows 136/137): the flag alone, as before.
    CHECK(WalkMaxLifeOf(12, std::nullopt, false, false).max == 12);
    CHECK(WalkMaxLifeOf(12, 56, true, false).max == 12);
    CHECK_FALSE(WalkMaxLifeOf(12, 56, true, true).held_story.has_value());
    CHECK_FALSE(WalkMaxLifeOf(std::nullopt, 56, false, false).max.has_value());  // the flag not read
}

TEST_CASE("objects: the host's older save lowers our Link's max life only while its reset hold lasts (rows 136/137)") {
    using CoopObjects::LoweredMaxLife;
    // 16 -> 12 (a container taken, then the host loaded a save from before the boss): life held to the new max.
    const auto a = LoweredMaxLife(16, 16, 12);
    REQUIRE(a.has_value());
    CHECK(a->max == 12);
    CHECK(a->life == 12);
    const auto b = LoweredMaxLife(16, 8, 12);  // hurt: life stays
    REQUIRE(b.has_value());
    CHECK(b->max == 12);
    CHECK_FALSE(b->life.has_value());
    CHECK_FALSE(LoweredMaxLife(16, 16, std::nullopt).has_value());  // no hold: never lowered (co-op idle, solo)
    CHECK_FALSE(LoweredMaxLife(12, 12, 12).has_value());            // already there
    CHECK_FALSE(LoweredMaxLife(12, 12, 16).has_value());            // never raised here (RaisedMaxLife does)
    CHECK_FALSE(LoweredMaxLife(16, 16, 0).has_value());             // not a real maximum
    CHECK_FALSE(LoweredMaxLife(16, 16, 3).has_value());
    CHECK_FALSE(LoweredMaxLife(0, 0, 12).has_value());              // our Link's life not read yet
}

TEST_CASE("objects: a scene's own enemy gets the same id on both games") {
    const auto a = CoopObjects::SceneSpawnId(kScene, "Enemy_Stalchild", 0);
    CHECK(a == CoopObjects::SceneSpawnId(kScene, "Enemy_Stalchild", 0));
    CHECK(a != CoopObjects::SceneSpawnId(kScene, "Enemy_Stalchild", 1));
    CHECK(a != CoopObjects::SceneSpawnId("Spot_Field", "Enemy_Stalchild", 0));
    CHECK(a != CoopObjects::SceneSpawnId(kScene, "Enemy_Poe", 0));
    CHECK((a >> 63) == 1);

    // Two games whose actors sit at other addresses and were walked in
    // another order still give each enemy the same id (by x within a walk).
    Sync one;
    Sync two;
    Tick(one, 0, {Enemy(0x100, ~0ULL, 2, 1.0f, "Enemy_Keese"), Enemy(0x200, ~0ULL, 2, 5.0f, "Enemy_Keese")});
    Tick(two, 0, {Enemy(0x900, 0, 2, 5.0f, "Enemy_Keese"), Enemy(0x800, ~0ULL, 2, 1.0f, "Enemy_Keese")});
    CHECK(*one.IdOf(0x100) == *two.IdOf(0x800));
    CHECK(*one.IdOf(0x200) == *two.IdOf(0x900));
    // A placed enemy keeps its placement hash.
    Tick(one, 10 * kMs, {Enemy(0x100, ~0ULL, 2, 1.0f, "Enemy_Keese"), Enemy(0x200, ~0ULL, 2, 5.0f, "Enemy_Keese"),
                         Enemy(0x300, 0x1234, 2)});
    CHECK(one.IdOf(0x300)->value == 0x1234);
    CHECK(one.IdOf(0x300)->kind == proto::ObjectKind::placed);
}

TEST_CASE("objects: Ganondorf's chain lock is no shared object, another boss door's is") {
    // Shared, a player's shut lock played the other's 'Open' and his door then let nobody in.
    Sync s;
    Tick(s, 0, {Enemy(0x100, 13270606936311844433ull, 2, 1.0f, "Obj_DoorChainLock_A_02"),
                Enemy(0x200, 2416674380212775721ull, 2, 5.0f, "Obj_DoorChainLock_A_02")});
    CHECK_FALSE(s.IdOf(0x100).has_value());
    CHECK(s.IdOf(0x200).has_value());
}

TEST_CASE("objects: a hand we own holding our Link lists Dead Hand with grabbed_here (row 232)") {
    CHECK(CoopObjects::GrabbingSummoner("Enemy_DeadHand_Hand") == "Enemy_DeadHand");
    CHECK(CoopObjects::GrabbingSummoner("Enemy_DeadHand").empty());
    CHECK(CoopObjects::GrabbingSummoner("Enemy_Stalchild").empty());
    const auto flags_of = [](const std::vector<proto::ObjectPresent>& present, std::uint64_t hash) {
        std::optional<std::uint8_t> out;
        for (const auto& p : present) {
            for (const auto& e : p.objects) {
                if (e.id.value == hash) out = e.flags;
            }
        }
        return out;
    };
    const auto boss = [](int) { return Enemy(0x100, 0x11, 16, 0.0f, "Enemy_DeadHand"); };
    const auto hand = [](bool grabbing) {
        Seen s = Enemy(0x200, 0x22, 4, 5.0f, "Enemy_DeadHand_Hand");
        s.attacking = grabbing;
        return s;
    };
    Sync sync;
    Tick(sync, 0, {boss(0), hand(false)}, 1);
    Own(sync, *sync.IdOf(0x100), 2);  // Dead Hand is player 2's
    Own(sync, *sync.IdOf(0x200), 1);  // the hand is ours (nearest to our Link)
    auto present = All<proto::ObjectPresent>(Tick(sync, 2500 * kMs, {boss(0), hand(false)}, 1));
    REQUIRE(flags_of(present, 0x11));
    CHECK((*flags_of(present, 0x11) & proto::object_presence::grabbed_here) == 0);
    (void)sync.TakeNotes();
    // Our hand grabs our Link: Dead Hand is wanted here (the server hands him over: Session::grab_owner).
    present = All<proto::ObjectPresent>(Tick(sync, 2600 * kMs, {boss(0), hand(true)}, 1));
    REQUIRE(flags_of(present, 0x11));
    CHECK((*flags_of(present, 0x11) & proto::object_presence::grabbed_here) != 0);
    CHECK((*flags_of(present, 0x22) & proto::object_presence::grabbed_here) == 0);  // only on the boss
    // PR 513: the hold may run as our event too. He is still wanted here: ready, or the server refuses the grab.
    sync.SetUnreadyActors({0x100});
    present = All<proto::ObjectPresent>(Tick(sync, 2650 * kMs, {boss(0), hand(true)}, 1));
    if (const auto f = flags_of(present, 0x11)) CHECK((*f & proto::object_presence::unready) == 0);
    auto notes = sync.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) { return n.starts_with("grab: our "); }));
    // It lets go: the bit goes, and our event alone makes us unready.
    present = All<proto::ObjectPresent>(Tick(sync, 2700 * kMs, {boss(0), hand(false)}, 1));
    REQUIRE(flags_of(present, 0x11));
    CHECK((*flags_of(present, 0x11) & proto::object_presence::grabbed_here) == 0);
    CHECK((*flags_of(present, 0x11) & proto::object_presence::unready) != 0);
    sync.SetUnreadyActors({});
    // A copy of another player's hand in its attack holds nobody of ours: no bit.
    Own(sync, *sync.IdOf(0x200), 2, 1);
    present = All<proto::ObjectPresent>(Tick(sync, 5000 * kMs, {boss(0), hand(true)}, 1));
    REQUIRE(flags_of(present, 0x11));
    CHECK((*flags_of(present, 0x11) & proto::object_presence::grabbed_here) == 0);
}

TEST_CASE("objects: OBJECT_PRESENT on a change and every 2 s, and a new scene starts afresh") {
    Sync sync;
    auto step = Tick(sync, 0, {Enemy(0x100, 0x11, 2), Enemy(0x200, 0x22, 2)});
    auto present = All<proto::ObjectPresent>(step);
    REQUIRE(present.size() == 1);
    CHECK(present[0].scene == kScene);
    CHECK(present[0].objects.size() == 2);
    CHECK(present[0].objects[0].flags == proto::object_presence::awake);

    CHECK(All<proto::ObjectPresent>(Tick(sync, 500 * kMs, {Enemy(0x100, 0x11, 2), Enemy(0x200, 0x22, 2)})).empty());
    // One walk without an enemy is not enough: it is gone after two.
    CHECK(All<proto::ObjectPresent>(Tick(sync, 600 * kMs, {Enemy(0x100, 0x11, 2)})).empty());
    present = All<proto::ObjectPresent>(Tick(sync, 610 * kMs, {Enemy(0x100, 0x11, 2)}));
    REQUIRE(present.size() == 1);
    CHECK(present[0].objects.size() == 1);
    CHECK(All<proto::ObjectPresent>(Tick(sync, 2700 * kMs, {Enemy(0x100, 0x11, 2)})).size() == 1);

    // Items and Link are not listed.
    Seen bomb = Enemy(0x500, ~0ULL, 0, 0.0f, "Item_Bomb");
    present = All<proto::ObjectPresent>(Tick(sync, 2800 * kMs, {Enemy(0x100, 0x11, 2), bomb}));
    CHECK(present.empty());

    present = All<proto::ObjectPresent>(Tick(sync, 2900 * kMs, {}, 1, "Spot_Field"));
    REQUIRE(present.size() == 1);
    CHECK(present[0].scene == "Spot_Field");
    CHECK(present[0].objects.empty());
    CHECK(sync.Count() == 0);
}

TEST_CASE("objects: the owner sends samples at most 20 a second, once a second when still") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    CHECK(All<proto::ObjectSample>(Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)})).empty());

    Own(sync, id, 1, 3);
    auto samples = All<proto::ObjectSample>(Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 2)}));
    REQUIRE(samples.size() == 1);
    CHECK(samples[0].id == id);
    CHECK(samples[0].epoch == 3);
    CHECK(samples[0].state.time.server_time_us == 20 * kMs);
    CHECK(samples[0].state.life == proto::ObjectLife{2, 2});

    // Moving: not before 50 ms, then again.
    CHECK(All<proto::ObjectSample>(Tick(sync, 40 * kMs, {Enemy(0x100, 0x11, 2, 1.0f)})).empty());
    samples = All<proto::ObjectSample>(Tick(sync, 70 * kMs, {Enemy(0x100, 0x11, 2, 2.0f)}));
    REQUIRE(samples.size() == 1);
    CHECK((*samples[0].state.position)[0] == doctest::Approx(2.0f));
    CHECK(samples[0].state.time.sequence == 2);
    // It stopped: said once at once (gohma-drop-copy), or the copies rest where its last speed ran them on to.
    samples = All<proto::ObjectSample>(Tick(sync, 500 * kMs, {Enemy(0x100, 0x11, 2, 2.0f)}));
    REQUIRE(samples.size() == 1);
    CHECK((*samples[0].state.position)[0] == doctest::Approx(2.0f));
    CHECK(samples[0].state.time.sequence == 3);
    // Still: nothing until a second has passed.
    CHECK(All<proto::ObjectSample>(Tick(sync, 1070 * kMs, {Enemy(0x100, 0x11, 2, 2.0f)})).empty());
    CHECK(All<proto::ObjectSample>(Tick(sync, 1490 * kMs, {Enemy(0x100, 0x11, 2, 2.0f)})).empty());
    CHECK(All<proto::ObjectSample>(Tick(sync, 1500 * kMs, {Enemy(0x100, 0x11, 2, 2.0f)})).size() == 1);
}

TEST_CASE("objects: the fights the player count asks about are our own living enemies hit lately") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 6, 3.0f), Enemy(0x200, 0x22, 6, 9.0f)});
    Own(sync, *sync.IdOf(0x100), 1, 1);
    Own(sync, *sync.IdOf(0x200), 2, 1);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 6, 3.0f), Enemy(0x200, 0x22, 6, 9.0f)});
    CHECK(sync.OurFights(10 * kMs).empty());
    // Both hit: only ours is our fight.
    Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 5, 3.0f), Enemy(0x200, 0x22, 5, 9.0f)});
    const auto fights = sync.OurFights(20 * kMs);
    REQUIRE(fights.size() == 1);
    CHECK(fights[0][0] == doctest::Approx(3.0f));
    CHECK(sync.OurFights(20 * kMs + Sync::kFightUs).empty());
}

TEST_CASE("objects: a hit on a copy goes to the owner as DAMAGE, summed over 100 ms") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 6)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2, 1);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 6)});

    auto step = Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 5)});
    CHECK(All<proto::Damage>(step).empty());
    step = Tick(sync, 60 * kMs, {Enemy(0x100, 0x11, 3)});
    CHECK(All<proto::Damage>(step).empty());
    step = Tick(sync, 130 * kMs, {Enemy(0x100, 0x11, 3)});
    auto damage = All<proto::Damage>(step);
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].id == id);
    CHECK(damage[0].epoch == 1);
    CHECK(damage[0].amount == 3);
    CHECK(damage[0].player_number == proto::kPlayerSelf);
    // The presence now says it is in a fight.
    auto present = All<proto::ObjectPresent>(step);
    if (present.empty()) {
        present = All<proto::ObjectPresent>(Tick(sync, 2200 * kMs, {Enemy(0x100, 0x11, 3)}));
    }
    REQUIRE(present.size() == 1);
    CHECK((present[0].objects[0].flags & proto::object_presence::in_fight) != 0);
    // Copies send no samples.
    CHECK(All<proto::ObjectSample>(step).empty());
}

TEST_CASE("objects: a boss copy's hit place goes with its DAMAGE, and the owner's replay lands there (boss-intro)") {
    // Gohma's weak point is a headshot check against her Eyelid_Down bone: a non-owner's finishing hit must land
    // at her eye in the owner's game, not at her feet.
    const proto::Vec3 eye{18.5f, 61.5f, 67.8f};
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync copy;
    Tick(copy, 0, {Enemy(0x100, 0x11, 2, 0.0f, kBoss)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);
    Tick(copy, 10 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, kBoss)});
    Seen hit = Enemy(0x100, 0x11, 0, 0.0f, kBoss);
    hit.hit_at = eye;
    Tick(copy, 20 * kMs, {hit});
    auto damage = All<proto::Damage>(Tick(copy, 130 * kMs, {Enemy(0x100, 0x11, 0, 0.0f, kBoss)}));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].hit_at == std::optional<proto::Vec3>(eye));

    Sync owner;
    owner.SetHurt(true);
    Tick(owner, 0, {Enemy(0x200, 0x11, 2, 0.0f, kBoss)});
    const proto::ObjectId oid = *owner.IdOf(0x200);
    Own(owner, oid, 1);
    proto::Damage d = damage[0];
    d.player_number = 2;
    d.id = oid;
    owner.Receive(d);
    auto step = Tick(owner, 140 * kMs, {Enemy(0x200, 0x11, 2, 0.0f, kBoss)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].hurt == 2);
    CHECK(step.writes[0].hit_at == std::optional<proto::Vec3>(eye));
    // The boss's game took 1 of the replay (it holds at 1): no life is written for a boss, ever; the rest goes
    // to its own Life step (boss-hits), which clamps it as the game does.
    step = Tick(owner, 700 * kMs, {Enemy(0x200, 0x11, 1, 0.0f, kBoss)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].direct);
    CHECK(step.writes[0].hurt == 1);
    CHECK(owner.BossHitsStepped() == 1);
}

TEST_CASE("objects: another player's hit our boss refused as a replay goes to its own Life step (boss-hits)") {
    // A player's log as Gohma's owner: 23 DAMAGE from the other players, no replay taken ("did not take"). The
    // hitter's game judged the hit on its copy; the owner's game takes the amount through its Life step.
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync owner;
    owner.SetHurt(true);
    Tick(owner, 0, {Enemy(0x200, 0x11, 21, 0.0f, kBoss)});
    const proto::ObjectId oid = *owner.IdOf(0x200);
    Own(owner, oid, 1);
    proto::Damage d;
    d.player_number = 2;
    d.id = oid;
    d.amount = 2;
    owner.Receive(d);
    auto step = Tick(owner, 100 * kMs, {Enemy(0x200, 0x11, 21, 0.0f, kBoss)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].hurt == 2);  // the replay first (her reaction where her game takes it)
    CHECK_FALSE(step.writes[0].direct);
    CHECK(Tick(owner, 300 * kMs, {Enemy(0x200, 0x11, 21, 0.0f, kBoss)}).writes.empty());
    // Refused: after the wait the whole 2 goes to her Life step, once.
    step = Tick(owner, 600 * kMs, {Enemy(0x200, 0x11, 21, 0.0f, kBoss)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].direct);
    CHECK(step.writes[0].hurt == 2);
    CHECK(step.writes[0].life == 19);
    CHECK(step.writes[0].address == 0x200);
    // Taken: 21 -> 19 is no hit of ours (nothing sent), and nothing more is given.
    step = Tick(owner, 700 * kMs, {Enemy(0x200, 0x11, 19, 0.0f, kBoss)});
    CHECK(step.writes.empty());
    CHECK(All<proto::Damage>(step).empty());
    CHECK(Tick(owner, 1500 * kMs, {Enemy(0x200, 0x11, 19, 0.0f, kBoss)}).writes.empty());
    CHECK(owner.BossHitsStepped() == 1);

    // A replay her game takes (the eye in her own chance time): nothing more given.
    d.amount = 1;
    owner.Receive(d);
    step = Tick(owner, 1600 * kMs, {Enemy(0x200, 0x11, 19, 0.0f, kBoss)});
    REQUIRE(step.writes.size() == 1);
    CHECK_FALSE(step.writes[0].direct);
    Tick(owner, 1700 * kMs, {Enemy(0x200, 0x11, 18, 0.0f, kBoss)});
    CHECK(Tick(owner, 2200 * kMs, {Enemy(0x200, 0x11, 18, 0.0f, kBoss)}).writes.empty());
    CHECK(owner.BossHitsStepped() == 1);
}

TEST_CASE("objects: a boss copy's refused owner hit gives only the owner's life to its Life step (issue 403)") {
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);
    proto::ObjectSample s;
    s.player_number = 2;
    s.id = id;
    s.epoch = 1;
    s.state.life = proto::ObjectLife{19, 21};
    copy.Receive(s);
    auto step = Tick(copy, 100 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    REQUIRE(step.writes.size() == 1);
    CHECK_FALSE(step.writes[0].direct);
    step = Tick(copy, 600 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    // (the owner judged the hit: its life, never a hurt nor a direct hit of ours)
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 19);
    CHECK(step.writes[0].hurt == 0);
    CHECK_FALSE(step.writes[0].direct);
    CHECK(copy.BossHitsStepped() == 1);
}

namespace {
proto::ObjectSample LifeSample(const proto::ObjectId& id, std::int32_t life, std::int32_t max) {
    proto::ObjectSample s;
    s.player_number = 2;
    s.id = id;
    s.epoch = 1;
    s.state.life = proto::ObjectLife{life, max};
    return s;
}
}  // namespace

TEST_CASE("fix-gohma-host-no-drop-scene-0152: the owner's Appear ask reaches a copy held before it (t5-rc4-gohma-2128)") {
    // The host's copy asks first and is held (A log :19720); then the owner's game takes the Appear (B :20088). The walk
    // runs on the server's clock (370 s after its start), the gate on our own steady clock: the mark must go all the same.
    using CoopBossAsk::Boss;
    using CoopBossAsk::Verdict;
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    const char* kAppear = "InsideTheDekuTree_BossAppear";
    auto& book = CoopBossAsk::TheBook();
    for (const std::uint64_t server : {370'000 * kMs, std::uint64_t{1} << 60}) {  // younger, older than our own clock
        CAPTURE(server);
        book.Forget();
        Sync owner;
        Tick(owner, server, {Enemy(0x200, 0x11, 21, 0.0f, kBoss)}, 2);
        const proto::ObjectId id = *owner.IdOf(0x200);
        Own(owner, id, 2, 1);
        book.Publish(std::vector<Boss>{{0x200, kBoss, false}});
        for (const auto& s : All<proto::ObjectSample>(Tick(owner, server + 10 * kMs, {Enemy(0x200, 0x11, 21, 0.0f, kBoss)}, 2))) {
            CHECK_FALSE(s.state.ask);  // nothing asked yet
        }
        REQUIRE(book.Gate(kAppear, CoopEvery::NowUs()) == Verdict::pass);
        // At once, not with the next still sample (1 s): the scenes start together.
        const auto sent = All<proto::ObjectSample>(Tick(owner, server + 80 * kMs, {Enemy(0x200, 0x11, 21, 0.0f, kBoss)}, 2));
        REQUIRE(sent.size() == 1);
        REQUIRE(sent[0].state.ask);

        book.Forget();  // the host's game
        Sync copy;
        Tick(copy, server, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
        Own(copy, *copy.IdOf(0x100), 2, 1);
        Tick(copy, server + 10 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
        book.Publish(std::vector<Boss>{{0x100, kBoss, true}});
        CHECK(book.Gate(kAppear, CoopEvery::NowUs()) == Verdict::hold);
        proto::ObjectSample in = sent[0];
        in.player_number = 2;
        copy.Receive(in);
        Tick(copy, server + 120 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
        CHECK(book.Gate(kAppear, CoopEvery::NowUs()) == Verdict::owner_asked);
    }
    book.Forget();
}

TEST_CASE("fix-boss-aim-clock-mix-0153: who hit a boss, and its hits on others, count by our own clock") {
    // The walk runs on the server's clock, the pick (coop_boss_game.cpp Steer) on our own steady one.
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    using P = std::optional<std::uint8_t>;
    auto& board = CoopBossAim::TheBoard();
    for (const std::uint64_t server : {370'000 * kMs, std::uint64_t{1} << 60}) {  // younger, older than our own clock
        CAPTURE(server);
        const auto fresh_boss = [&](Sync& owner) {
            board.Forget();
            owner.SetHurt(true);
            Tick(owner, server, {Enemy(0x200, 0x11, 20, 0.0f, kBoss)});
            const proto::ObjectId id = *owner.IdOf(0x200);
            Own(owner, id, 1, 1);
            Tick(owner, server + 50 * kMs, {Enemy(0x200, 0x11, 20, 0.0f, kBoss)});
            CHECK_FALSE(board.MoodOf(0x200, CoopEvery::NowUs()).hitter);
            return id;
        };
        proto::Damage d;
        d.player_number = 2;
        d.epoch = 1;
        {   // another player's hit
            Sync owner;
            d.id = fresh_boss(owner);
            d.amount = 2;
            owner.Receive(d);
            Tick(owner, server + 100 * kMs, {Enemy(0x200, 0x11, 20, 0.0f, kBoss)});
            CHECK(board.MoodOf(0x200, CoopEvery::NowUs()).hitter == P(2));
        }
        {   // another player's stun, no life lost
            Sync owner;
            d.id = fresh_boss(owner);
            d.amount = 0;
            d.hit_record.emplace();
            owner.Receive(d);
            for (const std::uint64_t ms : {100, 300, 410}) {
                Tick(owner, server + ms * kMs, {Enemy(0x200, 0x11, 20, 0.0f, kBoss)});
            }
            CHECK(board.MoodOf(0x200, CoopEvery::NowUs()).hitter == P(2));
        }
        {   // our own Link's hit, with and without life lost, and one that is not ours
            for (const int life : {18, 20}) {
                for (const bool ours : {true, false}) {
                    CAPTURE(life);
                    CAPTURE(ours);
                    Sync owner;
                    fresh_boss(owner);
                    Seen hit = Enemy(0x200, 0x11, life, 0.0f, kBoss);
                    hit.own_hit = true;
                    hit.boss_hit_ours = ours;  // (hit_ours is reset for a boss)
                    Tick(owner, server + 100 * kMs, {hit});
                    CHECK(board.MoodOf(0x200, CoopEvery::NowUs()).hitter == (ours ? P(0) : P{}));
                }
            }
        }
        {   // her hit on another player goes out while it is fresh, an old one never
            Sync owner;
            fresh_boss(owner);
            const std::uint64_t now = CoopEvery::NowUs();
            REQUIRE(now > 2 * CoopBossAim::kHitShowUs);
            board.Own(0x200, std::uint8_t{2});
            board.Hit(0x200, 2, 4, {}, now - 2 * CoopBossAim::kHitShowUs);
            const std::uint32_t seq = board.Hit(0x200, 2, 4, {}, now);
            const auto sent = All<proto::ObjectSample>(
                Tick(owner, server + 200 * kMs, {Enemy(0x200, 0x11, 20, 0.0f, kBoss)}));
            REQUIRE(sent.size() == 1);
            REQUIRE(sent[0].state.aim);
            REQUIRE(sent[0].state.aim->hits.size() == 1);
            CHECK(sent[0].state.aim->hits[0].seq == seq);
        }
    }
    board.Forget();
}

TEST_CASE("objects: our own hit on a boss copy while the owner's refused replay waits is sent, not booked as it") {
    // Probe boss-handover 20261117-114108: Gohma's copy in A's game waited all fight on B's replayed hit (her game
    // refuses it, the next sample asks again); A's own hits fell into "our own hurt landing" and 2 of 3 were never
    // sent. Our game's own hit moves the Life component's last hit id to one we did not replay (Seen::own_hit).
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    for (const bool own : {true, false}) {
        Sync copy;
        copy.SetHurt(true);
        Tick(copy, 0, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
        const proto::ObjectId id = *copy.IdOf(0x100);
        Own(copy, id, 2, 1);
        copy.Receive(LifeSample(id, 18, 21));
        REQUIRE(Tick(copy, 100 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)}).writes.size() == 1);  // the replay
        Seen hit = Enemy(0x100, 0x11, 19, 0.0f, kBoss);
        hit.own_hit = own;
        Tick(copy, 150 * kMs, {hit});
        const auto damage = All<proto::Damage>(Tick(copy, 300 * kMs, {Enemy(0x100, 0x11, 19, 0.0f, kBoss)}));
        if (!own) {
            CHECK(damage.empty());  // (no hit id of ours moved: the fall is the replay landing, as before)
            continue;
        }
        REQUIRE(damage.size() == 1);
        CHECK(damage[0].amount == 2);
        CHECK(copy.OwnHitsKept() == 1);
        // The owner takes it (18 - 2): no new replay is asked for our own hit.
        copy.Receive(LifeSample(id, 16, 21));
        CHECK(Tick(copy, 350 * kMs, {Enemy(0x100, 0x11, 19, 0.0f, kBoss)}).writes.empty());
    }
}

TEST_CASE("objects: an enemy copy keeps our own hit made while a replay waits, also in the late window") {
    for (const bool same_walk : {false, true}) {
        Sync copy;
        copy.SetHurt(true);
        Tick(copy, 0, {Enemy(0x100, 0x11, 10)});
        const proto::ObjectId id = *copy.IdOf(0x100);
        Own(copy, id, 2, 1);
        copy.Receive(LifeSample(id, 7, 10));
        REQUIRE(Tick(copy, 100 * kMs, {Enemy(0x100, 0x11, 10)}).writes.size() == 1);  // the replay of 3
        // Our hit of 2, alone or in the same walk as the replay landing (its id reached too).
        Seen hit = Enemy(0x100, 0x11, same_walk ? 5 : 8);
        hit.own_hit = true;
        hit.replay_hit = same_walk;
        Tick(copy, 150 * kMs, {hit});
        const auto damage = All<proto::Damage>(Tick(copy, 300 * kMs, {Enemy(0x100, 0x11, same_walk ? 5 : 8)}));
        REQUIRE(damage.size() == 1);
        CHECK(damage[0].amount == 2);
        if (!same_walk) {
            // The replay never landed: at its end the life is the owner's with our hit in it (10 - 3 - 2).
            const auto end = Tick(copy, 600 * kMs, {Enemy(0x100, 0x11, 8)});
            REQUIRE(end.writes.size() == 1);
            CHECK(end.writes[0].life == 5);
        }
    }
    // The late window (the game may still take the written replay): our own hit there is ours, not put back.
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {Enemy(0x100, 0x11, 10)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);
    copy.Receive(LifeSample(id, 7, 10));
    Tick(copy, 100 * kMs, {Enemy(0x100, 0x11, 10)});
    // The replay was never taken: 7 given at its end, the late window open; its game keeps 10 for now.
    REQUIRE(Tick(copy, 600 * kMs, {Enemy(0x100, 0x11, 10)}).writes.size() == 1);
    Seen hit = Enemy(0x100, 0x11, 8);
    hit.own_hit = true;
    Tick(copy, 700 * kMs, {hit});
    const auto damage = All<proto::Damage>(Tick(copy, 850 * kMs, {Enemy(0x100, 0x11, 8)}));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].amount == 2);  // (without own_hit: booked as the late take and lost)
}

TEST_CASE("objects: our own hit and the late replay taken in the same walk: only ours is sent (late window)") {
    // review-a38-3 on 6bcc6066: in the late window (hurt_left 0, late_left > 0) the game took the given-up replay
    // late in the same walk as our own hit (own_hit and replay_hit): the whole fall went out as ours. Only a
    // reacting enemy has a late window (a pot, a crate or an animal gets its life written at once: Sync::Lower).
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {Enemy(0x100, 0x11, 10)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);
    copy.Receive(LifeSample(id, 7, 10));
    Tick(copy, 100 * kMs, {Enemy(0x100, 0x11, 10)});
    // The replay was never taken: 7 given at its end, the late window open; its game still reads 10.
    REQUIRE(Tick(copy, 600 * kMs, {Enemy(0x100, 0x11, 10)}).writes.size() == 1);
    // Now the game takes the late 3 and our own hit of 2 in one walk: 10 -> 5.
    Seen hit = Enemy(0x100, 0x11, 5);
    hit.own_hit = true;
    hit.replay_hit = true;
    CHECK(Tick(copy, 700 * kMs, {hit}).writes.empty());  // an enemy keeps what its game took (never written up)
    const auto damage = All<proto::Damage>(Tick(copy, 850 * kMs, {Enemy(0x100, 0x11, 5)}));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].amount == 2);  // (was 5: the late take sent as ours, the owner hit twice)
}

TEST_CASE("objects: our own hit on our boss while a hitter's refused DAMAGE waits keeps both") {
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync owner;
    owner.SetHurt(true);
    Tick(owner, 0, {Enemy(0x200, 0x11, 20, 0.0f, kBoss)});
    const proto::ObjectId oid = *owner.IdOf(0x200);
    Own(owner, oid, 1);
    proto::Damage d;
    d.player_number = 2;
    d.id = oid;
    d.amount = 3;
    owner.Receive(d);
    REQUIRE(Tick(owner, 100 * kMs, {Enemy(0x200, 0x11, 20, 0.0f, kBoss)}).writes.size() == 1);  // the replay
    Seen hit = Enemy(0x200, 0x11, 18, 0.0f, kBoss);
    hit.own_hit = true;
    Tick(owner, 150 * kMs, {hit});
    // Her game refused the replay: the hitter's 3 goes to her own Life step on top of our 2 (20 - 2 - 3).
    const auto step = Tick(owner, 600 * kMs, {Enemy(0x200, 0x11, 18, 0.0f, kBoss)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].direct);
    CHECK(step.writes[0].life == 15);
    CHECK(step.writes[0].hurt == 3);
}

TEST_CASE("objects: the test hit stands in for our game's own hit (TestOwnHit)") {
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);
    copy.Receive(LifeSample(id, 18, 21));
    Tick(copy, 100 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    copy.TestOwnHit(0x100, 120 * kMs);
    Tick(copy, 150 * kMs, {Enemy(0x100, 0x11, 19, 0.0f, kBoss)});
    const auto damage = All<proto::Damage>(Tick(copy, 300 * kMs, {Enemy(0x100, 0x11, 19, 0.0f, kBoss)}));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].amount == 2);
}

TEST_CASE("objects: a hit place never rides on a later DAMAGE (seen while ours, or an older sum)") {
    const proto::Vec3 eye{18.5f, 61.5f, 67.8f};
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 4, 0.0f, kBoss)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);  // ours: our game's own hit at the eye, nothing to send
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 4, 0.0f, kBoss)});
    Seen ours = Enemy(0x100, 0x11, 3, 0.0f, kBoss);
    ours.hit_at = eye;
    Tick(sync, 20 * kMs, {ours});
    Own(sync, id, 2, 1);  // handed over: now a copy
    Tick(sync, 30 * kMs, {Enemy(0x100, 0x11, 3, 0.0f, kBoss)});
    Tick(sync, 40 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, kBoss)});  // a plain drop, no place this walk
    auto damage = All<proto::Damage>(Tick(sync, 150 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, kBoss)}));
    REQUIRE(damage.size() == 1);
    CHECK_FALSE(damage[0].hit_at);
    // A place with one sum, then a later sum without one: the second goes without.
    Seen at = Enemy(0x100, 0x11, 1, 0.0f, kBoss);
    at.hit_at = eye;
    Tick(sync, 160 * kMs, {at});
    damage = All<proto::Damage>(Tick(sync, 270 * kMs, {Enemy(0x100, 0x11, 1, 0.0f, kBoss)}));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].hit_at == std::optional<proto::Vec3>(eye));
    Tick(sync, 280 * kMs, {Enemy(0x100, 0x11, 0, 0.0f, kBoss)});
    damage = All<proto::Damage>(Tick(sync, 400 * kMs, {Enemy(0x100, 0x11, 0, 0.0f, kBoss)}));
    REQUIRE(damage.size() == 1);
    CHECK_FALSE(damage[0].hit_at);
}

TEST_CASE("objects: a hit place read a walk before its life drop still goes with it, not later (review)") {
    const proto::Vec3 eye{18.5f, 61.5f, 67.8f};
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 4, 0.0f, kBoss)});
    Own(sync, *sync.IdOf(0x100), 2, 1);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 4, 0.0f, kBoss)});
    Seen id_moved = Enemy(0x100, 0x11, 4, 0.0f, kBoss);  // the hit id moved, the life not yet
    id_moved.hit_at = eye;
    Tick(sync, 20 * kMs, {id_moved});
    Tick(sync, 40 * kMs, {Enemy(0x100, 0x11, 3, 0.0f, kBoss)});  // the drop, one walk later
    auto damage = All<proto::Damage>(Tick(sync, 150 * kMs, {Enemy(0x100, 0x11, 3, 0.0f, kBoss)}));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].hit_at == std::optional<proto::Vec3>(eye));
    // A place whose drop comes too late (past kHitPlaceKeepUs) goes with nothing.
    Seen old = Enemy(0x100, 0x11, 3, 0.0f, kBoss);
    old.hit_at = eye;
    Tick(sync, 160 * kMs, {old});
    Tick(sync, 500 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, kBoss)});
    damage = All<proto::Damage>(Tick(sync, 620 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, kBoss)}));
    REQUIRE(damage.size() == 1);
    CHECK_FALSE(damage[0].hit_at);
}

TEST_CASE("objects: whose boss it is stays known a while after the owner's boss left the walk (review boss-intro2)") {
    // The owner's Gohma is deleted by her own death event: her death must still be the owner's then.
    const std::array<std::string_view, 1> bodies{"Enemy_DungeonBoss_Gohma"};
    std::map<std::string, CoopObjects::BossOwnership, std::less<>> last;
    const std::vector<Seen> with{Enemy(0x100, 0x11, 1, 0.0f, "Enemy_DungeonBoss_Gohma")};
    const std::vector<std::uint64_t> ours{0x100};
    CHECK(CoopObjects::BossOurs(with, ours, bodies, 1'000'000, last) == std::optional(true));
    CHECK(CoopObjects::BossOurs({}, {}, bodies, 3'000'000, last) == std::optional(true));  // gone: the last reading
    CHECK_FALSE(CoopObjects::BossOurs({}, {}, bodies, 1'000'000 + CoopObjects::kBossOursKeepUs + 1, last));
    // A copy: false while seen, false after.
    std::map<std::string, CoopObjects::BossOwnership, std::less<>> copy;
    CHECK(CoopObjects::BossOurs(with, {}, bodies, 1'000'000, copy) == std::optional(false));
    CHECK(CoopObjects::BossOurs({}, {}, bodies, 2'000'000, copy) == std::optional(false));
    // Never seen: nothing.
    std::map<std::string, CoopObjects::BossOwnership, std::less<>> none;
    CHECK_FALSE(CoopObjects::BossOurs({}, {}, bodies, 1'000'000, none));
    // Ours, then handed to the other player while still seen: a copy from that walk on, also once she is gone.
    std::map<std::string, CoopObjects::BossOwnership, std::less<>> flip;
    CHECK(CoopObjects::BossOurs(with, ours, bodies, 1'000'000, flip) == std::optional(true));
    CHECK(CoopObjects::BossOurs(with, {}, bodies, 2'000'000, flip) == std::optional(false));
    CHECK(CoopObjects::BossOurs({}, {}, bodies, 3'000'000, flip) == std::optional(false));
    // And back (a stun hands her to us): ours again.
    CHECK(CoopObjects::BossOurs(with, ours, bodies, 4'000'000, flip) == std::optional(true));
}

TEST_CASE("objects: a hit place is kept only finite and near the boss") {
    const proto::Vec3 boss{18.0f, 60.0f, 67.0f};
    CHECK(CoopObjects::CheckedHitPlace({18.5f, 61.5f, 67.8f}, boss, 12.0f));
    CHECK_FALSE(CoopObjects::CheckedHitPlace({18.5f, 90.0f, 67.8f}, boss, 12.0f));
    CHECK_FALSE(CoopObjects::CheckedHitPlace({std::nanf(""), 61.0f, 67.0f}, boss, 12.0f));
}

TEST_CASE("objects: no owner yet or our own enemy: a life drop sends no DAMAGE") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 6)});
    CHECK(All<proto::Damage>(Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 5)})).empty());
    CHECK(All<proto::Damage>(Tick(sync, 200 * kMs, {Enemy(0x100, 0x11, 5)})).empty());
    Own(sync, *sync.IdOf(0x100), 1);
    Tick(sync, 210 * kMs, {Enemy(0x100, 0x11, 5)});
    CHECK(All<proto::Damage>(Tick(sync, 220 * kMs, {Enemy(0x100, 0x11, 4)})).empty());
    CHECK(All<proto::Damage>(Tick(sync, 400 * kMs, {Enemy(0x100, 0x11, 4)})).empty());
}

TEST_CASE("objects: the owner writes DAMAGE into its enemy, never below 0") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 3)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    proto::Damage d;
    d.player_number = 2;
    d.id = id;
    d.amount = 1;
    sync.Receive(d);
    auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 3)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].address == 0x100);
    CHECK(step.writes[0].life == 2);
    // The first sample carries the written life, and it is no hit of ours.
    auto samples = All<proto::ObjectSample>(step);
    REQUIRE(samples.size() == 1);
    CHECK(samples[0].state.life->life == 2);
    CHECK(All<proto::Damage>(Tick(sync, 80 * kMs, {Enemy(0x100, 0x11, 2)})).empty());

    d.amount = 9;
    sync.Receive(d);
    step = Tick(sync, 90 * kMs, {Enemy(0x100, 0x11, 2)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 0);
    // Damage for an enemy we do not have is dropped.
    d.id.value = 0x99;
    sync.Receive(d);
    CHECK(Tick(sync, 100 * kMs, {Enemy(0x100, 0x11, 0)}).writes.empty());
}

TEST_CASE("objects: no KILL_CREDIT while enemy forms are out of the build (forms-off-0131)") {
    Sync sync;
    CHECK(sync.credit_kills == CoopEnemyForms::kBuilt);
    CHECK_FALSE(sync.credit_kills);  // 0.13.0: forms are out, nothing of them goes on the wire
    Tick(sync, 0, {Enemy(0x100, 0x11, 3, 0.0f, "Enemy_Stalchild_Big")});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    proto::Damage d;
    d.player_number = 2;
    d.id = id;
    d.amount = 5;
    sync.Receive(d);
    CHECK(All<proto::KillCredit>(Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Stalchild_Big")})).empty());
}

TEST_CASE("objects: another player's DAMAGE that kills our enemy sends them KILL_CREDIT, once (row 342 P3)") {
    Sync sync;
    sync.credit_kills = true;  // (the rule, for when forms are built again)
    Tick(sync, 0, {Enemy(0x100, 0x11, 3, 0.0f, "Enemy_Stalchild_Big")});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    proto::Damage d;
    d.player_number = 2;
    d.id = id;
    d.amount = 1;
    sync.Receive(d);
    auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 3, 0.0f, "Enemy_Stalchild_Big")});
    CHECK(All<proto::KillCredit>(step).empty());  // not dead: no credit
    d.amount = 5;
    sync.Receive(d);
    step = Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Stalchild_Big")});
    auto credit = All<proto::KillCredit>(step);
    REQUIRE(credit.size() == 1);
    CHECK(credit[0] == proto::KillCredit{proto::kPlayerSelf, 2, "Enemy_Stalchild_Big"});  // the killer's game folds it
    CHECK(proto::encode(proto::Message{credit[0]}).has_value());
    // Another hit on the dead one (or the same DAMAGE again): counted once.
    sync.Receive(d);
    step = Tick(sync, 30 * kMs, {Enemy(0x100, 0x11, 0, 0.0f, "Enemy_Stalchild_Big")});
    CHECK(All<proto::KillCredit>(step).empty());
}

TEST_CASE("objects: our own kill, or a kill of a non-enemy, sends no KILL_CREDIT") {
    Sync sync;
    sync.credit_kills = true;
    Tick(sync, 0, {Enemy(0x100, 0x11, 1), Enemy(0x200, 0x12, 1, 5.0f, "Obj_Pot")});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    // Our own life drop (our hit): the game counts it itself.
    auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 0), Enemy(0x200, 0x12, 1, 5.0f, "Obj_Pot")});
    CHECK(All<proto::KillCredit>(step).empty());
    if (const auto pot = sync.IdOf(0x200)) {
        Own(sync, *pot, 1);
        proto::Damage d;
        d.player_number = 2;
        d.id = *pot;
        d.amount = 5;
        sync.Receive(d);
        CHECK(All<proto::KillCredit>(Tick(sync, 20 * kMs, {Enemy(0x200, 0x12, 1, 5.0f, "Obj_Pot")})).empty());
    }
}

TEST_CASE("objects: a copy takes the owner's life, but is never healed back up to it (native rule)") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 4)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    proto::ObjectSample s;
    s.player_number = 2;
    s.id = id;
    s.state.life = proto::ObjectLife{3, 4};
    sync.Receive(s);
    auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 4)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 3);
    // Our write is not our hit.
    Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 3)});
    CHECK(All<proto::Damage>(Tick(sync, 200 * kMs, {Enemy(0x100, 0x11, 3)})).empty());

    // We hit it (3 -> 2); a sample the owner sent before our DAMAGE says 3.
    Tick(sync, 300 * kMs, {Enemy(0x100, 0x11, 2)});
    sync.Receive(s);
    CHECK(Tick(sync, 310 * kMs, {Enemy(0x100, 0x11, 2)}).writes.empty());
    CHECK(All<proto::Damage>(Tick(sync, 400 * kMs, {Enemy(0x100, 0x11, 2)})).size() == 1);
    sync.Receive(s);
    CHECK(Tick(sync, 500 * kMs, {Enemy(0x100, 0x11, 2)}).writes.empty());
    // Long after, still no write: no game path raises an enemy's life, so the copy keeps its own.
    sync.Receive(s);
    step = Tick(sync, 1500 * kMs, {Enemy(0x100, 0x11, 2)});
    CHECK(step.writes.empty());
    CHECK(All<proto::Damage>(step).empty());
    // The owner's next fall below ours still comes down to the copy.
    s.state.life = proto::ObjectLife{1, 4};
    sync.Receive(s);
    step = Tick(sync, 1600 * kMs, {Enemy(0x100, 0x11, 2)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 1);
}

TEST_CASE("objects: HANDOVER_STATE gives the new owner the last life") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 4)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    proto::HandoverState h;
    h.player_number = 2;
    h.id = id;
    h.epoch = 1;
    h.state.life = proto::ObjectLife{1, 4};
    sync.Receive(h);
    Own(sync, id, 1, 1);
    auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 4)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 1);
    CHECK(sync.OwnerOf(id) == 1);
}

TEST_CASE("objects: every message it sends passes the client's own check") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 4)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 4)});
    auto step = Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 3)});
    auto more = Tick(sync, 200 * kMs, {Enemy(0x100, 0x11, 3)});
    step.send.insert(step.send.end(), more.send.begin(), more.send.end());
    Own(sync, id, 1);
    more = Tick(sync, 300 * kMs, {Enemy(0x100, 0x11, 3)});
    step.send.insert(step.send.end(), more.send.begin(), more.send.end());
    REQUIRE(step.send.size() >= 3);
    for (const auto& m : step.send) {
        CHECK(proto::check_received(m, proto::Sender::client, proto::channel_of(m)) ==
              proto::Error::none);
    }
}

TEST_CASE("objects: animals and townspeople are shared too (hits on a cucco)") {
    CHECK(CoopObjects::IsShared("Animal_Cucco"));
    // epona-ride: each game keeps its own ridable Epona (the ride sync shows the other's).
    CHECK_FALSE(CoopObjects::IsShared("Animal_Epona_Adult"));
    CHECK(CoopObjects::IsShared("Npc_Hylia_051"));
    CHECK_FALSE(CoopObjects::IsShared("CoopPuppet_Child"));
    CHECK_FALSE(CoopObjects::IsShared("Npc_Navi"));
    CHECK_FALSE(CoopObjects::IsShared("Npc_Equipment_002"));
    CHECK_FALSE(CoopObjects::IsShared("Npc_Invisible_Hylia_Dampe_001"));
}

TEST_CASE("objects: the enemies' brain path takes plain enemies only (fable-g4-enemies)") {
    CHECK(CoopObjects::OnBrainPath("Enemy_Dekubaba"));
    CHECK(CoopObjects::OnBrainPath("Enemy_Skulltula"));
    CHECK(CoopObjects::OnBrainPath("Enemy_Scrub_Deku"));
    // Bosses have their own entry; own puzzles, the picture book and everything that is no Enemy_ stay out.
    CHECK_FALSE(CoopObjects::OnBrainPath("Enemy_DungeonBoss_Gohma"));
    CHECK_FALSE(CoopObjects::OnBrainPath("Enemy_MiddleBoss_GerudoThief"));
    CHECK(CoopObjects::OnBrainPath("Enemy_Scrub_Deku_Brothers"));  // design-deku-scrubs-231-0144: shared copies
    CHECK_FALSE(CoopObjects::OnBrainPath("Enemy_Scrub_Business"));
    CHECK_FALSE(CoopObjects::OnBrainPath("Enemy_Dekubaba_Dictionary"));
    CHECK_FALSE(CoopObjects::OnBrainPath("Enemy_MoblinClub_ShockWave"));  // an enemy's shot
    CHECK_FALSE(CoopObjects::OnBrainPath("Npc_Zora_Ruto_Child_001"));
}

TEST_CASE("objects: townspeople and every enemy copy are followed each game frame (jitter-b, issue 239)") {
    CHECK(CoopObjects::FollowedEachFrame("Npc_Zora_Ruto_Child_001"));
    CHECK(CoopObjects::FollowedEachFrame("Enemy_Dekubaba"));
    CHECK(CoopObjects::FollowedEachFrame("Enemy_Peahat"));
    CHECK(CoopObjects::FollowedEachFrame("Enemy_MiddleBoss_GerudoThief"));
    CHECK(CoopObjects::FollowedEachFrame("Enemy_DungeonBoss_Gohma"));
    CHECK(CoopObjects::FollowedEachFrame("Enemy_DungeonBoss_BongoBongo_LeftHand"));  // a part with its root
    CHECK_FALSE(CoopObjects::FollowedEachFrame("Enemy_Dekubaba_Dictionary"));
    CHECK_FALSE(CoopObjects::FollowedEachFrame("Obj_Kibako"));
    CHECK_FALSE(CoopObjects::FollowedEachFrame(""));
}

TEST_CASE("objects: animal copies are followed each game frame too (row 392)") {
    // Owner rc4: cuccos and cows jittered on the other screen: they never had the Follower.
    CHECK(CoopObjects::FollowedEachFrame("Animal_Cucco_CatchCucco"));
    CHECK(CoopObjects::FollowedEachFrame("Animal_Cow"));
    // Pots, crates and rocks are placed by coop_world (world: "... moves place our copy ... with their speed").
    CHECK_FALSE(CoopObjects::FollowedEachFrame("Obj_Pot_A_01"));
    CHECK_FALSE(CoopObjects::FollowedEachFrame("Obj_Plant_Grass_A_01"));
}

TEST_CASE("objects: the Lost Woods stage scrubs are each game's own, the Scrub Brothers are shared (231)") {
    // design-deku-scrubs-231-0144: the 2-3-1 brothers are one shared group one game runs (no longer issue 149's own).
    CHECK(CoopObjects::IsShared("Enemy_Scrub_Deku_Brothers"));
    CHECK_FALSE(CoopObjects::IsOwnPuzzle("Enemy_Scrub_Deku_Brothers"));
    CHECK(CoopObjects::IsScrubBrother("Enemy_Scrub_Deku_Brothers"));
    CHECK(CoopObjects::PackFamily("Enemy_Scrub_Deku_Brothers") == "scrub_brothers");
    CHECK_FALSE(CoopObjects::MiddleBossPair(CoopObjects::PackFamily("Enemy_Scrub_Deku_Brothers")));
    for (const char* other : {"Enemy_Scrub_Deku", "Enemy_Scrub_Business", "Enemy_Scrub_ForestStage", "Enemy_Scrub_Mad"}) {
        CAPTURE(other);
        CHECK_FALSE(CoopObjects::IsScrubBrother(other));
        CHECK(CoopObjects::PackFamily(other).empty());
    }
    CHECK(CoopObjects::IsOwnPuzzle("Enemy_Scrub_ForestStage"));
    CHECK_FALSE(CoopObjects::IsShared("Enemy_Scrub_ForestStage"));
    // The lone scrubs stay shared enemies.
    CHECK(CoopObjects::IsShared("Enemy_Scrub_Deku"));
    CHECK_FALSE(CoopObjects::IsOwnPuzzle("Enemy_Scrub_Deku"));
}

TEST_CASE("objects: Barinade's beam is each game's own, no part and not shared (G-Ba8, boss-sync-child P3)") {
    // Old code: a kAny part of Barinade (her owner's copy in every other game); dropped from the row only, it was
    // still shared as a lone boss group (its Enemy_DungeonBoss_ name) owned by the first game to list it.
    constexpr const char* kBeam = "Enemy_DungeonBoss_Barinade_Beam";
    CHECK(CoopObjects::PartOf(kBeam) == nullptr);
    CHECK_FALSE(CoopObjects::IsBossPart(kBeam));
    CHECK_FALSE(CoopObjects::IsShared(kBeam));
    CHECK(CoopEnemyShots::IsLastingBeam(kBeam));
    CHECK_FALSE(CoopEnemyShots::IsEnemyShot(kBeam));
    // Every lasting beam stays out of the objects sync (the related cases: none other is named Enemy_ today).
    for (const char* beam : {"BeamosBeam", "DungeonBossVolvagia_FireBreath", "Bubble_Green_Bullet_Aura"}) {
        CAPTURE(beam);
        CHECK(CoopEnemyShots::IsLastingBeam(beam));
        CHECK_FALSE(CoopObjects::IsShared(beam));
    }
    // Her other parts stay kAny boss parts, still shared.
    for (const char* part : {"Enemy_DungeonBoss_Barinade_Arm", "Enemy_DungeonBoss_Barinade_Attention",
                             "Enemy_DungeonBoss_Barinade_Jellyfish"}) {
        CAPTURE(part);
        REQUIRE(CoopObjects::PartOf(part) != nullptr);
        CHECK(CoopObjects::IsBossPart(part));
        CHECK(CoopObjects::IsShared(part));
    }
    CHECK_FALSE(CoopEnemyShots::IsLastingBeam("Enemy_Beamos"));
    CHECK(CoopObjects::IsShared("Enemy_Beamos"));
}

TEST_CASE("objects: Business Scrubs are each game's own shop (GitHub 253)") {
    for (const char* name : {"Enemy_Scrub_Business", "Enemy_Scrub_Business_Leaf", "Enemy_Scrub_Business_Seed"}) {
        CAPTURE(name);
        CHECK_FALSE(CoopObjects::IsShared(name));
        CHECK(CoopObjects::IsOwnPuzzle(name));
    }
    // Other scrubs and enemies are not caught by the prefix.
    CHECK(CoopObjects::IsShared("Enemy_Scrub_Mad"));
    CHECK(CoopObjects::IsShared("Enemy_Scrub_Deku"));
}

TEST_CASE("objects: Jabu-Jabu's child Ruto is one shared Ruto, her carry the carry claim's (row 304, #64)") {
    // Row 304: each game's own (#64) left a carried Ruto on no other screen. Shared again; #64's drop (the owner's
    // Crouch over our carried copy) is the carry claim's case ("carry claim: ... child Ruto" below).
    for (const char* ruto : {"Npc_Zora_Ruto_Child_001", "Npc_Zora_Ruto_Child_002"}) {
        CHECK_FALSE_MESSAGE(CoopObjects::IsOwnFollower(ruto), ruto);
        CHECK_MESSAGE(CoopObjects::IsShared(ruto), ruto);
    }
    // Other Zoras, and adult Ruto, stay shared NPCs.
    CHECK(CoopObjects::IsShared("Npc_Zora_ZU_001"));
    CHECK(CoopObjects::IsShared("Npc_Zora_Ruto_Adult_001"));
    CHECK_FALSE(CoopObjects::IsOwnFollower("Npc_Zora_Ruto_Adult_001"));
}

TEST_CASE("objects: every actor whose AI goes with the local Link is each game's own (row 214)") {
    // From the romfs AI scan (docs/objects.md "Followers"): the escape's Zelda waits for the player on her rail,
    // the dogs follow the player, the horses come to the Link that calls them.
    for (const char* own : {"Npc_Hylia_Zelda_Adult", "Npc_Hylia_Zelda_Adult_Scalable", "Animal_Dog_Brown",
                            "Animal_Dog_White", "Animal_Dog_Richard_01", "Animal_Dog_Richard_03", "Animal_Dog_Base",
                            "Animal_Epona_Adult", "Animal_Epona_Child", "Animal_Horse", "Animal_Horse_For_Ingo",
                            "Npc_Hylia_Dampe_002", "Npc_Hylia_Ingo_003_Adult"}) {
        CHECK_MESSAGE(CoopObjects::IsOwnFollower(own), own);
        CHECK_FALSE_MESSAGE(CoopObjects::IsShared(own), own);
    }
    // Not followers: they stay shared (child Zelda in the courtyard, Sheik, the wagon and archery horses, the
    // cuccos with their carry claim, Pierre and the shop clerks who only turn to the Link).
    for (const char* shared : {"Npc_Hylia_Zelda_Child", "Npc_Hylia_Sheik_Adult", "Animal_Horse_Wagon",
                               "Animal_Horse_Archery", "Animal_Cucco", "Npc_Pierre_CallOcarina",
                               "Npc_Goron_011_Shop_Child", "Npc_Hylia_051", "Npc_Kaepora",
                               "Npc_Kaepora_LakeHylia", "Npc_Kaepora_DeathMountainTrail", "Npc_Hylia_Dampe_001",
                               "Npc_Hylia_Ingo_001_Adult",  // (not the one who races)
                               "Npc_Zora_Ruto_Child_001"}) {  // row 304: carried, by the carry claim
        CHECK_FALSE_MESSAGE(CoopObjects::IsOwnFollower(shared), shared);
        CHECK_MESSAGE(CoopObjects::IsShared(shared), shared);
    }
    CHECK_FALSE(CoopObjects::IsOwnFollower(""));
}

TEST_CASE("objects: the escape's Zelda is never listed, so no owner, no copy and no second share (row 214)") {
    // Two games in the escape, each with its own Zelda (the same placement) next to a shared Stalfos.
    Sync one;
    Sync two;
    const Seen zelda_one = Enemy(0x700, 0xbc81f7fc2d70d29dULL, 100, 2.0f, "Npc_Hylia_Zelda_Adult");
    const Seen zelda_two = Enemy(0x900, 0xbc81f7fc2d70d29dULL, 100, 40.0f, "Npc_Hylia_Zelda_Adult");
    const Seen stalfos = Enemy(0x100, 0x11, 2, 5.0f, "Enemy_Stalfos_AlwaysRespawn");
    auto present = All<proto::ObjectPresent>(Tick(one, 0, {zelda_one, stalfos}));
    REQUIRE(present.size() == 1);
    REQUIRE(present[0].objects.size() == 1);  // the Stalfos only
    CHECK(present[0].objects[0].id.value == 0x11);
    CHECK_FALSE(one.IdOf(0x700).has_value());
    CHECK(one.IdOf(0x100).has_value());
    Tick(two, 0, {zelda_two});
    CHECK_FALSE(two.IdOf(0x900).has_value());
    // An older kit's owner for its id (it still shares her) binds to nothing here: nothing written to our Zelda.
    const proto::ObjectId theirs{proto::ObjectKind::placed, 0, 0xbc81f7fc2d70d29dULL};
    Own(one, theirs, 4, 1);
    Own(one, theirs, 2, 2);
    auto step = Tick(one, 100 * kMs, {zelda_one, stalfos});
    CHECK_FALSE(one.IdOf(0x700).has_value());
    for (const auto& w : step.writes) {
        CHECK(w.address != 0x700);
    }
    // A player who leaves and joins again mid-escort starts afresh and still lists no Zelda; the game made her
    // again (a new address, as after a load) is no new share either.
    Sync rejoined;
    const Seen zelda_again = Enemy(0x780, 0xbc81f7fc2d70d29dULL, 100, 2.0f, "Npc_Hylia_Zelda_Adult");
    present = All<proto::ObjectPresent>(Tick(rejoined, 200 * kMs, {zelda_again, stalfos}));
    REQUIRE(present.size() == 1);
    CHECK(present[0].objects.size() == 1);
    CHECK_FALSE(rejoined.IdOf(0x780).has_value());
    const Seen zelda_scene_made = Enemy(0x7c0, ~0ULL, 100, 3.0f, "Npc_Hylia_Zelda_Adult_Scalable");
    Tick(rejoined, 300 * kMs, {zelda_again, zelda_scene_made, stalfos});
    CHECK_FALSE(rejoined.IdOf(0x7c0).has_value());
}

TEST_CASE("objects: the pond's owner is each game's own, its fish are shared (issue 151)") {
    for (const char* own : {"Npc_Hylia_Fishman_001_Child", "Npc_Hylia_Fishman_001_Adult"}) {
        CHECK_MESSAGE(CoopObjects::IsOwnPuzzle(own), own);
        CHECK_FALSE_MESSAGE(CoopObjects::IsShared(own), own);
    }
    for (const char* fish : {"Animal_Fish_Bass", "Animal_Fish_Loach", "Animal_Fish_Blue",
                             "Animal_Fish_Blue_TargetAttention"}) {
        CHECK_MESSAGE(CoopObjects::IsShared(fish), fish);
        CHECK_MESSAGE(CoopObjects::IsFish(fish), fish);
        CHECK_FALSE_MESSAGE(CoopObjects::IsOwnPuzzle(fish), fish);
    }
    CHECK_FALSE(CoopObjects::IsFish("Animal_Cucco"));
    CHECK_FALSE(CoopObjects::IsFish("Item_Bottle_Fish"));
    // Other animals and townspeople stay shared.
    CHECK(CoopObjects::IsShared("Animal_Cucco"));
    CHECK(CoopObjects::IsShared("Npc_Hylia_051"));
    // The rod, lure, hat and sinking lures were never shared.
    for (const char* never : {"Weapon_FishingRod", "Weapon_Lure", "Obj_SinkingLure", "Obj_Hat_FishingPondOwner"}) {
        CHECK_FALSE_MESSAGE(CoopObjects::IsShared(never), never);
    }
}

TEST_CASE("objects: a rotation matrix goes to a quaternion and back") {
    // A turn of 90 degrees about y, then an arbitrary one.
    const CoopObjects::Mat3 turn{0, 0, 1, 0, 1, 0, -1, 0, 0};
    const auto back = CoopObjects::MatOf(CoopObjects::QuatOf(turn));
    for (std::size_t i = 0; i < 9; ++i) {
        CHECK(back[i] == doctest::Approx(turn[i]).epsilon(1e-5));
    }
    const proto::Quat q{0.2f, -0.5f, 0.3f, 0.787401f};
    const auto m = CoopObjects::MatOf(q);
    const auto q2 = CoopObjects::QuatOf(m);
    const float sign = q2[3] * q[3] < 0 ? -1.0f : 1.0f;
    for (std::size_t i = 0; i < 4; ++i) {
        CHECK(q2[i] * sign == doctest::Approx(q[i]).epsilon(1e-4));
    }
    CHECK(CoopObjects::QuatOf({}) == proto::Quat{0, 0, 0, 1});  // garbage reads as no turn
}

TEST_CASE("objects: the owner's samples carry rotation and velocity") {
    Sync sync;
    Seen e = Enemy(0x100, 0x11, 2, 0.0f);
    e.rotation = CoopObjects::Mat3{1, 0, 0, 0, 1, 0, 0, 0, 1};
    Tick(sync, 0, {e});
    Own(sync, *sync.IdOf(0x100), 1);
    Tick(sync, 10 * kMs, {e});
    e.position[0] = 1.0f;
    e.rotation = CoopObjects::Mat3{0, 0, 1, 0, 1, 0, -1, 0, 0};
    const auto samples = All<proto::ObjectSample>(Tick(sync, 110 * kMs, {e}));
    REQUIRE(samples.size() == 1);
    REQUIRE(samples[0].state.rotation);
    CHECK((*samples[0].state.rotation)[3] == doctest::Approx(0.7071f).epsilon(1e-3));
    REQUIRE(samples[0].state.velocity);
    CHECK((*samples[0].state.velocity)[0] == doctest::Approx(10.0f));  // 1 m in 0.1 s
    // Turning on the spot is a change too.
    e.rotation = CoopObjects::Mat3{1, 0, 0, 0, 1, 0, 0, 0, 1};
    CHECK(All<proto::ObjectSample>(Tick(sync, 170 * kMs, {e})).size() == 1);
}

TEST_CASE("objects: row 344: the owner's samples carry its model's stun look, and copies show it") {
    // Ours: a look read in the walk goes out in the sample, none when it is over.
    Sync sync;
    Seen e = Enemy(0x100, 0x11, 2, 0.0f);
    Tick(sync, 0, {e});
    Own(sync, *sync.IdOf(0x100), 1);
    Tick(sync, 10 * kMs, {e});
    e.look = proto::ObjectLook{1.0f, 1.0f, {}, 0.0f, 0.0f};
    auto samples = All<proto::ObjectSample>(Tick(sync, 110 * kMs, {e}));
    REQUIRE(samples.size() == 1);
    REQUIRE(samples[0].state.look);
    CHECK(*samples[0].state.look == proto::ObjectLook{1.0f, 1.0f, {}, 0.0f, 0.0f});
    std::vector<Sync::LookWant> looks;
    sync.Looks(120 * kMs, looks);
    REQUIRE(looks.size() == 1);
    CHECK_FALSE(looks[0].look);  // ours: our game draws it
    e.look.reset();
    samples = All<proto::ObjectSample>(Tick(sync, 220 * kMs, {e}));
    REQUIRE(samples.size() == 1);
    CHECK_FALSE(samples[0].state.look);

    // A copy: the look of the sample shown now (100 ms late, as its pose), 0 once its samples have none.
    Sync other;
    Tick(other, 0, {Enemy(0x200, 0x11, 2, 50.0f)});
    const proto::ObjectId id = *other.IdOf(0x200);
    looks.clear();
    other.Looks(10 * kMs, looks);
    REQUIRE(looks.size() == 1);
    CHECK_FALSE(looks[0].look);  // no owner
    Own(other, id, 2);
    const auto sample = [&](std::uint64_t t, std::optional<proto::ObjectLook> look) {
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = id;
        s.state.time = {t, 0};
        s.state.position = proto::Vec3{0.0f, 0.0f, 0.0f};
        s.state.look = look;
        other.Receive(s);
    };
    sample(1000 * kMs, proto::ObjectLook{0.8f, 0.6f, {}, 0.0f, 0.0f});
    sample(1050 * kMs, std::nullopt);
    Tick(other, 1060 * kMs, {Enemy(0x200, 0x11, 2, 50.0f)});
    looks.clear();
    other.Looks(1125 * kMs, looks);  // shows 1025: the stunned sample
    REQUIRE(looks.size() == 1);
    CHECK(looks[0].address == 0x200);
    REQUIRE(looks[0].look);
    CHECK(*looks[0].look == proto::ObjectLook{0.8f, 0.6f, {}, 0.0f, 0.0f});
    looks.clear();
    other.Looks(1160 * kMs, looks);  // shows 1060: its stun is over
    REQUIRE(looks.size() == 1);
    REQUIRE(looks[0].look);
    CHECK(*looks[0].look == proto::ObjectLook{});
    looks.clear();
    other.Looks(5000 * kMs, looks);  // long silence: left to itself
    REQUIRE(looks.size() == 1);
    CHECK_FALSE(looks[0].look);
}

TEST_CASE("objects: a copy is placed where the owner's enemy was 100 ms ago") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2, 50.0f)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    std::vector<CoopObjects::PoseWrite> poses;
    sync.Poses(10 * kMs, poses);
    CHECK(poses.empty());  // no owner, nothing received

    Own(sync, id, 2);
    const auto sample = [&](std::uint64_t t, float x, float vx = 0.0f) {
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = id;
        s.state.time = {t, 0};
        s.state.position = proto::Vec3{x, 0.0f, 0.0f};
        s.state.velocity = proto::Vec3{vx, 0.0f, 0.0f};
        s.state.rotation = proto::Quat{0, 0, 0, 1};
        sync.Receive(s);
    };
    sample(1000 * kMs, 0.0f);
    sample(1050 * kMs, 1.0f, 20.0f);
    Tick(sync, 1100 * kMs, {Enemy(0x100, 0x11, 2, 50.0f)});

    poses.clear();
    sync.Poses(1125 * kMs, poses);  // shows 1025: halfway in time, on the curve from 0 m/s to 20 m/s (P3)
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].address == 0x100);
    CHECK(poses[0].position[0] == doctest::Approx(0.375f));
    REQUIRE(poses[0].rotation);
    CHECK((*poses[0].rotation)[0] == doctest::Approx(1.0f));

    poses.clear();
    sync.Poses(1200 * kMs, poses);  // shows 1100: 50 ms past the last, from 20 m/s slowing to rest at 150 ms (P3)
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(1.0f + 20.0f * (0.05f - 0.05f * 0.05f / 0.3f)));
    poses.clear();
    sync.Poses(1900 * kMs, poses);  // rests where the eased run-on ends: half of 150 ms at full speed
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(2.5f));
    CHECK_FALSE(poses[0].velocity);

    // Long silence: the copy is left to itself.
    poses.clear();
    sync.Poses(4000 * kMs, poses);
    CHECK(poses.empty());

    // Ours now: nothing pulls it.
    sample(4000 * kMs, 3.0f);
    Own(sync, id, 1, 1);
    Tick(sync, 4010 * kMs, {Enemy(0x100, 0x11, 2, 50.0f)});
    poses.clear();
    sync.Poses(4100 * kMs, poses);
    CHECK(poses.empty());
}

TEST_CASE("design-sync-smoothness-0152 P6: a kept sample given at the entry places the copy at once, a live one goes on") {
    CoopCopyDelay::Instance().Reset();
    Sync sync;
    Tick(sync, 2000 * kMs, {Enemy(0x100, 0x11, 2, 50.0f)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    const auto sample = [&](std::uint64_t t, float x) {
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = id;
        s.state.time = {t, 0};
        s.state.position = proto::Vec3{x, 0.0f, 0.0f};
        s.state.velocity = proto::Vec3{0.0f, 0.0f, 0.0f};
        sync.Receive(s);
    };
    sample(1100 * kMs, 3.0f);  // 0.9 s old: the owner's still enemy
    Tick(sync, 2010 * kMs, {Enemy(0x100, 0x11, 2, 50.0f)});
    std::vector<CoopObjects::PoseWrite> poses;
    sync.Poses(2015 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(3.0f));
    std::uint64_t counted = 0;
    for (const auto& s : CoopCopyDelay::Instance().TakeStats()) counted += s.samples;
    CHECK(counted == 0);  // its age is no lateness of the owner's link

    sample(2050 * kMs, 3.0f);  // the live one, then an older one that came late: dropped
    sample(1900 * kMs, 9.0f);
    Tick(sync, 2060 * kMs, {Enemy(0x100, 0x11, 2, 50.0f)});
    for (std::uint64_t t = 2065; t <= 2300; t += 15) {
        poses.clear();
        sync.Poses(t * kMs, poses);
        REQUIRE(poses.size() == 1);
        CHECK(poses[0].position[0] == doctest::Approx(3.0f));
    }
    CoopCopyDelay::Instance().Reset();
}

TEST_CASE("objects: gohma-drop-copy: a boss put elsewhere in one walk is not run past her place on the copy") {
    // Queen Gohma's own event puts her 17.6 m off, from the ceiling down, between two walks, and she stands there.
    // Before, the copy ran on with that step as a speed (471 m/s) and rested 35 m further, under the floor, for ~1 s.
    std::uint64_t walk = 37 * kMs;
    SUBCASE("in one short walk") { walk = 37 * kMs; }
    SUBCASE("in one long walk (a hitch: the step is slow enough to be a speed)") { walk = 300 * kMs; }
    CoopCopyDelay::Instance().Reset();
    Sync owner;
    Sync other;
    const auto gohma = [](std::uint64_t address, const proto::Vec3& at) {
        Seen s = Enemy(address, 0x11, 48);
        s.name = "Enemy_DungeonBoss_Gohma";
        s.position = at;
        return s;
    };
    const proto::Vec3 before{18.5f, 60.0f, 67.8f};
    const proto::Vec3 after{6.7f, 47.0f, 67.6f};
    Tick(owner, 0, {gohma(0x100, before)}, 1);
    Tick(other, 0, {gohma(0x200, before)}, 2);
    const proto::ObjectId id = *owner.IdOf(0x100);
    REQUIRE(*other.IdOf(0x200) == id);
    Own(owner, id, 1);
    Own(other, id, 1);

    const std::uint64_t drop = 1000 * kMs + walk;
    std::uint64_t now = 940 * kMs;
    const proto::Vec3 way{after[0] - before[0], after[1] - before[1], after[2] - before[2]};
    const float jump = std::hypot(way[0], way[1], way[2]);
    float past = 0.0f;     // how far past her new place, along the way she was put
    float easing = 0.0f;   // how far from it from 200 ms on: she does not hang where she was
    float settled = 0.0f;  // how far from it once the jump's own easing (coop/presence/blend.hpp) is over
    std::size_t placed = 0;
    std::size_t still_samples = 0;
    while (now < drop + 900 * kMs) {
        // (walks 20 ms apart, but for the one she is put elsewhere in)
        now = now == 1000 * kMs ? drop : now + 20 * kMs;
        for (const auto& s : All<proto::ObjectSample>(Tick(owner, now, {gohma(0x100, now < drop ? before : after)}, 1))) {
            still_samples += s.state.time.server_time_us > drop ? 1 : 0;
            other.Receive(s);
        }
        Tick(other, now, {gohma(0x200, before)}, 2);
        std::vector<CoopObjects::PoseWrite> poses;
        other.Poses(now, poses);
        if (now < drop || poses.empty()) {
            continue;
        }
        ++placed;
        const proto::Vec3& p = poses[0].position;
        const proto::Vec3 off{p[0] - after[0], p[1] - after[1], p[2] - after[2]};
        past = std::max(past, (off[0] * way[0] + off[1] * way[1] + off[2] * way[2]) / jump);
        const float away = std::hypot(off[0], off[1], off[2]);
        if (now >= drop + 200 * kMs) {
            easing = std::max(easing, away);
        }
        if (now >= drop + 500 * kMs) {
            settled = std::max(settled, away);
        }
    }
    CHECK(placed > 0);
    CHECK(past < 0.1f);
    CHECK(easing < 1.0f);
    CHECK(settled < 0.1f);
    CHECK(still_samples <= 1);  // her stop is said once, not at every walk
}

TEST_CASE("design-sync-smoothness-0152 P3: a turning copy with a lost sample is drawn on its curve, no kink or hop") {
    // Late 0: the sample after the lost one is here in time (the curve spans 100 ms). Late 40 ms: it is not, the copy
    // runs on past 1150 for ~33 ms first, slowing (up to ~2 cm behind), then takes that up without a hop.
    std::uint64_t late = 0;
    float most_error = 0.0f;
    SUBCASE("the next sample is in time") {
        late = 0;
        most_error = 0.003f;  // a straight line across the 100 ms is 1.6 cm inside the circle
    }
    SUBCASE("the next sample is late: run on") {
        late = 40 * kMs;
        most_error = 0.03f;
    }
    CoopCopyDelay::Instance().Reset();
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2, 50.0f)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    // Its owner runs a circle (r 2 m, 5 m/s) and samples it 20 times a second; the one at 1200 is lost.
    constexpr float kR = 2.0f, kW = 2.5f;
    const auto angle = [&](std::uint64_t t_us) { return 0.2f + kW * (static_cast<float>(t_us) / 1e6f - 1.0f); };
    std::vector<std::uint64_t> sent;
    for (std::uint64_t t = 1000; t <= 1450; t += 50) {
        if (t != 1200) sent.push_back(t);
    }
    std::size_t next = 0;
    std::vector<CoopObjects::PoseWrite> poses;
    proto::Vec3 before{};
    float step_before = 0.0f, worst_ratio = 1.0f, worst_error = 0.0f;
    int draws = 0;
    for (std::uint64_t now = 1150'000; now <= 1500'000; now += 16'667) {
        while (next < sent.size() && sent[next] * kMs + late <= now) {
            const float a = angle(sent[next] * kMs);
            proto::ObjectSample s;
            s.player_number = 2;
            s.id = id;
            s.state.time = {sent[next] * kMs, 0};
            s.state.position = proto::Vec3{kR * std::cos(a), 0.0f, kR * std::sin(a)};
            s.state.velocity = proto::Vec3{-kR * kW * std::sin(a), 0.0f, kR * kW * std::cos(a)};
            s.state.rotation = proto::Quat{0, 0, 0, 1};
            sync.Receive(s);
            ++next;
        }
        Tick(sync, now, {Enemy(0x100, 0x11, 2, 50.0f)});
        poses.clear();
        sync.Poses(now, poses);
        REQUIRE(poses.size() == 1);
        const proto::Vec3 p = poses[0].position;
        const float a = angle(now - 100 * kMs);  // shown 100 ms late
        worst_error = std::max(worst_error, std::hypot(p[0] - kR * std::cos(a), p[2] - kR * std::sin(a)));
        if (draws > 0) {
            const float step = std::hypot(p[0] - before[0], p[2] - before[2]);
            if (draws > 1 && step_before > 0.0f) {
                const float r = step / step_before;
                worst_ratio = std::max(worst_ratio, std::max(r, 1.0f / r));
            }
            step_before = step;
        }
        before = p;
        ++draws;
    }
    CHECK(worst_ratio < 1.5f);
    CHECK(worst_error < most_error);
    CoopCopyDelay::Instance().Reset();
}

TEST_CASE("design-boss-copies-0152 P1: a copy that rested a second starts its turn and its walk evenly") {
    // Its owner rests (one sample a second), then turns 120 degrees a second and walks 3 m/s: sent each 66 ms.
    for (const std::uint64_t late : {10 * kMs, 20 * kMs, 30 * kMs}) {
        for (std::uint64_t phase = 0; phase < 16'000; phase += 4'000) {
            CAPTURE(late);
            CAPTURE(phase);
            CoopCopyDelay::Instance().Reset();
            Sync sync;
            Tick(sync, 0, {Enemy(0x100, 0x11, 2, 0.0f)});
            const proto::ObjectId id = *sync.IdOf(0x100);
            Own(sync, id, 2);
            constexpr std::uint64_t kStart = 1950'000;
            const auto since = [](std::uint64_t t) {
                return t > kStart ? static_cast<float>(t - kStart) / 1e6f : 0.0f;
            };
            std::vector<std::uint64_t> sent{1000'000};
            for (std::uint64_t t = kStart + 33'333; t < 2600'000; t += 66'667) sent.push_back(t);
            std::size_t next = 0;
            float yaw_before = 0.0f, x_before = 0.0f, most_turn = 0.0f, most_step = 0.0f, least_turn = 1e9f;
            bool first = true;
            for (std::uint64_t now = 1100'000 + phase; now < 2500'000; now += 16'667) {
                while (next < sent.size() && sent[next] + late <= now) {
                    const float s = since(sent[next]);
                    proto::ObjectSample m;
                    m.player_number = 2;
                    m.id = id;
                    m.state.time = {sent[next], 0};
                    m.state.position = proto::Vec3{3.0f * s, 0.0f, 0.0f};
                    m.state.velocity = proto::Vec3{s > 0.0f ? 3.0f : 0.0f, 0.0f, 0.0f};
                    const float half = 120.0f * s / 57.29578f / 2.0f;
                    m.state.rotation = proto::Quat{0.0f, std::sin(half), 0.0f, std::cos(half)};
                    sync.Receive(m);
                    ++next;
                }
                Tick(sync, now, {Enemy(0x100, 0x11, 2, 0.0f)});
                std::vector<CoopObjects::PoseWrite> poses;
                sync.Poses(now, poses);
                REQUIRE(poses.size() == 1);
                REQUIRE(poses[0].rotation);
                const float yaw = std::fabs(CoopObjects::YawDegrees(*poses[0].rotation));
                const float x = poses[0].position[0];
                if (!first) {
                    most_turn = std::max(most_turn, yaw - yaw_before);
                    most_step = std::max(most_step, x - x_before);
                    if (now > kStart + 200'000) least_turn = std::min(least_turn, yaw - yaw_before);
                }
                first = false;
                yaw_before = yaw;
                x_before = x;
            }
            CHECK(most_turn <= 2.5f);     // even: 2 degrees a draw
            CHECK(least_turn >= 1.5f);    // and no standing frame once it turns
            CHECK(most_step <= 0.075f);   // even: 5 cm a draw
        }
    }
    CoopCopyDelay::Instance().Reset();
}

TEST_CASE("design-boss-copies-0152 P1: a copy turning on the spot turns on evenly through lost samples") {
    // 120 degrees a second, no speed, sent each 66 ms: two in a row lost (a 200 ms gap) is no rest.
    CoopCopyDelay::Instance().Reset();
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2, 0.0f)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    std::uint64_t next = 1000'000;
    float before = 0.0f, most = 0.0f;
    bool first = true;
    for (std::uint64_t now = 1010'000; now < 2000'000; now += 16'667) {
        for (; next + 10'000 <= now; next += 66'667) {
            if (next > 1450'000 && next < 1550'000) continue;  // lost
            const float half = 120.0f * static_cast<float>(next - 1000'000) / 1e6f / 57.29578f / 2.0f;
            proto::ObjectSample m;
            m.player_number = 2;
            m.id = id;
            m.state.time = {next, 0};
            m.state.position = proto::Vec3{0.0f, 0.0f, 0.0f};
            m.state.velocity = proto::Vec3{0.0f, 0.0f, 0.0f};
            m.state.rotation = proto::Quat{0.0f, std::sin(half), 0.0f, std::cos(half)};
            sync.Receive(m);
        }
        Tick(sync, now, {Enemy(0x100, 0x11, 2, 0.0f)});
        std::vector<CoopObjects::PoseWrite> poses;
        sync.Poses(now, poses);
        REQUIRE(poses.size() == 1);
        REQUIRE(poses[0].rotation);
        const float yaw = std::fabs(CoopObjects::YawDegrees(*poses[0].rotation));
        if (!first) most = std::max(most, yaw - before);
        first = false;
        before = yaw;
    }
    CHECK(most <= 5.5f);  // even: 2 degrees a draw (held as a rest: 8)
    CoopCopyDelay::Instance().Reset();
}

TEST_CASE("design-boss-copies-0152 P1: a resting boss another player may see is sampled as a moving one") {
    const auto count = [](Seen s, const std::string& other_scene) {
        Sync sync;
        Tick(sync, 0, {s});
        Own(sync, *sync.IdOf(s.address), 1);
        std::size_t n = 0;
        for (std::uint64_t t = 1000 * kMs; t < 3000 * kMs; t += 10 * kMs) {
            if (!other_scene.empty()) {
                proto::PlayerSample p;
                p.player_number = 2;
                p.time = {t, static_cast<std::uint32_t>(t / kMs)};
                p.scene = other_scene;
                p.position = proto::Vec3{0.0f, 0.0f, 0.0f};
                sync.Receive(p);
            }
            const auto sent = All<proto::ObjectSample>(Tick(sync, t, {s}));
            n += t >= 2000 * kMs ? sent.size() : 0;
        }
        return n;  // in one second
    };
    const Seen boss = Enemy(0x100, 0x11, 2, 0.0f, "Enemy_DungeonBoss_Gohma");
    CHECK(count(boss, kScene) == 20);
    CHECK(count(boss, "") == 1);                // nobody to see it
    CHECK(count(boss, "Another_Place") == 1);
    Seen asleep = boss;
    asleep.asleep = true;
    CHECK(count(asleep, kScene) == 1);
    CHECK(count(Enemy(0x100, 0x11, 2, 0.0f), kScene) == 1);  // a plain enemy: its copies hold it (Poses)
}

TEST_CASE("design-boss-copies-0152 P1: the same move played again is sent at once") {
    Sync sync;
    Seen s = Enemy(0x100, 0x11, 2, 0.0f, "Enemy_DungeonBoss_Gohma");
    s.animation = proto::Animation{"Attack", 3.0f, 1.0f};
    s.anim_plays = {4};
    Tick(sync, 0, {s});
    Own(sync, *sync.IdOf(0x100), 1);
    REQUIRE(All<proto::ObjectSample>(Tick(sync, 100 * kMs, {s})).size() == 1);
    CHECK(All<proto::ObjectSample>(Tick(sync, 150 * kMs, {s})).empty());
    s.anim_plays = {5};
    const auto sent = All<proto::ObjectSample>(Tick(sync, 200 * kMs, {s}));
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].state.anim_plays == std::vector<std::uint8_t>{5});
    CHECK(All<proto::ObjectSample>(Tick(sync, 250 * kMs, {s})).empty());
}

TEST_CASE("design-sync-smoothness-0152 P0: the first sample count is of copies only, never of an enemy that was ours") {
    CoopCopyDelay::Instance().Reset();
    const auto sample = [](Sync& sync, const proto::ObjectId& id, std::uint16_t epoch, std::uint64_t t_us) {
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = id;
        s.epoch = epoch;
        s.state.time = {t_us, 0};
        s.state.position = proto::Vec3{0.0f, 0.0f, 0.0f};
        sync.Receive(s);
    };
    CoopSmoothStats::Instance().Forget();
    {
        Sync sync;  // player 2's from the start: its first sample comes 400 ms after we saw it
        Tick(sync, 1000'000, {Enemy(0x100, 0x11, 2)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        sample(sync, id, 0, 1350'000);
        Tick(sync, 1400'000, {Enemy(0x100, 0x11, 2)});
        const auto c = CoopSmoothStats::Instance().Take();
        CHECK(c.firsts == 1);
        CHECK(c.first_max_us == 400'000);
    }
    {
        Sync sync;  // ours for 3 s, then handed to player 2: that is no wait at the room's entry
        Tick(sync, 1000'000, {Enemy(0x100, 0x11, 2)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 1);
        Tick(sync, 1100'000, {Enemy(0x100, 0x11, 2)});
        Own(sync, id, 2, 1);
        Tick(sync, 4000'000, {Enemy(0x100, 0x11, 2)});
        sample(sync, id, 1, 4050'000);
        Tick(sync, 4100'000, {Enemy(0x100, 0x11, 2)});
        const auto c = CoopSmoothStats::Instance().Take();
        CHECK(c.firsts == 0);
        CHECK(c.firsts_late == 0);
    }
    CoopCopyDelay::Instance().Reset();
}

TEST_CASE("design-sync-all-0152 S0: the wait for a first sample is counted by cause, one its owner's news cleared too") {
    using CoopSmoothStats::First;
    const auto run = [](const std::string& name, bool sample_first, std::uint64_t made_us, bool entry_state = true) {
        CoopCopyDelay::Instance().Reset();
        CoopSmoothStats::Instance().Forget();
        Sync sync;
        sync.entry_state = entry_state;
        const auto walk = [&](std::uint64_t t) { Tick(sync, t, {Enemy(0x100, 0x11, 2, 0.0f, name)}); };
        const auto sample = [&](std::uint64_t t_us) {
            proto::ObjectSample s;
            s.player_number = 2;
            s.id = *sync.IdOf(0x100);
            s.state.time = {t_us, 0};
            s.state.position = proto::Vec3{0.0f, 0.0f, 0.0f};
            sync.Receive(s);
        };
        walk(1000'000);
        if (sample_first) {
            sample(990'000);
            walk(1050'000);
        }
        Own(sync, *sync.IdOf(0x100), 2);
        walk(1100'000);
        sample(made_us);
        walk(1700'000);
        sample(made_us + 1000'000);
        walk(2700'000);
        CoopCopyDelay::Instance().Reset();
        return CoopSmoothStats::Instance().Take();
    };
    const auto only = [](const CoopSmoothStats::Counts& c, First why) {
        CHECK(c.firsts == 1);
        CHECK(c.first_max_us == 700'000);
        for (std::size_t i = 0; i < CoopSmoothStats::kFirstCauses; ++i) {
            CHECK(c.first_by[i].n == (i == static_cast<std::size_t>(why) ? 1u : 0u));
        }
        CHECK(c.first_by[static_cast<std::size_t>(why)].max_us == 700'000);
    };
    only(run("Enemy_Stalchild", false, 1650'000), First::not_sampled);
    only(run("Enemy_Stalchild", false, 900'000), First::other);
    only(run("Enemy_Stalchild", true, 1650'000, false), First::cleared);  // (not counted at all before S0)
    // S5: that sample is kept, so the wait is over with the news (0.1 s after it was seen, was 0.7 s).
    const auto kept = run("Enemy_Stalchild", true, 1650'000);
    CHECK(kept.firsts == 1);
    CHECK(kept.first_max_us == 100'000);
    CHECK(kept.first_by[static_cast<std::size_t>(First::cleared)].n == 0);
    only(run("Enemy_DungeonBoss_Gohma", false, 1650'000), First::boss);
}

TEST_CASE("design-sync-smoothness-0152 P3: an enemy whose new owner's copy is 1 m back does not hop") {
    CoopCopyDelay::Instance().Reset();
    Sync sync;
    proto::Vec3 shown{0.0f, 0.0f, 0.0f};
    const auto walk = [&](std::uint64_t t) { Tick(sync, t, {Enemy(0x100, 0x11, 2, shown[0])}); };
    walk(0);
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    // It walks +x at 2 m/s. Player 2's samples say where it is; player 3's game drew it 1 m back. Samples come 60 ms
    // after they are made: the first of player 3's is only 40 ms after our stand-in (row 392), 1 m away.
    constexpr std::uint64_t kLate = 60'000;
    const auto sample = [&](std::uint8_t player, std::uint16_t epoch, std::uint64_t t_us, float x) {
        proto::ObjectSample s;
        s.player_number = player;
        s.id = id;
        s.epoch = epoch;
        s.state.time = {t_us, 0};
        s.state.position = proto::Vec3{x, 0.0f, 0.0f};
        s.state.velocity = proto::Vec3{2.0f, 0.0f, 0.0f};
        s.state.rotation = proto::Quat{0, 0, 0, 1};
        sync.Receive(s);
    };
    std::vector<CoopObjects::PoseWrite> poses;
    float worst_excess = 0.0f;
    int draws = 0;
    std::uint64_t sampled = 0;
    for (std::uint64_t now = 1000'000; now <= 2500'000; now += 16'667) {
        const bool handed = now >= 1600'000;
        if (handed && sampled < 1600'000) {
            Own(sync, id, 3, 1);
        }
        if (now >= sampled + 50'000) {
            sampled = now;
            const float x = 2.0f * static_cast<float>(now - kLate) / 1e6f;
            if (handed) {
                sample(3, 1, now - kLate, x - 1.0f);
            } else {
                sample(2, 0, now - kLate, x);
            }
        }
        walk(now);
        poses.clear();
        sync.Poses(now, poses);
        REQUIRE(poses.size() == 1);
        if (draws > 0) {
            const float step = std::fabs(poses[0].position[0] - shown[0]);
            worst_excess = std::max(worst_excess, step - 2.0f * 0.016667f);
        }
        shown = poses[0].position;
        ++draws;
    }
    CHECK(worst_excess < 0.15f);
    CoopCopyDelay::Instance().Reset();
}

TEST_CASE("design-sync-smoothness-0152 P3: a running copy whose samples stop for 250 ms does not stop and then jump") {
    CoopCopyDelay::Instance().Reset();
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2, 50.0f)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    // 5 m/s along x; the samples of 1200 to 1350 are lost, each other one comes 40 ms late.
    std::uint64_t next = 1000;
    std::vector<CoopObjects::PoseWrite> poses;
    float before = 0.0f, largest = 0.0f, last_error = 0.0f;
    bool first = true;
    for (std::uint64_t now = 1150'000; now <= 2000'000; now += 16'667) {
        for (; (next + 40) * kMs <= now; next += 50) {
            if (next >= 1200 && next <= 1350) continue;
            proto::ObjectSample s;
            s.player_number = 2;
            s.id = id;
            s.state.time = {next * kMs, 0};
            s.state.position = proto::Vec3{5.0f * static_cast<float>(next) / 1e3f, 0.0f, 0.0f};
            s.state.velocity = proto::Vec3{5.0f, 0.0f, 0.0f};
            sync.Receive(s);
        }
        Tick(sync, now, {Enemy(0x100, 0x11, 2, 50.0f)});
        poses.clear();
        sync.Poses(now, poses);
        REQUIRE(poses.size() == 1);
        const float x = poses[0].position[0];
        if (!first) largest = std::max(largest, std::fabs(x - before));
        first = false;
        before = x;
        last_error = std::fabs(x - 5.0f * static_cast<float>(now - 100 * kMs) / 1e6f);
    }
    CHECK(largest < 2.5f * 5.0f * 0.016667f);  // (a full-speed run-on, a dead stop and a snap: over 3 x a frame's way)
    CHECK(last_error < 0.02f);                 // and it is back in its place
    CoopCopyDelay::Instance().Reset();
}

TEST_CASE("design-sync-smoothness-0152 P3: a look at the places between two draws leaves the drawn blend alone") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2, 50.0f)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    const auto sample = [&](std::uint64_t t, float x) {
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = id;
        s.state.time = {t, 0};
        s.state.position = proto::Vec3{x, 0.0f, 0.0f};
        s.state.velocity = proto::Vec3{};
        sync.Receive(s);
    };
    std::vector<CoopObjects::PoseWrite> poses;
    const auto place = [&](std::uint64_t now, bool draws) {
        poses.clear();
        sync.Poses(now, poses, draws);
        REQUIRE(poses.size() == 1);
        return poses[0].position[0];
    };
    sample(1000 * kMs, 0.0f);
    Tick(sync, 1200 * kMs, {Enemy(0x100, 0x11, 2, 50.0f)});
    CHECK(place(1200 * kMs, true) == doctest::Approx(0.0f));
    sample(1050 * kMs, 1.0f);  // late: the target is 1 m on at the next draw
    Tick(sync, 1210 * kMs, {Enemy(0x100, 0x11, 2, 50.0f)});
    CHECK(place(1210 * kMs, true) == doctest::Approx(0.0f).epsilon(0.001));
    // The walk looks with an older and a newer clock: neither moves nor resets what is drawn.
    place(1205 * kMs, false);
    place(1260 * kMs, false);
    CHECK(place(1270 * kMs, true) == doctest::Approx(0.5f).epsilon(0.001));
}

TEST_CASE("build-sync-enemies-0144 P3: a copy whose owner stopped sending counts as starved only while it is run on") {
    CoopCopyDelay::Instance().Reset();
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2, 50.0f)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    const auto sample = [&](std::uint64_t t, float x, float vx) {
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = id;
        s.state.time = {t, 0};
        s.state.position = proto::Vec3{x, 0.0f, 0.0f};
        s.state.velocity = proto::Vec3{vx, 0.0f, 0.0f};
        s.state.rotation = proto::Quat{0, 0, 0, 1};
        sync.Receive(s);
    };
    sample(1000 * kMs, 0.0f, 20.0f);
    sample(1050 * kMs, 1.0f, 20.0f);  // then nothing more: asleep in its owner's game
    Tick(sync, 1100 * kMs, {Enemy(0x100, 0x11, 2, 50.0f)});
    std::vector<CoopObjects::PoseWrite> poses;
    for (const std::uint64_t at : {1120, 1200, 1290, 1500, 2000, 3000}) {
        sync.Poses(at * kMs, poses);  // shows at - 100 ms: 1020 (fed), 1100, 1190 (run on), then 1400.. (stands)
    }
    CHECK(poses.size() == 6);
    const auto stats = CoopCopyDelay::Instance().TakeStats();
    REQUIRE(stats.size() == 1);
    CHECK(stats[0].owner == 2);
    CHECK(stats[0].shows == 3);
    CHECK(stats[0].starved == 2);
    CoopCopyDelay::Instance().Reset();
}

TEST_CASE("objects: a copy that changes hands stays where it stands until the new owner's samples move it (row 392)") {
    Sync sync;
    const auto walk = [&](std::uint64_t t, float x) { Tick(sync, t, {Enemy(0x100, 0x11, 2, x)}); };
    walk(0, 0.0f);
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    const auto sample = [&](std::uint8_t player, std::uint16_t epoch, std::uint64_t t, float x, float vx) {
        proto::ObjectSample s;
        s.player_number = player;
        s.id = id;
        s.epoch = epoch;
        s.state.time = {t, 0};
        s.state.position = proto::Vec3{x, 0.0f, 0.0f};
        s.state.velocity = proto::Vec3{vx, 0.0f, 0.0f};
        s.state.rotation = proto::Quat{0, 0, 0, 1};
        sync.Receive(s);
    };
    sample(2, 0, 1000 * kMs, 0.0f, 2.0f);
    sample(2, 0, 1100 * kMs, 0.2f, 2.0f);
    // Our game drew it at 0.3 (the walk reads it there), then player 3 takes it over.
    walk(1200 * kMs, 0.3f);
    Own(sync, id, 3, 1);
    walk(1210 * kMs, 0.3f);  // (messages are taken in the walk)
    std::vector<CoopObjects::PoseWrite> poses;
    sync.Poses(1210 * kMs, poses);
    // Still placed (not left to its own AI with nothing to place it) and where it stands: no jump back to the
    // old owner's 0.2, none to wherever its own AI would walk it before the new owner's first sample.
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(0.3f));
    // The old owner's late sample (epoch 0) is not blended in.
    sample(2, 0, 1205 * kMs, 5.0f, 2.0f);
    walk(1240 * kMs, 0.3f);
    poses.clear();
    sync.Poses(1250 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(0.3f));
    // The new owner's first sample: the copy moves on from where it stood, in steps, not in one jump.
    sample(3, 1, 1230 * kMs, 0.5f, 2.0f);
    walk(1255 * kMs, 0.3f);
    poses.clear();
    sync.Poses(1260 * kMs, poses);  // shows 1160: between the seed (1110) and the first sample (1230)
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] > 0.3f);
    CHECK(poses[0].position[0] < 0.5f);
    REQUIRE(poses[0].velocity);
    // To ourselves: nothing is kept to pull it.
    Own(sync, id, 1, 2);
    walk(1290 * kMs, 0.38f);
    poses.clear();
    sync.Poses(1300 * kMs, poses);
    CHECK(poses.empty());
}

TEST_CASE("objects: a hand-over's stand-in gives way to the new owner's samples made before it (row 392)") {
    Sync sync;
    const auto walk = [&](std::uint64_t t, float x) { Tick(sync, t, {Enemy(0x100, 0x11, 2, x)}); };
    walk(0, 0.0f);
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    const auto sample = [&](std::uint8_t player, std::uint16_t epoch, std::uint64_t t, float x) {
        proto::ObjectSample s;
        s.player_number = player;
        s.id = id;
        s.epoch = epoch;
        s.state.time = {t, 0};
        s.state.position = proto::Vec3{x, 0.0f, 0.0f};
        s.state.rotation = proto::Quat{0, 0, 0, 1};
        sync.Receive(s);
    };
    sample(2, 0, 1000 * kMs, 0.0f);
    walk(1050 * kMs, 0.3f);
    // Player 3's owner news comes in the same walk as its first samples, which it made before the moment our
    // stand-in is stamped at (1300 - 100 ms): they are not dropped as older than it; the owner's place wins.
    Own(sync, id, 3, 1);
    sample(3, 1, 1150 * kMs, 4.0f);
    sample(3, 1, 1250 * kMs, 5.0f);
    walk(1300 * kMs, 0.3f);
    std::vector<CoopObjects::PoseWrite> poses;
    sync.Poses(1300 * kMs, poses);  // shows 1200: between player 3's two samples
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(4.5f));
}

namespace {
// design-sync-all-0152 S5: a copy at x = 50 in our game (player 1); the samples and owner news of players 2 and 3.
struct EntryCopy {
    Sync sync;
    Seen seen;
    proto::ObjectId id;
    explicit EntryCopy(const std::string& name, bool on = true) : seen(Enemy(0x100, 0x11, 12, 50.0f, name)) {
        sync.entry_state = on;
        seen.animation = proto::Animation{"Wait", 0.0f, 1.0f};
        Walk(1900);
        id = *sync.IdOf(0x100);
    }
    void Walk(std::uint64_t ms) { Tick(sync, ms * kMs, {seen}); }
    proto::ObjectState State(std::uint64_t ms, float x, const std::string& animation = "Walk") const {
        proto::ObjectState s;
        s.time = {ms * kMs, 0};
        s.position = proto::Vec3{x, 0.0f, 0.0f};
        s.rotation = proto::Quat{0, 0, 0, 1};
        s.velocity = proto::Vec3{0.0f, 0.0f, 0.0f};
        s.animation = proto::Animation{animation, static_cast<float>(ms % 1000) * 0.03f, 1.0f};
        return s;
    }
    void Sample(std::uint8_t player, std::uint16_t epoch, const proto::ObjectState& state) {
        sync.Receive(proto::ObjectSample{player, id, epoch, state});
    }
    void News(std::uint8_t player, std::uint16_t epoch, std::optional<proto::ObjectState> state = std::nullopt) {
        sync.Receive(proto::ObjectOwner{id, player, epoch, 0, std::move(state)});
    }
    std::optional<float> At(std::uint64_t ms) {
        std::vector<CoopObjects::PoseWrite> poses;
        sync.Poses(ms * kMs, poses);
        return poses.empty() ? std::nullopt : std::optional(poses[0].position[0]);
    }
    std::vector<CoopObjects::PlayWish> Plays(std::uint64_t ms) const {
        std::vector<CoopObjects::PlayWish> out;
        sync.Plays(ms * kMs, out);
        return out;
    }
};
const std::vector<std::string> kEntryKinds{"Enemy_Stalchild", "Npc_Kakariko_Man", "Animal_Cucco",
                                           "Enemy_DungeonBoss_Gohma"};
} // namespace

TEST_CASE("objects: the state in an owner's news places the copy at once (sync-all S5)") {
    for (const std::string& name : kEntryKinds) {
        CAPTURE(name);
        EntryCopy c(name);
        c.News(2, 0, c.State(1100, 3.0f));  // the owner's still one: 0.9 s old
        c.Walk(2000);
        REQUIRE(c.At(2005));
        CHECK(*c.At(2005) == doctest::Approx(3.0f));
        REQUIRE_FALSE(c.Plays(2005).empty());
        CHECK(c.Plays(2005)[0].name == "Walk");
        // The same owner told again (the 10 s refresh, with none): nothing is cleared. One with an older state: late.
        c.News(2, 0);
        c.Walk(2033);
        CHECK(*c.At(2040) == doctest::Approx(3.0f));
        c.News(2, 0, c.State(1050, 9.0f));
        c.Walk(2066);
        CHECK(*c.At(2070) == doctest::Approx(3.0f));
    }
}

TEST_CASE("objects: an owner's sample that came before the news of that owner is kept (sync-all S5)") {
    for (const std::string& name : kEntryKinds) {
        for (const bool on : {true, false}) {
            for (const bool same_walk : {true, false}) {
                CAPTURE(name);
                CAPTURE(on);
                CAPTURE(same_walk);
                EntryCopy c(name, on);
                c.Sample(2, 0, c.State(1950, 3.0f));
                if (!same_walk) {
                    c.Walk(1980);
                }
                c.News(2, 0);
                c.Walk(2000);
                CHECK(c.At(2005).has_value() == on);  // (=0: lost, its own AI until the next one, up to a second)
                if (on) {
                    CHECK(*c.At(2005) == doctest::Approx(3.0f));
                }
            }
        }
    }
}

TEST_CASE("objects: of a sample before the owner's news and the state in it the newer one counts (sync-all S5)") {
    for (const bool sample_newer : {true, false}) {
        CAPTURE(sample_newer);
        EntryCopy c("Enemy_Stalchild");
        c.Sample(2, 0, c.State(sample_newer ? 1950 : 1850, 3.0f));
        c.News(2, 0, c.State(1900, 7.0f));
        c.Walk(2200);
        CHECK(*c.At(2205) == doctest::Approx(sample_newer ? 3.0f : 7.0f));
    }
    // Another player's, or one of another ownership: not the news' owner's.
    for (const bool other_player : {true, false}) {
        CAPTURE(other_player);
        EntryCopy c("Enemy_Stalchild");
        c.Sample(other_player ? 3 : 2, 0, c.State(1950, 3.0f));
        c.News(2, other_player ? 0 : 1);
        c.Walk(2000);
        CHECK_FALSE(c.At(2005));
    }
    // Ours: no state pulls it.
    EntryCopy c("Enemy_Stalchild");
    c.News(1, 0, c.State(1900, 7.0f));
    c.Walk(2000);
    CHECK_FALSE(c.At(2005));
    CHECK(c.Plays(2005).empty());
}

TEST_CASE("objects: a sample whose owner's news never came is not taken with a much later one (sync-all S5)") {
    // It goes before the news of its owner comes; the next one there, its life full, must not get the old one's.
    for (const bool late : {false, true}) {
        CAPTURE(late);
        EntryCopy c("Enemy_Stalchild");
        proto::ObjectState s = c.State(1950, 3.0f);
        s.life = proto::ObjectLife{3, 12};
        c.Sample(2, 0, s);
        c.Walk(2000);
        Tick(c.sync, 2030 * kMs, {});
        const Seen next = Enemy(0x200, 0x11, 12, 50.0f);
        const std::uint64_t t = late ? 9000 : 2060;
        Tick(c.sync, t * kMs, {next});
        REQUIRE(c.sync.IdOf(0x200) == c.id);
        c.News(2, 0);
        CHECK(Tick(c.sync, (t + 30) * kMs, {next}).writes.empty() == late);
    }
}

TEST_CASE("objects: a boss's sample before the news with the same sample's place keeps its verbs (sync-all S5)") {
    EntryCopy c("Enemy_DungeonBoss_Gohma");
    proto::ObjectState s = c.State(1900, 3.0f);
    s.bsa = proto::BossBsa{2, 7, std::nullopt, {}};
    c.Sample(2, 0, s);
    c.News(2, 0, c.State(1900, 3.0f));  // (as the server sends a boss's: no verbs)
    c.Walk(2200);
    CHECK(c.sync.BossVerbsIn(2205 * kMs).size() == 1);
}

TEST_CASE("objects: a copy that changes hands plays its old owner's animation on until the new owner's (sync-all S5)") {
    for (const std::string& name : kEntryKinds) {
        for (const bool on : {true, false}) {
            CAPTURE(name);
            CAPTURE(on);
            EntryCopy c(name, on);
            c.News(2, 0);
            for (std::uint64_t t = 2000; t <= 2300; t += 50) {
                c.Sample(2, 0, c.State(t, 3.0f));
                c.Walk(t + 10);
            }
            REQUIRE_FALSE(c.Plays(2315).empty());
            const CoopObjects::PlayWish was = c.Plays(2315)[0];
            c.News(3, 1);
            c.Walk(2320);
            for (std::uint64_t t = 2320; t < 2500; t += 16) {
                CAPTURE(t);
                const auto plays = c.Plays(t);
                REQUIRE(plays.empty() == !on);  // (=0: no wish, the copy's own AI plays what it likes)
                if (on) {
                    CHECK(plays[0].name == "Walk");
                    CHECK(plays[0].gate == was.gate);
                    // Run on evenly, 30 frames a second, by the same sample: nothing to play or frame anew.
                    CHECK(plays[0].frame - was.frame == doctest::Approx(static_cast<float>(t - 2315) * 0.03f).epsilon(0.02));
                    if (!plays[0].boss) {
                        CHECK(plays[0].sample == was.sample);
                    }
                }
            }
            // Changed hands again before a sample came: still the same one.
            c.News(2, 2);
            c.Walk(2500);
            CHECK(c.Plays(2505).empty() == !on);
            c.Sample(2, 2, c.State(2490, 3.0f, "Attack"));
            c.Walk(2510);
            REQUIRE_FALSE(c.Plays(2515).empty());
            CHECK(c.Plays(2515)[0].name == "Attack");
            // Ours, then nobody's: no wish.
            c.News(1, 3);
            c.Walk(2540);
            CHECK(c.Plays(2545).empty());
            c.News(0, 4);
            c.Walk(2570);
            CHECK(c.Plays(2575).empty());
        }
    }
}

TEST_CASE("objects: an old owner's play ends when no new owner's sample comes (sync-all S5)") {
    EntryCopy c("Enemy_Stalchild");
    c.News(2, 0);
    c.Sample(2, 0, c.State(2000, 3.0f));
    c.Walk(2010);
    c.News(3, 1);
    c.Walk(2020);
    CHECK_FALSE(c.Plays(3000).empty());
    CHECK(c.Plays(5000).empty());  // as any copy with no sample for 2.5 s: its own AI
}

TEST_CASE("objects: with hurt on, a copy loses life through the game and it is no hit of ours") {
    Sync sync;
    sync.SetHurt(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 4)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    proto::ObjectSample s;
    s.player_number = 2;
    s.id = id;
    s.state.life = proto::ObjectLife{3, 4};
    sync.Receive(s);
    auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 4)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].hurt == 1);
    CHECK(step.writes[0].life == 3);
    // The same sample again asks for nothing more.
    sync.Receive(s);
    CHECK(Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 4)}).writes.empty());
    // The game takes it: no DAMAGE goes back.
    Tick(sync, 40 * kMs, {Enemy(0x100, 0x11, 3)});
    CHECK(All<proto::Damage>(Tick(sync, 300 * kMs, {Enemy(0x100, 0x11, 3)})).empty());
    CHECK(sync.HurtsTaken() == 1);
    // Our own hit after that still goes.
    Tick(sync, 600 * kMs, {Enemy(0x100, 0x11, 2)});
    CHECK(All<proto::Damage>(Tick(sync, 800 * kMs, {Enemy(0x100, 0x11, 2)})).size() == 1);
}

// Hookshot, patch 0007: this game's hits on a copy come from the game's own
// Life step (Sync::GameHit), not from the life read falling.
namespace {
std::int32_t DamageSent(const Step& step) {
    std::int32_t sum = 0;
    for (const auto& d : All<proto::Damage>(step)) {
        sum += d.amount;
    }
    return sum;
}
} // namespace

TEST_CASE("objects: life events: the Life step's hit on a copy goes to the owner, whichever comes first") {
    Sync sync;
    sync.SetLifeEvents(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 6)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2, 1);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 6)});

    // The hit and its fall in the same walk.
    sync.GameHit(0x100, 1);
    CHECK(DamageSent(Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 5)})) == 0);
    CHECK(DamageSent(Tick(sync, 130 * kMs, {Enemy(0x100, 0x11, 5)})) == 1);
    // The hit one walk before the life read shows it: counted once.
    sync.GameHit(0x100, 2);
    std::int32_t sent = DamageSent(Tick(sync, 200 * kMs, {Enemy(0x100, 0x11, 5)}));
    sent += DamageSent(Tick(sync, 220 * kMs, {Enemy(0x100, 0x11, 3)}));
    sent += DamageSent(Tick(sync, 400 * kMs, {Enemy(0x100, 0x11, 3)}));
    CHECK(sent == 2);
    // The fall read first, its hit drained one walk later: counted once, at the hit.
    sent = DamageSent(Tick(sync, 500 * kMs, {Enemy(0x100, 0x11, 2)}));
    sync.GameHit(0x100, 1);
    sent += DamageSent(Tick(sync, 520 * kMs, {Enemy(0x100, 0x11, 2)}));
    sent += DamageSent(Tick(sync, 700 * kMs, {Enemy(0x100, 0x11, 2)}));
    sent += DamageSent(Tick(sync, 1200 * kMs, {Enemy(0x100, 0x11, 2)}));
    CHECK(sent == 1);
    CHECK(sync.LooseDrops() == 0);
    // A hit for more than it has left: only what it had goes.
    sync.GameHit(0x100, 9);
    sent = DamageSent(Tick(sync, 1300 * kMs, {Enemy(0x100, 0x11, 0)}));
    sent += DamageSent(Tick(sync, 1500 * kMs, {Enemy(0x100, 0x11, 0)}));
    CHECK(sent == 2);
}

TEST_CASE("objects: an actor the game itself deleted is gone at the first walk without it") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2), Enemy(0x200, 0x22, 2, 5.0f)});
    REQUIRE(sync.IdOf(0x100));
    REQUIRE(sync.IdOf(0x200));
    sync.GameDeleted(0x100, 10 * kMs);  // (the game's delete request, patch 0007)
    sync.GameDeleted(0x999, 10 * kMs);  // (an actor we do not share: nothing)
    Tick(sync, 40 * kMs, {});
    CHECK_FALSE(sync.IdOf(0x100));
    CHECK(sync.IdOf(0x200));  // off the list for one walk only: lifted, or changing hands
    Tick(sync, 80 * kMs, {});
    CHECK_FALSE(sync.IdOf(0x200));
    // Long after the request the address is another actor's: two walks again.
    Tick(sync, 100 * kMs, {Enemy(0x300, 0x33, 2)});
    sync.GameDeleted(0x300, 100 * kMs);
    Tick(sync, 20'000 * kMs, {Enemy(0x300, 0x33, 2)});
    Tick(sync, 20'040 * kMs, {});
    CHECK(sync.IdOf(0x300));
}

namespace {
bool Listed(const Step& step, const proto::ObjectId& id) {
    for (const auto& p : All<proto::ObjectPresent>(step)) {
        for (const auto& o : p.objects) {
            if (o.id == id) {
                return true;
            }
        }
    }
    return false;
}
} // namespace

// churn-b: the game takes live actors off its list for a moment (adult
// Kakariko's townspeople and cuccos, hundreds of times in 4 minutes); with
// the game's delete requests known (Hookshot) such an actor is away, not
// gone, so the server never hands it to another game for it.
TEST_CASE("objects: delete events: an actor off the walk with no delete request keeps its id listed and its owner") {
    const std::string npc = "Npc_Hylia_019_Shop_Child";
    Sync sync;
    sync.SetDeleteEvents(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 100, 0.0f, npc), Enemy(0x200, 0x22, 2, 5.0f)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 100, 0.0f, npc), Enemy(0x200, 0x22, 2, 5.0f)});
    REQUIRE(sync.OwnerAt(0x100) == 1);

    // Off the list for several walks: away, still listed (a new enemy is the
    // change, so a presence goes out), its owner kept.
    Tick(sync, 40 * kMs, {Enemy(0x200, 0x22, 2, 5.0f)});
    const Step off = Tick(sync, 80 * kMs, {Enemy(0x200, 0x22, 2, 5.0f), Enemy(0x300, 0x33, 2, 9.0f)});
    CHECK(sync.AwayCount() == 1);
    CHECK(Listed(off, id));
    for (const auto& n : sync.TakeNotes()) {
        CHECK(n.find("Npc_Hylia_019_Shop_Child") == std::string::npos);  // no "gone ... left" line
    }
    // Back on the list: the same id, the same owner, nothing asked again.
    Tick(sync, 500 * kMs, {Enemy(0x100, 0x11, 100, 0.0f, npc)});
    CHECK(sync.AwayCount() == 0);
    CHECK(*sync.IdOf(0x100) == id);
    CHECK(sync.OwnerAt(0x100) == 1);

    // Off for longer than kAwayKeepUs: gone (left), no longer listed.
    Tick(sync, 600 * kMs, {});
    Tick(sync, 700 * kMs, {});
    CHECK(sync.AwayCount() == 1);
    const Step later = Tick(sync, 700 * kMs + Sync::kAwayKeepUs, {});
    CHECK(sync.AwayCount() == 0);
    CHECK_FALSE(Listed(later, id));
}

TEST_CASE("objects: delete events: a deleted, dead or unowned actor is gone, not away") {
    Sync sync;
    sync.SetDeleteEvents(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 2), Enemy(0x200, 0x22, 2, 5.0f), Enemy(0x300, 0x33, 2, 9.0f)});
    Own(sync, *sync.IdOf(0x100), 1);
    Own(sync, *sync.IdOf(0x200), 2);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2), Enemy(0x200, 0x22, 0, 5.0f), Enemy(0x300, 0x33, 2, 9.0f)});
    sync.GameDeleted(0x100, 20 * kMs);  // the game asked: gone at the first miss
    Tick(sync, 40 * kMs, {});
    Tick(sync, 80 * kMs, {});
    // 0x100 deleted, 0x200 dead (life 0), 0x300 with no owner yet: none is away.
    CHECK(sync.AwayCount() == 0);
    CHECK_FALSE(sync.IdOf(0x100));
    CHECK_FALSE(sync.IdOf(0x200));
    CHECK_FALSE(sync.IdOf(0x300));

    // A delete request that comes while it is away ends it at once.
    Tick(sync, 100 * kMs, {Enemy(0x400, 0x44, 2)});
    Own(sync, *sync.IdOf(0x400), 1);
    Tick(sync, 110 * kMs, {Enemy(0x400, 0x44, 2)});
    Tick(sync, 140 * kMs, {});
    Tick(sync, 180 * kMs, {});
    REQUIRE(sync.AwayCount() == 1);
    sync.GameDeleted(0x400, 190 * kMs);
    CHECK(sync.AwayCount() == 0);
}

// enemy-left-0116 (row 138(6)): an enemy of ours our game itself deleted
// with no death read (a fall into lava, a burn, its own time out) is gone for
// the others too: listed until then, an OBJECT_REMOVE gone after kLeftWaitUs.
TEST_CASE("objects: delete events: an enemy of ours the game deleted with no death read is gone for the others") {
    Sync sync;
    sync.SetDeleteEvents(true);
    sync.SetPlayer(proto::Vec3{3.0f, 0.0f, 0.0f});  // our Link beside it (kLeftNearM)
    Tick(sync, 0, {Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Keese")});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1, 3);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Keese")});
    sync.GameDeleted(0x100, 20 * kMs);
    Step step = Tick(sync, 40 * kMs, {});
    CHECK_FALSE(sync.IdOf(0x100));
    CHECK(sync.AwayCount() == 0);
    CHECK(sync.LeftCount() == 1);
    CHECK(All<proto::ObjectRemove>(step).empty());  // not yet: kLeftWaitUs
    for (const auto& p : All<proto::ObjectPresent>(step)) {
        CHECK(std::any_of(p.objects.begin(), p.objects.end(), [&id](const auto& o) { return o.id == id; }));
    }
    step = Tick(sync, 40 * kMs + Sync::kLeftWaitUs - kMs, {});
    CHECK(All<proto::ObjectRemove>(step).empty());
    step = Tick(sync, 40 * kMs + Sync::kLeftWaitUs, {});  // (from the walk that missed it)
    const auto removes = All<proto::ObjectRemove>(step);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].id == id);
    CHECK(removes[0].epoch == 3);
    CHECK(removes[0].reason == proto::RemoveReason::gone);  // no kill: a Dead flag comes through the flags
    CHECK(sync.LeftCount() == 0);
    CHECK_FALSE(All<proto::ObjectPresent>(step).empty());  // the list changed: no longer listed
    CHECK_FALSE(Listed(step, id));
}

// fix-527-boss K2: our game's own delete of an enemy we own, near our Link, at our room change or in an event our
// game plays, is the door's / the event's: no `gone` (the friend still in that room keeps it); it stays listed as
// away. A plain delete (a Leever sinking) is still gone for everyone.
namespace {
constexpr std::uint64_t kK2Base = 5'000 * kMs;  // a clock well past 0 (the event window looks 2 s back)

// Our Keese, owned (epoch 3), deleted by our game: off the walk at kK2Base (its deleted_at).
proto::ObjectId K2Deleted(Sync& sync) {
    sync.SetDeleteEvents(true);
    sync.SetPlayer(proto::Vec3{3.0f, 0.0f, 0.0f});
    Tick(sync, kK2Base - 40 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Keese")});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1, 3);
    Tick(sync, kK2Base - 30 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Keese")});
    sync.GameDeleted(0x100, kK2Base - 20 * kMs);
    Tick(sync, kK2Base, {});
    REQUIRE(sync.LeftCount() == 1);
    return id;
}

// The presence lists sent while it is away (from the walk after the decision to its kAwayKeepUs): at least one (the
// 2 s beat), each listing it.
bool K2StillListed(Sync& sync, const proto::ObjectId& id) {
    std::size_t lists = 0;
    for (std::uint64_t t = kK2Base + Sync::kLeftWaitUs + 100 * kMs; t < kK2Base + Sync::kLeftWaitUs + Sync::kAwayKeepUs;
         t += 100 * kMs) {
        const Step step = Tick(sync, t, {});
        for (const auto& p : All<proto::ObjectPresent>(step)) {
            ++lists;
            if (std::none_of(p.objects.begin(), p.objects.end(), [&id](const auto& o) { return o.id == id; })) {
                return false;
            }
        }
    }
    return lists > 0;
}
}  // namespace

TEST_CASE("objects: fix-527-boss K2: a delete 0.5 s before our room change tells no gone, it stays listed") {
    Sync sync;
    sync.SetOurRoom(3, kK2Base - 1'000 * kMs);
    const proto::ObjectId id = K2Deleted(sync);
    sync.SetOurRoom(4, kK2Base + 500 * kMs);  // the door's room change comes after the delete
    const Step step = Tick(sync, kK2Base + Sync::kLeftWaitUs, {});
    CHECK(All<proto::ObjectRemove>(step).empty());
    CHECK(sync.LeftCount() == 0);
    CHECK(sync.AwayCount() == 1);
    CHECK(K2StillListed(sync, id));
    CHECK(sync.Entries().away == 1);
    CHECK(sync.Entries().left_told == 0);
}

// Review review-fix-boss-0140 CHANGES 1: a K2 away entry is one our game deleted: at its end it is left with no
// remove, and NOT kept in still_ours_ (meant for actors our game still holds: it would block the new owner's encounter
// copy here for kStillOursUs).
TEST_CASE("objects: fix-527-boss K2: an away entry our game deleted ends as left, not held in still_ours_") {
    Sync sync;
    sync.SetOurRoom(3, kK2Base - 1'000 * kMs);
    K2Deleted(sync);
    sync.SetOurRoom(4, kK2Base + 500 * kMs);
    Tick(sync, kK2Base + Sync::kLeftWaitUs, {});
    REQUIRE(sync.AwayCount() == 1);
    (void)sync.TakeNotes();
    const Step end = Tick(sync, kK2Base + Sync::kLeftWaitUs + Sync::kAwayKeepUs, {});
    CHECK(sync.AwayCount() == 0);
    CHECK(sync.StillOursCount() == 0);
    CHECK(All<proto::ObjectRemove>(end).empty());
    const auto notes = sync.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) {
        return n.find("deleted by our game at our room change / in our event") != std::string::npos;
    }));
}

TEST_CASE("objects: fix-527-boss K2: a delete 0.5 s after our room change tells no gone") {
    Sync sync;
    sync.SetOurRoom(3, kK2Base - 2'000 * kMs);
    sync.SetOurRoom(4, kK2Base - 500 * kMs);
    const proto::ObjectId id = K2Deleted(sync);
    const Step step = Tick(sync, kK2Base + Sync::kLeftWaitUs, {});
    CHECK(All<proto::ObjectRemove>(step).empty());
    CHECK(sync.AwayCount() == 1);
    CHECK(K2StillListed(sync, id));
}

TEST_CASE("objects: fix-527-boss K2: a delete 1 s after our event ended tells no gone, 3 s after: gone") {
    {
        Sync sync;
        sync.SetEvent(true, kK2Base - 3'000 * kMs, false);  // another player's event played here counts too
        sync.SetEvent(false, kK2Base - 1'000 * kMs);
        K2Deleted(sync);
        CHECK(All<proto::ObjectRemove>(Tick(sync, kK2Base + Sync::kLeftWaitUs, {})).empty());
        CHECK(sync.AwayCount() == 1);
    }
    {
        Sync sync;
        sync.SetEvent(true, kK2Base - 4'000 * kMs);
        sync.SetEvent(false, kK2Base - 3'000 * kMs);
        K2Deleted(sync);
        CHECK(All<proto::ObjectRemove>(Tick(sync, kK2Base + Sync::kLeftWaitUs, {})).size() == 1);
    }
    {
        Sync sync;  // an event beginning 0.5 s after the delete (the door's)
        K2Deleted(sync);
        sync.SetEvent(true, kK2Base + 500 * kMs);
        CHECK(All<proto::ObjectRemove>(Tick(sync, kK2Base + Sync::kLeftWaitUs, {})).empty());
    }
}

TEST_CASE("objects: fix-527-boss K2: a plain delete (no event, room the same or not known) is gone as before") {
    for (const int before : {3, -1}) {
        Sync sync;
        sync.SetOurRoom(before, kK2Base - 1'000 * kMs);
        const proto::ObjectId id = K2Deleted(sync);
        sync.SetOurRoom(before == -1 ? 4 : 3, kK2Base + 500 * kMs);  // unknown -> known, or the same room: no change
        const auto removes = All<proto::ObjectRemove>(Tick(sync, kK2Base + Sync::kLeftWaitUs, {}));
        REQUIRE(removes.size() == 1);
        CHECK(removes[0].id == id);
        CHECK(removes[0].reason == proto::RemoveReason::gone);
        CHECK(sync.AwayCount() == 0);
        CHECK(sync.Entries().left_told == 1);
    }
    {
        Sync sync;  // a room change 1.5 s before the delete is not the door's
        sync.SetOurRoom(3, kK2Base - 3'000 * kMs);
        sync.SetOurRoom(4, kK2Base - 1'500 * kMs);
        K2Deleted(sync);
        CHECK(All<proto::ObjectRemove>(Tick(sync, kK2Base + Sync::kLeftWaitUs, {})).size() == 1);
    }
}

// fix-placed-announce-burst-0151: a game names every placed enemy of its scene once as it loads (70 here); our own
// ones that stream in a moment later take theirs, and the ones our game lacks are copied. Before, the receiving twin
// capped the announces held (kPlacedAnnounceLive + 8): the 57th on were dropped and never sent again.
TEST_CASE("objects: fix-placed-announce-burst-0151, a scene load's 70 announces are held, only copies are capped") {
    constexpr const char* kScrub = "Enemy_Scrub_Mad";
    Sync b;
    b.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(b, 0, {}, 2);
    for (std::uint64_t i = 1; i <= 70; ++i) {
        proto::ObjectSpawn s;
        s.player_number = 1;
        s.id = proto::ObjectId{proto::ObjectKind::placed, 0, 0x5c0b000000000000ULL + i};
        s.actor = kScrub;
        s.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
        b.Receive(s);
    }
    // Our own first 60 stream in: they take their ids (no copy); the last 10 are ours to copy.
    std::vector<Seen> ours;
    for (std::uint64_t i = 1; i <= 60; ++i) {
        ours.push_back(Enemy(0x1000 + i, 0x5c0b000000000000ULL + i, 4, 1.0f, kScrub));
    }
    Tick(b, 100 * kMs, ours, 2);
    Tick(b, 100 * kMs + kEncounterWaitUs, ours, 2);
    Tick(b, 100 * kMs + 2 * kEncounterWaitUs, ours, 2);
    CHECK(b.Creates().size() == 10);
}

// skulltula-0118 follow-up (review-geno): a director's copy of another game's
// late enemy (here a Wolfos only the host's game made: a late encounter) that the server
// handed to us (its maker's one left) and that our game then deletes with no
// death read is gone for everyone, and the director never makes it again.
// Before, a copy was never "ours for good": no OBJECT_REMOVE, and up to
// kRemakes copies came back with nobody left to end them.
TEST_CASE("objects: skulltula-0118, a copy handed to us that our game deletes with no death is gone for all") {
    // (Not a mini-boss: Enemy_MiddleBoss_* stays out of the gone-for-good path, as before: a Lizalfos
    // jumps off to the next room alive, Poe sisters vanish and come back; handed over, the copy plays on.)
    constexpr const char* kWolfos = "Enemy_Wolfos";
    const proto::ObjectId id{proto::ObjectKind::placed, 0, 0x5a17c0de0b1e0001ULL};
    proto::ObjectSpawn relayed;
    relayed.player_number = 1;
    relayed.id = id;
    relayed.actor = kWolfos;
    relayed.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};

    Sync b;
    b.SetDeleteEvents(true);
    b.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(b, 0, {}, 2);
    b.Receive(relayed);
    Tick(b, 100 * kMs, {}, 2);
    Tick(b, 100 * kMs + kEncounterWaitUs, {}, 2);
    Tick(b, 100 * kMs + 2 * kEncounterWaitUs, {}, 2);  // (near since the walk before)
    auto creates = b.Creates();
    REQUIRE(creates.size() == 1);
    b.Bind({{creates[0].key, 0x900}});
    std::uint64_t t = 200 * kMs + 2 * kEncounterWaitUs;
    Tick(b, t, {Enemy(0x900, ~0ULL, 4, 1.0f, kWolfos)}, 2);
    REQUIRE(b.IdOf(0x900));
    Own(b, id, 2, 1);  // the host's one left: handed to us
    b.Bind({{creates[0].key, 0x900}});
    Tick(b, t += 10 * kMs, {Enemy(0x900, ~0ULL, 4, 1.0f, kWolfos)}, 2);
    b.GameDeleted(0x900, t + 5 * kMs);  // our game's own delete (its logic), no death read
    b.Bind({{creates[0].key, 0x900}});
    Tick(b, t += 20 * kMs, {}, 2);
    CHECK(b.LeftCount() == 1);
    // Its director entry ended in that same walk (marked removed, and off our
    // list, so done): nothing left for the hook to make again.
    CHECK(b.Creates().empty());
    const auto removes = All<proto::ObjectRemove>(Tick(b, t + Sync::kLeftWaitUs, {}, 2));
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].id == id);
    CHECK(removes[0].epoch == 1);
    CHECK(removes[0].reason == proto::RemoveReason::gone);
    // Still never made again later, with our Link standing right there.
    Tick(b, t + Sync::kLeftWaitUs + 2 * kEncounterWaitUs, {}, 2);
    CHECK(b.Creates().empty());

    // Still the host's (not handed to us): our copy going says nothing, as before.
    Sync c;
    c.SetDeleteEvents(true);
    c.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(c, 0, {}, 2);
    c.Receive(relayed);
    Tick(c, 100 * kMs, {}, 2);
    Tick(c, 100 * kMs + kEncounterWaitUs, {}, 2);
    Tick(c, 100 * kMs + 2 * kEncounterWaitUs, {}, 2);  // (near since the walk before)
    REQUIRE(c.Creates().size() == 1);
    const auto key = c.Creates()[0].key;
    c.Bind({{key, 0x900}});
    t = 200 * kMs + 2 * kEncounterWaitUs;
    Tick(c, t, {Enemy(0x900, ~0ULL, 4, 1.0f, kWolfos)}, 2);
    c.GameDeleted(0x900, t + 5 * kMs);
    c.Bind({{key, 0x900}});
    Tick(c, t += 20 * kMs, {}, 2);
    CHECK(c.LeftCount() == 0);
    CHECK(All<proto::ObjectRemove>(Tick(c, t + Sync::kLeftWaitUs, {}, 2)).empty());
}

// fix-onframe-map-key-0144 (row 1558, 'CoopHook::OnFrame threw (invalid map<K, T> key)'): the owner's OBJECT_REMOVE
// came for a copy the director made this frame, before any walk saw it (its record's address still 0). The record
// went in Tick's clean-up while Bind's bound_ still named it, and the walk's decided_.at(bound) threw. Now the record
// stays while its bound copy is in the walk (skipped as being deleted) and goes, with its binding, once the copy left.
TEST_CASE("objects: a removed copy's record outlives no binding: its copy still in the walk keeps it") {
    constexpr const char* kWolfos = "Enemy_Wolfos";
    const proto::ObjectId id{proto::ObjectKind::placed, 0, 0x5a17c0de0b1e0002ULL};
    proto::ObjectSpawn relayed;
    relayed.player_number = 1;
    relayed.id = id;
    relayed.actor = kWolfos;
    relayed.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};

    Sync b;
    b.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(b, 0, {}, 2);
    b.Receive(relayed);
    Tick(b, 100 * kMs, {}, 2);
    Tick(b, 100 * kMs + kEncounterWaitUs, {}, 2);
    Tick(b, 100 * kMs + 2 * kEncounterWaitUs, {}, 2);  // (near since the walk before)
    const auto creates = b.Creates();
    REQUIRE(creates.size() == 1);
    proto::ObjectRemove gone;
    gone.player_number = 1;
    gone.id = id;
    gone.reason = proto::RemoveReason::dead;
    b.Receive(gone);  // its maker killed it before our walk ever saw the copy
    std::uint64_t t = 200 * kMs + 2 * kEncounterWaitUs;
    b.Bind({{creates[0].key, 0x900}});
    CHECK_NOTHROW(Tick(b, t, {Enemy(0x900, ~0ULL, 4, 1.0f, kWolfos)}, 2));
    b.Bind({{creates[0].key, 0x900}});
    CHECK_NOTHROW(Tick(b, t += 10 * kMs, {Enemy(0x900, ~0ULL, 4, 1.0f, kWolfos)}, 2));
    // Kept, listed removed: the director deletes its copy (never makes it again).
    const auto deleting = b.Creates();
    REQUIRE(deleting.size() == 1);
    CHECK(deleting[0].removed);
    // The copy left our walk: the record ends, and Bind binds nothing to it any more.
    b.Bind({{creates[0].key, 0x900}});
    CHECK_NOTHROW(Tick(b, t += 10 * kMs, {}, 2));
    b.Bind({{creates[0].key, 0x901}});  // (a stale director entry at a new address)
    CHECK_NOTHROW(Tick(b, t += 10 * kMs, {Enemy(0x901, ~0ULL, 4, 1.0f, kWolfos)}, 2));
    CHECK(b.Creates().empty());
}

TEST_CASE("objects: delete events: only the game's own delete of our own enemy, not the scene going, is told") {
    // Our own remove (by_coop), a copy of another player's, a death read, a boss,
    // a kind the game deletes when our Link leaves its area (coop_area_deleted.inc:
    // Water Temple's Shell Blade), one our Link is far from (an AI's own despawn).
    Sync sync;
    sync.SetDeleteEvents(true);
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    const std::vector<Seen> all{Enemy(0x100, 0x11, 2),
                                Enemy(0x200, 0x22, 2, 5.0f),
                                Enemy(0x300, 0x33, 0, 9.0f),
                                Enemy(0x400, 0x44, 9, 2.0f, "Enemy_DungeonBoss_Goma"),
                                Enemy(0x500, 0x55, 2, 4.0f, "Enemy_ShellBlade"),
                                Enemy(0x600, 0x66, 2, Sync::kLeftNearM + 1.0f)};
    Tick(sync, 0, all);
    Own(sync, *sync.IdOf(0x100), 1);
    Own(sync, *sync.IdOf(0x200), 2);
    for (const std::uint64_t a : {0x300, 0x400, 0x500, 0x600}) {
        Own(sync, *sync.IdOf(a), 1);
    }
    Tick(sync, 10 * kMs, all);
    sync.GameDeleted(0x100, 20 * kMs, true);
    for (const std::uint64_t a : {0x200, 0x300, 0x400, 0x500, 0x600}) {
        sync.GameDeleted(a, 20 * kMs);
    }
    std::vector<proto::ObjectRemove> removes;
    for (const std::uint64_t t : {40, 80, 1100, 1200}) {
        for (const auto& r : All<proto::ObjectRemove>(Tick(sync, t * kMs, {}))) {
            removes.push_back(r);
        }
    }
    CHECK(sync.LeftCount() == 0);
    REQUIRE(removes.size() == 1);  // the read death alone, as before
    CHECK(removes[0].reason == proto::RemoveReason::dead);

    // The scene going: the game deletes everything at once. Nothing is told.
    Sync scene;
    scene.SetDeleteEvents(true);
    scene.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    std::vector<Seen> many;
    for (std::uint64_t i = 0; i < Sync::kDeleteBurst; ++i) {
        many.push_back(Enemy(0x1000 + i * 0x10, 0x100 + i, 2, static_cast<float>(i)));
    }
    Tick(scene, 0, many);
    for (const Seen& s : many) {
        Own(scene, *scene.IdOf(s.address), 1);
    }
    Tick(scene, 10 * kMs, many);
    for (const Seen& s : many) {
        scene.GameDeleted(s.address, 20 * kMs);
    }
    Tick(scene, 40 * kMs, {});
    CHECK(scene.LeftCount() == Sync::kDeleteBurst);
    const Step later = Tick(scene, 40 * kMs + Sync::kLeftWaitUs, {});
    CHECK(All<proto::ObjectRemove>(later).empty());
    CHECK(scene.LeftCount() == 0);
}

// Review r1: an actor off the list is not run by its game, and its address may
// be another actor's by then: a delete request for it is no "gone" to tell.
TEST_CASE("objects: delete events: a delete request for an address that is away tells nothing") {
    Sync sync;
    sync.SetDeleteEvents(true);
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 40 * kMs, {});
    Tick(sync, 80 * kMs, {});
    REQUIRE(sync.AwayCount() == 1);
    sync.GameDeleted(0x100, 100 * kMs);  // (the address reused by another actor, deleted)
    CHECK(sync.AwayCount() == 0);
    CHECK(sync.LeftCount() == 0);
    CHECK(All<proto::ObjectRemove>(Tick(sync, 100 * kMs + Sync::kLeftWaitUs, {})).empty());
}

TEST_CASE("objects: a copy whose owner's game deleted it (gone) is deleted here, with no kill") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Keese")}, 2);
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1, 1);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Keese")}, 2);
    CHECK(sync.Removes().empty());
    // An older owner's gone is refused.
    sync.Receive(proto::ObjectRemove{1, id, 0, proto::RemoveReason::gone, {}});
    Step step = Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Keese")}, 2);
    CHECK(sync.Removes().empty());
    sync.Receive(proto::ObjectRemove{1, id, 1, proto::RemoveReason::gone, {}});
    step = Tick(sync, 30 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Keese")}, 2);
    CHECK(sync.Removes() == std::vector<std::uint64_t>{0x100});
    CHECK(step.writes.empty());  // no life 0 written: not a kill
    CHECK(All<proto::Damage>(step).empty());
    // Our own enemy is never ended by someone else's gone.
    Sync mine;
    Tick(mine, 0, {Enemy(0x100, 0x11, 2)});
    Own(mine, *mine.IdOf(0x100), 1);
    mine.Receive(proto::ObjectRemove{2, *mine.IdOf(0x100), 0, proto::RemoveReason::gone, {}});
    Tick(mine, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    CHECK(mine.Removes().empty());
}

// enemy-left-0116, row 138(3): an event's performers (DC's Lizalfos jumping
// in) are off the list longer than kAwayKeepUs; they stay ours meanwhile.
TEST_CASE("objects: delete events: an actor off the walk while an event plays stays away until after it") {
    const std::string liz = "Enemy_MiddleBoss_Lizalfos";
    Sync sync;
    sync.SetDeleteEvents(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 6, 0.0f, liz)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 6, 0.0f, liz)});
    sync.SetEvent(true, 20 * kMs);
    Tick(sync, 40 * kMs, {});
    Tick(sync, 80 * kMs, {});
    REQUIRE(sync.AwayCount() == 1);
    Tick(sync, 5'000 * kMs, {});  // past kAwayKeepUs, the event still plays
    CHECK(sync.AwayCount() == 1);
    sync.SetEvent(false, 6'000 * kMs);
    Tick(sync, 6'000 * kMs + Sync::kAwayKeepUs - kMs, {});
    CHECK(sync.AwayCount() == 1);  // kAwayKeepUs from the event's end
    Tick(sync, 9'000 * kMs, {Enemy(0x100, 0x11, 6, 0.0f, liz)});
    CHECK(sync.AwayCount() == 0);
    CHECK(*sync.IdOf(0x100) == id);
    CHECK(sync.OwnerAt(0x100) == 1);  // still ours: never handed on

    // An event that never ends: off the walk kAwayEventMaxUs at most.
    Sync stuck;
    stuck.SetDeleteEvents(true);
    Tick(stuck, 0, {Enemy(0x100, 0x11, 6, 0.0f, liz)});
    Own(stuck, *stuck.IdOf(0x100), 1);
    Tick(stuck, 10 * kMs, {Enemy(0x100, 0x11, 6, 0.0f, liz)});
    stuck.SetEvent(true, 20 * kMs);
    Tick(stuck, 40 * kMs, {});
    Tick(stuck, 80 * kMs, {});
    REQUIRE(stuck.AwayCount() == 1);
    Tick(stuck, 40 * kMs + Sync::kAwayEventMaxUs + Sync::kAwayKeepUs, {});
    CHECK(stuck.AwayCount() == 0);
}

TEST_CASE("objects: without delete events (the emulator) two missed walks still end an owned actor") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    Own(sync, *sync.IdOf(0x100), 1);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 40 * kMs, {});
    Tick(sync, 80 * kMs, {});
    CHECK(sync.AwayCount() == 0);
    CHECK_FALSE(sync.IdOf(0x100));
}

TEST_CASE("objects: life events: a hit that took no life is forgotten, a fall with no step still counts") {
    Sync sync;
    sync.SetLifeEvents(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 6)});
    Own(sync, *sync.IdOf(0x100), 2, 1);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 6)});
    // The step said 1 but the life stayed (the game's own guard): nothing goes, and a fall
    // long after it is not paired with it.
    sync.GameHit(0x100, 1);
    std::int32_t sent = 0;
    for (std::uint64_t t = 20; t <= 400; t += 20) {
        sent += DamageSent(Tick(sync, t * kMs, {Enemy(0x100, 0x11, 6)}));
    }
    CHECK(sent == 0);
    // Life gone with no step for it (something outside the Life step): a hit after the wait.
    sent = DamageSent(Tick(sync, 500 * kMs, {Enemy(0x100, 0x11, 4)}));
    sent += DamageSent(Tick(sync, 700 * kMs, {Enemy(0x100, 0x11, 4)}));
    CHECK(sent == 0);
    CHECK(sync.LooseDrops() == 0);
    sent += DamageSent(Tick(sync, 810 * kMs, {Enemy(0x100, 0x11, 4)}));
    sent += DamageSent(Tick(sync, 1000 * kMs, {Enemy(0x100, 0x11, 4)}));
    CHECK(sent == 2);
    CHECK(sync.LooseDrops() == 2);
}

TEST_CASE("objects: life events: our hit in the same frames as the owner's hurt is still ours") {
    Sync sync;
    sync.SetHurt(true);
    sync.SetLifeEvents(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 4)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    proto::ObjectSample s;
    s.player_number = 2;
    s.id = id;
    s.state.life = proto::ObjectLife{3, 4};
    sync.Receive(s);
    auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 4)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].hurt == 1);
    // The game takes the owner's hurt and our Link's own hit in one step: 2 gone, 1 of it ours.
    sync.GameHit(0x100, 1);
    std::int32_t sent = DamageSent(Tick(sync, 40 * kMs, {Enemy(0x100, 0x11, 2)}));
    sent += DamageSent(Tick(sync, 200 * kMs, {Enemy(0x100, 0x11, 2)}));
    sent += DamageSent(Tick(sync, 900 * kMs, {Enemy(0x100, 0x11, 2)}));
    CHECK(sent == 1);
    CHECK(sync.LooseDrops() == 0);
    CHECK(sync.HurtsTaken() == 1);  // (and its life is not written back up to the owner's 3)
    // The owner's hurt alone: nothing of ours.
    Sync other;
    other.SetHurt(true);
    other.SetLifeEvents(true);
    Tick(other, 0, {Enemy(0x100, 0x11, 4)});
    Own(other, id, 2);
    other.Receive(s);
    Tick(other, 10 * kMs, {Enemy(0x100, 0x11, 4)});
    sent = DamageSent(Tick(other, 40 * kMs, {Enemy(0x100, 0x11, 3)}));
    sent += DamageSent(Tick(other, 900 * kMs, {Enemy(0x100, 0x11, 3)}));
    CHECK(sent == 0);
    CHECK(other.HurtsTaken() == 1);
}

TEST_CASE("objects: life events: our own hit while a replay waits lowers its target once, by its step") {
    // review-a38-3 on 6bcc6066: the own-hit block lowered hurt_target by the fall no step explained yet, and the
    // step event lowered it again when it came: one hit of 2 took the target down by 4.
    Sync sync;
    sync.SetHurt(true);
    sync.SetLifeEvents(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 10)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2, 1);
    sync.Receive(LifeSample(id, 7, 10));
    REQUIRE(Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 10)}).writes.size() == 1);  // the hurt of 3
    // Our own hit of 2 read before its step event, the hurt not taken.
    Seen hit = Enemy(0x100, 0x11, 8);
    hit.own_hit = true;
    std::int32_t sent = DamageSent(Tick(sync, 40 * kMs, {hit}));
    sync.GameHit(0x100, 2);
    sent += DamageSent(Tick(sync, 60 * kMs, {Enemy(0x100, 0x11, 8)}));
    sent += DamageSent(Tick(sync, 200 * kMs, {Enemy(0x100, 0x11, 8)}));
    CHECK(sent == 2);
    // The hurt never taken: at its end the life to reach is the owner's with our hit in it (10 - 3 - 2), not 3.
    const auto end = Tick(sync, 600 * kMs, {Enemy(0x100, 0x11, 8)});
    REQUIRE(end.writes.size() == 1);
    CHECK(end.writes[0].life == 5);
}

TEST_CASE("objects: life events: life we put through the step ourselves is no hit of this game's") {
    Sync sync;
    sync.SetLifeEvents(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 5)});
    Own(sync, *sync.IdOf(0x100), 2, 1);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 5)});
    sync.Stepped(0x100, 2, 10 * kMs);  // (the owner's life, given to the Life step: no GameHit for it)
    std::int32_t sent = DamageSent(Tick(sync, 40 * kMs, {Enemy(0x100, 0x11, 3)}));
    sent += DamageSent(Tick(sync, 500 * kMs, {Enemy(0x100, 0x11, 3)}));
    sent += DamageSent(Tick(sync, 900 * kMs, {Enemy(0x100, 0x11, 3)}));
    CHECK(sent == 0);
    CHECK(sync.LooseDrops() == 0);
}

TEST_CASE("objects: a hurt the game does not take is written as life after 400 ms") {
    Sync sync;
    sync.SetHurt(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 3)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    proto::Damage d;
    d.player_number = 2;
    d.id = id;
    d.amount = 2;
    sync.Receive(d);
    auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 3)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].hurt == 2);
    // A second hit while the first is pending stacks on the target.
    d.amount = 1;
    sync.Receive(d);
    step = Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 3)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].hurt == 1);
    CHECK(step.writes[0].life == 0);
    CHECK(Tick(sync, 300 * kMs, {Enemy(0x100, 0x11, 3)}).writes.empty());
    step = Tick(sync, 430 * kMs, {Enemy(0x100, 0x11, 3)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].hurt == 0);
    CHECK(step.writes[0].life == 0);
    CHECK(sync.HurtsMissed() == 1);
}

TEST_CASE("objects: a killing hit our game did not take leaves our enemy alive (native rule)") {
    // The big Skulltula hit from its armoured side in another game: our game
    // refuses the hurt. Nothing is written, so it is NOT said dead or deleted
    // while its game still has it alive.
    Sync sync;
    sync.SetHurt(true);
    const auto skull = [](std::int32_t life) { return Enemy(0x100, 0x11, life, 0.0f, "Enemy_Skulltula"); };
    Tick(sync, 0, {skull(4)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1, 3);
    proto::Damage d;
    d.player_number = 2;
    d.id = id;
    d.amount = 4;
    sync.Receive(d);
    auto step = Tick(sync, 10 * kMs, {skull(4)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].hurt == 4);
    // Our samples tell the others only the life our game really has (never the target of a lost hit).
    std::size_t samples = 0;
    const auto real_life_only = [&samples](const Step& st) {
        for (const auto& sample : All<proto::ObjectSample>(st)) {
            if (sample.state.life) {
                ++samples;
                CHECK(sample.state.life->life == 4);
            }
        }
    };
    step = Tick(sync, 430 * kMs, {skull(4)});
    REQUIRE(step.writes.size() == 1);  // to the game's Life step (WriteLife), never a raw write
    CHECK(step.writes[0].hurt == 0);
    CHECK(step.writes[0].life == 0);
    CHECK(All<proto::ObjectRemove>(step).empty());
    real_life_only(step);
    // Its game did not take it: still alive at 4.
    for (const std::uint64_t t : {500, 1000, 1600, 3500, 4000}) {
        step = Tick(sync, t * kMs, {skull(4)});
        CHECK(All<proto::ObjectRemove>(step).empty());
        CHECK(sync.Removes().empty());  // (no dead_at: never deleted)
        real_life_only(step);
    }
    CHECK(samples > 0);
    // Nor is it said dead when it leaves the walk alive (a room change).
    for (const std::uint64_t t : {4100, 4200, 4300, 4400, 4500}) {
        for (const auto& r : All<proto::ObjectRemove>(Tick(sync, t * kMs, {}))) {
            CHECK(r.reason != proto::RemoveReason::dead);
        }
    }
}

TEST_CASE("objects: a killing hit given after the wait that its game takes is said dead and deleted (issue 133)") {
    Sync sync;
    sync.SetHurt(true);
    const auto skull = [](std::int32_t life) { return Enemy(0x100, 0x11, life, 0.0f, "Enemy_Skulltula"); };
    Tick(sync, 0, {skull(2)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1, 3);
    proto::Damage d;
    d.player_number = 2;
    d.id = id;
    d.amount = 2;
    sync.Receive(d);
    Tick(sync, 10 * kMs, {skull(2)});
    auto step = Tick(sync, 430 * kMs, {skull(2)});
    CHECK(All<proto::ObjectRemove>(step).empty());  // not before its game took it
    // Its Life step took it: life 0, standing on (issue 133).
    step = Tick(sync, 500 * kMs, {skull(0)});
    auto removes = All<proto::ObjectRemove>(step);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].id == id);
    CHECK(removes[0].reason == proto::RemoveReason::dead);
    CHECK(removes[0].epoch == 3);
    // Off our presence list from then on (the server takes it as dropped).
    const auto presents = All<proto::ObjectPresent>(step);
    REQUIRE(presents.size() == 1);
    CHECK(presents[0].objects.empty());
    // Standing on at life 0: deleted 3 s later.
    Tick(sync, 3000 * kMs, {skull(0)});
    CHECK(sync.Removes().empty());
    Tick(sync, 3600 * kMs, {skull(0)});
    CHECK(sync.Removes() == std::vector<std::uint64_t>{0x100});
    // When it goes, it is not said dead a second time.
    Tick(sync, 3700 * kMs, {});
    CHECK(All<proto::ObjectRemove>(Tick(sync, 3800 * kMs, {})).empty());
}

TEST_CASE("objects: LifeChangeLost: a life already the owner's is no loss (fix-false-lost-lines-0143)") {
    using CoopObjects::LifeAsk;
    using CoopObjects::LifeChangeLost;
    using CoopObjects::LifeRoute;
    using CoopObjects::RouteLife;
    // Row 990: an enemy (a name we cannot read: '?') already dead here, the owner's life 0 too, no Life step.
    LifeAsk a;
    a.native = true;
    a.life = 0;
    a.old = 0;
    CHECK(RouteLife(a).route == LifeRoute::lost);  // still never written ...
    CHECK_FALSE(LifeChangeLost(a));                // ... but nothing was lost
    a.hurt = 2;                                    // a hurt to a life it already has
    CHECK_FALSE(LifeChangeLost(a));
    a.old = 3;                                     // a real difference stays a loss
    CHECK(LifeChangeLost(a));
    a.old = -1;                                    // unread: a loss, as before
    a.life = -1;
    CHECK(LifeChangeLost(a));
    LifeAsk heal;                                  // a raise to the life it has: nothing to take
    heal.native = true;
    heal.heal = true;
    heal.life = 4;
    heal.old = 4;
    CHECK(RouteLife(heal).route == LifeRoute::lost);
    CHECK_FALSE(LifeChangeLost(heal));
    heal.old = 2;
    CHECK(LifeChangeLost(heal));
}

TEST_CASE("objects: RouteLife: an enemy goes only through its game's own steps, else it is lost") {
    using CoopObjects::LifeAsk;
    using CoopObjects::LifeRoute;
    using CoopObjects::RouteLife;
    LifeAsk a;
    a.native = true;
    a.replay_on = true;
    a.has_player = true;
    a.hurt = 2;
    a.life = 1;
    a.old = 3;
    a.step_seen = true;
    a.has_component = true;
    CHECK(RouteLife(a).route == LifeRoute::replay);
    {
        // design-enemy-sync phase 4 (step 3): a stun is a whole hit with no life, or nothing.
        LifeAsk stun = a;
        stun.hurt = 0;
        stun.life = 3;
        stun.stun = true;
        stun.out_of_reach = true;  // (never a Life step: there is no life to give)
        const auto r = RouteLife(stun);
        CHECK(r.route == LifeRoute::replay);
        CHECK(r.amount == 0);
        stun.replay_on = false;
        CHECK(RouteLife(stun).route == LifeRoute::lost);
        stun.replay_on = true;
        stun.has_player = false;
        CHECK(RouteLife(stun).route == LifeRoute::lost);
        stun.has_player = true;
        stun.direct = true;
        CHECK(RouteLife(stun).route == LifeRoute::lost);
    }
    // Row 178: our boss in a move its own game takes no hit in: the hurt is life only, through its Life step;
    // without a Life step (emulator) it is replayed as before, never lost.
    a.out_of_reach = true;
    auto o = RouteLife(a);
    CHECK(o.route == LifeRoute::step);
    CHECK(o.amount == 2);
    a.step_seen = false;
    CHECK(RouteLife(a).route == LifeRoute::replay);
    a.step_seen = true;
    a.out_of_reach = false;
    // The 400 ms fallback (no hurt, a life to reach): the Life step once the replay was seen.
    a.hurt = 0;
    auto r = RouteLife(a);
    CHECK(r.route == LifeRoute::step);
    CHECK(r.amount == 2);
    // A stale give is merged into the fall (not refused, not written).
    a.stale = 2;
    r = RouteLife(a);
    CHECK(r.route == LifeRoute::step);
    CHECK(r.amount == 2);
    CHECK_FALSE(r.tied);
    // enemy-late-kill: our replay not taken by its damage step (a Deku Baba's copy kept its hit id at 0xffffffff
    // through four replays and the owner's death): the fall still goes to its Life step at once, tied to the
    // replay (dropped there if the replay lands after all), never a wait with no end.
    a.stale = 0;
    a.replay_seen = false;
    r = RouteLife(a);
    CHECK(r.route == LifeRoute::step);
    CHECK(r.amount == 2);
    CHECK(r.tied);
    a.stale = 2;  // (a tied give taken back as stale: the fall holds it)
    r = RouteLife(a);
    CHECK(r.route == LifeRoute::step);
    CHECK(r.amount == 2);
    CHECK(r.tied);
    a.stale = 0;
    a.life = 0;  // the owner's death
    r = RouteLife(a);
    CHECK(r.route == LifeRoute::step);
    CHECK(r.amount == 3);
    CHECK(r.tied);
    a.life = 1;
    a.replay_seen = true;
    // No Life step (emulator), no component, nothing to lower, or unread: lost, never a write.
    a.step_seen = false;
    CHECK(RouteLife(a).route == LifeRoute::lost);
    a.step_seen = true;
    a.has_component = false;
    CHECK(RouteLife(a).route == LifeRoute::lost);
    a.has_component = true;
    a.life = 5;  // up: no game path
    CHECK(RouteLife(a).route == LifeRoute::lost);
    a.life = 1;
    a.old = -1;
    CHECK(RouteLife(a).route == LifeRoute::lost);
    a.old = 3;
    // A hurt past the replay (a test kill): its stale part goes with it.
    a.direct = true;
    a.hurt = 3;
    a.stale = 1;
    r = RouteLife(a);
    CHECK(r.route == LifeRoute::step);
    CHECK(r.amount == 4);
    CHECK_FALSE(r.tied);  // (a hurt is not the replay's fall)
    // fix-boss-life-late-parts-0152: a combo's next give holds the one before: that part is not added again.
    a.stale = 3;
    a.again = 1;
    CHECK(RouteLife(a).amount == 5);
    a.stale = 0;  // (its step took that one)
    CHECK(RouteLife(a).amount == 3);
    a.stale = 1;
    a.again = 0;
    // Not native (a pot): a stale give means the old direct write, as before.
    LifeAsk pot = a;
    pot.native = false;
    pot.direct = false;
    pot.replay_on = false;
    pot.hurt = 0;
    CHECK(RouteLife(pot).route == LifeRoute::write);
    pot.stale = 0;
    CHECK(RouteLife(pot).route == LifeRoute::step);
    pot.step_seen = false;
    CHECK(RouteLife(pot).route == LifeRoute::write);
}

TEST_CASE("objects: a sleeping enemy copy keeps its owner's hit and kill for its Life step when it wakes (lane NEXT5b)") {
    using CoopActorEvents::kNoHitId;
    using CoopObjects::GivenAsk;
    using CoopObjects::GivenFate;
    using CoopObjects::LifeAsk;
    using CoopObjects::LifeRoute;
    using CoopObjects::RouteLife;
    using CoopObjects::StaleGivenFate;
    static CoopActorEvents::Ring ring;
    static CoopActorEvents::LifeTable table;
    constexpr std::uint64_t kLife = 0x900;
    // What becomes of a give no Life step took in its wait.
    GivenAsk g;
    CHECK(StaleGivenFate(g) == GivenFate::wait);
    g.due = true;
    CHECK(StaleGivenFate(g) == GivenFate::gone);  // (off the walk)
    g.on_walk = true;
    CHECK(StaleGivenFate(g) == GivenFate::gone);  // (another actor there now, or none)
    g.same_component = true;
    CHECK(StaleGivenFate(g) == GivenFate::taken);
    g.pending = 1;
    CHECK(StaleGivenFate(g) == GivenFate::write);  // a pot: written, as before
    g.native = true;
    CHECK(StaleGivenFate(g) == GivenFate::keep);  // an enemy: kept (1dc967e0 took it back: lost for good)
    // reviewer-12: a kept give outlives its actor (A's remove while B's copy sleeps). Off the walk the actor's
    // name is unknown (native reads false) and its freed memory can still hold the old Life component: gone, never
    // written into the freed actor (or another actor that took its memory).
    g.on_walk = false;
    g.native = false;
    CHECK(StaleGivenFate(g) == GivenFate::gone);
    g.pending = 2;
    CHECK(StaleGivenFate(g) == GivenFate::gone);
    g.native = true;
    CHECK(StaleGivenFate(g) == GivenFate::gone);
    // A pot removed within the wait: not written either (the same hole, before the keep).
    g = {true, false, true, 1, false};
    CHECK(StaleGivenFate(g) == GivenFate::gone);

    // Lane NEXT5b: B's copy of A's Deku Baba, B's Link far away, so the copy sleeps: no damage step, no Life step.
    // Each owner's change is refused as a replay (its hit id stays 0xffffffff), and the 400 ms fallback gives the
    // fall to the Life step tied to that replay, taking back what still waits (WriteLife).
    const auto give = [&](std::int32_t old, std::int32_t life, std::uint32_t replay) {
        LifeAsk a;
        a.native = true;
        a.replay_on = true;
        a.has_player = true;
        a.life = life;
        a.old = old;
        a.step_seen = true;
        a.has_component = true;
        a.replay_seen = false;
        a.stale = table.Take(kLife);
        const auto r = RouteLife(a);
        REQUIRE(r.route == LifeRoute::step);
        REQUIRE(r.tied);
        CHECK(table.Give(kLife, r.amount, true, replay));
    };
    // Its wait ends with no step: as StaleGiven, taken back unless kept. on_walk: the copy is still on the walk.
    bool on_walk = true;
    const auto fate = [&] {
        const GivenFate f = StaleGivenFate({true, on_walk, true, table.Pending(kLife), on_walk});
        if (f == GivenFate::gone || f == GivenFate::write) {
            table.Take(kLife);
        }
        return f;
    };
    // A's hit (2 -> 1). No step runs; its wait ends: kept, not taken back.
    give(2, 1, 0x1000);
    CHECK(fate() == GivenFate::keep);
    CHECK(table.Pending(kLife) == 1);
    // A's kill (1 -> 0) while it still sleeps: the copy is still at 2, so the fall is the whole 2, once.
    give(2, 0, 0x1002);
    CHECK(table.Pending(kLife) == 2);
    CHECK(fate() == GivenFate::keep);
    // B's Link comes back: it wakes. Its damage step does not take the replay: its Life step takes the whole fall,
    // judged (its own death, past its life stops), and the newest replay is withdrawn.
    bool judged = false;
    std::uint32_t withdraw = kNoHitId;
    CHECK(CoopActorEvents::Step(ring, table, kLife, 0, &judged, kNoHitId, &withdraw) == 2);
    CHECK(judged);
    CHECK(withdraw == 0x1002);
    CHECK(CoopActorEvents::Step(ring, table, kLife, 0, &judged, kNoHitId, &withdraw) == 0);  // (once)
    CHECK(fate() == GivenFate::taken);
    // Or it wakes and its damage step takes the waiting replay that frame (the id reached it): the kept fall is
    // dropped, so the hit is dealt once (the step's own sum).
    give(2, 1, 0x1004);
    CHECK(fate() == GivenFate::keep);
    CHECK(CoopActorEvents::Step(ring, table, kLife, 1, &judged, 0x1004, &withdraw) == 1);
    CHECK(withdraw == kNoHitId);
    CHECK(fate() == GivenFate::taken);
    // Kill while asleep, then A's remove deletes the copy before it wakes (lane NEXT5b: +60 to +90 frames): the
    // kept fall is gone with it, taken back, and nothing waits for a Life step any more.
    give(2, 0, 0x1006);
    CHECK(fate() == GivenFate::keep);
    on_walk = false;
    CHECK(fate() == GivenFate::gone);
    CHECK(table.Pending(kLife) == 0);
    on_walk = true;
    ring.Drain();
}

TEST_CASE("objects: a fall kept for a sleeping copy's Life step is no hit of ours when it lands late (lane NEXT5b)") {
    // The owner's hit (4 -> 3) on our copy; the copy sleeps, so neither the replay nor the 400 ms fallback is
    // taken. The kept fall lands when it wakes, seconds later: without KeepGiven that drop went to the owner as
    // our hit (a second hit there).
    const auto run = [](bool keep) {
        Sync sync;
        sync.SetHurt(true);
        Tick(sync, 0, {Enemy(0x100, 0x11, 4)}, 2);
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 1);
        proto::ObjectSample s;
        s.player_number = 1;
        s.id = id;
        s.state.life = proto::ObjectLife{3, 4};
        sync.Receive(s);
        Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 4)}, 2);
        for (std::uint64_t t = 50; t < 3000; t += 50) {
            if (keep && t >= 700) {
                sync.KeepGiven(0x100, 1, t * kMs);  // (StaleGiven, each walk while it waits)
            }
            CHECK(All<proto::Damage>(Tick(sync, t * kMs, {Enemy(0x100, 0x11, 4)}, 2)).empty());
        }
        std::size_t damage = 0;
        for (std::uint64_t t = 3000; t < 3300; t += 50) {
            damage += All<proto::Damage>(Tick(sync, t * kMs, {Enemy(0x100, 0x11, 3)}, 2)).size();
        }
        // A real hit of ours after it still goes to the owner.
        std::size_t ours = 0;
        Tick(sync, 3300 * kMs, {Enemy(0x100, 0x11, 2)}, 2);
        ours += All<proto::Damage>(Tick(sync, 3600 * kMs, {Enemy(0x100, 0x11, 2)}, 2)).size();
        return std::make_pair(damage, ours);
    };
    CHECK(run(true).first == 0);
    CHECK(run(true).second == 1);
    CHECK(run(false).first >= 1);  // (the double the keep would make without it)
}

TEST_CASE("objects: a kept fall taken with an own-hit read is no hit of ours (FIND copy-asleep-hit-doubled)") {
    // fix-copy-asleep-hit-doubled-0144 (keep-ip26-skulltula-double): the owner's one hit (2 -> 1) on our sleeping
    // copy waits as a kept change. At the wake its Life step takes it and the walk reads an own hit (a replayed
    // record of ours still in its Life component): the fall was booked as ours, the life to reach went 1 -> 0 and
    // DAMAGE 1 killed it in the owner's game too. Seen::kept_taken says what of the fall is the owner's.
    struct Out {
        std::int32_t sent = 0;
        std::size_t kept_ours = 0;
        std::int32_t lowest = 99;  // the lowest life written after the wake
    };
    // from: our copy's life, owner: the owner's, woke: the life read at the wake, kept: what its step took.
    const auto run = [](bool events, std::int32_t from, std::int32_t owner, std::int32_t woke, std::int32_t kept,
                        bool tell) {
        Sync sync;
        sync.SetHurt(true);
        sync.SetLifeEvents(events);
        Tick(sync, 0, {Enemy(0x100, 0x11, from)}, 2);
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 1);
        proto::ObjectSample s;
        s.player_number = 1;
        s.id = id;
        s.state.life = proto::ObjectLife{owner, from};
        sync.Receive(s);
        Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, from)}, 2);
        Out out;
        for (std::uint64_t t = 50; t < 3000; t += 50) {
            if (t >= 700) {
                sync.KeepGiven(0x100, from - owner, t * kMs);  // (StaleGiven, each walk while it waits)
            }
            if (t % 1200 == 0) {
                sync.Receive(s);  // (the owner's samples keep coming)
            }
            out.sent += DamageSent(Tick(sync, t * kMs, {Enemy(0x100, 0x11, from)}, 2));
        }
        Seen wake = Enemy(0x100, 0x11, woke);
        wake.own_hit = true;
        wake.replay_hit = false;
        wake.kept_taken = tell ? kept : 0;
        const auto first = Tick(sync, 3000 * kMs, {wake}, 2);
        out.sent += DamageSent(first);
        if (events && from - woke > kept) {
            sync.GameHit(0x100, from - woke - kept);  // (our own hit's step event)
        }
        for (const auto& w : first.writes) out.lowest = std::min(out.lowest, w.life);
        for (std::uint64_t t = 3050; t < 4500; t += 50) {
            const auto step = Tick(sync, t * kMs, {Enemy(0x100, 0x11, woke)}, 2);
            out.sent += DamageSent(step);
            for (const auto& w : step.writes) out.lowest = std::min(out.lowest, w.life);
        }
        out.kept_ours = sync.OwnHitsKept();
        return out;
    };
    for (const bool events : {false, true}) {
        CAPTURE(events);
        // The FIND: one owner's hit of 1, taken by the Life step at the wake with an own-hit read.
        const Out one = run(events, 2, 1, 1, 1, true);
        CHECK(one.sent == 0);
        CHECK(one.kept_ours == 0);
        CHECK(one.lowest >= 1);  // the life to reach stays the owner's (never written down to 0)
        // A real own hit of 1 in the same walk as the kept 1 (fall 2): exactly 1 ours, sent once.
        const Out two = run(events, 3, 2, 1, 1, true);
        CHECK(two.sent == 1);
        CHECK(two.lowest >= 1);
        // Without kept_taken (the walk did not see the take): the own-hit booking, the double the fix stops.
        if (!events) {
            CHECK(run(events, 2, 1, 1, 1, false).sent >= 1);
        }
    }
}

TEST_CASE("objects: RouteLife: a hurt for a copy with a kept change goes to its Life step merged, never replayed") {
    // fix-copy-asleep-hit-doubled-0144: a copy whose steps do not run got its owner's one fall re-asked as a new
    // replayed hit every ~1.2 s (30 records, keep-ip26-skulltula-double). While a change is kept the hurt goes to
    // the Life step, taking the kept one back: one change waits, no record.
    using CoopObjects::LifeAsk;
    using CoopObjects::LifeRoute;
    using CoopObjects::RouteLife;
    using CoopObjects::TakesStaleBack;
    LifeAsk a;
    a.native = true;
    a.replay_on = true;
    a.has_player = true;
    a.step_seen = true;
    a.has_component = true;
    a.hurt = 1;
    a.life = 1;
    a.old = 2;
    a.replay_seen = false;
    CHECK_FALSE(TakesStaleBack(a));
    CHECK(RouteLife(a).route == LifeRoute::replay);  // (awake: replayed, as before)
    a.kept = true;
    CHECK(TakesStaleBack(a));
    a.stale = 1;  // (the kept fall, taken back)
    auto r = RouteLife(a);
    CHECK(r.route == LifeRoute::step);
    CHECK(r.amount == 1);  // its read life to the owner's: the kept fall is in it, not added twice
    CHECK(r.tied);         // (our earlier replay still waits: dropped if it lands, withdrawn if this is taken)
    a.replay_seen = true;
    CHECK_FALSE(RouteLife(a).tied);
    // The owner's kill while kept (2 -> 0): the whole fall, once (the :2243 merge).
    a.hurt = 2;
    a.life = 0;
    CHECK(RouteLife(a).amount == 2);
    // A heal or raise while kept: its own route (kept is about hurts).
    LifeAsk heal = a;
    heal.hurt = 0;
    heal.heal = true;
    heal.life = 3;
    CHECK(RouteLife(heal).route == LifeRoute::step);
    CHECK(RouteLife(heal).amount == -1);
    // A pot: no kept change is ever made for it (StaleGivenFate write); a hurt is written as before.
    LifeAsk pot = a;
    pot.native = false;
    pot.kept = false;
    pot.replay_on = false;
    pot.stale = 0;
    CHECK(RouteLife(pot).route == LifeRoute::step);
}

TEST_CASE("objects: 30 owner samples of one fall on a sleeping copy: one replay, one change waits") {
    // fix-copy-asleep-hit-doubled-0144: as WriteLife on the copy (keep-ip26-skulltula-double, A 75243..76416):
    // each owner sample asks the hurt again (owner 1 < copy 2), its end 400 ms later gives the fall tied, 250 ms
    // later it is kept (StaleGivenFate).
    using CoopActorEvents::kNoHitId;
    using CoopObjects::GivenFate;
    using CoopObjects::LifeAsk;
    using CoopObjects::LifeRoute;
    using CoopObjects::RouteLife;
    using CoopObjects::StaleGivenFate;
    using CoopObjects::TakesStaleBack;
    static CoopActorEvents::LifeTable table;
    constexpr std::uint64_t kLife = 0x980;
    std::uint32_t replayed = kNoHitId;
    std::uint32_t next = 0x1001;
    std::size_t replays = 0;
    bool kept = false;
    const auto ask = [&](std::int32_t hurt) {
        LifeAsk a;
        a.native = true;
        a.replay_on = true;
        a.has_player = true;
        a.step_seen = true;
        a.has_component = true;
        a.hurt = hurt;
        a.life = 1;
        a.old = 2;
        a.replay_seen = replayed == kNoHitId;
        a.kept = kept;
        if (TakesStaleBack(a)) {
            a.stale = table.Take(kLife);
        }
        const auto r = RouteLife(a);
        if (r.route == LifeRoute::replay) {
            replayed = next++;
            ++replays;
        } else if (r.route == LifeRoute::step) {
            CHECK(table.Give(kLife, r.amount, hurt <= 0, r.tied ? replayed : kNoHitId));
        }
    };
    for (int sample = 0; sample < 30; ++sample) {
        ask(1);  // the owner's sample: the hurt of 1
        ask(0);  // its end: the life to reach, to the Life step
        if (StaleGivenFate({true, true, true, table.Pending(kLife), true}) == GivenFate::keep) {
            kept = true;
        }
    }
    CHECK(replays == 1);
    CHECK(table.Pending(kLife) == 1);
    table.Take(kLife);
}

TEST_CASE("objects: a test hit its Life step does not run for says so once, and when taken (fix-owner-hit-not-taken-0144)") {
    // ip28 B 11139-11141 + 16256-16259: 'test hit' on A's hanging Skulltula ('CeilingWait', 17.5 m above B's Link),
    // given to the Life step, never taken; a second hit summed into it (1, then 2). ip26 B 46401-46404: taken in a walk.
    using CoopObjects::TestHitSay;
    using CoopObjects::TestHitWatch;
    static CoopActorEvents::LifeTable table;
    constexpr std::uint64_t kLife = 0xa00;
    constexpr std::uint64_t kActor = 0x1050d5ff00;
    constexpr std::uint64_t kMs = 1000;
    const std::array<std::uint64_t, 3> stamp{1, 2, 3};
    bool here = true;
    TestHitWatch watch;
    const auto walk = [&](std::uint64_t t_ms) {
        return watch.Walk(t_ms * kMs, [&](const CoopObjects::TestHitEntry&) { return here; },
                          [&](std::uint64_t c) { return table.Pending(c); });
    };
    const auto hit = [&](std::uint64_t t_ms, std::int32_t amount) {
        const std::int32_t stale = table.Take(kLife);  // (as WriteLife: the waiting give taken back and summed)
        REQUIRE(table.Give(kLife, amount + stale, false, CoopActorEvents::kNoHitId));
        watch.Given(kLife, kActor, stamp, t_ms * kMs, table.Pending(kLife), false);
    };
    // ip28: give 1 at t0, no step.
    hit(0, 1);
    CHECK(walk(100).empty());
    auto said = walk(250);
    REQUIRE(said.size() == 1);
    CHECK(said[0].say == TestHitSay::not_run);
    CHECK(said[0].entry.amount == 1);
    CHECK(said[0].waited_us == 250 * kMs);
    CHECK(walk(300).empty());
    CHECK(walk(60'000).empty());  // (once per entry)
    // The second hit while it waits: one entry, amount 2, no second line.
    hit(134'000, 1);
    REQUIRE(watch.Entries().size() == 1);
    CHECK(watch.Entries()[0].amount == 2);
    CHECK(walk(134'300).empty());
    // Its step runs at last: taken (once), entry dropped.
    CHECK(table.Take(kLife) == 2);
    said = walk(140'000);
    REQUIRE(said.size() == 1);
    CHECK(said[0].say == TestHitSay::taken);
    CHECK(said[0].waited_us == 140'000 * kMs);
    CHECK(watch.Entries().empty());
    CHECK(walk(141'000).empty());

    // ip26: given, taken before its wait ends: only 'taken'.
    hit(0, 1);
    CHECK(walk(16).empty());
    table.Take(kLife);
    said = walk(33);
    REQUIRE(said.size() == 1);
    CHECK(said[0].say == TestHitSay::taken);
    CHECK(walk(400).empty());

    // Actor gone (off the walk, another stamp or component): dropped, nothing said.
    hit(0, 1);
    here = false;
    CHECK(walk(300).empty());
    CHECK(watch.Entries().empty());
    here = true;
    table.Take(kLife);

    // A refused give is forgotten; a new scene clears all.
    hit(0, 1);
    watch.Forget(kLife);
    CHECK(watch.Entries().empty());
    hit(0, 1);
    watch.Clear();
    CHECK(walk(300).empty());
    table.Take(kLife);
}

TEST_CASE("objects: NativeOnlyName: enemies, bosses and unknown names are never written") {
    CHECK(CoopObjects::NativeOnlyName("Enemy_Stalchild"));
    CHECK(CoopObjects::NativeOnlyName("Enemy_DungeonBoss_Goma"));
    CHECK(CoopObjects::NativeOnlyName("?"));
    CHECK(CoopObjects::NativeOnlyName(""));
    CHECK_FALSE(CoopObjects::NativeOnlyName("Obj_Pot_A_01"));
    CHECK_FALSE(CoopObjects::NativeOnlyName("Animal_Cucco"));
}

TEST_CASE("objects: a hurt not taken on a copy, or one that leaves life, says nobody dead") {
    Sync sync;
    sync.SetHurt(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 3), Enemy(0x200, 0x22, 3, 5.0f)});
    Own(sync, *sync.IdOf(0x100), 1);
    Own(sync, *sync.IdOf(0x200), 2);
    proto::Damage d;
    d.player_number = 2;
    d.id = *sync.IdOf(0x100);
    d.amount = 1;  // 3 -> 2: not a kill
    sync.Receive(d);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 3), Enemy(0x200, 0x22, 3, 5.0f)});
    const auto step = Tick(sync, 430 * kMs, {Enemy(0x100, 0x11, 3), Enemy(0x200, 0x22, 3, 5.0f)});
    CHECK(All<proto::ObjectRemove>(step).empty());
    Tick(sync, 4000 * kMs, {Enemy(0x100, 0x11, 2), Enemy(0x200, 0x22, 3, 5.0f)});
    CHECK(sync.Removes().empty());
}

TEST_CASE("objects: with hurt off, a DAMAGE that takes our enemy to 0 says it dead at once") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 1, 0.0f, "Enemy_Skullwalltula")});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1, 2);
    proto::Damage d;
    d.player_number = 2;
    d.id = id;
    d.amount = 1;
    sync.Receive(d);
    const auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 1, 0.0f, "Enemy_Skullwalltula")});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 0);
    const auto removes = All<proto::ObjectRemove>(step);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].epoch == 2);
    // Its own death takes it: no second remove.
    Tick(sync, 100 * kMs, {});
    CHECK(All<proto::ObjectRemove>(Tick(sync, 200 * kMs, {})).empty());
}

TEST_CASE("objects: a pickup another game took is removed here") {
    Sync sync;
    Seen token;
    token.address = 0x300;
    token.name = "Obj_RupeeToken";
    token.hash = 0x6a8d9b2373d08fc9;
    token.position = {5.0f, 2.0f, 1.0f};
    CHECK_FALSE(sync.Taken(token.hash));
    Tick(sync, 0, {token, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());

    // The flag watcher wrote its key for another player (Take); a key never
    // written here (0x77) is not taken.
    sync.Take(token.hash);
    Tick(sync, 10 * kMs, {token, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Taken(token.hash));
    CHECK_FALSE(sync.Taken(0x77));
    CHECK(sync.Removes() == std::vector<std::uint64_t>{0x300});
    const auto notes = sync.TakeNotes();
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].find("removed here") != std::string::npos);

    Tick(sync, 20 * kMs, {token, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes() == std::vector<std::uint64_t>{0x300});
    // Gone from the list: nothing more to remove.
    Tick(sync, 30 * kMs, {Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
}

TEST_CASE("objects: a Gold Skulltula whose key the save already holds is removed (issue 89)") {
    // The game makes a placement's actor from its key as the scene loads and
    // never looks again (docs/items.md, "the loaded Skulltula stays"), so an
    // actor it has just made for an already-true key is deleted as the walk
    // sees it: the keys the save holds are fed to Take (Objects::Share).
    Sync sync;
    Seen skulltula;
    skulltula.address = 0x900;
    skulltula.name = "Enemy_Skulltula_Gold";
    skulltula.hash = 0x2df265292516bdf0;
    skulltula.position = {3.0f, 0.0f, 4.0f};
    CHECK(CoopObjects::RemovedWhenTaken(skulltula.name));
    Tick(sync, 0, {skulltula, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());

    // key was true in the save, key + 2 as well (a placement is both)
    sync.Take(0x2df265292516bdf0);
    sync.Take(0x2df265292516bdf0 + 2);
    Tick(sync, 10 * kMs, {skulltula, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Taken(0x2df265292516bdf0));
    CHECK(sync.Taken(0x2df265292516bdf0 + 2));
    CHECK(sync.Removes() == std::vector<std::uint64_t>{0x900});
}

TEST_CASE("objects: a chest opened elsewhere is shown open here, never removed (issue 195)") {
    Sync sync;
    Seen chest;
    chest.address = 0x500;
    chest.name = "Obj_TBox_A_01";
    chest.hash = 0x3c5bb811b4cf54dd;
    chest.position = {1.0f, 0.0f, 1.0f};
    chest.animation = proto::Animation{"CloseWait", 0.0f, 1.0f};
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    // Collect lists a chest only once its key is taken: the walk of the Tick
    // that brings the take does not have it yet, the next one does.
    sync.Take(chest.hash);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    Tick(sync, 20 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    // Its own open idle is played on it, only over its closed idle.
    std::vector<PlayWish> plays;
    sync.Plays(30 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].address == 0x500);
    // deku-visuals-b: first its own opening (the lid), only over its closed idle.
    CHECK(plays[0].name == "FrontOpenSmall");
    CHECK(plays[0].only_over == "Close");
    chest.animation->name = "OpenWait";
    Tick(sync, 100 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    // Its AI puts its closed idle back for a walk: still never removed.
    chest.animation->name = "CloseWait";
    Tick(sync, 4000 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    Tick(sync, 9000 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    bool shows = false;
    for (const auto& n : sync.TakeNotes()) shows |= n.find("shows open here") != std::string::npos;
    CHECK(shows);
    // The room loads again in the same scene (a new actor): the game made it
    // open, knowing the flag. Left alone, and nothing is played on it.
    chest.address = 0x600;
    chest.animation->name = "OpenWait";
    Tick(sync, 9100 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    plays.clear();
    sync.Plays(9110 * kMs, plays);
    CHECK(plays.empty());
    // Another scene and back: the take is forgotten, nothing goes.
    Tick(sync, 9200 * kMs, {}, 1, "Other");
    CHECK_FALSE(sync.Taken(chest.hash));
    chest.address = 0x700;
    Tick(sync, 9300 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
}

namespace {

Seen Chest(std::uint64_t address, std::uint64_t hash = 0x3c5bb811b4cf54dd) {
    Seen chest;
    chest.address = address;
    chest.name = "Obj_TBox_A_01";
    chest.hash = hash;
    chest.position = {1.0f, 0.0f, 1.0f};
    return chest;
}

} // namespace

TEST_CASE("objects: keys written while no walk ran remove nothing (title, save load, join snapshot)") {
    // Before the first Tick of the run.
    Sync sync;
    sync.Take(0x3c5bb811b4cf54dd);
    Tick(sync, 0, {Chest(0x500), Enemy(0x100, 0x11, 2)});
    Tick(sync, 10 * kMs, {Chest(0x500), Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    CHECK_FALSE(sync.Taken(0x3c5bb811b4cf54dd));

    // After a pause of the walks (a load of the same scene): dropped too.
    sync.Take(0x3c5bb811b4cf54dd);
    Tick(sync, 3000 * kMs, {Chest(0x600), Enemy(0x100, 0x11, 2)});
    Tick(sync, 3010 * kMs, {Chest(0x600), Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());

    // Across a scene change: the next scene's chest was made knowing the key.
    sync.Take(0x3c5bb811b4cf54dd);
    Tick(sync, 3020 * kMs, {Chest(0x700), Enemy(0x200, 0x22, 2)}, 1, "Other");
    Tick(sync, 3030 * kMs, {Chest(0x700), Enemy(0x200, 0x22, 2)}, 1, "Other");
    CHECK(sync.Removes().empty());

    // While the walks run, a take still removes the chest loaded then.
    sync.Take(0x3c5bb811b4cf54dd);
    Tick(sync, 3040 * kMs, {Enemy(0x200, 0x22, 2)}, 1, "Other");
    Tick(sync, 3050 * kMs, {Chest(0x700), Enemy(0x200, 0x22, 2)}, 1, "Other");
    CHECK(sync.Removes().empty());  // shown open: its open idle is played
    // It never shows open (no animation here): left closed, never removed (chest-lid-b, #195).
    for (std::uint64_t t = 3500; t <= 9500; t += 500) {
        Tick(sync, t * kMs, {Chest(0x700), Enemy(0x200, 0x22, 2)}, 1, "Other");
    }
    CHECK(sync.Removes().empty());
}

TEST_CASE("objects: a chest opened elsewhere that shows open stays, open (issues 87, 195)") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    sync.Take(0x3c5bb811b4cf54dd);
    Seen chest = Chest(0x500);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    // Its own AI read the shared opened flag and plays the opened pose.
    chest.animation = proto::Animation{};
    chest.animation->name = "OpenWait";
    Tick(sync, 600 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    Tick(sync, 2000 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    bool said = false;
    for (const auto& n : sync.TakeNotes()) {
        said |= n.find("shows open here") != std::string::npos;
    }
    CHECK(said);
    // Still closed after the wait: left closed, never removed (chest-lid-b, #195).
    Seen closed = Chest(0x600, 0x77);
    closed.animation = proto::Animation{};
    closed.animation->name = "CloseWait";
    sync.Take(0x77);
    Tick(sync, 2010 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    Tick(sync, 2020 * kMs, {chest, closed, Enemy(0x100, 0x11, 2)});
    Tick(sync, 3600 * kMs, {chest, closed, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    // Its open idle never took (still closed kChestShowFailUs after): left closed.
    for (std::uint64_t t = 4000; t <= 9000; t += 500) {
        Tick(sync, t * kMs, {chest, closed, Enemy(0x100, 0x11, 2)});
    }
    CHECK(sync.Removes().empty());
    bool failed = false;
    for (const auto& n : sync.TakeNotes()) failed |= n.find("could not be shown open here, left closed") != std::string::npos;
    CHECK(failed);
}

TEST_CASE("objects: a pickup beside our Link is not removed (we may be taking it too)") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    sync.SetPlayer(proto::Vec3{1.5f, 0.0f, 1.0f});  // 0.5 m from it
    Seen heart = Chest(0x500);
    heart.name = "Obj_Heart_Piece";
    sync.Take(heart.hash);
    Tick(sync, 10 * kMs, {heart, Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {heart, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    bool said = false;
    for (const auto& n : sync.TakeNotes()) said |= n.find("our Link is beside it") != std::string::npos;
    CHECK(said);
    // Walking away later does not remove it: the bind window is over.
    sync.SetPlayer(proto::Vec3{20.0f, 0.0f, 1.0f});
    Tick(sync, 30 * kMs, {heart, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    // Another of the same kind far away, in the window: removed at once.
    Seen far = heart;
    far.address = 0x900;
    far.hash = 0x1111;
    sync.Take(0x1111);
    Tick(sync, 40 * kMs, {far, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes() == std::vector<std::uint64_t>{0x900});
}

TEST_CASE("objects: a chest beside our Link is shown open too, never removed (issue 195)") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    sync.SetPlayer(proto::Vec3{1.5f, 0.0f, 1.0f});  // 0.5 m from the chests
    // Closed beside our Link: shown open (the old rule removed it at once, and
    // Alex saw the chest vanish).
    Seen closed = Chest(0x500);
    closed.animation = proto::Animation{"CloseWait", 0.0f, 1.0f};
    sync.Take(0x3c5bb811b4cf54dd);
    Tick(sync, 10 * kMs, {closed, Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {closed, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    std::vector<PlayWish> plays;
    sync.Plays(25 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].address == 0x500);
    sync.TakeNotes();
    // Ours started opening just before the other's flag came (both at once):
    // its animation changed to "Open" with our Link beside it. It stays, and
    // the log says its content may count twice.
    Seen opening = Chest(0x600, 0x2222);
    opening.animation = proto::Animation{"CloseWait", 0.0f, 1.0f};
    Tick(sync, 25 * kMs, {opening, Enemy(0x100, 0x11, 2)});
    opening.animation = proto::Animation{"Open", 0.0f, 1.0f};
    Tick(sync, 28 * kMs, {opening, Enemy(0x100, 0x11, 2)});
    sync.Take(0x2222);
    Tick(sync, 30 * kMs, {opening, Enemy(0x100, 0x11, 2)});
    Tick(sync, 40 * kMs, {opening, Enemy(0x100, 0x11, 2)});
    closed.animation->name = "OpenWait";
    Tick(sync, 2000 * kMs, {closed, opening, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    bool said = false;
    for (const auto& n : sync.TakeNotes()) said |= n.find("at once") != std::string::npos;
    CHECK(said);
}

TEST_CASE("objects: a chest made open is never removed when its flag comes (issue 195)") {
    // B never touched the chest; it was made open ("OpenWait") and has not
    // changed since (the old rule removed it: a vanished open chest).
    for (const bool beside : {false, true}) {
        Sync sync;
        sync.SetPlayer(beside ? proto::Vec3{1.5f, 0.0f, 1.0f} : proto::Vec3{20.0f, 0.0f, 1.0f});
        Seen chest = Chest(0x500);
        chest.animation = proto::Animation{"OpenWait", 0.0f, 1.0f};
        Tick(sync, 0, {chest, Enemy(0x100, 0x11, 2)});
        Tick(sync, 5000 * kMs, {chest, Enemy(0x100, 0x11, 2)});
        sync.Take(chest.hash);
        Tick(sync, 5010 * kMs, {chest, Enemy(0x100, 0x11, 2)});
        Tick(sync, 5020 * kMs, {chest, Enemy(0x100, 0x11, 2)});
        Tick(sync, 9000 * kMs, {chest, Enemy(0x100, 0x11, 2)});
        CHECK(sync.Removes().empty());
        std::vector<PlayWish> plays;
        sync.Plays(9010 * kMs, plays);
        CHECK(plays.empty());
        bool already = false;
        for (const auto& n : sync.TakeNotes()) {
            CHECK(n.find("at once") == std::string::npos);
            already |= n.find("already shows open here") != std::string::npos;
        }
        CHECK(already);
    }
}

TEST_CASE("objects: an already open chest's log says how long it read OpenWait and if it was closed (row 35)") {
    // chest-late-b: Bean Seller's 0.11.0 log had 'already shows open here'
    // for chests the player saw closed; the note now tells the two cases apart.
    Sync sync;
    sync.SetPlayer(proto::Vec3{20.0f, 0.0f, 1.0f});
    Seen made = Chest(0x500, 0x1111);
    made.animation = proto::Animation{"OpenWait", 0.0f, 1.0f};
    Seen changed = Chest(0x600, 0x2222);
    changed.animation = proto::Animation{"CloseWait", 0.0f, 1.0f};
    Tick(sync, 0, {made, changed, Enemy(0x100, 0x11, 2)});
    changed.animation = proto::Animation{"OpenWait", 0.0f, 1.0f};
    Tick(sync, 1000 * kMs, {made, changed, Enemy(0x100, 0x11, 2)});
    for (std::uint64_t t = 2000; t <= 5000; t += 1000) Tick(sync, t * kMs, {made, changed, Enemy(0x100, 0x11, 2)});
    sync.TakeNotes();
    sync.Take(0x1111);
    sync.Take(0x2222);
    Tick(sync, 6000 * kMs, {made, changed, Enemy(0x100, 0x11, 2)});
    Tick(sync, 6010 * kMs, {made, changed, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    std::vector<PlayWish> plays;
    sync.Plays(6020 * kMs, plays);
    CHECK(plays.empty());
    bool first = false;
    bool later = false;
    for (const auto& n : sync.TakeNotes()) {
        if (n.find("already shows open here") == std::string::npos) continue;
        first |= n.find("open idle since first seen") != std::string::npos &&
                 n.find("closed here before") == std::string::npos;
        later |= n.find("open idle for 5.0 s, closed here before") != std::string::npos;
        CHECK(n.find("m away") != std::string::npos);
    }
    CHECK(first);
    CHECK(later);
}

TEST_CASE("objects: a chest away from our Link that starts opening as the flag comes shows open (issue 87)") {
    Sync sync;
    sync.SetPlayer(proto::Vec3{20.0f, 0.0f, 1.0f});
    Seen chest = Chest(0x500);
    chest.animation = proto::Animation{"OpenWait", 0.0f, 1.0f};
    Tick(sync, 0, {chest, Enemy(0x100, 0x11, 2)});
    // Its AI read the shared opened flag a frame before the key's take.
    chest.animation = proto::Animation{"Open", 0.0f, 1.0f};
    Tick(sync, 1000 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    sync.Take(chest.hash);
    Tick(sync, 1010 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    Tick(sync, 1020 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    Tick(sync, 4000 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    bool shows = false;
    bool at_once = false;
    for (const auto& n : sync.TakeNotes()) {
        shows |= n.find("shows open here") != std::string::npos;
        at_once |= n.find("at once") != std::string::npos;
    }
    CHECK(shows);
    CHECK_FALSE(at_once);
}

TEST_CASE("objects: our Link opening a chest shown open is not fought, and logged (issue 195)") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    sync.SetPlayer(proto::Vec3{20.0f, 0.0f, 1.0f});  // far
    Seen chest = Chest(0x500);
    chest.animation = proto::Animation{"CloseWait", 0.0f, 1.0f};
    sync.Take(0x3c5bb811b4cf54dd);
    Tick(sync, 10 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    chest.animation->name = "OpenWait";
    Tick(sync, 100 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    // Our Link walks up and opens it anyway (its AI's own opening).
    sync.SetPlayer(proto::Vec3{2.0f, 0.0f, 1.0f});
    chest.animation->name = "Open";
    Tick(sync, 500 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    Tick(sync, 9000 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    std::vector<PlayWish> plays;
    sync.Plays(9010 * kMs, plays);
    CHECK(plays.empty());  // no longer played over its own animation
    bool again = false;
    for (const auto& n : sync.TakeNotes()) again |= n.find("opened here too") != std::string::npos;
    CHECK(again);
    CHECK(sync.ChestsOpenedTwice() == 1);
}

TEST_CASE("objects: a chest's show-open clock waits while its play is held in an event (chest-sync-2 review)") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    Seen chest = Chest(0x500);
    chest.animation = proto::Animation{"CloseWait", 0.0f, 1.0f};
    sync.Take(chest.hash);
    Tick(sync, 10 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    // Our Link is in a long event beside it: CoopGuard holds the play.
    for (std::uint64_t t = 500; t <= 8000; t += 500) {
        sync.ChestPlayHeld(0x500, t * kMs);
        sync.ChestPlayHeld(0x999, t * kMs);  // not a chest shown open: ignored
        Tick(sync, t * kMs + 1, {chest, Enemy(0x100, 0x11, 2)});
        CHECK(sync.Removes().empty());
    }
    // The event ends and the play is sent: it shows open, never removed.
    chest.animation->name = "OpenWait";
    Tick(sync, 8100 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    // Its AI puts the closed idle back: kept, and the flicker is logged.
    chest.animation->name = "CloseWait";
    Tick(sync, 8200 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    Tick(sync, 20000 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    bool flicker = false;
    bool removed = false;
    for (const auto& n : sync.TakeNotes()) {
        flicker |= n.find("the lid may flicker") != std::string::npos;
        removed |= n.find("removed") != std::string::npos;
    }
    CHECK(flicker);
    CHECK_FALSE(removed);
    CHECK(sync.ChestsOpenedTwice() == 0);
}

TEST_CASE("objects: a second take of a key does not start the chest's wait again") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    sync.Take(0x3c5bb811b4cf54dd);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {Chest(0x500), Enemy(0x100, 0x11, 2)});
    sync.Take(0x3c5bb811b4cf54dd);  // the same chest's other flag, later
    Tick(sync, 1000 * kMs, {Chest(0x500), Enemy(0x100, 0x11, 2)});
    Tick(sync, 3000 * kMs, {Chest(0x500), Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    // Never shown open: left closed, never removed (chest-lid-b, #195).
    for (std::uint64_t t = 3500; t <= 8000; t += 500) {
        Tick(sync, t * kMs, {Chest(0x500), Enemy(0x100, 0x11, 2)});
    }
    CHECK(sync.Removes().empty());
}

TEST_CASE("objects: a lid that does not take gives the open idle its own full try (clock restarted)") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    sync.Take(0x3c5bb811b4cf54dd);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {Chest(0x500), Enemy(0x100, 0x11, 2)});  // first play: the lid's command
    // No animation here: the lid gives up at the 1500 ms walk; the open idle's 3 s count from there.
    const auto gave_up = [&](std::uint64_t until) {
        bool said = false;
        for (std::uint64_t t = 500; t <= until; t += 500) {
            Tick(sync, t * kMs, {Chest(0x500), Enemy(0x100, 0x11, 2)});
            for (const auto& n : sync.TakeNotes()) said |= n.find("could not be shown open here") != std::string::npos;
        }
        return said;
    };
    CHECK_FALSE(gave_up(4000));  // the old clock (from 20 ms) gave up at 3500
    bool said = false;
    Tick(sync, 4500 * kMs, {Chest(0x500), Enemy(0x100, 0x11, 2)});
    for (const auto& n : sync.TakeNotes()) said |= n.find("could not be shown open here") != std::string::npos;
    CHECK(said);
    CHECK(sync.Removes().empty());
}

TEST_CASE("objects: a late OpenWait after the give-up is shown open, not opened twice (no take-back)") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    sync.SetPlayer(proto::Vec3{1.5f, 0.0f, 1.0f});  // beside it
    Seen chest = Chest(0x500);
    sync.Take(chest.hash);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    for (std::uint64_t t = 500; t <= 6000; t += 500) {
        Tick(sync, t * kMs, {chest, Enemy(0x100, 0x11, 2)});
    }
    // Our own play takes late.
    chest.animation = proto::Animation{};
    chest.animation->name = "OpenWait";
    Tick(sync, 6500 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    Tick(sync, 7000 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    CHECK(sync.ChestsOpenedTwice() == 0);
    bool late = false;
    for (const auto& n : sync.TakeNotes()) late |= n.find("shows open here (late)") != std::string::npos;
    CHECK(late);
    CHECK(sync.Removes().empty());
}

TEST_CASE("objects: a chest left closed, then opened here beside our Link, counts as opened twice") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    sync.SetPlayer(proto::Vec3{1.5f, 0.0f, 1.0f});
    Seen chest = Chest(0x500);
    sync.Take(chest.hash);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    for (std::uint64_t t = 500; t <= 9500; t += 500) {
        Tick(sync, t * kMs, {chest, Enemy(0x100, 0x11, 2)});
    }
    bool left = false;
    for (const auto& n : sync.TakeNotes()) left |= n.find("left closed") != std::string::npos;
    CHECK(left);
    CHECK(sync.ChestsOpenedTwice() == 0);
    // Our Link opens it: its own AI plays the opening.
    chest.animation = proto::Animation{};
    chest.animation->name = "FrontOpenSmall";
    Tick(sync, 9600 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    Tick(sync, 9700 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    CHECK(sync.ChestsOpenedTwice() == 1);
    CHECK(sync.Removes().empty());
}

TEST_CASE("objects: a take for a chest not loaded removes nothing that loads later") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    sync.Take(0x1234);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 2)});
    Seen chest;
    chest.address = 0x800;
    chest.name = "Obj_TBox_A_01";
    chest.hash = 0x1234;
    Tick(sync, 30 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    sync.Take(0);  // no placement: ignored
    Tick(sync, 40 * kMs, {Enemy(0x100, 0x11, 2)});
    CHECK_FALSE(sync.Taken(0));
}

TEST_CASE("objects: the owner sends its enemy's animation, a copy is asked to play it") {
    Sync owner;
    Seen e = Enemy(0x100, 0x11, 2);
    e.animation = proto::Animation{"Wait", 3.0f, 1.0f};
    Tick(owner, 0, {e});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1);
    auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
    REQUIRE(samples.size() == 1);
    REQUIRE(samples[0].state.animation);
    CHECK(samples[0].state.animation->name == "Wait");
    // A new animation alone is a change worth a sample.
    e.animation = proto::Animation{"Damage", 0.0f, 1.0f};
    samples = All<proto::ObjectSample>(Tick(owner, 70 * kMs, {e}));
    REQUIRE(samples.size() == 1);
    CHECK(samples[0].state.animation->name == "Damage");

    Sync copy;
    Seen c = Enemy(0x200, 0x11, 2);
    c.animation = proto::Animation{"Walk", 0.0f, 1.0f};
    Tick(copy, 0, {c});
    Own(copy, id, 1);
    proto::ObjectSample s = samples[0];
    s.player_number = 1;
    s.state.time = {1000 * kMs, 1};
    copy.Receive(s);
    Tick(copy, 1010 * kMs, {c}, 2);
    std::vector<CoopObjects::PlayWish> plays;
    copy.Plays(1020 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].address == 0x200);
    CHECK(plays[0].name == "Damage");
    // Still asked once it shows it: the mover compares names every game
    // frame, so the copy's own AI cannot keep its own animation.
    c.animation = proto::Animation{"Damage", 2.0f, 1.0f};
    Tick(copy, 1040 * kMs, {c}, 2);
    plays.clear();
    copy.Plays(1050 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Damage");
    CHECK(plays[0].sample == 1000 * kMs);
}

TEST_CASE("objects: a copy's animation frame follows the owner's, shown 100 ms late") {
    using CoopObjects::FrameAfter;
    CHECK(FrameAfter(10.0f, 1.0f, 0) == doctest::Approx(10.0f));
    CHECK(FrameAfter(10.0f, 2.0f, 100'000) == doctest::Approx(16.0f));
    CHECK(FrameAfter(1.0f, 1.0f, -100'000) == doctest::Approx(0.0f));  // never below 0

    Sync owner;
    Seen e = Enemy(0x100, 0x11, 2);
    e.animation = proto::Animation{"Lifted", 10.0f, 2.0f};
    Tick(owner, 0, {e});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1);
    auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
    REQUIRE(samples.size() == 1);

    Sync copy;
    Seen c = Enemy(0x200, 0x11, 2);
    Tick(copy, 0, {c});
    Own(copy, id, 1);
    proto::ObjectSample s = samples[0];
    s.player_number = 1;
    s.state.time = {1000 * kMs, 1};
    copy.Receive(s);
    Tick(copy, 1010 * kMs, {c}, 2);
    std::vector<CoopObjects::PlayWish> plays;
    // 200 ms after the sample, shown 100 ms late: 100 ms of playback at rate 2.
    copy.Plays(1200 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].frame == doctest::Approx(16.0f));
    CHECK(plays[0].rate == doctest::Approx(2.0f));
    // Long after: no further ahead than a pose extrapolates (150 ms).
    plays.clear();
    copy.Plays(2000 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].frame == doctest::Approx(19.0f));
}

TEST_CASE("objects: enemies, townspeople, bosses and their parts go by the playing frame (enemy-anim-b, boss-copy-smooth)") {
    using CoopObjects::PlaysByFrame;
    CHECK(PlaysByFrame("Enemy_Scrub_Deku_Leaf"));
    CHECK(PlaysByFrame("Enemy_Skulltula"));
    CHECK(PlaysByFrame("Npc_Hylia_030_Child"));
    // design-boss-copy-smooth-0151 P1: every boss, part and mini-boss (before: +0xe8, seeked on every sample).
    for (const char* boss : {"Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_Dodongo",
                             "Enemy_DungeonBoss_Dodongo_Attention_RollingCenter", "Enemy_DungeonBoss_Barinade",
                             "Enemy_DungeonBoss_Barinade_Arm", "Enemy_DungeonBoss_Barinade_Jellyfish",
                             "Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Morpha_Tentacle",
                             "Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_LeftHand",
                             "Enemy_DungeonBoss_BongoBongo_RightHand", "Enemy_MiddleBoss_Dodongo", "Enemy_DeadHand"}) {
        CHECK_MESSAGE(CoopObjects::IsBossOrPart(boss), boss);
        CHECK_MESSAGE(PlaysByFrame(boss), boss);
    }
    CHECK_FALSE(PlaysByFrame("Obj_Plant_Grass_A_01"));
    CHECK(PlaysByFrame("Animal_Cucco_CatchCucco"));  // row 386
}

namespace {
// An owner's sample of an enemy with this animation, as the copy gets it.
proto::ObjectSample EnemySample(const proto::ObjectId& id, std::uint64_t at, const std::string& anim,
                                float frame) {
    proto::ObjectSample s;
    s.id = id;
    s.player_number = 1;
    s.state.time = {at, 1};
    s.state.position = proto::Vec3{0.0f, 0.0f, 0.0f};
    s.state.animation = proto::Animation{anim, frame, 1.0f};
    return s;
}

bool Said(Sync& sync, std::string_view part);  // (defined further down)

// The copy's walk at `now` (as player 2), then what it asks the mover to play.
std::vector<CoopObjects::PlayWish> EnemyPlays(Sync& copy, std::uint64_t now, const std::string& name) {
    Tick(copy, now, {Enemy(0x200, 0x11, 2, 0.0f, name)}, 2);
    std::vector<CoopObjects::PlayWish> plays;
    copy.Plays(now, plays);
    return plays;
}
} // namespace

TEST_CASE("objects: an enemy copy gets the owner's new animation once, near its start, run as the owner runs it") {
    const std::string name = "Enemy_Scrub_Deku_Leaf";
    Sync owner;
    Tick(owner, 0, {Enemy(0x100, 0x11, 2, 0.0f, name)});
    const proto::ObjectId id = *owner.IdOf(0x100);

    Sync copy;
    Seen c = Enemy(0x200, 0x11, 2, 0.0f, name);
    c.animation = proto::Animation{"Wait", 40.0f, 1.0f};
    Tick(copy, 0, {c}, 2);
    Own(copy, id, 1);

    // The owner starts "Appear": its first sample shows playing frame 1.
    copy.Receive(EnemySample(id, 1000 * kMs, "Appear", 1.0f));
    auto plays = EnemyPlays(copy, 1000 * kMs, name);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Appear");
    CHECK(plays[0].play_frame);
    CHECK_FALSE(plays[0].alias);  // an enemy's own wake must show (issue 157)
    // Shown 100 ms late: at its start, not 8 to 15 frames in.
    CHECK(plays[0].frame == doctest::Approx(0.0f));

    // The next sample of the same animation: the same name and sample-led
    // frame (the mover plays a name only when the copy shows another, and
    // sets the frame only when it is off by more than its slack).
    copy.Receive(EnemySample(id, 1050 * kMs, "Appear", 4.0f));
    plays = EnemyPlays(copy, 1150 * kMs, name);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Appear");
    CHECK(plays[0].sample == 1050 * kMs);
    // 3 frames in 50 ms (1.5 game frames): the owner runs it at 2.
    CHECK(plays[0].run == doctest::Approx(2.0f));
    CHECK(plays[0].frame == doctest::Approx(4.0f));

    // A loop: the owner's "Wait" climbs to 20 and starts again; the copy's
    // frame stays inside that loop.
    copy.Receive(EnemySample(id, 1100 * kMs, "Wait", 18.0f));
    copy.Receive(EnemySample(id, 1150 * kMs, "Wait", 20.0f));
    copy.Receive(EnemySample(id, 1200 * kMs, "Wait", 1.0f));
    plays = EnemyPlays(copy, 1200 * kMs + 100 * kMs + 150 * kMs, name);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Wait");
    CHECK(plays[0].loop == doctest::Approx(20.0f));
    CHECK(plays[0].frame < 20.0f);
}

TEST_CASE("objects: a Cucco copy plays its owner's Lifted aliased, from its start, never a LOD stand-in (row 386)") {
    CHECK(CoopObjects::IsLodAnimation("Wait_ModelOnlyLOD"));
    CHECK(CoopObjects::IsLodAnimation("Walk_LOD"));
    CHECK_FALSE(CoopObjects::IsLodAnimation("Lifted"));
    CHECK_FALSE(CoopObjects::IsLodAnimation("_LOD"));

    const std::string name = "Animal_Cucco_CatchCucco";
    Sync owner;
    Tick(owner, 0, {Enemy(0x100, 0x11, 2, 0.0f, name)});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Sync copy;
    Seen c = Enemy(0x200, 0x11, 2, 0.0f, name);
    c.animation = proto::Animation{"Walk", 3.0f, 1.0f};
    Tick(copy, 0, {c}, 2);
    Own(copy, id, 1);

    // The owner's Link lifts it: its playing frame 1, shown 100 ms late at its start.
    copy.Receive(EnemySample(id, 1000 * kMs, "Lifted", 1.0f));
    auto plays = EnemyPlays(copy, 1000 * kMs, name);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Lifted");
    CHECK(plays[0].play_frame);  // not 8 to 15 frames in (rc4 game-out-A)
    // Aliased: the copy's own AI asking for 'Walk' every frame no longer plays over the owner's 'Lifted'.
    CHECK(plays[0].alias);
    CHECK(plays[0].frame == doctest::Approx(0.0f));

    // Far from its owner's Link the owner's game plays 'Wait_ModelOnlyLOD' as it walks: not put on the copy
    // (its own AI animates it), and the owner's next real animation is played again.
    copy.Receive(EnemySample(id, 1100 * kMs, "Wait_ModelOnlyLOD", 0.0f));
    CHECK(EnemyPlays(copy, 1150 * kMs, name).at(0).name == "Lifted");  // (its place is still there: sync all S2)
    CHECK(EnemyPlays(copy, 1210 * kMs, name).empty());
    copy.Receive(EnemySample(id, 1200 * kMs, "Walk", 2.0f));
    CHECK(EnemyPlays(copy, 1250 * kMs, name).empty());
    plays = EnemyPlays(copy, 1310 * kMs, name);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Walk");
}

TEST_CASE("objects: no enemy, townsperson or animal copy is given its owner's LOD stand-in (row 386)") {
    for (const std::string name : {"Enemy_Skulltula", "Npc_Hylia_013_Child", "Animal_Butterfly"}) {
        Sync owner;
        Tick(owner, 0, {Enemy(0x100, 0x11, 2, 0.0f, name)});
        const proto::ObjectId id = *owner.IdOf(0x100);
        Sync copy;
        Tick(copy, 0, {Enemy(0x200, 0x11, 2, 0.0f, name)}, 2);
        Own(copy, id, 1);
        copy.Receive(EnemySample(id, 1000 * kMs, "Walk_ModelOnlyLOD", 4.0f));
        CHECK_MESSAGE(EnemyPlays(copy, 1100 * kMs, name).empty(), name);
    }
}

TEST_CASE("objects: a boss copy plays every slot by its owner's playing frame, each slot in its own loop (boss-copy-smooth P1)") {
    // design-boss-copy-smooth-0151 P1. Before: slot 0 and the eye guard's slot 1 went by +0xe8 (play_frame false),
    // so the Mover set their frame whenever a new sample found it 3 frames off: 603 sets in one summary window.
    const std::string name = "Enemy_DungeonBoss_Gohma";
    Sync owner;
    Tick(owner, 0, {Enemy(0x100, 0x11, 2, 0.0f, name)});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Sync copy;
    Tick(copy, 0, {Enemy(0x200, 0x11, 2, 0.0f, name)}, 2);
    Own(copy, id, 1);
    const auto sample = [&](std::uint64_t at, float walk, float eye) {
        proto::ObjectSample s = EnemySample(id, at, "Walk", walk);
        s.state.slots = std::vector<proto::SlotAnimation>{{1, proto::Animation{"EyeGuard", eye, 1.0f}}};
        return s;
    };
    // Walk loops at 30 frames, the eye guard at 12; both run 2 frames a game frame (66 ms = 2 game frames: 4).
    copy.Receive(sample(1000 * kMs, 24.0f, 8.0f));
    copy.Receive(sample(1066 * kMs, 28.0f, 12.0f));
    copy.Receive(sample(1132 * kMs, 2.0f, 4.0f));   // both wrapped: loops 28+ and 12 learned
    copy.Receive(sample(1198 * kMs, 6.0f, 8.0f));
    const auto plays = EnemyPlays(copy, 1198 * kMs, name);
    REQUIRE(plays.size() == 2);
    const auto& body = plays[0].slot == 0 ? plays[0] : plays[1];
    const auto& eye = plays[0].slot == 0 ? plays[1] : plays[0];
    CHECK(body.name == "Walk");
    CHECK(body.play_frame);
    CHECK_FALSE(body.alias);  // a boss's own wake/stun stays visible (issue 157)
    CHECK(body.boss);
    CHECK(body.loop == doctest::Approx(28.0f));
    CHECK(body.run == doctest::Approx(2.0f).epsilon(0.05));
    CHECK(eye.slot == 1);
    CHECK(eye.name == "EyeGuard");
    CHECK(eye.play_frame);
    CHECK(eye.loop == doctest::Approx(12.0f));
    CHECK(eye.run == doctest::Approx(2.0f).epsilon(0.05));
    CHECK(eye.frame >= 0.0f);
    CHECK(eye.frame < 12.0f);
    CHECK(body.frame < 28.0f);
}

TEST_CASE("objects: a boss copy in step with its owner gets no frame set, a drift one a second (boss-copy-smooth P1)") {
    // The Mover's arithmetic (CheckCopyFrame) over Sync's own wishes: 20 samples of a looping boss walk with the
    // copy's own playback in step, then a 10-frame drift its game keeps for a second (the set lands a frame late).
    const std::string name = "Enemy_DungeonBoss_Dodongo";
    Sync owner;
    Tick(owner, 0, {Enemy(0x100, 0x11, 2, 0.0f, name)});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Sync copy;
    Tick(copy, 0, {Enemy(0x200, 0x11, 2, 0.0f, name)}, 2);
    Own(copy, id, 1);
    CoopNpcAnim::Resync resync;
    CoopNpcAnim::Resync old_rule;  // unused by a +0xe8 wish (the old path sets on every sample)
    int sets = 0;
    int old_sets = 0;
    const auto run = [&](int from, int to, float drift) {
        for (int i = from; i < to; ++i) {
            const std::uint64_t at = 1000 * kMs + static_cast<std::uint64_t>(i) * 66 * kMs;
            const float owner_frame = std::fmod(static_cast<float>(i) * 2.0f, 40.0f);
            copy.Receive(EnemySample(id, at, "Roll", owner_frame));
            const auto plays = EnemyPlays(copy, at + 100 * kMs, name);
            REQUIRE(plays.size() == 1);
            CoopObjects::PlayWish p = plays[0];
            const float want = CoopObjects::WishFrame(p, 0);
            const float copy_frame = CoopNpcAnim::Wrapped(want + drift, 40.0f);
            if (CoopObjects::CheckCopyFrame(p, 0x200, want, copy_frame, at / 1000, resync).set) {
                ++sets;
            }
            p.play_frame = false;  // 1beebb00b: a boss wish was not a play_frame one
            if (CoopObjects::CheckCopyFrame(p, 0x200, want, copy_frame, at / 1000, old_rule).set) {
                ++old_sets;
            }
        }
    };
    run(0, 25, 0.0f);  // loop of 40 learned at sample 20 (frame 40 -> 0)
    CHECK(sets == 0);
    sets = 0;
    old_sets = 0;
    run(25, 40, 10.0f);  // 15 samples (~1 s) 10 frames off
    CHECK(sets == 1);
    CHECK(old_sets == 15);
}

TEST_CASE("objects: a boss copy's wish says when its owner's play started and where its place is shown (boss-copies P0)") {
    const std::string name = "Enemy_DungeonBoss_Dodongo";
    Sync owner;
    Tick(owner, 0, {Enemy(0x100, 0x11, 2, 0.0f, name)});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Sync copy;
    Tick(copy, 0, {Enemy(0x200, 0x11, 2, 0.0f, name)}, 2);
    Own(copy, id, 1);
    copy.Receive(EnemySample(id, 1000 * kMs, "Walk", 9.0f));
    auto plays = EnemyPlays(copy, 1020 * kMs, name);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].started == 0);  // it walked before we saw it: no start to measure
    auto attack = EnemySample(id, 1066 * kMs, "Attack", 1.5f);
    attack.state.slots = std::vector<proto::SlotAnimation>{{1, proto::Animation{"Eye", 0.0f, 1.0f}}};
    copy.Receive(attack);
    attack.state.time = {1132 * kMs, 1};
    attack.state.animation->frame = 3.5f;
    copy.Receive(attack);
    // P2: the place is shown at 1052, before the attack's first sample: no slot of it plays yet.
    plays = EnemyPlays(copy, 1152 * kMs, name);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Walk");
    CHECK(plays[0].place_time == 1052 * kMs);
    plays = EnemyPlays(copy, 1170 * kMs, name);
    REQUIRE(plays.size() == 2);
    for (const auto& p : plays) {
        CHECK(p.started == 1066 * kMs);        // the first sample that told of it, not the newest
        CHECK(p.place_time == 1070 * kMs);     // the place is 100 ms late, and the play with it
    }
    CHECK(plays[0].started_age_ms == doctest::Approx(50.0f));
    // The same name played again (its count moved) is a start of its own.
    attack.state.time = {1198 * kMs, 1};
    attack.state.anim_plays = std::vector<std::uint8_t>{7, 1};
    copy.Receive(attack);
    plays = EnemyPlays(copy, 1300 * kMs, name);
    REQUIRE(!plays.empty());
    CHECK(plays[0].started == 1198 * kMs);
    // N3: the bytes of its samples, once.
    const auto bytes = copy.TakeBossBytes();
    REQUIRE(bytes.contains(0x200));
    CHECK(bytes.at(0x200).samples == 4);
    CHECK(bytes.at(0x200).bytes > 4 * 20);
    CHECK(copy.TakeBossBytes().empty());
}

TEST_CASE("objects: a boss copy's place stands still while its owner's delay grows, never goes back (boss-copies P6)") {
    const std::string name = "Enemy_DungeonBoss_Dodongo";
    Sync owner;
    Tick(owner, 0, {Enemy(0x100, 0x11, 2, 0.0f, name)});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Sync copy;
    Tick(copy, 0, {Enemy(0x200, 0x11, 2, 0.0f, name)}, 2);
    Own(copy, id, 1);
    CoopCopyDelay::Instance().Reset();
    CoopCopyDelay::Table::SetMeasuredOn(true);
    struct Off {  // also when a check ends the case
        ~Off() {
            CoopCopyDelay::Table::SetMeasuredOn(false);
            CoopCopyDelay::Instance().Reset();
        }
    } off;
    std::uint64_t t = 1000 * kMs;
    std::uint64_t shown = 0;
    std::uint64_t most = 0;
    for (int i = 0; i < 200; ++i, t += 33 * kMs) {
        auto s = EnemySample(id, t, "Walk", static_cast<float>(i));
        s.state.position = Enemy(0x100, 0x11, 2, 0.0f, name).position;  // (not below its room)
        copy.Receive(s);
        Tick(copy, t, {Enemy(0x200, 0x11, 2, 0.0f, name)}, 2);
        // (its samples come 60 ms later than before from the 100th on)
        CoopCopyDelay::Instance().Bones(1, t, t + (i >= 100 && i % 2 == 0 ? 60 * kMs : 0), t - 33 * kMs);
        std::vector<CoopObjects::PoseWrite> poses;
        copy.Poses(t, poses, true);
        if (i < 10) {
            continue;  // (its first samples are not due yet)
        }
        REQUIRE(poses.size() == 1);
        CHECK(t - poses[0].behind_us >= shown);
        shown = t - poses[0].behind_us;
        if (i >= 100) most = std::max(most, poses[0].behind_us);
        CHECK(poses[0].bones);
    }
    CHECK(most >= 110 * kMs);
}

TEST_CASE("objects: a copy's loop 40 frames off is in step after one set, though the set leaves its timer (boss-copies P3)") {
    // King Dodongo's 'Rolling_Loop' (rc4 logs: "its frame sets do not take (39.0 frames off)"). The slot's timer runs
    // on by itself and no set moves it; the animation itself is where the set put it.
    CoopObjects::PlayWish p;
    p.address = 0x200;
    p.name = "Rolling_Loop";
    p.play_frame = true;
    p.boss = true;
    p.loop = 90.0f;
    p.run = 1.0f;
    const auto run = [&p](bool set_takes) {
        CoopNpcAnim::Resync resync;
        int sets = 0;
        int gave_up = 0;
        float moved = 0.0f;  // what the sets really moved the animation by
        float worst_after = 0.0f;
        for (int i = 0; i < 80; ++i) {  // 5 s of samples
            const std::uint64_t now_ms = 1000 + static_cast<std::uint64_t>(i) * 66;
            const float ran = static_cast<float>(i) * 1.98f;
            const float want = CoopNpcAnim::Wrapped(ran + 50.0f, p.loop);
            const float timer = set_takes ? 10.0f + ran : 10.0f;  // (false: a slot that stands: no set helps it)
            const auto check = CoopObjects::CheckCopyFrame(p, 0x200, want, timer, now_ms, resync);
            if (check.set) {
                ++sets;
                moved = *check.set - timer;
            } else if (sets > 0) {
                worst_after = std::max(worst_after, CoopNpcAnim::CopyGap(timer + moved + p.loop, want, p.loop));
            }
            gave_up += check.gave_up ? 1 : 0;
        }
        return std::make_tuple(sets, gave_up, worst_after);
    };
    const auto [sets, gave_up, worst] = run(true);
    CHECK(sets == 1);       // before: 2
    CHECK(gave_up == 0);    // before: 1
    CHECK(worst < 1.0f);
    CHECK(std::get<1>(run(false)) == 1);  // a slot whose animation does not run is still given up
}

TEST_CASE("objects: an enemy copy plays its owner's hide animation too (enemy-sync phase 3, was issue 35's exception)") {
    CHECK(CoopObjects::IsHideAnimation("Upside_Visible_Off_Spine4"));
    CHECK(CoopObjects::IsHideAnimation("DownSide_Visible_Off_Withered_Spine6"));
    CHECK(CoopObjects::IsHideAnimation("Visible_Off"));
    CHECK_FALSE(CoopObjects::IsHideAnimation("Upside_Visible_On_Spine6"));
    CHECK_FALSE(CoopObjects::IsHideAnimation("Wait_Battle_Wither"));
    CHECK_FALSE(CoopObjects::IsHideAnimation("InVisible_Off"));

    const std::string name = "Enemy_Dekubaba_Withered";
    Sync owner;
    Tick(owner, 0, {Enemy(0x100, 0x11, 2, 0.0f, name)});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Sync copy;
    Tick(copy, 0, {Enemy(0x200, 0x11, 2, 0.0f, name)}, 2);
    Own(copy, id, 1);

    // Before the kill the owner's animations play on the copy as usual.
    copy.Receive(EnemySample(id, 1000 * kMs, "Upside_Visible_On_Spine6", 1.0f));
    auto plays = EnemyPlays(copy, 1100 * kMs, name);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Upside_Visible_On_Spine6");

    // The owner's dying Baba hides its spine: one animation writer (design-enemy-sync phase 3 removed the hide
    // exception of Sync::Plays): the copy shows the owner's hide as well.
    copy.Receive(EnemySample(id, 1050 * kMs, "Upside_Visible_Off_Spine6", 1.0f));
    plays = EnemyPlays(copy, 1150 * kMs, name);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Upside_Visible_Off_Spine6");

    // A boss keeps every animation of its owner's (its phases may hide parts).
    const std::string boss = "Enemy_DungeonBoss_Gohma";
    Sync boss_owner;
    Tick(boss_owner, 0, {Enemy(0x100, 0x11, 2, 0.0f, boss)});
    const proto::ObjectId boss_id = *boss_owner.IdOf(0x100);
    Sync boss_copy;
    Tick(boss_copy, 0, {Enemy(0x200, 0x11, 2, 0.0f, boss)}, 2);
    Own(boss_copy, boss_id, 1);
    boss_copy.Receive(EnemySample(boss_id, 1000 * kMs, "Visible_Off", 1.0f));
    plays = EnemyPlays(boss_copy, 1100 * kMs, boss);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Visible_Off");
}

namespace {
proto::PlayerSample Where(std::uint8_t player, const std::string& scene, std::uint64_t now) {
    proto::PlayerSample p;
    p.player_number = player;
    p.time = {now, 1};
    p.scene = scene;
    return p;
}
} // namespace

TEST_CASE("objects: one game rolls Stalchild, the others delete theirs and make the decided ones") {
    CHECK(CoopObjects::IsRolled("Enemy_Stalchild"));
    CHECK(CoopObjects::IsRolled("Enemy_Stalchild_Big"));
    CHECK_FALSE(CoopObjects::IsRolled("Enemy_Stalchild_Dictionary"));
    CHECK(CoopObjects::IsRolled("Enemy_Poe"));  // the graveyard night ghost (owner retest R6)
    CHECK_FALSE(CoopObjects::IsRolled("Enemy_Poe_Sharp"));  // placed event Poe

    Sync a;  // player 1: decides
    Sync b;  // player 2
    a.Receive(Where(2, kScene, 0));
    b.Receive(Where(1, kScene, 0));

    // A's game rolls a Stalchild: it is shared as a made id.
    const Step rolled = Tick(a, 100 * kMs, {Enemy(0x100, ~0ULL, 2, 7.0f)}, 1);
    CHECK(a.Decider() == 1);
    const auto spawns = All<proto::ObjectSpawn>(rolled);
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].id.kind == proto::ObjectKind::made);
    CHECK(spawns[0].id.maker == 1);
    CHECK(spawns[0].actor == "Enemy_Stalchild");
    CHECK((*spawns[0].state.position)[0] == doctest::Approx(7.0f));
    CHECK(a.OwnerOf(spawns[0].id) == 1);
    CHECK(a.Removes().empty());

    // B's game rolls its own: it is not shared, and B deletes it.
    const Step own = Tick(b, 100 * kMs, {Enemy(0x500, ~0ULL, 2, -30.0f)}, 2);
    CHECK(b.Decider() == 1);
    CHECK(All<proto::ObjectSpawn>(own).empty());
    CHECK_FALSE(b.IdOf(0x500));
    CHECK(b.Removes() == std::vector<std::uint64_t>{0x500});
    CHECK(b.Refused() == 1);

    // A's spawn reaches B: B asks the director for it, where A's one is.
    b.Receive(spawns[0]);
    Tick(b, 150 * kMs, {}, 2);
    auto creates = b.Creates();
    REQUIRE(creates.size() == 1);
    CHECK(creates[0].name == "Enemy_Stalchild");
    CHECK(creates[0].position[0] == doctest::Approx(7.0f));
    CHECK_FALSE(creates[0].removed);
    CHECK(b.OwnerOf(spawns[0].id) == 1);

    // The director's actor shows up before the director lists it: it is near
    // the decided place, so B waits instead of deleting it.
    Tick(b, 200 * kMs, {Enemy(0x600, ~0ULL, 2, 7.5f)}, 2);
    CHECK_FALSE(b.IdOf(0x600));
    CHECK(b.Removes().empty());

    // Listed: it takes A's id and follows A's samples.
    b.Bind({{creates[0].key, 0x600}});
    Tick(b, 250 * kMs, {Enemy(0x600, ~0ULL, 2, 7.5f)}, 2);
    REQUIRE(b.IdOf(0x600));
    CHECK(*b.IdOf(0x600) == spawns[0].id);
    proto::ObjectSample sample;
    sample.id = spawns[0].id;
    sample.state.time = {240 * kMs, 1};
    sample.state.position = proto::Vec3{8.0f, 0.0f, 0.0f};
    b.Receive(sample);
    b.Bind({{creates[0].key, 0x600}});
    Tick(b, 300 * kMs, {Enemy(0x600, ~0ULL, 2, 7.5f)}, 2);
    std::vector<CoopObjects::PoseWrite> poses;
    b.Poses(400 * kMs, poses);
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(8.0f));

    // A's Stalchild dies and goes: A sends OBJECT_REMOVE; B deletes its copy.
    // Gone only after two walks in a row miss it (kMissedWalks).
    CHECK(All<proto::ObjectRemove>(Tick(a, 450 * kMs, {}, 1)).empty());
    const Step gone = Tick(a, 500 * kMs, {}, 1);
    const auto removes = All<proto::ObjectRemove>(gone);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].id == spawns[0].id);
    b.Receive(removes[0]);
    b.Bind({{creates[0].key, 0x600}});
    Tick(b, 550 * kMs, {Enemy(0x600, ~0ULL, 2, 7.5f)}, 2);
    creates = b.Creates();
    REQUIRE(creates.size() == 1);
    CHECK(creates[0].removed);
    b.Bind({});
    Tick(b, 600 * kMs, {}, 2);
    CHECK(b.Creates().empty());
}

TEST_CASE("objects: a decided Stalchild copy that sank by itself is made again, a dead one is not") {
    // Issue 124 (chunk 2 test, B's log): B made A's three Stalchild, each played
    // its own 'Disappear' 2 s later and left B's list while A's still fought.
    Sync a;  // player 1: decides
    Sync b;  // player 2
    a.Receive(Where(2, kScene, 0));
    b.Receive(Where(1, kScene, 0));
    const auto spawns = All<proto::ObjectSpawn>(
        Tick(a, 100 * kMs, {Enemy(0x100, ~0ULL, 2, 7.0f), Enemy(0x101, ~0ULL, 2, 20.0f)}, 1));
    REQUIRE(spawns.size() == 2);
    Tick(b, 100 * kMs, {}, 2);  // B is in the scene first
    b.Receive(spawns[0]);
    b.Receive(spawns[1]);
    Tick(b, 150 * kMs, {}, 2);
    auto creates = b.Creates();
    REQUIRE(creates.size() == 2);
    for (const auto& c : creates) {
        CHECK(c.remakes == Sync::kRemakes);
    }
    const auto key_at = [&](float x) {
        for (const auto& c : b.Creates()) {
            if (c.position[0] == x) return c.key;
        }
        return std::uint64_t{0};
    };
    const std::uint64_t sinks = key_at(7.0f), dies = key_at(20.0f);

    // Both made and listed.
    Seen sinking = Enemy(0x600, ~0ULL, 2, 7.0f);
    Seen dying = Enemy(0x601, ~0ULL, 2, 20.0f);
    b.Bind({{sinks, 0x600}, {dies, 0x601}});
    Tick(b, 200 * kMs, {sinking, dying}, 2);
    REQUIRE(b.IdOf(0x600));
    REQUIRE(b.IdOf(0x601));

    // One sinks by its own AI; the other is killed here (life 0, 'Die').
    sinking.animation = proto::Animation{"Disappear", 0.0f, 1.0f};
    dying.life = proto::ObjectLife{0, 2};
    dying.animation = proto::Animation{"Die", 0.0f, 1.0f};
    b.Bind({{sinks, 0x600}, {dies, 0x601}});
    Tick(b, 250 * kMs, {sinking, dying}, 2);
    b.Bind({});
    Tick(b, 300 * kMs, {}, 2);
    Tick(b, 350 * kMs, {}, 2);
    CHECK_FALSE(b.IdOf(0x600));
    CHECK_FALSE(b.IdOf(0x601));

    // A's are still alive: both stay wanted; only the sunk one may come back.
    creates = b.Creates();
    REQUIRE(creates.size() == 2);
    for (const auto& c : creates) {
        CHECK_FALSE(c.removed);
        CHECK(c.remakes == (c.key == sinks ? Sync::kRemakes : 0));
    }

    // The director makes it again near A's one: B waits for it instead of
    // deleting it as an own roll, and it takes A's id again.
    Tick(b, 1400 * kMs, {Enemy(0x700, ~0ULL, 2, 7.2f)}, 2);
    CHECK(b.Removes().empty());
    CHECK(b.Refused() == 0);
    b.Bind({{sinks, 0x700}});
    Tick(b, 1450 * kMs, {Enemy(0x700, ~0ULL, 2, 7.2f)}, 2);
    REQUIRE(b.IdOf(0x700));
    CHECK(*b.IdOf(0x700) == spawns[0].id);
}

TEST_CASE("objects: alone or first in the scene, a game rolls its own Stalchild") {
    Sync b;
    // Player 1 is elsewhere, or its scene is old news: B decides.
    b.Receive(Where(1, "Spot_Field", 0));
    const Step s = Tick(b, 0, {Enemy(0x500, ~0ULL, 2)}, 2);
    CHECK(b.Decider() == 2);
    CHECK(All<proto::ObjectSpawn>(s).size() == 1);

    Sync c;
    c.Receive(Where(1, kScene, 0));
    Tick(c, Sync::kSceneStaleUs + kMs, {Enemy(0x700, ~0ULL, 2)}, 3);
    CHECK(c.Decider() == 3);
    CHECK(c.Removes().empty());

    // A higher player in the scene does not take it from a lower one.
    Sync a;
    a.Receive(Where(3, kScene, 0));
    Tick(a, 0, {}, 1);
    CHECK(a.Decider() == 1);
}

TEST_CASE("objects: a Stalchild that rose far from player 1 is player 2's to share (issue 124)") {
    // Night field: player 1 stands at x 0, player 2 rolls one at x 100 (60 m
    // past kRollNearM) and one at x 30 (near player 1).
    Sync b;
    auto p1 = Where(1, kScene, 0);
    p1.position = proto::Vec3{0.0f, 0.0f, 0.0f};
    b.Receive(p1);
    const Step far = Tick(b, 100 * kMs, {Enemy(0x500, ~0ULL, 2, 100.0f)}, 2);
    const auto spawns = All<proto::ObjectSpawn>(far);
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].id.kind == proto::ObjectKind::made);
    CHECK(spawns[0].id.maker == 2);
    CHECK(b.OwnerOf(spawns[0].id) == 2);
    CHECK(b.Removes().empty());

    const Step near = Tick(b, 150 * kMs, {Enemy(0x500, ~0ULL, 2, 100.0f), Enemy(0x501, ~0ULL, 2, 30.0f)}, 2);
    CHECK(All<proto::ObjectSpawn>(near).empty());
    CHECK_FALSE(b.IdOf(0x501));
    CHECK(b.Removes() == std::vector<std::uint64_t>{0x501});

    // Player 1 makes player 2's far one as a copy, owned by player 2.
    Sync a;
    auto p2 = Where(2, kScene, 0);
    p2.position = proto::Vec3{100.0f, 0.0f, 0.0f};
    a.Receive(p2);
    Tick(a, 100 * kMs, {}, 1);
    a.Receive(spawns[0]);
    Tick(a, 150 * kMs, {}, 1);
    const auto creates = a.Creates();
    REQUIRE(creates.size() == 1);
    CHECK(creates[0].position[0] == doctest::Approx(100.0f));
    CHECK(a.OwnerOf(spawns[0].id) == 2);

    // Player 1's place gone stale: the old rule (lowest number) holds again.
    Sync c;
    auto old = Where(1, kScene, Sync::kSceneStaleUs + 200 * kMs);
    c.Receive(old);
    proto::PlayerSample stale = Where(1, kScene, 0);
    stale.scene.reset();
    stale.position = proto::Vec3{0.0f, 0.0f, 0.0f};
    c.Receive(stale);
    Tick(c, Sync::kSceneStaleUs + 300 * kMs, {Enemy(0x700, ~0ULL, 2, 300.0f)}, 2);
    CHECK(c.Removes() == std::vector<std::uint64_t>{0x700});
}

TEST_CASE("objects: a Gold Skulltula shaken out of a tree is announced and copied where missing") {
    constexpr std::uint64_t kHash = 0x32f42f523be6425ULL;
    const proto::ObjectId id{proto::ObjectKind::placed, 0, kHash};
    Sync a;
    // Loaded with the scene: not announced, even when owned.
    Tick(a, 0, {Enemy(0x100, 0x1111, 1, 0.0f, "Enemy_Skulltula_Gold")}, 1);
    Own(a, {proto::ObjectKind::placed, 0, 0x1111}, 1);
    CHECK(All<proto::ObjectSpawn>(Tick(a, 100 * kMs, {Enemy(0x100, 0x1111, 1, 0.0f, "Enemy_Skulltula_Gold")}, 1)).empty());

    // Out of a tree 5 s later: announced once we own it, once.
    const std::vector<Seen> both = {Enemy(0x100, 0x1111, 1, 0.0f, "Enemy_Skulltula_Gold"),
                                    Enemy(0x200, kHash, 1, 9.0f, "Enemy_Skulltula_Gold")};
    CHECK(All<proto::ObjectSpawn>(Tick(a, 5000 * kMs, both, 1)).empty());
    Own(a, id, 1, 3);
    const auto spawns = All<proto::ObjectSpawn>(Tick(a, 5100 * kMs, both, 1));
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].id == id);
    CHECK(spawns[0].actor == "Enemy_Skulltula_Gold");
    CHECK(All<proto::ObjectSpawn>(Tick(a, 5200 * kMs, both, 1)).empty());

    // B lacks it: a copy is made and takes the placed id.
    Sync b;
    Tick(b, 0, {}, 2);
    proto::ObjectSpawn relayed = spawns[0];
    relayed.player_number = 1;
    b.Receive(relayed);
    Tick(b, 5300 * kMs, {}, 2);
    Tick(b, 5400 * kMs, {}, 2);
    CHECK(b.Creates().empty());  // held until our Link was near for kEncounterWaitUs (no Link read: near)
    Tick(b, 5400 * kMs + kEncounterWaitUs, {}, 2);
    auto creates = b.Creates();
    REQUIRE(creates.size() == 1);
    CHECK(creates[0].position[0] == doctest::Approx(9.0f));
    CHECK(b.OwnerOf(id) == 1);
    b.Bind({{creates[0].key, 0x900}});
    Tick(b, 5500 * kMs + kEncounterWaitUs, {Enemy(0x900, ~0ULL, 1, 9.0f, "Enemy_Skulltula_Gold")}, 2);
    REQUIRE(b.IdOf(0x900));
    CHECK(*b.IdOf(0x900) == id);

    // B shakes the same tree: its own one comes, the copy goes.
    b.Bind({{creates[0].key, 0x900}});
    Tick(b, 5600 * kMs + kEncounterWaitUs, {Enemy(0x900, ~0ULL, 1, 9.0f, "Enemy_Skulltula_Gold"),
                         Enemy(0x950, kHash, 1, 9.0f, "Enemy_Skulltula_Gold")}, 2);
    CHECK(*b.IdOf(0x950) == id);
    CHECK_FALSE(b.IdOf(0x900));
    REQUIRE(b.Creates().size() == 1);
    CHECK(b.Creates()[0].removed);

    // C has it loaded already: no copy.
    Sync c;
    Tick(c, 0, {Enemy(0x300, kHash, 1, 9.0f, "Enemy_Skulltula_Gold")}, 3);
    c.Receive(relayed);
    Tick(c, 100 * kMs, {Enemy(0x300, kHash, 1, 9.0f, "Enemy_Skulltula_Gold")}, 3);
    CHECK(c.Creates().empty());
}

TEST_CASE("objects: skulltula-0118, a taken Gold Skulltula leaves no copy and is dead for everyone") {
    constexpr std::uint64_t kHash = 0x32f42f523be6425ULL;  // the Graveyard's
    const proto::ObjectId id{proto::ObjectKind::placed, 0, kHash};
    proto::ObjectSpawn relayed;
    relayed.player_number = 1;
    relayed.id = id;
    relayed.actor = "Enemy_Skulltula_Gold";
    relayed.state.position = proto::Vec3{9.0f, 0.0f, 0.0f};

    // B made a copy from A's announcement; then A took the token. Only the
    // second key (key + 2) reached B: the copy goes all the same, and the
    // Skulltula's own hash is taken with it.
    Sync b;
    Tick(b, 0, {}, 2);
    b.Receive(relayed);
    Tick(b, 100 * kMs, {}, 2);
    Tick(b, 150 * kMs, {}, 2);
    Tick(b, 150 * kMs + kEncounterWaitUs, {}, 2);  // held as an encounter first (gold-skull)
    constexpr std::uint64_t kW = kEncounterWaitUs;
    auto creates = b.Creates();
    REQUIRE(creates.size() == 1);
    b.Bind({{creates[0].key, 0x900}});
    Tick(b, 200 * kMs + kW, {Enemy(0x900, ~0ULL, 1, 9.0f, "Enemy_Skulltula_Gold")}, 2);
    REQUIRE(b.IdOf(0x900));
    b.Take(kHash + 2);
    Tick(b, 300 * kMs + kW, {Enemy(0x900, ~0ULL, 1, 9.0f, "Enemy_Skulltula_Gold")}, 2);
    CHECK(b.IsGoldTaken(kHash));
    CHECK(b.Taken(kHash));
    REQUIRE(b.Creates().size() == 1);
    CHECK(b.Creates()[0].removed);
    CHECK(b.Creates()[0].remakes == 0);

    // The server names it again (a reload, a late entry): no new copy.
    Tick(b, 400 * kMs + kW, {}, 2);
    b.Receive(relayed);
    Tick(b, 500 * kMs + kW, {}, 2);
    Tick(b, 600 * kMs + 2 * kW, {}, 2);
    for (const auto& c : b.Creates()) {
        CHECK(c.removed);
    }

    // A game that took it before the announcement came (the scene's keys, fed
    // after the scene's first walk): no copy at all.
    Sync c;
    Tick(c, 0, {}, 3);
    c.Take(kHash);
    c.Receive(relayed);
    Tick(c, 100 * kMs, {}, 3);
    CHECK(c.Creates().empty());

    // The owner's own one, alive, goes with the take (hidden here): dead for
    // everyone, so the server stops naming it to later games.
    Sync a;
    Tick(a, 0, {Enemy(0x100, kHash, 1, 9.0f, "Enemy_Skulltula_Gold")}, 1);
    Own(a, id, 1);
    Tick(a, 100 * kMs, {Enemy(0x100, kHash, 1, 9.0f, "Enemy_Skulltula_Gold")}, 1);
    a.Take(kHash);
    std::vector<proto::ObjectRemove> removes;
    for (std::uint64_t t = 200; t <= 800; t += 100) {
        for (const auto& r : All<proto::ObjectRemove>(
                 Tick(a, t * kMs, {Enemy(0x100, kHash, 1, 9.0f, "Enemy_Skulltula_Gold")}, 1))) {
            removes.push_back(r);
        }
    }
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].id == id);
    CHECK(removes[0].reason == proto::RemoveReason::dead);

    // Any other enemy that leaves alive says nothing (unchanged).
    Sync d;
    Tick(d, 0, {Enemy(0x100, 0x1111, 1, 9.0f, "Enemy_Skulltula_Gold")}, 1);
    Own(d, {proto::ObjectKind::placed, 0, 0x1111}, 1);
    Tick(d, 100 * kMs, {Enemy(0x100, 0x1111, 1, 9.0f, "Enemy_Skulltula_Gold")}, 1);
    std::size_t other = 0;
    for (std::uint64_t t = 200; t <= 600; t += 100) {
        other += All<proto::ObjectRemove>(Tick(d, t * kMs, {}, 1)).size();
    }
    CHECK(other == 0);
}

TEST_CASE("objects: the copy of an announced Gold Skulltula seen before it is bound is not a new enemy of ours") {
    // Four players, 2026-11-20: the copy was on the game's list before the director bound it, took a scene id, and its
    // death never reached its copy's entry, so the director made it again after each kill.
    constexpr std::uint64_t kHash = 0x32f42f523be6425ULL;
    const proto::ObjectId id{proto::ObjectKind::placed, 0, kHash};
    Sync b;
    Tick(b, 0, {}, 2);
    proto::ObjectSpawn relayed;
    relayed.id = id;
    relayed.actor = "Enemy_Skulltula_Gold";
    relayed.player_number = 1;
    relayed.state.position = proto::Vec3{9.0f, 0.0f, 0.0f};
    b.Receive(relayed);
    Tick(b, 100 * kMs, {}, 2);
    Tick(b, 120 * kMs, {}, 2);
    Tick(b, 120 * kMs + kEncounterWaitUs, {}, 2);  // held as an encounter first (gold-skull)
    const auto creates = b.Creates();
    REQUIRE(creates.size() == 1);
    // On the list, not bound yet: not ours, nothing sent for it.
    const auto early = Tick(b, 150 * kMs + kEncounterWaitUs, {Enemy(0x900, ~0ULL, 1, 9.0f, "Enemy_Skulltula_Gold")}, 2);
    CHECK_FALSE(b.IdOf(0x900));
    CHECK(All<proto::ObjectSpawn>(early).empty());
    // Bound: the copy has the placed id.
    b.Bind({{creates[0].key, 0x900}});
    Tick(b, 200 * kMs + kEncounterWaitUs, {Enemy(0x900, ~0ULL, 1, 9.0f, "Enemy_Skulltula_Gold")}, 2);
    REQUIRE(b.IdOf(0x900));
    CHECK(*b.IdOf(0x900) == id);
}

TEST_CASE("objects: gold-skull, a Gold Skulltula another game streamed in late is copied only near our Link") {
    // NEXT2-63 (Forest Temple, A hosts): B announced two Gold Skulltulas its rooms streamed in late; A copied them at
    // once in rooms its Link never loaded and kept them after B's rooms unloaded (3 on A, 1 on B).
    constexpr std::uint64_t kHash = 0x6789388e9fb9c92cULL;
    const proto::ObjectId id{proto::ObjectKind::placed, 0, kHash};
    proto::ObjectSpawn relayed;
    relayed.id = id;
    relayed.actor = "Enemy_Skulltula_Gold";
    relayed.player_number = 2;
    relayed.state.position = proto::Vec3{60.0f, 0.0f, 0.0f};
    proto::ObjectSample sample;
    sample.player_number = 2;
    sample.id = id;
    sample.state.position = proto::Vec3{60.0f, 0.0f, 0.0f};

    // Our Link 60 m away: held while B still has it, no copy.
    Sync a;
    a.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(a, 0, {}, 1);
    a.Receive(relayed);
    std::uint64_t t = 100 * kMs;
    for (int i = 0; i < 6; ++i, t += 500 * kMs) {
        a.Receive(sample);
        Tick(a, t, {}, 1);
    }
    CHECK(a.Creates().empty());
    // B's room unloaded (its samples stopped): dropped. Our Link walks there later: still no copy.
    t += kEncounterStaleUs;
    Tick(a, t, {}, 1);
    a.SetPlayer(proto::Vec3{58.0f, 0.0f, 0.0f});
    for (int i = 0; i < 4; ++i, t += 500 * kMs) {
        Tick(a, t, {}, 1);
    }
    CHECK(a.Creates().empty());

    // Joined after the owner was in the room (the extra check): the server names it at our entry, our own one
    // streams in as our Link nears it and takes the id; no copy.
    Sync c;
    c.SetPlayer(proto::Vec3{50.0f, 0.0f, 0.0f});
    Tick(c, 0, {}, 1);
    c.Receive(relayed);
    c.Receive(sample);
    Tick(c, 100 * kMs, {}, 1);
    c.Receive(sample);
    Tick(c, 600 * kMs, {Enemy(0x300, kHash, 1, 60.0f, "Enemy_Skulltula_Gold")}, 1);
    c.Receive(sample);
    Tick(c, 600 * kMs + kEncounterWaitUs, {Enemy(0x300, kHash, 1, 60.0f, "Enemy_Skulltula_Gold")}, 1);
    CHECK(c.Creates().empty());
    REQUIRE(c.IdOf(0x300));
    CHECK(*c.IdOf(0x300) == id);
}

TEST_CASE("objects: an announced Gold Skulltula this save has already taken is not copied") {
    constexpr std::uint64_t kHash = 0x32f42f523be6425ULL;
    const proto::ObjectId id{proto::ObjectKind::placed, 0, kHash};
    Sync b;
    Tick(b, 0, {}, 2);
    b.Take(kHash);
    Tick(b, 50 * kMs, {}, 2);
    proto::ObjectSpawn relayed;
    relayed.id = id;
    relayed.actor = "Enemy_Skulltula_Gold";
    relayed.player_number = 1;
    relayed.state.position = proto::Vec3{9.0f, 0.0f, 0.0f};
    b.Receive(relayed);
    Tick(b, 100 * kMs, {}, 2);
    CHECK(b.Creates().empty());
}

TEST_CASE("objects: report 99, which placed enemies a game's own logic makes later (late encounters)") {
    // The Gerudo Fortress jail guards (CarpenterSet logic) and mini-boss or
    // ambush enemies of the same kind.
    CHECK(IsLateEncounter("Enemy_MiddleBoss_GerudoThief"));
    CHECK(IsLateEncounter("Enemy_MiddleBoss_GerudoThief_04"));
    CHECK(IsLateEncounter("Enemy_MiddleBoss_Lizalfos"));
    CHECK(IsLateEncounter("Enemy_MiddleBoss_FlareDancer"));
    CHECK(IsLateEncounter("Enemy_Wolfos"));
    // Not: the Gold Skulltula (announced at once, its own rule), bosses and
    // their parts, what the sync makes or keeps its own way, non-enemies.
    CHECK_FALSE(IsLateEncounter("Enemy_Skulltula_Gold"));
    CHECK_FALSE(IsLateEncounter("Enemy_DungeonBoss_Gohma"));
    CHECK_FALSE(IsLateEncounter("Enemy_Gohma_Larva"));
    CHECK_FALSE(IsLateEncounter("Enemy_DungeonBoss_Gohma_Egg"));
    CHECK_FALSE(IsLateEncounter("Enemy_MiddleBoss_FlareDancer_FireBody"));
    CHECK_FALSE(IsLateEncounter("Enemy_Shabom_BigOctoChild"));
    CHECK_FALSE(IsLateEncounter("Enemy_KotakeKoumeBattleManager"));
    CHECK_FALSE(IsLateEncounter("Enemy_Stalchild"));
    CHECK_FALSE(IsLateEncounter("Enemy_Poe"));
    CHECK_FALSE(IsLateEncounter("Enemy_Stalfos_Dictionary"));
    CHECK_FALSE(IsLateEncounter("Npc_Gerudo_FortressGuard"));
    CHECK_FALSE(IsLateEncounter("Obj_Dungeon_SmallKey_GerudoFortress_01"));
}

TEST_CASE("objects: report 99, a jail guard only the host's logic made is copied to the guest near it") {
    constexpr std::uint64_t kHash = 0x2e80bd2b39d06e43ULL;  // GerudoFortress cell 1's guard
    const std::string kThief = "Enemy_MiddleBoss_GerudoThief";
    const proto::ObjectId id{proto::ObjectKind::placed, 0, kHash};
    Sync a;
    // Host: the guard is made when its player walks into the cell, 8 s in.
    Tick(a, 0, {}, 1);
    const std::vector<Seen> guard = {Enemy(0x100, kHash, 4, 23.0f, kThief)};
    CHECK(All<proto::ObjectSpawn>(Tick(a, 8000 * kMs, guard, 1)).empty());
    Own(a, id, 1, 2);
    const auto spawns = All<proto::ObjectSpawn>(Tick(a, 8100 * kMs, guard, 1));
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].id == id);
    CHECK(spawns[0].actor == kThief);
    CHECK(All<proto::ObjectSpawn>(Tick(a, 8200 * kMs, guard, 1)).empty());

    // Made at the scene's load by the host's own per-game flags (it went in
    // before, then came back): announced all the same (review, point 2).
    Sync early;
    Tick(early, 0, guard, 1);
    Own(early, id, 1);
    const auto at_load = All<proto::ObjectSpawn>(Tick(early, 100 * kMs, guard, 1));
    REQUIRE(at_load.size() == 1);
    CHECK(at_load[0].id == id);
    // A Gold Skulltula loaded with the scene is still not announced.
    Sync gold;
    const std::vector<Seen> tree = {Enemy(0x100, 0x1111, 1, 0.0f, "Enemy_Skulltula_Gold")};
    Tick(gold, 0, tree, 1);
    Own(gold, {proto::ObjectKind::placed, 0, 0x1111}, 1);
    CHECK(All<proto::ObjectSpawn>(Tick(gold, 100 * kMs, tree, 1)).empty());

    proto::ObjectSpawn relayed = spawns[0];
    relayed.player_number = 1;
    // The owner's samples, relayed to the whole scene.
    const auto heard = [&](Sync& s) {
        proto::ObjectSample smp;
        smp.player_number = 1;
        smp.id = id;
        smp.epoch = 2;
        smp.state.position = proto::Vec3{23.0f, 0.0f, 0.0f};
        s.Receive(smp);
    };

    // Guest far away (another part of the fortress): held, no copy.
    Sync b;
    b.SetPlayer(proto::Vec3{23.0f + kEncounterNearM + 10.0f, 0.0f, 0.0f});
    Tick(b, 0, {}, 2);
    b.Receive(relayed);
    Tick(b, 8300 * kMs, {}, 2);
    heard(b);
    Tick(b, 11000 * kMs, {}, 2);
    CHECK(b.Creates().empty());
    // Guest walks up to the cell: after kEncounterWaitUs without its own, a copy.
    b.SetPlayer(proto::Vec3{25.0f, 0.0f, 0.0f});
    heard(b);
    Tick(b, 12000 * kMs, {}, 2);
    CHECK(b.Creates().empty());
    Tick(b, 12000 * kMs + kEncounterWaitUs, {}, 2);
    auto creates = b.Creates();
    REQUIRE(creates.size() == 1);
    CHECK(creates[0].name == kThief);
    CHECK(creates[0].position[0] == doctest::Approx(23.0f));
    CHECK(b.OwnerOf(id) == 1);
    b.Bind({{creates[0].key, 0x900}});
    Tick(b, 14000 * kMs, {Enemy(0x900, ~0ULL, 4, 23.0f, kThief)}, 2);
    REQUIRE(b.IdOf(0x900));
    CHECK(*b.IdOf(0x900) == id);
    // The guest's own logic makes its guard too (walked into the cell): the copy goes.
    b.Bind({{creates[0].key, 0x900}});
    Tick(b, 14100 * kMs, {Enemy(0x900, ~0ULL, 4, 23.0f, kThief), Enemy(0x950, kHash, 4, 23.0f, kThief)}, 2);
    CHECK(*b.IdOf(0x950) == id);
    CHECK_FALSE(b.IdOf(0x900));
    REQUIRE(b.Creates().size() == 1);
    CHECK(b.Creates()[0].removed);

    // Guest near, its own guard made in the wait: no copy.
    Sync c;
    c.SetPlayer(proto::Vec3{25.0f, 0.0f, 0.0f});
    Tick(c, 0, {}, 2);
    c.Receive(relayed);
    Tick(c, 8300 * kMs, {}, 2);
    Tick(c, 8400 * kMs, {Enemy(0x300, kHash, 4, 23.0f, kThief)}, 2);
    Tick(c, 8400 * kMs + 2 * kEncounterWaitUs, {Enemy(0x300, kHash, 4, 23.0f, kThief)}, 2);
    CHECK(c.Creates().empty());

    // The host beat it before the guest came near: never copied.
    Sync d;
    d.SetPlayer(proto::Vec3{200.0f, 0.0f, 0.0f});
    Tick(d, 0, {}, 2);
    d.Receive(relayed);
    Tick(d, 8300 * kMs, {}, 2);
    d.Receive(proto::ObjectRemove{1, id, 2, proto::RemoveReason::gone, {}});
    Tick(d, 8400 * kMs, {}, 2);
    d.SetPlayer(proto::Vec3{25.0f, 0.0f, 0.0f});
    Tick(d, 9000 * kMs, {}, 2);
    Tick(d, 9000 * kMs + kEncounterWaitUs, {}, 2);
    CHECK(d.Creates().empty());

    // A scene change forgets what was held.
    Sync e;
    e.SetPlayer(proto::Vec3{25.0f, 0.0f, 0.0f});
    Tick(e, 0, {}, 2);
    e.Receive(relayed);
    Tick(e, 8300 * kMs, {}, 2);
    Tick(e, 8400 * kMs, {}, 2, "GerudoValley");
    Tick(e, 8400 * kMs + 2 * kEncounterWaitUs, {}, 2, "GerudoValley");
    CHECK(e.Creates().empty());

    // Review point 3: the owner left (no samples for kEncounterStaleUs) before
    // we came near: dropped, no copy that nobody drives.
    Sync f;
    f.SetPlayer(proto::Vec3{200.0f, 0.0f, 0.0f});
    Tick(f, 0, {}, 2);
    f.Receive(relayed);
    Tick(f, 8300 * kMs, {}, 2);
    Tick(f, 8300 * kMs + kEncounterStaleUs + 100 * kMs, {}, 2);
    f.SetPlayer(proto::Vec3{25.0f, 0.0f, 0.0f});
    Tick(f, 15000 * kMs, {}, 2);
    Tick(f, 15000 * kMs + kEncounterWaitUs, {}, 2);
    CHECK(f.Creates().empty());
}

TEST_CASE("objects: report 99 review, our own one of a copy killed here is dead, not a respawn (issue 133)") {
    constexpr std::uint64_t kHash = 0x2e80bd2b39d06e43ULL;
    const std::string kThief = "Enemy_MiddleBoss_GerudoThief";
    const proto::ObjectId id{proto::ObjectKind::placed, 0, kHash};
    proto::ObjectSpawn relayed;
    relayed.player_number = 1;
    relayed.id = id;
    relayed.actor = kThief;
    relayed.state.position = proto::Vec3{23.0f, 0.0f, 0.0f};

    Sync b;
    b.SetHurt(true);
    b.SetPlayer(proto::Vec3{25.0f, 0.0f, 0.0f});
    Tick(b, 0, {}, 2);
    b.Receive(relayed);
    Tick(b, 8300 * kMs, {}, 2);
    Tick(b, 8400 * kMs, {}, 2);
    Tick(b, 8400 * kMs + kEncounterWaitUs, {}, 2);
    auto creates = b.Creates();
    REQUIRE(creates.size() == 1);
    b.Bind({{creates[0].key, 0x900}});
    Tick(b, 10000 * kMs, {Enemy(0x900, ~0ULL, 4, 23.0f, kThief)}, 2);
    REQUIRE(b.IdOf(0x900));
    // The host kills it: the copy dies and goes.
    b.Receive(proto::ObjectRemove{1, id, 0, proto::RemoveReason::dead, {}});
    b.Bind({{creates[0].key, 0x900}});
    Tick(b, 10100 * kMs, {Enemy(0x900, ~0ULL, 0, 23.0f, kThief)}, 2);
    Tick(b, 12000 * kMs, {}, 2);
    CoopDeeds::Tally().enemies = 0;

    // The guest then walks into the cell: its own logic makes the guard.
    const auto step = Tick(b, 15000 * kMs, {Enemy(0x950, kHash, 4, 23.0f, kThief)}, 2);
    // It dies at once through the game (its room counter counts it) ...
    bool lowered = false;
    for (const auto& w : step.writes) {
        lowered = lowered || (w.address == 0x950 && w.life == 0);
    }
    CHECK(lowered);
    CHECK(DiedByWord(b, 0x950));  // NEXT2-72: no second drop (the copy's death rolled it; verdict rule 2)
    CHECK(CoopDeeds::Tally().enemies.exchange(0) == 0);  // (the report card counted the copy's death)
    // ... is never listed (the server keeps the kill: no respawn) and never
    // announced.
    for (const auto& p : All<proto::ObjectPresent>(step)) {
        for (const auto& e : p.objects) CHECK_FALSE(e.id == id);
    }
    Own(b, id, 2);
    const auto later = Tick(b, 16000 * kMs, {Enemy(0x950, kHash, 4, 23.0f, kThief)}, 2);
    CHECK(All<proto::ObjectSpawn>(later).empty());
    for (const auto& p : All<proto::ObjectPresent>(later)) {
        for (const auto& e : p.objects) CHECK_FALSE(e.id == id);
    }

    // Re-review: the kill is used once. The guest's room loads again (it left
    // and came back): its game makes the guard anew, a real respawn. It is
    // listed alive as the game made it (the server's dead_for rule decides),
    // not killed again.
    Tick(b, 17000 * kMs, {}, 2);
    Tick(b, 17100 * kMs, {}, 2);
    Tick(b, 17200 * kMs, {}, 2);
    const auto reload = Tick(b, 25000 * kMs, {Enemy(0x960, kHash, 4, 23.0f, kThief)}, 2);
    for (const auto& w : reload.writes) CHECK_FALSE((w.address == 0x960 && w.life == 0));
    const auto present = All<proto::ObjectPresent>(reload);
    REQUIRE_FALSE(present.empty());
    CHECK(std::any_of(present.back().objects.begin(), present.back().objects.end(),
                      [&](const auto& e) { return e.id == id; }));
}

TEST_CASE("objects: report 99 re-review, a new spawn after a copy was killed here is a respawn") {
    constexpr std::uint64_t kHash = 0x2e80bd2b39d06e43ULL;
    const std::string kThief = "Enemy_MiddleBoss_GerudoThief";
    const proto::ObjectId id{proto::ObjectKind::placed, 0, kHash};
    proto::ObjectSpawn relayed;
    relayed.player_number = 1;
    relayed.id = id;
    relayed.actor = kThief;
    relayed.state.position = proto::Vec3{23.0f, 0.0f, 0.0f};

    Sync g;
    g.SetHurt(true);
    g.SetPlayer(proto::Vec3{25.0f, 0.0f, 0.0f});
    Tick(g, 0, {}, 2);
    g.Receive(relayed);
    Tick(g, 8300 * kMs, {}, 2);
    Tick(g, 8400 * kMs, {}, 2);
    Tick(g, 8400 * kMs + kEncounterWaitUs, {}, 2);
    REQUIRE(g.Creates().size() == 1);
    const auto first = g.Creates()[0].key;
    g.Bind({{first, 0x900}});
    Tick(g, 10000 * kMs, {Enemy(0x900, ~0ULL, 4, 23.0f, kThief)}, 2);
    // The host kills it; the copy dies and leaves.
    g.Receive(proto::ObjectRemove{1, id, 0, proto::RemoveReason::dead, {}});
    g.Bind({{first, 0x900}});
    Tick(g, 10100 * kMs, {Enemy(0x900, ~0ULL, 0, 23.0f, kThief)}, 2);
    Tick(g, 12000 * kMs, {}, 2);
    Tick(g, 12100 * kMs, {}, 2);

    // The host's room loads again and its guard respawns: announced anew.
    // Held, then copied when near, as a new enemy.
    g.Receive(relayed);
    Tick(g, 20000 * kMs, {}, 2);
    Tick(g, 20100 * kMs, {}, 2);
    Tick(g, 20100 * kMs + kEncounterWaitUs, {}, 2);
    const auto live = [&] {
        std::size_t n = 0;
        for (const auto& cr : g.Creates()) n += cr.removed ? 0 : 1;
        return n;
    };
    REQUIRE(live() == 1);
    const auto creates = g.Creates();
    const auto copy = std::find_if(creates.begin(), creates.end(), [](const auto& cr) { return !cr.removed; });
    CHECK(copy->key != first);
    CHECK(copy->name == kThief);

    // And our own one made later is no longer taken for the dead one: it
    // takes the id from the copy, alive.
    g.Bind({{copy->key, 0x910}});
    const auto own = Tick(g, 22000 * kMs, {Enemy(0x910, ~0ULL, 4, 23.0f, kThief), Enemy(0x970, kHash, 4, 23.0f, kThief)}, 2);
    for (const auto& w : own.writes) CHECK_FALSE((w.address == 0x970 && w.life == 0));
    REQUIRE(g.IdOf(0x970));
    CHECK(*g.IdOf(0x970) == id);

    // Review nit: the respawn is announced while the killed copy is still
    // dying here (inside the delete grace): a new copy all the same.
    Sync h;
    h.SetHurt(true);
    h.SetPlayer(proto::Vec3{25.0f, 0.0f, 0.0f});
    Tick(h, 0, {}, 2);
    h.Receive(relayed);
    Tick(h, 8300 * kMs, {}, 2);
    Tick(h, 8400 * kMs, {}, 2);
    Tick(h, 8400 * kMs + kEncounterWaitUs, {}, 2);
    REQUIRE(h.Creates().size() == 1);
    const auto dying = h.Creates()[0].key;
    h.Bind({{dying, 0x900}});
    Tick(h, 10000 * kMs, {Enemy(0x900, ~0ULL, 4, 23.0f, kThief)}, 2);
    h.Receive(proto::ObjectRemove{1, id, 0, proto::RemoveReason::dead, {}});
    h.Bind({{dying, 0x900}});
    Tick(h, 10100 * kMs, {Enemy(0x900, ~0ULL, 0, 23.0f, kThief)}, 2);
    // Still on our walk, dying, when the respawn comes.
    h.Receive(relayed);
    h.Bind({{dying, 0x900}});
    Tick(h, 10200 * kMs, {Enemy(0x900, ~0ULL, 0, 23.0f, kThief)}, 2);
    h.Bind({{dying, 0x900}});
    Tick(h, 10300 * kMs, {Enemy(0x900, ~0ULL, 0, 23.0f, kThief)}, 2);
    h.Bind({{dying, 0x900}});
    Tick(h, 10300 * kMs + kEncounterWaitUs, {Enemy(0x900, ~0ULL, 0, 23.0f, kThief)}, 2);
    std::size_t fresh = 0;
    for (const auto& cr : h.Creates()) fresh += (!cr.removed && cr.key != dying) ? 1 : 0;
    CHECK(fresh == 1);
}

TEST_CASE("objects: a hurt carries the hitter's place, an animal's life is written") {
    Sync sync;
    sync.SetHurt(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 2), Enemy(0x200, 0x22, 2, 5.0f, "Animal_Cucco")});
    const proto::ObjectId enemy = *sync.IdOf(0x100);
    const proto::ObjectId animal = *sync.IdOf(0x200);
    Own(sync, enemy, 1);
    Own(sync, animal, 1);
    proto::PlayerSample p = Where(2, kScene, 5 * kMs);
    p.position = proto::Vec3{7.0f, 0.0f, -3.0f};
    sync.Receive(p);
    proto::Damage d;
    d.player_number = 2;
    d.id = enemy;
    d.amount = 1;
    sync.Receive(d);
    d.id = animal;
    sync.Receive(d);
    const std::vector<Seen> seen{Enemy(0x100, 0x11, 2), Enemy(0x200, 0x22, 2, 5.0f, "Animal_Cucco")};
    const auto step = Tick(sync, 10 * kMs, seen);
    REQUIRE(step.writes.size() == 2);
    for (const auto& w : step.writes) {
        CHECK(w.life == 1);
        if (w.address == 0x100) {
            CHECK(w.hurt == 1);  // through the game: it reacts
            REQUIRE(w.from.has_value());
            CHECK((*w.from)[0] == doctest::Approx(7.0f));
            CHECK((*w.from)[2] == doctest::Approx(-3.0f));
        } else {
            CHECK(w.hurt == 0);
            CHECK(!w.from.has_value());
        }
    }
    // A place not heard of for over 2 s is not used.
    d.id = enemy;
    sync.Receive(d);
    const auto late = Tick(sync, 3000 * kMs, {Enemy(0x100, 0x11, 1), seen[1]});
    REQUIRE(late.writes.size() == 1);
    CHECK(late.writes[0].hurt == 1);
    CHECK(!late.writes[0].from.has_value());
}

TEST_CASE("objects: after our hit on a copy the owner's animation is shown on (design-enemy-sync phase 4)") {
    Sync owner;
    Seen e = Enemy(0x100, 0x11, 2);
    e.animation = proto::Animation{"Walk", 10.0f, 1.0f};
    Tick(owner, 0, {e});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1);
    auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
    REQUIRE(samples.size() == 1);

    Sync copy;
    Seen c = Enemy(0x200, 0x11, 2);
    Tick(copy, 0, {c}, 2);
    Own(copy, id, 1);
    proto::ObjectSample s = samples[0];
    s.player_number = 1;
    s.state.time = {1000 * kMs, 1};
    copy.Receive(s);
    Tick(copy, 1010 * kMs, {c}, 2);
    std::vector<CoopObjects::PlayWish> plays;
    copy.Plays(1020 * kMs, plays);
    REQUIRE(plays.size() == 1);
    // Our sword hits the copy: its own reaction is not let through (one writer: the owner's 'Walk' stays wished,
    // no kReactHoldUs any more); the reaction shown is the owner's, to our DAMAGE.
    c.life = proto::ObjectLife{1, 2};
    Tick(copy, 1100 * kMs, {c}, 2);
    plays.clear();
    copy.Plays(1110 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Walk");
    // The owner's reaction to our DAMAGE is played at once, from its start (sync all S2: not on the shown time).
    s.state.animation = proto::Animation{"Damage_Head", 2.0f, 1.0f};
    s.state.life = proto::ObjectLife{1, 2};
    s.state.time = {1250 * kMs, 2};
    copy.Receive(s);
    Tick(copy, 1260 * kMs, {c}, 2);
    plays.clear();
    copy.Plays(1270 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Damage_Head");
    CHECK(plays[0].frame == 0.0f);
    for (const std::uint64_t later : {1340, 1360, 1500}) {  // (and stays, its place reached on the way)
        plays.clear();
        copy.Plays(later * kMs, plays);
        REQUIRE(plays.size() == 1);
        CHECK(plays[0].name == "Damage_Head");
    }
    // And 'Walk' again after it, where its place is.
    s.state.animation = proto::Animation{"Walk", 3.0f, 1.0f};
    s.state.time = {1900 * kMs, 3};
    copy.Receive(s);
    Tick(copy, 1910 * kMs, {c}, 2);
    plays.clear();
    copy.Plays(1920 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Damage_Head");
    plays.clear();
    copy.Plays(2010 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Walk");
}

TEST_CASE("objects: a hurt the game takes late is no hit of ours, and an enemy is not written back up") {
    Sync sync;
    sync.SetHurt(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 4)}, 2);
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    proto::ObjectSample s;
    s.player_number = 1;
    s.id = id;
    s.state.life = proto::ObjectLife{3, 4};
    sync.Receive(s);
    auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 4)}, 2);
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].hurt == 1);
    // Not taken in 400 ms: the rest goes to the game's Life step (WriteLife; never a raw write).
    step = Tick(sync, 420 * kMs, {Enemy(0x100, 0x11, 4)}, 2);
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].hurt == 0);
    CHECK(step.writes[0].life == 3);
    // (WriteLife gave nothing: the replay still waited for its damage step.) Our life stays the real read.
    Tick(sync, 450 * kMs, {Enemy(0x100, 0x11, 4)}, 2);
    // The game takes the replayed hit now (it was paused): 4 -> 3. No hit of ours, nothing written.
    step = Tick(sync, 700 * kMs, {Enemy(0x100, 0x11, 3)}, 2);
    CHECK(step.writes.empty());
    CHECK(sync.HurtsLate() == 1);
    CHECK(All<proto::Damage>(step).empty());
    step = Tick(sync, 900 * kMs, {Enemy(0x100, 0x11, 3)}, 2);
    CHECK(All<proto::Damage>(step).empty());
    // A real hit of ours after that still goes to the owner.
    Tick(sync, 1000 * kMs, {Enemy(0x100, 0x11, 2)}, 2);
    CHECK(All<proto::Damage>(Tick(sync, 1200 * kMs, {Enemy(0x100, 0x11, 2)}, 2)).size() == 1);
}

TEST_CASE("objects: an enemy that becomes ours keeps its place and takes the lower life") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 4, 50.0f)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    proto::ObjectSample s;
    s.player_number = 2;
    s.id = id;
    s.state.time = {1000 * kMs, 0};
    s.state.position = proto::Vec3{0.0f, 0.0f, 0.0f};
    sync.Receive(s);
    Tick(sync, 1100 * kMs, {Enemy(0x100, 0x11, 4, 50.0f)});
    std::vector<CoopObjects::PoseWrite> poses;
    sync.Poses(1150 * kMs, poses);
    REQUIRE(poses.size() == 1);  // a copy: placed where player 2's is

    // The old owner's last state has more life than ours had left: no heal.
    proto::HandoverState h;
    h.player_number = 2;
    h.id = id;
    h.epoch = 1;
    h.state.life = proto::ObjectLife{4, 4};
    sync.Receive(h);
    Own(sync, id, 1, 1);
    auto step = Tick(sync, 1200 * kMs, {Enemy(0x100, 0x11, 3, 50.0f)});
    CHECK(step.writes.empty());
    // Ours where it stands here: no pose, and its sample goes out at once.
    poses.clear();
    sync.Poses(1210 * kMs, poses);
    CHECK(poses.empty());
    const auto samples = All<proto::ObjectSample>(step);
    REQUIRE(samples.size() == 1);
    CHECK(samples[0].epoch == 1);
    CHECK(samples[0].state.life->life == 3);
    CHECK((*samples[0].state.position)[0] == doctest::Approx(50.0f));
    // The hit that took it from 4 to 3 here is in its life: no DAMAGE for it,
    // and our own DAMAGE coming back to us as the owner is not taken twice.
    proto::Damage d;
    d.player_number = 1;
    d.id = id;
    d.epoch = 0;
    d.amount = 1;
    sync.Receive(d);
    step = Tick(sync, 1400 * kMs, {Enemy(0x100, 0x11, 3, 50.0f)});
    CHECK(All<proto::Damage>(step).empty());
    CHECK(step.writes.empty());
    // A late sample of the old owner does not make it a copy again.
    s.state.time = {1390 * kMs, 1};
    sync.Receive(s);
    Tick(sync, 1450 * kMs, {Enemy(0x100, 0x11, 3, 50.0f)});
    poses.clear();
    sync.Poses(1460 * kMs, poses);
    CHECK(poses.empty());
}

TEST_CASE("objects: an enemy that stops being ours follows the new owner at once") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 4, 50.0f)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    const auto sample = [&](std::uint8_t from, std::uint16_t epoch, std::uint64_t t, float x) {
        proto::ObjectSample s;
        s.player_number = from;
        s.id = id;
        s.epoch = epoch;
        s.state.time = {t, 0};
        s.state.position = proto::Vec3{x, 0.0f, 0.0f};
        sync.Receive(s);
    };
    sample(2, 0, 1000 * kMs, 0.0f);
    sample(2, 0, 1050 * kMs, 1.0f);
    Tick(sync, 1100 * kMs, {Enemy(0x100, 0x11, 4, 50.0f)});

    // Player 3 takes it over 30 m away: its first sample places the copy
    // there, with nothing of player 2's blended in, and a late sample of
    // player 2 (the older epoch) is dropped. Row 392: until the shown time
    // reaches that sample the copy is held where it stands here (50).
    Own(sync, id, 3, 1);
    sample(3, 1, 1150 * kMs, 30.0f);
    sample(2, 0, 1160 * kMs, 2.0f);
    Tick(sync, 1200 * kMs, {Enemy(0x100, 0x11, 4, 50.0f)});
    std::vector<CoopObjects::PoseWrite> poses;
    sync.Poses(1200 * kMs, poses);  // shows 1100: the hand-over's stand-in
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(50.0f));
    poses.clear();
    sync.Poses(1250 * kMs, poses);  // shows 1150: player 3's first sample
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(30.0f));

    // We own it, then lose it to player 2: we stop sending and follow.
    Own(sync, id, 1, 2);
    auto step = Tick(sync, 1300 * kMs, {Enemy(0x100, 0x11, 4, 50.0f)});
    CHECK(All<proto::ObjectSample>(step).size() == 1);
    Own(sync, id, 2, 3);
    sample(2, 3, 1350 * kMs, 7.0f);
    step = Tick(sync, 1400 * kMs, {Enemy(0x100, 0x11, 4, 51.0f)});
    CHECK(All<proto::ObjectSample>(step).empty());
    poses.clear();
    sync.Poses(1450 * kMs, poses);  // shows 1350 (row 392: held at 51, where it stood, until then)
    REQUIRE(poses.size() == 1);
    CHECK(poses[0].position[0] == doctest::Approx(7.0f));
    // An owner change that arrives late (an older epoch) changes nothing.
    Own(sync, id, 1, 2);
    Tick(sync, 1450 * kMs, {Enemy(0x100, 0x11, 4, 51.0f)});
    CHECK(sync.OwnerOf(id) == 2);
}

TEST_CASE("objects: the AI hold's table and hook") {
    // bl from main+0x369df8 to the hold cave, which sits after the co-op cave.
    const std::uint32_t word = CoopHold::HookWord();
    CHECK((word >> 26) == 0x25);
    CHECK(CoopHold::kHookOffset + (static_cast<std::uint64_t>(word & 0x3ffffff) << 2) ==
          CoopHold::kCaveOffset);
    CHECK(CoopHold::kCaveOffset + CoopHold::kCave.size() <= CoopHold::kTableOffset);
    // Mode 1 sets the brain skip bit, mode 2 clears it, anything else changes nothing.
    CHECK(((0x1230u & CoopHold::MasksFor(1).and_mask) | CoopHold::MasksFor(1).or_mask) == 0x1231u);
    CHECK(((0x1231u & CoopHold::MasksFor(2).and_mask) | CoopHold::MasksFor(2).or_mask) == 0x1230u);
    CHECK(((0x1231u & CoopHold::MasksFor(0).and_mask) | CoopHold::MasksFor(0).or_mask) == 0x1231u);
    // Count, masks, then the components; empty entries and those past 64 are left out.
    std::vector<std::uint64_t> components{0x1111, 0, 0x2222};
    auto table = CoopHold::Table(components, CoopHold::MasksFor(1));
    const auto u32 = [&](std::size_t at) {
        std::uint32_t v = 0;
        std::memcpy(&v, table.data() + at, 4);
        return v;
    };
    const auto u64 = [&](std::size_t at) {
        std::uint64_t v = 0;
        std::memcpy(&v, table.data() + at, 8);
        return v;
    };
    CHECK(u32(0) == 2);
    CHECK(u32(4) == 0xffffffffu);
    CHECK(u32(8) == 1);
    CHECK(u64(0x10) == 0x1111);
    CHECK(u64(0x18) == 0x2222);
    components.assign(100, 0x3333);
    table = CoopHold::Table(components, CoopHold::MasksFor(2));
    CHECK(u32(0) == CoopHold::kMaxHeld);
    CHECK(u32(4) == 0xfffffffeu);
    // No enemy held: an empty table, so every brain runs as the game wants.
    table = CoopHold::Table({}, CoopHold::MasksFor(1));
    CHECK(u32(0) == 0);
}

TEST_CASE("objects: the AI hold's host table (Hookshot, no guest table)") {
    CoopHold::HostTable t;
    // Nothing held yet: every brain runs as the game wants.
    CHECK(t.Apply(0x1111, 0x1230u) == 0x1230u);
    t.Publish({0x1111, 0, 0x2222}, CoopHold::MasksFor(1));
    CHECK(t.Count() == 2);
    CHECK(t.Apply(0x1111, 0x1230u) == 0x1231u);
    CHECK(t.Apply(0x2222, 0x1230u) == 0x1231u);
    CHECK(t.Apply(0x3333, 0x1230u) == 0x1230u);
    CHECK(t.Apply(0, 0x1230u) == 0x1230u);
    // Mode 2 clears the bit; a component no longer listed runs its own AI again.
    t.Publish({0x2222}, CoopHold::MasksFor(2));
    CHECK(t.Apply(0x2222, 0x1231u) == 0x1230u);
    CHECK(t.Apply(0x1111, 0x1231u) == 0x1231u);
    // At most 64; past them nothing is held.
    std::vector<std::uint64_t> many;
    for (std::uint64_t i = 1; i <= 100; ++i) {
        many.push_back(0x10000 + i);
    }
    t.Publish(many, CoopHold::MasksFor(1));
    CHECK(t.Count() == CoopHold::kMaxHeld);
    CHECK(t.Apply(0x10000 + CoopHold::kMaxHeld, 0) == 1u);
    CHECK(t.Apply(0x10000 + CoopHold::kMaxHeld + 1, 0) == 0u);
    t.Clear();
    CHECK(t.Count() == 0);
    CHECK(t.Apply(0x10001, 0) == 0u);
}

namespace {
// Bongo Bongo's hand wraps as a runtime reports them (SetBongoHandWraps), put back as they were.
struct HandWraps {
    explicit HandWraps(bool both) : was(CoopObjects::BongoHandWraps()) { CoopObjects::SetBongoHandWraps(both); }
    ~HandWraps() { CoopObjects::SetBongoHandWraps(was); }
    HandWraps(const HandWraps&) = delete;
    HandWraps& operator=(const HandWraps&) = delete;
    bool was;
};
}  // namespace

TEST_CASE("objects: Bongo Bongo's hands are own_owner only with wraps 60 and 61 (patch 0099 / patches-v4 0076)") {
    using CoopObjects::PartOf;
    const auto id = [](std::uint64_t v) { return proto::ObjectId{proto::ObjectKind::placed, 0, v}; };
    constexpr std::uint8_t kBoss = proto::object_group::boss;
    const std::vector<CoopObjects::GroupInput> walk{
        {id(1), "Enemy_DungeonBoss_BongoBongo", {0, 0, 0}},
        {id(2), "Enemy_DungeonBoss_BongoBongo_LeftHand", {5, 0, 0}},
        {id(3), "Enemy_DungeonBoss_BongoBongo_RightHand", {-5, 0, 0}},
    };
    for (const char* hand : {"Enemy_DungeonBoss_BongoBongo_LeftHand", "Enemy_DungeonBoss_BongoBongo_RightHand"}) {
        INFO(hand);
        {
            // A runtime without the wraps (the emulator, an older kit, a v4 kit before 0076): the old rule, the body's
            // owner holds both hands, so the body owner's game never waits on a copy hand's answers.
            const HandWraps none(false);
            REQUIRE(PartOf(hand) != nullptr);
            CHECK_FALSE(PartOf(hand)->own_owner);
            CHECK(PartOf(hand)->boss);
            CHECK(std::string(PartOf(hand)->roots.front()) == "Enemy_DungeonBoss_BongoBongo");
            CHECK(CoopObjects::OrdersPartIndex("Enemy_DungeonBoss_BongoBongo", hand).has_value());
        }
        {
            const HandWraps both(true);
            REQUIRE(PartOf(hand) != nullptr);
            CHECK(PartOf(hand)->own_owner);
            CHECK(PartOf(hand)->boss);
            CHECK(std::string(PartOf(hand)->roots.front()) == "Enemy_DungeonBoss_BongoBongo");
        }
    }
    {
        const HandWraps none(false);
        const auto groups = CoopObjects::GroupsOf(walk);
        REQUIRE(groups.size() == 3);
        CHECK(groups[1] == proto::ObjectGroupEntry{id(2), id(1), kBoss});
        CHECK(groups[2] == proto::ObjectGroupEntry{id(3), id(1), kBoss});
    }
    {
        const HandWraps both(true);
        const auto groups = CoopObjects::GroupsOf(walk);
        REQUIRE(groups.size() == 3);
        CHECK(groups[1] == proto::ObjectGroupEntry{id(2), id(1), kBoss | proto::object_group::own_owner});
        CHECK(groups[2] == proto::ObjectGroupEntry{id(3), id(1), kBoss | proto::object_group::own_owner});
    }
    // Every other own_owner part keeps its rule either way (Morpha's tentacle, the sisters).
    for (bool both : {false, true}) {
        const HandWraps w(both);
        CHECK(PartOf("Enemy_DungeonBoss_Morpha_Tentacle")->own_owner);
        CHECK(PartOf("Enemy_DungeonBoss_Kotake")->own_owner);
    }
}

TEST_CASE("objects: group rules for parts and bosses") {
    using CoopObjects::IsBoss;
    using CoopObjects::PartOf;
    REQUIRE(PartOf("Enemy_DungeonBoss_BongoBongo_LeftHand") != nullptr);
    CHECK(std::string(PartOf("Enemy_DungeonBoss_BongoBongo_LeftHand")->roots.front()) ==
          "Enemy_DungeonBoss_BongoBongo");
    CHECK(PartOf("Enemy_DungeonBoss_BongoBongo_LeftHand")->boss);
    // design-boss-part-targets P6b: with both hand wraps each hand has a player of its own (own_owner), its orders
    // root is still the body (the test case "Bongo Bongo's hands are own_owner only with wraps 60 and 61" below).
    {
        const HandWraps both(true);
        CHECK(PartOf("Enemy_DungeonBoss_BongoBongo_LeftHand")->own_owner);
        CHECK(PartOf("Enemy_DungeonBoss_BongoBongo_RightHand")->own_owner);
    }
    CHECK(CoopObjects::OrdersPartIndex("Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_LeftHand").has_value());
    CHECK(CoopObjects::OrdersPartIndex("Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_BongoBongo_RightHand").has_value());
    // Phantom Ganon's painting show follows him (row 114).
    for (const char* show : {"Enemy_GhostPicturePerformer_PhantomGanon", "Enemy_GhostPicturePerformer_PhantomGanonHorse",
                             "Enemy_GhostPicturePerformer_PhantomGanonImitation",
                             "Enemy_GhostPicturePerformer_PhantomGanonHorse_Imitation"}) {
        REQUIRE(PartOf(show) != nullptr);
        CHECK(std::string(PartOf(show)->roots.front()) == "Enemy_DungeonBoss_PhantomGanon");
        CHECK(PartOf(show)->boss);
    }
    REQUIRE(PartOf("Enemy_Peahat_Larva") != nullptr);
    CHECK_FALSE(PartOf("Enemy_Peahat_Larva")->boss);
    // Independent larvae, the picture book and plain enemies are no parts.
    CHECK(PartOf("Enemy_Peahat_Larva_Independent") == nullptr);
    CHECK(PartOf("Enemy_DungeonBoss_BongoBongo_LeftHand_Dictionary") == nullptr);
    CHECK(PartOf("Enemy_Stalchild") == nullptr);
    CHECK(PartOf("Enemy_DungeonBoss_BongoBongo") == nullptr);
    CHECK(IsBoss("Enemy_DungeonBoss_Volvagia"));
    CHECK(IsBoss("Enemy_MiddleBoss_DarkLink"));
    CHECK(IsBoss("Enemy_DeadHand"));
    CHECK(IsBoss("Enemy_KotakeKoumeBattleManager"));
    CHECK_FALSE(IsBoss("Enemy_DungeonBoss_Volvagia_Dictionary"));
    CHECK_FALSE(IsBoss("Enemy_Stalchild"));
    CHECK_FALSE(IsBoss("Enemy_Dodongo"));
}

TEST_CASE("ai-turns: TurnsAsEnemy lists the big melee kinds only, never a boss or part") {
    // Every variant of these kinds the game has (romfs Pack/Actor, 2026-11-24).
    for (const char* name : {"Enemy_Moblin", "Enemy_Moblin_Club", "Enemy_Lizalfos", "Enemy_Dinolfos", "Enemy_Stalfos",
                             "Enemy_Stalfos_Weak", "Enemy_Stalfos_ForChild", "Enemy_Stalfos_AlwaysRespawn",
                             "Enemy_LikeLike", "Enemy_IronKnuckle_Black", "Enemy_IronKnuckle_White",
                             "Enemy_IronKnuckle_Silver"}) {
        CAPTURE(name);
        CHECK(CoopObjects::TurnsAsEnemy(name));
        CHECK_FALSE(CoopObjects::IsBossOrPart(name));
    }
    for (const char* name : {"Enemy_Keese", "Enemy_Tektite", "Enemy_Poe_Amy", "Enemy_Dodongo", "Enemy_Ganondorf",
                             "Enemy_Wolfos_White", "Enemy_Anubis", "Enemy_Stalfos_Haribote", "Enemy_Dinolfos_Haribote",
                             "Enemy_MoblinClub_ShockWave", "Enemy_Moblin_Dictionary", "Enemy_IronKnuckle", ""}) {
        CAPTURE(name);
        CHECK_FALSE(CoopObjects::TurnsAsEnemy(name));
    }
}

TEST_CASE("objects: one-on-one fighters stay plain enemies (no boss group), Anubis keeps its target (enemy survey)") {
    // Their AI chases only its owner's Link: the boss bit (server boss rules, turns at 40 m) would pass them between
    // players, the mob shuttle of review-geno-0119-4 (plain turns are limited to TurnsAsEnemy kinds). Not a boss group.
    using CoopObjects::GroupInput;
    const auto id = [](std::uint64_t v) { return proto::ObjectId{proto::ObjectKind::placed, 0, v}; };
    for (const char* name : {"Enemy_IronKnuckle_Black", "Enemy_IronKnuckle_Silver", "Enemy_Poe_Amy", "Enemy_Poe_Beth",
                             "Enemy_Poe_Joelle", "Enemy_Stalfos", "Enemy_Stalfos_Weak", "Enemy_Lizalfos",
                             "Enemy_Dinolfos", "Enemy_Wolfos_White", "Enemy_Moblin_Club"}) {
        CAPTURE(name);
        CHECK_FALSE(CoopObjects::IsBossOrPart(name));
        for (const auto& g : CoopObjects::GroupsOf(std::vector<GroupInput>{{id(1), name, {0, 0, 0}}})) {
            CHECK((g.flags & proto::object_group::boss) == 0);
        }
    }
    CHECK(CoopObjects::KeepsTarget("Enemy_Anubis"));
    CHECK(CoopObjects::KeepsTarget("Enemy_Anubis_MagicField"));
    CHECK_FALSE(CoopObjects::KeepsTarget("Enemy_Stalfos"));
    // Row 287: Phantom Ganon takes no turns while he rides the paintings (phase 1), only after.
    for (const char* a : {"Appear", "Run", "RideJumpAttack_Start", "RideJumpAttack_Loop", "RideJumpAttack_Attack",
                          "RideJumpAttack_End"}) {
        CAPTURE(a);
        CHECK(CoopObjects::RidesThePaintings("Enemy_DungeonBoss_PhantomGanon", a));
        CHECK_FALSE(CoopObjects::RidesThePaintings("Enemy_DungeonBoss_Ganondorf", a));
    }
    CHECK_FALSE(CoopObjects::RidesThePaintings("Enemy_DungeonBoss_PhantomGanon", "Fly"));
    CHECK_FALSE(CoopObjects::RidesThePaintings("Enemy_DungeonBoss_PhantomGanon", "SmallDamage"));
    CHECK_FALSE(CoopObjects::RidesThePaintings("Enemy_PhantomGanonHorse", "Run"));
}

TEST_CASE("objects: a pair or pack of one family is one group under its lowest id (pair survey)") {
    using CoopObjects::GroupInput;
    const auto id = [](std::uint64_t v) { return proto::ObjectId{proto::ObjectKind::placed, 0, v}; };
    constexpr std::uint8_t kBoss = proto::object_group::boss;
    CHECK(CoopObjects::PackFamily("Enemy_Lizalfos") == "lizalfos");
    CHECK(CoopObjects::PackFamily("Enemy_Dinolfos") == "lizalfos");
    CHECK(CoopObjects::PackFamily("Enemy_Wolfos_White") == "wolfos");
    CHECK(CoopObjects::PackFamily("Enemy_Stalfos_Weak") == "stalfos");
    CHECK(CoopObjects::PackFamily("Enemy_Lizalfos_Dictionary").empty());
    CHECK(CoopObjects::PackFamily("Enemy_Stalfos_Haribote").empty());
    // lizalfos-sync-0131: the Dodongo's Cavern mid-boss pair is one pair AI (CoopSwitch), never mixed with a plain pack.
    CHECK(CoopObjects::PackFamily("Enemy_MiddleBoss_Lizalfos") == "middleboss_lizalfos");
    CHECK(CoopObjects::MiddleBossPair(CoopObjects::PackFamily("Enemy_MiddleBoss_Lizalfos")));
    CHECK_FALSE(CoopObjects::MiddleBossPair(CoopObjects::PackFamily("Enemy_Lizalfos")));
    CHECK(CoopObjects::PackFamily("Enemy_Keese").empty());
    // fix-ironknuckle-sit-0144: the Reference-linked throne pair (Black + White) is one family; the Silver too (alone in
    // its rooms: nothing sent); never Nabooru's mid-boss knuckle, the forms or the dictionary models.
    CHECK(CoopObjects::PackFamily("Enemy_IronKnuckle_Black") == "ironknuckle");
    CHECK(CoopObjects::PackFamily("Enemy_IronKnuckle_White") == "ironknuckle");
    CHECK(CoopObjects::PackFamily("Enemy_IronKnuckle_Silver") == "ironknuckle");
    CHECK(CoopObjects::PackFamily("Enemy_MiddleBoss_IronKnuckle_Nabooru").empty());
    CHECK(CoopObjects::PackFamily("Enemy_IronKnuckle_Black_Dictionary").empty());
    CHECK(CoopObjects::PackFamily("CoopForm_IronKnuckle_Black").empty());
    {  // fix-ironknuckle-sit-0144: Inside Ganon's Castle room 24's thrones (Banc places, 8 m apart): one group under the
       // White's lower id, no boss bit, so one game owns both and the seated one stands up where its partner died.
        const proto::ObjectId white = id(0x489228920fa0060bull);
        const proto::ObjectId black = id(0x6b81391bef01efe8ull);
        const std::vector<GroupInput> walk{{black, "Enemy_IronKnuckle_Black", {-4.756f, 149.647f, -20.678f}},
                                           {white, "Enemy_IronKnuckle_White", {-4.756f, 149.647f, -28.654f}}};
        const auto g = CoopObjects::GroupsOf(walk);
        REQUIRE(g.size() == 1);
        CHECK(g[0] == proto::ObjectGroupEntry{black, white, 0});
        // The White dead and gone first: the Black is on its own again (said once), with the owner it had.
        const std::vector<GroupInput> alone{{black, "Enemy_IronKnuckle_Black", {-4.756f, 149.647f, -20.678f}}};
        const std::map<proto::ObjectId, proto::ObjectId> linked{{black, white}};
        const auto a = CoopObjects::GroupsOf(alone, linked);
        REQUIRE(a.size() == 1);
        CHECK(a[0] == proto::ObjectGroupEntry{black, black, 0});
        // On the throne a knuckle takes no life: a hit there is no stun (N4 says nothing); off it, as any enemy.
        CHECK(CoopObjects::SeatedTakesNoHit("Enemy_IronKnuckle_White", "Sit"));
        CHECK(CoopObjects::SeatedTakesNoHit("Enemy_IronKnuckle_Black", "StandUp"));
        CHECK_FALSE(CoopObjects::SeatedTakesNoHit("Enemy_IronKnuckle_Black", "Walk"));
        CHECK_FALSE(CoopObjects::SeatedTakesNoHit("Enemy_IronKnuckle_Black", ""));
        CHECK_FALSE(CoopObjects::SeatedTakesNoHit("Enemy_Redead", "Sit"));
        CHECK_FALSE(CoopObjects::SeatedTakesNoHit("Enemy_MiddleBoss_IronKnuckle_Nabooru", "Sit"));
        // Spirit Temple's lone Silver keeps the plain N4 rule (a hit on its seated copy hands it over, as before).
        CHECK_FALSE(CoopObjects::SeatedTakesNoHit("Enemy_IronKnuckle_Silver", "Sit"));
        // A Spirit Temple Silver alone in its room: nothing sent.
        CHECK(CoopObjects::GroupsOf(std::vector<GroupInput>{{id(3), "Enemy_IronKnuckle_Silver", {0, 0, 0}}}).empty());
    }
    {  // a Lizalfos pair 5 m apart: one group, never the boss bit (geno-fix-0119); one 40 m off stays alone (nothing sent)
        const std::vector<GroupInput> walk{{id(4), "Enemy_Lizalfos", {0, 0, 0}},
                                           {id(9), "Enemy_Dinolfos", {5, 0, 0}},
                                           {id(2), "Enemy_Lizalfos", {40, 0, 0}}};
        const auto g = CoopObjects::GroupsOf(walk);
        REQUIRE(g.size() == 1);
        CHECK(g[0] == proto::ObjectGroupEntry{id(9), id(4), 0});
        for (const auto& e : g) CHECK((e.flags & kBoss) == 0);
    }
    {  // lizalfos-sync-0131 (Arc): the mid-boss pair, one fighting and one 60 m off at its safe place: one group
       // under the lowest id, every entry with the boss bit (the root's own lock too), so one game owns both and
       // its turns move both; a plain Lizalfos beside them stays out of it (its own family, no boss bit).
        const std::vector<GroupInput> walk{{id(8), "Enemy_MiddleBoss_Lizalfos", {0, 0, 0}},
                                           {id(5), "Enemy_MiddleBoss_Lizalfos", {60, 0, 0}},
                                           {id(1), "Enemy_Lizalfos", {2, 0, 0}}};
        const auto g = CoopObjects::GroupsOf(walk);
        REQUIRE(g.size() == 2);
        CHECK(g[0] == proto::ObjectGroupEntry{id(5), id(5), kBoss});
        CHECK(g[1] == proto::ObjectGroupEntry{id(8), id(5), kBoss});
        // Its partner dead and gone: the one left is a boss of its own again (its own boss lock).
        const std::vector<GroupInput> alone{{id(8), "Enemy_MiddleBoss_Lizalfos", {0, 0, 0}}};
        const std::map<proto::ObjectId, proto::ObjectId> linked{{id(8), id(5)}};
        const auto a = CoopObjects::GroupsOf(alone, linked);
        REQUIRE(a.size() == 1);
        CHECK(a[0] == proto::ObjectGroupEntry{id(8), id(8), kBoss});
        // A late entrant whose walk has the pair under the other's place picks the same root (lowest id).
        const std::vector<GroupInput> late{{id(5), "Enemy_MiddleBoss_Lizalfos", {3, 0, 0}},
                                           {id(8), "Enemy_MiddleBoss_Lizalfos", {-40, 0, 0}}};
        const auto l = CoopObjects::GroupsOf(late);
        REQUIRE(l.size() == 2);
        CHECK(l[1] == proto::ObjectGroupEntry{id(8), id(5), kBoss});
    }
    {  // three plain Wolfos: one group under the lowest id, no boss bit; the root itself sends nothing new
        const std::vector<GroupInput> walk{{id(7), "Enemy_Wolfos", {0, 0, 0}},
                                           {id(3), "Enemy_Wolfos", {10, 0, 0}},
                                           {id(5), "Enemy_Wolfos", {20, 0, 0}}};
        const auto g = CoopObjects::GroupsOf(walk);
        REQUIRE(g.size() == 2);
        CHECK(g[0] == proto::ObjectGroupEntry{id(5), id(3), 0});
        CHECK(g[1] == proto::ObjectGroupEntry{id(7), id(3), 0});
    }
    {  // a white Wolfos in a plain pack: one group under the plain root, no boss bit (geno-fix-0119)
        const std::vector<GroupInput> walk{{id(3), "Enemy_Wolfos", {0, 0, 0}},
                                           {id(6), "Enemy_Wolfos_White", {4, 0, 0}}};
        const auto g = CoopObjects::GroupsOf(walk);
        REQUIRE(g.size() == 1);
        CHECK(g[0] == proto::ObjectGroupEntry{id(6), id(3), 0});
    }
    {  // the root gone (killed): a member linked to it goes on its own, once
        const std::vector<GroupInput> walk{{id(9), "Enemy_Wolfos", {5, 0, 0}}};
        const std::map<proto::ObjectId, proto::ObjectId> linked{{id(9), id(4)}};
        const auto g = CoopObjects::GroupsOf(walk, linked);
        REQUIRE(g.size() == 1);
        CHECK(g[0] == proto::ObjectGroupEntry{id(9), id(9), 0});
        CHECK(CoopObjects::GroupsOf(walk).empty());  // never linked: a lone wolf sends nothing
    }
}

TEST_CASE("objects: GroupsOf picks the root by name, then the nearest in reach") {
    using CoopObjects::GroupInput;
    const auto id = [](std::uint64_t v) { return proto::ObjectId{proto::ObjectKind::placed, 0, v}; };
    constexpr std::uint8_t kBoss = proto::object_group::boss;
    std::vector<GroupInput> walk{
        {id(1), "Enemy_DungeonBoss_BongoBongo", {0, 0, 0}},
        {id(2), "Enemy_DungeonBoss_BongoBongo_LeftHand", {500, 0, 0}},  // any reach
        {id(3), "Enemy_Dodongo", {0, 0, 0}},
        {id(4), "Enemy_Dodongo", {20, 0, 0}},
        {id(5), "Enemy_Dodongo_Attention", {19, 0, 0}},  // nearest: 4
        {id(6), "Enemy_Dodongo_Attention", {200, 0, 0}},  // none within 10 m, never linked: no entry
        {id(7), "Enemy_Stalchild", {0, 0, 0}},            // no group, no entry
    };
    const HandWraps both(true);  // (the hands' own_owner needs both hand wraps)
    auto groups = CoopObjects::GroupsOf(walk);
    REQUIRE(groups.size() == 3);
    CHECK(groups[0] == proto::ObjectGroupEntry{id(1), id(1), kBoss});
    // (design-boss-part-targets P6b: Bongo Bongo's hands are own_owner parts, a player each)
    CHECK(groups[1] == proto::ObjectGroupEntry{id(2), id(1), kBoss | proto::object_group::own_owner});
    CHECK(groups[2] == proto::ObjectGroupEntry{id(5), id(4), 0});
    // A part linked before keeps its root out to 1.25 x the reach (12.5 m)...
    std::map<proto::ObjectId, proto::ObjectId> linked{{id(5), id(4)}, {id(6), id(3)}};
    walk[4].position = {32, 0, 0};  // 12 m from 4, 4 is still the only one in 12.5 m
    groups = CoopObjects::GroupsOf(walk, linked);
    REQUIRE(groups.size() == 4);
    CHECK(groups[2] == proto::ObjectGroupEntry{id(5), id(4), 0});
    // ...and one whose root is out of reach goes on its own, once.
    CHECK(groups[3] == proto::ObjectGroupEntry{id(6), id(6), 0});
    walk[4].position = {33, 0, 0};  // 13 m: past 12.5, and no other root within 10 m
    groups = CoopObjects::GroupsOf(walk, linked);
    CHECK(groups[2] == proto::ObjectGroupEntry{id(5), id(5), 0});
    // The battle manager wins over Twinrova for the witches.
    walk = {
        {id(10), "Enemy_DungeonBoss_Twinrova", {0, 0, 0}},
        {id(11), "Enemy_DungeonBoss_Kotake", {0, 0, 0}},
        {id(12), "Enemy_KotakeKoumeBattleManager", {90, 0, 0}},
    };
    groups = CoopObjects::GroupsOf(walk);
    REQUIRE(groups.size() == 3);
    CHECK(groups[0] == proto::ObjectGroupEntry{id(10), id(12), kBoss});
    // (issue #150 phase 4: a witch is an own_owner part, a player of her own; the fused Twinrova a plain one)
    const std::uint8_t kOwnWitch = kBoss | proto::object_group::own_owner;
    CHECK(groups[1] == proto::ObjectGroupEntry{id(11), id(12), kOwnWitch});
    CHECK(groups[2] == proto::ObjectGroupEntry{id(12), id(12), kBoss});
    // Without the manager the witches are Twinrova's.
    walk.pop_back();
    groups = CoopObjects::GroupsOf(walk);
    REQUIRE(groups.size() == 2);
    CHECK(groups[1] == proto::ObjectGroupEntry{id(11), id(10), kOwnWitch});
    // The entries pass the codec.
    proto::ObjectGroup g;
    g.entries = groups;
    const auto bytes = proto::encode(g);
    REQUIRE(bytes.has_value());
    proto::Message back;
    CHECK(proto::decode(*bytes, back) == proto::Error::none);
    CHECK(std::get<proto::ObjectGroup>(back) == g);
}

TEST_CASE("objects: OBJECT_GROUP follows the presence, on a change and with each presence") {
    Sync sync;
    std::vector<Seen> walk{Enemy(0x100, 0x11, 4, 0.0f, "Enemy_DungeonBoss_Dodongo"),
                           Enemy(0x200, 0x22, 1, 5.0f, "Enemy_BabyDodongo")};
    auto step = Tick(sync, 1000 * kMs, walk);
    // Presence first, then the group.
    REQUIRE(step.send.size() >= 2);
    std::size_t present_at = step.send.size(), group_at = step.send.size();
    for (std::size_t i = 0; i < step.send.size(); ++i) {
        if (std::holds_alternative<proto::ObjectPresent>(step.send[i])) present_at = i;
        if (std::holds_alternative<proto::ObjectGroup>(step.send[i])) group_at = i;
    }
    REQUIRE(group_at < step.send.size());
    CHECK(present_at < group_at);
    const auto group = All<proto::ObjectGroup>(step).at(0);
    REQUIRE(group.entries.size() == 2);
    const auto boss = sync.IdOf(0x100);
    const auto hand = sync.IdOf(0x200);
    REQUIRE(boss);
    REQUIRE(hand);
    for (const auto& e : group.entries) {
        CHECK(e.root == *boss);
        CHECK(e.flags == proto::object_group::boss);
    }
    // Nothing changed, no presence due: no group.
    step = Tick(sync, 1100 * kMs, walk);
    CHECK(All<proto::ObjectGroup>(step).empty());
    // With the next presence (2 s), again.
    step = Tick(sync, 3100 * kMs, walk);
    CHECK(All<proto::ObjectGroup>(step).size() == 1);
    // The boss leaves the walk: the hand follows nobody.
    walk.erase(walk.begin());
    bool alone = false;
    for (std::uint64_t t = 3200; t < 6000 && !alone; t += 100) {
        step = Tick(sync, t * kMs, walk);
        for (const auto& g : All<proto::ObjectGroup>(step)) {
            alone = alone || (g.entries.size() == 1 && g.entries[0].root == *hand);
        }
    }
    CHECK(alone);
    // Sent once: the next presence has no group left to send.
    for (std::uint64_t t = 6000; t < 9000; t += 100) {
        step = Tick(sync, t * kMs, walk);
        CHECK(All<proto::ObjectGroup>(step).empty());
    }
    // A walk with no group sends none.
    Sync plain;
    step = Tick(plain, 1000 * kMs, {Enemy(0x300, 0x33, 2)});
    CHECK(All<proto::ObjectGroup>(step).empty());
    // A stray part whose root is not loaded, never linked here: nothing
    // (no boss lock for it, and no undoing another game's link).
    Sync stray;
    step = Tick(stray, 1000 * kMs, {Enemy(0x400, 0x44, 1, 0.0f, "Enemy_Gohma_Larva")});
    CHECK(All<proto::ObjectGroup>(step).empty());
}

TEST_CASE("objects: OBJECT_OWNER is logged on a change, not on every repeat") {
    CoopObjects::OwnerLog log;
    proto::ObjectOwner a;
    a.id.value = 0x1234;
    a.owner = 2;
    a.epoch = 1;
    CHECK(log.Changed(a));
    CHECK_FALSE(log.Changed(a));  // the 10 s repeat
    CHECK_FALSE(log.Changed(a));
    proto::ObjectOwner b = a;
    b.id.value = 0x5678;
    CHECK(log.Changed(b));  // another object
    a.epoch = 2;
    CHECK(log.Changed(a));  // a new epoch
    a.owner = 1;
    CHECK(log.Changed(a));  // a new owner
    CHECK_FALSE(log.Changed(a));
    a.group = 7;
    CHECK(log.Changed(a));  // joined a group (issue 105)
    CHECK_FALSE(log.Changed(a));
    log.Clear();
    CHECK(log.Changed(a));
}

// Issue 101: an enemy that chases a player from afar in that player's game.
namespace {

// Runs a copy at x from `from` ms to `to` ms: each 33 ms the game's frame
// pulls it `step` metres towards x = 0 from where the Mover put it, each
// 66 ms a walk. The flags of the last OBJECT_PRESENT sent, if any.
std::optional<std::uint8_t> Drift(Sync& sync, std::uint64_t from, std::uint64_t to, float x,
                                  float step, std::uint8_t self = 1) {
    std::optional<std::uint8_t> flags;
    for (std::uint64_t t = from; t < to; t += 33) {
        sync.NoteDrift(0x100, {x, 0.0f, 0.0f}, {x - step, 0.0f, 0.0f}, t * kMs);
        if ((t - from) % 66 == 0) {
            for (const auto& p : All<proto::ObjectPresent>(
                     Tick(sync, t * kMs, {Enemy(0x100, 0x11, 2, x, "Enemy_Peahat_Larva_Independent")},
                          self))) {
                REQUIRE(p.objects.size() == 1);
                flags = p.objects[0].flags;
            }
        }
    }
    return flags;
}

constexpr std::uint8_t kTargeting = proto::object_presence::targeting;

} // namespace

TEST_CASE("objects: a copy whose own AI pulls it at our Link for 1 s is flagged as chasing us") {
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(sync, 0, {Enemy(0x100, 0x11, 2, 20.0f, "Enemy_Peahat_Larva_Independent")});
    Own(sync, *sync.IdOf(0x100), 2);
    Tick(sync, 1 * kMs, {Enemy(0x100, 0x11, 2, 20.0f, "Enemy_Peahat_Larva_Independent")});

    // Under 1 s: nothing yet.
    auto flags = Drift(sync, 10, 900, 20.0f, 0.1f);
    CHECK_FALSE(flags.has_value());
    flags = Drift(sync, 900, 1200, 20.0f, 0.1f);
    REQUIRE(flags);
    CHECK((*flags & kTargeting) != 0);
    // Held still again: the flag stays 2 s, then goes.
    flags = Drift(sync, 1200, 3000, 20.0f, 0.0f);
    CHECK_FALSE(flags.has_value());  // no change, no repeat within 2 s
    flags = Drift(sync, 3000, 3600, 20.0f, 0.0f);
    REQUIRE(flags);
    CHECK((*flags & kTargeting) == 0);
}

TEST_CASE("objects: no chase when the copy goes away, is too far, ours, or the run has gaps") {
    auto run = [](float x, float step, std::uint8_t owner) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Enemy(0x100, 0x11, 2, x, "Enemy_Peahat_Larva_Independent")});
        Own(sync, *sync.IdOf(0x100), owner);
        const auto flags = Drift(sync, 10, 3000, x, step);
        return flags && (*flags & kTargeting) != 0;
    };
    CHECK(run(20.0f, 0.1f, 2));        // the chase itself
    CHECK_FALSE(run(20.0f, -0.1f, 2)); // pulled away from our Link
    CHECK_FALSE(run(45.0f, 0.1f, 2));  // over 40 m away
    CHECK_FALSE(run(20.0f, 0.01f, 2)); // under 2 cm a frame: the Mover's own noise
    CHECK_FALSE(run(20.0f, 0.1f, 1));  // ours: the Mover does not place it

    // A step every 500 ms is no run.
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(sync, 0, {Enemy(0x100, 0x11, 2, 20.0f, "Enemy_Peahat_Larva_Independent")});
    Own(sync, *sync.IdOf(0x100), 2);
    for (std::uint64_t t = 10; t < 3000; t += 500) {
        sync.NoteDrift(0x100, {20.0f, 0.0f, 0.0f}, {19.0f, 0.0f, 0.0f}, t * kMs);
    }
    const auto present =
        All<proto::ObjectPresent>(Tick(sync, 3000 * kMs, {Enemy(0x100, 0x11, 2, 20.0f, "Enemy_Peahat_Larva_Independent")}));
    for (const auto& p : present) {
        CHECK((p.objects[0].flags & kTargeting) == 0);
    }
}

TEST_CASE("objects: an enemy of ours that comes at our Link is flagged too (a fight to the server)") {
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(sync, 0, {Enemy(0x100, 0x11, 2, 20.0f)});
    Own(sync, *sync.IdOf(0x100), 1);
    std::optional<std::uint8_t> flags;
    float x = 20.0f;
    for (std::uint64_t t = 66; t <= 1500; t += 66) {
        x -= 0.2f;  // 3 m/s towards our Link
        for (const auto& p : All<proto::ObjectPresent>(Tick(sync, t * kMs, {Enemy(0x100, 0x11, 2, x)}))) {
            flags = p.objects[0].flags;
        }
    }
    REQUIRE(flags);
    CHECK((*flags & kTargeting) != 0);

    // Walking away is no chase.
    Sync away;
    away.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(away, 0, {Enemy(0x100, 0x11, 2, 20.0f)});
    Own(away, *away.IdOf(0x100), 1);
    x = 20.0f;
    for (std::uint64_t t = 66; t <= 3000; t += 66) {
        x += 0.2f;
        for (const auto& p : All<proto::ObjectPresent>(Tick(away, t * kMs, {Enemy(0x100, 0x11, 2, x)}))) {
            CHECK((p.objects[0].flags & kTargeting) == 0);
        }
    }
}

// Issue 133: enemy kills not always shared; issue 132: room enemies that only
// woke in their owner's game.
namespace {

Seen Acting(std::uint64_t address, std::uint64_t hash, std::optional<std::int32_t> life, float x,
            const std::string& animation, std::string name = "Enemy_Dekubaba") {
    Seen s = Enemy(address, hash, life.value_or(1), x, std::move(name));
    if (!life) {
        s.life.reset();  // the big Skulltula: no life we can read
    }
    s.animation = proto::Animation{animation, 0.0f, 1.0f};
    return s;
}

proto::ObjectSample OwnerSample(const proto::ObjectId& id, std::uint8_t owner, std::uint64_t t,
                                float x, std::int32_t life, const std::string& animation) {
    proto::ObjectSample s;
    s.player_number = owner;
    s.id = id;
    s.state.time = {t, 1};
    s.state.position = proto::Vec3{x, 0.0f, 0.0f};
    s.state.life = proto::ObjectLife{life, 2};
    s.state.animation = proto::Animation{animation, 0.0f, 1.0f};
    return s;
}

proto::ObjectRemove Dead(const proto::ObjectId& id, std::uint8_t owner,
                         proto::RemoveReason reason = proto::RemoveReason::dead) {
    proto::ObjectRemove r;
    r.player_number = owner;
    r.id = id;
    r.reason = reason;
    return r;
}

} // namespace

TEST_CASE("objects: an owner from before an enemy unloaded does not outlive it (issue 133)") {
    // The Lixyas run: the Skullwalltula went to player 2 at epoch 1, left
    // player 1's walk, and the server, with nobody holding it, made it anew
    // owned by player 1 at epoch 0. Player 1 kept "player 2, epoch 1",
    // dropped every later owner as old, and sent its own kill to itself.
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 1)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2, 1);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 1)});
    CHECK(sync.OwnerOf(id) == 2);
    Tick(sync, 20 * kMs, {});
    Tick(sync, 30 * kMs, {});
    CHECK(sync.OwnerOf(id) == 0);  // gone with it
    Own(sync, id, 2, 1);           // the server's last word on it, while unloaded
    Tick(sync, 40 * kMs, {});
    CHECK(sync.OwnerOf(id) == 0);
    // Loaded again, the server's new owner at epoch 0 is taken.
    Tick(sync, 2000 * kMs, {Enemy(0x200, 0x11, 1)});
    Own(sync, id, 1, 0);
    auto step = Tick(sync, 2010 * kMs, {Enemy(0x200, 0x11, 1)});
    CHECK(sync.OwnerOf(id) == 1);
    CHECK(All<proto::ObjectSample>(step).size() == 1);  // ours: its state goes out
    // Our own kill is no DAMAGE to ourselves; it is said dead.
    Tick(sync, 2100 * kMs, {Enemy(0x200, 0x11, 0)});
    CHECK(All<proto::Damage>(Tick(sync, 2300 * kMs, {Enemy(0x200, 0x11, 0)})).empty());

    // A reconnect: the server's epochs start again, so the owners are forgotten.
    Sync again;
    Tick(again, 0, {Enemy(0x100, 0x11, 1)});
    const proto::ObjectId id2 = *again.IdOf(0x100);
    Own(again, id2, 2, 3);
    Tick(again, 10 * kMs, {Enemy(0x100, 0x11, 1)});
    again.ForgetOwners();
    Own(again, id2, 1, 0);
    Tick(again, 20 * kMs, {Enemy(0x100, 0x11, 1)});
    CHECK(again.OwnerOf(id2) == 1);
}

TEST_CASE("objects: a hit before the owner is known is kept and sent once it is (issue 133)") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 6)});
    CHECK(All<proto::Damage>(Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 5)})).empty());
    CHECK(All<proto::Damage>(Tick(sync, 500 * kMs, {Enemy(0x100, 0x11, 5)})).empty());
    Own(sync, *sync.IdOf(0x100), 2, 3);
    auto damage = All<proto::Damage>(Tick(sync, 600 * kMs, {Enemy(0x100, 0x11, 5)}));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].amount == 1);
    CHECK(damage[0].epoch == 3);

    // Kept 2 s at most: an owner known later gets nothing.
    Sync late;
    Tick(late, 0, {Enemy(0x100, 0x11, 6)});
    Tick(late, 10 * kMs, {Enemy(0x100, 0x11, 5)});
    CHECK(All<proto::Damage>(Tick(late, 2100 * kMs, {Enemy(0x100, 0x11, 5)})).empty());
    Own(late, *late.IdOf(0x100), 2);
    CHECK(All<proto::Damage>(Tick(late, 2200 * kMs, {Enemy(0x100, 0x11, 5)})).empty());
}

TEST_CASE("objects: a copy we killed is never healed back, and the hit is sent again twice at most") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 0)});
    REQUIRE(All<proto::Damage>(Tick(sync, 130 * kMs, {Enemy(0x100, 0x11, 0)})).size() == 1);

    // The owner's enemy still has its life after the hold: no heal, DAMAGE again.
    for (const std::uint64_t t : {1200, 2300}) {
        sync.Receive(OwnerSample(id, 2, t * kMs, 0.0f, 2, "Wait"));
        auto step = Tick(sync, t * kMs, {Enemy(0x100, 0x11, 0)});
        CHECK(step.writes.empty());
        auto damage = All<proto::Damage>(step);
        REQUIRE(damage.size() == 1);
        CHECK(damage[0].amount == 2);
    }
    // After that nothing more is sent, and the copy is not written up either (the native rule: no game
    // path raises an enemy's life; its game's kill stands).
    sync.Receive(OwnerSample(id, 2, 3400 * kMs, 0.0f, 2, "Wait"));
    auto step = Tick(sync, 3400 * kMs, {Enemy(0x100, 0x11, 0)});
    CHECK(All<proto::Damage>(step).empty());
    CHECK(step.writes.empty());
}

TEST_CASE("objects: an enemy of ours that died is said dead to the others, even with no life read") {
    CHECK(CoopObjects::IsDeathAnimation("Die"));
    CHECK(CoopObjects::IsDeathAnimation("Dead_Fall"));
    CHECK(CoopObjects::IsDeathAnimation("Damage_Death"));
    CHECK(CoopObjects::IsDeathAnimation("Die02"));
    CHECK_FALSE(CoopObjects::IsDeathAnimation("Dive"));
    CHECK_FALSE(CoopObjects::IsDeathAnimation("Wait"));
    CHECK_FALSE(CoopObjects::IsDeathAnimation("Deadline"));

    Sync sync;
    const std::vector<Seen> rest = {Acting(0x100, 0x11, 2, 1.0f, "Wait"),
                                    Acting(0x200, 0x22, std::nullopt, 2.0f, "Wait", "Enemy_Skulltula"),
                                    Acting(0x300, 0x33, 2, 3.0f, "Wait")};
    Tick(sync, 0, rest);
    for (const std::uint64_t a : {0x100, 0x200, 0x300}) {
        Own(sync, *sync.IdOf(a), 1, 4);
    }
    Tick(sync, 10 * kMs, rest);
    // 0x100 read at life 0, 0x200 (no life) plays its death, 0x300 just unloads.
    Tick(sync, 100 * kMs, {Acting(0x100, 0x11, 0, 1.0f, "Die"),
                           Acting(0x200, 0x22, std::nullopt, 2.0f, "Dead_Fall", "Enemy_Skulltula"),
                           Acting(0x300, 0x33, 2, 3.0f, "Wait")});
    Tick(sync, 200 * kMs, {});
    const auto removes = All<proto::ObjectRemove>(Tick(sync, 300 * kMs, {}));
    REQUIRE(removes.size() == 2);
    std::set<std::uint64_t> said;
    for (const auto& r : removes) {
        CHECK(r.reason == proto::RemoveReason::dead);
        CHECK(r.epoch == 4);
        said.insert(r.id.value);
    }
    CHECK(said == std::set<std::uint64_t>{0x11, 0x22});
}

TEST_CASE("objects: a copy its owner said dead loses its life, and is deleted 3 s later if still here") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)}, 2);
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    // A remove that is not a death (nor a gone: enemy-left-0116) changes nothing here.
    sync.Receive(Dead(id, 1, proto::RemoveReason::picked_up));
    CHECK(Tick(sync, 500 * kMs, {Enemy(0x100, 0x11, 2)}, 2).writes.empty());
    CHECK(sync.OwnerOf(id) == 1);

    sync.Receive(Dead(id, 1));
    auto step = Tick(sync, 1000 * kMs, {Enemy(0x100, 0x11, 2)}, 2);
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 0);
    CHECK(sync.OwnerOf(id) == 0);  // nobody's: no samples, poses or plays
    Tick(sync, 3900 * kMs, {Enemy(0x100, 0x11, 0)}, 2);
    CHECK(sync.Removes().empty());
    Tick(sync, 4000 * kMs, {Enemy(0x100, 0x11, 0)}, 2);
    CHECK(sync.Removes() == std::vector<std::uint64_t>{0x100});
    // No DAMAGE for a fall we wrote.
    step = Tick(sync, 4100 * kMs, {Enemy(0x100, 0x11, 0)}, 2);
    CHECK(All<proto::Damage>(step).empty());
}

namespace {

// A copy at x whose own AI plays `ours` while the owner's samples say
// `owners`, walked every 66 ms from `from` to `to` ms. The flags of the last
// OBJECT_PRESENT sent, if any.
std::optional<std::uint8_t> Wake(Sync& sync, const proto::ObjectId& id, std::uint64_t from,
                                 std::uint64_t to, float x, const std::string& ours,
                                 const std::string& owners) {
    std::optional<std::uint8_t> flags;
    for (std::uint64_t t = from; t < to; t += 66) {
        sync.Receive(OwnerSample(id, 2, t * kMs, x, 2, owners));
        for (const auto& p :
             All<proto::ObjectPresent>(Tick(sync, t * kMs, {Acting(0x100, 0x11, 2, x, ours)}))) {
            flags = p.objects[0].flags;
        }
    }
    return flags;
}

} // namespace

TEST_CASE("objects: a copy whose own AI acts near our Link is flagged targeting (issue 132)") {
    auto run = [](float x, const std::string& ours, bool wake) {
        Sync sync;
        sync.SetWake(wake);
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Acting(0x100, 0x11, 2, x, "Wait_Ground")});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        const auto flags = Wake(sync, id, 10, 1500, x, ours, "Wait_Ground");
        return flags && (*flags & kTargeting) != 0;
    };
    CHECK(run(5.0f, "Appear", true));             // rises for our Link, the owner's does not
    CHECK_FALSE(run(5.0f, "Wait_Ground", true));  // plays what the owner's plays
    CHECK_FALSE(run(15.0f, "Appear", true));      // over 10 m from our Link
    CHECK_FALSE(run(5.0f, "Appear", false));      // LICHII_COOP_OBJECTS_WAKE=0

    // Under 1 s of it is not enough.
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(sync, 0, {Acting(0x100, 0x11, 2, 5.0f, "Wait_Ground")});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    const auto flags = Wake(sync, id, 10, 800, 5.0f, "Appear", "Wait_Ground");
    CHECK_FALSE(flags.has_value());
}

TEST_CASE("objects: fix-owner-bounce-0144, our enemy attacking near our Link stays flagged targeting past kWakeOwnUs") {
    // Owner log keep-ip28-owner-bounce: a Deku Baba two players stood at changed owner every 18-38 s. It never moves,
    // so the owner flagged a fight only kWakeOwnUs after its wake; the copy's claim won each time the server's hold
    // ended. Its game's Attack attribute (Seen::attacking) near our Link now keeps the owner's targeting on.
    struct Opt {
        bool attacking = true;
        float x = 3.0f;
        std::string name = "Enemy_Dekubaba";
        std::uint8_t owner = 1;  // 1 = ours (Tick's self)
        std::optional<bool> aims_at_other = std::nullopt;  // fix-owner-bounce-guard-0144: nullopt = slot 0 not read
    };
    auto run = [](const Opt& opt) {
        Sync sync;
        sync.SetWake(true);
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Acting(0x100, 0x11, 2, opt.x, "Wait", opt.name)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, opt.owner);
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 10; t < 10'500; t += 66) {  // still, out of its rest, 10 s after its wake
            if (opt.owner != 1) sync.Receive(OwnerSample(id, opt.owner, t * kMs, opt.x, 2, "Attack"));
            Seen s = Acting(0x100, 0x11, 2, opt.x, "Attack", opt.name);
            s.attacking = opt.attacking;
            s.aims_at_other = opt.aims_at_other;
            if (opt.aims_at_other.value_or(false)) s.aim_player = 2;
            for (const auto& p : All<proto::ObjectPresent>(Tick(sync, t * kMs, {s}))) {
                flags = p.objects[0].flags;
            }
        }
        return flags && (*flags & kTargeting) != 0;
    };
    CHECK(run({}));                                    // biting our Link: a fight to the server, it stays ours
    CHECK_FALSE(run({.attacking = false}));            // out of its attack: only the kWakeOwnUs after its wake
    CHECK_FALSE(run({.x = 2 * Sync::kWakeM}));         // our Link beyond wake_m: not our Link it bites
    // A boss keeps its own rules: the same with or without the attack.
    CHECK(run({.name = "Enemy_DungeonBoss_Gohma"}) == run({.attacking = false, .name = "Enemy_DungeonBoss_Gohma"}));
    // Not ours: the owner-side rule does not run.
    CHECK(run({.owner = 2}) == run({.attacking = false, .owner = 2}));
    // fix-owner-bounce-guard-0144: its Target slot 0 names another player's body here (issue 150): no fight of ours,
    // the chase rule must hand it on. Our Link, any other actor or no actor (false) and unread (nullopt): flagged.
    CHECK_FALSE(run({.aims_at_other = true}));
    CHECK(run({.aims_at_other = false}));
    CHECK(run({.aims_at_other = std::nullopt}));
}

TEST_CASE("objects: fix-forest-painting-enemies-0144, a painting's Poe is never woken to us by our own picture manager") {
    // Owner log 12-14: each game's manager shows her in the painting away from ITS Link, so her copy near ours plays
    // another animation than the owner's; issue 132's wake handed her to that player, and she jumped painting.
    auto run = [](const std::string& name) {
        Sync sync;
        sync.SetWake(true);
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Acting(0x100, 0x11, std::nullopt, 5.0f, "Pct_Wait", name)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 10; t < 1500; t += 66) {
            proto::ObjectSample s = OwnerSample(id, 2, t * kMs, 5.0f, 2, "Pct_Wait");
            s.state.life.reset();
            sync.Receive(s);
            for (const auto& p :
                 All<proto::ObjectPresent>(Tick(sync, t * kMs, {Acting(0x100, 0x11, std::nullopt, 5.0f, "Pct_Appear", name)}))) {
                flags = p.objects[0].flags;
            }
        }
        return flags && (*flags & kTargeting) != 0;
    };
    CHECK_FALSE(run("Enemy_GhostPicturePerformer_Poe_Beth"));
    CHECK_FALSE(run("Enemy_GhostPicturePerformer_Poe_Joelle"));
    CHECK(run("Enemy_Dekubaba"));  // any other enemy as before (issue 132)
}

TEST_CASE("objects: a ceiling Skulltula copy with our Link under it is flagged targeting (issue 35)") {
    CHECK(CoopObjects::IsCeilingWait("CeilingWait"));
    CHECK(CoopObjects::IsCeilingWait("CeilingWait_ModelOnlyLOD"));
    CHECK_FALSE(CoopObjects::IsCeilingWait("Wait"));
    CHECK_FALSE(CoopObjects::IsCeilingWait("Fall"));

    // The owner's (player 2's) Skulltula hangs 12 m up, over the 10 m wake
    // reach; its copy's own AI shows no wake (it plays CeilingWait too).
    auto run = [](float link_x, const std::string& owners, std::uint8_t owner = 2, bool wake = true,
                  std::uint64_t until = 1500) {
        Sync sync;
        sync.SetWake(wake);
        sync.SetPlayer(proto::Vec3{link_x, 0.0f, 0.0f});
        auto seen = [] {
            Seen s = Acting(0x100, 0x11, 2, 0.0f, "CeilingWait", "Enemy_Skulltula");
            s.position[1] = 12.0f;
            return s;
        };
        Tick(sync, 0, {seen()});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, owner);
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 10; t < until; t += 66) {
            proto::ObjectSample s = OwnerSample(id, owner, t * kMs, 0.0f, 2, owners);
            s.state.position = proto::Vec3{0.0f, 12.0f, 0.0f};
            sync.Receive(s);
            for (const auto& p : All<proto::ObjectPresent>(Tick(sync, t * kMs, {seen()}))) {
                flags = p.objects[0].flags;
            }
        }
        return flags && (*flags & kTargeting) != 0;
    };
    CHECK(run(1.0f, "CeilingWait"));              // under it: the server gives it to us
    CHECK_FALSE(run(6.0f, "CeilingWait"));        // 6 m across: not under it
    CHECK_FALSE(run(1.0f, "Walk"));               // already down: the usual rules
    CHECK_FALSE(run(1.0f, "CeilingWait", 1));     // ours already
    CHECK_FALSE(run(1.0f, "CeilingWait", 2, false));  // LICHII_COOP_OBJECTS_WAKE=0
    CHECK_FALSE(run(1.0f, "CeilingWait", 2, true, 800));  // under 1 s: not yet
}

TEST_CASE("objects: a copy Gohma in her owner's pre-battle ceiling wait with our Link under her is flagged targeting "
          "(row 303)") {
    constexpr const char* kGohma = "Enemy_DungeonBoss_Gohma";
    CHECK(CoopObjects::WaitsOnCeilingForLink(kGohma, "Pre_Battle_Ceiling_Wait"));
    CHECK(CoopObjects::WaitsOnCeilingForLink(kGohma, "Pre_Battle_Ceiling_Turn"));
    CHECK(CoopObjects::WaitsOnCeilingForLink(kGohma, "Pre_Battle_Ceiling_Find_LOD"));
    CHECK(CoopObjects::WaitsOnCeilingForLink("Enemy_Skulltula", "CeilingWait"));     // issue 35, as before
    CHECK_FALSE(CoopObjects::WaitsOnCeilingForLink(kGohma, "Sleep"));               // her sleep is on no ceiling
    CHECK_FALSE(CoopObjects::WaitsOnCeilingForLink(kGohma, "CeilingMove"));         // her fight's own ceiling moves
    CHECK_FALSE(CoopObjects::WaitsOnCeilingForLink(kGohma, "CeilingServiceWait"));
    CHECK_FALSE(CoopObjects::WaitsOnCeilingForLink("Enemy_Gohma_Larva", "Pre_Battle_Ceiling_Wait"));  // no boss

    // The owner's (player 2's) Gohma on her ceiling spot (lane1 hs-gohma-downed 20261120-085401: 18.49 59.97 67.79,
    // the floor at 47.0): 13 m over the floor.
    auto run = [&](float link_x, const std::string& owners, std::uint8_t owner = 2) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{link_x, 0.0f, 0.0f});
        auto seen = [&] {
            Seen s = Acting(0x100, 0x11, 2, 0.0f, "Pre_Battle_Ceiling_Wait", kGohma);
            s.position[1] = 13.0f;
            return s;
        };
        Tick(sync, 0, {seen()});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, owner);
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 10; t < 1500; t += 66) {
            proto::ObjectSample s = OwnerSample(id, owner, t * kMs, 0.0f, 2, owners);
            s.state.position = proto::Vec3{0.0f, 13.0f, 0.0f};
            sync.Receive(s);
            for (const auto& p : All<proto::ObjectPresent>(Tick(sync, t * kMs, {seen()}))) {
                flags = p.objects[0].flags;
            }
        }
        return flags && (*flags & kTargeting) != 0;
    };
    CHECK(run(1.0f, "Pre_Battle_Ceiling_Wait"));        // under her: the server gives her to us (row 303)
    CHECK_FALSE(run(6.0f, "Pre_Battle_Ceiling_Wait"));  // 6 m across: not under her
    CHECK_FALSE(run(1.0f, "Pre_Battle_Ceiling_Wait", 1));  // ours already: our own AI finds our Link
}

TEST_CASE("objects: fix-gohma-start-0144: a copy Gohma whose own AI found our Link in her owner's ceiling wait is "
          "flagged targeting from anywhere in the room") {
    static constexpr const char* kGohma = "Enemy_DungeonBoss_Gohma";
    // Our Link 20 m across from her (not under her: row 303's rule alone says nothing), looking up.
    auto run = [&](bool found, const std::string& owners, std::uint8_t owner = 2,
                  const char* name = "Enemy_DungeonBoss_Gohma") {  // (gcc: no local variable in a default argument)
        Sync sync;
        sync.SetPlayer(proto::Vec3{20.0f, 0.0f, 0.0f});
        auto seen = [&] {
            Seen s = Acting(0x100, 0x11, 2, 0.0f, owners, name);
            s.position[1] = 13.0f;
            return s;
        };
        Tick(sync, 0, {seen()});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, owner);
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 10; t < 1500; t += 66) {
            proto::ObjectSample s = OwnerSample(id, owner, t * kMs, 0.0f, 2, owners);
            s.state.position = proto::Vec3{0.0f, 13.0f, 0.0f};
            sync.Receive(s);
            if (found && t >= 100 && t < 400) {
                sync.NoteOwnFind(0x100, t * kMs);  // her brain here asked its find (Table::TakeOwnFinds)
            }
            for (const auto& p : All<proto::ObjectPresent>(Tick(sync, t * kMs, {seen()}))) {
                flags = p.objects[0].flags;
            }
        }
        return flags && (*flags & kTargeting) != 0;
    };
    CHECK(run(true, "Pre_Battle_Ceiling_Wait"));         // found here: the server gives her to us (row 303)
    CHECK_FALSE(run(false, "Pre_Battle_Ceiling_Wait"));  // not found, not under her: the owner keeps her
    CHECK_FALSE(run(true, "Walk"));                      // her fight runs: a copy's own other move claims nothing
    // review-0144-bt: the owner's own AI found its Link (her turn / find): a copy's own ask back to its wait is no find.
    CHECK_FALSE(run(true, "Pre_Battle_Ceiling_Find"));
    CHECK_FALSE(run(true, "Pre_Battle_Ceiling_Turn"));
    CHECK(CoopObjects::WaitsUnfoundOnCeiling(kGohma, "Pre_Battle_Ceiling_Wait"));
    CHECK_FALSE(CoopObjects::WaitsUnfoundOnCeiling(kGohma, "Pre_Battle_Ceiling_Find_LOD"));
    CHECK_FALSE(run(true, "Pre_Battle_Ceiling_Wait", 1));  // ours already: our own AI runs her find
    CHECK_FALSE(run(true, "Pre_Battle_Ceiling_Wait", 2, "Enemy_Gohma_Larva"));  // no boss
}

TEST_CASE("objects: fix-gohma-second-in-0152: what our own event left a copy Gohma doing is no find and no claim") {
    // gohma-4313-run3 B16205: after our door event the copy played 'Walk_Start' under an owner in her ceiling wait.
    auto run = [&](bool event, bool back, bool find, std::uint64_t until = 4000) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{6.0f, 0.0f, 0.0f});  // (not under her; near the walking copy: B16205, 3 m up)
        auto seen = [&](const std::string& plays) {
            Seen s = Acting(0x100, 0x11, 2, 0.0f, plays, "Enemy_DungeonBoss_Gohma");
            s.position[1] = plays == "Walk_Start" ? 3.0f : 13.0f;
            return s;
        };
        Tick(sync, 0, {seen("Pre_Battle_Ceiling_Wait")});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        bool claimed = false;
        for (std::uint64_t t = 10; t < until; t += 66) {
            proto::ObjectSample s = OwnerSample(id, 2, t * kMs, 0.0f, 2, "Pre_Battle_Ceiling_Wait");
            s.state.position = proto::Vec3{0.0f, 13.0f, 0.0f};
            sync.Receive(s);
            sync.SetEvent(event && t < 700, t * kMs);
            const bool walks = event && t >= 300 && !(back && t >= 1500);
            if (walks) sync.NoteTakeover(0x100, t * kMs, "Walk_Start");
            if (find && t >= 800) sync.NoteOwnFind(0x100, t * kMs);
            for (const auto& p : All<proto::ObjectPresent>(
                     Tick(sync, t * kMs, {seen(walks ? "Walk_Start" : "Pre_Battle_Ceiling_Wait")}))) {
                claimed = claimed || (t >= 700 && (p.objects[0].flags & kTargeting) != 0);
            }
        }
        return claimed;
    };
    CHECK_FALSE(run(true, false, false));  // still walking after our event: the chase rule claims nothing
    CHECK_FALSE(run(true, false, true));   // ... nor does its AI's other move
    CHECK_FALSE(run(true, true, false));   // back in her wait, nobody looked up
    CHECK(run(true, true, true));          // back in her wait and our Link looks up: she is given to us
    CHECK(run(false, false, true));        // no event of ours: a look-up as before
    CHECK(run(true, false, true, 14000));  // never back in her wait: a look-up counts again after kEventLeftoverUs
}

TEST_CASE("objects: fix-gohma-one-starter-0152: the starter of her door cutscene claims her while she waits, never else") {
    auto run = [&](bool starts, const std::string& owners, std::uint8_t owner = 2,
                   const char* name = "Enemy_DungeonBoss_Gohma", bool heard = true) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{20.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Acting(0x100, 0x11, 2, 0.0f, owners, name)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, owner);
        if (heard) sync.Receive(OwnerSample(id, owner, 10 * kMs, 0.0f, 2, owners));
        if (starts) sync.SetStarter({name});
        std::optional<std::uint8_t> flags;
        for (const auto& p : All<proto::ObjectPresent>(Tick(sync, 100 * kMs, {Acting(0x100, 0x11, 2, 0.0f, owners, name)}))) {
            flags = p.objects[0].flags;
        }
        const bool claimed = flags && (*flags & kTargeting) != 0;
        if (claimed && starts) {
            // The cutscene is over: the claim ends at once (no keep: another game's find is next).
            sync.SetStarter({});
            for (const auto& p : All<proto::ObjectPresent>(Tick(sync, 200 * kMs, {Acting(0x100, 0x11, 2, 0.0f, owners, name)}))) {
                flags = p.objects[0].flags;
            }
            CHECK((*flags & kTargeting) == 0);
        }
        return claimed;
    };
    CHECK(run(true, "Sleep"));  // the first tick: no 1 s hold (her owner's game joins the cutscene at once)
    CHECK(run(true, "Pre_Battle_Ceiling_Wait"));
    CHECK(run(true, "Sleep", 2, "Enemy_DungeonBoss_Gohma", false));  // her owner is away: nothing heard of her yet
    CHECK_FALSE(run(false, "Sleep"));
    CHECK_FALSE(run(true, "Walk_Start"));  // out of her wait: her owner's
    CHECK_FALSE(run(true, "Sleep", 0));    // nobody's yet
    CHECK_FALSE(run(true, "Sleep", 2, "Enemy_Gohma_Larva"));
}

TEST_CASE("objects: a copy made ours gets its own wake back, never its rest (fix-plant-stays-hidden-0152)") {
    // Owner, rc3: a Deku Baba handed over in the middle of its rise was put back into its buried 'Wait' for good.
    CHECK_FALSE(Sync::GivesOwnPlayBack("Wait", "Wait"));
    CHECK_FALSE(Sync::GivesOwnPlayBack("Wait_LOD", "Wait"));
    CHECK_FALSE(Sync::GivesOwnPlayBack("", "Wait"));
    CHECK(Sync::GivesOwnPlayBack("GetUp", "Wait"));
    CHECK(Sync::GivesOwnPlayBack("TakeOffAnticipation", "GroundWait"));  // issue 157: the Peahat's rise
    CHECK(Sync::GivesOwnPlayBack("Wait", ""));                           // rest not known: as before
    // The rest is the first animation seen, whatever plays later.
    Sync sync;
    Tick(sync, 0, {Acting(0x100, 0x11, 2, 5.0f, "Wait")});
    Tick(sync, 66 * kMs, {Acting(0x100, 0x11, 2, 5.0f, "GetUp")});
    CHECK(sync.RestAnimationOf(0x100) == "Wait");
    CHECK(sync.RestAnimationOf(0x200).empty());
}

TEST_CASE("objects: the owner's last animation is no ask of the copy's own AI (review-plant-stays-hidden-0152)") {
    // An enemy handed over while it hides must not get the move before it again (it stood up over its hide).
    CHECK_FALSE(Sync::IsOwnAsk("Idle", "GetDown", "Idle"));
    CHECK_FALSE(Sync::IsOwnAsk("Idle_LOD", "GetDown", "Idle"));
    CHECK_FALSE(Sync::IsOwnAsk("Idle", "Idle", ""));
    CHECK_FALSE(Sync::IsOwnAsk("", "GetDown", "Idle"));
    CHECK(Sync::IsOwnAsk("TakeOffAnticipation", "GroundWait", "GroundWait"));  // issue 157
    CHECK(Sync::IsOwnAsk("TakeOffAnticipation", "GroundWait", ""));            // our first play on this copy
}

TEST_CASE("objects: a copy whose wake the Mover put back once is flagged targeting (issue 157)") {
    // A buried Peahat's AI asks for its rise once; the Mover plays the
    // owner's ground animation over it on the next game frame, so every walk
    // sees the owner's name. The one put-back is enough.
    auto run = [](float x, std::uint64_t put_back_at, bool wake = true) {
        Sync sync;
        sync.SetWake(wake);
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Acting(0x100, 0x11, 2, x, "Wait_Ground")});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 10; t < 1500; t += 66) {
            if (put_back_at != 0 && t <= put_back_at && put_back_at < t + 66) {
                sync.NoteTakeover(0x100, t * kMs);
            }
            sync.Receive(OwnerSample(id, 2, t * kMs, x, 2, "Wait_Ground"));
            for (const auto& p : All<proto::ObjectPresent>(
                     Tick(sync, t * kMs, {Acting(0x100, 0x11, 2, x, "Wait_Ground")}))) {
                flags = p.objects[0].flags;
            }
        }
        return flags && (*flags & kTargeting) != 0;
    };
    CHECK(run(5.0f, 100));
    CHECK_FALSE(run(5.0f, 0));             // never put back: the owner's rest is ours too
    CHECK_FALSE(run(15.0f, 100));          // over 10 m from our Link
    CHECK_FALSE(run(5.0f, 100, false));    // LICHII_COOP_OBJECTS_WAKE=0
    CHECK_FALSE(run(5.0f, 1400));          // under 1 s since: not yet

    // An enemy we own is not a copy: a put-back note (stale) does nothing.
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(sync, 0, {Acting(0x100, 0x11, 2, 5.0f, "Wait_Ground")});
    Own(sync, *sync.IdOf(0x100), 1);
    std::optional<std::uint8_t> flags;
    for (std::uint64_t t = 10; t < 1500; t += 66) {
        sync.NoteTakeover(0x100, t * kMs);
        for (const auto& p : All<proto::ObjectPresent>(
                 Tick(sync, t * kMs, {Acting(0x100, 0x11, 2, 5.0f, "Wait_Ground")}))) {
            flags = p.objects[0].flags;
        }
    }
    CHECK_FALSE((flags && (*flags & kTargeting) != 0));
}

TEST_CASE("objects: a plain copy whose own brain wants another phase near our Link is flagged targeting (issue 101)") {
    // The enemies' brain path: the copy's own brain is skipped and it plays the owner's phase, so its animation
    // never differs and it is never pulled towards our Link; the brain's own ask (TakeOwnWants) is what shows it.
    auto run = [](float x, std::uint64_t from, std::uint64_t until, std::uint8_t owner = 2, bool wake = true) {
        Sync sync;
        sync.SetWake(wake);
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Acting(0x100, 0x11, 2, x, "Wait")});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, owner);
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 10; t < 1500; t += 66) {
            if (t >= from && t < until) {
                sync.NoteOwnBrainWant(0x100, t * kMs);
            }
            sync.Receive(OwnerSample(id, owner, t * kMs, x, 2, "Wait"));
            for (const auto& p : All<proto::ObjectPresent>(Tick(sync, t * kMs, {Acting(0x100, 0x11, 2, x, "Wait")}))) {
                flags = p.objects[0].flags;
            }
        }
        return flags && (*flags & kTargeting) != 0;
    };
    CHECK(run(5.0f, 100, 1500));             // wants to act on our Link for over a second: the server gets the chase
    CHECK_FALSE(run(5.0f, 0, 0));            // its brain wants the owner's phase: nothing
    CHECK_FALSE(run(15.0f, 100, 1500));      // over kWakeM from our Link
    CHECK_FALSE(run(5.0f, 100, 1500, 2, false));  // LICHII_COOP_OBJECTS_WAKE=0
    CHECK_FALSE(run(5.0f, 1200, 1500));      // under a second: not yet
    CHECK_FALSE(run(5.0f, 100, 1500, 1));    // ours: not a copy (its own brain runs anyway)
    // An unknown actor: nothing (no crash, no entry).
    Sync sync;
    sync.NoteOwnBrainWant(0x999, 10 * kMs);
    CHECK_FALSE(sync.IdOf(0x999));
}

TEST_CASE("objects: enemy-sync phase 3: the owner's rest is wished over a copy's rise, no own wake (report 109 rule gone)") {
    // Report 109's own wake (the owner's "Wait" held back, the rise given back) is gone: one animation writer.
    // The owner's enemy rests under 3 s here, so the chase rule holds: near our Link, a second of asks.
    auto run = [](float x, bool taken) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Acting(0x100, 0x11, 2, x, "Wait")});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        bool targeting = false;
        for (std::uint64_t t = 10; t <= 1500; t += 66) {
            if (taken && t >= 100) {
                sync.NoteTakeover(0x100, t * kMs, "GetUp");
            }
            sync.Receive(OwnerSample(id, 2, t * kMs, x, 2, "Wait"));
            const std::string shown = t >= 100 && !taken ? "GetUp" : "Wait";
            for (const auto& p : All<proto::ObjectPresent>(Tick(sync, t * kMs, {Acting(0x100, 0x11, 2, x, shown)}))) {
                targeting = (p.objects[0].flags & kTargeting) != 0;
            }
        }
        std::vector<PlayWish> plays;
        sync.Plays(1505 * kMs, plays);
        std::vector<std::string> names;
        for (const PlayWish& p : plays) {
            names.push_back(p.name);
        }
        return std::pair{names, targeting};
    };
    for (const bool taken : {false, true}) {
        CAPTURE(taken);
        const auto near = run(5.0f, taken);
        CHECK(near.first == std::vector<std::string>{"Wait"});  // the owner's rest is put on it, not held back
        CHECK(near.second);                                     // and it is handed to us (chase rule)
        CHECK_FALSE(run(15.0f, taken).second);             // over kWakeM, owner not resting 3 s: no chase
    }
}

TEST_CASE("objects: enemy-sync phase 3: a refused ask under a resting owner flags targeting at once, anywhere") {
    // design-enemy-sync phase 3 (owner rc14's Gold Skulltula, B2): the owner's enemy rests (its rest animation for
    // kOwnerRestUs, or its LOD stand-in at once); the copy's own AI asks to act (a play put back, a brain want, its
    // own animation seen): flagged targeting on that very walk, at any distance from our Link, no 1 s ChaseStep hold.
    enum class Ask { put_back, brain, own_rest, none };
    struct Opt {
        float x = 30.0f;              // over kWakeM from our Link
        std::uint64_t ask_ms = 3300;  // the one ask
        Ask ask = Ask::put_back;
        std::string owners = "Appear_Night";
        std::string name = "Enemy_Skulltula_Gold";
        std::string shown;  // what the walk sees on the copy (default: the owner's)
        std::uint8_t owner = 2;
        bool wake = true;
    };
    // The first walk (ms) the copy is flagged targeting at, or 0.
    auto run = [](const Opt& opt) -> std::uint64_t {
        Sync sync;
        sync.SetWake(opt.wake);
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Acting(0x100, 0x11, 1, opt.x, "Appear_Night", opt.name)});
        const auto shared = sync.IdOf(0x100);
        if (!shared) {
            return 0;
        }
        const proto::ObjectId id = *shared;
        Own(sync, id, opt.owner);
        const std::string shown = opt.shown.empty() ? opt.owners : opt.shown;
        for (std::uint64_t t = 10; t <= opt.ask_ms + 400; t += 66) {
            if (t <= opt.ask_ms && opt.ask_ms < t + 66) {
                if (opt.ask == Ask::put_back) {
                    sync.NoteTakeover(0x100, t * kMs, "Move_L");
                } else if (opt.ask == Ask::brain) {
                    sync.NoteOwnBrainWant(0x100, t * kMs);
                } else if (opt.ask == Ask::own_rest) {
                    sync.NoteTakeover(0x100, t * kMs, "Appear_Night");
                }
            }
            sync.Receive(OwnerSample(id, opt.owner, t * kMs, opt.x, 1, opt.owners));
            for (const auto& p : All<proto::ObjectPresent>(
                     Tick(sync, t * kMs, {Acting(0x100, 0x11, 1, opt.x, shown, opt.name)}))) {
                if ((p.objects[0].flags & kTargeting) != 0) {
                    return t;
                }
            }
        }
        return 0;
    };
    // Owner rests 3.3 s: a put-back 30 m away flags it on the walk of the ask.
    const std::uint64_t at = run({});
    CHECK(at >= 3300 - 66);
    CHECK(at <= 3300);
    Opt brain;
    brain.ask = Ask::brain;
    CHECK(run(brain) != 0);
    // Its own animation seen by the walk (the Mover's put-back not noted) is an ask too.
    Opt seen;
    seen.ask = Ask::none;
    seen.shown = "Move_L";
    CHECK(run(seen) != 0);
    // The owner's LOD stand-in (its Link far) is rest at once (design answer (a), 22:13): no 3 s wait.
    Opt lod;
    lod.owners = "Wait_ModelOnlyLOD";
    lod.ask_ms = 300;
    CHECK(run(lod) != 0);
    // Not resting 3 s yet: the chase rule (30 m is over kWakeM): nothing.
    Opt early;
    early.ask_ms = 1000;
    CHECK(run(early) == 0);
    // The owner's enemy acts (not its rest): the chase rule, nothing from one ask 30 m away.
    Opt acting;
    acting.owners = "Damage";
    CHECK(run(acting) == 0);
    // The copy's own rest animation put back is no ask (row 167).
    Opt rest;
    rest.ask = Ask::own_rest;
    CHECK(run(rest) == 0);
    // No ask at all: nothing.
    Opt none;
    none.ask = Ask::none;
    CHECK(run(none) == 0);
    // Ours already, the wake off (LICHII_COOP_OBJECTS_WAKE=0), a boss, a townsperson: never at once.
    Opt ours;
    ours.owner = 1;
    CHECK(run(ours) == 0);
    Opt off;
    off.wake = false;
    CHECK(run(off) == 0);
    Opt boss;
    boss.name = "Enemy_DungeonBoss_Gohma";
    CHECK(run(boss) == 0);
    Opt npc;
    npc.name = "Npc_Hylia_010_Child";
    CHECK(run(npc) == 0);
}

TEST_CASE("objects: enemy-sync phase 3: a resting owner's rest is put on the copy, never kept off (B2's own idle gone)") {
    // Owner rc14 (offline/owner-rc14-snap-2048): A's Gold Skulltula rests in 'Appear_Night', B's copy's own AI turns
    // for B's Link ('Move_L'). B2 kept the copy's own idle (a second animation writer); phase 3 wishes the owner's
    // rest and hands the enemy to B's game at once, where its own AI turns it natively.
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(sync, 0, {Acting(0x100, 0x11, 1, 15.0f, "Appear_Night", "Enemy_Skulltula_Gold")});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    bool targeting = false;
    for (std::uint64_t t = 10; t <= 3200; t += 66) {
        sync.Receive(OwnerSample(id, 2, t * kMs, 15.0f, 1, "Appear_Night"));
        for (const auto& p : All<proto::ObjectPresent>(
                 Tick(sync, t * kMs, {Acting(0x100, 0x11, 1, 15.0f, "Move_L", "Enemy_Skulltula_Gold")}))) {
            targeting = (p.objects[0].flags & kTargeting) != 0;
        }
    }
    std::vector<PlayWish> plays;
    sync.Plays(3205 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Appear_Night");
    CHECK(plays[0].gate);  // phase 3: a resting owner's copy is gated (its own plays refused); B2's keep is gone
    CHECK(targeting);
}

TEST_CASE("objects: enemy-sync phase 1 + 6: GatesCopy gates an acting enemy's or boss's copy") {
    PlayWish w;
    w.name = "Move";
    CHECK(CoopObjects::GatesCopy("Enemy_Stalchild", true, false, false, false, w));
    CHECK(CoopObjects::GatesCopy("Enemy_Keese", true, false, false, false, w));
    CHECK_FALSE(CoopObjects::GatesCopy("Enemy_Stalchild", false, false, false, false, w));  // reacts to nothing
    CHECK_FALSE(CoopObjects::GatesCopy("Enemy_Stalchild", true, true, false, false, w));    // a townsperson
    CHECK_FALSE(CoopObjects::GatesCopy("Enemy_Stalchild", true, false, true, false, w));    // a guard
    CHECK_FALSE(CoopObjects::GatesCopy("Enemy_Stalchild", true, false, false, true, w));    // an event here
    CHECK_FALSE(CoopObjects::GatesCopy("Npc_Hylia_010_Child", true, false, false, false, w));
    CHECK_FALSE(CoopObjects::GatesCopy("Obj_TBox_A_01", true, false, false, false, w));
    CHECK(CoopObjects::GatesCopy("Enemy_DungeonBoss_Goma", true, false, false, false, w));  // phase 6: a boss too
    CHECK(CoopObjects::GatesCopy("Enemy_MiddleBoss_Lizalfos", true, false, false, false, w));
    CHECK_FALSE(CoopObjects::GatesCopy("Enemy_DungeonBoss_Goma", true, false, false, true, w));  // (our event)
    CHECK(CoopObjects::GatesCopy("Enemy_Skulltula_Gold", true, false, false, false, w));  // phase 3: a resting
    // owner's copy is gated too (B2's owner_rests is gone)
    PlayWish dies = w;
    dies.keep_own_death = true;  // its death is read from its own animation
    CHECK_FALSE(CoopObjects::GatesCopy("Enemy_Stalchild", true, false, false, false, dies));
    PlayWish other = w;
    other.slot = 1;
    CHECK_FALSE(CoopObjects::GatesCopy("Enemy_Stalchild", true, false, false, false, other));
}

TEST_CASE("objects: boss-copy-smooth S2: a boss copy's own asks on its other slots are refused too, a plain enemy's not") {
    using CoopCopyGate::Pass;
    CoopCopyGate::Table t;
    const auto none = [](std::string_view, Pass) { return false; };
    CHECK(t.Update({{0x2000, 0x100, Pass::boss_stun, true}, {0x3010, 0x200, {}}}) == 2);
    // Before: slot != 0 was never refused (Gohma's own eye guard played over the owner's).
    CHECK(t.Refuse(0x2000, 1, false, "EyeGuard", none));
    CHECK(t.Refuse(0x2000, 3, false, "Hand", none));
    CHECK_FALSE(t.Refuse(0x2000, 1, true, "EyeGuard", none));  // the Mover's own play of the owner's slot
    CHECK_FALSE(t.Refuse(0x3010, 1, false, "Blink", none));    // a plain enemy: slot 0 only, as before
    CHECK(t.TakeSlotRefused(0x2000) == 2);
    CHECK(t.TakeSlotRefused(0x2000) == 0);
    CHECK(t.RefusedSlotsTotal() == 2);
    const auto asks = t.Take();  // (with their slots: never a slot-0 takeover note)
    REQUIRE(asks.size() == 2);
    CHECK(asks[0].address == 0x100);
    CHECK(asks[0].name == "EyeGuard");
    CHECK(asks[0].slot == 1);
    CHECK(asks[1].slot == 3);
    // Made ours: its own plays run on every slot.
    CHECK(t.Update({{0x3010, 0x200, {}}}) == 1);
    CHECK_FALSE(t.Refuse(0x2000, 1, false, "EyeGuard", none));
}

TEST_CASE("objects: c9a58-0152: a copy whose owner's game has another enemy at its placed id takes nothing and is its own game's") {
    const std::string skull = "Enemy_SkullKid";
    Sync copy;
    Tick(copy, 0, {Enemy(0x200, 0x11, 10, 0.0f, skull)}, 2);
    const proto::ObjectId id = *copy.IdOf(0x200);
    Own(copy, id, 1);
    const auto from = [&](std::uint64_t at, const std::string& kind, std::uint8_t player = 1) {
        proto::ObjectSample s = EnemySample(id, at, "SpikeDisappear", 1.0f);
        s.player_number = player;
        s.state.life = proto::ObjectLife{3, 3};
        s.state.bsa = proto::BossBsa{449, 4, {}, {}};  // (verb 4: SkullKid's brain root has no case for it)
        s.state.actor = proto::ActorKind(kind);
        return s;
    };
    copy.Receive(from(100 * kMs, "Enemy_Spike"));
    Step step = Tick(copy, 110 * kMs, {Enemy(0x200, 0x11, 10, 0.0f, skull)}, 2);
    CHECK(step.writes.empty());                 // not its life
    CHECK(copy.BossVerbsIn(2000 * kMs).empty());          // not its brain verb (the crash)
    CHECK(EnemyPlays(copy, 120 * kMs, skull).empty());
    CHECK_FALSE(copy.IdOf(0x200));
    CHECK_FALSE(copy.Ours(0x200));              // nobody's: no hold, its own AI runs
    CHECK(Said(copy, "has another enemy here"));
    // Off our presence (the server never hands it to us), and it stays so while that owner sends.
    copy.Receive(from(1200 * kMs, "Enemy_Spike"));
    step = Tick(copy, 1300 * kMs, {Enemy(0x200, 0x11, 10, 0.0f, skull)}, 2);
    for (const auto& p : All<proto::ObjectPresent>(step)) {
        CHECK(p.objects.empty());
    }
    // Its death there is not ours.
    proto::ObjectRemove dead;
    dead.id = id;
    dead.player_number = 1;
    dead.reason = proto::RemoveReason::dead;
    copy.Receive(dead);
    CHECK(Tick(copy, 1400 * kMs, {Enemy(0x200, 0x11, 10, 0.0f, skull)}, 2).writes.empty());
    // An owner with our kind: shared again.
    copy.Receive(from(1500 * kMs, skull, 3));
    Tick(copy, 1600 * kMs, {Enemy(0x200, 0x11, 10, 0.0f, skull)}, 2);
    Tick(copy, 1700 * kMs, {Enemy(0x200, 0x11, 10, 0.0f, skull)}, 2);
    CHECK(copy.IdOf(0x200) == std::optional<proto::ObjectId>(id));
}

TEST_CASE("objects: c9a58-0152: the owner with another enemy left: ours is listed again, but not after its death there") {
    const std::string skull = "Enemy_SkullKid";
    for (const bool died : {false, true}) {
        CAPTURE(died);
        Sync copy;
        const auto walk = [&](std::uint64_t at) {
            return Tick(copy, at * kMs, {Enemy(0x200, 0x11, 10, 0.0f, skull)}, 2);
        };
        walk(0);
        const proto::ObjectId id = *copy.IdOf(0x200);
        Own(copy, id, 1);
        for (std::uint64_t at = 1000; at <= 9000; at += 1000) {  // (a still one's samples: one a second)
            proto::ObjectSample s = EnemySample(id, at * kMs, "SpikeDisappear", 1.0f);
            s.state.actor = proto::ActorKind("Enemy_Spike");
            copy.Receive(s);
            walk(at + 10);
            walk(at + 500);
            CHECK_FALSE(copy.IdOf(0x200));  // while it sends: off, however long
        }
        if (died) {
            proto::ObjectRemove dead;
            dead.id = id;
            dead.player_number = 1;
            dead.reason = proto::RemoveReason::dead;
            copy.Receive(dead);
        }
        walk(9600);
        walk(13900);
        CHECK_FALSE(copy.IdOf(0x200));
        bool listed = false;
        for (std::uint64_t at = 14100; at <= 17000; at += 100) {
            for (const auto& p : All<proto::ObjectPresent>(walk(at))) {
                listed = listed || !p.objects.empty();
            }
        }
        CHECK(listed == !died);
        CHECK(copy.IdOf(0x200).has_value() == !died);
    }
}

TEST_CASE("objects: c9a58-0152: the same kind, or an owner that says none, is shared, and our samples say the kind") {
    const std::string skull = "Enemy_SkullKid";
    Sync copy;
    Tick(copy, 0, {Enemy(0x200, 0x11, 10, 0.0f, skull)}, 2);
    const proto::ObjectId id = *copy.IdOf(0x200);
    Own(copy, id, 1);
    for (const bool said : {false, true}) {
        proto::ObjectSample s = EnemySample(id, said ? 200 * kMs : 100 * kMs, "Walk", 1.0f);
        s.state.bsa = proto::BossBsa{1, 12, {}, {}};
        if (said) s.state.actor = proto::ActorKind(skull);
        copy.Receive(s);
        Tick(copy, said ? 210 * kMs : 110 * kMs, {Enemy(0x200, 0x11, 10, 0.0f, skull)}, 2);
        CHECK(copy.BossVerbsIn(2000 * kMs).size() == 1);
    }
    // Ours: every sample says it.
    Sync owner;
    Tick(owner, 0, {Enemy(0x100, 0x11, 10, 0.0f, skull)});
    Own(owner, id, 1);
    std::vector<proto::ObjectSample> sent;
    for (std::uint64_t at = 50; at <= 1000; at += 50) {
        for (auto& s : All<proto::ObjectSample>(Tick(owner, at * kMs, {Enemy(0x100, 0x11, 10, 0.01f * static_cast<float>(at), skull)}))) {
            sent.push_back(std::move(s));
        }
    }
    REQUIRE_FALSE(sent.empty());
    for (const auto& s : sent) {
        CHECK(s.state.actor == std::optional<std::uint32_t>(proto::ActorKind(skull)));
    }
    // Handed to us by a game with another kind: not taken, and off our presence.
    proto::HandoverState h;
    h.player_number = 1;
    h.id = id;
    h.epoch = 1;
    h.state.actor = proto::ActorKind("Enemy_Spike");
    copy.Receive(h);
    Tick(copy, 300 * kMs, {Enemy(0x200, 0x11, 10, 0.0f, skull)}, 2);
    CHECK_FALSE(copy.IdOf(0x200));
}

TEST_CASE("objects: boss-copy-smooth S1: a boss copy plays the owner's repeat of the same animation once, never its own") {
    CoopObjects::PlayWish p;
    p.name = "Inhale";
    p.owner = 1;
    std::pair<std::uint8_t, std::int32_t> seen{0, -1};
    // 20 samples of the same (name, count): no play (the first is only noted).
    int plays = 0;
    for (int i = 0; i < 20; ++i) {
        p.play_count = 4;
        plays += CoopObjects::OwnerPlayedAgain(seen, p, 30.0f + static_cast<float>(i)) ? 1 : 0;
    }
    CHECK(plays == 0);
    // The owner plays Inhale again (count 4 -> 5): one play, then none.
    p.play_count = 5;
    CHECK(CoopObjects::OwnerPlayedAgain(seen, p, 40.0f));
    CHECK_FALSE(CoopObjects::OwnerPlayedAgain(seen, p, 1.0f));
    // The copy's own slot just started it this frame: no second start.
    p.play_count = 6;
    CHECK_FALSE(CoopObjects::OwnerPlayedAgain(seen, p, 0.5f));
    // A new owner's count is only noted (S4: a hand-over is no replay).
    p.owner = 2;
    p.play_count = 1;
    CHECK_FALSE(CoopObjects::OwnerPlayedAgain(seen, p, 40.0f));
    p.play_count = 2;
    CHECK(CoopObjects::OwnerPlayedAgain(seen, p, std::nullopt));
    // Not sent (an older owner): never.
    p.play_count = -1;
    CHECK_FALSE(CoopObjects::OwnerPlayedAgain(seen, p, 40.0f));
}

TEST_CASE("objects: boss-copy-smooth S1/S4: Sync hands the owner's play counts to each slot's wish, a new owner's loops start anew") {
    const std::string name = "Enemy_DungeonBoss_Gohma";
    Sync owner;
    Tick(owner, 0, {Enemy(0x100, 0x11, 2, 0.0f, name)});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Sync copy;
    Tick(copy, 0, {Enemy(0x200, 0x11, 2, 0.0f, name)}, 2);
    Own(copy, id, 1);
    const auto sample = [&](std::uint64_t at, float walk, std::uint16_t epoch) {
        proto::ObjectSample s = EnemySample(id, at, "Walk", walk);
        s.epoch = epoch;
        s.state.slots = std::vector<proto::SlotAnimation>{{1, proto::Animation{"EyeGuard", 3.0f, 1.0f}}};
        s.state.anim_plays = std::vector<std::uint8_t>{7, 9};
        return s;
    };
    copy.Receive(sample(1000 * kMs, 26.0f, 0));
    copy.Receive(sample(1066 * kMs, 30.0f, 0));
    copy.Receive(sample(1132 * kMs, 2.0f, 0));  // loop learned
    auto plays = EnemyPlays(copy, 1132 * kMs, name);
    REQUIRE(plays.size() == 2);
    const auto& body = plays[0].slot == 0 ? plays[0] : plays[1];
    const auto& eye = plays[0].slot == 0 ? plays[1] : plays[0];
    CHECK(body.play_count == 7);
    CHECK(eye.play_count == 9);
    CHECK(body.owner == 1);
    CHECK(body.loop > 0.0f);
    // S4: player 3 takes it over; an old owner's sample still on its way is not shown, and the old loop is gone.
    Own(copy, id, 3, 1);
    copy.Receive(sample(1150 * kMs, 4.0f, 0));  // (the old owner's: epoch 0)
    plays = EnemyPlays(copy, 1160 * kMs, name);  // (sync-all S5: what it showed runs on, as the old owner's)
    REQUIRE(plays.size() == 2);
    for (const auto& p : plays) {
        CHECK(p.owner == 1);
        CHECK(p.play_count == (p.slot == 0 ? 7 : 9));
        CHECK(p.sample != 1150 * kMs);
    }
    proto::ObjectSample n = sample(1200 * kMs, 12.0f, 1);
    n.player_number = 3;
    copy.Receive(n);
    plays = EnemyPlays(copy, 1200 * kMs, name);
    REQUIRE(plays.size() == 2);
    const auto& body2 = plays[0].slot == 0 ? plays[0] : plays[1];
    CHECK(body2.owner == 3);
    CHECK(body2.loop == 0.0f);  // learned anew from the new owner's samples
    CHECK(body2.sample == 1200 * kMs);
}

TEST_CASE("objects: enemy-sync phase 6: a gated boss copy's own stun passes until its bound, then nothing does") {
    using CoopCopyGate::Pass;
    CoopCopyGate::Table t;
    // The wrap's rule (coop_hookshot.cpp): the pass names which own stun plays.
    const auto own_stun = [](std::string_view n, Pass pass) {
        return pass == Pass::plain_stun ? n == "Stun" : pass == Pass::boss_stun ? n == "Down" : false;
    };
    CHECK(t.PassOf(0x2000) == Pass::none);  // not gated
    CHECK(t.Update({{0x2000, 0x100, Pass::boss_stun}, {0x3010, 0x200, {}}}) == 2);
    CHECK(t.PassOf(0x2000) == Pass::boss_stun);
    CHECK(t.PassOf(0x3010) == Pass::plain_stun);  // (the default: a plain enemy)
    CHECK_FALSE(t.Refuse(0x2000, 0, false, "Down", own_stun));  // the boss's own stun plays (row 169)
    CHECK(t.Refuse(0x2000, 0, false, "Stun", own_stun));        // not a plain one
    CHECK(t.Refuse(0x2000, 0, false, "Walk", own_stun));
    CHECK_FALSE(t.Refuse(0x3010, 0, false, "Stun", own_stun));
    // 500 ms after its DAMAGE 0, still a copy: its pass changes in place (the same entry), its stun is refused.
    CHECK(t.Update({{0x2000, 0x100, Pass::none}, {0x3010, 0x200, {}}}) == 2);
    CHECK(t.PassOf(0x2000) == Pass::none);
    CHECK(t.Refuse(0x2000, 0, false, "Down", own_stun));
    // A one-argument rule (phase 1's) still works.
    CHECK(t.Refuse(0x2000, 0, false, "Down", [](std::string_view) { return false; }));
    // Made ours: out of the table, its own plays run.
    CHECK(t.Update({{0x3010, 0x200, {}}}) == 1);
    CHECK(t.PassOf(0x2000) == Pass::none);
    CHECK_FALSE(t.Refuse(0x2000, 0, false, "Down", own_stun));
}

TEST_CASE("objects: enemy-sync phase 1: the gate table refuses only a gated copy's own slot-0 plays") {
    CoopCopyGate::Table t;
    const auto never = [](std::string_view) { return false; };
    // Solo / no copies: nothing gated, nothing refused.
    CHECK(t.Count() == 0);
    CHECK_FALSE(t.Refuse(0x2000, 0, false, "Walk", never));
    CHECK(t.Update({{0x2000, 0x100, {}}, {0x3010, 0x200, {}}}) == 2);
    CHECK(t.Gated(0x2000));
    CHECK(t.Gated(0x3010));
    CHECK_FALSE(t.Gated(0x4000));
    CHECK_FALSE(t.Refuse(0x4000, 0, false, "Walk", never));  // another actor (our Link, a puppet, a form)
    CHECK_FALSE(t.Refuse(0x2000, 1, false, "Walk", never));  // another slot
    CHECK_FALSE(t.Refuse(0x2000, 0, true, "Walk", never));   // inside our own game call (the Mover's play)
    const auto stun = [](std::string_view n) { return n == "Stun"; };
    CHECK_FALSE(t.Refuse(0x2000, 0, false, "Stun", stun));   // its own plain stun plays (until phase 4)
    CHECK(t.Refuse(0x2000, 0, false, "Walk", never));
    CHECK(t.Refuse(0x3010, 0, false, "Attack", never));
    CHECK(t.RefusedTotal() == 2);
    const auto taken = t.Take();
    REQUIRE(taken.size() == 2);
    CHECK(taken[0].address == 0x100);
    CHECK(taken[0].name == "Walk");
    CHECK(taken[1].address == 0x200);
    CHECK(taken[1].name == "Attack");
    CHECK(t.Take().empty());
    // Not wished this frame (stale samples, its own-time window, made ours): out the same frame.
    CHECK(t.Update({{0x3010, 0x200, {}}}) == 1);
    CHECK_FALSE(t.Gated(0x2000));
    CHECK(t.Gated(0x3010));
    // An ask whose copy left the table before the Mover read it is dropped.
    CHECK(t.Refuse(0x3010, 0, false, "Walk", never));
    CHECK(t.Update({}) == 0);
    CHECK(t.Count() == 0);
    CHECK(t.Take().empty());
    // A scene change (any thread): nothing gated at once, the slots wiped at the writer's next frame.
    CHECK(t.Update({{0x2000, 0x100, {}}}) == 1);
    t.Clear();
    CHECK_FALSE(t.Gated(0x2000));
    CHECK(t.Update({{0x2000, 0x100, {}}}) == 0);  // (the wipe frame)
    CHECK(t.Update({{0x2000, 0x100, {}}}) == 1);
    CHECK(t.Gated(0x2000));
}

TEST_CASE("objects: enemy-sync phase 1: the gate holds 128 copies, a full probe run is not gated") {
    CoopCopyGate::Table t;
    std::vector<CoopCopyGate::GateEntry> many;
    for (std::uint64_t i = 0; i < 6; ++i) {
        many.push_back({0x10000 + i * (CoopCopyGate::Table::kSlots << 4), 0x100 + i, {}});  // one hash for all six
    }
    CHECK(t.Update(many) == CoopCopyGate::Table::kProbes);  // the 5th and 6th keep the Mover's corrector
    CHECK(t.Gated(many[0].controller));
    CHECK(t.Gated(many[3].controller));
    CHECK_FALSE(t.Gated(many[4].controller));
    // A tombstone does not end a probe: the 2nd gone, the 4th still found; the next one takes its slot.
    std::vector<CoopCopyGate::GateEntry> fewer = many;
    fewer.erase(fewer.begin() + 1);
    CHECK(t.Update(fewer) == CoopCopyGate::Table::kProbes);
    CHECK_FALSE(t.Gated(many[1].controller));
    CHECK(t.Gated(many[3].controller));
    CHECK(t.Gated(many[4].controller));
    std::vector<CoopCopyGate::GateEntry> spread;
    for (std::uint64_t i = 0; i < CoopCopyGate::Table::kSlots; ++i) {
        spread.push_back({0x80000 + (i << 4), 0x100 + i, {}});
    }
    CoopCopyGate::Table full;
    CHECK(full.Update(spread) == CoopCopyGate::Table::kSlots);
    CHECK(full.Gated(spread.back().controller));
}

TEST_CASE("objects: enemy-sync phase 1: one takeover note per change of the copy's own ask") {
    std::unordered_map<std::uint64_t, std::string> last;
    const auto base = [](std::string_view n) { return CoopObjects::AnimationBase(n); };
    CHECK(CoopCopyGate::NewAsk(last, 0x100, "Walk", base));
    CHECK_FALSE(CoopCopyGate::NewAsk(last, 0x100, "Walk", base));  // asked again every frame: one note
    CHECK(CoopCopyGate::NewAsk(last, 0x200, "Walk", base));        // another copy
    CHECK(CoopCopyGate::NewAsk(last, 0x100, "Attack", base));
    CHECK(CoopCopyGate::NewAsk(last, 0x100, "Walk", base));
}

// fix-twinrova-takeover-wait-idle-0144 (rca-twinrova-takeover-wait-idle-0144, keep-ip36-twinrova A:12585-12608).
TEST_CASE("fix-twinrova-takeover-wait-idle-0144 R1: a copy made ours is out of the gate in the same frame") {
    CoopCopyGate::Table t;
    const auto never = [](std::string_view) { return false; };
    REQUIRE(t.Update({{0x2000, 0x100, {}}, {0x3000, 0x200, {}}}) == 2);
    CHECK(t.Refuse(0x2000, 0, false, "Wait", never));  // (a copy: its own play refused, as before)
    // Released (Mover::Release): her own AI's 'Fly_Start' in the same frame runs, before any Update.
    CHECK(t.Lift(0x100));
    CHECK_FALSE(t.Gated(0x2000));
    CHECK_FALSE(t.Refuse(0x2000, 0, false, "Fly_Start", never));
    // The other copy stays gated.
    CHECK(t.Gated(0x3000));
    CHECK(t.Refuse(0x3000, 0, false, "Walk", never));
    // The next Update with no wish for it keeps it out (and drops the lift).
    CHECK(t.Update({{0x3000, 0x200, {}}}) == 1);
    CHECK_FALSE(t.Gated(0x2000));
    CHECK_FALSE(t.Refuse(0x2000, 0, false, "Fly", never));
    // A wish newer than the release gates it again (a copy again).
    CHECK(t.Update({{0x2000, 0x100, {}}, {0x3000, 0x200, {}}}) == 2);
    CHECK(t.Gated(0x2000));
    CHECK(t.Refuse(0x2000, 0, false, "Fly", never));
    // A lift with the entry gated again in the same Update: the lift made before it goes with it.
    CHECK(t.Lift(0x100));
    CHECK(t.Update({{0x2000, 0x100, {}}, {0x3000, 0x200, {}}}) == 2);
    CHECK(t.Gated(0x2000));
    CHECK_FALSE(t.Lift(0));
}

TEST_CASE("fix-twinrova-takeover-wait-idle-0144 R1: wish lists made before the release never gate it again") {
    CoopCopyGate::Handover h;
    CHECK(h.MayGate(0x100, 3));  // (no release: as before)
    h.Released(0x100, 6, 1000);  // (lists up to 6 made before it: Plays runs before Release in the walk)
    CHECK(h.MayGate(0x200, 5));
    CHECK_FALSE(h.MayGate(0x100, 5));
    CHECK_FALSE(h.MayGate(0x100, 6));
    h.Frame(1500);
    CHECK_FALSE(h.MayGate(0x100, 6));
    CHECK(h.MayGate(0x100, 7));  // a newer wish: gated as any copy, the record ends
    CHECK(h.Size() == 0);
    h.Released(0x100, 6, 1000);
    h.Frame(1000 + CoopCopyGate::Handover::kKeepMs + 1);
    CHECK(h.MayGate(0x100, 6));  // (kept 2 s at most)
}

TEST_CASE("fix-twinrova-takeover-wait-idle-0144 R2: an own play refused in the frame it became ours is played once") {
    CoopCopyGate::Table t;
    CoopCopyGate::Handover h;
    const auto never = [](std::string_view) { return false; };
    REQUIRE(t.Update({{0x2000, 0x100, {}}, {0x3000, 0x200, {}}}) == 2);
    // A:12591-12592: her own AI enters its Fly move in the hand-over frame before the lift (forced here: the window
    // R1 closes), asked twice; a plain copy's own play refused too.
    CHECK(t.Refuse(0x2000, 0, false, "Wait", never));
    CHECK(t.Refuse(0x2000, 0, false, "Fly_Start", never));
    CHECK(t.Refuse(0x3000, 0, false, "Walk", never));
    h.Released(0x100, 1, 1000);  // (a brain-path boss alike: the Handover does not ask)
    CHECK(t.Lift(0x100));
    // The next GateFrame.
    auto asks = t.Take();
    const auto fresh = h.TakeFresh(asks);
    REQUIRE(fresh.size() == 1);  // once, its newest ask
    CHECK(fresh[0].address == 0x100);
    CHECK(fresh[0].name == "Fly_Start");
    REQUIRE(asks.size() == 1);  // (the plain copy's: issue 157's note, no wake)
    CHECK(asks[0].address == 0x200);
    h.Frame(1016);
    REQUIRE(t.Update({{0x3000, 0x200, {}}}) == 1);
    // The frame after: no wake again; a copy's refused ask is none.
    CHECK(t.Refuse(0x3000, 0, false, "Attack", never));
    asks = t.Take();
    CHECK(h.TakeFresh(asks).empty());
    CHECK(asks.size() == 1);
}

namespace {

// The Mover's part of a hand-over (coop_objects.cpp: Want, PlayStart, GateFrame, then the walk's wakes and plays), with
// a body per slot. The gate's own table stands beside it.
struct HandoverWalk {
    CoopCopyGate::Table gate;
    CoopCopyGate::Handover handover;
    std::vector<CoopCopyGate::Wake> wakes;
    std::vector<PlayWish> plays;
    std::uint64_t list = 0;
    std::map<std::int32_t, std::string> body;
    std::vector<std::string> played;  // every play made, in order

    static PlayWish Old(const char* name, std::int32_t slot = 0) {
        PlayWish w;
        w.address = 0x100;
        w.name = name;
        w.slot = slot;
        w.gate = slot == 0;
        w.boss = true;
        return w;
    }
    void Want(std::vector<PlayWish> next) {
        plays = std::move(next);
        ++list;
        std::erase_if(plays, [&](const PlayWish& p) { return CoopCopyGate::OldPlay(handover, p, list); });
    }
    bool GiveBack(const char* name, std::int32_t slot = 0) {
        gate.Lift(0x100);
        return CoopCopyGate::GiveBack(handover, wakes, plays, {0x100, name, slot, {}}, list, 1000);
    }
    void Release() {
        CoopCopyGate::EndOldPlays(handover, plays, 0x100, list, 1000);
        gate.Lift(0x100);
    }
    void Play(std::int32_t slot, const std::string& name) {
        if (body[slot] != name) {
            body[slot] = name;
            played.push_back(name);
        }
    }
    void Walk() {
        auto asks = gate.Take();
        CoopCopyGate::TakePassed(asks, handover, wakes);
        for (auto& r : handover.TakeFresh(asks)) {
            handover.NoteNewer(r.address, r.slot);
            CoopCopyGate::QueueWake(wakes, {r.address, r.name, r.slot, {}});
        }
        std::vector<CoopCopyGate::GateEntry> entries;
        for (const PlayWish& p : plays) {
            if (p.gate && handover.MayGate(p.address, list)) {
                entries.push_back({0x2000, p.address, CoopCopyGate::Pass::none, true});
            }
        }
        gate.Update(entries);
        handover.Frame(1000);
        for (const auto& w : std::exchange(wakes, {})) {
            Play(w.slot, w.name);
        }
        for (const PlayWish& p : plays) {
            if (!CoopCopyGate::OldPlay(handover, p, list)) {
                Play(p.slot, p.name);
            }
        }
    }
    // Its own AI's play at the game's slot play (the hook).
    void Ask(const char* name, std::int32_t slot = 0) {
        if (gate.JustLifted(0x2000)) {
            gate.NotePassed(0x2000, slot);
        }
        if (!gate.Refuse(0x2000, slot, false, name, [](std::string_view) { return false; })) {
            Play(slot, name);
        }
    }
};

} // namespace

TEST_CASE("fix-pr-511-handover-r2-0152: a play given back is not covered by the old owner's, whatever the order") {
    using W = HandoverWalk;
    const auto copy = [](W& w) {
        w.Want({W::Old("InGroundWait"), W::Old("Body", 2)});
        w.Walk();
        w.Ask("Appear");  // refused: the owner's body is still down
        w.Walk();
        REQUIRE(w.body[0] == "InGroundWait");
        w.played.clear();
    };
    {
        // The bad run (h2e2-volv2-1936, B 31024-31033): a game frame between the give-back and the release.
        W w;
        copy(w);
        CHECK(w.GiveBack("Appear"));
        w.Walk();
        CHECK(w.body[0] == "Appear");
        w.Release();
        w.Walk();
        w.Want({W::Old("InGroundWait"), W::Old("Body", 2)});  // (made before the release too)
        w.Walk();
        CHECK(w.body[0] == "Appear");
        CHECK(w.played == std::vector<std::string>{"Appear"});  // once
    }
    {
        // The release first, then the give-back (the session's end); and both before the frame.
        W w;
        copy(w);
        w.Release();
        CHECK(w.GiveBack("Appear"));
        w.Walk();
        w.Walk();
        CHECK(w.played == std::vector<std::string>{"Appear"});
    }
    {
        // Another slot's.
        W w;
        copy(w);
        CHECK(w.GiveBack("Breath", 2));
        w.Walk();
        CHECK(w.body[2] == "Breath");
        CHECK(w.body[0] == "InGroundWait");
    }
    {
        // Its AI moved on in the very frame of the hand-over: the older play never goes over the newer one.
        W w;
        copy(w);
        CHECK(w.GiveBack("Appear"));
        w.Ask("AttackSignLoop");
        w.Release();
        w.Walk();
        w.Walk();
        CHECK(w.played == std::vector<std::string>{"AttackSignLoop"});
    }
    {
        // The same, read before the boss table hands the old one out.
        W w;
        copy(w);
        w.Release();
        w.Ask("AttackSignLoop");
        w.Walk();
        CHECK_FALSE(w.GiveBack("Appear"));
        w.Walk();
        CHECK(w.played == std::vector<std::string>{"AttackSignLoop"});
    }
    {
        // Refused in the last frame, after the give-back was noted: only the newest plays.
        W w;
        copy(w);
        w.Ask("AttackSignLoop");
        CHECK(w.GiveBack("Appear"));
        w.Walk();
        w.Release();
        w.Walk();
        CHECK(w.played == std::vector<std::string>{"AttackSignLoop"});
    }
    {
        // A copy again: the new owner's plays go on it as on any copy.
        W w;
        copy(w);
        CHECK(w.GiveBack("Appear"));
        w.Release();
        w.Walk();
        w.Want({});
        w.Want({W::Old("Dive")});
        w.Walk();
        CHECK(w.body[0] == "Dive");
        w.Ask("Appear");
        CHECK(w.body[0] == "Dive");
    }
}

TEST_CASE("fix-pr-511-handover-r2-0152: a door's shown play is no old owner's body, one wake per actor and slot") {
    CoopCopyGate::Handover h;
    PlayWish door;
    door.address = 0x100;
    door.name = "Open";
    std::vector<PlayWish> plays{door};
    CoopCopyGate::EndOldPlays(h, plays, 0x100, 4, 1000);
    CHECK(plays.size() == 1);
    CHECK_FALSE(CoopCopyGate::OldPlay(h, door, 4));
    std::vector<CoopCopyGate::Wake> wakes;
    CHECK(CoopCopyGate::QueueWake(wakes, {0x100, "A", 0, {}}));
    CHECK(CoopCopyGate::QueueWake(wakes, {0x100, "B", 2, {}}));
    CHECK(CoopCopyGate::QueueWake(wakes, {0x100, "C", 0, {}}));
    REQUIRE(wakes.size() == 2);
    CHECK(wakes[0].name == "B");
    CHECK(wakes[1].name == "C");
}

TEST_CASE("objects: the session's end empties the Mover's lists, and every copy they held is let go") {
    // Kept, the owner's last 'InGroundWait' went over Volvagia's own given-back 'Appear' again each game frame, and
    // the gate refused her AI for 2.5 s more.
    struct Place {
        std::uint64_t actor = 0;
    };
    PlayWish boss;
    boss.address = 0x100;
    boss.name = "InGroundWait";
    boss.gate = true;
    PlayWish hand = boss;
    hand.slot = 2;
    PlayWish door;  // (another player's door command: gates nothing)
    door.address = 0x400;
    door.name = "Open";
    std::vector<PlayWish> plays{boss, hand, door};
    std::vector<Place> poses{{0x100}, {0x200}};
    std::vector<std::uint64_t> removes{0x500};
    std::vector<std::uint64_t> idle{0x300};
    CHECK(CoopCopyGate::EndWishes(plays, poses, removes, idle) == std::vector<std::uint64_t>{0x100, 0x200, 0x300});
    CHECK(plays.empty());
    CHECK(poses.empty());
    CHECK(removes.empty());
    CHECK(idle.empty());
    CHECK(CoopCopyGate::EndWishes(plays, poses, removes, idle).empty());  // (once)
}

TEST_CASE("objects: enemy-sync phase 3: resting owner -> copy gated -> own play refused -> takeover -> targeting at once") {
    // The chain on top of phase 1 (review-0121-b): the owner's Gold Skulltula rests 3 s or more; its copy's wish is
    // gated (GatesCopy no longer spares a resting owner's copy), so the copy's own 'Move_L' is refused at the game's
    // slot play (CoopCopyGate::Table); the Mover's GateFrame turns the new refused ask into a takeover note
    // (NewAsk -> NoteTakeover), and Sync::OwnerRests flags the copy targeting on that walk, 30 m from our Link.
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    const std::string name = "Enemy_Skulltula_Gold";
    Tick(sync, 0, {Acting(0x100, 0x11, 1, 30.0f, "Appear_Night", name)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    auto targeting = [&](std::uint64_t t) {
        sync.Receive(OwnerSample(id, 2, t * kMs, 30.0f, 1, "Appear_Night"));
        bool flagged = false;
        for (const auto& p : All<proto::ObjectPresent>(
                 Tick(sync, t * kMs, {Acting(0x100, 0x11, 1, 30.0f, "Appear_Night", name)}))) {
            flagged = (p.objects[0].flags & kTargeting) != 0;
        }
        return flagged;
    };
    std::uint64_t t = 10;
    for (; t < 3100; t += 66) {
        CHECK_FALSE(targeting(t));  // the copy asks nothing yet (its own AI is dormant)
    }
    // 1. Owner rests >= 3 s: the copy is gated.
    std::vector<PlayWish> plays;
    sync.Plays(t * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Appear_Night");
    REQUIRE(plays[0].gate);
    // 2. Its own AI's play is refused at the slot play (controller 0x2000 of actor 0x100).
    CoopCopyGate::Table gate;
    REQUIRE(gate.Update({{0x2000, 0x100, {}}}) == 1);
    const auto never = [](std::string_view) { return false; };
    CHECK(gate.Refuse(0x2000, 0, false, "Move_L", never));
    // 3. The Mover's GateFrame: a new ask -> a takeover note to Sync.
    std::unordered_map<std::uint64_t, std::string> last;
    const auto base = [](std::string_view n) { return CoopObjects::AnimationBase(n); };
    const auto taken = gate.Take();
    REQUIRE(taken.size() == 1);
    REQUIRE(CoopCopyGate::NewAsk(last, taken[0].address, taken[0].name, base));
    sync.NoteTakeover(taken[0].address, t * kMs, taken[0].name);
    // 4. Targeting on this walk, 30 m away (over kWakeM), no ChaseStep second.
    CHECK(targeting(t));
}

TEST_CASE("objects: a copy back in its rest animation has not woken for our Link (row 167)") {
    // Row 167 (player log hiddenblitz, Dodongo's Cavern): P3's Armos turned
    // ("Turn") and went back to "Wait"; P2's dormant copy, 5 m from P2's Link,
    // kept its rest "Wait" under the owner's newer play. That was read as its
    // own wake: the owner's "Wait" held back 3 s, "Wait" given back, a chase
    // flagged, again every 10 s (the endless shake). The rest is no wake.
    // `taken`: the Mover put the copy's own "Wait" back (NoteTakeover);
    // else the walk sees the copy in "Wait" while the owner plays `owners`.
    struct Run {
        std::vector<std::string> plays;
        bool targeting = false;
        std::size_t wake_notes = 0;
    };
    auto run = [](bool taken, const std::string& owners, const std::string& rest = "Wait") {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Acting(0x100, 0x11, 2, 5.0f, rest, "Enemy_Amos")});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        Run r;
        // The owner's enemy plays `owners` for 2 s, then rests; the Mover
        // fights the dormant copy's "Wait" all that time and a moment after.
        for (std::uint64_t t = 10; t <= 2600; t += 66) {
            const std::string theirs = t < 2000 ? owners : "Wait";
            if (taken && t >= 100 && t < 2300) {
                sync.NoteTakeover(0x100, t * kMs, rest);
            }
            sync.Receive(OwnerSample(id, 2, t * kMs, 5.0f, 2, theirs));
            const std::string shown = taken ? theirs : rest;
            for (const auto& p : All<proto::ObjectPresent>(
                     Tick(sync, t * kMs, {Acting(0x100, 0x11, 2, 5.0f, shown, "Enemy_Amos")}))) {
                r.targeting = r.targeting || (p.objects[0].flags & kTargeting) != 0;
            }
            for (const std::string& n : sync.TakeNotes()) {
                r.wake_notes += n.find("its own wake") != std::string::npos ? 1 : 0;
            }
        }
        std::vector<PlayWish> plays;
        sync.Plays(2605 * kMs, plays);
        for (const PlayWish& p : plays) {
            r.plays.push_back(p.name);
        }
        return r;
    };
    for (const bool taken : {true, false}) {
        CAPTURE(taken);
        const Run r = run(taken, "Turn");
        CHECK(r.wake_notes == 0);
        CHECK_FALSE(r.targeting);
        CHECK(r.plays == std::vector<std::string>{"Wait"});  // the owner's rest is put on it, not held back
    }
    // Its LOD name is the same rest.
    CHECK_FALSE(run(false, "Turn", "Wait_LOD").targeting);
    // A real wake is still one: the copy's own "GetUp" put back by the Mover
    // (report 109's Deku Baba) is flagged targeting.
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(sync, 0, {Acting(0x100, 0x11, 2, 5.0f, "Wait")});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    bool targeting = false;
    for (std::uint64_t t = 10; t <= 1500; t += 66) {
        if (t >= 100 && t < 1300) {
            sync.NoteTakeover(0x100, t * kMs, "GetUp");
        }
        sync.Receive(OwnerSample(id, 2, t * kMs, 5.0f, 2, "Wait"));
        for (const auto& p : All<proto::ObjectPresent>(Tick(sync, t * kMs, {Acting(0x100, 0x11, 2, 5.0f, "Wait")}))) {
            targeting = targeting || (p.objects[0].flags & kTargeting) != 0;
        }
    }
    CHECK(targeting);
}

TEST_CASE("objects: enemy-sync phase 3: the owner's fight stays on the copy, also when it idles (no own wake)") {
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(sync, 0, {Acting(0x100, 0x11, 2, 5.0f, "Wait")});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    // The owner's Baba attacks its own Link; our copy's AI turns to ours. The owner's "Attack" stays on the copy,
    // also after 3 s with no new animation (report 109's 'idle' own wake is gone: "Attack" is no rest).
    for (std::uint64_t t = 10; t <= 5500; t += 66) {
        sync.Receive(OwnerSample(id, 2, t * kMs, 5.0f, 2, t < 1000 ? "GetUp" : "Attack"));
        Tick(sync, t * kMs, {Acting(0x100, 0x11, 2, 5.0f, t < 1000 ? "GetUp" : "Turn")});
    }
    std::vector<PlayWish> plays;
    sync.Plays(5505 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Attack");
}

TEST_CASE("objects: an enemy of ours woken near our Link is flagged too, so it stays ours") {
    auto run = [](float x, const std::string& now, std::uint64_t until = 1500) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Acting(0x100, 0x11, 2, x, "Wait_Ground")});
        Own(sync, *sync.IdOf(0x100), 1);
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 66; t <= until; t += 66) {
            for (const auto& p :
                 All<proto::ObjectPresent>(Tick(sync, t * kMs, {Acting(0x100, 0x11, 2, x, now)}))) {
                flags = p.objects[0].flags;
            }
        }
        return flags && (*flags & kTargeting) != 0;
    };
    CHECK(run(5.0f, "Attack"));
    CHECK_FALSE(run(5.0f, "Wait_Ground"));
    CHECK_FALSE(run(5.0f, "Wait_Ground_ModelOnlyLOD"));  // its far variant is still rest
    CHECK_FALSE(run(15.0f, "Attack"));
    // One that keeps flying or patrolling near us is not held for good: the
    // flag ends 4 s after it woke (plus the 2 s it is kept), so a chase by
    // another game can still take it.
    CHECK_FALSE(run(5.0f, "Fly", 9000));
}

TEST_CASE("objects: animation names without their LOD suffix") {
    CHECK(std::string(CoopObjects::AnimationBase("Wait_ModelOnlyLOD")) == "Wait");
    CHECK(std::string(CoopObjects::AnimationBase("Fly_LOD")) == "Fly");
    CHECK(std::string(CoopObjects::AnimationBase("Wait")) == "Wait");
    CHECK(std::string(CoopObjects::AnimationBase("_LOD")) == "_LOD");

    // A copy in its LOD variant of the owner's animation is not woken.
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(sync, 0, {Acting(0x100, 0x11, 2, 5.0f, "Wait")});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    const auto flags = Wake(sync, id, 10, 1500, 5.0f, "Wait_ModelOnlyLOD", "Wait");
    CHECK_FALSE((flags && (*flags & kTargeting) != 0));
}

TEST_CASE("objects: a copy brought to 0 by its owner and alive again is neither hit nor written up") {
    // We hit it once, long before; then the owner's own samples took it to
    // 0 and back (a revive). No DAMAGE for the owner's whole life.
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 1)});
    REQUIRE(All<proto::Damage>(Tick(sync, 130 * kMs, {Enemy(0x100, 0x11, 1)})).size() == 1);
    sync.Receive(OwnerSample(id, 2, 5000 * kMs, 0.0f, 0, "Die"));
    REQUIRE(Tick(sync, 5000 * kMs, {Enemy(0x100, 0x11, 1)}).writes.size() == 1);  // to 0
    sync.Receive(OwnerSample(id, 2, 8000 * kMs, 0.0f, 2, "Wait"));
    auto step = Tick(sync, 8000 * kMs, {Enemy(0x100, 0x11, 0)});
    CHECK(All<proto::Damage>(step).empty());
    CHECK(step.writes.empty());  // (an enemy's life is never written up: the native rule)
}

TEST_CASE("objects: owners queued from before a reconnect are not applied after the forget") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 1)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2, 3);  // the old server's, not yet taken by a Tick
    sync.ForgetOwners();
    Own(sync, id, 1, 0);  // the new server's
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 1)});
    CHECK(sync.OwnerOf(id) == 1);
}

TEST_CASE("objects: only chests, pickups and things that go away are removed when taken (issue 138)") {
    // Names from the dungeons' keyed placements (coop_dungeon.cpp).
    for (const char* name : {"Obj_TBox_A_01", "Obj_TBox_A_02_NoBake", "Obj_TBox_GlassTruth_A_01",
                             "Obj_RupeeToken_Silver", "Obj_RupeeToken", "Enemy_Skulltula_Gold", "Obj_Token_Gold",
                             "Obj_Heart_Container", "Obj_Heart", "Obj_Heart_InWater",
                             "Obj_Kakariko_Heart_Piece", "Obj_Rupee_Green", "Obj_RedIce_A_01",
                             "Obj_Ice_A_01", "Obj_BrokenRock_A_01", "WallCrack",
                             "Obj_DodongoCave_CrackWall_A_01", "Obj_FireTemple_CrackFloor_A_01",
                             "Obj_InsideTheDekuTree_SpiderWeb_A_01",
                             "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_01",
                             "Obj_InsideTheDekuTree_FallingFloor_A_01"}) {
        CAPTURE(name);
        CHECK(CoopObjects::RemovedWhenTaken(name));
    }
    for (const char* name : {"Obj_EnemyCounter_A_01", "Obj_silverRupeeCounter",
                             "Obj_FireTemple_HammerSlipPillar_A_01", "Obj_Well_CandleStick_A_01",
                             "Land_Well_Waterfall_A_01", "Obj_ForestTemple_GhostPicture_A_01",
                             "Enemy_Anubis", "Obj_ShadowTemple_SkullPot_A_01",
                             "Obj_ShadowTemple_SpikeBoard_A_01", "Obj_ShadowTemple_FallingFloor_A_01",
                             "Enemy_MiddleBoss_IronKnuckle_Nabooru", "Enemy_Stalchild",
                             "Obj_MiniGame_SmallKey",
                             // no 64-bit key: taking one is a WORLD_BREAK (breakables-2)
                             "Obj_Dungeon_SmallKey", "Obj_Dungeon_SmallKey_GerudoFortress_03"}) {
        CAPTURE(name);
        CHECK_FALSE(CoopObjects::RemovedWhenTaken(name));
    }
}

TEST_CASE("objects: a taken enemy counter or hammer pillar stays, and so does a chest beside it (issues 138, 195)") {
    Sync sync;
    Seen counter = Chest(0x510, 0x1111);
    counter.name = "Obj_EnemyCounter_A_01";
    Seen pillar = Chest(0x520, 0x2222);
    pillar.name = "Obj_FireTemple_HammerSlipPillar_A_01";
    const Seen chest = Chest(0x530, 0x3333);
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    sync.Take(counter.hash);
    sync.Take(pillar.hash);
    sync.Take(chest.hash);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {counter, pillar, chest, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());  // shown open: its open idle is played
    // It never shows open (no animation here): left closed, never removed (chest-lid-b).
    for (std::uint64_t t = 500; t <= 8000; t += 500) {
        Tick(sync, t * kMs, {counter, pillar, chest, Enemy(0x100, 0x11, 2)});
    }
    CHECK(sync.Removes().empty());
}

TEST_CASE("objects: the Treasure Chest Game's prize chest goes once its prize is paid, though our Link is beside it") {
    // fix-rando-once-gifts-0152: only that chest; the Red Rupee chest in the same place and the shop's others stay.
    Sync sync;
    Seen prize = Chest(0x500, CoopShopSale::kTreasurePrizeChest);
    prize.name = "Obj_HrlCity_Shop_TBox_A_02";
    Seen again = Chest(0x510, 6781536951709667179ull);
    again.name = prize.name;
    prize.position = again.position = {0.5f, 0.0f, 0.0f};
    Tick(sync, 0, {prize, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    sync.Take(CoopShopSale::kTreasurePrizeChest);
    Tick(sync, 10 * kMs, {prize, again, Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {prize, again, Enemy(0x100, 0x11, 2)});
    const auto removes = sync.Removes();
    CHECK(std::find(removes.begin(), removes.end(), 0x500) != removes.end());
    CHECK(std::find(removes.begin(), removes.end(), 0x510) == removes.end());
}

TEST_CASE("objects: a boss is alive while a body actor has life left, unknown without life (issue 109)") {
    constexpr std::array<std::string_view, 1> kMorpha{"Enemy_DungeonBoss_Morpha"};
    Seen boss = Chest(0x900, 0);
    boss.name = "Enemy_DungeonBoss_Morpha";
    Seen part = Chest(0x910, 0);
    part.name = "Enemy_DungeonBoss_Morpha_Tentacle";
    part.life = coop::protocol::ObjectLife{5, 5};
    CHECK(CoopObjects::BossAlive({part}, kMorpha) == std::optional<bool>(false));  // gone; a part is not the body
    CHECK_FALSE(CoopObjects::BossAlive({part, boss}, kMorpha).has_value());       // no life read: unknown
    boss.life = coop::protocol::ObjectLife{12, 20};
    CHECK(CoopObjects::BossAlive({boss}, kMorpha) == std::optional<bool>(true));
    boss.life = coop::protocol::ObjectLife{0, 20};
    CHECK(CoopObjects::BossAlive({boss}, kMorpha) == std::optional<bool>(false));

    // Twinrova's first phase is Koume and Kotake: alive while either is.
    constexpr std::array<std::string_view, 3> kTwinrova{
        "Enemy_DungeonBoss_Twinrova", "Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Kotake"};
    Seen koume = Chest(0x920, 0);
    koume.name = "Enemy_DungeonBoss_Koume";
    koume.life = coop::protocol::ObjectLife{8, 8};
    Seen kotake = koume;
    kotake.address = 0x930;
    kotake.name = "Enemy_DungeonBoss_Kotake";
    kotake.life = coop::protocol::ObjectLife{0, 8};
    CHECK(CoopObjects::BossAlive({koume, kotake}, kTwinrova) == std::optional<bool>(true));
    koume.life = coop::protocol::ObjectLife{0, 8};
    CHECK(CoopObjects::BossAlive({koume, kotake}, kTwinrova) == std::optional<bool>(false));
}

TEST_CASE("objects: a boss off the walk reads by its last life and its delete request, never by time (row 114)") {
    constexpr std::array<std::string_view, 1> kGanon{"Enemy_DungeonBoss_PhantomGanon"};
    using CoopObjects::BossAliveKept;
    CoopObjects::BossLives last;
    Seen boss = Chest(0x900, 0);
    boss.name = "Enemy_DungeonBoss_PhantomGanon";
    boss.life = coop::protocol::ObjectLife{15, 42};
    // Never seen this scene (a save that beat him): none there is dead, as before.
    CHECK(BossAliveKept({}, kGanon, last) == std::optional<bool>(false));
    CoopObjects::NoteBossLives({boss}, last);
    CHECK(BossAliveKept({boss}, kGanon, last) == std::optional<bool>(true));
    // Off the walk with life left and no delete request: away, alive, however long (no 30 s guess).
    CHECK(BossAliveKept({}, kGanon, last) == std::optional<bool>(true));
    // Another actor's delete request changes nothing.
    CoopObjects::NoteBossRemoved(0x1234, last);
    CHECK(BossAliveKept({}, kGanon, last) == std::optional<bool>(true));
    // His own delete request with life left (removed alive): still no death (a Game Over is never his death).
    CHECK_FALSE(CoopObjects::BossGone({}, kGanon, last));  // (away: his body is still our game's)
    CoopObjects::NoteBossRemoved(0x900, last);
    CHECK(BossAliveKept({}, kGanon, last) == std::optional<bool>(true));
    // design-final-intro-late-0153: ... but he does not stand here (Ganon's first half, deleted at 1 % life).
    CHECK_FALSE(CoopObjects::BossOnWalk({}, kGanon));
    CHECK(CoopObjects::BossOnWalk({boss}, kGanon));
    CHECK(CoopObjects::BossGone({}, kGanon, last));  // (no body of him left: his room makes him again)
    // fix-copy-end-boss-made-0153: deleted alive: neither made for an entry nor away.
    CHECK(CoopObjects::BossMade({}, kGanon, last) == std::optional<bool>(false));
    CHECK_FALSE(CoopObjects::BossAway({}, kGanon, last));
    // Back on the walk (a new reading): as read.
    CoopObjects::NoteBossLives({boss}, last);
    CHECK_FALSE(CoopObjects::BossGone({boss}, kGanon, last));
    REQUIRE(last.at("Enemy_DungeonBoss_PhantomGanon").size() == 1);
    CHECK_FALSE(last.at("Enemy_DungeonBoss_PhantomGanon").front().removed);
    // His death is read at life 0 while it runs; deleted after it: dead, before and after its delete request.
    boss.life = coop::protocol::ObjectLife{0, 42};
    CoopObjects::NoteBossLives({boss}, last);
    CHECK(BossAliveKept({boss}, kGanon, last) == std::optional<bool>(false));
    CHECK(BossAliveKept({}, kGanon, last) == std::optional<bool>(false));
    CoopObjects::NoteBossRemoved(0x900, last);
    CHECK(BossAliveKept({}, kGanon, last) == std::optional<bool>(false));
    // A body there with its life unread stays unknown.
    Seen unread = boss;
    unread.life.reset();
    CHECK_FALSE(BossAliveKept({unread}, kGanon, last).has_value());
}

TEST_CASE("objects: fix-ganon-first-half-bodies-0153: Ganon's second half is the boss only once it was read here") {
    constexpr std::array<std::string_view, 1> kFirst{"Enemy_DungeonBoss_Ganon"};
    constexpr std::array<std::string_view, 1> kSecond{"Enemy_DungeonBoss_Ganon_SecondHalfBattle"};
    using CoopObjects::BossAliveKept;
    using CoopObjects::BossLaterIsBoss;
    CoopObjects::BossLives last;
    std::map<std::string, CoopObjects::BossOwnership, std::less<>> owners;
    Seen first = Chest(0xA00, 0);
    first.name = "Enemy_DungeonBoss_Ganon";
    first.life = coop::protocol::ObjectLife{80, 100};
    Seen second = Chest(0xB00, 0);
    second.name = "Enemy_DungeonBoss_Ganon_SecondHalfBattle";
    second.life = coop::protocol::ObjectLife{50, 100};
    // The readings the glue takes, of the half it picks.
    const auto picked = [&](const std::vector<Seen>& walk) {
        return BossLaterIsBoss(walk, kFirst, kSecond, last) ? std::span<const std::string_view>(kSecond)
                                                            : std::span<const std::string_view>(kFirst);
    };
    const auto ours = [&](const std::vector<Seen>& walk, std::vector<std::uint64_t> mine, std::uint64_t now_us) {
        return CoopObjects::BossOurs(walk, mine, picked(walk), now_us, owners);
    };
    // Nothing read yet.
    CHECK_FALSE(BossLaterIsBoss({}, kFirst, kSecond, last));
    // The first half stands, the walk is fresh, the second half was never seen. Its "alive" has a value all the same:
    // that was the old test, and the boss read as dead with no owner for the whole first half.
    CoopObjects::NoteBossLives({first}, last);
    CHECK(BossAliveKept({first}, kSecond, last) == std::optional<bool>(false));
    CHECK_FALSE(BossLaterIsBoss({first}, kFirst, kSecond, last));
    CHECK(BossAliveKept({first}, picked({first}), last) == std::optional<bool>(true));
    CHECK(ours({first}, {}, 1'000'000) == std::optional<bool>(false));       // a copy
    CHECK(ours({first}, {0xA00}, 1'100'000) == std::optional<bool>(true));  // the owner's game
    // Deleted at 1 % life in the sword scene, the second half not made yet: still the first half's.
    CoopObjects::NoteBossRemoved(0xA00, last);
    CHECK_FALSE(BossLaterIsBoss({}, kFirst, kSecond, last));
    // The second half stands (also with the first one still there).
    CoopObjects::NoteBossLives({second}, last);
    CHECK(BossLaterIsBoss({second}, kFirst, kSecond, last));
    CHECK(BossLaterIsBoss({first, second}, kFirst, kSecond, last));
    CHECK(BossAliveKept({second}, picked({second}), last) == std::optional<bool>(true));
    CHECK(ours({second}, {0xB00}, 60'000'000) == std::optional<bool>(true));
    // Off the walk with life left (an event), or deleted alive: still the second half's, its owner kept.
    CHECK(BossLaterIsBoss({}, kFirst, kSecond, last));
    CHECK(ours({}, {}, 61'000'000) == std::optional<bool>(true));
    // The end: a copy's death is read there (what WaitForCopy waits for), on the walk and once it is gone.
    CoopObjects::BossLives dead = last;
    second.life = coop::protocol::ObjectLife{0, 100};
    CoopObjects::NoteBossLives({second}, dead);
    CHECK(BossAliveKept({second}, picked({second}), dead) == std::optional<bool>(false));
    CoopObjects::NoteBossRemoved(0xB00, dead);
    CHECK(BossLaterIsBoss({}, kFirst, kSecond, dead));
    CHECK(BossAliveKept({}, kSecond, dead) == std::optional<bool>(false));
    // A wipe in the second half: it was deleted alive, and the new try's first half is the boss again.
    CoopObjects::NoteBossRemoved(0xB00, last);
    first.address = 0xC00;
    CoopObjects::NoteBossLives({first}, last);
    CHECK_FALSE(BossLaterIsBoss({first}, kFirst, kSecond, last));
    CHECK(ours({first}, {}, 70'000'000) == std::optional<bool>(false));
}

TEST_CASE("objects: row 191: bodies of one name are read each by its own address (Gohma's eggs)") {
    // Geno's four-player run: egg 0x1065043e00 at life 0 beside a new egg at life 1 logged its death on four
    // walks, because both took turns in the one reading kept for their name.
    using CoopObjects::BossLifeOf;
    CoopObjects::BossLives last;
    Seen dead = Chest(0x3e00, 0);
    dead.name = "Enemy_DungeonBoss_Gohma_Egg";
    dead.life = coop::protocol::ObjectLife{1, 1};
    Seen fresh = Chest(0x9d98, 0);
    fresh.name = dead.name;
    fresh.life = coop::protocol::ObjectLife{1, 1};
    CoopObjects::NoteBossLives({dead, fresh}, last);
    dead.life = coop::protocol::ObjectLife{0, 1};
    int deaths = 0;
    for (int walk = 0; walk < 4; ++walk) {
        for (const Seen* s : {&dead, &fresh}) {  // NoteBosses' death line: by the body's own last reading
            const auto* was = BossLifeOf(last, s->name, s->address);
            deaths += s->life->life <= 0 && (was == nullptr || was->life > 0) ? 1 : 0;
        }
        CoopObjects::NoteBossLives({dead, fresh}, last);
    }
    CHECK(deaths == 1);
    REQUIRE(BossLifeOf(last, dead.name, 0x9d98));
    CHECK(BossLifeOf(last, dead.name, 0x9d98)->life == 1);
    CHECK(BossLifeOf(last, dead.name, 0x1) == nullptr);
    CHECK(BossLifeOf(last, "Enemy_DungeonBoss_Gohma", 0x3e00) == nullptr);
    // A deleted body's reading ends with the next new body of its name; a live one's stays.
    CoopObjects::NoteBossRemoved(0x3e00, last);
    Seen third = fresh;
    third.address = 0x5948;
    CoopObjects::NoteBossLives({fresh, third}, last);
    CHECK(BossLifeOf(last, dead.name, 0x3e00) == nullptr);
    CHECK(last.at(dead.name).size() == 2);
    // A boss of one body made again at another address after its delete: the new body is the reading.
    constexpr std::array<std::string_view, 1> kEgg{"Enemy_DungeonBoss_Gohma_Egg"};
    CoopObjects::NoteBossRemoved(0x9d98, last);
    CoopObjects::NoteBossRemoved(0x5948, last);
    CHECK(CoopObjects::BossAliveKept({}, kEgg, last) == std::optional<bool>(true));  // removed alive
}

TEST_CASE("objects: a boss's death is read only at life 0, never from a body not read here (G2 review)") {
    constexpr std::array<std::string_view, 1> kGanon{"Enemy_DungeonBoss_PhantomGanon"};
    using CoopObjects::BossReadDead;
    CoopObjects::BossLives last;
    Seen boss = Chest(0x900, 0);
    boss.name = "Enemy_DungeonBoss_PhantomGanon";
    boss.life = coop::protocol::ObjectLife{15, 42};
    // Never read this scene: dead for the pull (BossAliveKept), no reading of a death.
    CHECK_FALSE(BossReadDead({}, kGanon, last));
    CoopObjects::NoteBossLives({boss}, last);
    CHECK_FALSE(BossReadDead({boss}, kGanon, last));  // alive
    CoopObjects::NoteBossRemoved(0x900, last);
    CHECK_FALSE(BossReadDead({}, kGanon, last));  // removed alive
    boss.life = coop::protocol::ObjectLife{0, 42};
    CHECK(BossReadDead({boss}, kGanon, last));  // read at life 0 on this walk
    CoopObjects::NoteBossLives({boss}, last);
    CHECK(BossReadDead({}, kGanon, last));  // its last reading at life 0, then gone
}

TEST_CASE("objects: a body removed alive keeps no boss of several bodies alive, one away does (row 114, Twinrova)") {
    constexpr std::array<std::string_view, 3> kTwinrova{"Enemy_DungeonBoss_Twinrova", "Enemy_DungeonBoss_Koume",
                                                        "Enemy_DungeonBoss_Kotake"};
    using CoopObjects::BossAliveKept;
    CoopObjects::BossLives last;
    Seen koume = Chest(0x910, 0);
    koume.name = "Enemy_DungeonBoss_Koume";
    koume.life = coop::protocol::ObjectLife{8, 8};
    Seen twin = Chest(0x920, 0);
    twin.name = "Enemy_DungeonBoss_Twinrova";
    twin.life = coop::protocol::ObjectLife{24, 24};
    CoopObjects::NoteBossLives({koume, twin}, last);
    // The sister deleted alive (merged), Twinrova then dies and is deleted after her death: dead.
    CoopObjects::NoteBossRemoved(0x910, last);
    twin.life = coop::protocol::ObjectLife{0, 24};
    CoopObjects::NoteBossLives({twin}, last);
    CoopObjects::NoteBossRemoved(0x920, last);
    CHECK(BossAliveKept({}, kTwinrova, last) == std::optional<bool>(false));
    // The sister only away (off the list, no delete request): she still keeps the boss alive.
    CoopObjects::BossLives away;
    koume.life = coop::protocol::ObjectLife{8, 8};
    CoopObjects::NoteBossLives({koume, twin}, away);
    CHECK(BossAliveKept({}, kTwinrova, away) == std::optional<bool>(true));
}

TEST_CASE("objects: a boss is hurt once a body's life is below its maximum (Gohma's intro)") {
    constexpr std::array<std::string_view, 1> kGohma{"Enemy_DungeonBoss_Gohma"};
    Seen boss = Chest(0x940, 0);
    boss.name = "Enemy_DungeonBoss_Gohma";
    CHECK_FALSE(CoopObjects::BossHurt({}, kGohma).has_value());      // not seen: unknown
    CHECK_FALSE(CoopObjects::BossHurt({boss}, kGohma).has_value());  // no life read: unknown
    boss.life = coop::protocol::ObjectLife{21, 21};
    CHECK(CoopObjects::BossHurt({boss}, kGohma) == std::optional<bool>(false));
    boss.life = coop::protocol::ObjectLife{17, 21};
    CHECK(CoopObjects::BossHurt({boss}, kGohma) == std::optional<bool>(true));
    Seen egg = Chest(0x950, 0);
    egg.name = "Enemy_Gohma_Egg";
    egg.life = coop::protocol::ObjectLife{0, 1};
    boss.life = coop::protocol::ObjectLife{21, 21};
    CHECK(CoopObjects::BossHurt({egg, boss}, kGohma) == std::optional<bool>(false));  // not a body
}

TEST_CASE("objects: a breakable taken elsewhere plays its own break, and is deleted only if it stands") {
    // breakables-2 (player test): the Deku Tree web burnt in A just vanished
    // in B. One with a life (a bomb web, a cracked wall) gets life 0 first, so
    // the game breaks it; the delete is the fallback.
    Sync sync;
    Seen web;
    web.address = 0x700;
    web.name = "Obj_InsideTheDekuTree_SpiderWeb_A_02";
    web.hash = 0x2016a1ad3261af2a;
    web.position = {5.0f, 2.0f, 1.0f};
    web.life = proto::ObjectLife{1, 1};
    Tick(sync, 0, {web});
    sync.Take(web.hash);
    // Issue 177: a web is first asked to burn by itself; this one never does
    // (no Burn here), so after kEndAskUs it breaks as before.
    auto step = Tick(sync, 10 * kMs, {web});
    CHECK(step.writes.empty());
    step = Tick(sync, 1100 * kMs, {web});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].address == 0x700);
    CHECK(step.writes[0].life == 0);
    CHECK(step.writes[0].hurt == 0);
    CHECK(sync.Removes().empty());
    // Its break plays: not deleted, not written again.
    step = Tick(sync, 1900 * kMs, {web});
    CHECK(step.writes.empty());
    CHECK(sync.Removes().empty());
    // Still standing 1.5 s on: deleted after all.
    Tick(sync, 2700 * kMs, {web});
    CHECK(sync.Removes() == std::vector<std::uint64_t>{0x700});

    // One with no life (the floor web you fall through) goes once its burn
    // had its try.
    Sync other;
    Seen floor = web;
    floor.name = "Obj_InsideTheDekuTree_SpiderWeb_A_01";
    floor.hash = 0x3de66423437a955;
    floor.life.reset();
    Tick(other, 0, {floor});
    other.Take(floor.hash);
    step = Tick(other, 10 * kMs, {floor});
    CHECK(step.writes.empty());
    CHECK(other.Removes().empty());
    step = Tick(other, 1100 * kMs, {floor});
    CHECK(step.writes.empty());
    CHECK(other.Removes() == std::vector<std::uint64_t>{0x700});
}

TEST_CASE("objects: a taken web is removed beside our Link and when it loads later (fix-owner-deku-spider-web-0152)") {
    CHECK(CoopObjects::IsTakenObstacle("Obj_InsideTheDekuTree_SpiderWeb_A_01"));
    CHECK(CoopObjects::IsTakenObstacle("Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_02"));
    CHECK(CoopObjects::IsTakenObstacle("Obj_BrokenRock_A_01"));
    CHECK(CoopObjects::IsTakenObstacle("Obj_InsideTheDekuTree_FallingFloor_A_01"));  // fix-deku-bridge-far-0153
    CHECK_FALSE(CoopObjects::IsTakenObstacle("Obj_ShadowTemple_FallingFloor_A_01"));  // stays as ground
    CHECK_FALSE(CoopObjects::IsTakenObstacle("Obj_Heart_Piece"));
    CHECK_FALSE(CoopObjects::IsTakenObstacle("Obj_TBox_A_01"));
    CHECK_FALSE(CoopObjects::IsTakenObstacle("Obj_RupeeToken_Silver"));
    // The owner's B1 floor web: burnt in the partner's game while our Link stood beside it.
    Sync sync;
    Seen floor;
    floor.address = 0x700;
    floor.name = "Obj_InsideTheDekuTree_SpiderWeb_A_01";
    floor.hash = 0x3de66423437a955;
    floor.position = {5.0f, 2.0f, 1.0f};
    sync.SetPlayer(proto::Vec3{5.5f, 2.0f, 1.0f});
    Tick(sync, 0, {floor});
    sync.Take(floor.hash);
    Tick(sync, 10 * kMs, {floor});
    CHECK(sync.Removes().empty());  // its burn has its try first
    Tick(sync, 1100 * kMs, {floor});
    CHECK(sync.Removes() == std::vector<std::uint64_t>{0x700});
    bool refused = false;
    for (const auto& n : sync.TakeNotes()) refused |= n.find("did not burn by itself here") != std::string::npos;
    CHECK(refused);
    // The other web of the scene loads long after the take (its room entered later), still standing: removed at
    // once, with no burn.
    Seen other = floor;
    other.address = 0x710;
    other.hash = 0x7fec388ff47465ad;
    sync.Take(other.hash);
    Tick(sync, 1200 * kMs, {});
    Tick(sync, 1300 * kMs, {});
    Tick(sync, 1400 * kMs, {});
    Tick(sync, 5000 * kMs, {other});
    CHECK(sync.Removes() == std::vector<std::uint64_t>{0x710});
    bool late = false;
    for (const auto& n : sync.TakeNotes()) late |= n.find("loaded here later still standing") != std::string::npos;
    CHECK(late);
}

TEST_CASE("objects: every keyed obstacle taken while we were rooms away goes when it comes back (fix-deku-bridge-far-0153)") {
    // Lane NEXT2-246: player 2 broke the Deku Tree's bridge while player 1 was in the entrance hall. The piece had been
    // on player 1's walk, left it, and came back at the same address still standing: it fell again under player 1.
    // That its game had the key by then is inferred; no log line shows it.
    for (const char* name : {"Obj_InsideTheDekuTree_FallingFloor_A_01", "Obj_InsideTheDekuTree_FallingFloor_A_02",
                             "Obj_InsideTheDekuTree_SpiderWeb_A_01", "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_01",
                             "Obj_DodongoCave_CrackWall_A_01", "Obj_BrokenRock_A_01", "Obj_RedIce_A_01", "Obj_Ice_A_01"}) {
        for (const bool beside : {false, true}) {
            CAPTURE(name);
            CAPTURE(beside);
            Sync sync;
            Seen thing;
            thing.address = 0x700;
            thing.name = name;
            thing.hash = 0xe9f286aa47fef9b1;
            thing.position = {5.0f, 2.0f, 1.0f};
            sync.SetPlayer(beside ? proto::Vec3{5.5f, 2.0f, 1.0f} : proto::Vec3{35.0f, 2.0f, 1.0f});
            sync.SetInSight([](const proto::Vec3&) { return true; });
            Tick(sync, 0, {thing});
            for (const std::uint64_t t : {10, 20, 30}) Tick(sync, t * kMs, {});
            sync.Take(thing.hash);
            for (std::uint64_t t = 40; t <= 5000; t += 40) Tick(sync, t * kMs, {});
            CHECK(sync.Removes().empty());
            Tick(sync, 5040 * kMs, {thing});
            CHECK(sync.Removes() == std::vector<std::uint64_t>{0x700});
            CHECK(sync.EndAsks(5040 * kMs).empty());  // it ended long ago: gone, no second fall
        }
    }
}

TEST_CASE("objects: a pickup loaded after its take's window is still left alone (fix-owner-deku-spider-web-0152)") {
    Sync sync;
    Seen heart;
    heart.address = 0x720;
    heart.name = "Obj_Heart_Piece";
    heart.hash = 0x1234;
    heart.position = {5.0f, 2.0f, 1.0f};
    Tick(sync, 0, {});
    sync.Take(heart.hash);
    Tick(sync, 10 * kMs, {});
    Tick(sync, 20 * kMs, {});
    Tick(sync, 30 * kMs, {});
    Tick(sync, 40 * kMs, {heart});
    Tick(sync, 2000 * kMs, {heart});
    CHECK(sync.Removes().empty());
}

TEST_CASE("objects: a taken falling floor or web part has 6 s for its own end, then goes (issues 176, 177)") {
    // Issue 177: the slingshot room's bridge and the webs vanished in the other game.
    for (const char* name : {"Obj_InsideTheDekuTree_FallingFloor_A_01",
                             "Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_02"}) {
        CAPTURE(name);
        Sync sync;
        Seen part;
        part.address = 0x710;
        part.name = name;
        part.hash = 0xe9f286aa47fef9b1;
        part.position = {5.0f, 2.0f, 1.0f};
        Tick(sync, 0, {part});
        sync.Take(part.hash);
        auto step = Tick(sync, 10 * kMs, {part});
        CHECK(step.writes.empty());  // no life to write
        CHECK(sync.Removes().empty());
        Tick(sync, 3000 * kMs, {part});
        CHECK(sync.Removes().empty());
        Tick(sync, 5900 * kMs, {part});
        CHECK(sync.Removes().empty());
        Tick(sync, 6100 * kMs, {part});
        CHECK(sync.Removes() == std::vector<std::uint64_t>{0x710});
    }
}

TEST_CASE("objects: the report card counts an enemy that falls here, not one dead before we came or gone alive") {
    auto& fallen = CoopDeeds::Tally().enemies;
    const auto told = [&](bool owned, proto::RemoveReason reason) {
        Sync sync;
        Tick(sync, 0, {Enemy(0x100, 0x11, 2)}, 2);
        const proto::ObjectId id = *sync.IdOf(0x100);
        if (owned) {
            Own(sync, id, 1);
        }
        Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 2)}, 2);
        fallen = 0;
        auto remove = Dead(id, 1);
        remove.reason = reason;
        sync.Receive(remove);
        Tick(sync, 50 * kMs, {Enemy(0x100, 0x11, 2)}, 2);
        Tick(sync, 100 * kMs, {Enemy(0x100, 0x11, 0)}, 2);
        return fallen.exchange(0);
    };
    CHECK(told(true, proto::RemoveReason::dead) == 1);
    CHECK(told(false, proto::RemoveReason::dead) == 0);  // killed before we came
    CHECK(told(true, proto::RemoveReason::gone) == 0);   // its owner's game deleted it, no death
}

TEST_CASE("objects: a kill from before we came dies through our game, deleted only as a fallback (issue 133)") {
    // The server tells a late entrant: no owner was ever named to us. Our
    // game must kill it itself, so its room counter and kill key count.
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)}, 2);
    const proto::ObjectId id = *sync.IdOf(0x100);
    sync.Receive(Dead(id, 1));
    auto step = Tick(sync, 50 * kMs, {Enemy(0x100, 0x11, 2)}, 2);
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 0);
    CHECK(sync.Removes().empty());
    CHECK(All<proto::Damage>(step).empty());
    // NEXT2-72: its drop was rolled in the killer's game long ago; our game's roll here is stopped at the create
    // (design-drop-owner-roll-0142 verdict rule 2), though no owner was named to us.
    CHECK(DiedByWord(sync, 0x100));
    // Still standing after the grace: deleted.
    Tick(sync, 3100 * kMs, {Enemy(0x100, 0x11, 0)}, 2);
    CHECK(sync.Removes() == std::vector<std::uint64_t>{0x100});

    // One whose life we cannot read goes at once.
    Sync blind;
    Seen e = Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Skulltula");
    e.life.reset();
    Tick(blind, 0, {e}, 2);
    blind.Receive(Dead(*blind.IdOf(0x100), 1));
    CHECK(Tick(blind, 50 * kMs, {e}, 2).writes.empty());
    CHECK(blind.Removes() == std::vector<std::uint64_t>{0x100});
}

TEST_CASE("objects: who said an enemy died outlives its owner's dead remove, and who is in our scene (review-dc-0118)") {
    // A room event's kept last kill comes with its owner's dead ObjectRemove, which forgets the owner; the crossing
    // tiebreak still needs that player's number (CoopEventResult::CrossingKillLands).
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)}, 2);
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 2)}, 2);
    CHECK(sync.OwnerOf(0x100) == std::optional<std::uint8_t>{1});
    sync.Receive(Dead(id, 1));
    Tick(sync, 50 * kMs, {Enemy(0x100, 0x11, 2)}, 2);
    CHECK(DiedByWord(sync, 0x100));  // its owner's kill: our copy's own roll is stopped (verdict rule 2)
    CHECK_FALSE(sync.OwnerOf(0x100).has_value());
    CHECK(sync.OwnerOrDeathOwnerOf(0x100) == std::optional<std::uint8_t>{1});
    CHECK(sync.Self() == 2);
    // No owner ever named (a late entrant): the remove's sender.
    Sync late;
    Tick(late, 0, {Enemy(0x100, 0x11, 2)}, 2);
    late.Receive(Dead(*late.IdOf(0x100), 3));
    Tick(late, 50 * kMs, {Enemy(0x100, 0x11, 2)}, 2);
    CHECK(late.OwnerOrDeathOwnerOf(0x100) == std::optional<std::uint8_t>{3});
    CHECK_FALSE(late.OwnerOrDeathOwnerOf(0x999).has_value());

    // Player 1's samples: in our scene while fresh; gone (left, or stale) and another scene are not.
    auto sample = [](std::uint8_t player, const std::string& scene, std::uint64_t t) {
        proto::PlayerSample p;
        p.player_number = player;
        p.scene = scene;
        p.position = proto::Vec3{0.0f, 0.0f, 0.0f};
        p.time.server_time_us = t;
        return p;
    };
    sync.Receive(sample(1, kScene, 100 * kMs));
    sync.Receive(sample(3, "FireTemple", 100 * kMs));
    CHECK(sync.InOurScene(1, 200 * kMs));
    CHECK_FALSE(sync.InOurScene(3, 200 * kMs));
    CHECK_FALSE(sync.InOurScene(4, 200 * kMs));
    CHECK_FALSE(sync.InOurScene(0, 200 * kMs));
    CHECK_FALSE(sync.InOurScene(1, 100 * kMs + Sync::kSceneStaleUs));
    CHECK(sync.SceneDecider(2, 200 * kMs) == 1);
    CHECK(sync.SceneDecider(2, 100 * kMs + Sync::kSceneStaleUs) == 2);  // player 1 gone: we decide
}

TEST_CASE("objects: a life write held through our event lands later and is no hit of ours (#144)") {
    // The owner's hit asks for life 4 -> 3; the write waits 2 s (our Link in a talk with it),
    // so the walk reads 4 all that time. Then it lands: with Written the drop is ours, no DAMAGE.
    const auto run = [](bool told) {
        Sync sync;
        sync.SetHurt(true);
        Tick(sync, 0, {Enemy(0x100, 0x11, 4)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = id;
        s.state.life = proto::ObjectLife{3, 4};
        sync.Receive(s);
        std::size_t asked = 0;
        for (std::uint64_t t = 10; t < 2000; t += 50) {
            asked += Tick(sync, t * kMs, {Enemy(0x100, 0x11, 4)}).writes.size();  // held: not made
        }
        CHECK(asked >= 1);
        if (told) {
            sync.Written(0x100, 3, 2000 * kMs);
        }
        std::size_t damage = 0;
        for (std::uint64_t t = 2000; t < 3000; t += 50) {
            damage += All<proto::Damage>(Tick(sync, t * kMs, {Enemy(0x100, 0x11, 3)})).size();
        }
        return damage;
    };
    CHECK(run(true) == 0);
    CHECK(run(false) >= 1);  // the bug the review found: the late drop went back as our hit
}

TEST_CASE("objects: another player's kill held through our Link's death event lands as the killing blow (row 172)") {
    // Run 051351: B killed A's Littles while A's Link was in its own death event. The hurt was held (coop_guard.h),
    // the Sync wrote its target as a plain life after kHurtWaitUs, and that plain write replaced the held hurt: the
    // Little died through its Life step with no hitter, and the Floormaster never counted it (stuck in Grow_Wait).
    Sync sync;
    sync.SetHurt(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    proto::Damage d;
    d.player_number = 2;
    d.id = id;
    d.amount = 2;
    sync.Receive(d);
    CoopGuard::Held<LifeWrite> held{[](LifeWrite& kept, LifeWrite&& newer) { CoopGuard::MergeLife(kept, std::move(newer)); }};
    const CoopGuard::Local dying{true, CoopGuard::Vec3{0, 0, 0}};
    const auto where = [](std::uint64_t) { return std::optional<CoopGuard::Vec3>{CoopGuard::Vec3{2, 0, 0}}; };
    const auto hash = [](std::uint64_t) { return std::optional<std::uint64_t>{0x11}; };
    std::size_t asked = 0;
    for (std::uint64_t t = 10; t < 3000; t += 50) {
        auto writes = Tick(sync, t * kMs, {Enemy(0x100, 0x11, 2)}).writes;  // held: the game keeps 2
        asked += writes.size();
        CHECK(held.Pass(std::move(writes), dying, where, hash).apply.empty());
    }
    CHECK(asked >= 2);  // the hurt, then the Sync's fallback write of its target
    auto out = held.Pass({}, CoopGuard::Local{false, CoopGuard::Vec3{0, 0, 0}}, where, hash);
    REQUIRE(out.apply.size() == 1);
    CHECK(out.released == 1);
    CHECK(out.apply[0].life == 0);
    CHECK(out.apply[0].hurt == 2);    // a hurt: the replayed hit, not a plain life
    CHECK(out.apply[0].hitter == 2);  // the killing blow is P2's (its replay names the Player as the killer)
    // Released: the walk then sees the game take it (2 -> 0), and that drop is no hit of ours.
    sync.Written(0x100, 0, 3000 * kMs);
    std::size_t damage = 0;
    for (std::uint64_t t = 3010; t < 4000; t += 50) {
        damage += All<proto::Damage>(Tick(sync, t * kMs, {Enemy(0x100, 0x11, 0)})).size();
    }
    CHECK(damage == 0);
}

TEST_CASE("objects: Written for an actor the Sync does not know, or a life not lower, does nothing") {
    Sync sync;
    sync.Written(0x999, 0, 0);
    Tick(sync, 0, {Enemy(0x100, 0x11, 3)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    sync.Written(0x100, 5, 0);  // not a drop
    // Our own hit afterwards still goes to the owner.
    Tick(sync, 100 * kMs, {Enemy(0x100, 0x11, 2)});
    CHECK(All<proto::Damage>(Tick(sync, 400 * kMs, {Enemy(0x100, 0x11, 2)})).size() == 1);
}

TEST_CASE("objects: a released write the game ignores is written as life, and our next hit still goes") {
    Sync sync;
    sync.SetHurt(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 4)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    // A held write to 3 lands at 2000 ms, but the game never takes it (life stays 4).
    sync.Written(0x100, 3, 2000 * kMs);
    std::size_t rewritten = 0;
    for (std::uint64_t t = 2000; t < 2600; t += 50) {
        // Until the Sync writes the life itself the game keeps 4; that write lands at once.
        for (const auto& w : Tick(sync, t * kMs, {Enemy(0x100, 0x11, rewritten ? 3 : 4)}).writes) {
            rewritten += w.life == 3 ? 1 : 0;
        }
    }
    CHECK(rewritten == 1);  // after kHurtWaitUs the life is written as the owner has it
    // Our Link's real hit afterwards (3 -> 2) goes to the owner: nothing left over swallows it.
    Tick(sync, 2700 * kMs, {Enemy(0x100, 0x11, 3)});
    Tick(sync, 4000 * kMs, {Enemy(0x100, 0x11, 2)});
    CHECK(All<proto::Damage>(Tick(sync, 4300 * kMs, {Enemy(0x100, 0x11, 2)})).size() == 1);
}

TEST_CASE("objects: ganondorf-hang-0153: where a sword hit's reaction never ends (Ganondorf, Twinrova)") {
    using CoopObjects::SwordHitHangs;
    // The reaction they would play has no animation of theirs to end on: in the air it never ends.
    CHECK(SwordHitHangs("Enemy_DungeonBoss_Ganondorf", "BasicAttack_Loop"));
    CHECK(SwordHitHangs("Enemy_DungeonBoss_Ganondorf", "Fly"));
    CHECK(SwordHitHangs("Enemy_DungeonBoss_Twinrova", "RushAttack_Loop"));
    // Down: hit as before.
    for (const char* down : {"DownTimeReaction_Start", "DownTimeReaction_Loop", "DownTimeReaction_Damage",
                             "LightBallDamage_Loop"}) {
        CHECK_FALSE(SwordHitHangs("Enemy_DungeonBoss_Ganondorf", down));
    }
    CHECK_FALSE(SwordHitHangs("Enemy_DungeonBoss_Twinrova", "Down_Loop"));
    CHECK(SwordHitHangs("Enemy_DungeonBoss_Twinrova", "Fall"));  // (a move of her own, no down)
    CHECK_FALSE(SwordHitHangs("Enemy_DungeonBoss_Ganondorf", ""));  // (move not read: as before)
    // The others have the animation, or a small hit module of their own.
    for (const char* other : {"Enemy_DungeonBoss_PhantomGanon", "Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_Ganon",
                              "Enemy_DungeonBoss_Volvagia", "Enemy_DungeonBoss_Morpha"}) {
        CHECK_FALSE(SwordHitHangs(other, "Fly"));
    }
}

TEST_CASE("objects: stun animations (issue 150)") {
    using CoopObjects::IsStunAnimation;
    CHECK(IsStunAnimation("Stun_Lp"));
    CHECK(IsStunAnimation("Stun_St_Attack_Chance"));
    CHECK(IsStunAnimation("Down_Start"));
    CHECK(IsStunAnimation("Fall_St"));
    CHECK(IsStunAnimation("Stun"));
    CHECK(IsStunAnimation("Down_Loop_ModelOnlyLOD"));
    CHECK_FALSE(IsStunAnimation("Walk"));
    CHECK_FALSE(IsStunAnimation("Damage"));
    CHECK_FALSE(IsStunAnimation("Attack_Chance"));
    // Row 169: the other bosses' chance times and down reactions (their AS files).
    CHECK(IsStunAnimation("ChanceTime"));               // Morpha
    CHECK(IsStunAnimation("Chance_time_St"));           // Morpha
    CHECK(IsStunAnimation("ChanceTimeDamageStart"));    // Volvagia
    CHECK(IsStunAnimation("ChanceTime_Loop"));          // the Poe sisters
    CHECK(IsStunAnimation("Chance_St"));                // the Poe sisters
    CHECK(IsStunAnimation("DownTimeReaction_Start"));   // Phantom Ganon, Ganondorf
    CHECK(IsStunAnimation("Down"));                     // King Dodongo after a swallowed bomb
    CHECK_FALSE(IsStunAnimation("ChanceAfterAttack"));  // Gohma's own move
    CHECK_FALSE(IsStunAnimation("BombEat"));
    CHECK_FALSE(IsStunAnimation("Mat_Stun"));
    CHECK_FALSE(IsStunAnimation("Downward"));
    CHECK_FALSE(IsStunAnimation(""));
    // Row 211: stuns with another first word (every boss and mid-boss AS file).
    CHECK(IsStunAnimation("LightBallDamage_Start"));  // Ganondorf: his ball sent back into him
    CHECK(IsStunAnimation("LightBallDamage_Loop"));
    CHECK(IsStunAnimation("LightBallDamage_End_ModelOnlyLOD"));
    CHECK(IsStunAnimation("LightArrowDown_Start"));   // Ganon: a light arrow
    CHECK(IsStunAnimation("LightArrowDamage_Loop"));
    CHECK(IsStunAnimation("Lightarrow_Damage_St"));
    CHECK(IsStunAnimation("StunA"));                  // Lizalfos, Gerudo Thief
    CHECK(IsStunAnimation("StunAirB"));               // Lizalfos
    CHECK(IsStunAnimation("ShortStun_L"));            // Big Octo
    CHECK_FALSE(IsStunAnimation("LightBall"));        // Ganondorf's throw
    CHECK_FALSE(IsStunAnimation("Parry_St"));         // his volley
    CHECK_FALSE(IsStunAnimation("SmallDamage"));
    CHECK_FALSE(IsStunAnimation("Damage_St"));
    // Review 01112-e: Dark Link's chance window and no-life stuns, Ganon's tail window.
    CHECK(IsStunAnimation("Dark_Chance_St"));
    CHECK(IsStunAnimation("Dark_Chance"));
    CHECK(IsStunAnimation("Dark_Chance_Damage_B"));
    CHECK(IsStunAnimation("DarkChanceStPreBerserk"));
    CHECK(IsStunAnimation("Paralysis_St_D"));
    CHECK(IsStunAnimation("Freeze"));
    CHECK(IsStunAnimation("FreezeBreak"));
    CHECK(IsStunAnimation("Tail_Chance"));
    CHECK_FALSE(IsStunAnimation("Dark_Wait"));
    CHECK_FALSE(IsStunAnimation("Dark_Move_Run"));
    CHECK_FALSE(IsStunAnimation("Dark_Sword_Attack_Charge_From_L_Post"));
    CHECK_FALSE(IsStunAnimation("Tail_NearDamage"));
    // Their own moves, not stuns of a hit.
    CHECK_FALSE(IsStunAnimation("BigChance"));               // Gerudo Thief
    CHECK_FALSE(IsStunAnimation("Tired_Loop"));              // Kotake, Koume
    CHECK_FALSE(IsStunAnimation("SpinChanceLp"));            // Morpha's tentacle
    CHECK_FALSE(IsStunAnimation("Spin_Chance_St_Long"));
    CHECK_FALSE(IsStunAnimation("Ceiling_Spawn_Chance_Lp"));  // Gohma
    CHECK_FALSE(IsStunAnimation("Repel_Down"));              // Dead Hand
    CHECK_FALSE(IsStunAnimation("Parry_Failure_St"));        // Ganondorf
}

TEST_CASE("objects: a boss copy stunned here sends a DAMAGE of 0 and keeps its stun (issue 150)") {
    const std::string gohma = "Enemy_DungeonBoss_Gohma";
    Sync owner;
    Seen e = Enemy(0x100, 0x11, 12, 0.0f, gohma);
    e.animation = proto::Animation{"Walk", 10.0f, 1.0f};
    Tick(owner, 0, {e});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1, 4);
    auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
    REQUIRE(samples.size() == 1);

    Sync copy;
    Seen c = Enemy(0x200, 0x11, 12, 0.0f, gohma);
    c.animation = proto::Animation{"Walk", 10.0f, 1.0f};
    Tick(copy, 0, {c}, 2);
    Own(copy, id, 1, 4);
    proto::ObjectSample s = samples[0];
    s.player_number = 1;
    s.state.time = {1000 * kMs, 1};
    copy.Receive(s);
    CHECK(All<proto::Damage>(Tick(copy, 1010 * kMs, {c}, 2)).empty());

    // A seed in its eye here: our copy's own game stuns it, no life lost.
    c.animation = proto::Animation{"Stun_St_Attack_Chance", 0.0f, 1.0f};
    auto damage = All<proto::Damage>(Tick(copy, 1100 * kMs, {c}, 2));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].id == id);
    CHECK(damage[0].epoch == 4);
    CHECK(damage[0].amount == 0);
    // The owner's 'Walk' is not played over our stun (a boss keeps its own until design phase 6: the Mover does not
    // cover it, CoversOwnReaction; the old kReactHoldUs hold in Plays is gone).
    std::vector<CoopObjects::PlayWish> plays;
    copy.Plays(1110 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].keep_own_stun);
    CHECK(CoopObjects::CoversOwnReaction(plays[0], "Stun_St_Attack_Chance"));
    // design-enemy-sync phase 6: gated as a plain copy (Pass::boss_stun while kept); its own stun passes the gate
    // and is kept until kBossStunPassUs after its DAMAGE 0 with no hand-over, then the owner's animation goes over
    // it again (and the owner replays the hit); a stun still asked kStunEveryUs after it is said again.
    CHECK(plays[0].boss);
    CHECK(plays[0].gate);
    plays.clear();
    copy.Plays(1590 * kMs, plays);  // (its DAMAGE 0 went out at 1100)
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].keep_own_stun);
    plays.clear();
    copy.Plays(1600 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].boss);
    CHECK(plays[0].gate);
    CHECK_FALSE(plays[0].keep_own_stun);
    CHECK_FALSE(CoopObjects::CoversOwnReaction(plays[0], "Stun_St_Attack_Chance"));
    CHECK(Sync::BossStunPasses(0, 1600 * kMs));
    CHECK_FALSE(Sync::BossStunPasses(1100 * kMs, 3099 * kMs));
    CHECK(Sync::BossStunPasses(1100 * kMs, 3100 * kMs));
    // Still stunned: said once.
    c.animation = proto::Animation{"Stun_Lp", 0.0f, 1.0f};
    CHECK(All<proto::Damage>(Tick(copy, 1200 * kMs, {c}, 2)).empty());
    // Stunned again soon after: not said again within 2 s.
    c.animation = proto::Animation{"Walk", 0.0f, 1.0f};
    Tick(copy, 1300 * kMs, {c}, 2);
    c.animation = proto::Animation{"Stun_Lp", 0.0f, 1.0f};
    CHECK(All<proto::Damage>(Tick(copy, 1400 * kMs, {c}, 2)).empty());
    // Later it is.
    c.animation = proto::Animation{"Walk", 0.0f, 1.0f};
    Tick(copy, 3200 * kMs, {c}, 2);
    c.animation = proto::Animation{"Down_Start", 0.0f, 1.0f};
    CHECK(All<proto::Damage>(Tick(copy, 3300 * kMs, {c}, 2)).size() == 1);

    // The owner takes a DAMAGE of 0 as no hit at all.
    proto::Damage zero = damage[0];
    zero.player_number = 2;
    owner.Receive(zero);
    auto step = Tick(owner, 1200 * kMs, {e});
    CHECK(step.writes.empty());
}

// ai-stuns: a nut, boomerang or hookshot stun on a plain enemy's copy takes no life: the copy's own game stuns it, and
// a DAMAGE of 0 asks the server to hand it to us. The owner's animation is not played over the stun.
TEST_CASE("objects: a plain enemy's copy stunned here sends a DAMAGE of 0, its own stun is not kept (phase 4)") {
    const std::string lizalfos = "Enemy_Lizalfos";
    Sync owner;
    Seen e = Enemy(0x100, 0x11, 6, 0.0f, lizalfos);
    e.animation = proto::Animation{"Walk", 10.0f, 1.0f};
    Tick(owner, 0, {e});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1, 3);
    auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
    REQUIRE(samples.size() == 1);

    Sync copy;
    Seen c = Enemy(0x200, 0x11, 6, 0.0f, lizalfos);
    c.animation = proto::Animation{"Walk", 10.0f, 1.0f};
    Tick(copy, 0, {c}, 2);
    Own(copy, id, 1, 3);
    proto::ObjectSample s = samples[0];
    s.player_number = 1;
    s.state.time = {1000 * kMs, 1};
    copy.Receive(s);
    CHECK(All<proto::Damage>(Tick(copy, 1010 * kMs, {c}, 2)).empty());

    c.animation = proto::Animation{"StunA_St", 0.0f, 1.0f};
    auto damage = All<proto::Damage>(Tick(copy, 1100 * kMs, {c}, 2));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].id == id);
    CHECK(damage[0].epoch == 3);
    CHECK(damage[0].amount == 0);
    // design-enemy-sync phase 4: its own stun is not kept (the stun shown is the owner's: ours once the server
    // hands it over, or the owner's replay of the hit): the owner's 'Walk' stays wished, not kept from slot 0.
    std::vector<CoopObjects::PlayWish> plays;
    copy.Plays(1110 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Walk");
    CHECK_FALSE(plays[0].keep_own_stun);
    REQUIRE(plays[0].gate);
    // review-0121-b: the gate still lets its own plain stun play (the N4 fallback): that one is not covered either
    // (one writer for the stun), any other own animation is; ungated (no gate entry) nothing of its own is kept.
    CHECK(CoopObjects::CoversOwnReaction(plays[0], "StunA_St"));
    CHECK_FALSE(CoopObjects::CoversOwnReaction(plays[0], "Down_Start"));  // its knock-down: no plain stun
    CHECK_FALSE(CoopObjects::CoversOwnReaction(plays[0], "Run"));
    CoopObjects::PlayWish owner_stun = plays[0];
    owner_stun.name = "StunA_St";  // the owner's own stun is played over it as usual
    CHECK_FALSE(CoopObjects::CoversOwnReaction(owner_stun, "Stun_Lp"));
    CoopObjects::PlayWish ungated = plays[0];
    ungated.gate = false;
    CHECK_FALSE(CoopObjects::CoversOwnReaction(ungated, "StunA_St"));
    // The gate's pass-through and this cover read the same names.
    CHECK(CoopObjects::IsPlainStunAnimation("StunA_St"));
    CHECK_FALSE(CoopObjects::IsPlainStunAnimation("Down_Start"));
    CHECK(copy.TakeOwnStuns().empty());  // the boss table's own time is a boss's only
}

// geno-polish-ai: the owner's plain enemy in its own Down (a life hit there, its own move) is in no stun, so our copy's
// own stun still asks for it. Before, the owner's animation was read with the boss rule (Down counts) and kept it.
TEST_CASE("objects: a plain enemy's copy stunned here asks while the owner's is in its own Down (ai-stuns)") {
    const std::string lizalfos = "Enemy_Lizalfos";
    Sync owner;
    Seen e = Enemy(0x100, 0x11, 6, 0.0f, lizalfos);
    e.animation = proto::Animation{"Down_Start", 10.0f, 1.0f};
    Tick(owner, 0, {e});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1, 3);
    auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
    REQUIRE(samples.size() == 1);

    Sync copy;
    Seen c = Enemy(0x200, 0x11, 6, 0.0f, lizalfos);
    c.animation = proto::Animation{"Down_Start", 10.0f, 1.0f};
    Tick(copy, 0, {c}, 2);
    Own(copy, id, 1, 3);
    proto::ObjectSample s = samples[0];
    s.player_number = 1;
    s.state.time = {1000 * kMs, 1};
    copy.Receive(s);
    Tick(copy, 1010 * kMs, {c}, 2);
    c.animation = proto::Animation{"StunA_St", 0.0f, 1.0f};
    const auto damage = All<proto::Damage>(Tick(copy, 1100 * kMs, {c}, 2));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].amount == 0);
}

// ai-stuns (NEXT33 lane run): another player's nut, shown here as a copy, bursts here too and stuns our copy. That
// stun is the thrower's: its own game asks. Ours only shows it; no DAMAGE, so the enemy never goes to a non-thrower.
TEST_CASE("objects: a plain enemy's copy stunned beside another player's shot copy asks nothing (ai-stuns)") {
    const std::string baba = "Enemy_Dekubaba";
    Sync owner;
    Seen e = Enemy(0x100, 0x11, 2, 0.0f, baba);
    e.animation = proto::Animation{"Attack", 10.0f, 1.0f};
    Tick(owner, 0, {e});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1, 3);
    auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
    REQUIRE(samples.size() == 1);

    Sync copy;
    std::vector<proto::Vec3> asked;
    copy.SetShotHitNear([&](const proto::Vec3& at, std::uint64_t) {
        asked.push_back(at);
        return true;
    });
    Seen c = Enemy(0x200, 0x11, 2, 0.0f, baba);
    c.animation = proto::Animation{"Attack", 10.0f, 1.0f};
    Tick(copy, 0, {c}, 2);
    Own(copy, id, 1, 3);
    proto::ObjectSample s = samples[0];
    s.player_number = 1;
    s.state.time = {1000 * kMs, 1};
    copy.Receive(s);
    Tick(copy, 1010 * kMs, {c}, 2);

    c.animation = proto::Animation{"Stun_Start", 0.0f, 1.0f};
    CHECK(All<proto::Damage>(Tick(copy, 1100 * kMs, {c}, 2)).empty());
    CHECK_FALSE(asked.empty());
    // design-enemy-sync phase 4: the stun is the thrower's game's (it asks); ours shows the owner's animation, its
    // own stun not kept.
    std::vector<CoopObjects::PlayWish> plays;
    copy.Plays(1110 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK_FALSE(plays[0].keep_own_stun);
    c.animation = proto::Animation{"Stun_Loop", 0.0f, 1.0f};
    CHECK(All<proto::Damage>(Tick(copy, 3500 * kMs, {c}, 2)).empty());

    // Our own nut hit it (its game's hit record names our shot, issue 133) beside their shot copy: ours, so it asks.
    c.animation = proto::Animation{"Attack", 10.0f, 1.0f};
    Tick(copy, 6000 * kMs, {c}, 2);
    c.hit_ours = true;
    Tick(copy, 6050 * kMs, {c}, 2);
    c.hit_ours.reset();
    c.animation = proto::Animation{"Stun_Start", 0.0f, 1.0f};
    auto damage = All<proto::Damage>(Tick(copy, 6100 * kMs, {c}, 2));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].amount == 0);
}

TEST_CASE("objects: King Dodongo's copy does not lie down again alone while its owner's gets up and rolls") {
    // Owner play test rc-0152-7 (P1.dod 3323-3337): the copy's own AI went back to 'Down' in the owner's 'Damage_End'.
    const std::string dodongo = "Enemy_DungeonBoss_Dodongo";
    CHECK(CoopObjects::UpFromDown(dodongo, "Damage_End"));
    CHECK(CoopObjects::UpFromDown(dodongo, "Rolling_Start"));
    CHECK_FALSE(CoopObjects::UpFromDown(dodongo, "Damage"));
    CHECK_FALSE(CoopObjects::UpFromDown(dodongo, "BombEat"));
    CHECK_FALSE(CoopObjects::UpFromDown(dodongo, ""));
    CHECK_FALSE(CoopObjects::UpFromDown("Enemy_DungeonBoss_Gohma", "Damage_End"));

    for (const std::string& owners : std::vector<std::string>{"Damage_End", "Rolling_Start", "BombEat"}) {
        CAPTURE(owners);
        const bool up = owners != "BombEat";
        Sync owner;
        Seen e = Enemy(0x100, 0x11, 1, 0.0f, dodongo);
        e.animation = proto::Animation{owners, 10.0f, 1.0f};
        Tick(owner, 0, {e});
        const proto::ObjectId id = *owner.IdOf(0x100);
        Own(owner, id, 1, 4);
        const auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
        REQUIRE(samples.size() == 1);

        Sync copy;
        Seen c = Enemy(0x200, 0x11, 1, 0.0f, dodongo);
        c.animation = proto::Animation{owners, 10.0f, 1.0f};
        Tick(copy, 0, {c}, 2);
        Own(copy, id, 1, 4);
        proto::ObjectSample s = samples[0];
        s.player_number = 1;
        s.state.time = {1000 * kMs, 1};
        copy.Receive(s);
        Tick(copy, 1010 * kMs, {c}, 2);
        c.animation = proto::Animation{"Down", 0.0f, 1.0f};
        const auto asks = All<proto::Damage>(Tick(copy, 1100 * kMs, {c}, 2));
        const auto stuns = copy.TakeOwnStuns();
        std::vector<CoopObjects::PlayWish> plays;
        copy.Plays(1110 * kMs, plays);
        REQUIRE_FALSE(plays.empty());
        CHECK(plays[0].name == owners);
        CHECK(plays[0].keep_own_stun == !up);  // up: the owner's animation goes over it, its own is refused
        CHECK(asks.size() == (up ? 0u : 1u));   // and no stun is said to the owner
        CHECK(stuns.empty() == up);
    }
}

TEST_CASE("objects: a boss copy's own stun is told every walk while it plays, never the owner's (row 169)") {
    const std::string dodongo = "Enemy_DungeonBoss_Dodongo";
    Sync owner;
    Seen e = Enemy(0x100, 0x11, 1, 0.0f, dodongo);
    e.animation = proto::Animation{"Inhale", 10.0f, 1.0f};
    Tick(owner, 0, {e});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1, 4);
    auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
    REQUIRE(samples.size() == 1);
    CHECK(owner.TakeOwnStuns().empty());  // (none read yet)

    Sync copy;
    Seen c = Enemy(0x200, 0x11, 1, 0.0f, dodongo);
    c.animation = proto::Animation{"Inhale", 10.0f, 1.0f};
    Tick(copy, 0, {c}, 2);
    Own(copy, id, 1, 4);
    proto::ObjectSample s = samples[0];
    s.player_number = 1;
    s.state.time = {1000 * kMs, 1};
    copy.Receive(s);
    Tick(copy, 1010 * kMs, {c}, 2);
    CHECK(copy.TakeOwnStuns().empty());

    // The bomb our Link threw went off in its mouth here: its own interrupt runs it 'Down' (no life lost).
    c.animation = proto::Animation{"Down_St", 0.0f, 1.0f};
    CHECK(All<proto::Damage>(Tick(copy, 1100 * kMs, {c}, 2)).size() == 1);  // the hand-over ask, as before
    CHECK(copy.TakeOwnStuns() == std::vector<std::uint64_t>{0x200});
    // Every walk while it lies there (the hand-over ask said once).
    c.animation = proto::Animation{"Down", 0.0f, 1.0f};
    CHECK(All<proto::Damage>(Tick(copy, 1200 * kMs, {c}, 2)).empty());
    CHECK(copy.TakeOwnStuns() == std::vector<std::uint64_t>{0x200});
    // Up again: no more.
    c.animation = proto::Animation{"Down_Ed", 0.0f, 1.0f};
    Tick(copy, 1300 * kMs, {c}, 2);
    CHECK(copy.TakeOwnStuns().size() == 1);
    c.animation = proto::Animation{"Walk", 0.0f, 1.0f};
    Tick(copy, 1400 * kMs, {c}, 2);
    CHECK(copy.TakeOwnStuns().empty());

    // The owner's boss is stunned: the copy plays the owner's 'Down', which is no stun of its own. (A walk takes
    // in its samples at its end, so the copy shows the owner's 'Down' a walk after it came, never before.)
    proto::ObjectSample down = s;
    down.state.time = {1500 * kMs, 2};
    down.state.animation = proto::Animation{"Down", 0.0f, 1.0f};
    copy.Receive(down);
    Tick(copy, 1550 * kMs, {c}, 2);
    CHECK(copy.TakeOwnStuns().empty());
    c.animation = proto::Animation{"Down", 0.0f, 1.0f};
    CHECK(All<proto::Damage>(Tick(copy, 1600 * kMs, {c}, 2)).empty());
    CHECK(copy.TakeOwnStuns().empty());
    // The owner's boss is up again a walk before the copy is: still the owner's stun, nothing told.
    proto::ObjectSample up = s;
    up.state.time = {1640 * kMs, 3};
    up.state.animation = proto::Animation{"Walk", 0.0f, 1.0f};
    copy.Receive(up);
    Tick(copy, 1650 * kMs, {c}, 2);
    CHECK(copy.TakeOwnStuns().empty());
    CHECK(All<proto::Damage>(Tick(copy, 1660 * kMs, {c}, 2)).empty());
    CHECK(copy.TakeOwnStuns().empty());

    // Our own boss in a stun: nothing told (it is no copy).
    e.animation = proto::Animation{"Down", 0.0f, 1.0f};
    Tick(owner, 1700 * kMs, {e});
    CHECK(owner.TakeOwnStuns().empty());
}

TEST_CASE("objects: a boss's other AS slots go with its samples and are played on the copy (gohma-sync, issue 150)") {
    const std::string gohma = "Enemy_DungeonBoss_Gohma";
    Sync owner;
    Seen e = Enemy(0x100, 0x11, 12, 0.0f, gohma);
    e.animation = proto::Animation{"Stun_Lp", 10.0f, 1.0f};
    e.slots = {{1, {"Eyelid_Up", 3.0f, 1.0f}}, {2, {"", 0.0f, 0.0f}}};
    Tick(owner, 0, {e});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1, 4);
    auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
    REQUIRE(samples.size() == 1);
    REQUIRE(samples[0].state.slots);
    CHECK(*samples[0].state.slots == e.slots);
    // Only the eye slot changes (the guard comes down): a new sample at once.
    e.slots[0].animation = proto::Animation{"GuardArm", 0.0f, 1.0f};
    auto changed = All<proto::ObjectSample>(Tick(owner, 200 * kMs, {e}));
    REQUIRE(changed.size() == 1);
    CHECK(changed[0].state.slots->at(0).animation.name == "GuardArm");

    Sync copy;
    Seen c = Enemy(0x200, 0x11, 12, 0.0f, gohma);
    c.animation = proto::Animation{"Walk", 0.0f, 1.0f};
    c.slots = {{1, {"GuardWait", 0.0f, 1.0f}}};  // its own AI's guard
    Tick(copy, 0, {c}, 2);
    Own(copy, id, 1, 4);
    proto::ObjectSample s = samples[0];
    s.player_number = 1;
    s.state.time = {1000 * kMs, 1};
    copy.Receive(s);
    Tick(copy, 1010 * kMs, {c}, 2);  // the copy takes the sample in
    std::vector<CoopObjects::PlayWish> plays;
    copy.Plays(1020 * kMs, plays);
    REQUIRE(plays.size() == 2);  // slot 0 and the eyelid; the empty slot 2 is left alone
    CHECK(plays[0].slot == 0);
    CHECK(plays[0].name == "Stun_Lp");
    CHECK(plays[1].address == 0x200);
    CHECK(plays[1].slot == 1);
    CHECK(plays[1].name == "Eyelid_Up");
    CHECK(plays[1].sample == plays[0].sample);

    // A plain enemy's samples carry no slots.
    Sync plain;
    Seen p = Enemy(0x300, 0x33, 2, 0.0f, "Enemy_Stalchild");
    p.animation = proto::Animation{"Walk", 0.0f, 1.0f};
    Tick(plain, 0, {p});
    Own(plain, *plain.IdOf(0x300), 1);
    auto ps = All<proto::ObjectSample>(Tick(plain, 10 * kMs, {p}));
    REQUIRE(ps.size() == 1);
    CHECK_FALSE(ps[0].state.slots);
}

TEST_CASE("objects: a boss's brain and action verbs go with its samples, a new one at once (native boss sync)") {
    const std::string gohma = "Enemy_DungeonBoss_Gohma";
    Sync owner;
    Seen e = Enemy(0x100, 0x11, 12, 0.0f, gohma);
    e.animation = proto::Animation{"Wait", 0.0f, 1.0f};
    e.bsa = proto::BossBsa{1, 2, std::nullopt, {}};
    Tick(owner, 0, {e});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1, 4);
    auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
    REQUIRE(samples.size() == 1);
    REQUIRE(samples[0].state.bsa);
    CHECK(samples[0].state.bsa->brain_verb == 2);
    // Nothing new, standing still: no sample (until the still one, 1 s).
    CHECK(All<proto::ObjectSample>(Tick(owner, 100 * kMs, {e})).empty());
    // A new verb (seq 2), nothing else changed: a sample at the next 50 ms step.
    e.bsa = proto::BossBsa{2, 3, std::nullopt, {}};
    auto changed = All<proto::ObjectSample>(Tick(owner, 200 * kMs, {e}));
    REQUIRE(changed.size() == 1);
    CHECK(changed[0].state.bsa->seq == 2);

    // The copy keeps the owner's latest for the boss module, and its AI is never held.
    Sync copy;
    Seen c = Enemy(0x200, 0x11, 12, 0.0f, gohma);
    c.animation = proto::Animation{"Walk", 0.0f, 1.0f};
    Tick(copy, 0, {c}, 2);
    Own(copy, id, 1, 4);
    CHECK(copy.BossVerbsIn(2000 * kMs).empty());
    proto::ObjectSample s = changed[0];
    s.player_number = 1;
    s.state.time = {1000 * kMs, 1};
    copy.Receive(s);
    Tick(copy, 1010 * kMs, {c}, 2);
    const auto in = copy.BossVerbsIn(2000 * kMs);
    REQUIRE(in.size() == 1);
    CHECK(in[0].first == 0x200);
    CHECK(in[0].second.brain_verb == 3);

    // A new owner (player 3): the old owner's state is not handed on as the
    // new owner's; the AI still runs; the new owner's first sample is taken,
    // even with a lower seq (it lagged the old one).
    Own(copy, id, 3, 5);
    Tick(copy, 1100 * kMs, {c}, 2);
    CHECK(copy.BossVerbsIn(2000 * kMs).empty());
    s.player_number = 3;
    s.epoch = 5;
    s.state.bsa = proto::BossBsa{1, 7, std::nullopt, {}};
    s.state.time = {1200 * kMs, 1};
    copy.Receive(s);
    Tick(copy, 1210 * kMs, {c}, 2);
    const auto taken = copy.BossVerbsIn(2000 * kMs);
    REQUIRE(taken.size() == 1);
    CHECK(taken[0].second.brain_verb == 7);
    CHECK(taken[0].second.seq == 1);

    // A plain enemy's samples carry no verbs.
    Sync plain;
    Seen p = Enemy(0x300, 0x33, 2, 0.0f, "Enemy_Stalchild");
    Tick(plain, 0, {p});
    Own(plain, *plain.IdOf(0x300), 1);
    auto ps = All<proto::ObjectSample>(Tick(plain, 10 * kMs, {p}));
    REQUIRE(ps.size() == 1);
    CHECK_FALSE(ps[0].state.bsa);
}

TEST_CASE("objects: no stun DAMAGE from our own enemy, a plain enemy's knock-down, or when the owner is stunned too") {
    const std::string gohma = "Enemy_DungeonBoss_Gohma";
    Seen plain = Enemy(0x300, 0x33, 2, 0.0f, "Enemy_Stalchild");
    plain.animation = proto::Animation{"Walk", 0.0f, 1.0f};
    Seen mine = Enemy(0x500, 0x55, 2, 0.0f, "Enemy_Stalchild");
    mine.animation = proto::Animation{"Walk", 0.0f, 1.0f};
    Seen boss = Enemy(0x400, 0x44, 12, 0.0f, gohma);
    boss.animation = proto::Animation{"Walk", 0.0f, 1.0f};
    Sync sync;
    Tick(sync, 0, {plain, mine, boss}, 2);
    Own(sync, *sync.IdOf(0x300), 1);
    Own(sync, *sync.IdOf(0x500), 2);  // ours
    Own(sync, *sync.IdOf(0x400), 2);  // ours
    // ai-stuns: a plain enemy's 'Down' / 'Fall' are its own moves or a hit's, no stun; only a boss's are.
    plain.animation = proto::Animation{"Down_Start", 0.0f, 1.0f};
    mine.animation = proto::Animation{"Stun_Lp", 0.0f, 1.0f};
    boss.animation = proto::Animation{"Stun_Lp", 0.0f, 1.0f};
    CHECK(All<proto::Damage>(Tick(sync, 100 * kMs, {plain, mine, boss}, 2)).empty());

    // A copy whose owner's boss is stunned already: its stun is the owner's.
    Sync owner;
    Seen e = Enemy(0x100, 0x11, 12, 0.0f, gohma);
    e.animation = proto::Animation{"Stun_Lp", 0.0f, 1.0f};
    Tick(owner, 0, {e});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1);
    auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
    REQUIRE(samples.size() == 1);
    Sync copy;
    Seen c = Enemy(0x200, 0x11, 12, 0.0f, gohma);
    c.animation = proto::Animation{"Walk", 0.0f, 1.0f};
    Tick(copy, 0, {c}, 2);
    Own(copy, id, 1);
    proto::ObjectSample s = samples[0];
    s.player_number = 1;
    s.state.time = {1000 * kMs, 1};
    copy.Receive(s);
    Tick(copy, 1010 * kMs, {c}, 2);
    c.animation = proto::Animation{"Stun_Lp", 0.0f, 1.0f};
    CHECK(All<proto::Damage>(Tick(copy, 1100 * kMs, {c}, 2)).empty());
}

TEST_CASE("objects: a boss whose 'Fall' is its own move is in no stun there (Twinrova, Dark Link)") {
    for (const std::string boss : {"Enemy_DungeonBoss_Twinrova", "Enemy_MiddleBoss_DarkLink"}) {
        CAPTURE(boss);
        CHECK_FALSE(CoopObjects::IsStunFor(boss, "Fall"));
        CHECK(CoopObjects::IsStunFor(boss, "Down_Start"));
        // The owner's boss is in its own 'Fall'. Ours falls too: nothing is sent. Then our hit knocks ours down: that
        // stun is ours (before, the owner's 'Fall' was read as a stun and ours was dropped).
        Sync owner;
        Seen e = Enemy(0x100, 0x11, 12, 0.0f, boss);
        e.animation = proto::Animation{"Fall", 0.0f, 1.0f};
        Tick(owner, 0, {e});
        const proto::ObjectId id = *owner.IdOf(0x100);
        Own(owner, id, 1);
        auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
        REQUIRE(samples.size() == 1);
        Sync copy;
        Seen c = Enemy(0x200, 0x11, 12, 0.0f, boss);
        c.animation = proto::Animation{"Fly_Wait", 0.0f, 1.0f};
        Tick(copy, 0, {c}, 2);
        Own(copy, id, 1);
        c.animation = proto::Animation{"Fall", 0.0f, 1.0f};
        CHECK(All<proto::Damage>(Tick(copy, 1005 * kMs, {c}, 2)).empty());  // (before the owner's sample came)
        proto::ObjectSample s = samples[0];
        s.player_number = 1;
        s.state.time = {1000 * kMs, 1};
        copy.Receive(s);
        CHECK(All<proto::Damage>(Tick(copy, 1010 * kMs, {c}, 2)).empty());
        std::vector<CoopObjects::PlayWish> plays;
        copy.Plays(1015 * kMs, plays);
        REQUIRE(plays.size() == 1);
        CHECK(CoopObjects::CoversOwnReaction(plays[0], "Down_Start"));
        plays[0].name = "Fly_Start";
        CHECK_FALSE(CoopObjects::CoversOwnReaction(plays[0], "Fall"));
        c.animation = proto::Animation{"Down_Start", 0.0f, 1.0f};
        const auto damage = All<proto::Damage>(Tick(copy, 1100 * kMs, {c}, 2));
        if (boss == "Enemy_MiddleBoss_DarkLink") {
            CHECK(damage.empty());  // each game fights its own mirror: its stun stays there (CoopBossMirror)
        } else {
            REQUIRE(damage.size() == 1);
            CHECK(damage[0].amount == 0);
        }
    }
    // Knock-downs: Gohma's eye hit on the ceiling, Flare Dancer thrown by the hookshot.
    CHECK(CoopObjects::IsStunFor("Enemy_DungeonBoss_Gohma", "Fall_Start"));
    CHECK(CoopObjects::IsStunFor("Enemy_MiddleBoss_FlareDancer", "Fall"));
    // The server's rule (a turn, the stall hold) is the same.
    namespace anim = coop::protocol::anim;
    CHECK_FALSE(anim::IsStun("Enemy_DungeonBoss_Twinrova", "Fall"));
    CHECK(anim::IsStun("Enemy_DungeonBoss_Twinrova", "Down_Lp"));
    CHECK(anim::IsStun("Enemy_DungeonBoss_Gohma", "Fall_Loop"));
}

TEST_CASE("objects: a copy that becomes ours is listed once for the release (issue 150)") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 6, 0.0f, "Enemy_DungeonBoss_Gohma"), Enemy(0x200, 0x22, 2)});
    const proto::ObjectId boss = *sync.IdOf(0x100);
    const proto::ObjectId other = *sync.IdOf(0x200);
    Own(sync, boss, 2, 1);
    Own(sync, other, 1, 1);  // ours from the start: never a copy
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 6, 0.0f, "Enemy_DungeonBoss_Gohma"), Enemy(0x200, 0x22, 2)});
    CHECK(sync.TakeOursNow().empty());
    Own(sync, boss, 1, 2);  // handed to us
    Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 6, 0.0f, "Enemy_DungeonBoss_Gohma"), Enemy(0x200, 0x22, 2)});
    CHECK(sync.TakeOursNow() == std::vector<std::uint64_t>{0x100});
    CHECK(sync.TakeOursNow().empty());
}

// Issue 191: guards. A copy that reacts to our Link goes to us; its patrol never does.
TEST_CASE("objects: guard names and their reactions (issue 191)") {
    CHECK(CoopObjects::IsGuard("Npc_Hylia_Soldier_SecurityGuard"));
    CHECK(CoopObjects::IsGuard("Npc_Hylia_Soldier_004_Child"));
    CHECK(CoopObjects::IsGuard("Npc_Hylia_ImperialSoldier_001_Child"));
    CHECK(CoopObjects::IsGuard("Npc_Gerudo_GEN_SecurityGuard"));
    CHECK(CoopObjects::IsGuard("Npc_Gerudo_FortressGuard"));
    CHECK_FALSE(CoopObjects::IsGuard("Npc_Gerudo_001"));
    CHECK_FALSE(CoopObjects::IsGuard("Npc_Hylia_Fishman_001_Child"));
    CHECK_FALSE(CoopObjects::IsGuard("Enemy_Dekubaba"));
    CHECK(CoopObjects::IsShared("Npc_Hylia_Soldier_SecurityGuard"));
    CHECK(CoopObjects::IsGuardReaction("Notice"));
    CHECK(CoopObjects::IsGuardReaction("NoticeTurn_Quick"));
    CHECK(CoopObjects::IsGuardReaction("Discover"));
    CHECK(CoopObjects::IsGuardReaction("Surprise"));
    CHECK(CoopObjects::IsGuardReaction("Salute"));
    CHECK_FALSE(CoopObjects::IsGuardReaction("Walk"));
    CHECK_FALSE(CoopObjects::IsGuardReaction("Wait"));
    CHECK_FALSE(CoopObjects::IsGuardReaction("Turn"));
}

TEST_CASE("objects: a guard copy that notices our Link is flagged targeting, its patrol is not (issue 191)") {
    constexpr const char* kGuard = "Npc_Hylia_Soldier_SecurityGuard";
    // A guard copy at x owned by player 2, whose game plays `owners`; our
    // game's own AI plays `ours` (seen by the walk) or, with put_back, asks
    // for it once and the Mover puts the owner's back (NoteTakeover).
    auto run = [&](float x, const std::string& ours, const std::string& owners, bool put_back) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Acting(0x100, 0x11, 100, x, owners, kGuard)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 10; t < 1500; t += 66) {
            if (put_back && t <= 100 && 100 < t + 66) {
                sync.NoteTakeover(0x100, t * kMs, ours);
            }
            sync.Receive(OwnerSample(id, 2, t * kMs, x, 100, owners));
            const std::string seen = put_back ? owners : ours;
            for (const auto& p : All<proto::ObjectPresent>(
                     Tick(sync, t * kMs, {Acting(0x100, 0x11, 100, x, seen, kGuard)}))) {
                flags = p.objects[0].flags;
            }
        }
        return flags && (*flags & kTargeting) != 0;
    };
    CHECK(run(5.0f, "Notice", "Walk", false));
    CHECK(run(20.0f, "Discover", "Walk", false));    // a guard sees further than 10 m
    CHECK(run(20.0f, "Discover", "Walk", true));     // put back by the Mover once
    CHECK_FALSE(run(5.0f, "Wait", "Walk", false));   // only the patrol's timing differs
    CHECK_FALSE(run(5.0f, "Wait", "Walk", true));
    CHECK_FALSE(run(30.0f, "Notice", "Walk", false)); // over 25 m
    CHECK_FALSE(run(5.0f, "Notice", "Notice", false)); // the owner's guard does it too
}

TEST_CASE("objects: a guard of ours noticing our Link stays ours, walking near us does not hold it (issue 191)") {
    auto run = [](float x, const std::string& now) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Acting(0x100, 0x11, 100, x, "Walk", "Npc_Hylia_Soldier_SecurityGuard")});
        Own(sync, *sync.IdOf(0x100), 1);
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 66; t <= 1500; t += 66) {
            for (const auto& p : All<proto::ObjectPresent>(Tick(
                     sync, t * kMs, {Acting(0x100, 0x11, 100, x, now, "Npc_Hylia_Soldier_SecurityGuard")}))) {
                flags = p.objects[0].flags;
            }
        }
        return flags && (*flags & kTargeting) != 0;
    };
    CHECK(run(15.0f, "Discover"));
    CHECK_FALSE(run(15.0f, "Wait"));      // another patrol animation: no fight
    CHECK_FALSE(run(30.0f, "Discover"));  // over 25 m: noticing someone else
}

// scrub-owner-change-0152: a beaten Deku Scrub, dug in at home, froze at the door after an owner change: its own Flee's
// speed was left in its controller. Its hand-over must name it for the clear; one on the move must not be stopped.
TEST_CASE("objects: a copy that stood still when it became ours has its leftover speed cleared, a moving one not") {
    const std::string scrub = "Enemy_Scrub_Deku";
    const auto run = [&](float step_m) {
        Sync sync;
        Tick(sync, 0, {Enemy(0x100, 0x11, 2, 0.0f, scrub)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2, 1);
        Tick(sync, 50 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, scrub)});
        Tick(sync, 100 * kMs, {Enemy(0x100, 0x11, 2, step_m, scrub)});
        CHECK(sync.TakeOursStanding().empty());  // a copy still
        Own(sync, id, 1, 2);
        Tick(sync, 150 * kMs, {Enemy(0x100, 0x11, 2, 2 * step_m, scrub)});
        CHECK(sync.TakeOursNow() == std::vector<std::uint64_t>{0x100});
        const auto standing = sync.TakeOursStanding();
        CHECK(sync.TakeOursStanding().empty());  // once
        return standing;
    };
    CHECK(run(0.0f) == std::vector<std::uint64_t>{0x100});  // dug in at home
    CHECK(run(0.2f).empty());                               // 4 m/s: handed over mid-flight, it runs on

    // Its owner's last word was "on the move" and then nothing came (it left, loads or crashed): the copy rests where
    // the samples ran out, its move is not over. Said to stand: cleared.
    const auto silent = [](float speed, bool session_ends) {
        Sync sync;
        const Seen boss = Enemy(0x100, 0x11, 2, 0.0f, "Enemy_DungeonBoss_Dodongo");
        Tick(sync, 0, {boss});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2, 1);
        Tick(sync, 50 * kMs, {boss});
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = id;
        s.epoch = 1;
        s.state.time.server_time_us = 60 * kMs;
        s.state.position = proto::Vec3{0.0f, 0.0f, 0.0f};
        s.state.velocity = proto::Vec3{speed, 0.0f, 0.0f};
        sync.Receive(s);
        Tick(sync, 100 * kMs, {boss});
        Tick(sync, 400 * kMs, {boss});
        if (session_ends) {
            sync.ListStandingCopies();
        } else {
            Own(sync, id, 1, 2);
            Tick(sync, 450 * kMs, {boss});
        }
        return sync.TakeOursStanding();
    };
    for (const bool session_ends : {false, true}) {
        CHECK(silent(6.0f, session_ends).empty());
        CHECK(silent(0.0f, session_ends) == std::vector<std::uint64_t>{0x100});
    }

    // The session ends while it is dug in: no owner change comes, it is our own AI's all the same. Ours was no copy.
    Sync ended;
    const std::vector<Seen> both{Enemy(0x100, 0x11, 2, 0.0f, scrub), Enemy(0x200, 0x22, 2, 0.0f, scrub)};
    Tick(ended, 0, both);
    Own(ended, *ended.IdOf(0x100), 2, 1);
    Own(ended, *ended.IdOf(0x200), 1, 1);
    Tick(ended, 50 * kMs, both);
    CHECK(ended.TakeOursStanding().empty());
    ended.ListStandingCopies();
    CHECK(ended.TakeOursStanding() == std::vector<std::uint64_t>{0x100});

    CHECK(CoopFormDrive::LeftoverSpeed(true, 4.0f));
    CHECK_FALSE(CoopFormDrive::LeftoverSpeed(false, 4.0f));
    CHECK_FALSE(CoopFormDrive::LeftoverSpeed(true, 0.0f));
    CHECK_FALSE(CoopFormDrive::LeftoverSpeed(true, std::nullopt));  // not read: nothing called
}

TEST_CASE("objects: a guard copy that becomes ours is listed for the release and its replay (issue 191)") {
    Sync sync;
    Tick(sync, 0, {Acting(0x100, 0x11, 100, 0.0f, "Walk", "Npc_Hylia_Soldier_SecurityGuard"),
                   Acting(0x200, 0x22, 100, 0.0f, "Walk", "Npc_Gerudo_001")});
    const proto::ObjectId guard = *sync.IdOf(0x100);
    const proto::ObjectId other = *sync.IdOf(0x200);
    Own(sync, guard, 2, 1);
    Own(sync, other, 2, 1);
    Tick(sync, 10 * kMs, {Acting(0x100, 0x11, 100, 0.0f, "Walk", "Npc_Hylia_Soldier_SecurityGuard"),
                          Acting(0x200, 0x22, 100, 0.0f, "Walk", "Npc_Gerudo_001")});
    Own(sync, guard, 1, 2);
    Own(sync, other, 1, 2);
    Tick(sync, 20 * kMs, {Acting(0x100, 0x11, 100, 0.0f, "Walk", "Npc_Hylia_Soldier_SecurityGuard"),
                          Acting(0x200, 0x22, 100, 0.0f, "Walk", "Npc_Gerudo_001")});
    CHECK(sync.TakeOursNow() == std::vector<std::uint64_t>{0x100});
}

// Issue 151 (fishing-2): every fish shared, any player's lure works on it.
namespace {

Seen Fish(std::uint64_t address, std::uint64_t hash, float x) {
    Seen s;
    s.address = address;
    s.name = "Animal_Fish_Bass";
    s.hash = hash;
    s.position = {x, 0.0f, 0.0f};
    return s;
}

// What our games says about one fish (fishing-3): its last FISH_LURE entry,
// and whether any OBJECT_PRESENT flagged it targeting or fighting (never).
struct FishSaid {
    std::optional<proto::FishLureEntry> lure;
    bool flagged = false;
};

void Note(FishSaid& said, const Step& sent) {
    for (const auto& p : All<proto::ObjectPresent>(sent)) {
        for (const auto& o : p.objects) {
            if (o.flags & (proto::object_presence::targeting | proto::object_presence::in_fight)) {
                said.flagged = true;
            }
        }
    }
    for (const auto& f : All<proto::FishLure>(sent)) {
        REQUIRE(f.fish.size() == 1);
        said.lure = f.fish[0];
    }
}

// A fish copy at x, owned by player 2; each 33 ms our game's own frame swims
// it `step` metres towards x = 0 (our lure) from where the Mover put it, each
// 66 ms a walk.
FishSaid Swim(Sync& sync, std::uint64_t from, std::uint64_t to, float x, float step) {
    FishSaid said;
    for (std::uint64_t t = from; t < to; t += 33) {
        sync.NoteDrift(0x100, {x, 0.0f, 0.0f}, {x - step, 0.0f, 0.0f}, t * kMs);
        if ((t - from) % 66 == 0) {
            Note(said, Tick(sync, t * kMs, {Fish(0x100, 0x11, x)}));
        }
    }
    return said;
}

bool Has(const FishSaid& said, std::uint8_t flag) {
    return said.lure && (said.lure->flags & flag) != 0;
}

} // namespace

TEST_CASE("objects: a fish copy that swims at our lure for 1 s is drawn to it (issue 151)") {
    auto run = [](float x, float step, std::uint8_t owner, bool lure, std::uint64_t to = 1500) {
        Sync sync;
        // Our Link on the dock, far from the fish: the lure is what counts.
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 30.0f});
        if (lure) {
            sync.SetLures({proto::Vec3{0.0f, 0.0f, 0.0f}});
        }
        Tick(sync, 0, {Fish(0x100, 0x11, x)});
        Own(sync, *sync.IdOf(0x100), owner);
        const FishSaid said = Swim(sync, 10, to, x, step);
        CHECK_FALSE(said.flagged);  // never a chase or a fight to the server
        return Has(said, proto::fish_lure::drawn);
    };
    CHECK(run(4.0f, 0.02f, 2, true));         // swims at our lure
    CHECK_FALSE(run(4.0f, 0.02f, 2, true, 900));  // under 1 s: not yet
    CHECK(run(0.5f, 0.0f, 2, true));          // holds on it: a bite
    CHECK_FALSE(run(4.0f, -0.02f, 2, true));  // swims away
    CHECK_FALSE(run(8.0f, 0.02f, 2, true));   // over 6 m from it
    CHECK_FALSE(run(4.0f, 0.002f, 2, true));  // the Mover's noise
    CHECK_FALSE(run(4.0f, 0.02f, 2, false));  // no lure of ours cast
}

TEST_CASE("objects: every fish is listed with how near our lure is (issue 151)") {
    auto said = [](float x, bool lure, std::uint8_t owner = 2) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 30.0f});
        if (lure) {
            sync.SetLures({proto::Vec3{0.0f, 0.0f, 0.0f}});
        }
        FishSaid out;
        Note(out, Tick(sync, 1000 * kMs, {Fish(0x100, 0x11, x)}));
        Own(sync, *sync.IdOf(0x100), owner);
        Note(out, Tick(sync, 1066 * kMs, {Fish(0x100, 0x11, x)}));
        return out;
    };
    const FishSaid far = said(3.0f, false);
    REQUIRE(far.lure);  // listed with no lure, so the server knows it is a fish
    CHECK(far.lure->distance_cm == proto::kFishLureNone);
    CHECK(far.lure->flags == 0);
    const FishSaid near = said(3.1f, true);
    REQUIRE(near.lure);
    CHECK(near.lure->distance_cm == 300);  // 310 cm in 25 cm steps
    CHECK(near.lure->flags == 0);          // a copy resting near it
    CHECK(said(7.0f, true).lure->distance_cm == proto::kFishLureNone);  // out of reach
    CHECK(Has(said(0.5f, true, 1), proto::fish_lure::hooked));  // ours, on the lure
    CHECK_FALSE(Has(said(0.5f, true, 2), proto::fish_lure::hooked));  // a copy is never hooked
    // A fish that is not a fish is not listed.
    Sync sync;
    sync.SetLures({proto::Vec3{0.0f, 0.0f, 0.0f}});
    CHECK(All<proto::FishLure>(Tick(sync, 1000 * kMs, {Enemy(0x200, 0x22, 2)})).empty());
}

TEST_CASE("objects: a fish of ours at our lure is hooked or drawn, never a fight (issue 151)") {
    auto run = [](float x, float dx, bool lure) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 30.0f});
        if (lure) {
            sync.SetLures({proto::Vec3{0.0f, 0.0f, 0.0f}});
        }
        Tick(sync, 0, {Fish(0x100, 0x11, x)});
        Own(sync, *sync.IdOf(0x100), 1);
        FishSaid said;
        for (std::uint64_t t = 66; t <= 1500; t += 66) {
            x += dx;
            Note(said, Tick(sync, t * kMs, {Fish(0x100, 0x11, x)}));
        }
        CHECK_FALSE(said.flagged);
        return said;
    };
    CHECK(Has(run(0.3f, 0.0f, true), proto::fish_lure::hooked));   // held at the lure
    CHECK(Has(run(5.5f, -0.05f, true), proto::fish_lure::drawn));  // comes at it, 0.75 m/s
    const FishSaid resting = run(3.0f, 0.0f, true);
    CHECK(resting.lure->flags == 0);
    CHECK(resting.lure->distance_cm == 300);
    CHECK(run(3.0f, 0.05f, true).lure->flags == 0);  // swims off
    CHECK(run(0.3f, 0.0f, false).lure->distance_cm == proto::kFishLureNone);  // no lure of ours
}

TEST_CASE("objects: the fish list goes once when it changes, and once more when empty (issue 151)") {
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 30.0f});
    sync.SetLures({proto::Vec3{0.0f, 0.0f, 0.0f}});
    auto lists = [&](std::uint64_t ms, std::vector<Seen> seen) {
        return All<proto::FishLure>(Tick(sync, ms * kMs, std::move(seen)));
    };
    REQUIRE(lists(1000, {Fish(0x100, 0x11, 3.0f)}).size() == 1);
    Own(sync, *sync.IdOf(0x100), 2);
    CHECK(lists(1066, {Fish(0x100, 0x11, 3.0f)}).empty());   // the same
    CHECK(lists(1132, {Fish(0x100, 0x11, 2.6f)}).empty());   // under 250 ms since
    CHECK(lists(1300, {Fish(0x100, 0x11, 2.6f)}).size() == 1);  // 250 cm now, due
    // Gone from the walk: one empty list, then nothing.
    std::size_t empties = 0;
    for (std::uint64_t t = 1400; t <= 2400; t += 100) {
        for (const auto& f : lists(t, {})) {
            CHECK(f.fish.empty());
            ++empties;
        }
    }
    CHECK(empties == 1);
}

TEST_CASE("objects: a fish its owner landed is gone for everyone (issue 151)") {
    // The owner: the fish leaves the walk in Link's hands.
    auto gone = [](float link_x) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{link_x, 0.0f, 0.0f});
        Tick(sync, 0, {Fish(0x100, 0x11, 1.0f)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 1, 3);
        Tick(sync, 10 * kMs, {Fish(0x100, 0x11, 1.0f)});
        // Gone after kMissedWalks empty walks: the remove may come at any of them.
        std::vector<proto::ObjectRemove> out;
        for (const std::uint64_t t : {100, 200, 300}) {
            for (const auto& r : All<proto::ObjectRemove>(Tick(sync, t * kMs, {}))) {
                out.push_back(r);
            }
        }
        return out;
    };
    const auto landed = gone(0.0f);
    REQUIRE(landed.size() == 1);
    CHECK(landed[0].reason == proto::RemoveReason::dead);
    CHECK(landed[0].epoch == 3);
    CHECK(gone(40.0f).empty());  // unloaded far from our Link: not caught

    // Another game: its copy is deleted at once, with no life to lower.
    Sync other;
    Tick(other, 0, {Fish(0x200, 0x11, 1.0f)}, 2);
    const proto::ObjectId id = *other.IdOf(0x200);
    Own(other, id, 1, 3);
    Tick(other, 10 * kMs, {Fish(0x200, 0x11, 1.0f)}, 2);
    CHECK(other.Removes().empty());
    proto::ObjectRemove r;
    r.player_number = 1;
    r.id = id;
    r.epoch = 3;
    r.reason = proto::RemoveReason::dead;
    other.Receive(r);
    const auto step = Tick(other, 20 * kMs, {Fish(0x200, 0x11, 1.0f)}, 2);
    CHECK(step.writes.empty());
    CHECK(other.Removes() == std::vector<std::uint64_t>{0x200});
}

// gohma-larva: a Gohma egg hatches into a larva, another actor, only in the
// game that runs the egg (its owner); the others hold their egg copy.
namespace {

const char* const kEgg = "Enemy_DungeonBoss_Gohma_Egg";
const char* const kLarva = "Enemy_Gohma_Larva";
const std::string kDeku = "InsideTheDekuTree";

bool Lists(const Step& step, const proto::ObjectId& id) {
    for (const auto& p : All<proto::ObjectPresent>(step)) {
        for (const auto& e : p.objects) {
            if (e.id == id) return true;
        }
    }
    return false;
}

} // namespace

TEST_CASE("objects: an egg that hatches here shares its larva and ends the egg (gohma-larva)") {
    CHECK(CoopObjects::IsHatchingEgg("Enemy_Gohma_Egg"));
    CHECK(CoopObjects::IsHatchingEgg(kEgg));
    CHECK_FALSE(CoopObjects::IsHatchingEgg(kLarva));
    CHECK(CoopObjects::IsHatchling(kLarva));
    CHECK_FALSE(CoopObjects::IsHatchling("Enemy_Dekubaba"));

    Sync a;
    Tick(a, 0, {Enemy(0x100, 0, 1, 0.0f, kEgg)}, 1, kDeku);
    const proto::ObjectId egg = *a.IdOf(0x100);
    CHECK(egg.kind == proto::ObjectKind::placed);
    Own(a, egg, 1, 3);
    Tick(a, 100 * kMs, {Enemy(0x100, 0, 1, 0.0f, kEgg)}, 1, kDeku);

    // The larva comes while the egg is still on the walk: a made enemy.
    const auto born = Tick(a, 200 * kMs, {Enemy(0x200, 0, 1, 1.0f, kLarva)}, 1, kDeku);
    const auto spawns = All<proto::ObjectSpawn>(born);
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].actor == kLarva);
    CHECK(spawns[0].id.kind == proto::ObjectKind::made);
    CHECK(spawns[0].id.maker == 1);
    CHECK(*a.IdOf(0x200) == spawns[0].id);
    CHECK(a.OwnerOf(spawns[0].id) == 1);
    CHECK(All<proto::ObjectRemove>(born).empty());

    // The egg leaves the walk: OBJECT_REMOVE gone with its epoch, once.
    const auto removes = All<proto::ObjectRemove>(Tick(a, 300 * kMs, {Enemy(0x200, 0, 1, 1.0f, kLarva)}, 1, kDeku));
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].id == egg);
    CHECK(removes[0].epoch == 3);
    CHECK(removes[0].reason == proto::RemoveReason::gone);
    CHECK(All<proto::ObjectRemove>(Tick(a, 400 * kMs, {Enemy(0x200, 0, 1, 1.0f, kLarva)}, 1, kDeku)).empty());
    CHECK(a.Hatched() == 1);
}

TEST_CASE("objects: a fight's larvae are listed for the target share-out, apart from the bosses (larvae-targets)") {
    const std::string boss = "Enemy_DungeonBoss_Gohma";
    Sync a;
    const auto all = [&](float larva_x) {
        return std::vector{Enemy(0x100, 0, 24, 0.0f, boss.c_str()), Enemy(0x200, 0, 1, larva_x, kLarva)};
    };
    Tick(a, 0, all(3.0f), 1, kDeku);
    Tick(a, 100 * kMs, all(3.0f), 1, kDeku);
    auto helpers = a.BossHelperReads(100 * kMs);
    REQUIRE(helpers.size() == 1);
    CHECK(helpers[0].key == 0x200);
    CHECK(helpers[0].actor == kLarva);
    for (const auto& r : a.BossWatchReads(100 * kMs)) CHECK(r.actor != kLarva);  // the boss watch sees bosses only
    // No boss of its fight on the walk: a small enemy like any other, left to its own search.
    Sync b;
    Tick(b, 0, {Enemy(0x200, 0, 1, 3.0f, kLarva)}, 1, kDeku);
    Tick(b, 100 * kMs, {Enemy(0x200, 0, 1, 3.0f, kLarva)}, 1, kDeku);
    CHECK(b.BossHelperReads(100 * kMs).empty());
}

// larvae-return (NEXT2-173): player 2 owned Gohma and made her nine larvae, left by a warp, player 1 took them over,
// player 2 came back: the server's replay names player 2 as their maker, player 1 as their owner.
namespace {

std::vector<proto::ObjectSpawn> LarvaeOf2(Sync& b, std::vector<Seen>& room, int n) {
    std::vector<Seen> eggs;
    for (int i = 0; i < n; ++i) eggs.push_back(Enemy(0x100 + i, 0, 1, 10.0f * i, kEgg));
    Tick(b, 0, eggs, 2, kDeku);
    for (const Seen& e : eggs) Own(b, *b.IdOf(e.address), 2, 1);
    Tick(b, 100 * kMs, eggs, 2, kDeku);
    std::vector<Seen> both = eggs;
    for (int i = 0; i < n; ++i) {
        room.push_back(Enemy(0x200 + i, 0, 1, 10.0f * i + 1.0f, kLarva));
        both.push_back(room.back());
    }
    auto spawns = All<proto::ObjectSpawn>(Tick(b, 200 * kMs, both, 2, kDeku));
    Tick(b, 300 * kMs, room, 2, kDeku);
    for (auto& s : spawns) {  // as the server sends them again: from their owner now, settled
        s.player_number = 1;
        s.flags |= proto::object_spawn::settled;
    }
    return spawns;
}

} // namespace

TEST_CASE("objects: the maker of the larvae leaves and comes back: another game's now, all made here (larvae-return)") {
    Sync b;
    std::vector<Seen> room;
    const auto spawns = LarvaeOf2(b, room, 9);
    REQUIRE(spawns.size() == 9);
    CHECK(spawns[0].id.maker == 2);

    // Still here (the same scene listed again): never a second one, and the log says why.
    b.TakeNotes();
    b.Receive(spawns[0]);
    Tick(b, 400 * kMs, room, 2, kDeku);
    CHECK(b.Creates().empty());
    const auto notes = b.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) {
        return n.starts_with("spawn not made: Enemy_Gohma_Larva 2:") && n.ends_with("it is here");
    }));

    Tick(b, 1000 * kMs, {}, 2, "HyruleField");
    Tick(b, 5000 * kMs, {}, 2, kDeku);
    for (const auto& s : spawns) {
        b.Receive(s);
        Own(b, s.id, 1, 1);
    }
    Tick(b, 5100 * kMs, {}, 2, kDeku);
    const auto creates = b.Creates();
    REQUIRE(creates.size() == 9);
    CHECK(creates[0].name == kLarva);
    CHECK(b.OwnerOf(spawns[0].id) == 1);

    // Made and bound: the owner's enemy, nothing said by us; its end there ends it here.
    b.Bind({{creates[0].key, 0x900}});
    const std::vector<Seen> copy = {Enemy(0x900, 0, 1, 1.0f, kLarva)};
    CHECK(All<proto::ObjectSpawn>(Tick(b, 5200 * kMs, copy, 2, kDeku)).empty());
    REQUIRE(b.IdOf(0x900));
    CHECK(*b.IdOf(0x900) == spawns[0].id);
    CHECK(b.DirectorMade(0x900));

    // Ours again (player 1 left), then gone: said once and never made again.
    Own(b, spawns[0].id, 2, 2);
    Tick(b, 5300 * kMs, copy, 2, kDeku);
    std::size_t removes = 0;
    for (int i = 0; i < 4; ++i) removes += All<proto::ObjectRemove>(Tick(b, (5400 + 100 * i) * kMs, {}, 2, kDeku)).size();
    CHECK(removes == 1);
    for (const auto& c : b.Creates()) {
        if (c.key == creates[0].key) CHECK(c.removed);
    }
}

TEST_CASE("objects: a Stalchild its maker comes back to is made here, and a restarted game takes no number twice (larvae-return)") {
    Sync b;  // the game started again: its own count is 0
    Tick(b, 0, {}, 2, "HyruleField");
    proto::ObjectSpawn s;
    s.player_number = 1;
    s.id = {proto::ObjectKind::made, 2, 5};
    s.actor = "Enemy_Stalchild";
    s.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
    b.Receive(s);
    Tick(b, 100 * kMs, {}, 2, "HyruleField");
    REQUIRE(b.Creates().size() == 1);
    b.Bind({{b.Creates()[0].key, 0x900}});
    const Seen copy = Enemy(0x900, 0, 1, 1.0f, "Enemy_Stalchild");
    Tick(b, 200 * kMs, {copy}, 2, "HyruleField");
    const auto ours = All<proto::ObjectSpawn>(
        Tick(b, 10'000 * kMs, {copy, Enemy(0x910, 0, 1, 60.0f, "Enemy_Stalchild")}, 2, "HyruleField"));
    REQUIRE(ours.size() == 1);
    CHECK(ours[0].id.value > 5);
}

TEST_CASE("objects: a game started again numbers its made enemies from its WELCOME's time (fix-made-id-restart-clash-0153)") {
    using Prop = CoopRogueProp::Kind;
    const std::string wolfos = "Enemy_Wolfos";
    const std::string pot(CoopRogueProp::kPot);
    constexpr std::uint64_t kWelcome = 600'000'000;  // 10 minutes into the server's time
    constexpr std::uint64_t kBase = kWelcome >> Sync::kMadeUnitShift;
    // The server still has {made, 2, 1..5} in another scene: nothing of it is replayed here.
    Sync b;
    b.SetMadeBase(kWelcome);
    b.SetRogueRun(true, 0);
    Tick(b, 0, {}, 2);
    const Seen first = Enemy(0x100, ~0ULL, 2, 5.0f, wolfos);
    auto spawns = All<proto::ObjectSpawn>(Tick(b, 5000 * kMs, {first}, 2));
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].id == proto::ObjectId{proto::ObjectKind::made, 2, kBase + 1});
    CHECK(spawns[0].id.value > 5);

    // The kinds with a bit above the number keep it.
    b.ShareProp(0x200, pot, Prop::pot);
    const Seen prop = Enemy(0x200, 0, 1, 30.0f, pot);
    spawns = All<proto::ObjectSpawn>(Tick(b, 5100 * kMs, {first, prop}, 2));
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].id.value == ((kBase + 2) | CoopRogueProp::KindBits(Prop::pot)));
    b.ShareMade(0x300, wolfos, true);
    const Seen elite = Enemy(0x300, ~0ULL, 2, 60.0f, wolfos);
    spawns = All<proto::ObjectSpawn>(Tick(b, 5200 * kMs, {first, prop, elite}, 2));
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].id.value == ((kBase + 3) | Sync::kRogueEliteBit));

    // The same WELCOME each tick, or one of a host started again (its clock too): never back.
    b.SetMadeBase(kWelcome);
    b.SetMadeBase(1'000'000);
    b.ShareMade(0x400, wolfos);
    spawns = All<proto::ObjectSpawn>(
        Tick(b, 5300 * kMs, {first, prop, elite, Enemy(0x400, ~0ULL, 2, 90.0f, wolfos)}, 2));
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].id.value == kBase + 4);

    // No time known: from 1 as before. A server up for years: still a number under 2^32.
    for (const bool years : {false, true}) {
        CAPTURE(years);
        Sync c;
        c.SetMadeBase(years ? ~std::uint64_t{0} : 0);
        Tick(c, 0, {}, 2);
        c.ShareMade(0x100, wolfos);
        spawns = All<proto::ObjectSpawn>(Tick(c, 100 * kMs, {first}, 2));
        REQUIRE(spawns.size() == 1);
        CHECK(spawns[0].id.value == (years ? Sync::kMadeBaseMost + 1 : 1));
    }
}

TEST_CASE("objects: Littles their maker comes back to are no brood of ours when another Floormaster splits (larvae-return)") {
    const std::string little = "Enemy_Floormaster_Little";
    const auto spawn = [&](std::uint8_t from, std::uint8_t maker, std::uint64_t value, float x) {
        proto::ObjectSpawn s;
        s.player_number = from;
        s.id = {proto::ObjectKind::made, maker, value};
        s.actor = little;
        s.state.position = proto::Vec3{x, 0.0f, 0.0f};
        return s;
    };
    for (const std::uint8_t other : {std::uint8_t{1}, std::uint8_t{3}}) {
        CAPTURE(other);
        Sync b;  // player 2, back in: player 1 has the Little player 2's game split off
        Tick(b, 0, {}, 2, "HyruleField");
        const auto back = spawn(1, 2, 5, 1.0f);
        b.Receive(back);
        Own(b, back.id, 1, 1);
        Tick(b, 100 * kMs, {}, 2, "HyruleField");
        REQUIRE(b.Creates().size() == 1);
        b.Bind({{b.Creates()[0].key, 0x900}});
        const Seen copy = Enemy(0x900, ~0ULL, 2, 1.0f, little);
        Tick(b, 200 * kMs, {copy}, 2, "HyruleField");
        REQUIRE(b.IdOf(0x900));

        // Another player's Floormaster splits near it: its Little is made here, the copy stays its owner's.
        b.Receive(spawn(other, other, 9, 6.0f));
        const Step after = Tick(b, 300 * kMs, {copy}, 2, "HyruleField");
        CHECK(All<proto::ObjectRemove>(after).empty());
        CHECK(b.Creates().size() == 2);
        CHECK(b.OwnerOf(back.id) == 1);
    }
}

TEST_CASE("objects: the line drops with our larva still standing: back in, it is the owner's copy, no second one (larvae-return)") {
    Sync b;
    std::vector<Seen> room;
    const auto spawns = LarvaeOf2(b, room, 1);
    REQUIRE(spawns.size() == 1);
    b.Reset();
    b.Reset();  // (every frame without a session)
    Tick(b, 5000 * kMs, room, 2, kDeku);
    b.Receive(spawns[0]);
    Tick(b, 5100 * kMs, room, 2, kDeku);
    CHECK(b.Creates().empty());
    REQUIRE(b.IdOf(0x200));
    CHECK(*b.IdOf(0x200) == spawns[0].id);
    CHECK(b.OwnerOf(spawns[0].id) == 1);
    // larvae-targets: our maker number, player 1's larva: the share-out here takes it as a copy.
    room.push_back(Enemy(0x300, 0, 24, 0.0f, "Enemy_DungeonBoss_Gohma"));
    Tick(b, 5200 * kMs, room, 2, kDeku);
    const auto helpers = b.BossHelperReads(5200 * kMs);
    REQUIRE(helpers.size() == 1);
    CHECK(helpers[0].owner == 1);
    CHECK(helpers[0].copy);
}

TEST_CASE("objects: King Dodongo's babies are listed for the share-out however far he is (larvae-targets-2)") {
    const std::string baby = "Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo";
    Sync a;
    const auto walk = [&](std::optional<bool> sequence, std::optional<bool> own) {
        Seen small = Enemy(0x200, 0, 1, 60.0f, baby.c_str());
        small.attacking = sequence;
        small.own_attack = own;
        return std::vector{Enemy(0x100, 0, 40, 0.0f, "Enemy_DungeonBoss_Dodongo"), small};
    };
    Tick(a, 0, walk(false, false), 1);
    Tick(a, 100 * kMs, walk(false, false), 1);
    REQUIRE(a.BossHelperReads(100 * kMs).size() == 1);
    CHECK(a.BossHelperReads(100 * kMs)[0].actor == baby);
    // Hit: its attack sequence stays on until its next attack is over (boss turns); between two bites it may turn.
    Tick(a, 200 * kMs, walk(true, true), 1);
    CHECK(a.BossHelperReads(200 * kMs)[0].attacking == std::optional(true));
    Tick(a, 300 * kMs, walk(true, false), 1);
    CHECK(a.BossHelperReads(300 * kMs)[0].attacking == std::optional(false));
}

TEST_CASE("objects: a boss's attack of this frame is read beside her boss turn's (fix-twinrova-sisters-aim-guest-0152)") {
    for (const char* name : {"Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Kotake", "Enemy_DungeonBoss_Gohma"}) {
        Sync a;
        const auto walk = [&](std::optional<bool> sequence, std::optional<bool> own) {
            Seen boss = Enemy(0x100, 0, 12, 0.0f, name);
            boss.attacking = sequence;
            boss.own_attack = own;
            return std::vector{boss};
        };
        Tick(a, 0, walk(false, false), 1);
        Tick(a, 100 * kMs, walk(true, true), 1);
        REQUIRE(a.BossWatchReads(100 * kMs).size() == 1);
        CHECK(a.BossWatchReads(100 * kMs)[0].attacking == std::optional(true));
        // Hit by her own beam, the reaction over: her turn runs on, but she may change player before her next beam.
        Tick(a, 200 * kMs, walk(true, false), 1);
        CHECK(a.BossWatchReads(200 * kMs)[0].own_attack == std::optional(false));
        CHECK(a.BossWatchReads(200 * kMs)[0].attacking == std::optional(true));  // (the item rings read this one)
    }
}

TEST_CASE("objects: the aim board keeps our steady clock, whatever the server's clock says (larvae-targets-2)") {
    auto& board = CoopBossAim::TheBoard();
    Sync a;
    a.SetHurt(true);
    // The server started a moment ago: a hit applied now is a hit of now for the aim steer (it asks on NowUs()).
    constexpr std::uint64_t kLarvaAt = 0x7a200;
    Tick(a, 0, {Enemy(kLarvaAt, 0x11, 4, 0.0f, kLarva)}, 1, kDeku);
    const proto::ObjectId id = *a.IdOf(kLarvaAt);
    Own(a, id, 1);
    Tick(a, 100 * kMs, {Enemy(kLarvaAt, 0x11, 4, 0.0f, kLarva)}, 1, kDeku);
    proto::Damage d;
    d.player_number = 2;
    d.id = id;
    d.amount = 1;
    a.Receive(d);
    Tick(a, 200 * kMs, {Enemy(kLarvaAt, 0x11, 4, 0.0f, kLarva)}, 1, kDeku);
    CHECK(board.MoodOf(kLarvaAt, CoopEvery::NowUs()).hitter == std::optional<std::uint8_t>(2));
    // A server clock far ahead of ours: a hit on another player's copy still goes out with the samples.
    board.Own(kLarvaAt, std::uint8_t{2});
    board.Hit(kLarvaAt, 2, 2, {}, CoopEvery::NowUs());
    Tick(a, CoopEvery::NowUs() + 3'600'000 * kMs, {Enemy(kLarvaAt, 0x11, 3, 0.0f, kLarva)}, 1, kDeku);
    CHECK_FALSE(board.Out(kLarvaAt, CoopEvery::NowUs(), nullptr)->hits.empty());
    board.Forget();
}

TEST_CASE("objects: a larva that comes after its egg left still ends the egg (gohma-larva)") {
    Sync a;
    Tick(a, 0, {Enemy(0x100, 0, 1, 0.0f, kEgg)}, 1, kDeku);
    const proto::ObjectId egg = *a.IdOf(0x100);
    Own(a, egg, 1, 2);
    Tick(a, 100 * kMs, {Enemy(0x100, 0, 1, 0.0f, kEgg)}, 1, kDeku);
    Tick(a, 200 * kMs, {}, 1, kDeku);
    const auto left = Tick(a, 300 * kMs, {}, 1, kDeku);
    CHECK(All<proto::ObjectRemove>(left).empty());
    // Still listed, so the server keeps it ours meanwhile.
    CHECK(Lists(Tick(a, 2100 * kMs, {}, 1, kDeku), egg));

    const auto born = Tick(a, 2200 * kMs, {Enemy(0x200, 0, 1, 2.0f, kLarva)}, 1, kDeku);
    const auto removes = All<proto::ObjectRemove>(born);
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].id == egg);
    CHECK(removes[0].epoch == 2);
    REQUIRE(All<proto::ObjectSpawn>(born).size() == 1);
}

TEST_CASE("objects: a larva matched to its sibling egg still ends the egg it came from (gohma-sync, issue 178)") {
    Sync a;
    const auto both = [](float larva_x) {
        std::vector<Seen> seen{Enemy(0x100, 0, 1, 0.0f, kEgg), Enemy(0x101, 0, 1, 2.5f, kEgg)};
        if (larva_x >= 0.0f) seen.push_back(Enemy(0x200, 0, 1, larva_x, kLarva));
        return seen;
    };
    Tick(a, 0, both(-1.0f), 1, kDeku);
    const proto::ObjectId first = *a.IdOf(0x100);
    const proto::ObjectId second = *a.IdOf(0x101);
    Own(a, first, 1, 3);
    Own(a, second, 1, 5);
    Tick(a, 100 * kMs, both(-1.0f), 1, kDeku);
    // The first egg's larva comes out nearer the second egg: matched to it.
    REQUIRE(All<proto::ObjectSpawn>(Tick(a, 200 * kMs, both(1.5f), 1, kDeku)).size() == 1);
    // The first egg leaves: it is the one that hatched, ended at once.
    const std::vector<Seen> after{Enemy(0x101, 0, 1, 2.5f, kEgg), Enemy(0x200, 0, 1, 1.5f, kLarva)};
    std::vector<proto::ObjectRemove> removes;
    for (std::uint64_t t = 300; t <= 500; t += 100) {
        for (const auto& r : All<proto::ObjectRemove>(Tick(a, t * kMs, after, 1, kDeku))) removes.push_back(r);
    }
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].id == first);
    CHECK(removes[0].epoch == 3);
    CHECK(removes[0].reason == proto::RemoveReason::gone);
    // The second egg hatches later: its own larva is shared and it is ended too.
    std::vector<Seen> later = after;
    later.push_back(Enemy(0x201, 0, 1, 3.5f, kLarva));
    REQUIRE(All<proto::ObjectSpawn>(Tick(a, 600 * kMs, later, 1, kDeku)).size() == 1);
    const std::vector<Seen> larvae{Enemy(0x200, 0, 1, 1.5f, kLarva), Enemy(0x201, 0, 1, 3.5f, kLarva)};
    removes.clear();
    for (std::uint64_t t = 700; t <= 900; t += 100) {
        for (const auto& r : All<proto::ObjectRemove>(Tick(a, t * kMs, larvae, 1, kDeku))) removes.push_back(r);
    }
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].id == second);
    CHECK(removes[0].epoch == 5);
}

TEST_CASE("objects: two eggs hatch one after the other, the second leaving first: both end, both larvae shared (gohma-sync review)") {
    Sync a;
    const Seen e1 = Enemy(0x100, 0, 1, 0.0f, kEgg);
    const Seen e2 = Enemy(0x101, 0, 1, 2.5f, kEgg);
    Tick(a, 0, {e1, e2}, 1, kDeku);
    const proto::ObjectId first = *a.IdOf(0x100);
    const proto::ObjectId second = *a.IdOf(0x101);
    Own(a, first, 1, 3);
    Own(a, second, 1, 5);
    Tick(a, 100 * kMs, {e1, e2}, 1, kDeku);
    // E1's larva comes beside E1: matched to it, rightly.
    const Seen l1 = Enemy(0x200, 0, 1, -0.5f, kLarva);
    REQUIRE(All<proto::ObjectSpawn>(Tick(a, 200 * kMs, {e1, e2, l1}, 1, kDeku)).size() == 1);
    // E2 leaves (hatching) while E1 is still listed: ended at once, E1 unmatched.
    std::vector<proto::ObjectRemove> removes;
    std::vector<proto::ObjectSpawn> spawns;
    const auto step = [&](std::uint64_t t, const std::vector<Seen>& seen) {
        const auto out = Tick(a, t * kMs, seen, 1, kDeku);
        for (const auto& r : All<proto::ObjectRemove>(out)) removes.push_back(r);
        for (const auto& sp : All<proto::ObjectSpawn>(out)) spawns.push_back(sp);
    };
    for (std::uint64_t t = 300; t <= 500; t += 100) step(t, {e1, l1});
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].id == second);
    // E1 leaves, then E2's larva comes out where E2 was: it matches E1 (gone
    // alive within 2 s), which ends E1. Both eggs ended once, both larvae shared.
    for (std::uint64_t t = 600; t <= 800; t += 100) step(t, {l1});
    const Seen l2 = Enemy(0x201, 0, 1, 2.0f, kLarva);
    for (std::uint64_t t = 900; t <= 1100; t += 100) step(t, {l1, l2});
    REQUIRE(removes.size() == 2);
    CHECK(removes[1].id == first);
    CHECK(removes[1].epoch == 3);
    CHECK(spawns.size() == 1);  // l2 (l1 was shared at 200 ms)
    CHECK(a.Hatched() == 2);
}

TEST_CASE("objects: no larva, a dead egg, or another game's egg: nothing hatched here (gohma-larva)") {
    // Gone and no larva within 2 s: no remove, and it leaves the list.
    Sync a;
    Tick(a, 0, {Enemy(0x100, 0, 1, 0.0f, kEgg)}, 1, kDeku);
    const proto::ObjectId egg = *a.IdOf(0x100);
    Own(a, egg, 1);
    Tick(a, 100 * kMs, {}, 1, kDeku);
    Tick(a, 200 * kMs, {}, 1, kDeku);
    CHECK_FALSE(Lists(Tick(a, 4500 * kMs, {}, 1, kDeku), egg));
    const auto late = Tick(a, 4600 * kMs, {Enemy(0x200, 0, 1, 0.5f, kLarva)}, 1, kDeku);
    CHECK(All<proto::ObjectRemove>(late).empty());
    CHECK(All<proto::ObjectSpawn>(late).empty());
    CHECK(a.IdOf(0x200)->kind == proto::ObjectKind::placed);

    // A killed egg is no hatch.
    Sync k;
    Tick(k, 0, {Enemy(0x100, 0, 1, 0.0f, kEgg)}, 1, kDeku);
    Own(k, *k.IdOf(0x100), 1);
    Tick(k, 100 * kMs, {Enemy(0x100, 0, 0, 0.0f, kEgg)}, 1, kDeku);
    Tick(k, 200 * kMs, {}, 1, kDeku);
    Tick(k, 300 * kMs, {}, 1, kDeku);
    const auto after = Tick(k, 400 * kMs, {Enemy(0x200, 0, 1, 0.0f, kLarva)}, 1, kDeku);
    CHECK(All<proto::ObjectSpawn>(after).empty());
    CHECK(k.Hatched() == 0);

    // Another game owns the egg: our larva (its AI got loose) is no share.
    Sync b;
    Tick(b, 0, {Enemy(0x100, 0, 1, 0.0f, kEgg)}, 2, kDeku);
    Own(b, *b.IdOf(0x100), 1);
    const auto own = Tick(b, 100 * kMs, {Enemy(0x100, 0, 1, 0.0f, kEgg), Enemy(0x200, 0, 1, 0.5f, kLarva)}, 2, kDeku);
    CHECK(All<proto::ObjectSpawn>(own).empty());
    CHECK(b.Hatched() == 0);
}

TEST_CASE("objects: a copy's egg goes and the owner's larva is made here (gohma-larva)") {
    Sync b;
    Tick(b, 0, {Enemy(0x100, 0, 1, 0.0f, kEgg), Enemy(0x110, 0, 1, 8.0f, "Enemy_Dekubaba")}, 2, kDeku);
    const proto::ObjectId egg = *b.IdOf(0x100);
    const proto::ObjectId baba = *b.IdOf(0x110);
    Own(b, egg, 1, 1);
    Own(b, baba, 1);
    const std::vector<Seen> both = {Enemy(0x100, 0, 1, 0.0f, kEgg), Enemy(0x110, 0, 1, 8.0f, "Enemy_Dekubaba")};

    // An older epoch changes nothing; nor does a plain enemy's remove that is no death
    // or gone (a gone ends it since enemy-left-0116: its own test).
    b.Receive(proto::ObjectRemove{1, egg, 0, proto::RemoveReason::gone, {}});
    b.Receive(proto::ObjectRemove{1, baba, 0, proto::RemoveReason::picked_up, {}});
    Tick(b, 100 * kMs, both, 2, kDeku);
    CHECK(b.Removes().empty());

    b.Receive(proto::ObjectRemove{1, egg, 1, proto::RemoveReason::gone, {}});
    Tick(b, 200 * kMs, both, 2, kDeku);
    CHECK(b.Removes() == std::vector<std::uint64_t>{0x100});

    proto::ObjectSpawn spawn;
    spawn.player_number = 1;
    spawn.id = {proto::ObjectKind::made, 1, 7};
    spawn.actor = kLarva;
    spawn.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
    b.Receive(spawn);
    Tick(b, 300 * kMs, {Enemy(0x110, 0, 1, 8.0f, "Enemy_Dekubaba")}, 2, kDeku);
    const auto creates = b.Creates();
    REQUIRE(creates.size() == 1);
    CHECK(creates[0].name == kLarva);
    CHECK(b.OwnerOf(spawn.id) == 1);

    // The director's larva, seen before it is bound, is not taken for ours.
    Tick(b, 400 * kMs, {Enemy(0x110, 0, 1, 8.0f, "Enemy_Dekubaba"), Enemy(0x300, 0, 1, 1.0f, kLarva)}, 2, kDeku);
    CHECK_FALSE(b.IdOf(0x300));
    b.Bind({{creates[0].key, 0x300}});
    Tick(b, 500 * kMs, {Enemy(0x110, 0, 1, 8.0f, "Enemy_Dekubaba"), Enemy(0x300, 0, 1, 1.0f, kLarva)}, 2, kDeku);
    REQUIRE(b.IdOf(0x300));
    CHECK(*b.IdOf(0x300) == spawn.id);
}
// boss-sync-2 (issue 178): a copy of another game's egg runs its own AI, so
// our game hatches it through its own path (the game's perception sees the
// players' puppets too). Our own larva then is the owner's larva's copy.
namespace {

proto::ObjectSpawn OwnersLarva(float x) {
    proto::ObjectSpawn spawn;
    spawn.player_number = 1;
    spawn.id = {proto::ObjectKind::made, 1, 9};
    spawn.actor = kLarva;
    spawn.state.position = proto::Vec3{x, 0.0f, 0.0f};
    return spawn;
}

} // namespace

TEST_CASE("objects: our game hatches its copy of an egg, the owner's larva takes our own larva (issue 178)") {
    for (const bool egg_left : {true, false}) {
        CAPTURE(egg_left);
        Sync b;
        Tick(b, 0, {Enemy(0x100, 0, 1, 0.0f, kEgg)}, 2, kDeku);
        const proto::ObjectId egg = *b.IdOf(0x100);
        Own(b, egg, 1, 1);
        Tick(b, 100 * kMs, {Enemy(0x100, 0, 1, 0.0f, kEgg)}, 2, kDeku);
        std::vector<Seen> seen;
        if (egg_left) {
            Tick(b, 200 * kMs, {}, 2, kDeku);
            Tick(b, 300 * kMs, {}, 2, kDeku);
            CHECK_FALSE(b.IdOf(0x100));
        } else {
            seen.push_back(Enemy(0x100, 0, 1, 0.0f, kEgg));
        }
        seen.push_back(Enemy(0x300, 0, 1, 1.0f, kLarva));
        // Our own larva: kept, not shared (it is not out of an egg of ours).
        const auto born = Tick(b, 400 * kMs, seen, 2, kDeku);
        CHECK(All<proto::ObjectSpawn>(born).empty());
        REQUIRE(b.IdOf(0x300));
        CHECK(b.IdOf(0x300)->kind == proto::ObjectKind::placed);

        // The owner's larva comes: ours is its copy, nothing is made.
        const proto::ObjectSpawn spawn = OwnersLarva(1.5f);
        b.Receive(spawn);
        Tick(b, 500 * kMs, seen, 2, kDeku);
        CHECK(b.Creates().empty());
        REQUIRE(b.IdOf(0x300));
        CHECK(*b.IdOf(0x300) == spawn.id);
        CHECK(b.OwnerOf(spawn.id) == 1);
        CHECK(b.Removes().empty());
    }
}

TEST_CASE("hv raise: a raised larva does not take our own larva out of a copy egg (issue 178)") {
    Sync b;
    Tick(b, 0, {Enemy(0x100, 0, 1, 0.0f, kEgg)}, 2, kDeku);
    Own(b, *b.IdOf(0x100), 1, 1);
    const std::vector<Seen> seen{Enemy(0x100, 0, 1, 0.0f, kEgg), Enemy(0x300, 0, 1, 1.0f, kLarva)};
    Tick(b, 100 * kMs, {seen[0]}, 2, kDeku);
    Tick(b, 200 * kMs, seen, 2, kDeku);
    proto::ObjectSpawn raise = OwnersLarva(1.5f);
    raise.id.value |= Sync::kRaisedBit;
    b.Receive(raise);
    Tick(b, 300 * kMs, seen, 2, kDeku);
    CHECK(b.Creates().size() == 1);  // the raise is one of its own
    // The egg's own larva still finds ours waiting.
    const proto::ObjectSpawn spawn = OwnersLarva(1.5f);
    b.Receive(spawn);
    Tick(b, 400 * kMs, seen, 2, kDeku);
    REQUIRE(b.IdOf(0x300));
    CHECK(*b.IdOf(0x300) == spawn.id);
    CHECK(b.Creates().size() == 1);
}

TEST_CASE("objects: a larva of ours far from any copy egg is not the owner's (issue 178)") {
    Sync b;
    Tick(b, 0, {Enemy(0x100, 0, 1, 0.0f, kEgg)}, 2, kDeku);
    Own(b, *b.IdOf(0x100), 1, 1);
    const std::vector<Seen> seen{Enemy(0x100, 0, 1, 0.0f, kEgg), Enemy(0x300, 0, 1, 20.0f, kLarva)};
    Tick(b, 100 * kMs, seen, 2, kDeku);
    b.Receive(OwnersLarva(1.0f));
    Tick(b, 200 * kMs, seen, 2, kDeku);
    REQUIRE(b.Creates().size() == 1);  // the director makes the owner's
    CHECK(b.IdOf(0x300)->kind == proto::ObjectKind::placed);
}

TEST_CASE("objects: our own larva out of a copy egg waits only so long for the owner's, then is ended: one larva per game (issue 178)") {
    Sync b;
    Tick(b, 0, {Enemy(0x100, 0, 1, 0.0f, kEgg)}, 2, kDeku);
    Own(b, *b.IdOf(0x100), 1, 1);
    Tick(b, 100 * kMs, {Enemy(0x100, 0, 1, 0.0f, kEgg)}, 2, kDeku);  // the owner is known
    Step sent;
    const auto keep = [&sent](const Step& m) {
        sent.send.insert(sent.send.end(), m.send.begin(), m.send.end());
    };
    for (std::uint64_t t = 200; t <= 300; t += 100) {
        keep(Tick(b, t * kMs, {Enemy(0x100, 0, 1, 0.0f, kEgg), Enemy(0x300, 0, 1, 1.0f, kLarva)}, 2, kDeku));
    }
    REQUIRE(b.IdOf(0x300));
    CHECK(b.IdOf(0x300)->kind == proto::ObjectKind::placed);
    // Still waiting just before the wait runs out: kept.
    const std::uint64_t wait_end = 200 * kMs + Sync::kOwnHatchWaitUs;
    keep(Tick(b, wait_end, {Enemy(0x300, 0, 1, 1.0f, kLarva)}, 2, kDeku));
    CHECK(b.Removes().empty());
    // The wait runs out: ours is ended through the game's removal, never shared.
    const std::uint64_t late = wait_end + kMs;
    keep(Tick(b, late, {Enemy(0x300, 0, 1, 1.0f, kLarva)}, 2, kDeku));
    CHECK(b.Removes() == std::vector<std::uint64_t>{0x300});
    keep(Tick(b, late + 50 * kMs, {}, 2, kDeku));  // it went
    CHECK(All<proto::ObjectSpawn>(sent).empty());  // the owner's game gets no second larva
    // The owner's egg hatches later: its larva is the only one made here.
    b.Receive(OwnersLarva(1.0f));
    Tick(b, late + 100 * kMs, {}, 2, kDeku);
    const auto creates = b.Creates();
    REQUIRE(creates.size() == 1);
    CHECK(creates[0].name == kLarva);
    b.Bind({{creates[0].key, 0x310}});
    Tick(b, late + 200 * kMs, {Enemy(0x310, 0, 1, 1.0f, kLarva)}, 2, kDeku);
    REQUIRE(b.IdOf(0x310));
    CHECK(*b.IdOf(0x310) == OwnersLarva(1.0f).id);
    CHECK(b.Removes().empty());
}

// boss-larva-0116 (issue 178): the eggs Gohma lays in the fight are her
// minions: laid by the game that owns her, made from that one everywhere
// else, so a hatch in the owner's game is a larva on every screen.
namespace {

const char* const kGohma = "Enemy_DungeonBoss_Gohma";

proto::ObjectId OwnedGohma(Sync& s, std::uint8_t self, std::uint64_t address) {
    Tick(s, 0, {Enemy(address, 0x77, 21, 0.0f, kGohma)}, self, kDeku);
    const proto::ObjectId id = *s.IdOf(address);
    Own(s, id, 1);
    Tick(s, 50 * kMs, {Enemy(address, 0x77, 21, 0.0f, kGohma)}, self, kDeku);
    return id;
}

} // namespace

TEST_CASE("objects: Gohma's eggs and King Dodongo's babies are their boss's minions (boss-larva-0116)") {
    CHECK(CoopObjects::MinionMaker(kEgg) == kGohma);
    CHECK(CoopObjects::MinionMaker("Enemy_BabyDodongo") == "Enemy_DungeonBoss_Dodongo");
    CHECK(CoopObjects::MinionMaker("Enemy_Gohma_Egg").empty());  // the scene's own placed eggs
    CHECK(CoopObjects::MinionMaker(kLarva).empty());             // out of an egg (Hatch)
}

TEST_CASE("objects: the egg Gohma's owner lays is shared, hatches into a shared larva and ends once (boss-larva-0116)") {
    for (const bool larva_first : {true, false}) {
        CAPTURE(larva_first);
        Sync a;
        const Seen boss = Enemy(0x50, 0x77, 21, 0.0f, kGohma);
        OwnedGohma(a, 1, 0x50);
        const auto laid = All<proto::ObjectSpawn>(Tick(a, 100 * kMs, {boss, Enemy(0x100, ~0ULL, 1, 3.0f, kEgg)}, 1, kDeku));
        REQUIRE(laid.size() == 1);
        CHECK(laid[0].actor == kEgg);
        CHECK(laid[0].id.kind == proto::ObjectKind::made);
        CHECK(laid[0].id.maker == 1);
        const proto::ObjectId egg = laid[0].id;
        CHECK(a.OwnerOf(egg) == 1);

        Step born;
        std::vector<proto::ObjectRemove> removes;
        if (larva_first) {
            born = Tick(a, 200 * kMs, {boss, Enemy(0x100, ~0ULL, 1, 3.0f, kEgg), Enemy(0x200, ~0ULL, 1, 3.5f, kLarva)},
                        1, kDeku);
            CHECK(All<proto::ObjectRemove>(born).empty());
            CHECK(All<proto::ObjectRemove>(Tick(a, 250 * kMs, {boss, Enemy(0x200, ~0ULL, 1, 3.5f, kLarva)}, 1, kDeku))
                      .empty());  // (missed once)
            removes = All<proto::ObjectRemove>(Tick(a, 300 * kMs, {boss, Enemy(0x200, ~0ULL, 1, 3.5f, kLarva)}, 1, kDeku));
        } else {
            Tick(a, 150 * kMs, {boss}, 1, kDeku);  // (missed once)
            removes = All<proto::ObjectRemove>(Tick(a, 200 * kMs, {boss}, 1, kDeku));
            born = Tick(a, 300 * kMs, {boss, Enemy(0x200, ~0ULL, 1, 3.5f, kLarva)}, 1, kDeku);
            CHECK(All<proto::ObjectRemove>(born).empty());  // its remove went as it left
            CHECK_FALSE(Lists(born, egg));
        }
        // The egg's remove: gone, once.
        REQUIRE(removes.size() == 1);
        CHECK(removes[0].id == egg);
        CHECK(removes[0].reason == proto::RemoveReason::gone);
        // The larva: a made enemy of ours.
        const auto larvae = All<proto::ObjectSpawn>(born);
        REQUIRE(larvae.size() == 1);
        CHECK(larvae[0].actor == kLarva);
        CHECK(larvae[0].id.kind == proto::ObjectKind::made);
        CHECK(larvae[0].id.maker == 1);
        CHECK(a.Hatched() == 1);
        CHECK(All<proto::ObjectRemove>(Tick(a, 400 * kMs, {boss, Enemy(0x200, ~0ULL, 1, 3.5f, kLarva)}, 1, kDeku))
                  .empty());
    }
}

TEST_CASE("objects: Ganon's helpers are listed unready while no Ganon is in our game (fix-ganon-intro-guest-black-0152)") {
    const Seen helper = Enemy(0x101, ~0ULL, 8, 4.0f, "Enemy_Stalfos"), plain = Enemy(0x102, 0x33, 8, 6.0f, "Enemy_Stalfos");
    Sync a;
    Tick(a, 0, {plain}, 1);  // (the first walk of a scene drops the marks before it)
    a.ShareExtra(0x101, "Enemy_Stalfos");
    Tick(a, 100 * kMs, {helper, plain}, 1);
    REQUIRE(a.IdOf(0x101));
    REQUIRE(a.IdOf(0x102));
    REQUIRE(Sync::IsGanonHelper(*a.IdOf(0x101), "Enemy_Stalfos"));
    const auto unready = [&](std::uint64_t at_ms, std::uint64_t address) {
        std::optional<bool> last;
        for (const auto& p : All<proto::ObjectPresent>(Tick(a, at_ms * kMs, {helper, plain}, 1))) {
            for (const auto& o : p.objects) {
                if (o.id == *a.IdOf(address)) last = (o.flags & proto::object_presence::unready) != 0;
            }
        }
        return last;
    };
    a.SetGanonHere(false);
    CHECK(unready(3'000, 0x101) == std::optional<bool>(true));
    CHECK(unready(6'000, 0x102).value_or(false) == false);  // (a Stalfos of the game's own: never)
    a.SetGanonHere(true);
    CHECK(unready(9'000, 0x101) == std::optional<bool>(false));
}

// The game's order (two-game run 12-28): a larva is first seen sitting in item 0 of its egg's holder, in the walk in
// which the game deletes that egg, the egg still listed. So it is shared by its maker slot, never matched by distance.
TEST_CASE("objects: a larva in its extra egg's holder is an extra one, however it is shared (gohma-larvae-end)") {
    constexpr std::uint32_t kLarvaHolder = 0x1234u;
    const Seen boss = Enemy(0x50, 0x77, 21, 0.0f, kGohma);
    // Her egg 1.5 m from the extra one, and each larva nearer the other's egg: the slot decides, not the distance.
    const Seen hers = Enemy(0x100, ~0ULL, 1, 3.0f, kEgg), extra = Enemy(0x101, ~0ULL, 1, 4.5f, kEgg);
    const auto in_slot = [&](std::uint64_t address, float x, std::uint64_t egg) {
        Seen s = Enemy(address, ~0ULL, 1, x, kLarva);
        s.child_slot = CoopObjects::ChildSlotSeen{egg, kLarvaHolder, 0};
        return s;
    };
    const Seen of_hers = in_slot(0x200, 4.4f, 0x100), of_extra = in_slot(0x201, 3.1f, 0x101);

    Sync a;
    OwnedGohma(a, 1, 0x50);
    a.SetMinionsWaiting({0x101});
    REQUIRE(All<proto::ObjectSpawn>(Tick(a, 100 * kMs, {boss, hers, extra}, 1, kDeku)).size() == 1);
    a.SetMinionsWaiting({});
    a.ShareExtra(0x101, kEgg);
    const auto egg = All<proto::ObjectSpawn>(Tick(a, 150 * kMs, {boss, hers, extra}, 1, kDeku));
    REQUIRE(egg.size() == 1);

    // Both eggs hatch in one walk.
    const auto larvae =
        All<proto::ObjectSpawn>(Tick(a, 200 * kMs, {boss, hers, extra, of_hers, of_extra}, 1, kDeku));
    REQUIRE(larvae.size() == 2);
    REQUIRE(a.IdOf(0x200));
    REQUIRE(a.IdOf(0x201));
    CHECK_FALSE(Sync::IsExtra(*a.IdOf(0x200)));
    CHECK(Sync::IsExtra(*a.IdOf(0x201)));
    Tick(a, 250 * kMs, {boss, of_hers, of_extra}, 1, kDeku);  // the eggs are gone
    CHECK(Sync::IsExtra(*a.IdOf(0x201)));

    // Another game holds the extra egg's copy, comes to own it, and it hatches there.
    Sync b;
    OwnedGohma(b, 2, 0x60);
    proto::ObjectSpawn spawn = egg[0];
    spawn.player_number = 1;
    b.Receive(spawn);
    const Seen gohma = Enemy(0x60, 0x77, 21, 0.0f, kGohma);
    Tick(b, 200 * kMs, {gohma}, 2, kDeku);
    const auto copies = b.Creates();
    REQUIRE(copies.size() == 1);
    b.Bind({{copies[0].key, 0x101}});
    Tick(b, 300 * kMs, {gohma, extra}, 2, kDeku);
    REQUIRE(b.IdOf(0x101));
    Own(b, *b.IdOf(0x101), 2, 1);
    Tick(b, 350 * kMs, {gohma, extra}, 2, kDeku);
    REQUIRE(b.OwnerOf(0x101) == 2);
    CHECK(Sync::IsExtra(*b.IdOf(0x101)));
    Tick(b, 400 * kMs, {gohma, extra, of_extra}, 2, kDeku);
    REQUIRE(b.IdOf(0x201));
    CHECK(b.OwnerOf(0x201) == 2);
    CHECK(Sync::IsExtra(*b.IdOf(0x201)));
}

// (the larva here has no holder slot: the distance match, kept for when the slot is not read)
TEST_CASE("objects: the larva out of an extra egg is an extra one, hers is not, in every game (gohma-larvae-end)") {
    for (const bool other_first : {false, true}) {
        CAPTURE(other_first);   // the extra egg's larva comes nearer her egg: matched to that one first
        Sync a;
        const Seen boss = Enemy(0x50, 0x77, 21, 0.0f, kGohma);
        OwnedGohma(a, 1, 0x50);
        const Seen hers = Enemy(0x100, ~0ULL, 1, 3.0f, kEgg), extra = Enemy(0x101, ~0ULL, 1, 5.5f, kEgg);
        a.SetMinionsWaiting({0x101});   // the director has not told of it yet: not shared as one of hers
        REQUIRE(All<proto::ObjectSpawn>(Tick(a, 100 * kMs, {boss, hers, extra}, 1, kDeku)).size() == 1);
        a.SetMinionsWaiting({});
        a.ShareExtra(0x101, kEgg);
        const auto told = All<proto::ObjectSpawn>(Tick(a, 150 * kMs, {boss, hers, extra}, 1, kDeku));
        REQUIRE(told.size() == 1);
        CHECK(Sync::IsExtra(told[0].id));
        CHECK_FALSE(Sync::IsExtra(*a.IdOf(0x100)));

        const Seen l1 = Enemy(0x200, ~0ULL, 1, other_first ? 4.0f : 5.6f, kLarva);
        std::vector<proto::ObjectSpawn> larvae;
        const auto step = [&](std::uint64_t t, const std::vector<Seen>& seen) {
            for (const auto& s : All<proto::ObjectSpawn>(Tick(a, t * kMs, seen, 1, kDeku))) larvae.push_back(s);
        };
        step(200, {boss, hers, extra, l1});
        for (std::uint64_t t = 250; t <= 350; t += 50) step(t, {boss, hers, l1});
        const Seen l2 = Enemy(0x201, ~0ULL, 1, 2.8f, kLarva);
        step(400, {boss, hers, l1, l2});
        REQUIRE(larvae.size() == 2);
        // One extra larva for one extra egg, whichever was matched.
        CHECK(Sync::IsExtra(larvae[0].id) == !other_first);
        CHECK(Sync::IsExtra(larvae[1].id) == other_first);

        // Another game that comes to own it knows it by its id.
        Sync b;
        OwnedGohma(b, 2, 0x60);
        proto::ObjectSpawn spawn = larvae[other_first ? 1 : 0];
        spawn.player_number = 1;
        b.Receive(spawn);
        const Seen gohma = Enemy(0x60, 0x77, 21, 0.0f, kGohma);
        Tick(b, 200 * kMs, {gohma}, 2, kDeku);
        const auto copies = b.Creates();
        REQUIRE(copies.size() == 1);
        b.Bind({{copies[0].key, 0x220}});
        Tick(b, 300 * kMs, {gohma, Enemy(0x220, ~0ULL, 1, 3.0f, kLarva)}, 2, kDeku);
        REQUIRE(b.IdOf(0x220));
        Own(b, *b.IdOf(0x220), 2, 1);
        Tick(b, 400 * kMs, {gohma, Enemy(0x220, ~0ULL, 1, 3.0f, kLarva)}, 2, kDeku);
        CHECK(b.OwnerOf(0x220) == 2);
        CHECK(Sync::IsExtra(*b.IdOf(0x220)));
    }
}

TEST_CASE("objects: a copy Gohma's own egg is not kept, the owner's egg is made here and ends with its hatch (boss-larva-0116)") {
    Sync b;
    const Seen boss = Enemy(0x60, 0x77, 21, 0.0f, kGohma);
    OwnedGohma(b, 2, 0x60);
    // Our copy boss lays one of its own: deleted, never shared (issue 178: an egg on one screen only).
    const Step own = Tick(b, 100 * kMs, {boss, Enemy(0x210, ~0ULL, 1, 3.2f, kEgg)}, 2, kDeku);
    CHECK(All<proto::ObjectSpawn>(own).empty());
    CHECK_FALSE(b.IdOf(0x210));
    CHECK(b.Removes() == std::vector<std::uint64_t>{0x210});

    // The owner's egg comes: made here.
    proto::ObjectSpawn spawn;
    spawn.player_number = 1;
    spawn.id = {proto::ObjectKind::made, 1, 4};
    spawn.actor = kEgg;
    spawn.state.position = proto::Vec3{3.0f, 0.0f, 0.0f};
    b.Receive(spawn);
    Tick(b, 200 * kMs, {boss}, 2, kDeku);
    const auto creates = b.Creates();
    REQUIRE(creates.size() == 1);
    CHECK(creates[0].name == kEgg);
    b.Bind({{creates[0].key, 0x220}});
    Tick(b, 300 * kMs, {boss, Enemy(0x220, ~0ULL, 1, 3.0f, kEgg)}, 2, kDeku);
    REQUIRE(b.IdOf(0x220));
    CHECK(*b.IdOf(0x220) == spawn.id);
    CHECK(b.OwnerOf(spawn.id) == 1);

    // It hatched in the owner's game: the director deletes ours.
    b.Receive(proto::ObjectRemove{1, spawn.id, 0, proto::RemoveReason::gone, {}});
    Tick(b, 400 * kMs, {boss, Enemy(0x220, ~0ULL, 1, 3.0f, kEgg)}, 2, kDeku);
    const auto after = b.Creates();
    REQUIRE(after.size() == 1);
    CHECK(after[0].removed);
}

TEST_CASE("objects: our copy of the owner's egg hatches here: not made again, the owner's larva takes ours (boss-larva-0116)") {
    Sync b;
    const Seen boss = Enemy(0x60, 0x77, 21, 0.0f, kGohma);
    OwnedGohma(b, 2, 0x60);
    proto::ObjectSpawn spawn;
    spawn.player_number = 1;
    spawn.id = {proto::ObjectKind::made, 1, 4};
    spawn.actor = kEgg;
    spawn.state.position = proto::Vec3{3.0f, 0.0f, 0.0f};
    b.Receive(spawn);
    Tick(b, 100 * kMs, {boss}, 2, kDeku);
    const auto creates = b.Creates();
    REQUIRE(creates.size() == 1);
    b.Bind({{creates[0].key, 0x220}});
    Tick(b, 200 * kMs, {boss, Enemy(0x220, ~0ULL, 1, 3.0f, kEgg)}, 2, kDeku);

    // Our game's own AI hatches it: the egg leaves alive, our larva comes.
    Tick(b, 300 * kMs, {boss}, 2, kDeku);
    Tick(b, 400 * kMs, {boss}, 2, kDeku);
    const auto born = Tick(b, 500 * kMs, {boss, Enemy(0x300, ~0ULL, 1, 3.4f, kLarva)}, 2, kDeku);
    CHECK(All<proto::ObjectSpawn>(born).empty());
    REQUIRE(b.IdOf(0x300));
    // The egg is not made again (it would stand as an egg on our screen only).
    const auto copies = b.Creates();
    REQUIRE(copies.size() == 1);
    CHECK(copies[0].name == kEgg);
    CHECK(copies[0].remakes == 0);
    // The owner's larva: ours is its copy, nothing made, nothing deleted.
    const proto::ObjectSpawn larva = OwnersLarva(3.5f);
    b.Receive(larva);
    Tick(b, 600 * kMs, {boss, Enemy(0x300, ~0ULL, 1, 3.4f, kLarva)}, 2, kDeku);
    REQUIRE(b.Creates().size() == 1);  // (still the egg's, nothing new)
    REQUIRE(b.IdOf(0x300));
    CHECK(*b.IdOf(0x300) == larva.id);
    CHECK(b.Removes().empty());
}

TEST_CASE("objects: an egg handed to us with Gohma hatches here: its larva is shared, the layer's egg ends (boss-larva-0116)") {
    // A laid it; Gohma's group then went to B (the server moves a member with its root).
    Sync a;
    const Seen boss_a = Enemy(0x50, 0x77, 21, 0.0f, kGohma);
    OwnedGohma(a, 1, 0x50);
    const auto laid = All<proto::ObjectSpawn>(Tick(a, 100 * kMs, {boss_a, Enemy(0x100, ~0ULL, 1, 3.0f, kEgg)}, 1, kDeku));
    REQUIRE(laid.size() == 1);
    const proto::ObjectSpawn spawn = laid[0];
    Own(a, spawn.id, 2, 1);

    Sync b;
    const Seen boss_b = Enemy(0x60, 0x77, 21, 0.0f, kGohma);
    OwnedGohma(b, 2, 0x60);
    proto::ObjectSpawn got = spawn;
    got.player_number = 1;
    b.Receive(got);
    Tick(b, 100 * kMs, {boss_b}, 2, kDeku);
    const auto creates = b.Creates();
    REQUIRE(creates.size() == 1);
    b.Bind({{creates[0].key, 0x220}});
    Tick(b, 150 * kMs, {boss_b, Enemy(0x220, ~0ULL, 1, 3.0f, kEgg)}, 2, kDeku);
    Own(b, spawn.id, 2, 1);
    Tick(b, 200 * kMs, {boss_b, Enemy(0x220, ~0ULL, 1, 3.0f, kEgg)}, 2, kDeku);

    // B's egg hatches: B shares the larva, and ends the egg as its owner.
    const auto born = Tick(b, 300 * kMs, {boss_b, Enemy(0x220, ~0ULL, 1, 3.0f, kEgg), Enemy(0x300, ~0ULL, 1, 3.4f, kLarva)},
                           2, kDeku);
    const auto larvae = All<proto::ObjectSpawn>(born);
    REQUIRE(larvae.size() == 1);
    CHECK(larvae[0].id.maker == 2);
    Tick(b, 400 * kMs, {boss_b, Enemy(0x300, ~0ULL, 1, 3.4f, kLarva)}, 2, kDeku);
    const auto removes = All<proto::ObjectRemove>(Tick(b, 500 * kMs, {boss_b, Enemy(0x300, ~0ULL, 1, 3.4f, kLarva)}, 2, kDeku));
    REQUIRE(removes.size() == 1);
    CHECK(removes[0].id == spawn.id);
    CHECK(removes[0].epoch == 1);
    CHECK(removes[0].reason == proto::RemoveReason::gone);
    CHECK(b.Creates()[0].remakes == 0);

    // A's own egg (now a copy of B's) goes through the game's removal.
    a.Receive(removes[0]);
    Tick(a, 600 * kMs, {boss_a, Enemy(0x100, ~0ULL, 1, 3.0f, kEgg)}, 1, kDeku);
    CHECK(a.Removes() == std::vector<std::uint64_t>{0x100});
}

TEST_CASE("objects: townspeople near our Link in an event are flagged targeting and wait (issue 200)") {
    constexpr const char* kNpc = "Npc_Kokiri_Mido";
    // A copy at x owned by player 2; our Link at 0 is in an event or not.
    auto run = [&](float x, bool event, const std::string& name, bool ours) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Acting(0x100, 0x11, 100, x, "Wait", name)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, ours ? 1 : 2);
        sync.SetEvent(event);
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 10; t < 700; t += 66) {
            if (!ours) {
                sync.Receive(OwnerSample(id, 2, t * kMs, x, 100, "Wait"));
            }
            for (const auto& p : All<proto::ObjectPresent>(
                     Tick(sync, t * kMs, {Acting(0x100, 0x11, 100, x, "Talk", name)}))) {
                flags = p.objects[0].flags;
            }
        }
        const bool waits = sync.EventPartner(0x100, 700 * kMs);
        CHECK(waits == (flags && (*flags & kTargeting) != 0));
        return flags && (*flags & kTargeting) != 0;
    };
    CHECK(run(5.0f, true, kNpc, false));
    CHECK(run(25.0f, true, kNpc, false));  // further than the 8 m event rule
    CHECK(run(5.0f, true, kNpc, true));    // ours: held (a fight to the server)
    CHECK_FALSE(run(5.0f, false, kNpc, false));             // no event
    CHECK_FALSE(run(35.0f, true, kNpc, false));             // over 30 m
    CHECK_FALSE(run(5.0f, true, "Animal_Cucco", false));    // not a townsperson
}

TEST_CASE("objects: an event's townsperson is let go kEventKeepUs after the event (issue 200)") {
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    const Seen npc = Acting(0x100, 0x11, 100, 5.0f, "Wait", "Npc_Kokiri_Saria");  // (beyond Sync::kTalkClaimM)
    Tick(sync, 0, {npc});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    sync.SetEvent(true);
    Tick(sync, 100 * kMs, {npc});  // applies the OBJECT_OWNER too
    CHECK(sync.OwnerAt(0x100) == 2);
    CHECK(sync.EventPartner(0x100, 100 * kMs));
    CHECK(sync.EventPartners(100 * kMs) == 1);
    CHECK(sync.EventPartnersOurs(100 * kMs) == 0);  // claimed, not handed over yet
    Own(sync, id, 1, 1);                         // the server gives it to us (P1)
    Tick(sync, 120 * kMs, {npc});
    CHECK(sync.OwnerAt(0x100) == 1);
    CHECK(sync.EventPartnersOurs(120 * kMs) == 1);
    sync.SetEvent(false);
    std::optional<std::uint8_t> flags;
    for (std::uint64_t t = 166; t <= 4000; t += 66) {
        for (const auto& p : All<proto::ObjectPresent>(Tick(sync, t * kMs, {npc}))) {
            flags = p.objects[0].flags;
        }
    }
    CHECK_FALSE(sync.EventPartner(0x100, 4000 * kMs));
    CHECK(sync.EventPartners(4000 * kMs) == 0);
    REQUIRE(flags);
    CHECK((*flags & kTargeting) == 0);
    CHECK(sync.OwnerAt(0x999) == 0);
}

TEST_CASE("objects: every actor our event is with is claimed, any kind and any distance (row 97)") {
    // Mr. Shorty's softlock: a Deku Scrub copy owned by P2 (who had left the room)
    // stood further than the 8 m event rule from our Link while our event waited on
    // it; the owner's 'Sleep' was put on it every frame and the event never ended.
    constexpr const char* kScrub = "Enemy_Scrub_Deku";
    struct Case {
        float x = 20.0f;
        bool event = true;
        std::optional<bool> member;            // what the walk read of its performer
        std::optional<std::uint64_t> own_at;   // NoteTakeover at this ms
    };
    auto run = [&](const Case& c) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Seen scrub = Acting(0x100, 0x11, 100, c.x, "Sleep", kScrub);
        Tick(sync, 0, {scrub});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        if (c.own_at && *c.own_at < 10) {
            sync.NoteTakeover(0x100, *c.own_at * kMs, "Appear");  // before the event
        }
        sync.SetEvent(c.event, 10 * kMs);
        scrub.event_member = c.member;
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 10; t < 700; t += 66) {
            sync.Receive(OwnerSample(id, 2, t * kMs, c.x, 100, "Sleep"));
            if (c.own_at && *c.own_at >= 10 && t >= *c.own_at) {
                sync.NoteTakeover(0x100, t * kMs, "Appear");
            }
            for (const auto& p : All<proto::ObjectPresent>(Tick(sync, t * kMs, {scrub}))) {
                flags = p.objects[0].flags;
            }
        }
        const bool claimed = flags && (*flags & kTargeting) != 0;
        CHECK(sync.EventPartner(0x100, 700 * kMs) == claimed);
        return claimed;
    };
    CHECK(run({20.0f, true, true, {}}));                 // bound by our event, beyond 8 m
    CHECK(run({80.0f, true, true, {}}));                 // bound, far across the room
    CHECK_FALSE(run({20.0f, false, true, {}}));          // no event of ours
    CHECK_FALSE(run({20.0f, true, false, {}}));          // the event does not bind it
    CHECK(run({20.0f, true, std::nullopt, 200}));        // performer unknown: its own AI acts in our event
    CHECK_FALSE(run({20.0f, true, std::nullopt, 5}));    // ... but only since the event began
    CHECK_FALSE(run({40.0f, true, std::nullopt, 200}));  // ... and within 30 m
    CHECK_FALSE(run({20.0f, true, false, 200}));         // its performer says it is not in it
    CHECK_FALSE(run({20.0f, true, std::nullopt, {}}));   // an enemy nothing ties to the event

    // The log names them, with why.
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Seen scrub = Acting(0x100, 0x11, 100, 20.0f, "Sleep", kScrub);
    Tick(sync, 0, {scrub});
    Own(sync, *sync.IdOf(0x100), 2);
    sync.SetEvent(true, 10 * kMs);
    scrub.event_member = true;
    Tick(sync, 50 * kMs, {scrub});
    const auto list = sync.EventPartnerList(50 * kMs);
    REQUIRE(list.size() == 1);
    CHECK(list[0].name == kScrub);
    CHECK(list[0].owner == 2);
    CHECK(list[0].why == Sync::PartnerWhy::member);
    CHECK(list[0].metres == doctest::Approx(20.0f));
    // kEventKeepUs after the event it is let go.
    sync.SetEvent(false, 100 * kMs);
    Tick(sync, 100 * kMs, {scrub});
    CHECK(sync.EventPartner(0x100, 100 * kMs + Sync::kEventKeepUs - 60 * kMs));
    CHECK_FALSE(sync.EventPartner(0x100, 100 * kMs + Sync::kEventKeepUs));
}

TEST_CASE("objects: another player's event here keeps its bound actors acting, claims none (G1, issues 251, 200)") {
    // Our game plays another player's event (a live dungeon event, a shared scene joined):
    // the actors it binds here must act for it (or it waits on them: issue 251's softlock),
    // but they stay with their owner (no targeting: two games never pull one NPC to and fro,
    // issue 200), and nothing is guessed in by our Link's nearness or its own AI.
    constexpr const char* kScrub = "Enemy_Scrub_Deku";
    struct Out {
        bool partner = false;
        bool targeting = false;
    };
    auto run = [&](bool ours, std::optional<bool> member, std::optional<std::uint64_t> own_at) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Seen scrub = Acting(0x100, 0x11, 100, 20.0f, "Sleep", kScrub);
        Tick(sync, 0, {scrub});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        sync.SetEvent(true, 10 * kMs, ours);
        scrub.event_member = member;
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 10; t < 700; t += 66) {
            sync.Receive(OwnerSample(id, 2, t * kMs, 20.0f, 100, "Sleep"));
            if (own_at && t >= *own_at) {
                sync.NoteTakeover(0x100, t * kMs, "Appear");
            }
            for (const auto& p : All<proto::ObjectPresent>(Tick(sync, t * kMs, {scrub}))) {
                flags = p.objects[0].flags;
            }
        }
        return Out{sync.EventPartner(0x100, 700 * kMs), flags && (*flags & kTargeting) != 0};
    };
    const Out bound_theirs = run(false, true, {});
    CHECK(bound_theirs.partner);          // acts for the event here: no owner's motion, changes wait
    CHECK_FALSE(bound_theirs.targeting);  // not claimed: stays with its owner
    const Out bound_ours = run(true, true, {});
    CHECK(bound_ours.partner);
    CHECK(bound_ours.targeting);          // our Link's event claims it, as row 97
    const Out guessed_theirs = run(false, std::nullopt, 200);
    CHECK_FALSE(guessed_theirs.partner);  // its own AI in another player's event: not ours to take
    CHECK_FALSE(guessed_theirs.targeting);
    CHECK(run(true, std::nullopt, 200).targeting);  // in our Link's event it is, as before
}

TEST_CASE("objects: a copy the game left out of our event (refused) is never guessed in, a member still is (pause-run-v2 phase 3)") {
    // design-pause-run-v2 appendix D2.2: with "World runs" in force the gate refuses the event's pause of every actor
    // that is in no event (CoopEventRefused), so its own AI acting no longer means the event moves it: without this
    // every acting copy within kEventNpcM would be claimed by each event (handed over to us).
    constexpr const char* kKeese = "Enemy_Keese";
    struct Out {
        bool partner = false;
        bool targeting = false;
    };
    auto run = [&](bool refused, std::optional<bool> member) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Seen bat = Acting(0x100, 0x11, 100, 20.0f, "Fly", kKeese);
        Tick(sync, 0, {bat});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        sync.SetEvent(true, 10 * kMs, true);
        bat.event_member = member;
        bat.refused = refused;
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 10; t < 700; t += 66) {
            sync.Receive(OwnerSample(id, 2, t * kMs, 20.0f, 100, "Fly"));
            if (t >= 200) sync.NoteTakeover(0x100, t * kMs, "Attack");
            for (const auto& p : All<proto::ObjectPresent>(Tick(sync, t * kMs, {bat}))) {
                flags = p.objects[0].flags;
            }
        }
        return Out{sync.EventPartner(0x100, 700 * kMs), flags && (*flags & kTargeting) != 0};
    };
    const Out guessed = run(false, std::nullopt);
    CHECK(guessed.targeting);  // never refused (solo, option off, the emulator): as before, its own AI guesses it in
    const Out refused = run(true, std::nullopt);
    CHECK_FALSE(refused.partner);    // the game left it out: it follows its owner
    CHECK_FALSE(refused.targeting);  // not claimed
    const Out member = run(true, true);
    CHECK(member.partner);  // the member test wins over the refused set (it joined the cast)
    CHECK(member.targeting);
}

TEST_CASE("objects: our event's actor is flagged in_event in its samples (S2, issue 144)") {
    // The owner's side: an actor our Link's event binds (a scrub we talk to) carries
    // object_state::in_event in its samples, so every copy keeps its own logic meanwhile.
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Seen scrub = Acting(0x100, 0x11, 100, 3.0f, "Wait", "Enemy_Scrub_Deku");
    Tick(sync, 0, {scrub});
    Own(sync, *sync.IdOf(0x100), 1);
    Tick(sync, 20 * kMs, {scrub});  // the OBJECT_OWNER applied
    // The samples of [from, from + 600 ms), ticking every 66 ms with a move each time: the last one's bit.
    float x = 3.0f;
    auto bit = [&](std::uint64_t from) {
        std::optional<bool> in_event;
        for (std::uint64_t t = from; t < from + 600; t += 66) {
            x += 0.1f;
            scrub.position[0] = x;  // a move, so samples go out
            for (const auto& s : All<proto::ObjectSample>(Tick(sync, t * kMs, {scrub}))) {
                in_event = s.state.state && (*s.state.state & proto::object_state::in_event) != 0;
            }
        }
        return in_event;
    };
    CHECK(bit(50) == std::optional<bool>(false));  // no event
    sync.SetEvent(true, 700 * kMs, true);
    scrub.event_member = true;
    CHECK(bit(700) == std::optional<bool>(true));  // our Link's event binds it
    sync.SetEvent(true, 1300 * kMs, false);  // another player's event replayed here: not ours to tell
    CHECK(bit(1300 + Sync::kEventKeepUs / kMs) == std::optional<bool>(false));
}

TEST_CASE("objects: a copy its owner's event binds keeps its own logic, unclaimed (S2, issue 144)") {
    // The follower's side: P2 talks to its scrub (its samples say in_event). Our copy is not
    // given P2's motion (EventPartner), and our Link near it with its own AI acting does not
    // claim it away from P2 (no targeting). A townsperson still plays P2's cutscene (issue 200).
    struct Out {
        bool holds = false;
        bool partner = false;
        bool targeting = false;
    };
    auto run = [&](const std::string& name, bool owner_event, std::uint64_t until_ms = 700) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        const Seen copy = Acting(0x100, 0x11, 100, 2.0f, "Hop", name);
        Tick(sync, 0, {copy});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 10; t < until_ms; t += 66) {
            if (t < 700) {
                proto::ObjectSample s = OwnerSample(id, 2, t * kMs, 2.0f, 100, "Talk");
                if (owner_event) {
                    s.state.state = proto::object_state::in_event;
                }
                sync.Receive(s);
            }
            sync.NoteTakeover(0x100, t * kMs, "Hop");  // our copy's own AI wants its own play
            for (const auto& p : All<proto::ObjectPresent>(Tick(sync, t * kMs, {copy}))) {
                flags = p.objects[0].flags;
            }
        }
        const std::uint64_t at = (until_ms - 1) * kMs;
        return Out{sync.OwnerEventHolds(0x100, at), sync.EventPartner(0x100, at),
                   flags && (*flags & kTargeting) != 0};
    };
    const Out scrub = run("Enemy_Scrub_Deku", true);
    CHECK(scrub.holds);
    CHECK(scrub.partner);           // the owner's talk motion is not put on our copy
    CHECK_FALSE(scrub.targeting);   // and it stays the talker's
    CHECK(run("Enemy_Octorok", true).holds);  // any enemy its owner's event binds
    CHECK_FALSE(run("Enemy_Scrub_Deku", false).holds);   // no event of the owner's: as before
    CHECK_FALSE(run("Npc_Kokiri_Saria", true).holds);             // a townsperson follows the owner's cutscene
    CHECK_FALSE(run("Enemy_DungeonBoss_Gohma", true).holds);             // a boss keeps its own rules
    const Out after = run("Enemy_Scrub_Deku", true, 700 + Sync::kEventKeepUs / kMs + 100);
    CHECK_FALSE(after.holds);       // kEventKeepUs after the owner's last in_event sample
    CHECK_FALSE(after.partner);
}

TEST_CASE("objects: a boss or a fish our event binds stays unclaimed (row 97)") {
    // A boss runs its own changes in our event through CoopBossNative::SetEvent and keeps its
    // fight's owner; a fish keeps the lure rules (issue 151). Neither is an event partner, even
    // bound by the event and near, nor through its own AI acting.
    for (const std::string name : {"Enemy_DungeonBoss_Goma", "Enemy_MiddleBoss_Test", "Animal_Fish_Bass"}) {
        CAPTURE(name);
        for (const bool member : {true, false}) {
            Sync sync;
            sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
            Seen actor = Acting(0x100, 0x11, 100, 5.0f, "Wait", name);
            Tick(sync, 0, {actor});
            const proto::ObjectId id = *sync.IdOf(0x100);
            Own(sync, id, 2);
            sync.SetEvent(true, 10 * kMs);
            actor.event_member = member ? std::optional<bool>(true) : std::nullopt;
            std::optional<std::uint8_t> flags;
            for (std::uint64_t t = 10; t < 700; t += 66) {
                sync.Receive(OwnerSample(id, 2, t * kMs, 5.0f, 100, "Wait"));
                sync.NoteTakeover(0x100, t * kMs, "Appear");
                for (const auto& p : All<proto::ObjectPresent>(Tick(sync, t * kMs, {actor}))) {
                    flags = p.objects[0].flags;
                }
            }
            CHECK_FALSE(sync.EventPartner(0x100, 700 * kMs));
            CHECK(sync.EventPartnerList(700 * kMs).empty());
            CHECK(sync.EventPartners(700 * kMs) == 0);
        }
    }
}

TEST_CASE("objects: a boss part our event binds gets neither its owner's animation nor its place meanwhile") {
    // Ganon's Crystal (a part with no brain, so CoopBossNative never names it) plays 'C01_Tail' for our event, which
    // waits for its end; the owner's Crystal stands on that animation and is sent once a second.
    constexpr const char* kCrystal = "Enemy_DungeonBoss_Ganon_Crystal";
    struct Out {
        std::size_t plays = 0;
        std::size_t poses = 0;
        std::size_t notes = 0;
    };
    struct Case {
        const char* name = kCrystal;
        bool event = true;
        std::optional<bool> member = true;
        bool refused = false;
        std::uint8_t owner = 2;
    };
    // What the copy is given over 3 s of the owner's still samples, then over 1 s after the event.
    auto run = [&](const Case& c) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Seen part = Acting(0x100, 0x11, std::nullopt, 5.0f, "Wait", c.name);
        Tick(sync, 0, {part});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, c.owner);
        Tick(sync, 5 * kMs, {part});
        sync.TakeNotes();
        auto span = [&](std::uint64_t from, std::uint64_t to) {
            Out out;
            for (std::uint64_t t = from; t < to; t += 50) {
                if ((t - from) % 1000 == 0) {
                    proto::ObjectSample s = OwnerSample(id, 2, t * kMs, 6.0f, 100, "C01_Tail");
                    s.state.slots = std::vector<proto::SlotAnimation>{{1, proto::Animation{"Eye", 0.0f, 1.0f}}};
                    sync.Receive(s);
                }
                Tick(sync, t * kMs, {part});
                std::vector<CoopObjects::PlayWish> plays;
                sync.Plays(t * kMs, plays);
                std::vector<CoopObjects::PoseWrite> poses;
                sync.Poses(t * kMs, poses);
                out.plays += plays.size();
                out.poses += poses.size();
                for (const std::string& n : sync.TakeNotes()) {
                    out.notes += n.find("our event binds it") != std::string::npos ? 1 : 0;
                }
            }
            return out;
        };
        sync.SetEvent(c.event, 10 * kMs);
        if (c.event) {
            part.event_member = c.member;
            part.refused = c.refused;
        }
        const Out during = span(10, 3010);
        CHECK_FALSE(sync.EventPartner(0x100, 3000 * kMs));  // never claimed
        sync.SetEvent(false, 3010 * kMs);
        part.event_member.reset();
        part.refused = false;
        return std::pair{during, span(3010, 4010)};
    };
    const auto [plain, plain_after] = run({.event = false});
    CHECK(plain.plays > 0);
    CHECK(plain.poses > 0);
    CHECK(plain.notes == 0);

    for (const bool refused : {false, true}) {  // (refused before it joined: the member test wins)
        CAPTURE(refused);
        const auto [bound, after] = run({.refused = refused});
        CHECK(bound.plays == 0);
        CHECK(bound.poses == 0);
        CHECK(bound.notes == 1);  // said once an event
        CHECK(after.plays == plain_after.plays);  // the event over: its owner's again
        CHECK(after.poses == plain_after.poses);
    }
    for (const std::optional<bool> member : {std::optional<bool>(false), std::optional<bool>()}) {
        const auto [left, after] = run({.member = member});  // not in our event (Ganon's Attention has no member at all)
        CHECK(left.plays == plain.plays);
        CHECK(left.poses == plain.poses);
        CHECK(left.notes == 0);
    }
    CHECK(run({.owner = 1}).first.notes == 0);  // our own: nothing to hold back
}

TEST_CASE("objects: a boss's minion is made by the game that owns the boss, the others make that one (native boss sync)") {
    const std::string dodongo = "Enemy_DungeonBoss_Dodongo";
    const std::string baby = "Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo";
    CHECK(CoopObjects::MinionMaker(baby) == dodongo);
    CHECK(CoopObjects::MinionMaker("Enemy_Shabom_BigOctoChild") == "Enemy_MiddleBoss_BigOcto");
    CHECK(CoopObjects::MinionMaker("Enemy_DungeonBoss_Dodongo_Attention").empty());  // made by each game's boss
    CHECK(CoopObjects::MinionMaker("Enemy_Stalchild").empty());

    // A owns King Dodongo: its baby is shared as a made id.
    Sync a;
    Seen boss_a = Enemy(0x100, 0x77, 40, 0.0f, dodongo);
    Tick(a, 0, {boss_a}, 1);
    const proto::ObjectId boss_id = *a.IdOf(0x100);
    Own(a, boss_id, 1);
    Tick(a, 50 * kMs, {boss_a}, 1);  // (the owner is known long before a baby comes)
    const Step made = Tick(a, 100 * kMs, {boss_a, Enemy(0x110, ~0ULL, 4, 5.0f, baby)}, 1);
    const auto spawns = All<proto::ObjectSpawn>(made);
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].id.kind == proto::ObjectKind::made);
    CHECK(spawns[0].id.maker == 1);
    CHECK(spawns[0].actor == baby);
    CHECK(a.Removes().empty());

    // B's copy of the boss (owned by A) makes its own baby too: deleted, not shared.
    Sync b;
    Seen boss_b = Enemy(0x200, 0x77, 40, 0.0f, dodongo);
    Tick(b, 0, {boss_b}, 2);
    Own(b, boss_id, 1);
    Tick(b, 50 * kMs, {boss_b}, 2);
    const Step own = Tick(b, 100 * kMs, {boss_b, Enemy(0x210, ~0ULL, 4, 5.2f, baby)}, 2);
    CHECK(All<proto::ObjectSpawn>(own).empty());
    CHECK_FALSE(b.IdOf(0x210));
    CHECK(b.Removes() == std::vector<std::uint64_t>{0x210});
    // A's spawn reaches B: B makes A's baby.
    b.Receive(spawns[0]);
    Tick(b, 150 * kMs, {boss_b}, 2);
    const auto creates = b.Creates();
    REQUIRE(creates.size() == 1);
    CHECK(creates[0].name == baby);
    CHECK(b.OwnerOf(spawns[0].id) == 1);

    // No owner known for the boss: as before (matched by order, a placed id).
    Sync c;
    const Step lone = Tick(c, 100 * kMs, {Enemy(0x310, ~0ULL, 4, 5.0f, baby)}, 1);
    CHECK(All<proto::ObjectSpawn>(lone).empty());
    REQUIRE(c.IdOf(0x310));
    CHECK(c.IdOf(0x310)->kind == proto::ObjectKind::placed);
}

// deku-visuals-b (0.10.1 playtest: the lid did not move for the other player).
TEST_CASE("objects: a chest opened elsewhere opens its lid here, then shows its open idle") {
    CHECK(CoopObjects::ChestOpening("Obj_TBox_A_01") == "FrontOpenSmall");
    CHECK(CoopObjects::ChestOpening("Obj_TBox_A_02") == "FrontOpen");
    CHECK(CoopObjects::ChestOpening("Obj_TBox_A_03_NoBake") == "FrontOpen");
    CHECK(CoopObjects::ChestOpening("Obj_TBox_A_04") == "FrontOpenSmall");
    CHECK(CoopObjects::ChestOpening("Obj_TBox_A_06") == "FrontOpenSmall");
    CHECK(CoopObjects::ChestOpening("Obj_TBox_GlassTruth_A_01") == "FrontOpenSmall");
    CHECK(CoopObjects::ChestOpening("Obj_HrlCity_Shop_TBox_A_01").empty());
    CHECK(CoopObjects::PlaysOver("CloseWait", "Close"));
    CHECK(CoopObjects::PlaysOver("FrontOpen", "FrontOpen|Close"));
    CHECK(CoopObjects::PlaysOver("CloseWait", "FrontOpen|Close"));
    CHECK_FALSE(CoopObjects::PlaysOver("Rattle", "FrontOpen|Close"));
    CHECK(CoopObjects::PlaysOver("Rattle", ""));

    Sync sync;
    Seen chest = Chest(0x500);
    chest.name = "Obj_TBox_A_02";
    chest.animation = proto::Animation{"CloseWait", 0.0f, 1.0f};
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    sync.Take(chest.hash);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    std::vector<PlayWish> plays;
    sync.Plays(30 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "FrontOpen");
    CHECK(plays[0].only_over == "Close");
    CHECK(plays[0].frame == 0.0f);
    // The lid opens; still the opening while it runs.
    chest.animation->name = "FrontOpen";
    Tick(sync, 100 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    Tick(sync, 1000 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    plays.clear();
    sync.Plays(1000 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "FrontOpen");
    // After kChestLidUs: the open idle, over the finished opening (or the closed idle).
    Tick(sync, 1700 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    plays.clear();
    sync.Plays(1700 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "OpenWait");
    CHECK(plays[0].only_over == "FrontOpen|Close");
    // Still the opening's last frame for a walk: not "opened twice", not removed.
    Tick(sync, 1800 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    chest.animation->name = "OpenWait";
    Tick(sync, 1900 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    plays.clear();
    sync.Plays(1900 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].only_over == "Close");
    Tick(sync, 9000 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
    CHECK(sync.ChestsOpenedTwice() == 0);
    bool lid = false, shows = false;
    for (const auto& n : sync.TakeNotes()) {
        lid |= n.find("the lid opens here ('FrontOpen')") != std::string::npos;
        shows |= n.find("shows open here") != std::string::npos;
    }
    CHECK(lid);
    CHECK(shows);
}

TEST_CASE("objects: a chest whose opening never takes gets the open idle after a second") {
    Sync sync;
    Seen chest = Chest(0x500);
    chest.animation = proto::Animation{"CloseWait", 0.0f, 1.0f};
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    sync.Take(chest.hash);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    Tick(sync, 900 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    std::vector<PlayWish> plays;
    sync.Plays(900 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "FrontOpenSmall");
    Tick(sync, 1100 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    plays.clear();
    sync.Plays(1100 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "OpenWait");
    CHECK(plays[0].only_over == "Close");
    chest.animation->name = "OpenWait";
    Tick(sync, 1200 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    Tick(sync, 5000 * kMs, {chest, Enemy(0x100, 0x11, 2)});
    CHECK(sync.Removes().empty());
}

// Issue 177: what one game's player ends, the other's ends by its own end, not by a delete.
TEST_CASE("objects: an obstacle taken in sight is asked for its own end, and never deleted while it ends") {
    using CoopObstacleEnd::End;
    const struct {
        const char* name;
        End end;
        bool life;
    } kinds[] = {{"Obj_InsideTheDekuTree_SpiderWeb_A_02", End::burn, true},
                 {"Obj_DodongoCave_CrackWall_A_01", End::burst, true},
                 {"WallCrack", End::burst, true},
                 {"Obj_BrokenRock_A_01", End::burst, true},
                 {"Obj_RedIce_A_01", End::melt, false},
                 {"Obj_InsideTheDekuTree_FallingFloor_A_01", End::fall, false}};
    for (const auto& k : kinds) {
        CAPTURE(k.name);
        Sync sync;
        Seen thing;
        thing.address = 0x700;
        thing.name = k.name;
        thing.hash = 0xe9f286aa47fef9b1;
        thing.position = {5.0f, 2.0f, 1.0f};
        if (k.life) thing.life = proto::ObjectLife{6, 6};
        sync.SetPlayer(proto::Vec3{5.5f, 2.0f, 1.0f});  // both players stand at it
        sync.SetInSight([](const proto::Vec3&) { return true; });
        Tick(sync, 0, {thing});
        CHECK(sync.EndAsks(0).empty());
        sync.Take(thing.hash);
        auto step = Tick(sync, 10 * kMs, {thing});
        const auto asks = sync.EndAsks(10 * kMs);
        REQUIRE(asks.size() == 1);
        CHECK(asks[0].address == 0x700);
        CHECK(asks[0].end == k.end);
        CHECK(asks[0].at == thing.position);
        CHECK(step.writes.size() == (k.end == End::burst ? 1u : 0u));  // life 0 too
        CHECK(sync.Endings() == std::set<std::uint64_t>{0x700});
        // It dies: its life reads 0, a web shows its Burn. The delete that cut this short stays away.
        if (k.life && k.end == End::burst) thing.life = proto::ObjectLife{0, 6};
        if (k.end == End::burn) thing.animation = proto::Animation{"Burn", 0.0f, 1.0f};
        for (const std::uint64_t t : {200, 900, 1600, 3000}) {
            Tick(sync, t * kMs, {thing});
            CHECK(sync.Removes().empty());
        }
        CHECK(sync.EndAsks(3000 * kMs).empty());
        Tick(sync, 3100 * kMs, {});
        CHECK(sync.Endings().empty());
        bool native = false;
        for (const auto& n : sync.TakeNotes()) native |= n.starts_with("obstacle ended natively: ");
        CHECK(native);
    }
}

TEST_CASE("objects: an obstacle taken out of sight or loaded later is deleted, with no end asked") {
    for (const bool later : {false, true}) {
        CAPTURE(later);
        Sync sync;
        Seen ice;
        ice.address = 0x700;
        ice.name = "Obj_RedIce_A_01";
        ice.hash = 0x1234;
        ice.position = {90.0f, 0.0f, 0.0f};
        sync.SetInSight([later](const proto::Vec3&) { return later; });
        const std::vector<Seen> none, there{ice};
        Tick(sync, 0, later ? none : there);
        sync.Take(ice.hash);
        for (const std::uint64_t t : {10, 20, 30, 40}) Tick(sync, t * kMs, later ? none : there);
        Tick(sync, 50 * kMs, there);
        CHECK(sync.Removes() == std::vector<std::uint64_t>{0x700});
        CHECK(sync.EndAsks(50 * kMs).empty());
        CHECK(sync.Endings().empty());
        bool late = false;
        for (const auto& n : sync.TakeNotes()) late |= n.starts_with("obstacle removed (late): ");
        CHECK(late);
    }
}

TEST_CASE("objects: an obstacle that refuses its own end is still deleted (never a softlock)") {
    Sync sync;
    Seen wall;
    wall.address = 0x700;
    wall.name = "Obj_DodongoCave_CrackWall_A_01";
    wall.hash = 0x1234;
    wall.position = {5.0f, 2.0f, 1.0f};
    wall.life = proto::ObjectLife{6, 6};
    Tick(sync, 0, {wall});
    sync.Take(wall.hash);
    for (std::uint64_t t = 10; t < 6000; t += 100) {
        Tick(sync, t * kMs, {wall});
        CHECK(sync.Removes().empty());
    }
    for (std::uint64_t t = 6100; t < 7900; t += 100) Tick(sync, t * kMs, {wall});  // life 0 once more, then
    CHECK(sync.Removes() == std::vector<std::uint64_t>{0x700});
    CHECK(sync.Endings().empty());
}

TEST_CASE("objects: red ice has the time to melt, and one that does not melt is still deleted") {
    Sync sync;
    Seen ice;
    ice.address = 0x700;
    ice.name = "Obj_RedIce_A_09";
    ice.hash = 0x1234;
    ice.position = {5.0f, 2.0f, 1.0f};
    Tick(sync, 0, {ice});
    sync.Take(ice.hash);
    for (std::uint64_t t = 10; t < 12000; t += 100) {  // its melt: up to 8 s
        Tick(sync, t * kMs, {ice});
        CHECK(sync.Removes().empty());
    }
    Tick(sync, 12100 * kMs, {ice});
    CHECK(sync.Removes() == std::vector<std::uint64_t>{0x700});
    bool said = false, native = false;
    for (const auto& n : sync.TakeNotes()) {
        said |= n == "Obj_RedIce_A_09: did not melt by itself here, removed as before";
        native |= n.starts_with("obstacle ended natively: ");
    }
    CHECK(said);
    CHECK_FALSE(native);
}

TEST_CASE("objects: the Forest Temple's ice plays its Melt, then is asked to die") {
    Sync sync;
    Seen ice;
    ice.address = 0x700;
    ice.name = "Obj_Ice_A_01";
    ice.hash = 0x1234;
    ice.position = {5.0f, 2.0f, 1.0f};
    Tick(sync, 0, {ice});
    sync.Take(ice.hash);
    Tick(sync, 10 * kMs, {ice});
    std::vector<PlayWish> plays;
    sync.Plays(20 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Melt");
    CHECK(sync.EndAsks(20 * kMs).empty());
    ice.animation = proto::Animation{"Melt", 0.0f, 1.0f};
    Tick(sync, 100 * kMs, {ice});
    plays.clear();
    sync.Plays(100 * kMs, plays);
    CHECK(plays.empty());
    CHECK(sync.EndAsks(1100 * kMs).size() == 1);
}

TEST_CASE("objects: a web burnt elsewhere burns here before it goes") {
    CHECK(CoopObjects::IsWeb("Obj_InsideTheDekuTree_SpiderWeb_A_01"));
    CHECK(CoopObjects::IsWeb("Obj_InsideTheDekuTree_InteractiveSpiderWebParts_A_02"));
    CHECK_FALSE(CoopObjects::IsWeb("Obj_TBox_A_01"));
    Sync sync;
    Seen web;
    web.address = 0x800;
    web.name = "Obj_InsideTheDekuTree_SpiderWeb_A_01";
    web.hash = 0x6b1c0e44a1f0d2c3;
    web.position = {30.0f, 0.0f, 30.0f};
    web.life = proto::ObjectLife{1, 1};
    web.animation = proto::Animation{"Wait", 0.0f, 1.0f};
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    sync.Take(web.hash);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {web, Enemy(0x100, 0x11, 2)});
    std::vector<PlayWish> plays;
    sync.Plays(30 * kMs, plays);
    CHECK(plays.empty());  // its own AI plays its Burn, once it burns
    REQUIRE(sync.EndAsks(30 * kMs).size() == 1);
    CHECK(sync.EndAsks(30 * kMs)[0].end == CoopObstacleEnd::End::burn);
    // No life 0 and no remove while it burns.
    web.animation->name = "Burn";
    auto step = Tick(sync, 100 * kMs, {web, Enemy(0x100, 0x11, 2)});
    CHECK(step.writes.empty());
    CHECK(sync.Removes().empty());
    CHECK(sync.EndAsks(100 * kMs).empty());  // it burns: asked no more
    step = Tick(sync, 2000 * kMs, {web, Enemy(0x100, 0x11, 2)});
    CHECK(step.writes.empty());
    // Burnt and still there after all its time: its own break (life 0) as before.
    step = Tick(sync, 6100 * kMs, {web, Enemy(0x100, 0x11, 2)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].address == 0x800);
    CHECK(step.writes[0].life == 0);
    bool said = false;
    for (const auto& n : sync.TakeNotes()) said |= n.find("burns here") != std::string::npos;
    CHECK(said);
}

TEST_CASE("objects: a web whose burn never takes is broken as before") {
    Sync sync;
    Seen web;
    web.address = 0x800;
    web.name = "Obj_InsideTheDekuTree_SpiderWeb_A_02";
    web.hash = 0x6b1c0e44a1f0d2c4;
    web.position = {30.0f, 0.0f, 30.0f};
    web.life = proto::ObjectLife{1, 1};
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    sync.Take(web.hash);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {web, Enemy(0x100, 0x11, 2)});
    CHECK(Tick(sync, 500 * kMs, {web, Enemy(0x100, 0x11, 2)}).writes.empty());
    const auto step = Tick(sync, 1100 * kMs, {web, Enemy(0x100, 0x11, 2)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 0);
    std::vector<PlayWish> plays;
    sync.Plays(1100 * kMs, plays);
    CHECK(plays.empty());
}

TEST_CASE("objects: a copy dead here whose owner still lives after the resends and a refused claim is counted once") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 0)});
    Tick(sync, 130 * kMs, {Enemy(0x100, 0x11, 0)});
    // fix-lost-kill-split-0143: after the resends the death is claimed (3400); counted only when the owner still
    // shows life kClaimWaitUs after it (the server refused), and once.
    for (const std::uint64_t t : {1200, 2300, 3400, 4500, 5600, 6700}) {
        sync.Receive(OwnerSample(id, 2, t * kMs, 0.0f, 2, "Wait"));
        CHECK(Tick(sync, t * kMs, {Enemy(0x100, 0x11, 0)}).writes.empty());
        if (t == 4500) CHECK(sync.SplitKills() == 0);
    }
    CHECK(sync.SplitKills() == 1);
}

TEST_CASE("objects: a boss heal goes only through the game's Life step, as a negative sum") {
    using CoopObjects::LifeAsk;
    using CoopObjects::LifeRoute;
    using CoopObjects::RouteLife;
    LifeAsk a;
    a.native = true;
    a.heal = true;
    a.life = 21;
    a.old = 1;
    a.step_seen = true;
    a.has_component = true;
    auto r = RouteLife(a);
    CHECK(r.route == LifeRoute::step);
    CHECK(r.amount == -20);
    a.stale = -20;  // the earlier raise was never taken: taken back, the whole raise again
    r = RouteLife(a);
    CHECK(r.route == LifeRoute::step);
    CHECK(r.amount == -20);
    a.old = 21;  // already there: nothing
    CHECK(RouteLife(a).route == LifeRoute::lost);
    a.old = 1;
    a.step_seen = false;  // no Life step hook: never a write
    CHECK(RouteLife(a).route == LifeRoute::lost);
}

TEST_CASE("objects: a boss copy held at 1 that becomes ours takes its old owner's life") {
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 21, 50.0f, kBoss)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    // Held at 1 here (HeldLifeStep) while the owner's boss is at 21. Our hits that took it there were SENT
    // (the second Tick, kDamageSumUs later) and the owner's game refused them: its life 21 is the life to take.
    // (Still unsent at the hand-over, they would come off the old owner's life instead: H3.)
    Tick(sync, 100 * kMs, {Enemy(0x100, 0x11, 1, 50.0f, kBoss)});
    const auto sent = Tick(sync, 200 * kMs, {Enemy(0x100, 0x11, 1, 50.0f, kBoss)});
    const auto hits = All<proto::Damage>(sent);
    REQUIRE(hits.size() == 1);
    CHECK(hits[0].amount == 20);
    proto::HandoverState h;
    h.player_number = 2;
    h.id = id;
    h.epoch = 1;
    h.state.life = proto::ObjectLife{21, 21};
    sync.Receive(h);
    Own(sync, id, 1, 1);
    const auto step = Tick(sync, 300 * kMs, {Enemy(0x100, 0x11, 1, 50.0f, kBoss)});
    const auto raise = std::find_if(step.writes.begin(), step.writes.end(),
                                    [](const CoopObjects::LifeWrite& w) { return w.heal; });
    REQUIRE(raise != step.writes.end());
    CHECK(raise->address == 0x100);
    CHECK(raise->life == 21);
    CHECK(raise->hurt == 0);
    CHECK_FALSE(raise->direct);
}

TEST_CASE("objects: at the session's end a boss copy held at 1 takes its owner's last life (row 127)") {
    // Navi's report: the host's game crashed, the server dropped, and the guests' Gohma copies, held at 1 for their
    // owner, died of the next hit. Before the Reset each live copy takes its owner's last life (no network data).
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 21, 50.0f, kBoss)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    // Our hits on the copy went to the owner; HeldLifeStep held it at 1 here. The owner's boss is at 12.
    Tick(sync, 50 * kMs, {Enemy(0x100, 0x11, 1, 50.0f, kBoss)});
    Tick(sync, 200 * kMs, {Enemy(0x100, 0x11, 1, 50.0f, kBoss)});  // (sent: none left unsent for H3)
    proto::ObjectSample s;
    s.player_number = 2;
    s.id = id;
    s.state.life = proto::ObjectLife{12, 21};
    sync.Receive(s);
    Tick(sync, 250 * kMs, {Enemy(0x100, 0x11, 1, 50.0f, kBoss)});
    std::vector<CoopObjects::LifeWrite> keep;
    sync.KeepBossLives(1, keep);
    REQUIRE(keep.size() == 1);
    CHECK(keep[0].address == 0x100);
    CHECK(keep[0].heal);
    CHECK(keep[0].life == 12);
    CHECK_FALSE(keep[0].direct);
}

TEST_CASE("objects: at the session's end nothing is given to our own boss, a dead one, a plain enemy or an unheard one") {
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    std::vector<CoopObjects::LifeWrite> keep;
    {  // ours: our game judged it all along
        Sync sync;
        Tick(sync, 0, {Enemy(0x100, 0x11, 5, 50.0f, kBoss)});
        Own(sync, *sync.IdOf(0x100), 1);
        sync.KeepBossLives(1, keep);
        CHECK(keep.empty());
    }
    {  // the owner said it died (life 0): it dies here too
        Sync sync;
        Tick(sync, 0, {Enemy(0x100, 0x11, 1, 50.0f, kBoss)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = id;
        s.state.life = proto::ObjectLife{0, 21};
        sync.Receive(s);
        Tick(sync, 50 * kMs, {Enemy(0x100, 0x11, 1, 50.0f, kBoss)});
        sync.KeepBossLives(1, keep);
        CHECK(std::none_of(keep.begin(), keep.end(), [](const CoopObjects::LifeWrite& w) { return w.heal; }));
        keep.clear();
    }
    {  // no owner's life heard
        Sync sync;
        Tick(sync, 0, {Enemy(0x100, 0x11, 1, 50.0f, kBoss)});
        Own(sync, *sync.IdOf(0x100), 2);
        sync.KeepBossLives(1, keep);
        CHECK(keep.empty());
    }
    {  // not a boss: an enemy copy is never healed (the native rule)
        Sync sync;
        Tick(sync, 0, {Enemy(0x100, 0x11, 1)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = id;
        s.state.life = proto::ObjectLife{3, 4};
        sync.Receive(s);
        Tick(sync, 50 * kMs, {Enemy(0x100, 0x11, 1)});
        sync.KeepBossLives(1, keep);
        CHECK(keep.empty());
    }
}

TEST_CASE("objects: at the session's end our boss copy's hit not sent yet comes off its owner's life (H3)") {
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    std::vector<CoopObjects::LifeWrite> keep;
    {  // owner at 12, our unsent hit of 2 already in our copy's 10: nothing given back
        Sync sync;
        Tick(sync, 0, {Enemy(0x100, 0x11, 12, 0.0f, kBoss)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2, 1);
        sync.Receive(LifeSample(id, 12, 21));
        Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 12, 0.0f, kBoss)});
        Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 10, 0.0f, kBoss)});  // our hit of 2, summed, not sent yet
        sync.KeepBossLives(1, keep);
        CHECK(keep.empty());  // (was: raised back to 12)
    }
    {  // owner at 2 (another player's hit), our unsent hit of 2: its death, through its own Life step, once
        Sync sync;
        Tick(sync, 0, {Enemy(0x100, 0x11, 3, 0.0f, kBoss)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2, 1);
        sync.Receive(LifeSample(id, 3, 21));
        Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 3, 0.0f, kBoss)});
        Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 1, 0.0f, kBoss)});  // our hit of 2 (held at 1), not sent yet
        sync.Receive(LifeSample(id, 2, 21));
        Tick(sync, 50 * kMs, {Enemy(0x100, 0x11, 1, 0.0f, kBoss)});
        keep.clear();
        sync.KeepBossLives(1, keep);
        REQUIRE(keep.size() == 1);
        CHECK(keep[0].direct);
        CHECK_FALSE(keep[0].heal);
        CHECK(keep[0].life == 0);
        CHECK(keep[0].hurt == 1);
        keep.clear();
        sync.KeepBossLives(1, keep);
        CHECK(keep.empty());  // given once
    }
}

TEST_CASE("objects: a boss copy with more life than its old owner's is lowered through its Life step (boss-hits)") {
    // hs-boss-full 20261115-122137: B took Gohma at 21 while A's was 17; the plain lower waited for a replay
    // that never came ("nothing given"), so the hand-over healed her.
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 21, 50.0f, kBoss)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    proto::HandoverState h;
    h.player_number = 2;
    h.id = id;
    h.epoch = 1;
    h.state.life = proto::ObjectLife{17, 21};
    sync.Receive(h);
    Own(sync, id, 1, 1);
    auto step = Tick(sync, 200 * kMs, {Enemy(0x100, 0x11, 21, 50.0f, kBoss)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].direct);
    CHECK(step.writes[0].hurt == 4);
    CHECK(step.writes[0].life == 17);
    CHECK_FALSE(step.writes[0].heal);
    // Taken: no hit of ours goes out for it.
    step = Tick(sync, 300 * kMs, {Enemy(0x100, 0x11, 17, 50.0f, kBoss)});
    CHECK(All<proto::Damage>(step).empty());
    CHECK(step.writes.empty());
    // A kill in the hand-over (its old owner's life 0): never a write on a boss either; its own Life step to 0,
    // given once, runs its own death here (fable-g2-bosses; only the owner's life 0 is a death).
    Sync dead;
    Tick(dead, 0, {Enemy(0x100, 0x11, 21, 50.0f, kBoss)});
    const proto::ObjectId did = *dead.IdOf(0x100);
    Own(dead, did, 2);
    h.id = did;
    h.state.life = proto::ObjectLife{0, 21};
    dead.Receive(h);
    Own(dead, did, 1, 1);
    step = Tick(dead, 200 * kMs, {Enemy(0x100, 0x11, 21, 50.0f, kBoss)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].direct);
    CHECK(step.writes[0].life == 0);
    CHECK(step.writes[0].hurt == 21);
    CHECK(All<proto::ObjectRemove>(step).empty());
}

TEST_CASE("objects: an enemy that is not a boss still never heals across a hand-over") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 1, 50.0f)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    proto::HandoverState h;
    h.player_number = 2;
    h.id = id;
    h.epoch = 1;
    h.state.life = proto::ObjectLife{2, 2};
    sync.Receive(h);
    Own(sync, id, 1, 1);
    const auto step = Tick(sync, 200 * kMs, {Enemy(0x100, 0x11, 1, 50.0f)});
    CHECK(std::none_of(step.writes.begin(), step.writes.end(), [](const CoopObjects::LifeWrite& w) { return w.heal; }));
}

// Hand-over life (fable-g2-bosses, rows 104/118, issue 150): the life the new owner takes has every hit in it.
namespace {
proto::HandoverState Handed(const proto::ObjectId& id, std::int32_t life, std::int32_t max, std::uint16_t epoch = 1) {
    proto::HandoverState h;
    h.player_number = 2;
    h.id = id;
    h.epoch = epoch;
    h.state.life = proto::ObjectLife{life, max};
    return h;
}
proto::Damage HitBy(const proto::ObjectId& id, std::uint8_t player, std::int32_t amount, std::uint16_t epoch = 0) {
    proto::Damage d;
    d.player_number = player;
    d.id = id;
    d.epoch = epoch;
    d.amount = amount;
    return d;
}
bool NoPlainWrite(const std::vector<LifeWrite>& writes) {
    return std::all_of(writes.begin(), writes.end(),
                       [](const LifeWrite& w) { return w.direct || w.heal || w.hurt > 0; });
}
}  // namespace

TEST_CASE("objects: an owner asked for its boss hands over the life with its pending DAMAGE in it (H1)") {
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync owner;
    owner.SetHurt(true);
    Tick(owner, 0, {Enemy(0x200, 0x11, 21, 0.0f, kBoss)});
    const proto::ObjectId id = *owner.IdOf(0x200);
    Own(owner, id, 1);
    owner.Receive(HitBy(id, 2, 2));
    REQUIRE(Tick(owner, 100 * kMs, {Enemy(0x200, 0x11, 21, 0.0f, kBoss)}).writes.size() == 1);  // the replay
    owner.Receive(proto::HandoverAsk{id, 0, 2});  // before its game took it
    const auto answer = All<proto::HandoverState>(Tick(owner, 150 * kMs, {Enemy(0x200, 0x11, 21, 0.0f, kBoss)}));
    REQUIRE(answer.size() == 1);
    REQUIRE(answer[0].state.life);
    CHECK(answer[0].state.life->life == 19);
    // Nothing pending: the life as read.
    owner.Receive(proto::HandoverAsk{id, 0, 2});
    const auto later = All<proto::HandoverState>(Tick(owner, 900 * kMs, {Enemy(0x200, 0x11, 19, 0.0f, kBoss)}));
    REQUIRE(later.size() == 1);
    CHECK(later[0].state.life->life == 19);
}

TEST_CASE("objects: a boss copy's own hit not sent yet comes off the life it is handed (H3)") {
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 19, 0.0f, kBoss)});  // our hit of 2, summed, not sent yet
    sync.Receive(Handed(id, 10, 21));
    Own(sync, id, 1, 1);
    auto step = Tick(sync, 50 * kMs, {Enemy(0x100, 0x11, 19, 0.0f, kBoss)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].direct);
    CHECK(step.writes[0].life == 8);
    CHECK(step.writes[0].hurt == 11);
    CHECK(All<proto::Damage>(step).empty());
    step = Tick(sync, 300 * kMs, {Enemy(0x100, 0x11, 8, 0.0f, kBoss)});
    CHECK(All<proto::Damage>(step).empty());
    CHECK(step.writes.empty());

    // An enemy with less life than its old owner's keeps its own (our hit is in it): nothing written.
    Sync enemy;
    Tick(enemy, 0, {Enemy(0x100, 0x11, 2)});
    const proto::ObjectId eid = *enemy.IdOf(0x100);
    Own(enemy, eid, 2);
    Tick(enemy, 10 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(enemy, 20 * kMs, {Enemy(0x100, 0x11, 1)});
    enemy.Receive(Handed(eid, 2, 2));
    Own(enemy, eid, 1, 1);
    step = Tick(enemy, 50 * kMs, {Enemy(0x100, 0x11, 1)});
    CHECK(step.writes.empty());
    CHECK(All<proto::Damage>(step).empty());
}

TEST_CASE("objects: a boss whose own unsent hit ends it in the hand-over dies through its Life step, once") {
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 19, 0.0f, kBoss)});  // our 2 = all she had left at her owner's
    sync.Receive(Handed(id, 2, 21));
    Own(sync, id, 1, 1);
    auto step = Tick(sync, 50 * kMs, {Enemy(0x100, 0x11, 19, 0.0f, kBoss)});
    CHECK(NoPlainWrite(step.writes));
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].direct);
    CHECK(step.writes[0].life == 0);
    CHECK(step.writes[0].hurt == 19);
    CHECK(All<proto::ObjectRemove>(step).empty());  // its own game's death, not a removal
    // Her game holds her (a stop): our hit that crossed the hand-over gives no second death.
    sync.Receive(HitBy(id, 1, 1));
    step = Tick(sync, 100 * kMs, {Enemy(0x100, 0x11, 1, 0.0f, kBoss)});
    CHECK(step.writes.empty());
}

TEST_CASE("objects: our own DAMAGE that crossed the hand-over is taken off the life we were handed (H4)") {
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    sync.Receive(Handed(id, 21, 21));
    Own(sync, id, 1, 1);
    CHECK(Tick(sync, 50 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)}).writes.empty());
    sync.Receive(HitBy(id, 1, 3));  // given back by the server
    auto step = Tick(sync, 100 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].direct);
    CHECK(step.writes[0].life == 18);
    CHECK(step.writes[0].hurt == 3);
    // After the window: nothing.
    sync.Receive(HitBy(id, 1, 3));
    CHECK(Tick(sync, 2500 * kMs, {Enemy(0x100, 0x11, 18, 0.0f, kBoss)}).writes.empty());

    // An enemy that took its old owner's life: written, to 0 a death.
    Sync enemy;
    Tick(enemy, 0, {Enemy(0x100, 0x11, 2)});
    const proto::ObjectId eid = *enemy.IdOf(0x100);
    Own(enemy, eid, 2);
    enemy.Receive(Handed(eid, 1, 2));
    Own(enemy, eid, 1, 1);
    step = Tick(enemy, 50 * kMs, {Enemy(0x100, 0x11, 2)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 1);
    enemy.Receive(HitBy(eid, 1, 1));
    step = Tick(enemy, 100 * kMs, {Enemy(0x100, 0x11, 1)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 0);
    CHECK_FALSE(step.writes[0].direct);
    CHECK(All<proto::ObjectRemove>(step).size() == 1);

    // An enemy that kept its own life (lower than the old owner's): the hit is in it already.
    Sync kept;
    Tick(kept, 0, {Enemy(0x100, 0x11, 1)});
    const proto::ObjectId kid = *kept.IdOf(0x100);
    Own(kept, kid, 2);
    kept.Receive(Handed(kid, 2, 2));
    Own(kept, kid, 1, 1);
    Tick(kept, 50 * kMs, {Enemy(0x100, 0x11, 1)});
    kept.Receive(HitBy(kid, 1, 1));
    CHECK(Tick(kept, 100 * kMs, {Enemy(0x100, 0x11, 1)}).writes.empty());
}

TEST_CASE("objects: after a hand-over our hits on a copy count again once it moves on (D1)") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    sync.Receive(Handed(id, 2, 2));
    Own(sync, id, 1, 1);
    Tick(sync, 50 * kMs, {Enemy(0x100, 0x11, 2)});
    Own(sync, id, 3, 2);  // a stun hands it on within the 2 s
    Tick(sync, 100 * kMs, {Enemy(0x100, 0x11, 2)});
    Tick(sync, 200 * kMs, {Enemy(0x100, 0x11, 1)});  // our hit on the copy
    const auto damage = All<proto::Damage>(Tick(sync, 350 * kMs, {Enemy(0x100, 0x11, 1)}));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].amount == 1);
    CHECK(damage[0].epoch == 2);
}

TEST_CASE("objects: a dying copy boss gets its remaining life once when its owner's is dead (review-boss-0114)") {
    // The real order: the owner's killing hit reaches our copy as a replay, our game refuses it (never written)
    // and the 400 ms wait ends; only then does the owner's outro_start come and the glue mark the boss dying.
    // Nothing else would give our copy its death: its whole life goes to its own Life step once (direct).
    const std::string boss = "Enemy_DungeonBoss_Barinade";
    const auto body = [&boss](std::int32_t life) { return Enemy(0x100, 0x11, life, 0.0f, boss); };
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {body(5)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2);  // player 2's; we are player 1
    Tick(copy, 10 * kMs, {body(5)});
    copy.Receive(Dead(id, 2));
    auto step = Tick(copy, 20 * kMs, {body(5)});
    REQUIRE(step.writes.size() == 1);
    CHECK_FALSE(step.writes[0].direct);
    step = Tick(copy, 500 * kMs, {body(5)});  // refused, the wait over: never written
    CHECK(step.writes.empty());
    step = Tick(copy, 800 * kMs, {body(5)});  // not dying yet: nothing
    CHECK(step.writes.empty());
    copy.SetDying({boss});
    step = Tick(copy, 900 * kMs, {body(5)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].direct);
    CHECK(step.writes[0].life == 0);
    CHECK(step.writes[0].hurt == 5);
    CHECK(copy.DyingFinished() == 1);
    CHECK(Tick(copy, 1000 * kMs, {body(5)}).writes.empty());  // once
    CHECK(copy.DyingFinished() == 1);

    // Dying while its owner's still lives (our own game's death event, a copy): nothing.
    Sync early;
    early.SetHurt(true);
    Tick(early, 0, {body(5)});
    Own(early, *early.IdOf(0x100), 2);
    early.SetDying({boss});
    CHECK(Tick(early, 10 * kMs, {body(5)}).writes.empty());
    // Our own boss dying: its own game's death, nothing given.
    Sync ours;
    ours.SetHurt(true);
    Tick(ours, 0, {body(5)});
    const proto::ObjectId own_id = *ours.IdOf(0x100);
    Own(ours, own_id, 1);
    ours.SetDying({boss});
    CHECK(Tick(ours, 10 * kMs, {body(5)}).writes.empty());
    CHECK(ours.DyingFinished() == 0);
}

TEST_CASE("enemies-dying-01111: a mini-boss copy whose owner's is dead dies once, its killing blow is not replayed again") {
    // Run 20261122-092813: after the owner's kill every owner sample at life 0 replayed the killing blow on our
    // dying copy; each was refused and timed out ("did not take"), ~50 times. A boss no boss room names has no
    // director to name it dying: its owner saying it is dead is enough, and its death is given once.
    CHECK(CoopObjects::InBossRoomTable("Enemy_DungeonBoss_Dodongo"));
    CHECK(CoopObjects::InBossRoomTable("Enemy_DungeonBoss_Gohma"));
    CHECK_FALSE(CoopObjects::InBossRoomTable("Enemy_DeadHand"));
    CHECK_FALSE(CoopObjects::InBossRoomTable("Enemy_MiddleBoss_Poe_Meg"));
    CHECK_FALSE(CoopObjects::InBossRoomTable("Enemy_DungeonBoss_Ganondorf"));  // (no room: the director never names him)
    for (const std::string boss : {"Enemy_DeadHand", "Enemy_MiddleBoss_Poe_Meg", "Enemy_DungeonBoss_Ganondorf"}) {
        CAPTURE(boss);
        const auto body = [&boss](std::int32_t life) { return Enemy(0x100, 0x11, life, 0.0f, boss); };
        Sync copy;
        copy.SetHurt(true);
        Tick(copy, 0, {body(16)});
        const proto::ObjectId id = *copy.IdOf(0x100);
        Own(copy, id, 2, 1);  // player 2's; we are player 1
        Tick(copy, 10 * kMs, {body(16)});
        for (const std::uint64_t stamp : {std::uint64_t{0}, Sync::kZeroLastUs}) {  // the owner's kill, a lasting 0 (boss-zero-life-lasting)
            auto zero = LifeSample(id, 0, 16);
            zero.state.time.server_time_us = stamp;
            copy.Receive(zero);
        }
        auto step = Tick(copy, 20 * kMs, {body(16)});
        REQUIRE(step.writes.size() == 1);  // the replay
        CHECK_FALSE(step.writes[0].direct);
        step = Tick(copy, 500 * kMs, {body(16)});  // refused: the rest to its own Life step, once
        REQUIRE(step.writes.size() == 1);
        CHECK(step.writes[0].direct);
        CHECK(step.writes[0].life == 0);
        CHECK(step.writes[0].hurt == 16);
        CHECK(copy.HurtsMissed() == 1);
        // Its death runs in its own game (it still reads 16 for a while); the owner's samples at 0 keep coming.
        for (std::uint64_t t = 600; t <= 3000; t += 400) {
            copy.Receive(LifeSample(id, 0, 16));
            CHECK(Tick(copy, t * kMs, {body(16)}).writes.empty());
        }
        CHECK(copy.HurtsMissed() == 1);
    }
}

TEST_CASE("objects: a copy boss gets its last life at once when its owner's game told the death (boss-guest-kill-end)") {
    // A guest's killing blow on Volvagia: the copy held at 1, the owner's death told, no sample at 0 that lasted and
    // no dead remove until the owner's cutscene is over. The copy must die within the director's kCopyWaitUs.
    for (const std::string boss : {"Enemy_DungeonBoss_Volvagia", "Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_Ganondorf"}) {
        CAPTURE(boss);
        const auto body = [&boss](std::int32_t life) { return Enemy(0x100, 0x11, life, 0.0f, boss); };
        Sync copy;
        copy.SetHurt(true);
        Tick(copy, 0, {body(1)});
        const proto::ObjectId id = *copy.IdOf(0x100);
        Own(copy, id, 2, 1);
        Tick(copy, 10 * kMs, {body(1)});
        copy.SetDying({boss}, {boss});
        auto step = Tick(copy, 20 * kMs, {body(1)});
        REQUIRE(step.writes.size() == 1);
        CHECK(step.writes[0].direct);
        CHECK(step.writes[0].life == 0);
        CHECK(step.writes[0].hurt == 1);
        CHECK(Tick(copy, 30 * kMs, {body(1)}).writes.empty());  // once
        copy.Receive(Dead(id, 2));  // the remove after the cutscene: no second death
        for (std::uint64_t t = 40; t <= 1240; t += 400) {
            for (const auto& w : Tick(copy, t * kMs, {body(0)}).writes) CHECK_FALSE(w.direct);
        }

        // Our own boss is never given it.
        Sync ours;
        ours.SetHurt(true);
        Tick(ours, 0, {body(1)});
        Own(ours, *ours.IdOf(0x100), 1);
        ours.SetDying({boss}, {boss});
        CHECK(Tick(ours, 10 * kMs, {body(1)}).writes.empty());
    }
}

TEST_CASE("enemies-dying-01111: a boss room's copy waits for the director's dying, then dies once, no replay after") {
    const std::string boss = "Enemy_DungeonBoss_Dodongo";
    const auto body = [&boss](std::int32_t life) { return Enemy(0x100, 0x11, life, 0.0f, boss); };
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {body(24)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);
    Tick(copy, 10 * kMs, {body(24)});
    for (const std::uint64_t stamp : {std::uint64_t{0}, Sync::kZeroLastUs}) {  // a lasting 0 (boss-zero-life-lasting)
        auto zero = LifeSample(id, 0, 24);
        zero.state.time.server_time_us = stamp;
        copy.Receive(zero);
    }
    REQUIRE(Tick(copy, 20 * kMs, {body(24)}).writes.size() == 1);  // the replay
    CHECK(Tick(copy, 500 * kMs, {body(24)}).writes.empty());  // refused, not dying yet: never written (review-boss-0114)
    copy.SetDying({boss});  // the director's outro here (DeathBegunHere in the boss rush's stage)
    auto step = Tick(copy, 600 * kMs, {body(24)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].direct);
    CHECK(step.writes[0].life == 0);
    for (std::uint64_t t = 700; t <= 3000; t += 400) {
        copy.Receive(LifeSample(id, 0, 24));
        CHECK(Tick(copy, t * kMs, {body(24)}).writes.empty());  // no killing blow replayed again
    }
}

TEST_CASE("objects: a boss is pre-battle while a body plays Sleep or Pre_Battle_* (boss-copy-b)") {
    constexpr std::array<std::string_view, 1> kGohma{"Enemy_DungeonBoss_Gohma"};
    CHECK(CoopObjects::IsPreBattleAnimation("Sleep"));
    CHECK(CoopObjects::IsPreBattleAnimation("Pre_Battle_Ceiling_Wait"));
    CHECK_FALSE(CoopObjects::IsPreBattleAnimation("Walk_Start"));
    CHECK_FALSE(CoopObjects::IsPreBattleAnimation("C01-Enemy_DungeonBoss_Gohma-A-0"));
    Seen boss = Chest(0x960, 0);
    boss.name = "Enemy_DungeonBoss_Gohma";
    CHECK_FALSE(CoopObjects::BossPreBattle({}, kGohma).has_value());      // not seen: unknown
    CHECK_FALSE(CoopObjects::BossPreBattle({boss}, kGohma).has_value());  // no animation read: unknown
    boss.animation = proto::Animation{"Pre_Battle_Ceiling_Find", 0.0f, 1.0f};
    CHECK(CoopObjects::BossPreBattle({boss}, kGohma) == std::optional<bool>(true));
    boss.animation = proto::Animation{"Walk", 0.0f, 1.0f};
    CHECK(CoopObjects::BossPreBattle({boss}, kGohma) == std::optional<bool>(false));
    // Issue 150 (NEXT2-51): a copy playing the owner's intro has not left its pre-battle phase in our game.
    boss.animation = proto::Animation{"C01-Enemy_DungeonBoss_Gohma-A-0", 0.0f, 1.0f};
    CHECK_FALSE(CoopObjects::BossPreBattle({boss}, kGohma).has_value());
    CoopBoss::Readiness r;
    CHECK(r.Step(0, false, true) == false);
    CHECK(r.Step(0, false, CoopObjects::BossPreBattle({boss}, kGohma)) == false);  // not "fought"
    boss.animation = proto::Animation{"Walk", 0.0f, 1.0f};
    Seen egg = Chest(0x970, 0);
    egg.name = "Enemy_Gohma_Egg";
    egg.animation = proto::Animation{"Sleep", 0.0f, 1.0f};
    CHECK(CoopObjects::BossPreBattle({boss, egg}, kGohma) == std::optional<bool>(false));  // not a body
}

TEST_CASE("objects: a copy boss whose death has begun gets its owner's refused killing hit in its Life step (#105)") {
    // The owner's Gohma died (its dead remove reaches our copy as a hurt to life 0); her game refuses it outside
    // her eye. In a fight a boss copy is never written; once her death has begun (the glue's SetDying) the rest
    // goes into her own Life step (direct), which CoopBossNative lets end her, so the death setting finds her dead.
    const std::string boss = "Enemy_DungeonBoss_Gohma";
    for (const bool dying : {false, true}) {
        CAPTURE(dying);
        Sync copy;
        copy.SetHurt(true);
        if (dying) {
            copy.SetDying({boss});
        }
        const auto gohma = [&boss](std::int32_t life) { return Enemy(0x100, 0x11, life, 0.0f, boss); };
        Tick(copy, 0, {gohma(3)});
        const proto::ObjectId id = *copy.IdOf(0x100);
        Own(copy, id, 2);  // player 2's; we are player 1
        Tick(copy, 10 * kMs, {gohma(3)});
        copy.Receive(Dead(id, 2));
        auto step = Tick(copy, 20 * kMs, {gohma(3)});
        REQUIRE(step.writes.size() == 1);
        CHECK(step.writes[0].hurt == 3);
        CHECK_FALSE(step.writes[0].direct);
        step = Tick(copy, 500 * kMs, {gohma(3)});
        if (dying) {
            REQUIRE(step.writes.size() == 1);
            CHECK(step.writes[0].direct);
            CHECK(step.writes[0].hurt == 3);
            CHECK(step.writes[0].life == 0);
        } else {
            CHECK(step.writes.empty());
        }
        CHECK(copy.HurtsMissed() == 1);
        CHECK(copy.BossHitsStepped() == 0);  // (not boss-hits' own-boss rule)
    }
}

TEST_CASE("objects: Ganondorf and Volvagia are single bosses, Volvagia's other actors are each game's own") {
    // From the game's Pack/Actor (fable-g2-bosses): Ganondorf has no part actors; Volvagia's appear sign, breath,
    // breath field and cutscene actor are not enemies, so never shared and never owned. Boss props receive their own
    // game's boss messages: each game's own (design r6), so Phantom Ganon's painting is own too.
    using CoopObjects::IsBoss;
    using CoopObjects::IsShared;
    using CoopObjects::PartOf;
    for (const char* boss : {"Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_Volvagia"}) {
        CHECK(IsBoss(boss));
        CHECK(IsShared(boss));
        CHECK(PartOf(boss) == nullptr);
    }
    CHECK_FALSE(IsBoss("Enemy_DungeonBoss_Ganondorf_Dictionary"));
    for (const char* own : {"Dm_Enemy_DungeonBoss_Volvagia", "DungeonBossVolvagia_Appear_Sign",
                            "DungeonBossVolvagia_FireBreath", "DungeonBossVolvagia_FireBreathField",
                            "Obj_ForestTemple_PhantomGanonPainting_A_01"}) {
        CHECK_FALSE(IsShared(own));
        CHECK(PartOf(own) == nullptr);
    }
    CHECK(IsShared("Enemy_GhostPicturePerformer_PhantomGanon"));  // the riders stay shared (r6)
}

TEST_CASE("objects: the test stun makes our boss copy say a stun to its owner, never for our own boss") {
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    CHECK_FALSE(sync.TestStun(kBoss, std::nullopt, 1));  // no owner known yet
    Own(sync, id, 1);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    CHECK_FALSE(sync.TestStun(kBoss, std::nullopt, 1));  // ours
    Own(sync, id, 2, 1);
    Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    CHECK_FALSE(sync.TestStun("Enemy_DungeonBoss_Barinade", std::nullopt, 1));
    REQUIRE(sync.TestStun(kBoss, proto::Vec3{1.0f, 0.0f, 0.0f}, 1));
    const auto damage = All<proto::Damage>(Tick(sync, 30 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)}));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].amount == 0);
    CHECK(damage[0].epoch == 1);
}

TEST_CASE("objects: the real hit goes everywhere: copy's DAMAGE, the owner's replay, its samples, a third copy (protocol 14)") {
    // Every hit shows on every screen: each game's enemy takes the hit that happened (its weapon, element,
    // place) through its own damage step, not a stand-in sword hit it may refuse (King Dodongo, Gohma's eye).
    proto::HitRecord rec{};
    rec[4] = 0x00090003;  // a bomb's attack kind, say
    rec[15] = 0x3f800000;
    const std::string kName = "Enemy_Bokoblin";
    const auto E = [](std::uint64_t a, std::uint64_t h, std::int32_t life, float x, const std::string& name) {
        Seen s = Enemy(a, h, life, x, name);
        s.life = proto::ObjectLife{life, 8};
        return s;
    };
    // The hitter: its copy's own hit (a moved hit id, own_hit) with its record goes with the DAMAGE.
    Sync copy;
    Tick(copy, 0, {E(0x100, 0x11, 6, 0.0f, kName)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);
    Tick(copy, 10 * kMs, {E(0x100, 0x11, 6, 0.0f, kName)});
    Seen hit = E(0x100, 0x11, 4, 0.0f, kName);
    hit.own_hit = true;
    hit.hit_record = rec;
    Tick(copy, 20 * kMs, {hit});
    auto damage = All<proto::Damage>(Tick(copy, 130 * kMs, {E(0x100, 0x11, 4, 0.0f, kName)}));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].amount == 2);
    CHECK(damage[0].hit_record == std::optional<proto::HitRecord>(rec));
    // (the next DAMAGE without a new own hit has none)
    Tick(copy, 140 * kMs, {E(0x100, 0x11, 3, 0.0f, kName)});
    damage = All<proto::Damage>(Tick(copy, 260 * kMs, {E(0x100, 0x11, 3, 0.0f, kName)}));
    REQUIRE(damage.size() == 1);
    CHECK_FALSE(damage[0].hit_record);

    // The owner: the DAMAGE's record goes into its replay; the hit its game then took goes in its samples.
    Sync owner;
    owner.SetHurt(true);
    Tick(owner, 0, {E(0x200, 0x11, 6, 0.0f, kName)});
    const proto::ObjectId oid = *owner.IdOf(0x200);
    Own(owner, oid, 1);
    proto::Damage d{};
    d.player_number = 2;
    d.id = oid;
    d.amount = 2;
    d.hit_record = rec;
    owner.Receive(d);
    auto step = Tick(owner, 10 * kMs, {E(0x200, 0x11, 6, 0.0f, kName)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].hurt == 2);
    CHECK(step.writes[0].record == std::optional<proto::HitRecord>(rec));
    Seen took = E(0x200, 0x11, 4, 0.0f, kName);
    took.replay_hit = true;
    took.hit_record = rec;
    // (its next sample is due kSampleEveryUs after the one at 10 ms)
    const std::uint64_t took_at = 10 * kMs + Sync::kSampleEveryUs;
    auto samples = All<proto::ObjectSample>(Tick(owner, took_at, {took}));
    REQUIRE_FALSE(samples.empty());
    REQUIRE(samples.back().state.hit);
    CHECK(samples.back().state.hit->seq == 1);
    CHECK(samples.back().state.hit->record == rec);
    // Past kHitShowUs its samples carry it no more.
    samples = All<proto::ObjectSample>(Tick(owner, took_at + Sync::kHitShowUs, {E(0x200, 0x11, 3, 0.0f, kName)}));
    REQUIRE_FALSE(samples.empty());
    CHECK_FALSE(samples.back().state.hit);

    // A third game's copy: the owner's sample with a fall and a new hit seq replays that hit, once.
    Sync third;
    third.SetHurt(true);
    Tick(third, 0, {E(0x300, 0x11, 6, 0.0f, kName)});
    const proto::ObjectId tid = *third.IdOf(0x300);
    Own(third, tid, 2, 3);
    Tick(third, 10 * kMs, {E(0x300, 0x11, 6, 0.0f, kName)});
    proto::ObjectSample s{2, tid, 3, {}};
    s.state.time = {15 * kMs, 1};
    s.state.position = proto::Vec3{0.0f, 0.0f, 0.0f};
    s.state.life = proto::ObjectLife{4, 8};
    s.state.hit = proto::ObjectHit{1, rec};
    third.Receive(s);
    step = Tick(third, 20 * kMs, {E(0x300, 0x11, 6, 0.0f, kName)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].hurt == 2);
    CHECK(step.writes[0].record == std::optional<proto::HitRecord>(rec));
}

TEST_CASE("objects: a boss copy's stand-in hit shows again after the owner's life went back up (a refill)") {
    // Review of 1e000584 (m1): the mark of the last stand-in hit was never dropped, so after a boss's refill no hit
    // showed on the copy until the owner's life fell below the life before the refill.
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);
    proto::ObjectSample s;
    s.player_number = 2;
    s.id = id;
    s.epoch = 1;
    s.state.life = proto::ObjectLife{9, 21};
    copy.Receive(s);
    REQUIRE(Tick(copy, 100 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)}).writes.size() == 1);
    s.state.life = proto::ObjectLife{21, 21};  // the owner's boss refilled
    copy.Receive(s);
    CHECK(Tick(copy, 13000 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)}).writes.empty());
    s.state.life = proto::ObjectLife{17, 21};  // its first hit after: above the old mark of 9, shown all the same
    copy.Receive(s);
    CHECK(Tick(copy, 26000 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)}).writes.size() == 1);
    int again = 0;
    for (int i = 1; i <= 5; ++i) {  // and once only, as before
        copy.Receive(s);
        for (const auto& w : Tick(copy, (26000 + 600 * i) * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)}).writes) {
            again += w.hurt > 0 || w.life != 17 ? 1 : 0;  // (issue 403: the owner's life given once is no hit)
        }
    }
    CHECK(again == 0);
}

TEST_CASE("objects: a boss copy that fell with its owner takes the owner's refilled life, so the next hits show") {
    // Known issue (#150 tail): the copy took the owner's hits (its life fell with the owner's), the owner's boss
    // refilled, the copy kept its old life: a hit is replayed only below the copy's own life, so none showed until
    // the owner's fell under the life before the refill (or the boss changed hands).
    const auto heals = [](const Step& step) {
        return std::count_if(step.writes.begin(), step.writes.end(),
                             [](const CoopObjects::LifeWrite& w) { return w.heal; });
    };
    const auto hurts = [](const Step& step) {
        return std::count_if(step.writes.begin(), step.writes.end(),
                             [](const CoopObjects::LifeWrite& w) { return !w.heal && w.hurt > 0; });
    };
    const auto run = [&](const std::string& name, bool expect) {
        CAPTURE(name);
        Sync copy;
        copy.SetHurt(true);
        Tick(copy, 0, {Enemy(0x100, 0x11, 21, 0.0f, name)});
        const proto::ObjectId id = *copy.IdOf(0x100);
        Own(copy, id, 2, 1);
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = id;
        s.epoch = 1;
        s.state.life = proto::ObjectLife{9, 21};
        copy.Receive(s);
        REQUIRE(hurts(Tick(copy, 100 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, name)})) == 1);
        Tick(copy, 200 * kMs, {Enemy(0x100, 0x11, 9, 0.0f, name)});  // its game took the replay: 9 here too
        s.state.life = proto::ObjectLife{21, 21};  // the owner's refilled
        copy.Receive(s);
        const Step raised = Tick(copy, 13000 * kMs, {Enemy(0x100, 0x11, 9, 0.0f, name)});
        CHECK(heals(raised) == (expect ? 1 : 0));
        if (expect) {
            const auto w = std::find_if(raised.writes.begin(), raised.writes.end(),
                                        [](const CoopObjects::LifeWrite& x) { return x.heal; });
            REQUIRE(w != raised.writes.end());
            CHECK(w->life == 21);
            CHECK(w->address == std::uint64_t{0x100});
        }
        int again = 0;
        for (int i = 1; i <= 5; ++i) {  // asked once per rise, also while its game has not taken it yet
            copy.Receive(s);
            again += static_cast<int>(heals(Tick(copy, (13000 + 600 * i) * kMs, {Enemy(0x100, 0x11, 9, 0.0f, name)})));
        }
        CHECK(again == 0);
        if (!expect) {
            return;
        }
        Tick(copy, 17000 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, name)});  // its own Life step took the raise
        s.state.life = proto::ObjectLife{17, 21};  // the first hit after the refill: above the old 9, shown
        copy.Receive(s);
        const Step hit = Tick(copy, 26000 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, name)});
        CHECK(hurts(hit) == 1);
        CHECK(heals(hit) == 0);
    };
    run("Enemy_DungeonBoss_Gohma", true);
    run("Enemy_Stalfos", false);  // a plain enemy copy is never healed (the native rule)

    SUBCASE("a copy that kept more life than the old one (its game refilled it too) is not raised") {
        const std::string kBoss = "Enemy_DungeonBoss_Gohma";
        Sync copy;
        copy.SetHurt(true);
        Tick(copy, 0, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
        const proto::ObjectId id = *copy.IdOf(0x100);
        Own(copy, id, 2, 1);
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = id;
        s.epoch = 1;
        s.state.life = proto::ObjectLife{9, 21};
        copy.Receive(s);
        Tick(copy, 100 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
        s.state.life = proto::ObjectLife{21, 21};
        copy.Receive(s);
        CHECK(heals(Tick(copy, 13000 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)})) == 0);
        s.state.life = proto::ObjectLife{17, 21};  // (and the flag is gone: a later fall of the copy raises nothing)
        copy.Receive(s);
        Tick(copy, 26000 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
        copy.Receive(s);
        CHECK(heals(Tick(copy, 39000 * kMs, {Enemy(0x100, 0x11, 12, 0.0f, kBoss)})) == 0);
    }
}

// fix-boss-refill-hits (known issue #150 tail, the guest's side): the owner's boss refilled, and before the copy here
// took the raise our hit landed on it. Its own Life step cut the hit at the copy's old life (held at 1 by
// CoopBossNative::HeldLifeStep: a copy never dies of its own), so only the fall it showed (none at 1) went to the
// owner: the first hits after a refill were lost on every screen. The whole hit goes to the owner, whose game judges.
namespace {
bool Said(Sync& sync, std::string_view part);  // (defined further down)
// The refill tests run well after the start: a copy holds every answer kHitHoldUs after its last hit, and a fresh
// Sync's last hit reads as time 0 (the raise is asked only with no hit of ours on its way).
constexpr std::uint64_t kRefillT0 = 20'000 * kMs;
Step RTick(Sync& sync, std::uint64_t now, const std::vector<Seen>& seen) {
    return Tick(sync, kRefillT0 + now, seen);
}
struct RefillCopy {
    Sync sync;
    proto::ObjectId id;
    proto::ObjectSample s;
    explicit RefillCopy(std::int32_t old_life, std::int32_t owner_life,
                        const std::string& name = "Enemy_DungeonBoss_Ganondorf") {
        sync.SetHurt(true);
        sync.SetLifeEvents(true);
        RTick(sync, 0, {Enemy(0x100, 0x11, old_life, 0.0f, name)});
        id = *sync.IdOf(0x100);
        Own(sync, id, 2, 1);
        s.player_number = 2;
        s.id = id;
        s.epoch = 1;
        s.state.life = proto::ObjectLife{old_life, 40};  // the phase before: the copy fell with its owner
        sync.Receive(s);
        RTick(sync, 10 * kMs, {Enemy(0x100, 0x11, old_life, 0.0f, name)});
        s.state.life = proto::ObjectLife{owner_life, 40};  // the owner's refill (or its life where it never fell)
        sync.Receive(s);
        raised = RTick(sync, 15 * kMs, {Enemy(0x100, 0x11, old_life, 0.0f, name)});  // (samples are read after the walk)
    }
    Step raised;
};
std::int32_t SentUntil(Sync& sync, std::uint64_t from_ms, std::uint64_t to_ms, std::int32_t life,
                       const std::string& name = "Enemy_DungeonBoss_Ganondorf") {
    std::int32_t sent = 0;
    for (std::uint64_t t = from_ms; t <= to_ms; t += 50) {
        sent += DamageSent(RTick(sync, t * kMs, {Enemy(0x100, 0x11, life, 0.0f, name)}));
    }
    return sent;
}
} // namespace

TEST_CASE("objects: refill: the guest's first hit on a copy held at 1 goes whole to the owner") {
    RefillCopy c(1, 40);
    const Step& raised = c.raised;
    REQUIRE(std::count_if(raised.writes.begin(), raised.writes.end(),
                          [](const CoopObjects::LifeWrite& w) { return w.heal && w.life == 40; }) == 1);
    c.sync.TakeNotes();
    // The raise is not taken yet: our hit of 3, held at 1 (nothing fell).
    c.sync.GameHit(0x100, 3);
    CHECK(SentUntil(c.sync, 30, 600, 1) == 3);
    CHECK(c.sync.BehindHits() == 3);
    // Its game took the raise: the next hit falls as any other, counted once.
    RTick(c.sync, 700 * kMs, {Enemy(0x100, 0x11, 40, 0.0f, "Enemy_DungeonBoss_Ganondorf")});
    c.sync.TakeNotes();
    c.sync.GameHit(0x100, 2);
    CHECK(SentUntil(c.sync, 750, 1300, 38) == 2);
    CHECK(c.sync.BehindHits() == 3);
    CHECK_FALSE(Said(c.sync, "boss: hit dropped"));
}

TEST_CASE("objects: refill: a hit on a copy still at its old life counts whole, in any order of step and fall") {
    SUBCASE("step and fall in the same walk") {
        RefillCopy c(9, 40);
        c.sync.GameHit(0x100, 12);  // 8 fell (held at 1), 4 cut
        CHECK(SentUntil(c.sync, 20, 600, 1) == 12);
    }
    SUBCASE("the step drained a walk before its fall: counted once") {
        RefillCopy c(9, 40);
        c.sync.GameHit(0x100, 4);
        std::int32_t sent = DamageSent(RTick(c.sync, 20 * kMs, {Enemy(0x100, 0x11, 9, 0.0f, "Enemy_DungeonBoss_Ganondorf")}));
        sent += SentUntil(c.sync, 40, 800, 5);
        CHECK(sent == 4);
        CHECK(c.sync.BehindHits() == 0);
    }
    SUBCASE("the fall read a walk before its step") {
        RefillCopy c(9, 40);
        std::int32_t sent = DamageSent(RTick(c.sync, 20 * kMs, {Enemy(0x100, 0x11, 1, 0.0f, "Enemy_DungeonBoss_Ganondorf")}));
        c.sync.GameHit(0x100, 12);
        sent += SentUntil(c.sync, 40, 800, 1);
        CHECK(sent == 12);
        CHECK(c.sync.LooseDrops() == 0);
    }
    SUBCASE("a cut not at 1 (a stop of its own) goes when the step's wait ends") {
        RefillCopy c(9, 40);
        c.sync.GameHit(0x100, 7);  // its game stopped it at 5
        CHECK(SentUntil(c.sync, 20, 900, 5) == 7);
        CHECK(c.sync.BehindHits() == 3);
    }
}

TEST_CASE("objects: refill: two hits of ours in one walk both count") {
    RefillCopy c(1, 40);
    c.sync.GameHit(0x100, 2);
    c.sync.GameHit(0x100, 3);
    CHECK(SentUntil(c.sync, 20, 600, 1) == 5);
}

TEST_CASE("objects: a copy level with its owner keeps the cut of its own Life step (no refill: unchanged)") {
    // The copy and its owner at the same life: the fall it shows is what goes, as before this fix (a stop of its
    // phase is the owner's too; what the co-op's own hold at 1 cut comes by GameHeld, fix-boss-held-hit-0144).
    RefillCopy held(10, 10);
    held.sync.GameHit(0x100, 12);  // a stop of its own at 1: 9 fell
    CHECK(SentUntil(held.sync, 20, 900, 1) == 9);
    CHECK(held.sync.BehindHits() == 0);
    RefillCopy stop(10, 10);
    stop.sync.GameHit(0x100, 7);  // a stop at 5: 5 fell
    CHECK(SentUntil(stop.sync, 20, 900, 5) == 5);
    CHECK(stop.sync.BehindHits() == 0);
    CHECK_FALSE(Said(stop.sync, "boss: hit dropped"));
    // A plain enemy below its owner's life (no boss): its own game's cut stays (the native rule).
    RefillCopy plain(9, 20, "Enemy_Stalfos");
    plain.sync.GameHit(0x100, 12);
    CHECK(SentUntil(plain.sync, 20, 900, 0, "Enemy_Stalfos") == 9);
    CHECK(plain.sync.BehindHits() == 0);
}

// fix-boss-held-hit-0144: a killing hit of ours on a boss copy, and every hit on a copy standing at 1, goes WHOLE to
// its owner, as the games really run (the hit replay on: no SetLifeEvents) and with the Life step's events.
namespace {
struct HeldCopy {
    static constexpr const char* kSister = "Enemy_DungeonBoss_Kotake";
    Sync sync;
    proto::ObjectId id;
    proto::ObjectSample s;
    std::string name;
    HeldCopy(std::int32_t life, std::int32_t owner_life, bool events, std::string boss = kSister)
        : name(std::move(boss)) {
        sync.SetHurt(true);
        sync.SetLifeEvents(events);
        RTick(sync, 0, {Enemy(0x100, 0x11, life, 0.0f, name)});
        id = *sync.IdOf(0x100);
        Own(sync, id, 2, 1);
        s.player_number = 2;
        s.id = id;
        s.epoch = 1;
        s.state.life = proto::ObjectLife{owner_life, 40};
        sync.Receive(s);
        RTick(sync, 10 * kMs, {Enemy(0x100, 0x11, life, 0.0f, name)});
    }
    // Our game's own hit of `amount` at `life`: what the Life step's events say of it. Returns the life left.
    std::int32_t Hit(std::uint64_t ms, std::int32_t life, std::int32_t amount) {
        const std::int32_t step = amount >= life ? life - 1 : amount;  // (HeldLifeStep)
        sync.GameHit(0x100, amount);
        sync.GameHeld(0x100, CoopActorEvents::HeldCut(amount, amount, step, false), kRefillT0 + ms * kMs);
        return life - step;
    }
    // Walks of 50 ms with `life`; our game's own hit id moved in the first when `own`. The DAMAGE sent.
    std::int32_t Walk(std::uint64_t from_ms, std::uint64_t to_ms, std::int32_t life, bool own, std::uint8_t self = 1) {
        std::int32_t sent = 0;
        for (std::uint64_t t = from_ms; t <= to_ms; t += 50) {
            Seen seen = Enemy(0x100, 0x11, life, 0.0f, name);
            seen.own_hit = own && t == from_ms;
            const Step step = Tick(sync, kRefillT0 + t * kMs, {seen}, self);
            for (const auto& d : All<proto::Damage>(step)) epoch = d.epoch;
            sent += DamageSent(step);
        }
        return sent;
    }
    std::uint16_t epoch = 0;
};
} // namespace

TEST_CASE("objects: held boss copy: a killing hit of ours goes whole to the owner, once") {
    for (const bool events : {false, true}) {
        CAPTURE(events);
        HeldCopy c(12, 12, events);
        const std::int32_t left = c.Hit(20, 12, 15);
        REQUIRE(left == 1);
        CHECK(c.Walk(20, 1200, left, true) == 15);
        CHECK(c.sync.HeldHits() == 4);
    }
}

TEST_CASE("objects: held boss copy: every hit of ours on a copy standing at 1 reaches the owner") {
    for (const bool events : {false, true}) {
        CAPTURE(events);
        HeldCopy c(1, 1, events);
        CHECK(c.Hit(20, 1, 2) == 1);
        CHECK(c.Walk(20, 900, 1, true) == 2);
        CHECK(c.Hit(1000, 1, 3) == 1);
        CHECK(c.Walk(1000, 1900, 1, true) == 3);
        CHECK(c.Walk(1950, 3000, 1, false) == 0);  // nothing left over
    }
}

TEST_CASE("objects: held boss copy: a real hit's record goes along and the owner's sister is hit to 0 by her own step") {
    for (const std::int32_t life : {12, 1}) {
        CAPTURE(life);
        HeldCopy c(life, life, false);
        const std::int32_t left = c.Hit(20, life, 15);
        Seen hit = Enemy(0x100, 0x11, left, 0.0f, c.name);
        hit.own_hit = true;
        hit.hit_record = proto::HitRecord{};
        (*hit.hit_record)[0] = 77;
        std::vector<proto::Damage> sent = All<proto::Damage>(RTick(c.sync, 20 * kMs, {hit}));
        for (std::uint64_t t = 70; t <= 900; t += 50) {
            for (auto& d : All<proto::Damage>(RTick(c.sync, t * kMs, {Enemy(0x100, 0x11, left, 0.0f, c.name)}))) {
                sent.push_back(d);
            }
        }
        REQUIRE(sent.size() == 1);
        CHECK(sent[0].amount == 15);
        REQUIRE(sent[0].hit_record);
        CHECK((*sent[0].hit_record)[0] == 77);

        Sync owner;
        owner.SetHurt(true);
        Tick(owner, 0, {Enemy(0x200, 0x11, life, 0.0f, c.name)});
        const proto::ObjectId id = *owner.IdOf(0x200);
        Own(owner, id, 1);
        proto::Damage d = sent[0];
        d.id = id;
        d.epoch = 0;
        d.player_number = 2;
        owner.Receive(d);
        const Step step = Tick(owner, 100 * kMs, {Enemy(0x200, 0x11, life, 0.0f, c.name)});
        REQUIRE(step.writes.size() == 1);
        CHECK(step.writes[0].life == 0);
        CHECK(step.writes[0].hurt == life);
        CHECK_FALSE(step.writes[0].direct);  // (the hit replayed with that record, never a life written)
        CHECK(step.writes[0].record);
    }
}

TEST_CASE("objects: held boss copy: the hit's record read a walk before or after its cut") {
    HeldCopy before(1, 5, false);
    CHECK(before.Walk(20, 20, 1, true) == 0);
    before.Hit(40, 1, 3);
    CHECK(before.Walk(70, 900, 1, false) == 3);
    HeldCopy after(1, 5, false);
    after.Hit(20, 1, 3);
    CHECK(after.Walk(20, 20, 1, false) == 0);
    CHECK(after.Walk(70, 900, 1, true) == 3);
}

TEST_CASE("objects: held boss copy: a sister's shared life, or a tick, with no hit of ours on her is not sent") {
    HeldCopy c(1, 12, false);  // (lagging: her owner's has 12)
    c.Hit(20, 1, 3);
    CHECK(c.Walk(20, 900, 1, false) == 0);
    CHECK(c.Walk(1000, 1900, 1, true) == 0);  // and not with a later hit that took nothing
    CHECK(c.sync.HeldHits() == 0);
}

TEST_CASE("objects: held boss copy: a refill not taken here yet: the whole hit, counted once") {
    for (const bool events : {false, true}) {
        CAPTURE(events);
        HeldCopy c(9, 9, events, "Enemy_DungeonBoss_Ganondorf");
        c.s.state.life = proto::ObjectLife{40, 40};
        c.sync.Receive(c.s);
        c.Walk(15, 15, 9, false);
        const std::int32_t left = c.Hit(20, 9, 12);
        CHECK(c.Walk(20, 900, left, true) == 12);
    }
}

TEST_CASE("objects: held boss copy: an owner change hands the rest over once, ours now sends nothing") {
    SUBCASE("to another player: once, with the new epoch") {
        HeldCopy c(1, 1, false);
        c.Hit(20, 1, 2);
        CHECK(c.Walk(20, 20, 1, true) == 0);  // (summed, not sent yet)
        Own(c.sync, c.id, 3, 2);
        CHECK(c.Walk(70, 900, 1, false) == 2);
        CHECK(c.epoch == 2);
    }
    SUBCASE("ours now, before it was sent: nothing sent") {
        HeldCopy c(1, 1, false);
        c.Hit(20, 1, 2);
        Own(c.sync, c.id, 1, 2);
        CHECK(c.Walk(20, 900, 1, true) == 0);
        c.Hit(1000, 1, 2);
        CHECK(c.Walk(1000, 1900, 1, true) == 0);
        CHECK(c.sync.HeldHits() == 2);  // (the second not counted: our own game judged it)
    }
    SUBCASE("not a boss: untouched") {
        HeldCopy c(5, 5, false, "Enemy_Stalfos");
        c.sync.GameHeld(0x100, 3, kRefillT0 + 20 * kMs);
        CHECK(c.Walk(20, 900, 5, true) == 0);
    }
}

TEST_CASE("objects: held boss copy: a test kill on it counts as a killing hit, on ours nothing more") {
    HeldCopy c(12, 12, false);
    c.sync.TestHeldKill(0x100, kRefillT0 + 20 * kMs);
    CHECK(c.Walk(40, 900, 1, false) == 12);
    Own(c.sync, c.id, 1, 2);
    c.Walk(950, 950, 1, false);
    c.sync.TestHeldKill(0x100, kRefillT0 + 960 * kMs);
    CHECK(c.Walk(1000, 1900, 1, false) == 0);
}

TEST_CASE("objects: held boss copy: the owner's Gohma at 1 keeps her stop through such hits and a hand-over") {
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    const auto gohma = [&kBoss](std::int32_t life) { return std::vector<Seen>{Enemy(0x200, 0x11, life, 0.0f, kBoss)}; };
    Sync owner;
    owner.SetHurt(true);
    Tick(owner, 0, gohma(1));
    const proto::ObjectId id = *owner.IdOf(0x200);
    Own(owner, id, 1);
    owner.Receive(HitBy(id, 2, 3));
    Step step = Tick(owner, 100 * kMs, gohma(1));
    REQUIRE(step.writes.size() == 1);  // replayed as a hit: her own Life step judges it
    CHECK(step.writes[0].hurt == 1);
    CHECK_FALSE(step.writes[0].direct);
    // Asked for her while that hit waits: alive, as her game has her.
    owner.Receive(proto::HandoverAsk{id, 0, 2});
    const auto answer = All<proto::HandoverState>(Tick(owner, 150 * kMs, gohma(1)));
    REQUIRE(answer.size() == 1);
    CHECK(answer[0].state.life->life == 1);
    // Her game refused it: nothing written, no death said, and the next hit is judged again.
    step = Tick(owner, 900 * kMs, gohma(1));
    CHECK(NoPlainWrite(step.writes));
    CHECK(All<proto::ObjectRemove>(step).empty());
    owner.Receive(HitBy(id, 2, 3));
    CHECK(Tick(owner, 1000 * kMs, gohma(1)).writes.size() == 1);
}

TEST_CASE("objects: held boss copy: a boss our crossing hit did not end takes other players' hits again") {
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    const auto gohma = [&kBoss](bool own) {
        Seen s = Enemy(0x100, 0x11, 1, 0.0f, kBoss);
        s.own_hit = own;
        return std::vector<Seen>{s};
    };
    Sync sync;
    sync.SetHurt(true);
    Tick(sync, 0, gohma(false));
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    Tick(sync, 10 * kMs, gohma(false));
    sync.GameHeld(0x100, 2, 20 * kMs);
    Tick(sync, 20 * kMs, gohma(true));  // summed, not sent
    sync.Receive(Handed(id, 1, 21));
    Own(sync, id, 1, 1);
    const Step given = Tick(sync, 50 * kMs, gohma(false));
    REQUIRE(given.writes.size() == 1);  // into her own Life step, once; her stop holds her
    CHECK(given.writes[0].direct);
    CHECK(DamageSent(given) == 0);
    sync.Receive(HitBy(id, 2, 1, 1));
    CHECK(Tick(sync, 3000 * kMs, gohma(false)).writes.size() == 1);
}

TEST_CASE("objects: refill: hits of two other players in one pass both come off the owner's refilled life") {
    // The owner's side: DAMAGE from players 2 and 3 in the same pass, right after its boss refilled.
    const std::string kBoss = "Enemy_DungeonBoss_Ganondorf";
    Sync owner;
    owner.SetHurt(true);
    Tick(owner, 0, {Enemy(0x100, 0x11, 2, 0.0f, kBoss)});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1, 1);
    Tick(owner, 10 * kMs, {Enemy(0x100, 0x11, 40, 0.0f, kBoss)});  // its own refill
    proto::Damage a;
    a.id = id;
    a.epoch = 1;
    a.amount = 3;
    a.player_number = 2;
    proto::Damage b = a;
    b.amount = 2;
    b.player_number = 3;
    owner.Receive(a);
    owner.Receive(b);
    const Step step = Tick(owner, 20 * kMs, {Enemy(0x100, 0x11, 40, 0.0f, kBoss)});
    std::int32_t hurt = 0;
    std::int32_t lowest = 40;
    for (const auto& w : step.writes) {
        hurt += w.hurt;
        lowest = std::min(lowest, w.life);
    }
    CHECK(hurt == 5);
    CHECK(lowest == 35);
}

TEST_CASE("objects: a boss copy replays the owner's stand-in hit once per drop of its life, not every sample") {
    // Four players, 2026-11-20: her game refused the replay, every later sample asked again, and a copy of Gohma
    // took about 690 refused hits in one fight, reacting to each.
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);
    proto::ObjectSample s;
    s.player_number = 2;
    s.id = id;
    s.epoch = 1;
    s.state.life = proto::ObjectLife{17, 21};
    copy.Receive(s);
    REQUIRE(Tick(copy, 100 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)}).writes.size() == 1);   // the one replay
    int again = 0;
    for (int i = 1; i <= 20; ++i) {   // refused; the owner's samples go on at 17
        copy.Receive(s);
        for (const auto& w : Tick(copy, (100 + 600 * i) * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)}).writes) {
            // (issue 403: the refused hit's end gives the owner's life to its Life step once, no hit)
            again += w.hurt > 0 || w.life != 17 ? 1 : 0;
        }
    }
    CHECK(again == 0);
    s.state.life = proto::ObjectLife{14, 21};   // a new hit in the owner's game: replayed once again
    copy.Receive(s);
    CHECK(Tick(copy, 13000 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)}).writes.size() == 1);
}

TEST_CASE("objects: issue 403: a boss copy that joined mid fight takes its owner's lower life through its Life step") {
    // A guest who rejoined during Queen Gohma's fight saw her at full life (21) while the host's had 18. The owner's
    // samples carry no new hit record, the stand-in hit is refused, and it is never asked again for that life.
    const std::string kBoss = "Enemy_DungeonBoss_Gohma";
    const auto body = [&kBoss](std::int32_t life) { return Enemy(0x100, 0x11, life, 0.0f, kBoss); };
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {body(21)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);  // player 2's; we are player 1
    copy.Receive(LifeSample(id, 18, 21));
    auto step = Tick(copy, 100 * kMs, {body(21)});
    REQUIRE(step.writes.size() == 1);  // the stand-in hit
    CHECK(step.writes[0].hurt == 3);
    // Refused: the owner's life goes to its own Life step as a life (no hit, never a direct hurt sent as ours).
    copy.Receive(LifeSample(id, 18, 21));
    step = Tick(copy, 700 * kMs, {body(21)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 18);
    CHECK(step.writes[0].hurt == 0);
    CHECK_FALSE(step.writes[0].direct);
    // Its game took it: no hit of ours is sent for that fall.
    copy.Receive(LifeSample(id, 18, 21));
    step = Tick(copy, 800 * kMs, {body(18)});
    CHECK(All<proto::Damage>(step).empty());
    CHECK(step.writes.empty());
}

TEST_CASE("objects: a combo on a boss reaches its copy hit by hit, not after the last one (fix-boss-life-late-parts-0152)") {
    // King Dodongo, rc4: three hits inside 0.4 s of each other, all refused by the copy: 20 -> 16 only after the last.
    const std::string kBoss = "Enemy_DungeonBoss_Dodongo";
    const auto body = [&kBoss](std::int32_t life) { return Enemy(0x100, 0x11, life, 0.0f, kBoss); };
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {body(24)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);
    std::int32_t here = 24;    // our game's life: it refuses each replay, its Life step takes what is given
    std::int32_t owner = 24;
    int gave = 0;
    for (std::uint64_t ms = 100; ms <= 2000; ms += 50) {
        if (ms % 300 == 100) {  // the owner's Link hits every 0.3 s
            --owner;
        }
        copy.Receive(LifeSample(id, owner, 24));
        const auto step = Tick(copy, ms * kMs, {body(here)});
        CHECK(All<proto::Damage>(step).empty());  // none of it is a hit of ours
        for (const auto& w : step.writes) {
            if (w.hurt == 0) {
                CHECK(w.owner_life);
                CHECK(w.replay_over);
                CHECK(w.life >= owner);
                copy.Stepped(0x100, here - w.life, ms * kMs);
                here = w.life;
                ++gave;
            }
        }
        CHECK(here - owner <= 2);
    }
    CHECK(gave >= 4);
}

TEST_CASE("objects: a combo of another player's on our boss is taken hit by hit too (fix-boss-life-late-parts-0152)") {
    const std::string kBoss = "Enemy_DungeonBoss_Dodongo";
    const auto body = [&kBoss](std::int32_t life) { return Enemy(0x100, 0x11, life, 0.0f, kBoss); };
    Sync ours;
    ours.SetHurt(true);
    Tick(ours, 0, {body(24)});
    const proto::ObjectId id = *ours.IdOf(0x100);
    Own(ours, id, 1, 1);
    std::int32_t here = 24;
    for (std::uint64_t ms = 100; ms <= 1300; ms += 100) {
        if (ms % 300 == 100) {
            proto::Damage d;
            d.player_number = 2;
            d.id = id;
            d.epoch = 1;
            d.amount = 1;
            ours.Receive(d);
        }
        for (const auto& w : Tick(ours, ms * kMs, {body(here)}).writes) {
            if (w.direct) {
                CHECK_FALSE(w.owner_life);  // (our own game's stops hold: it judges its own boss)
                here -= w.hurt;
            }
        }
    }
    CHECK(here <= 21);
    CHECK(here >= 19);
}

TEST_CASE("objects: a combo on our own boss while its Life step does not run counts each hit once (fix-boss-life-late-parts-0152)") {
    // Our game's boss asleep or paused: nothing given is taken, and its life reads the same all the time.
    const std::string kBoss = "Enemy_DungeonBoss_Dodongo";
    Sync ours;
    ours.SetHurt(true);
    Tick(ours, 0, {Enemy(0x100, 0x11, 24, 0.0f, kBoss)});
    const proto::ObjectId id = *ours.IdOf(0x100);
    Own(ours, id, 1, 1);
    std::int32_t waits = 0;  // what waits for the Life step (LifeTable), as WriteLife merges it
    std::int32_t dealt = 0;
    int gave = 0;
    for (std::uint64_t ms = 100; ms <= 4000; ms += 100) {
        if (ms == 100 || ms == 300 || ms == 500 || ms == 2000 || ms == 2200) {  // two combos: 3 hits, then 2
            proto::Damage d;
            d.player_number = 2;
            d.id = id;
            d.epoch = 1;
            d.amount = 2;
            ours.Receive(d);
            dealt += 2;
        }
        for (const auto& w : Tick(ours, ms * kMs, {Enemy(0x100, 0x11, 24, 0.0f, kBoss)}).writes) {
            if (!w.direct) {
                continue;  // (the replay: its damage step does not run either)
            }
            CoopObjects::LifeAsk a;
            a.native = a.direct = a.replay_on = a.has_player = a.step_seen = a.has_component = true;
            a.hurt = w.hurt;
            a.life = w.life;
            a.old = 24;
            a.stale = waits;
            a.again = w.again;
            const auto routed = CoopObjects::RouteLife(a);
            REQUIRE(routed.route == CoopObjects::LifeRoute::step);
            waits = routed.amount;
            CHECK(waits <= dealt);
            ++gave;
        }
    }
    CHECK(gave == 5);
    CHECK(waits == 10);
}

TEST_CASE("objects: our own hit in the wait does not cost the copy its owner's life (fix-boss-life-late-parts-0152)") {
    const std::string kBoss = "Enemy_DungeonBoss_Volvagia";
    const auto body = [&kBoss](std::int32_t life) { return Enemy(0x100, 0x11, life, 0.0f, kBoss); };
    Sync copy;
    copy.SetHurt(true);
    copy.SetLifeEvents(true);
    Tick(copy, 0, {body(40)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);
    copy.Receive(LifeSample(id, 34, 60));
    REQUIRE(Tick(copy, 100 * kMs, {body(40)}).writes.size() == 1);  // the owner's hit of 6, refused
    copy.GameHit(0x100, 1);                                         // ours, taken here
    Tick(copy, 200 * kMs, {body(39)});
    const auto step = Tick(copy, 600 * kMs, {body(39)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].life == 34);
    CHECK(step.writes[0].hurt == 0);
    CHECK(step.writes[0].owner_life);
}

TEST_CASE("objects: an owner's life lost on its way to a boss copy is given again (fix-boss-life-late-parts-0152)") {
    const std::string kBoss = "Enemy_DungeonBoss_Dodongo";
    const auto body = [&kBoss](std::int32_t life) { return Enemy(0x100, 0x11, life, 0.0f, kBoss); };
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {body(9)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);
    int hits = 0, lives = 0;
    for (std::uint64_t ms = 100; ms <= 5100; ms += 100) {  // nothing is ever taken
        copy.Receive(LifeSample(id, 8, 24));
        for (const auto& w : Tick(copy, ms * kMs, {body(9)}).writes) {
            CHECK(w.life == 8);
            ++(w.hurt > 0 ? hits : lives);
        }
    }
    CHECK(hits == 1);  // (never the hit again: issue 150's 690 replays)
    CHECK(lives >= 3);
    CHECK(lives <= 6);
}

TEST_CASE("objects: a boss copy under its owner's life takes it back once that lasts (fix-boss-life-late-parts-0152)") {
    const std::string kBoss = "Enemy_DungeonBoss_Dodongo";
    const auto body = [&kBoss](std::int32_t life) { return Enemy(0x100, 0x11, life, 0.0f, kBoss); };
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {body(15)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);
    std::uint64_t raised = 0;
    std::int32_t here = 13;  // our hit of 2, which the owner's game never took
    for (std::uint64_t ms = 100; ms <= 6000; ms += 100) {
        copy.Receive(LifeSample(id, 15, 24));
        for (const auto& w : Tick(copy, ms * kMs, {body(here)}).writes) {
            CHECK(w.heal);
            CHECK(w.life == 15);
            CHECK(raised == 0);
            raised = ms;
            here = 15;
        }
    }
    CHECK(raised >= 2000);  // past the owner's answer
    CHECK(raised <= 3500);
    // Again, by another hit of ours the owner's game did not take: the same life of the owner's, a new raise.
    int again = 0;
    here = 14;
    for (std::uint64_t ms = 6100; ms <= 12000; ms += 100) {
        copy.Receive(LifeSample(id, 15, 24));
        for (const auto& w : Tick(copy, ms * kMs, {body(here)}).writes) {
            again += w.heal ? 1 : 0;  // (not taken this time: asked once)
        }
    }
    CHECK(again == 1);
}

// Native puppets phase 2 (coop_bomb_share.h): a HANDOVER_ASK for one of the
// spawn sync's own bombs is answered there (with its fuse), not here with the
// time only. Any other unknown id is answered as before.
TEST_CASE("objects: a HANDOVER_ASK for one of the spawn sync's bombs is left to it (native puppets phase 2)") {
    Sync sync;
    Tick(sync, 0, {});
    const proto::ObjectId bomb{proto::ObjectKind::made, 1, 99};
    sync.Receive(proto::HandoverAsk{bomb, 0, 2});
    CHECK(All<proto::HandoverState>(Tick(sync, 100 * kMs, {})).size() == 1);
    CoopBombShare::TheOwnBombs().Note(bomb, true);
    sync.Receive(proto::HandoverAsk{bomb, 0, 2});
    CHECK(All<proto::HandoverState>(Tick(sync, 200 * kMs, {})).empty());
    CoopBombShare::TheOwnBombs().Clear();
}

TEST_CASE("objects: row 149: IsBoss is the real bosses only, their parts are IsBossPart and follow their root") {
    using CoopObjects::BossPartRoot;
    using CoopObjects::IsBoss;
    using CoopObjects::IsBossOrPart;
    using CoopObjects::IsBossPart;
    // The roots of every boss fight stay bosses.
    for (const char* root : {"Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_Dodongo", "Enemy_DungeonBoss_Barinade",
                             "Enemy_DungeonBoss_PhantomGanon", "Enemy_DungeonBoss_Volvagia", "Enemy_DungeonBoss_Morpha",
                             "Enemy_DungeonBoss_BongoBongo", "Enemy_DungeonBoss_Twinrova",
                             "Enemy_KotakeKoumeBattleManager", "Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_Ganon",
                             "Enemy_MiddleBoss_DarkLink", "Enemy_MiddleBoss_BigOcto", "Enemy_DeadHand"}) {
        CAPTURE(root);
        CHECK(IsBoss(root));
        CHECK(IsBossOrPart(root));
        CHECK_FALSE(IsBossPart(root));
    }
    // Their parts are no bosses of their own (King Dodongo's roll centre had its own owner and boss lock).
    for (const char* part : {"Enemy_DungeonBoss_Dodongo_Attention_RollingCenter", "Enemy_DungeonBoss_Dodongo_Attention",
                             "Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo", "Enemy_DungeonBoss_Gohma_Egg",
                             "Enemy_DungeonBoss_Barinade_Arm", "Enemy_DungeonBoss_Barinade_Jellyfish",
                             "Enemy_DungeonBoss_Morpha_Attention_Spin", "Enemy_DungeonBoss_Morpha_Tentacle",
                             "Enemy_DungeonBoss_BongoBongo_LeftHand", "Enemy_DungeonBoss_BongoBongo_RightHand",
                             "Enemy_DungeonBoss_Kotake", "Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Ganon_Crystal",
                             "Enemy_MiddleBoss_BigOcto_Attention"}) {
        CAPTURE(part);
        CHECK_FALSE(IsBoss(part));
        CHECK(IsBossPart(part));
        CHECK(IsBossOrPart(part));  // (the rules every boss actor shares: life, hits, slots)
    }
    // A part not named as a boss (Gohma's larva, a baby Dodongo) is a part, not IsBossOrPart; plain enemies neither.
    CHECK(IsBossPart("Enemy_Gohma_Larva"));
    CHECK_FALSE(IsBossOrPart("Enemy_Gohma_Larva"));
    CHECK_FALSE(IsBossPart("Enemy_Dodongo_Attention"));  // (a plain enemy's part)
    CHECK_FALSE(IsBossPart("Enemy_Dodongo"));
    CHECK_FALSE(IsBossPart("Enemy_DungeonBoss_Dodongo_Attention_RollingCenter_Dictionary"));

    // Its root in a walk: by name, the nearest in reach, else the next root name (Twinrova's witches).
    using coop::protocol::Vec3;
    const std::vector<std::string_view> names{"Enemy_Dodongo", "Enemy_DungeonBoss_Dodongo",
                                              "Enemy_DungeonBoss_Dodongo_Attention_RollingCenter"};
    const std::vector<Vec3> places{Vec3{1, 0, 0}, Vec3{50, 0, 0}, Vec3{0, 0, 0}};
    CHECK(BossPartRoot("Enemy_DungeonBoss_Dodongo_Attention_RollingCenter", places[2], names, places) == 1u);
    CHECK_FALSE(BossPartRoot("Enemy_DungeonBoss_Dodongo", places[1], names, places));  // a root follows none
    CHECK_FALSE(BossPartRoot("Enemy_Dodongo_Attention", places[0], names, places));  // no boss part
    CHECK_FALSE(BossPartRoot("Enemy_DungeonBoss_BongoBongo_LeftHand", places[0], names, places));  // no root here
    const std::vector<std::string_view> witches{"Enemy_DungeonBoss_Twinrova", "Enemy_DungeonBoss_Kotake"};
    const std::vector<Vec3> at{Vec3{0, 0, 0}, Vec3{5, 0, 0}};
    // (issue #150 phase 4: a witch is an own_owner part: no root's owner for her, her orders root is still found)
    CHECK_FALSE(BossPartRoot("Enemy_DungeonBoss_Kotake", at[1], witches, at));
    CHECK(CoopObjects::OrdersRoot("Enemy_DungeonBoss_Kotake", at[1], witches, at) == 0u);
    // Out of reach (a larva far from Gohma): none.
    const std::vector<std::string_view> gohma{"Enemy_DungeonBoss_Gohma", "Enemy_Gohma_Larva"};
    const std::vector<Vec3> far{Vec3{0, 0, 0}, Vec3{500, 0, 0}};
    CHECK_FALSE(BossPartRoot("Enemy_Gohma_Larva", far[1], gohma, far));
}

TEST_CASE("objects: SH5: an own_owner boss part takes no root's owner in the native boss sync (BossPartRoot)") {
    // review-fix-boss-sync-adult1-p1 CHANGES 1: game i owns tentacle i (server part_owner); its native boss entry must
    // say i, not Morpha's owner, or game i runs its own tentacle as a copy while game 1 runs it as owner.
    using coop::protocol::Vec3;
    using CoopObjects::GroupPart;
    using CoopObjects::PartOwnerRoot;
    const std::vector<std::string_view> names{"Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Morpha_Tentacle"};
    const std::vector<Vec3> places{Vec3{0, 0, 0}, Vec3{5, 0, 0}};
    GroupPart rule;
    rule.roots = {"Enemy_DungeonBoss_Morpha"};
    rule.boss = true;
    CHECK(PartOwnerRoot(rule, places[1], names, places) == 0u);  // a plain boss part: its root's owner (row 149)
    rule.own_owner = true;
    CHECK_FALSE(PartOwnerRoot(rule, places[1], names, places));  // own_owner: none, the server's owner holds
    // BossPartRoot is PartOwnerRoot of the part's own rule: every real boss part row agrees.
    for (const std::string_view part : {"Enemy_DungeonBoss_Morpha_Tentacle", "Enemy_DungeonBoss_Dodongo_Attention_RollingCenter",
                                        "Enemy_DungeonBoss_BongoBongo_LeftHand", "Enemy_DungeonBoss_Kotake"}) {
        INFO(part);
        REQUIRE(CoopObjects::IsBossPart(part));
        const GroupPart* own = CoopObjects::PartOf(part);
        REQUIRE(own != nullptr);
        const std::vector<std::string_view> walk{own->roots.front(), part};
        CHECK(CoopObjects::BossPartRoot(part, places[1], walk, places) ==
              PartOwnerRoot(*own, places[1], walk, places));
        CHECK(CoopObjects::BossPartRoot(part, places[1], walk, places).has_value() == !own->own_owner);
    }
}

TEST_CASE("objects: Phase 4: Morpha's tentacle is an own_owner boss part, her Attention actors follow her") {
    // design-boss-sync-adult1 Phase 4 (SH5): the tentacle's group entry carries own_owner, so the server gives it a
    // player of its own; the Attention actors stay plain boss parts with Morpha's owner.
    using CoopObjects::GroupInput;
    using CoopObjects::GroupPart;
    using CoopObjects::GroupsOf;
    const GroupPart* tentacle = CoopObjects::PartOf("Enemy_DungeonBoss_Morpha_Tentacle");
    REQUIRE(tentacle != nullptr);
    CHECK(tentacle->boss);
    CHECK(tentacle->own_owner);
    REQUIRE(tentacle->roots.size() == 1);
    CHECK(tentacle->roots[0] == "Enemy_DungeonBoss_Morpha");
    for (const char* part : {"Enemy_DungeonBoss_Morpha_Attention", "Enemy_DungeonBoss_Morpha_Attention_Spin"}) {
        CAPTURE(part);
        const GroupPart* rule = CoopObjects::PartOf(part);
        REQUIRE(rule != nullptr);
        CHECK(rule->boss);
        CHECK_FALSE(rule->own_owner);
    }
    const proto::ObjectId morpha{proto::ObjectKind::placed, 0, 1};
    const proto::ObjectId attention{proto::ObjectKind::placed, 0, 2};
    const proto::ObjectId t1{proto::ObjectKind::placed, 0, 3};
    const proto::ObjectId t2{proto::ObjectKind::placed, 0, 4};
    const std::vector<GroupInput> walk{{morpha, "Enemy_DungeonBoss_Morpha", {0, 0, 0}},
                                       {attention, "Enemy_DungeonBoss_Morpha_Attention", {1, 0, 0}},
                                       {t1, "Enemy_DungeonBoss_Morpha_Tentacle", {30, 0, 0}},
                                       {t2, "Enemy_DungeonBoss_Morpha_Tentacle", {-30, 0, 0}}};
    const auto groups = GroupsOf(walk);
    std::map<proto::ObjectId, proto::ObjectGroupEntry> by_member;
    for (const auto& e : groups) by_member[e.member] = e;
    REQUIRE(by_member.contains(attention));
    CHECK(by_member[attention].root == morpha);
    CHECK(by_member[attention].flags == proto::object_group::boss);
    for (const auto& t : {t1, t2}) {
        REQUIRE(by_member.contains(t));
        CHECK(by_member[t].root == morpha);  // still in Morpha's group (fight lock, finish, hits on a part move the root)
        CHECK(by_member[t].flags == (proto::object_group::boss | proto::object_group::own_owner));
    }
}

TEST_CASE("objects: bpt-4: Koume and Kotake are own_owner parts of the battle manager, the fused Twinrova a plain one") {
    // design-boss-part-targets phase 4 (issue #150): each sister gets a player of her own from the server; the
    // manager stays the root (its row 222 rule and the orders, S4); the fused Twinrova follows the manager's owner.
    using CoopObjects::GroupInput;
    using CoopObjects::GroupPart;
    using CoopObjects::GroupsOf;
    for (const char* sister : {"Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Kotake"}) {
        CAPTURE(sister);
        const GroupPart* rule = CoopObjects::PartOf(sister);
        REQUIRE(rule != nullptr);
        CHECK(rule->boss);
        CHECK(rule->own_owner);
        REQUIRE(rule->roots.size() == 2);
        CHECK(rule->roots[0] == "Enemy_KotakeKoumeBattleManager");
        CHECK(rule->roots[1] == "Enemy_DungeonBoss_Twinrova");
    }
    const GroupPart* fused = CoopObjects::PartOf("Enemy_DungeonBoss_Twinrova");
    REQUIRE(fused != nullptr);
    CHECK(fused->boss);
    CHECK_FALSE(fused->own_owner);
    CHECK(CoopObjects::PartOf("Enemy_KotakeKoumeBattleManager") == nullptr);  // the root
    CHECK(CoopObjects::IsBattleManager("Enemy_KotakeKoumeBattleManager"));      // orders_root on the server
    const proto::ObjectId manager{proto::ObjectKind::placed, 0, 1};
    const proto::ObjectId koume{proto::ObjectKind::placed, 0, 2};
    const proto::ObjectId kotake{proto::ObjectKind::placed, 0, 3};
    const proto::ObjectId twinrova{proto::ObjectKind::placed, 0, 4};
    const std::uint8_t kOwn = proto::object_group::boss | proto::object_group::own_owner;
    // Stage 1: the manager and both sisters.
    std::vector<GroupInput> walk{{manager, "Enemy_KotakeKoumeBattleManager", {0, 0, 0}},
                                 {koume, "Enemy_DungeonBoss_Koume", {300, 0, 0}},
                                 {kotake, "Enemy_DungeonBoss_Kotake", {-300, 0, 0}}};
    auto groups = GroupsOf(walk);
    std::map<proto::ObjectId, proto::ObjectGroupEntry> by_member;
    for (const auto& e : groups) by_member[e.member] = e;
    REQUIRE(by_member.contains(manager));
    CHECK(by_member[manager] == proto::ObjectGroupEntry{manager, manager, proto::object_group::boss});
    for (const auto& s : {koume, kotake}) {
        REQUIRE(by_member.contains(s));
        CHECK(by_member[s].root == manager);  // still the manager's group (fight lock, finish, orders)
        CHECK(by_member[s].flags == kOwn);
    }
    // The merge: the sisters and (in the game) the manager go, the fused Twinrova comes. With the manager still in
    // the walk she is its plain part (its owner's), without it a root of her own; no own_owner bit either way, so
    // no part owner is left on her (N7).
    walk = {{manager, "Enemy_KotakeKoumeBattleManager", {0, 0, 0}}, {twinrova, "Enemy_DungeonBoss_Twinrova", {5, 0, 0}}};
    groups = GroupsOf(walk);
    by_member.clear();
    for (const auto& e : groups) by_member[e.member] = e;
    REQUIRE(by_member.contains(twinrova));
    CHECK(by_member[twinrova] == proto::ObjectGroupEntry{twinrova, manager, proto::object_group::boss});
    walk = {{twinrova, "Enemy_DungeonBoss_Twinrova", {5, 0, 0}}};
    groups = GroupsOf(walk);
    REQUIRE(groups.size() == 1);
    CHECK(groups[0] == proto::ObjectGroupEntry{twinrova, twinrova, proto::object_group::boss});
}

TEST_CASE("objects: row 149: a boss part never linked sends no boss lock of its own, a root still does") {
    using CoopObjects::GroupInput;
    using CoopObjects::GroupsOf;
    const proto::ObjectId centre{proto::ObjectKind::placed, 0, 8};
    const proto::ObjectId twinrova{proto::ObjectKind::placed, 0, 9};
    // King Dodongo not in this walk: his roll centre sends nothing (no group lock of its own).
    const std::vector<GroupInput> walk{{centre, "Enemy_DungeonBoss_Dodongo_Attention_RollingCenter", {0, 0, 0}},
                                       {twinrova, "Enemy_DungeonBoss_Twinrova", {0, 0, 0}}};
    const auto groups = GroupsOf(walk);
    REQUIRE(groups.size() == 1);
    CHECK(groups[0].member == twinrova);  // Twinrova, a part with no battle manager here, keeps its own boss lock
    CHECK(groups[0].flags == proto::object_group::boss);
}

// Row 138(8) (coop_sensor_claim.h): Jabu-Jabu's mouth opens from his own sensor of OUR Link only, and he is
// shared as a townsperson copy, so the owner's closed mouth was put over the mouth of a player standing at it.
namespace {

CoopLogicProbe::Plug InputNamed(std::string_view name, std::uint8_t value, std::uint8_t type = 0) {
    CoopLogicProbe::Plug p;
    p.key = proto::flag_hash(name) ^ 7u;
    p.type = type;
    p.value = value;
    return p;
}

Seen Jabu(std::optional<bool> in_area, float x = 5.0f) {
    Seen s = Acting(0x100, 0x11, 100, x, "Wait", "Npc_JabuJabu");
    s.sensor_in_area = in_area;
    return s;
}

// Ticks every 66 ms from `from` to `to` (ms) with Jabu's input as given; the presence flags last sent for him
// (OBJECT_PRESENT goes on a change or every kPresentEveryUs, so they carry over from an earlier run).
std::map<const Sync*, std::uint8_t> jabu_flags;
std::optional<std::uint8_t> RunJabu(Sync& sync, std::uint64_t from, std::uint64_t to, std::optional<bool> in_area,
                                    std::optional<std::uint8_t> owner_samples = std::nullopt) {
    for (std::uint64_t t = from; t <= to; t += 66) {
        if (owner_samples) {
            sync.Receive(OwnerSample(*sync.IdOf(0x100), *owner_samples, t * kMs, 5.0f, 100, "Wait"));
        }
        for (const auto& p : All<proto::ObjectPresent>(Tick(sync, t * kMs, {Jabu(in_area)}))) {
            jabu_flags[&sync] = p.objects[0].flags;
        }
    }
    const auto it = jabu_flags.find(&sync);
    return it == jabu_flags.end() ? std::nullopt : std::optional<std::uint8_t>(it->second);
}

}  // namespace

TEST_CASE("sensor claim: Jabu's area inputs read 1 mean our Link is in his area (row 138(8))") {
    using CoopSensorClaim::InArea;
    CHECK(InArea({InputNamed("IsInOpenMouthArea", 1)}) == true);
    CHECK(InArea({InputNamed("IsInOpenMouthArea", 0), InputNamed("IsInKeepOpenMouthArea", 1)}) == true);
    CHECK(InArea({InputNamed("IsInOpenMouthArea", 0), InputNamed("IsInKeepOpenMouthArea", 0)}) == false);
    CHECK(InArea({InputNamed("IsInChaseArea", 1)}) == true);
    CHECK(InArea({InputNamed("IsInLightArea", 1)}) == true);
    CHECK_FALSE(InArea({InputNamed("Logic_Create", 1)}).has_value());       // each player's own (not listed)
    CHECK_FALSE(InArea({InputNamed("IsInOpenMouthArea", 1, CoopLogicProbe::kBool)}).has_value());  // an output
    CoopLogicProbe::Plug unread = InputNamed("IsInOpenMouthArea", 1);
    unread.value.reset();
    CHECK_FALSE(InArea({unread}).has_value());
    CHECK_FALSE(InArea({}).has_value());
    CHECK(CoopSensorClaim::Kind("Npc_JabuJabu"));
    CHECK(CoopSensorClaim::Kind("Animal_Shark"));
    CHECK_FALSE(CoopSensorClaim::Kind("Enemy_Tektite_Blue"));  // the chase rule (issue 101) has enemies
    CHECK_FALSE(CoopSensorClaim::Kind("Obj_GanonCastle_CastleGate_A_01"));  // not shared: each game's own
}

TEST_CASE("sensor claim: our Link at another player's Jabu claims him, and his owner's mouth waits (row 138(8))") {
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    jabu_flags.erase(&sync);
    RunJabu(sync, 0, 0, false);
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);  // P2's Link is away from the mouth: its Jabu keeps it shut

    // Our Link is not at the mouth: P2's Jabu is put on ours as before.
    auto flags = RunJabu(sync, 10, 700, false, 2);
    REQUIRE(flags);
    CHECK((*flags & kTargeting) == 0);
    CHECK_FALSE(sync.EventPartner(0x100, 700 * kMs));
    CHECK(sync.AreaClaims(700 * kMs) == 0);

    // Our Link walks into the mouth area: his own input reads 1. Claimed: the server hands him to us, and
    // P2's closed mouth is not put on ours meanwhile (our game's own AI opens it).
    flags = RunJabu(sync, 766, 1500, true, 2);
    REQUIRE(flags);
    CHECK((*flags & kTargeting) != 0);
    CHECK(sync.AreaClaim(0x100, 1500 * kMs));
    CHECK(sync.EventPartner(0x100, 1500 * kMs));
    CHECK(sync.AreaClaims(1500 * kMs) == 1);
    CHECK(sync.EventPartners(1500 * kMs) == 0);  // no event: the event log's count is not this

    // The server gives him to us (P1): still claimed while we stay, so the server holds him as a fight.
    Own(sync, id, 1, 1);
    flags = RunJabu(sync, 1566, 3000, true);
    REQUIRE(flags);
    CHECK((*flags & kTargeting) != 0);
    CHECK(sync.OwnerAt(0x100) == 1);

    // Our Link leaves: kSensorKeepUs later the claim drops and the normal owner rules come back.
    flags = RunJabu(sync, 3066, 3066 + Sync::kSensorKeepUs / 1000 + 200, false);
    REQUIRE(flags);
    CHECK((*flags & kTargeting) == 0);
    CHECK_FALSE(sync.AreaClaim(0x100, (3066 + Sync::kSensorKeepUs / 1000 + 200) * kMs));
}

// Row 711 (rca-npc-no-talk-guest-0142): a sitting Goron another player owns, whose own AI here sits in its threat
// reaction under the owner's 'Rest' (the Mover's alias), gave our Link no Talk prompt. Our Link at it claims it.
namespace {

// The presence flags last sent (OBJECT_PRESENT goes on a change or every kPresentEveryUs: they carry over).
std::map<const Sync*, std::uint8_t> goron_flags;
std::optional<std::uint8_t> RunGoron(Sync& sync, std::uint64_t from, std::uint64_t to, float x,
                                     std::optional<std::uint8_t> owner = std::nullopt, bool owner_event = false,
                                     const std::string& owner_anim = "Rest") {
    for (std::uint64_t t = from; t <= to; t += 66) {
        if (owner) {
            auto sample = OwnerSample(*sync.IdOf(0x100), *owner, t * kMs, x, 100, owner_anim);
            if (owner_event) sample.state.state = proto::object_state::in_event;
            sync.Receive(sample);
        }
        for (const auto& p :
             All<proto::ObjectPresent>(Tick(sync, t * kMs, {Acting(0x100, 0x11, 100, x, "GuardHitWait",
                                                                   "Npc_Goron_003_Child")}))) {
            goron_flags[&sync] = p.objects[0].flags;
        }
    }
    const auto it = goron_flags.find(&sync);
    return it == goron_flags.end() ? std::nullopt : std::optional<std::uint8_t>(it->second);
}

}  // namespace

TEST_CASE("talk claim: our Link at another player's townsperson claims it for our own AI (row 711)") {
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    goron_flags.erase(&sync);
    RunGoron(sync, 0, 0, 6.0f);
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    (void)sync.TakeTalkNotes();

    // Beyond kTalkClaimM: P2's Goron is put on ours as before, nothing claimed.
    RunGoron(sync, 10, 700, 6.0f, 2);
    CHECK_FALSE(sync.TalkClaim(0x100, 700 * kMs));
    CHECK_FALSE(sync.EventPartner(0x100, 700 * kMs));
    CHECK(sync.TakeTalkNotes().empty());

    // P2 talks to it (its event binds it): never claimed away from that talk.
    RunGoron(sync, 766, 1500, 2.0f, 2, true);
    CHECK_FALSE(sync.TalkClaim(0x100, 1500 * kMs));
    CHECK(sync.TakeTalkNotes().empty());

    // P2 carries it (its own carry, 'Lifted' in its samples) past our Link: never taken from its hands.
    RunGoron(sync, 1566, 1566 + Sync::kEventKeepUs / 1000 + 200, 2.0f, 2, false, "Lifted");
    CHECK_FALSE(sync.TalkClaim(0x100, (1566 + Sync::kEventKeepUs / 1000 + 200) * kMs));
    CHECK(sync.TakeTalkNotes().empty());

    // Our Link walks up to it (P2's talk over): claimed, the owner's 'Rest' is not put on it, one note for the log.
    const std::uint64_t free_at = 1566 + Sync::kEventKeepUs / 1000 + 266;
    auto flags = RunGoron(sync, free_at, free_at + 700, 2.0f, 2);
    REQUIRE(flags);
    CHECK((*flags & kTargeting) != 0);
    CHECK(sync.TalkClaim(0x100, (free_at + 700) * kMs));
    CHECK(sync.EventPartner(0x100, (free_at + 700) * kMs));
    const auto notes = sync.TakeTalkNotes();
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].name == "Npc_Goron_003_Child");
    CHECK(notes[0].owner == 2);
    CHECK(notes[0].own == "GuardHitWait");
    CHECK(notes[0].shown == "Rest");

    // Handed to us: held while we stay (a fight to the server), no new note.
    Own(sync, id, 1, 1);
    flags = RunGoron(sync, free_at + 766, free_at + 2000, 2.0f);
    REQUIRE(flags);
    CHECK((*flags & kTargeting) != 0);
    CHECK(sync.TakeTalkNotes().empty());

    // Our Link walks away: kTalkKeepUs later the claim drops.
    const std::uint64_t gone = free_at + 2066 + Sync::kTalkKeepUs / 1000 + 700;
    flags = RunGoron(sync, free_at + 2066, gone, 6.0f);
    REQUIRE(flags);
    CHECK((*flags & kTargeting) == 0);
    CHECK_FALSE(sync.TalkClaim(0x100, gone * kMs));
}

TEST_CASE("talk claim: a guard or an enemy is not a townsperson (row 711)") {
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    for (std::uint64_t t = 0; t <= 700; t += 66) {
        Tick(sync, t * kMs, {Acting(0x100, 0x11, 1, 1.0f, "Wait", "Enemy_Dekubaba")});
    }
    CHECK_FALSE(sync.TalkClaim(0x100, 700 * kMs));
}

TEST_CASE("sensor claim: no claim without the input, for a walk that missed him, or when it never read 1 (row 138(8))") {
    {
        // A townsperson with none of the inputs (nullopt) is never claimed by area.
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        jabu_flags.erase(&sync);
        RunJabu(sync, 0, 0, std::nullopt);
        Own(sync, *sync.IdOf(0x100), 2);
        const auto flags = RunJabu(sync, 10, 1500, std::nullopt, 2);
        REQUIRE(flags);
        CHECK((*flags & kTargeting) == 0);
        CHECK(sync.AreaClaims(1500 * kMs) == 0);
    }
    {
        // The input read 1 once, then the walks stop seeing him: no claim from the stale read.
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        jabu_flags.erase(&sync);
        RunJabu(sync, 0, 0, true);
        Own(sync, *sync.IdOf(0x100), 2);
        Tick(sync, 10 * kMs, {Jabu(true)});
        CHECK(sync.AreaClaim(0x100, 10 * kMs));
        for (std::uint64_t t = 76; t <= 76 + Sync::kSensorKeepUs / 1000 + 200; t += 66) {
            Tick(sync, t * kMs, {});
        }
        CHECK_FALSE(sync.AreaClaim(0x100, (76 + Sync::kSensorKeepUs / 1000 + 200) * kMs));
    }
}

TEST_CASE("carry claim: a Cucco our Link lifts is claimed, one its owner carries is not (row 138(8))") {
    CHECK(CoopSensorClaim::Carried("Lifted"));
    CHECK_FALSE(CoopSensorClaim::Carried("Wait"));
    // Row 304: child Ruto's carry (her AS command and its states).
    CHECK(CoopSensorClaim::Carried("Act_LiftRest"));
    CHECK(CoopSensorClaim::Carried("Act_LiftRest_Wait"));
    CHECK(CoopSensorClaim::Carried("Act_LiftRest_Ed"));
    CHECK_FALSE(CoopSensorClaim::Carried("Act_LiftRestX"));
    CHECK_FALSE(CoopSensorClaim::Carried("Crouch"));
    // A Cucco owned by P2. `ours` is our copy's own AS command, `theirs` the owner's in its samples.
    auto run = [](const std::string& ours, const std::string& theirs) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Acting(0x200, 0x22, 1, 1.0f, "Wait", "Animal_Cucco")});
        const proto::ObjectId id = *sync.IdOf(0x200);
        Own(sync, id, 2);
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 10; t <= 1000; t += 66) {
            sync.Receive(OwnerSample(id, 2, t * kMs, 1.0f, 1, theirs));
            for (const auto& p : All<proto::ObjectPresent>(
                     Tick(sync, t * kMs, {Acting(0x200, 0x22, 1, 1.0f, ours, "Animal_Cucco")}))) {
                flags = p.objects[0].flags;
            }
        }
        const bool claimed = sync.AreaClaim(0x200, 1000 * kMs);
        CHECK(claimed == sync.EventPartner(0x200, 1000 * kMs));
        CHECK(claimed == (flags && (*flags & kTargeting) != 0));
        // Row 306: held here, said so: the server hands it over at once (Session::carry_owner).
        CHECK(claimed == (flags && (*flags & proto::object_presence::grabbed_here) != 0));
        return claimed;
    };
    CHECK(run("Lifted", "Wait"));         // our Link carries it: ours, the owner's motion waits
    CHECK_FALSE(run("Lifted", "Lifted"));  // the owner carries it: its Lifted on our copy, it stays theirs
    CHECK_FALSE(run("Wait", "Wait"));      // nobody carries it
}

TEST_CASE("a Like Like that holds our Link is said held here, one that does not is not") {
    auto run = [](std::uint64_t holder) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(sync, 0, {Acting(0x200, 0x22, 4, 1.0f, "Wait", "Enemy_LikeLike")});
        const proto::ObjectId id = *sync.IdOf(0x200);
        Own(sync, id, 2);
        sync.SetHolder(holder);
        std::uint8_t flags = 0;
        for (std::uint64_t t = 10; t <= 1000; t += 66) {
            sync.Receive(OwnerSample(id, 2, t * kMs, 1.0f, 4, "Wait"));
            for (const auto& p : All<proto::ObjectPresent>(
                     Tick(sync, t * kMs, {Acting(0x200, 0x22, 4, 1.0f, "Wait", "Enemy_LikeLike")}))) {
                flags = p.objects[0].flags;
            }
        }
        return (flags & proto::object_presence::grabbed_here) != 0;
    };
    CHECK(run(0x200));
    CHECK_FALSE(run(0));
    CHECK_FALSE(run(0x300));  // another one holds us
}

TEST_CASE("carry claim: child Ruto our Link carries is ours, the owner's Crouch stays off her (row 304, #64)") {
    // Shared Ruto owned by P2. `ours`: our copy's own AS command; `theirs`: the owner's in its samples.
    auto run = [](const std::string& ours, const std::string& theirs) {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        // 5 m: beyond Sync::kTalkClaimM (row 711's talk claim has its own test); the carry is read from the AS alone.
        Tick(sync, 0, {Acting(0x300, 0x33, 1, 5.0f, "Wait", "Npc_Zora_Ruto_Child_001")});
        const proto::ObjectId id = *sync.IdOf(0x300);
        Own(sync, id, 2);
        std::optional<std::uint8_t> flags;
        for (std::uint64_t t = 10; t <= 1000; t += 66) {
            sync.Receive(OwnerSample(id, 2, t * kMs, 5.0f, 1, theirs));
            for (const auto& p : All<proto::ObjectPresent>(
                     Tick(sync, t * kMs, {Acting(0x300, 0x33, 1, 5.0f, ours, "Npc_Zora_Ruto_Child_001")}))) {
                flags = p.objects[0].flags;
            }
        }
        const bool claimed = sync.AreaClaim(0x300, 1000 * kMs);
        CHECK(claimed == sync.EventPartner(0x300, 1000 * kMs));  // the owner's motion (#64's Crouch) waits
        CHECK(claimed == (flags && (*flags & kTargeting) != 0));  // the server hands her to us
        CHECK(claimed == (flags && (*flags & proto::object_presence::grabbed_here) != 0));  // at once (row 306)
        return claimed;
    };
    CHECK(run("Act_LiftRest", "Crouch"));              // #64: we carry her, the owner's Crouch is not put on her
    CHECK(run("Act_LiftRest", "Wait"));
    CHECK_FALSE(run("Act_LiftRest", "Act_LiftRest"));  // the owner carries her: she stays theirs
    CHECK_FALSE(run("Wait", "Crouch"));                // nobody here carries her
}

TEST_CASE("objects: a Floormaster at life 0 is split, its death is its whole brood's (row 172)") {
    using CoopObjects::PartOf;
    using CoopObjects::SplitsAtZero;
    // The brood follows its maker (one owner, one hand-over).
    REQUIRE(PartOf("Enemy_Floormaster_Little") != nullptr);
    CHECK(std::string(PartOf("Enemy_Floormaster_Little")->roots.front()) == "Enemy_Floormaster");
    CHECK_FALSE(PartOf("Enemy_Floormaster_Little")->boss);
    REQUIRE(PartOf("Enemy_Floormaster_Little_Truth") != nullptr);
    CHECK(std::string(PartOf("Enemy_Floormaster_Little_Truth")->roots.front()) == "Enemy_Floormaster_Truth");
    REQUIRE(PartOf("Enemy_Leever") != nullptr);
    CHECK(std::string(PartOf("Enemy_Leever")->roots.front()) == "Enemy_Leever_Big");
    CHECK(PartOf("Enemy_Floormaster") == nullptr);
    CHECK(PartOf("Enemy_Wallmaster") == nullptr);
    CHECK(SplitsAtZero("Enemy_Floormaster"));
    CHECK(SplitsAtZero("Enemy_Floormaster_Truth"));
    CHECK_FALSE(SplitsAtZero("Enemy_Floormaster_Little"));
    CHECK_FALSE(SplitsAtZero("Enemy_Stalchild"));

    const auto brood = [](std::int32_t master_life, std::int32_t little_life) {
        return std::vector<Seen>{Enemy(0x100, 0x11, master_life, 0.0f, "Enemy_Floormaster"),
                                 Enemy(0x200, 0x22, little_life, 2.0f, "Enemy_Floormaster_Little"),
                                 Enemy(0x300, 0x33, little_life, 3.0f, "Enemy_Floormaster_Little"),
                                 Enemy(0x400, 0x44, little_life, 4.0f, "Enemy_Floormaster_Little")};
    };
    const auto deads = [](Sync& sync, std::uint64_t from) {
        std::vector<proto::ObjectRemove> out;
        for (const std::uint64_t t : {from, from + 40, from + 80, from + 1100}) {
            for (const auto& r : All<proto::ObjectRemove>(Tick(sync, t * kMs, {}))) {
                if (r.reason == proto::RemoveReason::dead) out.push_back(r);
            }
        }
        return out;
    };
    const auto owned = [&brood](Sync& sync) {
        // The groups link the Littles to it, sent with the first walk's presence (a later walk
        // with the same groups and presence sends none; it keeps the links).
        const auto groups = All<proto::ObjectGroup>(Tick(sync, 0, brood(4, 2)));
        for (const std::uint64_t a : {0x100, 0x200, 0x300, 0x400}) Own(sync, *sync.IdOf(a), 1);
        Tick(sync, 10 * kMs, brood(4, 2));
        REQUIRE_FALSE(groups.empty());
        std::size_t linked = 0;
        for (const auto& e : groups.back().entries) {
            if (e.root == *sync.IdOf(0x100) && e.member != e.root) ++linked;
        }
        CHECK(linked == 3);
    };

    // Split (its life 0, the Littles out and alive), then the room goes (a player died: Game Over): no kill.
    {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        owned(sync);
        Tick(sync, 20 * kMs, brood(0, 2));
        CHECK(deads(sync, 30).empty());
    }
    // Every Little killed, then the Floormaster goes at 0: one death for it too.
    {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        owned(sync);
        Tick(sync, 20 * kMs, brood(0, 0));
        const auto removes = deads(sync, 30);
        CHECK(removes.size() == 4);
        CHECK(std::any_of(removes.begin(), removes.end(),
                          [](const proto::ObjectRemove& r) { return r.id.value == 0x11; }));
    }
    const auto root_dead = [](const std::vector<proto::ObjectRemove>& removes) {
        return std::count_if(removes.begin(), removes.end(),
                             [](const proto::ObjectRemove& r) { return r.id.value == 0x11; });
    };
    // A Little not killed in time grows it back (it and its siblings leave alive, its life comes back). The
    // next split's Littles all die, then it goes at 0: one death (the brood is the split's, not the visit's).
    {
        Sync sync;
        sync.SetDeleteEvents(true);
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        owned(sync);
        Tick(sync, 20 * kMs, brood(0, 2));
        const std::vector<Seen> regrown{Enemy(0x100, 0x11, 4, 0.0f, "Enemy_Floormaster")};
        for (const std::uint64_t t : {30, 40, 50}) {
            CHECK(root_dead(All<proto::ObjectRemove>(Tick(sync, t * kMs, regrown))) == 0);
        }
        const auto second = [](std::int32_t little_life) {
            return std::vector<Seen>{Enemy(0x100, 0x11, 0, 0.0f, "Enemy_Floormaster"),
                                     Enemy(0x500, 0x55, little_life, 2.0f, "Enemy_Floormaster_Little"),
                                     Enemy(0x600, 0x66, little_life, 3.0f, "Enemy_Floormaster_Little"),
                                     Enemy(0x700, 0x77, little_life, 4.0f, "Enemy_Floormaster_Little")};
        };
        Tick(sync, 60 * kMs, second(2));
        Tick(sync, 70 * kMs, second(0));
        CHECK(root_dead(deads(sync, 80)) == 1);
    }
    // The same, but the second split's Littles leave alive (a player's Game Over): still no kill.
    {
        Sync sync;
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        owned(sync);
        Tick(sync, 20 * kMs, brood(0, 0));
        Tick(sync, 30 * kMs, {Enemy(0x100, 0x11, 4, 0.0f, "Enemy_Floormaster")});
        Tick(sync, 40 * kMs, brood(0, 2));
        CHECK(root_dead(deads(sync, 50)) == 0);
    }
    // The hidden Floormaster leaves the walk at 0 before its Littles: away (no kill), then dead once they die.
    {
        Sync sync;
        sync.SetDeleteEvents(true);  // (the game's delete requests are read: an actor off the walk is away)
        sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        owned(sync);
        Tick(sync, 20 * kMs, brood(0, 2));
        const auto littles = [](std::int32_t life) {
            return std::vector<Seen>{Enemy(0x200, 0x22, life, 2.0f, "Enemy_Floormaster_Little"),
                                     Enemy(0x300, 0x33, life, 3.0f, "Enemy_Floormaster_Little"),
                                     Enemy(0x400, 0x44, life, 4.0f, "Enemy_Floormaster_Little")};
        };
        for (const std::uint64_t t : {30, 40, 50, 60}) {
            CHECK(root_dead(All<proto::ObjectRemove>(Tick(sync, t * kMs, littles(2)))) == 0);
        }
        Tick(sync, 70 * kMs, littles(0));
        CHECK(root_dead(deads(sync, 80)) == 1);
    }
}

// Row 175/176 (run 20261119-233327): our own Amy vanished in her fight for longer than kAwayKeepUs (off the walk,
// no delete request), was told gone, the server gave her to player 2 and named her to us again: our encounter rule
// made a second Amy next to our own.
TEST_CASE("objects: an enemy of ours only off the walk gets no encounter copy when its new owner names it") {
    constexpr std::uint64_t kHash = 0x0990b181d8f4b622ULL;
    const std::string kAmy = "Enemy_Poe_Amy";
    const proto::ObjectId id{proto::ObjectKind::placed, 0, kHash};
    Sync a;
    a.SetDeleteEvents(true);
    a.SetPlayer(proto::Vec3{25.0f, 0.0f, 0.0f});
    const std::vector<Seen> amy = {Enemy(0x100, kHash, 12, 23.0f, kAmy)};
    Tick(a, 0, amy, 1);
    Own(a, id, 1);
    Tick(a, 10 * kMs, amy, 1);
    // She vanishes: away, then left after kAwayKeepUs.
    Tick(a, 100 * kMs, {}, 1);
    Tick(a, 200 * kMs, {}, 1);
    Tick(a, 300 * kMs + Sync::kAwayKeepUs, {}, 1);
    CHECK(a.AwayCount() == 0);
    CHECK(a.StillOursCount() == 1);
    // Player 2 owns her now and names her to us.
    Own(a, id, 2, 1);
    proto::ObjectSpawn named;
    named.player_number = 2;
    named.id = id;
    named.actor = kAmy;
    named.state.position = proto::Vec3{23.0f, 0.0f, 0.0f};
    a.Receive(named);
    const auto heard = [&] {
        proto::ObjectSample smp;
        smp.player_number = 2;
        smp.id = id;
        smp.epoch = 1;
        smp.state.position = proto::Vec3{23.0f, 0.0f, 0.0f};
        a.Receive(smp);
    };
    std::uint64_t t = 400 * kMs + Sync::kAwayKeepUs;
    for (int i = 0; i < 8; ++i, t += 500 * kMs) {
        heard();
        Tick(a, t, {}, 1);
    }
    CHECK(a.Creates().empty());  // ours is still in our game
    // She comes back: ours takes the id again (a copy of player 2's now), still no second one.
    heard();
    Tick(a, t, amy, 1);
    CHECK(*a.IdOf(0x100) == id);
    CHECK(a.StillOursCount() == 0);
    CHECK(a.Creates().empty());

    // Our game deleted her while off the walk: she is really gone here, so the owner's one is copied.
    Sync b;
    b.SetDeleteEvents(true);
    b.SetPlayer(proto::Vec3{25.0f, 0.0f, 0.0f});
    Tick(b, 0, amy, 1);
    Own(b, id, 1);
    Tick(b, 10 * kMs, amy, 1);
    Tick(b, 100 * kMs, {}, 1);
    Tick(b, 200 * kMs, {}, 1);
    Tick(b, 300 * kMs + Sync::kAwayKeepUs, {}, 1);
    REQUIRE(b.StillOursCount() == 1);
    b.GameDeleted(0x100, 350 * kMs + Sync::kAwayKeepUs);
    CHECK(b.StillOursCount() == 0);
    Own(b, id, 2, 1);
    b.Receive(named);
    t = 400 * kMs + Sync::kAwayKeepUs;
    for (int i = 0; i < 8; ++i, t += 500 * kMs) {
        proto::ObjectSample smp;
        smp.player_number = 2;
        smp.id = id;
        smp.epoch = 1;
        smp.state.position = proto::Vec3{23.0f, 0.0f, 0.0f};
        b.Receive(smp);
        Tick(b, t, {}, 1);
    }
    REQUIRE(b.Creates().size() == 1);
    CHECK(b.Creates()[0].name == kAmy);
}

TEST_CASE("objects: a Floormaster's Littles are shared by the game that split it, the others make them (row 172)") {
    using CoopObjects::IsSplitPart;
    const std::string master = "Enemy_Floormaster";
    const std::string little = "Enemy_Floormaster_Little";
    CHECK(IsSplitPart(little));
    CHECK(IsSplitPart("Enemy_Floormaster_Little_Truth"));
    CHECK_FALSE(IsSplitPart(master));
    CHECK_FALSE(IsSplitPart("Enemy_Stalchild"));
    CHECK_FALSE(CoopObjects::IsLateEncounter(little));  // never an encounter of its own

    // Its Littles, as the game makes them: no placement hash.
    const auto littles = [&](std::uint64_t base, float x) {
        return std::vector<Seen>{Enemy(base, ~0ULL, 2, x, little), Enemy(base + 0x10, ~0ULL, 2, x + 1.0f, little),
                                 Enemy(base + 0x20, ~0ULL, 2, x + 2.0f, little)};
    };
    const auto with = [](Seen root, std::vector<Seen> more) {
        more.insert(more.begin(), root);
        return more;
    };
    const auto split = [&](Sync& sync, std::uint8_t self, std::uint64_t base, float x) {
        Seen root = Enemy(base, 0x11, 4, 0.0f, master);
        Tick(sync, 0, {root}, self);
        Own(sync, *sync.IdOf(base), 1);
        Tick(sync, 10 * kMs, {root}, self);
        root.life = proto::ObjectLife{0, 2};
        return All<proto::ObjectSpawn>(Tick(sync, 20 * kMs, with(root, littles(base + 0x100, x)), self));
    };

    // A (player 1) owns the Floormaster and splits it: its three Littles go out as made ids.
    Sync a;
    const std::vector<proto::ObjectSpawn> from_a = split(a, 1, 0x1000, 2.0f);
    REQUIRE(from_a.size() == 3);
    for (const auto& s : from_a) {
        CHECK(s.id.kind == proto::ObjectKind::made);
        CHECK(s.id.maker == 1);
        CHECK(s.actor == little);
    }
    CHECK(a.Removes().empty());

    // B (player 2) has only the copy (held at life 1): A's Littles are made here, A's to own.
    Sync b;
    Seen root_b = Enemy(0x2000, 0x11, 1, 0.0f, master);
    Tick(b, 0, {root_b}, 2);
    Own(b, *b.IdOf(0x2000), 1);
    for (const auto& s : from_a) b.Receive(s);
    Tick(b, 30 * kMs, {root_b}, 2);
    const auto creates = b.Creates();
    CHECK(creates.size() == 3);
    CHECK(std::all_of(creates.begin(), creates.end(), [&](const auto& c) { return c.name == little; }));
    CHECK(b.OwnerOf(from_a[0].id) == 1);
    // B's own copy then takes a kill and splits too (run 020142): A's brood is the one, B's own are deleted.
    root_b.life = proto::ObjectLife{0, 2};
    const Step late = Tick(b, 5000 * kMs, with(root_b, littles(0x2100, 12.0f)), 2);
    CHECK(All<proto::ObjectSpawn>(late).empty());
    const auto removes_b = b.Removes();
    for (const std::uint64_t own : {0x2100, 0x2110, 0x2120}) {
        CHECK(std::find(removes_b.begin(), removes_b.end(), own) != removes_b.end());
    }

    // Two games split it at once (each shared its own): the lower number's brood stays.
    Sync c;  // player 2
    const std::vector<proto::ObjectSpawn> from_c = split(c, 2, 0x3000, 2.5f);
    REQUIRE(from_c.size() == 3);
    for (const auto& s : from_c) a.Receive(s);
    const Step a_after = Tick(a, 40 * kMs, with(Enemy(0x1000, 0x11, 0, 0.0f, master), littles(0x1100, 2.0f)), 1);
    CHECK(All<proto::ObjectRemove>(a_after).empty());  // A keeps its own
    CHECK(a.Creates().empty());                          // and makes none of player 2's
    for (const auto& s : from_a) c.Receive(s);
    const Step c_after = Tick(c, 40 * kMs, with(Enemy(0x3000, 0x11, 0, 0.0f, master), littles(0x3100, 2.5f)), 2);
    const auto gone = All<proto::ObjectRemove>(c_after);
    REQUIRE(gone.size() == 3);
    for (const auto& r : gone) {
        CHECK(r.reason == proto::RemoveReason::gone);
        CHECK(r.id.maker == 2);
    }
    // design-copy-giveup-retry-0141 phase 2: past kCreateWaitUs, while the director still makes A's copies (retrying
    // a failed create), ours near them are not judged yet.
    {
        std::set<std::uint64_t> making;
        for (const auto& e : c.Creates()) making.insert(e.key);
        c.SetBeingMade(making);
        Tick(c, 3900 * kMs, with(Enemy(0x3000, 0x11, 0, 0.0f, master), littles(0x3100, 2.5f)), 2);
        const auto held = c.Removes();
        for (const std::uint64_t own : {0x3100, 0x3110, 0x3120}) {
            CHECK(std::find(held.begin(), held.end(), own) == held.end());
        }
        c.SetBeingMade({});
    }
    // Seen again: a copy of A's being made is near (it may be one of ours being bound): waited for, then deleted.
    Tick(c, 4000 * kMs, with(Enemy(0x3000, 0x11, 0, 0.0f, master), littles(0x3100, 2.5f)), 2);
    const auto removes_c = c.Removes();
    for (const std::uint64_t own : {0x3100, 0x3110, 0x3120}) {
        CHECK(std::find(removes_c.begin(), removes_c.end(), own) != removes_c.end());
    }
    CHECK(c.Creates().size() == 3);  // A's
}

TEST_CASE("objects: row 178, a boss copy keeps its place in the room when its owner's boss falls out of it") {
    // The Forest playtest: Phantom Ganon fell ~3 km in his owner's game; our copy followed, so after the hand-over
    // (a down, then 'left') nobody had him in the room.
    for (const char* name : {"Enemy_DungeonBoss_PhantomGanon", "Enemy_Stalchild"}) {
        CAPTURE(name);
        const bool boss = std::string_view(name) == "Enemy_DungeonBoss_PhantomGanon";
        Sync sync;
        Seen e = Enemy(0x100, 0x11, 2, 0.0f, name);
        e.position = {0.0f, 50.0f, 0.0f};
        Tick(sync, 0, {e});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 2);
        const auto sample = [&](std::uint64_t t, float y) {
            proto::ObjectSample s;
            s.player_number = 2;
            s.id = id;
            s.state.time = {t, 0};
            s.state.position = proto::Vec3{0.0f, y, 0.0f};
            s.state.rotation = proto::Quat{0, 0, 0, 1};
            sync.Receive(s);
        };
        std::vector<CoopObjects::PoseWrite> poses;
        // A dive within its room (35 m down): followed.
        sample(1000 * kMs, 50.0f - Sync::kBossFallBelowStartM + 5.0f);
        Tick(sync, 1100 * kMs, {e});
        sync.Poses(1200 * kMs, poses);
        REQUIRE(poses.size() == 1);
        // Out of its room: a boss copy is not put there; a plain enemy is (its own rules).
        sample(1300 * kMs, -3000.0f);
        Tick(sync, 1400 * kMs, {e});
        poses.clear();
        sync.Poses(1500 * kMs, poses);
        CHECK(poses.size() == (boss ? 0u : 1u));
        // Back up: followed again.
        sample(1600 * kMs, 50.0f);
        Tick(sync, 1700 * kMs, {e});
        poses.clear();
        sync.Poses(1800 * kMs, poses);
        REQUIRE(poses.size() == 1);
        CHECK(poses[0].position[1] == doctest::Approx(50.0f));
    }
}

TEST_CASE("objects: row 178, the copies' fall line is the owner's fall guard's") {
    CHECK(Sync::kBossFallBelowStartM == CoopBossNative::Table::kFallBelowStart);
    CHECK(CoopObjects::IsBoss("Enemy_DungeonBoss_PhantomGanon"));
    CHECK(CoopObjects::IsBoss("Enemy_MiddleBoss_Poe_Meg"));
    CHECK_FALSE(CoopObjects::IsBoss("Enemy_DungeonBoss_BongoBongo_LeftHand"));  // a part follows its root
}

// Player report 200 (Gerudo Fortress): the other player beat the jail guard while we were in the outdoor prison;
// our copy of their guard died with them and our game ran its own defeat event, which warped our Link into the
// cell's room below (under the map). A copy of another game's encounter now never dies by its own death here, near
// or far: its owner's kill deletes it (outside a dungeon).
TEST_CASE("objects: report 200, a copy of another game's encounter goes without a death when its owner kills it") {
    using CoopObjects::CopyGoesWithoutDeath;
    CHECK(CopyGoesWithoutDeath("Enemy_MiddleBoss_GerudoThief", false));
    CHECK(CopyGoesWithoutDeath("Enemy_MiddleBoss_GerudoThief_04", false));
    CHECK(CopyGoesWithoutDeath("Enemy_Wolfos", false));
    CHECK_FALSE(CopyGoesWithoutDeath("Enemy_MiddleBoss_GerudoThief", true));  // a dungeon: as before
    CHECK_FALSE(CopyGoesWithoutDeath("Enemy_DungeonBoss_Gohma", false));      // a boss: the boss sync's
    CHECK_FALSE(CopyGoesWithoutDeath("Enemy_Skulltula_Gold", false));         // announced, not an encounter

    constexpr const char* kGuard = "Enemy_MiddleBoss_GerudoThief";
    const proto::ObjectId id{proto::ObjectKind::placed, 0, 0x5a17c0de0b1e0200ULL};
    proto::ObjectSpawn relayed;
    relayed.player_number = 1;
    relayed.id = id;
    relayed.actor = kGuard;
    relayed.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
    const auto copy_of_theirs = [&](Sync& s, const std::string& scene) {
        s.SetDeleteEvents(true);
        s.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(s, 0, {}, 2, scene);
        s.Receive(relayed);
        Tick(s, 100 * kMs, {}, 2, scene);
        Tick(s, 100 * kMs + kEncounterWaitUs, {}, 2, scene);
        Tick(s, 100 * kMs + 2 * kEncounterWaitUs, {}, 2, scene);
        const auto creates = s.Creates();
        REQUIRE(creates.size() == 1);
        s.Bind({{creates[0].key, 0x900}});
        Tick(s, 200 * kMs + 2 * kEncounterWaitUs, {Enemy(0x900, ~0ULL, 8, 1.0f, kGuard)}, 2, scene);
        REQUIRE(s.IdOf(0x900));
        return creates[0].key;
    };
    const auto lethal_for = [](const Step& st, std::uint64_t address) {
        return std::any_of(st.writes.begin(), st.writes.end(),
                           [&](const LifeWrite& w) { return w.address == address && (w.life <= 0 || w.hurt > 0); });
    };
    const auto removed = [](const Sync& s, std::uint64_t address) {
        const auto r = s.Removes();
        return std::find(r.begin(), r.end(), address) != r.end();
    };
    const std::uint64_t t = 300 * kMs + 2 * kEncounterWaitUs;

    // We stand right at it (in the fight): its owner's kill still gives our game no death; the copy goes.
    for (const proto::Vec3 we : {proto::Vec3{0.0f, 0.0f, 0.0f}, proto::Vec3{1.0f, 20.0f, 0.0f}}) {
        Sync b;
        const auto key = copy_of_theirs(b, kScene);
        b.SetPlayer(we);
        b.Bind({{key, 0x900}});
        Tick(b, t, {Enemy(0x900, ~0ULL, 8, 1.0f, kGuard)}, 2);
        // The killing blow, as the life path asks before it gives one: not given.
        CHECK(b.GoesWithoutDeath(0x900, t + 5 * kMs));
        CHECK(b.GoneWithoutDeath(0x900));
        b.Receive(proto::ObjectRemove{1, id, 0, proto::RemoveReason::dead, {}});
        b.Bind({{key, 0x900}});
        const Step gone = Tick(b, t + 10 * kMs, {Enemy(0x900, ~0ULL, 8, 1.0f, kGuard)}, 2);
        CHECK_FALSE(lethal_for(gone, 0x900));
        CHECK(removed(b, 0x900));
    }

    // The owner's remove alone (no life asked first): deleted at once, no death.
    {
        Sync b;
        const auto key = copy_of_theirs(b, kScene);
        b.Bind({{key, 0x900}});
        Tick(b, t, {Enemy(0x900, ~0ULL, 8, 1.0f, kGuard)}, 2);
        b.Receive(proto::ObjectRemove{1, id, 0, proto::RemoveReason::dead, {}});
        b.Bind({{key, 0x900}});
        const Step gone = Tick(b, t + 10 * kMs, {Enemy(0x900, ~0ULL, 8, 1.0f, kGuard)}, 2);
        CHECK(b.GoneWithoutDeath(0x900));
        CHECK_FALSE(lethal_for(gone, 0x900));
        CHECK(removed(b, 0x900));
    }

    // In a dungeon: as before (our game kills it itself; its room counts it).
    {
        Sync b;
        const std::string dungeon = "ForestTemple";
        const auto key = copy_of_theirs(b, dungeon);
        b.Bind({{key, 0x900}});
        Tick(b, t, {Enemy(0x900, ~0ULL, 8, 1.0f, kGuard)}, 2, dungeon);
        CHECK_FALSE(b.GoesWithoutDeath(0x900, t + 5 * kMs));
        b.Receive(proto::ObjectRemove{1, id, 0, proto::RemoveReason::dead, {}});
        b.Bind({{key, 0x900}});
        Tick(b, t + 10 * kMs, {Enemy(0x900, ~0ULL, 8, 1.0f, kGuard)}, 2, dungeon);
        CHECK_FALSE(b.GoneWithoutDeath(0x900));
    }

    // Our own enemy (no director copy) never goes so.
    Sync own;
    Tick(own, 0, {Enemy(0x700, 0x1234, 8, 1.0f, kGuard)}, 2);
    CHECK_FALSE(own.GoesWithoutDeath(0x700, 10 * kMs));
}

// A310 (Gerudo Fortress): player 2 was in the thief's catch scene when player 1 finished her. Player 2's copy was
// deleted under the scene, which then never ended (a black screen for good). The delete waits for the event's end.
TEST_CASE("objects: A310, a copy our event is with stays until the event ends when its owner ends it") {
    constexpr const char* kThief = "Enemy_MiddleBoss_GerudoThief";
    const proto::ObjectId id{proto::ObjectKind::placed, 0, 0x5a17c0de0b1e0310ULL};
    const auto run = [&](const char* name, bool member, bool ours, proto::RemoveReason reason) {
        CAPTURE(name);
        CAPTURE(member);
        CAPTURE(ours);
        Sync b;
        b.SetDeleteEvents(true);
        b.SetPlayer(proto::Vec3{20.0f, 0.0f, 0.0f});  // (farther than the guard's 8 m: the scene moves our Link)
        proto::ObjectSpawn relayed;
        relayed.player_number = 1;
        relayed.id = id;
        relayed.actor = name;
        relayed.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
        Tick(b, 0, {}, 2);
        b.Receive(relayed);
        Tick(b, 100 * kMs, {}, 2);
        Tick(b, 100 * kMs + kEncounterWaitUs, {}, 2);
        Tick(b, 100 * kMs + 2 * kEncounterWaitUs, {}, 2);
        const auto made = b.Creates();
        REQUIRE(made.size() == 1);
        const auto key = made[0].key;
        Seen thief = Enemy(0x900, ~0ULL, 8, 1.0f, name);
        std::uint64_t t = 200 * kMs + 2 * kEncounterWaitUs;
        const auto tick = [&] {
            b.Bind({{key, 0x900}});
            Tick(b, t, {thief}, 2);
        };
        tick();
        b.SetEvent(true, t += 10 * kMs, ours);
        thief.event_member = member;
        tick();
        b.Receive(proto::ObjectRemove{1, id, 0, reason, {}});
        const auto goes = [&] {
            const auto r = b.Removes();
            const auto c = b.Creates();
            return std::find(r.begin(), r.end(), 0x900) != r.end() ||
                   std::none_of(c.begin(), c.end(), [&](const auto& e) { return e.key == key && !e.removed; });
        };
        t += 10 * kMs;
        tick();
        CHECK(goes() == !member);
        t += 60'000 * kMs;  // a dialog left open: no grace ends it
        tick();
        CHECK(goes() == !member);
        // Its owner came back and its game made it again: never two here, and the new one is not lost.
        if (member) {
            t += 10 * kMs;  // off our walk for a moment: still listed, or the director deletes it under the event
            b.Bind({{key, 0x900}});
            Tick(b, t, {}, 2);
            CHECK_FALSE(goes());
            t += 10 * kMs;
            tick();
            CHECK_FALSE(goes());
            b.Receive(relayed);
            for (int i = 0; i < 4; ++i) {
                t += kEncounterWaitUs;
                tick();
            }
            CHECK(b.Creates().size() == 1);
            CHECK_FALSE(goes());
        }
        b.SetEvent(false, t += 10 * kMs);
        thief.event_member = false;
        tick();
        CHECK(goes());
        if (member) {
            t += 10 * kMs;  // the director deleted it
            b.Bind({});
            Tick(b, t, {}, 2);
            Tick(b, t += kEncounterWaitUs, {}, 2);
            Tick(b, t += kEncounterWaitUs, {}, 2);
            const auto again = b.Creates();
            REQUIRE(again.size() == 1);
            CHECK(again[0].key != key);
            CHECK_FALSE(again[0].removed);
        }
    };
    for (const proto::RemoveReason reason : {proto::RemoveReason::dead, proto::RemoveReason::gone}) {
        run(kThief, true, true, reason);
        run(kThief, true, false, reason);  // another player's event played here binds it the same way
        run(kThief, false, true, reason);  // not in the event: goes at once
        run("Enemy_Wolfos", true, true, reason);
    }
}

// The same with our game's own placed one (no director copy): killed in its owner's game, announced again meanwhile.
TEST_CASE("objects: A310, our own one held by our event and announced again gets one copy, after the event") {
    constexpr const char* kThief = "Enemy_MiddleBoss_GerudoThief";
    constexpr std::uint64_t kHash = 0x5a17c0de0b1e0310ULL;
    const proto::ObjectId id{proto::ObjectKind::placed, 0, kHash};
    Sync b;
    b.SetDeleteEvents(true);
    b.SetPlayer(proto::Vec3{20.0f, 0.0f, 0.0f});
    Seen thief = Enemy(0x900, kHash, 8, 1.0f, kThief);
    std::uint64_t t = 100 * kMs;
    Tick(b, t, {thief}, 2);
    b.SetEvent(true, t += 10 * kMs, true);
    thief.event_member = true;
    Tick(b, t, {thief}, 2);
    b.Receive(proto::ObjectRemove{1, id, 0, proto::RemoveReason::dead, {}});
    Tick(b, t += 10 * kMs, {thief}, 2);
    Tick(b, t += 60'000 * kMs, {thief}, 2);
    const auto deleted = [&] {
        const auto r = b.Removes();
        return std::find(r.begin(), r.end(), 0x900) != r.end();
    };
    CHECK_FALSE(deleted());
    proto::ObjectSpawn again;
    again.player_number = 1;
    again.id = id;
    again.actor = kThief;
    again.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
    b.Receive(again);
    for (int i = 0; i < 4; ++i) {
        Tick(b, t += kEncounterWaitUs, {thief}, 2);
    }
    CHECK(b.Creates().empty());
    CHECK_FALSE(deleted());
    b.SetEvent(false, t += 10 * kMs);
    thief.event_member = false;
    Tick(b, t, {thief}, 2);
    CHECK(deleted());
    Tick(b, t += 10 * kMs, {}, 2);
    Tick(b, t += kEncounterWaitUs, {}, 2);
    Tick(b, t += kEncounterWaitUs, {}, 2);
    CHECK(b.Creates().size() == 1);
}

// Row 212 (the owner's 0.11.8 playtest): player 2's cell guard was handed to player 1 (whose game only had a copy) by
// the server's owner rules; it died there as player 1's own and player 1's cell logic ran the defeat event, the key
// and the carpenter's rescue. Our own cell guard is listed with own_logic (the server keeps it with such a game); a
// copy of another game's, another enemy, or a guard outside the fortress is not. The fortress's carpenters are each
// game's own (never listed, never copied); elsewhere they stay shared.
TEST_CASE("objects: row 212, our own fortress cell guard is listed with own_logic, the carpenters are not shared") {
    using CoopObjects::IsOwnInScene;
    using CoopObjects::OwnLogicEncounter;
    constexpr const char* kFortress = "GerudoFortress_Adult";
    CHECK(OwnLogicEncounter("Enemy_MiddleBoss_GerudoThief_01", kFortress));
    CHECK(OwnLogicEncounter("Enemy_MiddleBoss_GerudoThief_04", kFortress));
    CHECK_FALSE(OwnLogicEncounter("Enemy_MiddleBoss_GerudoThief_01", "GerudoThiefStage"));  // DreamWorld: the boss sync's
    CHECK_FALSE(OwnLogicEncounter("Enemy_Stalchild", kFortress));
    for (const char* carpenter :
         {"Npc_Hylia_013_Adult", "Npc_Hylia_014_Adult", "Npc_Hylia_015_Adult", "Npc_Hylia_016_Adult"}) {
        CAPTURE(carpenter);
        CHECK(IsOwnInScene(carpenter, kFortress));
        CHECK_FALSE(IsOwnInScene(carpenter, "GerudoValley_Adult"));  // the tent: shared as before
        CHECK_FALSE(IsOwnInScene(carpenter, "KakarikoVillage_Child"));
    }
    CHECK_FALSE(IsOwnInScene("Npc_Gerudo_013", kFortress));  // the patrol guards: issue 191's guard sync
    CHECK_FALSE(IsOwnInScene("Npc_Hylia_012_Adult", kFortress));

    constexpr const char* kGuard = "Enemy_MiddleBoss_GerudoThief_03";
    const auto flags_of = [](const std::vector<proto::ObjectPresent>& present, std::uint64_t hash) {
        std::optional<std::uint8_t> f;
        for (const auto& p : present) {
            for (const auto& e : p.objects) {
                if (e.id.value == hash) f = e.flags;
            }
        }
        return f;
    };
    // Our own guard (our cell logic made it) and another enemy, in the fortress and elsewhere.
    for (const bool fortress : {true, false}) {
        CAPTURE(fortress);
        Sync own;
        const std::string scene = fortress ? kFortress : kScene;
        const auto present = All<proto::ObjectPresent>(
            Tick(own, 0, {Enemy(0x100, 0x11, 8, 1.0f, kGuard), Enemy(0x200, 0x22, 2, 5.0f)}, 1, scene));
        const auto guard = flags_of(present, 0x11);
        const auto other = flags_of(present, 0x22);
        REQUIRE(guard);
        REQUIRE(other);
        CHECK(((*guard & proto::object_presence::own_logic) != 0) == fortress);
        CHECK((*other & proto::object_presence::own_logic) == 0);
    }

    // A copy of player 1's guard (the director made it here): never listed so.
    {
        const proto::ObjectId id{proto::ObjectKind::placed, 0, 0x5a17c0de0b1e0212ULL};
        proto::ObjectSpawn relayed;
        relayed.player_number = 1;
        relayed.id = id;
        relayed.actor = kGuard;
        relayed.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
        Sync b;
        b.SetDeleteEvents(true);
        b.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(b, 0, {}, 2, kFortress);
        b.Receive(relayed);
        Tick(b, 100 * kMs, {}, 2, kFortress);
        Tick(b, 100 * kMs + kEncounterWaitUs, {}, 2, kFortress);
        Tick(b, 100 * kMs + 2 * kEncounterWaitUs, {}, 2, kFortress);
        const auto creates = b.Creates();
        REQUIRE(creates.size() == 1);
        b.Bind({{creates[0].key, 0x900}});
        std::vector<proto::ObjectPresent> present;
        for (int i = 0; i < 3; ++i) {
            const auto step = Tick(b, (200 + 400 * i) * kMs + 2 * kEncounterWaitUs,
                                   {Enemy(0x900, ~0ULL, 8, 1.0f, kGuard)}, 2, kFortress);
            for (const auto& p : All<proto::ObjectPresent>(step)) present.push_back(p);
        }
        REQUIRE(b.IdOf(0x900));
        if (const auto f = flags_of(present, id.value)) {
            CHECK((*f & proto::object_presence::own_logic) == 0);
        }
    }

    // The carpenter in the fortress: not shared (never listed); in Gerudo Valley: shared as before.
    for (const bool fortress : {true, false}) {
        CAPTURE(fortress);
        Sync sync;
        const auto present = All<proto::ObjectPresent>(
            Tick(sync, 0, {Enemy(0x300, 0x33, 1, 2.0f, "Npc_Hylia_015_Adult"), Enemy(0x200, 0x22, 2, 5.0f)}, 1,
                 fortress ? kFortress : "GerudoValley_Adult"));
        CHECK(flags_of(present, 0x22).has_value());
        CHECK(flags_of(present, 0x33).has_value() == !fortress);
    }
}

TEST_CASE("boss turns: a sample's attack bits: read and attacking, read and between moves, not read (nothing)") {
    using CoopObjects::AttackBits;
    CHECK(AttackBits(true) == (proto::object_state::attack_read | proto::object_state::attacking));
    CHECK(AttackBits(false) == proto::object_state::attack_read);
    CHECK(AttackBits(std::nullopt) == 0);
}

TEST_CASE("row 211: a boss's attack goes on while a rally ball of its own flies in its game (no boss turn mid-rally)") {
    using CoopObjects::AttackWithRally;
    using CoopObjects::RallyMakers;
    auto seen = [](std::string name, std::optional<bool> attacking) {
        Seen s = Enemy(0x100, 0x11, 70, 0.0f, std::move(name));
        s.attacking = attacking;
        return s;
    };
    const std::string dorf_name = "Enemy_DungeonBoss_Ganondorf";
    const Seen dorf = seen(dorf_name, false);
    const Seen phantom = seen("Enemy_DungeonBoss_PhantomGanon", false);
    const Seen twinrova = seen("Enemy_DungeonBoss_Twinrova", false);
    // No ball: as read.
    CHECK(RallyMakers({dorf_name}).empty());
    CHECK(AttackWithRally(dorf, RallyMakers({dorf_name})) == false);
    // His light ball, his charge ball, Phantom Ganon's ball: each holds its maker's attack.
    for (const char* ball : {"DungeonBossGanondrof_Bullet_LightBall", "DungeonBossGanondrof_Bullet_ChargeLightBall",
                             "DungeonBossPhantomGanon_Bullet_LightBall"}) {
        CAPTURE(ball);
        const auto makers = RallyMakers({dorf_name, ball});
        CHECK(AttackWithRally(phantom, makers) == true);
        CHECK(AttackWithRally(twinrova, makers) == false);
        CHECK(AttackWithRally(seen(dorf_name, true), makers) == true);
        CHECK_FALSE(AttackWithRally(seen("Enemy_DungeonBoss_PhantomGanon", std::nullopt), makers).has_value());
    }
    CHECK(AttackWithRally(dorf, RallyMakers({dorf_name, "DungeonBossGanondrof_Bullet_LightBall"})) == true);
    // Shots no one rallies hold nothing: his shockwave, Phantom Ganon's bolt, Twinrova's beams, Octorok rocks.
    for (const char* shot : {"DungeonBossGanondrof_Bullet_ShockWave", "PhantomGanon_Bullet_Thunder",
                             "Twinrova_Bullet_FireBeam", "Ganondorf_Bullet_Thunder", "Octorok_Bullet"}) {
        CAPTURE(shot);
        CHECK(RallyMakers({dorf_name, shot}).empty());
    }
}

TEST_CASE("row 211: the sync holds a boss's attack from the walk's rally balls (no shared object: never in Seen)") {
    // Proof run 20261123-045939: the ball is no shared object, so RallyMakers over Seen never saw it and the hold
    // never came on. The walk hands the makers in (SetRallyMakers) before each Tick.
    for (const bool ball : {false, true}) {
        CAPTURE(ball);
        Sync sync;
        Seen boss = Enemy(0x100, 0x11, 70, 0.0f, "Enemy_DungeonBoss_Ganondorf");
        boss.attacking = true;
        Tick(sync, 0, {boss});
        (void)sync.TakeNotes();
        boss.attacking = false;  // BasicAttack (verb 112) fell into 103 as the ball left
        sync.SetRallyMakers(CoopObjects::RallyMakers(
            ball ? std::vector<std::string>{"DungeonBossGanondrof_Bullet_LightBall"} : std::vector<std::string>{}));
        Tick(sync, 100 * kMs, {boss});
        bool said = false;
        for (const std::string& line : sync.TakeNotes()) {
            said = said || line.find("its own rally ball flies here") != std::string::npos;
        }
        CHECK(said == ball);
    }
}

TEST_CASE("boss-turns-older-0119: a game that takes boss turns lists its bosses with takes_turns, nothing else") {
    for (const bool on : {false, true}) {
        CAPTURE(on);
        Sync sync;
        sync.SetTakesTurns(on);
        auto present = All<proto::ObjectPresent>(Tick(
            sync, 0, {Enemy(0x100, 0x11, 20, 1.0f, "Enemy_DungeonBoss_PhantomGanon"), Enemy(0x200, 0x22, 2, 5.0f)}));
        REQUIRE(present.size() == 1);
        REQUIRE(present[0].objects.size() == 2);
        for (const auto& e : present[0].objects) {
            const bool boss = e.id.value == 0x11;
            CHECK(((e.flags & proto::object_presence::takes_turns) != 0) == (on && boss));
        }
    }
}

// A game watching Ganondorf's intro (or a mid-boss's) read as ready to own him, and the server gave him to it ("a copy
// chased its own player"): the intro's boss, on the floor, in the fighter's game.
TEST_CASE("fix-ganondorf-intro-owner-0153: a boss or mid-boss copy in our own event is listed unready, by actor") {
    const auto unready = [](std::string_view name, bool mirror) {
        Sync sync;
        sync.SetMirrorBoss(mirror);
        sync.SetUnreadyActors({0x100});
        const auto present = All<proto::ObjectPresent>(Tick(sync, 0,
                                                            {Enemy(0x100, 0x11, 20, 1.0f, std::string(name)),
                                                             Enemy(0x200, 0x22, 20, 5.0f, std::string(name))}));
        REQUIRE(present.size() == 1);
        REQUIRE(present[0].objects.size() == 2);
        bool named = false;
        for (const auto& e : present[0].objects) {
            const bool un = (e.flags & proto::object_presence::unready) != 0;
            if (e.id.value == 0x11) {
                named = un;
            } else {
                CHECK_FALSE(un);  // another one of the same name, not in the event
            }
        }
        return named;
    };
    for (const char* name : {"Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_Ganon", "Enemy_MiddleBoss_FlareDancer",
                             "Enemy_MiddleBoss_BigOcto", "Enemy_MiddleBoss_Poe_Meg", "Enemy_MiddleBoss_Lizalfos",
                             "Enemy_MiddleBoss_IronKnuckle_Nabooru", "Enemy_DeadHand"}) {
        CAPTURE(name);
        CHECK(unready(name, true));
    }
    CHECK_FALSE(unready("Enemy_MiddleBoss_DarkLink", true));  // the mirror: each game's own
    CHECK(unready("Enemy_MiddleBoss_DarkLink", false));       // one shared Dark Link: as the others
    CHECK_FALSE(unready("Enemy_DungeonBoss_BongoBongo_LeftHand", true));  // a part
    CHECK_FALSE(unready("Enemy_Keese", true));                            // a plain enemy: as before
}

TEST_CASE("objects: a Redead's scream reaches each Link in its reach, not only its owner's (row 230)") {
    CHECK(CoopObjects::IsScreamer("Enemy_ReDead"));
    CHECK(CoopObjects::IsScreamer("Enemy_ReDead_ClimaxOnly"));
    CHECK(CoopObjects::IsScreamer("Enemy_Gibdo"));
    CHECK_FALSE(CoopObjects::IsScreamer("Enemy_ReDead_Dictionary"));
    CHECK_FALSE(CoopObjects::IsScreamer("Enemy_Stalchild"));
    CHECK(CoopObjects::IsScream("Shout", 0));
    CHECK(CoopObjects::IsScream("CryStanding", 0));
    CHECK(CoopObjects::IsScream("Wait", 0));             // no life taken, no bite: the scream
    CHECK_FALSE(CoopObjects::IsScream("Attack_Loop", 0)); // the bite holding on
    CHECK_FALSE(CoopObjects::IsScream("Wait", 2));
    CHECK_FALSE(CoopObjects::IsScream("", 0));
    // RedeadParam: 5.5 m and 45 degrees off its front (an identity rotation faces +z).
    const proto::Quat ahead{0.0f, 0.0f, 0.0f, 1.0f};
    CHECK(CoopObjects::InScreamReach({0, 0, 0}, ahead, {0, 0, 5}));
    CHECK(CoopObjects::InScreamReach({0, 0, 0}, ahead, {2, 0, 3}));
    CHECK_FALSE(CoopObjects::InScreamReach({0, 0, 0}, ahead, {0, 0, 6}));   // too far
    CHECK_FALSE(CoopObjects::InScreamReach({0, 0, 0}, ahead, {0, 0, -3}));  // behind it
    CHECK_FALSE(CoopObjects::InScreamReach({0, 0, 0}, ahead, {3, 0, 0}));   // at its side
    CHECK_FALSE(CoopObjects::InScreamReach({0, 0, 0}, ahead, {0, 4, 2}));   // a floor up
    const float h = std::sqrt(0.5f);  // turned 90 degrees about y: faces +x
    CHECK(CoopObjects::InScreamReach({0, 0, 0}, proto::Quat{0.0f, h, 0.0f, h}, {3, 0, 0}));
    CHECK(CoopObjects::InScreamReach({0, 0, 0}, std::nullopt, {-3, 0, 0}));  // no rotation: the distance only

    std::array<std::uint32_t, proto::kStrikeKindWords> kind{};
    kind[0] = 0x00110003;
    kind[10] = 0x42;
    const auto redead = [](std::uint64_t a, const std::string& anim) {
        Seen s = Enemy(a, 0x11, 8, 0.0f, "Enemy_ReDead");
        s.animation = proto::Animation{anim, 0.0f, 1.0f};
        return s;
    };

    // The hit record's attacker place (+0x2a0): the Redead's own, 0.2 m off it in the live run.
    const proto::Vec3 near_it{0.2f, 0.1f, 0.0f};
    // The owner: its scream froze our Link: its next sample carries that hit's kind, at once.
    Sync owner;
    Tick(owner, 0, {redead(0x200, "Wait")});
    const proto::ObjectId oid = *owner.IdOf(0x200);
    Own(owner, oid, 1);
    Tick(owner, 10 * kMs, {redead(0x200, "Shout")});
    owner.NoteOurLinkHit(near_it, kind, 0);  // (the hit names its attacker by place only)
    auto samples = All<proto::ObjectSample>(Tick(owner, 20 * kMs, {redead(0x200, "Shout")}));
    REQUIRE_FALSE(samples.empty());
    REQUIRE(samples.back().state.strike);
    CHECK(samples.back().state.strike->seq == 1);
    CHECK(samples.back().state.strike->kind == kind);
    // Its bite is not shared (the other Links are not held by it).
    Sync biter;
    Tick(biter, 0, {redead(0x210, "Wait")});
    Own(biter, *biter.IdOf(0x210), 1);
    Tick(biter, 10 * kMs, {redead(0x210, "Attack_Loop")});
    biter.NoteOurLinkHit(near_it, kind, 2);
    for (const auto& s : All<proto::ObjectSample>(Tick(biter, 10 * kMs + Sync::kSampleEveryUs, {redead(0x210, "Attack_Loop")}))) {
        CHECK_FALSE(s.state.strike);
    }
    // A copy's hit on our Link is not ours to share (its owner's game shares its own).
    Sync copy_of;
    Tick(copy_of, 0, {redead(0x220, "Wait")});
    Own(copy_of, *copy_of.IdOf(0x220), 2);
    copy_of.NoteOurLinkHit(near_it, kind, 0);
    for (const auto& s : All<proto::ObjectSample>(Tick(copy_of, 10 * kMs, {redead(0x220, "Shout")}))) {
        CHECK_FALSE(s.state.strike);
    }

    // Another game's copy: our Link in its reach takes the hit, once per seq; out of its reach, not.
    const auto copy_game = [&](const proto::Vec3& link) {
        Sync copy;
        Tick(copy, 0, {redead(0x300, "Wait")});
        const proto::ObjectId cid = *copy.IdOf(0x300);
        Own(copy, cid, 2, 3);
        copy.SetPlayer(link);
        proto::ObjectSample s{2, cid, 3, {}};
        s.state.time = {15 * kMs, 1};
        s.state.position = proto::Vec3{0.0f, 0.0f, 0.0f};
        s.state.rotation = proto::Quat{0.0f, 0.0f, 0.0f, 1.0f};
        s.state.strike = proto::ObjectStrike{1, kind};
        copy.Receive(s);
        Tick(copy, 20 * kMs, {redead(0x300, "Shout")});
        auto strikes = copy.TakeLinkStrikes();
        s.state.time = {25 * kMs, 1};
        copy.Receive(s);  // the same scream again (its samples carry it a while): not twice
        Tick(copy, 30 * kMs, {redead(0x300, "Shout")});
        CHECK(copy.TakeLinkStrikes().empty());
        return strikes;
    };
    const auto near = copy_game({0.0f, 0.0f, 3.0f});
    REQUIRE(near.size() == 1);
    CHECK(near[0].address == 0x300);
    CHECK(near[0].kind == kind);
    CHECK(near[0].at == proto::Vec3{0.0f, 0.0f, 3.0f});
    CHECK(copy_game({0.0f, 0.0f, 9.0f}).empty());
    CHECK(copy_game({0.0f, 0.0f, -3.0f}).empty());
}

TEST_CASE("objects: our Link's hit goes to the screamer at its attacker's place (row 230, scream-share-230)") {
    // The hit record names no actor (its +0x240 word is the hit's sensor): the attacker is the screamer standing
    // at the record's attacker place, the nearest within kScreamerAtM.
    struct Thing {
        std::string name;
        proto::Vec3 position{};
    };
    const std::map<std::uint64_t, Thing> things{{0x10, {"Enemy_ReDead", {-3.16f, 100.16f, 13.13f}}},
                                                {0x20, {"Enemy_ReDead", {-1.0f, 100.0f, 13.0f}}},
                                                {0x30, {"Enemy_Stalchild", {-3.1f, 100.4f, 13.1f}}},
                                                {0x40, {"Enemy_Gibdo", {20.0f, 100.0f, 0.0f}}},
                                                {0x50, {"Enemy_ReDead_Dictionary", {20.5f, 100.0f, 0.0f}}}};
    using CoopObjects::ScreamerAt;
    CHECK(ScreamerAt(things, {-3.12f, 100.38f, 13.11f}) == 0x10);  // the live run's record: 0.2 m off its Redead
    CHECK(ScreamerAt(things, {-1.3f, 100.0f, 13.0f}) == 0x20);     // the nearer of two Redeads
    CHECK(ScreamerAt(things, {20.4f, 100.0f, 0.0f}) == 0x40);      // a Gibdo; never a museum entry
    CHECK(ScreamerAt(things, {-3.1f, 100.4f, 16.0f}) == 0);        // 2.9 m off: no screamer there
    CHECK(ScreamerAt(things, {0.0f, 0.0f, 0.0f}) == 0);            // no place in the record
    CHECK(ScreamerAt(things, {NAN, 100.0f, 13.0f}) == 0);
    CHECK(ScreamerAt(std::map<std::uint64_t, Thing>{{0x60, {"Enemy_Stalchild", {1, 1, 1}}}}, {1, 1, 1}) == 0);

    std::array<std::uint32_t, proto::kStrikeKindWords> kind{};
    kind[0] = 1;  // the scream's kind word (live run: 1, the bite's grab 0x40 0x10000)
    const auto redead = [](std::uint64_t a, float x, const std::string& anim) {
        Seen s = Enemy(a, a, 8, x, "Enemy_ReDead");
        s.animation = proto::Animation{anim, 0.0f, 1.0f};
        return s;
    };
    const auto strikes_of = [&](const proto::Vec3& from) {
        Sync owner;
        Tick(owner, 0, {redead(0x200, 0.0f, "Wait"), redead(0x210, 4.0f, "Wait")});
        Own(owner, *owner.IdOf(0x200), 1);
        Own(owner, *owner.IdOf(0x210), 1);
        owner.NoteOurLinkHit(from, kind, 0);
        std::map<std::uint64_t, int> struck;
        for (const auto& s : All<proto::ObjectSample>(
                 Tick(owner, 10 * kMs, {redead(0x200, 0.0f, "Shout"), redead(0x210, 4.0f, "Shout")}))) {
            if (s.state.strike) {
                ++struck[s.id.value];
            }
        }
        // A hit is used by the Tick after it, never kept for a later one.
        for (const auto& s : All<proto::ObjectSample>(Tick(owner, 10 * kMs + Sync::kSampleEveryUs,
                                                           {redead(0x200, 0.0f, "Wait"), redead(0x210, 4.0f, "Wait")}))) {
            CHECK((!s.state.strike || s.state.strike->seq == 1));
        }
        return struck;
    };
    const auto first = strikes_of({0.3f, 0.0f, 0.1f});
    CHECK(first.size() == 1);  // only the Redead at the hit's place shares it
    CHECK(first.count(0x200) == 1);  // (a placed id's value is its hash: here its address)
    const auto second = strikes_of({3.8f, 0.0f, 0.0f});
    CHECK(second.size() == 1);
    CHECK(second.count(0x210) == 1);
    CHECK(strikes_of({2.0f, 0.0f, 0.0f}).empty());  // between them, 2 m from each: neither
}

TEST_CASE("objects: Dead Hand's hands are enemies of their own, each grabs its own owner's Link (row 232)") {
    using CoopObjects::GroupInput;
    const auto id = [](std::uint64_t v) { return proto::ObjectId{proto::ObjectKind::placed, 0, v}; };
    CHECK(CoopObjects::IsBoss("Enemy_DeadHand"));
    CHECK(CoopObjects::IsBossOrPart("Enemy_DeadHand"));
    CHECK_FALSE(CoopObjects::IsBossOrPart("Enemy_DeadHand_Dictionary"));
    CHECK(CoopObjects::PartOf("Enemy_DeadHand_Hand") == nullptr);
    CHECK_FALSE(CoopObjects::IsBossOrPart("Enemy_DeadHand_Hand"));
    CHECK(CoopObjects::IsShared("Enemy_DeadHand_Hand"));
    // His room (Bottom of the Well's placements, 5 m around him): he is a boss group of his own, no hand follows him.
    const std::vector<GroupInput> walk{{id(1), "Enemy_DeadHand", {0, 92, -105}},
                                       {id(2), "Enemy_DeadHand_Hand", {5, 92, -103}},
                                       {id(3), "Enemy_DeadHand_Hand", {0, 92, -108}},
                                       {id(4), "Enemy_DeadHand_Hand", {-5, 92, -103}}};
    const auto g = CoopObjects::GroupsOf(walk);
    REQUIRE(g.size() == 1);
    CHECK(g[0] == proto::ObjectGroupEntry{id(1), id(1), proto::object_group::boss});
}

TEST_CASE("objects: Meg's decoys come from her owner's game only, a copy's own are deleted (also in a loop) and a turn hands the making over (row 231)") {
    const std::string meg = "Enemy_MiddleBoss_Poe_Meg";
    const std::string decoy = "Enemy_MiddleBoss_Poe_Meg_Dummy";
    CHECK(CoopObjects::MinionMaker(decoy) == meg);
    CHECK(CoopObjects::MinionMaker(meg).empty());

    // A owns Meg: her three decoys are shared as made ids.
    Sync a;
    const Seen meg_a = Enemy(0x100, 0x77, 16, 0.0f, meg);
    Tick(a, 0, {meg_a}, 1);
    const proto::ObjectId meg_id = *a.IdOf(0x100);
    Own(a, meg_id, 1);
    Tick(a, 50 * kMs, {meg_a}, 1);
    const auto spawns = All<proto::ObjectSpawn>(Tick(
        a, 100 * kMs,
        {meg_a, Enemy(0x110, ~0ULL, 1, 3.0f, decoy), Enemy(0x111, ~0ULL, 1, -3.0f, decoy),
         Enemy(0x112, ~0ULL, 1, 6.0f, decoy)},
        1));
    REQUIRE(spawns.size() == 3);
    for (const auto& s : spawns) {
        CHECK(s.id.kind == proto::ObjectKind::made);
        CHECK(s.actor == decoy);
    }
    // (sent in walk order: by name, then x; picked by place here)
    const auto spawn_at = [&spawns](float x) {
        const auto it = std::find_if(spawns.begin(), spawns.end(), [x](const proto::ObjectSpawn& s) {
            return s.state.position && std::fabs((*s.state.position)[0] - x) < 0.01f;
        });
        REQUIRE(it != spawns.end());
        return *it;
    };
    const proto::ObjectSpawn seat_right = spawn_at(3.0f);
    const proto::ObjectSpawn seat_left = spawn_at(-3.0f);

    // B's copy of Meg makes her own decoys on the same seats (her own layout, the room's seats). B's spawn first:
    // nothing of A's is being made here yet, so B's own is deleted at once, and A's is made instead.
    Sync b;
    const Seen meg_b = Enemy(0x200, 0x77, 16, 0.0f, meg);
    Tick(b, 0, {meg_b}, 2);
    Own(b, meg_id, 1);
    Tick(b, 50 * kMs, {meg_b}, 2);
    Tick(b, 100 * kMs, {meg_b, Enemy(0x210, ~0ULL, 1, 3.0f, decoy)}, 2);
    CHECK_FALSE(b.IdOf(0x210));
    CHECK(b.Removes() == std::vector<std::uint64_t>{0x210});
    b.Receive(seat_right);
    Tick(b, 150 * kMs, {meg_b}, 2);
    REQUIRE(b.Creates().size() == 1);

    // The claim path: A's next decoy is being made here (not yet bound) when B's own Meg makes one on that same seat
    // (within kClaimDistance, half a metre off): it may be the director's copy, so it waits; once the director's
    // copy is bound it is not, and it is deleted. One decoy on that seat, A's.
    b.Receive(seat_left);
    Tick(b, 175 * kMs, {meg_b}, 2);  // (a received spawn is taken in this Tick, after its new actors)
    Tick(b, 200 * kMs, {meg_b, Enemy(0x220, ~0ULL, 1, -2.5f, decoy)}, 2);
    CHECK_FALSE(b.IdOf(0x220));
    CHECK(b.Removes().empty());
    const auto creates = b.Creates();
    REQUIRE(creates.size() == 2);
    const auto copy = std::find_if(creates.begin(), creates.end(), [](const auto& c) { return c.position[0] < 0.0f; });
    REQUIRE(copy != creates.end());
    b.Bind({{creates[0].key == copy->key ? creates[1].key : creates[0].key, 0x211}, {copy->key, 0x221}});
    Tick(b, 250 * kMs,
         {meg_b, Enemy(0x211, ~0ULL, 1, 3.0f, decoy), Enemy(0x220, ~0ULL, 1, -2.5f, decoy),
          Enemy(0x221, ~0ULL, 1, -3.0f, decoy)},
         2);
    REQUIRE(b.IdOf(0x221));
    CHECK(*b.IdOf(0x221) == seat_left.id);
    REQUIRE(b.IdOf(0x211));
    CHECK(*b.IdOf(0x211) == seat_right.id);
    CHECK_FALSE(b.IdOf(0x220));
    CHECK(b.Removes() == std::vector<std::uint64_t>{0x220});

    // Her copy remakes what we delete, again and again: still deleted every time (never matched by order, which was
    // row 231's own bug); the loop is logged once.
    std::uint64_t at = 300 * kMs;
    (void)b.TakeNotes();
    for (std::size_t made = 0; made <= CoopObjects::kMinionLoopMax + 2; ++made) {
        const std::uint64_t own = 0x300 + made;
        Tick(b, at, {meg_b, Enemy(0x211, ~0ULL, 1, 3.0f, decoy), Enemy(0x221, ~0ULL, 1, -3.0f, decoy),
                     Enemy(own, ~0ULL, 1, -20.0f, decoy)},
             2);
        CHECK_FALSE(b.IdOf(own));
        CHECK(b.Removes() == std::vector<std::uint64_t>{own});
        at += 100 * kMs;
    }
    const auto notes = b.TakeNotes();
    CHECK(std::count_if(notes.begin(), notes.end(),
                        [](const std::string& n) { return n.find("(a loop): still deleted") != std::string::npos; }) == 1);

    // Meg turns to B mid-cycle (a MiddleBoss turns every attack): A's decoys already made stay A's (made ids, their
    // maker's); the decoys made from now on are B's to share, and A's game deletes its own new ones.
    // (an owner change is taken in the next Tick, after that Tick's new actors: one Tick for it first)
    Own(b, meg_id, 2, 1);
    Own(a, meg_id, 2, 1);
    Tick(b, at, {meg_b, Enemy(0x211, ~0ULL, 1, 3.0f, decoy), Enemy(0x221, ~0ULL, 1, -3.0f, decoy)}, 2);
    Tick(a, at,
         {meg_a, Enemy(0x110, ~0ULL, 1, 3.0f, decoy), Enemy(0x111, ~0ULL, 1, -3.0f, decoy),
          Enemy(0x112, ~0ULL, 1, 6.0f, decoy)},
         1);
    (void)b.Removes();
    (void)a.Removes();
    at += 100 * kMs;
    const auto turned_all = All<proto::ObjectSpawn>(Tick(
        b, at,
        {meg_b, Enemy(0x211, ~0ULL, 1, 3.0f, decoy), Enemy(0x221, ~0ULL, 1, -3.0f, decoy),
         Enemy(0x400, ~0ULL, 1, 9.0f, decoy)},
        2));
    std::vector<proto::ObjectSpawn> turned;  // (her own announce as B's late encounter is not a decoy)
    std::copy_if(turned_all.begin(), turned_all.end(), std::back_inserter(turned),
                 [&decoy](const proto::ObjectSpawn& s) { return s.actor == decoy; });
    REQUIRE(turned.size() == 1);
    CHECK(turned[0].id.kind == proto::ObjectKind::made);
    CHECK(turned[0].id.maker == 2);
    CHECK(*b.IdOf(0x211) == seat_right.id);
    CHECK(*b.IdOf(0x221) == seat_left.id);
    CHECK(b.Removes().empty());
    // (fix-527-boss K4: an add first seen in the one walk right after the turn was laid as A's and is still shared;
    // one walk later A's copy's own new ones are deleted.)
    Tick(a, at, {meg_a, Enemy(0x110, ~0ULL, 1, 3.0f, decoy), Enemy(0x111, ~0ULL, 1, -3.0f, decoy),
                 Enemy(0x112, ~0ULL, 1, 6.0f, decoy)},
         1);
    at += 100 * kMs;
    Tick(a, at, {meg_a, Enemy(0x110, ~0ULL, 1, 3.0f, decoy), Enemy(0x111, ~0ULL, 1, -3.0f, decoy),
                 Enemy(0x112, ~0ULL, 1, 6.0f, decoy), Enemy(0x130, ~0ULL, 1, 12.0f, decoy)},
         1);
    CHECK(a.IdOf(0x110));
    CHECK_FALSE(a.IdOf(0x130));
    CHECK(a.Removes() == std::vector<std::uint64_t>{0x130});
}

// fix-527-boss K4: who keeps a boss's add is judged at the walk that first sees it. An add laid while the boss was
// ours and first seen in the ONE walk right after the owner news is ours (the new owner's copy never made it); a
// copy's own add later is refused as before (row 231); an add another game announced is never shared again by a game
// that just became the owner; no boss near: as before.
TEST_CASE("objects: fix-527-boss K4: an add seen one walk after the boss's hand-over is shared, a later one refused") {
    const std::string gohma = "Enemy_DungeonBoss_Gohma";
    const std::string egg = "Enemy_DungeonBoss_Gohma_Egg";
    Sync a;
    const Seen boss = Enemy(0x100, 0x77, 16, 0.0f, gohma);
    Tick(a, 0, {boss}, 1);
    const proto::ObjectId boss_id = *a.IdOf(0x100);
    Own(a, boss_id, 1);
    Tick(a, 50 * kMs, {boss}, 1);
    // Her attack ends with the egg laid as ours; the turn to player 2 is Applied in the same walk.
    Own(a, boss_id, 2, 1);
    Tick(a, 100 * kMs, {boss}, 1);
    const auto spawns = All<proto::ObjectSpawn>(Tick(a, 150 * kMs, {boss, Enemy(0x110, ~0ULL, 1, 3.0f, egg)}, 1));
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].actor == egg);
    CHECK(spawns[0].id.kind == proto::ObjectKind::made);
    CHECK(spawns[0].id.maker == 1);
    CHECK(a.IdOf(0x110));
    CHECK(a.Removes().empty());
    // A copy's own egg 1.5 s after the hand-over: refused (deleted) as before.
    Tick(a, 1'600 * kMs, {boss, Enemy(0x110, ~0ULL, 1, 3.0f, egg), Enemy(0x120, ~0ULL, 1, -3.0f, egg)}, 1);
    CHECK_FALSE(a.IdOf(0x120));
    CHECK(a.Removes() == std::vector<std::uint64_t>{0x120});
    CHECK(a.Entries().minions_deleted == 1);
}

TEST_CASE("objects: fix-527-boss K4: an add another game announced is not shared again by the game that just became the owner") {
    const std::string gohma = "Enemy_DungeonBoss_Gohma";
    const std::string egg = "Enemy_DungeonBoss_Gohma_Egg";
    // A (player 1) owned her and laid an egg: its spawn reaches B.
    Sync a;
    const Seen boss_a = Enemy(0x100, 0x77, 16, 0.0f, gohma);
    Tick(a, 0, {boss_a}, 1);
    const proto::ObjectId boss_id = *a.IdOf(0x100);
    Own(a, boss_id, 1);
    Tick(a, 50 * kMs, {boss_a}, 1);
    const auto laid = All<proto::ObjectSpawn>(Tick(a, 100 * kMs, {boss_a, Enemy(0x110, ~0ULL, 1, 3.0f, egg)}, 1));
    REQUIRE(laid.size() == 1);
    // B: the boss turns to B in the same moment; A's egg is being made here, not yet bound.
    Sync b;
    const Seen boss_b = Enemy(0x200, 0x77, 16, 0.0f, gohma);
    Tick(b, 0, {boss_b}, 2);
    Own(b, boss_id, 1);
    Tick(b, 50 * kMs, {boss_b}, 2);
    b.Receive(laid[0]);
    Own(b, boss_id, 2, 1);
    Tick(b, 100 * kMs, {boss_b}, 2);
    REQUIRE(b.Creates().size() == 1);
    const auto shared = All<proto::ObjectSpawn>(Tick(b, 150 * kMs, {boss_b, Enemy(0x210, ~0ULL, 1, 3.0f, egg)}, 2));
    CHECK(std::none_of(shared.begin(), shared.end(), [&egg](const proto::ObjectSpawn& s) { return s.actor == egg; }));
    CHECK_FALSE(b.IdOf(0x210));  // (waits for its bind as A's copy)
    CHECK(b.Removes().empty());
}

TEST_CASE("objects: fix-scene-stuck-partner-0152: the doubles our own event makes for Meg's scene stay, whoever owns her") {
    const std::string meg = "Enemy_MiddleBoss_Poe_Meg";
    const std::string decoy = "Enemy_MiddleBoss_Poe_Meg_Dummy";
    const auto run = [&](std::uint8_t owner) {
        Sync b;
        const Seen boss = Enemy(0x200, 0x77, 16, 0.0f, meg);
        Tick(b, 0, {boss}, 2);
        Own(b, *b.IdOf(0x200), owner);
        Tick(b, 50 * kMs, {boss}, 2);
        b.SetEvent(true, 60 * kMs, true);
        b.EventCastAsked(decoy, 70 * kMs);
        b.EventCastAsked(decoy, 70 * kMs);
        const Seen d1 = Enemy(0x210, ~0ULL, 1, 0.1f, decoy), d2 = Enemy(0x220, ~0ULL, 1, 0.2f, decoy);
        const auto said = All<proto::ObjectSpawn>(Tick(b, 100 * kMs, {boss, d1, d2}, 2));
        CHECK(std::none_of(said.begin(), said.end(), [&](const auto& s) { return s.actor == decoy; }));
        CHECK(b.Removes().empty());
        Tick(b, 150 * kMs, {boss}, 2);  // (the scene pauses them: off the walk)
        Tick(b, 9'000 * kMs, {boss, d1, d2}, 2);
        CHECK(b.Removes().empty());
        CHECK_FALSE(b.IdOf(0x210));
        // The event is over: the rule of the fight again.
        b.SetEvent(false, 9'050 * kMs);
        const auto after = All<proto::ObjectSpawn>(Tick(b, 9'100 * kMs, {boss, Enemy(0x210, ~0ULL, 1, 3.0f, decoy)}, 2));
        if (owner == 2) {
            CHECK(after.size() == 1);
        } else {
            CHECK(b.Removes() == std::vector<std::uint64_t>{0x210});
        }
    };
    run(1);  // player 1's Meg: ours were refused, and the scene waited for them for good
    run(2);
}

TEST_CASE("objects: fix-scene-stuck-partner-0152: a third double nobody's event asked is still a copy's own, the partner's come after our event") {
    const std::string meg = "Enemy_MiddleBoss_Poe_Meg";
    const std::string decoy = "Enemy_MiddleBoss_Poe_Meg_Dummy";
    Sync a;
    const Seen meg_a = Enemy(0x100, 0x77, 16, 0.0f, meg);
    Tick(a, 0, {meg_a}, 1);
    Own(a, *a.IdOf(0x100), 1);
    Tick(a, 50 * kMs, {meg_a}, 1);
    const auto theirs = All<proto::ObjectSpawn>(Tick(a, 100 * kMs, {meg_a, Enemy(0x110, ~0ULL, 1, 6.0f, decoy)}, 1));
    REQUIRE(theirs.size() == 1);

    Sync b;
    const Seen meg_b = Enemy(0x200, 0x77, 16, 0.0f, meg);
    Tick(b, 0, {meg_b}, 2);
    Own(b, *b.IdOf(0x200), 1);
    Tick(b, 50 * kMs, {meg_b}, 2);
    b.SetEvent(true, 60 * kMs, true);
    b.EventCastAsked(decoy, 70 * kMs);
    const Seen own = Enemy(0x210, ~0ULL, 1, 0.1f, decoy);
    Tick(b, 100 * kMs, {meg_b, own}, 2);
    Tick(b, 150 * kMs, {meg_b, own, Enemy(0x220, ~0ULL, 1, -4.0f, decoy)}, 2);
    CHECK(b.Removes() == std::vector<std::uint64_t>{0x220});
    b.Receive(theirs[0]);
    Tick(b, 200 * kMs, {meg_b, own}, 2);
    CHECK(b.Creates().empty());  // (not beside our scene's)
    b.SetEvent(false, 2'000 * kMs);
    Tick(b, 2'050 * kMs, {meg_b}, 2);
    CHECK(b.Creates().size() == 1);
}

TEST_CASE("objects: fix-scene-stuck-partner-0152: a scene's doubles are kept from the ask on, however the event's own times fall") {
    const std::string meg = "Enemy_MiddleBoss_Poe_Meg";
    const std::string decoy = "Enemy_MiddleBoss_Poe_Meg_Dummy";
    const Seen boss = Enemy(0x200, 0x77, 16, 0.0f, meg);
    const Seen d1 = Enemy(0x210, ~0ULL, 1, 0.1f, decoy), d2 = Enemy(0x220, ~0ULL, 1, 0.2f, decoy);
    const auto start = [&](Sync& b) {
        Tick(b, 0, {boss}, 2);
        Own(b, *b.IdOf(0x200), 1);  // player 1's Meg
        Tick(b, 50 * kMs, {boss}, 2);
    };
    {  // Asked and seen before our game reads the event as running (the log), the second one asked after the first came.
        Sync b;
        start(b);
        b.SetEvent(false, 60 * kMs);
        b.EventCastAsked(decoy, 70 * kMs);
        Tick(b, 100 * kMs, {boss, d1}, 2);
        b.EventCastAsked(decoy, 110 * kMs);
        b.SetEvent(false, 110 * kMs);
        Tick(b, 120 * kMs, {boss, d1, d2}, 2);
        b.SetEvent(true, 130 * kMs);
        Tick(b, 140 * kMs, {boss, d1, d2}, 2);
        CHECK(b.Removes().empty());
    }
    {  // Another event of ours ends in the step the scene asked in; then an actor that loads for 20 s.
        Sync b;
        start(b);
        b.SetEvent(true, 60 * kMs);
        b.EventCastAsked(decoy, 5'000 * kMs);
        b.EventCastAsked(decoy, 5'000 * kMs);
        b.SetEvent(false, 5'000 * kMs);
        Tick(b, 5'050 * kMs, {boss, d1}, 2);
        b.SetEvent(true, 5'100 * kMs);
        Tick(b, 25'000 * kMs, {boss, d1, d2}, 2);
        CHECK(b.Removes().empty());
    }
    {  // Asked, but the event never ran here: the rule of the fight again after 10 s.
        Sync b;
        start(b);
        b.EventCastAsked(decoy, 100 * kMs);
        b.SetEvent(false, 100 * kMs);
        Tick(b, 150 * kMs, {boss, d1}, 2);
        CHECK(b.Removes().empty());
        b.SetEvent(false, 10'200 * kMs);
        Tick(b, 10'200 * kMs, {boss, d1}, 2);
        CHECK(b.Removes() == std::vector<std::uint64_t>{0x210});
    }
}

TEST_CASE("objects: fix-527-boss K4: an add with no boss near is as before") {
    Sync a;
    Tick(a, 0, {}, 1);
    const auto spawns =
        All<proto::ObjectSpawn>(Tick(a, 50 * kMs, {Enemy(0x110, ~0ULL, 1, 3.0f, "Enemy_DungeonBoss_Gohma_Egg")}, 1));
    CHECK(a.Removes().empty());
    CHECK(a.Entries().minions_deleted == 0);
    (void)spawns;
}

TEST_CASE("row 222: a battle manager is flagged for the server's option C only by a game that does not share orders") {
    CHECK(CoopObjects::IsBattleManager("Enemy_KotakeKoumeBattleManager"));
    CHECK_FALSE(CoopObjects::IsBattleManager("Enemy_DungeonBoss_Kotake"));
    CHECK(CoopObjects::PresenceFlagsBattleManager(true, false));        // no orders wrap: C keeps it with its owner
    CHECK_FALSE(CoopObjects::PresenceFlagsBattleManager(true, true));   // option A: it hands over as any boss group
    CHECK_FALSE(CoopObjects::PresenceFlagsBattleManager(false, false));
}

TEST_CASE("objects: a boss part another game killed that our copy refused dies by its own Life step, once (rows 257/258)") {
    // #258 (host log): P2 owned Barinade and killed each jellyfish; our copy's game refused the replayed killing
    // hit ("a hit the boss's game did not take"), the remove replayed it a second time, and kDeadGraceUs later the
    // copy was deleted from outside. Barinade's next phase unstuck a jellyfish half deleted: a null write.
    const std::string kBoss = "Enemy_DungeonBoss_Barinade";
    const std::string kJelly = "Enemy_DungeonBoss_Barinade_Jellyfish";
    REQUIRE(CoopObjects::IsBossPart(kJelly));
    Sync copy;
    copy.SetHurt(true);
    const auto walk = [&](std::int32_t boss_life, std::int32_t jelly_life) {
        return std::vector<Seen>{Enemy(0x100, 0x11, boss_life, 0.0f, kBoss), Enemy(0x200, 0x12, jelly_life, 1.0f, kJelly)};
    };
    Tick(copy, 0, walk(20, 1));
    const proto::ObjectId boss = *copy.IdOf(0x100);
    const proto::ObjectId jelly = *copy.IdOf(0x200);
    Own(copy, boss, 2, 1);
    Own(copy, jelly, 2, 1);
    for (const std::uint64_t stamp : {std::uint64_t{0}, Sync::kZeroLastUs}) {  // a lasting 0 (boss-zero-life-lasting)
        auto zero = LifeSample(jelly, 0, 1);
        zero.state.time.server_time_us = stamp;
        copy.Receive(zero);
    }
    auto step = Tick(copy, 100 * kMs, walk(20, 1));
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].address == 0x200);
    CHECK(step.writes[0].hurt == 1);
    CHECK_FALSE(step.writes[0].direct);  // the replay first: its game's own reaction where it takes it
    // Refused: after the wait its whole life goes to its own Life step (never a write), once.
    step = Tick(copy, 600 * kMs, walk(20, 1));
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].address == 0x200);
    CHECK(step.writes[0].direct);
    CHECK(step.writes[0].hurt == 1);
    CHECK(step.writes[0].life == 0);
    CHECK(copy.PartKillsStepped() == 1);
    // Its owner's remove (dead) replays no second killing blow.
    copy.Receive(proto::ObjectRemove{2, jelly, 1, proto::RemoveReason::dead, {}});
    step = Tick(copy, 700 * kMs, walk(20, 1));
    CHECK(step.writes.empty());
    CHECK(Tick(copy, 1500 * kMs, walk(20, 1)).writes.empty());
    CHECK(copy.PartKillsStepped() == 1);
    // Never deleted from outside while its boss lives here (its own death ends it), also long past the grace.
    Tick(copy, 700 * kMs + Sync::kDeadGraceUs + 500 * kMs, walk(20, 1));
    CHECK(copy.Removes().empty());
    Tick(copy, 700 * kMs + 4 * Sync::kDeadGraceUs, walk(20, 0));  // (its own death runs: life 0)
    CHECK(copy.Removes().empty());
    // Its boss dead here: the grace delete is the fallback again.
    Tick(copy, 700 * kMs + 5 * Sync::kDeadGraceUs, walk(0, 0));
    CHECK(copy.Removes() == std::vector<std::uint64_t>{0x200});
}

TEST_CASE("objects: a boss is named from the step its part's death is decided here, before a walk reads it at 0 (rows 257/258, 865)") {
    // fix-jabu-jellyfish-unstick-crash-0143: the owner's next phase comes right behind its part's death. Named only once
    // a walk read the part at 0 (after the game's Life step ran), the boss took that phase on the step between, and
    // her Unstick reached the dying jellyfish (a null ModelBind: rows 257/258, 739, 761, 764, 776, 794, 865).
    const std::string kBoss = "Enemy_DungeonBoss_Barinade";
    const std::string kJelly = "Enemy_DungeonBoss_Barinade_Jellyfish";
    {
        // Its life given to its own Life step (the replayed killing hit refused).
        Sync copy;
        copy.SetHurt(true);
        const auto walk = [&](std::int32_t jelly_life) {
            return std::vector<Seen>{Enemy(0x100, 0x11, 20, 0.0f, kBoss), Enemy(0x200, 0x12, jelly_life, 1.0f, kJelly)};
        };
        Tick(copy, 0, walk(1));
        const proto::ObjectId boss = *copy.IdOf(0x100);
        const proto::ObjectId jelly = *copy.IdOf(0x200);
        Own(copy, boss, 2, 1);
        Own(copy, jelly, 2, 1);
        for (const std::uint64_t stamp : {std::uint64_t{0}, Sync::kZeroLastUs}) {
            auto zero = LifeSample(jelly, 0, 1);
            zero.state.time.server_time_us = stamp;
            copy.Receive(zero);
        }
        auto step = Tick(copy, 100 * kMs, walk(1));
        REQUIRE(step.writes.size() == 1);
        CHECK_FALSE(step.writes[0].direct);
        // The replayed killing hit (its owner's death): named from this step too (review), while it reads 1.
        CHECK(copy.BossesWithPartsDying() == std::vector<std::uint64_t>{0x100});
        step = Tick(copy, 600 * kMs, walk(1));
        REQUIRE(step.writes.size() == 1);
        CHECK(step.writes[0].direct);
        // Given: named on this very step, while the part still reads 1.
        CHECK(copy.BossesWithPartsDying() == std::vector<std::uint64_t>{0x100});
        Tick(copy, 700 * kMs, walk(1));
        CHECK(copy.BossesWithPartsDying() == std::vector<std::uint64_t>{0x100});
        // Then read at 0: still named (its death here).
        Tick(copy, 800 * kMs, walk(0));
        CHECK(copy.BossesWithPartsDying() == std::vector<std::uint64_t>{0x100});
        // Gone (off the walk): no longer.
        Tick(copy, 900 * kMs, {Enemy(0x100, 0x11, 20, 0.0f, kBoss)});
        CHECK(copy.BossesWithPartsDying().empty());
    }
    {
        // A given death its game never ran (it stays at 1): named kPartDyingUs at most.
        Sync copy;
        copy.SetHurt(true);
        const auto walk = std::vector<Seen>{Enemy(0x100, 0x11, 20, 0.0f, kBoss), Enemy(0x200, 0x12, 1, 1.0f, kJelly)};
        Tick(copy, 0, walk);
        const proto::ObjectId jelly = *copy.IdOf(0x200);
        Own(copy, *copy.IdOf(0x100), 2, 1);
        Own(copy, jelly, 2, 1);
        for (const std::uint64_t stamp : {std::uint64_t{0}, Sync::kZeroLastUs}) {
            auto zero = LifeSample(jelly, 0, 1);
            zero.state.time.server_time_us = stamp;
            copy.Receive(zero);
        }
        Tick(copy, 100 * kMs, walk);
        Tick(copy, 600 * kMs, walk);
        CHECK(copy.BossesWithPartsDying() == std::vector<std::uint64_t>{0x100});
        Tick(copy, 600 * kMs + kPartDyingUs - kMs, walk);
        CHECK(copy.BossesWithPartsDying() == std::vector<std::uint64_t>{0x100});
        Tick(copy, 600 * kMs + kPartDyingUs, walk);
        CHECK(copy.BossesWithPartsDying().empty());
    }
    {
        // Its owner's dead remove, its life written to 0 here (no refused replay first): named from that step.
        Sync copy;
        copy.SetHurt(true);
        const auto walk = std::vector<Seen>{Enemy(0x100, 0x11, 20, 0.0f, kBoss), Enemy(0x200, 0x12, 1, 1.0f, kJelly)};
        Tick(copy, 0, walk);
        const proto::ObjectId jelly = *copy.IdOf(0x200);
        Own(copy, *copy.IdOf(0x100), 2, 1);
        Own(copy, jelly, 2, 1);
        Tick(copy, 100 * kMs, walk);
        CHECK(copy.BossesWithPartsDying().empty());
        copy.Receive(proto::ObjectRemove{2, jelly, 1, proto::RemoveReason::dead, {}});
        const auto step = Tick(copy, 200 * kMs, walk);
        REQUIRE(step.writes.size() == 1);
        CHECK(step.writes[0].address == 0x200);
        CHECK(step.writes[0].life == 0);
        CHECK(copy.BossesWithPartsDying() == std::vector<std::uint64_t>{0x100});
    }
}

TEST_CASE("objects: a boss whose part is dying here is named until the part is gone (fix-discord-u16-b1)") {
    // run cf386d5d: our last phase-2 jellyfish was read at life 0 here and Barinade's copy took her owner's Phase3
    // 5 lines later; her Unstick then ran over the jellyfish the game deleted meanwhile (a null ModelBind).
    const std::string kBoss = "Enemy_DungeonBoss_Barinade";
    const std::string kJelly = "Enemy_DungeonBoss_Barinade_Jellyfish";
    Sync copy;
    const auto walk = [&](std::int32_t boss_life, std::int32_t jelly_life, std::int32_t other_life) {
        return std::vector<Seen>{Enemy(0x100, 0x11, boss_life, 0.0f, kBoss), Enemy(0x200, 0x12, jelly_life, 1.0f, kJelly),
                                 Enemy(0x300, 0x13, other_life, 2.0f, kJelly)};
    };
    Tick(copy, 0, walk(20, 1, 1));
    CHECK(copy.BossesWithPartsDying().empty());
    Tick(copy, 100 * kMs, walk(20, 0, 1));
    CHECK(copy.BossesWithPartsDying() == std::vector<std::uint64_t>{0x100});
    Tick(copy, 200 * kMs, walk(20, 0, 0));  // (two dying: the boss once)
    CHECK(copy.BossesWithPartsDying() == std::vector<std::uint64_t>{0x100});
    // Its own death deleted them: off the walk, the boss is not named any more.
    Tick(copy, 300 * kMs, {Enemy(0x100, 0x11, 20, 0.0f, kBoss)});
    CHECK(copy.BossesWithPartsDying().empty());
    // A boss body at life 0 is no part: not named for itself.
    Tick(copy, 400 * kMs, {Enemy(0x100, 0x11, 0, 0.0f, kBoss)});
    CHECK(copy.BossesWithPartsDying().empty());
}

TEST_CASE("objects: a boss part's refused kill with no boss of it here still goes after the grace (rows 257/258)") {
    const std::string kJelly = "Enemy_DungeonBoss_Barinade_Jellyfish";
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {Enemy(0x200, 0x12, 1, 0.0f, kJelly)});
    const proto::ObjectId jelly = *copy.IdOf(0x200);
    Own(copy, jelly, 2, 1);
    copy.Receive(proto::ObjectRemove{2, jelly, 1, proto::RemoveReason::dead, {}});
    auto step = Tick(copy, 100 * kMs, {Enemy(0x200, 0x12, 1, 0.0f, kJelly)});
    REQUIRE(step.writes.size() == 1);
    CHECK_FALSE(step.writes[0].direct);  // the killing replay first
    step = Tick(copy, 600 * kMs, {Enemy(0x200, 0x12, 1, 0.0f, kJelly)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].direct);  // refused: to its own Life step
    CHECK(copy.Removes().empty());
    Tick(copy, 100 * kMs + Sync::kDeadGraceUs + 100 * kMs, {Enemy(0x200, 0x12, 1, 0.0f, kJelly)});
    CHECK(copy.Removes() == std::vector<std::uint64_t>{0x200});
}

TEST_CASE("objects: a boss copy's refused killing hit is not given here, nor a plain enemy's (rows 257/258 scope)") {
    // The boss itself keeps its own rules (HeldLifeStep, SetDying); a plain enemy keeps the write/grace path.
    CHECK_FALSE(CoopObjects::IsBossPart("Enemy_DungeonBoss_Barinade"));
    CHECK_FALSE(CoopObjects::IsBossPart("Enemy_Stalchild"));
    const std::string kBoss = "Enemy_DungeonBoss_Barinade";
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {Enemy(0x100, 0x11, 1, 0.0f, kBoss)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);
    copy.Receive(LifeSample(id, 0, 20));
    auto step = Tick(copy, 100 * kMs, {Enemy(0x100, 0x11, 1, 0.0f, kBoss)});
    REQUIRE(step.writes.size() == 1);
    CHECK_FALSE(step.writes[0].direct);
    step = Tick(copy, 600 * kMs, {Enemy(0x100, 0x11, 1, 0.0f, kBoss)});
    CHECK(step.writes.empty());
    CHECK(copy.PartKillsStepped() == 0);
}

TEST_CASE("objects: a boss part's killing hit while its owner's lives is held, then replayed at the owner's death (boss-body-life)") {
    // LANE1 run 20261123-104651 (Twinrova): our kill of the sisters' copies came while their owner's still lived
    // here. Their own Life step held them at 1 (CoopBossNative::HeldLifeStep), so the rows 257/258 give was
    // swallowed, and, marked given, it blocked every killing blow after the owner's death: life 1 for good, no fusion.
    // Every boss part (Twinrova's sisters, Barinade's jellyfish, Bongo Bongo's hands, ...) takes the same path.
    for (const std::string part : {"Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Kotake",
                                   "Enemy_DungeonBoss_Barinade_Jellyfish", "Enemy_DungeonBoss_BongoBongo_LeftHand"}) {
        CAPTURE(part);
        REQUIRE(CoopObjects::IsBossPart(part));
        for (const bool by_remove : {true, false}) {
            CAPTURE(by_remove);
            Sync copy;
            copy.SetHurt(true);
            Tick(copy, 0, {Enemy(0x200, 0x12, 12, 0.0f, part)});
            const proto::ObjectId id = *copy.IdOf(0x200);
            Own(copy, id, 2, 1);
            // Our kill, given straight to its Life step, held at 1 (the owner's lives).
            copy.Written(0x200, 0, 50 * kMs);
            auto step = Tick(copy, 100 * kMs, {Enemy(0x200, 0x12, 1, 0.0f, part)});
            CHECK(step.writes.empty());
            step = Tick(copy, 50 * kMs + Sync::kHurtWaitUs + 100 * kMs, {Enemy(0x200, 0x12, 1, 0.0f, part)});
            CHECK(step.writes.empty());  // not given while held (its Life step would keep it at 1)
            CHECK(copy.PartKillsHeld() == 1);
            CHECK(copy.PartKillsStepped() == 0);
            const auto notes = copy.TakeNotes();
            CHECK(std::count_if(notes.begin(), notes.end(), [](const std::string& n) {
                      return n.find("held until its owner's death") != std::string::npos;
                  }) == 1);
            // The owner's death (its dead remove, or its samples at life 0) releases it: the killing replay again.
            std::uint64_t at = 50 * kMs + Sync::kHurtWaitUs + 200 * kMs;
            if (by_remove) {
                copy.Receive(proto::ObjectRemove{2, id, 1, proto::RemoveReason::dead, {}});
            } else {
                // (design-boss-zero-life-lasting-0142: a part's 0 is its owner's death once it lasted kZeroLastUs)
                auto zero = LifeSample(id, 0, 12);
                zero.state.time.server_time_us = at;
                copy.Receive(zero);
                zero.state.time.server_time_us = at + Sync::kZeroLastUs;
                copy.Receive(zero);
            }
            CHECK_FALSE(copy.OwnerSaysDead(0x200));  // (received: taken in the next Tick)
            step = Tick(copy, at, {Enemy(0x200, 0x12, 1, 0.0f, part)});
            CHECK(copy.OwnerSaysDead(0x200));  // (what releases its Life step in CoopBossNative's Publish)
            REQUIRE(step.writes.size() == 1);
            CHECK(step.writes[0].address == 0x200);
            CHECK(step.writes[0].life == 0);
            CHECK_FALSE(step.writes[0].direct);  // the replay first: its game's own hit reaction where it takes it
            // Refused again: now released, its whole life goes to its own Life step, once.
            at += Sync::kHurtWaitUs + 100 * kMs;
            step = Tick(copy, at, {Enemy(0x200, 0x12, 1, 0.0f, part)});
            REQUIRE(step.writes.size() == 1);
            CHECK(step.writes[0].direct);
            CHECK(step.writes[0].hurt == 1);
            CHECK(step.writes[0].life == 0);
            CHECK(copy.PartKillsStepped() == 1);
            // Given: no second killing blow from the owner's samples or remove.
            copy.Receive(LifeSample(id, 0, 12));
            at += 100 * kMs;
            CHECK(Tick(copy, at, {Enemy(0x200, 0x12, 1, 0.0f, part)}).writes.empty());
            at += Sync::kHurtWaitUs + 100 * kMs;
            CHECK(Tick(copy, at, {Enemy(0x200, 0x12, 1, 0.0f, part)}).writes.empty());
            CHECK(copy.PartKillsStepped() == 1);
        }
    }
}

TEST_CASE("objects: a boss part killed after its owner's death is heard is given at once, never held (boss-body-life)") {
    const std::string kPart = "Enemy_DungeonBoss_Koume";
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {Enemy(0x200, 0x12, 12, 0.0f, kPart)});
    const proto::ObjectId id = *copy.IdOf(0x200);
    Own(copy, id, 2, 1);
    for (const std::uint64_t stamp : {std::uint64_t{0}, Sync::kZeroLastUs}) {  // a lasting 0 (boss-zero-life-lasting)
        auto zero = LifeSample(id, 0, 12);
        zero.state.time.server_time_us = stamp;
        copy.Receive(zero);
    }
    auto step = Tick(copy, 100 * kMs, {Enemy(0x200, 0x12, 12, 0.0f, kPart)});
    REQUIRE(step.writes.size() == 1);
    CHECK_FALSE(step.writes[0].direct);
    step = Tick(copy, 100 * kMs + Sync::kHurtWaitUs + 100 * kMs, {Enemy(0x200, 0x12, 12, 0.0f, kPart)});
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].direct);
    CHECK(step.writes[0].hurt == 12);
    CHECK(copy.PartKillsHeld() == 0);
    CHECK(copy.PartKillsStepped() == 1);
}

TEST_CASE("objects: a boss part its boss holds 10 s past the grace is said once, with the boss (rows 257/258)") {
    const std::string kBoss = "Enemy_DungeonBoss_Barinade";
    const std::string kJelly = "Enemy_DungeonBoss_Barinade_Jellyfish";
    const auto walk = std::vector<Seen>{Enemy(0x100, 0x11, 20, 0.0f, kBoss), Enemy(0x200, 0x12, 1, 1.0f, kJelly)};
    const auto said = [&](Sync& s) {
        int n = 0;
        for (const auto& note : s.TakeNotes()) {
            if (note.find("held by its boss") != std::string::npos) {
                CHECK(note.find(kBoss) != std::string::npos);
                CHECK(note.find(kJelly) != std::string::npos);
                ++n;
            }
        }
        return n;
    };
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, walk);
    const proto::ObjectId jelly = *copy.IdOf(0x200);
    Own(copy, *copy.IdOf(0x100), 2, 1);
    Own(copy, jelly, 2, 1);
    copy.Receive(proto::ObjectRemove{2, jelly, 1, proto::RemoveReason::dead, {}});
    Tick(copy, 100 * kMs, walk);  // (dead_at here)
    (void)copy.TakeNotes();
    Tick(copy, 100 * kMs + Sync::kDeadGraceUs + 100 * kMs, walk);
    CHECK(copy.Removes().empty());
    CHECK(said(copy) == 0);  // held, not yet a leftover
    Tick(copy, 100 * kMs + Sync::kDeadGraceUs + Sync::kHeldSayUs, walk);
    CHECK(copy.Removes().empty());
    CHECK(said(copy) == 1);
    Tick(copy, 100 * kMs + 2 * (Sync::kDeadGraceUs + Sync::kHeldSayUs), walk);
    CHECK(said(copy) == 0);  // once
    CHECK(copy.Removes().empty());
}

TEST_CASE("objects: the sync digest lists shared objects only, by id, with the owner's life for a copy") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 2), Enemy(0x200, 0x22, 2)});
    CHECK(sync.DigestEntries().empty());  // no owner news yet: not shared
    Own(sync, *sync.IdOf(0x100), 1, 3);
    Own(sync, *sync.IdOf(0x200), 2);
    Tick(sync, 100 * kMs, {Enemy(0x100, 0x11, 1), Enemy(0x200, 0x22, 2)});
    const auto entries = sync.DigestEntries();
    REQUIRE(entries.size() == 2);
    const auto field = [](const CoopDigest::Entry& e, const std::string& key) {
        for (const auto& [k, v] : e.fields) {
            if (k == key) return v;
        }
        return std::string("(none)");
    };
    CHECK(entries[0].id.value == 0x11);
    CHECK(field(entries[0], "name") == "Enemy_Stalchild");
    CHECK(field(entries[0], "owner") == "1");
    CHECK(field(entries[0], "epoch") == "3");
    CHECK(field(entries[0], "life") == "1");
    CHECK(field(entries[0], "dead") == "0");
    CHECK(field(entries[0], "local.owner_life") == "(none)");  // ours: no owner samples
    CHECK(entries[1].id.value == 0x22);
    CHECK(field(entries[1], "owner") == "2");
    CHECK(field(entries[1], "life") == "2");
}

TEST_CASE("objects: a hit replayed on a copy holds nothing back: the owner's reaction is shown (phase 4)") {
    // A copy of player 2's Stalchild; its owner hits it (life 2 -> 1) while it still sends 'Run'.
    Sync copy;
    copy.SetHurt(true);  // the hit replay (on in the game: CoopObjects' replay_)
    Seen c = Enemy(0x200, 0x11, 2);
    c.animation = proto::Animation{"Run", 0.0f, 1.0f};
    Tick(copy, 0, {c}, 1);
    const proto::ObjectId id = *copy.IdOf(0x200);
    Own(copy, id, 2);
    proto::ObjectSample s;
    s.player_number = 2;
    s.id = id;
    s.state.time = {1000 * kMs, 1};
    s.state.position = proto::Vec3{0.0f, 0.0f, 0.0f};
    s.state.animation = proto::Animation{"Run", 10.0f, 1.0f};
    s.state.life = proto::ObjectLife{1, 2};
    copy.Receive(s);
    auto step = Tick(copy, 1010 * kMs, {c}, 1);
    REQUIRE(step.writes.size() == 1);
    CHECK(step.writes[0].hurt == 1);  // the replayed hit (its own game plays the reaction)
    // Its own game plays 'Damage_Single' now: not let through (design-enemy-sync phase 4, no kReactHoldUs): the
    // owner's 'Run' stays wished until the owner's own reaction comes.
    c.animation = proto::Animation{"Damage_Single", 1.0f, 1.0f};
    Tick(copy, 1030 * kMs, {c}, 1);
    std::vector<CoopObjects::PlayWish> plays;
    copy.Plays(1040 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Run");
    // The owner's own reaction (to its own hit) comes: played where its place is (sync all S2).
    s.state.time = {1100 * kMs, 1};
    s.state.animation = proto::Animation{"Damage_Back", 0.0f, 1.0f};
    copy.Receive(s);
    Tick(copy, 1110 * kMs, {c}, 1);
    plays.clear();
    copy.Plays(1120 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Run");
    plays.clear();
    copy.Plays(1210 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Damage_Back");
    // Then the owner's 'Run' again.
    s.state.time = {1900 * kMs, 1};
    s.state.animation = proto::Animation{"Run", 0.0f, 1.0f};
    copy.Receive(s);
    Tick(copy, 1910 * kMs, {c}, 1);
    plays.clear();
    copy.Plays(2010 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Run");

    // A second Stalchild whose owner's sample already shows its reaction: nothing held, the owner's plays.
    Sync other;
    other.SetHurt(true);
    Seen d = Enemy(0x300, 0x12, 2);
    Tick(other, 0, {d}, 1);
    const proto::ObjectId id2 = *other.IdOf(0x300);
    Own(other, id2, 2);
    proto::ObjectSample t = s;
    t.id = id2;
    t.state.time = {1000 * kMs, 1};
    t.state.animation = proto::Animation{"Damage_Front", 0.0f, 1.0f};
    t.state.life = proto::ObjectLife{1, 2};
    other.Receive(t);
    REQUIRE(Tick(other, 1010 * kMs, {d}, 1).writes.size() == 1);
    plays.clear();
    other.Plays(1020 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].name == "Damage_Front");
}

TEST_CASE("objects: an enemy a game makes during play is shared, made in every game, never twice (row 348)") {
    using CoopObjects::IsRunTimeSpawn;
    CHECK(IsRunTimeSpawn("Enemy_Wolfos"));
    CHECK(IsRunTimeSpawn("Enemy_Keese"));
    CHECK(IsRunTimeSpawn("Enemy_Peahat_Larva"));        // summoned by the Peahat in a fight
    CHECK_FALSE(IsRunTimeSpawn("Enemy_Gohma_Larva"));   // the hatch rules (gohma-larva, boss-larva-0116)
    CHECK_FALSE(IsRunTimeSpawn("Enemy_Stalchild"));     // rolled: its own rule
    CHECK_FALSE(IsRunTimeSpawn("Enemy_Poe"));
    CHECK_FALSE(IsRunTimeSpawn("Enemy_Gohma_Egg"));
    CHECK_FALSE(IsRunTimeSpawn("Enemy_Floormaster_Little"));
    CHECK_FALSE(IsRunTimeSpawn("Enemy_BabyDodongo"));   // a boss minion: MinionMaker
    CHECK_FALSE(IsRunTimeSpawn("Enemy_DungeonBoss_Gohma"));
    CHECK_FALSE(IsRunTimeSpawn("Enemy_DungeonBoss_Morpha_Tentacle"));
    CHECK_FALSE(IsRunTimeSpawn("Enemy_MiddleBoss_DarkLink"));
    CHECK_FALSE(IsRunTimeSpawn("Enemy_Dodongo_Attention"));  // a part made with its root
    CHECK_FALSE(IsRunTimeSpawn("Enemy_Wolfos_Dictionary"));
    CHECK_FALSE(IsRunTimeSpawn("Enemy_Skulltula_Gold"));
    CHECK_FALSE(IsRunTimeSpawn("Obj_Pot"));

    const std::string wolfos = "Enemy_Wolfos";
    const Seen placed = Enemy(0x10, 0x77, 2, 50.0f, wolfos);

    // A (player 1): a hashless one there as the scene loads keeps its order id; one made later is shared.
    Sync a;
    CHECK(All<proto::ObjectSpawn>(Tick(a, 0, {placed, Enemy(0x20, ~0ULL, 2, 60.0f, wolfos)}, 1)).empty());
    CHECK(a.IdOf(0x20)->kind == proto::ObjectKind::placed);
    const Seen made_a = Enemy(0x100, ~0ULL, 2, 5.0f, wolfos);
    const auto from_a = All<proto::ObjectSpawn>(Tick(a, 5000 * kMs, {placed, made_a}, 1));
    REQUIRE(from_a.size() == 1);
    CHECK(from_a[0].id.kind == proto::ObjectKind::made);
    CHECK(from_a[0].id.maker == 1);
    CHECK(from_a[0].actor == wolfos);
    CHECK(a.OwnerOf(from_a[0].id) == 1);
    CHECK(a.Removes().empty());
    // No life: a helper actor, not shared as a spawn.
    Seen helper = Enemy(0x180, ~0ULL, 0, 9.0f, "Enemy_Wolfos_Helper");
    helper.life.reset();
    CHECK(All<proto::ObjectSpawn>(Tick(a, 5100 * kMs, {placed, made_a, helper}, 1)).empty());

    // B (player 2) never made it: it is made here, A's to own.
    Sync b;
    Tick(b, 0, {placed}, 2);
    b.Receive(from_a[0]);
    Tick(b, 5100 * kMs, {placed}, 2);
    const auto creates = b.Creates();
    REQUIRE(creates.size() == 1);
    CHECK(creates[0].name == wolfos);
    CHECK(b.OwnerOf(from_a[0].id) == 1);
    // B's own game then makes the same one there too: waited for (it may be A's copy being bound), then deleted.
    const Seen own_b = Enemy(0x500, ~0ULL, 2, 6.0f, wolfos);
    CHECK(All<proto::ObjectSpawn>(Tick(b, 5200 * kMs, {placed, own_b}, 2)).empty());
    CHECK(All<proto::ObjectSpawn>(Tick(b, 8300 * kMs, {placed, own_b}, 2)).empty());
    CHECK(b.Removes() == std::vector<std::uint64_t>{0x500});
    // A second one of B's own near: A's one spawn stood for one only, so this one is B's to share.
    const auto second = All<proto::ObjectSpawn>(Tick(b, 8400 * kMs, {placed, own_b, Enemy(0x510, ~0ULL, 2, 7.0f, wolfos)}, 2));
    REQUIRE(second.size() == 1);
    CHECK(second[0].id.maker == 2);
    // Far from A's spawn: B's own, shared.
    const auto far = All<proto::ObjectSpawn>(
        Tick(b, 8500 * kMs, {placed, own_b, Enemy(0x510, ~0ULL, 2, 7.0f, wolfos), Enemy(0x520, ~0ULL, 2, 200.0f, wolfos)}, 2));
    REQUIRE(far.size() == 1);
    CHECK(far[0].id.maker == 2);

    // Review c123-28: B walks over 30 s later and its own spawner makes the same one there, while A's (made here,
    // walked off 25 m chasing) still fights: A's stands for it, ours goes, nothing new is shared.
    Sync e;  // player 2
    Tick(e, 0, {placed}, 2);
    e.Receive(from_a[0]);
    Tick(e, 5100 * kMs, {placed}, 2);
    REQUIRE(e.Creates().size() == 1);
    proto::ObjectSample moved;
    moved.player_number = 1;
    moved.id = from_a[0].id;
    moved.state.time = {20000 * kMs, 0};
    moved.state.position = proto::Vec3{30.0f, 0.0f, 0.0f};
    e.Receive(moved);
    Tick(e, 20000 * kMs, {placed}, 2);
    const Seen own_late = Enemy(0x700, ~0ULL, 2, 5.0f, wolfos);
    CHECK(All<proto::ObjectSpawn>(Tick(e, 35000 * kMs, {placed, own_late}, 2)).empty());
    CHECK(e.Removes() == std::vector<std::uint64_t>{0x700});
    CHECK_FALSE(e.IdOf(0x700));
    // Review c123-28 nit: it left the walk (deleted); a later one of ours that the game puts at the same address is
    // a new enemy: shared, not deleted (A's spawn stood for one only).
    Tick(e, 35100 * kMs, {placed}, 2);
    const auto reused = All<proto::ObjectSpawn>(Tick(e, 60000 * kMs, {placed, Enemy(0x700, ~0ULL, 2, 5.0f, wolfos)}, 2));
    REQUIRE(reused.size() == 1);
    CHECK(reused[0].id.maker == 2);
    CHECK(e.Removes().empty());

    // Both games make it at once and each shares its own: the lower number's is the one.
    Sync c;  // player 2
    Tick(c, 0, {placed}, 2);
    const auto from_c = All<proto::ObjectSpawn>(Tick(c, 5000 * kMs, {placed, Enemy(0x300, ~0ULL, 2, 5.5f, wolfos)}, 2));
    REQUIRE(from_c.size() == 1);
    CHECK(from_c[0].id.maker == 2);
    a.Receive(from_c[0]);
    const Step a_after = Tick(a, 5300 * kMs, {placed, made_a}, 1);
    CHECK(All<proto::ObjectRemove>(a_after).empty());  // A keeps its own
    CHECK(a.Creates().empty());                          // and makes none of player 2's
    c.Receive(from_a[0]);
    const Step c_after = Tick(c, 5300 * kMs, {placed, Enemy(0x300, ~0ULL, 2, 5.5f, wolfos)}, 2);
    const auto gone = All<proto::ObjectRemove>(c_after);
    REQUIRE(gone.size() == 1);
    CHECK(gone[0].reason == proto::RemoveReason::gone);
    CHECK(gone[0].id == from_c[0].id);
    CHECK(c.Creates().size() == 1);  // A's
    Tick(c, 8400 * kMs, {placed, Enemy(0x300, ~0ULL, 2, 5.5f, wolfos)}, 2);
    CHECK(c.Removes() == std::vector<std::uint64_t>{0x300});
}

TEST_CASE("objects: an enemy with no placement hash that slept off the walk comes back as itself, not as a new one") {
    // fix-enemy-double-on-return-0152: both games made the same two at the scene's load (order ids). Player 2 goes far,
    // comes back, and its game wakes the same actors: shared as spawns, player 1 saw each of them double.
    const std::string baba = "Enemy_Dekubaba";
    const auto at = [&](std::uint64_t address, float x, std::uint64_t record, std::uint32_t generation) {
        Seen s = Enemy(address, ~0ULL, 2, x, baba);
        s.body = CoopActorLive::Body{record, generation};
        return s;
    };
    const Seen b1 = at(0x100, 5.0f, 0x9000, 7), b2 = at(0x200, 6.0f, 0x9100, 8);  // 1 m apart
    Sync a, b;
    Tick(a, 0, {Enemy(0x700, ~0ULL, 2, 5.0f, baba), Enemy(0x800, ~0ULL, 2, 6.0f, baba)}, 1);
    Tick(b, 0, {b1, b2}, 2);
    const proto::ObjectId id1 = *b.IdOf(0x100), id2 = *b.IdOf(0x200);
    CHECK(id1.kind == proto::ObjectKind::placed);
    CHECK_FALSE(id1 == id2);
    CHECK(*a.IdOf(0x700) == id1);
    CHECK(*a.IdOf(0x800) == id2);
    for (std::uint64_t t = 1000; t <= 20'000; t += 500) Tick(b, t * kMs, {}, 2);
    REQUIRE_FALSE(b.IdOf(0x100).has_value());

    SUBCASE("the same actors: the ids they had, nothing announced, and both stay") {
        CHECK(All<proto::ObjectSpawn>(Tick(b, 21'000 * kMs, {b2}, 2)).empty());  // (in another order)
        CHECK(All<proto::ObjectSpawn>(Tick(b, 21'500 * kMs, {b1, b2}, 2)).empty());
        CHECK(*b.IdOf(0x100) == id1);
        CHECK(*b.IdOf(0x200) == id2);
        CHECK(b.Removes().empty());
        // And once more.
        for (std::uint64_t t = 22'000; t <= 40'000; t += 500) Tick(b, t * kMs, {}, 2);
        CHECK(All<proto::ObjectSpawn>(Tick(b, 41'000 * kMs, {b1, b2}, 2)).empty());
        CHECK(*b.IdOf(0x100) == id1);
    }
    SUBCASE("another actor of that name at the address: a new enemy, shared") {
        const auto spawns = All<proto::ObjectSpawn>(Tick(b, 21'000 * kMs, {at(0x100, 5.0f, 0x9000, 9), b2}, 2));
        REQUIRE(spawns.size() == 1);
        CHECK(spawns[0].id.kind == proto::ObjectKind::made);
        CHECK(*b.IdOf(0x200) == id2);
    }
    SUBCASE("one that left dead and is alive again: a spawner's next enemy, a new one") {
        Tick(b, 21'000 * kMs, {b1, b2}, 2);
        Seen dead = b1;
        dead.life->life = 0;
        Tick(b, 21'500 * kMs, {dead, b2}, 2);
        for (std::uint64_t t = 22'000; t <= 30'000; t += 500) Tick(b, t * kMs, {b2}, 2);
        const auto spawns = All<proto::ObjectSpawn>(Tick(b, 31'000 * kMs, {b1, b2}, 2));
        REQUIRE(spawns.size() == 1);
        CHECK_FALSE(*b.IdOf(0x100) == id1);
        CHECK(*b.IdOf(0x200) == id2);
    }
    SUBCASE("its body read only after it was first seen: known all the same") {
        Sync c;
        Seen early = b1;
        early.body.reset();
        Tick(c, 0, {early}, 2);
        const proto::ObjectId id = *c.IdOf(0x100);
        Tick(c, 500 * kMs, {b1}, 2);
        for (std::uint64_t t = 1000; t <= 20'000; t += 500) Tick(c, t * kMs, {}, 2);
        CHECK(All<proto::ObjectSpawn>(Tick(c, 21'000 * kMs, {b1}, 2)).empty());
        CHECK(*c.IdOf(0x100) == id);
    }
    SUBCASE("another scene since: nothing is kept") {
        Tick(b, 21'000 * kMs, {}, 2, "Other");
        Tick(b, 22'000 * kMs, {}, 2);
        Tick(b, 30'000 * kMs, {b1}, 2);
        CHECK_FALSE(*b.IdOf(0x100) == id2);
        CHECK(b.IdOf(0x100)->kind == proto::ObjectKind::made);
    }
}

TEST_CASE("objects: a boss sample with no shots clears the copy's owner shots (Twinrova hand-over)") {
    const std::string twinrova = "Enemy_DungeonBoss_Twinrova";
    Sync owner;
    Seen e = Enemy(0x100, 0x11, 12, 0.0f, twinrova);
    e.bsa = proto::BossBsa{1, 2, std::nullopt, {}};
    e.shots = proto::BossShots{1, {{1, "Twinrova_Bullet_FireBullet", {1.0f, 2.0f, 3.0f}}}};
    Tick(owner, 0, {e});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1, 4);
    auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
    REQUIRE(samples.size() == 1);
    REQUIRE(samples[0].state.shots);
    // The owner's empty tail goes out too.
    e.shots = proto::BossShots{1, {}};
    e.bsa = proto::BossBsa{2, 3, std::nullopt, {}};
    auto tail = All<proto::ObjectSample>(Tick(owner, 200 * kMs, {e}));
    REQUIRE(tail.size() == 1);
    REQUIRE(tail[0].state.shots);
    CHECK(tail[0].state.shots->recent.empty());

    Sync copy;
    Seen c = Enemy(0x200, 0x11, 12, 0.0f, twinrova);
    Tick(copy, 0, {c}, 2);
    Own(copy, id, 1, 4);
    proto::ObjectSample s = samples[0];
    s.player_number = 1;
    s.state.time = {1000 * kMs, 1};
    copy.Receive(s);
    Tick(copy, 1010 * kMs, {c}, 2);
    auto in = copy.BossShotsIn(2000 * kMs);
    REQUIRE(in.size() == 1);
    CHECK(in[0].second.recent.size() == 1);
    // The tail was missed: the next sample has no shots at all. None is awake there now.
    s.state.shots.reset();
    s.state.time = {1100 * kMs, 1};
    copy.Receive(s);
    Tick(copy, 1110 * kMs, {c}, 2);
    in = copy.BossShotsIn(2000 * kMs);
    REQUIRE(in.size() == 1);
    CHECK(in[0].second.recent.empty());
}

// design-boss-copies-0152 P2: a boss copy of player 1's in player 2's game, its owner's samples 66 ms apart, each 20 ms on
// the way: 'Walk', and from kAttackMs on 'Attack' with its verb, order, part order, look and eye slot.
namespace {
struct ShownBoss {
    static constexpr std::uint64_t kStepMs = 66;
    static constexpr std::uint64_t kAttackMs = 10'000;
    Sync copy;
    Seen seen;
    proto::ObjectId id;
    proto::ObjectSample s;

    explicit ShownBoss(const std::string& name) : seen(Enemy(0x200, 0x11, 12, 0.0f, name)) {
        seen.animation = proto::Animation{"Walk", 0.0f, 1.0f};
        Tick(copy, 0, {seen}, 2);
        id = *copy.IdOf(0x200);
        Own(copy, id, 1, 4);
        Tick(copy, 10 * kMs, {seen}, 2);
        s.player_number = 1;
        s.epoch = 4;
        s.id = id;
    }
    static proto::BossLookIk Look(float x) { return {{{0x1234, 0, 0, {x, 2.0f, 3.0f}, {}, 0, true, 1}}}; }
    // The owner's state at `ms`, into the copy (a walk later than it was sent).
    void Send(std::uint64_t ms) {
        const bool attack = ms >= kAttackMs;
        const std::uint32_t seq = attack ? 2 : 1;
        const float since = static_cast<float>(attack ? ms - kAttackMs : ms) * 0.03f;
        s.state.time = {ms * kMs, 1};
        s.state.position = proto::Vec3{static_cast<float>(ms) * 0.001f, 0.0f, 0.0f};
        s.state.animation = proto::Animation{attack ? "Attack" : "Walk", since, 1.0f};
        s.state.slots = std::vector<proto::SlotAnimation>{{1, {attack ? "Eye_Open" : "Eye_Close", since, 1.0f}}};
        s.state.anim_plays = std::vector<std::uint8_t>{static_cast<std::uint8_t>(seq), static_cast<std::uint8_t>(seq)};
        s.state.bsa = proto::BossBsa{seq, attack ? 7 : 3, std::nullopt, {}};
        s.state.variants = proto::BossVariants{};
        s.state.orders = proto::BossOrders{seq, {{seq, 7, {}}}};
        s.state.part_orders = proto::BossPartOrders{{{1, proto::BossOrders{seq, {{seq, 7, {}}}}}}};
        s.state.look_ik = Look(static_cast<float>(seq));
        copy.Receive(s);
        Tick(copy, (ms + 20) * kMs, {seen}, 2);
    }
    std::vector<CoopObjects::PlayWish> Plays(std::uint64_t ms) const {
        std::vector<CoopObjects::PlayWish> out;
        copy.Plays(ms * kMs, out);
        return out;
    }
};
} // namespace

TEST_CASE("objects: a boss copy's animation, verbs, orders and look start where its place is shown (boss copies P2)") {
    // Two bosses and a mini-boss: one rule for all of them.
    for (const std::string name : {"Enemy_DungeonBoss_Gohma", "Enemy_DungeonBoss_Dodongo", "Enemy_MiddleBoss_Poe_Meg"}) {
        CAPTURE(name);
        REQUIRE(CoopObjects::IsBossOrPart(name));
        ShownBoss b(name);
        const std::uint64_t behind = Sync::ShownDelayUs(1) / kMs;
        const std::uint64_t first = ShownBoss::kAttackMs - 20 * ShownBoss::kStepMs;
        std::uint64_t next = first;
        // The copy's own AS slot, as the Mover plays and frames it.
        std::string playing;
        float frame = 0.0f;
        std::uint64_t sample = 0, last = 0, started = 0;
        int sets = 0;
        for (std::uint64_t now = first + 20; now < ShownBoss::kAttackMs + 2200; now += 4) {
            for (; next + 20 <= now; next += ShownBoss::kStepMs) {
                b.Send(next);
            }
            const auto plays = b.Plays(now);
            REQUIRE(plays.size() == 2);
            const bool reached = now >= ShownBoss::kAttackMs + behind;
            CAPTURE(now);
            // Everything turns at the one draw where the owner's place at its attack is reached.
            REQUIRE(plays[0].name == (reached ? "Attack" : "Walk"));
            REQUIRE(plays[1].name == (reached ? "Eye_Open" : "Eye_Close"));
            REQUIRE(plays[0].play_count == (reached ? 2 : 1));
            REQUIRE(b.copy.BossVerbsIn(now * kMs).at(0).second.seq == (reached ? 2u : 1u));
            REQUIRE(b.copy.BossVariantsIn(0x200, now * kMs).has_value());
            REQUIRE(b.copy.BossOrdersIn(now * kMs).at(0).second.seq == (reached ? 2u : 1u));
            REQUIRE(b.copy.BossPartOrdersIn(now * kMs).at(0).second.parts.at(0).orders.seq == (reached ? 2u : 1u));
            REQUIRE(b.copy.BossLookIn(0x200, now * kMs) == ShownBoss::Look(reached ? 2.0f : 1.0f));
            if (playing != plays[0].name) {
                playing = plays[0].name;
                frame = plays[0].frame;
                if (reached) {
                    started = now;
                    CHECK(frame <= 1.0f);
                }
            } else {
                frame += static_cast<float>(now - last) * 0.03f;
                if (plays[0].sample != sample && std::abs(frame - plays[0].frame) > CoopNpcAnim::kFrameSlack) {
                    ++sets;
                    frame = plays[0].frame;
                }
            }
            sample = plays[0].sample;
            last = now;
        }
        CHECK(started >= ShownBoss::kAttackMs + behind);
        CHECK(started < ShownBoss::kAttackMs + behind + 4);
        CHECK(sets == 0);
    }
}

TEST_CASE("objects: a boss copy never goes back to an older sample when its owner's delay grows (boss copies P2)") {
    ShownBoss b("Enemy_DungeonBoss_Gohma");
    b.Send(ShownBoss::kAttackMs - 66);
    b.Send(ShownBoss::kAttackMs);
    const std::uint64_t reached = ShownBoss::kAttackMs + Sync::ShownDelayUs(1) / kMs + 2;
    REQUIRE(b.Plays(reached).at(0).name == "Attack");
    REQUIRE(b.copy.BossOrdersIn(reached * kMs).at(0).second.seq == 2);
    // The shown time 20 ms back (as a raise of the copy delay, or the server clock set right, makes it).
    const std::uint64_t back = reached - 20;
    const auto plays = b.Plays(back);
    REQUIRE(plays.size() == 2);
    CHECK(plays[0].name == "Attack");
    CHECK(plays[1].name == "Eye_Open");
    CHECK(plays[0].frame == 0.0f);
    CHECK(b.copy.BossVerbsIn(back * kMs).at(0).second.seq == 2);
    CHECK(b.copy.BossOrdersIn(back * kMs).at(0).second.seq == 2);
    CHECK(b.copy.BossPartOrdersIn(back * kMs).at(0).second.parts.at(0).orders.seq == 2);
    CHECK(b.copy.BossLookIn(0x200, back * kMs) == ShownBoss::Look(2.0f));
    // A new owner's samples are shown at its own time: nothing of the old one's is held.
    REQUIRE(b.Plays(ShownBoss::kAttackMs + 400).size() == 2);
    Own(b.copy, b.id, 3, 5);
    b.s.player_number = 3;
    b.s.epoch = 5;
    b.Send(ShownBoss::kAttackMs + 66);
    b.Send(ShownBoss::kAttackMs + 132);
    CHECK(b.Plays(ShownBoss::kAttackMs + 153).at(0).sample == (ShownBoss::kAttackMs + 66) * kMs);
}

TEST_CASE("objects: a joiner's boss copy and one of a new owner play the first sample at once (boss copies P2)") {
    ShownBoss b("Enemy_DungeonBoss_Gohma");
    b.Send(ShownBoss::kAttackMs);
    auto plays = b.Plays(ShownBoss::kAttackMs + 20);
    REQUIRE(plays.size() == 2);
    CHECK(plays[0].name == "Attack");  // (nothing older is known: placed there and played)
    CHECK(b.copy.BossVerbsIn((ShownBoss::kAttackMs + 20) * kMs).at(0).second.seq == 2);
    // Player 3's now: where our copy stood is kept for its place, which is no sample of an animation. The old owner's
    // runs on, every slot, as that owner's (sync-all S5).
    Own(b.copy, b.id, 3, 5);
    Tick(b.copy, (ShownBoss::kAttackMs + 40) * kMs, {b.seen}, 2);
    plays = b.Plays(ShownBoss::kAttackMs + 41);
    REQUIRE(plays.size() == 2);
    CHECK(plays[0].name == "Attack");
    CHECK(plays[0].owner == 1);
    CHECK(plays[1].name == "Eye_Open");
    CHECK(b.copy.BossVerbsIn((ShownBoss::kAttackMs + 41) * kMs).empty());  // (none of its verbs)
    b.s.player_number = 3;
    b.s.epoch = 5;
    b.Send(ShownBoss::kAttackMs + 66);
    plays = b.Plays(ShownBoss::kAttackMs + 86);
    REQUIRE(plays.size() == 2);
    CHECK(plays[0].name == "Attack");
    CHECK(b.copy.BossVerbsIn((ShownBoss::kAttackMs + 86) * kMs).size() == 1);
}

TEST_CASE("objects: a take-over goes on from the old owner's newest verb, shown here or not (boss copies P2)") {
    struct Case {
        std::uint8_t next_owner;  // us, another player
        const char* name;
    };
    for (const Case& c : {Case{2, "Enemy_DungeonBoss_Gohma"}, Case{3, "Enemy_DungeonBoss_Gohma"},
                          Case{2, "Enemy_Stalchild"}, Case{3, "Enemy_Stalchild"}}) {  // (sync all S2: a plain one too)
        const std::uint8_t next_owner = c.next_owner;
        CAPTURE(static_cast<int>(next_owner));
        CAPTURE(c.name);
        ShownBoss b(c.name);
        b.Send(ShownBoss::kAttackMs - 132);
        b.Send(ShownBoss::kAttackMs - 66);
        b.Send(ShownBoss::kAttackMs);
        const std::uint64_t now = (ShownBoss::kAttackMs + 25) * kMs;
        CHECK(b.copy.BossVerbsIn(now).at(0).second.seq == 1);  // (its attack not shown yet)
        CHECK(b.copy.TakeHandedStates().empty());
        Own(b.copy, b.id, next_owner, 5);
        Tick(b.copy, now, {b.seen}, 2);
        const auto handed = b.copy.TakeHandedStates();
        REQUIRE(handed.size() == 1);
        CHECK(handed[0].address == 0x200);
        REQUIRE(handed[0].bsa);
        CHECK(handed[0].bsa->seq == 2);
        CHECK(handed[0].variants);
        REQUIRE(handed[0].orders);
        CHECK(handed[0].orders->seq == 2);
        REQUIRE(handed[0].part_orders);
        CHECK(handed[0].part_orders->parts.at(0).orders.seq == 2);
        CHECK(b.copy.TakeHandedStates().empty());  // once
        CHECK(b.copy.BossVerbsIn(now).empty());    // nothing of the old owner's as the new one's
    }
}

TEST_CASE("objects: the owner's short stun, still shown on our boss copy, is no stun of ours (boss copies P2)") {
    ShownBoss b("Enemy_DungeonBoss_Gohma");
    const auto send = [&b](std::uint64_t ms, const char* animation) {
        b.s.state.time = {ms * kMs, 1};
        b.s.state.position = proto::Vec3{};
        b.s.state.animation = proto::Animation{animation, 0.0f, 1.0f};
        b.copy.Receive(b.s);
        return Tick(b.copy, (ms + 20) * kMs, {b.seen}, 2);
    };
    send(1000, "Walk");
    send(1066, "Stun");
    send(1132, "Walk");  // up again there before the copy lies down here
    const std::uint64_t shown = 1066 + Sync::ShownDelayUs(1) / kMs + 4;
    REQUIRE(b.Plays(shown).at(0).name == "Stun");
    b.seen.animation = proto::Animation{"Stun", 0.0f, 1.0f};
    CHECK(All<proto::Damage>(Tick(b.copy, shown * kMs, {b.seen}, 2)).empty());
    CHECK(b.copy.TakeOwnStuns().empty());
}

// design-sync-all-0152 S2: the same one moment for every other copy its owner animates.
TEST_CASE("objects: an enemy's, a townsperson's and an animal's animation starts where its place is shown (sync all S2)") {
    for (const std::string name : {"Enemy_Stalchild", "Enemy_Octorok", "Npc_Hylia_Woman_001", "Animal_Cucco"}) {
        CAPTURE(name);
        REQUIRE_FALSE(CoopObjects::IsBossOrPart(name));
        ShownBoss b(name);
        const std::uint64_t behind = Sync::ShownDelayUs(1) / kMs;
        const std::uint64_t first = ShownBoss::kAttackMs - 20 * ShownBoss::kStepMs;
        std::uint64_t next = first;
        std::string playing;
        float frame = 0.0f;
        std::uint64_t sample = 0, last = 0, started = 0;
        int sets = 0;
        for (std::uint64_t now = first + 20; now < ShownBoss::kAttackMs + 2200; now += 4) {
            CAPTURE(now);
            for (; next + 20 <= now; next += ShownBoss::kStepMs) {
                b.Send(next);
            }
            const auto plays = b.Plays(now);
            REQUIRE_FALSE(plays.empty());
            const bool reached = now >= ShownBoss::kAttackMs + behind;
            REQUIRE(plays[0].name == (reached ? "Attack" : "Walk"));
            REQUIRE(b.copy.BossVerbsIn(now * kMs).at(0).second.seq == (reached ? 2u : 1u));
            std::vector<CoopObjects::PoseWrite> poses;
            b.copy.Poses(now * kMs, poses);
            REQUIRE(poses.size() == 1);
            if (now > first + 200) {  // (its place is of that moment too: the owner walks 1 m a second)
                CHECK(std::abs(poses[0].position[0] - static_cast<float>(now - behind) * 0.001f) < 0.01f);
            }
            if (playing != plays[0].name) {
                playing = plays[0].name;
                frame = plays[0].frame;
                if (reached) {
                    started = now;
                    CHECK(frame <= 1.0f);
                }
            } else {
                frame += static_cast<float>(now - last) * 0.03f;
                if (plays[0].sample != sample && std::abs(frame - plays[0].frame) > CoopNpcAnim::kFrameSlack) {
                    ++sets;
                    frame = plays[0].frame;
                }
            }
            sample = plays[0].sample;
            last = now;
        }
        CHECK(started >= ShownBoss::kAttackMs + behind);
        CHECK(started < ShownBoss::kAttackMs + behind + 17);
        CHECK(sets == 0);
    }
}

TEST_CASE("objects: a copy still showing its owner's last move does not wake for our Link (sync all S2)") {
    // The owner's changes its move every 132 ms: our copy, 5 m from our Link, plays what it is given (a guard's reaction
    // too). One that plays its own AI's move wakes as before.
    struct Case {
        const char* name;
        const char* a;
        const char* b;
    };
    for (const Case& c : {Case{"Enemy_Stalchild", "Walk", "Turn"},
                          Case{"Npc_Hylia_Soldier_SecurityGuard", "Notice", "Walk"}}) {
        CAPTURE(c.name);
        for (const bool own : {false, true}) {
            CAPTURE(own);
            Sync sync;
            sync.SetWake(true);
            sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
            Seen seen = Acting(0x100, 0x11, 2, 5.0f, "Wait", c.name);
            Tick(sync, 0, {seen});
            const proto::ObjectId id = *sync.IdOf(0x100);
            Own(sync, id, 2);
            bool targeting = false;
            std::uint64_t next = 1000;
            for (std::uint64_t now = 1020; now < 5000; now += 33) {
                for (; next + 20 <= now; next += 66) {
                    sync.Receive(OwnerSample(id, 2, next * kMs, 5.0f, 2, (next - 1000) / 132 % 2 == 0 ? c.a : c.b));
                }
                for (const auto& p : All<proto::ObjectPresent>(Tick(sync, now * kMs, {seen}))) {
                    targeting = targeting || (p.objects[0].flags & kTargeting) != 0;
                }
                std::vector<CoopObjects::PlayWish> plays;
                sync.Plays(now * kMs, plays);
                REQUIRE(plays.size() == 1);
                seen.animation = proto::Animation{own ? "Alert" : plays[0].name, 0.0f, 1.0f};
            }
            CHECK(targeting == own);
        }
    }
}

TEST_CASE("objects: a copy its owner has just put down is not taken for one our Link carries (sync all S2)") {
    Sync sync;
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Seen seen = Acting(0x200, 0x22, 1, 1.0f, "Wait", "Animal_Cucco");
    Tick(sync, 0, {seen});
    const proto::ObjectId id = *sync.IdOf(0x200);
    Own(sync, id, 2);
    std::uint64_t next = 1000;
    for (std::uint64_t now = 1020; now < 4000; now += 33) {
        CAPTURE(now);
        for (; next + 20 <= now; next += 66) {
            sync.Receive(OwnerSample(id, 2, next * kMs, 1.0f, 1, next < 2000 ? "Lifted" : "Walk"));
        }
        Tick(sync, now * kMs, {seen});
        CHECK_FALSE(sync.AreaClaim(0x200, now * kMs));
        std::vector<CoopObjects::PlayWish> plays;
        sync.Plays(now * kMs, plays);
        REQUIRE(plays.size() == 1);
        seen.animation = proto::Animation{plays[0].name, 0.0f, 1.0f};
    }
    // Our Link lifts it then: ours as before.
    seen.animation = proto::Animation{"Lifted", 0.0f, 1.0f};
    Tick(sync, 4000 * kMs, {seen});
    CHECK(sync.AreaClaim(0x200, 4000 * kMs));
}

TEST_CASE("objects: the owner's answer to our hit comes with its verbs, and our next hit does not take it back (sync all S2)") {
    ShownBoss b("Enemy_Stalchild");
    b.seen.life = proto::ObjectLife{5, 5};
    const auto hit = [&b](std::uint64_t ms, std::int32_t life) {
        b.seen.life = proto::ObjectLife{life, 5};
        Tick(b.copy, ms * kMs, {b.seen}, 2);
    };
    const auto shows = [&b](std::uint64_t ms, const char* name, std::uint32_t seq) {
        CAPTURE(ms);
        const auto plays = b.Plays(ms);
        REQUIRE_FALSE(plays.empty());
        CHECK(plays[0].name == name);
        CHECK(b.copy.BossVerbsIn(ms * kMs).at(0).second.seq == seq);
    };
    for (std::uint64_t ms = 5000; ms <= 5330; ms += 66) {
        b.Send(ms);
    }
    hit(5352, 4);
    shows(5354, "Walk", 1);
    // The owner's answer: its reaction and the verb of it, in one sample.
    b.s.state.time = {5396 * kMs, 1};
    b.s.state.position = proto::Vec3{5.396f, 0.0f, 0.0f};
    b.s.state.animation = proto::Animation{"Damage_Front", 0.0f, 1.0f};
    b.s.state.bsa = proto::BossBsa{2, 9, std::nullopt, {}};
    b.copy.Receive(b.s);
    Tick(b.copy, 5410 * kMs, {b.seen}, 2);
    shows(5412, "Damage_Front", 2);
    hit(5430, 3);  // our second hit, the first one's answer not at its place yet
    for (std::uint64_t ms = 5432; ms < 5700; ms += 8) {
        shows(ms, "Damage_Front", 2);
    }
}

// design-boss-copies-0152 P4: ShownBoss, and what its owner's shots say: call 1 (prepare) while it walks, call 2 (shoot) in
// the sample its 'Attack' starts in, the bullet awake and the field it leaves from there on.
namespace {
struct ShownThrower : ShownBoss {
    using ShownBoss::ShownBoss;
    void Throw(std::uint64_t ms) {
        const bool thrown = ms >= kAttackMs;
        proto::BossShooterCall prepare, shoot;
        prepare.seq = 1;
        prepare.key = 0x77;
        prepare.index = 0;
        shoot = prepare;
        shoot.seq = 2;
        shoot.kind = proto::BossShooterKind::shoot;
        shoot.asked = 0;
        s.state.shooter = proto::BossShooterCalls{1, {prepare}};
        s.state.shots = proto::BossShots{0, {}};
        s.state.shot_fields = proto::ShotFields{0, {}, {}};
        if (thrown) {
            s.state.shooter = proto::BossShooterCalls{2, {prepare, shoot}};
            s.state.shots = proto::BossShots{1, {{1, "Bullet", {1.0f, 2.0f, 3.0f}}}};
            s.state.shot_fields = proto::ShotFields{1, {}, {1}};
        }
        Send(ms);
    }
    std::uint32_t Calls(std::uint64_t ms) const { return copy.BossShooterIn(ms * kMs).at(0).second.seq; }
    std::uint32_t Shots(std::uint64_t ms) const { return copy.BossShotsIn(ms * kMs).at(0).second.seq; }
};
} // namespace

TEST_CASE("objects: a boss copy's shot leaves in the frame its throw starts (boss copies P4)") {
    for (const std::string name : {"Enemy_DungeonBoss_PhantomGanon", "Enemy_DungeonBoss_Twinrova", "Enemy_MiddleBoss_Poe_Meg"}) {
        CAPTURE(name);
        REQUIRE(CoopObjects::IsBossOrPart(name));
        ShownThrower b(name);
        const std::uint64_t behind = Sync::ShownDelayUs(1) / kMs;
        const std::uint64_t first = ShownBoss::kAttackMs - 10 * ShownBoss::kStepMs;
        std::uint64_t next = first;
        int fields = 0, sent = 0;
        std::uint32_t field = 0;
        for (std::uint64_t now = first + 20; now < ShownBoss::kAttackMs + 1000; now += 4) {
            CAPTURE(now);
            for (; next + 20 <= now; next += ShownBoss::kStepMs) {
                b.Throw(next);
                ++sent;
            }
            const bool throws = b.Plays(now).at(0).name == "Attack";
            REQUIRE(throws == (now >= ShownBoss::kAttackMs + behind));
            REQUIRE(b.Calls(now) == (throws ? 2u : 1u));
            REQUIRE(b.Shots(now) == (throws ? 1u : 0u));
            for (const auto& [address, f] : b.copy.ShotFieldsIn(now * kMs)) {
                ++fields;
                field = f.seq;
            }
            REQUIRE(field == (throws ? 1u : 0u));
        }
        CHECK(fields > sent - 4);  // each sample's once, as it is shown
        CHECK(fields <= sent);
    }
}

TEST_CASE("objects: a joiner's or a new owner's first shots are taken at once, an old owner's never late (boss copies P4)") {
    ShownThrower b("Enemy_DungeonBoss_PhantomGanon");
    b.Throw(ShownBoss::kAttackMs - 66);
    CHECK(b.Calls(ShownBoss::kAttackMs - 46) == 1);  // (nothing older is known)
    b.Throw(ShownBoss::kAttackMs);
    CHECK(b.Calls(ShownBoss::kAttackMs + 20) == 1);
    CHECK(b.copy.BossShooterBodiesIn(0x200) == nullptr);
    // Player 3's now, the throw not shown yet: it is not made later as one of the new owner's.
    Own(b.copy, b.id, 3, 5);
    Tick(b.copy, (ShownBoss::kAttackMs + 40) * kMs, {b.seen}, 2);
    for (const std::uint64_t later : {41, 150, 400}) {
        CHECK(b.copy.BossShooterIn((ShownBoss::kAttackMs + later) * kMs).empty());
        CHECK(b.copy.BossShotsIn((ShownBoss::kAttackMs + later) * kMs).empty());
        CHECK(b.copy.ShotFieldsIn((ShownBoss::kAttackMs + later) * kMs).empty());
    }
    b.s.player_number = 3;
    b.s.epoch = 5;
    b.Throw(ShownBoss::kAttackMs + 420);
    CHECK(b.Calls(ShownBoss::kAttackMs + 440) == 2);
    // Ours now: nobody's shots are made here.
    Own(b.copy, b.id, 2, 6);
    Tick(b.copy, (ShownBoss::kAttackMs + 460) * kMs, {b.seen}, 2);
    CHECK(b.copy.BossShooterIn((ShownBoss::kAttackMs + 600) * kMs).empty());
}

TEST_CASE("objects: switched off, a boss copy and a plain one take the newest shots (boss copies P4)") {
    for (const bool boss : {true, false}) {
        CAPTURE(boss);
        ShownThrower b(boss ? "Enemy_DungeonBoss_PhantomGanon" : "Enemy_Octorok");
        (boss ? b.copy.boss_shown_time : b.copy.enemy_shown_time) = false;
        b.Throw(ShownBoss::kAttackMs - 66);
        b.Throw(ShownBoss::kAttackMs);
        CHECK(b.Calls(ShownBoss::kAttackMs + 21) == 2);
        CHECK(b.Shots(ShownBoss::kAttackMs + 21) == 1);
        CHECK(b.copy.ShotFieldsIn((ShownBoss::kAttackMs + 21) * kMs).at(0).second.seq == 1);
        CHECK(b.copy.ShotFieldsIn((ShownBoss::kAttackMs + 22) * kMs).empty());
    }
}

TEST_CASE("objects: switched off, a boss copy and a plain one take the newest animation (boss copies P2)") {
    for (const bool boss : {true, false}) {
        CAPTURE(boss);
        ShownBoss b(boss ? "Enemy_DungeonBoss_Gohma" : "Enemy_Stalchild");
        (boss ? b.copy.boss_shown_time : b.copy.enemy_shown_time) = false;
        b.Send(ShownBoss::kAttackMs - 66);
        b.Send(ShownBoss::kAttackMs);
        CHECK(b.Plays(ShownBoss::kAttackMs + 21).at(0).name == "Attack");
    }
}

TEST_CASE("objects: a late boss sample does not bring back older shots or orders (Twinrova hand-over)") {
    const std::string twinrova = "Enemy_DungeonBoss_Twinrova";
    Sync owner;
    Seen e = Enemy(0x100, 0x11, 12, 0.0f, twinrova);
    e.bsa = proto::BossBsa{1, 2, std::nullopt, {}};
    Tick(owner, 0, {e});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1, 4);
    const auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
    REQUIRE(samples.size() == 1);

    Sync copy;
    Seen c = Enemy(0x200, 0x11, 12, 0.0f, twinrova);
    Tick(copy, 0, {c}, 2);
    std::uint64_t now = 1000;
    const auto next = [&] {
        now += 10;
        Tick(copy, now * kMs, {c}, 2);
    };
    const auto own = [&](std::uint8_t player, std::uint16_t epoch) {
        Own(copy, id, player, epoch);
        next();
    };
    own(1, 4);
    CHECK(copy.EpochOf(0x200) == 4);
    CHECK(copy.EpochOf(0x999) == 0);
    proto::ObjectSample s = samples[0];
    s.player_number = 1;
    const auto take = [&](std::uint64_t sent_ms) {
        s.state.time = {sent_ms * kMs, 1};
        copy.Receive(s);
        next();
    };
    const auto shots = [&] { return copy.BossShotsIn(100'000 * kMs).at(0).second; };
    const proto::BossShots one{1, {{1, "Twinrova_Bullet_FireBullet", {1.0f, 2.0f, 3.0f}}}};
    const proto::BossShots two{2, {{2, "Twinrova_Bullet_FireBullet", {1.0f, 2.0f, 3.0f}}}};
    const auto owner_life = [&] {
        for (const auto& entry : copy.DigestEntries()) {
            for (const auto& [name, value] : entry.fields) {
                if (name == "local.owner_life") {
                    return value;
                }
            }
        }
        return std::string("(none)");
    };
    const auto board = [](std::int32_t v) { return proto::KeyedValues{true, {{0, 9, v}}}; };
    const proto::BossBsa bsa2{2, 5, std::nullopt, {}}, bsa1{1, 2, std::nullopt, {}};
    s.state.bsa = bsa2;
    s.state.brain = board(22);
    s.state.life = proto::ObjectLife{4, 12};
    s.state.shots = two;
    s.state.orders = proto::BossOrders{2, {{2, 7, {}}}};
    const proto::BossLookIk look{{{0x1234, 0, 0, {1.0f, 2.0f, 3.0f}, {}, 0, true, 1}}};
    s.state.look_ik = look;  // fix-twinrova-beam (component 45)
    s.state.shot_fields = proto::ShotFields{3, {}, {}};
    take(1100);
    CHECK(copy.BossLookIn(0x200, 2000 * kMs) == look);
    const auto fields = copy.ShotFieldsIn(2000 * kMs);  // fix-twinrova-field (component 51)
    REQUIRE(fields.size() == 1);
    CHECK(fields[0].second.seq == 3);
    CHECK(copy.ShotFieldsIn(2000 * kMs).empty());  // each sample once: a field ends when the news stops
    REQUIRE(copy.BossVerbsIn(2000 * kMs).size() == 1);
    CHECK(owner_life() == "4");
    REQUIRE(copy.BrainStateIn().size() == 1);
    // The sample before it comes after it: with its shots, and with none.
    s.state.bsa = bsa1;
    s.state.variants = proto::BossVariants{};
    s.state.brain = board(11);
    s.state.life = proto::ObjectLife{9, 12};
    s.state.shots = one;
    s.state.orders = proto::BossOrders{1, {{1, 7, {}}}};
    take(1050);
    CHECK(shots() == two);
    CHECK(copy.BossVerbsIn(2000 * kMs)[0].second == bsa2);
    CHECK_FALSE(copy.BossVariantsIn(0x200, 2000 * kMs));
    CHECK(copy.BrainStateIn()[0].second == board(22));
    CHECK(owner_life() == "4");
    REQUIRE(copy.BossOrdersIn(2000 * kMs).size() == 1);
    CHECK(copy.BossOrdersIn(2000 * kMs)[0].second.seq == 2);
    s.state.shots.reset();
    s.state.orders.reset();
    s.state.look_ik.reset();
    take(1060);
    CHECK(shots() == two);
    CHECK(copy.BossLookIn(0x200, 2000 * kMs) == look);  // (late: changes nothing)
    // The same time again (a sample that came twice) and a newer one are taken.
    s.state.shots = two;
    take(1100);
    CHECK(shots() == two);
    s.state.shots = proto::BossShots{2, {}};
    take(1150);
    CHECK(shots().recent.empty());
    CHECK_FALSE(copy.BossLookIn(0x200, 2000 * kMs));  // (a newer sample without it: the owner's component is off, ours lets go)
    // A late list does not fill the empty one.
    s.state.shots = two;
    take(1140);
    CHECK(shots().recent.empty());
    // The owner's clock set back: far behind is no late packet.
    s.state.shots = one;
    take(150);
    CHECK(shots().recent.empty());  // (1 s behind: late)
    now += 10000;
    s.state.shots = two;
    take(9000);
    s.state.shots = one;
    take(2000);
    CHECK(shots() == one);
    s.state.shots = two;
    take(2010);
    CHECK(shots() == two);
    // Another ownership: the old one's shots are not the new one's, and its clock may be behind.
    own(3, 5);
    CHECK(copy.BossShotsIn(100'000 * kMs).empty());
    s.player_number = 3;
    s.epoch = 5;
    s.state.shots = one;
    take(900);
    CHECK(shots() == one);
    // The same player's next ownership (a change away and back that this game saw as one): not the one before's.
    own(3, 7);
    CHECK(copy.BossShotsIn(100'000 * kMs).empty());
    CHECK(copy.EpochOf(0x200) == 7);
    s.state.shots = two;
    take(950);  // (the old ownership's sample: not taken)
    CHECK(copy.BossShotsIn(100'000 * kMs).empty());
    s.epoch = 7;
    take(960);
    CHECK(shots() == two);
}

// sweep-fix-b2 (owner rc0130 log B, Kakariko): the game takes a far actor (a cucco in its far stand-in,
// 'Wait_ModelOnlyLOD') off the list the walk reads for seconds at a time, alive at the same address. While our
// game still holds it (the hook's read, SetAwayHeld) it keeps its owner and its listing past kAwayKeepUs: no
// "gone ... left", so the server does not hand it to the other game and back.
TEST_CASE("objects: delete events: an away actor our game still holds keeps its owner past kAwayKeepUs") {
    const std::string cucco = "Animal_Cucco_CatchCucco";
    Sync sync;
    sync.SetDeleteEvents(true);
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(sync, 0, {Enemy(0x100, 0x11, 100, 30.0f, cucco)}, 2);
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 100, 30.0f, cucco)}, 2);
    REQUIRE(sync.OwnerAt(0x100) == 2);

    // Off the walk for 3 s, held by our game the whole time.
    Tick(sync, 40 * kMs, {}, 2);
    Tick(sync, 80 * kMs, {}, 2);
    REQUIRE(sync.AwayCount() == 1);
    const auto reads = sync.AwayToRead();
    REQUIRE(reads.size() == 1);
    CHECK(reads[0].address == 0x100);
    CHECK(reads[0].name == cucco);
    CHECK(reads[0].id == 0x11);
    bool said = false;
    for (std::uint64_t t = 200; t <= 3'200; t += 200) {
        sync.SetAwayHeld({{0x100, 6}});
        Tick(sync, t * kMs, {}, 2);
        for (const auto& n : sync.TakeNotes()) {
            CHECK(n.find("gone " + cucco) == std::string::npos);
            said = said || n.find("away " + cucco + ": off our walk, our game still has it (state 6)") == 0;
        }
    }
    CHECK(said);
    CHECK(sync.AwayCount() == 1);
    CHECK(sync.StillOursCount() == 0);

    // Back on the walk: the same id and owner: 0 owner changes.
    sync.SetAwayHeld({});
    Tick(sync, 3'300 * kMs, {Enemy(0x100, 0x11, 100, 30.0f, cucco)}, 2);
    CHECK(sync.AwayCount() == 0);
    CHECK(*sync.IdOf(0x100) == id);
    CHECK(sync.OwnerAt(0x100) == 2);

    // Off again and no longer held (the read finds another actor there): gone kAwayKeepUs after, as before.
    Tick(sync, 3'340 * kMs, {}, 2);
    Tick(sync, 3'380 * kMs, {}, 2);
    REQUIRE(sync.AwayCount() == 1);
    Tick(sync, 3'380 * kMs + Sync::kAwayKeepUs, {}, 2);
    CHECK(sync.AwayCount() == 0);
    CHECK(sync.StillOursCount() == 1);
}

// log-spam-0140 (owner rc0130 game B: 15401 "share away ... owner kept" lines, ~300 a minute, the same Kakariko cuccos,
// children and guard): the game takes a far actor off the walk's list and back about once a second; each return made a
// fresh Away and the note again. Said once per id and held state in a scene; again only when the state changes or after
// it left for good (gone) and is away once more.
TEST_CASE("objects: delete events: a held away actor back and off the walk again and again is said once") {
    const std::string npc = "Npc_Hylia_009_Child";
    Sync sync;
    sync.SetDeleteEvents(true);
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(sync, 0, {Enemy(0x100, 0x11, 100, 30.0f, npc)}, 2);
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 100, 30.0f, npc)}, 2);
    const auto says = [&](const std::string& state) {
        int n = 0;
        for (const auto& note : sync.TakeNotes()) {
            n += note.find("away " + npc + ": off our walk, our game still has it (state " + state + ")") == 0;
        }
        return n;
    };
    (void)sync.TakeNotes();
    int said = 0;
    std::uint64_t t = 100;
    const auto flap = [&](std::uint32_t state) {
        // Off the walk for two walks (away), held by our game, then back on it.
        Tick(sync, t * kMs, {}, 2);
        Tick(sync, (t + 40) * kMs, {}, 2);
        sync.SetAwayHeld({{0x100, state}});
        Tick(sync, (t + 80) * kMs, {}, 2);
        said += says(std::to_string(state));
        sync.SetAwayHeld({});
        Tick(sync, (t + 120) * kMs, {Enemy(0x100, 0x11, 100, 30.0f, npc)}, 2);
        said += says(std::to_string(state));
        t += 1'000;
    };
    for (int i = 0; i < 10; ++i) {
        flap(5);
    }
    CHECK(said == 1);  // was 10
    CHECK(*sync.IdOf(0x100) == id);
    CHECK(sync.OwnerAt(0x100) == 2);  // the decision itself is unchanged: owner kept every time

    said = 0;
    flap(6);  // another held state: said again, once
    flap(6);
    CHECK(said == 1);

    // Off the walk and no longer held: gone (left); away and held again later is said again.
    Tick(sync, t * kMs, {}, 2);
    Tick(sync, (t + 40) * kMs, {}, 2);
    REQUIRE(sync.AwayCount() == 1);
    Tick(sync, (t + 40) * kMs + Sync::kAwayKeepUs, {}, 2);
    REQUIRE(sync.AwayCount() == 0);
    t += 3'000;
    Tick(sync, t * kMs, {Enemy(0x100, 0x11, 100, 30.0f, npc)}, 2);
    Own(sync, id, 2, 1);
    t += 100;
    said = 0;
    flap(6);
    CHECK(said == 1);
}

TEST_CASE("objects: delete events: a held away actor of ours is let go when another player is nearer to it") {
    const std::string cucco = "Animal_Cucco_CatchCucco";
    Sync sync;
    sync.SetDeleteEvents(true);
    sync.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(sync, 0, {Enemy(0x100, 0x11, 100, 30.0f, cucco)}, 2);
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 2);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 100, 30.0f, cucco)}, 2);
    Tick(sync, 40 * kMs, {}, 2);
    Tick(sync, 80 * kMs, {}, 2);
    REQUIRE(sync.AwayCount() == 1);
    // Player 1 stands 5 m from it, we 30 m: their game runs it, ours only its far stand-in.
    proto::PlayerSample p = Where(1, kScene, 100 * kMs);
    p.position = proto::Vec3{25.0f, 0.0f, 0.0f};
    sync.Receive(p);
    for (std::uint64_t t = 200; t <= 2'400; t += 200) {
        p.time = {t * kMs, 1};
        sync.Receive(p);
        sync.SetAwayHeld({{0x100, 6}});
        Tick(sync, t * kMs, {}, 2);
    }
    CHECK(sync.AwayCount() == 0);
    CHECK(sync.StillOursCount() == 1);  // left (the server gives it to player 1), still in our game

    // An away actor held but owned by player 1 (player 1 nearer): kept listed, not dropped.
    Tick(sync, 2'500 * kMs, {Enemy(0x100, 0x11, 100, 30.0f, cucco)}, 2);
    Own(sync, id, 1, 1);
    Tick(sync, 2'510 * kMs, {Enemy(0x100, 0x11, 100, 30.0f, cucco)}, 2);
    Tick(sync, 2'540 * kMs, {}, 2);
    Tick(sync, 2'580 * kMs, {}, 2);
    REQUIRE(sync.AwayCount() == 1);
    for (std::uint64_t t = 2'600; t <= 5'000; t += 200) {
        p.time = {t * kMs, 1};
        sync.Receive(p);
        sync.SetAwayHeld({{0x100, 6}});
        Tick(sync, t * kMs, {}, 2);
    }
    CHECK(sync.AwayCount() == 1);
}

TEST_CASE("objects: delete events: a held away actor still ends at its delete request and at a scene change") {
    const std::string npc = "Npc_Hylia_049_Child";
    Sync sync;
    sync.SetDeleteEvents(true);
    Tick(sync, 0, {Enemy(0x100, 0x11, 100, 0.0f, npc), Enemy(0x200, 0x22, 100, 5.0f, npc)});
    Own(sync, *sync.IdOf(0x100), 1);
    Own(sync, *sync.IdOf(0x200), 1);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 100, 0.0f, npc), Enemy(0x200, 0x22, 100, 5.0f, npc)});
    Tick(sync, 40 * kMs, {});
    Tick(sync, 80 * kMs, {});
    REQUIRE(sync.AwayCount() == 2);
    sync.SetAwayHeld({{0x100, 6}, {0x200, 4}});
    sync.GameDeleted(0x100, 90 * kMs);
    Tick(sync, 100 * kMs, {});
    CHECK(sync.AwayCount() == 1);
    sync.SetAwayHeld({{0x200, 4}});
    Tick(sync, 200 * kMs, {}, 1, "KakarikoVillage_Child");
    CHECK(sync.AwayCount() == 0);
    sync.SetAwayHeld({{0x200, 4}});  // an old scene's read: nothing away to keep
    Tick(sync, 300 * kMs, {}, 1, "KakarikoVillage_Child");
    CHECK(sync.AwayCount() == 0);
}

namespace {
proto::HitRecord StunRecord() {
    proto::HitRecord rec{};
    rec[5] = 0x55;  // (any words: carried as read)
    rec[20] = 0x1234;
    return rec;
}
bool Said(Sync& sync, std::string_view part) {
    for (const std::string& note : sync.TakeNotes()) {
        if (note.find(part) != std::string::npos) return true;
    }
    return false;
}
std::vector<LifeWrite> StunWrites(const Step& step) {
    std::vector<LifeWrite> out;
    for (const LifeWrite& w : step.writes) {
        if (w.stun) out.push_back(w);
    }
    return out;
}
}  // namespace

// design-boss-weak-points-0153 phase 2: the owner's game judges another player's shot at its boss's eye.
namespace {
struct EyeRun {
    Sync sync;
    proto::ObjectId id{};
    std::uint64_t now = 0;

    explicit EyeRun(std::uint8_t owner = 1, const char* name = "Enemy_DungeonBoss_Gohma") {
        sync.SetHurt(true);
        sync.SetShotRecord([](CoopProjectiles::Kind kind) {
            return kind == CoopProjectiles::Kind::seed ? std::optional(StunRecord()) : std::nullopt;
        });
        seen = Enemy(0x200, 0x11, 20, 0.0f, name);
        seen.weak_bone = proto::Vec3{0.0f, 12.0f, 1.0f};
        Walk();
        id = *sync.IdOf(0x200);
        Own(sync, id, owner, 4);
        Walk();
        Walk();
        sync.TakeNotes();
    }
    Seen seen;
    Step Walk() {
        now += 50 * kMs;
        return Tick(sync, now, {seen}, 1);
    }
    std::vector<LifeWrite> Shot(proto::Vec3 at, std::uint8_t player = 2,
                                CoopProjectiles::Kind kind = CoopProjectiles::Kind::seed) {
        sync.SetShotEnds({{proto::ObjectId{proto::ObjectKind::made, player, 9}, player, kind, at,
                           proto::Vec3{0.0f, 1.0f, 0.0f}}});
        return StunWrites(Walk());
    }
    std::vector<LifeWrite> TheirStun() {
        proto::Damage damage;
        damage.player_number = 2;
        damage.id = id;
        damage.epoch = 4;
        damage.hit_record = StunRecord();
        sync.Receive(damage);
        std::vector<LifeWrite> out;
        for (int i = 0; i < 12; ++i) {
            for (const LifeWrite& w : StunWrites(Walk())) out.push_back(w);
        }
        return out;
    }
};
const proto::Vec3 kEye{0.2f, 12.0f, 1.0f};
}  // namespace

TEST_CASE("weak point: another player's shot at our Gohma's eye is one hit for our game, never two") {
    EyeRun run;
    const auto writes = run.Shot(kEye);
    REQUIRE(writes.size() == 1);
    CHECK(writes[0].judged);
    CHECK(writes[0].hitter == 2);
    CHECK(writes[0].life == 20);  // no life of its own: our game decides
    REQUIRE(writes[0].record);
    CHECK(*writes[0].record == StunRecord());
    REQUIRE(writes[0].hit_at);
    CHECK((*writes[0].hit_at)[1] == doctest::Approx(12.0f));
    REQUIRE(writes[0].way);
    CHECK(run.sync.ShotsJudged() == 1);
    CHECK(StunWrites(run.Walk()).empty());  // once
    CHECK(run.TheirStun().empty());         // the same hit as their copy took it: dropped
    CHECK(Said(run.sync, "one hit, dropped"));
    // Later: a hit of its own again.
    CHECK(run.TheirStun().size() == 1);
}

TEST_CASE("weak point: their DAMAGE of the hit came first: the shot is not judged on top") {
    EyeRun run;
    proto::Damage damage;
    damage.player_number = 2;
    damage.id = run.id;
    damage.epoch = 4;
    damage.hit_record = StunRecord();
    run.sync.Receive(damage);
    run.Walk();
    for (const LifeWrite& w : run.Shot(kEye)) {
        CHECK_FALSE(w.judged);
    }
    CHECK(run.sync.ShotsJudged() == 0);
}

TEST_CASE("weak point: not judged: a miss, another's boss, another boss, our own shot, no record of its kind") {
    CHECK(EyeRun().Shot({0.0f, 3.0f, 1.0f}).empty());  // the wall under it
    CHECK(EyeRun(2).Shot(kEye).empty());               // P2's own Gohma: their game judges
    CHECK(EyeRun(1, "Enemy_DungeonBoss_Dodongo").Shot(kEye).empty());
    CHECK(EyeRun().Shot(kEye, 1).empty());
    EyeRun nut;
    CHECK(nut.Shot(kEye, 2, CoopProjectiles::Kind::nut).empty());
    CHECK(Said(nut.sync, "no hit record of its kind known"));
}

TEST_CASE("objects: phase 4 (N4): our hit with no fall on a copy is a stun: DAMAGE 0 with its hit record") {
    const proto::HitRecord rec = StunRecord();
    Sync copy;
    copy.SetHurt(true);
    Seen c = Enemy(0x200, 0x11, 2, 0.0f, "Enemy_Dekubaba");
    Tick(copy, 0, {c}, 1);
    const proto::ObjectId id = *copy.IdOf(0x200);
    Own(copy, id, 2, 4);
    Tick(copy, 50 * kMs, {c}, 1);  // (the owner news is applied after this walk)
    Seen hit = c;
    hit.own_hit = true;
    hit.hit_ours = true;
    hit.hit_record = rec;
    CHECK(All<proto::Damage>(Tick(copy, 100 * kMs, {hit})).empty());  // waits kZeroHitWaitUs for a late fall
    CHECK(All<proto::Damage>(Tick(copy, 150 * kMs, {c})).empty());
    copy.TakeNotes();
    auto damage = All<proto::Damage>(Tick(copy, 210 * kMs, {c}));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].id == id);
    CHECK(damage[0].epoch == 4);
    CHECK(damage[0].amount == 0);
    REQUIRE(damage[0].hit_record);
    CHECK(*damage[0].hit_record == rec);
    // The N4 proof line (and today's stun line).
    const std::vector<std::string> notes = copy.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) {
        return n.starts_with("N4: a hit of ours took no life on the copy of Enemy_Dekubaba (new hit id, its hit record "
                             "read): a stun, said to its owner (DAMAGE 0)");
    }));
    // Another within 2 s (kStunEveryUs): said in the log, not sent again.
    Tick(copy, 500 * kMs, {hit});
    CHECK(All<proto::Damage>(Tick(copy, 700 * kMs, {c})).empty());
    CHECK(Said(copy, "within 2 s, not again"));
    // After 2 s: a new stun.
    Tick(copy, 2300 * kMs, {hit});
    CHECK(All<proto::Damage>(Tick(copy, 2450 * kMs, {c})).size() == 1);
}

// fix-shield-nut-r2-0152: the nut or rock our Link sent back takes no life of the copy: said to its owner once CoopObjects
// names the hit ours; with "not read as ours" (round 1's fault) nothing went out and the scrub stayed.
TEST_CASE("objects: our returned nut on a copy of a Deku Scrub or an Octorok is said to its owner, only as our hit") {
    for (const char* name : {"Enemy_Scrub_Deku", "Enemy_Octorok"}) {
        for (const bool ours : {true, false}) {
            CAPTURE(name);
            CAPTURE(ours);
            Sync copy;
            copy.SetHurt(true);
            Seen c = Enemy(0x200, 0x11, 100, 0.0f, name);
            Tick(copy, 0, {c}, 1);
            const proto::ObjectId id = *copy.IdOf(0x200);
            Own(copy, id, 2, 4);
            Tick(copy, 50 * kMs, {c}, 1);
            Seen hit = c;
            hit.own_hit = true;
            hit.hit_ours = ours;
            hit.hit_record = StunRecord();
            Tick(copy, 100 * kMs, {hit});
            CHECK(copy.OwnHitWithin(0x200, 150 * kMs, 1000 * kMs));
            CHECK(copy.OursHitWithin(0x200, 150 * kMs, 1000 * kMs) == ours);
            CHECK_FALSE(copy.OursHitWithin(0x200, 1200 * kMs, 1000 * kMs));
            const auto damage = All<proto::Damage>(Tick(copy, 210 * kMs, {c}));
            REQUIRE(damage.size() == (ours ? 1u : 0u));
            if (ours) {
                CHECK(damage[0].amount == 0);
                CHECK(damage[0].hit_record.has_value());
            }
        }
    }
}

TEST_CASE("objects: phase 4 (N4): a fall read after the hit id, another's hit, our own enemy: no stun") {
    const proto::HitRecord rec = StunRecord();
    // The fall a walk late: a hit that took life (summed as usual), no DAMAGE 0.
    {
        Sync copy;
        copy.SetHurt(true);
        Seen c = Enemy(0x200, 0x11, 2, 0.0f, "Enemy_Dekubaba");
        Tick(copy, 0, {c}, 1);
        const proto::ObjectId id = *copy.IdOf(0x200);
        Own(copy, id, 2, 4);
        Tick(copy, 50 * kMs, {c}, 1);  // (the owner news is applied after this walk)
        Seen hit = c;
        hit.own_hit = true;
        hit.hit_ours = true;
        hit.hit_record = rec;
        Tick(copy, 100 * kMs, {hit});
        const Seen fell = Enemy(0x200, 0x11, 1, 0.0f, "Enemy_Dekubaba");
        std::vector<proto::Damage> sent;
        for (const std::uint64_t t : {150, 260, 400}) {
            const auto d = All<proto::Damage>(Tick(copy, t * kMs, {fell}));
            sent.insert(sent.end(), d.begin(), d.end());
        }
        REQUIRE(sent.size() == 1);
        CHECK(sent[0].amount == 1);
    }
    // Not ours (another player's shot copy hit it), our own enemy, another's hit on a boss: nothing said.
    // (fix-boss-guest-hit-kd-0151: OUR no-life hit on a boss copy is a stun now, the test below.)
    struct Case {
        const char* name;
        bool ours;
        std::uint8_t owner;
    };
    for (const Case k : {Case{"Enemy_Dekubaba", false, 2}, Case{"Enemy_Dekubaba", true, 1},
                         Case{"Enemy_DungeonBoss_Gohma", false, 2}}) {
        CAPTURE(k.name);
        CAPTURE(k.owner);
        Sync sync;
        sync.SetHurt(true);
        const Seen c = Enemy(0x200, 0x11, 2, 0.0f, k.name);
        Tick(sync, 0, {c}, 1);
        const proto::ObjectId id = *sync.IdOf(0x200);
        Own(sync, id, k.owner, 4);
        Tick(sync, 50 * kMs, {c}, 1);  // (the owner news is applied after this walk)
        Seen hit = c;
        hit.own_hit = true;
        hit.hit_ours = k.ours;
        hit.hit_record = rec;
        Tick(sync, 100 * kMs, {hit});
        bool zero = false;
        for (const std::uint64_t t : {150, 260, 400}) {
            for (const auto& d : All<proto::Damage>(Tick(sync, t * kMs, {c}))) {
                zero = zero || d.amount == 0;
            }
        }
        CHECK_FALSE(zero);
        CHECK_FALSE(Said(sync, "N4:"));
    }
}

// fix-boss-guest-hit-kd-0151 (owner 12-20, rc-0151-2: "can't throw bombs into its mouth as player 2"): our game's own
// hit that took no life on a copy of another player's boss or part (the guest's bomb in King Dodongo's mouth moved his
// Life's hit id, life kept) goes to the boss's owner as a DAMAGE 0 with its hit record, as a plain enemy's (N4). On
// 1beebb00b a boss was left out of N4 and phase 6 had removed the copy's own stun that sent it: nothing went out.
// CoopObjects hands a boss's whose-hit in boss_hit_ours (its hit_ours is reset for bosses); either field counts.
TEST_CASE("objects: fix-boss-guest-hit-kd-0151: our no-life hit on a boss copy is said to its owner with its record") {
    const proto::HitRecord rec = StunRecord();
    struct Case {
        const char* name;
        bool boss_field;
    };
    for (const Case k : {Case{"Enemy_DungeonBoss_Dodongo", true}, Case{"Enemy_DungeonBoss_Gohma", true},
                         Case{"Enemy_DungeonBoss_Barinade_Jellyfish", true}, Case{"Enemy_DungeonBoss_Dodongo", false},
                         // design-boss-sync-plus-0151 E1/H1: the other zero-life hits the design names (Barinade's arms,
                         // Bongo Bongo's hands, Twinrova's sisters and her fused self), and the other steered bosses.
                         Case{"Enemy_DungeonBoss_Barinade", true}, Case{"Enemy_DungeonBoss_BongoBongo_LeftHand", true},
                         Case{"Enemy_DungeonBoss_BongoBongo_RightHand", true}, Case{"Enemy_DungeonBoss_Koume", true},
                         Case{"Enemy_DungeonBoss_Kotake", true}, Case{"Enemy_DungeonBoss_Twinrova", true},
                         Case{"Enemy_DungeonBoss_Volvagia", true}, Case{"Enemy_DungeonBoss_Ganon", true}}) {
        CAPTURE(k.name);
        CAPTURE(k.boss_field);
        Sync copy;
        copy.SetHurt(true);
        const Seen c = Enemy(0x200, 0x11, 2, 0.0f, k.name);
        Tick(copy, 0, {c}, 1);
        const proto::ObjectId id = *copy.IdOf(0x200);
        Own(copy, id, 2, 4);
        Tick(copy, 50 * kMs, {c}, 1);  // (the owner news is applied after this walk)
        Seen hit = c;
        hit.own_hit = true;
        if (k.boss_field) {
            hit.boss_hit_ours = true;  // (as CoopObjects hands it: hit_ours reset for a boss)
        } else {
            hit.hit_ours = true;
        }
        hit.hit_record = rec;
        CHECK(All<proto::Damage>(Tick(copy, 100 * kMs, {hit})).empty());  // waits kZeroHitWaitUs for a late fall
        CHECK(All<proto::Damage>(Tick(copy, 150 * kMs, {c})).empty());
        copy.TakeNotes();
        const auto damage = All<proto::Damage>(Tick(copy, 210 * kMs, {c}));
        REQUIRE(damage.size() == 1);
        CHECK(damage[0].id == id);
        CHECK(damage[0].epoch == 4);
        CHECK(damage[0].amount == 0);
        REQUIRE(damage[0].hit_record);
        CHECK(*damage[0].hit_record == rec);
        CHECK(Said(copy, "a stun, said to its owner (DAMAGE 0)"));
        // KD's next bomb within 2 s (kStunEveryUs): not sent again; after it, a new one.
        Tick(copy, 500 * kMs, {hit});
        CHECK(All<proto::Damage>(Tick(copy, 700 * kMs, {c})).empty());
        Tick(copy, 2300 * kMs, {hit});
        CHECK(All<proto::Damage>(Tick(copy, 2450 * kMs, {c})).size() == 1);
    }
    // Another player's bomb copy going off in his mouth here (not ours), and our own boss: nothing said.
    for (const std::uint8_t owner : {std::uint8_t{2}, std::uint8_t{1}}) {
        Sync sync;
        sync.SetHurt(true);
        const Seen c = Enemy(0x200, 0x11, 2, 0.0f, "Enemy_DungeonBoss_Dodongo");
        Tick(sync, 0, {c}, 1);
        Own(sync, *sync.IdOf(0x200), owner, 4);
        Tick(sync, 50 * kMs, {c}, 1);
        Seen hit = c;
        hit.own_hit = true;
        hit.boss_hit_ours = owner == 1;  // (owner 2: not ours; owner 1: ours, but the boss is ours too)
        hit.hit_record = rec;
        Tick(sync, 100 * kMs, {hit});
        bool zero = false;
        for (const std::uint64_t t : {150, 260, 400}) {
            for (const auto& d : All<proto::Damage>(Tick(sync, t * kMs, {c}))) {
                zero = zero || d.amount == 0;
            }
        }
        CHECK_FALSE(zero);
    }
}

TEST_CASE("objects: boss-group-hits: a boss copy's hit that names nobody is ours only with Multiplayer fights on") {
    const proto::HitRecord rec = StunRecord();
    constexpr const char* kBoss = "Enemy_DungeonBoss_Dodongo";
    for (const bool on : {false, true}) {
        CAPTURE(on);
        auto& fights = CoopBossFights::TheFights();
        fights.Forget();
        fights.Walk(std::vector<CoopBossFights::Fights::Body>{{kBoss, 0x200, true}});
        fights.Told(kBoss, on);
        Sync copy;
        copy.SetHurt(true);
        const Seen c = Enemy(0x200, 0x11, 2, 0.0f, kBoss);
        Tick(copy, 0, {c}, 1);
        Own(copy, *copy.IdOf(0x200), 2, 4);
        Tick(copy, 50 * kMs, {c}, 1);
        Seen blast = c;
        blast.own_hit = true;  // (neither boss_hit_ours nor hit_ours: the eaten bomb's blast)
        blast.own_shot_end = true;
        blast.hit_record = rec;
        int said = 0;
        said += static_cast<int>(All<proto::Damage>(Tick(copy, 100 * kMs, {blast})).size());
        for (const std::uint64_t t : {150, 260, 400}) {
            said += static_cast<int>(All<proto::Damage>(Tick(copy, t * kMs, {c})).size());
        }
        CHECK(said == (on ? 1 : 0));
    }
    CoopBossFights::TheFights().Forget();
}

// fix-owner-boss-guest-stun-0152 (owner 12-21, bubba000 + partner, v0.15.1: a guest's stun of King Dodongo let only that
// guest hit, a guest's boomerang never stunned Barinade or Big Octo): a non-owner's stun reached the owner as a DAMAGE 0
// with its hit record but not where it landed, and ReplayStuns put the replay at the boss's origin, which its game's
// weak-point check misses. Now the DAMAGE 0 carries the hit place (hit_at, as a life hit's) and the replay lands there.
TEST_CASE("objects: fix-owner-boss-guest-stun-0152: a boss copy's stun carries its hit place, the owner replays it there") {
    const proto::HitRecord rec = StunRecord();
    const proto::Vec3 mouth{1.5f, 2.25f, -3.0f};
    for (const char* name : {"Enemy_DungeonBoss_Dodongo", "Enemy_DungeonBoss_Barinade", "Enemy_MiddleBoss_BigOcto"}) {
        CAPTURE(name);
        // The copy (player 1; the owner is player 2).
        Sync copy;
        copy.SetHurt(true);
        const Seen c = Enemy(0x200, 0x11, 2, 0.0f, name);
        Tick(copy, 0, {c}, 1);
        const proto::ObjectId id = *copy.IdOf(0x200);
        Own(copy, id, 2, 4);
        Tick(copy, 50 * kMs, {c}, 1);
        Seen hit = c;
        hit.own_hit = true;
        hit.boss_hit_ours = true;
        hit.hit_record = rec;
        hit.hit_at = mouth;
        CHECK(All<proto::Damage>(Tick(copy, 100 * kMs, {hit})).empty());
        CHECK(All<proto::Damage>(Tick(copy, 150 * kMs, {c})).empty());
        copy.TakeNotes();
        const auto damage = All<proto::Damage>(Tick(copy, 210 * kMs, {c}));
        REQUIRE(damage.size() == 1);
        CHECK(damage[0].amount == 0);
        REQUIRE(damage[0].hit_record);
        REQUIRE(damage[0].hit_at);
        CHECK(*damage[0].hit_at == mouth);
        // The owner (player 1 here; the stunner is player 2): its replay lands where the stun's hit landed.
        for (const bool with_place : {true, false}) {
            CAPTURE(with_place);
            Sync owner;
            owner.SetHurt(true);
            const Seen e = Enemy(0x100, 0x11, 2, 0.0f, name);
            Tick(owner, 0, {e}, 1);
            const proto::ObjectId oid = *owner.IdOf(0x100);
            Own(owner, oid, 1, 4);
            proto::Damage d;
            d.id = oid;
            d.epoch = 4;
            d.amount = 0;
            d.player_number = 2;
            d.hit_record = rec;
            if (with_place) d.hit_at = mouth;
            owner.Receive(d);
            Tick(owner, 100 * kMs, {e});
            Tick(owner, 300 * kMs, {e});
            owner.TakeNotes();
            const auto writes = StunWrites(Tick(owner, 410 * kMs, {e}));
            REQUIRE(writes.size() == 1);
            CHECK(writes[0].hurt == 0);
            REQUIRE(writes[0].record);
            CHECK(writes[0].hit_at.has_value() == with_place);
            if (with_place) {
                CHECK(*writes[0].hit_at == mouth);
            }
        }
    }
}

// fix-phantom-ganon-rally-0152: a ball sent back by a player who does not own him: his copy's hit goes to his owner,
// whose game plays it; if that puts him not down, his own knock-down is asked; down already: nothing.
TEST_CASE("objects: fix-phantom-ganon-rally-0152: another player's returned ball always puts him down once") {
    const proto::HitRecord rec = StunRecord();
    const std::pair<const char*, const char*> bosses[] = {
        {"Enemy_DungeonBoss_PhantomGanon", "DownTimeReaction_Start"},
        {"Enemy_DungeonBoss_Ganondorf", "LightBallDamage_Start"}};
    for (const auto& [name, fall] : bosses) {
        CAPTURE(name);
        {   // The copy (player 1; the owner is player 2): the hit read as ours goes out as a DAMAGE of 0.
            Sync copy;
            copy.SetHurt(true);
            const Seen c = Enemy(0x200, 0x11, 2, 0.0f, name);
            Tick(copy, 0, {c}, 1);
            Own(copy, *copy.IdOf(0x200), 2, 4);
            Tick(copy, 50 * kMs, {c}, 1);
            Seen hit = c;
            hit.own_hit = true;
            hit.boss_hit_ours = true;
            hit.hit_record = rec;
            Tick(copy, 100 * kMs, {hit});
            const auto damage = All<proto::Damage>(Tick(copy, 210 * kMs, {c}));
            REQUIRE(damage.size() == 1);
            CHECK(damage[0].amount == 0);
            CHECK(damage[0].hit_record);
        }
        // (no_ball: an arrow or the sword, no ball of theirs lately; old_ball: their last return is long over)
        enum class Case { replay_works, replay_fails, down_already, no_ball, old_ball };
        for (const Case k : {Case::replay_works, Case::replay_fails, Case::down_already, Case::no_ball, Case::old_ball}) {
            CAPTURE(static_cast<int>(k));
            Sync owner;
            owner.SetHurt(true);
            const Seen up = Enemy(0x100, 0x11, 2, 0.0f, name);
            Seen down = up;
            down.animation = proto::Animation{fall, 0.0f, 1.0f};
            const Seen& before = k == Case::down_already ? down : up;
            Tick(owner, 0, {before}, 1);
            const proto::ObjectId id = *owner.IdOf(0x100);
            Own(owner, id, 1, 4);
            Tick(owner, 50 * kMs, {before});
            proto::Damage d;
            d.id = id;
            d.epoch = 4;
            d.amount = 0;
            d.player_number = 2;
            if (k != Case::no_ball) {
                proto::Damage back = d;  // their swing, said before the ball reaches him
                back.cause = static_cast<std::uint8_t>(proto::DamageCause::rally_return);
                back.rally = proto::RallyReturn{};
                owner.Receive(back);
                Tick(owner, 55 * kMs, {before});  // (read, and timed, in this walk)
            }
            const std::uint64_t t = k == Case::old_ball ? Sync::kBallFlightUs + 1'000 * kMs : 0;
            Tick(owner, t + 60 * kMs, {before});
            d.hit_record = rec;
            owner.Receive(d);
            Tick(owner, t + 100 * kMs, {before});
            const auto writes = StunWrites(Tick(owner, t + 410 * kMs, {before}));
            CHECK(writes.size() == (k == Case::down_already ? 0 : 1));
            Tick(owner, t + 600 * kMs, {k == Case::replay_works ? down : before});
            CHECK(owner.TakeKnockDowns().empty());  // (not before its time)
            Tick(owner, t + 1'100 * kMs, {k == Case::replay_works ? down : before});
            const auto asked = owner.TakeKnockDowns();
            if (k == Case::replay_fails) {
                REQUIRE(asked.size() == 1);
                CHECK(asked[0] == 0x100);
            } else {
                CHECK(asked.empty());
            }
            Tick(owner, t + 2'500 * kMs, {before});
            CHECK(owner.TakeKnockDowns().empty());  // once
        }
    }
}

TEST_CASE("objects: fix-rally-ball-waits-for-player-0152: rally_over reaches the walk as a word, never a stun") {
    for (const bool over : {false, true}) {
        CAPTURE(over);
        Sync owner;
        owner.SetHurt(true);
        const Seen him = Enemy(0x100, 0x11, 2, 0.0f, "Enemy_DungeonBoss_PhantomGanon");
        Tick(owner, 0, {him}, 1);
        const proto::ObjectId id = *owner.IdOf(0x100);
        Own(owner, id, 1, 4);
        Tick(owner, 50 * kMs, {him});
        proto::Damage d;
        d.id = id;
        d.epoch = 4;
        d.amount = 0;
        d.player_number = 2;
        d.cause = static_cast<std::uint8_t>(over ? proto::DamageCause::rally_over : proto::DamageCause::rally_return);
        d.rally = proto::RallyReturn{0x1234u, 0, 7, 0.0f};
        owner.Receive(d);
        Tick(owner, 60 * kMs, {him});
        const auto in = owner.TakeRallyIn();
        REQUIRE(in.size() == 1);
        CHECK(in[0].over == over);
        CHECK(in[0].from == 2);
        CHECK(in[0].rally.seq == 7);
        CHECK(StunWrites(Tick(owner, 1'500 * kMs, {him})).empty());
        CHECK(owner.TakeKnockDowns().empty());
    }
}

// fix-rally-ball-dies-on-copy-0152: another player's applied return whose ball ended here before it reached him.
TEST_CASE("objects: fix-rally-ball-dies-on-copy-0152: a lost returned ball asks his knock-down, once, only when he is up") {
    enum class Case { up, down, not_ours, no_rally };
    for (const Case k : {Case::up, Case::down, Case::not_ours, Case::no_rally}) {
        CAPTURE(static_cast<int>(k));
        Sync owner;
        owner.SetHurt(true);
        Seen boss = Enemy(0x100, 0x11, 2, 0.0f,
                          k == Case::no_rally ? "Enemy_DungeonBoss_Gohma" : "Enemy_DungeonBoss_PhantomGanon");
        if (k == Case::down) {
            boss.animation = proto::Animation{"DownTimeReaction_Start", 0.0f, 1.0f};
        }
        Tick(owner, 0, {boss}, 1);
        Own(owner, *owner.IdOf(0x100), k == Case::not_ours ? 2 : 1, 4);
        Tick(owner, 50 * kMs, {boss});
        owner.BallLost(0x100, 2, 1, 60 * kMs);
        owner.BallLost(0x100, 2, 1, 70 * kMs);  // (one asked and watched: not twice)
        CHECK(owner.TakeKnockDowns().size() == (k == Case::up ? 1 : 0));
        // fix/boss-rally-fable-0152: he plays no fall in 1.5 s: asked once more, then never again.
        Tick(owner, 2'500 * kMs, {boss});
        CHECK(owner.TakeKnockDowns().size() == (k == Case::up ? 1 : 0));
        Tick(owner, 5'000 * kMs, {boss});
        CHECK(owner.TakeKnockDowns().empty());
        Tick(owner, 8'000 * kMs, {boss});
        CHECK(owner.TakeKnockDowns().empty());
    }
}

// fix/boss-rally-fable-0152: another player's applied return whose ball reached our boss in our game.
TEST_CASE("objects: fix/boss-rally-fable-0152: a returned ball that reached him: he bats it back, falls, or is asked to fall") {
    // (old_parry: the parry of the leg before still plays as the ball reaches him: no answer to this one)
    enum class Case { parry, fall, through, asked_falls, old_parry };
    for (const Case k : {Case::parry, Case::fall, Case::through, Case::asked_falls, Case::old_parry}) {
        CAPTURE(static_cast<int>(k));
        Sync owner;
        owner.SetHurt(true);
        Seen boss = Enemy(0x100, 0x11, 2, 0.0f, "Enemy_DungeonBoss_PhantomGanon");
        boss.animation = proto::Animation{k == Case::old_parry ? "Parry" : "SpearAttack_Return", 0.0f, 1.0f};
        Tick(owner, 0, {boss}, 1);
        Own(owner, *owner.IdOf(0x100), 1, 4);
        Tick(owner, 50 * kMs, {boss});
        owner.BallReached(0x100, 2, 1, 60 * kMs);
        if (k == Case::parry) {
            boss.animation = proto::Animation{"Parry_Ready", 0.0f, 1.0f};
        } else if (k == Case::fall) {
            boss.animation = proto::Animation{"DownTimeReaction_Start", 0.0f, 1.0f};
        }
        Tick(owner, 300 * kMs, {boss});
        CHECK(owner.TakeKnockDowns().empty());
        boss.animation = proto::Animation{k == Case::fall ? "DownTimeReaction_Start" : "Fly", 0.0f, 1.0f};
        Tick(owner, 1'700 * kMs, {boss});  // the watch is over
        const bool through = k == Case::through || k == Case::asked_falls || k == Case::old_parry;
        CHECK(owner.TakeKnockDowns().size() == (through ? 1 : 0));
        if (k == Case::asked_falls) {
            boss.animation = proto::Animation{"DownTimeReaction_Start", 0.0f, 1.0f};
        }
        Tick(owner, 3'400 * kMs, {boss});
        CHECK(owner.TakeKnockDowns().size() == (k == Case::through || k == Case::old_parry ? 1 : 0));  // (no fall: once more)
        Tick(owner, 6'000 * kMs, {boss});
        CHECK(owner.TakeKnockDowns().empty());
    }
}

// review-fable-boss-rally-0152: a returned ball's watch and the same player's arrow.
TEST_CASE("objects: review-fable-boss-rally-0152: an arrow after a return is no ball, and ends no ball's watch") {
    for (const bool parried : {true, false}) {
        CAPTURE(parried);
        Sync owner;
        owner.SetHurt(true);
        Seen boss = Enemy(0x100, 0x11, 2, 0.0f, "Enemy_DungeonBoss_PhantomGanon");
        boss.animation = proto::Animation{"Fly", 0.0f, 1.0f};
        Tick(owner, 0, {boss}, 1);
        const proto::ObjectId id = *owner.IdOf(0x100);
        Own(owner, id, 1, 4);
        Tick(owner, 50 * kMs, {boss});
        proto::Damage d;
        d.id = id;
        d.epoch = 4;
        d.amount = 0;
        d.player_number = 2;
        proto::Damage back = d;
        back.cause = static_cast<std::uint8_t>(proto::DamageCause::rally_return);
        back.rally = proto::RallyReturn{};
        owner.Receive(back);
        Tick(owner, 55 * kMs, {boss});
        owner.BallReached(0x100, 2, 1, 60 * kMs);
        if (parried) {
            boss.animation = proto::Animation{"Parry", 0.0f, 1.0f};
            Tick(owner, 100 * kMs, {boss});
            boss.animation = proto::Animation{"Fly", 0.0f, 1.0f};
        }
        d.hit_record = StunRecord();
        owner.Receive(d);
        Tick(owner, 200 * kMs, {boss});
        CHECK(StunWrites(Tick(owner, 510 * kMs, {boss})).size() == 1);
        std::size_t asked = 0;
        for (const std::uint64_t at : {1'000, 1'700, 2'300}) {
            Tick(owner, at * kMs, {boss});
            asked += owner.TakeKnockDowns().size();
        }
        CHECK(asked == (parried ? 0 : 1));
    }
}

// boss-group-hits: the blast of a bomb King Dodongo ate can name nobody. Unsaid, its thrower was never counted, and at the
// last opening nobody may be missing: the fight stood still.
TEST_CASE("objects: boss-group-hits: a bomb he ate that names nobody is ours when our bomb ended at him") {
    const proto::HitRecord rec = StunRecord();
    auto& fights = CoopBossFights::TheFights();  // (only with Multiplayer fights on)
    fights.Forget();
    fights.Walk(std::vector<CoopBossFights::Fights::Body>{{"Enemy_DungeonBoss_Dodongo", 0x200, true}});
    fights.Told("Enemy_DungeonBoss_Dodongo", true);
    for (const bool our_bomb : {true, false}) {
        CAPTURE(our_bomb);
        Sync copy;
        copy.SetHurt(true);
        const Seen c = Enemy(0x200, 0x11, 2, 0.0f, "Enemy_DungeonBoss_Dodongo");
        Tick(copy, 0, {c}, 1);
        Own(copy, *copy.IdOf(0x200), 2, 4);
        Tick(copy, 50 * kMs, {c}, 1);
        Seen hit = c;
        hit.own_hit = true;
        hit.boss_hit_ours = false;
        hit.hit_record = rec;
        Tick(copy, 100 * kMs, {hit});
        Seen end = c;
        end.own_shot_end = our_bomb;  // (read gone some walks after its blast)
        Tick(copy, 200 * kMs, {end});
        const auto damage = All<proto::Damage>(Tick(copy, 310 * kMs, {c}));
        REQUIRE(damage.size() == (our_bomb ? 1u : 0u));
        if (our_bomb) {
            CHECK(damage[0].amount == 0);
            REQUIRE(damage[0].hit_record);
            CHECK(*damage[0].hit_record == rec);
        }
        CHECK(All<proto::Damage>(Tick(copy, 600 * kMs, {c})).empty());  // said once
    }
    fights.Forget();
}

// fix-boss-guest-stun-0152 (lane 12-21: a guest's boomerang on Big Octo, 2 of 2, no stun in the owner's game; the owner's
// own stuns it at once): the item's stun is a bad condition the weapon starts, which the replayed record does not bring.
TEST_CASE("objects: fix-boss-guest-stun-0152: a stun's DAMAGE names its item") {
    Sync copy;
    copy.SetHurt(true);
    const Seen c = Enemy(0x200, 0x11, 2, 0.0f, "Enemy_MiddleBoss_BigOcto");
    Tick(copy, 0, {c}, 1);
    Own(copy, *copy.IdOf(0x200), 2, 4);
    Tick(copy, 50 * kMs, {c}, 1);
    Seen hit = c;
    hit.own_hit = true;
    hit.boss_hit_ours = true;
    hit.hit_record = StunRecord();
    hit.stun_cause = static_cast<std::uint8_t>(proto::DamageCause::boomerang);
    Tick(copy, 100 * kMs, {hit});
    Tick(copy, 150 * kMs, {c});
    const auto damage = All<proto::Damage>(Tick(copy, 210 * kMs, {c}));
    REQUIRE(damage.size() == 1);
    CHECK(damage[0].amount == 0);
    CHECK(damage[0].cause == static_cast<std::uint8_t>(proto::DamageCause::boomerang));
}

TEST_CASE("objects: fix-boss-guest-stun-0152: our Link's hit no shot names is the hookshot out, else the held hammer") {
    using C = proto::DamageCause;
    struct Row {
        std::uint32_t strength;
        bool hook_out;
        const char* piece;
        C cause;
    };
    for (const Row& row : {Row{0x03010102, false, "Weapon_Hammer", C::hammer},
                           Row{0x03010100, false, "Weapon_Hammer", C::hammer},
                           Row{0x03010100, true, "Weapon_Hammer", C::hookshot},
                           Row{0x03010100, true, "", C::hookshot},
                           Row{0x03010102, true, "Weapon_Sword_Master", C::unknown},
                           Row{0x03010100, false, "Weapon_Sword_Master", C::unknown},
                           Row{0x03010100, false, "", C::unknown}}) {
        CAPTURE(row.strength);
        CAPTURE(row.hook_out);
        CAPTURE(row.piece);
        CHECK(CoopStunStart::CauseOfHeld(row.strength, row.hook_out, row.piece) == static_cast<std::uint8_t>(row.cause));
    }
}

TEST_CASE("objects: fix-boss-guest-stun-0152: the owner starts the item's condition once, for two players' stuns too") {
    using C = proto::DamageCause;
    struct Row {
        const char* name;
        C cause;
        bool words;  // an older game's: cause unknown, the boomerang's kind words in the record
        const char* anim;
        std::optional<int> condition;
    };
    for (const Row& row : {Row{"Enemy_MiddleBoss_BigOcto", C::boomerang, false, "", 7},
                           Row{"Enemy_MiddleBoss_BigOcto", C::unknown, true, "", 7},
                           Row{"Enemy_MiddleBoss_GerudoThief", C::hookshot, false, "", 8},
                           Row{"Enemy_MiddleBoss_GerudoThief", C::hammer, false, "", 9},
                           Row{"Enemy_DungeonBoss_Gohma", C::nut, false, "", 6},
                           Row{"Enemy_DungeonBoss_Gohma", C::seed, false, "", std::nullopt},
                           Row{"Enemy_DungeonBoss_Dodongo", C::bomb, false, "Inhale_Loop", std::nullopt}}) {
        CAPTURE(row.name);
        CAPTURE(static_cast<int>(row.cause));
        CAPTURE(row.anim);
        Sync owner;
        owner.SetHurt(true);
        Seen e = Enemy(0x100, 0x11, 2, 0.0f, row.name);
        if (*row.anim != 0) e.animation = proto::Animation{row.anim, 0.0f, 1.0f};
        Tick(owner, 0, {e}, 1);
        const proto::ObjectId id = *owner.IdOf(0x100);
        Own(owner, id, 1, 4);
        proto::Damage d;
        d.id = id;
        d.epoch = 4;
        d.amount = 0;
        d.player_number = 2;
        d.cause = static_cast<std::uint8_t>(row.cause);
        d.hit_record = StunRecord();
        if (row.words) {
            (*d.hit_record)[CoopHitReplay::kRecKind] = CoopPvpNative::kBoomerangKind0;
            (*d.hit_record)[CoopHitReplay::kRecKind + 1] = CoopPvpNative::kBoomerangKind1;
        }
        owner.Receive(d);
        Tick(owner, 100 * kMs, {e});
        auto writes = StunWrites(Tick(owner, 410 * kMs, {e}));
        REQUIRE(writes.size() == 1);
        CHECK(writes[0].record);
        CHECK(writes[0].condition == row.condition);
        // A third player's stun right after: its record is replayed as before, nothing is started twice.
        d.player_number = 3;
        owner.Receive(d);
        Tick(owner, 500 * kMs, {e});
        writes = StunWrites(Tick(owner, 910 * kMs, {e}));
        REQUIRE(writes.size() == 1);
        CHECK_FALSE(writes[0].condition);
    }
}

// guest-stun-2 (lane 12-23, Barinade: 11 of the guest's 12 hits "not read as ours", and the one told and replayed did
// nothing). A hit whose attacker the game names as nobody, or as a boss's part, is ours by its damage type while that
// item of ours is out; not beside another player's shot copy (three players), nor by any other type.
TEST_CASE("objects: guest-stun-2: a hit no attacker names is ours by its item's damage type, not beside another's shot") {
    using C = proto::DamageCause;
    namespace hr = CoopHitReplay;
    const auto of = [](std::uint32_t type) {
        proto::HitRecord rec = hr::kHitTemplate;
        rec[hr::kRecTypes] = 1u << type;
        rec[hr::kRecStrength] = 0x03010000u;  // the lane's word: no type in it
        return rec;
    };
    const auto cause = [](C c) { return static_cast<std::uint8_t>(c); };
    CHECK(CoopStunStart::OursByType(of(hr::kTypeBoomerang), true, false, false) == cause(C::boomerang));
    CHECK(CoopStunStart::OursByType(of(hr::kTypeHookshot), false, true, false) == cause(C::hookshot));
    CHECK(CoopStunStart::OursByType(of(hr::kTypeHammer), false, false, true) == cause(C::hammer));
    CHECK(CoopStunStart::OursByType(of(hr::kTypeBoomerang), false, true, true) == 0);  // our boomerang is not out
    CHECK(CoopStunStart::OursByType(of(hr::kTypeArrow), true, true, true) == 0);       // an arrow: by its actor only
    CHECK(CoopStunStart::OursByType(of(hr::kTypeBody), true, true, true) == 0);        // the boss touching itself

    for (const bool others_shot : {false, true}) {
        CAPTURE(others_shot);
        Sync copy;
        copy.SetHurt(true);
        copy.SetShotHitNear([others_shot](const proto::Vec3&, std::uint64_t) { return others_shot; });
        const Seen c = Enemy(0x200, 0x11, 2, 0.0f, "Enemy_DungeonBoss_Barinade");
        Tick(copy, 0, {c}, 1);
        Own(copy, *copy.IdOf(0x200), 2, 4);
        Tick(copy, 50 * kMs, {c}, 1);
        Seen hit = c;
        hit.own_hit = true;
        hit.boss_hit_ours = false;
        hit.hit_record = of(hr::kTypeBoomerang);
        hit.type_cause = cause(C::boomerang);
        Tick(copy, 100 * kMs, {hit});
        Tick(copy, 150 * kMs, {c});
        const auto damage = All<proto::Damage>(Tick(copy, 210 * kMs, {c}));
        REQUIRE(damage.size() == (others_shot ? 0u : 1u));
        if (others_shot) continue;
        CHECK(damage[0].amount == 0);
        CHECK(damage[0].cause == cause(C::boomerang));
        CHECK(damage[0].hit_record == hit.hit_record);
    }
    // The owner's replay names the item's type also when the record came with none; the record's own type wins.
    for (const auto& [types, want] : {std::pair<std::uint32_t, std::uint32_t>{0u, 1u << hr::kTypeBoomerang},
                                      {1u << hr::kTypeArrow, 1u << hr::kTypeArrow}}) {
        Sync owner;
        owner.SetHurt(true);
        const Seen e = Enemy(0x100, 0x11, 2, 0.0f, "Enemy_DungeonBoss_Barinade");
        Tick(owner, 0, {e}, 1);
        const proto::ObjectId id = *owner.IdOf(0x100);
        Own(owner, id, 1, 4);
        proto::Damage d;
        d.id = id;
        d.epoch = 4;
        d.amount = 0;
        d.player_number = 2;
        d.cause = cause(C::boomerang);
        d.hit_record = StunRecord();
        (*d.hit_record)[hr::kRecTypes] = types;
        owner.Receive(d);
        Tick(owner, 100 * kMs, {e});
        const auto writes = StunWrites(Tick(owner, 410 * kMs, {e}));
        REQUIRE(writes.size() == 1);
        REQUIRE(writes[0].record);
        CHECK((*writes[0].record)[hr::kRecTypes] == want);
    }
}

// The hook's drop too: a Gerudo Thief is stunned by the hookshot's own condition, not by the hit.
TEST_CASE("objects: fix-boss-guest-stun-0152: a hook that let our boss go starts the hookshot's condition") {
    Sync owner;
    owner.SetHurt(true);
    const Seen e = Enemy(0x100, 0x11, 2, 0.0f, "Enemy_MiddleBoss_GerudoThief");
    Tick(owner, 0, {e}, 1);
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1, 4);
    proto::Damage d;
    d.id = id;
    d.epoch = 4;
    d.amount = 0;
    d.player_number = 2;
    d.position = e.position;
    d.cause = static_cast<std::uint8_t>(proto::DamageCause::hook_pull);
    owner.Receive(d);
    Tick(owner, 100 * kMs, {e});
    d.cause = static_cast<std::uint8_t>(proto::DamageCause::hook_drop);
    d.hit_record = StunRecord();
    owner.Receive(d);
    std::vector<LifeWrite> all;
    for (int i = 1; i < 8; ++i) {
        const auto w = StunWrites(Tick(owner, (100 + 50 * i) * kMs, {e}));
        all.insert(all.end(), w.begin(), w.end());
    }
    REQUIRE(all.size() == 1);
    CHECK(all[0].hookshot);
    CHECK(all[0].condition == std::optional<int>(8));
}

// review-fix-boss-guest-hit-kd-0151: our hit on a boss copy held at 1 (its Life step cut it: no fall shows) took
// life: it goes whole as its DAMAGE (OwedHeld), never as a DAMAGE 0 too (the owner would replay its record twice).
TEST_CASE("objects: fix-boss-guest-hit-kd-0151: a held hit on a boss copy is its DAMAGE, no stun too") {
    const proto::HitRecord rec = StunRecord();
    for (const bool events : {false, true}) {
        CAPTURE(events);
        HeldCopy c(1, 12, events, "Enemy_DungeonBoss_Dodongo");
        c.Hit(20, 1, 3);
        std::int32_t hurt = 0;
        int zero = 0;
        for (std::uint64_t t = 20; t <= 900; t += 50) {
            Seen seen = Enemy(0x100, 0x11, 1, 0.0f, c.name);
            seen.own_hit = t == 20;
            seen.boss_hit_ours = t == 20;
            if (t == 20) seen.hit_record = rec;
            for (const auto& d : All<proto::Damage>(Tick(c.sync, kRefillT0 + t * kMs, {seen}))) {
                hurt += d.amount;
                zero += d.amount == 0 ? 1 : 0;
            }
        }
        CHECK(hurt == 3);
        CHECK(zero == 0);
    }
}

// fix-boss-stun-0152 (3.7, 3.8: a boss stun works only for the fight's starter; Gohma hangs in the air at the start).
// The cause needs a game run; each cause guess is its own sync note (a "coop: objects:" log line), so one combined
// test shows which one it is. On dev none of these lines existed.
TEST_CASE("objects: fix-boss-stun-0152: each boss stun and copy cause guess is a log line") {
    const proto::HitRecord rec = StunRecord();
    const char* kKd = "Enemy_DungeonBoss_Dodongo";
    const auto stun = [&rec](const proto::ObjectId& id, bool with_record) {
        proto::Damage d;
        d.id = id;
        d.epoch = 4;
        d.amount = 0;
        d.player_number = 2;
        if (with_record) d.hit_record = rec;
        return d;
    };
    // Owner: a stun with no record (A); a replayed stun our game never plays (D); one it plays (stunned).
    {
        Sync owner;
        owner.SetHurt(true);
        const Seen boss = Enemy(0x100, 0x11, 2, 0.0f, kKd);
        Tick(owner, 0, {boss}, 1);
        const proto::ObjectId id = *owner.IdOf(0x100);
        Own(owner, id, 1, 4);
        Tick(owner, 50 * kMs, {boss});
        owner.TakeNotes();
        owner.Receive(stun(id, false));
        Tick(owner, 100 * kMs, {boss});
        CHECK(Said(owner, "boss stun guess A"));
        owner.Receive(stun(id, true));
        Tick(owner, 200 * kMs, {boss});
        CHECK_FALSE(StunWrites(Tick(owner, 600 * kMs, {boss})).empty());
        Tick(owner, 1'000 * kMs, {boss});
        CHECK_FALSE(Said(owner, "boss stun guess D"));
        // guest-stun-3: no guess while he still eats the bomb, however long; the wait starts when he is done.
        Seen eats = boss;
        eats.animation = proto::Animation{"BombEat", 0.0f, 1.0f};
        Tick(owner, 2'200 * kMs, {eats});
        Tick(owner, 3'000 * kMs, {boss});
        CHECK_FALSE(Said(owner, "boss stun guess D"));
        Tick(owner, 3'800 * kMs, {boss});
        CHECK(Said(owner, "boss stun guess D"));
        owner.Receive(stun(id, true));
        Tick(owner, 4'700 * kMs, {boss});
        CHECK_FALSE(StunWrites(Tick(owner, 5'100 * kMs, {boss})).empty());
        Seen down = boss;
        down.animation = proto::Animation{"Down_Start", 0.0f, 1.0f};
        Tick(owner, 5'200 * kMs, {down});
        CHECK(Said(owner, "replayed stun stunned our Enemy_DungeonBoss_Dodongo"));
    }
    // Copy: our game's no-life hit not read as ours (E).
    {
        Sync copy;
        copy.SetHurt(true);
        const Seen c = Enemy(0x200, 0x11, 2, 0.0f, kKd);
        Tick(copy, 0, {c}, 1);
        Own(copy, *copy.IdOf(0x200), 2, 4);
        Tick(copy, 50 * kMs, {c});
        copy.TakeNotes();
        Seen hit = c;
        hit.own_hit = true;
        CHECK(All<proto::Damage>(Tick(copy, 100 * kMs, {hit})).empty());
        CHECK(Said(copy, "boss stun guess E"));
    }
    // Copy: Gohma held 10 m under its owner's place for over 1 s (F), said once.
    {
        Sync copy;
        const Seen c = Enemy(0x300, 0x12, 2, 0.0f, "Enemy_DungeonBoss_Gohma");
        Tick(copy, 0, {c}, 1);
        const proto::ObjectId id = *copy.IdOf(0x300);
        Own(copy, id, 2, 4);
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = id;
        s.epoch = 4;
        s.state.time.server_time_us = 50 * kMs;
        s.state.position = std::array<float, 3>{0.0f, 10.0f, 0.0f};
        copy.Receive(s);
        Tick(copy, 100 * kMs, {c});  // (the sample is applied after this walk)
        Tick(copy, 200 * kMs, {c});  // off from here
        Tick(copy, 1'100 * kMs, {c});
        CHECK_FALSE(Said(copy, "boss copy guess F"));
        Tick(copy, 1'300 * kMs, {c});
        CHECK(Said(copy, "boss copy guess F: our copy of Enemy_DungeonBoss_Gohma is 10.0 m off"));
        Tick(copy, 1'600 * kMs, {c});
        CHECK_FALSE(Said(copy, "boss copy guess F"));
    }
    // review-pr-457-0152: in a stun already when the replay is written, or handed on after it: no word on the replay.
    for (const bool handed_on : {false, true}) {
        CAPTURE(handed_on);
        Sync owner;
        owner.SetHurt(true);
        Seen boss = Enemy(0x100, 0x11, 2, 0.0f, kKd);
        if (!handed_on) boss.animation = proto::Animation{"Down_Loop", 0.0f, 1.0f};
        Tick(owner, 0, {boss}, 1);
        const proto::ObjectId id = *owner.IdOf(0x100);
        Own(owner, id, 1, 4);
        Tick(owner, 50 * kMs, {boss});
        owner.TakeNotes();
        owner.Receive(stun(id, true));
        Tick(owner, 100 * kMs, {boss});
        CHECK_FALSE(StunWrites(Tick(owner, 500 * kMs, {boss})).empty());
        if (handed_on) Own(owner, id, 2, 5);
        Tick(owner, 600 * kMs, {boss});
        Tick(owner, 2'200 * kMs, {boss});
        for (const std::string& note : owner.TakeNotes()) {
            CHECK(note.find("boss stun guess D") == std::string::npos);
            CHECK(note.find("replayed stun stunned") == std::string::npos);
        }
    }
    // review-pr-457-0152: another player's shot copy hit there: that hit is the thrower's, no guess E.
    {
        Sync copy;
        copy.SetHurt(true);
        copy.SetShotHitNear([](const proto::Vec3&, std::uint64_t) { return true; });
        const Seen c = Enemy(0x200, 0x11, 2, 0.0f, kKd);
        Tick(copy, 0, {c}, 1);
        Own(copy, *copy.IdOf(0x200), 2, 4);
        Tick(copy, 50 * kMs, {c});
        copy.TakeNotes();
        Seen hit = c;
        hit.own_hit = true;
        Tick(copy, 100 * kMs, {hit});
        CHECK_FALSE(Said(copy, "boss stun guess E"));
    }
    // review-pr-457-0152: a copy in place whose owner's sample names no animation is no difference (F).
    {
        Sync copy;
        Seen c = Enemy(0x300, 0x12, 2, 0.0f, "Enemy_DungeonBoss_Gohma");
        c.animation = proto::Animation{"Wait", 0.0f, 1.0f};
        Tick(copy, 0, {c}, 1);
        const proto::ObjectId id = *copy.IdOf(0x300);
        Own(copy, id, 2, 4);
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = id;
        s.epoch = 4;
        s.state.time.server_time_us = 50 * kMs;
        s.state.position = c.position;
        copy.Receive(s);
        for (std::uint64_t t = 100; t <= 1'600; t += 300) Tick(copy, t * kMs, {c});
        CHECK_FALSE(Said(copy, "boss copy guess F"));
    }
}

TEST_CASE("objects: phase 4: the owner replays a stun not handed over in 300 ms, never with a hand-over pending") {
    const proto::HitRecord rec = StunRecord();
    const auto setup = [](Sync& owner) {
        owner.SetHurt(true);
        Tick(owner, 0, {Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Dekubaba")}, 1);
        const proto::ObjectId id = *owner.IdOf(0x100);
        Own(owner, id, 1, 4);
        return id;
    };
    const auto stun = [&rec](const proto::ObjectId& id, bool with_record = true) {
        proto::Damage d;
        d.id = id;
        d.epoch = 4;
        d.amount = 0;
        d.player_number = 2;
        if (with_record) d.hit_record = rec;
        return d;
    };
    const Seen e = Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Dekubaba");
    // Still ours 300 ms on, nothing asked: its hit replayed with no life, so our game makes the stun.
    {
        Sync owner;
        const proto::ObjectId id = setup(owner);
        owner.Receive(stun(id));
        CHECK(StunWrites(Tick(owner, 100 * kMs, {e})).empty());
        CHECK(StunWrites(Tick(owner, 300 * kMs, {e})).empty());  // (taken at 100: 300 ms from there)
        owner.TakeNotes();
        const auto writes = StunWrites(Tick(owner, 410 * kMs, {e}));
        REQUIRE(writes.size() == 1);
        CHECK(writes[0].address == 0x100);
        CHECK(writes[0].hurt == 0);
        CHECK(writes[0].life == 2);
        CHECK(writes[0].hitter == 2);
        REQUIRE(writes[0].record);
        CHECK(*writes[0].record == rec);
        CHECK(owner.StunsReplayed() == 1);
        CHECK(Said(owner, "was not handed over in 300 ms"));
        CHECK(StunWrites(Tick(owner, 800 * kMs, {e})).empty());  // once
    }
    // review-0121-b: a HANDOVER_ASK came with it (the server hands it to the stunner): never replayed here.
    {
        Sync owner;
        const proto::ObjectId id = setup(owner);
        owner.Receive(stun(id));
        owner.Receive(proto::HandoverAsk{id, 4, 2});
        Tick(owner, 100 * kMs, {e});
        owner.TakeNotes();
        CHECK(StunWrites(Tick(owner, 410 * kMs, {e})).empty());
        CHECK(Said(owner, "is pending: not replayed here"));
        CHECK(owner.StunsReplayed() == 0);
    }
    // ... and an ask answered before the stun, still pending (no owner news yet): not replayed either.
    {
        Sync owner;
        const proto::ObjectId id = setup(owner);
        owner.Receive(proto::HandoverAsk{id, 4, 3});
        Tick(owner, 100 * kMs, {e});
        owner.Receive(stun(id));
        Tick(owner, 200 * kMs, {e});
        CHECK(StunWrites(Tick(owner, 520 * kMs, {e})).empty());
    }
    // Handed on (owner news to the stunner) before the 300 ms: its game stuns it; nothing here.
    {
        Sync owner;
        const proto::ObjectId id = setup(owner);
        owner.Receive(stun(id));
        owner.Receive(proto::HandoverAsk{id, 4, 2});
        Tick(owner, 100 * kMs, {e});
        Own(owner, id, 2, 5);
        owner.TakeNotes();
        CHECK(StunWrites(Tick(owner, 410 * kMs, {e})).empty());
        CHECK(Said(owner, "was handed on"));
    }
    // An ask whose hand-over never came (refused, no owner news): pending only kAskPendingUs, then it replays.
    {
        Sync owner;
        const proto::ObjectId id = setup(owner);
        owner.Receive(proto::HandoverAsk{id, 4, 3});
        Tick(owner, 100 * kMs, {e});
        owner.Receive(stun(id));
        Tick(owner, 1200 * kMs, {e});
        CHECK(StunWrites(Tick(owner, 1510 * kMs, {e})).size() == 1);
    }
    // An older game's DAMAGE 0 (no record), and our own: nothing to replay.
    {
        Sync owner;
        const proto::ObjectId id = setup(owner);
        owner.Receive(stun(id, false));
        Tick(owner, 100 * kMs, {e});
        CHECK(StunWrites(Tick(owner, 410 * kMs, {e})).empty());
        proto::Damage mine = stun(id);
        mine.player_number = 1;
        owner.Receive(mine);
        Tick(owner, 500 * kMs, {e});
        CHECK(StunWrites(Tick(owner, 900 * kMs, {e})).empty());
    }
    // design-enemy-sync phase 6: a boss's too (its copy's own stun is bounded at 500 ms after its DAMAGE 0).
    {
        Sync owner;
        owner.SetHurt(true);
        const Seen boss = Enemy(0x100, 0x11, 2, 0.0f, "Enemy_DungeonBoss_Gohma");
        Tick(owner, 0, {boss}, 1);
        const proto::ObjectId id = *owner.IdOf(0x100);
        Own(owner, id, 1, 4);
        owner.Receive(stun(id));
        Tick(owner, 100 * kMs, {boss});
        const auto writes = StunWrites(Tick(owner, 410 * kMs, {boss}));
        REQUIRE(writes.size() == 1);
        CHECK(writes[0].hurt == 0);
        REQUIRE(writes[0].record);
        CHECK(*writes[0].record == rec);
    }
}

// ---- design-form-unlock-counts phase 2b: who gets the kill (KILL_CREDIT + the count gate's table) ----

namespace {
// The count gate's answer for the actor as the wrap's handler would ask it (forms on, outside the hall unless said, a
// player's last hit).
CoopKillGate::Verdict GateFor(std::uint64_t actor, std::string_view scene = kScene) {
    const CoopKillGate::Table::Entry e = CoopKillGate::TheTable().Look(actor);
    return CoopKillGate::Decide(CoopKillGate::Facts{.switch_on = true,
                                                    .hall = CoopKillGate::IsHall(scene),
                                                    .copy = e.copy,
                                                    .credited = e.credited,
                                                    .attacker = CoopKillGate::Attacker::player});
}
proto::Damage Hit(const proto::ObjectId& id, std::uint8_t from, std::int32_t amount) {
    proto::Damage d;
    d.player_number = from;
    d.id = id;
    d.amount = amount;
    return d;
}
}  // namespace

TEST_CASE("kill credit 2b: our enemy killed by P: one KILL_CREDIT to P, marked in the gate in the same pass, our count refused") {
    Sync sync;
    sync.credit_kills = true;
    Tick(sync, 0, {Enemy(0x100, 0x11, 3, 0.0f, "Enemy_Stalchild_Big")});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    Tick(sync, 5 * kMs, {Enemy(0x100, 0x11, 3, 0.0f, "Enemy_Stalchild_Big")});
    CHECK(GateFor(0x100).why == CoopKillGate::Why::count);  // ours, nobody credited yet
    sync.Receive(Hit(id, 2, 5));
    const auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 3, 0.0f, "Enemy_Stalchild_Big")});
    const auto credit = All<proto::KillCredit>(step);
    REQUIRE(credit.size() == 1);
    CHECK(credit[0].killer == 2);
    // The walk still reads life 3 (our write of 0 is not in yet): our game's death procedure has not run, and the
    // gate already refuses its count (review n2: MarkCredited inside CreditKill, not at the next walk).
    CHECK(CoopKillGate::TheTable().Look(0x100).credited);
    CHECK(GateFor(0x100).why == CoopKillGate::Why::credited);
    CHECK_FALSE(GateFor(0x100).counted);
    // A second lethal DAMAGE (a third player's, same frame): one killer per enemy.
    sync.Receive(Hit(id, 3, 5));
    CHECK(All<proto::KillCredit>(Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 0, 0.0f, "Enemy_Stalchild_Big")})).empty());
    CHECK(CoopKillGate::TheTable().Look(0x100).credited);  // (kept by the walk's publish)
}

TEST_CASE("kill credit 2b: killed by us or untouched: no credit and our count stands, a copy's count is refused") {
    Sync sync;
    sync.credit_kills = true;
    Tick(sync, 0, {Enemy(0x100, 0x11, 1), Enemy(0x200, 0x12, 1, 5.0f, "Enemy_Wolfos")});
    const proto::ObjectId mine = *sync.IdOf(0x100);
    const proto::ObjectId theirs = *sync.IdOf(0x200);
    Own(sync, mine, 1);
    Own(sync, theirs, 2);
    auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 0), Enemy(0x200, 0x12, 1, 5.0f, "Enemy_Wolfos")});
    CHECK(All<proto::KillCredit>(step).empty());
    CHECK(GateFor(0x100).why == CoopKillGate::Why::count);
    CHECK(CoopKillGate::TheTable().Look(0x200).copy);
    CHECK(GateFor(0x200).why == CoopKillGate::Why::copy);
    CHECK_FALSE(GateFor(0x200).counted);
    // Not Enemy_: never in the table. 0x100 and 0x200 left the walk (two walks miss them): dropped.
    Tick(sync, 20 * kMs, {Enemy(0x300, 0x13, 1, 9.0f, "Obj_Pot")});
    Tick(sync, 25 * kMs, {Enemy(0x300, 0x13, 1, 9.0f, "Obj_Pot")});
    CHECK_FALSE(CoopKillGate::TheTable().Look(0x300).copy);
    CHECK(CoopKillGate::TheTable().Size() == 0);
    // The scene changes (Reset): the table is forgotten.
    Tick(sync, 30 * kMs, {Enemy(0x200, 0x12, 1, 5.0f, "Enemy_Wolfos")});
    REQUIRE(CoopKillGate::TheTable().Size() == 1);
    Tick(sync, 40 * kMs, {}, 1, "Spot_Other");
    CHECK(CoopKillGate::TheTable().Size() == 0);
}

TEST_CASE("kill credit 2b: no credit in the hall (Boss Rush), for anyone") {
    REQUIRE(CoopKillGate::IsHall("WolfosStage"));
    Sync sync;
    sync.credit_kills = true;
    Tick(sync, 0, {Enemy(0x100, 0x11, 3, 0.0f, "Enemy_Wolfos")}, 1, "WolfosStage");
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    sync.Receive(Hit(id, 2, 5));
    const auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 3, 0.0f, "Enemy_Wolfos")}, 1, "WolfosStage");
    CHECK(All<proto::KillCredit>(step).empty());
    CHECK_FALSE(CoopKillGate::TheTable().Look(0x100).credited);
    CHECK(GateFor(0x100, "WolfosStage").why == CoopKillGate::Why::hall);
}

TEST_CASE("design-rogue-bosses B0: no KILL_CREDIT in a Trial run (a run's mini-boss, a plain enemy), for anyone") {
    const std::string boss = "Enemy_MiddleBoss_FlareDancer";
    Sync sync;
    sync.credit_kills = true;
    std::vector<std::string> self_credits;
    sync.credit_self = [&](const std::string& enemy) { self_credits.push_back(enemy); };
    sync.SetRogueRun(true, 3);
    Tick(sync, 0, {Enemy(0x100, 0x11, 3, 0.0f, boss), Enemy(0x200, 0x12, 3, 5.0f, "Enemy_Wolfos")});
    const proto::ObjectId id = *sync.IdOf(0x100);
    const proto::ObjectId wolfos = *sync.IdOf(0x200);
    Own(sync, id, 1);
    Own(sync, wolfos, 1);
    sync.Receive(Where(2, kScene, 5 * kMs));
    sync.Receive(Hit(id, 2, 5));
    sync.Receive(Hit(wolfos, 2, 5));
    CHECK(All<proto::KillCredit>(Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 3, 0.0f, boss),
                                                        Enemy(0x200, 0x12, 3, 5.0f, "Enemy_Wolfos")}))
              .empty());
    Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 0, 0.0f, boss)});
    CHECK(All<proto::KillCredit>(Tick(sync, 30 * kMs, {})).empty());
    CHECK(All<proto::KillCredit>(Tick(sync, 40 * kMs, {})).empty());  // (the kept-dead boss's death point too)
    CHECK(self_credits.empty());
    CHECK_FALSE(CoopKillGate::TheTable().Look(0x200).credited);
}

TEST_CASE("rca-trial-no-enemies F13: an elite's id says so to every game, its death carries it, a plain one's does not") {
    const std::string kind = "Enemy_Moblin";
    Sync host;
    Sync guest;
    host.SetRogueRun(true, 3);   // (the field arena: each game makes its share)
    guest.SetRogueRun(true, 3);
    const std::uint64_t none = 0;
    Tick(guest, 0, {}, 2);   // (a new scene forgets what was made before it)
    guest.ShareMade(0x100, kind, true);
    guest.ShareMade(0x200, kind);
    const auto step = Tick(guest, 5 * kMs, {Enemy(0x100, none, 3, 0.0f, kind), Enemy(0x200, none, 3, 9.0f, kind)}, 2);
    const auto spawns = All<proto::ObjectSpawn>(step);
    REQUIRE(spawns.size() == 2);
    Tick(host, 0, {}, 1);
    for (const auto& s : spawns) {
        auto heard = s;
        heard.player_number = 2;
        host.Receive(heard);
    }
    Tick(host, 10 * kMs, {}, 1);
    for (const auto& s : spawns) {
        proto::ObjectRemove r;
        r.id = s.id;
        r.reason = proto::RemoveReason::dead;
        r.player_number = 2;
        host.Receive(r);
    }
    Tick(host, 20 * kMs, {}, 1);
    const auto deaths = host.TakeRogueDeaths();
    REQUIRE(deaths.size() == 2);
    CHECK(deaths[0].Elite() != deaths[1].Elite());
    for (const auto& d : deaths) {
        CHECK(d.Elite() == (d.id == *guest.IdOf(0x100)));
    }
}

TEST_CASE("build-rogue-p2-elites-0145 N4: another game's elite comes to our director as an elite copy, a plain one not") {
    const std::string kind = "Enemy_TorchSlug";
    Sync host;
    Sync guest;
    host.SetRogueRun(true, 3);
    guest.SetRogueRun(true, 3);
    const std::uint64_t none = 0;
    Tick(guest, 0, {}, 2);
    guest.ShareMade(0x100, kind, true);
    guest.ShareMade(0x200, kind);
    const auto spawns = All<proto::ObjectSpawn>(
        Tick(guest, 5 * kMs, {Enemy(0x100, none, 3, 1.0f, kind), Enemy(0x200, none, 3, 2.0f, kind)}, 2));
    REQUIRE(spawns.size() == 2);
    host.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(host, 0, {}, 1);
    for (const auto& s : spawns) {
        auto heard = s;
        heard.player_number = 2;
        host.Receive(heard);
    }
    std::uint64_t t = 10 * kMs;
    for (int i = 0; i < 4 && host.Creates().size() < 2; ++i, t += kEncounterWaitUs) {
        Tick(host, t, {}, 1);
    }
    const auto creates = host.Creates();
    REQUIRE(creates.size() == 2);
    unsigned elites = 0;
    for (const auto& c : creates) {
        CHECK(c.name == kind);
        elites += c.elite ? 1 : 0;
    }
    CHECK(elites == 1);
}

TEST_CASE("Bongo's small hands: one made here is shared as an ordinary enemy and made in the other game") {
    const std::string hand = "Enemy_Floormaster_Little";
    const std::uint64_t none = 0;
    Sync a;  // player 3
    Tick(a, 0, {}, 3);
    a.ShareFight(0x100, hand);
    const auto spawns = All<proto::ObjectSpawn>(Tick(a, 5 * kMs, {Enemy(0x100, none, 2, 0.0f, hand)}, 3));
    REQUIRE(spawns.size() == 1);
    CHECK_FALSE(a.IsRogue(spawns[0].id));
    CHECK_FALSE(Sync::IsRaised(spawns[0].id));
    Sync b;  // player 1
    b.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
    Tick(b, 0, {}, 1);
    auto heard = spawns[0];
    heard.player_number = 3;
    b.Receive(heard);
    std::uint64_t t = 10 * kMs;
    for (int i = 0; i < 4 && b.Creates().empty(); ++i, t += kEncounterWaitUs) Tick(b, t, {}, 1);
    REQUIRE(b.Creates().size() == 1);
    CHECK(b.Creates()[0].name == hand);
}

TEST_CASE("hv raise: every raised kind is made in the other games, and is no twin of a spawn of theirs") {
    const std::uint64_t none = 0;
    for (const std::string_view kind : proto::kHvKinds) {
        INFO(std::string(kind));
        Sync villain;  // player 3
        Tick(villain, 0, {}, 3);
        villain.ShareRaised(0x100, std::string(kind));
        const auto spawns =
            All<proto::ObjectSpawn>(Tick(villain, 5 * kMs, {Enemy(0x100, none, 3, 0.0f, std::string(kind))}, 3));
        REQUIRE(spawns.size() == 1);
        CHECK(Sync::IsRaised(spawns[0].id));
        CHECK_FALSE(villain.IsRogue(spawns[0].id));

        Sync hero;  // player 1
        hero.SetPlayer(proto::Vec3{0.0f, 0.0f, 0.0f});
        Tick(hero, 0, {}, 1);
        auto heard = spawns[0];
        heard.player_number = 3;
        hero.Receive(heard);
        std::uint64_t t = 10 * kMs;
        for (int i = 0; i < 4 && hero.Creates().empty(); ++i, t += kEncounterWaitUs) Tick(hero, t, {}, 1);
        REQUIRE(hero.Creates().size() == 1);
        CHECK(hero.Creates()[0].name == kind);
    }
    // Two Villains raise from one model at once: both stay, in both games (an unmarked pair is one: row 348).
    const std::string moblin = "Enemy_Moblin";
    Sync a, b;
    Tick(a, 0, {}, 2);
    Tick(b, 0, {}, 3);
    a.ShareRaised(0x100, moblin);
    b.ShareRaised(0x200, moblin);
    const auto from_a = All<proto::ObjectSpawn>(Tick(a, 5 * kMs, {Enemy(0x100, none, 3, 0.0f, moblin)}, 2));
    const auto from_b = All<proto::ObjectSpawn>(Tick(b, 5 * kMs, {Enemy(0x200, none, 3, 2.0f, moblin)}, 3));
    REQUIRE(from_a.size() == 1);
    REQUIRE(from_b.size() == 1);
    a.Receive(from_b[0]);
    b.Receive(from_a[0]);
    CHECK(All<proto::ObjectRemove>(Tick(a, 10 * kMs, {Enemy(0x100, none, 3, 0.0f, moblin)}, 2)).empty());
    CHECK(All<proto::ObjectRemove>(Tick(b, 10 * kMs, {Enemy(0x200, none, 3, 2.0f, moblin)}, 3)).empty());
    CHECK(a.Creates().size() == 1);
    CHECK(b.Creates().size() == 1);
    CHECK(b.IdOf(0x200) == from_b[0].id);
}

TEST_CASE("rogue prop: a run's chest and pot are shared as made ids of their kind, and are no run enemies") {
    using Prop = CoopRogueProp::Kind;
    const std::string chest(CoopRogueProp::kChestSmall), pot(CoopRogueProp::kPot);
    const std::uint64_t none = 0;
    auto chest_seen = Enemy(0x100, none, 1, 0.0f, chest);
    chest_seen.life.reset();
    Sync host;  // player 1, the run's owner
    host.SetRogueRun(true, 0);
    host.SetPlayer(proto::Vec3{6.0f, 0.0f, 0.0f});
    // A chest nobody made for the run is no shared object: a story chest is a flag.
    CHECK(All<proto::ObjectSpawn>(Tick(host, 0, {chest_seen}, 1)).empty());
    host.ShareProp(0x100, chest, Prop::chest);
    host.ShareProp(0x200, pot, Prop::pot);
    CHECK(host.IsPropAt(0x100));
    const auto spawns =
        All<proto::ObjectSpawn>(Tick(host, 5 * kMs, {chest_seen, Enemy(0x200, none, 1, 8.0f, pot)}, 1));
    REQUIRE(spawns.size() == 2);
    for (const auto& s : spawns) {
        CHECK(Sync::PropKind(s.id) == (s.actor == chest ? Prop::chest : Prop::pot));
        CHECK_FALSE(host.IsRogue(s.id));
        CHECK_FALSE(Sync::IsRaised(s.id));
    }
    CHECK(host.PropsHere().size() == 2);
    CHECK(host.RogueCounts().total == 0);

    // A guest in the run makes both, as the game's own and never again once gone.
    Sync guest;  // player 2
    guest.SetRogueRun(true, 0);
    Tick(guest, 0, {}, 2);
    for (const auto& s : spawns) guest.Receive(s);
    Tick(guest, 5 * kMs, {}, 2);
    REQUIRE(guest.Creates().size() == 2);
    for (const auto& c : guest.Creates()) {
        CHECK(c.prop);
        CHECK(c.remakes == 0);
    }
    // Out of a run (story play), or with a kind that is not its actor's, neither is made.
    Sync story;
    Tick(story, 0, {}, 2);
    for (const auto& s : spawns) story.Receive(s);
    Tick(story, 5 * kMs, {}, 2);
    CHECK(story.Creates().empty());
    Sync wrong;
    wrong.SetRogueRun(true, 0);
    Tick(wrong, 0, {}, 2);
    auto odd = spawns[0];
    odd.id.value ^= CoopRogueProp::KindBits(Prop::torch);
    wrong.Receive(odd);
    Tick(wrong, 5 * kMs, {}, 2);
    CHECK(wrong.Creates().empty());
}

TEST_CASE("rogue prop: a removed chest our Link is opening goes when that event is over") {
    using Prop = CoopRogueProp::Kind;
    const std::string chest(CoopRogueProp::kChestBig);
    const std::uint64_t none = 0;
    Sync guest;
    guest.SetRogueRun(true, 0);
    guest.SetPlayer(proto::Vec3{1.0f, 0.0f, 0.0f});
    Tick(guest, 0, {}, 2);
    proto::ObjectSpawn spawn;
    spawn.id = {proto::ObjectKind::made, 1, CoopRogueProp::KindBits(Prop::chest) | 1};
    spawn.actor = chest;
    spawn.state.position = proto::Vec3{0.0f, 0.0f, 0.0f};
    guest.Receive(spawn);
    Tick(guest, 5 * kMs, {}, 2);
    REQUIRE(guest.Creates().size() == 1);
    guest.Bind({{guest.Creates()[0].key, 0x300}});
    auto seen = Enemy(0x300, none, 1, 0.0f, chest);
    seen.life.reset();
    Tick(guest, 10 * kMs, {seen}, 2);
    guest.SetEvent(true, 11 * kMs);
    proto::ObjectRemove remove;
    remove.player_number = 1;
    remove.id = spawn.id;
    remove.reason = proto::RemoveReason::gone;
    guest.Receive(remove);
    Tick(guest, 15 * kMs, {seen}, 2);
    REQUIRE(guest.Creates().size() == 1);
    CHECK_FALSE(guest.Creates()[0].removed);
    guest.SetEvent(false, 20 * kMs);
    REQUIRE(guest.Creates().size() == 1);
    CHECK(guest.Creates()[0].removed);
}

TEST_CASE("rogue prop: a pot its maker comes back to is made here, and a restarted game takes no number twice (larvae-return)") {
    using Prop = CoopRogueProp::Kind;
    const std::string pot(CoopRogueProp::kPot);
    const std::uint64_t none = 0;
    Sync b;  // player 2 made pot 5, its game started again (its own count is 0); player 1 has the pot now
    b.SetRogueRun(true, 0);
    Tick(b, 0, {}, 2);
    proto::ObjectSpawn s;
    s.player_number = 1;
    s.id = {proto::ObjectKind::made, 2, 5 | CoopRogueProp::KindBits(Prop::pot)};
    s.actor = pot;
    s.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
    b.Receive(s);
    Tick(b, 5 * kMs, {}, 2);
    REQUIRE(b.Creates().size() == 1);
    CHECK(b.Creates()[0].prop);
    CHECK(b.OwnerOf(s.id) == 1);
    b.ShareProp(0x200, pot, Prop::pot);
    const auto ours = All<proto::ObjectSpawn>(Tick(b, 10 * kMs, {Enemy(0x200, none, 1, 8.0f, pot)}, 2));
    REQUIRE(ours.size() == 1);
    CHECK(ours[0].id.value == (6 | CoopRogueProp::KindBits(Prop::pot)));
}

TEST_CASE("rogue prop: a broken pot names its breaker once, also one a leaving maker handed to us") {
    using Prop = CoopRogueProp::Kind;
    const std::string pot(CoopRogueProp::kPot);
    const std::uint64_t none = 0;
    Sync host;
    host.SetRogueRun(true, 0);
    host.SetPlayer(proto::Vec3{50.0f, 0.0f, 0.0f});  // far: not broken by us
    Tick(host, 0, {}, 1);
    host.ShareProp(0x200, pot, Prop::pot);
    const auto spawns = All<proto::ObjectSpawn>(Tick(host, 5 * kMs, {Enemy(0x200, none, 1, 0.0f, pot)}, 1));
    REQUIRE(spawns.size() == 1);
    proto::Damage hit;
    hit.player_number = 3;
    hit.id = spawns[0].id;
    hit.amount = 1;
    host.Receive(hit);
    Tick(host, 10 * kMs, {Enemy(0x200, none, 1, 0.0f, pot)}, 1);
    std::vector<Sync::PropGone> gone;
    for (int i = 1; i <= 4; ++i) {
        Tick(host, (10 + 5 * static_cast<std::uint64_t>(i)) * kMs, {}, 1);
        for (auto& g : host.TakePropsGone()) gone.push_back(g);
    }
    REQUIRE(gone.size() == 1);
    CHECK(gone[0].by == 3);
    CHECK(gone[0].broken);
    CHECK(gone[0].id == spawns[0].id);

    // Player 1's pot, player 2's to answer for since player 1 left; player 2's Link smashes it.
    Sync heir;
    heir.SetRogueRun(true, 0);
    heir.SetPlayer(proto::Vec3{1.0f, 0.0f, 0.0f});
    Tick(heir, 0, {}, 2);
    heir.Receive(spawns[0]);
    Tick(heir, 5 * kMs, {}, 2);
    REQUIRE(heir.Creates().size() == 1);
    const std::uint64_t key = heir.Creates()[0].key;
    heir.Bind({{key, 0x300}});
    CHECK(heir.IsPropAt(0x300));
    Tick(heir, 10 * kMs, {Enemy(0x300, none, 1, 0.0f, pot)}, 2);
    Own(heir, spawns[0].id, 2);
    Tick(heir, 15 * kMs, {Enemy(0x300, none, 1, 0.0f, pot)}, 2);
    std::size_t removes = 0;
    gone.clear();
    for (int i = 1; i <= 4; ++i) {
        const auto out = Tick(heir, (15 + 5 * static_cast<std::uint64_t>(i)) * kMs, {}, 2);
        for (const auto& r : All<proto::ObjectRemove>(out)) {
            ++removes;
            CHECK(r.reason == proto::RemoveReason::dead);  // (its life was never read at 0: smashed all the same)
            CHECK(r.breaker == 2);
        }
        for (auto& g : heir.TakePropsGone()) gone.push_back(g);
    }
    REQUIRE(gone.size() == 1);
    CHECK(gone[0].by == 2);
    CHECK(removes == 1);  // gone for everyone
}

TEST_CASE("rogue prop: a guest tells the owner its own Link's hit or throw on a pot, not that he only stood near") {
    using Prop = CoopRogueProp::Kind;
    const std::string pot(CoopRogueProp::kPot);
    const std::uint64_t none = 0;
    for (const bool struck : {false, true}) {
        CAPTURE(struck);
        Sync host;
        host.SetRogueRun(true, 0);
        host.SetPlayer(proto::Vec3{50.0f, 0.0f, 0.0f});
        Tick(host, 0, {}, 1);
        host.ShareProp(0x200, pot, Prop::pot);
        const auto spawns = All<proto::ObjectSpawn>(Tick(host, 5 * kMs, {Enemy(0x200, none, 1, 0.0f, pot)}, 1));
        REQUIRE(spawns.size() == 1);
        Sync guest;
        guest.SetRogueRun(true, 0);
        // (his throw lands far from him; without one he only stands beside it)
        guest.SetPlayer(struck ? proto::Vec3{20.0f, 0.0f, 0.0f} : proto::Vec3{1.0f, 0.0f, 0.0f});
        Tick(guest, 0, {}, 2);
        guest.Receive(spawns[0]);
        Tick(guest, 5 * kMs, {}, 2);
        REQUIRE(guest.Creates().size() == 1);
        guest.Bind({{guest.Creates()[0].key, 0x300}});
        Own(guest, spawns[0].id, 1);
        Tick(guest, 10 * kMs, {Enemy(0x300, none, 1, 0.0f, pot)}, 2);
        if (struck) guest.SetPropsStruck({0x300});
        std::vector<proto::Damage> told;
        for (int i = 1; i <= 4; ++i) {
            for (const auto& d : All<proto::Damage>(Tick(guest, (10 + 5 * static_cast<std::uint64_t>(i)) * kMs, {}, 2))) {
                told.push_back(d);
            }
        }
        REQUIRE(told.size() == 1);
        CHECK((told[0].cause == static_cast<std::uint8_t>(proto::DamageCause::prop_hit)) == struck);
        told[0].player_number = 2;
        host.Receive(told[0]);
        Tick(host, 40 * kMs, {Enemy(0x200, none, 1, 0.0f, pot)}, 1);
        std::vector<Sync::PropGone> gone;
        for (int i = 1; i <= 4; ++i) {
            Tick(host, (40 + 5 * static_cast<std::uint64_t>(i)) * kMs, {}, 1);
            for (auto& g : host.TakePropsGone()) gone.push_back(g);
        }
        REQUIRE(gone.size() == 1);
        CHECK(gone[0].by == 2);
        CHECK(gone[0].struck == (struck ? 2 : 0));
    }
}

namespace {
// Player 1's pot in player 2's game, at 0x300 there.
struct GuestPot {
    const std::string pot{CoopRogueProp::kPot};
    Sync guest;
    proto::ObjectId id{};
    std::uint64_t at = 10 * kMs;
    explicit GuestPot(float from_him) {
        Sync host;
        host.SetRogueRun(true, 0);
        Tick(host, 0, {}, 1);
        host.ShareProp(0x200, pot, CoopRogueProp::Kind::pot);
        const auto spawns = All<proto::ObjectSpawn>(Tick(host, 5 * kMs, {Enemy(0x200, 0, 1, 0.0f, pot)}, 1));
        REQUIRE(spawns.size() == 1);
        id = spawns[0].id;
        guest.SetRogueRun(true, 0);
        guest.SetPlayer(proto::Vec3{from_him, 0.0f, 0.0f});
        Tick(guest, 0, {}, 2);
        guest.Receive(spawns[0]);
        Tick(guest, 5 * kMs, {}, 2);
        REQUIRE(guest.Creates().size() == 1);
        guest.Bind({{guest.Creates()[0].key, 0x300}});
        Own(guest, id, 1);
        Stands();
    }
    void Stands(std::int32_t life = 1) { Tick(guest, at += 5 * kMs, {Enemy(0x300, 0, life, 0.0f, pot)}, 2); }
    // It is off his walk from here: what his game says of its end.
    std::vector<proto::ObjectRemove> Goes() {
        std::vector<proto::ObjectRemove> out;
        for (int i = 0; i < 5; ++i) {
            for (const auto& r : All<proto::ObjectRemove>(Tick(guest, at += 5 * kMs, {}, 2))) out.push_back(r);
        }
        return out;
    }
};
}  // namespace

TEST_CASE("fix-trial-pot-power-lost-0153: a pot handed to a guest: his word says whose own hit or throw broke it") {
    std::uint8_t by = 0;
    bool own_hit = false;
    float from_him = 50.0f;
    bool his = false;
    std::uint8_t others = 0;
    std::int32_t life = 1;
    auto cause = proto::DamageCause::prop_hit;
    SUBCASE("his own hit, beside it") { from_him = 1.0f; his = true; by = 2; own_hit = true; }
    SUBCASE("his throw, bomb or shot, far off") { his = true; by = 2; own_hit = true; }
    SUBCASE("the host's hit") { others = 1; by = 1; own_hit = true; }
    SUBCASE("a third player's hit, the guest beside it") { from_him = 1.0f; others = 3; by = 3; own_hit = true; }
    SUBCASE("a third player only stood near") { others = 3; cause = proto::DamageCause::unknown; by = 3; }
    SUBCASE("the guest only stood near") { from_him = 1.0f; by = 2; }
    SUBCASE("an enemy") { life = 0; }
    GuestPot g(from_him);
    Own(g.guest, g.id, 2, 1);
    g.Stands();
    if (his) g.guest.SetPropsStruck({0x300});
    if (others != 0) {
        proto::Damage d;
        d.player_number = others;
        d.id = g.id;
        d.epoch = 1;
        d.amount = 1;
        d.cause = static_cast<std::uint8_t>(cause);
        g.guest.Receive(d);
        g.Stands();
    }
    if (life == 0) g.Stands(0);
    const auto said = g.Goes();
    REQUIRE(said.size() == 1);
    CHECK(said[0].reason == proto::RemoveReason::dead);
    CHECK(said[0].breaker == by);
    CHECK(said[0].own_hit == own_hit);
}

TEST_CASE("fix-trial-guest-pot-breaks-landing-0152: a copy its own fall broke is made again, its owner's stays whole") {
    const auto damages = [](GuestPot& g) {
        std::size_t n = 0;
        for (int i = 0; i < 5; ++i) n += All<proto::Damage>(Tick(g.guest, g.at += 5 * kMs, {}, 2)).size();
        return n;
    };
    SUBCASE("far from him or beside him, its life read at 0 or not") {
        for (const float from : {20.0f, 1.0f}) {
            for (const std::int32_t life : {1, 0}) {
                CAPTURE(from);
                CAPTURE(life);
                GuestPot g(from);
                const auto key = g.guest.Creates()[0].key;
                g.guest.SetPropsStruck({}, {0x300});
                g.Stands(life);
                CHECK(damages(g) == 0);            // (the host's would break by it)
                CHECK(g.guest.Creates().empty());  // the owner's word comes first
                g.at += Sync::kPropRemakeUs;
                CHECK(g.Goes().empty());
                REQUIRE(g.guest.Creates().size() == 1);
                const auto again = g.guest.Creates()[0];
                CHECK(again.key != key);
                CHECK(again.prop);
                CHECK_FALSE(again.removed);
                g.guest.Bind({{again.key, 0x300}});  // (the address may come back)
                g.guest.SetPropsStruck({});
                g.Stands();
                REQUIRE(g.guest.PropsHere().size() == 1);
                CHECK(g.guest.PropsHere()[0].id == g.id);
            }
        }
    }
    SUBCASE("its owner's broke too: it is not made again") {
        GuestPot g(20.0f);
        g.guest.SetPropsStruck({}, {0x300});
        g.Stands(0);
        g.Goes();
        proto::ObjectRemove r;
        r.id = g.id;
        r.reason = proto::RemoveReason::dead;
        r.player_number = 1;
        g.guest.Receive(r);
        g.at += Sync::kPropRemakeUs;
        g.Goes();
        const auto creates = g.guest.Creates();
        CHECK(std::none_of(creates.begin(), creates.end(), [](const auto& c) { return !c.removed; }));
    }
    SUBCASE("our Link's own hit: broken for good") {
        GuestPot g(20.0f);
        const auto key = g.guest.Creates()[0].key;
        g.guest.SetPropsStruck({0x300}, {0x300});
        g.Stands();
        CHECK(damages(g) == 1);
        g.at += Sync::kPropRemakeUs;
        g.Goes();
        const auto creates = g.guest.Creates();  // (the same key: the director is done with it)
        CHECK(std::none_of(creates.begin(), creates.end(),
                           [key](const auto& c) { return c.key != key || c.remakes != 0; }));
    }
    SUBCASE("handed to him while it waits: made again as his") {
        GuestPot g(20.0f);
        g.guest.SetPropsStruck({}, {0x300});
        g.Stands(0);
        CHECK(g.Goes().empty());
        Own(g.guest, g.id, 2);
        CHECK(g.Goes().empty());  // (never said broken: it is whole for the others)
        g.at += Sync::kPropRemakeUs;
        g.Goes();
        CHECK(g.guest.Creates().size() == 1);
    }
    SUBCASE("it breaks each time: three more, then it is left") {
        GuestPot g(20.0f);
        for (int i = 0; i < Sync::kPropRemakes; ++i) {
            g.guest.SetPropsStruck({}, {0x300});
            g.Stands(0);
            g.Goes();
            g.at += Sync::kPropRemakeUs;
            g.Goes();
            REQUIRE(g.guest.Creates().size() == 1);
            g.guest.Bind({{g.guest.Creates()[0].key, 0x300}});
            g.guest.SetPropsStruck({});
            g.Stands();
        }
        const auto last = g.guest.Creates()[0].key;
        g.guest.SetPropsStruck({}, {0x300});
        g.Stands(0);
        g.Goes();
        g.at += Sync::kPropRemakeUs;
        g.Goes();
        const auto creates = g.guest.Creates();
        CHECK(std::none_of(creates.begin(), creates.end(), [last](const auto& c) { return c.key != last; }));
    }
}

TEST_CASE("fix-gohma-larvae-pot-word-0152: a pot its owner's word broke is not made again, and its remove names the breaker") {
    // His sample says life 0, our copy breaks by it and leaves our walk; his remove comes only after the remake's wait.
    for (const bool fell : {false, true}) {  // (true: it was falling here too)
        CAPTURE(fell);
        GuestPot g(20.0f);
        const auto key = g.guest.Creates()[0].key;
        proto::ObjectSample word;
        word.player_number = 1;
        word.id = g.id;
        word.state.life = proto::ObjectLife{0, 1};
        g.guest.Receive(word);
        g.Stands();
        if (fell) g.guest.SetPropsStruck({}, {0x300});
        g.Stands(0);
        g.Goes();
        g.at += Sync::kPropRemakeUs;
        g.Goes();
        const auto creates = g.guest.Creates();
        CHECK(std::none_of(creates.begin(), creates.end(),
                           [key](const auto& c) { return c.key != key || c.remakes != 0; }));
        g.guest.TakePropsGone();
        proto::ObjectRemove r;
        r.id = g.id;
        r.reason = proto::RemoveReason::dead;
        r.player_number = 1;
        r.breaker = 3;
        g.guest.Receive(r);
        g.Goes();
        const auto gone = g.guest.TakePropsGone();
        REQUIRE(gone.size() == 1);
        CHECK(gone[0].broken);
        CHECK(gone[0].by == 3);
    }
}

TEST_CASE("fix-gohma-larvae-pot-word-0152: its owner says life 0 and leaves: the pot is ours and said broken once") {
    for (const bool read_at_0 : {true, false}) {  // (false: it left our walk before its life was read at 0)
        for (const bool owner_first : {false, true}) {
            CAPTURE(read_at_0);
            CAPTURE(owner_first);
            GuestPot g(20.0f);
            proto::ObjectSample word;
            word.player_number = 1;
            word.id = g.id;
            word.state.life = proto::ObjectLife{0, 1};
            g.guest.Receive(word);
            g.Stands();
            if (read_at_0) g.Stands(0);
            std::vector<proto::ObjectRemove> said;
            if (owner_first) {
                Own(g.guest, g.id, 2, 1);
                said = g.Goes();
            } else {
                CHECK(g.Goes().empty());
                Own(g.guest, g.id, 2, 1);
                said = g.Goes();
            }
            for (const auto& r : g.Goes()) said.push_back(r);
            REQUIRE(said.size() == 1);
            CHECK(said[0].reason == proto::RemoveReason::dead);
            CHECK(said[0].breaker == 0);
            const auto gone = g.guest.TakePropsGone();
            REQUIRE(gone.size() == 1);
            CHECK(gone[0].broken);
            g.at += Sync::kPropRemakeUs;
            g.Goes();
            const auto creates = g.guest.Creates();
            CHECK(std::none_of(creates.begin(), creates.end(), [](const auto& c) { return !c.removed; }));
        }
    }
}

TEST_CASE("fix-gohma-larvae-pot-word-0152: life 0 and the remove come twice, before or after our copy goes: told once") {
    for (const bool before : {false, true}) {
        CAPTURE(before);
        GuestPot g(20.0f);
        proto::ObjectSample word;
        word.player_number = 1;
        word.id = g.id;
        word.state.life = proto::ObjectLife{0, 1};
        proto::ObjectRemove r;
        r.id = g.id;
        r.reason = proto::RemoveReason::dead;
        r.player_number = 1;
        r.breaker = 1;
        g.guest.Receive(word);
        g.guest.Receive(word);
        if (before) g.guest.Receive(r);
        g.Stands();
        g.Stands(0);
        CHECK(g.Goes().empty());
        g.guest.Receive(r);
        g.guest.Receive(word);  // (for a pot already gone)
        CHECK(g.Goes().empty());
        const auto gone = g.guest.TakePropsGone();
        CHECK(gone.size() == 1);
        for (const auto& p : gone) CHECK(p.by == 1);
        g.at += Sync::kPropRemakeUs;
        g.Goes();
        const auto creates = g.guest.Creates();
        CHECK(std::none_of(creates.begin(), creates.end(), [](const auto& c) { return !c.removed; }));
    }
}

TEST_CASE("fix-gohma-larvae-pot-word-0152: a pot whose owner still says life 1 is made again as before") {
    GuestPot g(20.0f);
    proto::ObjectSample word;
    word.player_number = 1;
    word.id = g.id;
    word.state.life = proto::ObjectLife{1, 1};
    g.guest.Receive(word);
    g.Stands();
    g.Stands(0);
    g.Goes();
    g.at += Sync::kPropRemakeUs;
    g.Goes();
    CHECK(g.guest.Creates().size() == 1);
}

TEST_CASE("fix-trial-pot-power-lost-0153: a pot that broke in the guest's game as it was handed to him is still told") {
    for (const bool struck : {false, true}) {
        CAPTURE(struck);
        GuestPot g(struck ? 50.0f : 1.0f);
        if (struck) g.guest.SetPropsStruck({0x300});
        CHECK(g.Goes().empty());   // (the host's to say)
        Own(g.guest, g.id, 2, 1);
        const auto said = g.Goes();
        REQUIRE(said.size() == 1);
        CHECK(said[0].epoch == 1);
        CHECK(said[0].reason == proto::RemoveReason::dead);
        CHECK(said[0].breaker == 2);
        CHECK(said[0].own_hit == struck);
        CHECK(g.guest.OwnerOf(g.id) == 0);
        Own(g.guest, g.id, 2, 2);
        CHECK(g.Goes().empty());   // once
    }
}

TEST_CASE("fix-trial-no-enemies-after-host-load-0153: our run enemies back after our load are run enemies again") {
    std::string kind = "Enemy_BabyDodongo";
    bool run = true, counted = true;
    SUBCASE("in a room arena") {}
    SUBCASE("no run on") { run = counted = false; }
    SUBCASE("no kind of the waves") {
        kind = "Enemy_Gohma_Larva";
        counted = false;
    }
    Sync host;  // player 1 made it, its arena loaded again, player 2 has it now
    host.SetRogueRun(run, 0);
    Tick(host, 0, {}, 1);
    proto::ObjectSpawn s;
    s.player_number = 2;
    s.id = {proto::ObjectKind::made, 1, 5};
    s.actor = kind;
    s.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
    host.Receive(s);
    Tick(host, 5 * kMs, {}, 1);
    CHECK(host.IsRogue(s.id) == counted);
    if (!counted) return;
    REQUIRE(host.Creates().size() == 1);
    host.Bind({{host.Creates()[0].key, 0x300}});
    const auto here = Enemy(0x300, 0, 1, 1.0f, kind);
    Tick(host, 10 * kMs, {here}, 1);
    CHECK(host.RogueCounts().own == 1);   // (the cap says full, not that nothing could be made)
    host.Receive(OwnerSample(s.id, 2, 15 * kMs, 1.0f, 0, "Die"));  // killed in player 2's game
    Tick(host, 20 * kMs, {here}, 1);
    const auto deaths = host.TakeRogueDeaths();
    REQUIRE(deaths.size() == 1);
    CHECK(deaths[0].id == s.id);
}

namespace {
// Our game's own pot or chest at 0x200, shared by player 1 (us) and handed to player 2.
proto::ObjectId HandedProp(Sync& host, CoopRogueProp::Kind kind, const Seen& seen) {
    host.SetRogueRun(true, 0);
    Tick(host, 0, {}, 1);
    host.ShareProp(0x200, seen.name, kind);
    const auto spawns = All<proto::ObjectSpawn>(Tick(host, 5 * kMs, {seen}, 1));
    REQUIRE(spawns.size() == 1);
    Own(host, spawns[0].id, 2, 1);
    Tick(host, 10 * kMs, {seen}, 1);
    CHECK(host.OwnerOf(spawns[0].id) == 2);
    return spawns[0].id;
}
bool Removed(const Sync& sync, std::uint64_t address) {
    const auto all = sync.Removes();
    return std::find(all.begin(), all.end(), address) != all.end();
}
}  // namespace

TEST_CASE("fix-trial-pot-host-keeps-broken-0152: our own pot broken in the guest's game breaks here and names its breaker") {
    const std::string pot(CoopRogueProp::kPot);
    const auto seen = Enemy(0x200, 0, 1, 0.0f, pot);
    Sync host;
    host.SetPlayer(proto::Vec3{50.0f, 0.0f, 0.0f});
    const auto id = HandedProp(host, CoopRogueProp::Kind::pot, seen);
    std::uint8_t breaker = 2;
    SUBCASE("the guest broke it") {}
    SUBCASE("a third player did") { breaker = 3; }
    SUBCASE("we did") { breaker = 1; }
    SUBCASE("nobody known") { breaker = 0; }
    SUBCASE("it is ours again as the late word comes") { Own(host, id, 1, 2); }
    host.Receive(proto::ObjectRemove{2, id, 2, proto::RemoveReason::dead, {}, breaker});
    const auto step = Tick(host, 15 * kMs, {seen}, 1);
    REQUIRE(step.writes.size() == 1);  // it breaks by its own life, as any pot
    CHECK(step.writes[0].address == 0x200);
    CHECK(step.writes[0].life == 0);
    CHECK(DiedByWord(host, 0x200));  // (its drop was rolled in the guest's game)
    CHECK(host.PropsHere().empty());
    CHECK(host.OwnerOf(id) == 0);
    auto gone = host.TakePropsGone();
    REQUIRE(gone.size() == 1);
    CHECK(gone[0].address == 0x200);
    CHECK(gone[0].by == breaker);
    CHECK(gone[0].broken);
    // Our game did not take the life: deleted after the grace. No second word about it as it leaves.
    CHECK_FALSE(Removed(host, 0x200));
    Tick(host, 15 * kMs + Sync::kDeadGraceUs, {seen}, 1);
    CHECK(Removed(host, 0x200));
    for (std::uint64_t i = 1; i <= 4; ++i) {
        const auto after = Tick(host, 20 * kMs + Sync::kDeadGraceUs + i * 5 * kMs, {}, 1);
        CHECK(All<proto::ObjectRemove>(after).empty());
        CHECK(All<proto::Damage>(after).empty());
    }
    CHECK(host.TakePropsGone().empty());
}

TEST_CASE("fix-trial-pot-power-lost-0153: the host hears whose own hit broke the pot it handed over") {
    const std::string pot(CoopRogueProp::kPot);
    const auto seen = Enemy(0x200, 0, 1, 0.0f, pot);
    for (const bool left : {false, true}) {   // (ours broke before the word came)
        for (const bool crossed : {false, true}) {   // (his DAMAGE came to us, his game's word names nobody)
            CAPTURE(left);
            CAPTURE(crossed);
            Sync host;
            host.SetPlayer(proto::Vec3{50.0f, 0.0f, 0.0f});
            const auto id = HandedProp(host, CoopRogueProp::Kind::pot, seen);
            if (crossed) {
                proto::Damage d;
                d.player_number = 2;
                d.id = id;
                d.amount = 1;
                d.cause = static_cast<std::uint8_t>(proto::DamageCause::prop_hit);
                host.Receive(d);
            }
            Tick(host, 15 * kMs, {seen}, 1);
            for (std::uint64_t i = 4; left && i <= 7; ++i) Tick(host, i * 5 * kMs, {}, 1);
            CHECK(host.TakePropsGone().empty());
            host.Receive(proto::ObjectRemove{2, id, 1, proto::RemoveReason::dead, {},
                                             crossed ? std::uint8_t{0} : std::uint8_t{2}, !crossed});
            Tick(host, 40 * kMs, left ? std::vector<Seen>{} : std::vector<Seen>{seen}, 1);
            const auto gone = host.TakePropsGone();
            REQUIRE(gone.size() == 1);
            CHECK(gone[0].by == 2);
            CHECK(gone[0].struck == 2);
            CHECK(gone[0].broken);
        }
    }
}

TEST_CASE("fix-trial-pot-host-keeps-broken-0152: our own prop gone in the guest's game with no break goes here at once") {
    Sync host;
    SUBCASE("a pot") {
        const auto seen = Enemy(0x200, 0, 1, 0.0f, std::string(CoopRogueProp::kPot));
        const auto id = HandedProp(host, CoopRogueProp::Kind::pot, seen);
        host.Receive(proto::ObjectRemove{2, id, 1, proto::RemoveReason::gone, {}});
        CHECK(Tick(host, 15 * kMs, {seen}, 1).writes.empty());
        CHECK(Removed(host, 0x200));
        const auto gone = host.TakePropsGone();
        REQUIRE(gone.size() == 1);
        CHECK_FALSE(gone[0].broken);
    }
    SUBCASE("a chest, not while our Link opens it") {
        auto seen = Enemy(0x200, 0, 1, 0.0f, std::string(CoopRogueProp::kChestBig));
        seen.life.reset();
        const auto id = HandedProp(host, CoopRogueProp::Kind::chest, seen);
        host.SetPlayer(proto::Vec3{1.0f, 0.0f, 0.0f});
        host.SetEvent(true, 11 * kMs);
        host.Receive(proto::ObjectRemove{2, id, 1, proto::RemoveReason::gone, {}});
        Tick(host, 15 * kMs, {seen}, 1);
        CHECK_FALSE(Removed(host, 0x200));
        host.SetEvent(false, 20 * kMs);
        Tick(host, 25 * kMs, {seen}, 1);
        CHECK(Removed(host, 0x200));
    }
}

TEST_CASE("fix-trial-pot-host-keeps-broken-0152: a pot that broke here first still gets its owner's word on who did it") {
    const std::string pot(CoopRogueProp::kPot);
    Sync host;
    host.SetPlayer(proto::Vec3{1.0f, 0.0f, 0.0f});
    const auto id = HandedProp(host, CoopRogueProp::Kind::pot, Enemy(0x200, 0, 1, 0.0f, pot));
    for (std::uint64_t i = 3; i <= 6; ++i) Tick(host, i * 5 * kMs, {}, 1);
    CHECK(host.TakePropsGone().empty());  // (not ours to say)
    host.Receive(proto::ObjectRemove{2, id, 1, proto::RemoveReason::dead, {}, 1});
    Tick(host, 40 * kMs, {}, 1);
    const auto gone = host.TakePropsGone();
    REQUIRE(gone.size() == 1);
    CHECK(gone[0].address == 0x200);
    CHECK(gone[0].by == 1);
    CHECK(gone[0].broken);
}

TEST_CASE("build-trial-counts-0144 6b: a rogue id counts only while its object lives here, whatever removed it") {
    const std::string kind = "Enemy_Moblin";
    Sync guest;
    guest.SetRogueRun(true, 3);   // (the field arena: each game makes its share)
    const std::uint64_t none = 0;
    Tick(guest, 0, {}, 2);
    guest.ShareMade(0x100, kind);
    guest.ShareMade(0x200, kind);
    guest.ShareMade(0x300, kind);
    const auto spawns = All<proto::ObjectSpawn>(Tick(guest, 5 * kMs, {Enemy(0x100, none, 3, 0.0f, kind),
                                                                     Enemy(0x200, none, 3, 9.0f, kind),
                                                                     Enemy(0x300, none, 3, 18.0f, kind)}, 2));
    REQUIRE(spawns.size() == 3);
    CHECK(guest.RogueCounts().own == 3);
    CHECK(guest.RogueCounts().total == 3);
    // 0x100 dies in our walk (OBJECT_REMOVE dead), 0x200 is deleted by the game itself (the left path: no remove yet),
    // 0x300 is handed over to player 1.
    Tick(guest, 10 * kMs, {Enemy(0x100, none, 0, 0.0f, kind), Enemy(0x200, none, 3, 9.0f, kind),
                           Enemy(0x300, none, 3, 18.0f, kind)}, 2);
    guest.GameDeleted(0x200, 15 * kMs, false);
    Own(guest, spawns[2].id, 1);
    Tick(guest, 20 * kMs, {Enemy(0x300, none, 3, 18.0f, kind)}, 2);
    Tick(guest, 30 * kMs, {Enemy(0x300, none, 3, 18.0f, kind)}, 2);
    // 0x200 no longer counts (was: the game's own delete never ended its id, 'own 12/8'); 0x300 still does: we made it
    // and it lives here, handed over or not (review-0144-kw: the own cap counts what a maker made).
    CHECK(guest.RogueCounts().own == 1);
    CHECK(guest.RogueCounts().total == 1);   // 0x300, player 1's now, still lives here
    CHECK(guest.RogueOwnIdsText() == CoopDigest::IdText(spawns[2].id));
    // The host heard the three spawns and made none of them here (a twin refused, the spawn guard, far): no object,
    // no count (it counted all three for ever before).
    Sync host;
    host.SetRogueRun(true, 3);
    Tick(host, 0, {}, 1);
    for (const auto& s : spawns) {
        auto heard = s;
        heard.player_number = 2;
        host.Receive(heard);
    }
    Tick(host, 10 * kMs, {}, 1);
    CHECK(host.RogueCounts().total == 0);
    CHECK(host.RogueCounts().own == 0);
    // A remote remove of each (dead and gone) leaves it at 0 too.
    for (std::size_t i = 0; i < spawns.size(); ++i) {
        proto::ObjectRemove r;
        r.id = spawns[i].id;
        r.reason = i == 0 ? proto::RemoveReason::dead : proto::RemoveReason::gone;
        r.player_number = 2;
        host.Receive(r);
    }
    Tick(host, 20 * kMs, {}, 1);
    CHECK(host.RogueCounts().total == 0);
}

TEST_CASE("build-trial-counts-0144: no run on: no rogue id, the counts 0, the same spawns as before") {
    Sync sync;
    Tick(sync, 0, {Enemy(0x100, 0x11, 3, 0.0f, "Enemy_Wolfos"), Enemy(0x200, 0, 3, 5.0f, "Enemy_Stalchild")});
    const auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 3, 0.0f, "Enemy_Wolfos"),
                                            Enemy(0x200, 0, 3, 5.0f, "Enemy_Stalchild")});
    CHECK(sync.RogueCounts().total == 0);
    CHECK(sync.RogueCounts().own == 0);
    CHECK(sync.RogueOwnIdsText().empty());
    CHECK_FALSE(sync.IsRogueAt(0x100));
    CHECK_FALSE(sync.IsRogueAt(0x200));
}

TEST_CASE("build-trial-counts-0144 6c: the own count's ids, for the cap line") {
    const std::string kind = "Enemy_Moblin";
    Sync guest;
    guest.SetRogueRun(true, 3);
    Tick(guest, 0, {}, 2);
    guest.ShareMade(0x100, kind);
    const auto spawns = All<proto::ObjectSpawn>(Tick(guest, 5 * kMs, {Enemy(0x100, 0, 3, 0.0f, kind)}, 2));
    REQUIRE(spawns.size() == 1);
    CHECK(guest.RogueOwnIdsText() == CoopDigest::IdText(spawns[0].id));
}

TEST_CASE("kill credit 2b: a kept-dead boss killed by P: one credit per player in the scene, P once, us by ourselves") {
    const std::string boss = "Enemy_MiddleBoss_IronKnuckle_Nabooru";
    Sync sync;
    sync.credit_kills = true;
    std::vector<std::string> self_credits;
    sync.credit_self = [&](const std::string& enemy) { self_credits.push_back(enemy); };
    Tick(sync, 0, {Enemy(0x100, 0x11, 3, 0.0f, boss)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    sync.Receive(Where(2, kScene, 5 * kMs));
    sync.Receive(Where(3, kScene, 5 * kMs));
    sync.Receive(Where(4, "Spot_Other", 5 * kMs));  // another scene: not in the area
    sync.Receive(Hit(id, 2, 5));
    auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 3, 0.0f, boss)});
    auto credit = All<proto::KillCredit>(step);
    REQUIRE(credit.size() == 1);
    CHECK(credit[0].killer == 2);  // the killer, by the last hit
    Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 0, 0.0f, boss)});
    credit = All<proto::KillCredit>(Tick(sync, 30 * kMs, {}));  // its actor went (two walks miss it): the death point
    REQUIRE(credit.empty());
    credit = All<proto::KillCredit>(Tick(sync, 40 * kMs, {}));
    REQUIRE(credit.size() == 1);
    CHECK(credit[0].killer == 3);  // every other player in the scene, the killer never twice, 4 not
    CHECK(credit[0].enemy == boss);
    CHECK(self_credits == std::vector<std::string>{boss});  // our own count was refused (rule 4): credited by us
}

TEST_CASE("kill credit 2b: a kept-dead boss we killed: everyone in the scene, not us again, untouched: nobody") {
    const std::string boss = "Enemy_MiddleBoss_IronKnuckle_Nabooru";
    for (const bool hit : {true, false}) {
        CAPTURE(hit);
        Sync sync;
        sync.credit_kills = true;
        std::vector<std::string> self_credits;
        sync.credit_self = [&](const std::string& enemy) { self_credits.push_back(enemy); };
        Tick(sync, 0, {Enemy(0x100, 0x11, 3, 0.0f, boss)});
        Own(sync, *sync.IdOf(0x100), 1);
        sync.Receive(Where(2, kScene, 5 * kMs));
        sync.Receive(Where(3, kScene, 5 * kMs));
        Seen dying = Enemy(0x100, 0x11, 0, 0.0f, boss);
        if (hit) dying.hit_ours = true;
        Tick(sync, 10 * kMs, {dying});
        Tick(sync, 15 * kMs, {});
        const auto credit = All<proto::KillCredit>(Tick(sync, 20 * kMs, {}));
        if (hit) {
            REQUIRE(credit.size() == 2);
            CHECK(credit[0].killer == 2);
            CHECK(credit[1].killer == 3);
        } else {
            CHECK(credit.empty());  // no player's hit: nobody
        }
        CHECK(self_credits.empty());  // our game counted its own (rule 6), or nobody did
    }
}

TEST_CASE("kill credit 2b: an endless or coming-back kind killed by P is the last hitter's alone") {
    for (const std::string name : {"Enemy_Stalchild_Big", "Enemy_MiddleBoss_Lizalfos"}) {
        CAPTURE(name);
        Sync sync;
        sync.credit_kills = true;
        int self_credits = 0;
        sync.credit_self = [&](const std::string&) { ++self_credits; };
        Tick(sync, 0, {Enemy(0x100, 0x11, 3, 0.0f, name)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 1);
        sync.Receive(Where(2, kScene, 5 * kMs));
        sync.Receive(Where(3, kScene, 5 * kMs));
        sync.Receive(Hit(id, 2, 5));
        CHECK(All<proto::KillCredit>(Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 3, 0.0f, name)})).size() == 1);
        Tick(sync, 20 * kMs, {Enemy(0x100, 0x11, 0, 0.0f, name)});
        CHECK(All<proto::KillCredit>(Tick(sync, 30 * kMs, {})).empty());
        CHECK(All<proto::KillCredit>(Tick(sync, 40 * kMs, {})).empty());
        CHECK(self_credits == 0);
    }
}

TEST_CASE("objects: fix-discord-u16-b1-3: only a part that died here names its boss, for kPartDyingUs at most") {
    // Review note 1: parts at life 0 as a step of the fight (Meg's dummies, Gohma's eggs from their start; a part
    // left at 0 for long) held the boss's copy up to 5 s.
    const std::string kMeg = "Enemy_MiddleBoss_Poe_Meg";
    const std::string kDummy = "Enemy_MiddleBoss_Poe_Meg_Dummy";
    const std::string kBoss = "Enemy_DungeonBoss_Barinade";
    const std::string kJelly = "Enemy_DungeonBoss_Barinade_Jellyfish";
    Sync copy;
    // At 0 from its first read here: never a death of ours.
    Tick(copy, 0, {Enemy(0x100, 0x11, 20, 0.0f, kMeg), Enemy(0x200, 0x12, 0, 1.0f, kDummy)});
    CHECK(copy.BossesWithPartsDying().empty());
    Tick(copy, 100 * kMs, {Enemy(0x100, 0x11, 20, 0.0f, kMeg), Enemy(0x200, 0x12, 0, 1.0f, kDummy)});
    CHECK(copy.BossesWithPartsDying().empty());
    // Alive, then 0 here: named, until kPartDyingUs after its first 0.
    Sync b;
    const auto walk = [&](std::int32_t jelly_life) {
        return std::vector<Seen>{Enemy(0x300, 0x21, 20, 0.0f, kBoss), Enemy(0x400, 0x22, jelly_life, 1.0f, kJelly)};
    };
    Tick(b, 0, walk(1));
    Tick(b, 100 * kMs, walk(0));
    CHECK(b.BossesWithPartsDying() == std::vector<std::uint64_t>{0x300});
    Tick(b, 100 * kMs + kPartDyingUs - kMs, walk(0));
    CHECK(b.BossesWithPartsDying() == std::vector<std::uint64_t>{0x300});
    Tick(b, 100 * kMs + kPartDyingUs, walk(0));
    CHECK(b.BossesWithPartsDying().empty());
    // Alive again, then 0 again: a new death, named again.
    Tick(b, 4000 * kMs, walk(1));
    Tick(b, 4100 * kMs, walk(0));
    CHECK(b.BossesWithPartsDying() == std::vector<std::uint64_t>{0x300});
}

// fix-skulltula-ceiling-turn: a ceiling Skulltula's turn, owner and copy.
namespace {

// Upside down on a ceiling (turned 180 degrees about x), then turned `deg` about the world's up: rows of 3.
CoopObjects::Mat3 CeilingTurned(float deg) {
    const float a = deg / 57.29578f;
    const float c = std::cos(a), s = std::sin(a);
    return {c, 0.0f, -s, 0.0f, -1.0f, 0.0f, -s, 0.0f, -c};
}

Seen Skulltula(std::uint64_t address, float deg, std::string name = "Enemy_Skulltula_Gold") {
    Seen s = Enemy(address, 0x51, 2, 0.0f, std::move(name));
    s.position = {0.0f, 10.0f, 0.0f};
    s.rotation = CeilingTurned(deg);
    s.animation = proto::Animation{"CeilingWait", 0.0f, 1.0f};
    return s;
}

std::vector<std::string> TurnLines(Sync& sync) {
    std::vector<std::string> out;
    for (const auto& n : sync.TakeNotes()) {
        if (n.find("enemy: skulltula turn") != std::string::npos) out.push_back(n);
    }
    return out;
}

}  // namespace

TEST_CASE("objects: a ceiling Skulltula copy's 3x3 follows its owner's through CeilingWait and its turn") {
    for (const char* name : {"Enemy_Skulltula_Gold", "Enemy_Skulltula"}) {
        for (const char* wait : {"CeilingWait", "CeilingWait_ModelOnlyLOD"}) {
            CAPTURE(name);
            CAPTURE(wait);
            Sync sync;
            Tick(sync, 0, {Skulltula(0x100, 0.0f, name)});
            const proto::ObjectId id = *sync.IdOf(0x100);
            Own(sync, id, 2);
            const auto sample = [&](std::uint64_t t, float deg, const char* anim) {
                proto::ObjectSample s;
                s.player_number = 2;
                s.id = id;
                s.state.time = {t, 0};
                s.state.position = proto::Vec3{0.0f, 10.0f, 0.0f};
                s.state.rotation = CoopObjects::QuatOf(CeilingTurned(deg));
                s.state.animation = proto::Animation{anim, 0.0f, 1.0f};
                sync.Receive(s);
            };
            sample(1000 * kMs, 0.0f, wait);
            sample(1050 * kMs, 45.0f, "Move_L");  // the turn command: halfway
            sample(1100 * kMs, 90.0f, wait);      // turned, waiting again
            Tick(sync, 1100 * kMs, {Skulltula(0x100, 0.0f, name)});
            std::vector<CoopObjects::PoseWrite> poses;
            sync.Poses(1150 * kMs, poses);  // shows 1050: the turn's middle
            REQUIRE(poses.size() == 1);
            REQUIRE(poses[0].rotation);
            CHECK(CoopObjects::YawDegrees(*poses[0].rotation) ==
                  doctest::Approx(CoopObjects::YawDegrees(CeilingTurned(45.0f))).epsilon(0.01));
            CHECK((*poses[0].rotation)[4] == doctest::Approx(-1.0f).epsilon(0.01));  // still upside down
            poses.clear();
            sync.Poses(1300 * kMs, poses);  // shows 1200: past the last, held turned
            REQUIRE(poses.size() == 1);
            REQUIRE(poses[0].rotation);
            CHECK(CoopObjects::YawDegrees(*poses[0].rotation) ==
                  doctest::Approx(CoopObjects::YawDegrees(CeilingTurned(90.0f))).epsilon(0.01));
            // And a still owner's one sample a second keeps it there (no stale drop under kPoseStaleUs).
            sample(2100 * kMs, 90.0f, wait);
            poses.clear();
            sync.Poses(3000 * kMs, poses);
            REQUIRE(poses.size() == 1);
            CHECK(CoopObjects::YawDegrees(*poses[0].rotation) ==
                  doctest::Approx(CoopObjects::YawDegrees(CeilingTurned(90.0f))).epsilon(0.01));
        }
    }
}

TEST_CASE("objects: the owner's ceiling Skulltula sends its turn at once, and a hand-over keeps the turn") {
    Sync sync;
    Tick(sync, 0, {Skulltula(0x100, 0.0f)});
    const proto::ObjectId id = *sync.IdOf(0x100);
    Own(sync, id, 1);
    auto step = Tick(sync, 100 * kMs, {Skulltula(0x100, 0.0f)});
    REQUIRE(All<proto::ObjectSample>(step).size() == 1);
    // Still: nothing until a second has gone.
    CHECK(All<proto::ObjectSample>(Tick(sync, 200 * kMs, {Skulltula(0x100, 0.0f)})).empty());
    // Turned 10 degrees: at the next sample time, with its 3x3.
    step = Tick(sync, 300 * kMs, {Skulltula(0x100, 10.0f)});
    auto samples = All<proto::ObjectSample>(step);
    REQUIRE(samples.size() == 1);
    REQUIRE(samples[0].state.rotation);
    CHECK(CoopObjects::YawDegrees(CoopObjects::MatOf(*samples[0].state.rotation)) ==
          doctest::Approx(CoopObjects::YawDegrees(CeilingTurned(10.0f))).epsilon(0.01));

    // Handed to player 2 while turned: player 2's samples turn it on; handed back to us, our game's 3x3 (where the
    // copy was written last) is what we send: the turn is kept across both hand-overs.
    Own(sync, id, 2, 1);
    proto::ObjectSample s;
    s.player_number = 2;
    s.id = id;
    s.epoch = 1;
    s.state.time = {400 * kMs, 0};
    s.state.position = proto::Vec3{0.0f, 10.0f, 0.0f};
    s.state.rotation = CoopObjects::QuatOf(CeilingTurned(10.0f));
    s.state.animation = proto::Animation{"CeilingWait", 0.0f, 1.0f};
    sync.Receive(s);
    Tick(sync, 450 * kMs, {Skulltula(0x100, 10.0f)});
    std::vector<CoopObjects::PoseWrite> poses;
    sync.Poses(600 * kMs, poses);
    REQUIRE(poses.size() == 1);
    REQUIRE(poses[0].rotation);
    CHECK(CoopObjects::YawDegrees(*poses[0].rotation) ==
          doctest::Approx(CoopObjects::YawDegrees(CeilingTurned(10.0f))).epsilon(0.01));
    Own(sync, id, 1, 2);
    step = Tick(sync, 700 * kMs, {Skulltula(0x100, 10.0f)});
    poses.clear();
    sync.Poses(710 * kMs, poses);
    CHECK(poses.empty());  // ours: nothing written over our game's turn
    samples = All<proto::ObjectSample>(step);
    REQUIRE(samples.size() == 1);
    CHECK(samples[0].epoch == 2);
    REQUIRE(samples[0].state.rotation);
    CHECK(CoopObjects::YawDegrees(CoopObjects::MatOf(*samples[0].state.rotation)) ==
          doctest::Approx(CoopObjects::YawDegrees(CeilingTurned(10.0f))).epsilon(0.01));
}

TEST_CASE("objects: Gold Skulltulas Not shared send nothing, turned or not, a plain Skulltula still does") {
    CoopGoldMode::ResetForTest();
    CoopGoldMode::SetChoice(CoopGoldMode::Mode::own);
    CoopGoldMode::OnConnection();
    CoopGoldMode::OnHosting();
    REQUIRE(CoopGoldMode::NotShared());
    {  // a plain Skulltula beside it is still shared
        Sync plain;
        Tick(plain, 0, {Skulltula(0x100, 0.0f), Skulltula(0x200, 0.0f, "Enemy_Skulltula")});
        CHECK_FALSE(plain.IdOf(0x100));
        CHECK(plain.IdOf(0x200));
    }
    // The Gold one alone (a plain one leaving the list would send its own leave), turning: nothing at all.
    Sync sync;
    auto step = Tick(sync, 0, {Skulltula(0x100, 0.0f)});
    CHECK_FALSE(sync.IdOf(0x100));
    {  // its first walk sends only what a walk with no actors at all sends
        Sync none;
        CHECK(step.send.size() == Tick(none, 0, {}).send.size());
    }
    std::size_t gold = 0;
    for (std::uint64_t t = 100; t <= 1500; t += 100) {
        step = Tick(sync, t * kMs, {Skulltula(0x100, static_cast<float>(t) / 10.0f)});
        gold += step.send.size();
    }
    CHECK(gold == 0);
    CHECK(TurnLines(sync).empty());
    CoopGoldMode::ResetForTest();
}

TEST_CASE("objects: the Skulltula turn probe line, on each turn start, owner and copy, never solo") {
    CHECK(CoopObjects::IsSkulltula("Enemy_Skulltula_Gold"));
    CHECK(CoopObjects::IsSkulltula("Enemy_Skulltula"));
    CHECK(CoopObjects::IsSkulltula("Enemy_Skullwalltula"));
    CHECK_FALSE(CoopObjects::IsSkulltula("Enemy_Stalchild"));
    CHECK_FALSE(CoopObjects::IsSkulltula("Npc_Skulltula"));

    // Solo (no owner known): no line.
    {
        Sync sync;
        Tick(sync, 0, {Skulltula(0x100, 0.0f)});
        Tick(sync, 100 * kMs, {Skulltula(0x100, 40.0f)});
        CHECK(TurnLines(sync).empty());
    }
    // The owner's.
    {
        Sync sync;
        Tick(sync, 0, {Skulltula(0x100, 0.0f), Enemy(0x300, 0x77, 2)});
        Own(sync, *sync.IdOf(0x100), 1);
        Own(sync, *sync.IdOf(0x300), 1);
        Tick(sync, 50 * kMs, {Skulltula(0x100, 0.0f), Enemy(0x300, 0x77, 2)});
        CHECK(TurnLines(sync).empty());  // first sight: its rest
        Tick(sync, 100 * kMs, {Skulltula(0x100, 0.5f)});
        CHECK(TurnLines(sync).empty());  // under 1 degree
        Tick(sync, 150 * kMs, {Skulltula(0x100, 30.0f)});
        auto lines = TurnLines(sync);
        REQUIRE(lines.size() == 1);
        char want[64];
        std::snprintf(want, sizeof want, "enemy: skulltula turn owner=1 yaw=%.1f side=owner",
                      CoopObjects::YawDegrees(CeilingTurned(30.0f)));
        CHECK(lines[0] == want);
        Tick(sync, 200 * kMs, {Skulltula(0x100, 50.0f)});  // the same turn going on
        Tick(sync, 300 * kMs, {Skulltula(0x100, 50.0f)});
        CHECK(TurnLines(sync).empty());
        Tick(sync, 900 * kMs, {Skulltula(0x100, 80.0f)});  // a new turn, 700 ms after the last move
        CHECK(TurnLines(sync).size() == 1);
    }
    // A copy's (its 3x3 as read back here after our writes), owner player 3.
    {
        Sync sync;
        Tick(sync, 0, {Skulltula(0x100, 0.0f, "Enemy_Skullwalltula")});
        Own(sync, *sync.IdOf(0x100), 3);
        Tick(sync, 50 * kMs, {Skulltula(0x100, 0.0f, "Enemy_Skullwalltula")});
        Tick(sync, 100 * kMs, {Skulltula(0x100, -20.0f, "Enemy_Skullwalltula")});
        const auto lines = TurnLines(sync);
        REQUIRE(lines.size() == 1);
        CHECK(lines[0].find("owner=3 ") != std::string::npos);
        CHECK(lines[0].ends_with(" side=copy"));
    }
}

TEST_CASE("objects: S4: the orders root of a boss part is found for an own_owner part too (OrdersRoot)") {
    using coop::protocol::Vec3;
    using CoopObjects::OrdersPartIndex;
    using CoopObjects::OrdersRoot;
    const std::vector<std::string_view> names{"Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Morpha_Tentacle"};
    const std::vector<Vec3> places{Vec3{0, 0, 0}, Vec3{5, 0, 0}};
    CHECK_FALSE(CoopObjects::BossPartRoot("Enemy_DungeonBoss_Morpha_Tentacle", places[1], names, places));
    CHECK(OrdersRoot("Enemy_DungeonBoss_Morpha_Tentacle", places[1], names, places) == 0u);
    CHECK_FALSE(OrdersRoot("Enemy_DungeonBoss_Morpha", places[0], names, places));  // a root follows none
    CHECK_FALSE(OrdersRoot("Enemy_Octorok", places[0], names, places));               // no boss part
    // The sisters are own_owner parts too since bpt-4 (issue #150): the manager is their orders root, no owner root.
    const std::vector<std::string_view> witches{"Enemy_KotakeKoumeBattleManager", "Enemy_DungeonBoss_Kotake",
                                                "Enemy_DungeonBoss_Koume"};
    const std::vector<Vec3> at{Vec3{0, 0, 0}, Vec3{5, 0, 0}, Vec3{-5, 0, 0}};
    CHECK(OrdersRoot("Enemy_DungeonBoss_Kotake", at[1], witches, at) == 0u);
    CHECK_FALSE(CoopObjects::BossPartRoot("Enemy_DungeonBoss_Kotake", at[1], witches, at));
    // A plain part (Morpha's Attention): the same root as BossPartRoot.
    const std::vector<std::string_view> morpha{"Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Morpha_Attention"};
    CHECK(OrdersRoot("Enemy_DungeonBoss_Morpha_Attention", places[1], morpha, places) == 0u);
    CHECK(OrdersRoot("Enemy_DungeonBoss_Morpha_Attention", places[1], morpha, places) ==
          CoopObjects::BossPartRoot("Enemy_DungeonBoss_Morpha_Attention", places[1], morpha, places));
    // The part index: fixed per root, each name once, different for the two sisters.
    const auto kotake = OrdersPartIndex("Enemy_KotakeKoumeBattleManager", "Enemy_DungeonBoss_Kotake");
    const auto koume = OrdersPartIndex("Enemy_KotakeKoumeBattleManager", "Enemy_DungeonBoss_Koume");
    REQUIRE(kotake);
    REQUIRE(koume);
    CHECK(*kotake != *koume);
    CHECK(OrdersPartIndex("Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Morpha_Tentacle"));
    CHECK_FALSE(OrdersPartIndex("Enemy_DungeonBoss_Morpha", "Enemy_DungeonBoss_Kotake"));
    // The send key changes with a part's newer order.
    using coop::protocol::BossOrders;
    using coop::protocol::BossPartOrders;
    const BossPartOrders one{{{0, BossOrders{1, {}}}}};
    const BossPartOrders two{{{0, BossOrders{2, {}}}}};
    const BossPartOrders other{{{1, BossOrders{1, {}}}}};
    CHECK(CoopObjects::PartOrdersKey(one) != CoopObjects::PartOrdersKey(two));
    CHECK(CoopObjects::PartOrdersKey(one) != CoopObjects::PartOrdersKey(other));
}


// design-150-darklink-mirror-0141: Dark Link takes no boss turns and his copy's stun is said to nobody (mirror on).
TEST_CASE("objects: design-150: the mirror boss lists no takes_turns, other bosses do, the switch off = before") {
    for (const bool mirror : {true, false}) {
        CAPTURE(mirror);
        Sync sync;
        sync.SetTakesTurns(true);
        sync.SetMirrorBoss(mirror);
        auto present = All<proto::ObjectPresent>(Tick(sync, 0,
            {Enemy(0x100, 0x11, 20, 1.0f, "Enemy_MiddleBoss_DarkLink"),
             Enemy(0x200, 0x22, 20, 5.0f, "Enemy_MiddleBoss_Lizalfos")}));
        REQUIRE(present.size() == 1);
        REQUIRE(present[0].objects.size() == 2);
        for (const auto& e : present[0].objects) {
            const bool dark_link = e.id.value == 0x11;
            CHECK(((e.flags & proto::object_presence::takes_turns) != 0) == (!dark_link || !mirror));
        }
    }
}

TEST_CASE("objects: design-150: a mirror boss copy stunned here sends no DAMAGE 0 (the switch off: as before)") {
    for (const bool mirror : {true, false}) {
        CAPTURE(mirror);
        const std::string name = "Enemy_MiddleBoss_DarkLink";
        Sync owner;
        Seen e = Enemy(0x100, 0x11, 12, 0.0f, name);
        e.animation = proto::Animation{"Walk", 10.0f, 1.0f};
        Tick(owner, 0, {e});
        const proto::ObjectId id = *owner.IdOf(0x100);
        Own(owner, id, 1, 4);
        auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
        REQUIRE(samples.size() == 1);

        Sync copy;
        copy.SetMirrorBoss(mirror);
        Seen c = Enemy(0x200, 0x11, 12, 0.0f, name);
        c.animation = proto::Animation{"Walk", 10.0f, 1.0f};
        Tick(copy, 0, {c}, 2);
        Own(copy, id, 1, 4);
        proto::ObjectSample s = samples[0];
        s.player_number = 1;
        s.state.time = {1000 * kMs, 1};
        copy.Receive(s);
        CHECK(All<proto::Damage>(Tick(copy, 1010 * kMs, {c}, 2)).empty());
        c.animation = proto::Animation{"Stun_St_Attack_Chance", 0.0f, 1.0f};
        copy.TakeNotes();
        auto damage = All<proto::Damage>(Tick(copy, 1100 * kMs, {c}, 2));
        CHECK(damage.size() == (mirror ? 0u : 1u));
        if (mirror) {
            const std::vector<std::string> notes = copy.TakeNotes();
            CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) {
                return n.starts_with("dark link mirror: a stun of ours stays in our game (no DAMAGE 0)");
            }));
        }
    }
}

// design-copy-most-life-0142 P0 (count only): a boss copy whose most differs from its owner's sample most for 2 s is
// said once ("copy most N, its owner's M"), its end ("level again") too, and the 30 s count line sums the window.
namespace {
struct MostCopy {
    Sync sync;
    proto::ObjectId id;
    proto::ObjectSample s;
    std::string name;
    explicit MostCopy(std::string n = "Enemy_DungeonBoss_Ganondorf") : name(std::move(n)) {
        sync.SetHurt(true);
        sync.SetLifeEvents(true);
        RTick(sync, 0, {Enemy(0x100, 0x11, 2, 0.0f, name)});  // its own most: 2 (Enemy)
        id = *sync.IdOf(0x100);
        Own(sync, id, 2, 1);
        s.player_number = 2;
        s.id = id;
        s.epoch = 1;
    }
    // (own_max: the copy's most as its game shows it at the walk after the sample; P1's read-back)
    void Sample(std::uint64_t ms, std::int32_t max, std::int32_t own_max = 2) {
        s.state.life = proto::ObjectLife{2, max};
        sync.Receive(s);
        Seen e = Enemy(0x100, 0x11, 2, 0.0f, name);
        e.life = proto::ObjectLife{2, own_max};
        RTick(sync, ms * kMs, {e});
    }
    std::size_t Notes(std::string_view part) {
        std::size_t n = 0;
        for (const std::string& note : sync.TakeNotes()) n += note.find(part) != std::string::npos ? 1 : 0;
        return n;
    }
};
} // namespace

TEST_CASE("objects: copy most: a boss copy's most differing from its owner's for 2 s is said once, then level again") {
    MostCopy c;
    c.Sample(10, 40);
    c.Sample(1000, 40);
    CHECK(c.Notes("copy most 2, its owner's 40") == 0);  // (held 2 s first: one late sample is harmless)
    CHECK(c.sync.MostDiffers() == 0);
    c.Sample(2100, 40);
    CHECK(c.Notes("copy most 2, its owner's 40: Enemy_DungeonBoss_Ganondorf") == 1);
    c.Sample(2500, 40);
    c.Sample(4000, 40);
    CHECK(c.Notes("copy most 2, its owner's 40") == 0);  // once per difference
    CHECK(c.sync.MostDiffers() == 1);
    c.Sample(4200, 2);
    CHECK(c.Notes("copy most level again (2)") == 1);
    CHECK(c.sync.MostLevelAgain() == 1);
    // A second difference is a new one.
    c.Sample(5000, 30);
    c.Sample(7100, 30);
    CHECK(c.Notes("copy most 2, its owner's 30") == 1);
    CHECK(c.sync.MostDiffers() == 2);
}

// design-copy-most-life-0142 P1: a higher owner's most is written into the copy once, read back, kept or tried again.
TEST_CASE("objects: copy most P1: a higher owner's most held 2 s is written once, kept, the raise levels its life") {
    MostCopy c;
    c.Sample(10, 40);
    c.Sample(1000, 40);
    CHECK(c.sync.TakeMostWrites().empty());  // (held 2 s first)
    c.Sample(2100, 40);
    const auto w = c.sync.TakeMostWrites();
    REQUIRE(w.size() == 1);
    CHECK(w[0].address == 0x100);
    CHECK(w[0].most == 40);
    CHECK(c.Notes("copy most 2 -> 40 (its owner's): written: Enemy_DungeonBoss_Ganondorf") == 1);
    c.Sample(2200, 40, 40);  // (on its way: its game takes it before this walk)
    CHECK(c.sync.TakeMostWrites().empty());
    c.Sample(2300, 40, 40);
    CHECK(c.sync.MostKept() == 1);
    const auto notes = c.sync.TakeNotes();
    std::size_t kept = 0;
    for (const auto& n : notes) kept += n.find("copy most 40 kept (its owner's)") != std::string::npos ? 1 : 0;
    CHECK(kept == 1);
    CHECK(c.sync.TakeMostWrites().empty());  // never written again once level
    CHECK(c.sync.MostWritten() == 1);
}

TEST_CASE("objects: copy most P1: a most the game puts back is tried 3 times, then left, a lower one is logged only") {
    MostCopy c;
    c.Sample(10, 40);
    std::size_t writes = 0;
    for (std::uint64_t ms = 2100; ms <= 9000; ms += 1100) {
        c.Sample(ms, 40);  // (its game shows 2 again every walk)
        writes += c.sync.TakeMostWrites().size();
    }
    CHECK(writes == 3);
    CHECK(c.sync.MostPutBack() == 3);
    CHECK(c.Notes("left as the game keeps it") == 1);
    MostCopy low;
    low.Sample(10, 1);
    low.Sample(2100, 1);
    CHECK(low.sync.TakeMostWrites().empty());
    CHECK(low.Notes("copy most above its owner's: left (lowering not proven)") == 1);
    MostCopy off;
    off.sync.SetMostFollow(false);
    off.Sample(10, 40);
    off.Sample(2100, 40);
    CHECK(off.sync.TakeMostWrites().empty());
    CHECK(off.sync.MostDiffers() == 1);  // (P0's count goes on)
}

TEST_CASE("objects: copy most: a difference shorter than 2 s is not counted") {
    MostCopy c;
    c.Sample(10, 40);
    c.Sample(1500, 2);
    c.Sample(3000, 40);
    c.Sample(4000, 2);
    CHECK(c.sync.MostDiffers() == 0);
    CHECK(c.sync.MostLevelAgain() == 0);
    CHECK(c.Notes("copy most") == 0);
}

TEST_CASE("objects: copy most: a plain enemy copy and an owner sample without a most are not counted") {
    MostCopy plain("Enemy_Stalchild");
    plain.Sample(10, 40);
    plain.Sample(2500, 40);
    CHECK(plain.sync.MostDiffers() == 0);
    MostCopy old;
    old.Sample(10, 0);  // (an older owner, or a lifeless sample)
    old.Sample(2500, 0);
    CHECK(old.sync.MostDiffers() == 0);
}

TEST_CASE("objects: copy most: the 30 s count line sums the window, said only when something changed") {
    MostCopy c;
    c.Sample(10, 40);
    c.Sample(2100, 40);
    c.sync.TakeNotes();
    // RTick starts at kRefillT0: the count window opened at the first walk.
    c.Sample(30'100, 40);
    CHECK(c.Notes("copy most count (30 s): differs 1, level again 0, never level 1") == 1);
    c.Sample(61'000, 40);
    CHECK(c.Notes("copy most count") == 0);  // nothing new in that window
    c.Sample(62'000, 2);
    c.Sample(92'000, 2);
    CHECK(c.Notes("copy most count (30 s): differs 0, level again 1, never level 0") == 1);
}

TEST_CASE("objects: copy most: a hand-over ends a noted difference without counting it never level") {
    MostCopy c;
    c.Sample(10, 40);
    c.Sample(2100, 40);
    CHECK(c.sync.MostDiffers() == 1);
    Own(c.sync, c.id, 1, 2);  // ours now: no owner's most to differ from
    RTick(c.sync, 3000 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, c.name)});  // (the hand-over is taken in this walk)
    RTick(c.sync, 31000 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, c.name)});
    CHECK(c.Notes("copy most count (30 s): differs 1, level again 0, never level 0") == 1);
}

TEST_CASE("objects: a boss copy takes its owner's life 0 as a death only once it lasted 500 ms (boss-zero-life-lasting)") {
    // design-boss-zero-life-lasting-0142: one owner sample at life 0 (a phase change, a refill) released the copy's
    // held life, so its next loss killed it while the owner's boss lived on. Now a boss's 0 must last kZeroLastUs by
    // the samples' own stamps; dead_at (the death message) is still at once; a plain enemy keeps the one-sample rule.
    const std::string kBoss = "Enemy_DungeonBoss_Twinrova";
    REQUIRE(CoopObjects::IsBossOrPart(kBoss));
    struct Copy {
        Sync sync;
        proto::ObjectId id;
        std::string name;
        void Send(std::int32_t life, std::uint64_t stamp) {
            auto s = LifeSample(id, life, 21);
            s.state.time.server_time_us = stamp;
            sync.Receive(s);
            Tick(sync, stamp + 10 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, name)});
        }
        bool Dead() const { return sync.OwnerSaysDead(0x100); }
    };
    const auto make = [](const std::string& name) {
        auto c = std::make_unique<Copy>();
        c->name = name;
        c->sync.SetHurt(true);
        Tick(c->sync, 0, {Enemy(0x100, 0x11, 21, 0.0f, name)});
        c->id = *c->sync.IdOf(0x100);
        Own(c->sync, c->id, 2, 1);
        return c;
    };
    {  // A passing 0 (0 at t, 0 at t + 200 ms, then 7): never dead.
        auto c = make(kBoss);
        c->Send(9, 1000 * kMs);
        c->Send(0, 2000 * kMs);
        CHECK_FALSE(c->Dead());
        c->Send(0, 2200 * kMs);
        CHECK_FALSE(c->Dead());
        c->Send(7, 2300 * kMs);
        CHECK_FALSE(c->Dead());
        // A new 0 after the rise waits afresh from its own first sample (2400, not 2000).
        c->Send(0, 2400 * kMs);
        c->Send(0, 2800 * kMs);
        CHECK_FALSE(c->Dead());
        c->Send(0, 2900 * kMs);
        CHECK(c->Dead());
        c->Send(0, 3000 * kMs);  // and stays dead while the owner's reads 0
        CHECK(c->Dead());
    }
    {  // A lasting 0 (0 at t, 0 at t + 500 ms): dead, also for a boss part.
        for (const std::string& name : {kBoss, std::string("Enemy_DungeonBoss_Koume")}) {
            CAPTURE(name);
            auto c = make(name);
            c->Send(0, 1000 * kMs);
            CHECK_FALSE(c->Dead());
            c->Send(0, 1000 * kMs + Sync::kZeroLastUs);
            CHECK(c->Dead());
        }
    }
    {  // A gap (a pause): 0 at t, 0 at t + 2 s restarts the wait there; dead 500 ms after it.
        auto c = make(kBoss);
        c->Send(0, 1000 * kMs);
        c->Send(0, 3000 * kMs);
        CHECK_FALSE(c->Dead());
        c->Send(0, 3400 * kMs);
        CHECK_FALSE(c->Dead());
        c->Send(0, 3500 * kMs);
        CHECK(c->Dead());
    }
    {  // A boss lying still at 0 sends once a second: dead on its 2nd such sample.
        auto c = make(kBoss);
        c->Send(0, 1000 * kMs);
        CHECK_FALSE(c->Dead());
        c->Send(0, 1000 * kMs + Sync::kStillEveryUs);
        CHECK(c->Dead());
    }
    {  // The owner's death message: dead at once, no wait.
        auto c = make(kBoss);
        c->Send(0, 1000 * kMs);
        CHECK_FALSE(c->Dead());
        c->sync.Receive(proto::ObjectRemove{2, c->id, 1, proto::RemoveReason::dead, {}});
        Tick(c->sync, 1050 * kMs, {Enemy(0x100, 0x11, 21, 0.0f, kBoss)});
        CHECK(c->Dead());
    }
    {  // A plain enemy: one sample at 0 is its death, as before.
        auto c = make("Enemy_Stalchild");
        c->Send(0, 1000 * kMs);
        CHECK(c->Dead());
    }
}

TEST_CASE("objects: fix-lost-kill-split-0143, after the resends our copy's death goes to the server for everyone") {
    Sync copy;
    copy.SetHurt(true);
    Tick(copy, 0, {Enemy(0x100, 0x11, 2)});
    const proto::ObjectId id = *copy.IdOf(0x100);
    Own(copy, id, 2, 1);
    copy.Receive(LifeSample(id, 2, 2));
    Tick(copy, 100 * kMs, {Enemy(0x100, 0x11, 2)});
    // Our own hit kills our copy.
    Seen hit = Enemy(0x100, 0x11, 0);
    hit.own_hit = true;
    Tick(copy, 200 * kMs, {hit});
    // The owner's samples keep showing life 2: the hit goes again, then the kill claim.
    std::vector<proto::ObjectRemove> claims;
    std::size_t damages = 0;
    std::uint64_t claim_at = 0;
    for (std::uint64_t t = 300; t <= 4000; t += 100) {
        copy.Receive(LifeSample(id, 2, 2));
        const auto step = Tick(copy, t * kMs, {Enemy(0x100, 0x11, 0)});
        damages += All<proto::Damage>(step).size();
        for (const auto& r : All<proto::ObjectRemove>(step)) {
            claims.push_back(r);
            if (claim_at == 0) claim_at = t;
        }
        CHECK(step.writes.empty());  // never a revive on the killer's screen
    }
    CHECK(damages >= 2);  // the first DAMAGE and the resends
    REQUIRE(claims.size() == 1);
    CHECK(claims[0].id == id);
    CHECK(claims[0].reason == proto::RemoveReason::dead);
    CHECK(claims[0].epoch == 1);
    CHECK(copy.SplitKills() == 0);
    const auto notes = copy.TakeNotes();
    CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) {
        return n.find("(lost kill): its death sent for everyone") != std::string::npos;
    }));
    // The server refused it: the owner still shows life 2 s after the claim. Counted once, a problem line.
    for (std::uint64_t t = 4100; t <= claim_at + 2600; t += 100) {
        copy.Receive(LifeSample(id, 2, 2));
        CHECK(All<proto::ObjectRemove>(Tick(copy, t * kMs, {Enemy(0x100, 0x11, 0)})).empty());
    }
    CHECK(copy.SplitKills() == 1);
}

TEST_CASE("objects: fix-lost-kill-split-0143, a DAMAGE for our enemy not on our walk is kept 2 s and given if it comes back") {
    Sync owner;
    owner.SetHurt(true);
    Tick(owner, 0, {Enemy(0x100, 0x11, 4)});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1, 3);
    Tick(owner, 100 * kMs, {Enemy(0x100, 0x11, 4)});
    // It unloads (our Link left the room); the server still counts us its owner and passes a hit on.
    Tick(owner, 200 * kMs, {});
    Tick(owner, 300 * kMs, {});
    proto::Damage d;
    d.player_number = 2;
    d.id = id;
    d.epoch = 3;
    d.amount = 2;
    owner.Receive(d);
    CHECK(Tick(owner, 400 * kMs, {}).writes.empty());
    (void)owner.TakeNotes();
    SUBCASE("back within 2 s and still ours: the hit is given") {
        Tick(owner, 900 * kMs, {Enemy(0x100, 0x11, 4)});
        Own(owner, id, 1, 3);
        bool lowered = false;
        for (std::uint64_t t = 1000; t <= 1600; t += 100) {
            for (const auto& w : Tick(owner, t * kMs, {Enemy(0x100, 0x11, 4)}).writes) {
                lowered = lowered || (w.address == 0x100 && w.hurt == 2);
            }
        }
        CHECK(lowered);
        const auto notes = owner.TakeNotes();
        CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) {
            return n.starts_with("a hit kept while our enemy was not here");
        }));
    }
    SUBCASE("not back: dropped after 2 s with a problem line") {
        Tick(owner, 2500 * kMs, {});
        const auto notes = owner.TakeNotes();
        CHECK(std::any_of(notes.begin(), notes.end(), [](const std::string& n) {
            return n.starts_with("a hit for our enemy that was not here was lost");
        }));
        Tick(owner, 2600 * kMs, {Enemy(0x100, 0x11, 4)});
        Own(owner, id, 1, 3);
        CHECK(Tick(owner, 2700 * kMs, {Enemy(0x100, 0x11, 4)}).writes.empty());
    }
}


// design-child-ids-0142 phase 1: a made child is named by its maker slot (maker id, holder hash, item).
namespace {
constexpr std::uint32_t kLeeverHolder = 0xf6c1cd40u;  // Murmur3("Leever"), coop_holders.inc
const proto::ObjectId kBigLeever{proto::ObjectKind::placed, 0, 0x11};
Seen BigLeever() { return Enemy(0x100, 0x11, 4, 0.0f, "Enemy_Leever_Big"); }
Seen LeeverIn(std::uint64_t address, float x, std::uint8_t item) {
    Seen s = Enemy(address, 0, 2, x, "Enemy_Leever");
    s.child_slot = CoopObjects::ChildSlotSeen{0x100, kLeeverHolder, item};
    return s;
}
proto::ObjectSpawn OwnersLeever(std::uint64_t n, float x, std::uint8_t item) {
    proto::ObjectSpawn s;
    s.player_number = 2;
    s.id = {proto::ObjectKind::made, 2, n};
    s.actor = "Enemy_Leever";
    s.state.position = proto::Vec3{x, 0.0f, 0.0f};
    s.state.slot = proto::ObjectSlot{kBigLeever, kLeeverHolder, item};
    return s;
}
}  // namespace

TEST_CASE("objects: our maker's child is shared with its maker slot (design-child-ids-0142 P1)") {
    const auto leevers = [](const Step& step) {
        std::vector<proto::ObjectSpawn> out;
        for (const auto& s : All<proto::ObjectSpawn>(step)) {
            if (s.actor == "Enemy_Leever") out.push_back(s);
        }
        return out;
    };
    Sync sync;
    Tick(sync, 10 * kMs, {BigLeever()});
    Own(sync, kBigLeever, 1);
    Tick(sync, 15 * kMs, {BigLeever()});
    const auto spawns = leevers(Tick(sync, 20 * kMs, {BigLeever(), LeeverIn(0x200, 3.0f, 2)}));
    REQUIRE(spawns.size() == 1);
    CHECK(spawns[0].actor == "Enemy_Leever");
    CHECK(spawns[0].id.kind == proto::ObjectKind::made);
    REQUIRE(spawns[0].state.slot);
    CHECK(*spawns[0].state.slot == proto::ObjectSlot{kBigLeever, kLeeverHolder, 2});
    // The kill switch (LICHII_COOP_CHILD_SLOTS=0): today's rule, no slot on any spawn.
    Sync off;
    off.SetChildSlots(false);
    Tick(off, 10 * kMs, {BigLeever()});
    Own(off, kBigLeever, 1);
    Tick(off, 15 * kMs, {BigLeever()});
    for (const auto& s : leevers(Tick(off, 20 * kMs, {BigLeever(), LeeverIn(0x200, 3.0f, 2)}))) {
        CHECK_FALSE(s.state.slot);
    }
}

TEST_CASE("objects: two siblings 1 m apart bind by their slot, not by place (design-child-ids-0142 P1)") {
    Sync sync;
    Tick(sync, 10 * kMs, {BigLeever()});
    Own(sync, kBigLeever, 2);
    // The owner's item 0 stands at 3 m and item 1 at 2 m; ours the other way round (place would swap them).
    const proto::ObjectSpawn first = OwnersLeever(1, 3.0f, 0);
    const proto::ObjectSpawn second = OwnersLeever(2, 2.0f, 1);
    sync.Receive(first);
    sync.Receive(second);
    Tick(sync, 20 * kMs, {BigLeever()});
    CHECK(sync.Creates().empty());  // our own maker may fill the slots: the director waits
    // design-child-ids-0142 P2: the create wrap's row says two of the maker's children are awaited (its fill passes).
    bool listed = false;
    for (const auto& m : sync.DropMakers()) {
        if (m.address != 0x100) continue;
        listed = true;
        CHECK(m.awaited == 2);
    }
    CHECK(listed);
    const std::vector<Seen> walk{BigLeever(), LeeverIn(0x200, 2.0f, 0), LeeverIn(0x300, 3.0f, 1)};
    const Step step = Tick(sync, 30 * kMs, walk);
    CHECK(All<proto::ObjectSpawn>(step).empty());
    REQUIRE(sync.IdOf(0x200));
    REQUIRE(sync.IdOf(0x300));
    CHECK(*sync.IdOf(0x200) == first.id);
    CHECK(*sync.IdOf(0x300) == second.id);
    CHECK(sync.Removes().empty());
    // P2: while the owner's words were open the create wrap let our maker's fill through; bound, none is open.
    for (const auto& m : sync.DropMakers()) {
        if (m.address == 0x100) CHECK(m.awaited == 0);
    }
    Tick(sync, 30 * kMs + Sync::kSlotWaitUs + kMs, walk);
    CHECK(sync.Creates().empty());  // bound: never made by name as well
    // The owner's item 0 child goes: that one goes here, not its sibling.
    sync.Receive(proto::ObjectRemove{2, first.id, 0, proto::RemoveReason::gone, {}});
    Tick(sync, 40 * kMs + Sync::kSlotWaitUs, walk);
    const auto removes = sync.Removes();
    CHECK(std::find(removes.begin(), removes.end(), 0x200) != removes.end());
    CHECK(std::find(removes.begin(), removes.end(), 0x300) == removes.end());
}

TEST_CASE("objects: A310, a slot child our event is with stays until the event ends when its owner removes it") {
    Sync sync;
    Tick(sync, 10 * kMs, {BigLeever()});
    Own(sync, kBigLeever, 2);
    const proto::ObjectSpawn child = OwnersLeever(1, 3.0f, 0);
    sync.Receive(child);
    Tick(sync, 20 * kMs, {BigLeever()});
    Seen ours = LeeverIn(0x200, 3.0f, 0);
    Tick(sync, 30 * kMs, {BigLeever(), ours});
    REQUIRE(sync.IdOf(0x200));
    CHECK(*sync.IdOf(0x200) == child.id);
    sync.SetEvent(true, 40 * kMs);
    ours.event_member = true;
    Tick(sync, 40 * kMs, {BigLeever(), ours});
    sync.Receive(proto::ObjectRemove{2, child.id, 0, proto::RemoveReason::gone, {}});
    const auto deleted = [&sync] {
        const auto r = sync.Removes();
        return std::find(r.begin(), r.end(), 0x200) != r.end();
    };
    Tick(sync, 50 * kMs, {BigLeever(), ours});
    CHECK_FALSE(deleted());
    Tick(sync, 60 * kMs, {BigLeever()});  // off our walk for a moment
    Tick(sync, 70 * kMs, {BigLeever(), ours});
    CHECK_FALSE(deleted());
    sync.SetEvent(false, 80 * kMs);
    ours.event_member.reset();
    Tick(sync, 80 * kMs, {BigLeever(), ours});
    CHECK(deleted());
}

// NEXT2-188: the slot search found one of Barinade's three arms on the first visit and none on the next, so the cut
// arm had another id for the player who came back: it hung there again and could be cut a second time.
TEST_CASE("objects: a player who comes back to Barinade sees the arm that is off, found in a slot or not") {
    constexpr std::uint32_t kArmHolder = 0xb0aee05fu;  // Murmur3("Arm"), coop_holders.inc
    const auto body = [] { return Enemy(0x100, 0x11, 20, 0.0f, "Enemy_DungeonBoss_Barinade"); };
    const auto arm = [](std::uint64_t address, float x, bool in_slot) {
        Seen s = Enemy(address, 0, 2, x, "Enemy_DungeonBoss_Barinade_Arm");
        s.part_item = CoopArmCut::PartItem{0x100, kArmHolder, static_cast<std::uint32_t>(x + 1.0f)};  // (-1, 0, 1 m)
        s.animation = proto::Animation{"Wait", 0.0f, 1.0f};
        if (in_slot) s.child_slot = CoopObjects::ChildSlotSeen{0x100, kArmHolder, 2};
        return s;
    };
    const proto::ObjectId boss{proto::ObjectKind::placed, 0, 0x11};
    // Player 2 runs the fight; the search found the arm at -1 m there.
    Sync owner;
    Tick(owner, 10 * kMs, {body()}, 2);
    Own(owner, boss, 2);
    const Step first = Tick(owner, 20 * kMs, {body(), arm(0x200, -1.0f, true), arm(0x300, 0.0f, false),
                                              arm(0x400, 1.0f, false)}, 2);
    for (const auto& s : All<proto::ObjectSpawn>(first)) CHECK_FALSE(s.state.slot);
    REQUIRE(owner.IdOf(0x200));
    const proto::ObjectId cut = *owner.IdOf(0x200);
    // Player 1 comes back; no arm of theirs is found in a slot, or another one is.
    bool found = false;
    SUBCASE("none in a slot") {}
    SUBCASE("another one in a slot") { found = true; }
    Sync back;
    Tick(back, 10 * kMs, {body()});
    Own(back, boss, 2);
    const std::vector<Seen> walk{body(), arm(0x500, -1.0f, false), arm(0x600, 0.0f, found), arm(0x700, 1.0f, false)};
    Tick(back, 20 * kMs, walk);
    REQUIRE(back.IdOf(0x500));
    CHECK(*back.IdOf(0x500) == cut);
    CHECK(back.IdOf(0x600) == owner.IdOf(0x300));
    CHECK(back.IdOf(0x700) == owner.IdOf(0x400));
    // The owner's cut arm rests in 'Break': that arm here, and no other, is asked to play it.
    Own(back, cut, 2);
    proto::ObjectSample broken = EnemySample(cut, 25 * kMs, "Break", 60.0f);
    broken.player_number = 2;
    broken.state.position = proto::Vec3{-1.0f, 0.0f, 0.0f};
    back.Receive(broken);
    Tick(back, 25 * kMs, walk);
    std::vector<PlayWish> plays;
    back.Plays(25 * kMs, plays);
    REQUIRE(plays.size() == 1);
    CHECK(plays[0].address == 0x500);
    CHECK(plays[0].name == "Break");
    // NEXT2-215: and that arm, with her body, is named for her own cut.
    const auto off = back.ArmsOff(plays);
    REQUIRE(off.size() == 1);
    CHECK(off[0].arm == 0x500);
    CHECK(off[0].boss == 0x100);
    CHECK(off[0].frame >= 30.0f);
    // An older build's word for an arm in a slot: no fourth arm is made here, and none of ours is deleted.
    proto::ObjectSpawn old;
    old.player_number = 2;
    old.id = {proto::ObjectKind::made, 2, 1};
    old.actor = "Enemy_DungeonBoss_Barinade_Arm";
    old.state.position = proto::Vec3{-1.0f, 0.0f, 0.0f};
    old.state.slot = proto::ObjectSlot{boss, kArmHolder, 2};
    back.Receive(old);
    Tick(back, 30 * kMs, walk);
    Tick(back, 30 * kMs + Sync::kSlotWaitUs + kMs, walk);
    CHECK(back.Creates().empty());
    CHECK(back.Removes().empty());
}

TEST_CASE("objects: a copy maker's own fill waits for the owner's word, then goes (design-child-ids-0142 P1)") {
    Sync sync;
    Tick(sync, 10 * kMs, {BigLeever()});
    Own(sync, kBigLeever, 2);
    const std::vector<Seen> walk{BigLeever(), LeeverIn(0x200, 2.0f, 4)};
    CHECK(All<proto::ObjectSpawn>(Tick(sync, 20 * kMs, walk)).empty());
    CHECK_FALSE(sync.IdOf(0x200));
    CHECK(sync.Removes().empty());  // held, not deleted yet
    Tick(sync, 20 * kMs + Sync::kSlotWaitUs, walk);
    const auto removes = sync.Removes();
    CHECK(std::find(removes.begin(), removes.end(), 0x200) != removes.end());
}

// PR 497: Morpha made ours while a tentacle is still awake here: it is our AI's, not put to sleep under it.
namespace {
constexpr std::uint32_t kTentacleHolder = 0x49170557u;  // Murmur3("Tentacle"), coop_holders.inc
constexpr const char* kAwakeTentacle = "Enemy_DungeonBoss_Morpha_Tentacle";
Seen HandedMorpha() { return Enemy(0x100, 0x11, 48, 0.0f, "Enemy_DungeonBoss_Morpha"); }
Seen AwakeTentacle() {
    Seen s = Enemy(0x200, 0, 1, 2.0f, kAwakeTentacle);
    s.child_slot = CoopObjects::ChildSlotSeen{0x100, kTentacleHolder, 24};
    return s;
}
}  // namespace

TEST_CASE("objects: a held child refused here is not put to sleep once its boss is ours, from that Tick on") {
    const std::vector<Seen> fight{HandedMorpha(), AwakeTentacle()};
    Sync sync;
    Tick(sync, 10 * kMs, {HandedMorpha()});
    Own(sync, kBigLeever, 2);
    Tick(sync, 20 * kMs, fight);
    Tick(sync, 20 * kMs + Sync::kSlotWaitUs, fight);
    REQUIRE(sync.HolderSleeps() == std::vector<std::uint64_t>{0x200});
    // Ours while it is still awake.
    sync.TakeOursNow();
    Own(sync, kBigLeever, 1, 1);
    Tick(sync, 30 * kMs + Sync::kSlotWaitUs, fight);
    CHECK(sync.HolderSleeps().empty());
    CHECK(sync.Removes().empty());  // nor deleted
    const auto ours = sync.TakeOursNow();
    CHECK(std::count(ours.begin(), ours.end(), 0x200) == 1);
    Tick(sync, 40 * kMs + Sync::kSlotWaitUs, fight);
    REQUIRE(sync.IdOf(0x200));
    CHECK(sync.IdOf(0x200)->maker == 1);
    CHECK(sync.HolderSleeps().empty());
}

TEST_CASE("objects: a held child bound to its owner's sleeps when the owner's goes, and goes when it was killed") {
    const std::vector<Seen> fight{HandedMorpha(), AwakeTentacle()};
    for (const bool killed : {false, true}) {
        CAPTURE(killed);
        Sync sync;
        Tick(sync, 10 * kMs, {HandedMorpha()});
        Own(sync, kBigLeever, 2);
        proto::ObjectSpawn s = OwnersLeever(1, 2.0f, 24);
        s.actor = kAwakeTentacle;
        s.state.slot->holder = kTentacleHolder;
        sync.Receive(s);
        Tick(sync, 15 * kMs, {HandedMorpha()});  // the spawn is taken after the walk
        Tick(sync, 20 * kMs, fight);
        REQUIRE(sync.IdOf(0x200));
        CHECK(*sync.IdOf(0x200) == s.id);
        sync.Receive(proto::ObjectRemove{2, s.id, 0, killed ? proto::RemoveReason::dead : proto::RemoveReason::gone, {}});
        Tick(sync, 30 * kMs, fight);
        CHECK(sync.Removes() == std::vector<std::uint64_t>{0x200});  // (the sleepers are among them: HowRemoved)
        CHECK(sync.HolderSleeps().empty() == killed);
        if (killed) continue;
        // Made ours while it is still awake: it is our AI's now, not put to sleep under it.
        Own(sync, kBigLeever, 1, 1);
        sync.TakeOursNow();
        Tick(sync, 40 * kMs, fight);
        CHECK(sync.HolderSleeps().empty());  // from the very Tick that brings the word
        CHECK(sync.Removes().empty());
        CHECK(sync.OwnerOf(0x200).has_value());  // never off the list: the native boss table keeps its entry
        CHECK(sync.TakeOursNow() == std::vector<std::uint64_t>{HandedMorpha().address});  // the boss alone: the word names her
        Tick(sync, 50 * kMs, fight);
        CHECK(sync.OwnerOf(0x200) == std::optional<std::uint8_t>{1});
        CHECK(sync.TakeOursNow() == std::vector<std::uint64_t>{0x200});  // its hold as a copy ends
        CHECK(sync.HolderSleeps().empty());
        REQUIRE(sync.IdOf(0x200));
        CHECK(sync.IdOf(0x200)->maker == 1);  // shared as ours
        CHECK(sync.Removes().empty());
    }
}

TEST_CASE("objects: Morpha's own tentacle goes back to sleep, not deleted: she can wake it again (fix-morpha-stands-after-leave-0152)") {
    // 2026-12-25, two tries: the guest's Morpha had her one TentacleMain deleted while she was a copy. The guest left,
    // she was his own, and her attack waited for a sleeping tentacle for good.
    const std::string kBoss = "Enemy_DungeonBoss_Morpha";
    std::string part = "Enemy_DungeonBoss_Morpha_Tentacle";
    const std::string kScene = "WaterTemple";
    const Seen boss = Enemy(0x100, 0x11, 48, 0.0f, kBoss);
    const auto woken = [&] {
        Seen s = Enemy(0x200, 0, 100, 2.0f, part);
        s.child_slot = CoopObjects::ChildSlotSeen{0x100, 0x8b355d75u, 24};
        return s;
    };
    const auto has = [](const std::vector<std::uint64_t>& list) {
        return std::find(list.begin(), list.end(), 0x200) != list.end();
    };
    Sync b;
    Tick(b, 0, {boss}, 2, kScene);
    const proto::ObjectId boss_id = *b.IdOf(0x100);
    Own(b, boss_id, 1, 1);
    Tick(b, 50 * kMs, {boss}, 2, kScene);
    const auto owners = [&](std::uint64_t n) {
        proto::ObjectSpawn s;
        s.player_number = 1;
        s.id = {proto::ObjectKind::made, 1, n};
        s.actor = part;
        s.state.position = proto::Vec3{2.0f, 0.0f, 0.0f};
        s.state.slot = proto::ObjectSlot{boss_id, 0x8b355d75u, 24};
        return s;
    };
    SUBCASE("no owner's word for it") {
        Tick(b, 100 * kMs, {boss, woken()}, 2, kScene);
        CHECK(b.HolderSleeps().empty());  // held: the word may still come
        Tick(b, 100 * kMs + Sync::kSlotWaitUs, {boss, woken()}, 2, kScene);
        CHECK(has(b.Removes()));
        CHECK(has(b.HolderSleeps()));
        Tick(b, 200 * kMs + Sync::kSlotWaitUs, {boss}, 2, kScene);  // asleep: off the walk
        CHECK(b.HolderSleeps().empty());
        // Her next attack wakes the same actor: it is the owner's next tentacle.
        b.Receive(owners(7));
        Tick(b, 250 * kMs + Sync::kSlotWaitUs, {boss}, 2, kScene);
        Tick(b, 300 * kMs + Sync::kSlotWaitUs, {boss, woken()}, 2, kScene);
        REQUIRE(b.IdOf(0x200));
        CHECK(*b.IdOf(0x200) == owners(7).id);
        CHECK(b.Removes().empty());
    }
    SUBCASE("its owner's went back to sleep") {
        b.Receive(owners(1));
        Tick(b, 80 * kMs, {boss}, 2, kScene);
        Tick(b, 100 * kMs, {boss, woken()}, 2, kScene);
        REQUIRE(b.IdOf(0x200));
        CHECK(b.HolderSleeps().empty());
        b.Receive(proto::ObjectRemove{1, owners(1).id, 0, proto::RemoveReason::gone, {}});
        Tick(b, 200 * kMs, {boss, woken()}, 2, kScene);
        Tick(b, 210 * kMs, {boss, woken()}, 2, kScene);
        CHECK(has(b.Removes()));
        CHECK(has(b.HolderSleeps()));
        Tick(b, 300 * kMs, {boss}, 2, kScene);
        CHECK(b.HolderSleeps().empty());
        b.Receive(owners(2));
        Tick(b, 350 * kMs, {boss}, 2, kScene);
        Tick(b, 400 * kMs, {boss, woken()}, 2, kScene);
        REQUIRE(b.IdOf(0x200));
        CHECK(*b.IdOf(0x200) == owners(2).id);
        CHECK(b.Removes().empty());
    }
    SUBCASE("its owner's died: deleted as before") {
        b.Receive(owners(1));
        Tick(b, 80 * kMs, {boss}, 2, kScene);
        Tick(b, 100 * kMs, {boss, woken()}, 2, kScene);
        REQUIRE(b.IdOf(0x200));
        b.Receive(proto::ObjectRemove{1, owners(1).id, 0, proto::RemoveReason::dead, {}});
        Tick(b, 200 * kMs, {boss, woken()}, 2, kScene);
        CHECK(has(b.Removes()));
        CHECK(b.HolderSleeps().empty());
    }
    SUBCASE("killed here with no owner's word: deleted as before") {
        Tick(b, 100 * kMs, {boss, woken()}, 2, kScene);
        Seen killed = woken();
        killed.life = proto::ObjectLife{0, 100};
        Tick(b, 100 * kMs + Sync::kSlotWaitUs, {boss, killed}, 2, kScene);
        CHECK(has(b.Removes()));
        CHECK(b.HolderSleeps().empty());
    }
    SUBCASE("a part that does not sleep: deleted as before") {
        part = "Enemy_DungeonBoss_Morpha_Attention";  // her own holder's child too, one that never sleeps
        Tick(b, 100 * kMs, {boss, woken()}, 2, kScene);
        Tick(b, 100 * kMs + Sync::kSlotWaitUs, {boss, woken()}, 2, kScene);
        CHECK(has(b.Removes()));
        CHECK(b.HolderSleeps().empty());
    }
    CHECK(CoopObjects::SleepsInItsHolder("Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo"));
    CHECK_FALSE(CoopObjects::SleepsInItsHolder("Enemy_Leever"));
    // The Mover: asleep each time it is listed (the same actor comes back), a delete is asked once.
    using CoopCopyGate::RemoveBy;
    CHECK(CoopCopyGate::HowRemoved(0x200, {0x200}, false) == RemoveBy::sleep);
    CHECK(CoopCopyGate::HowRemoved(0x200, {0x200}, true) == RemoveBy::sleep);
    CHECK(CoopCopyGate::HowRemoved(0x300, {0x200}, false) == RemoveBy::deletion);
    CHECK(CoopCopyGate::HowRemoved(0x300, {0x200}, true) == RemoveBy::none);
}

TEST_CASE("objects: Barinade's jellyfish, a player leaves and comes back: the owner's, none deleted, none twice") {
    // NEXT2-181, NEXT2-188: every game's own Barinade makes them, so they are named by their order, not announced.
    const std::string kBoss = "Enemy_DungeonBoss_Barinade";
    const std::string kJelly = "Enemy_DungeonBoss_Barinade_Jellyfish";
    const std::string kJabu = "InsideJabuJabuBelly";
    const auto walk = [&](std::uint64_t at) {
        std::vector<Seen> out{Enemy(0x100, 0x11, 15, 0.0f, kBoss)};
        for (std::uint8_t i = 0; i < 3; ++i) {
            Seen s = Enemy(at + i, 0, 1, 2.0f + i, kJelly);
            s.child_slot = CoopObjects::ChildSlotSeen{0x100, 0x1234u, i};
            s.part_item = CoopArmCut::PartItem{0x100, 0xa69f912du, i};
            out.push_back(s);
        }
        return out;
    };
    Sync b;
    const std::vector<Seen> boss{Enemy(0x100, 0x11, 15, 0.0f, kBoss)};
    Tick(b, 0, boss, 2, kJabu);
    const proto::ObjectId boss_id = *b.IdOf(0x100);
    Own(b, boss_id, 2, 1);
    Tick(b, 50 * kMs, boss, 2, kJabu);
    for (const auto& s : All<proto::ObjectSpawn>(Tick(b, 100 * kMs, walk(0x200), 2, kJabu))) CHECK(s.actor != kJelly);
    std::vector<proto::ObjectId> ids;
    for (std::uint8_t i = 0; i < 3; ++i) {
        REQUIRE(b.IdOf(0x200 + i));
        ids.push_back(*b.IdOf(0x200 + i));
        CHECK(ids.back().kind == proto::ObjectKind::placed);
    }

    Tick(b, 1000 * kMs, {}, 2, "HyruleField");
    Tick(b, 5000 * kMs, boss, 2, kJabu);
    Own(b, boss_id, 1, 2);
    const Step listed = Tick(b, 5200 * kMs, walk(0x300), 2, kJabu);
    for (const auto& id : ids) {
        Own(b, id, 1, 1);
        // Listed, so the server tells who owns it, or that it was killed while we were away.
        const auto lists = All<proto::ObjectPresent>(listed);
        CHECK(std::any_of(lists.begin(), lists.end(), [&](const auto& p) {
            return std::any_of(p.objects.begin(), p.objects.end(), [&](const auto& o) { return o.id == id; });
        }));
    }
    const auto same = [&](std::size_t from) {
        for (std::size_t i = from; i < ids.size(); ++i) {
            REQUIRE(b.IdOf(0x300 + i));
            CHECK(*b.IdOf(0x300 + i) == ids[i]);
            CHECK(b.OwnerOf(ids[i]) == 1);
        }
        CHECK(b.Removes().empty());
        CHECK(b.Creates().empty());
    };
    Tick(b, 5300 * kMs + Sync::kSlotWaitUs, walk(0x300), 2, kJabu);
    same(0);
    // One was killed while we were away: that one dies here, the other two stay.
    proto::ObjectRemove dead;
    dead.id = ids[0];
    dead.player_number = 1;
    dead.epoch = 1;
    dead.reason = proto::RemoveReason::dead;
    b.Receive(dead);
    const std::uint64_t then = 5400 * kMs + Sync::kSlotWaitUs;
    const Step died = Tick(b, then, walk(0x300), 2, kJabu);
    CHECK(std::any_of(died.writes.begin(), died.writes.end(),
                      [](const auto& w) { return w.address == 0x300 && w.life == 0; }));
    for (const auto& w : died.writes) CHECK(w.address == 0x300);
    same(1);
}

TEST_CASE("objects: Barinade's arms all at one point on a return are the same arms as before (NEXT2-342)") {
    // First visit: each arm at its place, the back one (item 0) in the middle. The return: all three at one point, and the
    // game made them in another order, so the back arm is not the one the walk's order would call 1.
    const std::string kBoss = "Enemy_DungeonBoss_Barinade";
    const std::string kArm = "Enemy_DungeonBoss_Barinade_Arm";
    const std::string kJabu = "InsideJabuJabuBelly";
    const Seen boss = Enemy(0x100, 0x11, 15, 42.3f, kBoss);
    const auto arm = [&](std::uint64_t at, float x, std::optional<std::uint32_t> item) {
        Seen s = Enemy(at, 0, 1, x, kArm);
        s.life.reset();
        if (item) s.part_item = CoopArmCut::PartItem{0x100, CoopArmCut::kArmHolder, *item};
        return s;
    };
    Sync a, b;
    const std::vector<Seen> first{boss, arm(0x200, 42.3f, 0), arm(0x300, 39.2f, 1), arm(0x400, 45.1f, 2)};
    Tick(a, 0, first, 1, kJabu);
    Tick(b, 0, first, 2, kJabu);
    const proto::ObjectId back = *a.IdOf(0x200), left = *a.IdOf(0x300), right = *a.IdOf(0x400);
    CHECK(back != left);
    CHECK(left != right);
    CHECK(*b.IdOf(0x200) == back);

    Tick(b, 1000 * kMs, {}, 2, "ZoraFountain");
    // Not known yet: no id at all, however long it takes, and nothing of them is said to the others.
    const std::vector<Seen> unknown{boss, arm(0x500, 42.3f, {}), arm(0x600, 42.3f, {}), arm(0x700, 42.3f, {})};
    for (const std::uint64_t at : {5000 * kMs, 5100 * kMs, 9000 * kMs}) {
        const Step step = Tick(b, at, unknown, 2, kJabu);
        for (const auto& s : All<proto::ObjectSpawn>(step)) CHECK(s.actor != kArm);
        for (const std::uint64_t x : {0x500, 0x600, 0x700}) CHECK_FALSE(b.IdOf(x));
        CHECK(b.Removes().empty());
    }
    Tick(b, 9100 * kMs, {boss, arm(0x500, 42.3f, 2), arm(0x600, 42.3f, 1), arm(0x700, 42.3f, 0)}, 2, kJabu);
    REQUIRE(b.IdOf(0x700));
    CHECK(*b.IdOf(0x700) == back);  // the arm that was cut is the back one here too
    CHECK(*b.IdOf(0x600) == left);
    CHECK(*b.IdOf(0x500) == right);
    // An older build's ids by order never name one of these.
    for (unsigned n = 0; n < 3; ++n) {
        for (const auto& id : {back, left, right}) CHECK(id.value != CoopObjects::SceneSpawnId(kJabu, kArm, n));
    }
    // Another Barinade's back arm is another arm.
    CHECK(CoopObjects::HeldPartId(kJabu, kArm, back, 1, 0) != CoopObjects::HeldPartId(kJabu, kArm, left, 1, 0));
}

TEST_CASE("objects: a Big Leever's Leevers in its slots, their maker leaves and comes back: bound, not deleted (larvae-return)") {
    // NEXT2-181 (seen with Barinade's jellyfish, which take no slot any more): player 2 shared three children by their
    // slots, left, player 1 took them over. Back in, the replayed words were dropped (player 2 is their maker), and
    // the ones its own maker made waited and were deleted.
    const std::string kBig = "Enemy_Leever_Big";
    const std::string kLeever = "Enemy_Leever";
    const std::string kDesert = "HauntedWasteland";
    const auto walk = [&](std::uint64_t at) {
        std::vector<Seen> out{Enemy(0x100, 0x11, 15, 0.0f, kBig)};
        for (std::uint8_t i = 0; i < 3; ++i) {
            Seen s = Enemy(at + i, 0, 1, 2.0f + i, kLeever);
            s.child_slot = CoopObjects::ChildSlotSeen{0x100, 0x1234u, i};
            out.push_back(s);
        }
        return out;
    };
    Sync b;
    const std::vector<Seen> big{Enemy(0x100, 0x11, 15, 0.0f, kBig)};
    Tick(b, 0, big, 2, kDesert);
    const proto::ObjectId big_id = *b.IdOf(0x100);
    Own(b, big_id, 2, 1);
    Tick(b, 50 * kMs, big, 2, kDesert);
    auto spawns = All<proto::ObjectSpawn>(Tick(b, 100 * kMs, walk(0x200), 2, kDesert));
    std::erase_if(spawns, [&](const auto& s) { return s.actor != kLeever; });
    REQUIRE(spawns.size() == 3);

    Tick(b, 1000 * kMs, {}, 2, "HyruleField");
    Tick(b, 5000 * kMs, big, 2, kDesert);
    Own(b, big_id, 1, 2);
    for (auto& s : spawns) {
        REQUIRE(s.state.slot);
        s.player_number = 1;
        s.flags |= proto::object_spawn::settled;
        b.Receive(s);
        Own(b, s.id, 1, 1);
    }
    Tick(b, 5100 * kMs, big, 2, kDesert);
    Tick(b, 5200 * kMs, walk(0x300), 2, kDesert);
    Tick(b, 5300 * kMs + Sync::kSlotWaitUs, walk(0x300), 2, kDesert);
    for (std::uint8_t i = 0; i < 3; ++i) {
        REQUIRE(b.IdOf(0x300 + i));
        CHECK(b.OwnerOf(*b.IdOf(0x300 + i)) == 1);
        CHECK(std::any_of(spawns.begin(), spawns.end(), [&](const auto& s) {
            return s.id == *b.IdOf(0x300 + i) && s.state.slot->item == i;
        }));
    }
    CHECK(b.Removes().empty());
    CHECK(b.Creates().empty());
}

TEST_CASE("objects: Barinade's own arms are never taken for slot children nobody announced (fix-phantom-ganon-nonowner-0152)") {
    const std::string kScene = "InsideJabuJabuBelly";
    const Seen body = Enemy(0x100, 0x11, 20, 0.0f, "Enemy_DungeonBoss_Barinade");
    const auto walk = [&](std::uint64_t at) {
        std::vector<Seen> out{body};
        for (std::uint8_t i = 0; i < 3; ++i) {
            Seen s = Enemy(at + i, 0, 2, 1.0f + i, "Enemy_DungeonBoss_Barinade_Arm");
            s.child_slot = CoopObjects::ChildSlotSeen{0x100, 0xb0aee05fu, i};
            s.part_item = CoopArmCut::PartItem{0x100, CoopArmCut::kArmHolder, i};  // (what CoopArmCut::Namer reads)
            out.push_back(s);
        }
        return out;
    };
    // The owner's game saw them while nobody owned her yet (her intro).
    Sync owner;
    Tick(owner, 0, {body}, 1, kScene);
    Tick(owner, 100 * kMs, walk(0x200), 1, kScene);
    Tick(owner, 200 * kMs + Sync::kSlotWaitUs, walk(0x200), 1, kScene);
    const proto::ObjectId boss = *owner.IdOf(0x100);
    Own(owner, boss, 1);
    // The other player comes in later: hers is a copy from the start.
    Sync late;
    Tick(late, 0, {body}, 2, kScene);
    Own(late, boss, 1);
    Tick(late, 100 * kMs, walk(0x300), 2, kScene);
    Tick(late, 200 * kMs + Sync::kSlotWaitUs, walk(0x300), 2, kScene);
    CHECK(late.Removes().empty());
    for (std::uint8_t i = 0; i < 3; ++i) {
        REQUIRE(owner.IdOf(0x200 + i));
        REQUIRE(late.IdOf(0x300 + i));
        CHECK(*late.IdOf(0x300 + i) == *owner.IdOf(0x200 + i));
    }
    // An older build's word for one in a slot: no fourth arm.
    proto::ObjectSpawn old;
    old.player_number = 1;
    old.id = {proto::ObjectKind::made, 1, 1};
    old.actor = "Enemy_DungeonBoss_Barinade_Arm";
    old.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
    old.state.slot = proto::ObjectSlot{boss, 0xb0aee05fu, 0};
    late.Receive(old);
    Tick(late, 300 * kMs + Sync::kSlotWaitUs, walk(0x300), 2, kScene);
    Tick(late, 400 * kMs + 2 * Sync::kSlotWaitUs, walk(0x300), 2, kScene);
    CHECK(late.Creates().empty());
    CHECK(late.Removes().empty());
}

TEST_CASE("objects: an announced slot our maker never fills is made by name (design-child-ids-0142 P1)") {
    Sync sync;
    Tick(sync, 10 * kMs, {BigLeever()});
    Own(sync, kBigLeever, 2);
    sync.Receive(OwnersLeever(1, 3.0f, 0));
    Tick(sync, 20 * kMs, {BigLeever()});
    CHECK(sync.Creates().empty());
    Tick(sync, 20 * kMs + Sync::kSlotWaitUs, {BigLeever()});
    const auto creates = sync.Creates();
    REQUIRE(creates.size() == 1);
    CHECK(creates[0].name == "Enemy_Leever");
}

// fix-gohma-larvae-invisible-0152: the owner's larva came with its egg's slot, the egg went a moment later, and the
// larva was made here only 1.5 s after that.
namespace {
proto::ObjectSpawn OwnersLarva(const proto::ObjectId& egg) {
    proto::ObjectSpawn s;
    s.player_number = 1;
    s.id = {proto::ObjectKind::made, 1, 4};
    s.actor = kLarva;
    s.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
    s.state.slot = proto::ObjectSlot{egg, 0xb043ce46u, 8};  // Murmur3("Gohma_Larva"), coop_holders.inc
    return s;
}
}  // namespace

TEST_CASE("objects: a larva is made as soon as its egg is gone here (fix-gohma-larvae-invisible-0152)") {
    Sync b;
    SUBCASE("an egg its boss laid (made)") {
        proto::ObjectSpawn laid;
        laid.player_number = 1;
        laid.id = {proto::ObjectKind::made, 1, 1};
        laid.actor = kEgg;
        laid.state.position = proto::Vec3{0.0f, 0.0f, 0.0f};
        Tick(b, 10 * kMs, {}, 2, kDeku);
        b.Receive(laid);
        Tick(b, 20 * kMs, {}, 2, kDeku);
        REQUIRE(b.Creates().size() == 1);
        b.Bind({{b.Creates()[0].key, 0x100}});
        const std::vector<Seen> egg{Enemy(0x100, 0, 1, 0.0f, kEgg)};
        Tick(b, 30 * kMs, egg, 2, kDeku);
        REQUIRE(*b.IdOf(0x100) == laid.id);
        b.Receive(OwnersLarva(laid.id));
        Tick(b, 40 * kMs, egg, 2, kDeku);
        for (const auto& c : b.Creates()) CHECK(c.name != kLarva);  // the egg still stands: it may hatch here
        b.Receive(proto::ObjectRemove{1, laid.id, 0, proto::RemoveReason::gone, {}});
        Tick(b, 50 * kMs, egg, 2, kDeku);
    }
    SUBCASE("the room's own egg (placed)") {
        const std::vector<Seen> egg{Enemy(0x100, 0, 1, 0.0f, kEgg)};
        Tick(b, 0, egg, 2, kDeku);
        const proto::ObjectId id = *b.IdOf(0x100);
        Own(b, id, 1, 1);
        Tick(b, 30 * kMs, egg, 2, kDeku);
        b.Receive(OwnersLarva(id));
        Tick(b, 40 * kMs, egg, 2, kDeku);
        CHECK(b.Creates().empty());
        b.Receive(proto::ObjectRemove{1, id, 1, proto::RemoveReason::gone, {}});
        Tick(b, 50 * kMs, egg, 2, kDeku);
    }
    SUBCASE("a player who came in after the egg was gone") {
        Tick(b, 40 * kMs, {}, 2, kDeku);
        b.Receive(OwnersLarva({proto::ObjectKind::made, 1, 1}));
        Tick(b, 50 * kMs, {}, 2, kDeku);
    }
    const auto larvae = [&b] {
        const auto all = b.Creates();
        return std::count_if(all.begin(), all.end(), [](const auto& c) { return c.name == kLarva && !c.removed; });
    };
    CHECK(larvae() == 1);
    Tick(b, 60 * kMs, {}, 2, kDeku);
    CHECK(larvae() == 1);  // still listed while it is being made
}

TEST_CASE("objects: a child whose maker is deleted here is made at once, and stays listed (fix-gohma-larvae-invisible-0152)") {
    Sync sync;
    Tick(sync, 10 * kMs, {BigLeever()});
    Own(sync, kBigLeever, 2);
    sync.Receive(OwnersLeever(1, 3.0f, 0));
    Tick(sync, 20 * kMs, {BigLeever()});
    CHECK(sync.Creates().empty());
    SUBCASE("deleted in its owner's game with no death: deleted here too") {
        sync.Receive(proto::ObjectRemove{2, kBigLeever, 0, proto::RemoveReason::gone, {}});
        Tick(sync, 30 * kMs, {BigLeever()});
        CHECK(sync.Creates().size() == 1);
        Tick(sync, 40 * kMs, {});
        Tick(sync, 50 * kMs, {});
        CHECK(sync.Creates().size() == 1);
    }
    SUBCASE("killed: ours plays its own death and may fill the slot itself (a Deku Baba's stick)") {
        sync.Receive(proto::ObjectRemove{2, kBigLeever, 0, proto::RemoveReason::dead, {}});
        Tick(sync, 30 * kMs, {BigLeever()});
        CHECK(sync.Creates().empty());
    }
}

// fix-boss-life-late-parts-0152: the parts of a boss that stands here, late by the full wait in the other games.
namespace {
proto::ObjectSpawn BossPartOf(const proto::ObjectId& boss, std::uint64_t n, std::uint32_t holder, const std::string& actor) {
    proto::ObjectSpawn s;
    s.player_number = 1;
    s.id = {proto::ObjectKind::made, 1, n};
    s.actor = actor;
    s.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
    s.state.slot = proto::ObjectSlot{boss, holder, 8};
    return s;
}
}  // namespace

TEST_CASE("objects: Gohma's egg is made at once beside her copy, which never lays one (fix-boss-life-late-parts-0152)") {
    const std::vector<Seen> boss{Enemy(0x100, 0x11, 21, 0.0f, "Enemy_DungeonBoss_Gohma")};
    Sync b;
    Tick(b, 0, boss, 2, kDeku);
    const proto::ObjectId id = *b.IdOf(0x100);
    Own(b, id, 1, 1);
    Tick(b, 20 * kMs, boss, 2, kDeku);
    b.Receive(BossPartOf(id, 1, 0xd6849fe7u, kEgg));
    Tick(b, 40 * kMs, boss, 2, kDeku);
    REQUIRE(b.Creates().size() == 1);
    CHECK(b.Creates()[0].name == kEgg);
    Tick(b, 60 * kMs, boss, 2, kDeku);
    CHECK(b.Creates().size() == 1);
}

TEST_CASE("objects: a part our boss copy did not make once is not waited for again (fix-boss-life-late-parts-0152)") {
    const std::string kPart = "Enemy_DungeonBoss_Dodongo_Attention_RollingCenter";
    constexpr std::uint32_t kHolder = 0xfeec4a7bu;
    const std::string kCave = "DodongoCavern";
    const Seen boss = Enemy(0x100, 0x11, 24, 0.0f, "Enemy_DungeonBoss_Dodongo");
    const auto own_part = [&](std::uint64_t address) {
        Seen s = Enemy(address, 0, 1, 1.0f, kPart);
        s.child_slot = CoopObjects::ChildSlotSeen{0x100, kHolder, 8};
        return s;
    };
    const std::uint64_t kFull = Sync::kSlotWaitUs;
    const std::uint64_t kShort = Sync::BehindUs(1) + Sync::kSlotFramesUs;
    REQUIRE(kShort < kFull / 2);
    Sync b;
    Tick(b, 0, {boss}, 2, kCave);
    const proto::ObjectId id = *b.IdOf(0x100);
    Own(b, id, 1, 1);
    // The first one: the full wait, our copy may make its own.
    std::uint64_t t = 100 * kMs;
    const auto announce = [&](std::uint64_t n) {
        b.Receive(BossPartOf(id, n, kHolder, kPart));
        Tick(b, t, {boss}, 2, kCave);
        CHECK(b.Creates().empty());
    };
    const auto gone = [&](std::uint64_t n) {
        b.Receive(proto::ObjectRemove{1, {proto::ObjectKind::made, 1, n}, 0, proto::RemoveReason::gone, {}});
        t += 100 * kMs;
        Tick(b, t, {boss}, 2, kCave);
    };
    const auto wanted = [&] {
        const auto all = b.Creates();
        return std::count_if(all.begin(), all.end(), [](const auto& c) { return !c.removed; });
    };
    announce(1);
    Tick(b, t + kFull - kMs, {boss}, 2, kCave);
    CHECK(wanted() == 0);
    t += kFull;
    Tick(b, t, {boss}, 2, kCave);
    CHECK(wanted() == 1);
    gone(1);
    // The second: only as long as our copy is behind its owner.
    b.Receive(BossPartOf(id, 2, kHolder, kPart));
    Tick(b, t, {boss}, 2, kCave);
    CHECK(wanted() == 0);
    SUBCASE("not made here: by name soon") {
        Tick(b, t + kShort, {boss}, 2, kCave);
        CHECK(wanted() == 1);
    }
    SUBCASE("made here in that time: ours is it, none by name") {
        Tick(b, t + kShort / 2, {boss, own_part(0x200)}, 2, kCave);
        CHECK(b.IdOf(0x200) == proto::ObjectId{proto::ObjectKind::made, 1, 2});
        Tick(b, t + kFull, {boss, own_part(0x200)}, 2, kCave);
        CHECK(wanted() == 0);
    }
    SUBCASE("made here after it: the next one gets the full wait again") {
        Tick(b, t + kShort, {boss}, 2, kCave);
        CHECK(wanted() == 1);
        Tick(b, t + kShort + 100 * kMs, {boss, own_part(0x200)}, 2, kCave);
        CHECK(b.IdOf(0x200) == proto::ObjectId{proto::ObjectKind::made, 1, 2});
        t += kShort + 200 * kMs;
        gone(2);
        b.Receive(BossPartOf(id, 3, kHolder, kPart));
        Tick(b, t, {boss}, 2, kCave);
        Tick(b, t + kShort, {boss}, 2, kCave);
        CHECK(wanted() == 0);
        Tick(b, t + kFull, {boss}, 2, kCave);
        CHECK(wanted() == 1);
    }
}

TEST_CASE("objects: a part our boss copy made and lost again keeps the full wait (fix-boss-life-late-parts-0152)") {
    const std::string kPart = "Enemy_DungeonBoss_Dodongo_Attention";
    constexpr std::uint32_t kHolder = 0xd31c4905u;
    const std::string kCave = "DodongoCavern";
    const Seen boss = Enemy(0x100, 0x11, 24, 0.0f, "Enemy_DungeonBoss_Dodongo");
    Seen part = Enemy(0x200, 0, 1, 1.0f, kPart);
    part.child_slot = CoopObjects::ChildSlotSeen{0x100, kHolder, 8};
    Sync b;
    Tick(b, 0, {boss}, 2, kCave);
    const proto::ObjectId id = *b.IdOf(0x100);
    Own(b, id, 1, 1);
    b.Receive(BossPartOf(id, 1, kHolder, kPart));
    Tick(b, 100 * kMs, {boss}, 2, kCave);
    Tick(b, 200 * kMs, {boss, part}, 2, kCave);
    REQUIRE(b.IdOf(0x200) == proto::ObjectId{proto::ObjectKind::made, 1, 1});
    for (std::uint64_t ms = 2000; ms <= 4000; ms += 100) {  // ours went, the owner's lives (its wait starts anew then)
        Tick(b, ms * kMs, {boss}, 2, kCave);
    }
    CHECK(b.Creates().size() == 1);
    b.Receive(proto::ObjectRemove{1, {proto::ObjectKind::made, 1, 1}, 0, proto::RemoveReason::gone, {}});
    Tick(b, 4100 * kMs, {boss}, 2, kCave);
    b.Receive(BossPartOf(id, 2, kHolder, kPart));
    Tick(b, 4200 * kMs, {boss}, 2, kCave);
    Tick(b, 4200 * kMs + Sync::BehindUs(1) + Sync::kSlotFramesUs + 50 * kMs, {boss}, 2, kCave);
    const auto all = b.Creates();
    CHECK(std::none_of(all.begin(), all.end(), [](const auto& c) { return !c.removed; }));
}

TEST_CASE("objects: a boss that came a moment before the wait's end teaches nothing (fix-boss-life-late-parts-0152)") {
    const std::string kPart = "Enemy_DungeonBoss_Dodongo_Attention";
    const std::string kCave = "DodongoCavern";
    const Seen boss = Enemy(0x100, 0x11, 24, 0.0f, "Enemy_DungeonBoss_Dodongo");
    Sync other;  // (the boss's id, as every game has it)
    Tick(other, 0, {boss}, 1, kCave);
    const proto::ObjectId id = *other.IdOf(0x100);
    Sync b;
    Tick(b, 0, {}, 2, kCave);
    Own(b, id, 1, 1);
    b.Receive(BossPartOf(id, 1, 0xd31c4905u, kPart));
    Tick(b, 20 * kMs, {}, 2, kCave);
    Tick(b, 1400 * kMs, {boss}, 2, kCave);
    Tick(b, 20 * kMs + Sync::kSlotWaitUs, {boss}, 2, kCave);
    CHECK(b.Creates().size() == 1);
    b.Receive(BossPartOf(id, 2, 0xd31c4905u, kPart));
    b.Receive(proto::ObjectRemove{1, {proto::ObjectKind::made, 1, 1}, 0, proto::RemoveReason::gone, {}});
    Tick(b, 1600 * kMs, {boss}, 2, kCave);
    Tick(b, 2200 * kMs, {boss}, 2, kCave);
    const auto all = b.Creates();
    CHECK(std::none_of(all.begin(), all.end(), [](const auto& c) { return !c.removed; }));
}

// A336 (NEXT2-261): player 1's horse was announced by its slot, and made by name here before our own Phantom Ganon came.
// He then filled the slot himself, and that horse, the one he holds, was deleted.
namespace {
const std::string kPhantom = "Enemy_DungeonBoss_PhantomGanon";
const std::string kHorse = "Enemy_PhantomGanonHorse";
constexpr std::uint32_t kHorseHolder = 0x7b39ce95u;  // Murmur3("Horse"), coop_holders.inc
Seen Phantom() { return Enemy(0x100, 0x11, 30, 0.0f, kPhantom); }
Seen HorseAt(std::uint64_t address, bool held) {
    Seen s = Enemy(address, 0, 5, 1.0f, kHorse);
    if (held) s.child_slot = CoopObjects::ChildSlotSeen{0x100, kHorseHolder, 8};
    return s;
}
int AwaitedOf(const Sync& sync, std::uint64_t address) {
    for (const auto& m : sync.DropMakers()) {
        if (m.address == address) return m.awaited;
    }
    return -1;
}
// Player 2's horse stands here at 0x900, made by name, with no maker of it here yet. Its director key.
std::uint64_t HorseByName(Sync& sync, const proto::ObjectId& horse) {
    Tick(sync, 10 * kMs, {});
    proto::ObjectSpawn spawn;
    spawn.player_number = 2;
    spawn.id = horse;
    spawn.actor = kHorse;
    spawn.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
    spawn.state.slot = proto::ObjectSlot{{proto::ObjectKind::placed, 0, 0x11}, kHorseHolder, 8};
    sync.Receive(spawn);
    Own(sync, horse, 2, 1);
    Tick(sync, 20 * kMs, {});
    Tick(sync, 20 * kMs + Sync::kSlotWaitUs, {});
    const auto creates = sync.Creates();
    REQUIRE(creates.size() == 1);
    sync.Bind({{creates[0].key, 0x900}});
    Tick(sync, 1600 * kMs, {HorseAt(0x900, false)});
    REQUIRE(sync.IdOf(0x900));
    REQUIRE(*sync.IdOf(0x900) == horse);
    return creates[0].key;
}
}  // namespace

TEST_CASE("objects: a maker that comes after its child was made by name keeps its own child (A336)") {
    const proto::ObjectId horse{proto::ObjectKind::made, 2, 7};
    Sync sync;
    const std::uint64_t key = HorseByName(sync, horse);
    Tick(sync, 3000 * kMs, {Phantom(), HorseAt(0x900, false)});
    Own(sync, *sync.IdOf(0x100), 2, 1);
    Tick(sync, 3010 * kMs, {Phantom(), HorseAt(0x900, false)});
    CHECK(AwaitedOf(sync, 0x100) == 1);  // the create wrap lets his own horse through
    const std::vector<Seen> both{Phantom(), HorseAt(0x900, false), HorseAt(0x200, true)};
    CHECK(All<proto::ObjectSpawn>(Tick(sync, 3020 * kMs, both)).empty());
    REQUIRE(sync.IdOf(0x200));
    CHECK(*sync.IdOf(0x200) == horse);  // in the walk it is first seen: no moment with two shared ones
    CHECK_FALSE(sync.IdOf(0x900));
    REQUIRE(sync.Creates().size() == 1);  // the director deletes the one made by name, and may make it again
    CHECK(sync.Creates()[0].removed);
    CHECK(sync.Creates()[0].replaced);
    CHECK(AwaitedOf(sync, 0x100) == 0);
    // The director still names it, then no more, while its actor stands a walk longer: never a new one of ours.
    sync.Bind({{key, 0x900}});
    CHECK(All<proto::ObjectSpawn>(Tick(sync, 3030 * kMs, both)).empty());
    sync.Bind({});
    CHECK(All<proto::ObjectSpawn>(Tick(sync, 3040 * kMs, both)).empty());
    CHECK_FALSE(sync.IdOf(0x900));
    Tick(sync, 3050 * kMs + Sync::kSlotWaitUs, {Phantom(), HorseAt(0x200, true)});
    CHECK(sync.Removes().empty());
    CHECK(sync.Creates()[0].removed);
    REQUIRE(sync.IdOf(0x200));
    CHECK(*sync.IdOf(0x200) == horse);
    // Its owner's goes: ours goes.
    sync.Receive(proto::ObjectRemove{2, horse, 1, proto::RemoveReason::gone, {}});
    Tick(sync, 5000 * kMs, {Phantom(), HorseAt(0x200, true)});
    const auto removes = sync.Removes();
    CHECK(std::find(removes.begin(), removes.end(), 0x200) != removes.end());
}

// fix-phantom-ganon-nonowner-0152: his own horse is listed a moment before his holder's slot is linked to it. Taken for
// a stranger then, it never became the horse he shares.
TEST_CASE("objects: a maker's own child waits while its holder still fills the slot, then is that child") {
    const proto::ObjectId horse{proto::ObjectKind::made, 2, 7};
    Sync sync;
    HorseByName(sync, horse);
    Tick(sync, 3000 * kMs, {Phantom(), HorseAt(0x900, false)});
    Own(sync, *sync.IdOf(0x100), 2, 1);
    Seen early = HorseAt(0x200, false);
    early.child_slot_pending = true;
    CHECK(All<proto::ObjectSpawn>(Tick(sync, 3010 * kMs, {Phantom(), HorseAt(0x900, false), early})).empty());
    CHECK_FALSE(sync.IdOf(0x200));
    CHECK(sync.Removes().empty());
    Tick(sync, 3040 * kMs, {Phantom(), HorseAt(0x900, false), HorseAt(0x200, true)});
    REQUIRE(sync.IdOf(0x200));
    CHECK(*sync.IdOf(0x200) == horse);
    CHECK_FALSE(sync.IdOf(0x900));
}

TEST_CASE("objects: a late maker that is ours by then takes the child that stands, with its life (A336)") {
    // Player 2 left while its horse, made by name, still stood here: the horse and the boss are ours.
    const proto::ObjectId horse{proto::ObjectKind::made, 2, 7};
    Sync sync;
    HorseByName(sync, horse);
    Own(sync, horse, 1, 2);
    Seen hurt = HorseAt(0x900, false);
    hurt.life = proto::ObjectLife{3, 5};
    Tick(sync, 3000 * kMs, {Phantom(), hurt});
    Own(sync, *sync.IdOf(0x100), 1, 1);
    Tick(sync, 3010 * kMs, {Phantom(), hurt});
    const Step step = Tick(sync, 3020 * kMs, {Phantom(), hurt, HorseAt(0x200, true)});
    for (const auto& s : All<proto::ObjectSpawn>(step)) CHECK(s.actor != kHorse);  // no second horse for the others
    CHECK(All<proto::ObjectRemove>(step).empty());
    REQUIRE(sync.IdOf(0x200));
    CHECK(*sync.IdOf(0x200) == horse);
    CHECK(sync.OwnerOf(horse) == 1);
    CHECK(std::any_of(step.writes.begin(), step.writes.end(),
                      [](const LifeWrite& w) { return w.address == 0x200 && w.life == 3; }));
    REQUIRE(sync.Creates().size() == 1);
    CHECK(sync.Creates()[0].removed);
}

TEST_CASE("objects: our maker's own child goes after it took the place of one made by name: that one counts again (A336)") {
    const proto::ObjectId horse{proto::ObjectKind::made, 2, 7};
    Sync sync;
    const std::uint64_t key = HorseByName(sync, horse);
    Tick(sync, 3000 * kMs, {Phantom(), HorseAt(0x900, false)});
    Own(sync, *sync.IdOf(0x100), 2, 1);
    // Queued only, nothing asked of the game yet: does not hold ours.
    sync.SetBeingMade({key}, {key});
    Tick(sync, 3010 * kMs, {Phantom(), HorseAt(0x900, false), HorseAt(0x200, true)});
    REQUIRE(sync.IdOf(0x200));
    // Ours leaves (two walks miss it); the one made by name still stands (its delete was not done yet).
    Tick(sync, 3015 * kMs, {Phantom(), HorseAt(0x900, false)});
    Tick(sync, 3020 * kMs, {Phantom(), HorseAt(0x900, false)});
    REQUIRE(sync.Creates().size() == 1);
    CHECK_FALSE(sync.Creates()[0].removed);
    sync.Bind({{key, 0x900}});
    Tick(sync, 3030 * kMs, {Phantom(), HorseAt(0x900, false)});
    REQUIRE(sync.IdOf(0x900));
    CHECK(*sync.IdOf(0x900) == horse);
}

TEST_CASE("objects: our late maker's own and the one made by name first seen in one walk: its key is free at once (A336)") {
    const proto::ObjectId horse{proto::ObjectKind::made, 2, 7};
    Sync late;
    Tick(late, 10 * kMs, {Phantom()});
    Own(late, *late.IdOf(0x100), 2, 1);
    proto::ObjectSpawn spawn;
    spawn.player_number = 2;
    spawn.id = horse;
    spawn.actor = kHorse;
    spawn.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
    spawn.state.slot = proto::ObjectSlot{{proto::ObjectKind::placed, 0, 0x11}, kHorseHolder, 8};
    late.Receive(spawn);
    Tick(late, 20 * kMs, {Phantom()});
    Tick(late, 20 * kMs + Sync::kSlotWaitUs, {Phantom()});
    REQUIRE(late.Creates().size() == 1);
    late.Bind({{late.Creates()[0].key, 0x900}});
    Seen own = HorseAt(0x200, true);
    own.position[0] = 0.5f;  // sorted first
    Tick(late, 1600 * kMs, {Phantom(), own, HorseAt(0x900, false)});
    REQUIRE(late.IdOf(0x200));
    CHECK_FALSE(late.IdOf(0x900));
    REQUIRE(late.Creates().size() == 1);
    CHECK(late.Creates()[0].removed);
    CHECK(late.Creates()[0].replaced);
}

TEST_CASE("objects: our maker's own child missing in one walk is still the child, no second one is made (A336)") {
    const proto::ObjectId horse{proto::ObjectKind::made, 2, 7};
    Sync sync;
    HorseByName(sync, horse);
    Tick(sync, 3000 * kMs, {Phantom(), HorseAt(0x900, false)});
    Own(sync, *sync.IdOf(0x100), 2, 1);
    Tick(sync, 3010 * kMs, {Phantom(), HorseAt(0x900, false), HorseAt(0x200, true)});
    Tick(sync, 3020 * kMs, {Phantom(), HorseAt(0x200, true)});
    Tick(sync, 3030 * kMs, {Phantom()});  // an actor drops out of the list for a moment
    for (const auto& c : sync.Creates()) CHECK(c.removed);
    Tick(sync, 3040 * kMs, {Phantom(), HorseAt(0x200, true)});
    for (const auto& c : sync.Creates()) CHECK(c.removed);
    REQUIRE(sync.IdOf(0x200));
    CHECK(*sync.IdOf(0x200) == horse);
}

TEST_CASE("objects: our maker's own child that died is not made again by name (A336)") {
    // Player 2 left: the horse is ours, and dies here.
    const proto::ObjectId horse{proto::ObjectKind::made, 2, 7};
    Sync sync;
    HorseByName(sync, horse);
    Own(sync, horse, 1, 2);
    Tick(sync, 3000 * kMs, {Phantom(), HorseAt(0x900, false)});
    Own(sync, *sync.IdOf(0x100), 1, 1);
    Tick(sync, 3010 * kMs, {Phantom(), HorseAt(0x900, false), HorseAt(0x200, true)});
    Tick(sync, 3020 * kMs, {Phantom(), HorseAt(0x200, true)});
    Seen dead = HorseAt(0x200, true);
    dead.life = proto::ObjectLife{0, 5};
    Tick(sync, 3030 * kMs, {Phantom(), dead});
    for (int i = 0; i < 4; ++i) {
        Tick(sync, (3040 + 10 * i) * kMs, {Phantom()});
        for (const auto& c : sync.Creates()) CHECK(c.removed);
    }
    Tick(sync, 3100 * kMs + 2 * Sync::kSlotWaitUs, {Phantom()});
    for (const auto& c : sync.Creates()) CHECK(c.removed);
}

TEST_CASE("objects: a copy made by name for a slot stays listed when it leaves our walk (larvae-targets-2)") {
    Sync sync;
    Tick(sync, 10 * kMs, {BigLeever()});
    Own(sync, kBigLeever, 2);
    sync.Receive(OwnersLeever(1, 3.0f, 0));
    Tick(sync, 20 * kMs, {BigLeever()});
    const std::uint64_t made = 20 * kMs + Sync::kSlotWaitUs;
    Tick(sync, made, {BigLeever()});
    const auto creates = sync.Creates();
    REQUIRE(creates.size() == 1);
    const Seen copy = Enemy(0x300, 0, 2, 3.0f, "Enemy_Leever");
    sync.Bind({{creates[0].key, 0x300}});
    Tick(sync, made + 100 * kMs, {BigLeever(), copy});
    REQUIRE(sync.Creates().size() == 1);
    // Our Link was moved: two walks without it (gone). Not listed, the director deleted the copy and never made it again.
    Tick(sync, made + 200 * kMs, {BigLeever()});
    Tick(sync, made + 250 * kMs, {BigLeever()});
    CHECK(sync.Creates().size() == 1);
    sync.Bind({{creates[0].key, 0x300}});
    Tick(sync, made + 300 * kMs, {BigLeever(), copy});
    REQUIRE(sync.IdOf(0x300));
    CHECK(*sync.IdOf(0x300) == proto::ObjectId{proto::ObjectKind::made, 2, 1});
    CHECK(sync.Removes().empty());
    // Its owner says it is gone: that still takes it away.
    proto::ObjectRemove gone;
    gone.id = {proto::ObjectKind::made, 2, 1};
    gone.reason = proto::RemoveReason::gone;
    sync.Receive(gone);
    Tick(sync, made + 400 * kMs, {BigLeever(), copy});
    const auto after = sync.Creates();
    CHECK(std::none_of(after.begin(), after.end(), [](const auto& c) { return !c.removed; }));
}

TEST_CASE("objects: a child named by its slot follows the maker that holds it, not the nearest (design-child-ids-0142 P1)") {
    using CoopObjects::GroupInput;
    using CoopObjects::GroupsOf;
    const proto::ObjectId near{proto::ObjectKind::placed, 0, 0x22};
    const proto::ObjectId little{proto::ObjectKind::made, 2, 5};
    const proto::ObjectId maker{proto::ObjectKind::placed, 0, 0x11};
    const std::vector<GroupInput> walk{{maker, "Enemy_Floormaster", {20.0f, 0.0f, 0.0f}},
                                       {near, "Enemy_Floormaster", {1.0f, 0.0f, 0.0f}},
                                       {little, "Enemy_Floormaster_Little", {0.0f, 0.0f, 0.0f}, maker}};
    const auto groups = GroupsOf(walk);
    const auto it = std::find_if(groups.begin(), groups.end(), [&](const auto& e) { return e.member == little; });
    REQUIRE(it != groups.end());
    CHECK(it->root == maker);
}

TEST_CASE("objects: boss copies publish their owner's life by Life component, ours never (enemy hearts P2)") {
    const std::string twinrova = "Enemy_DungeonBoss_Twinrova";
    Sync owner;
    Seen e = Enemy(0x100, 0x11, 12, 0.0f, twinrova);
    Tick(owner, 0, {e});
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1, 4);
    const auto samples = All<proto::ObjectSample>(Tick(owner, 10 * kMs, {e}));
    REQUIRE(samples.size() == 1);
    CHECK(owner.BossCopyLives().empty());  // (no player number: nothing is anyone's copy)

    Sync copy;
    Seen c = Enemy(0x200, 0x11, 12, 0.0f, twinrova);
    Tick(copy, 0, {c}, 2);
    Own(copy, id, 1, 4);
    Tick(copy, 1000 * kMs, {c}, 2);
    CHECK(copy.BossCopyLives().empty());  // a copy with no sample yet: no owner life, nothing (never a guess)
    proto::ObjectSample s = samples[0];
    s.player_number = 1;
    s.state.life = proto::ObjectLife{4, 12};
    s.state.time = {1100 * kMs, 1};
    copy.Receive(s);
    Tick(copy, 1110 * kMs, {c}, 2);
    CHECK(copy.BossCopyLives() == std::map<std::uint64_t, std::int32_t>{{0x200, 4}});
    // Hand-over: the boss turns ours (player 2): our own life from then on, not published.
    Own(copy, id, 2, 5);
    Tick(copy, 1120 * kMs, {c}, 2);
    CHECK(copy.BossCopyLives().empty());
}

TEST_CASE("objects: OwnerLives answers by component, a torn-free whole table, nothing once stale") {
    using CoopObjects::OwnerLives;
    auto lives = std::make_unique<OwnerLives>();
    CHECK_FALSE(lives->Of(0x10, 0));  // never published
    const std::vector<OwnerLives::Entry> two{{0x10, 7}, {0x20, 30}, {0, 99}};
    lives->Publish(two, 1000);
    CHECK(lives->Of(0x10, 1000) == 7);
    CHECK(lives->Of(0x20, 1500) == 30);
    CHECK_FALSE(lives->Of(0x30, 1000));
    CHECK_FALSE(lives->Of(0, 1000));
    CHECK(lives->Of(0x10, 1000 + OwnerLives::kStaleMs) == 7);
    CHECK_FALSE(lives->Of(0x10, 1001 + OwnerLives::kStaleMs));  // the walk stopped: the local read again
    lives->Publish(std::vector<OwnerLives::Entry>{{0x20, 25}}, 4000);  // 0x10 turned ours (or left)
    CHECK_FALSE(lives->Of(0x10, 4000));
    CHECK(lives->Of(0x20, 4000) == 25);
    std::vector<OwnerLives::Entry> many;
    for (std::uint64_t i = 1; i <= OwnerLives::kSlots + 5; ++i) many.push_back({i, static_cast<std::int32_t>(i)});
    lives->Publish(many, 5000);
    CHECK(lives->Of(OwnerLives::kSlots, 5000) == static_cast<std::int32_t>(OwnerLives::kSlots));
    CHECK_FALSE(lives->Of(OwnerLives::kSlots + 1, 5000));  // (a full table keeps the first kSlots)
}

TEST_CASE("objects: design-boss-owner-model-0144 P1c: a boss handed to us is put at its old owner's last place, once") {
    const std::string kBoss = "Enemy_DungeonBoss_Dodongo";
    const auto handed = [](const proto::ObjectId& id, float x) {
        proto::HandoverState h;
        h.player_number = 2;
        h.id = id;
        h.epoch = 1;
        h.state.position = proto::Vec3{x, 0.0f, 0.0f};
        h.state.rotation = proto::Quat{0, 0, 0, 1};
        return h;
    };
    for (const bool on : {true, false}) {
        CAPTURE(on);
        Sync sync;
        sync.SetTakeoverPlace(on);
        Tick(sync, 0, {Enemy(0x200, 0x11, 21, 0.0f, kBoss)});
        const proto::ObjectId id = *sync.IdOf(0x200);
        Own(sync, id, 2);
        Tick(sync, 100 * kMs, {Enemy(0x200, 0x11, 21, 0.3f, kBoss)});  // (drawn a copy delay behind)
        sync.Receive(handed(id, 1.5f));
        Own(sync, id, 1, 1);
        Tick(sync, 110 * kMs, {Enemy(0x200, 0x11, 21, 0.3f, kBoss)});
        std::vector<CoopObjects::PoseWrite> poses;
        sync.TakeTakeoverPlaces(110 * kMs, poses);
        if (!on) {
            CHECK(poses.empty());
            continue;
        }
        REQUIRE(poses.size() == 1);
        CHECK(poses[0].address == 0x200);
        CHECK(poses[0].position[0] == doctest::Approx(1.5f));
        CHECK(poses[0].rotation);
        poses.clear();
        sync.TakeTakeoverPlaces(120 * kMs, poses);
        CHECK(poses.empty());  // once
    }
    // Far from its copy (another floor, a warp): left where it stands. Not a boss: never put.
    Sync far;
    Tick(far, 0, {Enemy(0x200, 0x11, 21, 0.0f, kBoss), Enemy(0x300, 0x12, 4, 0.0f)});
    const proto::ObjectId boss = *far.IdOf(0x200);
    const proto::ObjectId baba = *far.IdOf(0x300);
    Own(far, boss, 2);
    Own(far, baba, 2);
    Tick(far, 100 * kMs, {Enemy(0x200, 0x11, 21, 0.0f, kBoss), Enemy(0x300, 0x12, 4, 0.0f)});
    far.Receive(handed(boss, 40.0f));
    far.Receive(handed(baba, 1.0f));
    Own(far, boss, 1, 1);
    Own(far, baba, 1, 1);
    Tick(far, 110 * kMs, {Enemy(0x200, 0x11, 21, 0.0f, kBoss), Enemy(0x300, 0x12, 4, 0.0f)});
    std::vector<CoopObjects::PoseWrite> poses;
    far.TakeTakeoverPlaces(110 * kMs, poses);
    CHECK(poses.empty());
}

TEST_CASE("objects: design-boss-owner-model-0144 P2: the owner's boss guard goes out with its next sample and its copy shows it late") {
    const std::string kBoss = "Enemy_DungeonBoss_BongoBongo";
    Sync owner;
    const auto seen = [&](bool closed) {
        Seen s = Enemy(0x200, 0x11, 21, 0.0f, kBoss);
        s.guard = closed ? static_cast<std::uint8_t>(proto::object_guard::takes_no_hit | proto::object_guard::bodies_no_hit) : std::uint8_t{0};
        return s;
    };
    Tick(owner, 0, {seen(false)});
    const proto::ObjectId id = *owner.IdOf(0x200);
    Own(owner, id, 1);
    Tick(owner, 50 * kMs, {seen(false)});
    // Closed: a sample at its next slot (not the still refresh's second), with the guard.
    const auto out = All<proto::ObjectSample>(Tick(owner, 110 * kMs, {seen(true)}));
    REQUIRE(out.size() == 1);
    REQUIRE(out[0].state.guard);
    CHECK(*out[0].state.guard == static_cast<std::uint8_t>(proto::object_guard::takes_no_hit | proto::object_guard::bodies_no_hit));
    // A copy: the owner's guard as late as its pose; ours: never held.
    Sync copy;
    Tick(copy, 0, {Enemy(0x300, 0x11, 21, 0.0f, kBoss)});
    const proto::ObjectId cid = *copy.IdOf(0x300);
    Own(copy, cid, 2);
    const auto sample = [&](std::uint64_t t, bool closed) {
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = cid;
        s.epoch = 0;
        s.state.time = {t, 0};
        s.state.position = proto::Vec3{0.0f, 0.0f, 0.0f};
        s.state.guard = closed ? static_cast<std::uint8_t>(proto::object_guard::takes_no_hit | proto::object_guard::bodies_no_hit) : std::uint8_t{0};
        copy.Receive(s);
    };
    sample(1000 * kMs, false);
    sample(1100 * kMs, true);
    Tick(copy, 1110 * kMs, {Enemy(0x300, 0x11, 21, 0.0f, kBoss)});
    const auto at = [&](std::uint64_t now) {
        std::vector<Sync::GuardWant> w;
        copy.Guards(now, w);
        REQUIRE(w.size() == 1);
        CHECK(w[0].address == 0x300);
        return w[0].closed;
    };
    CHECK_FALSE(at(1000 * kMs));                     // (shown before the change)
    CHECK(at(1100 * kMs + Sync::BehindUs(2) + 1));   // shown as late as its pose
    Own(copy, cid, 1, 1);
    Tick(copy, 1200 * kMs, {Enemy(0x300, 0x11, 21, 0.0f, kBoss)});
    CHECK_FALSE(at(2000 * kMs));  // ours now: let go
    // Not a boss: never listed.
    Sync plain;
    Tick(plain, 0, {Enemy(0x400, 0x12, 4, 0.0f)});
    std::vector<Sync::GuardWant> w;
    plain.Guards(0, w);
    CHECK(w.empty());
}

TEST_CASE("objects: B-OPEN: a hit their copy took while our boss was open is ours to take, its guard closed now") {
    const std::string kBoss = "Enemy_DungeonBoss_BongoBongo";
    Sync owner;
    const auto seen = [&](bool closed) {
        Seen s = Enemy(0x200, 0x11, 21, 0.0f, kBoss);
        s.guard = closed ? static_cast<std::uint8_t>(proto::object_guard::takes_no_hit) : std::uint8_t{0};
        return s;
    };
    Tick(owner, 0, {seen(true)});
    Own(owner, *owner.IdOf(0x200), 1);
    Tick(owner, 100 * kMs, {seen(true)});
    // Open from 500 ms to 800 ms (a short weak point), closed again after.
    Tick(owner, 500 * kMs, {seen(false)});
    Tick(owner, 800 * kMs, {seen(true)});
    REQUIRE(Sync::OpenWindowUs(2) >= 300 * kMs);
    // A hit P2's copy took 300 ms ago (at 700 ms, open there): taken, though closed now.
    CHECK(owner.OpenLately(0x200, 2, 1000 * kMs));
    // A stun is replayed kStunReplayUs after its DAMAGE came: its look back is that much longer.
    const std::uint64_t late = 800 * kMs + Sync::OpenWindowUs(2) + 100 * kMs;
    Tick(owner, late, {seen(true)});
    CHECK_FALSE(owner.OpenLately(0x200, 2, late));
    CHECK(owner.OpenLately(0x200, 2, late, Sync::kStunReplayUs));
    // Not read since the look back began: not trusted.
    CHECK_FALSE(owner.OpenLately(0x200, 2, late + 1600 * kMs, Sync::kStunReplayUs));
    // Long after it closed: still held (row 178).
    Tick(owner, 2500 * kMs, {seen(true)});
    CHECK_FALSE(owner.OpenLately(0x200, 2, 2500 * kMs));
    CHECK_FALSE(owner.OpenLately(0x999, 2, 1000 * kMs));  // not known: no
}

TEST_CASE("objects: B-OPEN: the guard history keeps changes for 1.5 s and the state at its start") {
    std::deque<std::pair<std::uint64_t, bool>> h;
    Sync::NoteOwnGuard(h, 0, false);
    Sync::NoteOwnGuard(h, 100 * kMs, false);  // no change: not kept twice
    CHECK(h.size() == 1);
    Sync::NoteOwnGuard(h, 200 * kMs, true);
    CHECK(Sync::OpenSince(h, 150 * kMs));      // open at 150 ms
    CHECK_FALSE(Sync::OpenSince(h, 250 * kMs));
    Sync::NoteOwnGuard(h, 3000 * kMs, true);
    CHECK(h.size() == 1);                       // the open read is gone; the closed one says the state since
    CHECK_FALSE(Sync::OpenSince(h, 2000 * kMs));
    CHECK_FALSE(Sync::OpenSince(h, 100 * kMs));  // older than anything kept: unknown, no
}

TEST_CASE("objects: fix-boss-copy-nonleader-0151: an owner's boss that is only invincible never holds its copy without contact") {
    // 0.15.0 (de1f8241b) held a copy no-hit (contact off, every body) whenever its owner's boss took no hit, an
    // invincibility included: Twinrova's sisters, Gohma, King Dodongo, Barinade, Phantom Ganon are invincible for most
    // of their fight and opened only by a contact (a reflected beam or ball, a seed, a bomb, a boomerang), so a
    // non-leader's game could not open any of them; only the leader could. Held only for the owner's bodies_no_hit.
    const std::string kBoss = "Enemy_DungeonBoss_Kotake";
    Sync copy;
    Tick(copy, 0, {Enemy(0x300, 0x11, 21, 0.0f, kBoss)});
    const proto::ObjectId cid = *copy.IdOf(0x300);
    Own(copy, cid, 2);
    const auto sample = [&](std::uint64_t t, std::uint8_t bits) {
        proto::ObjectSample s;
        s.player_number = 2;
        s.id = cid;
        s.epoch = 0;
        s.state.time = {t, 0};
        s.state.position = proto::Vec3{0.0f, 0.0f, 0.0f};
        s.state.guard = bits;
        copy.Receive(s);
    };
    const auto at = [&](std::uint64_t now) {
        std::vector<Sync::GuardWant> w;
        copy.Guards(now, w);
        REQUIRE(w.size() == 1);
        return w[0].closed;
    };
    sample(1000 * kMs, 0);
    // The owner's sister is invincible (her damage step refuses), her bodies keep contact: the copy is not held.
    sample(1100 * kMs, proto::object_guard::takes_no_hit);
    Tick(copy, 1110 * kMs, {Enemy(0x300, 0x11, 21, 0.0f, kBoss)});
    CHECK_FALSE(at(1100 * kMs + Sync::BehindUs(2) + 1));
    CHECK_FALSE(at(3000 * kMs));
    // Her own game turned every body's contact off: the copy follows.
    sample(3100 * kMs, static_cast<std::uint8_t>(proto::object_guard::takes_no_hit | proto::object_guard::bodies_no_hit));
    Tick(copy, 3110 * kMs, {Enemy(0x300, 0x11, 21, 0.0f, kBoss)});
    CHECK(at(3100 * kMs + Sync::BehindUs(2) + 1));
    // Contact back on, still invincible: let go.
    sample(3200 * kMs, proto::object_guard::takes_no_hit);
    Tick(copy, 3210 * kMs, {Enemy(0x300, 0x11, 21, 0.0f, kBoss)});
    CHECK_FALSE(at(3200 * kMs + Sync::BehindUs(2) + 1));
}

TEST_CASE("objects: T1: Twinrova's sisters at life 0 before the merge are no death, only the fused one's is") {
    constexpr std::array<std::string_view, 3> kTwinrova{"Enemy_DungeonBoss_Twinrova", "Enemy_DungeonBoss_Koume",
                                                        "Enemy_DungeonBoss_Kotake"};
    constexpr std::array<std::string_view, 2> kSisters{"Enemy_DungeonBoss_Koume", "Enemy_DungeonBoss_Kotake"};
    using CoopObjects::BossAliveKept;
    using CoopObjects::BossReadDead;
    Seen koume = Chest(0x960, 0);
    koume.name = "Enemy_DungeonBoss_Koume";
    koume.life = coop::protocol::ObjectLife{12, 12};
    Seen kotake = Chest(0x970, 0);
    kotake.name = "Enemy_DungeonBoss_Kotake";
    kotake.life = coop::protocol::ObjectLife{12, 12};
    CoopObjects::BossLives last;
    CoopObjects::NoteBossLives({koume, kotake}, last);
    CHECK(BossAliveKept({koume, kotake}, kTwinrova, last) == std::optional<bool>(true));
    // The last stage 1 hit: both sisters at 0 together, the fused Twinrova never read: between stages, alive.
    koume.life = coop::protocol::ObjectLife{0, 12};
    kotake.life = coop::protocol::ObjectLife{0, 12};
    CoopObjects::NoteBossLives({koume, kotake}, last);
    CHECK(BossAliveKept({koume, kotake}, kTwinrova, last) == std::optional<bool>(true));
    CHECK_FALSE(BossReadDead({koume, kotake}, kTwinrova, last));
    // The sisters' answer for row 361 (made) stays as it was: both at 0, no sister alive.
    CHECK(BossAliveKept({koume, kotake}, kSisters, last) == std::optional<bool>(false));
    // The sisters removed by the merge's flow: still alive, still no reading of a death.
    CoopObjects::NoteBossRemoved(0x960, last);
    CoopObjects::NoteBossRemoved(0x970, last);
    CHECK(BossAliveKept({}, kTwinrova, last) == std::optional<bool>(true));
    CHECK_FALSE(BossReadDead({}, kTwinrova, last));
    // The fused Twinrova made, with life: alive (on the walk and away).
    Seen twin = Chest(0x980, 0);
    twin.name = "Enemy_DungeonBoss_Twinrova";
    twin.life = coop::protocol::ObjectLife{24, 24};
    CoopObjects::NoteBossLives({twin}, last);
    CHECK(BossAliveKept({twin}, kTwinrova, last) == std::optional<bool>(true));
    CHECK(BossAliveKept({}, kTwinrova, last) == std::optional<bool>(true));
    CHECK_FALSE(BossReadDead({}, kTwinrova, last));
    // Row 361: she is the boss our game made, though no sister lives (asked so by the respawn only).
    CHECK(CoopObjects::BossMade({twin}, kSisters, kTwinrova, last) == std::optional<bool>(true));
    // Off the walk without a delete: no move in, but away, so her fight goes on. Deleted with life left: neither.
    CHECK(CoopObjects::BossMade({}, kSisters, kTwinrova, last) == std::optional<bool>(false));
    CHECK(CoopObjects::BossAway({}, kTwinrova, last));
    CoopObjects::BossLives deleted = last;
    CoopObjects::NoteBossRemoved(0x980, deleted);
    CHECK(CoopObjects::BossMade({}, kSisters, kTwinrova, deleted) == std::optional<bool>(false));
    // The fused Twinrova at 0: her death, on the walk and once she is gone.
    twin.life = coop::protocol::ObjectLife{0, 24};
    CoopObjects::NoteBossLives({twin}, last);
    CHECK(BossAliveKept({twin}, kTwinrova, last) == std::optional<bool>(false));
    CHECK(BossReadDead({twin}, kTwinrova, last));
    CHECK(CoopObjects::BossMade({twin}, kSisters, kTwinrova, last) == std::optional<bool>(false));
    CoopObjects::NoteBossRemoved(0x980, last);
    CHECK(BossAliveKept({}, kTwinrova, last) == std::optional<bool>(false));
    CHECK(BossReadDead({}, kTwinrova, last));
    // A save that beat her (nothing read this scene): dead for the pull, no reading of a death.
    const CoopObjects::BossLives none;
    CHECK(BossAliveKept({}, kTwinrova, none) == std::optional<bool>(false));
    CHECK_FALSE(BossReadDead({}, kTwinrova, none));
    CHECK(CoopObjects::BossMade({}, kSisters, kTwinrova, none) == std::optional<bool>(false));  // never made here
}

// design-deku-scrubs-231-0144: the Deku Tree's three brothers (Banc places, about 5 m apart) are one group under the
// lowest id (Three), no boss bit; every brother is flagged battle_manager (the server's puzzle_root), and unready
// while our Link is not in their fight (SetScrubsReady).
TEST_CASE("objects: deku-scrubs-231: the brothers are one group, flagged battle_manager, unready out of their fight") {
    using CoopObjects::GroupInput;
    const auto id = [](std::uint64_t v) { return proto::ObjectId{proto::ObjectKind::placed, 0, v}; };
    const proto::ObjectId two = id(0x927ab536d2e86500ull);
    const proto::ObjectId three = id(0x079a5f22c7ad91c1ull);
    const proto::ObjectId one = id(0x9b04ae25f50c7fcaull);
    const std::vector<GroupInput> walk{{two, "Enemy_Scrub_Deku_Brothers", {-29.002f, 53.0f, 41.155f}},
                                       {three, "Enemy_Scrub_Deku_Brothers", {-33.994f, 53.0f, 39.575f}},
                                       {one, "Enemy_Scrub_Deku_Brothers", {-23.719f, 52.967f, 39.959f}}};
    const auto g = CoopObjects::GroupsOf(walk);
    REQUIRE(g.size() == 2);
    CHECK(g[0] == proto::ObjectGroupEntry{two, three, 0});
    CHECK(g[1] == proto::ObjectGroupEntry{one, three, 0});

    for (const bool ready : {true, false}) {
        CAPTURE(ready);
        Sync sync;
        sync.SetScrubsReady(ready);
        const Step step = Tick(sync, 0, {Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Scrub_Deku_Brothers"),
                                         Enemy(0x200, 0x22, 2, 5.0f, "Enemy_Keese")});
        const auto presents = All<proto::ObjectPresent>(step);
        REQUIRE_FALSE(presents.empty());
        bool brother = false;
        bool keese = false;
        for (const auto& p : presents) {
            for (const auto& o : p.objects) {
                const bool bm = (o.flags & proto::object_presence::battle_manager) != 0;
                const bool un = (o.flags & proto::object_presence::unready) != 0;
                if (o.id == *sync.IdOf(0x100)) {
                    brother = true;
                    CHECK(bm);
                    CHECK(un == !ready);
                } else if (o.id == *sync.IdOf(0x200)) {
                    keese = true;
                    CHECK_FALSE(bm);  // a plain enemy: never
                    CHECK_FALSE(un);
                }
            }
        }
        CHECK(brother);
        CHECK(keese);
    }
}

// design-deku-scrubs-231-0144: each game's room graph deletes its own brothers (the solve, a reload): a brother of
// ours our game deleted beside our Link is not gone for the others (no OBJECT_REMOVE), as the kAreaDeleted kinds.
TEST_CASE("objects: deku-scrubs-231: a brother our game deleted sends no OBJECT_REMOVE") {
    Sync sync;
    sync.SetDeleteEvents(true);
    sync.SetPlayer(proto::Vec3{3.0f, 0.0f, 0.0f});
    Tick(sync, 0, {Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Scrub_Deku_Brothers")});
    const proto::ObjectId bid = *sync.IdOf(0x100);
    Own(sync, bid, 1, 3);
    Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 2, 0.0f, "Enemy_Scrub_Deku_Brothers")});
    sync.GameDeleted(0x100, 20 * kMs);
    Tick(sync, 40 * kMs, {});
    CHECK(sync.LeftCount() == 0);
    const Step step = Tick(sync, 40 * kMs + Sync::kLeftWaitUs, {});
    CHECK(All<proto::ObjectRemove>(step).empty());
}

TEST_CASE("objects: design-boss-softlocks-0144 P3: a throne knuckle's partner dead in this visit, our Link near") {
    using CoopObjects::ThroneColour;
    using CoopObjects::ThronePartnerColour;
    CHECK(ThroneColour("Enemy_IronKnuckle_Black") == "Black");
    CHECK(ThroneColour("Enemy_IronKnuckle_White") == "White");
    CHECK(ThronePartnerColour("Enemy_IronKnuckle_Black") == "White");
    CHECK(ThronePartnerColour("Enemy_IronKnuckle_White") == "Black");
    CHECK(ThroneColour("Enemy_IronKnuckle_Silver").empty());  // (Spirit Temple: no partner)
    CHECK(ThroneColour("Enemy_MiddleBoss_IronKnuckle_Nabooru").empty());
    CHECK(ThroneColour("Enemy_IronKnuckle_Black_Dictionary").empty());
    CHECK(ThronePartnerColour("Enemy_Stalchild").empty());
    // Room 24's thrones, 8 m apart: Black 0x100, White 0x200, ours (self 1).
    const auto walk = [](std::int32_t black_life, bool black_here = true) {
        std::vector<Seen> w;
        if (black_here) w.push_back(Enemy(0x100, 0x11, black_life, 0.0f, "Enemy_IronKnuckle_Black"));
        w.push_back(Enemy(0x200, 0x12, 30, 8.0f, "Enemy_IronKnuckle_White"));
        return w;
    };
    {  // the Black killed by our own hit here: read alive, then 0, then gone
        Sync s;
        s.SetPlayer(coop::protocol::Vec3{4.0f, 0.0f, 0.0f});
        Tick(s, 0, walk(30));
        Own(s, *s.IdOf(0x100), 1, 1);
        Own(s, *s.IdOf(0x200), 1, 1);
        Tick(s, 100 * kMs, walk(30));
        CHECK_FALSE(s.ThronePartnerDead(0x200));  // (alive: its own Sit stands it up)
        Tick(s, 200 * kMs, walk(0));
        auto p = s.ThronePartnerDead(0x200);
        REQUIRE(p);
        CHECK(p->found);
        CHECK(p->life == 0);
        CHECK_FALSE(s.ThronePartnerDead(0x100));  // (the dead one: its partner lives)
        for (std::uint64_t i = 3; i < 10; ++i) {
            Tick(s, i * 100 * kMs, walk(0, false));  // its body gone (the case that sits for good)
        }
        p = s.ThronePartnerDead(0x200);
        REQUIRE(p);
        CHECK_FALSE(p->found);
        // Our Link out of the room: nothing.
        s.SetPlayer(coop::protocol::Vec3{60.0f, 0.0f, 0.0f});
        CHECK_FALSE(s.ThronePartnerDead(0x200));
        s.SetPlayer(std::nullopt);
        CHECK_FALSE(s.ThronePartnerDead(0x200));
        // A new scene forgets it.
        s.SetPlayer(coop::protocol::Vec3{4.0f, 0.0f, 0.0f});
        Tick(s, 2000 * kMs, walk(0, false), 1, "OtherScene");
        Tick(s, 2100 * kMs, walk(0, false), 1, "OtherScene");
        CHECK_FALSE(s.ThronePartnerDead(0x200));
    }
    {  // the Black owned by player 2, its owner's dead ObjectRemove (the death in another game; a joiner's kill list)
        Sync s;
        s.SetPlayer(coop::protocol::Vec3{4.0f, 0.0f, 0.0f});
        Tick(s, 0, walk(30));
        const proto::ObjectId black = *s.IdOf(0x100);
        Own(s, black, 2, 1);
        Own(s, *s.IdOf(0x200), 1, 1);
        Tick(s, 100 * kMs, walk(30));
        CHECK_FALSE(s.ThronePartnerDead(0x200));
        s.Receive(proto::ObjectRemove{2, black, 1, proto::RemoveReason::dead, {}});
        Tick(s, 200 * kMs, walk(30));  // (applied in this Tick, after its throne note: the next one has it)
        Tick(s, 300 * kMs, walk(30));
        CHECK(s.ThronePartnerDead(0x200));
    }
    {  // the Black unloaded alive (left the walk, no death read): never a death
        Sync s;
        s.SetPlayer(coop::protocol::Vec3{4.0f, 0.0f, 0.0f});
        Tick(s, 0, walk(30));
        Own(s, *s.IdOf(0x100), 1, 1);
        Own(s, *s.IdOf(0x200), 1, 1);
        for (std::uint64_t i = 1; i < 10; ++i) {
            Tick(s, i * 100 * kMs, walk(30, false));
        }
        CHECK_FALSE(s.ThronePartnerDead(0x200));
    }
    {  // a lone Silver: never
        Sync s;
        s.SetPlayer(coop::protocol::Vec3{0.0f, 0.0f, 0.0f});
        Tick(s, 0, {Enemy(0x300, 0x13, 30, 1.0f, "Enemy_IronKnuckle_Silver")});
        CHECK_FALSE(s.ThronePartnerDead(0x300));
    }
}

// build-enemy-copy-asleep-0145: the boss feeder's awake-from-state (CoopBossNative::CopyAwake): only state 4 (present)
// is updated by our game; 3 (made and kept) and 6 (asleep, ~25 m or more from our Link) are not; not read: awake.
TEST_CASE("objects: build-enemy-copy-asleep: a copy is awake only in actor state 4 (or not read)") {
    CHECK(CoopBossNative::CopyAwake(4u));
    CHECK_FALSE(CoopBossNative::CopyAwake(6u));
    CHECK_FALSE(CoopBossNative::CopyAwake(3u));
    CHECK_FALSE(CoopBossNative::CopyAwake(0u));
    CHECK(CoopBossNative::CopyAwake(std::nullopt));
}

// build-enemy-copy-awake-p0a-0145 (design-enemy-copy-awake-0145 phase 0a): the feeder's read of why a copy sleeps
// (actor +0x30 low 10 bits, +0x4a8, its placement's +0x98 and +0x80) and the asleep line's words for it.
TEST_CASE("objects: build-enemy-copy-awake p0a: the asleep line says the sleep reasons, range bits and placement") {
    std::map<std::uint64_t, std::uint64_t> mem{{0x1000 + 0x30, 0x0000c008}, {0x1000 + 0x4a8, 0x308},
                                               {0x1000 + 0x3d8, 0x9000},    {0x9000 + 0x98, 0x40},
                                               {0x9000 + 0x80, 0x7700}};
    const auto get32 = [&](std::uint64_t a) -> std::optional<std::uint32_t> {
        const auto it = mem.find(a);
        return it == mem.end() ? std::nullopt : std::optional<std::uint32_t>(static_cast<std::uint32_t>(it->second));
    };
    const auto get64 = [&](std::uint64_t a) -> std::optional<std::uint64_t> {
        const auto it = mem.find(a);
        return it == mem.end() ? std::nullopt : std::optional<std::uint64_t>(it->second);
    };
    const CoopBossNative::SleepRead s = CoopBossNative::ReadSleep(0x1000, get32, get64);
    CHECK(s.mask == 0x008u);  // (bit 15 above the 10 reason bits is not a reason)
    CHECK(CoopBossNative::AsleepHow(6u, s, 41.2f) ==
          "state 6, word +0x30 0x0000c008, sleep mask 0x008 (reasons 3), range bits 0x308 (actor +0x4a8), placement "
          "flags 0x00000040 (+0x98), group object yes ([+0x3d8]+0x80), 41 m from our Link");
    mem[0x1000 + 0x30] = (1u << 7) | (1u << 9);
    mem[0x9000 + 0x80] = 0;
    CHECK(CoopBossNative::AsleepHow(6u, CoopBossNative::ReadSleep(0x1000, get32, get64), std::nullopt) ==
          "state 6, word +0x30 0x00000280, sleep mask 0x280 (reasons 7, 9), range bits 0x308 (actor +0x4a8), "
          "placement flags 0x00000040 (+0x98), group object no ([+0x3d8]+0x80)");
    mem.erase(0x1000 + 0x3d8);  // no placement: its parts not known
    mem[0x1000 + 0x30] = 0;
    CHECK(CoopBossNative::AsleepHow(6u, CoopBossNative::ReadSleep(0x1000, get32, get64), 30.0f) ==
          "state 6, word +0x30 0x00000000, sleep mask 0x000 (no reason), range bits 0x308 (actor +0x4a8), placement "
          "flags not known (+0x98), group object not known ([+0x3d8]+0x80), 30 m from our Link");
    // Not read (an owner's entry, solo): only the state and the distance, as before.
    CHECK(CoopBossNative::AsleepHow(6u, {}, 41.0f) == "state 6, 41 m from our Link");
}

// build-enemy-copy-awake-p0c-0145 (design-enemy-copy-awake-0145 phase 0c): the words of a copy present (state 4) and
// not updated, from fixed reads: the whole +0x30 word (bits above the 10 reasons kept), the LOD flags of the component
// at table +0xb0 (p2; p0c read the BSA's +0xc4: the wrong word), the request tree its caller read, and its animation.
TEST_CASE("objects: build-enemy-copy-awake p0c: the present-not-updated words from fixed reads") {
    std::map<std::uint64_t, std::uint64_t> mem{{0x1000 + 0x30, 0x00010000}, {0x1000 + 0x4a8, 0x200},
                                               {0x1000 + 0x3d8, 0x9000},    {0x9000 + 0x98, 0x400040},
                                               {0x9000 + 0x80, 0x7700}};
    const auto get32 = [&](std::uint64_t a) -> std::optional<std::uint32_t> {
        const auto it = mem.find(a);
        return it == mem.end() ? std::nullopt : std::optional<std::uint32_t>(static_cast<std::uint32_t>(it->second));
    };
    const auto get64 = [&](std::uint64_t a) -> std::optional<std::uint64_t> {
        const auto it = mem.find(a);
        return it == mem.end() ? std::nullopt : std::optional<std::uint64_t>(it->second);
    };
    CoopBossNative::SleepRead s = CoopBossNative::ReadSleep(0x1000, get32, get64);
    CHECK(s.word == 0x00010000u);
    CHECK(s.mask == 0u);
    CHECK_FALSE(s.lod_flags);  // (no component table: not read)
    CHECK_FALSE(s.requests);   // (read by the line's caller)
    // The Life kept line's words (no component table read).
    CHECK(CoopBossNative::PresentHow(4u, s, 36.4f, "CeilingWait") ==
          "state 4, word +0x30 0x00010000, sleep mask 0x000 (no reason), range bits 0x200 (actor +0x4a8), placement "
          "flags 0x00400040 (+0x98), group object yes ([+0x3d8]+0x80), 36 m from our Link, animation 'CeilingWait'");
    // build-enemy-copy-awake-p2-0145: the LOD flags from the component at table +0xb0 (+0xc4, u16; the BSA at table
    // +0x188 is not read), and the requests the caller read; no animation read, no Link.
    mem[0x1000 + 0x270] = 0x5000;   // the component table
    mem[0x5000 + 0x188] = 0x6000;   // (the BSA: its +0xc4 is not the word)
    mem[0x6000 + 0xc4] = 0x0000;
    mem[0x5000 + 0xb0] = 0x7000;    // the LOD component
    mem[0x7000 + 0xc4] = 0xdead0116;  // (u16: the high half is the next field)
    s = CoopBossNative::ReadSleep(0x1000, get32, get64);
    REQUIRE(s.lod_flags);
    CHECK(*s.lod_flags == 0x0116);
    s.requests = "248e9a85:00000201 69eb5887:0002e040";
    CHECK(CoopBossNative::PresentHow(4u, s, std::nullopt, "") ==
          "state 4, word +0x30 0x00010000, sleep mask 0x000 (no reason), range bits 0x200 (actor +0x4a8), placement "
          "flags 0x00400040 (+0x98), group object yes ([+0x3d8]+0x80), LOD flags 0x0116 ([+0x270]+0xb0 +0xc4), "
          "requests 248e9a85:00000201 69eb5887:0002e040, animation not known");
    s.requests = std::string();  // (an empty tree)
    CHECK(CoopBossNative::PresentHow(4u, s, std::nullopt, "").find("requests none") != std::string::npos);
    // Nothing read: the state and the animation only.
    CHECK(CoopBossNative::PresentHow(4u, {}, std::nullopt, "Walk") == "state 4, animation 'Walk'");
}

TEST_CASE("fix-trial-p2-kills-count-0144: a run enemy another game owns and kills is the run's kill, once, and dead here") {
    const std::string kind = "Enemy_BabyDodongo";
    Sync host;
    host.SetRogueRun(true, 0);
    const std::uint64_t none = 0;
    Tick(host, 0, {}, 1);
    host.ShareMade(0x100, kind);
    Tick(host, 5 * kMs, {Enemy(0x100, none, 3, 0.0f, kind)}, 1);
    const auto id = host.IdOf(0x100);
    REQUIRE(id);
    CHECK(host.TakeRogueDeaths().empty());
    Own(host, *id, 2);  // (the chase rule handed it to player 2)
    host.Receive(OwnerSample(*id, 2, 10 * kMs, 0.0f, 0, "Die"));
    Tick(host, 15 * kMs, {Enemy(0x100, none, 3, 0.0f, kind)}, 1);  // (our copy has not taken the kill yet)
    const auto deaths = host.TakeRogueDeaths();
    REQUIRE(deaths.size() == 1);
    CHECK(deaths[0].id == *id);
    CHECK(host.RogueDeathSaidAt(0x100));
    host.Receive(Dead(*id, 2));  // (its word again, or a later remove: never a second kill)
    Tick(host, 20 * kMs, {}, 1);
    Tick(host, 25 * kMs, {}, 1);
    Tick(host, 30 * kMs, {}, 1);
    CHECK(host.TakeRogueDeaths().empty());
}

TEST_CASE("fix-trial-p2-kills-count-0144: a run enemy handed back at life 0 is the run's kill though our game reads it alive") {
    const std::string kind = "Enemy_BabyDodongo";
    Sync host;
    host.SetRogueRun(true, 0);
    const std::uint64_t none = 0;
    Tick(host, 0, {}, 1);
    host.ShareMade(0x100, kind);
    Tick(host, 5 * kMs, {Enemy(0x100, none, 3, 0.0f, kind)}, 1);
    const auto id = host.IdOf(0x100);
    REQUIRE(id);
    Own(host, *id, 2, 1);
    Own(host, *id, 1, 2);  // (back to us)
    host.Receive(Handed(*id, 0, 3, 2));  // (killed in player 2's game as it came back)
    Tick(host, 10 * kMs, {Enemy(0x100, none, 3, 0.0f, kind)}, 1);
    const auto deaths = host.TakeRogueDeaths();
    REQUIRE(deaths.size() == 1);
    CHECK(deaths[0].id == *id);
    CHECK(host.RogueDeathSaidAt(0x100));
}

TEST_CASE("fix-trial-p2-kills-count-0144: no run, no rogue id: an owner's life 0 counts nothing") {
    const std::string kind = "Enemy_BabyDodongo";
    Sync host;
    const std::uint64_t none = 0;
    Tick(host, 0, {}, 1);
    Tick(host, 5 * kMs, {Enemy(0x100, 0x11, 3, 0.0f, kind)}, 1);
    const auto id = host.IdOf(0x100);
    REQUIRE(id);
    Own(host, *id, 2);
    host.Receive(OwnerSample(*id, 2, 10 * kMs, 0.0f, 0, "Die"));
    Tick(host, 15 * kMs, {Enemy(0x100, none, 3, 0.0f, kind)}, 1);
    CHECK(host.TakeRogueDeaths().empty());
    CHECK_FALSE(host.RogueDeathSaidAt(0x100));
}

TEST_CASE("objects: fix-area-ability-unshared-enemy-0152: an enemy out of the share is nobody else's: our conditions start here") {
    namespace ro = CoopRogueItemsOwner;
    const std::string skull = "Enemy_SkullKid";
    const std::uint8_t boomerang = 9;
    const auto hit = [&](const std::string& kind) {
        Seen s = Enemy(0x200, 0x11, 10, 0.0f, kind);
        s.own_hit = true;
        s.hit_cause = boomerang;
        return s;
    };
    Sync copy;
    CHECK(copy.Copies(0).empty());
    Tick(copy, 0, {Enemy(0x200, 0x11, 10, 0.0f, skull)}, 2);
    const proto::ObjectId id = *copy.IdOf(0x200);
    CHECK(copy.Copies(0).empty());   // listed, no owner known
    Own(copy, id, 1);
    Tick(copy, 10 * kMs, {Enemy(0x200, 0x11, 10, 0.0f, skull)}, 2);
    CHECK(copy.Copies(10 * kMs) == std::set<std::uint64_t>{0x200});   // another player's: asked
    ro::Clear();
    Tick(copy, 20 * kMs, {hit(skull)}, 2);
    CHECK_FALSE(ro::Pending());      // (its owner's game rolls our item's row)

    // Its owner's game has another enemy there: out of the share.
    proto::ObjectSample s = EnemySample(id, 100 * kMs, "SpikeDisappear", 1.0f);
    s.player_number = 1;
    s.state.actor = proto::ActorKind("Enemy_Spike");
    copy.Receive(s);
    Tick(copy, 110 * kMs, {Enemy(0x200, 0x11, 10, 0.0f, skull)}, 2);
    REQUIRE_FALSE(copy.IdOf(0x200));
    CHECK(copy.OtherKindHere(Enemy(0x200, 0x11, 10, 0.0f, skull)));   // (the room clears count it as ours)
    CHECK_FALSE(copy.OtherKindHere(Enemy(0x300, 0x12, 10, 0.0f, skull)));
    CHECK(copy.Owned().empty());     // not in our owned list,
    CHECK(copy.Copies(110 * kMs).empty());   // and not another player's either
    CHECK_FALSE(copy.SendAreaCond(0x200, 1));
    Tick(copy, 120 * kMs, {hit(skull)}, 2);
    const auto due = ro::Take(0);    // our item hit's row is rolled by our own game
    REQUIRE(due.size() == 1);
    CHECK(due[0].actor == 0x200);
    CHECK(due[0].cause == boomerang);
    CHECK(due[0].ours);

    // Ours: rolled here once, as before.
    Sync owner;
    Tick(owner, 0, {Enemy(0x200, 0x11, 10, 0.0f, skull)}, 1);
    Own(owner, id, 1);
    Tick(owner, 10 * kMs, {Enemy(0x200, 0x11, 10, 0.0f, skull)}, 1);
    CHECK(owner.Ours(0x200) == std::optional<bool>(true));
    CHECK(owner.Copies(10 * kMs).empty());
    Tick(owner, 20 * kMs, {hit(skull)}, 1);
    CHECK(ro::Take(0).size() == 1);
    ro::Clear();

    // AreaStart asks only for another player's copy; everything else starts here.
    std::ifstream f(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii" / "hook" / "coop_rogue_items_game.cpp",
                    std::ios::binary);
    const std::string src((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    CHECK(src.find("if (!s.solo && CoopObjects::IsAnothersEnemy(actor)) {") != std::string::npos);
}

TEST_CASE("objects: an area ability on a copy asks its owner's game for the condition, once (design-cool-abilities-owner-request-0152)") {
    namespace ro = CoopRogueItemsOwner;
    for (const auto& [type, cause] : {std::pair{0, proto::DamageCause::area_burn}, std::pair{1, proto::DamageCause::area_freeze},
                                      std::pair{6, proto::DamageCause::area_stun}}) {
        CAPTURE(type);
        CHECK(proto::area_cause(type) == cause);
        CHECK(proto::area_cond_type(static_cast<std::uint8_t>(cause)) == type);
        Sync copy, owner;
        Tick(copy, 0, {Enemy(0x200, 0x11, 12, 0.0f)}, 2);
        Tick(owner, 0, {Enemy(0x100, 0x11, 12, 0.0f)}, 1);
        const proto::ObjectId id = *copy.IdOf(0x200);
        REQUIRE(owner.IdOf(0x100) == id);
        Own(copy, id, 1, 3);
        Own(owner, id, 1, 3);
        Tick(copy, 10 * kMs, {Enemy(0x200, 0x11, 12, 0.0f)}, 2);
        Tick(owner, 10 * kMs, {Enemy(0x100, 0x11, 12, 0.0f)}, 1);
        CHECK(copy.SendAreaCond(0x200, type));
        CHECK_FALSE(copy.SendAreaCond(0x999, type));   // (not in the walk)
        CHECK_FALSE(copy.SendAreaCond(0x200, 2));      // (no area condition)
        const auto sent = All<proto::Damage>(Tick(copy, 20 * kMs, {Enemy(0x200, 0x11, 12, 0.0f)}, 2));
        REQUIRE(sent.size() == 1);
        CHECK(sent[0].id == id);
        CHECK(sent[0].epoch == 3);
        CHECK(sent[0].amount == 0);
        CHECK(sent[0].cause == static_cast<std::uint8_t>(cause));
        CHECK_FALSE(sent[0].hit_record);
        CHECK(All<proto::Damage>(Tick(copy, 30 * kMs, {Enemy(0x200, 0x11, 12, 0.0f)}, 2)).empty());
        // our own enemy: nothing to ask
        CHECK(owner.SendAreaCond(0x100, type));
        CHECK(All<proto::Damage>(Tick(owner, 20 * kMs, {Enemy(0x100, 0x11, 12, 0.0f)}, 1)).empty());

        ro::Clear();
        proto::Damage in = sent[0];
        in.player_number = 1;   // (our own, passed back: nothing)
        owner.Receive(in);
        Tick(owner, 30 * kMs, {Enemy(0x100, 0x11, 12, 0.0f)}, 1);
        CHECK_FALSE(ro::Pending());
        in.player_number = 2;
        in.id.value ^= 0x5555;    // (an object we do not know)
        owner.Receive(in);
        Tick(owner, 40 * kMs, {Enemy(0x100, 0x11, 12, 0.0f)}, 1);
        CHECK_FALSE(ro::Pending());
        in.id = id;
        owner.Receive(in);
        const auto step = Tick(owner, 50 * kMs, {Enemy(0x100, 0x11, 12, 0.0f)}, 1);
        CHECK(step.writes.empty());   // (no hit, no stun)
        const auto due = ro::Take(0);
        REQUIRE(due.size() == 1);
        CHECK(due[0].area == type);
        CHECK(due[0].player == 2);
        CHECK(due[0].actor == 0x100);
    }
}

// ---- fix-kill-credit-sent-once-0153: a kill that is another player's is owed until their game has it ----

namespace {

// The game of the player a kill is owed to: coop_form_copies_game.cpp's rules, its counter a number.
struct KillTaker {
    CoopKillOwed::Taken taken;
    int counter = 0;
    bool in_play = true;
    void Get(const proto::KillCredit&) {
        if (!in_play) return;
        ++counter;
        taken.Counted(kBoss);
    }
    std::optional<proto::KillOwed> Get(const proto::KillOwed& owed) {
        if (!in_play || !taken.Take(owed, [&] { ++counter; return true; })) return std::nullopt;
        return proto::KillOwed{2, 1, owed.stream, owed.seq, true, owed.enemy};
    }
    static constexpr const char* kBoss = "Enemy_MiddleBoss_IronKnuckle_Nabooru";
};

struct KillOwer {
    CoopKillOwed::Ledger ledger{77};
    Sync sync;
    KillOwer() {
        ledger.Session({{2, "Zelda"}}, 5);
        sync.credit_kills = true;
        sync.credit_self = [](const std::string&) {};
        sync.owe_kill = [this](const proto::KillCredit& c) { return ledger.Note(c, true, 0); };
    }
    // Player 2 lands the last hit on our kept-dead boss: the KILL_CREDIT and the KILL_OWED right after it.
    std::pair<proto::KillCredit, proto::KillOwed> Kill() {
        Tick(sync, 0, {Enemy(0x100, 0x11, 3, 0.0f, KillTaker::kBoss)});
        const proto::ObjectId id = *sync.IdOf(0x100);
        Own(sync, id, 1);
        sync.Receive(Hit(id, 2, 5));
        const auto step = Tick(sync, 10 * kMs, {Enemy(0x100, 0x11, 3, 0.0f, KillTaker::kBoss)});
        for (std::size_t i = 0; i + 1 < step.send.size(); ++i) {
            const auto* credit = std::get_if<proto::KillCredit>(&step.send[i]);
            const auto* owed = std::get_if<proto::KillOwed>(&step.send[i + 1]);
            if (credit && owed) return {*credit, *owed};
        }
        FAIL("no KILL_CREDIT with its KILL_OWED right after it");
        return {};
    }
};

}  // namespace

TEST_CASE("kill owed: a shared kill whose first messages are lost is counted once after the player's rejoin") {
    KillOwer a;
    KillTaker b;
    a.Kill();  // both lost with the link
    CHECK(b.counter == 0);
    a.ledger.Session({{3, "Saria"}}, 5);  // B timed out
    CHECK(a.ledger.Due(1'000'000).empty());  // waited for, however long
    a.ledger.Session({{3, "Saria"}, {4, "Zelda"}}, 5);  // back, with another number
    auto due = a.ledger.Due(1'000'001);
    REQUIRE(due.size() == 1);
    CHECK(due[0].to == 4);
    b.in_play = false;  // its game was started again: still at the title
    CHECK_FALSE(b.Get(due[0]));
    CHECK(b.counter == 0);
    b.in_play = true;
    due = a.ledger.Due(1'005'001);
    REQUIRE(due.size() == 1);
    const auto answer = b.Get(due[0]);
    REQUIRE(answer);
    CHECK(b.counter == 1);
    CHECK(b.Get(due[0]));  // the answer was lost: asked again, answered again, not counted again
    CHECK(b.counter == 1);
    CHECK(a.ledger.Settled(*answer));
    CHECK(a.ledger.Size() == 0);
    CHECK(a.ledger.Due(9'000'000).empty());
}

TEST_CASE("kill owed: whichever of the two messages come, and however often, the kill counts once") {
    for (const bool credit_comes : {true, false}) {
        for (const bool first_comes : {true, false}) {
            CAPTURE(credit_comes);
            CAPTURE(first_comes);
            KillOwer a;
            KillTaker b;
            const auto [credit, owed] = a.Kill();
            if (credit_comes) b.Get(credit);
            if (first_comes) b.Get(owed);
            const auto again = a.ledger.Due(CoopKillOwed::Ledger::kAgainMs);
            REQUIRE(again.size() == 1);
            CHECK(again[0] == owed);
            CHECK(b.Get(again[0]));
            CHECK(b.counter == 1);
        }
    }
}

TEST_CASE("kill owed: two kills of one kind, the first lost, are two") {
    CoopKillOwed::Ledger a(77);
    a.Session({{2, "Zelda"}}, 5);
    KillTaker b;
    const proto::KillCredit credit{0, 2, KillTaker::kBoss};
    const auto first = a.Note(credit, false, 0);
    const auto second = a.Note(credit, false, 0);
    REQUIRE(first);
    REQUIRE(second);
    b.Get(credit);  // the second kill's; the first's again comes between the two
    b.Get(*first);
    b.Get(*second);
    CHECK(b.counter == 2);
}

TEST_CASE("kill owed: waits grow to a minute, a rename is followed, another room owes nothing, a full list keeps bosses") {
    using CoopKillOwed::Ledger;
    Ledger a(77);
    const proto::KillCredit credit{0, 2, "Enemy_Stalchild"};
    CHECK_FALSE(a.Note(credit, false, 0));  // nobody we know
    a.Session({{2, "Zelda"}}, 5);
    CHECK(a.Note(credit, false, 0));
    std::vector<std::uint64_t> sent;
    for (std::uint64_t ms = 0; ms <= 200'000; ms += 1'000) {
        if (!a.Due(ms).empty()) sent.push_back(ms);
    }
    CHECK(sent == std::vector<std::uint64_t>{5'000, 10'000, 20'000, 40'000, 80'000, 140'000, 200'000});
    a.Renamed("Zelda", "Sheik");
    a.Session({{2, "Sheik"}}, 5);
    CHECK(a.Due(260'000).size() == 1);
    CHECK_FALSE(a.Settled(proto::KillOwed{2, 1, 78, 1, true, "Enemy_Stalchild"}));  // another game run's
    a.Session({{2, "Sheik"}}, 0);  // the room not known yet, just after a rejoin
    CHECK(a.Size() == 1);
    a.Session({{2, "Sheik"}}, 6);
    CHECK(a.Size() == 0);

    CHECK(a.Note(credit, true, 0));  // a boss
    for (std::size_t i = 0; i < Ledger::kMost + 5; ++i) a.Note(credit, false, 0);
    CHECK(a.Size() == Ledger::kMost);
    CHECK(a.Due(5'000).front().seq == 2);  // the boss's (the second kill noted) is still owed
}

TEST_CASE("kill owed: with the forms off no kill is owed and nothing goes again") {
    KillOwer a;
    KillTaker b;
    a.ledger.Forms(false);
    Tick(a.sync, 0, {Enemy(0x100, 0x11, 3, 0.0f, KillTaker::kBoss)});
    const proto::ObjectId id = *a.sync.IdOf(0x100);
    Own(a.sync, id, 1);
    a.sync.Receive(Hit(id, 2, 5));
    const auto step = Tick(a.sync, 10 * kMs, {Enemy(0x100, 0x11, 3, 0.0f, KillTaker::kBoss)});
    int credits = 0, owed = 0;
    for (const auto& m : step.send) {
        credits += std::holds_alternative<proto::KillCredit>(m) ? 1 : 0;
        owed += std::holds_alternative<proto::KillOwed>(m) ? 1 : 0;
    }
    CHECK(credits == 1);  // as before
    CHECK(owed == 0);
    CHECK(a.ledger.Size() == 0);
    CHECK(a.ledger.Due(9'000'000).empty());

    a.ledger.Forms(true);  // the host turns them on: only the kills from now on are owed
    CHECK(a.ledger.Due(9'000'000).empty());
    CHECK(a.ledger.Note(proto::KillCredit{0, 2, KillTaker::kBoss}, true, 9'000'000));
    a.ledger.Forms(false);  // our own rejoin: off until the host's settings are here again
    CHECK(a.ledger.Due(9'005'000).empty());
    a.ledger.Forms(true);
    const auto due = a.ledger.Due(9'006'000);
    REQUIRE(due.size() == 1);
    CHECK(b.Get(due[0]));
    CHECK(b.counter == 1);
}

TEST_CASE("kill owed: a kill nobody answers for is dropped after five full waits, a boss's is kept") {
    using CoopKillOwed::Ledger;
    Ledger a(77);
    a.Session({{2, "Zelda"}}, 5);
    CHECK(a.Note({0, 2, "Enemy_Stalchild"}, false, 0));
    CHECK(a.Note({0, 2, KillTaker::kBoss}, true, 0));
    std::vector<std::uint64_t> sent, boss;
    for (std::uint64_t ms = 0; ms <= 500'000; ms += 1'000) {
        for (const auto& k : a.Due(ms)) (k.seq == 1 ? sent : boss).push_back(ms);
    }
    CHECK(sent == std::vector<std::uint64_t>{5'000, 10'000, 20'000, 40'000, 80'000, 140'000, 200'000, 260'000, 320'000});
    CHECK(boss.back() == 500'000);
    CHECK(a.Size() == 1);

    // A player who is away is waited for, and back again the waits start over.
    Ledger c(78);
    c.Session({{2, "Zelda"}, {3, "Saria"}}, 5);
    CHECK(c.Note({0, 2, "Enemy_Stalchild"}, false, 0));
    for (std::uint64_t ms = 0; ms <= 330'000; ms += 1'000) c.Due(ms);
    c.Session({{3, "Saria"}}, 5);
    CHECK(c.Due(900'000).empty());
    CHECK(c.Size() == 1);
    c.Session({{2, "Zelda"}, {3, "Saria"}}, 5);
    CHECK(c.Due(900'001).size() == 1);
}

TEST_CASE("fix-copy-end-boss-made-0153: every event-appear boss is made only while a body of it is on the walk") {
    for (const CoopBoss::Room& room : CoopBoss::Rooms()) {
        const auto bodies = CoopBoss::AppearBodies(room);
        if (bodies.empty()) continue;  // Gohma: placed
        CAPTURE(room.scene);
        CoopObjects::BossLives last;
        std::vector<Seen> walk;
        for (std::size_t i = 0; i < bodies.size(); ++i) {
            Seen s = Chest(0x900 + i * 0x100, 0);
            s.name = std::string(bodies[i]);
            s.life = coop::protocol::ObjectLife{15, 42};
            walk.push_back(s);
        }
        CHECK(CoopObjects::BossMade({}, bodies, last) == std::optional<bool>(false));
        CoopObjects::NoteBossLives(walk, last);
        CHECK(CoopObjects::BossMade(walk, bodies, last) == std::optional<bool>(true));
        CHECK_FALSE(CoopObjects::BossAway(walk, bodies, last));
        // Off the walk, never deleted (a room change): alive and away, but no boss to come in to.
        CHECK(CoopObjects::BossAliveKept({}, bodies, last) == std::optional<bool>(true));
        CHECK(CoopObjects::BossMade({}, bodies, last) == std::optional<bool>(false));
        CHECK(CoopObjects::BossAway({}, bodies, last));
        // Our Link out of the room meanwhile (NEXT2-206's second entry): the room's own ask is not refused by it. The
        // death rules read him as before.
        CoopObjects::NoteBossesLeft(walk, bodies, last);  // (still on the walk: nothing)
        CHECK(CoopObjects::BossAway({}, bodies, last));
        CoopObjects::NoteBossesLeft({}, bodies, last);
        CHECK_FALSE(CoopObjects::BossAway({}, bodies, last));
        CHECK(CoopObjects::BossAliveKept({}, bodies, last) == std::optional<bool>(true));
        CoopObjects::NoteBossLives(walk, last);  // (made again: a new reading)
        CHECK(CoopObjects::BossMade(walk, bodies, last) == std::optional<bool>(true));
        CHECK(CoopObjects::BossAway({}, bodies, last));
        // Its life unread on the walk: unknown, as before.
        for (Seen& s : walk) s.life.reset();
        CHECK_FALSE(CoopObjects::BossMade(walk, bodies, last).has_value());
    }
}

// fix-boss-core-hookshot-0152 (coop_hook_pull.h): a boss or part the hookshot draws, hooked by a player who does not own it.
TEST_CASE("objects: fix-boss-core-hookshot-0152: our hook draws a boss copy, and its owner's goes with it and takes the hit there") {
    const proto::HitRecord rec = StunRecord();
    for (const char* name : {"Enemy_DungeonBoss_Morpha", "Enemy_MiddleBoss_FlareDancer"}) {
        CAPTURE(name);
        Sync copy;
        copy.SetHurt(true);
        const Seen c = Enemy(0x200, 0x11, 20, 0.0f, name);
        Tick(copy, 0, {c}, 1);
        const proto::ObjectId id = *copy.IdOf(0x200);
        Own(copy, id, 2, 4);
        Tick(copy, 50 * kMs, {c}, 1);
        const proto::Vec3 home = c.position;
        const proto::Vec3 mid{home[0] + 3.0f, home[1] + 1.0f, home[2]};
        const proto::Vec3 end{home[0] + 8.0f, home[1] + 1.0f, home[2]};
        // No hook of ours: placed as ever, whatever its Liftable says; and one it cannot bind.
        CHECK_FALSE(copy.NoteHook(0x200, false, 3u, mid, home, 60 * kMs));
        CHECK_FALSE(copy.NoteHook(0x200, true, 0u, mid, home, 60 * kMs));
        CHECK_FALSE(copy.NoteHook(0x200, true, std::nullopt, mid, home, 60 * kMs));
        CHECK_FALSE(copy.HookActive(0x200, 60 * kMs));
        // The hook's hit, then its hold: no stun of its own goes out.
        Seen hit = c;
        hit.own_hit = true;
        hit.boss_hit_ours = true;
        hit.hit_record = rec;
        CHECK(All<proto::Damage>(Tick(copy, 100 * kMs, {hit})).empty());
        CHECK(copy.NoteHook(0x200, true, 3u, mid, home, 110 * kMs));
        std::vector<proto::Damage> said = All<proto::Damage>(Tick(copy, 120 * kMs, {c}));
        REQUIRE(said.size() == 1);
        CHECK(said[0].cause == static_cast<std::uint8_t>(proto::DamageCause::hook_pull));
        CHECK(said[0].position == mid);
        CHECK(said[0].amount == 0);
        CHECK_FALSE(said[0].hit_record);
        const proto::Damage pull = said[0];
        CHECK(copy.NoteHook(0x200, true, 3u, mid, home, 130 * kMs));  // (said 20 times a second)
        CHECK(All<proto::Damage>(Tick(copy, 215 * kMs, {c})).empty());
        CHECK(copy.NoteHook(0x200, false, 7u, end, home, 230 * kMs));  // let go, falling
        said = All<proto::Damage>(Tick(copy, 235 * kMs, {c}));
        REQUIRE(said.size() == 1);
        CHECK(copy.NoteHook(0x200, false, 0u, end, home, 250 * kMs));
        said = All<proto::Damage>(Tick(copy, 260 * kMs, {c}));
        REQUIRE(said.size() == 1);
        CHECK(said[0].cause == static_cast<std::uint8_t>(proto::DamageCause::hook_drop));
        CHECK(said[0].position == end);
        CHECK(said[0].hit_record == std::optional(rec));
        const proto::Damage drop = said[0];
        // It stays there until its owner's is near, then follows it again.
        CHECK(copy.NoteHook(0x200, false, 0u, end, home, 300 * kMs));
        CHECK_FALSE(copy.NoteHook(0x200, false, 0u, end, end, 350 * kMs));
        CHECK_FALSE(copy.HookActive(0x200, 350 * kMs));

        // The owner (player 1 here; the hooker is player 2).
        for (const bool stun_first : {false, true}) {
            CAPTURE(stun_first);
            Sync owner;
            owner.SetHurt(true);
            const Seen e = Enemy(0x100, 0x11, 20, 0.0f, name);
            Tick(owner, 0, {e}, 1);
            const proto::ObjectId oid = *owner.IdOf(0x100);
            Own(owner, oid, 1, 4);
            const auto send = [&](proto::Damage d) {
                d.id = oid;
                d.player_number = 2;
                owner.Receive(d);
            };
            std::vector<CoopObjects::PoseWrite> places;
            owner.TakePullPlaces(500 * kMs, places);
            CHECK(places.empty());
            if (stun_first) {
                proto::Damage stun;
                stun.hit_record = rec;
                send(stun);
                Tick(owner, 500 * kMs, {e});
            }
            send(pull);
            CHECK(StunWrites(Tick(owner, 510 * kMs, {e})).empty());
            owner.TakePullPlaces(515 * kMs, places);
            REQUIRE(places.size() == 1);
            CHECK(places[0].address == 0x100);
            CHECK(places[0].still);
            CHECK(places[0].position[0] > home[0]);
            CHECK(places[0].position[0] < mid[0]);
            CHECK(StunWrites(Tick(owner, 850 * kMs, {e})).empty());  // (the stun said first is this same hit)
            send(drop);
            const auto writes = StunWrites(Tick(owner, 860 * kMs, {e}));
            REQUIRE(writes.size() == 1);
            CHECK(writes[0].hookshot);
            CHECK(writes[0].drawn);
            CHECK(writes[0].hurt == 0);
            CHECK(writes[0].hit_at == std::optional(end));
            places.clear();
            owner.TakePullPlaces(870 * kMs, places);
            REQUIRE(places.size() == 1);
            CHECK(places[0].position == end);
            places.clear();
            owner.TakePullPlaces(1000 * kMs, places);  // its own game's again
            CHECK(places.empty());
            CHECK(StunWrites(Tick(owner, 1300 * kMs, {e})).empty());  // (one hit)
        }
    }
}

TEST_CASE("objects: fix-boss-core-hookshot-0152: a pull ends when the hooker goes, the owner changes or the place is wrong") {
    const Seen e = Enemy(0x100, 0x11, 20, 0.0f, "Enemy_DungeonBoss_Morpha");
    Sync owner;
    owner.SetHurt(true);
    Tick(owner, 0, {e}, 1);
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1, 4);
    const auto send = [&](std::uint8_t from, float x, proto::DamageCause cause) {
        proto::Damage d;
        d.id = id;
        d.epoch = 4;
        d.player_number = from;
        d.cause = static_cast<std::uint8_t>(cause);
        d.position = {e.position[0] + x, e.position[1], e.position[2]};
        owner.Receive(d);
    };
    const auto placed = [&](std::uint64_t at) {
        std::vector<CoopObjects::PoseWrite> places;
        owner.TakePullPlaces(at, places);
        return places.size();
    };
    send(2, 500.0f, proto::DamageCause::hook_pull);  // too far
    Tick(owner, 100 * kMs, {e});
    CHECK(placed(110 * kMs) == 0);
    send(2, 4.0f, proto::DamageCause::hook_pull);
    Tick(owner, 200 * kMs, {e});
    CHECK(placed(210 * kMs) == 1);
    send(3, 9.0f, proto::DamageCause::hook_drop);  // another player's meanwhile
    CHECK(StunWrites(Tick(owner, 220 * kMs, {e})).empty());
    CHECK(placed(230 * kMs) == 1);
    CHECK(placed(900 * kMs) == 0);  // no word any more: the hooker left
    send(3, 4.0f, proto::DamageCause::hook_pull);
    Tick(owner, 1000 * kMs, {e});
    CHECK(placed(1010 * kMs) == 1);
    Own(owner, id, 2, 5);
    Tick(owner, 1020 * kMs, {e});
    CHECK(placed(1030 * kMs) == 0);
    // Now a copy here: a hold that never ends is let go, once.
    int kept = 0;
    std::size_t drops = 0;
    for (std::uint64_t t = 2000; t < 9000; t += 20) {
        kept += owner.NoteHook(0x100, true, 3u, {30.0f, 0.0f, 0.0f}, e.position, t * kMs) ? 1 : 0;
        for (const auto& d : All<proto::Damage>(Tick(owner, t * kMs, {e}))) {
            drops += d.cause == static_cast<std::uint8_t>(proto::DamageCause::hook_drop) ? 1u : 0u;
        }
    }
    CHECK(drops == 1);
    CHECK(kept < 300);
    // Ours again: nothing of the hook's is kept.
    Own(owner, id, 1, 6);
    Tick(owner, 9100 * kMs, {e});
    CHECK_FALSE(owner.NoteHook(0x100, true, 3u, {30.0f, 0.0f, 0.0f}, e.position, 9110 * kMs));
}

namespace {
// Player 1's enemy or pot that player 2 (us) makes a copy of: announced at 1 ms, asked of the game only at 10 s (all
// slots busy till then).
std::uint64_t LateCopy(Sync& guest, const proto::ObjectId& id, const std::string& kind) {
    Tick(guest, 0, {}, 2);
    proto::ObjectSpawn s;
    s.player_number = 1;
    s.id = id;
    s.actor = kind;
    s.state.position = proto::Vec3{1.0f, 0.0f, 0.0f};
    guest.Receive(s);
    Tick(guest, 1 * kMs, {}, 2);
    REQUIRE(guest.Creates().size() == 1);
    const std::uint64_t key = guest.Creates()[0].key;
    guest.SetBeingMade({key}, {key});
    Tick(guest, 9'000 * kMs, {}, 2);
    return key;
}
}  // namespace

TEST_CASE("fix-dead-copy-made-again-0152: a copy made long after its announce is that enemy, and dead it stays dead") {
    std::string kind = "Enemy_BabyDodongo";
    SUBCASE("a kind only a boss makes elsewhere") {}
    SUBCASE("a run-time spawn") { kind = "Enemy_Tektite_Red"; }
    SUBCASE("a hatchling") { kind = "Enemy_Gohma_Larva"; }
    CAPTURE(kind);
    bool queued = false;
    std::uint8_t owner = 1;
    SUBCASE("asked") {}
    SUBCASE("the director's last word was still: queued") { queued = true; }
    SUBCASE("ours by its death") { owner = 2; }
    const proto::ObjectId id{proto::ObjectKind::made, 1, 5};
    Sync guest;
    const std::uint64_t key = LateCopy(guest, id, kind);
    guest.SetBeingMade({key}, queued ? std::set<std::uint64_t>{key} : std::set<std::uint64_t>{});
    // On our walk before the director's bind: neither ours, nor shared, nor deleted.
    const auto early = Tick(guest, 10'000 * kMs, {Enemy(0x300, 0, 2, 1.0f, kind)}, 2);
    CHECK_FALSE(guest.IdOf(0x300));
    CHECK(All<proto::ObjectSpawn>(early).empty());
    CHECK(guest.Removes().empty());
    guest.SetBeingMade({});
    guest.Bind({{key, 0x300}});
    Tick(guest, 10'005 * kMs, {Enemy(0x300, 0, 2, 1.0f, kind)}, 2);
    REQUIRE(guest.IdOf(0x300));
    CHECK(*guest.IdOf(0x300) == id);
    Own(guest, id, owner, 1);
    Tick(guest, 10'010 * kMs, {Enemy(0x300, 0, 2, 1.0f, kind)}, 2);
    std::uint8_t remakes = 0;
    int life = 0;
    SUBCASE("it dies here before its owner's word") {}
    SUBCASE("it only vanished: its owner's lives, so it is made again") {
        if (owner == 1) {
            remakes = 3;
            life = 2;
        }
    }
    Tick(guest, 10'015 * kMs, {Enemy(0x300, 0, life, 1.0f, kind)}, 2);
    guest.Bind({});
    for (std::uint64_t i = 4; i <= 8; ++i) Tick(guest, (10'000 + i * 5) * kMs, {}, 2);
    for (const auto& c : guest.Creates()) {
        CHECK(c.key == key);
        CHECK((c.removed ? 0 : c.remakes) == remakes);
    }
    CHECK((remakes == 0 || guest.Creates().size() == 1));
}

TEST_CASE("fix-dead-copy-made-again-0152: our own actor is ours once no copy of that kind is being made there") {
    const std::string kind = "Enemy_BabyDodongo";
    Sync guest;
    const std::uint64_t key = LateCopy(guest, {proto::ObjectKind::made, 1, 5}, kind);
    guest.SetBeingMade({key});
    float x = 1.0f;
    SUBCASE("given up") { guest.SetBeingMade({}); }
    SUBCASE("being made, but far from it") { x = 9.0f; }
    Tick(guest, 10'000 * kMs, {Enemy(0x400, 0, 2, x, kind)}, 2);
    CHECK(guest.IdOf(0x400));
}

// fix-ganon-tail-arm-phase-0153: an arm of Ganon's broken in one player's game is said to his owner, which breaks it for
// everyone and plays that hit; the owner's game asked (TakePartsIn) decides.
TEST_CASE("objects: Ganon's arm broken on a copy is said to his owner, again each second until it is broken there") {
    namespace P = CoopGanonParts;
    Sync copy;
    copy.SetHurt(true);
    const Seen c = Enemy(0x200, 0x11, 2, 0.0f, std::string(P::kBody));
    Tick(copy, 0, {c}, 1);
    const proto::ObjectId id = *copy.IdOf(0x200);
    Own(copy, id, 2, 4);
    Tick(copy, 50 * kMs, {c}, 1);  // (the owner news is applied after this walk)
    CHECK(All<proto::Damage>(Tick(copy, 100 * kMs, {c})).empty());
    copy.SetBrokenParts(0x200, P::kRightHand);
    const auto said = All<proto::Damage>(Tick(copy, 150 * kMs, {c}));
    REQUIRE(said.size() == 1);
    CHECK(said[0].id == id);
    CHECK(said[0].epoch == 4);
    CHECK(said[0].amount == 0);
    REQUIRE(said[0].hit_record);
    CHECK(P::ClaimOf(P::kBody, *said[0].hit_record) == P::kRightHand);
    CHECK(Said(copy, "his right arm broke here, said to P2"));
    // Not every walk; the other arm at once; the first again after a second.
    copy.SetBrokenParts(0x200, P::kRightHand | P::kLeftHand);
    const auto other = All<proto::Damage>(Tick(copy, 200 * kMs, {c}));
    REQUIRE(other.size() == 1);
    CHECK(P::ClaimOf(P::kBody, *other[0].hit_record) == P::kLeftHand);
    copy.SetBrokenParts(0x200, P::kRightHand);
    CHECK(All<proto::Damage>(Tick(copy, 1160 * kMs, {c})).size() == 1);
    CHECK(All<proto::Damage>(Tick(copy, 2500 * kMs, {c})).empty());  // (broken there by now: nothing set)
    // Our own Ganon: nobody to say it to.
    Own(copy, id, 1, 5);
    Tick(copy, 2600 * kMs, {c}, 1);
    copy.SetBrokenParts(0x200, P::kLeftHand);
    CHECK(All<proto::Damage>(Tick(copy, 4000 * kMs, {c})).empty());
}

TEST_CASE("objects: our player's hits on Ganon's arm are said to his owner once, with what they took") {
    namespace P = CoopGanonParts;
    Sync copy, owner;
    const Seen c = Enemy(0x200, 0x11, 2, 0.0f, std::string(P::kBody));
    const Seen e = Enemy(0x100, 0x11, 2, 0.0f, std::string(P::kBody));
    Tick(copy, 0, {c}, 1);
    Tick(owner, 0, {e}, 1);
    const proto::ObjectId id = *copy.IdOf(0x200);
    Own(copy, id, 2, 4);
    Own(owner, id, 1, 4);
    Tick(copy, 50 * kMs, {c}, 1);
    Tick(owner, 50 * kMs, {e});
    copy.AddArmCut(0x200, {P::kLeftHand, 5, 2});
    auto said = All<proto::Damage>(Tick(copy, 100 * kMs, {c}));
    REQUIRE(said.size() == 1);
    CHECK(said[0].amount == 0);
    CHECK(All<proto::Damage>(Tick(copy, 150 * kMs, {c})).empty());
    said[0].player_number = 2;
    owner.Receive(said[0]);
    Tick(owner, 150 * kMs, {e});
    const auto in = owner.TakePartsIn();
    REQUIRE(in.size() == 1);
    CHECK(in[0].address == 0x100);
    CHECK(in[0].player == 2);
    CHECK(in[0].cut.part == P::kLeftHand);
    CHECK(in[0].cut.loss == 5);
    CHECK(in[0].cut.heals == 2);
    CHECK(owner.TakePartsIn().empty());
}

TEST_CASE("objects: another player's broken arm on our Ganon is handed over once, and its hit played once") {
    namespace P = CoopGanonParts;
    Sync owner;
    owner.SetHurt(true);
    const Seen e = Enemy(0x100, 0x11, 2, 0.0f, std::string(P::kBody));
    Tick(owner, 0, {e}, 1);
    const proto::ObjectId id = *owner.IdOf(0x100);
    Own(owner, id, 1, 4);
    Tick(owner, 50 * kMs, {e});
    proto::Damage d;
    d.id = id;
    d.epoch = 4;
    d.amount = 0;
    d.player_number = 2;
    d.hit_record = P::Claim(P::kLeftHand);
    owner.Receive(d);
    CHECK(StunWrites(Tick(owner, 100 * kMs, {e})).empty());
    const std::vector<Sync::PartIn> in = owner.TakePartsIn();
    REQUIRE(in.size() == 1);
    CHECK(in[0].address == 0x100);
    CHECK(in[0].part == P::kLeftHand);
    CHECK(in[0].player == 2);
    CHECK(owner.TakePartsIn().empty());
    // Refused there (another phase, broken already): no hit of it.
    CHECK(StunWrites(Tick(owner, 600 * kMs, {e})).empty());
    // Taken: the hit goes on at the next walk, and the same hit's own stun after it is dropped.
    owner.ReplayPart(in[0], 650 * kMs);
    proto::Damage stun = d;
    stun.hit_record = StunRecord();
    owner.Receive(stun);
    const auto writes = StunWrites(Tick(owner, 700 * kMs, {e}));
    REQUIRE(writes.size() == 1);
    CHECK(writes[0].hitter == 2);
    CHECK(writes[0].hurt == 0);
    REQUIRE(writes[0].record);
    CHECK(*writes[0].record == P::Claim(P::kLeftHand));
    CHECK(StunWrites(Tick(owner, 1100 * kMs, {e})).empty());
}
