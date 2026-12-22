// Tests for the one-time pickups the object walk notes (lichii/hook/coop_pickups.cpp).
#include <doctest/doctest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "coop_pickups.h"
#include "../test_temp.h"

namespace {

void WriteFile(const std::filesystem::path& p, const std::string& text) {
    std::filesystem::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary);
    out << text;
}

std::string Utf8(const std::filesystem::path& p) {
    const std::u8string u = p.u8string();
    return std::string(u.begin(), u.end());
}

} // namespace

TEST_CASE("pickups: FNV-1a 64 as the kit's start writes it") {
    CHECK(CoopPickups::Fnv64Hex("") == "cbf29ce484222325");
    CHECK(CoopPickups::Fnv64Hex("a") == "af63dc4c8601ec8c");
}

TEST_CASE("pickups: the one-time list of the kit's start (row 219)") {
    const auto list = CoopPickups::ParseOneTime(
        "coop-one-time-keys 1\r\ngame 0123456789abcdef\r\nserved OoT Randomizer x/romfs/GameData/GameDataList.byml.zs "
        "00000000000000aa\r\npickup 0000000000000010\r\npickup 16\r\nholder 0000000000000013\r\n");
    REQUIRE(list);
    CHECK(list->pickups == std::vector<std::uint64_t>{0x10, 0x16});
    CHECK(list->holders == std::vector<std::uint64_t>{0x13});
    CHECK(list->served == "OoT Randomizer x/romfs/GameData/GameDataList.byml.zs");  // (a path with spaces)
    CHECK(list->served_fnv == "00000000000000aa");
    const auto own = CoopPickups::ParseOneTime("coop-one-time-keys 1\ngame 1\nserved - -\npickup 10\n");
    REQUIRE(own);
    CHECK(own->served.empty());
    std::string why;
    for (const char* bad : {"", "coop-one-time-keys 6\nserved - -\n", "coop-one-time-keys 1\npickup 10\n",
                            "coop-one-time-keys 1\nserved - -\npickup zz\n", "coop-one-time-keys 1\nserved - -\npickup 0\n",
                            "coop-one-time-keys 1\nserved - -\nkey 10\n", "coop-one-time-keys 1\nserved x 12\n",
                            "coop-one-time-keys 1\nserved - -\nholder 11112222333344445\n",
                            "coop-one-time-keys 2\nserved - -\nflag 0\n", "coop-one-time-keys 2\nserved - -\nflag 123456789\n",
                            "coop-one-time-keys 2\nserved - -\nflag \n", "coop-one-time-keys 2\nserved - -\nflag xy\n",
                            "coop-one-time-keys 2\nserved - -\ntwin 0\n", "coop-one-time-keys 3\nserved - -\nheart 10\n",
                            "coop-one-time-keys 3\nserved - -\nheart 10 rupee\n", "coop-one-time-keys 3\nserved - -\nheart 0 piece\n",
                            "coop-one-time-keys 3\nserved - -\nheart zz container\n",
                            "coop-one-time-keys 4\nserved - -\nheart 1689cebe8 chest\n",
                            "coop-one-time-keys 4\nserved - -\nheart 0 reward\n",
                            "coop-one-time-keys 5\nserved - -\nchest 1f\n", "coop-one-time-keys 5\nserved - -\nchest 0 10\n",
                            "coop-one-time-keys 5\nserved - -\nchest 123456789 10\n",
                            "coop-one-time-keys 5\nserved - -\nchest 1f 0\n"}) {
        CAPTURE(bad);
        why.clear();
        CHECK_FALSE(CoopPickups::ParseOneTime(bad, &why));
        CHECK_FALSE(why.empty());
    }
}

