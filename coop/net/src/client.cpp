#include "coop/net/client.hpp"

#include "coop/protocol/player_id.hpp"

#include "coop/protocol/race.hpp"
#include "coop/protocol/scene_world.hpp"

// ENet pulls in windows.h on Windows; keep its min and max macros out.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <enet/enet.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <span>
#include <utility>
#include <vector>

#include "coop/net/enet_late_round.hpp"
#include "coop/net/enet_path.hpp"
#include "coop/net/enet_throttle.hpp"
#include "coop/net/enet_waiting.hpp"
#include "coop/net/link_end.hpp"
#include "coop/protocol/codec.hpp"
#include "coop/protocol/join_password.hpp"
#include "coop/protocol/os_random.hpp"
#include "coop/protocol/traffic_crypto.hpp"

namespace coop::net {

namespace proto = coop::protocol;

namespace {

// The client whose service() runs (Steam ways): ENet's intercept has no pointer of its own.
thread_local Client* t_client = nullptr;

int ENET_CALLBACK client_intercept(ENetHost* host, ENetEvent*) {
  if (t_client == nullptr || host->receivedData == nullptr) return 0;
  const std::span<const std::uint8_t> data(host->receivedData, host->receivedDataLength);
  if (t_client->on_raw(host->receivedAddress.host, host->receivedAddress.port, data)) return 1;
  t_client->take_other_way(host->receivedAddress.host, host->receivedAddress.port, data);   // (Steam ways: both are ENet's)
  return 0;
}

const std::uint32_t kLoopback = ENET_HOST_TO_NET_32(0x7f000001u);

bool is_delta(const proto::FlagEntry& flag) { return flag.kind == proto::FlagKind::count_delta; }

// Two count deltas as one, held to the s32 range.
std::uint32_t add_delta(std::uint32_t a, std::uint32_t b) {
  const std::int64_t sum = std::int64_t{static_cast<std::int32_t>(a)} + static_cast<std::int32_t>(b);
  const auto held = std::clamp<std::int64_t>(sum, std::numeric_limits<std::int32_t>::min(),
                                             std::numeric_limits<std::int32_t>::max());
  return static_cast<std::uint32_t>(static_cast<std::int32_t>(held));
}

std::uint64_t steady_now_us() {
  const auto since = std::chrono::steady_clock::now().time_since_epoch();
  return static_cast<std::uint64_t>(
      std::chrono::duration_cast<std::chrono::microseconds>(since).count());
}

constexpr std::uint64_t ms_to_us(std::uint32_t ms) {
  return static_cast<std::uint64_t>(ms) * 1000u;
}

// A REFUSED name taken is asked again no faster than this.
constexpr std::uint32_t kNameTakenRetryFloorMs = 100;

// The longest packet a message can fill: the 4-byte header and a body of
// at most 65535 bytes, and what sealing adds (traffic_crypto.hpp). ENet
// refuses anything longer before assembling it.
constexpr std::size_t kMaxPacketBytes = 4 + 0xffff + proto::kSealOverheadBytes;

// PONGs answer at most this many PINGs at once, then one per interval.
constexpr std::uint64_t kPongBurst = 4;
constexpr std::uint64_t kPongIntervalUs = 125'000;

// Held for the host's answer (JOIN_KNOCK): the server turns us away itself
// when its time is up; we wait this much longer for that REFUSED.
constexpr std::uint64_t kKnockMarginUs = 5'000'000;
// fix-client-disconnect-why-0152: a server line older than this before a kick is not its why.
constexpr std::uint32_t kServerSaidFreshMs = 10'000;

// Seed gate: how often an attempt asks again for ClientConfig::seeds while the game still hashes its mods.
constexpr std::uint64_t kSeedPollUs = 250'000;

// Time passed since `then`; 0 when an injected clock stepped back.
constexpr std::uint64_t elapsed(std::uint64_t now, std::uint64_t then) {
  return now >= then ? now - then : 0;
}

ClientConfig sanitised(ClientConfig config) {
  config.retry_first_ms = std::max<std::uint32_t>(config.retry_first_ms, 1);
  config.retry_max_ms = std::max(config.retry_max_ms, config.retry_first_ms);
  config.max_events_per_service =
      std::max<std::uint32_t>(config.max_events_per_service, 1);
  return config;
}

// Characters (code points) in UTF-8 text: the bytes that do not continue one.
std::size_t utf8_chars(std::string_view text) {
  std::size_t n = 0;
  for (const char c : text) {
    n += (static_cast<unsigned char>(c) & 0xc0u) != 0x80u ? 1 : 0;
  }
  return n;
}

using proto::valid_flag;

FlagKey key_of(const proto::FlagEntry& flag) { return flag.key; }

}  // namespace

bool raise_network_thread_priority() {
#ifdef _WIN32
  return SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST) != 0;  // (enet.h brings windows.h)
#else
  return false;
#endif
}

std::uint32_t packet_flags(std::uint8_t channel) {
  return channel < proto::kChannelPlayerSamples
             ? static_cast<std::uint32_t>(ENET_PACKET_FLAG_RELIABLE)
             : static_cast<std::uint32_t>(ENET_PACKET_FLAG_UNRELIABLE_FRAGMENT);
}

std::uint32_t packet_flags(std::uint8_t channel, std::uint16_t type) {
  std::uint32_t flags = packet_flags(channel);
  if ((flags & ENET_PACKET_FLAG_RELIABLE) == 0 && proto::order_free(static_cast<proto::MessageType>(type))) {
    flags |= ENET_PACKET_FLAG_UNSEQUENCED;  // (one longer than a datagram still goes as unreliable fragments)
  }
  return flags;
}

std::string_view to_string(State state) {
  switch (state) {
    case State::idle: return "idle";
    case State::connecting: return "connecting";
    case State::handshaking: return "handshaking";
    case State::connected: return "connected";
    case State::waiting_retry: return "waiting to retry";
    case State::refused: return "refused";
    case State::stopped: return "stopped";
  }
  return "unknown";
}

std::string_view to_string(EventKind kind) {
  switch (kind) {
    case EventKind::welcomed: return "welcomed";
    case EventKind::refused: return "refused";
    case EventKind::connect_failed: return "connect failed";
    case EventKind::disconnected: return "disconnected";
    case EventKind::reconnected: return "reconnected";
    case EventKind::message: return "message";
    case EventKind::chat: return "chat";
    case EventKind::whisper: return "whisper";
    case EventKind::player_joined: return "player joined";
    case EventKind::player_left: return "player left";
    case EventKind::player_status: return "player status";
    case EventKind::player_renamed: return "player renamed";
    case EventKind::flag_state: return "flag state";
    case EventKind::flag_snapshot: return "flag snapshot";
    case EventKind::flag_reset: return "flag reset";
    case EventKind::join_request: return "join request";
    case EventKind::join_accepted: return "join accepted";
    case EventKind::join_refused: return "join refused";
    case EventKind::join_timed_out: return "join timed out";
    case EventKind::host_changed: return "host changed";
    case EventKind::player_equip: return "player equip";
    case EventKind::waiting_for_host: return "waiting for host";
    case EventKind::checking_seeds: return "checking seeds";
    case EventKind::link_loop: return "link loop";
  }
  return "unknown";
}

std::string_view to_string(DropReason reason) {
  switch (reason) {
    case DropReason::none: return "none";
    case DropReason::connection_lost: return "closed or timed out";
    case DropReason::handshake_timeout: return "no answer to the join";
    case DropReason::no_route: return "no route";
    case DropReason::small_path: return "full datagrams lost";
    case DropReason::backlog: return "too much waited to go";
    case DropReason::send_refused: return "the server could not send";
  }
  return "unknown";
}

std::string_view refuse_reason_text(proto::RefuseReason reason) {
  switch (reason) {
    case proto::RefuseReason::wrong_protocol_version:
      return "wrong protocol version: this game and the server are different releases; "
             "run Update.bat in every kit, the host's too";
    case proto::RefuseReason::wrong_game_build: return "wrong game build";
    case proto::RefuseReason::server_full: return "server full";
    case proto::RefuseReason::name_taken: return "name taken";
    case proto::RefuseReason::bad_name: return "bad name";
    case proto::RefuseReason::bad_password:
      return "wrong join password: ask the host for it, then start Join.bat again and type it";
    case proto::RefuseReason::kicked:
      return "the host took you out of the game: you can join again";
    case proto::RefuseReason::banned:
      return "the host banned you from this game";   // (kept or this session's: the server decides)
    case proto::RefuseReason::not_let_in:
      return "the host did not let you in (they said no, did not answer in time, or left; the official game may let in "
             "only players who played there before, for a while): ask them, or try again later";
    case proto::RefuseReason::wrong_world:
      return "the host plays another randomizer seed than this game (or none, or this game plays one the host "
             "does not): only games on the host's seed join";
    case proto::RefuseReason::mods_differ:
      return "your mods differ from the host's, and a public game needs the same ones: the chat names them. Your game "
             "switches what it can at the title (the Mods tab shows the rest); then join again";
    case proto::RefuseReason::world_not_ready:
      return "the host's game is still checking its randomizer seed: join again in a moment";
    case proto::RefuseReason::no_player_key:
      return "public games need this game's player key (player-key.txt in the kit), and it sent none: "
             "start the game again so it makes one, then join again";
    case proto::RefuseReason::wrong_coop_version:
      return "another co-op version: this game and the host's are different releases; "
             "run Update.bat in the older kit so both have the newest";
    case proto::RefuseReason::host_ended:
      return "the host ended the session";
    case proto::RefuseReason::not_encrypted:
      return "the server did not ask for the join password, so the game did not join it "
             "unencrypted (every session has a password and is encrypted): the host's server "
             "is an older build, or someone on the way answered for it";
  }
  return "unknown reason";
}

namespace {

// The refusals whose next step depends on how the player joined; the others say the same to all.
bool other_release(proto::RefuseReason reason) {
  return reason == proto::RefuseReason::wrong_protocol_version || reason == proto::RefuseReason::wrong_coop_version;
}

// wrong_world for the enemy files alone: the seeds are the host's, so no word about a seed.
bool other_enemies(const Event& event) {
  return event.refuse_reason == proto::RefuseReason::wrong_world && event.world &&
         event.world->mismatch == proto::WorldMismatch::enemies;
}

// The reason's words before its next step ("wrong join password").
std::string head_of(std::string_view text) { return std::string(text.substr(0, text.find(':'))); }

}  // namespace

std::string refuse_text(const Event& event, bool on_linux) {
  if (other_enemies(event)) {
    return "your enemy files differ from the host's: only games with the same enemy files join; both need the same "
           "Squadala version and the same enemy settings";
  }
  const bool launcher_bat = !event.from_menu && !on_linux;   // (Join.bat and Update.bat are the Windows kit's)
  if (other_release(event.refuse_reason) && !launcher_bat) {
    const bool protocol = event.refuse_reason == proto::RefuseReason::wrong_protocol_version;
    return head_of(refuse_reason_text(event.refuse_reason)) + ": this game and the " +
           (protocol ? "server" : "host's") + " are different releases; the player with the older one: " +
           std::string(how_to_update(on_linux));
  }
  if (event.same_network_key && event.refuse_reason == proto::RefuseReason::bad_password) {
    return "this host asks for its join password on its own network too: type the "
           "password the host sent you, then join again";
  }
  if (event.reconnecting && event.refuse_reason == proto::RefuseReason::bad_password) {
    return std::string("the host restarted its server (it has a new join password now): ask the host "
                       "for the new invite, then ") +
           (launcher_bat ? "start Join.bat again with it" : "join with it in the Multiplayer tab");
  }
  if (event.refuse_reason == proto::RefuseReason::bad_password && !launcher_bat) {
    return head_of(refuse_reason_text(event.refuse_reason)) +
           (event.from_menu ? ": ask the host for it, type it in the Password row and press Join again"
                            : ": ask the host for it, then join again in the Multiplayer tab");
  }
  return std::string(refuse_reason_text(event.refuse_reason));
}

