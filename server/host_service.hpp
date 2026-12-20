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

#include "ban_list.hpp"
#include "coop/protocol/official_mark.hpp"
#include "enet_server.hpp"
#include "player_id.hpp"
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
  // A public game holds each new player for the host's answer (SessionConfig::approve_joins is set on by start()):
  // the room is on the relay's open list and its password is public, so without it a stranger is in with no host step.
  // true: the host chose to let them in at once (coop_server --open-joins, HosCoopHostOptions::open_joins). A
  // dedicated session (no host to answer, docs/official-game.md) is never held.
  bool public_open_joins = false;
  // A public game's SessionConfig::max_guest_seats: one split-screen player besides each guest's own.
  static constexpr std::uint8_t kPublicGuestSeats = 1;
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
  // The host's Steam helper's "PEER <n> in <port> <member>" / "out" (Session::set_steam_member; member 0 forgets).
  // Between service() calls, on the same thread.
  void set_steam_member(std::uint16_t port, std::uint64_t member);
  // Steam ways (design-direct-connection-0144): the host helper's "ME" (Session::set_steam_host; 0: the helper is
  // gone), and the EXPECT / FORGET lines its helper must be told (Session::take_steam_orders). Between service()
  // calls, on the same thread.
  void set_steam_host(std::uint64_t member);
  std::vector<Session::SteamOrder> take_steam_orders();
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
  std::uint64_t shown_refused_ = 0;  // messages ENet refused, as last said (refused_sends_line)
  std::uint64_t refused_at_ = 0;
  std::uint64_t stream_bytes_at_ = 0;  // session stats at the last second
  std::uint64_t stream_second_ = 0;    // when that was, ms
  mutable std::mutex status_mutex_;
  HostStatus status_;
};

// "1.2.3.4" for an IPv4 address held first dotted part highest.
std::string show_ipv4(std::uint32_t ip);
// Row 260: what the in-process server holds, for the host's memory line every 30 s (coop_host_menu.cpp):
// "server: <n> connections, deferred <n> (<bytes> B), ... ; enet: <n> peers, out <bytes> B (largest <bytes>), ...".
std::string host_memory_line(const Session::Sizes& sizes, const EnetServer::Queues& queues);
// The messages ENet refused (EnetServer::refused_sends), the most refused types first, at most "most" of them:
// "messages the server could not send: reliable 1, unreliable 2 (PLAYER_SAMPLE 2, FLAG_STATE 1); players dropped to
// rejoin 1" (fix-net-silent-drops-0143). A problem line (problem-report.ps1: "could not").
std::string refused_sends_line(const EnetServer::RefusedSends& refused, std::size_t most = 4);

// design-perma-ban-0144: the host's kept bans, beside the old bans file (the game's Host: coop-bans.txt beside coop.ini;
// coop_server --bans-file: the official game's bans.txt): coop-host-key.txt (the host's id, made once) and
// coop-banlist.txt (the list). The old file is read ONCE, when there is no coop-banlist.txt yet (each "k:" key becomes
// an earlier ban by its hk), and then left alone, so an older release still finds its bans. `note`: what happened,
// never an id. An empty old_bans_file: a key and list for this run only.
struct KeptBans {
  std::shared_ptr<const HostIdentity> identity;
  std::shared_ptr<BanList> list;
  std::string list_path;
  std::uint64_t written = 0;   // the list's version() last written
  std::uint64_t failed = 0;    // the version a write failed for (read-only file, full disk): tried again once it changes
  std::string note;
  // Phase 2: coop-known.txt beside it (the players this host knows: SessionConfig::known_players); made "since" today
  // when there is none (no older file tells who the host played with).
  std::shared_ptr<KnownPlayers> known;
  std::string known_path;
  std::uint64_t known_written = 0;
  std::uint64_t known_failed = 0;   // (as failed, for coop-known.txt)
};
KeptBans open_kept_bans(const std::string& old_bans_file, std::int32_t today);
// Writes the list (and the known players) when it changed since the last write (KeptBans::written, known_written).
void save_kept_bans(KeptBans& bans);
// The known players alone (save_kept_bans does it too): when they changed since the last write.
void save_known_players(KeptBans& bans);
// The old file's raw keys ("k:" and 32 hex digits a line), for the one-time read.
std::vector<protocol::PlayerKey> read_old_ban_keys(const std::string& path);
// Today in days since 1970, UTC.
std::int32_t today_utc();

}  // namespace coop::server
