// SPDX-License-Identifier: GPL-3.0-or-later
// The Mods page's Loader on Longshot v4 (hookshot/src/coop_mods.cpp with Hooks::profile, design-longshot4-p4 2.9 P-A):
// profile.json's "mods" is the list (our order = the array reversed), nothing is written to it or to coop-mods.list,
// a switch or a move is a request on the squadala-ui pipe (coop_mods_edits.h), the window's answers become page lines,
// edits only when the window's hello had caps "mods", "Restart needed" against the list the game started with.
#include <doctest/doctest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "coop_match_host.h"
#include "coop_mods.h"
#include "coop_mods_edits.h"
#include "coop_profile_mods.h"
#include "coop_rando.h"
#include "mod_temp.h"

namespace fs = std::filesystem;

namespace {

void Put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << text;
}

std::string Get(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

const char* kTwo = R"({ "v": 1, "mods": [ { "id": "local/a-tunic", "path": "mods/a-tunic", "on": true },
  { "id": "local/b-hud", "path": "mods/b-hud", "on": false } ] })";

struct V4 {
    fs::path profile = ModTestDir("coop-mods-v4-test");
    CoopModsEdits::Edits edits;
    std::optional<CoopProfileMods::List> boot;
    std::unique_ptr<CoopMods::Loader> loader;
    explicit V4(const std::string& list = kTwo) {
        std::error_code ec;
        fs::remove_all(profile, ec);
        Put(profile / "mods" / "a-tunic" / "romfs" / "UI" / "a.zs", "y");
        Put(profile / "mods" / "b-hud" / "romfs" / "UI" / "b.zs", "x");
        Put(profile / "profile.json", list);
    }
    void Start() {
        CoopMods::Loader::Profile v4{profile, &edits, nullptr};
        v4.boot_list = [this] { return boot; };
        loader = std::make_unique<CoopMods::Loader>(profile / "mods", CoopMods::Loader::Hooks{nullptr, 1, nullptr, nullptr},
                                                    std::move(v4));
        loader->Start();
    }
    ~V4() {
        loader.reset();
        std::error_code ec;
        fs::remove_all(profile, ec);
    }
    const CoopMods::Row* Row(const std::string& name, std::vector<CoopMods::Row>& rows) {
        rows = loader->Rows();
        for (const auto& r : rows) {
            if (r.name == name) return &r;
        }
        return nullptr;
    }
    static bool Has(const std::vector<std::string>& v, const std::string& part) {
        for (const auto& s : v) {
            if (s.find(part) != std::string::npos) return true;
        }
        return false;
    }
};

}  // namespace

TEST_CASE("mods v4: rows are profile.json reversed with its switches, nothing written, read-only without caps mods") {
    V4 t;
    t.Start();
    const std::vector<CoopMods::Row> rows = t.loader->Rows();
    REQUIRE(rows.size() == 2);
    CHECK(rows[0].name == "b-hud");   // (the last entry wins: our first row)
    CHECK_FALSE(rows[0].on);
    CHECK(rows[1].name == "a-tunic");
    CHECK(rows[1].on);
    CHECK_FALSE(rows[0].can_switch);  // (no window with caps "mods" yet)
    CHECK(rows[0].note == CoopMods::kOldWindowLine);
    std::string problem;
    CHECK_FALSE(t.loader->SetOn("b-hud", true, &problem));
    CHECK(problem == CoopMods::kOldWindowLine);
    CHECK(Get(t.profile / "profile.json") == kTwo);
    CHECK_FALSE(fs::exists(t.profile / "mods" / "coop-mods.list"));
    CHECK(t.edits.TakeJson(false, 0).empty());
}

TEST_CASE("mods v4: a switch and a move are requests (Saving... until the answer), the answer is a page line") {
    V4 t;
    t.Start();
    t.edits.SetCaps(true);
    std::vector<CoopMods::Row> rows;
    REQUIRE(t.Row("b-hud", rows) != nullptr);
    CHECK(t.Row("b-hud", rows)->can_switch);
    CHECK(t.loader->SetOn("b-hud", true));
    CHECK(t.Row("b-hud", rows)->note == CoopMods::kSavingLine);
    CHECK_FALSE(t.Row("b-hud", rows)->on);   // (the list is profile.json's until it changes)
    CHECK(t.loader->Move("a-tunic", -1));    // (onto b-hud's place)
    const std::vector<std::string> sent = t.edits.TakeJson(true, 0);
    REQUIRE(sent.size() == 2);
    CHECK(sent[0].find("mods_set") != std::string::npos);
    CHECK(sent[0].find("local/b-hud") != std::string::npos);
    CHECK(sent[1].find("mods_move") != std::string::npos);
    CHECK(sent[1].find("\"id\":\"local/a-tunic\"") != std::string::npos);
    CHECK(sent[1].find("\"to\":\"local/b-hud\"") != std::string::npos);
    CHECK(t.loader->Move("b-hud", -1));      // (already first: nothing sent)
    CHECK(t.edits.TakeJson(true, 0).empty());
    t.edits.Answer(1, false, "refused", {});
    t.edits.Answer(2, false, "no answer", {});
    const std::vector<std::string> lines = t.loader->PollEdits();
    CHECK(V4::Has(lines, "This mod cannot be switched off"));
    CHECK(V4::Has(lines, "No answer from Squadala's window"));
    CHECK(t.Row("b-hud", rows)->note != CoopMods::kSavingLine);
    CHECK(Get(t.profile / "profile.json") == kTwo);
    CHECK_FALSE(fs::exists(t.profile / "mods" / "coop-mods.list"));
}

