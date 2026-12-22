// The real server on 127.0.0.1 with clients written in raw ENet.
// Single-threaded: the test pumps the server and every client in turn.

#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <ostream>
#include <string>
#include <thread>
#include <vector>

#include <enet/enet.h>

#include "coop/net/enet_path.hpp"
#include "coop/net/enet_waiting.hpp"
#include "coop/protocol/codec.hpp"
#include "coop/protocol/join_password.hpp"
#include "coop/protocol/traffic_crypto.hpp"
#include "enet_server.hpp"
#include "host_service.hpp"

using namespace coop::protocol;
using namespace coop::server;

namespace {

struct Received {
  std::uint8_t channel;
  Message message;
};

// Every session has a join password and encrypted traffic (docs/protocol.md
// "Encrypted traffic"): each test server gets this one.
constexpr const char* kTestPassword = "test-pass";

ServerOptions server_options() {
  ServerOptions options;
  options.port = 0;  // any free port
  options.bind = 0x7F000001u;  // 127.0.0.1 only: a test listens on no other address
  options.session.join_password = kTestPassword;
  options.session.seed_gate = false;  // (these raw games send no MOD_LIST; the gate's own tests are in session_test)
  return options;
}

// A game in raw ENet that does what the real one does: offers a key share in
// HELLO, answers the JOIN_CHALLENGE with the proof of `password`, and seals
// and opens everything after it.
struct Client {
  ENetHost* host = nullptr;
  ENetPeer* peer = nullptr;
  bool connected = false;
  bool disconnected = false;
  enet_uint32 disconnect_data = 0;  // the server's disconnect code (coop/net/enet_path.hpp)
  std::vector<Received> inbox;
  std::string password = kTestPassword;
  std::optional<KeyPair> keys;
  std::vector<std::uint8_t> hello_bytes;
  std::unique_ptr<TrafficCipher> cipher;

  // The bytes for the wire: sealed once keyed.
  std::vector<std::uint8_t> wire(std::uint8_t channel, std::vector<std::uint8_t> plain) {
    if (cipher == nullptr) return plain;
    auto sealed = cipher->seal(channel, plain);
    REQUIRE(sealed.has_value());
    return *sealed;
  }

  Client() { host = enet_host_create(nullptr, 1, kChannelCount, 0, 0); }
  ~Client() {
    if (host != nullptr) enet_host_destroy(host);
  }

  void connect(std::uint16_t port) {
    ENetAddress address{};
    enet_address_set_host_ip(&address, "127.0.0.1");
    address.port = port;
    peer = enet_host_connect(host, &address, kChannelCount, 0);
  }

  void send(const Message& m, std::uint8_t channel) {
    std::optional<std::vector<std::uint8_t>> bytes;
    if (const auto* hello = std::get_if<Hello>(&m)) {
      Hello offered = *hello;
      keys.emplace(KeyPair::generate());
      offered.key_share = keys->share();
      bytes = encode(Message{offered});
      REQUIRE(bytes.has_value());
      hello_bytes = *bytes;
    } else {
      bytes = encode(m);
    }
    REQUIRE(bytes.has_value());
    bytes = wire(channel, std::move(*bytes));
    enet_uint32 flags = channel <= kChannelOwnership ? static_cast<enet_uint32>(ENET_PACKET_FLAG_RELIABLE) : 0u;
    ENetPacket* p = enet_packet_create(bytes->data(), bytes->size(), flags);
    REQUIRE(enet_peer_send(peer, channel, p) == 0);
  }

  void pump() {
    ENetEvent ev;
    while (enet_host_service(host, &ev, 0) > 0) {
      if (ev.type == ENET_EVENT_TYPE_CONNECT) connected = true;
      if (ev.type == ENET_EVENT_TYPE_DISCONNECT) disconnected = true, disconnect_data = ev.data;
      if (ev.type == ENET_EVENT_TYPE_RECEIVE) {
        Message m;
        std::span<const std::uint8_t> b(ev.packet->data, ev.packet->dataLength);
        std::vector<std::uint8_t> plain;
        if (cipher != nullptr) {
          if (cipher->open(ev.channelID, b, plain) == OpenError::none) {
            b = plain;
          } else if (decode(b, m) != Error::none || !std::holds_alternative<Refused>(m)) {
            enet_packet_destroy(ev.packet);  // only a wrong password's REFUSED comes plain
            continue;
          }
        }
        if (decode(b, m) == Error::none && cipher == nullptr && keys) {
          if (const auto* challenge = std::get_if<JoinChallenge>(&m)) {
            REQUIRE(challenge->key_share.has_value());
            auto derived = derive_traffic_keys(*keys, *challenge->key_share, password, hello_bytes,
                                               b, /*is_server=*/false);
            REQUIRE(derived.has_value());
            const auto proof = encode(Message{JoinProof{
                join_proof(password, challenge->nonce, keys->share(), *challenge->key_share)}});
            REQUIRE(proof.has_value());
            ENetPacket* p = enet_packet_create(proof->data(), proof->size(), ENET_PACKET_FLAG_RELIABLE);
            REQUIRE(enet_peer_send(peer, kChannelSession, p) == 0);
            cipher = std::make_unique<TrafficCipher>(*derived);
            keys.reset();
            enet_packet_destroy(ev.packet);
            continue;
          }
        }
        if (decode(b, m) == Error::none &&
            check_received(m, Sender::server, ev.channelID) == Error::none) {
          inbox.push_back({ev.channelID, m});
        }
        enet_packet_destroy(ev.packet);
      }
    }
  }

  template <typename T>
  const T* find() const {
    for (const Received& r : inbox) {
      if (const auto* m = std::get_if<T>(&r.message)) return m;
    }
    return nullptr;
  }
};

Hello hello_from(const std::string& nickname) {
  Hello h;
  h.build_id = "loopback test";
  h.game_build_id = "e0f3ccfaf50065ae";
  h.game_version = "1.1.1";
  h.nickname = nickname;
  return h;
}

// A clock a test steps one millisecond a pump, for a test that checks how
// long something took: a test starved of CPU (ctest -j8 during a build) then
// sees the same simulated times as an idle one. The server reads it through
// ServerOptions::now_us; ENet's clock is one for the whole process, and
// enet_time_set before every service puts it on ours.
struct SimClock {
  std::uint64_t ms = 100'000;  // ENet reads a time of 0 as "not set"
  void step() { ++ms; }
  // ENet's clock runs on by the real time inside each call, and ENet stamps what it sends late in the call (its
  // flush). Set back to `ms` at the next call, it took every answer that came sooner than that as older than its
  // send and threw it away (protocol.c enet_protocol_handle_acknowledge: serviceTime < receivedSentTime); on a slow
  // runner (asan, ctest -j) that was every ack, until ENet timed the peers out (Build full 42dea6a39: small path,
  // other_drops 1 for all three joiners). So ENet's clock is `ms` plus all it ran on inside its calls so far
  // (after() each call), and never goes back; the games' own clock (us()) stays the stepped `ms`.
  std::uint64_t enet_ahead = 0;
  void enet() const { enet_time_set(static_cast<enet_uint32>(ms + enet_ahead)); }
  void after() {
    const std::uint64_t seen = enet_time_get();
    if (seen > ms + enet_ahead) enet_ahead = seen - ms;
  }
  std::function<std::uint64_t()> us() const {
    return [this] { return ms * 1000u; };
  }
};

// Pumps everything until `done` or two seconds pass (on `clock` if given).
bool pump_until(EnetServer& server, std::vector<Client*> clients,
                const std::function<bool()>& done, SimClock* clock = nullptr) {
  if (clock != nullptr) {
    const std::uint64_t end = clock->ms + 2000;
    while (clock->ms < end) {
      clock->step();
      clock->enet();
      server.service(0);
      clock->after();
      for (Client* c : clients) {
        clock->enet();
        c->pump();
        clock->after();
      }
      if (done()) return true;
    }
    return false;
  }
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < deadline) {
    server.service(1);
    for (Client* c : clients) c->pump();
    if (done()) return true;
  }
  return false;
}

struct EnetLife {
  EnetLife() { REQUIRE(enet_initialize() == 0); }
  ~EnetLife() { enet_deinitialize(); }
};

}  // namespace

