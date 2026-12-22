// Tests for a randomizer's Gold Skulltula items (lichii/hook/coop_gs_item.h, design-rando-gs-item-stays-0152).
#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "coop_game_build.h"
#include "coop_gs_item.h"
#include "coop_world.h"

using namespace CoopGsItem;

namespace {

constexpr std::uint64_t kAt = 0x2100;

Seen At(std::uint32_t state, std::uint32_t life = 0) {
    Seen s;
    s.address = kAt;
    s.name = "Obj_Bomb_GS";
    s.stamp = {1, 2, 3};
    s.placement = 0xabc;
    s.member_state = state;
    s.life_word = life;
    s.ready = true;
    return s;
}

// How often `walks` walks of `s` ask.
unsigned Asks(Items& items, const Seen& s, unsigned walks) {
    unsigned n = 0;
    for (unsigned i = 0; i < walks; ++i) n += items.Step(s) ? 1 : 0;
    return n;
}

bool Said(const std::vector<std::string>& lines, const std::string& text) {
    for (const auto& line : lines) {
        if (line.find(text) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

TEST_CASE("gs item: the randomizer's names only") {
    CHECK(IsGsItem("Obj_Bomb_GS"));
    CHECK(IsGsItem("Obj_Token_Gold_GS"));
    // Since the randomizer's v0.7.0 every Skulltula's item is the hanging kind (fix-gs-hanging-item-0152).
    CHECK(IsGsItem("Obj_Bomb_GH"));
    CHECK(IsGsItem("Obj_Range_Bow_GH"));
    CHECK(IsGsItem("Obj_OOTRR_SmallKey_FireTemple_GH"));
    CHECK(IsGsItem("Obj_Melody_SariaSong_GH"));
    CHECK(IsGsItem("Obj_AP_0123456789ab_GH"));
    CHECK_FALSE(IsGsItem("_GH"));
    CHECK_FALSE(IsGsItem("Obj_GH"));
    CHECK_FALSE(IsGsItem("Obj_GS"));
    CHECK_FALSE(IsGsItem("Enemy_Skulltula_Gold_GH"));
    CHECK_FALSE(IsGsItem("Obj_Token_Gold_Fall"));  // a pot's token, no Skulltula's
    CHECK_FALSE(IsGsItem("Obj_Bomb_GH_Fall"));
    CHECK_FALSE(IsGsItem("Obj_Bomb"));
    CHECK_FALSE(IsGsItem("_GS"));
    CHECK_FALSE(IsGsItem("Obj_Token_Gold"));
    CHECK_FALSE(IsGsItem(""));
}

TEST_CASE("gs item: the stays fix and the world sync know the same names") {
    for (const char* name : {"Obj_Bomb_GH", "Obj_Bomb_GS", "Obj_Token_Gold_GS", "Obj_Token_Gold", "Obj_Token_Gold_Fall",
                             "Obj_Bomb", "Obj_GH", "Obj_GS", "_GH", "_GS", "Enemy_Skulltula_Gold", ""}) {
        CAPTURE(name);
        CHECK(IsGsItem(name) == CoopWorld::IsSeedGoldDrop(name));
    }
}

TEST_CASE("gs item: a hanging one first seen after its get event (a scene reload, a join) is ended too") {
    Items items;
    Seen s = At(kEventEnded);
    s.name = "Obj_Bomb_GH";
    CHECK(Asks(items, s, kGsGrace - 1) == 0);
    CHECK(items.Step(s));
    CHECK(Said(items.TakeLines(), "Obj_Bomb_GH 0x2100"));
}

TEST_CASE("gs item: alive after its get event, its death is asked once the game had its time") {
    Items items;
    CHECK(Asks(items, At(0), 50) == 0);  // it lies there, not touched
    CHECK(Asks(items, At(1), 2) == 0);
    CHECK(Asks(items, At(kEventRunning), 40) == 0);
    CHECK(Asks(items, At(kEventEnded), kGsGrace - 1) == 0);
    CHECK(items.Step(At(kEventEnded)));
    const auto lines = items.TakeLines();
    CHECK(Said(lines, "Obj_Bomb_GS 0x2100 (placement 0000000000000abc) seen"));
    CHECK(Said(lines, "member state 1->3"));
    CHECK(Said(lines, "alive 5 walks after its get event (life 00000000 refuse 0)"));
    items.Keep({});
    CHECK(items.Empty());
    CHECK(Said(items.TakeLines(), "gone after our ask"));
}

TEST_CASE("gs item: a death already asked, or no get event: never asked") {
    for (const std::uint32_t reason : {4u, 10u}) {
        Items items;
        items.Step(At(kEventRunning));
        CHECK(Asks(items, At(kEventEnded, 1 | 2 | reason << 4), 200) == 0);
        // Asked before and over, the actor still there (no step runs): the game asks again, and so do we.
        Items over;
        over.Step(At(kEventRunning));
        CHECK(Asks(over, At(kEventEnded, 1 | reason << 4), kGsGrace) == 1);
    }
    CHECK_FALSE(DeathAsked(0x4000));
    CHECK_FALSE(DeathAsked(0x2003));
    CHECK(DeathAsked(0x4003));
    Items items;
    CHECK(Asks(items, At(0), 200) == 0);
    CHECK(Asks(items, At(1), 200) == 0);
    CHECK(Asks(items, At(2), 200) == 0);
}

TEST_CASE("gs item: gone by the game's own death: nothing asked, nothing said") {
    Items items;
    items.Step(At(kEventRunning));
    CHECK(Asks(items, At(kEventEnded), kGsGrace - 1) == 0);
    items.TakeLines();
    items.Keep({});
    CHECK(items.Empty());
    CHECK(items.TakeLines().empty());
}

TEST_CASE("gs item: refused: asked again every few walks, then left alone") {
    Items items;
    items.Step(At(kEventRunning));
    CHECK(Asks(items, At(kEventEnded), kGsGrace) == 1);
    CHECK(Asks(items, At(kEventEnded), kGsAskEvery - 1) == 0);
    CHECK(items.Step(At(kEventEnded)));
    CHECK(Asks(items, At(kEventEnded), 500) == kGsAskMost - 2);
    unsigned left = 0;
    for (const auto& line : items.TakeLines()) {
        left += line.find("still alive after 12 asks") != std::string::npos ? 1 : 0;
    }
    CHECK(left == 1);
}

TEST_CASE("gs item: the event's end between two walks counts, and a second event starts the count again") {
    Items items;
    items.Step(At(kEventRunning));
    CHECK(Asks(items, At(0), kGsGrace) == 1);  // 4 never seen
    items.Step(At(kEventRunning));
    CHECK(Asks(items, At(0), kGsGrace - 1) == 0);
    CHECK(items.Step(At(0)));
}

TEST_CASE("gs item: first seen when its event is over (the game's own end state): asked") {
    Items items;
    CHECK(Asks(items, At(kEventEnded), kGsGrace) == 1);
}

TEST_CASE("gs item: another actor at its address is a new one, and asleep or unread nothing is counted") {
    Items items;
    items.Step(At(kEventRunning));
    Seen other = At(0);
    other.stamp = {1, 2, 4};
    CHECK(Asks(items, other, 200) == 0);

    Items asleep;
    asleep.Step(At(kEventRunning));
    Seen s = At(0);
    s.ready = false;
    CHECK(Asks(asleep, s, 200) == 0);
    CHECK(Asks(asleep, At(0), kGsGrace) == 1);
}

TEST_CASE("gs item: the game's death function is main+0x3a8bb0 (flat address 0x803c8bb0 less the file's 0x80020000)") {
    CHECK(CoopGameBuild::kBuilds[0].main.request_death == 0x803c8bb0ull - 0x80020000ull);
    CHECK(kDeathLifeDepleted == 10);
}
