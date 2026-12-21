// Steam ways (design-direct-connection-0144 phase 1): the way probe ("OCM") and the two ways measured.
#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "coop/net/path_pair.hpp"
#include "coop/protocol/path_probe.hpp"

using namespace coop::protocol;
using coop::net::PathPair;

namespace {
PathKey key_of(std::uint8_t b) {
  PathKey k{};
  k.fill(b);
  return k;
}

// The server's side: an ask answered with the same serial and time.
std::array<std::uint8_t, kPathProbeBytes> answer_of(const PathPair::Probe& p, const PathKey& key) {
  auto read = read_probe(p.bytes, key);
  REQUIRE(read.has_value());
  read->kind = ProbeKind::answer;
  return encode_probe(*read, key);
}
}  // namespace

TEST_CASE("path probe: signed, read back only with its key, never ENet's or a punch's first bytes") {
  const PathKey key = key_of(7);
  const PathProbe p{ProbeKind::ask, 42, 9, 123456789};
  const auto bytes = encode_probe(p, key);
  CHECK(bytes[0] == 'O');
  CHECK(bytes[2] == 'M');
  CHECK(looks_like_probe(bytes));
  CHECK(probe_path(bytes) == 42u);
  CHECK(read_probe(bytes, key) == p);
  CHECK_FALSE(read_probe(bytes, key_of(8)).has_value());
  auto cut = bytes;
  cut[13] ^= 1;   // the time changed: the MAC no longer fits
  CHECK_FALSE(read_probe(cut, key).has_value());
  CHECK_FALSE(looks_like_probe(std::span<const std::uint8_t>(bytes.data(), bytes.size() - 1)));
  const std::array<std::uint8_t, 4> punch{'O', 'C', 'P', 1};
  CHECK_FALSE(probe_path(punch).has_value());
}

TEST_CASE("path probe: the serial window takes each serial once, a little older ones too, never a very old one") {
  ProbeWindow w;
  CHECK_FALSE(w.take(0));
  CHECK(w.take(10));
  CHECK_FALSE(w.take(10));
  CHECK(w.take(8));
  CHECK_FALSE(w.take(8));
  CHECK(w.take(200));
  CHECK_FALSE(w.take(136));   // 64 behind
  CHECK(w.take(137));
}

