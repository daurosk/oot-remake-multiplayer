// SPDX-License-Identifier: GPL-3.0-or-later
// design-custom-models-0145 phase 1: the custom model value on MOD_DATA coop/skin (lichii/hook/coop_skins.h), the
// pack's list of installed models, and the planner's order skin > character > colour > Link.
#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "coop_native_player.h"
#include "coop_puppet.h"
#include "coop_skins.h"

namespace {
CoopSkins::Hash H(std::uint8_t b) {
    CoopSkins::Hash h{};
    h.fill(b);
    return h;
}
std::string Hex(std::uint8_t b) {
    static constexpr char kHex[] = "0123456789abcdef";
    std::string s;
    for (int i = 0; i < 32; ++i) {
        s.push_back(kHex[b >> 4]);
        s.push_back(kHex[b & 15]);
    }
    return s;
}
}  // namespace

TEST_CASE("custom models: the coop/skin value, written and read") {
    const CoopSkins::Value v{CoopSkins::kAdult | CoopSkins::kChild, H(0xAB), "SSLink"};
    const auto b = CoopSkins::Encode(v);
    REQUIRE(b.size() == 35 + 6);
    CHECK(b.size() <= 64);   // (MOD_DATA's limit)
    CHECK(b[0] == 1);
    CHECK(b[1] == 3);
    CHECK(b[34] == 6);
    CHECK(CoopSkins::Decode(b) == v);
    // The longest id: 55 bytes.
    CHECK(CoopSkins::Encode({2, H(1), std::string(20, 'a')}).size() == 55);
    SUBCASE("a bad value is dropped (a lying or newer client)") {
        auto bad = b;
        bad[0] = 2;   // another format
        CHECK_FALSE(CoopSkins::Decode(bad));
        bad = b;
        bad[1] = 0;   // no age
        CHECK_FALSE(CoopSkins::Decode(bad));
        bad = b;
        bad[1] = 4;
        CHECK_FALSE(CoopSkins::Decode(bad));
        bad = b;
        bad.pop_back();   // cut short
        CHECK_FALSE(CoopSkins::Decode(bad));
        bad = b;
        bad.push_back('x');   // longer than its id
        CHECK_FALSE(CoopSkins::Decode(bad));
        bad = b;
        bad.back() = '/';   // an id is letters and digits only (never a path)
        CHECK_FALSE(CoopSkins::Decode(bad));
        CHECK_FALSE(CoopSkins::Decode(std::vector<std::uint8_t>{}));
    }
    CHECK(CoopSkins::Encode({3, H(1), "bad id"}).empty());
    CHECK(CoopSkins::Encode({0, H(1), "Ok"}).empty());
}

