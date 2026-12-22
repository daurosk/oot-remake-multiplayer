#pragma once

// The thin ENet loop around a Session: turns ENet events into Session calls
// and the Session's actions into ENet sends and disconnects. All the rules
// are in session.hpp.
//
// The caller starts ENet (enet_initialize) before start() and stops it after
// the server is gone.

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <memory>
#include <span>

#include <enet/enet.h>

#include "coop/net/enet_late_round.hpp"
#include "coop/net/path_mark.hpp"
#include "coop/protocol/traffic_crypto.hpp"
#include "session.hpp"
#include "test_delay.hpp"

namespace coop::server {

struct ServerOptions {
  std::uint16_t port = protocol::kDefaultPort;  // 0: any free port
  // More than 4 so a fifth player can connect and be told the server is full.
  std::size_t max_connections = 16;
  // Listen on this IPv4 address only (a number, first dotted part highest);
  // none: on every adapter.
  std::optional<std::uint32_t> bind;
  SessionConfig session;
  // The server's clock in microseconds. Empty means std::chrono::steady_clock
  // since the server was made. Tests step a clock of their own here.
  std::function<std::uint64_t()> now_us;
  // TEST ONLY (test_delay.hpp): hold every packet in and out this long.
  TestDelay test_delay;
};

// ENet flags for a packet on `channel`: 0 to 2 reliable, 3 and 4 unreliable
// and sequenced. One longer than a datagram on 3 or 4 goes as unreliable
// fragments, not reliably (ENet's default), so a lost fragment on a lossy
// VPN cannot hold the channel until the timeout (issue 143).
std::uint32_t packet_flags(std::uint8_t channel);
// design-sync-smoothness-0152 P2: plus ENet's unsequenced flag for a type sent order-free (protocol::order_free).
std::uint32_t packet_flags(std::uint8_t channel, std::uint16_t type);

class EnetServer {
 public:
  explicit EnetServer(ServerOptions options);
  ~EnetServer();
  EnetServer(const EnetServer&) = delete;
  EnetServer& operator=(const EnetServer&) = delete;

  // Listens on all addresses at the port. False when ENet cannot bind it.
  bool start();

  // The port actually listened on (useful when the options asked for 0).
  std::uint16_t port() const;

  // One round: waits up to timeout_ms for network events, handles every one
  // that is ready, runs the session's tick and sends what it queued.
  void service(std::uint32_t timeout_ms);

  const Session& session() const { return session_; }
  Session& session() { return session_; }  // (Navi: New Game+, HostService::set_ngplus)
  // The console's moderation (Session::admin), with the server's clock; its kicks go out at once.
  std::string admin(std::string_view line);

  // Bytes ENet had counted for players' lost fragments and we took off again
  // (coop/net/enet_waiting.hpp): above 0 means the line loses packets.
  std::uint64_t mended_bytes() const { return mended_bytes_; }

  // Datagrams on the game port that are not ENet's (STUN answers, NAT punches:
  // punch.hpp): the handler sees each one first, during service(), and keeps
  // it from ENet by returning true.
  using RawHandler = std::function<bool(const ENetAddress& from, std::span<const std::uint8_t> data)>;
  void set_raw_handler(RawHandler handler) { raw_ = std::move(handler); }
  bool handle_raw(const ENetAddress& from, std::span<const std::uint8_t> data) const {
    return raw_ && raw_(from, data);
  }
  // One datagram from the game port itself (so routers see the game's port).
  bool send_raw(const ENetAddress& to, std::span<const std::uint8_t> data);
  // Steam ways phase 2 (design-direct-connection-0144 4.1), called by the intercept. A MOVE the session took: that
  // player's peer sends to `to` (one of its two ways) from now on; what was in flight goes again at once.
  void move_way(ConnectionId id, const ENetAddress& to);
  // Any other datagram: one from the way a player's session does not use now (its Steam way's port, or the address it
  // connected from after a move) gets that peer's address, so ENet takes it: both ways are taken at all times.
  void take_other_way(ENetAddress& from, std::span<const std::uint8_t> datagram) const;
  // TEST ONLY: the address the player's peer sends to now (none: no such peer).
  std::optional<ENetAddress> peer_address(ConnectionId id) const;

  // Players sent away to connect again with small datagrams because their
  // path lost full ones (coop/net/enet_path.hpp, issue 143), and the
  // addresses remembered for that.
  std::uint64_t small_path_drops() const { return small_path_drops_; }
  bool small_path(enet_uint32 host) const { return small_hosts_.count(host) != 0; }
  // Loopback addresses are not remembered (net::remember_small_path): every
  // relay guest and the host's own game share 127.0.0.1. Tests turn it on.
  void remember_loopback_small_paths(bool on) { remember_loopback_ = on; }

  // What ENet holds to send to the players (coop/net/enet_waiting.hpp outgoing_bytes, row 260), as of the last
  // round: the sum, the largest one peer's, unreliable messages not queued to a slow peer (net::kSlowPeerBytes),
  // and players dropped because too much waited for them (net::kMaxOutgoingBytes).
  struct Queues {
    std::size_t peers = 0;
    std::size_t outgoing_bytes = 0;
    std::size_t largest_outgoing = 0;
    std::size_t waiting_bytes = 0;  // what they sent that ENet still holds
    std::uint64_t unreliable_skipped = 0;
    std::uint64_t backlog_drops = 0;
  };
  Queues queues() const;