TEST_CASE("mods v4: a row says why a match switched it off, and what the mod is for co-op otherwise") {
    V4 t;
    Put(t.profile / "mods" / "b-hud" / "romfs" / "RSDB" / "x.zs", "x");
    t.Start();
    t.loader->SetMatchedOff("Mika", {"local/a-tunic", "local/b-hud"});
    std::vector<CoopMods::Row> rows;
    const std::string off = "Off for Mika's game: it changes the game and Mika does not run it. It comes back on when you "
                            "host or play alone. To keep it on, ask Mika to run it too.";
    CHECK(t.Row("b-hud", rows)->note == off);   // (also with no window to switch it: that is no reason it is off)
    CHECK(t.loader->AnyMatchedOff());
    t.edits.SetCaps(true);
    CHECK(t.Row("b-hud", rows)->note == off);
    CHECK(t.Row("b-hud", rows)->coop_note.empty());
    CHECK(t.Row("a-tunic", rows)->note.empty());   // (on: nothing is wrong with it)
    CHECK(t.Row("a-tunic", rows)->coop_note == "Looks or sound only: it stays on in every game, public games too.");
    t.loader->SetMatchedOff("", {});
    CHECK_FALSE(t.loader->AnyMatchedOff());
    CHECK(t.Row("b-hud", rows)->note.empty());
    CHECK(t.Row("b-hud", rows)->coop_note == "Changes the game (rsdb): in co-op it must match the host's.");
}

TEST_CASE("mods v4: a guest's mod the host does not run is matched off, rows no host can list never are") {
    // (rc-selftest-0152-c, run g70a-mods: the host has no world-test; both have Enemy forms, a row of the module's own)
    V4 t(R"({ "v": 1, "mods_recorded": 1, "mods": [ { "id": "local/a-tunic", "path": "mods/a-tunic", "on": true },
      { "id": "local/world-test", "path": "mods/world-test", "on": true } ] })");
    Put(t.profile / "mods" / "world-test" / "romfs" / "RSDB" / "EventSetting.Product.111.rstbl.byml.zs", "x");
    Put(t.profile / "mods" / "oot-remake-enemy-forms" / "mod.json",
        R"({ "id": "oot-remake-enemy-forms", "name": "Enemy forms", "version": "1", "coop": "everyone" })");
    t.Start();
    coop::protocol::ModList host;
    host.mods.push_back({"oot-character-select", "0", {}});
    const auto lists = [&](const std::string& id) {
        for (const auto& e : host.mods) {
            if (e.id == id) return true;
        }
        return false;
    };
    const auto plan = [&] {
        std::vector<coop::protocol::InstalledMod> have;
        for (const CoopMods::MatchRow& r : t.loader->MatchRows(lists)) have.push_back({r.id, r.version, r.on});
        return coop::protocol::match_plan(host, have, nullptr);
    };
    // Enemy forms off for the host would be asked for, and the game restarted, at every join.
    CHECK(plan().off == std::vector<std::string>{"world-test"});
    CoopMatchHost::Matcher m;
    CoopMatchHost::Facts f;
    f.guest = f.lists_known = f.at_title = true;
    f.now_ms = 1000;
    const CoopMatchHost::Out out = m.Tick(f, plan());
    REQUIRE_FALSE(out.lines.empty());
    CHECK(out.lines.back() == "Matching the host's mods (1 mod off): Squadala restarts in 10 s and joins again.");
    CHECK(out.holds_load);
    // After the restart it is off: nothing more to switch, so no second restart.
    std::string problem;
    CHECK(t.loader->AskOn("world-test", false, &problem));
    CHECK_FALSE(plan().switches());
    // A looks mod counts only for a host that lists it (before 0.15.2).
    host.mods.push_back({"a-tunic", "0", {}});
    bool tunic = false;
    for (const CoopMods::MatchRow& r : t.loader->MatchRows(lists)) tunic = tunic || r.id == "a-tunic";
    CHECK(tunic);
}

TEST_CASE("mods v4: mods_changed reads profile.json again and Restart needed compares with the list the game started") {
    V4 t;
    CoopProfileMods::List boot = CoopProfileMods::Parse(kTwo);
    t.boot = boot;
    t.Start();
    CHECK_FALSE(t.loader->RestartNeeded().needed);
    Put(t.profile / "profile.json", R"({ "mods": [ { "id": "local/a-tunic", "path": "mods/a-tunic" },
      { "id": "local/b-hud", "path": "mods/b-hud" } ] })");
    t.edits.Changed();
    CHECK(t.loader->PollEdits().empty());
    std::vector<CoopMods::Row> rows;
    CHECK(t.Row("b-hud", rows)->on);
    CHECK(t.loader->RestartNeeded().needed);
}

