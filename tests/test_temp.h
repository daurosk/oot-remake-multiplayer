// SPDX-License-Identifier: GPL-3.0-or-later
// A temp folder of its own for each test (ctest -j runs the test cases as processes at the same time).
#pragma once

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <string>
#include <system_error>
#include <vector>

#ifdef _WIN32
#include <process.h>
#define COOP_TEST_PID _getpid()
#else
#include <unistd.h>
#define COOP_TEST_PID getpid()
#endif

namespace coop_test_temp {
// The folders this process was given: removed when it ends (COOP_TEST_KEEP_TEMP=1 keeps them to look at).
struct Made {
    std::mutex mutex;
    std::vector<std::filesystem::path> paths;
    ~Made() {
        const char* keep = std::getenv("COOP_TEST_KEEP_TEMP");
        if (keep != nullptr && *keep != '\0' && *keep != '0') return;
        std::error_code ec;
        for (const auto& p : paths) std::filesystem::remove_all(p, ec);
    }
};
inline Made& MadeList() {
    static Made made;
    return made;
}
}  // namespace coop_test_temp

// rando-test-flake (rando_test.cpp:2620 'its looks are left out ... (row 274)' failing now and then): the name was
// <name>-<pid>-<call number> and nothing was ever removed (1374 coop-* folders in %TEMP%, 51 of that test's). Windows
// gives a dead process's pid to a new one and a test's call number is the same every run, so a run could get an old
// run's folder with its files still in it (there: h/CS/characters.json, so the 'not known yet: a plain mod' step saw
// Character Select already). Now: this run's start time in the name too, anything at the path removed first (never
// an old run's files), and every folder removed when the process ends.
inline std::filesystem::path ModTestDir(const std::string& name) {
    static std::atomic<int> next{0};
    static const auto run = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path path =
        std::filesystem::temp_directory_path() /
        (name + "-" + std::to_string(COOP_TEST_PID) + "-" + std::to_string(run) + "-" + std::to_string(next++));
    std::error_code ec;
    std::filesystem::remove_all(path, ec);
    auto& made = coop_test_temp::MadeList();
    std::lock_guard lock(made.mutex);
    made.paths.push_back(path);
    return path;
}
