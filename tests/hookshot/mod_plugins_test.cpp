// SPDX-License-Identifier: GPL-3.0-or-later
// The code mods' host (hookshot/src/coop_mod_plugins.*, coop_mod_api.h) with
// fake libraries: load order, refusals, the table's calls, registration only
// at the start, keys taken, hooks, settings, crashes switched off, and API
// version 2's menu screens (choose, reload, hold only inside on_screen).
#include <doctest/doctest.h>
#include "coop_test_paths.hpp"

#include <cstddef>
#include <cstdint>
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <stdexcept>
#include <utility>
#include <string>
#include <vector>

#include "mod_temp.h"
#include "coop_mod_plugins.h"
#include "coop_mods.h"

namespace fs = std::filesystem;
using namespace CoopModPlugins;

namespace {

void Put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << text;
}

// What the fake mods saw and did.
struct Seen {
    std::vector<std::string> calls;
    const CoopModApi* api[4] = {};
    int take_key = 0;
    int skip_hook = 0;
    std::uint64_t memory[4] = {1, 2, 3, 4};
    std::string marker;  // coop-mods.starting as alpha's start saw it
    // (API v2) What bee's on_screen does, and what the game side was asked.
    int screen_do = 0;   // kChoose | kReload | kHoldOn | kHoldOff | kOther | kThrow | kHoldA
    std::uint64_t seen_buttons = 0;   // the last screen's buttons
    int choose_ok = 1;   // the fake game takes a choice
    int reload_ok = 1;   // the fake game takes a save list read (0: the title is not up)
    std::function<void()> on_choose;   // what the fake game's choice runs on its thread (a nested screen update)
    std::uint64_t now = 1000;
    std::vector<std::string> game_calls;
};
constexpr int kChoose = 1, kReload = 2, kHoldOn = 4, kHoldOff = 8, kOther = 16, kThrow = 32, kHoldA = 64, kSound = 128;
Seen g;

int StartA(const CoopModApi* api) {
    g.api[0] = api;
    g.calls.push_back(std::string("start a ") + api->mod_id);
    const auto marker = CoopMods::LoadStarting(fs::path(api->mod_folder).parent_path());
    g.marker = marker ? marker->name : "none";
    api->log(api, "hello");
    api->on_frame(api, [](void*) { g.calls.push_back("frame a"); }, nullptr);
    api->on_key(api, [](void*, std::uint32_t vk, int down, int) {
        g.calls.push_back("key a " + std::to_string(vk) + (down ? " down" : " up"));
        return g.take_key;
    }, nullptr);
    api->on_setting(api, [](void*, const char* k, const char* v) {
        g.calls.push_back(std::string("setting a ") + k + "=" + v);
    }, nullptr);
    if (api->version >= 4) {  // (API v4) the data channel: alpha hears the others' values of its own id
        api->on_data(api, [](void*, std::uint8_t player, const char* key, const void* value, std::size_t len) {
            g.calls.push_back("data a " + std::to_string(player) + " " + key + "=" +
                              std::string(static_cast<const char*>(value), len));
        }, nullptr);
    }
    api->hook(api, 3, [](void*, std::uint32_t, int phase, std::uint64_t* x) {
        g.calls.push_back("hook a " + std::to_string(phase) + " " + std::to_string(x[0]));
        x[0] += 1;
        return g.skip_hook;
    }, nullptr);
    return 1;
}
void StopA() { g.calls.push_back("stop a"); }

int StartB(const CoopModApi* api) {
    g.api[1] = api;
    g.calls.push_back("start b");
    api->on_frame(api, [](void*) { g.calls.push_back("frame b"); }, nullptr);
    api->on_key(api, [](void*, std::uint32_t, int, int) {
        g.calls.push_back("key b");
        return 0;
    }, nullptr);
    api->on_overlay(api, [](void*, const CoopModDraw* d) {
        d->text(d->user, 1, 2, 16, 0xffffffffu, "b");
    }, nullptr);
    CHECK(api->hook(api, 9, [](void*, std::uint32_t, int, std::uint64_t*) { return 0; }, nullptr) == 0);  // not built in
    CHECK(api->on_screen(api, [](void*, const CoopModScreen* sc) {
        std::string line = "screen b " + std::to_string(sc->kind) + " '" + sc->focused + "' " +
                           std::to_string(sc->save_list_ready) + (sc->focused_ready ? " ready" : "");
        const CoopModApi* self = g.api[1];
        if (g.screen_do & kChoose) line += " choose " + std::to_string(self->choose_focused(self));
        if (g.screen_do & kReload) line += " reload " + std::to_string(self->reload_save_list(self));
        g.seen_buttons = sc->buttons;
        if (g.screen_do & kHoldOn) line += " hold " + std::to_string(self->hold_input(self, COOP_MOD_HOLD_ALL));
        if (g.screen_do & kHoldA) line += " hold A " + std::to_string(self->hold_input(self, 1));
        if (g.screen_do & kSound) {
            line += " sound " + std::to_string(self->play_sound(self, "button_decide"));
            line += " bad " + std::to_string(self->play_sound(self, "button decide!"));
            line += " none " + std::to_string(self->play_sound(self, nullptr));
        }
        if (g.screen_do & kHoldOff) line += " release " + std::to_string(self->hold_input(self, 0));
        if (g.screen_do & kOther) line += " alpha's " + std::to_string(g.api[0]->choose_focused(g.api[0]));
        g.calls.push_back(line);
        if (g.screen_do & kThrow) throw std::runtime_error("boom");
    }, nullptr) == 1);
    return 1;
}
void StopB() { g.calls.push_back("stop b"); }

int StartNo(const CoopModApi* api) {
    g.api[2] = api;
    api->on_frame(api, [](void*) { g.calls.push_back("frame no"); }, nullptr);
    api->log(api, "no sound card");
    return 0;
}

int StartCrash(const CoopModApi* api) {
    g.api[3] = api;
    api->on_frame(api, [](void*) {
        g.calls.push_back("frame crash");
        throw std::runtime_error("boom");
    }, nullptr);
    return 1;
}