TEST_CASE("custom models: the pack's installed models from coop_puppet.json") {
    const std::string manifest =
        R"({"actors": [{"actor": "CoopPuppet_Adult", "skin": null}], "test_skin": null, "skins": [)"
        R"({"id": "SS", "variants": ["Child", "Adult"], "models": {"Adult": "CoopSkin_SS_Adult"},)"
        R"( "actors": {"Child": "CoopPuppet_Child_Skin_SS", "Adult": "CoopPuppet_Adult_Skin_SS"}, "as": {"Adult": null},)"
        R"( "gear": {}, "self_files": {"Pack/Actor/Player_Adult.pack.zs": "coop_skin_self/SS/Player_Adult.pack.zs"},)"
        R"( "files": ["Tex/a \"b\".bntx.zs"], "sha256": ")" + Hex(0x11) + R"(", "renamed": {}, "form": "model"},)"
        R"( {"id": "Kid", "actors": {"Child": "CoopPuppet_Child_Skin_Kid"}, "sha256": ")" + Hex(0x22) + R"("},)"
        R"( {"id": "NoHash", "actors": {"Adult": "CoopPuppet_Adult_Skin_NoHash"}, "sha256": "zz"}],)"
        R"( "models_key": "k", "tunics": {"Red": ["x"]}})";
    const auto skins = CoopSkins::PackSkins(manifest);
    REQUIRE(skins.size() == 2);
    CHECK(skins[0] == CoopSkins::PackSkin{"SS", H(0x11), "CoopPuppet_Child_Skin_SS", "CoopPuppet_Adult_Skin_SS", {}, false});
    CHECK(skins[1] == CoopSkins::PackSkin{"Kid", H(0x22), "CoopPuppet_Child_Skin_Kid", "", {}, false});
    CHECK(CoopSkins::PackSkins(R"({"skins": []})").empty());
    CHECK(CoopSkins::PackSkins(R"({"actors": []})").empty());   // a pack before them
    CHECK(CoopSkins::PackSkins("not json").empty());
    SUBCASE("our own value: the model we wear, by id (case-blind), with the ages it has") {
        const auto own = CoopSkins::Own(skins, "ss");
        REQUIRE(own);
        CHECK(*own == CoopSkins::Value{3, H(0x11), "SS"});
        CHECK(CoopSkins::Own(skins, "Kid")->ages == CoopSkins::kChild);
        CHECK_FALSE(CoopSkins::Own(skins, "Gone"));   // left out at pack time
    }
    SUBCASE("what a viewer shows: its own skin of the same hash, at an age the model has") {
        CHECK(CoopSkins::ActorFor(skins, {3, H(0x11), "SS"}, true) == "CoopPuppet_Adult_Skin_SS");
        CHECK(CoopSkins::ActorFor(skins, {3, H(0x11), "Whatever"}, false) == "CoopPuppet_Child_Skin_SS");  // by hash
        CHECK(CoopSkins::ActorFor(skins, {3, H(0x33), "SS"}, true).empty());   // another version: not installed here
        CHECK(CoopSkins::ActorFor(skins, {1, H(0x11), "SS"}, true).empty());   // the wearer's model has no adult
        CHECK(CoopSkins::ActorFor(skins, {3, H(0x22), "Kid"}, true).empty());  // this pack's has no adult
    }
}

TEST_CASE("custom models: the planner shows a skin before a character, a colour and the real Player") {
    CoopPuppet::PlannerSettings s;
    s.native_player = true;
    s.character_files = {{7, 5}};
    s.character_actors = {"CoopPuppet_Adult_C005", "CoopPuppet_Child_C005"};
    s.skins = {{"SS", H(0x11), "CoopPuppet_Child_Skin_SS", "CoopPuppet_Adult_Skin_SS", {}, false}};
    using CoopPuppet::Planner;
    const std::optional<CoopSkins::Value> ss = CoopSkins::Value{3, H(0x11), "SS"};
    CHECK(Planner(s).ActorFor(true, 0xFF0000u, 7, std::nullopt, true, false, ss) == "CoopPuppet_Adult_Skin_SS");
    CHECK(Planner(s).ActorFor(false, std::nullopt, 0, std::nullopt, true, false, ss) == "CoopPuppet_Child_Skin_SS");
    // Not installed here (another hash): exactly what it would be without the model.
    const std::optional<CoopSkins::Value> other = CoopSkins::Value{3, H(0x99), "SS"};
    CHECK(Planner(s).ActorFor(true, std::nullopt, 7, std::nullopt, true, false, other) ==
          Planner(s).ActorFor(true, std::nullopt, 7, std::nullopt, true, false));
    CHECK(Planner(s).ActorFor(true, std::nullopt, 0, std::nullopt, true, false, other) == "CoopNative_Adult");
    SUBCASE("guards: the skin's quiet copy") {
        s.quiet_everywhere = true;
        CHECK(Planner(s).ActorFor(true, std::nullopt, 0, std::nullopt, true, false, ss) ==
              "CoopPuppet_AdultQuiet_Skin_SS");
    }
    SUBCASE("its create was refused here (the failed list): the puppet it would be without the model") {
        Planner p(s);
        p.SetFailedTunics({"CoopPuppet_Adult_Skin_SS"});
        CHECK(p.ActorFor(true, std::nullopt, 0, std::nullopt, true, false, ss) == "CoopNative_Adult");
        CHECK(p.ActorFor(false, std::nullopt, 0, std::nullopt, true, false, ss) == "CoopPuppet_Child_Skin_SS");
    }
    SUBCASE("no models in this pack (none installed, or LICHII_COOP_SKINS=0): as before") {
        s.skins.clear();
        CHECK(Planner(s).ActorFor(true, std::nullopt, 7, std::nullopt, true, false, ss) == "CoopPuppet_Adult_C005");
        CHECK(Planner(s).ActorFor(true, std::nullopt, 0, std::nullopt, true, false, ss) == "CoopNative_Adult");
    }
}

