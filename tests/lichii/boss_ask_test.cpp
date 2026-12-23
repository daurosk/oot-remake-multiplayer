// SPDX-License-Identifier: GPL-3.0-or-later
// design-boss-event-flag-0142: the boss ask rules (coop_boss_ask.h).
#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "coop_boss_ask.h"
#include "coop_rogue_boss.h"

using CoopBossAsk::Book;
using CoopBossAsk::Boss;
using CoopBossAsk::Verdict;

namespace {
constexpr std::uint64_t kS = 1'000'000;
constexpr std::uint64_t kGohma = 0x1000;
const char* kDie = "Work/Event/EventSetting/InsideTheDekuTree_BossDie.engine__event__EventSettingParam.gyml";
const char* kAppear = "InsideTheDekuTree_BossAppear";
}  // namespace

TEST_CASE("boss ask P1: a copy's death request waits for its owner's ask, then passes once (C1)") {
    Book b;
    const std::vector<Boss> bosses{{kGohma, "Enemy_DungeonBoss_Gohma", true}};
    b.Publish(bosses);
    CHECK(b.Gate(kDie, 1 * kS) == Verdict::hold);
    CHECK(b.Gate("InsideTheDekuTree_BossDie", 2 * kS) == Verdict::hold);  // the bare setting name too
    b.MarkIn(kGohma, 1, 3 * kS);
    CHECK(b.Gate(kDie, 3 * kS) == Verdict::owner_asked);
    CHECK(b.Gate(kDie, 3 * kS + CoopBossAsk::kPassUs - 1) == Verdict::owner_asked);  // (the frames until it is taken)
    // The design (C1): once per owner ask: a repeat of it (a reload, an owner change) is refused.
    CHECK(b.Gate(kDie, 3 * kS + CoopBossAsk::kPassUs) == Verdict::hold);
    CHECK(b.Gate(kDie, 3 * kS + CoopBossAsk::kOwnerAskUs - 1) == Verdict::hold);
    CHECK(b.Gate(kDie, 3 * kS + CoopBossAsk::kOwnerAskUs) == Verdict::hold);
    // The same mark again is not a new ask; a new seq is.
    b.MarkIn(kGohma, 1, 20 * kS);
    CHECK(b.Gate(kDie, 20 * kS) == Verdict::hold);
    b.MarkIn(kGohma, 2, 21 * kS);
    CHECK(b.Gate(kDie, 21 * kS) == Verdict::owner_asked);
    CHECK_FALSE(b.TakeLines().empty());
}

TEST_CASE("boss ask P1: never stuck, never another request, ours passes, no copy passes") {
    Book b;
    std::vector<Boss> bosses{{kGohma, "Enemy_DungeonBoss_Gohma", true}};
    b.Publish(bosses);
    CHECK(b.Gate(kDie, 1 * kS) == Verdict::hold);
    CHECK(b.Gate(kDie, 1 * kS + CoopBossAsk::kHoldMaxUs - 1) == Verdict::hold);
    CHECK(b.Gate(kDie, 1 * kS + CoopBossAsk::kHoldMaxUs) == Verdict::held_too_long);
    // A door, a story scene, another boss's scene: untouched.
    CHECK(b.Gate("InsideTheDekuTree_BossRoomDoor", 2 * kS) == Verdict::pass);
    CHECK(b.Gate("Get_StoneOfFire_DefeatBoss", 2 * kS) == Verdict::pass);
    // Ours: the game's own ask.
    bosses[0].copy = false;
    b.Publish(bosses);
    CHECK(b.Gate(kDie, 3 * kS) == Verdict::pass);
    // No boss here (Solo, or the copy gone).
    b.Publish({});
    CHECK(b.Gate(kDie, 4 * kS) == Verdict::pass);
}