// The fake libraries: a file's stem names the exports it has.
struct Fake {
    std::map<std::string, void*> exports;
};
std::map<std::string, Fake>& Fakes() {
    static std::map<std::string, Fake> f{
        {"a", {{{COOP_MOD_START_EXPORT, reinterpret_cast<void*>(&StartA)}, {COOP_MOD_STOP_EXPORT, reinterpret_cast<void*>(&StopA)}}}},
        {"b", {{{COOP_MOD_START_EXPORT, reinterpret_cast<void*>(&StartB)}, {COOP_MOD_STOP_EXPORT, reinterpret_cast<void*>(&StopB)}}}},
        {"no", {{{COOP_MOD_START_EXPORT, reinterpret_cast<void*>(&StartNo)}}}},
        {"crash", {{{COOP_MOD_START_EXPORT, reinterpret_cast<void*>(&StartCrash)}}}},
        {"empty", {}},
    };
    return f;
}
Library FakeLibrary() {
    Library lib;
    lib.open = [](const fs::path& file, std::string* problem) -> void* {
        if (file.stem() == "boom") {
            throw std::runtime_error("its DllMain crashed");
        }
        auto it = Fakes().find(file.stem().string());
        if (it == Fakes().end()) {
            *problem = "not a library";
            return nullptr;
        }
        return &it->second;
    };
    lib.symbol = [](void* handle, const char* name) -> void* {
        auto& e = static_cast<Fake*>(handle)->exports;
        auto it = e.find(name);
        return it == e.end() ? nullptr : it->second;
    };
    return lib;
}

struct Folder {
    fs::path root = ModTestDir("coop-mod-plugins-test");
    Folder() {
        std::error_code ec;
        fs::remove_all(root, ec);
        // The tab lists a new mod as Hookshot ranks it: the name that sorts last first (it wins a file). mod.json ids are
        // what the mods see.
        Code("9-a", "alpha", "a.dll", R"(, "settings": [{"key": "speed", "type": "number", "min": 1, "max": 9, "default": 2}])");
        Code("8-no", "nope", "no.dll");
        Code("7-b", "bee", "b.dll");
        Code("6-empty", "empty", "empty.dll");
        Code("5-junk", "junk", "junk.dll");
        Code("4-crash", "crash", "crash.dll");
    }
    ~Folder() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    void Code(const std::string& folder, const std::string& id, const std::string& file, const std::string& more = "") {
        Put(root / folder / "mod.json", R"({"id": ")" + id + R"(", "code": ")" + file + "\"" + more + "}");
        Put(root / folder / file, "MZ");
    }
};

struct Run {
    Folder folder;
    std::vector<std::string> log;
    std::function<bool(unsigned long)> running;  // which other games run (the loader asks about a leftover marker)
    CoopMods::Loader loader{folder.root,
                            {[this](const std::string& l) { log.push_back("mods: " + l); }, 1,
                             [this](unsigned long pid) { return running && running(pid); }, nullptr}};
    Game game;
    std::unique_ptr<Host> host;
    explicit Run(const std::function<void(Run&)>& before = {}) {
        g = Seen{};
        if (before) {
            before(*this);
        }
        game.log = [this](const std::string& l) { log.push_back(l); };
        game.main_base = [] { return std::uint64_t{0x1000}; };
        game.read = [](std::uint64_t a, void* out, std::size_t n) {
            if (a + n > sizeof g.memory) return false;
            std::memcpy(out, reinterpret_cast<char*>(g.memory) + a, n);
            return true;
        };
        game.write = [](std::uint64_t a, const void* in, std::size_t n) {
            if (a + n > sizeof g.memory) return false;
            std::memcpy(reinterpret_cast<char*>(g.memory) + a, in, n);
            return true;
        };
        game.has_hook = [](std::uint32_t id) { return id == 3; };
        game.choose_focused = [](void* ctx, std::uint64_t screen) {
            g.game_calls.push_back("choose " + std::to_string(reinterpret_cast<std::uintptr_t>(ctx)) + " " +
                                   std::to_string(screen));
            if (g.on_choose) {
                g.on_choose();
            }
            return g.choose_ok != 0;
        };
        game.reload_save_list = [] {
            g.game_calls.push_back("reload");
            return g.reload_ok != 0;
        };
        game.play_sound = [](void* ctx, std::uint64_t screen, const std::string& name) {
            g.game_calls.push_back("sound " + std::to_string(reinterpret_cast<std::uintptr_t>(ctx)) + " " +
                                   std::to_string(screen) + " " + name);
            return true;
        };
        game.now_ms = [] { return g.now; };
        loader.Start();
        host = std::make_unique<Host>(loader, FakeLibrary(), game);
        host->Start();
    }
    // One menu screen's update as the runtime hands it over.
    void Screen(std::uint32_t kind, const std::string& focused, bool ready = true, std::uint64_t buttons = 0,
                std::uint64_t screen = 0x5000, bool focused_ready = false) {
        ScreenUpdate u;
        u.ctx = reinterpret_cast<void*>(std::uintptr_t{7});
        u.screen = screen;
        u.kind = kind;
        u.focused = focused;
        u.save_list_ready = ready;
        u.buttons = buttons;
        u.focused_ready = focused_ready;
        host->Screen(u);
    }
    int Count(const std::string& part) const {
        int n = 0;
        for (const auto& l : log) {
            n += l.find(part) != std::string::npos ? 1 : 0;
        }
        return n;
    }
    bool Logged(const std::string& part) const {
        for (const auto& l : log) {
            if (l.find(part) != std::string::npos) return true;
        }
        return false;
    }
    std::string Note(const std::string& name) const {
        for (const auto& r : loader.Rows()) {
            if (r.name == name) return r.note;
        }
        return "?";
    }
};

}  // namespace

TEST_CASE("mod plugins: loaded in the tab's order, and a mod that cannot start is skipped with a line") {
    Run r;
    CHECK(r.host->Running() == std::vector<std::string>{"alpha", "bee", "crash"});
    CHECK(g.calls[0] == "start a alpha");
    CHECK(g.calls[1] == "start b");
    CHECK(r.Logged("mod alpha: hello"));
    CHECK(r.Logged("mod nope: no sound card"));
    CHECK(r.Logged("mod nope: its coop_mod_start said no"));
    CHECK(r.Logged("mod empty: its code has no coop_mod_start"));
    CHECK(r.Logged("mod junk: not a library"));
    CHECK(r.Logged("mod bee: asked for hook 9, which this game build does not have"));
    CHECK(std::string(g.api[0]->runtime) == "hookshot");
    CHECK(g.api[0]->version == COOP_MOD_API_VERSION);
    CHECK(g.api[0]->size == sizeof(CoopModApi));
    CHECK(fs::path(g.api[1]->mod_folder).filename() == "7-b");

    g.calls.clear();
    r.host->Frame();  // the refused mod's frame callback was dropped
    CHECK(g.calls == std::vector<std::string>{"frame a", "frame b", "frame crash"});
}

