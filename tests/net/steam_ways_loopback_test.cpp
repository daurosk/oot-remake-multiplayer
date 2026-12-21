// Steam ways end to end (design-direct-connection-0144 phase 1): the real client and the real server on 127.0.0.1;
// the guest joins through a tap (its first way, as the relay or the join helper carry it) and gets a second tap as its
// Steam way (as the guest and host helpers carry it). Way probes cross both, ENet's intercept takes them on both ends.
#include <doctest/doctest.h>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <enet/enet.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <ostream>
#include <string>
#include <thread>
#include <vector>

#include "coop/net/client.hpp"
#include "coop/protocol/messages/session.hpp"
#include "coop/protocol/path_probe.hpp"
#include "enet_server.hpp"

namespace proto = coop::protocol;
using coop::net::Client;
using coop::net::ClientConfig;
using coop::net::EventKind;
using coop::net::State;

namespace {

struct EnetLife {
  EnetLife() { REQUIRE(enet_initialize() == 0); }
  ~EnetLife() { enet_deinitialize(); }
};

// Client <-> tap <-> server; keeps a copy of every datagram, both ways.
class Tap {
 public:
  explicit Tap(std::uint16_t server_port) {
    outer_ = open();
    inner_ = open();
    ENetAddress got{};
    REQUIRE(enet_socket_get_address(outer_, &got) == 0);
    port_ = got.port;
    REQUIRE(enet_address_set_host_ip(&server_, "127.0.0.1") == 0);
    server_.port = server_port;
  }
  ~Tap() {
    enet_socket_destroy(outer_);
    enet_socket_destroy(inner_);
  }
  Tap(const Tap&) = delete;
  Tap& operator=(const Tap&) = delete;

  std::uint16_t port() const { return port_; }
  // The port the server sees this way's datagrams come from (as a host helper's PEER port).
  std::uint16_t inner_port() const {
    ENetAddress got{};
    REQUIRE(enet_socket_get_address(inner_, &got) == 0);
    return got.port;
  }
  // Phase 2: each datagram waits this long, each way (half a round trip); cut: every datagram is lost.
  std::chrono::milliseconds delay{0};
  bool cut = false;

  void service() {
    std::uint8_t data[65536];
    ENetBuffer buffer{};
    const auto now = std::chrono::steady_clock::now();
    for (;;) {  // client to server
      ENetAddress from{};
      buffer.data = data;
      buffer.dataLength = sizeof data;
      const int n = enet_socket_receive(outer_, &from, &buffer, 1);
      if (n <= 0) break;
      client_ = from;
      have_client_ = true;
      if (!cut) queue_.push_back(Due{now + delay, true, {data, data + n}});
    }
    for (;;) {  // server to client
      ENetAddress from{};
      buffer.data = data;
      buffer.dataLength = sizeof data;
      const int n = enet_socket_receive(inner_, &from, &buffer, 1);
      if (n <= 0) break;
      if (have_client_ && !cut) queue_.push_back(Due{now + delay, false, {data, data + n}});
    }
    while (!queue_.empty() && queue_.front().at <= now) {
      Due& d = queue_.front();
      if (!cut) pass(d.to_server ? inner_ : outer_, d.to_server ? server_ : client_, d.bytes.data(), d.bytes.size());
      queue_.erase(queue_.begin());
    }
  }

  // Some datagram that went through holds these bytes.
  bool saw(const std::string& text) const {
    for (const auto& d : seen_) {
      if (std::search(d.begin(), d.end(), text.begin(), text.end()) != d.end()) return true;
    }
    return false;
  }

