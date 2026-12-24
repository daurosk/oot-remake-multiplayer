// SPDX-License-Identifier: GPL-3.0-or-later
// The mod loader (hookshot/src/coop_mod_*, coop_mods.*, docs/mods.md) without
// the game: the JSON reader, mod.json, the folder scan, the order and switches
// in coop-mods.list as patch 0011's host/mods.c reads them, the settings, the
// hashes, and the Mods tab's Loader in a temporary mods folder.
#include <doctest/doctest.h>
#include "coop_test_paths.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "coop/protocol/mod_world.hpp"
#include "mod_temp.h"
#include "coop_mod_api.h"
#include "coop_mod_json.h"
#include "coop_mod_library.h"
#include "coop_enemy_forms.h"
#include "coop_forms_switch.h"
#include "coop_mods.h"
#include "hos_coop_binding.h"
#include "hos_coop_mods.h"

namespace fs = std::filesystem;
using namespace CoopMods;

namespace {

std::string Slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    std::string out;
    for (const char c : s.str()) {
        if (c != '\r') out += c;
    }
    return out;
}

// A patch file's hash as exefs_patches.txt writes it (8 lower-case hex digits).
std::string Fnv32Hex(const std::string& bytes) {
    char out[16];
    std::snprintf(out, sizeof out, "%08lx", hos_coop_mods_fnv32(HOS_COOP_MODS_FNV32_START, bytes.data(), bytes.size()));
    return out;
}

void Put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << text;
}

struct TempMods {
    fs::path root;
    explicit TempMods(const char* name) : root(ModTestDir(name)) {
        std::error_code ec;
        fs::remove_all(root, ec);
        fs::create_directories(root);
    }
    ~TempMods() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    // A mod with one game file.
    void Romfs(const std::string& name, const std::string& file = "UI/a.zs", const std::string& bytes = "x") const {
        Put(root / FromUtf8(name) / "romfs" / FromUtf8(file), bytes);
    }
    void Json(const std::string& name, const std::string& text) const { Put(root / FromUtf8(name) / kManifestFile, text); }
};

// What host/mods.c (patch 0011) indexes with this list text: the same calls it makes, over the mods' names.
std::vector<std::string> ExeOrder(const std::string& list_text, std::vector<std::string> names) {
    auto list = std::make_unique<HosCoopModsList>();
    hos_coop_mods_parse(list_text.data(), list_text.size(), list.get());
    std::vector<std::pair<int, std::string>> ranked;
    for (const auto& n : names) {
        const int rank = hos_coop_mods_rank(list.get(), n.c_str());
        if (rank >= 0) ranked.emplace_back(rank, n);
    }
    std::sort(ranked.begin(), ranked.end(), [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first < b.first : NameLess(a.second, b.second);
    });
    std::vector<std::string> out;
    for (auto& [r, n] : ranked) out.push_back(n);
    return out;
}

const fs::path kRepo = fs::path(COOP_TEST_SOURCE_DIR) / "..";

}  // namespace

TEST_CASE("mods: the JSON reader is strict and reads back what it writes") {
    using CoopModJson::Parse;
    std::string why;
    const auto v = Parse("\xef\xbb\xbf{\"a\": [1, -2.5e1, true, null, \"x\\u00e9\\ud83d\\ude00\\n\"], \"b\": {}}", &why);
    REQUIRE(v);
    REQUIRE(v->Get("a")->array.size() == 5);
    CHECK(v->Get("a")->array[1].number == -25);
    CHECK(v->Get("a")->array[4].string == "x\xc3\xa9\xf0\x9f\x98\x80\n");
    CHECK(Parse(CoopModJson::Write(*v))->Get("a")->array[4].string == v->Get("a")->array[4].string);
    for (const char* bad : {"", "{", "{\"a\":1,}", "[1,]", "01", "1.", "\"\\x\"", "\"\\ud800\"", "\"a\nb\"", "{} x",
                            "NaN", "1e999", "tru", "{a:1}"}) {
        INFO(bad);
        CHECK_FALSE(Parse(bad, &why));
        CHECK_FALSE(why.empty());
    }
    std::string deep(40, '[');
    deep += std::string(40, ']');
    CHECK_FALSE(Parse(deep));
    CHECK_FALSE(Parse(std::string(CoopModJson::kMaxText + 1, ' ')));
    // The last of a key twice counts.
    CHECK(Parse("{\"k\": 1, \"k\": 2}")->Number("k") == 2);
}

TEST_CASE("mods: mod.json is read strictly and says why it is refused") {
    std::string why;
    const auto m = ParseManifest(R"({
        "id": "ootrr", "name": "Randomizer", "version": "1.2.0", "author": "someone", "coop": "everyone", "api": 1,
        "code": {"windows": "bin/mod.dll", "linux": "bin/libmod.so"},
        "settings": [
          {"key": "logic", "type": "choice", "choices": ["glitchless", {"value": "none", "name": "No logic"}]},
          {"key": "hearts", "type": "number", "min": 1, "max": 20, "default": 3, "restart": true, "shared": true},
          {"key": "seed", "type": "text", "max_length": 16},
          {"key": "fast", "name": "Fast text"}
        ]})",
                                 "Folder", &why);
    REQUIRE_MESSAGE(m, why);
    CHECK(m->id == "ootrr");
    CHECK(m->api == 1);
    CHECK(m->share == Share::Everyone);
#ifdef _WIN32
    CHECK(m->code == "bin/mod.dll");
#else
    CHECK(m->code == "bin/libmod.so");
#endif
    REQUIRE(m->settings.size() == 4);
    CHECK(m->settings[0].initial == "glitchless");
    CHECK(m->settings[0].choices[1].second == "No logic");
    CHECK(m->settings[1].initial == "3");
    CHECK(m->settings[1].restart);
    CHECK(m->settings[3].type == SettingType::Toggle);
    CHECK(m->settings[3].initial == "0");
    CHECK(ValidValue(m->settings[1], "20"));
    CHECK_FALSE(ValidValue(m->settings[1], "21"));
    CHECK_FALSE(ValidValue(m->settings[1], "inf"));
    CHECK_FALSE(ValidValue(m->settings[0], "other"));
    CHECK_FALSE(ValidValue(m->settings[2], std::string(17, 'a')));

    // Without the optional members: the folder's name gives the id and the name.
    const auto plain = ParseManifest("{}", "My Mod!", &why);
    REQUIRE(plain);
    CHECK(plain->id == "my-mod-");
    CHECK(plain->name == "My Mod!");
    CHECK(plain->version == "0");
    CHECK_FALSE(plain->file_select);   // (a save screen's file select only when it says so)
    const auto picker = ParseManifest(R"({"id": "picker", "file_select": true})", "f", &why);
    REQUIRE(picker);
    CHECK(picker->file_select);
    const auto not_picker = ParseManifest(R"({"file_select": false})", "f", &why);
    REQUIRE(not_picker);
    CHECK_FALSE(not_picker->file_select);

    for (const char* bad : {
             "[]", R"({"id": "Bad Id"})", R"({"id": "-x"})", R"({"name": ""})", R"({"coop": "some"})",
             R"({"api": 1.5})", R"({"code": "../x.dll"})", R"({"code": "C:/x.dll"})", R"({"code": "/x.dll"})",
             R"({"code": 3})", R"({"settings": [{"key": "A"}]})", R"({"settings": [{"key": "a"}, {"key": "a"}]})",
             R"({"settings": [{"key": "n", "type": "number", "min": 2, "max": 1}]})",
             R"({"settings": [{"key": "c", "type": "choice"}]})",
             R"({"settings": [{"key": "c", "type": "choice", "choices": ["a", "a"]}]})",
             R"({"settings": [{"key": "t", "default": 2}]})", R"({"settings": [{"key": "t", "type": "slider"}]})",
             R"({"name": "a\u0001"})", R"({"file_select": "yes"})", R"({"file_select": 1})"}) {
        INFO(bad);
        why.clear();
        CHECK_FALSE(ParseManifest(bad, "f", &why));
        CHECK(why.rfind("mod.json: ", 0) == 0);
    }
}

TEST_CASE("mods: a randomizer seed's mod.json is read, its id is the folder's (row 519)") {
    // OOTRR 0.9 writes this mod.json into every seed (lane2-A mods/randomizer-Q97QWUMD, ls-owner0140 lane1-A).
    // Its "<namespace>/" id was refused ("mod.json: "id" must be ... a-z", player log 513 :334-339), so the whole
    // manifest was dropped (version "0" shown) and the Mods tab showed the seed with a problem.
    std::string why;
    const auto seed = ParseManifest(R"({
  "id": "local/randomizer-jqt2yxct",
  "name": "randomizer-JQT2YXCT",
  "version": "0.9.0",
  "details": "OOTRR randomizer seed JQT2YXCT, built with OOTRR 0.9.0."
})", "randomizer-JQT2YXCT", &why);
    REQUIRE(seed);
    CHECK(seed->id == "randomizer-jqt2yxct");
    CHECK(seed->name == "randomizer-JQT2YXCT");
    CHECK(seed->version == "0.9.0");
    CHECK(seed->share == Share::Everyone);
    CHECK(seed->code.empty());
    CHECK_FALSE(seed->file_select);
    // Upper case in the id (the design's reading of the same refusal) is read as lower case.
    const auto upper = ParseManifest(R"({"id": "randomizer-JZ8LS6WM", "version": "0.9.0"})", "randomizer-JZ8LS6WM", &why);
    REQUIRE(upper);
    CHECK(upper->id == "randomizer-jz8ls6wm");
    // A preset seed: OOTRR's id says "full-open", the folder "full_open"; the seed gate matches the id to the
    // folder name (coop_seed_gate.cpp), so the folder's id is kept.
    const auto preset = ParseManifest(R"({"id": "local/randomizer-q9xqvnjr-full-open-e0f7040b", "version": "0.9.0"})",
                                      "randomizer-Q9XQVNJR-full_open-e0f7040b", &why);
    REQUIRE(preset);
    CHECK(preset->id == "randomizer-q9xqvnjr-full_open-e0f7040b");
    CHECK(coop::protocol::is_seed_id(preset->id));
    // Any mod: "<namespace>/<id>" gives <id>, A-Z as a-z; what is left must still be a valid id.
    const auto spaced = ParseManifest(R"({"id": "Someone/Cool.Mod"})", "folder", &why);
    REQUIRE(spaced);
    CHECK(spaced->id == "cool.mod");
    for (const char* bad : {R"({"id": "local/"})", R"({"id": "a/Bad Id"})", R"({"id": "x/-y"})"}) {
        INFO(bad);
        CHECK_FALSE(ParseManifest(bad, "f", &why));
    }

    // In a mods folder: the seed row has no problem and keeps the seed id.
    TempMods t("coop-mods-seed-json-test");
    t.Json("randomizer-JQT2YXCT", R"({"id": "local/randomizer-jqt2yxct", "name": "randomizer-JQT2YXCT", "version": "0.9.0"})");
    const auto mods = Scan(t.root);
    REQUIRE(mods.size() == 1);
    CHECK(mods[0].problem.empty());
    CHECK(mods[0].manifest.id == "randomizer-jqt2yxct");
    CHECK(mods[0].manifest.version == "0.9.0");
}

