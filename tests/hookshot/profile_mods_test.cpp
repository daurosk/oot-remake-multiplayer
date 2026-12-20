// SPDX-License-Identifier: GPL-3.0-or-later
// profile.json's "mods" on Longshot v4 (hookshot/src/coop_profile_mods.h, design-longshot4-p4 2.9 P-A): the strict
// reader by loader/list.rs's rules, our order (first row wins), the code-file names of mods-stamp, the boot rewrite that
// keeps every other byte.
#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#include "coop_profile_mods.h"
#include "../test_temp.h"

using namespace CoopProfileMods;

TEST_CASE("profile mods: array order reversed into ours, missing on = on, a name from the folder, an id twice = first") {
    const auto l = Parse(
        "\xEF\xBB\xBF{ \"v\": 1, \"name\": \"Default\", \"start\": {\"slot\": 2},\n"
        "  \"mods\": [ { \"id\": \"local/grass\", \"path\": \"mods/grass\", \"on\": true, \"granted\": [] },\n"
        "            { \"id\": \"someone/seed\", \"version\": \"1.2.0\", \"on\": false },\n"
        "            { \"id\": \"local/grass\", \"on\": false },\n"
        "            { \"id\": \"local/chars\", \"path\": \"mods/Character Select\" } ] }");
    REQUIRE(l.ok);
    CHECK_FALSE(l.recorded);
    REQUIRE(l.entries.size() == 3);
    CHECK(l.entries[0].on);   // (the first local/grass counts)
    CHECK(l.entries[2].on);   // (no "on": on)
    HosCoopModsList list;
    Fill(l, &list);
    REQUIRE(list.count == 3);
    CHECK(std::string(list.rows[0].name) == "Character Select");   // the last entry wins: our first row
    CHECK(list.rows[0].off == 0);
    CHECK(std::string(list.rows[1].name) == "someone/seed");       // a store mod: its id
    CHECK(list.rows[1].off == 1);
    CHECK(std::string(list.rows[2].name) == "grass");
}

TEST_CASE("profile mods: not a list = not ok and nothing used, no mods key = an empty list, mods_recorded seen") {
    for (const char* bad : {"", "[]", "{\"mods\": 3}", "{\"mods\": [1]}", "{\"mods\": [{\"on\": true}]}",
                            "{\"mods\": [{\"id\": 5}]}", "{\"mods\": [{\"id\": \"a\", \"on\": 1}]}",
                            "{\"mods\": [{\"id\": \"a\", \"id\": \"b\"}]}", "{\"mods\": [], \"mods\": []}", "{\"mods\": ["}) {
        const auto l = Parse(bad);
        CHECK_MESSAGE(!l.ok, bad);
        CHECK(!l.why.empty());
        HosCoopModsList list;
        list.count = 7;
        Fill(l, &list);
        CHECK(list.count == 0);
    }
    const auto none = Parse("{\"v\": 1}");
    CHECK(none.ok);
    CHECK(none.entries.empty());
    CHECK(Parse("{\"mods_recorded\": 1, \"mods\": []}").recorded);
}

TEST_CASE("profile mods: code files are mods-stamp's (sites.toml, exefs .ips/.pchtxt/subsdkN)") {
    CHECK(IsCodeFile("sites.toml"));
    CHECK(IsCodeFile("exefs/a.ips"));
    CHECK(IsCodeFile("exefs/Cheat.PCHTXT"));
    CHECK(IsCodeFile("exefs/subsdk9"));
    CHECK_FALSE(IsCodeFile("exefs/.ips"));
    CHECK_FALSE(IsCodeFile("exefs/subsdkx"));
    CHECK_FALSE(IsCodeFile("exefs/main.npdm"));
    CHECK_FALSE(IsCodeFile("romfs/sites.toml"));
    const auto dir = ModTestDir("profile_mods_code");
    std::filesystem::create_directories(dir / "plain" / "romfs");
    std::ofstream(dir / "plain" / "romfs" / "a.bfres") << "x";
    std::filesystem::create_directories(dir / "code" / "exefs");
    std::ofstream(dir / "code" / "exefs" / "fix.ips") << "x";
    std::filesystem::create_directories(dir / "sites");
    std::ofstream(dir / "sites" / "sites.toml") << "x";
    CHECK_FALSE(HasCode(dir / "plain"));
    CHECK(HasCode(dir / "code"));
    CHECK(HasCode(dir / "sites"));
}

