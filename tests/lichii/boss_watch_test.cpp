// SPDX-License-Identifier: GPL-3.0-or-later
// bsc-watch (design-boss-sync-complete phase 1): the boss watch's rules (coop_boss_watch.h).
#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "coop_boss_watch.h"

using CoopBossWatch::kDriftUs;
using CoopBossWatch::kEventAfterUs;
using CoopBossWatch::kGraceUs;
using CoopBossWatch::kSayEveryUs;
using CoopBossWatch::Read;
using CoopBossWatch::Watch;

namespace {

constexpr std::uint64_t kStepUs = 100'000;  // a walk every 0.1 s
constexpr std::uint64_t kAddr = 0x1000;

// A copy of player 1's Gohma that matches its owner in every kind.
Read Same(bool copy = true) {
    Read r;
    r.key = kAddr;
    r.actor = "Enemy_DungeonBoss_Gohma";
    r.owner = copy ? 1 : 2;
    r.copy = copy;
    r.anim_ours = r.anim_owner = std::string("Walk");
    r.verb_ours = r.verb_owner = 3;
    r.life_ours = r.life_owner = 40;
    r.parts_ours = r.parts_owner = 2;
    return r;
}

// Steps from `from` to `to` (exclusive) with the same read; all lines.
std::vector<std::string> Run(Watch& w, std::uint64_t from, std::uint64_t to, const Read& r, bool event = false) {
    std::vector<std::string> all;
    for (std::uint64_t t = from; t < to; t += kStepUs) {
        auto lines = w.Step(t, event, std::vector<Read>{r});
        all.insert(all.end(), lines.begin(), lines.end());
    }
    return all;
}

std::size_t Count(const std::vector<std::string>& lines, const std::string& part) {
    std::size_t n = 0;
    for (const auto& l : lines) n += l.find(part) != std::string::npos ? 1 : 0;
    return n;
}

constexpr std::uint64_t kStart = 1'000'000'000;
constexpr std::uint64_t kWatching = kStart + kGraceUs;  // the grace is over

} // namespace

TEST_CASE("boss watch: a boss of ours (solo, or we run the fight) gets no tally and no line") {
    Watch w;
    Read r = Same(false);
    r.life_ours = 10;  // even a difference (it cannot be one: ours is the owner's) says nothing
    CHECK(Run(w, kStart, kStart + 20'000'000, r).empty());
    CHECK(w.Watched() == 0);
    CHECK(w.Step(kStart + 20'000'000, false, {}).empty());  // gone: no end line either
}

TEST_CASE("boss watch: a copy that follows its owner prints only the end line, all counts 0") {
    Watch w;
    CHECK(Run(w, kStart, kStart + 20'000'000, Same()).empty());
    Read dead = Same();
    dead.dead = true;
    const auto lines = w.Step(kStart + 20'000'000, false, std::vector<Read>{dead});
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "boss watch: Enemy_DungeonBoss_Gohma end died: drifts anim=0 verb=0 life=0 parts=0 worst=none 0 ms");
    CHECK(w.Watched() == 0);
}

TEST_CASE("boss watch: a difference shorter than the drift time (lag) is silent") {
    Watch w;
    Run(w, kStart, kWatching, Same());
    Read late = Same();
    late.anim_ours = std::string("Attack");
    late.life_ours = 38;
    // 1.4 s of difference, then the copy catches up; again and again.
    std::vector<std::string> lines;
    for (std::uint64_t t = kWatching; t < kWatching + 30'000'000; t += 3'000'000) {
        auto a = Run(w, t, t + kDriftUs - kStepUs, late);
        auto b = Run(w, t + kDriftUs - kStepUs, t + 3'000'000, Same());
        lines.insert(lines.end(), a.begin(), a.end());
        lines.insert(lines.end(), b.begin(), b.end());
    }
    CHECK(lines.empty());
}