 private:
  static ENetSocket open() {
    const ENetSocket s = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    REQUIRE(s != ENET_SOCKET_NULL);
    ENetAddress any{};
    REQUIRE(enet_address_set_host_ip(&any, "127.0.0.1") == 0);
    any.port = 0;
    REQUIRE(enet_socket_bind(s, &any) == 0);
    REQUIRE(enet_socket_set_option(s, ENET_SOCKOPT_NONBLOCK, 1) == 0);
    return s;
  }
  void pass(ENetSocket out, const ENetAddress& to, const std::uint8_t* data, std::size_t n) {
    seen_.emplace_back(data, data + n);
    ENetBuffer b{};
    b.data = const_cast<std::uint8_t*>(data);
    b.dataLength = n;
    enet_socket_send(out, &to, &b, 1);
  }

  ENetSocket outer_ = ENET_SOCKET_NULL;
  ENetSocket inner_ = ENET_SOCKET_NULL;
  ENetAddress server_{};
  ENetAddress client_{};
  bool have_client_ = false;
  std::uint16_t port_ = 0;
  std::vector<std::vector<std::uint8_t>> seen_;
  struct Due {
    std::chrono::steady_clock::time_point at;
    bool to_server;
    std::vector<std::uint8_t> bytes;
  };
  std::vector<Due> queue_;
};
  ClientConfig config_to(std::uint16_t port, const std::string& name, std::vector<std::string>* log,
                       const std::string& first_way = "straight") {
  ClientConfig c;
  c.host = "127.0.0.1";
  c.port = port;
  c.hello.build_id = "steam ways test";
  c.hello.game_build_id = "e0f3ccfaf50065ae";
  c.hello.game_version = "1.1.1";
  c.hello.nickname = name;
  c.join_password = "deku-sprout-31";
  c.retry_first_ms = 50;
  c.retry_max_ms = 400;
  c.first_way = first_way;
  if (log != nullptr) c.log = [log](const std::string& line) { log->push_back(line); };
  return c;
}

constexpr std::uint64_t kHostMember = 0x0110000100000101ull;
constexpr std::uint64_t kGuestMember = 0x0110000100000a0aull;

struct Ways {
  EnetLife enet;
  coop::server::EnetServer server;
  Tap room;    // the guest's first way
  Tap steam;   // its Steam way
  std::vector<std::string> log;
  Client host;
  Client guest;
  std::vector<std::function<void()>> extra;   // more players' service, each pump round
  // timeout_ms: a guest whose link times out after it (phase 2: a drop in a test's time; 0: the default). first_way:
  // "straight" keeps the quicker rule (phase 2 tests), "room" is a relay join (Steam first, Addendum 0151).
  explicit Ways(std::uint32_t timeout_ms = 0, const std::string& first_way = "straight")
      : server(options()), room(start_server()), steam(server.port()),
        host(config_to(server.port(), "Link", nullptr)),
        guest(quick(config_to(room.port(), "Saria", &log, first_way), timeout_ms)) {}
  static ClientConfig quick(ClientConfig c, std::uint32_t timeout_ms) {
    if (timeout_ms == 0) return c;
    c.timeout_ms = timeout_ms;
    c.host_silence_timeout_ms = timeout_ms;
    return c;
  }
  std::uint16_t start_server() {
    REQUIRE(server.start());
    return server.port();
  }
  static coop::server::ServerOptions options() {
    coop::server::ServerOptions o;
    o.port = 0;
    o.bind = 0x7F000001u;
    o.session.join_password = "deku-sprout-31";
    o.session.seed_gate = false;
    return o;
  }
  // Phase 2: the host's helper named the guest's Steam way (its PEER port toward the server), the server offered the
  // path, the guest's helper said OPEN.
  void open_steam_way() {
    server.session().set_steam_member(steam.inner_port(), kGuestMember);
    server.session().set_steam_host(kHostMember);
    guest.set_steam_link_port(27996);   // (the helper's LINK: STEAM_HERE waits for it, fix-steam-host-no-steam-0151)
    guest.set_steam_here(kGuestMember);
    REQUIRE(pump([&] { return guest.take_steam_host().has_value(); }));
    guest.set_steam_way(steam.port(), 0);
  }
  // The guest's connection on the server: the one whose peer sends to one of its two taps.
  std::optional<coop::server::ConnectionId> guest_id() {
    for (coop::server::ConnectionId id = 1; id < 32; ++id) {
      const auto a = server.peer_address(id);
      if (a && (a->port == room.inner_port() || a->port == steam.inner_port())) return id;
    }
    return std::nullopt;
  }
  std::uint16_t guest_peer_port() {
    const auto id = guest_id();
    REQUIRE(id.has_value());
    return server.peer_address(*id)->port;
  }
  std::vector<std::string> chats;   // the guest's, in order
  bool dropped = false;             // the guest saw a disconnected
  void drain() {
    while (auto e = guest.next_event()) {
      if (e->kind == EventKind::chat) chats.push_back(e->text);
      if (e->kind == EventKind::disconnected) dropped = true;
    }
    while (host.next_event()) {
    }
  }
  bool pump(const std::function<bool()>& done, int ms = 5000) {
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < until) {
      server.service(1);
      host.service(0);
      room.service();
      steam.service();
      guest.service(0);
      room.service();
      steam.service();
      for (const auto& more : extra) more();
      drain();
      if (done()) return true;
    }
    return false;
  }
};

}  // namespace

