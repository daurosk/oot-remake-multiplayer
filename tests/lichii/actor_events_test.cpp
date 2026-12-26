// Tests for the game's actor events on Hookshot (lichii/hook/coop_actor_events.h).
#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include "coop_actor_events.h"

using CoopActorEvents::Event;
using CoopActorEvents::Kind;
using CoopActorEvents::Ring;

namespace {
Event Make(Kind k, std::uint64_t a, std::uint64_t b) {
    Event e;
    e.kind = k;
    e.a = a;
    e.b = b;
    return e;
}
} // namespace

TEST_CASE("actor events: drained in push order, each once") {
    static Ring ring;  // (big: not on the stack)
    ring.Push(Make(Kind::Create, 0x100, 0x200));
    ring.Push(Make(Kind::Delete, 0x300, 1));
    ring.Push(Make(Kind::Damage, 0x400, 0xfffffffeu));
    std::size_t lost = 9;
    auto got = ring.Drain(&lost);
    REQUIRE(got.size() == 3);
    CHECK(lost == 0);
    CHECK(got[0].kind == Kind::Create);
    CHECK(got[0].b == 0x200);
    CHECK(got[1].kind == Kind::Delete);
    CHECK(got[1].a == 0x300);
    CHECK(got[2].kind == Kind::Damage);
    CHECK(CoopActorEvents::Amount(got[2].b) == -2);
    CHECK(ring.Drain().empty());
    CHECK(ring.Pushed() == 3);
}

TEST_CASE("actor events: more than the ring holds between two drains counts the oldest as lost") {
    static Ring ring;
    const std::size_t n = Ring::kSlots + 10;
    for (std::size_t i = 0; i < n; ++i) {
        ring.Push(Make(Kind::Damage, i, 1));
    }
    std::size_t lost = 0;
    auto got = ring.Drain(&lost);
    CHECK(got.size() == Ring::kSlots);
    CHECK(lost == 10);
    CHECK(got.front().a == 10);
    CHECK(got.back().a == n - 1);
}

TEST_CASE("actor events: a new boot forgets what was pushed before") {
    static Ring ring;
    ring.Push(Make(Kind::Delete, 1, 0));
    ring.Forget();
    CHECK(ring.Drain().empty());
    ring.Push(Make(Kind::Delete, 2, 0));
    auto got = ring.Drain();
    REQUIRE(got.size() == 1);
    CHECK(got[0].a == 2);
}

TEST_CASE("actor events: several game threads push at once, nothing is torn") {
    static Ring ring;
    constexpr int kThreads = 4;
    constexpr int kEach = 500;  // (4 x 500 < kSlots: none lost)
    std::vector<std::thread> threads;
    for (int t = 0; t < kThreads; ++t) {
        threads.emplace_back([t] {
            for (int i = 0; i < kEach; ++i) {
                const std::uint64_t v = (static_cast<std::uint64_t>(t) << 32) | static_cast<std::uint64_t>(i);
                ring.Push(Make(Kind::Damage, v, v ^ 0xabcdefu));
            }
        });
    }
    for (auto& th : threads) {
        th.join();
    }
    std::size_t lost = 0;
    auto got = ring.Drain(&lost);
    CHECK(lost == 0);
    CHECK(got.size() == static_cast<std::size_t>(kThreads * kEach));
    for (const auto& e : got) {
        CHECK(e.b == (e.a ^ 0xabcdefu));
    }
}