TEST_CASE("boss watch: each kind's drift prints once, and the end line counts it") {
    const char* kinds[] = {"anim", "verb", "life", "parts"};
    for (int k = 0; k < 4; ++k) {
        CAPTURE(kinds[k]);
        Watch w;
        Run(w, kStart, kWatching, Same());
        Read off = Same();
        switch (k) {
        case 0: off.anim_ours = std::string("Wait"); break;
        case 1: off.verb_ours = 7; break;
        case 2: off.life_ours = 1; break;
        case 3: off.parts_ours = 1; break;
        }
        const auto lines = Run(w, kWatching, kWatching + 5'000'000, off);  // one unbroken 5 s run
        REQUIRE(lines.size() == 1);
        CHECK(lines[0].find(std::string("boss watch: Enemy_DungeonBoss_Gohma drift ") + kinds[k] + " ours=") == 0);
        CHECK(lines[0].find(" 1500 ms") != std::string::npos);
        const auto end = w.Step(kWatching + 5'000'000, false, {});
        REQUIRE(end.size() == 1);
        CHECK(end[0].find("end left: ") != std::string::npos);
        CHECK(end[0].find(std::string(kinds[k]) + "=1") != std::string::npos);
        CHECK(end[0].find(std::string("worst=") + kinds[k] + " 4900 ms") != std::string::npos);
    }
}

TEST_CASE("boss watch: the drift line names both values") {
    Watch w;
    Run(w, kStart, kWatching, Same());
    Read off = Same();
    off.anim_ours = std::string("Wait");
    off.anim_owner = std::string("Attack_Claw");
    const auto lines = Run(w, kWatching, kWatching + 2'000'000, off);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "boss watch: Enemy_DungeonBoss_Gohma drift anim ours=Wait owner=Attack_Claw 1500 ms");
}

TEST_CASE("boss watch: a kind prints at most once per 10 s, every drift is still counted") {
    Watch w;
    Run(w, kStart, kWatching, Same());
    Read off = Same();
    off.verb_ours = 9;
    std::vector<std::string> lines;
    std::uint64_t t = kWatching;
    for (int i = 0; i < 3; ++i) {  // three drifts 3 s apart
        auto a = Run(w, t, t + 2'000'000, off);
        auto b = Run(w, t + 2'000'000, t + 3'000'000, Same());
        lines.insert(lines.end(), a.begin(), a.end());
        lines.insert(lines.end(), b.begin(), b.end());
        t += 3'000'000;
    }
    CHECK(Count(lines, "drift verb") == 1);
    auto later = Run(w, t + kSayEveryUs, t + kSayEveryUs + 2'000'000, off);  // past 10 s: said again
    CHECK(Count(later, "drift verb") == 1);
    const auto end = w.Step(t + kSayEveryUs + 2'000'000, false, {});
    REQUIRE(end.size() == 1);
    CHECK(end[0].find("verb=4") != std::string::npos);
}

TEST_CASE("boss watch: silent in an event and 2 s after, our Link's event too") {
    for (const bool ours : {false, true}) {
        CAPTURE(ours);
        Watch w;
        Run(w, kStart, kWatching, Same());
        Read off = Same();
        off.anim_ours = std::string("Demo_Intro");
        Read in_event = off;
        in_event.event = !ours;
        CHECK(Run(w, kWatching, kWatching + 10'000'000, in_event, ours).empty());
        // After the event: still different, but the 2 s after it and then 1.5 s of run before a line.
        const std::uint64_t after = kWatching + 10'000'000;
        CHECK(Run(w, after, after + kEventAfterUs + kDriftUs - kStepUs, off).empty());
        CHECK(Count(Run(w, after + kEventAfterUs + kDriftUs - kStepUs, after + kEventAfterUs + kDriftUs + kStepUs, off),
                    "drift anim") == 1);
    }
}