TEST_CASE("mod plugins: the table reads and writes memory, reads settings and hears changes") {
    Run r;
    const CoopModApi* a = g.api[0];
    CHECK(a->main_base() == 0x1000);
    std::uint64_t v = 0;
    CHECK(a->read(8, &v, 8) == 1);
    CHECK(v == 2);
    v = 42;
    CHECK(a->write(16, &v, 8) == 1);
    CHECK(g.memory[2] == 42);
    CHECK(a->read(30, &v, 8) == 0);

    char out[8];
    CHECK(a->setting(a, "speed", out, sizeof out) == 1);
    CHECK(std::string(out) == "2");
    CHECK(a->setting(a, "nothing", out, sizeof out) == -1);
    CHECK(a->setting(a, "speed", nullptr, 0) == 1);

    g.calls.clear();
    CHECK(r.loader.Set("9-a", "speed", "5"));
    CHECK(g.calls == std::vector<std::string>{"setting a speed=5"});
    CHECK(a->setting(a, "speed", out, sizeof out) == 1);
    CHECK(std::string(out) == "5");
}

TEST_CASE("mod plugins: callbacks only inside coop_mod_start") {
    Run r;
    const CoopModApi* a = g.api[0];
    CHECK(a->on_frame(a, [](void*) {}, nullptr) == 0);
    CHECK(r.Logged("mod alpha: asked for a frame callback outside coop_mod_start: refused"));
}

TEST_CASE("mod plugins: a key a mod takes goes no further, and hooks change registers and can skip the function") {
    Run r;
    g.calls.clear();
    CHECK_FALSE(r.host->Key(65, true, false));
    CHECK(g.calls == std::vector<std::string>{"key a 65 down", "key b"});
    g.take_key = 1;
    g.calls.clear();
    CHECK(r.host->Key(66, false, false));
    CHECK(g.calls == std::vector<std::string>{"key a 66 up"});

    CHECK(r.host->Hooks(3));
    CHECK_FALSE(r.host->Hooks(9));
    std::uint64_t x[32] = {7};
    g.calls.clear();
    CHECK(r.host->Hook(3, 0, x) == 0);
    CHECK(x[0] == 8);
    g.skip_hook = 1;
    CHECK(r.host->Hook(3, 0, x) == 1);
    CHECK(r.host->Hook(3, 1, x) == 0);  // phase 1 never skips
    CHECK(r.host->Hook(4, 0, x) == 0);
    CHECK(g.calls == std::vector<std::string>{"hook a 0 7", "hook a 0 8", "hook a 1 9"});
}

TEST_CASE("mod plugins: the overlay draws through the table it is given") {
    Run r;
    CHECK(r.host->WantsOverlay());
    std::vector<std::string> drawn;
    CoopModDraw d{};
    d.width = 1280;
    d.height = 720;
    d.user = &drawn;
    d.text = [](void* user, float, float, float, std::uint32_t, const char* t) {
        static_cast<std::vector<std::string>*>(user)->push_back(t);
    };
    r.host->Overlay(d);
    CHECK(drawn == std::vector<std::string>{"b"});
}

TEST_CASE("mod plugins: a mod that crashes is switched off for this run and the tab says so") {
    Run r;
    g.calls.clear();
    r.host->Frame();
    r.host->Frame();
    CHECK(g.calls == std::vector<std::string>{"frame a", "frame b", "frame crash", "frame a", "frame b"});
    CHECK(r.host->Running() == std::vector<std::string>{"alpha", "bee"});
    CHECK(r.Logged("mod crash: crashed in its frame callback: switched off until the next start"));
    CHECK(r.Note("4-crash").find("crashed in its frame callback") != std::string::npos);
}

TEST_CASE("mod plugins: stop runs last loaded first, and nothing is called after it") {
    Run r;
    g.calls.clear();
    r.host->Stop();
    CHECK(g.calls == std::vector<std::string>{"stop b", "stop a"});
    g.calls.clear();
    r.host->Frame();
    CHECK_FALSE(r.host->Key(65, true, false));
    CHECK(g.calls.empty());
    CHECK(r.host->Running().empty());
}

TEST_CASE("mod plugins: a mod can say a restart is needed") {
    Run r;
    g.api[1]->restart_needed(g.api[1], "a new seed");
    const auto restart = r.loader.RestartNeeded();
    CHECK(restart.needed);
    bool found = false;
    for (const auto& w : restart.why) found = found || w.find("a new seed") != std::string::npos;
    CHECK(found);
}

TEST_CASE("mod plugins: coop-mods.starting names the mod while it starts and is gone after") {
    Run r;
    CHECK(g.marker == "9-a");
    CHECK_FALSE(fs::exists(r.folder.root / CoopMods::kStartingFile));
}

TEST_CASE("mod plugins: a mod that crashed or hung the last start is skipped and switched off") {
    Run r([](Run& run) {
        CoopMods::WriteStarting(run.folder.root, {7, "9-a"});  // a game (id 7) that died while alpha started
    });
    CHECK(r.host->Running() == std::vector<std::string>{"bee", "crash"});
    CHECK(r.Logged("9-a: Its code crashed or hung the game at the last start"));
    CHECK(r.Logged("HOS_COOP_MODS_CODE=0"));
    CHECK(r.Note("9-a").find("switched off: switch it on to try again") != std::string::npos);
    CHECK_FALSE(fs::exists(r.folder.root / CoopMods::kStartingFile));
    bool on = true;
    for (const auto& row : r.loader.Rows()) {
        if (row.name == "9-a") on = row.on;
    }
    CHECK_FALSE(on);
    // Switched on again in the tab: its code loads at the next start.
    CHECK(r.loader.SetOn("9-a", true));
    bool said = false;
    for (const auto& w : r.loader.RestartNeeded().why) said = said || w.find("code is loaded at the next start") != std::string::npos;
    CHECK(said);
}

TEST_CASE("mod plugins: the marker of a game that still runs is not a crash") {
    Run r([](Run& run) {
        CoopMods::WriteStarting(run.folder.root, {7, "9-a"});
        run.running = [](unsigned long pid) { return pid == 7; };
    });
    CHECK(r.host->Running() == std::vector<std::string>{"alpha", "bee", "crash"});
    CHECK_FALSE(r.Logged("crashed or hung"));
}

