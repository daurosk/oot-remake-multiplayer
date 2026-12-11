// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include "coop_enemy_forms.h"
#include "coop_hv_possess.h"

namespace hp = CoopHvPossess;
namespace proto = coop::protocol;

namespace {
proto::PossessState State(std::uint8_t player, std::uint64_t id, proto::PossessStatus status) {
    proto::PossessState m;
    m.player_number = player;
    m.id.value = id;
    m.status = status;
    return m;
}
proto::ObjectId Id(std::uint64_t v) {
    proto::ObjectId id;
    id.value = v;
    return id;
}
}  // namespace

TEST_CASE("heroes villains possess: our ask answered") {
    using S = proto::PossessStatus;
    CHECK(hp::ActFor(State(2, 7, S::possessed), 2, Id(7), std::nullopt) == hp::Act::take);
    CHECK(hp::ActFor(State(2, 7, S::refused), 2, Id(7), std::nullopt) == hp::Act::refused);
    CHECK(hp::ActFor(State(2, 8, S::possessed), 2, Id(7), std::nullopt) == hp::Act::stale);  // not what we asked
    // A take that comes after our ask's timeout is released at once (the server would keep the lock).
    CHECK(hp::ActFor(State(2, 7, S::possessed), 2, std::nullopt, std::nullopt) == hp::Act::stale);
    CHECK(hp::ActFor(State(2, 7, S::possessed), 0, Id(7), std::nullopt) == hp::Act::none);  // not in a session
}

TEST_CASE("heroes villains possess: our possession ended, or kept after a hit") {
    using S = proto::PossessStatus;
    CHECK(hp::ActFor(State(2, 7, S::released), 2, std::nullopt, Id(7)) == hp::Act::end);
    CHECK(hp::ActFor(State(2, 7, S::died), 2, std::nullopt, Id(7)) == hp::Act::end);
    CHECK(hp::ActFor(State(2, 7, S::possessed), 2, std::nullopt, Id(7)) == hp::Act::none);
    CHECK(hp::ActFor(State(2, 9, S::released), 2, std::nullopt, Id(7)) == hp::Act::none);
}

TEST_CASE("heroes villains possess: another player's possession hides and shows our copy") {
    using S = proto::PossessStatus;
    CHECK(hp::ActFor(State(3, 7, S::possessed), 2, std::nullopt, std::nullopt) == hp::Act::hide_copy);
    CHECK(hp::ActFor(State(3, 7, S::released), 2, std::nullopt, std::nullopt) == hp::Act::show_copy);
    CHECK(hp::ActFor(State(3, 7, S::died), 2, std::nullopt, std::nullopt) == hp::Act::dead_copy);
    CHECK(hp::ActFor(State(3, 7, S::refused), 2, std::nullopt, std::nullopt) == hp::Act::none);
}

TEST_CASE("heroes villains possess: the messages and the killer") {
    const auto ask = hp::Ask(Id(7), "Enemy_Stalchild", {1, 2, 3}, 70000);
    CHECK(ask.kind == "Enemy_Stalchild");
    CHECK(ask.life == 0xffff);
    CHECK(ask.at[2] == 3.0f);
    CHECK(hp::Ended(Id(7), false, 4, true).killer == 0);
    CHECK(hp::Ended(Id(7), true, 4, false).status == proto::PossessStatus::died);
    CHECK(hp::Ended(Id(7), true, 4, false).killer == 4);
    CHECK(hp::Ended(Id(7), true, 4, false).reason == proto::PossessReason::none);
    // The player's own press is reason none (held 3 s after a hit); a door, a zone, an event or a gone enemy forced.
    CHECK(hp::Ended(Id(7), false, 0, true).reason == proto::PossessReason::none);
    CHECK(hp::Ended(Id(7), false, 0, false).reason == proto::PossessReason::forced);
    hp::LastHit hit;
    CHECK(hit.Killer(100) == 0);
    hit.Note(3, 1000);
    CHECK(hit.Killer(1000 + hp::LastHit::kKillerMs) == 3);
    CHECK(hit.Killer(1001 + hp::LastHit::kKillerMs) == 0);
}