TEST_CASE("loopback: two clients join, relay, ping and leave over real ENet") {
  EnetLife enet;
  ServerOptions options = server_options();
  EnetServer server(options);
  REQUIRE(server.start());
  std::uint16_t port = server.port();
  REQUIRE(port != 0);

  Client a;
  Client b;
  REQUIRE(a.host != nullptr);
  REQUIRE(b.host != nullptr);
  a.connect(port);
  REQUIRE(pump_until(server, {&a}, [&] { return a.connected; }));
  a.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_until(server, {&a}, [&] { return a.find<Welcome>() != nullptr; }));
  CHECK(a.find<Welcome>()->player_number == 1);

  b.connect(port);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.connected; }));
  b.send(hello_from("Zelda"), kChannelSession);
  REQUIRE(pump_until(server, {&a, &b}, [&] {
    return b.find<Welcome>() != nullptr && a.find<PlayerJoined>() != nullptr;
  }));
  const Welcome* wb = b.find<Welcome>();
  CHECK(wb->player_number == 2);
  REQUIRE(wb->players.size() == 1);
  CHECK(wb->players[0] == PlayerInfo{1, "Link"});
  CHECK(*a.find<PlayerJoined>() == PlayerJoined{2, "Zelda"});

  // A sample on channel 3 and a chat line on channel 0 reach the other
  // player with the sender's number written in.
  PlayerSample sample;
  sample.time = {1000, 1};
  sample.position = Vec3{4.0f, 5.0f, 6.0f};
  a.send(sample, kChannelPlayerSamples);
  a.send(Chat{0, "hey"}, kChannelSession);
  a.send(Ping{31337}, kChannelSession);
  REQUIRE(pump_until(server, {&a, &b}, [&] {
    return b.find<PlayerSample>() != nullptr && b.find<Chat>() != nullptr;
  }));
  for (const Received& r : b.inbox) {
    if (const auto* s = std::get_if<PlayerSample>(&r.message)) {
      CHECK(r.channel == kChannelPlayerSamples);
      CHECK(s->player_number == 1);
      CHECK(s->position == sample.position);
    }
    if (const auto* c = std::get_if<Chat>(&r.message)) {
      CHECK(r.channel == kChannelSession);
      CHECK(*c == Chat{1, "hey"});
    }
  }
  CHECK(a.find<Chat>() == nullptr);  // not echoed back

  // Our PING is answered; the server's own PINGs arrive too.
  bool answered = pump_until(server, {&a, &b}, [&] {
    for (const Received& r : a.inbox) {
      if (const auto* p = std::get_if<Pong>(&r.message);
          p != nullptr && p->ping_sender_time_us == 31337) {
        return a.find<Ping>() != nullptr;
      }
    }
    return false;
  });
  CHECK(answered);

  // A spoofed chat line is dropped, never relayed.
  std::size_t b_before = b.inbox.size();
  a.send(Chat{2, "spoof"}, kChannelSession);
  REQUIRE(pump_until(server, {&a, &b}, [&] {
    return server.session().stats().errors(Error::wrong_sender) == 1;
  }));
  for (std::size_t i = b_before; i < b.inbox.size(); ++i) {
    CHECK(!std::holds_alternative<Chat>(b.inbox[i].message));
  }

  // Player 1 leaves cleanly; player 2 is told.
  enet_peer_disconnect(a.peer, 0);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.find<PlayerLeft>() != nullptr; }));
  CHECK(*b.find<PlayerLeft>() == PlayerLeft{1, LeaveReason::left});
  CHECK(server.session().player_count() == 1);
}

TEST_CASE("loopback: a wrong protocol version gets REFUSED and is disconnected") {
  EnetLife enet;
  ServerOptions options = server_options();
  EnetServer server(options);
  REQUIRE(server.start());

  Client c;
  c.connect(server.port());
  REQUIRE(pump_until(server, {&c}, [&] { return c.connected; }));
  const std::uint8_t raw[] = {1, 0, 2, 0, 99, 0};  // HELLO, version 99: never this build's
  ENetPacket* p = enet_packet_create(raw, sizeof raw, ENET_PACKET_FLAG_RELIABLE);
  REQUIRE(enet_peer_send(c.peer, kChannelSession, p) == 0);
  REQUIRE(pump_until(server, {&c}, [&] { return c.disconnected; }));
  const Refused* refused = c.find<Refused>();
  REQUIRE(refused != nullptr);
  CHECK(refused->reason == RefuseReason::wrong_protocol_version);
  CHECK(server.session().player_count() == 0);
}

TEST_CASE("loopback: a packet longer than any message is thrown away by ENet unread") {
  EnetLife enet;
  ServerOptions options = server_options();
  EnetServer server(options);
  REQUIRE(server.start());

  Client c;
  c.connect(server.port());
  REQUIRE(pump_until(server, {&c}, [&] { return c.connected; }));
  c.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_until(server, {&c}, [&] { return c.find<Welcome>() != nullptr; }));

  // 100 kB in fragments, more than a u16 body length can say. Unreliable
  // fragments, so ENet does not send them again and again, and their loss
  // does not hold up the PING behind them.
  std::vector<std::uint8_t> big(100'000, 0);
  big[0] = static_cast<std::uint8_t>(MessageType::test_payload);
  ENetPacket* p =
      enet_packet_create(big.data(), big.size(), ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT);
  REQUIRE(enet_peer_send(c.peer, kChannelPlayerSamples, p) == 0);
  // Out on its own: ENet throws away the rest of a datagram after a fragment
  // it refuses, and the PING must not share one.
  enet_host_flush(c.host);
  c.send(Ping{5}, kChannelSession);
  REQUIRE(pump_until(server, {&c}, [&] { return c.find<Pong>() != nullptr; }));
  auto settle = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
  while (std::chrono::steady_clock::now() < settle) {
    server.service(1);
    c.pump();
  }
  // Had ENet put it together, the session would have counted it refused.
  CHECK(server.session().stats().dropped() == 0);
  CHECK(server.session().player_count() == 1);
  CHECK_FALSE(c.disconnected);
}

TEST_CASE("loopback: a fifth half-open connection from one address is cut at once") {
  EnetLife enet;
  ServerOptions options = server_options();
  EnetServer server(options);
  REQUIRE(server.start());

  // All at the same moment, as the one-PC 4-client test does.
  Client clients[5];
  for (Client& c : clients) c.connect(server.port());
  std::vector<Client*> all;
  for (Client& c : clients) all.push_back(&c);
  auto cut = [&] {
    int n = 0;
    for (Client& c : clients) n += c.disconnected ? 1 : 0;
    return n;
  };
  REQUIRE(pump_until(server, all, [&] {
    int connected = 0;
    for (Client& c : clients) connected += c.connected ? 1 : 0;
    return connected == 5 && cut() == 1;
  }));
  CHECK(server.session().stats().half_open_limited == 1);

  // The 4 left send HELLO and are all let in.
  const char* names[] = {"Link", "Zelda", "Saria", "Darunia"};
  std::vector<Client*> kept;
  for (Client& c : clients) {
    if (!c.disconnected) kept.push_back(&c);
  }
  REQUIRE(kept.size() == 4);
  for (std::size_t i = 0; i < kept.size(); ++i) {
    kept[i]->send(hello_from(names[i]), kChannelSession);
  }
  REQUIRE(pump_until(server, kept, [&] { return server.session().player_count() == 4; }));
  for (Client* c : kept) CHECK(c->find<Welcome>() != nullptr);
  CHECK(cut() == 1);
  CHECK(server.session().stats().half_open_limited == 1);
}

