#pragma once
// A hosted co-op session as one object: the game server (EnetServer and its
// Session) plus what the host asked for around it: the router forward
// (upnp.hpp), the relay (relay_link.hpp) and the invite code with its answer
// codes (punch.hpp). coop_server's hosting mode is a loop around it, and the
// Hookshot module runs it on its own thread so a player can host from the
// game's menu without a server window (docs/hookshot.md, "Hosting from the
// game").
//
// One thread owns it: start, service, add_answer and stop are called from
// that thread only. status() is a copy and may be taken from any thread.
//
// The caller starts ENet (enet_initialize) before start() and stops it after
// the object is gone, as for EnetServer.
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include "coop/protocol/official_mark.hpp"
#include "enet_server.hpp"
#include "nat_codes.hpp"

namespace coop::server {

namespace upnp {
class Mapping;
}
namespace pcp {
class Mapping;
}
namespace relay {
class RelayLink;
}
namespace nat {
class HostRendezvous;
}

struct HostServiceConfig {
  // The game port and how many ports after it to try when it is taken (the
  // Hookshot menu tries a few; coop_server takes only the one it was given).
  std::uint16_t port = protocol::kDefaultPort;
  std::uint16_t port_tries = 1;
  std::optional<std::uint32_t> bind;  // as ServerOptions::bind
  // The address the sockets that look for the router (UPnP, PCP / NAT-PMP) and the relay link bind to; none: all
  // addresses, as for a player. Not `bind`: a public game binds the game port to 127.0.0.1 only, while its relay link
  // must reach the internet. Tests: 127.0.0.1 (a listener on all addresses makes the Windows firewall ask).
  std::optional<std::uint32_t> helper_bind;
  SessionConfig session;              // join_password must not be empty
  // ENet's connection slots: more than max_players, so one more player can
  // connect and be told the server is full.
  std::size_t max_connections = 20;
  bool upnp = false;                  // only when the host said yes (UPnP, then PCP / NAT-PMP)
  // Tests: the routers PCP / NAT-PMP asks (a fake one on 127.0.0.1); empty:
  // each network card's router.
  std::vector<nat::Addr> pcp_routers;
  bool invite = false;                // STUN, then the invite code
  bool remember_friends = false;      // nat::HostConfig::remember_friends (the game's own host)
  std::vector<nat::Addr> stun_servers;
  bool stun_allow_private = false;    // tests: a STUN server on 127.0.0.1
  TestDelay test_delay;               // TEST ONLY: as ServerOptions::test_delay
  std::string relay_via;              // "" for none
  std::string relay_key;
  std::string relay_room;             // a room name to hold on the relay; "" for none
  // Not empty (and a relay_room): the room goes on the relay's public room
  // list shown as this name (the room name when the host gives none), with the
  // players and most players; never the password. Off ("") unless the host asks.
  std::string relay_list;
  // A public game (anyone can join without typing a password; docs/play-online.md "Public games"): needs
  // relay_via and relay_room. start() then sets the join password to protocol::public_join_password(relay_room)
  // (the traffic stays encrypted), lists the room (relay_list: the room's name when empty) with
  // protocol::public_listing_version(), and keeps the game relay only: no router forward, no invite code, no
  // same-network door, and the game port listens on 127.0.0.1 only, so nobody reaches it but through the relay
  // and no player learns the host's address. A private game (false) may not use a password of the public shape.
  bool public_game = false;
  // The official game's key (coop_server --official-key-file, docs/official-game.md): with a public game, each
  // listing goes with a fresh signed proof (protocol::official_sign: room, listing version, time), so kits show the
  // room as the official public game. Never logged.
  std::optional<protocol::OfficialSeed> official_key;
  std::string official_relay;   // the relay as the kits reach it (protocol::official_relay_name), signed in
  // coop_server's window shows the invite code (the host copies it from
  // there). The game's log must not have it: it holds the join password and
  // logs are shared (collect-logs). false: the code is only in status().
  bool log_invite = true;
  // Every line the service has to say, without a "coop_server: " head.
  std::function<void(const std::string&)> log;
  // Enemy counts and the like, at most every 5 s (coop_server's window
  // shows them; the game's log need not).
  bool counts = true;
  // The time in ms for the invite code; empty: the steady clock.
  std::function<std::uint64_t()> now_ms;
};

enum class HostState { kOff, kHosting, kStopped, kFailed };
// What `message` is about, for a menu that says it in its own words.
// kUpnpPortTaken: the router did not open the port because it already forwards it to another device (UPnP error 718).
enum class HostProblem { kNone, kNoPassword, kPortTaken, kUpnp, kRelay, kNoInvite, kSymmetric, kUpnpPortTaken };

// What a menu or a window shows. Strings are empty until known.
struct HostStatus {
  HostState state = HostState::kOff;
  std::uint16_t port = 0;
  std::size_t players = 0;
  std::string invite;       // the invite code, once the STUN round is done
  bool invite_done = false; // the STUN round is over (with a code or not)
  std::string relay_code;   // "<code>@<relay>", once the relay gave one
  std::string relay_room;   // "<room>@<relay>", once the relay holds the room name
  bool upnp_open = false;   // the router forwards the port (UPnP, or PCP / NAT-PMP)
  std::string external;     // the router's internet address, if known
  std::string message;      // the last problem or hint, plain English
  HostProblem problem = HostProblem::kNone;
  // Other players' samples and poses this server sent in the last second,
  // in kilobits (the host's upload for them; docs/protocol.md "Who gets
  // which stream").
  std::uint32_t stream_kbps = 0;
};

class HostService {
 public:
  explicit HostService(HostServiceConfig config);
  ~HostService();  // stop()
  HostService(const HostService&) = delete;
  HostService& operator=(const HostService&) = delete;

