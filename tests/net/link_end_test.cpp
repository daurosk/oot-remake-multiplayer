// fix-client-disconnect-why-0152: the "coop: link ended:" lines and the loop warning (coop/net/link_end.hpp).

#include <doctest/doctest.h>

#include <ostream>  // doctest prints string_view through it
#include <string>
#include <utility>

#include "coop/net/link_end.hpp"

using namespace coop::net;
namespace proto = coop::protocol;

namespace {
Event drop(DropReason reason, bool silent, std::uint32_t up_ms, std::uint32_t quiet_ms, std::string way) {
  Event e;
  e.kind = EventKind::disconnected;
  e.drop_reason = reason;
  e.silent = silent;
  e.up_ms = up_ms;
  e.link.quiet_ms = quiet_ms;
  e.way = std::move(way);
  return e;
}
}  // namespace

TEST_CASE("link end: a time-out says so, with the up time, the quiet and the way") {
  const Event e = drop(DropReason::connection_lost, true, 754'300, 30'012, "room");
  CHECK(link_end_line(e) ==
        "coop: link ended: timeout (nothing came from the host's server: its game closed or stood still, or the "
        "network dropped; up 754 s; last packet 30012 ms ago; path relay)");
  CHECK(link_end_cause(e) == "timeout");
}

TEST_CASE("link end: every drop reason has its own cause") {
  CHECK(link_end_cause(drop(DropReason::connection_lost, false, 1, 0, "")) == "closed by the host's server");
  CHECK(link_end_cause(drop(DropReason::backlog, false, 1, 0, "")) == "too slow");
  CHECK(link_end_cause(drop(DropReason::send_refused, false, 1, 0, "")) == "server could not send");
  CHECK(link_end_cause(drop(DropReason::small_path, false, 1, 0, "")) == "large packets lost");
  CHECK(link_end_line(drop(DropReason::backlog, false, 1000, 5, "Steam")).value_or("").ends_with("path steam)"));
  CHECK(link_end_line(drop(DropReason::backlog, false, 1000, 5, "LAN")).value_or("").ends_with("path direct (LAN))"));
}

TEST_CASE("link end: the host's close, a kick and a refusal on the way back in") {
  Event e;
  e.kind = EventKind::refused;
  e.refuse_reason = proto::RefuseReason::host_ended;
  e.up_ms = 61'000;
  e.way = "straight";
  CHECK(link_end_line(e).value_or("").starts_with(
      "coop: link ended: host closed their game (the host ended the session; up 61 s"));
  e.refuse_reason = proto::RefuseReason::kicked;
  e.text = "you were kicked by a vote";
  CHECK(link_end_line(e).value_or("").starts_with("coop: link ended: kicked (you were kicked by a vote; up 61 s"));
  e.refuse_reason = proto::RefuseReason::server_full;
  e.up_ms = 0;
  e.reconnecting = true;
  CHECK(link_end_line(e).value_or("").starts_with(
      "coop: link ended: turned away on the way back in (server full; up 0 s"));
}

TEST_CASE("link end: a refusal of a game that was in the session is not one on the way back in") {
  Event e;
  e.kind = EventKind::refused;
  e.refuse_reason = proto::RefuseReason::mods_differ;
  e.up_ms = 20'000;
  e.way = "room";
  CHECK(link_end_cause(e) == "taken out by the host's server");
  const std::string line = link_end_line(e).value_or("");
  CHECK(line.starts_with("coop: link ended: taken out by the host's server (your mods differ"));
  CHECK(line.ends_with("; up 20 s; last packet 0 ms ago; path relay)"));
}

TEST_CASE("link end: a refusal of the player's own first join ends no link (first joins and Solo: no line)") {
  Event e;
  e.kind = EventKind::refused;
  e.refuse_reason = proto::RefuseReason::server_full;
  CHECK_FALSE(link_end_line(e).has_value());
  CHECK(link_end_cause(e).empty());
  Event chat;
  chat.kind = EventKind::chat;
  CHECK_FALSE(link_end_line(chat).has_value());
  CHECK_FALSE(rejoin_try_line(chat).has_value());
}

