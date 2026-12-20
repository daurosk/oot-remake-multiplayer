#pragma once
// coop_server --join: the friend's side of an invite code (Join.bat starts it
// in its own window; docs/play-online.md). The game connects to this helper
// on 127.0.0.1; the helper sends the game's datagrams to the host from its
// own UDP socket, the one it asked a STUN server about and punched the
// routers with, so the address in the answer code is the game's.
//
// 1. Tries the host directly for a few seconds (signed probes; the host's
//    server answers them only for someone with the join password). The same
//    probes also go to this PC (127.0.0.1) and to the local network
//    (broadcast), so a host on the same PC or network is reached without the
//    router: many routers do not let a PC reach its own internet address
//    (no hairpin NAT). Whichever address the host's signed answer comes from
//    is the way the game's traffic takes.
// 2. No answer: makes an ANSWER CODE (this socket's internet address, a
//    nonce, the time, signed) for the friend to send to the host, and sends
//    signed punches to the host until the host's punches come through.
// 3. Then forwards the game's traffic both ways.

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <enet/enet.h>

#include "local_net.hpp"
#include "nat_codes.hpp"
#include "punch.hpp"
#include "stun.hpp"

namespace coop::server::nat {

struct JoinConfig {
  // From the invite code. ip 0 (the direct way through a relay, issue 261): not known yet. The helper then asks
  // STUN, makes the answer code at once (on_answer: the caller passes it to the relay) and sends nothing toward the
  // host until set_host gives its address (the host's reply). No probes to this PC or the local network then.
  Addr host;
  std::string password;            // from the invite code (signs punches)
  std::vector<Addr> stun_servers;
  std::uint16_t game_port = 27512; // the game connects to 127.0.0.1 here; 0: any
  std::uint64_t direct_ms = 3000;  // the direct try, before the answer code
  std::uint64_t punch_ms = 180'000;  // then waiting for the host this long before the help text
  bool probe = true;               // tests: false to go the punching way
  // Where else the probes go (a host on this PC or network). Empty
  // (nullopt): nearby_targets(host). An empty list: only the host.
  std::optional<std::vector<Addr>> nearby;
  // The game's own join (the title menu): the same nonce and public UDP port
  // for the same invite on this PC (coop_host_menu.h RejoinIds), so a host
  // that remembers this friend (punch.hpp remember_friends) lets a rejoin in
  // with no new answer code. Empty / 0: a random nonce, any port.
  std::optional<Nonce> nonce;
  std::uint16_t public_port = 0;
  // The one IPv4 address of this PC (host order) the helper's public socket binds to; none: all addresses. Tests:
  // 127.0.0.1, so a test never listens on the network (the Windows firewall asks about every such program).
  std::optional<std::uint32_t> bind;
  std::function<void(const std::string&)> log;
  std::function<void(const std::string&)> on_answer;  // the answer code, once
  std::function<std::uint64_t()> unix_now;            // empty: the system clock
};

enum class JoinState { kTrying, kWaitingForHost, kOpen };

class JoinHelper {
 public:
  explicit JoinHelper(JoinConfig config);
  ~JoinHelper();
  JoinHelper(const JoinHelper&) = delete;
  JoinHelper& operator=(const JoinHelper&) = delete;

  bool start(std::string& error);
  // Waits up to wait_ms for a datagram, then does what is due.
  void service(std::uint32_t wait_ms);
  void stop();
  // The host's address once known (JoinConfig::host was ip 0): probes and punches go there from now on, and to the
  // nearby list made by the constructor's own rule (design-room-direct-way-0144 fault B: a host in the same house is
  // reached on this PC or the local network when the router does not loop its own internet address back).
  void set_host(Addr host);
  // design-room-direct-way-0144 fault C: the open way went silent. From now on the game's traffic goes to the relay at
  // `relay` (the caller has asked it to let this PC in: lookup_on_relay); the game keeps its 127.0.0.1 port.
  void use_relay(Addr relay);
  bool on_relay() const { return on_relay_; }
  // How long the game's datagrams toward the host have gone with nothing back from it (0: answered, or none sent).
  std::uint64_t unanswered_ms() const;
  // Game traffic came back from the host on the open way (the client is past its connect).
  bool heard_game() const { return heard_game_; }
  bool host_known() const { return config_.host.ip != 0; }

