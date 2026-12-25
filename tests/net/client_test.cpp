// The client against a small fake server written with raw ENet on 127.0.0.1.
// Everything runs on this one thread: each loop step services the client and
// then the fake server.

#include <doctest/doctest.h>

// ENet pulls in windows.h on Windows; keep its min and max macros out.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <enet/enet.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <ostream>  // doctest prints string_view through it
#include <span>
#include <string>
#include <vector>

#include "coop/net/client.hpp"
#include "coop/net/enet_path.hpp"
#include "coop/net/enet_waiting.hpp"
#include "coop/net/link_end.hpp"
#include "coop/protocol/codec.hpp"
#include "coop/protocol/join_password.hpp"
#include "coop/protocol/traffic_crypto.hpp"
#include "enet_clock.hpp"

using namespace coop::net;
namespace proto = coop::protocol;

namespace {

struct Received {
  ENetPeer* peer = nullptr;
  proto::Message message;
  std::uint8_t channel = 0;
  std::vector<std::uint8_t> raw;  // the packet as it came (opened, if sealed)
};

class FakeServer {
 public:
  // The time of the whole test: ENet's and, by config_for, the client's. pump steps it 1 ms a round.
  coop_test::SteppedTime clock;
  // Set by send_challenge: seals what it sends, opens what it gets.
  std::unique_ptr<proto::TrafficCipher> cipher;
  // The player key the last JOIN_PROOF sealed, opened with this server's keys.
  std::optional<proto::PlayerKey> player_key;
  std::optional<proto::TrafficKeys> pending_keys;
  // The two key shares of the last send_challenge, for the proof it expects.
  proto::KeyShare server_share{};
  proto::KeyShare client_share{};
  FakeServer() {
    REQUIRE(enet_initialize() == 0);
    ENetAddress address{};
    REQUIRE(enet_address_set_host_ip(&address, "127.0.0.1") == 0);
    address.port = 0;  // any free port; ENet reads back the one it got
    host_ = enet_host_create(&address, 4, proto::kChannelCount, 0, 0);
    REQUIRE(host_ != nullptr);
    port_ = host_->address.port;
    REQUIRE(port_ != 0);
  }
  ~FakeServer() {
    enet_host_destroy(host_);
    enet_deinitialize();
  }
  FakeServer(const FakeServer&) = delete;
  FakeServer& operator=(const FakeServer&) = delete;

  std::uint16_t port() const { return port_; }

  void service() {
    if (also_service) also_service();
    ENetEvent event;
    while (enet_host_service(host_, &event, 0) > 0) {
      switch (event.type) {
        case ENET_EVENT_TYPE_CONNECT:
          ++connects;
          cipher.reset();  // a new connection starts plain
          pending_keys.reset();
          last_peer = event.peer;
          break;
        case ENET_EVENT_TYPE_RECEIVE: {
          Received r;
          r.peer = event.peer;
          r.channel = event.channelID;
          r.raw.assign(event.packet->data, event.packet->data + event.packet->dataLength);
          if (cipher) {
            // Once keyed, everything from the client must open.
            std::vector<std::uint8_t> plain;
            REQUIRE(cipher->open(r.channel, r.raw, plain) == proto::OpenError::none);
            r.raw = std::move(plain);
          }
          const auto decoded = proto::decode(r.raw, r.message);
          REQUIRE(decoded == proto::Error::none);
          // Everything the client sends must pass the server's own check.
          CHECK(proto::check_received(r.message, proto::Sender::client,
                                      r.channel) == proto::Error::none);
          if (pending_keys && std::holds_alternative<proto::JoinProof>(r.message)) {
            if (const auto& sealed = std::get<proto::JoinProof>(r.message).player_key) {
              player_key = proto::open_player_key(pending_keys->receive, *sealed);
            }
            cipher = std::make_unique<proto::TrafficCipher>(*pending_keys);
            pending_keys.reset();
          }
          received.push_back(std::move(r));
          enet_packet_destroy(event.packet);
          break;
        }
        case ENET_EVENT_TYPE_DISCONNECT:
          ++disconnects;
          disconnect_data = event.data;
          if (event.peer == last_peer) last_peer = nullptr;
          break;
        case ENET_EVENT_TYPE_NONE:
          break;
      }
    }
    enet_host_flush(host_);
  }

  void send(const proto::Message& message, std::uint8_t channel) {
    REQUIRE(last_peer != nullptr);
    const auto bytes = proto::encode(message);
    REQUIRE(bytes.has_value());  // a test sends only messages that encode
    send_bytes(*bytes, channel);
  }

  void send_bytes(const std::vector<std::uint8_t>& plain, std::uint8_t channel) {
    REQUIRE(last_peer != nullptr);
    std::vector<std::uint8_t> bytes = plain;
    if (cipher) bytes = *cipher->seal(channel, plain);
    ENetPacket* packet = enet_packet_create(
        bytes.data(), bytes.size(),
        channel < proto::kChannelPlayerSamples ? static_cast<enet_uint32>(ENET_PACKET_FLAG_RELIABLE) : 0u);
    REQUIRE(enet_peer_send(last_peer, channel, packet) == 0);
    enet_host_flush(host_);
  }

  // What the real server does with a join password: JOIN_CHALLENGE with its
  // key share (plain), then the keys from the client's HELLO, the challenge
  // and `password`; everything after is sealed both ways.
  void send_challenge(const proto::JoinNonce& nonce, const std::string& password) {
    std::optional<std::size_t> hello;
    for (std::size_t i = 0; i < received.size(); ++i) {
      if (std::holds_alternative<proto::Hello>(received[i].message)) hello = i;
    }
    REQUIRE(hello.has_value());
    const auto& share = std::get<proto::Hello>(received[*hello].message).key_share;
    REQUIRE(share.has_value());
    const proto::KeyPair keys = proto::KeyPair::generate();
    server_share = keys.share();
    client_share = *share;
    const auto bytes = proto::encode(proto::JoinChallenge{nonce, keys.share()});
    REQUIRE(bytes.has_value());
    send_bytes(*bytes, proto::kChannelSession);
    const auto derived = proto::derive_traffic_keys(keys, *share, password,
                                                    received[*hello].raw, *bytes, true);
    REQUIRE(derived.has_value());
    pending_keys = *derived;  // in use from the (plain) JOIN_PROOF on
  }

  // As the real server sends poses and samples: unreliable, in fragments
  // when longer than a datagram (server/enet_server.cpp packet_flags).
  void send_fast(const proto::Message& message) {
    REQUIRE(last_peer != nullptr);
    const auto bytes = proto::encode(message);
    REQUIRE(bytes.has_value());
    ENetPacket* packet = enet_packet_create(bytes->data(), bytes->size(),
                                            static_cast<enet_uint32>(ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT));
    REQUIRE(enet_peer_send(last_peer, proto::channel_of(message), packet) == 0);
    enet_host_flush(host_);
  }

  // Disconnect the client with notice (`data`: the reason the server gives, enet_path.hpp).
  void drop(enet_uint32 data = 0) {
    REQUIRE(last_peer != nullptr);
    enet_peer_disconnect_now(last_peer, data);
    last_peer = nullptr;
  }

  // Forget the client without a word, as a crashed server would.
  void vanish() {
    REQUIRE(last_peer != nullptr);
    enet_peer_reset(last_peer);
    last_peer = nullptr;
  }

  // The first received message of type T from index `from` on, if any.
  template <typename T>
  std::optional<std::size_t> find(std::size_t from = 0) const {
    for (std::size_t i = from; i < received.size(); ++i) {
      if (std::holds_alternative<T>(received[i].message)) return i;
    }
    return std::nullopt;
  }

  int connects = 0;
  int disconnects = 0;
  enet_uint32 disconnect_data = 0;   // the last one's: what the client's goodbye said (enet_path.hpp)
  ENetPeer* last_peer = nullptr;
  std::function<void()> also_service;  // run first on every service()
  std::vector<Received> received;

 private:
  ENetHost* host_ = nullptr;
  std::uint16_t port_ = 0;
};

// The join password config_for gives the client (every session has one).
constexpr const char* kTestPassword = "test-pass";

ClientConfig config_for(const FakeServer& server) {
  ClientConfig c;
  c.host = "127.0.0.1";
  c.port = server.port();
  c.hello.build_id = "coop-tests 0";
  c.hello.game_build_id = "e0f3ccfaf50065ae";
  c.hello.game_version = "1.1.1";
  c.hello.nickname = "Link";
  c.join_password = kTestPassword;  // every session has one
  c.retry_first_ms = 50;
  c.retry_max_ms = 400;
  c.now_us = [&server] { return server.clock.us(); };
  return c;
}

// How long a wait for something that must come may take, in ms of the test's clock. It only ends a test whose event
// never comes.
constexpr int kNeverComesMs = 120'000;

// Services both ends until `done` is true or timeout_ms of the test's clock are over. A thread that stands still between
// two rounds costs none of that time (fix-tests-real-time-rest-0153).
bool pump(Client& client, FakeServer& server, const std::function<bool()>& done,
          int timeout_ms = kNeverComesMs) {
  for (int i = 0; i < timeout_ms; ++i) {
    client.service(0);
    server.service();
    server.clock.step();
    if (done()) return true;
  }
  return false;
}

// What the real server does after HELLO: JOIN_CHALLENGE, then keys from the
// client's JOIN_PROOF on. Waits until the FakeServer has its keys.
void key_client(Client& client, FakeServer& server, const std::string& password = kTestPassword) {
  proto::JoinNonce nonce{};
  nonce[1] = 3;
  server.send_challenge(nonce, password);
  REQUIRE(pump(client, server, [&] { return server.cipher != nullptr; }));
}

// Collects events as they come, so a test can wait for a kind.
struct Events {
  std::vector<Event> all;
  void drain(Client& client) {
    while (auto e = client.next_event()) all.push_back(std::move(*e));
  }
  std::optional<std::size_t> find(EventKind kind, std::size_t from = 0) const {
    for (std::size_t i = from; i < all.size(); ++i) {
      if (all[i].kind == kind) return i;
    }
    return std::nullopt;
  }
  int count(EventKind kind) const {
    int n = 0;
    for (const auto& e : all) n += e.kind == kind ? 1 : 0;
    return n;
  }
};

bool wait_event(Client& client, FakeServer& server, Events& events,
                EventKind kind, int timeout_ms = kNeverComesMs) {
  const std::size_t from = events.all.size();
  return pump(client, server, [&] {
    events.drain(client);
    return events.find(kind, from).has_value();
  }, timeout_ms);
}

// Waits for the client's HELLO and answers it with WELCOME.
// Waits from `from_index` on, or from now when it is not given.
proto::Welcome welcome_client(Client& client, FakeServer& server,
                              std::uint64_t server_offset_us = 0,
                              std::optional<std::size_t> from_index = std::nullopt) {
  const std::size_t from = from_index.value_or(server.received.size());
  REQUIRE(pump(client, server, [&] {
    return server.find<proto::Hello>(from).has_value();
  }));
  key_client(client, server);
  proto::Welcome w;
  w.player_number = 2;
  w.server_time_us = server.clock.us() + server_offset_us;
  w.tick_rate = 30;
  w.players = {{1, "Saria"}};
  server.send(w, proto::kChannelSession);
  return w;
}

// Welcomes the client, drops it and waits for the HELLO of its next attempt
// (only a client welcomed before retries a name taken); returns that HELLO's
// index in server.received.
std::size_t back_after_drop(Client& client, FakeServer& server, Events& events) {
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  const std::size_t from = server.received.size();
  server.drop();
  REQUIRE(pump(client, server, [&] {
    events.drain(client);
    return server.find<proto::Hello>(from).has_value();
  }));
  return *server.find<proto::Hello>(from);
}

}  // namespace

TEST_CASE("client: handshake, ping, clock offset and messages") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  CHECK(client.state() == State::idle);
  CHECK(client.welcome_server_time_us() == 0);
  REQUIRE(client.start());

  const std::size_t from = server.received.size();
  const proto::Welcome sent = welcome_client(client, server, 1'000'000'000);

  // The HELLO is the configured one, on channel 0.
  const auto hello_at = server.find<proto::Hello>(from);
  REQUIRE(hello_at.has_value());
  const auto& hello = std::get<proto::Hello>(server.received[*hello_at].message);
  CHECK(server.received[*hello_at].channel == proto::kChannelSession);
  CHECK(hello.nickname == "Link");
  CHECK(hello.protocol_version == proto::kProtocolVersion);

  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  const Event& welcomed = events.all[*events.find(EventKind::welcomed)];
  CHECK(welcomed.welcome == sent);
  CHECK(client.state() == State::connected);
  CHECK(client.player_number() == 2);
  CHECK(client.welcome_server_time_us() == sent.server_time_us);
  // The WELCOME alone already gives a rough offset.
  REQUIRE(client.clock_offset_us().has_value());

  // The client pings on channel 0; answer the PING as a server 1000 s ahead.
  const std::size_t before_ping = server.received.size();
  REQUIRE(pump(client, server, [&] {
    return server.find<proto::Ping>(before_ping).has_value();
  }));
  const auto ping_at = *server.find<proto::Ping>(before_ping);
  CHECK(server.received[ping_at].channel == proto::kChannelSession);
  const auto ping = std::get<proto::Ping>(server.received[ping_at].message);
  server.send(proto::Pong{ping.sender_time_us, server.clock.us() + 1'000'000'000},
              proto::kChannelSession);
  pump(client, server, [] { return false; }, 100);
  REQUIRE(client.round_trip_us().has_value());
  CHECK(*client.round_trip_us() < 200'000u);
  REQUIRE(client.clock_offset_us().has_value());
  const std::int64_t error = *client.clock_offset_us() - 1'000'000'000;
  CHECK(error > -50'000);
  CHECK(error < 50'000);
  const std::uint64_t client_now = client.now_us();
  CHECK(client.to_client_time(client.to_server_time(client_now)) == client_now);
  // A sample is stamped with this (docs/protocol.md, "Encoding", times): the
  // client's time plus the offset, so the server's clock, not the client's.
  const std::int64_t offset = *client.clock_offset_us();
  CHECK(client.to_server_time(client_now) ==
        client_now + static_cast<std::uint64_t>(offset));
  const std::uint64_t before_stamp = client.now_us();
  const std::uint64_t stamp = client.server_now_us();
  const std::uint64_t after_stamp = client.now_us();
  CHECK(stamp >= before_stamp + static_cast<std::uint64_t>(offset));
  CHECK(stamp <= after_stamp + static_cast<std::uint64_t>(offset));

  // A second ping comes about 250 ms later.
  const std::size_t after_first = ping_at + 1;
  REQUIRE(pump(client, server, [&] {
    return server.find<proto::Ping>(after_first).has_value();
  }, 1000));

  // The server's own PING is answered with its time echoed.
  const std::size_t before_pong = server.received.size();
  server.send(proto::Ping{424242}, proto::kChannelSession);
  REQUIRE(pump(client, server, [&] {
    return server.find<proto::Pong>(before_pong).has_value();
  }));
  const auto pong =
      std::get<proto::Pong>(server.received[*server.find<proto::Pong>(before_pong)].message);
  CHECK(pong.ping_sender_time_us == 424242u);

  // A relayed CHAT reaches the caller; a bad one is dropped and counted.
  server.send(proto::Chat{1, "hey"}, proto::kChannelSession);
  server.send(proto::Whisper{0, 2, "no player"}, proto::kChannelSession);  // wrong sender (a CHAT with 0: the server's line)
  server.send(proto::Chat{1, "wrong channel"}, proto::kChannelPlayerSamples);
  server.send(config_for(server).hello, proto::kChannelSession);  // client-only type
  server.send_bytes({0xff, 0xff, 0x00, 0x00}, proto::kChannelSession);  // unknown type
  server.send_bytes({0x09, 0x00}, proto::kChannelSession);  // truncated
  REQUIRE(wait_event(client, server, events, EventKind::message));
  pump(client, server, [] { return false; }, 100);
  events.drain(client);
  CHECK(events.count(EventKind::message) == 1);
  const Event& chat = events.all[*events.find(EventKind::message)];
  CHECK(chat.channel == proto::kChannelSession);
  CHECK(chat.message == proto::Message{proto::Chat{1, "hey"}});
  CHECK(client.rejected_count() == 5);

  // Sending: each message on its own channel; wrong ones refused locally.
  CHECK(client.send(proto::Chat{0, "hello"}));
  proto::PlayerSample sample;
  sample.time = {client.now_us(), 1};
  sample.position = proto::Vec3{1.0f, 2.0f, 3.0f};
  CHECK(client.send(sample));
  CHECK(client.send_on(proto::TestPayload{7, {1, 2, 3}}, proto::kChannelSession));
  CHECK(client.send_on(proto::TestPayload{8, {}}, proto::kChannelPlayerSamples));
  CHECK_FALSE(client.send(proto::Chat{3, "pretending"}));
  CHECK_FALSE(client.send(proto::Welcome{}));
  CHECK_FALSE(client.send_on(proto::Chat{0, "x"}, proto::kChannelPlayerSamples));
  const std::size_t before_send = server.received.size();
  REQUIRE(pump(client, server, [&] {
    return server.received.size() >= before_send + 4 &&
           server.find<proto::PlayerSample>(before_send).has_value();
  }));
  const auto sample_at = *server.find<proto::PlayerSample>(before_send);
  CHECK(server.received[sample_at].channel == proto::kChannelPlayerSamples);
  const auto chat_at = *server.find<proto::Chat>(before_send);
  CHECK(server.received[chat_at].channel == proto::kChannelSession);

  client.stop();
  CHECK(client.state() == State::stopped);
  CHECK_FALSE(client.send(proto::Chat{0, "after stop"}));
  REQUIRE(pump(client, server, [&] { return server.disconnects == 1; }));
}

TEST_CASE("client: refusal is reported and not retried") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  server.send(proto::Refused{proto::RefuseReason::server_full}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  const Event& refused = events.all[*events.find(EventKind::refused)];
  CHECK(refused.refuse_reason == proto::RefuseReason::server_full);
  CHECK(refuse_reason_text(refused.refuse_reason) == "server full");
  CHECK(client.state() == State::refused);

  // Well past the first retry delay: no second attempt.
  pump(client, server, [] { return false; }, 400);
  CHECK(server.connects == 1);
  CHECK(events.count(EventKind::connect_failed) == 0);
}

TEST_CASE("client: after a version refusal no second HELLO goes out, with the Steam way open too") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  server.send(proto::Refused{proto::RefuseReason::wrong_protocol_version}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  client.set_steam_way(config_for(server).port, 0);   // (the way's helper comes up after the refusal)
  pump(client, server, [] { return false; }, 1500);
  CHECK(client.state() == State::refused);
  CHECK(server.connects == 1);
}

TEST_CASE("client: a refused send says why (not connected, its own check), a good one clears it") {
  using coop::net::SendRefusal;
  FakeServer server;
  Client client(config_for(server));
  Events events;
  const proto::DungeonEvent good{proto::kPlayerSelf, "DodongoCavern", "DodongoCavern_Gimmick_SwitchShutter_Room19"};
  // fix-event-start-not-kept-0144: before start() (and while joining) the send is refused as not connected.
  CHECK(client.last_send_refusal() == SendRefusal::none);
  CHECK_FALSE(client.send(proto::Message{good}));
  CHECK(client.last_send_refusal() == SendRefusal::not_connected);
  REQUIRE(client.start());
  welcome_client(client, server, 1'000'000'000);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  REQUIRE(client.state() == State::connected);
  // An empty scene can never be valid: our own check refuses it, with its error.
  CHECK_FALSE(client.send(proto::Message{proto::DungeonEvent{proto::kPlayerSelf, "", "Platform"}}));
  CHECK(client.last_send_refusal() == SendRefusal::check);
  CHECK(client.last_check_error() == proto::Error::bad_value);
  CHECK(client.send(proto::Message{good}));
  CHECK(client.last_send_refusal() == SendRefusal::none);
  CHECK(client.last_check_error() == proto::Error::none);
}

TEST_CASE("client: name taken is asked again, then welcomed (a crashed build's old self)") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.name_taken_retry_ms = 50;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  back_after_drop(client, server, events);
  server.send(proto::Refused{proto::RefuseReason::name_taken}, proto::kChannelSession);

  // No refusal reported: the client waits and connects again.
  const std::size_t from = server.received.size();
  REQUIRE(pump(client, server, [&] {
    events.drain(client);
    return server.find<proto::Hello>(from).has_value();
  }));
  CHECK(events.count(EventKind::refused) == 0);
  CHECK(server.connects == 3);
  CHECK(client.name_taken_retries() == 1);

  // This time the server lets it in.
  const proto::Welcome back = welcome_client(client, server, 5'000'000, from);
  REQUIRE(wait_event(client, server, events, EventKind::reconnected));
  CHECK(client.welcome_server_time_us() == back.server_time_us);  // the newest WELCOME's
  CHECK(client.state() == State::connected);
  CHECK(events.count(EventKind::refused) == 0);
}

TEST_CASE("client: a client never welcomed reports name taken at once (the holder is someone else)") {
  // Rows 676/685: the same name as a live player (often the host's own "Player") cost 12 s of retries before the
  // menu's "name (2)" join; a game never let in has no old self that could hold the name.
  FakeServer server;
  ClientConfig config = config_for(server);
  config.name_taken_retry_ms = 50;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  server.send(proto::Refused{proto::RefuseReason::name_taken}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  const Event& refused = events.all[*events.find(EventKind::refused)];
  CHECK(refused.refuse_reason == proto::RefuseReason::name_taken);
  CHECK_FALSE(refused.reconnecting);
  CHECK(client.state() == State::refused);
  CHECK(client.name_taken_retries() == 0);
  CHECK_FALSE(client.retrying_name_taken());
  pump(client, server, [] { return false; }, 300);
  CHECK(server.connects == 1);
}

TEST_CASE("client: a name still taken after the retry time is reported and not asked again") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.name_taken_retry_ms = 40;  // raised to the 100 ms floor
  config.name_taken_retry_for_ms = 500;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  // The server refuses every HELLO: someone else really has the name.
  std::size_t answered = back_after_drop(client, server, events);
  REQUIRE(pump(client, server, [&] {
    while (auto at = server.find<proto::Hello>(answered)) {
      answered = *at + 1;
      server.send(proto::Refused{proto::RefuseReason::name_taken}, proto::kChannelSession);
    }
    events.drain(client);
    return events.find(EventKind::refused).has_value();
  }));
  const Event& refused = events.all[*events.find(EventKind::refused)];
  CHECK(refused.refuse_reason == proto::RefuseReason::name_taken);
  CHECK(client.state() == State::refused);
  CHECK(client.name_taken_retries() >= 3);
  const int connects = server.connects;
  pump(client, server, [] { return false; }, 200);
  CHECK(server.connects == connects);
}

TEST_CASE("client: with name_taken_retry_for_ms 0 a name taken is reported at once") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.name_taken_retry_for_ms = 0;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  back_after_drop(client, server, events);
  server.send(proto::Refused{proto::RefuseReason::name_taken}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  CHECK(client.state() == State::refused);
  CHECK(client.name_taken_retries() == 0);
}

TEST_CASE("client: with name_taken_retry_ms 0 a name taken is reported at once, not retried every 1 ms") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.name_taken_retry_ms = 0;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  back_after_drop(client, server, events);
  server.send(proto::Refused{proto::RefuseReason::name_taken}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  CHECK(client.state() == State::refused);
  CHECK(client.name_taken_retries() == 0);
  CHECK_FALSE(client.retrying_name_taken());
  pump(client, server, [] { return false; }, 200);
  CHECK(server.connects == 2);
}

TEST_CASE("client: a name taken retry interval below 100 ms is raised to 100 ms") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.name_taken_retry_ms = 1;
  config.name_taken_retry_for_ms = 2000;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  std::size_t answered = back_after_drop(client, server, events);
  // Refuse every HELLO for 450 ms: at 1 ms that would be hundreds of tries.
  pump(client, server, [&] {
    while (auto at = server.find<proto::Hello>(answered)) {
      answered = *at + 1;
      server.send(proto::Refused{proto::RefuseReason::name_taken}, proto::kChannelSession);
    }
    events.drain(client);
    return false;
  }, 450);
  CHECK(events.count(EventKind::refused) == 0);
  CHECK(client.retrying_name_taken());
  CHECK(client.name_taken_retries() >= 1);
  CHECK(client.name_taken_retries() <= 5);
}

TEST_CASE("client: an attempt that ends another way closes the name taken window") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.name_taken_retry_ms = 100;
  config.name_taken_retry_for_ms = 10000;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  back_after_drop(client, server, events);
  server.send(proto::Refused{proto::RefuseReason::name_taken}, proto::kChannelSession);

  // The retry connects again; this time the server drops it before answering.
  std::size_t from = server.received.size();
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>(from).has_value(); }));
  CHECK(client.retrying_name_taken());
  server.drop();
  REQUIRE(wait_event(client, server, events, EventKind::connect_failed));
  CHECK_FALSE(client.retrying_name_taken());
  CHECK(client.state() == State::waiting_retry);
}

