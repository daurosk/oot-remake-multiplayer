// SPDX-License-Identifier: GPL-3.0-or-later
// Mods in co-op (lichii/hook/coop_mod_share.*): how a guest's mod list is
// compared with the host's, and the host's values handed to the loader.
#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "coop_mod_share.h"
#include "coop/protocol/codec.hpp"

using namespace coop::protocol;

namespace {
ModEntry Mod(const char* id, const char* version, std::uint8_t hash = 0) {
    ModEntry e{id, version, {}};
    e.hash[0] = hash;
    return e;
}
}  // namespace

TEST_CASE("mod share: the same mods in any order match, and hashes not known yet are not compared") {
    const ModList host{1, {Mod("rando", "1.0", 5), Mod("hud", "2", 7)}};
    CHECK(CoopModShare::Compare(host, ModList{0, {Mod("hud", "2", 7), Mod("rando", "1.0", 5)}}).empty());
    CHECK(CoopModShare::Compare(host, ModList{0, {Mod("hud", "2", 0), Mod("rando", "1.0", 5)}}).empty());
}

TEST_CASE("mod share: missing, extra, another version and other files each get a line") {
    const ModList host{1, {Mod("rando", "1.0", 5), Mod("hud", "2", 7), Mod("tunic", "", 1)}};
    const ModList mine{0, {Mod("rando", "1.1", 5), Mod("hud", "2", 8), Mod("camera", "3", 2)}};
    CHECK(CoopModShare::Compare(host, mine) ==
          std::vector<std::string>{"rando: you have 1.1, the host 1.0", "hud 2: your files differ from the host's",
                                   "missing tunic (the host has it)", "extra camera 3 (the host does not have it)"});
    CHECK(CoopModShare::Compare(host, mine, 2) ==
          std::vector<std::string>{"rando: you have 1.1, the host 1.0", "hud 2: your files differ from the host's",
                                   "and 2 more"});
    CHECK(CoopModShare::Compare(ModList{}, ModList{0, {Mod("x", "")}}) ==
          std::vector<std::string>{"extra x (the host does not have it)"});
}

TEST_CASE("mod share: a guest lists its looks-only mods only to a host that lists them (a host before 0.15.2)") {
    const ModList mine{0, {Mod("rando", "1.0", 5)}};
    const ModList looks{0, {Mod("tunic", "0", 1), Mod("voices", "0", 2)}};
    // A host without them: they stay out, so nothing differs and nothing is switched off.
    const ModList without{1, {Mod("rando", "1.0", 5)}};
    const ModList same = CoopModShare::WithLooks(mine, looks, without);
    CHECK(same == mine);
    CHECK(mod_diffs(without, same).empty());
    // An older host that runs one of them: listed, so it is not "missing".
    const ModList old_host{1, {Mod("rando", "1.0", 5), Mod("tunic", "0", 1)}};
    CHECK(mod_diffs(old_host, mine).size() == 1);
    const ModList both = CoopModShare::WithLooks(mine, looks, old_host);
    CHECK(both.mods.size() == 2);
    CHECK(mod_diffs(old_host, both).empty());
    // Hashed another way than the old host's (a Link model): sent as not known, so the list is the host's.
    ModList old_way = old_host, new_way = looks;
    mark_hash_way(old_way.mods[1].hash);
    mark_hash_way(new_way.mods[0].hash, kHashWayModels);
    const ModList model = CoopModShare::WithLooks(mine, new_way, old_way);
    REQUIRE(model.mods.size() == 2);
    CHECK(model.mods[1].hash == ModHash{});
    CHECK(mods_same(old_way, model));
    // Never twice, never past the message's end.
    CHECK(CoopModShare::WithLooks(both, looks, old_host) == both);
    ModList full;
    for (std::size_t i = 0; i < kMaxModEntries; ++i) full.mods.push_back(Mod(("m" + std::to_string(i)).c_str(), "0"));
    CHECK(CoopModShare::WithLooks(full, looks, old_host).mods.size() == kMaxModEntries);
}

TEST_CASE("mod share: with no session the loader is told at once there are no host values") {
    std::vector<int> told;
    CoopModShare::Provider p;
    p.host_values = [&](std::optional<std::vector<ModSetting>> v) { told.push_back(v ? 1 : 0); };
    CoopModShare::SetProvider(p);
    CoopModShare::Frame(nullptr);
    CoopModShare::Frame(nullptr);
    // Nothing came from a host before the first frame: told once, "none"; never again until something changes.
    CHECK(told.size() <= 1);
    CHECK(CoopModShare::TakeLines().empty());
    CHECK_FALSE(CoopModShare::Now().connected);
    CoopModShare::SetProvider({});
}

