#include "join_helper.hpp"

#include <algorithm>
#include <chrono>
#include <initializer_list>
#include <span>
#include <utility>

#include "bind_host.hpp"
#include "coop/protocol/messages/base.hpp"
#include "coop/protocol/os_random.hpp"
#include "local_net.hpp"
#include "nat_net.hpp"

namespace coop::server::nat {

namespace {

constexpr std::uint32_t kLoopback = 0x7F000001u;
constexpr std::uint32_t kBroadcast = 0xFFFFFFFFu;  // this network (255.255.255.255)
constexpr std::uint64_t kStunWaitMs = 3000;
// A host answering from another address on the local network waits this long
// for the invite's address or 127.0.0.1 to answer too (they win).
constexpr std::uint64_t kLanGraceMs = 300;

}  // namespace

std::string no_way_help() {
  return "No way through the routers was found. This happens when both routers change the port for every "
         "address (symmetric NAT) or a provider shares one internet address between many homes (CGNAT). "
         "What always works: a free VPN network such as Radmin VPN or Tailscale (docs/play-online.md, "
         "\"When the invite code does not work: a free VPN network\"), or the host opens UDP port 27510 in the router "
         "(\"Without a VPN: port forwarding\").";
}

std::vector<Addr> nearby_targets(Addr host, const std::vector<LocalNet>& networks, bool local_network) {
  std::vector<std::uint32_t> ips{kLoopback};
  if (local_network) {
    ips.push_back(kBroadcast);
    for (const LocalNet& net : networks) {
      if (const std::uint32_t b = broadcast_of(net)) ips.push_back(b);
    }
  }
  std::vector<Addr> out;
  for (std::uint32_t ip : ips) {
    for (std::uint16_t port : {host.port, protocol::kDefaultPort}) {
      const Addr a{ip, port};
      if (port != 0 && a != host && std::find(out.begin(), out.end(), a) == out.end()) out.push_back(a);
    }
  }
  return out;
}

bool lan_probe_ok(std::string_view password) {
  return is_made_password(password) || password.size() >= kLanPasswordBytes;
}

JoinHelper::JoinHelper(JoinConfig config) : config_(std::move(config)) {
  peer_ = config_.host;
  room_ = config_.host.ip == 0;
  fill_nearby();
  key_ = punch_key(config_.password);
  protocol::os_random(nonce_);
  if (config_.nonce) nonce_ = *config_.nonce;
  for (const Addr& server : config_.stun_servers) {
    StunAsk ask;
    ask.server = server;
    protocol::os_random(ask.id);
    stun_.push_back(ask);
  }
}

// The one rule for where else the probes go, at the start and again when set_host gives the host's address.
void JoinHelper::fill_nearby() {
  nearby_.clear();
  lan_ = false;
  if (config_.host.ip == 0) return;  // (the host is not known yet: nothing to probe near it)
  if (config_.nearby) {
    nearby_ = *config_.nearby;
  } else {
    // Everyone on the local network sees the broadcast probe, and its
    // signature lets them guess a short password offline; 127.0.0.1 stays on
    // this PC, so it is always tried.
    lan_ = lan_probe_ok(config_.password);
    nearby_ = nearby_targets(config_.host, lan_ ? local_networks() : std::vector<LocalNet>{}, lan_);
  }
  std::erase(nearby_, config_.host);
}

std::string JoinHelper::where(Addr a) const { return room_ ? std::string() : " " + show(a); }

JoinHelper::~JoinHelper() { stop(); }

void JoinHelper::stop() {
  if (public_socket_ != ENET_SOCKET_NULL) enet_socket_destroy(public_socket_);
  if (game_socket_ != ENET_SOCKET_NULL) enet_socket_destroy(game_socket_);
  public_socket_ = ENET_SOCKET_NULL;
  game_socket_ = ENET_SOCKET_NULL;
}

std::uint64_t JoinHelper::now_ms() const {
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now().time_since_epoch())
                                        .count());
}

std::uint64_t JoinHelper::unix_now() const {
  if (config_.unix_now) return config_.unix_now();
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count());
}

void JoinHelper::say(const std::string& text) const {
  if (config_.log) config_.log(text);
}

std::uint16_t JoinHelper::game_port() const {
  ENetAddress a{};
  if (game_socket_ == ENET_SOCKET_NULL || enet_socket_get_address(game_socket_, &a) != 0) return 0;
  return a.port;
}