TEST_CASE("mods v4: skipped ids named, a safe start's why keeps the page read-only until an ok answer") {
    V4 t;
    t.Start();
    t.edits.SetCaps(true);
    t.loader->SetOn("a-tunic", false);
    t.loader->SetOn("b-hud", true);
    (void)t.edits.TakeJson(true, 0);
    t.edits.Answer(1, false, "Started without mods (safe start)", {"local/b-hud", "someone/gone"});
    std::vector<std::string> lines = t.loader->PollEdits();
    CHECK(V4::Has(lines, "Started without mods (safe start)"));
    CHECK(V4::Has(lines, "Left as they were: b-hud, someone/gone (required / no longer installed)"));
    std::vector<CoopMods::Row> rows;
    CHECK_FALSE(t.Row("a-tunic", rows)->can_switch);
    CHECK(t.Row("a-tunic", rows)->note == "Started without mods (safe start)");
    t.edits.Answer(2, true, "", {});
    t.loader->PollEdits();
    CHECK(t.Row("a-tunic", rows)->can_switch);
}

TEST_CASE("mods v4: a list that cannot be read shows no switch, a mods/ folder not named is off once recorded") {
    {
        V4 t("{\"mods\": 3}");
        t.Start();
        t.edits.SetCaps(true);
        std::vector<CoopMods::Row> rows;
        REQUIRE(t.Row("a-tunic", rows) != nullptr);
        CHECK_FALSE(t.Row("a-tunic", rows)->can_switch);
        CHECK(t.Row("a-tunic", rows)->note == CoopMods::kUnreadableLine);
        CHECK(Get(t.profile / "profile.json") == "{\"mods\": 3}");
    }
    {
        V4 t(R"({ "mods_recorded": true, "mods": [ { "id": "local/a-tunic", "path": "mods/a-tunic" } ] })");
        t.Start();
        std::vector<CoopMods::Row> rows;
        REQUIRE(t.Row("b-hud", rows) != nullptr);
        CHECK_FALSE(t.Row("b-hud", rows)->on);   // (loader/mod.rs:1840: a folder with no entry starts off)
        CHECK(t.Row("a-tunic", rows)->on);
    }
}

TEST_CASE("mods v4: a seed with OOTRR 0.9.1's mod.toml and no entry is asked for by its mod.toml id") {
    // Longshot 4 names a folder with a mod.toml by that file's id (loader/mod.rs find_mods), which OOTRR 0.9.1 writes
    // in lower case: local/randomizer-AB would be unknown_mod, and the seed the randomizer switched on stayed off.
    V4 t;
    Put(t.profile / "mods" / "randomizer-AB" / "romfs" / "a.bin", "s");
    Put(t.profile / "mods" / "randomizer-AB" / "mod.toml",
        "id = \"local/randomizer-ab\"\nname = \"randomizer-AB\"\nversion = \"0.9.1\"\n"
        "description = \"OOTRR randomizer seed AB\"\n");
    t.Start();
    t.edits.SetCaps(true);
    std::vector<CoopMods::Row> rows;
    REQUIRE(t.Row("randomizer-AB", rows) != nullptr);
    CHECK_FALSE(t.Row("randomizer-AB", rows)->on);   // (Longshot's manifest row starts off: mod.rs:1567)
    CHECK(t.loader->SetOn("randomizer-AB", true));
    const std::vector<std::string> sent = t.edits.TakeJson(true, 0);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].find("\"local/randomizer-ab\"") != std::string::npos);
    CHECK(sent[0].find("local/randomizer-AB") == std::string::npos);
    CHECK(t.loader->SetOn("b-hud", true));   // (a folder without a mod.toml: local/<folder>, as before)
    const std::vector<std::string> plain = t.edits.TakeJson(true, 0);
    REQUIRE(plain.size() == 1);
    CHECK(plain[0].find("\"local/b-hud\"") != std::string::npos);
}

