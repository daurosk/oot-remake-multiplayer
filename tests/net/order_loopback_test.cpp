// design-sync-smoothness-0152 P0 (design C2): what ENet hands over from a line that reorders datagrams, with no loss.
// A client and a server ENet host, between them a test line (server/test_link.hpp) that holds each datagram, each
// way, 62 ms +- 30 ms on its own, so later ones overtake earlier ones (as on the Internet). Both send what a game
// sends there: a player sample every 16 ms on channel 3 (kChannelPlayerSamples) and a burst of 30 object samples
// every 50 ms on channel 4 (kChannelObjectSamples), each with the flags our real senders give its type
// (coop::net::packet_flags, client.cpp; coop::server::packet_flags, enet_server.cpp) or, to show why, the flags they
// gave it before P2 (order-free sends). Counted: packets sent and handed over, per channel and
// way. ENet 1.3.18 (cmake/enet.cmake) throws away a sequenced unreliable packet older than the last one it handed
// over on that channel (peer.c, enet_peer_queue_incoming_command, case ENET_PROTOCOL_COMMAND_SEND_UNRELIABLE:
// "unreliableSequenceNumber <= channel -> incomingUnreliableSequenceNumber ... goto discardCommand"); an
// ENET_PACKET_FLAG_UNSEQUENCED one it hands over late too, but not always: its duplicate window holds 1024 packets,
// and once one of the next 1024 has come, a late one from before is thrown away (protocol.c,
// enet_protocol_handle_send_unsequenced: "unsequencedGroup < peer -> incomingUnsequencedGroup" adds 0x10000, which is
// past the free windows: return 0). So unsequenced is not lossless on a reordering line: it loses the late ones at
// every 1024th packet of a peer, about 1 % here. The design's "delivers every sent packet" is not reachable with this
// flag; the bar is kHandedOver of them.

#include <doctest/doctest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <sstream>
#include <tuple>
#include <vector>

#include <enet/enet.h>

#include "coop/net/client.hpp"
#include "coop/net/enet_throttle.hpp"
#include "coop/protocol/messages.hpp"
#include "enet_server.hpp"
#include "test_link.hpp"