TEST_CASE("client: a JOIN_CHALLENGE is answered once with the proof of the join password") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.join_password = "hunter2";
  config.from_menu = true;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  proto::JoinNonce nonce{};
  for (std::size_t i = 0; i < nonce.size(); ++i) nonce[i] = static_cast<std::uint8_t>(i * 7);
  server.send_challenge(nonce, "hunter2");
  REQUIRE(pump(client, server, [&] { return server.find<proto::JoinProof>().has_value(); }));
  const auto& proof = std::get<proto::JoinProof>(server.received[*server.find<proto::JoinProof>()].message);
  CHECK(proof.proof == proto::join_proof("hunter2", nonce, server.client_share, server.server_share));
  CHECK(proof.proof != proto::join_proof("hunter3", nonce, server.client_share, server.server_share));

  // A second challenge on the same connection gets no second proof: a fake
  // server cannot collect proofs for nonces of its choosing on one connection.
  proto::JoinNonce other = nonce;
  other[0] ^= 1;
  server.send(proto::JoinChallenge{other}, proto::kChannelSession);
  pump(client, server, [] { return false; }, 200);
  CHECK(std::count_if(server.received.begin(), server.received.end(), [](const Received& r) {
          return std::holds_alternative<proto::JoinProof>(r.message);
        }) == 1);

  // A wrong password: the real server has no keys, so its REFUSED is plain.
  server.cipher.reset();
  server.send(proto::Refused{proto::RefuseReason::bad_password}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  const Event& refused = events.all[*events.find(EventKind::refused)];
  CHECK(refused.refuse_reason == proto::RefuseReason::bad_password);
  CHECK(refuse_reason_text(refused.refuse_reason).starts_with("wrong join password"));
  // A join the player started keeps the plain wrong-password text.
  CHECK_FALSE(refused.reconnecting);
  CHECK(refused.from_menu);
  CHECK(refuse_text(refused).starts_with("wrong join password"));
  CHECK(client.state() == State::refused);
}

TEST_CASE("client: a host on this network that still asks for its password says so (row 251)") {
  // The game joins a private address with no password typed with the same-network key; a host that keeps the
  // password for its own network refuses it as a wrong password, and the line says what to do.
  FakeServer server;
  ClientConfig config = config_for(server);
  config.join_password = std::string(proto::kSameNetworkPassword);
  Client client(config);
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  proto::JoinNonce nonce{};
  server.send_challenge(nonce, std::string(proto::kSameNetworkPassword));
  REQUIRE(pump(client, server, [&] { return server.find<proto::JoinProof>().has_value(); }));
  server.cipher.reset();
  server.send(proto::Refused{proto::RefuseReason::bad_password}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  const Event& refused = events.all[*events.find(EventKind::refused)];
  CHECK(refused.same_network_key);
  CHECK(refuse_text(refused).starts_with("this host asks for its join password on its own network too"));
  // Any other refusal keeps its own text.
  Event full = refused;
  full.refuse_reason = proto::RefuseReason::server_full;
  CHECK(refuse_text(full) == refuse_reason_text(proto::RefuseReason::server_full));
  // A typed password keeps the plain wrong-password text.
  Event typed = refused;
  typed.same_network_key = false;
  CHECK(refuse_text(typed).starts_with("wrong join password"));
}

TEST_CASE("client: with no join password typed a challenge is still answered (the server refuses it)") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.join_password.clear();
  Client client(config);
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  proto::JoinNonce nonce{};
  nonce[5] = 42;
  server.send_challenge(nonce, "");
  REQUIRE(pump(client, server, [&] { return server.find<proto::JoinProof>().has_value(); }));
  CHECK(std::get<proto::JoinProof>(server.received[*server.find<proto::JoinProof>()].message).proof ==
        proto::join_proof("", nonce, server.client_share, server.server_share));
}

TEST_CASE("client: the player key goes sealed in JOIN_PROOF, never in the plain HELLO") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.join_password = "hunter2";
  proto::PlayerKey key{};
  key.fill(0x5a);
  config.player_key = key;
  Client client(config);
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  // Not in the HELLO's bytes.
  const auto& hello_raw = server.received[*server.find<proto::Hello>()].raw;
  CHECK(std::search(hello_raw.begin(), hello_raw.end(), key.begin(), key.end()) == hello_raw.end());
  proto::JoinNonce nonce{};
  nonce[0] = 4;
  server.send_challenge(nonce, "hunter2");
  REQUIRE(pump(client, server, [&] { return server.cipher != nullptr; }));
  const auto& proof = std::get<proto::JoinProof>(server.received[*server.find<proto::JoinProof>()].message);
  REQUIRE(proof.player_key.has_value());
  CHECK(std::search(proof.player_key->begin(), proof.player_key->end(), key.begin(), key.end()) ==
        proof.player_key->end());
  CHECK(server.player_key == key);  // opens with this connection's keys
}

TEST_CASE("client: after the challenge the traffic is encrypted both ways") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.join_password = "hunter2";
  Client client(config);
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  CHECK_FALSE(client.encrypted());
  // The HELLO offers a key share.
  CHECK(std::get<proto::Hello>(server.received[*server.find<proto::Hello>()].message)
            .key_share.has_value());
  proto::JoinNonce nonce{};
  nonce[0] = 9;
  server.send_challenge(nonce, "hunter2");
  // The proof is plain; from it on the FakeServer uses its keys.
  REQUIRE(pump(client, server, [&] { return server.cipher != nullptr; }));
  CHECK(client.encrypted());

  // A plain WELCOME is dropped now: it could be anyone's.
  const std::size_t rejected = client.rejected_count();
  {
    auto keep = std::move(server.cipher);
    server.send(proto::Welcome{1, 5, 20, {}}, proto::kChannelSession);
    pump(client, server, [] { return false; }, 200);
    server.cipher = std::move(keep);
  }
  CHECK(client.rejected_count() > rejected);
  CHECK(client.state() == State::handshaking);

  // A sealed one is taken, and what the client sends opens with our keys.
  server.send(proto::Welcome{1, 5, 20, {}}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  REQUIRE(client.send_chat("hi"));
  REQUIRE(pump(client, server, [&] { return server.find<proto::Chat>().has_value(); }));
  CHECK(std::get<proto::Chat>(server.received[*server.find<proto::Chat>()].message).text == "hi");
}

TEST_CASE("client: a challenge without a key share is refused, never answered plain") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.join_password = "hunter2";
  Client client(config);
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  server.send(proto::JoinChallenge{}, proto::kChannelSession);  // someone took the share out
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  CHECK_FALSE(server.find<proto::JoinProof>().has_value());
  CHECK_FALSE(client.encrypted());
  CHECK(client.state() == State::refused);
}

TEST_CASE("client: an unknown refusal reason is kept") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  server.send_bytes({0x03, 0x00, 0x01, 0x00, 0x63}, proto::kChannelSession);  // REFUSED 99
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  const Event& refused = events.all[*events.find(EventKind::refused)];
  CHECK(static_cast<int>(refused.refuse_reason) == 99);
  CHECK(refuse_reason_text(refused.refuse_reason) == "unknown reason");
}

// fix-refusal-text-in-game-0152: the next step names what the player used to join: the menu's rows, or the launcher's
// files, on this system. The words before the first ':' (menu rows, problem report filters) are the same for all.
TEST_CASE("client: a refusal's next step follows how the player joined, and the system") {
  using R = proto::RefuseReason;
  const auto has = [](const std::string& text, const char* word) { return text.find(word) != std::string::npos; };
  const auto head = [](std::string_view text) { return std::string(text.substr(0, text.find(':'))); };
  Event e;
  e.kind = EventKind::refused;
  for (const R reason : {R::wrong_protocol_version, R::wrong_game_build, R::server_full, R::name_taken, R::bad_name,
                         R::bad_password, R::kicked, R::banned, R::not_let_in, R::wrong_coop_version, R::wrong_world,
                         R::world_not_ready, R::mods_differ, R::no_player_key, R::not_encrypted, R::host_ended}) {
    e.refuse_reason = reason;
    for (const bool menu : {false, true}) {
      for (const bool on_linux : {false, true}) {
        for (const bool reconnecting : {false, true}) {
          INFO("reason ", static_cast<int>(reason), " menu ", menu, " linux ", on_linux, " again ", reconnecting);
          e.from_menu = menu;
          e.reconnecting = reconnecting;
          const std::string text = refuse_text(e, on_linux);
          const std::string next = refuse_next_step(e, on_linux);
          if (menu || on_linux) {   // (a .bat file is the Windows launcher's only)
            CHECK_FALSE(has(text, ".bat"));
            CHECK_FALSE(has(next, ".bat"));
          }
          if (!on_linux) CHECK_FALSE(has(text + next, ".sh"));
          if (!(reason == R::bad_password && reconnecting)) CHECK(head(text) == head(refuse_reason_text(reason)));
          if (menu) CHECK(next.empty() == (reason == R::host_ended));
          // The Windows launcher keeps its words.
          if (!menu && !on_linux && !reconnecting) CHECK(text == refuse_reason_text(reason));
        }
      }
    }
  }
  e.reconnecting = false;
  e.refuse_reason = R::bad_password;
  e.from_menu = true;
  CHECK(has(refuse_text(e, false), "Password row"));
  CHECK(has(refuse_next_step(e, false), "Password row"));
  e.from_menu = false;
  CHECK(has(refuse_text(e, false), "Join.bat"));
  CHECK(has(refuse_next_step(e, false), "Join.bat"));
  CHECK(refuse_next_step(e, true).empty());
  e.refuse_reason = R::wrong_protocol_version;
  for (const bool menu : {false, true}) {
    e.from_menu = menu;
    CHECK(has(refuse_text(e, true), "start-squadala.sh"));
    CHECK(has(refuse_next_step(e, true), "start-squadala.sh"));
  }
  // The host's own password on its network, and a reason of a newer server.
  e.refuse_reason = R::bad_password;
  e.same_network_key = true;
  CHECK(refuse_text(e, false).starts_with("this host asks for its join password on its own network too"));
  CHECK(has(refuse_next_step(e, false), "Password row"));
  e.same_network_key = false;
  e.refuse_reason = static_cast<R>(99);
  CHECK(refuse_text(e, false) == "unknown reason");
  CHECK(refuse_next_step(e, false).empty());
}

TEST_CASE("client: a version refusal tells the player to update every kit (0.11.5 vs 0.11.6)") {
  const std::string_view text = refuse_reason_text(proto::RefuseReason::wrong_protocol_version);
  CHECK(text.starts_with("wrong protocol version"));
  CHECK(text.find("Update.bat") != std::string_view::npos);
}

TEST_CASE("client: another co-op release than the host's tells the player to update the older kit") {
  const std::string_view text = refuse_reason_text(proto::RefuseReason::wrong_coop_version);
  CHECK(text.starts_with("another co-op version"));
  CHECK(text.find("Update.bat") != std::string_view::npos);
}

// fix-owner-online-kick-rejoin-loop-0152: any REFUSED, the public game's mods gate (mods_differ) and a reason this
// client does not know too: ignored, the close after it was a lost connection and the game rejoined over and over.
TEST_CASE("client: taken out after WELCOME (kicked, banned, its mods, any reason), it stops and does not join again") {
  for (const auto reason : {proto::RefuseReason::kicked, proto::RefuseReason::banned, proto::RefuseReason::mods_differ,
                            proto::RefuseReason::server_full, static_cast<proto::RefuseReason>(99)}) {
    CAPTURE(static_cast<int>(reason));
    FakeServer server;
    Client client(config_for(server));
    Events events;
    REQUIRE(client.start());
    welcome_client(client, server);
    REQUIRE(wait_event(client, server, events, EventKind::welcomed));
    server.send(proto::Refused{reason}, proto::kChannelSession);
    REQUIRE(wait_event(client, server, events, EventKind::refused));
    CHECK(events.all[*events.find(EventKind::refused)].refuse_reason == reason);
    CHECK(events.all[*events.find(EventKind::refused)].taken_out);
    CHECK(client.state() == State::refused);
    CHECK(client.players().empty());
    CHECK_FALSE(client.send(proto::Chat{0, "still here?"}));
    // Well past the first retry delay: no second attempt.
    pump(client, server, [] { return false; }, 400);
    CHECK(server.connects == 1);
    CHECK(events.count(EventKind::refused) == 1);
    CHECK(events.count(EventKind::disconnected) == 0);
  }
}

TEST_CASE("client: a kick after WELCOME carries the server's why, its up time and way (fix-client-disconnect-why-0152)") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  server.send(proto::Chat{proto::kPlayerSelf, "you were kicked by the server (too many refused spawns or world changes)"},
              proto::kChannelSession);
  server.send(proto::Refused{proto::RefuseReason::kicked}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  const Event& kicked = events.all[*events.find(EventKind::refused)];
  CHECK(kicked.text == "you were kicked by the server (too many refused spawns or world changes)");
  CHECK(kicked.way == "server");
  const auto line = link_end_line(kicked);
  REQUIRE(line.has_value());
  CHECK(line->starts_with("coop: link ended: kicked (you were kicked by the server (too many refused spawns"));
  CHECK(line->find("; path direct (server))") != std::string::npos);
  CHECK(link_end_cause(kicked) == "kicked");
}

TEST_CASE("client: a kick with no server line before it says no why was sent") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  server.send(proto::Refused{proto::RefuseReason::banned}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  const Event& banned = events.all[*events.find(EventKind::refused)];
  CHECK(banned.text.empty());
  CHECK(link_end_line(banned).value_or("").starts_with("coop: link ended: banned (by the host; no why sent; up "));
}

TEST_CASE("client: taken out for its mods after WELCOME logs that, not a lost link (fix-client-disconnect-why-0152)") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  server.send(proto::Chat{proto::kPlayerSelf, "grief 1: the host does not have it on: switch it off"}, proto::kChannelSession);
  server.send(proto::Refused{proto::RefuseReason::mods_differ}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  const Event& out = events.all[*events.find(EventKind::refused)];
  CHECK(out.up_ms != 0);
  CHECK(link_end_line(out).value_or("").starts_with(
      "coop: link ended: taken out by the host's server (your mods differ from the host's"));
}

TEST_CASE("client: comes back after the server drops it") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));

  server.drop();
  REQUIRE(wait_event(client, server, events, EventKind::disconnected));
  CHECK(events.all[*events.find(EventKind::disconnected)].drop_reason ==
        DropReason::connection_lost);
  // fix-client-disconnect-why-0152: a close by the server, not a time-out.
  CHECK_FALSE(events.all[*events.find(EventKind::disconnected)].silent);
  CHECK(link_end_line(events.all[*events.find(EventKind::disconnected)])
            .value_or("")
            .starts_with("coop: link ended: closed by the host's server ("));
  CHECK(client.state() != State::connected);
  CHECK_FALSE(client.send(proto::Chat{0, "while down"}));

  // It connects again and sends HELLO again; WELCOME makes it "reconnected".
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::reconnected));
  CHECK(server.connects == 2);
  CHECK(client.state() == State::connected);
  CHECK(events.count(EventKind::welcomed) == 1);
  CHECK(client.send(proto::Chat{0, "back"}));
  CHECK(rejoin_try_line(events.all[*events.find(EventKind::reconnected)]) == "coop: rejoin try 1 got back in");
}

TEST_CASE("client: a wrong join password on an automatic reconnect says the host restarted") {
  // Issue 85: the host's server crashed and was started again, so it has a new
  // password; the old one is refused when the client comes back by itself.
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  server.drop();
  REQUIRE(wait_event(client, server, events, EventKind::disconnected));

  const std::size_t from = server.received.size();
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>(from).has_value(); }));
  key_client(client, server);
  server.cipher.reset();  // the real server refuses a wrong password in plain
  server.send(proto::Refused{proto::RefuseReason::bad_password}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  const Event& refused = events.all[*events.find(EventKind::refused)];
  CHECK(refused.reconnecting);
  CHECK(refuse_text(refused).starts_with("the host restarted its server"));
  CHECK(refuse_text(refused).find("new invite") != std::string_view::npos);
  CHECK(client.state() == State::refused);

  // Other reasons on a reconnect keep their own text.
  Event full = refused;
  full.refuse_reason = proto::RefuseReason::server_full;
  CHECK(refuse_text(full) == refuse_reason_text(proto::RefuseReason::server_full));
}

TEST_CASE("client: a server that vanishes is noticed by the timeout") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.timeout_ms = 1000;
  config.host_silence_timeout_ms = 1000;  // (connected: the host's silence limit is the one that counts)
  Client client(config);
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));

  server.vanish();
  REQUIRE(wait_event(client, server, events, EventKind::disconnected, 5000));
  // fix-client-disconnect-why-0152: nothing came: a time-out, said so.
  const Event& lost = events.all[*events.find(EventKind::disconnected)];
  CHECK(lost.silent);
  CHECK(lost.link.quiet_ms >= 500);
  CHECK(link_end_cause(lost) == "timeout");
  CHECK(link_end_line(lost).value_or("").starts_with("coop: link ended: timeout (nothing came from the host's server"));
  // The server is still there, so the client gets back in.
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::reconnected));
}

TEST_CASE("client: once connected, a silent server is waited for host_silence_timeout_ms, not timeout_ms") {
  // fix-net-host-stall-guest-drop-0143: a hosting game that stands still (no load) holds its server thread with it;
  // the guest's connected link must outlast timeout_ms and still end at the host silence limit.
  FakeServer server;
  ClientConfig config = config_for(server);
  config.timeout_ms = 500;
  config.host_silence_timeout_ms = 2500;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));

  server.vanish();
  CHECK_FALSE(wait_event(client, server, events, EventKind::disconnected, 1500));  // three times timeout_ms
  CHECK(client.state() == State::connected);
  REQUIRE(wait_event(client, server, events, EventKind::disconnected, 5000));
}

TEST_CASE("client: no answer to HELLO counts as a failed attempt and retries") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.handshake_timeout_ms = 300;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  REQUIRE(wait_event(client, server, events, EventKind::connect_failed));
  CHECK(events.all[*events.find(EventKind::connect_failed)].drop_reason ==
        DropReason::handshake_timeout);
  CHECK(client.failed_attempts() >= 1);
  const auto first_hello = server.find<proto::Hello>();
  REQUIRE(first_hello.has_value());

  // The retry is answered this time; the first WELCOME is "welcomed".
  welcome_client(client, server, 0, *first_hello + 1);
  CHECK(server.connects == 2);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  CHECK(client.failed_attempts() == 0);
}

TEST_CASE("client: rejoin tries are numbered from 1 after a drop (fix-client-disconnect-why-0152)") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.handshake_timeout_ms = 500;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  server.drop();
  REQUIRE(wait_event(client, server, events, EventKind::disconnected));
  REQUIRE(wait_event(client, server, events, EventKind::connect_failed));  // the first try's HELLO is not answered
  CHECK(rejoin_try_line(events.all[*events.find(EventKind::connect_failed)])
            .value_or("")
            .starts_with("coop: rejoin try 1 failed: no answer to the join ("));
  welcome_client(client, server, 0, server.received.size());
  REQUIRE(wait_event(client, server, events, EventKind::reconnected));
  CHECK(rejoin_try_line(events.all[*events.find(EventKind::reconnected)]) == "coop: rejoin try 2 got back in");
}

TEST_CASE("client: a packet bigger than any message is never assembled") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));

  // 100 KB: more than the 4 + 65535 bytes any message can take. ENet must
  // refuse its fragments, so it never reaches decode (or the heap).
  const std::size_t rejected = client.rejected_count();
  std::vector<std::uint8_t> big(100'000, 0);
  big[0] = 0x09;
  server.send_bytes(big, proto::kChannelSession);
  pump(client, server, [] { return false; }, 300);
  CHECK(client.rejected_count() == rejected);
  CHECK(client.state() == State::connected);
}

TEST_CASE("client: one service() handles a bounded number of events") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.max_events_per_service = 8;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  events.all.clear();

  constexpr int kSent = 40;
  for (int i = 0; i < kSent; ++i) {
    server.send(proto::Chat{1, std::to_string(i)}, proto::kChannelSession);
  }
  // All of it is in the client's socket before one service().
  server.clock.landed();
  client.service(0);
  events.drain(client);
  CHECK(events.count(EventKind::message) <= 8);
  CHECK(events.count(EventKind::message) >= 1);

  // The rest comes in later calls, in order.
  REQUIRE(pump(client, server, [&] {
    events.drain(client);
    return events.count(EventKind::message) == kSent;
  }));
  int n = 0;
  for (const auto& e : events.all) {
    if (e.kind != EventKind::message) continue;
    CHECK(e.message == proto::Message{proto::Chat{1, std::to_string(n)}});
    ++n;
  }
}

TEST_CASE("client: a PING flood gets a bounded number of PONGs") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));

  const std::size_t before = server.received.size();
  for (std::uint64_t i = 1; i <= 50; ++i) {
    server.send(proto::Ping{i}, proto::kChannelSession);
  }
  pump(client, server, [] { return false; }, 200);
  int pongs = 0;
  for (std::size_t i = before; i < server.received.size(); ++i) {
    pongs += std::holds_alternative<proto::Pong>(server.received[i].message) ? 1 : 0;
  }
  CHECK(pongs >= 1);
  CHECK(pongs <= 6);  // a burst of 4, then one each 125 ms
  CHECK(client.state() == State::connected);
}

TEST_CASE("client: a server that welcomes and drops at once does not reset the backoff") {
  FakeServer server;
  Client client(config_for(server));  // retries 50 ms doubling to 400 ms
  Events events;
  REQUIRE(client.start());

  std::uint64_t last_gap_ms = 0;
  std::size_t hello_from = 0;
  for (int cycle = 0; cycle < 4; ++cycle) {
    welcome_client(client, server, 0, hello_from);
    REQUIRE(wait_event(client, server, events,
                       cycle == 0 ? EventKind::welcomed : EventKind::reconnected));
    server.drop();
    REQUIRE(wait_event(client, server, events, EventKind::disconnected));
    const std::uint64_t dropped_at = server.clock.ms();
    const int connects = server.connects;
    hello_from = server.received.size();
    REQUIRE(pump(client, server, [&] { return server.connects > connects; }));
    last_gap_ms = server.clock.ms() - dropped_at;
  }
  // 50, 100, 200, 400: the fourth wait is the longest, not 50 again.
  CHECK(last_gap_ms >= 300);
}

