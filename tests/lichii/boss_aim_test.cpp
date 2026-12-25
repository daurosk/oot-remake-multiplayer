// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-target-steer-0142 phase 1: the boss aim rules (coop_boss_aim.h).
#include <doctest/doctest.h>

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "coop_actor_live.h"
#include "coop_aim_leave.h"
#include "coop_boss_aim.h"
#include "coop_brain_state.h"

using CoopBossAim::Board;
using CoopBossAim::Candidate;
using CoopBossAim::Policy;
namespace proto = coop::protocol;

namespace {
constexpr std::uint64_t kBoss = 0x1000;
Candidate At(std::uint8_t player, float x, bool ok = true) { return Candidate{player, {x, 0.0f, 0.0f}, ok}; }
}  // namespace

TEST_CASE("boss aim: the bosses with a clean N4 row are steered, the others not") {
    CHECK(CoopBossAim::Steered("Enemy_DungeonBoss_Gohma"));
    CHECK(CoopBossAim::Steered("Enemy_DungeonBoss_Dodongo"));  // phase 3: the clean N4 rows
    CHECK(CoopBossAim::Steered("Enemy_DungeonBoss_Barinade"));
    CHECK(CoopBossAim::Steered("Enemy_DungeonBoss_Volvagia"));
    CHECK(CoopBossAim::Steered("Enemy_DungeonBoss_Ganon"));
    CHECK(CoopBossAim::Steered("Enemy_DungeonBoss_Ganon_SecondHalfBattle"));
    // Phase 1b's rows: steered only with boss_steer_all; the first six either way.
    for (const auto all : CoopBossAim::kSteeredAllBosses) {
        CHECK(CoopBossAim::Steered(all, true));
        CHECK_FALSE(CoopBossAim::Steered(all, false));
        CHECK_FALSE(CoopBossAim::NotSteeredWhy(all).has_value());
    }
    for (const auto first : CoopBossAim::kSteeredBosses) {
        CHECK(CoopBossAim::Steered(first, false));
        CHECK(CoopBossAim::Steered(first, true));
    }
    for (const char* name : {"Enemy_DungeonBoss_PhantomGanon", "Enemy_DungeonBoss_Ganondorf", "Enemy_DungeonBoss_BongoBongo",
                             "Enemy_MiddleBoss_IronKnuckle_Nabooru", "Enemy_MiddleBoss_Lizalfos"}) {
        CHECK(CoopBossAim::Steered(name, true));
    }
    // meg-wipe-0153: the idle rule's set (15 s in one place: her 13-s provoke) restarted her fight under her doubles: she
    // is in the list, but nothing is ever set on her. fix-meg-height-0152: the body she picks herself stays in place.
    CHECK(CoopBossAim::KeepsOwnTarget(CoopBossAim::kMeg));
    CHECK(CoopBossAim::HoldsTargetBody(CoopBossAim::kMeg));
    CHECK_FALSE(CoopBossAim::HoldsTargetBody("Enemy_MiddleBoss_Poe_Meg_Dummy"));
    CHECK_FALSE(CoopBossAim::HoldsTargetBody(CoopBossAim::kMorphaTentacle));  // as before
    for (const auto other : CoopBossAim::kSteeredAllBosses) {
        CHECK(CoopBossAim::HoldsTargetBody(other) == (other == CoopBossAim::kMeg));
    }
    // Failed N4 checks: never steered, each with its reason.
    for (const auto& n : CoopBossAim::kNotSteered) {
        CHECK_FALSE(CoopBossAim::Steered(n.actor, true));
        REQUIRE(CoopBossAim::NotSteeredWhy(n.actor).has_value());
        CHECK_FALSE(CoopBossAim::NotSteeredWhy(n.actor)->empty());
    }
    for (const char* open : {"Enemy_DungeonBoss_Twinrova", "Enemy_DeadHand",
                             "Enemy_MiddleBoss_GerudoThief"}) {
        CHECK_FALSE(CoopBossAim::Steered(open, true));
        CHECK(CoopBossAim::NotSteeredWhy(open).has_value());
    }
    CHECK_FALSE(CoopBossAim::NotSteeredWhy("Enemy_DungeonBoss_Gohma").has_value());
}

TEST_CASE("boss aim: the nearest, kept until another is 2 m nearer") {
    Policy p;
    const proto::Vec3 boss{0, 0, 0};
    std::vector<Candidate> c{At(0, 10.0f), At(2, 5.0f)};
    auto pick = p.Choose(kBoss, boss, c);
    REQUIRE(pick);
    CHECK(pick->player == 2);
    CHECK(pick->changed);
    // Our Link walks to 4 m: 1 m nearer than P2 only: she stays on P2.
    c[0].at[0] = 4.0f;
    pick = p.Choose(kBoss, boss, c);
    REQUIRE(pick);
    CHECK(pick->player == 2);
    CHECK_FALSE(pick->changed);
    // 2.5 m nearer: she turns.
    c[0].at[0] = 2.5f;
    pick = p.Choose(kBoss, boss, c);
    REQUIRE(pick);
    CHECK(pick->player == 0);
    CHECK(pick->changed);
}

TEST_CASE("boss aim: a player not ok or outside the area is never chosen") {
    Policy p;
    const proto::Vec3 boss{0, 0, 0};
    std::vector<Candidate> c{At(0, 30.0f), At(2, 1.0f, false), At(3, CoopBossAim::kAreaM + 1.0f)};
    auto pick = p.Choose(kBoss, boss, c);
    REQUIRE(pick);
    CHECK(pick->player == 0);
    // The chosen one leaves (downed, parked, left): the next nearest the same frame.
    c = {At(0, 30.0f, false), At(3, 10.0f)};
    pick = p.Choose(kBoss, boss, c);
    REQUIRE(pick);
    CHECK(pick->player == 3);
    CHECK(pick->changed);
    // Nobody: no pick, the game's own target stays.
    c = {At(3, 100.0f)};
    CHECK_FALSE(p.Choose(kBoss, boss, c));
}

TEST_CASE("boss aim: the board carries the pick and each hit once, to its player only") {
    Board owner;
    owner.SetSelf(1);
    bool fresh = false;
    CHECK_FALSE(owner.Out(kBoss, 0, &fresh));  // not steered: no component
    owner.Own(kBoss, std::uint8_t{0});         // our own Link: sent as our number
    auto out = owner.Out(kBoss, 0, &fresh);
    REQUIRE(out);
    CHECK(out->player == 1);
    CHECK(fresh);
    out = owner.Out(kBoss, 10, &fresh);
    CHECK_FALSE(fresh);  // nothing new
    owner.Own(kBoss, std::uint8_t{2});
    CHECK(owner.Hit(kBoss, 2, 4, {1.0f, 2.0f, 3.0f}, 100) == 1);
    out = owner.Out(kBoss, 200, &fresh);
    REQUIRE(out);
    CHECK(fresh);
    CHECK(out->player == 2);
    REQUIRE(out->hits.size() == 1);
    CHECK(out->hits[0].quarters == 4);

    Board two, three;
    two.In(0x2000, *out, 2, {9.0f, 0.0f, 0.0f});
    two.In(0x2000, *out, 2, {9.0f, 0.0f, 0.0f});  // the same sample again: taken once
    three.In(0x3000, *out, 3, {9.0f, 0.0f, 0.0f});
    const auto given = two.TakeOurs();
    REQUIRE(given.size() == 1);
    CHECK(given[0].quarters == 4);
    CHECK(given[0].from[0] == 9.0f);
    CHECK(three.TakeOurs().empty());
    CHECK(two.AimedAt(0x2000) == std::optional<std::uint8_t>(2));
    // The hit rides the samples for kHitShowUs, then is dropped.
    out = owner.Out(kBoss, 100 + CoopBossAim::kHitShowUs, &fresh);
    REQUIRE(out);
    CHECK(out->hits.empty());
    // A boss we no longer own: forgotten.
    owner.KeepOwned({});
    CHECK_FALSE(owner.Out(kBoss, 0, &fresh));
}

TEST_CASE("boss aim T2: a hit's kind words ride to its player, who takes the game's own hit of that kind") {
    Board owner;
    owner.SetSelf(1);
    owner.Own(kBoss, std::uint8_t{2});
    std::array<std::uint32_t, coop::protocol::kStrikeKindWords> kind{};
    kind[0] = 0x8;  // an attack kind (the record's first words)
    kind[5] = 0x1234;
    owner.Hit(kBoss, 2, 4, {0, 0, 0}, 0, kind);
    owner.Hit(kBoss, 2, 8, {0, 0, 0}, 1);  // no kind read: the plain hurt
    bool fresh = false;
    const auto out = owner.Out(kBoss, 2, &fresh);
    REQUIRE(out);
    REQUIRE(out->hits.size() == 2);
    CHECK(out->hits[0].kind == kind);
    CHECK_FALSE(out->hits[1].kind);
    Board two;
    two.In(0x2000, *out, 2, {0, 0, 0});
    const auto given = two.TakeOurs();
    REQUIRE(given.size() == 2);
    CHECK(Board::NativeKind(given[0]) == kind);  // HurtOurLinkNative with the owner's words
    CHECK_FALSE(Board::NativeKind(given[1]));     // HurtOurLink
    // Kind words whose attack words are zero: the plain hurt too.
    Board::Given zero = given[0];
    zero.kind->at(0) = 0;
    zero.kind->at(1) = 0;
    CHECK_FALSE(Board::NativeKind(zero));
}

TEST_CASE("boss aim P4: a copy keeps the owner's pick for Barinade's slot 0 (her beam's aim)") {
    // The owner's game picks P3 for Barinade; P2's copy of her goes at P3's copy, P3's own copy at P3's Link.
    REQUIRE(CoopBossAim::Steered("Enemy_DungeonBoss_Barinade"));
    Board owner;
    owner.SetSelf(1);
    owner.Own(kBoss, std::uint8_t{3});
    bool fresh = false;
    const auto out = owner.Out(kBoss, 10, &fresh);
    REQUIRE(out);
    CHECK(fresh);
    CHECK(out->player == 3);
    Board two, three;
    two.In(0x2000, *out, 2, {0, 0, 0});
    three.In(0x3000, *out, 3, {0, 0, 0});
    CHECK(two.AimedAt(0x2000) == std::optional<std::uint8_t>(3));
    CHECK(three.AimedAt(0x3000) == std::optional<std::uint8_t>(3));
    // The owner's own Link (player 0 in its policy) goes out as its own number.
    owner.Own(kBoss, std::uint8_t{0});
    CHECK(owner.Out(kBoss, 11, &fresh)->player == 1);
    CHECK(fresh);
}

TEST_CASE("boss aim: quarters are capped at the wire's most") {
    Board b;
    b.SetSelf(1);
    b.Hit(kBoss, 2, 1000, {0, 0, 0}, 0);
    const auto out = b.Out(kBoss, 1, nullptr);
    REQUIRE(out);
    CHECK(out->hits[0].quarters == proto::kMaxBossAimQuarters);
}

TEST_CASE("boss aim P2: the last hitter for 4 s, a stunned boss the nearest") {
    Policy p;
    const proto::Vec3 boss{0, 0, 0};
    std::vector<Candidate> c{At(0, 3.0f), At(2, 12.0f), At(3, 50.0f)};
    // Nearest: our Link.
    auto pick = p.Choose(kBoss, boss, c);
    REQUIRE(pick);
    CHECK(pick->player == 0);
    CHECK(pick->why == CoopBossAim::Why::nearest);
    // P2 hit her: she turns to P2, far as P2 is.
    CoopBossAim::Mood mood;
    mood.hitter = 2;
    pick = p.Choose(kBoss, boss, c, mood);
    REQUIRE(pick);
    CHECK(pick->player == 2);
    CHECK(pick->changed);
    CHECK(pick->why == CoopBossAim::Why::hitter);
    // And stays at P2 while that hit counts, our Link right beside her or not (no trade frame by frame).
    for (int frame = 0; frame < 10; ++frame) {
        pick = p.Choose(kBoss, boss, c, mood);
        REQUIRE(pick);
        CHECK(pick->player == 2);
        CHECK_FALSE(pick->changed);
    }
    // Stunned: the nearest again, hitter or not.
    mood.stunned = true;
    pick = p.Choose(kBoss, boss, c, mood);
    REQUIRE(pick);
    CHECK(pick->player == 0);
    CHECK(pick->changed);
    CHECK(pick->why == CoopBossAim::Why::stunned);
    // A hitter outside her area (P3, 50 m) or not ok is never chosen.
    mood = {};
    mood.hitter = 3;
    pick = p.Choose(kBoss, boss, c, mood);
    REQUIRE(pick);
    CHECK(pick->player == 0);
    c[1].ok = false;
    mood.hitter = 2;
    pick = p.Choose(kBoss, boss, c, mood);
    REQUIRE(pick);
    CHECK(pick->player == 0);
}

TEST_CASE("boss aim P2: the board keeps the hitter for kHitterUs and the stun as last said") {
    Board b;
    CHECK_FALSE(b.MoodOf(kBoss, 10).hitter);
    b.Stunned(kBoss, false);  // nothing kept for a boss never marked
    b.HitBy(kBoss, 2, 1000);
    CHECK(b.MoodOf(kBoss, 1000).hitter == std::optional<std::uint8_t>(2));
    CHECK(b.MoodOf(kBoss, 1000 + CoopBossAim::kHitterUs - 1).hitter == std::optional<std::uint8_t>(2));
    CHECK(b.MoodOf(kBoss, 1000 + CoopBossAim::kHitterUs - 1).hit_at == 1000);
    CHECK_FALSE(b.MoodOf(kBoss, 1000 + CoopBossAim::kHitterUs).hitter);
    const std::uint64_t t = 10'000'000;
    b.HitBy(kBoss, 0, t);  // our Link
    CHECK(b.MoodOf(kBoss, t).hitter == std::optional<std::uint8_t>(0));
    b.Stunned(kBoss, true);
    CHECK(b.MoodOf(kBoss, t).stunned);
    b.Stunned(kBoss, false);
    CHECK_FALSE(b.MoodOf(kBoss, t).stunned);
    // A boss no longer steered here: forgotten.
    b.KeepOwned({});
    CHECK_FALSE(b.MoodOf(kBoss, t).hitter);
}

TEST_CASE("fix-boss-aim-clock-mix-0153: a hitter keeps the boss 4 s, then the newest other hitter has a turn") {
    using P = std::optional<std::uint8_t>;
    constexpr std::uint64_t kS = 1'000'000;
    Board b;
    b.HitBy(kBoss, 1, 10 * kS);
    b.HitBy(kBoss, 2, 11 * kS);
    b.HitBy(kBoss, 3, 12 * kS);  // the newest waits
    CHECK(b.MoodOf(kBoss, 14 * kS - 1).hitter == P(1));
    CHECK(b.MoodOf(kBoss, 14 * kS).hitter == P(3));
    CHECK(b.MoodOf(kBoss, 18 * kS - 1).hitter == P(3));  // a whole turn
    CHECK_FALSE(b.MoodOf(kBoss, 18 * kS).hitter);
    // One who hits alone keeps it while the hits come; another's hit after 4 s takes it at once.
    for (int s = 20; s <= 30; ++s) b.HitBy(kBoss, 1, static_cast<std::uint64_t>(s) * kS);
    CHECK(b.MoodOf(kBoss, 30 * kS).hitter == P(1));
    b.HitBy(kBoss, 2, 31 * kS);
    CHECK(b.MoodOf(kBoss, 31 * kS).hitter == P(2));
}