TEST_CASE("pickups: an OOTRR 0.9.0 seed's gold twins in the one-time list (row 471)") {
    const auto list = CoopPickups::ParseOneTime(
        "coop-one-time-keys 2\ngame 1\nserved seed/romfs/GameData/GameDataList.byml.zs 00000000000000aa\n"
        "pickup 10\nholder 13\ntwin 9f0e1d2c3b4a5968\ntwin 21\nflag 8a7b6c5d\nflag ff\n");
    REQUIRE(list);
    CHECK(list->pickups == std::vector<std::uint64_t>{0x10});
    CHECK(list->holders == std::vector<std::uint64_t>{0x13});
    CHECK(list->twins == std::vector<std::uint64_t>{0x9f0e1d2c3b4a5968ull, 0x21});
    CHECK(list->flags == std::vector<std::uint32_t>{0x8a7b6c5du, 0xffu});
    // An older kit's list (head 1) still reads, with no twins.
    const auto old = CoopPickups::ParseOneTime("coop-one-time-keys 1\ngame 1\nserved - -\npickup 10\n");
    REQUIRE(old);
    CHECK(old->twins.empty());
    CHECK(old->flags.empty());
}

TEST_CASE("pickups: the heart lines of a head 3 list (rows 514/515)") {
    const auto list = CoopPickups::ParseOneTime(
        "coop-one-time-keys 3\ngame 1\nserved - -\npickup 10\npickup 19\nheart 0000000000000010 piece\n"
        "heart 19 container\n");
    REQUIRE(list);
    CHECK(list->pickups == std::vector<std::uint64_t>{0x10, 0x19});
    REQUIRE(list->hearts.size() == 2);
    CHECK(list->hearts[0].key == 0x10);
    CHECK(list->hearts[0].source == CoopPickups::HeartSource::piece);
    CHECK(list->hearts[1].key == 0x19);
    CHECK(list->hearts[1].source == CoopPickups::HeartSource::container);
    const auto old = CoopPickups::ParseOneTime("coop-one-time-keys 2\ngame 1\nserved - -\npickup 10\n");
    REQUIRE(old);
    CHECK(old->hearts.empty());
}

TEST_CASE("pickups: a head 4 list's chest and reward heart lines (design-fix-heart-restore phase 2)") {
    const auto list = CoopPickups::ParseOneTime(
        "coop-one-time-keys 4\ngame 1\nserved - -\nheart 689cebe8 chest\nheart 0000000000000019 container\n"
        "heart 10 piece\nheart f1891f6e reward\n");
    REQUIRE(list);
    REQUIRE(list->hearts.size() == 4);
    CHECK(list->hearts[0].key == 0x689cebe8u);
    CHECK(list->hearts[0].source == CoopPickups::HeartSource::chest);
    CHECK(list->hearts[1].source == CoopPickups::HeartSource::container);
    CHECK(list->hearts[2].source == CoopPickups::HeartSource::piece);
    CHECK(list->hearts[3].key == 0xf1891f6eu);
    CHECK(list->hearts[3].source == CoopPickups::HeartSource::reward);
}

TEST_CASE("pickups: a head 5 list's seed chests, only while the seed's list is the same") {
    const auto dir = ModTestDir("coop_seed_chests_test");
    std::filesystem::remove_all(dir);
    const std::string served = "seed/romfs/GameData/GameDataList.Product.110.byml.zs";
    WriteFile(dir / served, "the seed's list");
    WriteFile(dir / CoopPickups::kOneTimeFile,
              "coop-one-time-keys 5\ngame 1\nserved " + served + " " + CoopPickups::Fnv64Hex("the seed's list") +
                  "\npickup 10\nchest 0000001f 6d60b2f312e38b28\n");
    std::string note;
    auto list = CoopPickups::LoadOneTime(Utf8(dir / CoopPickups::kOneTimeFile), note);
    REQUIRE(list);
    CHECK(note.empty());
    REQUIRE(list->chests.size() == 1);
    CHECK(list->chests[0].flag == 0x1fu);
    CHECK(list->chests[0].key == 0x6d60b2f312e38b28ull);
    // Another seed picks other Bools: this one's are not shared.
    WriteFile(dir / served, "another seed's list");
    list = CoopPickups::LoadOneTime(Utf8(dir / CoopPickups::kOneTimeFile), note);
    REQUIRE(list);
    CHECK(list->chests.empty());
    CHECK(list->pickups.size() == 1);
    CHECK(note.find("1 seed chests, 0 one-time holders") == 0);
    std::filesystem::remove_all(dir);
}

