// SPDX-License-Identifier: GPL-3.0-or-later
// The built-in randomizer (hookshot/src/coop_rando.*) with a fake OOTRR: the
// control mod, seeds and folders, what is built or switched, the command
// lines, and the host's seed in co-op.
#include <doctest/doctest.h>

#include <atomic>

#include <algorithm>
#include <cstring>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "coop/protocol/mod_world.hpp"
#include "mod_temp.h"
#include "coop_mod_json.h"
#include "coop_mod_library.h"
#include "coop_mods.h"
#include "coop_rando.h"
#include "hos_coop_mods.h"

namespace fs = std::filesystem;
using namespace CoopRando;

namespace {

void Put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string Get(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
}

CoopMods::Row RowNamed(const std::string& name, bool on) {
    CoopMods::Row r;
    r.name = name;
    r.on = on;
    return r;
}

// A mods folder and a game folder, and an OOTRR that writes what the real one writes for a Hookshot build.
struct World {
    fs::path base = ModTestDir("coop-rando-test");
    fs::path mods = base / "mods";
    fs::path game = base / "romfs";
    fs::path ootrr = base / "ootrr.exe";
    std::mutex mutex;
    std::vector<std::wstring> runs;
    int fail_at = -1;  // the run (0, 1, ...) that fails
    std::string fail_output;  // what OOTRR writes into its log (each run)
    std::set<std::string> bad_presets;  // presets this OOTRR cannot make (#16: OOTRR 0.5.0's full_shuffle)
    std::set<std::string> stopped_presets;  // presets whose try runs over its time limit (kTimedOut)
    int stop_at = -1;     // the run (0, 1, ...) the game's close ends (kStopped; every later run too, as g_stop_ootrr)
    int timeout_at = -1;  // the run that runs over its limit (kTimedOut)
    bool probe = false;                 // Hooks::probe_presets (off: the tests count every run)
    bool spoiler = true;                // generate writes the --spoiler file (false: an OOTRR that writes none)
    bool silver = false;                // generate places Silver Rupees (a Settings string with shuffle_silver_rupees)
    bool seed_file = true;              // build writes kSeedFile (false: an OOTRR whose exit 0 made no seed)
    std::vector<std::string> staged;  // the size tables the last build saw beside it (their text, sorted)
    World() {
        std::error_code ec;
        fs::remove_all(base, ec);
        fs::create_directories(mods);
        fs::create_directories(game / "Pack");
        fs::create_directories(game / "System");
        Put(ootrr, "MZ");
        // This run's hookshot.exe has patch 0011 (it reads the Mods tab's list): process 1, nothing indexed.
        Put(mods / "coop-mods.applied", "coop-mods-applied 1 1\n");
    }
    ~World() {
        std::error_code ec;
        fs::remove_all(base, ec);
    }
    Rando::Hooks Hooks() {
        Rando::Hooks h;
        h.game_dir = base;
        h.entropy = [] { return std::uint64_t{123456789}; };
        h.probe_presets = probe;
        h.run = [this](const fs::path& program, const std::vector<std::string>& args, const fs::path& log) {
            const std::wstring line = CommandLine(program, args);
            const std::lock_guard lock(mutex);
            if (!fail_output.empty()) Put(log, fail_output);
            const int at = static_cast<int>(runs.size());
            runs.push_back(line);
            if (stop_at >= 0 && at >= stop_at) return kStopped;
            if (at == timeout_at) return kTimedOut;
            if (args.size() >= 2 && args[0] == "generate" && stopped_presets.count(args[1]) != 0) return kTimedOut;
            if (args.size() >= 2 && args[0] == "generate" && bad_presets.count(args[1]) != 0) {
                Put(log, "This build cannot apply these settings yet: bridge is dungeons\n");
                return 1;
            }
            if (at == fail_at) return 3;
            // generate <preset or string> <seed> <out.ootrr> [--spoiler <file>]: the seed file (JSON, its "settings"
            // the OOTRR1- string) and, when asked, the spoiler log, as OOTRR 0.6.1, 0.6.2 and 0.7.0 to 0.8.1 write them.
            if (args.size() >= 4 && args[0] == "generate") {
                const std::string s = args[1].rfind("OOTRR", 0) == 0 ? args[1] : "OOTRR1-P" + args[1];
                Put(CoopMods::FromUtf8(args[3]), "{\n  \"format\": \"ootrr-seed\",\n  \"seed\": \"" + args[2] +
                                                     "\",\n  \"settings\": \"" + s + "\",\n  \"placements\": {" +
                                                     (silver ? "\"Ice Cavern Push Block Silver Rupee Center\": "
                                                               "\"Silver Rupee (Ice Cavern Push Block)\""
                                                             : "") +
                                                     "}\n}\n");
                if (args.size() >= 6 && args[4] == "--spoiler" && spoiler) {
                    Put(CoopMods::FromUtf8(args[5]), "Randomized chests\n  KF Kokiri Sword Chest: " + args[2] + "\n");
                }
            }
            // build <seed> <game> <load dir> <folder>: write the folder into the load dir as OOTRR does, and note
            // the size tables OOTRR finds there (mods/<name>/romfs only).
            if (!args.empty() && args[0] == "build" && args.size() >= 5) {
                const fs::path load = CoopMods::FromUtf8(args[3]);
                const std::string folder = args[4];
                staged.clear();
                std::error_code ec;
                for (fs::directory_iterator d(load, ec), e; !ec && d != e; d.increment(ec)) {
                    const fs::path t = d->path() / "romfs" / "System" / "Resource" / "T.rsizetable.zs";
                    if (fs::is_regular_file(t)) staged.push_back(Get(t));
                }
                std::sort(staged.begin(), staged.end());
                Put(load / folder / "romfs" / "System" / "a.bin", "seeded");
                // The seed's size table: the game's with every staged table merged in (here: their texts).
                std::string merged = "game";
                for (const std::string& t : staged) merged += "+" + t;
                Put(load / folder / "romfs" / "System" / "Resource" / "T.rsizetable.zs", merged);
                const auto dash = folder.find('-');
                std::string word = folder.substr(dash + 1);
                if (const auto p = word.find('-'); p != std::string::npos) word = word.substr(0, p);
                if (seed_file) Put(load / folder / kSeedFile, word + "\n");
            }
            return 0;
        };
        return h;
    }
    void Settings(CoopMods::Loader& loader) {
        REQUIRE(loader.Set(kFolder, "ootrr", CoopMods::ToUtf8(ootrr)));
        REQUIRE(loader.Set(kFolder, "game_folder", CoopMods::ToUtf8(game)));
    }
};

bool On(const CoopMods::Loader& loader, const std::string& name) {
    for (const auto& r : loader.Rows()) {
        if (r.name == name) return r.on;
    }
    return false;
}

}  // namespace

TEST_CASE("rando: the control mod's mod.json is valid, with the seed and preset shared") {
    std::string why;
    const auto m = CoopMods::ParseManifest(ManifestText(), kFolder, &why);
    REQUIRE_MESSAGE(m, why);
    CHECK(m->id == kId);
    CHECK(m->share == CoopMods::Share::Everyone);
    std::set<std::string> shared;
    for (const auto& s : m->settings) {
        if (s.shared) shared.insert(s.key);
    }
    CHECK(shared == std::set<std::string>{"on", "seed", "preset", "settings"});
    // Row 447: the Settings string row takes the one shared cap (the mods tab, the settings file, MOD_SETTINGS).
    for (const auto& s : m->settings) {
        if (s.key == "settings") CHECK(s.max_length == kSettingsMax);
    }
    static_assert(kSettingsMax == CoopMods::kMaxSettingValue);
    static_assert(kSettingsMax == coop::protocol::kMaxModSettingValueChars);
    CHECK(m->settings[2].initial == "default");
    CHECK(m->settings[2].choices.size() == std::size(kPresets));
    // Each choice is {"value", "name"}: OOTRR and the folder get the value, the
    // Mods tab shows the name (English here; the loader picks the language's
    // with TextIn, which the tab's own test covers).
    for (std::size_t i = 0; i < m->settings[2].choices.size(); ++i) {
        CHECK(m->settings[2].choices[i].first == kPresets[i]);
        CHECK_FALSE(m->settings[2].choices[i].second.empty());
    }
    // The kit's own mod carries its text in both Chinese tables, so a Chinese menu
    // shows it translated without a translation of the mod's file.
    CHECK(ManifestText().find("\"name_zh-Hans\"") != std::string::npos);
    CHECK(ManifestText().find("\"help_zh-Hant\"") != std::string::npos);
    CHECK(ManifestText().find("\"description_zh-Hans\"") != std::string::npos);

    // The loader's caps (coop_mod_library.cpp) are characters, and the Chinese
    // halves are three bytes a character: the longest of them (the author line)
    // is 71 bytes. Counted in bytes it was refused, and the whole manifest with
    // it; counted in characters it fits. The tests run in English, so TextIn
    // reads the plain fields above; this keeps the numbers of the others true.
    const auto chars = [](const std::string& text) {
        return static_cast<std::size_t>(
            std::count_if(text.begin(), text.end(), [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
    };
    std::size_t localised = 0;
    const auto fits = [&](const CoopModJson::Value& object, const char* key, std::size_t most) {
        for (const char* code : {"zh-Hans", "zh-Hant"}) {
            const std::string name = std::string(key) + '_' + code;
            if (const CoopModJson::Value* v = object.Get(name); v != nullptr && v->kind == CoopModJson::Value::Kind::String) {
                ++localised;
                INFO(name);
                CHECK(chars(v->string) <= most);
            }
        }
    };
    const auto json = CoopModJson::Parse(ManifestText());
    REQUIRE(json);
    fits(*json, "name", 64);
    fits(*json, "author", 64);
    fits(*json, "description", 512);
    for (const CoopModJson::Value& setting : json->Get("settings")->array) {
        fits(setting, "name", 64);
        fits(setting, "help", 256);
        const CoopModJson::Value* choices = setting.Get("choices");
        if (choices == nullptr) {
            continue;
        }
        for (const CoopModJson::Value& choice : choices->array) {
            if (choice.kind == CoopModJson::Value::Kind::Object) {
                fits(choice, "name", 64);
            }
        }
    }
    CHECK(localised >= 12);
}



TEST_CASE("rando: seed words and folders as OOTRR names them") {
    CHECK(SeedWord("Hello World!") == "HelloWorld");
    CHECK(SeedWord("***") == "seed");
    CHECK(SeedWord(std::string(80, 'a')).size() == 63);
    CHECK(FolderFor("AB12", "default") == "randomizer-AB12");
    CHECK(FolderFor("AB12", "") == "randomizer-AB12");
    CHECK(FolderFor("AB12", "keysanity") == "randomizer-AB12-keysanity");
    const std::string a = NewSeed(1), b = NewSeed(2);
    CHECK(a.size() == 8);
    CHECK(a != b);
    CHECK(SeedWord(a) == a);
}

TEST_CASE("rando: a changed preset switches the other seeds off before its build or refresh (row 1260)") {
    // fix-rando-old-seed-merge-0144: the old preset's folder was switched off only once the new one was built and
    // current, so the start merge read both seeds (both add its saved values: "room twice").
    const std::string old_folder = "randomizer-AT38ZZCL-full_shuffle";
    const std::vector<CoopMods::Row> rows{RowNamed(old_folder, true), RowNamed("OoT Character Select", true)};
    {
        const Plan p = Decide({true, "AT38ZZCL", "full_open"}, {{old_folder, "AT38ZZCL", "full_shuffle", "", true, ""}},
                              rows);
        CHECK(p.what == Plan::Do::build);
        CHECK(p.folder == FolderFor("AT38ZZCL", "full_open"));
        CHECK(p.merge_seed == p.folder);
        CHECK(p.off == std::vector<std::string>{old_folder});
    }
    {   // built before spoiler.txt / settings.txt: refreshed, the old one off first too
        const std::string folder = FolderFor("AT38ZZCL", "full_open");
        const Plan p = Decide({true, "AT38ZZCL", "full_open"},
                              {{old_folder, "AT38ZZCL", "full_shuffle", "", true, ""},
                               {folder, "AT38ZZCL", "full_open", "", false, ""}},
                              {RowNamed(old_folder, true), RowNamed(folder, true)});
        CHECK(p.what == Plan::Do::refresh);
        CHECK(p.off == std::vector<std::string>{old_folder});
    }
    {   // a guest building the host's seed: its own seed off and remembered (on again alone)
        Want want{true, "HOST1", "default"};
        want.guest = true;
        const Plan p = Decide(want, {{old_folder, "AT38ZZCL", "full_shuffle", "", true, ""}}, rows);
        CHECK(p.what == Plan::Do::build);
        CHECK(p.remember == std::vector<std::string>{old_folder});
    }
    {   // a guest in a host's hand-put seed: that one is the merge's
        Want want{false, "", ""};
        want.guest = true;
        want.keep = "randomizer-HAND";
        CHECK(Decide(want, {}, {RowNamed("randomizer-HAND", true)}).merge_seed == "randomizer-HAND");
    }
    CHECK(Decide({false, "AB12", ""}, {}, rows).merge_seed.empty());
}

TEST_CASE("rando: what to do for the settings, the seeds built and the switches") {
    const std::vector<Built> built{{"randomizer-AB12", "AB12", "default", "", true, ""},
                                   {"randomizer-ZZ-easy", "ZZ", "easy", "", true, ""}};
    {
        const Plan p = Decide({true, "NEW1", "default"}, built, {});
        CHECK(p.what == Plan::Do::build);
        CHECK(p.folder == "randomizer-NEW1");
    }
    {   // built, off now, another seed on: switch
        const Plan p = Decide({true, "AB12", ""}, built,
                              {RowNamed("randomizer-AB12", false), RowNamed("randomizer-ZZ-easy", true)});
        CHECK(p.what == Plan::Do::use);
        CHECK(p.on == std::vector<std::string>{"randomizer-AB12"});
        CHECK(p.off == std::vector<std::string>{"randomizer-ZZ-easy"});
    }
    {   // as it should be
        const Plan p = Decide({true, "AB12", "default"}, built, {RowNamed("randomizer-AB12", true)});
        CHECK(p.what == Plan::Do::nothing);
    }
    {   // same seed, other preset: its own folder
        const Plan p = Decide({true, "AB12", "easy"}, built, {});
        CHECK(p.what == Plan::Do::build);
        CHECK(p.folder == "randomizer-AB12-easy");
    }
    {   // off: every seed off; other mods untouched
        const Plan p = Decide({false, "AB12", ""}, built,
                              {RowNamed("randomizer-AB12", true), RowNamed("hd-hud", true)});
        CHECK(p.what == Plan::Do::use);
        CHECK(p.off == std::vector<std::string>{"randomizer-AB12"});
    }
    CHECK(Decide({true, "", ""}, built, {}).what == Plan::Do::nothing);
}

TEST_CASE("rando: OOTRR's command lines") {
    CHECK(GenerateArgs("", "a b", "s.ootrr") == std::vector<std::string>{"generate", "default", "ab", "s.ootrr"});
    CHECK(GenerateArgs("easy", "AB", "s.ootrr", "C:/m/s.spoiler.txt") ==
          std::vector<std::string>{"generate", "easy", "AB", "s.ootrr", "--spoiler", "C:/m/s.spoiler.txt"});
    CHECK(BuildArgs("s.ootrr", "C:/game", "C:/mods", "randomizer-ab") ==
          std::vector<std::string>{"build", "s.ootrr", "C:/game", "C:/mods", "randomizer-ab", "--host", "hookshot"});
    CHECK(BuildArgs("s.ootrr", "C:/game", "C:/mods", "randomizer-ab", "C:/t/extra-behaviors") ==
          std::vector<std::string>{"build", "s.ootrr", "C:/game", "C:/mods", "randomizer-ab", "--host", "hookshot",
                                   "--extra-behaviors", "C:/t/extra-behaviors"});
    // "C:\My Tools\ootrr.exe" build "C:\a b\\" "x\"y"   (a trailing backslash doubled before the quote)
    const std::wstring want = L"\"C:\\My Tools\\ootrr.exe\" build \"C:\\a b\\\\\" \"x\\\"y\"";
    CHECK(CommandLine("C:/My Tools/ootrr.exe", {"build", "C:/a b/", "x\"y"}) == want);
}

TEST_CASE("rando: switched on, a seed is made, built once and switched on first, and a restart is asked for") {
    World w;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    CHECK(fs::exists(w.mods / kFolder / CoopMods::kManifestFile));
    w.Settings(loader);
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    const std::string seed = loader.Value(kId, "seed");
    CHECK(seed == NewSeed(123456789));
    REQUIRE(w.runs.size() == 2);
    CHECK(w.runs[0].find(L" generate default ") != std::wstring::npos);
    CHECK(w.runs[1].find(L" --host hookshot") != std::wstring::npos);
    const std::string folder = FolderFor(seed, "default");
    CHECK(On(loader, folder));
    CHECK(loader.Rows().front().name == folder);
    CHECK(loader.RestartNeeded().needed);
    CHECK_FALSE(rando.Building());

    // The same settings again: nothing is built twice.
    REQUIRE(loader.Set(kFolder, "preset", "easy"));
    REQUIRE(loader.Set(kFolder, "preset", "default"));
    rando.Wait();
    CHECK(w.runs.size() == 4);  // easy was built once; default came back built
    CHECK(On(loader, folder));
    CHECK_FALSE(On(loader, FolderFor(seed, "easy")));

    // Off: its seeds are off.
    REQUIRE(loader.Set(kFolder, "on", "0"));
    rando.Wait();
    CHECK_FALSE(On(loader, folder));
}

TEST_CASE("rando: the seed is built beside every other mod's size table, the puppet pack's too") {
    // (lane1, 2026-11-14: the seed's table had none of the puppet pack's 189 entries, as OOTRR reads only
    // mods/<name>/romfs, and the game aborted while it loaded)
    World w;
    const fs::path table = fs::path("romfs") / "System" / "Resource" / "T.rsizetable.zs";
    Put(w.mods / "contents" / "0400486024DEC000" / "coop-puppet" / table, "puppet");
    Put(w.mods / "aa" / table, "aa");
    Put(w.mods / "_off" / table, "off");
    Put(w.mods / "randomizer-old" / table, "old seed");
    Put(w.mods / "randomizer-old" / kSeedFile, "old\n");
    Put(w.mods / "bb" / table, "bb");
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    REQUIRE(loader.SetOn("bb", false));
    Rando rando(loader, w.Hooks());
    rando.Start();
    w.Settings(loader);
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    REQUIRE(w.runs.size() == 2);
    CHECK(w.staged == std::vector<std::string>{"aa", "puppet"});
    const std::string folder = FolderFor(loader.Value(kId, "seed"), "default");
    CHECK(fs::is_regular_file(w.mods / folder / kSeedFile));
    CHECK(Get(w.mods / folder / "romfs" / "System" / "a.bin") == "seeded");
    CHECK_FALSE(fs::exists(w.mods / kFolder / "_seed-build"));
    CHECK(On(loader, folder));
}

TEST_CASE("rando: a failed build leaves no stage and no seed folder") {
    World w;
    Put(w.mods / "contents" / "0400486024DEC000" / "coop-puppet" / "romfs" / "System" / "Resource" / "T.rsizetable.zs", "pack");
    w.fail_at = 1;  // the build
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    w.Settings(loader);
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    REQUIRE(w.runs.size() == 2);
    CHECK_FALSE(fs::exists(w.mods / kFolder / "_seed-build"));
    CHECK_FALSE(fs::exists(w.mods / FolderFor(loader.Value(kId, "seed"), "default")));
}

TEST_CASE("rando: a failed build of a new seed leaves the seed played before on (fix-regress-hookshot-0144)") {
    // fix-rando-old-seed-merge-0144 switched the other seeds off before the build: a build that then failed left no
    // seed on at all (v0.14.3 kept the old one playing).
    World w;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    w.Settings(loader);
    REQUIRE(loader.Set(kFolder, "seed", "GOOD1"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    REQUIRE(w.runs.size() == 2);
    const std::string good = FolderFor("GOOD1", "default");
    REQUIRE(On(loader, good));
    {
        const std::lock_guard lock(w.mutex);
        w.fail_at = 3;  // the new seed's build
    }
    REQUIRE(loader.Set(kFolder, "seed", "FAIL2"));
    rando.Wait();
    CHECK(w.runs.size() == 4);
    CHECK_FALSE(fs::exists(w.mods / FolderFor("FAIL2", "default")));
    CHECK(On(loader, good));
    // A good seed after it is built and played alone again (row 1260 stays fixed).
    REQUIRE(loader.Set(kFolder, "seed", "GOOD3"));
    rando.Wait();
    CHECK(On(loader, FolderFor("GOOD3", "default")));
    CHECK_FALSE(On(loader, good));
}

TEST_CASE("rando: a failed build is said once and not tried again until the settings change") {
    World w;
    w.fail_at = 1;
    w.fail_output = "This build cannot apply these settings yet: bridge is dungeons\n";
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    std::vector<std::string> log;
    auto hooks = w.Hooks();
    std::mutex log_mutex;
    hooks.log = [&](const std::string& l) {
        const std::lock_guard lock(log_mutex);
        log.push_back(l);
    };
    Rando rando(loader, hooks);
    rando.Start();
    w.Settings(loader);
    REQUIRE(loader.Set(kFolder, "seed", "FAIL1"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    CHECK(w.runs.size() == 2);
    CHECK(rando.Status().find("OOTRR could not build the seed (exit 3)") != std::string::npos);
    CHECK_FALSE(fs::exists(w.mods / "randomizer-FAIL1"));
    {
        const std::lock_guard lock(log_mutex);
        const bool path_logged = std::any_of(log.begin(), log.end(), [&](const std::string& l) {
            return l.find(CoopMods::ToUtf8(w.mods / kFolder / kLogFile)) != std::string::npos;
        });
        CHECK(path_logged);  // longshot_log.txt has the full path
        // The line a problem report keeps names OOTRR's reason; the Mods tab's status does not grow.
        CHECK(std::any_of(log.begin(), log.end(), [](const std::string& l) {
            return l.find("could not build the seed (exit 3): see ") != std::string::npos &&
                   l.find("; OOTRR said: This build cannot apply these settings yet") != std::string::npos;
        }));
    }
    CHECK(rando.Status().find("OOTRR said") == std::string::npos);
    const auto chat = rando.TakeLines();
    CHECK(std::find(chat.begin(), chat.end(), "OOTRR: This build cannot apply these settings yet: bridge is dungeons") != chat.end());
    REQUIRE(loader.Set(kFolder, "game_folder", CoopMods::ToUtf8(w.game) + "/"));  // another setting, same seed
    rando.Wait();
    CHECK(w.runs.size() == 2);
    REQUIRE(loader.Set(kFolder, "seed", "GOOD2"));
    rando.Wait();
    CHECK(w.runs.size() == 4);
    CHECK(On(loader, "randomizer-GOOD2"));
}

TEST_CASE("rando: seed gate (row 643): a Yes builds a seed that failed before, and its outcome is never a stale line") {
    World w;
    w.fail_at = 1;  // the first build only
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    w.Settings(loader);
    REQUIRE(loader.Set(kFolder, "seed", "FAIL1"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    REQUIRE(w.runs.size() == 2);
    const std::string folder = FolderFor("FAIL1", "default");
    // Another setting, the same seed: not built again, and For says the build's own failure (not the last line said).
    REQUIRE(loader.Set(kFolder, "game_folder", CoopMods::ToUtf8(w.game) + "/"));
    rando.Wait();
    CHECK(w.runs.size() == 2);
    Rando::Outcome o = rando.For(folder);
    CHECK_FALSE(o.building);
    CHECK(o.why.find("OOTRR could not build the seed (exit 3)") != std::string::npos);
    // The Mods tab's note is the reason, not "Randomizer on: ... restart" (Discord 12-10: "restart needed randomizer on"
    // stayed while no seed was made).
    {
        const auto why = loader.RestartNeeded().why;
        const bool reason = std::any_of(why.begin(), why.end(), [](const std::string& l) {
            return l.find("its seed could not be made") != std::string::npos && l.find("exit 3") != std::string::npos;
        });
        const bool stale = std::any_of(why.begin(), why.end(),
                                       [](const std::string& l) { return l == SwitchLine(true); });
        CHECK(reason);
        CHECK_FALSE(stale);
    }
    // Another seed asked for: the plan says so.
    o = rando.For(FolderFor("OTHER", "default"));
    CHECK(o.why.find("another seed: " + folder) != std::string::npos);
    // A Yes (AdoptSeed: Retry, then off / on; row 643 showed AdoptSeed's off line 4x because this folder was passed
    // over): built again, and switched on.
    rando.Retry();
    REQUIRE(loader.Set(kFolder, "on", "0"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    CHECK(w.runs.size() == 4);
    CHECK(rando.Status().find("the randomizer is off") == std::string::npos);
    CHECK(On(loader, folder));
    {
        const auto why = loader.RestartNeeded().why;
        CHECK(std::none_of(why.begin(), why.end(), [](const std::string& l) {
            return l.find("its seed could not be made") != std::string::npos;
        }));
    }
    // The randomizer off: For gives the plan's own reason.
    REQUIRE(loader.Set(kFolder, "on", "0"));
    rando.Wait();
    o = rando.For(folder);
    CHECK_FALSE(o.building);
    CHECK_FALSE(o.why.empty());
}

TEST_CASE("rando: a player's own switch turned on again builds a seed that failed before (settings string or default)") {
    // Discord 12-10: "keeps saying in the mods menu restart needed randomizer on", "even on default settings i cant get
    // rando to enable a seed": the failed folder was never tried again and the note said only "restart".
    for (const std::string& settings : {std::string(), std::string("OOTRR1-AbC_def-123")}) {
        CAPTURE(settings);
        World w;
        w.fail_at = 1;  // the first build only
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        auto hooks = w.Hooks();
        hooks.probe_presets = false;
        Rando rando(loader, hooks);
        rando.Start();
        w.Settings(loader);
        REQUIRE(loader.Set(kFolder, "seed", "OWN1"));
        if (!settings.empty()) REQUIRE(loader.Set(kFolder, "settings", settings));
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        REQUIRE(w.runs.size() == 2);
        const std::string folder = FolderFor("OWN1", settings.empty() ? "default" : settings);
        CHECK_FALSE(fs::exists(w.mods / folder));
        const auto why = loader.RestartNeeded().why;
        CHECK(std::any_of(why.begin(), why.end(), [](const std::string& l) {
            return l.find("its seed could not be made") != std::string::npos;
        }));
        REQUIRE(loader.Set(kFolder, "on", "0"));
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        CHECK(w.runs.size() == 4);
        CHECK(On(loader, folder));
    }
}

TEST_CASE("rando: without OOTRR or the game folder it says what to set") {
    World w;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    REQUIRE(loader.Set(kFolder, "ootrr", CoopMods::ToUtf8(w.base / "missing.exe")));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    CHECK(rando.Status().find("OOTRR not found at") != std::string::npos);
    CHECK(w.runs.empty());
}

TEST_CASE("rando: a guest builds the host's seed, and its own seed is not made") {
    World w;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    w.Settings(loader);
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", ""}});
    rando.Wait();
    CHECK(w.runs.empty());  // the host's game makes the seed
    CHECK(loader.Value(kId, "seed").empty());
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{
        {kId, "on", "1"}, {kId, "seed", "HOST7"}, {kId, "preset", "keysanity"}});
    rando.Wait();
    CHECK(w.runs.size() == 2);
    CHECK(On(loader, "randomizer-HOST7-keysanity"));
}

TEST_CASE("rando: off by default - a fresh mods folder builds nothing and switches no seed on") {
    World w;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    w.Settings(loader);  // OOTRR and the game are there: still nothing without the switch
    rando.Wait();
    CHECK(loader.Value(kId, "on") == "0");
    CHECK(loader.Value(kId, "seed").empty());  // no seed is made either
    CHECK(w.runs.empty());
    CHECK(rando.TakeLines().empty());
    for (const auto& r : loader.Rows()) CHECK_FALSE((r.name.rfind(kSeedPrefix, 0) == 0 && r.on));
}

TEST_CASE("rando: off by default - a seed left from an older kit is switched off") {
    World w;
    Put(w.mods / "randomizer-OLD1" / kSeedFile, "OLD1\n");
    Put(w.mods / "randomizer-OLD1" / kPresetFile, "default\n");  // our kit built it
    Put(w.mods / "randomizer-OLD1" / "romfs" / "System" / "a.bin", "seeded");
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    REQUIRE(On(loader, "randomizer-OLD1"));  // a folder dropped in is on, as every mod
    Rando rando(loader, w.Hooks());
    rando.Start();
    rando.Wait();
    CHECK_FALSE(On(loader, "randomizer-OLD1"));
    CHECK(w.runs.empty());
}

TEST_CASE("rando: row 145 - a seed put in by hand is never switched off behind the player") {
    // OOTRR's own output (a seed from OOTRR's page or another tool) has its coop-seed.txt but not our
    // coop-rando.txt: not ours.
    World w;
    Put(w.mods / "randomizer-insanity" / kSeedFile, "INSANE\n");
    Put(w.mods / "randomizer-insanity" / "romfs" / "System" / "a.bin", "seeded");
    {
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        REQUIRE(On(loader, "randomizer-insanity"));
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        CHECK(On(loader, "randomizer-insanity"));  // our switch is 0, the player never turned it off
        CHECK(w.runs.empty());
        // The player turns our switch on and off again: that is asking for every seed off.
        w.Settings(loader);
        REQUIRE(loader.Set(kFolder, "seed", "MINE2"));
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        CHECK(On(loader, "randomizer-MINE2"));
        CHECK_FALSE(On(loader, "randomizer-insanity"));  // one seed plays: the one our switch picks
        REQUIRE(loader.Set(kFolder, "on", "0"));
        rando.Wait();
        CHECK_FALSE(On(loader, "randomizer-MINE2"));
    }
    {   // The next start, our switch still 0: the player switches the hand seed on in the Mods tab; it stays on.
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        REQUIRE(loader.SetOn("randomizer-insanity", true));
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        CHECK(On(loader, "randomizer-insanity"));
        CHECK_FALSE(On(loader, "randomizer-MINE2"));
    }
}

TEST_CASE("rando: row 145 - Decide switches a seed off only when asked, and a host's world gives it back") {
    const std::vector<Built> built{{"randomizer-AB12", "AB12", "default", "", true, ""}, {"randomizer-hand", "HAND", "", "", true, ""}};
    const std::vector<CoopMods::Row> both_on{RowNamed("randomizer-AB12", true), RowNamed("randomizer-hand", true)};
    {   // our switch off, not just turned off: only our kit's seed
        const Plan p = Decide({false, "AB12", ""}, built, both_on);
        CHECK(p.off == std::vector<std::string>{"randomizer-AB12"});
        CHECK(p.remember.empty());
        CHECK_FALSE(p.forget);
    }
    {   // turned off by the player now: every seed
        Want want{false, "AB12", ""};
        want.turned_off = true;
        const Plan p = Decide(want, built, both_on);
        CHECK(p.off == std::vector<std::string>{"randomizer-AB12", "randomizer-hand"});
        CHECK(p.remember.empty());
    }
    {   // a guest of a host without the randomizer: every seed off for its world, remembered
        Want want{false, "AB12", ""};
        want.guest = true;
        const Plan p = Decide(want, built, both_on);
        CHECK(p.what == Plan::Do::use);
        CHECK(p.off == std::vector<std::string>{"randomizer-AB12", "randomizer-hand"});
        CHECK(p.remember == p.off);
    }
    {   // a guest of a host with its own seed (built here): the others off, remembered
        Want want{true, "AB12", "default"};
        want.guest = true;
        const Plan p = Decide(want, built, both_on);
        CHECK(p.off == std::vector<std::string>{"randomizer-hand"});
        CHECK(p.remember == p.off);
    }
    {   // alone again, our switch off: the seed put in by hand comes back on, ours stays off
        Want want{false, "AB12", ""};
        want.restore = {"randomizer-AB12", "randomizer-hand"};
        const Plan p = Decide(want, built, {RowNamed("randomizer-AB12", false), RowNamed("randomizer-hand", false)});
        CHECK(p.what == Plan::Do::use);
        CHECK(p.on == std::vector<std::string>{"randomizer-hand"});
        CHECK(p.off.empty());
        CHECK(p.forget);
    }
    {   // alone again, our switch on: our seed is the one, the list is done with
        Want want{true, "AB12", "default"};
        want.restore = {"randomizer-hand"};
        const Plan p = Decide(want, built, {RowNamed("randomizer-AB12", true), RowNamed("randomizer-hand", false)});
        CHECK(p.what == Plan::Do::use);
        CHECK(p.on.empty());
        CHECK(p.off.empty());
        CHECK(p.forget);
    }
}

TEST_CASE("rando: row 145 - a guest's own seed put in by hand is back on after the host's world") {
    World w;
    Put(w.mods / "randomizer-hand" / kSeedFile, "HAND\n");
    Put(w.mods / "randomizer-hand" / "romfs" / "System" / "a.bin", "seeded");
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    rando.Wait();
    REQUIRE(On(loader, "randomizer-hand"));
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{});  // a host without the randomizer
    rando.Recheck();
    rando.Wait();
    CHECK_FALSE(On(loader, "randomizer-hand"));
    CHECK(fs::is_regular_file(w.mods / kFolder / kHostOffFile));
    loader.SetHostValues(std::nullopt);  // alone again
    rando.Recheck();
    rando.Wait();
    CHECK(On(loader, "randomizer-hand"));
    CHECK_FALSE(fs::exists(w.mods / kFolder / kHostOffFile));
}

TEST_CASE("rando: switching it on or off says to restart, in the chat and in the tab") {
    World w;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    std::atomic<bool> for_host{false};
    auto hooks = w.Hooks();
    hooks.restart_for_host = [&](bool due) { for_host = due; };
    Rando rando(loader, std::move(hooks));
    rando.Start();
    w.Settings(loader);
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    CHECK(rando.TakeLines() == std::vector<std::string>{SwitchLine(true), ReadyLine(loader.Value(kId, "seed"))});
    CHECK_FALSE(for_host.load());   // (row 281: our own switch, alone: no rejoin after the restart)
    CHECK(SwitchLine(true).find("until this chat says the seed is ready") != std::string::npos);
    const auto why = loader.RestartNeeded().why;
    CHECK(std::find(why.begin(), why.end(), SwitchLine(true)) != why.end());
    REQUIRE(loader.Set(kFolder, "preset", "easy"));  // another setting: said once only
    rando.Wait();
    CHECK(rando.TakeLines().empty());
    REQUIRE(loader.Set(kFolder, "on", "0"));
    rando.Wait();
    CHECK(rando.TakeLines().empty());  // back as this run started (off): nothing to restart for
    // and the tab's line goes.
    const auto after = loader.RestartNeeded().why;
    CHECK(std::find(after.begin(), after.end(), SwitchLine(false)) == after.end());
    CHECK(std::find(after.begin(), after.end(), SwitchLine(true)) == after.end());
}

TEST_CASE("rando: a host's switch reaching a guest says to restart") {
    World w;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    std::atomic<bool> for_host{false};
    auto hooks = w.Hooks();
    hooks.restart_for_host = [&](bool due) { for_host = due; };
    Rando rando(loader, std::move(hooks));
    rando.Start();
    w.Settings(loader);
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "HOST8"}});
    rando.Wait();
    CHECK(rando.TakeLines() == std::vector<std::string>{SwitchLine(true), ReadyLine("HOST8")});
    CHECK(On(loader, "randomizer-HOST8"));
    CHECK(for_host.load());   // (row 281: the host's seed after a restart: the next start joins the host again once)
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "0"}});   // the host switches it off again
    rando.Recheck();
    rando.Wait();
    CHECK_FALSE(for_host.load());   // (as this run started: no restart is due any more)
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "HOST8"}});
    rando.Recheck();
    rando.Wait();
    CHECK(for_host.load());
    loader.SetHostValues(std::nullopt);   // left (or dropped): the seed is off again, so is the rejoin
    rando.Recheck();
    rando.Wait();
    CHECK_FALSE(for_host.load());
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "HOST8"}});
    rando.Recheck();
    rando.Wait();
    CHECK(for_host.load());   // (the same host joined again: due again)
}

