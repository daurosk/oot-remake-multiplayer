// HostService: coop_server's hosting loop as an object (host_service.hpp).
// The lines it says are the ones coop_server always printed.
#include "host_service.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <filesystem>
#include <fstream>
#include <span>
#include <sstream>
#include <utility>

#include "coop/protocol/join_password.hpp"
#include "coop/protocol/messages.hpp"
#include "coop/protocol/mod_world.hpp"
#include "coop/protocol/difficulty.hpp"
#include "join_helper.hpp"
#include "options.hpp"
#include "nat_net.hpp"
#include "pcp.hpp"
#include "punch.hpp"
#include "relay_link.hpp"
#include "relay_wire.hpp"
#include "upnp.hpp"

namespace coop::server {

namespace {

std::uint64_t steady_ms() {
  return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                        std::chrono::steady_clock::now().time_since_epoch())
                                        .count());
}

std::string count(std::uint64_t v) { return std::to_string(static_cast<unsigned long long>(v)); }

}  // namespace

std::string show_ipv4(std::uint32_t ip) {
  return std::to_string(ip >> 24) + "." + std::to_string((ip >> 16) & 255u) + "." +
         std::to_string((ip >> 8) & 255u) + "." + std::to_string(ip & 255u);
}

HostService::HostService(HostServiceConfig config) : config_(std::move(config)) {}

HostService::~HostService() { stop(); }

std::uint64_t HostService::now_ms() const { return config_.now_ms ? config_.now_ms() : steady_ms(); }

void HostService::say(const std::string& text) const {
  if (config_.log) config_.log(text);
}

void HostService::set_message(const std::string& text, HostProblem problem) {
  std::lock_guard lock(status_mutex_);
  status_.message = text;
  status_.problem = problem;
}

HostStatus HostService::status() const {
  std::lock_guard lock(status_mutex_);
  HostStatus out = status_;
  return out;
}

std::uint16_t HostService::port() const { return server_ ? server_->port() : 0; }

const Session* HostService::session() const { return server_ ? &server_->session() : nullptr; }

std::string HostService::admin(const std::string& line) {
  if (!server_ || stopped_) return "not hosting";
  return server_->admin(line);
}

std::string host_memory_line(const Session::Sizes& s, const EnetServer::Queues& q) {
  const auto n = [](std::uint64_t v) { return std::to_string(v); };
  return "server: " + n(s.connections) + " connections, deferred " + n(s.deferred) + " (" + n(s.deferred_bytes) +
         " B), objects " + n(s.objects) + " (listed " + n(s.present) + "), flags " + n(s.flags) + ", dead " +
         n(s.dead) + ", grass " + n(s.grass) + ", world " + n(s.world_entries) + " in " + n(s.world_scenes) +
         " scenes, actions " + n(s.actions) + "; enet: " + n(q.peers) + " peers, out " + n(q.outgoing_bytes) +
         " B (largest " + n(q.largest_outgoing) + "), in " + n(q.waiting_bytes) + " B, unreliable not queued " +
         n(q.unreliable_skipped) + ", dropped for backlog " + n(q.backlog_drops);
}

std::string refused_sends_line(const EnetServer::RefusedSends& refused, std::size_t most) {
  std::vector<std::pair<std::uint64_t, std::uint16_t>> all;
  for (const auto& [type, n] : refused.by_type) all.push_back({n, type});
  std::stable_sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
  std::string by;
  for (std::size_t i = 0; i < all.size() && i < most; ++i) {
    by += (by.empty() ? "" : ", ") + coop::protocol::type_name(all[i].second) + " " + std::to_string(all[i].first);
  }
  return "messages the server could not send: reliable " + std::to_string(refused.reliable) + ", unreliable " +
         std::to_string(refused.unreliable) + (by.empty() ? "" : " (" + by + ")") + "; players dropped to rejoin " +
         std::to_string(refused.drops);
}

std::string HostService::memory_line() const {
  if (!server_ || stopped_) return {};
  return host_memory_line(server_->session().sizes(), server_->queues());
}