// ---- phase 3: parity (real Player copy, gear copies, pose, distinct models at once) ----

TEST_CASE("custom models P3: gear and form from coop_puppet.json") {
    const std::string manifest = R"({"skins": [{"id": "SS", "actors": {"Adult": "CoopPuppet_Adult_Skin_SS"}, "sha256": ")" +
                                 Hex(0x11) +
                                 R"(", "gear": {"Armor_Adult_Zora": "Armor_Adult_Zora_Skin_SS"}, "form": "model"},)"
                                 R"( {"id": "Dk", "actors": {"Adult": "CoopPuppet_Adult_Skin_Dk"}, "sha256": ")" +
                                 Hex(0x22) + R"(", "gear": {}, "form": "pack"}]})";
    const auto skins = CoopSkins::PackSkins(manifest);
    REQUIRE(skins.size() == 2);
    REQUIRE(skins[0].gear.size() == 1);
    CHECK(skins[0].gear[0] == std::pair<std::string, std::string>{"Armor_Adult_Zora", "Armor_Adult_Zora_Skin_SS"});
    CHECK_FALSE(skins[0].own_skeleton);
    CHECK(skins[1].own_skeleton);
    SUBCASE("a pack-form model's puppets take no pose copy, with every twin, a model-only one's do") {
        const auto own = CoopSkins::OwnSkeletonActors(skins);
        CHECK(own == std::vector<std::string>{"CoopPuppet_AdultQuiet_Skin_Dk", "CoopPuppet_Adult_Skin_Dk"});
        CHECK(CoopSkins::OwnSkeleton(own, "CoopPuppet_Adult_Skin_Dk"));
        CHECK(CoopSkins::OwnSkeleton(own, "CoopPuppet_Adult_Skin_Dk_Pvp"));
        CHECK(CoopSkins::OwnSkeleton(own, "CoopPuppet_AdultQuiet_Skin_Dk_NoLift"));
        CHECK_FALSE(CoopSkins::OwnSkeleton(own, "CoopPuppet_Adult_Skin_Dk2"));
        CHECK_FALSE(CoopSkins::OwnSkeleton(own, "CoopPuppet_Adult_Skin_SS"));
        CHECK_FALSE(CoopSkins::OwnSkeleton(own, "CoopPuppet_Adult"));
    }
}

TEST_CASE("custom models P3: a model's actors and its gear on its puppet") {
    CHECK(CoopSkins::IsActorOf("CoopPuppet_Adult_Skin_SS", "SS"));
    CHECK(CoopSkins::IsActorOf("CoopPuppet_ChildQuiet_Skin_SS_Carry", "SS"));
    CHECK(CoopSkins::IsActorOf("CoopNative_Adult_Skin_SS_Pvp", "SS"));
    CHECK_FALSE(CoopSkins::IsActorOf("CoopPuppet_Adult_Skin_SS2", "SS"));
    CHECK_FALSE(CoopSkins::IsActorOf("CoopPuppet_Adult", "SS"));
    CHECK_FALSE(CoopSkins::IsActorOf("CoopPuppet_Adult_Skin_SS", ""));
    CoopSkins::PackSkin s{"SS", H(1), "", "CoopPuppet_Adult_Skin_SS", {{"Armor_Adult_Zora", "Armor_Adult_Zora_Skin_SS"}}, false};
    CoopPuppet::Gear gear;
    gear[0] = "Weapon_Sword_Master";
    gear[3] = "Armor_Adult_Zora";
    CoopSkins::DressInGear(gear, s);
    CHECK(gear[0] == std::string("Weapon_Sword_Master"));
    CHECK(gear[3] == std::string("Armor_Adult_Zora_Skin_SS"));
    CHECK_FALSE(gear[2]);
}