TEST_CASE("mods v4: a mod.toml folder's switch is only the entry with its mod.toml id (an old local/<folder> one is not)") {
    // Longshot matches entries by exact id (loader/mod.rs read_state :1849): an entry written for the folder before it
    // had a mod.toml (local/randomizer-AB, on) leaves the manifest row off; the request names the mod.toml id.
    std::vector<CoopMods::Row> rows;
    {
        V4 t(R"({ "v": 1, "mods": [ { "id": "local/randomizer-AB", "path": "mods/randomizer-AB", "on": true },
      { "id": "local/b-hud", "path": "mods/b-hud", "on": false } ] })");
        Put(t.profile / "mods" / "randomizer-AB" / "romfs" / "a.bin", "s");
        Put(t.profile / "mods" / "randomizer-AB" / "mod.toml", "id = \"local/randomizer-ab\"\nversion = \"0.9.1\"\n");
        t.Start();
        t.edits.SetCaps(true);
        REQUIRE(t.Row("randomizer-AB", rows) != nullptr);
        CHECK_FALSE(t.Row("randomizer-AB", rows)->on);
        CHECK(t.loader->SetOn("randomizer-AB", true));
        const std::vector<std::string> sent = t.edits.TakeJson(true, 0);
        REQUIRE(sent.size() == 1);
        CHECK(sent[0].find("\"local/randomizer-ab\"") != std::string::npos);
    }
    // the entry with the mod.toml id, on: the row is on, and switching it on again asks nothing
    V4 u(R"({ "v": 1, "mods": [ { "id": "local/randomizer-ab", "path": "mods/randomizer-AB", "on": true } ] })");
    Put(u.profile / "mods" / "randomizer-AB" / "romfs" / "a.bin", "s");
    Put(u.profile / "mods" / "randomizer-AB" / "mod.toml", "id = \"local/randomizer-ab\"\n");
    u.Start();
    u.edits.SetCaps(true);
    REQUIRE(u.Row("randomizer-AB", rows) != nullptr);
    CHECK(u.Row("randomizer-AB", rows)->on);
    CHECK(u.loader->SetOn("randomizer-AB", true));
    CHECK(u.edits.TakeJson(true, 0).empty());
}

TEST_CASE("mods v4: a plain folder's switch is only the entry local/<folder> (a stale one with its path and another id is not)") {
    // Longshot matches entries by exact id (loader/mod.rs:1849): {someone/old-hud, mods/b-hud, off} is not b-hud's switch,
    // so b-hud (local/b-hud, no entry, list not recorded) is ON, and a switch asks for local/b-hud.
    std::vector<CoopMods::Row> rows;
    V4 t(R"({ "v": 1, "mods": [ { "id": "local/a-tunic", "path": "mods/a-tunic", "on": true },
      { "id": "someone/old-hud", "path": "mods/b-hud", "on": false } ] })");
    t.Start();
    t.edits.SetCaps(true);
    REQUIRE(t.Row("b-hud", rows) != nullptr);
    CHECK(t.Row("b-hud", rows)->on);
    CHECK(t.Row("a-tunic", rows)->on);
    CHECK(t.loader->SetOn("b-hud", false));
    const std::vector<std::string> sent = t.edits.TakeJson(true, 0);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].find("\"local/b-hud\"") != std::string::npos);
    CHECK(sent[0].find("someone/old-hud") == std::string::npos);
    // recorded: the same stale entry leaves b-hud off (no entry with its id), still asked for as local/b-hud
    V4 u(R"({ "v": 1, "mods_recorded": true, "mods": [ { "id": "someone/old-hud", "path": "mods/b-hud", "on": true } ] })");
    u.Start();
    REQUIRE(u.Row("b-hud", rows) != nullptr);
    CHECK_FALSE(u.Row("b-hud", rows)->on);
}

TEST_CASE("mods v4: a pinned mod found off is switched on once the window can edit (Tick), never written here") {
    V4 t;
    t.Start();
    CHECK(t.loader->PinOn("b-hud"));
    t.loader->Tick();
    CHECK(t.edits.TakeJson(true, 0).empty());   // (no caps yet: kept)
    t.edits.SetCaps(true);
    t.loader->Tick();
    const std::vector<std::string> sent = t.edits.TakeJson(true, 0);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].find("local/b-hud") != std::string::npos);
    t.loader->Tick();
    CHECK(t.edits.TakeJson(true, 0).empty());   // (once)
    CHECK(Get(t.profile / "profile.json") == kTwo);
}