TEST_CASE("loopback: three clients share a flag through the host and join a partner") {
  EnetLife enet;
  ServerOptions options = server_options();
  EnetServer server(options);
  REQUIRE(server.start());

  Client a;
  Client b;
  Client c;
  std::vector<Client*> all{&a, &b, &c};
  const char* names[] = {"Link", "Zelda", "Saria"};
  // One at a time, so the numbers are 1, 2 and 3 in order.
  for (std::size_t i = 0; i < all.size(); ++i) {
    Client* cl = all[i];
    cl->connect(server.port());
    REQUIRE(pump_until(server, all, [&] { return cl->connected; }));
    cl->send(hello_from(names[i]), kChannelSession);
    REQUIRE(pump_until(server, all, [&] {
      return cl->find<Welcome>() != nullptr && cl->find<FlagSnapshot>() != nullptr;
    }));
    CHECK(cl->find<Welcome>()->player_number == i + 1);
    REQUIRE(cl->find<Host>() != nullptr);
    CHECK(*cl->find<Host>() == Host{1});
    CHECK(*cl->find<FlagSnapshot>() == FlagSnapshot{0, 1, {}});
  }

  // Player 2 sets a flag: it goes to the host (player 1) only.
  const FlagEntry chest{flag_hash("chest"), 3, FlagKind::boolean, 1};
  const FlagEntry chest64{FlagKey::key64_flag(0x2fa4c1d09b7e6a35ull), FlagKind::boolean, 1};
  b.send(FlagSet{0, {chest, chest64}}, kChannelProgress);
  REQUIRE(pump_until(server, all, [&] { return a.find<FlagSet>() != nullptr; }));
  CHECK(*a.find<FlagSet>() == FlagSet{2, {chest, chest64}});
  // The host answers with the state, which reaches everyone else.
  a.send(FlagState{0, {chest, chest64}}, kChannelProgress);
  REQUIRE(pump_until(server, all, [&] {
    return b.find<FlagState>() != nullptr && c.find<FlagState>() != nullptr;
  }));
  CHECK(*b.find<FlagState>() == FlagState{1, {chest, chest64}});
  CHECK(*c.find<FlagState>() == FlagState{1, {chest, chest64}});
  CHECK(b.find<FlagSet>() == nullptr);
  CHECK(c.find<FlagSet>() == nullptr);
  CHECK(a.find<FlagState>() == nullptr);

  // Player 3 asks to join player 2, who accepts.
  c.send(JoinPartner{0, 2, 41, JoinKind::request, std::nullopt}, kChannelSession);
  REQUIRE(pump_until(server, all, [&] { return b.find<JoinPartner>() != nullptr; }));
  const JoinPartner ask = *b.find<JoinPartner>();
  CHECK(ask.player_number == 3);
  CHECK(ask.request_id == 41);
  CHECK(ask.kind == JoinKind::request);
  JoinTarget where{"spot04", {10.0f, 0.0f, -2.5f}, {0.0f, 0.0f, 0.0f, 1.0f}};
  b.send(JoinPartner{0, 3, 41, JoinKind::accept, where}, kChannelSession);
  REQUIRE(pump_until(server, all, [&] { return c.find<JoinPartner>() != nullptr; }));
  CHECK(*c.find<JoinPartner>() == JoinPartner{2, 3, 41, JoinKind::accept, where});
  CHECK(a.find<JoinPartner>() == nullptr);

  // Asking for a player who is not there is refused by the server.
  c.inbox.clear();
  c.send(JoinPartner{0, 4, 42, JoinKind::request, std::nullopt}, kChannelSession);
  REQUIRE(pump_until(server, all, [&] { return c.find<JoinPartner>() != nullptr; }));
  const JoinPartner no = *c.find<JoinPartner>();
  CHECK(no.player_number == 4);
  CHECK(no.request_id == 42);
  CHECK(no.kind == JoinKind::refuse);
  CHECK(no.reason == JoinRefuseReason::not_there);

  // The host leaves: player 2 hosts, and the flag stays on the server.
  b.inbox.clear();
  c.inbox.clear();
  enet_peer_disconnect(a.peer, 0);
  REQUIRE(pump_until(server, all, [&] {
    return b.find<Host>() != nullptr && c.find<Host>() != nullptr;
  }));
  CHECK(*b.find<Host>() == Host{2});
  CHECK(*c.find<Host>() == Host{2});
  CHECK(server.session().flag_count() == 2);

  Client d;
  all.push_back(&d);
  d.connect(server.port());
  REQUIRE(pump_until(server, all, [&] { return d.connected; }));
  d.send(hello_from("Darunia"), kChannelSession);
  REQUIRE(pump_until(server, all, [&] { return d.find<FlagSnapshot>() != nullptr; }));
  CHECK(*d.find<Host>() == Host{2});
  CHECK(*d.find<FlagSnapshot>() == FlagSnapshot{0, 1, {chest, chest64}});
  CHECK(server.session().stats().flag_relayed == 2);
  CHECK(server.session().stats().join_relayed == 2);
  CHECK(server.session().stats().join_not_there == 1);
  CHECK(server.session().stats().dropped() == 0);
}

// Full-size messages of 64-bit keys (3600 entries, 65 KB, about 48 ENet
// fragments) both ways. ENet 1.3
// shifts `1 << 31` on an int for the 32nd fragment; the sanitizer build
// passes this only because cmake/enet.cmake turns off that one check.
TEST_CASE("loopback: a host's full-size snapshot reaches a joiner in full-size parts") {
  EnetLife enet;
  ServerOptions options = server_options();
  EnetServer server(options);
  REQUIRE(server.start());

  Client host;
  std::vector<Client*> all{&host};
  host.connect(server.port());
  REQUIRE(pump_until(server, all, [&] { return host.connected; }));
  host.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_until(server, all, [&] { return host.find<FlagSnapshot>() != nullptr; }));
  REQUIRE(host.find<Host>() != nullptr);
  CHECK(*host.find<Host>() == Host{1});

  // Two full parts from the host, then one full FLAG_STATE.
  std::vector<FlagEntry> table;
  for (std::uint32_t i = 0; i < 2 * kMaxFlagEntries; ++i) {
    table.push_back(FlagEntry{FlagKey::key64_flag(0x8000'0000'0000'0000ull + i),
                              FlagKind::boolean, i & 1u});
  }
  const auto parts = split_snapshot(table);
  REQUIRE(parts.has_value());
  REQUIRE(parts->size() == 2);
  for (const FlagSnapshot& part : *parts) {
    CHECK(part.flags.size() == kMaxFlagEntries);
    host.send(part, kChannelProgress);
  }
  REQUIRE(pump_until(server, all, [&] {
    return server.session().flag_count() == table.size();
  }));

  Client joiner;
  all.push_back(&joiner);
  joiner.connect(server.port());
  REQUIRE(pump_until(server, all, [&] { return joiner.connected; }));
  joiner.send(hello_from("Zelda"), kChannelSession);
  std::vector<FlagEntry> got;
  REQUIRE(pump_until(server, all, [&] {
    got.clear();
    bool last = false;
    for (const Received& r : joiner.inbox) {
      if (const auto* p = std::get_if<FlagSnapshot>(&r.message)) {
        got.insert(got.end(), p->flags.begin(), p->flags.end());
        last = last || p->part + 1u == p->part_count;
      }
    }
    return last;
  }));
  CHECK(got == table);

  std::vector<FlagEntry> changed(table.begin(), table.begin() + kMaxFlagEntries);
  for (FlagEntry& e : changed) e.value ^= 1u;
  host.send(FlagState{0, changed}, kChannelProgress);
  REQUIRE(pump_until(server, all, [&] { return joiner.find<FlagState>() != nullptr; }));
  CHECK(*joiner.find<FlagState>() == FlagState{1, changed});
  CHECK(server.session().stats().dropped() == 0);
}

TEST_CASE("loopback: a dropped client showing its rejoin token is back in within 2 s") {
  EnetLife enet;
  SimClock clock;  // "within 2 s" is checked on it, not on a busy PC's clock
  clock.enet();
  ServerOptions options = server_options();
  options.now_us = clock.us();
  EnetServer server(options);
  REQUIRE(server.start());

  auto killed = std::make_unique<Client>();
  Client zelda;
  killed->connect(server.port());
  zelda.connect(server.port());
  REQUIRE(pump_until(server, {killed.get(), &zelda},
                     [&] { return killed->connected && zelda.connected; }, &clock));
  killed->send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_until(
      server, {killed.get()}, [&] { return killed->find<RejoinToken>() != nullptr; }, &clock));
  const RejoinTokenBytes token = killed->find<RejoinToken>()->token;
  zelda.send(hello_from("Zelda"), kChannelSession);
  REQUIRE(pump_until(server, {&zelda}, [&] { return zelda.find<Welcome>() != nullptr; }, &clock));

  // Killed: the ENet host goes away without a word to the server.
  killed.reset();
  const std::uint64_t kill_time = clock.ms;

  // Straight away the name still belongs to a player heard just now.
  Client early;
  early.connect(server.port());
  REQUIRE(pump_until(server, {&early, &zelda}, [&] { return early.connected; }, &clock));
  early.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_until(server, {&early, &zelda}, [&] { return early.disconnected; }, &clock));
  const Refused* refused = early.find<Refused>();
  REQUIRE(refused != nullptr);
  CHECK(refused->reason == RefuseReason::name_taken);

  while (clock.ms - kill_time < 1050) {
    clock.step();
    clock.enet();
    server.service(0);
    clock.after();
    clock.enet();
    zelda.pump();
    clock.after();
  }
  // Issue 163: a second later, a connection without the token (a restarted
  // build, or another player behind the same address) is still refused.
  Client no_token;
  no_token.connect(server.port());
  REQUIRE(pump_until(server, {&no_token, &zelda}, [&] { return no_token.connected; }, &clock));
  no_token.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_until(server, {&no_token, &zelda}, [&] { return no_token.disconnected; }, &clock));
  REQUIRE(no_token.find<Refused>() != nullptr);
  CHECK(no_token.find<Refused>()->reason == RefuseReason::name_taken);
  CHECK(server.session().stats().rejoin_no_token == 1);

  // The same game, reconnecting with its token, takes the old place.
  Client restarted;
  restarted.connect(server.port());
  REQUIRE(pump_until(server, {&restarted, &zelda}, [&] { return restarted.connected; }, &clock));
  restarted.send(RejoinClaim{token}, kChannelSession);
  restarted.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_until(server, {&restarted, &zelda}, [&] {
    return restarted.find<Welcome>() != nullptr && zelda.find<PlayerJoined>() != nullptr;
  }, &clock));
  const std::uint64_t back_after = clock.ms - kill_time;
  CHECK(back_after < 2000);
  CHECK(restarted.find<Welcome>()->player_number == 1);
  REQUIRE(zelda.find<PlayerLeft>() != nullptr);
  CHECK(*zelda.find<PlayerLeft>() == PlayerLeft{1, LeaveReason::timed_out});
  CHECK(*zelda.find<PlayerJoined>() == PlayerJoined{1, "Link"});
  CHECK(server.session().player_count() == 2);
  CHECK(server.session().stats().rejoined == 1);
}