TEST_CASE("actor events: a hit given goes in through the next Life step once, and the game's own is reported") {
    static Ring ring;
    static CoopActorEvents::LifeTable table;
    CHECK(CoopActorEvents::Step(ring, table, 0x500, 0) == 0);  // (nothing given, no hit)
    CHECK(ring.Drain().empty());
    CHECK(table.Give(0x500, 3));
    CHECK(table.Give(0x500, 2));
    CHECK(table.Pending(0x500) == 5);
    // The game's own hit of 1 is pushed; the step takes 1 + 5.
    CHECK(CoopActorEvents::Step(ring, table, 0x500, 1) == 6);
    auto got = ring.Drain();
    REQUIRE(got.size() == 1);
    CHECK(got[0].kind == Kind::Damage);
    CHECK(CoopActorEvents::Amount(got[0].b) == 1);
    CHECK(CoopActorEvents::Step(ring, table, 0x500, 0) == 0);  // (taken once)
    CHECK(table.Take(0x600) == 0);
    CHECK_FALSE(table.Give(0, 1));
    table.Clear();
    CHECK(table.Pending(0x500) == 0);
}

TEST_CASE("actor events: a judged give is told to its step once, only an owner's death passes the life stops") {
    static Ring ring;
    static CoopActorEvents::LifeTable table;
    bool judged = true;
    CHECK(CoopActorEvents::Step(ring, table, 0x700, 0, &judged) == 0);
    CHECK_FALSE(judged);
    // Another player's hit on our own enemy: ours to judge.
    CHECK(table.Give(0x700, 4));
    CHECK(CoopActorEvents::Step(ring, table, 0x700, 0, &judged) == 4);
    CHECK_FALSE(judged);
    // The owner's life for its copy (judged there), with a hit of ours in the same frame: told, then cleared.
    CHECK(table.Give(0x700, 3, true));
    CHECK(table.Give(0x700, 2));
    CHECK(CoopActorEvents::Step(ring, table, 0x700, 1, &judged) == 6);
    CHECK(judged);
    CHECK(CoopActorEvents::Step(ring, table, 0x700, 1, &judged) == 1);
    CHECK_FALSE(judged);
    ring.Drain();
    // Gohma's copy at 21 with her own stop at 1: the owner's death (21) goes past it; anything less, or ours, not.
    using CoopActorEvents::PassStops;
    CHECK(PassStops(21, 21, true, false));
    CHECK(PassStops(21, 21, false, true));   // a copy boss whose death has begun (or whose owner's died)
    CHECK(PassStops(30, 21, true, false));
    CHECK_FALSE(PassStops(20, 21, true, true));  // not a death: her stops stay hers
    CHECK_FALSE(PassStops(21, 21, false, false)); // our own game's hit: judged here, stops and all
    CHECK_FALSE(PassStops(1, 0, true, true));     // (already dead)
    // fix-boss-life-late-parts-0152: the owner's life for a copy passes them short of a death (Volvagia's stop at 20).
    CHECK(PassStops(9, 20, true, false, true));
    CHECK_FALSE(PassStops(0, 20, true, false, true));
    CHECK_FALSE(PassStops(1, 0, true, false, true));
    CoopActorEvents::LifeTable gives;
    bool owners = false;
    REQUIRE(gives.Give(0x5000, 9, true, CoopActorEvents::kNoHitId, nullptr, true));
    CHECK(gives.Take(0x5000, nullptr, CoopActorEvents::kNoHitId, nullptr, &owners) == 9);
    CHECK(owners);
    REQUIRE(gives.Give(0x5000, 2, true));  // (said per give: the next one is not the owner's)
    CHECK(gives.Take(0x5000, nullptr, CoopActorEvents::kNoHitId, nullptr, &owners) == 2);
    CHECK_FALSE(owners);
    REQUIRE(gives.Give(0x5000, 3, true, 0x1005, nullptr, true));  // tied to a replay that did not land
    CHECK(gives.Take(0x5000, nullptr, 0x1004, nullptr, &owners) == 3);
    CHECK(owners);
    REQUIRE(gives.Give(0x5000, 3, true, 0x1006, nullptr, true));  // it landed: dropped, nothing of the owner's
    CHECK(gives.Take(0x5000, nullptr, 0x1006, nullptr, &owners) == 0);
    CHECK_FALSE(owners);
    table.Give(0x700, 5, true);
    table.Clear();
    CHECK(CoopActorEvents::Step(ring, table, 0x700, 0, &judged) == 0);
    CHECK_FALSE(judged);
}