TEST_CASE("mods: an OOTRR 0.9.1 seed's mod.toml gives Longshot's row id and the version (no mod.json)") {
    // OOTRR 0.9.1 mod_out.rs write_mod_toml: id from mod_id (lower case), plain version, the description escaped.
    const std::string toml =
        "id = \"local/randomizer-jqt2yxct\"\nname = \"randomizer-JQT2YXCT\"\nversion = \"0.9.1\"\n"
        "description = \"OOTRR randomizer seed JQT2YXCT, built with OOTRR 0.9.1. Ensure that this mod is "
        "\\\"last\\\".\"\n";
    const TomlManifest m = ReadTomlManifest(toml);
    CHECK(m.id == "local/randomizer-jqt2yxct");
    CHECK(m.name == "randomizer-JQT2YXCT");
    CHECK(m.version == "0.9.1");
    CHECK(TomlIdOk(m.id));
    // (keys after a [table] are not top level; the first key stands; a literal string; CRLF)
    const TomlManifest t = ReadTomlManifest("id = 'me/a-mod'\r\nid = \"me/b\"\r\n[settings]\nversion = \"9\"\n");
    CHECK(t.id == "me/a-mod");
    CHECK(t.version.empty());
    for (const char* bad : {"", "local/", "/x", "local/Randomizer-AB", "a/b/c", "local/a b"}) {
        INFO(bad);
        CHECK_FALSE(TomlIdOk(bad));
    }

    TempMods t2("coop-mods-seed-toml-test");
    t2.Romfs("randomizer-JQT2YXCT");
    Put(t2.root / "randomizer-JQT2YXCT" / kTomlManifestFile, toml);
    t2.Romfs("plain");
    const auto mods = Scan(t2.root);
    REQUIRE(mods.size() == 2);
    CHECK(mods[1].name == "randomizer-JQT2YXCT");
    CHECK(mods[1].problem.empty());
    CHECK_FALSE(mods[1].has_manifest);
    CHECK(mods[1].toml_id == "local/randomizer-jqt2yxct");
    CHECK(mods[1].manifest.id == "randomizer-jqt2yxct");   // (co-op's id: the folder's, as for a 0.9.0 seed)
    CHECK(mods[1].manifest.version == "0.9.1");
    CHECK(mods[0].toml_id.empty());
}

TEST_CASE("mods: a text's length is counted in characters, not in bytes") {
    // One Chinese character is three bytes in UTF-8, so a limit of 64 characters
    // has to let 64 of them through: counted in bytes it turns away a translation
    // of ordinary length while its English half passes, and with the field the
    // whole manifest.
    std::string cjk;
    for (int i = 0; i < 64; ++i) {
        cjk += "中";  // 中
    }
    REQUIRE(cjk.size() == 192);

    std::string why;
    const auto m = ParseManifest("{\"id\": \"a\", \"name\": \"" + cjk + "\", \"author\": \"" + cjk +
                                     "\", \"settings\": [{\"key\": \"c\", \"type\": \"choice\", "
                                     "\"choices\": [{\"value\": \"v\", \"name\": \"" +
                                     cjk + "\"}]}]}",
                                 "Folder", &why);
    REQUIRE_MESSAGE(m, why);
    CHECK(m->name == cjk);
    CHECK(m->author == cjk);
    CHECK(m->settings[0].choices[0].second == cjk);

    // 65 characters are one too many, however few bytes the same would take.
    why.clear();
    CHECK_FALSE(ParseManifest("{\"name\": \"" + cjk + "中\"}", "Folder", &why));
    CHECK(why.find("\"name\" must be a text of at most 64 characters") != std::string::npos);

    // A description in Chinese has the room its English has.
    std::string long_cjk;
    for (int i = 0; i < 512; ++i) {
        long_cjk += "中";
    }
    why.clear();
    const auto d = ParseManifest("{\"description\": \"" + long_cjk + "\"}", "Folder", &why);
    REQUIRE_MESSAGE(d, why);
    CHECK(d->description == long_cjk);
}

TEST_CASE("mods: ids, names and paths") {
    CHECK(IdFrom("Hyrule HD Textures") == "hyrule-hd-textures");
    CHECK(IdFrom("__x") == "x");
    CHECK(IdFrom("!!!") == "mod");
    CHECK(IdFrom(std::string(80, 'a')).size() == kMaxId);
    CHECK(ValidId(IdFrom("A.b_c-d")));
    CHECK(SafeRelative("bin/mod.dll"));
    CHECK(SafeRelative("bin\\mod.dll"));
    for (const char* bad : {"", "..", "a/../b", "a//b", "/a", "a/", "C:a", "./a"}) {
        INFO(bad);
        CHECK_FALSE(SafeRelative(bad));
    }
    CHECK(NameSame("Pack/One", "pack/one"));
    CHECK(NameLess("alpha", "Beta"));
    CHECK(hos_coop_mods_same("Pack\\One", "pack/one"));
}

TEST_CASE("mods: the kit's make and keep folders are never listed, a player's own '_' folder is") {
    for (const char* ours : {"_coop-puppet.new", "_coop-puppet.old", "_coop-puppet.old-638712345678901234", "_coop-puppet.old-b26.2",
                             "_Coop-Puppet", "contents/0400486024DEC000/_coop-puppet", "_coop_hud.old",
                             "_squadala-sync-coop-puppet", "_squadala-sync-Grass", "_OoT Character Select.prev",
                             "_OoT Character Select.new", "_legacy-glitches.new"}) {
        CHECK_MESSAGE(hos_coop_mods_kit_folder(ours), ours);
    }
    for (const char* theirs : {"coop-puppet", "_", "", "_grass", "_grass.new", "_grass.old", "-coop-puppet.new", "my_coop-puppet.new",
                               "_my coop-puppet.new", "_OoT Character Select", "_OoT Character Select.2",
                               "_OoT Character Select.newer", "_legacy-glitches", "legacy-glitches.new", "_squadala-sync"}) {
        CHECK_MESSAGE(!hos_coop_mods_kit_folder(theirs), theirs);
    }
    // (the names the kit installs under: a new kit mod needs its name in hos_coop_mods_kit_folder)
    int kit_mods = 0;
    const auto known = [&](const std::string& folder) {
        ++kit_mods;
        CHECK_MESSAGE(hos_coop_mods_kit_folder(("_" + folder + ".new").c_str()), folder);
        CHECK_MESSAGE(hos_coop_mods_kit_folder(("_" + folder + ".prev").c_str()), folder);
    };
    const auto kit = kRepo / "tools" / "release" / "kit" / "hookshot";
    for (const auto& d : std::filesystem::directory_iterator(kit / "mods")) {
        if (d.is_directory()) known(d.path().filename().string());
    }
    std::istringstream pin(Slurp(kit / "CHARACTER-SELECT.txt"));
    for (std::string line; std::getline(pin, line);) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.rfind("folder=", 0) == 0) known(line.substr(7));
    }
    CHECK(kit_mods >= 2);

    TempMods t("coop-mods-kit-folders");
    t.Romfs("coop-puppet");
    t.Romfs("_coop-puppet.new");                  // a whole new pack waits for the next start
    t.Romfs("_coop-puppet.old-12");
    t.Romfs("_coop-puppet.old/parts/one");        // (half made or half removed: nothing under it either)
    t.Romfs("_grass");                            // the player's own, switched off by its name
    t.Json("_legacy-glitches.new", R"({"id": "legacy-glitches"})");
    t.Json("legacy-glitches", R"({"id": "legacy-glitches"})");
    const auto mods = Scan(t.root);
    std::vector<std::string> names;
    for (const auto& m : mods) names.push_back(m.name);
    CHECK(names == std::vector<std::string>{"_grass", "coop-puppet", "legacy-glitches"});
    REQUIRE(mods.size() == 3);
    CHECK(mods[0].folder_off);
    CHECK(mods[1].internal);
    CHECK(mods[2].manifest.id == "legacy-glitches");   // (the copy in the making took the id before)
    CHECK(mods[2].problem.empty());
}

TEST_CASE("mods: the folder is scanned as Hookshot's host/mods.c finds mods") {
    TempMods t("coop-mods-scan-test");
    t.Romfs("b-pack");
    t.Romfs("A-pack");
    t.Romfs("group/inner");                       // two levels down
    t.Romfs("-switched-off");                     // Hookshot's own switch
    t.Romfs("coop-puppet-pack");                  // co-op's own: internal
    t.Romfs(".hidden");
    t.Romfs("_coop-puppet.new");                  // the kit's half-made copy: not listed
    t.Romfs("a/b/c/d/too-deep");                  // five levels: not a mod
    t.Json("code-only", R"({"id": "dup", "code": "x.dll"})");
    Put(t.root / "code-only" / "x.dll", "MZ");
    t.Json("other", R"({"id": "dup"})");
    t.Json("broken", "{");
    Put(t.root / "exe-only" / "exefs" / "main.ips", "x");
    const auto mods = Scan(t.root);
    std::vector<std::string> names;
    for (const auto& m : mods) names.push_back(m.name);
    CHECK(names == std::vector<std::string>{"-switched-off", "A-pack", "b-pack", "broken", "code-only",
                                            "coop-puppet-pack", "exe-only", "group/inner", "other"});
    const auto by = [&](const char* n) {
        return *std::find_if(mods.begin(), mods.end(), [&](const Mod& m) { return m.name == n; });
    };
    CHECK(by("-switched-off").folder_off);
    CHECK(by("coop-puppet-pack").internal);
    CHECK(by("exe-only").has_exefs);
    // (.ips and .pchtxt files, as host/mods.c exefs_status finds and hashes them)
    CHECK(by("exe-only").exefs_patches == std::vector<std::pair<std::string, unsigned long>>{
                                             {"main.ips", hos_coop_mods_fnv32(HOS_COOP_MODS_FNV32_START, "x", 1)}});
    CHECK(by("A-pack").exefs_patches.empty());
    CHECK_FALSE(by("broken").problem.empty());
    CHECK(by("broken").manifest.id == "broken");   // its game files still count, under its folder's name
    CHECK(by("code-only").manifest.id == "dup");
    CHECK_FALSE(by("code-only").code.empty());
    CHECK(by("other").manifest.id == "dup-2");      // the later one of two with one id
    CHECK(by("other").problem.find("dup") != std::string::npos);
    CHECK(by("group/inner").manifest.id == "inner");
}

TEST_CASE("mods: a code file must exist inside the mod's folder and want no newer interface") {
    TempMods t("coop-mods-code-test");
    t.Json("missing", R"({"code": "nope.dll"})");
    t.Json("newer", R"({"code": "m.dll", "api": 99})");
    Put(t.root / "newer" / "m.dll", "MZ");
    t.Json("folder", R"({"code": "sub"})");
    fs::create_directories(t.root / "folder" / "sub");
    for (const auto& m : Scan(t.root)) {
        INFO(m.name);
        CHECK(m.code.empty());
        CHECK_FALSE(m.problem.empty());
    }
}

TEST_CASE("mods: a code mod written for interface 1 to 6 loads, one for 7 waits for a newer co-op") {
    TempMods t("coop-mods-api-test");
    for (const char* v : {"1", "2", "3", "4", "5", "6", "7"}) {
        const std::string name = std::string("api") + v;
        t.Json(name, std::string(R"({"code": "m.dll", "api": )") + v + "}");
        Put(t.root / name / "m.dll", "MZ");
    }
    for (const auto& m : Scan(t.root)) {
        INFO(m.name);
        if (m.name == "api7") {
            CHECK(m.code.empty());
            CHECK(m.problem == "its code needs a newer co-op (plugin interface 7, this one has 6)");
        } else {
            CHECK_FALSE(m.code.empty());
            CHECK(m.problem.empty());
        }
    }
    CHECK(kApiVersion == static_cast<int>(COOP_MOD_API_VERSION));
}