TEST_CASE("client: an injected clock that steps back does not end the attempt") {
  FakeServer server;
  ClientConfig config = config_for(server);
  std::uint64_t fake_now = 1'000'000'000'000;
  config.now_us = [&fake_now] { return fake_now; };
  config.handshake_timeout_ms = 1000;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));

  fake_now -= 1000;
  pump(client, server, [] { return false; }, 200);
  events.drain(client);
  CHECK(events.count(EventKind::connect_failed) == 0);
  CHECK(client.state() == State::handshaking);

  fake_now += 2'000'000;
  REQUIRE(wait_event(client, server, events, EventKind::connect_failed));
  CHECK(events.all[*events.find(EventKind::connect_failed)].drop_reason ==
        DropReason::handshake_timeout);
}

TEST_CASE("client: every refusal reason the protocol has is named") {
  CHECK(refuse_reason_text(proto::RefuseReason::wrong_protocol_version) ==
        "wrong protocol version: this game and the server are different releases; "
        "run Update.bat in every kit, the host's too");
  CHECK(refuse_reason_text(proto::RefuseReason::wrong_game_build) == "wrong game build");
  CHECK(refuse_reason_text(proto::RefuseReason::server_full) == "server full");
  CHECK(refuse_reason_text(proto::RefuseReason::name_taken) == "name taken");
  CHECK(refuse_reason_text(proto::RefuseReason::bad_name) == "bad name");
  CHECK(refuse_reason_text(proto::RefuseReason::bad_password).starts_with("wrong join password"));
  CHECK(refuse_reason_text(proto::RefuseReason::kicked).starts_with("the host took you out"));
  CHECK(refuse_reason_text(proto::RefuseReason::banned).starts_with("the host banned you"));
  CHECK(refuse_reason_text(proto::RefuseReason::not_let_in).starts_with("the host did not let you in"));
  CHECK(refuse_reason_text(proto::RefuseReason::wrong_coop_version).starts_with("another co-op version"));
  CHECK(refuse_reason_text(proto::RefuseReason::host_ended) == "the host ended the session");
  CHECK(refuse_reason_text(proto::RefuseReason::wrong_world).find("randomizer seed") != std::string_view::npos);
  CHECK(refuse_reason_text(proto::RefuseReason::world_not_ready).find("checking its randomizer seed") !=
        std::string_view::npos);
  CHECK(refuse_reason_text(proto::RefuseReason::mods_differ).starts_with("your mods differ from the host's"));
  CHECK(refuse_reason_text(proto::RefuseReason::no_player_key).starts_with("public games need this game's player key"));
  CHECK(refuse_reason_text(static_cast<proto::RefuseReason>(15)) == "unknown reason");
}

TEST_CASE("client: send_chat sends CHAT and refuses empty, long or bad text") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  CHECK_FALSE(client.send_chat("before the welcome"));
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));

  const std::string longest(kMaxChatChars, 'a');
  std::string accented;  // 200 characters of 2 bytes each
  for (std::size_t i = 0; i < kMaxChatChars; ++i) accented += "\xc3\xa9";
  CHECK(client.send_chat("hi"));
  CHECK(client.send_chat(longest));
  CHECK(client.send_chat(accented));
  CHECK_FALSE(client.send_chat(""));
  CHECK_FALSE(client.send_chat(longest + "a"));
  CHECK_FALSE(client.send_chat(accented + "\xc3\xa9"));
  CHECK_FALSE(client.send_chat("line\nbreak"));  // a control character
  CHECK_FALSE(client.send_chat("\xc3"));         // cut-off UTF-8

  const std::size_t from = 0;
  REQUIRE(pump(client, server, [&] {
    std::size_t chats = 0;
    for (std::size_t i = from; i < server.received.size(); ++i) {
      chats += std::holds_alternative<proto::Chat>(server.received[i].message) ? 1 : 0;
    }
    return chats >= 3;
  }));
  pump(client, server, [] { return false; }, 100);
  std::vector<std::string> texts;
  for (const auto& r : server.received) {
    if (const auto* chat = std::get_if<proto::Chat>(&r.message)) {
      CHECK(r.channel == proto::kChannelSession);
      CHECK(chat->player_number == proto::kPlayerSelf);
      texts.push_back(chat->text);
    }
  }
  CHECK(texts == std::vector<std::string>{"hi", longest, accented});

  client.stop();
  CHECK_FALSE(client.send_chat("after stop"));
}

TEST_CASE("client: a relayed CHAT becomes a chat event with its sender") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);  // we are 2, Saria is 1
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));

  server.send(proto::Chat{3, "nobody"}, proto::kChannelSession);  // not in the room
  server.send(proto::Chat{2, "echo"}, proto::kChannelSession);    // our own number
  server.send(proto::Chat{1, "hey"}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::chat));
  pump(client, server, [] { return false; }, 100);
  events.drain(client);
  CHECK(events.count(EventKind::chat) == 1);
  const std::size_t chat_at = *events.find(EventKind::chat);
  const Event& chat = events.all[chat_at];
  CHECK(chat.player == 1);
  CHECK(chat.text == "hey");
  CHECK(chat.channel == proto::kChannelSession);
  // The raw message comes first, for hosts that read every message.
  const auto message_at = events.find(EventKind::message);
  REQUIRE(message_at.has_value());
  CHECK(*message_at + 1 == chat_at);
  CHECK(events.all[*message_at].message == proto::Message{proto::Chat{1, "hey"}});
  CHECK(events.count(EventKind::message) == 1);
  CHECK(client.rejected_count() == 2);
}

TEST_CASE("client: the player list follows joins, statuses, leaves and reconnects") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  CHECK(client.players().empty());
  welcome_client(client, server);  // we are 2, Saria is 1
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));

  const Player saria{1, "Saria", std::nullopt, false, std::nullopt};
  const Player link{2, "Link", std::nullopt, true, std::nullopt};
  CHECK(client.players() == std::vector<Player>{saria, link});
  CHECK(client.find_player(4) == nullptr);

  // Join.
  server.send(proto::PlayerJoined{3, "Zelda"}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::player_joined));
  const Event joined = events.all[*events.find(EventKind::player_joined)];
  CHECK(joined.player == 3);
  CHECK(joined.nickname == "Zelda");
  REQUIRE(client.players().size() == 3);
  CHECK(client.players()[2] == Player{3, "Zelda", std::nullopt, false, std::nullopt});

  // Status, theirs received and ours sent; unknown bits are kept.
  const std::uint8_t flags = proto::status::paused | 0x80;
  server.send(proto::PlayerStatus{3, flags}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::player_status));
  const Event status = events.all[*events.find(EventKind::player_status)];
  CHECK(status.player == 3);
  CHECK(status.status_flags == flags);
  REQUIRE(client.find_player(3) != nullptr);
  CHECK(client.find_player(3)->status == flags);
  CHECK(client.send(proto::PlayerStatus{0, proto::status::loading}));
  CHECK(client.find_player(2)->status == proto::status::loading);

  // Refused: a leave or a status for nobody, a join, leave or status for us.
  const std::size_t rejected = client.rejected_count();
  server.send(proto::PlayerStatus{4, 0}, proto::kChannelSession);
  server.send(proto::PlayerLeft{4, proto::LeaveReason::left}, proto::kChannelSession);
  server.send(proto::PlayerJoined{2, "Impostor"}, proto::kChannelSession);
  server.send(proto::PlayerLeft{2, proto::LeaveReason::kicked}, proto::kChannelSession);
  server.send(proto::PlayerStatus{2, proto::status::dead}, proto::kChannelSession);
  REQUIRE(pump(client, server, [&] { return client.rejected_count() == rejected + 5; }));
  CHECK(client.players().size() == 3);
  CHECK(client.find_player(2)->status == proto::status::loading);

  // Leave: the event keeps the nickname; an unknown reason is kept raw.
  server.send(proto::PlayerLeft{3, static_cast<proto::LeaveReason>(9)},
              proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::player_left));
  const Event left = events.all[*events.find(EventKind::player_left)];
  CHECK(left.player == 3);
  CHECK(left.nickname == "Zelda");
  CHECK(static_cast<int>(left.leave_reason) == 9);
  CHECK(client.players() == std::vector<Player>{saria, Player{2, "Link", proto::status::loading, true, std::nullopt}});

  // A join for a number already in the room replaces that player.
  const std::size_t before = events.all.size();
  server.send(proto::PlayerJoined{1, "Mido"}, proto::kChannelSession);
  REQUIRE(pump(client, server, [&] {
    events.drain(client);
    return events.find(EventKind::player_joined, before).has_value();
  }));
  CHECK(client.find_player(1)->nickname == "Mido");
  CHECK(client.players().size() == 2);

  // A drop empties the list; the next WELCOME rebuilds it with no statuses.
  server.drop();
  REQUIRE(wait_event(client, server, events, EventKind::disconnected));
  CHECK(client.players().empty());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::reconnected));
  CHECK(client.players() == std::vector<Player>{saria, link});

  client.stop();
  CHECK(client.players().empty());
}

TEST_CASE("issue 163: the client shows its rejoin token before HELLO on the next connection") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  // The first connection has no token to show.
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  CHECK_FALSE(server.find<proto::RejoinClaim>().has_value());
  CHECK_FALSE(client.has_rejoin_token());

  proto::RejoinTokenBytes token{};
  for (std::size_t i = 0; i < token.size(); ++i) token[i] = static_cast<std::uint8_t>(i * 7 + 1);
  const std::size_t rejected = client.rejected_count();
  server.send(proto::RejoinToken{token}, proto::kChannelSession);
  REQUIRE(pump(client, server, [&] { return client.has_rejoin_token(); }));
  CHECK(client.rejected_count() == rejected);

  // Dropped: the next connection shows the token, then sends HELLO.
  const std::size_t from = server.received.size();
  server.drop();
  REQUIRE(wait_event(client, server, events, EventKind::disconnected));
  welcome_client(client, server, 0, from);
  const auto claim = server.find<proto::RejoinClaim>(from);
  const auto hello = server.find<proto::Hello>(from);
  REQUIRE(claim.has_value());
  REQUIRE(hello.has_value());
  CHECK(*claim < *hello);
  CHECK(std::get<proto::RejoinClaim>(server.received[*claim].message).token == token);
  CHECK(server.received[*claim].channel == proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::reconnected));
}

TEST_CASE("client: the new event kinds are named") {
  CHECK(to_string(EventKind::chat) == "chat");
  CHECK(to_string(EventKind::player_joined) == "player joined");
  CHECK(to_string(EventKind::player_left) == "player left");
  CHECK(to_string(EventKind::player_status) == "player status");
  CHECK(to_string(EventKind::waiting_for_host) == "waiting for host");
}

// ---- Shared flags and join partner ----

namespace {

// Answers the client's HELLO with WELCOME: we are `self`, the others given.
void welcome_as(Client& client, FakeServer& server, Events& events, std::uint8_t self,
                std::vector<proto::PlayerInfo> others,
                std::optional<std::uint8_t> host = std::nullopt, bool host_at_once = true) {
  // As the server does: WELCOME, then HOST (by default the lowest number
  // in, as if the players came in that order).
  std::uint8_t lowest = self;
  for (const auto& p : others) lowest = std::min(lowest, p.number);
  const std::uint8_t hosting = host.value_or(lowest);
  const std::size_t from = server.received.size();
  REQUIRE(pump(client, server, [&] {
    return server.find<proto::Hello>(from).has_value();
  }));
  key_client(client, server);
  proto::Welcome w;
  w.player_number = self;
  w.server_time_us = server.clock.us();
  w.tick_rate = 30;
  w.players = std::move(others);
  server.send(w, proto::kChannelSession);
  server.send(proto::Host{hosting}, proto::kChannelProgress);
  REQUIRE(pump(client, server, [&] {
    events.drain(client);
    // (host_at_once false: named host while it owes count changes, it hosts once the room is in: FLAG_LOAD)
    return client.state() == State::connected && (!host_at_once || client.host_number() == hosting);
  }));
}

// Waits for the server to get a message of type T from `from` on; its index.
template <typename T>
std::size_t wait_received(Client& client, FakeServer& server, std::size_t from) {
  std::optional<std::size_t> at;
  REQUIRE(pump(client, server, [&] {
    at = server.find<T>(from);
    return at.has_value();
  }));
  return *at;
}

// Messages of type T the server got from `from` on.
template <typename T>
std::size_t count_received(const FakeServer& server, std::size_t from) {
  std::size_t n = 0;
  for (std::size_t i = from; i < server.received.size(); ++i) {
    n += std::holds_alternative<T>(server.received[i].message) ? 1 : 0;
  }
  return n;
}

proto::FlagEntry bool_flag(std::uint32_t hash, bool value, std::uint16_t index = 0) {
  return {hash, index, proto::FlagKind::boolean, value ? 1u : 0u};
}

proto::FlagEntry key64_flag(std::uint64_t key, bool value) {
  return {proto::FlagKey::key64_flag(key), proto::FlagKind::boolean, value ? 1u : 0u};
}

proto::FlagEntry s32_flag(std::uint32_t hash, std::int32_t value) {
  return {hash, 0, proto::FlagKind::int32, static_cast<std::uint32_t>(value)};
}

// Services both ends for a while, for checks that something did not happen.
void settle(Client& client, FakeServer& server, Events& events, int ms = 100) {
  pump(client, server, [] { return false; }, ms);
  events.drain(client);
}

}  // namespace

TEST_CASE("client flags: set_flags sends one FLAG_SET per call, checked") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  CHECK_FALSE(client.set_flag(bool_flag(1, true)));  // not connected
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}});
  CHECK_FALSE(client.is_host());

  const std::size_t from = server.received.size();
  const std::vector<proto::FlagEntry> batch = {
      bool_flag(10, true), s32_flag(11, -5), bool_flag(10, false), bool_flag(10, true, 3)};
  CHECK(client.set_flags(batch));
  const std::size_t at = wait_received<proto::FlagSet>(client, server, from);
  CHECK(server.received[at].channel == proto::kChannelProgress);
  const auto& set = std::get<proto::FlagSet>(server.received[at].message);
  CHECK(set.player_number == proto::kPlayerSelf);
  // The same (hash, index) twice keeps the last value, in first-seen order.
  CHECK(set.flags == std::vector<proto::FlagEntry>{bool_flag(10, false), s32_flag(11, -5),
                                                    bool_flag(10, true, 3)});
  // A player's own change waits for the host's answer.
  CHECK(client.flags().empty());

  // Refused whole, nothing sent: none, a bool of 2, a NaN, a bad kind.
  const std::size_t sent = server.received.size();
  CHECK_FALSE(client.set_flags({}));
  CHECK_FALSE(client.set_flags(std::vector<proto::FlagEntry>{
      bool_flag(1, true), {2, 0, proto::FlagKind::boolean, 2}}));
  CHECK_FALSE(client.set_flag({3, 0, proto::FlagKind::float32, 0x7fc00000u}));
  CHECK_FALSE(client.set_flag({4, 0, static_cast<proto::FlagKind>(9), 0}));
  settle(client, server, events);
  CHECK(server.received.size() == sent);
  // More than one message's worth goes as several FLAG_SETs from one call.
  std::vector<proto::FlagEntry> many;
  for (std::uint32_t i = 0; i < proto::kMaxFlagEntries + 5; ++i) many.push_back(s32_flag(100 + i, 1));
  CHECK(client.set_flags(many));
  REQUIRE(pump(client, server, [&] { return count_received<proto::FlagSet>(server, sent) == 2; }));
  const auto first = server.find<proto::FlagSet>(sent);
  REQUIRE(first.has_value());
  CHECK(std::get<proto::FlagSet>(server.received[*first].message).flags.size() ==
        proto::kMaxFlagEntries);
}

TEST_CASE("client flags: every FLAG_STATE goes into the table with an event") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}});

  const std::size_t rejected = client.rejected_count();
  server.send(proto::FlagState{3, {bool_flag(1, true)}}, proto::kChannelProgress);  // nobody
  server.send(proto::FlagState{2, {bool_flag(1, true)}}, proto::kChannelProgress);  // us
  server.send(proto::FlagState{1, {bool_flag(7, true), s32_flag(8, 42)}},
              proto::kChannelProgress);
  REQUIRE(wait_event(client, server, events, EventKind::flag_state));
  const Event& state = events.all[*events.find(EventKind::flag_state)];
  CHECK(state.player == 1);
  CHECK(state.channel == proto::kChannelProgress);
  CHECK(state.flags == std::vector<proto::FlagEntry>{bool_flag(7, true), s32_flag(8, 42)});
  CHECK(client.rejected_count() == rejected + 2);
  CHECK(client.flags().size() == 2);
  CHECK(client.find_flag(8) == s32_flag(8, 42));
  CHECK_FALSE(client.find_flag(8, 1).has_value());

  // A later state wins over the table, as over the game's own change.
  server.send(proto::FlagState{1, {s32_flag(8, 7)}}, proto::kChannelProgress);
  const std::size_t before = events.all.size();
  REQUIRE(pump(client, server, [&] {
    events.drain(client);
    return events.find(EventKind::flag_state, before).has_value();
  }));
  CHECK(client.find_flag(8) == s32_flag(8, 7));
  CHECK(events.count(EventKind::flag_state) == 2);
}

TEST_CASE("client flags: a snapshot in parts gives one event and synced") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}});
  CHECK_FALSE(client.synced());

  // A state from before goes; the snapshot is the whole table.
  server.send(proto::FlagState{1, {bool_flag(99999, true)}}, proto::kChannelProgress);
  REQUIRE(wait_event(client, server, events, EventKind::flag_state));

  // Three small parts, as split_snapshot would make of a bigger table.
  std::vector<proto::FlagEntry> table;
  std::vector<proto::FlagSnapshot> parts_list;
  for (std::uint16_t p = 0; p < 3; ++p) {
    proto::FlagSnapshot part{p, 3, {}};
    for (std::uint32_t i = 0; i < 4; ++i) {
      part.flags.push_back(s32_flag(p * 10u + i + 1, static_cast<std::int32_t>(i)));
    }
    table.insert(table.end(), part.flags.begin(), part.flags.end());
    parts_list.push_back(std::move(part));
  }
  const auto* parts = &parts_list;

  // Out of order: part 1 with no part 0 is refused, and so is part 2 after 0.
  const std::size_t rejected = client.rejected_count();
  server.send((*parts)[1], proto::kChannelProgress);
  server.send((*parts)[0], proto::kChannelProgress);
  server.send((*parts)[2], proto::kChannelProgress);
  REQUIRE(pump(client, server, [&] { return client.rejected_count() == rejected + 2; }));
  settle(client, server, events);
  CHECK_FALSE(client.synced());
  CHECK(events.count(EventKind::flag_snapshot) == 0);

  // In order: not synced until the last part.
  server.send((*parts)[0], proto::kChannelProgress);
  server.send((*parts)[1], proto::kChannelProgress);
  settle(client, server, events);
  CHECK_FALSE(client.synced());
  CHECK(events.count(EventKind::flag_snapshot) == 0);
  server.send((*parts)[2], proto::kChannelProgress);
  REQUIRE(wait_event(client, server, events, EventKind::flag_snapshot));
  CHECK(client.synced());
  CHECK(events.count(EventKind::flag_snapshot) == 1);
  CHECK(events.all[*events.find(EventKind::flag_snapshot)].flags == table);
  CHECK(client.flags().size() == table.size());
  CHECK_FALSE(client.find_flag(99999).has_value());
  CHECK(client.rejected_count() == rejected + 2);

  // An empty table is one empty part.
  server.send(proto::FlagSnapshot{0, 1, {}}, proto::kChannelProgress);
  const std::size_t before = events.all.size();
  REQUIRE(pump(client, server, [&] {
    events.drain(client);
    return events.find(EventKind::flag_snapshot, before).has_value();
  }));
  CHECK(client.flags().empty());
  CHECK(client.synced());
}

TEST_CASE("client flags: the host answers FLAG_SET through its callback") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 1, {{2, "Saria"}, {3, "Zelda"}});
  CHECK(client.is_host());

  // Default: accept every value; the answer is a FLAG_STATE, applied here too.
  std::size_t from = server.received.size();
  server.send(proto::FlagSet{2, {bool_flag(5, true), s32_flag(6, 3)}}, proto::kChannelProgress);
  std::size_t at = wait_received<proto::FlagState>(client, server, from);
  CHECK(server.received[at].channel == proto::kChannelProgress);
  CHECK(std::get<proto::FlagState>(server.received[at].message) ==
        proto::FlagState{0, {bool_flag(5, true), s32_flag(6, 3)}});
  REQUIRE(wait_event(client, server, events, EventKind::flag_state));
  const std::size_t state_at = *events.find(EventKind::flag_state);
  CHECK(events.all[state_at].player == 1);  // our own answer
  CHECK(events.all[state_at - 1].kind == EventKind::message);
  CHECK(client.find_flag(5) == bool_flag(5, true));

  // A callback that changes one, refuses one already in the table (sent back
  // with the table's value), refuses one not in it (left out), returns a bad
  // value (taken as refused), and gives another hash (kept as asked).
  std::vector<std::uint8_t> askers;
  client.set_flag_answer([&](std::uint8_t player, const proto::FlagEntry& asked)
                             -> std::optional<proto::FlagEntry> {
    askers.push_back(player);
    switch (asked.key.hash) {
      case 6: return s32_flag(6, 100);
      case 5: return std::nullopt;
      case 20: return std::nullopt;
      case 21: return proto::FlagEntry{21, 0, proto::FlagKind::boolean, 7};
      default: return s32_flag(999, 1);
    }
  });
  from = server.received.size();
  server.send(proto::FlagSet{3, {s32_flag(6, 4), bool_flag(5, false), bool_flag(20, true),
                                 bool_flag(21, true), s32_flag(22, 9)}},
              proto::kChannelProgress);
  at = wait_received<proto::FlagState>(client, server, from);
  CHECK(std::get<proto::FlagState>(server.received[at].message).flags ==
        std::vector<proto::FlagEntry>{s32_flag(6, 100), bool_flag(5, true), s32_flag(22, 1)});
  CHECK(askers == std::vector<std::uint8_t>{3, 3, 3, 3, 3});
  CHECK(client.find_flag(6) == s32_flag(6, 100));
  CHECK_FALSE(client.find_flag(20).has_value());

  // All refused and none known: no FLAG_STATE, no flag_state event.
  client.set_flag_answer([](std::uint8_t, const proto::FlagEntry&) {
    return std::optional<proto::FlagEntry>{};
  });
  settle(client, server, events);
  from = server.received.size();
  const int states = events.count(EventKind::flag_state);
  server.send(proto::FlagSet{2, {bool_flag(30, true)}}, proto::kChannelProgress);
  settle(client, server, events, 200);
  CHECK_FALSE(server.find<proto::FlagState>(from).has_value());
  CHECK(events.count(EventKind::flag_state) == states);

  // The host's own change goes out as FLAG_STATE and into the table, no event.
  client.set_flag_answer({});
  from = server.received.size();
  CHECK(client.set_flag(bool_flag(40, true)));
  at = wait_received<proto::FlagState>(client, server, from);
  CHECK(std::get<proto::FlagState>(server.received[at].message).flags ==
        std::vector<proto::FlagEntry>{bool_flag(40, true)});
  CHECK(client.find_flag(40) == bool_flag(40, true));
  CHECK_FALSE(server.find<proto::FlagSet>(from).has_value());

  // A FLAG_SET from a player whose PLAYER_LEFT came first (channel 0 is
  // not ordered against 1) is still answered: the answer is for everyone.
  int asked = 0;
  client.set_flag_answer([&](std::uint8_t, const proto::FlagEntry& f) {
    ++asked;
    return std::optional<proto::FlagEntry>{f};
  });
  const std::size_t rejected = client.rejected_count();
  from = server.received.size();
  server.send(proto::FlagSet{4, {bool_flag(41, true)}}, proto::kChannelProgress);
  at = wait_received<proto::FlagState>(client, server, from);
  CHECK(std::get<proto::FlagState>(server.received[at].message).flags ==
        std::vector<proto::FlagEntry>{bool_flag(41, true)});
  CHECK(asked == 1);

  // Our own FLAG_SET echoed (sent before we knew we host) is answered too,
  // without the callback: the table's value where it has one (40 was stated
  // since), else the asked one.
  from = server.received.size();
  server.send(proto::FlagSet{1, {bool_flag(40, false), bool_flag(42, true)}},
              proto::kChannelProgress);
  at = wait_received<proto::FlagState>(client, server, from);
  CHECK(std::get<proto::FlagState>(server.received[at].message).flags ==
        std::vector<proto::FlagEntry>{bool_flag(40, true), bool_flag(42, true)});
  CHECK(asked == 1);
  CHECK(client.find_flag(42) == bool_flag(42, true));
  CHECK(client.rejected_count() == rejected);
  client.set_flag_answer({});

  // The host's table goes to the server as FLAG_SNAPSHOT parts.
  from = server.received.size();
  std::vector<proto::FlagEntry> table;
  for (std::uint32_t i = 0; i < proto::kMaxFlagEntries + 1; ++i) table.push_back(s32_flag(i + 1, 1));
  CHECK(client.send_flag_snapshot(table));
  REQUIRE(pump(client, server, [&] { return count_received<proto::FlagSnapshot>(server, from) == 2; }));
  const auto part0 = server.find<proto::FlagSnapshot>(from);
  REQUIRE(part0.has_value());
  const auto& snap = std::get<proto::FlagSnapshot>(server.received[*part0].message);
  CHECK(snap.part == 0);
  CHECK(snap.part_count == 2);
  CHECK(server.received[*part0].channel == proto::kChannelProgress);
}