TEST_CASE("boss watch: a new copy and a hand-over get 3 s of grace") {
    Watch w;
    Read off = Same();
    off.life_ours = 5;
    CHECK(Run(w, kStart, kStart + kGraceUs + kDriftUs - kStepUs, off).empty());  // grace, then a run under 1.5 s
    CHECK(Count(Run(w, kStart + kGraceUs + kDriftUs - kStepUs, kStart + kGraceUs + kDriftUs + kStepUs, off),
                "drift life") == 1);
    // Handed to player 3: grace again (its first samples).
    Read other = off;
    other.owner = 3;
    const std::uint64_t t = kStart + 10'000'000;
    CHECK(Run(w, t, t + kGraceUs, other).empty());
    // Handed to us for a while, then back: the tally waits, then grace again; still one tally, one end line.
    Read ours = off;
    ours.copy = false;
    ours.owner = 2;
    CHECK(Run(w, t + 5'000'000, t + 8'000'000, ours).empty());
    CHECK(w.Watched() == 1);
    CHECK(Run(w, t + 8'000'000, t + 8'000'000 + kGraceUs, off).empty());
    Read dead = off;
    dead.dead = true;
    const auto end = w.Step(t + 20'000'000, false, std::vector<Read>{dead});
    REQUIRE(end.size() == 1);
    CHECK(end[0].find("end died: drifts anim=0 verb=0 life=1 parts=0") != std::string::npos);
}

TEST_CASE("boss watch: values not read on one side are no drift") {
    Watch w;
    Read r = Same();
    r.verb_ours.reset();
    r.life_owner.reset();
    r.parts_ours.reset();
    r.parts_owner.reset();
    r.anim_owner.reset();
    r.anim_ours = std::string("x");
    CHECK(Run(w, kStart, kStart + 20'000'000, r).empty());
}

TEST_CASE("boss watch: a dead copy first seen gets no tally, and a scene change ends every tally as left") {
    Watch w;
    Read dead = Same();
    dead.dead = true;
    CHECK(w.Step(kStart, false, std::vector<Read>{dead}).empty());
    CHECK(w.Watched() == 0);
    Read a = Same();
    Read b = Same();
    b.key = kAddr + 8;
    b.actor = "Enemy_DungeonBoss_Gohma_Egg";
    CHECK(w.Step(kStart, false, std::vector<Read>{a, b}).empty());
    const auto lines = w.Step(kStart + kStepUs, false, {});
    CHECK(lines.size() == 2);
    CHECK(Count(lines, "end left") == 2);
    CHECK(w.Watched() == 0);
}

TEST_CASE("boss watch: Forget drops every tally without a line") {
    Watch w;
    Run(w, kStart, kStart + kStepUs, Same());
    CHECK(w.Watched() == 1);
    w.Forget();
    CHECK(w.Step(kStart + 2 * kStepUs, false, {}).empty());
}