TEST_CASE("mods: coop-mods.list gives host/mods.c the tab's order and switches") {
    TempMods t("coop-mods-list-test");
    for (const char* n : {"a", "b", "c", "d"}) t.Romfs(n);
    const auto mods = Scan(t.root);
    State s;
    Normalize(s, mods);
    // A new list changes nothing: the last by name still wins (is indexed last).
    CHECK(s.order == std::vector<std::string>{"d", "c", "b", "a"});
    CHECK(IndexOrder(mods, s) == std::vector<std::string>{"a", "b", "c", "d"});
    CHECK(ExeOrder(ListText(s, mods), {"a", "b", "c", "d"}) == IndexOrder(mods, s));
    CHECK(ExeOrder("", {"b", "a"}) == std::vector<std::string>{"a", "b"});   // no list: Hookshot's own order

    s.order = {"a", "c"};   // a first: it wins; b and d not named yet
    s.off = {"c", "gone"};
    Normalize(s, mods);
    CHECK(s.order == std::vector<std::string>{"a", "c", "d", "b"});
    CHECK(s.off == std::vector<std::string>{"c"});
    const std::string text = ListText(s, mods);
    CHECK(text == "coop-mods 1\non a\noff c\non d\non b\n");
    CHECK(IndexOrder(mods, s) == std::vector<std::string>{"b", "d", "a"});
    CHECK(ExeOrder(text, {"a", "b", "c", "d"}) == IndexOrder(mods, s));
    // A mod dropped in later is not in the list: Hookshot indexes it first (it loses every clash), as Normalize adds it.
    CHECK(ExeOrder(text, {"a", "b", "c", "d", "e"}).front() == "e");

    State back;
    REQUIRE(ReadListText(text, back));
    CHECK(back.order == std::vector<std::string>{"a", "c", "d", "b"});
    CHECK(back.off == std::vector<std::string>{"c"});
    CHECK_FALSE(ReadListText("coop-mods 2\non a\n", back));
    CHECK_FALSE(ReadListText("", back));
}

TEST_CASE("mods: hos_coop_mods_parse skips what it does not know and keeps a name's first row") {
    auto list = std::make_unique<HosCoopModsList>();
    const std::string text = "coop-mods 1\r\non A\r\n\r\nmaybe b\noff a\noff \non\noff c";
    REQUIRE(hos_coop_mods_parse(text.data(), text.size(), list.get()));
    REQUIRE(list->count == 2);
    CHECK(std::string(list->rows[0].name) == "A");
    CHECK(list->rows[0].off == 0);
    CHECK(std::string(list->rows[1].name) == "c");   // the last line needs no '\n'
    CHECK(hos_coop_mods_rank(list.get(), "a") == 2);
    CHECK(hos_coop_mods_rank(list.get(), "C") == -1);
    CHECK(hos_coop_mods_rank(list.get(), "z") == 0);
    const std::string long_name = "coop-mods 1\non " + std::string(HOS_COOP_MODS_NAME, 'x') + "\n";
    REQUIRE(hos_coop_mods_parse(long_name.data(), long_name.size(), list.get()));
    CHECK(list->count == 0);
    std::string many = "coop-mods 1\n";
    for (int i = 0; i < HOS_COOP_MODS_MAX + 10; ++i) many += "on m" + std::to_string(i) + "\n";
    CHECK(many.size() < HOS_COOP_MODS_TEXT_MAX);
    REQUIRE(hos_coop_mods_parse(many.data(), many.size(), list.get()));
    CHECK(list->count == HOS_COOP_MODS_MAX);
}

TEST_CASE("mods: a \"default off\" list leaves out every mod it does not name (Original game, report 266)") {
    auto list = std::make_unique<HosCoopModsList>();
    // Without the line: a mod the list does not name is on (rank 0), as before.
    const std::string plain = "coop-mods 1\noff a\non b\n";
    REQUIRE(hos_coop_mods_parse(plain.data(), plain.size(), list.get()));
    CHECK(list->default_off == 0);
    CHECK(hos_coop_mods_rank(list.get(), "new") == 0);
    // With it (any line after the first, CRLF too): the unnamed one is off; named rows keep their place and switch.
    const std::string text = "coop-mods 1\r\n# Original game\r\noff a\r\ndefault off\r\non b\r\n";
    REQUIRE(hos_coop_mods_parse(text.data(), text.size(), list.get()));
    CHECK(list->default_off == 1);
    CHECK(list->count == 2);
    CHECK(hos_coop_mods_rank(list.get(), "a") == -1);
    CHECK(hos_coop_mods_rank(list.get(), "B") == 1);
    CHECK(hos_coop_mods_rank(list.get(), "new") == -1);
    CHECK(hos_coop_mods_rank(list.get(), "contents/0400486024DEC000/coop-puppet") == -1);
    CHECK(ExeOrder(text, {"a", "b", "new", "z"}) == std::vector<std::string>{"b"});
    // Only the exact line: a near miss is skipped as any unknown line; a reused list starts without it.
    for (const char* near : {"default  off", "default off x", "Default off", "default on"}) {
        const std::string t = std::string("coop-mods 1\n") + near + "\n";
        REQUIRE(hos_coop_mods_parse(t.data(), t.size(), list.get()));
        CHECK(list->default_off == 0);
    }
    REQUIRE(hos_coop_mods_parse(text.data(), text.size(), list.get()));
    REQUIRE(hos_coop_mods_parse(plain.data(), plain.size(), list.get()));
    CHECK(list->default_off == 0);

    // The Mods tab reads, keeps and writes it: a mod put in later joins the order off, and the index leaves it out.
    TempMods t("coop-mods-default-off-test");
    for (const char* n : {"a", "b", "c"}) t.Romfs(n);
    const auto mods = Scan(t.root);
    State s;
    REQUIRE(ReadListText("coop-mods 1\ndefault off\noff a\noff b\n", s));
    CHECK(s.default_off);
    Normalize(s, mods);
    CHECK(s.IsOff("c"));
    const std::string written = ListText(s, mods);
    CHECK(written == "coop-mods 1\ndefault off\noff a\noff b\noff c\n");
    CHECK(IndexOrder(mods, s).empty());
    CHECK(ExeOrder(written, {"a", "b", "c", "d"}).empty());
    State back;
    REQUIRE(ReadListText(written, back));
    CHECK(back.default_off);
    REQUIRE(ReadListText("coop-mods 1\noff a\n", back));
    CHECK_FALSE(back.default_off);
    // Switched on in the tab: that row is on; the line stays for the mods still unnamed.
    s.off = {"a", "b"};
    CHECK(ListText(s, mods) == "coop-mods 1\ndefault off\noff a\noff b\non c\n");
}

namespace {
// No Longshot 4 patch carries a host copy of `header`: on v4 the header is the module's alone.
bool NoPatchCopies(const std::string& header) {
    bool none = true;
    for (const auto& entry : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches-v4")) {
        if (entry.path().extension() != ".patch") continue;
        if (Slurp(entry.path()).find("+++ b/host/" + header + "\n") != std::string::npos) {
            INFO(entry.path().filename().string());
            none = false;
        }
    }
    return none;
}
}  // namespace

TEST_CASE("mods: hos_coop_mods.h is the module's own on Longshot 4, the boot call's merge uses it") {
    // (v3 0011 carried a host copy; on v4 the start merge is the module's, so one file: no patch copy to drift)
    CHECK(NoPatchCopies("hos_coop_mods.h"));
    CHECK(Slurp(kRepo / "hookshot" / "src" / "coop_start_merge_module.cpp").find("#include \"hos_coop_mods.h\"") !=
          std::string::npos);
}