TEST_CASE("loopback: an older game with ENet's default datagrams gets VPN-safe ones from the server") {
  // Issue 143: the server alone sets the datagram size, so a game built before
  // the fix still gets packets that fit a VPN (Hamachi about 1404 bytes).
  EnetLife enet;
  ServerOptions options = server_options();
  EnetServer server(options);
  REQUIRE(server.start());

  Client c;  // ENet's default 1392
  c.connect(server.port());
  REQUIRE(pump_until(server, {&c}, [&] { return c.connected; }));
  CHECK(c.peer->mtu == kDatagramBytes);
}

TEST_CASE("loopback: the server sends long samples as unreliable fragments") {
  // Issue 143 review: without ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT, ENet sends
  // a packet on channel 3 or 4 longer than one datagram reliably.
  CHECK(packet_flags(kChannelSession) == ENET_PACKET_FLAG_RELIABLE);
  CHECK(packet_flags(kChannelProgress) == ENET_PACKET_FLAG_RELIABLE);
  CHECK(packet_flags(kChannelOwnership) == ENET_PACKET_FLAG_RELIABLE);
  CHECK(packet_flags(kChannelPlayerSamples) == ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT);
  CHECK(packet_flags(kChannelObjectSamples) == ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT);
  // design-sync-smoothness-0152 P2: the server relays the order-free types unsequenced too (MessageType order_free).
  const auto type = [](MessageType t) { return static_cast<std::uint16_t>(t); };
  constexpr std::uint32_t kFree = ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT | ENET_PACKET_FLAG_UNSEQUENCED;
  CHECK(packet_flags(kChannelPlayerSamples, type(MessageType::player_sample)) == kFree);
  CHECK(packet_flags(kChannelPlayerSamples, type(MessageType::player_pose)) == kFree);
  CHECK(packet_flags(kChannelObjectSamples, type(MessageType::object_sample)) == kFree);
  CHECK(packet_flags(kChannelObjectSamples, type(MessageType::platform_clock)) == kFree);
  CHECK(packet_flags(kChannelVoice, type(MessageType::voice_frame)) == kFree);
  CHECK(packet_flags(kChannelPlayerSamples, type(MessageType::navi_sample)) == ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT);
  CHECK(packet_flags(kChannelObjectSamples, type(MessageType::world_move)) == ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT);
  CHECK(packet_flags(kChannelOwnership, type(MessageType::object_sample)) == ENET_PACKET_FLAG_RELIABLE);
}

namespace {

// UDP between a client and the server that loses some of the client's
// datagrams on the way, as a line over the internet does (issue 175).
class LossyPath {
 public:
  explicit LossyPath(std::uint16_t server_port) {
    outer_ = open();
    inner_ = open();
    ENetAddress got{};
    REQUIRE(enet_socket_get_address(outer_, &got) == 0);
    port_ = got.port;
    REQUIRE(enet_address_set_host_ip(&server_, "127.0.0.1") == 0);
    server_.port = server_port;
  }
  ~LossyPath() {
    enet_socket_destroy(outer_);
    enet_socket_destroy(inner_);
  }
  LossyPath(const LossyPath&) = delete;
  LossyPath& operator=(const LossyPath&) = delete;

  std::uint16_t port() const { return port_; }
  void service() {
    std::uint8_t data[65536];
    ENetBuffer buffer{};
    for (;;) {  // client to server, some lost
      ENetAddress from{};
      buffer.data = data;
      buffer.dataLength = sizeof data;
      const int n = enet_socket_receive(outer_, &from, &buffer, 1);
      if (n <= 0) break;
      client_ = from;
      have_client_ = true;
      if (lose_to_server && lose_to_server(static_cast<std::size_t>(n))) {
        ++lost;
        continue;
      }
      if (hold_to_server) {
        held_.emplace_back(data, data + n);
        continue;
      }
      pass(inner_, server_, data, static_cast<std::size_t>(n));
    }
    for (;;) {  // server to client
      ENetAddress from{};
      buffer.data = data;
      buffer.dataLength = sizeof data;
      const int n = enet_socket_receive(inner_, &from, &buffer, 1);
      if (n <= 0) break;
      if (have_client_) pass(outer_, client_, data, static_cast<std::size_t>(n));
    }
  }

  // What was held (hold_to_server) goes on to the server, the last sent first: a reorder with nothing lost.
  std::size_t release_reversed() {
    const std::size_t n = held_.size();
    for (auto it = held_.rbegin(); it != held_.rend(); ++it) pass(inner_, server_, it->data(), it->size());
    held_.clear();
    return n;
  }

  std::function<bool(std::size_t)> lose_to_server;
  int lost = 0;
  bool hold_to_server = false;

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
  static void pass(ENetSocket out, const ENetAddress& to, std::uint8_t* data, std::size_t n) {
    ENetBuffer b{};
    b.data = data;
    b.dataLength = n;
    enet_socket_send(out, &to, &b, 1);
  }

  ENetSocket outer_ = ENET_SOCKET_NULL;
  ENetSocket inner_ = ENET_SOCKET_NULL;
  ENetAddress server_{};
  ENetAddress client_{};
  bool have_client_ = false;
  std::uint16_t port_ = 0;
  std::vector<std::vector<std::uint8_t>> held_;
};

// Link's pose: about 3.4 KB, three full datagrams and a short one.
PlayerPose link_pose(std::uint32_t sequence) {
  PlayerPose pose;
  pose.skeleton = 7;
  pose.time.sequence = sequence;
  for (std::uint16_t b = 0; b < 200; ++b) {
    PoseBone bone;
    bone.bone = b;
    bone.rotation = static_cast<std::uint32_t>(b % 1023);
    bone.translation = std::array<std::int16_t, 3>{4, 5, 6};
    pose.bones.push_back(bone);
  }
  return pose;
}

void send_fast(Client& c, const Message& m) {
  auto bytes = encode(m);
  REQUIRE(bytes.has_value());
  bytes = c.wire(channel_of(m), std::move(*bytes));
  ENetPacket* p = enet_packet_create(bytes->data(), bytes->size(),
                                     static_cast<enet_uint32>(ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT));
  REQUIRE(enet_peer_send(c.peer, channel_of(m), p) == 0);
}

}  // namespace

TEST_CASE("loopback: a guest's lost pose fragments do not fill the server's 1 MB waiting count (issue 175)") {
  EnetLife enet;
  std::vector<std::string> lines;
  ServerOptions options = server_options();
  options.session.log = [&](const std::string& line) { lines.push_back(line); };
  EnetServer server(options);
  REQUIRE(server.start());
  LossyPath path(server.port());

  Client c;
  c.connect(path.port());
  auto step = [&] {
    path.service();
    server.service(0);
    path.service();
    c.pump();
  };
  auto run_until = [&](const std::function<bool()>& done, int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < end) {
      step();
      if (done()) return true;
    }
    return false;
  };
  REQUIRE(run_until([&] { return c.connected; }, 2000));
  c.send(hello_from("Link"), kChannelSession);
  REQUIRE(run_until([&] { return c.find<Welcome>() != nullptr; }, 2000));

  // Every ninth full datagram lost: every third pose misses a fragment and is
  // thrown away by ENet. 3000 poses: about 3 MB of them, far past the 1 MB cap
  // (some fewer if ENet holds back fast packets on a busy line).
  int big = 0;
  path.lose_to_server = [&big](std::size_t n) { return n > 1000 && ++big % 9 == 0; };
  for (std::uint32_t i = 0; i < 3000; ++i) {
    send_fast(c, link_pose(i));
    step();
  }
  run_until([] { return false; }, 100);
  CHECK(path.lost > 0);
  CHECK(server.mended_bytes() > (std::uint64_t{1} << 20));

  // A reliable PING after it is still taken and answered.
  path.lose_to_server = nullptr;
  c.send(Ping{4242}, kChannelSession);
  CHECK(run_until([&] {
    for (const Received& r : c.inbox) {
      const auto* pong = std::get_if<Pong>(&r.message);
      if (pong != nullptr && pong->ping_sender_time_us == 4242) return true;
    }
    return false;
  }, 2000));

  // One more pose that loses a fragment and stays waiting; then the guest
  // leaves. The drop line has the link from before ENet reset the peer.
  path.lose_to_server = [](std::size_t n) { return n > 1000; };
  send_fast(c, link_pose(5000));
  run_until([] { return false; }, 100);
  path.lose_to_server = nullptr;
  enet_peer_disconnect(c.peer, 0);
  REQUIRE(run_until([&] { return c.disconnected && server.session().player_count() == 0; }, 2000));
  std::string left;
  for (const std::string& line : lines) {
    if (line.find("left: Link") != std::string::npos) left = line;
  }
  CAPTURE(left);
  REQUIRE_FALSE(left.empty());
  CHECK(left.find("round trip 500 ms") == std::string::npos);  // ENet's reset value
  CHECK(left.find("round trip ") != std::string::npos);
  CHECK(left.find("waiting 0 bytes") == std::string::npos);    // the stuck pose counts
}

