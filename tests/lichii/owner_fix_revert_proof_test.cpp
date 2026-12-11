// test-owner-fix-revert-proof-0141: the owner's fixes whose deciding line sat in game glue (not built into coop_tests),
// held here through the pure function each decision was moved into. Each case goes red when its fix is taken out.
#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "coop_enemy_forms_ui.h"
#include "coop_form_copies.h"
#include "coop_form_scream_game.h"
#include "coop_pvp_stun.h"

TEST_CASE("owner fix revert proof: fix-owner8-swap-camera, OnPad keeps the right stick from the camera on keep_right") {
    using CoopEnemyFormsUi::StickToGame;
    using Out = CoopEnemyFormsUi::Strip::Out;
    const auto run = [](const Out& o, bool armed) {
        std::int32_t s[4] = {11, 12, 13, 14};
        StickToGame(o, armed, s);
        return std::array<std::int32_t, 4>{s[0], s[1], s[2], s[3]};
    };
    Out none;
    Out keep;
    keep.keep_right = true;
    Out eat;
    eat.eat = true;
    // Nothing asked: the game gets both sticks (co-op idle, Solo with no strip hold: the old path).
    CHECK(run(none, true) == std::array<std::int32_t, 4>{11, 12, 13, 14});
    CHECK(run(none, false) == std::array<std::int32_t, 4>{11, 12, 13, 14});
    // keep_right, armed or not (the hold before it opens, the let go with the stick still out): the right stick only.
    CHECK(run(keep, true) == std::array<std::int32_t, 4>{11, 12, 0, 0});
    CHECK(run(keep, false) == std::array<std::int32_t, 4>{11, 12, 0, 0});
    // An open strip (row 467) while armed: both sticks; unarmed the eat is not the sticks' (as OnPad had it).
    CHECK(run(eat, true) == std::array<std::int32_t, 4>{0, 0, 0, 0});
    CHECK(run(eat, false) == std::array<std::int32_t, 4>{11, 12, 13, 14});
}

TEST_CASE("owner fix revert proof: fix-owner8-form-attacks, only a landed, hurting ice or fire hit on our Link holds him") {
    using namespace CoopFormCopies;
    FoeHit h;
    h.player = 2;
    h.amount = 4;
    h.life_after = 12;
    h.verb = 112;
    CHECK(HeldStatusOf(h, "Enemy_Freezard") == HitStatus::frozen);
    CHECK(HeldStatusOf(h, "Enemy_Dodongo") == HitStatus::burning);
    CHECK(HeldStatusOf(h, "Enemy_Stalfos") == HitStatus::none);  // (no state of its own)
    FoeHit miss = h;
    miss.miss.emplace();
    CHECK(HeldStatusOf(miss, "Enemy_Freezard") == HitStatus::none);
    FoeHit nothing = h;
    nothing.amount = 0;
    CHECK(HeldStatusOf(nothing, "Enemy_Freezard") == HitStatus::none);
    FoeHit form = h;
    form.on_form = true;  // (a formed Link: the form's own reaction, never ours)
    CHECK(HeldStatusOf(form, "Enemy_Freezard") == HitStatus::none);
    FoeHit dead = h;
    dead.life_after = 0;  // (a lethal hit is the down path)
    CHECK(HeldStatusOf(dead, "Enemy_Freezard") == HitStatus::none);
    FoeHit unread = h;
    unread.life_after.reset();  // (life not read: as alive)
    CHECK(HeldStatusOf(unread, "Enemy_Freezard") == HitStatus::frozen);
}

TEST_CASE("owner fix revert proof: fix-owner8-form-attacks, the blue stun look only on our Link's Paralyze round") {
    using namespace CoopPvpStun;
    Round idle;
    CHECK_FALSE(LinkStunLook(idle));  // (no round: co-op idle, Solo)
    for (const Reaction r : {Reaction::paralyze, Reaction::sleep_paralysis, Reaction::frozen, Reaction::burning}) {
        CAPTURE(static_cast<int>(r));
        Round link;
        REQUIRE(link.Start(1000, 3, 0, Mode::link, false, r));
        CHECK(LinkStunLook(link) == (r == Reaction::paralyze));
        Round form;
        REQUIRE(form.Start(1000, 3, 0, Mode::form, false, r));
        CHECK_FALSE(LinkStunLook(form));
    }
}

TEST_CASE("owner fix revert proof: fix-redead-ability-effects-0141, the scream reaches real enemies nearest first") {
    using CoopFormScream::Foe;
    using CoopFormScream::ReachedBy;
    const std::array<float, 3> at{10, 2, 20};
    const auto foe = [](std::uint64_t actor, float x) { return Foe{actor, 0, 0, {x, 2, 20}}; };
    const std::vector<Foe> foes{foe(0x30, 14), foe(0x10, 11), foe(0, 10.5f), foe(0x20, 12), foe(0x40, 30),
                                foe(0x50, 10.2f)};
    const auto none = [](std::uint64_t) { return false; };
    auto got = ReachedBy(at, std::nullopt, foes, none);
    REQUIRE(got.size() == 4);  // (0x40 is 20 m away; actor 0 never)
    CHECK(got[0].actor == 0x50);
    CHECK(got[1].actor == 0x10);
    CHECK(got[2].actor == 0x20);
    CHECK(got[3].actor == 0x30);
    // Our own form and another player's Foe copy are Enemy_* actors too: never asked.
    got = ReachedBy(at, std::nullopt, foes, [](std::uint64_t a) { return a == 0x50 || a == 0x20; });
    REQUIRE(got.size() == 2);
    CHECK(got[0].actor == 0x10);
    CHECK(got[1].actor == 0x30);
    // At most kMaxTargets.
    std::vector<Foe> many;
    for (std::uint64_t i = 1; i <= CoopFormScream::kMaxTargets + 3; ++i) many.push_back(foe(i, 10.0f + 0.1f * i));
    got = ReachedBy(at, std::nullopt, many, none);
    CHECK(got.size() == CoopFormScream::kMaxTargets);
    CHECK(got.front().actor == 1);
}