TEST_CASE("custom models P3 (N2): at most so many distinct models shown, lowest player numbers first") {
    std::vector<CoopSkins::PackSkin> skins;
    for (std::uint8_t b = 1; b <= 6; ++b) {
        skins.push_back({"M" + std::to_string(b), H(b), "", "CoopPuppet_Adult_Skin_M" + std::to_string(b), {}, false});
    }
    std::vector<std::pair<std::uint8_t, CoopSkins::Value>> wearers;
    for (std::uint8_t n = 6; n >= 1; --n) wearers.emplace_back(n, CoopSkins::Value{2, H(n), "M"});
    wearers.emplace_back(7, CoopSkins::Value{2, H(1), "M1"});    // the same model as player 1: no second slot
    wearers.emplace_back(8, CoopSkins::Value{2, H(0x77), "X"});  // not installed here: takes no slot
    const auto shown = CoopSkins::Shown(skins, wearers, 4);
    CHECK(shown == std::vector<CoopSkins::Hash>{H(1), H(2), H(3), H(4)});
    CHECK(CoopSkins::Shown(skins, wearers, 8).size() == 6);
    CHECK(CoopSkins::Shown(skins, {}, 4).empty());
    CHECK(CoopSkins::CapFrom("") == CoopSkins::kShownCap);
    CHECK(CoopSkins::CapFrom("2") == 2);
    CHECK(CoopSkins::CapFrom("8") == 8);
    CHECK(CoopSkins::CapFrom("9") == CoopSkins::kShownCap);
    CHECK(CoopSkins::CapFrom("0") == CoopSkins::kShownCap);
    CHECK(CoopSkins::CapFrom("x") == CoopSkins::kShownCap);
}