std::string refuse_next_step(const Event& event, bool on_linux) {
  if (other_enemies(event)) return "Update to the host's Squadala version, then Join again.";
  const bool bad_password = event.refuse_reason == proto::RefuseReason::bad_password;
  if (!event.from_menu) {
    if (other_release(event.refuse_reason)) {
      return on_linux ? "In the older kit, start start-squadala.sh from a terminal and say yes to the update."
                      : "Run Update.bat in the older kit.";
    }
    if (bad_password && !on_linux && !event.same_network_key) {
      return event.reconnecting ? "Start Join.bat again with the new invite."
                                : "Start Join.bat again and type the right one.";
    }
    return {};
  }
  switch (event.refuse_reason) {
    case proto::RefuseReason::wrong_protocol_version:
    case proto::RefuseReason::wrong_coop_version:
      return "The player with the older one: " + std::string(how_to_update(on_linux)) + ".";
    case proto::RefuseReason::wrong_game_build: return "Both games need the same version of the game.";
    case proto::RefuseReason::server_full: return "Join again when someone leaves.";
    case proto::RefuseReason::name_taken:
      return "Pick another name in Multiplayer, Settings, You, then Join again.";
    case proto::RefuseReason::bad_name: return "Type a name in Multiplayer, Settings, You, then Join again.";
    case proto::RefuseReason::bad_password:
      if (event.same_network_key) return "Type the password the host sent you in the Password row, then Join again.";
      if (event.reconnecting) return "Ask the host for the new invite, then Join with it.";
      return "Ask the host for it, type it in the Password row, then Join again.";
    case proto::RefuseReason::kicked: return "You can Join again.";
    case proto::RefuseReason::banned: return "You cannot join that game again.";
    case proto::RefuseReason::not_let_in: return "Ask the host, or try again later.";
    case proto::RefuseReason::wrong_world: return "Only games on the host's seed can join.";
    case proto::RefuseReason::mods_differ:
      return "Your game switches its mods to match at the title. Then Join again.";
    case proto::RefuseReason::world_not_ready: return "Join again in a moment.";
    case proto::RefuseReason::no_player_key: return "Start the game again so it makes one, then Join again.";
    case proto::RefuseReason::not_encrypted: return "Ask the host to update, then Join again.";
    case proto::RefuseReason::host_ended: break;   // (no refusal: said on its own)
  }
  return {};
}

Client::Client(ClientConfig config)
    : config_(sanitised(std::move(config))), budget_(config_.send_cap_bytes_per_second) {
  for (const std::uint16_t t : config_.off_types) {
    if (t < off_types_.size()) off_types_.set(t);
  }
}

bool Client::switched_off(proto::MessageType type) const {
  const auto t = static_cast<std::size_t>(type);
  return t < off_types_.size() && off_types_.test(t);
}

Client::~Client() {
  stop();
  if (link_socket_ != -1) enet_socket_destroy(static_cast<ENetSocket>(link_socket_));
  if (host_ != nullptr) enet_host_destroy(host_);
  if (enet_started_) enet_deinitialize();
}

std::uint64_t Client::now_us() const {
  return config_.now_us ? config_.now_us() : steady_now_us();
}

// The slewed offset (clock.hpp SlewedTime), moved to the local time now; 0 before any sample.
std::int64_t Client::used_offset_us(std::uint64_t local_now_us) const {
  const auto target = clock_.offset_us();
  if (!target) return 0;
  return used_offset_.offset(local_now_us, *target);
}

std::uint64_t Client::server_now_us() const {
  // One read of the local clock for both: with two, a thread held up between them would add a later time to an older
  // offset, and the next read could be before this one.
  const std::uint64_t now = now_us();
  const std::uint64_t shown = apply_offset(now, used_offset_us(now));
  clock_watch_.on_read(now, shown);  // design-sync-smoothness-0152 P0
  return shown;
}

// Stamps and "now" use the same (slewed) offset, so a stamp taken now reads as now.
std::uint64_t Client::to_server_time(std::uint64_t client_time_us) const {
  return apply_offset(client_time_us, used_offset_us(now_us()));
}

std::uint64_t Client::to_client_time(std::uint64_t server_time_us) const {
  const std::int64_t offset = used_offset_us(now_us());
  // Negating the most negative i64 does not fit; it is never a real offset.
  if (offset == std::numeric_limits<std::int64_t>::min()) return server_time_us;
  return apply_offset(server_time_us, -offset);
}

// fix-late-stamp-title-0152: whether a stamp-only stream (protocol::stamp_only) may go out stamped stamp_us. One stamped
// before our server time stepped back (another server's clock after a reconnect) and sent after it (a frame reads the
// time once) would make the server and every game drop the later ones as late (late_stamp) until the time has passed it.
bool Client::stamp_is_sure(std::uint64_t stamp_us) const {
  const std::uint64_t now = now_us();
  const std::uint64_t server_now = apply_offset(now, used_offset_us(now));
  return stamp_us <= server_now || stamp_us - server_now <= SlewedTime::kMaxSlewUs;
}

bool Client::start() {
  if (state_ != State::idle) return false;
  if (enet_initialize() != 0) return false;
  enet_started_ = true;
  host_ = enet_host_create(nullptr, 1, proto::kChannelCount, 0, 0);
  if (host_ == nullptr) return false;
  host_->maximumPacketSize = kMaxPacketBytes;
  host_->maximumWaitingData = config_.max_waiting_bytes;
  host_->mtu = std::clamp<std::uint32_t>(config_.mtu, ENET_PROTOCOL_MINIMUM_MTU,
                                         ENET_PROTOCOL_MAXIMUM_MTU);  // issue 143
  host_->intercept = client_intercept;   // (Steam ways: way probes never reach ENet)
  if (config_.steam_link_port != 0) open_peer_links();
  begin_attempt();
  return true;
}

// Steam guest links (design-steam-relay-0144 phase 5; coop/net/peer_links.hpp): a socket on 127.0.0.1 toward the
// guest helper's link port. Not opened: the links stay off and every stream goes through the server, as before.
void Client::open_peer_links() {
  const ENetSocket s = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
  if (s == ENET_SOCKET_NULL) return;
  ENetAddress local{};
  local.host = ENET_HOST_TO_NET_32(0x7f000001u);
  local.port = 0;
  if (enet_socket_bind(s, &local) != 0 || enet_socket_set_option(s, ENET_SOCKOPT_NONBLOCK, 1) != 0) {
    enet_socket_destroy(s);
    return;
  }
  link_socket_ = static_cast<std::intptr_t>(s);
  PeerLinksConfig c;
  c.to_helper = [this](std::span<const std::uint8_t> frame) {
    ENetAddress helper{};
    helper.host = ENET_HOST_TO_NET_32(0x7f000001u);
    helper.port = config_.steam_link_port;
    ENetBuffer buffer{};
    buffer.data = const_cast<std::uint8_t*>(frame.data());
    buffer.dataLength = frame.size();
    enet_socket_send(static_cast<ENetSocket>(link_socket_), &helper, &buffer, 1);
  };
  c.to_server = [this](const proto::PeerLink& link) {
    if (state_ == State::connected) send_raw(link, proto::kChannelSession);
  };
  c.log = config_.log;
  c.server_now_us = [this]() -> std::uint64_t { return state_ == State::connected ? server_now_us() : 0; };
  peer_links_ = std::make_unique<PeerLinks>(std::move(c));
}

void Client::service_peer_links() {
  if (!peer_links_ || link_socket_ == -1) return;
  std::uint8_t data[4096];
  for (int n = 0; n < 256; ++n) {
    ENetAddress from{};
    ENetBuffer buffer{};
    buffer.data = data;
    buffer.dataLength = sizeof data;
    const int size = enet_socket_receive(static_cast<ENetSocket>(link_socket_), &from, &buffer, 1);
    if (size <= 0) break;
    // Only the helper that let us in, on this PC.
    if (from.host != ENET_HOST_TO_NET_32(0x7f000001u) || from.port != config_.steam_link_port) continue;
    auto message = peer_links_->receive(std::span<const std::uint8_t>(data, static_cast<std::size_t>(size)), now_us());
    if (message && state_ == State::connected) on_connected_message(std::move(*message), proto::kChannelPlayerSamples);
  }
  peer_links_->tick(now_us());
}

// Steam ways (design-direct-connection-0144 phase 1; path_pair.hpp).
void Client::set_steam_here(std::uint64_t member) {
  if (member == steam_here_) return;
  steam_here_ = member;
  if (member == 0) {
    path_pair_.reset();
    steam_way_port_ = 0;
    follow_way();   // (back on the first way)
  }
  flush_steam_here();
}

// STEAM_HERE goes after this connection's HOST, and only once the helper has a guest link port (LINK), in every game:
// official, hosted and private alike (fix-steam-host-no-steam-0151). The server counts a claim for PEER_OFFER whether
// or not the host has Steam, so no Steam id is given where no guest link can come up. A withdrawal (0) goes at once.
void Client::flush_steam_here() {
  if (state_ != State::connected || steam_here_ == steam_here_sent_) return;
  if (steam_here_ != 0 && (host_number_ == 0 || config_.steam_link_port == 0)) return;
  send_raw(proto::SteamHere{steam_here_}, proto::kChannelSession);
  steam_here_sent_ = steam_here_;
}

void Client::set_steam_link_port(std::uint16_t link_port) {
  if (link_port == config_.steam_link_port) return;
  config_.steam_link_port = link_port;
  if (link_port != 0 && link_socket_ == -1) open_peer_links();
  flush_steam_here();
  if (config_.log) config_.log(link_port != 0 ? "coop: net: Steam guest links ready"
                                              : "coop: net: Steam guest links closed; players' movements come by the server");
}

std::optional<std::uint64_t> Client::take_steam_host() { return std::exchange(steam_host_news_, std::nullopt); }

void Client::set_steam_way(std::uint16_t game_port, std::uint16_t link_port) {
  steam_way_port_ = game_port;
  if (path_pair_) path_pair_->set_steam(game_port != 0, now_us());
  follow_way();   // (a Steam way that closed: the first way at once)
  config_.steam_link_port = link_port;   // (guest links follow the helper's newest link port; 0: none until a new OPEN)
  if (link_port != 0 && link_socket_ == -1) open_peer_links();
  flush_steam_here();
  if (config_.log) config_.log(game_port != 0 ? "coop: net: Steam way open beside the " + config_.first_way + " way"
                                              : "coop: net: Steam way closed; the session stays on the " + config_.first_way + " way");
}

std::optional<std::string> Client::ways_text() const {
  if (!path_pair_) return std::nullopt;
  return path_pair_->text();
}

void Client::on_steam_path(const proto::SteamPath& path) {
  steam_host_news_ = path.member;
  if (path.member == 0) {
    path_pair_.reset();
    follow_way();   // (the server sends on the first way again: so do we)
    if (config_.log) config_.log("coop: net: the host's Steam link is gone; the session stays on the " + config_.first_way + " way");
    return;
  }
  const std::uint64_t now = now_us();
  // Steam first (Addendum 0151) for a relay join; not when this attempt joined over the Steam way itself.
  const bool joined_over_steam = first_host_ == kLoopback && steam_way_port_ != 0 && first_port_ == steam_way_port_;
  // fix-owner-online-kick-rejoin-loop-0152: a Steam way that dropped this session is not moved onto again (no path
  // pair: the session stays on the way it joined over, as with no Steam way).
  if (steam_way_failed_) {
    path_pair_.reset();
    follow_way();
    if (config_.log) {
      config_.log("coop: net: the host's server offered a Steam way: not used (a connection of this session ended on "
                  "it); the session stays on the " + std::string(joined_over_steam ? "Steam" : config_.first_way) +
                  " way");
    }
    return;
  }
  path_pair_ = std::make_unique<PathPair>(path.path, path.key, config_.first_way, now,
                                          PathPair::steam_first_for(config_.first_way) && !joined_over_steam);
  path_pair_->set_steam(steam_way_port_ != 0, now);
  if (config_.log) config_.log("coop: net: the host's server offered a Steam way");
}

void Client::service_path_pair(std::uint64_t now) {
  if (!path_pair_ || peer_ == nullptr) return;
  for (const PathPair::Probe& p : path_pair_->tick(now)) {
    ENetAddress to{};
    to.host = first_host_;
    to.port = first_port_;
    if (p.way == PathPair::Way::steam) {
      if (steam_way_port_ == 0) continue;
      to.host = kLoopback;
      to.port = steam_way_port_;
    }
    ENetBuffer buffer{};
    buffer.data = const_cast<std::uint8_t*>(p.bytes.data());
    buffer.dataLength = p.bytes.size();
    enet_socket_send(host_->socket, &to, &buffer, 1);
  }
  follow_way();   // (a way given up on: back where it was)
  if (const auto line = path_pair_->line(now); line && config_.log) config_.log(*line);
}

void Client::follow_way() {
  if (peer_ == nullptr) return;
  ENetAddress want{};
  want.host = first_host_;
  want.port = first_port_;
  if (path_pair_ && path_pair_->using_way() == PathPair::Way::steam && steam_way_port_ != 0) {
    want.host = kLoopback;
    want.port = steam_way_port_;
  }
  if (peer_->address.host == want.host && peer_->address.port == want.port) return;
  peer_->address = want;
  resend_in_flight(*peer_, host_->serviceTime);   // (what the old way held goes at once, not after its backoff)
  if (!config_.log) return;
  if (!path_pair_) {
    config_.log("coop: net: ways: back on the " + config_.first_way + " way");
    return;
  }
  const auto news = path_pair_->take_news();
  config_.log(news ? *news : path_pair_->text());
}

