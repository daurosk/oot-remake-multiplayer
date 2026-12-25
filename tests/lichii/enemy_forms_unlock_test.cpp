// Tests for enemy forms' kill gate (lichii/hook/coop_enemy_forms_unlock.cpp, row 342, forms-gate-342).
#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/protocol/codec.hpp"
#include "coop_enemy_forms.h"
#include "coop_enemy_forms_unlock.h"

using namespace CoopEnemyFormsUnlock;

namespace {

// A save's Int flags: hash -> value; a hash not in it reads as none (not a flag, or no save).
struct Save {
    std::map<std::uint32_t, std::int32_t> ints;
    bool full = false;  // the game's write queue is full: writes fail
    ReadInt Reader() {
        return [this](std::uint32_t h) -> std::optional<std::int32_t> {
            const auto it = ints.find(h);
            return it == ints.end() ? std::nullopt : std::optional<std::int32_t>(it->second);
        };
    }
    WriteInt Writer() {
        return [this](std::uint32_t h, std::int32_t v) {
            if (full || ints.count(h) == 0) {
                return false;
            }
            ints[h] = v;
            return true;
        };
    }
};

std::uint32_t Hash(std::string_view counter) {
    return coop::protocol::flag_hash("DefeatedEnemyNum." + std::string(counter));
}

}  // namespace

TEST_CASE("forms gate: the counter table is the game's names, sorted, and every hash is its Int's name") {
    const auto& all = Counters();
    REQUIRE(all.size() > 100);
    for (std::size_t i = 0; i < all.size(); ++i) {
        CAPTURE(all[i].actor);
        CHECK(all[i].hash == Hash(all[i].counter));
        if (i > 0) {
            CHECK(all[i - 1].actor < all[i].actor);  // (CounterFor's binary search)
        }
    }
}

TEST_CASE("forms gate: variants raise their base kind's counter, as each enemy's own param says") {
    const auto stal = CounterFor("Enemy_Stalchild");
    REQUIRE(stal);
    CHECK(stal->counter == "Enemy_Stalchild");
    CHECK(stal->hash == 907772845u);  // GameDataList Int DefeatedEnemyNum.Enemy_Stalchild
    const auto big = CounterFor("Enemy_Stalchild_Big");
    REQUIRE(big);
    CHECK(big->hash == stal->hash);
    const auto child = CounterFor("Enemy_Stalfos_ForChild");
    REQUIRE(child);
    CHECK(child->counter == "Enemy_Stalfos");
    CHECK_FALSE(CounterFor("Enemy_NotAnEnemy"));
    CHECK_FALSE(CounterFor(""));
    CHECK(IsCounter(stal->hash));
    CHECK_FALSE(IsCounter(0));
    CHECK_FALSE(IsCounter(Hash("Enemy_NotAnEnemy")));
}

TEST_CASE("forms gate: every form kind has a counter (else it could never be unlocked)") {
    for (const auto& form : CoopEnemyForms::kForms) {
        CAPTURE(form.enemy);
        CHECK(CounterFor(form.enemy));
    }
}

TEST_CASE("forms gate: a kind is unlocked while its counter in the loaded save is at or above its number") {
    Save save;
    const std::uint32_t stal = Hash("Enemy_Stalchild");
    const std::uint32_t moblin = Hash("Enemy_Moblin");
    const std::int32_t ns = NeededFor("Enemy_Stalchild"), nm = NeededFor("Enemy_Moblin");
    REQUIRE(ns == 50);
    REQUIRE(nm == 4);
    save.ints = {{stal, 0}, {moblin, 0}};
    const std::vector<std::string_view> kinds{"Enemy_Stalchild", "Enemy_Moblin"};
    Book b;
    CHECK_FALSE(b.Read(kinds, save.Reader()));  // nothing killed: no change from the empty book
    CHECK_FALSE(b.Unlocked("Enemy_Stalchild"));
    CHECK(b.Kinds().empty());
    const auto g0 = b.Generation();

    save.ints[stal] = ns - 1;  // one kill short: not yet
    CHECK_FALSE(b.Read(kinds, save.Reader()));
    CHECK_FALSE(b.Unlocked("Enemy_Stalchild"));
    CHECK(b.ProgressOf("Enemy_Stalchild")->kills == ns - 1);
    CHECK(b.ProgressOf("Enemy_Stalchild")->needed == ns);
    save.ints[stal] = ns;  // the game's death procedure raised it (a kill, also one made in a form)
    CHECK(b.Read(kinds, save.Reader()));
    CHECK(b.Unlocked("Enemy_Stalchild"));
    CHECK_FALSE(b.Unlocked("Enemy_Moblin"));
    CHECK(b.Generation() == g0 + 1);
    CHECK(b.Kinds() == std::vector<std::string>{"Enemy_Stalchild"});

    save.ints[stal] = ns + 7;  // more kills: no change
    CHECK_FALSE(b.Read(kinds, save.Reader()));
    CHECK(b.Generation() == g0 + 1);

    save.ints[moblin] = nm;  // the list keeps the kinds' order
    CHECK(b.Read(kinds, save.Reader()));
    CHECK(b.Kinds() == std::vector<std::string>{"Enemy_Stalchild", "Enemy_Moblin"});

    SUBCASE("another save loaded: its own counters") {
        save.ints = {{stal, 1}, {moblin, nm + 3}};
        CHECK(b.Read(kinds, save.Reader()));
        CHECK(b.Kinds() == std::vector<std::string>{"Enemy_Moblin"});
    }
    SUBCASE("a read that fails keeps the kind as it was") {
        save.ints.erase(stal);
        CHECK_FALSE(b.Read(kinds, save.Reader()));
        CHECK(b.Unlocked("Enemy_Stalchild"));
    }
    SUBCASE("back to the title: nothing unlocked") {
        CHECK(b.Clear());
        CHECK(b.Kinds().empty());
        CHECK_FALSE(b.Clear());
    }
    SUBCASE("a kind no longer in the list is not unlocked") {
        CHECK(b.Read({"Enemy_Moblin"}, save.Reader()));
        CHECK_FALSE(b.Unlocked("Enemy_Stalchild"));
    }
}