TEST_CASE("actor events: a fall given in place of a replay its damage step never took is taken once, never twice") {
    static Ring ring;
    static CoopActorEvents::LifeTable table;
    using CoopActorEvents::kNoHitId;
    using CoopActorEvents::HitIdReached;
    using CoopActorEvents::WithdrawReplay;
    // Hit ids only grow; none read or none of ours: not reached.
    CHECK(HitIdReached(0x1000, 0x1000));
    CHECK(HitIdReached(0x1002, 0x1000));
    CHECK_FALSE(HitIdReached(0x0ffe, 0x1000));
    CHECK_FALSE(HitIdReached(kNoHitId, 0x1000));
    CHECK_FALSE(HitIdReached(0x1000, kNoHitId));
    // enemy-late-kill: the Deku Baba's copy. Our replay 0x1000 waits; its hit id stays 0xffffffff. The owner's
    // death (3) is given tied to the replay and the next Life step takes it, judged, and names the replay.
    bool judged = false;
    std::uint32_t withdraw = 0;
    CHECK(table.Give(0x900, 3, true, 0x1000));
    CHECK(table.Pending(0x900) == 3);
    CHECK(CoopActorEvents::Step(ring, table, 0x900, 0, &judged, kNoHitId, &withdraw) == 3);
    CHECK(judged);
    CHECK(withdraw == 0x1000);
    CHECK(CoopActorEvents::Step(ring, table, 0x900, 0, &judged, kNoHitId, &withdraw) == 0);  // (once)
    CHECK(withdraw == kNoHitId);
    // The replay still waiting is withdrawn: by the Replayer's own table (it is our last write and not taken,
    // replay-handle-0122: no id of ours in the record), with the game's record present and the whole record the
    // one we wrote (its Fingerprint, Replayer::Print; review-b213-1: an attack id alone repeats). A later write of
    // ours, one taken, no record waiting, or another record (a game hit, even with the same attack id): not.
    constexpr std::uint64_t kRec = 0x9e3779b97f4a7c15ull;
    CHECK(WithdrawReplay(0x1000, 0x1000, kNoHitId, 1, kRec, kRec));
    CHECK(WithdrawReplay(0x1000, 0x1000, 0x0ffe, 1, kRec, kRec));       // (an older replay taken)
    // fix-copy-asleep-hit-doubled-0144: a later write of ours waits (a new replay of the same fall, written after
    // the give was tied): withdrawn too, or the wake's damage step takes it as a second fall (0x101e / 0x101f).
    CHECK(WithdrawReplay(0x1000, 0x1002, kNoHitId, 1, kRec, kRec));
    CHECK(WithdrawReplay(0x101e, 0x101f, kNoHitId, 1, kRec, kRec));
    CHECK_FALSE(WithdrawReplay(0x1002, 0x1000, kNoHitId, 1, kRec, kRec));  // our last write older than the tied id
    CHECK_FALSE(WithdrawReplay(0x101e, 0x101f, 0x101e, 1, kRec, kRec));    // the tied one taken
    CHECK_FALSE(WithdrawReplay(0x101e, 0x101f, kNoHitId, 1, kRec ^ 1, kRec));  // the game's own record waits
    CHECK_FALSE(WithdrawReplay(0x1000, 0x1000, 0x1000, 1, kRec, kRec));    // taken
    CHECK_FALSE(WithdrawReplay(0x1000, 0x1000, kNoHitId, 0, kRec, kRec));  // nothing waits
    CHECK_FALSE(WithdrawReplay(0x1000, 0x1000, kNoHitId, 1, kRec ^ 1, kRec));  // the game's own record waits
    CHECK_FALSE(WithdrawReplay(kNoHitId, kNoHitId, kNoHitId, 1, kRec, kRec));
    // The replay landed after all (the damage step took it this frame: the id reached it, its hit dealt the fall):
    // the tied give is dropped, a plain give with it is still taken.
    CHECK(table.Give(0x900, 2, true, 0x1002));
    CHECK(table.Give(0x900, 1));
    CHECK(CoopActorEvents::Step(ring, table, 0x900, 2, &judged, 0x1002, &withdraw) == 3);
    CHECK_FALSE(judged);  // (the judged part was dropped)
    CHECK(withdraw == kNoHitId);
    CHECK(table.Pending(0x900) == 0);
    ring.Drain();
    // Taken back on our own thread (stale): all of it, tied or not, so the fall can be given again.
    CHECK(table.Give(0x900, 2, true, 0x1004));
    CHECK(table.Give(0x900, 1));
    CHECK(table.Take(0x900) == 3);
    CHECK(table.Pending(0x900) == 0);
    table.Give(0x900, 2, true, 0x1004);
    table.Clear();
    CHECK(CoopActorEvents::Step(ring, table, 0x900, 0, &judged, kNoHitId, &withdraw) == 0);
    CHECK(withdraw == kNoHitId);
}

