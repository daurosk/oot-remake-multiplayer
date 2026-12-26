// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include <cstring>
#include <map>
#include <mutex>
#include <vector>

#include "coop_hit_replay.h"

namespace {

// Guest memory as a byte map: reads of unwritten bytes give 0.
class FakeGuest : public CoopPuppet::Guest {
public:
    bool Read(std::uint64_t address, void* out, std::size_t size) override {
        auto* p = static_cast<std::uint8_t*>(out);
        for (std::size_t i = 0; i < size; ++i) {
            const auto it = bytes.find(address + i);
            p[i] = it == bytes.end() ? 0 : it->second;
        }
        return true;
    }
    bool Write(std::uint64_t address, const void* in, std::size_t size) override {
        const auto* p = static_cast<const std::uint8_t*>(in);
        for (std::size_t i = 0; i < size; ++i) bytes[address + i] = p[i];
        return true;
    }
    template <typename T>
    void Put(std::uint64_t address, T v) {
        Write(address, &v, sizeof v);
    }
    template <typename T>
    T Get(std::uint64_t address) {
        T v{};
        Read(address, &v, sizeof v);
        return v;
    }
    std::map<std::uint64_t, std::uint8_t> bytes;
};

constexpr std::uint64_t kActor = 0x1000'0000;
constexpr std::uint64_t kTable = 0x2000'0000;
constexpr std::uint64_t kLife = 0x3000'0000;

FakeGuest WithCopy() {
    FakeGuest g;
    g.Put<std::uint64_t>(kActor + CoopHitReplay::kActorComponents, kTable);
    g.Put<std::uint64_t>(kTable + CoopHitReplay::kComponentLife, kLife);
    // +0x1b18 is the attacker's link id (B #214): a value there never makes a replay id (the old Write read it as
    // the last hit id and wrote last + 2 into the record).
    g.Put<std::uint32_t>(kLife + CoopHitReplay::kLifeAttackerId, 0x20);
    return g;
}

} // namespace

TEST_CASE("hit replay: run under the caller's own lock, as the Mover's Step does, never takes it again") {
    // boss-intro run 080505: Replay locked the Mover's mutex_ inside Step, which holds it: the game ended
    // (resource_deadlock_would_occur). The replay takes only its own locks, so it runs fine under any outer one,
    // and its ids are read from another thread's call while it is held.
    CoopHitReplay::Replayer r;
    FakeGuest g = WithCopy();
    CoopHitReplay::Hit h;
    h.actor = kActor;
    h.attacker = 0x5000;
    h.amount = 3;
    h.at = {18.5f, 61.5f, 67.8f};
    h.exact = true;
    r.Add(h, 1000);
    CHECK(r.Waiting() == 1);
    std::mutex step_lock;  // stands for the Mover's mutex_
    std::vector<CoopHitReplay::Written> written;
    {
        std::lock_guard lock(step_lock);
        written = r.Run(g, 1050, [&](std::uint64_t a) {
            CHECK(r.ReplayedId(kLife) == 0xffffffffu);  // (its ids, read inside the run: no deadlock either)
            return a == kActor;
        });
    }
    REQUIRE(written.size() == 1);
    CHECK(written[0].id == 0x1000);  // the Replayer's own first id, not from any game word
    CHECK(written[0].life == kLife);
    CHECK(r.ReplayedId(kLife) == 0x1000);
    CHECK(r.Waiting() == 0);
    // The record: the record's own attack id (+0x2c4, the template's; review-b213-1: no id of ours in a game word),
    // the header naming that same id, present, the hit landed exactly where it was asked (no +1 for an exact
    // place). 0x5000 has no handle of the game's: no attacker named (replay-handle-0122), never the raw actor.
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kHitRecord + 4 * CoopHitReplay::kRecIdAgain) ==
          CoopHitReplay::kHitTemplate[CoopHitReplay::kRecIdAgain]);
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kHitHeader + 8) ==
          CoopHitReplay::kHitTemplate[CoopHitReplay::kRecIdAgain]);
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kLifeAttackerId) == 0x20);  // (never written)
    CHECK(g.Get<std::uint64_t>(kLife + CoopHitReplay::kHitRecord) == 0);
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kHitRecord + 8) == CoopHitReplay::kNoHandleId);
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kHitRecord + 0xc) == 1);
    CHECK(g.Get<float>(kLife + 0x27c + 4) == doctest::Approx(61.5f));
    CHECK(g.Get<std::int32_t>(kLife + CoopHitReplay::kHitAmount + 4) == 3);
    r.Forget();
    CHECK(r.ReplayedId(kLife) == 0xffffffffu);
}

TEST_CASE("weak point: a judged shot's hit names the way it flew, any other keeps the stand-in's") {
    const auto way_of = [](std::optional<std::array<float, 3>> way) {
        CoopHitReplay::Replayer r;
        FakeGuest g = WithCopy();
        CoopHitReplay::Hit h;
        h.actor = kActor;
        h.way = way;
        r.Add(h, 1000);
        REQUIRE(r.Run(g, 1050, [](std::uint64_t) { return true; }).size() == 1);
        return g.Get<std::array<float, 3>>(kLife + 0x288);
    };
    std::array<float, 3> stand_in{};
    std::memcpy(stand_in.data(), &CoopHitReplay::kHitTemplate[CoopHitReplay::kRecWay], 12);
    CHECK(way_of(std::nullopt) == stand_in);
    CHECK(way_of(std::array<float, 3>{0.0f, 1.0f, 0.0f}) == std::array<float, 3>{0.0f, 1.0f, 0.0f});
}