TEST_CASE("client flags: count deltas go to the host's game, never into the table") {
  auto delta = [](std::uint32_t hash, std::int32_t change) {
    return proto::FlagEntry{hash, 0, proto::FlagKind::count_delta,
                            static_cast<std::uint32_t>(change)};
  };
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());

  SUBCASE("as host") {
    welcome_as(client, server, events, 1, {{2, "Saria"}, {3, "Zelda"}});
    REQUIRE(client.is_host());
    // A delta with a value: the value is answered, the delta is handed to
    // our game in the event, whose watcher sends the total.
    std::size_t from = server.received.size();
    server.send(proto::FlagSet{2, {delta(7, 1), s32_flag(6, 3)}}, proto::kChannelProgress);
    const std::size_t at = wait_received<proto::FlagState>(client, server, from);
    CHECK(std::get<proto::FlagState>(server.received[at].message).flags ==
          std::vector<proto::FlagEntry>{s32_flag(6, 3)});
    const std::size_t seen_first = events.all.size();
    REQUIRE(wait_event(client, server, events, EventKind::flag_state));
    const auto& first = events.all[*events.find(EventKind::flag_state, seen_first)];
    CHECK(first.player == 1);
    CHECK(first.flags == std::vector<proto::FlagEntry>{s32_flag(6, 3), delta(7, 1)});
    CHECK_FALSE(client.find_flag(7).has_value());

    // Deltas only: no FLAG_STATE from the client, still an event.
    const int states = events.count(EventKind::flag_state);
    from = server.received.size();
    server.send(proto::FlagSet{3, {delta(7, -1)}}, proto::kChannelProgress);
    const std::size_t seen = events.all.size();
    REQUIRE(pump(client, server, [&] {
      events.drain(client);
      return events.count(EventKind::flag_state) > states;
    }));
    CHECK(events.all[*events.find(EventKind::flag_state, seen)].flags == std::vector<proto::FlagEntry>{delta(7, -1)});
    CHECK_FALSE(server.find<proto::FlagState>(from).has_value());

    // Our own delta echoed back: it is in our game already, not added again.
    server.send(proto::FlagSet{1, {delta(8, 1)}}, proto::kChannelProgress);
    settle(client, server, events, 200);
    CHECK(events.count(EventKind::flag_state) == states + 1);
    CHECK_FALSE(server.find<proto::FlagState>(from).has_value());

    // As host our own count goes out as its total; a delta is dropped.
    CHECK(client.set_flag(delta(9, 1)));
    settle(client, server, events, 200);
    CHECK_FALSE(server.find<proto::FlagState>(from).has_value());
    CHECK_FALSE(server.find<proto::FlagSet>(from).has_value());
  }
}

// Addendum 0151 + fix-steam-host-no-steam-0151: STEAM_HERE after the connection's HOST and only once the Steam helper has a
// guest link port, in every game: the official one (no hosting game) and a hosted one alike, whether its host has Steam
// or not (the server cannot tell; no Steam id is given where no link can come up).
TEST_CASE("client: STEAM_HERE goes after HOST and only once the helper's link port is known, hosted or not") {
  constexpr std::uint64_t kMember = 0x0110000100000a0aull;
  for (const bool no_host : {false, true}) {
    CAPTURE(no_host);
    FakeServer server;
    Client client(config_for(server));
    Events events;
    REQUIRE(client.start());
    client.set_steam_here(kMember);   // (the helper's ME before the join: kept)
    const std::size_t from = server.received.size();
    REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>(from).has_value(); }));
    key_client(client, server);
    proto::Welcome w;
    w.player_number = 2;
    w.server_time_us = server.clock.us();
    w.tick_rate = 30;
    w.players = {{1, "Saria"}};
    server.send(w, proto::kChannelSession);
    if (no_host) server.send(proto::LobbyBans{proto::lobby_bans::no_host, 0, 0, {}}, proto::kChannelSession);
    server.send(proto::Host{1}, proto::kChannelProgress);
    REQUIRE(pump(client, server, [&] {
      events.drain(client);
      return client.state() == State::connected && client.host_number() == 1 && client.no_host() == no_host;
    }));
    settle(client, server, events, 200);
    CHECK_FALSE(server.find<proto::SteamHere>(from).has_value());   // (no link port: nothing to gain, nothing told)
    const std::size_t linked = server.received.size();
    client.set_steam_link_port(27996);   // (the helper's LINK)
    std::size_t at = wait_received<proto::SteamHere>(client, server, linked);
    CHECK(std::get<proto::SteamHere>(server.received[at].message).member == kMember);
    settle(client, server, events, 100);
    CHECK_FALSE(server.find<proto::SteamHere>(at + 1).has_value());   // (once)
    const std::size_t gone = server.received.size();
    client.set_steam_here(0);   // (the helper ended)
    client.set_steam_link_port(0);
    at = wait_received<proto::SteamHere>(client, server, gone);
    CHECK(std::get<proto::SteamHere>(server.received[at].message).member == 0);
  }
}

TEST_CASE("client: a server with no hosting game (LOBBY_BANS no_host): HOST self keeps is_host, not hosts_rules") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 1, {{2, "Saria"}});
  CHECK(client.is_host());
  CHECK(client.hosts_rules());
  CHECK_FALSE(client.no_host());
  server.send(proto::LobbyBans{proto::lobby_bans::no_host, 0, 0, {}}, proto::kChannelSession);
  REQUIRE(pump(client, server, [&] {
    events.drain(client);
    return client.no_host();
  }));
  CHECK(client.is_host());   // (the session's save is still ours)
  CHECK_FALSE(client.hosts_rules());
  // The server drops us; a plain server (no bit) welcomes us back: the host's powers again.
  server.drop();
  REQUIRE(wait_event(client, server, events, EventKind::disconnected));
  CHECK_FALSE(client.no_host());
  welcome_as(client, server, events, 1, {{2, "Saria"}});
  CHECK(client.is_host());
  CHECK(client.hosts_rules());
  // A plain server's page (the host's own list) never sets it.
  server.send(proto::LobbyBans{proto::lobby_bans::rules, 0, 0, {}}, proto::kChannelSession);
  server.send(proto::Chat{2, "after"}, proto::kChannelSession);
  REQUIRE(pump(client, server, [&] {
    events.drain(client);
    return events.count(EventKind::chat) != 0;
  }));
  CHECK(client.hosts_rules());
}

// design-progress-loss-0152 phase 3: a count change is owed until its ack, and is always sent with the same numbers.
namespace {
proto::FlagEntry count_change(std::uint32_t hash, std::int32_t change) {
  return {hash, 0, proto::FlagKind::count_delta, static_cast<std::uint32_t>(change)};
}

struct CountsClient {
  static constexpr std::uint32_t kRoom = 77;
  FakeServer server;
  Client client{config_for(server)};
  Events events;
  std::size_t from = 0;

  void welcome(std::uint8_t self, std::uint8_t host, std::uint32_t room = kRoom, std::uint32_t load = 0) {
    std::vector<proto::PlayerInfo> others;
    for (std::uint8_t n = 1; n <= 3; ++n) {
      if (n != self) others.push_back({n, "P" + std::to_string(n)});
    }
    const bool waits = self == host && client.counts_owed() != 0;  // HOST waits for the room then
    welcome_as(client, server, events, self, others, host, !waits);
    from = server.received.size();
    server.send(proto::FlagLoad{room, load}, proto::kChannelProgress);
    if (waits) REQUIRE(pump(client, server, [&] { return client.host_number() == host; }));
  }
  proto::FlagDelta next() {
    const std::size_t at = wait_received<proto::FlagDelta>(client, server, from);
    from = at + 1;
    return std::get<proto::FlagDelta>(server.received[at].message);
  }
  bool none(int ms = 200) {
    settle(client, server, events, ms);
    return !server.find<proto::FlagDelta>(from).has_value();
  }
  void ack(const proto::FlagDelta& d, std::int32_t total) {
    server.send(proto::FlagDeltaAck{client.player_number(), d.stream, d.seq, s32_flag(d.entry.key.hash, total)},
                proto::kChannelProgress);
  }
  // The flags of the next flag_state event.
  std::vector<proto::FlagEntry> stated() {
    const std::size_t seen = events.all.size();
    REQUIRE(wait_event(client, server, events, EventKind::flag_state));
    return events.all[*events.find(EventKind::flag_state, seen)].flags;
  }
  void drop() {
    server.drop();
    REQUIRE(wait_event(client, server, events, EventKind::disconnected));
  }
};
}  // namespace

TEST_CASE("client counts: a change is owed until its ack, one of a count at a time, and later ones add up") {
  CountsClient t;
  REQUIRE(t.client.start());
  t.welcome(2, 1);
  CHECK(t.client.set_flags(std::vector{count_change(7, 1), count_change(7, 1), bool_flag(5, true)}));
  const proto::FlagDelta first = t.next();
  CHECK(first.stream != 0);
  CHECK(first.seq != 0);
  CHECK(first.entry == count_change(7, 2));
  CHECK(t.client.pending_flags().size() == 1);  // the bool: as before
  // Two more keys and one used while it is on its way; another count does not wait for it.
  CHECK(t.client.set_flag(count_change(7, 1)));
  CHECK(t.client.set_flag(count_change(7, 1)));
  CHECK(t.client.set_flag(count_change(7, -1)));
  CHECK(t.client.set_flag(count_change(8, 1)));
  const proto::FlagDelta other = t.next();
  CHECK(other.entry == count_change(8, 1));
  CHECK(other.stream == first.stream);
  CHECK(other.seq != first.seq);
  CHECK(t.none());
  CHECK(t.client.count_owed({7u, 0}) == 3);

  // Another player's change: its total has none of ours, our game's count does.
  t.server.send(proto::FlagState{1, {s32_flag(7, 5)}}, proto::kChannelProgress);
  CHECK(t.stated() == std::vector{s32_flag(7, 8)});
  CHECK(t.client.find_flag(7) == s32_flag(7, 5));  // the group's, as the host said it

  t.ack(first, 7);
  CHECK(t.stated() == std::vector{s32_flag(7, 8)});  // 7 and the 1 still owed
  const proto::FlagDelta later = t.next();
  CHECK(later.entry == count_change(7, 1));
  CHECK(later.seq > first.seq);
  t.ack(first, 99);  // an ack come twice: nothing
  t.ack(later, 8);
  CHECK(t.stated() == std::vector{s32_flag(7, 8)});
  t.ack(other, 1);
  CHECK(t.stated() == std::vector{s32_flag(8, 1)});
  CHECK(t.client.counts_owed() == 0);
  CHECK(t.client.find_flag(7) == s32_flag(7, 8));
}

TEST_CASE("client counts: a change with no answer is sent again after 2 s with the same numbers") {
  CountsClient t;
  REQUIRE(t.client.start());
  t.welcome(2, 1);
  CHECK(t.client.set_flag(count_change(7, 1)));
  const proto::FlagDelta first = t.next();
  CHECK(t.none(1000));
  CHECK(t.next() == first);
  t.ack(first, 1);
  CHECK(t.stated() == std::vector{s32_flag(7, 1)});
  CHECK(t.none(Client::kCountResendMs + 300));
}

TEST_CASE("client counts: a drop keeps what is owed for the same room only") {
  CountsClient t;
  REQUIRE(t.client.start());
  t.welcome(2, 1);
  CHECK(t.client.set_flag(count_change(7, 1)));
  const proto::FlagDelta first = t.next();
  t.drop();
  CHECK_FALSE(t.client.set_flag(count_change(7, 1)));  // found in the drop (or on its way out as it came)
  CHECK(t.client.count_owed({7u, 0}) == 2);

  SUBCASE("the same room: sent again as it was, and on top of the snapshot") {
    t.welcome(3, 1);  // another number: the stream says whose it is
    CHECK(t.next() == first);
    t.server.send(proto::FlagSnapshot{0, 1, {s32_flag(7, 4), s32_flag(8, 1)}}, proto::kChannelProgress);
    REQUIRE(wait_event(t.client, t.server, t.events, EventKind::flag_snapshot));
    CHECK(t.events.all[*t.events.find(EventKind::flag_snapshot)].flags == std::vector{s32_flag(7, 6), s32_flag(8, 1)});
    // The first ack was lost with the drop: the server's total has that change already.
    t.ack(first, 4);
    CHECK(t.stated() == std::vector{s32_flag(7, 5)});
    CHECK(t.next().entry == count_change(7, 1));
  }
  SUBCASE("another room: the host's counts as they are") {
    t.welcome(2, 1, CountsClient::kRoom + 1);
    CHECK(t.none());
    CHECK(t.client.counts_owed() == 0);
  }
  SUBCASE("left on purpose") {
    t.client.stop();
    CHECK(t.client.counts_owed() == 0);
  }
}

TEST_CASE("client counts: a new host gets what no host acked, and the host's save load ends it") {
  CountsClient t;
  REQUIRE(t.client.start());
  t.welcome(2, 1, CountsClient::kRoom, 4);
  settle(t.client, t.server, t.events, 100);  // the room is in
  // Our game has the host's loads up to 4 from here: a change says so.
  t.client.send(proto::FlagLoad{CountsClient::kRoom, 4});
  CHECK(t.client.set_flag(count_change(7, 1)));
  const proto::FlagDelta first = t.next();
  CHECK(first.load == 4);
  t.server.send(proto::Host{3}, proto::kChannelProgress);
  CHECK(t.next() == first);
  // Its save load names another count: ours is still owed. Then this one.
  t.server.send(proto::FlagReset{3, {s32_flag(8, 0)}, 5}, proto::kChannelProgress);
  REQUIRE(wait_event(t.client, t.server, t.events, EventKind::flag_reset));
  CHECK(t.client.count_owed({7u, 0}) == 1);
  t.server.send(proto::FlagReset{3, {s32_flag(7, 0)}, 6}, proto::kChannelProgress);
  REQUIRE(pump(t.client, t.server, [&] { return t.client.counts_owed() == 0; }));
  // A change our game made before it took that load (it was on its way out): with the old number, for the server.
  CHECK(t.client.set_flag(count_change(7, 1)));
  CHECK(t.next().load == 4);
  t.client.send(proto::FlagLoad{CountsClient::kRoom, 6});
  CHECK(t.client.set_flag(count_change(8, 1)));
  CHECK(t.next().load == 6);
}

TEST_CASE("client counts: what we owe when we become host goes to the server at once, before our table") {
  CountsClient t;
  REQUIRE(t.client.start());
  t.welcome(2, 1);
  CHECK(t.client.set_flag(count_change(7, 1)));
  const proto::FlagDelta first = t.next();
  CHECK(t.client.set_flag(count_change(7, 2)));  // behind it: not sent before its ack
  t.server.send(proto::Host{2}, proto::kChannelProgress);
  REQUIRE(wait_event(t.client, t.server, t.events, EventKind::host_changed));
  CHECK(t.next() == first);  // the server adds it to its value, whatever our table says
  // Our game has 6: the table without the 2 the server has not been sent (it adds them when they come).
  CHECK(t.client.send_flag_snapshot(std::vector{s32_flag(7, 6), s32_flag(8, 1)}));
  const std::size_t at = wait_received<proto::FlagSnapshot>(t.client, t.server, 0);
  CHECK(std::get<proto::FlagSnapshot>(t.server.received[at].message).flags ==
        std::vector{s32_flag(7, 4), s32_flag(8, 1)});
  // The server's value over ours (another player's change we had not heard of): with what we still owe.
  t.server.send(proto::FlagState{2, {s32_flag(7, 5)}}, proto::kChannelProgress);
  CHECK(t.stated() == std::vector{s32_flag(7, 8)});
  // fix-progress-loss-count-drops-0152: the ack's total is not our game's as host. It is the server's from before
  // what our game added and stated since: taken, a player's change went out of the host's game again for good.
  const std::size_t events = t.events.all.size();
  t.ack(first, 5);
  const proto::FlagDelta later = t.next();
  CHECK(later.entry == count_change(7, 2));
  t.ack(later, 7);
  settle(t.client, t.server, t.events, 150);
  CHECK_FALSE(t.events.find(EventKind::flag_state, events).has_value());
  CHECK(t.client.counts_owed() == 0);
}

TEST_CASE("client counts, host: the server renews the room as we name our game: what we owe since goes on in it") {
  // fix-owed-counts-next-group-0152: the first host after an emptied session, with another game than the last one's.
  CountsClient t;
  REQUIRE(t.client.start());
  t.welcome(1, 1);
  REQUIRE(wait_event(t.client, t.server, t.events, EventKind::message));
  CHECK(t.client.set_flag(count_change(7, 1)));
  const proto::FlagDelta first = t.next();
  CHECK(t.client.set_flag(count_change(7, 1)));  // behind it, and our table goes without it
  t.server.send(proto::FlagLoad{CountsClient::kRoom + 1, 0}, proto::kChannelProgress);
  CHECK(t.next() == first);
  t.ack(first, 1);
  CHECK(t.next().entry == count_change(7, 1));
  CHECK(t.client.counts_owed() == 1);
}

TEST_CASE("client counts, host: our own change is owed too, sent before the total that has it (count drops 0152)") {
  CountsClient t;
  REQUIRE(t.client.start());
  t.welcome(1, 1);
  settle(t.client, t.server, t.events, 100);  // (the room is known: FLAG_LOAD)
  // As the host's game gives them: its own change, and the total with it.
  CHECK(t.client.set_flags(std::vector{count_change(7, -1), s32_flag(7, 4)}));
  const proto::FlagDelta first = t.next();
  CHECK(first.entry == count_change(7, -1));
  std::size_t at = wait_received<proto::FlagState>(t.client, t.server, t.from);
  CHECK(std::get<proto::FlagState>(t.server.received[at].message).flags == std::vector{s32_flag(7, 4)});
  CHECK(t.client.count_owed({7u, 0}) == -1);

  SUBCASE("another one behind it is not in the totals we state until it is sent") {
    CHECK(t.client.set_flags(std::vector{count_change(7, 2), s32_flag(7, 6)}));
    CHECK(t.none());
    at = wait_received<proto::FlagState>(t.client, t.server, at + 1);
    CHECK(std::get<proto::FlagState>(t.server.received[at].message).flags == std::vector{s32_flag(7, 4)});
    // A player's change our game added: its ack's total the same way.
    t.client.send(proto::FlagDeltaAck{2, 0xabcdu, 1, s32_flag(7, 7)});
    const std::size_t ack = wait_received<proto::FlagDeltaAck>(t.client, t.server, 0);
    CHECK(std::get<proto::FlagDeltaAck>(t.server.received[ack].message).entry == s32_flag(7, 5));
    t.ack(first, 4);
    CHECK(t.next().entry == count_change(7, 2));
    CHECK(t.client.set_flag(s32_flag(7, 7)));  // sent now: the total as our game has it
    at = wait_received<proto::FlagState>(t.client, t.server, at + 1);
    CHECK(std::get<proto::FlagState>(t.server.received[at].message).flags == std::vector{s32_flag(7, 7)});
  }
  SUBCASE("lost with the connection, back in as a player: sent again, and on top of the snapshot") {
    t.drop();
    t.welcome(1, 2);
    CHECK(t.next() == first);
    t.server.send(proto::FlagSnapshot{0, 1, {s32_flag(7, 5)}}, proto::kChannelProgress);
    REQUIRE(wait_event(t.client, t.server, t.events, EventKind::flag_snapshot));
    CHECK(t.events.all[*t.events.find(EventKind::flag_snapshot)].flags == std::vector{s32_flag(7, 4)});
  }
  SUBCASE("made as the connection was gone already, back in as the host: sent again before the table") {
    t.server.drop();  // the client has not seen it yet: what it sends now goes nowhere
    CHECK(t.client.set_flags(std::vector{count_change(8, 1), s32_flag(8, 1)}));
    REQUIRE(wait_event(t.client, t.server, t.events, EventKind::disconnected));
    CHECK(t.client.count_owed({8u, 0}) == 1);
    t.welcome(1, 1);
    const proto::FlagDelta a = t.next();
    const proto::FlagDelta b = t.next();
    CHECK(a == first);
    CHECK(b.entry == count_change(8, 1));
    CHECK(t.client.send_flag_snapshot(std::vector{s32_flag(7, 4), s32_flag(8, 1)}));
    const std::size_t table = wait_received<proto::FlagSnapshot>(t.client, t.server, t.from);
    CHECK(std::get<proto::FlagSnapshot>(t.server.received[table].message).flags ==
          std::vector{s32_flag(7, 4), s32_flag(8, 1)});
  }
}

