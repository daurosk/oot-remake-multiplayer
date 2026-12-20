// Tests for the count gate (lichii/hook/coop_kill_gate.cpp, design-form-unlock-counts v3.1 phase 2a).
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "coop_enemy_shots.h"
#include "coop_kill_gate.h"

using namespace CoopKillGate;

namespace {
Facts On() {
    Facts f;
    f.switch_on = true;
    f.attacker = Attacker::player;
    return f;
}
}  // namespace

TEST_CASE("kill gate: a player's last hit on our own enemy outside the hall counts (rule 6)") {
    const Verdict v = Decide(On());
    CHECK(v.why == Why::count);
    CHECK(v.counted);
}

TEST_CASE("kill gate: forms off is always the game's own answer, whatever else holds (rule 1)") {
    Facts f;
    f.switch_on = false;
    f.hall = true;
    f.copy = true;
    f.credited = true;
    f.attacker = Attacker::enemy;
    const Verdict v = Decide(f);
    CHECK(v.why == Why::off);
    CHECK(v.counted);
}

TEST_CASE("kill gate: the rules in order: hall, copy, credited, never hit, another enemy's hit, count") {
    Facts f = On();
    f.hall = f.copy = f.credited = f.never_hit = true;
    f.attacker = Attacker::enemy;
    CHECK(Decide(f).why == Why::hall);
    f.hall = false;
    CHECK(Decide(f).why == Why::copy);
    f.copy = false;
    CHECK(Decide(f).why == Why::credited);
    f.credited = false;
    CHECK(Decide(f).why == Why::never_hit);
    CHECK_FALSE(Decide(f).counted);
    f.never_hit = false;
    CHECK(Decide(f).why == Why::no_player_hit);
    f.attacker = Attacker::player;
    CHECK(Decide(f).why == Why::count);
    for (const bool hall : {false, true}) {
        for (const bool copy : {false, true}) {
            for (const bool credited : {false, true}) {
                Facts g = On();
                g.hall = hall;
                g.copy = copy;
                g.credited = credited;
                CHECK(Decide(g).counted == !(hall || copy || credited));
            }
        }
    }
}

TEST_CASE("kill gate: last hit by another enemy or an enemy shot -> no, by a bomb, our shot or our form -> count (rule 5)") {
    Facts f = On();
    f.attacker = Classify(0x1000, "Enemy_Dodongo", false);
    CHECK(f.attacker == Attacker::enemy);
    CHECK_FALSE(Decide(f).counted);
    CHECK(Decide(f).why == Why::no_player_hit);
    f.attacker = Classify(0x1000, "Enemy_Octorok_Rock", true);  // (IsEnemyShot first: an enemy's shot by its name)
    CHECK(f.attacker == Attacker::enemy_shot);
    CHECK_FALSE(Decide(f).counted);
    for (const std::string_view ours : {"Player", "Obj_Bomb", "Obj_Arrow", "CoopForm_Wolfos", "Obj_DekuSeed"}) {
        f.attacker = Classify(0x1000, ours, false);
        CHECK(f.attacker == Attacker::player);
        CHECK(Decide(f).counted);
    }
}

TEST_CASE("kill gate: our own Dodongo form's fire is our hit, the same shot while Link or another kind is not (v3.3)") {
    // design-form-unlock-counts v3.3, phase 2b step 2x: the handler passes OwnFormShot(MakersOf(shot), our form's enemy).
    const std::vector<std::string_view> makers = CoopEnemyShots::MakersOf("Dodongo_Bullet_Fire");
    REQUIRE_FALSE(makers.empty());
    REQUIRE(CoopEnemyShots::IsEnemyShot("Dodongo_Bullet_Fire"));
    Facts f = On();
    f.attacker = Classify(0x1000, "Dodongo_Bullet_Fire", true, OwnFormShot(makers, "Enemy_Dodongo"));
    CHECK(f.attacker == Attacker::own_form_shot);
    CHECK(Decide(f).counted);
    CHECK(Decide(f).why == Why::count);
    CHECK(Line("Enemy_Wolfos", 1, "DodongoCavern", Decide(f), "Dodongo_Bullet_Fire", f.attacker, 2) ==
          "kill-gate Enemy_Wolfos scene=DodongoCavern why=count attacker=Dodongo_Bullet_Fire(own_form_shot) taken=2 counted=1");
    // As Link (no form) or as another kind: an enemy's shot, no.
    for (const std::string_view form : {std::string_view{}, std::string_view("Enemy_Wolfos"), std::string_view("Enemy_Stalchild")}) {
        f.attacker = Classify(0x1000, "Dodongo_Bullet_Fire", true, OwnFormShot(makers, form));
        CHECK(f.attacker == Attacker::enemy_shot);
        CHECK_FALSE(Decide(f).counted);
        CHECK(Decide(f).why == Why::no_player_hit);
    }
    // King Dodongo's fire is not our Dodongo form's; an Octorok's rock never is.
    CHECK_FALSE(OwnFormShot(CoopEnemyShots::MakersOf("DungeonBossDodongo_Bullet_Fire"), "Enemy_Dodongo"));
    CHECK_FALSE(OwnFormShot(CoopEnemyShots::MakersOf("Octorok_Bullet"), "Enemy_Dodongo"));
    CHECK_FALSE(OwnFormShot({}, "Enemy_Dodongo"));
    CHECK(std::string(NameOf(Attacker::own_form_shot)) == "own_form_shot");
}