TEST_CASE("forms gate: a kind with no counter (a boss, a typo) is never unlocked") {
    Save save;
    save.ints = {{Hash("Enemy_NotAnEnemy"), 5}};
    Book b;
    CHECK_FALSE(b.Read({"Enemy_NotAnEnemy"}, save.Reader()));
    CHECK_FALSE(b.Unlocked("Enemy_NotAnEnemy"));
    CHECK_FALSE(b.Read({"Enemy_Stalchild"}, nullptr));  // no reader: nothing
}

TEST_CASE("forms gate: each kill another game credits to us adds 1, the game's own way (design phase 2b)") {
    Save save;
    const std::uint32_t stal = Hash("Enemy_Stalchild");
    save.ints = {{stal, 0}};
    Credits c;
    CHECK_FALSE(c.Add(0));
    CHECK_FALSE(c.Add(Hash("Enemy_NotAnEnemy")));  // not a counter: dropped
    CHECK(c.Add(stal));
    CHECK(c.Add(stal));
    save.full = true;  // the game's queue is full: they wait
    CHECK(c.Apply(save.Reader(), save.Writer(), true).empty());
    CHECK(c.Waiting() == 2);
    save.full = false;
    // Two credits of one counter in one call: one write of n + 2.
    CHECK(c.Apply(save.Reader(), save.Writer(), true) == std::vector<Credits::Added>{{stal, 0, 2}});
    CHECK(save.ints[stal] == 2);
    CHECK(c.Waiting() == 0);
    SUBCASE("a counter above 0 still gets its 1 (read n, write n + 1)") {
        save.ints[stal] = 3;
        CHECK(c.Add(stal));
        CHECK(c.Apply(save.Reader(), save.Writer(), true) == std::vector<Credits::Added>{{stal, 3, 4}});
        CHECK(save.ints[stal] == 4);
        CHECK(c.Waiting() == 0);
        CHECK(c.Add(stal));  // a second credit later: 5
        CHECK(c.Apply(save.Reader(), save.Writer(), true).size() == 1);
        CHECK(save.ints[stal] == 5);
    }
    SUBCASE("two counters in one call: each its own write, in the order they came") {
        const std::uint32_t wolf = Hash("Enemy_Wolfos");
        save.ints[wolf] = 1;
        CHECK(c.Add(wolf));
        CHECK(c.Add(stal));
        CHECK(c.Add(wolf));
        CHECK(c.Apply(save.Reader(), save.Writer(), true) ==
              std::vector<Credits::Added>{{wolf, 1, 3}, {stal, 2, 3}});
    }
    SUBCASE("the save left: waiting credits are dropped") {
        CHECK(c.Add(stal));
        c.Clear();
        CHECK(c.Waiting() == 0);
    }
    SUBCASE("no save (no read): it waits") {
        CHECK(c.Add(stal));
        CHECK(c.Apply([](std::uint32_t) { return std::optional<std::int32_t>{}; }, save.Writer(), true).empty());
        CHECK(c.Waiting() == 1);
    }
    SUBCASE("at most kMax wait") {
        for (std::size_t i = 0; i < Credits::kMax; ++i) {
            CHECK(c.Add(stal));
        }
        CHECK_FALSE(c.Add(stal));
    }
}

TEST_CASE("forms gate: Frame reads every kReadMs, nothing with forms off or no save, and applies credits") {
    Save save;
    const std::uint32_t stal = Hash("Enemy_Stalchild");
    save.ints = {{stal, 0}};
    const std::vector<std::string_view> kinds{"Enemy_Stalchild"};
    int reads = 0;
    const ReadInt read = [&](std::uint32_t h) {
        ++reads;
        return save.Reader()(h);
    };
    // Forms off (LICHII_COOP_ENEMY_FORMS=0): no read, no write, nothing unlocked.
    CHECK(Frame(false, true, kinds, read, save.Writer(), 1000, false).empty());
    CHECK(reads == 0);
    CHECK(Frame(true, false, kinds, read, save.Writer(), 1000, false).empty());  // no save in play
    CHECK_FALSE(InPlay());
    CHECK(reads == 0);
    CHECK(Frame(true, true, kinds, read, save.Writer(), 1000, false).empty());
    CHECK(reads == 1);
    CHECK_FALSE(Unlocked("Enemy_Stalchild"));
    save.ints[stal] = NeededFor("Enemy_Stalchild");
    CHECK(Frame(true, true, kinds, read, save.Writer(), 1000 + kReadMs - 1, false).empty());  // not yet
    CHECK(reads == 1);
    const auto g = Generation();
    CHECK(Frame(true, true, kinds, read, save.Writer(), 1000 + kReadMs, false).size() == 1);
    CHECK(Unlocked("Enemy_Stalchild"));
    CHECK(UnlockedKinds() == std::vector<std::string>{"Enemy_Stalchild"});
    CHECK(Generation() == g + 1);
    // A credit is written in the next frame and read back at once.
    CHECK(Credit(stal));
    CHECK_FALSE(Credit(12345u));
    // design phase 2b, with the count gate (Hookshot patch 0070): a credit adds 1 above the number too (one line: the
    // credit; still unlocked).
    SetCountGate(true);
    const auto credited = Frame(true, true, kinds, read, save.Writer(), 1000 + kReadMs + 1, false);
    SetCountGate(false);
    REQUIRE(credited.size() == 1);
    CHECK(credited[0] == "a kill credited to us: DefeatedEnemyNum.Enemy_Stalchild 50 -> 51");
    CHECK(save.ints[stal] == NeededFor("Enemy_Stalchild") + 1);
    // A credit waiting when the save leaves is not written into the next save.
    save.ints[stal] = 0;
    CHECK(Credit(stal));
    CHECK(Frame(true, false, kinds, read, save.Writer(), 2000, false).size() == 2);  // (locked + dropped)
    CHECK(Frame(true, true, kinds, read, save.Writer(), 2001, false).empty());
    CHECK(save.ints[stal] == 0);
    CHECK(Credit(stal));  // in play: 0 -> 1
    CHECK(Frame(true, true, kinds, read, save.Writer(), 2002, false).size() == 1);  // (credited; 1 of 50 unlocks nothing)
    CHECK(save.ints[stal] == 1);
    // Forms off again: nothing unlocked.
    CHECK(Frame(false, true, kinds, read, save.Writer(), 5000, false).empty());  // (nothing was unlocked)
    CHECK_FALSE(Unlocked("Enemy_Stalchild"));
    CHECK(UnlockedKinds().empty());
}

