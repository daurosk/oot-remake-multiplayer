// SPDX-License-Identifier: GPL-3.0-or-later
// coop_host_sym.h (design-longshot4-p4 R1, patch-v4 0022): the module finds the host's functions through
// HosCoopApi.host_sym first and the exe only after, so one module works on Longshot v4 (no exe exports) and v3.
#include <doctest/doctest.h>
#include "coop_test_paths.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include "coop_host_sym.h"

namespace {
int g_host_root_calls = 0;
int HostRoot(char*, size_t) { return ++g_host_root_calls; }
int ExeRoot(char*, size_t) { return -1; }
int ExeRemount(const char*) { return 7; }

std::string g_host_asked, g_exe_asked;
void* FakeHostSym(const char* name) {
    g_host_asked = name;
    if (std::strcmp(name, "hos_coop_fs_save_root") == 0) return reinterpret_cast<void*>(&HostRoot);
    return nullptr;
}
void* FakeExe(const char* name) {
    g_exe_asked = name;
    if (std::strcmp(name, "hos_coop_fs_save_root") == 0) return reinterpret_cast<void*>(&ExeRoot);
    if (std::strcmp(name, "hos_coop_fs_save_remount") == 0) return reinterpret_cast<void*>(&ExeRemount);
    return nullptr;
}
void* NoHostSym(const char*) { return nullptr; }
std::string ReadSource(const char* name) {
    std::ifstream in(std::filesystem::path(COOP_TEST_SOURCE_DIR) / ".." / "hookshot" / "src" / name, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}
}  // namespace

TEST_CASE("hookshot: host_sym is asked before the exe (design-longshot4-p4 R1)") {
    g_host_asked.clear(), g_exe_asked.clear();
    // Both have it: host_sym's wins and the exe is never asked.
    CHECK(CoopHostSym::FindWith(&FakeHostSym, &FakeExe, "hos_coop_fs_save_root") == reinterpret_cast<void*>(&HostRoot));
    CHECK(g_host_asked == "hos_coop_fs_save_root");
    CHECK(g_exe_asked.empty());
    // host_sym has no such row: the exe's (a v3 game's export, or a host_sym that has not got that group's row yet).
    CHECK(CoopHostSym::FindWith(&FakeHostSym, &FakeExe, "hos_coop_fs_save_remount") ==
          reinterpret_cast<void*>(&ExeRemount));
    CHECK(g_exe_asked == "hos_coop_fs_save_remount");
    // No host_sym (an older table): the exe alone.
    CHECK(CoopHostSym::FindWith(nullptr, &FakeExe, "hos_coop_fs_save_root") == reinterpret_cast<void*>(&ExeRoot));
    // Neither: nullptr, and the module goes without (as on a game without the patch).
    CHECK(CoopHostSym::FindWith(&FakeHostSym, &FakeExe, "hos_coop_pad_info") == nullptr);
    CHECK(CoopHostSym::FindWith(nullptr, nullptr, "hos_coop_fs_save_root") == nullptr);
    CHECK(CoopHostSym::FindWith(&FakeHostSym, &FakeExe, nullptr) == nullptr);
}

TEST_CASE("hookshot: host_sym is read only from a table whose size covers it") {
    HosCoopApi api{};
    api.version = HOS_COOP_API_VERSION;
    api.size = sizeof api;
    CHECK(CoopHostSym::FromApi(&api) == nullptr);   // set to nothing
    api.host_sym = &FakeHostSym;
    CHECK(CoopHostSym::FromApi(&api) == &FakeHostSym);
    api.size = static_cast<std::uint32_t>(offsetof(HosCoopApi, host_sym));   // a v3 bridge's table (up to frame_cap)
    CHECK(CoopHostSym::FromApi(&api) == nullptr);
    CHECK(CoopHostSym::FromApi(nullptr) == nullptr);
}

TEST_CASE("hookshot: Find uses the bound table's host_sym, then the exe") {
    HosCoopApi api{};
    api.version = HOS_COOP_API_VERSION;
    api.size = sizeof api;
    api.host_sym = &FakeHostSym;
    CoopHostSym::Bind(&api);
    CHECK(CoopHostSym::Find("hos_coop_fs_save_root") == reinterpret_cast<void*>(&HostRoot));
    // Not in host_sym and not exported by the test program: nothing.
    CHECK(CoopHostSym::Find("hos_coop_no_such_function_0022") == nullptr);
    api.host_sym = &NoHostSym;
    CoopHostSym::Bind(&api);
    CHECK(CoopHostSym::Find("hos_coop_fs_save_root") == nullptr);
    CoopHostSym::Bind(nullptr);   // (forgets it: the other tests' Find goes to the exe alone)
    CHECK(CoopHostSym::Find("hos_coop_fs_save_root") == nullptr);
}

TEST_CASE("hookshot: every module finder of a host function goes through CoopHostSym") {
    // No direct GetProcAddress-on-the-exe / dlsym(RTLD_DEFAULT) left for hos_coop_* names in the module (a v4 game
    // exports none: such a finder would find nothing there).
    for (const char* file : {"coop_hookshot.cpp", "coop_map_page.cpp", "coop_look_live.cpp"}) {
        const std::string src = ReadSource(file);
        REQUIRE_FALSE(src.empty());
        CHECK_MESSAGE(src.find("RTLD_DEFAULT") == std::string::npos, file);
        CHECK_MESSAGE(src.find("GetProcAddress(exe") == std::string::npos, file);
        CHECK_MESSAGE(src.find("GetProcAddress(GetModuleHandleW(nullptr)") == std::string::npos, file);
    }
}