std::uint16_t JoinHelper::public_socket_port() const {
  ENetAddress a{};
  if (public_socket_ == ENET_SOCKET_NULL || enet_socket_get_address(public_socket_, &a) != 0) return 0;
  return a.port;
}

bool JoinHelper::start(std::string& error) {
  if (config_.password.empty()) {
    error = "an invite code always has a join password; this one has none";
    return false;
  }
  public_socket_ = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
  game_socket_ = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
  if (public_socket_ == ENET_SOCKET_NULL || game_socket_ == ENET_SOCKET_NULL) {
    error = "cannot make a UDP socket";
    stop();
    return false;
  }
  bool bound = bind_socket(public_socket_, config_.bind, config_.public_port) == 0;
  if (!bound && config_.public_port != 0) {
    // That port is taken: any port (a rejoin then needs a new answer code).
    enet_socket_destroy(public_socket_);
    public_socket_ = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
    bound = public_socket_ != ENET_SOCKET_NULL && bind_socket(public_socket_, config_.bind, 0) == 0;
  }
  if (!bound) {
    error = "cannot open a UDP port for the way to the host";
    stop();
    return false;
  }
  // Only this PC's own game can reach the helper's game side.
  if (bind_socket(game_socket_, kLoopback, config_.game_port) != 0) {
    error = "UDP port " + std::to_string(config_.game_port) +
            " on 127.0.0.1 is taken (another Join.bat helper still open?)";
    stop();
    return false;
  }
  enet_socket_set_option(public_socket_, ENET_SOCKOPT_NONBLOCK, 1);
  enet_socket_set_option(game_socket_, ENET_SOCKOPT_NONBLOCK, 1);
  enet_socket_set_option(public_socket_, ENET_SOCKOPT_RCVBUF, 1 << 20);
  enet_socket_set_option(public_socket_, ENET_SOCKOPT_SNDBUF, 1 << 20);
  // The probe to the local network goes to its broadcast address.
  if (!nearby_.empty()) enet_socket_set_option(public_socket_, ENET_SOCKOPT_BROADCAST, 1);

  start_ = now_ms();
  next_probe_ = start_;
  stun_tries_ = 1;
  for (auto& ask : stun_) {
    const auto request = stun_request(ask.id);
    send_public(ask.server, request);
  }
  if (!host_known()) {
    say("asking a STUN server for this PC's internet address, for the answer code the relay passes to the host");
    return true;
  }
  say("trying the host at " + show(config_.host) + " directly" +
      (nearby_.empty() ? std::string()
       : lan_       ? std::string(" (and on this PC and your local network)")
                    : std::string(" (and on this PC; not on the local network: the join password is short, so "
                                  "the probe is not shown to everyone there)")));
  return true;
}

void JoinHelper::set_host(Addr host) {
  if (host.ip == 0 || host_known()) return;
  config_.host = host;
  peer_ = host;
  fill_nearby();
  if (!nearby_.empty() && public_socket_ != ENET_SOCKET_NULL) {
    enet_socket_set_option(public_socket_, ENET_SOCKOPT_BROADCAST, 1);  // (the local network's probe)
  }
  const std::uint64_t now = now_ms();
  next_probe_ = now;
  next_punch_ = now;
  say("the host took the answer code: trying the host" + where(host) + " directly" +
      (nearby_.empty() ? std::string()
       : lan_          ? std::string(", on this PC and on your local network")
                       : std::string(", on this PC")) +
      " and through both routers");
}

void JoinHelper::use_relay(Addr relay) {
  peer_ = relay;
  state_ = JoinState::kOpen;
  direct_ = false;
  on_relay_ = true;
  heard_game_ = false;
  unanswered_since_ = 0;
}

std::uint64_t JoinHelper::unanswered_ms() const {
  return unanswered_since_ == 0 ? 0 : now_ms() - unanswered_since_;
}

void JoinHelper::send_public(Addr to, std::span<const std::uint8_t> bytes) {
  const ENetAddress address = to_enet(to);
  ENetBuffer buffer;
  buffer.data = const_cast<std::uint8_t*>(bytes.data());
  buffer.dataLength = bytes.size();
  enet_socket_send(public_socket_, &address, &buffer, 1);
}