TEST_CASE("pickups: a one-time list's holders only while its served list is the same (row 219)") {
    const auto dir = ModTestDir("coop_one_time_test");
    std::filesystem::remove_all(dir);
    const std::string served = "seed mod/romfs/GameData/GameDataList.Product.110.byml.zs";
    WriteFile(dir / served, "the seed's list");
    const std::string head = "coop-one-time-keys 1\ngame 1\nserved " + served + " ";
    WriteFile(dir / CoopPickups::kOneTimeFile,
              head + CoopPickups::Fnv64Hex("the seed's list") + "\npickup 10\nholder 13\ntwin 21\nflag 8a7b6c5d\nheart 10 piece\n");
    std::string note;
    auto list = CoopPickups::LoadOneTime(Utf8(dir / CoopPickups::kOneTimeFile), note);
    REQUIRE(list);
    CHECK(note.empty());
    CHECK(list->holders == std::vector<std::uint64_t>{0x13});
    CHECK(list->twins == std::vector<std::uint64_t>{0x21});
    CHECK(list->flags == std::vector<std::uint32_t>{0x8a7b6c5du});
    // A seed built or removed since the kit's start: its pots may reset again, so they are not shared.
    WriteFile(dir / served, "another seed's list");
    list = CoopPickups::LoadOneTime(Utf8(dir / CoopPickups::kOneTimeFile), note);
    REQUIRE(list);
    CHECK(list->pickups == std::vector<std::uint64_t>{0x10});
    CHECK(list->holders.empty());
    CHECK(list->twins.empty());  // (row 471: another seed's gold twins are not the served game's)
    CHECK(list->flags.empty());
    CHECK(list->hearts.size() == 1);  // (rows 514/515: the game's own placements stay)
    CHECK(note.find("1 one-time holders, 1 gold-twin pickups and 1 gold-twin flags left out") != std::string::npos);
    std::filesystem::remove_all(dir);
    CHECK_FALSE(CoopPickups::LoadOneTime(Utf8(dir / CoopPickups::kOneTimeFile), note));
    CHECK(note.find("no ") == 0);
}

TEST_CASE("pickups: the listed placements, holders apart, until a reset") {
    CoopPickups::OneTime list;
    list.pickups = {0x10};
    list.holders = {0x13};
    list.twins = {0x21};
    list.flags = {0x8a7b6c5du};
    CoopPickups::SetOneTime(list);
    CHECK(CoopPickups::IsOneTime(0x10));
    CHECK(CoopPickups::IsOneTime(0x13));
    CHECK_FALSE(CoopPickups::IsOneTimeHolder(0x10));
    CHECK(CoopPickups::IsOneTimeHolder(0x13));
    CHECK(CoopPickups::IsOneTime(0x21));  // row 471: a gold twin's pickup goes by key, but it is no breakable
    CHECK_FALSE(CoopPickups::IsOneTimeHolder(0x21));
    CHECK_FALSE(CoopPickups::IsOneTime(0x11));
    CoopPickups::Reset();
    CHECK_FALSE(CoopPickups::IsOneTime(0x10));
    CHECK_FALSE(CoopPickups::IsOneTimeHolder(0x13));
    CHECK_FALSE(CoopPickups::IsOneTime(0x21));
}

TEST_CASE("pickups: the one-time pickups by name") {
    for (const char* name : {"Enemy_Skulltula_Gold", "Obj_Token_Gold", "Obj_Heart_Container",
                             "Obj_Heart_Piece", "Obj_Heart_Piece_Digging_Hole",
                             "Obj_Heart_Piece_MiniGame", "Obj_GerudoValley_Heart_Piece",
                             "Obj_RupeeToken_Silver", "Obj_Rupee_Green", "Obj_Rupee_Red",
                             "Obj_Heart", "Obj_Heart_InWater"}) {
        CAPTURE(name);
        CHECK(CoopPickups::IsPickup(name));
    }
    for (const char* name : {"Enemy_Skulltula", "Obj_Heart_Shootable", "Obj_MiniGame_SmallKey",
                             "Obj_Dungeon_SmallKey", "Obj_Dungeon_SmallKey_GerudoFortress_01",
                             "Obj_OrnamentalRupee_Green", "Obj_silverRupeeCounter",
                             "Pouch_Heart_Piece", "HeartPieceAnchor", "Obj_Pot_A_01", "Item_Token_Gold"}) {
        CAPTURE(name);
        CHECK_FALSE(CoopPickups::IsPickup(name));
    }
}