void Client::take_other_way(std::uint32_t& from_host, std::uint16_t& from_port, std::span<const std::uint8_t> data) const {
  if (peer_ == nullptr || steam_way_port_ == 0 || !addressed_to(*peer_, data)) return;
  const bool first = from_host == first_host_ && from_port == first_port_;
  const bool steam = from_host == kLoopback && from_port == steam_way_port_;
  if (!first && !steam) return;
  from_host = peer_->address.host;
  from_port = peer_->address.port;
}

std::string Client::way_in_use() const {
  if (!path_pair_) return {};
  return path_pair_->using_way() == PathPair::Way::steam ? "Steam" : config_.first_way;
}

bool Client::on_raw(std::uint32_t from_host, std::uint16_t from_port, std::span<const std::uint8_t> data) {
  if (!proto::looks_like_probe(data)) return false;
  if (!path_pair_) return true;
  if (steam_way_port_ != 0 && from_host == kLoopback && from_port == steam_way_port_) {
    path_pair_->receive(PathPair::Way::steam, data, now_us());
  } else if (peer_ != nullptr && from_host == first_host_ && from_port == first_port_) {
    path_pair_->receive(PathPair::Way::first, data, now_us());
  }
  follow_way();   // (a "moved": ENet sends on that way from now on)
  return true;
}

void Client::stop() {
  path_pair_.reset();
  if (peer_ != nullptr) {
    // Sends the goodbye at once and forgets the peer; no reply is awaited.
    enet_peer_disconnect_now(peer_, 0);
    peer_ = nullptr;
  }
  if (peer_links_) peer_links_->clear();
  if (state_ != State::idle) state_ = State::stopped;
  players_.clear();
  clear_shared();
  owed_.clear();  // left on purpose: the next join takes the host's counts
  taken_.clear();
  early_.clear();
}

void Client::begin_attempt() {
  // Seed gate: HELLO names the seeds this game plays; until they are hashed, no connection (the server would
  // turn a seed it cannot check away).
  hello_seeds_.reset();
  if (config_.seeds) {
    hello_seeds_ = config_.seeds();
    if (!hello_seeds_) {
      if (!std::exchange(seed_wait_said_, true)) {
        Event event;
        event.kind = EventKind::checking_seeds;
        push(std::move(event));
      }
      state_ = State::waiting_retry;
      retry_at_us_ = now_us() + kSeedPollUs;
      return;
    }
  }
  seed_wait_said_ = false;
  attempt_started_us_ = now_us();
  held_until_us_ = 0;
  cipher_.reset();
  key_pair_.reset();
  hello_packet_.clear();
  path_mark_ = PathMark{};
  last_receive_us_ = 0;
  link_ = LinkInfo{};
  ENetAddress address{};
  address.port = config_.port;
  if (!address_known_) {
    // May block on a DNS name; an IP is read at once. Kept once it works.
    if (enet_address_set_host(&address, config_.host.c_str()) != 0) {
      state_ = State::connecting;
      end_attempt(DropReason::no_route);
      return;
    }
    address_host_ = address.host;
    address_known_ = true;
  }
  address.host = address_host_;
  if (PathPair::kMoveOn && steam_attempt_ && steam_way_port_ != 0) {   // (Steam ways: a rejoin over the Steam way, as a Steam code guest joins)
    address.host = kLoopback;
    address.port = steam_way_port_;
    if (config_.log) config_.log("coop: net: trying to join again over the Steam way");
  }
  first_host_ = address.host;
  first_port_ = address.port;
  peer_ = enet_host_connect(host_, &address, proto::kChannelCount, 0);
  if (peer_ == nullptr) {
    state_ = State::connecting;
    end_attempt(DropReason::no_route);
    return;
  }
  enet_peer_timeout(peer_, 0, config_.timeout_ms, config_.timeout_ms);
  state_ = State::connecting;
}

void Client::end_attempt(DropReason reason) {
  ENetPeer* const closing = std::exchange(peer_, nullptr);   // (its goodbye below, once we know whether we try again)
  if (peer_links_) peer_links_->clear();   // (Steam guest links: none outside the session)
  // Reconnect order (Addendum 0151): the way in use at the drop first, then the other, in turn.
  const bool on_steam = steam_way_port_ != 0 && ((path_pair_ && path_pair_->using_way() == PathPair::Way::steam) ||
                                                 (first_host_ == kLoopback && first_port_ == steam_way_port_));
  path_pair_.reset();   // (Steam ways: the server forgot this connection's path; a rejoin's STEAM_HERE gets a new one)
  const bool was_connected = state_ == State::connected;
  // (this PC's own game: its link to its own server on 127.0.0.1; a dedicated server names a host too, no_host)
  const bool own_game = is_host() && !no_host_ && first_host_ == kLoopback;
  // fix-owner-online-kick-rejoin-loop-0152: a welcomed connection that ended on its Steam way: that way carried a join
  // but not the game (steam_way_failed_). Said once, with why.
  if (was_connected && on_steam && !steam_way_failed_) {
    steam_way_failed_ = true;
    if (config_.log) {
      config_.log("coop: net: the connection ended on its Steam way (" + std::string(to_string(reason)) +
                  "): joining again over the " + config_.first_way +
                  " way first, and this session does not move onto Steam again");
    }
  }
  // Steam ways: after a drop the first way first (v0.15.0's order; v0.15.1's "the way in use first" kept a guest on a
  // Steam way that kept dropping it), then the two in turn while the Steam way is open.
  steam_attempt_ = steam_way_port_ != 0 && !was_connected && !steam_attempt_;
  // Only a REFUSED name taken keeps the retry window going; any other end
  // of an attempt closes it, so a later name taken gets its full window.
  name_taken_since_us_ = 0;
  players_.clear();
  clear_shared();
  early_.clear();
  Event event;
  event.kind = was_connected ? EventKind::disconnected : EventKind::connect_failed;
  event.drop_reason = reason;
  event.link = link();  // state_ is still the one that ended
  event.link.on_steam_way = on_steam;
  note_end(event);
  if (on_steam) event.way = "Steam";
  // Nothing heard for half the time-out or more: ENet timed the link out (a close by the server comes at once).
  event.silent = reason == DropReason::connection_lost &&
                 event.link.quiet_ms >= (was_connected ? link_timeout_ms(config_) : config_.timeout_ms) / 2;
  // (the drop itself counted as one, so after a WELCOME the first rejoin try finds 1 here)
  event.tries = ever_welcomed_ ? std::max(failed_attempts_, 1u) : failed_attempts_ + 1;
  event.reconnecting = ever_welcomed_;
  // fix-reconnect-loop-breaker-0152: a loop of welcomes and drops ends here (small_path is no failure: below).
  std::optional<LinkLoopRule::Loop> loop;
  if (was_connected && !own_game && config_.link_loop && reason != DropReason::small_path) {
    loop = config_.link_loop->note(event.up_ms - std::min(event.up_ms, event.link.quiet_ms), now_us() / 1000);
  }
  // The goodbye says whether we come back by ourselves: the server keeps a drop's place, and tells it as a drop.
  if (closing != nullptr) enet_peer_disconnect_now(closing, loop ? 0 : kDisconnectRetry);
  if (loop) {
    event.last_try = true;
    Event stopped = event;
    stopped.kind = EventKind::link_loop;
    stopped.last_try = false;
    stopped.tries = loop->drops;
    stopped.loop_ms = loop->span_ms;
    push(std::move(event));
    ++failed_attempts_;
    state_ = State::refused;
    push(std::move(stopped));
    return;
  }
  push(std::move(event));

  ++failed_attempts_;
  // Only a connection that lasted starts the delays over; one that a server
  // drops right after WELCOME counts as one more failure.
  const bool stable = was_connected &&
      elapsed(now_us(), welcomed_us_) >= ms_to_us(config_.stable_after_ms);
  if (stable || retry_delay_ms_ == 0) {
    retry_delay_ms_ = config_.retry_first_ms;
  } else {
    retry_delay_ms_ = static_cast<std::uint32_t>(std::min<std::uint64_t>(
        static_cast<std::uint64_t>(retry_delay_ms_) * 2, config_.retry_max_ms));
  }
  // Not a failure of the server: try again at once with small datagrams.
  if (reason == DropReason::small_path) retry_delay_ms_ = config_.retry_first_ms;
  retry_at_us_ = now_us() + ms_to_us(retry_delay_ms_);
  state_ = State::waiting_retry;
}

void Client::note_end(Event& event) const {
  if (state_ == State::connected) {
    // (at least 1: 0 means it was never up)
    event.up_ms = static_cast<std::uint32_t>(
        std::clamp<std::uint64_t>(elapsed(now_us(), welcomed_us_) / 1000, 1, 0xffffffffu));
  }
  const bool steam = steam_way_port_ != 0 && ((path_pair_ && path_pair_->using_way() == PathPair::Way::steam) ||
                                              (first_host_ == kLoopback && first_port_ == steam_way_port_));
  event.way = steam ? std::string("Steam") : config_.first_way;
}

std::uint32_t link_timeout_ms(const ClientConfig& config) {
  return std::max(config.timeout_ms, config.host_silence_timeout_ms);
}

std::uint64_t Client::late_rounds_kept() const { return late_round_ ? late_round_->kept_total() : 0; }

std::uint32_t Client::last_late_round_ms() const { return late_round_ ? late_round_->last_late_ms() : 0; }