TEST_CASE("hit replay: a late hit or a gone actor is dropped, nothing written") {
    CoopHitReplay::Replayer r;
    FakeGuest g = WithCopy();
    CoopHitReplay::Hit h;
    h.actor = kActor;
    h.amount = 1;
    r.Add(h, 1000);
    CHECK(r.Run(g, 1000 + CoopHitReplay::kHitLateMs, [](std::uint64_t) { return true; }).empty());
    r.Add(h, 2000);
    CHECK(r.Run(g, 2010, [](std::uint64_t) { return false; }).empty());
    CHECK(r.ReplayedId(kLife) == 0xffffffffu);
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kHitRecord + 0xc) == 0);
    for (int i = 0; i < 70; ++i) r.Add(h, 3000);
    CHECK(r.Waiting() == CoopHitReplay::Replayer::kQueued);
}

TEST_CASE("hit replay (protocol 14): only the other game's hit kind is taken, on the stand-in hit (crash guard)") {
    // Every hit shows on every screen: a bomb's (or arrow's, hammer's ...) kind reaches the damage step, so an
    // enemy that refuses a plain sword hit (King Dodongo unstunned, Gohma's eye) takes it. Nothing else of the
    // other process's record is written (review-pr-d): its pointers and links would crash our game.
    CoopHitReplay::Replayer r;
    FakeGuest g = WithCopy();
    CoopHitReplay::Record rec{};
    for (auto& w : rec) w = 0x71234560;  // pointer-looking words everywhere
    rec[CoopHitReplay::kRecKind] = 0x00090003;  // another attack kind than the sword's
    rec[CoopHitReplay::kRecKind + 1] = 0x10020000;
    rec[10] = 0xabcd;  // a hit-kind parameter: taken
    CoopHitReplay::Hit h;
    h.actor = kActor;
    h.attacker = 0x5000;
    h.amount = 8;
    h.at = {9.0f, 9.0f, 9.0f};
    h.from = {7.0f, 7.0f, 7.0f};
    h.record = rec;
    r.Add(h, 1000);
    const auto written = r.Run(g, 1010, [](std::uint64_t) { return true; });
    REQUIRE(written.size() == 1);
    CHECK(written[0].real);
    const std::uint64_t at = kLife + CoopHitReplay::kHitRecord;
    // Our attacker word, never the other game's: 0x5000 has no handle here, so none (replay-handle-0122).
    CHECK(g.Get<std::uint64_t>(at) == 0);
    CHECK(g.Get<std::uint32_t>(at + 8) == CoopHitReplay::kNoHandleId);
    CHECK(g.Get<std::uint32_t>(at + 0xc) == 1);
    // The stand-in's own attack id (+0x2c4), never an id of ours or the other game's (review-b213-1).
    CHECK(g.Get<std::uint32_t>(kLife + 0x2c4) == CoopHitReplay::kHitTemplate[CoopHitReplay::kRecIdAgain]);
    CHECK(g.Get<std::uint32_t>(kLife + 0x250) == 0x00090003);
    CHECK(g.Get<std::uint32_t>(at + 40) == 0xabcd);
    // Our places, not the record's.
    CHECK(g.Get<float>(kLife + 0x27c + 4) == doctest::Approx(10.0f));
    CHECK(g.Get<float>(kLife + 0x2a0 + 8) == doctest::Approx(7.0f));
    // Every word outside the hit kind is ours or the stand-in's, never the other game's.
    for (std::size_t i = 0; i < rec.size(); ++i) {
        if (i >= CoopHitReplay::kRecKind && i < CoopHitReplay::kRecKindEnd) continue;
        CHECK(g.Get<std::uint32_t>(at + 4 * i) != 0x71234560u);
    }
    // The attack header names the record's kind and the record's own attack id.
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kHitHeader) == 0x00090003);
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kHitHeader + 4) == 0x10020000);
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kHitHeader + 8) ==
          CoopHitReplay::kHitTemplate[CoopHitReplay::kRecIdAgain]);
    CHECK(g.Get<std::int32_t>(kLife + CoopHitReplay::kHitAmount + 4) == 8);
}

TEST_CASE("hit replay (protocol 14): no record: the stand-in sword hit, as before") {
    CoopHitReplay::Replayer r;
    FakeGuest g = WithCopy();
    CoopHitReplay::Hit h;
    h.actor = kActor;
    h.amount = 1;
    h.at = {1.0f, 2.0f, 3.0f};
    r.Add(h, 1000);
    const auto written = r.Run(g, 1010, [](std::uint64_t) { return true; });
    REQUIRE(written.size() == 1);
    CHECK_FALSE(written[0].real);
    CHECK(g.Get<std::uint32_t>(kLife + 0x250) == CoopHitReplay::kHitTemplate[CoopHitReplay::kRecKind]);
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kHitHeader) == 0x00060001);
    CHECK(g.Get<float>(kLife + 0x27c + 4) == doctest::Approx(3.0f));  // the foot + 1
}

