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
    for (unsigned i = 0; i < walks; ++i) n += items.Step(s).ask ? 1 : 0;
    return n;
}

// An ammo item of a seed that hangs, awake, its pickup component read.
Seen Ammo(std::uint32_t life = 0, std::uint32_t flags = 0, const char* name = "Obj_Bomb_GH") {
    Seen s = At(0, life);
    s.name = name;
    s.awake = true;
    s.pickup = 0x5000;
    s.pickup_owner = kAt;
    s.pickup_flags = flags;
    return s;
}
constexpr std::uint32_t kDying4 = 1 | 2 | 4 << 4;
constexpr std::uint32_t kDying10 = 1 | 2 | 10 << 4;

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
    CHECK(items.Step(s).ask);
    CHECK(Said(items.TakeLines(), "Obj_Bomb_GH 0x2100"));
}

TEST_CASE("gs item: alive after its get event, its death is asked once the game had its time") {
    Items items;
    CHECK(Asks(items, At(0), 50) == 0);  // it lies there, not touched
    CHECK(Asks(items, At(1), 2) == 0);
    CHECK(Asks(items, At(kEventRunning), 40) == 0);
    CHECK(Asks(items, At(kEventEnded), kGsGrace - 1) == 0);
    CHECK(items.Step(At(kEventEnded)).ask);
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
    CHECK(items.Step(At(kEventEnded)).ask);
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
    CHECK(items.Step(At(0)).ask);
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

TEST_CASE("gs item: the ammo kinds the randomizer made quiet, in both its suffixes") {
    for (const std::string base : {"Obj_Bomb", "Obj_ArrowBundle_Small", "Obj_ArrowBundle_Medium", "Obj_ArrowBundle_Large",
                                   "Obj_DekuSeed"}) {
        CAPTURE(base);
        CHECK(IsQuietAmmoKit(base + "_GH"));
        CHECK(IsQuietAmmoKit(base + "_GS"));
        CHECK_FALSE(IsQuietAmmoKit(base));
    }
    for (const char* name : {"Obj_Rupee_Red_GH", "Obj_Bombchu_GH", "Obj_DekuNut_GH", "Obj_DekuStick_GH", "Obj_Token_Gold",
                             "Obj_Token_Gold_GS", "Obj_Bomb_GH_GS", "_GH", ""}) {
        CAPTURE(name);
        CHECK_FALSE(IsQuietAmmoKit(name));
    }
}

TEST_CASE("gs item: ammo: its event-played bit is wanted until it is read set, said once") {
    Items items;
    CHECK(items.Step(Ammo(0, 0x11)).flag);
    CHECK(items.Step(Ammo(0, 0x11)).flag);  // the write was dropped (the actor asleep in that frame)
    CHECK_FALSE(items.Step(Ammo(0, 0x11 | kEventPlayed)).flag);
    unsigned said = 0;
    for (const auto& line : items.TakeLines()) {
        said += line.find("pickup flags 00000011, event-played bit set") != std::string::npos ? 1 : 0;
    }
    CHECK(said == 1);
    // Another actor at the address is a new one.
    Seen other = Ammo();
    other.stamp = {1, 2, 4};
    CHECK(items.Step(other).flag);

    Items set;  // the game set it itself (its get event played)
    CHECK_FALSE(set.Step(Ammo(0, kEventPlayed)).flag);
    Items asleep;
    Seen s = Ammo();
    s.awake = false;
    CHECK_FALSE(asleep.Step(s).flag);
    CHECK(asleep.Step(Ammo()).flag);
}

TEST_CASE("gs item: ammo: no pickup component of its own: no write, one line, left to the net") {
    for (const bool none : {true, false}) {
        Items items;
        Seen s = Ammo();
        (none ? s.pickup : s.pickup_owner) = none ? 0 : 0x9999;
        if (none) s.pickup_owner = 0;
        for (int i = 0; i < 50; ++i) CHECK_FALSE(items.Step(s).flag);
        unsigned said = 0;
        for (const auto& line : items.TakeLines()) {
            said += line.find("no pickup component (owner ") != std::string::npos ? 1 : 0;
        }
        CHECK(said == 1);
    }
}

TEST_CASE("gs item: ammo taken with no room: gone by the game's own death, said once") {
    Items items;
    items.Step(Ammo());
    items.Step(Ammo(kDying10, kEventPlayed));
    items.TakeLines();
    items.Keep({});
    CHECK(Said(items.TakeLines(), "ended with no get event (life 000000a3): taken with no room"));
    // Its death between two walks looks like a scene left.
    items.Step(Ammo());
    items.TakeLines();
    items.Keep({});
    CHECK(Said(items.TakeLines(), "or the scene was left"));
    // With room its get event played: nothing said.
    items.Step(Ammo());
    Seen event = Ammo(0, kEventPlayed);
    event.member_state = kEventRunning;
    items.Step(event);
    items.TakeLines();
    items.Keep({});
    CHECK(items.TakeLines().empty());
}

TEST_CASE("gs item: net: any seed item dying as picked up for 5 walks is deleted once") {
    for (const char* name : {"Obj_Bomb_GH", "Obj_Rupee_Red_GH", "Obj_Token_Gold_GS"}) {
        CAPTURE(name);
        Items items;
        const Seen s = Ammo(kDying4, 0, name);
        for (unsigned i = 1; i < kStuckWalks; ++i) {
            const Want w = items.Step(s);
            CHECK_FALSE(w.remove);
            CHECK_FALSE(w.flag);  // too late for the bit
            CHECK_FALSE(w.ask);
        }
        CHECK(items.Step(s).remove);
        CHECK(Said(items.TakeLines(), "dying with reason 4 for 5 walks (life 00000043, flags 00000000): removed"));
        for (int i = 0; i < 50; ++i) {
            const Want w = items.Step(s);
            CHECK_FALSE(w.remove);
            CHECK_FALSE(w.ask);
        }
        unsigned left = 0;
        for (const auto& line : items.TakeLines()) {
            left += line.find("still there 5 walks after the delete: left alone") != std::string::npos ? 1 : 0;
        }
        CHECK(left == 1);
        items.Keep({});
        CHECK(Said(items.TakeLines(), "gone after our delete"));
    }
}

TEST_CASE("gs item: net: not for reason 10, a death over, or a death that ends in time") {
    CHECK(DyingPickedUp(kDying4));
    CHECK_FALSE(DyingPickedUp(kDying10));
    CHECK_FALSE(DyingPickedUp(1 | 4 << 4));  // asked before and over
    CHECK_FALSE(DyingPickedUp(0));
    for (const std::uint32_t life : {kDying10, 1u | 4u << 4, 0u}) {
        Items items;
        for (int i = 0; i < 200; ++i) CHECK_FALSE(items.Step(Ammo(life, kEventPlayed)).remove);
    }
    Items items;  // 4 walks, then not: counted anew
    for (int round = 0; round < 3; ++round) {
        for (unsigned i = 1; i < kStuckWalks; ++i) CHECK_FALSE(items.Step(Ammo(kDying4)).remove);
        CHECK_FALSE(items.Step(Ammo(0)).remove);
    }
}

TEST_CASE("gs item: a kind with its get event left on never gets the bit") {
    Items items;
    CHECK_FALSE(items.Step(Ammo(0, 0, "Obj_Bombchu_GH")).flag);
    CHECK_FALSE(items.Step(Ammo(0, 0, "Obj_Rupee_Red_GH")).flag);
}

TEST_CASE("gs item: solo walks the actors only with a seed (fix-audit-low-0152)") {
    using CoopGsItem::SoloWalks;
    CHECK_FALSE(SoloWalks(false, false, true, false));  // the plain game's events: no walk
    CHECK(SoloWalks(false, false, true, true));         // a seed's: the get event's window
    CHECK_FALSE(SoloWalks(false, false, false, true));
    CHECK(SoloWalks(true, false, false, false));  // an item followed is followed to its end
    CHECK(SoloWalks(false, true, false, true));   // shuffled Skulltulas: always
}