TEST_CASE("actor events: a create keeps its name") {
    Event e;
    e.SetName("Shootable_DekuSeed");
    CHECK(e.Name() == "Shootable_DekuSeed");
    e.SetName(std::string(40, 'x'));
    CHECK(e.Name().size() == 31);
}

TEST_CASE("actor events: a create's flags (our own call, refused) come through the ring") {
    CoopActorEvents::Ring ring;
    Event e;
    e.kind = CoopActorEvents::Kind::Create;
    e.flags = CoopActorEvents::kOwn;
    ring.Push(e);
    e.flags = CoopActorEvents::kStopped;
    e.SetName("Octorok_Bullet");
    ring.Push(e);
    const auto out = ring.Drain();
    REQUIRE(out.size() == 2);
    CHECK(out[0].flags == CoopActorEvents::kOwn);
    CHECK(out[1].flags == CoopActorEvents::kStopped);
    CHECK(out[1].Name() == "Octorok_Bullet");
}

TEST_CASE("actor events: a create inside a call that runs a copy's own game code is the game's, not ours (#189)") {
    CHECK_FALSE(CoopActorEvents::Ours(false, false));  // the game's own
    CHECK(CoopActorEvents::Ours(true, false));         // a copy or a remove we asked
    // The owner's shoot action put into a copy: the copy's own shot is judged (stopped), the owner's comes.
    CHECK_FALSE(CoopActorEvents::Ours(true, true));
}