TEST_CASE("custom models P3: a model's real Player copy (lift and carry)") {
    CHECK(CoopNativePlayer::NativeSkinFor(true, "SS") == "CoopNative_Adult_Skin_SS");
    CHECK(CoopNativePlayer::IsNativeSkin("CoopNative_Child_Skin_SS"));
    CHECK(CoopNativePlayer::IsNativeSkin("CoopNative_Adult_Skin_SS_Pvp"));
    CHECK_FALSE(CoopNativePlayer::IsNativeSkin("CoopNative_Adult_Skin_"));
    CHECK_FALSE(CoopNativePlayer::IsNativeSkin("CoopNative_Adult_Skin_a/b"));
    CHECK_FALSE(CoopNativePlayer::IsNativeSkin("CoopNative_Adult"));
    CHECK_FALSE(CoopNativePlayer::IsNativeSkin("CoopPuppet_Adult_Skin_SS"));
    CHECK(CoopNativePlayer::IsPlayerActor("CoopNative_Adult_Skin_SS"));
    CHECK(CoopNativePlayer::IsNativeOwnModel("CoopNative_Adult_Skin_SS_Pvp"));
    CHECK(CoopNativePlayer::IsNativeOwnModel("CoopNative_Adult_C005"));
    CHECK_FALSE(CoopNativePlayer::IsNativeOwnModel("CoopNative_Adult"));
    const std::string manifest =
        R"({"native_copies": ["CoopNative_Adult", "CoopNative_Adult_Skin_SS", "CoopNative_Adult_Skin_SS_Pvp",)"
        R"( "CoopNative_Adult_C005"]})";
    CHECK(CoopNativePlayer::PackNativeSkins(manifest) ==
          std::vector<std::string>{"CoopNative_Adult_Skin_SS", "CoopNative_Adult_Skin_SS_Pvp"});

    CoopPuppet::PlannerSettings s;
    s.native_player = true;
    s.skins = {{"SS", H(0x11), "CoopPuppet_Child_Skin_SS", "CoopPuppet_Adult_Skin_SS", {}, false}};
    s.native_skins = {"CoopNative_Adult_Skin_SS"};
    using CoopPuppet::Planner;
    const std::optional<CoopSkins::Value> ss = CoopSkins::Value{3, H(0x11), "SS"};
    CHECK(Planner(s).ActorFor(true, std::nullopt, 0, std::nullopt, true, false, ss) == "CoopNative_Adult_Skin_SS");
    // its look donor / no real Player here: the skin puppet
    CHECK(Planner(s).ActorFor(true, std::nullopt, 0, std::nullopt, false, false, ss) == "CoopPuppet_Adult_Skin_SS");
    // no child copy in the pack: the child skin puppet (never Link's real Player for another model)
    CHECK(Planner(s).ActorFor(false, std::nullopt, 0, std::nullopt, true, false, ss) == "CoopPuppet_Child_Skin_SS");
    // PvP on: its _Pvp twin must be listed
    CHECK(Planner(s).ActorFor(true, std::nullopt, 0, std::nullopt, true, true, ss) == "CoopPuppet_Adult_Skin_SS");
    s.native_skins.push_back("CoopNative_Adult_Skin_SS_Pvp");
    CHECK(Planner(s).ActorFor(true, std::nullopt, 0, std::nullopt, true, true, ss) == "CoopNative_Adult_Skin_SS");
    SUBCASE("guards: never a real Player") {
        s.quiet_everywhere = true;
        CHECK(Planner(s).ActorFor(true, std::nullopt, 0, std::nullopt, true, false, ss) ==
              "CoopPuppet_AdultQuiet_Skin_SS");
    }
    SUBCASE("its real Player refused here: the skin puppet") {
        Planner p(s);
        p.SetFailedTunics({"CoopNative_Adult_Skin_SS"});
        CHECK(p.ActorFor(true, std::nullopt, 0, std::nullopt, true, false, ss) == "CoopPuppet_Adult_Skin_SS");
    }
}

TEST_CASE("custom models P3: the planner caps the models shown and dresses a model's puppet in its gear") {
    CoopPuppet::PlannerSettings s;
    s.skins_cap = 1;
    s.skins = {{"A", H(1), "", "CoopPuppet_Adult_Skin_A", {{"Armor_Adult_Zora", "Armor_Adult_Zora_Skin_A"}}, false},
               {"B", H(2), "", "CoopPuppet_Adult_Skin_B", {}, false}};
    s.look_items = {"Armor_Adult_Zora"};
    s.look_copies = 4;
    std::vector<CoopPuppet::Remote> remotes(3);
    for (std::size_t i = 0; i < remotes.size(); ++i) {
        remotes[i].number = static_cast<std::uint8_t>(3 - i);   // 3, 2, 1: the order received is not the order shown
        remotes[i].scene = "Kokiri";
        remotes[i].adult = true;
        remotes[i].gear[3] = "Armor_Adult_Zora";
        remotes[i].look_copy = i + 1;
    }
    remotes[0].skin = CoopSkins::Value{2, H(2), "B"};   // player 3
    remotes[1].skin = CoopSkins::Value{2, H(1), "A"};   // player 2: the lowest number in a model
    CoopPuppet::Planner p(s);
    const auto in = p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 1000);
    REQUIRE(in.targets.size() == 3);
    for (const auto& t : in.targets) {
        if (t.number == 2) {
            CHECK(t.actor == "CoopPuppet_Adult_Skin_A");
            CHECK(t.gear[3] == std::string("Armor_Adult_Zora_Skin_A"));   // its own tunic, not a colour copy
        } else if (t.number == 3) {
            CHECK(t.actor.find("_Skin_") == std::string::npos);   // past the cap: as without a model
            CHECK(t.gear[3] == std::string("Armor_Adult_Zora_Look1"));
        } else {
            CHECK(t.actor.find("_Skin_") == std::string::npos);
            CHECK(t.gear[3] == std::string("Armor_Adult_Zora_Look3"));
        }
    }
}

