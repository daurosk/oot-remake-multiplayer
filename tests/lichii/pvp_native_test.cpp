// Tests for PvP on real bodies (lichii/hook/coop_pvp_native.h,
// docs/native-puppets.md section 5).
#include <doctest/doctest.h>

#include <cmath>
#include <limits>
#include <ostream>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_actor_events.h"
#include "coop_pvp_native.h"
#include "coop_rogue_items.h"

namespace proto = coop::protocol;
using namespace CoopPvpNative;

namespace {

constexpr std::uint64_t kNow = 10'000'000;
constexpr std::uint64_t kSeen = kNow - 150'000;

// We are player 2 standing at the origin; player 1 stands 1 m away on x.
struct Scene {
    PlaceRing own;
    PlaceRing attacker;
    StrikeView view;
    Scene() {
        for (std::uint64_t t = kNow - 900'000; t <= kNow; t += 16'000) own.Push(t, Vec3{0, 0, 0});
        for (std::uint64_t t = kNow - 900'000; t <= kNow; t += 50'000) attacker.Push(t, Vec3{1, 0, 0});
        view.local.self = 2;
        view.local.scene = "spot00";
        view.local.life = 48;
        view.attacker.scene = "spot00";
        view.attacker.known = true;
        view.own = &own;
        view.attacker_ring = &attacker;
    }
};

proto::PvpStrike Strike(std::uint32_t seq = 1) {
    proto::PvpStrike s;
    s.player_number = 1;
    s.victim = 2;
    s.seq = seq;
    s.seen_us = kSeen;
    s.kind[0] = 7;
    s.kind[1] = 1;
    s.amount = 80;  // the attacker's word: never used
    s.at = {0.3f, 1.0f, 0};
    s.copy_at = {0, 0, 0};
    s.from = {1, 0, 0};
    return s;
}

Tables KokiriTables() {
    Tables t;
    t.base_attack[11] = 1;  // the Kokiri Sword
    t.base_attack[12] = 2;  // the Master Sword
    t.multiplier[(std::uint64_t{7} << 32) | 1] = 1.0f;  // a plain slash
    t.multiplier[(std::uint64_t{7} << 32) | 2] = 2.0f;  // a spin
    return t;
}

}  // namespace

TEST_CASE("pvp native: the _Pvp copy only when PvP is on, the glue on, a pvp pack and a native peer that is up") {
    CopyMode m{true, true, true, true};
    CHECK(m.peer_up);  // up unless DBNO says otherwise
    CHECK(WantedCopy(m) == CopyActor::pvp);
    for (int off = 0; off < 5; ++off) {
        CopyMode n = m;
        (off == 0 ? n.pvp_on : off == 1 ? n.glue_on : off == 2 ? n.pack_pvp : off == 3 ? n.peer_native : n.peer_up) =
            false;
        CHECK(WantedCopy(n) == CopyActor::plain);
    }
    CHECK(WantedCopy(CopyMode{}) == CopyActor::plain);  // PvP off by default: the plain copy
    CHECK(SayNative(true, true));
    CHECK_FALSE(SayNative(true, false));  // an old pack: PVP_NATIVE 0, today's PvP
    CHECK_FALSE(SayNative(false, true));
}

TEST_CASE("pvp native: a copy that is lifted or holding a bomb is not re-made until that ends") {
    CHECK(RemakeNow(CopyActor::plain, CopyActor::pvp, false));
    CHECK(RemakeNow(CopyActor::pvp, CopyActor::plain, false));
    CHECK_FALSE(RemakeNow(CopyActor::plain, CopyActor::pvp, true));
    CHECK_FALSE(RemakeNow(CopyActor::pvp, CopyActor::plain, true));
    CHECK_FALSE(RemakeNow(CopyActor::pvp, CopyActor::pvp, false));
}

TEST_CASE("pvp native: only our Link's hits and our own shots, blasts or casts are sent") {
    CHECK(StrikeSource(RecordFrom{true, std::nullopt, false, false, false}, 1) == proto::PvpSource::sword);
    const proto::ObjectId ours{proto::ObjectKind::made, 1, 5};
    const proto::ObjectId theirs{proto::ObjectKind::made, 3, 5};
    const proto::ObjectId placed{proto::ObjectKind::placed, 0, 5};
    CHECK(StrikeSource(RecordFrom{false, ours, false, false, false}, 1) == proto::PvpSource::shot);
    CHECK(StrikeSource(RecordFrom{false, ours, true, false, false}, 1) == proto::PvpSource::blast);
    CHECK_FALSE(StrikeSource(RecordFrom{false, theirs, false, false, false}, 1));
    CHECK_FALSE(StrikeSource(RecordFrom{false, placed, false, false, false}, 1));
    CHECK_FALSE(StrikeSource(RecordFrom{}, 1));  // an enemy's hit on a copy
    CHECK_FALSE(StrikeSource(RecordFrom{false, ours, false, false, false}, 0));
    // Gap 8: Din's Fire, our cast's own actor (no made object): `other`.
    CHECK(StrikeSource(RecordFrom{false, std::nullopt, false, true, false}, 1) == proto::PvpSource::other);
    CHECK_FALSE(StrikeSource(RecordFrom{false, std::nullopt, false, true, false}, 0));
}

TEST_CASE("pvp native: gap 8: our arrow's hit on a copy becomes a strike that names its made object") {
    // Before gap 8 the walk could not name the shot's object (own_shot, not sent; 242 guessed it instead).
    CopyHit hit;
    hit.victim = 2;
    hit.from.made = proto::ObjectId{proto::ObjectKind::made, 1, 77};
    hit.own_shot = true;
    hit.at = {0, 1.0f, 0};
    hit.attacker_at = {6.0f, 0, 0};
    const auto s = MakeStrike(hit, 1, 1, 5'000'000, Vec3{0, 0, 0});
    REQUIRE(s);
    CHECK(s->source == proto::PvpSource::shot);
    CHECK(s->object == *hit.from.made);
    hit.from.blast = true;
    const auto b = MakeStrike(hit, 1, 2, 5'000'000, Vec3{0, 0, 0});
    REQUIRE(b);
    CHECK(b->source == proto::PvpSource::blast);
    CopyHit din;
    din.victim = 2;
    din.from.cast = true;
    din.own_shot = true;
    din.at = {0, 1.0f, 0};
    din.attacker_at = {2.0f, 0, 0};
    const auto c = MakeStrike(din, 1, 3, 5'000'000, Vec3{0, 0, 0});
    REQUIRE(c);
    CHECK(c->source == proto::PvpSource::other);
    CHECK(c->object == proto::ObjectId{});  // the codec's rule: only a shot or blast names an object
}