TEST_CASE("boss-die-0116: a death kept past its revive stays kept on the steps after, until it lives again") {
    using CoopActorEvents::KeptDeaths;
    using CoopActorEvents::SkipRevive;
    KeptDeaths kept;
    constexpr std::uint64_t kGohma = 0x1052a20000;
    constexpr std::uint64_t kOther = 0x1052b30000;
    // A death our game judged (a real hit outside chance time): its revive stays, every frame.
    CHECK_FALSE(SkipRevive(kept, kGohma, false));
    CHECK_FALSE(SkipRevive(kept, kGohma, false));
    // The test kill (or an owner's death on its copy): the step whose stops passed skips the revive ...
    CHECK(SkipRevive(kept, kGohma, true));
    // ... and so does every later step that ends at 0 (the check is asked on each; before, the next frame gave 1).
    for (int frame = 0; frame < 600; ++frame) {
        CHECK(SkipRevive(kept, kGohma, false));
    }
    // Only that component.
    CHECK_FALSE(SkipRevive(kept, kOther, false));
    CHECK_FALSE(SkipRevive(kept, 0, true));
    // Alive again (a heal; a new actor's Life component at the same address starts above 0): its revive is its own.
    kept.Alive(kGohma);
    CHECK_FALSE(kept.Kept(kGohma));
    CHECK_FALSE(SkipRevive(kept, kGohma, false));
    // Review C1: more deaths than slots (dead copies are deleted, never read alive): the newest are kept, the 17th
    // death still skips its revive, the oldest gave up its slot.
    for (std::uint64_t i = 1; i <= KeptDeaths::kSlots + 1; ++i) {
        CHECK(SkipRevive(kept, i * 0x1000, true));
    }
    CHECK(SkipRevive(kept, (KeptDeaths::kSlots + 1) * 0x1000, false));
    CHECK(SkipRevive(kept, 2 * 0x1000, false));
    CHECK_FALSE(kept.Kept(0x1000));
    // Many more (a long session): always the newest kSlots.
    for (std::uint64_t i = 100; i < 100 + 5 * KeptDeaths::kSlots; ++i) {
        kept.Keep(i * 0x1000);
    }
    for (std::uint64_t i = 100 + 4 * KeptDeaths::kSlots; i < 100 + 5 * KeptDeaths::kSlots; ++i) {
        CHECK(kept.Kept(i * 0x1000));
    }
    CHECK_FALSE(kept.Kept((100 + 4 * KeptDeaths::kSlots - 1) * 0x1000));
    // A scene load: none kept.
    kept.Clear();
    CHECK_FALSE(kept.Kept((100 + 5 * KeptDeaths::kSlots - 1) * 0x1000));
    CHECK(SkipRevive(kept, 0x7000, true));  // and it keeps again after
    CHECK(kept.Kept(0x7000));
    // Kept twice: one slot (freed once by Alive).
    KeptDeaths twice;
    twice.Keep(kGohma);
    twice.Keep(kGohma);
    twice.Alive(kGohma);
    CHECK_FALSE(twice.Kept(kGohma));
}

TEST_CASE("actor events: a Life component the walk no longer sees gives its slot back (row 270)") {
    using CoopActorEvents::LifeTable;
    static LifeTable table;
    table.Clear();
    // One scene, never left: wave after wave of enemies, each hit by another player. Far more components than
    // slots pass through; every give finds room, and the step takes it.
    const std::uint64_t kAlive = 30;
    for (std::uint64_t wave = 0; wave < 100; ++wave) {  // 3000 components through 256 slots
        const std::uint64_t base = 0x7100'0000 + wave * 0x10000;
        for (std::uint64_t i = 0; i < kAlive; ++i) {
            REQUIRE(table.Give(base + i * 0x200, 2));
        }
        CHECK(table.Take(base) == 2);
        const auto alive = [base](std::uint64_t c) { return c >= base && c < base + 0x10000; };
        for (std::uint64_t walk = 0; walk < LifeTable::kKeepSweeps + 1; ++walk) {
            table.Sweep(alive);
        }
        CHECK(table.Pending(base + 0x200) == 2);  // alive: kept, with what it was given
        if (wave > 0) {
            CHECK(table.Pending(base - 0x10000 + 0x200) == 0);  // the wave before: gone, with what it held
        }
    }
    table.Clear();
}