TEST_CASE("fix-boss-aim-clock-mix-0153: a hit that waited for its turn does not take the boss from one who came close since") {
    constexpr std::uint64_t kS = 1'000'000;
    for (const bool hit_again : {false, true}) {
        CAPTURE(hit_again);
        Board b;
        Policy p;
        std::vector<Candidate> c{At(0, 10.0f), At(1, 12.0f), At(2, 14.0f)};
        const auto pick = [&](std::uint64_t t) {
            const auto got = p.Choose(kBoss, {0, 0, 0}, c, b.MoodOf(kBoss, t));
            REQUIRE(got);
            return static_cast<int>(got->player);
        };
        b.HitBy(kBoss, 1, 10 * kS);
        CHECK(pick(10 * kS) == 1);
        b.HitBy(kBoss, 2, 11 * kS);  // waits for P1's 4 s
        CHECK(pick(11 * kS) == 1);
        c[0] = At(0, 1.0f);
        CHECK(pick(12 * kS) == 0);  // our Link comes close after both hits
        if (hit_again) b.HitBy(kBoss, 2, 13 * kS);
        CHECK(pick(14 * kS - 1) == 0);
        CHECK(pick(14 * kS) == (hit_again ? 2 : 0));  // P2's turn: only a hit made since leads
        CHECK(pick(18 * kS - 1) == (hit_again ? 2 : 0));
        CHECK(pick(18 * kS) == 0);
    }
}

TEST_CASE("fix-boss-aim-clock-mix-0153: 1, 2 and 4 players who all hit: the boss goes at each, no more than a change per 4 s") {
    using CoopBossAim::TargetGate;
    using V = TargetGate::Verdict;
    constexpr int kSeconds = 60;
    for (const int players : {1, 2, 4}) {
        for (const bool one_close : {false, true}) {
            CAPTURE(players);
            CAPTURE(one_close);
            Board board;
            Policy policy;
            TargetGate gate;
            std::vector<Candidate> c;
            for (int p = 0; p < players; ++p) {
                c.push_back(At(static_cast<std::uint8_t>(p), one_close && p == 0 ? 1.0f : 10.0f + static_cast<float>(p)));
            }
            std::uint64_t slot = 0xB0, t = 500'000'000;
            int changes = 0, sets = 0;
            std::map<int, int> frames;
            for (int f = 0; f < 60 * kSeconds; ++f, t += 16'667) {
                // Everybody hits, one after the other, twice a second in all.
                if (f % 30 == 0) board.HitBy(kBoss, static_cast<std::uint8_t>(f / 30 % players), t);
                const auto pick = policy.Choose(kBoss, {0, 0, 0}, c, board.MoodOf(kBoss, t));
                REQUIRE(pick);
                changes += pick->changed ? 1 : 0;
                const std::uint64_t want = 0xA0u + pick->player;
                const auto v = gate.Judge(kBoss, t, {want, slot, false, false, pick->close});
                if (v == V::set || v == V::reassert) {
                    gate.Did(kBoss, want, t);
                    slot = want;
                    ++sets;
                }
                ++frames[static_cast<int>(slot & 0xF)];
            }
            CHECK(changes <= kSeconds / 4 + 1);
            CHECK(sets <= kSeconds / 4 + 1);
            if (players == 1) {
                CHECK(changes == 1);
                CHECK(sets == 1);
            } else {
                CHECK(frames.size() >= 2);  // never one player only
                CHECK(frames[0] < 60 * kSeconds * 3 / 4);
            }
        }
    }
}

TEST_CASE("boss aim: a hit after the boss left the reads, or from a new owner, is still taken") {
    // review-0144-ay: an Owned entry is dropped whenever its boss is missing from a frame's reads (KeepOwned); its
    // next hit must not restart at seq 1, or the copy (seq_in already past it) drops every hit until the count
    // catches up. A hand-over to another game (owner down, away, left) starts that game's own count: taken too.
    Board a;
    a.SetSelf(1);
    a.Own(kBoss, std::uint8_t{2});
    a.Hit(kBoss, 2, 4, {0, 0, 0}, 0);
    a.Hit(kBoss, 2, 4, {0, 0, 0}, 0);
    bool fresh = false;
    auto out = a.Out(kBoss, 10, &fresh);
    REQUIRE(out);
    Board two;
    two.In(0x2000, *out, 2, {0, 0, 0}, 1);
    CHECK(two.TakeOurs().size() == 2);
    a.KeepOwned({});  // one frame with no read of it
    a.Own(kBoss, std::uint8_t{2});
    a.Hit(kBoss, 2, 8, {0, 0, 0}, 20);
    out = a.Out(kBoss, 30, &fresh);
    REQUIRE(out);
    two.In(0x2000, *out, 2, {0, 0, 0}, 1);
    auto given = two.TakeOurs();
    REQUIRE(given.size() == 1);
    CHECK(given[0].quarters == 8);

    Board c;  // player 3's game takes the boss over: its own count from 1
    c.SetSelf(3);
    c.Own(kBoss, std::uint8_t{2});
    CHECK(c.Hit(kBoss, 2, 12, {0, 0, 0}, 0) == 1);
    out = c.Out(kBoss, 10, &fresh);
    REQUIRE(out);
    two.In(0x2000, *out, 2, {0, 0, 0}, 3);
    given = two.TakeOurs();
    REQUIRE(given.size() == 1);
    CHECK(given[0].quarters == 12);
}

// design-boss-owner-model-0144 phase 1b: a steered boss keeps someone to go at.
TEST_CASE("boss aim keeper: idle for kIdleUs -> another player for a while, the same one set again when alone") {
    using CoopBossAim::Keeper;
    Keeper k;
    Keeper::Seen seen;
    seen.sign = 7;
    seen.actor_target = true;
    seen.aimed = 2;
    CHECK_FALSE(k.See(kBoss, 0, seen).idle);
    // Acting (a changed sign or a hit) keeps it from idling.
    seen.sign = 8;
    CHECK_FALSE(k.See(kBoss, CoopBossAim::kIdleUs - 1, seen).idle);
    seen.hit = true;
    CHECK_FALSE(k.See(kBoss, 2 * CoopBossAim::kIdleUs - 2, seen).idle);
    seen.hit = false;
    // Its first place is acting; a bob under kMovedM is not (moving kMovedM is: the test below).
    seen.at = coop::protocol::Vec3{0.0f, 0.0f, 0.0f};
    CHECK_FALSE(k.See(kBoss, 2 * CoopBossAim::kIdleUs - 1, seen).idle);
    seen.at = coop::protocol::Vec3{0.5f, 0.2f, 0.0f};
    const std::uint64_t t = 3 * CoopBossAim::kIdleUs;
    const auto said = k.See(kBoss, t, seen);
    REQUIRE(said.idle);
    REQUIRE(said.avoided);
    CHECK(*said.avoided == 2);
    CHECK(k.TakeForce(kBoss));
    CHECK_FALSE(k.TakeForce(kBoss));
    // P2 is avoided while others are ok; with P2 alone it stays ok.
    std::vector<Candidate> c{At(0, 10.0f), At(2, 5.0f)};
    k.Filter(kBoss, t + 1, c);
    CHECK(c[0].ok);
    CHECK_FALSE(c[1].ok);
    Policy p;
    const auto pick = p.Choose(kBoss, {0, 0, 0}, c);
    REQUIRE(pick);
    CHECK(pick->player == 0);  // our Link, P2 being avoided
    std::vector<Candidate> alone{At(2, 5.0f)};
    k.Filter(kBoss, t + 1, alone);
    CHECK(alone[0].ok);
    // The avoid ends after kIdleAvoidUs.
    std::vector<Candidate> later{At(0, 10.0f), At(2, 5.0f)};
    k.Filter(kBoss, t + CoopBossAim::kIdleAvoidUs, later);
    CHECK(later[1].ok);
    // The next idle is a whole kIdleUs after the last.
    CHECK_FALSE(k.See(kBoss, t + CoopBossAim::kIdleUs - 1, seen).idle);
    CHECK(k.See(kBoss, t + CoopBossAim::kIdleUs, seen).idle);
}

// fix-phantom-return-stall-0152: Phantom Ganon flew 6 min at one target with no attack and no idle line.
TEST_CASE("boss aim keeper: a boss whose wait is a flight idles though it moves, and gets its target put back") {
    using CoopBossAim::Keeper;
    const auto flight = [](bool flies) {
        Keeper k;
        Keeper::Seen seen;
        seen.sign = 7;
        seen.actor_target = true;
        seen.aimed = 0;
        seen.flies = flies;
        Keeper::Said last;
        for (std::uint64_t s = 0; s <= CoopBossAim::kIdleFlyUs / 1'000'000; ++s) {
            seen.at = coop::protocol::Vec3{static_cast<float>(s % 7) * 3.0f, 80.0f, 0.0f};  // metres every second
            last = k.See(kBoss, s * 1'000'000, seen);
            if (s < CoopBossAim::kIdleFlyUs / 1'000'000) {
                CHECK_FALSE(last.idle);  // (a flight of 16 s is his own)
            }
        }
        return last;
    };
    const auto flew = flight(true);
    CHECK(flew.idle);
    CHECK(flew.refill);
    REQUIRE(flew.avoided);
    CHECK(*flew.avoided == 0);
    // An event or his stun is no flight: nothing is put back in one, and the time counts anew after it.
    Keeper k;
    Keeper::Seen seen;
    seen.sign = 7;
    seen.actor_target = true;
    seen.aimed = 0;
    seen.flies = true;
    (void)k.See(kBoss, 0, seen);
    seen.quiet = true;
    CHECK_FALSE(k.See(kBoss, CoopBossAim::kIdleFlyUs, seen).refill);
    seen.quiet = false;
    CHECK_FALSE(k.See(kBoss, 2 * CoopBossAim::kIdleFlyUs - 1, seen).idle);
    CHECK(k.See(kBoss, 2 * CoopBossAim::kIdleFlyUs, seen).refill);
    // A boss that walks acts by moving, as before.
    const auto walked = flight(false);
    CHECK_FALSE(walked.idle);
    CHECK_FALSE(walked.refill);
}

// fix-phantom-return-fall-r2-0152 (g173-pg B: waits of 107, 71, 48, 32 s): a flight at another player's copy is judged
// sooner, and a put-back that no act follows is made again soon, not a whole wait later.
TEST_CASE("boss aim keeper: a flight at a copy waits less, and an unanswered put-back is made again soon") {
    using CoopBossAim::Keeper;
    Keeper k;
    Keeper::Seen seen;
    seen.sign = 7;
    seen.actor_target = true;
    seen.aimed = 1;  // another player's copy
    seen.flies = true;
    (void)k.See(kBoss, 0, seen);
    CHECK_FALSE(k.See(kBoss, CoopBossAim::kIdleFlyCopyUs - 1, seen).idle);
    std::uint64_t t = CoopBossAim::kIdleFlyCopyUs;
    auto said = k.See(kBoss, t, seen);
    CHECK(said.refill);
    CHECK(said.idle_us == CoopBossAim::kIdleFlyCopyUs);
    // No act follows (also when the policy now names our Link): put back again after kIdleFlyAgainUs.
    seen.aimed = 0;
    CHECK_FALSE(k.See(kBoss, t + CoopBossAim::kIdleFlyAgainUs - 1, seen).idle);
    t += CoopBossAim::kIdleFlyAgainUs;
    said = k.See(kBoss, t, seen);
    CHECK(said.refill);
    CHECK(said.idle_us == CoopBossAim::kIdleFlyAgainUs);
    // He acts (an attack: his sign changes): the next flight at our Link has its whole wait again.
    seen.sign = 8;
    (void)k.See(kBoss, t + 1'000'000, seen);
    t += 1'000'000;
    CHECK_FALSE(k.See(kBoss, t + CoopBossAim::kIdleFlyUs - 1, seen).idle);
    said = k.See(kBoss, t + CoopBossAim::kIdleFlyUs, seen);
    CHECK(said.refill);
    CHECK(said.idle_us == CoopBossAim::kIdleFlyUs);
}

TEST_CASE("boss aim keeper: a lost target is said once per loss, only after it held one") {
    using CoopBossAim::Keeper;
    Keeper k;
    Keeper::Seen none;
    none.sign = 1;
    // Never held an actor (an intro): no loss.
    CHECK_FALSE(k.See(kBoss, 0, none).lost);
    CHECK_FALSE(k.See(kBoss, 10 * CoopBossAim::kLostUs, none).lost);
    Keeper::Seen held = none;
    held.actor_target = true;
    k.See(kBoss, 11 * CoopBossAim::kLostUs, held);
    const std::uint64_t t = 12 * CoopBossAim::kLostUs;
    CHECK_FALSE(k.See(kBoss, t, none).lost);
    CHECK_FALSE(k.See(kBoss, t + CoopBossAim::kLostUs - 1, none).lost);
    const auto said = k.See(kBoss, t + CoopBossAim::kLostUs, none);
    CHECK(said.lost);
    CHECK(said.lost_us == CoopBossAim::kLostUs);
    CHECK_FALSE(k.See(kBoss, t + 2 * CoopBossAim::kLostUs, none).lost);  // once
    k.See(kBoss, t + 3 * CoopBossAim::kLostUs, held);                     // held again: a new loss may be said
    k.See(kBoss, t + 4 * CoopBossAim::kLostUs, none);
    CHECK(k.See(kBoss, t + 5 * CoopBossAim::kLostUs, none).lost);
    // A boss that leaves the list is forgotten.
    const std::uint64_t other = 0x2000;
    k.Keep(std::span<const std::uint64_t>(&other, 1));
    CHECK_FALSE(k.TakeForce(kBoss));
}

TEST_CASE("boss aim keeper: a boss that moves kMovedM in one looping animation is acting, not idle") {
    using CoopBossAim::Keeper;
    Keeper k;
    Keeper::Seen seen;
    seen.sign = 1;
    seen.actor_target = true;
    seen.at = coop::protocol::Vec3{0.0f, 0.0f, 0.0f};
    k.See(kBoss, 0, seen);
    seen.at = coop::protocol::Vec3{CoopBossAim::kMovedM, 0.0f, 0.0f};
    CHECK_FALSE(k.See(kBoss, CoopBossAim::kIdleUs, seen).idle);  // it walked: acting
    CHECK(k.See(kBoss, 2 * CoopBossAim::kIdleUs, seen).idle);    // stood there since
}

// design-boss-twinrova-ganondorf-0144 phase G1: a steered boss in its fight never stays without an actor in slot 0.
TEST_CASE("boss aim refill: lost kLostUs refills once, then every kRefillUs, an actor back stops it") {
    using CoopBossAim::Keeper;
    Keeper k;
    Keeper::Seen none;
    none.sign = 1;
    Keeper::Seen held = none;
    held.actor_target = true;
    k.See(kBoss, 0, held);
    const std::uint64_t t = CoopBossAim::kLostUs;
    CHECK_FALSE(k.See(kBoss, t, none).refill);
    CHECK_FALSE(k.See(kBoss, t + CoopBossAim::kLostUs - 1, none).refill);
    const auto first = k.See(kBoss, t + CoopBossAim::kLostUs, none);
    CHECK(first.refill);
    CHECK(first.lost);
    CHECK_FALSE(k.See(kBoss, t + CoopBossAim::kLostUs + 1, none).refill);  // once
    CHECK_FALSE(k.See(kBoss, t + CoopBossAim::kLostUs + CoopBossAim::kRefillUs - 1, none).refill);
    const auto again = k.See(kBoss, t + CoopBossAim::kLostUs + CoopBossAim::kRefillUs, none);
    CHECK(again.refill);
    CHECK_FALSE(again.lost);  // the loss is said once
    CHECK(k.See(kBoss, t + CoopBossAim::kLostUs + 2 * CoopBossAim::kRefillUs, none).refill);
    // An actor back: no refill until a new loss lasts kLostUs.
    const std::uint64_t u = t + 10 * CoopBossAim::kLostUs;
    CHECK_FALSE(k.See(kBoss, u, held).refill);
    CHECK_FALSE(k.See(kBoss, u + 1, none).refill);
    CHECK_FALSE(k.See(kBoss, u + CoopBossAim::kLostUs, none).refill);
    CHECK(k.See(kBoss, u + 1 + CoopBossAim::kLostUs, none).refill);
}