TEST_CASE("client counts, host: back in as the host, nothing is stated before what we owe has gone (count drops 0152)") {
  // The server names the host (HOST) before the room (FLAG_LOAD), and what we owe is not sent before the room is
  // known. A table stated between the two would be without a change the server may have already (its ack lost with
  // the old connection): the server's value then wins, comes back, and our game would add that change a second time.
  CountsClient t;
  REQUIRE(t.client.start());
  t.welcome(1, 1);
  settle(t.client, t.server, t.events, 100);
  CHECK(t.client.set_flags(std::vector{count_change(7, 1), s32_flag(7, 5)}));
  const proto::FlagDelta first = t.next();  // the server has it and the total 5; its ack is lost with the link
  t.drop();
  std::vector<proto::PlayerInfo> others{{2, "P2"}, {3, "P3"}};
  welcome_as(t.client, t.server, t.events, 1, others, 1, false);  // HOST is in, FLAG_LOAD is not
  t.from = t.server.received.size();
  settle(t.client, t.server, t.events, 100);
  CHECK_FALSE(t.client.is_host());  // not yet: a host states totals
  CHECK_FALSE(t.client.send_flag_snapshot(std::vector{s32_flag(7, 5)}));
  const std::size_t seen = t.events.all.size();
  t.server.send(proto::FlagLoad{CountsClient::kRoom, 0}, proto::kChannelProgress);
  CHECK(t.next() == first);  // sent again first
  settle(t.client, t.server, t.events, 100);
  REQUIRE(t.events.find(EventKind::host_changed, seen).has_value());
  CHECK(t.client.is_host());
  CHECK(t.client.send_flag_snapshot(std::vector{s32_flag(7, 5)}));
  const std::size_t table = wait_received<proto::FlagSnapshot>(t.client, t.server, t.from);
  CHECK(std::get<proto::FlagSnapshot>(t.server.received[table].message).flags == std::vector{s32_flag(7, 5)});
  t.ack(first, 5);  // the server had it: no table clash, nothing comes back, our game keeps 5
  settle(t.client, t.server, t.events, 150);
  CHECK(t.client.counts_owed() == 0);
  CHECK_FALSE(t.events.find(EventKind::flag_state, seen).has_value());
}

TEST_CASE("client counts, host: a player's change reaches our game once, and is acked again when asked again") {
  CountsClient t;
  REQUIRE(t.client.start());
  t.welcome(1, 1);
  const auto given = [&] {
    settle(t.client, t.server, t.events, 150);
    int n = 0;
    for (const auto& e : t.events.all) {
      n += e.kind == EventKind::message && std::holds_alternative<proto::FlagDelta>(e.message) ? 1 : 0;
    }
    return n;
  };
  const proto::FlagDelta d{2, 0xabcdu, 9, 0, count_change(7, 1)};
  t.server.send(d, proto::kChannelProgress);
  CHECK(given() == 1);
  t.server.send(d, proto::kChannelProgress);  // sent again while our game holds it
  CHECK(given() == 1);
  CHECK_FALSE(t.server.find<proto::FlagDeltaAck>(t.from).has_value());

  SUBCASE("our game added it: the ack, and the ack again") {
    t.client.send(proto::FlagDeltaAck{2, d.stream, d.seq, s32_flag(7, 3)});
    CHECK(t.client.set_flag(s32_flag(7, 3)));
    std::size_t at = wait_received<proto::FlagDeltaAck>(t.client, t.server, t.from);
    t.server.send(d, proto::kChannelProgress);
    at = wait_received<proto::FlagDeltaAck>(t.client, t.server, at + 1);
    // No total of ours: the server puts in its own, which has every change of ours it added since we stated one.
    CHECK(std::get<proto::FlagDeltaAck>(t.server.received[at].message) ==
          proto::FlagDeltaAck{2, d.stream, d.seq, count_change(7, 0)});
    CHECK(given() == 1);
    // The next one of that player, and another game's with the same number.
    t.server.send(proto::FlagDelta{2, 0xabcdu, 10, 0, count_change(7, 1)}, proto::kChannelProgress);
    t.server.send(proto::FlagDelta{2, 0xeeeeu, 9, 0, count_change(7, 1)}, proto::kChannelProgress);
    CHECK(given() == 3);
  }
  SUBCASE("a drop before our game added it: taken again") {
    t.drop();
    t.welcome(1, 1);
    t.server.send(d, proto::kChannelProgress);
    CHECK(given() == 2);
  }
  SUBCASE("a drop after our game added it: not again, unless the server's value replaced our count") {
    t.drop();
    t.client.send(proto::FlagDeltaAck{2, d.stream, d.seq, s32_flag(7, 3)});  // cannot go
    t.welcome(1, 1);
    t.server.send(d, proto::kChannelProgress);
    CHECK(given() == 1);
    CHECK(t.server.find<proto::FlagDeltaAck>(t.from).has_value());
    t.server.send(proto::FlagState{1, {s32_flag(7, 2)}}, proto::kChannelProgress);
    t.server.send(d, proto::kChannelProgress);
    CHECK(given() == 2);
  }
  SUBCASE("it crossed our save load's FLAG_RESET: answered with the save's count, not added") {
    CHECK(t.client.send_flag_reset(std::vector{s32_flag(8, 5)}));
    t.server.send(proto::FlagDelta{2, 0xabcdu, 10, 0, count_change(8, 1)}, proto::kChannelProgress);
    const std::size_t at = wait_received<proto::FlagDeltaAck>(t.client, t.server, t.from);
    CHECK(std::get<proto::FlagDeltaAck>(t.server.received[at].message).entry == count_change(8, 0));  // (the server's)
    CHECK(given() == 1);
    // One the server had after the reset, and one of a count the reset did not name.
    t.server.send(proto::FlagDelta{2, 0xabcdu, 11, 1, count_change(8, 1)}, proto::kChannelProgress);
    t.server.send(proto::FlagDelta{2, 0xabcdu, 12, 0, count_change(9, 1)}, proto::kChannelProgress);
    CHECK(given() == 3);
  }
}

TEST_CASE("client flags: 64-bit keys are set, stored and answered like named flags") {
  constexpr std::uint64_t kBox = 0x2fa4c1d09b7e6a35ull;
  SUBCASE("as a player") {
    FakeServer server;
    Client client(config_for(server));
    Events events;
    REQUIRE(client.start());
    welcome_as(client, server, events, 2, {{1, "Saria"}});

    std::size_t from = server.received.size();
    CHECK(client.set_flags(std::vector{key64_flag(kBox, true), bool_flag(1, true)}));
    const std::size_t at = wait_received<proto::FlagSet>(client, server, from);
    CHECK(std::get<proto::FlagSet>(server.received[at].message).flags ==
          std::vector{key64_flag(kBox, true), bool_flag(1, true)});
    CHECK(client.pending_flags().contains(proto::FlagKey::key64_flag(kBox)));
    // A 64-bit key is always a bool.
    CHECK_FALSE(client.set_flag({proto::FlagKey::key64_flag(kBox), proto::FlagKind::int32, 1}));

    server.send(proto::FlagState{1, {key64_flag(kBox, true), key64_flag(1, false)}},
                proto::kChannelProgress);
    REQUIRE(wait_event(client, server, events, EventKind::flag_state));
    CHECK(client.find_flag(proto::FlagKey::key64_flag(kBox)) == key64_flag(kBox, true));
    CHECK(client.find_flag(proto::FlagKey::key64_flag(1)) == key64_flag(1, false));
    CHECK_FALSE(client.find_flag(1).has_value());  // the named flag 1 is another
    CHECK_FALSE(client.pending_flags().contains(proto::FlagKey::key64_flag(kBox)));
    CHECK(client.pending_flags().contains(proto::FlagKey{1u, 0}));
  }
  SUBCASE("as host") {
    FakeServer server;
    Client client(config_for(server));
    Events events;
    REQUIRE(client.start());
    welcome_as(client, server, events, 1, {{2, "Saria"}});
    REQUIRE(client.is_host());
    std::size_t from = server.received.size();
    server.send(proto::FlagSet{2, {key64_flag(kBox, true)}}, proto::kChannelProgress);
    std::size_t at = wait_received<proto::FlagState>(client, server, from);
    CHECK(std::get<proto::FlagState>(server.received[at].message).flags ==
          std::vector{key64_flag(kBox, true)});

    // An answer for another key keeps the asked key; one that is not a bool
    // is refused and the table's value goes back.
    client.set_flag_answer([&](std::uint8_t, const proto::FlagEntry& asked)
                               -> std::optional<proto::FlagEntry> {
      if (asked.key.key == kBox) return proto::FlagEntry{asked.key, proto::FlagKind::int32, 0};
      return key64_flag(999, false);
    });
    from = server.received.size();
    server.send(proto::FlagSet{2, {key64_flag(kBox, false), key64_flag(7, true)}},
                proto::kChannelProgress);
    at = wait_received<proto::FlagState>(client, server, from);
    CHECK(std::get<proto::FlagState>(server.received[at].message).flags ==
          std::vector{key64_flag(kBox, true), key64_flag(7, false)});
    CHECK(client.find_flag(proto::FlagKey::key64_flag(7)) == key64_flag(7, false));
  }
}

TEST_CASE("client flags: who hosts, and a non-host refuses FLAG_SET") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  CHECK_FALSE(client.is_host());
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}});
  CHECK_FALSE(client.is_host());
  CHECK_FALSE(client.send_flag_snapshot({}));

  const std::size_t from = server.received.size();
  const std::size_t rejected = client.rejected_count();
  server.send(proto::FlagSet{1, {bool_flag(1, true)}}, proto::kChannelProgress);
  REQUIRE(pump(client, server, [&] { return client.rejected_count() == rejected + 1; }));

  // The host leaves. Leaving alone does not make us host: HOST does. The
  // old host's last FLAG_STATE may come after its PLAYER_LEFT (another
  // channel) and is still applied.
  server.send(proto::PlayerLeft{1, proto::LeaveReason::left}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::player_left));
  CHECK_FALSE(client.is_host());
  CHECK(client.host_number() == 1);
  server.send(proto::FlagState{1, {bool_flag(9, true)}}, proto::kChannelProgress);
  REQUIRE(wait_event(client, server, events, EventKind::flag_state));
  CHECK(client.find_flag(9) == bool_flag(9, true));

  const std::size_t before = events.all.size();
  server.send(proto::Host{2}, proto::kChannelProgress);
  REQUIRE(wait_event(client, server, events, EventKind::host_changed));
  const std::size_t changed = *events.find(EventKind::host_changed, before);
  CHECK(events.all[changed].player == 2);
  CHECK(events.all[changed - 1].kind == EventKind::message);
  CHECK(client.is_host());
  CHECK(client.host_number() == 2);
  // A FLAG_STATE now carries the new host's number; the old one's is refused.
  const std::size_t rejected2 = client.rejected_count();
  server.send(proto::FlagState{1, {bool_flag(9, false)}}, proto::kChannelProgress);
  REQUIRE(pump(client, server, [&] { return client.rejected_count() == rejected2 + 1; }));
  CHECK(client.find_flag(9) == bool_flag(9, true));

  // The same host again gives no event.
  const int changes = events.count(EventKind::host_changed);
  server.send(proto::Host{2}, proto::kChannelProgress);
  settle(client, server, events);
  CHECK(events.count(EventKind::host_changed) == changes);

  CHECK(client.send_flag_snapshot({}));
  const std::size_t at = wait_received<proto::FlagSnapshot>(client, server, from);
  CHECK(std::get<proto::FlagSnapshot>(server.received[at].message) ==
        proto::FlagSnapshot{0, 1, {}});
  CHECK_FALSE(server.find<proto::FlagState>(from).has_value());
}

TEST_CASE("client flags: a joiner who is the lowest number does not host by that") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 1, {{2, "Saria"}}, 2);
  CHECK_FALSE(client.is_host());
  CHECK(events.count(EventKind::host_changed) == 1);
  const std::size_t from = server.received.size();
  CHECK(client.set_flag(bool_flag(1, true)));
  wait_received<proto::FlagSet>(client, server, from);
}

TEST_CASE("client flags: unanswered FLAG_SETs go again when the host changes") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}, {3, "Zelda"}});
  CHECK(client.pending_flags().empty());

  CHECK(client.set_flags(std::vector<proto::FlagEntry>{bool_flag(1, true), bool_flag(2, true)}));
  CHECK(client.set_flag(bool_flag(3, true)));
  CHECK(client.set_flag(bool_flag(1, false)));  // a newer value for 1
  CHECK(client.pending_flags().size() == 3);
  // The host answers 2 (with another value): it is no longer pending.
  server.send(proto::FlagState{1, {bool_flag(2, false)}}, proto::kChannelProgress);
  REQUIRE(wait_event(client, server, events, EventKind::flag_state));
  CHECK(client.pending_flags().size() == 2);

  // Host 1 leaves with our sets in flight: they go to the new host.
  std::size_t from = server.received.size();
  server.send(proto::PlayerLeft{1, proto::LeaveReason::timed_out}, proto::kChannelSession);
  server.send(proto::Host{3}, proto::kChannelProgress);
  REQUIRE(wait_event(client, server, events, EventKind::host_changed));
  std::size_t at = wait_received<proto::FlagSet>(client, server, from);
  CHECK(std::get<proto::FlagSet>(server.received[at].message).flags ==
        std::vector<proto::FlagEntry>{bool_flag(1, false), bool_flag(3, true)});
  CHECK(count_received<proto::FlagSet>(server, from) == 1);
  CHECK(client.pending_flags().size() == 2);  // still waiting for host 3

  // A snapshot also covers them.
  server.send(proto::FlagSnapshot{0, 1, {bool_flag(3, true)}}, proto::kChannelProgress);
  REQUIRE(wait_event(client, server, events, EventKind::flag_snapshot));
  CHECK(client.pending_flags().size() == 1);

  // Host 3 leaves and we host: what is still pending is ours to state.
  from = server.received.size();
  server.send(proto::Host{2}, proto::kChannelProgress);
  REQUIRE(wait_event(client, server, events, EventKind::host_changed));
  at = wait_received<proto::FlagState>(client, server, from);
  CHECK(std::get<proto::FlagState>(server.received[at].message).flags ==
        std::vector<proto::FlagEntry>{bool_flag(1, false)});
  CHECK_FALSE(server.find<proto::FlagSet>(from).has_value());
  CHECK(client.pending_flags().empty());
  CHECK(client.find_flag(1) == bool_flag(1, false));

  // A drop forgets them, and who hosts.
  CHECK(client.set_flag(bool_flag(5, true)));  // as host: not pending
  CHECK(client.pending_flags().empty());
  server.send(proto::Host{3}, proto::kChannelProgress);
  REQUIRE(wait_event(client, server, events, EventKind::host_changed));
  CHECK(client.set_flag(bool_flag(6, true)));
  CHECK(client.pending_flags().size() == 1);
  server.drop();
  REQUIRE(wait_event(client, server, events, EventKind::disconnected));
  CHECK(client.pending_flags().empty());
  CHECK(client.host_number() == 0);
}

TEST_CASE("client flags: as host, the server's value on a clash is applied") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 1, {{2, "Saria"}});
  REQUIRE(client.is_host());
  CHECK(client.set_flag(bool_flag(7, false)));
  CHECK(client.send_flag_snapshot(std::vector<proto::FlagEntry>{bool_flag(7, false)}));
  // The server keeps its value and sends it back with our own number.
  const std::size_t rejected = client.rejected_count();
  server.send(proto::FlagState{1, {bool_flag(7, true)}}, proto::kChannelProgress);
  REQUIRE(wait_event(client, server, events, EventKind::flag_state));
  const Event& e = events.all[*events.find(EventKind::flag_state)];
  CHECK(e.player == 1);
  CHECK(e.flags == std::vector<proto::FlagEntry>{bool_flag(7, true)});
  CHECK(client.find_flag(7) == bool_flag(7, true));
  CHECK(client.rejected_count() == rejected);
}

TEST_CASE("client flags: HOST and the snapshot may come before WELCOME") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.max_early_messages = 3;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  key_client(client, server);

  // Channel 1 overtakes channel 0: HOST and a two-part snapshot first.
  server.send(proto::Host{1}, proto::kChannelProgress);
  server.send(proto::FlagSnapshot{0, 2, {bool_flag(1, true)}}, proto::kChannelProgress);
  server.send(proto::FlagSnapshot{1, 2, {bool_flag(2, true)}}, proto::kChannelProgress);
  // Past max_early_messages: dropped and counted.
  server.send(proto::FlagState{1, {bool_flag(3, true)}}, proto::kChannelProgress);
  // Not the progress channel: refused as before.
  server.send(proto::Chat{1, "hi"}, proto::kChannelSession);
  REQUIRE(pump(client, server, [&] { return client.rejected_count() == 2; }));
  settle(client, server, events);
  CHECK(client.state() == State::handshaking);
  CHECK(events.count(EventKind::host_changed) == 0);

  proto::Welcome w;
  w.player_number = 2;
  w.server_time_us = server.clock.us();
  w.tick_rate = 30;
  w.players = {{1, "Saria"}};
  server.send(w, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::flag_snapshot));
  CHECK(client.rejected_count() == 2);
  CHECK(client.host_number() == 1);
  CHECK(client.synced());
  CHECK(client.flags().size() == 2);
  // In order: welcomed, then HOST, then the snapshot.
  const auto welcomed = events.find(EventKind::welcomed);
  const auto host = events.find(EventKind::host_changed);
  const auto snapshot = events.find(EventKind::flag_snapshot);
  REQUIRE(welcomed.has_value());
  REQUIRE(host.has_value());
  CHECK(*welcomed < *host);
  CHECK(*host < *snapshot);

  // Kept messages do not outlive the attempt they came on.
  server.drop();
  REQUIRE(wait_event(client, server, events, EventKind::disconnected));
  const std::size_t from = server.received.size();
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>(from).has_value(); }));
  server.send(proto::Host{1}, proto::kChannelProgress);
  settle(client, server, events);
  server.drop();
  REQUIRE(wait_event(client, server, events, EventKind::connect_failed));
  const int changes = events.count(EventKind::host_changed);
  welcome_as(client, server, events, 2, {{1, "Saria"}, {3, "Zelda"}}, 3);
  settle(client, server, events);
  CHECK(client.host_number() == 3);
  CHECK(events.count(EventKind::host_changed) == changes + 1);  // not 1, then 3
  CHECK_FALSE(client.synced());
}

TEST_CASE("client join: request, accept, refuse, not there and stale answers") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  CHECK_FALSE(client.request_join(1).has_value());  // not connected
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}, {3, "Zelda"}});

  CHECK_FALSE(client.request_join(2).has_value());  // us
  CHECK_FALSE(client.request_join(4).has_value());  // nobody
  CHECK_FALSE(client.join_request_id().has_value());

  // Request and accept.
  std::size_t from = server.received.size();
  const auto id = client.request_join(1);
  REQUIRE(id.has_value());
  CHECK(client.join_request_id() == id);
  const std::size_t at = wait_received<proto::JoinPartner>(client, server, from);
  CHECK(server.received[at].channel == proto::kChannelSession);
  const auto& request = std::get<proto::JoinPartner>(server.received[at].message);
  CHECK(request.player_number == proto::kPlayerSelf);
  CHECK(request.other_player == 1);
  CHECK(request.request_id == *id);
  CHECK(request.kind == proto::JoinKind::request);

  const proto::JoinTarget where{"spot04", {1, 2, 3}, {0, 0, 0, 1}};
  const proto::JoinPartner accept{1, 2, *id, proto::JoinKind::accept, where, {}};
  server.send(accept, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::join_accepted));
  const Event accepted = events.all[*events.find(EventKind::join_accepted)];
  CHECK(accepted.player == 1);
  CHECK(accepted.request_id == *id);
  CHECK(accepted.join_target == where);
  CHECK_FALSE(client.join_request_id().has_value());

  // The same answer again is stale now; so is one from another player than
  // the one asked.
  const auto id2 = client.request_join(3);
  REQUIRE(id2.has_value());
  CHECK(*id2 != *id);
  server.send(accept, proto::kChannelSession);
  server.send(proto::JoinPartner{1, 2, *id2, proto::JoinKind::accept, where, {}},
              proto::kChannelSession);
  REQUIRE(pump(client, server, [&] { return client.stale_join_answers() == 2; }));

  // A refusal keeps its reason, an unknown one raw.
  server.send(proto::JoinPartner{3, 2, *id2, proto::JoinKind::refuse, std::nullopt,
                                 static_cast<proto::JoinRefuseReason>(9)},
              proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::join_refused));
  const Event refused = events.all[*events.find(EventKind::join_refused)];
  CHECK(refused.player == 3);
  CHECK(refused.request_id == *id2);
  CHECK(static_cast<int>(refused.join_reason) == 9);
  CHECK(events.count(EventKind::join_accepted) == 1);

  // A newer request makes the older one stale.
  const auto old_id = client.request_join(1);
  const auto id3 = client.request_join(3);
  REQUIRE(old_id.has_value());
  REQUIRE(id3.has_value());
  server.send(proto::JoinPartner{1, 2, *old_id, proto::JoinKind::accept, where, {}},
              proto::kChannelSession);
  REQUIRE(pump(client, server, [&] { return client.stale_join_answers() == 3; }));

  // The server's own refusal for a player who has just left.
  server.send(proto::PlayerLeft{3, proto::LeaveReason::left}, proto::kChannelSession);
  server.send(proto::JoinPartner{3, 2, *id3, proto::JoinKind::refuse, std::nullopt,
                                 proto::JoinRefuseReason::not_there},
              proto::kChannelSession);
  const std::size_t before = events.all.size();
  REQUIRE(pump(client, server, [&] {
    events.drain(client);
    return events.find(EventKind::join_refused, before).has_value();
  }));
  const Event gone = events.all[*events.find(EventKind::join_refused, before)];
  CHECK(gone.player == 3);
  CHECK(gone.join_reason == proto::JoinRefuseReason::not_there);
  CHECK(client.stale_join_answers() == 3);
}

TEST_CASE("client join: a request times out on its own") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.join_timeout_ms = 200;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}});
  CHECK(ClientConfig{}.join_timeout_ms == 5000);

  const std::uint64_t started = server.clock.ms();
  const auto id = client.request_join(1);
  REQUIRE(id.has_value());
  REQUIRE(wait_event(client, server, events, EventKind::join_timed_out));
  CHECK(server.clock.ms() - started >= 200);
  const Event timed_out = events.all[*events.find(EventKind::join_timed_out)];
  CHECK(timed_out.player == 1);
  CHECK(timed_out.request_id == *id);
  CHECK_FALSE(client.join_request_id().has_value());

  // A late answer is stale.
  server.send(proto::JoinPartner{1, 2, *id, proto::JoinKind::refuse, std::nullopt,
                                 proto::JoinRefuseReason::declined},
              proto::kChannelSession);
  REQUIRE(pump(client, server, [&] { return client.stale_join_answers() == 1; }));
  CHECK(events.count(EventKind::join_refused) == 0);
}