// fix-life-step-give-refused-0144 (row 1158): only a table whose every slot holds a live component refuses. Before,
// Give probed 16 slots from the hash, and a run of 16 live keys refused a new component with most slots free.
TEST_CASE("actor events: the Life table refuses a give for room only when every slot is live") {
    using CoopActorEvents::GiveRefused;
    using CoopActorEvents::LifeTable;
    static LifeTable table;
    std::uint64_t seed = 0x2545f4914f6cdd1dull;
    const auto random_component = [&seed] {
        seed ^= seed << 13;
        seed ^= seed >> 7;
        seed ^= seed << 17;
        return 0x10'0000'0000ull + ((seed & 0xff'ffff'fff0ull));  // (16-aligned, as the game's components)
    };
    // Random addresses, and addresses a fixed actor size apart (a pool), several strides.
    std::vector<std::vector<std::uint64_t>> sets;
    for (int trial = 0; trial < 20; ++trial) {
        std::vector<std::uint64_t> keys;
        while (keys.size() < LifeTable::kSlots + 1) {
            const std::uint64_t c = random_component();
            if (std::find(keys.begin(), keys.end(), c) == keys.end()) {
                keys.push_back(c);
            }
        }
        sets.push_back(std::move(keys));
    }
    for (const std::uint64_t stride : {0x10ull, 0x100ull, 0x5c70ull, 0x10000ull}) {
        std::vector<std::uint64_t> keys;
        for (std::uint64_t i = 0; i <= LifeTable::kSlots; ++i) {
            keys.push_back(0x10'5303'5c70ull + i * stride);
        }
        sets.push_back(std::move(keys));
    }
    for (const auto& keys : sets) {
        table.Clear();
        GiveRefused why = GiveRefused::full;
        for (std::size_t i = 0; i < LifeTable::kSlots; ++i) {
            REQUIRE(table.Give(keys[i], 1, false, CoopActorEvents::kNoHitId, &why));  // (the first refusal: at none)
            CHECK(why == GiveRefused::none);
        }
        CHECK(table.Live() == LifeTable::kSlots);
        CHECK_FALSE(table.Give(keys[LifeTable::kSlots], 1, false, CoopActorEvents::kNoHitId, &why));
        CHECK(why == GiveRefused::full);
        // Every one given is found again, and still takes more.
        for (std::size_t i = 0; i < LifeTable::kSlots; ++i) {
            CHECK(table.Give(keys[i], 2));
            CHECK(table.Pending(keys[i]) == 3);
        }
        // One gone (its walks pass): the next new one gets its slot.
        const auto all_but_first = [&keys](std::uint64_t c) { return c != keys[0]; };
        for (std::uint64_t walk = 0; walk < LifeTable::kKeepSweeps + 1; ++walk) {
            table.Sweep(all_but_first);
        }
        CHECK(table.Live() == LifeTable::kSlots - 1);
        CHECK(table.Give(keys[LifeTable::kSlots], 1, false, CoopActorEvents::kNoHitId, &why));
        CHECK(why == GiveRefused::none);
        CHECK(table.Pending(keys[LifeTable::kSlots]) == 1);
    }
    table.Clear();
}

TEST_CASE("actor events: a Life give refused says why: no component and an amount of 0 are not a full table") {
    using CoopActorEvents::GiveRefused;
    static CoopActorEvents::LifeTable table;
    table.Clear();
    GiveRefused why = GiveRefused::none;
    CHECK_FALSE(table.Give(0, 3, false, CoopActorEvents::kNoHitId, &why));
    CHECK(why == GiveRefused::no_component);
    CHECK_FALSE(table.Give(1, 3, false, CoopActorEvents::kNoHitId, &why));  // (the freed mark is no component)
    CHECK(why == GiveRefused::no_component);
    CHECK_FALSE(table.Give(0x500, 0, false, CoopActorEvents::kNoHitId, &why));  // (a hurt and a raise that cancel)
    CHECK(why == GiveRefused::nothing);
    CHECK(table.Live() == 0);
    CHECK(std::string(CoopActorEvents::GiveRefusedName(GiveRefused::nothing)) !=
          CoopActorEvents::GiveRefusedName(GiveRefused::full));
}