TEST_CASE("link end: rejoin tries are counted, the first join's tries are not rejoin tries") {
  Event e = drop(DropReason::handshake_timeout, false, 0, 4'000, "server");
  e.kind = EventKind::connect_failed;
  e.tries = 2;
  CHECK_FALSE(rejoin_try_line(e).has_value());
  e.reconnecting = true;
  CHECK(rejoin_try_line(e) ==
        "coop: rejoin try 2 failed: no answer to the join (the host's server did not answer the "
        "join in time; last packet 4000 ms ago; path direct (server))");
  Event back;
  back.kind = EventKind::reconnected;
  back.tries = 3;
  CHECK(rejoin_try_line(back) == "coop: rejoin try 3 got back in");
}

TEST_CASE("link end: this game's own leave") {
  CHECK(link_left_line(90'500, "room") ==
        "coop: link ended: left (this game stopped co-op: Leave, another Host or Join, or its exit; up 90 s; path relay)");
}

TEST_CASE("link end: three ends of one cause in five minutes warn once") {
  LinkEndLoop loop;
  CHECK_FALSE(loop.note("timeout", 0).has_value());
  CHECK_FALSE(loop.note("kicked", 10'000).has_value());
  CHECK_FALSE(loop.note("timeout", 60'000).has_value());
  const auto warn = loop.note("timeout", 120'000);
  REQUIRE(warn.has_value());
  CHECK(*warn == "coop: link keeps ending: timeout, 3 times in 5 min (the lines 'coop: link ended:' above say more)");
  CHECK_FALSE(loop.note("timeout", 130'000).has_value());   // once
  CHECK_FALSE(loop.note("", 131'000).has_value());
  // Spread out: never three in a window.
  LinkEndLoop slow;
  for (std::uint64_t i = 0; i < 6; ++i) CHECK_FALSE(slow.note("timeout", i * 200'000).has_value());
  // A later loop warns again once the old warning's window passed (120 000 + 300 000).
  CHECK_FALSE(loop.note("timeout", 500'000).has_value());
  CHECK_FALSE(loop.note("timeout", 510'000).has_value());
  CHECK(loop.note("timeout", 520'000).has_value());
}

TEST_CASE("link loop: four short links in a row within five minutes, a steady one starts over, the count clears") {
  LinkLoopRule rule;
  for (const std::uint64_t at : {0u, 20'000u, 40'000u}) CHECK_FALSE(rule.note(15'000, at).has_value());
  const auto loop = rule.note(15'000, 62'000);
  REQUIRE(loop.has_value());
  CHECK(loop->drops == 4);
  CHECK(loop->span_ms == 62'000);
  CHECK_FALSE(rule.note(100, 63'000).has_value());   // (the player's next join: the full tries again)

  LinkLoopRule steady;
  for (int i = 0; i < 3; ++i) CHECK_FALSE(steady.note(100, 1'000).has_value());
  CHECK_FALSE(steady.note(LinkLoopRule::kSteadyMs, 70'000).has_value());
  for (int i = 0; i < 3; ++i) CHECK_FALSE(steady.note(100, 71'000).has_value());
  steady.reset();   // (the player's own Join)
  CHECK_FALSE(steady.note(100, 72'000).has_value());

  LinkLoopRule slow;
  for (std::uint64_t i = 0; i < 10; ++i) CHECK_FALSE(slow.note(100, i * 110'000).has_value());
}

TEST_CASE("link loop: its line and its words") {
  Event e = drop(DropReason::connection_lost, true, 9'000, 5'000, "room");
  e.kind = EventKind::link_loop;
  e.tries = 4;
  e.loop_ms = 62'400;
  CHECK(link_loop_line(e) == "coop: link loop: stopped after 4 drops in 62 s (timeout)");
  CHECK(link_loop_text(e) == "The connection to the host keeps dropping (timeout)");
  CHECK_FALSE(link_end_line(e).has_value());
}