// ---- design-model-folder-weapons-0152: a model's swords ----

TEST_CASE("custom models weapons: a sword's copies from coop_puppet.json, one a wearer") {
    const std::string manifest = R"({"skins": [{"id": "SS", "sha256": ")" + Hex(0x11) +
                                 R"(", "actors": {"Adult": "CoopPuppet_Adult_Skin_SS"}, "gear": {"Armor_Adult_Zora": )"
                                 R"("Armor_Adult_Zora_Skin_SS", "Weapon_Sword_Master": ["Weapon_Sword_Master_Skin_SS_W1", )"
                                 R"("Weapon_Sword_Master_Skin_SS_W2"], "Weapon_Sword_Giant": []}, "form": "model"}]})";
    const auto skins = CoopSkins::PackSkins(manifest);
    REQUIRE(skins.size() == 1);
    REQUIRE(skins[0].gear.size() == 1);
    REQUIRE(skins[0].swords.size() == 1);
    CHECK(skins[0].swords[0].first == "Weapon_Sword_Master");
    CHECK(CoopSkins::SwordCopies(skins[0]) == 2);
    CoopPuppet::Gear gear;
    gear[0] = "Weapon_Sword_Master";
    gear[3] = "Armor_Adult_Zora";
    auto second = gear;
    CHECK(CoopSkins::DressInGear(second, skins[0], 2));
    CHECK(second[0] == std::string("Weapon_Sword_Master_Skin_SS_W2"));
    CHECK(second[3] == std::string("Armor_Adult_Zora_Skin_SS"));
    for (const std::size_t none : {std::size_t{0}, std::size_t{3}}) {
        auto late = gear;
        CHECK_FALSE(CoopSkins::DressInGear(late, skins[0], none));
        CHECK(late[0] == std::string("Weapon_Sword_Master"));   // the game's (their wearer copy next)
        CHECK(late[3] == std::string("Armor_Adult_Zora_Skin_SS"));
    }
    gear[0] = "Weapon_Sword_Kokiri";   // not in the model
    CHECK(CoopSkins::DressInGear(gear, skins[0], 0));
    CHECK(gear[0] == std::string("Weapon_Sword_Kokiri"));
}

TEST_CASE("custom models weapons: a shield is one copy for every wearer, never a colour copy") {
    const auto skins = CoopSkins::PackSkins(
        R"({"skins": [{"id": "SS", "sha256": ")" + Hex(0x11) + R"(", "actors": {"Adult": "CoopPuppet_Adult_Skin_SS"}, )"
        R"("gear": {"Weapon_Shield_Hylian": "Weapon_Shield_Hylian_Skin_SS"}, "form": "model"}]})");
    REQUIRE(skins.size() == 1);
    CHECK(skins[0].swords.empty());
    CoopPuppet::PlannerSettings s;
    s.skins = skins;
    s.look_items = {"Weapon_Shield_Hylian", "Weapon_Shield_Deku"};
    s.look_twins = s.look_items;
    s.look_copies = 15;
    s.look_neutral = 16;
    std::vector<CoopPuppet::Remote> remotes(7);
    for (std::size_t i = 0; i < remotes.size(); ++i) {
        remotes[i].number = static_cast<std::uint8_t>(i + 1);
        remotes[i].scene = "Kokiri";
        remotes[i].adult = true;
        remotes[i].gear[1] = i == 6 ? "Weapon_Shield_Deku" : "Weapon_Shield_Hylian";
        remotes[i].look_copy = i + 1;
        if (i != 0) remotes[i].skin = CoopSkins::Value{2, H(0x11), "SS"};   // players 2 to 7
    }
    CoopPuppet::Planner p(s);
    const auto in = p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 1000);
    REQUIRE(in.targets.size() == remotes.size());
    for (const auto& t : in.targets) {
        CAPTURE(t.number);
        const std::string shield = t.gear[1].value_or("");
        if (t.number == 1) {
            CHECK(shield == "Weapon_Shield_Hylian_Look1_A");   // Link: his colour copy, as before
        } else if (t.number == 7) {
            CHECK(shield == "Weapon_Shield_Deku_Look7_A");     // not in the model: the game's in their colours
        } else {
            CHECK(shield == "Weapon_Shield_Hylian_Skin_SS");
        }
    }
    for (const auto& n : p.TakeNotes()) CHECK(n.find("wears the game's sword") == std::string::npos);
}