TEST_CASE("heroes villains possess: the Villain variant's actor name") {
    CHECK(CoopEnemyForms::VillainActor("CoopForm_Stalchild") == "CoopFormVillain_Stalchild");
    CHECK(CoopEnemyForms::VillainActor("Enemy_Moblin") == "Enemy_Moblin");
}

TEST_CASE("heroes villains possess: the press is held 3 s after a hit, the game's ends never") {
    const std::uint64_t until = 1000 + CoopEnemyForms::kPossessNoLeaveMs;
    CHECK(CoopEnemyForms::PressHeld(true, false, 1000, until));
    CHECK(CoopEnemyForms::PressHeld(true, false, until - 1, until));
    CHECK_FALSE(CoopEnemyForms::PressHeld(true, false, until, until));
    CHECK_FALSE(CoopEnemyForms::PressHeld(true, true, 1000, until));   // EndForm (a gone enemy, the server)
    CHECK_FALSE(CoopEnemyForms::PressHeld(false, false, 1000, until)); // a plain form
}

TEST_CASE("heroes villains possess: the form's death does not down the Villain") {
    CHECK(CoopEnemyForms::OwesLethalLoss(CoopEnemyForms::Leave::form_dead, false));
    CHECK_FALSE(CoopEnemyForms::OwesLethalLoss(CoopEnemyForms::Leave::form_dead, true));
    CHECK_FALSE(CoopEnemyForms::OwesLethalLoss(CoopEnemyForms::Leave::button, false));
}

TEST_CASE("heroes villains possess: our copies are shown again when we leave the session") {
    CHECK_FALSE(hp::ShowCopy(false, 2));
    CHECK(hp::ShowCopy(true, 2));
    CHECK(hp::ShowCopy(false, 0));
}

// Lane NEXT2-114: "refused (reason 3)" said nothing; the log and the Villain's chat line name it.
TEST_CASE("hv possess: a refusal's reason is named, with the wait left") {
    CHECK(std::string(hp::ReasonText(proto::PossessReason::cooldown)) == "wait after the last take");
    CHECK(std::string(hp::ReasonText(proto::PossessReason::event_or_boss_room)) ==
          "an event, a boss room or out of bounds");
    for (int r = 0; r <= proto::kMaxPossessReason; ++r) {
        CHECK(std::string(hp::ReasonText(static_cast<proto::PossessReason>(r))) != "unknown");
    }
    CHECK(hp::RefusedLine("Enemy_Moblin", proto::PossessReason::cooldown, 25) ==
          "Not taken: Enemy_Moblin (wait after the last take, 2.5 s left)");
    CHECK(hp::RefusedLine("Enemy_Moblin", proto::PossessReason::range, 0) == "Not taken: Enemy_Moblin (out of reach)");
}

// fix-hv-sink (lane NEXT2-114): the form never started (Enemy forms off); the put-back moved the Moblin to the
// spirit's place, sunk under the floor by B (y 100 to 23.2 on both games).
TEST_CASE("hv possess: a take whose form never started puts the enemy back where it was taken") {
    const std::array<float, 3> taken_at{-16.9f, 100.0f, 2.0f};
    const std::array<float, 3> spirit{-16.7f, 95.0f, 0.8f};
    std::array<float, 3> at = taken_at;
    for (int frame = 0; frame < 300; ++frame) {  // 5 s of no form, the spirit sinking
        at = hp::FormPlace(at, spirit, false);
    }
    CHECK(at == taken_at);
    CHECK(hp::FormPlace(at, std::nullopt, true) == taken_at);
    // Once the form has been on, our Link is on the form's place: the enemy goes back there.
    const std::array<float, 3> form{-10.0f, 100.0f, 5.0f};
    CHECK(hp::FormPlace(at, form, true) == form);
}