void Client::service(std::uint32_t wait_ms) {
  if (host_ == nullptr || state_ == State::idle || state_ == State::stopped ||
      state_ == State::refused) {
    return;
  }

  // fix-net-host-stall-guest-drop-0143: once connected, the link waits out a hosting game that stands still (its
  // server thread stands still with it, loading or not): ClientConfig::host_silence_timeout_ms. A new attempt
  // (begin_attempt) starts again at timeout_ms.
  if (peer_ != nullptr && state_ == State::connected) {
    const auto want = static_cast<enet_uint32>(link_timeout_ms(config_));
    if (peer_->timeoutMinimum != want || peer_->timeoutMaximum != want) enet_peer_timeout(peer_, 0, want, want);
  }

  // fix-net-stall-drop-0143: a round that began late reads the socket before ENet judges the link (ENet checks its
  // time-outs first in enet_host_service); the time-outs go back when the round ends, however it ends.
  struct Serving {   // (Steam ways: client_intercept finds this client)
    explicit Serving(Client* c) { t_client = c; }
    ~Serving() { t_client = nullptr; }
  } serving{this};
  if (!late_round_) late_round_ = std::make_unique<LateRound>();
  late_round_->begin(host_, enet_time_get());
  struct RoundEnd {
    LateRound& round;
    ~RoundEnd() { round.end(enet_time_get()); }
  } round_end{*late_round_};

  ENetEvent event;
  std::uint32_t wait = wait_ms;
  // Bounded, so a flood from the server cannot keep service() from returning.
  for (std::uint32_t handled = 0; handled < config_.max_events_per_service &&
                                  enet_host_service(host_, &event, wait) > 0;
       ++handled) {
    wait = 0;
    switch (event.type) {
      case ENET_EVENT_TYPE_CONNECT:
        if (event.peer == peer_ && state_ == State::connecting) {
          steady_throttle(peer_);  // report 37: ENet's throttle never falls (enet_throttle.hpp)
          proto::Hello hello = config_.hello;
          if (hello_seeds_) hello.seeds = *hello_seeds_;  // (seed gate)
          last_receive_us_ = now_us();  // the server answered the connect
          // The token of our last place, shown before HELLO: with it the
          // server lets this connection take over our own quiet place.
          bool claimed = true;
          if (rejoin_token_) {
            claimed = send_raw(proto::RejoinClaim{*rejoin_token_}, proto::kChannelSession);
          }
          // Our key share for this connection (docs/protocol.md "Encrypted
          // traffic"); every server asks for the password and makes keys with it.
          key_pair_.emplace(proto::KeyPair::generate());
          hello.key_share = key_pair_->share();
          // Our number of the last session, so a restarted server gives it
          // back (protocol 10); none on the first join.
          if (player_number_ != 0) hello.previous_number = player_number_;
          hello_packet_.clear();
          if (claimed && proto::encode(hello, hello_packet_) == proto::Error::none &&
              send_packet(hello_packet_, proto::channel_of(hello))) {
            hello_sent_us_ = now_us();
            hello_name_ = hello.nickname;
            challenge_answered_ = false;
            host_id_.reset();
            state_ = State::handshaking;
          } else {
            end_attempt(DropReason::connection_lost);
          }
        }
        break;
      case ENET_EVENT_TYPE_RECEIVE:
        if (event.peer == peer_) {
          last_receive_us_ = now_us();
          if (cipher_ != nullptr) {
            // Encrypted: only what opens with the key counts. The one plain
            // answer left is REFUSED 6, wrong password, which the server
            // sends before it has keys (any other reason comes sealed) (anyone on the path could also just
            // drop our packets, so it gives nothing away).
            std::vector<std::uint8_t> plain;
            const std::span<const std::uint8_t> raw(event.packet->data,
                                                    event.packet->dataLength);
            proto::Message refused;
            if (cipher_->open(event.channelID, raw, plain) == proto::OpenError::none) {
              on_receive(plain.data(), plain.size(), event.channelID);
            } else if (state_ == State::handshaking &&
                       event.channelID == proto::kChannelSession &&
                       proto::decode(raw, refused) == proto::Error::none &&
                       std::holds_alternative<proto::Refused>(refused) &&
                       std::get<proto::Refused>(refused).reason ==
                           proto::RefuseReason::bad_password) {
              on_receive(raw.data(), raw.size(), event.channelID);
            } else if (event.channelID <= proto::kChannelOwnership &&
                       (state_ == State::connected ||
                        (state_ == State::handshaking && event.channelID != proto::kChannelSession))) {
              // fix-progress-loss-count-drops-0152: on a reliable channel ENet gave us this in the place of a message
              // of the server (an old connection of ours that the server still held sent it to this socket; ENet's
              // session number is 2 bits), so that message is lost for good. Joining again brings the whole state.
              // Before WELCOME too, but for the session channel (a plain answer there is dropped as before, and a
              // lost one ends in the handshake's own time-out): HOST and the snapshot may come before WELCOME, and
              // the one this took the place of would be missing from a game that is let in a moment later.
              ++rejected_;
              if (config_.log) config_.log("coop: net: a message from the server did not open; joining again");
              end_attempt(DropReason::connection_lost);
            } else {
              ++rejected_;
            }
          } else if (proto::Message stale;
                     state_ == State::handshaking && event.channelID != proto::kChannelSession &&
                     event.channelID <= proto::kChannelOwnership &&
                     proto::decode(std::span<const std::uint8_t>(event.packet->data, event.packet->dataLength),
                                   stale) != proto::Error::none) {
            // The same before our keys are made: the server says nothing on these channels before them, so what does
            // not even read as a message is an old connection's, in the place of one of this connection's.
            ++rejected_;
            if (config_.log) config_.log("coop: net: a message from the server did not open; joining again");
            end_attempt(DropReason::connection_lost);
          } else {
            on_receive(event.packet->data, event.packet->dataLength,
                       event.channelID);
          }
        }
        enet_packet_destroy(event.packet);
        break;
      case ENET_EVENT_TYPE_DISCONNECT:
        if (event.peer == peer_) {
          peer_ = nullptr;  // ENet has already reset it
          const bool to_small = event.data == kDisconnectSmallDatagrams;
          if (to_small) use_small_datagrams();
          if (event.data == kDisconnectHostEnded &&
              (state_ == State::handshaking || state_ == State::connected)) {
            refuse_for_good(proto::RefuseReason::host_ended);   // (the host's own stop: no tries, defaults-0130)
          } else if (state_ == State::connecting || state_ == State::handshaking ||
              state_ == State::connected) {
            end_attempt(to_small                          ? DropReason::small_path
                        : event.data == kDisconnectBacklog ? DropReason::backlog
                        : event.data == kDisconnectSendRefused ? DropReason::send_refused
                                                           : DropReason::connection_lost);
          }
        }
        break;
      case ENET_EVENT_TYPE_NONE:
        break;
    }
    if (state_ == State::refused || state_ == State::stopped) return;
  }

  const std::uint64_t now = now_us();
  switch (state_) {
    case State::connecting:
    case State::handshaking:
      // Held for the host's answer: the server's own time limit counts.
      if (elapsed(now, attempt_started_us_) >= ms_to_us(config_.handshake_timeout_ms) &&
          now >= held_until_us_) {
        end_attempt(DropReason::handshake_timeout);
      }
      break;
    case State::connected:
      if (now >= next_ping_us_) {
        send_raw(proto::Ping{now}, proto::kChannelSession);
        next_ping_us_ = now + ms_to_us(config_.ping_interval_ms);
      }
      check_join_timeouts(now);
      if (ring_moved_ && now >= next_ring_us_) send_ring(now);
      send_counts(false);
      service_peer_links();
      service_path_pair(now);
      break;
    case State::waiting_retry:
      if (now >= retry_at_us_) begin_attempt();
      break;
    case State::idle:
    case State::refused:
    case State::stopped:
      break;
  }
  if (peer_ != nullptr) {
    // ENet forgets to take thrown-away fragments off its count; past the cap
    // it would refuse (and never acknowledge) the server's packets.
    link_.mended_bytes += mend_waiting_data(*peer_);
    cap_resend_waits(*peer_, host_->serviceTime);
    link_.waiting_bytes = static_cast<std::uint32_t>(
        std::min<std::size_t>(peer_->totalWaitingData, 0xffffffffu));
    link_.round_trip_ms = peer_->roundTripTime;
    link_.loss_percent = static_cast<std::uint32_t>(
        static_cast<std::uint64_t>(peer_->packetLoss) * 100 / ENET_PEER_PACKET_LOSS_SCALE);
    link_.mtu = peer_->mtu;
    const std::size_t outgoing = outgoing_bytes(*peer_);
    link_.outgoing_bytes = static_cast<std::uint32_t>(std::min<std::size_t>(outgoing, 0xffffffffu));
    if ((state_ == State::handshaking || state_ == State::connected) &&
        full_datagrams_lost(path_mark_, *peer_, host_->serviceTime)) {
      use_small_datagrams();
      end_attempt(DropReason::small_path);
    } else if ((state_ == State::handshaking || state_ == State::connected) && outgoing > kMaxOutgoingBytes) {
      // Row 260: ENet would hold all we send to a server that takes less, without end; connect again.
      end_attempt(DropReason::backlog);
    }
  }
  enet_host_flush(host_);
}

void Client::use_small_datagrams() {
  small_datagrams_ = true;
  if (host_ != nullptr && host_->mtu > kSmallDatagramBytes) host_->mtu = kSmallDatagramBytes;
}

LinkInfo Client::link() const {
  LinkInfo out = link_;
  if (state_ == State::connecting || state_ == State::handshaking ||
      state_ == State::connected) {
    const std::uint64_t since = last_receive_us_ != 0 ? last_receive_us_ : attempt_started_us_;
    out.quiet_ms = static_cast<std::uint32_t>(
        std::min<std::uint64_t>(elapsed(now_us(), since) / 1000, 0xffffffffu));
  }
  return out;
}

void Client::on_receive(const std::uint8_t* data, std::size_t size,
                        std::uint8_t channel) {
  received_by_type_.add(std::span<const std::uint8_t>(data, size));
  lanes_.received(lane_of_type(size >= 2 ? static_cast<std::uint16_t>(data[0] | (data[1] << 8)) : 0), size);
  proto::Message message;
  if (proto::decode(std::span<const std::uint8_t>(data, size), message) !=
          proto::Error::none ||
      proto::check_received(message, proto::Sender::server, channel) !=
          proto::Error::none) {
    ++rejected_;
    return;
  }

  // The server pings from its side too; answer whenever there is a peer.
  // At most kPongBurst at once, then one per kPongIntervalUs: a PING flood
  // cannot fill the reliable send queue.
  if (const auto* ping = std::get_if<proto::Ping>(&message)) {
    const std::uint64_t now = now_us();
    const std::uint64_t due = std::max(pong_due_us_, now);
    if (due - now > (kPongBurst - 1) * kPongIntervalUs) {
      ++rejected_;
      return;
    }
    pong_due_us_ = due + kPongIntervalUs;
    send_raw(proto::Pong{ping->sender_time_us, now}, proto::kChannelSession);
    return;
  }

  if (state_ == State::handshaking) {
    if (const auto* welcome = std::get_if<proto::Welcome>(&message)) {
      // Only a server that made keys with us may let us in: a plain WELCOME
      // is an old build or someone answering for the server (no downgrade).
      if (cipher_ == nullptr) {
        refuse_unencrypted();
        return;
      }
      on_welcome(*welcome);
    } else if (const auto* host_id = std::get_if<proto::HostId>(&message)) {
      // design-perma-ban-0144: one HOST_ID per attempt, before its JOIN_CHALLENGE only; checked when that comes.
      if (host_id_ || challenge_answered_) {
        ++rejected_;
        return;
      }
      host_id_ = *host_id;
    } else if (const auto* challenge = std::get_if<proto::JoinChallenge>(&message)) {
      // One answer per connection: the proof is for this nonce only.
      if (challenge_answered_) {
        ++rejected_;
        return;
      }
      challenge_answered_ = true;
      if (!answer_challenge(*challenge, std::span<const std::uint8_t>(data, size))) {
        // A server that does not encrypt: never fall back to plain traffic
        // (someone on the path may have taken the key out).
        refuse_unencrypted();
      }
    } else if (const auto* knock = std::get_if<proto::JoinKnock>(&message)) {
      // Host approval (protocol 13): the password was right and the server
      // holds us until the host lets us in; wait as long as it says. Only on
      // a keyed connection (it came sealed, after our proof).
      if (cipher_ == nullptr || knock->wait_s == 0) {
        ++rejected_;
        return;
      }
      held_until_us_ = now_us() + static_cast<std::uint64_t>(knock->wait_s) * 1'000'000u + kKnockMarginUs;
      Event event;
      event.kind = EventKind::waiting_for_host;
      event.message = message;
      event.channel = channel;
      push(std::move(event));
    } else if (const auto* refused = std::get_if<proto::Refused>(&message)) {
      if (peer_ != nullptr) {
        enet_peer_disconnect_now(peer_, 0);
        peer_ = nullptr;
      }
      // Our own old connection may still hold the name for a moment (see
      // name_taken_retry_ms): ask again before giving up. Only a client that
      // was welcomed before or holds a rejoin token can have one; for any
      // other the holder is someone else (or a live twin) and waiting is
      // wasted: reported at once, so the menu's "name (2)" join follows. A
      // restarted game takes its place by its player key on the first HELLO.
      if (refused->reason == proto::RefuseReason::name_taken && (ever_welcomed_ || rejoin_token_) &&
          config_.name_taken_retry_for_ms != 0 && config_.name_taken_retry_ms != 0) {
        const std::uint64_t now = now_us();
        if (name_taken_since_us_ == 0) name_taken_since_us_ = now;
        if (elapsed(now, name_taken_since_us_) < ms_to_us(config_.name_taken_retry_for_ms)) {
          ++name_taken_retries_;
          retry_at_us_ = now + ms_to_us(std::max<std::uint32_t>(config_.name_taken_retry_ms,
                                                                kNameTakenRetryFloorMs));
          state_ = State::waiting_retry;
          return;
        }
      }
      name_taken_since_us_ = 0;
      Event event;
      note_end(event);   // (the way; up_ms stays 0: not welcomed on this connection)
      event.link = link();
      state_ = State::refused;
      event.kind = EventKind::refused;
      event.refuse_reason = refused->reason;
      event.reconnecting = ever_welcomed_;
      event.same_network_key = used_same_network_key_;
      event.world = refused->world;  // seed gate: what the host plays (wrong_world)
      push(std::move(event));
    } else if (channel == proto::kChannelProgress &&
               early_.size() < config_.max_early_messages) {
      // HOST and the snapshot may beat WELCOME (channels are not ordered
      // against each other): kept for right after it.
      early_.push_back(EarlyMessage{std::move(message), channel});
    } else {
      ++rejected_;  // nothing else is expected before the answer to HELLO
    }
    return;
  }

  if (state_ != State::connected) {
    ++rejected_;
    return;
  }
  if (peer_links_) peer_links_->heard(message);   // (Steam guest links: the server path's lateness, link check)
  on_connected_message(std::move(message), channel);
}