TEST_CASE("kill gate: no attacker the game still names is counted (765 of 765 logged deaths read none, kill-gate p2)") {
    CHECK(Classify(0, "Enemy_Dodongo", true) == Attacker::none);
    Facts f = On();
    f.attacker = Attacker::none;
    CHECK(Decide(f).counted);
    CHECK(Decide(f).why == Why::count);
}

TEST_CASE("kill gate: never hit = the Life read through and +0x1b94 0xffffffff, a failed read counts (kill-gate p2)") {
    CHECK(kNeverHitId == 0xffffffffu);
    // Life read: taken 0 is a real id (Enemy_Peahat_Larva_Independent taken=0 in the logs): counts
    CHECK_FALSE(NeverHit(true, 0));
    CHECK_FALSE(NeverHit(true, 7));
    CHECK(NeverHit(true, 0xffffffffu));
    // Life not read (no actor / no components / no Life / the +0x1b94 read failed; taken still kNoId): NOT never hit
    CHECK_FALSE(NeverHit(false, 0xffffffffu));
    CHECK_FALSE(NeverHit(false, 0));
    for (const Attacker a : {Attacker::none, Attacker::player}) {
        Facts f = On();
        f.attacker = a;
        f.never_hit = NeverHit(true, 0);
        CHECK(Decide(f).counted);
        f.never_hit = NeverHit(true, kNeverHitId);
        CHECK(Decide(f).why == Why::never_hit);
        CHECK_FALSE(Decide(f).counted);
        f.never_hit = NeverHit(false, kNeverHitId);
        CHECK(Decide(f).why == Why::count);   // (today's answer)
        CHECK(Decide(f).counted);
    }
    // forms off: the game's own answer whatever the Life says
    Facts off;
    off.never_hit = true;
    CHECK(Decide(off).why == Why::off);
    CHECK(Decide(off).counted);
    // the lines
    Facts f = On();
    f.attacker = Attacker::none;
    f.never_hit = true;
    CHECK(Line("Enemy_Stalchild", 1, "HyruleField_Adult", Decide(f), "", Attacker::none, kNeverHitId) ==
          "kill-gate Enemy_Stalchild scene=HyruleField_Adult why=never_hit attacker=none taken=4294967295 counted=0");
    f.never_hit = false;
    CHECK(Line("Enemy_Stalchild", 1, "HyruleField_Adult", Decide(f), "", Attacker::none, kNeverHitId, false) ==
          "kill-gate Enemy_Stalchild scene=HyruleField_Adult why=count attacker=none taken=4294967295 counted=1 life=unread");
    CHECK(std::string(NameOf(Why::never_hit)) == "never_hit");
}

TEST_CASE("kill gate: the hall is the 27 generated DreamWorld scenes, sorted, and nothing else") {
    const auto hall = HallScenes();
    REQUIRE(hall.size() == 27);
    CHECK(std::is_sorted(hall.begin(), hall.end()));
    CHECK(std::adjacent_find(hall.begin(), hall.end()) == hall.end());
    for (const std::string_view s : hall) {
        CHECK(IsHall(s));
    }
    CHECK(IsHall("WolfosStage"));
    CHECK(IsHall("BossRushIntervalRoom"));
    CHECK(IsHall("EnemyMuseum"));
    CHECK(std::count_if(hall.begin(), hall.end(), [](std::string_view s) { return s.ends_with("Stage"); }) == 25);
    CHECK_FALSE(IsHall("HyruleField_Adult"));
    CHECK_FALSE(IsHall("GerudoTrainingGround"));
    CHECK_FALSE(IsHall("SacredForestMeadow_Child"));
    CHECK_FALSE(IsHall(""));
    CHECK_FALSE(IsHall("wolfosstage"));  // (exact, case and all: the game's scene names)
}