TEST_CASE("pickups: each placed pickup is noted once, in order") {
    CoopPickups::Reset();
    CoopPickups::Note("Enemy_Skulltula_Gold", 0x11);
    CoopPickups::Note("Obj_Pot_A_01", 0x22);           // not a pickup
    CoopPickups::Note("Obj_Heart_Container", 0);       // made by the game: no placement
    CoopPickups::Note("Obj_Heart_Container", ~std::uint64_t{0});
    CoopPickups::Note("Obj_Heart_Container", 0x33);
    CoopPickups::Note("Enemy_Skulltula_Gold", 0x11);   // seen again
    CHECK(CoopPickups::Since(0) == std::vector<std::uint64_t>{0x11, 0x33});
    CHECK(CoopPickups::Since(1) == std::vector<std::uint64_t>{0x33});
    CHECK(CoopPickups::Since(2).empty());
    CHECK(CoopPickups::Since(9).empty());
    CoopPickups::Note("Obj_Token_Gold", 0x44);
    CHECK(CoopPickups::Since(2) == std::vector<std::uint64_t>{0x44});
    CoopPickups::Reset();
    CHECK(CoopPickups::Since(0).empty());
}

TEST_CASE("pickups: what the start merge said (fix-local-coop-profile-files-0141)") {
    const std::string text =
        "Size tables: merged\r\nOne-time pickups: not listed without the game's own GameData and Banc (--romfs)\n"
        "Actor packs: CS's Pack/Actor/Player_Adult.pack.zs merged\nActor packs: CS's Player_Child has no LiftableRef\n"
        "ended 1\n";
    CHECK(CoopPickups::MergeSaidOf(text, "One-time pickups:") ==
          "One-time pickups: not listed without the game's own GameData and Banc (--romfs); the start merge's last word: "
          "ended 1");
    CHECK(CoopPickups::MergeSaidOf(text, "Actor packs:", "Player_Child") ==
          "Actor packs: CS's Player_Child has no LiftableRef; the start merge's last word: ended 1");
    CHECK(CoopPickups::MergeSaidOf("cut after 180000 ms\n", "One-time pickups:") ==
          "the start merge's last word: cut after 180000 ms");
    CHECK(CoopPickups::MergeSaidOf("", "One-time pickups:").empty());
}

TEST_CASE("pickups: the merged Player_Child the lift line names, as merged or changed (fix-lift-rando-seed-pack-0144)") {
    const std::filesystem::path mods = ModTestDir("pickups-merged-file-now");
    const std::string rel = "Pack/Actor/Player_Child.pack.zs";
    const std::string merged = "merged pack bytes";
    WriteFile(mods / "randomizer-WTZNH2QT" / "romfs" / "Pack" / "Actor" / "Player_Child.pack.zs", merged);
    WriteFile(mods / "randomizer-WTZNH2QT" / "_coop-archives" / "Pack" / "Actor" / "Player_Child.pack.zs.txt",
              "coop-members 5\r\nout randomizer-WTZNH2QT/romfs/Pack/Actor/Player_Child.pack.zs " +
                  std::to_string(merged.size()) + " " + CoopPickups::Fnv64Hex(merged) +
                  "\r\nin coop-puppet/romfs/Pack/Actor/Player_Child.pack.zs 3 0000000000000000\r\n");
    // the v0.14.2 words (rows 1149 1150), the dev verdict line, and a fresh merge's line
    const std::string held = "Actor packs: randomizer-WTZNH2QT's Pack/Actor/Player_Child.pack.zs has the puppet pack's "
                             "members already (merged at an earlier start).; the start merge's last word: ended 0";
    CHECK(CoopPickups::MergedFileNow(mods, held, rel) == "served randomizer-WTZNH2QT's as merged");
    CHECK(CoopPickups::MergedFileNow(mods, "Actor packs: randomizer-WTZNH2QT's Player_Child gives Link his Liftable "
                                           "(checked).", rel) == "served randomizer-WTZNH2QT's as merged");
    CHECK(CoopPickups::MergedFileNow(mods, "Actor packs: the game reads randomizer-WTZNH2QT's " + rel + "; merged in",
                                     rel) == "served randomizer-WTZNH2QT's as merged");
    // something rewrote it after the merge (the seed's own copy put back): said with both lengths
    WriteFile(mods / "randomizer-WTZNH2QT" / "romfs" / "Pack" / "Actor" / "Player_Child.pack.zs", "own");
    CHECK(CoopPickups::MergedFileNow(mods, held, rel) ==
          "randomizer-WTZNH2QT's changed since the merge (3 bytes, merged " + std::to_string(merged.size()) + ")");
    // a mod folder name with spaces; no stamp; nothing named
    WriteFile(mods / "OoT Character Select" / "romfs" / "Pack" / "Actor" / "Player_Child.pack.zs", merged);
    CHECK(CoopPickups::MergedFileNow(mods, "Actor packs: OoT Character Select's " + rel + " has", rel) ==
          "OoT Character Select's has no merge stamp");
    WriteFile(mods / "OoT Character Select" / "_coop-archives" / "Pack" / "Actor" / "Player_Child.pack.zs.txt",
              "out OoT Character Select/romfs/Pack/Actor/Player_Child.pack.zs " + std::to_string(merged.size()) + " " +
                  CoopPickups::Fnv64Hex(merged) + "\n");
    CHECK(CoopPickups::MergedFileNow(mods, "Actor packs: OoT Character Select's " + rel + " has", rel) ==
          "served OoT Character Select's as merged");
    CHECK(CoopPickups::MergedFileNow(mods, "the start merge's last word: ended 0", rel).empty());
    std::filesystem::remove_all(mods);
}