TEST_CASE("steam ways: a guest's probes cross its first way and its Steam way, answered by the server, never by ENet") {
  Ways w;
  REQUIRE(w.host.start());
  REQUIRE(w.pump([&] { return w.host.state() == State::connected; }));
  REQUIRE(w.guest.start());
  REQUIRE(w.pump([&] { return w.guest.state() == State::connected; }));
  w.server.session().set_steam_host(kHostMember);
  w.guest.set_steam_link_port(27996);   // (the helper's LINK: STEAM_HERE waits for it, fix-steam-host-no-steam-0151)
  w.guest.set_steam_here(kGuestMember);
  std::optional<std::uint64_t> host_member;
  REQUIRE(w.pump([&] { return (host_member = w.guest.take_steam_host()).has_value(); }));
  CHECK(*host_member == kHostMember);
  CHECK(w.server.session().take_steam_orders() ==
        std::vector<coop::server::Session::SteamOrder>{{true, kGuestMember}});
  // The guest's helper dialled and said OPEN: its game port is the Steam tap.
  w.guest.set_steam_way(w.steam.port(), 0);
  w.pump([] { return false; }, 1500);
  const auto text = w.guest.ways_text();
  REQUIRE(text.has_value());
  CAPTURE(*text);
  CHECK(text->rfind("coop: net: ways: straight ", 0) == 0);
  CHECK(text->find("room no answer") == std::string::npos);
  CHECK(text->find("Steam no answer") == std::string::npos);
  CHECK(text->find("Steam not open") == std::string::npos);
  CHECK(text->find(": using straight") != std::string::npos);
  CHECK(w.room.saw("OCM"));    // (the first way carried probes)
  CHECK(w.steam.saw("OCM"));   // (and the Steam way)
  CHECK(w.server.session().stats().path_probes >= 10);
  CHECK(w.server.session().stats().path_probes_refused == 0);
  CHECK(w.guest.state() == State::connected);   // ENet never saw one
  CHECK(w.host.state() == State::connected);
  CHECK_FALSE(w.host.take_steam_host().has_value());   // (a game without Steam gets no new message)
  // The Steam way ends ("NO WAY"): its probes stop, the session goes on.
  w.guest.set_steam_way(0, 0);
  w.pump([] { return false; }, 300);
  CHECK(w.guest.ways_text()->find("Steam not open") != std::string::npos);
  CHECK(w.guest.state() == State::connected);
  for (const std::string& line : w.log) {
    CAPTURE(line);
    CHECK(line.find("127.0.0.1") == std::string::npos);
    CHECK(line.find(std::to_string(kHostMember)) == std::string::npos);
    CHECK(line.find(std::to_string(w.steam.port())) == std::string::npos);
  }
}