TEST_CASE("mod plugins: a library that crashes while it is loaded is skipped, the others go on") {
    Run r([](Run& run) { run.folder.Code("3-boom", "boom", "boom.dll"); });
    CHECK(r.host->Running() == std::vector<std::string>{"alpha", "bee", "crash"});
    CHECK(r.Logged("mod boom: crashed while its code was loaded"));
    CHECK(r.Note("3-boom").find("crashed while its code was loaded") == 0);
}

TEST_CASE("mod plugins: after a crash inside a library's load no other library is opened, and it is off next start") {
    Run r([](Run& run) { run.folder.Code("z-boom", "boom", "boom.dll"); });  // sorts last: the first row
    CHECK(r.host->Running().empty());
    CHECK(r.Logged("mod alpha: not loaded: another mod crashed while its code was loaded"));
    const auto marker = CoopMods::LoadStarting(r.folder.root);
    REQUIRE(marker);
    CHECK(marker->name == "z-boom");
    std::vector<std::string> log;
    CoopMods::Loader next(r.folder.root, {[&](const std::string& l) { log.push_back(l); }, 2, nullptr, nullptr});
    next.Start();
    bool off = false;
    for (const auto& row : next.Rows()) {
        if (row.name == "z-boom") off = !row.on;
    }
    CHECK(off);
}

TEST_CASE("mod plugins: coop-mods.starting text") {
    CHECK(CoopMods::StartingText({12, "my mod"}) == "coop-mods-starting 1 12\nmy mod\n");
    const auto s = CoopMods::ParseStarting("coop-mods-starting 1 12\r\nmy mod\r\n");
    REQUIRE(s);
    CHECK(s->pid == 12);
    CHECK(s->name == "my mod");
    CHECK_FALSE(CoopMods::ParseStarting("coop-mods-starting 2 12\nx\n"));
    CHECK_FALSE(CoopMods::ParseStarting("coop-mods-starting 1 \nx\n"));
    CHECK_FALSE(CoopMods::ParseStarting("coop-mods-starting 1 12\n\n"));
    CHECK_FALSE(CoopMods::ParseStarting("coop-mods-starting 1 12\na\nb\n"));
}

TEST_CASE("mod plugins: the sample mod (hookshot/samples/hello-mod) through the system's loader") {
    const fs::path root = ModTestDir("coop-mod-plugins-sample");
    std::error_code ec;
    fs::remove_all(root, ec);
    fs::create_directories(root / "hello-mod");
    fs::copy_file(COOP_SAMPLE_MOD, root / "hello-mod" / "hello_mod.dll");
    fs::copy_file(COOP_SAMPLE_MOD_JSON, root / "hello-mod" / "mod.json");
    std::vector<std::string> log;
    {
        CoopMods::Loader loader(root, {[&](const std::string& l) { log.push_back("mods: " + l); }, 1, nullptr, nullptr});
        loader.Start();
        Game game;
        game.log = [&](const std::string& l) { log.push_back(l); };
        Host host(loader, SystemLibrary(), game);
        host.Start();
        REQUIRE(host.Running() == std::vector<std::string>{"hello-mod"});
        host.Frame();
        host.Frame();
        CHECK(host.WantsOverlay());
        CHECK(host.Key(0x76, true, false));  // F7: taken
        CHECK_FALSE(host.Key(0x41, true, false));
        CHECK(loader.Set("hello-mod", "message", "hi there"));
        host.Stop();
        const auto has = [&](const std::string& part) {
            for (const auto& l : log) {
                if (l.find(part) != std::string::npos) return true;
            }
            return false;
        };
        CHECK(has("mod hello-mod: hello from hookshot"));
        CHECK(has("mod hello-mod: shown"));
        CHECK(has("mod hello-mod: message changed"));
        CHECK(has("mod hello-mod: goodbye"));
        CHECK_FALSE(fs::exists(root / CoopMods::kStartingFile));
    }
    // The library stays loaded until the process ends (a mod's thread may still run), so the folder is left behind.
}

// ---- API version 2: the menu screens ----

TEST_CASE("mod plugins v2: each menu screen reaches the mods that asked, with its kind, focus and save list") {
    Run r;
    CHECK(g.api[1]->version == COOP_MOD_API_VERSION);
    CHECK(g.api[1]->size >= offsetof(CoopModApi, hold_input) + sizeof(void*));
    CHECK(r.host->WantsScreens());
    g.calls.clear();
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00");
    r.Screen(COOP_MOD_SCREEN_LOAD_LIST, "", false);
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00", true, 0, 0x5000, true);   // (the title's menu takes input now)
    CHECK(g.calls == std::vector<std::string>{"screen b 1 'Pa_Button_00' 1", "screen b 2 '' 0",
                                              "screen b 1 'Pa_Button_00' 1 ready"});
    CHECK(g.game_calls.empty());   // (nothing asked: nothing done)
}

TEST_CASE("mod plugins v2: choose, reload and hold work inside the mod's own on_screen call") {
    Run r;
    g.calls.clear();
    g.screen_do = kChoose | kReload | kHoldOn;
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00");
    CHECK(g.calls == std::vector<std::string>{"screen b 1 'Pa_Button_00' 1 choose 1 reload 1 hold 1"});
    CHECK(g.game_calls == std::vector<std::string>{"choose 7 20480", "reload"});   // (the update's own ctx and screen)
    CHECK(r.Logged("mod bee: chose Pa_Button_00 on the title"));
    CHECK(r.Logged("mod bee: asked the game to read its save list again"));
    CHECK(r.Logged("mod bee: holds all of the game's input"));
    CHECK(r.host->HeldButtons() == COOP_MOD_HOLD_ALL);

    g.calls.clear();
    g.screen_do = kHoldOff;
    r.Screen(COOP_MOD_SCREEN_TITLE, "");
    CHECK(g.calls == std::vector<std::string>{"screen b 1 '' 1 release 1"});
    CHECK(r.host->HeldButtons() == 0);
    CHECK(r.Logged("mod bee: gave the game's input back"));
}

TEST_CASE("mod plugins v2: nothing is chosen with no focused button or when the game says not now") {
    Run r;
    g.screen_do = kChoose;
    g.calls.clear();
    r.Screen(COOP_MOD_SCREEN_LOAD_LIST, "");
    g.choose_ok = 0;
    r.Screen(COOP_MOD_SCREEN_LOAD_LIST, "Pa_Save_00");
    CHECK(g.calls == std::vector<std::string>{"screen b 2 '' 1 choose 0", "screen b 2 'Pa_Save_00' 1 choose 0"});
    CHECK(g.game_calls == std::vector<std::string>{"choose 7 20480"});   // (no focus: the game is not asked)
    CHECK_FALSE(r.Logged("mod bee: chose"));
}

