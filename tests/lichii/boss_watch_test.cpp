// SPDX-License-Identifier: GPL-3.0-or-later
// bsc-watch (design-boss-sync-complete phase 1): the boss watch's rules (coop_boss_watch.h).
#include <doctest/doctest.h>

#include <cstring>
#include <map>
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
    Watch w{true};
    Read r = Same(false);
    r.life_ours = 10;  // even a difference (it cannot be one: ours is the owner's) says nothing
    CHECK(Run(w, kStart, kStart + 20'000'000, r).empty());
    CHECK(w.Watched() == 0);
    CHECK(w.Step(kStart + 20'000'000, false, {}).empty());  // gone: no end line either
}

TEST_CASE("boss watch: a copy that follows its owner prints only the end line, all counts 0") {
    Watch w{true};
    CHECK(Run(w, kStart, kStart + 20'000'000, Same()).empty());
    Read dead = Same();
    dead.dead = true;
    const auto lines = w.Step(kStart + 20'000'000, false, std::vector<Read>{dead});
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "boss watch: Enemy_DungeonBoss_Gohma end died: drifts anim=0 verb=0 life=0 parts=0 worst=none 0 ms");
    CHECK(w.Watched() == 0);
}

TEST_CASE("boss watch: a difference shorter than the drift time (lag) is silent") {
    Watch w{true};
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
        Watch w{true};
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
    Watch w{true};
    Run(w, kStart, kWatching, Same());
    Read off = Same();
    off.anim_ours = std::string("Wait");
    off.anim_owner = std::string("Attack_Claw");
    const auto lines = Run(w, kWatching, kWatching + 2'000'000, off);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "boss watch: Enemy_DungeonBoss_Gohma drift anim ours=Wait owner=Attack_Claw 1500 ms");
}

TEST_CASE("boss watch: a kind prints at most once per 10 s, every drift is still counted") {
    Watch w{true};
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
        Watch w{true};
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
    Watch w{true};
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
    Watch w{true};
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
    Watch w{true};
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

TEST_CASE("boss watch: a step earlier than the last counts no drift and no wrapped length") {
    Watch w;
    Run(w, kStart, kWatching, Same());
    Read off = Same();
    off.anim_ours = std::string("Wait");
    CHECK(w.Step(kWatching, false, std::vector<Read>{off}).empty());  // the difference begins
    CHECK(w.Step(kWatching - kStepUs, false, std::vector<Read>{off}).empty());
    const auto lines = w.Step(kWatching - kStepUs, false, {});
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "boss watch: Enemy_DungeonBoss_Gohma end left: drifts anim=0 verb=0 life=0 parts=0 worst=none 0 ms");
}

TEST_CASE("boss watch: Forget drops every tally without a line") {
    Watch w{true};
    Run(w, kStart, kStart + kStepUs, Same());
    CHECK(w.Watched() == 1);
    w.Forget();
    CHECK(w.Step(kStart + 2 * kStepUs, false, {}).empty());
}

TEST_CASE("bsc-scenes-ledger: the end line says our intro, outro and beaten, a death's line waits for them") {
    using CoopBossWatch::kSceneWaitUs;
    using CoopBossWatch::Scenes;
    Watch w{true};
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
        // bsc-scenes-fix-close-0144: a fight's boss gone alive waits kGoneWaitUs for its death to begin here.
        CHECK(v.Step(kStart + kStepUs, false, {}, s).empty());
        const auto left = v.Step(kStart + kStepUs + CoopBossWatch::kGoneWaitUs, false, {}, s);
        REQUIRE(left.size() == 1);
        CHECK(Count(left, "end left:") == 1);
        CHECK(Count(left, "intro=yes outro=no beaten=no") == 1);
    }
}

TEST_CASE("bsc-scenes-fix-close-0144: only a dungeon boss or its part gets the fight's fields (no mini-boss)") {
    CHECK(CoopBossWatch::IsFightBoss("Enemy_DungeonBoss_Gohma"));
    CHECK(CoopBossWatch::IsFightBoss("Enemy_DungeonBoss_BongoBongo_LeftHand"));
    CHECK_FALSE(CoopBossWatch::IsFightBoss("Enemy_MiddleBoss_BigOcto"));
    CHECK_FALSE(CoopBossWatch::IsFightBoss("Enemy_MiddleBoss_FlareDancer"));
    CHECK_FALSE(CoopBossWatch::IsFightBoss("Enemy_DeadHand"));
    Watch w{true};
    Read r = Same();
    r.actor = "Enemy_MiddleBoss_FlareDancer";
    r.fight = 4;  // in Volvagia's dungeon scene
    std::vector<CoopBossWatch::Scenes> s(13);
    s[4].outro = s[4].beaten = true;
    CHECK(w.Step(kStart, false, std::vector<Read>{r}, s).empty());
    const auto left = w.Step(kStart + kStepUs, false, {}, s);  // at once: no fight of its own to wait for
    REQUIRE(left.size() == 1);
    CHECK(Count(left, "end left:") == 1);
    CHECK(Count(left, "intro=") == 0);
}