TEST_CASE("pickups: only keys our game's 64-bit key list holds are shared as flags (row 1180)") {
    const std::vector<std::uint64_t> keys{0x11, 0xa3cec9ac7c7e6ca0ull, 0x33, 0x44};
    // 0xa3cec9ac7c7e6ca0 is not in the list; 0x44's answer is nothing (the list not in): stop there.
    const auto split = CoopPickups::SplitByList(keys, [](std::uint64_t k) -> std::optional<bool> {
        if (k == 0x44) return std::nullopt;
        return k != 0xa3cec9ac7c7e6ca0ull;
    });
    CHECK(split.share == std::vector<std::uint64_t>{0x11, 0x33});
    CHECK(split.not_listed == std::vector<std::uint64_t>{0xa3cec9ac7c7e6ca0ull});
    CHECK(split.taken == 3);  // 0x44 is asked again next frame
    const auto none = CoopPickups::SplitByList(keys, [](std::uint64_t) -> std::optional<bool> { return std::nullopt; });
    CHECK(none.taken == 0);
    CHECK(none.share.empty());
    const auto all = CoopPickups::SplitByList(keys, [](std::uint64_t) -> std::optional<bool> { return true; });
    CHECK(all.share == keys);  // Solo and every list that holds them: as before
    CHECK(all.taken == keys.size());
}

TEST_CASE("pickups: the start merge's why lines ride along (fix-start-merge-essentials-0142)") {
    const std::string text =
        "Game files: 8668 of the game's files taken out of OoT.nup for the merge (once, kept in x)\n"
        "Game files: not read from g (OSError: busy): merged without the game's own files.\n"
        "ZsDic.pack.zs: Seed is a downloaded mod and wins it: not merged; move a mod from your mods folder below it\n"
        "Size tables: merged\nSize tables: not merged (MergeError: bad)\n"
        "One-time pickups: 348 placed pickups\nOther: x\nended 1\n";
    CHECK(CoopPickups::MergeSaidOf(text, "One-time pickups:") ==
          "Game files: not read from g (OSError: busy): merged without the game's own files.; "
          "ZsDic.pack.zs: Seed is a downloaded mod and wins it: not merged; move a mod from your mods folder below it; "
          "One-time pickups: 348 placed pickups; the start merge's last word: ended 1");
    CHECK(CoopPickups::MergeSaidOf("Size tables: not merged (SystemExit)\nended 1\n", "Actor packs:", "Player_Child") ==
          "Size tables: not merged (SystemExit); the start merge's last word: ended 1");
}