// A long Gohma fight: she lays eggs again and again, each egg hit by the other player, then gone (a larva, another
// actor at another address, hit too). The walk's alive() as CoopObjects' Sweep has it: seen on the walk, or a kept
// give still waits on it. 200 eggs and 200 larvae through the table: never a refusal, and the dead ones' slots
// come back (live stays near what is alive plus what died in the last kKeepSweeps walks).
TEST_CASE("actor events: Gohma's egg loop never fills the Life table (row 1158)") {
    using CoopActorEvents::GiveRefused;
    using CoopActorEvents::LifeTable;
    static LifeTable table;
    table.Clear();
    struct Actor {
        std::uint64_t component;
        std::uint64_t born, dies;  // walks
    };
    std::vector<Actor> actors;
    constexpr std::uint64_t kEvery = 15, kLives = 90;  // an egg every half second, each lives 3 s, then its larva
    for (std::uint64_t i = 0; i < 200; ++i) {
        const std::uint64_t born = i * kEvery;
        actors.push_back({0x10'5303'0000ull + i * 0x5c70, born, born + kLives});                    // the egg
        actors.push_back({0x10'6000'0000ull + i * 0x3a80, born + kLives, born + 2 * kLives});       // its larva
    }
    std::size_t most_live = 0;
    for (std::uint64_t walk = 0; walk < 200 * kEvery + 2 * kLives + 2 * LifeTable::kKeepSweeps; ++walk) {
        for (const Actor& a : actors) {
            if (walk >= a.born && walk < a.dies && (walk - a.born) % 10 == 0) {  // hit by the other player
                GiveRefused why = GiveRefused::full;
                REQUIRE(table.Give(a.component, 1, true, CoopActorEvents::kNoHitId, &why));
                CHECK(why == GiveRefused::none);
                table.Take(a.component);  // (its Life step takes it)
            }
        }
        table.Sweep([&](std::uint64_t c) {
            for (const Actor& a : actors) {
                if (a.component == c) {
                    return walk >= a.born && walk < a.dies;
                }
            }
            return false;
        });
        most_live = std::max(most_live, table.Live());
    }
    // Alive at once: about 2 * kLives / kEvery = 12; held after death: kKeepSweeps / kEvery * 2 = 16 more.
    CHECK(most_live <= 40);
    CHECK(table.Live() == 0);  // all gone at the end: every slot given back
    table.Clear();
}