TEST_CASE("pvp native: gap 8: the victim checks a shot or blast against the attacker's own object path") {
    MadePaths paths;
    const proto::ObjectId arrow{proto::ObjectKind::made, 1, 9};
    constexpr std::uint64_t t0 = 50'000'000;
    paths.Spawn(arrow, Vec3{10, 1, 0}, t0);
    paths.Sample(arrow, Vec3{7, 1, 0}, Vec3{-30, 0, 0}, t0 + 100'000);
    SUBCASE("on its sampled path") {
        const auto gap = paths.Gap(arrow, 1, Vec3{8.5f, 1.2f, 0}, t0 + 150'000);
        REQUIRE(gap);
        CHECK(*gap < 0.3f);
    }
    SUBCASE("past its last sample, carried on along its velocity (the strike outran the next sample)") {
        const auto gap = paths.Gap(arrow, 1, Vec3{0.2f, 1.0f, 0}, t0 + 400'000);
        REQUIRE(gap);
        CHECK(*gap < 0.3f);
        // Not yet that far 50 ms after its sample: 1.5 m on, 5.3 m short.
        const auto soon = paths.Gap(arrow, 1, Vec3{0.2f, 1.0f, 0}, t0 + 150'000);
        REQUIRE(soon);
        CHECK(*soon > kShotReachM);
    }
    SUBCASE("its remove's end place ends the path") {
        paths.Remove(arrow, Vec3{4, 1, 0}, t0 + 200'000);
        CHECK(*paths.Gap(arrow, 1, Vec3{4, 1.5f, 0}, t0 + 300'000) < 0.6f);
        CHECK(*paths.Gap(arrow, 1, Vec3{0, 1, 0}, t0 + 900'000) > kShotReachM);  // no carry past its end
        paths.Sample(arrow, Vec3{-20, 1, 0}, Vec3{}, t0 + 250'000);  // a late sample after the end: not taken
        CHECK(*paths.Gap(arrow, 1, Vec3{-20, 1, 0}, t0 + 300'000) > kShotReachM);
    }
    SUBCASE("another player's object, a placed one, or one we never had: nothing") {
        CHECK_FALSE(paths.Gap(arrow, 3, Vec3{8, 1, 0}, t0 + 150'000));
        CHECK_FALSE(paths.Gap(proto::ObjectId{proto::ObjectKind::made, 1, 10}, 1, Vec3{8, 1, 0}, t0 + 150'000));
        CHECK_FALSE(paths.Gap(proto::ObjectId{proto::ObjectKind::placed, 0, 9}, 1, Vec3{8, 1, 0}, t0 + 150'000));
        paths.Spawn(proto::ObjectId{proto::ObjectKind::placed, 0, 9}, Vec3{8, 1, 0}, t0);
        CHECK(paths.Size() == 1);
    }
    SUBCASE("kept kKeepUs after its last news, then forgotten") {
        CHECK(paths.Gap(arrow, 1, Vec3{7, 1, 0}, t0 + 100'000 + MadePaths::kKeepUs));
        CHECK_FALSE(paths.Gap(arrow, 1, Vec3{7, 1, 0}, t0 + 100'001 + MadePaths::kKeepUs));
    }
    SUBCASE("Refusal: a shot on its path passes, one off it is out of reach") {
        Scene sc;
        auto s = Strike();
        s.source = proto::PvpSource::shot;
        s.object = arrow;
        sc.view.object_gap = paths.Gap(arrow, 1, s.at, t0 + 400'000);
        REQUIRE(sc.view.object_gap);
        CHECK_FALSE(Refusal(s, sc.view, kNow));
        sc.view.object_gap = paths.Gap(arrow, 1, Vec3{0, 1.0f, 4.0f}, t0 + 400'000);
        CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::out_of_reach);
    }
}

TEST_CASE("pvp native: review-b213-1: the 242 hand-over is per item kind and per connection") {
    const auto c = [](proto::DamageCause cause) { return static_cast<std::uint8_t>(cause); };
    SUBCASE("a seed seen natively drops only the seed's 242, not the boomerang's or the hookshot's") {
        LegacyLedger l;
        CHECK(l.Struck(2, LegacyKey::seed));
        CHECK_FALSE(l.Struck(2, LegacyKey::seed));  // logged once
        CHECK(l.Drops(2, c(proto::DamageCause::seed)));
        CHECK_FALSE(l.Drops(2, c(proto::DamageCause::boomerang)));
        CHECK_FALSE(l.Drops(2, c(proto::DamageCause::hookshot)));
        CHECK_FALSE(l.Drops(2, c(proto::DamageCause::nut)));
        CHECK_FALSE(l.Drops(3, c(proto::DamageCause::seed)));  // another player
        CHECK_FALSE(l.Drops(2, c(proto::DamageCause::unknown)));
    }
    SUBCASE("an arrow of any element is one kind") {
        LegacyLedger l;
        l.Struck(2, LegacyKey::arrow);
        CHECK(l.Drops(2, c(proto::DamageCause::fire_arrow)));
        CHECK(l.Drops(2, c(proto::DamageCause::light_arrow)));
    }
    SUBCASE("an answer names the kind of our strike with that seq, for that victim only") {
        LegacyLedger l;
        l.Sent(2, 1, LegacyKey::seed);
        l.Sent(3, 2, LegacyKey::arrow);
        CHECK_FALSE(l.Answered(2, 2));  // our seq 2 went to 3, not to 2
        CHECK(l.Answered(2, 1) == LegacyKey::seed);
        CHECK_FALSE(l.Answered(2, 1));  // known already
        CHECK(l.Judges(2, c(proto::DamageCause::seed)));
        CHECK_FALSE(l.Judges(2, c(proto::DamageCause::boomerang)));
        CHECK_FALSE(l.Judges(3, c(proto::DamageCause::arrow)));
    }
    SUBCASE("a reconnect: our seq starts at 1 again, an old entry never matches a new answer") {
        LegacyLedger l;
        l.Sent(2, 1, LegacyKey::seed);  // the last connection
        l.Reset();
        CHECK(l.SentSize() == 0);
        // This connection: our strike 1 to P2 is a sword; P2's answer to it must not mark the seed.
        l.Sent(2, 1, LegacyKey::melee);
        CHECK(l.Answered(2, 1) == LegacyKey::melee);
        CHECK_FALSE(l.Judges(2, c(proto::DamageCause::seed)));
        CHECK(l.Judges(2, c(proto::DamageCause::sword)));
    }
    SUBCASE("a player leaves or joins: everything about it goes, the others' stays") {
        LegacyLedger l;
        l.Sent(2, 1, LegacyKey::seed);
        l.Sent(3, 2, LegacyKey::seed);
        l.Struck(2, LegacyKey::bomb);
        CHECK(l.Answered(3, 2) == LegacyKey::seed);
        l.Forget(2);
        CHECK(l.SentSize() == 1);
        CHECK_FALSE(l.Answered(2, 1));
        CHECK_FALSE(l.Drops(2, c(proto::DamageCause::bomb)));
        CHECK(l.Judges(3, c(proto::DamageCause::seed)));
        l.Forget(3);
        CHECK_FALSE(l.Judges(3, c(proto::DamageCause::seed)));
    }
    SUBCASE("at most kSent strikes are kept, out-of-range players are ignored") {
        LegacyLedger l;
        for (std::uint32_t s = 1; s <= LegacyLedger::kSent + 5; ++s) l.Sent(2, s, LegacyKey::arrow);
        CHECK(l.SentSize() == LegacyLedger::kSent);
        CHECK_FALSE(l.Answered(2, 1));
        l.Sent(0, 1, LegacyKey::arrow);
        l.Sent(proto::kMaxPlayers + 1, 1, LegacyKey::arrow);
        CHECK(l.SentSize() == LegacyLedger::kSent);
        CHECK_FALSE(l.Struck(0, LegacyKey::arrow));
    }
    SUBCASE("the victim knows a shot's kind from the attacker's OBJECT_SPAWN") {
        MadePaths paths;
        const proto::ObjectId nut{proto::ObjectKind::made, 2, 7};
        paths.Spawn(nut, Vec3{0, 1, 0}, 1'000'000, c(proto::DamageCause::nut));
        CHECK(paths.Cause(nut, 2, 1'500'000) == c(proto::DamageCause::nut));
        CHECK_FALSE(paths.Cause(nut, 3, 1'500'000));
        CHECK_FALSE(paths.Cause(nut, 2, 1'000'001 + MadePaths::kKeepUs));
        paths.Forget(2);
        CHECK_FALSE(paths.Cause(nut, 2, 1'500'000));
        CHECK(paths.Size() == 0);
    }
}

TEST_CASE("pvp native: gap 8: Din's Fire counts only while its caster's cast is live or just ended") {
    CastWatch casts;
    constexpr std::uint64_t t0 = 20'000'000;
    CHECK_FALSE(casts.Casting(1, t0));
    casts.See(1, false, t0);
    CHECK(casts.Casting(1, t0 + 3'000'000));
    CHECK_FALSE(casts.Casting(2, t0));
    casts.See(1, true, t0 + 3'000'000);
    CHECK(casts.Casting(1, t0 + 3'000'000 + CastWatch::kAfterUs));
    CHECK_FALSE(casts.Casting(1, t0 + 3'000'001 + CastWatch::kAfterUs));
    casts.See(1, true, t0 + 9'000'000);  // an end without a start opens nothing
    CHECK_FALSE(casts.Casting(1, t0 + 9'000'000));
    casts.See(1, false, t0 + 10'000'000);
    casts.Forget(1);
    CHECK_FALSE(casts.Casting(1, t0 + 10'000'000));
    casts.See(0, false, t0);
    casts.See(proto::kMaxPlayers + 1, false, t0);
    CHECK_FALSE(casts.Casting(0, t0));

    Scene sc;
    sc.attacker.Clear();
    for (std::uint64_t t = kNow - 900'000; t <= kNow; t += 50'000) sc.attacker.Push(t, Vec3{3, 0, 0});
    auto s = Strike();
    s.source = proto::PvpSource::other;
    s.from = {3, 0, 0};  // 3 m off: past the body's reach
    CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::out_of_reach);
    sc.view.attacker_cast = true;  // its dome
    CHECK_FALSE(Refusal(s, sc.view, kNow));
    s.at = {2.0f, 1.0f, 0};  // still only a hit on our body
    CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::out_of_reach);
}

TEST_CASE("pvp native: the place ring keeps kRingUs and answers the nearest place") {
    PlaceRing r;
    r.Push(1'000'000, Vec3{1, 0, 0});
    r.Push(1'500'000, Vec3{2, 0, 0});
    r.Push(1'000'000 + kRingUs + 100'000, Vec3{3, 0, 0});  // the first is now older than kRingUs
    CHECK_FALSE(r.At(1'000'000, 100'000));
    CHECK(r.At(1'450'000, 100'000) == Vec3{2, 0, 0});
    CHECK_FALSE(r.At(1'800'000, 100'000));
    // A clock that steps back starts the ring again.
    r.Push(500'000, Vec3{9, 0, 0});
    CHECK(r.At(500'000, 0) == Vec3{9, 0, 0});
    CHECK_FALSE(r.At(2'100'000, 100'000));
}

TEST_CASE("pvp native: a fair strike passes the checks") {
    Scene sc;
    CHECK_FALSE(Refusal(Strike(), sc.view, kNow));
}

TEST_CASE("pvp native: forged or laggy strikes are refused") {
    Scene sc;
    SUBCASE("seen_us in the future or too old: late, never wrapped") {
        auto s = Strike();
        s.seen_us = kNow + 1;
        CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::late);
        s.seen_us = kNow - kStrikeLateUs - 1;
        CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::late);
        s.seen_us = 0;
        CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::late);
    }
    SUBCASE("the hit place off our body at seen_us") {
        auto s = Strike();
        s.at = {2.0f, 1.0f, 0};
        CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::out_of_reach);
        s.at = {0, 3.0f, 0};
        CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::out_of_reach);
    }
    SUBCASE("the attacker far from where we saw it") {
        auto s = Strike();
        s.from = {1.6f, 0, 0};
        CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::out_of_reach);
    }
    SUBCASE("a sword past its reach: where we saw the attacker, not where it says") {
        sc.attacker.Clear();
        for (std::uint64_t t = kNow - 900'000; t <= kNow; t += 50'000) sc.attacker.Push(t, Vec3{3, 0, 0});
        auto s = Strike();
        s.from = {3, 0, 0};
        CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::out_of_reach);
        sc.view.weapon_range = 2.8f;  // a long weapon's Range from the game's data
        CHECK_FALSE(Refusal(s, sc.view, kNow));
        s.source = proto::PvpSource::other;  // the body: no weapon's reach
        CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::out_of_reach);
    }
    SUBCASE("a short Range never goes under 1.3 m") {
        sc.view.weapon_range = 0.2f;
        CHECK_FALSE(Refusal(Strike(), sc.view, kNow));
        sc.view.weapon_range = std::numeric_limits<float>::quiet_NaN();
        CHECK_FALSE(Refusal(Strike(), sc.view, kNow));
    }
    SUBCASE("a shot naming no object we have, or far from it") {
        auto s = Strike();
        s.source = proto::PvpSource::shot;
        s.object = {proto::ObjectKind::made, 1, 4};
        CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::out_of_reach);
        sc.view.object_gap = 2.5f;
        CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::out_of_reach);
        s.source = proto::PvpSource::blast;  // a blast reaches 3 m
        CHECK_FALSE(Refusal(s, sc.view, kNow));
        s.source = proto::PvpSource::shot;
        sc.view.object_gap = 0.5f;
        CHECK_FALSE(Refusal(s, sc.view, kNow));
        sc.view.object_gap = std::numeric_limits<float>::quiet_NaN();
        CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::out_of_reach);
    }
    SUBCASE("not finite places") {
        auto s = Strike();
        s.from[0] = std::numeric_limits<float>::infinity();
        CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::out_of_reach);
    }
    SUBCASE("no ring place near seen_us") {
        sc.own.Clear();
        sc.own.Push(kNow, Vec3{0, 0, 0});
        CHECK(Refusal(Strike(), sc.view, kNow) == proto::PvpOutcome::out_of_reach);
    }
}

TEST_CASE("pvp native: kept off as today, and while downed") {
    Scene sc;
    SUBCASE("downed") { sc.view.downed = true; }
    SUBCASE("down or dead as the up watch sees it (gap 10, row 388: no grace after getting up)") {
        sc.view.local.rising = true;
    }
    SUBCASE("an event") { sc.view.local.event = true; }
    SUBCASE("life not read") { sc.view.local.life.reset(); }
    SUBCASE("dead") { sc.view.local.life = 0; }
    SUBCASE("another scene") { sc.view.attacker.scene = "spot01"; }
    SUBCASE("the attacker not known") { sc.view.attacker.known = false; }
    SUBCASE("no rings") { sc.view.attacker_ring = nullptr; }
    CHECK(Refusal(Strike(), sc.view, kNow) == proto::PvpOutcome::kept_off);
}

TEST_CASE("pvp native: an attacker in the other era's scene of our place is not kept off (row 221)") {
    Scene sc;
    sc.view.local.scene = "Graveyard_Child";
    sc.view.attacker.scene = "Graveyard_Adult";
    CHECK_FALSE(Refusal(Strike(), sc.view, kNow));
    sc.view.attacker.scene = "Kakariko_Adult";  // another place: kept off as before
    CHECK(Refusal(Strike(), sc.view, kNow) == proto::PvpOutcome::kept_off);
}

TEST_CASE("pvp native: a repeated or old seq is dropped, and an attacker who comes back starts again") {
    SeqGate g;
    CHECK(g.Take(1, 1));
    CHECK(g.Take(1, 2));
    CHECK_FALSE(g.Take(1, 2));
    CHECK_FALSE(g.Take(1, 1));
    CHECK(g.Take(3, 1));  // per attacker
    g.Forget(1);          // it left and joined again: its game counts from 1
    CHECK(g.Take(1, 1));
}

TEST_CASE("pvp native: path B's amount is the victim's own, never the attacker 80") {
    const Tables t = KokiriTables();
    proto::PvpKind slash{};
    slash[0] = 7;
    slash[1] = 1;
    proto::PvpKind spin = slash;
    spin[1] = 2;
    CHECK(PathBAmount(t, 11, slash) == 1);
    CHECK(PathBAmount(t, 12, slash) == 2);
    CHECK(PathBAmount(t, 12, spin) == 4);
    proto::PvpKind unknown = slash;
    unknown[1] = 9;
    CHECK_FALSE(PathBAmount(t, 11, unknown));  // a kind the tables do not name
    CHECK_FALSE(PathBAmount(t, 99, slash));    // a weapon they do not name

    Scene sc;
    SeqGate seq;
    Mercy mercy;
    const auto d = DecidePathB(Strike(), true, sc.view, PathBInput{11}, t, seq, mercy, kNow);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);
    CHECK(d->take == 1);
    CHECK(d->result.amount == 1);
    CHECK(d->result.life == 47);
    CHECK(d->replay);
    CHECK(d->result.attacker == 1);
    CHECK(d->result.seq == 1);
}

TEST_CASE("pvp native: path B guards, guard breaks, mercy and drops") {
    const Tables t = KokiriTables();
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    // Guarded: no life falls, and the game's own hit (take 0) meets our shield, so its guard push and clang play
    // on our screen (gap 6: before, nothing played). A guard is no hurt: no mercy starts.
    auto d = DecidePathB(Strike(1), true, sc.view, PathBInput{11, true, false}, t, seq, mercy, kNow);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::guarded);
    CHECK(d->take == 0);
    CHECK(d->replay);
    CHECK(d->result.amount == 0);
    CHECK_FALSE(mercy.Refuses(kNow));
    // A guard that fails: guard broken, taken.
    d = DecidePathB(Strike(2), true, sc.view, PathBInput{12, true, true}, t, seq, mercy, kNow);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::guard_broken);
    CHECK(d->take == 2);
    // Row 388 (OWNER: no invincible frames in PvP): 100 ms after a take, the next strike is taken too.
    d = DecidePathB(Strike(3), true, sc.view, PathBInput{11}, t, seq, mercy, kNow + 100'000);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);
    CHECK(d->take == 1);
    // The same seq again: dropped, no result.
    CHECK_FALSE(DecidePathB(Strike(3), true, sc.view, PathBInput{11}, t, seq, mercy, kNow + 900'000));
    // PvP off, our own, another victim's: dropped.
    CHECK_FALSE(DecidePathB(Strike(4), false, sc.view, PathBInput{11}, t, seq, mercy, kNow));
    auto other = Strike(5);
    other.victim = 3;
    CHECK_FALSE(DecidePathB(other, true, sc.view, PathBInput{11}, t, seq, mercy, kNow));
    auto own = Strike(6);
    own.player_number = 2;
    CHECK_FALSE(DecidePathB(own, true, sc.view, PathBInput{11}, t, seq, mercy, kNow));
    // Row 388: a late strike is the attacker's word too: taken (the rewind only logs it), and it spends its seq.
    auto late = Strike(7);
    late.seen_us = kNow - kStrikeLateUs - 1;
    CHECK(Refusal(late, sc.view, kNow) == proto::PvpOutcome::late);
    d = DecidePathB(late, true, sc.view, PathBInput{11}, t, seq, mercy, kNow);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);
    CHECK_FALSE(DecidePathB(late, true, sc.view, PathBInput{11}, t, seq, mercy, kNow));
    // A kind our tables do not name (row 309): the count the attacker's game made on our copy.
    Scene fresh;
    SeqGate seq2;
    Mercy mercy2;
    auto odd = Strike(8);
    odd.kind[1] = 9;
    odd.amount = 3;
    d = DecidePathB(odd, true, fresh.view, PathBInput{11}, t, seq2, mercy2, kNow);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);
    CHECK(d->take == 3);
    CHECK(d->from == CountFrom::game);
}

TEST_CASE("pvp native: row 309 count: own table, else the game's count, a 0 sword gets today's amount") {
    const Tables t = KokiriTables();
    auto s = Strike();
    s.amount = 6;
    // The table names the weapon and the kind: ours wins, the attacker's 6 is only compared.
    auto c = CountPathB(t, 11, s);
    CHECK(c.amount == 1);
    CHECK(c.from == CountFrom::table);
    // A weapon the table does not name (the broken knife, none read): the game's count.
    c = CountPathB(t, 99, s);
    CHECK(c.amount == 6);
    CHECK(c.from == CountFrom::game);
    // Over our ceiling (a modified game's number): the ceiling, per weapon.
    s.amount = 1000;
    c = CountPathB(t, 99, s);
    CHECK(c.amount == kCountNoWeapon);
    CHECK(c.from == CountFrom::capped);
    auto other = s;
    other.kind[1] = 9;  // a kind the table does not name, with the Master Sword (BaseAttack 2)
    CHECK(CountPathB(t, 12, other).amount == 2 * kCountPerAttack);
    other.amount = 5;
    CHECK(CountPathB(t, 12, other).amount == 5);
    s.amount = -5;
    // A sword the game counted 0 for (the copy's invincible Life, U1): today's sword amount, never less than 242.
    c = CountPathB(t, 99, s);
    CHECK(c.amount == CoopPvp::AmountOf(proto::DamageCause::sword));
    CHECK(c.from == CountFrom::fallback);
    // A shot or blast at 0 stays 0: a stun (a nut, the boomerang), the no-life hit.
    s.amount = 0;
    s.source = proto::PvpSource::shot;
    c = CountPathB(t, 99, s);
    CHECK(c.amount == 0);
    CHECK(c.from == CountFrom::game);
}

TEST_CASE("pvp native: sweep-fix-b1: a 0-counted slash takes the game's own count, every slash the same") {
    // Owner rc0130 game B, P1's Kokiri Sword: the attacker's game counted 0,0,0,1,0,1,0,1,0 (its copy of us in the
    // game's invincible frames: a record of the same kind with no attack); before, every 0 took 2, every 1 took 1.
    const Tables t = FirstTables();  // no kind rows: the game's count
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    KnownCounts known;
    PathBInput in;
    in.weapon = kWeaponKokiri;
    const std::int32_t counted[] = {0, 0, 0, 1, 0, 1, 0, 1, 0};
    std::uint32_t n = 1;
    for (const std::int32_t c : counted) {
        auto s = Strike(n++);
        s.source = proto::PvpSource::sword;
        s.amount = c;
        const auto d = DecidePathB(s, true, sc.view, in, t, seq, mercy, kNow, nullptr, std::nullopt, &known);
        REQUIRE(d);
        CHECK(d->result.outcome == proto::PvpOutcome::taken);
        CHECK(d->take == 1);
        CHECK((d->from == (c == 0 ? (n <= 5 ? CountFrom::weapon : CountFrom::known) : CountFrom::game)));
    }
    // The spin (another kind) keeps its own count; a 0 spin after it takes the spin's, the slash keeps 1.
    auto spin = Strike(n++);
    spin.kind[1] = 2;
    spin.amount = 2;
    auto d = DecidePathB(spin, true, sc.view, in, t, seq, mercy, kNow, nullptr, std::nullopt, &known);
    REQUIRE(d);
    CHECK(d->take == 2);
    spin = Strike(n++);
    spin.kind[1] = 2;
    spin.amount = 0;
    d = DecidePathB(spin, true, sc.view, in, t, seq, mercy, kNow, nullptr, std::nullopt, &known);
    REQUIRE(d);
    CHECK(d->take == 2);
    CHECK(d->from == CountFrom::known);
    auto slash = Strike(n++);
    slash.amount = 0;
    d = DecidePathB(slash, true, sc.view, in, t, seq, mercy, kNow, nullptr, std::nullopt, &known);
    REQUIRE(d);
    CHECK(d->take == 1);
    // Each sword its own: the Master Sword's first 0 takes its BaseAttack 2, not the Kokiri Sword's 1.
    PathBInput master;
    master.weapon = kWeaponMaster;
    slash = Strike(n++);
    slash.amount = 0;
    d = DecidePathB(slash, true, sc.view, master, t, seq, mercy, kNow, nullptr, std::nullopt, &known);
    REQUIRE(d);
    CHECK(d->take == 2);
    CHECK(d->from == CountFrom::weapon);
    // Biggoron's: 4; no weapon our tables name: today's 242 amount; a shot at 0 stays a stun.
    CHECK(CountPathB(t, kWeaponBiggoron, slash).amount == 4);
    CHECK(CountPathB(t, kWeaponBroken, slash).from == CountFrom::fallback);
    auto shot = slash;
    shot.source = proto::PvpSource::shot;
    CHECK(CountPathB(t, kWeaponKokiri, shot, 3).amount == 0);
    // A known count is still held under our ceiling (it came from the attacker's word).
    CHECK(CountPathB(t, kWeaponKokiri, slash, 1000).amount == CountCeiling(t, kWeaponKokiri));
    // Per attacker, forgotten with it.
    CHECK(known.Count(1, kWeaponKokiri, slash.kind) == 1);
    CHECK_FALSE(known.Count(3, kWeaponKokiri, slash.kind));
    known.Forget(1);
    CHECK_FALSE(known.Count(1, kWeaponKokiri, slash.kind));
    known.Note(1, kWeaponKokiri, slash.kind, 0);  // a 0 is never remembered
    CHECK_FALSE(known.Count(1, kWeaponKokiri, slash.kind));
    for (std::uint32_t k = 0; k < 2 * KnownCounts::kPerPlayer; ++k) {
        proto::PvpKind kind{};
        kind[0] = k;
        known.Note(1, kWeaponKokiri, kind, 1);
    }
    known.Note(1, kWeaponKokiri, slash.kind, 3);
    CHECK(known.Count(1, kWeaponKokiri, slash.kind) == 3);
}

TEST_CASE("pvp native: sweep-fix-b1: a native attacker's old melee 242 takes its weapon's own count") {
    const Tables t = FirstTables();
    const auto sword = static_cast<std::uint8_t>(proto::DamageCause::sword);
    const auto hammer = static_cast<std::uint8_t>(proto::DamageCause::hammer);
    const auto arrow = static_cast<std::uint8_t>(proto::DamageCause::arrow);
    CHECK(LegacyMeleeAmount(t, kWeaponKokiri, sword) == 1);
    CHECK(LegacyMeleeAmount(t, kWeaponMaster, sword) == 2);
    CHECK(LegacyMeleeAmount(t, kWeaponBiggoron, sword) == 4);
    CHECK(LegacyMeleeAmount(t, kWeaponStick, sword) == 2);
    CHECK(LegacyMeleeAmount(t, kWeaponHammer, hammer) == 3);
    CHECK_FALSE(LegacyMeleeAmount(t, kWeaponHammer, sword));
    CHECK_FALSE(LegacyMeleeAmount(t, kWeaponKokiri, hammer));
    CHECK_FALSE(LegacyMeleeAmount(t, kWeaponKokiri, arrow));
    CHECK_FALSE(LegacyMeleeAmount(t, kWeaponBroken, sword));
    CHECK_FALSE(LegacyMeleeAmount(t, kWeaponNone, sword));
}

TEST_CASE("pvp native: row 309 switch: the glue is on by default, 0 or off turns it off") {
    CHECK(GlueOn(nullptr));
    CHECK(GlueOn("1"));
    CHECK(GlueOn(""));
    CHECK_FALSE(GlueOn("0"));
    CHECK_FALSE(GlueOn("off"));
    CHECK_FALSE(GlueOn("OFF"));
    // Gap 8: every item's 242 is covered by a native strike of its own item kind.
    const auto key = [](proto::DamageCause c) { return KeyOfCause(static_cast<std::uint8_t>(c)); };
    CHECK(key(proto::DamageCause::sword) == LegacyKey::melee);
    CHECK(key(proto::DamageCause::hammer) == LegacyKey::melee);
    for (const auto cause : {proto::DamageCause::arrow, proto::DamageCause::fire_arrow, proto::DamageCause::ice_arrow,
                             proto::DamageCause::light_arrow}) {
        CHECK(key(cause) == LegacyKey::arrow);
    }
    CHECK(key(proto::DamageCause::seed) == LegacyKey::seed);
    CHECK(key(proto::DamageCause::nut) == LegacyKey::nut);
    CHECK(key(proto::DamageCause::boomerang) == LegacyKey::boomerang);
    CHECK(key(proto::DamageCause::hookshot) == LegacyKey::hookshot);
    CHECK(key(proto::DamageCause::bomb) == LegacyKey::bomb);
    CHECK(key(proto::DamageCause::magic) == LegacyKey::magic);
    for (const auto cause : {proto::DamageCause::unknown, proto::DamageCause::killed, proto::DamageCause::reflected}) {
        CHECK_FALSE(key(cause));
        CHECK_FALSE(LegacyCovered(static_cast<std::uint8_t>(cause)));
    }
    const auto seed = static_cast<std::uint8_t>(proto::DamageCause::seed);
    CHECK(KeyOfStrike(proto::PvpSource::sword, std::nullopt) == LegacyKey::melee);
    CHECK(KeyOfStrike(proto::PvpSource::other, std::nullopt) == LegacyKey::magic);
    CHECK(KeyOfStrike(proto::PvpSource::shot, seed) == LegacyKey::seed);
    CHECK_FALSE(KeyOfStrike(proto::PvpSource::shot, std::nullopt));  // its object's kind not known: no key
    CHECK(KeyOfStrike(proto::PvpSource::blast, static_cast<std::uint8_t>(proto::DamageCause::bomb)) ==
          LegacyKey::bomb);
}

TEST_CASE("pvp native: life never goes under zero on path B") {
    Tables t = KokiriTables();
    t.base_attack[13] = 4;  // Biggoron's
    Scene sc;
    sc.view.local.life = 3;
    SeqGate seq;
    Mercy mercy;
    proto::PvpStrike s = Strike();
    s.kind[1] = 2;  // a spin: 8
    const auto d = DecidePathB(s, true, sc.view, PathBInput{13}, t, seq, mercy, kNow);
    REQUIRE(d);
    CHECK(d->take == 3);
    CHECK(d->result.life == 0);
}

TEST_CASE("pvp native: the _Pvp actor name, and a manifest that has them") {
    CHECK(PvpActor("CoopPuppet_Child") == "CoopPuppet_Child_Pvp");
    CHECK(PvpActor("CoopPuppet_AdultQuiet_Red") == "CoopPuppet_AdultQuiet_Red_Pvp");
    CHECK(PvpActor("CoopPuppet_Child_Pvp") == "CoopPuppet_Child_Pvp");
    CHECK(PvpActor("Player_Child") == "Player_Child");  // the game's own Player: no copy of ours
    // rc17 (native-pvp-0130): the pack's native copy has a PvP twin (native_copy.py).
    CHECK(PvpActor("CoopNative_Child") == "CoopNative_Child_Pvp");
    CHECK(PvpActor("CoopNative_Adult_Pvp") == "CoopNative_Adult_Pvp");
    CHECK(OnlyPvpDiffers("CoopNative_Adult", "CoopNative_Adult_Pvp"));
    CHECK_FALSE(OnlyPvpDiffers("CoopNative_Adult_Pvp", "CoopPuppet_Adult_Pvp"));
    CHECK_FALSE(OnlyPvpDiffers("CoopNative_Child_Pvp", "CoopNative_Adult_Pvp"));
    CHECK(IsPvpActor("CoopPuppet_Child_Pvp"));
    CHECK_FALSE(IsPvpActor("CoopPuppet_Child"));
    CHECK(OnlyPvpDiffers("CoopPuppet_Child", "CoopPuppet_Child_Pvp"));
    CHECK(OnlyPvpDiffers("CoopPuppet_Child_Pvp", "CoopPuppet_Child"));
    CHECK_FALSE(OnlyPvpDiffers("CoopPuppet_Child", "CoopPuppet_Adult_Pvp"));
    CHECK_FALSE(OnlyPvpDiffers("CoopPuppet_Child", "CoopPuppet_Child"));
    CHECK(PackHasPvp(R"({"actors": [{"actor": "A", "pvp": {"x": 1}}], "pvp": true})"));
    CHECK(PackHasPvp(R"({"pvp" : true})"));
    CHECK_FALSE(PackHasPvp(R"({"actors": [{"actor": "A", "pvp": {"x": 1}}]})"));
    CHECK_FALSE(PackHasPvp(R"({"liftable": true})"));
    CHECK_FALSE(PackHasPvp(""));
}

TEST_CASE("pvp native: the weapon from PLAYER_EQUIP's name, and the first tables") {
    CHECK(WeaponOf("Weapon_Sword_Kokiri") == kWeaponKokiri);
    CHECK(WeaponOf("Weapon_Sword_Kokiri_Alb") == kWeaponKokiri);
    CHECK(WeaponOf("Weapon_Sword_Master") == kWeaponMaster);
    CHECK(WeaponOf("Weapon_Sword_Biggoron_Alb") == kWeaponBiggoron);
    CHECK(WeaponOf("Weapon_Sword_Giant") == kWeaponGiant);
    CHECK(WeaponOf("Weapon_Sword_BrokenGiant") == kWeaponBroken);
    CHECK(WeaponOf("Weapon_Sword_BrokenBiggoron") == kWeaponBroken);
    CHECK(WeaponOf("Weapon_Stick") == kWeaponStick);
    CHECK(WeaponOf("Weapon_Hammer") == kWeaponHammer);
    CHECK(WeaponOf("Shield_Deku") == kWeaponNone);
    CHECK(WeaponOf("") == kWeaponNone);
    const Tables t = FirstTables();
    CHECK(t.base_attack.at(kWeaponKokiri) == 1);
    CHECK(t.base_attack.at(kWeaponMaster) == 2);
    CHECK(t.base_attack.at(kWeaponBiggoron) == 4);
    CHECK(t.base_attack.at(kWeaponGiant) == 4);
    CHECK(t.base_attack.at(kWeaponHammer) == 3);
    CHECK(t.base_attack.at(kWeaponStick) == 2);
    CHECK(t.base_attack.count(kWeaponBroken) == 0);
    // No kind is named until U2/U7, but path B is live (row 309): a strike takes the game's own count.
    CHECK(PathBLive(t));
    CHECK(PathBLive(KokiriTables()));
    CHECK_FALSE(PathBLive(Tables{}));
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    PathBInput in;
    in.weapon = kWeaponKokiri;
    auto s = Strike();
    s.amount = 2;
    const auto d = DecidePathB(s, true, sc.view, in, t, seq, mercy, kNow);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);
    CHECK(d->take == 2);
    CHECK(d->replay);
}

TEST_CASE("pvp native: guarding is a guard animation facing the attacker") {
    const proto::Quat ahead{0, 0, 0, 1};                     // facing +z
    const proto::Quat back{0, 1, 0, 0};                      // turned 180 degrees about y: facing -z
    const float s = std::sqrt(0.5f);
    const proto::Quat right{0, s, 0, s};                     // 90 degrees about y: facing +x
    const Vec3 self{0, 0, 0};
    CHECK(GuardAnim("Act_Guard_Wait"));
    CHECK(GuardAnim("reactionGUARD"));
    CHECK_FALSE(GuardAnim("Act_Walk"));
    const float d60 = 60.0f, d120 = 120.0f;
    CHECK(FacesToward(ahead, self, Vec3{0, 0, 2}, d60));
    CHECK(FacesToward(ahead, self, Vec3{1, 0, 2}, d60));          // 27 degrees off
    CHECK_FALSE(FacesToward(ahead, self, Vec3{2, 0, 0.5f}, d60)); // 76 degrees off
    CHECK(FacesToward(ahead, self, Vec3{2, 0, 0.5f}, d120));
    CHECK_FALSE(FacesToward(back, self, Vec3{0, 0, 2}, d120));
    CHECK(FacesToward(right, self, Vec3{2, 0, 0}, d60));
    CHECK_FALSE(FacesToward(ahead, self, self, d120));              // on top of us: no direction
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(Guarding(true, false, proto::Quat{nan, 0, 0, 1}, self, Vec3{0, 0, 2}));
    CHECK_FALSE(Guarding(true, false, std::nullopt, self, Vec3{0, 0, 2}));
    CHECK_FALSE(Guarding(false, false, ahead, self, Vec3{0, 0, 2}));
}

// Gap 5 (reports/pvp-study.md, reports/pvp-guard.md): blocking failed while strafing. The game's guard is
// EquipmentUser +0x13a0 bit 5, set from ANY AS slot (main+0x20f430..0x20f5e8), and its angle is
// GuardableAngleMaxDeg 120 from the facing, cut to BackwardAtkAngleMinDegForToggle 90 while Z-targeting.
TEST_CASE("pvp native: guarding is the game's guard bit at the game's angle (gap 5)") {
    const proto::Quat ahead{0, 0, 0, 1};  // facing +z
    const Vec3 self{0, 0, 0};
    // Packed as CoopObjects::OurLinkGuardWords: bit 63 read, bits 8-39 EquipmentUser +0x13a0, bits 0-7 part +0x32.
    const std::uint64_t up = kGuardWordsRead | (std::uint64_t{0x20} << kGuardWordsEuShift);
    const std::uint64_t down = kGuardWordsRead | (std::uint64_t{0x40} << kGuardWordsEuShift) | 0x10;
    CHECK(GameGuardBit(up) == std::optional<bool>{true});
    CHECK(GameGuardBit(down) == std::optional<bool>{false});
    CHECK_FALSE(GameGuardBit(std::uint64_t{0x20} << kGuardWordsEuShift));  // no read bit: not read
    CHECK_FALSE(GameGuardBit(std::nullopt));

    // Z-strafing with the shield up: the main AS is the lock-on walk, the shield is the upper body's. The game's bit
    // is set, so it guards (the old main-AS-name rule said no: the bug).
    const std::optional<std::string_view> strafe{"LockOnMove"};
    CHECK_FALSE(GuardAnim(*strafe));
    CHECK(GuardOn(up, strafe));
    CHECK(LockOnStance(*strafe));
    CHECK(Guarding(GuardOn(up, strafe), LockOnStance(*strafe), ahead, self, Vec3{0, 0, 2}));
    // Crouch guard and the crouching lock-on walk: the same bit.
    CHECK(GuardOn(up, std::optional<std::string_view>{"CrouchLockOnMove"}));
    CHECK(GuardOn(up, std::optional<std::string_view>{"Wait"}));
    // A guard name but the game says no (the shield down, broken, or none in hand): no guard.
    CHECK_FALSE(GuardOn(down, std::optional<std::string_view>{"ReactionGuardBreak"}));
    // Words not read: the AS name rule.
    CHECK(GuardOn(std::nullopt, std::optional<std::string_view>{"CrouchGuard"}));
    CHECK_FALSE(GuardOn(std::nullopt, strafe));
    CHECK_FALSE(GuardOn(std::nullopt, std::nullopt));

    // The angle: 120 degrees from the facing, 90 while Z-targeting (IsGuardFailureAttackerBackward).
    CHECK(GuardHalfDeg(false) == kGuardableAngleMaxDeg);
    CHECK(GuardHalfDeg(true) == kBackwardAtkAngleMinDegForToggle);
    const auto at_deg = [&](float deg) {
        const float r = deg * 3.14159265f / 180.0f;
        return Vec3{2.0f * std::sin(r), 0, 2.0f * std::cos(r)};
    };
    CHECK(Guarding(true, false, ahead, self, at_deg(75)));    // the old 60 degrees refused it
    CHECK(Guarding(true, true, ahead, self, at_deg(75)));
    CHECK(Guarding(true, false, ahead, self, at_deg(-110)));
    CHECK_FALSE(Guarding(true, true, ahead, self, at_deg(-110)));  // beside/behind while Z-targeting
    CHECK_FALSE(Guarding(true, true, ahead, self, at_deg(90)));
    CHECK_FALSE(Guarding(true, false, ahead, self, at_deg(130)));
    CHECK_FALSE(Guarding(true, false, ahead, self, at_deg(180)));

    // The ring keeps each frame's guard and stance: a strike seen while Z-strafing with the shield up is guarded.
    GuardRing ring;
    ring.Push(1'000'000, GuardOn(up, strafe), true, ahead, self);
    ring.Push(1'016'000, GuardOn(down, strafe), true, ahead, self);
    CHECK(ring.Toward(1'000'000, 8'000, at_deg(30)));
    CHECK_FALSE(ring.Toward(1'000'000, 8'000, at_deg(100)));   // Z-targeting: 90 at most
    CHECK_FALSE(ring.Toward(1'016'000, 8'000, at_deg(30)));    // lowered
}

TEST_CASE("pvp native: a copy's hit is a strike only when its step's copy moved, on the same actor, not our replay") {
    // replay-handle-0122 (B #214): the print of the copy's Life+0x1b20.. (the step's copy of the whole record it took
    // last; an attack id alone repeats, review-b213-1) with our TakenId; +0x1b18 is the attacker's link id.
    using CoopHitReplay::StepLook;
    constexpr std::uint32_t kNo = 0xffffffffu;
    constexpr std::uint64_t kOurs = 0xbe0000000001ull;  // our replay's print (Replayer::Print)
    CopyHitWatch w;
    CHECK_FALSE(w.Moved(2, 0x100, StepLook{5, kNo}, kOurs));         // first sight: no strike
    CHECK_FALSE(w.Moved(2, 0x100, StepLook{5, kNo}, kOurs));         // unchanged
    CHECK(w.Moved(2, 0x100, StepLook{7, kNo}, kOurs));               // our game's own hit
    CHECK(w.Moved(2, 0x100, StepLook{8, kNo}, kOurs));               // another, same attacker
    CHECK_FALSE(w.Moved(2, 0x100, StepLook{kOurs, 0x1000}, kOurs));  // our own third-game replay on it
    CHECK_FALSE(w.Moved(2, 0x100, StepLook{kOurs, 0x1001}, kOurs));  // and another (the same copy)
    CHECK(w.Moved(2, 0x100, StepLook{9, 0x1001}, kOurs));            // our own hit after it
    CHECK_FALSE(w.Moved(2, 0x200, StepLook{11, kNo}, kOurs));        // a re-made copy: starts again
    CHECK(w.Moved(2, 0x200, StepLook{13, kNo}, kOurs));
    CHECK_FALSE(w.Moved(3, 0x300, StepLook{1, kNo}, kOurs));         // each player its own
    w.Forget(2);
    CHECK_FALSE(w.Moved(2, 0x200, StepLook{15, kNo}, kOurs));        // forgotten: first sight again
    w.Reset();
    CHECK_FALSE(w.Moved(3, 0x300, StepLook{2, kNo}, kOurs));
}

TEST_CASE("pvp native: a strike is made only from our own hit on another player's copy") {
    CopyHit hit;
    hit.victim = 2;
    hit.from.our_link = true;
    hit.kind[0] = 7;
    hit.kind[1] = 1;
    hit.amount = 4;
    hit.at = {0.3f, 1.0f, 0};
    hit.attacker_at = {1, 0, 0};
    const Vec3 copy_at{0, 0, 0};
    auto s = MakeStrike(hit, 1, 3, kSeen, copy_at);
    REQUIRE(s);
    // Row 379: sent with 0 in the player field, as every client message: Client::send refuses anything else (with
    // our number there no strike ever left the game). The server writes the attacker's number in.
    CHECK(s->player_number == proto::kPlayerSelf);
    CHECK(proto::check_received(*s, proto::Sender::client, proto::channel_of(*s)) == proto::Error::none);
    s->player_number = 1;  // as the server relays it
    CHECK(proto::check_received(*s, proto::Sender::server, proto::channel_of(*s)) == proto::Error::none);
    CHECK(s->victim == 2);
    CHECK(s->seq == 3);
    CHECK(s->seen_us == kSeen);
    CHECK(s->kind == hit.kind);
    CHECK(s->amount == 4);
    CHECK(s->source == proto::PvpSource::sword);
    CHECK(s->object == proto::ObjectId{});
    CHECK(s->at == hit.at);
    CHECK(s->copy_at == copy_at);
    CHECK(s->from == hit.attacker_at);
    // The victim's rules take what we make (the Scene: we are P1 1 m away, P2 at the origin).
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    PathBInput in;
    in.weapon = 11;
    const auto d = DecidePathB(*s, true, sc.view, in, KokiriTables(), seq, mercy, kNow);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);
    CHECK(d->take == 1);  // the victim's own count, never our 4

    CopyHit enemy = hit;
    enemy.from.our_link = false;  // an enemy's hit on the copy
    CHECK_FALSE(MakeStrike(enemy, 1, 4, kSeen, copy_at));
    CopyHit shot = enemy;
    shot.own_shot = true;  // ours, but its made object is not named: the victim could not check it
    CHECK_FALSE(MakeStrike(shot, 1, 4, kSeen, copy_at));
    CopyHit named = enemy;
    named.from.made = proto::ObjectId{proto::ObjectKind::made, 1, 9};
    const auto ns = MakeStrike(named, 1, 4, kSeen, copy_at);
    REQUIRE(ns);
    CHECK(ns->source == proto::PvpSource::shot);
    CHECK(ns->object == *named.from.made);
    CHECK(proto::check_received(*ns, proto::Sender::client, proto::channel_of(*ns)) == proto::Error::none);
    CHECK_FALSE(MakeStrike(hit, 2, 4, kSeen, copy_at));  // our own copy? never
    CHECK_FALSE(MakeStrike(hit, 1, 4, 0, copy_at));      // no sample shown: no seen time
    CopyHit far = hit;
    far.victim = proto::kMaxPlayers + 1;
    CHECK_FALSE(MakeStrike(far, 1, 4, kSeen, copy_at));
    CopyHit bad = hit;
    bad.at[1] = std::numeric_limits<float>::infinity();
    CHECK_FALSE(MakeStrike(bad, 1, 4, kSeen, copy_at));
    CopyHit loud = hit;
    loud.amount = 1000;
    CHECK(MakeStrike(loud, 1, 4, kSeen, copy_at)->amount == proto::kMaxPvpLife);
}

TEST_CASE("pvp native: what a game that is not the victim does with a result") {
    proto::PvpResult r;
    r.player_number = 2;  // the victim
    r.attacker = 1;
    r.outcome = proto::PvpOutcome::taken;
    CHECK(PlayResult(r, 3) == ResultPlay::replay_on_copy);  // a third game
    CHECK(PlayResult(r, 1) == ResultPlay::none);            // the attacker saw its own hit
    CHECK(PlayResult(r, 2) == ResultPlay::none);            // the victim's own (the server never sends it back)
    CHECK(PlayResult(r, 0) == ResultPlay::none);
    r.outcome = proto::PvpOutcome::guard_broken;
    CHECK(PlayResult(r, 3) == ResultPlay::replay_on_copy);
    r.outcome = proto::PvpOutcome::guarded;
    CHECK(PlayResult(r, 1) == ResultPlay::none);  // the attacker: the game's own recoil (p3), nothing to play
    CHECK(PlayResult(r, 3) == ResultPlay::none);
    for (auto o : {proto::PvpOutcome::invincible, proto::PvpOutcome::late, proto::PvpOutcome::out_of_reach,
                   proto::PvpOutcome::kept_off}) {
        r.outcome = o;
        CHECK(PlayResult(r, 3) == ResultPlay::none);
        CHECK(PlayResult(r, 1) == ResultPlay::none);
    }
}

TEST_CASE("pvp native: gap 11: a zero-life kind (a nut's, the boomerang's stun) still plays the game's hit") {
    const Tables t = KokiriTables();
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    auto s = Strike(1);
    s.source = proto::PvpSource::other;
    s.kind[1] = 9;  // not in our tables: the attacker's game's count, 0
    s.amount = 0;
    const auto d = DecidePathB(s, true, sc.view, PathBInput{11}, t, seq, mercy, kNow);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);
    CHECK(d->take == 0);
    CHECK(d->replay);  // the impact plays, nothing falls
}

TEST_CASE("pvp native: gap 7: a _Pvp copy's Life step takes the hit, never the death, and heals back") {
    // A hit takes what it takes while the copy keeps one quarter.
    CHECK(CopyLifeStep(12, 2, 12) == 2);
    CHECK(CopyLifeStep(12, 40, 12) == 11);  // Biggoron's spin on 3 hearts: down to 1, the reaction plays
    CHECK(CopyLifeStep(1, 4, 12) == 0);     // at 1: nothing more falls (never 0, never the game's death)
    CHECK(CopyLifeStep(0, 4, 12) == 0);
    // No hit this step: back to the full life through the game's heal (a negative sum).
    CHECK(CopyLifeStep(10, 0, 12) == -2);
    CHECK(CopyLifeStep(12, 0, 12) == 0);
    CHECK(CopyLifeStep(0, 0, 12) == 0);     // a life already 0 is not raised here
    CHECK(CopyLifeStep(10, -3, 12) == -3);  // the game's own heal goes as it is
}

TEST_CASE("pvp native: gap 7: the live copies' Life components are held, others are the game's") {
    CopyLives lives;
    CHECK_FALSE(lives.Step(0x1100, 12, 4));  // nothing published: the game's own step
    lives.Publish({0x1100, 0, 0x1200});
    CHECK(lives.Holds(0x1100));
    CHECK(lives.Holds(0x1200));
    CHECK_FALSE(lives.Holds(0));
    CHECK_FALSE(lives.Step(0x1300, 12, 4));
    // The first step reads the full life; a hit is held at one quarter; the next step heals back to it.
    REQUIRE(lives.Step(0x1100, 12, 0));
    CHECK(*lives.Step(0x1100, 12, 99) == 11);
    CHECK(*lives.Step(0x1100, 1, 0) == -11);
    // The full life is the most seen (a copy whose hearts grew).
    CHECK(*lives.Step(0x1200, 16, 0) == 0);
    CHECK(*lives.Step(0x1200, 12, 0) == -4);
    // A copy that goes (a re-make, PvP off) is forgotten with its full life; one made at the same address starts
    // again from its own.
    lives.Publish({0x1200});
    CHECK_FALSE(lives.Holds(0x1100));
    CHECK_FALSE(lives.Step(0x1100, 12, 4));
    lives.Publish({0x1200, 0x1100});
    CHECK(*lives.Step(0x1100, 8, 0) == 0);
    CHECK(*lives.Step(0x1100, 6, 0) == -2);
    // Every slot of every player's two bodies fits.
    std::vector<std::uint64_t> all;
    for (std::uint64_t i = 1; i <= CopyLives::kSlots; ++i) all.push_back(0x10000 * i);
    lives.Publish(all);
    for (const auto c : all) CHECK(lives.Holds(c));
    lives.Reset();
    for (const auto c : all) CHECK_FALSE(lives.Holds(c));
}

TEST_CASE("pvp native: review-b212-2: a copy flinches at every hit, not only the first ones (the step clamps a heal)") {
    // The hook's whole step for one copy: CopyLives, then the one heal path, then the game's own step (which clamps
    // a negative sum to 0 at main+0x49dcbc before it takes the sum off the life).
    CopyLives lives;
    lives.Publish({0x1100});
    const auto step = [&](std::int32_t life, std::int32_t sum) {
        const std::int32_t held = *lives.Step(0x1100, life, sum);
        const auto heal = CoopActorEvents::HealInStep(life, held);
        const std::int32_t written = heal.write ? heal.life : life;
        return std::pair{CoopActorEvents::GameStepLife(written, heal.sum), heal.sum};
    };
    std::int32_t life = 12;
    life = step(life, 0).first;  // the first step reads the full life
    for (int hit = 0; hit < 5; ++hit) {
        const auto [after_hit, taken] = step(life, 8);  // a Master Sword spin each time
        CHECK(taken == 8);                              // the game takes it: its reaction plays, every hit
        CHECK(after_hit == 4);
        life = step(after_hit, 0).first;  // the next frame, no hit
        CHECK(life == 12);               // back to full (a negative sum alone stuck it at 1: 11, 0, 0, ...)
    }
    // The negative sum alone, as before this fix, is lost in the game's clamp.
    CHECK(CoopActorEvents::GameStepLife(4, CopyLifeStep(4, 0, 12)) == 4);
}

TEST_CASE("pvp native: row 382: only the body drawn at the player's place is a lock-on target") {
    using B = CopyAim::Body;
    constexpr std::uint32_t ours = 1u << kAimReason;
    static_assert(kAimReason < 32);
    CopyAim s;
    // A twin shown (a target, valid: reasons 0) and its donor parked (still valid: the bug's state).
    const B twin{0x100, 0x1160, true, 0};
    const B donor{0x200, 0x2160, false, 0};
    CHECK(CopyAim::AsWanted(twin));
    CHECK_FALSE(CopyAim::AsWanted(donor));
    REQUIRE(s.Next({twin, donor}));
    CHECK(s.Next({twin, donor})->actor == donor.actor);
    CHECK(CopyAim::Flag(donor) == 0);  // w2 bit 0 clear: our reason is set, the sender goes invalid
    s.Called(donor);
    const B donor_off{0x200, 0x2160, false, ours};
    CHECK(CopyAim::AsWanted(donor_off));
    CHECK_FALSE(s.Next({twin, donor_off}));  // as wanted: no call
    // The swap (a swing): the donor is drawn, the twin parked. Round 3: the drawn one is made a target FIRST (so
    // our lock can be handed to it, LockHandOverTo), then the parked one is taken out. (Out first was the old
    // order: the lock let go at every swap.)
    const B twin_parked{0x100, 0x1160, false, 0};
    const B donor_drawn{0x200, 0x2160, true, ours};
    REQUIRE(s.Next({twin_parked, donor_drawn}));
    CHECK(s.Next({twin_parked, donor_drawn})->actor == donor_drawn.actor);
    CHECK(CopyAim::Flag(donor_drawn) == 1);  // w2 bit 0 set: our reason is cleared
    s.Called(donor_drawn);
    const B donor_on{0x200, 0x2160, true, 0};
    REQUIRE(s.Next({twin_parked, donor_on}));
    CHECK(s.Next({twin_parked, donor_on})->actor == twin_parked.actor);
    s.Called(twin_parked);
    const B twin_off{0x100, 0x1160, false, ours};
    CHECK_FALSE(s.Next({donor_on, twin_off}));
    // The game's own reasons (bit 0) are never ours to clear: a target whose sender the game turned off stays off.
    CHECK(CopyAim::AsWanted(B{0x300, 0x3160, true, 1u}));
    // Ours is a bit no game call passes (review-c123-35: 7 is one of them), and one the u32 reasons word has.
    CHECK(kAimReason == 31);
    for (const std::uint32_t game : kGameAimReasons) CHECK(kAimReason != game);
    CHECK(CopyAim::AsWanted(B{0x300, 0x3160, false, (1u << 31) | (1u << 7)}));  // ours set: out, whatever the game's
    CHECK_FALSE(CopyAim::AsWanted(B{0x300, 0x3160, false, 1u << 7}));          // the game's 7 alone is not ours
    // A switch that does not take is tried kAimTries times, then given up (logged by the caller); it is asked
    // again once a read shows it as wanted (a re-made body at the same sender).
    for (unsigned i = 0; i < kAimTries; ++i) {
        REQUIRE(s.Next({donor}));
        s.Called(donor);
    }
    CHECK(s.GivenUp(donor));
    CHECK_FALSE(s.Next({donor}));
    CHECK_FALSE(s.Next({donor_off}));  // read as wanted: forgotten
    CHECK_FALSE(s.GivenUp(donor));
    CHECK(s.Next({donor})->actor == donor.actor);
    // No actor or no sender: never asked.
    CHECK_FALSE(s.Next({B{0, 0x1, false, 0}, B{0x1, 0, false, 0}}));
    // The game's own switch (OneShotAttentionSenderChangeValid's run calls it) and its words.
    CHECK(kSenderChangeValid == 0x6b9890);
    CHECK(kComponentAttentionSender == 0x160);
    CHECK(kSenderReasons == 0x38);
}

TEST_CASE("pvp native: row 382: our lock-on is handed to the player's shown body at a swap, not dropped") {
    using L = LockBody;
    // P2's twin (id 7) was shown and is our lock; the swap draws their donor (id 9), now a target (valid).
    const L twin_out{0x100, 7, 2, false, true};
    const L donor_in{0x200, 9, 2, true, true};
    REQUIRE(LockHandOverTo(7, {twin_out, donor_in}));
    CHECK(*LockHandOverTo(7, {twin_out, donor_in}) == donor_in.actor);
    // Once handed (the lock names the donor) nothing more; the twin is then taken out by CopyAim.
    CHECK_FALSE(LockHandOverTo(9, {twin_out, donor_in}));
    // The shown body not a target yet (CopyAim makes it one first): no hand-over this step.
    CHECK_FALSE(LockHandOverTo(7, {twin_out, L{0x200, 9, 2, true, false}}));
    // No lock, a lock on someone else (an enemy, id 5), or on the shown body: nothing.
    CHECK_FALSE(LockHandOverTo(kNoLockId, {twin_out, donor_in}));
    CHECK_FALSE(LockHandOverTo(5, {twin_out, donor_in}));
    CHECK_FALSE(LockHandOverTo(9, {L{0x100, 7, 2, false, true}, L{0x200, 9, 2, true, true}}));
    // Never to another player's body: P3's shown body is not P2's.
    CHECK_FALSE(LockHandOverTo(7, {twin_out, L{0x300, 11, 3, true, true}}));
    // A plain _Pvp puppet hidden for a hide has no shown body: the lock lets go (CopyAim takes it out).
    CHECK_FALSE(LockHandOverTo(7, {twin_out}));
    // A body whose id could not be read is never a hand-over target.
    CHECK_FALSE(LockHandOverTo(7, {twin_out, L{0x200, kNoLockId, 2, true, true}}));
    // The game's words (the lock-on manager and its ActorLink::Set, read from main; see coop_pvp_native.h).
    CHECK(kCursorManagerSlot == 0x4e24b28);
    CHECK(kCursorLockLink == 0xb38);
    CHECK(kLinkActorId == 0x10);
    CHECK(kActorId == 0x18);
    CHECK(kActorLinkSet == 0x2bc440);
}

// --- Gap 4: native hits on the victim (reports/pvp-native-hit.md) ---

TEST_CASE("pvp native gap 4: a copy's sword may hit our Link only while every gate condition holds") {
    GateInput in;
    in.pvp_on = true;
    in.wanted = true;
    CHECK(GateOpen(in));
    CHECK(BladeLayer(GateOpen(in)) == kLayerEnemyAttack);
    for (int i = 0; i < 5; ++i) {
        GateInput c = in;
        if (i == 0) c.pvp_on = false;
        if (i == 1) c.wanted = false;    // not the _Pvp actor (downed player, older peer, no pack)
        if (i == 2) c.kept_off = true;   // our Link downed, in an event, a menu, a load, another scene
        if (i == 3) c.mercy = true;      // our one invincible time
        if (i == 4) c.paid = true;       // path B just took that player's strike
        CHECK_FALSE(GateOpen(c));
        CHECK(BladeLayer(GateOpen(c)) == kLayerPlayerAttack);
    }
    // The game's own numbers (PhiveConfig LayerSensorCollection; main+0x3e59e00 = {8, 8, 7, 9}).
    CHECK(kLayerPlayerAttack == 7);
    CHECK(kLayerEnemyAttack == 8);
    CHECK(kSetLayer == 0x8d52f0);
    CHECK(kPartsControllerSet == 0x3b8);
}

TEST_CASE("pvp native gap 4: whose hit on our Link: a body or its sword exactly, else the nearest body's place") {
    std::vector<NativeBody> bodies;
    bodies.push_back(NativeBody{1, 0x1000, 0x1100, Vec3{5, 0, 0}});
    bodies.push_back(NativeBody{1, 0x1200, 0, Vec3{50, 0, 0}});  // P1's parked twin, no sword in hand
    bodies.push_back(NativeBody{3, 0x3000, 0x3100, Vec3{0, 0, 0}});
    const Vec3 far{100, 0, 0};
    auto m = NativeHitFrom(bodies, 0x1100, far);  // P1's sword
    CHECK(m.number == 1);
    CHECK(m.exact);
    m = NativeHitFrom(bodies, 0x3000, far);  // P3's body
    CHECK(m.number == 3);
    CHECK(m.exact);
    m = NativeHitFrom(bodies, 0xdead, Vec3{5.5f, 0, 0});  // a sensor word: the place, P1 at 0.5 m
    CHECK(m.number == 1);
    CHECK_FALSE(m.exact);
    m = NativeHitFrom(bodies, 0, Vec3{0.2f, 0, 0.1f});  // nearer P3
    CHECK(m.number == 3);
    CHECK(NativeHitFrom(bodies, 0xdead, Vec3{2.5f, 0, 0}).number == 0);  // nobody within 1 m: an enemy's
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(NativeHitFrom(bodies, 0xdead, Vec3{nan, 0, 0}).number == 0);
    CHECK(NativeHitFrom({}, 0x1100, Vec3{5, 0, 0}).number == 0);
    // A body without a sword (0) never matches an attacker word of 0.
    std::vector<NativeBody> bare{NativeBody{2, 0x2000, 0, Vec3{nan, nan, nan}}};
    CHECK(NativeHitFrom(bare, 0, far).number == 0);
}

TEST_CASE("pvp native gap 4: the Life step credits an open gate, refuses a closed one's sword, leaves the rest") {
    const std::uint32_t open1 = 1u << 1;
    auto c = NativeStep(NativeMatch{1, true}, 12, open1, 0);
    CHECK(c.take == 12);
    CHECK(c.credit);
    CHECK_FALSE(c.refused);
    c = NativeStep(NativeMatch{1, false}, 12, open1, 0);  // by place, gate open: credited
    CHECK(c.take == 12);
    CHECK(c.credit);
    c = NativeStep(NativeMatch{3, true}, 12, open1, 0);  // P3's own sword while its gate is closed: refused
    CHECK(c.take == 0);
    CHECK(c.refused);
    CHECK_FALSE(c.credit);
    c = NativeStep(NativeMatch{3, false}, 12, open1, 0);  // an enemy's hit beside P3's copy: untouched, no credit
    CHECK(c.take == 12);
    CHECK_FALSE(c.credit);
    CHECK_FALSE(c.refused);
    c = NativeStep(NativeMatch{}, 12, ~0u, 0);  // nobody's
    CHECK(c.take == 12);
    CHECK_FALSE(c.credit);
    c = NativeStep(NativeMatch{1, true}, 0, open1, 0);  // a guarded touch: credit 0 (settles the strike as guarded)
    CHECK(c.take == 0);
    CHECK(c.credit);
}

TEST_CASE("pvp native gap 4: the ledger settles oldest first, expires after 2 s, and remembers a paid strike 1 s") {
    NativeLedger l;
    l.Note(1, 8, kNow);
    l.Note(1, 4, kNow + 100'000);
    l.Note(2, 6, kNow);
    CHECK(l.Waiting(1) == 2);
    auto c = l.Settle(1, kNow + 300'000);
    REQUIRE(c);
    CHECK(c->amount == 8);
    c = l.Settle(1, kNow + 300'000);
    REQUIRE(c);
    CHECK(c->amount == 4);
    CHECK_FALSE(l.Settle(1, kNow + 300'000));
    CHECK_FALSE(l.Settle(3, kNow));
    CHECK_FALSE(l.Settle(0, kNow));
    // P2's credit is past its 2 s: Settle drops it; Expire hands it out once.
    NativeLedger e;
    e.Note(2, 6, kNow);
    CHECK(e.Expire(kNow + kCreditUs).empty());
    const auto gone = e.Expire(kNow + kCreditUs + 1);
    REQUIRE(gone.size() == 1);
    CHECK(gone[0].first == 2);
    CHECK(gone[0].second.amount == 6);
    CHECK(e.Expire(kNow + kCreditUs + 2).empty());
    CHECK_FALSE(l.Settle(2, kNow + kCreditUs + 1));
    // A credit stamped after now (a clock step back) is not kept forever.
    NativeLedger back;
    back.Note(1, 3, kNow + 5'000'000);
    CHECK_FALSE(back.Settle(1, kNow));
    // Paid: that player's sword refused for 1 s.
    l.Paid(1, kNow);
    CHECK(l.PaidNow(1, kNow));
    CHECK(l.PaidNow(1, kNow + kNetPaidUs - 1));
    CHECK_FALSE(l.PaidNow(1, kNow + kNetPaidUs));
    CHECK_FALSE(l.PaidNow(2, kNow));
    // At most kCreditsPerPlayer wait; a player who leaves forgets everything.
    for (std::size_t i = 0; i < kCreditsPerPlayer + 4; ++i) l.Note(4, static_cast<std::int32_t>(i), kNow);
    CHECK(l.Waiting(4) == kCreditsPerPlayer);
    l.Forget(4);
    l.Forget(1);
    CHECK(l.Waiting(4) == 0);
    CHECK_FALSE(l.PaidNow(1, kNow));
    l.Note(5, -3, kNow);  // a negative sum counts as 0
    const auto zero = l.Settle(5, kNow);
    REQUIRE(zero);
    CHECK(zero->amount == 0);
}

TEST_CASE("pvp native gap 4: a strike of a swing our game already dealt settles it, never takes twice") {
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    NativeLedger ledger;
    const Tables t = KokiriTables();
    // The copy's sword hit our Link here 100 ms ago: the game took 6 (life 48 -> 42).
    ledger.Note(1, 6, kNow - 100'000);
    sc.view.local.life = 42;
    auto d = DecidePathB(Strike(1), true, sc.view, PathBInput{11}, t, seq, mercy, kNow, &ledger);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);
    CHECK(d->result.amount == 6);  // our game's count, not the attacker's 80, not path B's again
    CHECK(d->result.life == 42);
    CHECK(d->take == 0);
    CHECK_FALSE(d->replay);
    CHECK(d->from == CountFrom::native);
    CHECK_FALSE(ledger.PaidNow(1, kNow));
    // The root cause this pins: without the ledger (the old code) the same strike is replayed on top of the hit
    // our game already dealt, one round trip later: a second take.
    SeqGate seq_old;
    Mercy mercy_old;
    const auto old = DecidePathB(Strike(1), true, sc.view, PathBInput{11}, t, seq_old, mercy_old, kNow);
    REQUIRE(old);
    CHECK(old->replay);
    CHECK(old->take == 1);
    // A late strike (the rewind would say late) still settles its swing: the hit happened here.
    ledger.Note(1, 4, kNow);
    proto::PvpStrike late = Strike(2);
    late.seen_us = kNow - 2'000'000;
    d = DecidePathB(late, true, sc.view, PathBInput{11}, t, seq, mercy, kNow, &ledger);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);
    CHECK(d->result.amount == 4);
    // A guarded touch (the game took 0, our shield up) answers guarded.
    ledger.Note(1, 0, kNow);
    d = DecidePathB(Strike(3), true, sc.view, PathBInput{11, true, false}, t, seq, mercy, kNow, &ledger);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::guarded);
    CHECK(d->result.amount == 0);
    // Row 388: a touch the game took 0 for WITHOUT a guard (our Link's own invincible frames refused it) is no
    // answer: before, it settled the strike as guarded and the hit was lost. Now the strike takes its own count.
    ledger.Note(1, 0, kNow);
    d = DecidePathB(Strike(4), true, sc.view, PathBInput{11}, t, seq, mercy, kNow, &ledger);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);
    CHECK(d->take == 1);
    CHECK(d->replay);
    CHECK(d->from != CountFrom::native);
    CHECK(ledger.Waiting(1) == 0);
    // A repeated seq is still dropped and keeps the credit.
    ledger.Note(1, 5, kNow);
    CHECK_FALSE(DecidePathB(Strike(4), true, sc.view, PathBInput{11}, t, seq, mercy, kNow, &ledger));
    CHECK(ledger.Waiting(1) == 1);
    // Another attacker's strike does not take P1's credit.
    proto::PvpStrike p3 = Strike(1);
    p3.player_number = 3;
    sc.view.local.life = 48;
    d = DecidePathB(p3, true, sc.view, PathBInput{11}, t, seq, mercy, kNow, &ledger);
    REQUIRE(d);
    CHECK(d->replay);  // no credit of P3: path B as today
    CHECK(d->take == 1);
    CHECK(ledger.Waiting(1) == 1);
    // ... and that take closes P3's sword for a second (a late native hit of the same swing is refused).
    CHECK(ledger.PaidNow(3, kNow));
    CHECK(ledger.PaidNow(3, kNow + kNetPaidUs - 1));
    CHECK_FALSE(ledger.PaidNow(3, kNow + kNetPaidUs));
}

TEST_CASE("pvp native gap 4: each copy sword's layer is asked once per change, again every 250 ms") {
    BladeGate gate;
    std::vector<Blade> live{Blade{1, 0xa, 0xa8, kLayerEnemyAttack}, Blade{3, 0xc, 0xc8, kLayerPlayerAttack}};
    auto b = gate.Next(live, 1000);
    REQUIRE(b);
    CHECK(b->sword == 0xa);
    gate.Called(*b, 1000);
    b = gate.Next(live, 1001);
    REQUIRE(b);
    CHECK(b->sword == 0xc);
    gate.Called(*b, 1001);
    CHECK_FALSE(gate.Next(live, 1100));  // both asked, nothing changed, not 250 ms yet
    CHECK(gate.LastAsked(0xa, 0xa8) == kLayerEnemyAttack);
    // P1's gate closes: asked at once.
    live[0].layer = kLayerPlayerAttack;
    b = gate.Next(live, 1101);
    REQUIRE(b);
    CHECK(b->sword == 0xa);
    CHECK(b->layer == kLayerPlayerAttack);
    gate.Called(*b, 1101);
    // 250 ms after its last ask: the one asked longest ago again (the game's equip may have set 7).
    b = gate.Next(live, 1001 + kBladeAgainMs);
    REQUIRE(b);
    CHECK(b->sword == 0xc);
    gate.Called(*b, 1001 + kBladeAgainMs);
    // A sword that went (a re-made copy, PvP off) is forgotten; a new controller set on a sword is a new one.
    live.erase(live.begin());
    live[0].set = 0xd8;
    b = gate.Next(live, 1300);
    REQUIRE(b);
    CHECK(b->set == 0xd8);
    CHECK_FALSE(gate.LastAsked(0xa, 0xa8));
    CHECK_FALSE(gate.LastAsked(0xc, 0xc8));
    // No controller set or no sword: never called.
    std::vector<Blade> none{Blade{1, 0, 0xa8, kLayerEnemyAttack}, Blade{1, 0xa, 0, kLayerEnemyAttack}};
    BladeGate fresh;
    CHECK_FALSE(fresh.Next(none, 0));
}

TEST_CASE("pvp native gap 4 (review-b213-1 #2): a strike first, then the same swing's touch before layer 7 lands") {
    // The usual order: P1's strike arrives, path B takes it, P1's gate closes (Paid). Our ask for 7 is made but not
    // landed, so P1's sword still touches our Link; the record's attacker word is a hit-sensor object (row 230), so
    // only the place matches. Old: untouched, the game took it a second time. Now: refused while P1 is hot.
    const std::uint32_t closed = 0;
    const NativeMatch by_place{1, false};
    BladeGate gate;
    std::vector<Blade> live{Blade{1, 0xa, 0xa8, kLayerEnemyAttack}};
    gate.Called(live[0], 1000);                // P1's sword on 8
    CHECK(gate.Hot(live, 1500) == (1u << 1));  // still on 8: hot
    live[0].layer = kLayerPlayerAttack;        // the gate closed (Paid)
    gate.Called(live[0], 2000);                // our ask for 7 returned
    CHECK(gate.Hot(live, 2000 + kLayerLandMs - 1) == (1u << 1));  // not landed yet
    auto c = NativeStep(by_place, 12, closed, gate.Hot(live, 2010));
    CHECK(c.take == 0);
    CHECK(c.refused);
    CHECK(gate.Hot(live, 2000 + kLayerLandMs) == 0);  // landed: P1's sword cannot touch us any more
    // ... and from then on a place match beside P1's copy is an enemy's hit: untouched.
    c = NativeStep(by_place, 12, closed, gate.Hot(live, 2000 + kLayerLandMs));
    CHECK(c.take == 12);
    CHECK_FALSE(c.refused);
    // A sword never asked has the game's own 7: not hot. Another player's hot bit does not refuse P1.
    std::vector<Blade> fresh{Blade{3, 0xc, 0xc8, kLayerEnemyAttack}};
    CHECK(gate.Hot(fresh, 5000) == 0);
    c = NativeStep(by_place, 12, closed, 1u << 3);
    CHECK(c.take == 12);
    // A heal or raise in the same step (a negative sum, HealInStep's) is never touched, even by a closed hot sword.
    c = NativeStep(by_place, -8, closed, 1u << 1);
    CHECK(c.take == -8);
    CHECK_FALSE(c.refused);
    CHECK_FALSE(c.credit);
    c = NativeStep(NativeMatch{1, true}, -8, 1u << 1, 0);
    CHECK(c.take == -8);
    CHECK_FALSE(c.credit);
    // The open gate still credits (hot or not).
    c = NativeStep(by_place, 12, 1u << 1, 1u << 1);
    CHECK(c.credit);
    CHECK(c.take == 12);
}

TEST_CASE("pvp native gap 4 (review-b213-1 #1): a sword credit settles only a sword strike") {
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    NativeLedger ledger;
    const Tables t = KokiriTables();
    ledger.Note(1, 6, kNow - 100'000);  // P1's sword touched us, no strike yet
    proto::PvpStrike arrow = Strike(1);
    arrow.source = proto::PvpSource::shot;
    auto d = DecidePathB(arrow, true, sc.view, PathBInput{11}, t, seq, mercy, kNow, &ledger);
    REQUIRE(d);
    CHECK(d->from != CountFrom::native);  // old: the arrow ate the sword's credit and took nothing
    CHECK(ledger.Waiting(1) == 1);        // the sword's credit still waits for the sword's strike
    CHECK_FALSE(ledger.PaidNow(1, kNow));  // a shot does not close the sword
    d = DecidePathB(Strike(2), true, sc.view, PathBInput{11}, t, seq, mercy, kNow, &ledger);
    REQUIRE(d);
    CHECK(d->from == CountFrom::native);
    CHECK(d->result.amount == 6);
    CHECK(ledger.Waiting(1) == 0);
}

TEST_CASE("pvp native row 388: a strike is the attacker's word: no mercy, no rewind, only a Link that cannot be hit") {
    const Tables t = KokiriTables();
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    // Ten strikes 50 ms apart (a fast combo the attacker's screen showed landing): every one takes.
    std::int32_t life = 48;
    for (std::uint32_t i = 1; i <= 10; ++i) {
        sc.view.local.life = life;
        const auto d = DecidePathB(Strike(i), true, sc.view, PathBInput{11}, t, seq, mercy, kNow + i * 50'000);
        REQUIRE(d);
        CHECK(d->result.outcome == proto::PvpOutcome::taken);
        CHECK(d->take == 1);
        life = d->result.life;
    }
    CHECK(life == 38);
    // Out of reach by the rewind (no ring place for us): the rewind says so, the strike is still taken.
    Scene far;
    far.view.own = nullptr;
    far.view.attacker_ring = nullptr;
    CHECK(Refusal(Strike(1), far.view, kNow) == proto::PvpOutcome::kept_off);
    CHECK_FALSE(TrustedRefusal(Strike(1), far.view));
    // The attacker away (in a menu, another scene) after its swing: still taken.
    Scene away;
    away.view.attacker.status = proto::status::in_menu;
    away.view.attacker.scene = "spot01";
    CHECK_FALSE(TrustedRefusal(Strike(1), away.view));
    // Only a Link that cannot take any hit keeps it off.
    for (int i = 0; i < 7; ++i) {
        Scene k;
        if (i == 0) k.view.downed = true;
        if (i == 1) k.view.local.life = 0;
        if (i == 2) k.view.local.life.reset();
        if (i == 3) k.view.local.event = true;
        if (i == 4) k.view.local.status = proto::status::loading;
        if (i == 5) k.view.local.scene.reset();
        if (i == 6) k.view.attacker.known = false;
        CHECK(TrustedRefusal(Strike(1), k.view) == proto::PvpOutcome::kept_off);
    }
    auto broken = Strike(1);
    broken.at = {NAN, 0, 0};
    CHECK(TrustedRefusal(broken, sc.view) == proto::PvpOutcome::out_of_reach);
}

TEST_CASE("pvp native row 388: the same swing's 242 and strike take once, and only within kLegacyPairUs") {
    LegacyLedger l;
    const auto sword = static_cast<std::uint8_t>(proto::DamageCause::sword);
    l.Took(2, sword, 2, kNow);
    CHECK(l.SettleTaken(3, LegacyKey::melee, kNow) == std::nullopt);   // another attacker
    CHECK(l.SettleTaken(2, LegacyKey::arrow, kNow) == std::nullopt);   // another kind
    CHECK(l.SettleTaken(2, LegacyKey::melee, kNow + 100'000) == 2);
    CHECK(l.SettleTaken(2, LegacyKey::melee, kNow + 100'000) == std::nullopt);  // taken off: once
    l.Took(2, sword, 2, kNow);
    CHECK(l.SettleTaken(2, LegacyKey::melee, kNow + kLegacyPairUs + 1) == std::nullopt);  // too old: a new swing
    l.Took(2, sword, 2, kNow);
    l.Forget(2);
    CHECK(l.SettleTaken(2, LegacyKey::melee, kNow) == std::nullopt);
    l.Took(2, sword, 0, kNow);  // nothing taken: nothing to settle
    CHECK(l.SettleTaken(2, LegacyKey::melee, kNow) == std::nullopt);

    // Path B: the strike settles the 242's take (answers taken, takes nothing again, no replay).
    const Tables t = KokiriTables();
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    const auto d = DecidePathB(Strike(1), true, sc.view, PathBInput{11}, t, seq, mercy, kNow, nullptr, 2);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);
    CHECK(d->result.amount == 2);
    CHECK(d->take == 0);
    CHECK_FALSE(d->replay);
}

TEST_CASE("pvp native row 388: a copy hit whose handle names nothing of ours is ours by the record's place") {
    const Vec3 us{-87.66f, 96.65f, 49.16f};  // owner rc4: P2's Link and its record's attacker place
    CHECK(OursByPlace(us, us, false));
    CHECK(OursByPlace({-87.66f, 96.65f, 49.56f}, us, false));        // 0.4 m: a frame's run
    CHECK_FALSE(OursByPlace({-87.66f, 96.65f, 49.76f}, us, false));  // 0.6 m: someone else
    CHECK_FALSE(OursByPlace(us, us, true));                          // another player's copy or its piece
    CHECK_FALSE(OursByPlace(us, std::nullopt, false));               // our place not read
    CHECK_FALSE(OursByPlace({NAN, 0, 0}, us, false));
}

namespace {
// Owner rc0130 f2ec4a382 (offline/owner-rc0130-f2ec-snap-0410 game-out-A "U2 record" lines), whole records.
// Line 13788: the spin our game counted 1 for (strike 6, attack id 0x27f).
constexpr CopyRecord kSpinRecord{
    0x4cbd7288, 0x00000010, 0x000000b9, 0x00000001, 0x80060010, 0x40000111, 0x00000014, 0x00000000,
    0x00220000, 0x00000000, 0x0000000a, 0x00000000, 0x00000200, 0x00000000, 0x00000000, 0xc287328f,
    0x42c5c2d6, 0x41f04219, 0x3f3f0537, 0xbe90738b, 0x3f1a5f3e, 0xc03af060, 0xc13f601c, 0x406c2c40,
    0xc2878db4, 0x42c48359, 0x41f28235, 0x3fbc4488, 0xbe127a28, 0x3eec3d70, 0x000343ff, 0x00200000,
    0x00000004, 0x0000027f, 0x00000002, 0x03000080, 0x03020302, 0x00030000};
// Line 13799: the slot the next step took (the same places; no attacker, no kind, the knock-back byte kept).
constexpr CopyRecord kEmptiedSlot{
    0x4cbd7288, 0x00000010, 0xffffffff, 0x00000001, 0x00000000, 0x00000000, 0x00000014, 0x00000000,
    0x00220000, 0x00000000, 0x0000000a, 0x00000000, 0x00000200, 0x00000000, 0x00000000, 0xc287328f,
    0x42c5c2d6, 0x41f04219, 0x3f3f0537, 0xbe90738b, 0x3f1a5f3e, 0xc03af060, 0xc13f601c, 0x406c2c40,
    0xc2878db4, 0x42c48359, 0x41f28235, 0x3fbc4488, 0xbe127a28, 0x3eec3d70, 0x00000100, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x03020000, 0x00030000};
}  // namespace

TEST_CASE("pvp native (pvp-knockdown-2): the slot a Life step takes the frame after a hit is never a hit") {
    CHECK(RecordHasAttack(kSpinRecord));
    CHECK_FALSE(RecordHasAttack(kEmptiedSlot));
    CHECK(kSpinRecord[kCopyRecAttackId] == 0x27fu);
    // An attack whose handle is already gone (row 388: credited by place) is still an attack: its kind words.
    CopyRecord unnamed = kSpinRecord;
    unnamed[kCopyRecHandleId] = kNoHandleIdWord;
    CHECK(RecordHasAttack(unnamed));
}

TEST_CASE("pvp native (pvp-knockdown-2): a copy's Life step notes each record it takes once, and never our replay") {
    CopySteps steps;
    CHECK_FALSE(steps.Moved(0x1000, 5, false));  // the first step seen of a Life: no hit
    CHECK_FALSE(steps.Moved(0x1000, 5, false));  // nothing taken
    CHECK(steps.Moved(0x1000, 7, false));        // frame N: the attack's record
    CHECK(steps.Moved(0x1000, 8, false));        // frame N+1: the emptied slot (the caller drops it: no attack)
    CHECK_FALSE(steps.Moved(0x1000, 8, false));
    CHECK_FALSE(steps.Moved(0x1000, 9, true));   // our own replay of a third game's strike
    CHECK(steps.Moved(0x1000, 8, false));        // (its emptied slot again: the caller drops it)
    CHECK_FALSE(steps.Moved(0x2000, 7, false));  // each Life its own
    CHECK(steps.Moved(0x2000, 11, false));

    // The walk takes every hit noted since its last turn, in order (two frames' worth and more).
    CopyStepHit a;
    a.life = 0x1000;
    a.record = kSpinRecord;
    a.sum = 1;
    CopyStepHit b = a;
    b.sum = 0;
    steps.Note(a);
    steps.Note(b);
    const auto taken = steps.Take();
    REQUIRE(taken.size() == 2);
    CHECK(taken[0].sum == 1);
    CHECK(taken[1].sum == 0);
    CHECK(steps.Take().empty());
    // A walk that does not run: bounded, the newest kept.
    for (std::size_t i = 0; i < CopySteps::kMaxWaiting + 3; ++i) {
        a.sum = static_cast<std::int32_t>(i);
        steps.Note(a);
    }
    const auto kept = steps.Take();
    REQUIRE(kept.size() == CopySteps::kMaxWaiting);
    CHECK(kept.back().sum == static_cast<std::int32_t>(CopySteps::kMaxWaiting + 2));
    steps.Note(a);
    steps.Reset();
    CHECK(steps.Take().empty());
    CHECK_FALSE(steps.Moved(0x1000, 99, false));  // after a reset: first sight again
}

TEST_CASE("pvp native (pvp-knockdown-2): one strike per swing by the game's own attack id") {
    // Owner rc0130 game-out-A: the attack id (+0x2c4) grows by 2 a swing (strikes 22-24: 0x2b3 CutS1, 0x2b5 CutS2,
    // 0x2b9 CutS4), and two slashes 333 ms apart that the game counted 1 each have two ids (strikes 27/28: 0x2c9,
    // 0x2cb).
    SwingOnce once;
    CopyHit hit;
    hit.victim = 2;
    hit.from.our_link = true;
    hit.amount = 1;
    hit.attack = 0x2c9;
    CHECK_FALSE(once.Again(hit));  // strike 27
    hit.attack = 0x2cb;
    CHECK_FALSE(once.Again(hit));  // strike 28: another swing, counted: a strike
    // The same attack touching the copy again (a spin sweeping through: strikes 6/7, 213 ms apart), counted 0.
    CopyHit spin = hit;
    spin.attack = 0x27f;
    CHECK_FALSE(once.Again(spin));
    CopyHit touch = spin;
    touch.amount = 0;
    CHECK(once.Again(touch));      // not a second strike
    CHECK(once.Again(touch));      // nor a third
    // The same attack counted again by the game itself: the game's own hit, a strike.
    CHECK_FALSE(once.Again(spin));
    // Row 388: a NEW swing our game counted 0 for (the copy in its invincible frames) is a strike.
    CopyHit refused = touch;
    refused.attack = 0x281;
    CHECK_FALSE(once.Again(refused));
    CHECK(once.Again(refused));    // and its second touch is not
    // Each victim its own swing.
    CopyHit other = refused;
    other.victim = 3;
    CHECK_FALSE(once.Again(other));
    // A shot, a blast or a cast is never a swing's second touch; nor a record with no id.
    CopyHit shot = refused;
    shot.own_shot = true;
    CHECK_FALSE(once.Again(shot));
    CopyHit no_id = refused;
    no_id.attack = 0;
    CHECK_FALSE(once.Again(no_id));
    // Forget: a victim that left starts again.
    CHECK(once.Again(refused));
    once.Forget(2);
    CHECK_FALSE(once.Again(refused));
}

TEST_CASE("pvp native (pvp-knockdown): a strike's kind carries the record's strength word to the victim and every screen") {
    // Owner rc0130 f2ec4a382 ("before some attacks would ragdoll the opponent but now it doesn't happen"): the
    // attack's intensity and knock-back sit at the record's +0x2d0, past the kind words, so no replay had them.
    proto::PvpKind record{0x00060014, 0x40040000, 0x14, 0, 0x00220000, 0, 0xa, 0, 0x200, 0, 0};  // CutS3's words
    const proto::PvpKind kind = StrikeKind(record, 0x03010302);
    CHECK(KindStrength(kind) == 0x03010302u);
    CHECK(RecordKind(kind) == record);            // the record's own words, its last one 0 as the game has it
    CHECK(KindKey(kind) == KindKey(record));      // the counts' key (KnownCounts, the tables) is the same
    CHECK(KindStrength(record) == 0u);            // a kind from an older game: none (a plain slash, as before)

    // The strike sends it, and the victim's result hands the same kind to every other screen.
    CopyHit hit;
    hit.victim = 2;
    hit.from.our_link = true;
    hit.kind = kind;
    hit.amount = 1;
    const auto s = MakeStrike(hit, 1, 1, 5'000'000, Vec3{0, 0, 0});
    REQUIRE(s);
    CHECK(s->kind == kind);
}

// design-form-attack A3m step 2: our enemy form's hit on a copy is no strike (coop_objects.cpp shows it only; the
// victim's game shows the form as its Foe copy, whose swing is the enemy's own hit): a record of nothing of ours
// (no Link, made object or cast) makes no strike source.
TEST_CASE("pvp native: form attack A3m: no form strike: a record that is not our Link's is no sword strike") {
    CHECK_FALSE(StrikeSource(RecordFrom{false, std::nullopt, false, false, false}, 1));
    CHECK(StrikeSource(RecordFrom{true, std::nullopt, false, false, false}, 1) == proto::PvpSource::sword);
}

// A3m: the formed attacker's kind reach is gone with the form strike: a sword strike reaches as its weapon's Range.
TEST_CASE("pvp native: form attack A3m: a sword strike's reach is the weapon's") {
    Scene sc;
    sc.attacker.Clear();
    for (std::uint64_t t = kNow - 900'000; t <= kNow; t += 50'000) sc.attacker.Push(t, Vec3{3, 0, 0});
    auto s = Strike();
    s.source = proto::PvpSource::sword;
    s.from = {3, 0, 0};  // 2.9 m from the hit place: past a sword's reach
    CHECK(Refusal(s, sc.view, kNow) == proto::PvpOutcome::out_of_reach);
    CHECK(StrikeReach(sc.view, s.source) == doctest::Approx(SwordReach(std::nullopt)));
    sc.view.weapon_range = 4.0f;
    CHECK(StrikeReach(sc.view, s.source) == doctest::Approx(4.0f + kJitterM));
    CHECK_FALSE(Refusal(s, sc.view, kNow));
    CHECK(StrikeReach(sc.view, proto::PvpSource::other) == doctest::Approx(SwordReach(std::nullopt)));
}

// design-form-damage D1 step 2: a strike on a victim whose own enemy form is on goes to the FORM's Life (HurtOurForm)
// with path B's amount; never the game's hit on our Link (HurtOurLinkNative), whose sensors carry the no-hit bit under
// a form, and never Link's hearts. Form off: as before.
TEST_CASE("pvp native: form damage D1: our form on -> the strike goes to the form's life, never Link's") {
    const Tables t = KokiriTables();
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    auto d = DecidePathB(Strike(1), true, sc.view, PathBInput{12}, t, seq, mercy, kNow);
    REQUIRE(d);
    REQUIRE(d->take == 2);  // the Master Sword's slash from our tables
    CHECK(ApplyPathB(*d, true) == PathBApply::form_life);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);  // PVP_RESULT: taken with that amount
    CHECK(d->result.amount == 2);
    CHECK(ApplyPathB(*d, false) == PathBApply::link_native);  // form off: the game's own hit, as today
    // Guarded (take 0): the form takes nothing and nothing is replayed on our hidden Link.
    d = DecidePathB(Strike(2), true, sc.view, PathBInput{11, true, false}, t, seq, mercy, kNow);
    REQUIRE(d);
    REQUIRE(d->replay);
    CHECK(ApplyPathB(*d, true) == PathBApply::none);
    CHECK(ApplyPathB(*d, false) == PathBApply::link_native);
    // A strike that settles (no replay): nothing either way.
    PathBDecision settled;
    CHECK(ApplyPathB(settled, true) == PathBApply::none);
    CHECK(ApplyPathB(settled, false) == PathBApply::none);
}

TEST_CASE("pvp native: form damage D1: a strike on our form is judged against the form's life, held to its max") {
    // The life a strike is judged against: the form's while our form is on and read; else our Link's.
    CHECK(StrikeLife(48, true, 2) == std::optional<std::int32_t>(2));
    CHECK(StrikeLife(48, false, 2) == std::optional<std::int32_t>(48));
    CHECK(StrikeLife(48, true, std::nullopt) == std::optional<std::int32_t>(48));  // the form's life not read yet
    CHECK_FALSE(StrikeLife(std::nullopt, false, 2));
    // The amount given to the form: the strike's own, held to 0..MaxLife.
    CHECK(FormTake(2, 18) == 2);
    CHECK(FormTake(40, 18) == 18);
    CHECK(FormTake(-3, 18) == 0);
    CHECK(FormTake(4, 0) == 0);  // max not known: nothing
    // A Stalchild form (life 2 of 2): the Master Sword's 2 takes all of it; the result's life is the form's (0).
    const Tables t = KokiriTables();
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    sc.view.local.life = StrikeLife(48, true, 2);
    auto d = DecidePathB(Strike(1), true, sc.view, PathBInput{12}, t, seq, mercy, kNow);
    REQUIRE(d);
    CHECK(d->take == 2);
    CHECK(d->result.life == 0);
    CHECK(ApplyPathB(*d, true) == PathBApply::form_life);
    // A Stalfos form (18): 2 off, 16 left; Link's 48 is no part of it.
    sc.view.local.life = StrikeLife(48, true, 18);
    d = DecidePathB(Strike(2), true, sc.view, PathBInput{12}, t, seq, mercy, kNow);
    REQUIRE(d);
    CHECK(d->take == 2);
    CHECK(d->result.life == 16);
    // A dead form (life 0, its death playing): no more is taken.
    sc.view.local.life = StrikeLife(48, true, 0);
    d = DecidePathB(Strike(3), true, sc.view, PathBInput{12}, t, seq, mercy, kNow);
    if (d) CHECK(d->take == 0);
}

// design-pvp-nut-stun phase 1. The owner's owner-0140b play (P2 threw, P1 was hit): P 26357 is the nut flash's record
// ("+0x228 0: .. 00000009 40000001 .."); P 11505, 11643, 11930, 12426, 25628 are that play's other records of ours
// (sword, bow, boomerang, slingshot, spin), with the game's count.
TEST_CASE("pvp nut stun P1: only the nut flash's record (its two words, counted 0) is a nut's flash") {
    CHECK(IsNutFlash(0x00000009, 0x40000001, 0));        // P 26357 (and the 5 other nut hits)
    CHECK_FALSE(IsNutFlash(0x00000009, 0x40000001, 1));  // counted: not the nut's (its BaseAttackPower is 0)
    struct Logged {
        std::uint32_t k0, k1;
        std::int32_t amount;
    };
    for (const Logged l : {Logged{0x00000000, 0x00000000, 1}, Logged{0x00000001, 0x00000100, 1},
                           Logged{0x00840001, 0x40000000, 2}, Logged{0x80060010, 0x40000111, 2},
                           Logged{0x00060000, 0x40000100, 2}, Logged{0x00060001, 0x40040000, 1},
                           Logged{0x00000001, 0x40000101, 6}}) {
        CHECK_FALSE(IsNutFlash(l.k0, l.k1, l.amount));
        CHECK_FALSE(IsNutFlash(l.k0, l.k1, 0));  // also at 0 (a slash in the copy's invincible frames)
    }
}

TEST_CASE("pvp nut stun P1: our nut's flash is a shot naming our nut, amount 0, and no nut known is no strike at all") {
    const proto::ObjectId nut{proto::ObjectKind::made, 1, 41};
    const proto::ObjectId theirs{proto::ObjectKind::made, 3, 41};
    CHECK(StrikeSource(RecordFrom{true, nut, false, false, true}, 1) == proto::PvpSource::shot);
    // Never the sword strike it was (fact 9: a quarter heart): without our nut, nothing is sent.
    CHECK_FALSE(StrikeSource(RecordFrom{true, std::nullopt, false, false, true}, 1));
    CHECK_FALSE(StrikeSource(RecordFrom{true, theirs, false, false, true}, 1));
    CHECK_FALSE(StrikeSource(RecordFrom{true, nut, false, false, true}, 0));
    CHECK_FALSE(StrikeSource(RecordFrom{false, nut, false, false, true}, 1));  // not our Link's record
    CopyHit hit;
    hit.victim = 2;
    hit.from.our_link = true;
    hit.from.stun = true;
    hit.from.made = nut;
    hit.kind[0] = kNutFlashKind0;
    hit.kind[1] = kNutFlashKind1;
    hit.amount = 0;
    hit.at = {0, 1.0f, 0};
    hit.attacker_at = {3.5f, 0, 0};  // inside the flash's 4 m sphere, past a shot's 1.5 m rewind reach
    const auto s = MakeStrike(hit, 1, 13, 5'000'000, Vec3{0, 0, 0});
    REQUIRE(s);
    CHECK(s->source == proto::PvpSource::shot);
    CHECK(s->object == nut);
    CHECK(s->amount == 0);
    CHECK(s->kind[0] == kNutFlashKind0);
    CHECK(s->kind[1] == kNutFlashKind1);
    // The codec's rule (strike_object_ok): a shot names our own made object, so the strike goes on the wire.
    std::vector<std::uint8_t> bytes;
    CHECK(proto::encode(proto::Message{*s}, bytes) == proto::Error::none);
    // A shot with no object is what the codec refuses (the DESIGN QUESTION of 2026-12-04 01:53).
    auto bare = *s;
    bare.object = proto::ObjectId{};
    CHECK(proto::encode(proto::Message{bare}, bytes) != proto::Error::none);
    // Every other record of ours is unchanged: our Link's slash stays a sword strike with the game's count.
    CopyHit slash = hit;
    slash.from.stun = false;
    slash.from.made.reset();
    slash.kind[0] = 0x00060001;
    slash.kind[1] = 0x40040000;
    slash.amount = 1;
    const auto sw = MakeStrike(slash, 1, 14, 5'000'000, Vec3{0, 0, 0});
    REQUIRE(sw);
    CHECK(sw->source == proto::PvpSource::sword);
    CHECK(sw->amount == 1);
    CHECK(sw->object == proto::ObjectId{});
}

namespace {
proto::PvpStrike NutStrike(std::uint32_t seq) {
    auto s = Strike(seq);
    s.source = proto::PvpSource::shot;
    s.object = proto::ObjectId{proto::ObjectKind::made, 1, 41};
    s.kind = {};
    s.kind[0] = kNutFlashKind0;
    s.kind[1] = kNutFlashKind1;
    s.amount = 0;
    s.from = {3.5f, 0, 0};  // 3.5 m away: inside the nut's 4 m sphere
    return s;
}
}  // namespace

TEST_CASE("pvp nut stun P1: the victim takes a nut's strike as a stun: no life, no replay of the record, PVP_RESULT 0") {
    const Tables t = KokiriTables();
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    const auto s = NutStrike(1);
    CHECK(IsStunStrike(s, 0));
    CHECK_FALSE(IsStunStrike(s, 1));
    auto d = DecidePathB(s, true, sc.view, PathBInput{11}, t, seq, mercy, kNow);
    REQUIRE(d);
    CHECK(d->stun);
    CHECK(d->take == 0);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);  // review n1: 3.5 m away, taken on the attacker's word
    CHECK(d->result.amount == 0);
    CHECK(d->result.life == 48);
    CHECK(ApplyPathB(*d, false) == PathBApply::stun);  // never link_native (the record's no-life hit)
    CHECK(ApplyPathB(*d, true) == PathBApply::stun);   // our form on: phase 2 decides
    CHECK_FALSE(mercy.Refuses(kNow + 1));               // the sword mercy is untouched
    // One runs or just ended (the stun mercy, CoopPvpStunGame::Refuses): invincible, nothing applied.
    d = DecidePathB(NutStrike(2), true, sc.view, PathBInput{11}, t, seq, mercy, kNow, nullptr, std::nullopt, nullptr,
                    StunGate{true, false, 0});
    REQUIRE(d);
    CHECK_FALSE(d->stun);
    CHECK(d->result.outcome == proto::PvpOutcome::invincible);
    CHECK(ApplyPathB(*d, false) == PathBApply::none);
    // Gate S1: our Link carried by another player: kept off, no stun (the carry holds him already).
    d = DecidePathB(NutStrike(9), true, sc.view, PathBInput{11}, t, seq, mercy, kNow, nullptr, std::nullopt, nullptr,
                    StunGate{false, true, 0});
    REQUIRE(d);
    CHECK_FALSE(d->stun);
    CHECK(d->result.outcome == proto::PvpOutcome::kept_off);
    CHECK(ApplyPathB(*d, false) == PathBApply::none);
    // A carried player's slash is unchanged (S1 is the stun's rule only).
    d = DecidePathB(Strike(10), true, sc.view, PathBInput{11}, t, seq, mercy, kNow, nullptr, std::nullopt, nullptr,
                    StunGate{false, true, 0});
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);
    // Guarded stays guarded (no stun), as for any strike.
    d = DecidePathB(NutStrike(13), true, sc.view, PathBInput{11, true, false}, t, seq, mercy, kNow);
    REQUIRE(d);
    CHECK_FALSE(d->stun);
    CHECK(d->result.outcome == proto::PvpOutcome::guarded);
    // Kept off (downed) and PvP off: no stun.
    Scene down;
    down.view.downed = true;
    d = DecidePathB(NutStrike(14), true, down.view, PathBInput{11}, t, seq, mercy, kNow);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::kept_off);
    CHECK_FALSE(d->stun);
    CHECK_FALSE(DecidePathB(NutStrike(15), false, sc.view, PathBInput{11}, t, seq, mercy, kNow));
    // An older thrower's nut (source sword, counted 0) still takes the weapon's count as before: no stun.
    auto old = NutStrike(16);
    old.source = proto::PvpSource::sword;
    old.object = {};
    d = DecidePathB(old, true, sc.view, PathBInput{11}, t, seq, mercy, kNow);
    REQUIRE(d);
    CHECK_FALSE(d->stun);
    CHECK(d->take > 0);
    // A sword strike counted 0 still takes the weapon's count (sweep-fix-b1), unchanged.
    auto zero = Strike(17);
    zero.kind[1] = 9;
    zero.amount = 0;
    d = DecidePathB(zero, true, sc.view, PathBInput{11}, t, seq, mercy, kNow + 5'000'000);
    REQUIRE(d);
    CHECK_FALSE(d->stun);
    CHECK(d->take > 0);
    // Another shot counted 0 that is not the nut's flash (another kind) is not a stun: taken 0 as before.
    auto other = NutStrike(18);
    other.kind[0] = 0x00000001;
    other.kind[1] = 0x00000100;
    d = DecidePathB(other, true, sc.view, PathBInput{11}, t, seq, mercy, kNow + 6'000'000);
    REQUIRE(d);
    CHECK_FALSE(d->stun);
    CHECK(d->take == 0);
    CHECK(ApplyPathB(*d, false) == PathBApply::link_native);
}

TEST_CASE("pvp nut stun phase 3: a result about another player starts or ends the stun look on our copy of them") {
    proto::PvpResult r;
    r.player_number = 2;  // the victim
    r.attacker = 1;
    r.outcome = proto::PvpOutcome::taken;
    r.amount = 0;
    r.kind[0] = kNutFlashKind0;
    r.kind[1] = kNutFlashKind1;
    CHECK(CopyStunOf(r, 1) == CopyStunLook::start);  // the thrower's game
    CHECK(CopyStunOf(r, 3) == CopyStunLook::start);  // a third game
    CHECK(CopyStunOf(r, 2) == CopyStunLook::none);   // the victim: its own round
    CHECK(CopyStunOf(r, 0) == CopyStunLook::none);
    proto::PvpResult refused = r;
    refused.outcome = proto::PvpOutcome::invincible;  // the stun mercy (or one runs)
    CHECK(CopyStunOf(refused, 3) == CopyStunLook::none);
    proto::PvpResult guarded = r;
    guarded.outcome = proto::PvpOutcome::guarded;
    CHECK(CopyStunOf(guarded, 3) == CopyStunLook::none);
    proto::PvpResult other0 = r;  // another kind taking 0 (a seed in invincible frames): no look
    other0.kind[0] = 0x00840001;  // a sword record (P 11930)
    other0.kind[1] = 0x40000000;
    CHECK(CopyStunOf(other0, 3) == CopyStunLook::none);
    proto::PvpResult hit = other0;  // a damaging hit landed: their game ends the stun on its flinch
    hit.amount = 1;
    CHECK(CopyStunOf(hit, 3) == CopyStunLook::end);
    CHECK(CopyStunOf(hit, 1) == CopyStunLook::end);
    hit.outcome = proto::PvpOutcome::guard_broken;
    CHECK(CopyStunOf(hit, 3) == CopyStunLook::end);
    hit.outcome = proto::PvpOutcome::guarded;
    CHECK(CopyStunOf(hit, 3) == CopyStunLook::none);
}

// --- design-pvp-nut-stun phase 4: the boomerang and the hookshot ---

TEST_CASE("pvp nut stun phase 4: the stun table by kind words, and the thrower's hook rule (A)/(B)") {
    CHECK(StunKindOf(0x00000009, 0x40000001) == StunKind::nut);
    CHECK(StunKindOf(0x00000001, 0x00000100) == StunKind::boomerang);  // P 11643
    // every other logged record (review-0140-f section 3): none
    CHECK(StunKindOf(0, 0) == StunKind::none);
    CHECK(StunKindOf(0x00840001, 0x40000000) == StunKind::none);
    CHECK(StunKindOf(0x80060010, 0x40000111) == StunKind::none);
    CHECK(StunKindOf(0x00060000, 0x40000100) == StunKind::none);
    CHECK(StunKindOf(0x00000001, 0x40000101) == StunKind::none);
    CHECK(StunKindOf(0x00060001, 0x40040000) == StunKind::none);
    // (A) the attacker is our hook
    HookHit a;
    a.attacker_our_hook = true;
    a.hook_made = true;
    CHECK(HookRuleOf(a) == HookRule::stun);
    a.counted = 1;
    CHECK(HookRuleOf(a) == HookRule::today);
    a.counted = 0;
    a.hook_made = false;
    CHECK(HookRuleOf(a) == HookRule::today);
    // (B) our Link counted 0, not the nut's words, our hook out (noted within kHookOutUs)
    HookHit b;
    b.our_link = true;
    b.hook_out = true;
    b.hook_made = true;
    CHECK(HookRuleOf(b) == HookRule::stun);
    HookHit b1 = b;
    b1.counted = 1;  // a count above 0: as today
    CHECK(HookRuleOf(b1) == HookRule::today);
    HookHit bn = b;
    bn.nut_kind = true;  // the nut's row, not the hook's
    CHECK(HookRuleOf(bn) == HookRule::today);
    HookHit bnm = b;
    bnm.hook_made = false;
    CHECK(HookRuleOf(bnm) == HookRule::today);
    HookHit none = b;
    none.hook_out = false;  // no hook out (noted 300 ms ago: NewestOf's kHookOutUs window says no)
    CHECK(HookRuleOf(none) == HookRule::not_hook);
    CHECK(HookRuleOf(HookHit{}) == HookRule::not_hook);
    CHECK(kHookOutUs == 100'000);
    // (B) is then sent as the nut's is: a shot naming the hook
    RecordFrom from;
    from.our_link = true;
    from.stun = true;
    from.made = proto::ObjectId{proto::ObjectKind::made, 1, 77};
    CHECK(StrikeSource(from, 1) == proto::PvpSource::shot);
}

TEST_CASE("pvp nut stun phase 4: the victim stuns on a hook's shot / 0 only when its object is the thrower's hook") {
    const Tables t = KokiriTables();
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    auto hook = NutStrike(1);
    hook.kind[0] = 0x00000005;  // (no hook words are known: any)
    hook.kind[1] = 0x40000002;
    const auto hook_cause = static_cast<std::uint8_t>(proto::DamageCause::hookshot);
    CHECK(IsStunStrike(hook, 0, hook_cause));
    CHECK_FALSE(IsStunStrike(hook, 0));  // object not known: a no-life hit, as before
    CHECK_FALSE(IsStunStrike(hook, 0, static_cast<std::uint8_t>(proto::DamageCause::arrow)));
    CHECK_FALSE(IsStunStrike(hook, 1, hook_cause));
    auto d = DecidePathB(hook, true, sc.view, PathBInput{11}, t, seq, mercy, kNow, nullptr, std::nullopt, nullptr,
                         StunGate{false, false, hook_cause});
    REQUIRE(d);
    CHECK(d->stun);
    CHECK(d->take == 0);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);
    CHECK(ApplyPathB(*d, false) == PathBApply::stun);
    d = DecidePathB(NutStrike(2), true, sc.view, PathBInput{11}, t, seq, mercy, kNow, nullptr, std::nullopt, nullptr,
                    StunGate{false, false, 0});
    REQUIRE(d);
    CHECK(d->stun);  // the nut needs no object cause (its words)
    auto unknown = hook;
    unknown.seq = 3;
    d = DecidePathB(unknown, true, sc.view, PathBInput{11}, t, seq, mercy, kNow + 6'000'000);
    REQUIRE(d);
    CHECK_FALSE(d->stun);
    CHECK(d->take == 0);
}

TEST_CASE("pvp nut stun phase 4: a boomerang keeps its damage and also stuns, the mercy refuses only the stun (s1)") {
    const Tables t = KokiriTables();
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    auto boom = Strike(1);
    boom.kind[0] = kBoomerangKind0;
    boom.kind[1] = kBoomerangKind1;
    boom.amount = 1;
    auto d = DecidePathB(boom, true, sc.view, PathBInput{11}, t, seq, mercy, kNow);
    REQUIRE(d);
    CHECK_FALSE(d->stun);
    CHECK(d->take == 1);  // unchanged: a sword-filed strike, the game's count
    CHECK(d->result.outcome == proto::PvpOutcome::taken);
    CHECK(ApplyPathB(*d, false) == PathBApply::link_native);
    CHECK(StunAfterHit(boom, *d, false));
    CHECK_FALSE(StunAfterHit(boom, *d, true));  // carried (S1): damage only
    // in the stun mercy (one runs or just ended): the damage stays taken, never invincible
    boom.seq = 2;
    d = DecidePathB(boom, true, sc.view, PathBInput{11}, t, seq, mercy, kNow + 5'000'000, nullptr, std::nullopt, nullptr,
                    StunGate{true, false, 0});
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::taken);
    CHECK(d->take == 1);
    // guarded: no stun
    boom.seq = 3;
    d = DecidePathB(boom, true, sc.view, PathBInput{11, true, false}, t, seq, mercy, kNow + 10'000'000);
    REQUIRE(d);
    CHECK(d->result.outcome == proto::PvpOutcome::guarded);
    CHECK_FALSE(StunAfterHit(boom, *d, false));
    // a slash is no boomerang
    d = DecidePathB(Strike(4), true, sc.view, PathBInput{11}, t, seq, mercy, kNow + 15'000'000);
    REQUIRE(d);
    CHECK_FALSE(StunAfterHit(Strike(4), *d, false));
    // others' screens: the boomerang's taken result starts the look on the copy
    proto::PvpResult r;
    r.player_number = 2;
    r.attacker = 1;
    r.outcome = proto::PvpOutcome::taken;
    r.amount = 1;
    r.kind[0] = kBoomerangKind0;
    r.kind[1] = kBoomerangKind1;
    CHECK(CopyStunOf(r, 3) == CopyStunLook::start_on_pose);
    CHECK(CopyStunOf(r, 1) == CopyStunLook::start_on_pose);
}

// fix-pvp-shot-taken-for-sword-0144: the game names our Link (not the shot) for his arrow's, seed's and boomerang's hit,
// so they were sent as sword strikes (owner-rc4 game B: seed records 0301010e, then "strike .. (source 1 ..)").
TEST_CASE("pvp native: our arrow and seed hit naming our Link goes as a shot, a slash stays a sword strike") {
    namespace ri = CoopRogueItems;
    const proto::ObjectId ours{proto::ObjectKind::made, 1, 60};
    const proto::ObjectId theirs{proto::ObjectKind::made, 3, 60};
    const auto hit_of = [](std::uint32_t word, std::int32_t amount) {
        CopyHit h;
        h.victim = 2;
        h.from.our_link = true;
        h.kind = StrikeKind(proto::PvpKind{0, 0, 0x14, 0, 0x00220000}, word);
        h.amount = amount;
        h.attack = 0x404;
        return h;
    };
    for (const std::uint32_t word : {0x03010106u, 0x0301010eu}) {
        const auto cause = ri::ShotCauseOfWord(word);
        REQUIRE(cause);
        CopyHit hit = hit_of(word, 1);
        CHECK(MakeStrike(hit, 1, 1, 5'000'000, Vec3{0, 0, 0})->source == proto::PvpSource::sword);  // as it was
        REQUIRE(NameOurShot(hit, ours, *cause));
        const auto s = MakeStrike(hit, 1, 1, 5'000'000, Vec3{0, 0, 0});
        REQUIRE(s);
        CHECK(s->source == proto::PvpSource::shot);
        CHECK(s->object == ours);
        CHECK(s->amount == 1);       // the game's count, unchanged
        CHECK(s->kind == hit.kind);  // the replay's words, unchanged
        CHECK(KeyOfStrike(s->source, hit.cause) == (word == 0x03010106u ? LegacyKey::arrow : LegacyKey::seed));
        std::vector<std::uint8_t> bytes;
        CHECK(proto::encode(proto::Message{*s}, bytes) == proto::Error::none);
    }
    // A slash, a finisher and a spin are no shot.
    for (const std::uint32_t word : {0x03010102u, 0x03010302u, 0x03020302u}) CHECK_FALSE(ri::ShotCauseOfWord(word));
    // Left a sword strike: no shot of ours known, one that is not ours, a 0 count (a shot's 0 would take nothing).
    CopyHit none = hit_of(0x03010106, 2);
    CHECK_FALSE(NameOurShot(none, std::nullopt, 2));
    CHECK(StrikeSource(none.from, 1) == proto::PvpSource::sword);
    CopyHit foreign = hit_of(0x03010106, 2);
    foreign.from.made = theirs;
    CHECK(StrikeSource(foreign.from, 1) == proto::PvpSource::sword);
    CopyHit zero = hit_of(0x03010106, 0);
    CHECK_FALSE(NameOurShot(zero, ours, 2));
    CHECK(StrikeSource(zero.from, 1) == proto::PvpSource::sword);
    // Never over the nut's or the hook's stun, nor a hit that is not our Link's.
    CopyHit stun = hit_of(0x03000001, 1);
    stun.from.stun = true;
    CHECK_FALSE(NameOurShot(stun, ours, 8));
    CopyHit enemy = hit_of(0x03010106, 1);
    enemy.from.our_link = false;
    CHECK_FALSE(NameOurShot(enemy, ours, 2));
    // One strike a shot: the same arrow touching again with nothing counted is not a second one.
    SwingOnce once;
    CopyHit arrow = hit_of(0x03010106, 2);
    REQUIRE(NameOurShot(arrow, ours, 2));
    CHECK_FALSE(once.Again(arrow));
    CHECK(once.Again(hit_of(0x03010106, 0)));
}

TEST_CASE("pvp native: an arrow taken as a shot: the same life, the shield by its element, never a sword's credit") {
    const Tables t = FirstTables();
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    auto s = Strike(1);
    s.kind = StrikeKind(proto::PvpKind{}, 0x03010106);
    s.amount = 2;
    PathBInput in;
    in.weapon = kWeaponKokiri;
    s.source = proto::PvpSource::sword;
    const auto as_sword = DecidePathB(s, true, sc.view, in, t, seq, mercy, kNow);
    s.seq = 2;
    s.source = proto::PvpSource::shot;
    const auto as_shot = DecidePathB(s, true, sc.view, in, t, seq, mercy, kNow);
    REQUIRE(as_sword);
    REQUIRE(as_shot);
    CHECK(as_shot->take == 2);
    CHECK(as_shot->take == as_sword->take);
    CHECK(as_shot->result.outcome == as_sword->result.outcome);
    CHECK_FALSE(as_shot->stun);
    // A copy's sword touch waiting for its strike is not paid by an arrow.
    NativeLedger ledger;
    ledger.Note(1, 1, kNow);
    s.seq = 3;
    const auto beside = DecidePathB(s, true, sc.view, in, t, seq, mercy, kNow, &ledger);
    REQUIRE(beside);
    CHECK(beside->from != CountFrom::native);
    CHECK(ledger.Settle(1, kNow));  // still there for its sword strike
    // A guarded fire arrow now carries its condition; a plain arrow and a seed do not.
    using C = proto::DamageCause;
    CHECK(StrikeCondition(s.source, static_cast<std::uint8_t>(C::fire_arrow)) == BadCondition::burning);
    CHECK_FALSE(StrikeCondition(s.source, static_cast<std::uint8_t>(C::arrow)));
    CHECK_FALSE(StrikeCondition(s.source, static_cast<std::uint8_t>(C::seed)));
}

TEST_CASE("pvp nut stun F2: the thrower starts the look on its copy for its own hook stun taken with 0") {
    HookStunsSent sent;
    sent.Sent(2, 7);
    sent.Sent(3, 8);
    proto::PvpResult r;
    r.player_number = 2;
    r.attacker = 1;
    r.seq = 7;
    r.outcome = proto::PvpOutcome::taken;
    r.amount = 0;
    CHECK_FALSE(sent.Taken(r, 3));  // not ours
    CHECK(sent.Taken(r, 1));
    CHECK_FALSE(sent.Taken(r, 1));  // once
    proto::PvpResult refused = r;
    refused.player_number = 3;
    refused.seq = 8;
    refused.outcome = proto::PvpOutcome::invincible;  // the victim's stun mercy: no look
    CHECK_FALSE(sent.Taken(refused, 1));
    proto::PvpResult other = r;
    other.seq = 9;  // a strike that was no hook stun
    CHECK_FALSE(sent.Taken(other, 1));
    for (std::uint32_t q = 0; q < 40; ++q) {
        sent.Sent(4, 100 + q);  // only the newest kKept are kept
    }
    proto::PvpResult old = r;
    old.player_number = 4;
    old.seq = 100;
    CHECK_FALSE(sent.Taken(old, 1));
    old.seq = 139;
    CHECK(sent.Taken(old, 1));
}

// design-owner5c-u10: one judge for a form's hit. The contact our game zeroed keeps its kind words for the victim's
// PVP_HURT; the hurt replays only for a form's hit that landed.
TEST_CASE("owner5c-u10: FormSwings keeps each former's newest contact per victim") {
    FormSwings s;
    proto::PvpKind lizalfos{};
    lizalfos[0] = 0x11;
    proto::PvpKind wolfos{};
    wolfos[0] = 0x22;
    CHECK(s.For(0, 2, kNow).source == FormSwings::Source::none);
    CHECK(s.For(0, 2, kNow).kind == proto::PvpKind{});
    s.Note(0, 2, lizalfos, Vec3{1, 2, 3}, kNow);
    auto f = s.For(0, 2, kNow + 100'000);
    CHECK(f.source == FormSwings::Source::contact);
    CHECK(f.kind == lizalfos);
    CHECK(f.at == Vec3{1, 2, 3});
    CHECK(s.Holds(0, 2, kNow + 100'000));
    // Another victim of the same former: its newest kind, no place.
    f = s.For(0, 3, kNow + 100'000);
    CHECK(f.source == FormSwings::Source::older);
    CHECK(f.kind == lizalfos);
    CHECK_FALSE(s.Holds(0, 3, kNow + 100'000));
    // Stale: older, never contact.
    f = s.For(0, 2, kNow + kFormSwingKeepUs + 1);
    CHECK(f.source == FormSwings::Source::older);
    // Newest wins; formers are apart.
    s.Note(0, 3, wolfos, Vec3{}, kNow + 200'000);
    CHECK(s.For(0, 4, kNow + 300'000).kind == wolfos);
    CHECK(s.For(1, 2, kNow).source == FormSwings::Source::none);
    s.Note(1, 2, wolfos, Vec3{}, kNow);
    CHECK(s.For(1, 2, kNow).kind == wolfos);
    // Player 2 leaves: nothing of theirs as victim (or former).
    s.Forget(2);
    CHECK(s.For(1, 2, kNow).source == FormSwings::Source::none);
    CHECK(s.For(0, 2, kNow + 300'000).source == FormSwings::Source::older);  // (0 -> 3 is kept)
    s.Reset();
    CHECK(s.For(0, 3, kNow + 300'000).source == FormSwings::Source::none);
    // Out of range: ignored.
    s.Note(0, 0, wolfos, Vec3{}, kNow);
    s.Note(proto::kMaxPlayers + 1, 1, wolfos, Vec3{}, kNow);
    CHECK(s.For(0, 1, kNow).source == FormSwings::Source::none);
}

TEST_CASE("owner5c-u10: ReplayFormHurt replays a landed form hit on the attacker's and third games only") {
    proto::PvpHurt h;
    h.player_number = 1;  // the victim
    h.attacker = 2;       // the former
    h.amount = 8;
    h.life = 40;
    // Our own form (we are 2): while formed.
    CHECK(ReplayFormHurt(h, 2, true, 0, false, kNow, false, 0));
    // Not formed, never were: our Link's hit, already shown by our game.
    CHECK_FALSE(ReplayFormHurt(h, 2, false, 0, false, kNow, true, 0));
    // Late: the form ended 1 s ago and a contact on that victim is held.
    CHECK(ReplayFormHurt(h, 2, false, kNow - 1'000'000, false, kNow, true, 0));
    CHECK_FALSE(ReplayFormHurt(h, 2, false, kNow - 1'000'000, false, kNow, false, 0));  // (no contact held)
    CHECK_FALSE(ReplayFormHurt(h, 2, false, kNow - kFormHurtLateUs - 1, false, kNow, true, 0));
    // fix-owner5c-u10-nits: a hit of our own (Link or shot) on that victim after the form ended: its PVP_HURT names us
    // too and our game already flinched the copy, so no replay (no double flinch); one before the form ended does not
    // count.
    CHECK_FALSE(ReplayFormHurt(h, 2, false, kNow - 1'000'000, false, kNow, true, kNow - 500'000));
    CHECK_FALSE(ReplayFormHurt(h, 2, false, kNow - 1'000'000, false, kNow, true, kNow - 1'000'000));
    CHECK(ReplayFormHurt(h, 2, false, kNow - 1'000'000, false, kNow, true, kNow - 2'000'000));
    // (while formed, our own hits are not looked at)
    CHECK(ReplayFormHurt(h, 2, true, 0, false, kNow, false, kNow - 100));
    // A third game (we are 3): only a former we show as a Foe copy.
    CHECK(ReplayFormHurt(h, 3, false, 0, true, kNow, false, 0));
    CHECK_FALSE(ReplayFormHurt(h, 3, false, 0, false, kNow, false, 0));
    CHECK_FALSE(ReplayFormHurt(h, 3, true, 0, false, kNow, true, 0));  // (our form is not this hit's former)
    // Our own hurt (we are the victim): our game took it natively.
    CHECK_FALSE(ReplayFormHurt(h, 1, true, 0, true, kNow, true, 0));
    // Took nothing / guarded: no flinch anywhere.
    proto::PvpHurt g = h;
    g.amount = 0;
    CHECK_FALSE(ReplayFormHurt(g, 2, true, 0, true, kNow, true, 0));
    g = h;
    g.flags = proto::pvp_hurt::guarded;
    CHECK_FALSE(ReplayFormHurt(g, 2, true, 0, true, kNow, true, 0));
    CHECK(GuardedOurForm(g, 2));
    CHECK_FALSE(GuardedOurForm(g, 3));
    CHECK_FALSE(GuardedOurForm(h, 2));
    // A killing blow replays too (the downed pose comes by sync).
    g = h;
    g.life = 0;
    g.flags = proto::pvp_hurt::died;
    CHECK(ReplayFormHurt(g, 2, true, 0, false, kNow, false, 0));
    // Bad numbers, no self.
    g = h;
    g.attacker = 1;
    CHECK_FALSE(ReplayFormHurt(g, 2, true, 0, true, kNow, true, 0));
    CHECK_FALSE(ReplayFormHurt(h, 0, true, 0, true, kNow, true, 0));
    g = h;
    g.attacker = proto::kMaxPlayers + 1;
    CHECK_FALSE(ReplayFormHurt(g, 3, true, 0, true, kNow, true, 0));
}

// --- build-pvp-shield-block-p1 (reports/design-native-puppets-next.md PART 2, phase 1) ---

namespace {
Vec3 BlockAtDeg(float deg, float r = 2.0f) {  // a place r m from the origin, deg off +z (toward +x)
    const float rad = deg * 3.14159265f / 180.0f;
    return Vec3{r * std::sin(rad), 0.0f, r * std::cos(rad)};
}
proto::PvpResult BlockResult(std::uint8_t victim, std::uint8_t attacker, std::uint32_t seq, proto::PvpOutcome o) {
    proto::PvpResult r;
    r.player_number = victim;
    r.attacker = attacker;
    r.seq = seq;
    r.outcome = o;
    r.amount = o == proto::PvpOutcome::taken ? 4 : 0;
    return r;
}
}  // namespace

TEST_CASE("pvp shield block: a copy's guard holds within 120 degrees, 90 while Z-targeting, never behind") {
    const proto::Quat ahead{0, 0, 0, 1};  // facing +z
    const Vec3 self{0, 0, 0};
    CopyGuards g;
    g.Push(2, 1'000'000, proto::kGuardStateGuarding, ahead, self);
    CHECK(WithholdsFlinch(g, 2, 1'000'000, BlockAtDeg(0)));
    CHECK(WithholdsFlinch(g, 2, 1'000'000, BlockAtDeg(110)));
    CHECK_FALSE(WithholdsFlinch(g, 2, 1'000'000, BlockAtDeg(130)));
    CHECK_FALSE(WithholdsFlinch(g, 2, 1'000'000, BlockAtDeg(180)));  // from behind: the hit lands at once
    g.Push(2, 1'050'000, proto::kGuardStateGuarding | proto::kGuardStateLockOn, ahead, self);
    CHECK(WithholdsFlinch(g, 2, 1'050'000, BlockAtDeg(75)));
    CHECK_FALSE(WithholdsFlinch(g, 2, 1'050'000, BlockAtDeg(100)));  // Z-targeting: 90 at most
    // The state in force at the SHOWN time: the earlier sample still rules a time before the newer one.
    CHECK(WithholdsFlinch(g, 2, 1'040'000, BlockAtDeg(100)));
    // Lowered: no withhold from then on; held until the next sample (the sender sends on change).
    g.Push(2, 1'100'000, 0, ahead, self);
    CHECK_FALSE(WithholdsFlinch(g, 2, 1'400'000, BlockAtDeg(0)));
    CHECK(WithholdsFlinch(g, 2, 1'060'000, BlockAtDeg(0)));
    // A sample without rotation keeps the last one.
    g.Push(2, 1'200'000, proto::kGuardStateGuarding, std::nullopt, self);
    CHECK(WithholdsFlinch(g, 2, 1'200'000, BlockAtDeg(0)));
    // A guard held still past the ring's length still rules (the trim keeps the state in force).
    g.Push(2, 5'000'000, proto::kGuardStateGuarding, ahead, self);
    CHECK(WithholdsFlinch(g, 2, 4'900'000, BlockAtDeg(0)));
}

TEST_CASE("pvp shield block: an empty ring, an unknown time, a bad place never withhold") {
    const proto::Quat ahead{0, 0, 0, 1};
    CopyGuards g;
    CHECK(g.Empty(2));
    CHECK_FALSE(WithholdsFlinch(g, 2, 1'000'000, BlockAtDeg(0)));  // an older peer, a late join before its sample
    g.Push(2, 1'000'000, proto::kGuardStateGuarding, ahead, Vec3{});
    CHECK_FALSE(WithholdsFlinch(g, 2, 999'000, BlockAtDeg(0)));    // shown before any guard sample
    CHECK_FALSE(WithholdsFlinch(g, 2, 0, BlockAtDeg(0)));
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK_FALSE(WithholdsFlinch(g, 2, 1'000'000, Vec3{nan, 0, 1}));
    CHECK_FALSE(WithholdsFlinch(g, 3, 1'000'000, BlockAtDeg(0)));  // each player its own
    CHECK_FALSE(WithholdsFlinch(g, 0, 1'000'000, BlockAtDeg(0)));
    CHECK_FALSE(WithholdsFlinch(g, proto::kMaxPlayers + 1, 1'000'000, BlockAtDeg(0)));
    // A guard with no rotation ever known is no guard (no facing).
    CopyGuards h;
    h.Push(2, 1'000'000, proto::kGuardStateGuarding, std::nullopt, Vec3{});
    CHECK_FALSE(WithholdsFlinch(h, 2, 1'000'000, BlockAtDeg(0)));
}

TEST_CASE("pvp shield block: forget (a scene change, a leave) and reset drop the guard") {
    const proto::Quat ahead{0, 0, 0, 1};
    CopyGuards g;
    g.Push(2, 1'000'000, proto::kGuardStateGuarding, ahead, Vec3{});
    g.Push(3, 1'000'000, proto::kGuardStateGuarding, ahead, Vec3{});
    g.Forget(2);
    CHECK_FALSE(WithholdsFlinch(g, 2, 1'000'000, BlockAtDeg(0)));
    CHECK(WithholdsFlinch(g, 3, 1'000'000, BlockAtDeg(0)));
    g.Reset();
    CHECK_FALSE(WithholdsFlinch(g, 3, 1'000'000, BlockAtDeg(0)));
    // A clock step back starts the ring again.
    g.Push(2, 2'000'000, proto::kGuardStateGuarding, ahead, Vec3{});
    g.Push(2, 1'000'000, 0, ahead, Vec3{});
    CHECK_FALSE(WithholdsFlinch(g, 2, 2'000'000, BlockAtDeg(0)));
}

TEST_CASE("pvp shield block: the guard flags the Life step reads") {
    CopyGuardFlags f;
    CHECK_FALSE(f.Guards(2));
    f.Set(1u << 2);
    CHECK(f.Guards(2));
    CHECK_FALSE(f.Guards(3));
    CHECK_FALSE(f.Guards(0));
    f.Set(0);
    CHECK_FALSE(f.Guards(2));
}

TEST_CASE("pvp shield block: the victim's result settles a withheld strike") {
    using O = proto::PvpOutcome;
    Withheld w;
    // Withheld + guarded: nothing more (the block shows by the streams).
    w.Note(2, 7);
    CHECK(SettleWithheld(w, BlockResult(2, 1, 7, O::guarded), 1) == WithheldSettle::nothing);
    CHECK(w.Size() == 0);
    // Withheld + taken / guard_broken: replayed, once.
    w.Note(2, 8);
    w.Note(2, 9);
    CHECK(SettleWithheld(w, BlockResult(2, 1, 8, O::taken), 1) == WithheldSettle::replay);
    CHECK(SettleWithheld(w, BlockResult(2, 1, 8, O::taken), 1) == WithheldSettle::none);  // once
    CHECK(SettleWithheld(w, BlockResult(2, 1, 9, O::guard_broken), 1) == WithheldSettle::replay);
    // Withheld + refused (kept off, late): nothing (the hit was never judged a hit).
    w.Note(2, 10);
    CHECK(SettleWithheld(w, BlockResult(2, 1, 10, O::kept_off), 1) == WithheldSettle::nothing);
    // Not withheld + guarded: a mismatch (we showed a hit, the victim blocked); not withheld + taken: as before.
    CHECK(SettleWithheld(w, BlockResult(2, 1, 11, O::guarded), 1) == WithheldSettle::mismatch);
    CHECK(SettleWithheld(w, BlockResult(2, 1, 12, O::taken), 1) == WithheldSettle::none);
    // Another victim's seq is not ours; a result about someone else's strike is none.
    w.Note(3, 13);
    CHECK(SettleWithheld(w, BlockResult(2, 1, 13, O::taken), 1) == WithheldSettle::none);
    CHECK(SettleWithheld(w, BlockResult(3, 4, 13, O::taken), 1) == WithheldSettle::none);  // a third game
    CHECK(w.Size() == 1);
    CHECK(SettleWithheld(w, BlockResult(3, 1, 13, O::taken), 0) == WithheldSettle::none);  // no self
}

TEST_CASE("pvp shield block: forget and the bound drop withheld strikes, a third game's PlayResult is unchanged") {
    using O = proto::PvpOutcome;
    Withheld w;
    w.Note(2, 1);
    w.Note(3, 2);
    w.Forget(2);
    CHECK(SettleWithheld(w, BlockResult(2, 1, 1, O::taken), 1) == WithheldSettle::none);
    CHECK(SettleWithheld(w, BlockResult(3, 1, 2, O::taken), 1) == WithheldSettle::replay);
    for (std::uint32_t s = 1; s <= kWithheldMax + 4; ++s) w.Note(2, s);
    CHECK(w.Size() == kWithheldMax);
    CHECK(SettleWithheld(w, BlockResult(2, 1, 1, O::taken), 1) == WithheldSettle::none);  // pushed out
    CHECK(SettleWithheld(w, BlockResult(2, 1, kWithheldMax + 4, O::taken), 1) == WithheldSettle::replay);
    w.Reset();
    CHECK(w.Size() == 0);
    // Third games: no replay on guarded, a replay on taken, as before.
    CHECK(PlayResult(BlockResult(2, 1, 5, O::guarded), 3) == ResultPlay::none);
    CHECK(PlayResult(BlockResult(2, 1, 5, O::taken), 3) == ResultPlay::replay_on_copy);
    CHECK(PlayResult(BlockResult(2, 1, 5, O::guarded), 1) == ResultPlay::none);
}

TEST_CASE("pvp native: p2b: a shield fails only where its BadConditionAttackGuard says (no guard break by weapon)") {
    using C = proto::DamageCause;
    using S = proto::PvpSource;
    const Tables t = FirstTables();
    // The shields by their PLAYER_EQUIP names (look copies are the same shield).
    CHECK(ShieldOf("Weapon_Shield_Deku") == kShieldDeku);
    CHECK(ShieldOf("Weapon_Shield_Deku_Look1") == kShieldDeku);
    CHECK(ShieldOf("Weapon_Shield_Hylian_Look2") == kShieldHylian);
    CHECK(ShieldOf("Weapon_Shield_Mirror") == kShieldMirror);
    CHECK(ShieldOf("Weapon_Sword_Kokiri") == kShieldNone);
    CHECK(ShieldOf("") == kShieldNone);
    // The strike's condition: fire arrow and Din's Fire burn, the ice arrow freezes; nothing else carries one.
    CHECK(StrikeCondition(S::shot, std::uint8_t(C::fire_arrow)) == BadCondition::burning);
    CHECK(StrikeCondition(S::shot, std::uint8_t(C::ice_arrow)) == BadCondition::frozen);
    CHECK(StrikeCondition(S::other, std::nullopt) == BadCondition::burning);
    CHECK_FALSE(StrikeCondition(S::shot, std::uint8_t(C::light_arrow)));
    CHECK_FALSE(StrikeCondition(S::shot, std::uint8_t(C::arrow)));
    CHECK_FALSE(StrikeCondition(S::shot, std::uint8_t(C::seed)));
    CHECK_FALSE(StrikeCondition(S::shot, std::uint8_t(C::boomerang)));
    CHECK_FALSE(StrikeCondition(S::shot, std::nullopt));  // an object the spawn sync never told us
    CHECK_FALSE(StrikeCondition(S::blast, std::uint8_t(C::bomb)));
    CHECK_FALSE(StrikeCondition(S::sword, std::nullopt));  // every weapon, the hammer, a stick, a form's body
    // Each shield x condition pair of the tables.
    const BadCondition every[] = {BadCondition::electric_shock, BadCondition::deku_nut, BadCondition::boomerang,
                                  BadCondition::hookshot, BadCondition::hammer};
    for (const auto shield : {kShieldDeku, kShieldHylian, kShieldMirror}) {
        for (const auto c : every) CHECK_FALSE(GuardFails(t, shield, c));
        CHECK(GuardFails(t, shield, BadCondition::restraint));
        CHECK(GuardFails(t, shield, BadCondition::sleep_paralysis));
        CHECK(GuardFails(t, shield, BadCondition::scorching_env));
    }
    CHECK(GuardFails(t, kShieldDeku, BadCondition::burning));
    CHECK(GuardFails(t, kShieldDeku, BadCondition::frozen));
    CHECK_FALSE(GuardFails(t, kShieldHylian, BadCondition::burning));
    CHECK_FALSE(GuardFails(t, kShieldHylian, BadCondition::frozen));
    CHECK_FALSE(GuardFails(t, kShieldMirror, BadCondition::burning));
    CHECK_FALSE(GuardFails(t, kShieldMirror, BadCondition::frozen));
    // Unknown shield or no condition: the guard holds (today's rule). Every weapon x shield with no condition holds:
    // the game breaks no player's guard by a weapon (OnlyAffectedByGuardBreakStrong, no GuardBreakStrong row).
    CHECK_FALSE(GuardFails(t, kShieldNone, BadCondition::burning));
    CHECK_FALSE(GuardFails(Tables{}, kShieldDeku, BadCondition::burning));
    for (const auto shield : {kShieldNone, kShieldDeku, kShieldHylian, kShieldMirror}) {
        CHECK_FALSE(GuardFails(t, shield, std::nullopt));
    }
}

TEST_CASE("pvp native: p2b: fire on a raised Deku Shield lands as guard_broken, Hylian and Mirror still guard") {
    using C = proto::DamageCause;
    using S = proto::PvpSource;
    using O = proto::PvpOutcome;
    const Tables t = FirstTables();
    Scene sc;
    SeqGate seq;
    Mercy mercy;
    std::uint32_t n = 0;
    const auto decide = [&](std::uint32_t weapon, std::uint32_t shield, S source, std::optional<std::uint8_t> cause) {
        PathBInput in{weapon, true, GuardFails(t, shield, StrikeCondition(source, cause))};
        ++n;  // (before the call: Strike(n) and the clock read it, so no unsequenced ++n)
        return DecidePathB(Strike(n), true, sc.view, in, t, seq, mercy, kNow + n * 1'000'000ull);
    };
    // Din's Fire and a fire arrow on the Deku Shield: the guard fails, the hit lands.
    auto d = decide(kWeaponNone, kShieldDeku, S::other, std::nullopt);
    REQUIRE(d);
    CHECK(d->result.outcome == O::guard_broken);
    CHECK(d->replay);
    d = decide(kWeaponKokiri, kShieldDeku, S::shot, std::uint8_t(C::fire_arrow));
    REQUIRE(d);
    CHECK(d->result.outcome == O::guard_broken);
    d = decide(kWeaponKokiri, kShieldDeku, S::shot, std::uint8_t(C::ice_arrow));
    REQUIRE(d);
    CHECK(d->result.outcome == O::guard_broken);
    // The same strikes on Hylian and Mirror: guarded, nothing taken.
    for (const auto shield : {kShieldHylian, kShieldMirror}) {
        d = decide(kWeaponMaster, shield, S::other, std::nullopt);
        REQUIRE(d);
        CHECK(d->result.outcome == O::guarded);
        CHECK(d->take == 0);
        d = decide(kWeaponMaster, shield, S::shot, std::uint8_t(C::fire_arrow));
        REQUIRE(d);
        CHECK(d->result.outcome == O::guarded);
    }
    // Every weapon on every shield (a sword strike, no condition): guarded; the Kokiri Sword on the Hylian Shield too.
    for (const auto w : {kWeaponKokiri, kWeaponMaster, kWeaponBiggoron, kWeaponGiant, kWeaponBroken, kWeaponHammer,
                         kWeaponStick, kWeaponNone}) {
        for (const auto shield : {kShieldNone, kShieldDeku, kShieldHylian, kShieldMirror}) {
            d = decide(w, shield, S::sword, std::nullopt);
            REQUIRE(d);
            CHECK(d->result.outcome == O::guarded);
        }
    }
    // Not guarding: a fire strike is a plain hit (taken), never guard_broken.
    ++n;
    d = DecidePathB(Strike(n), true, sc.view, PathBInput{kWeaponKokiri, false, false}, t, seq, mercy,
                    kNow + n * 1'000'000ull);
    REQUIRE(d);
    CHECK(d->result.outcome == O::taken);
    // PvP off: nothing runs.
    CHECK_FALSE(DecidePathB(Strike(++n), false, sc.view, PathBInput{kWeaponKokiri, true, true}, t, seq, mercy, kNow));
    // Third games replay a broken guard as a hit (as before); the attacker's withheld flinch replays once.
    CHECK(PlayResult(BlockResult(2, 1, 5, O::guard_broken), 3) == ResultPlay::replay_on_copy);
    Withheld w;
    w.Note(2, 5);
    CHECK(SettleWithheld(w, BlockResult(2, 1, 5, O::guard_broken), 1) == WithheldSettle::replay);
}

TEST_CASE("pvp native fix-pvp-gate-closed-hits-0142: a closed gate's hit carries the strike path B still owes") {
    const NativeMatch by_place{1, false};
    const NativeMatch exact{1, true};
    const std::uint32_t closed = 0;
    const std::uint32_t hot1 = 1u << 1;
    // Hot and owed: the game's own hit deals the strike's amount (not its own sum), once, with its reaction.
    auto c = NativeStep(by_place, 12, closed, hot1, 8);
    CHECK(c.carried);
    CHECK(c.take == 8);
    CHECK_FALSE(c.refused);
    CHECK_FALSE(c.credit);
    // Exact (the copy's sword or body) while closed: the same.
    c = NativeStep(exact, 12, closed, 0, 8);
    CHECK(c.carried);
    CHECK(c.take == 8);
    // Nothing owed: refused as before.
    c = NativeStep(by_place, 12, closed, hot1, 0);
    CHECK(c.refused);
    CHECK_FALSE(c.carried);
    CHECK(c.take == 0);
    // Owed, but the game counted 0 (our guard): refused, nothing carried.
    c = NativeStep(exact, 0, closed, hot1, 8);
    CHECK(c.refused);
    CHECK_FALSE(c.carried);
    // Not hot, a place match: an enemy's hit beside the copy, untouched even while owed.
    c = NativeStep(by_place, 12, closed, 0, 8);
    CHECK(c.take == 12);
    CHECK_FALSE(c.carried);
    CHECK_FALSE(c.refused);
    // Open gate: credited as before; a heal is never touched.
    c = NativeStep(by_place, 12, hot1, hot1, 8);
    CHECK(c.credit);
    CHECK(c.take == 12);
    CHECK_FALSE(c.carried);
    c = NativeStep(exact, -8, closed, hot1, 8);
    CHECK(c.take == -8);
    CHECK_FALSE(c.carried);
    // Another player's owed take is not this one's: the caller peeks P(m.number)'s only (OwedTakes below).
}

TEST_CASE("pvp native fix-pvp-gate-closed-hits-0142: an owed take is carried once and gone after kNetPaidUs") {
    OwedTakes owed;
    CHECK_FALSE(owed.Peek(1, 1000).has_value());
    owed.Owe(1, 8, 42, 1000);
    auto o = owed.Peek(1, 1000 + kNetPaidUs - 1);
    REQUIRE(o.has_value());
    CHECK(o->amount == 8);
    CHECK(o->seq == 42);
    CHECK_FALSE(owed.Peek(2, 1000).has_value());  // only P1's
    CHECK_FALSE(owed.Peek(1, 999).has_value());   // a clock step back: none
    CHECK_FALSE(owed.Peek(1, 1000 + kNetPaidUs).has_value());  // expired with the paid window
    // Taken once: a second contact of the same swing finds nothing.
    CHECK(owed.Take(1, 1500).has_value());
    CHECK_FALSE(owed.Peek(1, 1500).has_value());
    CHECK_FALSE(owed.Take(1, 1500).has_value());
    // A newer strike replaces the older one; a 0 take owes nothing; cleared when the replay dealt it.
    owed.Owe(1, 4, 1, 2000);
    owed.Owe(1, 6, 2, 2100);
    REQUIRE(owed.Peek(1, 2200).has_value());
    CHECK(owed.Peek(1, 2200)->amount == 6);
    owed.Clear(1);
    CHECK_FALSE(owed.Peek(1, 2200).has_value());
    owed.Owe(1, 0, 3, 3000);
    CHECK_FALSE(owed.Peek(1, 3000).has_value());
    owed.Owe(3, 4, 4, 3000);
    owed.Reset();
    CHECK_FALSE(owed.Peek(3, 3000).has_value());
    // Out of range numbers are ignored.
    owed.Owe(0, 4, 5, 3000);
    owed.Owe(proto::kMaxPlayers + 1, 4, 5, 3000);
    CHECK_FALSE(owed.Peek(0, 3000).has_value());
    // The flow: a strike paid at 1 s, its swing's touch 100 ms later while P1 is hot carries it, a second touch is
    // refused.
    owed.Owe(1, 8, 7, 1'000'000);
    const auto first = owed.Peek(1, 1'100'000);
    auto c = NativeStep(NativeMatch{1, false}, 12, 0, 1u << 1, first ? first->amount : 0);
    CHECK(c.carried);
    if (c.carried) owed.Take(1, 1'100'000);
    const auto second = owed.Peek(1, 1'150'000);
    c = NativeStep(NativeMatch{1, false}, 12, 0, 1u << 1, second ? second->amount : 0);
    CHECK(c.refused);
    CHECK(c.take == 0);
}

TEST_CASE("pvp native build-pvp-guard-reaction-p3: the victim's word is armed only on guarded, written for one step") {
    CHECK(ArmsVictimWord(proto::PvpOutcome::guarded, false));
    CHECK_FALSE(ArmsVictimWord(proto::PvpOutcome::guarded, true));        // formed: the form's own path
    CHECK_FALSE(ArmsVictimWord(proto::PvpOutcome::taken, false));
    CHECK_FALSE(ArmsVictimWord(proto::PvpOutcome::guard_broken, false));  // p2b's rule: a broken guard writes nothing
    CHECK_FALSE(ArmsVictimWord(proto::PvpOutcome::late, false));
    CHECK(FirstTables().guard_words.defender == kGuardSuccess);
    CHECK(FirstTables().guard_words.copy == kGuardSuccessRepelAttacker);
    CHECK(kGuardSuccess == 3);
    CHECK(kGuardSuccessRepelAttacker == 4);

    OurGuardWord w;
    const GuardWord found{kGuardTypeNotSet, 0x10};
    CHECK(w.Step(0x1000, found, 3).step == WordStep::none);  // nothing armed
    CHECK_FALSE(w.Busy());
    w.Arm(7);
    CHECK(w.Busy());
    CHECK(w.Step(0, found, 3).step == WordStep::none);  // no Life: kept armed
    auto act = w.Step(0x1000, found, 3);
    CHECK(act.step == WordStep::write);
    CHECK(act.words == GuardWord{3, static_cast<std::uint8_t>(0x10 | kDefenderWordBit)});
    CHECK(act.seq == 7);
    // Exactly one step later what was found goes back, whatever the game left there.
    act = w.Step(0x1000, GuardWord{3, 0x14}, 3);
    CHECK(act.step == WordStep::restore);
    CHECK(act.words == found);
    CHECK(act.seq == 7);
    CHECK(w.Step(0x1000, found, 3).step == WordStep::none);
    CHECK_FALSE(w.Busy());
    // Disarmed (PvP off, a forget, a scene change) before our Link's step: nothing written.
    w.Arm(8);
    w.Disarm();
    CHECK(w.Step(0x1000, found, 3).step == WordStep::none);
    // Disarmed after the write: the held word is still put back on the next step.
    w.Arm(9);
    CHECK(w.Step(0x1000, found, 3).step == WordStep::write);
    w.Disarm();
    CHECK(w.Step(0x1000, found, 3).step == WordStep::restore);
    // Our Link's Life remade between the two steps: nothing put back on the new one.
    w.Arm(10);
    CHECK(w.Step(0x1000, found, 3).step == WordStep::write);
    CHECK(w.Step(0x2000, found, 3).step == WordStep::none);
    CHECK_FALSE(w.Busy());
}

TEST_CASE("pvp native build-pvp-guard-reaction-p3: the copy's word follows its guard toward us") {
    CopyGuardWords words;
    const GuardWord found{kGuardTypeNotSet, 0x01};
    const GuardWord ours{4, static_cast<std::uint8_t>(0x01 | kDefenderWordBit)};
    // Never guarding (an empty ring, an older peer): never written.
    CHECK(words.Step(2, 0x5000, found, false, 4).step == WordStep::none);
    CHECK_FALSE(words.AnyHeld());
    // Solo / a non-_Pvp copy: no player number, nothing.
    CHECK(words.Step(0, 0x5000, found, true, 4).step == WordStep::none);
    CHECK(words.Step(proto::kMaxPlayers + 1, 0x5000, found, true, 4).step == WordStep::none);
    // On: written once, kept while on, written again only when the game changed it.
    auto act = words.Step(2, 0x5000, found, true, 4);
    CHECK(act.step == WordStep::write);
    CHECK(act.words == ours);
    CHECK(words.AnyHeld());
    CHECK(words.Step(2, 0x5000, ours, true, 4).step == WordStep::none);
    act = words.Step(2, 0x5000, found, true, 4);
    CHECK(act.step == WordStep::keep);
    CHECK(act.words == ours);
    // Off: what was found first goes back, once.
    act = words.Step(2, 0x5000, ours, false, 4);
    CHECK(act.step == WordStep::restore);
    CHECK(act.words == found);
    CHECK(words.Step(2, 0x5000, found, false, 4).step == WordStep::none);
    CHECK_FALSE(words.AnyHeld());
    // Another player's copy is its own.
    CHECK(words.Step(3, 0x6000, found, true, 4).step == WordStep::write);
    CHECK_FALSE(words.Of(2).Held());
    CHECK(words.Of(3).Held());
    // A remade body (scene change, a new player on the number): the old hold is dropped, nothing put back on the new.
    CHECK(words.Step(3, 0x7000, found, false, 4).step == WordStep::none);
    CHECK_FALSE(words.AnyHeld());
    // The flag byte's other bits stay the game's: a bit it sets while we hold is neither pinned off nor undone.
    CHECK(words.Step(2, 0x5000, found, true, 4).step == WordStep::write);
    const GuardWord game_bit{4, static_cast<std::uint8_t>(0x41 | kDefenderWordBit)};
    CHECK(words.Step(2, 0x5000, game_bit, true, 4).step == WordStep::none);
    act = words.Step(2, 0x5000, game_bit, false, 4);
    CHECK(act.step == WordStep::restore);
    CHECK(act.words == GuardWord{kGuardTypeNotSet, 0x41});
    OurGuardWord w;
    w.Arm(11);
    CHECK(w.Step(0x1000, found, 3).step == WordStep::write);
    act = w.Step(0x1000, GuardWord{3, static_cast<std::uint8_t>(0x81 | kDefenderWordBit)}, 3);
    CHECK(act.step == WordStep::restore);
    CHECK(act.words == GuardWord{kGuardTypeNotSet, 0x81});
}

TEST_CASE("pvp native build-pvp-guard-reaction-p3: the copies whose word is written") {
    const std::uint32_t p2 = 1u << 2, p3 = 1u << 3;
    CHECK(CopyWordBits(p2 | p3, 0, false) == (p2 | p3));
    CHECK(CopyWordBits(p2 | p3, p3, false) == p2);  // a formed player's Foe copy: never
    CHECK(CopyWordBits(p2 | p3, 0, true) == 0);     // we are formed: none
    CHECK(CopyWordBits(0, 0, false) == 0);
    CopyGuardFlags flags;
    CHECK_FALSE(flags.AnyWord());
    flags.SetWords(p2);
    CHECK(flags.Word(2));
    CHECK_FALSE(flags.Word(3));
    CHECK_FALSE(flags.Word(0));
    CHECK(flags.AnyWord());
    flags.SetWords(0);  // PvP off / reset
    CHECK_FALSE(flags.Word(2));
}

TEST_CASE("pvp native fix-pvp-copy-drop-line-0144: a dropped copy hit is counted every time, said once a second") {
    CoopPvpNative::DropNote note;
    CHECK(note.Dropped() == 0);
    CHECK(note.Due(5'000));          // the first drop is said
    CHECK_FALSE(note.Due(5'000));    // a second in the same walk: counted, not said
    CHECK_FALSE(note.Due(5'999));
    CHECK(note.Dropped() == 3);
    CHECK(note.Due(6'000));          // kEveryMs on: said again, with the count so far
    CHECK(note.Dropped() == 4);
    CHECK_FALSE(note.Due(6'500));
    CHECK(note.Due(60'000));
    CHECK(note.Dropped() == 6);
}

TEST_CASE("pvp native: a late object sample (order-free) does not set the shot's path back") {
    MadePaths paths;
    const proto::ObjectId arrow{proto::ObjectKind::made, 1, 11};
    constexpr std::uint64_t t0 = 50'000'000;
    paths.Spawn(arrow, Vec3{10, 1, 0}, t0);
    paths.Sample(arrow, Vec3{7, 1, 0}, Vec3{-30, 0, 0}, t0 + 100'000, 9'100'000);
    // Sent 50 ms before the one above, here after it (design-sync-smoothness-0152 P2): not its newest place.
    paths.Sample(arrow, Vec3{9, 1, 0}, Vec3{-30, 0, 0}, t0 + 120'000, 9'050'000);
    const auto gap = paths.Gap(arrow, 1, Vec3{5.5f, 1, 0}, t0 + 150'000);  // carried on from (7, 1, 0)
    REQUIRE(gap);
    CHECK(*gap < 0.3f);
}