TEST_CASE("client join: a request from another player and its answer") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.join_timeout_ms = 300;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}, {3, "Zelda"}});

  // Refused: from nobody, or for someone else.
  const std::size_t rejected = client.rejected_count();
  server.send(proto::JoinPartner{4, 2, 1, proto::JoinKind::request, std::nullopt, {}},
              proto::kChannelSession);
  server.send(proto::JoinPartner{3, 1, 1, proto::JoinKind::request, std::nullopt, {}},
              proto::kChannelSession);
  REQUIRE(pump(client, server, [&] { return client.rejected_count() == rejected + 2; }));

  server.send(proto::JoinPartner{1, 2, 77, proto::JoinKind::request, std::nullopt, {}},
              proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::join_request));
  const Event asked = events.all[*events.find(EventKind::join_request)];
  CHECK(asked.player == 1);
  CHECK(asked.request_id == 77);

  const proto::JoinTarget where{"spot00", {4, 5, 6}, {0, 0, 0, 1}};
  CHECK_FALSE(client.accept_join(1, 78, where));  // not that id
  CHECK_FALSE(client.accept_join(3, 77, where));  // not that player
  CHECK_FALSE(client.accept_join(1, 77, {"", {}, {0, 0, 0, 1}}));  // no scene
  std::size_t from = server.received.size();
  CHECK(client.accept_join(1, 77, where));
  const std::size_t at = wait_received<proto::JoinPartner>(client, server, from);
  CHECK(std::get<proto::JoinPartner>(server.received[at].message) ==
        proto::JoinPartner{0, 1, 77, proto::JoinKind::accept, where,
                           proto::JoinPartner{}.reason});  // not on the wire
  CHECK_FALSE(client.accept_join(1, 77, where));  // answered already

  // A refusal.
  server.send(proto::JoinPartner{3, 2, 5, proto::JoinKind::request, std::nullopt, {}},
              proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::join_request));
  from = server.received.size();
  CHECK(client.refuse_join(3, 5, proto::JoinRefuseReason::busy));
  const std::size_t refused_at = wait_received<proto::JoinPartner>(client, server, from);
  CHECK(std::get<proto::JoinPartner>(server.received[refused_at].message) ==
        proto::JoinPartner{0, 3, 5, proto::JoinKind::refuse, std::nullopt,
                           proto::JoinRefuseReason::busy});

  // A request left past the timeout can no longer be answered.
  server.send(proto::JoinPartner{3, 2, 6, proto::JoinKind::request, std::nullopt, {}},
              proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::join_request));
  settle(client, server, events, 400);
  CHECK_FALSE(client.refuse_join(3, 6, proto::JoinRefuseReason::declined));

  // Nor one from a player who then leaves.
  server.send(proto::JoinPartner{3, 2, 7, proto::JoinKind::request, std::nullopt, {}},
              proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::join_request));
  server.send(proto::PlayerLeft{3, proto::LeaveReason::left}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::player_left));
  CHECK_FALSE(client.refuse_join(3, 7, proto::JoinRefuseReason::declined));
}

TEST_CASE("client flags and join: a reconnect clears the shared state") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}});

  server.send(proto::FlagSnapshot{0, 1, {bool_flag(1, true)}}, proto::kChannelProgress);
  REQUIRE(wait_event(client, server, events, EventKind::flag_snapshot));
  server.send(proto::JoinPartner{1, 2, 9, proto::JoinKind::request, std::nullopt, {}},
              proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::join_request));
  // Half a snapshot, and our own open request.
  server.send(proto::FlagSnapshot{0, 2, {bool_flag(2, true)}}, proto::kChannelProgress);
  const auto id = client.request_join(1);
  REQUIRE(id.has_value());
  settle(client, server, events);
  CHECK(client.synced());
  CHECK(client.flags().size() == 1);

  server.drop();
  REQUIRE(wait_event(client, server, events, EventKind::disconnected));
  CHECK_FALSE(client.synced());
  CHECK(client.flags().empty());
  CHECK_FALSE(client.join_request_id().has_value());

  welcome_as(client, server, events, 2, {{1, "Saria"}});
  CHECK_FALSE(client.synced());
  CHECK_FALSE(client.refuse_join(1, 9, proto::JoinRefuseReason::declined));
  // The old answer is stale; the old half snapshot is not finished by part 1.
  const std::size_t rejected = client.rejected_count();
  server.send(proto::JoinPartner{1, 2, *id, proto::JoinKind::refuse, std::nullopt,
                                 proto::JoinRefuseReason::busy},
              proto::kChannelSession);
  server.send(proto::FlagSnapshot{1, 2, {bool_flag(3, true)}}, proto::kChannelProgress);
  REQUIRE(pump(client, server, [&] {
    return client.stale_join_answers() == 1 && client.rejected_count() == rejected + 1;
  }));
  CHECK_FALSE(client.synced());
  CHECK(client.flags().empty());

  client.stop();
  CHECK_FALSE(client.set_flag(bool_flag(1, true)));
  CHECK_FALSE(client.request_join(1).has_value());
}

TEST_CASE("client: the flag and join event kinds are named") {
  CHECK(to_string(EventKind::flag_state) == "flag state");
  CHECK(to_string(EventKind::flag_snapshot) == "flag snapshot");
  CHECK(to_string(EventKind::join_request) == "join request");
  CHECK(to_string(EventKind::join_accepted) == "join accepted");
  CHECK(to_string(EventKind::join_refused) == "join refused");
  CHECK(to_string(EventKind::join_timed_out) == "join timed out");
  CHECK(to_string(EventKind::host_changed) == "host changed");
}

TEST_CASE("client: a new name is asked for, applied when the server says so, and the next join carries it") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);  // we are 2, Saria is 1
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));

  server.send(proto::PlayerName{1, "Impa"}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::player_renamed));
  CHECK(client.find_player(1)->nickname == "Impa");

  CHECK_FALSE(client.set_nickname(""));
  REQUIRE(client.set_nickname("Sheik"));
  CHECK(client.nickname() == "Sheik");  // every HELLO from now on
  CHECK(client.find_player(2)->nickname == "Link");  // until the server answers
  server.send(proto::PlayerName{2, "Sheik"}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::player_renamed));
  CHECK(client.find_player(2)->nickname == "Sheik");
  CHECK_FALSE(events.all[*events.find(EventKind::player_renamed, events.all.size() - 1)].rename_refused);

  // Refused (somebody else's name): we keep ours, and the next join asks for it.
  REQUIRE(client.set_nickname("Impa"));
  server.send(proto::PlayerName{2, "Sheik"}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::player_renamed));
  CHECK(events.all.back().rename_refused);
  CHECK(client.nickname() == "Sheik");
}

TEST_CASE("client: equipment is kept per player and ours goes to each newcomer") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);  // we are 2, Saria is 1
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));

  // Theirs: a later message keeps what it leaves out.
  proto::Equipment saria;
  saria.weapon = "Weapon_Sword_Kokiri";
  saria.drawn = 1;
  server.send(proto::PlayerEquip{1, saria}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::player_equip));
  const Event first = events.all[*events.find(EventKind::player_equip)];
  CHECK(first.player == 1);
  CHECK(first.equipment == saria);
  const std::size_t before = events.all.size();
  proto::Equipment sheathed;
  sheathed.drawn = 0;
  server.send(proto::PlayerEquip{1, sheathed}, proto::kChannelSession);
  REQUIRE(pump(client, server, [&] {
    events.drain(client);
    return events.find(EventKind::player_equip, before).has_value();
  }));
  REQUIRE(client.find_player(1)->equipment);
  CHECK(client.find_player(1)->equipment->weapon == "Weapon_Sword_Kokiri");
  CHECK(client.find_player(1)->equipment->drawn == 0);

  // Refused: equipment for nobody, or for us.
  const std::size_t rejected = client.rejected_count();
  server.send(proto::PlayerEquip{4, saria}, proto::kChannelSession);
  server.send(proto::PlayerEquip{2, saria}, proto::kChannelSession);
  REQUIRE(pump(client, server, [&] { return client.rejected_count() == rejected + 2; }));

  // Ours: kept when sent, and sent again when someone joins.
  proto::Equipment link;
  link.armor = "Armor_Adult_Zora";
  const std::size_t from = server.received.size();
  REQUIRE(client.send(proto::PlayerEquip{0, link}));
  CHECK(client.find_player(2)->equipment == link);
  auto count_equips = [&] {
    std::size_t n = 0;
    for (std::size_t i = from; i < server.received.size(); ++i) {
      if (const auto* e = std::get_if<proto::PlayerEquip>(&server.received[i].message)) {
        CHECK(e->equipment == link);
        CHECK(server.received[i].channel == proto::kChannelSession);
        ++n;
      }
    }
    return n;
  };
  REQUIRE(pump(client, server, [&] { return count_equips() == 1; }));
  server.send(proto::PlayerJoined{3, "Zelda"}, proto::kChannelSession);
  REQUIRE(pump(client, server, [&] { return count_equips() == 2; }));
  CHECK(to_string(EventKind::player_equip) == "player equip");
  client.stop();
}

TEST_CASE("client: datagrams are VPN-safe and a large snapshot still arrives whole") {
  // Issue 143: over Hamachi (about 1404 bytes a packet) ENet's default 1392-byte
  // datagrams make 1420-byte packets; the game was cut every 15-18 s.
  FakeServer server;  // ENet's default size: the smaller side wins
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}});
  CHECK(client.link().mtu == proto::kDatagramBytes);
  REQUIRE(server.last_peer != nullptr);
  CHECK(server.last_peer->mtu == proto::kDatagramBytes);
  CHECK(proto::kDatagramBytes + 28 <= 1280);  // IP and UDP headers: fits Tailscale and Hamachi
  CHECK(proto::kDatagramBytes + 28 <= 1200);  // and a DS-Lite tunnel of 1200 (issue 143)

  // A snapshot many datagrams long comes through in full.
  proto::FlagSnapshot big{0, 1, {}};
  for (std::uint32_t i = 0; i < 600; ++i) {
    big.flags.push_back(s32_flag(i + 1, static_cast<std::int32_t>(i)));
  }
  const auto bytes = proto::encode(big);
  REQUIRE(bytes.has_value());
  CHECK(bytes->size() > 4 * proto::kDatagramBytes);
  server.send(big, proto::kChannelProgress);
  REQUIRE(wait_event(client, server, events, EventKind::flag_snapshot));
  CHECK(events.all[*events.find(EventKind::flag_snapshot)].flags == big.flags);
  CHECK(client.link().largest_sent > 0);  // HELLO at least
}

// A network path between a client and FakeServer that forwards UDP both ways
// and drops every datagram an IP path of `path_mtu` bytes cannot carry (28
// bytes of IPv4 and UDP header), as a VPN or tunnel does (issue 143: Hamachi
// about 1404, Tailscale 1280, the reporter's DS-Lite router 1200).
class SmallPath {
 public:
  SmallPath(std::uint16_t server_port, std::size_t path_mtu) : max_payload_(path_mtu - 28) {
    outer_ = open();
    inner_ = open();
    ENetAddress got{};
    REQUIRE(enet_socket_get_address(outer_, &got) == 0);
    port_ = got.port;
    REQUIRE(enet_address_set_host_ip(&server_, "127.0.0.1") == 0);
    server_.port = server_port;
  }
  ~SmallPath() {
    enet_socket_destroy(outer_);
    enet_socket_destroy(inner_);
  }
  SmallPath(const SmallPath&) = delete;
  SmallPath& operator=(const SmallPath&) = delete;

  std::uint16_t port() const { return port_; }
  void service() {
    std::uint8_t data[65536];
    ENetBuffer buffer{};
    for (;;) {  // client to server
      ENetAddress from{};
      buffer.data = data;
      buffer.dataLength = sizeof data;
      const int n = enet_socket_receive(outer_, &from, &buffer, 1);
      if (n <= 0) break;
      client_ = from;
      have_client_ = true;
      pass(inner_, server_, data, static_cast<std::size_t>(n));
    }
    for (;;) {  // server to client
      ENetAddress from{};
      buffer.data = data;
      buffer.dataLength = sizeof data;
      const int n = enet_socket_receive(inner_, &from, &buffer, 1);
      if (n <= 0) break;
      if (!have_client_) continue;
      if (lose_to_client && lose_to_client(static_cast<std::size_t>(n))) {
        ++lost;
        continue;
      }
      pass(outer_, client_, data, static_cast<std::size_t>(n));
    }
  }

  // A line that loses packets: datagrams to the client for which this says
  // true are lost on the way.
  std::function<bool(std::size_t)> lose_to_client;
  int lost = 0;
  int dropped = 0;
  std::size_t largest = 0;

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
  void pass(ENetSocket out, const ENetAddress& to, std::uint8_t* data, std::size_t n) {
    largest = (std::max)(largest, n);
    if (n > max_payload_) {
      ++dropped;
      return;
    }
    ENetBuffer b{};
    b.data = data;
    b.dataLength = n;
    enet_socket_send(out, &to, &b, 1);
  }

  std::size_t max_payload_;
  ENetSocket outer_ = ENET_SOCKET_NULL;
  ENetSocket inner_ = ENET_SOCKET_NULL;
  ENetAddress server_{};
  ENetAddress client_{};
  bool have_client_ = false;
  std::uint16_t port_ = 0;
};

proto::FlagSnapshot big_snapshot() {
  proto::FlagSnapshot big{0, 1, {}};
  for (std::uint32_t i = 0; i < 600; ++i) {
    big.flags.push_back(s32_flag(i + 1, static_cast<std::int32_t>(i)));
  }
  return big;
}

proto::PlayerPose big_pose() {
  proto::PlayerPose pose;
  pose.skeleton = 7;
  for (std::uint16_t b = 0; b < 200; ++b) {
    proto::PoseBone bone;
    bone.bone = b;
    bone.rotation = static_cast<std::uint32_t>(b % 1023);
    bone.translation = std::array<std::int16_t, 3>{4, 5, 6};
    pose.bones.push_back(bone);
  }
  return pose;
}

TEST_CASE("client: over a 1200-byte path (DS-Lite, VPN) nothing is dropped and big messages arrive (issue 143)") {
  for (const std::size_t path : {std::size_t{1200}, std::size_t{1280}, std::size_t{1404}}) {
    CAPTURE(path);
    FakeServer server;  // ENet's default size: our client's smaller one wins
    SmallPath path_link(server.port(), path);
    server.also_service = [&] { path_link.service(); };
    ClientConfig config = config_for(server);
    config.port = path_link.port();
    Client client(config);
    Events events;
    REQUIRE(client.start());
    welcome_as(client, server, events, 2, {{1, "Saria"}});

    const proto::FlagSnapshot big = big_snapshot();
    server.send(big, proto::kChannelProgress);
    REQUIRE(wait_event(client, server, events, EventKind::flag_snapshot));
    CHECK(events.all[*events.find(EventKind::flag_snapshot)].flags == big.flags);

    const std::size_t from = server.received.size();
    const proto::PlayerPose pose = big_pose();
    REQUIRE(proto::encode(pose)->size() > 2 * proto::kDatagramBytes);
    REQUIRE(client.send(pose));
    REQUIRE(pump(client, server, [&] { return server.find<proto::PlayerPose>(from).has_value(); }));
    CHECK(std::get<proto::PlayerPose>(server.received[*server.find<proto::PlayerPose>(from)].message).bones ==
          pose.bones);

    CHECK(path_link.dropped == 0);
    CHECK(path_link.largest <= proto::kDatagramBytes);
    CHECK(client.state() == State::connected);
    CHECK(events.count(EventKind::disconnected) == 0);
  }
}

TEST_CASE("client: the same path with ENet's default datagrams loses the snapshot (why issue 143 cut players)") {
  FakeServer server;
  SmallPath path_link(server.port(), 1200);
  server.also_service = [&] { path_link.service(); };
  ClientConfig config = config_for(server);
  config.port = path_link.port();
  config.mtu = ENET_HOST_DEFAULT_MTU;  // older builds: 1392
  Client client(config);
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}});  // small packets pass
  server.send(big_snapshot(), proto::kChannelProgress);
  CHECK_FALSE(wait_event(client, server, events, EventKind::flag_snapshot, 1500));
  CHECK(path_link.dropped > 0);  // every full datagram, sent again and again until ENet's timeout
}

TEST_CASE("client: link() counts the time since the server's last packet") {
  FakeServer server;
  ClientConfig config = config_for(server);
  Client client(config);
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}});
  CHECK(client.link().quiet_ms < 200);

  // The server says nothing (its PINGs are lost): the quiet grows.
  pump(client, server, [] { return false; }, 600);
  CHECK(client.link().quiet_ms >= 500);

  // A packet comes: back near 0.
  server.send(proto::Ping{1}, proto::kChannelSession);
  REQUIRE(pump(client, server, [&] { return client.link().quiet_ms < 100; }));
}

// A pose from player 1 the size of Link's (about 3.4 KB, four datagrams).
proto::PlayerPose remote_pose(std::uint32_t sequence) {
  proto::PlayerPose pose = big_pose();
  pose.player_number = 1;
  pose.time.sequence = sequence;
  return pose;
}

// Every ninth full datagram to the client is lost: a pose is three full ones,
// so every third pose misses a fragment and the whole ones between let ENet
// throw the broken ones away.
std::function<bool(std::size_t)> lose_some_fragments() {
  auto count = std::make_shared<int>(0);
  return [count](std::size_t n) { return n > 1000 && ++*count % 9 == 0; };
}

TEST_CASE("ENet alone: lost fragments fill its waiting count until it refuses the server's reliable packets (issue 175)") {
  FakeServer server;
  SmallPath path_link(server.port(), 1500);
  server.also_service = [&] { path_link.service(); };

  ENetHost* host = enet_host_create(nullptr, 1, proto::kChannelCount, 0, 0);
  REQUIRE(host != nullptr);
  host->mtu = proto::kDatagramBytes;
  host->maximumWaitingData = 64 * 1024;
  ENetAddress to{};
  REQUIRE(enet_address_set_host_ip(&to, "127.0.0.1") == 0);
  to.port = path_link.port();
  ENetPeer* peer = enet_host_connect(host, &to, proto::kChannelCount, 0);
  REQUIRE(peer != nullptr);
  std::vector<proto::Message> got;
  auto step = [&] {
    server.clock.step();
    ENetEvent event;
    while (enet_host_service(host, &event, 0) > 0) {
      if (event.type == ENET_EVENT_TYPE_RECEIVE) {
        proto::Message m;
        if (proto::decode(std::span<const std::uint8_t>(event.packet->data, event.packet->dataLength), m) ==
            proto::Error::none) {
          got.push_back(std::move(m));
        }
        enet_packet_destroy(event.packet);
      }
    }
    enet_host_flush(host);
    server.service();
  };
  auto run = [&](const std::function<bool()>& done, int ms) {
    for (int i = 0; i < ms; ++i) {
      step();
      if (done()) return true;
    }
    return false;
  };
  REQUIRE(run([&] { return server.last_peer != nullptr && peer->state == ENET_PEER_STATE_CONNECTED; }, 3000));
  // (the refused PING is not acknowledged for a while: the server must not give the peer up meanwhile)
  enet_peer_timeout(server.last_peer, 0, 60'000, 60'000);

  path_link.lose_to_client = lose_some_fragments();
  for (std::uint32_t i = 0; i < 120; ++i) {
    server.send_fast(remote_pose(i));
    run([] { return false; }, 2);
  }
  run([] { return false; }, 100);
  CHECK(path_link.lost > 0);
  // ENet counts far more than really waits: the thrown-away poses.
  CHECK(coop::net::waiting_bytes(*peer) < 32 * 1024);
  CHECK(peer->totalWaitingData >= host->maximumWaitingData);

  // A reliable message from the server now never gets in.
  path_link.lose_to_client = nullptr;
  server.send(proto::Ping{4242}, proto::kChannelSession);
  auto has_ping = [&] {
    return std::any_of(got.begin(), got.end(), [](const proto::Message& m) {
      const auto* p = std::get_if<proto::Ping>(&m);
      return p != nullptr && p->sender_time_us == 4242;
    });
  };
  CHECK_FALSE(run(has_ping, 1000));

  // With the count set to what really waits, ENet takes the server's resend.
  CHECK(coop::net::mend_waiting_data(*peer) > 0);
  CHECK(peer->totalWaitingData == coop::net::waiting_bytes(*peer));
  CHECK(run([&] {
    coop::net::mend_waiting_data(*peer);
    return has_ping();
  }, 3000));
  enet_host_destroy(host);
}

TEST_CASE("client: lost fragments of poses do not stop the server's reliable packets (issue 175)") {
  FakeServer server;
  SmallPath path_link(server.port(), 1500);
  server.also_service = [&] { path_link.service(); };
  ClientConfig config = config_for(server);
  config.port = path_link.port();
  config.max_waiting_bytes = 64 * 1024;  // the real 8 MB, reached 128 times sooner
  Client client(config);
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}});

  path_link.lose_to_client = lose_some_fragments();
  for (std::uint32_t i = 0; i < 120; ++i) {
    server.send_fast(remote_pose(i));
    pump(client, server, [] { return false; }, 2);
  }
  pump(client, server, [] { return false; }, 100);
  CHECK(path_link.lost > 0);
  // Far more than the cap was thrown away unassembled and taken off again.
  CHECK(client.link().mended_bytes > config.max_waiting_bytes);
  CHECK(client.link().waiting_bytes < 32 * 1024);

  // A reliable message after it still arrives at once: the client answers.
  path_link.lose_to_client = nullptr;
  const std::size_t from = server.received.size();
  server.send(proto::Ping{4242}, proto::kChannelSession);
  CHECK(pump(client, server, [&] {
    for (std::size_t i = from; i < server.received.size(); ++i) {
      const auto* pong = std::get_if<proto::Pong>(&server.received[i].message);
      if (pong != nullptr && pong->ping_sender_time_us == 4242) return true;
    }
    return false;
  }, 1000));
  CHECK(client.state() == State::connected);
  CHECK(events.count(EventKind::disconnected) == 0);
}

TEST_CASE("client: a lost connection reports how the link looked") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}});
  pump(client, server, [] { return false; }, 300);
  server.drop();
  REQUIRE(wait_event(client, server, events, EventKind::disconnected));
  const Event& lost = events.all[*events.find(EventKind::disconnected)];
  CHECK(lost.link.mtu == proto::kDatagramBytes);
  CHECK(lost.link.largest_sent > 0);
  CHECK(lost.link.quiet_ms < 2000);
}

namespace {
// Commands ENet has queued for `peer`, of one kind (ENET_PROTOCOL_COMMAND_*).
int queued(ENetPeer* peer, enet_uint8 command) {
  int n = 0;
  for (ENetList* list : {&peer->outgoingCommands, &peer->outgoingSendReliableCommands}) {
    for (ENetListIterator it = enet_list_begin(list); it != enet_list_end(list);
         it = enet_list_next(it)) {
      const auto* c = reinterpret_cast<const ENetOutgoingCommand*>(it);
      if ((c->command.header.command & ENET_PROTOCOL_COMMAND_MASK) == command) ++n;
    }
  }
  return n;
}
}  // namespace