TEST_CASE("mod share: a player without the host's randomizer seed is found, and the lines name the player and seed (#59)") {
    CHECK(CoopModShare::IsSeedId("randomizer-n2bteykm"));
    CHECK_FALSE(CoopModShare::IsSeedId("randomizer-"));
    CHECK_FALSE(CoopModShare::IsSeedId("oot-remake-randomizer"));
    CHECK_FALSE(CoopModShare::IsSeedId("randomizer-N2BTEYKM"));  // ids are in lower case
    const ModList host{1, {Mod("hud", "2", 7), Mod("randomizer-n2bteykm", "0", 5)}};
    CHECK(CoopModShare::SeedMissing(host, ModList{2, {Mod("hud", "2", 7)}}) == "N2BTEYKM");
    CHECK(CoopModShare::SeedMissing(host, ModList{2, {}}) == "N2BTEYKM");
    CHECK(CoopModShare::SeedMissing(host, ModList{2, {Mod("randomizer-n2bteykm", "0", 5)}}).empty());
    CHECK(CoopModShare::SeedMissing(host, ModList{2, {Mod("randomizer-other111", "0", 5)}}) == "N2BTEYKM");
    CHECK(CoopModShare::SeedMissing(ModList{1, {Mod("hud", "2", 7)}}, ModList{2, {}}).empty());  // no seed: nothing
    const std::string line = CoopModShare::SeedlessLine(2, "Rev", "N2BTEYKM");
    CHECK(line.find("player 2 (Rev) runs WITHOUT the randomizer seed N2BTEYKM") != std::string::npos);
    CHECK(line.size() <= 200);
    CHECK(CoopModShare::SeedlessLine(3, "", "X").find("player 3 runs WITHOUT") != std::string::npos);
    CHECK(CoopModShare::SeedlessMineLine("N2BTEYKM").find("you run WITHOUT the host's randomizer seed N2BTEYKM") !=
          std::string::npos);
    CHECK(CoopModShare::SeedBackLine(2, "Rev") == "Mods: player 2 (Rev) runs the host's randomizer seed now");
}

TEST_CASE("mod share: the host's seed built into other files (another kit's OOTRR: another world) is found and said") {
    const ModList host{1, {Mod("hud", "2", 7), Mod("randomizer-n2bteykm", "0", 5)}};
    CHECK(CoopModShare::SeedFilesOther(host, ModList{2, {Mod("randomizer-n2bteykm", "0", 6)}}) == "N2BTEYKM");
    CHECK(CoopModShare::SeedFilesOther(host, ModList{2, {Mod("randomizer-n2bteykm", "0", 5)}}).empty());
    CHECK(CoopModShare::SeedFilesOther(host, ModList{2, {Mod("randomizer-n2bteykm", "0", 0)}}).empty());  // not hashed yet
    CHECK(CoopModShare::SeedFilesOther(ModList{1, {Mod("randomizer-n2bteykm", "0", 0)}},
                                       ModList{2, {Mod("randomizer-n2bteykm", "0", 6)}})
              .empty());
    CHECK(CoopModShare::SeedFilesOther(host, ModList{2, {}}).empty());  // missing: SeedMissing says it
    CHECK(CoopModShare::SeedFilesOther(host, ModList{2, {Mod("hud", "2", 9)}}).empty());  // not a seed
    const std::string line = CoopModShare::SeedOtherLine(2, "Rev-the-long-name", "N2BTEYKM");
    CHECK(line.find("player 2 (Rev-the-long-name) has the randomizer seed N2BTEYKM built unlike the host's") !=
          std::string::npos);
    CHECK(line.find("another OOTRR") != std::string::npos);
    CHECK(line.size() <= 200);
    const std::string mine = CoopModShare::SeedOtherMineLine("N2BTEYKM");
    CHECK(mine.find("update to the host's kit") != std::string::npos);
    CHECK(mine.size() <= 200);
}

namespace {
ModEntry Marked(const char* id, std::uint8_t hash) {
    ModEntry e = Mod(id, "0", hash);
    CoopModShare::MarkHashWay(e.hash);
    return e;
}
}  // namespace