TEST_CASE("mods v4: a folder Longshot makes no row for (the randomizer's control mod) is never a request (design-v4-kit-mods R2)") {
    // mods_recorded: a mods/ folder the list does not name starts off - but the control folder holds only mod.json
    // and files, Longshot has no row for it, so it is the module's own: on, and never asked of the window.
    V4 t(R"({ "mods_recorded": true, "mods": [ { "id": "local/a-tunic", "path": "mods/a-tunic", "on": true },
  { "id": "local/b-hud", "path": "mods/b-hud", "on": false } ] })");
    Put(t.profile / "mods" / CoopRando::kFolder / "mod.json", CoopRando::ManifestText());
    t.Start();
    t.edits.SetCaps(true);
    std::vector<CoopMods::Row> rows;
    REQUIRE(t.Row("oot-remake-randomizer", rows) != nullptr);
    CHECK(t.Row("oot-remake-randomizer", rows)->on);
    CHECK_FALSE(t.Row("oot-remake-randomizer", rows)->can_switch);
    CHECK_FALSE(t.loader->PinOn("oot-remake-randomizer"));   // (not off: nothing queued)
    t.loader->Tick();
    CHECK(t.edits.TakeJson(true, 0).empty());
    std::string why;
    CHECK(t.loader->SetOn("oot-remake-randomizer", true, &why));
    CHECK_FALSE(t.loader->SetOn("oot-remake-randomizer", false, &why));
    t.loader->Tick();
    CHECK(t.edits.TakeJson(true, 0).empty());
    // the batch paths skip it too: by row name, and by id (nothing else left: done at once, ok)
    t.loader->SetWhenWindow({{"oot-remake-randomizer", true}});
    bool done = false, done_ok = false;
    t.loader->SetWhenWindowIds({{"local/oot-remake-randomizer", true}}, [&](bool ok) {
        done = true;
        done_ok = ok;
    });
    t.loader->Tick();
    CHECK(t.edits.TakeJson(true, 0).empty());
    CHECK(done);
    CHECK(done_ok);
    // a real row in the same batch is still asked for, the control row left out
    t.loader->SetWhenWindowIds({{"local/oot-remake-randomizer", true}, {"local/b-hud", true}}, nullptr);
    t.loader->Tick();
    const std::vector<std::string> sent = t.edits.TakeJson(true, 0);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].find("local/b-hud") != std::string::npos);
    CHECK(sent[0].find("oot-remake-randomizer") == std::string::npos);
    // a folder with game files and no entry is Longshot's (off once recorded, as before)
    REQUIRE(t.Row("b-hud", rows) != nullptr);
    CHECK(Get(t.profile / "profile.json").find("oot-remake-randomizer") == std::string::npos);
}

TEST_CASE("mods v4: the module's own switch with no window is asked at the next start, shown at once and asked once") {
    // fix-v4-rando-switch: a game the kit starts has no Squadala window; the randomizer's seed switch was refused
    // (the page's SetOn), the seed stayed off in profile.json and the plan came back at every Check.
    V4 t;
    t.Start();
    std::vector<CoopMods::Row> rows;
    std::string problem;
    CHECK(t.loader->AskOn("b-hud", true, &problem));
    REQUIRE(t.Row("b-hud", rows) != nullptr);
    CHECK(t.Row("b-hud", rows)->on);              // (shown as asked: a plan made from the rows is done)
    CHECK_FALSE(t.Row("b-hud", rows)->on_now);    // (this run plays without it: Restart needed)
    CHECK(Get(t.profile / "profile.json") == kTwo);   // (profile.json is never written while the game runs)
    const std::vector<CoopProfileMods::Switch> saved = CoopProfileMods::ReadSwitches(t.profile);
    REQUIRE(saved.size() == 1);
    CHECK(saved[0].id == "local/b-hud");
    CHECK(saved[0].path == "mods/b-hud");
    CHECK(saved[0].on);
    CHECK(t.loader->AskOn("b-hud", true, &problem));   // (again: nothing more)
    CHECK(CoopProfileMods::ReadSwitches(t.profile).size() == 1);
    t.loader->Tick();
    CHECK(t.edits.TakeJson(false, 0).empty());
    t.edits.SetCaps(true);                        // (a window that comes in this run is asked, once)
    t.loader->Tick();
    std::vector<std::string> sent = t.edits.TakeJson(true, 0);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].find("local/b-hud") != std::string::npos);
    t.loader->Tick();
    CHECK(t.edits.TakeJson(true, 0).empty());
    // the page's own switch is unchanged: refused without a window
    V4 u;
    u.Start();
    CHECK_FALSE(u.loader->SetOn("b-hud", true, &problem));
    CHECK(problem == CoopMods::kOldWindowLine);
    CHECK(CoopProfileMods::ReadSwitches(u.profile).empty());
}

TEST_CASE("mods v4: a seed Longshot has not recorded yet is also switched on at the next start (fix-rando-players-0142)") {
    // Owner's Join 2026-12-12: the seed built in the game was switched on through the window before Longshot found the
    // folder, then Longshot added it OFF ("added while the game runs"): profile.json kept it off, no coop-switch.txt.
    V4 t;
    Put(t.profile / "mods" / "randomizer-AB" / "romfs" / "a.bin", "s");
    Put(t.profile / "mods" / "randomizer-AB" / "mod.toml",
        "id = \"local/randomizer-ab\"\nname = \"randomizer-AB\"\nversion = \"0.9.1\"\n");
    t.Start();
    t.edits.SetCaps(true);
    std::vector<CoopMods::Row> rows;
    CHECK(t.loader->AskOn("randomizer-AB", true));
    REQUIRE(t.edits.TakeJson(true, 0).size() == 1);   // (the window is asked as before)
    std::vector<CoopProfileMods::Switch> saved = CoopProfileMods::ReadSwitches(t.profile);
    REQUIRE(saved.size() == 1);
    CHECK(saved[0].id == "local/randomizer-ab");
    CHECK(saved[0].path == "mods/randomizer-AB");
    CHECK(saved[0].on);
    CHECK(t.Row("randomizer-AB", rows)->on);
    CHECK(t.loader->AskOn("randomizer-AB", true));   // (again: nothing more)
    CHECK(t.edits.TakeJson(true, 0).empty());
    CHECK(CoopProfileMods::ReadSwitches(t.profile).size() == 1);
    // a folder profile.json names: the window alone, as before
    CHECK(t.loader->AskOn("b-hud", true));
    saved = CoopProfileMods::ReadSwitches(t.profile);
    CHECK(saved.size() == 1);
    CHECK(saved[0].id == "local/randomizer-ab");
}