TEST_CASE("hit replay (row 177): another player's hit names their seen puppet as the attacker, else our Link") {
    constexpr std::uint64_t link = 0x1000;
    constexpr std::uint64_t puppet = 0x2000;
    CHECK(CoopHitReplay::ReplayAttacker(link, 2, puppet, false) == puppet);
    CHECK(CoopHitReplay::ReplayAttacker(link, 2, puppet, true) == link);  // downed, spectating or away
    CHECK(CoopHitReplay::ReplayAttacker(link, 2, 0, false) == link);      // no seen puppet here (quiet, gone)
    CHECK(CoopHitReplay::ReplayAttacker(link, 0, puppet, false) == link); // the hitter is not known
}

TEST_CASE("hit replay (row 177 review MUST 2): the killing blow keeps our Link as the attacker") {
    constexpr std::uint64_t link = 0x1000;
    constexpr std::uint64_t puppet = 0x2000;
    CHECK(CoopHitReplay::ReplayAttacker(link, 2, puppet, false, true) == link);
    CHECK(CoopHitReplay::ReplayAttacker(link, 2, puppet, false, false) == puppet);
    CHECK(CoopHitReplay::LethalHit(8, 8, 0));    // takes the last of it
    CHECK(CoopHitReplay::LethalHit(8, 12, 0));   // more than is left
    CHECK(CoopHitReplay::LethalHit(-1, 4, 0));   // our life not read: the owner's life after is 0
    CHECK(CoopHitReplay::LethalHit(3, 4, 1));    // our copy is lower than the owner's: it dies here
    CHECK_FALSE(CoopHitReplay::LethalHit(8, 4, 4));
    CHECK_FALSE(CoopHitReplay::LethalHit(-1, 4, 4));
    CHECK_FALSE(CoopHitReplay::LethalHit(8, 0, 0));  // no hurt: not a hit
}

TEST_CASE("hit replay (row 178): a hit on a boss keeps our Link as the attacker, perception on or not") {
    constexpr std::uint64_t link = 0x1000;
    constexpr std::uint64_t puppet = 0x2000;
    CHECK(CoopHitReplay::ReplayAttacker(link, 2, puppet, false, false, true) == link);
    CHECK(CoopHitReplay::ReplayAttacker(link, 2, puppet, false, true, true) == link);
    CHECK(CoopHitReplay::ReplayAttacker(link, 2, puppet, false, false, false) == puppet);  // a plain enemy
}

TEST_CASE("hit replay: the record's +0x240 word is a handle, the attacker is the actor the game's Life step takes") {
    // pvp-attacker-handle (B #213): f_710049d8c0 (c_026.cpp L_710049de68) takes h = [Life+0x240], id = [Life+0x248];
    // the attacker is [h+0x40] only when id != ~0 and [h+0x48] == id, and that actor's state [+0x2c] is not 7..11.
    // Every co-op compare of the raw word with an actor (our Link, a copy's sword, our shots) never matched.
    constexpr std::uint64_t kHandle = 0x4000'0000;
    constexpr std::uint64_t kHitter = 0x5000'0000;
    constexpr std::uint32_t kId = 0xb9;
    FakeGuest g = WithCopy();
    g.Put<std::uint64_t>(kHandle + CoopHitReplay::kHandleActor, kHitter);
    g.Put<std::uint32_t>(kHandle + CoopHitReplay::kHandleId, kId);
    g.Put<std::uint32_t>(kHitter + CoopHitReplay::kAttackerState, 4);  // present
    g.Put<std::uint64_t>(kLife + CoopHitReplay::kHitRecord, kHandle);
    g.Put<std::uint32_t>(kLife + CoopHitReplay::kHitRecord + 8, kId);
    const auto read = [&g](std::uint64_t a, void* out, std::size_t n) { return g.Read(a, out, n); };

    // The raw word is not the hitter (the old compare): the resolved one is.
    CHECK(g.Get<std::uint64_t>(kLife + CoopHitReplay::kHitRecord) != kHitter);
    CHECK(CoopHitReplay::ResolveLifeAttacker(kLife, read) == kHitter);
    CHECK(CoopHitReplay::ResolveAttacker(kHandle, kId, read) == kHitter);
    CoopHitReplay::Record rec{};
    g.Read(kLife + CoopHitReplay::kHitRecord, rec.data(), sizeof rec);
    CHECK(CoopHitReplay::ResolveAttacker(rec, read) == kHitter);

    // The game names no attacker: no handle, no id (~0), a handle that holds another id now (reused), no actor.
    CHECK(CoopHitReplay::ResolveAttacker(0, kId, read) == 0);
    CHECK(CoopHitReplay::ResolveAttacker(kHandle, CoopHitReplay::kNoHandleId, read) == 0);
    CHECK(CoopHitReplay::ResolveAttacker(kHandle, kId + 1, read) == 0);
    CHECK(CoopHitReplay::ResolveLifeAttacker(0, read) == 0);
    // The attacker going away (states 7..11): none; 6 and 12 are kept, as the game's (state - 7) < 5 test.
    for (std::uint32_t state = 6; state <= 12; ++state) {
        g.Put<std::uint32_t>(kHitter + CoopHitReplay::kAttackerState, state);
        CHECK(CoopHitReplay::ResolveAttacker(kHandle, kId, read) == (state >= 7 && state <= 11 ? 0 : kHitter));
    }
    g.Put<std::uint32_t>(kHitter + CoopHitReplay::kAttackerState, 4);
    g.Put<std::uint64_t>(kHandle + CoopHitReplay::kHandleActor, 0);
    CHECK(CoopHitReplay::ResolveAttacker(kHandle, kId, read) == 0);
    // A read that fails: none.
    const auto fails = [](std::uint64_t, void*, std::size_t) { return false; };
    CHECK(CoopHitReplay::ResolveAttacker(kHandle, kId, fails) == 0);
}