void JoinHelper::send_punch(PunchType type, Addr to) {
  Punch p;
  p.type = type;
  p.nonce = nonce_;
  p.time = unix_now();
  p.from = public_.value_or(Addr{});
  p.to = to;
  const auto bytes = encode_punch(p, key_);
  send_public(to, bytes);
}

// A host on this PC or the local network: it answers from 127.0.0.1 or from
// its own private address (the broadcast probe reached it).
bool JoinHelper::from_nearby(Addr from) const {
  return !nearby_.empty() && from.port != 0 && (from.ip == kLoopback || !is_public(from.ip));
}

void JoinHelper::open(bool direct, Addr peer) {
  state_ = JoinState::kOpen;
  direct_ = direct;
  peer_ = peer;
  if (direct && peer_ != config_.host) {
    say(std::string("the host's server answered from ") + (peer_.ip == kLoopback ? "this PC" : "your local network") +
        (room_ ? std::string() : " (" + show(peer_) + ")") + ", so the game goes there without the router. The game connects now; keep this "
        "window open while you play.");
  } else if (direct) {
    say("the host's server answered directly (their router lets the game in). The game connects now; "
        "keep this window open while you play.");
  } else {
    // The host's punch got here first, so our earlier punches (sent before the host
    // pasted the answer code) were not counted there: one more tells the host's window
    // the friend got through. Signed like every punch; the host answers it at most with
    // a punch toward the answer code's address, which we no longer act on.
    send_punch(PunchType::kGuestPunch, peer_);
    say("the way through both routers is open. The game connects now; keep this window open while you play.");
  }
}

void JoinHelper::on_public(Addr from, std::span<const std::uint8_t> data) {
  for (auto& ask : stun_) {
    if (ask.server != from) continue;
    const StunAnswer answer = read_stun(data, ask.id);
    if (answer.result == StunResult::kOk && !ask.answered) {
      ask.answered = true;
      ask.mapped = answer.mapped;
      if (!public_) {
        public_ = answer.mapped;
      } else if (*public_ != answer.mapped) {
        symmetric_ = true;
      }
    } else {
      ++stats_.dropped;
    }
    return;
  }
  // Before the way is open the host may answer from a nearby address too;
  // after it, only the address that answered counts.
  const bool from_host = from == peer_ || (state_ != JoinState::kOpen && from_nearby(from));
  if (!from_host) {
    ++stats_.dropped;
    return;
  }
  if (from == peer_) unanswered_since_ = 0;  // (the far end is alive)
  if (looks_like_punch(data)) {
    const PunchRead read = read_punch(data, key_, unix_now());
    const bool ours = read.check == PunchCheck::kOk && read.punch.nonce == nonce_ &&
                      (read.punch.type == PunchType::kProbeAck || read.punch.type == PunchType::kHostPunch);
    if (!ours) {
      ++stats_.rejected;
      return;
    }
    if (state_ == JoinState::kOpen) return;
    // The invite's address and this PC open at once. Another local address
    // waits a moment (kLanGraceMs), so a device on the network that replays
    // the host's answer cannot take the way before the host itself answers.
    if (from == config_.host || from.ip == kLoopback) {
      open(read.punch.type == PunchType::kProbeAck, from);
    } else if (read.punch.type == PunchType::kProbeAck) {
      if (std::find(lan_answers_.begin(), lan_answers_.end(), from) == lan_answers_.end()) {
        lan_answers_.push_back(from);
        say("the host's server answered on your local network" + (room_ ? std::string() : " from " + show(from)) +
            (lan_answers_.size() > 1 ? std::string(" (an address that answered earlier is used)")
                                     : std::string()));
        if (lan_answers_.size() == 1) lan_since_ = now_ms();
      }
    }
    return;
  }
  if (state_ != JoinState::kOpen || !game_) {
    ++stats_.dropped;
    return;
  }
  heard_game_ = true;
  const ENetAddress to = to_enet(*game_);
  ENetBuffer buffer;
  buffer.data = const_cast<std::uint8_t*>(data.data());
  buffer.dataLength = data.size();
  enet_socket_send(game_socket_, &to, &buffer, 1);
  ++stats_.to_game;
}

void JoinHelper::on_game(Addr from, std::span<const std::uint8_t> data) {
  if (from.ip != kLoopback) {
    ++stats_.dropped;
    return;
  }
  game_ = from;  // a restarted game gets a new port: follow it
  if (state_ != JoinState::kOpen) {
    ++stats_.dropped;  // ENet sends its connect again by itself
    return;
  }
  send_public(peer_, data);
  ++stats_.to_host;
  if (unanswered_since_ == 0) unanswered_since_ = now_ms();
}