TEST_CASE("mods: the kit's merge runs at a restart or a start without the kit (hos_coop_mods_start_merge, report 288)") {
    const auto run = hos_coop_mods_start_merge;
    // The switch: 1 on, 0 off, not set (or empty): the default.
    const int def = HOS_COOP_MODS_START_MERGE_DEFAULT ? HOS_COOP_MODS_MERGE_DIRECT : HOS_COOP_MODS_MERGE_NO;
    CHECK(run(nullptr, nullptr, nullptr, 0) == def);
    CHECK(run("", nullptr, nullptr, 0) == def);
    CHECK(run("0", nullptr, "1", 0) == HOS_COOP_MODS_MERGE_NO);
    // Row 345: on by default. The kit sets no switch, so Longshot's Restart now after a seed was made in the Mods tab
    // (the marker inherited, the restart variable set) must merge, or the seed's menu archives win without co-op's
    // title rows, Characters tab and pause tabs.
    CHECK(HOS_COOP_MODS_START_MERGE_DEFAULT == 1);
    CHECK(run(nullptr, "1", "1", 0) == HOS_COOP_MODS_MERGE_RESTART);
    CHECK(run(nullptr, "1", nullptr, 0) == HOS_COOP_MODS_MERGE_NO);   // (the kit's own start merged already)
    // A start without the kit's marker (longshot.exe by hand, Nucleus Co-op): merged.
    CHECK(run("1", nullptr, nullptr, 0) == HOS_COOP_MODS_MERGE_DIRECT);
    CHECK(run("1", "", nullptr, 0) == HOS_COOP_MODS_MERGE_DIRECT);
    CHECK(run("1", "0", nullptr, 0) == HOS_COOP_MODS_MERGE_DIRECT);
    // The kit's start, the lanes and the autotest (they merged themselves and set the marker): nothing changes.
    CHECK(run("1", "1", nullptr, 0) == HOS_COOP_MODS_MERGE_NO);
    CHECK(run("1", "1", "", 0) == HOS_COOP_MODS_MERGE_NO);
    CHECK(run("1", "1", "0", 0) == HOS_COOP_MODS_MERGE_NO);
    // The Insert menu's Restart now: the marker is inherited from the kit's start, the merge is not.
    CHECK(run("1", "1", "1", 0) == HOS_COOP_MODS_MERGE_RESTART);
    CHECK(run("1", nullptr, "1", 0) == HOS_COOP_MODS_MERGE_RESTART);
    // The Original game (a "default off" list): the kit merges nothing for it, nor does the game.
    CHECK(run("1", "1", "1", 1) == HOS_COOP_MODS_MERGE_NO);
    CHECK(run("1", nullptr, nullptr, 1) == HOS_COOP_MODS_MERGE_NO);

    // The folders above the game's, where the kit is looked for.
    char out[64];
    REQUIRE(hos_coop_mods_up("/kit/data/game/bin/", 0, out, sizeof out));
    CHECK(std::string(out) == "/kit/data/game/bin");
    REQUIRE(hos_coop_mods_up("/kit/data/game/bin/", 2, out, sizeof out));
    CHECK(std::string(out) == "/kit/data");
    REQUIRE(hos_coop_mods_up("C:\\kit\\hookshot\\game\\bin\\", 3, out, sizeof out));
    CHECK(std::string(out) == "C:\\kit");
    REQUIRE(hos_coop_mods_up("C:\\kit\\hookshot/game", 1, out, sizeof out));
    CHECK(std::string(out) == "C:\\kit\\hookshot");
    REQUIRE(hos_coop_mods_up("C:\\kit", 1, out, sizeof out));        // (the drive)
    CHECK(std::string(out) == "C:");
    CHECK_FALSE(hos_coop_mods_up("C:\\kit", 2, out, sizeof out));    // (nothing above it)
    CHECK_FALSE(hos_coop_mods_up("/kit", 1, out, sizeof out));       // (only the root)
    CHECK_FALSE(hos_coop_mods_up("game", 1, out, sizeof out));
    CHECK_FALSE(hos_coop_mods_up("", 0, out, sizeof out));
    char tiny[8];
    CHECK_FALSE(hos_coop_mods_up("/kit/data", 0, tiny, sizeof tiny));   // (does not fit)

    // The merge's files, by the kit's own layout only.
    char path[96];
#ifdef _WIN32
    REQUIRE(hos_coop_mods_kit_file("C:\\kit", HOS_COOP_MODS_KIT_TOOL, path, sizeof path));
    CHECK(std::string(path) == "C:\\kit\\tools\\puppet_pack\\merge_tables.py");
    REQUIRE(hos_coop_mods_kit_file("C:\\kit", HOS_COOP_MODS_KIT_PYTHON, path, sizeof path));
    CHECK(std::string(path) == "C:\\kit\\hookshot\\tools\\python\\python.exe");
    CHECK_FALSE(hos_coop_mods_kit_file("C:\\kit", HOS_COOP_MODS_KIT_PYTHON_SYSTEM, path, sizeof path));   // (the kit's only)
    // Longshot 4: `kit` is the module home, the Python Squadala home's (design-v4-kit-mods P2)
    REQUIRE(hos_coop_mods_kit_file("C:\\sq\\longshot-4.0.0\\squadala", HOS_COOP_MODS_KIT_PYTHON_HOME, path, sizeof path));
    CHECK(std::string(path) == "C:\\sq\\longshot-4.0.0\\squadala\\..\\..\\python\\python.exe");
#else
    REQUIRE(hos_coop_mods_kit_file("/kit/data", HOS_COOP_MODS_KIT_TOOL, path, sizeof path));
    CHECK(std::string(path) == "/kit/data/tools/puppet_pack/merge_tables.py");
    REQUIRE(hos_coop_mods_kit_file("/kit/data", HOS_COOP_MODS_KIT_PYTHON, path, sizeof path));
    CHECK(std::string(path) == "/kit/data/builder/image/usr/python/bin/python3");
    REQUIRE(hos_coop_mods_kit_file("/kit/data", HOS_COOP_MODS_KIT_PYTHON_SYSTEM, path, sizeof path));
    CHECK(std::string(path) == "/usr/bin/python3");
    REQUIRE(hos_coop_mods_kit_file("/sq/longshot-4.0.0/squadala", HOS_COOP_MODS_KIT_PYTHON_HOME, path, sizeof path));
    CHECK(std::string(path) == "/sq/longshot-4.0.0/squadala/../../python/usr/python/bin/python3");
#endif
    CHECK_FALSE(hos_coop_mods_kit_file("", HOS_COOP_MODS_KIT_TOOL, path, sizeof path));
    CHECK_FALSE(hos_coop_mods_kit_file("/kit/data", 9, path, sizeof path));
    char small[24];
    CHECK_FALSE(hos_coop_mods_kit_file("/kit/data", HOS_COOP_MODS_KIT_TOOL, small, sizeof small));   // (does not fit)

    // Longshot 4 (patches-v4 0026, v3 0011's merge moved into the module): the bridge's one boot call, at every start
    // (the kit's, by hand, v4's own Restart), before game_init's scan reads the profile's mods list.
    const std::string patch = Slurp(kRepo / "hookshot" / "patches-v4" / "0026-coop-v4-start-merge-cache.patch");
    CHECK(patch.find("+    const before_mods_fn before_mods = (before_mods_fn)coop_sym(m, \"hos_coop_before_mods\");") !=
          std::string::npos);
    CHECK(patch.find("+        const wchar_t *bm_wprofile = _wgetenv(L\"LONGSHOT_PROFILE\");") != std::string::npos);
    CHECK(patch.find("+            before_mods(bm_game, bm_profile);") != std::string::npos);
    CHECK(Slurp(kRepo / "hookshot" / "src" / "coop_start_merge_module.cpp")
              .find("extern \"C\" COOP_START_MERGE_EXPORT void hos_coop_before_mods(const char* game_dir, const char* profile_dir) {") !=
          std::string::npos);
}

TEST_CASE("mods: a code mod is used as the game was built for it (hos_coop_mods_built, hos_coop_mods_as_built)") {
    // exefs_patches.txt as nx2/exefs_patches.py write_list writes it: mod, file, hash, kind, note
    const std::string list =
        "# The mods' ExeFS patch files this game was built with (nx2/exefs_patches.py): mod, file, FNV-1a of its bytes, kind, note\n"
        "OoT Character Select\tabc.ips\t0badf00d\tcode\t\n"
        "Other Version\tdef.ips\t01020304\tother\tanother build id\n"
        "contents/0400486024DEC000/coop-puppet\tp.ips\t05060708\tdata\t\n";
    const auto built = [&](const char* name) { return hos_coop_mods_built(list.data(), list.size(), name); };
    CHECK(built("OoT Character Select") == HOS_COOP_MODS_BUILT_CODE);
    CHECK(built("oot character select") == HOS_COOP_MODS_BUILT_CODE);   // (names compare as host/mods.c sorts them)
    CHECK(built("Other Version") == HOS_COOP_MODS_BUILT_NAMED);
    CHECK(built("OoT Character") == HOS_COOP_MODS_BUILT_NONE);           // (a whole name only)
    CHECK(built("Never Built") == HOS_COOP_MODS_BUILT_NONE);
    CHECK(hos_coop_mods_built("", 0, "OoT Character Select") == HOS_COOP_MODS_BUILT_NONE);   // (no list: none built)
    const std::string cut = "x\tabc.ips\t1\tco";   // (a cut line is no code)
    CHECK(hos_coop_mods_built(cut.data(), cut.size(), "x") == HOS_COOP_MODS_BUILT_NAMED);

    // A patch file as built: its name and hash (FNV-1a 32, "a" = e40c292c); another hash is a file changed since.
    CHECK(hos_coop_mods_fnv32(HOS_COOP_MODS_FNV32_START, "a", 1) == 0xe40c292cUL);
    CHECK(hos_coop_mods_built_file(list.data(), list.size(), "OoT Character Select", "abc.ips", 0x0badf00dUL));
    CHECK(hos_coop_mods_built_file(list.data(), list.size(), "oot character select", "ABC.ips", 0x0badf00dUL));
    CHECK_FALSE(hos_coop_mods_built_file(list.data(), list.size(), "OoT Character Select", "abc.ips", 0x0badf00eUL));
    CHECK_FALSE(hos_coop_mods_built_file(list.data(), list.size(), "OoT Character Select", "new.ips", 0x0badf00dUL));
    CHECK_FALSE(hos_coop_mods_built_file(list.data(), list.size(), "OoT Character", "abc.ips", 0x0badf00dUL));
    CHECK(hos_coop_mods_built_changed(HOS_COOP_MODS_BUILT_CODE, 1) == HOS_COOP_MODS_BUILT_CHANGED);
    CHECK(hos_coop_mods_built_changed(HOS_COOP_MODS_BUILT_CODE, 0) == HOS_COOP_MODS_BUILT_CODE);
    CHECK(hos_coop_mods_built_changed(HOS_COOP_MODS_BUILT_NONE, 2) == HOS_COOP_MODS_BUILT_NONE);
    // Its code changed since the build (a new release put in by hand): its old code is in the game, its files stay on.
    CHECK(hos_coop_mods_as_built(1, HOS_COOP_MODS_BUILT_CHANGED, 1, "OoT Character Select") == 1);
    CHECK(hos_coop_mods_as_built(0, HOS_COOP_MODS_BUILT_CHANGED, 1, "OoT Character Select") == 1);

    // Its code in the game: its files stay on, also switched off. Patch files the build did not take: off, also
    // switched on. Named but nothing applied, or no patch file: as switched.
    CHECK(hos_coop_mods_as_built(0, HOS_COOP_MODS_BUILT_CODE, 1, "OoT Character Select") == 1);
    CHECK(hos_coop_mods_as_built(1, HOS_COOP_MODS_BUILT_CODE, 1, "OoT Character Select") == 1);
    CHECK(hos_coop_mods_as_built(1, HOS_COOP_MODS_BUILT_NONE, 1, "OoT Character Select") == 0);
    CHECK(hos_coop_mods_as_built(0, HOS_COOP_MODS_BUILT_NONE, 1, "OoT Character Select") == 0);
    CHECK(hos_coop_mods_as_built(1, HOS_COOP_MODS_BUILT_NONE, 0, "empty exefs") == 1);
    CHECK(hos_coop_mods_as_built(1, HOS_COOP_MODS_BUILT_NAMED, 1, "Other Version") == 1);
    CHECK(hos_coop_mods_as_built(0, HOS_COOP_MODS_BUILT_NAMED, 1, "Other Version") == 0);
    // Co-op's own packs: as switched (the kit keeps them on and builds with them).
    CHECK(hos_coop_mods_own("contents/0400486024DEC000/coop-puppet"));
    CHECK(hos_coop_mods_own("Coop_HUD-2"));
    CHECK_FALSE(hos_coop_mods_own("my coop-puppet copy"));
    CHECK(hos_coop_mods_as_built(1, HOS_COOP_MODS_BUILT_NONE, 1, "contents/0400486024DEC000/coop-puppet") == 1);
}

