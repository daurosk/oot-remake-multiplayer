#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "coop/host/flag_census.hpp"
#include "coop/host/flag_watcher.hpp"

// The flag census (reports/design-flag-census-0142.md, phase 1): writes of keys on no list, counted and logged only.
using namespace coop::host;

namespace {

GameFlagWrite boolean(std::uint32_t hash, std::uint32_t value = 1) {
  return GameFlagWrite{GameFlagType::boolean, hash, value};
}

}  // namespace

TEST_CASE("flag census: a key a list has is not counted") {
  FlagCensus c;
  c.note(boolean(0x1000), true, false, "Field");
  CHECK(c.keys() == 0);
  CHECK(c.writes() == 0);
  CHECK_FALSE(c.take_line().has_value());
  CHECK_FALSE(c.end_line().has_value());
}

TEST_CASE("flag census: a key on no list is one key however often it is written, and told once") {
  FlagCensus c;
  c.note(boolean(0x2000, 1), false, false, "Field");
  c.note(boolean(0x2000, 0), false, false, "Market");
  CHECK(c.keys() == 1);
  CHECK(c.writes() == 2);
  REQUIRE(c.find(FlagKey(0x2000u, 0)) != nullptr);
  CHECK(c.find(FlagKey(0x2000u, 0))->writes == 2);
  CHECK(c.find(FlagKey(0x2000u, 0))->scene == "Field");  // the scene of the first write
  const auto line = c.take_line();
  REQUIRE(line.has_value());
  CHECK(line->find("2 writes of 1 flags on no list (Bool 1,") == 0);
  CHECK(line->find("new: 0x00002000 Bool 0 in Field)") != std::string::npos);
  CHECK_FALSE(c.take_line().has_value());  // nothing new: no line
  c.note(boolean(0x2000), false, false, "Field");
  CHECK_FALSE(c.take_line().has_value());
  const auto end = c.end_line();
  REQUIRE(end.has_value());
  CHECK(end->find("session end: 3 writes of 1 flags") == 0);
  CHECK(end->find("0x00002000 Bool 1 in Field x3") != std::string::npos);
}

TEST_CASE("flag census: writes in a load window are not counted") {
  FlagCensus c;
  for (std::uint32_t i = 0; i < 1000; ++i) c.note(boolean(0x3000 + i), false, true, "Field");
  CHECK(c.keys() == 0);
  CHECK(c.writes() == 0);
  CHECK(c.in_loads() == 1000);
  CHECK_FALSE(c.take_line().has_value());
}

TEST_CASE("flag census: the type of each write is kept and printed") {
  FlagCensus c;
  c.note(GameFlagWrite{GameFlagType::int32, 0x10, static_cast<std::uint32_t>(-3)}, false, false, "A");
  c.note(GameFlagWrite{GameFlagType::enum32, 0x11, 0xabcdef01u}, false, false, "A");
  c.note(GameFlagWrite{GameFlagType::key64, 0x1122334455667788ull, 1}, false, false, "A");
  CHECK(c.find(FlagKey::key64_flag(0x1122334455667788ull)) != nullptr);
  const auto line = c.take_line();
  REQUIRE(line.has_value());
  CHECK(line->find("Int 1, Float 0, Enum 1, String64 0, UInt 0, key64 1") != std::string::npos);
  CHECK(line->find("0x00000010 Int -3 in A") != std::string::npos);
  CHECK(line->find("0x00000011 Enum 0xabcdef01 in A") != std::string::npos);
  CHECK(line->find("0x1122334455667788 key64 1 in A") != std::string::npos);
}

TEST_CASE("flag census: a full table keeps the most written") {
  FlagCensus c;
  const std::uint32_t hot = 0x5000;
  for (int i = 0; i < 5; ++i) c.note(boolean(hot), false, false, "Field");
  for (std::uint32_t i = 1; i < FlagCensus::kKeys; ++i) c.note(boolean(0x5000 + i), false, false, "Field");
  CHECK(c.keys() == FlagCensus::kKeys);
  for (std::uint32_t i = 0; i < 40; ++i) c.note(boolean(0x9000 + i), false, false, "Field");
  CHECK(c.keys() == FlagCensus::kKeys);
  CHECK(c.evicted() == 40);
  REQUIRE(c.find(FlagKey(hot, 0)) != nullptr);
  CHECK(c.find(FlagKey(hot, 0))->writes == 5);
  CHECK(c.find(FlagKey(0x5001u, 0)) == nullptr);  // the oldest written-once went first
  // Every line names at most kNewPerLine new keys; the rest come in the next lines.
  std::size_t lines = 0;
  while (const auto line = c.take_line()) {
    ++lines;
    CHECK(line->find("table full: 40 least written dropped") != std::string::npos);
  }
  CHECK(lines == (FlagCensus::kKeys + FlagCensus::kNewPerLine - 1) / FlagCensus::kNewPerLine);
}

TEST_CASE("flag census: the watcher's lists are what listed() answers") {
  const FlagKey shared_key(0x100u, 0), own(0x200u, 0), none(0x300u, 0);
  const FlagKey pickup = FlagKey::key64_flag(0xabcull);
  FlagWatcher w(SharedFlags(std::vector<FlagKey>{shared_key, own}), FlagRole::player);
  CHECK(w.listed(shared_key));
  CHECK_FALSE(w.listed(none));
  CHECK_FALSE(w.listed(pickup));
  w.share_pickup(pickup);
  CHECK(w.listed(pickup));
  const std::vector<FlagKey> mine{own};
  w.keep_local(mine);  // one player's own on purpose: known, not counted
  CHECK(w.listed(own));
  CHECK_FALSE(w.in_load_window());
}