void Client::on_connected_message(proto::Message message, std::uint8_t channel) {
  // Steam guest links (peer_links.hpp): offers and ends are the links' own; a stream a link gave already is a double.
  if (const auto* offer = std::get_if<proto::PeerOffer>(&message)) {
    if (peer_links_) peer_links_->offer(*offer, player_number_);
    return;
  }
  if (const auto* end = std::get_if<proto::PeerEnd>(&message)) {
    if (peer_links_) peer_links_->end(*end);
    return;
  }
  if (const auto* path = std::get_if<proto::SteamPath>(&message)) {   // (Steam ways: the client's own)
    on_steam_path(*path);
    return;
  }
  if (peer_links_ && !peer_links_->fresh(message)) return;
  // rca-trial-bystander-0144 fix 5.1 + 5.3 (coop/protocol/scene_world.hpp): each sender's world as its sample names it
  // on the wire; its clock is not taken across worlds; then every scene as this game holds it ("~" + the other's).
  // design-sync-smoothness-0152 P2: PLAYER_SAMPLE comes order-free; a late one (older than the newest from its
  // sender) still goes on to presence, which places it by its stamp, but never sets this game's view of the sender.
  bool newest_sample = true;
  if (const auto* sample = std::get_if<proto::PlayerSample>(&message);
      sample != nullptr && sample->player_number <= proto::kMaxPlayers) {
    proto::SampleTime& newest = newest_sample_[sample->player_number];
    newest_sample = !proto::late_stamp(sample->time, newest);
    if (newest_sample && sample->time.server_time_us != 0) newest = sample->time;
  }
  if (const auto* sample = std::get_if<proto::PlayerSample>(&message);
      newest_sample && sample != nullptr && sample->scene && !sample->scene->empty() &&
      sample->player_number <= proto::kMaxPlayers) {
    world_of_[sample->player_number] = sample->scene->starts_with(proto::kRunWorldPrefix) ? 2 : 1;
  }
  if (const auto* time = std::get_if<proto::TimeOfDay>(&message);
      time != nullptr && time->player_number <= proto::kMaxPlayers && world_of_[time->player_number] != 0 &&
      (world_of_[time->player_number] == 2) != run_world_) {
    ++other_world_time_dropped_;
    return;
  }
  proto::scenes_from_wire(message, run_world_);
  // Race mode (coop/protocol/race.hpp): the host's setting, as the server relays it; the world stays ours.
  if (const auto* mods = std::get_if<proto::ModSettings>(&message)) {
    if (const auto race = proto::race_of(mods->settings)) race_ = *race;
  }
  // design-official-game-host-rows-0145: every LOBBY_BANS says whether this server has a hosting game (the game
  // still gets the page as before).
  if (const auto* bans = std::get_if<proto::LobbyBans>(&message)) {
    no_host_ = (bans->flags & proto::lobby_bans::no_host) != 0;
    flush_steam_here();
  }
  if (race_ && proto::race_private(message)) {
    ++race_dropped_;
    return;
  }
  // build-sync-net-lanes-0144 P1: ring lanes counted by sender; a ring says what never came (the lane lines' lost).
  if (const auto* ring = std::get_if<proto::EventRing>(&message)) {
    const auto lost = rings_.ring(*ring);
    for (std::size_t i = 0; i < lost.size(); ++i) {
      if (lost[i] != 0) lanes_.lost(lane_of_ring(static_cast<proto::RingLane>(i)), lost[i]);
    }
    return;
  }
  if (const auto ring_lane = proto::ring_lane_of(proto::type_of(message))) {
    if (const auto from = proto::sender_of(message)) rings_.received(*from, *ring_lane);
  }
  if (const auto* sample = std::get_if<proto::PlayerSample>(&message);
      newest_sample && sample != nullptr && sample->scene) {
    rings_.scene(sample->player_number, *sample->scene);
  }
  // P2: its sync switch is off here (after the ring count: it came, so it is no loss).
  if (switched_off(proto::type_of(message))) {
    lanes_.off(lane_of(proto::type_of(message)));
    return;
  }
  if (own_file_ && proto::own_file_private(message)) {  // (after the ring count: it came, so it is no loss)
    ++own_file_dropped_;
    return;
  }
  if (const auto* pong = std::get_if<proto::Pong>(&message)) {
    // Only an echo of a PING sent on this connection counts.
    const std::uint64_t now = now_us();
    if (pong->ping_sender_time_us < hello_sent_us_ || pong->ping_sender_time_us > now) {
      ++rejected_;
      return;
    }
    if (auto sample = clock_sample(pong->ping_sender_time_us,
                                   pong->receiver_time_us, now)) {
      const auto before = clock_.offset_us();
      clock_.add(*sample);
      clock_watch_.on_offset(before, clock_.offset_us());  // design-sync-smoothness-0152 P0
    } else {
      ++rejected_;
    }
    return;
  }

  if (const auto* ack = std::get_if<proto::FlagDeltaAck>(&message)) {
    on_count_ack(*ack, channel);
    return;
  }
  if (const auto* delta = std::get_if<proto::FlagDelta>(&message)) {
    if (!is_host()) {
      ++rejected_;
      return;
    }
    if (!take_count(*delta)) return;  // answered already, or on its way in our game
  }

  if (const auto* token = std::get_if<proto::RejoinToken>(&message)) {
    rejoin_token_ = token->token;  // kept for the next connection
    return;
  }

  // The server took us out: kicked or banned (the Lobby, protocol 11), or a public game's mods gate (mods_differ).
  // It closes the connection next; we stop here and do not join again by ourselves, whatever the reason: a server
  // sends REFUSED only right before it closes. fix-owner-online-kick-rejoin-loop-0152: only kicked and banned counted
  // here, so a player closed for its mods saw a lost connection, rejoined, was let in and closed again 20 s later,
  // over and over, and was never told why.
  if (const auto* refused = std::get_if<proto::Refused>(&message)) {
    if (config_.log) {
      config_.log("coop: net: the server took this game out of the session (REFUSED " +
                  std::to_string(static_cast<unsigned>(refused->reason)) + ": " +
                  std::string(refuse_reason_text(refused->reason)) + "): no rejoin by itself");
    }
    Event event;
    note_end(event);   // (state_ still connected)
    event.link = link();
    // A kick's or ban's why: the server says it in its own chat line right before (server/session.cpp apply_lobby), on
    // the same channel, so in order. Only that line ("you were kicked by ...", "you were taken out: ..."), just now: an
    // older server sends none, and any other line of the server's is not this end's why.
    if (server_said_us_ != 0 && server_said_.starts_with("you were ") &&
        elapsed(now_us(), server_said_us_) < ms_to_us(kServerSaidFreshMs)) {
      event.text = server_said_;
    }
    if (peer_ != nullptr) {
      enet_peer_disconnect_now(peer_, 0);
      peer_ = nullptr;
    }
    players_.clear();
    clear_shared();
    early_.clear();
    state_ = State::refused;
    event.kind = EventKind::refused;
    event.refuse_reason = refused->reason;
    event.taken_out = true;
    event.same_network_key = used_same_network_key_;
    push(std::move(event));
    return;
  }

  if (std::holds_alternative<proto::Welcome>(message) ||
      std::holds_alternative<proto::JoinChallenge>(message)) {
    ++rejected_;  // the handshake is over
    return;
  }

  std::optional<Event> room;
  if (!apply_room(message, channel, room)) {
    ++rejected_;
    return;
  }
  if (!room) {
    if (const auto* join = std::get_if<proto::JoinPartner>(&message);
        join != nullptr && join->kind != proto::JoinKind::request &&
        (!our_join_ || join->request_id != our_join_->request_id ||
         join->player_number != our_join_->player)) {
      ++stale_join_;  // an answer to a request that is no longer open
      return;
    }
    if (!apply_shared(message, channel, room)) {
      ++rejected_;
      return;
    }
  }
  // The watcher takes the join snapshot from here, not from the flag_snapshot event: the same totals in both.
  if (auto* part = std::get_if<proto::FlagSnapshot>(&message)) add_owed(part->flags);
  Event event;
  event.kind = EventKind::message;
  event.message = std::move(message);
  event.channel = channel;
  push(std::move(event));
  if (room) push(std::move(*room));
}

const Player* Client::find_player(std::uint8_t number) const {
  for (const Player& p : players_) {
    if (p.number == number) return &p;
  }
  return nullptr;
}

Player* Client::player_entry(std::uint8_t number) {
  for (Player& p : players_) {
    if (p.number == number) return &p;
  }
  return nullptr;
}

bool Client::apply_room(const proto::Message& message, std::uint8_t channel,
                        std::optional<Event>& out) {
  Event event;
  event.channel = channel;
  if (const auto* joined = std::get_if<proto::PlayerJoined>(&message)) {
    if (joined->player_number == player_number_) return false;
    Player player;
    player.number = joined->player_number;
    player.nickname = joined->nickname;
    if (Player* known = player_entry(joined->player_number)) {
      *known = std::move(player);  // a leave we never heard of: a new player
    } else {
      const auto at = std::find_if(players_.begin(), players_.end(),
                                   [&](const Player& p) { return p.number > player.number; });
      players_.insert(at, std::move(player));
    }
    event.kind = EventKind::player_joined;
    event.player = joined->player_number;
    event.nickname = joined->nickname;
    // The newcomer has not seen what we wear.
    if (const Player* self = find_player(player_number_); self && self->equipment) {
      send_raw(proto::PlayerEquip{proto::kPlayerSelf, *self->equipment},
               proto::channel_of(proto::MessageType::player_equip));
    }
  } else if (const auto* left = std::get_if<proto::PlayerLeft>(&message)) {
    const Player* known = find_player(left->player_number);
    if (known == nullptr || known->self) return false;
    event.kind = EventKind::player_left;
    event.player = left->player_number;
    event.nickname = known->nickname;
    event.leave_reason = left->reason;
    std::erase_if(players_, [&](const Player& p) { return p.number == left->player_number; });
    rings_.forget(left->player_number);
    if (left->player_number <= proto::kMaxPlayers) {
      world_of_[left->player_number] = 0;
      newest_sample_[left->player_number] = {};
    }
    std::erase_if(their_joins_, [&](const OpenJoin& j) { return j.player == left->player_number; });
  } else if (const auto* status = std::get_if<proto::PlayerStatus>(&message)) {
    Player* known = player_entry(status->player_number);
    if (known == nullptr || known->self) return false;
    known->status = status->flags;
    event.kind = EventKind::player_status;
    event.player = status->player_number;
    event.status_flags = status->flags;
  } else if (const auto* equip = std::get_if<proto::PlayerEquip>(&message)) {
    Player* known = player_entry(equip->player_number);
    if (known == nullptr || known->self) return false;
    known->equipment = proto::merge_equipment(known->equipment.value_or(proto::Equipment{}),
                                              equip->equipment);
    event.kind = EventKind::player_equip;
    event.player = equip->player_number;
    event.equipment = *known->equipment;
  } else if (const auto* name = std::get_if<proto::PlayerName>(&message)) {
    Player* known = player_entry(name->player_number);
    if (known == nullptr) return false;
    event.kind = EventKind::player_renamed;
    event.player = name->player_number;
    event.nickname = name->nickname;
    event.text = known->nickname;
    known->nickname = name->nickname;
    if (known->self) {  // the server's answer, one for each name asked, in order
      if (!names_asked_.empty()) {
        event.rename_refused = names_asked_.front() != name->nickname;
        names_asked_.pop_front();
      }
      if (names_asked_.empty()) config_.hello.nickname = name->nickname;  // the next join asks for this one
    }
  } else if (const auto* chat = std::get_if<proto::Chat>(&message)) {
    // (player 0: the server's own line, a vote or a kick: fix-public-automod-0144)
    const Player* known = find_player(chat->player_number);
    if (chat->player_number != proto::kPlayerSelf && (known == nullptr || known->self)) return false;
    event.kind = EventKind::chat;
    event.player = chat->player_number;
    event.text = chat->text;
    if (chat->player_number == proto::kPlayerSelf) {   // (fix-client-disconnect-why-0152: a kick's why, refused below)
      server_said_ = chat->text;
      server_said_us_ = now_us();
    }
  } else if (const auto* whisper = std::get_if<proto::Whisper>(&message)) {
    const Player* known = find_player(whisper->player_number);
    if (known == nullptr || known->self) return false;
    event.kind = EventKind::whisper;
    event.player = whisper->player_number;
    event.whisper_to = whisper->target;
    event.text = whisper->text;
  } else {
    return true;  // not a room message
  }
  out = std::move(event);
  return true;
}

