#pragma once

// coop_server --relay: forwards a host's game to guests who cannot reach it
// directly (no VPN, no port forwarding, CGNAT). docs/play-online.md, "Relay
// with join codes".
//
// - The host's coop_server (--relay-via, relay_link.hpp) connects OUT to the
//   relay and gets a join code. Nothing on the host's router changes.
// - It may also hold a room name (--relay-room, kRegisterName): the name is
//   the session token's until that host stops or goes quiet, like its code.
// - A guest's Join.bat sends the code once (kLookup), or the room name
//   (kLookupName). That lets the guest's address send to that host for 30
//   minutes after its last datagram. Wrong codes and names count together.
// - The guest's game then talks plain ENet to the relay's port; the relay
//   wraps each datagram for the host's link and unwraps the answers. It never
//   reads them: the join password and the server's own checks still apply.
// - A host with a room name may list it (kListRoom, with each keepalive): its
//   host name, players, most players and protocol version, never the
//   password. Anyone may ask for the list (kListRooms, a page at a time,
//   newest first); a room leaves it when its host stops, goes quiet or
//   unlists it. One address gets 30 pages a minute, sends 30 LIST_ROOM a
//   minute and puts 6 rooms on the list in ten minutes; more are ignored.
// - The direct way (kDirect): a guest's answer code goes to the host's link
//   with a ticket; the host's kDirectReply (its address, only when the code
//   was made with the join password) goes back to that guest. One address
//   sends 20 kDirect in ten minutes (wrong rooms and codes count with the
//   lookups'); a host has at most 8 answers waiting, 10 seconds each.
// - One address has at most 4 live connections into a room on the list, and
//   opens 12 a minute into any room; more are not taken (a lookup hears
//   kFull). A private address or this PC's own is not counted.
//
// Relay is the rules without a network (tests drive it); RelayServer is the
// socket loop around it.

#include <array>
#include <compare>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <enet/enet.h>

#include "relay_wire.hpp"