std::vector<protocol::PlayerKey> read_old_ban_keys(const std::string& path) {
  std::vector<protocol::PlayerKey> out;
  if (path.empty()) return out;
  std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())));
  std::string line;
  while (std::getline(in, line) && out.size() < kMaxBanLines) {
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (line.size() != 2 + 32 || line.rfind("k:", 0) != 0 ||
        line.find_first_not_of("0123456789abcdef", 2) != std::string::npos) {
      continue;
    }
    protocol::PlayerKey key{};
    for (std::size_t i = 0; i < key.size(); ++i) {
      key[i] = static_cast<std::uint8_t>(std::stoi(line.substr(2 + 2 * i, 2), nullptr, 16));
    }
    if (std::find(out.begin(), out.end(), key) == out.end()) out.push_back(key);
  }
  return out;
}

std::int32_t today_utc() {
  using namespace std::chrono;
  return static_cast<std::int32_t>(duration_cast<hours>(system_clock::now().time_since_epoch()).count() / 24);
}

KeptBans open_kept_bans(const std::string& old_bans_file, std::int32_t today) {
  KeptBans out;
  if (old_bans_file.empty()) {
    out.identity = HostIdentity::fresh();
    out.list = std::make_shared<BanList>();
    out.known = std::make_shared<KnownPlayers>(KnownPlayers::fresh(today));
    out.known_written = out.known->version();
    return out;
  }
  const std::filesystem::path old_file(std::u8string(old_bans_file.begin(), old_bans_file.end()));
  const std::filesystem::path dir = old_file.parent_path();
  const auto utf8 = [](const std::filesystem::path& p) {
    const std::u8string s = p.u8string();
    return std::string(s.begin(), s.end());
  };
  std::string key_note;
  out.identity = HostIdentity::load_or_make(utf8(dir / "coop-host-key.txt"), key_note);
  out.list_path = utf8(dir / "coop-banlist.txt");
  std::error_code ec;
  if (std::filesystem::is_regular_file(dir / "coop-banlist.txt", ec)) {
    std::ifstream in(dir / "coop-banlist.txt", std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    out.list = std::make_shared<BanList>(BanList::parse(text.str()));
    out.written = out.list->version();
  } else {
    out.list = std::make_shared<BanList>(BanList::parse(
        "# The players this host banned (design-perma-ban-0144). Each ban keeps every id seen of that player, hashed\n"
        "# for this host only, so a new name, key or copy of the kit does not get them back in. Delete a line to undo\n"
        "# it; /bans and /unban N do the same.\n"));
    std::size_t taken = 0;
    for (const protocol::PlayerKey& key : read_old_ban_keys(old_bans_file)) {   // (read once; the old file stays)
      if (out.list->add_old_ban(protocol::id_hex(protocol::old_key_hk(out.identity->public_key(), key)), today) != 0) {
        ++taken;
      }
    }
    if (taken != 0) out.note = std::to_string(taken) + " earlier ban(s) taken into the ban list";
  }
  if (!key_note.empty()) out.note += (out.note.empty() ? "" : "; ") + key_note;
  if (out.list->expire(today)) out.written = 0;
  // Phase 2: the players this host knows. None yet (the first hosting after the update): a fresh one "since" today.
  out.known_path = utf8(dir / "coop-known.txt");
  if (std::filesystem::is_regular_file(dir / "coop-known.txt", ec)) {
    // (at most kMaxKnownFileBytes is read: a huge or damaged file cannot fill the memory; kMaxKnownLines fit well in it)
    std::ifstream in(dir / "coop-known.txt", std::ios::binary);
    std::string text(kMaxKnownFileBytes, '\0');
    in.read(text.data(), static_cast<std::streamsize>(text.size()));
    text.resize(static_cast<std::size_t>(std::max<std::streamsize>(in.gcount(), 0)));
    out.known = std::make_shared<KnownPlayers>(KnownPlayers::parse(text));
    out.known_written = out.known->version();
  } else {
    out.known = std::make_shared<KnownPlayers>(KnownPlayers::fresh(today));   // (written at the first save)
  }
  return out;
}

void save_kept_bans(KeptBans& bans) {
  save_known_players(bans);
  if (bans.list_path.empty() || !bans.list || bans.list->version() == bans.written ||
      bans.list->version() == bans.failed) {
    return;   // (no change, or this version could not be written: not again every tick)
  }
  const std::filesystem::path path(std::u8string(bans.list_path.begin(), bans.list_path.end()));
  const std::filesystem::path temp = path.string() + ".new";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << bans.list->text();
    if (!out.good()) {
      bans.failed = bans.list->version();
      return;
    }
  }
  std::error_code ec;
  std::filesystem::rename(temp, path, ec);
  if (!ec) {
    bans.written = bans.list->version();
  } else {
    bans.failed = bans.list->version();
    std::filesystem::remove(temp, ec);
  }
}