TEST_CASE("client: an order-free type goes unsequenced when it fits a datagram (design-sync-smoothness-0152 P2)") {
  const auto flags = [](std::uint8_t channel, proto::MessageType type) {
    return coop::net::packet_flags(channel, static_cast<std::uint16_t>(type));
  };
  constexpr std::uint32_t kFree = ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT | ENET_PACKET_FLAG_UNSEQUENCED;
  // The types whose receivers place by stamp or drop a late one (protocol::order_free).
  CHECK(flags(proto::kChannelPlayerSamples, proto::MessageType::player_sample) == kFree);
  CHECK(flags(proto::kChannelPlayerSamples, proto::MessageType::player_pose) == kFree);
  CHECK(flags(proto::kChannelObjectSamples, proto::MessageType::object_sample) == kFree);
  CHECK(flags(proto::kChannelObjectSamples, proto::MessageType::platform_clock) == kFree);
  CHECK(flags(proto::kChannelVoice, proto::MessageType::voice_frame) == kFree);
  // The others on the same channels stay sequenced.
  for (const auto type : {proto::MessageType::navi_sample, proto::MessageType::lift_place,
                          proto::MessageType::player_input, proto::MessageType::player_ride,
                          proto::MessageType::mirror_body, proto::MessageType::form_moves,
                          proto::MessageType::local_sample}) {
    CAPTURE(static_cast<int>(type));
    CHECK_FALSE(proto::order_free(type));
    CHECK(flags(proto::kChannelPlayerSamples, type) == ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT);
  }
  CHECK(flags(proto::kChannelObjectSamples, proto::MessageType::world_move) == ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT);
  CHECK(flags(proto::kChannelObjectSamples, proto::MessageType::platform_counter) ==
        ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT);
  // A reliable channel is never made unsequenced, whatever the type says.
  CHECK(flags(proto::kChannelSession, proto::MessageType::player_sample) == ENET_PACKET_FLAG_RELIABLE);
  CHECK(flags(proto::kChannelOwnership, proto::MessageType::object_sample) == ENET_PACKET_FLAG_RELIABLE);
  CHECK(flags(proto::kChannelPlayerSamples, proto::MessageType{0}) == ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT);

  // late_stamp: older than the newest and at most kLateStampUs behind; equal, newer, no stamp or far behind are not.
  CHECK(proto::late_stamp(9'950'000, 10'000'000));
  CHECK_FALSE(proto::late_stamp(10'000'000, 10'000'000));
  CHECK_FALSE(proto::late_stamp(10'050'000, 10'000'000));
  CHECK_FALSE(proto::late_stamp(0, 10'000'000));
  CHECK_FALSE(proto::late_stamp(5, 0));
  CHECK(proto::late_stamp(10'000'000 - proto::kLateStampUs, 10'000'000));
  CHECK_FALSE(proto::late_stamp(10'000'000 - proto::kLateStampUs - 1, 10'000'000));

  // With a sequence: an older stamp sent later is the sender's clock moved back, not a late packet.
  CHECK(proto::late_stamp(proto::SampleTime{9'950'000, 41}, proto::SampleTime{10'000'000, 42}));
  CHECK_FALSE(proto::late_stamp(proto::SampleTime{9'950'000, 43}, proto::SampleTime{10'000'000, 42}));
  CHECK_FALSE(proto::late_stamp(proto::SampleTime{9'950'000, 1}, proto::SampleTime{10'000'000, 0xffffffffu}));  // wraps
  CHECK(proto::late_stamp(proto::SampleTime{9'950'000, 0}, proto::SampleTime{10'000'000, 42}));

  // On the wire: one that fits a datagram is ENet's SEND_UNSEQUENCED (a late one is handed over, not dropped); one
  // longer still goes as unreliable fragments, never reliably.
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}});
  ENetPeer* peer = server.last_peer;
  REQUIRE(peer != nullptr);
  server.service();  // nothing else left queued
  std::vector<std::uint8_t> fits(200, 0x55);
  REQUIRE(enet_peer_send(peer, proto::kChannelObjectSamples,
                         enet_packet_create(fits.data(), fits.size(),
                                            flags(proto::kChannelObjectSamples, proto::MessageType::object_sample))) == 0);
  CHECK(queued(peer, ENET_PROTOCOL_COMMAND_SEND_UNSEQUENCED) == 1);
  CHECK(queued(peer, ENET_PROTOCOL_COMMAND_SEND_UNRELIABLE) == 0);
  std::vector<std::uint8_t> big(3000, 0x55);
  REQUIRE(enet_peer_send(peer, proto::kChannelPlayerSamples,
                         enet_packet_create(big.data(), big.size(),
                                            flags(proto::kChannelPlayerSamples, proto::MessageType::player_pose))) == 0);
  CHECK(queued(peer, ENET_PROTOCOL_COMMAND_SEND_UNRELIABLE_FRAGMENT) == 3);
  CHECK(queued(peer, ENET_PROTOCOL_COMMAND_SEND_FRAGMENT) == 0);
}

TEST_CASE("client: a sample longer than a datagram stays unreliable, in unreliable fragments") {
  // Issue 143 review: ENet sends a packet on an unreliable channel that does
  // not fit one datagram as RELIABLE fragments unless asked otherwise; with
  // VPN-sized datagrams (kDatagramBytes) a big pose could stall its channel as before.
  CHECK(coop::net::packet_flags(proto::kChannelSession) == ENET_PACKET_FLAG_RELIABLE);
  CHECK(coop::net::packet_flags(proto::kChannelOwnership) == ENET_PACKET_FLAG_RELIABLE);
  CHECK(coop::net::packet_flags(proto::kChannelPlayerSamples) == ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT);
  CHECK(coop::net::packet_flags(proto::kChannelObjectSamples) == ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT);

  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}});
  ENetPeer* peer = server.last_peer;
  REQUIRE(peer != nullptr);
  REQUIRE(peer->mtu == proto::kDatagramBytes);
  server.service();  // nothing else left queued

  std::vector<std::uint8_t> big(3000, 0x55);
  REQUIRE(enet_peer_send(peer, proto::kChannelPlayerSamples,
                         enet_packet_create(big.data(), big.size(),
                                            coop::net::packet_flags(proto::kChannelPlayerSamples))) == 0);
  CHECK(queued(peer, ENET_PROTOCOL_COMMAND_SEND_UNRELIABLE_FRAGMENT) == 3);  // 1172 bytes each
  CHECK(queued(peer, ENET_PROTOCOL_COMMAND_SEND_FRAGMENT) == 0);

  // Without the flag (before the fix) the same packet went reliable.
  REQUIRE(enet_peer_send(peer, proto::kChannelPlayerSamples,
                         enet_packet_create(big.data(), big.size(), 0)) == 0);
  CHECK(queued(peer, ENET_PROTOCOL_COMMAND_SEND_FRAGMENT) == 3);

  // The unreliable fragments arrive and are put back together (the bytes are
  // no message, so the client counts one rejected packet per whole one).
  const std::size_t rejected = client.rejected_count();
  REQUIRE(pump(client, server, [&] { return client.rejected_count() >= rejected + 2; }));
}

TEST_CASE("client: a plain WELCOME (a server that never asked) is refused") {
  FakeServer server;
  ClientConfig config = config_for(server);
  Client client(config);
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  const std::size_t after_hello = server.received.size();
  // Someone on the path answers for a server without a password.
  server.send(proto::Welcome{1, 5, 20, {}}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  const Event& refused = events.all[*events.find(EventKind::refused)];
  CHECK(refused.refuse_reason == proto::RefuseReason::not_encrypted);
  CHECK(refuse_reason_text(refused.refuse_reason).starts_with("the server did not ask"));
  CHECK(client.state() == State::refused);
  events.drain(client);
  CHECK_FALSE(events.find(EventKind::welcomed).has_value());
  pump(client, server, [] { return false; }, 200);
  CHECK(server.received.size() == after_hello);  // nothing more went out
}

TEST_CASE("client: with no join password typed a plain WELCOME is refused too (no plain mode)") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.join_password.clear();
  Client client(config);
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  // The HELLO offers a key share even then.
  CHECK(std::get<proto::Hello>(server.received[*server.find<proto::Hello>()].message)
            .key_share.has_value());
  server.send(proto::Welcome{1, 5, 20, {}}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  CHECK(events.all[*events.find(EventKind::refused)].refuse_reason ==
        proto::RefuseReason::not_encrypted);
  events.drain(client);
  CHECK_FALSE(events.find(EventKind::welcomed).has_value());
  CHECK_FALSE(client.encrypted());
}

TEST_CASE("client: once keyed, only a plain REFUSED 6 is believed") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.join_password = "hunter2";
  Client client(config);
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  server.send_challenge(proto::JoinNonce{}, "hunter2");
  REQUIRE(pump(client, server, [&] { return server.cipher != nullptr; }));
  server.cipher.reset();  // plain from here: as someone on the path would send
  server.send(proto::Refused{proto::RefuseReason::name_taken}, proto::kChannelSession);
  server.send(proto::Refused{proto::RefuseReason::server_full}, proto::kChannelSession);
  pump(client, server, [] { return false; }, 200);
  CHECK(client.state() == State::handshaking);
  events.drain(client);
  CHECK_FALSE(events.find(EventKind::refused).has_value());
  server.send(proto::Refused{proto::RefuseReason::bad_password}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  CHECK(events.all[*events.find(EventKind::refused)].refuse_reason ==
        proto::RefuseReason::bad_password);
}

// ---- Host approval (protocol 13, docs/protocol.md "Host approval") ----

TEST_CASE("client: held for the host's answer, it waits past the handshake timeout as long as the server says") {
  FakeServer server;
  ClientConfig config = config_for(server);
  std::uint64_t fake_now = 1'000'000'000'000;
  config.now_us = [&fake_now] { return fake_now; };
  config.handshake_timeout_ms = 1000;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  key_client(client, server);
  server.send(proto::JoinKnock{5, 60, 0, "Link"}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::waiting_for_host));
  const Event& held = events.all[*events.find(EventKind::waiting_for_host)];
  CHECK(std::get<proto::JoinKnock>(held.message) == proto::JoinKnock{5, 60, 0, "Link"});
  // Far past handshake_timeout_ms, within the server's 60 s and the margin: still waiting.
  fake_now += 64'000'000;
  settle(client, server, events);
  CHECK(events.count(EventKind::connect_failed) == 0);
  CHECK(client.state() == State::handshaking);
  // The host says yes: WELCOME as usual.
  server.send(proto::Welcome{2, 5, 20, {{1, "Saria"}}}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  CHECK(client.player_number() == 2);
}

TEST_CASE("client: held with no answer at all, the attempt ends after the server's time and a margin") {
  FakeServer server;
  ClientConfig config = config_for(server);
  std::uint64_t fake_now = 1'000'000'000'000;
  config.now_us = [&fake_now] { return fake_now; };
  config.handshake_timeout_ms = 1000;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  key_client(client, server);
  server.send(proto::JoinKnock{5, 2, 0, "Link"}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::waiting_for_host));
  fake_now += 6'000'000;  // 2 s and the 5 s margin are not over yet
  settle(client, server, events);
  CHECK(events.count(EventKind::connect_failed) == 0);
  fake_now += 2'000'000;
  REQUIRE(wait_event(client, server, events, EventKind::connect_failed));
  CHECK(events.all[*events.find(EventKind::connect_failed)].drop_reason == DropReason::handshake_timeout);
}

TEST_CASE("client: the host turns it away: refused with the reason, and it does not join again by itself") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  key_client(client, server);
  server.send(proto::JoinKnock{5, 60, 0, "Link"}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::waiting_for_host));
  server.send(proto::Refused{proto::RefuseReason::not_let_in}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  const Event& refused = events.all[*events.find(EventKind::refused)];
  CHECK(refused.refuse_reason == proto::RefuseReason::not_let_in);
  CHECK(refuse_text(refused).starts_with("the host did not let you in"));
  CHECK(client.state() == State::refused);
  pump(client, server, [] { return false; }, 400);
  CHECK(server.connects == 1);
}

TEST_CASE("client: a JOIN_KNOCK before the keys is dropped and does not stretch the wait") {
  FakeServer server;
  ClientConfig config = config_for(server);
  std::uint64_t fake_now = 1'000'000'000'000;
  config.now_us = [&fake_now] { return fake_now; };
  config.handshake_timeout_ms = 1000;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  const std::size_t rejected = client.rejected_count();
  server.send(proto::JoinKnock{5, 60, 0, "Link"}, proto::kChannelSession);  // plain, before the challenge
  REQUIRE(pump(client, server, [&] { return client.rejected_count() > rejected; }));
  events.drain(client);
  CHECK(events.count(EventKind::waiting_for_host) == 0);
  fake_now += 2'000'000;
  REQUIRE(wait_event(client, server, events, EventKind::connect_failed));
  CHECK(events.all[*events.find(EventKind::connect_failed)].drop_reason == DropReason::handshake_timeout);
}

TEST_CASE("client: as the host, another player's JOIN_KNOCK is a message, and JOIN_ALLOW answers it") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 1, {});
  server.send(proto::JoinKnock{5, 60, proto::join_knock::known, "Riley"}, proto::kChannelSession);
  std::optional<proto::JoinKnock> got;
  REQUIRE(pump(client, server, [&] {
    events.drain(client);
    for (const Event& e : events.all) {
      if (const auto* k = std::get_if<proto::JoinKnock>(&e.message); k && e.kind == EventKind::message) got = *k;
    }
    return got.has_value();
  }));
  CHECK(got->nickname == "Riley");
  CHECK(events.count(EventKind::waiting_for_host) == 0);
  const std::size_t from = server.received.size();
  REQUIRE(client.send(proto::JoinAllow{5, true, false}));
  const std::size_t at = wait_received<proto::JoinAllow>(client, server, from);
  CHECK(std::get<proto::JoinAllow>(server.received[at].message) == proto::JoinAllow{5, true, false});
}

TEST_CASE("enet: outgoing_bytes counts what waits to go and what is not acknowledged, nothing received (row 260)") {
  ENetPeer peer{};
  enet_list_clear(&peer.outgoingCommands);
  enet_list_clear(&peer.outgoingSendReliableCommands);
  enet_list_clear(&peer.sentReliableCommands);
  enet_list_clear(&peer.dispatchedCommands);
  CHECK(coop::net::outgoing_bytes(peer) == 0);
  ENetOutgoingCommand queued{}, reliable{}, sent{}, fragment{};
  queued.fragmentLength = 100;
  reliable.fragmentLength = 1200;
  sent.fragmentLength = 300;
  fragment.fragmentLength = 1100;   // one fragment of a larger message: its own length
  enet_list_insert(enet_list_end(&peer.outgoingCommands), &queued);
  enet_list_insert(enet_list_end(&peer.outgoingCommands), &fragment);
  enet_list_insert(enet_list_end(&peer.outgoingSendReliableCommands), &reliable);
  enet_list_insert(enet_list_end(&peer.sentReliableCommands), &sent);
  CHECK(coop::net::outgoing_bytes(peer) == 100 + 1100 + 1200 + 300);
  CHECK(coop::net::kSlowPeerBytes < coop::net::kMaxOutgoingBytes);
}

TEST_CASE("client: dropped by the server for a backlog, the reason is backlog, and it comes back (row 260)") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));

  server.drop(coop::net::kDisconnectBacklog);
  REQUIRE(wait_event(client, server, events, EventKind::disconnected));
  CHECK(events.all[*events.find(EventKind::disconnected)].drop_reason == DropReason::backlog);
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::reconnected));
}

// fix-net-silent-drops-0143: the server could not send it a reliable message: the reason says so, and it comes back.
TEST_CASE("client: dropped by the server for a refused send, the reason is send_refused, and it comes back") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));

  server.drop(coop::net::kDisconnectSendRefused);
  REQUIRE(wait_event(client, server, events, EventKind::disconnected));
  CHECK(events.all[*events.find(EventKind::disconnected)].drop_reason == DropReason::send_refused);
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::reconnected));
}

// Seed gate (docs/seed-gate.md): HELLO names the game's seeds, and waits for them; REFUSED wrong_world carries the
// host's world to the game.
TEST_CASE("client seed gate: no connection until the seeds are known, then HELLO names them") {
  FakeServer server;
  ClientConfig config = config_for(server);
  std::optional<std::vector<proto::ModEntry>> seeds;
  int asked = 0;
  config.seeds = [&] {
    ++asked;
    return seeds;
  };
  Client client(std::move(config));
  Events events;
  REQUIRE(client.start());
  const auto run = [&](int ms) {
    for (int i = 0; i < ms; ++i) {
      server.clock.step();
      client.service(0);
      server.service();
      events.drain(client);
    }
  };
  run(200);
  CHECK(asked == 1);
  run(100);
  CHECK(server.connects == 0);
  CHECK(asked == 2);  // asked again while it waits
  CHECK(events.count(EventKind::connect_failed) == 0);  // (not a failed attempt)
  CHECK(events.count(EventKind::checking_seeds) == 1);  // said once

  proto::ModEntry seed{"randomizer-abc", "", {}};
  seed.hash[0] = 5;
  seeds = std::vector<proto::ModEntry>{seed};
  run(300);  // (the next time it asks)
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  const auto& hello = std::get<proto::Hello>(server.received[*server.find<proto::Hello>()].message);
  CHECK(hello.seeds == std::vector<proto::ModEntry>{seed});
}

TEST_CASE("client seed gate: REFUSED wrong_world is reported with the host's world, and not retried") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  proto::JoinWorld world;
  world.mismatch = proto::WorldMismatch::missing;
  world.host_name = "Saria";
  world.host_seeds = {proto::ModEntry{"randomizer-abc", "", {}}};
  world.host_seeds[0].hash[0] = 5;
  world.rando = {{"oot-remake-randomizer", "seed", "abc"}, {"oot-remake-randomizer", "settings", std::string(390, 'A')}};
  server.send(proto::Refused{proto::RefuseReason::wrong_world, world}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  const Event& refused = events.all[*events.find(EventKind::refused)];
  CHECK(refused.refuse_reason == proto::RefuseReason::wrong_world);
  REQUIRE(refused.world.has_value());
  CHECK(*refused.world == world);
  CHECK(refuse_reason_text(refused.refuse_reason).find("randomizer seed") != std::string_view::npos);
  CHECK(client.state() == State::refused);
  pump(client, server, [] { return false; }, 400);
  CHECK(server.connects == 1);
}

TEST_CASE("client enemy gate: a refusal for the enemy files says so, and no word of a seed") {
  Event e;
  e.kind = EventKind::refused;
  e.refuse_reason = proto::RefuseReason::wrong_world;
  e.world.emplace();
  e.world->mismatch = proto::WorldMismatch::enemies;
  for (const bool menu : {false, true}) {
    for (const bool on_linux : {false, true}) {
      e.from_menu = menu;
      CHECK(refuse_text(e, on_linux).starts_with("your enemy files differ from the host's:"));
      CHECK(refuse_text(e, on_linux).find("seed") == std::string::npos);
      CHECK(refuse_next_step(e, on_linux) == "Update to the host's Squadala version, then Join again.");
    }
  }
  e.world->mismatch = proto::WorldMismatch::missing;   // (a seed's stays as it was)
  CHECK(refuse_text(e) == refuse_reason_text(proto::RefuseReason::wrong_world));
}

TEST_CASE("client race mode: the host's setting stops world messages both ways, chat goes on") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_as(client, server, events, 2, {{1, "Saria"}});
  CHECK_FALSE(client.race());  // a session starts shared until its host says

  server.send(proto::ModSettings{1, {{"coop", "race", "on"}}}, proto::kChannelSession);
  server.send(proto::FlagState{1, {bool_flag(7, true)}}, proto::kChannelProgress);
  server.send(proto::Chat{1, "go"}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::chat));
  CHECK(client.race());
  CHECK(client.flags().empty());
  CHECK_FALSE(events.find(EventKind::flag_state).has_value());
  CHECK(client.race_dropped() == 1);

  // Ours: done for the caller, never on the wire.
  const std::size_t from = server.received.size();
  CHECK(client.set_flags(std::vector<proto::FlagEntry>{bool_flag(10, true)}));
  CHECK(client.send_chat("hi"));
  REQUIRE(pump(client, server, [&] { return server.find<proto::Chat>(from).has_value(); }));
  CHECK_FALSE(server.find<proto::FlagSet>(from).has_value());
  CHECK(client.race_dropped() == 2);
}

TEST_CASE("client own file: the live world stays out both ways, the host's flags come in") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  client.set_own_file(true);   // (the hook says it before the welcome)
  welcome_as(client, server, events, 2, {{1, "Saria"}});
  CHECK(client.own_file());

  server.send(proto::StoryEnd{1, 0x11u, 0}, proto::kChannelSession);
  server.send(proto::FlagState{1, {bool_flag(7, true)}}, proto::kChannelProgress);
  REQUIRE(wait_event(client, server, events, EventKind::flag_state));
  REQUIRE(pump(client, server, [&] { return client.own_file_dropped() == 1; }));

  const std::size_t from = server.received.size();
  CHECK(client.send(proto::Message{proto::StoryEnd{proto::kPlayerSelf, 0x22u, 0}}));   // done for the caller
  CHECK(client.own_file_dropped() == 2);
  client.set_own_file(false);
  CHECK(client.send(proto::Message{proto::StoryEnd{proto::kPlayerSelf, 0x33u, 0}}));
  REQUIRE(pump(client, server, [&] { return server.find<proto::StoryEnd>(from).has_value(); }));
  CHECK(std::get<proto::StoryEnd>(server.received[*server.find<proto::StoryEnd>(from)].message).name == 0x33u);
}

// defaults-0130: the server's kDisconnectHostEnded (HostService::stop, the host's own Leave) ends the client for good,
// as a refusal of its own: "the host ended the session", no retry. A plain drop still comes back (test above).
TEST_CASE("client: the host ended the session (kDisconnectHostEnded): it stops, says so, and does not join again") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  server.drop(coop::net::kDisconnectHostEnded);
  REQUIRE(wait_event(client, server, events, EventKind::refused));
  const Event& ended = events.all[*events.find(EventKind::refused)];
  CHECK(ended.refuse_reason == proto::RefuseReason::host_ended);
  CHECK(refuse_text(ended) == "the host ended the session");
  CHECK(client.state() == State::refused);
  CHECK(client.players().empty());
  pump(client, server, [] { return false; }, 400);   // (well past the first retry delay)
  CHECK(server.connects == 1);
  CHECK(events.count(EventKind::disconnected) == 0);
}

// design-net-stats-line: what traffic() hands over for the 30 s line.
namespace {
const coop::net::KindTraffic* kind_of(const std::vector<coop::net::KindTraffic>& kinds, proto::MessageType type) {
  for (const auto& k : kinds) {
    if (k.type == static_cast<std::uint16_t>(type)) return &k;
  }
  return nullptr;
}
std::uint64_t plain_size(const proto::Message& message) {
  const auto bytes = proto::encode(message);
  REQUIRE(bytes.has_value());
  return bytes->size();
}
}  // namespace