TEST_CASE("hit replay (replay-handle-0122): the written attacker is the game's handle of the actor, or none") {
    // The game names an actor in a hit its own way (ActorLink set, f_71002bc440): handle [actor+0x1b0], id
    // [actor+0x18]. Before, Write put the actor itself in +0x240 and our replay id in +0x248: the Life step
    // (L_710049de68) read [actor+0x48] as the id and [actor+0x40] as the attacker, so the puppet was never named
    // (row 177 inert) and a chance match took garbage as an actor.
    constexpr std::uint64_t kPuppet = 0x5000'0000;
    constexpr std::uint64_t kHandle = 0x6000'0000;
    constexpr std::uint32_t kPuppetId = 0x3c7;
    FakeGuest g = WithCopy();
    g.Put<std::uint64_t>(kPuppet + CoopHitReplay::kActorHandle, kHandle);
    g.Put<std::uint32_t>(kPuppet + CoopHitReplay::kActorHandleId, kPuppetId);
    g.Put<std::uint32_t>(kPuppet + CoopHitReplay::kAttackerState, 4);
    g.Put<std::uint64_t>(kHandle + CoopHitReplay::kHandleActor, kPuppet);
    g.Put<std::uint32_t>(kHandle + CoopHitReplay::kHandleId, kPuppetId);
    // A chance match on the old write: the actor's own +0x48 word held our replay id (0x22) and +0x40 garbage.
    g.Put<std::uint32_t>(kPuppet + CoopHitReplay::kHandleId, 0x22);
    g.Put<std::uint64_t>(kPuppet + CoopHitReplay::kHandleActor, 0xdead'beef);
    const auto read = [&g](std::uint64_t a, void* out, std::size_t n) { return g.Read(a, out, n); };

    CoopHitReplay::Replayer r;
    CoopHitReplay::Hit h;
    h.actor = kActor;
    h.attacker = kPuppet;
    h.amount = 2;
    r.Add(h, 1000);
    REQUIRE(r.Run(g, 1010, [](std::uint64_t) { return true; }).size() == 1);
    CHECK(g.Get<std::uint64_t>(kLife + CoopHitReplay::kHitRecord) == kHandle);
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kHitRecord + 8) == kPuppetId);
    CHECK(CoopHitReplay::ResolveLifeAttacker(kLife, read) == kPuppet);  // the game names the puppet
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kHitRecord + 4 * CoopHitReplay::kRecIdAgain) ==
          CoopHitReplay::kHitTemplate[CoopHitReplay::kRecIdAgain]);  // the record's own id, never ours

    // None, so nothing the Life step reads can match: no attacker, no handle yet, a handle that is another
    // actor's now, the actor going away.
    const auto none = [&](std::uint64_t attacker) {
        const CoopHitReplay::Handle n = CoopHitReplay::AttackerHandle(attacker, read);
        return n.handle == 0 && n.id == CoopHitReplay::kNoHandleId;
    };
    CHECK(none(0));
    CHECK_FALSE(none(kPuppet));
    g.Put<std::uint32_t>(kHandle + CoopHitReplay::kHandleId, kPuppetId + 1);
    CHECK(none(kPuppet));
    g.Put<std::uint32_t>(kHandle + CoopHitReplay::kHandleId, kPuppetId);
    g.Put<std::uint32_t>(kPuppet + CoopHitReplay::kAttackerState, 8);
    CHECK(none(kPuppet));
    g.Put<std::uint32_t>(kPuppet + CoopHitReplay::kAttackerState, 4);
    g.Put<std::uint64_t>(kPuppet + CoopHitReplay::kActorHandle, 0);
    CHECK(none(kPuppet));
    r.Add(h, 2000);
    REQUIRE(r.Run(g, 2010, [](std::uint64_t) { return true; }).size() == 1);
    CHECK(g.Get<std::uint64_t>(kLife + CoopHitReplay::kHitRecord) == 0);
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kHitRecord + 8) == CoopHitReplay::kNoHandleId);
    CHECK(CoopHitReplay::ResolveLifeAttacker(kLife, read) == 0);
}

namespace {

// The Life step taking the record that waits (c_026.cpp L_710049db18): it copies the record's +0x250..+0x2d7 to
// Life+0x1b20..+0x1ba7, nothing else per take.
void StepTakes(FakeGuest& g) {
    CoopHitReplay::TakenCopy c{};
    g.Read(kLife + CoopHitReplay::kHitRecord + 4 * CoopHitReplay::kRecKind, c.data(), sizeof c);
    g.Write(kLife + CoopHitReplay::kLifeTakenCopy, c.data(), sizeof c);
}

std::uint32_t Bits(float f) {
    std::uint32_t u = 0;
    std::memcpy(&u, &f, 4);
    return u;
}

constexpr std::uint64_t kFromZ = kLife + CoopHitReplay::kHitRecord + 4 * (CoopHitReplay::kRecFrom + 2);

} // namespace

