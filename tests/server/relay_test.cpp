// The relay with join codes (server/relay*.hpp): its datagrams, its rules
// without a network, and a whole game join through it on 127.0.0.1 (host's
// server + host's link + relay + a guest in raw ENet).

#include <doctest/doctest.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <variant>
#include <vector>

#include <enet/enet.h>

#include "../test_temp.h"

#include "bind_host.hpp"
#include "coop/protocol/codec.hpp"
#include "coop/protocol/join_password.hpp"
#include "coop/protocol/traffic_crypto.hpp"
#include "coop/protocol/difficulty.hpp"
#include "enet_server.hpp"
#include "host_service.hpp"
#include "relay.hpp"
#include "relay_link.hpp"
#include "room_list_json.hpp"
#include "relay_wire.hpp"

using namespace coop::server;
using namespace coop::server::relay;

namespace {

std::vector<std::uint8_t> bytes_of(std::string_view s) { return {s.begin(), s.end()}; }

Message decoded(const Outgoing& out) {
  auto m = decode(out.bytes);
  REQUIRE(m.has_value());
  return *m;
}

Message register_message(std::uint64_t token, std::string key = {}) {
  Message m;
  m.kind = Kind::kRegister;
  m.token = token;
  m.key = std::move(key);
  return m;
}

Message lookup_message(const std::string& code) {
  Message m;
  m.kind = Kind::kLookup;
  m.code = code;
  return m;
}

Message register_room_message(std::uint64_t token, std::string room, std::string key = {}) {
  Message m;
  m.kind = Kind::kRegisterName;
  m.token = token;
  m.key = std::move(key);
  m.name = std::move(room);
  return m;
}

Message lookup_room_message(std::string room) {
  Message m;
  m.kind = Kind::kLookupName;
  m.name = std::move(room);
  return m;
}

const Endpoint kHost{0x0100007Fu, 40000};
const Endpoint kGuest{0x0200000Au, 50000};

struct Fixture {
  std::uint64_t next_random = 12345;
  std::vector<std::string> said;  // (the relay's journal lines)
  Relay relay{[this] {
    RelayConfig c;
    c.random = [this] { return next_random++ * 0x9E3779B97F4A7C15ull; };
    c.log = [this](const std::string& line) { said.push_back(line); };
    return c;
  }()};

  std::string register_host(std::uint64_t token, Endpoint from = kHost, std::uint64_t now = 0) {
    auto out = relay.received(from, encode(register_message(token)), now);
    REQUIRE(out.size() == 1);
    Message m = decoded(out[0]);
    REQUIRE(m.kind == Kind::kRegistered);
    return m.code;
  }
  LookupResult lookup(const std::string& code, Endpoint from = kGuest, std::uint64_t now = 0) {
    auto out = relay.received(from, encode(lookup_message(code)), now);
    REQUIRE(out.size() == 1);
    Message m = decoded(out[0]);
    REQUIRE(m.kind == Kind::kFound);
    return static_cast<LookupResult>(m.status);
  }
  // The relay's one answer to a host asking for a room.
  Message register_room(std::uint64_t token, const std::string& room, Endpoint from = kHost, std::uint64_t now = 0) {
    auto out = relay.received(from, encode(register_room_message(token, room)), now);
    REQUIRE(out.size() == 1);
    return decoded(out[0]);
  }
  LookupResult lookup_room(const std::string& room, Endpoint from = kGuest, std::uint64_t now = 0) {
    auto out = relay.received(from, encode(lookup_room_message(room)), now);
    REQUIRE(out.size() == 1);
    Message m = decoded(out[0]);
    REQUIRE(m.kind == Kind::kFound);
    return static_cast<LookupResult>(m.status);
  }
};

// A join code that is not `code`, different for each i (0 to 1023): design-relay-lockout-shared-address-0145 counts
// different wrong codes, so the tests need many.
std::string other_code(const std::string& code, int i) {
  std::string w = code;
  w[0] = kCodeLetters[static_cast<std::size_t>(i) % 32];
  w[1] = kCodeLetters[static_cast<std::size_t>(i) / 32 % 32];
  if (w == code) w[2] = w[2] == 'A' ? 'B' : 'A';
  return w;
}

}  // namespace

TEST_CASE("relay wire: every message goes through encode and decode") {
  Message m;
  m.kind = Kind::kLinkData;
  m.token = 0x0102030405060708ull;
  m.flow = 7;
  m.payload = {1, 2, 3};
  auto back = decode(encode(m));
  REQUIRE(back.has_value());
  CHECK(back->token == m.token);
  CHECK(back->flow == 7);
  CHECK(back->payload == m.payload);

  Message r = register_message(9, "secret");
  back = decode(encode(r));
  REQUIRE(back.has_value());
  CHECK(back->key == "secret");

  // Not ours: ENet's datagrams, truncated or unknown ones.
  CHECK_FALSE(decode(bytes_of("\x00\x01\x02\x03\x04")).has_value());
  auto cut = encode(r);
  cut.pop_back();
  CHECK_FALSE(decode(cut).has_value());
  auto unknown = encode(r);
  unknown[4] = 0x77;
  CHECK_FALSE(decode(unknown).has_value());
  CHECK_FALSE(decode(encode(lookup_message("ABCD0FGH"))).has_value());  // 0 is no code letter
  // ENet's first byte never has the "compressed" bit we use as the magic.
  CHECK((kMagic[0] & 0x40) != 0);
}