TEST_CASE("mods v4: an ask the boot could not make is shown at the next run's start, one profile.json has made is dropped") {
    V4 t;
    std::string error;
    REQUIRE(CoopProfileMods::AskAtStart(t.profile, {"local/b-hud", "mods/b-hud", true}, &error));
    REQUIRE(CoopProfileMods::AskAtStart(t.profile, {"local/a-tunic", "mods/a-tunic", true}, &error));   // (on already)
    t.Start();
    std::vector<CoopMods::Row> rows;
    CHECK(t.Row("b-hud", rows)->on);
    CHECK(t.Row("a-tunic", rows)->on);
    t.edits.SetCaps(true);
    t.loader->Tick();
    const std::vector<std::string> sent = t.edits.TakeJson(true, 0);
    REQUIRE(sent.size() == 1);
    CHECK(sent[0].find("local/b-hud") != std::string::npos);
    CHECK(sent[0].find("a-tunic") == std::string::npos);
    // the window made it: profile.json has it, the ask is done with
    Put(t.profile / "profile.json", R"({ "v": 1, "mods": [ { "id": "local/a-tunic", "path": "mods/a-tunic", "on": true },
  { "id": "local/b-hud", "path": "mods/b-hud", "on": true } ] })");
    t.edits.Answer(1, true, "", {});
    (void)t.loader->PollEdits();
    CHECK(t.Row("b-hud", rows)->on);
    CHECK(CoopProfileMods::ReadSwitches(t.profile).empty());   // (made: the next start has nothing left to make)
    CHECK_FALSE(fs::exists(CoopProfileMods::SwitchFile(t.profile)));
    // with a window, a refused ask is profile.json's again
    V4 w;
    w.Start();
    w.edits.SetCaps(true);
    CHECK(w.loader->AskOn("b-hud", true));
    CHECK(w.Row("b-hud", rows)->on);
    CHECK(CoopProfileMods::ReadSwitches(w.profile).empty());   // (the window makes it: nothing for the start)
    REQUIRE(w.edits.TakeJson(true, 0).size() == 1);
    w.edits.Answer(1, false, "refused", {});
    (void)w.loader->PollEdits();
    CHECK_FALSE(w.Row("b-hud", rows)->on);
}

TEST_CASE("mods v4: a switch through the window after a saved ask is the last choice (the file and the ask are dropped)") {
    // review-fix-v4-rando-switch CHANGES 1+2: an ask saved with no window, then the player (SetOn) or the module (AskOn)
    // switches the same mod through a window that came: the next boot must not switch it back, the row must not stay asked.
    std::vector<CoopMods::Row> rows;
    {
        V4 t;   // the page's SetOn(off) before the queued ask was sent
        t.Start();
        CHECK(t.loader->AskOn("b-hud", true));
        REQUIRE(CoopProfileMods::ReadSwitches(t.profile).size() == 1);
        CHECK(t.Row("b-hud", rows)->on);
        t.edits.SetCaps(true);
        CHECK(t.loader->SetOn("b-hud", false));
        CHECK(CoopProfileMods::ReadSwitches(t.profile).empty());
        CHECK_FALSE(fs::exists(CoopProfileMods::SwitchFile(t.profile)));
        std::vector<std::string> sent = t.edits.TakeJson(true, 0);
        REQUIRE(sent.size() == 1);   // (the off only: the queued on is never sent after it)
        CHECK(sent[0].find("local/b-hud") != std::string::npos);
        CHECK(sent[0].find("false") != std::string::npos);
        t.loader->Tick();
        CHECK(t.edits.TakeJson(true, 0).empty());
        t.edits.Answer(1, true, "", {});   // (profile.json has b-hud off, as before)
        (void)t.loader->PollEdits();
        CHECK_FALSE(t.Row("b-hud", rows)->on);   // (not shown as asked any more)
        CHECK(Get(t.profile / "profile.json") == kTwo);
    }
    {
        V4 t;   // the queued ask sent and made by the window, then the page switches it off
        t.Start();
        CHECK(t.loader->AskOn("b-hud", true));
        t.edits.SetCaps(true);
        t.loader->Tick();
        REQUIRE(t.edits.TakeJson(true, 0).size() == 1);
        Put(t.profile / "profile.json", R"({ "v": 1, "mods": [ { "id": "local/a-tunic", "path": "mods/a-tunic", "on": true },
  { "id": "local/b-hud", "path": "mods/b-hud", "on": true } ] })");
        t.edits.Answer(1, true, "", {});
        (void)t.loader->PollEdits();
        CHECK(t.Row("b-hud", rows)->on);
        CHECK(CoopProfileMods::ReadSwitches(t.profile).empty());   // (made: a later window switch is not undone)
        CHECK(t.loader->SetOn("b-hud", false));
        REQUIRE(t.edits.TakeJson(true, 0).size() == 1);
        CHECK(CoopProfileMods::ReadSwitches(t.profile).empty());
    }
    {
        V4 t;   // the module's own AskOn(off) through a window that came (randomizer turned off)
        t.Start();
        CHECK(t.loader->AskOn("b-hud", true));
        t.edits.SetCaps(true);
        CHECK(t.loader->AskOn("b-hud", false));
        CHECK(CoopProfileMods::ReadSwitches(t.profile).empty());
        const std::vector<std::string> sent = t.edits.TakeJson(true, 0);
        REQUIRE(sent.size() == 1);
        CHECK(sent[0].find("false") != std::string::npos);
        t.loader->Tick();
        CHECK(t.edits.TakeJson(true, 0).empty());   // (the earlier on is not sent after it)
        CHECK_FALSE(t.Row("b-hud", rows)->on);
    }
    {
        V4 t;   // a file left by an earlier run, then the page's SetOn(off) in this run
        std::string error;
        REQUIRE(CoopProfileMods::AskAtStart(t.profile, {"local/b-hud", "mods/b-hud", true}, &error));
        t.Start();
        CHECK(t.Row("b-hud", rows)->on);
        t.edits.SetCaps(true);
        CHECK(t.loader->SetOn("b-hud", false));
        CHECK(CoopProfileMods::ReadSwitches(t.profile).empty());
        REQUIRE(t.edits.TakeJson(true, 0).size() == 1);
        t.loader->Tick();
        CHECK(t.edits.TakeJson(true, 0).empty());
        t.edits.Answer(1, true, "", {});
        (void)t.loader->PollEdits();
        CHECK_FALSE(t.Row("b-hud", rows)->on);
    }
}