TEST_CASE("rando: a guest of a host without the randomizer plays without it") {
    World w;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    w.Settings(loader);
    REQUIRE(loader.Set(kFolder, "seed", "MINE1"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    REQUIRE(On(loader, "randomizer-MINE1"));
    (void)rando.TakeLines();
    // The host sends no randomizer values (its mod is off, or an older game): no setting call comes, the glue asks.
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{});
    rando.Recheck();
    rando.Wait();
    CHECK_FALSE(On(loader, "randomizer-MINE1"));
    CHECK(rando.TakeLines().empty());  // this run never played the seed (built in it): nothing to restart for
    CHECK(loader.Value(kId, "on") == "1");  // our own switch is kept for a game alone
    loader.SetHostValues(std::nullopt);  // left: alone again, our seed again
    rando.Recheck();
    rando.Wait();
    CHECK(On(loader, "randomizer-MINE1"));
}

// Row 359 (rc11 hand shots): a preset taken back in a run that plays the default seed left "Randomizer seed ... is
// ready" as a restart reason, on the host and on the guest.
// (Row 470: a guest whose run plays a seed keeps it whatever the host's values say, so the guest half of this is
// the row 470 test below: nothing is built for a host's changed preset.)
TEST_CASE("rando: row 359 - a preset taken back leaves no restart, alone and as a guest") {
    for (const bool guest : {false}) {
        CAPTURE(guest);
        World w;
        std::string seed;
        {   // Run 1: switched on, the default seed built.
            CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
            loader.Start();
            Rando rando(loader, w.Hooks());
            rando.Start();
            w.Settings(loader);
            REQUIRE(loader.Set(kFolder, "on", "1"));
            rando.Wait();
            seed = loader.Value(kId, "seed");
        }
        const std::string folder = FolderFor(seed, "default");
        REQUIRE(fs::exists(w.mods / folder));
        {   // Run 2: the game started with it (Hookshot indexed it).
            char line[400];
            hos_coop_mods_applied_head(line, sizeof line, 2);
            std::string text = line;
            hos_coop_mods_applied_row(line, sizeof line, folder.c_str(), 1);
            text += line;
            Put(w.mods / HOS_COOP_MODS_APPLIED_FILE, text);
        }
        CoopMods::Loader loader(w.mods, {nullptr, 2, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        rando.TakeLines();
        CHECK_FALSE(loader.RestartNeeded().needed);
        const std::size_t runs = w.runs.size();
        const auto set_preset = [&](const std::string& p) {
            if (guest) {
                loader.SetHostValues(std::vector<CoopMods::SharedValue>{
                    {kId, "on", "1"}, {kId, "seed", seed}, {kId, "preset", p}});
                rando.Recheck();
            } else {
                REQUIRE(loader.Set(kFolder, "preset", p));
            }
            rando.Wait();
        };
        set_preset("keysanity");
        const std::string tried = FolderFor(seed, "keysanity");
        CHECK(w.runs.size() == runs + 2);  // built (a real confirm still builds)
        CHECK(On(loader, tried));
        CHECK(loader.RestartNeeded().needed);
        set_preset("default");
        CHECK(w.runs.size() == runs + 2);  // nothing built again
        CHECK(On(loader, folder));
        // (a confirmed preset's seed keeps its honest Off row: switching back costs no rebuild)
        CHECK(fs::exists(w.mods / tried));
        CHECK_FALSE(On(loader, tried));
        const auto why = loader.RestartNeeded().why;
        for (const std::string& l : why) CHECK(l.find("is ready") == std::string::npos);
        CHECK_FALSE(loader.RestartNeeded().needed);
        // (the restart line is not said again)
        rando.TakeLines();
        rando.Recheck();
        rando.Wait();
        for (const std::string& l : rando.TakeLines()) CHECK(l.find("RESTART") == std::string::npos);
    }
}

// Row 359 review (review-c123-30): a seed built in this run for the host's world stays on disk when the session ends
// before the restart (alone, the guest's own switch on or off): a rejoin plays it without a rebuild.
TEST_CASE("rando: row 359 - the host's seed built in this run stays when the guest leaves before the restart") {
    for (const bool own_on : {false, true}) {
        CAPTURE(own_on);
        World w;
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        w.Settings(loader);
        if (own_on) {
            REQUIRE(loader.Set(kFolder, "on", "1"));
            rando.Wait();
        }
        loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "HOST7"}});
        rando.Recheck();
        rando.Wait();
        const std::string host = FolderFor("HOST7", "default");
        REQUIRE(On(loader, host));
        loader.SetHostValues(std::nullopt);  // the session ends, no restart
        rando.Recheck();
        rando.Wait();
        CHECK(fs::exists(w.mods / host));
        bool row = false;
        for (const auto& r : loader.Rows()) row = row || r.name == host;
        CHECK(row);
    }
}

TEST_CASE("rando: a guest restarted on the host's seed is not told to restart again") {
    World w;
    {   // Run 1: joins a host with the randomizer on; the seed is built and the guest is told to restart.
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        w.Settings(loader);
        loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "HOST9"}});
        rando.Wait();
        CHECK(rando.TakeLines() == std::vector<std::string>{SwitchLine(true), ReadyLine("HOST9")});
        REQUIRE(On(loader, "randomizer-HOST9"));
    }
    // Run 2: the game started with that seed (Hookshot indexed it).
    {
        char line[400];
        hos_coop_mods_applied_head(line, sizeof line, 2);
        std::string text = line;
        hos_coop_mods_applied_row(line, sizeof line, "randomizer-HOST9", 1);
        text += line;
        Put(w.mods / HOS_COOP_MODS_APPLIED_FILE, text);
    }
    CoopMods::Loader loader(w.mods, {nullptr, 2, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();  // before the join: the host's values were kept as the guest's own
    rando.Wait();
    CHECK(loader.Value(kId, "on") == "1");
    CHECK(rando.TakeLines().empty());
    CHECK(On(loader, "randomizer-HOST9"));
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "HOST9"}});
    rando.Recheck();
    rando.Wait();
    CHECK(rando.TakeLines().empty());
    CHECK(On(loader, "randomizer-HOST9"));
    CHECK(w.runs.size() == 2);  // built once, in run 1
    const auto why = loader.RestartNeeded().why;
    CHECK(std::find(why.begin(), why.end(), SwitchLine(true)) == why.end());
    // Switched off in this run, which plays the seed: that one says to restart.
    loader.SetHostValues(std::nullopt);
    REQUIRE(loader.Set(kFolder, "on", "0"));
    rando.Wait();
    CHECK(rando.TakeLines() == std::vector<std::string>{SwitchLine(false)});
}

TEST_CASE("rando: Longshot 4's game file (the profile's .nup) is the game, before any romfs (design-v4-kit-mods-p2b)") {
    if (std::getenv("OOT_ROMFS") != nullptr) return;  // (a named game folder comes first)
    World w;
    const fs::path nup = w.base / "profile" / "OoT 1.1.1.NUP";
    Put(nup, "package");
    CHECK(FindGame("", w.base, nup) == nup);                       // v4: the .nup, though <game>\romfs is there (B2)
    CHECK(FindGame("", w.base / "a" / "b", nup) == nup);           // v4: no romfs at all
    CHECK_FALSE(FindGame("", w.base / "a" / "b", w.base / "gone.nup"));   // the profile's file is missing
    CHECK(FindGame("", w.base, w.base / "gone.nup") == w.game);    // (missing: the old places still count)
    CHECK(FindGame("", w.base, {}) == w.game);                     // v3: no game file, romfs as before
    // (fix-merge-game-files-unread-0152: a game built from an earlier kit's files: a folder with romfs and exefs)
    const fs::path dump = w.base / "game-files";
    fs::create_directories(dump / "exefs");
    CHECK_FALSE(FindGame("", w.base / "a" / "b", dump));           // no game files in it
    fs::create_directories(dump / "romfs" / "Pack");
    fs::create_directories(dump / "romfs" / "System");
    CHECK(FindGame("", w.base, dump) == dump / "romfs");
    // A named place: a game folder, or a .nup/.nx file; anything else is said, not passed over.
    CHECK(FindGame(CoopMods::ToUtf8(nup), w.base / "a" / "b") == nup);
    const fs::path nx = w.base / "game.nx";
    Put(nx, "package");
    CHECK(FindGame(CoopMods::ToUtf8(nx), w.base, nup) == nx);       // the setting comes before the profile's file
    const fs::path txt = w.base / "game.txt";
    Put(txt, "text");
    CHECK_FALSE(FindGame(CoopMods::ToUtf8(txt), w.base, nup));
    CHECK_FALSE(FindGame(CoopMods::ToUtf8(w.base / "missing.nup"), w.base, nup));
    CHECK(BuildArgs("s.ootrr", nup, "C:/mods", "randomizer-ab")[2] == CoopMods::ToUtf8(nup));   // verbatim to ootrr build

    // The whole build on v4: no romfs, the .nup goes to ootrr build.
    std::error_code ec;
    fs::remove_all(w.game, ec);
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando::Hooks hooks = w.Hooks();
    hooks.game_file = nup;
    Rando rando(loader, hooks);
    rando.Start();
    REQUIRE(loader.Set(kFolder, "ootrr", CoopMods::ToUtf8(w.ootrr)));
    REQUIRE(loader.Set(kFolder, "seed", "NUP1"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    REQUIRE(w.runs.size() == 2);
    CHECK(w.runs[1].find(L"OoT 1.1.1.NUP") != std::wstring::npos);
    CHECK(On(loader, "randomizer-NUP1"));
}

TEST_CASE("rando: Longshot 4 with no game file says where the .nup comes from") {
    if (std::getenv("OOT_ROMFS") != nullptr) return;
    World w;
    std::error_code ec;
    fs::remove_all(w.game, ec);
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando::Hooks hooks = w.Hooks();
    hooks.squadala_home = w.base / "squadala";
    hooks.game_file = w.base / "gone.nup";
    Rando rando(loader, hooks);
    rando.Start();
    REQUIRE(loader.Set(kFolder, "ootrr", CoopMods::ToUtf8(w.ootrr)));
    REQUIRE(loader.Set(kFolder, "seed", "NUP2"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    CHECK(rando.Status().find("your game file (the .nup in Squadala's profile) is not there") != std::string::npos);
    CHECK(w.runs.empty());   // found before OOTRR runs at all
    CHECK_FALSE(On(loader, "randomizer-NUP2"));
}

TEST_CASE("rando: the extra enemy files beside OOTRR go into the seed's build, only when there is one") {
    if (std::getenv("OOT_ROMFS") != nullptr) return;  // (a named game folder comes first)
    World w;
    const std::filesystem::path ootrr = w.base / "tools" / "ootrr" / OotrrName();
    const std::filesystem::path extra = w.base / "tools" / "ootrr" / "extra-behaviors";
    Put(ootrr, "MZ");
    CHECK(ExtraBehaviors(ootrr).empty());   // no folder
    Put(extra / "README.md", "x");
    Put(extra / "multiplayer.schema.json", "{}");
    Put(extra / "fight_cards.json", "{}");
    Put(extra / "cards" / "gate.json", "{}");
    CHECK(ExtraBehaviors(ootrr).empty());   // no enemy file in it
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    REQUIRE(loader.Set(kFolder, "seed", "EXA1"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    REQUIRE(w.runs.size() == 2);
    CHECK(w.runs[1].find(L"--extra-behaviors") == std::wstring::npos);
    Put(extra / "001-gohma.json", "{}");
    CHECK(ExtraBehaviors(ootrr) == extra);
    REQUIRE(loader.Set(kFolder, "seed", "EXA2"));
    rando.Wait();
    REQUIRE(w.runs.size() == 4);
    CHECK(w.runs[2].find(L"--extra-behaviors") == std::wstring::npos);   // (generate knows no such option)
    CHECK(w.runs[3].find(L"--extra-behaviors") != std::wstring::npos);
}

TEST_CASE("rando: the kit's own OOTRR and game files are found with no setting") {
    if (std::getenv("OOT_ROMFS") != nullptr) return;  // (a named game folder comes first)
    World w;
    Put(w.base / "tools" / "ootrr" / OotrrName(), "MZ");  // where the kit's build puts it (hookshot\OOTRR.txt)
    CHECK(FindOotrr("", w.base, w.mods) == w.base / "tools" / "ootrr" / OotrrName());
    CHECK(FindGame("", w.base) == w.game);  // <game>\romfs, unpacked by the kit's build
    CHECK(FindGame("", w.base / "bin") == w.game);  // the program in <game>/bin
    CHECK_FALSE(FindGame("", w.base / "a" / "b"));
    CHECK_FALSE(FindGame(CoopMods::ToUtf8(w.base / "elsewhere"), w.base));  // a wrong setting is not passed over
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    REQUIRE(loader.Set(kFolder, "seed", "KIT1"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    REQUIRE(w.runs.size() == 2);
    CHECK(w.runs[1].find(L"romfs") != std::wstring::npos);  // the kit's game files, passed to ootrr build
    CHECK(On(loader, "randomizer-KIT1"));
}

namespace {
// LONGSHOT_PROFILE for one test (put back after)
struct ProfileEnvR {
    std::string before;
    bool had = false;
    explicit ProfileEnvR(const char* value) {
        if (const char* b = std::getenv(CoopProfileMods::kProfileEnv)) {
            had = true;
            before = b;
        }
        Set(value);
    }
    ~ProfileEnvR() { Set(had ? before.c_str() : nullptr); }
    static void Set(const char* value) {
#ifdef _WIN32
        _putenv_s(CoopProfileMods::kProfileEnv, value != nullptr ? value : "");
#else
        if (value != nullptr) setenv(CoopProfileMods::kProfileEnv, value, 1); else unsetenv(CoopProfileMods::kProfileEnv);
#endif
    }
};
}  // namespace

TEST_CASE("rando: Longshot 4 finds OOTRR in Squadala home's tools/ootrr after the game folder's (design-v4-kit-mods P2)") {
    World w;
    const fs::path sq = w.base / "Squadala";
    // v3 (no Squadala home): the game folder's, else the control folder's; Squadala home is not looked at.
    Put(sq / "tools" / "ootrr" / OotrrName(), "MZ");
    CHECK_FALSE(FindOotrr("", w.base, w.mods));
    // v4: Squadala home's
    CHECK(FindOotrr("", w.base, w.mods, sq) == sq / "tools" / "ootrr" / OotrrName());
    // before the control folder's
    Put(w.mods / kFolder / OotrrName(), "MZ");
    CHECK(FindOotrr("", w.base, w.mods, sq) == sq / "tools" / "ootrr" / OotrrName());
    // after the game folder's
    Put(w.base / "tools" / "ootrr" / OotrrName(), "MZ");
    CHECK(FindOotrr("", w.base, w.mods, sq) == w.base / "tools" / "ootrr" / OotrrName());
    // a setting still wins and is not passed over
    CHECK_FALSE(FindOotrr(CoopMods::ToUtf8(w.base / "nowhere.exe"), w.base, w.mods, sq));
    // v4 missing text: the v4 start's status file and words (no Update.bat)
    std::string text = OotrrMissingText(w.base, sq);
    CHECK(text.find("in Squadala's folder") != std::string::npos);
    CHECK(text.find("Start Squadala.bat") != std::string::npos);
    CHECK(text.find("Update.bat") == std::string::npos);
    Put(sq / "tools" / kOotrrStatusFile, "failed v0.7.3: the download failed\n");
    CHECK(OotrrMissingText(w.base, sq).find("the kit's last setup failed v0.7.3: the download failed") != std::string::npos);
    CHECK(OotrrMissingText(w.base).find("beside the game") != std::string::npos);   // (v3 unchanged)
}

TEST_CASE("rando: Longshot 4 reads the puppet pack from <profile>/mods/coop-puppet, v3 from contents/... (P2)") {
    World w;
    const fs::path rsdb = fs::path("romfs") / "RSDB" / "ActorInfo.Product.rstbl.byml.zs";
    Put(w.mods / "coop-puppet" / rsdb, "game rows + CoopPuppet rows");
    {
        ProfileEnvR v3(nullptr);
        CHECK(PackActorTables(w.mods).empty());   // (v3: the pack is under contents/0400486024DEC000)
    }
    {
        ProfileEnvR v4(CoopMods::ToUtf8(w.base).c_str());
        CHECK(PackActorTables(w.mods) == std::vector<std::string>{"ActorInfo.Product.rstbl.byml.zs"});
        // the pack's own row is not "another mod's" table: the v4 row name "coop-puppet" is the pack
        // (v4 always reads the list: the game's indexing order is given; the pack is a row of its own there)
        const std::vector<CoopMods::Row> rows;
        const std::vector<std::string> indexed{"coop-puppet"};
        CHECK_FALSE(OutsideActorRows(w.mods, rows, &indexed));
        Put(w.mods / "other" / rsdb, "other rows");
        const std::vector<std::string> both{"coop-puppet", "other"};
        const auto outside = OutsideActorRows(w.mods, rows, &both);
        REQUIRE(outside);
        CHECK(outside->first == "other");
    }
}

TEST_CASE("rando: a missing OOTRR names the kit's last setup failure and Update.bat") {
    World w;
    // No status file (a kit before 0.11.6, or never set up): the plain text, pointing at Update.bat.
    std::string text = OotrrMissingText(w.base);
    CHECK(text.find("is not in tools/ootrr") != std::string::npos);
    CHECK(text.find("Update.bat") != std::string::npos);
    // The kit wrote why its last setup failed (Velvet 2026-11-19: an antivirus took ootrr.exe): said in the tab.
    Put(w.base / "tools" / kOotrrStatusFile, "failed v0.7.3: ootrr.exe was removed right after it was unpacked (an antivirus took it)\r\n");
    text = OotrrMissingText(w.base);
    CHECK(text.find("the kit's last setup failed v0.7.3: ootrr.exe was removed") != std::string::npos);
    CHECK(text.find("\r") == std::string::npos);
    CHECK(text.find("Update.bat") != std::string::npos);
    // "ok": the setup worked and the program went later: the plain text again.
    Put(w.base / "tools" / kOotrrStatusFile, "ok v0.7.3\n");
    CHECK(OotrrMissingText(w.base).find("is not in tools/ootrr") != std::string::npos);
    // A long or damaged file is cut.
    Put(w.base / "tools" / kOotrrStatusFile, "failed " + std::string(5000, 'x'));
    CHECK(OotrrMissingText(w.base).size() < 600);
}

TEST_CASE("rando: without the kit's OOTRR or game files it says what to do") {
    if (std::getenv("OOT_ROMFS") != nullptr) return;
    World w;
    fs::remove_all(w.game);
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    CHECK(rando.Status().find("run Update.bat") != std::string::npos);
    Put(w.base / "tools" / "ootrr" / OotrrName(), "MZ");
    REQUIRE(loader.Set(kFolder, "seed", "NOGAME"));
    rando.Wait();
    CHECK(rando.Status().find("build the kit's game again") != std::string::npos);
    CHECK(w.runs.empty());
}

TEST_CASE("rando: game files of another version than 1.1.1 say what to do") {
    CHECK(BuildFailureHint("error: the game folder has no Pack/Actor/X.pack.zs").find("not version 1.1.1") !=
          std::string::npos);
    CHECK(BuildFailureHint("something else").empty());
    CHECK(OotrrSaid("") == "it printed nothing");
    CHECK(OotrrSaid("Loading\r\nTraceback (most recent call last):\n  File \"/tmp/x/a.py\", line 1\nKeyError: 'x'\n\n") ==
          "Traceback (most recent call last): ... KeyError: 'x'");
    CHECK(OotrrSaid("error: cannot open '/run/media/deck/My Card/games/a.pack' (denied)") ==
          "error: cannot open '<path>/a.pack' (denied)");
    CHECK(OotrrSaid("cannot read D:\\Stuff\\seed.bin and/or x") == "cannot read <path>/seed.bin and/or x");
    CHECK(OotrrSaid("cannot open C:\\Users\\John Smith\\a.bin") == "cannot open <path>/a.bin");
    CHECK(OotrrSaid("no space left in /home/john") == "no space left in <path>/<user>");
    CHECK(OotrrSaid("thread 'main' panicked at src/a.rs:1:2:\nindex out of bounds\nnote: run with `RUST_BACKTRACE=1`") ==
          "thread 'main' panicked at src/a.rs:1:2: ... index out of bounds");
    CHECK(OotrrSaid(std::string(500, 'a') + " error\n" + std::string(500, 'b')).size() <= 200);
    // OOTRR 0.8.2 (owner 11-29): a seed with Silver Rupee shuffle is made, but its build fails.
    CHECK(BuildFailureHint("error: chest 'IC Push Block' Silver Rupee not found in the scenes") == kSilverRupeesLine);
    World w;
    w.fail_at = 1;
    w.fail_output = "error: the game folder has no System/Resource/ResourceSizeTable.Product.112.rsizetable.zs\n";
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    w.Settings(loader);
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    CHECK(rando.Status().find("not version 1.1.1") != std::string::npos);
}

TEST_CASE("rando: a Settings string with Silver Rupee shuffle is refused before the build (owner 11-29)") {
    CHECK(SeedSilverRupees("{\"placements\": {\"BotW Basement Silver Rupee Ladders Top\": \"Silver Rupee (Bottom of the Well "
                           "Basement)\"}}"));
    // The chests named after silver rupees are in every seed: not the shuffle.
    CHECK_FALSE(SeedSilverRupees("{\"placements\": {\"Shadow Temple Early Silver Rupee Chest\": \"Bombs (5)\", "
                                 "\"Gerudo Training Ground Underwater Silver Rupee Chest\": \"Rupee (1)\"}}"));
    CHECK_FALSE(SeedSilverRupees(""));
    World w;
    w.silver = true;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    w.Settings(loader);
    REQUIRE(loader.Set(kFolder, "settings", "OOTRR1-SILVERON"));
    REQUIRE(loader.Set(kFolder, "seed", "SILV1"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    REQUIRE(w.runs.size() == 1);  // generate only: no build that cannot work
    CHECK(w.runs[0].find(L"generate") != std::wstring::npos);
    CHECK(rando.Status().find("Silver Rupee shuffle (shuffle_silver_rupees) is on") != std::string::npos);
    CHECK(rando.Status().find("turn Silver Rupee shuffle off") != std::string::npos);
    for (fs::directory_iterator d(w.mods), e; d != e; ++d) {
        CHECK(d->path().filename().string().rfind("randomizer-SILV1", 0) != 0);
    }
}

TEST_CASE("rando: a Triforce Hunt that ends without Ganon is refused in co-op only") {
    const std::string alone = "OOTRR1-EAAQDVJH";            // triforce_hunt
    const std::string ganon = "OOTRR1-EAAQDNABAEA45QA";     // ... and triforce_hunt_ganon
    CHECK(HuntAlone(alone));
    CHECK_FALSE(HuntAlone(ganon));
    CHECK_FALSE(HuntAlone("OOTRR1-AQAQFTD4"));   // a seed without the hunt
    CHECK_FALSE(HuntAlone(""));
    World w;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    std::atomic<bool> connected{true};
    auto hooks = w.Hooks();
    hooks.in_coop = [&] { return connected.load(); };
    Rando rando(loader, hooks);
    rando.Start();
    w.Settings(loader);
    REQUIRE(loader.Set(kFolder, "settings", alone));
    REQUIRE(loader.Set(kFolder, "seed", "HUNT1"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    REQUIRE(w.runs.size() == 1);   // generate only
    CHECK(rando.Status().find("Also requires beating Ganon") != std::string::npos);
    connected = false;   // left: the same seed is made
    rando.Recheck();
    rando.Wait();
    REQUIRE(w.runs.size() == 3);
    CHECK(w.runs[2].find(L"build") != std::wstring::npos);
    connected = true;    // the hunt with Ganon is made in co-op
    REQUIRE(loader.Set(kFolder, "settings", ganon));
    rando.Wait();
    CHECK(w.runs.size() == 5);
}

TEST_CASE("rando: the line a guest sends fits a chat line") {
    CHECK(TellLine("x").rfind("[randomizer] ", 0) == 0);
    const std::string long_line = TellLine(std::string(150, 'a') + "\xC3\xA9\xC3\xA9\xC3\xA9" + std::string(100, 'b'));
    CHECK(long_line.size() <= kTellChars);
    CHECK((static_cast<unsigned char>(long_line.back()) & 0xC0) != 0xC0);  // no half character at the end
}

TEST_CASE("rando: a guest that cannot build the host's seed tells the others, once") {
    World w;  // no OOTRR set and none in the kit's place
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    std::mutex told_mutex;
    std::vector<std::string> told;
    bool connected = false;
    auto hooks = w.Hooks();
    hooks.tell_others = [&](const std::string& line) {
        const std::lock_guard lock(told_mutex);
        if (!connected) return false;
        told.push_back(line);
        return true;
    };
    Rando rando(loader, hooks);
    rando.Start();
    REQUIRE(loader.Set(kFolder, "game_folder", CoopMods::ToUtf8(w.game)));
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "HOST9"}});
    rando.Wait();
    CHECK(w.runs.empty());
    {
        // loud in this game's own chat, with what to do (#59)
        const auto chat = rando.TakeLines();
        CHECK(std::count_if(chat.begin(), chat.end(), [](const std::string& l) {
                  return l.rfind("Randomizer: NO SEED - you play the BASE GAME, not the host's seed HOST9", 0) == 0 &&
                         l.find("OOTRR") != std::string::npos && l.find("To fix: start the game again") != std::string::npos;
              }) == 1);
    }
    {
        const std::lock_guard lock(told_mutex);
        CHECK(told.empty());  // not connected: kept
        connected = true;
    }
    rando.Recheck();
    rando.Wait();
    rando.Recheck();
    rando.Wait();
    const std::lock_guard lock(told_mutex);
    REQUIRE(told.size() == 1);
    CHECK(told[0].rfind("[randomizer] I play without the host's seed: OOTRR", 0) == 0);
    CHECK(told[0].size() <= kTellChars);
}

TEST_CASE("rando: a host or a player alone whose build fails tells nobody") {
    World w;
    int told = 0;
    auto hooks = w.Hooks();
    hooks.tell_others = [&](const std::string&) {
        ++told;
        return true;
    };
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, hooks);
    rando.Start();
    REQUIRE(loader.Set(kFolder, "ootrr", CoopMods::ToUtf8(w.base / "missing.exe")));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    rando.Recheck();
    rando.Wait();
    CHECK(told == 0);
}

namespace {
// A guest's told lines, with a switch for being connected.
struct Told {
    std::mutex mutex;
    std::vector<std::string> lines;
    bool connected = true;
    std::function<bool(const std::string&)> Hook() {
        return [this](const std::string& line) {
            const std::lock_guard lock(mutex);
            if (!connected) return false;
            lines.push_back(line);
            return true;
        };
    }
    std::vector<std::string> Get() {
        const std::lock_guard lock(mutex);
        return lines;
    }
};

bool HasPath(const std::string& line) {
    return line.find(":/") != std::string::npos || line.find(":\\") != std::string::npos ||
           line.find('/') != std::string::npos || line.find('\\') != std::string::npos;
}
}  // namespace

TEST_CASE("rando: the line a guest tells the others never holds a local path or setting") {
    World w;
    Told told;
    auto hooks = w.Hooks();
    hooks.tell_others = told.Hook();
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, hooks);
    rando.Start();
    // a setting naming a folder with the player's user name in it
    REQUIRE(loader.Set(kFolder, "ootrr", "C:/Users/SecretName/ootrr.exe"));
    REQUIRE(loader.Set(kFolder, "game_folder", CoopMods::ToUtf8(w.game)));
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "HOSTP1"}});
    rando.Wait();
    CHECK(rando.Status().find("SecretName") != std::string::npos);  // said here, in the tab
    // a failed build, whose local line names OOTRR's log in the mods folder
    REQUIRE(loader.Set(kFolder, "ootrr", CoopMods::ToUtf8(w.ootrr)));
    w.fail_at = 1;
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "HOSTP2"}});
    rando.Wait();
    // (the tab names the file plainly; its full path is in this game's chat, once)
    CHECK(rando.Status().find(std::string("see ") + kLogFile + " in the game's mods folder, " + kFolder) != std::string::npos);
    const auto chat = rando.TakeLines();
    CHECK(std::count_if(chat.begin(), chat.end(), [&](const std::string& l) {
              return l.find(ChatSafe(CoopMods::ToUtf8(w.mods / kFolder / kLogFile), 400)) != std::string::npos;
          }) == 1);
    const auto lines = told.Get();
    REQUIRE(lines.size() == 2);
    CHECK(lines[0] == "[randomizer] I play without the host's seed: OOTRR not found");
    CHECK(lines[1] == "[randomizer] I play without the host's seed: OOTRR could not build the seed (exit 3)");
    for (const std::string& l : lines) {
        CHECK_MESSAGE(!HasPath(l), l);
        CHECK(l.find("SecretName") == std::string::npos);
    }
}

TEST_CASE("rando: a line not sent yet is dropped when the host's seed changes or the host goes") {
    World w;  // no OOTRR set and none in the kit's place
    Told told;
    told.connected = false;
    auto hooks = w.Hooks();
    hooks.tell_others = told.Hook();
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, hooks);
    rando.Start();
    REQUIRE(loader.Set(kFolder, "game_folder", CoopMods::ToUtf8(w.game)));
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "OLD1"}});
    rando.Wait();
    // OOTRR comes, the host picks another seed: built fine, so the old line is not true any more
    REQUIRE(loader.Set(kFolder, "ootrr", CoopMods::ToUtf8(w.ootrr)));
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "NEW2"}});
    rando.Wait();
    CHECK(On(loader, "randomizer-NEW2"));
    {
        const std::lock_guard lock(told.mutex);
        told.connected = true;
    }
    rando.Recheck();
    rando.Wait();
    CHECK(told.Get().empty());
    // failed again while not connected, then the host goes: nothing is sent later
    {
        const std::lock_guard lock(told.mutex);
        told.connected = false;
    }
    REQUIRE(loader.Set(kFolder, "ootrr", CoopMods::ToUtf8(w.base / "gone.exe")));
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "LATE3"}});
    rando.Wait();
    loader.SetHostValues(std::nullopt);
    rando.Recheck();
    rando.Wait();
    {
        const std::lock_guard lock(told.mutex);
        told.connected = true;
    }
    rando.Recheck();
    rando.Wait();
    CHECK(told.Get().empty());
}