TEST_CASE("mod plugins v2: play_sound starts a named sound on the screen being updated, plain names only") {
    Run r;
    CHECK(g.api[1]->size >= offsetof(CoopModApi, play_sound) + sizeof(void*));
    g.calls.clear();
    g.screen_do = kSound;
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00");
    CHECK(g.calls == std::vector<std::string>{"screen b 1 'Pa_Button_00' 1 sound 1 bad 0 none 0"});
    CHECK(g.game_calls == std::vector<std::string>{"sound 7 20480 button_decide"});   // (the update's own ctx, screen)
    CHECK(r.Count("mod bee: play_sound takes a sound's name") == 1);   // (said once)
    g.screen_do = 0;
}

TEST_CASE("mod plugins v2: outside the mod's own on_screen call the v2 calls do nothing") {
    Run r;
    const CoopModApi* b = g.api[1];
    CHECK(b->choose_focused(b) == 0);   // (from the test's thread, no screen update)
    CHECK(b->reload_save_list(b) == 0);
    CHECK(b->hold_input(b, 1) == 0);
    CHECK(b->play_sound(b, "button_decide") == 0);
    CHECK(g.game_calls.empty());
    CHECK(r.host->HeldButtons() == 0);
    CHECK(r.Count("mod bee: called choose_focused outside its on_screen call: nothing done (said once)") == 1);
    CHECK(r.Count("outside its on_screen call") == 1);   // (said once per mod)

    // Inside bee's call, alpha's table is not inside alpha's own call.
    g.calls.clear();
    g.screen_do = kOther;
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00");
    CHECK(g.calls == std::vector<std::string>{"screen b 1 'Pa_Button_00' 1 alpha's 0"});
    CHECK(g.game_calls.empty());
    CHECK(r.Logged("mod alpha: called choose_focused outside its on_screen call"));

    // Registration stays inside coop_mod_start.
    CHECK(b->on_screen(b, [](void*, const CoopModScreen*) {}, nullptr) == 0);
}

TEST_CASE("mod plugins v2: a hold ends when its screen has not updated for half a second, and with the mod") {
    Run r;
    g.screen_do = kHoldOn;
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00");
    g.now += kHoldLapseMs - 1;
    CHECK(r.host->HeldButtons() == COOP_MOD_HOLD_ALL);
    g.now += 1;
    CHECK(r.host->HeldButtons() == 0);
    CHECK(r.Logged("mod bee: its hold on the game's input ended (the screen it was set on is gone)"));

    g.screen_do = kHoldOn | kThrow;
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00");
    CHECK(r.host->HeldButtons() == 0);   // (switched off by its crash)
    CHECK(r.Logged("mod bee: crashed in its screen callback"));
    CHECK(r.Logged("mod bee: its hold on the game's input ended (the mod is off)"));
    CHECK_FALSE(r.host->WantsScreens());   // (no mod left that asked: the runtime reads no screen)
    g.calls.clear();
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00");
    CHECK(g.calls.empty());
}

TEST_CASE("mod plugins v2: only a mod whose mod.json says file_select counts as a save screen's file select") {
    // (CoopTitleMenu::MenuFor's one Start row: another menu-screen mod must not hide the title's New Game)
    {
        Run r;   // bee asks for the menu screens and says nothing of a file select
        CHECK(r.host->WantsScreens());
        CHECK_FALSE(r.host->FileSelectRuns());
    }
    {
        Run r([](Run& run) { run.folder.Code("7-b", "bee", "b.dll", R"(, "file_select": true)"); });
        CHECK(r.host->WantsScreens());
        CHECK(r.host->FileSelectRuns());
        r.host->Stop();
        CHECK_FALSE(r.host->FileSelectRuns());   // (stopped: none runs)
    }
    {
        // (a mod that says file_select but asks for no screens is not one: nothing of it reaches the title)
        Run r([](Run& run) { run.folder.Code("9-a", "alpha", "a.dll", R"(, "file_select": true)"); });
        CHECK(r.host->WantsScreens());       // (bee)
        CHECK_FALSE(r.host->FileSelectRuns());
    }
}

TEST_CASE("mod plugins v2: after stop no screen reaches a mod and nothing is held") {
    Run r;
    g.screen_do = kHoldOn;
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00");
    r.host->Stop();
    g.calls.clear();
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00");
    CHECK(g.calls.empty());
    CHECK_FALSE(r.host->WantsScreens());
    CHECK(r.host->HeldButtons() == 0);
}

TEST_CASE("mod plugins v2: a mod sees the player's buttons and may hold only some of them") {
    Run r;
    g.screen_do = kHoldA;
    g.calls.clear();
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00", true, 0x401);   // (A and + held by the player)
    CHECK(g.seen_buttons == 0x401);
    CHECK(g.calls == std::vector<std::string>{"screen b 1 'Pa_Button_00' 1 hold A 1"});
    CHECK(r.host->HeldButtons() == 1);   // (A only: the game still gets the d-pad, B, +)
    CHECK(r.Logged("mod bee: holds the game's buttons 0x1"));
    g.screen_do = kHoldOff;
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_01");
    CHECK(r.host->HeldButtons() == 0);
}

TEST_CASE("mod plugins v2: a screen update nested inside a mod's own call on its thread is skipped for the mods") {
    Run r;
    g.screen_do = kChoose;
    g.calls.clear();
    int nested = 0;
    g.on_choose = [&] {
        // (the game's Button::Decide ran another screen's update on this thread: no second on_screen, no lock taken
        // again by its owner)
        ++nested;
        r.Screen(COOP_MOD_SCREEN_LOAD_LIST, "Pa_Save_00");
    };
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00");
    g.on_choose = nullptr;
    CHECK(nested == 1);
    CHECK(g.calls == std::vector<std::string>{"screen b 1 'Pa_Button_00' 1 choose 1"});
    g.calls.clear();
    r.Screen(COOP_MOD_SCREEN_LOAD_LIST, "Pa_Save_00");   // (the next update reaches the mod again)
    CHECK(g.calls == std::vector<std::string>{"screen b 2 'Pa_Save_00' 1 choose 1"});
}

TEST_CASE("mod plugins v2: a save list read the game refuses (off the title) answers 0 and says nothing done") {
    Run r;
    g.screen_do = kReload;
    g.reload_ok = 0;
    g.calls.clear();
    r.Screen(COOP_MOD_SCREEN_LOAD_LIST, "Pa_Save_00", true);
    g.reload_ok = 1;
    CHECK(g.calls == std::vector<std::string>{"screen b 2 'Pa_Save_00' 1 reload 0"});
    CHECK_FALSE(r.Logged("asked the game to read its save list again"));
}