namespace {

namespace proto = coop::protocol;
using coop::server::SimClock;
using FlagsFor = std::uint32_t (*)(std::uint8_t channel);

constexpr std::size_t kChannels = proto::kChannelCount;

struct EnetLife {
  EnetLife() { REQUIRE(enet_initialize() == 0); }
  ~EnetLife() { enet_deinitialize(); }
};

struct Way {
  std::array<std::uint64_t, 2> sent{};  // [0] channel 3, [1] channel 4
  std::array<std::uint64_t, 2> got{};
  std::vector<bool> came{false};  // by packet number, 1 on (both channels: ENet's unsequenced count is the peer's)
};

// What unsequenced sends must reach: ENet's window edge costs the late packets of one jitter's spread in every 1024.
constexpr double kHandedOver = 0.97;
constexpr std::size_t kUnsequencedWindow = 1024;  // ENET_PEER_UNSEQUENCED_WINDOW_SIZE
// The most packets one can be late behind: those sent in the jitter's spread (60 ms: two bursts of 30, 4 samples), doubled.
constexpr std::size_t kLateSpan = 128;

struct LineRun {
  bool connected = false;
  Way up;    // client to server
  Way down;  // server to client
  std::uint64_t overtaken = 0;  // datagrams the line sent on before an earlier one
};

// What both senders gave channels 3 and 4 before P2.
std::uint32_t sequenced(std::uint8_t) { return ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT; }

std::uint16_t sample_type(std::uint8_t channel) {
  return static_cast<std::uint16_t>(channel == proto::kChannelPlayerSamples ? proto::MessageType::player_sample
                                                                            : proto::MessageType::object_sample);
}
std::uint32_t client_flags(std::uint8_t channel) { return coop::net::packet_flags(channel, sample_type(channel)); }
std::uint32_t server_flags(std::uint8_t channel) { return coop::server::packet_flags(channel, sample_type(channel)); }

int slot(std::uint8_t channel) {
  return channel == proto::kChannelPlayerSamples ? 0 : channel == proto::kChannelObjectSamples ? 1 : -1;
}

bool send(ENetPeer* peer, std::uint8_t channel, std::uint32_t flags, std::uint32_t n) {
  std::array<std::uint8_t, 40> body{};  // about an object sample's size
  std::memcpy(body.data(), &n, sizeof n);
  ENetPacket* packet = enet_packet_create(body.data(), body.size(), flags);
  if (enet_peer_send(peer, channel, packet) != 0) {
    enet_packet_destroy(packet);
    return false;
  }
  return true;
}

LineRun run_line(FlagsFor up_flags, FlagsFor down_flags) {
  EnetLife enet;
  SimClock clock;
  clock.enet();
  ENetAddress bind{};
  REQUIRE(enet_address_set_host_ip(&bind, "127.0.0.1") == 0);
  bind.port = 0;
  ENetHost* server = enet_host_create(&bind, 2, kChannels, 0, 0);
  REQUIRE(server != nullptr);
  ENetAddress at{};
  REQUIRE(enet_socket_get_address(server->socket, &at) == 0);
  coop::server::TestLink line(at.port, [&clock] { return clock.ms; }, {"test", 124, 30, 0.0, 0, 0}, 7);
  REQUIRE(line.ok());
  ENetHost* client = enet_host_create(nullptr, 1, kChannels, 0, 0);
  REQUIRE(client != nullptr);
  ENetAddress to{};
  REQUIRE(enet_address_set_host_ip(&to, "127.0.0.1") == 0);
  to.port = line.port();
  ENetPeer* up = enet_host_connect(client, &to, kChannels, 0);
  REQUIRE(up != nullptr);
  ENetPeer* down = nullptr;
  bool client_in = false;
  LineRun run;
  auto pump = [&](ENetHost* host, Way& way) {
    clock.enet();
    ENetEvent e{};
    while (enet_host_service(host, &e, 0) > 0) {
      if (e.type == ENET_EVENT_TYPE_CONNECT) {
        if (host == server) {
          down = e.peer;
          coop::net::steady_throttle(down);  // as EnetServer: no throttle drop under the jitter
        } else {
          client_in = true;
          coop::net::steady_throttle(up);  // as Client
        }
      } else if (e.type == ENET_EVENT_TYPE_RECEIVE) {
        if (const int s = slot(e.channelID); s >= 0) {
          ++way.got[static_cast<std::size_t>(s)];
          std::uint32_t n = 0;
          REQUIRE(e.packet->dataLength >= sizeof n);
          std::memcpy(&n, e.packet->data, sizeof n);
          REQUIRE(n < way.came.size());
          way.came[n] = true;
        }
        enet_packet_destroy(e.packet);
      }
    }
    clock.after();
  };
  auto round = [&] {
    clock.step();
    pump(server, run.up);
    line.service();
    pump(client, run.down);
    line.service();
  };
  for (int i = 0; i < 5000 && !(client_in && down != nullptr); ++i) round();
  run.connected = client_in && down != nullptr;
  REQUIRE(run.connected);

  auto send_one = [](ENetPeer* peer, FlagsFor flags, Way& way, std::uint8_t channel) {
    const auto n = static_cast<std::uint32_t>(way.came.size());
    way.came.push_back(false);
    REQUIRE(send(peer, channel, flags(channel), n));
    ++way.sent[static_cast<std::size_t>(slot(channel))];
  };
  for (int t = 0; t < 10'000; ++t) {
    for (auto [peer, flags, way] : {std::tuple{up, up_flags, &run.up}, std::tuple{down, down_flags, &run.down}}) {
      if (t % 16 == 0) send_one(peer, flags, *way, proto::kChannelPlayerSamples);
      if (t % 50 == 0) {
        for (int k = 0; k < 30; ++k) send_one(peer, flags, *way, proto::kChannelObjectSamples);
      }
    }
    round();
  }
  for (int t = 0; t < 1000; ++t) round();  // what is in flight comes in
  run.overtaken = line.overtaken();
  enet_peer_reset(up);
  enet_host_destroy(client);
  enet_host_destroy(server);
  std::ostringstream text;
  text << "channel 3 up " << run.up.got[0] << "/" << run.up.sent[0] << ", down " << run.down.got[0] << "/"
       << run.down.sent[0] << "; channel 4 up " << run.up.got[1] << "/" << run.up.sent[1] << ", down "
       << run.down.got[1] << "/" << run.down.sent[1] << " handed over; datagrams overtaken " << run.overtaken;
  MESSAGE(text.str());
  return run;
}

}  // namespace

TEST_CASE("order loopback: sequenced unreliable sends lose what a reordering line delivers late (C2, before P2)") {
  const LineRun r = run_line(sequenced, sequenced);
  REQUIRE(r.overtaken > 0);  // the line did reorder
  for (const Way* way : {&r.up, &r.down}) {
    for (std::size_t c = 0; c < 2; ++c) {
      CHECK(static_cast<double>(way->got[c]) < 0.9 * static_cast<double>(way->sent[c]));
    }
  }
}

// Failed before P2 (about 32 % of the player samples and 40-49 % of the object samples were lost).
TEST_CASE("order loopback: our samples are handed over late too, but for the ones at ENet's window edge") {
  const LineRun r = run_line(client_flags, server_flags);
  REQUIRE(r.overtaken > 0);
  for (const Way* way : {&r.up, &r.down}) {
    for (std::size_t c = 0; c < 2; ++c) {
      CHECK(static_cast<double>(way->got[c]) >= kHandedOver * static_cast<double>(way->sent[c]));
    }
    std::size_t elsewhere = 0;  // lost, but not just before a new window: another cause
    for (std::size_t n = 1; n < way->came.size(); ++n) {
      if (!way->came[n] && n % kUnsequencedWindow < kUnsequencedWindow - kLateSpan) ++elsewhere;
    }
    CHECK(elsewhere == 0);
  }
}