void Client::on_welcome(const proto::Welcome& welcome) {
  const std::uint64_t now = now_us();
  state_ = State::connected;
  welcomed_us_ = now;
  player_number_ = welcome.player_number;
  welcome_server_us_ = welcome.server_time_us;
  const std::uint32_t tries_before = failed_attempts_;   // (the reconnected event's count)
  failed_attempts_ = 0;
  server_said_.clear();
  server_said_us_ = 0;
  name_taken_since_us_ = 0;

  players_.clear();
  clear_shared();
  rings_.clear();  // a new connection: the server counts our ring and its drops anew
  ring_sent_ = {};
  steam_here_sent_ = 0;   // (Steam ways: told again on each connection, after its HOST: flush_steam_here)
  ring_moved_ = false;
  next_ring_us_ = now + ms_to_us(config_.ring_interval_ms);
  Player self;
  self.number = welcome.player_number;
  self.nickname = hello_name_;
  self.self = true;
  players_.push_back(std::move(self));
  for (const proto::PlayerInfo& info : welcome.players) {
    if (info.number == welcome.player_number) continue;  // the codec refuses it
    Player player;
    player.number = info.number;
    player.nickname = info.nickname;
    players_.push_back(std::move(player));
  }
  std::sort(players_.begin(), players_.end(),
            [](const Player& a, const Player& b) { return a.number < b.number; });

  // HELLO out and WELCOME back are a first round trip: a rough first sample
  // until the PINGs give better ones.
  clock_.reset();
  used_offset_.reset();  // a new estimate: maybe another server's clock; its first offset is taken at once
  clock_watch_.restart();
  if (auto sample = welcome_sample(hello_sent_us_, welcome.server_time_us, now)) {
    clock_.add(*sample);
  }
  next_ping_us_ = now;  // the first PING goes out in this service()

  Event event;
  event.kind = ever_welcomed_ ? EventKind::reconnected : EventKind::welcomed;
  event.welcome = welcome;
  event.tries = std::max(tries_before, 1u);   // (the drop itself counted as one: this try's number)
  ever_welcomed_ = true;
  push(std::move(event));

  // A name set while this HELLO was out (set_nickname): the session is told now.
  names_asked_.clear();
  if (config_.hello.nickname != hello_name_ && send(proto::PlayerName{proto::kPlayerSelf, config_.hello.nickname})) {
    names_asked_.push_back(config_.hello.nickname);
  }

  std::vector<EarlyMessage> early = std::move(early_);
  early_.clear();
  for (EarlyMessage& e : early) on_connected_message(std::move(e.message), e.channel);
}

std::optional<Event> Client::next_event() {
  if (events_.empty()) return std::nullopt;
  Event event = std::move(events_.front());
  events_.pop_front();
  return event;
}

bool Client::send(const proto::Message& message) {
  if (const auto* load = std::get_if<proto::FlagLoad>(&message)) {
    // Our game has the host's save loads up to this one: its count changes from here on are made after them.
    if (load->room == count_room_) made_load_ = std::max(made_load_, load->load);
  } else if (const auto* ack = std::get_if<proto::FlagDeltaAck>(&message)) {
    // Our game has added it, whether the ack can go now or not.
    CountTaken& taken = taken_[{ack->stream, key_of(ack->entry)}];
    if (ack->seq >= taken.seq) taken = {ack->seq, true};
    if (owed_.contains(key_of(ack->entry))) {  // its total, as every total we state (take_unsent)
      proto::FlagDeltaAck stated = *ack;
      take_unsent(stated.entry);
      return send_on(stated, proto::channel_of(message));
    }
  }
  return send_on(message, proto::channel_of(message));
}

bool Client::send_on(const proto::Message& message, std::uint8_t channel) {
  // fix-event-start-not-kept-0144: each false says why (last_send_refusal), so a caller can keep or explain it.
  last_check_error_ = proto::Error::none;
  if (state_ != State::connected) {
    last_refusal_ = SendRefusal::not_connected;
    return false;
  }
  // The same check the server makes on what it receives: a client may send
  // this type, on this channel, with 0 in its player field.
  if (const auto error = proto::check_received(message, proto::Sender::client, channel);
      error != proto::Error::none) {
    last_refusal_ = SendRefusal::check;
    last_check_error_ = error;
    return false;
  }
  // build-sync-net-lanes-0144 P1: over the send cap the least needed lanes wait for the next (lanes.hpp).
  const Lane lane = lane_of(proto::type_of(message));
  if (switched_off(proto::type_of(message))) {  // P2: its sync switch is off
    lanes_.off(lane);
    last_refusal_ = SendRefusal::switched_off;
    return false;
  }
  if (const auto stamp = proto::stamp_only(message); stamp && !stamp_is_sure(*stamp)) {
    last_refusal_ = SendRefusal::clock;  // unreliable: the stream's next sample replaces it
    return false;
  }
  if (sheddable(message) && !budget_.allow(shed_tier(lane), now_us())) {
    lanes_.skipped(lane);
    last_refusal_ = SendRefusal::over_budget;
    return false;
  }
  // rca-trial-bystander-0144 fix 5.1: the scenes as the wire has them (a run's "T~" + name); a copy only when one changes.
  std::optional<proto::Message> wire;
  if (proto::scenes_change_to_wire(message, run_world_)) {
    wire = message;
    proto::scenes_to_wire(*wire, run_world_);
  }
  const proto::Message& out = wire ? *wire : message;
  if (!send_raw(out, channel)) return false;  // it says why: check (the body's own check, in encode) or link
  last_refusal_ = SendRefusal::none;
  if (peer_links_) peer_links_->send(out);   // (Steam guest links: the three streams also by each link)
  if (const auto* sample = std::get_if<proto::PlayerSample>(&message); sample != nullptr && sample->scene) {
    rings_.scene(0, *sample->scene);
  }
  if (const auto* mods = std::get_if<proto::ModSettings>(&message)) {  // the host's own race setting
    if (const auto race = proto::race_of(mods->settings)) race_ = *race;
  }
  if (const auto* status = std::get_if<proto::PlayerStatus>(&message)) {
    if (Player* self = player_entry(player_number_)) self->status = status->flags;
  }
  if (const auto* equip = std::get_if<proto::PlayerEquip>(&message)) {
    if (Player* self = player_entry(player_number_)) {
      self->equipment = proto::merge_equipment(self->equipment.value_or(proto::Equipment{}),
                                               equip->equipment);
    }
  }
  return true;
}

bool Client::set_nickname(const std::string& nickname) {
  std::vector<std::uint8_t> bytes;
  const proto::PlayerName change{proto::kPlayerSelf, nickname};
  if (proto::encode(change, bytes) != proto::Error::none) return false;
  if (nickname == config_.hello.nickname) return true;
  config_.hello.nickname = nickname;
  if (state_ == State::connected && send(change)) names_asked_.push_back(nickname);
  return true;
}

bool Client::send_chat(std::string_view text) {
  const std::size_t chars = utf8_chars(text);
  if (chars == 0 || chars > kMaxChatChars) return false;
  return send(proto::Chat{proto::kPlayerSelf, std::string(text)});
}

bool Client::send_whisper(std::uint8_t number, std::string_view text) {
  const std::size_t chars = utf8_chars(text);
  if (chars == 0 || chars > kMaxChatChars) return false;
  const Player* to = find_player(number);
  if (to == nullptr || to->self) return false;
  return send(proto::Whisper{proto::kPlayerSelf, number, std::string(text)});
}

void Client::refuse_unencrypted() { refuse_for_good(proto::RefuseReason::not_encrypted); }

void Client::refuse_for_good(proto::RefuseReason reason) {
  Event event;
  note_end(event);   // (state_ still the one that ended)
  event.link = link();
  if (peer_ != nullptr) {
    enet_peer_disconnect_now(peer_, 0);
    peer_ = nullptr;
  }
  if (reason == proto::RefuseReason::host_ended) {   // (as a kick: the room is gone)
    players_.clear();
    clear_shared();
    early_.clear();
  }
  state_ = State::refused;
  event.kind = EventKind::refused;
  event.refuse_reason = reason;
  event.reconnecting = ever_welcomed_;
  push(std::move(event));
}

bool Client::answer_challenge(const proto::JoinChallenge& challenge,
                              std::span<const std::uint8_t> packet) {
  if (!challenge.key_share || !key_pair_) return false;
  // No password typed and a host on this network: the same-network key (row
  // 251), for every way a game joins (the menus, coop.ini, the launcher's
  // variables, a rejoin).
  unsigned char b[4];
  std::memcpy(b, &address_host_, 4);   // (ENet's form: the bytes in network order)
  const std::string password(proto::answer_password(
      config_.join_password, (std::uint32_t{b[0]} << 24) | (std::uint32_t{b[1]} << 16) |
                                 (std::uint32_t{b[2]} << 8) | std::uint32_t{b[3]}));
  used_same_network_key_ = password == proto::kSameNetworkPassword;
  std::optional<proto::TrafficKeys> keys =
      proto::derive_traffic_keys(*key_pair_, *challenge.key_share, password,
                                 hello_packet_, packet, /*is_server=*/false);
  const proto::JoinProofBytes proof = proto::join_proof(
      password, challenge.nonce, key_pair_->share(), *challenge.key_share);
  const proto::KeyShare own_share = key_pair_->share();
  key_pair_.reset();
  hello_packet_.clear();
  if (!keys) return false;
  // design-perma-ban-0144: a HOST_ID signed for this very join (our share as sent, the server's as got): our player id
  // for that host, signed for this join, sealed under its own subkey, right before the proof. Then no raw key goes
  // out (a new host never learns it); a server without a HOST_ID (or one that does not check) gets the raw key.
  bool sent_id = false;
  if (host_id_ && config_.player_secret &&
      proto::host_join_signed(host_id_->host_key, host_id_->signature, challenge.nonce, own_share,
                              *challenge.key_share)) {
    std::vector<proto::PcHardened> none;
    std::vector<proto::PcPart> parts;
    if (config_.pc_parts) parts = config_.pc_parts(host_id_->host_key);
    proto::PlayerIdBody body = proto::make_player_id(*config_.player_secret, host_id_->host_key, challenge.nonce,
                                                     own_share, *challenge.key_share, none,
                                                     config_.old_player_key ? config_.old_player_key : config_.player_key);
    for (const proto::PcPart& p : parts) {
      if (body.pcs.size() < proto::kMaxPcParts) body.pcs.push_back(p);
    }
    std::vector<std::uint8_t> plain = proto::player_id_bytes(body);
    sent_id = send_raw(proto::PlayerId{proto::seal_player_id(keys->send, plain)}, proto::kChannelSession);
    std::fill(plain.begin(), plain.end(), std::uint8_t{0});
    if (config_.log) config_.log("coop: player id sent for this host (PC id: " + std::to_string(body.pcs.size()) + " parts)");
  } else if (host_id_ && config_.log) {
    config_.log("coop: the server's host id does not check: joining as an older game would");
  }
  host_id_.reset();
  // The proof goes out plain (the server needs it to make its keys); from
  // the next packet on, everything is sealed.
  proto::JoinProof answer{proof};
  // The Lobby: our player key, sealed with a key from this connection's
  // client-to-server key (nobody on the way reads it). Not with a PLAYER_ID: that carries the key's proof instead.
  if (config_.player_key && !sent_id) answer.player_key = proto::seal_player_key(keys->send, *config_.player_key);
  const bool sent = send_raw(answer, proto::kChannelSession);
  cipher_ = std::make_unique<proto::TrafficCipher>(*keys);
  keys->wipe();
  return sent;
}

bool Client::send_raw(const proto::Message& message, std::uint8_t channel) {
  if (race_ && proto::race_private(message)) {  // race mode: kept in our game, done as far as the caller goes
    ++race_dropped_;
    return true;
  }
  if (own_file_ && proto::own_file_private(message)) {  // the player's own file: the same
    ++own_file_dropped_;
    return true;
  }
  std::vector<std::uint8_t> bytes;
  // fix-event-start-not-kept-0144: check_received checks the type, channel and sender; a body's own values (an
  // empty DUNGEON_EVENT scene: bad value) are checked here by encode, so that refusal is a check, not a link error.
  if (const auto error = proto::encode(message, bytes); error != proto::Error::none) {
    last_refusal_ = SendRefusal::check;
    last_check_error_ = error;
    return false;
  }
  if (!send_packet(bytes, channel)) {
    last_refusal_ = SendRefusal::link;
    return false;
  }
  return true;
}