TEST_CASE("mod plugins v2: the HUD's updates do not keep a hold made on the title (the mod missed its screen change)") {
    Run r;
    g.screen_do = kHoldOn;
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00");
    CHECK(r.host->HeldButtons() == COOP_MOD_HOLD_ALL);
    g.screen_do = 0;   // (the mod's bug: it never gives the input back)
    for (int i = 0; i < 40; ++i) {   // (gameplay: only the HUD, another object, updates every frame)
        g.now += 16;
        r.Screen(COOP_MOD_SCREEN_OTHER, "", true, 0, 0x6000);
    }
    CHECK(r.host->HeldButtons() == 0);   // (40 * 16 ms > half a second: the player moves again)
    CHECK(r.Logged("mod bee: its hold on the game's input ended (the screen it was set on is gone)"));
}

TEST_CASE("mod plugins v2: its own screen's updates keep a hold, other screens' alongside do not end it") {
    Run r;
    g.screen_do = kHoldOn;
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00");
    g.screen_do = 0;
    for (int i = 0; i < 100; ++i) {
        g.now += 16;
        r.Screen(COOP_MOD_SCREEN_OTHER, "", true, 0, 0x6000);   // (the HUD)
        r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00");        // (the title, still up)
    }
    CHECK(r.host->HeldButtons() == COOP_MOD_HOLD_ALL);
    CHECK_FALSE(r.Logged("its hold on the game's input ended"));
}

TEST_CASE("mod plugins v2: a hold ends at once when its screen object updates as another kind") {
    Run r;
    g.screen_do = kHoldA;
    r.Screen(COOP_MOD_SCREEN_LOAD_LIST, "Pa_Save_00");
    CHECK(r.host->HeldButtons() == 1);
    g.screen_do = 0;
    r.Screen(COOP_MOD_SCREEN_LOAD_QUESTION, "Pa_Button_00");   // (the same object, now the question)
    CHECK(r.host->HeldButtons() == 0);
    CHECK(r.Logged("mod bee: its hold on the game's input ended (the screen it was set on changed)"));
}

TEST_CASE("mod plugins v2: a hold made again on the next screen moves with it") {
    Run r;
    g.screen_do = kHoldOn;
    r.Screen(COOP_MOD_SCREEN_TITLE, "Pa_Button_00");
    r.Screen(COOP_MOD_SCREEN_LOAD_LIST, "Pa_Save_00", true, 0, 0x7000);   // (the mod holds on the load list too)
    g.screen_do = 0;
    for (int i = 0; i < 40; ++i) {   // (the title is gone; the load list stays up)
        g.now += 16;
        r.Screen(COOP_MOD_SCREEN_LOAD_LIST, "Pa_Save_00", true, 0, 0x7000);
    }
    CHECK(r.host->HeldButtons() == COOP_MOD_HOLD_ALL);
}

// (API v4) The data channel (issue 250): a fake game side stands in for lichii/hook/coop_mod_data.
TEST_CASE("mod plugins v4: data_set and data_get go under the mod's own id, on_data hears only its own id") {
    std::map<std::string, std::string> kept;  // "player/mod/key" -> value
    std::vector<Game::DataChange> changes;
    Run r([&](Run& run) {
        run.game.data_set = [&](const std::string& id, const std::string& key, const std::vector<std::uint8_t>& v) {
            if (key == "bad.key") return std::string("not a key");
            kept["0/" + id + "/" + key] = std::string(v.begin(), v.end());
            return std::string();
        };
        run.game.data_get = [&](std::uint8_t player, const std::string& id, const std::string& key)
            -> std::optional<std::vector<std::uint8_t>> {
            const auto it = kept.find(std::to_string(player) + "/" + id + "/" + key);
            if (it == kept.end()) return std::nullopt;
            return std::vector<std::uint8_t>(it->second.begin(), it->second.end());
        };
        run.game.players = [] {
            return std::vector<Game::PlayerInfo>{{1, false, "Zelda"}, {2, true, std::string(80, 'L')}};
        };
        run.game.my_number = [] { return std::uint8_t{2}; };
        run.game.take_data = [&] { return std::exchange(changes, {}); };
    });
    const CoopModApi* a = g.api[0];
    const CoopModApi* b = g.api[1];
    REQUIRE(a->version >= 4);
    CHECK(a->data_set(a, "skin", "malon", 5) == 1);
    CHECK(kept["0/alpha/skin"] == "malon");
    CHECK(b->data_set_text(b, "skin", "ruto") == 1);  // bee's own, apart from alpha's
    CHECK(kept["0/bee/skin"] == "ruto");
    char buf[8] = {};
    CHECK(a->data_get(a, 0, "skin", buf, sizeof buf) == 5);
    CHECK(std::string(buf, 5) == "malon");
    CHECK(a->data_get(a, 0, "skin", nullptr, 0) == 5);   // the length only
    CHECK(a->data_get_text(a, 0, "skin", buf, 4) == 5);  // cut, with its 0
    CHECK(std::string(buf) == "mal");
    CHECK(a->data_get(a, 1, "skin", buf, sizeof buf) == -1);
    CHECK(a->data_get_text(a, 1, "skin", buf, sizeof buf) == -1);
    CHECK(buf[0] == 0);

    // Refusals answer 0 with one line each, said once.
    const std::string long_value(COOP_MOD_DATA_MAX_BYTES + 1, 'x');
    CHECK(a->data_set(a, "big", long_value.data(), long_value.size()) == 0);
    CHECK(a->data_set_text(a, "big", long_value.c_str()) == 0);
    CHECK(r.Count("mod alpha: data_set(\"big\") refused: longer than 64 bytes") == 1);
    CHECK(a->data_set(a, "bad.key", "1", 1) == 0);
    CHECK(r.Logged("refused: not a key"));
    CHECK(a->data_set(a, "skin", nullptr, 3) == 0);
    CHECK(a->data_set(a, "skin", nullptr, 0) == 1);  // a clear
    CHECK(kept["0/alpha/skin"].empty());

    CoopModPlayer players[1];
    CHECK(a->players(a, players, 1) == 2);  // two in the session, one asked for
    CHECK(players[0].number == 1);
    CHECK(players[0].self == 0);
    CHECK(std::string(players[0].name) == "Zelda");
    CoopModPlayer all[2];
    CHECK(a->players(a, all, 2) == 2);
    CHECK(all[1].self == 1);
    CHECK(std::string(all[1].name).size() == sizeof all[1].name - 1);  // cut to fit, with its 0
    CHECK(a->my_number(a) == 2);

    // The others' changes reach only the mod of their id, at the frame, before its frame callback.
    changes = {{1, "alpha", "skin", {'z', 'e'}}, {1, "nobody", "skin", {'q'}}, {3, "alpha", "wave", {}}};
    g.calls.clear();
    r.host->Frame();
    CHECK(g.calls == std::vector<std::string>{"data a 1 skin=ze", "data a 3 wave=", "frame a", "frame b", "frame crash"});
}