TEST_CASE("client: traffic() counts sent and received by message type, plain, and clears") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  const std::size_t from = server.received.size();
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));

  // The join is in the first snapshot: the HELLO (sent by send_packet, not send_raw) and the WELCOME.
  const coop::net::Traffic join = client.traffic();
  const auto* hello = kind_of(join.sent, proto::MessageType::hello);
  REQUIRE(hello != nullptr);
  CHECK(hello->messages == 1);
  CHECK(hello->bytes == server.received[*server.find<proto::Hello>(from)].raw.size());
  REQUIRE(kind_of(join.received, proto::MessageType::welcome) != nullptr);
  CHECK(kind_of(join.received, proto::MessageType::welcome)->messages == 1);
  // A snapshot clears: nothing happened since.
  const coop::net::Traffic none = client.traffic();
  CHECK(none.sent.empty());
  CHECK(none.received.empty());
  CHECK(none.refused == 0);

  // Three kinds out (sealed on the wire; counted plain).
  proto::PlayerSample sample;
  sample.time = {client.now_us(), 1};
  sample.position = proto::Vec3{1.0f, 2.0f, 3.0f};
  const proto::Chat chat{0, "hello"};
  const proto::TestPayload payload{7, {1, 2, 3}};
  REQUIRE(client.send(chat));
  REQUIRE(client.send(sample));
  REQUIRE(client.send(sample));
  REQUIRE(client.send_on(payload, proto::kChannelSession));
  CHECK_FALSE(client.send(proto::Welcome{}));  // refused before sending: not counted
  // Three kinds in, and one refused (an unknown type: counted under type 0, and in refused).
  const proto::Chat chat_in{1, "hey"};
  server.send(chat_in, proto::kChannelSession);
  server.send(chat_in, proto::kChannelSession);
  server.send(proto::Ping{424242}, proto::kChannelSession);
  server.send(proto::TestPayload{9, {4, 5}}, proto::kChannelSession);
  server.send_bytes({0xff, 0xff, 0x00, 0x00}, proto::kChannelSession);
  REQUIRE(pump(client, server, [&] {
    return server.find<proto::TestPayload>(from).has_value() && server.find<proto::Pong>(from).has_value();
  }));
  pump(client, server, [] { return false; }, 100);
  events.drain(client);

  const coop::net::Traffic t = client.traffic();
  const auto* chat_out = kind_of(t.sent, proto::MessageType::chat);
  const auto* sample_out = kind_of(t.sent, proto::MessageType::player_sample);
  const auto* payload_out = kind_of(t.sent, proto::MessageType::test_payload);
  REQUIRE(chat_out != nullptr);
  REQUIRE(sample_out != nullptr);
  REQUIRE(payload_out != nullptr);
  CHECK(chat_out->messages == 1);
  CHECK(chat_out->bytes == plain_size(chat));
  CHECK(sample_out->messages == 2);
  CHECK(sample_out->bytes == 2 * plain_size(sample));
  CHECK(payload_out->bytes == plain_size(payload));
  CHECK(kind_of(t.sent, proto::MessageType::welcome) == nullptr);
  REQUIRE(kind_of(t.sent, proto::MessageType::pong) != nullptr);  // the answer to the server's PING
  const auto* chat_in_count = kind_of(t.received, proto::MessageType::chat);
  REQUIRE(chat_in_count != nullptr);
  CHECK(chat_in_count->messages == 2);
  CHECK(chat_in_count->bytes == 2 * plain_size(chat_in));
  REQUIRE(kind_of(t.received, proto::MessageType::ping) != nullptr);
  REQUIRE(kind_of(t.received, proto::MessageType::test_payload) != nullptr);
  REQUIRE(kind_of(t.received, static_cast<proto::MessageType>(0)) != nullptr);  // 0xffff: past the table
  CHECK(kind_of(t.received, static_cast<proto::MessageType>(0))->bytes == 4);
  CHECK(t.refused == 1);
  // Cleared again.
  const coop::net::Traffic after = client.traffic();
  CHECK(kind_of(after.sent, proto::MessageType::chat) == nullptr);
  CHECK(kind_of(after.received, proto::MessageType::chat) == nullptr);
  CHECK(after.refused == 0);
}

TEST_CASE("traffic_line: the 3 biggest kinds each way by name, the rest as other, per second") {
  coop::net::Traffic t;
  // 30 s: PLAYER_POSE 330000 B = 11.0 KB/s, PLAYER_SAMPLE 1.9, NAVI_SAMPLE 0.6, CHAT 0.4 + PING 0.3 = other 0.7.
  t.sent = {{9, 10, 12000},
            {6, 100, 9000},
            {10, 600, 57000},
            {26, 600, 330000},
            {545, 600, 18000}};
  t.received = {{631, 1, 3000}};  // a type no name is known for
  t.refused = 2;
  t.skipped = 1;
  coop::net::TrafficLineExtras e;
  e.ms = 30'000;
  e.round_trip_ms = 48;
  e.waiting_bytes = 0;
  e.queued_bytes = 512;
  e.late = {{2, 112u}, {3, std::nullopt}};
  CHECK(coop::net::traffic_line(t, e) ==
        "30 s: out 14.2 KB/s (PLAYER_POSE 11.0, PLAYER_SAMPLE 1.9, NAVI_SAMPLE 0.6, other 0.7), "
        "in 0.1 KB/s (type 631 0.1), refused 2, skipped 1, waiting 0 B, queued 512 B, round trip 48 ms, "
        "late P2 112 ms P3 -");
  // Nothing at all (a last line right after joining), no round trip yet, nobody else.
  CHECK(coop::net::traffic_line({}, coop::net::TrafficLineExtras{}) ==
        "0 s: out 0.0 KB/s, in 0.0 KB/s, refused 0, skipped 0, waiting 0 B, queued 0 B, round trip -, late -");
}

TEST_CASE("type_name: the docs' names, a number with none is \"type N\"") {
  CHECK(proto::type_name(static_cast<std::uint16_t>(proto::MessageType::player_pose)) == "PLAYER_POSE");
  CHECK(proto::type_name(static_cast<std::uint16_t>(proto::MessageType::hello)) == "HELLO");
  CHECK(proto::type_name(static_cast<std::uint16_t>(proto::MessageType::player_name)) == "PLAYER_NAME");
  CHECK(proto::type_name(static_cast<std::uint16_t>(proto::MessageType::flag_digest)) == "FLAG_DIGEST");
  CHECK(proto::type_name(static_cast<std::uint16_t>(proto::MessageType::flag_digest_ask)) == "FLAG_DIGEST_ASK");
  CHECK(proto::type_name(0) == "type 0");
  CHECK(proto::type_name(65535) == "type 65535");
}

// rca-trial-bystander-0144 fix 5.1 + 5.3 (coop/protocol/scene_world.hpp): a game that plays its run file is in the
// run's world. Its scenes go out as "T~" + name; the other world's come in as "~" + name (never a game scene, so
// elsewhere for everything scene-scoped); a clock from a player in the other world is not taken.
TEST_CASE("client: a run is its own world: scenes on the wire and the clock across worlds") {
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  server.send(proto::PlayerJoined{3, "Mido"}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::player_joined));

  const auto sample_in = [&](const char* scene) {
    proto::PlayerSample s;
    s.time = {client.now_us(), 1};
    s.position = proto::Vec3{1.0f, 2.0f, 3.0f};
    s.scene = scene;
    return s;
  };
  const auto sent_scene = [&](const proto::PlayerSample& s) -> std::string {
    const std::size_t from = server.received.size();
    REQUIRE(client.send(s));
    REQUIRE(pump(client, server, [&] { return server.find<proto::PlayerSample>(from).has_value(); }));
    const auto& got = std::get<proto::PlayerSample>(server.received[*server.find<proto::PlayerSample>(from)].message);
    REQUIRE(got.scene.has_value());
    return *got.scene;
  };
  // Each message the client hands on, by type, from index `from` of the events.
  const auto taken = [&](std::size_t from) {
    pump(client, server, [] { return false; }, 150);
    events.drain(client);
    std::vector<proto::Message> out;
    for (std::size_t i = from; i < events.all.size(); ++i) {
      if (events.all[i].kind == EventKind::message) out.push_back(events.all[i].message);
    }
    return out;
  };
  events.drain(client);

  // No run: every byte as before.
  CHECK_FALSE(client.run_world());
  CHECK(sent_scene(sample_in("HyruleField_Adult")) == "HyruleField_Adult");
  {
    const std::size_t from = events.all.size();
    proto::PlayerSample story = sample_in("HyruleField_Adult");
    story.player_number = 1;
    proto::PlayerSample run = sample_in("T~HyruleField_Adult");
    run.player_number = 3;
    server.send(story, proto::channel_of(story));   // (sealed, as the session's traffic is)
    server.send(run, proto::channel_of(run));
    const proto::Message ask = proto::DropAsk{3, "T~HyruleField_Adult"};
    server.send(ask, proto::channel_of(ask));
    const proto::Message dusk = proto::TimeOfDay{3, 19 * 3600, proto::time_of_day::jump};   // the run's dusk
    const proto::Message eight = proto::TimeOfDay{1, 8 * 3600, 0};
    server.send(dusk, proto::channel_of(dusk));
    server.send(eight, proto::channel_of(eight));
    const auto got = taken(from);
    std::vector<std::string> scenes;
    int times = 0;
    for (const auto& m : got) {
      if (const auto* s = std::get_if<proto::PlayerSample>(&m); s && s->scene) scenes.push_back(*s->scene);
      if (const auto* d = std::get_if<proto::DropAsk>(&m)) scenes.push_back(d->scene);
      if (const auto* t = std::get_if<proto::TimeOfDay>(&m)) {
        ++times;
        CHECK(t->player_number == 1);
      }
    }
    CHECK(std::count(scenes.begin(), scenes.end(), "HyruleField_Adult") == 1);    // P1's story: ours
    CHECK(std::count(scenes.begin(), scenes.end(), "~HyruleField_Adult") == 2);   // P3's run: elsewhere
    CHECK(times == 1);                                                             // the run's dusk is not ours
    CHECK(client.other_world_time_dropped() == 1);
  }

  // Our run file is in: our scenes go out as the run's, the story's read as the other world.
  client.set_run_world(true);
  CHECK(sent_scene(sample_in("HyruleField_Adult")) == "T~HyruleField_Adult");
  {
    const std::size_t from = server.received.size();
    REQUIRE(client.send(proto::DropAsk{0, "HyruleField_Adult"}));
    REQUIRE(pump(client, server, [&] { return server.find<proto::DropAsk>(from).has_value(); }));
    CHECK(std::get<proto::DropAsk>(server.received[*server.find<proto::DropAsk>(from)].message).scene ==
          "T~HyruleField_Adult");
  }
  {
    const std::size_t from = events.all.size();
    proto::PlayerSample story = sample_in("HyruleField_Adult");
    story.player_number = 1;
    proto::PlayerSample run = sample_in("T~HyruleField_Adult");
    run.player_number = 3;
    server.send(story, proto::channel_of(story));   // (sealed, as the session's traffic is)
    server.send(run, proto::channel_of(run));
    const proto::Message song = proto::TimeOfDay{1, 6 * 3600, proto::time_of_day::jump};   // a Sun's Song
    const proto::Message dusk = proto::TimeOfDay{3, 19 * 3600, 0};
    server.send(song, proto::channel_of(song));
    server.send(dusk, proto::channel_of(dusk));
    const auto got = taken(from);
    std::vector<std::string> scenes;
    int times = 0;
    for (const auto& m : got) {
      if (const auto* s = std::get_if<proto::PlayerSample>(&m); s && s->scene) scenes.push_back(*s->scene);
      if (const auto* t = std::get_if<proto::TimeOfDay>(&m)) {
        ++times;
        CHECK(t->player_number == 3);
      }
    }
    CHECK(std::count(scenes.begin(), scenes.end(), "HyruleField_Adult") == 1);    // P3's run: ours now
    CHECK(std::count(scenes.begin(), scenes.end(), "~HyruleField_Adult") == 1);   // P1's story: elsewhere
    CHECK(times == 1);
    CHECK(client.other_world_time_dropped() == 2);
  }
  client.stop();
}

// fix-reconnect-loop-breaker-0152: welcomed and dropped over and over (report 2104: 157 times in one session).
TEST_CASE("client: a server that welcomes and drops at once is left after the loop rule's count, told once") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.link_loop = std::make_shared<coop::net::LinkLoopRule>();
  Client client(config);
  Events events;
  REQUIRE(client.start());
  std::size_t from = 0;
  constexpr int kDrops = static_cast<int>(coop::net::LinkLoopRule::kDrops);
  for (int i = 1; i <= kDrops; ++i) {
    CAPTURE(i);
    welcome_client(client, server, 0, from);
    REQUIRE(wait_event(client, server, events, i == 1 ? EventKind::welcomed : EventKind::reconnected));
    from = server.received.size();
    server.drop();
    REQUIRE(wait_event(client, server, events, EventKind::disconnected));
    CHECK((client.state() == State::refused) == (i == kDrops));
  }
  pump(client, server, [&] { events.drain(client); return false; }, 600);   // (past every retry delay)
  CHECK(server.connects == kDrops);
  REQUIRE(events.count(EventKind::link_loop) == 1);
  const Event& loop = events.all[*events.find(EventKind::link_loop)];
  CHECK(loop.tries == static_cast<std::uint32_t>(kDrops));
  CHECK(coop::net::link_loop_text(loop) == "The connection to the host keeps dropping (closed by the host's server)");
  CHECK(events.count(EventKind::refused) == 0);
  int last = 0;
  for (const Event& e : events.all) last += e.kind == EventKind::disconnected && e.last_try ? 1 : 0;
  CHECK(last == 1);
}

TEST_CASE("client: the loop rule counts across clients (each automatic rejoin is a new one), one drop is no loop") {
  FakeServer server;
  const auto rule = std::make_shared<coop::net::LinkLoopRule>();
  for (int i = 1; i <= static_cast<int>(coop::net::LinkLoopRule::kDrops); ++i) {
    CAPTURE(i);
    ClientConfig config = config_for(server);
    config.link_loop = rule;
    Client client(config);
    Events events;
    REQUIRE(client.start());
    welcome_client(client, server);
    REQUIRE(wait_event(client, server, events, EventKind::welcomed));
    server.drop();
    REQUIRE(wait_event(client, server, events, EventKind::disconnected));
    const bool looped = i == static_cast<int>(coop::net::LinkLoopRule::kDrops);
    CHECK(client.state() == (looped ? State::refused : State::waiting_retry));
    CHECK(events.count(EventKind::link_loop) == (looped ? 1 : 0));
  }
}

TEST_CASE("client: this PC's own hosting game never trips the loop rule") {
  FakeServer server;
  ClientConfig config = config_for(server);
  config.link_loop = std::make_shared<coop::net::LinkLoopRule>();
  Client client(config);
  Events events;
  REQUIRE(client.start());
  std::size_t from = 0;
  for (int i = 1; i <= static_cast<int>(coop::net::LinkLoopRule::kDrops) + 1; ++i) {
    CAPTURE(i);
    welcome_client(client, server, 0, from);
    REQUIRE(wait_event(client, server, events, i == 1 ? EventKind::welcomed : EventKind::reconnected));
    server.send(proto::Host{2}, proto::kChannelProgress);
    REQUIRE(pump(client, server, [&] { events.drain(client); return client.is_host(); }));
    from = server.received.size();
    server.drop();
    REQUIRE(wait_event(client, server, events, EventKind::disconnected));
  }
  CHECK(client.state() == State::waiting_retry);
  CHECK(events.count(EventKind::link_loop) == 0);
}

// fix-late-stamp-title-0152: the host lets a joiner in after 1.2 s: the server time is never half that wait ahead, so it
// does not step back at the first PONG, and what a stamp-only stream sends before and after it is all taken (the
// server's OBJECT_SAMPLE rule, replayed here).
TEST_CASE("client: after a held join the server time does not step back, and every stamp-only sample is taken") {
  using coop::net::SendRefusal;
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  key_client(client, server);
  pump(client, server, [] { return false; }, 1200);  // the host has not answered yet
  proto::Welcome w;
  w.player_number = 2;
  w.server_time_us = server.clock.us();
  w.tick_rate = 30;
  w.players = {{1, "Saria"}};
  server.send(w, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  REQUIRE(client.clock_offset_us().has_value());
  CHECK(*client.clock_offset_us() < 200'000);

  const auto object = [](std::uint64_t stamp) {
    proto::ObjectSample s;
    s.id = {proto::ObjectKind::placed, 0, 7};
    s.state.time.server_time_us = stamp;
    s.state.position = proto::Vec3{1.0f, 2.0f, 3.0f};
    return s;
  };
  const std::uint64_t early = client.server_now_us();
  const std::size_t from = server.received.size();
  CHECK(client.send(object(early)));  // before the first PONG

  REQUIRE(pump(client, server, [&] { return server.find<proto::Ping>().has_value(); }));
  const auto ping = std::get<proto::Ping>(server.received[*server.find<proto::Ping>()].message);
  server.send(proto::Pong{ping.sender_time_us, server.clock.us()}, proto::kChannelSession);
  pump(client, server, [] { return false; }, 100);
  CHECK(client.clock_steps() == 1u);  // the first estimate only
  CHECK(client.server_now_us() > early);

  // Stamped before a step back (another server's clock), sent after it.
  CHECK_FALSE(client.send(object(client.server_now_us() + 600'000)));
  CHECK(client.last_send_refusal() == SendRefusal::clock);
  std::uint64_t newest = 0;
  for (int i = 0; i < 3; ++i) {
    CHECK(client.send(object(client.server_now_us())));
    CHECK(client.last_send_refusal() == SendRefusal::none);
    pump(client, server, [] { return false; }, 20);
  }
  int taken = 0;
  for (std::size_t i = from; i < server.received.size(); ++i) {
    if (const auto* s = std::get_if<proto::ObjectSample>(&server.received[i].message)) {
      CHECK_FALSE(proto::late_stamp(s->state.time.server_time_us, newest));
      newest = s->state.time.server_time_us;
      ++taken;
    }
  }
  CHECK(taken == 4);
  client.stop();
}

TEST_CASE("stamp_only: the streams told late by their stamp alone, never one with a sequence or no stamp") {
  proto::ObjectSample object;
  CHECK_FALSE(proto::stamp_only(proto::Message{object}).has_value());
  object.state.time.server_time_us = 5;
  CHECK(proto::stamp_only(proto::Message{object}) == 5u);
  proto::PlatformClock clock;
  clock.server_time_us = 6;
  CHECK(proto::stamp_only(proto::Message{clock}) == 6u);
  proto::PlatformCounter counter;
  counter.server_time_us = 7;
  CHECK(proto::stamp_only(proto::Message{counter}) == 7u);
  proto::PlayerPose pose;
  pose.time = {8, 0};  // a held piece, a copy's body
  CHECK(proto::stamp_only(proto::Message{pose}) == 8u);
  pose.time = {8, 1};  // Link's body
  CHECK_FALSE(proto::stamp_only(proto::Message{pose}).has_value());
  proto::PlayerSample player;
  player.time = {9, 1};
  CHECK_FALSE(proto::stamp_only(proto::Message{player}).has_value());
}

TEST_CASE("client: a reliable message that does not open before WELCOME ends the attempt too (count drops 0152)") {
  // An old connection's message can take the place of HOST or a snapshot part that beats WELCOME: let in a moment
  // later, the game would be short of it with no sign. The attempt ends and the next one starts.
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>().has_value(); }));
  SUBCASE("with our keys made: it does not open") {
    key_client(client, server);
    REQUIRE(client.encrypted());
    const std::size_t from = server.received.size();
    auto keys = std::move(server.cipher);  // (plain from here: what does not open with our keys)
    server.send(proto::Host{1}, proto::kChannelProgress);
    REQUIRE(wait_event(client, server, events, EventKind::connect_failed));
    CHECK(events.all[*events.find(EventKind::connect_failed)].drop_reason == DropReason::connection_lost);
    REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>(from).has_value(); }));
  }
  SUBCASE("before our keys: it does not read as a message") {
    const std::size_t from = server.received.size();
    server.send_bytes({0xff, 0xff, 0x5a, 0xa5, 0x11, 0x22, 0x33}, proto::kChannelProgress);
    REQUIRE(wait_event(client, server, events, EventKind::connect_failed));
    REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>(from).has_value(); }));
  }
  SUBCASE("on the session channel nothing changes: dropped, the handshake goes on") {
    const std::size_t rejected = client.rejected_count();
    server.send_bytes({0xff, 0xff, 0x00, 0x00}, proto::kChannelSession);
    pump(client, server, [&] { return client.rejected_count() > rejected; }, 500);
    events.drain(client);
    CHECK(events.count(EventKind::connect_failed) == 0);
    CHECK(client.state() == State::handshaking);
  }
}

TEST_CASE("client: a reliable message that does not open ends the connection and the client joins again (count drops 0152)") {
  // ENet gave it in the place of a message of the server (an old connection of ours the server still held sent it to
  // our socket): that message is gone, so only a new join brings what it said.
  FakeServer server;
  Client client(config_for(server));
  Events events;
  REQUIRE(client.start());
  welcome_client(client, server);
  REQUIRE(wait_event(client, server, events, EventKind::welcomed));
  REQUIRE(client.encrypted());

  // On a channel without order nothing is lost with it: dropped, as before.
  const std::size_t rejected = client.rejected_count();
  auto keys = std::move(server.cipher);   // (plain from here: what does not open with our keys)
  server.send_fast(remote_pose(1));
  pump(client, server, [&] { return client.rejected_count() > rejected; }, 500);
  events.drain(client);
  CHECK(client.rejected_count() == rejected + 1);
  CHECK(events.count(EventKind::disconnected) == 0);
  CHECK(client.state() == State::connected);

  // On a reliable channel: the connection ends and the next attempt starts.
  const std::size_t from = server.received.size();
  server.send(proto::Welcome{1, 5, 20, {}}, proto::kChannelSession);
  REQUIRE(wait_event(client, server, events, EventKind::disconnected));
  const Event& ended = events.all[*events.find(EventKind::disconnected)];
  CHECK(ended.drop_reason == DropReason::connection_lost);
  CHECK(ended.reconnecting);
  CHECK(client.rejected_count() == rejected + 2);
  REQUIRE(pump(client, server, [&] { return server.find<proto::Hello>(from).has_value(); }));
}

// design-player-left-hold-0153 phase 2: the goodbye of a connection the client ends to join again says so; its Leave,
// and the end the loop rule makes the last one, say 0.
TEST_CASE("client: its goodbye says whether it joins again by itself") {
  FakeServer server;
  ClientConfig config = config_for(server);
  const auto rule = std::make_shared<coop::net::LinkLoopRule>();
  config.link_loop = rule;
  Client client(config);
  Events events;
  REQUIRE(client.start());
  std::size_t from = 0;
  constexpr int kDrops = static_cast<int>(coop::net::LinkLoopRule::kDrops);
  int ends = 0;
  SUBCASE("Leave") {}
  SUBCASE("one drop, back in, then Leave") { ends = 1; }
  SUBCASE("a loop of drops: the last is no retry") { ends = kDrops; }
  for (int i = 1; i <= ends; ++i) {
    CAPTURE(i);
    welcome_client(client, server, 0, from);
    REQUIRE(wait_event(client, server, events, i == 1 ? EventKind::welcomed : EventKind::reconnected));
    from = server.received.size();
    const auto keys = std::move(server.cipher);   // (plain from here: what does not open with our keys)
    server.disconnect_data = 1;
    server.send(proto::Welcome{1, 5, 20, {}}, proto::kChannelSession);
    REQUIRE(wait_event(client, server, events, EventKind::disconnected));
    REQUIRE(pump(client, server, [&] { return server.disconnects == i; }));
    CHECK(server.disconnect_data == (i == kDrops ? 0u : coop::net::kDisconnectRetry));
  }
  if (ends == kDrops) {
    CHECK(client.state() == State::refused);
    return;
  }
  welcome_client(client, server, 0, from);
  REQUIRE(wait_event(client, server, events, ends == 0 ? EventKind::welcomed : EventKind::reconnected));
  server.disconnect_data = 1;
  client.stop();
  REQUIRE(pump(client, server, [&] { return server.disconnects == ends + 1; }));
  CHECK(server.disconnect_data == 0);
}

TEST_CASE("disconnect codes: a retry and the server's own drops are drops, a leave and the host's end are not") {
  CHECK(coop::net::is_drop_code(coop::net::kDisconnectRetry));
  CHECK(coop::net::is_drop_code(coop::net::kDisconnectBacklog));
  CHECK(coop::net::is_drop_code(coop::net::kDisconnectSendRefused));
  CHECK(coop::net::is_drop_code(coop::net::kDisconnectSmallDatagrams));
  CHECK_FALSE(coop::net::is_drop_code(coop::net::kDisconnectHostEnded));
  CHECK_FALSE(coop::net::is_drop_code(0));
}
