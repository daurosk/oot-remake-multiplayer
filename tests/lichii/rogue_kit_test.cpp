// Trial of Courage, the run kit (lichii/hook/coop_rogue_kit.h; reports/design-rogue-core.md P0) and the trial folder
// helpers of coop/host save_transfer: kit() on fake progress bytes (each kit value, the not-owned values, story flags
// untouched, idempotent), the marker, and a full fake trip in a temp folder (the own folder byte for byte the same).
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "coop/host/flags.hpp"
#include "coop/host/game_items.hpp"
#include "coop/host/save_transfer.hpp"
#include "coop_rogue_kit.h"
#include "../test_temp.h"

namespace {

namespace save = coop::host::save;
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;
using coop::host::flag_hash;
using CoopRogue::Age;

std::uint32_t H(const char* name) { return flag_hash(name); }

constexpr std::uint32_t kStoryBool = 0x5eed0b01;   // not an item flag: never touched
constexpr std::uint32_t kStoryInt = 0x5eed0b02;

// The fake story save's values, by type: Bool (0), Int (2), UInt (20).
struct Story {
    std::map<std::uint32_t, std::uint32_t> bools, ints, uints;
    std::map<std::uint32_t, std::string> strings;               // String64 (16): 64 bytes in the pool
    std::map<std::uint32_t, std::array<float, 3>> vec3s;        // Vector3 (10): 12 bytes in the pool
};

Story FullStory() {
    Story s;
    for (const char* b : {"IsGet.Weapon_Sword_Kokiri", "IsGet.Weapon_Sword_Master", "IsGet.Weapon_Sword_Biggoron",
                          "IsGet.Weapon_Shield_Deku", "IsGet.Weapon_Shield_Hylian", "IsGet.Weapon_Shield_Mirror",
                          "IsGet.Item_Hookshot", "IsGet.Item_Melody_ZeldaLullaby", "IsGet.Item_Medal_Forest",
                          "IsGet.Item_Stone_Forest", "IsGet.Item_PocketEgg", "IsGet.Item_ZeldaLetter",
                          "IsGet.Armor_Adult_Goron", "PlayerStatus.AssignableItem.BottleInfo.BottleA.IsValid",
                          "PlayerStatus.IsDefenseUP", "DungeonInfo.FireTemple.IsGetBossKey"}) {
        s.bools[H(b)] = 1;
    }
    s.bools[kStoryBool] = 1;
    s.ints[H("PouchData.Weapon_Sword_Kokiri.StockNum")] = 1;
    s.ints[H("PouchData.Weapon_Sword_Master.StockNum")] = 1;
    s.ints[H("PouchData.Weapon_Sword_Biggoron.StockNum")] = 1;
    s.ints[H("PouchData.Weapon_Shield_Deku.StockNum")] = 1;
    s.ints[H("PouchData.Weapon_Shield_Hylian.StockNum")] = 1;
    s.ints[H("PouchData.Item_Hookshot.StockNum")] = 1;
    s.ints[H("PouchData.Item_PocketEgg.StockNum")] = 1;
    s.ints[H("PouchData.Item_Bomb.StockNum")] = 30;
    s.ints[H("PouchData.BottleA.StockNum")] = 1;
    s.ints[H("PouchData.Obj_Heart_Piece.StockNum")] = 3;
    s.ints[H("DungeonInfo.FireTemple.SmallKeyNum")] = 2;
    s.ints[H("PlayerStatus.CurrentRupee")] = 250;
    s.ints[H("PlayerStatus.MaxLife")] = 64;
    s.ints[H("PlayerStatus.Life")] = 40;
    s.ints[H("PlayerStatus.MPMax")] = 96;
    s.ints[H("PlayerStatus.MP")] = 50;
    s.ints[H("PouchData.Armor_Adult_Normal.StockNum")] = 1;
    s.ints[kStoryInt] = 77;
    s.uints[H("PlayerStatus.AssignableItem.BottleInfo.BottleA.BottleItem")] = 0x1234;
    s.uints[H("DungeonInfo.FireTemple.EnteredFloorBit")] = 0x5;
    return s;
}

// A saved game in tools/autotest/save_flags.py's layout (as tests/host/own_values_test.cpp's FakeSave).
Bytes FakeSave(const Story& s) {
    Bytes d(0x20, 0);
    const auto put = [&](std::size_t at, std::uint32_t x) {
        for (std::size_t i = 0; i < 4; ++i) d.at(at + i) = static_cast<std::uint8_t>(x >> (8 * i));
    };
    const auto add = [&](std::uint32_t x) {
        for (std::size_t i = 0; i < 4; ++i) d.push_back(static_cast<std::uint8_t>(x >> (8 * i)));
    };
    put(0, 0x01020304);
    // the pool: 16 bytes, then each Vector3 (12 bytes), then each String64 (64 bytes)
    const std::size_t records = s.bools.size() + s.ints.size() + s.uints.size() + s.strings.size() + s.vec3s.size();
    const std::size_t pool = 0x20 + 8 * (0x20 + records + 1);
    std::size_t next = pool + 16;
    for (std::uint32_t type = 0; type < 0x20; ++type) {
        add(0), add(type);
        const std::map<std::uint32_t, std::uint32_t>* m = type == 0 ? &s.bools : type == 2 ? &s.ints
                                                         : type == 20 ? &s.uints : nullptr;
        if (m != nullptr) {
            for (const auto& [h, v] : *m) add(h), add(v);
        }
        if (type == 16) {
            for (const auto& [h, v] : s.strings) add(h), add(static_cast<std::uint32_t>(next)), next += 64;
        }
        if (type == 10) {
            for (const auto& [h, v] : s.vec3s) add(h), add(static_cast<std::uint32_t>(next)), next += 12;
        }
    }
    add(0), add(0x20);
    REQUIRE(d.size() == pool);
    put(8, static_cast<std::uint32_t>(d.size()));
    for (int i = 0; i < 16; ++i) d.push_back(static_cast<std::uint8_t>(0xa0 + i));   // the pool
    for (const auto& [h, v] : s.vec3s) {   // (in table order: Vector3 is type 10, String64 type 16)
        for (const float f : v) add(std::bit_cast<std::uint32_t>(f));
    }
    for (const auto& [h, v] : s.strings) {
        for (std::size_t i = 0; i < 64; ++i) d.push_back(i < v.size() ? static_cast<std::uint8_t>(v[i]) : 0);
    }
    return d;
}

std::optional<std::uint32_t> At(const Bytes& p, const char* name, bool boolean = false) {
    const auto at = boolean ? save::save_value_at(p, H(name), save::kSaveTypeBool) : save::save_value_at(p, H(name));
    if (!at) return std::nullopt;
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(p[at->offset + i]) << (8 * i);
    return v;
}
std::uint32_t AtHash(const Bytes& p, std::uint32_t hash, bool boolean) {
    const auto at = boolean ? save::save_value_at(p, hash, save::kSaveTypeBool) : save::save_value_at(p, hash);
    REQUIRE(at);
    std::uint32_t v = 0;
    for (std::size_t i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(p[at->offset + i]) << (8 * i);
    return v;
}

void WriteFile(const fs::path& p, const Bytes& b) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(b.data()), static_cast<std::streamsize>(b.size()));
}

