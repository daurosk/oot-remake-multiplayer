// design-enet-backoff-cap-0144: ENet doubles a reliable command's resend wait on every loss, without end, and judges
// its time-out from the sentTime of the command that comes due. coop::net::cap_resend_waits (enet_waiting.hpp) holds
// the waits at max(500 ms, 2 * fresh, quiet / 4) after each service round. Two real ENet hosts talk through a relay in
// the test's own time (enet_time_set, one millisecond a step): the relay holds each datagram for the line's delay and
// drops what the case says. "plain" = the same run without the helper (an old v0.14.3 side).
// enet_time_set only offsets ENet's clock, which still runs on in real time (unix.c: gettimeofday - timeBase), so a
// call can read a millisecond more than the step: runs are the same only to that, never exactly.

#include <doctest/doctest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include <enet/enet.h>

#include "coop/net/enet_waiting.hpp"

namespace {

struct EnetLife {
  EnetLife() { REQUIRE(enet_initialize() == 0); }
  ~EnetLife() { enet_deinitialize(); }
};

constexpr std::uint8_t kTick = 1;    // reliable, channel 0, every 250 ms from both sides (like PING)
constexpr std::uint8_t kPose = 2;    // unreliable, channel 1, every 50 ms from both sides
constexpr std::uint8_t kStuck = 3;   // reliable, channel 2, the one message a case holds back
constexpr std::uint8_t kBehind = 4;  // reliable, sent after kStuck
constexpr std::uint8_t kMark[] = {0x7f, 'e', 'b', 'c', '-', 'm', 'a', 'r', 'k'};   // in kStuck / kBehind, for the relay

struct Datagram {
  enet_uint32 at;
  std::vector<std::uint8_t> bytes;
};

bool holds(const std::vector<std::uint8_t>& d, std::uint8_t kind) {
  std::vector<std::uint8_t> want(std::begin(kMark), std::end(kMark));
  want.push_back(kind);
  return std::search(d.begin(), d.end(), want.begin(), want.end()) != d.end();
}

// up = client to server. drop(up, datagram, ms since the run began) says whether the relay loses it.
using Drop = std::function<bool(bool up, const std::vector<std::uint8_t>&, enet_uint32 ms)>;

struct Line {
  EnetLife life;
  bool cap_server;
  bool cap_client;
  enet_uint32 one_way_ms;
  enet_uint32 timeout_ms;
  Drop drop;
  ENetHost* server = nullptr;
  ENetHost* client = nullptr;
  ENetSocket outer = ENET_SOCKET_NULL;   // the relay's side the client talks to
  ENetSocket inner = ENET_SOCKET_NULL;   // the relay's side the server hears from
  ENetAddress server_at{};
  ENetAddress client_at{};
  ENetPeer* to_server = nullptr;
  ENetPeer* to_client = nullptr;
  enet_uint32 now = 100'000;
  enet_uint32 start = 0;   // when both sides were connected
  std::deque<Datagram> up_held, down_held;
  long datagrams = 0;      // relayed or lost, both ways, from start
  std::vector<long> per_second;   // the same, per second since start
  long resends = 0;        // ENet's packetsLost increases (each a reliable command sent again), both sides
  enet_uint32 last_lost[2] = {0, 0};
  enet_uint32 widest_wait = 0;   // the largest resend wait seen after a service round
  enet_uint32 late_from = 0;     // widest_late: the same, from this ms on
  enet_uint32 widest_late = 0;
  bool above_cap = false;        // a wait above resend_wait_cap after the helper ran
  bool server_dropped = false, client_dropped = false;
  enet_uint32 server_dropped_at = 0, client_dropped_at = 0;
  enet_uint32 stuck_got = 0, behind_got = 0, behind_sent = 0;

