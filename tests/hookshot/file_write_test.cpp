// SPDX-License-Identifier: GPL-3.0-or-later
// A settings file written whole (coop_file_write.h, fix-settings-write-fail-0143): the failure names the file, the step
// and the error; a move refused while another handle holds the file is tried again; a folder outside the PC's code page,
// a leftover .new and read-only files are no failure.
#include <doctest/doctest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <sstream>
#include <string>
#include <utility>

#include "coop_file_write.h"
#include "../test_temp.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace {

std::string Slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}

void Put(const fs::path& p, const std::string& text) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << text;
}

}  // namespace

TEST_CASE("file write: a new file, and one written over") {
    const fs::path dir = ModTestDir("coop-file-write-plain");
    const fs::path p = dir / "coop-options.ini";
    fs::create_directories(dir);
    CHECK(CoopFileWrite::WriteWhole(p, "a=1\n"));
    CHECK(Slurp(p) == "a=1\n");
    CHECK(CoopFileWrite::WriteWhole(p, "a=2\n"));
    CHECK(Slurp(p) == "a=2\n");
    CHECK_FALSE(fs::exists(dir / "coop-options.ini.new"));
}

TEST_CASE("file write: a folder outside the PC's code page") {
    const fs::path dir = ModTestDir("coop-file-write-wide") / fs::path(u8"Caf\u00e9-\u041f\u0440\u0438\u0432\u0435\u0442");
    fs::create_directories(dir);
    const fs::path p = dir / "coop.ini";
    CoopFileWrite::Failure why;
    CHECK_MESSAGE(CoopFileWrite::WriteWhole(p, "name=Goron-1\n", &why), why.Text());
    CHECK(Slurp(p) == "name=Goron-1\n");
    CHECK_FALSE(fs::exists(dir / "coop.ini.new"));
}

TEST_CASE("file write: a leftover read-only .new and a read-only file are replaced") {
    const fs::path dir = ModTestDir("coop-file-write-leftover");
    const fs::path p = dir / "coop-player.ini";
    const fs::path tmp = dir / "coop-player.ini.new";
    Put(p, "old\n");
    Put(tmp, "half a write");
    fs::permissions(tmp, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove);
    fs::permissions(p, fs::perms::owner_write | fs::perms::group_write | fs::perms::others_write, fs::perm_options::remove);
    CoopFileWrite::Failure why;
    CHECK_MESSAGE(CoopFileWrite::WriteWhole(p, "new\n", &why), why.Text());
    CHECK(Slurp(p) == "new\n");
    CHECK_FALSE(fs::exists(tmp));
}

TEST_CASE("file write: a failure names the file and the step, never the folder") {
    const fs::path dir = ModTestDir("coop-file-write-nofolder");
    const fs::path p = dir / "missing-folder" / "coop.ini";   // (the folder is not there: the new file cannot be made)
    CoopFileWrite::Failure why;
    CHECK_FALSE(CoopFileWrite::WriteWhole(p, "x\n", &why));
    CHECK(why.file == "coop.ini");
    CHECK(why.step == "open");
    CHECK(why.code != 0);
    CHECK(why.Text().rfind("coop.ini (open: error ", 0) == 0);
    CHECK(why.Text().find(dir.filename().string()) == std::string::npos);
}

#ifdef _WIN32
// Another program's handle without delete sharing (a scanner, a synced folder, an editor): Windows refuses the move.
static HANDLE HoldOpen(const fs::path& p) {
    return CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
}

struct WaitHook {
    explicit WaitHook(std::function<void()> wait) { CoopFileWrite::SetWaitForTest(std::move(wait)); }
    ~WaitHook() { CoopFileWrite::SetWaitForTest({}); }
};

TEST_CASE("file write: a file held open the whole time: tried again, then a named failure") {
    const fs::path dir = ModTestDir("coop-file-write-held");
    const fs::path p = dir / "coop-options.ini";
    Put(p, "old\n");
    const HANDLE h = HoldOpen(p);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    CoopFileWrite::Failure why;
    const auto start = std::chrono::steady_clock::now();
    const bool ok = CoopFileWrite::WriteWhole(p, "new\n", &why);
    const auto took = std::chrono::steady_clock::now() - start;
    CloseHandle(h);
    CHECK_FALSE(ok);
    CHECK(why.file == "coop-options.ini");
    CHECK(why.step == "move");
    CHECK((why.code == 5 || why.code == 32 || why.code == 33));
    CHECK(took >= std::chrono::milliseconds((CoopFileWrite::kTries - 1) * CoopFileWrite::kWaitMs));
    // (how long it can hold its caller: by its tries, not by this PC's clock)
    int waits = 0;
    {
        const HANDLE again = HoldOpen(p);
        REQUIRE(again != INVALID_HANDLE_VALUE);
        const WaitHook hook([&waits] { ++waits; });
        CHECK_FALSE(CoopFileWrite::WriteWhole(p, "new\n"));
        CloseHandle(again);
    }
    CHECK(waits == CoopFileWrite::kTries);
    CHECK(waits * CoopFileWrite::kWaitMs < 2000);
    CHECK(Slurp(p) == "old\n");
    CHECK_FALSE(fs::exists(dir / "coop-options.ini.new"));
    // (the program closed: the next Save writes it)
    CHECK(CoopFileWrite::WriteWhole(p, "new\n"));
    CHECK(Slurp(p) == "new\n");
}

TEST_CASE("file write: a file held open for a moment: the retried move succeeds") {
    const fs::path dir = ModTestDir("coop-file-write-moment");
    const fs::path p = dir / "coop-options.ini";
    Put(p, "old\n");
    const HANDLE h = HoldOpen(p);
    REQUIRE(h != INVALID_HANDLE_VALUE);
    int waits = 0;
    const WaitHook hook([&waits, h] {   // (closed during the second wait)
        if (++waits == 2) CloseHandle(h);
    });
    CoopFileWrite::Failure why;
    const bool ok = CoopFileWrite::WriteWhole(p, "new\n", &why);
    CHECK(waits == 2);
    CHECK_MESSAGE(ok, why.Text());
    CHECK(Slurp(p) == "new\n");
}
#endif
