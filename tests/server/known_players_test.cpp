// The players a host knows (server/known_players.hpp, design-perma-ban-0144 Phase 2): parse, write, count, forget.

#include <doctest/doctest.h>

#include <cstdio>
#include <string>

#include "ban_list.hpp"
#include "known_players.hpp"

using namespace coop::server;

namespace {

const std::int32_t kToday = *day_of("2026-12-17");
const std::string P1(32, 'a'), P2(32, 'b'), P3(32, 'c');

}  // namespace

TEST_CASE("known players: ten minutes make a player known, a kick or ban forgets them") {
  KnownPlayers k = KnownPlayers::fresh(kToday);
  CHECK(k.since() == kToday);
  CHECK_FALSE(k.known(P1));
  for (std::uint32_t i = 0; i + 1 < kKnownMinutes; ++i) k.add_minute(P1, "Riley", kToday);
  CHECK_FALSE(k.known(P1));
  const std::uint64_t v = k.version();
  k.add_minute(P1, "Riley", kToday);
  CHECK(k.known(P1));
  CHECK(k.version() != v);
  CHECK_FALSE(k.known(""));
  CHECK(k.forget(P1));
  CHECK_FALSE(k.known(P1));
  CHECK_FALSE(k.forget(P1));
}

TEST_CASE("known players: let in always is known at once, the file reads back as written, odd lines kept") {
  KnownPlayers k = KnownPlayers::fresh(kToday);
  k.allow(P2, "Sa|ria", kToday);   // (a bar in a name never splits the line)
  k.add_minute(P1, "Riley", kToday);
  const std::string text = k.text();
  CHECK(text.find("# since 2026-12-17") != std::string::npos);
  CHECK(text.find("known | 2026-12-17 | 2026-12-17 | 0 | 0 | Sa ria | p:" + P2 + " allowed") != std::string::npos);
  CHECK(text.find("known | 2026-12-17 | 2026-12-17 | 1 | 1 | Riley | p:" + P1) != std::string::npos);
  KnownPlayers back = KnownPlayers::parse(text + "something else\nknown | bad | line\n");
  CHECK(back.known(P2));
  CHECK_FALSE(back.known(P1));
  CHECK(back.since() == kToday);
  CHECK(back.size() == 2);
  CHECK(back.text() == text + "something else\nknown | bad | line\n");
}

TEST_CASE("known players: regulars have 60 minutes on an earlier day (the official game's newcomers door)") {
  KnownPlayers k = KnownPlayers::parse("");
  CHECK_FALSE(k.since());
  for (std::uint32_t i = 0; i < kRegularMinutes; ++i) k.add_minute(P1, "Old", kToday - 1);
  for (std::uint32_t i = 0; i < kRegularMinutes; ++i) k.add_minute(P2, "New", kToday);
  CHECK(k.regular(P1, kToday));
  CHECK_FALSE(k.regular(P2, kToday));   // (all of them today: not yet)
  CHECK(k.regular(P2, kToday + 1));     // (tomorrow they count)
  k.add_minute(P1, "Old", kToday);      // (a minute today keeps yesterday's)
  CHECK(k.regular(P1, kToday));
  CHECK_FALSE(k.regular(P3, kToday));
}

TEST_CASE("known players: a full list lets the player seen longest ago go, an allowed one last") {
  KnownPlayers k = KnownPlayers::parse("");
  k.allow(P3, "Kept", kToday - 100);
  k.add_minute(P1, "Oldest", kToday - 50);
  for (std::size_t i = 0; i + 2 < kMaxKnownLines; ++i) {
    char hex[40];
    std::snprintf(hex, sizeof hex, "%032zx", i + 1);
    k.add_minute(hex, "P", kToday);
  }
  REQUIRE(k.size() == kMaxKnownLines);
  k.add_minute(P2, "Newest", kToday);
  CHECK(k.size() == kMaxKnownLines);
  CHECK(k.known(P3));
  CHECK_FALSE(k.text().find("Oldest") != std::string::npos);
}