  Line(bool cap_server_, bool cap_client_, enet_uint32 one_way, enet_uint32 timeout, Drop d)
      : cap_server(cap_server_), cap_client(cap_client_), one_way_ms(one_way), timeout_ms(timeout), drop(std::move(d)) {
    enet_time_set(now);
    ENetAddress any{};
    REQUIRE(enet_address_set_host_ip(&any, "127.0.0.1") == 0);
    server = enet_host_create(&any, 2, 3, 0, 0);
    client = enet_host_create(nullptr, 1, 3, 0, 0);
    REQUIRE(server != nullptr);
    REQUIRE(client != nullptr);
    const auto bound = [&] {
      ENetSocket s = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
      REQUIRE(s != ENET_SOCKET_NULL);
      ENetAddress at = any;
      REQUIRE(enet_socket_bind(s, &at) == 0);
      enet_socket_set_option(s, ENET_SOCKOPT_NONBLOCK, 1);
      return s;
    };
    outer = bound();
    inner = bound();
    ENetAddress outer_at{};
    REQUIRE(enet_socket_get_address(outer, &outer_at) == 0);
    REQUIRE(enet_socket_get_address(server->socket, &server_at) == 0);
    enet_address_set_host_ip(&outer_at, "127.0.0.1");
    enet_address_set_host_ip(&server_at, "127.0.0.1");
    to_server = enet_host_connect(client, &outer_at, 3, 0);
    REQUIRE(to_server != nullptr);
    for (int i = 0; i < 20'000 && (to_client == nullptr || to_server->state != ENET_PEER_STATE_CONNECTED); ++i) step();
    REQUIRE(to_client != nullptr);
    REQUIRE(to_server->state == ENET_PEER_STATE_CONNECTED);
    start = now;
  }
  ~Line() {
    enet_socket_destroy(outer);
    enet_socket_destroy(inner);
    enet_host_destroy(client);
    enet_host_destroy(server);
  }
  Line(const Line&) = delete;
  Line& operator=(const Line&) = delete;

  enet_uint32 ms() const { return now - start; }

  void serve(ENetHost* host, bool is_server) {
    enet_time_set(now);
    ENetEvent e;
    while (enet_host_service(host, &e, 0) > 0) {
      if (e.type == ENET_EVENT_TYPE_CONNECT) {
        enet_peer_timeout(e.peer, 0, timeout_ms, timeout_ms);
        if (is_server) to_client = e.peer;
      } else if (e.type == ENET_EVENT_TYPE_RECEIVE) {
        const std::uint8_t kind = e.packet->dataLength > 0 ? e.packet->data[0] : 0;
        if (!is_server && kind == kStuck && stuck_got == 0) stuck_got = ms();
        if (!is_server && kind == kBehind && behind_got == 0) behind_got = ms();
        enet_packet_destroy(e.packet);
      } else if (e.type == ENET_EVENT_TYPE_DISCONNECT && start != 0) {
        bool& dropped = is_server ? server_dropped : client_dropped;
        if (!dropped) (is_server ? server_dropped_at : client_dropped_at) = ms();
        dropped = true;
      }
    }
    ENetPeer* peer = is_server ? to_client : to_server;
    if (peer == nullptr) return;
    if (is_server ? cap_server : cap_client) {
      const bool held = coop::net::cap_resend_waits(*peer, host->serviceTime);
      const enet_uint32 cap = coop::net::resend_wait_cap(*peer, host->serviceTime);
      for (ENetListIterator it = enet_list_begin(&peer->sentReliableCommands);
           held && it != enet_list_end(&peer->sentReliableCommands); it = enet_list_next(it)) {
        if (reinterpret_cast<ENetOutgoingCommand*>(it)->roundTripTimeout > cap) above_cap = true;
      }
    }
    if (start == 0) return;
    for (ENetListIterator it = enet_list_begin(&peer->sentReliableCommands);
         it != enet_list_end(&peer->sentReliableCommands); it = enet_list_next(it)) {
      widest_wait = std::max(widest_wait, reinterpret_cast<ENetOutgoingCommand*>(it)->roundTripTimeout);
      if (late_from != 0 && ms() >= late_from) {
        widest_late = std::max(widest_late, reinterpret_cast<ENetOutgoingCommand*>(it)->roundTripTimeout);
      }
    }
    enet_uint32& last = last_lost[is_server ? 0 : 1];
    if (peer->packetsLost > last) resends += peer->packetsLost - last;
    last = peer->packetsLost;
  }

  void take(ENetSocket from, std::deque<Datagram>& held, bool up) {
    std::uint8_t buffer[4096];
    for (;;) {
      ENetAddress sender{};
      ENetBuffer b{};
      b.data = buffer;
      b.dataLength = sizeof buffer;
      const int n = enet_socket_receive(from, &sender, &b, 1);
      if (n <= 0) break;
      if (up) client_at = sender;
      std::vector<std::uint8_t> bytes(buffer, buffer + n);
      if (start != 0) {
        ++datagrams;
        if (per_second.size() <= ms() / 1000) per_second.resize(ms() / 1000 + 1, 0);
        ++per_second[ms() / 1000];
      }
      if (start != 0 && drop && drop(up, bytes, ms())) continue;
      held.push_back({now + one_way_ms, std::move(bytes)});
    }
  }

  void give(ENetSocket via, const ENetAddress& to, std::deque<Datagram>& held) {
    while (!held.empty() && held.front().at <= now) {
      ENetBuffer b{};
      b.data = held.front().bytes.data();
      b.dataLength = held.front().bytes.size();
      enet_socket_send(via, &to, &b, 1);
      held.pop_front();
    }
  }

  void step() {
    ++now;
    serve(server, true);
    serve(client, false);
    take(outer, up_held, true);
    take(inner, down_held, false);
    give(inner, server_at, up_held);
    give(outer, client_at, down_held);
  }

  static void send(ENetPeer* peer, std::uint8_t kind, enet_uint8 channel, bool reliable, std::size_t size) {
    std::vector<std::uint8_t> body(size, 0);
    body[0] = kind;
    if (kind == kStuck || kind == kBehind) {
      std::copy(std::begin(kMark), std::end(kMark), body.begin() + 1);
      body[1 + sizeof kMark] = kind;
    }
    enet_peer_send(peer, channel, enet_packet_create(body.data(), body.size(), reliable ? ENET_PACKET_FLAG_RELIABLE : 0));
  }

  // The game's usual traffic for for_ms: ticks both ways every 250 ms, poses every 50 ms.
  void play(enet_uint32 for_ms) {
    for (enet_uint32 i = 0; i < for_ms; ++i) {
      if (!server_dropped && !client_dropped) {
        if (ms() % 250 == 0) {
          send(to_client, kTick, 0, true, 24);
          send(to_server, kTick, 0, true, 24);
        }
        if (ms() % 50 == 0) {
          send(to_client, kPose, 1, false, 120);
          send(to_server, kPose, 1, false, 120);
        }
      }
      step();
    }
  }
};

// Plain loss from a seeded generator; the stall [stall_from, stall_to) in ms since the run began loses everything.
Drop lossy(unsigned percent, enet_uint32 stall_from, enet_uint32 stall_to, unsigned seed) {
  auto rng = std::make_shared<std::mt19937>(seed);
  return [=](bool, const std::vector<std::uint8_t>&, enet_uint32 ms) {
    if (ms >= stall_from && ms < stall_to) return true;
    return std::uniform_int_distribution<unsigned>(0, 99)(*rng) < percent;
  };
}

}  // namespace

TEST_CASE("resend wait: no wait above the cap through a 5 s stall, and the link lives") {
  for (const bool cap : {false, true}) {
    Line line(cap, cap, 20, 10'000, lossy(0, 5'000, 10'000, 1));
    line.late_from = 11'000;   // (the line is back at 10 s)
    line.play(20'000);
    MESSAGE(std::string(cap ? "with cap" : "plain"), ": widest wait ", line.widest_wait, " ms, from 11 s ", line.widest_late,
            " ms, datagrams ", line.datagrams);
    CHECK_FALSE(line.server_dropped);
    CHECK_FALSE(line.client_dropped);
    if (cap) {
      CHECK_FALSE(line.above_cap);
      CHECK(line.widest_late <= coop::net::kResendWaitFloorMs);   // (in the stall ENet's own waits; once heard, capped)
    } else {
      CHECK(line.widest_wait >= 2'000);   // (what the cap is for: a 5 s stall grows plain ENet's waits past it)
    }
  }
}

TEST_CASE("resend wait: a live link with one message lost again and again is dropped by plain ENet, kept with the cap") {
  // Only the datagrams holding kStuck are lost for 18 s; everything else (acks too) goes through. The client is plain
  // (an old v0.14.3 side): the server's own cap is enough for its direction.
  for (const bool cap : {false, true}) {
    Line line(cap, false, 20, 10'000, [](bool up, const std::vector<std::uint8_t>& d, enet_uint32 ms) {
      return !up && ms < 18'000 && holds(d, kStuck);
    });
    Line::send(line.to_client, kStuck, 2, true, 24);
    line.play(40'000);
    MESSAGE(std::string(cap ? "with cap" : "plain"), ": server dropped ", line.server_dropped, " at ", line.server_dropped_at,
            " ms, stuck message arrived at ", line.stuck_got, " ms, widest wait ", line.widest_wait);
    if (cap) {
      CHECK_FALSE(line.server_dropped);
      CHECK_FALSE(line.client_dropped);
      CHECK(line.stuck_got >= 18'000);
      CHECK(line.stuck_got <= 18'000 + 600);
    } else {
      CHECK(line.server_dropped);   // the false drop the cap ends
    }
  }
}

TEST_CASE("resend wait: a dead link drops exactly when plain ENet drops it") {
  for (const enet_uint32 limit : {10'000u, 30'000u}) {
    enet_uint32 at[2] = {0, 0};
    for (const bool cap : {false, true}) {
      Line line(cap, cap, 20, limit, lossy(0, 5'000, 1'000'000, 1));
      line.play(5'000 + 3 * limit);
      CHECK(line.server_dropped);
      CHECK(line.client_dropped);
      at[cap ? 1 : 0] = std::max(line.server_dropped_at, line.client_dropped_at) - 5'000;
      CHECK(std::min(line.server_dropped_at, line.client_dropped_at) >= 5'000 + limit);
    }
    MESSAGE("limit ", limit, " ms: dropped after ", at[0], " ms of silence plain, ", at[1], " ms with the cap");
    // A silent line is ENet's as before: nobody who came back in time before is dropped now. Not ==: ENet judges the
    // drop only when a resend wait runs out, so the few ms its clock runs on in real time (above) can move the drop
    // to the next resend, in plain runs too (the same plain run 200 times: 13771 or 14026 ms; 55243 or 56266 ms;
    // Build full tsan: 13773 vs 13771). kSameDropMs is that one resend step and the drift; the fault this pins was
    // seconds early (10 s limit: 10 s with the cap against 13.8 s plain).
    constexpr enet_uint32 kSameDropMs = 1'500;
    CHECK(at[1] + kSameDropMs >= at[0]);
    CHECK(at[1] <= at[0] + kSameDropMs);
  }
}

TEST_CASE("resend wait: a healthy 600 ms line sends nothing twice and not one datagram more") {
  long datagrams[2] = {0, 0};
  for (const bool cap : {false, true}) {
    Line line(cap, cap, 300, 10'000, {});
    line.play(10'000);   // (round trip measured)
    line.datagrams = 0;
    line.resends = 0;
    line.play(30'000);
    datagrams[cap ? 1 : 0] = line.datagrams;
    MESSAGE(std::string(cap ? "with cap" : "plain"), ": datagrams ", line.datagrams, ", resends ", line.resends);
    CHECK(line.resends == 0);
    CHECK_FALSE(line.server_dropped);
    CHECK_FALSE(line.client_dropped);
  }
  CHECK(datagrams[1] == datagrams[0]);
}

TEST_CASE("resend wait: 300 ms, 10 % loss and a 5 s stall is not flooded by resends") {
  // The stall is from 20 s to 25 s. Plain ENet may drop this line (its waits pass the time-out), and a dropped run
  // sends nothing more, so the totals are compared up to where the plain run ended.
  Line* runs[2] = {nullptr, nullptr};
  std::unique_ptr<Line> keep[2];
  for (const bool cap : {false, true}) {
    keep[cap ? 1 : 0] = std::make_unique<Line>(cap, cap, 150, 10'000, lossy(10, 20'000, 25'000, 7));
    Line& line = *keep[cap ? 1 : 0];
    runs[cap ? 1 : 0] = &line;
    line.play(60'000);
    MESSAGE(std::string(cap ? "with cap" : "plain"), ": datagrams ", line.datagrams, ", resends ", line.resends,
            ", widest wait ", line.widest_wait, ", dropped at ",
            std::max(line.server_dropped_at, line.client_dropped_at));
    if (cap) {
      CHECK_FALSE(line.server_dropped);
      CHECK_FALSE(line.client_dropped);
      CHECK_FALSE(line.above_cap);
    }
  }
  const Line& plain = *runs[0];
  const Line& capped = *runs[1];
  const bool plain_dropped = plain.server_dropped || plain.client_dropped;
  const std::size_t seconds = std::min<std::size_t>(
      plain_dropped ? std::min(plain.server_dropped_at == 0 ? 60'000 : plain.server_dropped_at,
                               plain.client_dropped_at == 0 ? 60'000 : plain.client_dropped_at) / 1000
                    : 60,
      std::min(plain.per_second.size(), capped.per_second.size()));
  long sum[2] = {0, 0};
  long busiest = 0;
  for (std::size_t s = 0; s < seconds; ++s) {
    sum[0] += plain.per_second[s];
    sum[1] += capped.per_second[s];
  }
  for (const long n : capped.per_second) busiest = std::max(busiest, n);
  long usual = 0;   // the first 20 s, 10 % loss only: the line's usual rate
  for (std::size_t s = 0; s < 20 && s < capped.per_second.size(); ++s) usual += capped.per_second[s];
  usual /= 20;
  MESSAGE("first ", seconds, " s: plain ", sum[0], " datagrams, with cap ", sum[1], "; with cap busiest second ",
          busiest, ", usual ", usual);
  CHECK(sum[1] * 10 <= sum[0] * 12);   // at most a fifth more than plain ENet while both live
  std::string series[2];
  for (int r = 0; r < 2; ++r) {
    for (std::size_t s = 15; s < 40 && s < runs[r]->per_second.size(); ++s) series[r] += std::to_string(runs[r]->per_second[s]) + " ";
  }
  MESSAGE("per second from 15 s: plain ", series[0], "| with cap ", series[1]);
  // The waits of what a stall holds back stay short (the quiet term lets them grow with the silence), so a stall
  // costs some resends; bounded: no second above two and a half times the usual rate.
  CHECK(busiest * 2 <= usual * 5);
}

TEST_CASE("resend wait: a message behind a stuck one goes again at its own time") {
  // kStuck is lost for 12 s, so its wait grows; kBehind, sent at 6 s, loses its first send. The relay notes every
  // datagram that carries kBehind: its second one is its resend.
  for (const bool cap : {false, true}) {
    std::vector<enet_uint32> behind_seen;
    Line line(cap, false, 20, 30'000, [&](bool up, const std::vector<std::uint8_t>& d, enet_uint32 ms) {
      if (up) return false;
      if (holds(d, kBehind)) behind_seen.push_back(ms);
      if (behind_seen.size() == 1 && holds(d, kBehind)) return true;
      return ms < 12'000 && holds(d, kStuck);
    });
    Line::send(line.to_client, kStuck, 2, true, 24);
    line.play(6'000);
    Line::send(line.to_client, kBehind, 0, true, 24);
    line.play(30'000);
    REQUIRE(behind_seen.size() >= 2);
    MESSAGE(std::string(cap ? "with cap" : "plain"), ": the message behind went again ",
            behind_seen[1] - behind_seen[0], " ms after its first send");
    if (cap) {
      CHECK(behind_seen[1] - behind_seen[0] <= coop::net::kResendWaitFloorMs + 10);
    }
  }
}