TEST_CASE("relay wire: join codes are typed loosely and shown in two halves") {
  const std::string code = make_code(0x123456789Aull);
  CHECK(code.size() == kCodeLength);
  CHECK(normalize_code(code) == code);
  CHECK(normalize_code(" " + show_code(code) + " ") == code);
  std::string lower = code;
  for (char& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  CHECK(normalize_code(lower) == code);
  CHECK_FALSE(normalize_code("ABC").has_value());
  CHECK_FALSE(normalize_code("ABCDEFGI").has_value());
  CHECK(show_code("ABCDEFGH") == "ABCD-EFGH");
  CHECK(make_code(1) != make_code(2));
}

TEST_CASE("relay wire: room name messages, and what a room name is (issue 261)") {
  auto back = decode(encode(register_room_message(9, "Forest-Gang", "secret")));
  REQUIRE(back.has_value());
  CHECK(back->kind == Kind::kRegisterName);
  CHECK(back->token == 9);
  CHECK(back->key == "secret");
  CHECK(back->name == "Forest-Gang");

  back = decode(encode(lookup_room_message("forest-gang")));
  REQUIRE(back.has_value());
  CHECK(back->kind == Kind::kLookupName);
  CHECK(back->name == "forest-gang");

  Message held;
  held.kind = Kind::kRegisteredName;
  held.token = 3;
  held.code = "ABCDEFGH";
  held.name = "Forest-Gang";
  back = decode(encode(held));
  REQUIRE(back.has_value());
  CHECK(back->code == "ABCDEFGH");
  CHECK(back->name == "Forest-Gang");

  // A name longer than any room name is not a relay message.
  CHECK_FALSE(decode(encode(lookup_room_message(std::string(kMaxRoomLength + 1, 'a')))).has_value());
  auto cut = encode(lookup_room_message("forest-gang"));
  cut.pop_back();
  CHECK_FALSE(decode(cut).has_value());

  CHECK(normalize_room("forest-gang") == "forest-gang");
  CHECK(normalize_room("  Zelda_Fans_01\t") == "Zelda_Fans_01");
  CHECK(normalize_room("abc") == "abc");
  CHECK(normalize_room(std::string(kMaxRoomLength, 'z')).has_value());
  CHECK_FALSE(normalize_room("ab").has_value());
  CHECK_FALSE(normalize_room(std::string(kMaxRoomLength + 1, 'z')).has_value());
  CHECK_FALSE(normalize_room("forest gang").has_value());
  CHECK_FALSE(normalize_room("caf\xc3\xa9").has_value());
  CHECK_FALSE(normalize_room("").has_value());
  CHECK(room_key("Forest-Gang") == "forest-gang");
}

TEST_CASE("relay: a host holds a room name and a guest joins with it in any case (issue 261)") {
  Fixture f;
  Message held = f.register_room(21, "Forest-Gang");
  REQUIRE(held.kind == Kind::kRegisteredName);
  CHECK(held.name == "Forest-Gang");
  CHECK(held.code.size() == kCodeLength);
  CHECK(f.relay.rooms() == 1);
  // A retry with the same token keeps the code and the room.
  Message again = f.register_room(21, "Forest-Gang");
  CHECK(again.code == held.code);
  CHECK(f.relay.sessions() == 1);
  // The join code still works next to the name.
  CHECK(f.lookup(held.code, Endpoint{0x0500000Au, 1}) == LookupResult::kOk);

  CHECK(f.lookup_room("forest-gang") == LookupResult::kOk);
  const std::vector<std::uint8_t> enet_datagram = {0x80, 0x00, 0x12, 0x34};
  auto out = f.relay.received(kGuest, enet_datagram, 10);
  REQUIRE(out.size() == 2);  // the data, then the guest's source tag (kGuestSource)
  CHECK(out[0].to == kHost);
  CHECK(decoded(out[0]).payload == enet_datagram);
  CHECK(f.lookup_room("  FOREST-GANG ", Endpoint{0x0600000Au, 1}) == LookupResult::kOk);

  // A keepalive is answered with the code; the room stays the host's.
  Message keep;
  keep.kind = Kind::kKeepalive;
  keep.token = 21;
  out = f.relay.received(kHost, encode(keep), 20);
  REQUIRE(out.size() == 1);
  CHECK(decoded(out[0]).kind == Kind::kRegistered);
  CHECK(f.relay.rooms() == 1);
}

TEST_CASE("relay: a room name is one host's until it stops, and bad names are refused (issue 261)") {
  Fixture f;
  REQUIRE(f.register_room(1, "forest-gang").kind == Kind::kRegisteredName);
  // Another host (another token) cannot take it, in any case; no session is made for it.
  Message taken = f.register_room(2, "Forest-GANG", Endpoint{0x0700000Au, 1});
  CHECK(taken.kind == Kind::kRefused);
  CHECK(static_cast<Refusal>(taken.status) == Refusal::kNameTaken);
  CHECK(f.relay.sessions() == 1);
  CHECK(f.relay.stats().rooms_taken == 1);

  Message bad = f.register_room(3, "no spaces here", Endpoint{0x0800000Au, 1});
  CHECK(static_cast<Refusal>(bad.status) == Refusal::kBadName);
  bad = f.register_room(3, "ab", Endpoint{0x0800000Au, 1});
  CHECK(static_cast<Refusal>(bad.status) == Refusal::kBadName);
  CHECK(f.relay.sessions() == 1);

  // The host moves to another name: the old one is free at once.
  REQUIRE(f.register_room(1, "lake-gang").name == "lake-gang");
  CHECK(f.relay.rooms() == 1);
  CHECK(f.register_room(2, "forest-gang", Endpoint{0x0700000Au, 1}).kind == Kind::kRegisteredName);
  CHECK(f.relay.rooms() == 2);

  // Bye frees it.
  Message bye;
  bye.kind = Kind::kBye;
  bye.token = 2;
  CHECK(f.relay.received(Endpoint{0x0700000Au, 1}, encode(bye), 10).empty());
  CHECK(f.relay.rooms() == 1);
  CHECK(f.lookup_room("forest-gang", Endpoint{0x0900000Au, 1}, 20) == LookupResult::kUnknown);

  // A host that goes quiet for 30 seconds loses its room too; then anyone may take it.
  f.relay.tick(30'000);
  CHECK(f.relay.sessions() == 0);
  CHECK(f.relay.rooms() == 0);
  CHECK(f.register_room(4, "lake-gang", Endpoint{0x0A00000Au, 1}, 31'000).kind == Kind::kRegisteredName);
}

TEST_CASE("relay: wrong room names count with wrong codes in one window, a right one still gets in (issue 261, 0145)") {
  Fixture f;
  const std::string code = f.register_room(1, "forest-gang").code;
  for (int i = 0; i < 5; ++i) CHECK(f.lookup_room("lake-gang-" + std::to_string(i), kGuest, 100) == LookupResult::kUnknown);
  for (int i = 0; i < 4; ++i) CHECK(f.lookup(other_code(code, i), kGuest, 100) == LookupResult::kUnknown);
  // Not a room name at all counts too.
  CHECK(f.lookup_room("x", kGuest, 100) == LookupResult::kUnknown);
  CHECK(f.relay.stats().lookups_wrong == 10);
  // Ten different wrong: an 11th wrong one waits, the right name and code do not (design-relay-lockout-shared-address-0145).
  CHECK(f.lookup_room("lake-gang-9", kGuest, 200) == LookupResult::kSlowDown);
  CHECK(f.lookup(other_code(code, 9), kGuest, 200) == LookupResult::kSlowDown);
  CHECK(f.lookup_room("forest-gang", kGuest, 200) == LookupResult::kOk);
  CHECK(f.lookup(code, kGuest, 200) == LookupResult::kOk);
  CHECK(f.lookup_room("forest-gang", Endpoint{0x0300000Au, 1}, 200) == LookupResult::kOk);
}

// design-relay-lockout-shared-address-0145: the relay judges the answer, not the ask.
TEST_CASE("relay: a right code and a right room get in while their address is over the limit of wrong codes") {
  Fixture f;
  std::vector<std::string>& said = f.said;
  const std::string code = f.register_room(1, "forest-gang").code;
  for (int i = 0; i < 10; ++i) CHECK(f.lookup(other_code(code, i), kGuest, 100) == LookupResult::kUnknown);
  CHECK(f.lookup(other_code(code, 10), kGuest, 100) == LookupResult::kSlowDown);
  CHECK(f.lookup(code, kGuest, 110) == LookupResult::kOk);
  CHECK(f.lookup_room("forest-gang", kGuest, 120) == LookupResult::kOk);
  CHECK(f.relay.stats().lookups_ok_over_limit == 2);
  CHECK(std::count_if(said.begin(), said.end(), [](const std::string& l) {
          return l.find("while over the limit of wrong codes") != std::string::npos;
        }) == 2);
}

TEST_CASE("relay: the same wrong code asked 23 times counts once") {
  Fixture f;
  std::vector<std::string>& said = f.said;
  const std::string code = f.register_host(1);
  said.clear();
  for (int i = 0; i < 23; ++i) CHECK(f.lookup(other_code(code, 0), kGuest, 100 + static_cast<std::uint64_t>(i)) == LookupResult::kUnknown);
  CHECK(said.size() == 1);
  CHECK(f.relay.stats().lookups_wrong == 1);
  CHECK(f.relay.stats().lookups_repeat == 22);
  // Nine other wrong ones are still answered "no host has it": the repeats took none of the window.
  for (int i = 1; i < 10; ++i) CHECK(f.lookup(other_code(code, i), kGuest, 200) == LookupResult::kUnknown);
  CHECK(f.relay.stats().lookups_limited == 0);
  // A code also asked as a room (a typed code is both): 2 targets once, not 2 for each Join.
  for (int i = 0; i < 5; ++i) CHECK(f.lookup_room("abcd-efgh", Endpoint{0x0300000Au, 1}, 300) == LookupResult::kUnknown);
}

TEST_CASE("relay: a failed lookup is said with its reason, never with a wrong code, and counted (private-lobby-fix)") {
  std::vector<std::string> said;
  std::uint64_t next_random = 777;
  Relay relay{[&] {
    RelayConfig c;
    c.random = [&] { return next_random++ * 0x9E3779B97F4A7C15ull; };
    c.log = [&](const std::string& line) { said.push_back(line); };
    c.max_guest_addresses = 1;
    return c;
  }()};
  const auto ask = [&](Message m, Endpoint from, std::uint64_t now) {
    auto out = relay.received(from, encode(m), now);
    REQUIRE(out.size() == 1);
    return static_cast<LookupResult>(decoded(out[0]).status);
  };
  const auto said_with = [&](const std::string& part) {
    return std::count_if(said.begin(), said.end(), [&](const std::string& l) { return l.find(part) != std::string::npos; });
  };
  auto reg = relay.received(kHost, encode(register_room_message(5, "Drumstick")), 0);
  REQUIRE(reg.size() == 1);
  const std::string code = decoded(reg[0]).code;
  std::string wrong = code;
  wrong[0] = wrong[0] == 'A' ? 'B' : 'A';
  said.clear();
  CHECK(ask(lookup_room_message("drumstik"), kGuest, 10) == LookupResult::kUnknown);
  CHECK(said_with("asked for room \"drumstik\": no host has it") == 1);
  CHECK(ask(lookup_message(wrong), kGuest, 10) == LookupResult::kUnknown);
  CHECK(said_with("asked for a join code: no host has it") == 1);
  CHECK(said_with(show_code(wrong)) == 0);   // (a wrong code may be one letter off a real one: never said)
  CHECK(ask(lookup_room_message("x"), kGuest, 10) == LookupResult::kUnknown);
  CHECK(said_with("a room name the relay does not take") == 1);
  CHECK(relay.stats().lookups_wrong == 3);
  // The right room in any case lets the first guest in; a second address is one too many for this host.
  CHECK(ask(lookup_room_message("DRUMSTICK"), Endpoint{0x0300000Au, 1}, 20) == LookupResult::kOk);
  CHECK(ask(lookup_room_message("drumstick"), Endpoint{0x0400000Au, 1}, 20) == LookupResult::kFull);
  CHECK(relay.stats().lookups_full == 1);
  CHECK(said_with("the most it takes") == 1);
  // At 10 different wrong ones: said once a window, however many wrong asks follow; the 11th on are not said one by one.
  for (int i = 0; i < 7; ++i) ask(lookup_room_message("nope-" + std::to_string(i)), kGuest, 30);
  CHECK(said_with("10 different wrong codes and room names in 10 minutes") == 1);
  said.clear();
  for (int i = 0; i < 5; ++i) CHECK(ask(lookup_room_message("nope-x" + std::to_string(i)), kGuest, 40) == LookupResult::kSlowDown);
  CHECK(said.empty());
  CHECK(relay.stats().lookups_limited == 5);
  // The right room is judged by the host's own limits, not the wrong ones: this host takes one guest address.
  CHECK(ask(lookup_room_message("drumstick"), kGuest, 40) == LookupResult::kFull);
}

TEST_CASE("relay join text: a code or a room name with its relay, as Join.bat reads it (issue 261)") {
  auto j = parse_relay_join(" abcd-efgh@relay.example.net:27600 ");
  REQUIRE(j.has_value());
  CHECK(j->code == "ABCDEFGH");
  CHECK(j->room == "abcd-efgh");  // a room name too: the code is tried first
  CHECK(j->relay_host == "relay.example.net");
  CHECK(j->relay_port == 27600);

  j = parse_relay_join("Forest-Gang@1.2.3.4");
  REQUIRE(j.has_value());
  CHECK(j->code.empty());
  CHECK(j->room == "Forest-Gang");
  CHECK(j->relay_port == kDefaultRelayPort);

  j = parse_relay_join("zeldafan@1.2.3.4");  // shaped like a code: both, the code first
  REQUIRE(j.has_value());
  CHECK(j->code == "ZELDAFAN");
  CHECK(j->room == "zeldafan");

  j = parse_relay_join("ABCD-EFG@1.2.3.4");  // seven letters: only a room
  REQUIRE(j.has_value());
  CHECK(j->code.empty());
  CHECK(j->room == "ABCD-EFG");

  j = parse_relay_join("lake-gang@1.2.3.4");  // laid out as a code, and a room name too: both
  REQUIRE(j.has_value());
  CHECK(j->code == "LAKEGANG");
  CHECK(j->room == "lake-gang");

  j = parse_relay_join("bird-song@1.2.3.4");  // laid out as a code, but I and O are no code letters: a room
  REQUIRE(j.has_value());
  CHECK(j->code.empty());
  CHECK(j->room == "bird-song");

  for (const char* bad : {"forest-gang", "forest-gang@", "ab@1.2.3.4", "forest gang@1.2.3.4",
                          "forest-gang@1.2.3.4:0", "forest-gang@bad;host", "@1.2.3.4"}) {
    CHECK_MESSAGE(!parse_relay_join(bad).has_value(), bad);
  }

  RelayJoin room;
  room.room = "forest-gang";
  room.relay_host = "relay.example.net";
  CHECK(lookup_text(LookupResult::kUnknown, room).find("no room \"forest-gang\"") != std::string::npos);
  CHECK(lookup_text(std::nullopt, room).find("before room names") != std::string::npos);
  RelayJoin code;
  code.code = "ABCDEFGH";
  CHECK(lookup_text(LookupResult::kUnknown, code).find("join code") != std::string::npos);
  RelayJoin both = room;
  both.code = "LAKEGANG";
  CHECK(lookup_text(LookupResult::kUnknown, both).find("no join code or room \"forest-gang\"") != std::string::npos);
  CHECK(lookup_text(LookupResult::kOk, code).find("connecting") != std::string::npos);
  // design-relay-lockout-shared-address-0145: the lockout says what to do, names the shared address, fits the status'
  // 256 bytes, and holds "wrong" (a report picks the line).
  const std::string locked = lookup_text(LookupResult::kSlowDown, both);
  CHECK(locked.size() < 256);
  CHECK(locked.find("your whole network counts") != std::string::npos);
  CHECK(locked.find("Check the code with the host and Join again") != std::string::npos);
  CHECK(locked.find("wait 10 minutes") != std::string::npos);
  CHECK(locked.find("wrong") != std::string::npos);
}

TEST_CASE("relay: a host gets a code, and a guest with it reaches the host and back") {
  Fixture f;
  const std::string code = f.register_host(77);
  CHECK(f.relay.sessions() == 1);
  // The same token again (a retry) keeps the code.
  CHECK(f.register_host(77) == code);
  CHECK(f.relay.sessions() == 1);

  // Before the code: turned away.
  const std::vector<std::uint8_t> enet_datagram = {0x80, 0x00, 0x12, 0x34, 0x56};
  CHECK(f.relay.received(kGuest, enet_datagram, 10).empty());
  CHECK(f.relay.stats().not_let_in == 1);

  CHECK(f.lookup(code) == LookupResult::kOk);
  auto out = f.relay.received(kGuest, enet_datagram, 20);
  REQUIRE(out.size() == 2);  // the data, then the guest's source tag (kGuestSource)
  CHECK(out[0].to == kHost);
  CHECK(decoded(out[1]).kind == Kind::kGuestSource);
  Message to_host = decoded(out[0]);
  CHECK(to_host.kind == Kind::kRelayData);
  CHECK(to_host.payload == enet_datagram);

  // The host's answer goes to that guest port, unwrapped.
  Message answer;
  answer.kind = Kind::kLinkData;
  answer.token = 77;
  answer.flow = to_host.flow;
  answer.payload = {9, 8, 7};
  out = f.relay.received(kHost, encode(answer), 30);
  REQUIRE(out.size() == 1);
  CHECK(out[0].to == kGuest);
  CHECK(out[0].bytes == answer.payload);

  // A second game from the same address (another port) is another flow.
  const Endpoint second{kGuest.host, 50001};
  out = f.relay.received(second, enet_datagram, 40);
  REQUIRE(out.size() == 2);  // (+ its kGuestSource: the same address's tag)
  CHECK(decoded(out[0]).flow != to_host.flow);
  CHECK(f.relay.flows() == 2);

  // A wrong token cannot send to the guests.
  answer.token = 78;
  out = f.relay.received(kHost, encode(answer), 50);
  REQUIRE(out.size() == 1);
  CHECK(decoded(out[0]).kind == Kind::kRefused);
}

TEST_CASE("relay: 30 different wrong codes shut the address until the window ends (design-relay-lockout-shared-address-0145)") {
  Fixture f;
  const std::string code = f.register_host(1);
  for (int i = 0; i < 10; ++i) CHECK(f.lookup(other_code(code, i), kGuest, 100) == LookupResult::kUnknown);
  for (int i = 10; i < 30; ++i) CHECK(f.lookup(other_code(code, i), kGuest, 100) == LookupResult::kSlowDown);
  CHECK(f.relay.stats().lookups_limited == 20);
  // Turned away: even the right code waits (nothing is looked up, so a guesser learns nothing).
  CHECK(f.lookup(code, kGuest, 200) == LookupResult::kSlowDown);
  CHECK(f.lookup(other_code(code, 0), kGuest, 200) == LookupResult::kSlowDown);
  CHECK(f.relay.stats().lookups_limited == 22);
  // Another address is not held up.
  CHECK(f.lookup(code, Endpoint{0x0300000Au, 1}, 200) == LookupResult::kOk);
  // After the window (10 minutes); the host kept its code with a keepalive.
  Message keep;
  keep.kind = Kind::kKeepalive;
  keep.token = 1;
  CHECK(f.relay.received(kHost, encode(keep), 100 + 10 * 60'000).size() == 1);
  f.relay.tick(100 + 10 * 60'000);
  CHECK(f.lookup(code, kGuest, 100 + 10 * 60'000) == LookupResult::kOk);
}

TEST_CASE("relay: a quiet host's code ends, and keepalives keep it and follow a new address") {
  Fixture f;
  const std::string code = f.register_host(5);
  CHECK(f.lookup(code) == LookupResult::kOk);
  CHECK(f.relay.received(kGuest, std::vector<std::uint8_t>{0x80, 1}, 0).size() == 2);  // + kGuestSource

  // The host's router gave it another port: the token says it is the same.
  const Endpoint moved{kHost.host, 40001};
  Message keep;
  keep.kind = Kind::kKeepalive;
  keep.token = 5;
  auto out = f.relay.received(moved, encode(keep), 20'000);
  REQUIRE(out.size() == 1);
  CHECK(decoded(out[0]).code == code);
  out = f.relay.received(kGuest, std::vector<std::uint8_t>{0x80, 2}, 20'000);
  REQUIRE(out.size() == 2);  // (+ kGuestSource: the flow's second datagram)
  CHECK(out[0].to == moved);

  // The guest went quiet for a minute: its flow closes and the host hears it.
  CHECK(f.relay.received(moved, encode(keep), 70'000).size() == 1);
  out = f.relay.tick(81'000);
  REQUIRE(out.size() == 1);
  CHECK(decoded(out[0]).kind == Kind::kRelayClose);
  CHECK(f.relay.flows() == 0);

  // 30 seconds without the host: gone, and its code with it.
  f.relay.tick(70'000 + 30'000);
  CHECK(f.relay.sessions() == 0);
  CHECK(f.lookup(code, Endpoint{0x0400000Au, 1}, 101'000) == LookupResult::kUnknown);
  CHECK(f.relay.received(kGuest, std::vector<std::uint8_t>{0x80, 3}, 101'000).empty());
  // Its keepalive is now refused, so the link asks for a new code.
  out = f.relay.received(moved, encode(keep), 102'000);
  REQUIRE(out.size() == 1);
  CHECK(static_cast<Refusal>(decoded(out[0]).status) == Refusal::kUnknownSession);
}

TEST_CASE("relay: host key, per-address limit and bye") {
  RelayConfig config;
  config.host_key = "letmein";
  Relay relay(config);
  auto out = relay.received(kHost, encode(register_message(1, "nope")), 0);
  REQUIRE(out.size() == 1);
  CHECK(static_cast<Refusal>(decoded(out[0]).status) == Refusal::kWrongKey);
  CHECK(relay.sessions() == 0);

  out = relay.received(kHost, encode(register_message(1, "letmein")), 0);
  REQUIRE(decoded(out[0]).kind == Kind::kRegistered);
  out = relay.received(Endpoint{kHost.host, 2}, encode(register_message(2, "letmein")), 0);
  REQUIRE(decoded(out[0]).kind == Kind::kRegistered);
  out = relay.received(Endpoint{kHost.host, 3}, encode(register_message(3, "letmein")), 0);
  CHECK(static_cast<Refusal>(decoded(out[0]).status) == Refusal::kTooMany);
  CHECK(relay.sessions() == 2);

  Message bye;
  bye.kind = Kind::kBye;
  bye.token = 1;
  CHECK(relay.received(kHost, encode(bye), 1).empty());
  CHECK(relay.sessions() == 1);
}

TEST_CASE("relay: --relay-max-per-address 9 lets 9 hosts in from one address, the default refuses the 3rd (row 264)") {
  for (const bool raised : {false, true}) {
    RelayConfig config;
    if (raised) allow_sessions_per_address(config, 9);
    Relay relay(config);
    std::size_t in = 0;
    for (std::uint64_t i = 1; i <= 10; ++i) {
      auto out = relay.received(Endpoint{kHost.host, static_cast<std::uint16_t>(i)},
                                encode(register_message(i, "")), 0);
      REQUIRE(out.size() == 1);
      if (decoded(out[0]).kind == Kind::kRegistered) {
        ++in;
      } else {
        CHECK(static_cast<Refusal>(decoded(out[0]).status) == Refusal::kTooMany);
      }
    }
    CHECK(in == (raised ? 9u : 2u));
    CHECK(config.lists_per_window == (raised ? 108u : 30u));
    CHECK(relay.sessions() == in);
  }
}

TEST_CASE("relay: link addresses") {
  std::string host;
  std::uint16_t port = 0;
  CHECK(parse_relay_address("relay.example.net", host, port));
  CHECK(host == "relay.example.net");
  CHECK(port == kDefaultRelayPort);
  CHECK(parse_relay_address("1.2.3.4:4000", host, port));
  CHECK(host == "1.2.3.4");
  CHECK(port == 4000);
  CHECK_FALSE(parse_relay_address("1.2.3.4:0", host, port));
  CHECK_FALSE(parse_relay_address("", host, port));
  CHECK_FALSE(parse_relay_address("bad host", host, port));
}

namespace {

using namespace coop::protocol;

struct Guest {
  ENetHost* host = nullptr;
  ENetPeer* peer = nullptr;
  bool connected = false;
  std::vector<coop::protocol::Message> inbox;

  Guest() { host = enet_host_create(nullptr, 1, kChannelCount, 0, 0); }
  ~Guest() {
    if (host != nullptr) enet_host_destroy(host);
  }
  void connect(std::uint16_t port) {
    ENetAddress address{};
    enet_address_set_host_ip(&address, "127.0.0.1");
    address.port = port;
    host->mtu = kDatagramBytes;
    peer = enet_host_connect(host, &address, kChannelCount, 0);
  }
  void pump() {
    ENetEvent ev;
    while (enet_host_service(host, &ev, 0) > 0) {
      if (ev.type == ENET_EVENT_TYPE_CONNECT) connected = true;
      if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
        coop::protocol::Message m;
        std::span<const std::uint8_t> b(ev.packet->data, ev.packet->dataLength);
        if (coop::protocol::decode(b, m) == Error::none) inbox.push_back(m);
        enet_packet_destroy(ev.packet);
      }
    }
  }
  template <typename T>
  const T* find() const {
    for (const auto& m : inbox) {
      if (const auto* t = std::get_if<T>(&m)) return t;
    }
    return nullptr;
  }
};

// A UDP socket like Join.bat's lookup.
LookupResult socket_lookup(ENetSocket s, std::uint16_t relay_port, const relay::Message& lookup,
                           const std::function<void()>& pump) {
  ENetAddress to{};
  enet_address_set_host_ip(&to, "127.0.0.1");
  to.port = relay_port;
  const auto bytes = encode(lookup);
  ENetBuffer b;
  b.data = const_cast<std::uint8_t*>(bytes.data());
  b.dataLength = bytes.size();
  REQUIRE(enet_socket_send(s, &to, &b, 1) > 0);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  std::uint8_t data[64];
  while (std::chrono::steady_clock::now() < deadline) {
    pump();
    ENetAddress from{};
    ENetBuffer in;
    in.data = data;
    in.dataLength = sizeof data;
    const int n = enet_socket_receive(s, &from, &in, 1);
    if (n > 0) {
      auto m = decode(std::span<const std::uint8_t>(data, static_cast<std::size_t>(n)));
      REQUIRE(m.has_value());
      REQUIRE(m->kind == Kind::kFound);
      return static_cast<LookupResult>(m->status);
    }
  }
  FAIL("the relay did not answer the lookup");
  return LookupResult::kUnknown;
}

LookupResult socket_lookup(ENetSocket s, std::uint16_t relay_port, const std::string& code,
                           const std::function<void()>& pump) {
  return socket_lookup(s, relay_port, lookup_message(code), pump);
}

struct EnetLife {
  EnetLife() { REQUIRE(enet_initialize() == 0); }
  ~EnetLife() { enet_deinitialize(); }
};

}  // namespace

TEST_CASE("relay loopback: a guest joins the host's server through the relay with the code") {
  EnetLife enet;
  ServerOptions options;
  options.port = 0;
  options.bind = 0x7F000001u;  // (127.0.0.1 only)
  options.session.join_password = "relay-pass";  // every session has one
  EnetServer server(options);
  REQUIRE(server.start());

  RelayServer relay_server(0, 0x7F000001u, RelayConfig{});  // (127.0.0.1 only)
  REQUIRE(relay_server.start());
  const std::uint16_t relay_port = relay_server.port();
  REQUIRE(relay_port != 0);

  RelayLinkConfig link_config;
  link_config.relay_host = "127.0.0.1";
  link_config.relay_port = relay_port;
  link_config.bind = 0x7F000001u;  // (127.0.0.1 only)
  link_config.server_port = server.port();
  std::string announced;
  link_config.on_code = [&](const std::string& code) { announced = code; };
  RelayLink link(link_config);
  std::string why;
  REQUIRE(link.start(why));

  Guest guest;
  auto pump = [&] {
    server.service(0);
    link.service();
    relay_server.service(1);
    link.service();
    guest.pump();
  };
  auto pump_until = [&](const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < deadline) {
      pump();
      if (done()) return true;
    }
    return false;
  };

  REQUIRE(pump_until([&] { return !link.code().empty(); }));
  CHECK(announced == link.code());

  ENetSocket lookup_socket = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
  REQUIRE(lookup_socket != ENET_SOCKET_NULL);
  REQUIRE(bind_socket(lookup_socket, 0x7F000001u, 0) == 0);  // (127.0.0.1 only)
  enet_socket_set_option(lookup_socket, ENET_SOCKOPT_NONBLOCK, 1);

  // A wrong code first: no luck.
  std::string wrong = link.code();
  wrong[7] = wrong[7] == 'A' ? 'B' : 'A';
  CHECK(socket_lookup(lookup_socket, relay_port, wrong, pump) == LookupResult::kUnknown);
  CHECK(socket_lookup(lookup_socket, relay_port, link.code(), pump) == LookupResult::kOk);
  enet_socket_destroy(lookup_socket);

  // The game talks plain ENet to the relay's port.
  guest.connect(relay_port);
  REQUIRE(pump_until([&] { return guest.connected; }));
  CHECK(link.flows() == 1);
  Hello hello;
  hello.build_id = "relay test";
  hello.game_build_id = "e0f3ccfaf50065ae";
  hello.game_version = "1.1.1";
  hello.nickname = "Saria";
  const KeyPair keys = KeyPair::generate();
  hello.key_share = keys.share();
  auto bytes = coop::protocol::encode(coop::protocol::Message{hello});
  REQUIRE(bytes.has_value());
  ENetPacket* p = enet_packet_create(bytes->data(), bytes->size(), ENET_PACKET_FLAG_RELIABLE);
  REQUIRE(enet_peer_send(guest.peer, kChannelSession, p) == 0);
  // The challenge comes back through the relay; the proof goes out, and from
  // then on the relay forwards sealed bytes it cannot read (WELCOME too).
  REQUIRE(pump_until([&] { return guest.find<JoinChallenge>() != nullptr; }));
  const JoinChallenge challenge = *guest.find<JoinChallenge>();
  REQUIRE(challenge.key_share.has_value());
  auto proof = coop::protocol::encode(coop::protocol::Message{
      JoinProof{join_proof("relay-pass", challenge.nonce, keys.share(), *challenge.key_share)}});
  REQUIRE(proof.has_value());
  p = enet_packet_create(proof->data(), proof->size(), ENET_PACKET_FLAG_RELIABLE);
  REQUIRE(enet_peer_send(guest.peer, kChannelSession, p) == 0);
  REQUIRE(pump_until([&] { return server.session().player_count() == 1; }));
  CHECK(guest.find<Welcome>() == nullptr);  // it came sealed: not readable plain
  CHECK(relay_server.relay().stats().to_host > 0);
  CHECK(relay_server.relay().stats().to_guest > 0);

  // The host stops: the relay drops the code at once.
  link.stop();
  REQUIRE(pump_until([&] { return relay_server.relay().sessions() == 0; }));
}

TEST_CASE("relay loopback: a host's link holds a room name and a second host cannot take it (issue 261)") {
  EnetLife enet;
  RelayServer relay_server(0, 0x7F000001u, RelayConfig{});  // (127.0.0.1 only)
  REQUIRE(relay_server.start());
  const std::uint16_t relay_port = relay_server.port();
  REQUIRE(relay_port != 0);

  auto link_config = [&](std::string room) {
    RelayLinkConfig c;
    c.relay_host = "127.0.0.1";
    c.relay_port = relay_port;
    c.bind = 0x7F000001u;  // (127.0.0.1 only)
    c.server_port = 1;  // no game here: only the registration is tested
    c.room = std::move(room);
    return c;
  };
  std::string announced;
  RelayLinkConfig first_config = link_config(" Forest-Gang ");
  first_config.on_room = [&](const std::string& room) { announced = room; };
  RelayLink first(first_config);
  std::string why;
  REQUIRE(first.start(why));

  auto pump = [&] {
    first.service();
    relay_server.service(1);
    first.service();
  };
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (first.room().empty() && std::chrono::steady_clock::now() < deadline) pump();
  REQUIRE(first.room() == "Forest-Gang");
  CHECK(announced == "Forest-Gang");
  CHECK(!first.code().empty());
  CHECK(relay_server.relay().rooms() == 1);

  // A second host asking for the same room (in another case) is refused and keeps no room.
  RelayLink second(link_config("forest-GANG"));
  REQUIRE(second.start(why));
  for (int i = 0; i < 50 && relay_server.relay().stats().rooms_taken == 0; ++i) {
    second.service();
    pump();
    second.service();
  }
  CHECK(relay_server.relay().stats().rooms_taken >= 1);
  CHECK(second.room().empty());
  CHECK(relay_server.relay().sessions() == 1);

  // A guest finds the room by name.
  ENetSocket lookup_socket = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
  REQUIRE(lookup_socket != ENET_SOCKET_NULL);
  REQUIRE(bind_socket(lookup_socket, 0x7F000001u, 0) == 0);  // (127.0.0.1 only)
  enet_socket_set_option(lookup_socket, ENET_SOCKOPT_NONBLOCK, 1);
  CHECK(socket_lookup(lookup_socket, relay_port, lookup_room_message("lake-gang"), pump) == LookupResult::kUnknown);
  CHECK(socket_lookup(lookup_socket, relay_port, lookup_room_message("forest-gang"), pump) == LookupResult::kOk);
  enet_socket_destroy(lookup_socket);

  // A name that is not one stops the link before it starts.
  RelayLink bad(link_config("no spaces"));
  CHECK_FALSE(bad.start(why));
  CHECK(why.find("not a room name") != std::string::npos);

  // lookup_on_relay, as the game's Join page uses it: the room, the code, and a room shaped like a code that
  // falls back from the code. The relay serves on this thread between the tries.
  ENetAddress relay_at{};
  enet_address_set_host_ip(&relay_at, "127.0.0.1");
  relay_at.port = relay_port;
  std::atomic<bool> done{false};
  std::thread serve([&] {
    while (!done) {
      relay_server.service(5);
      first.service();
    }
  });
  auto parsed = parse_relay_join("FOREST-GANG@127.0.0.1:" + std::to_string(relay_port));
  REQUIRE(parsed.has_value());
  CHECK(lookup_on_relay(relay_at, *parsed, {}, 0x7F000001u) == LookupResult::kOk);
  parsed = parse_relay_join(show_code(first.code()) + "@127.0.0.1:" + std::to_string(relay_port));
  REQUIRE(parsed.has_value());
  CHECK(lookup_on_relay(relay_at, *parsed, {}, 0x7F000001u) == LookupResult::kOk);
  parsed = parse_relay_join("lakegang@127.0.0.1:" + std::to_string(relay_port));
  REQUIRE(parsed.has_value());
  CHECK(lookup_on_relay(relay_at, *parsed, {}, 0x7F000001u) == LookupResult::kUnknown);
  done = true;
  serve.join();

  first.stop();
  second.stop();
}

TEST_CASE("relay loopback: a game without the code never reaches the host") {
  EnetLife enet;
  ServerOptions options;
  options.port = 0;
  options.bind = 0x7F000001u;  // (127.0.0.1 only)
  options.session.join_password = "relay-pass";
  EnetServer server(options);
  REQUIRE(server.start());
  RelayServer relay_server(0, 0x7F000001u, RelayConfig{});  // (127.0.0.1 only)
  REQUIRE(relay_server.start());
  RelayLinkConfig link_config;
  link_config.relay_host = "127.0.0.1";
  link_config.relay_port = relay_server.port();
  link_config.bind = 0x7F000001u;  // (127.0.0.1 only)
  link_config.server_port = server.port();
  RelayLink link(link_config);
  std::string why;
  REQUIRE(link.start(why));

  Guest guest;
  guest.connect(relay_server.port());
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1500);
  while (std::chrono::steady_clock::now() < deadline) {
    server.service(0);
    link.service();
    relay_server.service(1);
    guest.pump();
  }
  CHECK_FALSE(link.code().empty());
  CHECK_FALSE(guest.connected);
  CHECK(link.flows() == 0);
  CHECK(relay_server.relay().stats().not_let_in > 0);
}

// --- The room list (kListRoom, kListRooms, kRoomList) ---
// (in a namespace of their own: coop::protocol's Message and encode are in sight here too)
namespace room_list_tests {

using coop::server::relay::decode;
using coop::server::relay::encode;
using coop::server::relay::Message;

namespace {

Message list_room_message(std::uint64_t token, bool listed, std::string host = "Saria", std::uint8_t players = 1,
                          std::uint8_t max = 4) {
  Message m;
  m.kind = Kind::kListRoom;
  m.token = token;
  m.listed = listed;
  m.entry.host = std::move(host);
  m.entry.players = players;
  m.entry.max_players = max;
  m.entry.version = 15;
  return m;
}

Message list_ask(std::uint8_t start) {
  Message m;
  m.kind = Kind::kListRooms;
  m.start = start;
  return m;
}

// A host on an address of its own (the relay takes 2 hosts an address) holding a room.
Endpoint host_at(int i) { return Endpoint{static_cast<std::uint32_t>(0x0A000000u + static_cast<std::uint32_t>(i)), 40000}; }

// The relay's page of the list from `start`, asked from `from`; nothing when it did not answer.
std::optional<Message> ask_list(Fixture& f, std::uint8_t start, Endpoint from = kGuest, std::uint64_t now = 0) {
  auto out = f.relay.received(from, encode(list_ask(start)), now);
  if (out.empty()) return std::nullopt;
  REQUIRE(out.size() == 1);
  CHECK(out[0].to == from);
  CHECK(out[0].bytes.size() <= kMaxPayloadBytes);
  return decoded(out[0]);
}

}  // namespace

TEST_CASE("relay wire: the room list's messages go through encode and decode, the ask padded") {
  Message listed = list_room_message(77, true, "Saria", 2, 4);
  auto back = decode(encode(listed));
  REQUIRE(back.has_value());
  CHECK(back->kind == Kind::kListRoom);
  CHECK(back->token == 77);
  CHECK(back->listed);
  CHECK(back->entry.host == "Saria");
  CHECK(back->entry.players == 2);
  CHECK(back->entry.max_players == 4);
  CHECK(back->entry.version == 15);
  back = decode(encode(list_room_message(77, false, "")));   // (off the list: no name needed)
  REQUIRE(back.has_value());
  CHECK_FALSE(back->listed);
  // A listed room with no name, or a control character in it, is not a message.
  CHECK_FALSE(decode(encode(list_room_message(77, true, ""))).has_value());
  CHECK_FALSE(decode(encode(list_room_message(77, true, std::string("Sa\nria")))).has_value());

  // The ask is padded with zeros to kListRequestBytes; shorter or with other bytes it is not one.
  std::vector<std::uint8_t> ask = encode(list_ask(22));
  CHECK(ask.size() == kListRequestBytes);
  back = decode(ask);
  REQUIRE(back.has_value());
  CHECK(back->kind == Kind::kListRooms);
  CHECK(back->start == 22);
  std::vector<std::uint8_t> shorter(ask.begin(), ask.end() - 1);
  CHECK_FALSE(decode(shorter).has_value());
  ask[300] = 1;
  CHECK_FALSE(decode(ask).has_value());

  Message page;
  page.kind = Kind::kRoomList;
  page.total = 3;
  page.start = 1;
  page.rooms = {RoomEntry{"Forest-Gang", "Saria", 2, 4, 15, true}, RoomEntry{"lake_gang", "Ruto", 1, 16, 15, true}};
  back = decode(encode(page));
  REQUIRE(back.has_value());
  CHECK(back->kind == Kind::kRoomList);
  CHECK(back->total == 3);
  CHECK(back->start == 1);
  CHECK(back->rooms == page.rooms);
  page.total = 2;   // (start 1 + 2 rooms is past a total of 2)
  CHECK_FALSE(decode(encode(page)).has_value());
  page.total = 3;
  page.rooms[0].room = "no spaces";
  CHECK_FALSE(decode(encode(page)).has_value());
}

TEST_CASE("relay wire: a host name as the list takes it") {
  CHECK(listable_host_name("Saria"));
  CHECK(listable_host_name("S\xc3\xa1ria"));   // (UTF-8 letters)
  CHECK_FALSE(listable_host_name(""));
  CHECK_FALSE(listable_host_name(std::string(kMaxHostNameBytes + 1, 'a')));
  CHECK_FALSE(listable_host_name("a\tb"));
  CHECK(listing_name("Sa\nria") == "Saria");
  CHECK(listing_name("") == "Host");
  CHECK(listing_name("\x01\x02") == "Host");
  // Cut to kMaxHostNameBytes before a UTF-8 letter's start, never in the middle of one.
  const std::string long_name = std::string(31, 'a') + "\xc3\xa1";
  CHECK(listing_name(long_name) == std::string(31, 'a'));
  CHECK(listable_host_name(listing_name(long_name)));
}

TEST_CASE("relay: a listed room is on the list newest first, never with a password, and leaves it with its host") {
  Fixture f;
  // Nothing listed yet: an empty list.
  auto page = ask_list(f, 0);
  REQUIRE(page.has_value());
  CHECK(page->total == 0);
  CHECK(page->rooms.empty());

  REQUIRE(f.register_room(1, "Forest-Gang", host_at(1)).kind == Kind::kRegisteredName);
  REQUIRE(f.register_room(2, "lake_gang", host_at(2)).kind == Kind::kRegisteredName);
  REQUIRE(f.register_room(3, "quiet-room", host_at(3)).kind == Kind::kRegisteredName);
  CHECK_FALSE(f.register_host(4, host_at(4)).empty());
  CHECK(f.relay.received(host_at(1), encode(list_room_message(1, true, "Saria", 2, 4)), 10).empty());
  CHECK(f.relay.received(host_at(2), encode(list_room_message(2, true, "Ruto", 1, 16)), 20).empty());
  // A host with a join code only is not listed: the list is for room names.
  CHECK(f.relay.received(host_at(4), encode(list_room_message(4, true, "Mido")), 30).empty());
  CHECK(f.relay.listed() == 2);

  page = ask_list(f, 0, kGuest, 40);
  REQUIRE(page.has_value());
  CHECK(page->total == 2);
  CHECK(page->start == 0);
  REQUIRE(page->rooms.size() == 2);
  CHECK(page->rooms[0] == RoomEntry{"lake_gang", "Ruto", 1, 16, 15, true});   // (the newest first)
  CHECK(page->rooms[1] == RoomEntry{"Forest-Gang", "Saria", 2, 4, 15, true});

  // A new listing with other numbers keeps the room's place; a host that unlists it takes it off.
  CHECK(f.relay.received(host_at(1), encode(list_room_message(1, true, "Saria", 3, 4)), 50).empty());
  page = ask_list(f, 0, kGuest, 60);
  REQUIRE(page.has_value());
  REQUIRE(page->rooms.size() == 2);
  CHECK(page->rooms[1].players == 3);
  CHECK(f.relay.received(host_at(1), encode(list_room_message(1, false, "")), 70).empty());
  page = ask_list(f, 0, kGuest, 80);
  REQUIRE(page.has_value());
  CHECK(page->total == 1);
  CHECK(page->rooms[0].room == "lake_gang");

  // Its host's BYE takes a room off the list, and so does a host that went quiet.
  Message bye;
  bye.kind = Kind::kBye;
  bye.token = 2;
  f.relay.received(host_at(2), encode(bye), 90);
  CHECK(f.relay.listed() == 0);
  CHECK(f.relay.received(host_at(3), encode(list_room_message(3, true, "Malon")), 100).empty());
  CHECK(f.relay.listed() == 1);
  f.relay.tick(100 + RelayConfig{}.session_timeout_ms + 1);
  CHECK(f.relay.listed() == 0);
  page = ask_list(f, 0, kGuest, 100 + RelayConfig{}.session_timeout_ms + 2);
  REQUIRE(page.has_value());
  CHECK(page->total == 0);

  // A listing for a host the relay does not know (it restarted) is refused, so the link registers again.
  auto out = f.relay.received(host_at(9), encode(list_room_message(99, true)), 200'000);
  REQUIRE(out.size() == 1);
  CHECK(decoded(out[0]).kind == Kind::kRefused);
  CHECK(decoded(out[0]).status == static_cast<std::uint8_t>(Refusal::kUnknownSession));
}

TEST_CASE("relay: the list comes in pages under a datagram, at most 50 rooms, and asks are limited per address") {
  Fixture f;
  for (int i = 0; i < 60; ++i) {
    const std::string room = "room-" + std::to_string(i) + std::string(24 - 5 - std::to_string(i).size(), 'x');
    REQUIRE(room.size() == kMaxRoomLength);
    REQUIRE(f.register_room(static_cast<std::uint64_t>(100 + i), room, host_at(i)).kind == Kind::kRegisteredName);
    const std::string host = std::string(kMaxHostNameBytes - 2, 'h') + (i < 10 ? "0" : "") + std::to_string(i);
    CHECK(f.relay.received(host_at(i), encode(list_room_message(static_cast<std::uint64_t>(100 + i), true, host)),
                           static_cast<std::uint64_t>(i))
              .empty());
  }
  CHECK(f.relay.listed() == 60);
  std::vector<RoomEntry> all;
  int pages = 0;
  while (true) {
    auto page = ask_list(f, static_cast<std::uint8_t>(all.size()), kGuest, 100);
    REQUIRE(page.has_value());
    CHECK(page->total == kMaxListedRooms);
    CHECK(page->start == all.size());
    if (page->rooms.empty()) break;
    all.insert(all.end(), page->rooms.begin(), page->rooms.end());
    ++pages;
    if (all.size() >= page->total) break;
  }
  CHECK(pages >= 3);   // (about 22 long entries a page)
  REQUIRE(all.size() == kMaxListedRooms);
  CHECK(all.front().room.rfind("room-59", 0) == 0);   // (the newest 50: 59 down to 10)
  CHECK(all.back().room.rfind("room-10", 0) == 0);
  // A start past the end: an empty page with the total.
  auto past = ask_list(f, 200, Endpoint{0x0300000Au, 1}, 100);
  REQUIRE(past.has_value());
  CHECK(past->rooms.empty());
  CHECK(past->total == kMaxListedRooms);

  // 30 asks a minute from one address; the next is not answered until the minute is over.
  const Endpoint asker{0x0400000Au, 2};
  for (std::uint32_t i = 0; i < RelayConfig{}.lists_per_window; ++i) CHECK(ask_list(f, 0, asker, 1000).has_value());
  CHECK_FALSE(ask_list(f, 0, asker, 1000).has_value());
  CHECK(f.relay.stats().lists_limited == 1);
  CHECK(ask_list(f, 0, Endpoint{0x0500000Au, 2}, 1000).has_value());   // (another address is not held)
  CHECK(ask_list(f, 0, asker, 1000 + RelayConfig{}.list_window_ms).has_value());

  // An ask without its padding gets nothing: an answer must never be much more than what was sent.
  std::vector<std::uint8_t> bare = encode(list_ask(0));
  bare.resize(kMagic.size() + 2);
  CHECK(f.relay.received(Endpoint{0x0600000Au, 3}, bare, 2000).empty());
}

TEST_CASE("relay: one address sends LIST_ROOM 30 times a minute and puts 6 rooms on the list in ten minutes") {
  Fixture f;
  REQUIRE(f.register_room(1, "Forest-Gang", host_at(1)).kind == Kind::kRegisteredName);
  const std::uint64_t minute = RelayConfig{}.list_window_ms;

  // 30 LIST_ROOM a minute from one address are taken; the next is not, until the minute is over.
  for (std::uint32_t i = 0; i < RelayConfig{}.listings_per_window; ++i)
    CHECK(f.relay.received(host_at(1), encode(list_room_message(1, true, "Saria", 1, 4)), 1000).empty());
  CHECK(f.relay.listed() == 1);
  CHECK(f.relay.received(host_at(1), encode(list_room_message(1, true, "Saria", 2, 4)), 1000).empty());
  CHECK(f.relay.stats().listings_limited == 1);
  auto page = ask_list(f, 0, kGuest, 1000);
  REQUIRE(page.has_value());
  REQUIRE(page->rooms.size() == 1);
  CHECK(page->rooms[0].players == 1);   // (the 31st not taken)
  CHECK(f.relay.received(host_at(1), encode(list_room_message(1, true, "Saria", 2, 4)), 1000 + minute).empty());
  page = ask_list(f, 0, kGuest, 1000 + minute);
  REQUIRE(page.has_value());
  REQUIRE(page->rooms.size() == 1);
  CHECK(page->rooms[0].players == 2);

  // Over the limit, a listing from a token the relay does not know gets no refusal either.
  const Endpoint forged{0x0700000Au, 5};
  for (std::uint32_t i = 0; i < RelayConfig{}.listings_per_window; ++i)
    CHECK(f.relay.received(forged, encode(list_room_message(99, true)), 2000).size() == 1);
  CHECK(f.relay.received(forged, encode(list_room_message(99, true)), 2000).empty());

  // Rooms put on the list: 6 from one address in ten minutes, each one taken off and listed again counted. The 7th
  // stays off the list until the window is over; a host on another address is not held.
  REQUIRE(f.register_room(2, "lake_gang", host_at(2)).kind == Kind::kRegisteredName);
  REQUIRE(f.register_room(3, "quiet-room", host_at(3)).kind == Kind::kRegisteredName);
  const std::uint64_t start = 10 * minute;
  for (std::uint32_t i = 0; i < RelayConfig{}.new_listings_per_window; ++i) {
    CHECK(f.relay.received(host_at(2), encode(list_room_message(2, true, "Ruto")), start).empty());
    CHECK(f.relay.listed() == 2);
    CHECK(f.relay.received(host_at(2), encode(list_room_message(2, false, "")), start).empty());
    CHECK(f.relay.listed() == 1);
  }
  const std::uint64_t limited = f.relay.stats().listings_limited;
  CHECK(f.relay.received(host_at(2), encode(list_room_message(2, true, "Ruto")), start).empty());
  CHECK(f.relay.listed() == 1);
  CHECK(f.relay.stats().listings_limited == limited + 1);
  CHECK(f.relay.received(host_at(3), encode(list_room_message(3, true, "Malon")), start).empty());
  CHECK(f.relay.listed() == 2);
  const std::uint64_t later = start + RelayConfig{}.window_ms;
  CHECK(f.relay.received(host_at(2), encode(list_room_message(2, true, "Ruto")), later).empty());
  CHECK(f.relay.listed() == 3);

  // The relay's tick drops the counts whose window is over: the same address starts again from none.
  f.relay.tick(later + RelayConfig{}.window_ms);
  CHECK(f.relay.received(forged, encode(list_room_message(99, true)), later + RelayConfig{}.window_ms).size() == 1);
}

TEST_CASE("relay loopback: a host's link lists its room, the game's list_rooms_on_relay reads it, a link without listing is not on it") {
  EnetLife enet;
  RelayServer relay_server(0, 0x7F000001u, RelayConfig{});  // (127.0.0.1 only)
  REQUIRE(relay_server.start());
  const std::uint16_t relay_port = relay_server.port();

  auto link_config = [&](std::string room) {
    RelayLinkConfig c;
    c.relay_host = "127.0.0.1";
    c.relay_port = relay_port;
    c.bind = 0x7F000001u;  // (127.0.0.1 only)
    c.server_port = 1;  // no game here: only the room and its listing are tested
    c.room = std::move(room);
    return c;
  };
  std::atomic<int> players{1};
  RelayLinkConfig listed_config = link_config("Forest-Gang");
  listed_config.listing = [&]() -> std::optional<RoomEntry> {
    RoomEntry e;
    e.host = "Saria\x07";   // (a control character: dropped before it goes out)
    e.players = static_cast<std::uint8_t>(players.load());
    e.max_players = 4;
    e.version = 15;
    return e;
  };
  listed_config.tag = [] { return std::string("Randomizer KOKIRI (keysanity)"); };   // (row 281)
  RelayLink listed(listed_config);
  RelayLink unlisted(link_config("lake_gang"));
  std::string why;
  REQUIRE(listed.start(why));
  REQUIRE(unlisted.start(why));
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while ((listed.room().empty() || unlisted.room().empty() || relay_server.relay().listed() == 0) &&
         std::chrono::steady_clock::now() < deadline) {
    listed.service();
    unlisted.service();
    relay_server.service(1);
  }
  REQUIRE(relay_server.relay().rooms() == 2);
  REQUIRE(relay_server.relay().listed() == 1);

  ENetAddress relay_at{};
  enet_address_set_host_ip(&relay_at, "127.0.0.1");
  relay_at.port = relay_port;
  std::atomic<bool> done{false};
  std::thread serve([&] {
    while (!done) {
      relay_server.service(5);
      listed.service();
      unlisted.service();
    }
  });
  const auto list = list_rooms_on_relay(relay_at, {}, false, 0x7F000001u, true);
  done = true;
  serve.join();
  REQUIRE(list.has_value());
  CHECK(list->total == 1);
  REQUIRE(list->rooms.size() == 1);
  CHECK(list->rooms[0] == RoomEntry{"Forest-Gang", "Saria", 1, 4, 15, true});
  // Its tag came with the listing (row 281: what world it plays), the unlisted room has none.
  CHECK(list->tags_answered);
  REQUIRE(list->tags.size() == 1);
  CHECK(list->tags[0] == coop::server::relay::RoomTag{"Forest-Gang", "Randomizer KOKIRI (keysanity)"});

  // Its host stops: off the list at once.
  listed.stop();
  for (int i = 0; i < 50 && relay_server.relay().listed() != 0; ++i) relay_server.service(2);
  CHECK(relay_server.relay().listed() == 0);
  unlisted.stop();

  // No relay there: nothing.
  ENetAddress nobody{};
  enet_address_set_host_ip(&nobody, "127.0.0.1");
  nobody.port = 1;
  const auto started = std::chrono::steady_clock::now();
  std::atomic<int> asked{0};
  CHECK_FALSE(list_rooms_on_relay(nobody, [&] { return ++asked > 20; }, false, 0x7F000001u).has_value());   // (stopped early)
  CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(3));
}

TEST_CASE("--list-rooms: strangers' names as JSON strings: plain ASCII, nothing breaks out of the quotes") {
  using coop::server::relay::json_string;
  CHECK(json_string("Forest-Gang") == "\"Forest-Gang\"");
  CHECK(json_string("a\"b\\c") == "\"a\\\"b\\\\c\"");
  CHECK(json_string(std::string("x\x01\n\x7F" "y\0z", 7)) == "\"x\\u0001\\u000a\\u007fy\\u0000z\"");
  CHECK(json_string("\xD7\xA9") == "\"\\u05e9\"");                     // (right-to-left)
  CHECK(json_string("\xE2\x80\xAE") == "\"\\u202e\"");                 // (a direction mark: the launcher drops it)
  CHECK(json_string("\xF0\x9F\x8D\x84") == "\"\\ud83c\\udf44\"");
  // No UTF-8: a lone byte, a cut letter, one written too long, a half of a pair, past the last character.
  CHECK(json_string("\xFF" "a") == "\"\\ufffda\"");
  CHECK(json_string("a\xE2\x80") == "\"a\\ufffd\\ufffd\"");
  CHECK(json_string("\xC0\xAF") == "\"\\ufffd\\ufffd\"");
  CHECK(json_string("\xED\xA0\x80") == "\"\\ufffd\\ufffd\\ufffd\"");
  CHECK(json_string("\xF4\x90\x80\x80") == "\"\\ufffd\\ufffd\\ufffd\\ufffd\"");
}

TEST_CASE("--list-rooms: the list's order, what can be joined, and a public game's join line needs no typed password") {
  namespace p = coop::protocol;
  using coop::server::relay::RoomList;
  using coop::server::relay::RoomProof;
  using coop::server::relay::rooms_json;
  const std::string relay = "relay.example.net:27530";
  const std::uint16_t mine = p::kProtocolVersion;
  const auto listed = [](std::string room, std::string host, int players, int max, int version) {
    return RoomEntry{std::move(room), std::move(host), static_cast<std::uint8_t>(players), static_cast<std::uint8_t>(max),
                     static_cast<std::uint16_t>(version), true};
  };
  CHECK(rooms_json(RoomList{}, relay, mine, 1000) ==
        "{\"list\":1,\"relay\":\"relay.example.net:27530\",\"protocol\":" + std::to_string(mine) + ",\"rooms\":[]}");

  const p::OfficialSeed seed{1, 2, 3};
  const std::uint16_t open = p::public_listing_version();
  const std::uint16_t hard = p::with_listed_difficulty(open, {false, p::DifficultyPreset::hard, {}});
  RoomList list;
  list.rooms = {listed("private-1", "Mido", 1, 4, mine), listed("Old-Open", "Ruto", 1, 4, p::kPublicListingBit | (mine - 1)),
                listed("full-one", "Darunia", 4, 4, open), listed("new-one", "Nabooru", 1, 4, p::kPublicListingBit | (mine + 1)),
                listed("bad name", "x", 1, 4, open), listed("Forest-Gang", "Saria", 2, 4, hard), listed("official", "Squadala", 0, 16, open)};
  const auto proof = p::official_sign(seed, relay, "official", open, 1000);
  list.proofs = {RoomProof{"Official", proof.time_s, proof.signature},
                 RoomProof{"forest-gang", proof.time_s, proof.signature}};   // (another room's proof is none)
  list.tags = {coop::server::relay::RoomTag{"forest-gang", "Randomizer KOKIRI (keys)"}};
  const std::string json = rooms_json(list, relay, mine, 1010, p::official_public_key(seed));
  const auto at = [&](const std::string& text) { return json.find(text); };
  CHECK(at("\"room\":\"official\"") < at("\"room\":\"Old-Open\""));
  CHECK(at("\"room\":\"Old-Open\"") < at("\"room\":\"Forest-Gang\""));
  CHECK(at("\"room\":\"Forest-Gang\"") < at("\"room\":\"private-1\""));
  CHECK(at("bad name") == std::string::npos);
  CHECK(at("\"official\":true") == json.rfind("\"official\":true"));
  const std::string v = std::to_string(mine);
  CHECK(at("{\"room\":\"Forest-Gang\",\"host\":\"Saria\",\"players\":2,\"max\":4,\"public\":true,\"official\":false,\"protocol\":" + v +
           ",\"version\":\"same\",\"joinable\":true,\"difficulty\":\"hard\",\"scaled\":false,\"world\":\"Randomizer KOKIRI (keys)\","
           "\"join\":\"Forest-Gang@relay.example.net:27530 squadala-public-game:forest-gang\"}") != std::string::npos);
  CHECK(at("\"room\":\"Old-Open\",\"host\":\"Ruto\",\"players\":1,\"max\":4,\"public\":true,\"official\":false,\"protocol\":" +
           std::to_string(mine - 1) + ",\"version\":\"older\",\"joinable\":false") != std::string::npos);
  CHECK(at("\"protocol\":" + std::to_string(mine + 1) + ",\"version\":\"newer\",\"joinable\":false") != std::string::npos);
  CHECK(at("\"players\":4,\"max\":4,\"public\":true,\"official\":false,\"protocol\":" + v + ",\"version\":\"same\",\"joinable\":false") !=
        std::string::npos);
  CHECK(at("\"join\":\"private-1@relay.example.net:27530\"}") != std::string::npos);   // (its host gives the password)
  // The same proof through another relay, or too old, marks nothing.
  CHECK(rooms_json(list, "other.example.net:27530", mine, 1010, p::official_public_key(seed)).find("\"official\":true") == std::string::npos);
  CHECK(rooms_json(list, relay, mine, 1000 + p::kOfficialProofMaxAgeS + 1, p::official_public_key(seed)).find("\"official\":true") ==
        std::string::npos);
  // A relay that lists more than any: cut.
  RoomList many;
  for (int i = 0; i < 250; ++i) many.rooms.push_back(listed("room-" + std::to_string(i), "h", 1, 4, open));
  const std::string cut = rooms_json(many, relay, mine, 1000);
  CHECK(cut.find("\"room-99\"") != std::string::npos);
  CHECK(cut.find("\"room-100\"") == std::string::npos);
}

TEST_CASE("--list-rooms loopback: a relay on this PC answers, a silent one and a wrong address say why") {
  using coop::server::relay::list_rooms_answer;
  EnetLife enet;
  RelayServer relay_server(0, 0x7F000001u, RelayConfig{});  // (127.0.0.1 only)
  REQUIRE(relay_server.start());
  RelayLinkConfig c;
  c.relay_host = "127.0.0.1";
  c.relay_port = relay_server.port();
  c.bind = 0x7F000001u;
  c.server_port = 1;
  c.room = "Forest-Gang";
  c.listing = []() -> std::optional<RoomEntry> {
    return RoomEntry{"", "Sa\"ria \xD7\xA9", 1, 4, coop::protocol::public_listing_version(), true};
  };
  RelayLink link(c);
  std::string why;
  REQUIRE(link.start(why));
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (relay_server.relay().listed() == 0 && std::chrono::steady_clock::now() < deadline) {
    link.service();
    relay_server.service(1);
  }
  REQUIRE(relay_server.relay().listed() == 1);
  std::atomic<bool> done{false};
  std::thread serve([&] {
    while (!done) {
      relay_server.service(5);
      link.service();
    }
  });
  const std::string at = "127.0.0.1:" + std::to_string(relay_server.port());
  const auto answer = list_rooms_answer(at, 0x7F000001u);
  done = true;
  serve.join();
  CHECK(answer.exit == 0);
  CHECK(answer.why.empty());
  CHECK(answer.out.find("\"room\":\"Forest-Gang\",\"host\":\"Sa\\\"ria \\u05e9\",\"players\":1,\"max\":4,\"public\":true") != std::string::npos);
  CHECK(answer.out.find("\"joinable\":true") != std::string::npos);
  CHECK(answer.out.find("\"join\":\"Forest-Gang@" + at + " squadala-public-game:forest-gang\"") != std::string::npos);

  // (nothing serves the relay's socket now: silent; the limit ends the ask)
  const auto started = std::chrono::steady_clock::now();
  const auto silent = list_rooms_answer(at, 0x7F000001u, 400);
  CHECK(std::chrono::steady_clock::now() - started < std::chrono::seconds(2));
  CHECK(silent.exit == coop::server::relay::kListRoomsNoAnswer);
  CHECK(silent.out.empty());
  CHECK(silent.why.find("no answer") != std::string::npos);
  for (const char* bad : {"", "a b", "relay.example.net:0", "relay.example.net:x", "x@y"}) {
    CHECK(list_rooms_answer(bad, 0x7F000001u).exit == coop::server::relay::kListRoomsBadRelay);
  }
}

}  // namespace room_list_tests

// Public games (HostServiceConfig::public_game, docs/play-online.md "Public games").
namespace {
bool join_with(Guest& guest, const std::string& password, const std::function<void()>& pump,
               const std::function<bool()>& joined) {
  Hello hello;
  hello.build_id = "relay test";
  hello.game_build_id = "e0f3ccfaf50065ae";
  hello.game_version = "1.1.1";
  hello.nickname = "Saria";
  const KeyPair keys = KeyPair::generate();
  hello.key_share = keys.share();
  auto bytes = coop::protocol::encode(coop::protocol::Message{hello});
  REQUIRE(bytes.has_value());
  ENetPacket* p = enet_packet_create(bytes->data(), bytes->size(), ENET_PACKET_FLAG_RELIABLE);
  REQUIRE(enet_peer_send(guest.peer, kChannelSession, p) == 0);
  const auto until = [&](const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (std::chrono::steady_clock::now() < deadline) {
      pump();
      if (done()) return true;
    }
    return false;
  };
  REQUIRE(until([&] { return guest.find<JoinChallenge>() != nullptr; }));
  const JoinChallenge challenge = *guest.find<JoinChallenge>();
  REQUIRE(challenge.key_share.has_value());
  auto proof = coop::protocol::encode(coop::protocol::Message{
      JoinProof{join_proof(password, challenge.nonce, keys.share(), *challenge.key_share)}});
  REQUIRE(proof.has_value());
  p = enet_packet_create(proof->data(), proof->size(), ENET_PACKET_FLAG_RELIABLE);
  REQUIRE(enet_peer_send(guest.peer, kChannelSession, p) == 0);
  return until(joined);
}
}  // namespace

TEST_CASE("public game: the password comes from the room, a private game cannot use one of that shape") {
  using coop::protocol::is_public_join_password;
  using coop::protocol::public_join_password;
  CHECK(public_join_password("Forest-4821") == public_join_password("forest-4821"));
  CHECK(public_join_password("forest-4821") != public_join_password("forest-4822"));
  CHECK(is_public_join_password(public_join_password("lake")));
  CHECK(is_public_join_password("Squadala-Public-Game:x"));
  CHECK_FALSE(is_public_join_password("squadala-public-game"));
  CHECK_FALSE(is_public_join_password("my-friends-pass"));
  CHECK(coop::protocol::public_listing_version() == (0x8000 | coop::protocol::kProtocolVersion));

  EnetLife enet;
  {
    // A public game needs the relay and a room name.
    HostServiceConfig c;
    c.port = 0;
    c.public_game = true;
    c.relay_room = "forest-4821";
    HostService s(c);
    std::string error;
    CHECK_FALSE(s.start(error));
    CHECK(s.status().problem == HostProblem::kRelay);
  }
  {
    // A private game with a password of the public shape is refused (a public secret never opens a private room).
    HostServiceConfig c;
    c.port = 0;
    c.session.join_password = public_join_password("forest-4821");
    HostService s(c);
    std::string error;
    CHECK_FALSE(s.start(error));
    CHECK(s.status().problem == HostProblem::kNoPassword);
  }
  {
    // ... nor can a private host change to one while hosting.
    HostServiceConfig c;
    c.port = 0;
    c.bind = 0x7F000001u;
    c.session.join_password = "friends-only";
    HostService s(c);
    std::string error;
    REQUIRE(s.start(error));
    CHECK_FALSE(s.set_join_password(public_join_password("forest-4821"), error));
    CHECK(s.set_join_password("friends-only-2", error));
    s.stop();
  }
}

TEST_CASE("public game: listed with the public bit, relay only, a guest joins with the room's password, never another") {
  EnetLife enet;
  RelayServer relay_server(0, 0x7F000001u, RelayConfig{});  // (127.0.0.1 only)
  REQUIRE(relay_server.start());
  const std::uint16_t relay_port = relay_server.port();

  HostServiceConfig c;
  c.port = 0;
  c.public_game = true;
  c.relay_via = "127.0.0.1:" + std::to_string(relay_port);
  c.relay_room = "Forest-4821";
  c.session.join_password = "ignored";  // a public game's password is the room's
  c.helper_bind = 0x7F000001u;          // (the relay link on 127.0.0.1 only)
  c.upnp = true;                        // all forced off: relay only
  c.invite = true;
  c.session.same_network_open = true;
  c.session.difficulty.auto_scale = false;  // the lobby's difficulty, picked as it was made: on the list
  c.session.difficulty.preset = coop::protocol::DifficultyPreset::hard;
  HostService host(c);
  std::string error;
  REQUIRE(host.start(error));
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while ((host.status().relay_room.empty() || relay_server.relay().listed() == 0) &&
         std::chrono::steady_clock::now() < deadline) {
    host.service(0);
    relay_server.service(1);
  }
  REQUIRE(relay_server.relay().listed() == 1);
  CHECK_FALSE(host.status().upnp_open);
  CHECK(host.status().invite.empty());

  ENetAddress relay_at{};
  enet_address_set_host_ip(&relay_at, "127.0.0.1");
  relay_at.port = relay_port;
  std::atomic<bool> done{false};
  std::thread serve([&] {
    while (!done) {
      relay_server.service(5);
      host.service(0);
    }
  });
  const auto list = list_rooms_on_relay(relay_at, {}, false, 0x7F000001u);
  done = true;
  serve.join();
  REQUIRE(list.has_value());
  REQUIRE(list->rooms.size() == 1);
  CHECK(list->rooms[0].room == "Forest-4821");
  CHECK(list->rooms[0].host == "Forest-4821");  // the room's name: nothing of the host's PC
  // (the public bit and the lobby's difficulty ride the version the relay repeats; the protocol is its low byte)
  CHECK(list->rooms[0].version == coop::protocol::with_listed_difficulty(coop::protocol::public_listing_version(),
                                                                         c.session.difficulty));
  CHECK(coop::protocol::listing_protocol(list->rooms[0].version) == coop::protocol::kProtocolVersion);
  CHECK(coop::protocol::listing_difficulty(list->rooms[0].version) == coop::protocol::ListedDifficulty::hard);

  // The game port is on 127.0.0.1 only (the relay's link reaches it there); a guest on this PC stands in for the
  // relay's flow. The wrong password (a private one) is refused, the room's opens it.
  auto pump = [&] {
    host.service(0);
    relay_server.service(0);
  };
  Guest wrong;
  wrong.connect(host.port());
  for (int i = 0; i < 200 && !wrong.connected; ++i) {
    pump();
    wrong.pump();
  }
  REQUIRE(wrong.connected);
  CHECK_FALSE(join_with(wrong, "ignored", [&] { pump(); wrong.pump(); },
                        [&] { return host.session()->player_count() == 1; }));
  Guest right;
  right.connect(host.port());
  for (int i = 0; i < 200 && !right.connected; ++i) {
    pump();
    right.pump();
  }
  REQUIRE(right.connected);
  CHECK(join_with(right, coop::protocol::public_join_password("forest-4821"), [&] { pump(); right.pump(); },
                  [&] { return host.session()->player_count() == 1; }));
  // (fix-public-join-guard-0144) A stranger with the room's public password is held for the host's answer: the first
  // player in (the host) asks about them and they are no player until it says yes.
  Guest stranger;
  stranger.connect(host.port());
  for (int i = 0; i < 200 && !stranger.connected; ++i) {
    pump();
    stranger.pump();
  }
  REQUIRE(stranger.connected);
  CHECK_FALSE(join_with(stranger, coop::protocol::public_join_password("forest-4821"),
                        [&] { pump(); stranger.pump(); right.pump(); },
                        [&] { return host.session()->player_count() == 2; }));
  host.stop();
}

TEST_CASE("same network open: closed when the game is also open online (a relay), kept for this network alone") {
  EnetLife enet;
  RelayServer relay_server(0, 0x7F000001u, RelayConfig{});
  REQUIRE(relay_server.start());
  for (int online = 0; online < 2; ++online) {
    std::vector<std::string> said;
    HostServiceConfig c;
    c.port = 0;
    c.bind = 0x7F000001u;
    c.helper_bind = 0x7F000001u;
    c.session.join_password = "friends-only";
    c.session.same_network_open = true;
    if (online) c.relay_via = "127.0.0.1:" + std::to_string(relay_server.port());
    c.log = [&](const std::string& line) { said.push_back(line); };
    HostService host(c);
    std::string error;
    REQUIRE(host.start(error));
    const auto has = [&](const std::string& start) {
      return std::any_of(said.begin(), said.end(), [&](const std::string& l) { return l.rfind(start, 0) == 0; });
    };
    CHECK(has("players from a private address (this network) join without the join password") == !online);
    CHECK(has("players on this network need the join password too") == (online == 1));
    host.stop();
  }
}

TEST_CASE("public game: new joiners wait for the host by default, open joins and a dedicated server let them in") {
  EnetLife enet;
  RelayServer relay_server(0, 0x7F000001u, RelayConfig{});
  REQUIRE(relay_server.start());
  for (int kind = 0; kind < 3; ++kind) {   // 0 the default, 1 public_open_joins, 2 dedicated
    std::vector<std::string> said;
    HostServiceConfig c;
    c.port = 0;
    c.public_game = true;
    c.relay_via = "127.0.0.1:" + std::to_string(relay_server.port());
    c.relay_room = "lake-1234";
    c.helper_bind = 0x7F000001u;
    c.public_open_joins = kind == 1;
    c.session.dedicated = kind == 2;
    c.log = [&](const std::string& line) { said.push_back(line); };
    HostService host(c);
    std::string error;
    REQUIRE(host.start(error));
    const bool asks = std::find(said.begin(), said.end(),
                                "each new player waits until the host lets them in (/allow or /deny)") != said.end();
    CHECK(asks == (kind == 0));
    host.stop();
  }
}

// (a named namespace with using-declarations, as room_list_tests: the using-directive for coop::protocol in an
// earlier unnamed namespace makes Message, encode and decode ambiguous here under clang)
namespace room_proof_tests {

using coop::server::relay::decode;
using coop::server::relay::encode;
using coop::server::relay::Message;
// (the room list tests' helpers, used by the proof test below)
using room_list_tests::ask_list;
using room_list_tests::host_at;
using room_list_tests::list_room_message;

namespace {

Message proof_message(std::uint64_t token, std::uint64_t time_s, std::uint8_t fill) {
  Message m;
  m.kind = Kind::kRoomProof;
  m.token = token;
  m.proof.time_s = time_s;
  m.proof.signature.fill(fill);
  return m;
}

std::optional<Message> ask_proofs(Fixture& f, Endpoint from = kGuest, std::uint64_t now = 0) {
  Message ask;
  ask.kind = Kind::kListProofs;
  auto out = f.relay.received(from, encode(ask), now);
  if (out.empty()) return std::nullopt;
  REQUIRE(out.size() == 1);
  CHECK(out[0].to == from);
  CHECK(out[0].bytes.size() <= kMaxPayloadBytes);
  return decoded(out[0]);
}

}  // namespace

TEST_CASE("relay wire: a room's proof and the proofs' ask and answer go through encode and decode") {
  auto back = decode(encode(proof_message(77, 1'795'000'000, 0xab)));
  REQUIRE(back.has_value());
  CHECK(back->kind == Kind::kRoomProof);
  CHECK(back->token == 77);
  CHECK(back->proof.time_s == 1'795'000'000);
  CHECK(back->proof.signature[63] == 0xab);
  std::vector<std::uint8_t> cut = encode(proof_message(77, 1, 1));
  cut.pop_back();
  CHECK_FALSE(decode(cut).has_value());   // (a signature byte short)

  Message ask;
  ask.kind = Kind::kListProofs;
  std::vector<std::uint8_t> bytes = encode(ask);
  CHECK(bytes.size() == kListRequestBytes);   // (padded as the list's ask: the answer is never much bigger)
  REQUIRE(decode(bytes).has_value());
  CHECK(decode(bytes)->kind == Kind::kListProofs);
  bytes[200] = 1;
  CHECK_FALSE(decode(bytes).has_value());

  Message answer;
  answer.kind = Kind::kRoomProofs;
  RoomProof p;
  p.room = "squadala";
  p.time_s = 5;
  p.signature.fill(7);
  answer.proofs = {p};
  back = decode(encode(answer));
  REQUIRE(back.has_value());
  CHECK(back->proofs == answer.proofs);
  answer.proofs[0].room = "no spaces";
  CHECK_FALSE(decode(encode(answer)).has_value());
}

TEST_CASE("relay: a listed room's proof is kept and passed on as given, none for unlisted rooms or join codes") {
  Fixture f;
  REQUIRE(f.register_room(1, "squadala", host_at(1)).kind == Kind::kRegisteredName);
  REQUIRE(f.register_room(2, "forest-4821", host_at(2)).kind == Kind::kRegisteredName);
  CHECK_FALSE(f.register_host(3, host_at(3)).empty());
  // Nothing listed: no proofs.
  auto page = ask_proofs(f);
  REQUIRE(page.has_value());
  CHECK(page->proofs.empty());
  CHECK(f.relay.received(host_at(1), encode(list_room_message(1, true, "Squadala public game", 0, 16)), 10).empty());
  CHECK(f.relay.received(host_at(1), encode(proof_message(1, 1000, 0x11)), 11).empty());   // (never answered)
  CHECK(f.relay.received(host_at(2), encode(list_room_message(2, true, "forest")), 12).empty());
  // A join-code host's proof and an unknown token's are not kept.
  CHECK(f.relay.received(host_at(3), encode(proof_message(3, 1000, 0x33)), 13).empty());
  f.relay.received(host_at(9), encode(proof_message(99, 1000, 0x99)), 14);
  page = ask_proofs(f, kGuest, 20);
  REQUIRE(page.has_value());
  REQUIRE(page->proofs.size() == 1);
  CHECK(page->proofs[0].room == "squadala");
  CHECK(page->proofs[0].time_s == 1000);
  CHECK(page->proofs[0].signature[0] == 0x11);
  // The list itself is as before (old kits read it unchanged).
  auto list = ask_list(f, 0, kGuest, 21);
  REQUIRE(list.has_value());
  CHECK(list->total == 2);
  // A newer proof replaces it; unlisted, the room's proof is not passed on.
  CHECK(f.relay.received(host_at(1), encode(proof_message(1, 1005, 0x12)), 30).empty());
  page = ask_proofs(f, kGuest, 31);
  REQUIRE(page.has_value());
  REQUIRE(page->proofs.size() == 1);
  CHECK(page->proofs[0].time_s == 1005);
  CHECK(f.relay.received(host_at(1), encode(list_room_message(1, false, "")), 40).empty());
  page = ask_proofs(f, kGuest, 41);
  REQUIRE(page.has_value());
  CHECK(page->proofs.empty());
  CHECK(f.relay.stats().proofs_kept == 2);
}

}  // namespace room_proof_tests

// The direct way (issue 261's last step): a guest's answer code goes to the host's link, the host's address comes
// back only from the host's reply.
namespace direct_tests {

using coop::server::relay::decode;
using coop::server::relay::encode;
using coop::server::relay::Message;
using room_list_tests::host_at;

namespace {

// An answer code's shape (code letters and dashes); the relay never reads it.
const std::string kAnswer = "ABCDE-FGHJK-LMNPQ-RSTUV-WXYZ2-34567-89ABC-DEFGH-JK";

Message direct_message(std::string room, std::string code = {}, std::string answer = kAnswer) {
  Message m;
  m.kind = Kind::kDirect;
  m.name = std::move(room);
  m.code = std::move(code);
  m.answer = std::move(answer);
  return m;
}

Message reply_message(std::uint64_t token, std::uint32_t ticket, std::uint32_t ip, std::uint16_t port) {
  Message m;
  m.kind = Kind::kDirectReply;
  m.token = token;
  m.ticket = ticket;
  m.ip = ip;
  m.port = port;
  return m;
}

}  // namespace

TEST_CASE("relay wire: the direct way's four messages go through encode and decode, bad ones are dropped") {
  Message by_room = direct_message("Forest-Gang");
  auto back = decode(encode(by_room));
  REQUIRE(back.has_value());
  CHECK(back->kind == Kind::kDirect);
  CHECK(back->name == "Forest-Gang");
  CHECK(back->code.empty());
  CHECK(back->answer == kAnswer);
  Message by_code = direct_message("", "ABCDEFGH");
  back = decode(encode(by_code));
  REQUIRE(back.has_value());
  CHECK(back->code == "ABCDEFGH");
  CHECK(back->name.empty());

  Message pass;
  pass.kind = Kind::kDirectAnswer;
  pass.token = 0x1122334455667788ull;
  pass.ticket = 0xA1B2C3D4u;
  pass.answer = kAnswer;
  back = decode(encode(pass));
  REQUIRE(back.has_value());
  CHECK(back->token == pass.token);
  CHECK(back->ticket == pass.ticket);
  CHECK(back->answer == kAnswer);

  back = decode(encode(reply_message(5, 6, 0xCB007105u, 27510)));
  REQUIRE(back.has_value());
  CHECK(back->kind == Kind::kDirectReply);
  CHECK(back->token == 5);
  CHECK(back->ticket == 6);
  CHECK(back->ip == 0xCB007105u);
  CHECK(back->port == 27510);

  Message found;
  found.kind = Kind::kDirectFound;
  found.status = static_cast<std::uint8_t>(LookupResult::kOk);
  found.ip = 0xCB007105u;
  found.port = 27510;
  const auto found_bytes = encode(found);
  back = decode(found_bytes);
  REQUIRE(back.has_value());
  CHECK(back->ip == found.ip);
  CHECK(back->port == 27510);

  // Not an answer code (too short, other characters, too long), a bad code, no target: not decoded, not passed on.
  CHECK_FALSE(decode(encode(direct_message("forest", {}, "ABCDE"))).has_value());
  CHECK_FALSE(decode(encode(direct_message("forest", {}, std::string(20, 'a')))).has_value());
  CHECK_FALSE(decode(encode(direct_message("forest", {}, std::string(kMaxAnswerBytes + 1, 'A')))).has_value());
  CHECK_FALSE(decode(encode(direct_message("", "ABCD0FGH"))).has_value());
  CHECK_FALSE(decode(encode(direct_message(""))).has_value());
  // The smallest ask is bigger than the answer it can get back (a forged sender gets less than it sent).
  CHECK(encode(direct_message("abc", {}, std::string(kMinAnswerBytes, 'A'))).size() > found_bytes.size());
}

TEST_CASE("relay: the direct way passes the answer code to the room's host and only the host's reply back") {
  Fixture f;
  const Endpoint host = host_at(1);
  REQUIRE(f.register_room(1, "Forest-Gang", host).kind == Kind::kRegisteredName);
  auto out = f.relay.received(kGuest, encode(direct_message("forest-gang")), 10);
  REQUIRE(out.size() == 1);
  CHECK(out[0].to == host);
  Message pass = decoded(out[0]);
  REQUIRE(pass.kind == Kind::kDirectAnswer);
  CHECK(pass.token == 1);
  CHECK(pass.answer == kAnswer);
  CHECK(pass.ticket != 0);
  CHECK(f.relay.directs_waiting() == 1);
  // Nothing goes to the guest before the host answers: no address of the host from a room name alone.
  // A reply from another token, or for another ticket, is dropped.
  REQUIRE(f.register_room(2, "lake", host_at(2)).kind == Kind::kRegisteredName);
  CHECK(f.relay.received(host_at(2), encode(reply_message(2, pass.ticket, 0x01020304u, 1)), 11).empty());
  CHECK(f.relay.received(host, encode(reply_message(1, pass.ticket + 1, 0x01020304u, 1)), 11).empty());
  CHECK(f.relay.directs_waiting() == 1);
  out = f.relay.received(host, encode(reply_message(1, pass.ticket, 0xCB007105u, 27510)), 12);
  REQUIRE(out.size() == 1);
  CHECK(out[0].to == kGuest);
  Message found = decoded(out[0]);
  REQUIRE(found.kind == Kind::kDirectFound);
  CHECK(found.status == static_cast<std::uint8_t>(LookupResult::kOk));
  CHECK(found.ip == 0xCB007105u);
  CHECK(found.port == 27510);
  CHECK(f.relay.directs_waiting() == 0);
  // The same reply again (late, or forged) goes nowhere.
  CHECK(f.relay.received(host, encode(reply_message(1, pass.ticket, 0xCB007105u, 27510)), 13).empty());

  // A host that did not take the code says ip 0: the guest gets ok with no address (and goes through the relay).
  out = f.relay.received(kGuest, encode(direct_message("Forest-Gang")), 20);
  REQUIRE(out.size() == 1);
  pass = decoded(out[0]);
  out = f.relay.received(host, encode(reply_message(1, pass.ticket, 0, 27510)), 21);
  REQUIRE(out.size() == 1);
  found = decoded(out[0]);
  CHECK(found.status == static_cast<std::uint8_t>(LookupResult::kOk));
  CHECK(found.ip == 0);
  CHECK(found.port == 0);

  // A join code works the same way.
  const std::string code = f.register_host(3, host_at(3));
  out = f.relay.received(kGuest, encode(direct_message("", code)), 30);
  REQUIRE(out.size() == 1);
  CHECK(out[0].to == host_at(3));
  CHECK(decoded(out[0]).token == 3);
  CHECK(f.relay.stats().directs_passed == 3);
  CHECK(f.relay.stats().directs_answered == 2);
  // Asking the direct way lets nobody in: the guest's address still needs a lookup for the relay's way.
  CHECK(f.relay.received(kGuest, std::vector<std::uint8_t>{0x80, 0x00, 0x12, 0x34}, 31).empty());
}

TEST_CASE("relay: the direct way's wrong rooms count with the lookups', and its asks have limits of their own") {
  Fixture f;
  REQUIRE(f.register_room(1, "forest", host_at(1)).kind == Kind::kRegisteredName);
  // Wrong rooms: answered unknown, counted against the one limit for guessing.
  for (int i = 0; i < 9; ++i) {
    auto out = f.relay.received(kGuest, encode(direct_message("nope-" + std::to_string(i))),
                                static_cast<std::uint64_t>(10 + i));
    REQUIRE(out.size() == 1);
    CHECK(decoded(out[0]).status == static_cast<std::uint8_t>(LookupResult::kUnknown));
  }
  CHECK(f.lookup_room("wrong", kGuest, 20) == LookupResult::kUnknown);  // (the 10th wrong one, same window)
  auto out = f.relay.received(kGuest, encode(direct_message("nope-x")), 25);
  REQUIRE(out.size() == 1);
  CHECK(decoded(out[0]).status == static_cast<std::uint8_t>(LookupResult::kSlowDown));  // (an 11th wrong one waits)
  // A right room still goes to its host (design-relay-lockout-shared-address-0145); another host's, so "forest"'s
  // places below stay free.
  REQUIRE(f.register_room(2, "lake", host_at(2)).kind == Kind::kRegisteredName);
  out = f.relay.received(kGuest, encode(direct_message("lake")), 30);
  REQUIRE(out.size() == 1);
  CHECK(out[0].to == host_at(2));
  CHECK(decoded(out[0]).kind == Kind::kDirectAnswer);
  CHECK(f.relay.stats().directs_passed == 1);
  CHECK(f.relay.stats().lookups_ok_over_limit == 1);

  // At most 8 answer codes wait for one host; then "full" until they are answered or time out.
  const Endpoint other{0x0900000Au, 1};
  for (int i = 0; i < 8; ++i) {
    out = f.relay.received(Endpoint{0x0900000Au, static_cast<std::uint16_t>(100 + i)}, encode(direct_message("forest")),
                           40);
    REQUIRE(out.size() == 1);
    CHECK(decoded(out[0]).kind == Kind::kDirectAnswer);
  }
  out = f.relay.received(other, encode(direct_message("forest")), 41);
  REQUIRE(out.size() == 1);
  CHECK(out[0].to == other);
  CHECK(decoded(out[0]).status == static_cast<std::uint8_t>(LookupResult::kFull));
  // Unanswered for 10 seconds: dropped (an older host link never answers), room for new ones.
  f.relay.tick(40 + 10'000);
  CHECK(f.relay.directs_waiting() == 0);
  Message keep;
  keep.kind = Kind::kKeepalive;
  keep.token = 1;
  f.relay.received(host_at(1), encode(keep), 10'040);
  out = f.relay.received(other, encode(direct_message("forest")), 10'050);
  REQUIRE(out.size() == 1);
  CHECK(decoded(out[0]).kind == Kind::kDirectAnswer);

  // One address sends 20 in ten minutes (this one has sent 10 by now); then no answer at all.
  int passed = 0;
  for (int i = 0; i < 20; ++i) {
    const auto now = static_cast<std::uint64_t>(10'100 + i * 20'000);
    f.relay.received(host_at(1), encode(keep), now);  // (the host stays)
    f.relay.tick(now);  // (each one timed out: the host's 8 never fill)
    out = f.relay.received(other, encode(direct_message("forest")), now + 1);
    passed += out.empty() ? 0 : 1;
  }
  CHECK(passed == 10);
  CHECK(f.relay.stats().directs_limited >= 10);
}

// design-relay-lockout-shared-address-0145: the direct way, judged by the answer as the lookups.
TEST_CASE("relay: the direct way's repeated wrong room counts once, and a right one alone opens no window") {
  Fixture f;
  REQUIRE(f.register_room(1, "forest", host_at(1)).kind == Kind::kRegisteredName);
  for (int i = 0; i < 15; ++i) {   // (a Join's 3 re-sends, pressed 5 times)
    auto out = f.relay.received(kGuest, encode(direct_message("nope")), static_cast<std::uint64_t>(10 + i));
    REQUIRE(out.size() == 1);
    CHECK(decoded(out[0]).status == static_cast<std::uint8_t>(LookupResult::kUnknown));
  }
  CHECK(f.relay.stats().lookups_wrong == 1);
  for (int i = 0; i < 9; ++i) CHECK(f.lookup_room("nope-" + std::to_string(i), kGuest, 30) == LookupResult::kUnknown);
  CHECK(f.lookup_room("nope-9", kGuest, 30) == LookupResult::kSlowDown);
  // Over the limit, the direct way to a right room still reaches the host.
  auto out = f.relay.received(kGuest, encode(direct_message("forest")), 40);
  REQUIRE(out.size() == 1);
  CHECK(out[0].to == host_at(1));
  CHECK(decoded(out[0]).kind == Kind::kDirectAnswer);

  // Right asks alone, however many: no window, so 10 wrong ones after them are all answered.
  Fixture g;
  const std::string code = g.register_host(1);
  for (int i = 0; i < 40; ++i) CHECK(g.lookup(code, kGuest, 100) == LookupResult::kOk);
  for (int i = 0; i < 10; ++i) CHECK(g.lookup(other_code(code, i), kGuest, 200) == LookupResult::kUnknown);
  CHECK(g.relay.stats().lookups_limited == 0);
}

// design-room-direct-way-0144 (relay.cpp direct): a guest resends its ask while the host waits for its own address.
// The resends keep the guest's one ticket, so three guests x three sends are 3 tickets, and nobody is told "full".
TEST_CASE("relay: a guest's resends keep its one ticket, so guests waiting for a host are not told full") {
  Fixture f;
  REQUIRE(f.register_room(1, "forest", host_at(1)).kind == Kind::kRegisteredName);
  std::vector<std::uint32_t> tickets[3];
  for (int send = 0; send < 3; ++send) {
    for (int g = 0; g < 3; ++g) {
      const Endpoint guest{0x0900000Au, static_cast<std::uint16_t>(200 + g)};
      auto out = f.relay.received(guest, encode(direct_message("forest")),
                                  static_cast<std::uint64_t>(10 + send * 1000 + g));
      REQUIRE(out.size() == 1);
      CHECK(out[0].to == host_at(1));
      const Message pass = decoded(out[0]);
      REQUIRE(pass.kind == Kind::kDirectAnswer);  // (passed on again: never "full")
      tickets[g].push_back(pass.ticket);
    }
  }
  for (const auto& t : tickets) CHECK((t.size() == 3 && t[0] == t[1] && t[1] == t[2]));
  CHECK(tickets[0][0] != tickets[1][0]);
  CHECK(tickets[1][0] != tickets[2][0]);
  CHECK(f.relay.directs_waiting() == 3);
  CHECK(f.relay.stats().directs_limited == 0);
  // The host's one reply for a ticket goes to that guest only.
  auto out = f.relay.received(host_at(1), encode(reply_message(1, tickets[1][0], 0xCB007105u, 27510)), 2100);
  REQUIRE(out.size() == 1);
  CHECK(out[0].to == Endpoint{0x0900000Au, 201});
  CHECK(f.relay.directs_waiting() == 2);
}

TEST_CASE("relay: a host that stops takes its waiting answer codes with it") {
  Fixture f;
  REQUIRE(f.register_room(1, "forest", host_at(1)).kind == Kind::kRegisteredName);
  auto out = f.relay.received(kGuest, encode(direct_message("forest")), 10);
  REQUIRE(out.size() == 1);
  const Message pass = decoded(out[0]);
  CHECK(f.relay.directs_waiting() == 1);
  Message bye;
  bye.kind = Kind::kBye;
  bye.token = 1;
  f.relay.received(host_at(1), encode(bye), 11);
  CHECK(f.relay.directs_waiting() == 0);
  CHECK(f.relay.received(host_at(1), encode(reply_message(1, pass.ticket, 0x01020304u, 1)), 12).empty());
}

}  // namespace direct_tests

// Row 281: a listed room's tag (kRoomTag / kListTags / kRoomTags), what world it plays.
namespace room_tag_tests {

using coop::server::relay::decode;
using coop::server::relay::encode;
using coop::server::relay::Message;
using coop::server::relay::RoomTag;
using room_list_tests::ask_list;
using room_list_tests::host_at;
using room_list_tests::list_room_message;

namespace {

Message tag_message(std::uint64_t token, std::string tag) {
  Message m;
  m.kind = Kind::kRoomTag;
  m.token = token;
  m.tag.tag = std::move(tag);
  return m;
}

std::optional<Message> ask_tags(Fixture& f, Endpoint from = kGuest, std::uint64_t now = 0) {
  Message ask;
  ask.kind = Kind::kListTags;
  auto out = f.relay.received(from, encode(ask), now);
  if (out.empty()) return std::nullopt;
  REQUIRE(out.size() == 1);
  CHECK(out[0].to == from);
  CHECK(out[0].bytes.size() <= kMaxPayloadBytes);
  return decoded(out[0]);
}

}  // namespace

TEST_CASE("relay wire: a room's tag and the tags' ask and answer go through encode and decode") {
  auto back = decode(encode(tag_message(77, "Randomizer KOKIRI (keysanity)")));
  REQUIRE(back.has_value());
  CHECK(back->kind == Kind::kRoomTag);
  CHECK(back->token == 77);
  CHECK(back->tag.tag == "Randomizer KOKIRI (keysanity)");
  REQUIRE(decode(encode(tag_message(77, ""))).has_value());   // (empty: "no tag any more")
  CHECK_FALSE(decode(encode(tag_message(77, "seed\x07"))).has_value());   // (printable ASCII only)
  CHECK_FALSE(decode(encode(tag_message(77, "caf\xc3\xa9"))).has_value());
  std::vector<std::uint8_t> cut = encode(tag_message(77, "abc"));
  cut.pop_back();
  CHECK_FALSE(decode(cut).has_value());   // (a byte short)
  // Longer than kMaxRoomTagBytes: cut when sent; a datagram saying more is not one.
  back = decode(encode(tag_message(1, std::string(60, 'a'))));
  REQUIRE(back.has_value());
  CHECK(back->tag.tag.size() == coop::server::relay::kMaxRoomTagBytes);
  std::vector<std::uint8_t> big = encode(tag_message(1, std::string(48, 'a')));
  big[big.size() - 49] = 49;
  big.push_back('a');
  CHECK_FALSE(decode(big).has_value());

  Message ask;
  ask.kind = Kind::kListTags;
  std::vector<std::uint8_t> bytes = encode(ask);
  CHECK(bytes.size() == kListRequestBytes);   // (padded as the list's ask)
  REQUIRE(decode(bytes).has_value());
  CHECK(decode(bytes)->kind == Kind::kListTags);
  bytes[200] = 1;
  CHECK_FALSE(decode(bytes).has_value());
  bytes.resize(100);
  CHECK_FALSE(decode(bytes).has_value());

  Message answer;
  answer.kind = Kind::kRoomTags;
  answer.tags = {RoomTag{"squadala", "Randomizer A1B2"}, RoomTag{"Forest-Gang", "Randomizer X (default)"}};
  back = decode(encode(answer));
  REQUIRE(back.has_value());
  CHECK(back->tags == answer.tags);
  answer.tags[0].room = "no spaces";
  CHECK_FALSE(decode(encode(answer)).has_value());
  answer.tags[0] = RoomTag{"squadala", ""};
  CHECK_FALSE(decode(encode(answer)).has_value());   // (an answer never has an empty tag)
}

TEST_CASE("relay: a listed room's tag is kept and passed on, dropped with the listing, none for join codes") {
  Fixture f;
  REQUIRE(f.register_room(1, "squadala", host_at(1)).kind == Kind::kRegisteredName);
  REQUIRE(f.register_room(2, "forest-4821", host_at(2)).kind == Kind::kRegisteredName);
  CHECK_FALSE(f.register_host(3, host_at(3)).empty());
  auto page = ask_tags(f);
  REQUIRE(page.has_value());
  CHECK(page->tags.empty());
  CHECK(f.relay.received(host_at(1), encode(list_room_message(1, true, "squadala")), 10).empty());
  CHECK(f.relay.received(host_at(1), encode(tag_message(1, "Randomizer KOKIRI (keysanity)")), 11).empty());
  CHECK(f.relay.received(host_at(2), encode(list_room_message(2, true, "forest")), 12).empty());   // (base game: no tag)
  CHECK(f.relay.received(host_at(3), encode(tag_message(3, "Randomizer JOIN")), 13).empty());   // (a join code)
  f.relay.received(host_at(9), encode(tag_message(99, "Randomizer NOBODY")), 14);   // (an unknown token)
  page = ask_tags(f, kGuest, 20);
  REQUIRE(page.has_value());
  REQUIRE(page->tags.size() == 1);
  CHECK(page->tags[0] == RoomTag{"squadala", "Randomizer KOKIRI (keysanity)"});
  auto list = ask_list(f, 0, kGuest, 21);
  REQUIRE(list.has_value());
  CHECK(list->total == 2);   // (the list itself as before: old kits read it unchanged)
  // A new tag replaces it; an empty one clears it; unlisted, a room's tag is not passed on.
  CHECK(f.relay.received(host_at(1), encode(tag_message(1, "Randomizer DEKU")), 30).empty());
  page = ask_tags(f, kGuest, 31);
  REQUIRE(page.has_value());
  REQUIRE(page->tags.size() == 1);
  CHECK(page->tags[0].tag == "Randomizer DEKU");
  CHECK(f.relay.received(host_at(1), encode(tag_message(1, "")), 32).empty());
  page = ask_tags(f, kGuest, 33);
  REQUIRE(page.has_value());
  CHECK(page->tags.empty());
  CHECK(f.relay.received(host_at(1), encode(tag_message(1, "Randomizer DEKU")), 34).empty());
  CHECK(f.relay.received(host_at(1), encode(list_room_message(1, false, "")), 40).empty());
  page = ask_tags(f, kGuest, 41);
  REQUIRE(page.has_value());
  CHECK(page->tags.empty());
  CHECK(f.relay.stats().tags_kept == 4);
  CHECK(f.relay.stats().tags_answered == 5);
}

TEST_CASE("relay: two hosts on one address, each listing with proof and tag every 5 s, are all taken (row 281)") {
  Fixture f;
  const Endpoint a{0x0800000Au, 1}, b{0x0800000Au, 2};   // (one address, two ports)
  REQUIRE(f.register_room(1, "squadala", a).kind == Kind::kRegisteredName);
  REQUIRE(f.register_room(2, "forest-4821", b).kind == Kind::kRegisteredName);
  for (std::uint64_t t = 1000; t < 1000 + 2 * RelayConfig{}.list_window_ms; t += 5000) {
    for (const auto& [token, from] : {std::pair{std::uint64_t{1}, a}, std::pair{std::uint64_t{2}, b}}) {
      const auto players = static_cast<std::uint8_t>(1 + (t / 5000) % 2);
      CHECK(f.relay.received(from, encode(list_room_message(token, true, "Saria", players, 4)), t).empty());
      Message proof;
      proof.kind = Kind::kRoomProof;
      proof.token = token;
      proof.proof.time_s = t;
      CHECK(f.relay.received(from, encode(proof), t).empty());
      CHECK(f.relay.received(from, encode(tag_message(token, "Randomizer KOKIRI")), t).empty());
    }
  }
  CHECK(f.relay.stats().listings_limited == 0);
  CHECK(f.relay.stats().tags_kept == 48);
  CHECK(f.relay.stats().proofs_kept == 48);
  // Each kind still has its limit.
  Fixture g;
  REQUIRE(g.register_room(1, "squadala", a).kind == Kind::kRegisteredName);
  for (std::uint32_t i = 0; i <= RelayConfig{}.listings_per_window; ++i)
    g.relay.received(a, encode(tag_message(1, "Randomizer KOKIRI")), 1000);
  CHECK(g.relay.stats().tags_kept == RelayConfig{}.listings_per_window);
  CHECK(g.relay.stats().listings_limited == 1);
  // The list's asks and the tags' asks too: 30 of each a minute from one address.
  for (std::uint32_t i = 0; i < RelayConfig{}.lists_per_window; ++i) {
    CHECK(ask_list(g, 0, kGuest, 1000).has_value());
    CHECK(ask_tags(g, kGuest, 1000).has_value());
  }
  CHECK_FALSE(ask_tags(g, kGuest, 1000).has_value());
  CHECK(g.relay.stats().lists_limited == 1);
}

}  // namespace room_tag_tests

// fix-net-silent-drops-0143: a host with max_flows_per_session guest flows takes no new one: counted apart from
// "without a code", said once until a new flow comes in, and a lookup hears kFull instead of a later time-out.
TEST_CASE("relay: a host with the most guest flows takes no new one, says so once, a lookup hears kFull (fix-net-silent-drops-0143)") {
  std::vector<std::string> said;
  std::uint64_t next_random = 1;
  RelayConfig c;
  c.max_flows_per_session = 1;
  c.log = [&](const std::string& text) { said.push_back(text); };
  c.random = [&] { return next_random++ * 0x9E3779B97F4A7C15ull; };
  Relay relay(c);
  auto out = relay.received(kHost, encode(register_message(77)), 0);
  REQUIRE(out.size() == 1);
  const std::string code = decoded(out[0]).code;
  out = relay.received(kGuest, encode(lookup_message(code)), 5);
  REQUIRE(out.size() == 1);
  CHECK(static_cast<LookupResult>(decoded(out[0]).status) == LookupResult::kOk);

  const std::vector<std::uint8_t> enet_datagram = {0x80, 0x00, 0x12, 0x34, 0x56};
  CHECK(relay.received(kGuest, enet_datagram, 10).size() == 2);  // + kGuestSource
  const Endpoint other_port{kGuest.host, 50001};
  CHECK(relay.received(other_port, enet_datagram, 20).empty());
  CHECK(relay.received(other_port, enet_datagram, 30).empty());
  CHECK(relay.stats().flows_full == 2);
  CHECK(relay.stats().not_let_in == 0);
  const auto full_lines = std::count_if(said.begin(), said.end(), [](const std::string& s) {
    return s.find("guest flows already (the most it takes)") != std::string::npos && s.find("is not let in") != std::string::npos;
  });
  CHECK(full_lines == 1);

  out = relay.received(Endpoint{0x0300000Au, 50000}, encode(lookup_message(code)), 40);
  REQUIRE(out.size() == 1);
  CHECK(static_cast<LookupResult>(decoded(out[0]).status) == LookupResult::kFull);
  CHECK(relay.stats().lookups_full == 1);
}

// fix-net-silent-drops-0143: a host link with max_flows guests ignored a new guest's datagrams without a word; the
// host now hears it once while the link stays full, and the stop's totals count them.
TEST_CASE("relay loopback: a host link full of guests says so once and counts the rest (fix-net-silent-drops-0143)") {
  EnetLife enet;
  ServerOptions options;
  options.port = 0;
  options.bind = 0x7F000001u;  // (127.0.0.1 only)
  options.session.join_password = "relay-pass";
  EnetServer server(options);
  REQUIRE(server.start());
  RelayServer relay_server(0, 0x7F000001u, RelayConfig{});  // (127.0.0.1 only)
  REQUIRE(relay_server.start());
  const std::uint16_t relay_port = relay_server.port();

  std::vector<std::string> said;
  RelayLinkConfig link_config;
  link_config.relay_host = "127.0.0.1";
  link_config.relay_port = relay_port;
  link_config.bind = 0x7F000001u;  // (127.0.0.1 only)
  link_config.server_port = server.port();
  link_config.max_flows = 1;
  link_config.log = [&](const std::string& text) { said.push_back(text); };
  RelayLink link(link_config);
  std::string why;
  REQUIRE(link.start(why));

  Guest first;
  Guest second;
  auto pump = [&] {
    server.service(0);
    link.service();
    relay_server.service(1);
    link.service();
    first.pump();
    second.pump();
  };
  auto pump_until = [&](const std::function<bool()>& done) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (std::chrono::steady_clock::now() < deadline) {
      pump();
      if (done()) return true;
    }
    return false;
  };
  REQUIRE(pump_until([&] { return !link.code().empty(); }));
  ENetSocket lookup_socket = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
  REQUIRE(lookup_socket != ENET_SOCKET_NULL);
  REQUIRE(bind_socket(lookup_socket, 0x7F000001u, 0) == 0);  // (127.0.0.1 only)
  enet_socket_set_option(lookup_socket, ENET_SOCKOPT_NONBLOCK, 1);
  CHECK(socket_lookup(lookup_socket, relay_port, link.code(), pump) == LookupResult::kOk);
  enet_socket_destroy(lookup_socket);

  first.connect(relay_port);
  REQUIRE(pump_until([&] { return first.connected; }));
  CHECK(link.flows() == 1);
  CHECK(link.flows_refused() == 0);
  second.connect(relay_port);
  // ENet sends its connect again: each one is not taken, the line is said once.
  REQUIRE(pump_until([&] { return link.flows_refused() >= 2; }));
  CHECK_FALSE(second.connected);
  CHECK(link.flows() == 1);
  const auto full_lines = std::count_if(said.begin(), said.end(), [](const std::string& s) {
    return s.find("the relay link is full: 1 guests") != std::string::npos;
  });
  CHECK(full_lines == 1);
  link.stop();
}

namespace guest_source_tests {
using coop::server::relay::decode;
using coop::server::relay::encode;
using Message = coop::server::relay::Message;

TEST_CASE("relay: each guest's source tag goes to the host with its flow's first datagrams (fix-public-kick-ban-0144)") {
  Fixture f;
  const std::string code = f.register_host(9);
  CHECK(f.lookup(code) == LookupResult::kOk);
  const std::vector<std::uint8_t> d = {0x80, 0x00, 0x12, 0x34};
  std::optional<GuestSource> first;
  for (int i = 0; i < 6; ++i) {
    auto out = f.relay.received(kGuest, d, 10 + static_cast<std::uint64_t>(i));
    REQUIRE(out.size() == (i < kGuestSourceRepeats ? 2u : 1u));
    CHECK(decoded(out[0]).kind == Kind::kRelayData);
    if (out.size() == 2) {
      CHECK(out[1].to == kHost);
      const Message tag = decoded(out[1]);
      CHECK(tag.kind == Kind::kGuestSource);
      CHECK(tag.flow == decoded(out[0]).flow);
      if (first) {
        CHECK(tag.source == *first);
      } else {
        first = tag.source;
      }
    }
  }
  REQUIRE(first);
  // The same address from another port (a new flow): the same tag. Another address: another one.
  const Endpoint same{kGuest.host, 50002};
  auto out = f.relay.received(same, d, 30);
  REQUIRE(out.size() == 2);
  CHECK(decoded(out[1]).source == *first);
  const Endpoint other{0x0700000Au, 1};
  CHECK(f.lookup(code, other) == LookupResult::kOk);
  out = f.relay.received(other, d, 40);
  REQUIRE(out.size() == 2);
  CHECK(decoded(out[1]).source != *first);
  // Another relay (another secret): another tag for the same address.
  Fixture g;
  const std::string code2 = g.register_host(9);
  CHECK(g.lookup(code2) == LookupResult::kOk);
  out = g.relay.received(kGuest, d, 10);
  REQUIRE(out.size() == 2);
  CHECK(decoded(out[1]).source != *first);
}

TEST_CASE("relay wire: kGuestSource round trip, a short one is not a message") {
  Message m;
  m.kind = Kind::kGuestSource;
  m.flow = 513;
  for (std::size_t i = 0; i < m.source.size(); ++i) m.source[i] = static_cast<std::uint8_t>(i * 7 + 1);
  const auto bytes = encode(m);
  const auto back = decode(bytes);
  REQUIRE(back);
  CHECK(back->kind == Kind::kGuestSource);
  CHECK(back->flow == 513);
  CHECK(back->source == m.source);
  CHECK_FALSE(decode(std::span<const std::uint8_t>(bytes.data(), bytes.size() - 1)));
}

}  // namespace guest_source_tests

TEST_CASE("relay: --source-key-file keeps the source-tag secret over restarts (design-perma-ban-0144)") {
  const auto dir = ModTestDir("relay-source-key");
  const std::string path = (dir / "source.key").string();
  std::string note;
  const auto first = coop::server::relay::load_or_make_source_key(path, note);
  REQUIRE(first);
  CHECK(note == "a new source key was made");
  note.clear();
  const auto again = coop::server::relay::load_or_make_source_key(path, note);
  REQUIRE(again);
  CHECK(*again == *first);
  CHECK(note.empty());
}

// design-bot-flood-0144 A: the connections one address may have (a bot script joined a public game with four made-up
// players at a time from one address, each from its own port).
namespace flood_tests {

using RelayMessage = coop::server::relay::Message;

Endpoint at(std::uint8_t last, std::uint16_t port, std::uint8_t first = 198) {
  const std::uint8_t b[4] = {first, static_cast<std::uint8_t>(first == 198 ? 51 : 168), 100, last};
  Endpoint e;
  std::memcpy(&e.host, b, 4);
  e.port = port;
  return e;
}

const std::vector<std::uint8_t> kDatagram = {0x80, 0x00, 0x12, 0x34, 0x56};
const Endpoint kRoomHost = at(1, 40000);

struct Flood {
  std::vector<std::string> said;
  std::uint64_t next_random = 1;
  Relay relay;
  std::string code;

  explicit Flood(bool listed, std::size_t per_address = 0)
      : relay([&] {
          RelayConfig c;
          if (per_address != 0) allow_sessions_per_address(c, per_address);
          c.log = [this](const std::string& text) { said.push_back(text); };
          c.random = [this] { return next_random++ * 0x9E3779B97F4A7C15ull; };
          return c;
        }()) {
    auto out = relay.received(kRoomHost, encode(register_room_message(5, "field-day")), 0);
    REQUIRE(out.size() == 1);
    REQUIRE(decoded(out[0]).kind == Kind::kRegisteredName);
    code = decoded(out[0]).code;
    if (listed) list(0);
  }
  void list(std::uint64_t now) {
    RelayMessage m;
    m.kind = Kind::kListRoom;
    m.token = 5;
    m.listed = true;
    m.entry.host = "Host";
    m.entry.players = 1;
    m.entry.max_players = 16;
    relay.received(kRoomHost, encode(m), now);
    REQUIRE(relay.listed() == 1);
  }
  LookupResult lookup(Endpoint from, std::uint64_t now) {
    auto out = relay.received(from, encode(lookup_room_message("field-day")), now);
    REQUIRE(out.size() == 1);
    return static_cast<LookupResult>(decoded(out[0]).status);
  }
  // True: the datagram went on to the host.
  bool send(Endpoint from, std::uint64_t now) {
    const auto out = relay.received(from, kDatagram, now);
    return !out.empty() && out[0].to == kRoomHost;
  }
  // As a host's keepalives and the server's loop do, so the room stays while the clock goes on.
  void tick(std::uint64_t now) {
    RelayMessage keep;
    keep.kind = Kind::kKeepalive;
    keep.token = 5;
    relay.received(kRoomHost, encode(keep), now);
    relay.tick(now);
  }
  std::size_t lines() const {
    return static_cast<std::size_t>(std::count_if(said.begin(), said.end(), [](const std::string& s) {
      return s.find("gets no more connections") != std::string::npos;
    }));
  }
};

TEST_CASE("relay: one address has at most 4 live connections into a listed room (bot flood)") {
  Flood f(true);
  REQUIRE(f.lookup(at(7, 1), 0) == LookupResult::kOk);
  for (std::uint16_t p = 1; p <= 4; ++p) CHECK(f.send(at(7, p), 100));
  for (int i = 0; i < 20; ++i) CHECK_FALSE(f.send(at(7, 5), 200));
  CHECK(f.relay.flows() == 4);
  CHECK(f.relay.stats().flows_per_address_refused == 20);
  CHECK(f.relay.stats().flows_full == 0);
  // A lookup hears it at once, as a full host's; the four go on.
  CHECK(f.lookup(at(7, 6), 300) == LookupResult::kFull);
  for (std::uint16_t p = 1; p <= 4; ++p) CHECK(f.send(at(7, p), 400));
  // Another address still gets in.
  CHECK(f.lookup(at(8, 1), 500) == LookupResult::kOk);
  CHECK(f.send(at(8, 1), 500));
  // One line for the address and window, with the room and the count; a new one after the window.
  REQUIRE(f.lines() == 1);
  const auto line = std::find_if(f.said.begin(), f.said.end(), [](const std::string& s) {
    return s.find("gets no more connections") != std::string::npos;
  });
  CHECK(line->find("198.51.100.7 ") != std::string::npos);
  CHECK(line->find("room \"field-day\"") != std::string::npos);
  CHECK(line->find("it has 4 there") != std::string::npos);
  for (std::uint64_t t = 5'000; t <= 65'000; t += 5'000) {
    f.tick(t);
    for (std::uint16_t p = 1; p <= 4; ++p) CHECK(f.send(at(7, p), t));
    for (int i = 0; i < 3; ++i) CHECK_FALSE(f.send(at(7, 5), t));
  }
  CHECK(f.lines() == 2);
}

TEST_CASE("relay: a room not on the list keeps its limits, but for 12 new connections a minute from one address") {
  Flood f(false);
  REQUIRE(f.lookup(at(7, 1), 0) == LookupResult::kOk);
  for (std::uint16_t p = 1; p <= 12; ++p) CHECK(f.send(at(7, p), 1'000u * p));
  CHECK_FALSE(f.send(at(7, 13), 13'000));
  CHECK(f.lookup(at(7, 13), 13'000) == LookupResult::kFull);
  CHECK(f.relay.flows() == 12);
  // (the first came at 1 s: its window ends at 61 s)
  f.tick(25'000);
  f.tick(50'000);
  CHECK_FALSE(f.send(at(7, 13), 60'999));
  CHECK(f.send(at(7, 13), 61'000));
  CHECK(f.relay.stats().flows_per_address_refused == 3);
}

TEST_CASE("relay: 4 live connections count for each listed room, 12 new ones a minute for all rooms together") {
  Flood f(true);
  const Endpoint other_host = at(2, 40000);
  REQUIRE(f.relay.received(other_host, encode(register_room_message(6, "other-room")), 0).size() == 1);
  RelayMessage m;
  m.kind = Kind::kListRoom;
  m.token = 6;
  m.listed = true;
  m.entry.host = "Other";
  m.entry.players = 1;
  m.entry.max_players = 16;
  f.relay.received(other_host, encode(m), 0);
  REQUIRE(f.relay.listed() == 2);
  auto to_other = [&](std::uint16_t port, std::uint64_t now) {
    const auto out = f.relay.received(at(7, port), kDatagram, now);
    return !out.empty() && out[0].to == other_host;
  };
  REQUIRE(f.lookup(at(7, 1), 0) == LookupResult::kOk);
  for (std::uint16_t p = 1; p <= 4; ++p) CHECK(f.send(at(7, p), 100));
  const auto found = f.relay.received(at(7, 1), encode(lookup_room_message("other-room")), 200);
  REQUIRE(found.size() == 1);
  CHECK(static_cast<LookupResult>(decoded(found[0]).status) == LookupResult::kOk);
  for (std::uint16_t p = 5; p <= 8; ++p) CHECK(to_other(p, 200));
  CHECK_FALSE(to_other(9, 200));
  CHECK(f.send(at(7, 1), 300));   // (the first room's go on)
  for (std::uint16_t p = 9; p <= 12; ++p) CHECK(to_other(p, 16'000));
  CHECK_FALSE(to_other(13, 32'000));   // (a place is free there, but it is the 13th in the minute)
  CHECK(to_other(13, 60'100));
}

TEST_CASE("relay: a connection quiet for 15 s frees its place, one sending every 6 s does not (bot flood)") {
  Flood f(true);
  REQUIRE(f.lookup(at(7, 1), 0) == LookupResult::kOk);
  for (std::uint16_t p = 1; p <= 4; ++p) CHECK(f.send(at(7, p), 0));
  for (std::uint64_t t = 6'000; t <= 12'000; t += 6'000) {
    for (std::uint16_t p = 1; p <= 3; ++p) CHECK(f.send(at(7, p), t));
  }
  CHECK_FALSE(f.send(at(7, 5), 14'999));
  CHECK(f.send(at(7, 5), 15'000));
  // The quiet one has no place to come back to, until another goes quiet.
  CHECK_FALSE(f.send(at(7, 4), 15'100));
  CHECK_FALSE(f.send(at(7, 6), 15'100));
  CHECK(f.send(at(7, 1), 18'000));
  CHECK(f.send(at(7, 2), 18'000));
  CHECK(f.send(at(7, 4), 27'000));   // (3 went quiet at 12 s)
  CHECK_FALSE(f.send(at(7, 3), 27'000));
}

TEST_CASE("relay: private addresses and this PC's own are not counted (a relay run at home)") {
  Endpoint own = at(7, 1);
  const std::uint8_t loopback[4] = {127, 0, 0, 1};
  std::memcpy(&own.host, loopback, 4);
  for (const Endpoint& from : {at(7, 1, 192), own}) {
    Flood f(true);
    REQUIRE(f.lookup(from, 0) == LookupResult::kOk);
    for (std::uint16_t p = 1; p <= 20; ++p) CHECK(f.send(Endpoint{from.host, p}, 100));
    CHECK(f.lookup(from, 200) == LookupResult::kOk);
    CHECK(f.relay.stats().flows_per_address_refused == 0);
  }
}

TEST_CASE("relay: --relay-max-per-address 9 raises the connections of one address too") {
  Flood f(true, 9);
  REQUIRE(f.lookup(at(7, 1), 0) == LookupResult::kOk);
  for (std::uint16_t p = 1; p <= 9; ++p) CHECK(f.send(at(7, p), 100));
  CHECK_FALSE(f.send(at(7, 10), 100));
  RelayConfig raised;
  allow_sessions_per_address(raised, 9);
  CHECK(raised.new_flows_per_window == 27);
  RelayConfig low;
  allow_sessions_per_address(low, 1);   // (never lowers them)
  CHECK(low.max_listed_flows_per_address == 4);
  CHECK(low.new_flows_per_window == 12);
}

TEST_CASE("relay: a household of three that drops together gets back in, with no player's help") {
  // The router gives all three new ports at 60 s: the games go on sending from them until they time out (10 s, or 30 s
  // in a loading screen), join again from new ports 5 s later, and once more each 15 s while that fails (hookshot's
  // auto-rejoin).
  for (const std::uint64_t timeout : {10'000u, 30'000u}) {
    CAPTURE(timeout);
    Flood f(true);
    REQUIRE(f.lookup(at(7, 1), 0) == LookupResult::kOk);
    for (std::uint64_t t = 0; t < 60'000; t += 500) {
      if (t % 5'000 == 0) f.tick(t);
      for (std::uint16_t p = 1; p <= 3; ++p) REQUIRE(f.send(at(7, p), t));
    }
    const std::uint64_t gone = 60'000 + timeout;
    for (std::uint64_t t = 60'000; t < gone; t += 500) {
      if (t % 5'000 == 0) f.tick(t);
      for (std::uint16_t p = 11; p <= 13; ++p) f.send(at(7, p), t);
    }
    bool in[3] = {};
    std::uint16_t port = 20;
    for (std::uint64_t t = gone + 5'000; t <= gone + 35'000; t += 15'000) {
      f.tick(t);
      for (int i = 0; i < 3; ++i) {
        if (in[i]) {
          CHECK(f.send(at(7, static_cast<std::uint16_t>(100 + i)), t));
          continue;
        }
        if (f.lookup(at(7, ++port), t) != LookupResult::kOk) continue;
        in[i] = f.send(at(7, static_cast<std::uint16_t>(100 + i)), t);
      }
      for (std::uint64_t k = t + 500; k < t + 15'000; k += 500) {
        for (int i = 0; i < 3; ++i) {
          if (in[i]) CHECK(f.send(at(7, static_cast<std::uint16_t>(100 + i)), k));
        }
      }
      if (t == gone + 20'000) CHECK((in[0] && in[1] && in[2]));   // (the second try at the latest)
    }
  }
}

TEST_CASE("relay: a host's own link is no guest, also with guests at its address") {
  Flood f(true);
  // The host's link sends from its address all the time; four guests in the same house still fit.
  for (std::uint64_t t = 0; t < 10'000; t += 100) f.tick(t);
  REQUIRE(f.lookup(at(1, 1), 10'000) == LookupResult::kOk);
  for (std::uint16_t p = 1; p <= 4; ++p) CHECK(f.send(at(1, p), 10'000));
  CHECK_FALSE(f.send(at(1, 5), 10'000));
  f.tick(10'100);
  CHECK(f.relay.sessions() == 1);
  // What the host answers still goes out to its guests.
  RelayMessage data;
  data.kind = Kind::kLinkData;
  data.token = 5;
  data.flow = 1;
  data.payload = kDatagram;
  CHECK(f.relay.received(kRoomHost, encode(data), 10'200).size() == 1);
}

}  // namespace flood_tests