TEST_CASE("rando: OOTRR's last lines for the log, and the tab's plain file name") {
    using CoopRando::LastLines;
    CHECK(LastLines("", 10).empty());
    CHECK(LastLines("a\r\n\r\nb\n  \nc", 10) == std::vector<std::string>{"a", "b", "c"});
    CHECK(LastLines("1\n2\n3\n4\n", 2) == std::vector<std::string>{"3", "4"});
    const std::string line = CoopRando::SeeLogLine("OOTRR could not make the seed (exit 1)");
    CHECK(line.find("last-build.txt") != std::string::npos);
    CHECK(line.find("oot-remake-randomizer") != std::string::npos);
    CHECK_FALSE(HasPath(line));
}

TEST_CASE("rando: OOTRR's own error lines for the chat (#16)") {
    using CoopRando::ErrorLines;
    const std::string out = "reading settings\nThis build cannot apply these settings yet: bridge is dungeons\nError: 2\n"
                            "x\ny\nz\nfailed\nfailed again\nerror 6\n";
    const auto e = ErrorLines(out, 5);
    REQUIRE(e.size() == 5);
    CHECK(e[0] == "This build cannot apply these settings yet: bridge is dungeons");
    CHECK(e[4] == "error 6");
    CHECK(ErrorLines("one\ntwo\n", 5) == std::vector<std::string>{"one", "two"});  // nothing error-like: the last lines
}

namespace {
std::vector<std::string> PresetChoices(const CoopMods::Loader& loader) {
    std::vector<std::string> out;
    for (const CoopMods::SettingRow& s : loader.Settings(kFolder)) {
        if (s.setting.key == "preset") {
            for (const auto& c : s.setting.choices) out.push_back(c.first);
        }
    }
    return out;
}
std::size_t Generates(const World& w, const char* preset) {
    std::size_t n = 0;
    const char* own = OwnPresetString(preset);  // the kit's own presets are given to OOTRR as their settings string
    if (*own) preset = own;
    const std::wstring want = L"generate " + std::wstring(preset, preset + std::strlen(preset)) + L" ";
    for (const auto& r : w.runs) n += r.find(want) != std::wstring::npos ? 1 : 0;
    return n;
}
}  // namespace

TEST_CASE("rando: only the presets this OOTRR can make are offered, a bad one goes back to default (#16)") {
    World w;
    w.probe = true;
    w.bad_presets = {"full_shuffle"};
    {
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        w.Settings(loader);
        REQUIRE(loader.Set(kFolder, "preset", "full_shuffle"));
        REQUIRE(loader.Set(kFolder, "seed", "PRE1"));
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        for (const char* p : kPresets) CHECK(Generates(w, p) >= 1);  // each tried once
        CHECK(loader.Value(kId, "preset") == "default");
        const auto choices = PresetChoices(loader);
        CHECK(std::find(choices.begin(), choices.end(), "full_shuffle") == choices.end());
        CHECK(std::find(choices.begin(), choices.end(), "keysanity") != choices.end());
        CHECK(Get(w.mods / kFolder / kPresetsFile).find("full_shuffle bad") != std::string::npos);
        const auto chat = rando.TakeLines();
        CHECK(std::find(chat.begin(), chat.end(),
                        "Randomizer Settings full_shuffle are not in this OOTRR yet: back to default.") != chat.end());
        CHECK(On(loader, "randomizer-PRE1"));  // built with default
    }
    // The next run of the game, the same OOTRR: not tried again.
    const std::size_t before = w.runs.size();
    {
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        // Start's manifest rewrite (the names in the player's language) keeps the refused one out.
        const auto choices = PresetChoices(loader);
        CHECK(std::find(choices.begin(), choices.end(), "full_shuffle") == choices.end());
        CHECK(std::find(choices.begin(), choices.end(), "keysanity") != choices.end());
        CHECK(Get(w.mods / kFolder / CoopMods::kManifestFile).find("\"name_zh-Hans\"") != std::string::npos);
        REQUIRE(loader.Set(kFolder, "seed", "PRE2"));
        rando.Wait();
        CHECK(w.runs.size() == before + 2);  // generate and build only
    }
    // Another OOTRR (a kit update): tried again.
    Put(w.ootrr, "MZ new");
    const std::size_t before2 = w.runs.size();
    {
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        REQUIRE(loader.Set(kFolder, "seed", "PRE3"));
        rando.Wait();
        CHECK(w.runs.size() == before2 + std::size(kPresets) + 2);
    }
}

TEST_CASE("rando: the kit's own open presets are OOTRR1- strings given to generate (rows 250/255)") {
    for (const char* p : {"open", "open_fast", "full_open", "dungeons_hard"}) {
        const std::string s = OwnPresetString(p);
        CHECK(IsSettingsString(s));
        const auto args = GenerateArgs(p, "abc", "seed.ootrr", "");
        REQUIRE(args.size() >= 2);
        CHECK(args[1] == s);
        const std::string folder = FolderFor("abc", p);
        CHECK(folder.rfind(std::string("randomizer-abc-") + p + "-", 0) == 0);
        CHECK(folder.size() == std::string("randomizer-abc-").size() + std::string(p).size() + 9);
        CHECK(folder != FolderFor("abc", "default"));
    }
    // Row 53: the folder carries the string's hash, so a string changed under the same name is another folder (the
    // seed built before is not taken for the new world), and the two presets never share one.
    CHECK(FolderFor("abc", "open") != FolderFor("abc", "open_fast"));
    CHECK(FolderFor("abc", "open") == FolderFor("abc", "open"));
    CHECK(FolderFor("abc", "open") != "randomizer-abc-open");      // the 0.11.x folder is not reused
    CHECK(FolderFor("abc", "open_fast") != "randomizer-abc-open_fast");
    CHECK(FolderFor("abc", "keysanity") == "randomizer-abc-keysanity");  // OOTRR's own presets keep their name
    CHECK(std::string(OwnPresetString("easy")).empty());
    CHECK(GenerateArgs("easy", "abc", "seed.ootrr", "")[1] == "easy");
    CHECK(ManifestText().find("\"value\": \"open\"") != std::string::npos);
    // full_open (owner 11-29): offered as "Full shuffle (all open)", with no zh name of its own (we add none).
    CHECK(FolderFor("abc", "full_open") != FolderFor("abc", "open"));
    CHECK(ManifestText().find("{\"value\": \"full_open\", \"name\": \"Full shuffle (all open)\"}") != std::string::npos);
    // dungeons_hard (row 498, owner 12-04): offered as "Shuffled dungeons (hard)", no zh name of its own either.
    CHECK(FolderFor("abc", "dungeons_hard") != FolderFor("abc", "full_open"));
    CHECK(ManifestText().find("{\"value\": \"dungeons_hard\", \"name\": \"Shuffled dungeons (hard)\"}") != std::string::npos);
}

TEST_CASE("rando: a kit preset's seed built before 0.12.0 is made again under its string's folder (row 53)") {
    // 0.11.x named it "randomizer-<seed>-open" (no hash): its world may be another string's (open_fast's changed in
    // 0.12.0), so it is never taken; the seed is built under the new name and the old folder is only switched off.
    const std::string now = FolderFor("AB12", "open_fast");
    {
        const std::vector<Built> built{{"randomizer-AB12-open_fast", "AB12", "open_fast", "", true, ""}};
        const Plan p = Decide({true, "AB12", "open_fast"}, built, {RowNamed("randomizer-AB12-open_fast", true)});
        CHECK(p.what == Plan::Do::build);
        CHECK(p.folder == now);
    }
    {   // built again: the new one on, the old one off (it stays on disk)
        const std::vector<Built> built{{"randomizer-AB12-open_fast", "AB12", "open_fast", "", true, ""}, {now, "AB12", "open_fast", "", true, ""}};
        const Plan p = Decide({true, "AB12", "open_fast"}, built,
                              {RowNamed("randomizer-AB12-open_fast", true), RowNamed(now, false)});
        CHECK(p.what == Plan::Do::use);
        CHECK(p.on == std::vector<std::string>{now});
        CHECK(p.off == std::vector<std::string>{"randomizer-AB12-open_fast"});
    }
}

TEST_CASE("rando: the preset cache's text") {
    PresetCache c{"12-34", {{"default", true}, {"full_shuffle", false}}};
    const PresetCache back = ReadPresetCache(PresetCacheText(c));
    CHECK(back.key == "12-34");
    CHECK(back.ok == c.ok);
    CHECK(ReadPresetCache("").key.empty());
}

TEST_CASE("rando: chat lines mask the user's folder and are cut") {
    using CoopRando::ChatSafe;
    CHECK(ChatSafe(R"(see C:\Users\SecretName\Desktop\kit\last-build.txt)") == R"(see C:\Users\<user>\Desktop\kit\last-build.txt)");
    CHECK(ChatSafe("at C:/users/Secret Name/x") == "at C:/users/<user>/x");  // (a name with a space: all of it)
    CHECK(ChatSafe("/home/deck/kit/data/game") == "/home/<user>/kit/data/game");
    CHECK(ChatSafe("users and homes are words") == "users and homes are words");
    const std::string cut = ChatSafe(std::string(150, 'a'));
    CHECK(cut == std::string(97, 'a') + "...");  // ("..." counts toward the 100)
    // A masked profile folder can make a line longer than it was: still at most the limit, "..." included.
    const std::string masked = ChatSafe(R"(C:\Users\a\)" + std::string(200, 'b'), kTellChars);
    CHECK(masked.size() <= kTellChars);
    CHECK(masked.find("<user>") != std::string::npos);
    CHECK(ChatSafe(std::string(10, 'a'), 2).size() <= 2);
    // (cut before a whole UTF-8 character: the e-acute's two bytes sit across the cut, so neither is kept)
    CHECK(ChatSafe(std::string(95, 'a') + "\xC3\xA9" + std::string(50, 'b'), 99) == std::string(95, 'a') + "...");
}

TEST_CASE("rando: a preset whose try was stopped is offered, not cached, and tried again at the next start (#16)") {
    World w;
    w.probe = true;
    w.stopped_presets = {"keysanity"};
    w.bad_presets = {"full_shuffle"};
    {
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        w.Settings(loader);
        REQUIRE(loader.Set(kFolder, "seed", "STOP1"));
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        const auto choices = PresetChoices(loader);
        CHECK(std::find(choices.begin(), choices.end(), "keysanity") != choices.end());  // not known: offered
        CHECK(std::find(choices.begin(), choices.end(), "full_shuffle") == choices.end());
        const std::string cache = Get(w.mods / kFolder / kPresetsFile);
        CHECK(cache.find("keysanity") == std::string::npos);
        CHECK(cache.find("full_shuffle bad") != std::string::npos);
        CHECK(Generates(w, "keysanity") == 1);
        REQUIRE(loader.Set(kFolder, "seed", "STOP2"));  // a second build in this run: not tried again
        rando.Wait();
        CHECK(Generates(w, "keysanity") == 1);
    }
    // The next start: only keysanity is tried again; now it works and is cached.
    w.stopped_presets.clear();
    const std::size_t shuffles = Generates(w, "full_shuffle");
    {
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        REQUIRE(loader.Set(kFolder, "seed", "STOP3"));
        rando.Wait();
        CHECK(Generates(w, "keysanity") == 2);
        CHECK(Generates(w, "full_shuffle") == shuffles);  // known bad: not tried again
        CHECK(Get(w.mods / kFolder / kPresetsFile).find("keysanity ok") != std::string::npos);
    }
}

TEST_CASE("rando: only a real refusal counts as a bad preset") {
    CHECK(PresetRefused(1, "error: This build cannot apply these settings yet: bridge is dungeons"));
    CHECK_FALSE(PresetRefused(1, " \r\n"));      // said nothing
    CHECK_FALSE(PresetRefused(kStopped, "half"));   // the game's close
    CHECK_FALSE(PresetRefused(kTimedOut, "half"));  // a timeout
    CHECK_FALSE(PresetRefused(-1, ""));            // did not start
    CHECK_FALSE(PresetRefused(0, "fine"));
}

TEST_CASE("rando: a run's exit says a timeout with its limit, apart from the game's close") {
    CHECK(ExitText(kTimedOut) == "ran longer than 10 minutes");
    CHECK(ExitText(kTimedOut, kProbeLimit) == "ran longer than 90 s");
    CHECK(ExitText(kStopped) == "ended by the game's close");
    CHECK(ExitText(3) == "exit 3");
    CHECK(ExitText(-1) == "did not start");
}

namespace {
bool AnyHas(const std::vector<std::string>& lines, std::string_view word) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(word) != std::string::npos; });
}
}  // namespace

TEST_CASE("rando: a build ended by the game's close is no failure, and the next start makes the seed") {
    for (const int at : {0, 1}) {  // the generate, the build
        CAPTURE(at);
        World w;
        w.stop_at = at;
        std::vector<std::string> log;
        std::mutex log_mutex;
        std::string folder;
        {
            CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
            loader.Start();
            auto hooks = w.Hooks();
            hooks.log = [&](const std::string& l) {
                const std::lock_guard lock(log_mutex);
                log.push_back(l);
            };
            Rando rando(loader, hooks);
            rando.Start();
            w.Settings(loader);
            REQUIRE(loader.Set(kFolder, "on", "1"));
            rando.Wait();
            folder = FolderFor(loader.Value(kId, "seed"), "default");
            CHECK(w.runs.size() == static_cast<std::size_t>(at + 1));
            CHECK(rando.Status().find("ended by the game's close") != std::string::npos);
            const auto chat = rando.TakeLines();
            CHECK_FALSE(AnyHas(chat, "could not"));
            CHECK_FALSE(AnyHas(chat, "plays without it"));
            CHECK_FALSE(fs::exists(w.mods / folder));
            CHECK_FALSE(fs::exists(w.mods / kFolder / "_seed-build"));
            REQUIRE(loader.Set(kFolder, "seed", "OTHER1"));  // closing: nothing more is built in this run
            rando.Wait();
            CHECK(w.runs.size() == static_cast<std::size_t>(at + 1));
        }
        {
            const std::lock_guard lock(log_mutex);
            for (const std::string& l : log) {
                CHECK_MESSAGE(l.find("could not") == std::string::npos, l);  // (no problem filter word)
                CHECK_MESSAGE(l.find("fail") == std::string::npos, l);
            }
        }
        // The next start: the same settings build the seed.
        w.stop_at = -1;
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        REQUIRE(loader.Set(kFolder, "on", "0"));  // (a setting's change runs the check, as the game's start does)
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        const std::string seed = loader.Value(kId, "seed");
        CHECK(fs::is_regular_file(w.mods / FolderFor(seed, "default") / kSeedFile));
    }
}

TEST_CASE("rando: a guest's build of the host's seed ended by the game's close tells the others nothing") {
    World w;
    Told told;
    auto hooks = w.Hooks();
    hooks.tell_others = told.Hook();
    w.stop_at = 1;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, hooks);
    rando.Start();
    w.Settings(loader);
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "HOSTS1"}});
    rando.Wait();
    CHECK(w.runs.size() == 2);
    CHECK(told.Get().empty());
    const auto chat = rando.TakeLines();
    CHECK_FALSE(AnyHas(chat, "without the host's seed"));
    CHECK_FALSE(AnyHas(chat, "could not"));
}