TEST_CASE("mods: the Loader says a code mod's switch waits for a game build (Start Squadala), not a restart") {
    TempMods t("coop-mods-held-test");
    t.Romfs("cs");
    Put(t.root / "cs" / "exefs" / "abc.ips", "x");
    t.Romfs("new code");
    Put(t.root / "new code" / "exefs" / "def.pchtxt", "y");
    t.Romfs("plain");
    constexpr unsigned long kPid = 99;
    // This start, from longshot.exe: the game was built with cs's code and without "new code" (host/mods.c kept both so),
    // in the index order (the list's first row last).
    {
        char line[400];
        std::string text;
        hos_coop_mods_applied_head(line, sizeof line, kPid);
        text += line;
        hos_coop_mods_applied_row(line, sizeof line, "plain", 1);
        text += line;
        hos_coop_mods_applied_row(line, sizeof line, "new code", -1);
        text += line;
        hos_coop_mods_applied_row(line, sizeof line, "cs", 1);
        text += line;
        Put(t.root / HOS_COOP_MODS_APPLIED_FILE, text);
    }
    Put(t.root / HOS_COOP_MODS_LIST_FILE, "coop-mods 1\noff cs\non new code\non plain\n");
    const std::string built = "# list\ncs\tabc.ips\t" + Fnv32Hex("x") + "\tcode\t\n";   // (cs's abc.ips as it is)
    Loader loader(t.root, {nullptr, kPid, nullptr, [&] { return built; }});
    loader.Start();
    REQUIRE(loader.ExeReadsList());
    const auto rows = loader.Rows();
    const auto row = [&](const char* n) {
        return *std::find_if(rows.begin(), rows.end(), [&](const Row& r) { return r.name == n; });
    };
    CHECK_FALSE(row("cs").on);
    CHECK(row("cs").on_now);
    CHECK(row("cs").note.find("build it out") != std::string::npos);
    CHECK(row("new code").on);
    CHECK_FALSE(row("new code").on_now);
    CHECK(row("new code").note.find("build it in") != std::string::npos);
    CHECK(row("plain").note.empty());
    auto restart = loader.RestartNeeded();
    REQUIRE(restart.why.size() == 2);
    CHECK(restart.why[0].find("Start Squadala to build it in") != std::string::npos);
    CHECK(restart.why[1].find("Start Squadala to build it out") != std::string::npos);

    // Switched back as built: nothing waits. A mod without code still counts from the next start.
    std::string problem;
    REQUIRE(loader.SetOn("cs", true, &problem));
    REQUIRE(loader.SetOn("new code", false, &problem));
    CHECK_FALSE(loader.RestartNeeded().needed);
    REQUIRE(loader.SetOn("plain", false, &problem));
    restart = loader.RestartNeeded();
    REQUIRE(restart.why.size() == 1);
    CHECK(restart.why[0].find("from the next start") == std::string::npos);
    CHECK(restart.why[0].find("off or gone") != std::string::npos);

    // Without the build list (an older module host, a test): as before, nothing said about code.
    Loader plain(t.root, {nullptr, kPid, nullptr, nullptr});
    plain.Start();
    for (const Row& r : plain.Rows()) CHECK(r.note.find("Start Squadala") == std::string::npos);

    // cs updated by hand (a new abc.ips, a new file beside it), the game started from longshot.exe: its old code is in the
    // game, so its files stay on (host/mods.c), and the tab says the new code waits for a build.
    Put(t.root / "cs" / "exefs" / "abc.ips", "x2");
    Loader updated(t.root, {nullptr, kPid, nullptr, [&] { return built; }});
    updated.Start();
    const auto now = updated.Rows();
    const auto cs = std::find_if(now.begin(), now.end(), [](const Row& r) { return r.name == "cs"; });
    REQUIRE(cs != now.end());
    CHECK(cs->on);
    CHECK(cs->on_now);
    CHECK(cs->note.find("code changed since the game was built") != std::string::npos);
    restart = updated.RestartNeeded();
    CHECK(std::count_if(restart.why.begin(), restart.why.end(), [](const std::string& w) {
              return w.find("code changed since the game was built: start the game with Start Squadala") != std::string::npos;
          }) == 1);
}

TEST_CASE("mods: coop-mods.applied is read as host/mods.c writes it") {
    char line[600];
    std::string text;
    hos_coop_mods_applied_head(line, sizeof line, 4242);
    text += line;
    hos_coop_mods_applied_row(line, sizeof line, "group/inner", 12);
    text += line;
    hos_coop_mods_applied_row(line, sizeof line, "off one", -1);
    text += line;
    const Applied a = ParseApplied(text);
    CHECK(a.valid);
    CHECK(a.pid == 4242);
    REQUIRE(a.on.size() == 1);
    CHECK(a.on[0] == std::pair<std::string, int>{"group/inner", 12});
    CHECK(a.off == std::vector<std::string>{"off one"});
    CHECK_FALSE(ParseApplied("coop-mods-applied 2 1\n").valid);
    CHECK_FALSE(ParseApplied("coop-mods-applied 1 x\n").valid);
}

TEST_CASE("mods: settings are saved by mod id and an invalid saved value falls back to the default") {
    TempMods t("coop-mods-settings-test");
    t.Romfs("r");
    t.Json("r", R"({"id": "rando", "settings": [{"key": "hearts", "type": "number", "min": 1, "max": 9, "default": 3}]})");
    auto mods = Scan(t.root);
    State s;
    s.settings["rando"]["hearts"] = "7";
    s.off = {"r"};
    REQUIRE(Save(t.root, s, mods, nullptr));
    std::vector<std::string> problems;
    State back = Load(t.root, &problems);
    CHECK(problems.empty());
    CHECK(back.settings["rando"]["hearts"] == "7");
    CHECK(back.IsOff("R"));
    CHECK(ValueOf(mods[0], mods[0].manifest.settings[0], back) == "7");
    back.settings["rando"]["hearts"] = "99";
    CHECK(ValueOf(mods[0], mods[0].manifest.settings[0], back) == "3");
    Put(t.root / kSettingsFile, "not json");
    problems.clear();
    back = Load(t.root, &problems);
    CHECK(problems.size() == 1);
    CHECK(back.settings.empty());
}

TEST_CASE("mods: a mod's hash follows its files' names and bytes, and stops when asked") {
    TempMods t("coop-mods-hash-test");
    t.Romfs("one", "UI/a.zs", "abc");
    t.Romfs("two", "ui/A.zs", "abc");   // the same file to the game (paths have no case)
    t.Romfs("three", "UI/a.zs", "abd");
    t.Json("code", R"({"code": "m.dll"})");
    Put(t.root / "code" / "m.dll", "MZ1");
    const auto mods = Scan(t.root);
    const auto hash = [&](const char* name) {
        const auto m = std::find_if(mods.begin(), mods.end(), [&](const Mod& x) { return x.name == name; });
        return HashMod(*m).value();
    };
    const Hashes one = hash("one");
    CHECK(one.files == 1);
    CHECK(one.bytes == 3);
    CHECK(one.code == kNoHash);
    CHECK(one.game_files == hash("two").game_files);
    CHECK(one.game_files != hash("three").game_files);
    const Hashes code = hash("code");
    CHECK(code.game_files == kNoHash);
    CHECK(code.code != kNoHash);
    CHECK(Hex(one.game_files).size() == 32);
    const std::function<bool()> stop = [] { return true; };
    CHECK_FALSE(HashMod(mods[0], &stop));
}

TEST_CASE("mods: a mod with only looks, sound, screen or text files is the player's own without a mod.json") {
    TempMods t("coop-mods-looks-only-test");
    constexpr const char* kSizes = "System/Resource/ResourceSizeTable.Product.100.rsizetable.zs";
    t.Romfs("tex", "Tex/a.bntx.zs");
    t.Romfs("voices", "Sound/Resource/Stream/a.bwav");
    t.Romfs("voices", kSizes);
    t.Romfs("all kinds", "TEX/a.zs");
    t.Romfs("all kinds", "model/a.bfres.zs");
    t.Romfs("all kinds", "Phive/Cloth/a.zs");
    t.Romfs("all kinds", "UI/Layout2Archive/a.zs");
    t.Romfs("all kinds", "Mals/USen.zs");
    t.Romfs("mixed", "Tex/a.bntx.zs");
    t.Romfs("mixed", "RSDB/ActorInfo.Product.100.rstbl.byml.zs");
    t.Romfs("collision", "Phive/Shape/a.zs");
    t.Romfs("effect links", "ELink2/a.zs");
    t.Romfs("sound links", "SLink2/a.zs");
    t.Romfs("unknown", "Textures/a.zs");
    t.Romfs("other system file", "System/Resource/a.byml");
    t.Romfs("deep size table", "System/Resource/x/a.rsizetable.zs");
    t.Romfs("patch", "Tex/a.zs");
    fs::create_directories(t.root / "patch" / "exefs");
    t.Romfs("code", "Tex/a.zs");
    t.Json("code", R"({"code": "m.dll"})");
    Put(t.root / "code" / "m.dll", "MZ");
    t.Romfs("lost code", "Tex/a.zs");
    t.Json("lost code", R"({"code": "gone.dll"})");
    t.Romfs("other system's code", "Tex/a.zs");
#ifdef _WIN32
    t.Json("other system's code", R"({"code": {"linux": "m.so"}})");
#else
    t.Json("other system's code", R"({"code": {"windows": "m.dll"}})");
#endif
    // What Longshot 4 takes from a mod's folder beside romfs: a mod.toml's script, cheats, patches, more game files.
    t.Romfs("script", "Tex/a.zs");
    Put(t.root / "script" / kTomlManifestFile,
        "id = \"me/script\"\nversion = \"1.0.0\"\nruntime = \"js\"\nentry = \"main.js\"\n");
    t.Romfs("plain toml", "Tex/a.zs");
    Put(t.root / "plain toml" / kTomlManifestFile, "id = \"me/plain\"\nversion = \"1.0.0\"\n");
    for (const char* dir : {"cheats", "patches", "romfslite", "romfs_ext", "exefs_patches"}) {
        t.Romfs(std::string("with ") + dir, "Tex/a.zs");
        fs::create_directories(t.root / (std::string("with ") + dir) / dir);
    }
    fs::create_directories(t.root / "empty" / "romfs" / "Tex");
    t.Romfs("silent json", "Tex/a.zs");
    t.Json("silent json", R"({"name": "Silent"})");
    t.Romfs("said everyone", "Tex/a.zs");
    t.Json("said everyone", R"({"coop": "everyone"})");
    t.Romfs("said own", "RSDB/a.zs");
    t.Json("said own", R"({"coop": "own"})");
    const auto mods = Scan(t.root);
    const auto by = [&](const std::string& name) -> const Mod& {
        const auto m = std::find_if(mods.begin(), mods.end(), [&](const Mod& x) { return x.name == name; });
        REQUIRE_MESSAGE(m != mods.end(), name);
        return *m;
    };
    for (const char* own : {"tex", "voices", "all kinds", "silent json", "plain toml", "said own"}) {
        CHECK_MESSAGE(Counts(by(own)) == Share::Own, own);
    }
    for (const char* everyone : {"mixed", "collision", "effect links", "sound links", "unknown", "other system file",
                                 "deep size table", "patch", "code", "lost code", "other system's code", "script",
                                 "with cheats", "with patches", "with romfslite", "with romfs_ext", "with exefs_patches",
                                 "empty", "said everyone"}) {
        CHECK_MESSAGE(Counts(by(everyone)) == Share::Everyone, everyone);
    }
    // The log's words: why a mod counts as it does.
    CHECK(CountsLine(by("voices")) == "looks or sound only (2 files)");
    CHECK(CountsLine(by("tex")) == "looks or sound only (1 file)");
    CHECK(CountsLine(by("mixed")) == "counts for everyone: rsdb/actorinfo.product.100.rstbl.byml.zs");
    CHECK(CountsLine(by("patch")) == "counts for everyone: exefs");
    CHECK(CountsLine(by("lost code")) == "counts for everyone: code");
    CHECK(CountsLine(by("script")) == "counts for everyone: mod.toml's script");
    CHECK(CountsLine(by("with cheats")) == "counts for everyone: cheats");
    CHECK(CountsLine(by("empty")) == "counts for everyone: no game files");
    CHECK(CountsLine(by("said own")) == "each player's own (its mod.json says so)");
    CHECK(CountsLine(by("said everyone")) == "counts for everyone (its mod.json says so)");
    // The Mods tab's words.
    CHECK(CountsNote(by("tex")) == "Looks or sound only: it stays on in every game, public games too.");
    CHECK(CountsNote(by("mixed")) == "Changes the game (rsdb): in co-op it must match the host's.");
    CHECK(CountsNote(by("patch")) == "Changes the game (code patches): in co-op it must match the host's.");
    CHECK(CountsNote(by("code")) == "Changes the game (code): in co-op it must match the host's.");
    CHECK(CountsNote(by("with exefs_patches")) == "Changes the game (code patches): in co-op it must match the host's.");
    CHECK(CountsNote(by("script")) == "Changes the game (a script): in co-op it must match the host's.");
    CHECK(CountsNote(by("with cheats")) == "Changes the game (cheats): in co-op it must match the host's.");
    CHECK(CountsNote(by("said everyone")) ==
          "Changes the game (its mod.json says so): in co-op it must match the host's.");
    CHECK(CountsNote(by("said own")) == "Yours alone (its mod.json says so).");
    CHECK(CountsNote(by("empty")).empty());
    // Matched to the host: a looks-only mod only when the host lists it (a host before 0.15.2 lists all it runs).
    CHECK_FALSE(Matched(by("tex"), false));
    CHECK(Matched(by("tex"), true));
    CHECK(Matched(by("mixed"), false));
    CHECK_FALSE(Matched(by("said own"), true));
}