// Phase 2 (design-direct-connection-0144 4.1): the session moves to the quicker way and survives losing one. Real
// client, real server, two taps; time is real (the rule's 10 s is in the first case).
TEST_CASE("steam ways: a guest moves once to the quicker Steam way, nothing reliable lost or doubled, 5 players, the others untouched") {
  Ways w;
  w.room.delay = std::chrono::milliseconds(40);   // a room way of 80 ms
  REQUIRE(w.host.start());
  REQUIRE(w.pump([&] { return w.host.state() == State::connected; }));
  REQUIRE(w.guest.start());
  REQUIRE(w.pump([&] { return w.guest.state() == State::connected; }));
  // Three more players without Steam: one through a tap of its own (its bytes are looked at), two straight.
  Tap plain(w.server.port());
  Client c3(config_to(plain.port(), "Malon", nullptr)), c4(config_to(w.server.port(), "Ruto", nullptr)),
      c5(config_to(w.server.port(), "Nabooru", nullptr));
  w.extra = {[&] {
    plain.service();
    c3.service(0);
    c4.service(0);
    c5.service(0);
    plain.service();
    while (c3.next_event() || c4.next_event() || c5.next_event()) {
    }
  }};
  REQUIRE(c3.start());
  REQUIRE(c4.start());
  REQUIRE(c5.start());
  REQUIRE(w.pump([&] { return c3.state() == State::connected && c4.state() == State::connected && c5.state() == State::connected; }));
  w.open_steam_way();
  CHECK(w.guest_peer_port() == w.room.inner_port());
  // The host chats all along: each line reaches the guest once, in order, across the move.
  int said = 0;
  auto next_chat = std::chrono::steady_clock::now();
  const auto chat_and = [&](const std::function<bool()>& done) {
    return [&, done] {
      if (std::chrono::steady_clock::now() >= next_chat && said < 20) {
        CHECK(w.host.send_chat("line " + std::to_string(said++)));
        next_chat += std::chrono::milliseconds(1100);   // (the server lets 5 lines in 5 s through)
      }
      return done();
    };
  };
  w.pump(chat_and([] { return false; }), 8000);
  CHECK(w.guest.way_in_use() == "straight");   // (not 10 s better yet)
  REQUIRE(w.pump(chat_and([&] { return w.guest.way_in_use() == "Steam"; }), 8000));
  REQUIRE(w.pump(chat_and([&] { return w.guest_peer_port() == w.steam.inner_port(); }), 2000));
  w.pump(chat_and([&] { return said >= 20 && w.chats.size() >= 20; }), 12000);
  CHECK(said == 20);
  std::string got;
  for (const std::string& c : w.chats) got += c + "|";
  CAPTURE(got);
  CAPTURE(w.server.session().stats().path_moves);
  CHECK(w.server.session().stats().chat_limited == 0);
  REQUIRE(w.chats.size() == 20);
  for (int i = 0; i < 20; ++i) CHECK(w.chats[static_cast<std::size_t>(i)] == "line " + std::to_string(i));
  CHECK(w.guest.way_in_use() == "Steam");   // (once; no flapping)
  CHECK(w.server.session().stats().path_moves >= 1);
  CHECK_FALSE(w.dropped);
  CHECK(w.guest.state() == State::connected);
  for (const Client* c : {&w.host, &c3, &c4, &c5}) CHECK(c->state() == State::connected);
  CHECK(w.server.session().player_count() == 5);
  CHECK_FALSE(plain.saw("OCM"));   // (no Steam: not one new byte on its way)
  CHECK_FALSE(c3.take_steam_host().has_value());
  const auto text = w.guest.ways_text();
  REQUIRE(text.has_value());
  CAPTURE(*text);
  CHECK(text->find(": using Steam") != std::string::npos);
  for (const std::string& line : w.log) {
    CAPTURE(line);
    CHECK(line.find("127.0.0.1") == std::string::npos);
    CHECK(line.find(std::to_string(w.steam.inner_port())) == std::string::npos);
  }
}