void save_known_players(KeptBans& bans) {
  if (bans.known_path.empty() || !bans.known || bans.known->version() == bans.known_written ||
      bans.known->version() == bans.known_failed) {
    return;   // (no change, or this version could not be written: not again every tick)
  }
  const std::filesystem::path path(std::u8string(bans.known_path.begin(), bans.known_path.end()));
  const std::filesystem::path temp = path.string() + ".new";
  {
    std::ofstream out(temp, std::ios::binary | std::ios::trunc);
    out << bans.known->text();
    if (!out.good()) {
      bans.known_failed = bans.known->version();
      return;
    }
  }
  std::error_code ec;
  std::filesystem::rename(temp, path, ec);
  if (!ec) {
    bans.known_written = bans.known->version();
  } else {
    bans.known_failed = bans.known->version();
    std::filesystem::remove(temp, ec);
  }
}

void HostService::set_ngplus(std::uint8_t level) {
  if (server_) server_->session().set_ngplus(level);
}

void HostService::set_steam_member(std::uint16_t port, std::uint64_t member) {
  if (server_) server_->session().set_steam_member(port, member);
}

void HostService::set_steam_host(std::uint64_t member) {
  if (server_) server_->session().set_steam_host(member);
}

std::vector<Session::SteamOrder> HostService::take_steam_orders() {
  if (!server_) return {};
  return server_->session().take_steam_orders();
}

bool HostService::set_join_password(const std::string& password, std::string& error) {
  if (!server_ || stopped_) {
    error = "not hosting";
    return false;
  }
  if (config_.public_game) {
    error = "a public game has no password to change; host a private game to use one";
    return false;
  }
  if (password.empty()) {
    error = "a join password is needed: every session has one";
    return false;
  }
  if (protocol::is_public_join_password(password)) {
    error = "that join password is kept for public games; choose another one";
    return false;
  }
  if (const char* why = host_password_problem(password)) {
    error = std::string("the join password is ") + why;
    return false;
  }
  if (password.find(' ') != std::string::npos) {   // (the invite code cannot hold one, as at the start)
    error = "the join password has a space; use one without";
    return false;
  }
  config_.session.join_password = password;
  server_->session().set_join_password(password);
  if (rendezvous_) rendezvous_->set_password(password);
  std::optional<std::string> code;
  if (invite_where_) code = nat::make_invite(nat::Invite{*invite_where_, password});
  if (code) {
    std::lock_guard lock(status_mutex_);
    status_.invite = *code;
  }
  say(std::string("the join password changed: players who join from now on need the new one; players already in stay "
                  "in") + (code ? " (the invite code is a new one too)" : ""));
  return true;
}