TEST_CASE("mods: the Loader switches, moves and says when a restart is needed") {
    TempMods t("coop-mods-loader-test");
    t.Romfs("a");
    t.Romfs("b");
    t.Json("b", R"({"id": "bee", "name": "Bee", "settings": [
        {"key": "live", "type": "toggle"}, {"key": "boot", "type": "toggle", "restart": true}]})");
    t.Json("c", R"({"id": "cee", "code": "c.dll"})");
    Put(t.root / "c" / "c.dll", "MZ");
    constexpr unsigned long kPid = 777;
    {   // what a hookshot.exe with patch 0011 wrote at this run's start
        char line[400];
        std::string text;
        hos_coop_mods_applied_head(line, sizeof line, kPid);
        text += line;
        for (const char* n : {"a", "b"}) {
            hos_coop_mods_applied_row(line, sizeof line, n, 1);
            text += line;
        }
        Put(t.root / HOS_COOP_MODS_APPLIED_FILE, text);
    }
    std::vector<std::string> log;
    Loader loader(t.root, {[&](const std::string& l) { log.push_back(l); }, kPid, nullptr, nullptr});
    loader.Start();
    CHECK(loader.ExeReadsList());
    REQUIRE_FALSE(log.empty());
    CHECK(log[0].rfind("3 mods in ", 0) == 0);
    CHECK(fs::exists(t.root / HOS_COOP_MODS_LIST_FILE));

    // The plugin host loaded c's code.
    REQUIRE(loader.CodeToLoad().size() == 1);
    loader.NoteCode("c", "");
    CHECK_FALSE(loader.RestartNeeded().needed);

    auto rows = loader.Rows();
    REQUIRE(rows.size() == 3);
    CHECK(rows[0].name == "c");   // the last by name wins first
    CHECK(rows[0].on_now);
    CHECK(rows[1].title == "Bee");

    std::string problem;
    REQUIRE(loader.SetOn("a", false, &problem));
    auto restart = loader.RestartNeeded();
    CHECK(restart.needed);
    REQUIRE(restart.why.size() == 1);
    CHECK(restart.why[0].find("off or gone") != std::string::npos);
    REQUIRE(loader.SetOn("a", true, &problem));
    CHECK_FALSE(loader.RestartNeeded().needed);

    REQUIRE(loader.Move("a", -5, &problem));   // to the top: it now wins over b
    CHECK(loader.Rows()[0].name == "a");
    CHECK(loader.RestartNeeded().why == std::vector<std::string>{"The order of the mods changed: it counts from the next start."});
    REQUIRE(loader.Move("a", 5, &problem));
    CHECK_FALSE(loader.RestartNeeded().needed);

    // Settings: a live one is told at once, a restart one asks for a restart.
    std::vector<std::string> told;
    loader.OnSetting([&](const std::string& id, const std::string& key, const std::string& value) {
        told.push_back(id + "." + key + "=" + value);
    });
    REQUIRE(loader.Set("b", "live", "1", &problem));
    CHECK(told == std::vector<std::string>{"bee.live=1"});
    CHECK(loader.Value("bee", "live") == "1");
    CHECK_FALSE(loader.RestartNeeded().needed);
    REQUIRE(loader.Set("b", "boot", "1", &problem));
    CHECK(loader.RestartNeeded().why == std::vector<std::string>{"Bee: \"boot\" changes at the next start."});
    CHECK_FALSE(loader.Set("b", "live", "2", &problem));
    CHECK_FALSE(problem.empty());
    CHECK_FALSE(loader.Set("b", "nope", "1", &problem));
    CHECK_FALSE(loader.SetOn("nope", true, &problem));

    // Code: switched off, it stays loaded until a restart.
    REQUIRE(loader.SetOn("c", false, &problem));
    CHECK(loader.RestartNeeded().why.size() == 2);
    loader.NoteChanged("b", "A new seed: it is used from the next start.");
    CHECK(loader.RestartNeeded().why.back() == "A new seed: it is used from the next start.");

    // A second Loader (the next start) reads back what the first one saved.
    Loader next(t.root, {nullptr, kPid, nullptr, nullptr});
    next.Start();
    CHECK(next.Value("bee", "boot") == "1");
    CHECK(next.CodeToLoad().empty());
}

TEST_CASE("mods: without patch 0011 the tab cannot switch or move game files, but code and settings work") {
    TempMods t("coop-mods-old-exe-test");
    t.Romfs("a");
    t.Json("c", R"({"code": "c.dll", "settings": [{"key": "x"}]})");
    Put(t.root / "c" / "c.dll", "MZ");
    Loader loader(t.root, {nullptr, 1, nullptr, nullptr});   // no coop-mods.applied: an older hookshot.exe
    loader.Start();
    CHECK_FALSE(loader.ExeReadsList());
    std::string problem;
    CHECK_FALSE(loader.SetOn("a", false, &problem));
    CHECK(problem.find("build the game again") != std::string::npos);
    CHECK_FALSE(loader.Move("a", 1, &problem));
    CHECK(loader.SetOn("c", false, &problem));   // code only: the module itself loads it
    CHECK(loader.Set("c", "x", "1", &problem));
    const auto rows = loader.Rows();
    const auto a = std::find_if(rows.begin(), rows.end(), [](const Row& r) { return r.name == "a"; });
    CHECK_FALSE(a->can_switch);
    CHECK(a->on_now);
    CHECK_FALSE(a->note.empty());
}

TEST_CASE("mods: an applied file from another process is an earlier run's") {
    TempMods t("coop-mods-stale-test");
    t.Romfs("a");
    char line[100];
    hos_coop_mods_applied_head(line, sizeof line, 5);
    Put(t.root / HOS_COOP_MODS_APPLIED_FILE, line);
    Loader loader(t.root, {nullptr, 6, nullptr, nullptr});
    loader.Start();
    CHECK_FALSE(loader.ExeReadsList());
}

TEST_CASE("mods: an applied file from another game that runs now is this run's (local co-op, row 486)") {
    // Local co-op games share one mods folder (junctions), so the host started last overwrites coop-mods.applied.
    TempMods t("coop-mods-sibling-test");
    t.Romfs("a");
    t.Romfs("b");
    constexpr unsigned long kOther = 57812;
    {
        char line[400];
        std::string text;
        hos_coop_mods_applied_head(line, sizeof line, kOther);
        text += line;
        hos_coop_mods_applied_row(line, sizeof line, "a", 1);
        text += line;
        hos_coop_mods_applied_row(line, sizeof line, "b", -1);   // switched off in the Mods tab
        text += line;
        Put(t.root / HOS_COOP_MODS_APPLIED_FILE, text);
    }
    SUBCASE("the other game runs: its list is ours") {
        std::vector<std::string> log;
        std::vector<unsigned long> asked;
        Loader loader(t.root, {[&](const std::string& l) { log.push_back(l); }, 24716,
                               [&](unsigned long pid) { asked.push_back(pid); return pid == kOther; }, nullptr});
        loader.Start();
        CHECK(loader.ExeReadsList());
        CHECK(loader.Indexed() == std::vector<std::string>{"a"});
        CHECK(std::find(asked.begin(), asked.end(), kOther) != asked.end());
        REQUIRE(log.size() >= 2);
        CHECK(log[0] == "2 mods in " + ToUtf8(t.root));   // no "does not read the Mods tab's list" tail
        CHECK(log[1] == "coop-mods.applied is from another game on this PC that runs now (process 57812, the same mods "
                        "folder): its list is this game's too");
        for (const Row& r : loader.Rows()) {
            CAPTURE(r.name);
            CHECK(r.on_now == (r.name == "a"));
            CHECK(r.can_switch);
            CHECK(r.note.find("built before the mod loader") == std::string::npos);
        }
        std::string problem;
        CHECK(loader.SetOn("a", false, &problem));
    }
    SUBCASE("the other game is gone: an earlier run's file, as before") {
        std::vector<std::string> log;
        Loader loader(t.root, {[&](const std::string& l) { log.push_back(l); }, 24716,
                               [](unsigned long) { return false; }, nullptr});
        loader.Start();
        CHECK_FALSE(loader.ExeReadsList());
        REQUIRE_FALSE(log.empty());
        CHECK(log[0].find("does not read the Mods tab's list") != std::string::npos);
        for (const std::string& l : log) CHECK(l.find("another game on this PC") == std::string::npos);
        std::string problem;
        CHECK_FALSE(loader.SetOn("a", false, &problem));
        CHECK(problem.find("build the game again") != std::string::npos);
        const auto rows = loader.Rows();
        const auto b = std::find_if(rows.begin(), rows.end(), [](const Row& r) { return r.name == "b"; });
        REQUIRE(b != rows.end());
        CHECK(b->on_now);   // every folder the game sees counts as on
        CHECK_FALSE(b->can_switch);
    }
}

TEST_CASE("mods: coop-mods.applied is read again while another game's host writes it") {
    TempMods t("coop-mods-applied-retry-test");
    const fs::path file = t.root / HOS_COOP_MODS_APPLIED_FILE;
    // The waits between reads are counted, not timed (a stopwatch here measures the test machine, not the retries).
    std::vector<std::chrono::milliseconds> waits;
    const auto count = [&](std::chrono::milliseconds ms) { waits.push_back(ms); };
    SUBCASE("no file: no wait") {
        CHECK_FALSE(LoadApplied(t.root, count).valid);
        CHECK(waits.empty());
    }
    SUBCASE("empty at first (the instant of CREATE_ALWAYS), whole a moment later") {
        Put(file, "");
        const Applied a = LoadApplied(t.root, [&](std::chrono::milliseconds ms) {
            count(ms);
            char line[100];   // (the other host's write ends during the first wait)
            hos_coop_mods_applied_head(line, sizeof line, 31337);
            Put(file, line);
        });
        CHECK(a.valid);
        CHECK(a.pid == 31337);
        CHECK(waits == std::vector<std::chrono::milliseconds>{std::chrono::milliseconds(50)});
    }
    SUBCASE("never valid: gives up after the retries, not valid") {
        Put(file, "not an applied file\n");
        CHECK_FALSE(LoadApplied(t.root, count).valid);
        CHECK(waits == std::vector<std::chrono::milliseconds>(10, std::chrono::milliseconds(50)));   // (10 retries, 50 ms apart)
    }
}