TEST_CASE("forms gate: with the forms off a boss another player's hit killed is still beaten here (fix-seed-tracker-marks-0153)") {
    Save save;
    const std::uint32_t gohma = Hash("Enemy_DungeonBoss_Gohma"), stal = Hash("Enemy_Stalchild");
    save.ints = {{gohma, 0}, {stal, 0}};
    const std::vector<std::string_view> kinds{"Enemy_Stalchild"};
    CHECK(SharedCounter(gohma));
    CHECK_FALSE(SharedCounter(stal));
    CHECK_FALSE(SharedCounter(0));
    CHECK(Frame(false, true, kinds, save.Reader(), save.Writer(), 1000, false).empty());
    CHECK_FALSE(InPlay());
    CHECK(SaveInPlay());
    // The boss is written, the Stalchild is not; nothing is unlocked.
    CHECK(Credit(gohma));
    CHECK(Credit(stal));
    CHECK(Frame(false, true, kinds, save.Reader(), save.Writer(), 1001, false).size() == 2);  // (dropped + credited)
    CHECK(save.ints[gohma] == 1);
    CHECK(save.ints[stal] == 0);
    CHECK(UnlockedKinds().empty());
    // Our copy's own death counted already: never a second count, with the count gate wrapped in too.
    SetCountGate(true);
    CHECK(Credit(gohma));
    CHECK(Frame(false, true, kinds, save.Reader(), save.Writer(), 1002, false).empty());
    SetCountGate(false);
    CHECK(save.ints[gohma] == 1);
    // The save left: dropped, never written into the next one.
    save.ints[gohma] = 0;
    CHECK(Credit(gohma));
    CHECK(Frame(false, false, kinds, save.Reader(), save.Writer(), 1003, false).size() == 1);
    CHECK_FALSE(SaveInPlay());
    CHECK(Frame(false, true, kinds, save.Reader(), save.Writer(), 1004, false).empty());
    CHECK(save.ints[gohma] == 0);
}

TEST_CASE("forms gate: P5 kinds count their own kills") {
    for (const char* kind : {"Enemy_IronKnuckle_Silver", "Enemy_IronKnuckle_White", "Enemy_Wolfos_White",
                             "Enemy_Dodongo", "Enemy_BabyDodongo"}) {
        CAPTURE(kind);
        const auto c = CounterFor(kind);
        REQUIRE(c);
        CHECK(c->counter == kind);
    }
    // King Dodongo's spawned babies count as Baby Dodongo kills (the game's own fold).
    const auto spawn = CounterFor("Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo");
    REQUIRE(spawn);
    CHECK(spawn->counter == "Enemy_BabyDodongo");
}

TEST_CASE("forms gate: P6 kinds count their own kills, the fixed Freezard folds to Freezard") {
    for (const char* kind : {"Enemy_Freezard", "Enemy_MiddleBoss_Lizalfos", "Enemy_Tektite_Blue", "Enemy_Tektite_Red"}) {
        CAPTURE(kind);
        const auto c = CounterFor(kind);
        REQUIRE(c);
        CHECK(c->counter == kind);
    }
    const auto fixed = CounterFor("Enemy_Freezard_Fixed");
    REQUIRE(fixed);
    CHECK(fixed->counter == "Enemy_Freezard");
    // A plain Lizalfos raises its own counter, not the mid-boss kind's (the kind's sum adds it: R-alias, CountersOf).
    const auto plain = CounterFor("Enemy_Lizalfos");
    REQUIRE(plain);
    CHECK(plain->counter == "Enemy_Lizalfos");
}

TEST_CASE("forms gate: P4 kinds count their own kills, their variants fold to them") {
    for (const char* kind : {"Enemy_Dinolfos", "Enemy_IronKnuckle_Black", "Enemy_LikeLike", "Enemy_TorchSlug",
                             "Enemy_ReDead", "Enemy_Gibdo"}) {
        CAPTURE(kind);
        const auto c = CounterFor(kind);
        REQUIRE(c);
        CHECK(c->counter == kind);
    }
    const auto redead = CounterFor("Enemy_ReDead_AlwaysRespawn");
    REQUIRE(redead);
    CHECK(redead->counter == "Enemy_ReDead");
}

TEST_CASE("forms gate: P7 Big Octo counts its own kills") {
    const auto c = CounterFor("Enemy_MiddleBoss_BigOcto");
    REQUIRE(c);
    CHECK(c->counter == "Enemy_MiddleBoss_BigOcto");
}