TEST_CASE("mod plugins v4: without the game's data channel the calls answer as alone") {
    Run r;
    const CoopModApi* a = g.api[0];
    CHECK(a->data_set(a, "skin", "x", 1) == 0);
    CHECK(r.Logged("refused: this runtime has no data channel"));
    CHECK(a->data_get(a, 0, "skin", nullptr, 0) == -1);
    CHECK(a->players(a, nullptr, 0) == 0);
    CHECK(a->my_number(a) == 0);
}

// ---- API v5: labels (design-mod-balloon-text-api phase 1) ----

TEST_CASE("mod plugins v5: version 5, the label calls appended after version 4's table, the loader's version the same") {
    Run r;
    const CoopModApi* a = g.api[0];
    CHECK(COOP_MOD_API_VERSION >= 5u);
    CHECK(a->version == COOP_MOD_API_VERSION);
    CHECK(CoopMods::kApiVersion == static_cast<int>(COOP_MOD_API_VERSION));
    // version 4's table ended with data_get_text: label_set starts where it ended, label_clear after it
    CHECK(offsetof(CoopModApi, label_set) == offsetof(CoopModApi, data_get_text) + sizeof(void*));
    CHECK(offsetof(CoopModApi, label_clear) == offsetof(CoopModApi, label_set) + sizeof(void*));
    CHECK(a->size == sizeof(CoopModApi));
    CHECK(a->label_set != nullptr);
    CHECK(a->label_clear != nullptr);
    CHECK(COOP_MOD_LABEL_SLOTS == 8u);
    CHECK(COOP_MOD_LABEL_MAX_BYTES == 48u);
}

TEST_CASE("mod plugins v6: a mod.json asking a newer api than this table is refused, 5 and 6 load") {
    Run r([](Run& run) {
        run.folder.Code("3-five", "five", "b.dll", R"(, "api": 5)");
        run.folder.Code("2-six", "six", "a.dll", R"(, "api": 6)");
        run.folder.Code("1-seven", "seven", "a.dll", R"(, "api": 7)");
    });
    const auto running = r.host->Running();
    CHECK(std::find(running.begin(), running.end(), "five") != running.end());
    CHECK(std::find(running.begin(), running.end(), "six") != running.end());
    CHECK(std::find(running.begin(), running.end(), "seven") == running.end());
}

// ---- API v6: a label over an actor (design-mod-balloon-text-api phase 2) ----

TEST_CASE("mod plugins v6: version 6, label_set_actor appended after label_clear, the loader's version the same") {
    Run r;
    const CoopModApi* a = g.api[0];
    CHECK(COOP_MOD_API_VERSION == 6u);
    CHECK(a->version == 6u);
    CHECK(CoopMods::kApiVersion == 6);
    // version 5's table ended with label_clear: label_set_actor starts where it ended
    CHECK(offsetof(CoopModApi, label_set_actor) == offsetof(CoopModApi, label_clear) + sizeof(void*));
    CHECK(sizeof(CoopModApi) == offsetof(CoopModApi, label_set_actor) + sizeof(void*));
    CHECK(a->size == sizeof(CoopModApi));
    CHECK(a->label_set_actor != nullptr);
}

TEST_CASE("mod plugins v6: label_set_actor keeps the actor and height, a new serial each set, bad calls answer 0") {
    Run r;
    const CoopModApi* a = g.api[0];
    CHECK(a->label_set_actor(a, 2, "deku", 0xFFFFC040u, 0x1234000ull, 1.5f) == 1);
    auto snap = r.host->Labels();
    REQUIRE(snap.labels.size() == 1);
    CHECK(snap.labels[0].slot == 2);
    CHECK(snap.labels[0].text == "deku");
    CHECK(snap.labels[0].rgb == 0xFFC040u);
    CHECK(snap.labels[0].actor == 0x1234000ull);
    CHECK(snap.labels[0].height == 1.5f);
    const std::uint64_t first = snap.labels[0].serial;
    CHECK(first != 0);
    // set again (same actor): a new label, a new serial; label_set on the slot makes it a fixed point again
    CHECK(a->label_set_actor(a, 2, "deku", 0xFFC040u, 0x1234000ull, 1.5f) == 1);
    snap = r.host->Labels();
    CHECK(snap.labels[0].serial != first);
    CHECK(a->label_set(a, 2, "here", 0, 1.0f, 2.0f, 3.0f) == 1);
    snap = r.host->Labels();
    CHECK(snap.labels[0].actor == 0);
    // refused: 0, one line per reason
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(a->label_set_actor(a, 8, "x", 0, 0x10ull, 1.0f) == 0);
    CHECK(a->label_set_actor(a, 1, nullptr, 0, 0x10ull, 1.0f) == 0);
    CHECK(a->label_set_actor(a, 1, "x", 0, 0, 1.0f) == 0);
    CHECK(a->label_set_actor(a, 1, "x", 0, 0, 1.0f) == 0);
    CHECK(a->label_set_actor(a, 1, "x", 0, 0x10ull, nan) == 0);
    CHECK(a->label_set_actor(a, 1, std::string(49, 'x').c_str(), 0, 0x10ull, 1.0f) == 0);
    CHECK(r.Count("mod alpha: label_set refused: no actor (said once)") == 1);
    CHECK(r.Count("mod alpha: label_set refused: the height is not finite") == 1);
    CHECK(r.host->Labels().labels.size() == 1);
}