TEST_CASE("rando: the presets' try ended by the game's close starts no generate and is no failure") {
    World w;
    w.probe = true;
    w.stop_at = 0;  // the first preset's try
    {
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        w.Settings(loader);
        REQUIRE(loader.Set(kFolder, "seed", "PROBE1"));
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        CHECK(w.runs.size() == 1);  // no generate of the seed at the close
        CHECK(rando.Status().find("ended by the game's close") != std::string::npos);
        const auto chat = rando.TakeLines();
        CHECK_FALSE(AnyHas(chat, "could not"));
        CHECK_FALSE(AnyHas(chat, "plays without it"));
        CHECK_FALSE(fs::exists(w.mods / FolderFor("PROBE1", "default")));
    }
    // The next start: the presets are tried and the seed is made.
    w.stop_at = -1;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    REQUIRE(loader.Set(kFolder, "on", "0"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    CHECK(fs::is_regular_file(w.mods / FolderFor("PROBE1", "default") / kSeedFile));
}

TEST_CASE("rando: a build over its time limit fails and says the limit") {
    World w;
    w.timeout_at = 1;
    Told told;
    auto hooks = w.Hooks();
    hooks.tell_others = told.Hook();
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, hooks);
    rando.Start();
    w.Settings(loader);
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "HOSTT1"}});
    rando.Wait();
    CHECK(rando.Status().find("OOTRR could not build the seed (ran longer than 10 minutes)") != std::string::npos);
    const auto lines = told.Get();
    REQUIRE(lines.size() == 1);
    CHECK(lines[0] == "[randomizer] I play without the host's seed: OOTRR could not build the seed (ran longer than 10 minutes)");
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "HOSTT1"}});
    rando.Wait();
    CHECK(w.runs.size() == 2);  // remembered as failed: not built again in a loop
}

TEST_CASE("rando: OOTRR's output is read from its end, at most the cap") {
    World w;
    const fs::path f = w.base / "big.txt";
    Put(f, std::string(100, 'a') + "THE END");
    CHECK(ReadTail(f, 7) == "THE END");
    CHECK(ReadTail(f, 1000).size() == 107);
    CHECK(ReadTail(w.base / "none.txt", 10).empty());
}

TEST_CASE("rando: chat lines have no control characters") {
    CHECK(CoopRando::ChatSafe("a\tb\x1b[31mc\x7f") == "a b [31mc ");
}

namespace {
const fs::path kTable = fs::path("romfs") / "System" / "Resource" / "T.rsizetable.zs";

// This run's hookshot.exe started with `seed` (process `pid` indexed it).
void PlaysSeed(const World& w, const std::string& seed, int pid) {
    char line[400];
    hos_coop_mods_applied_head(line, sizeof line, pid);
    std::string text = line;
    hos_coop_mods_applied_row(line, sizeof line, seed.c_str(), 1);
    text += line;
    Put(w.mods / HOS_COOP_MODS_APPLIED_FILE, text);
}

std::size_t Count(const std::vector<std::string>& lines, const std::string& line) {
    return static_cast<std::size_t>(std::count(lines.begin(), lines.end(), line));
}
}  // namespace

TEST_CASE("rando: a built seed is made again when the other mods' size tables are not the ones it was built beside") {
    Plan p;
    const Want want{true, "S1", "default"};
    const std::vector<CoopMods::Row> rows{RowNamed("randomizer-S1", true)};
    const std::vector<Built> built{{"randomizer-S1", "S1", "default", "coop-tables 1\nx 1 0\n", true, ""}};
    p = Decide(want, built, rows, std::string("coop-tables 1\nx 1 0\n"));
    CHECK(p.what == Plan::Do::nothing);
    p = Decide(want, built, rows, std::string("coop-tables 1\nx 2 5\n"));
    CHECK(p.what == Plan::Do::refresh);
    CHECK(p.folder == "randomizer-S1");
    p = Decide(want, {{"randomizer-S1", "S1", "default", "", true, ""}}, rows, std::string("coop-tables 1\n"));
    CHECK(p.what == Plan::Do::refresh);  // built before the stamp: once more
    p = Decide(want, {{"randomizer-S1", "S1", "default", "", true, ""}}, rows);
    CHECK(p.what == Plan::Do::nothing);  // (not compared)
}

TEST_CASE("rando: the size tables' stamp changes with a table's bytes and leaves out seeds and switched-off mods") {
    World w;
    Put(w.mods / "contents" / "0400486024DEC000" / "coop-puppet" / kTable, "puppet");
    Put(w.mods / "randomizer-old" / kTable, "seed");
    Put(w.mods / "_off" / kTable, "off");
    const std::vector<CoopMods::Row> rows;
    const auto tables = OtherSizeTables(w.mods, rows);
    REQUIRE(tables.size() == 1);
    const std::string a = TablesStamp(w.mods, tables);
    CHECK(a.rfind("coop-tables 1\ncontents/0400486024DEC000/coop-puppet/romfs/System/Resource/T.rsizetable.zs 6 ", 0) ==
          0);
    CHECK(TablesStamp(w.mods, OtherSizeTables(w.mods, rows)) == a);
    Put(w.mods / "contents" / "0400486024DEC000" / "coop-puppet" / kTable, "puppeT");
    CHECK(TablesStamp(w.mods, OtherSizeTables(w.mods, rows)) != a);
    CHECK(TablesStamp(w.mods, {}) == "coop-tables 1\n");
}

TEST_CASE("rando: a puppet pack made after the seed: the seed's size table is made again, a restart is asked for") {
    // (player report 0.11.0: the other players invisible with the randomizer on, seen with it off: the game reads
    // only the seed's size table, built before the pack, so the puppets' files have no sizes)
    World w;
    {   // Run 1: the seed is built while there is no pack yet.
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        w.Settings(loader);
        REQUIRE(loader.Set(kFolder, "seed", "PACK1"));
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        REQUIRE(w.runs.size() == 2);
        CHECK(Get(w.mods / "randomizer-PACK1" / kTable) == "game");
        CHECK(fs::is_regular_file(w.mods / "randomizer-PACK1" / kTablesFile));
    }
    // The kit makes the puppet pack; run 2 plays the seed.
    Put(w.mods / "contents" / "0400486024DEC000" / "coop-puppet" / kTable, "puppet");
    Put(w.mods / "randomizer-PACK1" / "romfs" / "System" / "a.bin", "the seed as played");
    PlaysSeed(w, "randomizer-PACK1", 2);
    {
        CoopMods::Loader loader(w.mods, {nullptr, 2, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        REQUIRE(w.runs.size() == 4);  // generate + build again
        CHECK(Get(w.mods / "randomizer-PACK1" / kTable) == "game+puppet");
        CHECK(Get(w.mods / "randomizer-PACK1" / "romfs" / "System" / "a.bin") == "the seed as played");  // only the table
        CHECK(fs::is_regular_file(w.mods / "randomizer-PACK1" / kSeedFile));
        CHECK_FALSE(fs::exists(w.mods / kFolder / "_seed-build"));
        const auto lines = rando.TakeLines();
        CHECK(Count(lines, RefreshLine("PACK1")) == 1);
        CHECK(rando.HoldPack());  // this run read the old table: no puppet until the restart
        rando.SayHeld();  // fix-form-held-pack-0141: a form swap refused: the restart line again
        CHECK(Count(rando.TakeLines(), RefreshLine("PACK1")) == 1);
        const auto why = loader.RestartNeeded().why;
        CHECK(std::find(why.begin(), why.end(), RefreshLine("PACK1")) != why.end());
        CHECK(On(loader, "randomizer-PACK1"));
    }
    {   // Run 3: built beside these tables: nothing to do.
        PlaysSeed(w, "randomizer-PACK1", 3);
        CoopMods::Loader loader(w.mods, {nullptr, 3, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        CHECK(w.runs.size() == 4);
        CHECK(rando.TakeLines().empty());
        CHECK_FALSE(rando.HoldPack());
    }
}

TEST_CASE("rando: a seed from before the stamp whose table is already right is not a restart") {
    World w;
    Put(w.mods / "contents" / "0400486024DEC000" / "coop-puppet" / kTable, "puppet");
    {
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        w.Settings(loader);
        REQUIRE(loader.Set(kFolder, "seed", "OLD1"));
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
    }
    fs::remove(w.mods / "randomizer-OLD1" / kTablesFile);  // as a 0.11.0 seed
    PlaysSeed(w, "randomizer-OLD1", 2);
    CoopMods::Loader loader(w.mods, {nullptr, 2, nullptr, nullptr});
    loader.Start();
    std::mutex log_mutex;
    std::vector<std::string> log;
    auto hooks = w.Hooks();
    hooks.log = [&](const std::string& l) {
        const std::lock_guard lock(log_mutex);
        log.push_back(l);
    };
    Rando rando(loader, hooks);
    rando.Start();
    rando.Wait();
    CHECK(w.runs.size() == 4);  // checked once
    CHECK(rando.TakeLines().empty());
    CHECK_FALSE(rando.HoldPack());  // held while it was checked, then let go
    const std::lock_guard lock(log_mutex);
    CHECK(std::any_of(log.begin(), log.end(), [](const std::string& l) {
        return l.find("the co-op puppets wait until it is checked") != std::string::npos;
    }));
    CHECK(std::any_of(log.begin(), log.end(), [](const std::string& l) {
        return l.find("size table was right: the co-op puppets are made now") != std::string::npos;
    }));
    CHECK(fs::is_regular_file(w.mods / "randomizer-OLD1" / kTablesFile));
}

TEST_CASE("rando: the restart line comes again when joining and every few minutes until the restart") {
    World w;
    auto clock = std::chrono::steady_clock::time_point{} + std::chrono::hours(1);
    std::mutex clock_mutex;
    auto hooks = w.Hooks();
    hooks.now = [&] {
        const std::lock_guard lock(clock_mutex);
        return clock;
    };
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, hooks);
    rando.Start();
    w.Settings(loader);
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "REP1"}});
    rando.Wait();
    CHECK(Count(rando.TakeLines(), ReadyLine("REP1")) == 1);  // once, though the build and the switch both ask for it
    CHECK(rando.TakeLines().empty());
    {
        const std::lock_guard lock(clock_mutex);
        clock += kRepeat;
    }
    CHECK(rando.TakeLines() == std::vector<std::string>{ReadyLine("REP1")});
    CHECK(rando.TakeLines().empty());
    rando.Recheck();  // the host's values again (a join)
    rando.Wait();
    CHECK(Count(rando.TakeLines(), ReadyLine("REP1")) == 1);
    // The host switches it off: this run never played it, so no restart is due any more.
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "0"}, {kId, "seed", "REP1"}});
    rando.Recheck();
    rando.Wait();
    (void)rando.TakeLines();
    {
        const std::lock_guard lock(clock_mutex);
        clock += kRepeat * 2;
    }
    CHECK(Count(rando.TakeLines(), ReadyLine("REP1")) == 0);
}

TEST_CASE("rando: a host's failed build is said in its own chat") {
    World w;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    REQUIRE(loader.Set(kFolder, "ootrr", CoopMods::ToUtf8(w.base / "missing.exe")));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    const auto lines = rando.TakeLines();
    CHECK(std::any_of(lines.begin(), lines.end(), [](const std::string& l) {
        return l.rfind("Randomizer: no seed, this game plays without it: OOTRR not found", 0) == 0;
    }));
}