TEST_CASE("forms gate: Unlock forms is the tab's choice, LICHII_COOP_FORMS_ALL 0/off or 1/on over it (kill-gate p1)") {
    CHECK(std::string_view(kAllSwitch) == "LICHII_COOP_FORMS_ALL");
    // unset or any other word: the tab's choice (By kills / All open) counts
    for (const char* none : {static_cast<const char*>(nullptr), "", "yes please", "2"}) {
        CAPTURE((none ? none : "(unset)"));
        CHECK_FALSE(AllOverride(none).has_value());
        CHECK(AllOpen(none, true));
        CHECK_FALSE(AllOpen(none, false));
    }
    // the lanes' override: 0/off = by kills, 1/on = all open, whatever the tab says
    for (const char* off : {"0", "off", "OFF", "Off"}) {
        CAPTURE(off);
        CHECK(AllOverride(off) == std::optional<bool>(false));
        CHECK_FALSE(AllOpen(off, true));
        CHECK_FALSE(AllOpen(off, false));
    }
    for (const char* on : {"1", "on", "ON", "On"}) {
        CAPTURE(on);
        CHECK(AllOverride(on) == std::optional<bool>(true));
        CHECK(AllOpen(on, true));
        CHECK(AllOpen(on, false));
    }
}

TEST_CASE("forms gate: Frame on an Unlock forms flip: rebase, one rule line, the set follows, nothing announced (kill-gate p1)") {
    const std::vector<std::string_view> kinds{"Enemy_Wolfos", "Enemy_Moblin"};
    const auto w = CounterFor("Enemy_Wolfos")->hash;
    const auto m = CounterFor("Enemy_Moblin")->hash;
    Save save;
    save.ints[w] = 2;                            // on the way (2/8)
    save.ints[m] = NeededFor("Enemy_Moblin");    // earned
    Frame(false, false, kinds, save.Reader(), save.Writer(), 1, false);  // (clean state)
    TakeBaselineLine();
    TakeNewlyEarned();
    // All open: every kind
    Frame(true, true, kinds, save.Reader(), save.Writer(), 10, true);
    CHECK(UnlockedKinds() == std::vector<std::string>{"Enemy_Wolfos", "Enemy_Moblin"});
    const auto g0 = Generation();
    // all -> kills: the set shrinks to the earned kinds, Generation up, no new kind, one rule line
    auto lines = Frame(true, true, kinds, save.Reader(), save.Writer(), 11, false);
    REQUIRE_FALSE(lines.empty());
    CHECK(lines[0] == "unlock rule: by kills");
    CHECK(std::count(lines.begin(), lines.end(), std::string("unlock rule: by kills")) == 1);
    CHECK(UnlockedKinds() == std::vector<std::string>{"Enemy_Moblin"});
    CHECK(Generation() > g0);
    CHECK(TakeNewlyEarned().empty());
    CHECK(Unlocked("Enemy_Moblin"));
    CHECK_FALSE(Unlocked("Enemy_Wolfos"));
    // a count that fills in "kills": one new kind
    save.ints[w] = NeededFor("Enemy_Wolfos");
    lines = Frame(true, true, kinds, save.Reader(), save.Writer(), 1000, false);
    CHECK(TakeNewlyEarned() == std::vector<std::string>{"Enemy_Wolfos"});
    // kills -> all: every kind, no new kind
    save.ints[w] = 2;
    lines = Frame(true, true, kinds, save.Reader(), save.Writer(), 2000, true);
    REQUIRE_FALSE(lines.empty());
    CHECK(lines[0] == "unlock rule: all open");
    CHECK(UnlockedKinds() == std::vector<std::string>{"Enemy_Wolfos", "Enemy_Moblin"});
    CHECK(TakeNewlyEarned().empty());
    // a count that rises (or fills) in "all": none
    save.ints[w] = NeededFor("Enemy_Wolfos");
    Frame(true, true, kinds, save.Reader(), save.Writer(), 3000, true);
    CHECK(TakeNewlyEarned().empty());
    // the same rule again: no line
    lines = Frame(true, true, kinds, save.Reader(), save.Writer(), 4000, true);
    CHECK(std::none_of(lines.begin(), lines.end(), [](const std::string& l) { return l.rfind("unlock rule", 0) == 0; }));
    // forms off, then on with the other rule: no rule line (the first in-play frame takes it)
    Frame(false, true, kinds, save.Reader(), save.Writer(), 5000, true);
    lines = Frame(true, true, kinds, save.Reader(), save.Writer(), 6000, false);
    CHECK(std::none_of(lines.begin(), lines.end(), [](const std::string& l) { return l.rfind("unlock rule", 0) == 0; }));
    Frame(false, false, kinds, save.Reader(), save.Writer(), 7000, false);
    TakeBaselineLine();
}

TEST_CASE("forms gate: all unlocked offers every finished kind with no kill, and writes nothing") {
    // Every kind of the forms table (kForms, the 50 finished kinds: 20 + the flyers, floaters, ground kinds, shooters,
    // water, wall kinds and mini-bosses of design-form-kinds-families-0143 phases 1 to 7, Sharp and Flat, Big Green Bubble, Bari, Dead Hand), nothing killed on this save.
    std::vector<std::string_view> kinds;
    Save save;
    int counters = 0;
    for (const auto& form : CoopEnemyForms::kForms) {
        kinds.push_back(form.enemy);
        for (const Counter& c : CountersOf(form.enemy)) {  // (its own counter and its aliases', R-alias)
            save.ints[c.hash] = 0;
            ++counters;
        }
    }
    REQUIRE(kinds.size() == 50);
    CHECK(counters == static_cast<int>(kinds.size() + std::size(kAliases)));
    int reads = 0;
    const ReadInt read = [&](std::uint32_t h) {
        ++reads;
        return save.Reader()(h);
    };
    const auto before = save.ints;

    // The pure book: off -> nothing, all -> every kind (in the table's order), off again -> back to the save's record.
    Book b;
    CHECK_FALSE(b.Read(kinds, read));
    CHECK(b.Kinds().empty());
    reads = 0;
    CHECK(b.Read(kinds, read, true));
    // design-form-unlock-banner (a): the counters are still read with `all` (for the unlock notice); the set is all.
    CHECK(reads == counters);
    std::vector<std::string> all(kinds.begin(), kinds.end());
    CHECK(b.Kinds() == all);
    for (const auto k : kinds) {
        CAPTURE(k);
        CHECK(b.Unlocked(k));
    }
    CHECK_FALSE(b.Unlocked("Enemy_NotAnEnemy"));  // only the listed kinds
    CHECK(b.Read(kinds, read, false));
    CHECK(b.Kinds().empty());

    // The frame (the module's path): from a clean state, the first read in play unlocks all 20; no save write.
    CHECK(Frame(false, true, kinds, read, save.Writer(), 100000, true).size() <= 1);  // (forms off: cleared)
    CHECK(UnlockedKinds().empty());
    CHECK(Frame(true, false, kinds, read, save.Writer(), 100001, true).empty());  // no save in play: none
    CHECK(UnlockedKinds().empty());
    const auto lines = Frame(true, true, kinds, read, save.Writer(), 100002, true);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0].find("all forms open, no kill needed") != std::string::npos);
    CHECK(UnlockedKinds() == all);
    for (const auto k : kinds) {
        CAPTURE(k);
        CHECK(Unlocked(k));
    }
    CHECK(save.ints == before);  // the save's own record is untouched
    // Forms off (LICHII_COOP_ENEMY_FORMS=0) still wins over it: nothing unlocked.
    CHECK(Frame(false, true, kinds, read, save.Writer(), 200000, true).size() == 1);
    CHECK(UnlockedKinds().empty());
}