TEST_CASE("mod share: hashes carry how they were made, and two ways are not compared as files (row 274)") {
    ModHash h{};
    h[0] = 5;
    CHECK(CoopModShare::HashWay(h) == 1);  // unmarked: a kit before 0.12.0
    CoopModShare::MarkHashWay(h);
    CHECK(CoopModShare::HashWay(h) == CoopModShare::kHashWay);
    CHECK(CoopModShare::kHashWay == 2);
    CHECK(h[0] == 5);
    // The same way: other files are other files (another OOTRR: another world).
    const ModList host{1, {Marked("randomizer-n2bteykm", 5), Marked("hud", 7)}};
    CHECK(CoopModShare::SeedFilesOther(host, ModList{2, {Marked("randomizer-n2bteykm", 6)}}) == "N2BTEYKM");
    CHECK(CoopModShare::SeedFilesOther(host, ModList{2, {Marked("randomizer-n2bteykm", 5)}}).empty());
    std::string seed = "untouched";
    CHECK(CoopModShare::SeedKitOther(host, ModList{2, {Marked("randomizer-n2bteykm", 6)}}, &seed) == 0);
    CHECK(seed == "untouched");
    // A guest on an older kit (unmarked hash): not 'built unlike', but which side is older.
    const ModList old_guest{2, {Mod("randomizer-n2bteykm", "0", 5), Mod("hud", "0", 7)}};
    CHECK(CoopModShare::SeedFilesOther(host, old_guest).empty());
    CHECK(CoopModShare::SeedKitOther(host, old_guest, &seed) < 0);
    CHECK(seed == "N2BTEYKM");
    // A host on an older kit: the guest (newer) is told the host's is older.
    const ModList old_host{1, {Mod("randomizer-n2bteykm", "0", 5)}};
    CHECK(CoopModShare::SeedKitOther(old_host, ModList{2, {Marked("randomizer-n2bteykm", 5)}}, &seed) > 0);
    CHECK(CoopModShare::SeedKitOther(old_host, ModList{2, {Mod("randomizer-n2bteykm", "0", 0)}}, &seed) == 0);
    // The Mods tab: one line for the kits, not one 'your files differ' per mod.
    CHECK(CoopModShare::Compare(host, old_guest) ==
          std::vector<std::string>{
              "your kit is older than the host's: your mod files can't be checked against its (update to its kit)"});
    CHECK(CoopModShare::Compare(ModList{1, {Mod("hud", "0", 7)}}, ModList{2, {Marked("hud", 8)}}) ==
          std::vector<std::string>{
              "the host's kit is older than yours: its mod files can't be checked against yours (the host updates)"});
    // The chat lines name the side that is older and fit the chat.
    const std::string older = CoopModShare::SeedKitLine(2, "Rev-the-long-name", "N2BTEYKM", false);
    CHECK(older.find("player 2 (Rev-the-long-name) is on a older kit") == std::string::npos);
    CHECK(older.find("is on an older kit than the host's") != std::string::npos);
    CHECK(older.find("it updates to the host's kit") != std::string::npos);
    CHECK(older.size() <= 200);
    const std::string newer = CoopModShare::SeedKitLine(2, "Rev-the-long-name", "N2BTEYKM", true);
    CHECK(newer.find("is on a newer kit than the host's") != std::string::npos);
    CHECK(newer.find("the host updates") != std::string::npos);
    CHECK(newer.size() <= 200);
    const std::string mine_newer = CoopModShare::SeedKitMineLine("N2BTEYKM", true);
    CHECK(mine_newer.find("the host's kit is older than yours") != std::string::npos);
    CHECK(mine_newer.size() <= 200);
    const std::string mine_older = CoopModShare::SeedKitMineLine("N2BTEYKM", false);
    CHECK(mine_older.find("update to the host's kit") != std::string::npos);
    CHECK(mine_older.size() <= 200);
}

TEST_CASE("mod share: the randomizer settings by name, and the seed lines fit a chat line") {
    CHECK(CoopModShare::RandoSettingsName(std::nullopt).empty());
    CHECK(CoopModShare::RandoSettingsName(std::vector<ModSetting>{{"coop", "race", "off"}}).empty());
    CHECK(CoopModShare::RandoSettingsName(std::vector<ModSetting>{{"oot-remake-randomizer", "seed", "ABC"}}) ==
          "default");
    CHECK(CoopModShare::RandoSettingsName(std::vector<ModSetting>{{"oot-remake-randomizer", "preset", "keysanity"},
                                                                  {"oot-remake-randomizer", "settings", ""}}) ==
          "keysanity");
    CHECK(CoopModShare::RandoSettingsName(std::vector<ModSetting>{
              {"oot-remake-randomizer", "preset", "default"},
              {"oot-remake-randomizer", "settings", " OOTRR1-AMAQABABAADACAQHAEBA6AIACAAQ"}}) ==
          "settings string OOTRR1-AMAQABABAADAC...");
    const std::string extra = CoopModShare::SeedExtraLine(2, "Rev-the-long-name", "XYZ-KEYSANITY");
    CHECK(extra.find("player 2 (Rev-the-long-name) plays the randomizer seed XYZ-KEYSANITY") != std::string::npos);
    CHECK(extra.size() <= 200);
    CHECK(CoopModShare::SeedlessLine(2, "Rev-the-long-name", "N2BTEYKM-KEYSANITY").size() <= 200);
}