namespace coop::server::relay {

// design-perma-ban-0144: the relay's source-tag secret in `path` (coop_server --relay --source-key-file), or a new one
// written there. `note`: what happened, never the key. None: it could not be written (a new one each start, as before).
std::optional<std::array<std::uint8_t, 32>> load_or_make_source_key(const std::string& path, std::string& note);

struct Endpoint {
  std::uint32_t host = 0;  // as ENet keeps it (network byte order)
  std::uint16_t port = 0;
  auto operator<=>(const Endpoint&) const = default;
};

struct Outgoing {
  Endpoint to;
  std::vector<std::uint8_t> bytes;
};

struct RelayConfig {
  std::size_t max_sessions = 64;
  std::size_t max_sessions_per_address = 2;
  std::size_t max_flows_per_session = 32;
  std::size_t max_guest_addresses = 16;
  std::string host_key;  // non-empty: hosts must give it to register
  std::uint64_t session_timeout_ms = 30'000;  // no word from the host's link
  std::uint64_t flow_idle_ms = 60'000;        // no datagram from that guest port
  std::uint64_t guest_idle_ms = 30 * 60'000;  // an address let in by a code
  // design-bot-flood-0144 A: connections from one address. A flow is live while its last datagram is younger than
  // flow_live_ms: longer than a game server's own silence limit (10 s), so a flow cannot pause to dodge the count.
  std::size_t max_listed_flows_per_address = 4;  // live ones into one room on the list
  std::uint64_t flow_live_ms = 15'000;
  std::uint32_t new_flows_per_window = 12;       // new ones into any room in new_flow_window_ms
  std::uint64_t new_flow_window_ms = 60'000;
  // design-relay-lockout-shared-address-0145: the relay judges the answer, not the ask. lookups_per_window different
  // wrong codes and room names from one address in window_ms (the same wrong one again counts once): further wrong
  // ones are answered kSlowDown, a right one still gets in. lookups_extra_per_window different wrong ones more: the
  // address is turned away (nothing looked up, right ones too) until the window ends; 0 shuts it at the first limit.
  std::uint32_t lookups_per_window = 10;
  std::uint32_t lookups_extra_per_window = 20;
  std::uint32_t registers_per_window = 6;     // new hosts from one address
  std::uint64_t window_ms = 10 * 60'000;
  // Room list pages asked from one address; LIST_PROOFS and LIST_TAGS, asked with each list: as many, counted apart.
  std::uint32_t lists_per_window = 30;
  // LIST_ROOM from one address (a host's link sends one each 5 seconds: 24 a
  // minute for the 2 hosts an address may have); more are not taken.
  // ROOM_PROOF and ROOM_TAG go with each listing: as many of each, counted apart.
  std::uint32_t listings_per_window = 30;
  std::uint64_t list_window_ms = 60'000;      // (for both)
  // Rooms put on the list from one address in window_ms, each listing that was
  // off the list counted (as registers_per_window counts new hosts): a room
  // taken off and listed again would go to the top of the list each time.
  std::uint32_t new_listings_per_window = 6;
  std::uint32_t directs_per_window = 20;      // kDirect from one address in window_ms
  std::uint64_t direct_wait_ms = 10'000;      // a passed answer code waits this long for its host's reply
  std::size_t max_directs_per_session = 8;    // answer codes waiting for one host
  std::function<void(const std::string&)> log;
  // design-perma-ban-0144: the secret the guests' source tags are made with (coop_server --source-key-file), so a tag
  // stays the same over relay restarts and a host's 30-day network ban keeps working. Unset: a new one each start.
  std::optional<std::array<std::uint8_t, 32>> source_secret;
  // Random numbers for join codes; the OS's source (os_random.hpp) when empty.
  std::function<std::uint64_t()> random;
};

// --relay-max-per-address N (test relays; the default 2 stays for public ones):
// N sessions from one address, and the per-address rate limits for new hosts, new
// listings and LIST_ROOM raised to match so N hosts can register and list at once;
// so are the guest connections from one address (N live, 3 N new ones a minute).
inline void allow_sessions_per_address(RelayConfig& c, std::size_t n) {
  c.max_sessions_per_address = n;
  if (c.max_sessions < n) c.max_sessions = n;
  const auto count = static_cast<std::uint32_t>(n);
  if (c.registers_per_window < count) c.registers_per_window = count;
  if (c.new_listings_per_window < count) c.new_listings_per_window = count;
  if (c.listings_per_window < count * 12) c.listings_per_window = count * 12;
  if (c.lists_per_window < count * 12) c.lists_per_window = count * 12;
  if (c.max_listed_flows_per_address < n) c.max_listed_flows_per_address = n;
  if (c.new_flows_per_window < count * 3) c.new_flows_per_window = count * 3;
}

struct RelayStats {
  std::uint64_t to_host = 0;    // guest datagrams forwarded
  std::uint64_t to_guest = 0;   // host datagrams forwarded
  std::uint64_t not_let_in = 0; // datagrams from addresses without a code
  std::uint64_t lookups_ok = 0;
  std::uint64_t lookups_wrong = 0;
  std::uint64_t lookups_limited = 0;
  std::uint64_t lookups_repeat = 0;          // a wrong code or room this address had asked for already in its window
  std::uint64_t lookups_ok_over_limit = 0;   // a right code or room let in while its address was over the wrong limit
  std::uint64_t lookups_full = 0;   // a right code or room whose host had max_guest_addresses guests (or max_flows_per_session flows) already
  std::uint64_t flows_full = 0;     // datagrams of a new guest flow not taken: its host had max_flows_per_session flows
  std::uint64_t flows_per_address_refused = 0;  // datagrams and lookups not taken: that address had its most connections
  std::uint64_t hosts_registered = 0;
  std::uint64_t hosts_refused = 0;
  std::uint64_t rooms_taken = 0;  // a room name another host already had
  std::uint64_t lists_answered = 0;  // room list pages sent
  std::uint64_t lists_limited = 0;   // room list asks over the limit (not answered)
  std::uint64_t proofs_kept = 0;     // kRoomProof taken for a held room
  std::uint64_t proofs_answered = 0; // kRoomProofs sent
  std::uint64_t tags_kept = 0;       // kRoomTag taken for a held room
  std::uint64_t tags_answered = 0;   // kRoomTags sent
  std::uint64_t listings_limited = 0;  // LIST_ROOM over a limit (not taken)
  std::uint64_t directs_passed = 0;    // answer codes passed to a host's link
  std::uint64_t directs_answered = 0;  // host replies passed back to the guest
  std::uint64_t directs_limited = 0;   // kDirect over a limit (not passed)
};

class Relay {
 public:
  explicit Relay(RelayConfig config);