// design-form-unlock-banner phase 1: the Book's earned / known / new.
namespace {

struct Two {
    std::vector<std::string_view> kinds{"Enemy_Stalfos", "Enemy_Moblin"};
    Save save;
    std::uint32_t stal = 0, mob = 0;
    std::int32_t ns = NeededFor("Enemy_Stalfos"), nm = NeededFor("Enemy_Moblin");  // 8 and 4
    Two() {
        stal = CounterFor("Enemy_Stalfos")->hash;
        mob = CounterFor("Enemy_Moblin")->hash;
        save.ints[stal] = 0;
        save.ints[mob] = 0;
        save.ints[CounterFor("Enemy_Stalfos_Weak")->hash] = 0;  // (R-alias: the Stalfos kind reads it too)
    }
};

}  // namespace

TEST_CASE("unlock notice book: the first read after Clear is a baseline, reaching the number later is new once") {
    Two t;
    Book b;
    t.save.ints[t.mob] = t.nm;  // (the save already has the Moblin)
    b.Read(t.kinds, t.save.Reader());
    CHECK(b.TakeBaseline());
    CHECK_FALSE(b.TakeBaseline());
    CHECK(b.TakeNew().empty());  // (forms the save already has are never new)
    CHECK(b.Earned() == 1);
    t.save.ints[t.stal] = t.ns - 1;  // (one short: nothing)
    b.Read(t.kinds, t.save.Reader());
    CHECK(b.TakeNew().empty());
    CHECK_FALSE(b.Unlocked("Enemy_Stalfos"));
    t.save.ints[t.stal] = t.ns;
    b.Read(t.kinds, t.save.Reader());
    CHECK(b.TakeNew() == std::vector<std::string>{"Enemy_Stalfos"});
    CHECK(b.TakeNew().empty());
    t.save.ints[t.stal] = t.ns + 1;  // (a second kill: nothing)
    b.Read(t.kinds, t.save.Reader());
    CHECK(b.TakeNew().empty());
    CHECK(b.Earned() == 2);
    // Clear (the title) and a fresh read: a baseline again, nothing new.
    b.Clear();
    b.Read(t.kinds, t.save.Reader());
    CHECK(b.TakeBaseline());
    CHECK(b.TakeNew().empty());
}

TEST_CASE("unlock notice book: a failed first read then a successful one above 0 announces nothing") {
    Two t;
    Book b;
    b.Read(t.kinds, [](std::uint32_t) -> std::optional<std::int32_t> { return std::nullopt; });
    CHECK_FALSE(b.TakeBaseline());
    t.save.ints[t.stal] = t.ns;
    b.Read(t.kinds, t.save.Reader());
    CHECK(b.TakeNew().empty());
    CHECK(b.Unlocked("Enemy_Stalfos"));
    // A failed read later changes nothing either.
    b.Read(t.kinds, [](std::uint32_t) -> std::optional<std::int32_t> { return std::nullopt; });
    CHECK(b.TakeNew().empty());
    CHECK(b.Unlocked("Enemy_Stalfos"));
}

TEST_CASE("unlock notice book: Rebase (a load) makes the next read a baseline, the unlocked set stays") {
    Two t;
    Book b;
    b.Read(t.kinds, t.save.Reader());
    b.TakeBaseline();
    b.Rebase();
    t.save.ints[t.stal] = t.ns;
    t.save.ints[t.mob] = t.nm;  // (the loaded save has both)
    CHECK(b.Read(t.kinds, t.save.Reader()));  // (the set changed: Generation as before)
    CHECK(b.TakeBaseline());
    CHECK(b.TakeNew().empty());
    CHECK(b.Kinds() == std::vector<std::string>{"Enemy_Stalfos", "Enemy_Moblin"});
}

