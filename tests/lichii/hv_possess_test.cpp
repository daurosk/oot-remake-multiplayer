// SPDX-License-Identifier: GPL-3.0-or-later
#include <doctest/doctest.h>

#include "coop_enemy_forms.h"
#include "coop_form_anchor.h"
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
    // Bonus life: a lower life given back reads as a fresh hit on the server, which would refuse the press 3 s.
    CHECK(hp::Ended(Id(7), false, 0, true, true).reason == proto::PossessReason::forced);
    CHECK(hp::Ended(Id(7), true, 4, true, true).reason == proto::PossessReason::none);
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

TEST_CASE("heroes villains possess: the carried enemy's bodies leave the form's layers, and get them back") {
    // fix-form-floor: the hidden enemy is carried onto our Link's place inside the form. With its entity bodies on the
    // Character layer (the form's) the two pushed each other every physics step and the form sank into the floor.
    namespace fa = CoopFormAnchor;
    constexpr std::uint64_t kGround = 1ull << 2;
    const std::uint64_t enemy = kGround | fa::addr::kCharacterBit | fa::addr::kPlayerBit;
    hp::CarriedBodies bodies;
    const auto off = bodies.Step(true, {{0xb0, enemy, true}});
    REQUIRE(off.size() == 1);
    CHECK(off[0].first == 0xb0);
    CHECK((off[0].second & fa::addr::kCharacterBit) == 0);  // (the form's body: no push)
    CHECK((off[0].second & fa::addr::kPlayerBit) == 0);     // (our hidden Link's, and the form's with F1b)
    CHECK((off[0].second & kGround) != 0);                  // (the ground kept)
    CHECK(bodies.Kept());
    // Every carried frame: a mask the game wrote back is taken off again; one already off asks nothing.
    CHECK(bodies.Step(true, {{0xb0, off[0].second, true}}).empty());
    // The end, before the put-back: the kept mask back, nothing kept after.
    const auto back = bodies.Step(false, {{0xb0, off[0].second, true}});
    REQUIRE(back.size() == 1);
    CHECK(back[0] == fa::EntityOff::Set{0xb0, enemy});
    CHECK_FALSE(bodies.Kept());
}

TEST_CASE("heroes villains possess: a give-back chain cut by the call cap is resumed, every mask comes back") {
    // fix-form-floor-2: the frame's call cap (256) can cut a chain. Back cleared the kept masks when it built the
    // chain, so rebuilding next frame found nothing and the bodies not yet called stayed off the layers for good.
    namespace fa = CoopFormAnchor;
    constexpr std::size_t kCap = 256;
    constexpr std::size_t kBodies = 300;
    const std::uint64_t enemy = (1ull << 2) | fa::addr::kCharacterBit | fa::addr::kPlayerBit;
    std::vector<fa::EntityOff::Body> now;
    for (std::size_t i = 0; i < kBodies; ++i) now.push_back({0x1000 + i * 0x10, enemy, true});
    hp::CarriedBodies bodies;
    // Off chain: made in full over frames (a cut one is dropped and asked again from the bodies read).
    std::size_t made = 0;
    while (made < kBodies) {
        const std::size_t n = bodies.Begin(true, now);
        REQUIRE(n > 0);
        for (std::size_t c = 0; c < kCap && bodies.Next(); ++c) {
            const auto set = *bodies.Next();
            for (auto& b : now) {
                if (b.body == set.first) b.mask = set.second;
            }
            bodies.Done();
            ++made;
        }
        bodies.FrameCut();
    }
    CHECK(bodies.Begin(true, now) == 0);  // every body is off: nothing more to ask
    // Back chain: cut by the cap, frame after frame, until every mask is back.
    std::size_t back = 0;
    std::size_t frames = 0;
    CHECK(bodies.Begin(false, now) == kBodies);
    while (bodies.BackPending() && frames < 5) {
        ++frames;
        for (std::size_t c = 0; c < kCap && bodies.Next(); ++c) {
            const auto set = *bodies.Next();
            CHECK(set.second == enemy);
            for (auto& b : now) {
                if (b.body == set.first) b.mask = set.second;
            }
            bodies.Done();
            ++back;
        }
        bodies.FrameCut();                 // (the cap ended the frame)
        if (bodies.BackPending()) {        // the next frame: the same chain, not a rebuild from nothing
            CHECK(bodies.Begin(false, now) == kBodies - back);
        }
    }
    CHECK(back == kBodies);
    CHECK(frames == 2);
    for (const auto& b : now) CHECK(b.mask == enemy);
    CHECK_FALSE(bodies.Kept());
}