bool HostService::start(std::string& error) {
  auto fail = [&](const std::string& why, HostProblem problem) {
    error = why;
    std::lock_guard lock(status_mutex_);
    status_.state = HostState::kFailed;
    status_.message = why;
    status_.problem = problem;
    return false;
  };
  if (server_) return fail("the session is already running", HostProblem::kNone);
  if (config_.public_game) {
    if (config_.relay_via.empty() || config_.relay_room.empty()) {
      return fail("a public game needs the game list's server (Relay) and a room name", HostProblem::kRelay);
    }
    config_.session.join_password = protocol::public_join_password(config_.relay_room);
    if (config_.relay_list.empty()) config_.relay_list = config_.relay_room;
    // Relay only (HostServiceConfig::public_game): nothing that shows or opens the host's address.
    config_.upnp = false;
    config_.invite = false;
    config_.session.same_network_open = false;
    config_.session.public_game = true;  // (keyless joins refused, kicks held: fix-public-kick-ban-0144)
    // design-mods-match-host-0144: a public game lets in only players whose mods match the host's after their grace.
    config_.session.mods_gate = true;
    config_.bind = 0x7F000001u;
    if (!config_.session.dedicated && !config_.public_open_joins) config_.session.approve_joins = true;
    // (a stranger's game adds one split-screen seat at most, so it cannot fill the room: SessionConfig::max_guest_seats)
    config_.session.max_guest_seats = HostServiceConfig::kPublicGuestSeats;
  } else if (protocol::is_public_join_password(config_.session.join_password)) {
    return fail("that join password is kept for public games; choose another one", HostProblem::kNoPassword);
  }
  // The same network without the password only while the game is reachable from this network alone (audit B4): a
  // router forward, an invite code or a relay brings players from the internet, and a tunnel, a VPN or a router that
  // rewrites a forwarded port's source hands them in from a private address, where the same-network key is public.
  const bool online = config_.upnp || config_.invite || !config_.relay_via.empty();
  const bool same_network_closed = config_.session.same_network_open && online;
  if (same_network_closed) config_.session.same_network_open = false;
  if (config_.session.join_password.empty()) {
    return fail("a join password is needed: every session has one, and it also encrypts the traffic",
                HostProblem::kNoPassword);
  }
  if (!config_.session.log) config_.session.log = config_.log;

  const std::uint16_t tries = config_.port_tries == 0 ? 1 : config_.port_tries;
  for (std::uint16_t i = 0; i < tries && !server_; ++i) {
    ServerOptions options;
    // Port 0 (any free one) is tried once.
    options.port = config_.port == 0 ? 0 : static_cast<std::uint16_t>(config_.port + i);
    options.max_connections = config_.max_connections;
    options.bind = config_.bind;
    options.session = config_.session;
    options.test_delay = config_.test_delay;
    auto server = std::make_unique<EnetServer>(std::move(options));
    if (server->start()) server_ = std::move(server);
    if (config_.port == 0) break;
  }
  if (!server_) {
    std::string why = "cannot listen on port " + std::to_string(config_.port);
    if (tries > 1) why += " or the " + std::to_string(tries - 1) + " after it";
    why += ": another program has it (is a co-op server window open already?)";
    port_failed_ = true;
    return fail(why, HostProblem::kPortTaken);
  }
  {
    std::lock_guard lock(status_mutex_);
    status_.state = HostState::kHosting;
    status_.port = server_->port();
    status_.message.clear();
  }

  // On every network adapter (a VPN's too) unless bind, with VPN-safe
  // datagrams (issue 143).
  const std::string where = config_.bind ? "only " + show_ipv4(*config_.bind) : "all network adapters";
  say("listening on port " + std::to_string(server_->port()) + " (" + where + ", datagrams of " +
      std::to_string(coop::protocol::kDatagramBytes) + " bytes)");
  if (config_.public_game) {
    say("public game: anyone with the room name can join without a password, only through the relay; the traffic "
        "is encrypted");
  } else {
    say("players must give the join password to join; the traffic is encrypted");
  }
  if (config_.session.pvp) say("PvP is on: players can hurt each other");
  if (config_.session.approve_joins) say("each new player waits until the host lets them in (/allow or /deny)");
  if (config_.session.same_network_open) {
    say("players from a private address (this network) join without the join password");
  } else if (same_network_closed) {
    say("players on this network need the join password too: this game is also open online, and a tunnel, a VPN or "
        "a forwarded port on this network can let others in without the password");
  }
  if (!config_.session.allowed.empty()) {
    say("only the " + std::to_string(config_.session.allowed.size()) +
        " address range(s) given with --allow may connect");
  }

  if (config_.upnp) {
    upnp::Config c;
    c.internal_port = server_->port();
    c.external_port = server_->port();
    c.bind = config_.helper_bind;
    c.log = config_.log;
    mapping_ = std::make_unique<upnp::Mapping>(c);
    bool taken = false;   // (UPnP error 718: an old forward of this port; PCP / NAT-PMP cannot help either)
    if (mapping_->open()) {
      if (const auto ip = upnp::parse_ipv4(mapping_->external_address())) forwarded_ = nat::Addr{*ip, server_->port()};
    } else {
      taken = mapping_->failure() == upnp::Failure::kPortTaken;
      mapping_.reset();
      // Routers without UPnP (or with it off) often take PCP or NAT-PMP.
      pcp::Config p;
      p.internal_port = server_->port();
      p.external_port = server_->port();
      p.bind = config_.helper_bind;
      for (const nat::Addr& at : config_.pcp_routers) p.routers.push_back({at, 0x7F000001u});
      p.log = [this](const std::string& text) { say("router forward: " + text); };
      say("router forward: UPnP did not open the port; asking the router with PCP / NAT-PMP");
      pcp_ = std::make_unique<pcp::Mapping>(p);
      if (pcp_->open()) {
        if (pcp_->external().ip) forwarded_ = pcp_->external();
      } else {
        pcp_.reset();
      }
    }
    if (!mapping_ && !pcp_ && taken) {
      set_message("the router did not open the port: it already forwards it to another device (or to an old address "
                  "of this PC)",
                  HostProblem::kUpnpPortTaken);
    } else if (!mapping_ && !pcp_) {
      set_message("the router did not open the port (UPnP, PCP and NAT-PMP are off on it, or it said no)",
                  HostProblem::kUpnp);
    } else {
      std::lock_guard lock(status_mutex_);
      status_.upnp_open = true;
      if (forwarded_) status_.external = show_ipv4(forwarded_->ip);
    }
  }

  if (!config_.relay_via.empty()) {
    relay::RelayLinkConfig c;
    c.bind = config_.helper_bind;
    if (!relay::parse_relay_address(config_.relay_via, c.relay_host, c.relay_port)) {
      say("relay: '" + config_.relay_via + "' is not a relay address (name or IPv4, optional :port)");
      set_message("'" + config_.relay_via + "' is not a relay address", HostProblem::kRelay);
    } else {
      c.server_port = server_->port();
      c.key = config_.relay_key;
      c.room = config_.relay_room;
      if (!config_.relay_list.empty() && !config_.relay_room.empty()) {
        const std::string host = relay::listing_name(config_.relay_list);
        c.listing = [this, host]() -> std::optional<relay::RoomEntry> {
          relay::RoomEntry e;
          e.host = host;
          const Session& session = server_->session();
          e.players = static_cast<std::uint8_t>(std::min<std::size_t>(session.player_count(), 255));
          e.max_players = config_.session.max_players;
          // (the lobby's difficulty in the version's bits 8 to 10, protocol/difficulty.hpp: the list shows it, and it
          // follows the host's changes, each listing round as the players)
          e.version = protocol::with_listed_difficulty(
              config_.public_game ? protocol::public_listing_version() : protocol::kProtocolVersion,
              session.difficulty_choice());
          return e;
        };
        static_assert(coop::protocol::kMaxWorldTagBytes == relay::kMaxRoomTagBytes);
        c.tag = [this]() { return server_->session().world_tag(); };
        if (config_.public_game && config_.official_key) {
          const protocol::OfficialSeed key = *config_.official_key;
          const std::string signed_relay = config_.official_relay;
          c.proof = [key, signed_relay](const std::string& room,
                                        const relay::RoomEntry& listed) -> std::optional<relay::RoomProof> {
            const protocol::OfficialProof p =
                protocol::official_sign(key, signed_relay, room, listed.version, protocol::official_now_s());
            relay::RoomProof out;
            out.time_s = p.time_s;
            out.signature = p.signature;
            return out;
          };
        }
      }
      c.log = [this](const std::string& text) { say("relay: " + text); };
      // The direct way (issue 261): a guest's answer code through the relay, as if the host pasted it. Only with an
      // invite code (a public game has none: nobody learns this PC's address), and only a code made with the join
      // password gets the address back (add_answer checks its signature; then the punches start).
      if (config_.invite) {
        // design-room-direct-way-0144: the room shows before the STUN round ends (up to 3 s); an ask in that time
        // waits for this PC's address (the link asks again each round, at most 5 s) instead of being refused.
        c.direct = [this](const std::string& answer, std::uint64_t waited_ms, bool last) -> relay::DirectOutcome {
          using Is = relay::DirectOutcome::Is;
          if (!rendezvous_ || stopped_) return {};
          if (!invite_shown_ && !last) return {Is::kWait, {}};
          if (!invite_where_) {
            say("direct way: no, no internet address here");
            return {};
          }
          const nat::CodeError e = rendezvous_->add_answer(answer, now_ms(), nat::HostRendezvous::From::kRoom);
          if (e != nat::CodeError::kOk) {
            say("direct way: no, " + nat::explain_direct(e));
            return {};
          }
          say("direct way: guest let through, after " + std::to_string(waited_ms) + " ms");
          return {Is::kTaken, relay::DirectAddress{invite_where_->ip, invite_where_->port}};
        };
      }
      const std::string relay_text = config_.relay_via;
      c.on_room = [this, relay_text](const std::string& room) {
        say("relay: room \"" + room + "\" is yours. Friends join with " + room + "@" + relay_text);
        std::lock_guard lock(status_mutex_);
        status_.relay_room = room + "@" + relay_text;
      };
      c.on_code = [this, relay_text](const std::string& code) {
        const std::string shown = relay::show_code(code);
        say("relay: join code " + shown + ". Give your friends " + shown + "@" + relay_text +
            " (Join.bat takes it as the server address)");
        std::lock_guard lock(status_mutex_);
        status_.relay_code = shown + "@" + relay_text;
      };
      link_ = std::make_unique<relay::RelayLink>(c);
      std::string why;
      if (!link_->start(why)) {
        say("relay: " + why);
        set_message("relay: " + why, HostProblem::kRelay);
        link_.reset();
      } else {
        // fix-public-kick-ban-0144: each relayed guest's source tag, by the local port its flow sends from.
        server_->session().set_relay_source([this](std::uint16_t port) -> std::optional<relay::GuestSource> {
          return link_ ? link_->source_of_port(port) : std::nullopt;
        });
        say("relay: asking " + config_.relay_via + " for a join code" +
            (config_.relay_room.empty() ? std::string() : " and room \"" + config_.relay_room + "\"") +
            (c.listing ? std::string(", listed on its room list") : std::string()));
      }
    }
  }

  // Invite code (punch.hpp): STUN from the game port, then the code, then
  // answer codes.
  if (config_.invite) {
    nat::HostConfig c;
    c.password = config_.session.join_password;
    c.stun_servers = config_.stun_servers;
    c.allow_private = config_.stun_allow_private;
    c.remember_friends = config_.remember_friends;
    EnetServer* server = server_.get();
    c.send = [server](nat::Addr to, std::span<const std::uint8_t> data) { server->send_raw(nat::to_enet(to), data); };
    c.log = config_.log;
    rendezvous_ = std::make_unique<nat::HostRendezvous>(c);
    nat::HostRendezvous* r = rendezvous_.get();
    server_->set_raw_handler([this, r](const ENetAddress& from, std::span<const std::uint8_t> data) {
      return r->on_datagram(nat::from_enet(from), data, now_ms());
    });
    say("invite: asking a public STUN server for this PC's internet address (it sees the address, no game data)");
    rendezvous_->start(now_ms());
  }
  enemies_at_ = now_ms();
  return true;
}