// HostService (host_service.hpp): coop_server's hosting loop as an object,
// the one the Hookshot module runs on its own thread.
namespace {

HostServiceConfig service_config(std::vector<std::string>* log) {
  HostServiceConfig config;
  config.port = 0;  // any free port
  config.bind = 0x7F000001u;  // 127.0.0.1 only: a test listens on no other address
  config.session.join_password = kTestPassword;
  config.session.seed_gate = false;  // (as server_options)
  if (log != nullptr) config.log = [log](const std::string& line) { log->push_back(line); };
  return config;
}

bool pump_service(HostService& service, std::vector<Client*> clients, const std::function<bool()>& done) {
  auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < deadline) {
    service.service(1);
    for (Client* c : clients) c->pump();
    if (done()) return true;
  }
  return false;
}

bool said(const std::vector<std::string>& log, const std::string& part) {
  for (const auto& line : log) {
    if (line.find(part) != std::string::npos) return true;
  }
  return false;
}

}  // namespace

TEST_CASE("host service: a player joins with the password, the status counts them, stop says the totals") {
  EnetLife enet;
  std::vector<std::string> log;
  HostService service(service_config(&log));
  CHECK(service.status().state == HostState::kOff);
  std::string why;
  REQUIRE(service.start(why));
  CHECK(why.empty());
  const std::uint16_t port = service.port();
  REQUIRE(port != 0);
  CHECK(service.status().state == HostState::kHosting);
  CHECK(service.status().port == port);
  CHECK(said(log, "listening on port " + std::to_string(port) + " (only 127.0.0.1"));
  CHECK(said(log, "players must give the join password to join; the traffic is encrypted"));

  Client a;
  a.connect(port);
  REQUIRE(pump_service(service, {&a}, [&] { return a.connected; }));
  a.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_service(service, {&a}, [&] { return a.find<Welcome>() != nullptr; }));
  CHECK(a.cipher != nullptr);  // the traffic is encrypted
  CHECK(service.status().players == 1);
  // No password, port or invite text in the log beyond what coop_server says.
  for (const auto& line : log) CHECK(line.find(kTestPassword) == std::string::npos);

  service.stop();
  CHECK(service.status().state == HostState::kStopped);
  CHECK(service.status().players == 0);
  CHECK(said(log, "stopping; relayed "));
  const std::size_t lines = log.size();
  service.stop();  // a second stop does nothing
  service.service(1);
  CHECK(log.size() == lines);
  CHECK_FALSE(service.running());
}

TEST_CASE("host service: a taken port tries the next ones, then says which program to close") {
  EnetLife enet;
  HostService first(service_config(nullptr));
  std::string why;
  REQUIRE(first.start(why));
  const std::uint16_t taken = first.port();

  HostServiceConfig config = service_config(nullptr);
  config.port = taken;
  config.port_tries = 1;
  HostService second(config);
  CHECK_FALSE(second.start(why));
  CHECK(why.find("cannot listen on port " + std::to_string(taken)) != std::string::npos);
  CHECK(why.find("is a co-op server window open already?") != std::string::npos);
  CHECK(second.status().state == HostState::kFailed);
  CHECK(second.status().message == why);
  CHECK(second.status().problem == HostProblem::kPortTaken);
  CHECK(second.port_failed());

  config.port_tries = 3;
  HostService third(config);
  if (third.start(why)) {  // unless the next ports are taken too on this PC
    CHECK(third.port() != taken);
    CHECK(third.port() > taken);
    CHECK(third.port() <= taken + 2);
  } else {
    CHECK(why.find("or the 2 after it") != std::string::npos);
  }
}

TEST_CASE("host service: no join password, no session") {
  EnetLife enet;
  HostServiceConfig config = service_config(nullptr);
  config.session.join_password.clear();
  HostService service(config);
  std::string why;
  CHECK_FALSE(service.start(why));
  CHECK(why.find("a join password is needed") != std::string::npos);
  CHECK(service.port() == 0);
  CHECK(service.add_answer("ABCDE") == coop::server::nat::CodeError::kNotACode);
}

// defaults-0130 (review-c123-32): the host's own stop tells its guests (kDisconnectHostEnded), so they stop and make no
// rejoin tries. In the real order (Menu::RunHost): the hosting game says goodbye first, the session hands the host to
// the longest-joined guest, then stop: every guest still in is told, that one too.
namespace {

void join(HostService& service, Client& c, const char* name, std::vector<Client*> all) {
  c.connect(service.port());
  all.push_back(&c);
  REQUIRE(pump_service(service, all, [&] { return c.connected; }));
  c.send(hello_from(name), kChannelSession);
  REQUIRE(pump_service(service, all, [&] { return c.find<Welcome>() != nullptr; }));
}

void stop_as_the_host_menu_does(HostService& service, Client& host_game, std::vector<Client*> guests) {
  const std::size_t before = service.status().players;
  enet_peer_disconnect(host_game.peer, 0);   // (our own game's goodbye: hooks_.disconnect)
  std::vector<Client*> all = guests;
  all.push_back(&host_game);
  REQUIRE(pump_service(service, all, [&] { return service.status().players == before - 1; }));
  service.stop();
}

}  // namespace

TEST_CASE("host service: stop after the host's own game left tells every guest the host ended the session") {
  for (const int guests : {1, 2}) {
    CAPTURE(guests);
    EnetLife enet;
    std::vector<std::string> log;
    HostService service(service_config(&log));
    std::string why;
    REQUIRE(service.start(why));
    Client host_game, zelda, saria;
    join(service, host_game, "Link", {});
    join(service, zelda, "Zelda", {&host_game});
    if (guests == 2) join(service, saria, "Saria", {&host_game, &zelda});
    std::vector<Client*> in = {&zelda};
    if (guests == 2) in.push_back(&saria);
    REQUIRE(service.status().players == static_cast<std::size_t>(guests + 1));

    stop_as_the_host_menu_does(service, host_game, in);
    CHECK(said(log, "told " + std::to_string(guests) + " connection(s) the host ended the session"));
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    const auto all_told = [&] {
      for (Client* c : in) if (!c->disconnected) return false;
      return true;
    };
    while (!all_told() && std::chrono::steady_clock::now() < deadline) {
      for (Client* c : in) c->pump();
    }
    for (Client* c : in) {
      CHECK(c->disconnected);
      CHECK(c->disconnect_data == coop::net::kDisconnectHostEnded);
    }
  }
}

TEST_CASE("host service: a wrong password is refused") {
  EnetLife enet;
  HostService service(service_config(nullptr));
  std::string why;
  REQUIRE(service.start(why));
  Client a;
  a.password = "not-the-pass";
  a.connect(service.port());
  REQUIRE(pump_service(service, {&a}, [&] { return a.connected; }));
  a.send(hello_from("Link"), kChannelSession);
  pump_service(service, {&a}, [&] { return a.find<Refused>() != nullptr || a.disconnected; });
  CHECK(a.find<Welcome>() == nullptr);
  CHECK(service.status().players == 0);
}