TEST_CASE("hit replay: our ids live in the Replayer's own table, taken only when the step's copy is our record") {
    // replay-handle-0122 (B #214, review-b213-1): no id of ours goes into the game; the LIFE_STEP hook tells the
    // Replayer whether the step took our record by the step's own copy of the whole record it took (Life+0x1b20..).
    CoopHitReplay::Replayer r;
    FakeGuest g = WithCopy();
    const auto read = [&g](std::uint64_t a, void* out, std::size_t n) { return g.Read(a, out, n); };
    CoopHitReplay::Hit h;
    h.actor = kActor;
    h.amount = 2;
    h.from = {1.0f, 2.0f, 3.5f};
    CHECK(r.StepRan(kLife, CoopHitReplay::TakenCopy{}) == CoopHitReplay::kNoId);  // nothing of ours
    CHECK(r.Print(kLife) == CoopHitReplay::kNoPrint);
    r.Add(h, 1000);
    REQUIRE(r.Run(g, 1010, [](std::uint64_t) { return true; }).size() == 1);
    const std::uint32_t first = r.ReplayedId(kLife);
    CHECK(r.TakenId(kLife) == CoopHitReplay::kNoId);
    CHECK(g.Get<std::uint32_t>(kFromZ) == Bits(3.5f));  // the step's copy (none yet) differs: no nudge
    const auto waiting = CoopHitReplay::ReadWaitingCopy(kLife, read);
    REQUIRE(waiting.has_value());
    CHECK(r.Print(kLife) == CoopHitReplay::Fingerprint(*waiting));
    CHECK(r.Writes(kLife) == 1);

    // A step that did not take it (the record waits: the copy is still the one before).
    auto copy = CoopHitReplay::ReadTakenCopy(kLife, read);
    REQUIRE(copy.has_value());
    CHECK(r.StepRan(kLife, *copy) == CoopHitReplay::kNoId);
    CHECK(r.TakenId(kLife) == CoopHitReplay::kNoId);

    // The step takes it.
    StepTakes(g);
    copy = CoopHitReplay::ReadTakenCopy(kLife, read);
    REQUIRE(copy.has_value());
    CHECK(CoopHitReplay::Fingerprint(*copy) == r.Print(kLife));
    CHECK(r.StepRan(kLife, *copy) == first);
    CHECK(r.TakenId(kLife) == first);
    CHECK(r.StepRan(kLife, *copy) == CoopHitReplay::kNoId);  // (once)

    // A second write: not taken yet (its id is newer than the one taken).
    h.from = {1.0f, 2.0f, 9.5f};
    r.Add(h, 2000);
    REQUIRE(r.Run(g, 2010, [](std::uint64_t) { return true; }).size() == 1);
    const std::uint32_t second = r.ReplayedId(kLife);
    CHECK(second != first);
    CHECK(r.TakenId(kLife) == first);
    CHECK(r.StepRan(kLife, *copy) == CoopHitReplay::kNoId);  // the old copy is the first write's, not this one's
    CHECK(r.Writes(kLife) == 2);
    r.Forget();
    CHECK(r.TakenId(kLife) == CoopHitReplay::kNoId);
    CHECK(r.ReplayedId(kLife) == CoopHitReplay::kNoId);
}

TEST_CASE("hit replay: two identical replays in a row, the second waits a step: taken only when the step takes it") {
    // review-b213-1 nit a: the second write's copy equalled the copy the step kept of the first, so a step that
    // skipped the second (its actor took no hit) fired StepRan for it one step early. Write flips the lowest bit
    // of our own attacker place z only then (Distinguish), so the copy can become ours only by taking this write.
    CoopHitReplay::Replayer r;
    FakeGuest g = WithCopy();
    const auto read = [&g](std::uint64_t a, void* out, std::size_t n) { return g.Read(a, out, n); };
    CoopHitReplay::Hit h;
    h.actor = kActor;
    h.amount = 2;
    h.from = {1.0f, 2.0f, 3.5f};
    const auto write = [&](std::uint64_t now) {
        r.Add(h, now);
        REQUIRE(r.Run(g, now + 10, [](std::uint64_t) { return true; }).size() == 1);
        return r.ReplayedId(kLife);
    };
    const std::uint32_t first = write(1000);
    StepTakes(g);
    REQUIRE(r.StepRan(kLife, *CoopHitReplay::ReadTakenCopy(kLife, read)) == first);

    const std::uint32_t second = write(2000);  // the same hit again
    CHECK(g.Get<std::uint32_t>(kFromZ) == (Bits(3.5f) ^ 1u));  // one ulp of our own z
    CHECK(CoopHitReplay::ReadWaitingCopy(kLife, read) != CoopHitReplay::ReadTakenCopy(kLife, read));
    // A step that skips it: the copy is still the first write's.
    CHECK(r.StepRan(kLife, *CoopHitReplay::ReadTakenCopy(kLife, read)) == CoopHitReplay::kNoId);
    CHECK(r.TakenId(kLife) == first);
    // The step that takes it.
    StepTakes(g);
    CHECK(r.StepRan(kLife, *CoopHitReplay::ReadTakenCopy(kLife, read)) == second);
    CHECK(r.TakenId(kLife) == second);

    // A third, the same hit: the step's copy now holds the nudged one, so this one goes in as it is.
    const std::uint32_t third = write(3000);
    CHECK(g.Get<std::uint32_t>(kFromZ) == Bits(3.5f));
    CHECK(r.StepRan(kLife, *CoopHitReplay::ReadTakenCopy(kLife, read)) == CoopHitReplay::kNoId);
    StepTakes(g);
    CHECK(r.StepRan(kLife, *CoopHitReplay::ReadTakenCopy(kLife, read)) == third);
}