void JoinHelper::tick(std::uint64_t now) {
  if (state_ == JoinState::kOpen) return;
  if (!lan_answers_.empty() && now - lan_since_ >= kLanGraceMs) {
    open(true, lan_answers_.front());
    return;
  }
  const std::uint64_t elapsed = now - start_;
  // STUN: two more tries for the servers that did not answer.
  if ((stun_tries_ == 1 && elapsed >= 700) || (stun_tries_ == 2 && elapsed >= 1600)) {
    ++stun_tries_;
    for (auto& ask : stun_) {
      if (!ask.answered) send_public(ask.server, stun_request(ask.id));
    }
  }
  if (config_.probe && host_known() && now >= next_probe_) {
    send_punch(PunchType::kProbe, config_.host);
    for (const Addr& to : nearby_) send_punch(PunchType::kProbe, to);
    next_probe_ = now + (state_ == JoinState::kTrying ? 500 : 1000);
  }
  const bool stun_done =
      elapsed >= kStunWaitMs || std::all_of(stun_.begin(), stun_.end(), [](const StunAsk& a) { return a.answered; });
  if (state_ == JoinState::kTrying && elapsed >= config_.direct_ms && stun_done) {
    state_ = JoinState::kWaitingForHost;
    waiting_since_ = now;
    next_punch_ = now;
    if (public_) {
      Answer a;
      a.guest = *public_;
      a.nonce = nonce_;
      a.time = static_cast<std::uint32_t>(unix_now());
      answer_ = make_answer(a, config_.password);
      if (!host_known()) {
        say("answer code made: the relay passes it to the host (it is not shown or logged)");
        if (config_.on_answer) config_.on_answer(answer_);
        return;
      }
      say("the host's server did not answer directly: their router keeps it closed.");
      say("Send this ANSWER CODE to the host. The host pastes it into their server window and presses Enter:");
      say("answer code: " + answer_);
      if (symmetric_) {
        say("note: your router changes the port for every address (symmetric NAT), so this may not work; "
            "if it does not, see the help that shows in 3 minutes.");
      }
      say("waiting for the host (keep this window open)...");
      if (config_.on_answer) config_.on_answer(answer_);
    } else if (!host_known()) {
      say("no STUN server answered (a firewall may block UDP), so there is no answer code: no direct way");
    } else {
      say("the host's server did not answer directly, and no STUN server answered, so there is no answer code "
          "to send (a firewall may block UDP). Still trying the direct way.");
    }
  }
  if (state_ == JoinState::kWaitingForHost) {
    if (public_ && host_known() && now >= next_punch_) {
      send_punch(PunchType::kGuestPunch, config_.host);
      next_punch_ = now + 250;
    }
    if (!helped_ && now - waiting_since_ >= config_.punch_ms) {
      helped_ = true;
      say(no_way_help());
      say("(This window keeps trying; it says when the way opens.)");
    }
  }
}

void JoinHelper::service(std::uint32_t wait_ms) {
  if (public_socket_ == ENET_SOCKET_NULL) return;
  ENetSocketSet set;
  ENET_SOCKETSET_EMPTY(set);
  ENET_SOCKETSET_ADD(set, public_socket_);
  ENET_SOCKETSET_ADD(set, game_socket_);
  const ENetSocket highest = public_socket_ > game_socket_ ? public_socket_ : game_socket_;
  enet_socketset_select(highest, &set, nullptr, wait_ms);

  std::uint8_t data[4096];
  for (int round = 0; round < 256; ++round) {
    bool any = false;
    for (ENetSocket s : {public_socket_, game_socket_}) {
      ENetAddress from{};
      ENetBuffer buffer;
      buffer.data = data;
      buffer.dataLength = sizeof data;
      const int got = enet_socket_receive(s, &from, &buffer, 1);
      if (got <= 0) continue;
      any = true;
      const std::span<const std::uint8_t> bytes(data, static_cast<std::size_t>(got));
      if (s == public_socket_) {
        on_public(from_enet(from), bytes);
      } else {
        on_game(from_enet(from), bytes);
      }
    }
    if (!any) break;
  }
  tick(now_ms());
}

}  // namespace coop::server::nat