  // Listens, then opens the router forward, the relay link and the STUN
  // round when asked. False (and `error` says why, as status().message) when
  // no port could be listened on or the config cannot work (no password).
  bool start(std::string& error);
  // One round: network events (waiting up to wait_ms), the forward's renewal,
  // the relay, the invite code. Call it in a loop until stop().
  void service(std::uint32_t wait_ms);
  // A friend's ANSWER CODE the host pasted (needs invite).
  nat::CodeError add_answer(const std::string& typed);
  // Tells the relay, removes the forward, says the totals. Safe twice.
  void stop();

  HostStatus status() const;
  bool running() const { return server_ != nullptr && !stopped_; }
  // start() failed because no port could be listened on (not the config).
  bool port_failed() const { return port_failed_; }
  std::uint16_t port() const;
  const Session* session() const;
  // The server's sizes and ENet's queues as one log line (host_memory_line; empty when not hosting). Row 260.
  std::string memory_line() const;
  // The console's moderation (Session::admin); "not hosting" when not running.
  std::string admin(const std::string& line);
  // (Navi) New Game+: the hosting game's level (Session::set_ngplus). Between
  // service() calls, on the same thread.
  void set_ngplus(std::uint8_t level);
  // The host changes the join password while hosting: new joins need the new
  // one (players already in stay in), answer codes and punches are signed with
  // it, and the invite code is made again with it. False (and `error` says why)
  // when not hosting or the password cannot be one. Between service() calls,
  // on the same thread.
  bool set_join_password(const std::string& password, std::string& error);

 private:
  std::uint64_t now_ms() const;
  void say(const std::string& text) const;
  void set_message(const std::string& text, HostProblem problem);
  void finish_invite();
  void say_counts();

  HostServiceConfig config_;
  std::unique_ptr<EnetServer> server_;
  std::unique_ptr<upnp::Mapping> mapping_;
  std::unique_ptr<pcp::Mapping> pcp_;  // when UPnP did not open the port
  // The router's internet address and the port it forwards to the server
  // (UPnP: the same port; PCP / NAT-PMP: the one the router gave).
  std::optional<nat::Addr> forwarded_;
  std::unique_ptr<relay::RelayLink> link_;
  std::unique_ptr<nat::HostRendezvous> rendezvous_;
  bool stopped_ = false;
  bool port_failed_ = false;
  bool invite_shown_ = false;
  std::optional<nat::Addr> invite_where_;  // the address the invite code holds (a new password: a new code)
  std::uint64_t shown_resets_ = 0;
  std::uint64_t shown_limited_ = 0;
  std::uint64_t shown_enemies_ = 0;
  std::uint64_t enemies_at_ = 0;
  std::uint64_t stream_bytes_at_ = 0;  // session stats at the last second
  std::uint64_t stream_second_ = 0;    // when that was, ms
  mutable std::mutex status_mutex_;
  HostStatus status_;
};

// "1.2.3.4" for an IPv4 address held first dotted part highest.
std::string show_ipv4(std::uint32_t ip);
// The host's kept bans file (one lobby id of a player key, "k:" and hex, a line; comments and anything else skipped):
// read sorted, written whole. The game's Host (coop-bans.txt) and coop_server --bans-file use it.
// Row 260: what the in-process server holds, for the host's memory line every 30 s (coop_host_menu.cpp):
// "server: <n> connections, deferred <n> (<bytes> B), ... ; enet: <n> peers, out <bytes> B (largest <bytes>), ...".
std::string host_memory_line(const Session::Sizes& sizes, const EnetServer::Queues& queues);

std::vector<std::string> read_ban_file(const std::string& path);
void write_ban_file(const std::string& path, const std::vector<std::string>& bans);

}  // namespace coop::server