  // Messages ENet would not take (enet_peer_send refused them: a peer that is going already, a packet over its
  // limits, no memory), by message type (fix-net-silent-drops-0143). Before, each was gone without a word. A refused
  // reliable message to a connected player leaves a hole in what it holds: that player is dropped
  // (net::kDisconnectSendRefused) so its rejoin brings the whole state; an unreliable one is only counted (the next
  // one replaces it).
  struct RefusedSends {
    std::uint64_t reliable = 0;
    std::uint64_t unreliable = 0;
    std::uint64_t drops = 0;  // players dropped for one
    std::map<std::uint16_t, std::uint64_t> by_type;
  };
  const RefusedSends& refused_sends() const { return refused_; }
  // TEST ONLY: every message of this type the server sends is refused as ENet would refuse it (0: none).
  void test_refuse_type(std::uint16_t type) { test_refuse_type_ = type; }

  // Sealed packets that did not open (wrong key, changed, replayed) and
  // plain ones on an encrypted connection: dropped unread.
  std::uint64_t unsealed_drops() const { return unsealed_drops_; }
  // Connections whose traffic is encrypted now.
  std::size_t encrypted_connections() const { return ciphers_.size(); }
  // The host ends the session on purpose (HostService::stop): every connection still in is closed with
  // net::kDisconnectHostEnded, so its game stops and says so instead of trying again (defaults-0130). How many.
  std::size_t end_session();

  // TEST ONLY (ServerOptions::test_delay): packets held right now.
  std::size_t held_packets() const { return held_.size(); }

 private:
  std::uint64_t now_us() const;
  void handle(const ENetEvent& event);
  void apply_actions();
  // Ends `peer`'s connection with kDisconnectSmallDatagrams (no DISCONNECT
  // event follows) and tells the session; `why` goes into its drop line.
  void send_small(ENetPeer* peer, const std::string& why);
  // Ends `peer`'s connection at once with `code` and tells the session (`why` in its drop line).
  // `tell` false (fix-progress-loss-count-drops-0152): without a word to it, for a link its own game has left for a new
  // one: the notice would go to the socket the new connection uses and can end that one (ENet tells the two apart by a
  // 2-bit session number only).
  void drop_now(ENetPeer* peer, enet_uint32 code, const std::string& why, bool tell = true);
  // Opens (on an encrypted connection) and gives a player's packet to the session.
  void receive_now(ConnectionId id, std::uint8_t channel, std::span<const std::uint8_t> bytes);
  // Hands `bytes` (sealed already when the connection is) to ENet.
  void send_now(ENetPeer* peer, std::uint8_t channel, std::uint16_t type, const std::vector<std::uint8_t>& bytes);
  // Counts a message ENet refused; a reliable one to a connected player marks it for drop_refused.
  void refused_send(ENetPeer* peer, std::uint16_t type, std::size_t bytes, bool reliable);
  // Drops the players refused_send marked (after the actions at hand, never in the middle of them).
  void drop_refused();
  // TEST ONLY: the held packets whose time has come, in time order.
  void release_held();

  ServerOptions options_;
  coop::net::LateRound late_round_;  // service(): a late round reads before ENet judges (fix-net-stall-drop-0143)
  Session session_;
  ENetHost* host_ = nullptr;
  std::map<ConnectionId, ENetPeer*> peers_;
  // Steam ways: the players moved off the address they connected from, and that address (where they go back to when
  // their Steam way ends: review_ways each round).
  std::map<ConnectionId, ENetAddress> moved_from_;
  void review_ways();
  // Each peer's link as of the last round, for its drop line: ENet resets a
  // peer (round trip back to 500 ms, waiting to 0) before it reports the drop.
  struct LinkSeen {
    enet_uint32 round_trip_ms = 0;
    enet_uint32 loss_percent = 0;
    std::size_t waiting_bytes = 0;
    std::size_t outgoing_bytes = 0;  // and what we queued since (send_now)
  };
  std::map<ConnectionId, LinkSeen> links_;
  std::uint64_t unreliable_skipped_ = 0;
  std::uint64_t backlog_drops_ = 0;
  RefusedSends refused_;
  std::vector<std::pair<ConnectionId, std::string>> refused_drop_;  // who drop_refused drops, and the drop line's why
  std::uint16_t test_refuse_type_ = 0;
  ConnectionId next_id_ = 1;
  std::uint64_t mended_bytes_ = 0;
  std::uint64_t small_path_drops_ = 0;
  // Addresses sent away (ENet's form) and until when (now_us()) one is told
  // again at connect; told once, then forgotten (net::kRememberMs).
  std::map<enet_uint32, std::uint64_t> small_hosts_;
  bool remember_loopback_ = false;
  std::map<ConnectionId, net::PathMark> path_marks_;  // coop/net/enet_path.hpp
  // Encrypted connections (EncryptAction, docs/protocol.md "Encrypted traffic").
  std::map<ConnectionId, std::unique_ptr<protocol::TrafficCipher>> ciphers_;
  std::uint64_t unsealed_drops_ = 0;
  std::chrono::steady_clock::time_point start_;
  RawHandler raw_;
  // TEST ONLY (test_delay.hpp): what the delay holds. Lane id * 2 is a
  // player's packets to us, id * 2 + 1 ours to them.
  struct Held {
    enum class Kind : std::uint8_t { receive, leave, send, drop };
    Kind kind;
    ConnectionId id;
    std::uint8_t channel = 0;
    std::vector<std::uint8_t> bytes;  // receive: plain; send: as for the wire
    std::string link;                 // leave: the drop line's link
    std::uint16_t type = 0;           // send: its message type (refused_send)
  };
  static std::uint64_t in_lane(ConnectionId id) { return std::uint64_t{id} * 2; }
  static std::uint64_t out_lane(ConnectionId id) { return std::uint64_t{id} * 2 + 1; }
  DelayClock delay_;
  DelayQueue<Held> held_;
};

}  // namespace coop::server