TEST_CASE("mods: in co-op the host's value of a shared setting is shown locked and heard by the mod") {
    TempMods t("coop-mods-host-values-test");
    t.Json("rando", R"({"id": "rando", "settings": [
        {"key": "seed", "type": "text", "shared": true, "restart": true},
        {"key": "hints", "type": "toggle"}]})");
    t.Json("mine", R"({"id": "mine", "coop": "own", "settings": [{"key": "x", "type": "toggle", "shared": true}]})");
    Loader loader(t.root, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    REQUIRE(loader.Set("rando", "seed", "MINE"));
    CHECK(loader.SharedValues() == std::vector<SharedValue>{{"rando", "seed", "MINE"}});  // not "own" mods, not unshared

    std::vector<std::string> heard;
    loader.OnSetting([&](const std::string& id, const std::string& k, const std::string& v) {
        heard.push_back(id + "." + k + "=" + v);
    });
    loader.SetHostValues(std::vector<SharedValue>{{"rando", "seed", "HOST"}, {"rando", "hints", "1"}, {"gone", "a", "b"}});
    CHECK(heard == std::vector<std::string>{"rando.seed=HOST"});  // hints is not shared: the host's value is not taken
    CHECK(loader.Value("rando", "seed") == "HOST");
    const auto rows = loader.Settings("rando");
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].locked);
    CHECK(rows[0].value == "HOST");
    CHECK_FALSE(rows[1].locked);
    std::string problem;
    CHECK_FALSE(loader.Set("rando", "seed", "AGAIN", &problem));
    CHECK(problem == "In this co-op game the host sets this.");
    CHECK(loader.RestartNeeded().needed);  // a "restart" setting changed by the host
    // The host's value is kept as ours too (saved): a restart before joining again plays the host's seed.
    CHECK(loader.SharedValues() == std::vector<SharedValue>{{"rando", "seed", "HOST"}});

    heard.clear();
    loader.SetHostValues(std::nullopt);  // left the session: nothing changes back
    CHECK(heard.empty());
    CHECK(loader.Value("rando", "seed") == "HOST");
    CHECK_FALSE(loader.Settings("rando")[0].locked);
    CHECK(loader.Set("rando", "seed", "AGAIN"));

    Loader again(t.root, {nullptr, 2, nullptr, nullptr});  // the next start, before joining
    again.Start();
    CHECK(again.Value("rando", "seed") == "AGAIN");
    loader.SetHostValues(std::vector<SharedValue>{{"rando", "seed", "HOST2"}});
    Loader third(t.root, {nullptr, 3, nullptr, nullptr});
    third.Start();
    CHECK(third.Value("rando", "seed") == "HOST2");
}