TEST_CASE("custom models weapons: a wearer keeps their copy while others come and go") {
    CoopSkins::CopySlots slots;
    const auto plan = [&](std::vector<std::uint8_t> players) {
        std::vector<std::size_t> out;
        slots.Begin();
        for (const auto n : players) out.push_back(slots.Take(H(1), n, 2));
        slots.End();
        return out;
    };
    CHECK(plan({2, 3, 4}) == std::vector<std::size_t>{1, 2, 0});
    CHECK(plan({3, 4}) == std::vector<std::size_t>{2, 0});   // 2 left: its place is free from the next plan on
    CHECK(plan({3, 4}) == std::vector<std::size_t>{2, 1});
    CHECK(plan({2, 3, 4}) == std::vector<std::size_t>{0, 2, 1});
    slots.Begin();
    CHECK(slots.Take(H(2), 9, 2) == 1);   // another model: its own places
}

TEST_CASE("custom models weapons: the planner gives each wearer a sword copy of their own, a fifth the game's") {
    CoopPuppet::PlannerSettings s;
    std::vector<std::string> copies;
    for (int k = 1; k <= 4; ++k) copies.push_back("Weapon_Sword_Master_Skin_A_W" + std::to_string(k));
    s.skins = {{"A", H(1), "", "CoopPuppet_Adult_Skin_A", {}, false, {{"Weapon_Sword_Master", copies}}}};
    s.blade_items = {"Weapon_Sword_Master"};
    s.blade_copies = 16;
    std::vector<CoopPuppet::Remote> remotes(6);
    for (std::size_t i = 0; i < remotes.size(); ++i) {
        remotes[i].number = static_cast<std::uint8_t>(i + 1);
        remotes[i].scene = "Kokiri";
        remotes[i].adult = true;
        remotes[i].gear[0] = "Weapon_Sword_Master";
        if (i != 0) remotes[i].skin = CoopSkins::Value{2, H(1), "A"};   // players 2 to 6
    }
    CoopPuppet::Planner p(s);
    const auto sword = [](const CoopPuppet::Input& in, std::uint8_t number) {
        for (const auto& t : in.targets) {
            if (t.number == number) return t.gear[0].value_or("");
        }
        return std::string("none");
    };
    auto in = p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 1000);
    CHECK(sword(in, 1) == "Weapon_Sword_Master_Blade1");
    CHECK(sword(in, 2) == copies[0]);
    CHECK(sword(in, 5) == copies[3]);
    CHECK(sword(in, 6) == "Weapon_Sword_Master_Blade6");
    const auto said = [](const std::vector<std::string>& notes) {
        return std::count(notes.begin(), notes.end(),
                          "P6 wears the game's sword: 4 players in model A already hold its copies");
    };
    CHECK(said(p.TakeNotes()) == 1);
    remotes.erase(remotes.begin() + 1);   // player 2 goes: the others keep theirs, player 6 gets the free one
    (void)p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 1033);
    CHECK(said(p.TakeNotes()) == 0);
    in = p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 1066);
    CHECK(sword(in, 3) == copies[1]);
    CHECK(sword(in, 6) == copies[0]);
}