TEST_CASE("mod plugins v6: DropLabel with a serial drops only that very label (not one the mod set again since)") {
    Run r;
    const CoopModApi* a = g.api[0];
    CHECK(a->label_set_actor(a, 0, "old", 0, 0x10ull, 1.0f) == 1);
    const std::uint64_t old = r.host->Labels().labels.at(0).serial;
    CHECK(a->label_set_actor(a, 0, "new", 0, 0x20ull, 1.0f) == 1);
    r.host->DropLabel(0, 0, "actor gone", old);
    auto snap = r.host->Labels();
    REQUIRE(snap.labels.size() == 1);
    CHECK(snap.labels[0].text == "new");
    CHECK(snap.gone.empty());
    r.host->DropLabel(0, 0, "actor gone", snap.labels[0].serial);
    snap = r.host->Labels();
    CHECK(snap.labels.empty());
    REQUIRE(snap.gone.size() == 1);
    CHECK(snap.gone[0].why == "actor gone");
}

TEST_CASE("mod plugins v5: label_set keeps a label per slot, replaced when set again, bad calls answer 0, said once") {
    Run r;
    const CoopModApi* a = g.api[0];
    const CoopModApi* b = g.api[1];
    CHECK(r.host->Labels().empty());
    CHECK(a->label_set(a, 0, "hi", 0xFF40C0FFu, 1.0f, 2.0f, 3.0f) == 1);
    CHECK(b->label_set(b, 7, "bee", 0x112233u, 4.0f, 5.0f, 6.0f) == 1);
    CHECK(a->label_set(a, 3, "three", 0x010203u, 0.0f, 0.0f, 0.0f) == 1);
    auto snap = r.host->Labels();
    REQUIRE(snap.labels.size() == 3);
    CHECK(snap.gone.empty());
    // load order, then slot
    CHECK(snap.labels[0].mod_id == "alpha");
    CHECK(snap.labels[0].slot == 0);
    CHECK(snap.labels[0].text == "hi");
    CHECK(snap.labels[0].rgb == 0x40C0FFu);
    CHECK(snap.labels[0].at == std::array<float, 3>{1.0f, 2.0f, 3.0f});
    CHECK(snap.labels[1].slot == 3);
    CHECK(snap.labels[2].mod_id == "bee");
    CHECK(snap.labels[2].slot == 7);
    CHECK(snap.labels[2].mod == 2);   // (nope is between them in the load order)
    // set again: replaced (text, colour, place)
    CHECK(a->label_set(a, 0, "moved", 0x0000FFu, 9.0f, 8.0f, 7.0f) == 1);
    snap = r.host->Labels();
    CHECK(snap.labels[0].text == "moved");
    CHECK(snap.labels[0].at == std::array<float, 3>{9.0f, 8.0f, 7.0f});
    // refused: 0, one line per reason
    const float nan = std::numeric_limits<float>::quiet_NaN();
    CHECK(a->label_set(a, 8, "x", 0, 0, 0, 0) == 0);
    CHECK(a->label_set(a, 8, "x", 0, 0, 0, 0) == 0);
    CHECK(a->label_set(a, 1, nullptr, 0, 0, 0, 0) == 0);
    CHECK(a->label_set(a, 1, "", 0, 0, 0, 0) == 0);
    CHECK(a->label_set(a, 1, "\x0E\x01", 0, 0, 0, 0) == 0);   // nothing left once cleaned
    CHECK(a->label_set(a, 1, std::string(49, 'x').c_str(), 0, 0, 0, 0) == 0);
    CHECK(a->label_set(a, 1, std::string(48, 'x').c_str(), 0, 0, 0, 0) == 1);
    CHECK(a->label_set(a, 2, "x", 0, nan, 0, 0) == 0);
    CHECK(a->label_set(a, 2, "x", 0, 0, 0, std::numeric_limits<float>::infinity()) == 0);
    CHECK(r.Count("mod alpha: label_set refused: a slot is 0 to 7 (said once)") == 1);
    CHECK(r.Count("mod alpha: label_set refused: no text") == 1);
    CHECK(r.Count("mod alpha: label_set refused: the text is empty") == 1);
    CHECK(r.Count("mod alpha: label_set refused: longer than 48 bytes") == 1);
    CHECK(r.Count("mod alpha: label_set refused: the point is not finite") == 1);
    CHECK(r.host->Labels().labels.size() == 4);
}

TEST_CASE("mod plugins v5: label_clear, a drop and a crash take labels away with why, Stop takes them all") {
    Run r;
    const CoopModApi* a = g.api[0];
    const CoopModApi* b = g.api[1];
    const CoopModApi* c = g.api[3];   // the mod that crashes in its frame callback
    CHECK(a->label_set(a, 0, "a0", 0, 0, 0, 0) == 1);
    CHECK(a->label_set(a, 1, "a1", 0, 0, 0, 0) == 1);
    CHECK(b->label_set(b, 0, "b0", 0, 0, 0, 0) == 1);
    CHECK(c->label_set(c, 0, "c0", 0, 0, 0, 0) == 1);
    CHECK(r.host->Labels().labels.size() == 4);
    CHECK(a->label_clear(a, 1) == 1);
    CHECK(a->label_clear(a, 1) == 0);
    CHECK(a->label_clear(a, 9) == 0);
    auto snap = r.host->Labels();
    CHECK(snap.labels.size() == 3);
    REQUIRE(snap.gone.size() == 1);
    CHECK(snap.gone[0].mod_id == "alpha");
    CHECK(snap.gone[0].slot == 1);
    CHECK(snap.gone[0].why == "cleared");
    CHECK(r.host->Labels().gone.empty());   // (said once)
    // the crash mod switched off: its label goes at the next snapshot, "mod off"; it cannot set one again
    r.host->Frame();
    snap = r.host->Labels();
    CHECK(snap.labels.size() == 2);
    REQUIRE(snap.gone.size() == 1);
    CHECK(snap.gone[0].mod_id == "crash");
    CHECK(snap.gone[0].why == "mod off");
    CHECK(c->label_set(c, 0, "c0", 0, 0, 0, 0) == 0);
    // one dropped (phase 2's actor gone), then all (a scene change)
    r.host->DropLabel(2, 0, "actor gone");
    snap = r.host->Labels();
    CHECK(snap.labels.size() == 1);
    REQUIRE(snap.gone.size() == 1);
    CHECK(snap.gone[0].why == "actor gone");
    CHECK(b->label_set(b, 0, "b0", 0, 0, 0, 0) == 1);
    r.host->DropLabels("scene change");
    snap = r.host->Labels();
    CHECK(snap.labels.empty());
    CHECK(snap.gone.size() == 2);
    // Stop: none left, none kept after
    CHECK(a->label_set(a, 0, "a0", 0, 0, 0, 0) == 1);
    r.host->Stop();
    CHECK(r.host->Labels().empty());
    CHECK(a->label_set(a, 0, "a0", 0, 0, 0, 0) == 0);
}