void HostService::finish_invite() {
  invite_shown_ = true;
  std::optional<nat::Addr> where;
  const auto seen = rendezvous_->public_address();
  if (forwarded_) {
    if (nat::is_public(forwarded_->ip) || config_.stun_allow_private) where = *forwarded_;
    if (where && seen && seen->ip != where->ip) {
      say("invite: note: the router's internet address is not the one the STUN server saw (two routers in a "
          "row); the invite uses the router's");
    }
  }
  if (!where && seen && (nat::is_public(seen->ip) || config_.stun_allow_private)) where = *seen;
  const auto code = where ? nat::make_invite(nat::Invite{*where, config_.session.join_password}) : std::nullopt;
  if (!code) {
    const std::string why = "no invite code: no STUN server answered (no internet, or a firewall blocks UDP) and "
                            "the router did not forward the port. " + nat::no_way_help();
    say("invite: " + why);
    std::lock_guard lock(status_mutex_);
    status_.invite_done = true;
    status_.message = why;
    status_.problem = HostProblem::kNoInvite;
    return;
  }
  if (config_.log_invite) {
    say("invite code: " + *code);
    say("invite: share the invite code in DMs only (never in a public channel): it holds your internet "
        "address and the join password. Your friends paste it into Join.bat. It stops working when this window closes, "
        "and changes each time.");
    say("invite: if a friend's Join.bat window shows an ANSWER CODE, paste it here (right-click) and press Enter.");
  } else {
    say("invite: the invite code is made (not written here: it holds the join password)");
  }
  const bool symmetric = rendezvous_->symmetric() && !mapping_ && !pcp_;
  if (symmetric) {
    say("invite: note: your router gives every address its own port (symmetric NAT), so friends may not get "
        "through; upnp = yes or a VPN helps (docs/play-online.md)");
  }
  invite_where_ = where;
  std::lock_guard lock(status_mutex_);
  status_.invite = *code;
  status_.invite_done = true;
  if (symmetric) {
    status_.message = "your router gives every address its own port, so friends may not get through";
    status_.problem = HostProblem::kSymmetric;
  }
}