TEST_CASE("steam ways: the way in use cut, play goes on over the other within 2.5 s, no leave, Steam withdrawn: back on the first way") {
  Ways w;
  w.steam.delay = std::chrono::milliseconds(15);   // (never quicker: only silence moves it)
  REQUIRE(w.host.start());
  REQUIRE(w.pump([&] { return w.host.state() == State::connected; }));
  REQUIRE(w.guest.start());
  REQUIRE(w.pump([&] { return w.guest.state() == State::connected; }));
  w.open_steam_way();
  w.pump([] { return false; }, 3000);
  REQUIRE(w.guest.way_in_use() == "straight");
  // The room way is cut (both directions).
  w.room.cut = true;
  auto cut_at = std::chrono::steady_clock::now();
  REQUIRE(w.pump([&] { return w.guest.way_in_use() == "Steam"; }, 4000));
  REQUIRE(w.pump([&] { return w.guest_peer_port() == w.steam.inner_port(); }, 1000));
  CHECK(std::chrono::steady_clock::now() - cut_at <= std::chrono::milliseconds(2500));
  CHECK(w.host.send_chat("after the cut"));
  REQUIRE(w.pump([&] { return !w.chats.empty(); }, 2000));
  CHECK(w.chats.back() == "after the cut");
  // Now the Steam way is cut and the room is back: back on the room.
  w.pump([] { return false; }, 1000);
  w.room.cut = false;
  w.steam.cut = true;
  cut_at = std::chrono::steady_clock::now();
  REQUIRE(w.pump([&] { return w.guest.way_in_use() == "straight"; }, 4000));
  REQUIRE(w.pump([&] { return w.guest_peer_port() == w.room.inner_port(); }, 1000));
  CHECK(std::chrono::steady_clock::now() - cut_at <= std::chrono::milliseconds(2500));
  CHECK(w.host.send_chat("after the second cut"));
  REQUIRE(w.pump([&] { return w.chats.size() == 2; }, 2000));
  // On Steam again (silence), then the host's helper goes: the server withdraws the way and sends on the room again,
  // so does the guest.
  w.steam.cut = false;
  w.pump([] { return false; }, 1500);
  w.room.cut = true;
  REQUIRE(w.pump([&] { return w.guest.way_in_use() == "Steam" && w.guest_peer_port() == w.steam.inner_port(); }, 4000));
  w.room.cut = false;
  w.server.session().set_steam_member(0, 0);
  w.server.session().set_steam_host(0);
  REQUIRE(w.pump([&] { return w.guest_peer_port() == w.room.inner_port() && !w.guest.ways_text().has_value(); }, 2000));
  w.steam.cut = true;   // (that way is gone for good)
  CHECK(w.host.send_chat("after the withdraw"));
  REQUIRE(w.pump([&] { return w.chats.size() == 3; }, 3000));
  CHECK_FALSE(w.dropped);
  CHECK(w.guest.state() == State::connected);
  CHECK(w.server.session().player_count() == 2);
}

TEST_CASE("steam ways: after a drop the guest tries its first way, then its Steam way, and joins again over Steam") {
  Ways w(1500);
  REQUIRE(w.host.start());
  REQUIRE(w.pump([&] { return w.host.state() == State::connected; }));
  REQUIRE(w.guest.start());
  REQUIRE(w.pump([&] { return w.guest.state() == State::connected; }));
  w.open_steam_way();
  w.pump([] { return false; }, 1500);
  w.room.cut = w.steam.cut = true;
  REQUIRE(w.pump([&] { return w.dropped; }, 6000));
  w.steam.cut = false;   // (the room stays cut)
  REQUIRE(w.pump([&] { return w.guest.state() == State::connected; }, 30000));
  CHECK(std::find(w.log.begin(), w.log.end(), "coop: net: trying to join again over the Steam way") != w.log.end());
  bool over_steam = false;
  for (coop::server::ConnectionId id = 1; id < 32; ++id) {
    const auto a = w.server.peer_address(id);
    if (a && a->port == w.steam.inner_port()) over_steam = true;
  }
  CHECK(over_steam);
}