TEST_CASE("hit replay: Distinguish flips our z bit only when the write equals the step's copy") {
    CoopHitReplay::Record rec = CoopHitReplay::kHitTemplate;
    const std::uint32_t z = rec[CoopHitReplay::kRecFrom + 2];
    CHECK_FALSE(CoopHitReplay::Distinguish(rec, std::nullopt));  // (not read: left as it is)
    CoopHitReplay::TakenCopy other = CoopHitReplay::CopyOf(rec);
    other[0] ^= 1u;
    CHECK_FALSE(CoopHitReplay::Distinguish(rec, other));
    CHECK(rec[CoopHitReplay::kRecFrom + 2] == z);
    const CoopHitReplay::TakenCopy same = CoopHitReplay::CopyOf(rec);
    CHECK(CoopHitReplay::Distinguish(rec, same));
    CHECK(rec[CoopHitReplay::kRecFrom + 2] == (z ^ 1u));
    CHECK(CoopHitReplay::CopyOf(rec) != same);
    // Only that one word changed.
    for (std::size_t i = 0; i < rec.size(); ++i) {
        if (i != CoopHitReplay::kRecFrom + 2) CHECK(rec[i] == CoopHitReplay::kHitTemplate[i]);
    }
    // B #214: a non-finite z is never flipped (inf's LSB flipped is a NaN).
    for (const std::uint32_t bad : {0x7f800000u, 0xff800000u, 0x7fc00000u}) {
        CoopHitReplay::Record odd = CoopHitReplay::kHitTemplate;
        odd[CoopHitReplay::kRecFrom + 2] = bad;
        CHECK_FALSE(CoopHitReplay::Distinguish(odd, CoopHitReplay::CopyOf(odd)));
        CHECK(odd[CoopHitReplay::kRecFrom + 2] == bad);
    }
}

TEST_CASE("hit replay: what a Life took since a walker's last look (MovesSince)") {
    using CoopHitReplay::Fingerprint;
    using CoopHitReplay::kNoId;
    using CoopHitReplay::MovesSince;
    using CoopHitReplay::StepLook;
    using CoopHitReplay::TakenCopy;
    const TakenCopy a = CoopHitReplay::CopyOf(CoopHitReplay::kHitTemplate);
    TakenCopy b = a;
    b[CoopHitReplay::kRecIdAgain - CoopHitReplay::kRecKind] = 0x41;  // another attack
    TakenCopy ours = a;
    ours[CoopHitReplay::kRecFrom + 2 - CoopHitReplay::kRecKind] ^= 0x400u;  // our replay's copy
    const std::uint64_t pa = Fingerprint(a);
    const std::uint64_t pb = Fingerprint(b);
    const std::uint64_t kOurs = Fingerprint(ours);
    CHECK(pa != pb);
    CHECK(pa != kOurs);
    // Nothing moved.
    auto m = MovesSince(StepLook{pa, kNoId}, StepLook{pa, kNoId}, kOurs);
    CHECK_FALSE(m.replay);
    CHECK_FALSE(m.own);
    // Our game's own hit: a new copy, no replay taken.
    m = MovesSince(StepLook{pa, kNoId}, StepLook{pb, kNoId}, kOurs);
    CHECK_FALSE(m.replay);
    CHECK(m.own);
    // Our replay taken: its copy now, our taken id moved.
    m = MovesSince(StepLook{pb, kNoId}, StepLook{kOurs, 0x1000}, kOurs);
    CHECK(m.replay);
    CHECK_FALSE(m.own);
    // A second replay of ours with the same copy (Write made it differ from the step's copy when written).
    m = MovesSince(StepLook{kOurs, 0x1000}, StepLook{kOurs, 0x1001}, kOurs);
    CHECK(m.replay);
    CHECK_FALSE(m.own);
    // Our replay, then our game's own hit in the same span: both.
    m = MovesSince(StepLook{pb, 0x1000}, StepLook{pa, 0x1001}, kOurs);
    CHECK(m.replay);
    CHECK(m.own);
}

TEST_CASE("hit replay: a hit reusing its attack id (contact damage) is a new take when its places moved") {
    // review-b213-1 nit b: walkers watched only the attack id (+0x2c4, copied to +0x1b94); contact damage keeps
    // one id, so its second hit showed nothing. The whole copy differs: the hit place and the attacker's place.
    using CoopHitReplay::kNoId;
    using CoopHitReplay::StepLook;
    const CoopHitReplay::TakenCopy first = CoopHitReplay::CopyOf(CoopHitReplay::kHitTemplate);
    CoopHitReplay::TakenCopy again = first;
    std::memcpy(&again[CoopHitReplay::kRecPlace - CoopHitReplay::kRecKind], "\x00\x00\x80\x3f", 4);  // hit place x 1.0
    REQUIRE(again[CoopHitReplay::kRecIdAgain - CoopHitReplay::kRecKind] ==
            first[CoopHitReplay::kRecIdAgain - CoopHitReplay::kRecKind]);  // the same attack id
    const auto m = CoopHitReplay::MovesSince(StepLook{CoopHitReplay::Fingerprint(first), kNoId},
                                             StepLook{CoopHitReplay::Fingerprint(again), kNoId},
                                             CoopHitReplay::kNoPrint);
    CHECK(m.own);
    CHECK_FALSE(m.replay);
}