TEST_CASE("boss aim refill: never before the slot first held an actor (an intro, a place)") {
    using CoopBossAim::Keeper;
    Keeper k;
    Keeper::Seen none;
    none.sign = 1;
    for (std::uint64_t s = 0; s < 20; ++s) {
        CHECK_FALSE(k.See(kBoss, s * CoopBossAim::kLostUs, none).refill);
    }
}

TEST_CASE("boss aim refill: judged by the slot, not stillness: a boss drifting 1 m a second still refills") {
    using CoopBossAim::Keeper;
    Keeper k;
    Keeper::Seen seen;
    seen.sign = 1;
    seen.actor_target = true;
    seen.at = proto::Vec3{0.0f, 0.0f, 0.0f};
    k.See(kBoss, 0, seen);
    seen.actor_target = false;
    int refills = 0;
    for (std::uint64_t s = 1; s <= 10; ++s) {
        seen.at = proto::Vec3{static_cast<float>(s) * CoopBossAim::kMovedM, 0.0f, 0.0f};
        seen.sign = s;  // its animation changes too
        if (k.See(kBoss, s * 1'000'000, seen).refill) ++refills;
    }
    CHECK(refills == 3);  // at 4 s, 7 s and 10 s (lost from 1 s)
}

TEST_CASE("boss aim refill: not in an event or its stun, the loss clock starts again after it") {
    using CoopBossAim::Keeper;
    Keeper k;
    Keeper::Seen none;
    none.sign = 1;
    Keeper::Seen held = none;
    held.actor_target = true;
    Keeper::Seen quiet = none;
    quiet.quiet = true;
    k.See(kBoss, 0, held);
    k.See(kBoss, 1, none);
    CHECK_FALSE(k.See(kBoss, 1 + CoopBossAim::kLostUs, quiet).refill);
    CHECK_FALSE(k.See(kBoss, 1 + 5 * CoopBossAim::kLostUs, quiet).refill);
    const std::uint64_t after = 1 + 5 * CoopBossAim::kLostUs;
    CHECK_FALSE(k.See(kBoss, after + 1, none).refill);
    CHECK(k.See(kBoss, after + CoopBossAim::kLostUs, none).refill);
}

TEST_CASE("boss aim refill: our own Link first when it is up, else the policy's pick") {
    CoopBossAim::Pick pick;
    pick.player = 3;
    CHECK(CoopBossAim::RefillWho(true, pick) == std::optional<std::uint8_t>(0));
    CHECK(CoopBossAim::RefillWho(true, std::nullopt) == std::optional<std::uint8_t>(0));
    CHECK(CoopBossAim::RefillWho(false, pick) == std::optional<std::uint8_t>(3));
    CHECK_FALSE(CoopBossAim::RefillWho(false, std::nullopt).has_value());
}

TEST_CASE("boss aim keeper: two idles at a copy with no act at it keep it out kIdleAvoidLongUs, said once") {
    using CoopBossAim::Keeper;
    Keeper k;
    Keeper::Seen at2;
    at2.sign = 1;
    at2.actor_target = true;
    at2.aimed = 2;
    Candidate two[] = {At(0, 5.0f), At(2, 1.0f)};
    k.See(kBoss, 0, at2);
    const auto first = k.See(kBoss, CoopBossAim::kIdleUs, at2);
    CHECK(first.idle);
    CHECK_FALSE(first.avoid_long);
    // Back at P2 after the short avoid, it does nothing at them: the second idle keeps P2 out 60 s.
    const std::uint64_t t2 = 2 * CoopBossAim::kIdleUs;
    const auto second = k.See(kBoss, t2, at2);
    CHECK(second.idle);
    CHECK(second.avoid_long);
    k.Filter(kBoss, t2 + CoopBossAim::kIdleAvoidLongUs - 1, two);
    CHECK_FALSE(two[1].ok);
    Candidate later[] = {At(0, 5.0f), At(2, 1.0f)};
    k.Filter(kBoss, t2 + CoopBossAim::kIdleAvoidLongUs, later);
    CHECK(later[1].ok);
    // A third idle at P2: still long, said no more.
    const auto third = k.See(kBoss, t2 + CoopBossAim::kIdleUs, at2);
    CHECK(third.idle);
    CHECK_FALSE(third.avoid_long);
    Candidate third_two[] = {At(0, 5.0f), At(2, 1.0f)};
    k.Filter(kBoss, t2 + CoopBossAim::kIdleUs + CoopBossAim::kIdleAvoidUs, third_two);
    CHECK_FALSE(third_two[1].ok);  // past 10 s: still out
}

TEST_CASE("boss aim keeper: an act at the copy between its idles keeps the short avoid, our Link is never long") {
    using CoopBossAim::Keeper;
    Keeper k;
    Keeper::Seen at2;
    at2.sign = 1;
    at2.actor_target = true;
    at2.aimed = 2;
    k.See(kBoss, 0, at2);
    CHECK(k.See(kBoss, CoopBossAim::kIdleUs, at2).idle);
    at2.sign = 2;  // it attacks P2 once slot 0 has named them a while
    k.See(kBoss, CoopBossAim::kIdleUs + CoopBossAim::kAimSettledUs, at2);
    const auto second = k.See(kBoss, 2 * CoopBossAim::kIdleUs + CoopBossAim::kAimSettledUs, at2);
    CHECK(second.idle);
    CHECK_FALSE(second.avoid_long);
    Keeper ours;
    Keeper::Seen at0 = at2;
    at0.aimed = 0;
    ours.See(kBoss, 0, at0);
    CHECK(ours.See(kBoss, CoopBossAim::kIdleUs, at0).idle);
    CHECK_FALSE(ours.See(kBoss, 2 * CoopBossAim::kIdleUs, at0).avoid_long);
}

namespace {
// A fake guest: a flat byte map for the refill's reads and writes, and the calls it gives in order.
struct FakeGuest {
    std::map<std::uint64_t, std::uint8_t> bytes;
    bool Read(std::uint64_t a, void* o, std::size_t n) {
        auto* p = static_cast<std::uint8_t*>(o);
        for (std::size_t i = 0; i < n; ++i) {
            const auto it = bytes.find(a + i);
            p[i] = it == bytes.end() ? 0 : it->second;
        }
        return true;
    }
    bool Write(std::uint64_t a, const void* in, std::size_t n) {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < n; ++i) bytes[a + i] = p[i];
        return true;
    }
    void Put32(std::uint64_t a, std::uint32_t v) { Write(a, &v, 4); }
    std::uint32_t Get32(std::uint64_t a) {
        std::uint32_t v = 0;
        Read(a, &v, 4);
        return v;
    }
};
}  // namespace

TEST_CASE("boss aim: A253: a taken-over enemy with nobody to fight in slot 0 is given our Link") {
    using namespace CoopBossAim;
    constexpr std::uint64_t kEnemy = 0x9000, t0 = 1'000'000;
    using Slot = TakenWatch::Slot;
    TakenWatch w;
    CHECK_FALSE(w.See(kEnemy, t0, Slot::good, true, true, true));  // the old owner's body, still up
    CHECK_FALSE(w.See(kEnemy, t0 + 1, Slot::nobody, true, true, true));
    CHECK_FALSE(w.See(kEnemy, t0 + kLostUs, Slot::nobody, true, true, true));  // (3 s less a tick)
    CHECK(w.See(kEnemy, t0 + 1 + kLostUs, Slot::nobody, true, true, true));
    CHECK_FALSE(w.See(kEnemy, t0 + 2 + kLostUs, Slot::nobody, true, true, true));  // its steps run
    std::uint64_t now = t0 + 1 + kLostUs;
    for (int i = 1; i < kTakenRefills; ++i) CHECK(w.See(kEnemy, now += kRefillUs, Slot::nobody, true, true, true));
    CHECK_FALSE(w.See(kEnemy, now += kRefillUs, Slot::nobody, true, true, true));  // no more this loss

    SUBCASE("our Link far off or down: nothing, counted from when it is back") {
        TakenWatch far;
        CHECK_FALSE(far.See(kEnemy, t0, Slot::nobody, false, true, true));
        CHECK_FALSE(far.See(kEnemy, t0 + 10 * kLostUs, Slot::nobody, true, true, true));
        CHECK(far.See(kEnemy, t0 + 11 * kLostUs, Slot::nobody, true, true, true));
    }
    SUBCASE("a good target held for a while: its own AI's from then on, until it is taken over again") {
        CHECK_FALSE(w.See(kEnemy, now, Slot::good, true, true, true));
        CHECK_FALSE(w.See(kEnemy, now += kTakenSettledUs, Slot::good, true, true, true));
        CHECK_FALSE(w.See(kEnemy, now += 1, Slot::nobody, true, true, true));
        CHECK_FALSE(w.See(kEnemy, now += 2 * kLostUs, Slot::nobody, true, true, true));
        w.Keep({});  // (not ours now)
        CHECK_FALSE(w.See(kEnemy, now, Slot::nobody, true, true, true));
        CHECK(w.See(kEnemy, now + kLostUs, Slot::nobody, true, true, true));
    }
}

TEST_CASE("boss aim: A261: an enemy that goes at a dead player's body is given our Link, whoever had it, as often as needed") {
    using namespace CoopBossAim;
    using Slot = TakenWatch::Slot;
    constexpr std::uint64_t kEnemy = 0x9000;
    std::uint64_t now = 1'000'000;
    for (const bool taken : {true, false}) {
        CAPTURE(taken);
        TakenWatch w;
        // It fought that player long enough to be left alone; an empty slot then is its own AI's.
        CHECK_FALSE(w.See(kEnemy, now, Slot::good, true, taken, true));
        CHECK_FALSE(w.See(kEnemy, now += kTakenSettledUs, Slot::good, true, taken, true));
        CHECK_FALSE(w.See(kEnemy, now += 2 * kLostUs, Slot::nobody, true, taken, true));
        CHECK_FALSE(w.See(kEnemy, now += 2 * kLostUs, Slot::nobody, true, taken, true));
        // The player dies there: our Link after kLostUs, and again each time it goes back to the body.
        CHECK_FALSE(w.See(kEnemy, now += 1, Slot::unfit, true, taken, true));
        CHECK_FALSE(w.See(kEnemy, now += kLostUs, Slot::unfit, true, taken, false));  // (another's refill runs: waits)
        CHECK(w.See(kEnemy, now += 1, Slot::unfit, true, taken, true));
        for (int i = 0; i < 3 * kTakenRefills; ++i) {
            CHECK(w.See(kEnemy, now += kRefillUs, Slot::unfit, true, taken, true));
        }
        // The dead player goes on and the slot is empty: still ours to fill, the limited way.
        CHECK(w.See(kEnemy, now += kRefillUs, Slot::nobody, true, taken, true));
        CHECK_FALSE(w.See(kEnemy, now += 1, Slot::good, true, taken, true));
        CHECK_FALSE(w.See(kEnemy, now += kTakenSettledUs, Slot::good, true, taken, true));
        // Settled on our Link: an empty slot is its own AI's again.
        CHECK_FALSE(w.See(kEnemy, now += 1, Slot::nobody, true, taken, true));
        CHECK_FALSE(w.See(kEnemy, now += 2 * kLostUs, Slot::nobody, true, taken, true));
    }
}

TEST_CASE("boss aim: NEXT2-274: a body parked 500 m up is out of an enemy's reach, one on a ledge is not") {
    CHECK(CoopBossAim::ParkedAway({-3.5f, 149.6f, -20.7f}, {-1.5f, 649.7f, -20.7f}));
    CHECK_FALSE(CoopBossAim::ParkedAway({-3.5f, 149.6f, -20.7f}, {-1.5f, 149.6f, -20.7f}));
    CHECK_FALSE(CoopBossAim::ParkedAway({0.0f, 0.0f, 0.0f}, {0.0f, 60.0f, 0.0f}));
}

TEST_CASE("boss aim: NEXT2-274: an enemy woken by another player's hit goes at that player") {
    using CoopBossAim::WokenBy;
    constexpr std::uint64_t kEnemy = 0x9000, t0 = 1'000'000;
    const auto yes = [](std::uint8_t) { return true; };
    const auto no = [](std::uint8_t) { return false; };
    WokenBy w;
    SUBCASE("its AI took our Link: the hitter is put in once") {
        CHECK_FALSE(w.See(kEnemy, t0, true, 0, yes));
        w.Hit(kEnemy, 2, t0 + 1);
        CHECK(w.Hitters() == 1u << 2);
        CHECK_FALSE(w.See(kEnemy, t0 + 2, false, 0, no));  // (the refiller is busy)
        CHECK(w.See(kEnemy, t0 + 3, false, 0, yes) == std::uint8_t{2});
        CHECK(w.Hitters() == 0);
        CHECK_FALSE(w.See(kEnemy, t0 + 4, false, 0, yes));
        w.Hit(kEnemy, 3, t0 + 5);  // it has a target: its AI's choice
        CHECK_FALSE(w.See(kEnemy, t0 + 6, false, 0, yes));
    }
    SUBCASE("its AI took the hitter by itself: left alone") {
        CHECK_FALSE(w.See(kEnemy, t0, true, 0, yes));
        w.Hit(kEnemy, 2, t0 + 1);
        CHECK_FALSE(w.See(kEnemy, t0 + 2, true, 0, yes));  // (it has a second to choose)
        CHECK_FALSE(w.See(kEnemy, t0 + 3, false, 2, yes));
        CHECK_FALSE(w.See(kEnemy, t0 + 4, false, 0, yes));
    }
    SUBCASE("it chose nobody in a second: the hitter") {
        CHECK_FALSE(w.See(kEnemy, t0, true, 0, yes));
        w.Hit(kEnemy, 2, t0);
        CHECK(w.See(kEnemy, t0 + WokenBy::kWaitUs, true, 0, yes) == std::uint8_t{2});
    }
    SUBCASE("no body of the hitter to go at, or an enemy not of ours: nothing") {
        w.Hit(kEnemy, 2, t0);  // (never seen)
        CHECK(w.Hitters() == 0);
        CHECK_FALSE(w.See(kEnemy, t0, true, 0, yes));
        w.Hit(kEnemy, 2, t0);
        CHECK_FALSE(w.See(kEnemy, t0 + WokenBy::kForgetUs, false, 0, yes));
        CHECK(w.Hitters() == 0);
        w.Hit(kEnemy, 2, t0);
        w.Keep({});
        CHECK(w.Hitters() == 0);
    }
}