TEST_CASE("steam ways: a moved guest's Steam way re-ported by the host's helper: the server follows the new port, never back alone") {
  Ways w;
  w.steam.delay = std::chrono::milliseconds(15);
  REQUIRE(w.host.start());
  REQUIRE(w.pump([&] { return w.host.state() == State::connected; }));
  REQUIRE(w.guest.start());
  REQUIRE(w.pump([&] { return w.guest.state() == State::connected; }));
  w.open_steam_way();
  w.pump([] { return false; }, 1500);
  w.room.cut = true;   // (silence: onto the Steam way)
  REQUIRE(w.pump([&] { return w.guest.way_in_use() == "Steam" && w.guest_peer_port() == w.steam.inner_port(); }, 4000));
  const auto id = w.guest_id();
  REQUIRE(id.has_value());
  // The host's helper now names another port for the same member (the old one gone).
  constexpr std::uint16_t kNewPort = 9;
  w.server.session().set_steam_member(w.steam.inner_port(), 0);
  w.server.session().set_steam_member(kNewPort, kGuestMember);
  w.server.service(1);
  const auto a = w.server.peer_address(*id);
  REQUIRE(a.has_value());
  CHECK(a->host == ENET_HOST_TO_NET_32(0x7f000001u));
  CHECK(a->port == kNewPort);
  CHECK(w.guest.way_in_use() == "Steam");
}

// Addendum 0151: a relay join ("room") goes on Steam as soon as it answers, though slower, and back on the room when
// Steam is cut; after a drop on Steam, the room is tried first and Steam is not moved onto again
// (fix-owner-online-kick-rejoin-loop-0152).
TEST_CASE("steam ways: Steam first: room 20 ms, Steam 60 ms: on Steam at once, 20 chats once each in order, Steam cut: room within 2.5 s") {
  Ways w(0, "room");
  w.room.delay = std::chrono::milliseconds(10);
  w.steam.delay = std::chrono::milliseconds(30);
  REQUIRE(w.host.start());
  REQUIRE(w.pump([&] { return w.host.state() == State::connected; }));
  REQUIRE(w.guest.start());
  REQUIRE(w.pump([&] { return w.guest.state() == State::connected; }));
  CHECK(w.guest.way_in_use().empty());   // (the join went over the room, as today: no Steam before WELCOME)
  w.open_steam_way();
  int said = 0;
  auto next_chat = std::chrono::steady_clock::now();
  const auto chat_and = [&](const std::function<bool()>& done) {
    return [&, done] {
      if (std::chrono::steady_clock::now() >= next_chat && said < 20) {
        CHECK(w.host.send_chat("line " + std::to_string(said++)));
        next_chat += std::chrono::milliseconds(1100);
      }
      return done();
    };
  };
  REQUIRE(w.pump(chat_and([&] { return w.guest.way_in_use() == "Steam"; }), 4000));
  REQUIRE(w.pump(chat_and([&] { return w.guest_peer_port() == w.steam.inner_port(); }), 2000));
  w.pump(chat_and([&] { return said >= 20 && w.chats.size() >= 20; }), 26000);
  CHECK(said == 20);
  REQUIRE(w.chats.size() == 20);
  for (int i = 0; i < 20; ++i) CHECK(w.chats[static_cast<std::size_t>(i)] == "line " + std::to_string(i));
  CHECK(w.guest.way_in_use() == "Steam");   // (the room stays quicker: no move back)
  CHECK(w.server.session().stats().path_moves == 1);
  const auto said_first = std::any_of(w.log.begin(), w.log.end(), [](const std::string& l) {
    return l.find(": using Steam (Steam first)") != std::string::npos;
  });
  CHECK(said_first);
  // Steam cut: back on the room within 2.5 s, play goes on.
  w.steam.cut = true;
  const auto cut_at = std::chrono::steady_clock::now();
  REQUIRE(w.pump([&] { return w.guest.way_in_use() == "room" && w.guest_peer_port() == w.room.inner_port(); }, 4000));
  CHECK(std::chrono::steady_clock::now() - cut_at <= std::chrono::milliseconds(2500));
  CHECK(std::find(w.log.begin(), w.log.end(), "coop: net: Steam way lost: back on room") != w.log.end());
  CHECK(w.host.send_chat("after the cut"));
  REQUIRE(w.pump([&] { return w.chats.size() == 21; }, 2000));
  CHECK(w.chats.back() == "after the cut");
  CHECK_FALSE(w.dropped);
  CHECK(w.guest.state() == State::connected);
  CHECK(w.server.session().player_count() == 2);
  for (const std::string& line : w.log) {
    CAPTURE(line);
    CHECK(line.find("127.0.0.1") == std::string::npos);
    CHECK(line.find(std::to_string(w.steam.inner_port())) == std::string::npos);
  }
}