TEST_CASE("profile mods: the boot rewrite switches one entry and keeps every other byte") {
    const std::string text =
        "{\n  \"name\": \"Default\",\n  \"mods\": [\n    {\"id\": \"local/a\", \"path\": \"mods/a\", \"on\": true},\n"
        "    {\"id\": \"local/b\", \"path\": \"mods/b\"}\n  ],\n  \"x\": {\"on\": true}\n}\n";
    const auto a = SetOnText(text, "local/a", false);
    REQUIRE(a.has_value());
    CHECK(*a == "{\n  \"name\": \"Default\",\n  \"mods\": [\n    {\"id\": \"local/a\", \"path\": \"mods/a\", \"on\": false},\n"
                "    {\"id\": \"local/b\", \"path\": \"mods/b\"}\n  ],\n  \"x\": {\"on\": true}\n}\n");
    const auto b = SetOnText(text, "local/b", false);
    REQUIRE(b.has_value());
    const auto lb = Parse(*b);
    REQUIRE(lb.ok);
    CHECK_FALSE(lb.entries[1].on);
    CHECK(lb.entries[0].on);
    CHECK(b->size() == text.size() + std::string(", \"on\": false").size());
    CHECK_FALSE(SetOnText(text, "local/none", false).has_value());
    CHECK_FALSE(SetOnText("{\"mods\": 3}", "local/a", false).has_value());
}

TEST_CASE("profile mods: an entry added at the end of mods, or a mods array added") {
    Entry e{"local/new", "mods/new", false};
    const auto a = AddEntryText("{\"mods\": [{\"id\": \"local/a\"}]}", e);
    REQUIRE(a.has_value());
    CHECK(*a == "{\"mods\": [{\"id\": \"local/a\"}, { \"id\": \"local/new\", \"path\": \"mods/new\", \"on\": false }]}");
    const auto b = AddEntryText("{\"mods\": []}", e);
    REQUIRE(b.has_value());
    CHECK(Parse(*b).entries.size() == 1);
    const auto c = AddEntryText("{\"name\": \"P\"}\n", e);
    REQUIRE(c.has_value());
    const auto lc = Parse(*c);
    REQUIRE(lc.ok);
    REQUIRE(lc.entries.size() == 1);
    CHECK(lc.entries[0].path == "mods/new");
    CHECK_FALSE(lc.entries[0].on);
    const auto d = AddEntryText("{}", e);
    REQUIRE(d.has_value());
    CHECK(Parse(*d).entries.size() == 1);
}

namespace {
// LONGSHOT_PROFILE for one test (put back after)
struct ProfileEnv {
    std::string before;
    bool had = false;
    explicit ProfileEnv(const char* value) {
        if (const char* b = std::getenv(CoopProfileMods::kProfileEnv)) {
            had = true;
            before = b;
        }
        Set(value);
    }
    ~ProfileEnv() { Set(had ? before.c_str() : nullptr); }
    static void Set(const char* value) {
#ifdef _WIN32
        _putenv_s(CoopProfileMods::kProfileEnv, value != nullptr ? value : "");
#else
        if (value != nullptr) setenv(CoopProfileMods::kProfileEnv, value, 1); else unsetenv(CoopProfileMods::kProfileEnv);
#endif
    }
};
void SetEnvVar(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value != nullptr ? value : "");
#else
    if (value != nullptr) setenv(name, value, 1); else unsetenv(name);
#endif
}
}  // namespace

TEST_CASE("profile mods: the puppet pack's folder and row name, v4 by LONGSHOT_PROFILE, else v3 (design-v4-kit-mods P2)") {
    const std::filesystem::path game = std::filesystem::path("g") / "builds" / "default";
    {
        ProfileEnv v3(nullptr);
        CHECK(CoopProfileMods::PackName() == "contents/0400486024DEC000/coop-puppet");
        CHECK(CoopProfileMods::PackDir(game) == game / "mods" / "contents" / "0400486024DEC000" / "coop-puppet");
    }
    {
        ProfileEnv v4("prof");
        CHECK(CoopProfileMods::PackName() == "coop-puppet");   // (the row name: NameOf of "path": "mods/coop-puppet")
        CHECK(CoopProfileMods::PackDir(game) == std::filesystem::path("prof") / "mods" / "coop-puppet");
    }
}