nat::CodeError HostService::add_answer(const std::string& typed) {
  if (!rendezvous_ || stopped_) return nat::CodeError::kNotACode;
  const nat::CodeError e = rendezvous_->add_answer(typed, now_ms());
  if (e != nat::CodeError::kOk) say("answer code not used: " + nat::explain(e));
  return e;
}

void HostService::say_counts() {
  // Counts a window or a test can read while the server runs (it is often
  // closed, not stopped): each host save load, and messages over a player's
  // rate (the first, then every 100th).
  const Stats& now = server_->session().stats();
  if (now.host_resets != shown_resets_) {
    shown_resets_ = now.host_resets;
    say("the host loaded a save: the group follows it (host_resets " + count(shown_resets_) + ")");
  }
  if (now.rate_limited != shown_limited_ &&
      (shown_limited_ == 0 || now.rate_limited / 100 != shown_limited_ / 100)) {
    // Row 405: and whose and which (a puppet's stream cut shows as PLAYER_POSE / PLAYER_SAMPLE here).
    const std::string by = rate_limited_text(now);
    say("messages over a player's rate dropped so far: " + count(now.rate_limited) + (by.empty() ? "" : " (" + by + ")"));
  }
  shown_limited_ = now.rate_limited;
  // fix-net-silent-drops-0143: messages ENet refused, the first at once, then at most every 10 s while more come.
  const EnetServer::RefusedSends& refused = server_->refused_sends();
  if (const std::uint64_t sends = refused.reliable + refused.unreliable;
      sends != shown_refused_ && (shown_refused_ == 0 || now_ms() - refused_at_ >= 10'000)) {
    shown_refused_ = sends;
    refused_at_ = now_ms();
    say(refused_sends_line(refused));
  }
  // Enemy counts (issues 105, 133), at most every 5 s while they change.
  const std::uint64_t enemies =
      now.group_links + now.group_refused + now.damage_relayed + now.damage_dropped + now.damage_returned +
      now.damage_held + now.dead_told + now.ownerless_taken + now.spawn_held + now.dead_reset + now.boss_turns + now.boss_part_moves + now.enemy_turns + now.keyed_dropped + now.boss_finish_kept;
  if (config_.counts && enemies != shown_enemies_ && now_ms() - enemies_at_ >= 5000) {
    shown_enemies_ = enemies;
    enemies_at_ = now_ms();
    say("enemies: group entries taken " + count(now.group_links) + ", refused " + count(now.group_refused) +
        "; damage relayed " + count(now.damage_relayed) + ", dropped " + count(now.damage_dropped) +
        ", given back across a hand-over " + count(now.damage_returned) + ", kept through the owner hold " +
        count(now.damage_held) + "; kills told late " + count(now.dead_told) + "; no-owner enemies given one " +
        count(now.ownerless_taken) + ", kills reset at a respawn " + count(now.dead_reset) +
        ", announces kept through the owner hold " + count(now.spawn_held) +
        "; boss turns " + count(now.boss_turns) + ", boss part moves " + count(now.boss_part_moves) + ", enemy turns " + count(now.enemy_turns) +
        "; keyed values not kept (list full) " + count(now.keyed_dropped) +
        "; boss finishes kept " + count(now.boss_finish_kept));  // row 215 (Session::keeps_finish)
  }
}

void HostService::service(std::uint32_t wait_ms) {
  if (!server_ || stopped_) return;
  // fix-net-stall-drop-0143: relayed datagrams that waited while this thread stood still are handed to the server's
  // socket first, so a late round reads them before ENet judges its peers (coop/net/enet_late_round.hpp).
  if (link_) link_->service();
  // Relayed datagrams wait for this round: keep it short with a relay.
  server_->service(link_ && wait_ms > 1 ? 1 : wait_ms);
  if (link_) link_->service();
  if (mapping_) mapping_->renew_if_due();
  if (pcp_) pcp_->renew_if_due();
  if (rendezvous_) {
    rendezvous_->service(now_ms());
    if (!invite_shown_ && rendezvous_->stun_done()) finish_invite();
  }
  say_counts();
  const std::uint64_t now = now_ms();
  const std::uint64_t bytes = server_->session().stats().stream_bytes;
  std::lock_guard lock(status_mutex_);
  if (stream_second_ == 0 || now - stream_second_ >= 1000) {
    if (stream_second_ != 0) {
      const std::uint64_t ms = now - stream_second_;
      status_.stream_kbps = static_cast<std::uint32_t>((bytes - stream_bytes_at_) * 8 / ms);  // bits per ms = kbit/s
    }
    stream_second_ = now;
    stream_bytes_at_ = bytes;
  }
  status_.players = server_->session().player_count();
}

void HostService::stop() {
  if (!server_ || stopped_) return;
  stopped_ = true;
  const Stats& stats = server_->session().stats();
  say("stopping; relayed " + count(stats.relayed) + ", dropped " + count(stats.dropped()) + ", half-open refused " +
      count(stats.half_open_limited) + ", not allowed " + count(stats.not_allowed));
  say("enemies with no owner given one " + count(stats.ownerless_taken) + ", kills reset at a respawn " +
      count(stats.dead_reset) + ", announces kept through the owner hold " + count(stats.spawn_held));
  say("spawns refused (fix-spawn-grief-0144): actor not allowed " + count(stats.spawn_refused_actor) +
      ", too many alive " + count(stats.spawn_refused_many) + ", too fast " + count(stats.spawn_refused_fast) +
      ", far from its Link " + count(stats.spawn_refused_far) +
      "; drops refused " + count(stats.drop_refused) + ", room event floods " + count(stats.room_event_flood) +
      ", boss deaths not kept " + count(stats.boss_death_unkept) + ", world changes refused " +
      count(stats.world_change_refused) + ", placed announces refused " + count(stats.placed_announce_refused));
  say("host save loads " + count(stats.host_resets) + ", over the rate " + count(stats.rate_limited) + " dropped, " + count(stats.rate_deferred) + " waited");
  // design-reset-fence-seq-0144: timed out above 0 means a guest's FLAG_LOAD was lost (read the order on that path).
  say("save load fence: refused " + count(stats.reset_fenced) + ", acks " + count(stats.load_acks) + ", acks refused " +
      count(stats.load_ack_refused) + ", timed out " + count(stats.reset_fence_timed_out));
  // design-progress-loss-0152 phase 3: keys, tokens and heart pieces other players found or used.
  say("count changes: settled " + count(stats.count_acks) + ", sent again after that " + count(stats.count_repeats) +
      ", made before a save load " + count(stats.count_fenced) + ", before the host's table was in " +
      count(stats.count_early));
  // fix-scene-relay-order-0143: switches, gimmicks and platforms from a scene their sender had left, and the ones sent
  // again to a player who came into their scene just after.
  say("scene relays late dropped " + count(stats.scene_relay_late) + ", sent again to players coming in " +
      count(stats.scene_relay_replayed));
  say("flags relayed " + count(stats.flag_relayed) + ", refused " + count(stats.flag_refused) + ", clashes " +
      count(stats.flag_clashes) + "; join relayed " + count(stats.join_relayed) + ", not there " +
      count(stats.join_not_there) + ", dropped " + count(stats.join_dropped));
  if (const EnetServer::RefusedSends& refused = server_->refused_sends(); refused.reliable + refused.unreliable != 0) {
    say(refused_sends_line(refused));  // fix-net-silent-drops-0143: in the stop's totals too
  }
  if (const std::uint64_t full = link_ ? link_->flows_refused() : 0; full != 0) {
    say("relay: " + count(full) + " guest datagram(s) not taken: the relay link was full");
  }
  if (config_.session.approve_joins) {
    say("host approval: asked " + count(stats.joins_held) + ", let in " + count(stats.joins_allowed) +
        ", turned away " + count(stats.joins_denied) + ", no answer " + count(stats.joins_unanswered) +
        ", in without asking " + count(stats.joins_remembered + stats.joins_let_in_before) + ", replaced " +
        count(stats.joins_replaced));
  }
  // The host's own stop (its Leave; a dedicated server's Ctrl+C): its games are told, so they stop and say "the host
  // ended the session" instead of trying again (defaults-0130). After the totals above (a held joiner dropped here is
  // not counted as the session's), before the relay link goes: its games hear it too.
  if (const std::size_t told = server_->end_session(); told != 0) {
    say("told " + count(told) + " connection(s) the host ended the session");
  }
  if (link_) link_->stop();
  if (mapping_) mapping_->close();
  if (pcp_) pcp_->close();
  std::lock_guard lock(status_mutex_);
  status_.state = HostState::kStopped;
  status_.players = 0;
}

}  // namespace coop::server
