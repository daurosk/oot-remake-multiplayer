#include <doctest/doctest.h>
#include <enet/enet.h>

#include "coop/version.hpp"
#include "test_temp.h"
#include <algorithm>
#include <fstream>

TEST_CASE("the pinned ENet version is linked") {
  CHECK(coop::enet_linked_version() == ENET_VERSION_CREATE(1, 3, 18));
}

TEST_CASE("ENet starts and stops") {
  CHECK(coop::enet_starts());
}

// rando-test-flake: a test's temp folder never holds an old run's files (a reused pid, the same call number) and goes
// when the process ends.
TEST_CASE("test temp folders: each call its own, empty, named for this run") {
  namespace fs = std::filesystem;
  const fs::path a = ModTestDir("coop-temp-check");
  const fs::path b = ModTestDir("coop-temp-check");
  CHECK(a != b);
  CHECK_FALSE(fs::exists(a));
  fs::create_directories(a);
  std::ofstream(a / "left.txt") << "x";
  CHECK(fs::exists(a / "left.txt"));
  CHECK_FALSE(fs::exists(b));
  // pid, this run's start, call number: two runs with the same pid differ by the run part.
  const std::string name = a.filename().string();
  CHECK(name.rfind("coop-temp-check-" + std::to_string(COOP_TEST_PID) + "-", 0) == 0);
  CHECK(std::count(name.begin(), name.end(), '-') == 5);  // coop-temp-check-<pid>-<run>-<n>
}
