#pragma once

// TEST ONLY (design-sync-smoothness-0152 P0): a bad line between one client and the server, at the datagram level,
// for tools/coop_test --profile and tests/net/order_loopback_test.cpp. The client sends to port(); each datagram is
// held, each way, for half the profile's round trip plus its own random jitter (+- jitter_ms, never under 0) and sent
// on. Unlike TestDelay (test_delay.hpp, which holds messages above ENet and keeps each lane in order), every datagram
// draws its jitter on its own, so a later one can overtake an earlier one, as on the Internet: that is what ENet's
// sequenced rule meets on a real line (design C2). A lost datagram (loss_pct, each way) is any datagram, reliable or
// not: ENet sends its reliable ones again. A spike (spike_every_ms / spike_ms) is a stall: what falls into it comes
// out at its end. Times are the caller's milliseconds: SimClock below, in the test and in coop_test.

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <random>
#include <string_view>
#include <utility>
#include <vector>

#include <enet/enet.h>

namespace coop::server {

struct LinkProfile {
  std::string_view name;
  std::uint32_t round_trip_ms = 0;  // half each way
  std::uint32_t jitter_ms = 0;      // each datagram +- up to this, each way, drawn on its own (reorders)
  double loss_pct = 0;              // each datagram, each way
  std::uint32_t spike_every_ms = 0;  // a stall every this many ms (0: none)
  std::uint32_t spike_ms = 0;        // its length
};

// The design's named profiles (design-sync-smoothness-0152 P0): lan, online, relay, bad.
inline constexpr std::array<LinkProfile, 4> kLinkProfiles{{
    {"lan", 1, 0, 0.0, 0, 0},
    {"online", 80, 10, 0.5, 0, 0},
    {"relay", 200, 40, 2.0, 0, 0},
    {"bad", 300, 80, 5.0, 5000, 400},
}};

// One simulated millisecond a step(), for a client, a server and their TestLinks in one process: how busy the PC is
// then changes nothing. The games' clock (us()) is the stepped `ms`; ENet's own runs on by the real time inside each
// of its calls and must never go back (it would take an answer as older than its send and drop it), so it is `ms`
// plus all it ran on so far: enet() before each call into ENet, after() behind it.
struct SimClock {
  std::uint64_t ms = 100'000;
  std::uint64_t enet_ahead = 0;
  void step() { ++ms; }
  void enet() const { enet_time_set(static_cast<enet_uint32>(ms + enet_ahead)); }
  void after() {
    const std::uint64_t seen = enet_time_get();
    if (seen > ms + enet_ahead) enet_ahead = seen - ms;
  }
};

inline const LinkProfile* find_link_profile(std::string_view name) {
  for (const LinkProfile& p : kLinkProfiles) {
    if (p.name == name) return &p;
  }
  return nullptr;
}

class TestLink {
 public:
  // false from ok() when a socket could not be opened.
  TestLink(std::uint16_t server_port, std::function<std::uint64_t()> now_ms, LinkProfile profile, std::uint32_t seed)
      : now_ms_(std::move(now_ms)), profile_(profile), rng_(seed), loss_rng_(seed ^ 0x9e3779b9u) {
    outer_ = open();
    inner_ = open();
    ENetAddress got{};
    if (outer_ != ENET_SOCKET_NULL && enet_socket_get_address(outer_, &got) == 0) port_ = got.port;
    enet_address_set_host_ip(&server_, "127.0.0.1");
    server_.port = server_port;
  }
  ~TestLink() {
    if (outer_ != ENET_SOCKET_NULL) enet_socket_destroy(outer_);
    if (inner_ != ENET_SOCKET_NULL) enet_socket_destroy(inner_);
  }
  TestLink(const TestLink&) = delete;
  TestLink& operator=(const TestLink&) = delete;

  bool ok() const { return outer_ != ENET_SOCKET_NULL && inner_ != ENET_SOCKET_NULL && port_ != 0; }
  std::uint16_t port() const { return port_; }
  std::uint64_t datagrams() const { return datagrams_; }
  std::uint64_t lost() const { return lost_; }
  std::uint64_t overtaken() const { return overtaken_; }  // datagrams sent on before one that came earlier