// fix-owner-online-kick-rejoin-loop-0152 (v0.15.1: "kicked and joining over and over"): a drop while on Steam rejoins
// over the room first, and the Steam way offered again is not moved onto (v0.15.1 rejoined over Steam, the way that
// dropped it, with no room left to fall back to).
TEST_CASE("steam ways: Steam first: a drop while on Steam rejoins over the room and stays off Steam") {
  Ways w(1500, "room");
  REQUIRE(w.host.start());
  REQUIRE(w.pump([&] { return w.host.state() == State::connected; }));
  REQUIRE(w.guest.start());
  REQUIRE(w.pump([&] { return w.guest.state() == State::connected; }));
  w.open_steam_way();
  REQUIRE(w.pump([&] { return w.guest.way_in_use() == "Steam" && w.guest_peer_port() == w.steam.inner_port(); }, 4000));
  w.room.cut = w.steam.cut = true;
  REQUIRE(w.pump([&] { return w.dropped; }, 6000));
  const std::size_t from = w.log.size();
  w.room.cut = w.steam.cut = false;   // (both ways work again: the first try decides)
  REQUIRE(w.pump([&] { return w.guest.state() == State::connected; }, 30000));
  const auto said = [&](const std::string& start) {
    return std::any_of(w.log.begin(), w.log.end(), [&](const std::string& l) { return l.rfind(start, 0) == 0; });
  };
  CHECK(said("coop: net: the connection ended on its Steam way ("));
  CHECK(std::find(w.log.begin() + static_cast<std::ptrdiff_t>(from), w.log.end(),
                  "coop: net: trying to join again over the Steam way") == w.log.end());
  // Steam stays open and answers; the helper's link port again (set_steam_way above gave 0): STEAM_HERE goes, the server
  // offers its Steam way again, and the session stays on the room all the same.
  w.guest.set_steam_link_port(27996);
  CHECK(w.pump([&] { return said("coop: net: the host's server offered a Steam way: not used"); }, 6000));
  w.pump([] { return false; }, 3000);
  CHECK(w.guest.way_in_use() != "Steam");
  CHECK(w.guest_peer_port() == w.room.inner_port());
  bool over_steam = false;
  for (coop::server::ConnectionId id = 1; id < 32; ++id) {
    const auto a = w.server.peer_address(id);
    if (a && a->port == w.steam.inner_port()) over_steam = true;
  }
  CHECK_FALSE(over_steam);
  CHECK(w.guest.state() == State::connected);
}