TEST_CASE("mod share: seed gate, HELLO's seeds wait for the hash, and come as the list's seed entries") {
    bool hashed = false;
    ModList list{0, {Mod("hud", "2", 7), Mod("randomizer-abc", "1")}};
    CoopModShare::Provider p;
    p.mine = [&] { return std::optional<ModList>(list); };
    p.hashed = [&] { return hashed; };
    CoopModShare::SetProvider(p);
    CHECK_FALSE(CoopModShare::HelloSeeds().has_value());   // not hashed yet: the join waits
    hashed = true;
    list.mods[1] = Mod("randomizer-abc", "1", 5);
    const auto seeds = CoopModShare::HelloSeeds();
    REQUIRE(seeds.has_value());
    CHECK(*seeds == std::vector<ModEntry>{Mod("randomizer-abc", "", 5)});   // (only the seed, no version)
    list.mods.pop_back();
    CHECK(CoopModShare::HelloSeeds() == std::optional<std::vector<ModEntry>>(std::vector<ModEntry>{}));
    CoopModShare::SetProvider({});
    CHECK(CoopModShare::HelloSeeds() == std::optional<std::vector<ModEntry>>(std::vector<ModEntry>{}));   // no loader
    // Release gate 0.13.0: co-op started before the mod loader: the join waits for it, never "no seed".
    CoopModShare::ExpectProvider();
    CHECK_FALSE(CoopModShare::HelloSeeds().has_value());
    hashed = false;
    list.mods.push_back(Mod("randomizer-abc", "1"));
    CoopModShare::SetProvider(p);
    CHECK_FALSE(CoopModShare::HelloSeeds().has_value());   // its list, not hashed yet: still waits
    hashed = true;
    list.mods.back() = Mod("randomizer-abc", "1", 5);
    REQUIRE(CoopModShare::HelloSeeds().has_value());
    CHECK(*CoopModShare::HelloSeeds() == std::vector<ModEntry>{Mod("randomizer-abc", "", 5)});
    CoopModShare::ExpectProvider();   // (a loader already there: no wait)
    CHECK(CoopModShare::HelloSeeds().has_value());
    CoopModShare::ExpectProvider();
    CoopModShare::SetProvider({});
    CHECK(CoopModShare::HelloSeeds() == std::optional<std::vector<ModEntry>>(std::vector<ModEntry>{}));   // no loader
    CHECK_FALSE(CoopModShare::TakeRefusal().has_value());
}

// Row 447: the host's list keeps a long OOTRR settings string (up to kMaxModSettingValueChars) and fits one message:
// a value that would take all values past kMaxModSettingValuesBytes, or is too long by itself, is left out.
TEST_CASE("mod share: the host's settings fit one MOD_SETTINGS, a long settings string kept (row 447)") {
    const std::string longest(kMaxModSettingValueChars, 'Q');
    std::vector<ModSetting> s{{"coop", "gold", "1"},
                              {"oot-remake-randomizer", "settings", longest},
                              {"other", "a", longest},                                  // past the total: out
                              {"other", "b", std::string(kMaxModSettingValueChars + 1, 'x')},  // too long: out
                              {"oot-remake-randomizer", "seed", "abcd1234"}};
    CoopModShare::FitSettings(s);
    REQUIRE(s.size() == 3);
    CHECK(s[0].key == "gold");
    CHECK(s[1].value == longest);
    CHECK(s[2].key == "seed");
    CHECK(encode(Message{ModSettings{kPlayerSelf, s}}).has_value());
    // Another mod's long value before the randomizer's: the settings string is still kept whole, the other left out.
    std::vector<ModSetting> t{{"other", "a", longest}, {"oot-remake-randomizer", "seed", "abcd1234"},
                              {"oot-remake-randomizer", "settings", longest}};
    CoopModShare::FitSettings(t);
    REQUIRE(t.size() == 2);
    CHECK(t[0].key == "seed");
    CHECK(t[1].value == longest);
    // More than kMaxModSettingEntries: the randomizer's entries past the 32nd are kept, the last other ones go.
    std::vector<ModSetting> many;
    for (std::size_t i = 0; i < kMaxModSettingEntries + 5; ++i) many.push_back({"other", "k" + std::to_string(i), "1"});
    many.push_back({"oot-remake-randomizer", "seed", "abcd1234"});
    many.push_back({"oot-remake-randomizer", "settings", longest});
    CoopModShare::FitSettings(many);
    REQUIRE(many.size() == kMaxModSettingEntries);
    CHECK(many[0].key == "k0");
    CHECK(many[kMaxModSettingEntries - 3].key == "k29");   // k0..k29 kept, k30.. left out
    CHECK(many[kMaxModSettingEntries - 2].key == "seed");
    CHECK(many[kMaxModSettingEntries - 1].value == longest);
    CHECK(encode(Message{ModSettings{kPlayerSelf, many}}).has_value());
}