  // Takes what came in and sends on what is due. Call often (every millisecond).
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
      hold(true, data, static_cast<std::size_t>(n));
    }
    for (;;) {  // server to client
      ENetAddress from{};
      buffer.data = data;
      buffer.dataLength = sizeof data;
      const int n = enet_socket_receive(inner_, &from, &buffer, 1);
      if (n <= 0) break;
      hold(false, data, static_cast<std::size_t>(n));
    }
    const std::uint64_t now = now_ms_();
    while (!held_.empty() && held_.begin()->first.first <= now) {
      const Held& h = held_.begin()->second;
      std::uint64_t& last_order = h.up ? sent_order_up_ : sent_order_down_;
      if (h.order < last_order) ++overtaken_;
      last_order = std::max(last_order, h.order);
      ENetBuffer b{};
      b.data = const_cast<std::uint8_t*>(h.data.data());
      b.dataLength = h.data.size();
      if (h.up) {
        enet_socket_send(inner_, &server_, &b, 1);
      } else if (have_client_) {
        enet_socket_send(outer_, &client_, &b, 1);
      }
      held_.erase(held_.begin());
    }
  }

 private:
  struct Held {
    bool up = false;
    std::uint64_t order = 0;
    std::vector<std::uint8_t> data;
  };
  static ENetSocket open() {
    const ENetSocket s = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    if (s == ENET_SOCKET_NULL) return s;
    ENetAddress any{};
    enet_address_set_host_ip(&any, "127.0.0.1");
    any.port = 0;
    if (enet_socket_bind(s, &any) != 0 || enet_socket_set_option(s, ENET_SOCKOPT_NONBLOCK, 1) != 0) {
      enet_socket_destroy(s);
      return ENET_SOCKET_NULL;
    }
    return s;
  }
  void hold(bool up, const std::uint8_t* data, std::size_t n) {
    ++datagrams_;
    const std::uint64_t order = next_++;
    if (profile_.loss_pct > 0 && std::uniform_real_distribution<double>(0.0, 100.0)(loss_rng_) < profile_.loss_pct) {
      ++lost_;
      return;
    }
    const std::int64_t jitter =
        profile_.jitter_ms == 0
            ? 0
            : std::uniform_int_distribution<std::int64_t>(-static_cast<std::int64_t>(profile_.jitter_ms),
                                                          static_cast<std::int64_t>(profile_.jitter_ms))(rng_);
    const std::int64_t one_way = static_cast<std::int64_t>(profile_.round_trip_ms / 2) + jitter;
    std::uint64_t at = now_ms_() + static_cast<std::uint64_t>(std::max<std::int64_t>(0, one_way));
    if (profile_.spike_every_ms > 0) {  // a stall (Wi-Fi): what falls in it comes out at its end
      const std::uint64_t into = at % profile_.spike_every_ms;
      if (into < profile_.spike_ms) at += profile_.spike_ms - into;
    }
    held_.emplace(std::make_pair(at, order), Held{up, order, std::vector<std::uint8_t>(data, data + n)});
  }

  std::function<std::uint64_t()> now_ms_;
  LinkProfile profile_;
  std::mt19937 rng_;
  std::mt19937 loss_rng_;
  std::map<std::pair<std::uint64_t, std::uint64_t>, Held> held_;  // (due ms, order came in)
  std::uint64_t next_ = 0;
  std::uint64_t sent_order_up_ = 0;
  std::uint64_t sent_order_down_ = 0;
  std::uint64_t datagrams_ = 0;
  std::uint64_t lost_ = 0;
  std::uint64_t overtaken_ = 0;
  ENetSocket outer_ = ENET_SOCKET_NULL;
  ENetSocket inner_ = ENET_SOCKET_NULL;
  ENetAddress server_{};
  ENetAddress client_{};
  bool have_client_ = false;
  std::uint16_t port_ = 0;
};

}  // namespace coop::server
