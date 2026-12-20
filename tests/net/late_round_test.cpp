// fix-net-stall-drop-0143 (rows 615 646 690 701): ENet judges its time-outs before it reads the socket
// (enet_host_service, v1.3.18). A round that starts late must read the acknowledgements already waiting before it
// judges the link (coop/net/enet_late_round.hpp); a peer that really sent nothing still leaves at its limit.
// ENet's own clock is set by the test (enet_time_set), so a 5 s stall takes no real time. enet_time_set only offsets
// ENet's clock, which still runs on in real time (unix.c: gettimeofday - timeBase); so every step moves on from
// ENet's own reading and never sets it back over real time that passed (a slow run, tsan: it set the clock back
// under ENet's last send, and the next round came before ENet's next check).

#include <doctest/doctest.h>

#include <cstdint>

#include <enet/enet.h>

#include "coop/net/client.hpp"
#include "coop/net/enet_late_round.hpp"

namespace {

using coop::net::LateRound;
using coop::net::kLateRoundMs;

struct EnetLife {
  EnetLife() { REQUIRE(enet_initialize() == 0); }
  ~EnetLife() { enet_deinitialize(); }
};

constexpr enet_uint32 kClientTimeoutMs = 2000;

// A server and a client on 127.0.0.1, connected, with the client's time-out at kClientTimeoutMs and one reliable
// message of the client's sent at now().
struct Pair {
  EnetLife life;
  ENetHost* server = nullptr;
  ENetHost* client = nullptr;
  ENetPeer* to_server = nullptr;  // the client's peer
  enet_uint32 t = 100'000;

