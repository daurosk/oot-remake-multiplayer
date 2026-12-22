// SPDX-License-Identifier: GPL-3.0-or-later
// The Insert menu's Restart through the kit's start file (hookshot/src/hos_coop_restart.h, v3 patch 0072, rows 472 + 473,
// reports/design-restart-472.md phase 1): which restart a game makes, the block the kit's start file is given, and, on
// Longshot 4, the module's own restart (coop_ui_restart_os.cpp) with the host's clean close (patches-v4 0018).
#include <doctest/doctest.h>
#include "coop_test_paths.hpp"

#include <cwchar>
#include <filesystem>
#include <map>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "coop_start_env.h"
#include "hos_coop_restart.h"

namespace {

const std::filesystem::path kRepo = std::filesystem::path(COOP_TEST_SOURCE_DIR) / "..";

std::string ReadText(const std::filesystem::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    std::string out;   // without carriage returns
    for (const char c : s.str()) {
        if (c != '\r') out += c;
    }
    return out;
}

// No Longshot 4 patch carries a host copy of `header`: on v4 the header is the module's alone.
bool NoPatchCopies(const std::string& header) {
    bool none = true;
    for (const auto& entry : std::filesystem::directory_iterator(kRepo / "hookshot" / "patches-v4")) {
        if (entry.path().extension() != ".patch") continue;
        if (ReadText(entry.path()).find("+++ b/host/" + header + "\n") != std::string::npos) {
            INFO(entry.path().filename().string());
            none = false;
        }
    }
    return none;
}

// v3 0072's relaunch_kit (host/hos_relaunch.c), moved into the module on Longshot 4.
std::string ModuleRestart() { return ReadText(kRepo / "hookshot" / "src" / "coop_ui_restart_os.cpp"); }

// A Windows environment block from its strings, and back.
std::vector<wchar_t> Block(const std::vector<std::wstring>& vars) {
    std::vector<wchar_t> b;
    for (const auto& v : vars) {
        b.insert(b.end(), v.begin(), v.end());
        b.push_back(0);
    }
    b.push_back(0);
    return b;
}
std::vector<std::wstring> Vars(const wchar_t* block) {
    std::vector<std::wstring> v;
    for (const wchar_t* e = block; *e; e += std::wcslen(e) + 1) v.emplace_back(e);
    return v;
}
std::vector<std::wstring> RestartBlock(const std::vector<std::wstring>& vars, unsigned long pid) {
    const auto in = Block(vars);
    wchar_t* out = hos_coop_restart_env_block(in.data(), pid);
    REQUIRE(out != nullptr);
    auto v = Vars(out);
    free(out);
    return v;
}

constexpr int kWin = 1, kLinux = 0;

}  // namespace

TEST_CASE("kit restart: a kit game on Windows goes through Start Squadala.bat") {
    CHECK(hos_coop_restart_how("1", "C:\\Squadala", nullptr, nullptr, 1, kWin) == HOS_COOP_RESTART_KIT_SPAWN);
    // (the loop variable is Linux's: it changes nothing on Windows)
    CHECK(hos_coop_restart_how("1", "C:\\Squadala", nullptr, "1", 1, kWin) == HOS_COOP_RESTART_KIT_SPAWN);
}

TEST_CASE("kit restart: every other Windows game keeps Hookshot's own restart") {
    CHECK(hos_coop_restart_how(nullptr, "C:\\Squadala", nullptr, nullptr, 1, kWin) == HOS_COOP_RESTART_DIRECT);  // by hand
    CHECK(hos_coop_restart_how("0", "C:\\Squadala", nullptr, nullptr, 1, kWin) == HOS_COOP_RESTART_DIRECT);
    CHECK(hos_coop_restart_how("", "C:\\Squadala", nullptr, nullptr, 1, kWin) == HOS_COOP_RESTART_DIRECT);
    CHECK(hos_coop_restart_how("1", nullptr, nullptr, nullptr, 1, kWin) == HOS_COOP_RESTART_DIRECT);  // no kit named
    CHECK(hos_coop_restart_how("1", "", nullptr, nullptr, 1, kWin) == HOS_COOP_RESTART_DIRECT);
    CHECK(hos_coop_restart_how("1", "C:\\Squadala", nullptr, nullptr, 0, kWin) == HOS_COOP_RESTART_DIRECT);  // .bat gone
    // (local co-op on one PC: the session's launcher placed each game)
    CHECK(hos_coop_restart_how("1", "C:\\Squadala", "50999:pw", nullptr, 1, kWin) == HOS_COOP_RESTART_DIRECT);
    CHECK(hos_coop_restart_how("1", "C:\\Squadala", "", nullptr, 1, kWin) == HOS_COOP_RESTART_KIT_SPAWN);
}