TEST_CASE("bsc-scenes-fix-close-0144: a boss gone from our walk as its death begins here ends as died, not left") {
    using CoopBossWatch::kGoneWaitUs;
    using CoopBossWatch::Scenes;
    Watch w{true};
    Read r = Same();
    r.fight = 1;
    r.actor = "Enemy_DungeonBoss_Dodongo";
    std::vector<Scenes> s(13);
    s[1].intro = true;
    CHECK(w.Step(kStart, false, std::vector<Read>{r}, s).empty());
    CHECK(w.Step(kStart + kStepUs, false, {}, s).empty());  // gone alive (our copy let go): waits
    s[1].death_begun = true;                                 // the owner's death heard
    CHECK(w.Step(kStart + 2 * kStepUs, false, {}, s).empty());  // now a death's line: waits for our scenes
    s[1].outro = s[1].beaten = true;
    const auto lines = w.Step(kStart + 3 * kStepUs, false, {}, s);
    REQUIRE(lines.size() == 1);
    CHECK(Count(lines, "Enemy_DungeonBoss_Dodongo end died:") == 1);
    CHECK(Count(lines, "intro=yes outro=yes beaten=yes") == 1);
    SUBCASE("no death begun within kGoneWaitUs: left, with the fields as seen") {
        Watch v;
        std::vector<Scenes> n(13);
        n[1].intro = true;
        CHECK(v.Step(kStart, false, std::vector<Read>{r}, n).empty());
        CHECK(v.Step(kStart + kStepUs, false, {}, n).empty());
        CHECK(v.Step(kStart + kGoneWaitUs, false, {}, n).empty());
        const auto left = v.Step(kStart + kStepUs + kGoneWaitUs, false, {}, n);
        REQUIRE(left.size() == 1);
        CHECK(Count(left, "end left:") == 1);
        CHECK(Count(left, "intro=yes outro=no beaten=no") == 1);
    }
    SUBCASE("back in our walk before the wait is over: the tally goes on") {
        Watch v;
        std::vector<Scenes> n(13);
        CHECK(v.Step(kStart, false, std::vector<Read>{r}, n).empty());
        CHECK(v.Step(kStart + kStepUs, false, {}, n).empty());
        CHECK(v.Step(kStart + 2 * kStepUs, false, std::vector<Read>{r}, n).empty());
        CHECK(v.Step(kStart + 2 * kStepUs + kGoneWaitUs - 1, false, std::vector<Read>{r}, n).empty());
        CHECK(v.Watched() == 1);
    }
    SUBCASE("a death begun before the tally (an old fight's): gone alive is left at once, as before") {
        Watch v;
        std::vector<Scenes> n(13);
        n[1].death_begun = true;
        CHECK(v.Step(kStart, false, std::vector<Read>{r}, n).empty());
        const auto left = v.Step(kStart + kStepUs, false, {}, n);
        REQUIRE(left.size() == 1);
        CHECK(Count(left, "end left:") == 1);
    }
}

TEST_CASE("bsc-scenes-fix-close-0144: a game that came into the fight after its start says intro=late") {
    using CoopBossWatch::Scenes;
    Watch w{true};
    Read r = Same();
    r.fight = 0;
    std::vector<Scenes> s(13);
    s[0].late = s[0].death_begun = s[0].outro = s[0].beaten = true;
    CHECK(w.Step(kStart, false, std::vector<Read>{r}, s).empty());
    Read dead = r;
    dead.dead = true;
    const auto lines = w.Step(kStart + kStepUs, false, std::vector<Read>{dead}, s);
    REQUIRE(lines.size() == 1);
    CHECK(Count(lines, "intro=late outro=yes beaten=yes") == 1);
}