TEST_CASE("profile mods: no pack where the game reads it is said as that, with the kit's why (fix-v4-pack-missing-0141)") {
    const std::filesystem::path root = ModTestDir("pack-missing");
    std::filesystem::remove_all(root);
    const std::filesystem::path profile = root / "prof";
    std::filesystem::create_directories(profile / "mods");
    const std::string prof = profile.string();
    ProfileEnv v4(prof.c_str());
    const std::filesystem::path game = root / "game";
    // (no folder, no why from the kit)
    SetEnvVar(CoopProfileMods::kPackWhyEnv, nullptr);
    std::string line = CoopProfileMods::PackMissingLine(game);
    CHECK_FALSE(CoopProfileMods::PackPresent(game));
    CHECK(line.find("no puppet pack at <profile>/mods/coop-puppet (Longshot 4): no such folder") != std::string::npos);
    CHECK(line.find("said nothing of it") != std::string::npos);
    CHECK(line.find(prof) == std::string::npos);   // (no user's folder names)
    // (the folder without its manifest, a whole pack waiting, the kit's why)
    std::filesystem::create_directories(profile / "mods" / "coop-puppet");
    std::filesystem::create_directories(profile / "mods" / "_coop-puppet.new");
    std::ofstream(profile / "mods" / "_coop-puppet.new" / "coop_puppet.json") << "{}";
    SetEnvVar(CoopProfileMods::kPackWhyEnv, "no Python for the pack tool\nline two");
    line = CoopProfileMods::PackMissingLine(game);
    CHECK(line.find("without its coop_puppet.json") != std::string::npos);
    CHECK(line.find("_coop-puppet.new") != std::string::npos);
    CHECK(line.find("the kit's start said: no Python for the pack tool line two") != std::string::npos);
    CHECK(line.find('\n') == std::string::npos);
    // (the pack in place: nothing said)
    std::ofstream(profile / "mods" / "coop-puppet" / "coop_puppet.json") << "{}";
    CHECK(CoopProfileMods::PackPresent(game));
    CHECK(CoopProfileMods::PackMissingLine(game).empty());
    // design-no-pack-visible-players-0143 phase 2: the waiting pack on its own (the "pack is ready" line's look).
    CHECK(CoopProfileMods::PackWaiting(game));
    std::filesystem::remove(profile / "mods" / "_coop-puppet.new" / "coop_puppet.json");
    CHECK_FALSE(CoopProfileMods::PackWaiting(game));
    SetEnvVar(CoopProfileMods::kPackWhyEnv, nullptr);
    std::filesystem::remove_all(root);
}

TEST_CASE("profile mods: the module's pack readers look where the game reads the pack (fix-form-menu-access)") {
    // lichii/hook/coop_pack_dir.h ModsDir: InstalledForms, InstalledCopies, PackStandIns, PackManifests, rooms, maps and
    // the HUD scan its subfolders. On Longshot 4 that is <profile>/mods (the pack the game loads); the old
    // <game>/mods/contents/<title id> has no pack there, so the forms menu never opened.
    const std::filesystem::path game = std::filesystem::path("g") / "builds" / "default";
    {
        ProfileEnv v3(nullptr);
        CHECK(CoopProfileMods::ModsDir(game) == game / "mods" / "contents" / "0400486024DEC000");
        CHECK(CoopProfileMods::PackDir(game).parent_path() == CoopProfileMods::ModsDir(game));
    }
    {
        ProfileEnv v4("prof");
        CHECK(CoopProfileMods::ModsDir(game) == std::filesystem::path("prof") / "mods");
        CHECK(CoopProfileMods::PackDir(game).parent_path() == CoopProfileMods::ModsDir(game));
        CHECK(CoopProfileMods::ModsDir(game) != game / "mods" / "contents" / "0400486024DEC000");
    }
}

struct HosModsEnv {
    std::string before;
    bool had = false;
    explicit HosModsEnv(const char* value) {
        if (const char* b = std::getenv("HOS_MODS")) {
            had = true;
            before = b;
        }
        Set(value);
    }
    ~HosModsEnv() { Set(had ? before.c_str() : nullptr); }
    static void Set(const char* value) {
#ifdef _WIN32
        _putenv_s("HOS_MODS", value != nullptr ? value : "");
#else
        if (value != nullptr) setenv("HOS_MODS", value, 1); else unsetenv("HOS_MODS");
#endif
    }
};

TEST_CASE("profile mods: the loader's mods folder, where the one-time list is (fix-form-menu-access-2)") {
    // coop_hookshot reads LICHII_COOP_ONE_TIME_KEYS from LoaderModsDir/coop-one-time-keys.txt; merge_tables.py writes it
    // to --profile's mods on Longshot 4 (a.mods = <profile>/mods). It read <game>/mods there: one-time pickups off on v4.
    const std::filesystem::path game = std::filesystem::path("g") / "builds" / "default";
    {
        ProfileEnv v3(nullptr);
        HosModsEnv none(nullptr);
        CHECK(CoopProfileMods::LoaderModsDir(game) == game / "mods");
    }
    {
        ProfileEnv v4("prof");
        HosModsEnv none(nullptr);
        CHECK(CoopProfileMods::LoaderModsDir(game) == std::filesystem::path("prof") / "mods");
        CHECK(CoopProfileMods::LoaderModsDir(game) / "coop-one-time-keys.txt" ==
              std::filesystem::path("prof") / "mods" / "coop-one-time-keys.txt");
        CHECK(CoopProfileMods::LoaderModsDir(game) != game / "mods");
        CHECK(CoopProfileMods::LoaderModsDir(game) == CoopProfileMods::PackDir(game).parent_path());
    }
    {
        ProfileEnv v4("prof");
        HosModsEnv set("elsewhere");
        CHECK(CoopProfileMods::LoaderModsDir(game) == std::filesystem::path("elsewhere"));
    }
}