TEST_CASE("kill gate: the table: copies and credited marks, a mark before the walk is kept, a gone actor dropped") {
    Table t;
    CHECK(t.Size() == 0);
    CHECK_FALSE(t.Look(0x10).copy);
    CHECK_FALSE(t.Look(0x10).credited);  // (empty: solo, nothing is a copy or credited)
    t.MarkCredited(0x20);  // CreditKill ran before the walk listed it
    CHECK(t.Look(0x20).credited);
    const std::array<Table::Member, 3> walk{Table::Member{0x10, true, false}, Table::Member{0x20, false, false},
                                            Table::Member{0, true, true}};
    t.Publish(walk);
    CHECK(t.Size() == 2);  // (actor 0 left out)
    CHECK(t.Look(0x10).copy);
    CHECK_FALSE(t.Look(0x10).credited);
    CHECK(t.Look(0x20).credited);  // (kept across the walk)
    CHECK_FALSE(t.Look(0x20).copy);
    const std::array<Table::Member, 1> later{Table::Member{0x10, true, false}};
    t.Publish(later);
    CHECK_FALSE(t.Look(0x20).credited);  // (gone from the walk: dropped; a new actor at that address starts clean)
    t.MarkCredited(0);
    CHECK(t.Size() == 1);
    t.Forget();
    CHECK(t.Size() == 0);
}

TEST_CASE("kill gate: the scene is kept for the game thread's read, the table is safe across threads") {
    Table t;
    CHECK(t.Scene().empty());
    t.SetScene("DinolfosStage");
    CHECK(t.Scene() == "DinolfosStage");
    CHECK(IsHall(t.Scene()));
    std::thread writer([&t] {
        for (int i = 0; i < 2000; ++i) {
            t.SetScene(i % 2 ? "HyruleField_Adult" : "WolfosStage");
            t.MarkCredited(0x100 + i);
        }
    });
    for (int i = 0; i < 2000; ++i) {
        const std::string s = t.Scene();
        CHECK((s == "DinolfosStage" || s == "HyruleField_Adult" || s == "WolfosStage"));
        (void)t.Look(0x100 + i);
    }
    writer.join();
}

TEST_CASE("kill gate: the log line names the actor, the scene, the reason, the attacker and the taken id") {
    CHECK(Line("Enemy_Wolfos", 0x10, "WolfosStage", Verdict{Why::hall, false}, "Player", Attacker::player, 7) ==
          "kill-gate Enemy_Wolfos scene=WolfosStage why=hall attacker=Player taken=7 counted=0");
    CHECK(Line("", 0xabc, "", Verdict{Why::count, true}, "", Attacker::none, 0xffffffffu) ==
          "kill-gate 0xabc scene=? why=count attacker=none taken=4294967295 counted=1");
    CHECK(Line("Enemy_Stalchild", 1, "HyruleField_Adult", Verdict{Why::no_player_hit, false}, "Enemy_Dodongo",
               Attacker::enemy, 3) ==
          "kill-gate Enemy_Stalchild scene=HyruleField_Adult why=no_player_hit attacker=Enemy_Dodongo taken=3 counted=0");
    CHECK(std::string(NameOf(Why::credited)) == "credited");
    CHECK(std::string(NameOf(Why::copy)) == "copy");
    CHECK(std::string(NameOf(Attacker::enemy_shot)) == "enemy_shot");
}

TEST_CASE("kill gate: a Trial of Courage run on: no count, after hall, before copy (design-rogue-hordes P1)") {
    Facts f = On();
    f.rogue = true;
    CHECK(Decide(f).why == Why::rogue);
    CHECK_FALSE(Decide(f).counted);
    f.hall = true;
    CHECK(Decide(f).why == Why::hall);
    f.hall = false;
    f.copy = f.credited = f.never_hit = true;
    CHECK(Decide(f).why == Why::rogue);
    f.switch_on = false;
    CHECK(Decide(f).why == Why::off);
    CHECK(std::string_view(NameOf(Why::rogue)) == "rogue");
}