TEST_CASE("host service: the host changes the join password, new joins need it, players already in stay in") {
  EnetLife enet;
  std::vector<std::string> log;
  HostService service(service_config(&log));
  std::string why;
  CHECK_FALSE(service.set_join_password("before-start", why));   // (not hosting yet)
  CHECK(why == "not hosting");
  REQUIRE(service.start(why));
  Client in;
  in.connect(service.port());
  REQUIRE(pump_service(service, {&in}, [&] { return in.connected; }));
  in.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_service(service, {&in}, [&] { return in.find<Welcome>() != nullptr; }));

  CHECK_FALSE(service.set_join_password("has a space", why));
  CHECK(why.find("space") != std::string::npos);
  CHECK_FALSE(service.set_join_password("", why));
  CHECK_FALSE(service.set_join_password(std::string(200, 'x'), why));
  REQUIRE(service.set_join_password("NEW-pass-42", why));
  REQUIRE(service.session() != nullptr);
  CHECK(service.session()->join_password() == "NEW-pass-42");
  CHECK(said(log, "the join password changed: players who join from now on need the new one"));
  for (const auto& line : log) CHECK(line.find("NEW-pass-42") == std::string::npos);   // (never in the log)

  Client old_pass;   // (the old password: refused now)
  old_pass.connect(service.port());
  REQUIRE(pump_service(service, {&in, &old_pass}, [&] { return old_pass.connected; }));
  old_pass.send(hello_from("Saria"), kChannelSession);
  pump_service(service, {&in, &old_pass}, [&] { return old_pass.find<Refused>() != nullptr || old_pass.disconnected; });
  CHECK(old_pass.find<Welcome>() == nullptr);

  Client fresh;   // (the new one: let in)
  fresh.password = "NEW-pass-42";
  fresh.connect(service.port());
  REQUIRE(pump_service(service, {&in, &fresh}, [&] { return fresh.connected; }));
  fresh.send(hello_from("Mido"), kChannelSession);
  REQUIRE(pump_service(service, {&in, &fresh}, [&] { return fresh.find<Welcome>() != nullptr; }));
  CHECK_FALSE(in.disconnected);   // (the player who was in stays in)
  CHECK(service.status().players == 2);
}

TEST_CASE("host service: 16 real clients join over ENet, a 17th is told the server is full") {
  EnetLife enet;
  HostServiceConfig config = service_config(nullptr);
  config.session.max_players = 16;
  config.max_connections = 20;
  HostService service(config);
  std::string why;
  REQUIRE(service.start(why));
  std::vector<std::unique_ptr<Client>> clients;
  std::vector<Client*> all;
  for (int i = 0; i < 17; ++i) {
    clients.push_back(std::make_unique<Client>());
    all.push_back(clients.back().get());
  }
  for (int i = 0; i < 16; ++i) {
    Client& c = *clients[static_cast<std::size_t>(i)];
    c.connect(service.port());
    REQUIRE(pump_service(service, all, [&] { return c.connected; }));
    c.send(hello_from("p" + std::to_string(i + 1)), kChannelSession);
    REQUIRE(pump_service(service, all, [&] { return c.find<Welcome>() != nullptr; }));
    CHECK(c.find<Welcome>()->player_number == i + 1);
  }
  CHECK(service.status().players == 16);
  CHECK(clients[15]->find<Welcome>()->players.size() == 15);
  CHECK(service.status().stream_kbps == 0);  // nobody sent a sample yet
  Client& late = *clients[16];
  late.connect(service.port());
  REQUIRE(pump_service(service, all, [&] { return late.connected; }));
  late.send(hello_from("p17"), kChannelSession);
  REQUIRE(pump_service(service, all, [&] { return late.find<Refused>() != nullptr || late.disconnected; }));
  if (const Refused* r = late.find<Refused>()) CHECK(r->reason == RefuseReason::server_full);
  CHECK(late.find<Welcome>() == nullptr);
  CHECK(service.status().players == 16);
}

// TEST ONLY delay (server/test_delay.hpp): the encrypted join still works,
// a relayed packet takes the round trip (half in, half out), jitter keeps
// every line in order, and a leave comes after what was sent before it.
TEST_CASE("loopback: the test delay holds packets each way and keeps their order") {
  EnetLife enet;
  SimClock clock;
  clock.enet();
  ServerOptions options = server_options();
  options.now_us = clock.us();
  options.test_delay = TestDelay{200, 0, 1};
  EnetServer server(options);
  REQUIRE(server.start());

  Client a;
  Client b;
  a.connect(server.port());
  b.connect(server.port());
  REQUIRE(pump_until(server, {&a, &b}, [&] { return a.connected && b.connected; }, &clock));
  a.send(hello_from("Link"), kChannelSession);
  const std::uint64_t hello_at = clock.ms;
  REQUIRE(pump_until(server, {&a, &b}, [&] { return a.find<Welcome>() != nullptr; }, &clock));
  // HELLO in (100 ms), the challenge out (100), the proof in (100), WELCOME out (100).
  CHECK(clock.ms - hello_at >= 400);
  b.send(hello_from("Zelda"), kChannelSession);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.find<Welcome>() != nullptr; }, &clock));

  PlayerSample sample;
  sample.time = {1000, 1};
  sample.position = Vec3{1.0f, 2.0f, 3.0f};
  a.send(sample, kChannelPlayerSamples);
  const std::uint64_t sent_at = clock.ms;
  clock.step();
  clock.enet();
  a.pump();
  clock.after();
  server.service(0);
  CHECK(server.held_packets() >= 1);  // the sample, held on its way in
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.find<PlayerSample>() != nullptr; }, &clock));
  const std::uint64_t took = clock.ms - sent_at;
  CHECK(took >= 200);
  CHECK(took < 230);

  // Leaving waits for the lines sent before it.
  a.send(Chat{0, "last words"}, kChannelSession);
  clock.step();
  clock.enet();
  a.pump();
  clock.after();
  enet_peer_disconnect(a.peer, 0);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.find<PlayerLeft>() != nullptr; }, &clock));
  std::size_t chat_at = 0;
  std::size_t left_at = 0;
  for (std::size_t i = 0; i < b.inbox.size(); ++i) {
    if (std::holds_alternative<Chat>(b.inbox[i].message)) chat_at = i + 1;
    if (std::holds_alternative<PlayerLeft>(b.inbox[i].message)) left_at = i + 1;
  }
  CHECK(chat_at != 0);
  CHECK(chat_at < left_at);
}

TEST_CASE("loopback: with test jitter every reliable line still arrives in order") {
  EnetLife enet;
  SimClock clock;
  clock.enet();
  ServerOptions options = server_options();
  options.now_us = clock.us();
  options.test_delay = TestDelay{100, 60, 5};
  EnetServer server(options);
  REQUIRE(server.start());

  Client a;
  Client b;
  a.connect(server.port());
  b.connect(server.port());
  REQUIRE(pump_until(server, {&a, &b}, [&] { return a.connected && b.connected; }, &clock));
  a.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return a.find<Welcome>() != nullptr; }, &clock));
  b.send(hello_from("Zelda"), kChannelSession);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.find<Welcome>() != nullptr; }, &clock));

  // TEST_PAYLOAD on the session channel: a reliable line with no rule of its own (CHAT has the chat rate, kChatLines).
  constexpr int kLines = 8;
  for (int i = 0; i < kLines; ++i) {
    a.send(TestPayload{static_cast<std::uint32_t>(i), {}}, kChannelSession);
    for (int s = 0; s < 3; ++s) {  // a few ms apart, inside the jitter
      clock.step();
      clock.enet();
      server.service(0);
      clock.after();
      clock.enet();
      a.pump();
      clock.after();
      b.pump();
    }
  }
  auto lines = [&] {
    std::vector<std::uint32_t> out;
    for (const Received& r : b.inbox) {
      if (const auto* p = std::get_if<TestPayload>(&r.message)) out.push_back(p->sequence);
    }
    return out;
  };
  REQUIRE(pump_until(server, {&a, &b}, [&] { return lines().size() == kLines; }, &clock));
  const std::vector<std::uint32_t> got = lines();
  for (int i = 0; i < kLines; ++i) CHECK(got[static_cast<std::size_t>(i)] == static_cast<std::uint32_t>(i));
}