  Pair() {
    ENetAddress address{};
    REQUIRE(enet_address_set_host_ip(&address, "127.0.0.1") == 0);
    address.port = 0;
    server = enet_host_create(&address, 4, 2, 0, 0);
    REQUIRE(server != nullptr);
    client = enet_host_create(nullptr, 1, 2, 0, 0);
    REQUIRE(client != nullptr);
    address.port = server->address.port;
    enet_time_set(t);
    to_server = enet_host_connect(client, &address, 2, 0);
    REQUIRE(to_server != nullptr);
    bool server_side = false, client_side = false;
    for (int i = 0; i < 2000 && !(server_side && client_side); ++i) {
      step(1);
      ENetEvent e;
      while (enet_host_service(server, &e, 0) > 0) {
        if (e.type == ENET_EVENT_TYPE_CONNECT) {
          server_side = true;
          enet_peer_timeout(e.peer, 0, 60'000, 60'000);  // (the server never gives up on the client here)
        }
      }
      while (enet_host_service(client, &e, 0) > 0) {
        if (e.type == ENET_EVENT_TYPE_CONNECT) client_side = true;
      }
    }
    REQUIRE(server_side);
    REQUIRE(client_side);
    enet_peer_timeout(to_server, 0, kClientTimeoutMs, kClientTimeoutMs);
    step(1);
    enet_peer_send(to_server, 0, enet_packet_create("x", 1, ENET_PACKET_FLAG_RELIABLE));
    enet_host_flush(client);
  }
  ~Pair() {
    enet_host_destroy(client);
    enet_host_destroy(server);
  }
  void step(enet_uint32 ms) {
    t = enet_time_get() + ms;
    enet_time_set(t);
  }
  // On to ENet's next look at the client's sent messages (peer.nextTimeout: the oldest one's resend wait is over),
  // the first round in which ENet judges the link again.
  void step_to_next_check() {
    const enet_uint32 now = enet_time_get();
    const enet_uint32 next = to_server->nextTimeout;
    step(static_cast<std::int32_t>(next - now) > 0 ? next - now : 0);
  }
  // The server's rounds for ms (it reads the message and acknowledges it); the client stands still.
  void server_only(enet_uint32 ms) {
    for (enet_uint32 done = 0; done < ms; done += 100) {
      step(100);
      ENetEvent e;
      while (enet_host_service(server, &e, 0) > 0) {
        if (e.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(e.packet);
      }
    }
  }
  // One client round; true when ENet reported the server gone.
  bool client_round(LateRound* round) {
    if (round != nullptr) round->begin(client, enet_time_get());
    bool gone = false;
    ENetEvent e;
    while (enet_host_service(client, &e, 0) > 0) {
      if (e.type == ENET_EVENT_TYPE_DISCONNECT) gone = true;
      if (e.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(e.packet);
    }
    if (round != nullptr) kept = round->end(enet_time_get());
    return gone;
  }
  std::size_t kept = 0;
};

}  // namespace

TEST_CASE("late round: plain ENet drops a link whose acknowledgement waits in the socket (the order this fixes)") {
  Pair p;
  p.server_only(5000);   // the server acknowledged at once; the client stood still 5 s
  CHECK(p.client_round(nullptr));
}

TEST_CASE("late round: the socket is read before the time-out is judged, so the link is kept") {
  Pair p;
  LateRound round;
  CHECK_FALSE(p.client_round(&round));  // the round before the stall
  p.server_only(5000);
  CHECK_FALSE(p.client_round(&round));
  CHECK(round.last_late_ms() >= 5000);
  CHECK(p.kept == 1);
  CHECK(round.kept_total() == 1);
  CHECK(p.to_server->state == ENET_PEER_STATE_CONNECTED);
  CHECK(p.to_server->timeoutMaximum == kClientTimeoutMs);  // put back
  CHECK(p.to_server->timeoutMinimum == kClientTimeoutMs);
  for (int i = 0; i < 30; ++i) {  // and it lives on, rounds on time
    p.step(50);
    ENetEvent e;
    while (enet_host_service(p.server, &e, 0) > 0) {
      if (e.type == ENET_EVENT_TYPE_RECEIVE) enet_packet_destroy(e.packet);
    }
    CHECK_FALSE(p.client_round(&round));
  }
  CHECK(p.to_server->state == ENET_PEER_STATE_CONNECTED);
}

TEST_CASE("late round: a server that really sent nothing still leaves at its limit") {
  Pair p;
  LateRound round;
  CHECK_FALSE(p.client_round(&round));
  p.step(5000);   // nobody ran: no acknowledgement waits
  CHECK_FALSE(p.client_round(&round));  // the late round itself judges nothing
  CHECK(p.kept == 0);
  CHECK(p.to_server->timeoutMaximum == kClientTimeoutMs);
  REQUIRE_FALSE(enet_list_empty(&p.to_server->sentReliableCommands));  // resent in the late round, still unanswered
  p.step_to_next_check();
  CHECK(p.client_round(&round));  // the next round in which ENet judges: gone
}

TEST_CASE("late round: a round on time changes no time-out") {
  Pair p;
  LateRound round;
  const enet_uint32 t0 = enet_time_get();  // LateRound's own clock is given, so 999 ms stays 999 ms on a slow run
  CHECK(round.begin(p.client, t0) == 0);
  CHECK(p.to_server->timeoutMaximum == kClientTimeoutMs);
  CHECK(round.end(t0) == 0);
  CHECK(round.begin(p.client, t0 + kLateRoundMs - 1) == 0);
  CHECK(p.to_server->timeoutMaximum == kClientTimeoutMs);
  round.end(t0 + kLateRoundMs - 1);
}

TEST_CASE("late round: the connected link waits out a host that stands still, loading or not") {
  coop::net::ClientConfig config;
  CHECK(config.timeout_ms == 10000);
  CHECK(config.host_silence_timeout_ms == 30000);  // the server's own loading limit (silence_loading_timeout_us)
  CHECK(coop::net::link_timeout_ms(config) == 30000);
  config.host_silence_timeout_ms = 5000;           // never shorter than timeout_ms
  CHECK(coop::net::link_timeout_ms(config) == 10000);
}
