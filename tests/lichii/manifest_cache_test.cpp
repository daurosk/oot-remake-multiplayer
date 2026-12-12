// SPDX-License-Identifier: GPL-3.0-or-later
// Row 407: the puppet pack's manifests are read once and kept (lichii/hook/coop_manifest_cache.h), so the game's
// present thread's 10 s character check no longer reads and parses the 16 MB coop_puppet.json each time.
#include <doctest/doctest.h>
#include "coop_test_paths.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>

#include "coop_manifest_cache.h"

namespace fs = std::filesystem;

namespace {

struct TempTitle {
    fs::path root;
    TempTitle() {
        std::random_device rd;
        root = fs::temp_directory_path() / ("coop-manifest-cache-" + std::to_string(rd()) + "-" + std::to_string(rd()));
        fs::create_directories(root);
    }
    ~TempTitle() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void Write(const std::string& mod, const std::string& text, const std::string& name = "coop_puppet.json") {
        fs::create_directories(root / mod);
        std::ofstream(root / mod / name, std::ios::binary | std::ios::trunc) << text;
    }
};

std::string BigManifest() {
    std::string text = "{\"characters\": {\"mod\": \"OoT Character Select\", \"numbers\": {";
    for (int i = 0; i < 2000; ++i) text += "\"" + std::to_string(i) + "\": " + std::to_string(i) + ", ";
    return text + "\"x\": 0}}}";
}

}  // namespace

TEST_CASE("manifest cache: a manifest is read once, every ask after is the kept text (row 407)") {
    TempTitle t;
    const std::string text = BigManifest();
    t.Write("coop-puppet", text);
    t.Write("other-mod", "", "settings.txt");   // (a mod with no manifest: left out, as before)
    CoopManifestCache::Cache cache;
    for (int i = 0; i < 600; ++i) {   // (the old code read the whole file at every one of these)
        const auto got = cache.Texts(t.root);
        REQUIRE(got.size() == 1);
        CHECK(got[0] == text);
    }
    CHECK(cache.Reads() == 1);
}

TEST_CASE("manifest cache: a pack made again while the game runs is read again, the old views stay valid") {
    TempTitle t;
    t.Write("coop-puppet", "{\"a\": 1}");
    CoopManifestCache::Cache cache;
    const auto first = cache.Texts(t.root);
    REQUIRE(first.size() == 1);
    t.Write("coop-puppet", "{\"a\": 1, \"b\": 2}");   // (another size)
    const auto second = cache.Texts(t.root);
    REQUIRE(second.size() == 1);
    CHECK(second[0] == "{\"a\": 1, \"b\": 2}");
    CHECK(first[0] == "{\"a\": 1}");   // (kept: a thread still holding the old view reads it safely)
    CHECK(cache.Reads() == 2);
    // Same size, a newer write time: read again too.
    t.Write("coop-puppet", "{\"a\": 3, \"b\": 4}");
    fs::last_write_time(t.root / "coop-puppet" / "coop_puppet.json",
                        fs::last_write_time(t.root / "coop-puppet" / "coop_puppet.json") + std::chrono::seconds(5));
    CHECK(cache.Texts(t.root)[0] == "{\"a\": 3, \"b\": 4}");
    CHECK(cache.Reads() == 3);
}

TEST_CASE("manifest cache: two packs, one removed, a missing title folder gives none") {
    TempTitle t;
    t.Write("a-pack", "A");
    t.Write("b-pack", "B");
    CoopManifestCache::Cache cache;
    CHECK(cache.Texts(t.root).size() == 2);
    fs::remove(t.root / "b-pack" / "coop_puppet.json");
    const auto left = cache.Texts(t.root);
    REQUIRE(left.size() == 1);
    CHECK(left[0] == "A");
    CHECK(cache.Texts(t.root / "nowhere").empty());
    CHECK(cache.Reads() == 2);
}

TEST_CASE("manifest cache: a parse made once per text (PerText)") {
    CoopManifestCache::PerText<int> memo;
    int made = 0;
    const std::string a = "abc", b = "abcd";
    for (int i = 0; i < 10; ++i) {
        CHECK(memo.Get(a, [&](std::string_view s) { ++made; return static_cast<int>(s.size()); }) == 3);
        CHECK(memo.Get(b, [&](std::string_view s) { ++made; return static_cast<int>(s.size()); }) == 4);
    }
    CHECK(made == 2);
}

TEST_CASE("manifest cache: a Model folder's names, case ignored as Windows does") {
    TempTitle t;
    t.Write("Model", "x", "Player_Child_C001.Player_Child.bfres.zs");
    t.Write("Model", "x", "player_adult_c002.player_adult.bfres.zs");
    fs::create_directories(t.root / "Model" / "Player_Child_C003.Player_Child.bfres.zs");   // (a folder: not a file)
    const auto names = CoopManifestCache::FileNames(t.root / "Model");
    CHECK(names.count(CoopManifestCache::Lower("Player_Child_C001.Player_Child.bfres.zs")) == 1);
    CHECK(names.count(CoopManifestCache::Lower("Player_Adult_C002.Player_Adult.bfres.zs")) == 1);
    CHECK(names.count(CoopManifestCache::Lower("Player_Child_C003.Player_Child.bfres.zs")) == 0);
    CHECK(CoopManifestCache::FileNames(t.root / "none").empty());
}

TEST_CASE("manifest cache: CoopPuppetConfig asks the cache, never reads coop_puppet.json itself (row 407)") {
    std::ifstream in(fs::path(COOP_TEST_SOURCE_DIR) / ".." / "lichii" / "hook" / "coop_puppet_config.cpp", std::ios::binary);
    REQUIRE(in);
    std::string src;
    for (auto it = std::istreambuf_iterator<char>(in); it != std::istreambuf_iterator<char>(); ++it) {
        if (*it != '\r') src += *it;   // (a checkout with CRLF ends)
    }
    const auto body = [&](const std::string& head) {
        const auto at = src.find(head);
        REQUIRE(at != std::string::npos);
        return src.substr(at, src.find("\n}\n", at) - at);
    };
    const std::string manifests = body("std::vector<std::string_view> PackManifests() {");
    CHECK(manifests.find("Manifests().Texts(") != std::string::npos);
    CHECK(src.find("/ \"coop_puppet.json\"") == std::string::npos);   // (the old read at every ask)
    const std::string files = body("std::map<std::uint16_t, std::uint16_t> PackCharacterFiles() {");
    CHECK(files.find("PerText") != std::string::npos);                 // (the 16 MB parse once)
    CHECK(files.find("FileNames(") != std::string::npos);              // (one Model listing a call)
    CHECK(files.find("is_regular_file") == std::string::npos);         // (not a look per number, age and root)
}