TEST_CASE("profile mods: Longshot 4's game file is profile.json \"game\" (design-v4-kit-mods-p2b)") {
    const auto dir = ModTestDir("profile_mods_game");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir);
    const auto put = [&](const std::string& text) {
        std::ofstream(dir / kFile, std::ios::binary) << text;
    };
    CHECK(GameFile(dir).empty());   // no profile.json
    CHECK(GameFile({}).empty());    // no profile (v3)
    const std::filesystem::path abs = dir / "OoT 1.1.1.nup";
    std::string quoted = abs.generic_string();
    put("{\"mods\": [], \"game\": \"" + quoted + "\"}");
    CHECK(GameFile(dir) == std::filesystem::path(quoted));
    put("\xEF\xBB\xBF{\"game\": \"games\\\\oot.nup\"}");   // a byte order mark; "games\\oot.nup" unescaped
    CHECK(GameFile(dir) == dir / "games\\oot.nup");
    put("{\"game\": \"oot.nup\"}");                     // relative: under the profile
    CHECK(GameFile(dir) == dir / "oot.nup");
    put("{\"mods\": []}");
    CHECK(GameFile(dir).empty());
    put("{\"game\": 3}");
    CHECK(GameFile(dir).empty());
    put("{\"game\": \"\"}");
    CHECK(GameFile(dir).empty());
    put("not json");
    CHECK(GameFile(dir).empty());
    put("[\"game\"]");
    CHECK(GameFile(dir).empty());
    std::filesystem::remove_all(dir, ec);
}

TEST_CASE("profile mods: Longshot 4's code list from profile.json and trust.json (fix-owner5b-u3, 5c)") {
    const auto dir = ModTestDir("profile_mods_code_list");
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
    std::filesystem::create_directories(dir / "mods" / "OoT Character Select" / "exefs");
    std::filesystem::create_directories(dir / "mods" / "coop-puppet" / "romfs");
    std::filesystem::create_directories(dir / "mods" / "Other Code" / "exefs");
    std::ofstream(dir / "mods" / "OoT Character Select" / "exefs" / "E0F3.ips", std::ios::binary) << "IPS32";
    std::ofstream(dir / "mods" / "Other Code" / "exefs" / "A1.ips", std::ios::binary) << "IPS32";
    const List list = Parse("{\"mods\": [{\"id\": \"local/coop-puppet\", \"path\": \"mods/coop-puppet\", \"on\": true},"
                            "{\"id\": \"local/OoT Character Select\", \"path\": \"mods/OoT Character Select\", \"on\": true},"
                            "{\"id\": \"local/Other Code\", \"path\": \"mods/Other Code\", \"on\": false}]}");
    REQUIRE(list.ok);
    CHECK(BuiltCodeList({}, list).empty());   // v3: no profile
    // no trust.json: his code is not accepted, so not applied ("other")
    std::string t = BuiltCodeList(dir, list);
    CHECK(t.find("OoT Character Select\t-\t-\tother\t") != std::string::npos);
    CHECK(t.find("\tcode\t") == std::string::npos);
    CHECK(t.find("coop-puppet") == std::string::npos);   // no code files
    CHECK(t.find("Other Code") == std::string::npos);    // off
    std::ofstream(dir / "trust.json", std::ios::binary)
        << "{\"mods\": [{\"id\": \"local/OoT Character Select\", \"accepted\": \"sha256:cc\", \"granted\": [\"exefs\"]}]}";
    t = BuiltCodeList(dir, list);
    CHECK(t.find("OoT Character Select\t-\t-\tcode\t") != std::string::npos);
    std::ofstream(dir / "trust.json", std::ios::binary)
        << "{\"mods\": [{\"id\": \"local/OoT Character Select\", \"granted\": []}]}";
    CHECK(BuiltCodeList(dir, list).find("\tcode\t") == std::string::npos);
    std::filesystem::remove_all(dir, ec);
}