TEST_CASE("mods v4: ForgetAtStart takes out only the ids named and removes an empty file") {
    V4 t;
    std::string error;
    CHECK(CoopProfileMods::ForgetAtStart(t.profile, {"local/b-hud"}, &error));   // (no file: nothing to do)
    REQUIRE(CoopProfileMods::AskAtStart(t.profile, {"local/b-hud", "mods/b-hud", true}, &error));
    REQUIRE(CoopProfileMods::AskAtStart(t.profile, {"local/a-tunic", "mods/a-tunic", false}, &error));
    CHECK(CoopProfileMods::ForgetAtStart(t.profile, {"local/b-hud"}, &error));
    const std::vector<CoopProfileMods::Switch> left = CoopProfileMods::ReadSwitches(t.profile);
    REQUIRE(left.size() == 1);
    CHECK(left[0].id == "local/a-tunic");
    CHECK(CoopProfileMods::ForgetAtStart(t.profile, {"local/a-tunic"}, &error));
    CHECK_FALSE(fs::exists(CoopProfileMods::SwitchFile(t.profile)));
}

namespace {
// LONGSHOT_PROFILE for one test (put back after; the pack's row name is v4's with it: CoopProfileMods::PackName)
struct ProfileEnvM {
    std::string before;
    bool had = false;
    explicit ProfileEnvM(const std::string& value) {
        if (const char* b = std::getenv(CoopProfileMods::kProfileEnv)) {
            had = true;
            before = b;
        }
        Set(value.c_str());
    }
    ~ProfileEnvM() { Set(had ? before.c_str() : nullptr); }
    static void Set(const char* value) {
#ifdef _WIN32
        _putenv_s(CoopProfileMods::kProfileEnv, value != nullptr ? value : "");
#else
        if (value != nullptr) setenv(CoopProfileMods::kProfileEnv, value, 1); else unsetenv(CoopProfileMods::kProfileEnv);
#endif
    }
};
}  // namespace

TEST_CASE("mods v4: the puppet pack is indexed where profile.json lists it (Character Select before coop-puppet)") {
    // Lane-v4 (mod order): Character Select listed first, coop-puppet last. v4's loader serves coop-puppet's tables (the
    // last entry wins; the kit merges into them), so the module must not take Character Select's as the game's.
    const char* cs_first = R"({ "v": 1, "mods_recorded": 1, "mods": [
  { "id": "local/OoT Character Select", "path": "mods/OoT Character Select", "on": true },
  { "id": "local/coop-puppet", "path": "mods/coop-puppet", "on": true } ] })";
    const char* pack_first = R"({ "v": 1, "mods_recorded": 1, "mods": [
  { "id": "local/coop-puppet", "path": "mods/coop-puppet", "on": true },
  { "id": "local/OoT Character Select", "path": "mods/OoT Character Select", "on": true } ] })";
    for (const char* list : {cs_first, pack_first}) {
        V4 t(list);
        const ProfileEnvM env(t.profile.string());
        const fs::path table = fs::path("romfs") / "System" / "Resource" / "ResourceSizeTable.Product.111.rsizetable.zs";
        Put(t.profile / "mods" / "OoT Character Select" / table, "cs");
        Put(t.profile / "mods" / "coop-puppet" / table, "pack");
        t.Start();
        const std::vector<std::string> indexed = t.loader->Indexed();
        REQUIRE_FALSE(indexed.empty());
        const auto outside = CoopRando::OutsideSizeTable(t.profile / "mods", t.loader->Rows(), &indexed, nullptr, nullptr);
        if (list == cs_first) {
            CHECK(indexed.back() == "coop-puppet");
            CHECK_FALSE(outside.has_value());   // (the pack's table wins: puppets on)
        } else {
            CHECK(indexed.back() == "OoT Character Select");
            REQUIRE(outside.has_value());       // (Character Select's wins, not merged here)
            CHECK(*outside == "OoT Character Select");
        }
    }
}

