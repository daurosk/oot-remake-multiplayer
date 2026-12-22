// Trial of Courage P1b (lichii/hook/coop_rogue_effects_make.h): the effect copies' rule (design N4).
#include <doctest/doctest.h>

#include <vector>

#include "coop_rogue_arsenal.h"
#include "coop_rogue_combos.h"
#include "coop_rogue_effects.h"
#include "coop_rogue_effects_make.h"

namespace rm = CoopRogueMake;

TEST_CASE("rogue make: a copy of another player's effect actor never hurts our Link (PvP off), by its attacker only") {
    CHECK(rm::DropOnOurLink(true, true, false, 8));
    CHECK_FALSE(rm::DropOnOurLink(true, true, true, 8));    // PvP on: a native hit like any bomb
    CHECK_FALSE(rm::DropOnOurLink(true, false, false, 8));  // an enemy's hit in the same frames is taken
    CHECK_FALSE(rm::DropOnOurLink(false, true, false, 8));  // the copy's blast on an enemy here: the game's (not ours)
    CHECK_FALSE(rm::DropOnOurLink(true, true, false, 0));
    CHECK_FALSE(rm::DropOnOurLink(true, true, false, -4));  // a heal passes
}

TEST_CASE("rogue make: the live effect copies, held and dropped") {
    rm::EffectCopies c;
    CHECK_FALSE(c.Any());
    CHECK_FALSE(c.Holds(0x9000));
    c.Set({0x9000, 0x9100});
    CHECK(c.Any());
    CHECK(c.Holds(0x9000));
    CHECK_FALSE(c.Holds(0x9200));
    CHECK_FALSE(c.Holds(0));
    for (int i = 0; i < 40; ++i) {
        c.NoteDropped(i + 1);
    }
    const auto dropped = c.TakeDropped();
    CHECK(dropped.size() == rm::EffectCopies::kKeepDropped);
    CHECK(dropped.front() == 1);
    CHECK(c.TakeDropped().empty());
    c.Set({});
    CHECK_FALSE(c.Any());
    CHECK_FALSE(c.Holds(0x9000));
}

TEST_CASE("rogue make: a make row's look is a key on our Link (tremor: the hammer's ground wave, ember: the cast)") {
    CHECK(CoopRogueArsenal::Find("megaton_tremor")->look == "ShockWave_Ground");
    CHECK(CoopRogueArsenal::Find("dins_ember")->look == "DinTrigger");
    CHECK(CoopRogueArsenal::Find("bomb_bloom")->look.empty());  // (its blast is the spawn sync's)
    for (const auto& r : CoopRogueArsenal::kRows) {
        CAPTURE(r.id);
        CHECK((r.look.empty() || r.block == CoopRogueArsenal::Block::make || r.block == CoopRogueArsenal::Block::area));
    }
}

// ---- design-trial-cool-abilities-0152 P1 ----
namespace re = CoopRogueEffects;
namespace rc = CoopRogueCombos;
namespace ra = CoopRogueArsenal;

TEST_CASE("rogue make P1: chu fuse at 1 m or 3 s") {
    CHECK_FALSE(re::ChuFuse(0, std::nullopt));
    CHECK_FALSE(re::ChuFuse(2999, std::nullopt));
    CHECK(re::ChuFuse(3000, std::nullopt));          // (3 s after made, enemy or not)
    CHECK(re::ChuFuse(100, 1.0f));                   // within 1 m of an enemy
    CHECK(re::ChuFuse(100, 0.2f));
    CHECK_FALSE(re::ChuFuse(100, 1.01f));
    CHECK(re::ChuFuse(4000, 9.0f));
    static_assert(re::kChuFuseMs == 3000);
    // the chu rows' orders carry the fuse, any other's none
    const std::vector<re::Vec3> foes{{0.0f, 0.0f, 6.0f}};
    for (const auto& o : rc::Orders(*ra::Find("chu_pack"), {0.0f, 0.0f, 0.0f}, std::nullopt, foes, 2, 3)) {
        CHECK(o.thing == "Item_Bombchu");
        CHECK(o.fuse);
        CHECK_FALSE(o.set_off);
    }
    for (const auto& o : rc::Orders(*ra::Find("bomb_bloom"), {0.0f, 0.0f, 0.0f}, std::nullopt, foes, 1, 1)) {
        CHECK_FALSE(o.fuse);
    }
}