TEST_CASE("boss ask P1: our scene glue's own ask of a death another game started passes for 30 s") {
    Book b;
    const std::vector<Boss> bosses{{kGohma, "Enemy_DungeonBoss_Gohma", true}};
    b.Publish(bosses);
    b.Allow("InsideTheDekuTree_BossDie", 5 * kS);
    CHECK(b.Gate(kDie, 5 * kS) == Verdict::glue_asked);
    CHECK(b.Gate(kDie, 5 * kS + CoopBossAsk::kGlueAskUs - 1) == Verdict::glue_asked);
    CHECK(b.Gate(kDie, 5 * kS + CoopBossAsk::kGlueAskUs) == Verdict::hold);
    CHECK(b.Gate("InsideTheDekuTree_BossAppear", 6 * kS) == Verdict::hold);  // another scene: not allowed
}

TEST_CASE("boss ask P2/P3: the sisters' merge, Ganon's bind and Gohma's appear are boss-asked too") {
    Book b;
    const std::vector<Boss> bosses{{1, "Enemy_DungeonBoss_Kotake", true}, {2, "Enemy_DungeonBoss_Ganon_SecondHalfBattle", true},
                                   {3, "Enemy_DungeonBoss_Gohma", true}};
    b.Publish(bosses);
    CHECK(b.Gate("SageOfSpirit_BossChange", kS) == Verdict::hold);
    CHECK(b.Gate("InsideGanonCastle_Dungeon_BossBind0", kS) == Verdict::hold);
    CHECK(b.Gate("InsideTheDekuTree_BossAppear", kS) == Verdict::hold);
    b.MarkIn(1, 1, 2 * kS);
    CHECK(b.Gate("SageOfSpirit_BossChange", 2 * kS) == Verdict::owner_asked);
    CHECK(b.Gate("InsideGanonCastle_Dungeon_BossBind0", 2 * kS) == Verdict::hold);
}