TEST_CASE("unlock notice book: with all ON nothing is new (no rise announces, kill-gate p1), off, a rise is nothing") {
    Two t;
    Book b;
    t.save.ints[t.stal] = 3;
    const auto g0 = b.Generation();
    CHECK(b.Read(t.kinds, t.save.Reader(), true));
    CHECK(b.Kinds() == std::vector<std::string>{"Enemy_Stalfos", "Enemy_Moblin"});  // (all: every kind)
    CHECK(b.Generation() == g0 + 1);
    CHECK(b.TakeNew().empty());  // baseline
    t.save.ints[t.mob] = 1;      // 0 -> 1
    CHECK_FALSE(b.Read(t.kinds, t.save.Reader(), true));  // (the unlocked set is the same: no Generation)
    CHECK(b.Generation() == g0 + 1);
    CHECK(b.TakeNew().empty());  // (all open: the form was open already)
    t.save.ints[t.stal] = t.ns;  // filled with all ON: still nothing
    b.Read(t.kinds, t.save.Reader(), true);
    CHECK(b.TakeNew().empty());
    t.save.ints[t.stal] = 5;  // 4 -> 5: not again
    b.Read(t.kinds, t.save.Reader(), true);
    CHECK(b.TakeNew().empty());
    b.Rebase();  // a load between does not bring it back
    b.Read(t.kinds, t.save.Reader(), true);
    t.save.ints[t.stal] = 6;
    b.Read(t.kinds, t.save.Reader(), true);
    CHECK(b.TakeNew().empty());

    Book off;
    t.save.ints[t.stal] = 3;
    off.Read(t.kinds, t.save.Reader());
    t.save.ints[t.stal] = 4;  // 3 -> 4 with all OFF: nothing
    off.Read(t.kinds, t.save.Reader());
    CHECK(off.TakeNew().empty());
}

TEST_CASE("unlock notice book: a kill credited by another game (Credits::Apply + 1) shows at the next read") {
    Two t;
    Book b;
    Credits c;
    b.Read(t.kinds, t.save.Reader());
    REQUIRE(c.Add(t.stal));
    CHECK(c.Apply(t.save.Reader(), t.save.Writer(), true) == std::vector<Credits::Added>{{t.stal, 0, 1}});
    b.Read(t.kinds, t.save.Reader());
    CHECK(b.ProgressOf("Enemy_Stalfos")->kills == 1);
    CHECK(b.TakeNew().empty());  // (1 of 8: on the way)
}

TEST_CASE("unlock notice: one baseline line per load, Loading rebases, TakeNewlyEarned hands the kinds on") {
    Two t;
    Frame(false, false, t.kinds, t.save.Reader(), t.save.Writer(), 1, false);  // (clean state)
    TakeBaselineLine();
    Frame(true, true, t.kinds, t.save.Reader(), t.save.Writer(), 10, false);
    CHECK(TakeBaselineLine() == std::optional<std::string>("form unlock notice: baseline (0 kinds on, 0 earned)"));
    CHECK_FALSE(TakeBaselineLine());
    t.save.ints[t.stal] = t.ns;
    Frame(true, true, t.kinds, t.save.Reader(), t.save.Writer(), 10 + kReadMs, false);
    CHECK_FALSE(TakeBaselineLine());
    CHECK(TakeNewlyEarned() == std::vector<std::string>{"Enemy_Stalfos"});
    CHECK(TakeNewlyEarned().empty());
    // A load with the Moblin already in the new save: no notice, one baseline line (not one per read).
    Loading();
    t.save.ints[t.mob] = t.nm;
    Frame(true, true, t.kinds, t.save.Reader(), t.save.Writer(), 10 + 2 * kReadMs, false);
    CHECK(TakeNewlyEarned().empty());
    CHECK(TakeBaselineLine() == std::optional<std::string>("form unlock notice: baseline (2 kinds on, 2 earned)"));
    Loading();
    Frame(true, true, t.kinds, t.save.Reader(), t.save.Writer(), 10 + 3 * kReadMs, false);
    CHECK_FALSE(TakeBaselineLine());  // (the same baseline: said once)
    Frame(false, false, t.kinds, t.save.Reader(), t.save.Writer(), 10 + 4 * kReadMs, false);
}

// design-form-unlock-counts phase 1: each kind needs its number.
TEST_CASE("unlock counts: the thresholds table is sorted, hashes are the counters', every form kind has its row") {
    const auto& all = Thresholds();
    REQUIRE(all.size() > 80);
    for (std::size_t i = 0; i < all.size(); ++i) {
        CAPTURE(all[i].counter);
        CHECK(all[i].hash == Hash(all[i].counter));
        CHECK(all[i].needed >= 1);
        if (i > 0) {
            CHECK(all[i - 1].counter < all[i].counter);  // (NeededFor's binary search)
        }
    }
    for (const auto& form : CoopEnemyForms::kForms) {
        CAPTURE(form.enemy);
        const auto c = CounterFor(form.enemy);
        REQUIRE(c);
        const auto row = std::find_if(all.begin(), all.end(), [&](const Threshold& t) { return t.counter == c->counter; });
        CHECK(row != all.end());  // (a form kind with no row would fall back to kNeededDefault silently)
    }
}

TEST_CASE("unlock alias (design-forms-missing-kinds-0152 R-alias): each alias is an own counter of no kind, its kind a form") {
    CHECK(std::size(kAliases) == 3);
    for (const Alias& a : kAliases) {
        CAPTURE(a.actor);
        const auto own = CounterFor(a.actor), kind = CounterFor(a.kind);
        REQUIRE(own);
        REQUIRE(kind);
        CHECK(own->counter == a.actor);    // (its own counter, so the sum never counts one kill twice)
        CHECK(own->hash != kind->hash);
        bool is_kind = false, alias_is_kind = false;
        for (const auto& form : CoopEnemyForms::kForms) {
            is_kind = is_kind || form.enemy == a.kind;
            alias_is_kind = alias_is_kind || form.enemy == a.actor;
        }
        CHECK(is_kind);
        CHECK_FALSE(alias_is_kind);
        const auto all = CountersOf(a.kind);
        REQUIRE(all.size() == 2);
        CHECK(all[0].hash == kind->hash);
        CHECK(all[1].hash == own->hash);
    }
    REQUIRE(CountersOf("Enemy_Moblin").size() == 1);
    CHECK(CountersOf("Enemy_NotAnEnemy").empty());
}

