// SPDX-License-Identifier: GPL-3.0-or-later
// Original game's boot edit on Longshot v4 and the start's helpers (hookshot/src/coop_start_merge.h, design-longshot4-p4
// 2.9 P-A/P-B): code-free manual mods only, net/ipc and code and store mods through the window, a confined game writes
// nothing, a busy lock writes nothing, a failed write keeps the .bak and the saved list.
#include <doctest/doctest.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#ifdef _WIN32
#include <share.h>
#endif

#include "coop_mods_edits.h"
#include "coop_profile_mods.h"
#include "coop_start_merge.h"
#include "../test_temp.h"

using namespace CoopStartMerge;
namespace fs = std::filesystem;

namespace {

std::string Slurp(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

void Put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

// A fake Io: the lock and the write as the test says; writes really go to disk when kOk.
struct FakeIo final : Io {
    Lock lock = Lock::kOk;
    Write write = Write::kOk;
    int locks = 0, releases = 0, writes = 0;
    Lock TakeLock(const fs::path&, std::string* error) override {
        ++locks;
        if (lock == Lock::kDenied) *error = "access denied";
        return lock;
    }
    void ReleaseLock() override { ++releases; }
    Write WriteInPlace(const fs::path& file, const std::string& text, std::string* error) override {
        ++writes;
        if (write == Write::kOk) {
            Put(file, text);
        } else {
            *error = write == Write::kDenied ? "access denied" : "disk full";
            if (write == Write::kFailed) Put(fs::path(file) += ".bak", text);
        }
        return write;
    }
};

struct Profile {
    fs::path root, profile, home;
    explicit Profile(const char* name) : root(ModTestDir(name)), profile(root / "profile"), home(root / "squadala") {
        // grass: code-free; chat: code-free but asks net; code: an exefs patch; puppet: ours; store/seed: no path
        Put(profile / "mods" / "grass" / "romfs" / "a.bin", "x");
        Put(profile / "mods" / "chat" / "mod.toml", "[mod]\nid = \"local/chat\"\npermissions = [\"ui\", \"net:*\"]\n");
        Put(profile / "mods" / "chat" / "main.ts", "x");
        Put(profile / "mods" / "code" / "exefs" / "a.ips", "x");
        Put(profile / "mods" / "coop-puppet" / "romfs" / "b.bin", "x");
        fs::create_directories(home);
    }
    void List(const std::string& mods, bool recorded = true) {
        Put(profile / "profile.json", std::string("{\n  \"v\": 1,\n") + (recorded ? "  \"mods_recorded\": true,\n" : "") +
                                          "  \"mods\": [" + mods + "]\n}\n");
    }
    CoopProfileMods::List Read() const { return CoopProfileMods::Read(profile); }
    bool On(const std::string& id) const {
        for (const auto& e : Read().entries)
            if (e.id == id) return e.on;
        FAIL("no entry " << id);
        return false;
    }
};

const char* kAll =
    "{\"id\": \"local/grass\", \"path\": \"mods/grass\", \"on\": false},"
    "{\"id\": \"local/chat\", \"path\": \"mods/chat\", \"on\": false},"
    "{\"id\": \"local/code\", \"path\": \"mods/code\", \"on\": false},"
    "{\"id\": \"someone/seed\", \"version\": \"1.0.0\", \"on\": false},"
    "{\"id\": \"local/coop-puppet\", \"path\": \"mods/coop-puppet\", \"on\": true}";

bool Has(const std::vector<std::string>& v, const std::string& s) {
    for (const auto& x : v)
        if (x == s || x.find(s) != std::string::npos) return true;
    return false;
}

}  // namespace

TEST_CASE("start merge: the home is <version>/squadala for a builds/<name> game, else the game folder") {
    CHECK(Home(fs::path("C:/L/longshot-4.0.0/builds/default")) == fs::path("C:/L/longshot-4.0.0/squadala"));
    CHECK(Home(fs::path("C:/L/longshot-4.0.0/builds/ab12/")) == fs::path("C:/L/longshot-4.0.0/squadala"));
    CHECK(Home(fs::path("C:/dev/game")) == fs::path("C:/dev/game"));
    // fix-rc-mods-tab-0141: Squadala's folder from api.game_dir, the module home itself (patch-v4 0027) or a build folder
    CHECK(SquadalaHome(fs::path("C:/S/longshot-4.1.0/squadala")) == fs::path("C:/S"));
    CHECK(SquadalaHome(fs::path("C:/S/longshot-4.1.0/squadala/")) == fs::path("C:/S"));
    CHECK(SquadalaHome(fs::path("C:/S/longshot-4.1.0/builds/9286554bda110eeb")) == fs::path("C:/S"));
    CHECK(SquadalaHome(fs::path("C:/dev/game")).empty());   // (v3 / a developer's game: none)
}

TEST_CASE("start merge: the saved list, one id a line: net and ipc permissions asked or not") {
    CHECK(ParseSaved("# c\r\nlocal/a\r\n\n  someone/b \nlocal/a\n") == std::vector<std::string>{"local/a", "someone/b"});
    CHECK(ParseSaved(SavedText({"x/y", "local/z"})) == std::vector<std::string>{"x/y", "local/z"});
    CHECK_FALSE(AsksNetOrIpc("[mod]\nid = \"a\"\npermissions = [\"ui\", \"gfx.seen\"]\n"));
    CHECK_FALSE(AsksNetOrIpc("[mod]\nname = \"permissions = [ipc]\"\n"));   // (not a key)
    CHECK(AsksNetOrIpc("permissions = [\"net:https://x.org\"]\n"));
    CHECK(AsksNetOrIpc("[mod]\noptionalPermissions = [\n  \"ui\", # c\n  'net.lan',\n]\n"));
    CHECK(AsksNetOrIpc("\"permissions\" = [\"ipc\"]"));
    CHECK(AsksNetOrIpc("permissions = \"ui\"\n"));        // (not an array: cannot be made out = asks)
    CHECK(AsksNetOrIpc("permissions = [\"ui\", \n"));     // (not closed)
}

TEST_CASE("start merge: Original game off: a code-free saved mod on in place, code/store/net through the window") {
    Profile p("start-merge-off");
    p.List(kAll);
    const std::string before = Slurp(p.profile / "profile.json");
    Put(p.home / kOriginalFile, SavedText({"local/grass", "local/chat", "local/code", "someone/seed", "local/gone"}));
    FakeIo io;
    const Boot b = BootOriginal(p.profile, p.home, false, false, io);
    CHECK(io.locks == 1);
    CHECK(io.releases == 1);
    CHECK(p.On("local/grass"));                 // on in THIS start
    CHECK_FALSE(p.On("local/chat"));            // asks net: the builder's set_mods
    CHECK_FALSE(p.On("local/code"));
    CHECK(b.when_window == std::vector<std::string>{"local/chat", "local/code", "someone/seed"});
    CHECK(b.left_out == std::vector<std::string>{"local/gone"});
    CHECK(Has(b.log, "left as they were: local/gone (no longer installed)"));
    CHECK(b.remove_saved_on_ok);
    CHECK(fs::exists(p.home / kOriginalFile));   // (kept until the window answered ok)
    // every other byte kept: only grass's "on" changed
    std::string expect = before;
    const auto at = expect.find("\"on\": false");
    expect.replace(at, std::string("\"on\": false").size(), "\"on\": true");
    CHECK(Slurp(p.profile / "profile.json") == expect);
}

TEST_CASE("start merge: Original game off with only code-free mods: the saved list removed at once") {
    Profile p("start-merge-off-done");
    p.List(kAll);
    Put(p.home / kOriginalFile, SavedText({"local/grass", "local/coop-puppet"}));
    FakeIo io;
    const Boot b = BootOriginal(p.profile, p.home, false, false, io);
    CHECK(b.when_window.empty());
    CHECK(p.On("local/grass"));
    CHECK_FALSE(fs::exists(p.home / kOriginalFile));
    // no saved list: nothing read, nothing locked
    FakeIo io2;
    BootOriginal(p.profile, p.home, false, false, io2);
    CHECK(io2.locks == 0);
}

TEST_CASE("start merge: Original game on: a code-free mod found on is switched off, code and store left on and logged") {
    Profile p("start-merge-on");
    p.List("{\"id\": \"local/grass\", \"path\": \"mods/grass\", \"on\": true},"
           "{\"id\": \"local/code\", \"path\": \"mods/code\"},"
           "{\"id\": \"someone/seed\", \"on\": true},"
           "{\"id\": \"local/coop-puppet\", \"path\": \"mods/coop-puppet\", \"on\": true}",
           false);
    FakeIo io;
    const Boot b = BootOriginal(p.profile, p.home, true, false, io);
    CHECK_FALSE(p.On("local/grass"));
    CHECK(p.On("local/code"));
    CHECK(p.On("someone/seed"));
    CHECK(p.On("local/coop-puppet"));   // ours
    CHECK(Has(b.log, "local/code is on and has code"));
    CHECK(Has(b.log, "someone/seed is on and has code"));
    CHECK(b.when_window.empty());       // (no pipe in Original game)
    // no mods_recorded: a folder with no entry (chat) is added off when code-free
    bool chat = false;
    for (const auto& e : p.Read().entries) chat = chat || (e.id == "local/chat" && !e.on);
    CHECK(chat);
}

TEST_CASE("start merge: Original game on, no mods_recorded: an OOTRR 0.9.1 seed folder gets its mod.toml id, not local/<folder>") {
    // Longshot 4 names a folder with a mod.toml by that file's id (loader/mod.rs find_mods) and matches entries by exact
    // id (read_state): local/randomizer-AB would be a junk entry Longshot never applies.
    Profile p("start-merge-toml");
    Put(p.profile / "mods" / "randomizer-AB" / "romfs" / "a.bin", "s");
    Put(p.profile / "mods" / "randomizer-AB" / "mod.toml", "id = \"local/randomizer-ab\"\nversion = \"0.9.1\"\n");
    p.List("{\"id\": \"local/grass\", \"path\": \"mods/grass\", \"on\": true}", false);
    FakeIo io;
    BootOriginal(p.profile, p.home, true, false, io);
    bool toml = false, junk = false;
    for (const auto& e : p.Read().entries) {
        toml = toml || (e.id == "local/randomizer-ab" && e.path == "mods/randomizer-AB" && !e.on);
        junk = junk || e.id == "local/randomizer-AB";
    }
    CHECK(toml);
    CHECK_FALSE(junk);
}

TEST_CASE("start merge: Original game on, no mods_recorded: a stale entry with the folder's path but another id does not name it") {
    // Longshot 4 matches entries by exact id (loader/mod.rs:1849): {someone/old, mods/grass} is not grass's switch, so
    // grass (local/grass, no entry, list not recorded) is ON in Longshot and Original game must add local/grass off.
    Profile p("start-merge-stale-path");
    p.List("{\"id\": \"someone/old\", \"path\": \"mods/grass\", \"on\": false}", false);
    FakeIo io;
    BootOriginal(p.profile, p.home, true, false, io);
    bool grass = false;
    for (const auto& e : p.Read().entries) grass = grass || (e.id == "local/grass" && e.path == "mods/grass" && !e.on);
    CHECK(grass);
}

TEST_CASE("start merge: a busy edit lock writes nothing and keeps everything for the next start") {
    Profile p("start-merge-busy");
    p.List(kAll);
    const std::string before = Slurp(p.profile / "profile.json");
    Put(p.home / kOriginalFile, SavedText({"local/grass", "local/code"}));
    FakeIo io;
    io.lock = Lock::kBusy;
    const Boot b = BootOriginal(p.profile, p.home, false, false, io);
    CHECK(io.writes == 0);
    CHECK(b.when_window.empty());
    CHECK(Slurp(p.profile / "profile.json") == before);
    CHECK(fs::exists(p.home / kOriginalFile));
    CHECK(Has(b.log, "edit lock is held"));
}

TEST_CASE("start merge: a confined game writes nothing: every saved mod through the window, ON only logs") {
    Profile p("start-merge-confined");
    p.List(kAll);
    const std::string before = Slurp(p.profile / "profile.json");
    Put(p.home / kOriginalFile, SavedText({"local/grass", "local/code", "local/gone"}));
    for (int how = 0; how < 3; ++how) {   // HOS_SANDBOX set; the lock refused; the write refused
        FakeIo io;
        if (how == 1) io.lock = Lock::kDenied;
        if (how == 2) io.write = Write::kDenied;
        const Boot b = BootOriginal(p.profile, p.home, false, how == 0, io);
        CHECK(io.locks == (how == 0 ? 0 : 1));
        CHECK(b.when_window == std::vector<std::string>{"local/grass", "local/code"});
        CHECK(b.left_out == std::vector<std::string>{"local/gone"});
        CHECK(b.remove_saved_on_ok);
        CHECK(Has(b.log, "confined game"));
        CHECK(Slurp(p.profile / "profile.json") == before);
        CHECK(fs::exists(p.home / kOriginalFile));
    }
    p.List("{\"id\": \"local/grass\", \"path\": \"mods/grass\", \"on\": true}");
    FakeIo io;
    const Boot on = BootOriginal(p.profile, p.home, true, true, io);
    CHECK(io.writes == 0);
    CHECK(p.On("local/grass"));
    CHECK(Has(on.log, "local/grass is on"));
}

TEST_CASE("start merge: a write that fails after the .bak keeps the .bak, the saved list and logs where it is") {
    Profile p("start-merge-failed");
    p.List(kAll);
    Put(p.home / kOriginalFile, SavedText({"local/grass"}));
    FakeIo io;
    io.write = Write::kFailed;
    const Boot b = BootOriginal(p.profile, p.home, false, false, io);
    CHECK(Has(b.log, "coop: profile.json write failed (disk full); its copy is "));
    CHECK(fs::exists(p.profile / "profile.json.bak"));
    CHECK(fs::exists(p.home / kOriginalFile));
    CHECK_FALSE(b.remove_saved_on_ok);
}

TEST_CASE("start merge: the real lock and in-place write: same file (no move), .bak gone, a second holder is busy") {
    Profile p("start-merge-real");
    p.List(kAll);
    Put(p.home / kOriginalFile, SavedText({"local/grass"}));
    auto holder = RealIo();
    std::string error;
    REQUIRE(holder->TakeLock(p.profile, &error) == Lock::kOk);
    auto io = RealIo();
    const Boot busy = BootOriginal(p.profile, p.home, false, false, *io);
    CHECK(Has(busy.log, "edit lock is held"));
    CHECK_FALSE(p.On("local/grass"));
    holder->ReleaseLock();
    const Boot b = BootOriginal(p.profile, p.home, false, false, *io);
    CHECK(p.On("local/grass"));
    CHECK_FALSE(fs::exists(p.profile / "profile.json.bak"));
    CHECK_FALSE(fs::exists(p.home / kOriginalFile));
    CHECK(fs::exists(p.profile / kEditLock));
}

TEST_CASE("start merge: switching Original game on saves the on ids once, then asks the window with our ids") {
    Profile p("start-merge-switch");
    p.List("{\"id\": \"local/grass\", \"path\": \"mods/grass\"}, {\"id\": \"someone/seed\", \"on\": false},"
           "{\"id\": \"local/coop-puppet\", \"path\": \"mods/coop-puppet\"}, {\"id\": \"system/graphics\", \"on\": true}");
    CoopModsEdits::Edits edits;
    std::string why;
    REQUIRE(SwitchOn(p.profile, p.home, edits, &why));
    CHECK(ParseSaved(Slurp(p.home / kOriginalFile)) == std::vector<std::string>{"local/grass"});
    edits.SetCaps(true);
    const auto json = edits.TakeJson(true, 0);
    REQUIRE(json.size() == 1);
    CHECK(json[0].find("\"original\":\"on\"") != std::string::npos);
    CHECK(json[0].find("local/coop-puppet") != std::string::npos);
    // a second ON keeps the player's list
    p.List("{\"id\": \"local/grass\", \"path\": \"mods/grass\", \"on\": false}");
    REQUIRE(SwitchOn(p.profile, p.home, edits, &why));
    CHECK(ParseSaved(Slurp(p.home / kOriginalFile)) == std::vector<std::string>{"local/grass"});
}

TEST_CASE("start merge: a watched request's result is kept for its sender as well as the page") {
    CoopModsEdits::Edits edits;
    const auto seq = edits.SetMods({{"local/code", true}}, true);
    const auto plain = edits.SetMods({{"local/x", true}});
    CHECK_FALSE(edits.TakeWatched(seq));
    CHECK(edits.TakeJson(true, 0).size() == 2);   // (sent: answers count only then)
    edits.Answer(seq, true, "", {"local/gone"});
    edits.Answer(plain, true, "", {});
    const auto r = edits.TakeWatched(seq);
    REQUIRE(r);
    CHECK(r->ok);
    CHECK(r->skipped == std::vector<std::string>{"local/gone"});
    CHECK_FALSE(edits.TakeWatched(seq));     // (once)
    CHECK_FALSE(edits.TakeWatched(plain));   // (not watched)
    CHECK(edits.TakeResults().size() == 2);
}

extern "C" void hos_coop_before_mods(const char* game_dir, const char* profile_dir);

namespace {
std::string U8(const fs::path& p) {
    const auto u = p.u8string();
    return std::string(u.begin(), u.end());
}
std::string LastLine(const fs::path& p) {
    std::string t = Slurp(p);
    while (!t.empty() && t.back() == '\n') t.pop_back();
    return t.substr(t.find_last_of('\n') == std::string::npos ? 0 : t.find_last_of('\n') + 1);
}
}  // namespace

TEST_CASE("start merge: the boot call: no profile, no kit, a kit without Python, the kit found by coop-kit.txt") {
    Profile p("start-merge-boot");
    const fs::path version = p.root / "longshot-4.0.0";
    const fs::path game = version / "builds" / "default";
    fs::create_directories(game);
    const fs::path home = version / "squadala";
    hos_coop_before_mods(U8(game).c_str(), "");
    if (std::getenv("LONGSHOT_PROFILE") == nullptr) CHECK(LastLine(home / kOutFile) == "no profile");
    TakeBootLog();
    p.List("{\"id\": \"local/grass\", \"path\": \"mods/grass\", \"on\": true}");
    hos_coop_before_mods(U8(game).c_str(), U8(p.profile).c_str());
    CHECK(LastLine(OutFile(home, p.profile)) == "no kit");
    REQUIRE(CoopProfileMods::Boot());
    CHECK(CoopProfileMods::Boot()->entries.size() == 1);   // (the boot read)
    const fs::path kit = p.root / "kit";
    Put(kit / "tools" / "puppet_pack" / "merge_tables.py", "print('merged')\n");
    Put(home / kKitFile, U8(kit) + "\r\n");
    REQUIRE(FindKit(game, home));
    CHECK(*FindKit(game, home) == kit);
#ifdef _WIN32
    hos_coop_before_mods(U8(game).c_str(), U8(p.profile).c_str());
    CHECK(LastLine(OutFile(home, p.profile)) == "no python");   // (the kit's own Python only)
    // Longshot 4 (design-v4-kit-mods P2): the pinned Python the v4 start keeps in Squadala home, <home>\..\..\python
    // (here p.root/python), is found: the merge is started with it. A fake program cannot start, so the out file says
    // "no python" again, but the log names that Python ("could not be started (<home>\..\..\python\python.exe)").
    Put(p.root / "python" / "python.exe", "not a program");
    TakeBootLog();
    hos_coop_before_mods(U8(game).c_str(), U8(p.profile).c_str());
    bool merging = false, home_python = false;
    for (const auto& l : TakeBootLog()) {
        merging = merging || l.find("coop: merge: merging") != std::string::npos;
        home_python = home_python || (l.find("could not be started") != std::string::npos &&
                                      l.find("..\\..\\python\\python.exe") != std::string::npos);
    }
    CHECK(merging);
    CHECK(home_python);
    fs::remove_all(p.root / "python");
#endif
    // a kit file naming a folder without the tool: not a kit (the names under it are fixed)
    Put(home / kKitFile, U8(p.root / "elsewhere") + "\n");
    CHECK_FALSE(FindKit(game, home));
    // Original game on (the kit's coop-options.ini beside its tool): the fix-up, no merge
    Put(home / kKitFile, U8(kit) + "\n");
    Put(kit / "coop-options.ini", "original_game = on\n");
    fs::remove(OutFile(home, p.profile));
    hos_coop_before_mods(U8(game).c_str(), U8(p.profile).c_str());
    CHECK_FALSE(p.On("local/grass"));
    CHECK_FALSE(fs::exists(OutFile(home, p.profile)));
    bool said = false;
    for (const auto& l : TakeBootLog()) said = said || l.find("put in step") != std::string::npos;
    CHECK(said);
}

TEST_CASE("start merge: the merge's Python is the first with zstandard, not the first that exists (row 1924)") {
    const std::vector<fs::path> c{"home/python3", "kit/python3", "/usr/bin/python3"};
    // the home one has it: the probe stops there
    int asked = 0;
    auto p = PickPython(c, [&](const fs::path& x) { ++asked; return x == c[0] ? 1 : 0; });
    CHECK(p.python == c[0]);
    CHECK_FALSE(p.no_zstd);
    CHECK(asked == 1);
    // row 1924: no builder Python found, the system's runs without it: no merge, said why
    p = PickPython(std::vector<fs::path>{c[2]}, [](const fs::path&) { return 0; });
    CHECK(p.python.empty());
    CHECK(p.no_zstd);
    // a later one has it: that one
    p = PickPython(c, [&](const fs::path& x) { return x == c[2] ? 1 : 0; });
    CHECK(p.python == c[2]);
    // one that could not start and one without: no merge (none could run it)
    p = PickPython(c, [&](const fs::path& x) { return x == c[0] ? -1 : 0; });
    CHECK(p.no_zstd);
    // none could be started at all: the first, so its start fails and is said (as before)
    p = PickPython(c, [](const fs::path&) { return -1; });
    CHECK(p.python == c[0]);
    CHECK_FALSE(p.no_zstd);
    CHECK(PickPython(std::vector<fs::path>{}, [](const fs::path&) { return 1; }).python.empty());
}

TEST_CASE("start merge: a confined game starts no merge and says confined") {
    Profile p("start-merge-confined");
    const fs::path version = p.root / "longshot-4.0.0";
    const fs::path game = version / "builds" / "default";
    fs::create_directories(game);
    const fs::path home = version / "squadala";
    const fs::path kit = p.root / "kit";
    Put(kit / "tools" / "puppet_pack" / "merge_tables.py", "print('merged')\n");
    Put(home / kKitFile, U8(kit) + "\n");
    p.List("{\"id\": \"local/grass\", \"path\": \"mods/grass\", \"on\": true}");
    const char* had = std::getenv(kSandboxEnv);
    const std::string before = had ? had : "";
#ifdef _WIN32
    _putenv_s(kSandboxEnv, "1");
#else
    setenv(kSandboxEnv, "1", 1);
#endif
    TakeBootLog();
    hos_coop_before_mods(U8(game).c_str(), U8(p.profile).c_str());
#ifdef _WIN32
    _putenv_s(kSandboxEnv, before.c_str());
#else
    if (had) setenv(kSandboxEnv, before.c_str(), 1); else unsetenv(kSandboxEnv);
#endif
    CHECK(LastLine(OutFile(home, p.profile)) == "confined");
    bool said = false;
    for (const auto& l : TakeBootLog()) said = said || l == "coop: merge: not run, the game is confined";
    CHECK(said);
}

TEST_CASE("start merge: two games of one install (v4 local co-op) each write their own out file, one held by a merge") {
    // Audit finding 5: Home(game) is one folder for every game of an install; the out file there was shared, and Spawn
    // holds it unshared for writing for the whole merge, so a second game's merge could not start ("could not be started").
    Profile a("start-merge-two-a"), b("start-merge-two-b");
    const fs::path game = a.root / "longshot-4.0.0" / "builds" / "default";
    fs::create_directories(game);
    const fs::path home = Home(game);
    CHECK(OutFile(home, {}) == home / kOutFile);   // (no profile: no merge is started, only "no profile")
    CHECK(OutFile(home, a.profile) == a.profile / "squadala" / kOutFile);
    CHECK(OutFile(home, a.profile) != OutFile(home, b.profile));
    a.List("{\"id\": \"local/grass\", \"path\": \"mods/grass\", \"on\": true}");
    b.List("{\"id\": \"local/grass\", \"path\": \"mods/grass\", \"on\": true}");
    fs::remove_all(SavedHome(a.profile));   // (made by the boot call itself)
    hos_coop_before_mods(U8(game).c_str(), U8(a.profile).c_str());
    REQUIRE(LastLine(OutFile(home, a.profile)) == "no kit");
#ifdef _WIN32
    // a's merge runs: its out file held as Spawn holds it (writes not shared) while b starts
    FILE* held = _wfsopen(OutFile(home, a.profile).c_str(), L"ab", _SH_DENYWR);
    REQUIRE(held != nullptr);
#endif
    hos_coop_before_mods(U8(game).c_str(), U8(b.profile).c_str());
    CHECK(LastLine(OutFile(home, b.profile)) == "no kit");
#ifdef _WIN32
    std::fclose(held);
#endif
    CHECK(LastLine(OutFile(home, a.profile)) == "no kit");   // (b's word never lands in a's file)
    CHECK_FALSE(fs::exists(home / kOutFile));
    TakeBootLog();
}

TEST_CASE("start merge: the boot call puts back the list saved in the profile's own squadala folder") {
    Profile p("start-merge-saved-home");
    const fs::path version = p.root / "longshot-4.0.0";
    const fs::path game = version / "builds" / "default";
    fs::create_directories(game);
    const fs::path home = version / "squadala";
    const fs::path kit = p.root / "kit";
    Put(kit / "tools" / "puppet_pack" / "merge_tables.py", "print('merged')\n");
    Put(kit / "coop-options.ini", "original_game = off\n");
    Put(home / kKitFile, U8(kit) + "\n");
    CHECK(SavedHome(p.profile) == p.profile / "squadala");
    p.List("{\"id\": \"local/grass\", \"path\": \"mods/grass\", \"on\": false}");
    Put(home / kOriginalFile, SavedText({"local/other"}));   // (the module home: not this profile's list)
    Put(SavedHome(p.profile) / kOriginalFile, SavedText({"local/grass"}));
    TakeBootLog();
    hos_coop_before_mods(U8(game).c_str(), U8(p.profile).c_str());
    TakeBootLog();
    CHECK(p.On("local/grass"));
    CHECK_FALSE(fs::exists(SavedHome(p.profile) / kOriginalFile));
    CHECK(fs::exists(home / kOriginalFile));
}

TEST_CASE("start merge: Original game leaves Longshot's system mods as they are") {
    Profile p("start-merge-system");
    p.List("{\"id\": \"system/squadala\", \"on\": true}, {\"id\": \"local/grass\", \"path\": \"mods/grass\"}");
    auto io = RealIo();
    const Boot b = BootOriginal(p.profile, p.home, true, true, *io);   // (confined: only the log lines)
    for (const auto& l : b.log) CHECK(l.find("system/squadala") == std::string::npos);
    CHECK(KeptByOriginal(CoopProfileMods::Entry{"system/graphics", "", true}));
    CHECK_FALSE(KeptByOriginal(CoopProfileMods::Entry{"someone/systems", "", true}));
}

TEST_CASE("start merge: the module's switches of last run are made at boot, a code mod and a path out of mods/ are left") {
    // fix-v4-rando-switch: the randomizer switched its seed on in a game with no Squadala window (the kit's start);
    // the next start puts it in profile.json before the game reads it (an OOTRR seed folder with no entry: added).
    Profile p("start-merge-switches");
    p.List(kAll);
    Put(p.profile / "mods" / "randomizer-X-open-1" / "romfs" / "a.bin", "x");
    Put(p.profile / "mods" / "randomizer-X-open-1" / "mod.toml", "id = \"local/randomizer-x-open-1\"\n");
    {
        const auto parsed = CoopProfileMods::ParseSwitches("# c\r\non\tlocal/a\tmods/a\r\noff\tlocal/a\tmods/a\nbad\n");
        REQUIRE(parsed.size() == 1);   // (the last line of an id wins; a comment and a bad line are skipped)
        CHECK(parsed[0].id == "local/a");
        CHECK_FALSE(parsed[0].on);
        CHECK(parsed[0].path == "mods/a");
    }
    std::string error;
    REQUIRE(CoopProfileMods::AskAtStart(p.profile, {"local/grass", "mods/grass", false}, &error));
    REQUIRE(CoopProfileMods::AskAtStart(p.profile, {"local/grass", "mods/grass", true}, &error));   // (the last wins)
    REQUIRE(CoopProfileMods::AskAtStart(p.profile, {"local/randomizer-x-open-1", "mods/randomizer-X-open-1", true}, &error));
    REQUIRE(CoopProfileMods::AskAtStart(p.profile, {"local/code", "mods/code", true}, &error));
    REQUIRE(CoopProfileMods::AskAtStart(p.profile, {"local/evil", "mods/../profile.json", true}, &error));
    REQUIRE(CoopProfileMods::AskAtStart(p.profile, {"local/coop-puppet", "mods/coop-puppet", true}, &error));   // (on)
    FakeIo confined_io;
    const std::vector<std::string> c = BootSwitches(p.profile, true, confined_io);
    CHECK(confined_io.locks == 0);
    CHECK(Has(c, "left to Squadala's window"));
    CHECK_FALSE(p.On("local/grass"));
    FakeIo io;
    const std::vector<std::string> log = BootSwitches(p.profile, false, io);
    CHECK(io.locks == 1);
    CHECK(io.releases == 1);
    CHECK(io.writes == 1);
    CHECK(p.On("local/grass"));
    CHECK(p.On("local/randomizer-x-open-1"));
    CHECK_FALSE(p.On("local/code"));   // (code: the builder's stamp, Longshot's to switch)
    CHECK(Has(log, "switched as this game asked last run"));
    CHECK(Has(log, "local/code on"));
    const std::vector<CoopProfileMods::Switch> left = CoopProfileMods::ReadSwitches(p.profile);
    REQUIRE(left.size() == 2);
    CHECK(left[0].id == "local/code");
    CHECK(left[1].id == "local/evil");
    bool evil = false;
    for (const auto& e : p.Read().entries) evil = evil || e.id == "local/evil";
    CHECK_FALSE(evil);
    // a busy lock writes nothing and keeps the file
    FakeIo busy;
    busy.lock = Lock::kBusy;
    CHECK(Has(BootSwitches(p.profile, false, busy), "the next start tries again"));
    CHECK(busy.writes == 0);
    CHECK(CoopProfileMods::ReadSwitches(p.profile).size() == 2);
    // all made: the file is removed
    Put(CoopProfileMods::SwitchFile(p.profile), CoopProfileMods::SwitchesText({{"local/grass", "mods/grass", true}}));
    FakeIo io2;
    CHECK(BootSwitches(p.profile, false, io2).empty());
    CHECK(io2.writes == 0);
    CHECK_FALSE(fs::exists(CoopProfileMods::SwitchFile(p.profile)));
}