bool Client::send_packet(std::span<const std::uint8_t> plain, std::uint8_t channel) {
  if (peer_ == nullptr) return false;
  std::optional<std::vector<std::uint8_t>> sealed;
  std::span<const std::uint8_t> bytes = plain;
  if (cipher_ != nullptr) {
    sealed = cipher_->seal(channel, plain);
    if (!sealed) return false;
    bytes = *sealed;
  }
  const std::uint16_t type = plain.size() >= 2 ? static_cast<std::uint16_t>(plain[0] | (plain[1] << 8)) : 0;
  const std::uint32_t flags = packet_flags(channel, type);
  if ((flags & ENET_PACKET_FLAG_RELIABLE) == 0 && link_.outgoing_bytes > kSlowPeerBytes) {
    // Row 260: a backlog to the server: an unreliable message (the next one replaces it) is not queued.
    ++link_.unreliable_skipped;
    ++skipped_untaken_;
    return false;
  }
  ENetPacket* packet = enet_packet_create(bytes.data(), bytes.size(), flags);
  if (packet == nullptr) return false;
  if (enet_peer_send(peer_, channel, packet) != 0) {
    enet_packet_destroy(packet);
    return false;
  }
  link_.outgoing_bytes = static_cast<std::uint32_t>(
      std::min<std::size_t>(std::size_t{link_.outgoing_bytes} + bytes.size(), 0xffffffffu));
  link_.largest_sent = std::max<std::uint32_t>(link_.largest_sent,
                                               static_cast<std::uint32_t>(bytes.size()));
  sent_by_type_.add(plain);
  lanes_.sent(lane_of_type(type), bytes.size());
  budget_.charge(bytes.size(), now_us());
  if (const auto ring = proto::ring_lane_of(static_cast<proto::MessageType>(type))) {
    ++ring_sent_[static_cast<std::size_t>(*ring)];
    ring_moved_ = true;
  }
  return true;
}

void Client::send_ring(std::uint64_t now) {
  proto::EventRing ring;
  for (std::size_t i = 0; i < ring_sent_.size(); ++i) {
    ring.lanes.push_back({static_cast<std::uint8_t>(i), ring_sent_[i]});
  }
  if (send_raw(ring, proto::kChannelSession)) ring_moved_ = false;
  next_ring_us_ = now + ms_to_us(config_.ring_interval_ms);
}

Traffic Client::traffic() {
  Traffic out;
  out.sent = sent_by_type_.take();
  out.received = received_by_type_.take();
  out.refused = rejected_ - rejected_taken_;  // rejected_ only grows
  rejected_taken_ = rejected_;
  out.skipped = skipped_untaken_;  // (link_.unreliable_skipped starts again at each connection)
  out.lanes = lanes_.take();
  skipped_untaken_ = 0;
  return out;
}

void Client::push(Event event) {
  if (event.kind == EventKind::refused) event.from_menu = config_.from_menu;
  events_.push_back(std::move(event));
}

bool Client::is_other_player(std::uint8_t number) const {
  const Player* known = find_player(number);
  return known != nullptr && !known->self;
}

bool Client::is_host() const {
  return state_ == State::connected && host_number_ != 0 &&
         host_number_ == player_number_;
}

std::optional<proto::FlagEntry> Client::find_flag(const FlagKey& key) const {
  const auto it = flags_.find(key);
  if (it == flags_.end()) return std::nullopt;
  return it->second;
}

void Client::store_flags(std::span<const proto::FlagEntry> flags) {
  // The table holds values; a count delta is a change, never a value.
  for (const proto::FlagEntry& flag : flags) {
    if (flag.kind != proto::FlagKind::count_delta) flags_[key_of(flag)] = flag;
  }
}

void Client::clear_shared() {
  flags_.clear();
  synced_ = false;
  snapshot_flags_.clear();
  snapshot_next_ = 0;
  snapshot_count_ = 0;
  our_join_.reset();
  their_joins_.clear();
  pending_.clear();
  // What is owed is kept for the same room (on_room). A change taken as host that our game had not added yet is not
  // (its watcher forgets it at the reconnect): its player sends it again.
  room_in_ = false;
  for (auto& [key, owed] : owed_) owed.sent = false;
  std::erase_if(taken_, [](const auto& t) { return !t.second.added; });
  resets_sent_ = 0;
  reset_counts_.clear();
  host_number_ = 0;
  held_host_ = false;
  no_host_ = false;   // a new session: its server says again (LOBBY_BANS at join)
  race_ = false;  // a new session: off until its host's settings say on
}

void Client::settle_pending(std::span<const proto::FlagEntry> flags) {
  for (const proto::FlagEntry& flag : flags) {
    pending_.erase(key_of(flag));
  }
}

bool Client::on_host(std::uint8_t number) {
  if (number == host_number_) return false;
  host_number_ = number;
  flush_steam_here();   // (Steam ways: the first HOST of a connection)
  reset_counts_.clear();
  if (number != player_number_) taken_.clear();  // the new host's from here
  for (auto& [key, owed] : owed_) owed.sent = false;
  send_counts(false);  // to the new host; as host ourselves, after our snapshot
  if (pending_.empty()) return true;
  std::vector<proto::FlagEntry> list;
  list.reserve(pending_.size());
  for (const auto& entry : pending_) list.push_back(entry.second);
  if (number == player_number_) {
    // We are the truth now: what our game asked for is what it keeps.
    if (send_flags(list, true)) {
      store_flags(list);
      pending_.clear();
    }
  } else {
    send_flags(list, false);  // still pending until the new host answers
  }
  return true;
}

void Client::take_held_host(std::uint8_t channel) {
  if (!std::exchange(held_host_, false) || !on_host(player_number_)) return;
  Event event;
  event.channel = channel;
  event.kind = EventKind::host_changed;
  event.player = player_number_;
  push(std::move(event));
}

void Client::owe_count(const proto::FlagEntry& delta) {
  if (delta.value == 0) return;
  const FlagKey key = key_of(delta);
  OwedCount& owed = owed_[key];
  if (owed.seq == 0) {
    next_count(owed, made_load_, delta.value);
    return;
  }
  if (!owed.later.empty() && owed.later.back().load == made_load_) {
    owed.later.back().change = add_delta(owed.later.back().change, delta.value);
    if (owed.later.back().change == 0) owed.later.pop_back();
  } else {
    owed.later.push_back({made_load_, delta.value});
  }
}

void Client::next_count(OwedCount& owed, std::uint32_t load, std::uint32_t change) {
  while (count_stream_ == 0) count_stream_ = proto::os_random_u64();
  owed.seq = ++count_seq_;
  owed.load = load;
  owed.change = change;
  owed.sent = false;
}

std::int32_t Client::count_owed(const FlagKey& key) const {
  const auto it = owed_.find(key);
  if (it == owed_.end()) return 0;
  std::uint32_t sum = it->second.change;
  for (const auto& later : it->second.later) sum = add_delta(sum, later.change);
  return static_cast<std::int32_t>(sum);
}

void Client::add_owed(std::vector<proto::FlagEntry>& flags) const {
  if (owed_.empty()) return;
  for (proto::FlagEntry& flag : flags) {
    if (flag.kind != proto::FlagKind::int32 || max_counts_.contains(key_of(flag))) continue;
    flag.value = add_delta(flag.value, static_cast<std::uint32_t>(count_owed(key_of(flag))));
  }
}

void Client::take_unsent(proto::FlagEntry& flag) const {
  if (flag.kind != proto::FlagKind::int32) return;
  const auto it = owed_.find(key_of(flag));
  if (it == owed_.end()) return;
  // Sent on this connection, it reaches the server before this total does. The rest the server adds when it comes.
  std::uint32_t unsent = it->second.seq != 0 && !it->second.sent ? it->second.change : 0;
  for (const auto& later : it->second.later) unsent = add_delta(unsent, later.change);
  flag.value = static_cast<std::uint32_t>(static_cast<std::int32_t>(flag.value) - static_cast<std::int32_t>(unsent));
}

void Client::send_counts(bool again) {
  // Not before this connection's room is known (a change of another room's is not this one's). As host too, and
  // before our table and totals (take_unsent): the server adds ours to the value it has.
  if (owed_.empty() || state_ != State::connected || !room_in_ || host_number_ == 0) return;
  const std::uint64_t now = now_us();
  for (auto& [key, owed] : owed_) {
    if (!again && owed.sent && elapsed(now, owed.sent_us) < ms_to_us(kCountResendMs)) continue;
    const proto::FlagDelta delta{proto::kPlayerSelf, count_stream_, owed.seq, owed.load,
                                 proto::FlagEntry{key, proto::FlagKind::count_delta, owed.change}};
    owed.sent = send_raw(delta, proto::kChannelProgress);
    owed.sent_us = now;
  }
}

void Client::on_room(std::uint32_t room) {
  if (room != count_room_ && room_in_ && is_host()) {
    // The server renewed the room as it heard our game id (another playthrough than its last session's): what we owe
    // since we came in is this room's too, and our table was stated without the part not sent (take_unsent).
    for (auto& [key, owed] : owed_) {
      owed.load = 0;
      owed.sent = false;
      for (auto& later : owed.later) later.load = 0;
    }
    count_room_ = room;
    made_load_ = 0;
  } else if (room != count_room_) {
    // Another session (or the server started again): its host's counts are as they are. With no room before this one,
    // what is owed was made since we came in, just before the server named it.
    if (count_room_ != 0) {
      owed_.clear();
      taken_.clear();
    }
    count_room_ = room;
    made_load_ = 0;
  }
  room_in_ = true;
  send_counts(false);
}

void Client::on_count_ack(const proto::FlagDeltaAck& ack, std::uint8_t channel) {
  const FlagKey key = key_of(ack.entry);
  const auto it = owed_.find(key);
  if (ack.stream != count_stream_ || it == owed_.end() || it->second.seq != ack.seq) return;  // settled already
  OwedCount& owed = it->second;
  if (owed.later.empty()) {
    owed_.erase(it);
  } else {
    const OwedCount::Later later = owed.later.front();
    owed.later.pop_front();
    next_count(owed, later.load, later.change);
    send_counts(false);
  }
  // As host our game is the count: the server's total here is from before what our game added and stated since (a
  // player's change taken while this ack was on its way went out of our game again, for good).
  if (ack.entry.kind != proto::FlagKind::int32 || is_host()) return;
  // The total with it: our game took the last one (a rejoin's snapshot) as without it.
  const std::array<proto::FlagEntry, 1> total{ack.entry};
  store_flags(total);
  Event event;
  event.channel = channel;
  event.kind = EventKind::flag_state;
  event.player = host_number_;
  event.flags = {ack.entry};
  add_owed(event.flags);
  push(std::move(event));
}

bool Client::take_count(const proto::FlagDelta& delta) {
  const FlagKey key = key_of(delta.entry);
  const auto answer = [&] {
    // No total: the server puts in its own, which has all we stated and every change of ours it added since.
    send_raw(proto::FlagDeltaAck{delta.player_number, delta.stream, delta.seq,
                                 proto::FlagEntry{key, proto::FlagKind::count_delta, 0}},
             proto::kChannelProgress);
  };
  CountTaken& taken = taken_[{delta.stream, key}];
  if (delta.seq <= taken.seq) {
    if (taken.added) answer();
    return false;  // else our game answers once it has added it
  }
  if (const auto reset = reset_counts_.find(key); reset != reset_counts_.end() && delta.load < reset->second) {
    // It crossed our save load's FLAG_RESET: made in the game that load replaced, for everyone.
    taken = {delta.seq, true};
    answer();
    return false;
  }
  taken = {delta.seq, false};
  return true;
}

bool Client::send_flags(std::span<const proto::FlagEntry> flags, bool as_state) {
  // Every part is checked first, so a refused one sends nothing at all.
  std::vector<proto::Message> messages;
  for (std::size_t at = 0; at < flags.size(); at += proto::kMaxFlagEntries) {
    const auto part = flags.subspan(at, std::min(proto::kMaxFlagEntries, flags.size() - at));
    std::vector<proto::FlagEntry> list(part.begin(), part.end());
    proto::Message message;
    if (as_state) {
      message = proto::FlagState{proto::kPlayerSelf, std::move(list)};
    } else {
      message = proto::FlagSet{proto::kPlayerSelf, std::move(list)};
    }
    if (proto::check_received(message, proto::Sender::client,
                              proto::kChannelProgress) != proto::Error::none) {
      return false;
    }
    messages.push_back(std::move(message));
  }
  for (const proto::Message& message : messages) {
    if (!send_raw(message, proto::kChannelProgress)) return false;
  }
  return true;
}