TEST_CASE("heroes villains possess: an enemy that unloads mid give-back chain leaves no call on its bodies") {
    // fix-form-floor-2: a cut give-back chain is resumed next frame, but only after the glue found the enemy still
    // there. Gone: Reset (coop_heroes_villains_game.cpp Possessing) drops the chain, so no setter runs on freed bodies.
    namespace fa = CoopFormAnchor;
    const std::uint64_t enemy = (1ull << 2) | fa::addr::kCharacterBit | fa::addr::kPlayerBit;
    std::vector<fa::EntityOff::Body> now;
    for (std::size_t i = 0; i < 10; ++i) now.push_back({0x2000 + i * 0x10, enemy, true});
    hp::CarriedBodies bodies;
    for (const auto& c : bodies.Step(true, now)) {
        for (auto& b : now) {
            if (b.body == c.first) b.mask = c.second;
        }
    }
    REQUIRE(bodies.Begin(false, now) == 10);
    for (int i = 0; i < 4; ++i) bodies.Done();  // (the cap cut the frame after 4 calls)
    bodies.FrameCut();
    REQUIRE(bodies.BackPending());
    bodies.Reset();  // (the enemy unloaded before the next frame)
    CHECK_FALSE(bodies.BackPending());
    CHECK_FALSE(bodies.Next());
    CHECK_FALSE(bodies.Kept());
    CHECK(bodies.Begin(false, {}) == 0);  // (nothing left to resume, nothing rebuilt)
}

TEST_CASE("heroes villains possess: an untakeable touched enemy is said once per actor per 5 s") {
    hp::UntakeableNote note;
    CHECK(note.Due(0x100, 1000));
    CHECK_FALSE(note.Due(0x100, 1100));  // still touched: quiet
    CHECK(note.Due(0x200, 1100));        // another actor: its own line
    CHECK_FALSE(note.Due(0x100, 1000 + hp::kUntakeableEveryMs - 1));
    CHECK(note.Due(0x100, 1000 + hp::kUntakeableEveryMs));  // 5 s on: said again
    note.Reset();
    CHECK(note.Due(0x200, 1200));
    CHECK(hp::RefusedLine("Enemy_Skulltula", proto::PossessReason::kind, 0) ==
          "Not taken: Enemy_Skulltula (not a kind a Villain takes)");
}

TEST_CASE("heroes villains possess: a form held against stairs is said once, a walking form never") {
    hp::FormHeld held;
    const std::optional<std::array<float, 2>> north = std::array<float, 2>{0.0f, 1.0f};
    // Walking: 1 m/s along the ask, nothing said.
    for (std::uint64_t t = 0; t <= 4000; t += 100) {
        CHECK_FALSE(held.Step(t, {0.0f, 0.0f, static_cast<float>(t) / 1000.0f}, north));
    }
    held.Reset();
    // Held at z 5 (a step it cannot climb), sliding sideways: said once after kFormHeldMs, then quiet.
    int said = 0;
    std::optional<hp::FormHeldLine> first;
    for (std::uint64_t t = 0; t <= 6000; t += 100) {
        if (auto l = held.Step(t, {static_cast<float>(t) / 2000.0f, 1.0f, 5.0f}, north)) {
            ++said;
            if (!first) first = l;
        }
    }
    CHECK(said == 1);
    REQUIRE(first);
    CHECK(first->ms >= hp::kFormHeldMs);
    CHECK(first->made_m < hp::kFormHeldMadeM);
    // The stick let go: a new window; held again: said again.
    CHECK_FALSE(held.Step(7000, {0.0f, 1.0f, 5.0f}, std::nullopt));
    CHECK_FALSE(held.Step(7100, {0.0f, 1.0f, 5.0f}, north));
    CHECK(held.Step(8700, {0.0f, 1.0f, 5.0f}, north));
    // The ask turns: a new question.
    const std::optional<std::array<float, 2>> east = std::array<float, 2>{1.0f, 0.0f};
    CHECK_FALSE(held.Step(8800, {0.0f, 1.0f, 5.0f}, east));
    CHECK(held.Step(10400, {0.0f, 1.0f, 5.0f}, east));
}