// TEST ONLY loss (server/test_delay.hpp): dropping a sealed message on an
// unreliable channel before ENet acts as a lost packet; the samples after it
// still open and arrive, and a reliable line after them is never lost.
TEST_CASE("loopback: test loss drops only unreliable samples, and what passes still opens") {
  EnetLife enet;
  SimClock clock;
  clock.enet();
  ServerOptions options = server_options();
  options.now_us = clock.us();
  options.test_delay = TestDelay{0, 0, 3, 50, 0};
  EnetServer server(options);
  REQUIRE(server.start());

  Client a;
  Client b;
  a.connect(server.port());
  b.connect(server.port());
  REQUIRE(pump_until(server, {&a, &b}, [&] { return a.connected && b.connected; }, &clock));
  a.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return a.find<Welcome>() != nullptr; }, &clock));
  b.send(hello_from("Zelda"), kChannelSession);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.find<Welcome>() != nullptr; }, &clock));

  constexpr int kSamples = 40;
  for (int i = 0; i < kSamples; ++i) {
    PlayerSample sample;
    sample.time = {static_cast<std::uint32_t>(1000 + i * 20), 1};
    sample.position = Vec3{1.0f + static_cast<float>(i), 2.0f, 3.0f};
    a.send(sample, kChannelPlayerSamples);
    for (int s = 0; s < 20; ++s) {
      clock.step();
      clock.enet();
      server.service(0);
      clock.after();
      clock.enet();
      a.pump();
      clock.after();
      b.pump();
    }
  }
  a.send(Chat{0, "after the samples"}, kChannelSession);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.find<Chat>() != nullptr; }, &clock));
  std::size_t samples = 0;
  for (const Received& r : b.inbox) {
    if (std::holds_alternative<PlayerSample>(r.message)) ++samples;
  }
  // Half lost on the way in, half of the rest on the way out: about a quarter arrive.
  CHECK(samples > 0);
  CHECK(samples < static_cast<std::size_t>(kSamples));
}

TEST_CASE("loopback: with host approval a joiner waits, sealed, until the host lets it in or says no") {
  EnetLife enet;
  ServerOptions options = server_options();
  options.session.approve_joins = true;
  EnetServer server(options);
  REQUIRE(server.start());

  Client host;
  host.connect(server.port());
  REQUIRE(pump_until(server, {&host}, [&] { return host.connected; }));
  host.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_until(server, {&host}, [&] { return host.find<Welcome>() != nullptr; }));

  // A joiner with the password is held; both ends hear of the knock, encrypted.
  Client riley;
  riley.connect(server.port());
  REQUIRE(pump_until(server, {&host, &riley}, [&] { return riley.connected; }));
  riley.send(hello_from("Riley"), kChannelSession);
  REQUIRE(pump_until(server, {&host, &riley}, [&] {
    return riley.find<JoinKnock>() != nullptr && host.find<JoinKnock>() != nullptr;
  }));
  CHECK(riley.cipher != nullptr);
  CHECK(riley.find<Welcome>() == nullptr);
  const JoinKnock asked = *host.find<JoinKnock>();
  CHECK(asked.nickname == "Riley");
  CHECK(riley.find<JoinKnock>()->knock == asked.knock);
  CHECK(server.session().player_count() == 1);
  host.send(JoinAllow{asked.knock, true, false}, kChannelSession);
  REQUIRE(pump_until(server, {&host, &riley}, [&] {
    return riley.find<Welcome>() != nullptr && host.find<PlayerJoined>() != nullptr;
  }));
  CHECK(riley.find<Welcome>()->player_number == 2);

  // Another one is turned away: REFUSED not_let_in, and the server closes it.
  Client mido;
  mido.connect(server.port());
  REQUIRE(pump_until(server, {&host, &riley, &mido}, [&] { return mido.connected; }));
  mido.send(hello_from("Mido"), kChannelSession);
  const JoinKnock* second = nullptr;
  REQUIRE(pump_until(server, {&host, &riley, &mido}, [&] {
    second = nullptr;
    for (const Received& r : host.inbox) {
      if (const auto* k = std::get_if<JoinKnock>(&r.message); k && k->nickname == "Mido") second = k;
    }
    return second != nullptr;
  }));
  host.send(JoinAllow{second->knock, false, false}, kChannelSession);
  REQUIRE(pump_until(server, {&host, &riley, &mido}, [&] { return mido.disconnected; }));
  REQUIRE(mido.find<Refused>() != nullptr);
  CHECK(mido.find<Refused>()->reason == RefuseReason::not_let_in);
  CHECK(server.session().player_count() == 2);
  CHECK(server.session().stats().joins_denied == 1);
}

TEST_CASE("host service: with approve_joins it says so at the start, holds a joiner, and stop says the counts") {
  EnetLife enet;
  std::vector<std::string> log;
  HostServiceConfig config = service_config(&log);
  config.session.approve_joins = true;
  HostService service(config);
  std::string why;
  REQUIRE(service.start(why));
  CHECK(said(log, "each new player waits until the host lets them in (/allow or /deny)"));

  Client host;
  host.connect(service.port());
  REQUIRE(pump_service(service, {&host}, [&] { return host.connected; }));
  host.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_service(service, {&host}, [&] { return host.find<Welcome>() != nullptr; }));
  Client riley;
  riley.connect(service.port());
  REQUIRE(pump_service(service, {&host, &riley}, [&] { return riley.connected; }));
  riley.send(hello_from("Riley"), kChannelSession);
  REQUIRE(pump_service(service, {&host, &riley}, [&] { return host.find<JoinKnock>() != nullptr; }));
  CHECK(service.status().players == 1);  // a held joiner is not a player

  service.stop();
  CHECK(said(log, "host approval: asked 1, let in 0, turned away 0, no answer 0, in without asking 0"));
}

TEST_CASE("loopback: what waits for a player that stops reading is counted, and goes when it reads again (row 260)") {
  EnetLife enet;
  ServerOptions options = server_options();
  EnetServer server(options);
  REQUIRE(server.start());
  const std::uint16_t port = server.port();
  Client a;
  Client b;
  a.connect(port);
  REQUIRE(pump_until(server, {&a}, [&] { return a.connected; }));
  a.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_until(server, {&a}, [&] { return a.find<Welcome>() != nullptr; }));
  b.connect(port);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.connected; }));
  b.send(hello_from("Zelda"), kChannelSession);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.find<Welcome>() != nullptr; }));
  CHECK(server.queues().peers == 2);

  // b stops reading (its game hangs): what the server relays to it reliably waits, unacknowledged.
  // (TEST_PAYLOAD: a reliable line with no rule of its own; CHAT has the chat rate, kChatLines.)
  for (int i = 0; i < 20; ++i) a.send(TestPayload{static_cast<std::uint32_t>(i), std::vector<std::uint8_t>(8, 'x')}, kChannelSession);
  REQUIRE(pump_until(server, {&a}, [&] { return server.queues().largest_outgoing > 200; }));
  const std::size_t held = server.queues().largest_outgoing;
  CHECK(server.queues().backlog_drops == 0);   // far under kMaxOutgoingBytes: b stays in

  // b reads again: the lines come through and the backlog goes.
  REQUIRE(pump_until(server, {&a, &b}, [&] {
    const auto lines = std::count_if(b.inbox.begin(), b.inbox.end(), [](const Received& r) {
      return std::holds_alternative<TestPayload>(r.message);
    });
    return lines == 20 && server.queues().largest_outgoing < held;
  }));
  CHECK(server.queues().backlog_drops == 0);
  CHECK(server.session().player_count() == 2);
}

TEST_CASE("loopback: the largest save in flight to a player that is not reading never stops the puppets (row 260)") {
  EnetLife enet;
  ServerOptions options = server_options();
  EnetServer server(options);
  REQUIRE(server.start());
  const std::uint16_t port = server.port();
  Client a;   // the host (the first player in)
  Client b;
  a.connect(port);
  REQUIRE(pump_until(server, {&a}, [&] { return a.connected; }));
  a.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_until(server, {&a}, [&] { return a.find<Welcome>() != nullptr; }));
  b.connect(port);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.connected; }));
  b.send(hello_from("Zelda"), kChannelSession);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.find<Welcome>() != nullptr; }));

  // b stops reading while the host sends it a save of kMaxSaveBytes (every part, at once).
  for (std::uint16_t i = 0; i < kMaxSaveParts; ++i) {
    SavePart part;
    part.to_player = 2;
    part.transfer_id = 7;
    part.total_size = kMaxSaveBytes;
    part.count = kMaxSaveParts;
    part.index = i;
    part.data.assign(save_part_size(kMaxSaveBytes, i), static_cast<std::uint8_t>(i));
    a.send(part, kChannelSession);
  }
  REQUIRE(pump_until(server, {&a}, [&] { return server.session().stats().save_parts == kMaxSaveParts; }));
  const auto settle = [&] {   // (a few rounds without b: what can go to it went)
    for (int round = 0; round < 100; ++round) {
      server.service(1);
      a.pump();
    }
  };
  settle();
  CHECK(server.queues().largest_outgoing >= kMaxSaveBytes / 2);
  CHECK(server.queues().largest_outgoing < coop::net::kSlowPeerBytes);

  // A pose of the host's (unreliable) is still queued to b, and reaches it once it reads.
  PlayerSample sample;
  sample.time = {2000, 1};
  sample.position = Vec3{1.0f, 2.0f, 3.0f};
  a.send(sample, kChannelPlayerSamples);
  settle();
  CHECK(server.queues().unreliable_skipped == 0);
  CHECK(server.queues().backlog_drops == 0);
  // (ENet's resends to b have backed off while it did not read: up to a few seconds)
  const auto all_parts = [&] {
    return std::count_if(b.inbox.begin(), b.inbox.end(), [](const Received& r) {
             return std::holds_alternative<SavePart>(r.message);
           }) == kMaxSaveParts;
  };
  bool got = false;
  for (int tries = 0; tries < 4 && !got; ++tries) got = pump_until(server, {&a, &b}, all_parts);
  CHECK(got);
  CHECK(server.session().player_count() == 2);
}

