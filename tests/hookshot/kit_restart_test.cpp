// SPDX-License-Identifier: GPL-3.0-or-later
// The Insert menu's Restart through the kit's start file (hookshot/src/hos_coop_restart.h, patch 0072, rows 472 + 473,
// reports/design-restart-472.md phase 1): which restart a game makes, the block the kit's start file is given, and that
// the header is the same file in the module and in the patch.
#include <doctest/doctest.h>
#include "coop_test_paths.hpp"

#include <cwchar>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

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

// The lines a patch adds to a new file, without their '+'.
std::string NewFile(const std::string& patch, const std::string& path) {
    const auto start = patch.find("+++ b/" + path + "\n");
    REQUIRE(start != std::string::npos);
    auto at = patch.find('\n', patch.find("@@", start)) + 1;
    std::string out;
    while (at < patch.size()) {
        const auto end = patch.find('\n', at);
        const std::string line = patch.substr(at, end - at);
        if (line.empty() || line[0] != '+') break;
        out += line.substr(1) + "\n";
        at = end + 1;
    }
    return out;
}

std::string PatchText() { return ReadText(kRepo / "hookshot" / "patches" / "0072-coop-kit-restart.patch"); }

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

TEST_CASE("kit restart: hos_coop_restart.h is the same file in the module and in patch 0072") {
    CHECK(NewFile(PatchText(), "host/hos_coop_restart.h") ==
          ReadText(kRepo / "hookshot" / "src" / "hos_coop_restart.h"));
}

TEST_CASE("kit restart: patch 0072 asks the kit first and exits with the code it set") {
    const std::string p = PatchText();
    CHECK(p.find("+    if (relaunch_kit()) return;") != std::string::npos);
    CHECK(p.find("+    ExitProcess((UINT)relaunch_exit_code);") != std::string::npos);
    CHECK(p.find("+            relaunch_exit_code = HOS_COOP_RESTART_EXIT_CODE;") != std::string::npos);
    // (no path in the command line: the kit's folder is the current directory)
    CHECK(p.find("L\"cmd.exe /d /s /c \\\"\\\"\" HOS_COOP_RESTART_START_FILE \"\\\"\\\"\"") != std::string::npos);
    // (patch 0011's own restart lines stay for every game the kit did not start)
    CHECK(ReadText(kRepo / "hookshot" / "patches" / "0011-coop-mods.patch").find("SetEnvironmentVariableW(L\"OOT_COOP_RESTART\"") !=
          std::string::npos);
}

TEST_CASE("kit restart: the Mods tab's Reset game asks Longshot's own Restart (patch 0072's menu want -4)") {
    const std::string p = PatchText();
    CHECK(p.find("+#define HOS_COOP_MENU_WANT_RESTART (-4)") != std::string::npos);
    const auto branch = p.find("+    } else if (coop_want == HOS_COOP_MENU_WANT_RESTART) {");
    REQUIRE(branch != std::string::npos);
    const auto restart = p.find("+        menu_restart_game();", branch);
    CHECK(restart != std::string::npos);
    CHECK(p.find("+        save();", branch) < restart);   // (saved first, as Longshot's Restart row)
    // (the module's number is the patch's; the want comes from the row's own second press)
    CHECK(ReadText(kRepo / "hookshot" / "src" / "coop_pause.h").find("kWantRestart = -4;") != std::string::npos);
    CHECK(ReadText(kRepo / "hookshot" / "src" / "coop_mods_tab_module.cpp").find("OnReset([] { CoopPause::WantRestart(); })") !=
          std::string::npos);
    // (a new want is a new patch's line, not a change of patch 0012's file: the module's copy has none)
    CHECK(ReadText(kRepo / "hookshot" / "src" / "hos_coop_menu.h").find("WANT_RESTART") == std::string::npos);
}