TEST_CASE("mods v4: row 1224: a folder profile.json does not name loads after every listed one (it wins), as v4 orders") {
    // (fix-rows-winner-mod-order-0144: v4's loader puts the list's rows first, the others after them by id, and the last
    // one's file wins; the module ranked a not-named folder under the listed ones and blamed the listed mod's table,
    // which the game did not read: the kit's merge (merge_tables.py profile_order) had put the rows into the nested one's)
    const std::string fierce = "Fierce Deity Mask - OG";
    const std::string nested = "MajorasMask-v1.0.2/MajorasMask-v1.0.2/MajorasMask";
    const auto list_of = [](const std::string& listed, bool recorded) {
        // (the pack listed first, so the mods' own order decides; the case above has the pack listed last)
        return std::string(R"({ "v": 1, )") + (recorded ? R"("mods_recorded": 1, )" : "") + R"("mods": [ )" +
               R"({ "id": "local/coop-puppet", "path": "mods/coop-puppet", "on": true })" +
               (listed.empty() ? "" : R"(, { "id": "local/)" + listed + R"(", "path": "mods/)" + listed + R"(", "on": true })") +
               " ] }";
    };
    struct Case {
        std::string listed;
        bool recorded;
        std::string winner;
    };
    for (const Case& c : {Case{fierce, false, nested}, Case{nested, false, fierce}, Case{"", false, nested},
                          Case{fierce, true, fierce}}) {
        V4 t(list_of(c.listed, c.recorded));
        const ProfileEnvM env(t.profile.string());
        const fs::path table = fs::path("romfs") / "System" / "Resource" / "ResourceSizeTable.Product.111.rsizetable.zs";
        Put(t.profile / "mods" / fierce / table, "fierce");
        Put(t.profile / "mods" / "MajorasMask-v1.0.2" / "MajorasMask-v1.0.2" / "MajorasMask" / table, "nested");
        Put(t.profile / "mods" / "coop-puppet" / table, "pack");
        t.Start();
        const std::vector<std::string> indexed = t.loader->Indexed();
        REQUIRE_FALSE(indexed.empty());
        CAPTURE(c.listed);
        CAPTURE(c.recorded);
        CHECK(indexed.back() == c.winner);
        const auto outside = CoopRando::OutsideSizeTable(t.profile / "mods", t.loader->Rows(), &indexed, nullptr, nullptr);
        REQUIRE(outside.has_value());
        CHECK(*outside == c.winner);
    }
}

TEST_CASE("mods v4: a mod whose mod.toml asks to load last is indexed below every other, wherever the list has it") {
    // (fix-ootrr-menu-0152: a randomizer seed says order = "last"; v4's loader puts it below every other row, so its
    // files win though profile.json lists it first; merge_tables.py profile_order orders the same)
    const fs::path table = fs::path("romfs") / "System" / "Resource" / "ResourceSizeTable.Product.111.rsizetable.zs";
    for (const bool last : {true, false}) {
        V4 t(R"({ "v": 1, "mods": [
  { "id": "local/randomizer-ab", "path": "mods/randomizer-AB", "on": true },
  { "id": "local/coop-puppet", "path": "mods/coop-puppet", "on": true },
  { "id": "local/OoT Character Select", "path": "mods/OoT Character Select", "on": true } ] })");
        const ProfileEnvM env(t.profile.string());
        for (const char* m : {"randomizer-AB", "coop-puppet", "OoT Character Select", "unnamed"}) {
            Put(t.profile / "mods" / m / table, m);
        }
        Put(t.profile / "mods" / "randomizer-AB" / "mod.toml",
            std::string("id = \"local/randomizer-ab\"\n") + (last ? "order = \"last\"   # wins\n" : "order = \"normal\"\n"));
        t.Start();
        const std::vector<std::string> indexed = t.loader->Indexed();
        CAPTURE(last);
        // (a-tunic and b-hud are the two mods V4 always makes; not in this list, so they come after it by name)
        CHECK(indexed == (last ? std::vector<std::string>{"coop-puppet", "OoT Character Select", "a-tunic", "b-hud", "unnamed",
                                                          "randomizer-AB"}
                               : std::vector<std::string>{"randomizer-AB", "coop-puppet", "OoT Character Select", "a-tunic",
                                                          "b-hud", "unnamed"}));
    }
}
