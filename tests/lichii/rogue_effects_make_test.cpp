// Trial of Courage P1b (lichii/hook/coop_rogue_effects_make.h): the effect copies' rule (design N4).
#include <doctest/doctest.h>

#include "coop_rogue_arsenal.h"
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
        CHECK((r.look.empty() || r.block == CoopRogueArsenal::Block::make));
    }
}