TEST_CASE("rando: a seed that cannot be made again for the puppets is kept, and the chat says why") {
    World w;
    {
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        w.Settings(loader);
        REQUIRE(loader.Set(kFolder, "seed", "KEEP1"));
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        REQUIRE(w.runs.size() == 2);
    }
    Put(w.mods / "contents" / "0400486024DEC000" / "coop-puppet" / kTable, "puppet");
    PlaysSeed(w, "randomizer-KEEP1", 2);
    w.fail_at = 3;  // the build of the refresh
    Told told;
    auto hooks = w.Hooks();
    hooks.tell_others = told.Hook();
    CoopMods::Loader loader(w.mods, {nullptr, 2, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, hooks);
    rando.Start();
    rando.Wait();
    CHECK(w.runs.size() == 4);
    CHECK(Get(w.mods / "randomizer-KEEP1" / kTable) == "game");  // kept as it was
    CHECK(fs::is_regular_file(w.mods / "randomizer-KEEP1" / kSeedFile));
    const auto lines = rando.TakeLines();
    CHECK(std::any_of(lines.begin(), lines.end(), [](const std::string& l) {
        return l.rfind("Randomizer: the seed could not be made again for the co-op puppets", 0) == 0;
    }));
    CHECK(told.Get().empty());
    CHECK(rando.HoldPack());  // its table is still the old one
    rando.Recheck();  // not tried again in a loop
    rando.Wait();
    CHECK(w.runs.size() == 4);
}

namespace {
CoopMods::Row Indexed(const std::string& name) {
    CoopMods::Row r = RowNamed(name, true);
    r.on_now = true;
    return r;
}
}  // namespace

TEST_CASE("rando: a size table of a mod not made by us that wins is found (player report 48)") {
    World w;
    Put(w.mods / "ootrr-site" / kTable, "site");
    Put(w.mods / "randomizer-S1" / kTable, "seed");
    Put(w.mods / "randomizer-S1" / kPresetFile, "default\n");  // (ours: built beside every table)
    Put(w.mods / "aaa-textures" / kTable, "early");
    Put(w.mods / "no-table" / "romfs" / "a.bin", "x");
    Put(w.mods / kPackFolder / kTable, "puppet");
    // With the Mods list: what the game indexed, in its order (coop-mods.applied), the last one wins: the list's rows
    // from the last to the first, under them the mods it does not name, by name (the pack, written with '\').
    using Order = std::vector<std::string>;
    const std::string pack = "contents\\0400486024DEC000\\coop-puppet";
    const Order site_first{pack, "randomizer-S1", "ootrr-site"};
    CHECK(OutsideSizeTable(w.mods, {}, &site_first) == std::optional<std::string>("ootrr-site"));
    const Order seed_first{pack, "ootrr-site", "randomizer-S1"};
    CHECK_FALSE(OutsideSizeTable(w.mods, {}, &seed_first));
    const Order no_table_first{pack, "ootrr-site", "no-table"};
    CHECK(OutsideSizeTable(w.mods, {}, &no_table_first) == std::optional<std::string>("ootrr-site"));
    const Order site_not_read{pack, "randomizer-S1"};  // switched on after this run started: the game did not read it
    CHECK_FALSE(OutsideSizeTable(w.mods, {}, &site_not_read));
    const Order only_pack{pack};
    CHECK_FALSE(OutsideSizeTable(w.mods, {}, &only_pack));
    const Order nothing;
    CHECK_FALSE(OutsideSizeTable(w.mods, {}, &nothing));
    // A mod the list does not name (dropped in since it was written) sits at the pack's rank: by name, under
    // contents/0400486024DEC000/coop-puppet the pack's table wins, above it the mod's.
    const Order unlisted_under{"aaa-textures", pack};
    CHECK_FALSE(OutsideSizeTable(w.mods, {}, &unlisted_under));
    const Order unlisted_over{pack, "ootrr-site"};
    CHECK(OutsideSizeTable(w.mods, {}, &unlisted_over) == std::optional<std::string>("ootrr-site"));
    // Hookshot's own order (no list): by name, the last wins, the pack being contents/0400486024DEC000/coop-puppet.
    CHECK(OutsideSizeTable(w.mods, {Indexed("ootrr-site")}, nullptr) == std::optional<std::string>("ootrr-site"));
    CHECK_FALSE(OutsideSizeTable(w.mods, {Indexed("aaa-textures")}, nullptr));  // under the pack: the pack's wins
    CHECK_FALSE(OutsideSizeTable(w.mods, {Indexed("ootrr-site"), Indexed("randomizer-S1")}, nullptr));
    CoopMods::Row later = Indexed("ootrr-site");
    later.on_now = false;  // not indexed at the start
    CHECK_FALSE(OutsideSizeTable(w.mods, {later}, nullptr));
}

TEST_CASE("rando: the chat lines about an outside size table name the mod and fit a chat line") {
    CHECK(OutsideLine("ootrr-site").find("\"ootrr-site\"") != std::string::npos);
    CHECK(OutsideLine("ootrr-site").find("Mods > OoT Remake Randomizer > Settings") != std::string::npos);
    const std::string tell = OutsideTellLine(std::string(300, 'm'));
    CHECK(tell.size() <= kTellChars);
    CHECK(tell.find(std::string(48, 'm') + "...") != std::string::npos);
    CHECK(OutsideTellLine("s").rfind("[randomizer] ", 0) == 0);
}

TEST_CASE("rando: a run that reads an outside mod's size table holds the pack and tells everyone") {
    World w;
    Put(w.mods / "ootrr-site" / kTable, "site, without the puppets");
    PlaysSeed(w, "ootrr-site", 7);
    CoopMods::Loader loader(w.mods, {nullptr, 7, nullptr, nullptr});
    loader.Start();
    std::mutex told_mutex;
    std::vector<std::string> told;
    bool connected = false;
    auto hooks = w.Hooks();
    hooks.tell_others = [&](const std::string& line) {
        const std::lock_guard lock(told_mutex);
        if (connected) told.push_back(line);
        return connected;
    };
    Rando rando(loader, hooks);
    rando.Start();
    rando.Wait();
    CHECK(rando.HoldPack());
    CHECK(Count(rando.TakeLines(), ChatSafe(OutsideLine("ootrr-site"), 300)) == 1);
    rando.Recheck();  // alone: nobody to tell yet, the line comes again
    rando.Wait();
    CHECK(Count(rando.TakeLines(), ChatSafe(OutsideLine("ootrr-site"), 300)) == 1);
    {
        const std::lock_guard lock(told_mutex);
        CHECK(told.empty());
        connected = true;
    }
    rando.Recheck();  // joined
    rando.Wait();
    {
        const std::lock_guard lock(told_mutex);
        CHECK(Count(told, OutsideTellLine("ootrr-site")) == 1);
    }
    CHECK(rando.HoldPack());  // the whole run
}

TEST_CASE("rando: FNV-1a 64 as the kit's merge writes it") {
    CHECK(Fnv64Hex("") == "cbf29ce484222325");
    CHECK(Fnv64Hex("a") == "af63dc4c8601ec8c");
    CHECK(Fnv64Hex("foobar") == "85944171f73967e8");
}

namespace {
// The kit's merge (#48 step 2) as it leaves a mod: its table rewritten, and the mark beside its romfs.
void MarkMerged(const fs::path& mods, const std::string& mod, const std::string& table_text) {
    Put(mods / mod / kTable, table_text);
    const std::string pack = Get(mods / kPackFolder / kTable);
    Put(mods / mod / kMergedFile, "coop-merged 1\r\ntable " + kTable.filename().string() + " " +
                                      Fnv64Hex(table_text) + "\r\npack " + Fnv64Hex(pack) + "\r\n");
}
}  // namespace

TEST_CASE("rando: a winning mod whose table the kit merged is not held, a stale mark is") {
    World w;
    Put(w.mods / kPackFolder / kTable, "puppet");
    MarkMerged(w.mods, "ootrr-site", "site + puppet");
    CHECK(MergedByKit(w.mods, "ootrr-site"));
    std::string merged;
    const std::vector<std::string> indexed{"contents/0400486024DEC000/coop-puppet", "ootrr-site"};
    CHECK_FALSE(OutsideSizeTable(w.mods, {}, &indexed, &merged));
    CHECK(merged == "ootrr-site");
    CHECK_FALSE(OutsideSizeTable(w.mods, {Indexed("ootrr-site")}, nullptr));
    // a new seed table dropped over it: stale
    Put(w.mods / "ootrr-site" / kTable, "another site seed");
    CHECK_FALSE(MergedByKit(w.mods, "ootrr-site"));
    CHECK(OutsideSizeTable(w.mods, {}, &indexed) == std::optional<std::string>("ootrr-site"));
    // the pack rebuilt since the merge: stale
    MarkMerged(w.mods, "ootrr-site", "site + puppet");
    Put(w.mods / kPackFolder / kTable, "puppet, rebuilt");
    CHECK_FALSE(MergedByKit(w.mods, "ootrr-site"));
    // a mark of another version, a path for a table name, or no pack: not trusted
    Put(w.mods / kPackFolder / kTable, "puppet");
    MarkMerged(w.mods, "ootrr-site", "site + puppet");
    CHECK(MergedByKit(w.mods, "ootrr-site"));
    const std::string good = Get(w.mods / "ootrr-site" / kMergedFile);
    std::string other = good;
    other.replace(0, std::string("coop-merged 1").size(), "coop-merged 2");
    Put(w.mods / "ootrr-site" / kMergedFile, other);
    CHECK_FALSE(MergedByKit(w.mods, "ootrr-site"));
    Put(w.mods / "ootrr-site" / kMergedFile,
        "coop-merged 1\ntable ../../coop-puppet/romfs/System/Resource/T.rsizetable.zs " + Fnv64Hex("puppet") +
            "\npack " + Fnv64Hex("puppet") + "\n");
    CHECK_FALSE(MergedByKit(w.mods, "ootrr-site"));
    Put(w.mods / "ootrr-site" / kMergedFile, good);
    fs::remove(w.mods / kPackFolder / kTable);
    CHECK_FALSE(MergedByKit(w.mods, "ootrr-site"));
    CHECK_FALSE(MergedByKit(w.mods, "no-such-mod"));
}

TEST_CASE("rando: the mark's rule says what let the table through, an unknown rule is not trusted") {
    World w;
    Put(w.mods / kPackFolder / kTable, "puppet");
    MarkMerged(w.mods, "ootrr-site", "site + puppet");  // (no rule line: an older kit's mark)
    std::string rule;
    CHECK(MergedByKit(w.mods, "ootrr-site", &rule));
    CHECK(rule == "merged");
    const std::string mark = Get(w.mods / "ootrr-site" / kMergedFile);
    // a skins mod in a title's folder whose maker merged the pack's entries in by hand (kit: rule contains)
    const std::string skins = "contents/0400486024DEC000/skins";
    MarkMerged(w.mods, skins, "skins + puppet");
    Put(w.mods / skins / kMergedFile, Get(w.mods / skins / kMergedFile) + "rule contains\r\n");
    rule.clear();
    CHECK(MergedByKit(w.mods, skins, &rule));
    CHECK(rule == "contains");
    std::string merged;
    rule.clear();
    const std::vector<std::string> skins_indexed{"contents/0400486024DEC000/coop-puppet", skins};
    CHECK_FALSE(OutsideSizeTable(w.mods, {}, &skins_indexed, &merged, &rule));  // indexed above the pack
    merged.clear();
    rule.clear();
    CHECK_FALSE(OutsideSizeTable(w.mods, {Indexed(skins)}, nullptr, &merged, &rule));  // by name above the pack
    CHECK(merged == skins);
    CHECK(rule == "contains");
    Put(w.mods / "ootrr-site" / kMergedFile, mark + "rule merged\n");
    CHECK(MergedByKit(w.mods, "ootrr-site", &rule));
    CHECK(rule == "merged");
    Put(w.mods / "ootrr-site" / kMergedFile, mark + "rule trust-me\n");
    CHECK_FALSE(MergedByKit(w.mods, "ootrr-site"));
    const std::vector<std::string> site_indexed{"contents/0400486024DEC000/coop-puppet", "ootrr-site"};
    CHECK(OutsideSizeTable(w.mods, {}, &site_indexed) == std::optional<std::string>("ootrr-site"));
    // rule contains, but the table changed since the kit looked: stale as any mark
    Put(w.mods / skins / kTable, "skins, without the puppet");
    CHECK_FALSE(MergedByKit(w.mods, skins));
}

TEST_CASE("rando: a run that reads a kit-merged outside table makes the puppets and says nothing") {
    World w;
    Put(w.mods / kPackFolder / kTable, "puppet");
    MarkMerged(w.mods, "ootrr-site", "site + puppet");
    PlaysSeed(w, "ootrr-site", 7);
    CoopMods::Loader loader(w.mods, {nullptr, 7, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    rando.Wait();
    CHECK_FALSE(rando.HoldPack());
    CHECK(Count(rando.TakeLines(), ChatSafe(OutsideLine("ootrr-site"), 300)) == 0);
}

TEST_CASE("rando: a run that reads our own seed's size table is not held for an outside mod") {
    World w;
    Put(w.mods / "ootrr-site" / kTable, "site");
    PlaysSeed(w, "contents/0400486024DEC000/coop-puppet", 8);  // only the pack indexed: the site mod came later
    Put(w.mods / "contents" / "0400486024DEC000" / "coop-puppet" / kTable, "puppet");
    CoopMods::Loader loader(w.mods, {nullptr, 8, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    rando.Wait();
    CHECK_FALSE(rando.HoldPack());
    for (const std::string& line : rando.TakeLines()) CHECK(line.find("own size table") == std::string::npos);
}

TEST_CASE("rando: a settings string from OOTRR's page is known, named short, and gets a short folder") {
    CHECK(IsSettingsString("OOTRR1-EYAQCTABAHIHE"));
    CHECK_FALSE(IsSettingsString("OOTRR"));
    CHECK_FALSE(IsSettingsString("default"));
    CHECK_FALSE(IsSettingsString("OOTRR1-AB CD"));
    CHECK_FALSE(IsSettingsString("OOTRR1-..\\x"));
    CHECK_FALSE(IsSettingsString("OOTRR1-" + std::string(kSettingsMax, 'A')));
    // Row 447: the player's string was about 700 characters (refused at 400); the longest the cap takes is valid.
    CHECK(IsSettingsString("OOTRR1-" + std::string(700, 'A')));
    CHECK(IsSettingsString("OOTRR1-" + std::string(kSettingsMax - 7, 'A')));
    CHECK(SettingsString(" OOTRR1-" + std::string(700, 'A') + "\n") == "OOTRR1-" + std::string(700, 'A'));
    CHECK(SettingsString("  OOTRR1-EYAQCTABAHIHE\r\n") == "OOTRR1-EYAQCTABAHIHE");
    CHECK(SettingsString("keysanity").empty());
    CHECK(SettingsString("   ").empty());
    CHECK(SettingsName("keysanity") == "keysanity");
    CHECK(SettingsName("") == "default");
    CHECK(SettingsName("OOTRR1-EYAQCTABAHIHE") == "settings OOTRR1-EYAQCTABA...");
    // rando-log-full-settings-0153: the log has the whole string, a long one in parts that make it again.
    CHECK(SettingsLogLines("AB12", "") == std::vector<std::string>{"seed AB12 is made from the preset default"});
    CHECK(SettingsLogLines("AB12", "OOTRR1-EYAQCTABAHIHE") ==
          std::vector<std::string>{"seed AB12 is made from the settings string: OOTRR1-EYAQCTABAHIHE"});
    std::string whole = "OOTRR1-";
    while (whole.size() < 2 * kSettingsLogPart + 5) whole += static_cast<char>('A' + whole.size() % 26);
    const auto parts = SettingsLogLines("AB12", whole);
    REQUIRE(parts.size() == 3);
    std::string again;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        const std::string head = "seed AB12 is made from the settings string (" + std::to_string(i + 1) + "/3): ";
        CHECK(parts[i].rfind(head, 0) == 0);
        again += parts[i].substr(head.size());
    }
    CHECK(again == whole);
    CHECK(SettingsLogLines("AB12", whole.substr(0, kSettingsLogPart)).size() == 1);
    const std::string folder = FolderFor("AB12", "OOTRR1-EYAQCTABAHIHE");
    CHECK(folder.rfind("randomizer-AB12-s", 0) == 0);
    CHECK(folder.size() == std::string("randomizer-AB12-s").size() + 8);
    CHECK(folder != FolderFor("AB12", "OOTRR1-EYAQCTABAHIHF"));
    CHECK(folder == FolderFor("AB12", "OOTRR1-EYAQCTABAHIHE"));
}

TEST_CASE("rando: the host's settings string is built in place of the preset, in the guest's game too") {
    World w;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    std::mutex log_mutex;
    std::vector<std::string> log;
    auto hooks = w.Hooks();
    hooks.log = [&](const std::string& l) {
        const std::lock_guard lock(log_mutex);
        log.push_back(l);
    };
    Rando rando(loader, hooks);
    rando.Start();
    w.Settings(loader);
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{{kId, "on", "1"},
                                                            {kId, "seed", "SITE1"},
                                                            {kId, "preset", "default"},
                                                            {kId, "settings", "OOTRR1-EYAQCTABAHIHE"}});
    rando.Wait();
    REQUIRE(w.runs.size() == 2);
    CHECK(w.runs[0].find(L"generate") != std::wstring::npos);
    CHECK(w.runs[0].find(L"OOTRR1-EYAQCTABAHIHE") != std::wstring::npos);  // in place of the preset
    CHECK(w.runs[0].find(L"default") == std::wstring::npos);
    const std::string folder = FolderFor("SITE1", "OOTRR1-EYAQCTABAHIHE");
    CHECK(On(loader, folder));
    CHECK(Get(w.mods / folder / kPresetFile) == "OOTRR1-EYAQCTABAHIHE\n");
    // Built once: the same settings again build nothing.
    rando.Recheck();
    rando.Wait();
    CHECK(w.runs.size() == 2);
    const std::lock_guard lock(log_mutex);
    CHECK(std::count(log.begin(), log.end(),
                     "randomizer: seed SITE1 is made from the settings string: OOTRR1-EYAQCTABAHIHE") == 1);
}

TEST_CASE("rando: a Settings string that is not one is said once and the preset is used") {
    World w;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    w.Settings(loader);
    (void)rando.TakeLines();
    REQUIRE(loader.Set(kFolder, "settings", "not a string"));
    REQUIRE(loader.Set(kFolder, "seed", "BAD1"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    std::size_t said = 0;
    for (const std::string& line : rando.TakeLines()) said += line.find("Settings string is not") != std::string::npos;
    CHECK(said == 1);
    CHECK(On(loader, FolderFor("BAD1", "default")));
}

TEST_CASE("rando: a control mod written before the Settings string gets it at the start") {
    World w;
    std::string old = ManifestText();
    const auto from = old.find("    {\"key\": \"settings\"");
    REQUIRE(from != std::string::npos);
    old.erase(from, old.find('\n', old.find("\"help\"", from)) + 1 - from);
    REQUIRE(old.find("\"key\": \"settings\"") == std::string::npos);
    Put(w.mods / kFolder / "mod.json", old);
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    bool has = false;
    for (const CoopMods::SettingRow& s : loader.Settings(kFolder)) has = has || s.setting.key == "settings";
    CHECK(has);
}

TEST_CASE("rando: a seed file that places shop items (coop_shop_sale.h)") {
    // OOTRR 0.7.3 settings/seed.rs shops_json: an object keyed by location, written only when a slot is placed.
    CHECK(SeedShops("{\n  \"format\": \"ootrr-seed\",\n  \"settings\": \"OOTRR1-AB\",\n  \"placements\": {},\n"
                    "  \"shops\": {\n    \"KF Shop Item 1\": {\"item\": \"Boomerang\", \"price\": 20}\n  }\n}\n"));
    CHECK(SeedShops("{\"shops\" :\r\n\t{ \"Market Bazaar Item 1\": {\"item\": \"Bombs (10)\", \"price\": 15, \"deal\": true}}}"));
    CHECK_FALSE(SeedShops("{\"seed\": \"abc\", \"placements\": {}}"));
    CHECK_FALSE(SeedShops("{\"shops\": {}}"));
    CHECK_FALSE(SeedShops("{\"shops\": \"none\"}"));
    CHECK_FALSE(SeedShops("{\"hint\": \"shops\"}"));
    CHECK_FALSE(SeedShops(""));
}

TEST_CASE("rando: a seed file that places Gold Skulltula tokens off the Skulltulas (row 331)") {
    CHECK(SeedTokensOffSkulltulas("{\"placements\": {\"KF GS Know It All House\": \"Bow\", "
                                  "\"KF Midos Top Left Chest\": \"Gold Skulltula Token\"}}"));
    CHECK(SeedTokensOffSkulltulas("{\"placements\" :\r\n\t{ \"Kak 10 Gold Skulltula Reward\" :\n \"Gold Skulltula Token\" }}"));
    // Tokens only on Skulltula spots (shuffled among them), none, or no placements: tokens come only from Skulltulas.
    CHECK_FALSE(SeedTokensOffSkulltulas("{\"placements\": {\"Deku Tree GS Basement Back Room\": \"Gold Skulltula Token\", "
                                        "\"SFM GS\": \"Gold Skulltula Token\", \"KF Midos Top Left Chest\": \"Bow\"}}"));
    CHECK_FALSE(SeedTokensOffSkulltulas("{\"placements\": {\"KF Midos Top Left Chest\": \"Bow\"}}"));
    CHECK_FALSE(SeedTokensOffSkulltulas("{\"hint\": \"Gold Skulltula Token\"}"));
    CHECK_FALSE(SeedTokensOffSkulltulas(""));
}

TEST_CASE("rando: a seed file that shuffles the adult trade items (OOTRR 0.9.0 adult_trade_shuffle)") {
    // From a full_open seed made by OOTRR 0.9.0: the trade spots and their items are in "placements".
    CHECK(SeedTradeShuffle("{\"placements\": {\"DMT Trade Broken Sword\": \"Odd Mushroom\", "
                           "\"KF Midos Top Left Chest\": \"Bow\"}}"));
    CHECK(SeedTradeShuffle("{\"placements\" :\r\n\t{ \"Ganons Castle Water Trial Right Chest\" :\n \"Claim Check\" }}"));
    // A default seed: only the child trade items are placed (the adult chain is the game's).
    CHECK_FALSE(SeedTradeShuffle("{\"placements\": {\"Wasteland Chest\": \"Weird Egg\", "
                                 "\"Dodongos Cavern Bomb Flower Platform Chest\": \"Zeldas Letter\"}}"));
    CHECK_FALSE(SeedTradeShuffle("{\"placements\": {\"Claim Check\": \"Bow\"}}"));  // a key, not an item
    CHECK_FALSE(SeedTradeShuffle("{\"hint\": \"Claim Check\"}"));
    CHECK_FALSE(SeedTradeShuffle(""));
}

TEST_CASE("rando: the item a seed file places at a location (row 237, coop_story.h GiftShuffled)") {
    // OOTRR settings/seed.rs: "placements" is an object, location name -> item name.
    const std::string seed = "{\n  \"format\": \"ootrr-seed\",\n  \"settings\": \"OOTRR1-AB\",\n  \"placements\": {\n"
                             "    \"HF Ocarina of Time Item\": \"Ocarina\",\n"
                             "    \"KF Midos Top Left Chest\": \"LW Gift from Saria\",\n"
                             "    \"LW Gift from Saria\" : \"Progressive Hookshot\"\n  },\n  \"shops\": {}\n}\n";
    CHECK(SeedPlacement(seed, "LW Gift from Saria") == std::optional<std::string>("Progressive Hookshot"));
    CHECK(SeedPlacement(seed, "HF Ocarina of Time Item") == std::optional<std::string>("Ocarina"));
    CHECK(SeedPlacement(seed, "KF Midos Top Left Chest") == std::optional<std::string>("LW Gift from Saria"));
    CHECK_FALSE(SeedPlacement(seed, "GC Darunias Joy").has_value());  // not listed: vanilla
    CHECK(SeedPlacement("{\"placements\":{\"A\":\"Say \\\"hi\\\"\"}}", "A") == std::optional<std::string>("Say \"hi\""));
    CHECK_FALSE(SeedPlacement("{\"hint\": \"placements\", \"LW Gift from Saria\": \"Bow\"}", "LW Gift from Saria"));
    CHECK_FALSE(SeedPlacement("{\"placements\": []}", "LW Gift from Saria"));
    CHECK_FALSE(SeedPlacement("{\"placements\": {\"LW Gift from Saria\": 3}}", "LW Gift from Saria"));
    CHECK_FALSE(SeedPlacement("{\"placements\": {\"LW Gift from Saria\": \"Bo", "LW Gift from Saria"));
    CHECK_FALSE(SeedPlacement("", "LW Gift from Saria"));
}

TEST_CASE("rando: the settings string of a seed file") {
    // As OOTRR 0.6.1 writes it (generate default abc); 0.6.2 and 0.7.0 to 0.8.1 write the same layout (settings/seed.rs is unchanged).
    CHECK(SeedSettings("{\n  \"format\": \"ootrr-seed\",\n  \"version\": 1,\n  \"generator\": \"ootrr-core 0.6.1\",\n"
                       "  \"seed\": \"abc\",\n  \"settings\": \"OOTRR1-EYAQCTABAFQACAMOJY\",\n  \"placements\": {}\n}\n") ==
          "OOTRR1-EYAQCTABAFQACAMOJY");
    CHECK(SeedSettings("{\"settings\" :\r\n\t\"OOTRR1-XZLA\"}") == "OOTRR1-XZLA");
    CHECK(SeedSettings("{\"seed\": \"abc\"}").empty());
    CHECK(SeedSettings("{\"settings\": \"not a string\"}").empty());
    CHECK(SeedSettings("{\"settings\": \"OOTRR1-AB").empty());
    CHECK(SeedSettings("").empty());
}

TEST_CASE("rando: a seed built before spoiler.txt and settings.txt is made again once for them") {
    const Want want{true, "S1", "default"};
    const std::vector<CoopMods::Row> rows{RowNamed("randomizer-S1", true)};
    Built b{"randomizer-S1", "S1", "default", "coop-tables 1\n", true, ""};
    CHECK(Decide(want, {b}, rows, std::string("coop-tables 1\n")).what == Plan::Do::nothing);
    b.shared_files = false;
    const Plan p = Decide(want, {b}, rows, std::string("coop-tables 1\n"));
    CHECK(p.what == Plan::Do::refresh);
    CHECK_FALSE(p.for_tables);
    CHECK(p.folder == "randomizer-S1");
    // other size tables too: for those (the files come with it)
    CHECK(Decide(want, {b}, rows, std::string("coop-tables 1\nx 1 0\n")).for_tables);
}

TEST_CASE("rando: every built seed carries OOTRR's spoiler.txt and its settings.txt, kept when made again") {
    // (player report 0.11.3: no spoiler log and no OOTRR1- string to share; host and guests build the same seed)
    World w;
    const std::string folder = "randomizer-SP1";
    {
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        w.Settings(loader);
        REQUIRE(loader.Set(kFolder, "seed", "SP1"));
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        REQUIRE(w.runs.size() == 2);
        CHECK(w.runs[0].find(L" --spoiler ") != std::wstring::npos);
        CHECK(Get(w.mods / folder / kSpoilerFile) == "Randomized chests\n  KF Kokiri Sword Chest: SP1\n");
        CHECK(Get(w.mods / folder / kSettingsFile) == "OOTRR1-Pdefault\n");
        CHECK(Get(w.mods / kFolder / (folder + ".spoiler.txt")) == Get(w.mods / folder / kSpoilerFile));
    }
    // A seed from before (0.11.3): made again once, in use, with no restart asked and no puppet line.
    fs::remove(w.mods / folder / kSpoilerFile);
    fs::remove(w.mods / folder / kSettingsFile);
    fs::remove(w.mods / kFolder / (folder + ".spoiler.txt"));
    PlaysSeed(w, folder, 2);
    {
        CoopMods::Loader loader(w.mods, {nullptr, 2, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        CHECK(w.runs.size() == 4);
        CHECK(rando.TakeLines().empty());
        CHECK_FALSE(rando.HoldPack());
        CHECK(Get(w.mods / folder / kSpoilerFile) == "Randomized chests\n  KF Kokiri Sword Chest: SP1\n");
        CHECK(Get(w.mods / folder / kSettingsFile) == "OOTRR1-Pdefault\n");
        CHECK(fs::is_regular_file(w.mods / folder / kSeedFile));
    }
    // And not again.
    PlaysSeed(w, folder, 3);
    {
        CoopMods::Loader loader(w.mods, {nullptr, 3, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        CHECK(w.runs.size() == 4);
    }
}

TEST_CASE("rando: a settings string seed's settings.txt is that string, and an OOTRR with no spoiler log does not loop") {
    World w;
    w.spoiler = false;
    const std::string s = "OOTRR1-EYAQCTABAHIHE";
    const std::string folder = FolderFor("SP2", s);
    {
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        w.Settings(loader);
        REQUIRE(loader.Set(kFolder, "settings", s));
        REQUIRE(loader.Set(kFolder, "seed", "SP2"));
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        REQUIRE(w.runs.size() == 2);
        CHECK(Get(w.mods / folder / kSettingsFile) == s + "\n");
        CHECK_FALSE(fs::exists(w.mods / folder / kSpoilerFile));
    }
    PlaysSeed(w, folder, 2);
    {
        CoopMods::Loader loader(w.mods, {nullptr, 2, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        CHECK(w.runs.size() == 2);  // settings.txt is there: nothing made again
    }
}

namespace {
const fs::path kActors = fs::path("romfs") / "RSDB" / "ActorInfo.Product.111.rstbl.byml.zs";

void MarkRows(const fs::path& mods, const std::string& mod) {
    Put(mods / mod / kRowsFile, "coop-rows 1\r\ntable " + kActors.filename().string() + " " +
                                    Fnv64Hex(Get(mods / mod / kActors)) + " " +
                                    Fnv64Hex(Get(mods / kPackFolder / kActors)) + "\r\n");
}
}  // namespace

TEST_CASE("rando: a mod whose actor table wins without the pack's rows is found (player report 144/145)") {
    World w;
    Put(w.mods / kPackFolder / kActors, "game rows + CoopPuppet rows");
    Put(w.mods / "randomizer-S1" / kActors, "game rows, the seed's changes");
    Put(w.mods / "aaa-textures" / kActors, "early");
    CHECK(PackActorTables(w.mods) == std::vector<std::string>{kActors.filename().string()});
    using Order = std::vector<std::string>;
    const std::string pack = "contents\\0400486024DEC000\\coop-puppet";
    // Our seeds count too: OOTRR builds their actor tables from the game's, not the pack's.
    const Order seed_last{pack, "randomizer-S1"};
    const auto missing = OutsideActorRows(w.mods, {}, &seed_last);
    REQUIRE(missing);
    CHECK(missing->first == "randomizer-S1");
    CHECK(missing->second == kActors.filename().string());
    const Order pack_last{"randomizer-S1", pack};
    CHECK_FALSE(OutsideActorRows(w.mods, {}, &pack_last));
    const Order only_pack{pack};
    CHECK_FALSE(OutsideActorRows(w.mods, {}, &only_pack));
    // Hookshot's own order (no list): by name, the last wins; under the pack the pack's wins.
    CHECK(OutsideActorRows(w.mods, {Indexed("randomizer-S1")}, nullptr));
    CHECK_FALSE(OutsideActorRows(w.mods, {Indexed("aaa-textures")}, nullptr));
    // The kit's start merged the rows in: trusted while both files are still those bytes.
    MarkRows(w.mods, "randomizer-S1");
    CHECK(RowsMergedByKit(w.mods, "randomizer-S1", kActors.filename().string()));
    CHECK_FALSE(OutsideActorRows(w.mods, {}, &seed_last));
    Put(w.mods / kPackFolder / kActors, "the pack made again");
    CHECK_FALSE(RowsMergedByKit(w.mods, "randomizer-S1", kActors.filename().string()));
    CHECK(OutsideActorRows(w.mods, {}, &seed_last));
    MarkRows(w.mods, "randomizer-S1");
    Put(w.mods / "randomizer-S1" / kActors, "a new seed put in");
    CHECK(OutsideActorRows(w.mods, {}, &seed_last));
    // fix-rando-rows-not-merged-0143 (rows 1029/1030): the line names the check that failed.
    const std::string table = kActors.filename().string();
    std::string why;
    REQUIRE(OutsideActorRows(w.mods, {}, &seed_last, &why));
    CHECK(why.find("names other bytes of the table") != std::string::npos);
    MarkRows(w.mods, "randomizer-S1");
    Put(w.mods / kPackFolder / kActors, "the pack made once more");
    REQUIRE(OutsideActorRows(w.mods, {}, &seed_last, &why));
    CHECK(why.find("another puppet pack's copy") != std::string::npos);
    Put(w.mods / "randomizer-S1" / kRowsFile, "coop-rows 1\n");
    CHECK(RowsNotMergedWhy(w.mods, "randomizer-S1", table).find("has no line for this table") != std::string::npos);
    Put(w.mods / "randomizer-S1" / kRowsFile, "something else\n");
    CHECK(RowsNotMergedWhy(w.mods, "randomizer-S1", table).find("not one the kit's start wrote") != std::string::npos);
    fs::remove(w.mods / "randomizer-S1" / kRowsFile);
    REQUIRE(OutsideActorRows(w.mods, {}, &seed_last, &why));
    CHECK(why == std::string("no ") + kRowsFile + " from the kit's start for it");
    // The pack not in this run's order (off in the list, or not in it): that is said, not the mark.
    const Order no_pack{"randomizer-S1"};
    REQUIRE(OutsideActorRows(w.mods, {}, &no_pack, &why));
    CHECK(why.find("is not in this run's mods list") != std::string::npos);
    MarkRows(w.mods, "randomizer-S1");
    CHECK(RowsNotMergedWhy(w.mods, "randomizer-S1", table).empty());
    CHECK_FALSE(OutsideActorRows(w.mods, {}, &seed_last, &why));
    // No pack table of that kind: nothing to carry.
    fs::remove(w.mods / kPackFolder / kActors);
    CHECK_FALSE(OutsideActorRows(w.mods, {}, &seed_last));
}

TEST_CASE("rando: a seed's own Tag or UIScreen table without the pack's rows holds no puppet (row 1994)") {
    // fix-rando-tag-table-rows-check: the pack's Tag table carries only its _Pvp actors' LockOnCursorAsEnemy and its
    // UIScreen table its menus' screens; the game creates the puppets without either. A seed that wins them with no
    // coop-rows.txt held every puppet as a fairy ("RSDB/Tag.Product.111... the game would refuse every puppet").
    World w;
    const fs::path tags = fs::path("romfs") / "RSDB" / "Tag.Product.111.rstbl.byml.zs";
    const fs::path screens = fs::path("romfs") / "RSDB" / "UIScreen.Product.111.rstbl.byml.zs";
    const fs::path game_actors = fs::path("romfs") / "RSDB" / "GameActorInfo.Product.111.rstbl.byml.zs";
    for (const fs::path& t : {kActors, tags, screens, game_actors}) Put(w.mods / kPackFolder / t, "pack rows");
    CHECK(GatesPuppetCreate(kActors.filename().string()));
    CHECK(GatesPuppetCreate(game_actors.filename().string()));
    CHECK_FALSE(GatesPuppetCreate(tags.filename().string()));
    CHECK_FALSE(GatesPuppetCreate(screens.filename().string()));
    CHECK(PackActorTables(w.mods) ==
          std::vector<std::string>{kActors.filename().string(), game_actors.filename().string()});
    const std::vector<std::string> seed_last{"contents\\0400486024DEC000\\coop-puppet", "randomizer-S1"};
    Put(w.mods / "randomizer-S1" / tags, "the seed's own tags");
    Put(w.mods / "randomizer-S1" / screens, "the seed's own screens");
    CHECK_FALSE(fs::exists(w.mods / "randomizer-S1" / kRowsFile));
    CHECK_FALSE(OutsideActorRows(w.mods, {}, &seed_last));
    // The real case still holds: its GameActorInfo (or ActorInfo) without the rows.
    Put(w.mods / "randomizer-S1" / game_actors, "the seed's own actors");
    const auto missing = OutsideActorRows(w.mods, {}, &seed_last);
    REQUIRE(missing);
    CHECK(missing->second == game_actors.filename().string());
}

TEST_CASE("rando: a run whose actor table lacks the pack's rows holds the pack and says why in the chat") {
    World w;
    Put(w.mods / kPackFolder / kActors, "game rows + CoopPuppet rows");
    Put(w.mods / "randomizer-S1" / kActors, "game rows, the seed's changes");
    PlaysSeed(w, "randomizer-S1", 7);
    {
        CoopMods::Loader loader(w.mods, {nullptr, 7, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        CHECK(rando.RowsMissing());
        CHECK(rando.HoldPack());  // (the others show as fairies, not as nothing)
        const std::string line = ChatSafe(RowsLine("randomizer-S1", kActors.filename().string()), 300);
        CHECK(line.find("\"randomizer-S1\" has its own ActorInfo table") != std::string::npos);
        CHECK(Count(rando.TakeLines(), line) == 1);
        rando.SayHeld();  // fix-form-held-pack-0141: a form swap refused: the rows line again
        CHECK(Count(rando.TakeLines(), line) == 1);
        CHECK(RowsLine(std::string(80, 'x'), "ActorInfo.Product.111.rstbl.byml.zs").size() <= 300);
    }
    MarkRows(w.mods, "randomizer-S1");
    {
        CoopMods::Loader loader(w.mods, {nullptr, 7, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        CHECK_FALSE(rando.RowsMissing());
    }
}

TEST_CASE("rando: a switched-off seed folder is no winner in a local co-op game whose sibling wrote the applied file (row 486)") {
    // Two local co-op games share one mods folder; game 2's host (process 57812) overwrote coop-mods.applied before
    // game 1's module (process 24716) read it. A kept, switched-off seed sorts after the played one and has its own
    // ActorInfo without the pack's rows.
    World w;
    const std::string played = "randomizer-S1";
    const std::string kept = "randomizer-S1-keysanity";
    Put(w.mods / kPackFolder / kActors, "game rows + CoopPuppet rows");
    Put(w.mods / played / kActors, "game rows, the seed's changes");
    MarkRows(w.mods, played);
    Put(w.mods / kept / kActors, "game rows, the other seed's changes");   // no coop-rows.txt
    {
        char line[400];
        hos_coop_mods_applied_head(line, sizeof line, 57812);
        std::string text = line;
        hos_coop_mods_applied_row(line, sizeof line, kPackFolder, 1);
        text += line;
        hos_coop_mods_applied_row(line, sizeof line, played.c_str(), 1);
        text += line;
        hos_coop_mods_applied_row(line, sizeof line, kept.c_str(), -1);   // switched off: not indexed
        text += line;
        Put(w.mods / HOS_COOP_MODS_APPLIED_FILE, text);
    }
    const auto run = [&](bool sibling_runs, std::vector<std::string>* log) {
        CoopMods::Loader loader(w.mods, {nullptr, 24716,
                                         [&](unsigned long pid) { return sibling_runs && pid == 57812; }, nullptr});
        loader.Start();
        std::mutex log_mutex;
        auto hooks = w.Hooks();
        hooks.log = [&](const std::string& l) {
            const std::lock_guard lock(log_mutex);
            log->push_back(l);
        };
        Rando rando(loader, hooks);
        rando.Start();
        rando.Wait();
        const std::vector<std::string> lines = rando.TakeLines();
        log->insert(log->end(), lines.begin(), lines.end());
        return std::make_pair(rando.RowsMissing(), rando.HoldPack());
    };
    const auto says = [](const std::vector<std::string>& log, const std::string& what) {
        return std::any_of(log.begin(), log.end(), [&](const std::string& l) { return l.find(what) != std::string::npos; });
    };
    SUBCASE("the sibling runs: the game's own list counts, the puppets are on") {
        std::vector<std::string> log;
        const auto [rows_missing, held] = run(true, &log);
        CHECK_FALSE(rows_missing);
        CHECK_FALSE(held);
        CHECK_FALSE(says(log, kept));
        CHECK_FALSE(says(log, "the co-op puppets wait"));
    }
    SUBCASE("the sibling is gone (an earlier run's file): every folder counts, the old fallback") {
        std::vector<std::string> log;
        const auto [rows_missing, held] = run(false, &log);
        CHECK(rows_missing);   // the kept seed "wins" by name: what the owner's game 1 said at 06:04
        CHECK(held);
    }
}

// The stamp the kit writes beside a kept copy (merge_tables.py): a head line, then `out <the file it wrote, under the
// mods folder> <length> <FNV-1a 64>` for the file in the seed now. `live` is under the seed's romfs.
std::string KeptStampLine(const fs::path& seed, const fs::path& live) {
    const std::string bytes = Get(seed / "romfs" / live);
    return seed.filename().string() + "/romfs/" + live.generic_string() + " " + std::to_string(bytes.size()) + " " +
           Fnv64Hex(bytes);
}

void PutKeptStamp(const fs::path& seed, const fs::path& stamp, const std::string& head, const fs::path& live) {
    Put(seed / stamp, head + "\nout " + KeptStampLine(seed, live) + "\n");
}

// SeedFilesHash takes the kept copy of a file the kit rewrote only while its stamp names the file now (a seed built
// again in the same folder leaves the old copy and stamp behind: the new file is the seed).
void CheckKeptCopyNeedsItsStamp(const std::string& dir, const fs::path& live_rel, const fs::path& kept_rel,
                                const fs::path& stamp_rel, const std::string& head) {
    const fs::path base = ModTestDir(dir);
    const auto seed = [&](const std::string& name, const std::string& file) {
        const fs::path d = base / name;
        Put(d / "romfs" / "Event" / "Flow.bfevfl.zs", "chest: hookshot");
        Put(d / "romfs" / live_rel, file);
        Put(d / kSeedFile, "NAX1\n");
        return d;
    };
    const std::string old_own = SeedFilesHash(seed("old", "old file"));
    const std::string new_own = SeedFilesHash(seed("new", "new file"));
    REQUIRE(old_own != new_own);
    // The kit merged the old seed: its own file kept, a stamp naming the merged one.
    const fs::path s = seed("s", "old file");
    Put(s / kept_rel, "old file");
    Put(s / "romfs" / live_rel, "old merged");
    PutKeptStamp(s, stamp_rel, head, live_rel);
    CHECK(SeedFilesHash(s) == old_own);
    // Built again in the same folder: a new file, the old kept copy and stamp still there.
    Put(s / "romfs" / live_rel, "new file");
    CHECK(SeedFilesHash(s) == new_own);
    // No stamp, or one that names another file: the file itself.
    fs::remove(s / stamp_rel);
    CHECK(SeedFilesHash(s) == new_own);
    Put(s / stamp_rel, head + "\nout something/else 3 0000000000000000\n");
    CHECK(SeedFilesHash(s) == new_own);
    // A stamp that names the file now: back to the kept copy.
    Put(s / "romfs" / live_rel, "old merged");
    PutKeptStamp(s, stamp_rel, head, live_rel);
    CHECK(SeedFilesHash(s) == old_own);
    CHECK(SeedFilesHash(s / "") == old_own);  // (a trailing separator on the folder changes nothing)
    // A re-write that stopped after its stamp: `out` names a file that is not there, `prev` the earlier merge's file
    // that is. The kept copy is still the seed's own.
    Put(s / stamp_rel, head + "\nout something/else 3 0000000000000000\nfit k 5\nprev " + KeptStampLine(s, live_rel) +
                           "\n");
    CHECK(SeedFilesHash(s) == old_own);
    // `prev` naming another file (a new file put in since): the file itself.
    Put(s / "romfs" / live_rel, "new file");
    CHECK(SeedFilesHash(s) == new_own);
}

TEST_CASE("rando: a kept size table counts only while its stamp names the table now") {
    CheckKeptCopyNeedsItsStamp("coop-rando-hand-hash-size", fs::path("System") / "Resource" / "T.rsizetable.zs",
                               fs::path("_coop-size-table") / "T.rsizetable.zs",
                               fs::path("_coop-size-table") / "merged.txt", "coop-merged 1");
}

TEST_CASE("rando: kept actor rows count only while their stamp names the table now") {
    const std::string f = "ActorInfo.Product.rstbl.byml.zs";
    CheckKeptCopyNeedsItsStamp("coop-rando-hand-hash-rows", fs::path("RSDB") / f, fs::path("_coop-rows") / f,
                               fs::path("_coop-rows") / (f + ".txt"), "coop-rows 1");
}

TEST_CASE("rando: a kept saved values list counts only while its stamp names the list now") {
    const std::string f = "GameDataList.Product.110.byml.zs";
    CheckKeptCopyNeedsItsStamp("coop-rando-hand-hash-gamedata", fs::path("GameData") / f,
                               fs::path("_coop-gamedata") / f, fs::path("_coop-gamedata") / (f + ".txt"),
                               "coop-gamedata 1");
}

TEST_CASE("rando: a kept archive counts only while its stamp names the archive now") {
    const std::string f = "USen.Product.110.sarc.zs";
    CheckKeptCopyNeedsItsStamp("coop-rando-hand-hash-archive", fs::path("Mals") / f,
                               fs::path("_coop-archives") / "Mals" / f,
                               fs::path("_coop-archives") / "Mals" / (f + ".txt"), "coop-members 1");
}

TEST_CASE("rando: a seed made again keeps the kit's merged size table's raised entries (seed-table-fit-0121)") {
    // rc12 lane1-A 2026-12-02: the seed made again in the game (Plan::Do::refresh, 05:09 AKST) replaced its table, which
    // merge_tables.py had raised (Character Select's archive merged with the pack's members: 'fit
    // Pack/Actor/Player_Child.pack 1768176'), with OOTRR's from the other mods' own tables (1,471,864 there): a start
    // without the merge then loaded the 1,474,696-byte pack. The merge's own output is staged too (OOTRR keeps every
    // staged table's larger entry), and only while its stamp names the live table.
    World w;
    const fs::path live = fs::path("System") / "Resource" / "T.rsizetable.zs";
    Put(w.mods / "contents" / "0400486024DEC000" / "coop-puppet" / kTable, "puppet");
    const fs::path seed = w.mods / "randomizer-S1";
    Put(seed / kTable, "seed merged with fit");
    Put(seed / kSizeTableKeep / "T.rsizetable.zs", "seed own");
    PutKeptStamp(seed, fs::path(kSizeTableKeep) / kSizeTableStamp, "coop-merged 1", live);
    const fs::path other = w.mods / "randomizer-S2";  // (OOTRR's own table: no merge stamp)
    Put(other / kTable, "seed2 own");
    const std::vector<CoopMods::Row> rows{RowNamed("randomizer-S1", true), RowNamed("randomizer-S2", true)};

    const auto merged = MergedSeedTables(w.mods, rows);
    REQUIRE(merged.size() == 1);
    CHECK(merged[0] == seed / kTable);
    // Staged after the other mods' tables, with the merged one's bytes.
    const fs::path stage = w.base / "stage";
    CHECK(StageSizeTables(w.mods, rows, stage) == 2);
    CHECK(Get(stage / "0" / kTable) == "puppet");
    CHECK(Get(stage / "1" / kTable) == "seed merged with fit");
    // Not in the stamp a seed is refreshed by: the next merge rewrites it (no refresh at every start).
    const std::string stamp = TablesStamp(w.mods, OtherSizeTables(w.mods, rows));
    Put(seed / kTable, "seed merged again");
    PutKeptStamp(seed, fs::path(kSizeTableKeep) / kSizeTableStamp, "coop-merged 1", live);
    CHECK(TablesStamp(w.mods, OtherSizeTables(w.mods, rows)) == stamp);
    CHECK(MergedSeedTables(w.mods, rows).size() == 1);
    // The stamp names an earlier table (OOTRR's new one is live): not the merge's output, not staged.
    Put(seed / kTable, "ootrr new");
    CHECK(MergedSeedTables(w.mods, rows).empty());
    // A stopped re-write: `out` names a file never written, `prev` the live one: still the merge's output.
    Put(seed / fs::path(kSizeTableKeep) / kSizeTableStamp,
        "coop-merged 1\nout x 3 0000000000000000\nprev " + KeptStampLine(seed, live) + "\n");
    CHECK(MergedSeedTables(w.mods, rows).size() == 1);
    // A seed switched off in the Mods tab: left out. No kept copy: left out.
    CHECK(MergedSeedTables(w.mods, {RowNamed("randomizer-S1", false)}).empty());
    fs::remove(seed / kSizeTableKeep / "T.rsizetable.zs");
    CHECK(MergedSeedTables(w.mods, rows).empty());
    fs::remove_all(stage);
}

TEST_CASE("rando: the seed made again in the game keeps what the kit's merge raised in its table (rc12 05:09)") {
    World w;
    const fs::path seed = w.mods / "randomizer-FIT1";
    const fs::path live = fs::path("System") / "Resource" / "T.rsizetable.zs";
    {   // Run 1: the seed is built while there is no pack yet.
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        w.Settings(loader);
        REQUIRE(loader.Set(kFolder, "seed", "FIT1"));
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        REQUIRE(Get(seed / kTable) == "game");
    }
    // The kit makes the pack, and its merge raises entries in the seed's table (merge_tables.py merge_one: the seed's
    // own kept, a stamp naming the merged table).
    Put(w.mods / "contents" / "0400486024DEC000" / "coop-puppet" / kTable, "puppet");
    Put(seed / kSizeTableKeep / "T.rsizetable.zs", "game");
    Put(seed / kTable, "game|fit Player_Child.pack");
    PutKeptStamp(seed, fs::path(kSizeTableKeep) / kSizeTableStamp, "coop-merged 1", live);
    PlaysSeed(w, "randomizer-FIT1", 2);
    {   // Run 2: made again for the pack's table, in the game: the merge's raise stays in the new table.
        CoopMods::Loader loader(w.mods, {nullptr, 2, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        CHECK(Count(rando.TakeLines(), RefreshLine("FIT1")) == 1);
        CHECK(w.staged == std::vector<std::string>{"game|fit Player_Child.pack", "puppet"});
        CHECK(Get(seed / kTable) == "game+game|fit Player_Child.pack+puppet");
    }
    {   // Run 3: the new table is the seed's (no merge since): nothing to do, nothing made again.
        PlaysSeed(w, "randomizer-FIT1", 3);
        CoopMods::Loader loader(w.mods, {nullptr, 3, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        CHECK(Count(rando.TakeLines(), RefreshLine("FIT1")) == 0);
    }
}

TEST_CASE("rando: a seed the kit merged other mods' saved values and archives into (report 206)") {
    World w;
    const fs::path seed = w.mods / "randomizer-S2";
    const fs::path list = fs::path("romfs") / "GameData" / "GameDataList.Product.110.byml.zs";
    const fs::path mals = fs::path("romfs") / "Mals" / "USen.Product.110.sarc.zs";
    Put(seed / list, "own list");
    Put(seed / mals, "own messages");
    const std::string own = SeedFilesHash(seed);
    // The kit's start: both rewritten, the seed's own kept beside with their stamps.
    Put(seed / list, "merged list");
    Put(seed / "_coop-gamedata" / list.filename(), "own list");
    PutKeptStamp(seed, fs::path("_coop-gamedata") / (list.filename().string() + ".txt"), "coop-gamedata 1",
                 fs::path("GameData") / list.filename());
    Put(seed / mals, "merged messages");
    Put(seed / "_coop-archives" / "Mals" / mals.filename(), "own messages");
    PutKeptStamp(seed, fs::path("_coop-archives") / "Mals" / (mals.filename().string() + ".txt"), "coop-members 1",
                 fs::path("Mals") / mals.filename());
    CHECK(SeedFilesHash(seed) == own);  // the same seed for the other players, whatever mods this game merged in
    // A refresh replaced its size table: its own files go back (no actor table kept: 0 rows), the kept folders go.
    CHECK(PutBackKeptRows(seed) == 0);
    CHECK(Get(seed / list) == "own list");
    CHECK(Get(seed / mals) == "own messages");
    CHECK_FALSE(fs::exists(seed / "_coop-gamedata"));
    CHECK_FALSE(fs::exists(seed / "_coop-archives"));
    CHECK(SeedFilesHash(seed) == own);
}

TEST_CASE("rando: a refreshed seed gets its own actor tables back and loses the kit mark") {
    World w;
    const fs::path seed = w.mods / "randomizer-S1";
    Put(seed / kActors, "merged by the kit");
    Put(seed / "_coop-rows" / kActors.filename(), "the seed own");
    Put(seed / "_coop-rows" / (kActors.filename().string() + ".txt"), "coop-rows 1");
    Put(seed / kRowsFile, "coop-rows 1");
    CHECK(PutBackKeptRows(seed) == 1);
    CHECK(Get(seed / kActors) == "the seed own");
    CHECK_FALSE(fs::exists(seed / kRowsFile));
    CHECK_FALSE(fs::exists(seed / "_coop-rows"));
    CHECK(PutBackKeptRows(seed) == 0);  // (nothing kept: nothing to do)
    CHECK(Get(seed / kActors) == "the seed own");
}

TEST_CASE("rando: seed-rows-fit: a refresh built with the seed's merged table keeps the merged rows, else puts them back") {
    const fs::path seed = fs::path("mods") / "randomizer-S1";
    const fs::path res = seed / "romfs" / "System" / "Resource";
    const std::vector<fs::path> merged = {res / "ResourceSizeTable.Product.110.rsizetable.zs"};
    const std::vector<fs::path> one = {"ResourceSizeTable.Product.110.rsizetable.zs"};
    CHECK(RefreshKeepsMerged(merged, seed, one));                        // (its merged table was staged: kept)
    CHECK_FALSE(RefreshKeepsMerged({}, seed, one));                      // (no kit merge: rows back, as before)
    CHECK_FALSE(RefreshKeepsMerged(merged, seed, {}));                   // (nothing replaced: nothing to judge)
    CHECK_FALSE(RefreshKeepsMerged(merged, fs::path("mods") / "randomizer-S2", one));   // (another seed's merge)
    CHECK_FALSE(RefreshKeepsMerged(merged, seed, {one[0], fs::path("Other.rsizetable.zs")}));   // (one not merged)
}

TEST_CASE("rando: seed-rows-fit: a seed the kit merged the other mods' tables into is current, no refresh") {
    const Want want{true, "S1", "default"};
    const std::vector<CoopMods::Row> rows{RowNamed("randomizer-S1", true)};
    const std::string built_beside = "coop-tables 1\nx 1 0\n";    // (its coop-tables.txt: an older pack)
    const std::string now = "coop-tables 1\nx 2 5\n";             // (the pack made again since)
    const std::string inputs = "coop-tables 1\nx 2 4\n";          // (the same tables as they shipped)
    Built merged{"randomizer-S1", "S1", "default", built_beside, true, inputs};
    CHECK(Decide(want, {merged}, rows, now, inputs).what == Plan::Do::nothing);   // (merged-current: no refresh)
    CHECK(BuiltCurrent(merged, now, inputs));
    CHECK(Decide(want, {merged}, rows, now, std::string("coop-tables 1\nx 3 6\n")).what == Plan::Do::refresh);  // stale
    CHECK(Decide(want, {merged}, rows, now).what == Plan::Do::refresh);           // (no inputs given: as before)
    Built unmerged{"randomizer-S1", "S1", "default", built_beside, true, ""};
    CHECK(Decide(want, {unmerged}, rows, now, inputs).what == Plan::Do::refresh);  // (no kit merge: as before)
    CHECK_FALSE(BuiltCurrent(unmerged, now, std::string()));   // (an empty merge never matches)
    CHECK(BuiltCurrent(unmerged, built_beside, std::nullopt));   // (built beside them: current, as before)
}

TEST_CASE("rando: seed-rows-fit: the kit's `in` lines and the other mods' tables now compare as merge_tables writes them") {
    World w;
    const fs::path res = fs::path("romfs") / "System" / "Resource";
    const std::string table = "ResourceSizeTable.Product.110.rsizetable.zs";
    const fs::path seed = w.mods / "randomizer-S1";
    const fs::path pack = w.mods / "contents" / "0100F2C0115B6000" / "coop-puppet";
    const fs::path buddy = w.mods / "bestbuddy";
    Put(seed / res / table, "the seed merged");
    Put(seed / kSizeTableKeep / table, "the seed own");
    Put(pack / res / table, "the pack raised by an earlier start");   // (the pack won once: its own kept)
    Put(pack / kSizeTableKeep / table, "the pack as shipped");
    const auto line_of = [&](const fs::path& live, const std::string& bytes) {
        return CoopMods::ToUtf8(live.lexically_relative(w.mods)) + " " + std::to_string(bytes.size()) + " " +
               Fnv64Hex(bytes);
    };
    const std::string pack_live = Get(pack / res / table);
    Put(pack / kSizeTableKeep / kSizeTableStamp, "coop-merged 1\nout " + line_of(pack / res / table, pack_live) + "\n");
    Put(buddy / res / table, "buddy's own");
    const auto stamp_seed = [&](const std::string& pack_bytes) {
        Put(seed / kSizeTableKeep / kSizeTableStamp,
            "coop-merged 1\nout " + line_of(seed / res / table, Get(seed / res / table)) + "\nin " +
                line_of(pack / res / table, pack_bytes) + "\nin " + line_of(buddy / res / table, "buddy's own") +
                "\nfit RSDB/ActorInfo.Product.110.rstbl.byml 5040\n");
    };
    stamp_seed("the pack as shipped");   // (merge_tables in_line: the pack's table read as it shipped)
    const std::vector<fs::path> others = OtherSizeTables(w.mods, {});
    CHECK(others.size() == 2);   // (the seed's own is never an input)
    const std::string in = SeedMergedIn(w.mods, seed);
    CHECK(in.rfind("coop-tables 1\n", 0) == 0);
    CHECK(in == MergeInputs(w.mods, others));
    CHECK(in != TablesStamp(w.mods, others));   // (the pack's live table is its earlier raise, not what was merged)
    // A new pack put in (its stamp no longer names it): the merge is stale until the kit merges again.
    Put(pack / res / table, "a new pack");
    CHECK(SeedMergedIn(w.mods, seed) != MergeInputs(w.mods, OtherSizeTables(w.mods, {})));
    stamp_seed("a new pack");   // (the next start's merge)
    CHECK(SeedMergedIn(w.mods, seed) == MergeInputs(w.mods, OtherSizeTables(w.mods, {})));
    // Another mod switched on (or off) since the merge: not the same inputs.
    Put(w.mods / "zz-more" / res / table, "more");
    CHECK(SeedMergedIn(w.mods, seed) != MergeInputs(w.mods, OtherSizeTables(w.mods, {})));
    fs::remove_all(w.mods / "zz-more");
    // The seed built again (its table no longer the one the stamp names): no merge counts.
    Put(seed / res / table, "a new seed");
    CHECK(SeedMergedIn(w.mods, seed).empty());
    // A stamp with no `in` lines (fit_in_place: only raised) is no merge either.
    Put(seed / kSizeTableKeep / kSizeTableStamp,
        "coop-merged 1\nout " + line_of(seed / res / table, "a new seed") + "\nfit RSDB/ActorInfo.Product.110.rstbl.byml 5\n");
    CHECK(SeedMergedIn(w.mods, seed).empty());
    // Scan carries it.
    stamp_seed("a new pack");
    Put(seed / kSeedFile, "S1");
    Put(seed / kPresetFile, "default");
    const std::vector<Built> built = Scan(w.mods);
    REQUIRE(built.size() == 1);
    CHECK(built[0].merged_in == MergeInputs(w.mods, OtherSizeTables(w.mods, {})));
}

// ---- a seed put in by hand that every player has (Nax 2026-11-20: OOTRR built from source, the folder sent by hand) ----

TEST_CASE("rando: a guest keeps the host's hand-put seed only when it has the same one") {
    std::vector<CoopMods::Row> rows = {RowNamed("randomizer-hand", true), RowNamed("randomizer-old", true),
                                       RowNamed("hd-textures", true)};
    Want want;
    want.guest = true;
    want.host_hand = "randomizer-hand";
    // Not known yet: nothing switched (the hash comes, then Check again).
    want.hand_pending = true;
    Plan p = Decide(want, {}, rows);
    CHECK(p.what == Plan::Do::nothing);
    CHECK(p.off.empty());
    // The same files: it stays on, the other seeds go for the host's world (remembered), other mods untouched.
    want.hand_pending = false;
    want.keep = "randomizer-hand";
    p = Decide(want, {}, rows);
    CHECK(p.what == Plan::Do::use);
    CHECK(p.on.empty());
    CHECK(p.off == std::vector<std::string>{"randomizer-old"});
    CHECK(p.remember == p.off);
    CHECK(p.why.find("the same as yours") != std::string::npos);
    // Switched off in the player's Mods list: switched on for the host's world.
    rows[0].on = false;
    p = Decide(want, {}, rows);
    CHECK(p.on == std::vector<std::string>{"randomizer-hand"});
    CHECK(p.remember_on == std::vector<std::string>{"randomizer-hand"});  // off again alone
    want.restore = {"randomizer-hand"};  // off only because an earlier host's world switched it off: on alone too
    p = Decide(want, {}, rows);
    CHECK(p.on == std::vector<std::string>{"randomizer-hand"});
    CHECK(p.remember_on.empty());
    want.restore.clear();
    rows[0].on = true;
    // Not the same, or not there: as before, every seed off for the host's world.
    want.keep.clear();
    p = Decide(want, {}, rows);
    CHECK(p.off == std::vector<std::string>{"randomizer-hand", "randomizer-old"});
    CHECK(p.remember == p.off);
    // The host's Mods-tab seed wins over a hand-put one: the keep is not looked at.
    want = Want{true, "HOST8", "default"};
    want.guest = true;
    want.host_hand = want.keep = "randomizer-hand";
    const std::vector<Built> built{{"randomizer-HOST8", "HOST8", "default", "", true, ""}};
    rows.push_back(RowNamed("randomizer-HOST8", true));
    p = Decide(want, built, rows);
    CHECK(std::find(p.off.begin(), p.off.end(), "randomizer-hand") != p.off.end());
    // Alone (no guest): the keep means nothing, a hand-put seed stays as the Mods tab has it (row 145).
    want = Want{};
    want.keep = "randomizer-hand";
    p = Decide(want, {}, {RowNamed("randomizer-hand", true)});
    CHECK(p.what == Plan::Do::nothing);
    // Alone after a host's world switched it on (kHostOnFile): off again, both lists forgotten.
    want.host_on = {"randomizer-hand"};
    p = Decide(want, {}, {RowNamed("randomizer-hand", true)});
    CHECK(p.off == std::vector<std::string>{"randomizer-hand"});
    CHECK(p.forget);
    // Our own switch on alone: its seed plays, the list is forgotten too.
    want = Want{true, "MINE1", "default"};
    want.host_on = {"randomizer-hand"};
    p = Decide(want, {{"randomizer-MINE1", "MINE1", "default", "", true}},
               {RowNamed("randomizer-MINE1", true), RowNamed("randomizer-hand", true)});
    CHECK(p.off == std::vector<std::string>{"randomizer-hand"});
    CHECK(p.forget);
}

TEST_CASE("rando: the hand-put seed's value on the wire") {
    const std::string hash = "0123456789abcdef";
    const std::string value = HandSeedValue(hash, "randomizer-NAX1");
    CHECK(value == "0123456789abcdef randomizer-NAX1");
    std::string h, f;
    REQUIRE(ParseHandSeed(value, &h, &f));
    CHECK(h == hash);
    CHECK(f == "randomizer-NAX1");
    CHECK(ParseHandSeed("0123456789abcdef randomizer-with space", &h, &f));
    CHECK(f == "randomizer-with space");
    CHECK(HandSeedValue("", "randomizer-NAX1").empty());                         // no hash: nothing sent
    CHECK(HandSeedValue(hash, "hd-textures").empty());                           // not a seed folder
    CHECK(HandSeedValue(hash, "randomizer-" + std::string(300, 'x')).empty());  // over the value limit
    CHECK_FALSE(ParseHandSeed("0123456789ABCDEF randomizer-NAX1", &h, &f));      // upper-case hex
    CHECK_FALSE(ParseHandSeed("0123456789abcdef hd-textures", &h, &f));
    CHECK_FALSE(ParseHandSeed("0123456789abcdef randomizer-a/../b", &h, &f));
    CHECK_FALSE(ParseHandSeed("0123456789abcdef randomizer-a\\b", &h, &f));
    CHECK_FALSE(ParseHandSeed("0123456789abcdef", &h, &f));
    CHECK_FALSE(ParseHandSeed("", &h, &f));
}

TEST_CASE("rando: two copies of a seed match by their files, also after the kit merged one") {
    const fs::path base = ModTestDir("coop-rando-hand-hash");
    const auto seed = [&](const std::string& name) {
        const fs::path d = base / name;
        Put(d / "romfs" / "Event" / "Flow.bfevfl.zs", "chest: hookshot");
        Put(d / "romfs" / "System" / "Resource" / "T.rsizetable.zs", "own table");
        Put(d / "romfs" / "RSDB" / "ActorInfo.Product.rstbl.byml.zs", "own rows");
        Put(d / kSeedFile, "NAX1\n");
        return d;
    };
    const fs::path a = seed("a"), b = seed("b");
    const std::string ha = SeedFilesHash(a);
    CHECK(ha.size() == 16);
    CHECK(SeedFilesHash(b) == ha);
    // The kit's start merged b: its table and actor rows rewritten, its own kept beside, its marks written.
    Put(b / "_coop-size-table" / "T.rsizetable.zs", "own table");
    Put(b / "romfs" / "System" / "Resource" / "T.rsizetable.zs", "merged table");
    PutKeptStamp(b, fs::path("_coop-size-table") / "merged.txt", "coop-merged 1",
                 fs::path("System") / "Resource" / "T.rsizetable.zs");
    Put(b / "_coop-rows" / "ActorInfo.Product.rstbl.byml.zs", "own rows");
    Put(b / "romfs" / "RSDB" / "ActorInfo.Product.rstbl.byml.zs", "merged rows");
    PutKeptStamp(b, fs::path("_coop-rows") / "ActorInfo.Product.rstbl.byml.zs.txt", "coop-rows 1",
                 fs::path("RSDB") / "ActorInfo.Product.rstbl.byml.zs");
    Put(b / kMergedFile, "coop-merged 1\n");
    Put(b / kRowsFile, "coop-rows 1\n");
    Put(b / kSeedFile, "other word\n");  // (outside romfs: not counted)
    CHECK(SeedFilesHash(b) == ha);
    // Another world: one byte of one file, a file more, or a file renamed.
    const fs::path c = seed("c");
    Put(c / "romfs" / "Event" / "Flow.bfevfl.zs", "chest: hookshoT");
    CHECK(SeedFilesHash(c) != ha);
    const fs::path d = seed("d");
    Put(d / "romfs" / "Event" / "More.bin", "");
    CHECK(SeedFilesHash(d) != ha);
    const fs::path e = seed("e");
    fs::rename(e / "romfs" / "Event" / "Flow.bfevfl.zs", e / "romfs" / "Event" / "Flow2.bfevfl.zs");
    CHECK(SeedFilesHash(e) != ha);
    // A table kept for a file of another name does not stand in for it.
    const fs::path g = seed("g");
    Put(g / "_coop-size-table" / "Other.rsizetable.zs", "own table");
    CHECK(SeedFilesHash(g) == ha);
    // Nothing to compare, or stopped.
    CHECK(SeedFilesHash(base / "none").empty());
    const std::function<bool()> stop = [] { return true; };
    CHECK(SeedFilesHash(a, &stop).empty());
}

TEST_CASE("rando: the seed this run plays is a hand-put one only when not ours") {
    CoopMods::Row hand = RowNamed("randomizer-hand", true);
    hand.on_now = true;
    CoopMods::Row mine = RowNamed("randomizer-MINE1", true);
    mine.on_now = true;
    const std::vector<Built> built{{"randomizer-MINE1", "MINE1", "default", "", true, ""},
                                   {"randomizer-hand", "HAND", "", "", true, ""}};
    CHECK(HandPlaying(built, {RowNamed("hd", true), hand}) == "randomizer-hand");
    CHECK(HandPlaying({}, {hand}) == "randomizer-hand");  // (no coop-seed.txt: from OOTRR's page, still a seed folder)
    CHECK(HandPlaying(built, {mine, hand}).empty());       // our seed wins: the host's Mods-tab seed is sent instead
    CHECK(HandPlaying(built, {hand, mine}) == "randomizer-hand");
    hand.on_now = false;  // switched on after this run started
    CHECK(HandPlaying(built, {hand}).empty());
}

TEST_CASE("rando: the chat lines about the host's hand-put seed are plain and fit") {
    for (const HandMatch m : {HandMatch::same, HandMatch::missing, HandMatch::different}) {
        const std::string line = HandLine(m, "randomizer-NAX1", false);
        CHECK(line.find("randomizer-NAX1") != std::string::npos);
        CHECK(line.find(":\\") == std::string::npos);
        const std::string tell = HandTellLine(m, "randomizer-NAX1");
        CHECK(tell.size() <= kTellChars);
        CHECK(tell.find("randomizer-NAX1") != std::string::npos);
    }
    CHECK(HandLine(HandMatch::missing, "randomizer-NAX1", false).find("don't have") != std::string::npos);
    CHECK(HandLine(HandMatch::different, "randomizer-NAX1", false).find("not the same as the host's") !=
          std::string::npos);
    CHECK(HandLine(HandMatch::same, "randomizer-NAX1", true).find("RESTART") != std::string::npos);
    CHECK(HandTellLine(HandMatch::missing, std::string(400, 'x')).size() <= kTellChars);
}

TEST_CASE("rando: a host playing a hand-put seed sends it once its files are hashed, not as a guest") {
    World w;
    Put(w.mods / "randomizer-hand" / kSeedFile, "HAND\n");
    Put(w.mods / "randomizer-hand" / "romfs" / "System" / "a.bin", "seeded");
    PlaysSeed(w, "randomizer-hand", 8);
    CoopMods::Loader loader(w.mods, {nullptr, 8, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    rando.Wait();
    REQUIRE(On(loader, "randomizer-hand"));  // row 145: a host's own hand-put seed stays on
    CHECK_FALSE(rando.HandValue());          // hashing now
    rando.Wait();
    CHECK(rando.HandValue() == std::optional<std::string>(
                                   HandSeedValue(SeedFilesHash(w.mods / "randomizer-hand"), "randomizer-hand")));
    loader.SetHostValues(std::vector<CoopMods::SharedValue>{});  // a guest in another host's world: sends nothing
    CHECK_FALSE(rando.HandValue());
}

TEST_CASE("rando: a host playing its own built seed sends no hand-put seed") {
    World w;
    Put(w.mods / "randomizer-MINE1" / kSeedFile, "MINE1\n");
    Put(w.mods / "randomizer-MINE1" / kPresetFile, "default\n");
    Put(w.mods / "randomizer-MINE1" / "romfs" / "System" / "a.bin", "seeded");
    PlaysSeed(w, "randomizer-MINE1", 8);
    CoopMods::Loader loader(w.mods, {nullptr, 8, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    rando.Wait();
    CHECK_FALSE(rando.HandValue());
    rando.Wait();
    CHECK_FALSE(rando.HandValue());
}

namespace {
struct HandGuest {
    World w;
    std::vector<std::string> told;
    std::mutex told_mutex;
    std::optional<CoopMods::Loader> loader;
    std::optional<Rando> rando;
    explicit HandGuest(bool on) {
        Put(w.mods / "randomizer-hand" / kSeedFile, "HAND\n");
        Put(w.mods / "randomizer-hand" / "romfs" / "System" / "a.bin", "seeded");
        Put(w.mods / "randomizer-mine" / kSeedFile, "MINE\n");
        Put(w.mods / "randomizer-mine" / "romfs" / "System" / "a.bin", "mine");
        loader.emplace(w.mods, CoopMods::Loader::Hooks{nullptr, 1, nullptr, nullptr});
        loader->Start();
        if (!on) REQUIRE(loader->SetOn("randomizer-hand", false));
        Rando::Hooks hooks = w.Hooks();
        hooks.tell_others = [this](const std::string& line) {
            const std::lock_guard lock(told_mutex);
            told.push_back(line);
            return true;
        };
        rando.emplace(*loader, hooks);
        rando->Start();
        rando->Wait();
        (void)rando->TakeLines();
    }
    ~HandGuest() { rando.reset(); }  // (before the loader it holds)
    void Host(const std::string& value) {
        loader->SetHostValues(std::vector<CoopMods::SharedValue>{{kId, kHandSeedKey, value}});
        rando->Recheck();
        rando->Wait();
    }
};
}  // namespace

TEST_CASE("rando: a guest with the host's hand-put seed plays it, its other seeds go for the host's world") {
    HandGuest g(true);
    g.Host(HandSeedValue(SeedFilesHash(g.w.mods / "randomizer-hand"), "randomizer-hand"));
    CHECK(On(*g.loader, "randomizer-hand"));
    CHECK_FALSE(On(*g.loader, "randomizer-mine"));
    const auto lines = g.rando->TakeLines();
    CHECK(std::find(lines.begin(), lines.end(), HandLine(HandMatch::same, "randomizer-hand", false)) != lines.end());
    CHECK(g.told.empty());  // nothing to tell the host
    g.rando->Recheck();     // joined again: said once
    g.rando->Wait();
    CHECK(g.rando->TakeLines().empty());
    g.loader->SetHostValues(std::nullopt);  // alone again: its own seeds back
    g.rando->Recheck();
    g.rando->Wait();
    CHECK(On(*g.loader, "randomizer-mine"));
    CHECK(On(*g.loader, "randomizer-hand"));
}

TEST_CASE("rando: a guest that has the host's hand-put seed switched off gets it on, and a restart line") {
    HandGuest g(false);
    g.Host(HandSeedValue(SeedFilesHash(g.w.mods / "randomizer-hand"), "randomizer-hand"));
    CHECK(On(*g.loader, "randomizer-hand"));
    const auto lines = g.rando->TakeLines();
    CHECK(std::find(lines.begin(), lines.end(), HandLine(HandMatch::same, "randomizer-hand", true)) != lines.end());
    CHECK(fs::is_regular_file(g.w.mods / kFolder / kHostOnFile));
    g.loader->SetHostValues(std::nullopt);  // alone again: off, as the player had it
    g.rando->Recheck();
    g.rando->Wait();
    CHECK_FALSE(On(*g.loader, "randomizer-hand"));
    CHECK(On(*g.loader, "randomizer-mine"));
    CHECK_FALSE(fs::exists(g.w.mods / kFolder / kHostOnFile));
}

TEST_CASE("rando: a guest with another copy, or none, of the host's hand-put seed plays without it, both chats say so") {
    {
        HandGuest g(true);
        g.Host(HandSeedValue("0000000000000000", "randomizer-hand"));
        CHECK_FALSE(On(*g.loader, "randomizer-hand"));
        CHECK(fs::is_regular_file(g.w.mods / kFolder / kHostOffFile));  // back on alone, as before
        const auto lines = g.rando->TakeLines();
        CHECK(std::find(lines.begin(), lines.end(), HandLine(HandMatch::different, "randomizer-hand", false)) !=
              lines.end());
        CHECK(g.told == std::vector<std::string>{HandTellLine(HandMatch::different, "randomizer-hand")});
        g.rando->Recheck();
        g.rando->Wait();
        CHECK(g.told.size() == 1);  // told once
        g.loader->SetHostValues(std::nullopt);
        g.rando->Recheck();
        g.rando->Wait();
        CHECK(On(*g.loader, "randomizer-hand"));
    }
    {
        HandGuest g(true);
        g.Host(HandSeedValue("0123456789abcdef", "randomizer-NAX1"));
        CHECK_FALSE(On(*g.loader, "randomizer-hand"));
        const auto lines = g.rando->TakeLines();
        CHECK(std::find(lines.begin(), lines.end(), HandLine(HandMatch::missing, "randomizer-NAX1", false)) !=
              lines.end());
        CHECK(g.told == std::vector<std::string>{HandTellLine(HandMatch::missing, "randomizer-NAX1")});
    }
}

TEST_CASE("rando: a hand-put seed's size table that wins counts as an outside mod's, our seed's does not") {
    World w;
    Put(w.mods / "randomizer-hand" / kTable, "hand");
    Put(w.mods / "randomizer-MINE1" / kTable, "mine");
    Put(w.mods / "randomizer-MINE1" / kPresetFile, "default\n");
    Put(w.mods / kPackFolder / kTable, "puppet");
    const std::string pack = "contents\\0400486024DEC000\\coop-puppet";
    const std::vector<std::string> hand_wins{pack, "randomizer-hand"}, mine_wins{pack, "randomizer-MINE1"};
    CHECK(OutsideSizeTable(w.mods, {}, &hand_wins) == std::optional<std::string>("randomizer-hand"));
    CHECK_FALSE(OutsideSizeTable(w.mods, {}, &mine_wins));
}

// Row 274: one seed built on one kit by two players hashes alike in co-op (ShareStandIn), whatever each PC merged into
// it: its size table (OOTRR builds it beside the other mods' tables, e.g. Character Select's own looks; the button
// prompts and the kit's start merge into it) and the files the kit merged the puppet pack's rows into (kept copies).
TEST_CASE("rando: a seed's co-op hash leaves out its size table and reads the kit's kept copies (row 274)") {
    const fs::path base = ModTestDir("coop-rando-share-hash");
    const fs::path table = fs::path("System") / "Resource" / "ResourceSizeTable.Product.111.Nin_Ounce_NVN2.rsizetable.zs";
    const fs::path rows = fs::path("RSDB") / "ActorInfo.Product.111.rstbl.byml.zs";
    const auto pc = [&](const std::string& name, const std::string& chest, const std::string& sizes) {
        const fs::path mods = base / name;
        const fs::path seed = mods / "randomizer-utnqymaageg5";
        Put(seed / "romfs" / "Event" / "Flow.bfevfl.zs", chest);
        Put(seed / "romfs" / rows, "actor rows");
        Put(seed / "romfs" / table, sizes);
        Put(seed / kSeedFile, "UTNQYMAAGEG5\n");
        return mods;
    };
    const auto hash = [](const fs::path& mods, bool stand_in) {
        const std::vector<CoopMods::Mod> found = CoopMods::Scan(mods);
        const auto m = std::find_if(found.begin(), found.end(),
                                    [](const CoopMods::Mod& x) { return x.name == "randomizer-utnqymaageg5"; });
        REQUIRE(m != found.end());
        const CoopMods::StandIn pick = [&](const fs::path& file, const std::string& key) {
            return ShareStandIn(m->folder, file, key);
        };
        return CoopMods::HashMod(*m, nullptr, stand_in ? &pick : nullptr).value().game_files;
    };
    const fs::path a = pc("a", "chest: hookshot", "sizes with Character Select (player A's looks)");
    const fs::path b = pc("b", "chest: hookshot", "sizes with Character Select (player B's looks), prompts");
    CHECK(hash(a, false) != hash(b, false));  // (before: the line said 'built unlike the host's' every time)
    CHECK(hash(a, true) == hash(b, true));
    // B's kit start merged the puppet pack's rows into the seed and kept its own copy, with the stamp naming the merge.
    const fs::path b_seed = b / "randomizer-utnqymaageg5";
    Put(b_seed / "_coop-rows" / rows.filename(), "actor rows");
    Put(b_seed / "romfs" / rows, "actor rows + puppet rows");
    PutKeptStamp(b_seed, fs::path("_coop-rows") / (rows.filename().string() + ".txt"), "coop-rows 1", rows);
    CHECK(hash(a, true) == hash(b, true));
    // Another world (other items in chests) still differs, and so do the seed's own rows.
    CHECK(hash(a, true) != hash(pc("c", "chest: bombs", "sizes"), true));
    const fs::path d = pc("d", "chest: hookshot", "sizes");
    Put(d / "randomizer-utnqymaageg5" / "romfs" / rows, "other actor rows");
    CHECK(hash(a, true) != hash(d, true));
    // Only size tables are left out: another file in System/Resource still counts.
    const fs::path e = pc("e", "chest: hookshot", "sizes");
    Put(e / "randomizer-utnqymaageg5" / "romfs" / "System" / "Resource" / "Other.bin", "x");
    CHECK(hash(a, true) != hash(e, true));
    // The same for any mod (not only seeds): e.g. Character Select's own size table.
    const fs::path f = base / "f" / "OoT Character Select" / "romfs";
    Put(f / table, "one PC's sizes");
    CHECK_FALSE(ShareStandIn(base / "f" / "OoT Character Select", f / table,
                             "system/resource/resourcesizetable.product.111.nin_ounce_nvn2.rsizetable.zs"));
    CHECK(ShareStandIn(base / "f" / "OoT Character Select" / "", f / "Event" / "x", "event/x") == f / "Event" / "x");
}

// design-mods-in-multiplayer-0152 phase 3: the kit's start gives a mod's Link model co-op's own tunic names
// (merge_tables.py merge_self_models); the mod's own copy stands for it, so the mod is the same with and without that.
TEST_CASE("rando: a mod whose Link model the kit rewrote hashes as the mod shipped it") {
    const fs::path base = ModTestDir("coop-rando-share-models");
    const fs::path model = fs::path("Model") / "Player_Child.Player_Child.bfres.zs";
    const auto mod = [&](const fs::path& folder, const std::string& bytes) {
        Put(folder / "romfs" / model, bytes);
        Put(folder / "romfs" / "RSDB" / "Tag.Product.110.rstbl.byml.zs", "rows");
        return folder;
    };
    const auto rewrite = [&](const fs::path& mods, const std::string& name) {
        const fs::path folder = mods / name;
        Put(folder / "_coop-models" / model, Get(folder / "romfs" / model));
        const std::string bytes = "with co-op's tunic names";
        Put(folder / "romfs" / model, bytes);
        fs::path stamp = folder / "_coop-models" / model;
        Put(stamp += ".txt", "coop-models 1\nout " + name + "/romfs/" + model.generic_string() + " " +
                                 std::to_string(bytes.size()) + " " + Fnv64Hex(bytes) + "\n");
    };
    const auto hash = [](const fs::path& folder) {
        CoopMods::Mod m;
        m.folder = folder;
        m.has_romfs = true;
        const CoopMods::StandIn pick = [&](const fs::path& file, const std::string& key) {
            return ShareStandIn(folder, file, key);
        };
        return CoopMods::HashMod(m, nullptr, &pick).value().game_files;
    };
    const auto shipped = hash(mod(base / "a" / "Tall Link", "the mod's model"));
    const fs::path b = mod(base / "b" / "Tall Link", "the mod's model");
    rewrite(base / "b", "Tall Link");
    CHECK(hash(b) == shipped);
    CHECK(hash(b / "") == shipped);
    // Under another folder name, below contents/<title id>/ (the stamp names the file from the mods folder).
    const std::string deep = "contents/0400486024DEC000/tall-link-v2";
    const fs::path c = mod(base / "c" / deep, "the mod's model");
    rewrite(base / "c", deep);
    CHECK(hash(c) == shipped);
    // A new copy of the mod put in since: the stamp names another file, the model itself counts.
    Put(b / "romfs" / model, "a newer model");
    CHECK(hash(b) == hash(mod(base / "d" / "Tall Link", "a newer model")));
    CHECK(hash(b) != shipped);

    // The mark: another way for each mod with such a model, rewritten here or not; seeds and Character Select as before.
    namespace proto = coop::protocol;
    CHECK(ShareHashWay(base / "a" / "Tall Link") == proto::kHashWayModels);
    CHECK(ShareHashWay(c) == proto::kHashWayModels);
    CHECK(ShareHashWay(c / "") == proto::kHashWayModels);
    const fs::path rows = base / "e" / "Rows";
    Put(rows / "romfs" / "RSDB" / "Tag.Product.110.rstbl.byml.zs", "rows");
    CHECK(ShareHashWay(rows) == proto::kHashWay);
    const fs::path seed = mod(base / "e" / "randomizer-abc", "the mod's model");
    rewrite(base / "e", "randomizer-abc");
    CHECK(ShareHashWay(seed) == proto::kHashWay);
    CHECK(ShareStandIn(seed, seed / "romfs" / model, "model/player_child.player_child.bfres.zs") == seed / "romfs" / model);
    CHECK(ShareHashWay(mod(base / "e" / "OoT Character Select", "x")) == proto::kHashWay);
}

// A #98 (row 274's related case): Character Select's look files are each player's own (its NPC part is an opt-in
// download; its looks differ per PC), so two players with it are not told 'your files differ'; what changes the game
// (its menus, saved values, actor tables, text, packs) still counts. Other mods' look files still count.
TEST_CASE("rando: Character Select's look files are left out of the co-op hash, its game files count (row 274)") {
    CHECK(IsCharacterSelectFolder("OoT Character Select"));
    CHECK(IsCharacterSelectFolder("my CHARACTER SELECT v2"));
    CHECK_FALSE(IsCharacterSelectFolder("randomizer-utnqymaageg5"));
    CHECK_FALSE(IsCharacterSelectFolder("CharacterSelect"));
    CHECK(IsLookFile("tex/angin_tile_a_dark_ac3.bntx.zs"));
    CHECK(IsLookFile("model/player_child.player_child.bfres.zs"));
    CHECK(IsLookFile("phive/cloth/player_adult_cac.nin_ounce_nvn2.bphcl"));
    CHECK_FALSE(IsLookFile("phive/shape/dungeon_wall.bphsh"));  // (collision: it changes the world)
    CHECK(IsLookFile("sound/resource/playervoice_adult_x.bars.zs"));
    CHECK_FALSE(IsLookFile("ui/layoutarchivecategory.product.100.byml.zs"));
    CHECK_FALSE(IsLookFile("pack/actor/player_child.pack.zs"));
    CHECK_FALSE(IsLookFile("texture/x"));  // (only the folders themselves)

    const fs::path base = ModTestDir("coop-rando-share-charsel");
    const auto pc = [&](const std::string& name, const std::string& folder, const std::string& look,
                        const std::string& menu, bool npc_part) {
        const fs::path mod = base / name / folder;
        Put(mod / "romfs" / "Tex" / "Mt_Boots_Player_Adult_Ac6.bntx.zs", look);
        Put(mod / "romfs" / "Model" / "Player_Child.Player_Child.bfres.zs", "model " + look);
        Put(mod / "romfs" / "Sequence" / "CharacterMenu.module.ainb", menu);
        Put(mod / "romfs" / "GameData" / "GameDataList.Product.110.byml.zs", "saved values");
        Put(mod / "romfs" / "Pack" / "Actor" / "Player_Child.pack.zs", "pack");
        if (npc_part) {
            Put(mod / "romfs" / "Tex" / "Npc_A.bntx.zs", "npc");
            Put(mod / "romfs" / "Sound" / "Resource" / "PlayerVoice_Adult_X.bars.zs", "voice");
            Put(mod / "romfs" / "Phive" / "Cloth" / "Player_Adult_CAC.Nin_Ounce_NVN2.bphcl", "cloth");
        }
        return base / name;
    };
    const auto hash = [](const fs::path& mods, const std::string& folder) {
        const std::vector<CoopMods::Mod> found = CoopMods::Scan(mods);
        const auto m = std::find_if(found.begin(), found.end(), [&](const CoopMods::Mod& x) { return x.name == folder; });
        REQUIRE(m != found.end());
        const CoopMods::StandIn pick = [&](const fs::path& file, const std::string& key) {
            return ShareStandIn(m->folder, file, key);
        };
        return CoopMods::HashMod(*m, nullptr, &pick).value().game_files;
    };
    const std::string cs = "OoT Character Select";
    const auto a = hash(pc("a", cs, "player A's boots", "menu", false), cs);
    CHECK(a == hash(pc("b", cs, "player B's boots", "menu", true), cs));  // other looks, NPC part opted in
    CHECK(a != hash(pc("c", cs, "player A's boots", "another menu", false), cs));  // the game's menu differs
    // GameData merged by the kit: its kept copy stands for it (the same as a seed's).
    const fs::path d = pc("d", cs, "boots", "menu", false);
    const fs::path d_mod = d / cs;
    const fs::path gd = fs::path("GameData") / "GameDataList.Product.110.byml.zs";
    Put(d_mod / "_coop-gamedata" / gd.filename(), "saved values");
    Put(d_mod / "romfs" / gd, "saved values + pack's");
    PutKeptStamp(d_mod, fs::path("_coop-gamedata") / (gd.filename().string() + ".txt"), "coop-gamedata 1", gd);
    CHECK(a == hash(d, cs));
    // A collision shape in Character Select still counts (only Phive/Cloth is a look).
    const fs::path g = pc("g", cs, "boots", "menu", false);
    Put(g / cs / "romfs" / "Phive" / "Shape" / "Wall.bphsh", "wall");
    CHECK(a != hash(g, cs));
    // A renamed Character Select is known by its own files (characters.json, or the kit's coop-charsel.txt): its looks
    // are still left out.
    const fs::path h = pc("h", "CS", "player A's boots", "menu", false);
    const fs::path i = pc("i", "CS", "player B's boots", "menu", true);
    CHECK(hash(h, "CS") != hash(i, "CS"));  // (not known yet: a plain mod)
    Put(h / "CS" / "characters.json", "{}");
    Put(i / "CS" / "characters.json", "{}");
    CHECK(hash(h, "CS") == hash(i, "CS"));
    CHECK(IsCharacterSelectMod(h / "CS"));
    const fs::path j = base / "j" / "OoT_CS";
    Put(j / "coop-charsel.txt", "v0.2.2 - - - ui cz2\n");
    CHECK(IsCharacterSelectMod(j));
    CHECK_FALSE(IsCharacterSelectMod(base / "e" / "Hylian Tunics"));
    // Another mod's textures are its content: they still count.
    const std::string other = "Hylian Tunics";
    CHECK(hash(pc("e", other, "red", "menu", false), other) != hash(pc("f", other, "blue", "menu", false), other));
}

namespace {
const fs::path kLayouts = fs::path("UI") / "Layout2Archive" / "Common.Product.100.Nin_Ounce_NVN2.blarc.zs";

// The kit's merge of the winner's layout archive: its own copy kept, and the stamp naming the file as it is now.
void MarkLayouts(const fs::path& mods, const std::string& mod, const std::string& more = "") {
    Put(mods / mod / "_coop-archives" / kLayouts, "the mod's own copy");
    fs::path stamp = mods / mod / "_coop-archives" / kLayouts;
    // (`out` is the path from the mods folder, as merge_tables.py writes it: the pack's own folder is two levels down)
    const std::string bytes = Get(mods / mod / "romfs" / kLayouts);
    Put(stamp += ".txt", "coop-members 8\nout " + mod + "/romfs/" + kLayouts.generic_string() + " " +
                             std::to_string(bytes.size()) + " " + Fnv64Hex(bytes) + "\n" + more);
}
}  // namespace

TEST_CASE("rando (row 288): a layout archive that wins without the Characters page's layouts is found") {
    World w;
    const std::string pack = "contents\\0400486024DEC000\\coop-puppet";
    Put(w.mods / kPackFolder / "romfs" / kLayouts, "game layouts + co-op's");
    Put(w.mods / "OoT Character Select" / "romfs" / kLayouts, "game layouts + the Characters page's");
    Put(w.mods / "randomizer-S1" / "romfs" / kLayouts, "game layouts, the seed's");
    Put(w.mods / "aaa-textures" / "romfs" / "UI" / "Layout2Archive" / "Other.Product.100.blarc.zs", "not the menus'");
    using Order = std::vector<std::string>;
    using Code = CharactersCode;
    // The seed made in the game sorts last: its whole archive is the one read, the page's layouts are not in the game.
    const Order seed_last{pack, "aaa-textures", "OoT Character Select", "randomizer-S1"};
    CHECK(OutsideLayouts(w.mods, {}, &seed_last, Code::character_select) == std::optional<std::string>("randomizer-S1"));
    CHECK(OutsideLayouts(w.mods, {}, &seed_last, Code::pack) == std::optional<std::string>("randomizer-S1"));
    CHECK_FALSE(OutsideLayouts(w.mods, {}, &seed_last, Code::none));   // (no Characters code in the game: no page)
    // The page's own mod wins: its layouts are the ones read.
    const Order charsel_last{pack, "randomizer-S1", "OoT Character Select"};
    CHECK_FALSE(OutsideLayouts(w.mods, {}, &charsel_last, Code::character_select));
    // ... but co-op's own page (the pack's code) would lack its layouts there.
    CHECK(OutsideLayouts(w.mods, {}, &charsel_last, Code::pack) == std::optional<std::string>("OoT Character Select"));
    const Order pack_last{"randomizer-S1", pack};
    CHECK_FALSE(OutsideLayouts(w.mods, {}, &pack_last, Code::pack));
    // A mod without the menus' archive never wins it; with no mod over the pack nothing is outside.
    const Order no_seed{pack, "aaa-textures"};
    CHECK_FALSE(OutsideLayouts(w.mods, {}, &no_seed, Code::pack));
    // Character Select's code built in but his mod not among the mods read: his screens are gone too, no page.
    const Order no_charsel{pack, "randomizer-S1"};
    CHECK_FALSE(OutsideLayouts(w.mods, {}, &no_charsel, Code::character_select));
    CHECK(OutsideLayouts(w.mods, {}, &no_charsel, Code::pack));
    // Hookshot's own order (no list): by name, the last wins.
    CHECK(OutsideLayouts(w.mods, {Indexed("OoT Character Select"), Indexed("randomizer-S1")}, nullptr,
                         Code::character_select) == std::optional<std::string>("randomizer-S1"));
    CHECK_FALSE(OutsideLayouts(w.mods, {Indexed("OoT Character Select"), Indexed("aaa-textures")}, nullptr,
                               Code::character_select));
    CHECK_FALSE(OutsideLayouts(w.mods, {Indexed("aaa-textures")}, nullptr, Code::pack));
    // The kit's start merged every mod's layouts into the winner: trusted while its stamp names the file as it is.
    MarkLayouts(w.mods, "randomizer-S1");
    CHECK_FALSE(OutsideLayouts(w.mods, {}, &seed_last, Code::character_select));
    CHECK_FALSE(OutsideLayouts(w.mods, {}, &seed_last, Code::pack));
    Put(w.mods / "randomizer-S1" / "romfs" / kLayouts, "a new seed made in the same folder");
    CHECK(OutsideLayouts(w.mods, {}, &seed_last, Code::character_select));
    // A renamed Character Select is still the page's mod (its characters.json).
    Put(w.mods / "CS" / "characters.json", "{}");
    Put(w.mods / "CS" / "romfs" / kLayouts, "game layouts + the Characters page's");
    const Order renamed_last{pack, "randomizer-S1", "CS"};
    CHECK_FALSE(OutsideLayouts(w.mods, {}, &renamed_last, Code::character_select));
    CHECK(LayoutsLine(std::string(80, 'x')).size() <= 300);
}

TEST_CASE("rando: a - menu without co-op's tabs where they should be holds the Characters page") {
    World w;
    const std::string pack = "contents\\0400486024DEC000\\coop-puppet";
    Put(w.mods / kPackFolder / "romfs" / kLayouts, "game layouts + co-op's");
    Put(w.mods / "OoT Character Select" / "romfs" / kLayouts, "game layouts + the Characters page's");
    using Order = std::vector<std::string>;
    using Code = CharactersCode;
    const Order pack_last{pack}, charsel_last{pack, "OoT Character Select"};
    CHECK_FALSE(LayoutsWithOurs(w.mods, {}, &pack_last, Code::pack));   // (a pack that does not say it has the tabs)
    Put(w.mods / kPackFolder / "coop_puppet.json", "{\"pause_menu\": [\"x\"], \"minus_tabs\": false}");
    CHECK_FALSE(LayoutsWithOurs(w.mods, {}, &pack_last, Code::pack));   // (made without the tab)
    Put(w.mods / kPackFolder / "coop_puppet.json", "{\n \"minus_tabs\": true,\n \"coop_screen\": false}");
    CHECK(LayoutsWithOurs(w.mods, {}, &pack_last, Code::pack) == std::optional<std::string>(pack));
    MarkLayouts(w.mods, kPackFolder);   // (merged by the kit over the pack, its strip edit failed: the stamp counts)
    CHECK_FALSE(LayoutsWithOurs(w.mods, {}, &pack_last, Code::pack));
    MarkLayouts(w.mods, kPackFolder, "fit x 1\ntabs co-op\n");
    CHECK(LayoutsWithOurs(w.mods, {}, &pack_last, Code::pack) == std::optional<std::string>(pack));
    CHECK_FALSE(LayoutsWithOurs(w.mods, {}, &pack_last, Code::none));
    // His own copy, not merged (the game started without the kit): no tabs of ours expected, his page works.
    CHECK_FALSE(LayoutsWithOurs(w.mods, {}, &charsel_last, Code::character_select));
    const auto run = [&](bool expect_held) {
        CoopMods::Loader loader(w.mods, {nullptr, 7, nullptr, nullptr});
        loader.Start();
        Rando::Hooks h = w.Hooks();
        h.characters_code = [] { return Code::character_select; };
        Rando rando(loader, h);
        rando.Start();
        rando.Wait();
        CHECK_FALSE(rando.LayoutsMissing());
        CHECK(rando.StripWithoutOurs() == expect_held);
        CHECK(rando.LayoutsMissing() == expect_held);
        CHECK_FALSE(rando.StripWithoutOurs());   // (once)
    };
    run(false);
    // Merged by the kit without our tabs (the pack off or without the tab, or a strip edit that failed): not held.
    MarkLayouts(w.mods, "OoT Character Select", "fit x 1\n");
    CHECK_FALSE(LayoutsWithOurs(w.mods, {}, &charsel_last, Code::character_select));
    run(false);
    // Merged with ours in it; the game showing none reads some other file (a seed that loads last).
    MarkLayouts(w.mods, "OoT Character Select", "fit x 1\ntabs co-op\n");
    CHECK(LayoutsWithOurs(w.mods, {}, &charsel_last, Code::character_select) ==
          std::optional<std::string>("OoT Character Select"));
    run(true);
}

TEST_CASE("rando (fix-ootrr-menu-3): a - menu without the way to the Characters page holds the page and says so") {
    World w;
    const fs::path menu = fs::path("Sequence") / "MinusMenu.module.ainb";
    using Code = CharactersCode;
    PlaysSeed(w, "randomizer-S1", 7);
    const auto held = [&](Code code, std::vector<std::string>& said) {
        CoopMods::Loader loader(w.mods, {nullptr, 7, nullptr, nullptr});
        loader.Start();
        Rando::Hooks h = w.Hooks();
        h.characters_code = [code] { return code; };
        Rando rando(loader, h);
        rando.Start();
        rando.Wait();
        rando.TakeLines();
        rando.SayLayouts();   // (the page asked for)
        said = rando.TakeLines();
        return rando.LayoutsMissing();
    };
    std::vector<std::string> said;
    const std::string line = ChatSafe(MenuWithoutPageLine("randomizer-S1"), 300);
    CHECK(line.find("Start Squadala") != std::string::npos);   // (not cut off)
    Put(w.mods / kPackFolder / "romfs" / menu, "nodes, CharacterMenu.module, nodes");
    CHECK_FALSE(held(Code::pack, said));                       // only the pack's own: the way is there
    Put(w.mods / "randomizer-S1" / "romfs" / menu, "the seed's nodes");
    CHECK(held(Code::pack, said));
    CHECK(Count(said, line) == 1);
    CHECK_FALSE(held(Code::none, said));                       // (no Characters code in the game: no page)
    Put(w.mods / "randomizer-S1" / "romfs" / menu, "the seed's nodes, CharacterMenu.module");   // merged by the kit
    CHECK_FALSE(held(Code::pack, said));
    CHECK(Count(said, line) == 0);
}

TEST_CASE("rando (row 288): a run without the Characters page's layouts says so and holds the page") {
    World w;
    Put(w.mods / kPackFolder / "romfs" / kLayouts, "game layouts + co-op's");
    Put(w.mods / "randomizer-S1" / "romfs" / kLayouts, "game layouts, the seed's");
    PlaysSeed(w, "randomizer-S1", 7);
    const auto hooks = [&](CharactersCode code) {
        Rando::Hooks h = w.Hooks();
        h.characters_code = [code] { return code; };
        return h;
    };
    {
        CoopMods::Loader loader(w.mods, {nullptr, 7, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, hooks(CharactersCode::pack));
        rando.Start();
        rando.Wait();
        CHECK(rando.LayoutsMissing());
        const std::string line = ChatSafe(LayoutsLine("randomizer-S1"), 300);
        CHECK(line.find("the Characters page is held") != std::string::npos);
        CHECK(Count(rando.TakeLines(), line) == 1);
        rando.SayLayouts();   // (the page asked for: said again)
        CHECK(Count(rando.TakeLines(), line) == 1);
    }
    {   // (no Characters code in the game, or no hook: nothing held, nothing said)
        CoopMods::Loader loader(w.mods, {nullptr, 7, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        CHECK_FALSE(rando.LayoutsMissing());
        rando.SayLayouts();
        CHECK(Count(rando.TakeLines(), ChatSafe(LayoutsLine("randomizer-S1"), 300)) == 0);
    }
    MarkLayouts(w.mods, "randomizer-S1");
    {
        CoopMods::Loader loader(w.mods, {nullptr, 7, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, hooks(CharactersCode::pack));
        rando.Start();
        rando.Wait();
        CHECK_FALSE(rando.LayoutsMissing());
    }
}

// Row 470: the host's Randomizer row off (or its On setting turned off since its start, or its preset changed) while its
// game plays a seed: a guest the server let in plays that same seed (the seed gate), so it keeps it, builds nothing and
// is not told to restart. Rando::Start pins the control mod's row on.
TEST_CASE("rando: row 470 - a joined guest keeps the seed its run plays, the control row is always on") {
    World w;
    std::string seed;
    {   // Run 1: switched on, the default seed built; then the row switched off (an older kit let it).
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        w.Settings(loader);
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        seed = loader.Value(kId, "seed");
    }
    {   // (a loader with no Rando: nothing pins the row)
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        REQUIRE(loader.SetOn(kFolder, false));
    }
    const std::string folder = FolderFor(seed, "default");
    REQUIRE(fs::exists(w.mods / folder));
    {   // Run 2: the game started with it (Hookshot indexed it).
        char line[400];
        hos_coop_mods_applied_head(line, sizeof line, 2);
        std::string text = line;
        hos_coop_mods_applied_row(line, sizeof line, folder.c_str(), 1);
        text += line;
        Put(w.mods / HOS_COOP_MODS_APPLIED_FILE, text);
    }
    std::vector<std::string> log;
    std::mutex log_mutex;
    CoopMods::Loader loader(w.mods, {nullptr, 2, nullptr, nullptr});
    loader.Start();
    REQUIRE(loader.Current().IsOff(kFolder));
    std::atomic<bool> for_host{false};
    auto hooks = w.Hooks();
    hooks.restart_for_host = [&](bool due) { for_host = due; };
    hooks.log = [&](const std::string& l) {
        const std::lock_guard lock(log_mutex);
        log.push_back(l);
    };
    Rando rando(loader, std::move(hooks));
    rando.Start();
    rando.Wait();
    rando.TakeLines();
    // F1: the row is on again (saved), cannot be switched off, and the host's MOD_SETTINGS carry the randomizer.
    CHECK_FALSE(loader.Current().IsOff(kFolder));
    {
        const std::lock_guard lock(log_mutex);
        CHECK(std::count(log.begin(), log.end(),
                         "randomizer: its row in the Mods tab was off: switched on (the Randomizer's own On setting "
                         "is the switch)") == 1);
    }
    CHECK_FALSE(loader.SetOn(kFolder, false));
    const auto shared = loader.SharedValues();
    CHECK(std::find(shared.begin(), shared.end(), CoopMods::SharedValue{kId, "on", "1"}) != shared.end());
    CHECK(std::find(shared.begin(), shared.end(), CoopMods::SharedValue{kId, "seed", seed}) != shared.end());

    // F2: whatever an admitted guest hears, the seed its run plays stays on: nothing built, no restart.
    const std::size_t runs = w.runs.size();
    for (const auto& host : {std::vector<CoopMods::SharedValue>{},                                     // an old host, row off
                             std::vector<CoopMods::SharedValue>{{kId, "on", "0"}, {kId, "seed", seed}},  // On turned off
                             std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", seed},
                                                                {kId, "preset", "keysanity"}},  // preset changed
                             std::vector<CoopMods::SharedValue>{{kId, "on", "1"}, {kId, "seed", "OTHER9"}}}) {
        CAPTURE(host.size());
        loader.SetHostValues(host);
        rando.Recheck();
        rando.Wait();
        CHECK(w.runs.size() == runs);
        CHECK(On(loader, folder));
        CHECK_FALSE(for_host.load());
        // (the Mods tab may say a host's "restart" setting changes at the next start: the host's values are kept as
        // this game's own, Loader::SetHostValues; but no seed is switched or ready for a restart)
        for (const std::string& why : loader.RestartNeeded().why) {
            CHECK(why != SwitchLine(false));
            CHECK(why.find("is ready") == std::string::npos);
            CHECK(why.find(folder) == std::string::npos);
        }
        for (const std::string& l : rando.TakeLines()) {
            CHECK(l != SwitchLine(false));
            CHECK(l.find("plays without the randomizer") == std::string::npos);
        }
        CHECK(rando.Status() == "the host's game plays the seed " + folder + ", the same as yours: it stays on");
    }
    loader.SetHostValues(std::nullopt);  // alone again: the player's own values decide (row 145 rules, unchanged)
    rando.Recheck();
    rando.Wait();
    CHECK(rando.Status().find("the host's game plays the seed") == std::string::npos);
    CHECK_FALSE(for_host.load());
}

namespace {
// fix-rando-players-0142: this run's game indexed `names` in that order (the last one's file wins).
void PlaysInOrder(const World& w, const std::vector<std::string>& names, int pid) {
    char line[400];
    hos_coop_mods_applied_head(line, sizeof line, pid);
    std::string text = line;
    for (const std::string& name : names) {
        hos_coop_mods_applied_row(line, sizeof line, name.c_str(), 1);
        text += line;
    }
    Put(w.mods / HOS_COOP_MODS_APPLIED_FILE, text);
}

// The kit's start merge raised entries in the pack's own table (merge_tables.py fit_in_place): its shipped table kept
// in _coop-size-table with a stamp naming the live one.
void RaisePackTable(const fs::path& mods, const std::string& shipped, const std::string& raised) {
    const fs::path pack = mods / "contents" / "0400486024DEC000" / "coop-puppet";
    Put(pack / kSizeTableKeep / "T.rsizetable.zs", shipped);
    Put(pack / kTable, raised);
    const std::string now = TablesStamp(mods, {pack / kTable});   // "coop-tables 1\n<path> <length> <hash>\n"
    Put(pack / kSizeTableKeep / kSizeTableStamp, "coop-merged 1\nout " + now.substr(now.find('\n') + 1));
}
}  // namespace

TEST_CASE("rando: a seed whose size table the game does not read is not held and not made again (fix-rando-players-0142)") {
    // Owner's rc-0141-3 home: the pack after the seed in the list (the pack's table wins), the start merge rewriting
    // the pack's table at each boot: held, made again, RESTART, the same at every start.
    World w;
    {   // Run 1: the seed is built while there is no pack yet.
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        w.Settings(loader);
        REQUIRE(loader.Set(kFolder, "seed", "LOSE1"));
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        REQUIRE(w.runs.size() == 2);
    }
    Put(w.mods / "contents" / "0400486024DEC000" / "coop-puppet" / kTable, "puppet");
    PlaysInOrder(w, {"randomizer-LOSE1", kPackFolder}, 2);   // (the pack indexed last: its table wins)
    const std::vector<std::string> order{"randomizer-LOSE1", kPackFolder};
    std::string winner;
    CHECK_FALSE(SeedTableWins(w.mods, {}, &order, "randomizer-LOSE1", &winner));
    CHECK(winner == kPackFolder);
    const std::vector<std::string> seed_last{kPackFolder, "randomizer-LOSE1"};
    CHECK(SeedTableWins(w.mods, {}, &seed_last, "randomizer-LOSE1"));
    {   // Run 2: no hold, nothing made again, no restart line.
        CoopMods::Loader loader(w.mods, {nullptr, 2, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        CHECK(w.runs.size() == 2);
        CHECK_FALSE(rando.HoldPack());
        CHECK(Count(rando.TakeLines(), RefreshLine("LOSE1")) == 0);
        CHECK_FALSE(rando.Building());
    }
    // (the seed's table winning, stamped beside other tables, is held and made again as before: "a puppet pack made
    // after the seed" above)
}

TEST_CASE("rando: a seed stamped as the tables shipped is current after the start merge raised them (fix-rando-players-0142)") {
    World w;
    const fs::path pack = w.mods / "contents" / "0400486024DEC000" / "coop-puppet";
    Put(pack / kTable, "puppet");
    const std::vector<CoopMods::Row> rows;
    const std::string shipped = TablesStamp(w.mods, OtherSizeTables(w.mods, rows));
    RaisePackTable(w.mods, "puppet", "puppet raised");
    const std::string live = TablesStamp(w.mods, OtherSizeTables(w.mods, rows));
    const std::string inputs = MergeInputs(w.mods, OtherSizeTables(w.mods, rows));
    CHECK(live != shipped);
    CHECK(inputs == shipped);   // (the kept copy: the start merge does not change it)
    const Built built{"randomizer-S1", "S1", "default", shipped, true, ""};
    CHECK(BuiltCurrent(built, live, inputs));
    CHECK_FALSE(BuiltCurrent(built, live, std::nullopt));
    CHECK_FALSE(BuiltCurrent(built, live, std::string("coop-tables 1\nx 1 0\n")));
    // A seed the kit built again (no coop-tables.txt; its coop-seed-tables.txt is not trusted here, review M1): current
    // only by the start merge's stamp (merged_in), else made again when its table is the one the game reads.
    Built kit{"randomizer-S1", "S1", "default", "", true, ""};
    CHECK_FALSE(BuiltCurrent(kit, live, inputs));
    kit.merged_in = inputs;
    CHECK(BuiltCurrent(kit, live, inputs));
    kit.merged_in.clear();
    const std::vector<CoopMods::Row> on{RowNamed("randomizer-S1", true)};
    CHECK(Decide({true, "S1", "default"}, {built}, on, live, inputs).what == Plan::Do::nothing);
    CHECK(Decide({true, "S1", "default"}, {kit}, on, live, inputs).what == Plan::Do::refresh);
}

TEST_CASE("rando: a seed is stamped with the tables as their mods shipped them (fix-rando-players-0142)") {
    World w;
    RaisePackTable(w.mods, "puppet", "puppet raised");
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    Rando rando(loader, w.Hooks());
    rando.Start();
    w.Settings(loader);
    REQUIRE(loader.Set(kFolder, "seed", "STAMP1"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    const std::vector<CoopMods::Row> rows = loader.Rows();
    const std::string stamp = Get(w.mods / "randomizer-STAMP1" / kTablesFile);
    CHECK(stamp == MergeInputs(w.mods, OtherSizeTables(w.mods, rows)));
    CHECK(stamp != TablesStamp(w.mods, OtherSizeTables(w.mods, rows)));
}

TEST_CASE("rando: a switch plan the rows cannot take is made once, then the worker settles (fix-rando-players-0142)") {
    // Owner's Join 2026-12-12: after the build, Work switched, planned the same switch, switched again, for ever:
    // Building() stayed true and the seed gate's Join page said "Building the randomizer seed" until the game closed.
    // Here the game reads no list (an exe without patch 0011): the seed's switch is refused, so the plan stays.
    // The list is "default off" (Original game / Character Select, report 266): the seed folder made in this run starts
    // off, so the plan switches it on.
    World w;
    fs::remove(w.mods / "coop-mods.applied");
    Put(w.mods / "coop-mods.list", "coop-mods 1\ndefault off\non " + std::string(kFolder) + "\n");
    CoopMods::Loader loader(w.mods, {nullptr, 5, nullptr, nullptr});
    loader.Start();
    REQUIRE_FALSE(loader.ExeReadsList());
    std::mutex log_mutex;
    std::vector<std::string> log;
    Rando::Hooks hooks = w.Hooks();
    hooks.log = [&](const std::string& l) {
        const std::lock_guard lock(log_mutex);
        log.push_back(l);
    };
    Rando rando(loader, hooks);
    rando.Start();
    w.Settings(loader);
    REQUIRE(loader.Set(kFolder, "seed", "STAY1"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();   // (returned: the worker ended)
    CHECK(w.runs.size() == 2);
    CHECK_FALSE(rando.Building());
    CHECK_FALSE(rando.Generating());
    CHECK_FALSE(On(loader, "randomizer-STAY1"));
    // The refused switch is said once (Switch's switch_said_), not again at every plan of the worker.
    CHECK(rando.Status().find("not switched") != std::string::npos);
    {
        const std::lock_guard lock(log_mutex);
        CHECK(std::count_if(log.begin(), log.end(), [](const std::string& l) {
                  return l.find("not switched") != std::string::npos;
              }) == 1);
    }
    // The same plan with the order only: not planned where a move cannot take effect in this run (Longshot 4).
    const std::vector<Built> built{{"randomizer-S1", "S1", "default", "", true, ""}};
    const std::vector<CoopMods::Row> rows{RowNamed("randomizer-OFF", false), RowNamed("hd-hud", true),
                                          RowNamed("randomizer-S1", true)};
    Want fixed{true, "S1", "default"};
    fixed.can_move = false;
    CHECK(Decide(fixed, built, rows).what == Plan::Do::nothing);
    CHECK(Decide({true, "S1", "default"}, built, rows).on == std::vector<std::string>{"randomizer-S1"});
    // The first of the rows that are on: a row switched off before it does not count.
    const std::vector<CoopMods::Row> first_on{RowNamed("randomizer-OFF", false), RowNamed("randomizer-S1", true)};
    CHECK(Decide({true, "S1", "default"}, built, first_on).what == Plan::Do::nothing);
}

TEST_CASE("rando: rc-0143 owner state - the pack's table wins, the seed stamped with its live table: never held (fix-puppets-not-shown-0143)") {
    // rc-0143-2, local co-op, seed 6CERVT2Y: the seed's coop-tables.txt is a TablesStamp naming the puppet pack's LIVE size
    // table (as dev stamped it before the 0.14.2 merge), the pack is indexed after the seed (its table wins) and the start
    // merge rewrites the pack's table at each boot. Every start held the pack, made the seed again and said RESTART.
    World w;
    const fs::path pack = w.mods / "contents" / "0400486024DEC000" / "coop-puppet";
    {   // Run 1: the seed is built.
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        w.Settings(loader);
        REQUIRE(loader.Set(kFolder, "seed", "OWNER1"));
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        REQUIRE(w.runs.size() == 2);
    }
    // The pack is indexed after the seed at every start below (its table wins). Game B's pack table, stamped into the one seed folder both local profiles share (hard-linked).
    Put(pack / kTable, "puppet table of game B");
    const std::vector<CoopMods::Row> none;
    const std::string stamp_b = TablesStamp(w.mods, OtherSizeTables(w.mods, none));
    Put(w.mods / "randomizer-OWNER1" / kTablesFile, stamp_b);
    const auto start = [&](unsigned long pid, const std::string& table) {
        Put(pack / kTable, table);   // (what this boot's start merge wrote: other bytes each time)
        PlaysInOrder(w, {"randomizer-OWNER1", kPackFolder}, static_cast<int>(pid));   // (each boot writes its own)
        CoopMods::Loader loader(w.mods, {nullptr, pid, nullptr, nullptr});
        loader.Start();
        std::mutex log_mutex;
        std::vector<std::string> log;
        Rando::Hooks hooks = w.Hooks();
        hooks.log = [&](const std::string& l) {
            const std::lock_guard lock(log_mutex);
            log.push_back(l);
        };
        Rando rando(loader, hooks);
        rando.Start();
        rando.Wait();
        INFO("pack table: " << table);
        CHECK_FALSE(rando.HoldPack());
        CHECK_FALSE(rando.Building());
        CHECK(w.runs.size() == 2);   // (nothing made again)
        for (const std::string& l : rando.TakeLines()) CHECK(l.find("RESTART") == std::string::npos);
        const std::lock_guard lock(log_mutex);
        for (const std::string& l : log) {
            CHECK(l.find("co-op puppets wait until it is checked") == std::string::npos);
            CHECK(l.find("is made again") == std::string::npos);
        }
        // Decide with what TablesFor hands it for a seed whose table loses (none): nothing to refresh.
        const std::vector<CoopMods::Row> rows = loader.Rows();
        CHECK(Decide({true, "OWNER1", "default"}, Scan(w.mods), rows, std::nullopt,
                     MergeInputs(w.mods, OtherSizeTables(w.mods, rows)))
                  .what == Plan::Do::nothing);
    };
    // Game A (its own pack table, not the one stamped), started twice with the table rewritten between: never held.
    start(2, "puppet table of game A, merge 1");
    start(3, "puppet table of game A, merge 2 (28 made larger)");
    // Game B: the same seed stamp beside its own table, and after its merge rewrote it.
    start(4, "puppet table of game B");
    start(5, "puppet table of game B, rewritten");
}

TEST_CASE("rando: solo - no randomizer, or a randomizer seed with no session: no hold, no restart line (fix-puppets-not-shown-0143)") {
    World w;
    Put(w.mods / "contents" / "0400486024DEC000" / "coop-puppet" / kTable, "puppet");
    {   // No randomizer at all.
        CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        CHECK_FALSE(rando.HoldPack());
        CHECK(w.runs.empty());
        for (const std::string& l : rando.TakeLines()) CHECK(l.find("RESTART") == std::string::npos);
    }
    {   // The randomizer on, a seed built, no Host/Join anywhere.
        CoopMods::Loader loader(w.mods, {nullptr, 2, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        w.Settings(loader);
        REQUIRE(loader.Set(kFolder, "seed", "SOLO1"));
        REQUIRE(loader.Set(kFolder, "on", "1"));
        rando.Wait();
        REQUIRE(w.runs.size() == 2);
        CHECK_FALSE(rando.HoldPack());
    }
    PlaysInOrder(w, {"randomizer-SOLO1", kPackFolder}, 3);
    Put(w.mods / "contents" / "0400486024DEC000" / "coop-puppet" / kTable, "puppet raised by this start");
    {   // The next start of the same solo game: the seed plays, the pack's table was rewritten.
        CoopMods::Loader loader(w.mods, {nullptr, 3, nullptr, nullptr});
        loader.Start();
        Rando rando(loader, w.Hooks());
        rando.Start();
        rando.Wait();
        CHECK_FALSE(rando.HoldPack());
        CHECK(w.runs.size() == 2);
        for (const std::string& l : rando.TakeLines()) CHECK(l.find("RESTART") == std::string::npos);
    }
}

// design-rando-settings-menu-0143 r2 F5: a preset picked over a settings string is set FIRST (the string still wins in
// Wanted, so that Set plans nothing), THEN the string is cleared: the one change, one build of the preset. The reverse
// order would build the old preset in between.
TEST_CASE("rando: a preset picked over a settings string plans no build between its two Sets (F5)") {
    World w;
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    auto hooks = w.Hooks();
    hooks.probe_presets = false;
    Rando rando(loader, hooks);
    rando.Start();
    w.Settings(loader);
    REQUIRE(loader.Set(kFolder, "seed", "OWN1"));
    REQUIRE(loader.Set(kFolder, "settings", "OOTRR1-EYAQCTABAHIHE"));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    REQUIRE(w.runs.size() == 2);   // generate + build of the string
    REQUIRE(loader.Set(kFolder, "preset", "keysanity"));
    rando.Wait();
    CHECK(w.runs.size() == 2);     // the string still wins: nothing planned, nothing built
    CHECK(On(loader, FolderFor("OWN1", "OOTRR1-EYAQCTABAHIHE")));
    REQUIRE(loader.Set(kFolder, "settings", ""));
    rando.Wait();
    REQUIRE(w.runs.size() == 4);   // the preset, once
    CHECK(w.runs[2].find(L"keysanity") != std::wstring::npos);
    CHECK(On(loader, FolderFor("OWN1", "keysanity")));
}

// Player row 1296 (fix-seed-build-exit0-0144): "OOTRR could not build the seed (exit 0)": the build's exit 0 with the
// seed's move into the mods folder unchecked, or no seed in OOTRR's folder at all.
namespace {
struct SeedRun {
    std::string status;
    std::vector<std::string> chat;
    std::vector<std::string> log;
    bool seed = false;
    bool stage = false;
};
SeedRun RunSeedBuild(World& w, Rando::Hooks hooks, const std::string& seed) {
    CoopMods::Loader loader(w.mods, {nullptr, 1, nullptr, nullptr});
    loader.Start();
    SeedRun b;
    std::mutex m;
    hooks.log = [&](const std::string& l) {
        const std::lock_guard lock(m);
        b.log.push_back(l);
    };
    Rando rando(loader, hooks);
    rando.Start();
    w.Settings(loader);
    REQUIRE(loader.Set(kFolder, "seed", seed));
    REQUIRE(loader.Set(kFolder, "on", "1"));
    rando.Wait();
    b.status = rando.Status();
    b.chat = rando.TakeLines();
    b.seed = fs::is_regular_file(w.mods / FolderFor(seed, "default") / kSeedFile);
    b.stage = fs::exists(w.mods / kFolder / "_seed-build");
    return b;
}
bool HasPart(const std::vector<std::string>& lines, const std::string& part) {
    return std::any_of(lines.begin(), lines.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
}
}  // namespace

TEST_CASE("rando: exit 0 with no seed in OOTRR's folder is said as that, not 'could not build (exit 0)'") {
    World w;
    w.seed_file = false;
    w.fail_output = "Built.\n";
    const SeedRun b = RunSeedBuild(w, w.Hooks(), "NOSEED1");
    CHECK_FALSE(b.seed);
    CHECK_FALSE(b.stage);
    CHECK_FALSE(fs::exists(w.mods / FolderFor("NOSEED1", "default")));
    CHECK(b.status.find("OOTRR said it built the seed (exit 0) but wrote no coop-seed.txt") != std::string::npos);
    CHECK(b.status.find("could not build the seed (exit 0)") == std::string::npos);
    CHECK(HasPart(b.log, CoopMods::ToUtf8(w.mods / kFolder / kLogFile)));  // OOTRR's output named (its full path)
    CHECK(HasPart(b.chat, "OOTRR said it built the seed (exit 0) but wrote no coop-seed.txt"));
}

TEST_CASE("rando: a seed move held for a moment is tried again and the seed is served") {
    World w;
    int tries = 0;
    auto hooks = w.Hooks();
    hooks.rename = [&](const fs::path& from, const fs::path& to, std::error_code& ec) {
        if (++tries < 3) {
            ec = std::make_error_code(std::errc::permission_denied);
            return;
        }
        fs::rename(from, to, ec);
    };
    const SeedRun b = RunSeedBuild(w, hooks, "RETRY1");
    CHECK(tries == 3);
    CHECK(b.seed);
    CHECK_FALSE(b.stage);
    CHECK(b.status.find("could not") == std::string::npos);
}

TEST_CASE("rando: a seed move that cannot be done (another volume) is a copy, and the seed is served") {
    World w;
    int tries = 0;
    auto hooks = w.Hooks();
    hooks.rename = [&](const fs::path&, const fs::path&, std::error_code& ec) {
        ++tries;
        ec = std::make_error_code(std::errc::cross_device_link);
    };
    const SeedRun b = RunSeedBuild(w, hooks, "COPY1");
    CHECK(tries == 3);
    CHECK(b.seed);
    CHECK(Get(w.mods / FolderFor("COPY1", "default") / "romfs" / "System" / "a.bin") == "seeded");
    CHECK_FALSE(b.stage);
    CHECK(HasPart(b.log, "copied in (its move failed"));
}

TEST_CASE("rando: a seed that can be neither moved nor copied names why, not 'exit 0'") {
    World w;
    auto hooks = w.Hooks();
    hooks.rename = [](const fs::path&, const fs::path&, std::error_code& ec) {
        ec = std::make_error_code(std::errc::permission_denied);
    };
    hooks.copy = [](const fs::path&, const fs::path& to, std::error_code& ec) {
        fs::create_directories(to, ec);  // (half copied)
        ec = std::make_error_code(std::errc::no_space_on_device);
    };
    const SeedRun b = RunSeedBuild(w, hooks, "NOMOVE1");
    CHECK_FALSE(b.seed);
    CHECK_FALSE(fs::exists(w.mods / FolderFor("NOMOVE1", "default")));  // (the half copy went)
    CHECK_FALSE(b.stage);
    CHECK(b.status.find("the built seed could not be moved into") != std::string::npos);
    CHECK(b.status.find("so did a copy") != std::string::npos);
    CHECK(b.status.find("exit 0") == std::string::npos);
    CHECK(HasPart(b.chat, "the built seed could not be moved into"));
}

#ifdef _WIN32
TEST_CASE("rando: a seed folder held open by another program names the held file") {
    World w;
    const fs::path held = w.mods / FolderFor("HELD1", "default") / "romfs" / "System" / "held.bin";
    Put(held, "old");
    SeedRun b;
    {
        std::ifstream open(held, std::ios::binary);  // (no delete share: it cannot be removed while open)
        REQUIRE(open.good());
        b = RunSeedBuild(w, w.Hooks(), "HELD1");
    }
    CHECK_FALSE(b.stage);
    CHECK(b.status.find("held.bin is held open by another program") != std::string::npos);
    CHECK(b.status.find("exit 0") == std::string::npos);
}
#endif