TEST_CASE("unlock alias: a kind's kills are its own counter plus its aliases', against its own number") {
    struct Case {
        const char* kind;
        const char* alias;
    };
    for (const Case c : {Case{"Enemy_Stalfos", "Enemy_Stalfos_Weak"}, Case{"Enemy_MiddleBoss_Lizalfos", "Enemy_Lizalfos"},
                         Case{"Enemy_Dekubaba", "Enemy_Dekubaba_Withered"}}) {
        CAPTURE(c.kind);
        const std::vector<std::string_view> kinds{c.kind};
        const auto own = CounterFor(c.kind)->hash, alias = CounterFor(c.alias)->hash;
        const std::int32_t need = NeededFor(c.kind);
        REQUIRE(need >= 2);
        Save save;
        save.ints[own] = 0;
        save.ints[alias] = 0;
        Book b;
        b.Read(kinds, save.Reader());  // (baseline)
        save.ints[alias] = need - 1;   // (the alias alone, one short)
        b.Read(kinds, save.Reader());
        CHECK_FALSE(b.Unlocked(c.kind));
        CHECK(b.ProgressOf(c.kind)->kills == need - 1);
        CHECK(b.ProgressOf(c.kind)->needed == need);
        save.ints[own] = 1;  // (one of its own: the sum reaches the number)
        CHECK(b.Read(kinds, save.Reader()));
        CHECK(b.Unlocked(c.kind));
        CHECK(b.Earned() == 1);
        CHECK(b.TakeNew() == std::vector<std::string>{c.kind});
        CHECK(b.ProgressOf(c.kind)->kills == need);
        // A failed read of either counter changes nothing (never a smaller count for one read).
        save.ints.erase(alias);
        CHECK_FALSE(b.Read(kinds, save.Reader()));
        CHECK(b.Unlocked(c.kind));
        CHECK(b.ProgressOf(c.kind)->kills == need);
        // The alias alone never unlocks another kind, and its own counter is no kind's.
        Book other;
        save.ints[alias] = 100;
        save.ints[own] = 0;
        save.ints[CounterFor("Enemy_Moblin")->hash] = 0;
        other.Read({"Enemy_Moblin"}, save.Reader());
        CHECK(other.ProgressOf("Enemy_Moblin")->kills == 0);
        CHECK_FALSE(other.Unlocked("Enemy_Moblin"));
    }
}

TEST_CASE("unlock counts: the design's numbers (Stalchild 50 .. Iron Knuckle 3), variants take their base kind's") {
    CHECK(NeededFor("Enemy_Stalchild") == 50);
    CHECK(NeededFor("Enemy_Stalchild_Big") == 50);
    CHECK(NeededFor("Enemy_Tektite_Blue") == 30);
    CHECK(NeededFor("Enemy_ReDead") == 20);
    CHECK(NeededFor("Enemy_ReDead_AlwaysRespawn") == 20);
    CHECK(NeededFor("Enemy_TorchSlug") == 12);
    CHECK(NeededFor("Enemy_Wolfos") == 8);
    CHECK(NeededFor("Enemy_Stalfos_ForChild") == 8);
    CHECK(NeededFor("Enemy_LikeLike") == 5);
    CHECK(NeededFor("Enemy_Dodongo") == 4);
    CHECK(NeededFor("Enemy_IronKnuckle_Black") == 3);
    CHECK(NeededFor("Enemy_MiddleBoss_BigOcto") == 3);
    CHECK(NeededFor("Enemy_NotAnEnemy") == kNeededDefault);
}

TEST_CASE("unlock counts: 7 of 8 is not unlocked, 8 is and is announced once, a save loaded at 9 announces nothing") {
    const std::vector<std::string_view> kinds{"Enemy_Wolfos"};
    const auto h = CounterFor("Enemy_Wolfos")->hash;
    Save save;
    save.ints[h] = 0;
    Book b;
    b.Read(kinds, save.Reader());
    save.ints[h] = 7;
    CHECK_FALSE(b.Read(kinds, save.Reader()));
    CHECK_FALSE(b.Unlocked("Enemy_Wolfos"));
    CHECK(b.TakeNew().empty());
    REQUIRE(b.OnTheWay().size() == 1);
    CHECK(b.OnTheWay()[0].first == "Enemy_Wolfos");
    CHECK(b.OnTheWay()[0].second.kills == 7);
    CHECK(b.OnTheWay()[0].second.needed == 8);
    save.ints[h] = 8;
    CHECK(b.Read(kinds, save.Reader()));
    CHECK(b.Unlocked("Enemy_Wolfos"));
    CHECK(b.TakeNew() == std::vector<std::string>{"Enemy_Wolfos"});
    CHECK(b.OnTheWay().empty());
    save.ints[h] = 9;
    b.Read(kinds, save.Reader());
    CHECK(b.TakeNew().empty());

    Book loaded;  // (another save, loaded at 9: unlocked, a baseline, no announcement)
    CHECK(loaded.Read(kinds, save.Reader()));
    CHECK(loaded.Unlocked("Enemy_Wolfos"));
    CHECK(loaded.TakeBaseline());
    CHECK(loaded.TakeNew().empty());
}

TEST_CASE("unlock counts: all ON every kind is on, a rise announces nothing, ProgressOf keeps the real count") {
    const std::vector<std::string_view> kinds{"Enemy_Wolfos"};
    const auto h = CounterFor("Enemy_Wolfos")->hash;
    Save save;
    save.ints[h] = 2;
    Book b;
    CHECK_FALSE(b.ProgressOf("Enemy_Wolfos"));  // (none before the first read)
    b.Read(kinds, save.Reader(), true);
    CHECK(b.Unlocked("Enemy_Wolfos"));
    CHECK(b.TakeNew().empty());
    save.ints[h] = 3;
    b.Read(kinds, save.Reader(), true);
    CHECK(b.TakeNew().empty());
    CHECK(b.ProgressOf("Enemy_Wolfos")->kills == 3);
    CHECK(b.ProgressOf("Enemy_Wolfos")->needed == 8);
    CHECK(b.Earned() == 0);
    CHECK_FALSE(b.ProgressOf("Enemy_Moblin"));  // (not a listed kind: none)
}