TEST_CASE("bsc-scenes-fix-close-0144: the hook's watch prints no drift line, its end line counts it and names both values") {
    Watch w;
    Run(w, kStart, kWatching, Same());
    Read off = Same();
    off.anim_ours = std::string("Wait");
    off.anim_owner = std::string("Attack_Claw");
    CHECK(Run(w, kWatching, kWatching + 5'000'000, off).empty());
    const auto end = w.Step(kWatching + 5'000'000, false, {});
    REQUIRE(end.size() == 1);
    CHECK(end[0] == "boss watch: Enemy_DungeonBoss_Gohma end left: drifts anim=1 verb=0 life=0 parts=0 worst=anim "
                    "4900 ms (ours=Wait owner=Attack_Claw)");
}

TEST_CASE("rca-lizalfos-end-died-verb-drift-0144: a pair's verb drift names the partner's owner verb and the put-backs") {
    // The Dodongo's Cavern Lizalfos: two copies of the same actor name, one owner for both (MiddleBossPair).
    Watch w;
    Read a = Same();
    a.actor = "Enemy_MiddleBoss_Lizalfos";
    a.verb_put_backs = 0;
    Read b = a;
    b.key = kAddr + 0x100;
    b.verb_ours = b.verb_owner = 12;
    std::uint64_t t = kStart;
    for (; t < kWatching; t += kStepUs) w.Step(t, false, std::vector<Read>{a, b});
    // Copy a takes its partner's verb (12) where the owner's a is in 3; the native table puts it back once (2.2 s).
    Read off = a;
    off.verb_ours = 12;
    const std::uint64_t from = t;
    for (; t < from + 2'200'000; t += kStepUs) {
        off.verb_put_backs = t >= from + 2'000'000 ? 1u : 0u;
        CHECK(w.Step(t, false, std::vector<Read>{off, b}).empty());
    }
    Read dead_a = a, dead_b = b;
    dead_a.dead = dead_b.dead = true;
    const auto end = w.Step(t, false, std::vector<Read>{dead_a, dead_b});
    REQUIRE(end.size() == 2);
    CHECK(Count(end, "boss watch: Enemy_MiddleBoss_Lizalfos end died: drifts anim=0 verb=1 life=0 parts=0 worst=verb "
                     "2100 ms (ours=12 owner=3 partner owner=12 put back 1)") == 1);
    CHECK(Count(end, "drifts anim=0 verb=0 life=0 parts=0 worst=none") == 1);
}