bool Client::set_flags(std::span<const proto::FlagEntry> flags) {
  if (flags.empty()) return false;
  // One entry per (hash, index) with the last value given, in first-seen order. A count's changes add up, apart from
  // its total: a host's game gives both (its own change, then the total that has it).
  std::vector<proto::FlagEntry> list;
  std::vector<proto::FlagEntry> deltas;
  std::map<FlagKey, std::size_t> seen;
  std::map<FlagKey, std::size_t> seen_deltas;
  for (const proto::FlagEntry& flag : flags) {
    if (!valid_flag(flag)) return false;
    if (is_delta(flag)) {
      const auto [it, fresh] = seen_deltas.try_emplace(key_of(flag), deltas.size());
      if (fresh) {
        deltas.push_back(flag);
      } else {
        deltas[it->second].value = add_delta(deltas[it->second].value, flag.value);
      }
      continue;
    }
    const auto [it, fresh] = seen.try_emplace(key_of(flag), list.size());
    if (fresh) {
      list.push_back(flag);
    } else {
      list[it->second] = flag;
    }
  }
  // Count changes are owed until settled, also when made (or handed over) in a drop, and as host: sent before the
  // totals below.
  for (const proto::FlagEntry& flag : deltas) owe_count(flag);
  send_counts(false);
  if (state_ != State::connected) return false;
  if (list.empty()) return true;
  const bool host = is_host();
  if (host) {
    for (proto::FlagEntry& flag : list) take_unsent(flag);
  }
  if (!send_flags(list, host)) return false;
  if (host) {
    store_flags(list);
  } else {
    for (const proto::FlagEntry& flag : list) pending_.insert_or_assign(key_of(flag), flag);
  }
  return true;
}

bool Client::send_flag_reset(std::span<const proto::FlagEntry> flags) {
  if (state_ != State::connected || !is_host()) return false;
  std::vector<proto::Message> messages;
  for (std::size_t at = 0; at < flags.size(); at += proto::kMaxFlagEntries) {
    const auto part = flags.subspan(at, std::min(proto::kMaxFlagEntries, flags.size() - at));
    proto::Message message = proto::FlagReset{proto::kPlayerSelf, {part.begin(), part.end()}};
    if (proto::check_received(message, proto::Sender::client, proto::kChannelProgress) !=
        proto::Error::none) {
      return false;
    }
    messages.push_back(std::move(message));
  }
  for (const proto::Message& message : messages) {
    if (!send_raw(message, proto::kChannelProgress)) return false;
    ++resets_sent_;
    for (const proto::FlagEntry& flag : std::get<proto::FlagReset>(message).flags) {
      if (flag.kind == proto::FlagKind::int32) reset_counts_[key_of(flag)] = resets_sent_;
    }
  }
  store_flags(flags);
  for (const proto::FlagEntry& flag : flags) owed_.erase(key_of(flag));  // our save's counts are the group's
  send_counts(false);
  return true;
}

bool Client::send_flag_snapshot(std::span<const proto::FlagEntry> flags) {
  if (!is_host()) return false;
  // What we owe goes first, and the table without the part of it not sent yet: the server adds each once, to the
  // value it has or to ours.
  send_counts(false);
  std::vector<proto::FlagEntry> table(flags.begin(), flags.end());
  for (proto::FlagEntry& flag : table) take_unsent(flag);
  const auto parts = proto::split_snapshot(table);
  if (!parts) return false;
  for (const proto::FlagSnapshot& part : *parts) {
    if (proto::check_received(part, proto::Sender::client,
                              proto::kChannelProgress) != proto::Error::none) {
      return false;
    }
  }
  for (const proto::FlagSnapshot& part : *parts) {
    if (!send_raw(part, proto::kChannelProgress)) return false;
  }
  send_counts(false);
  return true;
}

std::optional<std::uint16_t> Client::join_request_id() const {
  if (!our_join_) return std::nullopt;
  return our_join_->request_id;
}

std::optional<std::uint16_t> Client::request_join(std::uint8_t player) {
  if (state_ != State::connected || !is_other_player(player)) return std::nullopt;
  const std::uint16_t id = next_request_id_;
  proto::JoinPartner request;
  request.other_player = player;
  request.request_id = id;
  request.kind = proto::JoinKind::request;
  if (!send(request)) return std::nullopt;
  next_request_id_ = static_cast<std::uint16_t>(id + 1);
  if (next_request_id_ == 0) next_request_id_ = 1;
  our_join_ = OpenJoin{player, id, now_us()};
  return id;
}

bool Client::answer_join(proto::JoinPartner answer) {
  const auto open = std::find_if(their_joins_.begin(), their_joins_.end(), [&](const OpenJoin& j) {
    return j.player == answer.other_player && j.request_id == answer.request_id;
  });
  if (open == their_joins_.end()) return false;
  if (elapsed(now_us(), open->at_us) >= ms_to_us(config_.join_timeout_ms)) {
    their_joins_.erase(open);  // the asker has given up by now
    return false;
  }
  if (!send(answer)) return false;
  their_joins_.erase(open);
  return true;
}

bool Client::accept_join(std::uint8_t player, std::uint16_t request_id,
                         const proto::JoinTarget& target) {
  proto::JoinPartner answer;
  answer.other_player = player;
  answer.request_id = request_id;
  answer.kind = proto::JoinKind::accept;
  answer.target = target;
  return answer_join(std::move(answer));
}

bool Client::refuse_join(std::uint8_t player, std::uint16_t request_id,
                         proto::JoinRefuseReason reason) {
  proto::JoinPartner answer;
  answer.other_player = player;
  answer.request_id = request_id;
  answer.kind = proto::JoinKind::refuse;
  answer.reason = reason;
  return answer_join(std::move(answer));
}

void Client::check_join_timeouts(std::uint64_t now) {
  const std::uint64_t timeout = ms_to_us(config_.join_timeout_ms);
  if (our_join_ && elapsed(now, our_join_->at_us) >= timeout) {
    Event event;
    event.kind = EventKind::join_timed_out;
    event.player = our_join_->player;
    event.request_id = our_join_->request_id;
    our_join_.reset();
    push(std::move(event));
  }
  std::erase_if(their_joins_, [&](const OpenJoin& j) {
    return elapsed(now, j.at_us) >= timeout;
  });
}

bool Client::apply_shared(const proto::Message& message, std::uint8_t channel,
                          std::optional<Event>& out) {
  // A HOST that names us and waits for the room (below): the room comes next on this channel. Anything else first
  // (a server that sends this connection no room): we host from here, as before.
  if (held_host_ && channel == proto::kChannelProgress && !std::holds_alternative<proto::Host>(message) &&
      !std::holds_alternative<proto::FlagLoad>(message)) {
    take_held_host(channel);
  }
  Event event;
  event.channel = channel;
  if (const auto* reset = std::get_if<proto::FlagReset>(&message)) {
    // The host's save load: its values replace ours, 0s included.
    if (host_number_ == 0 || reset->player_number != host_number_) return false;
    store_flags(reset->flags);
    settle_pending(reset->flags);
    for (const proto::FlagEntry& flag : reset->flags) owed_.erase(key_of(flag));  // made in the game it replaced
    event.kind = EventKind::flag_reset;
    event.player = reset->player_number;
    event.flags = reset->flags;
    event.load = reset->load;
  } else if (const auto* state = std::get_if<proto::FlagState>(&message)) {
    // Only the host's, as HOST named it: that may be a host whose
    // PLAYER_LEFT (channel 0) is already in, or us (the server's value on a
    // clash with our snapshot).
    if (host_number_ == 0 || state->player_number != host_number_) return false;
    std::vector<proto::FlagEntry> flags = state->flags;
    store_flags(flags);
    settle_pending(flags);
    if (state->player_number == player_number_) {
      // The server's value over our table's: a player's change our game had added is gone with ours, so it is taken
      // again when it comes again. One our game has not added yet still waits there: not taken twice.
      for (const proto::FlagEntry& flag : flags) {
        std::erase_if(taken_, [&](const auto& t) { return t.second.added && t.first.second == key_of(flag); });
      }
    }
    add_owed(flags);
    event.kind = EventKind::flag_state;
    event.player = state->player_number;
    event.flags = std::move(flags);
  } else if (const auto* set = std::get_if<proto::FlagSet>(&message)) {
    // The server relays FLAG_SET to the host only, the host's own included.
    // The asker may have left by now (PLAYER_LEFT is on channel 0); the
    // answer is for everyone, so it is still given.
    if (!is_host()) return false;
    std::vector<proto::FlagEntry> answer;
    std::vector<proto::FlagEntry> deltas;
    if (set->player_number == player_number_) {
      // Our own, sent before we knew we host. We have stated what is in the
      // table since; the rest is our own change, which is the truth.
      // A count delta of ours is in our game already: never added twice.
      for (const proto::FlagEntry& asked : set->flags) {
        if (const auto known = find_flag(asked.key)) {
          answer.push_back(*known);
        } else if (!is_delta(asked)) {
          answer.push_back(asked);
        }
      }
    } else {
      for (const proto::FlagEntry& asked : set->flags) {
        // A count delta goes to our game, which adds it; the watcher sends
        // the total as FLAG_STATE (docs/protocol.md, "Counts").
        if (is_delta(asked)) {
          deltas.push_back(asked);
          continue;
        }
        std::optional<proto::FlagEntry> kept =
            flag_answer_ ? flag_answer_(set->player_number, asked) : asked;
        if (kept) {
          kept->key = asked.key;
        }
        // Refused, or a value the protocol would refuse: the table's value.
        if (!kept || !valid_flag(*kept)) kept = find_flag(asked.key);
        if (kept) answer.push_back(*kept);
      }
    }
    if (!answer.empty()) {
      if (send_flags(answer, true)) {
        store_flags(answer);
        settle_pending(answer);
      } else {
        answer.clear();
      }
    }
    if (answer.empty() && deltas.empty()) return true;
    event.kind = EventKind::flag_state;
    event.player = player_number_;
    event.flags = std::move(answer);
    event.flags.insert(event.flags.end(), deltas.begin(), deltas.end());
  } else if (const auto* part = std::get_if<proto::FlagSnapshot>(&message)) {
    if (part->part == 0) {
      snapshot_flags_.clear();
      snapshot_next_ = 0;
      snapshot_count_ = part->part_count;
    }
    if (snapshot_count_ == 0 || part->part != snapshot_next_ ||
        part->part_count != snapshot_count_) {
      snapshot_flags_.clear();  // out of order: wait for a new part 0
      snapshot_next_ = 0;
      snapshot_count_ = 0;
      return false;
    }
    snapshot_flags_.insert(snapshot_flags_.end(), part->flags.begin(), part->flags.end());
    ++snapshot_next_;
    if (snapshot_next_ < snapshot_count_) return true;
    // The snapshot is the whole table: it replaces what was there.
    flags_.clear();
    store_flags(snapshot_flags_);
    settle_pending(snapshot_flags_);
    synced_ = true;
    event.kind = EventKind::flag_snapshot;
    event.flags = std::move(snapshot_flags_);
    add_owed(event.flags);
    snapshot_flags_.clear();
    snapshot_next_ = 0;
    snapshot_count_ = 0;
  } else if (const auto* join = std::get_if<proto::JoinPartner>(&message)) {
    if (join->kind == proto::JoinKind::request) {
      if (!is_other_player(join->player_number) || join->other_player != player_number_) {
        return false;
      }
      std::erase_if(their_joins_, [&](const OpenJoin& j) { return j.player == join->player_number; });
      their_joins_.push_back(OpenJoin{join->player_number, join->request_id, now_us()});
      event.kind = EventKind::join_request;
    } else {
      // on_receive has matched it to our open request. The server's own
      // not_there answer names the player asked, who is not in the room.
      if (join->kind == proto::JoinKind::accept && !join->target) return false;
      our_join_.reset();
      if (join->kind == proto::JoinKind::accept) {
        event.kind = EventKind::join_accepted;
        event.join_target = *join->target;
      } else {
        event.kind = EventKind::join_refused;
        event.join_reason = join->reason;
      }
    }
    event.player = join->player_number;
    event.request_id = join->request_id;
  } else if (const auto* host = std::get_if<proto::Host>(&message)) {
    // fix-progress-loss-count-drops-0152: named host while we owe count changes and this connection's room is not in
    // yet (the server sends HOST, then FLAG_LOAD; a slow or lost datagram can part them by frames): we are not the host
    // before the room is, because what we owe cannot go before it (send_counts) and a host's table or total stated
    // first would be without a change the server may have already (its ack lost with the old connection). The server's
    // value then won over the table, came back, and our game added that change a second time, for good.
    held_host_ = host->player_number == player_number_ && host_number_ != player_number_ && !room_in_ &&
                 !owed_.empty() && channel == proto::kChannelProgress;
    if (held_host_) return true;
    if (!on_host(host->player_number)) return true;  // the same host again
    event.kind = EventKind::host_changed;
    event.player = host->player_number;
  } else if (const auto* load = std::get_if<proto::FlagLoad>(&message)) {
    on_room(load->room);
    take_held_host(channel);  // (its HOST waited for the room: what we owe goes first)
    return true;
  } else {
    return true;  // nothing shared
  }
  out = std::move(event);
  return true;
}

}  // namespace coop::net