TEST_CASE("path pair: probes 5 a second for 5 s then 1 a second on each open way, medians and losses per way") {
  const PathKey key = key_of(3);
  std::uint64_t now = 1'000'000;
  PathPair pair(7, key, "room", now);
  // Only the first way until the Steam way opens.
  auto out = pair.tick(now);
  REQUIRE(out.size() == 1);
  CHECK(out[0].way == PathPair::Way::first);
  pair.set_steam(true, now);
  std::size_t first = 0, steam = 0;
  for (int i = 0; i < 100; ++i) {   // 10 s in 100 ms steps
    now += 100'000;
    for (const auto& p : pair.tick(now)) {
      if (read_probe(p.bytes, key)->kind == ProbeKind::move) continue;   // (phase 2's MOVEs: not this case's)
      (p.way == PathPair::Way::first ? first : steam) += 1;
      // The room way answers in 104 ms, the Steam way in 61 ms; the room way loses every 10th.
      const auto answer = answer_of(p, key);
      if (p.way == PathPair::Way::first) {
        if (first % 10 != 0) CHECK(pair.receive(PathPair::Way::first, answer, now + 104'000));
      } else {
        CHECK(pair.receive(PathPair::Way::steam, answer, now + 61'000));
        CHECK_FALSE(pair.receive(PathPair::Way::steam, answer, now + 62'000));   // (once only)
      }
    }
  }
  CHECK(steam >= 29);   // 5 s at 5 a second, then 5 s at 1 a second
  CHECK(steam <= 31);
  now += 3'000'000;
  pair.tick(now);   // the unanswered ones count as lost now
  CHECK(pair.stats(PathPair::Way::first).median_ms == 104u);
  CHECK(pair.stats(PathPair::Way::steam).median_ms == 61u);
  CHECK(pair.stats(PathPair::Way::first).lost >= 1);
  CHECK(pair.stats(PathPair::Way::steam).lost == 0);
  // An answer on the wrong way, or with a wrong key, is not taken.
  for (const auto& p : pair.tick(now + 1'000'000)) {
    const auto answer = answer_of(p, key);
    const auto other = p.way == PathPair::Way::first ? PathPair::Way::steam : PathPair::Way::first;
    CHECK_FALSE(pair.receive(other, answer, now + 1'010'000));
    auto bad = answer;
    bad[kPathProbeBytes - 1] ^= 1;
    CHECK_FALSE(pair.receive(p.way, bad, now + 1'010'000));
  }
  // The line every 30 s: both figures, the way in use (phase 1: the first), no address.
  const auto line = pair.line(1'000'000 + 30'000'000);
  REQUIRE(line.has_value());
  CHECK(line->rfind("coop: net: ways: room 104 ms (", 0) == 0);
  CHECK(line->find(", Steam 61 ms: using room") != std::string::npos);
  CHECK_FALSE(pair.line(1'000'000 + 31'000'000).has_value());
  pair.set_steam(false, now);
  CHECK(pair.text().find("Steam not open") != std::string::npos);
}

// Phase 2 (design 4.1): the move rule on a fake clock. The server's side answers asks and MOVEs ("moved") after each
// way's round trip; a way can lose everything (cut), every n-th answer, or only the MOVEs.
namespace {
struct Sim {
  PathKey key = key_of(5);
  std::uint64_t now = 1'000'000;
  PathPair pair{9, key, "room", now};
  std::uint64_t rtt_us[2] = {60'000, 60'000};
  bool cut[2] = {false, false};
  int drop_every[2] = {0, 0};
  bool drop_moves = false;
  std::uint64_t sent[2] = {0, 0};
  struct Due {
    PathPair::Way way;
    std::uint64_t at;
    std::array<std::uint8_t, kPathProbeBytes> bytes;
  };
  std::vector<Due> due;
  std::vector<PathPair::Way> moves_sent;
  void step() {
    now += 1'000;
    for (const auto& p : pair.tick(now)) {
      auto read = read_probe(p.bytes, key);
      REQUIRE(read.has_value());
      const auto w = static_cast<std::size_t>(p.way);
      if (read->kind == ProbeKind::move) {
        moves_sent.push_back(p.way);
        if (drop_moves) continue;
      }
      ++sent[w];
      if (cut[w] || (drop_every[w] != 0 && sent[w] % static_cast<std::uint64_t>(drop_every[w]) == 0)) continue;
      read->kind = read->kind == ProbeKind::move ? ProbeKind::moved : ProbeKind::answer;
      due.push_back(Due{p.way, now + rtt_us[w], encode_probe(*read, key)});
    }
    for (auto it = due.begin(); it != due.end();) {
      if (it->at > now) {
        ++it;
        continue;
      }
      if (!cut[static_cast<std::size_t>(it->way)]) pair.receive(it->way, it->bytes, now);
      it = due.erase(it);
    }
  }
  void run(std::uint64_t us) {
    for (const std::uint64_t until = now + us; now < until;) step();
  }
  // How long until the way in use is `way` (at most `us`).
  std::uint64_t until_using(PathPair::Way way, std::uint64_t us) {
    const std::uint64_t from = now;
    while (pair.using_way() != way && now - from < us) step();
    return now - from;
  }
};
}  // namespace

TEST_CASE("path pair: moves once from 120 to 40 ms after 10 s, only on the server's moved, and not back within 30 s") {
  Sim s;
  s.rtt_us[0] = 120'000;
  s.rtt_us[1] = 40'000;
  s.pair.set_steam(true, s.now);
  s.run(9'000'000);
  CHECK(s.pair.using_way() == PathPair::Way::first);   // (not 10 s yet)
  CHECK(s.moves_sent.empty());
  s.run(3'000'000);
  CHECK(s.pair.using_way() == PathPair::Way::steam);
  CHECK(s.pair.moves() == 1);
  REQUIRE_FALSE(s.moves_sent.empty());
  for (const auto w : s.moves_sent) CHECK(w == PathPair::Way::steam);
  CHECK(s.pair.text().find(": using Steam") != std::string::npos);
  CHECK(s.pair.text().find("room 120 ms") != std::string::npos);
  CHECK(s.pair.text().find("Steam 40 ms") != std::string::npos);
  // The room gets quicker at once: no move back within 30 s of the last one, then one.
  s.rtt_us[0] = 10'000;
  s.run(25'000'000);
  CHECK(s.pair.using_way() == PathPair::Way::steam);
  CHECK(s.pair.moves() == 1);
  s.run(10'000'000);
  CHECK(s.pair.using_way() == PathPair::Way::first);
  CHECK(s.pair.moves() == 2);
}

TEST_CASE("path pair: 3 ms better, or 5 ms but under 10 %, or quicker but losing more, never moves") {
  struct Case {
    std::uint64_t room_us, steam_us;
    int steam_drop_every;
  };
  for (const Case c : {Case{43'000, 40'000, 0}, Case{100'000, 94'000, 0}, Case{120'000, 40'000, 3}}) {
    CAPTURE(c.room_us);
    CAPTURE(c.steam_drop_every);
    Sim s;
    s.rtt_us[0] = c.room_us;
    s.rtt_us[1] = c.steam_us;
    s.drop_every[1] = c.steam_drop_every;
    s.pair.set_steam(true, s.now);
    s.run(60'000'000);
    CHECK(s.pair.using_way() == PathPair::Way::first);
    CHECK(s.moves_sent.empty());
  }
}

TEST_CASE("path pair: the way in use silent 2 s while the other answers moves at once, both ways, both silent: nothing") {
  Sim s;
  s.rtt_us[0] = 60'000;
  s.rtt_us[1] = 80'000;   // (never quicker: only silence moves it)
  s.pair.set_steam(true, s.now);
  s.run(8'000'000);
  REQUIRE(s.pair.using_way() == PathPair::Way::first);
  s.cut[0] = true;
  CHECK(s.until_using(PathPair::Way::steam, 5'000'000) <= 2'500'000);
  CHECK(s.pair.using_way() == PathPair::Way::steam);
  // The Steam way goes silent, the room is back: moves back at once (the 30 s rule is for quicker, not for silence).
  s.run(1'000'000);
  s.cut[0] = false;
  s.cut[1] = true;
  CHECK(s.until_using(PathPair::Way::first, 5'000'000) <= 2'500'000);
  CHECK(s.pair.using_way() == PathPair::Way::first);
  // Both silent: asked, never confirmed, given up; the session stays where it is (ENet's own rule ends it).
  s.run(1'000'000);
  s.cut[0] = s.cut[1] = true;
  s.run(10'000'000);
  CHECK(s.pair.using_way() == PathPair::Way::first);
  CHECK(s.pair.moves() == 2);
}

TEST_CASE("path pair: a move the server never confirms is given up, the Steam way closing while in use is the first at once") {
  Sim s;
  s.rtt_us[0] = 120'000;
  s.rtt_us[1] = 40'000;
  s.drop_moves = true;
  s.pair.set_steam(true, s.now);
  s.run(14'000'000);
  CHECK(s.pair.using_way() == PathPair::Way::first);
  CHECK(s.pair.moves_given_up() >= 1);
  s.drop_moves = false;
  s.run(3'000'000);
  REQUIRE(s.pair.using_way() == PathPair::Way::steam);
  // The guest's helper said NO WAY: the first way at once, and the server is told by a MOVE on it.
  s.moves_sent.clear();
  s.pair.set_steam(false, s.now);
  CHECK(s.pair.using_way() == PathPair::Way::first);
  CHECK(s.pair.moving() == PathPair::Way::first);
  s.step();
  REQUIRE_FALSE(s.moves_sent.empty());
  CHECK(s.moves_sent.front() == PathPair::Way::first);
  // A "moved" nobody asked for (another serial, another way, another key) is not taken.
  Sim t;
  t.pair.set_steam(true, t.now);
  const auto fake = encode_probe(PathProbe{ProbeKind::moved, 9, 4242, t.now}, t.key);
  CHECK_FALSE(t.pair.receive(PathPair::Way::steam, fake, t.now));
  CHECK(t.pair.using_way() == PathPair::Way::first);
  CHECK(PathPair::kMoveOn);   // (the one switch of phase 2: false keeps phase 1)
}

// design-room-direct-way-0144 phase 2 (test 7): on Steam, the first way dies and the join helper mends it through the
// relay under the same 127.0.0.1 port (slower). path_pair sees only a quiet first way and then answers again: it never
// moves a second time, and nothing leaves.
TEST_CASE("path pair: the first way cut while on Steam and mended slower through the relay: no second move") {
  Sim s;
  s.rtt_us[0] = 120'000;
  s.rtt_us[1] = 40'000;
  s.pair.set_steam(true, s.now);
  s.run(12'000'000);
  REQUIRE(s.pair.using_way() == PathPair::Way::steam);
  REQUIRE(s.pair.moves() == 1);
  s.moves_sent.clear();
  s.cut[0] = true;
  s.run(31'000'000);   // (the helper's silence time once in: link_timeout_ms, 30 s)
  s.cut[0] = false;
  s.rtt_us[0] = 160'000;   // (the relay's way)
  s.run(60'000'000);
  CHECK(s.pair.using_way() == PathPair::Way::steam);
  CHECK(s.pair.moves() == 1);
  CHECK(s.moves_sent.empty());
}

// Addendum 0151 (owner 12-20: "steam relay the default, the other relay the fallback"): a relay join ("room") moves to
// Steam whatever the ms; back on the room when Steam loses or goes silent; Steam again after 10 s good, not twice in 30 s.
TEST_CASE("path pair: Steam first only for a relay join, straight, punched, LAN, launcher keep the quicker rule") {
  CHECK(PathPair::kSteamFirst);   // (the one switch: false keeps 0.15.0's quicker rule)
  CHECK(PathPair::steam_first_for("room"));
  for (const char* name : {"straight", "punched", "LAN", "server", "Steam"}) {
    CAPTURE(name);
    CHECK_FALSE(PathPair::steam_first_for(name));
  }
  Sim s;
  s.pair = PathPair{9, s.key, "straight", s.now, PathPair::steam_first_for("straight")};
  s.rtt_us[0] = 20'000;
  s.rtt_us[1] = 60'000;
  s.pair.set_steam(true, s.now);
  s.run(60'000'000);
  CHECK(s.pair.using_way() == PathPair::Way::first);
  CHECK(s.moves_sent.empty());
  CHECK(s.pair.text().find("(Steam first)") == std::string::npos);
}

TEST_CASE("path pair: Steam first: room 20 ms, Steam 60 ms: on Steam within 2 s, 3 of 10 lost: back, 10 s good: Steam again, not within 30 s") {
  Sim s;
  s.pair = PathPair{9, s.key, "room", s.now, true};
  s.rtt_us[0] = 20'000;
  s.rtt_us[1] = 60'000;
  s.pair.set_steam(true, s.now);
  CHECK(s.until_using(PathPair::Way::steam, 3'000'000) <= 2'000'000);
  REQUIRE(s.pair.using_way() == PathPair::Way::steam);
  CHECK_FALSE(s.pair.take_news().has_value());   // (the first move: the ways line says it)
  CHECK(s.pair.text().find(": using Steam (Steam first)") != std::string::npos);
  CHECK(s.pair.text().find("room 20 ms") != std::string::npos);
  s.run(60'000'000);   // (the room stays quicker: no move back for ms)
  CHECK(s.pair.using_way() == PathPair::Way::steam);
  CHECK(s.pair.moves() == 1);
  // Steam loses every 3rd probe, the room none: back on the room.
  s.drop_every[1] = 3;
  CHECK(s.until_using(PathPair::Way::first, 20'000'000) < 20'000'000);
  REQUIRE(s.pair.using_way() == PathPair::Way::first);
  CHECK(s.pair.take_news() == std::optional<std::string>("coop: net: Steam way lost: back on room"));
  CHECK(s.pair.moves() == 2);
  const std::uint64_t back_at = s.now;
  // Steam good again at once: not before 30 s from the last move, then Steam.
  s.drop_every[1] = 0;
  s.run(29'000'000);
  CHECK(s.pair.using_way() == PathPair::Way::first);
  CHECK(s.pair.moves() == 2);
  CHECK(s.until_using(PathPair::Way::steam, 5'000'000) < 5'000'000);
  CHECK(s.now - back_at < 33'000'000);
  CHECK(s.pair.take_news() == std::optional<std::string>("coop: net: Steam way good again: using Steam"));
  CHECK(s.pair.moves() == 3);
  // Losing 1 of 10 (at most kSteamGoodLost) never sends it back.
  s.drop_every[1] = 10;
  s.run(60'000'000);
  CHECK(s.pair.using_way() == PathPair::Way::steam);
  CHECK(s.pair.moves() == 3);
}

TEST_CASE("path pair: Steam first: Steam silent 2 s or closed: the room at once, both silent: nothing, 10 s good after a close") {
  Sim s;
  s.pair = PathPair{9, s.key, "room", s.now, true};
  s.rtt_us[0] = 20'000;
  s.rtt_us[1] = 60'000;
  s.pair.set_steam(true, s.now);
  REQUIRE(s.until_using(PathPair::Way::steam, 3'000'000) < 3'000'000);
  s.run(5'000'000);
  s.cut[1] = true;
  CHECK(s.until_using(PathPair::Way::first, 5'000'000) <= 2'500'000);
  CHECK(s.pair.take_news() == std::optional<std::string>("coop: net: Steam way lost: back on room"));
  s.run(1'000'000);
  s.cut[0] = true;   // (both silent now: the room was in use, nothing moves)
  s.run(10'000'000);
  CHECK(s.pair.using_way() == PathPair::Way::first);
  CHECK(s.pair.moves() == 2);
  // Both back; the helper closes and opens the Steam way again: Steam only after 10 s good and 30 s.
  s.cut[0] = s.cut[1] = false;
  REQUIRE(s.until_using(PathPair::Way::steam, 40'000'000) < 40'000'000);
  CHECK(s.pair.moves() == 3);
  s.pair.set_steam(false, s.now);
  CHECK(s.pair.using_way() == PathPair::Way::first);
  CHECK(s.pair.take_news() == std::optional<std::string>("coop: net: Steam way lost: back on room"));
  s.run(3'000'000);
  s.pair.set_steam(true, s.now);
  s.run(8'000'000);
  CHECK(s.pair.using_way() == PathPair::Way::first);   // (not 10 s good yet)
  CHECK(s.until_using(PathPair::Way::steam, 35'000'000) < 35'000'000);
}