TEST_CASE("hit replay (fix-king-dodongo-roll-hits-0152): a taken hit's record is what the step took, not the reset waiting one") {
    // Phantom Ganon, owner rc-0152-4, game A lines 10228 and 10230: the arrow our game took, then the waiting record the
    // game had reset a moment later. Read from there, his owner's game replayed a plain slash.
    using namespace CoopHitReplay;
    Record arrow = kHitTemplate;
    arrow[kRecKind] = 0;
    arrow[kRecKind + 1] = 0;
    arrow[kRecStrength] = 0x03010106u;
    const TakenCopy taken = CopyOf(arrow);
    Record reset = arrow;
    reset[kRecStrength] = 0x03010000u;
    reset[kRecHandleId] = kNoHandleId;
    CHECK(WithHitKind(reset)[kRecStrength] == 0x03010102u);  // (a plain slash: what went wrong)

    const Record read = TakenRecord(reset, taken);
    CHECK(read[kRecStrength] == 0x03010106u);
    CHECK(WithHitKind(read)[kRecStrength] == 0x03010106u);
    CHECK(CopyOf(read) == taken);
    CHECK(read[kRecHandleId] == kNoHandleId);  // (its attacker words are not in the step's copy: left as they are)
    CHECK(TakenRecord(arrow, taken) == arrow);
    CHECK(TakenRecord(reset, std::nullopt) == reset);  // (not readable: as before)
}

TEST_CASE("hit replay (pvp-knockdown): a replay carries the attack's strength, a finisher or a spin is not a plain slash") {
    using CoopHitReplay::ReplayStrength;
    const std::uint32_t plain = CoopHitReplay::kHitTemplate[CoopHitReplay::kRecStrength];
    CHECK(plain == 0x03010102u);                        // the game's own word for CutS1 (owner f2ec4a382 U2 lines)
    CHECK(ReplayStrength(0) == plain);                  // none came (an older sender, the stand-in hit)
    CHECK(ReplayStrength(0x03010102u) == 0x03010102u);  // a plain slash
    CHECK(ReplayStrength(0x03010302u) == 0x03010302u);  // CutS3, the finisher: DamageIntensity Strong
    CHECK(ReplayStrength(0x03020302u) == 0x03020302u);  // the spin: Strong, KnockbackIntensity Strong
    CHECK(ReplayStrength(0x03010103u) == 0x03010103u);  // a seed
    // A record the game made with no attack in it: a plain hit with its own knock-back.
    CHECK(ReplayStrength(0x03010000u) == 0x03010102u);
    CHECK(ReplayStrength(0x03020000u) == 0x03020102u);
    // A byte that is no enum value keeps the plain slash's (a guard on a foreign word).
    CHECK(ReplayStrength(0x71234560u) == 0x03010102u);
    CHECK(ReplayStrength(0xff02ff10u) == 0x03020102u);

    // Written at the record's +0x2d0, with or without the other game's record; nothing else moves.
    for (const bool with_record : {false, true}) {
        CoopHitReplay::Replayer r;
        FakeGuest g = WithCopy();
        CoopHitReplay::Hit h;
        h.actor = kActor;
        h.amount = 1;
        h.at = {1.0f, 2.0f, 3.0f};
        h.from = {4.0f, 5.0f, 6.0f};
        if (with_record) {
            CoopHitReplay::Record rec{};
            rec[CoopHitReplay::kRecKind] = 0x80060010;  // the spin's kind words
            rec[CoopHitReplay::kRecKind + 1] = 0x40000111;
            rec[CoopHitReplay::kRecStrength] = 0x71234560;  // the other record's own word there is never taken
            h.record = rec;
        }
        h.strength = 0x03020302;
        r.Add(h, 1000);
        REQUIRE(r.Run(g, 1010, [](std::uint64_t) { return true; }).size() == 1);
        CHECK(g.Get<std::uint32_t>(kLife + 0x2d0) == 0x03020302u);
        const std::uint64_t at = kLife + CoopHitReplay::kHitRecord;
        for (std::size_t i = CoopHitReplay::kRecFrom + 3; i < CoopHitReplay::kHitTemplate.size(); ++i) {
            if (i == CoopHitReplay::kRecStrength) continue;
            CHECK(g.Get<std::uint32_t>(at + 4 * i) == CoopHitReplay::kHitTemplate[i]);
        }
    }
    // Protocol 14 (an enemy's copy): the other game's whole record came, its strength word is taken (enum bytes only).
    for (const auto& [theirs, want] : {std::pair<std::uint32_t, std::uint32_t>{0x03020302u, 0x03020302u},
                                       {0x03010302u, 0x03010302u}, {0x71234560u, plain}, {0u, plain}}) {
        CoopHitReplay::Replayer r;
        FakeGuest g = WithCopy();
        CoopHitReplay::Record rec = CoopHitReplay::kHitTemplate;
        rec[CoopHitReplay::kRecStrength] = theirs;
        CHECK(CoopHitReplay::WithHitKind(rec)[CoopHitReplay::kRecStrength] == want);
        CoopHitReplay::Hit h;
        h.actor = kActor;
        h.amount = 1;
        h.record = rec;
        r.Add(h, 1000);
        REQUIRE(r.Run(g, 1010, [](std::uint64_t) { return true; }).size() == 1);
        CHECK(g.Get<std::uint32_t>(kLife + 0x2d0) == want);
    }
    // No strength: the template's word, as before.
    CoopHitReplay::Replayer r;
    FakeGuest g = WithCopy();
    CoopHitReplay::Hit h;
    h.actor = kActor;
    h.amount = 1;
    r.Add(h, 1000);
    REQUIRE(r.Run(g, 1010, [](std::uint64_t) { return true; }).size() == 1);
    CHECK(g.Get<std::uint32_t>(kLife + 0x2d0) == plain);
}