TEST_CASE("rca-lizalfos-end-died-verb-drift-0144: a lone boss's verb drift names no partner, put back 0 when none came") {
    Watch w;
    Read r = Same();
    r.verb_put_backs = 4;  // put-backs before this run are not its own
    Run(w, kStart, kWatching, r);
    Read off = r;
    off.verb_ours = 7;
    Run(w, kWatching, kWatching + 2'000'000, off);
    const auto end = w.Step(kWatching + 2'000'000, false, {});
    REQUIRE(end.size() == 1);
    CHECK(end[0].find("worst=verb 1900 ms (ours=7 owner=3 put back 0)") != std::string::npos);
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

TEST_CASE("boss update: said when a boss's updates or its slot's time stop, ours and a copy, not every frame") {
    CoopBossWatch::UpdateWatch w;
    AimRead r = Slot(kLink, 1.0f);
    r.request_mask = 0u;
    r.update_kind = 1u;
    r.target_on = std::uint8_t{1};
    std::vector<std::string> all;
    const auto frames = [&](int n, bool ours, bool runs) {
        for (int i = 0; i < n; ++i) {
            if (runs) r.since_set += 1.0f;
            const std::vector<AimRead> reads{r};
            const auto lines = ours ? w.Step(reads, {}) : w.Step({}, reads);
            all.insert(all.end(), lines.begin(), lines.end());
        }
    };
    frames(200, false, true);
    REQUIRE(all.size() == 1);
    CHECK(Has(all, "a copy, requests 0, update kind 0x1, Target component on, slot 0 ours, its time runs"));
    all.clear();
    // made ours with its component off: the owner's line at once, then one when its time has stood a second
    r.target_on = std::uint8_t{0};
    r.since_set = 0.0f;
    frames(200, true, false);
    REQUIRE(all.size() == 2);
    CHECK(Has(all, "ours, requests 0, update kind 0x1, Target component off, slot 0 ours, its time stands"));
    all.clear();
    // an update gate: who asks it
    r.request_mask = 0x4u;
    r.requests = "f4f9e7ca:00000004";
    r.update_kind = 2u;
    frames(5, true, false);
    REQUIRE(all.size() == 1);
    CHECK(Has(all, "requests 0x4 (f4f9e7ca:00000004), update kind 0x2"));
}

TEST_CASE("boss aim: a boss's hits on other players' bodies are said and summed per player (N2)") {
    AimWatch w;
    const std::vector<AimRead> reads{Slot(kCopy2, 1.0f)};
    w.Step(0, reads, {});
    const std::vector<AimContact> hits{{kBoss, 2, true, 4, std::nullopt}, {kBoss, 3, false, 0, std::nullopt},
                                       {0x1234, 2, true, 4, std::nullopt}};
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

// design-boss-event-flag-0142 phase 0: the "boss ask:" lines (coop_boss_watch.h Asks).
TEST_CASE("boss ask: a rise with its requests, one line") {
    using CoopBossWatch::Asks;
    using CoopBossWatch::kAskWindowUs;
    constexpr std::uint64_t kT = 50'000'000;
    const auto has = [](const std::string& s, const char* part) { return s.find(part) != std::string::npos; };
    SUBCASE("setting names: a path and a bare name give the same scene") {
        CHECK(CoopBossWatch::SettingOf("Work/Event/EventSetting/InsideTheDekuTree_BossDie.engine__event__"
                                       "EventSettingParam.gyml") == "InsideTheDekuTree_BossDie");
        CHECK(CoopBossWatch::SettingOf("InsideTheDekuTree_BossDie") == "InsideTheDekuTree_BossDie");
        const auto die = CoopBossWatch::SceneOf("Enemy_DungeonBoss_Gohma", "InsideTheDekuTree_BossDie");
        REQUIRE(die.has_value());
        CHECK(die->key == "Die");
        const auto appear = CoopBossWatch::SceneOf("Enemy_DungeonBoss_Gohma", "InsideTheDekuTree_BossAppear");
        REQUIRE(appear.has_value());
        CHECK(appear->key == "Appear");
        CHECK_FALSE(CoopBossWatch::SceneOf("Enemy_DungeonBoss_Morpha", "InsideTheDekuTree_BossDie").has_value());
        // a mini-boss's numbered actors share the table's prefix
        CHECK(CoopBossWatch::SceneOf("Enemy_MiddleBoss_GerudoThief_03", "GerudoFortress_MiddleBossDefeat_03"));
        // a longer name is another boss: Ganondorf never pairs with Ganon's scenes
        CHECK_FALSE(CoopBossWatch::SceneOf("Enemy_DungeonBoss_Ganondorf", "InsideGanonCastle_Dungeon_BossDie_2"));
        CHECK(CoopBossWatch::SceneOf("Enemy_DungeonBoss_Ganondorf", "InsideGanonCastle_Dungeon_BossDie_1"));
    }
    SUBCASE("refused twice, then taken: asked 3x, the line at the take") {
        Asks a;
        a.Rise(kT, 0x10, "Enemy_DungeonBoss_Gohma", true, 2);
        a.Request(kT, "OpenDoor", true);  // another event: counted, not paired
        a.Request(kT + 16'000, "InsideTheDekuTree_BossDie", false);
        a.Request(kT + 32'000, "InsideTheDekuTree_BossDie", false);
        CHECK(a.Step(kT + 40'000).empty());
        a.Request(kT + 48'000, "InsideTheDekuTree_BossDie", true);
        a.Fall(kT + 64'000, 0x10);
        const auto lines = a.Step(kT + 64'000);
        REQUIRE(lines.size() == 1);
        CHECK(has(lines[0], "boss ask: Enemy_DungeonBoss_Gohma IsRequestEvent 0->1 copy p2:"));
        CHECK(has(lines[0], "wrap saw 'InsideTheDekuTree_BossDie' (Die) asked 3x, refused 2x, taken after 48 ms"));
        CHECK(has(lines[0], "flag up until taken"));
        CHECK(has(lines[0], "other requests 1 (first 'OpenDoor')"));
        CHECK(a.Pending() == 0);
    }
    SUBCASE("no request of its scenes: the line after the window, flag still up") {
        Asks a;
        a.Rise(kT, 0x20, "Enemy_DungeonBoss_Morpha", false, 1);
        CHECK(a.Step(kT + kAskWindowUs - 1).empty());
        const auto lines = a.Step(kT + kAskWindowUs);
        REQUIRE(lines.size() == 1);
        CHECK(has(lines[0], "owner p1: the wrap saw no request of its scenes in 10 s"));
        CHECK(has(lines[0], "flag still up"));
    }
    SUBCASE("the flag falls before a take, a new rise is the same ask") {
        Asks a;
        a.Rise(kT, 0x30, "Enemy_DungeonBoss_Twinrova", false, 1);
        a.Request(kT + 1000, "SageOfSpirit_BossEnd", false);
        a.Fall(kT + 2000, 0x30);
        a.Rise(kT + 3000, 0x30, "Enemy_DungeonBoss_Twinrova", false, 1);
        a.Fall(kT + 4000, 0x30);
        CHECK(a.Pending() == 1);
        const auto lines = a.Step(kT + kAskWindowUs);
        REQUIRE(lines.size() == 1);
        CHECK(has(lines[0], "asked 1x, refused 1x, not taken"));
        CHECK(has(lines[0], "flag fell after 4 ms"));
        CHECK(has(lines[0], "rises 2"));
    }
    SUBCASE("a request before the rise is not its, Forget drops all") {
        Asks a;
        a.Request(kT, "SageOfSpirit_BossEnd", true);
        a.Rise(kT + 1000, 0x30, "Enemy_DungeonBoss_Twinrova", false, 1);
        a.Request(kT, "SageOfSpirit_BossEnd", true);  // (stamped before the rise)
        CHECK(a.Step(kT + 2000).empty());
        a.Forget();
        CHECK(a.Pending() == 0);
        CHECK(a.Step(kT + kAskWindowUs * 2).empty());
    }
}

TEST_CASE("boss watch: fix-owner-bounce-guard-0144, SlotZeroActor reads slot 0's live actor, 0 for none, nullopt on a failed read") {
    namespace A = CoopBossWatch::aim_addr;
    constexpr std::uint64_t actor = 0x1000, table = 0x2000, target = 0x3000, record = 0x4000;
    constexpr std::uint64_t link = 0x5000, body = 0x6000;
    std::map<std::uint64_t, std::uint64_t> mem{{actor + A::kActorComponents, table},
                                               {table + A::kComponentTarget, target},
                                               {target + A::kSlots + A::kSlotKind, A::kKindActor},
                                               {target + A::kSlots + A::kSlotLinkRecord, record},
                                               {target + A::kSlots + A::kSlotLinkGeneration, 7},
                                               {record + A::kRecordGeneration, 7},
                                               {record + A::kRecordActor, body}};
    const auto read = [&mem](std::uint64_t at, void* out, std::size_t size) {
        const auto it = mem.find(at);
        if (it == mem.end()) return false;
        std::memcpy(out, &it->second, size);  // little-endian: the low bytes
        return true;
    };
    const std::vector<CoopBossWatch::AimBody> bodies{{body, 0, 2, false}};
    std::uint8_t player = 0;
    // Kind 2, live: player 2's body (a puppet), or our Link.
    REQUIRE(CoopBossWatch::SlotZeroActor(actor, read) == body);
    CHECK(CoopBossWatch::Classify(body, link, bodies, &player) == CoopBossWatch::AimWho::puppet);
    CHECK(player == 2);
    mem[record + A::kRecordActor] = link;
    REQUIRE(CoopBossWatch::SlotZeroActor(actor, read) == link);
    CHECK(CoopBossWatch::Classify(link, link, bodies, &player) == CoopBossWatch::AimWho::ours);
    // Kind 2, stale generation: no actor.
    mem[record + A::kRecordGeneration] = 8;
    CHECK(CoopBossWatch::SlotZeroActor(actor, read) == std::uint64_t{0});
    mem[record + A::kRecordGeneration] = 7;
    mem[target + A::kSlots + A::kSlotLinkGeneration] = 0xffffffffu;
    CHECK(CoopBossWatch::SlotZeroActor(actor, read) == std::uint64_t{0});
    mem[target + A::kSlots + A::kSlotLinkGeneration] = 7;
    // Kind 1 (a place): no actor.
    mem[target + A::kSlots + A::kSlotKind] = 1;
    CHECK(CoopBossWatch::SlotZeroActor(actor, read) == std::uint64_t{0});
    mem[target + A::kSlots + A::kSlotKind] = A::kKindActor;
    // A read that fails: nullopt (unread), for the slot and for the record.
    mem.erase(record + A::kRecordActor);
    CHECK_FALSE(CoopBossWatch::SlotZeroActor(actor, read).has_value());
    mem.erase(actor + A::kActorComponents);
    CHECK_FALSE(CoopBossWatch::SlotZeroActor(actor, read).has_value());
}