TEST_CASE("bsc-scenes-ledger: the end line says our intro, outro and beaten, a death's line waits for them") {
    using CoopBossWatch::kSceneWaitUs;
    using CoopBossWatch::Scenes;
    Watch w;
    Read r = Same();
    r.fight = 0;  // Gohma's fight
    std::vector<Scenes> scenes(13);
    scenes[0].intro = true;
    for (std::uint64_t t = kStart; t < kWatching + 1'000'000; t += kStepUs) {
        CHECK(w.Step(t, false, std::vector<Read>{r}, scenes).empty());
    }
    Read dead = r;
    dead.dead = true;
    std::uint64_t t = kWatching + 1'000'000;
    CHECK(w.Step(t, false, std::vector<Read>{dead}, scenes).empty());  // died: waits for our death event
    CHECK(w.Watched() == 1);
    CHECK(w.Step(t += kStepUs, false, {}, scenes).empty());             // gone from the walk: still waits
    scenes[0].outro = true;
    CHECK(w.Step(t += kStepUs, false, {}, scenes).empty());             // our fight's end not yet
    scenes[0].outro = false;                                             // (seen once: stays yes)
    scenes[0].beaten = true;
    const auto lines = w.Step(t += kStepUs, false, {}, scenes);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "boss watch: Enemy_DungeonBoss_Gohma end died: drifts anim=0 verb=0 life=0 parts=0 worst=none "
                      "0 ms intro=yes outro=yes beaten=yes");
    CHECK(w.Watched() == 0);
    SUBCASE("never played here: the line after kSceneWaitUs, with no") {
        Watch v;
        Read d = r;
        std::vector<Scenes> none(13);
        CHECK(v.Step(kStart, false, std::vector<Read>{d}, none).empty());
        d.dead = true;
        CHECK(v.Step(kStart + kStepUs, false, std::vector<Read>{d}, none).empty());
        CHECK(v.Step(kStart + kSceneWaitUs, false, {}, none).empty());
        const auto late = v.Step(kStart + kStepUs + kSceneWaitUs, false, {}, none);
        REQUIRE(late.size() == 1);
        CHECK(Count(late, "end died:") == 1);
        CHECK(Count(late, "intro=no outro=no beaten=no") == 1);
    }
    SUBCASE("no fight known (or no scenes given): as before, at once and no fields") {
        Watch v;
        Read d = Same();
        CHECK(v.Step(kStart, false, std::vector<Read>{d}, scenes).empty());
        d.dead = true;
        const auto now = v.Step(kStart + kStepUs, false, std::vector<Read>{d}, scenes);
        REQUIRE(now.size() == 1);
        CHECK(Count(now, "intro=") == 0);
    }
    SUBCASE("left alive: the fields as seen") {
        Watch v;
        std::vector<Scenes> s(13);
        s[0].intro = true;
        CHECK(v.Step(kStart, false, std::vector<Read>{r}, s).empty());
        const auto left = v.Step(kStart + kStepUs, false, {}, s);
        REQUIRE(left.size() == 1);
        CHECK(Count(left, "end left:") == 1);
        CHECK(Count(left, "intro=yes outro=no beaten=no") == 1);
    }
}

// ---- design-boss-target-steer-0142 phase 0: the boss aim watch ----