  std::vector<Outgoing> received(Endpoint from, std::span<const std::uint8_t> bytes,
                                 std::uint64_t now_ms);
  // Drops hosts, guests and flows that went quiet. Call about once a second.
  std::vector<Outgoing> tick(std::uint64_t now_ms);

  std::size_t sessions() const { return sessions_.size(); }
  std::size_t rooms() const { return by_room_.size(); }
  // The rooms on the list now (listed by their host, with a room name).
  std::size_t listed() const;
  // The list as kListRooms pages it: newest listed first, at most kMaxListedRooms.
  std::vector<RoomEntry> room_list() const;
  std::size_t flows() const { return flows_by_guest_.size(); }
  std::size_t directs_waiting() const { return directs_.size(); }
  const RelayStats& stats() const { return stats_; }

 private:
  struct Flow {
    Endpoint guest;
    std::uint64_t last_ms = 0;
    std::uint8_t sources_sent = 0;  // kGuestSource sent with this many of its datagrams (kGuestSourceRepeats)
  };
  struct Session {
    std::uint64_t token = 0;
    std::string code;
    std::string room;  // the room name as the host gave it; empty: a join code only
    bool listed = false;             // its host lists the room (kListRoom)
    RoomEntry listing;               // what it lists (room: filled from `room`)
    std::uint64_t listed_since = 0;  // when it was first listed (newest first)
    std::optional<RoomProof> proof;  // its host's latest kRoomProof for `room` (passed on, never checked here)
    std::string tag;                 // its host's latest kRoomTag for `room` (empty: none)
    Endpoint link;
    std::uint64_t last_ms = 0;
    std::map<std::uint16_t, Flow> flows;
    std::uint16_t next_flow = 1;
    std::map<std::uint32_t, std::uint64_t> guests;  // address -> last datagram
    bool said_flows_full = false;  // the "most guest flows" line said, until a new flow comes in
  };
  struct Direct {  // an answer code passed to a host, waiting for its kDirectReply
    Endpoint guest;
    std::uint64_t token = 0;
    std::uint64_t since_ms = 0;
  };
  struct Tries {
    std::uint64_t window_start = 0;
    std::uint32_t count = 0;
    bool said = false;
  };

  void control(Endpoint from, const Message& m, std::uint64_t now_ms, std::vector<Outgoing>& out);
  // This token's session (a new one when it has none yet), at this address and
  // time; sessions_.end() when the host is refused (the refusal is in out).
  std::map<std::uint64_t, Session>::iterator open_session(Endpoint from, const Message& m, std::uint64_t now_ms,
                                                          std::vector<Outgoing>& out);
  // kLookup and kLookupName: lets the guest's address in for the session
  // (token), or says why not.
  LookupResult let_in(Endpoint from, std::optional<std::uint64_t> token, const std::string& what,
                      std::uint64_t key, std::uint64_t now_ms);
  void from_guest(Endpoint from, std::span<const std::uint8_t> bytes, std::uint64_t now_ms,
                  std::vector<Outgoing>& out);
  // design-bot-flood-0144 A: this address has its most live flows into `s` (a room on the list).
  bool most_live_flows(const Session& s, std::uint32_t address, std::uint64_t now_ms) const;
  // Counts a connection not taken for its address's limits, and says it once a window for each address.
  void refuse_flow(const Session& s, std::uint32_t address, std::uint64_t now_ms);
  void remove_session(std::map<std::uint64_t, Session>::iterator it, const char* why);
  void remove_flow(Session& s, std::uint16_t flow);
  bool over_limit(std::map<std::uint32_t, Tries>& tries, std::uint32_t address, std::uint32_t limit,
                  std::uint64_t now_ms, bool count, std::uint64_t window_ms = 0);
  // kLookup, kLookupName and kDirect: the session `m` names (its code, or its room name), and what it was in words.
  // `key`: the target as the wrong-lookup window keeps it (a hash of 'c' + code, 'r' + room key, 'n' + a bad name).
  std::optional<std::uint64_t> target(const Message& m, std::string& what, std::uint64_t& key) const;
  // kLookup, kLookupName and kDirect after target(): kOk (go on to the host's own checks; `over`: the address is over
  // lookups_per_window), kUnknown or kSlowDown. Only a wrong target opens or grows the address's window. `asked`:
  // "asked for " or "asked the direct way for " (the journal's words).
  LookupResult judge_lookup(std::uint32_t address, bool right, std::uint64_t key, const std::string& what,
                            const char* asked, std::uint64_t now_ms, bool& over);
  // kDirect: passes the answer code to the host's link, or answers the guest why not.
  void direct(Endpoint from, const Message& m, std::uint64_t now_ms, std::vector<Outgoing>& out);
  // kListRooms: the page from `start` that fits a datagram.
  Message list_page(std::uint8_t start) const;
  // kRoomProofs: the listed rooms' proofs, newest listing first, as many as fit in a datagram.
  Message proofs_page() const;
  // kRoomTags: the listed rooms' tags (rooms without one left out), newest listing first, as many as fit.
  Message tags_page() const;
  std::string new_code();
  void say(const std::string& text) const;