// Every file under a folder, by relative path and bytes (the whole own folder, not only its slots).
std::map<std::string, Bytes> Tree(const fs::path& root) {
    std::map<std::string, Bytes> out;
    for (const auto& e : fs::recursive_directory_iterator(root)) {
        if (!e.is_regular_file()) continue;
        std::ifstream in(e.path(), std::ios::binary);
        out[fs::relative(e.path(), root).generic_string()] =
            Bytes(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    return out;
}

struct TempDir {
    fs::path path;
    explicit TempDir(const char* name) : path(ModTestDir(name)) {
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

}  // namespace

TEST_CASE("rogue kit: the child kit on a story save") {
    const Bytes story = FakeSave(FullStory());
    int n = 0;
    const Bytes run = CoopRogue::kit(story, Age::child, CoopRogue::DefaultKit(), &n);
    CHECK(run.size() == story.size());
    CHECK(n > 20);
    // the kit
    CHECK(At(run, "IsGet.Weapon_Sword_Kokiri", true) == 1u);
    CHECK(At(run, "PouchData.Weapon_Sword_Kokiri.StockNum") == 1u);
    CHECK(At(run, "IsGet.Weapon_Shield_Deku", true) == 1u);
    CHECK(At(run, "PouchData.Weapon_Shield_Deku.StockNum") == 1u);
    CHECK(At(run, "PouchData.Armor_Adult_Normal.StockNum") == 1u);
    CHECK(At(run, "PlayerStatus.MaxLife") == 12u);
    CHECK(At(run, "PlayerStatus.Life") == 12u);
    CHECK(At(run, "PlayerStatus.MPMax") == 0u);
    CHECK(At(run, "PlayerStatus.MP") == 0u);
    // not owned
    CHECK(At(run, "IsGet.Weapon_Sword_Master", true) == 0u);
    CHECK(At(run, "PouchData.Weapon_Sword_Master.StockNum") == 0u);
    CHECK(At(run, "IsGet.Weapon_Sword_Biggoron", true) == 0u);
    CHECK(At(run, "PouchData.Weapon_Sword_Biggoron.StockNum") == 0u);
    CHECK(At(run, "IsGet.Weapon_Shield_Hylian", true) == 0u);
    CHECK(At(run, "IsGet.Weapon_Shield_Mirror", true) == 0u);
    CHECK(At(run, "IsGet.Item_Hookshot", true) == 0u);
    CHECK(At(run, "PouchData.Item_Hookshot.StockNum") == 0u);
    CHECK(At(run, "IsGet.Armor_Adult_Goron", true) == 0u);
    CHECK(At(run, "PouchData.Item_Bomb.StockNum") == 0u);
    CHECK(At(run, "PlayerStatus.CurrentRupee") == 0u);
    CHECK(At(run, "PlayerStatus.IsDefenseUP", true) == 0u);
    CHECK(At(run, "PouchData.BottleA.StockNum") == 0u);
    CHECK(At(run, "PlayerStatus.AssignableItem.BottleInfo.BottleA.IsValid", true) == 0u);
    CHECK(At(run, "PlayerStatus.AssignableItem.BottleInfo.BottleA.BottleItem") == H("Empty"));
    // story flags untouched
    CHECK(At(run, "IsGet.Item_Melody_ZeldaLullaby", true) == 1u);
    CHECK(At(run, "IsGet.Item_Medal_Forest", true) == 1u);
    CHECK(At(run, "IsGet.Item_Stone_Forest", true) == 1u);
    CHECK(At(run, "IsGet.Item_PocketEgg", true) == 1u);
    CHECK(At(run, "PouchData.Item_PocketEgg.StockNum") == 1u);
    CHECK(At(run, "IsGet.Item_ZeldaLetter", true) == 1u);
    CHECK(At(run, "PouchData.Obj_Heart_Piece.StockNum") == 3u);
    CHECK(At(run, "DungeonInfo.FireTemple.SmallKeyNum") == 2u);
    CHECK(At(run, "DungeonInfo.FireTemple.IsGetBossKey", true) == 1u);
    CHECK(At(run, "DungeonInfo.FireTemple.EnteredFloorBit") == 5u);
    CHECK(AtHash(run, kStoryBool, true) == 1u);
    CHECK(AtHash(run, kStoryInt, false) == 77u);
    // every byte outside the table's value words is the story's (the pool, the header, every hash)
    REQUIRE(run.size() == story.size());
    std::size_t changed_hash_words = 0;
    for (std::size_t at = 0x20; at + 8 <= story.size() - 16; at += 8) {
        if (!std::equal(run.begin() + at, run.begin() + at + 4, story.begin() + at)) ++changed_hash_words;
    }
    CHECK(changed_hash_words == 0);
    CHECK(std::equal(run.end() - 16, run.end(), story.end() - 16));
}

TEST_CASE("rogue kit: the adult kit, and the kit is idempotent") {
    const Bytes story = FakeSave(FullStory());
    const Bytes run = CoopRogue::kit(story, Age::adult, CoopRogue::DefaultKit());
    CHECK(At(run, "IsGet.Weapon_Sword_Master", true) == 1u);
    CHECK(At(run, "PouchData.Weapon_Sword_Master.StockNum") == 1u);
    CHECK(At(run, "PouchData.Weapon_Shield_Hylian.StockNum") == 1u);
    CHECK(At(run, "IsGet.Weapon_Sword_Kokiri", true) == 0u);
    CHECK(At(run, "PouchData.Weapon_Shield_Deku.StockNum") == 0u);
    CHECK(At(run, "PlayerStatus.MaxLife") == 12u);
    CHECK(CoopRogue::kit(run, Age::adult, CoopRogue::DefaultKit()) == run);
    const Bytes child = CoopRogue::kit(story, Age::child, CoopRogue::DefaultKit());
    CHECK(CoopRogue::kit(child, Age::child, CoopRogue::DefaultKit()) == child);
    // not a save: nothing written, the bytes as they were
    const Bytes junk(40, 7);
    int n = -1;
    CHECK(CoopRogue::kit(junk, Age::child, CoopRogue::DefaultKit(), &n) == junk);
    CHECK(n == 0);
}

TEST_CASE("rogue kit: scope and not-owned values by table") {
    const auto f = [](const char* name) {
        const auto* item = coop::host::find_item(H(name));
        REQUIRE(item != nullptr);
        return *item;
    };
    struct Row { const char* name; bool scope; };
    for (const Row r : {Row{"IsGet.Weapon_Sword_Kokiri", true}, Row{"PouchData.Item_Hookshot.StockNum", true},
                        Row{"PlayerStatus.MaxLife", true}, Row{"PlayerStatus.CurrentRupee", true},
                        Row{"PouchData.Item_Wallet_Small.StockNum", true}, Row{"IsGet.Item_Scale_Silver", true},
                        Row{"PlayerStatus.AssignableItem.BottleInfo.BottleA.BottleItem", true},
                        Row{"IsGet.Item_Melody_SunSong", false}, Row{"IsGet.Item_Medal_Light", false},
                        Row{"IsGet.Item_Stone_Water", false}, Row{"PouchData.Item_Token_Gold.StockNum", false},
                        Row{"IsGet.Item_Token_Gerudo", false}, Row{"PouchData.Obj_Heart_Piece.StockNum", false},
                        Row{"DungeonInfo.ForestTemple.SmallKeyNum", false}, Row{"MiniGame_Fishing_GetGoldScale", false},
                        Row{"PouchData.Item_ClaimCheck.StockNum", false}, Row{"IsGet.Item_ClaimCheck", false},
                        Row{"IsGet.Item_Bottle_Letter", false}, Row{"PouchData.Item_ZeldaLetter.StockNum", false}}) {
        CAPTURE(r.name);
        CHECK(CoopRogue::KitScope(f(r.name)) == r.scope);
    }
    CHECK(CoopRogue::NotOwned(f("PlayerStatus.AssignableItem.BottleInfo.BottleC.BottleItem")) == H("Empty"));
    CHECK(CoopRogue::NotOwned(f("IsGet.Item_Hookshot")) == 0u);
    // every kit row names a kit-scope item flag (a row the kit could never write is a typo)
    const auto kit = CoopRogue::DefaultKit();
    for (const auto* rows : {&kit.child, &kit.adult}) {
        for (const auto& row : *rows) {
            const auto* item = coop::host::find_item(row.hash);
            REQUIRE(item != nullptr);
            CHECK(CoopRogue::KitScope(*item));
        }
    }
}

TEST_CASE("rogue kit: put_values writes any item flag, no clamp, never a life of 0") {
    Story s = FullStory();
    Bytes p = FakeSave(s);
    const std::vector<save::OwnValue> v{{H("PlayerStatus.Life"), 0},             // never 0
                                        {H("PouchData.Item_Bomb.StockNum"), 99},  // no bag clamp
                                        {H("IsGet.Item_Hookshot"), 0},            // a Bool
                                        {kStoryInt, 5}};                          // not an item flag
    CHECK(save::put_values(p, v) == 2);
    CHECK(At(p, "PlayerStatus.Life") == 40u);
    CHECK(At(p, "PouchData.Item_Bomb.StockNum") == 99u);
    CHECK(At(p, "IsGet.Item_Hookshot", true) == 0u);
    CHECK(AtHash(p, kStoryInt, false) == 77u);
}

TEST_CASE("rogue kit: folder names and the trial folder's home rule") {
    const fs::path own = fs::path("save") / "0400486024DEC000";
    const fs::path coop = fs::path("save") / "0400486024DEC000-coop";
    const fs::path trial = fs::path("save") / "0400486024DEC000-trial";
    CHECK(save::trial_dir_of(own) == trial);
    CHECK(save::trial_dir_of(coop) == trial);
    CHECK(save::trial_dir_of(trial) == trial);
    CHECK(save::own_dir_of(trial) == own);
    CHECK(save::own_dir_of(coop) == own);
    CHECK(save::own_dir_of(own) == own);
    CHECK(save::is_trial_dir(trial));
    CHECK_FALSE(save::is_trial_dir(own));
    CHECK_FALSE(save::is_trial_dir(coop));
    CHECK_FALSE(save::is_coop_dir(trial));
    CHECK_FALSE(save::is_trial_dir(fs::path("-trial")));
    // home_due(on_coop, title, in_game, held, on_trial, trial_held)
    CHECK(save::home_due(false, true, false, false, true, false));       // trial folder, no run: home
    CHECK_FALSE(save::home_due(false, true, false, false, true, true));  // a run holds it
    CHECK_FALSE(save::home_due(false, false, false, false, true, false)); // not on the title's menu
    CHECK_FALSE(save::home_due(false, true, true, false, true, false));  // a file played
    CHECK_FALSE(save::home_due(false, true, false, false, false, false)); // the own folder
    CHECK(save::home_due(true, true, false, false));                      // today's co-op rule, unchanged
    CHECK_FALSE(save::home_due(true, true, false, true));
}

TEST_CASE("rogue kit: the marker round trip and bad markers") {
    const CoopRogue::Marker m{fs::path("C:/save/0400486024DEC000/slot_01"),
                              {{"progress.sav", 0x0123456789abcdefull}, {"caption.sav", 0xfedcba9876543210ull}}};
    const auto back = CoopRogue::ParseMarker(CoopRogue::MarkerText(m));
    REQUIRE(back);
    CHECK(back->slot_dir == m.slot_dir);
    CHECK(back->files == m.files);
    CHECK_FALSE(CoopRogue::ParseMarker(""));
    CHECK_FALSE(CoopRogue::ParseMarker("trial-run 2\nslot x\n"));
    CHECK_FALSE(CoopRogue::ParseMarker("trial-run 1\n"));                                  // no slot
    CHECK_FALSE(CoopRogue::ParseMarker("trial-run 1\nslot x\nfile option.sav 0000000000000000\n"));
    CHECK_FALSE(CoopRogue::ParseMarker("trial-run 1\nslot x\nfile progress.sav 12\n"));
    CHECK_FALSE(CoopRogue::ParseMarker("trial-run 1\nslot x\nfile progress.sav 0123456789abcdeg\n"));
    CHECK(CoopRogue::ParseMarker("trial-run 1\r\nslot x\r\n"));
    CHECK(CoopRogue::MarkerPath(fs::path("s") / "T-coop") == fs::path("s") / "T-trial-run.txt");
    CHECK(CoopRogue::Fnv1a64("ab", Bytes{'c'}) != CoopRogue::Fnv1a64("a", Bytes{'b', 'c'}));
    // Compare: equal, one changed, one gone, one new
    const std::vector<CoopRogue::FileHash> a{{"progress.sav", 1}, {"caption.sav", 2}};
    CHECK(CoopRogue::Compare(a, a).files == 2);
    CHECK(CoopRogue::Compare(a, a).differ == 0);
    CHECK(CoopRogue::Compare(a, {{"progress.sav", 1}, {"caption.sav", 3}}).differ == 1);
    CHECK(CoopRogue::Compare(a, {{"progress.sav", 1}}).differ == 1);
    CHECK(CoopRogue::Compare({{"progress.sav", 1}}, a).differ == 1);
}

TEST_CASE("rogue kit: a full fake trip leaves the own folder byte for byte as it was") {
    TempDir t("coop_rogue_kit_trip");
    const fs::path own = t.path / "0400486024DEC000";
    const Bytes story = FakeSave(FullStory());
    WriteFile(own / "slot_00" / "progress.sav", story);
    WriteFile(own / "slot_00" / "caption.sav", Bytes(300, 3));
    WriteFile(own / "slot_01" / "progress.sav", FakeSave(Story{}));
    WriteFile(own / "option.sav", Bytes(10, 1));
    WriteFile(own / "account.sav", Bytes(12, 2));
    const auto before = Tree(own);
    const fs::path played = own / "slot_00";
    const auto hashes = CoopRogue::FolderHash(played);
    REQUIRE(hashes.size() == 2);
    // the trip out: the run file written into the trial folder (not mounted)
    const fs::path trial = save::trial_dir_of(own);
    const auto slot = save::read_slot(played);
    REQUIRE(slot);
    int n = 0;
    const auto run = CoopRogue::KitSlot(*slot, Age::child, CoopRogue::DefaultKit(), &n);
    REQUIRE(run);
    CHECK(n > 20);
    CHECK(save::write_trial_save(trial, *run, own) == save::WriteResult::written);
    // the run plays: its saves go into the trial folder only
    WriteFile(trial / "slot_00" / "progress.sav", CoopRogue::kit(story, Age::adult, CoopRogue::DefaultKit()));
    // Again: a stale slot and a half write in the trial folder; the folder holds exactly one slot after
    WriteFile(trial / "slot_03" / "progress.sav", Bytes(8, 9));
    WriteFile(trial / "slot_00.part" / "progress.sav", Bytes(8, 9));
    CHECK(save::write_trial_save(trial, *run, own) == save::WriteResult::written);
    std::vector<std::string> names;
    for (const auto& e : fs::directory_iterator(trial)) names.push_back(e.path().filename().string());
    std::sort(names.begin(), names.end());
    CHECK(names == std::vector<std::string>{"account.sav", "option.sav", "slot_00"});
    const auto in_trial = save::read_slot(trial / "slot_00");
    REQUIRE(in_trial);
    CHECK(*in_trial == *run);
    // back: the own folder as it was, every file of it
    CHECK(Tree(own) == before);
    const auto r = CoopRogue::Compare(hashes, CoopRogue::FolderHash(played));
    CHECK(r.files == 2);
    CHECK(r.differ == 0);
    // refusals: never into the own folder or a co-op folder, never from a co-op folder
    CHECK(save::write_trial_save(own, *run, own) == save::WriteResult::not_coop);
    CHECK(save::write_trial_save(save::coop_dir_of(own), *run, own) == save::WriteResult::not_coop);
    CHECK(save::write_trial_save(trial, *run, save::coop_dir_of(own)) == save::WriteResult::not_coop);
    CHECK(save::write_trial_save(trial, save::SaveSlot{}, own) == save::WriteResult::not_coop);
    CHECK(Tree(own) == before);
}

// design-rogue-core-p2-rows-0145 phase D (one load): the run file says where it loads.
namespace {

// A story save that stands in Hyrule Field (read-trial-p2-proofs-0145 N1: the kit slot's place, both twins = SavePos),
// with a story String64 and Vector3 beside the place that the kit never touches.
constexpr std::uint32_t kStoryText = 0x5eed0b03;
constexpr std::uint32_t kStoryVec = 0x5eed0b04;
Story PlacedStory() {
    Story s = FullStory();
    s.strings[CoopRogue::kSaveBanc] = "HyruleField_Adult";
    s.strings[kStoryText] = "HyruleField";
    s.vec3s[CoopRogue::kSavePos] = {53.269f, 151.775f, 121.706f};
    for (const std::uint32_t twin : CoopRogue::kSavePosTwins) s.vec3s[twin] = {53.269f, 151.775f, 121.706f};
    s.vec3s[kStoryVec] = {1.0f, 2.0f, 3.0f};
    return s;
}

}  // namespace

TEST_CASE("rogue kit: phase D: the hashes are the saved place's names") {
    CHECK(H("Sequence_CurrentBanc") == CoopRogue::kSaveBanc);
    CHECK(H("PlayerStatus.SavePos") == CoopRogue::kSavePos);
}

TEST_CASE("rogue kit: phase D: the place of each arena row by age") {
    using P = CoopRogue::Place;
    // sealed rooms: the scene's own start point (coop_start_points.inc), the same both ages
    for (const Age age : {Age::child, Age::adult}) {
        CHECK(CoopRogue::ArenaPlace(0, age) == P{"BarinadeStage", {42.41f, 102.01f, -98.14f}});
        CHECK(CoopRogue::ArenaPlace(1, age) == P{"GanondorfStage", {0.01f, 171.05f, -11.31f}});
        CHECK(CoopRogue::ArenaPlace(2, age) == P{"StalfosWeakStage", {-0.01f, 105.50f, -51.54f}});
        CHECK(CoopRogue::ArenaPlace(200, age) == CoopRogue::ArenaPlace(0, age));   // (an unknown id: the first row)
    }
    // Hyrule Field: the age's field scene at the row's land point
    CHECK(CoopRogue::ArenaPlace(3, Age::child) == P{"HyruleField_Child", {93.304f, 148.669f, 85.942f}});
    CHECK(CoopRogue::ArenaPlace(3, Age::adult) == P{"HyruleField_Adult", {93.304f, 148.669f, 85.942f}});
}

TEST_CASE("rogue kit: phase D: kit() writes the place, idempotent, story flags untouched") {
    const Bytes story = FakeSave(PlacedStory());
    REQUIRE(CoopRogue::ReadPlace(story) == CoopRogue::Place{"HyruleField_Adult", {53.269f, 151.775f, 121.706f}});
    for (const std::uint8_t arena : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{2}, std::uint8_t{3}}) {
        for (const Age age : {Age::child, Age::adult}) {
            const auto place = CoopRogue::ArenaPlace(arena, age);
            REQUIRE(place);
            int n = -1, n0 = -1;
            const Bytes plain = CoopRogue::kit(story, age, CoopRogue::DefaultKit(), &n0);
            const Bytes run = CoopRogue::kit(story, age, CoopRogue::DefaultKit(), &n, place);
            CHECK(n == n0);   // ('written': the item values, as before)
            CHECK(CoopRogue::ReadPlace(run) == place);
            CHECK(CoopRogue::kit(run, age, CoopRogue::DefaultKit(), nullptr, place) == run);
            // the place's bytes are the only difference from the kit without one: the banc's 64 bytes, SavePos, twins
            Bytes back = run;
            CHECK(CoopRogue::PutPlace(back, *CoopRogue::ReadPlace(story)) == 4);
            CHECK(back == plain);
            // story values beside it
            CHECK(At(run, "PlayerStatus.CurrentRupee") == 0u);
            CHECK(AtHash(run, kStoryBool, true) == 1u);
            CHECK(AtHash(run, kStoryInt, false) == 77u);
        }
    }
    // with no place the save's own place stays (a dev /trial kit, the trip of today)
    const Bytes dev = CoopRogue::kit(story, Age::adult, CoopRogue::DefaultKit());
    CHECK(CoopRogue::ReadPlace(dev) == CoopRogue::ReadPlace(story));
}

TEST_CASE("rogue kit: phase D: all or nothing, and a save with no place values is never changed by a place") {
    // no place values at all (every older fake save): nothing written, the bytes as kit() without a place
    const Bytes story = FakeSave(FullStory());
    const auto place = CoopRogue::ArenaPlace(0, Age::adult);
    REQUIRE(place);
    CHECK_FALSE(CoopRogue::ReadPlace(story));
    CHECK(CoopRogue::kit(story, Age::adult, CoopRogue::DefaultKit(), nullptr, place) ==
          CoopRogue::kit(story, Age::adult, CoopRogue::DefaultKit()));
    // a banc but no SavePos: nothing
    Story half = FullStory();
    half.strings[CoopRogue::kSaveBanc] = "HyruleField_Adult";
    Bytes b = FakeSave(half);
    const Bytes b0 = b;
    CHECK(CoopRogue::PutPlace(b, *place) == 0);
    CHECK(b == b0);
    // no twins: banc + SavePos only
    Story bare = FullStory();
    bare.strings[CoopRogue::kSaveBanc] = "HyruleField_Adult";
    bare.vec3s[CoopRogue::kSavePos] = {0.0f, 0.0f, 0.0f};
    Bytes c = FakeSave(bare);
    CHECK(CoopRogue::PutPlace(c, *place) == 2);
    CHECK(CoopRogue::ReadPlace(c) == place);
    // a banc the String64 cannot hold, or none: nothing
    Bytes d = FakeSave(PlacedStory());
    const Bytes d0 = d;
    CHECK(CoopRogue::PutPlace(d, CoopRogue::Place{std::string(64, 'x'), {}}) == 0);
    CHECK(CoopRogue::PutPlace(d, CoopRogue::Place{"", {}}) == 0);
    CHECK(d == d0);
    // not a save
    Bytes junk(40, 7);
    CHECK(CoopRogue::PutPlace(junk, *place) == 0);
    CHECK_FALSE(CoopRogue::ReadPlace(junk));
}

TEST_CASE("build-trial-child-start-0144: the run file is the kit's age, wearing the age's sword and shield") {
    // an adult story save (the owner's rc-0144-3 file): adult, the Master Sword and Hylian Shield worn
    Story s = FullStory();
    s.bools[H("Sequence_IsChildhood")] = 0;
    s.strings[H("PlayerStatus.EquipWeapon")] = "Weapon_Sword_Master";
    s.strings[H("PlayerStatus.EquipShield")] = "Weapon_Shield_Hylian";
    s.strings[H("PlayerStatus.EquipArmor")] = "Armor_Adult_Normal";
    const Bytes story = FakeSave(s);
    // (the String64s sit in the pool: a name is there when its bytes are)
    const auto has = [](const Bytes& p, std::string_view text) {
        return std::search(p.begin(), p.end(), text.begin(), text.end()) != p.end();
    };
    const Bytes child = CoopRogue::kit(story, Age::child, CoopRogue::DefaultKit());
    CHECK(At(child, "Sequence_IsChildhood", true) == 1u);
    CHECK(At(child, "IsGet.Weapon_Sword_Kokiri", true) == 1u);
    CHECK(At(child, "PouchData.Weapon_Sword_Master.StockNum") == 0u);
    CHECK(has(child, "Weapon_Sword_Kokiri"));
    CHECK(has(child, "Weapon_Shield_Deku"));
    CHECK_FALSE(has(child, "Weapon_Sword_Master"));
    CHECK_FALSE(has(child, "Weapon_Shield_Hylian"));
    CHECK(has(child, "Armor_Adult_Normal"));   // (the armor: the game's own, not the kit's to name)
    CHECK(CoopRogue::kit(child, Age::child, CoopRogue::DefaultKit()) == child);   // (idempotent)
    const Bytes adult = CoopRogue::kit(story, Age::adult, CoopRogue::DefaultKit());
    CHECK(At(adult, "Sequence_IsChildhood", true) == 0u);
    CHECK(has(adult, "Weapon_Sword_Master"));
    CHECK_FALSE(has(adult, "Weapon_Sword_Kokiri"));
    CHECK(CoopRogue::WearOf(Age::child).weapon == "Weapon_Sword_Kokiri");
    CHECK(CoopRogue::WearOf(Age::child).shield == "Weapon_Shield_Deku");
    CHECK(CoopRogue::WearOf(Age::adult).weapon == "Weapon_Sword_Master");
    CHECK(CoopRogue::WearOf(Age::adult).shield == "Weapon_Shield_Hylian");
    // a save with none of them: nothing written, no harm
    Bytes bare = FakeSave(Story{});
    CHECK(CoopRogue::PutAge(bare, Age::child) == 0);
    CHECK(bare == FakeSave(Story{}));
    Bytes p = story;
    CHECK(CoopRogue::PutAge(p, Age::child) == 3);
}