TEST_CASE("boss aim refill: a fake guest sees malloc once, then ActorLink::Set, then SetFromActor, one a frame") {
    using CoopBossAim::Refiller;
    constexpr std::uint64_t kMain = 0x8000000;
    constexpr std::uint64_t kSlot = 0x50000;
    constexpr std::uint64_t kActor = 0x60000;
    constexpr std::uint64_t kBlock = 0x70000;
    FakeGuest g;
    g.Put32(kActor + CoopBossAim::kActorGeneration, 77);
    const Refiller::Read read = [&g](std::uint64_t a, void* o, std::size_t n) { return g.Read(a, o, n); };
    const Refiller::Write write = [&g](std::uint64_t a, const void* i, std::size_t n) { return g.Write(a, i, n); };
    const Refiller::Resolve same = [](std::uint64_t, std::uint8_t) { return Refiller::Now{kSlot, kActor}; };
    Refiller r;
    CHECK_FALSE(r.Next(kMain, 0, same, read, write).has_value());  // no ask
    r.Ask(kBoss, kSlot, 2, kActor, 0);
    const auto m = r.Next(kMain, 1, same, read, write);
    REQUIRE(m);
    CHECK(m->function == kMain + CoopBossAim::kMalloc);
    CHECK(m->x[0] == CoopBossAim::kScratchSize);
    CHECK_FALSE(r.Next(kMain, 2, same, read, write).has_value());  // its call in flight
    r.Done(kBlock);
    CHECK(r.Block() == kBlock);
    const auto set = r.Next(kMain, 3, same, read, write);
    REQUIRE(set);
    CHECK(set->function == kMain + CoopBossAim::kActorLinkSet);
    CHECK(set->x[0] == kBlock + CoopBossAim::kSlotLink);
    CHECK(set->x[1] == kActor);
    CHECK(set->x[2] == 0);
    CHECK(g.Get32(kBlock + 0x18) == 0xffffffffu);  // an unbound link
    g.Put32(kBlock + 0x18, 77);  // the game's Set bound it
    r.Done(1);
    const auto put = r.Next(kMain, 4, same, read, write);
    REQUIRE(put);
    // A261: the call that takes the actor's place and keeps following it (main+0x88efe0): slot, our link, the options.
    CHECK(put->function == kMain + CoopBossAim::kSetTargetActor);
    CHECK(put->x[0] == kSlot);
    CHECK(put->x[1] == kBlock + CoopBossAim::kSlotLink);
    REQUIRE(put->x[2] == kBlock + CoopBossAim::kScratchOptions);
    CHECK(g.bytes[put->x[2]] == 0);      // the slot's flags are not kept
    CHECK(g.bytes[put->x[2] + 1] == 1);  // follow the actor
    CHECK(g.bytes[put->x[2] + 2] == 1);  // this one has no perception at all: unseen, or its place would never move
    CHECK(g.Get32(put->x[2] + 4) == 0);
    CHECK(CoopBossAim::kSetTargetActor == 0x88efe0);
    r.Done(0);
    CHECK(r.Refilled() == 1);
    CHECK_FALSE(r.Next(kMain, 5, same, read, write).has_value());  // done
    // The next ask needs no malloc: the block stays.
    r.Ask(kBoss, kSlot, 2, kActor, 6);
    const auto set2 = r.Next(kMain, 7, same, read, write);
    REQUIRE(set2);
    CHECK(set2->function == kMain + CoopBossAim::kActorLinkSet);
}

// A261, NEXT241: an Iron Knuckle has no sight (sense 1), only sense 0. Asked for sight, the game never renewed the place
// of the player it was given, and it struck the floor where he had stood.
TEST_CASE("boss aim refill: the target is followed with sight, or with sense 0 by an enemy without sight") {
    using CoopBossAim::Refiller;
    constexpr std::uint64_t kMain = 0x8000000, kSlot = 0x50028, kActor = 0x60000, kBlock = 0x70000;
    constexpr std::uint64_t kEnemy = 0x80000, kParts = 0x81000, kPerception = 0x82000, kSense = 0x83000;
    for (const bool sight : {false, true}) {
        CAPTURE(sight);
        FakeGuest g;
        const auto put64 = [&g](std::uint64_t a, std::uint64_t v) { g.Write(a, &v, sizeof v); };
        put64(kSlot - 0x28 + 0x18, kEnemy);
        put64(kEnemy + 0x270, kParts);
        put64(kParts + 0x330, kPerception);
        put64(kPerception + 0x40, kSense);
        if (sight) put64(kPerception + 0x48, kSense + 0x100);
        g.Put32(kActor + CoopBossAim::kActorGeneration, 77);
        const Refiller::Read read = [&g](std::uint64_t a, void* o, std::size_t n) { return g.Read(a, o, n); };
        const Refiller::Write write = [&g](std::uint64_t a, const void* i, std::size_t n) { return g.Write(a, i, n); };
        const Refiller::Resolve same = [](std::uint64_t, std::uint8_t) { return Refiller::Now{kSlot, kActor}; };
        Refiller r;
        r.Ask(kBoss, kSlot, 0, kActor, 0);
        REQUIRE(r.Next(kMain, 1, same, read, write));
        r.Done(kBlock);
        REQUIRE(r.Next(kMain, 2, same, read, write));
        g.Put32(kBlock + 0x18, 77);
        r.Done(1);
        const auto put = r.Next(kMain, 3, same, read, write);
        REQUIRE(put);
        CHECK(put->function == kMain + CoopBossAim::kSetTargetActor);
        if (sight) {
            // fix-phantom-target-set-r7-0152: the game's own options (00 01 00 00, sense 1, 1.0f).
            CHECK(put->x[2] == kMain + CoopBossAim::kSetTargetOptions);
            CHECK(CoopBossAim::kSetTargetOptions == 0x4d414a0);
            continue;
        }
        REQUIRE(put->x[2] == kBlock + CoopBossAim::kScratchOptions);
        CHECK(g.bytes[put->x[2] + 1] == 1);  // follow
        CHECK(g.bytes[put->x[2] + 2] == 0);  // while it senses him, as the game's own targets: it can lose him
        // The game's tick: the sense of the options must be one the enemy has.
        const std::uint32_t sense = g.Get32(put->x[2] + 4);
        std::uint64_t has = 0;
        g.Read(kPerception + 0x40 + 8 * std::uint64_t{sense}, &has, sizeof has);
        CHECK(has != 0);
    }
}

TEST_CASE("boss aim refill: an unbound link (the actor went) is dropped, a call that never came back is asked again") {
    using CoopBossAim::Refiller;
    constexpr std::uint64_t kMain = 0x8000000;
    FakeGuest g;
    g.Put32(0x60000 + CoopBossAim::kActorGeneration, 5);
    const Refiller::Read read = [&g](std::uint64_t a, void* o, std::size_t n) { return g.Read(a, o, n); };
    const Refiller::Write write = [&g](std::uint64_t a, const void* i, std::size_t n) { return g.Write(a, i, n); };
    const Refiller::Resolve same = [](std::uint64_t, std::uint8_t) { return Refiller::Now{0x50000, 0x60000}; };
    Refiller r;
    r.Ask(kBoss, 0x50000, 2, 0x60000, 0);
    REQUIRE(r.Next(kMain, 0, same, read, write));  // malloc
    CHECK_FALSE(r.Next(kMain, CoopBossAim::kStepUs - 1, same, read, write).has_value());
    const auto again = r.Next(kMain, CoopBossAim::kStepUs, same, read, write);  // never came back: asked again
    REQUIRE(again);
    CHECK(again->function == kMain + CoopBossAim::kMalloc);
    r.Done(0x70000);
    REQUIRE(r.Next(kMain, CoopBossAim::kStepUs + 1, same, read, write));  // Set
    r.Done(1);                                                       // but the link stays unbound (-1)
    std::string said;
    CHECK_FALSE(r.Next(kMain, CoopBossAim::kStepUs + 2, same, read, write, &said).has_value());
    CHECK_FALSE(said.empty());
    CHECK(r.Refilled() == 0);
}

namespace {
// An actor of generation `gen` at `actor`, its record at `record` naming it, as the game's create leaves them.
void PutActor(FakeGuest& g, std::uint64_t actor, std::uint64_t record, std::uint32_t gen) {
    g.Put32(actor + CoopActorLive::kGeneration, gen);
    g.Put32(actor + CoopActorLive::kState, 4);
    g.Write(actor + CoopActorLive::kRecord, &record, sizeof record);
    g.Write(record + CoopActorLive::kRecordActor, &actor, sizeof actor);
    g.Put32(record + CoopActorLive::kRecordGeneration, gen);
}
}  // namespace

// fix-crash-gohma-fight-update-0152: ActorLink::Set copies the record and generation of any address it is given.
TEST_CASE("actor live: only an actor its own record still names passes") {
    constexpr std::uint64_t kActor = 0x60000, kRecord = 0x90000;
    FakeGuest g;
    PutActor(g, kActor, kRecord, 77);
    CHECK(CoopActorLive::LiveIn(g, kActor));
    CHECK_FALSE(CoopActorLive::LiveIn(g, 0));
    for (std::uint32_t state = 7; state <= 11; ++state) {  // being deleted
        g.Put32(kActor + CoopActorLive::kState, state);
        CHECK_FALSE(CoopActorLive::LiveIn(g, kActor));
    }
    g.Put32(kActor + CoopActorLive::kState, 6);  // asleep: still there
    CHECK(CoopActorLive::LiveIn(g, kActor));
    g.Put32(kRecord + CoopActorLive::kRecordGeneration, 78);  // the record went to a newer actor
    CHECK_FALSE(CoopActorLive::LiveIn(g, kActor));
    PutActor(g, kActor, kRecord, 77);
    const std::uint64_t none = 0;
    g.Write(kRecord + CoopActorLive::kRecordActor, &none, sizeof none);  // the delete cleared the record
    CHECK_FALSE(CoopActorLive::LiveIn(g, kActor));
    PutActor(g, kActor, kRecord, 0xffffffffu);
    CHECK_FALSE(CoopActorLive::LiveIn(g, kActor));
    // Freed and used again: +0x1b0 is not an address any more (the crash: a read through it).
    const auto freed = [&g](std::uint64_t a, void* o, std::size_t n) { return a < 0x1000000 && g.Read(a, o, n); };
    PutActor(g, kActor, kRecord, 77);
    CHECK(CoopActorLive::Live(kActor, freed));
    const std::uint64_t garbage = 0x3f8000003f800000;
    g.Write(kActor + CoopActorLive::kRecord, &garbage, sizeof garbage);
    CHECK_FALSE(CoopActorLive::Live(kActor, freed));
}

TEST_CASE("boss aim refill: a boss or a player no longer this frame's gets no call") {
    using CoopBossAim::Refiller;
    constexpr std::uint64_t kMain = 0x8000000, kActor = 0x60000, kBlock = 0x70000, kSlot = 0x50000;
    FakeGuest g;
    g.Put32(kActor + CoopBossAim::kActorGeneration, 77);
    const Refiller::Read read = [&g](std::uint64_t a, void* o, std::size_t n) { return g.Read(a, o, n); };
    const Refiller::Write write = [&g](std::uint64_t a, const void* i, std::size_t n) { return g.Write(a, i, n); };
    // The player gone, their actor another one, the boss gone (a scene change), its slot elsewhere.
    for (const Refiller::Now later : {Refiller::Now{kSlot, 0}, {kSlot, 0x61000}, {0, kActor}, {0x51000, kActor}}) {
        for (const int steps : {0, 1, 2}) {  // calls made before it goes: none, malloc, malloc + link
            Refiller::Now now{kSlot, kActor};
            const Refiller::Resolve frame = [&now](std::uint64_t boss, std::uint8_t player) {
                CHECK(boss == kBoss);
                CHECK(player == 2);
                return now;
            };
            Refiller r;
            r.Ask(kBoss, kSlot, 2, kActor, 0);
            if (steps >= 1) {
                REQUIRE(r.Next(kMain, 1, frame, read, write));
                r.Done(kBlock);
            }
            if (steps >= 2) {
                REQUIRE(r.Next(kMain, 2, frame, read, write));
                g.Put32(kBlock + 0x18, 77);  // the game's Set bound it: block and freed actor still agree
                r.Done(1);
            }
            now = later;
            std::string said;
            CHECK_FALSE(r.Next(kMain, 3, frame, read, write, &said).has_value());
            CHECK_FALSE(said.empty());
            now = {kSlot, kActor};
            CHECK_FALSE(r.Next(kMain, 4, frame, read, write).has_value());  // dropped, not kept
            CHECK(r.Refilled() == 0);
        }
    }
}

TEST_CASE("boss aim refill: a forgotten ask makes no call, and a call in flight never counts for a new ask") {
    using CoopBossAim::Refiller;
    constexpr std::uint64_t kMain = 0x8000000, kActor = 0x60000, kBlock = 0x70000, kSlot = 0x50000;
    FakeGuest g;
    const Refiller::Read read = [&g](std::uint64_t a, void* o, std::size_t n) { return g.Read(a, o, n); };
    const Refiller::Write write = [&g](std::uint64_t a, const void* i, std::size_t n) { return g.Write(a, i, n); };
    const Refiller::Resolve same = [](std::uint64_t, std::uint8_t) { return Refiller::Now{kSlot, kActor}; };
    Refiller r;
    r.Ask(kBoss, kSlot, 2, kActor, 0);
    REQUIRE(r.Next(kMain, 1, same, read, write));
    r.Done(kBlock);
    r.Forget();
    CHECK_FALSE(r.Next(kMain, 2, same, read, write).has_value());
    r.Ask(kBoss, kSlot, 2, kActor, 3);
    REQUIRE(r.Next(kMain, 4, same, read, write));  // link, in flight
    r.Ask(kBoss, 0x52000, 3, 0x62000, 5);          // not taken
    r.Done(1);
    const auto put = r.Next(kMain, 6, same, read, write);
    CHECK((!put || put->x[0] == kSlot));
}

// design-boss-darklink-morpha-0144 phase C1: Morpha and her tentacles go at every player on land; the grab keeps ours.
TEST_CASE("boss aim C1: Morpha and her tentacles are steered with boss_steer_all, with a land filter") {
    CHECK(CoopBossAim::Steered(CoopBossAim::kMorpha, true));
    CHECK(CoopBossAim::Steered(CoopBossAim::kMorphaTentacle, true));
    CHECK_FALSE(CoopBossAim::Steered(CoopBossAim::kMorpha, false));
    CHECK_FALSE(CoopBossAim::NotSteeredWhy(CoopBossAim::kMorpha).has_value());
    CHECK(CoopBossAim::LandOnly(CoopBossAim::kMorpha));
    CHECK_FALSE(CoopBossAim::LandOnly("Enemy_DungeonBoss_Gohma"));
    CHECK_FALSE(CoopBossAim::LandOnly(CoopBossAim::kMorphaTentacle));  // its own search
    CHECK_FALSE(CoopBossAim::FollowsRoot(CoopBossAim::kMorphaTentacle));
    CHECK_FALSE(CoopBossAim::FollowsRoot(CoopBossAim::kMorpha));
    CHECK_FALSE(CoopBossAim::FollowsRoot("Enemy_DungeonBoss_BongoBongo"));
}