// Freed slots at the end of a run turn empty again: after many components came and went, a miss stops early and the
// table works as a new one (no freed marks left where nothing lives).
TEST_CASE("actor events: freed Life slots at a run's end become empty, gives and finds go on") {
    using CoopActorEvents::LifeTable;
    static LifeTable table;
    table.Clear();
    const auto nothing = [](std::uint64_t) { return false; };
    for (std::uint64_t wave = 0; wave < 40; ++wave) {
        for (std::uint64_t i = 0; i < 200; ++i) {
            REQUIRE(table.Give(0x7000'0000 + wave * 0x100000 + i * 0x40, 1));
        }
        for (std::uint64_t walk = 0; walk < LifeTable::kKeepSweeps + 1; ++walk) {
            table.Sweep(nothing);
        }
        CHECK(table.Live() == 0);
    }
    // One kept alive among many freed: found after the others' slots were cleaned around it.
    for (std::uint64_t i = 0; i < 200; ++i) {
        REQUIRE(table.Give(0x9000'0000 + i * 0x40, 1));
    }
    constexpr std::uint64_t kept = 0x9000'0000 + 123 * 0x40;   // (constexpr: no capture, clang -Wunused-lambda-capture)
    for (std::uint64_t walk = 0; walk < LifeTable::kKeepSweeps + 1; ++walk) {
        table.Sweep([](std::uint64_t c) { return c == kept; });
    }
    CHECK(table.Live() == 1);
    CHECK(table.Pending(kept) == 1);
    CHECK(table.Give(kept, 2));
    CHECK(table.Take(kept) == 3);
    table.Clear();
}

TEST_CASE("actor events: a give waits through walks that miss its component, and a freed slot holds nothing") {
    using CoopActorEvents::LifeTable;
    static LifeTable table;
    table.Clear();
    const auto nothing = [](std::uint64_t) { return false; };
    CHECK(table.Give(0x500, 3, true));
    for (std::uint64_t walk = 0; walk + 1 < LifeTable::kKeepSweeps; ++walk) {
        table.Sweep(nothing);  // (a load, a missed read)
    }
    CHECK(table.Pending(0x500) == 3);
    // Seen again (or a kept give still waiting on it: the caller's `alive`): the count starts over.
    table.Sweep([](std::uint64_t c) { return c == 0x500; });
    for (std::uint64_t walk = 0; walk + 1 < LifeTable::kKeepSweeps; ++walk) {
        table.Sweep(nothing);
    }
    CHECK(table.Pending(0x500) == 3);
    table.Sweep(nothing);
    CHECK(table.Pending(0x500) == 0);  // gone for good
    bool judged = true;
    CHECK(table.Take(0x500, &judged) == 0);
    CHECK_FALSE(judged);
    // The same address again (another actor's component): a slot with nothing of the old one's.
    CHECK(table.Give(0x500, 1));
    CHECK(table.Take(0x500, &judged) == 1);
    CHECK_FALSE(judged);
    // A give counts as seen: a new component is never freed before its first walks.
    CHECK(table.Give(0x900, 4));
    table.Sweep(nothing);
    CHECK(table.Pending(0x900) == 4);
    table.Clear();
}

TEST_CASE("actor events: review-b212-2: a raise is written as life by the hook, the game's step gets 0") {
    using CoopActorEvents::GameStepLife;
    using CoopActorEvents::HealInStep;
    // A hurt or nothing: passed on as it is, nothing written.
    CHECK_FALSE(HealInStep(12, 3).write);
    CHECK(HealInStep(12, 3).sum == 3);
    CHECK(HealInStep(12, 0).sum == 0);
    // A raise (a revive 1 -> 12, CoopDbno Raised's -11; a boss heal given to the step, RouteLife's old - life):
    // written first, the step gets 0, so the life the step leaves is the raised one.
    const auto revive = HealInStep(1, -11);
    CHECK(revive.write);
    CHECK(revive.life == 12);
    CHECK(revive.sum == 0);
    CHECK(GameStepLife(revive.life, revive.sum) == 12);
    // The game clamps a negative sum to 0 (main+0x49dcbc): without the write the raise was lost.
    CHECK(GameStepLife(1, -11) == 1);
    CHECK(GameStepLife(12, 5) == 7);
    // review-b212-2 round 2: the game's own negative sum is clamped at the hook's entry, as the step clamps it, so it
    // is never written as a heal; only a raise of ours (made after the entry) is.
    using CoopActorEvents::EntrySum;
    CHECK(EntrySum(-5) == 0);
    CHECK(EntrySum(0) == 0);
    CHECK(EntrySum(7) == 7);
    CHECK_FALSE(HealInStep(12, EntrySum(-5)).write);
    CHECK(GameStepLife(12, EntrySum(-5)) == GameStepLife(12, -5));  // the same life as the game's own step leaves
    // No overflow on an absurd raise.
    CHECK(HealInStep(0x7ffffff0, -0x100).life == 0x7fffffff);
}

TEST_CASE("actor events: a create asked by the event engine for a scene's own cast (fix-scene-stuck-partner-0152)") {
    using CoopActorEvents::EventCastCreate;
    static_assert(EventCastCreate(0x3b378c8));  // a cast entry's one request
    CHECK(EventCastCreate(0x3b444c4));          // an actor named in the flow file
    CHECK_FALSE(EventCastCreate(0xc17300));     // the shoot code
    CHECK_FALSE(EventCastCreate(0xcea034));     // a drop
    CHECK_FALSE(EventCastCreate(0));
}

TEST_CASE("actor events: what a held boss copy's Life step cut of our own hit (fix-boss-held-hit-0144)") {
    using CoopActorEvents::HeldCut;
    CHECK(HeldCut(15, 15, 11, false) == 4);  // a killing hit at life 12, held at 1
    CHECK(HeldCut(3, 3, 0, false) == 3);     // a hit on a copy at 1: all of it
    CHECK(HeldCut(3, 3, 3, false) == 0);     // nothing cut
    CHECK(HeldCut(3, 3, 5, false) == 0);     // raised (its death has begun)
    CHECK(HeldCut(15, 15, 11, true) == 0);   // our replay of another player's hit: theirs
    CHECK(HeldCut(0, 12, 11, false) == 0);   // only a given life: no hit of ours
    CHECK(HeldCut(2, 14, 11, false) == 2);   // our part at most
}