TEST_CASE("unlock counts: the module's ProgressOf, the unlock line's n/needed, the playtest baseline's kinds on the way") {
    const std::vector<std::string_view> kinds{"Enemy_Wolfos", "Enemy_Moblin"};
    const auto w = CounterFor("Enemy_Wolfos")->hash;
    const auto m = CounterFor("Enemy_Moblin")->hash;
    Save save;
    save.ints[w] = 2;
    save.ints[m] = 3;
    Frame(false, false, kinds, save.Reader(), save.Writer(), 1, false);  // (clean state)
    TakeBaselineLine();
    Frame(true, true, kinds, save.Reader(), save.Writer(), 10, true);
    CHECK(TakeBaselineLine() == std::optional<std::string>(
                                    "form unlock notice: baseline (2 kinds on, 0 earned); would unlock at: "
                                    "Enemy_Wolfos 2/8, Enemy_Moblin 3/4"));
    CHECK(ProgressOf("Enemy_Wolfos")->kills == 2);
    Frame(false, false, kinds, save.Reader(), save.Writer(), 20, false);
    CHECK_FALSE(ProgressOf("Enemy_Wolfos"));  // (the title: none)
    save.ints[m] = 4;
    const auto lines = Frame(true, true, kinds, save.Reader(), save.Writer(), 30, false);
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "unlocked kinds (kills/needed on this save): Enemy_Moblin 4/4 (were none)");
    CHECK(TakeBaselineLine() == std::optional<std::string>("form unlock notice: baseline (1 kinds on, 1 earned)"));
    Frame(false, false, kinds, save.Reader(), save.Writer(), 40, false);
}

TEST_CASE("forms gate: SharedKill only for a boss or mini-boss the game keeps dead (design phase 2b)") {
    // Every dungeon boss (fix-seed-tracker-marks-0153), not what it makes.
    for (const char* boss : {"Gohma", "Dodongo", "Barinade", "PhantomGanon", "Volvagia", "Morpha", "BongoBongo", "Kotake",
                             "Koume", "Twinrova", "Ganondorf", "Ganon", "Ganon_SecondHalfBattle"}) {
        CAPTURE(boss);
        CHECK(SharedKill("Enemy_DungeonBoss_" + std::string(boss)));
    }
    CHECK_FALSE(SharedKill("Enemy_DungeonBoss_Gohma_Egg"));
    CHECK_FALSE(SharedKill("Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo"));
    CHECK(SharedKill("Enemy_MiddleBoss_IronKnuckle_Nabooru"));  // its row: once, not endless
    // Mini-bosses that come back (not `once`): the last hitter only.
    CHECK_FALSE(SharedKill("Enemy_MiddleBoss_Lizalfos"));
    CHECK_FALSE(SharedKill("Enemy_MiddleBoss_BigOcto"));
    CHECK_FALSE(SharedKill("Enemy_MiddleBoss_DarkLink"));
    CHECK_FALSE(SharedKill("Enemy_Guay_Boss"));        // not boss-named (and its counter's row is endless)
    CHECK_FALSE(SharedKill("Enemy_IronKnuckle_Black"));  // not boss-named
    CHECK(SharedKill("Enemy_DeadHand"));  // named in kSharedKills (design-forms-missing-kinds-0152 phase 4)
    CHECK_FALSE(SharedKill("Enemy_DeadHand_Hand"));  // (its hands are no kill)
    CHECK_FALSE(SharedKill("Enemy_MiddleBoss_NoSuchThing"));  // no counter
    CHECK_FALSE(SharedKill(""));
    for (const auto& t : Thresholds()) {
        if (t.endless) {
            CHECK_FALSE(SharedKill(t.counter));
        }
        const bool named = std::find(std::begin(kSharedKills), std::end(kSharedKills), t.counter) != std::end(kSharedKills);
        if (SharedKill(t.counter) && !named) {
            CHECK((t.once || t.counter.starts_with("Enemy_DungeonBoss_")));
            const bool boss_named = t.counter.starts_with("Enemy_DungeonBoss_") || t.counter.starts_with("Enemy_MiddleBoss_");
            CHECK(boss_named);
        }
    }
}

TEST_CASE("forms gate: without the count gate (Lichii) a credit writes 1 only while the counter is 0 (review-0140-k)") {
    // No wrap of the game's add: a copy's own death here already counted the kill, so a credit is never a second count.
    REQUIRE_FALSE(CountGate());  // (the default: Lichii, or a hookshot.exe without patch 0070)
    Save save;
    const std::uint32_t stal = Hash("Enemy_Stalchild");
    save.ints = {{stal, 0}};
    Credits c;
    CHECK(c.Add(stal));
    CHECK(c.Add(stal));
    CHECK(c.Apply(save.Reader(), save.Writer(), false) == std::vector<Credits::Added>{{stal, 0, 1}});  // two: one 1
    CHECK(save.ints[stal] == 1);
    CHECK(c.Waiting() == 0);
    // Counted already (the copy's death here, the game's own add): no write, dropped.
    save.ints[stal] = 7;
    CHECK(c.Add(stal));
    CHECK(c.Apply(save.Reader(), save.Writer(), false).empty());
    CHECK(save.ints[stal] == 7);
    CHECK(c.Waiting() == 0);
    // The module's Frame follows CountGate: off -> 7 stays 7; on -> 8.
    const std::vector<std::string_view> kinds{"Enemy_Stalchild"};
    Frame(false, false, kinds, save.Reader(), save.Writer(), 1, false);  // (clean state)
    CHECK(Credit(stal));
    Frame(true, true, kinds, save.Reader(), save.Writer(), 10, false);
    CHECK(save.ints[stal] == 7);
    SetCountGate(true);
    CHECK(Credit(stal));
    Frame(true, true, kinds, save.Reader(), save.Writer(), 20, false);
    CHECK(save.ints[stal] == 8);
    SetCountGate(false);
    CHECK_FALSE(CountGate());
}