TEST_CASE("boss aim: Bongo Bongo's hands follow their body's pick, each with its own order") {
    for (const auto hand : {CoopBossAim::kBongoLeftHand, CoopBossAim::kBongoRightHand}) {
        CHECK(CoopBossAim::Steered(hand, true));
        CHECK_FALSE(CoopBossAim::Steered(hand, false));
        CHECK_FALSE(CoopBossAim::NotSteeredWhy(hand).has_value());
        REQUIRE(CoopBossAim::FollowsRoot(hand));
        CHECK(*CoopBossAim::FollowsRoot(hand) == CoopBossAim::kBongo);
        // The order is read from the body's carried keys.
        REQUIRE(CoopBossAim::PartOrderKey(hand));
        const auto id = CoopBrainState::KeyId(*CoopBossAim::PartOrderKey(hand));
        CHECK(std::any_of(std::begin(CoopBrainState::kKeys), std::end(CoopBrainState::kKeys),
                          [&](const auto& k) { return k.boss == CoopBossAim::kBongo && k.id == id; }));
    }
    CHECK(*CoopBossAim::PartOrderKey(CoopBossAim::kBongoLeftHand) !=
          *CoopBossAim::PartOrderKey(CoopBossAim::kBongoRightHand));
    CHECK_FALSE(CoopBossAim::PartOrderKey(CoopBossAim::kMorphaTentacle));
    for (const std::int32_t order : {0, 1, 4, 5, 6, 8, 11, 13}) {  // punch, swipe, crush, ...: the pick
        CHECK_FALSE(CoopBossAim::HandKeepsOurLink(order, true, false));
    }
    CHECK(CoopBossAim::HandKeepsOurLink(CoopBossAim::kHandClench, true, true));
    CHECK(CoopBossAim::HandKeepsOurLink(CoopBossAim::kHandClench, std::nullopt, false));
    CHECK(CoopBossAim::HandKeepsOurLink(CoopBossAim::kHandClap, true, false));
    CHECK_FALSE(CoopBossAim::HandKeepsOurLink(CoopBossAim::kHandClap, true, true));
    // The clench is over but its order still stands in the blackboard: the pick again.
    CHECK_FALSE(CoopBossAim::HandKeepsOurLink(CoopBossAim::kHandClench, false, false));
}

TEST_CASE("boss aim: a hand listed before its body is picked for after it") {
    const std::vector<std::string_view> actors{CoopBossAim::kBongoLeftHand, "Enemy_DungeonBoss_Gohma",
                                               CoopBossAim::kBongo, CoopBossAim::kBongoRightHand};
    CHECK(CoopBossAim::RootsFirst(actors) == std::vector<std::size_t>{1, 2, 0, 3});
    CHECK(CoopBossAim::RootsFirst({}).empty());
}

TEST_CASE("boss aim: a pick that changes in a hand's attack waits for its end, the grab takes our Link at once") {
    CoopBossAim::TargetGate gate;
    constexpr std::uint64_t kHand = 0x70000, kLink = 0x100, kP2 = 0x200, kP3 = 0x300;
    std::uint64_t t = 10'000'000;
    const auto judge = [&](std::uint64_t want, std::uint64_t current, bool our_link, bool attacking) {
        CoopBossAim::TargetGate::Frame f;
        f.want = want;
        f.current = current;
        f.attacking = attacking;
        f.close = CoopBossAim::PartPickAtOnce(our_link, attacking);
        return gate.Judge(kHand, t, f);
    };
    using V = CoopBossAim::TargetGate::Verdict;
    REQUIRE(judge(kP2, kLink, false, false) == V::set);
    gate.Did(kHand, kP2, t);
    t += 100'000;
    CHECK(judge(kP3, kP2, false, true) == V::held_attack);  // the punch at P2 stays at P2
    CHECK(judge(kP3, kP2, false, false) == V::set);         // over: P3, with no second dwell
    gate.Did(kHand, kP3, t);
    t += 100'000;
    CHECK(judge(kLink, kP3, true, true) == V::set);  // the clench has begun: our Link now
    gate.Did(kHand, kLink, t);
    t += 100'000;
    CHECK(judge(kP3, kLink, false, false) == V::set);  // and back to the pick before the next attack
}

TEST_CASE("boss aim: a Morpha tentacle's target is never set from outside (it would end itself)") {
    using Gate = CoopBossAim::TargetGate;
    const auto judge = [](std::string_view actor, std::uint64_t at, bool force, bool close) {
        Gate gate;
        Gate::Frame f;
        f.want = 0x5000;
        f.current = 0x4000;  // awake, at the target of its own search
        f.attacking = false;
        f.force = force;
        f.close = close;
        f.own_target = CoopBossAim::KeepsOwnTarget(actor);
        return gate.Judge(kBoss, at, f);
    };
    for (const bool force : {false, true}) {
        for (const bool close : {false, true}) {
            CHECK(judge(CoopBossAim::kMorphaTentacle, 1'000'000, force, close) == Gate::Verdict::none);
            CHECK(judge(CoopBossAim::kMeg, 1'000'000, force, close) == Gate::Verdict::none);  // meg-wipe-0153
            CHECK(judge(CoopBossAim::kMorpha, 1'000'000, force, close) == Gate::Verdict::set);  // her body: as before
        }
    }
    CHECK_FALSE(CoopBossAim::KeepsOwnTarget("Enemy_DungeonBoss_Volvagia"));
}

TEST_CASE("boss aim C1: a swimmer is filtered out, nobody on land -> our own Link") {
    Policy p;
    const proto::Vec3 boss{0, 0, 0};
    // P2 swims nearest, P3 on land farther: P3.
    std::vector<Candidate> c{At(0, 20.0f), At(2, 2.0f), At(3, 10.0f)};
    CoopBossAim::FilterLand(c, 1u << 2);
    auto pick = p.Choose(kBoss, boss, c);
    REQUIRE(pick);
    CHECK(pick->player == 3);
    // Both others swim: our own Link (always a candidate, even in the water: the game reads it itself).
    c = {At(0, 20.0f), At(2, 2.0f), At(3, 10.0f)};
    CoopBossAim::FilterLand(c, (1u << 2) | (1u << 3) | 1u);
    pick = p.Choose(kBoss, boss, c);
    REQUIRE(pick);
    CHECK(pick->player == 0);
    // The sample's InWater bit (kAsVarMoveBools[1]) is what says swimming; the others do not.
    CHECK(CoopBossAim::InWaterBits(1u << 1));
    CHECK_FALSE(CoopBossAim::InWaterBits(1u << 0));  // InAir
    CHECK_FALSE(CoopBossAim::InWaterBits(0));
}

TEST_CASE("boss aim C1: in the Spin (grab) Morpha and her tentacles keep our Link") {
    CHECK(CoopBossAim::KeepsOurLink(CoopBossAim::kMorpha, CoopBossAim::kMorphaSpin));
    CHECK(CoopBossAim::KeepsOurLink(CoopBossAim::kMorphaTentacle, CoopBossAim::kMorphaSpin));
    CHECK_FALSE(CoopBossAim::KeepsOurLink(CoopBossAim::kMorpha, 0));  // Slam
    CHECK_FALSE(CoopBossAim::KeepsOurLink(CoopBossAim::kMorpha, 4));  // Swarm
    CHECK_FALSE(CoopBossAim::KeepsOurLink(CoopBossAim::kMorpha, std::nullopt));  // not read: steered
    CHECK_FALSE(CoopBossAim::KeepsOurLink("Enemy_DungeonBoss_Gohma", CoopBossAim::kMorphaSpin));
    Policy p;
    const proto::Vec3 boss{0, 0, 0};
    std::vector<Candidate> c{At(0, 30.0f), At(2, 1.0f)};
    CoopBossAim::FilterOurLink(c);
    const auto pick = p.Choose(kBoss, boss, c, {}, true);  // even held, the grab takes our Link
    REQUIRE(pick);
    CHECK(pick->player == 0);
}

TEST_CASE("boss aim B-GRAB: in the Spin she may pick a player who runs a tentacle, whose game grabs its own Link") {
    Policy p;
    const proto::Vec3 boss{0, 0, 0};
    // P2 runs a tentacle in their game (bit 2), P3 runs none: P2 nearest stays ok, P3 does not.
    std::vector<Candidate> c{At(0, 30.0f), At(2, 1.0f), At(3, 0.5f)};
    CoopBossAim::FilterGrab(c, 1u << 2);
    CHECK(c[0].ok);
    CHECK(c[1].ok);
    CHECK_FALSE(c[2].ok);
    auto pick = p.Choose(kBoss, boss, c);
    REQUIRE(pick);
    CHECK(pick->player == 2);
    // Nobody else runs one: our Link only (the rule before, FilterOurLink).
    Policy q;
    c = {At(0, 30.0f), At(2, 1.0f), At(3, 0.5f)};
    CoopBossAim::FilterGrab(c, 0);
    pick = q.Choose(kBoss, boss, c);
    REQUIRE(pick);
    CHECK(pick->player == 0);
    // A player number past the mask is never ok.
    c = {At(0, 30.0f), At(40, 1.0f)};
    CoopBossAim::FilterGrab(c, 0xffffffffu);
    CHECK_FALSE(c[1].ok);
}

TEST_CASE("boss aim C1: the pick is kept through an attack, chosen anew between attacks") {
    Policy p;
    CoopBossAim::AttackHold hold;
    const proto::Vec3 boss{0, 0, 0};
    constexpr std::uint64_t kSlam = 0, kSwarm = std::uint64_t{4} << 32;
    std::uint64_t t = 1'000'000;
    std::vector<Candidate> c{At(0, 10.0f), At(2, 5.0f)};
    CHECK_FALSE(hold.Held(kBoss, t, kSlam));  // her first attack keys: a boundary
    auto pick = p.Choose(kBoss, boss, c, {}, hold.Held(kBoss, t, kSlam));
    REQUIRE(pick);
    CHECK(pick->player == 2);
    // In the attack: our Link walks up to 4 m (nearer, but past kCloseM), and hits her: she stays on P2.
    t += CoopBossAim::kAttackWindowUs;
    c[0].at[0] = 4.0f;
    CoopBossAim::Mood hit;
    hit.hitter = 0;
    REQUIRE(hold.Held(kBoss, t, kSlam));
    pick = p.Choose(kBoss, boss, c, hit, hold.Held(kBoss, t, kSlam));
    REQUIRE(pick);
    CHECK(pick->player == 2);
    CHECK_FALSE(pick->changed);
    // P2 goes into the water in the attack: no longer a candidate, so the hold lets go (never a swimmer).
    {
        auto w = c;
        CoopBossAim::FilterLand(w, 1u << 2);
        pick = p.Choose(kBoss, boss, w, {}, true);
        REQUIRE(pick);
        CHECK(pick->player == 0);
        pick = p.Choose(kBoss, boss, c, {}, false);  // back on land, nearer rule again: our Link (4 m)
        REQUIRE(pick);
        CHECK(pick->player == 0);
        c[0].at[0] = 10.0f;
        c[1].at[0] = 5.0f;
        pick = p.Choose(kBoss, boss, c, {}, false);
        REQUIRE(pick);
        CHECK(pick->player == 2);
    }
    // The next attack (her keys change): the pick is chosen anew.
    t += 1'000'000;
    c[0].at[0] = 1.0f;
    CHECK_FALSE(hold.Held(kBoss, t, kSwarm));
    pick = p.Choose(kBoss, boss, c, {}, false);
    REQUIRE(pick);
    CHECK(pick->player == 0);
    CHECK(pick->changed);
    // Keys that never move: held at most kAttackHoldMaxUs, then the plain rule.
    CHECK(hold.Held(kBoss, t + CoopBossAim::kAttackWindowUs, kSwarm));
    CHECK_FALSE(hold.Held(kBoss, t + CoopBossAim::kAttackHoldMaxUs, kSwarm));
    // Keys not read: never held, and the state is dropped.
    CHECK_FALSE(hold.Held(kBoss, t + 1, std::nullopt));
    CHECK_FALSE(hold.Held(kBoss, t + 2, kSwarm));  // fresh again: a boundary
}

// fix-boss-owner-fight-0151: the leader's real boss is re-targeted only between its own moves.
TEST_CASE("boss aim gate: no new target mid-attack, none against the game's own choice, at most one per dwell") {
    using CoopBossAim::TargetGate;
    using V = TargetGate::Verdict;
    constexpr std::uint64_t kLink = 0xA0, kP2 = 0xB0;
    TargetGate gate;
    std::uint64_t t = 1'000'000;
    // The fight's first pick goes in at once (nothing held yet).
    CHECK(gate.Judge(kBoss, t, {kP2, kLink, false, false}) == V::set);
    gate.Did(kBoss, kP2, t);
    // Our Set lands next frame: not counted as the game's choice.
    t += 16'000;
    CHECK(gate.Judge(kBoss, t, {kP2, kP2, false, false}) == V::none);
    CHECK(gate.GameChoices() == 0);
    // The owner hits (the hitter rule picks our Link) while the boss attacks P2: held for the whole attack.
    for (int f = 0; f < 600; ++f) {
        t += 16'000;
        CHECK(gate.Judge(kBoss, t, {kLink, kP2, true, false}) == V::held_attack);
    }
    // Between moves, past the dwell: the new pick goes in, once.
    t += 16'000;
    CHECK(gate.Judge(kBoss, t, {kLink, kP2, false, false}) == V::set);
    gate.Did(kBoss, kLink, t);
    // A pick change right after (a nearer player): held for kGateDwellUs, even between moves.
    t += 16'000;
    CHECK(gate.Judge(kBoss, t, {kP2, kLink, false, false}) == V::held_dwell);
    t += CoopBossAim::kGateDwellUs;
    CHECK(gate.Judge(kBoss, t, {kP2, kLink, false, false}) == V::set);
    gate.Did(kBoss, kP2, t);
    t += 16'000;
    CHECK(gate.Judge(kBoss, t, {kP2, kP2, false, false}) == V::none);
}