TEST_CASE("rogue make P1: area fire: nearest first, at most count, within radius") {
    const re::Vec3 link{0.0f, 0.0f, 0.0f};
    const std::vector<re::Vec3> foes{{0.0f, 0.0f, 3.5f}, {0.0f, 0.0f, 9.0f}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 2.0f}};
    CHECK(re::AreaTargets(link, foes, 4.0f, 9) == std::vector<int>{2, 3, 0});   // (9 m: out of reach)
    CHECK(re::AreaTargets(link, foes, 4.0f, 2) == std::vector<int>{2, 3});
    CHECK(re::AreaTargets(link, foes, 0.5f, 9).empty());
    CHECK(re::AreaTargets(link, {}, 4.0f, 9).empty());
    CHECK(re::AreaTargets(link, foes, 4.0f, 0).empty());
    // megaton_tremor's fire: one set-off bomb in front of each enemy within 4 m (never at Link), at most count x 3
    const ra::Row& tremor = *ra::Find("megaton_tremor");
    const auto orders = rc::Orders(tremor, link, std::nullopt, foes, 1, 1);
    REQUIRE(orders.size() == 3);
    const int want[] = {2, 3, 0};
    for (std::size_t i = 0; i < orders.size(); ++i) {
        CHECK(orders[i].thing == "Item_Bomb");
        CHECK(orders[i].set_off);
        CHECK(orders[i].order.target == want[i]);
        CHECK(orders[i].order.at == foes[static_cast<std::size_t>(want[i])]);   // (on the enemy, never at Link)
    }
    CHECK(rc::Orders(tremor, link, std::nullopt, {{0.0f, 0.0f, 9.0f}}, 1, 1).empty());   // (no foe in reach: none)
    const auto areas = rc::Areas(tremor, 1);
    REQUIRE(areas.size() == 1);
    CHECK(areas[0].cond == CoopCondProofs::kStun);
    CHECK(areas[0].radius_dm == ra::kShockAreaDm);
    CHECK(areas[0].most == 3);
    // Din's Ember: nothing made, the burn on the area
    CHECK(rc::Orders(*ra::Find("dins_ember"), link, std::nullopt, foes, 1, 1).empty());
    REQUIRE(rc::Areas(*ra::Find("dins_ember"), 1).size() == 1);
    CHECK(rc::Areas(*ra::Find("dins_ember"), 1)[0].cond == CoopCondProofs::kBurning);
    // Sunburst (nut + dome parts): the nut still made, both the stun and the burn on the area
    const auto sun = rc::Orders(*ra::Find("sunburst"), link, std::nullopt, foes, 2, 1);
    REQUIRE(sun.size() == 1);
    CHECK(sun[0].thing == "Item_DekuNut");
    const auto sun_areas = rc::Areas(*ra::Find("sunburst"), 1);
    REQUIRE(sun_areas.size() == 2);
    CHECK(sun_areas[0].cond == CoopCondProofs::kStun);
    CHECK(sun_areas[1].cond == CoopCondProofs::kBurning);
    CHECK(rc::Areas(*ra::Find("bomb_bloom"), 1).empty());   // (no carrier area)
}

TEST_CASE("rogue make P1: at LiveCap a condition row still fires (count 0), any other waits") {
    re::Runner r;
    REQUIRE(r.Arm("dins_ember", 1) == re::Runner::Armed::ok);
    const auto f = r.Step(0, {}, 12, 12);
    REQUIRE(f);
    CHECK(f->count == 0);
    re::Runner b;
    REQUIRE(b.Arm("bomb_bloom", 1) == re::Runner::Armed::ok);
    CHECK_FALSE(b.Step(0, {}, 12, 12));
    CHECK(b.Step(1, {}, 11, 12));   // (its timer was kept ready)
}

TEST_CASE("rogue make owner-request: a stagger at the foes is rings, one bomb on each of the nearest three per ring") {
    const re::Vec3 link{0.0f, 0.0f, 0.0f};
    const std::vector<re::Vec3> one{{0.0f, 0.0f, 2.0f}};
    const ra::Row& tremor = *ra::Find("megaton_tremor");
    const auto l4 = rc::Orders(tremor, link, std::nullopt, one, 2, 4);
    REQUIRE(l4.size() == 2);   // (one enemy takes both rings: L4 deals twice L3)
    CHECK(l4[0].order.delay_ms == 0);
    CHECK(l4[1].order.delay_ms == 400);
    CHECK(l4[1].order.at == one[0]);
    CHECK(rc::Orders(tremor, link, std::nullopt, one, 1, 3).size() == 1);
    const std::vector<re::Vec3> five{{0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 1.5f}, {0.0f, 0.0f, 2.0f}, {0.0f, 0.0f, 2.5f},
                                     {0.0f, 0.0f, 3.0f}};
    const auto many = rc::Orders(tremor, link, std::nullopt, five, 2, 5);
    REQUIRE(many.size() == 6);   // (the most bombs as before: 2 x 3)
    CHECK(many[2].order.delay_ms == 0);
    CHECK(many[3].order.delay_ms == 400);
    CHECK(many[3].order.target == many[0].order.target);
    CHECK(rc::Orders(*ra::Find("shatter"), link, std::nullopt, one, 2, 1).size() == 2);
    const auto areas = rc::Areas(tremor, 5);
    REQUIRE(areas.size() == 1);
    CHECK(areas[0].most == 3);   // (the rings' own enemies)
    // no stagger: one bomb on each enemy, as before (mountain_roar's wave part, ward_breaker)
    CHECK(rc::Orders(*ra::Find("ward_breaker"), link, std::nullopt, five, 1, 1).size() == 3);
}