TEST_CASE("mods: the Enemy forms control mod: off by default, the host's in co-op, no restart (forms-default-off-0140)") {
    std::string problem;
    const auto m = ParseManifest(CoopFormsSwitch::ManifestText(), CoopFormsSwitch::kId, &problem);
    REQUIRE_MESSAGE(m.has_value(), problem);
    CHECK(m->id == CoopFormsSwitch::kId);
    CHECK(m->name == "Enemy forms");
    // forms-off-default-0140 (owner 12-10): off by default and labelled experimental in the Mods tab
    CHECK(m->description.rfind("Experimental.", 0) == 0);
    CHECK(m->share == Share::Everyone);   // (its shared value is sent only for an everyone mod: Loader::SharedValues)
    REQUIRE(m->settings.size() == 3);
    CHECK(m->settings[0].key == CoopFormsSwitch::kKey);
    CHECK(m->settings[0].type == SettingType::Toggle);
    CHECK(m->settings[0].initial == "0");  // off by default: every old profile too (none ever saved a value)
    CHECK(m->settings[0].shared);
    CHECK(m->settings[0].help.rfind("Experimental.", 0) == 0);
    CHECK_FALSE(m->settings[0].restart);   // live: CoopEnemyForms::SetTabSwitch at each change
    // design-form-buttons-0143: the player's own Forms button: a choice, never shared, the left stick by default
    CHECK(m->settings[1].key == CoopFormsSwitch::kButtonKey);
    CHECK(m->settings[1].name == "Forms button");
    CHECK(m->settings[1].type == SettingType::Choice);
    CHECK_FALSE(m->settings[1].shared);
    CHECK_FALSE(m->settings[1].restart);
    CHECK(m->settings[1].initial == "stick_l");
    REQUIRE(m->settings[1].choices.size() == 2);
    CHECK(m->settings[1].choices[0].first == "stick_l");
    CHECK(m->settings[1].choices[1].first == "stick_r");
    CHECK(m->settings[1].choices[1].second == "Right stick (hold)");
    // design-form-kill-gate-on-0143: "Unlock forms", By kills / All open, shared, live, By kills by default (phase 3)
    CHECK(m->settings[2].key == CoopFormsSwitch::kUnlockKey);
    CHECK(m->settings[2].name == "Unlock forms");
    CHECK(m->settings[2].type == SettingType::Choice);
    REQUIRE(m->settings[2].choices.size() == 2);
    CHECK(m->settings[2].choices[0] == std::pair<std::string, std::string>{"kills", "By kills"});
    CHECK(m->settings[2].choices[1] == std::pair<std::string, std::string>{"all", "All open"});
    CHECK(m->settings[2].initial == "kills");
    CHECK(m->settings[2].shared);
    CHECK_FALSE(m->settings[2].restart);
    CHECK(CoopFormsSwitch::AllOpen("all"));
    CHECK_FALSE(CoopFormsSwitch::AllOpen("kills"));
    CHECK_FALSE(CoopFormsSwitch::AllOpen(""));

    TempMods t("coop-mods-forms-switch-test");
    t.Json(CoopFormsSwitch::kId, CoopFormsSwitch::ManifestText());
    Loader loader(t.root, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    loader.KeepOwn(CoopFormsSwitch::kId, CoopFormsSwitch::kKey);  // (as CoopFormsSwitch::Start does)
    loader.KeepOwn(CoopFormsSwitch::kId, CoopFormsSwitch::kUnlockKey);
    CHECK_FALSE(CoopFormsSwitch::On(loader.Value(CoopFormsSwitch::kId, CoopFormsSwitch::kKey)));
    CHECK(loader.SharedValues() == std::vector<SharedValue>{{CoopFormsSwitch::kId, CoopFormsSwitch::kKey, "0"},
                                                            {CoopFormsSwitch::kId, CoopFormsSwitch::kUnlockKey, "kills"}});
    std::vector<std::string> heard;
    loader.OnSetting([&](const std::string& id, const std::string& k, const std::string& v) {
        heard.push_back(id + "." + k + "=" + v);
    });
    // The host turned it on: the guest's game hears it at once, locked on its page; no restart.
    loader.SetHostValues(std::vector<SharedValue>{{CoopFormsSwitch::kId, CoopFormsSwitch::kKey, "1"}});
    CHECK(heard == std::vector<std::string>{std::string(CoopFormsSwitch::kId) + ".on=1"});
    CHECK(CoopFormsSwitch::On(loader.Value(CoopFormsSwitch::kId, CoopFormsSwitch::kKey)));
    CHECK(loader.Settings(CoopFormsSwitch::kId)[0].locked);
    CHECK_FALSE(loader.Set(CoopFormsSwitch::kId, CoopFormsSwitch::kKey, "0", &problem));
    // design-form-buttons-0143: the Forms button is the guest's own: never locked, never sent, set and heard at once
    // (its own value is never sent: SharedValues above holds only "on", with both settings in the manifest)
    CHECK(loader.Value(CoopFormsSwitch::kId, CoopFormsSwitch::kButtonKey) == "stick_l");
    CHECK_FALSE(loader.Settings(CoopFormsSwitch::kId)[1].locked);
    heard.clear();
    CHECK(loader.Set(CoopFormsSwitch::kId, CoopFormsSwitch::kButtonKey, "stick_r", &problem));
    CHECK(heard == std::vector<std::string>{std::string(CoopFormsSwitch::kId) + ".button=stick_r"});
    CHECK(loader.Value(CoopFormsSwitch::kId, CoopFormsSwitch::kButtonKey) == "stick_r");
    CHECK(loader.Set(CoopFormsSwitch::kId, CoopFormsSwitch::kButtonKey, "stick_l", &problem));
    heard.clear();
    CHECK_FALSE(loader.RestartNeeded().needed);
    // Alone again: the player's own value (off) counts at once and is heard; the host's on was never saved as theirs
    // (KeepOwn, called by CoopFormsSwitch::Start), so the next start is off too (forms-default-off-0140 r2).
    heard.clear();
    loader.SetHostValues(std::nullopt);
    CHECK(heard == std::vector<std::string>{std::string(CoopFormsSwitch::kId) + ".on=0"});
    CHECK_FALSE(CoopFormsSwitch::On(loader.Value(CoopFormsSwitch::kId, CoopFormsSwitch::kKey)));
    CHECK_FALSE(loader.Settings(CoopFormsSwitch::kId)[0].locked);
    {
        Loader next(t.root, {nullptr, 2, nullptr, nullptr});
        next.Start();
        CHECK_FALSE(CoopFormsSwitch::On(next.Value(CoopFormsSwitch::kId, CoopFormsSwitch::kKey)));
    }
    // The player's own on stays theirs: a host with it off turns it off only while in that game.
    heard.clear();
    CHECK(loader.Set(CoopFormsSwitch::kId, CoopFormsSwitch::kKey, "1"));
    CHECK(heard == std::vector<std::string>{std::string(CoopFormsSwitch::kId) + ".on=1"});
    loader.SetHostValues(std::vector<SharedValue>{{CoopFormsSwitch::kId, CoopFormsSwitch::kKey, "0"}});
    CHECK_FALSE(CoopFormsSwitch::On(loader.Value(CoopFormsSwitch::kId, CoopFormsSwitch::kKey)));
    loader.SetHostValues(std::nullopt);
    CHECK(CoopFormsSwitch::On(loader.Value(CoopFormsSwitch::kId, CoopFormsSwitch::kKey)));
    CHECK_FALSE(loader.RestartNeeded().needed);
}

TEST_CASE("mods: Enemy forms' Unlock forms: heard live, the host's locks it, KeepOwn gives the own back (kill-gate p1)") {
    std::string problem;
    TempMods t("coop-mods-forms-unlock-test");
    t.Json(CoopFormsSwitch::kId, CoopFormsSwitch::ManifestText());
    Loader loader(t.root, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    loader.KeepOwn(CoopFormsSwitch::kId, CoopFormsSwitch::kKey);
    loader.KeepOwn(CoopFormsSwitch::kId, CoopFormsSwitch::kUnlockKey);
    CHECK(loader.Value(CoopFormsSwitch::kId, CoopFormsSwitch::kUnlockKey) == "kills");
    CHECK(loader.Set(CoopFormsSwitch::kId, CoopFormsSwitch::kUnlockKey, "all", &problem));
    std::vector<std::string> heard;
    loader.OnSetting([&](const std::string& id, const std::string& k, const std::string& v) {
        heard.push_back(id + "." + k + "=" + v);
    });
    CHECK(loader.Set(CoopFormsSwitch::kId, CoopFormsSwitch::kUnlockKey, "kills", &problem));
    CHECK(heard == std::vector<std::string>{std::string(CoopFormsSwitch::kId) + ".unlock=kills"});
    CHECK_FALSE(loader.RestartNeeded().needed);
    heard.clear();
    loader.SetHostValues(std::vector<SharedValue>{{CoopFormsSwitch::kId, CoopFormsSwitch::kUnlockKey, "all"}});
    CHECK(heard == std::vector<std::string>{std::string(CoopFormsSwitch::kId) + ".unlock=all"});
    CHECK(loader.Settings(CoopFormsSwitch::kId)[2].locked);
    CHECK_FALSE(loader.Set(CoopFormsSwitch::kId, CoopFormsSwitch::kUnlockKey, "kills", &problem));
    heard.clear();
    loader.SetHostValues(std::nullopt);
    CHECK(heard == std::vector<std::string>{std::string(CoopFormsSwitch::kId) + ".unlock=kills"});
    {
        Loader next(t.root, {nullptr, 2, nullptr, nullptr});
        next.Start();
        CHECK(next.Value(CoopFormsSwitch::kId, CoopFormsSwitch::kUnlockKey) == "kills");   // (the own value, saved)
    }
}

TEST_CASE("mods: Unlock forms defaults to By kills, a player who had Enemy forms on keeps All open, once (kill-gate p3)") {
    using CoopFormsSwitch::KeepAllOpen;
    // the pure rule: only the player's own saved values, only with no "unlock" saved and "on" saved as "1"
    CHECK(KeepAllOpen(std::nullopt, std::string("1")));
    CHECK_FALSE(KeepAllOpen(std::nullopt, std::string("0")));
    CHECK_FALSE(KeepAllOpen(std::nullopt, std::nullopt));
    CHECK_FALSE(KeepAllOpen(std::string("kills"), std::string("1")));
    CHECK_FALSE(KeepAllOpen(std::string("all"), std::string("1")));
    const auto start = [](TempMods& t, unsigned long n) {
        auto loader = std::make_unique<Loader>(t.root, Loader::Hooks{nullptr, n, nullptr, nullptr});
        loader->Start();
        auto lines = std::make_shared<std::vector<std::string>>();
        CoopFormsSwitch::Start(*loader, [lines](const std::string& l) { lines->push_back(l); });
        return std::make_pair(std::move(loader), lines);
    };
    const auto unlock = [](const Loader& l) { return l.Value(CoopFormsSwitch::kId, CoopFormsSwitch::kUnlockKey); };
    {   // a fresh player: By kills
        TempMods t("coop-mods-forms-p3-fresh");
        auto [loader, lines] = start(t, 1);
        CHECK(unlock(*loader) == "kills");
        CHECK_FALSE(loader->Saved(CoopFormsSwitch::kId, CoopFormsSwitch::kUnlockKey).has_value());   // (nothing written)
        CHECK_FALSE(CoopEnemyForms::AllOpenTab());
    }
    {   // a 0.14.x player with the forms on: All open, written once; a later By kills of theirs stays
        TempMods t("coop-mods-forms-p3-had-on");
        {
            auto [loader, lines] = start(t, 1);
            CHECK(loader->Set(CoopFormsSwitch::kId, CoopFormsSwitch::kKey, "1"));
        }
        // (the next start after the update: "unlock" never saved, "on" saved 1)
        {
            auto [loader, lines] = start(t, 2);
            CHECK(unlock(*loader) == "all");
            CHECK(loader->Saved(CoopFormsSwitch::kId, CoopFormsSwitch::kUnlockKey) == std::optional<std::string>("all"));
            CHECK(CoopEnemyForms::AllOpenTab());
            CHECK(std::any_of(lines->begin(), lines->end(),
                              [](const std::string& l) { return l.find("stays All open") != std::string::npos; }));
            CHECK(loader->Set(CoopFormsSwitch::kId, CoopFormsSwitch::kUnlockKey, "kills"));
        }
        {
            auto [loader, lines] = start(t, 3);
            CHECK(unlock(*loader) == "kills");   // (saved: the move ran once only)
            CHECK(std::none_of(lines->begin(), lines->end(),
                               [](const std::string& l) { return l.find("stays All open") != std::string::npos; }));
            CHECK_FALSE(CoopEnemyForms::AllOpenTab());
        }
    }
    {   // a player whose forms are off (or were never on): By kills, nothing written
        TempMods t("coop-mods-forms-p3-off");
        {
            auto [loader, lines] = start(t, 1);
            CHECK(loader->Set(CoopFormsSwitch::kId, CoopFormsSwitch::kKey, "1"));
            CHECK(loader->Set(CoopFormsSwitch::kId, CoopFormsSwitch::kKey, "0"));
        }
        auto [loader, lines] = start(t, 2);
        CHECK(unlock(*loader) == "kills");
        CHECK_FALSE(loader->Saved(CoopFormsSwitch::kId, CoopFormsSwitch::kUnlockKey).has_value());
    }
    {   // a guest whose host has the forms on: the host's values never trigger the move (Saved is the player's own)
        TempMods t("coop-mods-forms-p3-guest");
        auto [loader, lines] = start(t, 1);
        loader->SetHostValues(std::vector<SharedValue>{{CoopFormsSwitch::kId, CoopFormsSwitch::kKey, "1"}});
        CHECK_FALSE(loader->Saved(CoopFormsSwitch::kId, CoopFormsSwitch::kKey).has_value());
        CHECK_FALSE(KeepAllOpen(loader->Saved(CoopFormsSwitch::kId, CoopFormsSwitch::kUnlockKey),
                                loader->Saved(CoopFormsSwitch::kId, CoopFormsSwitch::kKey)));
        loader->SetHostValues(std::nullopt);
    }
    CoopEnemyForms::SetAllOpen(false);
}

TEST_CASE("mods: a pinned mod's row is always on (the randomizer's control mod, row 470)") {
    TempMods t("coop-mods-pin-test");
    t.Json("ctl", R"({"id": "ctl", "settings": [{"key": "on", "type": "toggle", "shared": true}]})");
    {
        Loader loader(t.root, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        REQUIRE(loader.SetOn("ctl", false));  // the player switched its row off in an older kit
        CHECK(loader.SharedValues().empty());  // (what made the host send no randomizer values)
    }
    Loader loader(t.root, {nullptr, 2, nullptr, nullptr});
    loader.Start();
    CHECK(loader.Current().IsOff("ctl"));
    CHECK(loader.PinOn("ctl"));         // its row was off: switched on
    CHECK_FALSE(loader.PinOn("ctl"));   // (said once: on now)
    CHECK_FALSE(loader.Current().IsOff("ctl"));
    const auto rows = loader.Rows();
    REQUIRE(rows.size() == 1);
    CHECK(rows[0].on);
    CHECK_FALSE(rows[0].can_switch);
    CHECK(rows[0].note == "Always on: use its own On setting.");
    CHECK(loader.SharedValues() == std::vector<SharedValue>{{"ctl", "on", "0"}});
    std::string problem;
    CHECK_FALSE(loader.SetOn("ctl", false, &problem));
    CHECK(problem == "Always on: use its own On setting.");
    CHECK(loader.SetOn("ctl", true));
    CHECK_FALSE(loader.Current().IsOff("ctl"));
    REQUIRE(loader.Settings("ctl").size() == 1);  // its own On setting still set as before
    CHECK(loader.Set("ctl", "on", "1"));

    Loader again(t.root, {nullptr, 3, nullptr, nullptr});  // saved: the next start reads it on
    again.Start();
    CHECK_FALSE(again.Current().IsOff("ctl"));
    CHECK_FALSE(again.PinOn("ctl"));  // nothing to save, nothing to say
}

TEST_CASE("mods: Forms button help names the game's controls, an older game keeps the fixed help (form-buttons p4)") {
    using CoopFormsSwitch::Binds;
    using CoopFormsSwitch::ButtonHelp;
    // an older exe (no hos_coop_binding): no controls, no live help: the manifest's fixed help stays
    CHECK(!CoopFormsSwitch::ReadBinds(nullptr));
    CHECK(ButtonHelp(std::nullopt, 'V').empty());
    // in this test program the game's export is absent (CoopHostSym finds nothing): the fixed help
    CHECK(CoopFormsSwitch::ButtonHelpNow().empty());

    // Longshot's defaults, Sprint off: left stick Ctrl, right stick C, the pad's own presses (not named)
    Binds d;
    d.ls_pad[0] = 7, d.rs_pad[0] = 8, d.ls_key[0] = 0x11, d.rs_key[0] = 'C', d.b_key[0] = 0x10;
    std::string h = ButtonHelp(d, 'V');
    CHECK(h == "Hold it half a second to pick a form. Keys: left stick Ctrl, right stick C.");

    // Sprint on with the pad's left stick press: says so, and the stick's own control having no pad input is not named
    Binds s = d;
    s.sprint_on = true, s.sprint_pad[0] = 7, s.ls_pad[0] = -1;
    h = ButtonHelp(s, 'V');
    CHECK(h.find("Longshot's Sprint has the pad's left stick press: pick Right stick.") != std::string::npos);
    CHECK(h.find("Pad: left stick") == std::string::npos);
    // Sprint's row off but its input still on L3: no Sprint line (the stick is the game's again)
    s.sprint_on = false;
    CHECK(ButtonHelp(s, 'V').find("Sprint") == std::string::npos);

    // a player who moved the sticks' presses: the pad inputs are named
    Binds m = d;
    m.ls_pad[0] = 15, m.rs_pad[0] = 8, m.rs_pad[1] = 10, m.ls_key[1] = 'Q';
    h = ButtonHelp(m, 'V');
    CHECK(h.find("Keys: left stick Ctrl or Q, right stick C.") != std::string::npos);
    CHECK(h.find("Pad: left stick left trigger.") != std::string::npos);
    CHECK(h.find("Pad: right stick right stick press or right bumper.") != std::string::npos);

    // Sprint's layout moved B to V, the push-to-talk key: a warning; not with another talk key, not with voice off
    Binds v = d;
    v.sprint_auto = 2, v.b_key[0] = 'V';
    CHECK(ButtonHelp(v, 'V').find("Warning: Sprint moved B to V, the push-to-talk key") != std::string::npos);
    CHECK(ButtonHelp(v, 'T').find("Warning") == std::string::npos);
    CHECK(ButtonHelp(v, 0).find("Warning") == std::string::npos);
    v.sprint_auto = 0;   // (B on V by the player's own choice: not Sprint's move)
    CHECK(ButtonHelp(v, 'V').find("Warning") == std::string::npos);

    // a fake game: ReadBinds asks each control through the export
    static int calls = 0;
    const auto fake = [](int set, int button, int slot) -> int {
        ++calls;
        if (set == HOS_COOP_BIND_SPRINT_ON) return 1;
        if (set == HOS_COOP_BIND_SPRINT_AUTO) return 0;
        if (set == HOS_COOP_BIND_PAD) return button == HOS_COOP_BIND_SPRINT && slot == 0 ? 7 : button == HOS_COOP_BIND_SW_RS && slot == 0 ? 8 : -1;
        return button == HOS_COOP_BIND_SW_LS && slot == 0 ? 0x11 : button == HOS_COOP_BIND_SW_RS && slot == 0 ? 'C' : 0;
    };
    const auto read = CoopFormsSwitch::ReadBinds(+fake);
    REQUIRE(read);
    CHECK(calls == 14);
    CHECK(read->sprint_on);
    CHECK(read->ls_pad[0] == -1);
    CHECK(ButtonHelp(read, 'V') == "Hold it half a second to pick a form. Longshot's Sprint has the pad's left stick press: pick "
                                   "Right stick. Keys: left stick Ctrl, right stick C.");
    // names
    CHECK(CoopFormsSwitch::KeyText(0xA2) == "Left Ctrl");
    CHECK(CoopFormsSwitch::KeyText(0x70) == "F1");
    CHECK(CoopFormsSwitch::KeyText(0xFF) == "key 0xFF");
    CHECK(CoopFormsSwitch::PadText(8) == "right stick press");
    CHECK(CoopFormsSwitch::PadText(99).empty());
}