TEST_CASE("session: sizes of an empty session are all 0, and the host's memory line names each (row 260)") {
  Session session;
  const Session::Sizes sizes = session.sizes();
  CHECK(sizes.connections == 0);
  CHECK(sizes.deferred == 0);
  CHECK(sizes.deferred_bytes == 0);
  CHECK(sizes.objects == 0);
  CHECK(sizes.flags == 0);
  CHECK(sizes.world_entries == 0);
  CHECK(sizes.actions == 0);
  Session::Sizes s;
  s.connections = 2, s.deferred = 3, s.deferred_bytes = 4096, s.objects = 17, s.present = 30, s.flags = 900;
  s.dead = 5, s.grass = 6, s.world_scenes = 1, s.world_entries = 8, s.actions = 0;
  EnetServer::Queues q;
  q.peers = 2, q.outgoing_bytes = 2048, q.largest_outgoing = 1500, q.waiting_bytes = 64, q.unreliable_skipped = 9;
  q.backlog_drops = 1;
  const std::string line = host_memory_line(s, q);
  CHECK(line == "server: 2 connections, deferred 3 (4096 B), objects 17 (listed 30), flags 900, dead 5, grass 6, "
                "world 8 in 1 scenes, actions 0; enet: 2 peers, out 2048 B (largest 1500), in 64 B, unreliable not "
                "queued 9, dropped for backlog 1");
}

// fix-net-silent-drops-0143: a reliable message ENet would not take was gone without a word, leaving a hole in what
// its player holds. Now it is counted by type and that player is dropped with kDisconnectSendRefused, so its rejoin
// brings the whole state; the host's line names it.
TEST_CASE("loopback: a reliable message ENet refuses is counted, and its player is dropped to rejoin (fix-net-silent-drops-0143)") {
  EnetLife enet;
  ServerOptions options = server_options();
  EnetServer server(options);
  REQUIRE(server.start());
  const std::uint16_t port = server.port();
  Client a;
  Client b;
  a.connect(port);
  REQUIRE(pump_until(server, {&a}, [&] { return a.connected; }));
  a.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_until(server, {&a}, [&] { return a.find<Welcome>() != nullptr; }));
  b.connect(port);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.connected; }));
  b.send(hello_from("Zelda"), kChannelSession);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.find<Welcome>() != nullptr; }));
  CHECK(server.refused_sends().reliable == 0);

  server.test_refuse_type(static_cast<std::uint16_t>(MessageType::test_payload));
  a.send(TestPayload{1, std::vector<std::uint8_t>(8, 'x')}, kChannelSession);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.disconnected; }));
  CHECK(b.disconnect_data == coop::net::kDisconnectSendRefused);
  const EnetServer::RefusedSends& refused = server.refused_sends();
  CHECK(refused.reliable == 1);
  CHECK(refused.unreliable == 0);
  CHECK(refused.drops == 1);
  CHECK(refused.by_type.at(static_cast<std::uint16_t>(MessageType::test_payload)) == 1);
  CHECK(server.session().player_count() == 1);
  CHECK_FALSE(a.disconnected);
  const std::string line = refused_sends_line(refused);
  CHECK(line.rfind("messages the server could not send: reliable 1, unreliable 0 (", 0) == 0);
  CHECK(line.find(" 1); players dropped to rejoin 1") != std::string::npos);
}

TEST_CASE("loopback: an unreliable message ENet refuses is only counted (fix-net-silent-drops-0143)") {
  EnetLife enet;
  ServerOptions options = server_options();
  EnetServer server(options);
  REQUIRE(server.start());
  const std::uint16_t port = server.port();
  Client a;
  Client b;
  a.connect(port);
  REQUIRE(pump_until(server, {&a}, [&] { return a.connected; }));
  a.send(hello_from("Link"), kChannelSession);
  REQUIRE(pump_until(server, {&a}, [&] { return a.find<Welcome>() != nullptr; }));
  b.connect(port);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.connected; }));
  b.send(hello_from("Zelda"), kChannelSession);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return b.find<Welcome>() != nullptr; }));

  server.test_refuse_type(static_cast<std::uint16_t>(MessageType::player_sample));
  PlayerSample sample;
  sample.time = {1000, 1};
  sample.position = Vec3{4.0f, 5.0f, 6.0f};
  a.send(sample, kChannelPlayerSamples);
  REQUIRE(pump_until(server, {&a, &b}, [&] { return server.refused_sends().unreliable >= 1; }));
  // A while longer: nobody is dropped for it.
  const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
  pump_until(server, {&a, &b}, [&] { return std::chrono::steady_clock::now() >= until; });
  CHECK(server.refused_sends().reliable == 0);
  CHECK(server.refused_sends().drops == 0);
  CHECK(server.refused_sends().by_type.at(static_cast<std::uint16_t>(MessageType::player_sample)) >= 1);
  CHECK_FALSE(b.disconnected);
  CHECK(server.session().player_count() == 2);
}

TEST_CASE("loopback: samples that arrive out of order are all handed over when order-free, dropped when sequenced") {
  // design-sync-smoothness-0152 P2 (C2): ten small samples, each its own datagram, none lost, the last sent first.
  EnetLife enet;
  const auto delivered = [](std::uint32_t flags) {
    ENetAddress at{};
    REQUIRE(enet_address_set_host_ip(&at, "127.0.0.1") == 0);
    at.port = 0;
    ENetHost* host = enet_host_create(&at, 1, kChannelCount, 0, 0);
    REQUIRE(host != nullptr);
    ENetAddress bound{};
    REQUIRE(enet_socket_get_address(host->socket, &bound) == 0);
    LossyPath path(bound.port);
    ENetHost* game = enet_host_create(nullptr, 1, kChannelCount, 0, 0);
    REQUIRE(game != nullptr);
    ENetAddress to{};
    REQUIRE(enet_address_set_host_ip(&to, "127.0.0.1") == 0);
    to.port = path.port();
    ENetPeer* peer = enet_host_connect(game, &to, kChannelCount, 0);
    REQUIRE(peer != nullptr);
    int got = 0;
    bool host_up = false;
    bool game_up = false;
    const auto pump = [&] {
      path.service();
      ENetEvent e;
      while (enet_host_service(host, &e, 0) > 0) {
        if (e.type == ENET_EVENT_TYPE_CONNECT) host_up = true;
        if (e.type == ENET_EVENT_TYPE_RECEIVE) {
          ++got;
          enet_packet_destroy(e.packet);
        }
      }
      while (enet_host_service(game, &e, 0) > 0) {
        if (e.type == ENET_EVENT_TYPE_CONNECT) game_up = true;
      }
    };
    const auto pump_for = [&](std::chrono::milliseconds most, const std::function<bool()>& done) {
      const auto end = std::chrono::steady_clock::now() + most;
      while (!done() && std::chrono::steady_clock::now() < end) {
        pump();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
    };
    pump_for(std::chrono::seconds(5), [&] { return host_up && game_up; });
    REQUIRE(host_up);
    REQUIRE(game_up);
    path.hold_to_server = true;
    for (int i = 0; i < 10; ++i) {
      const std::array<std::uint8_t, 40> sample{};
      REQUIRE(enet_peer_send(peer, kChannelObjectSamples,
                             enet_packet_create(sample.data(), sample.size(), flags)) == 0);
      enet_host_flush(game);
      path.service();
    }
    path.hold_to_server = false;
    REQUIRE(path.release_reversed() >= 10);
    pump_for(std::chrono::milliseconds(300), [&] { return got >= 10; });
    enet_host_destroy(game);
    enet_host_destroy(host);
    return got;
  };
  CHECK(delivered(packet_flags(kChannelObjectSamples)) < 10);  // as before 0.15.2: late ones thrown away
  CHECK(delivered(packet_flags(kChannelObjectSamples, static_cast<std::uint16_t>(MessageType::object_sample))) == 10);
}