TEST_CASE("boss aim gate: the game's own node choosing again is put back once, never 4 a second") {
    using CoopBossAim::TargetGate;
    using V = TargetGate::Verdict;
    constexpr std::uint64_t kLink = 0xA0, kP2 = 0xB0;
    // One second at 60 frames: the policy wants P2, the game's node writes our Link back each frame we put P2.
    // b0a24009a's rule (want_set: put back while sets < kSetsPerSecond) wrote kSetsPerSecond times: the boss's
    // target swapped 8 times in that second (ours, then the game's, each time), its AI restarting its plan each time.
    std::uint32_t old_sets = 0;
    {
        std::uint64_t current = kLink;
        for (int f = 0; f < 60; ++f) {
            if (current != kP2 && old_sets < CoopBossAim::kSetsPerSecond) {
                ++old_sets;
                current = kP2;
            } else {
                current = kLink;  // the game's node chooses our Link again
            }
        }
    }
    CHECK(old_sets == CoopBossAim::kSetsPerSecond);
    TargetGate gate;
    std::uint64_t t = 5'000'000;
    std::uint64_t current = kLink;
    std::uint32_t sets = 0;
    REQUIRE(gate.Judge(kBoss, t, {kP2, current, false, false}) == V::set);
    gate.Did(kBoss, kP2, t);
    ++sets;
    current = kP2;
    for (int f = 1; f < 60; ++f) {
        t += 16'666;
        if (f == 2) current = kLink;  // the game's own node chooses our Link
        const auto v = gate.Judge(kBoss, t, {kP2, current, false, false});
        if (v == V::set || v == V::reassert) {
            gate.Did(kBoss, kP2, t);
            ++sets;
            current = kP2;
        }
    }
    // fix-boss-target-t1b-0151: the first Set, then one re-set the frame after the game's write (f == 3).
    CHECK(sets == 2);
    CHECK(gate.GameChoices() == 1);
    CHECK(gate.Reasserts(kBoss) == 1);
    // The idle keeper's same-actor re-set waits for the gate too (never mid-attack). The game chooses our Link again
    // and the policy now wants our Link too: no reassert, the dwell from that write holds first.
    t += 16'666;
    CHECK(gate.Judge(kBoss, t, {kLink, kLink, false, false}) == V::none);
    CHECK(gate.Judge(kBoss, t, {kLink, kLink, false, true}) == V::held_dwell);
    t += CoopBossAim::kGateDwellUs;
    CHECK(gate.Judge(kBoss, t, {kLink, kLink, true, true}) == V::held_attack);
    CHECK(gate.Judge(kBoss, t, {kLink, kLink, false, true}) == V::set);
    // Attack not read (a boss whose samples carry no attack): the dwell alone holds.
    TargetGate g2;
    CHECK(g2.Judge(kBoss, 1'000, {kP2, kLink, std::nullopt, false}) == V::set);
    g2.Did(kBoss, kP2, 1'000);
    CHECK(g2.Judge(kBoss, 17'000, {kLink, kP2, std::nullopt, false}) == V::held_dwell);
    g2.Keep({});
    CHECK(g2.Judge(kBoss, 33'000, {kLink, kP2, std::nullopt, false}) == V::set);  // forgotten: a new fight
}

TEST_CASE("boss aim T1: candidates from sampled places keep a swinging player picked (profileB 11793-12014)") {
    // Barinade 13.5 m from P1, 15.4 m from our Link. Today P1's real-Player copy is parked 500 m up on 5 frames in 6
    // (their actions): read from the copy, P1 drops out and the pick flips to our Link (20 flips in ~20 s).
    const proto::Vec3 boss{0, 0, 0};
    const proto::Vec3 p1{13.5f, 0, 0};
    const auto run = [&](bool from_place) {
        Policy p;
        int back_to_ours = 0;
        std::optional<std::uint8_t> was;
        for (int frame = 0; frame < 120; ++frame) {
            std::vector<Candidate> c{At(0, 15.4f)};
            const bool copy_here = frame % 6 == 0;
            if (from_place) {
                if (const auto k = CoopBossAim::FromPlace(1, false, p1)) c.push_back(*k);
            } else if (copy_here) {
                c.push_back(Candidate{1, p1, true});
            }
            const auto pick = p.Choose(kBoss, boss, c);
            REQUIRE(pick);
            if (was && *was == 1 && pick->player == 0) ++back_to_ours;
            was = pick->player;
        }
        return back_to_ours;
    };
    CHECK(run(false) > 0);   // today's read of the copy
    CHECK(run(true) == 0);   // T1: never back to our Link
    // Unfightable (downed, away) or no body to aim at: no candidate.
    CHECK_FALSE(CoopBossAim::FromPlace(1, true, p1).has_value());
    CHECK_FALSE(CoopBossAim::FromPlace(1, false, std::nullopt).has_value());
}

TEST_CASE("boss aim T1b: a player who comes within 3 m takes the pick at once, held or hit") {
    const proto::Vec3 boss{0, 0, 0};
    // P1 picked at 12 m; P2 enters at 2.5 m in an attack (hold) and while P1 is the hitter: P2 is the pick now.
    for (const bool hold : {false, true}) {
        Policy p;
        std::vector<Candidate> c{At(1, 12.0f)};
        auto pick = p.Choose(kBoss, boss, c);
        REQUIRE(pick);
        CHECK(pick->player == 1);
        CHECK_FALSE(pick->close);
        c.push_back(At(2, 2.5f));
        CoopBossAim::Mood mood;
        mood.hitter = std::uint8_t{1};
        pick = p.Choose(kBoss, boss, c, mood, hold);
        REQUIRE(pick);
        CHECK(pick->player == 2);
        CHECK(pick->changed);
        CHECK(pick->close);
        // A third player nearer still, also within 3 m: P2 stays (no swapping between two close players).
        c.push_back(At(3, 1.0f));
        pick = p.Choose(kBoss, boss, c, {}, hold);
        REQUIRE(pick);
        CHECK(pick->player == 2);
        CHECK_FALSE(pick->changed);
        CHECK_FALSE(pick->close);  // a kept pick waits for the gate (only the close rule's new pick skips it)
    }
    // Not fit (downed, away: not ok) or past 3 m: no override, the hold keeps P1.
    Policy p;
    std::vector<Candidate> c{At(1, 12.0f)};
    REQUIRE(p.Choose(kBoss, boss, c));
    c.push_back(At(2, 2.5f, false));
    c.push_back(At(3, 3.5f));
    const auto pick = p.Choose(kBoss, boss, c, {}, true);
    REQUIRE(pick);
    CHECK(pick->player == 1);
    // The gate lets a new close pick in mid-attack and within the dwell; a far one waits.
    using CoopBossAim::TargetGate;
    using V = TargetGate::Verdict;
    constexpr std::uint64_t kP1 = 0xA0, kP2 = 0xB0;
    TargetGate gate;
    REQUIRE(gate.Judge(kBoss, 1'000, {kP1, 0xC0, false, false}) == V::set);
    gate.Did(kBoss, kP1, 1'000);
    CHECK(gate.Judge(kBoss, 17'000, {kP2, kP1, true, false, false}) == V::held_attack);
    CHECK(gate.Judge(kBoss, 33'000, {kP2, kP1, true, false, true}) == V::set);
    gate.Did(kBoss, kP2, 33'000);
    CHECK(gate.Judge(kBoss, 49'000, {kP2, kP2, true, false, true}) == V::none);
}

TEST_CASE("boss aim: a close player and a hitter farther off never trade the pick frame by frame") {
    const proto::Vec3 boss{0, 0, 0};
    const auto run = [&](Policy& p, const std::vector<Candidate>& c, const CoopBossAim::Mood& mood, int frames) {
        std::pair<std::uint8_t, int> last{0, 0};  // who at the end, how often the pick changed
        for (int f = 0; f < frames; ++f) {
            const auto pick = p.Choose(kBoss, boss, c, mood);
            REQUIRE(pick);
            last.first = pick->player;
            last.second += pick->changed ? 1 : 0;
        }
        return last;
    };
    using Is = std::pair<std::uint8_t, int>;
    CoopBossAim::Mood none, hit, again;
    hit.hitter = again.hitter = std::uint8_t{2};
    hit.hit_at = 1'000;
    again.hit_at = 2'000;
    SUBCASE("P1 stands close, P2 hits from afar: one change to P2, one back when the hit is over") {
        Policy p;
        const std::vector<Candidate> c{At(1, 1.0f), At(2, 12.0f)};
        CHECK(run(p, c, none, 5) == Is{1, 1});
        CHECK(run(p, c, hit, 240) == Is{2, 1});
        CHECK(run(p, c, again, 240) == Is{2, 0});  // a next hit keeps P2
        CHECK(run(p, c, none, 60) == Is{1, 1});
    }
    SUBCASE("P1 comes close after P2's hit: P1 until P2 hits again") {
        Policy p;
        std::vector<Candidate> c{At(1, 14.0f), At(2, 12.0f)};
        CHECK(run(p, c, hit, 5) == Is{2, 1});
        c[0] = At(1, 2.0f);
        CHECK(run(p, c, hit, 200) == Is{1, 1});
        CHECK(run(p, c, again, 200) == Is{2, 1});
        // P1 at the edge of 3 m does not come close anew each step; from past 5 m P1 does.
        int changes = 0;
        for (int f = 0; f < 60; ++f) {
            c[0] = At(1, f % 2 == 0 ? 3.2f : 2.8f);
            changes += run(p, c, again, 1).second;
        }
        CHECK(changes == 0);
        c[0] = At(1, 5.5f);
        CHECK(run(p, c, again, 1) == Is{2, 0});
        c[0] = At(1, 2.8f);
        CHECK(run(p, c, again, 60) == Is{1, 1});
    }
    SUBCASE("two players crossing the 3 m edge in turns keep the one picked") {
        Policy p;
        int changes = 0;
        for (int f = 0; f < 60; ++f) {
            const bool odd = f % 2 != 0;
            changes += run(p, {At(1, odd ? 3.1f : 2.9f), At(2, odd ? 2.9f : 3.1f)}, none, 1).second;
        }
        CHECK(changes == 1);
    }
    SUBCASE("a hit in the boss's attack counts when the attack ends") {
        Policy p;
        const std::vector<Candidate> c{At(1, 1.0f), At(2, 12.0f)};
        CHECK(run(p, c, none, 1) == Is{1, 1});
        auto pick = p.Choose(kBoss, boss, c, hit, true);
        REQUIRE(pick);
        CHECK(pick->player == 1);
        CHECK(run(p, c, hit, 60) == Is{2, 1});
    }
    SUBCASE("the kept player comes close in the held attack, after the hit: the close one keeps the pick") {
        Policy p;
        std::vector<Candidate> c{At(1, 10.0f), At(2, 12.0f)};
        CHECK(run(p, c, none, 1) == Is{1, 1});
        REQUIRE(p.Choose(kBoss, boss, c, hit, true));
        c[0] = At(1, 2.0f);
        REQUIRE(p.Choose(kBoss, boss, c, hit, true));
        CHECK(run(p, c, hit, 60) == Is{1, 0});
        CHECK(run(p, c, again, 60) == Is{2, 1});
    }
    SUBCASE("through the gate: P2 shoots every 2 s at a boss P1 stands beside: slot 0 changes once") {
        using CoopBossAim::TargetGate;
        using V = TargetGate::Verdict;
        Policy p;
        TargetGate gate;
        const std::vector<Candidate> c{At(1, 1.0f), At(2, 12.0f)};
        std::uint64_t slot = 0xC0, t = 1'000'000;
        int sets = 0;
        for (int f = 0; f < 60 * 20; ++f, t += 16'666) {
            CoopBossAim::Mood mood;
            if (f >= 60) {
                mood.hitter = std::uint8_t{2};
                mood.hit_at = static_cast<std::uint64_t>(f / 120 + 1);
            }
            const auto pick = p.Choose(kBoss, boss, c, mood);
            REQUIRE(pick);
            const std::uint64_t want = 0xA0u + pick->player;
            const auto v = gate.Judge(kBoss, t, {want, slot, false, false, pick->close});
            if (v == V::set || v == V::reassert) {
                gate.Did(kBoss, want, t);
                slot = want;
                ++sets;
            }
        }
        CHECK(slot == 0xA2);
        CHECK(sets == 2);  // P1 at the start, then P2
    }
}

TEST_CASE("boss aim T1b: slot 0 overwritten by the game -> exactly one re-set the next frame, none when it matches") {
    using CoopBossAim::TargetGate;
    using V = TargetGate::Verdict;
    constexpr std::uint64_t kLink = 0xA0, kP2 = 0xB0;
    TargetGate gate;
    std::uint64_t t = 1'000'000;
    REQUIRE(gate.Judge(kBoss, t, {kP2, kLink, false, false}) == V::set);
    gate.Did(kBoss, kP2, t);
    // It matches: nothing to do, frame after frame.
    for (int f = 0; f < 30; ++f) {
        t += 16'666;
        CHECK(gate.Judge(kBoss, t, {kP2, kP2, false, false}) == V::none);
    }
    CHECK(gate.Reasserts(kBoss) == 0);
    // The game's perception puts our Link back: one re-set, then it matches again.
    int resets = 0;
    std::uint64_t current = kLink;
    for (int f = 0; f < 30; ++f) {
        t += 16'666;
        if (gate.Judge(kBoss, t, {kP2, current, false, false}) == V::reassert) {
            gate.Did(kBoss, kP2, t);
            ++resets;
            current = kP2;
        }
    }
    CHECK(resets == 1);
    CHECK(gate.Reasserts(kBoss) == 1);
    // The game writing back every frame (the old put-back fought it 4 times a second): at most one re-set a second,
    // and none mid-attack.
    resets = 0;
    t += CoopBossAim::kReassertUs;
    bool landed = false;  // our Set shows in slot 0 for one frame, then the game writes our Link back
    for (int f = 0; f < 60; ++f) {
        t += 16'666;
        const auto v = gate.Judge(kBoss, t, {kP2, landed ? kP2 : kLink, f < 10, false});
        landed = false;
        if (f < 10) CHECK(v == V::held_attack);
        if (v == V::reassert) {
            gate.Did(kBoss, kP2, t);
            ++resets;
            landed = true;
        }
    }
    CHECK(resets == 1);
    CHECK(gate.Reasserts(kBoss) == 2);
    // A pick of the game's own body: no reassert (the game's choice is our pick too).
    TargetGate g2;
    REQUIRE(g2.Judge(kBoss, 1'000, {kP2, kLink, false, false}) == V::set);
    g2.Did(kBoss, kP2, 1'000);
    CHECK(g2.Judge(kBoss, 17'000, {kLink, kLink, false, false}) == V::none);
    CHECK(g2.Reasserts(kBoss) == 0);
}

// larvae-targets: the small enemies a boss makes in its fight are shared out among the players in it.
namespace {
using CoopBossAim::HelperShare;
HelperShare::Helper Small(std::uint64_t key, float x, std::vector<Candidate> c, std::optional<std::uint8_t> hitter = {}) {
    HelperShare::Helper h{key, {x, 0.0f, 0.0f}, std::move(c), hitter};
    return h;
}
// Player (0: our Link) -> how many helpers go at them.
std::map<std::uint8_t, int> Loads(const std::vector<std::optional<CoopBossAim::Pick>>& picks) {
    std::map<std::uint8_t, int> n;
    for (const auto& p : picks) {
        if (p) ++n[p->player];
    }
    return n;
}
}  // namespace

TEST_CASE("boss helpers: Gohma's larvae and Dodongo's babies are shared out, no boss and no other helper is") {
    CHECK(CoopBossAim::SharedHelper("Enemy_Gohma_Larva"));
    CHECK(CoopBossAim::SharedHelper("Enemy_BabyDodongo"));
    CHECK(CoopBossAim::SharedHelper("Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo"));  // (his fight's: run NEXT2-193)
    for (const char* no : {"Enemy_DungeonBoss_Gohma", "Enemy_Gohma_Egg", "Enemy_DungeonBoss_Barinade_Jellyfish",
                           "Enemy_Shabom_BigOctoChild", "Enemy_MiddleBoss_Poe_Meg_Dummy", "Enemy_Peahat_Larva"}) {
        CHECK_FALSE(CoopBossAim::SharedHelper(no));
    }
    CHECK_FALSE(CoopBossAim::Steered("Enemy_Gohma_Larva", true));  // no boss: no keeper, no refill, no fight place
}

TEST_CASE("boss helpers: a hit by the player it goes at already is told once too") {  // run NEXT2-204: no "hit it" line
    HelperShare share;
    const std::vector<Candidate> players{At(0, 1.0f), At(2, 12.0f)};
    CHECK_FALSE(share.Choose(std::vector{Small(1, 12.0f, players)})[0]->hit_new);
    const auto hit = share.Choose(std::vector{Small(1, 12.0f, players, std::uint8_t{2})});
    CHECK_FALSE(hit[0]->changed);
    CHECK(hit[0]->hit_new);
    CHECK_FALSE(share.Choose(std::vector{Small(1, 12.0f, players, std::uint8_t{2})})[0]->hit_new);
    CHECK(share.Choose(std::vector{Small(1, 12.0f, players, std::uint8_t{0})})[0]->hit_new);  // the other one hits it
}

TEST_CASE("boss helpers: twelve larvae beside our Link go at every player, and keep them") {
    HelperShare share;
    const std::vector<Candidate> players{At(0, 1.0f), At(2, 12.0f), At(3, 20.0f)};
    std::vector<HelperShare::Helper> larvae;
    for (std::uint64_t k = 1; k <= 12; ++k) larvae.push_back(Small(k, 0.0f, players));
    const auto first = share.Choose(larvae);
    CHECK(Loads(first) == std::map<std::uint8_t, int>{{0, 4}, {2, 4}, {3, 4}});
    for (const auto& p : first) CHECK(p->changed);
    const auto next = share.Choose(larvae);
    for (std::size_t i = 0; i < next.size(); ++i) {
        CHECK(next[i]->player == first[i]->player);
        CHECK_FALSE(next[i]->changed);
    }
}

TEST_CASE("boss helpers: a player who comes back gets a share, one who leaves gives theirs up") {
    HelperShare share;
    const auto larvae = [](std::vector<Candidate> c) {
        std::vector<HelperShare::Helper> out;
        for (std::uint64_t k = 1; k <= 6; ++k) out.push_back(Small(k, 0.0f, c));
        return out;
    };
    CHECK(Loads(share.Choose(larvae({At(0, 5.0f)}))) == std::map<std::uint8_t, int>{{0, 6}});
    // P2 is back: one larva a frame moves over until the two differ by less than 2.
    std::vector<std::optional<CoopBossAim::Pick>> picks;
    for (int i = 0; i < 8; ++i) {
        picks = share.Choose(larvae({At(0, 5.0f), At(2, 30.0f)}));
        CHECK(std::count_if(picks.begin(), picks.end(), [](const auto& p) { return p->changed; }) <= 1);
    }
    CHECK(Loads(picks) == std::map<std::uint8_t, int>{{0, 3}, {2, 3}});
    // Out of the fight (past the area), or downed: all at our Link again. Nobody: no pick.
    CHECK(Loads(share.Choose(larvae({At(0, 5.0f), At(2, 41.0f)}))) == std::map<std::uint8_t, int>{{0, 6}});
    CHECK(Loads(share.Choose(larvae({At(0, 5.0f), At(2, 5.0f, false)}))) == std::map<std::uint8_t, int>{{0, 6}});
    CHECK(Loads(share.Choose(larvae({}))).empty());
}

TEST_CASE("boss helpers: a changed pick says why") {  // run NEXT2-204: P1's events took their larvae off them
    using Moved = CoopBossAim::Pick::Moved;
    HelperShare share;
    const auto go = [&share](std::vector<Candidate> c, std::optional<std::uint8_t> hitter = {}) {
        const auto picks = share.Choose(std::vector{Small(1, 0.0f, c, hitter), Small(2, 0.0f, c, hitter)});
        std::map<Moved, int> why;
        for (const auto& p : picks) ++why[p->moved];
        return why;
    };
    using Is = std::map<Moved, int>;
    const std::vector<Candidate> both{At(0, 1.0f), At(2, 9.0f)};
    CHECK(go(both) == Is{{Moved::first, 2}});
    CHECK(go(both) == Is{{Moved::none, 2}});
    CHECK(go({At(0, 1.0f)}) == Is{{Moved::none, 1}, {Moved::out, 1}});
    CHECK(go(both) == Is{{Moved::none, 1}, {Moved::even, 1}});
    CHECK(go({At(0, 1.0f), At(2, 41.0f)}) == Is{{Moved::none, 1}, {Moved::far, 1}});
    CHECK(go(both, std::uint8_t{2}) == Is{{Moved::hit, 2}});
}

TEST_CASE("boss helpers: a hit draws the helper that was hit, and it is not moved off its hitter") {
    HelperShare share;
    const std::vector<Candidate> players{At(0, 1.0f), At(2, 9.0f)};
    share.Choose(std::vector{Small(1, 0.0f, players), Small(2, 0.0f, players)});
    // P2 hit both: both go at P2, for as long as the hit counts (Board::MoodOf), whatever the shares are.
    const std::vector hit{Small(1, 0.0f, players, 2), Small(2, 0.0f, players, 2)};
    const auto drawn = share.Choose(hit);
    CHECK(Loads(drawn) == std::map<std::uint8_t, int>{{2, 2}});
    for (const auto& p : drawn) CHECK(p->close);  // the gate lets a hitter in at once (larvae-targets-2)
    CHECK(Loads(share.Choose(hit)) == std::map<std::uint8_t, int>{{2, 2}});
    // The hits are old: shared out again.
    const auto old = share.Choose(std::vector{Small(1, 0.0f, players), Small(2, 0.0f, players)});
    CHECK(Loads(old) == std::map<std::uint8_t, int>{{0, 1}, {2, 1}});
    for (const auto& p : old) CHECK_FALSE(p->close);
}

TEST_CASE("boss helpers: a third player joins, then the hitter leaves, while larvae live and die") {
    HelperShare share;
    const auto larvae = [](std::uint64_t first, std::uint64_t last, std::vector<Candidate> c,
                           std::optional<std::uint8_t> hitter = {}) {
        std::vector<HelperShare::Helper> out;
        for (std::uint64_t k = first; k <= last; ++k) out.push_back(Small(k, 0.0f, c, k == first ? hitter : std::nullopt));
        return out;
    };
    CHECK(Loads(share.Choose(larvae(1, 6, {At(0, 2.0f), At(2, 4.0f)}))) == std::map<std::uint8_t, int>{{0, 3}, {2, 3}});
    std::vector<std::optional<CoopBossAim::Pick>> picks;
    for (int i = 0; i < 6; ++i) picks = share.Choose(larvae(1, 6, {At(0, 2.0f), At(2, 4.0f), At(3, 6.0f)}));
    CHECK(Loads(picks) == std::map<std::uint8_t, int>{{0, 2}, {2, 2}, {3, 2}});
    // P2 hit one and leaves with the mark still fresh: every larva of theirs has another player in that same frame.
    picks = share.Choose(larvae(1, 6, {At(0, 2.0f), At(3, 6.0f)}, 2));
    CHECK(Loads(picks) == std::map<std::uint8_t, int>{{0, 3}, {3, 3}});
    // Two larvae die and two hatch: still even once they settle.
    for (int i = 0; i < 6; ++i) picks = share.Choose(larvae(3, 8, {At(0, 2.0f), At(3, 6.0f)}));
    CHECK(Loads(picks) == std::map<std::uint8_t, int>{{0, 3}, {3, 3}});
}

// bongo-poison-idle: Bongo Bongo goes for the players on his drum, never for one off it.
namespace {
constexpr proto::Vec3 kOnDrum{-136.0f, -11.4f, 25.0f};
constexpr proto::Vec3 kOnDrumFar{-138.3f, -11.4f, 13.5f};
constexpr proto::Vec3 kInPoison{-124.5f, -13.7f, 20.3f};  // where the owner stood while he did nothing for 80 s
constexpr proto::Vec3 kBongoBody{-120.0f, -5.0f, 22.0f};   // over the poison, nearest to the one in it

// One frame of the pick: the players on the drum (0: the rule changes nothing) and who is picked.
struct DrumPick {
    std::uint32_t on = 0;
    std::optional<std::uint8_t> who;
};
DrumPick PickOnDrum(Policy& p, std::vector<Candidate> c, bool our_link_up = true) {
    DrumPick out;
    out.on = CoopBossAim::FilterStage(c, *CoopBossAim::StageOf(CoopBossAim::kBongo), our_link_up);
    if (const auto pick = p.Choose(kBoss, kBongoBody, c)) out.who = pick->player;
    return out;
}
}  // namespace

TEST_CASE("boss aim drum: the place test is the game's own, for Bongo Bongo only") {
    const auto stage = CoopBossAim::StageOf(CoopBossAim::kBongo);
    REQUIRE(stage);
    CHECK(CoopBossAim::OnStage(*stage, kOnDrum));
    CHECK(CoopBossAim::OnStage(*stage, {-138.3f, -5.0f, 22.0f}));         // in the air over it
    CHECK_FALSE(CoopBossAim::OnStage(*stage, kInPoison));
    CHECK_FALSE(CoopBossAim::OnStage(*stage, {-138.3f, -13.0f, 22.0f}));  // more than 1 m below its middle
    CHECK_FALSE(CoopBossAim::OnStage(*stage, {-126.0f, -11.5f, 22.0f}));  // farther out than 12 m
    for (const std::string_view other : {CoopBossAim::kMorpha, CoopBossAim::kBongoLeftHand,
                                         std::string_view("Enemy_DungeonBoss_Volvagia")}) {
        CHECK_FALSE(CoopBossAim::StageOf(other).has_value());
    }
}

TEST_CASE("boss aim drum: the owner in the poison, down or dead never takes the pick from a player on the drum") {
    // In the poison, nearer to him than P2; P3 is in it too.
    Policy p;
    auto got = PickOnDrum(p, {{0, kInPoison, true}, {2, kOnDrum, true}, {3, kInPoison, true}});
    CHECK(got.on == 1u << 2);
    CHECK(got.who == std::uint8_t{2});
    // Down or dead on the drum itself, right by him: the living P2.
    Policy q;
    got = PickOnDrum(q, {{0, kOnDrum, true}, {2, kOnDrumFar, true}}, false);
    CHECK(got.on == 1u << 2);
    CHECK(got.who == std::uint8_t{2});
    // P2 down on the drum (not ok), our Link on it: our Link.
    Policy s;
    got = PickOnDrum(s, {{0, kOnDrumFar, true}, {2, kOnDrum, false}, {3, kInPoison, true}});
    CHECK(got.on == 1u);
    CHECK(got.who == std::uint8_t{0});
}

TEST_CASE("boss aim drum: who falls off loses the pick at once, who climbs back can be picked again") {
    Policy p;
    CHECK(PickOnDrum(p, {{0, kOnDrumFar, true}, {2, kOnDrum, true}, {3, kInPoison, true}}).who == std::uint8_t{2});
    CHECK(PickOnDrum(p, {{0, kOnDrumFar, true}, {2, kInPoison, true}, {3, kInPoison, true}}).who == std::uint8_t{0});
    CHECK(PickOnDrum(p, {{0, kInPoison, true}, {2, kOnDrum, true}, {3, kInPoison, true}}).who == std::uint8_t{2});
}

TEST_CASE("boss aim drum: nobody on it, or solo, changes nothing") {
    const auto stage = *CoopBossAim::StageOf(CoopBossAim::kBongo);
    std::vector<Candidate> c{{0, kInPoison, true}, {2, kInPoison, true}, {3, kOnDrum, false}};
    CHECK(CoopBossAim::FilterStage(c, stage, true) == 0);
    CHECK(c[0].ok);
    CHECK(c[1].ok);
    CHECK_FALSE(CoopBossAim::StageDrops(0, std::uint8_t{0}));
    for (const auto& at : {kOnDrum, kInPoison}) {
        std::vector<Candidate> solo{{0, at, true}};
        const auto on = CoopBossAim::FilterStage(solo, stage, true);
        CHECK(solo[0].ok);
        CHECK_FALSE(CoopBossAim::StageDrops(on, std::uint8_t{0}));
        CHECK(CoopBossAim::StageAllows(on, 0));
    }
}

TEST_CASE("boss aim drum: the hands and the refill leave our Link when it is off and another is on") {
    constexpr std::uint32_t kP2On = 1u << 2;
    CHECK_FALSE(CoopBossAim::StageAllows(kP2On, 0));  // no clench, clap or refill at our Link
    CHECK(CoopBossAim::StageAllows(kP2On, 2));
    CHECK(CoopBossAim::StageAllows(kP2On | 1u, 0));   // on it: the grab keeps our Link, as before
    CHECK(CoopBossAim::StageAllows(0, 0));            // nobody on it: as before
    CHECK(CoopBossAim::StageDrops(kP2On, std::uint8_t{0}));
    CHECK(CoopBossAim::StageDrops(kP2On, std::uint8_t{3}));
    CHECK_FALSE(CoopBossAim::StageDrops(kP2On, std::uint8_t{2}));
    CHECK_FALSE(CoopBossAim::StageDrops(kP2On, std::nullopt));  // not a player: the game's own business
}

TEST_CASE("boss aim drum: a target off the drum is replaced past the attack, the dwell and the game's own write") {
    using CoopBossAim::TargetGate;
    using V = TargetGate::Verdict;
    constexpr std::uint64_t kLink = 0xA0, kP2 = 0xB0;
    TargetGate gate;
    std::uint64_t t = 1'000'000;
    const auto judge = [&](std::uint64_t want, std::uint64_t current, bool drop) {
        TargetGate::Frame f;
        f.want = want;
        f.current = current;
        f.attacking = true;
        f.drop = drop;
        return gate.Judge(kBoss, t, f);
    };
    gate.Did(kBoss, kLink, t);
    t += 16'666;
    CHECK(judge(kP2, kLink, false) == V::held_attack);  // both on the drum: the attack ends first
    CHECK(judge(kP2, kLink, true) == V::set);           // our Link fell off: now
    gate.Did(kBoss, kP2, t);
    t += 16'666;
    CHECK(judge(kP2, kLink, true) != V::set);  // the Set is on its way: not again every frame
    t += 16'666;
    CHECK(judge(kP2, kP2, false) == V::none);
    t += 16'666;
    CHECK(judge(kP2, kLink, true) == V::set);  // the game put the one off the drum back: ours again at once
}

namespace {
// Two players stand still on the drum and his body sways between them. 60 frames a second, 238 frames between two
// attacks, 425 in one, the attack read 6 frames late: as seen in a two-player fight.
struct Sway {
    int changes = 0;       // the pick
    int sets = 0;          // slot 0
    int sets_at_start = 0; // slot 0 set within half a second of an attack's start, or in it
};
Sway RunSway(bool turns, float sway_m) {
    using CoopBossAim::TargetGate;
    Policy policy;
    TargetGate gate;
    CoopBossAim::PickTurns pick_turns;
    Sway out;
    constexpr std::uint64_t kActor[] = {0xA0, 0xB0};
    std::uint8_t slot = 0;
    constexpr int kPause = 238, kRound = 238 + 425, kLate = 6;
    for (int f = 0; f < kRound * 20; ++f) {
        const std::uint64_t t = 1'000'000 + static_cast<std::uint64_t>(f) * 16'667;
        const auto attacks = [](int frame) { return frame >= 0 && frame % kRound >= kPause; };
        const bool read = attacks(f - kLate);
        // Turns over every 320 frames: nearer to the one, then nearer to the other.
        const coop::protocol::Vec3 body{(f / 320) % 2 == 0 ? sway_m : -sway_m, 0.0f, 0.0f};
        const std::vector<Candidate> c{{0, coop::protocol::Vec3{-18.0f, 0.0f, 0.0f}, true}, {1, coop::protocol::Vec3{18.0f, 0.0f, 0.0f}, true}};
        CoopBossAim::PickTurns::Now turn;
        if (turns) {
            turn = pick_turns.See(kBoss, t, read);
            if (turn.settled) policy.Adopt(kBoss, slot);
        }
        const auto pick = policy.Choose(kBoss, body, c, {}, turn.hold,
                                        turns ? CoopBossAim::kStageMarginM : CoopBossAim::kHysteresisM);
        REQUIRE(pick);
        if (pick->changed) {
            pick_turns.Changed(kBoss);
            if (f > 0) ++out.changes;
        }
        TargetGate::Frame g;
        g.want = kActor[pick->player];
        g.current = kActor[slot];
        g.attacking = read;
        if (gate.Judge(kBoss, t, g) == TargetGate::Verdict::set) {
            gate.Did(kBoss, g.want, t);
            slot = pick->player;
            ++out.sets;
            if (f % kRound >= kPause - 30) ++out.sets_at_start;
        }
    }
    return out;
}
}  // namespace

TEST_CASE("boss aim drum: his sway does not change the pick, and no attack starts with a new target") {
    const Sway before = RunSway(false, 1.5f);
    CHECK(before.changes > 20);       // the fault: he goes back and forth
    CHECK(before.sets_at_start > 0);  // and the change that waited goes in as an attack starts
    const Sway small = RunSway(true, 1.5f);
    CHECK(small.changes <= 1);
    CHECK(small.sets_at_start == 0);
    // A real difference still changes the pick, between attacks only.
    const Sway big = RunSway(true, 4.0f);
    CHECK(big.sets > 1);
    CHECK(big.sets <= 20);
    CHECK(big.sets_at_start == 0);
}

TEST_CASE("boss aim drum: one pick per attack, and who may not be the target still loses it at once") {
    CoopBossAim::PickTurns turns;
    CHECK_FALSE(turns.See(kBoss, 1'000'000, std::nullopt).hold);  // the attack not read: as before
    CHECK_FALSE(turns.See(kBoss, 1'000'000, false).hold);
    turns.Changed(kBoss);
    CHECK(turns.See(kBoss, 1'100'000, false).hold);  // changed once: no more in this turn
    CHECK_FALSE(turns.See(kBoss, 1'100'000, false).settled);
    CHECK(turns.See(kBoss, 2'000'000, false).settled);
    CHECK(turns.See(kBoss, 5'000'000, true).settled);
    CHECK_FALSE(turns.See(kBoss, 9'000'000, false).hold);  // the attack ended: a new choice
    // Held through an attack, but the one held fell off the drum (not ok): the other one now.
    Policy p;
    const coop::protocol::Vec3 at{};
    std::vector<Candidate> c{{0, coop::protocol::Vec3{10.0f, 0.0f, 0.0f}, true}, {2, coop::protocol::Vec3{20.0f, 0.0f, 0.0f}, true}};
    p.Adopt(kBoss, 2);
    CHECK(p.Choose(kBoss, at, c, {}, true)->player == 2);
    c[1].ok = false;
    CHECK(p.Choose(kBoss, at, c, {}, true)->player == 0);
}

namespace {
// Slot 0 holds player 0, whom the boss does not take for on the drum: no attack starts at them. Player 2 stands well on it.
struct NoAttack {
    CoopBossAim::PickTurns turns;
    Policy policy;
    CoopBossAim::TargetGate gate;
    std::uint8_t slot = 0;
    std::uint64_t t = 1'000'000;
    std::vector<Candidate> c{{0, coop::protocol::Vec3{2.0f, 0.0f, 0.0f}, true}, {2, coop::protocol::Vec3{20.0f, 0.0f, 0.0f}, true}};
    std::uint32_t fit = 0b101;
    void Run(double seconds, bool attacking, bool waiting, bool own_attack = false) {
        for (int f = 0; f < static_cast<int>(seconds * 60); ++f, t += 16'667) {
            CoopBossAim::PickTurns::Wait w;
            w.waiting = waiting;
            w.own_attack = own_attack;
            w.held = slot;
            w.fit = fit;
            const auto now = turns.See(kBoss, t, attacking, w);
            auto who = c;
            for (auto& x : who) {
                if ((fit >> x.player & 1u) == 0 || (now.out >> x.player & 1u) != 0) x.ok = false;
            }
            if (now.settled) policy.Adopt(kBoss, slot);
            const auto pick = policy.Choose(kBoss, {}, who, {}, now.hold, CoopBossAim::kStageMarginM);
            REQUIRE(pick);
            if (pick->changed) turns.Changed(kBoss);
            CoopBossAim::TargetGate::Frame g;
            g.want = 0xA0u + pick->player;
            g.current = 0xA0u + slot;
            g.attacking = attacking;
            g.close = pick->close;
            g.drop = (now.out >> slot & 1u) != 0;
            if (gate.Judge(kBoss, t, g) == CoopBossAim::TargetGate::Verdict::set) {
                gate.Did(kBoss, g.want, t);
                slot = pick->player;
            }
        }
    }
};
}  // namespace

TEST_CASE("boss aim drum: no attack in 10 s of waiting and another on the drum, the pick goes over and stays over") {
    NoAttack s;
    s.Run(9.5, false, true);
    CHECK(s.slot == 0);
    s.Run(1.0, false, true);
    CHECK(s.slot == 2);   // (player 0 is within kCloseM of him: still out)
    s.Run(5.0, false, true);
    CHECK(s.slot == 2);
    SUBCASE("he attacks: the one left out may be picked again") {
        s.Run(2.0, true, false, true);
        s.Run(1.0, false, true);
        CHECK(s.slot == 0);
    }
    SUBCASE("no attack at that one either: back after 10 s more") {
        s.Run(6.0, false, true);
        CHECK(s.slot == 0);
    }
    SUBCASE("the other one leaves the drum: the one left out again at once") {
        s.fit = 0b001;
        s.Run(0.1, false, true);
        CHECK(s.slot == 0);
    }
}

TEST_CASE("boss aim drum: the 10 s count in a reaction's tail too, never in a stun, an event or with one player") {
    NoAttack tail;   // (the sequence reads as an attack from a stun to his next own attack)
    tail.Run(10.5, true, true);
    CHECK(tail.slot == 2);
    NoAttack stunned;
    stunned.Run(9.0, false, true);
    stunned.Run(60.0, true, false);
    CHECK(stunned.slot == 0);
    NoAttack alone;
    alone.fit = 0b001;
    alone.Run(60.0, false, true);
    CHECK(alone.slot == 0);
    alone.fit = 0b101;   // another climbs up: 10 s from now
    alone.Run(9.0, false, true);
    CHECK(alone.slot == 0);
}

TEST_CASE("boss aim drum: two at the edge with no attack at either, the third gets the pick") {
    NoAttack s;
    s.c = {{0, coop::protocol::Vec3{5.0f, 0.0f, 0.0f}, true},
           {1, coop::protocol::Vec3{6.0f, 0.0f, 0.0f}, true},
           {2, coop::protocol::Vec3{20.0f, 0.0f, 0.0f}, true}};
    s.fit = 0b111;
    s.Run(10.5, false, true);
    CHECK(s.slot == 1);
    s.Run(10.5, false, true);
    CHECK(s.slot == 2);
    s.Run(10.5, false, true);   // nobody else is left: all but the held one again
    CHECK(s.slot == 0);
}

TEST_CASE("boss aim drum: attacks as usual never count as none") {
    NoAttack s;
    for (int i = 0; i < 10; ++i) {
        s.Run(4.0, false, true);
        s.Run(7.0, true, false, true);
        CHECK(s.slot == 0);
    }
}

// fix-phantom-ganon-rally-0152: the copy a boss aims at was deleted under him (its player down or gone): he idled for
// the rest of the fight.
TEST_CASE("boss aim: a copy a boss aims at is deleted only once he aims at another player") {
    constexpr std::uint64_t kCopy = 0x100, kOther = 0x200;
    CoopAimLeave::Leaving l;
    CHECK_FALSE(l.Hold(kCopy, 1000));  // no boss
    const std::vector<std::uint64_t> at_copy{kCopy}, at_other{kOther};
    l.Aimed(at_copy, 1000);
    CHECK_FALSE(l.Leaves(kCopy, 1000));
    CHECK_FALSE(l.Hold(kOther, 1000));
    CHECK(l.Hold(kCopy, 1010));
    CHECK(l.Leaves(kCopy, 1016));  // the aim walk moves him off it
    l.Aimed(at_other, 1033);
    CHECK_FALSE(l.Hold(kCopy, 1033));  // deleted now
    CHECK_FALSE(l.Leaves(kCopy, 1300));
}

TEST_CASE("boss aim: the wait for his next pick is bounded, and no word from the aim walk is no wait") {
    constexpr std::uint64_t kCopy = 0x100;
    const std::vector<std::uint64_t> at_copy{kCopy};
    CoopAimLeave::Leaving l;
    std::uint64_t t = 1000;
    for (; t < 1000 + CoopAimLeave::kHoldMs; t += 20) {
        l.Aimed(at_copy, t);
        CHECK(l.Hold(kCopy, t));
    }
    l.Aimed(at_copy, t);
    CHECK_FALSE(l.Hold(kCopy, t));
    // Another actor there much later has its own wait.
    l.Aimed(at_copy, 5000);
    CHECK(l.Hold(kCopy, 5000));
    CHECK_FALSE(l.Hold(kCopy, 5001 + CoopAimLeave::kFreshMs));  // (no boss read any more: a load, his end)
}

TEST_CASE("fix-gohma-retry-freeze-0152: a boss that waits for its fight is not steered, a fighting or unread one is") {
    using CoopBossAim::WaitsForFight;
    // Gohma on the ceiling ('Sleep', 'Pre_Battle_Ceiling_Wait', '_Find'), no life lost: her own search keeps slot 0.
    CHECK(WaitsForFight(true, false));
    CHECK(WaitsForFight(true, std::nullopt));  // life not read: an unhurt wait all the same
    // Out of her wait ('CeilingWait', 'Walk'), an event's animation or nothing read, or hurt: steered as before.
    CHECK_FALSE(WaitsForFight(false, false));
    CHECK_FALSE(WaitsForFight(std::nullopt, false));
    CHECK_FALSE(WaitsForFight(std::nullopt, std::nullopt));
    CHECK_FALSE(WaitsForFight(true, true));  // a hurt boss in a pre-battle animation is in a fight (a mid-fight copy)
}

// fix-phantom-target-set-r7-0152 with King Dodongo's bomb slot (fix-king-dodongo-bomb-eaten-0152): slot 0 and slot 5
// asked in the same frame. Two Refillers, each with its own block and its own last call; neither step touches the
// other's block or slot, in whatever order the frames give them their one call.
TEST_CASE("boss aim refill: slot 0's set and the bomb slot's copy asked in one frame keep apart") {
    using CoopBossAim::Refiller;
    constexpr std::uint64_t kMain = 0x8000000, kSlot0 = 0x50000, kSlot5 = 0x50618, kPlayer = 0x60000, kBomb = 0x61000;
    constexpr std::uint64_t kBlock0 = 0x70000, kBlock5 = 0x71000;
    FakeGuest g;
    g.Put32(kPlayer + CoopBossAim::kActorId, 0x11);
    g.Put32(kPlayer + CoopBossAim::kActorGeneration, 7);
    g.Put32(kBomb + CoopBossAim::kActorId, 0x22);
    g.Put32(kBomb + CoopBossAim::kActorGeneration, 9);
    const Refiller::Read read = [&g](std::uint64_t a, void* o, std::size_t n) { return g.Read(a, o, n); };
    const Refiller::Write write = [&g](std::uint64_t a, const void* i, std::size_t n) { return g.Write(a, i, n); };
    const Refiller::Resolve player = [](std::uint64_t, std::uint8_t) { return Refiller::Now{kSlot0, kPlayer}; };
    const Refiller::Resolve bomb = [](std::uint64_t, std::uint8_t) { return Refiller::Now{kSlot5, kBomb}; };
    Refiller aim, mouth(true);
    CHECK(aim.Ask(kBoss, kSlot0, 0xff, kPlayer, 0));
    CHECK(mouth.Ask(kBoss, kSlot5, 0, kBomb, 0));
    REQUIRE(aim.Next(kMain, 1, player, read, write));
    aim.Done(kBlock0);
    REQUIRE(mouth.Next(kMain, 2, bomb, read, write));
    mouth.Done(kBlock5);
    const auto link0 = aim.Next(kMain, 3, player, read, write);
    REQUIRE(link0);
    g.Put32(kBlock0 + 0x18, 7);
    aim.Done(1);
    const auto link5 = mouth.Next(kMain, 4, bomb, read, write);
    REQUIRE(link5);
    CHECK(link5->x[0] == kBlock5 + CoopBossAim::kSlotLink);
    g.Put32(kBlock5 + 0x18, 9);
    mouth.Done(1);
    const auto set0 = aim.Next(kMain, 5, player, read, write);  // still bound to the player, not to the bomb
    REQUIRE(set0);
    CHECK(set0->function == kMain + CoopBossAim::kSetTargetActor);
    CHECK(set0->x[0] == kSlot0);
    CHECK(set0->x[1] == kBlock0 + CoopBossAim::kSlotLink);
    aim.Done(0);
    CHECK(aim.Free());
    CHECK_FALSE(mouth.Free());
    const auto set5 = mouth.Next(kMain, 6, bomb, read, write);
    REQUIRE(set5);
    CHECK(set5->function == kMain + CoopBossAim::kSetFromTargetInfo);
    CHECK(set5->x[0] == kSlot5);
    CHECK(set5->x[1] == kBlock5);
    mouth.Done(0);
    CHECK(mouth.Free());
}

// fix-phantom-target-set-r7-0152: Steer and the rally ask the same way as the refill; the first asker keeps its turn
// until its two calls are done, so no second boss or the keeper takes the block in between.
TEST_CASE("boss aim refill: one ask at a time, free again only when its set came back") {
    using CoopBossAim::Refiller;
    constexpr std::uint64_t kMain = 0x8000000, kSlot = 0x50000, kActor = 0x60000, kOther = 0x61000, kBlock = 0x70000;
    FakeGuest g;
    g.Put32(kActor + CoopBossAim::kActorId, 0x1234);
    g.Put32(kActor + CoopBossAim::kActorGeneration, 77);
    const Refiller::Read read = [&g](std::uint64_t a, void* o, std::size_t n) { return g.Read(a, o, n); };
    const Refiller::Write write = [&g](std::uint64_t a, const void* i, std::size_t n) { return g.Write(a, i, n); };
    const Refiller::Resolve same = [](std::uint64_t, std::uint8_t) { return Refiller::Now{kSlot, kActor}; };
    Refiller r;
    CHECK(r.Free());
    CHECK_FALSE(r.Ask(kBoss, 0, 0xff, kActor, 0));  // no slot: not taken
    CHECK_FALSE(r.Ask(kBoss, kSlot, 0xff, 0, 0));   // no actor: not taken
    CHECK(r.Free());
    CHECK(r.Ask(kBoss, kSlot, 0xff, kActor, 0));
    CHECK_FALSE(r.Free());  // it waits: nobody else asks this frame
    REQUIRE(r.Next(kMain, 1, same, read, write));  // malloc
    CHECK_FALSE(r.Free());
    r.Done(kBlock);
    REQUIRE(r.Next(kMain, 2, same, read, write));  // ActorLink::Set on the block
    CHECK_FALSE(r.Free());
    CHECK_FALSE(r.Ask(kBoss, kSlot, 2, kOther, 2));  // its call is in flight
    g.Put32(kBlock + 0x18, 77);
    r.Done(1);
    CHECK_FALSE(r.Free());
    CHECK_FALSE(r.Ask(kBoss, kSlot, 2, kOther, 3));  // linked: its set goes first
    const auto put = r.Next(kMain, 3, same, read, write);
    REQUIRE(put);
    CHECK(put->function == kMain + CoopBossAim::kSetTargetActor);
    CHECK_FALSE(r.Free());
    r.Done(0);
    CHECK(r.Free());
    // An ask that cannot go on (its player left) is dropped and frees the turn.
    CHECK(r.Ask(kBoss, kSlot, 2, kActor, 4));
    const Refiller::Resolve gone = [](std::uint64_t, std::uint8_t) { return Refiller::Now{kSlot, 0}; };
    CHECK_FALSE(r.Next(kMain, 5, gone, read, write).has_value());
    CHECK(r.Free());
}