  JoinState state() const { return state_; }
  // Row 209: still waiting for the host after punch_ms: no way through the routers was found (both strict, or a
  // provider's shared address: CGNAT). An answer code or UPnP cannot open it; a VPN network can (no_way_help).
  bool no_way() const { return helped_; }
  bool direct() const { return direct_; }
  // Where the host's server is reached: the invite's address, or the
  // nearby one (this PC, the local network) that answered first.
  Addr peer() const { return peer_; }
  bool nearby_peer() const { return !on_relay_ && peer_ != config_.host; }
  std::uint16_t game_port() const;
  std::uint16_t public_socket_port() const;
  const std::string& answer_code() const { return answer_; }
  std::optional<Addr> public_address() const { return public_; }

  struct Stats {
    std::uint64_t to_host = 0;
    std::uint64_t to_game = 0;
    std::uint64_t rejected = 0;  // punch-looking datagrams that were not the host's, signed
    std::uint64_t dropped = 0;   // from anyone else, or before the way was open
  };
  const Stats& stats() const { return stats_; }

 private:
  struct StunAsk {
    Addr server;
    StunId id{};
    bool answered = false;
    Addr mapped;
  };
  std::uint64_t now_ms() const;
  std::uint64_t unix_now() const;
  void say(const std::string& text) const;
  void send_public(Addr to, std::span<const std::uint8_t> bytes);
  void send_punch(PunchType type, Addr to);
  bool from_nearby(Addr from) const;
  void on_public(Addr from, std::span<const std::uint8_t> data);
  void on_game(Addr from, std::span<const std::uint8_t> data);
  void tick(std::uint64_t now);
  void open(bool direct, Addr peer);
  void fill_nearby();
  // " <address>" for a join by invite code; nothing for a room's join (its lines go to the game's log: no address).
  std::string where(Addr a) const;

  JoinConfig config_;
  Addr peer_;
  std::vector<Addr> nearby_;
  bool lan_ = false;                // the local-network probe is sent
  std::vector<Addr> lan_answers_;   // local addresses that answered, first first
  std::uint64_t lan_since_ = 0;
  protocol::Sha256Digest key_{};
  Nonce nonce_{};
  ENetSocket public_socket_ = ENET_SOCKET_NULL;
  ENetSocket game_socket_ = ENET_SOCKET_NULL;
  std::optional<Addr> game_;
  std::vector<StunAsk> stun_;
  int stun_tries_ = 0;
  std::optional<Addr> public_;
  bool symmetric_ = false;
  JoinState state_ = JoinState::kTrying;
  bool direct_ = false;
  bool helped_ = false;
  bool room_ = false;               // started with no host address (a room's direct way)
  bool on_relay_ = false;
  bool heard_game_ = false;
  std::uint64_t unanswered_since_ = 0;
  std::string answer_;
  std::uint64_t start_ = 0;
  std::uint64_t waiting_since_ = 0;
  std::uint64_t next_probe_ = 0;
  std::uint64_t next_punch_ = 0;
  Stats stats_;
};

// The probe's other targets for a host at `host`: 127.0.0.1, and with
// `local_network` the broadcast address 255.255.255.255 and each network's
// own (a PC with a VPN card sends 255.255.255.255 out of one card only), each
// at the invite's port and at 27510 (the server's own port when the router
// maps another one), without `host`.
std::vector<Addr> nearby_targets(Addr host, const std::vector<LocalNet>& networks = {}, bool local_network = true);

// The local-network probe carries a signature everyone there can see, from
// which a short password could be guessed offline, so it is sent only for a
// password Host.bat made (100 random bits) or one of 20 bytes or more.
inline constexpr std::size_t kLanPasswordBytes = 20;
bool lan_probe_ok(std::string_view password);

// What to do when no way works (both helpers' and the server's windows).
std::string no_way_help();

}  // namespace coop::server::nat