TEST_CASE("hit replay (B-OPEN): a hit through the guard sets the Life's bit 6 for one frame, never one the game set") {
    CoopHitReplay::Replayer r;
    FakeGuest g = WithCopy();
    const auto all = [](std::uint64_t) { return true; };
    g.Put<std::uint32_t>(kLife + CoopHitReplay::kLifeFlags, 0x5);
    CoopHitReplay::Hit h;
    h.actor = kActor;
    h.amount = 2;
    h.through_guard = true;
    r.Add(h, 1000);
    CHECK(r.Run(g, 1010, all).size() == 1);
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kLifeFlags) == 0x45);
    CHECK(r.Opened() == 1);
    CHECK(r.IsOpened(kLife));  // a guard read now masks it (ReadHitGuard)
    CHECK(r.Run(g, 1030, all).empty());  // the next frame: its step ran, the bit goes
    CHECK_FALSE(r.IsOpened(kLife));
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kLifeFlags) == 0x5);
    CHECK(r.Opened() == 0);
    // The game's own bit 6: left set.
    g.Put<std::uint32_t>(kLife + CoopHitReplay::kLifeFlags, 0x45);
    r.Add(h, 1040);
    r.Run(g, 1050, all);
    r.Run(g, 1070, all);
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kLifeFlags) == 0x45);
    // A plain hit never touches it; a gone actor is never written to.
    g.Put<std::uint32_t>(kLife + CoopHitReplay::kLifeFlags, 0x5);
    h.through_guard = false;
    r.Add(h, 1080);
    r.Run(g, 1090, all);
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kLifeFlags) == 0x5);
    h.through_guard = true;
    r.Add(h, 1100);
    r.Run(g, 1110, all);
    r.Run(g, 1130, [](std::uint64_t) { return false; });
    CHECK(g.Get<std::uint32_t>(kLife + CoopHitReplay::kLifeFlags) == 0x45);  // (its memory is not ours to clear)
    CHECK(r.Opened() == 0);
}

// fix-boss-core-hookshot-0152: another player's hookshot on our boss reaches its AI as a hookshot's, listed one step.
TEST_CASE("hit replay: a hookshot's replay keeps its type and is a listed hit for the step that takes it") {
    using namespace CoopHitReplay;
    Record theirs = kHitTemplate;
    CHECK_FALSE(IsHookshot(theirs));
    theirs[kRecTypes] = 1u << kTypeHookshot;
    CHECK(IsHookshot(theirs));
    for (const bool hookshot : {true, false}) {
        CAPTURE(hookshot);
        FakeGuest g = WithCopy();
        const auto read = [&g](std::uint64_t a, void* out, std::size_t n) { return g.Read(a, out, n); };
        const auto put = [&g](std::uint64_t a, const void* in, std::size_t n) { return g.Write(a, in, n); };
        Replayer r;
        Hit h;
        h.actor = kActor;
        h.record = theirs;
        h.hookshot = hookshot;
        r.Add(h, 100);
        REQUIRE(r.Run(g, 101, [](std::uint64_t) { return true; }).size() == 1);
        CHECK((g.Get<std::uint32_t>(kLife + kHitRecord + 4 * kRecTypes) == 1u << kTypeHookshot) == hookshot);
        CHECK(((g.Get<std::uint32_t>(kLife + kHitRecord + 4 * kRecStrength) & 0xffu) == kTypeHookshot) == hookshot);
        CHECK_FALSE(r.StepList(kLife, kNoId, read, put));  // not taken yet
        const TakenCopy copy = *ReadWaitingCopy(kLife, read);
        const std::uint32_t taken = r.StepRan(kLife, copy);
        REQUIRE(taken != kNoId);
        CHECK(r.StepList(kLife, taken, read, put) == hookshot);
        CHECK(g.Get<std::int32_t>(kLife + kLifeListCount) == (hookshot ? 1 : 0));
        CHECK_FALSE(r.StepList(kLife, kNoId, read, put));  // the next step: as it was
        CHECK(g.Get<std::int32_t>(kLife + kLifeListCount) == 0);
        // A hit of the game's own listed there is left alone.
        g.Put<std::int32_t>(kLife + kLifeListCount, 2);
        r.Add(h, 200);
        REQUIRE(r.Run(g, 201, [](std::uint64_t) { return true; }).size() == 1);
        const std::uint32_t again = r.StepRan(kLife, *ReadWaitingCopy(kLife, read));
        REQUIRE(again != kNoId);
        CHECK_FALSE(r.StepList(kLife, again, read, put));
        CHECK(g.Get<std::int32_t>(kLife + kLifeListCount) == 2);
    }
}