TEST_CASE("custom models weapons P3: a puppet in the plain item never shows the model we wear") {
    const auto skins = CoopSkins::PackSkins(
        R"({"skins": [{"id": "SS", "sha256": ")" + Hex(0x11) + R"(", "actors": {"Adult": "CoopPuppet_Adult_Skin_SS"}, )"
        R"("gear": {"Weapon_Shield_Hylian": "Weapon_Shield_Hylian_Skin_SS"}, "game_gear": {"Weapon_Shield_Hylian": )"
        R"("Weapon_Shield_Hylian_Game", "Weapon_Sword_Master": "Weapon_Sword_Master_Game", "Bad": 3}, "form": "model"}]})");
    REQUIRE(skins.size() == 1);
    REQUIRE(skins[0].game_gear.size() == 2);
    std::vector<CoopPuppet::Remote> remotes(3);
    for (std::size_t i = 0; i < remotes.size(); ++i) {
        remotes[i].number = static_cast<std::uint8_t>(i + 1);
        remotes[i].scene = "Kokiri";
        remotes[i].adult = true;
        remotes[i].gear[0] = i == 2 ? "Weapon_Sword_Biggoron" : "Weapon_Sword_Master";
        remotes[i].gear[1] = "Weapon_Shield_Hylian";
    }
    remotes[1].skin = CoopSkins::Value{2, H(0x11), "SS"};
    const auto plan = [&](const CoopPuppet::PlannerSettings& s) {
        CoopPuppet::Planner p(s);
        return p.Plan(0x8000000, std::string("Kokiri"), CoopPuppet::Vec3{0, 0, 0}, false, remotes, 1000).targets;
    };
    const auto worn = [](const CoopPuppet::Target& t, std::size_t i) { return t.gear[i].value_or(""); };
    CoopPuppet::PlannerSettings s;
    s.skins = skins;
    auto t = plan(s);   // no model of our own: the plain items are the game's
    REQUIRE(t.size() == 3);
    CHECK(worn(t[0], 0) == "Weapon_Sword_Master");
    CHECK(worn(t[0], 1) == "Weapon_Shield_Hylian");
    s.game_gear = skins[0].game_gear;
    t = plan(s);
    CHECK(worn(t[0], 0) == "Weapon_Sword_Master_Game");
    CHECK(worn(t[0], 1) == "Weapon_Shield_Hylian_Game");
    CHECK(worn(t[1], 1) == "Weapon_Shield_Hylian_Skin_SS");   // in the model: its own copy
    CHECK(worn(t[2], 0) == "Weapon_Sword_Biggoron");          // our model changes no Biggoron
    s.skins.clear();   // Show others' custom models off: ours is still worn
    t = plan(s);
    CHECK(worn(t[1], 1) == "Weapon_Shield_Hylian_Game");
    s.look_items = {"Weapon_Shield_Hylian"};
    s.look_copies = 15;
    s.look_neutral = 16;
    s.blade_items = {"Weapon_Sword_Master"};
    s.blade_copies = 16;
    t = plan(s);   // their colour and wearer copies come first, as before
    CHECK(worn(t[0], 0) == "Weapon_Sword_Master_Blade1");
    CHECK(worn(t[0], 1) == "Weapon_Shield_Hylian_Look16");
    CHECK(CoopSkins::GameGearItem("Weapon_Sword_Master_Game") == "Weapon_Sword_Master");   // (its _CopyGear twin's item)
    CHECK(CoopSkins::GameGearItem("Weapon_Sword_Master_Blade1") == "Weapon_Sword_Master_Blade1");
    CHECK_FALSE(CoopSkins::IsGameGear("_Game"));
}