TEST_CASE("kit restart: on Linux only start.sh's loop makes the exit code") {
    CHECK(hos_coop_restart_how("1", "/home/p/Squadala", nullptr, "1", 1, kLinux) == HOS_COOP_RESTART_KIT_EXIT);
    CHECK(hos_coop_restart_how("1", "/home/p/Squadala", nullptr, nullptr, 1, kLinux) == HOS_COOP_RESTART_DIRECT);
    CHECK(hos_coop_restart_how("1", "/home/p/Squadala", nullptr, "0", 1, kLinux) == HOS_COOP_RESTART_DIRECT);
    CHECK(hos_coop_restart_how("1", "/home/p/Squadala", nullptr, "1", 0, kLinux) == HOS_COOP_RESTART_DIRECT);
    CHECK(hos_coop_restart_how(nullptr, "/home/p/Squadala", nullptr, "1", 1, kLinux) == HOS_COOP_RESTART_DIRECT);
    CHECK(hos_coop_restart_how("1", "/home/p/Squadala", "50999:pw", "1", 1, kLinux) == HOS_COOP_RESTART_DIRECT);
    CHECK(HOS_COOP_RESTART_EXIT_CODE == 75);   // (start.sh's test of the code: linux-longshot/scripts/start.sh)
}

TEST_CASE("kit restart: the start file's block has the old game's id and no Hookshot restart marks") {
    const auto v = RestartBlock({L"=C:=C:\\Squadala", L"ALLUSERSPROFILE=C:\\ProgramData", L"HOS_RESTART_OF=111",
                                 L"OOT_COOP_KIT=C:\\Squadala", L"OOT_COOP_KIT_START=1", L"OOT_COOP_RESTART=1",
                                 L"Path=C:\\Windows"},
                                4242);
    CHECK(v == std::vector<std::wstring>{L"=C:=C:\\Squadala", L"ALLUSERSPROFILE=C:\\ProgramData",
                                         L"OOT_COOP_KIT=C:\\Squadala", L"OOT_COOP_KIT_START=1",
                                         L"OOT_COOP_RESTART_OF=4242", L"Path=C:\\Windows"});
}

TEST_CASE("kit restart: an old OOT_COOP_RESTART_OF is replaced, in any case, and the id goes in at the end too") {
    CHECK(RestartBlock({L"A=1", L"oot_coop_restart_of=7", L"Z=2"}, 99) ==
          std::vector<std::wstring>{L"A=1", L"OOT_COOP_RESTART_OF=99", L"Z=2"});
    CHECK(RestartBlock({L"A=1", L"hos_restart_of=3"}, 0) == std::vector<std::wstring>{L"A=1", L"OOT_COOP_RESTART_OF=0"});
    CHECK(RestartBlock({}, 4294967295UL) == std::vector<std::wstring>{L"OOT_COOP_RESTART_OF=4294967295"});
    // (names that only start like the dropped ones stay)
    CHECK(RestartBlock({L"HOS_RESTART_OFF=1", L"OOT_COOP_RESTART_LOOP=1"}, 5) ==
          std::vector<std::wstring>{L"HOS_RESTART_OFF=1", L"OOT_COOP_RESTART_LOOP=1", L"OOT_COOP_RESTART_OF=5"});
}

TEST_CASE("kit restart: hos_coop_restart.h is the module's own on Longshot 4, its restart uses the rule and the block") {
    // (v3 0072 carried a host copy; on v4 the module restarts itself, so one file: no patch copy to drift)
    CHECK(NoPatchCopies("hos_coop_restart.h"));
    const std::string m = ModuleRestart();
    CHECK(m.find("#include \"hos_coop_restart.h\"") != std::string::npos);
    CHECK(m.find("hos_coop_restart_env_block(from, static_cast<unsigned long>(GetCurrentProcessId()))") != std::string::npos);
    CHECK(m.find("return hos_coop_restart_how(std::getenv(HOS_COOP_RESTART_KIT_START_ENV),") != std::string::npos);
}