TEST_CASE("boss ask P1: the copy's flag is set once, 1.5 s after its owner's ask, unless it rose itself") {
    Book b;
    const std::vector<Boss> bosses{{kGohma, "Enemy_DungeonBoss_Gohma", true}, {0x2000, "Enemy_DungeonBoss_Dodongo", true}};
    b.Publish(bosses);
    b.MarkIn(kGohma, 1, 10 * kS);
    b.MarkIn(0x2000, 1, 10 * kS);
    b.CopyRose(0x2000, 10 * kS + 200'000);  // King Dodongo's copy asked on its own
    CHECK(b.Due(10 * kS + CoopBossAsk::kForceAfterUs - 1).empty());
    const auto due = b.Due(10 * kS + CoopBossAsk::kForceAfterUs);
    REQUIRE(due.size() == 1);
    CHECK(due[0].key == kGohma);
    CHECK(b.Due(12 * kS).empty());  // once per ask
    b.MarkIn(kGohma, 2, 30 * kS);
    CHECK(b.Due(30 * kS + CoopBossAsk::kForceAfterUs).size() == 1);
    // Past the owner's window: nothing.
    b.MarkIn(kGohma, 3, 50 * kS);
    CHECK(b.Due(50 * kS + CoopBossAsk::kOwnerAskUs).empty());
}

TEST_CASE("boss ask P1: the owner's mark rides the samples for 10 s, fresh once per rise") {
    Book b;
    const std::vector<Boss> bosses{{kGohma, "Enemy_DungeonBoss_Gohma", false}};
    b.Publish(bosses);
    bool fresh = false;
    CHECK_FALSE(b.OutFor(kGohma, kS, &fresh));
    b.OwnerRose(kGohma, 2 * kS);
    CHECK(b.OutFor(kGohma, 2 * kS, &fresh) == std::optional<std::uint32_t>(1));
    CHECK(fresh);
    CHECK(b.OutFor(kGohma, 3 * kS, &fresh) == std::optional<std::uint32_t>(1));
    CHECK_FALSE(fresh);
    CHECK_FALSE(b.OutFor(kGohma, 2 * kS + CoopBossAsk::kMarkUs, &fresh));
    b.OwnerRose(kGohma, 20 * kS);
    CHECK(b.OutFor(kGohma, 20 * kS, &fresh) == std::optional<std::uint32_t>(2));
    CHECK(fresh);
    // A boss gone from the walk is forgotten.
    b.Publish({});
    CHECK_FALSE(b.OutFor(kGohma, 20 * kS, &fresh));
}

TEST_CASE("boss ask: a new owner's first ask is new, and an owner's count never restarts") {
    // review-0144-ay: each owner game counts its own asks from 1; after a hand-over (owner down, away, left) the new
    // owner's seq 1 equals the copy's last seq from the old owner and was taken as "the same mark again": lost.
    Book b;
    const std::vector<Boss> copy{{kGohma, "Enemy_DungeonBoss_Gohma", true}};
    b.Publish(copy);
    b.MarkIn(kGohma, 1, 3 * kS, 1);
    CHECK(b.Gate(kDie, 3 * kS) == Verdict::owner_asked);
    b.MarkIn(kGohma, 1, 20 * kS, 3);  // player 3's game owns her now: its own first ask
    CHECK(b.Gate(kDie, 20 * kS) == Verdict::owner_asked);

    // The owner side: her entry is dropped while she is a copy a moment; the next rise is not seq 1 again.
    Book o;
    const std::vector<Boss> ours{{kGohma, "Enemy_DungeonBoss_Gohma", false}};
    o.Publish(ours);
    o.OwnerRose(kGohma, 1 * kS);
    bool fresh = false;
    const auto first = o.OutFor(kGohma, 1 * kS, &fresh);
    REQUIRE(first);
    o.Publish(copy);
    o.Publish(ours);
    o.OwnerRose(kGohma, 30 * kS);
    const auto second = o.OutFor(kGohma, 30 * kS, &fresh);
    REQUIRE(second);
    CHECK(*second != *first);
    CHECK(fresh);
}

TEST_CASE("design-rogue-bosses B0: a Trial run's mini-boss kind's scene is refused (trial_refused), solo too") {
    Book b;  // nothing published (Solo): only the rogue list counts
    const char* kLose = "GerudoFortress_MiddleBossLose";
    CHECK(b.Gate(kLose, kS) == Verdict::pass);
    CoopRogueBoss::Live l;
    l.address = 0x2000;
    l.actor = "Enemy_MiddleBoss_GerudoThief";  // (a kind with boss-asked scenes, coop_boss_watch.h kAskScenes)
    CoopRogueBoss::TheRegistry().Publish({l});
    CHECK(b.Gate(kLose, kS) == Verdict::trial_refused);
    CHECK(b.Gate("InsideTheDekuTree_BossRoomDoor", kS) == Verdict::pass);  // another request: the game decides
    CoopRogueBoss::TheRegistry().Clear();
    CHECK(b.Gate(kLose, kS) == Verdict::pass);
}

TEST_CASE("fix-boss-end-hold-0144: our boss's own request is its owner's ask: the mark goes out, its copies pass") {
    for (const auto& [actor, setting] : {std::pair{"Enemy_DungeonBoss_Twinrova", "SageOfSpirit_BossEnd"},
                                         std::pair{"Enemy_MiddleBoss_IronKnuckle_Nabooru", "SageOfSpirit_MiddleBossEnd"},
                                         std::pair{"Enemy_MiddleBoss_GerudoThief", "GerudoFortress_MiddleBossDefeat_01"}}) {
        CAPTURE(actor);
        Book owner;
        const std::vector<Boss> ours{{0x3000, actor, false}};
        owner.Publish(ours);
        bool fresh = false;
        CHECK_FALSE(owner.OutFor(0x3000, 2 * kS, &fresh));  // no flag rise read
        CHECK(owner.Gate(setting, 2 * kS) == Verdict::pass);
        const auto mark = owner.OutFor(0x3000, 2 * kS, &fresh);
        REQUIRE(mark);
        CHECK(fresh);
        CHECK(owner.Gate(setting, 3 * kS) == Verdict::pass);  // asked every frame: the same mark (once per 10 s)
        CHECK(owner.OutFor(0x3000, 3 * kS, &fresh) == mark);
        CHECK_FALSE(fresh);

        Book copy;
        const std::vector<Boss> theirs{{0x4000, actor, true}};
        copy.Publish(theirs);
        CHECK(copy.Gate(setting, 2 * kS) == Verdict::hold);
        copy.MarkIn(0x4000, *mark, 2 * kS + 100'000, 1);
        CHECK(copy.Gate(setting, 2 * kS + 100'000) == Verdict::owner_asked);
        bool waited = false;
        for (const auto& line : copy.TakeLines()) waited = waited || line.find("waited") != std::string::npos;
        CHECK(waited);
    }
}

TEST_CASE("fix-boss-end-hold-0144: a dead copy's held end passes at 5 s, a live one is still held at 60 s") {
    Book b;
    std::vector<Boss> bosses{{kGohma, "Enemy_DungeonBoss_Gohma", true, true}};
    b.Publish(bosses);
    CHECK(b.Gate(kDie, 1 * kS) == Verdict::hold);
    CHECK(b.Gate(kDie, 1 * kS + CoopBossAsk::kHoldDeadUs - 1) == Verdict::hold);
    CHECK(b.Gate(kDie, 1 * kS + CoopBossAsk::kHoldDeadUs) == Verdict::held_too_long);
    // Its Appear (not a death) keeps the long backstop.
    CHECK(b.Gate("InsideTheDekuTree_BossAppear", 1 * kS) == Verdict::hold);
    CHECK(b.Gate("InsideTheDekuTree_BossAppear", 1 * kS + CoopBossAsk::kHoldDeadUs) == Verdict::hold);

    Book alive;
    alive.Publish(std::vector<Boss>{{kGohma, "Enemy_DungeonBoss_Gohma", true, false}});
    CHECK(alive.Gate(kDie, 1 * kS) == Verdict::hold);
    CHECK(alive.Gate(kDie, 61 * kS) == Verdict::hold);

    // Held every frame for 5 s: a few lines, not one per frame.
    Book lines;
    lines.Publish(bosses);
    for (std::uint64_t t = kS; t <= kS + CoopBossAsk::kHoldDeadUs; t += 16'000) lines.Gate(kDie, t);
    CHECK(lines.TakeLines().size() <= 4);
}

TEST_CASE("boss-start-ask: a thief's Arrest is one player's own: never held, never told, no mark for the others") {
    for (const auto& [actor, lose] : {std::pair{"Enemy_MiddleBoss_GerudoThief", "GerudoFortress_MiddleBossLose"},
                                      std::pair{"Enemy_MiddleBoss_GerudoThief_02", "GerudoFortress_MiddleBossLose_02"},
                                      std::pair{"Enemy_MiddleBoss_GerudoThief_03", "GerudoFortress_MiddleBossLose_03"}}) {
        CAPTURE(actor);
        constexpr const char* kDefeat = "GerudoFortress_MiddleBossDefeat_01";
        // The copy's game: the thief caught this Link. Its scene plays at once and its owner is not told.
        Book copy;
        copy.Publish(std::vector<Boss>{{0x5000, actor, true, false}});
        CHECK(copy.Gate(lose, 1 * kS) == Verdict::pass);
        CHECK(copy.AskOwner(1 * kS).empty());
        CHECK(copy.Gate(kDefeat, 1 * kS) == Verdict::hold);  // its death still waits for its owner
        // It does not use up the owner's ask for the death either.
        copy.MarkIn(0x5000, 1, 2 * kS, 1);
        CHECK(copy.Gate(lose, 2 * kS) == Verdict::pass);
        CHECK(copy.Gate(lose, 7 * kS) == Verdict::pass);
        CHECK(copy.Gate(kDefeat, 7 * kS) == Verdict::owner_asked);

        // The owner's game: caught (its flag rises, its scene is asked): no mark. The death right after has one.
        Book owner;
        owner.Publish(std::vector<Boss>{{0x6000, actor, false, false}});
        bool fresh = false;
        owner.OwnerRose(0x6000, 1 * kS);
        CHECK(owner.Gate(lose, 1 * kS) == Verdict::pass);
        CHECK_FALSE(owner.OutFor(0x6000, 1 * kS, &fresh));
        CHECK(owner.Gate(kDefeat, 3 * kS) == Verdict::pass);
        CHECK(owner.OutFor(0x6000, 3 * kS, &fresh));
        CHECK(fresh);
    }
}

TEST_CASE("fix-twinrova-merge-0144: a dead copy's MiddleDemo passes at 5 s, a live copy's is still held at 60 s") {
    const char* kMerge = "SageOfSpirit_BossChange";
    Book dead;
    dead.Publish(std::vector<Boss>{{0x7000, "Enemy_DungeonBoss_Kotake", true, true}});
    CHECK(dead.Gate(kMerge, 1 * kS) == Verdict::hold);
    CHECK(dead.Gate(kMerge, 1 * kS + CoopBossAsk::kHoldDeadUs - 1) == Verdict::hold);
    CHECK(dead.Gate(kMerge, 1 * kS + CoopBossAsk::kHoldDeadUs) == Verdict::held_too_long);
    Book alive;
    alive.Publish(std::vector<Boss>{{0x7000, "Enemy_DungeonBoss_Kotake", true, false}});
    CHECK(alive.Gate(kMerge, 1 * kS) == Verdict::hold);
    CHECK(alive.Gate(kMerge, 61 * kS) == Verdict::hold);
}

TEST_CASE("boss-start-ask: a held start of a live copy is told to its owner, at once and every 3 s, a death never") {
    Book b;
    std::vector<Boss> bosses{{kGohma, "Enemy_DungeonBoss_Gohma", true}};
    b.Publish(bosses);
    CHECK(b.AskOwner(kS).empty());
    CHECK(b.Gate(kAppear, 1 * kS) == Verdict::hold);
    CHECK(b.AskOwner(1 * kS) == std::vector<std::string>{kAppear});
    CHECK(b.Gate(kAppear, 2 * kS) == Verdict::hold);
    CHECK(b.AskOwner(2 * kS).empty());
    CHECK(b.Gate(kAppear, 4 * kS) == Verdict::hold);
    CHECK(b.AskOwner(4 * kS).size() == 1);
    CHECK(b.AskOwner(8 * kS).empty());  // our Link looks away or died: not asked any more
    CHECK(b.Gate(kDie, 9 * kS) == Verdict::hold);
    CHECK(b.AskOwner(9 * kS).empty());  // the owner's life decides a death
    // The owner asked: through, nothing more to tell.
    b.MarkIn(kGohma, 1, 10 * kS);
    CHECK(b.Gate(kAppear, 10 * kS) == Verdict::owner_asked);
    CHECK(b.AskOwner(10 * kS).empty());
    // Ours, or Solo: nothing held, nothing told.
    bosses[0].copy = false;
    b.Publish(bosses);
    CHECK(b.OursNamed("Enemy_DungeonBoss_Gohma") == std::optional<std::uint64_t>(kGohma));
    CHECK(b.Gate(kAppear, 20 * kS) == Verdict::pass);
    CHECK(b.AskOwner(20 * kS).empty());
    b.Forget();
    CHECK(b.Gate(kAppear, 30 * kS) == Verdict::pass);
    CHECK(b.AskOwner(30 * kS).empty());
}

TEST_CASE("boss-start-ask: the owner's start reaches the asker, a third player and one who joined during the wait") {
    Book owner, asker, third, joiner;
    const std::vector<Boss> ours{{kGohma, "Enemy_DungeonBoss_Gohma", false}}, copy{{kGohma, "Enemy_DungeonBoss_Gohma", true}};
    owner.Publish(ours);
    asker.Publish(copy);
    third.Publish(copy);
    CHECK(asker.Gate(kAppear, 1 * kS) == Verdict::hold);
    CHECK(owner.Gate(kAppear, 2 * kS) == Verdict::pass);  // started for us: its own ask goes out as the mark
    const auto mark = owner.OutFor(kGohma, 2 * kS, nullptr);
    REQUIRE(mark);
    joiner.Publish(copy);
    for (Book* b : {&asker, &third, &joiner}) b->MarkIn(kGohma, *mark, 2 * kS, 1);
    CHECK(asker.Gate(kAppear, 2 * kS) == Verdict::owner_asked);
    // The asker's flag is up already: never set again (it would ask a second intro).
    CHECK(asker.Due(2 * kS + CoopBossAsk::kForceAfterUs).empty());
    // The others never looked: their flag is set, and when that brings no ask the performer is next, once.
    for (Book* b : {&third, &joiner}) {
        CHECK(b->Due(4 * kS).size() == 1);
        CHECK(b->Late(4 * kS).empty());
        CHECK(b->Late(4 * kS + CoopBossAsk::kForceAfterUs).size() == 1);
        CHECK(b->Late(6 * kS).empty());
        CHECK(b->Gate(kAppear, 6 * kS) == Verdict::owner_asked);
    }
}

TEST_CASE("boss-start-ask: a start let through after 90 s without its owner is not played a second time") {
    Book b;
    const std::vector<Boss> bosses{{kGohma, "Enemy_DungeonBoss_Gohma", true}};
    b.Publish(bosses);
    CHECK(b.Gate(kAppear, 1 * kS) == Verdict::hold);
    CHECK(b.Gate(kAppear, 1 * kS + CoopBossAsk::kHoldMaxUs) == Verdict::held_too_long);
    b.MarkIn(kGohma, 1, 93 * kS);  // the owner starts it after all: both had it
    CHECK(b.Due(95 * kS).empty());
    CHECK(b.Late(97 * kS).empty());
    b.MarkIn(kGohma, 2, 200 * kS);  // its next ask (the death) is a new one
    CHECK(b.Due(202 * kS).size() == 1);
}

namespace {
const std::vector<Boss> kOurs{{kGohma, "Enemy_DungeonBoss_Gohma", false}};
const std::vector<Boss> kCopy{{kGohma, "Enemy_DungeonBoss_Gohma", true}};
bool Said(Book& b, std::string_view text) {
    bool said = false;
    for (const auto& line : b.TakeLines()) said = said || line.find(text) != std::string::npos;
    return said;
}
}  // namespace

TEST_CASE("gohma-start-2: a start a copy played without its owner's word is told, and marked when she is made ours") {
    Book b;
    b.Publish(kCopy);
    CHECK(b.AskOwner(1 * kS).empty());
    b.StartTaken(kAppear, 1 * kS);  // (let through some other way: no owner's mark)
    CHECK(b.AskOwner(1 * kS) == std::vector<std::string>{kAppear});
    CHECK(b.AskOwner(5 * kS).empty());  // once
    b.Publish(kOurs);  // the server gives her to us 2 s later: her samples carry it for the others
    CHECK(b.OutFor(kGohma, 3 * kS, nullptr));
    // Long after everybody saw it a hand-over marks nothing.
    Book later;
    later.Publish(kCopy);
    later.MarkIn(kGohma, 1, 1 * kS, 1);
    later.StartTaken(kAppear, 1 * kS);
    CHECK(later.AskOwner(1 * kS).empty());  // its owner asked it: nothing to tell
    later.Publish(kOurs);
    CHECK_FALSE(later.OutFor(kGohma, 1 * kS + CoopBossAsk::kMarkUs, nullptr));
}

TEST_CASE("gohma-start-2: an owner who loses her right after her start tells the new owner, and never plays it twice") {
    Book b;
    b.Publish(kOurs);
    CHECK(b.Gate(kAppear, 1 * kS) == Verdict::pass);
    b.StartTaken(kAppear, 1 * kS);
    CHECK(b.AskOwner(1 * kS).empty());
    b.Publish(kCopy);
    CHECK(b.AskOwner(2 * kS) == std::vector<std::string>{kAppear});
    CHECK(b.AskOwner(6 * kS).empty());
    // The new owner starts it: ours had it. Neither its flag nor its performer, and a repeat is held with its reason.
    b.MarkIn(kGohma, 1, 3 * kS, 2);
    CHECK(b.Due(3 * kS + CoopBossAsk::kForceAfterUs).empty());
    CHECK(b.Late(8 * kS).empty());
    b.TakeLines();
    CHECK(b.Gate(kAppear, 8 * kS) == Verdict::hold);
    CHECK(Said(b, "played here"));
    CHECK(b.AskOwner(8 * kS).empty());
    // Her death is another scene: its flag is set as ever.
    b.Publish(std::vector<Boss>{{kGohma, "Enemy_DungeonBoss_Gohma", true, true}});
    b.MarkIn(kGohma, 2, 40 * kS, 2);
    CHECK(b.Due(40 * kS + CoopBossAsk::kForceAfterUs).size() == 1);
    // A reload makes another Gohma: her start is a new one.
    b.Publish({});
    b.Publish(kCopy);
    b.MarkIn(kGohma, 3, 50 * kS, 2);
    CHECK(b.Gate(kAppear, 50 * kS) == Verdict::owner_asked);
}

TEST_CASE("gohma-start-2: after a reload her start is a new one, also at the same address with no walk between") {
    Book b;
    b.Publish(kCopy);
    b.MarkIn(kGohma, 1, 1 * kS, 2);
    CHECK(b.Gate(kAppear, 1 * kS) == Verdict::owner_asked);
    b.StartTaken(kAppear, 1 * kS);
    b.Reloaded();
    b.Publish(kCopy);
    CHECK(b.Gate(kAppear, 50 * kS) == Verdict::hold);
    CHECK(b.AskOwner(50 * kS) == std::vector<std::string>{kAppear});  // her owner hears it: a new start
    b.MarkIn(kGohma, 2, 51 * kS, 2);
    CHECK(b.Due(51 * kS + CoopBossAsk::kForceAfterUs).size() == 1);
    CHECK(b.Gate(kAppear, 53 * kS) == Verdict::owner_asked);
}

TEST_CASE("gohma-start-2: a mark that comes during our own shut-in intro waits for its end") {
    Book b;
    b.Publish(kCopy);
    b.MarkIn(kGohma, 1, 1 * kS, 1);
    for (std::uint64_t t = 1 * kS; t <= 25 * kS; t += kS / 10) b.Busy(t);
    CHECK(b.Due(25 * kS + CoopBossAsk::kForceAfterUs).size() == 1);
    CHECK(b.Gate(kAppear, 27 * kS) == Verdict::owner_asked);
    // Asked, but our game's manager was busy: not a repeat until it was taken.
    CHECK(b.Gate(kAppear, 27 * kS + CoopBossAsk::kPassUs) == Verdict::owner_asked);
    b.StartTaken(kAppear, 32 * kS);
    CHECK(b.Gate(kAppear, 32 * kS) == Verdict::hold);
    // Never for good.
    Book stuck;
    stuck.Publish(kCopy);
    stuck.MarkIn(kGohma, 1, 1 * kS, 1);
    for (std::uint64_t t = 1 * kS; t <= 120 * kS; t += kS) stuck.Busy(t);
    CHECK(stuck.Due(122 * kS).empty());
}

TEST_CASE("gohma-start-2: a late joiner's ask gets the owner's mark again, the others keep it at one") {
    Book owner, joiner, third;
    owner.Publish(kOurs);
    third.Publish(kCopy);
    CHECK(owner.Gate(kAppear, 1 * kS) == Verdict::pass);
    owner.StartTaken(kAppear, 1 * kS);
    const auto first = owner.OutFor(kGohma, 1 * kS, nullptr);
    REQUIRE(first);
    third.MarkIn(kGohma, *first, 1 * kS, 1);
    CHECK(third.Gate(kAppear, 1 * kS) == Verdict::owner_asked);
    third.StartTaken(kAppear, 1 * kS);
    owner.MarkAgain("Enemy_DungeonBoss_Gohma", 5 * kS);  // the first is still out
    CHECK(owner.OutFor(kGohma, 5 * kS, nullptr) == first);
    joiner.Publish(kCopy);
    CHECK(joiner.Gate(kAppear, 20 * kS) == Verdict::hold);
    CHECK(joiner.AskOwner(20 * kS).size() == 1);
    owner.MarkAgain("Enemy_DungeonBoss_Gohma", 20 * kS);
    const auto again = owner.OutFor(kGohma, 20 * kS, nullptr);
    REQUIRE(again);
    CHECK(*again != *first);
    for (Book* b : {&joiner, &third}) b->MarkIn(kGohma, *again, 20 * kS, 1);
    CHECK(joiner.Gate(kAppear, 20 * kS) == Verdict::owner_asked);
    CHECK(third.Due(22 * kS).empty());
    // Not ours: nothing.
    joiner.MarkAgain("Enemy_DungeonBoss_Gohma", 21 * kS);
    CHECK_FALSE(joiner.OutFor(kGohma, 21 * kS, nullptr));
}

TEST_CASE("gohma-start-2: a stage change our glue played before the mark came is not set again") {
    struct Case {
        std::string boss;
        const char* scene;
    };
    for (const Case& c : {Case{"Enemy_DungeonBoss_Koume", "SageOfSpirit_BossChange"},
                          Case{"Enemy_DungeonBoss_Ganon", "InsideGanonCastle_Dungeon_BossBind0"}}) {
        CAPTURE(c.scene);
        Book b;
        b.Publish(std::vector<Boss>{{0x6000, c.boss, true}});
        b.Allow(c.scene, 10 * kS);
        CHECK(b.Gate(c.scene, 10 * kS) == Verdict::glue_asked);
        b.StartTaken(c.scene, 10 * kS);
        b.MarkIn(0x6000, 1, 11 * kS, 1);
        CHECK(b.Due(11 * kS + CoopBossAsk::kForceAfterUs).empty());
        // A later ask of its owner, and one after a reload, are new ones.
        b.MarkIn(0x6000, 2, 60 * kS, 1);
        CHECK(b.Due(60 * kS + CoopBossAsk::kForceAfterUs).size() == 1);
        b.StartTaken(c.scene, 70 * kS);
        b.Reloaded();
        b.MarkIn(0x6000, 3, 72 * kS, 1);
        CHECK(b.Due(72 * kS + CoopBossAsk::kForceAfterUs).size() == 1);
    }
}

TEST_CASE("gohma-start-2: the flag's rise right after the request is the same ask: one mark") {
    Book b;
    b.Publish(std::vector<Boss>{{0x6000, "Enemy_DungeonBoss_Koume", false}});
    CHECK(b.Gate("SageOfSpirit_BossChange", 5 * kS) == Verdict::pass);
    const auto first = b.OutFor(0x6000, 5 * kS, nullptr);
    REQUIRE(first);
    b.OwnerRose(0x6000, 5 * kS + 20'000);
    CHECK(b.OutFor(0x6000, 5 * kS + 20'000, nullptr) == first);
    b.OwnerRose(0x6000, 20 * kS);
    CHECK(b.OutFor(0x6000, 20 * kS, nullptr) != first);
}