  RelayConfig config_;
  RelayStats stats_;
  std::map<std::uint64_t, Session> sessions_;  // by token
  std::map<std::string, std::uint64_t> by_code_;
  std::map<std::string, std::uint64_t> by_room_;  // room_key -> token
  std::map<Endpoint, std::pair<std::uint64_t, std::uint16_t>> flows_by_guest_;  // token, flow
  std::map<std::uint32_t, std::uint64_t> guest_session_;  // address -> token (last code wins)
  // design-relay-lockout-shared-address-0145: an address's wrong lookups in its window, each target once.
  struct Guesses {
    std::uint64_t window_start = 0;
    std::vector<std::uint64_t> wrong;   // the different wrong targets, in the order they came (at most the two limits)
  };
  std::map<std::uint32_t, Guesses> lookups_;
  std::map<std::uint32_t, Tries> registers_;
  std::map<std::uint32_t, Tries> lists_;
  std::map<std::uint32_t, Tries> proof_lists_, tag_lists_;  // LIST_PROOFS, LIST_TAGS (lists_per_window each)
  std::map<std::uint32_t, Tries> listings_;
  std::map<std::uint32_t, Tries> proofs_in_, tags_in_;  // ROOM_PROOF, ROOM_TAG (listings_per_window each)
  std::map<std::uint32_t, Tries> new_listings_;
  std::map<std::uint32_t, Tries> directs_by_address_;
  std::map<std::uint32_t, Tries> new_flows_, flow_refusals_;  // new_flow_window_ms each (the second: said or not)
  std::map<std::uint32_t, Direct> directs_;  // by ticket
  std::uint32_t next_ticket_ = 0;
  std::uint64_t list_order_ = 0;  // a number that goes up with each new listing (newest first)
  // kGuestSource (fix-public-kick-ban-0144): this relay's own secret, random at start, so a guest's tag is the same
  // for every host on this relay while it runs, and nobody can work an address out of a tag.
  std::array<std::uint8_t, 32> source_secret_{};
  GuestSource source_of(std::uint32_t address) const;
};

// The relay on a UDP port.
class RelayServer {
 public:
  RelayServer(std::uint16_t port, std::optional<std::uint32_t> bind, RelayConfig config);
  ~RelayServer();
  RelayServer(const RelayServer&) = delete;
  RelayServer& operator=(const RelayServer&) = delete;

  bool start();
  std::uint16_t port() const;
  // Waits up to timeout_ms for datagrams, handles every one that is ready.
  void service(std::uint32_t timeout_ms);
  const Relay& relay() const { return relay_; }

 private:
  void send(const Outgoing& out);
  std::uint64_t now_ms() const;

  std::uint16_t port_;
  std::optional<std::uint32_t> bind_;
  Relay relay_;
  ENetSocket socket_ = ENET_SOCKET_NULL;
  std::uint64_t last_tick_ms_ = 0;
  std::uint64_t start_ms_ = 0;
};

// "1.2.3.4" for an ENet host number.
std::string address_text(std::uint32_t enet_host);

}  // namespace coop::server::relay