TEST_CASE("kit restart: the module asks the kit first and closes with the code it set (patches-v4 0018's hos_quit)") {
    // The host hands its clean close with an exit code (hos_close.c hos_quit) to the module's optional export.
    const std::string p = ReadText(kRepo / "hookshot" / "patches-v4" / "0018-coop-v4-view.patch");
    CHECK(p.find("+        const set_quit_fn set_quit = (set_quit_fn)coop_sym(coop_module, \"hos_coop_set_quit\");") !=
          std::string::npos);
    CHECK(p.find("+        if (set_quit) set_quit(hos_quit);") != std::string::npos);
    const std::string m = ModuleRestart();
    const auto spawn = m.find("if (!SpawnKit(log)) return false;");
    const auto closes = m.find("quit(0);", spawn);
    REQUIRE(spawn != std::string::npos);
    CHECK(closes != std::string::npos);   // (the kit's start file first, then the close)
    CHECK(m.find("quit(HOS_COOP_RESTART_EXIT_CODE);") != std::string::npos);
    // (no path in the command line: the kit's folder is the current directory)
    CHECK(m.find("L\"cmd.exe /d /s /c \\\"\\\"\" HOS_COOP_RESTART_START_FILE \"\\\"\\\"\"") != std::string::npos);
    // (every game the kit did not start: Longshot's own restart)
    CHECK(m.find("Longshot's own restart\");\n    return false;") != std::string::npos);
}

TEST_CASE("kit restart: the Mods tab's Reset game asks the Squadala window, then the module's restart (row 0072 on v4)") {
    // Longshot 4: the window asks once more, the yes restarts through the kit's start file (or Longshot's own).
    const std::string module = ReadText(kRepo / "hookshot" / "src" / "coop_hookshot.cpp");
    const auto ask = module.find("    menu.restart_ask = [] {\n        CoopUiIpc::RestartAsk ask;\n        ask.kit = CoopUiRestart::Kit();");
    const auto yes = module.find("            return CoopUiRestart::Restart([](const char* line) { LOG_INFO(Core, \"{}\", line); }) ? 1 : 0;");
    REQUIRE(ask != std::string::npos);
    REQUIRE(yes != std::string::npos);
    CHECK(ask < yes);
    // (the module's number is the patch's; the want comes from the row's own second press)
    CHECK(ReadText(kRepo / "hookshot" / "src" / "coop_pause.h").find("kWantRestart = -4;") != std::string::npos);
    CHECK(ReadText(kRepo / "hookshot" / "src" / "coop_mods_tab_module.cpp").find("OnReset([] { CoopPause::WantRestart(); })") !=
          std::string::npos);
    // (a new want is a new patch's line, not a change of patch 0012's file: the module's copy has none)
    CHECK(ReadText(kRepo / "hookshot" / "src" / "hos_coop_menu.h").find("WANT_RESTART") == std::string::npos);
}

TEST_CASE("kit restart: the switches this game set itself are left out, so the new game reads coop-options.ini") {
    std::map<std::string, std::string> env{{"LICHII_COOP_COLOR", "red"}, {"PATH", "p"}};
    const auto get = [&](const std::string& n) -> CoopStartEnv::Value {
        const auto it = env.find(n);
        return it == env.end() ? CoopStartEnv::Value{} : CoopStartEnv::Value{it->second};
    };
    const auto set = [&](const std::string& n, const CoopStartEnv::Value& v) {
        if (v) env[n] = *v; else env.erase(n);
    };
    CoopStartEnv::Own own;
    own.Note("LICHII_COOP_PAD", false), env["LICHII_COOP_PAD"] = "2";       // (from the file at the start)
    own.Note("LICHII_COOP_COLOR", true), env["LICHII_COOP_COLOR"] = "blue";   // (set before the game: not ours)
    own.Note("LICHII_COOP_PAD", true);                                        // (set again: ours still)
    own.Note("LICHII_COOP_MAP", false);                                       // (never set)
    const auto before = env;
    const auto handed = own.Without(get, set, [&] { return env; });
    CHECK(handed == std::map<std::string, std::string>{{"LICHII_COOP_COLOR", "blue"}, {"PATH", "p"}});
    CHECK(env == before);   // (the running game's own are as they were)
    CHECK(ModuleRestart().find("CoopStartEnv::TheOwn().Without(get, set, [] { return GetEnvironmentStringsW(); })") !=
          std::string::npos);
}