namespace {

using CoopBossWatch::AimBody;
using CoopBossWatch::AimContact;
using CoopBossWatch::AimRead;
using CoopBossWatch::AimWatch;
using CoopBossWatch::AimWho;

constexpr std::uint64_t kBoss = 0x5000;
constexpr std::uint64_t kLink = 0x6000;
constexpr std::uint64_t kCopy2 = 0x7000;    // player 2's real-Player copy
constexpr std::uint64_t kPuppet3 = 0x8000;  // player 3's pack puppet

const std::vector<AimBody> kBodies{{kCopy2, 0xa2, 2, true}, {kPuppet3, 0xa3, 3, false}};

AimRead Slot(std::uint64_t target, float since_set) {
    AimRead r;
    r.key = kBoss;
    r.actor = "Enemy_DungeonBoss_Gohma";
    r.kind = 2;
    r.target = target;
    r.since_set = since_set;
    r.who = CoopBossWatch::Classify(target, kLink, kBodies, &r.player);
    return r;
}

bool Has(const std::vector<std::string>& lines, const std::string& part) {
    for (const auto& l : lines) {
        if (l.find(part) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("boss aim: slot 0's actor is classified as ours, a real-Player copy, a puppet, other or none") {
    std::uint8_t p = 9;
    CHECK(CoopBossWatch::Classify(0, kLink, kBodies, &p) == AimWho::none);
    CHECK(p == 0);
    CHECK(CoopBossWatch::Classify(kLink, kLink, kBodies, &p) == AimWho::ours);
    CHECK(CoopBossWatch::Classify(kCopy2, kLink, kBodies, &p) == AimWho::copy);
    CHECK(p == 2);
    CHECK(CoopBossWatch::Classify(kPuppet3, kLink, kBodies, &p) == AimWho::puppet);
    CHECK(p == 3);
    CHECK(CoopBossWatch::Classify(0x9999, kLink, kBodies, &p) == AimWho::other);
    CHECK(CoopBossWatch::Classify(kLink, 0, kBodies, &p) == AimWho::other);  // our Link not known
}

TEST_CASE("boss aim: one line a second with the changes and re-sets of that second, an end line when it leaves") {
    AimWatch w;
    std::vector<std::string> all;
    const auto step = [&](std::uint64_t t, const AimRead& r) {
        const std::vector<AimRead> reads{r};
        for (auto& l : w.Step(t, reads, {})) all.push_back(l);
    };
    // 0.0-0.5 s: our Link, set once at the start and the timer running on
    for (int i = 0; i < 30; ++i) step(i * 16'667ull, Slot(kLink, 10.0f + i));
    CHECK(all.empty());
    // 0.5 s: the AI turns to player 2's copy (a change and a set), 0.75 s: set again on the same copy (a set)
    for (int i = 30; i < 45; ++i) step(i * 16'667ull, Slot(kCopy2, float(i - 30)));
    for (int i = 45; i < 61; ++i) step(i * 16'667ull, Slot(kCopy2, float(i - 45)));
    REQUIRE(all.size() == 1);
    CHECK(Has(all, "boss aim: Enemy_DungeonBoss_Gohma slot0=copy P2 (0x7000) kind=2"));
    CHECK(Has(all, "last 1 s: changes=1 sets=2 hits=0"));
    // leaves our owned list: the end line, with the frames by who
    all.clear();
    for (auto& l : w.Step(2'000'000, {}, {})) all.push_back(l);
    REQUIRE(all.size() == 1);
    CHECK(Has(all, "boss aim: Enemy_DungeonBoss_Gohma end:"));
    CHECK(Has(all, "ours=30 copy=31"));
    CHECK(Has(all, "actor changes=1 sets=2"));
    CHECK(w.Watched() == 0);
}

TEST_CASE("boss aim: a boss's hits on other players' bodies are said and summed per player (N2)") {
    AimWatch w;
    const std::vector<AimRead> reads{Slot(kCopy2, 1.0f)};
    w.Step(0, reads, {});
    const std::vector<AimContact> hits{{kBoss, 2, true, 4}, {kBoss, 3, false, 0}, {0x1234, 2, true, 4}};
    const auto lines = w.Step(16'667, reads, hits);
    CHECK(Has(lines, "hit P2's real-Player copy (sum 4; 1 hits so far) (N2)"));
    CHECK(Has(lines, "hit P3's pack puppet (sum 0; 2 hits so far) (N2)"));
    CHECK(lines.size() == 2);  // the hit of an actor that is no watched boss is not ours to say
    const auto end = w.Step(100'000, {}, {});
    REQUIRE(end.size() == 1);
    CHECK(Has(end, "hits on real-Player copies P2:1, on puppets P3:1"));
}

TEST_CASE("boss aim: the Life step's table holds only published bodies, only with a boss, notes a hit once") {
    CoopBossWatch::AimContacts c;
    CHECK_FALSE(c.Holds(0xa2));  // nothing published (solo)
    const std::vector<std::uint64_t> bosses{kBoss};
    c.Publish(kBodies, {});
    CHECK_FALSE(c.Holds(0xa2));  // bodies but no boss of ours
    c.Publish(kBodies, bosses);
    CHECK(c.Holds(0xa2));
    CHECK(c.Holds(0xa3));
    CHECK_FALSE(c.Holds(0xa4));
    c.Note(0xa2, 11, kBoss, 4);
    c.Note(0xa2, 11, kBoss, 4);    // the same record again: once
    c.Note(0xa2, 12, 0x9999, 4);   // not a boss of ours
    c.Note(0xa3, 13, kBoss, 0);
    const auto got = c.Take();
    REQUIRE(got.size() == 2);
    CHECK(got[0].player == 2);
    CHECK(got[0].real);
    CHECK(got[0].sum == 4);
    CHECK(got[1].player == 3);
    CHECK_FALSE(got[1].real);
    CHECK(c.Take().empty());
    c.Publish({}, {});
    CHECK_FALSE(c.Holds(0xa2));
}
