#include "session.hpp"

#include "coop/protocol/animation_words.hpp"
#include "coop/protocol/mod_world.hpp"
#include "coop/protocol/race.hpp"
#include "coop/protocol/heroes_villains.hpp"
#include "coop/protocol/scene_place.hpp"
#include "coop/protocol/difficulty.hpp"
#include "coop/protocol/join_password.hpp"
#include "coop/protocol/os_random.hpp"
#include "coop/protocol/traffic_crypto.hpp"
#include "coop/protocol/player_id.hpp"
#include "coop/net/path_pair.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <limits>
#include <set>
#include <span>
#include <utility>

namespace coop::server {

using namespace coop::protocol;

namespace {

// Ganon, the last boss: his row in the games' boss table (lichii/hook/coop_boss_beaten.cpp) and his scene.
constexpr std::uint8_t kLastBoss = 9;
constexpr std::string_view kLastBossScene = "FinalBattleField";

// design-perma-ban-0144: a Steam account as the ban list keeps it (hashed with the host's key: the list gives none away).
std::string steam_hash(const HostIdentity& ids, std::uint64_t member) {
  std::uint8_t b[8];
  for (int i = 0; i < 8; ++i) b[i] = static_cast<std::uint8_t>(member >> (8 * i));
  return ids.keyed_hex("m", b);
}

char ascii_lower(char ch) {
  return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
}

// Whether a rejoin's claim shows the token of a player whose newest is `token` and whose game may still hold `shown`.
bool shows_token_of(const protocol::RejoinTokenBytes& claim, const protocol::RejoinTokenBytes& token,
                    const std::optional<protocol::RejoinTokenBytes>& shown) {
  return same_proof(claim, token) || (shown && same_proof(claim, *shown));
}

// Nicknames are compared without ASCII case, so "Link" and "link" clash.
bool same_name(const std::string& a, const std::string& b) {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(),
                    [](char x, char y) { return ascii_lower(x) == ascii_lower(y); });
}

// A name as the Lobby keeps it: without ASCII case, as same_name compares.
std::string name_key(const std::string& name) {
  std::string key = name;
  for (char& ch : key) ch = ascii_lower(ch);
  return key;
}

// The codec already refuses empty names and control characters; a name of
// nothing but spaces is refused here.
bool blank_name(const std::string& name) {
  return std::all_of(name.begin(), name.end(), [](char ch) { return ch == ' '; });
}

// Characters that show as nothing or turn the text around (zero-width
// spaces and joiners, bidi controls, the soft hyphen, the byte order mark).
// In a name they make "Link" and "Li<ZWSP>nk" look the same, so a player could
// pass for another; such names are refused. The codec has checked the UTF-8.
bool invisible(std::uint32_t cp) {
  return cp == 0x00AD || cp == 0x034F || cp == 0x061C || cp == 0x115F || cp == 0x1160 ||
         cp == 0x17B4 || cp == 0x17B5 || cp == 0x180E || (cp >= 0x200B && cp <= 0x200F) ||
         (cp >= 0x202A && cp <= 0x202E) || (cp >= 0x2060 && cp <= 0x206F) || cp == 0x3164 ||
         cp == 0xFEFF || cp == 0xFFA0 || (cp >= 0xFE00 && cp <= 0xFE0E) ||
         (cp >= 0xFFF0 && cp <= 0xFFF8) || (cp >= 0xE0000 && cp <= 0xE0FFF);
}

bool hidden_characters(const std::string& name) {
  for (std::size_t i = 0; i < name.size();) {
    const auto c = static_cast<unsigned char>(name[i]);
    std::size_t extra = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
    std::uint32_t cp = extra == 0 ? c : extra == 1 ? (c & 0x1Fu) : extra == 2 ? (c & 0x0Fu) : (c & 0x07u);
    for (std::size_t k = 1; k <= extra && i + k < name.size(); ++k) {
      cp = (cp << 6) | (static_cast<unsigned char>(name[i + k]) & 0x3Fu);
    }
    if (invisible(cp)) return true;
    i += extra + 1;
  }
  return false;
}


// For the server's window when a game of another protocol version is refused:
// which side is out of date, the host's co-op release when known, and what to do about it.
std::string version_note(std::uint16_t theirs, const std::string& host_release = {}) {
  const std::string other = std::to_string(theirs);
  const std::string mine = std::to_string(kProtocolVersion);
  const std::string host = host_release.empty() ? std::string() : " (the host runs co-op " + host_release + ")";
  if (theirs < kProtocolVersion) {
    return "the game speaks protocol " + other + ", older than this server's " + mine + host +
           ": that player runs Update.bat in their kit";
  }
  return "the game speaks protocol " + other + ", newer than this server's " + mine + host +
         ": run Update.bat in this kit (the host's)";
}

// The host's game id (docs/protocol.md, "Mods": coop / game, 16 lowercase hex digits), "" with none.
std::string game_id_of(const std::vector<ModSetting>& settings) {
  for (const ModSetting& s : settings) {
    if (s.mod_id == kRaceModId && s.key == "game" && s.value.size() == 16 &&
        s.value.find_first_not_of("0123456789abcdef") == std::string::npos) {
      return s.value;
    }
  }
  return {};
}

}  // namespace

std::uint64_t Stats::dropped() const {
  std::uint64_t total = before_welcome + repeated_hello + after_refused + rate_limited +
                        join_dropped + flag_refused + object_refused + damage_dropped +
                        group_refused + spawn_refused_actor + spawn_refused_many + spawn_refused_fast + spawn_refused_far +
                        drop_refused +
                        room_event_flood + world_change_refused + placed_announce_refused;
  for (std::uint64_t n : by_error) total += n;
  return total;
}

Session::Session(SessionConfig config)
    : config_(std::move(config)), pvp_(config_.pvp), party_wait_(config_.party_wait), enhance_(config_.enhance), dbno_(config_.dbno) {
  dbno_.set_by = 0;
  // design-reset-fence-seq-0144: FLAG_LOAD's room, so a game's ack from another session (a server started again)
  // is never taken for this one's.
  while (room_id_ == 0) room_id_ = protocol::os_random_u32();
  while (steam_salt_ == 0) steam_salt_ = protocol::os_random_u64();
  difficulty_ = lobby_difficulty();
  // design-perma-ban-0144: the kept list (the host's file, or one for this run) and the id its hashes use.
  bans_ = config_.ban_list ? config_.ban_list : std::make_shared<BanList>();
  ids_ = config_.host_identity ? config_.host_identity : HostIdentity::fresh();
  bans_->expire(today());
  known_ = config_.known_players ? config_.known_players : std::make_shared<KnownPlayers>(KnownPlayers::fresh(today()));
  newcomers_ = config_.newcomers;
}

bool Session::connected(ConnectionId id, std::uint64_t now_us,
                        std::optional<std::uint32_t> address, std::optional<std::uint16_t> port) {
  if (id >= kLocalPlayerIds) return false;  // (the local players' numbers)
  if (!config_.allowed.empty()) {
    const bool ok = address && std::any_of(config_.allowed.begin(), config_.allowed.end(),
                                           [&](const AddressRange& r) {
                                             return r.contains(ipv4_of(*address));
                                           });
    if (!ok) {
      ++stats_.not_allowed;
      return false;
    }
  }
  // (a relayed guest by its relay source, so one guesser no longer blocks every relayed player: fix-public-kick-ban)
  const std::string source = source_of(address, port);
  if (const std::string key = guess_key(address, source); !key.empty()) {
    if (auto it = wrong_guesses_.find(key);
        it != wrong_guesses_.end() && now_us < it->second.blocked_until) {
      ++stats_.password_blocked;
      return false;
    }
  }
  if (address && config_.max_half_open_per_address != 0 &&
      half_open_count(*address) >= config_.max_half_open_per_address) {
    ++stats_.half_open_limited;
    return false;
  }
  Connection c;
  c.connected_at = now_us;
  c.last_heard = now_us;
  c.address = address;
  c.port = port;
  c.source = source;
  connections_[id] = std::move(c);
  return true;
}

std::string Session::source_of(std::optional<std::uint32_t> address, std::optional<std::uint16_t> port) const {
  if (!address || !port || ipv4_of(*address) != 0x7F000001u) return {};
  static constexpr char kHex[] = "0123456789abcdef";
  // design-lobby-sections-0144 phase 2: a Steam guest (the host's Steam link named this 127.0.0.1 port with its member
  // id) is told apart by "m:" + a hash of that id with this session's salt, before the relay's tag: a ban or a public
  // kick hold survives a new name or key, and one guesser's wrong passwords block only that Steam player. An unnamed
  // 127.0.0.1 port (this PC's own games, split screen) has no tag.
  if (const auto it = steam_members_.find(*port); it != steam_members_.end() && it->second != 0) {
    std::uint64_t x = it->second ^ steam_salt_;   // (splitmix64's finalizer: the salted id, mixed)
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    x ^= x >> 31;
    std::string out = "m:";
    for (int shift = 60; shift >= 0; shift -= 4) out += kHex[(x >> shift) & 15];
    return out;
  }
  if (!relay_source_) return {};
  const auto tag = relay_source_(*port);
  if (!tag) return {};
  std::string out = "s:";
  for (const std::uint8_t b : *tag) {
    out += kHex[b >> 4];
    out += kHex[b & 15];
  }
  return out;
}

std::string Session::guess_key(std::optional<std::uint32_t> address, const std::string& source) {
  if (!source.empty()) return source;
  return address ? "a:" + std::to_string(*address) : std::string();
}

bool Session::kick_held(const std::string& id, const std::string& source, std::optional<std::uint32_t> address,
                        std::uint64_t now_us) const {
  if (kick_holds_.empty()) return false;
  const auto held = [&](const std::string& key) {
    const auto it = kick_holds_.find(key);
    return it != kick_holds_.end() && now_us < it->second;
  };
  return held(id) || (!source.empty() && held(source)) ||
         (address && (ipv4_of(*address) >> 24) != 127 && held("a:" + std::to_string(*address)));
}

std::size_t Session::half_open_count(std::uint32_t address) const {
  return static_cast<std::size_t>(
      std::count_if(connections_.begin(), connections_.end(), [&](const auto& entry) {
        return (entry.second.state == State::awaiting_hello ||
                entry.second.state == State::awaiting_proof) &&
               entry.second.address == address;
      }));
}

void Session::received(ConnectionId id, std::uint8_t channel,
                       std::span<const std::uint8_t> bytes, std::uint64_t now_us) {
  auto it = connections_.find(id);
  if (it == connections_.end() || it->second.parent) return;  // the transport's mistake, not the peer's
  Connection& c = it->second;
  c.last_heard = now_us;
  for (ConnectionId local : local_players(id)) connections_.at(local).last_heard = now_us;  // (they live by it)

  if (c.state == State::closing) {
    ++stats_.after_refused;
    return;
  }

  // A HELLO of another protocol version may not decode at all; its first
  // two body bytes are the version in every version, so refuse it properly.
  if (c.state == State::awaiting_hello) {
    if (auto version = hello_protocol_version(bytes);
        version && *version != kProtocolVersion) {
      Hello theirs = hello_opening(bytes).value_or(Hello{});
      theirs.protocol_version = *version;
      refuse_version(id, c, RefuseReason::wrong_protocol_version, now_us, version_note(*version, session_release_),
                     theirs);
      return;
    }
  }

  Message message;
  Error error = decode(bytes, message);
  if (error == Error::none) error = check_received(message, Sender::client, channel);
  if (error != Error::none) {
    ++stats_.by_error[static_cast<std::size_t>(error)];
    return;
  }

  if (c.state == State::awaiting_hello) {
    if (const auto* hello = std::get_if<Hello>(&message)) {
      c.hello_packet.assign(bytes.begin(), bytes.end());
      on_hello(id, c, *hello, now_us);
    } else if (const auto* claim = std::get_if<RejoinClaim>(&message)) {
      // Shown before HELLO; one per connection, the first one counts.
      if (c.rejoin_claim) {
        ++stats_.stray_rejoin_claim;
      } else {
        c.rejoin_claim = claim->token;
      }
    } else {
      ++stats_.before_welcome;
    }
    return;
  }
  if (c.state == State::awaiting_proof) {
    if (const auto* proof = std::get_if<JoinProof>(&message)) {
      on_join_proof(id, c, *proof, now_us);
    } else if (const auto* pid = std::get_if<PlayerId>(&message)) {
      // design-perma-ban-0144: the first one only (a second, or one with no HOST_ID sent, is dropped); kept sealed
      // until the proof gives the keys, and opened only after the password proves (on_join_proof).
      if (c.sealed_player_id || !config_.host_identity) {
        ++stats_.player_id_stray;
      } else {
        c.sealed_player_id = pid->sealed;
      }
    } else if (std::holds_alternative<Hello>(message)) {
      ++stats_.repeated_hello;  // one HELLO, one nonce: no fresh nonce on asking again
    } else {
      ++stats_.before_welcome;
    }
    return;
  }
  if (c.state == State::held || c.state == State::world_wait) {
    ++stats_.before_welcome;  // not a player until the host lets it in (or its seed is checked)
    return;
  }
  if (std::holds_alternative<JoinProof>(message)) {
    ++stats_.stray_proof;  // a joined player's: never relayed
    return;
  }
  if (std::holds_alternative<PlayerId>(message)) {
    ++stats_.player_id_stray;  // after the proof: never relayed
    return;
  }
  if (std::holds_alternative<RejoinClaim>(message)) {
    ++stats_.stray_rejoin_claim;  // after HELLO: never relayed
    return;
  }
  on_player_message(id, c, channel, message, bytes.size(), now_us);
}

void Session::on_hello(ConnectionId id, Connection& c, const Hello& hello,
                       std::uint64_t now_us) {
  if (hello.protocol_version != kProtocolVersion) {
    refuse(id, c, RefuseReason::wrong_protocol_version, now_us,
           version_note(hello.protocol_version, session_release_));
    return;
  }
  // The password comes before every other check, so someone without it
  // learns nothing about the session (its game build, names, how full).
  // Every session has one (coop_server does not start without it), and the
  // traffic is always encrypted: there is no plain way in.
  if (config_.join_password.empty()) {
    refuse(id, c, RefuseReason::bad_password, now_us,
           "this server has no join password set, so nobody can join");
    return;
  }
  // A game that offers no key share is not let in plain (so nobody can
  // strip it on the way).
  if (!hello.key_share) {
    ++stats_.no_key_share;
    refuse(id, c, RefuseReason::wrong_protocol_version, now_us,
           "the game offers no traffic encryption (an older build?)");
    return;
  }
  c.state = State::awaiting_proof;
  c.pending_hello = hello;
  c.nonce = random_nonce();
  c.key_pair = std::make_shared<const KeyPair>(KeyPair::generate());
  c.sealed_player_id.reset();
  // design-perma-ban-0144: the host's id, signed for this join, right before the challenge (older games drop it).
  if (config_.host_identity) {
    std::vector<std::uint8_t> packet;
    const HostId host_id{config_.host_identity->public_key(),
                         config_.host_identity->sign_join(c.nonce, *hello.key_share, c.key_pair->share())};
    if (encode(host_id, packet) == Error::none) actions_.push_back(SendAction{id, kChannelSession, std::move(packet)});
  }
  const JoinChallenge challenge{c.nonce, c.key_pair->share()};
  c.challenge_packet.clear();
  if (encode(challenge, c.challenge_packet) != Error::none) return;
  actions_.push_back(SendAction{id, kChannelSession, c.challenge_packet});
}

void Session::on_join_proof(ConnectionId id, Connection& c, const JoinProof& proof,
                            std::uint64_t now_us) {
  const Hello hello = *c.pending_hello;
  c.pending_hello.reset();
  std::shared_ptr<const KeyPair> key_pair = std::move(c.key_pair);
  const JoinNonce join_nonce = c.nonce;   // (PLAYER_ID is checked over it, after the password)
  std::optional<std::vector<std::uint8_t>> sealed_id = std::move(c.sealed_player_id);
  c.sealed_player_id.reset();
  // Bound to both key shares: a proof relayed by someone who swapped them
  // (to sit in the middle) does not match.
  const auto proves = [&](const std::string& password) {
    return key_pair != nullptr && hello.key_share &&
           same_proof(proof.proof, join_proof(password, c.nonce, *hello.key_share, key_pair->share()));
  };
  // The session's password; or, for a player that was in when the host changed
  // it (its rejoin token shown), the one its game still knows.
  std::string password = config_.join_password;
  bool right = proves(password);
  bool old_password = false;
  if (!right && c.rejoin_claim) {
    for (const OldPassword& o : old_passwords_) {
      if (same_proof(o.token, *c.rejoin_claim) && proves(o.password)) {
        right = true;
        password = o.password;
        old_password = true;
        break;
      }
    }
  }
  // The same network without the password (SessionConfig::same_network_open):
  // the same-network key, from a private address only.
  bool same_network = false;
  if (!right && config_.same_network_open && c.address && is_same_network(ipv4_of(*c.address)) &&
      proves(std::string(protocol::kSameNetworkPassword))) {
    right = true;
    same_network = true;
    password = std::string(protocol::kSameNetworkPassword);
    ++stats_.same_network_joins;
    log("a player on this network joins without the join password (same-network key, private address)");
  }
  c.nonce = {};  // used once: a second proof on this connection finds no nonce to match
  std::vector<std::uint8_t> hello_packet = std::move(c.hello_packet);
  std::vector<std::uint8_t> challenge_packet = std::move(c.challenge_packet);
  c.key_pair.reset();
  c.hello_packet.clear();
  c.challenge_packet.clear();
  // The relay's source tag may come a moment after the first datagram: looked up again before it is needed.
  if (c.source.empty()) c.source = source_of(c.address, c.port);
  if (!right) {
    ++stats_.bad_password;
    note_wrong_password(c, now_us);
    refuse(id, c, RefuseReason::bad_password, now_us, "wrong join password");
    return;
  }
  // The keys for this connection: from here on, all of it is sealed.
  std::optional<TrafficKeys> keys =
      derive_traffic_keys(*key_pair, *hello.key_share, password, hello_packet,
                          challenge_packet, /*is_server=*/true);
  if (!keys) {
    ++stats_.no_key_share;
    refuse(id, c, RefuseReason::wrong_protocol_version, now_us, "unusable traffic key share");
    return;
  }
  // The Lobby: the player key, sealed with this connection's keys (none, or
  // one that does not open: a player without a key, known by name).
  std::optional<PlayerKey> player_key;
  if (proof.player_key) {
    player_key = open_player_key(keys->receive, *proof.player_key);
    if (!player_key) ++stats_.lobby_bad_key;
  }
  // design-perma-ban-0144: PLAYER_ID, opened only now (the password proved): a player id signed for this join and this
  // host. It replaces the raw key: the Lobby knows a proven player by its tag (player_tag), which differs per host.
  c.id_p.clear();
  c.id_pcs.clear();
  c.old_key_proof.reset();
  c.own_pc = false;
  if (sealed_id && config_.host_identity) {
    const auto plain = open_player_id(keys->receive, *sealed_id);
    const auto body = plain ? read_player_id(*plain) : std::nullopt;
    if (body && player_id_signed(*body, config_.host_identity->public_key(), join_nonce, *hello.key_share,
                                 key_pair->share())) {
      ++stats_.players_proved;
      player_key = player_tag(body->key);
      c.id_p = id_hex(*player_key);
      for (const PcPart& part : body->pcs) {
        const bool own = std::find(config_.own_pc.begin(), config_.own_pc.end(), part) != config_.own_pc.end();
        if (own) c.own_pc = true;
        else c.id_pcs.push_back(id_hex(part));
      }
      if (body->old_key_tag != OldKeyTag{}) {
        c.old_key_proof = body->old_key_tag;
        c.id_nonce = join_nonce;
        c.id_client_share = *hello.key_share;
        c.id_server_share = key_pair->share();
      }
    } else {
      ++stats_.player_id_bad;
    }
  }
  actions_.push_back(EncryptAction{id, *keys});
  keys->wipe();
  c.state = State::awaiting_hello;  // admit() moves it on to joined or closing
  // (a same-network join knew no password: none is kept for its rejoin claim, so
  // the key never becomes an "old password" that works from anywhere)
  c.proved_password = same_network ? std::string() : password;
  admit(id, c, hello, now_us, player_key);   // (in: its new token keeps the old password too)
  if (old_password) {
    ++stats_.rejoin_old_password;
    const auto it = connections_.find(id);
    if (it != connections_.end() && it->second.state == State::joined) {
      log("player " + std::to_string(it->second.number) +
          " rejoined with the join password from before the host changed it");
    }
  }
}

void Session::note_wrong_password(const Connection& c, std::uint64_t now_us) {
  const std::string key = guess_key(c.address, c.source);
  if (key.empty() || config_.max_wrong_passwords == 0) return;
  // A hard cap besides the sweep in tick: ENet's connect handshake means
  // each entry is a real address that answered, but keep memory bounded.
  if (wrong_guesses_.size() >= kMaxWrongGuessAddresses && !wrong_guesses_.contains(key)) {
    return;
  }
  WrongGuesses& g = wrong_guesses_[key];
  if (g.count == 0 || now_us - g.first_at >= config_.wrong_password_window_us) {
    g.count = 0;
    g.first_at = now_us;
  }
  if (++g.count >= config_.max_wrong_passwords) {
    g.blocked_until = now_us + config_.wrong_password_block_us;
    g.count = 0;
    // No address in the log: the log may be sent to others (collect-logs).
    log(std::string(c.source.empty()                ? "too many wrong join passwords from one address"
                    : c.source.rfind("m:", 0) == 0 ? "too many wrong join passwords from one Steam player"
                                                   : "too many wrong join passwords from one relayed player") +
        ": it is turned away for " + std::to_string(config_.wrong_password_block_us / 1'000'000) + " s" +
        // Through a relay without source tags (an old relay) every guest is this PC (relay_link.hpp): name it,
        // since the block then turns away all new relayed players.
        (c.source.empty() && c.address && ipv4_of(*c.address) == 0x7F000001u
             ? std::string(" (it is this PC's own address: with a relay that is every relayed player, "
                           "so new ones wait too; players already in stay)")
             : std::string()));
  }
}

void Session::admit(ConnectionId id, Connection& c, const Hello& hello,
                    std::uint64_t now_us, const std::optional<PlayerKey>& player_key, bool approved) {
  std::string expected = config_.game_build_id;
  if (expected.empty()) {
    expected = player_count() == 0 ? hello.game_build_id : session_game_build_;
  }
  if (auto reason = check_hello(hello, expected)) {
    refuse_version(id, c, *reason, now_us,
                   *reason == RefuseReason::wrong_protocol_version
                       ? version_note(hello.protocol_version, session_release_)
                       : std::string(),
                   hello);
    return;
  }
  // Another co-op release than the host's on the same protocol plays (owner, 2026-11-21: refuse only when the wire
  // data differs, which is what the protocol version says; releases that changed it raised it). Logged, so a
  // desync between two releases can be told apart.
  if (const std::string theirs = coop_release(hello.build_id); player_count() != 0 && !theirs.empty() &&
                                                                 !session_release_.empty() && theirs != session_release_) {
    log("co-op " + theirs + " joins the host's " + session_release_ + " (the same protocol " +
        std::to_string(kProtocolVersion) + ")");
  }
  if (blank_name(hello.nickname) || hidden_characters(hello.nickname)) {
    refuse(id, c, RefuseReason::bad_name, now_us);
    return;
  }
  if (lobby_banned(lobby_id(hello.nickname, player_key, std::nullopt, 0), hello.nickname, c.address, c.source)) {
    ++stats_.lobby_banned;
    refuse(id, c, RefuseReason::banned, now_us, "banned by the host");
    return;
  }
  // design-perma-ban-0144: the host's kept ban list, at the one gate every join passes (a rejoin and a held knock let
  // in come through here too).
  if (!ban_gate(id, c, hello, player_key, approved, now_us)) return;
  // A public game (fix-public-kick-ban-0144): a kicked player waits out its hold, under any name or key from the
  // same source; and nobody joins without a key (nothing to keep it out by). The first player in hosts.
  if (config_.public_game && (config_.dedicated || player_count() != 0)) {
    if (kick_held(lobby_id(hello.nickname, player_key, std::nullopt, 0), c.source, c.address, now_us)) {
      ++stats_.kick_held;
      refuse(id, c, RefuseReason::kicked, now_us, "kicked a short while ago: held out of this public game");
      return;
    }
    if (!player_key) {
      ++stats_.keyless_refused;
      refuse(id, c, RefuseReason::no_player_key, now_us, "no player key: a public game takes only players with one");
      return;
    }
  }
  // Seed gate (docs/seed-gate.md): only the host's randomizer seed, exactly, or none when the host plays none. Before
  // a rejoin takes an old place and before the host is asked: the host is never asked about a game it can't play with.
  if (const JoinCheck check = world_check(hello); check.gate == JoinGate::refuse) {
    ++stats_.world_refused;
    const char* what = check.mismatch == WorldMismatch::missing       ? " lacks the host's randomizer seed "
                       : check.mismatch == WorldMismatch::other_files ? " has the host's randomizer seed built unlike it: "
                       : check.mismatch == WorldMismatch::enemies     ? " has other enemy files than the host"
                                                                      : " plays a randomizer seed the host does not: ";
    refuse(id, c, RefuseReason::wrong_world, now_us, hello.nickname + what + check.seed,
           host_world(check.mismatch));
    return;
  } else if (check.gate == JoinGate::wait) {
    const bool first = c.world_wait_at == 0;
    c.state = State::world_wait;
    c.pending_hello = hello;
    c.player_key = player_key;
    c.world_approved = approved;
    if (first) {
      c.world_wait_at = now_us;
      ++stats_.world_waited;
      // Its game waits that long for WELCOME (as for the host's answer), with a line of its own (join_knock::world).
      const std::uint16_t wait_s = static_cast<std::uint16_t>(
          std::clamp<std::uint64_t>((config_.world_wait_us + 999'999) / 1'000'000, 1, kMaxKnockWaitSeconds));
      std::uint32_t knock = next_knock_++;
      if (next_knock_ == 0) next_knock_ = 1;
      if (knock == 0) knock = next_knock_++;
      send(id, kChannelSession, JoinKnock{knock, wait_s, join_knock::world, hello.nickname});
      log(hello.nickname + " waits for the host's randomizer seed to be checked (up to " + std::to_string(wait_s) +
          " s)");
    }
    return;
  }
  // A build that lost its connection finds its old self still in until the
  // silence timeout. It takes that place when the old one is quiet, from the
  // same address, and the new connection showed the old one's rejoin token
  // (REJOIN_CLAIM), or (a restarted game: the token was lost with it) the same
  // player key as the old one and the old one quiet for rejoin_key_stale_us; a
  // live player's name, one from another address, or one without the token or
  // its key stays refused, so nobody can push a player out by name (two
  // players behind one router share an address, not a key).
  std::uint8_t preferred = 0;
  // A rejoin with its token: when its old connection was last heard (resync_rejoiner, after the snapshot).
  std::optional<std::uint64_t> away_since;
  std::optional<std::uint64_t> in_since;   // a rejoin that proved its old place: since when that player is in
  std::uint32_t load_acked = 0;            // the last host load that old connection had
  // The other token of that place: its game never got it, or shows a newer one. Forgotten once in.
  std::optional<protocol::RejoinTokenBytes> unused_token;
  if (c.rejoin_claim) {
    const auto gone = std::find_if(departed_.begin(), departed_.end(), [&](const Departed& d) {
      return shows_token_of(*c.rejoin_claim, d.token, d.shown_token);
    });
    if (gone != departed_.end()) {
      unused_token = same_proof(*c.rejoin_claim, gone->token) ? gone->shown_token : gone->token;
      away_since = gone->last_heard;   // (forgotten once in: resync_rejoiner)
      in_since = gone->in_since;
      load_acked = gone->load_acked;
    }
  }
  if (auto holder = holder_of(hello.nickname)) {
    const Connection& old = connections_.at(*holder);
    if (old.parent) {  // an extra local player's name: never taken over by a rejoin
      refuse(id, c, RefuseReason::name_taken, now_us);
      return;
    }
    const bool quiet = config_.rejoin_stale_us != 0 && c.address && old.address == c.address &&
                       now_us - old.last_heard >= config_.rejoin_stale_us;
    const bool token = c.rejoin_claim && shows_token_of(*c.rejoin_claim, old.rejoin_token, old.shown_token);
    // A copied kit on another PC has the key too, so the address test stays; the same-PC twin (a second game with
    // the same coop.ini) shares key and address but is never quiet that long, while a restart takes far longer.
    const bool own_key = quiet && player_key && old.player_key == player_key && config_.rejoin_key_stale_us != 0 &&
                         now_us - old.last_heard >= config_.rejoin_key_stale_us;
    if (quiet && !token && !own_key) ++stats_.rejoin_no_token;
    if (!quiet || (!token && !own_key)) {
      refuse(id, c, RefuseReason::name_taken, now_us);
      return;
    }
    preferred = old.number;
    in_since = old.in_since;
    if (token) {
      // (half in: as long as before that rejoin, which gave its game nothing)
      away_since = old.shown_token ? old.missing_since : old.last_heard;
      load_acked = old.load_resent ? 0 : std::max(old.load_acked, old.missing_acked);
      unused_token = same_proof(*c.rejoin_claim, old.rejoin_token) ? old.shown_token : old.rejoin_token;
    }
    ++stats_.rejoined;
    if (!token) ++stats_.rejoined_by_key;
    log("player " + std::to_string(old.number) + " rejoins: " + old.nickname);
    actions_.push_back(DisconnectAction{*holder, true});   // (at once: session.hpp DisconnectAction)
    remove_player(*holder, LeaveReason::timed_out, now_us,
                  "replaced: the same name came back from the same address");
  }
  // design-bot-flood-0144 D: in a full public game an idle new player's seat goes to a joiner (taken below, once this
  // one may really come in).
  const bool full = player_count() >= max_players();
  if (full && !idle_new_game(now_us)) {
    refuse(id, c, RefuseReason::server_full, now_us);
    return;
  }
  // Host approval (docs/protocol.md "Host approval"): the host is asked
  // first. Never for the first player in (it hosts: there is nobody to ask),
  // a rejoin that took its old place (preferred is set: that player was let
  // in already), or a player key the host let in before in this hosting
  // (allowed_ids_; remembered_ids_ is the same that also survives a kick)
  // while no player in has that key too (a copied kit).
  // design-perma-ban-0144 Phase 2 (4.3 step 5): once the host has a ban, a player the host does not know (played
  // kKnownMinutes with it, or let in always: coop-known.txt) is asked about too, approval on or off; an old game (no
  // PLAYER_ID) is never known (its key can be copied). A player the host knows joins without asking either way.
  bool host_let_in = approved;
  if (!approved && preferred == 0 && host_) {
    const std::string who = player_key ? lobby_id(hello.nickname, player_key, std::nullopt, 0) : std::string();
    const bool remembered = player_key && remembered_ids_.contains(who);
    const bool let_in_before =
        player_key && !key_in_use(player_key) && (remembered || allowed_ids_.contains(who));
    const bool known = !c.id_p.empty() && known_->known(c.id_p) && !key_in_use(player_key);
    const bool stranger = asks_new_players() && !c.own_pc && !known && !let_in_before;
    host_let_in = let_in_before;
    if (stranger || (config_.approve_joins && !known && !let_in_before)) {
      if (stranger) {
        c.asked_as_new = true;
        ++stats_.new_players_asked;
        if (c.id_p.empty()) ++stats_.old_games_asked;
        log(hello.nickname + " is held for the host: " + new_player_reason(c));
      }
      hold(id, c, hello, player_key, now_us);
      return;
    }
    if (known && !let_in_before) {
      ++stats_.joins_known;
      log(hello.nickname + " joins without asking the host: a player the host knows");
    } else if (config_.approve_joins && remembered) {
      ++stats_.joins_remembered;
      log(hello.nickname + " joins without asking the host: the host said to remember this player");
    } else if (config_.approve_joins) {
      ++stats_.joins_let_in_before;
      log(hello.nickname + " joins without asking the host: the host let this player in before");
    }
  }
  // design-bot-flood-0144: the join guard, last, so it counts only joins that get their seat here. Never for one the
  // host let in (a held join is the host's to answer) or a rejoin that proved its old place.
  if (!host_let_in && !in_since && !join_guard(id, c, hello.nickname, player_key, now_us)) return;
  if (full) {
    if (const auto idle = idle_new_game(now_us)) {
      // An ordinary kick for its game, but without the hold: the player may come back by hand.
      const std::string name = connections_.at(*idle).nickname;
      const std::uint64_t minutes = (now_us - game_active_at(*idle)) / 60'000'000;
      ++stats_.idle_taken_out;
      say_to(*idle, "you were taken out: idle for " + std::to_string(minutes) + " minutes, and the game is full");
      send(*idle, kChannelSession, Refused{RefuseReason::kicked});
      actions_.push_back(DisconnectAction{*idle});
      remove_player(*idle, LeaveReason::kicked, now_us, "idle in a full game: " + hello.nickname + " gets the seat");
      say_to_all(name + " was taken out: idle for " + std::to_string(minutes) + " minutes, and the game is full");
    }
    if (player_count() >= max_players()) {   // (a joiner that waited for the seed check got it)
      refuse(id, c, RefuseReason::server_full, now_us);
      return;
    }
  }
  // A game coming back to a restarted server (protocol 10): its old number
  // when free, so the numbers (colours, objects' owners) do not swap with
  // the order the games notice the restart in (stray, 2026-11-12).
  // Its own kept seat first (design-player-left-hold-0153); never by that number or its name alone.
  const std::uint8_t seat = take_seat(c, hello.nickname, player_key);
  if (seat != 0) preferred = seat;
  if (preferred == 0 && hello.previous_number) preferred = *hello.previous_number;

  Welcome welcome;
  welcome.player_number = free_number(preferred);
  end_seat_hold(welcome.player_number, now_us, "the game is full and a joiner needs it");
  // (what it shows now, before the token is spent and a shared key dropped)
  const HvWho hv_who_joins = hv_who(player_key, c.rejoin_claim);
  if (seat != 0 && seat != welcome.player_number) hv_send(hv_.leave(seat, now_us, hv_who_joins));  // (fewer places now)
  welcome.server_time_us = now_us;
  welcome.tick_rate = config_.tick_rate;
  for (const auto& entry : connections_) {
    const Connection& other = entry.second;
    if (other.state == State::joined) welcome.players.push_back({other.number, other.nickname});
  }
  std::sort(welcome.players.begin(), welcome.players.end(),
            [](const PlayerInfo& a, const PlayerInfo& b) { return a.number < b.number; });

  c.state = State::joined;
  c.joined_order = ++joins_;
  c.in_since = in_since.value_or(now_us);
  c.active_at = now_us;
  c.number = welcome.player_number;
  c.nickname = hello.nickname;
  c.enemies = hello.enemies;
  c.player_key = player_key;
  // The Lobby: a key another player in has too (a kit copied to a friend):
  // this one is known by name, so a mute or ban of one never takes both.
  if (c.player_key) {
    for (const auto& [other, oc] : connections_) {
      if (other != id && oc.state == State::joined && !oc.parent && oc.player_key == c.player_key) {
        // From the same address (or both relayed): most likely that player's
        // own game again (killed and restarted while the old connection is
        // still in, under a new name): it keeps what the host muted of it.
        const std::uint8_t kept = c.address == oc.address ? lobby_mutes_of(oc) : 0;
        c.player_key.reset();
        ++stats_.lobby_shared_key;
        if (kept != 0) {
          lobby_mutes_[lobby_id(c)] |= kept;
          ++stats_.lobby_mutes_kept;
        }
        log("player " + std::to_string(c.number) + " (" + c.nickname + ") has the same player key as player " +
            std::to_string(oc.number) + " (a copied kit?): the Lobby knows it by name" +
            (kept != 0 ? ", and it keeps that player's mutes (same address)" : ""));
        break;
      }
    }
  }
  c.last_ping = now_us;
  c.reliable_budget = 2.0 * config_.reliable_per_second;
  c.unreliable_budget = 2.0 * config_.unreliable_per_second;
  c.object_budget = 2.0 * config_.object_samples_per_second;
  c.voice_budget = 2.0 * config_.voice_per_second;
  c.cosmetic_budget = 2.0 * config_.cosmetic_per_second;
  c.object_pose_budget = 2.0 * config_.object_poses_per_second;
  c.byte_budget = 2.0 * config_.bytes_per_second;
  c.budget_time = now_us;
  c.release = coop_release(hello.build_id);
  if (player_count() == 1) {
    session_game_build_ = hello.game_build_id;
    session_release_ = coop_release(hello.build_id);
  }

  send(id, kChannelSession, welcome);
  if (c.rejoin_claim) {   // (in: what its old place left is this connection's now)
    std::erase_if(departed_, [&](const Departed& d) {
      return shows_token_of(*c.rejoin_claim, d.token, d.shown_token);
    });
    c.missing_since = away_since.value_or(now_us);
    c.missing_acked = load_acked;
  }
  if (unused_token) forget_old_password(*unused_token);
  c.shown_token = std::exchange(c.rejoin_claim, std::nullopt);   // (spent once its game has the new one: note_got_in)
  c.rejoin_token = random_nonce();
  send(id, kChannelSession, RejoinToken{c.rejoin_token});
  // In with a password from before the host changed it: its new token keeps that way back for the next drop.
  if (!c.proved_password.empty() && c.proved_password != config_.join_password) {
    keep_old_password(c.rejoin_token, c.proved_password);
  }
  // design-official-game-host-rows-0145: a server with no hosting game tells every game so, at once (before
  // DIFFICULTY and the rules below): the player the HOST number names holds no host's powers (hosts_rules). An
  // admin's page goes here too (rules|admin|no_host); push_bans then finds it sent.
  if (config_.dedicated && !c.parent) send_bans(id, c, bans_flags(id));
  send_to_others(id, kChannelSession, PlayerJoined{c.number, c.nickname});
  // The first player in hosts. The joiner learns who hosts, then gets the
  // whole flag table, both on the progress channel and so before any
  // FLAG_STATE relayed after this.
  if (!host_) set_host(id);
  send(id, kChannelProgress, Host{connections_.at(*host_).number});
  // PvP on: told at join, after HOST. Off is not told: every
  // game starts each connection with PvP off (docs/protocol.md, "PvP").
  if (pvp_) send(id, kChannelSession, PvpMode{pvp_set_by_, pvp_});
  // Wait for the party on: the same (docs/party-wait.md); off is every game's start.
  if (party_wait_) send(id, kChannelSession, PartyWaitMode{party_wait_set_by_, party_wait_});
  // The fights' multiplayer changes: the same (docs/protocol.md, "Multiplayer fights").
  if (enhance_) send(id, kChannelSession, EnhanceMode{enhance_set_by_, enhance_});
  // Down but not out: told at join, on or off (a game starts with it off).
  send(id, kChannelSession, dbno_);
  // Heroes vs Villains: a Hero, or the Villain it was when it left this match; the sides and the round, with the mode on.
  // Back in its kept seat: the side and lives it had.
  hv_send(seat == c.number ? hv_.back(c.number, now_us, hv_who_joins) : hv_.join(c.number, now_us, hv_who_joins));
  // The setup (design-hv-setup-menu-0144): a started one's stage, and the check with this player in.
  if (hv_.stage() == HvStage::started) {
    send(id, kChannelSession, hv_setup_message());
  }
  if (hv_.staged()) {
    hv_told_ = hv_check();
    hv_told_us_ = now_us;
    hv_pending_ = false;
    for (const auto& [other, oc] : connections_) {
      if (oc.state == State::joined) send(other, kChannelSession, *hv_told_);
    }
  }
  // The difficulty in force, always: with this player in, and the others
  // are told when one more player moved the automatic scaler.
  // SCENE_ENEMIES with no scene goes first: before this game knows a count above 100 it knows that a scene's extra
  // enemies wait for the scene's own number here (a server before 0.15.2 never says it).
  if (const auto c = connections_.find(id); c != connections_.end() && !c->second.parent) {
    send(id, kChannelSession, SceneEnemies{});
  }
  send(id, kChannelSession, difficulty());
  tell_difficulty_change(id);
  // Mods: everyone else's list and the host's shared mod settings.
  for (const auto& entry : connections_) {
    if (entry.first != id && entry.second.state == State::joined && entry.second.mods) {
      send(id, kChannelSession, *entry.second.mods);
    }
  }
  if (mod_settings_) send(id, kChannelSession, *mod_settings_);
  // The mods' values of everyone else (MOD_DATA, protocol 18).
  for (const auto& entry : connections_) {
    if (entry.first == id || entry.second.state != State::joined) continue;
    // What the others have of it; a value that still waits for the budget goes to the joiner with them.
    for (const auto& [mod_id, keys] : entry.second.mod_data_shown) {
      for (const auto& [key, value] : keys) {
        send(id, kChannelSession, ModData{entry.second.number, mod_id, key, value});
      }
    }
  }
  // The Lobby: who the host muted (the joiner too, when it was muted before
  // it left); the others learn it of the joiner.
  for (const auto& entry : connections_) {
    if (entry.second.state != State::joined) continue;
    if (const std::uint8_t flags = lobby_mutes_of(entry.second); flags != 0) {
      send(id, kChannelSession, LobbyMutes{entry.second.number, flags});
    }
  }
  if (const std::uint8_t flags = lobby_mutes_of(c); flags != 0) {
    send_to_others(id, kChannelSession, LobbyMutes{c.number, flags});
  }
  // What each player in is doing now (paused, loading, in a cutscene, typing, dead): a game sends PLAYER_STATUS on
  // every change and again once a second (fix-puppet-menu-stuck-0144; a v0.14.3 game only on a change), so without
  // this a joiner (or a game back after a drop, or after a server restart) saw everyone as "here" for up to a second,
  // or until an old game's bits changed. Split-screen players too (their status comes through their game's envelope). The
  // bits as last relayed; 0 is every game's start for a player and is not sent.
  for (const auto& [other, oc] : connections_) {
    if (other == id || oc.state != State::joined || oc.status == 0) continue;
    send(id, kChannelSession, PlayerStatus{oc.number, oc.status});
  }
  // design-reset-fence-seq-0144 phase 2: this game starts acked at 0, told the room and the last load number on the
  // same channel before the snapshot below (which has every host save load up to now). Its watcher first claims the
  // number its game had in this room (a rejoin: sent before it resends the changes the host never answered), then
  // acks the join number once the snapshot is applied. So a resent change on a key a load set while it was away is
  // refused and answered, and a fresh joiner's first changes wait for its snapshot (count changes never wait).
  c.load_acked = 0;
  c.joined_us = now_us;
  // fix-owed-counts-next-group-0152: after an emptied session a guest hears of the room, and gets the snapshot after it,
  // once this host's game id says whether it is still the last session's room (judge_game).
  c.room_wait = game_wait_ && host_ && !same_game(id, *host_);
  if (!c.room_wait) send_room(id);
  // A host's load this rejoiner missed first (fix-rejoin-stale-save-0143 round 2): its FLAG_RESET comes before the
  // deaths below, so its game keeps them through that reset's clear (CoopBossBeaten::Record::MarkReset).
  // Not while its room waits (room_wait): that FLAG_RESET would come before its FLAG_LOAD and snapshot, numbered in a
  // room judge_game may replace. The snapshot it gets then has the whole table.
  if (away_since && !c.room_wait) resync_rejoiner(id, c, *away_since, load_acked);
  // G2: the dungeon bosses the group beat this session (after the snapshot: the joiner's flags first).
  for (const auto& [room, beaten] : boss_beaten_) {
    send(id, kChannelSession, beaten);
  }
  log("player " + std::to_string(c.number) + " joined: " + c.nickname + " (client: " + client_label(hello.build_id) + ")");
}

bool Session::key_in_use(const std::optional<PlayerKey>& key) const {
  return key && std::any_of(connections_.begin(), connections_.end(), [&](const auto& e) {
           return e.second.state == State::joined && !e.second.parent && e.second.player_key == key;
         });
}

std::uint16_t Session::knock_wait_s() const {
  const std::uint64_t s = (config_.approve_wait_us + 999'999) / 1'000'000;
  return static_cast<std::uint16_t>(std::clamp<std::uint64_t>(s, 1, kMaxKnockWaitSeconds));
}

// The joiner waits, not a player yet (nothing is relayed to it, and it is not
// counted), with its connection already encrypted; the host is asked.
void Session::hold(ConnectionId id, Connection& c, const Hello& hello,
                   const std::optional<PlayerKey>& player_key, std::uint64_t now_us) {
  // One knock waits per address: a new one from there replaces the old (a joiner that restarted while it waited, or
  // one stranger filling the queue for the whole wait). Players behind one router knock one at a time. Through a
  // relay every guest is this PC (127.0.0.1, relay_link.hpp): there only the same player key replaces, so relayed
  // strangers do not push out each other's knocks.
  if (c.address) {
    const bool relayed = *c.address == 0x7F000001u;
    const auto old = std::find_if(connections_.begin(), connections_.end(), [&](const auto& e) {
      return e.first != id && e.second.state == State::held && e.second.address == c.address &&
             (!relayed || (player_key && e.second.player_key == player_key));
    });
    if (old != connections_.end()) {
      Connection& o = old->second;
      knock_over(o);
      ++stats_.joins_replaced;
      refuse(old->first, o, RefuseReason::not_let_in, now_us,
             o.pending_hello->nickname + "'s knock was replaced by a new one from the same address");
    }
  }
  const auto held = static_cast<std::size_t>(std::count_if(
      connections_.begin(), connections_.end(), [](const auto& e) { return e.second.state == State::held; }));
  if (config_.max_held_joins != 0 && held >= config_.max_held_joins) {
    refuse(id, c, RefuseReason::server_full, now_us,
           std::to_string(held) + " players wait for the host's answer already");
    return;
  }
  c.state = State::held;
  c.pending_hello = hello;
  c.player_key = player_key;
  c.knock = next_knock_++;
  if (next_knock_ == 0) next_knock_ = 1;  // (0 is never a knock)
  c.held_at = now_us;
  const bool known = player_key && !key_in_use(player_key) &&
                     allowed_ids_.contains(lobby_id(hello.nickname, player_key, std::nullopt, 0));
  // (Phase 2: a player the host does not know, asked about after a ban: both knocks say so, the joiner's line says why)
  const std::uint8_t new_player = c.asked_as_new ? join_knock::new_player : std::uint8_t{0};
  send(*host_, kChannelSession,
       JoinKnock{c.knock, knock_wait_s(), static_cast<std::uint8_t>((known ? join_knock::known : 0) | new_player),
                 hello.nickname});
  // The joiner learns it waits, and for how long (its game waits that long for WELCOME).
  send(id, kChannelSession, JoinKnock{c.knock, knock_wait_s(), new_player, hello.nickname});
  // (the host's chat says why only for a knock that really waits: a flood past max_held_joins is refused silently)
  if (c.asked_as_new) say_to(*host_, hello.nickname + " asks to join: " + new_player_reason(c) + ". /allow or /deny");
  ++stats_.joins_held;
  log(hello.nickname + " asks to join: waiting for the host's answer (knock " + std::to_string(c.knock) +
      (known ? ", let in before" : "") + ")");
}

void Session::on_join_allow(ConnectionId id, const JoinAllow& a, std::uint64_t now_us) {
  if (!hosts_rules(id)) {
    ++stats_.join_answers_stray;  // only the host answers
    return;
  }
  const auto it = std::find_if(connections_.begin(), connections_.end(), [&](const auto& e) {
    return e.second.state == State::held && e.second.knock == a.knock;
  });
  if (it == connections_.end()) {
    ++stats_.join_answers_stray;  // over already: the joiner left, or the time ran out
    return;
  }
  const ConnectionId joiner = it->first;
  Connection& c = it->second;
  const Hello hello = *c.pending_hello;
  c.pending_hello.reset();
  const std::optional<PlayerKey> key = c.player_key;
  // Only a key is remembered: a name is easy to take.
  const std::string who = lobby_id(hello.nickname, key, std::nullopt, 0);
  if (!a.allow) {
    ++stats_.joins_denied;
    // Turned away without asking until the session ends, as a ban (by name without a key). design-perma-ban-0144
    // 4.2: "/deny always" by the host's game on the server's own PC is a kept ban, as /ban (and it is not known now).
    if (a.remember) {
      banned_ids_.insert(who);
      if (!c.parent && ban_kept_by(id)) {
        if (const std::size_t kept = bans_->add_ban(ban_candidate(c, key), hello.nickname, today()); kept != 0) {
          log("ban " + std::to_string(kept) + " kept: " + hello.nickname + " (denied always)");
        }
      }
      known_->forget(c.id_p);
    }
    refuse(joiner, c, RefuseReason::not_let_in, now_us,
           "the host did not let " + hello.nickname + " in" + (a.remember ? " (and keeps them out)" : ""));
    return;
  }
  ++stats_.joins_allowed;
  if (key) {
    allowed_ids_.insert(who);
    if (a.remember) remembered_ids_.insert(who);
  }
  // design-perma-ban-0144 4.2: "/allow always" = known from now on (coop-known.txt), past this hosting too.
  if (a.remember && !c.id_p.empty() && !c.parent) known_->allow(c.id_p, hello.nickname, today());
  log("the host lets " + hello.nickname + " in" +
      (a.remember && key ? " (and they join without asking from now on)" : ""));
  // Its wait was not silence: a held joiner is told to wait, nobody pings it, and it says nothing until WELCOME. Heard
  // now, so the silence timeout counts from its admission (a run: let in 46 s after its knock, it timed out at once).
  c.last_heard = now_us;
  c.state = State::awaiting_hello;  // admit() moves it on to joined or closing
  admit(joiner, c, hello, now_us, key, /*approved=*/true);
}

// Tells the host a knock it was asked about is over (wait 0).
void Session::knock_over(const Connection& c) {
  if (!host_ || !c.pending_hello) return;
  send(*host_, kChannelSession, JoinKnock{c.knock, 0, 0, c.pending_hello->nickname});
}

void Session::refuse_held(std::uint64_t now_us, const std::string& why) {
  for (auto& [id, c] : connections_) {
    if (c.state != State::held) continue;
    ++stats_.joins_unanswered;
    refuse(id, c, RefuseReason::not_let_in, now_us, why);
  }
}

// Crossplay (docs/crossplay.md): the client a player runs, as its HELLO names it (build_id: this kit's module, another
// launcher's build of the same module, a test tool). Only for the log, so a desync between two clients can be told
// apart; nothing is decided by it. Printable ASCII only, at most 48 characters (it comes from another player's game).
std::string Session::client_label(const std::string& build_id) {
  std::string out;
  for (const char ch : build_id) {
    if (out.size() >= 48) break;
    if (ch >= 0x20 && ch <= 0x7e) out.push_back(ch);
  }
  return out.empty() ? std::string("unnamed") : out;
}

void Session::on_player_message(ConnectionId id, Connection& c, std::uint8_t channel,
                                Message& message, std::size_t bytes, std::uint64_t now_us) {
  const std::size_t raw_bytes = bytes;  // its size as it came (the rate's bytes may leave some out)
  if (std::holds_alternative<Pong>(message)) {  // our PING answered
    c.pong_seen = true;
    note_got_in(c);
    return;
  }
  if (std::holds_alternative<FlagSnapshot>(message)) bytes = 0;  // see bytes_per_second
  // The host's save: a few hundred KB at once, paced by the host's game (one
  // part a frame, its outbox capped, each guest answered once) and taken from
  // the host only (on_save). Outside the host's byte and message budgets: a
  // part dropped here would leave the guest's transfer unfinished.
  // (A guest's parts only as far as the host's player took its offered save: offered_part, a size the host knows.)
  const auto* save_part = std::get_if<SavePart>(&message);
  const bool host_save = save_part != nullptr && (id == host_ || offered_part(c, *save_part, now_us) != nullptr);
  // A split-screen seat's envelope is charged to that seat (on_local), not to
  // its game as well: two to four players on one connection keep their rates.
  const bool seat_envelope =
      (std::holds_alternative<LocalSample>(message) &&
       local_player(id, std::get<LocalSample>(message).seat)) ||
      (std::holds_alternative<LocalMessage>(message) && local_player(id, std::get<LocalMessage>(message).seat));
  // fix-scene-relay-order-0143: a Link's sounds, effects and emotes have a budget of their own (cosmetic_per_second)
  // and never wait: a flood of them never holds back a flag, a kill or a hand-over answer behind it.
  const bool cosmetic = std::holds_alternative<LinkSound>(message) || std::holds_alternative<LinkEffect>(message) ||
                        std::holds_alternative<EnemySound>(message) || std::holds_alternative<Emote>(message) ||
                        std::holds_alternative<RogueWave>(message);
  // A scene relay is judged by its sender's scenes as it came, not as it leaves the queue (it may wait past a scene
  // change).
  const bool scene_ok = arrival_scene_ok(c, message);
  // Reliable messages wait in order behind any already waiting, and over the rate they wait instead of being dropped
  // (reliable_queue_max). PING is answered at once or not at all (a late PONG would skew the clock), unreliable ones
  // are dropped as before.
  const bool waits = channel <= kChannelOwnership && !std::holds_alternative<Ping>(message) && !host_save &&
                     !seat_envelope && !cosmetic;
  const auto defer = [&] {
    // Bounded by count and by bytes: a message may be up to 64 KiB, so 4096 of them alone would let one player
    // make the server hold 256 MiB.
    if (c.deferred.size() >= config_.reliable_queue_max ||
        c.deferred_bytes + raw_bytes > config_.reliable_queue_bytes_max) {
      count_rate_limited(c, message);
      return;
    }
    ++stats_.rate_deferred;
    c.deferred_bytes += raw_bytes;
    // Its arrival time goes with it: a FLAG_SET that came before the host's save load is the guest's old value
    // even when it is handled after it (on_flag_set's reset fence).
    c.deferred.push_back({channel, std::move(message), bytes, raw_bytes, now_us, scene_ok});
  };
  if (waits && !c.deferred.empty()) {
    defer();
    return;
  }
  if (!host_save && !seat_envelope &&
      !within_rate(c, channel, bytes, now_us, cosmetic, std::holds_alternative<ObjectPose>(message))) {
    if (waits) {
      defer();
    } else {
      count_rate_limited(c, message);
    }
    return;
  }
  dispatch_player_message(id, c, channel, message, now_us, now_us, scene_ok);
}

void Session::run_deferred(std::uint64_t now_us) {
  std::vector<ConnectionId> waiting;
  for (const auto& [id, c] : connections_) {
    if (!c.deferred.empty()) waiting.push_back(id);
  }
  for (const ConnectionId id : waiting) {
    // Each step may remove players (a LEAVE): look the connection up again every time.
    for (;;) {
      auto it = connections_.find(id);
      if (it == connections_.end() || it->second.deferred.empty()) break;
      Connection& c = it->second;
      if (c.state != State::joined) {
        c.deferred.clear();
        c.deferred_bytes = 0;
        break;
      }
      Connection::Deferred& d = c.deferred.front();
      if (!within_rate(c, d.channel, d.bytes, now_us)) break;
      Connection::Deferred next = std::move(d);
      c.deferred.pop_front();
      c.deferred_bytes -= std::min(c.deferred_bytes, next.raw_bytes);
      dispatch_player_message(id, c, next.channel, next.message, now_us, next.received_us, next.scene_ok);
    }
  }
}

void Session::dispatch_player_message(ConnectionId id, Connection& c, std::uint8_t channel, Message& message,
                                      std::uint64_t now_us, std::uint64_t received_us, bool scene_ok) {
  if (const auto* ping = std::get_if<Ping>(&message)) {
    c.ping_seen = true;
    note_got_in(c);
    send(id, kChannelSession, Pong{ping->sender_time_us, now_us});
    return;
  }
  if (std::holds_alternative<Hello>(message)) {
    ++stats_.repeated_hello;
    return;
  }
  if (race_ && race_private(message)) {  // race mode: the world stays in each game, neither kept nor relayed
    ++stats_.race_dropped;
    return;
  }
  if (const auto* ride = std::get_if<PlayerRide>(&message)) {
    // anim-sync-all P3: whose horse is out (HORSE_HIT); relayed as before below.
    c.ride_us = now_us;
    c.ride_flags = ride->flags;
  }
  if (const auto* room = std::get_if<BossRoom>(&message)) {
    // Heroes vs Villains: whether this player is in a boss room; relayed as before below.
    const bool in = room->state != BossState::left && room->state != BossState::defeated;
    c.boss_room_scene = in ? room->scene : std::string();
    c.boss_room_us = now_us;
  }
  if (std::holds_alternative<LocalJoin>(message) || std::holds_alternative<LocalLeave>(message) ||
      std::holds_alternative<LocalSample>(message) || std::holds_alternative<LocalMessage>(message)) {
    on_local(id, c, message, now_us);
    return;
  }
  // PLAYER_STATUS, CHAT and PLAYER_SAMPLE carry the sender: the server writes
  // it from the connection, never trusting the message. TEST_PAYLOAD has no
  // player field and goes on as it came. check_received has already refused
  // every server-only type, so nothing else reaches here.
  if (auto* j = std::get_if<JoinPartner>(&message)) {
    on_join_partner(id, c, *j);
    return;
  }
  if (const auto* link = std::get_if<PeerLink>(&message)) {   // (Steam guest links: never relayed)
    on_peer_link(id, c, *link);
    return;
  }
  if (const auto* here = std::get_if<SteamHere>(&message)) {   // (Steam ways: never relayed)
    on_steam_here(id, c, *here);
    return;
  }
  if (std::holds_alternative<FlagSet>(message)) {
    on_flag_set(id, c, message, received_us);
    return;
  }
  if (std::holds_alternative<FlagState>(message) || std::holds_alternative<FlagReset>(message)) {
    on_flag_state(id, c, message, now_us);
    return;
  }
  if (const auto* load = std::get_if<FlagLoad>(&message)) {
    on_flag_load(c, *load);
    return;
  }
  if (const auto* delta = std::get_if<FlagDelta>(&message)) {
    on_flag_delta(id, c, *delta);
    return;
  }
  if (const auto* ack = std::get_if<FlagDeltaAck>(&message)) {
    on_flag_delta_ack(id, *ack);
    return;
  }
  if (std::holds_alternative<SaveAsk>(message) || std::holds_alternative<SavePart>(message)) {
    on_save(id, c, message, now_us);
    return;
  }
  if (std::holds_alternative<SaveOffer>(message) || std::holds_alternative<SaveOfferAnswer>(message)) {
    on_save_offer(id, c, message, now_us);
    return;
  }
  if (const auto* part = std::get_if<FlagSnapshot>(&message)) {
    on_flag_snapshot(id, c, *part);
    return;
  }
  if (const auto* present = std::get_if<ObjectPresent>(&message)) {
    on_object_present(id, c, *present, now_us);
    return;
  }
  if (auto* d = std::get_if<Damage>(&message)) {
    on_damage(id, c, *d, now_us);
    return;
  }
  if (const auto* mode = std::get_if<PvpMode>(&message)) {
    on_pvp_mode(id, c, *mode);
    return;
  }
  if (const auto* mode = std::get_if<EnhanceMode>(&message)) {
    on_enhance_mode(id, c, *mode);
    return;
  }
  if (const auto* fight = std::get_if<EnhanceFight>(&message)) {
    on_enhance_fight(id, c, *fight);
    return;
  }
  if (const auto* mode = std::get_if<PartyWaitMode>(&message)) {
    on_party_wait_mode(id, c, *mode);
    return;
  }
  if (const auto* wish = std::get_if<Difficulty>(&message)) {
    on_difficulty(id, c, *wish);
    return;
  }
  if (std::holds_alternative<BossDifficulty>(message)) {
    on_boss_hit(c);
    return;
  }
  if (const auto* room = std::get_if<BossRoom>(&message)) {
    // Noted for the boss fight's player count, then relayed (below).
    if (room->state != BossState::left) {
      c.boss_room = room->room;
      c.boss_room_of = room->scene;
      judge_enhance_asks(id, c);
    } else if (c.boss_room == room->room) {
      c.boss_room.reset();
    }
    tell_boss_difficulty();
  }
  if (std::holds_alternative<ModList>(message) || std::holds_alternative<ModSettings>(message)) {
    on_mods(id, c, message, now_us);
    return;
  }
  if (auto* data = std::get_if<ModData>(&message)) {
    on_mod_data(id, c, *data, now_us);
    return;
  }
  if (std::holds_alternative<PvpHit>(message)) {
    on_pvp_hit(id, c, message, now_us);
    return;
  }
  // Heroes vs Villains: none of these is relayed as sent; the server answers.
  if (const auto* pick = std::get_if<SidePick>(&message)) {
    hv_send(hv_.pick(c.number, pick->side, now_us));
    hv_recheck(now_us);
    return;
  }
  if (const auto* set = std::get_if<SideSet>(&message)) {
    if (host_ && *host_ == id) hv_send(hv_.assign(set->player, set->side, now_us));
    hv_recheck(now_us);
    return;
  }
  if (const auto* ready = std::get_if<HvReady>(&message)) {
    c.hv_ready = *ready;
    hv_recheck(now_us);
    return;
  }
  if (const auto* setup = std::get_if<HvSetup>(&message)) {
    on_hv_setup(id, *setup, now_us);
    return;
  }
  if (const auto* ask = std::get_if<PossessAsk>(&message)) {
    on_possess_ask(id, c, *ask, now_us);
    return;
  }
  if (const auto* ask = std::get_if<RaiseAsk>(&message)) {
    on_raise_ask(c, *ask, now_us);
    return;
  }
  if (const auto* st = std::get_if<PossessState>(&message)) {
    HvResult r;
    if (!hv_.from_owner(c.number, *st, now_us, r)) ++stats_.hv_dropped;
    hv_send(r);
    return;
  }
  if (const auto* round = std::get_if<RoundState>(&message)) {
    HvResult r;
    const bool host = host_ && *host_ == id;
    const bool beaten = round->phase == RoundPhase::ended && round->winner == RoundWinner::heroes;
    const bool taken = beaten ? hv_.beaten(host, c.number, now_us, r)
                              : hv_.round_from(host, static_cast<std::uint8_t>(round->phase), now_us, r, c.scene);
    if (!taken) ++stats_.hv_dropped;
    hv_send(r);
    return;
  }
  // Down but not out (docs/protocol.md): the host's rules, a revive to its
  // downed player only, and each player's state kept for the owner rules.
  if (const auto* mode = std::get_if<DbnoMode>(&message)) {
    on_dbno_mode(id, c, *mode);
    return;
  }
  if (std::holds_alternative<DbnoRevive>(message)) {
    on_dbno_revive(id, c, message);
    return;
  }
  if (const auto* heart = std::get_if<BossHeart>(&message)) {
    on_boss_heart(id, c, *heart);
    return;
  }
  // Row 159: the host's save load, its bosses alive. The host's only (as FLAG_RESET), to everyone else on the
  // progress channel, after the FLAG_RESET it sent first. Never kept: a later joiner takes the host's save.
  if (std::holds_alternative<BossAlive>(message)) {
    if (id != host_) {
      ++stats_.boss_alive_refused;
      note_refused(c, "host-only messages", now_us);
      return;
    }
    set_sender(message, c.number);
    send_to_others(id, kChannelProgress, message);
    last_boss_alive_ = std::get<BossAlive>(message);   // only for a rejoiner that missed this load (resync_rejoiner)
    ++stats_.boss_alive_relayed;
    ++stats_.relayed;
    return;
  }
  // design-flag-heal-0142: the host's flag digest goes to everyone else, a guest's ask to the host only, each with its
  // sender's number; any other sender's is dropped, and so is one within kFlagDigestEveryUs of that player's last
  // relayed one. Never kept: the server knows neither the lists nor the rules (docs/protocol.md, "Flag heal").
  if (std::holds_alternative<FlagDigest>(message) || std::holds_alternative<FlagDigestAsk>(message)) {
    const bool digest = std::holds_alternative<FlagDigest>(message);
    const bool from_host = host_ && *host_ == id;
    if (digest != from_host) {
      ++stats_.flag_digests_refused;
      if (digest) note_refused(c, "host-only messages", now_us);   // (an ask from the host: a host change in flight)
      return;
    }
    std::uint64_t& last = digest ? c.flag_digest_us : c.flag_digest_ask_us;
    if (last != 0 && now_us - last < kFlagDigestEveryUs) {
      ++stats_.flag_digests_limited;
      return;
    }
    last = now_us;
    set_sender(message, c.number);
    if (digest) {
      send_to_others(id, kChannelProgress, message);
    } else {
      send(*host_, kChannelProgress, message);
    }
    ++stats_.flag_digests_relayed;
    ++stats_.relayed;
    return;
  }
  if (const auto* st = std::get_if<DbnoStatus>(&message)) {
    c.dbno = st->state;  // then relayed to everyone, below
    hv_send(hv_.dbno(c.number, st->state, now_us));  // Heroes vs Villains: respawns spent, a round's end
  }
  // A PVP_HURT naming its own sender as the attacker is nobody's.
  if (std::holds_alternative<PvpHurt>(message) && !set_sender(message, c.number)) {
    ++stats_.pvp_hits_dropped;
    return;
  }
  if (const auto* group = std::get_if<ObjectGroup>(&message)) {
    on_object_group(id, c, *group, now_us);
    return;
  }
  if (const auto* lure = std::get_if<FishLure>(&message)) {
    on_fish_lure(c, *lure, now_us);
    return;
  }
  if (const auto* share = std::get_if<BombShare>(&message)) {
    c.bomb_share = share->on;
    return;
  }
  if (const auto* take = std::get_if<BombTake>(&message)) {
    on_bomb_take(id, c, *take, now_us);
    return;
  }
  if (const auto* share = std::get_if<LiftShare>(&message)) {
    c.lift_share = share->on;
    return;
  }
  if (std::holds_alternative<LiftAsk>(message) || std::holds_alternative<LiftAnswer>(message) ||
      std::holds_alternative<LiftPlace>(message)) {
    on_lift(id, c, message, now_us);
    return;
  }
  if (const auto* native = std::get_if<PvpNative>(&message)) {
    c.pvp_native = native->on;
    set_sender(message, c.number);
    send_to_others(id, kChannelOwnership, message);
    ++stats_.relayed;
    return;
  }
  if (std::holds_alternative<PvpStrike>(message)) {
    on_pvp_strike(id, c, message, now_us);
    return;
  }
  if (std::holds_alternative<HorseHit>(message)) {
    on_horse_hit(id, c, message, now_us);
    return;
  }
  if (std::holds_alternative<PvpResult>(message)) {
    on_pvp_result(id, c, message, now_us);
    return;
  }
  if (auto* ring = std::get_if<EventRing>(&message)) {
    // build-sync-net-lanes-0144 P1: the sender's ring counts, less what this server dropped on purpose (those were
    // never meant to arrive), to the others in its scene, never kept.
    ring->player_number = c.number;
    for (RingCount& count : ring->lanes) {
      if (count.lane < c.ring_withheld.size()) count.sent -= c.ring_withheld[count.lane];
    }
    if (c.scene.empty()) return;
    send_to_scene(c.scene, id, channel, message);
    ++stats_.relayed;
    return;
  }
  if (auto* cut = std::get_if<GrassCut>(&message)) {
    on_grass_cut(id, c, *cut, now_us);
    return;
  }
  if (auto* door = std::get_if<DoorPlay>(&message)) {
    // design-door-open-seen-0142: relayed to the others in the scene the server has for the sender, never kept.
    if (c.scene.empty()) {
      withhold(c, MessageType::door_play);
      return;
    }
    door->player_number = c.number;
    send_to_scene(c.scene, id, channel, message);
    ++stats_.relayed;
    return;
  }
  if (std::holds_alternative<DungeonEvent>(message) || std::holds_alternative<SwitchState>(message) ||
      std::holds_alternative<StoryEnd>(message) || std::holds_alternative<StoryRuns>(message)) {
    // fix-spawn-grief-0144 item 3: a player's room events at a game's rate, not a flood forced on its scene.
    if (!c.room_event_rate.Take(now_us, protocol::spawn_guard::kRoomEventBurst,
                                protocol::spawn_guard::kRoomEventRefillUs)) {
      ++stats_.room_event_flood;
          // fix-autokick-honest-world-changes-0151: over its rate is no proof of a lying game (refused, never toward the kick).
      guard_refused(c,
                    std::string(std::holds_alternative<DungeonEvent>(message)  ? "DUNGEON_EVENT"
                                : std::holds_alternative<SwitchState>(message) ? "SWITCH_STATE"
                                : std::holds_alternative<StoryRuns>(message)   ? "STORY_RUNS"
                                                                               : "STORY_END") +
                        ": too fast",
                    now_us, /*toward_kick=*/false);
      return;
    }
  }
  if (std::holds_alternative<DungeonEvent>(message) || std::holds_alternative<SwitchState>(message) ||
      std::holds_alternative<StoryRuns>(message)) {
    // deku-dungeon-2, room-objects, story-start-after-entry: relayed to the others in the sender's scene, never kept.
    set_sender(message, c.number);
    const std::string& scene = std::holds_alternative<DungeonEvent>(message) ? std::get<DungeonEvent>(message).scene
                               : std::holds_alternative<SwitchState>(message) ? std::get<SwitchState>(message).scene
                                                                              : std::get<StoryRuns>(message).scene;
    if (!scene_ok) {  // late, from the scene it left (fix-scene-relay-order-0143: as it came, not as it left the queue)
      ++stats_.scene_relay_late;
      withhold(c, type_of(message));
      return;
    }
    relay_to_scene(scene, id, channel, message, now_us);
    ++stats_.relayed;
    return;
  }
  if (std::holds_alternative<StoryEnd>(message)) {
    // story-skip-together: relayed to the others in the sender's scene now (the start went there), never kept.
    set_sender(message, c.number);
    if (c.scene.empty()) return;
    send_to_scene(c.scene, id, channel, message);
    ++stats_.relayed;
    return;
  }
  if (const auto* name = std::get_if<PlayerName>(&message)) {
    on_player_name(id, c, name->nickname);
    return;
  }
  if (std::holds_alternative<ReportOffer>(message)) {
    // design-ingame-bug-report-0153 phase 2A: said in the others' chat, so the host's chat mute holds it too; never kept.
    if ((lobby_mutes_of(c) & lobby_mute::chat) != 0 ||
        (c.report_offer_us && now_us - *c.report_offer_us < kReportOfferApartUs)) {
      ++stats_.report_offers_dropped;
      return;
    }
    c.report_offer_us = now_us;
    set_sender(message, c.number);
    send_to_others(id, kChannelSession, message);
    ++stats_.relayed;
    return;
  }
  if (const auto* lobby = std::get_if<LobbyAction>(&message)) {
    on_lobby(id, *lobby, now_us);
    return;
  }
  if (const auto* edit = std::get_if<LobbyBanEdit>(&message)) {
    on_lobby_ban_edit(id, c, *edit);   // design-perma-ban-0144 Phase 3: the Banned players page
    return;
  }
  if (const auto* answer = std::get_if<JoinAllow>(&message)) {
    on_join_allow(id, *answer, now_us);
    return;
  }
  // The Lobby: the host muted this player's chat or voice; nothing relayed. One drop for both chat types (CHAT,
  // WHISPER), then one rate for both: at most kChatLines lines in any kChatWindowUs per player (the games refuse
  // the next with a notice first; one that comes anyway is dropped here).
  const bool chat_line = std::holds_alternative<Chat>(message) || std::holds_alternative<Whisper>(message);
  if (chat_line && (lobby_mutes_of(c) & lobby_mute::chat) != 0) {
    ++stats_.chat_muted;
    if (std::holds_alternative<Whisper>(message)) ++stats_.whisper_dropped;
    return;
  }
  if (chat_line) {
    auto& times = c.chat_times;
    while (!times.empty() && now_us - times.front() >= kChatWindowUs) times.pop_front();
    if (times.size() >= kChatLines) {
      ++stats_.chat_limited;
      return;
    }
    times.push_back(now_us);
  }
  if (std::holds_alternative<Chat>(message) || std::holds_alternative<Whisper>(message) ||
      std::holds_alternative<VoiceFrame>(message)) {
    c.active_at = now_us;
  }
  if (std::holds_alternative<Whisper>(message)) {
    on_whisper(id, c, message);
    return;
  }
  // fix-public-automod-0144: "/votekick N" is the server's, never relayed (a server before 0.15.0 relays it as a line).
  if (const auto* chat = std::get_if<Chat>(&message)) {
    std::string head = chat->text.substr(0, 10);
    std::transform(head.begin(), head.end(), head.begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (head == "/votekick" || head == "/votekick ") {
      on_vote_kick(id, c, chat->text, now_us);
      return;
    }
    // design-bot-flood-0144: "/kicknew N", the host's or an admin's; never relayed either.
    if (head == "/kicknew" || head.rfind("/kicknew ", 0) == 0) {
      const bool admin = !hosts_rules(id) && is_admin_game(id);
      if (!hosts_rules(id) && !admin) {
        say_to(game_of(id), "/kicknew is for the host or an admin: /votekick starts a vote");
        return;
      }
      std::vector<std::string> w;
      std::istringstream in(chat->text);
      for (std::string word; in >> word;) w.push_back(word);
      say_to(game_of(id), kick_new(w, id, now_us, admin ? "an admin" : "the host"));
      return;
    }
    // design-perma-ban-0144: the host's "/bans" and "/unban N" in its chat (also the Lobby tab's Banned players page),
    // never relayed. Phase 3: only a game that may keep that list (bans_flags: the host's game on the server's own PC,
    // or an admin id); a hand-over host's chat is not theirs to change.
    if (bans_flags(id) != 0 && (head == "/bans" || head.rfind("/bans ", 0) == 0 || head.rfind("/unban ", 0) == 0)) {
      std::vector<std::string> w;
      std::istringstream in(chat->text);
      for (std::string word; in >> word;) w.push_back(word);
      if (!w.empty()) {
        std::transform(w[0].begin(), w[0].end(), w[0].begin(), [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
      }
      // (only a number of at most 4 digits reaches ban_admin: "/unban Riley" is told how, never thrown on)
      const bool number = w.size() == 2 && !w[1].empty() && w[1].size() <= 4 &&
                          w[1].find_first_not_of("0123456789") == std::string::npos;
      const std::string answer = (w.size() == 1 && w[0] == "/bans") || (!w.empty() && w[0] == "/unban" && number)
                                     ? ban_admin(w)
                                     : std::string("bans: /bans lists them, /unban N lifts one");
      // One chat line each (a CHAT line holds no line break).
      std::istringstream lines(answer);
      for (std::string line; std::getline(lines, line);) {
        const std::size_t text = line.find_first_not_of(' ');
        if (text != std::string::npos) say_to(id, line.substr(text));
      }
      return;
    }
  }
  if (auto* voice = std::get_if<VoiceFrame>(&message)) {
    if ((lobby_mutes_of(c) & lobby_mute::voice) != 0) {
      ++stats_.voice_muted;
      return;
    }
    on_voice(id, c, *voice, now_us);
    return;
  }
  if (std::holds_alternative<PlatformClock>(message) ||
      std::holds_alternative<PlatformCounter>(message)) {
    // platforms-b/-b2: as DUNGEON_EVENT, relayed to the sender's scene, never kept.
    set_sender(message, c.number);
    const std::string& scene = std::holds_alternative<PlatformClock>(message)
                                   ? std::get<PlatformClock>(message).scene
                                   : std::get<PlatformCounter>(message).scene;
    if (!scene_ok) {
      ++stats_.scene_relay_late;
      return;
    }
    send_to_scene(scene, id, channel, message);
    ++stats_.relayed;
    return;
  }
  if (std::holds_alternative<WorldBreak>(message) || std::holds_alternative<WorldMove>(message) ||
      std::holds_alternative<WorldPlace>(message) || std::holds_alternative<WorldHit>(message) ||
      std::holds_alternative<SignCut>(message)) {
    on_world(id, c, channel, message, now_us);
    return;
  }
  // design-drop-owner-roll-0142 P1: a source's sourced drops come from one game, the first that sent one for it in
  // the scene (its roller). Another game's for the same source (two kills inside one round trip) are withheld; that
  // game deletes its own when the roller's arrives.
  if (const auto* drop = std::get_if<DropSpawn>(&message)) {
    // fix-spawn-grief-0144 item 3: a pickup the games share, in the sender's own scene, at a game's rate.
    bool fast = false;
    // fix-rando-owed-token-item-0152: or what a placed Gold Skulltula left, named for the games that owe it.
    const bool skulltula = (drop->flags & drop_spawn::sourced) != 0 && drop->source.kind == ObjectKind::placed &&
                           protocol::spawn_guard::IsSkulltulaDropActor(drop->actor);
    const char* why = !skulltula && !protocol::spawn_guard::IsDropActor(drop->actor) ? "no shared pickup"
                      : drop->scene != c.scene                                       ? "another scene"
                      : (fast = !c.drop_rate.Take(now_us, protocol::spawn_guard::kDropBurst,
                                                  protocol::spawn_guard::kDropRefillUs))
                          ? "too fast"
                          : nullptr;
    if (why != nullptr) {
      ++stats_.drop_refused;
      // fix-autokick-honest-world-changes-0151: a rate refusal is not toward the auto-kick (a boss's drop shower).
      guard_refused(c, "drop " + drop->actor.substr(0, 64) + ": " + why, now_us, /*toward_kick=*/!fast);
      return;
    }
  }
  if (const auto* drop = std::get_if<DropSpawn>(&message);
      drop != nullptr && (drop->flags & drop_spawn::sourced) != 0 &&
      protocol::spawn_guard::IsDropActor(drop->actor)) {  // (a Skulltula's named item is no roll: every word passes)
    auto& sources = drop_sources_[drop->scene];
    if (sources.size() >= kMaxDropSources && !sources.contains(drop->source)) sources.clear();
    // fix-drops-own-number-rejoin-0153: a drop told again for a player who came in is its maker's, whoever says it:
    // the roller left, and the game that kept its drop tells it (to the roller too, when it comes back).
    const std::uint8_t roller = (drop->flags & drop_spawn::again) != 0 ? drop->id.maker : c.number;
    const auto [first, added] = sources.try_emplace(drop->source, roller);
    if (!added && first->second != roller) {
      ++stats_.drop_source_withheld;
      withhold(c, MessageType::drop_spawn);
      return;
    }
  }
  if (std::holds_alternative<ObjectSpawn>(message) ||
      std::holds_alternative<ObjectSample>(message) ||
      std::holds_alternative<ObjectRemove>(message) ||
      std::holds_alternative<HandoverState>(message)) {
    on_object_message(id, c, channel, message, now_us);
    return;
  }
  if (auto* pose = std::get_if<ObjectPose>(&message)) {
    on_object_pose(id, c, channel, *pose, now_us);
    return;
  }
  // Where the player is and whether its game runs, for the ownership rules.
  // The place of a sample from a scene it has just left is not its place.
  // design-sync-smoothness-0152 P2: PLAYER_SAMPLE comes order-free; a late one (older than the newest taken from
  // this player) is relayed as it came (presence places it by its stamp) but says nothing of where the player is now.
  const PlayerSample* newest_sample = nullptr;
  if (const auto* sample = std::get_if<PlayerSample>(&message)) {
    // fix-late-stamp-title-0152: nor does one made before its game went to the title but come after that notice
    // (another channel): it would put the player back in the scene it left, and the save load there be no entry.
    if (late_stamp(sample->time, c.newest_sample) || late_stamp(sample->time.server_time_us, c.title_us)) {
      ++stats_.late_samples;
    } else {
      if (sample->time.server_time_us != 0) c.newest_sample = sample->time;
      newest_sample = sample;
    }
  }
  if (const auto* sample = newest_sample) {
    const bool here = !sample->scene || (!stale_scene(c.sample_scene, c, *sample->scene) &&
                                         set_scene(id, c, *sample->scene, now_us));
    if (here && sample->position) {
      c.position = *sample->position;
      c.position_at = now_us;
      note_place(c, *sample->position, now_us);
    }
    // fix-regress-hookshot-0144 (review): its own world changes made here before its samples said so, judged once
    // this sample's Link place is known, so the "far from its Link" rule holds for them too.
    if (here && sample->scene) release_world_held(id, c, now_us);
    if (sample->age) c.age = *sample->age;
  } else if (const auto* st = std::get_if<PlayerStatus>(&message)) {
    on_status(c, st->flags, now_us);
  }
  if (sender_of(message)) set_sender(message, c.number);
  // G2 (player report #241): a proven boss death, the same rule as the games' (CoopBossBeaten::ProvenDeath): a game
  // took the boss's death event itself (BOSS_SCENE outro_start). Never BOSS_ROOM defeated, which a game also sends
  // on a guess. Kept, by boss and scene, for players who join later (told after the flag snapshot as that player's
  // outro_end, which a joiner's cutscene rules ignore); each game keeps only a boss's own dungeon scene.
  if (const auto* death = std::get_if<BossScene>(&message);
      death != nullptr && death->kind == BossSceneKind::outro_start) {
    BossScene kept = *death;  // the sender's number is set above
    kept.kind = BossSceneKind::outro_end;
    kept.start_in_ms = 0;  // (a joiner hears it later: no shared start)
    if (death->scene != c.scene) {
      // fix-spawn-grief-0144 item 3: only a game in that boss's scene took its death; a claim from anywhere else is
      // relayed as it came (each game judges it by its own scene) but never kept as progress for joiners.
      ++stats_.boss_death_unkept;
      guard_refused(c, "boss " + std::to_string(death->boss) + " death in " + death->scene + ": not in that scene",
                    now_us);
    } else if (boss_beaten_.size() < 64 && boss_beaten_.emplace(std::pair{death->boss, death->scene}, kept).second) {
      log("boss " + std::to_string(death->boss) + " died in " + death->scene + " (player " + std::to_string(c.number) +
          "'s game took its death): kept for players who join");
    }
    // Heroes vs Villains, Open world: the last boss's death is the Heroes' win, whichever game took it (the host's may
    // be far from the fight, and a guest's hears of it by no flag of its own). Taken as the host's word: the game of a
    // Villain in the fight may be the one that took the death. Once a match (beaten).
    if (death->scene == c.scene && death->boss == kLastBoss && death->scene == kLastBossScene) {
      HvResult r;
      if (hv_.beaten(true, c.number, now_us, r)) hv_send(r);
    }
  }
  ledger_take(c, message, now_us);  // bsc-scenes-ledger
  // build-sync-net-lanes-0144 P1: a player's Navi as it was last told, for a player who comes into its place later.
  if (const auto* navi = std::get_if<NaviState>(&message)) c.navi_state = *navi;
  if (std::holds_alternative<PlayerSample>(message) || std::holds_alternative<PlayerPose>(message)) {
    send_streamed(id, c, channel, message, now_us);
  } else if (place_only(message)) {
    send_to_place(id, c, channel, message);
  } else {
    send_to_others(id, channel, message);
  }
  ++stats_.relayed;
}

// WHISPER (protocol 26, design-chat-global-private-0143): to the named player's game only, never kept, its text
// never logged. A split-screen seat has no transport of its own (take_actions drops sends to its id), so its game's
// connection (the parent) gets it, the target kept so that game knows whom it is for. Dropped: the target gone, the
// sender itself, or a seat of the sender's own game (they share one screen).
void Session::on_whisper(ConnectionId id, Connection& c, Message& message) {
  const auto target = connection_of(std::get<Whisper>(message).target);
  if (!target || *target == id || same_game(id, *target) || !set_sender(message, c.number)) {
    ++stats_.whisper_dropped;
    return;
  }
  const Connection& t = connections_.at(*target);
  send(t.parent.value_or(*target), kChannelSession, message);
  ++stats_.whispers_relayed;
  ++stats_.relayed;
}

// The host changes PvP for everyone (its /pvp). Anyone else's is ignored, so
// nobody is hurt in a session whose host did not choose it. Everyone, the
// host included, gets the new value; an unchanged value is told back to the
// host alone, so its game still learns the session's.
void Session::on_pvp_mode(ConnectionId id, Connection& c, const PvpMode& m) {
  if (!hosts_rules(id)) {
    ++stats_.pvp_mode_refused;
    send(id, kChannelSession, PvpMode{pvp_set_by_, pvp_});
    return;
  }
  if (m.on == pvp_) {
    send(id, kChannelSession, PvpMode{pvp_set_by_, pvp_});
    return;
  }
  pvp_ = m.on;
  pvp_set_by_ = c.number;
  const PvpMode now{pvp_set_by_, pvp_};
  send(id, kChannelSession, now);
  send_to_others(id, kChannelSession, now);
  log(std::string("PvP turned ") + (pvp_ ? "on" : "off") + " by player " +
      std::to_string(c.number));
}

// The host turns wait for the party on or off for everyone (docs/party-wait.md), as PvP above: anyone else's ask
// is answered with the session's value and changes nothing.
void Session::on_party_wait_mode(ConnectionId id, Connection& c, const PartyWaitMode& m) {
  if (!hosts_rules(id)) {
    ++stats_.party_wait_mode_refused;
    send(id, kChannelSession, PartyWaitMode{party_wait_set_by_, party_wait_});
    return;
  }
  if (m.on == party_wait_) {
    send(id, kChannelSession, PartyWaitMode{party_wait_set_by_, party_wait_});
    return;
  }
  party_wait_ = m.on;
  party_wait_set_by_ = c.number;
  const PartyWaitMode now{party_wait_set_by_, party_wait_};
  send(id, kChannelSession, now);
  send_to_others(id, kChannelSession, now);
  log(std::string("Wait for the party turned ") + (party_wait_ ? "on" : "off") + " by player " +
      std::to_string(c.number));
}

// The host turns the fights' multiplayer changes on or off for everyone: as wait for the party above. A fight that is
// on keeps the values it started with.
void Session::on_enhance_mode(ConnectionId id, Connection& c, const EnhanceMode& m) {
  const bool may = hosts_rules(id);
  if (!may) ++stats_.enhance_mode_refused;
  if (!may || m.on == enhance_) {
    send(id, kChannelSession, EnhanceMode{enhance_set_by_, enhance_});
    return;
  }
  enhance_ = m.on;
  enhance_set_by_ = c.number;
  const EnhanceMode now{enhance_set_by_, enhance_};
  send(id, kChannelSession, now);
  send_to_others(id, kChannelSession, now);
  log(std::string("Multiplayer fights turned ") + (enhance_ ? "on" : "off") + " by player " +
      std::to_string(c.number));
}

// A game's copy of a fight started or ended. The first start fixes the fight's values for every game in it: who joins
// or leaves later, or a change of the setting, changes nothing in it.
void Session::on_enhance_fight(ConnectionId id, Connection& c, const EnhanceFight& m) {
  const EnhanceKey key{m.kind == EnhanceKind::boss_room ? std::string() : c.scene, m.kind, m.id};
  const std::pair which{m.kind, m.id};
  if (m.state == EnhanceState::over) {
    c.enhance_asks.erase(which);
    if (const auto fight = enhance_fights_.find(key); fight != enhance_fights_.end()) {
      fight->second.games.erase(id);
      if (fight->second.games.empty()) enhance_fights_.erase(fight);
    }
    return;
  }
  if (m.state == EnhanceState::hurt) {
    if (const auto ask = c.enhance_asks.find(which); ask != c.enhance_asks.end()) ask->second.hurt = true;
    if (const auto fight = enhance_fights_.find(key); fight != enhance_fights_.end() && fight->second.games.contains(id)) {
      fight->second.open = false;
    }
    return;
  }
  if (c.enhance_asks.size() < kMaxEnhanceAsks || c.enhance_asks.contains(which)) {
    c.enhance_asks.insert_or_assign(which, Connection::EnhanceAsk{m, false});
  }
  judge_enhance_fight(id, c, m, false);
}

// The place a start was sent from can reach the server after it: after a join, a reconnect or a server restart (no
// place yet), and at a scene change (still the old one). So a start is looked at again when the place changes.
void Session::judge_enhance_asks(ConnectionId id, const Connection& c) {
  if (c.enhance_asks.empty()) return;
  prune_enhance_fights();
  for (const auto& [which, ask] : c.enhance_asks) {
    const bool boss = which.first == EnhanceKind::boss_room;
    const auto fight = enhance_fights_.find(EnhanceKey{boss ? std::string() : c.scene, which.first, which.second});
    if (fight != enhance_fights_.end() && fight->second.games.contains(id)) continue;
    judge_enhance_fight(id, c, ask.start, ask.hurt);
  }
}

// No answer while the player is not known to be in the place: "off" would be final for its game.
void Session::judge_enhance_fight(ConnectionId id, const Connection& c, const EnhanceFight& m, bool hurt) {
  const bool boss = m.kind == EnhanceKind::boss_room;
  const std::uint8_t room = boss ? static_cast<std::uint8_t>(m.id) : std::uint8_t{0};
  if (boss ? !in_boss_room(c, room) : c.scene.empty()) return;
  prune_enhance_fights();
  const EnhanceKey key{boss ? std::string() : c.scene, m.kind, m.id};
  EnhanceFight answer{m.kind, m.id, EnhanceState::start, false, 1};
  auto fight = enhance_fights_.find(key);
  const bool wanted = enhance_ && !race_;
  // Its game had the changes on in this fight before it lost the connection: they stay on, for as many players, also
  // when the server restarted and this one is the first back.
  const bool had = wanted && m.on;
  // Everyone in the place, the downed too; a Villain fights on the other side. For an enemy the asking game says how
  // many are at it (its room), never more than the scene has.
  const auto count = [&] {
    const auto there = std::count_if(connections_.begin(), connections_.end(), [&](const auto& entry) {
      const Connection& o = entry.second;
      return o.state == State::joined && (boss ? in_boss_room(o, room) : o.scene == c.scene) &&
             hv_.side(o.number) != protocol::HvSide::villain;
    });
    const std::size_t most = std::clamp<std::size_t>(static_cast<std::size_t>(there), 1, kMaxPlayers);
    return static_cast<std::uint8_t>(boss ? most : std::clamp<std::size_t>(m.players, 1, most));
  };
  const auto say = [&](const EnhanceValues& v) {
    log("fight " + std::string(boss ? "in boss room " : "with enemy ") + std::to_string(m.id) + ": " +
        std::to_string(v.players) + " player(s), multiplayer changes " + (v.on ? "on" : "off"));
  };
  if (fight == enhance_fights_.end() && enhance_fights_.size() < kMaxEnhanceFights) {
    const std::uint8_t players = had ? std::max(count(), m.players) : count();
    const bool on = had || (wanted && players >= 2);
    fight = enhance_fights_.emplace(key, EnhanceValues{on, players, wanted && !on, {}}).first;
    say(fight->second);
  } else if (fight != enhance_fights_.end() && !fight->second.on && (fight->second.open || had) &&
             !fight->second.games.contains(id)) {
    // One player was ahead of the group: the next one in, before the first damage, makes it a group's fight.
    if (const std::uint8_t players = had ? std::max(count(), m.players) : count(); had || players >= 2) {
      EnhanceValues& v = fight->second;
      v.on = true;
      v.players = players;
      v.open = false;
      say(v);
      for (const ConnectionId game : v.games) {
        send(game, kChannelSession, EnhanceFight{m.kind, m.id, EnhanceState::start, true, players});
      }
    }
  }
  if (fight != enhance_fights_.end()) {
    fight->second.games.insert(id);
    if (hurt) fight->second.open = false;
    answer.on = fight->second.on;
    answer.players = fight->second.players;
  }
  send(id, kChannelSession, answer);
}

// A game that left the place or the session is in the fight no more; a fight with no game left is over.
void Session::prune_enhance_fights() {
  for (auto fight = enhance_fights_.begin(); fight != enhance_fights_.end();) {
    const EnhanceKey& key = fight->first;
    std::erase_if(fight->second.games, [&](ConnectionId id) {
      const auto c = connections_.find(id);
      if (c == connections_.end() || c->second.state != State::joined) return true;
      return key.kind == EnhanceKind::boss_room ? !in_boss_room(c->second, static_cast<std::uint8_t>(key.id))
                                                : c->second.scene != key.scene;
    });
    fight = fight->second.games.empty() ? enhance_fights_.erase(fight) : std::next(fight);
  }
}

Difficulty Session::difficulty() const {
  Difficulty d;
  d.set_by = difficulty_set_by_;
  d.auto_scale = difficulty_.auto_scale;
  d.preset = difficulty_.preset;
  d.custom = difficulty_.custom;
  d.values = ngplus_difficulty(difficulty_in_force(difficulty_, scaled_players()), ngplus_now());
  return d;
}

void Session::set_join_password(std::string password) {
  // Each player keeps the password its game knows, for its rejoin claim only: those who dropped and may still be trying
  // (a leave or a kick is not in departed_), then those in, so with too many the players in keep theirs.
  const auto keep = [&](const auto& player, const protocol::RejoinTokenBytes& token) {
    if (player.proved_password.empty() || player.proved_password == password) return;
    if (player.shown_token) keep_old_password(*player.shown_token, player.proved_password);
    keep_old_password(token, player.proved_password);
  };
  for (const Departed& d : departed_) keep(d, d.token);
  for (const auto& [id, c] : connections_) {
    if (c.state == State::joined && !c.parent) keep(c, c.rejoin_token);
  }
  // (an old password that is the session's again is no old one)
  std::erase_if(old_passwords_, [&](const OldPassword& o) { return o.password == password; });
  config_.join_password = std::move(password);
}

void Session::keep_old_password(const protocol::RejoinTokenBytes& token, const std::string& password) {
  forget_old_password(token);
  while (old_passwords_.size() >= kMaxOldPasswords) old_passwords_.erase(old_passwords_.begin());
  old_passwords_.push_back(OldPassword{token, password});
}

void Session::note_got_in(Connection& c) {
  if (!c.shown_token || !c.ping_seen || !c.pong_seen) return;
  forget_old_password(*c.shown_token);
  c.shown_token.reset();
}

void Session::forget_old_password(const protocol::RejoinTokenBytes& token) {
  std::erase_if(old_passwords_, [&](const OldPassword& o) { return same_proof(o.token, token); });
}

void Session::forget_dropped_passwords(const Connection& c, bool kicked) {
  const std::string from = guess_key(c.address, c.source);
  for (Departed& d : departed_) {
    const bool same_key = c.player_key && d.player_key == c.player_key;
    const bool same_place = !from.empty() && guess_key(d.address, d.source) == from;
    if (!same_key && !(same_place && (kicked || same_name(d.nickname, c.nickname)))) continue;
    d.proved_password.clear();
    forget_old_password(d.token);
    if (d.shown_token) forget_old_password(*d.shown_token);
  }
}

void Session::tell_difficulty_all() {
  const Difficulty now = difficulty();
  if (now.values == difficulty_told_) return;
  difficulty_told_ = now.values;
  std::vector<std::uint8_t> bytes;
  if (encode(Message{now}, bytes) != Error::none) return;
  for (const auto& [id, c] : connections_) {
    if (c.state == State::joined) actions_.push_back(SendAction{id, kChannelSession, bytes});
  }
  fix_all_scene_enemies();
}

// The host chooses the difficulty for everyone. Anyone else's is ignored
// and answered with what is in force, as is a choice that changes nothing.
// The host's sliders are kept through another level, so Custom comes back as
// it was left.
void Session::on_difficulty(ConnectionId id, Connection& c, const Difficulty& m) {
  const bool hosts = hosts_rules(id);
  DifficultyChoice wish = difficulty_;
  wish.auto_scale = m.auto_scale;
  wish.preset = m.preset;
  if (m.preset == DifficultyPreset::custom) wish.custom = clamp_difficulty(m.custom);
  if (!hosts || wish == difficulty_) {
    if (!hosts) ++stats_.difficulty_refused;
    send(id, kChannelSession, difficulty());
    return;
  }
  difficulty_ = wish;
  difficulty_set_by_ = c.number;
  const Difficulty now = difficulty();
  difficulty_told_ = now.values;
  send(id, kChannelSession, now);
  send_to_others(id, kChannelSession, now);
  tell_boss_difficulty();
  fix_all_scene_enemies();
  log("difficulty set by player " + std::to_string(c.number) + ": " +
      std::string(now.preset == DifficultyPreset::easy     ? "easy"
                  : now.preset == DifficultyPreset::normal ? "normal"
                  : now.preset == DifficultyPreset::hard   ? "hard"
                                                           : "custom") +
      (now.auto_scale ? ", scaled with players" : ", not scaled") + ", life " + std::to_string(now.values.hp_pct) +
      "%, damage " + std::to_string(now.values.damage_pct) + "%, enemies " +
      std::to_string(now.values.count_pct) + "%");
}

// In that boss room: its own game says so (a game's extra local players with it).
bool Session::in_boss_room(const Connection& c, std::uint8_t boss_room) const {
  if (c.state != State::joined) return false;
  if (c.boss_room == boss_room) return true;
  if (!c.parent) return false;
  const auto game = connections_.find(*c.parent);
  return game != connections_.end() && game->second.boss_room == boss_room;
}

// The players a boss fight is scaled for: those whose game is in that boss
// room (a game's extra local players with it). The one place that says who
// counts (Heroes vs Villains: the Heroes only, as scaled_players()).
std::size_t Session::counted_players(std::uint8_t boss_room) const {
  return static_cast<std::size_t>(std::count_if(connections_.begin(), connections_.end(), [&](const auto& entry) {
    const Connection& c = entry.second;
    // Paused, dead or downed: no sword in this fight. A Villain fights against it.
    return in_boss_room(c, boss_room) && (c.status & (status::paused | status::dead)) == 0 &&
           c.dbno == DbnoState::up && hv_.side(c.number) != protocol::HvSide::villain;
  }));
}

// A boss took a hit in `c`'s game: in a boss room with no fight yet, the fight
// starts and its count is fixed. Joining and leaving change nothing after that.
void Session::on_boss_hit(const Connection& c) {
  if (!c.boss_room || boss_fights_.contains(*c.boss_room)) return;
  const std::size_t players = std::max<std::size_t>(counted_players(*c.boss_room), 1);
  boss_fights_[*c.boss_room] = players;
  log("boss fight in room " + std::to_string(*c.boss_room) + ": fixed for " + std::to_string(players) + " player(s)");
  tell_boss_difficulty();
}

// A fight with nobody left in its room is over. Each game whose answer changed
// is told: its fight's values, or none.
void Session::tell_boss_difficulty() {
  prune_enhance_fights();  // (called whenever a player enters or leaves a place)
  std::erase_if(boss_fights_, [&](const auto& fight) {
    return std::none_of(connections_.begin(), connections_.end(),
                        [&](const auto& entry) { return in_boss_room(entry.second, fight.first); });
  });
  for (auto& [id, c] : connections_) {
    if (c.state != State::joined || c.parent) continue;
    BossDifficulty now;
    if (c.boss_room) {
      if (const auto fight = boss_fights_.find(*c.boss_room); fight != boss_fights_.end()) {
        const DifficultyValues v = ngplus_difficulty(difficulty_in_force(difficulty_, fight->second), ngplus_now());
        now = {static_cast<std::uint8_t>(fight->second), v.boss_hp_pct, v.boss_damage_pct};
      }
    }
    if (now == c.boss_told) continue;
    c.boss_told = now;
    send(id, kChannelSession, now);
  }
}

DifficultyChoice Session::lobby_difficulty() const {
  DifficultyChoice c = config_.difficulty;
  if (static_cast<std::uint8_t>(c.preset) >= kDifficultyPresets) c.preset = DifficultyPreset::normal;
  c.custom = clamp_difficulty(c.custom);
  return c;
}

void Session::tell_difficulty_change(ConnectionId except) {
  const Difficulty now = difficulty();
  if (now.values == difficulty_told_) return;
  difficulty_told_ = now.values;
  send_to_others(except, kChannelSession, now);
  fix_all_scene_enemies();
}

// A scene's extra enemies are planned by every game in it with one number, the server's (docs/protocol.md,
// "Difficulty"): the first enemy count above 100% in force while someone is there, kept until the scene is empty.
// True when it got its number now; every game in it is told then.
bool Session::fix_scene_enemies(const std::string& scene) {
  if (scene_enemies_.contains(scene) || !scene_has_player(scene)) return false;
  const std::uint16_t count = difficulty().values.count_pct;
  if (count <= 100) return false;
  scene_enemies_[scene] = count;
  log("scene " + scene + ": enemies " + std::to_string(count) + "% while anyone is there");
  for (const auto& [id, c] : connections_) {
    if (c.state == State::joined && !c.parent && c.scene == scene) {
      send(id, kChannelSession, SceneEnemies{scene, count});
    }
  }
  return true;
}

// The count in force moved: scenes with players that stood at 100% until now.
void Session::fix_all_scene_enemies() {
  std::set<std::string> scenes;
  for (const auto& [id, c] : connections_) {
    if (c.state == State::joined && !c.scene.empty()) scenes.insert(c.scene);
  }
  for (const std::string& scene : scenes) fix_scene_enemies(scene);
}

// A game that came into its scene, or loaded it again: the scene's number, or 0 for none. On the title (no scene): no
// scene and 0, so the number of the scene it left does not plan its next load there, which may be given another. (A
// split-screen player's game is told with its own player.)
void Session::tell_scene_enemies(ConnectionId id, const Connection& c) {
  if (c.parent) return;
  const auto fixed = scene_enemies_.find(c.scene);
  send(id, kChannelSession,
       SceneEnemies{c.scene, fixed != scene_enemies_.end() ? fixed->second : std::uint16_t{0}});
}

// Mods (docs/protocol.md, "Mods"). A MOD_LIST is kept per player and passed
// on; MOD_SETTINGS only from the host, kept for the joiners.
void Session::on_mods(ConnectionId id, Connection& c, Message& message, std::uint64_t now_us) {
  if (std::holds_alternative<ModSettings>(message) && (!host_ || *host_ != id)) {
    ++stats_.mod_settings_refused;
    note_refused(c, "host-only messages", now_us);
    return;
  }
  set_sender(message, c.number);
  if (const auto* list = std::get_if<ModList>(&message)) {
    // fix-public-automod-0144: a public or dedicated game takes no mod change mid-game (a game that brings in a
    // griefing mod after it joined): another set of mods, another version, or a known hash that changes is kicked by
    // the server; hashes found later (zero before) are no change. Not relayed.
    if (c.mods && self_moderated() && config_.auto_kick_refusals != 0) {
      const auto changed = [](const ModList& was, const ModList& now) {
        if (was.mods.size() != now.mods.size()) return true;
        for (const ModEntry& e : now.mods) {
          const auto it = std::find_if(was.mods.begin(), was.mods.end(), [&](const ModEntry& w) { return w.id == e.id; });
          if (it == was.mods.end() || it->version != e.version) return true;
          if (it->hash != ModHash{} && e.hash != ModHash{} && it->hash != e.hash) return true;
        }
        return false;
      };
      // (review-0144-bz: a change that makes the list the host's, as the mods gate asks, is no griefing)
      const auto host = host_ ? connections_.find(*host_) : connections_.end();
      const bool now_host_s = host != connections_.end() && host->first != id && host->second.mods &&
                              mods_same(*host->second.mods, *list);
      if (changed(*c.mods, *list) && !now_host_s) {
        if (c.auto_kick_why.empty()) c.auto_kick_why = "changed its mods mid-game";
        return;
      }
    }
    c.mods = *list;
    log("player " + std::to_string(c.number) + " runs " + std::to_string(list->mods.size()) + " shared mods");
  } else {
    mod_settings_ = std::get<ModSettings>(message);
    judge_game(game_id_of(mod_settings_->settings));
    // Race mode: on from the host's first "on" until the session empties. An "off" later does not bring
    // sharing back: what each game did alone is never pushed or pulled (docs/world.md, "Race mode").
    if (race_of(mod_settings_->settings).value_or(false) && !race_) {
      race_ = true;
      log("race mode on: the world stays in each game");
    }
  }
  send_to_others(id, kChannelSession, message);
  ++stats_.relayed;
  // Heroes vs Villains: the host's settings, after the relay (each game reads them first).
  if (const auto* settings = std::get_if<ModSettings>(&message)) {
    HvSettings hv = hv_settings_of(settings->settings);
    if (race_) hv.on = false;  // a race keeps no objects, so nothing could be taken
    hv_send(hv_.set_settings(hv, now_us), false);
    hv_tell_stage();
    hv_tell_count();
  }
  hv_recheck(now_us);
  // Seed gate: the host's list (or settings) came: the joiners who wait for its seed check are let in or refused now.
  if (host_ && *host_ == id) recheck_world_waits(now_us);
  if (std::holds_alternative<ModList>(message)) {
    // Mods gate: a new host list starts every player's grace again (their games match the new list at their title).
    if (host_ && *host_ == id) {
      for (auto& [cid, other] : connections_) other.mods_differ_since = 0;
    }
    mods_gate_check(now_us);
  }
}

void Session::mods_gate_check(std::uint64_t now_us) {
  if (!config_.mods_gate || !host_) return;
  const auto host = connections_.find(*host_);
  if (host == connections_.end() || !host->second.mods) return;   // (the host's list not in yet: nobody is checked)
  const ModList& host_mods = *host->second.mods;
  std::vector<ConnectionId> over;
  for (auto& [cid, c] : connections_) {
    if (cid == *host_ || c.state != State::joined || c.parent || !c.mods) continue;
    bool differs = false;
    for (const ModDiff& d : mod_diffs(host_mods, *c.mods)) {
      // (hashes made another way: one kit is older, which wrong_coop_version already turns away)
      differs = differs || (d.kind != ModDiffKind::host_kit_older && d.kind != ModDiffKind::own_kit_older);
    }
    if (!differs) {
      if (c.mods_differ_since != 0) log("player " + std::to_string(c.number) + "'s mods match the host's now");
      c.mods_differ_since = 0;
    } else if (c.mods_differ_since == 0) {
      c.mods_differ_since = now_us == 0 ? 1 : now_us;
      log("player " + std::to_string(c.number) + "'s mods differ from the host's: " +
          std::to_string(config_.mods_grace_us / 1'000'000) + " s to match them (public game)");
    } else if (now_us - c.mods_differ_since >= config_.mods_grace_us) {
      over.push_back(cid);
    }
  }
  for (const ConnectionId cid : over) {
    const auto it = connections_.find(cid);
    if (it == connections_.end()) continue;
    ++stats_.mods_differ;
    // fix-owner-online-kick-rejoin-loop-0152: which mods and what to do, before the REFUSED (its text cannot name them).
    say_to(cid, "your mods differ from the host's, so this public game took you out:");
    for (const std::string& line : mod_fix_lines(*connections_.at(*host_).mods, *it->second.mods, 6)) {
      log("player " + std::to_string(it->second.number) + " is told: " + line);
      say_to(cid, line);
    }
    send(cid, kChannelSession, Refused{RefuseReason::mods_differ});
    tell_version_once(RefuseReason::mods_differ, it->second.nickname, {},
                      it->second.nickname + " was taken out: their mods differ from yours.", now_us);
    actions_.push_back(DisconnectAction{cid});
    remove_player(cid, LeaveReason::kicked, now_us,
                  "mods still differ from the host's after " + std::to_string(config_.mods_grace_us / 1'000'000) +
                      " s (public game)");
  }
}

// Seed gate (SessionConfig::seed_gate, docs/seed-gate.md). The first player in hosts and is never checked.
JoinCheck Session::world_check(const Hello& hello) const {
  if (!config_.seed_gate || !host_) return {};
  const Connection& host = connections_.at(*host_);
  return join_check(host.mods ? &*host.mods : nullptr, hello.seeds, host.enemies, hello.enemies);
}

JoinWorld Session::host_world(WorldMismatch mismatch) const {
  JoinWorld w;
  w.mismatch = mismatch;
  w.host_release = session_release_;
  if (w.host_release.size() > kMaxBuildIdChars) w.host_release.clear();
  if (host_) {
    const Connection& host = connections_.at(*host_);
    w.host_name = host.nickname;
    if (host.mods) w.host_seeds = seed_entries(*host.mods);
    w.host_enemies = host.enemies;
  }
  if (w.host_name.empty()) w.host_name = "host";
  if (mod_settings_) {
    for (const ModSetting& s : mod_settings_->settings) {
      if (s.mod_id == kRandoModId && w.rando.size() < kMaxModSettingEntries) w.rando.push_back(s);
    }
  }
  return w;
}

void Session::recheck_world_waits(std::uint64_t now_us) {
  std::vector<ConnectionId> waiting;
  for (const auto& [id, c] : connections_) {
    if (c.state == State::world_wait) waiting.push_back(id);
  }
  for (const ConnectionId id : waiting) {
    const auto it = connections_.find(id);
    if (it == connections_.end() || it->second.state != State::world_wait) continue;  // (gone meanwhile)
    Connection& c = it->second;
    const JoinCheck check = world_check(*c.pending_hello);
    if (check.gate == JoinGate::wait) continue;
    const Hello hello = *c.pending_hello;
    c.pending_hello.reset();
    // Its wait was not silence (as a held joiner's): heard now, so the silence timeout counts from its admission.
    c.last_heard = now_us;
    c.state = State::awaiting_hello;  // admit() moves it on to joined, held or closing (and checks again)
    admit(id, c, hello, now_us, c.player_key, c.world_approved);
  }
}

namespace {
const std::vector<std::uint8_t>* mod_data_value(const ModDataValues& values, const std::string& mod_id,
                                                const std::string& key) {
  const auto mod = values.find(mod_id);
  if (mod == values.end()) return nullptr;
  const auto value = mod->second.find(key);
  return value == mod->second.end() ? nullptr : &value->second;
}
}  // namespace

// MOD_DATA (protocol 18, issue 250; docs/protocol.md "Mods"): a player's own values, by mod id and key. Kept per
// player (forgotten when it leaves), relayed when they change, given to joiners; the bytes are never read, but for co-op's own "trial_run" and "ngplus" of the host.
//
// The send budget never loses a value: a game marks what it sent as the server's and does not send it again, so a
// change over the budget (sends bunched by a stall, a relay hiccup or ENet resends) is kept like any other and its
// key waits until the budget lets one go (run_held_mod_data); the others then get the key's value of that moment.
// Only the count limits refuse, and a game keeps those itself (coop_mod_data.h Store::Set), so no answer is needed.
//
// Only a key whose kept value is not what the others have (mod_data_shown) waits: one set and cleared, or changed and
// changed back, before its turn has nothing left to tell and stops waiting. Waiting clears go first, so a new key goes
// out only when every shown key is a kept one: the others never hold more of a player than the limits either, and at
// most kMaxModDataHeld keys wait whatever a game sends.
void Session::on_mod_data(ConnectionId id, Connection& c, ModData& data, std::uint64_t now_us) {
  auto mod = c.mod_data.find(data.mod_id);
  if (data.value.empty()) {  // clears the key
    if (mod == c.mod_data.end() || mod->second.erase(data.key) == 0) return;
    if (mod->second.empty()) c.mod_data.erase(mod);
  } else {
    if (mod == c.mod_data.end()) {
      if (c.mod_data.size() >= kMaxModDataMods) {
        ++stats_.mod_data_refused;
        return;
      }
      mod = c.mod_data.emplace(data.mod_id, std::map<std::string, std::vector<std::uint8_t>>{}).first;
    }
    auto key = mod->second.find(data.key);
    if (key == mod->second.end()) {
      if (mod->second.size() >= kMaxModDataKeysPerMod) {
        ++stats_.mod_data_refused;
        return;
      }
      mod->second.emplace(data.key, data.value);
    } else if (key->second == data.value) {
      return;  // no change
    } else {
      key->second = data.value;
    }
  }
  if (data.mod_id == "coop" && data.key == "ngplus" && hosts_rules(id)) {  // (Navi) New Game+: the host's level moved
    log_ngplus();
    tell_boss_difficulty();
    tell_difficulty_all();
  }
  std::pair<std::string, std::string> held{data.mod_id, data.key};
  const auto waiting = std::find(c.mod_data_held.begin(), c.mod_data_held.end(), held);
  const auto* kept = mod_data_value(c.mod_data, data.mod_id, data.key);
  const auto* shown = mod_data_value(c.mod_data_shown, data.mod_id, data.key);
  if (kept == nullptr ? shown == nullptr : shown != nullptr && *kept == *shown) {  // the others have it so
    if (waiting != c.mod_data_held.end()) c.mod_data_held.erase(waiting);
    return;
  }
  if (waiting != c.mod_data_held.end()) return;  // it goes when its turn comes, with its value then
  if (!c.mod_data_held.empty() || !take_mod_data_slot(c, now_us)) {  // others already wait, or over the budget
    c.mod_data_held.push_back(std::move(held));
    ++stats_.mod_data_held;
    stats_.mod_data_held_most = std::max<std::uint64_t>(stats_.mod_data_held_most, c.mod_data_held.size());
    return;
  }
  relay_mod_data(id, c, data.mod_id, data.key);
}

// The budget: a burst of kModDataSendsPerSecond, then one each gap (a game sends at most one each gap anyway).
bool Session::take_mod_data_slot(Connection& c, std::uint64_t now_us) {
  constexpr std::uint64_t kGapUs = 1'000'000 / kModDataSendsPerSecond;
  const std::uint64_t due = std::max(c.mod_data_due_us, now_us);
  if (due - now_us > kGapUs * (kModDataSendsPerSecond - 1)) return false;
  c.mod_data_due_us = due + kGapUs;
  return true;
}

// The key's value as the server keeps it now (none: the key was cleared), with the player's number.
void Session::relay_mod_data(ConnectionId id, Connection& c, const std::string& mod_id, const std::string& key) {
  ModData out{c.number, mod_id, key, {}};
  if (const auto* value = mod_data_value(c.mod_data, mod_id, key)) {
    out.value = *value;
    c.mod_data_shown[mod_id][key] = *value;
  } else if (const auto mod = c.mod_data_shown.find(mod_id); mod != c.mod_data_shown.end()) {
    mod->second.erase(key);
    if (mod->second.empty()) c.mod_data_shown.erase(mod);
  }
  send_to_others(id, kChannelSession, out);
  ++stats_.mod_data_relayed;
}

void Session::run_held_mod_data(std::uint64_t now_us) {
  for (auto& [id, c] : connections_) {
    if (c.state != State::joined) continue;
    while (!c.mod_data_held.empty() && take_mod_data_slot(c, now_us)) {
      auto next = std::find_if(c.mod_data_held.begin(), c.mod_data_held.end(), [&kept = c.mod_data](const auto& key) {
        return mod_data_value(kept, key.first, key.second) == nullptr;  // a clear first
      });
      if (next == c.mod_data_held.end()) next = c.mod_data_held.begin();
      const auto held = *next;
      c.mod_data_held.erase(next);
      relay_mod_data(id, c, held.first, held.second);
    }
  }
}

// To the victim only, and only while PvP is on: a game with PvP off never
// gets a hit, whatever an attacker's game believes.
void Session::on_pvp_hit(ConnectionId id, Connection& c, Message& message, std::uint64_t now_us) {
  const std::uint8_t victim = std::get<PvpHit>(message).victim;
  const auto target = connection_of(victim);
  if (target && *target != id && !pvp_between(c.number, victim, now_us)) {
    if (hv_.on()) ++stats_.hv_hits_dropped;
    ++stats_.pvp_hits_dropped;
    return;
  }
  if (!target || *target == id || !set_sender(message, c.number)) {
    ++stats_.pvp_hits_dropped;
    return;
  }
  hv_.hit(victim, now_us);
  hv_.hurt(c.number, victim, now_us);
  hv_send(hv_.reveal(victim));
  hv_send(hv_.reveal(c.number));
  send(*target, kChannelOwnership, message);
  ++stats_.pvp_hits_relayed;
  ++stats_.relayed;
  hv_send(hv_.found(victim, c.number, now_us));  // hide and seek (after the hit is on its way)
}

// Native puppets phase 3: a lift goes to the one player it names, and only
// between two games that said LIFT_SHARE; the lifted player's game decides
// (the server keeps no lift state: a lift ends in the games, by LIFT_PLACE
// landed, LIFT_ANSWER freed, or the lifted game's own wait running out). A
// LIFT_ASK to a game that does not share is answered here, so the lifter's
// game lets go at once; so is one whose lifter's place is not known (no
// scene or no fresh PLAYER_SAMPLE position) or not in the lifted player's
// scene (too_far): a stray ask never takes a player's input away.
void Session::on_lift(ConnectionId id, Connection& c, Message& message,
                      std::uint64_t now_us) {
  std::uint8_t to_number = 0;
  std::uint16_t lift = 0;  // lift-model: an answer of ours names the ask's lift
  if (const auto* a = std::get_if<LiftAsk>(&message)) {
    to_number = a->lifted;
    lift = a->lift;
  } else if (const auto* b = std::get_if<LiftAnswer>(&message)) {
    to_number = b->lifter;
  } else if (const auto* p = std::get_if<LiftPlace>(&message)) {
    to_number = p->lifted;
  }
  const auto target = connection_of(to_number);
  if (!c.lift_share || !target || *target == id || !set_sender(message, c.number)) {
    ++stats_.lifts_dropped;
    return;
  }
  const auto it = connections_.find(*target);
  if (it == connections_.end() || !it->second.lift_share) {
    if (std::holds_alternative<LiftAsk>(message)) {
      LiftAnswer no;
      no.player_number = to_number;
      no.lifter = c.number;
      no.lift = lift;
      no.refusal = LiftRefusal::not_sharing;
      send(id, kChannelOwnership, no);
      ++stats_.lifts_not_sharing;
      return;
    }
    ++stats_.lifts_dropped;
    return;
  }
  if (std::holds_alternative<LiftAsk>(message) && !place_known_near(c, it->second.scene, now_us)) {
    LiftAnswer no;
    no.player_number = to_number;
    no.lifter = c.number;
    no.lift = lift;
    no.refusal = LiftRefusal::too_far;
    send(id, kChannelOwnership, no);
    ++stats_.lifts_unplaced;
    return;
  }
  // Owner rule (2026-12-14, build-carry-any-age-0144; young-only before): every age lifts every age. Only a lifted
  // player whose samples carried no age yet is never asked (not_young: 'age not read'), and gets no place.
  if (!it->second.age.has_value() && !std::holds_alternative<LiftAnswer>(message)) {
    if (std::holds_alternative<LiftAsk>(message)) {
      LiftAnswer no;
      no.player_number = to_number;
      no.lifter = c.number;
      no.lift = lift;
      no.refusal = LiftRefusal::not_young;
      send(id, kChannelOwnership, no);
    }
    ++stats_.lifts_not_young;
    return;
  }
  send(*target, channel_of(message), message);
  ++stats_.lifts_relayed;
  ++stats_.relayed;
  // lift-model-b (third games): a lift's places and its end (an answer) also go to every other sharing game in
  // the sender's scene (either era), so a third game can show the carry with the game's own hold
  // (CoopLiftPlayer::Watcher). An ask stays the named player's only: it takes nothing on a third game.
  if (std::holds_alternative<LiftAsk>(message)) return;
  for (auto& [other, o] : connections_) {
    if (other == id || other == *target || o.state != State::joined || !o.lift_share ||
        !same_place(o.scene, c.scene)) {
      continue;
    }
    send(other, channel_of(message), message);
    ++stats_.lifts_watched;
  }
}

namespace {
// PvP on real bodies: at most this many strikes a second from one attacker
// (docs/native-puppets.md 5.6), and a strike waits this long for its result.
constexpr std::size_t kPvpStrikesPerSecond = 10;
constexpr std::uint64_t kPvpSecondUs = 1'000'000;
constexpr std::uint64_t kPvpPendingUs = 3'000'000;
constexpr std::size_t kMaxPvpPending = 64;
}  // namespace

// A strike goes to its victim only, while PvP is on, between two PVP_NATIVE
// games in one scene, from an attacker whose place is fresh there and whose
// shot or blast is its own. The victim's game decides; the server only keeps
// what is in flight, so a result answers one real strike once.
void Session::on_pvp_strike(ConnectionId id, Connection& c, Message& message,
                            std::uint64_t now_us) {
  const auto target = connection_of(std::get<PvpStrike>(message).victim);
  const auto it = target ? connections_.find(*target) : connections_.end();
  if (it != connections_.end() && *target != id && hv_.on() && !hv_.hit_allowed(c.number, it->second.number, now_us)) {
    ++stats_.hv_hits_dropped;
    ++stats_.pvp_strikes_dropped;
    return;
  }
  if (!pvp_between(c.number, std::get<PvpStrike>(message).victim, now_us) || !c.pvp_native || it == connections_.end() ||
      *target == id ||
      !it->second.pvp_native || it->second.scene.empty() ||
      !place_known_near(c, it->second.scene, now_us) || !set_sender(message, c.number)) {
    ++stats_.pvp_strikes_dropped;
    return;
  }
  const auto& m = std::get<PvpStrike>(message);
  const bool thrown = m.source == PvpSource::shot || m.source == PvpSource::blast;
  if (thrown && m.object.maker != c.number) {
    ++stats_.pvp_strikes_dropped;
    return;
  }
  auto& times = c.pvp_strike_times;
  while (!times.empty() && now_us - times.front() >= kPvpSecondUs) times.pop_front();
  if (times.size() >= kPvpStrikesPerSecond) {
    ++stats_.pvp_strikes_flood;
    return;
  }
  times.push_back(now_us);
  auto& pending = it->second.pvp_pending;
  while (!pending.empty() &&
         (now_us - pending.front().at_us >= kPvpPendingUs || pending.size() >= kMaxPvpPending)) {
    pending.pop_front();
  }
  pending.push_back({c.number, m.seq, now_us});
  hv_send(hv_.reveal(c.number));
  hv_send(hv_.reveal(it->second.number));
  send(*target, kChannelOwnership, message);
  ++stats_.pvp_strikes_relayed;
  ++stats_.relayed;
}

namespace {
// anim-sync-all P3: at most this many horse hits a second from one hitter, and a PLAYER_RIDE older than this is no
// horse out (the rider's game sends one at least every 150 ms while she is out; CoopRide::Rides::kStaleUs).
constexpr std::size_t kHorseHitsPerSecond = 10;
constexpr std::uint64_t kHorseRideFreshUs = 1'000'000;
}  // namespace

// A horse hit goes to the horse's player only, in the hitter's scene, while that player's PLAYER_RIDE is fresh
// (its horse is out). A ridden horse can throw its rider, so a hit on one passes only while PvP is on (Q1); a free
// horse always. The owner's game decides what the hit does.
void Session::on_horse_hit(ConnectionId id, Connection& c, Message& message, std::uint64_t now_us) {
  const auto target = connection_of(std::get<HorseHit>(message).owner);
  const auto it = target ? connections_.find(*target) : connections_.end();
  const bool out = it != connections_.end() && it->second.ride_us != 0 &&
                   now_us - it->second.ride_us < kHorseRideFreshUs &&
                   (it->second.ride_flags & (kRideRiding | kRideFree)) != 0;
  const bool ridden = out && (it->second.ride_flags & kRideRiding) != 0;
  if (!out || *target == id || c.scene.empty() || it->second.scene != c.scene || (ridden && !pvp_between(c.number, it->second.number, now_us)) ||
      !set_sender(message, c.number)) {
    ++stats_.horse_hits_dropped;
    return;
  }
  auto& times = c.horse_hit_times;
  while (!times.empty() && now_us - times.front() >= kPvpSecondUs) times.pop_front();
  if (times.size() >= kHorseHitsPerSecond) {
    ++stats_.horse_hits_flood;
    return;
  }
  times.push_back(now_us);
  send(*target, kChannelOwnership, message);
  ++stats_.horse_hits_relayed;
  ++stats_.relayed;
}

// Only the victim a strike in flight named answers it, once, to its scene.
void Session::on_pvp_result(ConnectionId id, Connection& c, Message& message,
                            std::uint64_t now_us) {
  const auto& m = std::get<PvpResult>(message);
  auto& pending = c.pvp_pending;
  const auto match = std::find_if(pending.begin(), pending.end(), [&](const Connection::PvpPending& p) {
    return p.attacker == m.attacker && p.seq == m.seq && now_us - p.at_us < kPvpPendingUs;
  });
  if (match == pending.end() || c.scene.empty() || !set_sender(message, c.number)) {
    ++stats_.pvp_results_dropped;
    return;
  }
  pending.erase(match);
  const bool landed = m.outcome == PvpOutcome::taken || m.outcome == PvpOutcome::guard_broken;
  if (landed) hv_.hurt(m.attacker, c.number, now_us);
  const std::uint8_t attacker = m.attacker;
  send_to_place(c.scene, id, kChannelOwnership, message);  // the attacker may be in the other era's scene
  ++stats_.pvp_results_relayed;
  ++stats_.relayed;
  if (landed) hv_send(hv_.found(c.number, attacker, now_us));  // hide and seek: the hider was struck
}

// The host changes down but not out for everyone, as PVP_MODE.
void Session::on_dbno_mode(ConnectionId id, Connection& c, const DbnoMode& m) {
  if (!hosts_rules(id)) {
    ++stats_.dbno_mode_refused;
    send(id, kChannelSession, dbno_);
    return;
  }
  DbnoMode want = m;
  want.set_by = dbno_.set_by;
  if (want == dbno_) {
    send(id, kChannelSession, dbno_);
    return;
  }
  dbno_ = m;
  dbno_.set_by = c.number;
  send(id, kChannelSession, dbno_);
  send_to_others(id, kChannelSession, dbno_);
  log(std::string("down but not out ") + (dbno_.on ? "on" : "off") + " (bleed " +
      std::to_string(dbno_.bleed_s) + " s, hold " + std::to_string(dbno_.revive_tenths) +
      " tenths, " + std::to_string(dbno_.revive_life) + " quarter hearts, boss grow " +
      std::to_string(dbno_.boss_grow) + " %) by player " +
      std::to_string(c.number));
}

// To the downed player only, and only while the mode is on: that game
// counts the hold and decides. design-trial-seats-0145 S3: a split-screen
// seat has no transport of its own, so its game's connection gets it, the
// target kept (as WHISPER); a seat of the sender's own game is never a
// message (that game counts it itself).
void Session::on_dbno_revive(ConnectionId id, Connection& c, Message& message) {
  const std::uint8_t target = std::get<DbnoRevive>(message).target;
  const auto to = dbno_.on ? connection_of(target) : std::nullopt;
  if (!to || *to == id || same_game(id, *to) || !set_sender(message, c.number)) {
    ++stats_.dbno_revives_dropped;
    return;
  }
  send(connections_.at(*to).parent.value_or(*to), kChannelOwnership, message);
  ++stats_.dbno_revives_relayed;
  ++stats_.relayed;
}

// One heart container per boss, for everyone (boss-cutscenes): the first
// claim the server gets wins, whoever sent it and whatever came after. The
// winner's answer goes to everyone, the claimer too, at once (a winner who
// leaves right after takes nothing from the others); a later claim of the
// same boss, from the loser of a race or a game that comes back, gets the
// same answer for itself alone. Games raise their maximum to max_life and
// never lower it, so two answers never give two hearts.
void Session::on_boss_heart(ConnectionId id, Connection& c, const BossHeart& m) {
  if (m.given) {
    ++stats_.boss_hearts_refused;
    return;
  }
  const auto [it, first] = boss_hearts_.try_emplace(m.boss, BossHeart{c.number, m.boss, true, m.max_life});
  if (!first) {
    ++stats_.boss_hearts_late;
    send(id, kChannelSession, it->second);
    return;
  }
  ++stats_.boss_hearts_given;
  send(id, kChannelSession, it->second);
  send_to_others(id, kChannelSession, it->second);
  log("boss " + std::to_string(m.boss) + "'s heart container taken by player " + std::to_string(c.number) +
      ": everyone's maximum life " + std::to_string(m.max_life));
}

// To the named player only. The codec has made sure the player field is 0
// and the other player is 1 to 4.
void Session::on_join_partner(ConnectionId id, Connection& c, JoinPartner& j) {
  if (j.other_player == c.number) {  // set_sender refuses it too
    ++stats_.join_dropped;
    return;
  }
  auto target = connection_of(j.other_player);
  if (!target) {
    if (j.kind != JoinKind::request) {  // an answer to someone who left
      ++stats_.join_dropped;
      return;
    }
    JoinPartner answer;
    answer.player_number = j.other_player;
    answer.other_player = c.number;
    answer.request_id = j.request_id;
    answer.kind = JoinKind::refuse;
    answer.reason = JoinRefuseReason::not_there;
    send(id, kChannelSession, answer);
    ++stats_.join_not_there;
    return;
  }
  Message m = std::move(j);
  set_sender(m, c.number);
  send(*target, kChannelSession, m);
  ++stats_.join_relayed;
  ++stats_.relayed;
}

// To the host only, the host itself included: a host's own FLAG_SET comes
// back to it, so its build answers every FLAG_SET the same way.
void Session::on_flag_set(ConnectionId id, Connection& c, Message& message, std::uint64_t received_us) {
  // Report 138 (4), design-reset-fence-seq-0144: a guest's change to a flag a host save load set, made before that
  // guest's game had the load (its old value), is refused, so the save's value stands. "Made before" is exact: the
  // guest's game sends the load number back (FLAG_LOAD) in the frame that applied the FLAG_RESET, before that frame's
  // FLAG_SET, on the same ordered channel (one that waited over its sender's rate waits in order too), so every entry
  // that comes while the key's load number is above the game's ack was made from the game before the load. One made
  // after it is the guest's own, kept at once. reset_fence_us only bounds the wait for an ack that never comes
  // (counted: reset_fence_timed_out). Never the host's own game (its seats included): its changes come after its own
  // load, so they are the save's game going on.
  const bool from_host_game = host_ && same_game(id, *host_);
  const auto parent = c.parent ? connections_.find(*c.parent) : connections_.end();
  const Connection& game = parent != connections_.end() ? parent->second : c;
  const std::uint32_t acked = game.load_acked;
  // Phase 2: a load made before this game joined is only acked after its snapshot: the bound starts at the join.
  const std::uint64_t fence_from_us = game.joined_us;
  if (!from_host_game && acked < load_seq_ && !reset_fence_.empty()) {
    auto& entries = std::get<FlagSet>(message).flags;
    const std::size_t before = entries.size();
    // Each refused entry is answered with the group's value (the table's, which a host FLAG_STATE after the reset
    // may have changed; else the reset's), as a plain FLAG_STATE to the sender only: its watcher writes it back and
    // drops the change from its pending list. Unanswered, the sender's game kept its value and the games stayed
    // apart until the host next changed that flag. A change the sender's game still holds (a one-way flag it keeps,
    // a room setting it again) comes back and goes through once the fence is over.
    std::vector<FlagEntry> answer;
    std::size_t timed_out = 0;
    std::erase_if(entries, [&](const FlagEntry& e) {
      if (is_count_change(e.kind)) return false;
      const auto it = reset_fence_.find(e.key);
      if (it == reset_fence_.end() || it->second.value == e.value || it->second.load <= acked) return false;
      if (received_us >= std::max(it->second.at_us, fence_from_us) + config_.reset_fence_us) {
        ++timed_out;  // no ack within the bound: a lost one (an order break somewhere); the change goes on
        return false;
      }
      const auto kept = flags_.find(e.key);
      answer.push_back(kept != flags_.end() ? kept->second : FlagEntry{e.key, e.kind, it->second.value});
      return true;
    });
    if (timed_out != 0) {
      stats_.reset_fence_timed_out += timed_out;
      if (reset_fence_timeout_logged_.insert(c.number).second) {
        log("player " + std::to_string(c.number) + ": no FLAG_LOAD for the host's save load (load " +
            std::to_string(load_seq_) + ", acked " + std::to_string(acked) + ") within " +
            std::to_string(config_.reset_fence_us / 1000) + " ms: " + std::to_string(timed_out) +
            " flag change(s) let through unfenced (reset_fence_timed_out)");
      }
    }
    if (!answer.empty()) {
      stats_.reset_fenced += answer.size();
      stats_.reset_fence_answered += answer.size();
      send(id, kChannelProgress, FlagState{connections_.at(*host_).number, std::move(answer)});
      // Once per player and reset: a change its game holds comes back every round trip until the fence is over.
      if (reset_fence_logged_.insert(c.number).second) {
        log("player " + std::to_string(c.number) + ": " + std::to_string(before - entries.size()) +
            " flag change(s) refused just after the host's save load (made before its game had the reset: no "
            "FLAG_LOAD yet; report 138), answered with the group's value");
      }
    }
    if (entries.empty()) return;
  }
  set_sender(message, c.number);
  send(*host_, kChannelProgress, message);
  ++stats_.flag_relayed;
  ++stats_.relayed;
  // Who asked, for everyone else (docs/protocol.md, "Who did it"): sent
  // before the host's answer, on the same channel, so it comes first.
  std::vector<std::uint8_t> bytes;
  if (encode(Message{FlagOrigin{c.number, std::get<FlagSet>(message).flags}}, bytes) != Error::none) return;
  for (const auto& [id, other] : connections_) {
    if (other.number != c.number && id != *host_ && other.state == State::joined) {
      actions_.push_back(SendAction{id, kChannelProgress, bytes});
      ++stats_.origins_sent;
    }
  }
}

void Session::on_flag_state(ConnectionId id, Connection& c, Message& message, std::uint64_t now_us) {
  if (id != host_) {
    ++stats_.flag_refused;
    return;
  }
  // FLAG_RESET (the host's save load) is kept the same way: each value
  // replaces the table's, 0s included.
  auto* reset = std::get_if<FlagReset>(&message);
  if (reset && reset->load != 0) {  // design-reset-fence-seq-0144: the server gives the load number, never a game
    ++stats_.flag_refused;
    return;
  }
  const auto& flags = reset ? reset->flags : std::get<FlagState>(message).flags;
  for (const FlagEntry& e : flags) keep_flag(e);
  if (reset) {
    // One load number a message: each part of a long reset its own, so a guest's ack names the parts it applied.
    reset->load = ++load_seq_;
    c.load_acked = load_seq_;  // the host's game made it (a host that becomes a guest later is not fenced by it)
    ++c.resets_in;
    host_table_in_ = true;     // (a table asked for before the save was in goes out as FLAG_RESET)
    on_host_reset(flags, reset->load, now_us);
  }
  set_sender(message, c.number);
  send_to_others(id, kChannelProgress, message);
  ++stats_.flag_relayed;
  ++stats_.relayed;
}

// The host's save (docs/protocol.md, "Save transfer"). SAVE_ASK goes to the
// host only; SAVE_PART comes from the host only and goes to the player it
// names, or to every other player.
void Session::on_save(ConnectionId id, Connection& c, Message& message, std::uint64_t now_us) {
  if (std::holds_alternative<SaveAsk>(message)) {
    if (!host_ || id == *host_) {
      ++stats_.save_refused;
      return;
    }
    set_sender(message, c.number);
    send(*host_, kChannelSession, message);
    ++stats_.save_asks;
    ++stats_.relayed;
    return;
  }
  if (id != host_) {
    // A save this guest offered and the host's player took: to the host, each part once.
    const auto& part = std::get<SavePart>(message);
    Connection::SaveOffered* offer = offered_part(c, part, now_us);
    if (offer == nullptr) {
      ++stats_.save_refused;
      return;
    }
    if (++offer->next >= part.count) offer->open_until = 0;
    set_sender(message, c.number);
    send(*host_, kChannelSession, message);
    ++stats_.save_offer_parts;
    ++stats_.relayed;
    return;
  }
  if (std::get<SavePart>(message).reason == SaveReason::offered) {   // (a guest's reason only)
    ++stats_.save_refused;
    return;
  }
  const std::uint8_t to = std::get<SavePart>(message).to_player;
  // The host's save load sent to every guest, also a kept load (row 360: no FLAG_RESET, the group's progress in
  // that save): a rejoiner away then asks for it (resync_rejoiner).
  if (const auto& part = std::get<SavePart>(message); to == 0 && part.reason == SaveReason::host_load && part.index == 0) {
    last_host_save_us_ = now_us;
  }
  set_sender(message, c.number);
  if (to == 0) {
    send_to_others(id, kChannelSession, message);
  } else {
    const auto target = connection_of(to);
    if (!target || *target == id) {
      ++stats_.save_refused;
      return;
    }
    send(*target, kChannelSession, message);
  }
  ++stats_.save_parts;
  ++stats_.relayed;
}

// The offer of `c` this part may pass for now (design-rehost-newer-save-0153): the host took it less than
// kSaveTakeWindowUs ago, the size and CRC are the offered ones, and it is the part that comes next. Null: none.
Session::Connection::SaveOffered* Session::offered_part(Connection& c, const SavePart& part, std::uint64_t now_us) {
  if (part.reason != SaveReason::offered || !host_ || c.parent) return nullptr;
  if (part.to_player != connections_.at(*host_).number) return nullptr;
  for (Connection::SaveOffered& o : c.save_offers) {
    if (now_us < o.open_until && part.crc32 == o.crc && part.total_size == o.size && part.index == o.next) return &o;
  }
  return nullptr;
}

// SAVE_OFFER: a guest's, to the host only, at most kMaxSaveOffers a connection. SAVE_OFFER_ANSWER: the host's, to the
// guest who offered it; a take opens that guest's window.
void Session::on_save_offer(ConnectionId id, Connection& c, Message& message, std::uint64_t now_us) {
  if (const auto* offer = std::get_if<SaveOffer>(&message)) {
    const bool known = std::any_of(c.save_offers.begin(), c.save_offers.end(),
                                   [&](const Connection::SaveOffered& o) { return o.id == offer->offer_id; });
    if (!host_ || id == *host_ || c.parent || known || c.save_offers.size() >= kMaxSaveOffers) {
      ++stats_.save_refused;
      return;
    }
    Connection::SaveOffered kept;
    kept.id = offer->offer_id;
    kept.size = offer->total_size;
    kept.crc = offer->crc32;
    c.save_offers.push_back(kept);
    log("player " + std::to_string(c.number) + " offers the host its kept save of this game (" +
        std::to_string(offer->total_size) + " bytes)");
    set_sender(message, c.number);
    send(*host_, kChannelSession, message);
    ++stats_.save_offers;
    ++stats_.relayed;
    return;
  }
  const auto& answer = std::get<SaveOfferAnswer>(message);
  const auto target = connection_of(answer.to_player);
  Connection* from = host_ == id && target && *target != id ? &connections_.at(*target) : nullptr;
  Connection::SaveOffered* offer = nullptr;
  if (from != nullptr) {
    for (Connection::SaveOffered& o : from->save_offers) {
      if (o.id == answer.offer_id) offer = &o;
    }
  }
  const bool take = answer.answer == SaveAnswer::take;
  if (offer == nullptr || (take && offer->takes >= kMaxSaveTakes)) {
    ++stats_.save_refused;
    return;
  }
  offer->open_until = take ? now_us + kSaveTakeWindowUs : 0;
  offer->next = 0;
  if (take) ++offer->takes;
  log("the host " + std::string(take ? "takes" : "does not take") + " the save player " +
      std::to_string(answer.to_player) + " offers");
  send(*target, kChannelSession, message);
  ++stats_.save_offer_answers;
  ++stats_.relayed;
}

// design-reset-fence-seq-0144: a guest game's FLAG_LOAD, the highest load number its game has applied. Another room's
// (a game still on a session this server had before) or a number not given yet is refused and counted.
void Session::on_flag_load(Connection& c, const FlagLoad& load) {
  Connection* game = &c;
  if (c.parent) {
    const auto it = connections_.find(*c.parent);
    if (it == connections_.end()) return;
    game = &it->second;
  }
  if (load.room != room_id_ || load.load > load_seq_) {
    ++stats_.load_ack_refused;
    return;
  }
  game->load_acked = std::max(game->load_acked, load.load);
  ++stats_.load_acks;
}

void Session::on_host_reset(const std::vector<FlagEntry>& flags, std::uint32_t load, std::uint64_t now_us) {
  ++stats_.host_resets;
  last_host_load_us_ = now_us;   // (a rejoiner away since then is given it: resync_rejoiner)
  last_boss_alive_.reset();      // (the BOSS_ALIVE of this load comes after it)
  reset_fence_logged_.clear();
  reset_fence_timeout_logged_.clear();
  if (config_.reset_fence_us != 0) {
    for (const FlagEntry& e : flags) reset_fence_[e.key] = ResetFence{load, e.value, now_us};
  }
  // Owners of session-wide kept state add their clear here (docs/flags.md, "Saves").
  world_.forget_kept();  // locked doors' kept breaks (docs/dungeon.md, "Locked doors")
  dead_.clear();         // kills-late: the save's enemies are alive again
  scene_relays_.clear();  // a switch hit before the load is not sent to a player coming in after it
  // Bosses beaten after the save the host loaded are alive again, their heart containers back in the
  // game: an old claim would answer the refight's pickup from the fight before (player report #52).
  if (!boss_hearts_.empty()) {
    log("the host loaded a save: " + std::to_string(boss_hearts_.size()) +
        " boss heart container claim(s) forgotten (those bosses fight again)");
  }
  boss_hearts_.clear();
  boss_beaten_.clear();  // G2: as the claims, those bosses are alive again in the save
  ledger_forget();       // bsc-scenes-ledger: as the deaths, those fights are new again
}

// fix-rejoin-stale-save-0143: a game back in with its rejoin token after the host loaded a save while it was away.
// Its join was a stay (its game plays on, coop_auto_rejoin.h AfterJoined), so it asks for no save, and the load's
// FLAG_RESET, BOSS_ALIVE and save went to the players in then. It is given what they got, from the host as theirs
// came: the table (the host's save load as it is now) as FLAG_RESET, after the snapshot on the same channel (its
// game drops the bosses, locked doors and key counts kept since that save, as theirs did), the load's BOSS_ALIVE,
// and a SAVE_ASK in its name, as Resync from host asks: the save waits for its title, where the next load is the
// host's. Not in race mode (each game its own save), not to the host, not without a load since it was last heard.
// Round 2: the BOSS_ALIVE has the bosses the group beat since that load (boss_beaten_, told right after) as beaten:
// the players in then took those deaths after it, so no rewind. A kept load (row 360: no FLAG_RESET, only the
// host's save to every guest) is made up by the SAVE_ASK alone: the table is the group's anyway.
void Session::resync_rejoiner(ConnectionId id, Connection& c, std::uint64_t away_since, std::uint32_t acked) {
  if (race_ || !host_ || *host_ == id || c.parent) return;
  const auto missed = [&](std::uint64_t at) { return at != 0 && at + kLoadMissedMarginUs >= away_since; };
  const bool reset = missed(last_host_load_us_);
  if (!reset && !missed(last_host_save_us_)) return;
  ++stats_.rejoin_load_resyncs;
  if (!reset) {
    send(*host_, kChannelSession, SaveAsk{c.number});
    ++stats_.save_asks;
    log("player " + std::to_string(c.number) + " rejoins after the host loaded a save behind the group (kept): the "
        "host's save asked for it");
    return;
  }
  const std::uint8_t host = connections_.at(*host_).number;
  // Its game said it has that load: only what came after the FLAG_RESET may be lost (the BOSS_ALIVE, the save).
  const bool has_reset = acked >= load_seq_;
  std::vector<FlagEntry> table;
  if (!has_reset) {
    c.load_resent = true;
    table.reserve(flags_.size());
    for (const auto& entry : flags_) table.push_back(entry.second);
  }
  for (std::size_t at = 0; at < table.size(); at += kMaxFlagEntries) {
    const auto end = table.begin() + static_cast<std::ptrdiff_t>(std::min(table.size(), at + kMaxFlagEntries));
    // The same number, no new one (no other game is fenced by it); its game acks it as it acks the join's.
    send(id, kChannelProgress, FlagReset{host, {table.begin() + static_cast<std::ptrdiff_t>(at), end}, load_seq_});
  }
  if (last_boss_alive_) {
    BossAlive alive = *last_boss_alive_;
    for (const auto& [key, beaten] : boss_beaten_) {
      if (key.first < 16) alive.alive = static_cast<std::uint16_t>(alive.alive & ~(1u << key.first));
    }
    send(id, kChannelProgress, alive);
  }
  send(*host_, kChannelSession, SaveAsk{c.number});
  ++stats_.save_asks;
  log("player " + std::to_string(c.number) + " rejoins after the host loaded a save: given that load (" +
      (has_reset ? std::string("its game has the FLAG_RESET") : std::to_string(table.size()) + " flags as FLAG_RESET") +
      (last_boss_alive_ ? ", BOSS_ALIVE" : "") + ") and the host's save asked for it");
}

// A host's table, merged in part by part. A flag the server lacks is kept and
// sent to everyone else as FLAG_STATE. On a clash the server's value wins (it
// is what every other player already has, and it may hold progress made
// while this player was away): the host is sent it as FLAG_STATE, which it
// applies like any other.
void Session::on_flag_snapshot(ConnectionId id, Connection& c, const FlagSnapshot& part) {
  if (id != host_) {
    ++stats_.flag_refused;
    return;
  }
  ++stats_.snapshot_parts;
  FlagState added{c.number, {}};
  FlagState kept{c.number, {}};
  for (const FlagEntry& e : part.flags) {
    auto it = flags_.find(e.key);
    if (it == flags_.end()) {
      // Sent on even past max_flags, as a FLAG_STATE past it would be.
      keep_flag(e);
      added.flags.push_back(e);
    } else if (!(it->second == e)) {
      ++stats_.flag_clashes;
      kept.flags.push_back(it->second);
    }
  }
  if (!added.flags.empty()) send_to_others(id, kChannelProgress, added);
  if (!kept.flags.empty()) send(id, kChannelProgress, kept);
  if (part.part + 1 == part.part_count) host_table_in_ = true;
}

void Session::send_room(ConnectionId id) {
  if (!connections_.at(id).parent) send(id, kChannelProgress, FlagLoad{room_id_, load_seq_});
  send_snapshot(id);
}

// fix-owed-counts-next-group-0152 (docs/protocol.md, "Counts"): the room outlives an emptied session, so that a group
// dropped all at once finds its owed count changes still good. The next group on the same server must not get them: the
// first host's game id tells the two apart. No id (an older host, or none in time): the room is kept.
void Session::judge_game(const std::string& game) {
  if (std::exchange(game_wait_, false)) {
    if (!game.empty() && game != last_game_) new_room();
    if (game.empty()) last_game_.clear();
    for (auto& [id, c] : connections_) {
      if (std::exchange(c.room_wait, false)) send_room(id);
    }
  }
  if (!game.empty()) last_game_ = game;
}

// Everything numbered by the room goes with it, as one: a load number, a fence or a settled change of the last group
// means nothing to this one.
void Session::new_room() {
  const std::uint32_t old = room_id_;
  while (room_id_ == old || room_id_ == 0) room_id_ = protocol::os_random_u32();
  load_seq_ = 0;
  reset_fence_.clear();
  reset_fence_logged_.clear();
  reset_fence_timeout_logged_.clear();
  count_seen_.clear();
  count_order_.clear();
  for (auto& [id, c] : connections_) {
    c.load_acked = 0;
    c.missing_acked = 0;
    // The host heard of the old room at its join; the guests hear of the new one after this (judge_game).
    if (host_ == id) send(id, kChannelProgress, FlagLoad{room_id_, load_seq_});
  }
  // Dropped players too: their old number would say they have a host load of this room they missed (resync_rejoiner).
  for (Departed& d : departed_) d.load_acked = 0;
  log("another game than the last session's: a new room, nothing owed to the last one is taken");
}

void Session::set_host(std::optional<ConnectionId> id) {
  host_ = id;
  host_table_in_ = false;
}

// design-progress-loss-0152 phase 3 (docs/protocol.md, "Counts"): a count change is added once, whatever drops on the way.
Session::CountSeen& Session::count_seen(std::uint64_t stream, const FlagKey& key) {
  const auto [it, fresh] = count_seen_.try_emplace({stream, key});
  if (fresh) {
    count_order_.push_back(it->first);
    if (count_order_.size() > kMaxCountStreams) {
      count_seen_.erase(count_order_.front());
      count_order_.pop_front();
    }
  }
  return it->second;
}

FlagEntry Session::count_total(const FlagKey& key) const {
  const auto it = flags_.find(key);
  if (it != flags_.end() && it->second.kind == FlagKind::int32) return it->second;
  return FlagEntry{key, FlagKind::count_delta, 0};
}

void Session::on_flag_delta(ConnectionId id, Connection& c, FlagDelta delta) {
  if (!host_) return;
  const FlagKey key = delta.entry.key;
  CountSeen& seen = count_seen(delta.stream, key);
  const auto answer = [&] {
    seen.settled = std::max(seen.settled, delta.seq);
    send(id, kChannelProgress, FlagDeltaAck{c.number, delta.stream, delta.seq, count_total(key)});
  };
  if (delta.seq <= seen.settled) {  // its ack was lost
    ++stats_.count_repeats;
    answer();
    return;
  }
  if (!same_game(id, *host_)) {
    // Made in the game a host save load replaced: the save's count stands (on_flag_set's fence, by the change's own
    // number, so nothing waits and nothing times out).
    const auto fence = reset_fence_.find(key);
    if (fence != reset_fence_.end() && fence->second.load > delta.load) {
      ++stats_.count_fenced;
      answer();
      return;
    }
  }
  if (id == *host_) {
    // The host's own change: made in its game as host (a total alone is sent once and was lost with a dropped
    // connection: fix-progress-loss-count-drops-0152), or as a player and never answered by the host of then. Its
    // client sends it before any total or table that has it, so it is added to the server's value here, also before
    // that host's table is in. A count the server has no value for yet comes with that table, the change in it.
    ++stats_.count_acks;
    const auto it = flags_.find(key);
    if (it != flags_.end() && it->second.kind == FlagKind::int32) {
      const std::int64_t sum = std::int64_t{static_cast<std::int32_t>(it->second.value)} +
                               static_cast<std::int32_t>(delta.entry.value);
      it->second.value = static_cast<std::uint32_t>(static_cast<std::int32_t>(
          std::clamp<std::int64_t>(sum, 0, std::numeric_limits<std::int32_t>::max())));
      answer();
      if (delta.entry.kind == FlagKind::count_back) {  // no find: the others are told before the total
        send_to_others(id, kChannelProgress, FlagOrigin{c.number, {delta.entry}});
      }
      send_to_others(id, kChannelProgress, FlagState{c.number, {it->second}});
      return;
    }
    answer();
    return;
  }
  if (!host_table_in_ || c.room_wait) {
    ++stats_.count_early;
    return;
  }
  delta.player_number = c.number;
  delta.load = connections_.at(*host_).resets_in;
  const FlagOrigin origin{c.number, {delta.entry}};
  send(*host_, kChannelProgress, delta);
  ++stats_.flag_relayed;
  ++stats_.relayed;
  if (delta.seq <= seen.told) return;  // sent again: the others know who
  seen.told = delta.seq;
  std::vector<std::uint8_t> bytes;
  if (encode(Message{origin}, bytes) != Error::none) return;
  for (const auto& [other_id, other] : connections_) {
    if (other.number != c.number && other_id != *host_ && other.state == State::joined) {
      actions_.push_back(SendAction{other_id, kChannelProgress, bytes});
      ++stats_.origins_sent;
    }
  }
}

void Session::on_flag_delta_ack(ConnectionId id, FlagDeltaAck ack) {
  if (id != host_) {
    ++stats_.flag_refused;
    return;
  }
  ++stats_.count_acks;
  CountSeen& seen = count_seen(ack.stream, ack.entry.key);
  seen.settled = std::max(seen.settled, ack.seq);
  // With its total in one step: a host gone between the two would leave a change settled that no count has.
  if (ack.entry.kind == FlagKind::int32) {
    keep_flag(ack.entry);
  } else {
    ack.entry = count_total(ack.entry.key);
  }
  const auto target = connection_of(ack.to_player);
  if (target && *target != id) send(*target, kChannelProgress, ack);
}

bool Session::keep_flag(const FlagEntry& e) {
  const FlagKey key = e.key;
  auto it = flags_.find(key);
  if (it != flags_.end()) {
    it->second = e;
    return true;
  }
  // Never more than a snapshot can carry (65535 parts), so every joiner
  // gets the whole table whatever max_flags says.
  constexpr std::size_t kSnapshotLimit = 65535 * kMaxFlagEntries;
  if (flags_.size() >= std::min(config_.max_flags, kSnapshotLimit)) {
    ++stats_.flag_table_full;
    return false;
  }
  flags_.emplace(key, e);
  return true;
}

void Session::send_snapshot(ConnectionId to) {
  std::vector<FlagEntry> table;
  table.reserve(flags_.size());
  for (const auto& entry : flags_) table.push_back(entry.second);
  // Cannot fail: keep_flag holds the table to 65535 parts.
  auto parts = split_snapshot(table);
  if (!parts) return;
  for (const FlagSnapshot& p : *parts) send(to, kChannelProgress, p);
}

// ---------------------------------------------------------------- objects
// docs/objects.md "Enemies" and docs/protocol.md "Objects". The first game to
// list a placed object owns it; only the owner of the current epoch is
// relayed, to the players in the object's scene; DAMAGE goes to the owner
// alone. An object changes owner (epoch + 1, the state first, then the news)
// when its owner lets go of it, cannot play, or another player is the one
// near it; a fight keeps it where it is. Projectiles stay with their maker
// and go when it lets go of them.

namespace {

// Bits of PLAYER_STATUS that keep a player from being given an object.
constexpr std::uint8_t kBusy = status::loading | status::paused | status::dead;

// Heroes vs Villains: a take's reach (4 m, for lag), and how long a BOSS_ROOM holds (in_room is resent every 2 s).
constexpr double kHvReachM = 4.0;
constexpr double kHvRaiseReachM = 8.0;  // a raise's place from the asker (the games look 6 m around, 1.5 m beside)
constexpr std::uint64_t kBossRoomFreshUs = 5'000'000;

constexpr std::uint8_t kFighting = object_presence::in_fight | object_presence::targeting;

double metres(const Vec3& a, const Vec3& b) {
  double sum = 0;
  for (std::size_t i = 0; i < 3; ++i) {
    const double d = static_cast<double>(a[i]) - static_cast<double>(b[i]);
    sum += d * d;
  }
  return std::sqrt(sum);
}

// A time that is never 0, for fields where 0 means "not set".
std::uint64_t stamp(std::uint64_t now_us) { return std::max<std::uint64_t>(now_us, 1); }

}  // namespace

// Not to be given an object now: loading, paused, dead, or downed (down but
// not out: an enemy chases only its owner's Link, so it goes to one still up).
bool Session::busy(const Connection& c) {
  return (c.status & kBusy) != 0 || c.dbno != DbnoState::up;
}

void Session::on_status(Connection& c, std::uint8_t flags, std::uint64_t now_us) {
  auto since = [&](std::uint8_t bit, std::uint64_t& when) {
    if (!(flags & bit)) {
      when = 0;
    } else if (when == 0) {
      when = stamp(now_us);
    }
  };
  since(status::paused, c.paused_since);
  since(status::dead, c.dead_since);
  since(status::in_cutscene, c.cutscene_since);
  // fix-trial-down-adult-0152 (owner 12-20: player two downed, made adult by the Trial's Adult Link pick, saw no
  // enemies after): the pick reloads the arena it is in. The game forgot its copies with the load, but its scene name
  // never changed, so set_scene's replay never came and the decider's live wave stayed unseen there for good.
  const bool loading = (flags & status::loading) != 0;
  if (loading && !c.loading_seen) {
    c.loading_seen = true;
    c.load_scene = c.scene;
  } else if (!loading && c.loading_seen) {
    // Judged at the first scene its game names after the load (set_scene): this status is sent just before the
    // first sample of a new scene, so the scene the server holds here is still the one the load began in.
    c.loading_seen = false;
    c.reload_pending = true;
  }
  c.status = flags;
  hv_.status(c.number, flags, now_us);
}

// PLAYER_SAMPLE and OBJECT_PRESENT each say the scene, from different threads
// of the game, and cross at a scene change. A stream that changes its scene
// is believed at once; one that only repeats what it said before, while the
// other has moved on, is late and is not.
bool Session::stale_scene(std::string& said, const Connection& c, const std::string& scene) {
  const bool repeat = scene == said;
  said = scene;
  if (!repeat || scene == c.scene) return false;
  ++stats_.stale_scenes;
  return true;
}

bool Session::set_scene(ConnectionId id, Connection& c, const std::string& scene,
                        std::uint64_t now_us) {
  if (c.reload_pending) {  // fix-trial-down-adult-0152: the first scene named after a load (on_status)
    c.reload_pending = false;
    if (scene == c.scene && scene == c.load_scene && !scene.empty() && !c.replay_due) {
      c.replay_due = true;  // at its next OBJECT_PRESENT (the copies it already has are known there: never made twice)
      ++stats_.same_scene_reloads;
      log("player " + std::to_string(c.number) + " loaded " + scene +
          " again (no scene change): its spawns are sent again at its next list");
      // fix-trial-props-host-reload-0152: the host's own chests and pots of the run went with that load (drop_presence);
      // before the replay, which would give a new host the ones it took over a second time.
      if (host_ == id) {
        std::vector<ObjectId> props;
        for (const auto& [oid, o] : objects_) {
          if (o.scene == scene && !o.removed && prop_keeper(o)) props.push_back(oid);
        }
        for (const ObjectId& oid : props) {
          c.present.erase(oid);
          drop_presence(id, c.number, oid, now_us);
        }
      }
      tell_scene_enemies(id, c);
    }
    c.load_scene.clear();
  }
  if (c.scene == scene) return true;
  const std::set<ObjectId> present = std::exchange(c.present, {});
  const std::string left = std::exchange(c.scene, scene);
  // The player's own stream moved it: the newest scene it named (a scene relay may have named it first), and the one
  // its samples left before it.
  c.named_scene = scene;
  c.named_before = left;
  hv_.place(c.number, scene);
  c.position.reset();  // the old scene's place means nothing here
  c.active_place.reset();
  c.active_at = now_us;
  // A load straight into a boss room (a warp, a teleport, a move in from another scene) sends BOSS_ROOM on the
  // reliable channel before the first PLAYER_SAMPLE of the new scene: a room in the scene entered is kept, else
  // that player was not counted for the fight (issue 402).
  if (c.boss_room_of != scene) c.boss_room.reset();
  judge_enhance_asks(id, c);
  tell_boss_difficulty();
  c.replay_due = true;
  c.owners_told_at = now_us;
  // fix-placed-announce-burst-0151: its game names the new scene's placed enemies as it loads: a whole burst again.
  c.placed_announce_rate = {};
  c.placed_visit.clear();
  drop_all_objects(id, c.number, present, now_us);
  // Its game unloads the scene and loads it anew if it comes back, so on
  // return it is no witness: while another player stays there the kill
  // holds, and its fresh enemy is told dead like a newcomer's (lane run
  // NEXT2-70: an Octorok alive again only for the player who came back).
  // Once nobody is left, forget_empty_dead drops the kills.
  if (auto ds = dead_.find(left); ds != dead_.end()) {
    for (auto& [oid, d] : ds->second) d.witnesses.erase(id);
  }
  forget_empty_grass(left);
  forget_empty_world(left);
  forget_empty_dead(left);
  forget_empty_enemies(left);
  if (!fix_scene_enemies(scene)) tell_scene_enemies(id, c);
  // What was broken and moved here before this player came (docs/world.md).
  for (const Message& m : world_.replay(scene)) {
    send(id, kChannelSession, m);
    ++stats_.world_replayed;
  }
  // The grass the others cut here before this player came.
  if (auto it = grass_.find(scene); it != grass_.end()) {
    for (const GrassCut& cut : it->second) {
      send(id, kChannelSession, cut);
      ++stats_.grass_replayed;
    }
  }
  // The switches and gimmicks the others set off here while this game was still loading the scene.
  replay_scene_relays(id, scene, now_us);
  // fix-regress-hookshot-0144: world changes held for another scene than this one will never be judged.
  if (!c.world_held.empty() && c.world_held_scene != scene) {
    drop_world_held(c, "its samples reached another scene", now_us);
  }
  // build-sync-net-lanes-0144 P1: their Navi went only to their place (place_only); here, the newest of each one
  // already in this place, so this game shows her look at once, not after the next change or half second.
  for (const auto& [oid, o] : connections_) {
    if (same_game(oid, id) || o.state != State::joined || !o.navi_state || !same_place(o.scene, scene)) continue;
    send(id, kChannelPlayerSamples, *o.navi_state);
    ++stats_.navi_replayed;
  }
  return true;
}

bool Session::name_scene(Connection& c, const std::string& scene) {
  if (scene.empty()) return false;
  if (scene == c.named_scene) return true;
  // The scene its own samples place it in is never late (as before this fix): a reliable relay held up past two scene
  // loads names a scene older than named_before and is taken as the newest, and must not shut out the scene it is in.
  if (scene == c.scene) return true;
  if (scene == c.named_before) return false;  // late, from the scene it left
  c.named_before = std::exchange(c.named_scene, scene);  // a scene it has not named yet: newer than its samples
  return true;
}

bool Session::arrival_scene_ok(Connection& c, const Message& message) {
  if (const auto* e = std::get_if<DungeonEvent>(&message)) return name_scene(c, e->scene);
  if (const auto* s = std::get_if<SwitchState>(&message)) return name_scene(c, s->scene);
  if (const auto* r = std::get_if<StoryRuns>(&message)) return name_scene(c, r->scene);
  if (const auto* p = std::get_if<PlatformClock>(&message)) return name_scene(c, p->scene);
  if (const auto* k = std::get_if<PlatformCounter>(&message)) return name_scene(c, k->scene);
  return true;
}

void Session::relay_to_scene(const std::string& scene, ConnectionId from, std::uint8_t channel, const Message& m,
                             std::uint64_t now_us) {
  if (race_held(m)) return;
  std::vector<std::uint8_t> bytes;
  if (encode(m, bytes) != Error::none) return;
  SceneRelay kept{scene, from, channel, {}, now_us, {}};
  for (const auto& [id, c] : connections_) {
    if (same_game(id, from) || c.state != State::joined || c.scene != scene) continue;
    actions_.push_back(SendAction{id, channel, bytes});
    kept.had.push_back(id);
  }
  if (config_.scene_relay_late_us == 0 || config_.scene_relay_kept_max == 0) return;
  kept.bytes = std::move(bytes);
  scene_relays_.push_back(std::move(kept));
  while (scene_relays_.size() > config_.scene_relay_kept_max) scene_relays_.pop_front();
}

void Session::replay_scene_relays(ConnectionId id, const std::string& scene, std::uint64_t now_us) {
  while (!scene_relays_.empty() && now_us - scene_relays_.front().at > config_.scene_relay_late_us) {
    scene_relays_.pop_front();
  }
  for (SceneRelay& r : scene_relays_) {
    if (r.scene != scene || same_game(id, r.from) ||
        std::find(r.had.begin(), r.had.end(), id) != r.had.end()) {
      continue;
    }
    actions_.push_back(SendAction{id, r.channel, r.bytes});
    r.had.push_back(id);
    ++stats_.scene_relay_replayed;
  }
}

// A made enemy is announced once, when it is made, and a placed one that
// other games may lack once, by its owner. A player who enters the scene
// after that gets them here, at their last relayed state.
void Session::replay_spawns(ConnectionId id, const Connection& c) {
  for (const auto& [oid, o] : objects_) {
    if (o.actor.empty() || o.removed || !o.owner || *o.owner == id || o.scene != c.scene) {
      continue;
    }
    auto owner = connections_.find(*o.owner);
    if (owner == connections_.end()) continue;
    const std::uint8_t number = owner->second.number;
    send(id, kChannelOwnership,
         ObjectSpawn{number, oid, o.actor,
                     static_cast<std::uint8_t>(o.spawn_flags | object_spawn::settled),  // not new for them
                     o.last_state.value_or(ObjectState{})});
    // A spawn implies the maker (or the sender) at epoch 0; say so when it
    // is otherwise.
    if (o.epoch != 0 || (o.made && number != oid.maker)) {
      send(id, kChannelOwnership, owner_message(oid, o));
    }
    ++stats_.spawns_replayed;
  }
}

void Session::on_object_present(ConnectionId id, Connection& c, const ObjectPresent& p,
                                std::uint64_t now_us) {
  if (p.scene.empty()) {
    // fix-owner-deku-blocks-resync-0152: its game is on the title: it left its scene (the game unloads it). Both
    // streams' last scene words are forgotten, so the first sample or listing of the scene its save loads into is an
    // entry (set_scene's replay of the world, the spawns and the relays), also when that is the scene it left.
    c.title_us = stamp(now_us);  // a sample made before now says nothing of where it is (on PLAYER_SAMPLE)
    c.sample_scene.clear();
    c.present_scene.clear();
    set_scene(id, c, std::string(), now_us);
    // Nor is the scene it left "late" (name_scene): its save may load back into it, and the first switch, room event
    // or platform there comes before its first sample.
    c.named_scene.clear();
    c.named_before.clear();
    c.replay_due = false;  // nothing to replay into no scene
    return;
  }
  if (stale_scene(c.present_scene, c, p.scene) || !set_scene(id, c, p.scene, now_us)) return;
  const bool entered = c.replay_due;  // its first list in this scene, or since it loaded it again
  if (c.replay_due) {
    c.replay_due = false;
    replay_spawns(id, c);
  }
  const bool refresh = config_.owner_refresh_us != 0 &&
                       now_us - c.owners_told_at >= config_.owner_refresh_us;
  if (refresh) {
    c.owners_told_at = now_us;
    ++stats_.owners_refreshed;
  }

  // The owner hold after a (re)start (SessionConfig::owner_hold_us): it starts
  // with the session's first listing; when it is over, its objects get owners.
  if (config_.owner_hold_us != 0 && owner_hold_until_ == 0 && !p.objects.empty()) {
    owner_hold_until_ = stamp(now_us) + config_.owner_hold_us;
  }
  end_owner_hold(now_us);
  const bool holding = config_.owner_hold_us != 0 && !owner_hold_done_ && now_us < owner_hold_until_;

  std::set<ObjectId> listed;
  for (const ObjectPresence& e : p.objects) listed.insert(e.id);
  const std::set<ObjectId> before = c.present;
  // fix-placed-announce-residual-0152: what it may name in this visit (placed_announce_allowed).
  for (const ObjectId& oid : listed) {
    if (c.placed_visit.size() >= protocol::spawn_guard::kPlacedVisitMax) break;
    if (oid.kind == ObjectKind::placed && !before.count(oid)) c.placed_visit.try_emplace(oid);
  }
  for (const ObjectId& oid : before) {
    if (listed.count(oid)) continue;
    c.present.erase(oid);
    if (auto ds = dead_.find(p.scene); ds != dead_.end()) {
      if (auto d = ds->second.find(oid); d != ds->second.end()) {
        if (auto w = d->second.witnesses.find(id); w != d->second.witnesses.end()) {
          w->second = false;  // its dying (or told) copy is gone from this game
        }
      }
    }
    auto it = objects_.find(oid);
    if (it != objects_.end() && it->second.made && it->second.owner == id) {
      // Its OBJECT_REMOVE is probably right behind: run_ownership lets go
      // of it when none comes.
      it->second.present.erase(id);
      if (it->second.orphan_since == 0) it->second.orphan_since = stamp(now_us);
      continue;
    }
    drop_presence(id, c.number, oid, now_us);
  }

  for (const ObjectPresence& e : p.objects) {
    const ObjectId& oid = e.id;
    if (oid.kind == ObjectKind::placed && dead_for(id, c, p.scene, oid)) {
      c.present.insert(oid);  // so its leaving the list is seen
      continue;
    }
    auto it = objects_.find(oid);
    if (it == objects_.end()) {
      if (oid.kind != ObjectKind::placed) continue;  // made ones come by OBJECT_SPAWN
      if (objects_.size() >= config_.max_objects) {
        ++stats_.object_table_full;
        continue;
      }
      Object& o = objects_[oid];
      o.scene = p.scene;
      o.serial = next_serial_++;
      o.first_at = stamp(now_us);
      o.present.insert(id);
      c.present.insert(oid);
      if (e.flags & object_presence::own_logic) {
        o.own_logic.insert(id);  // row 212, as below
        o.logic_made = true;
      }
      if (e.flags & object_presence::battle_manager) o.battle_manager = true;  // row 222, as below
      if (e.flags & object_presence::grabbed_here) o.grabbed.insert(id);       // row 232, as below
      if (holding) {
        o.held = true;  // no owner and no OBJECT_OWNER yet: end_owner_hold decides
        continue;
      }
      o.owner = id;
      if (e.flags & kFighting) mark_fight(o, now_us);
      announce_owner(oid, o);
      continue;
    }
    Object& o = it->second;
    // The same hash in another scene is not ours; a projectile has no copy
    // that could take it.
    if (o.scene != p.scene || o.projectile) continue;
    c.present.insert(oid);
    const bool fresh = o.present.insert(id).second;
    if (o.held) continue;  // its owner is decided when the hold ends
    const bool targets = (e.flags & object_presence::targeting) != 0;
    const bool hero = hv_.side(c.number) == protocol::HvSide::hero;
    if (o.owner == id) {
      o.orphan_since = 0;
      if (o.listed_at == 0 || now_us - o.listed_at > config_.handover_list_gap_us) o.runs_since = 0;
      o.listed_at = stamp(now_us);
      if (e.flags & kFighting) mark_fight(o, now_us);
      if (hero && (targets || o.owner_targets == id)) o.hero_chase_at = now_us;
      if (targets) {
        o.owner_targets = id;
      } else if (o.owner_targets == id) {
        o.owner_targets.reset();
      }
    } else if (targets) {
      o.chased_by.try_emplace(id, now_us);  // its copy chases this player
      if (hero) o.hero_chase_at = now_us;
    } else if (o.chased_by.erase(id) != 0 && hero) {
      o.hero_chase_at = now_us;
    }
    if (e.flags & object_presence::unready) {
      o.unready.insert(id);
    } else {
      o.unready.erase(id);
    }
    if (e.flags & object_presence::takes_turns) {
      o.takes_turns.insert(id);
    } else {
      o.takes_turns.erase(id);
    }
    if (e.flags & object_presence::own_logic) {
      o.own_logic.insert(id);
      o.logic_made = true;
    } else {
      o.own_logic.erase(id);
    }
    if (e.flags & object_presence::battle_manager) o.battle_manager = true;  // row 222 (orders_root)
    if (e.flags & object_presence::grabbed_here) {
      o.grabbed.insert(id);  // row 232 (grab_owner)
    } else {
      o.grabbed.erase(id);
    }
    // Owned by nobody (its owner let go and row 212 kept it from a copy): a game whose logic made it takes it now.
    if (adopt_ownerless(oid, o, now_us)) continue;  // (change_owner told the scene, this game too)
    // Tell a newcomer who owns it and the epoch to send with; its own made
    // enemy it knows.
    // design-sync-smoothness-0152 P6: a game that loaded its scene again forgot the owners too (no scene change said so).
    const bool copy_anew = (fresh || entered) && o.owner && !same_game(*o.owner, id);
    // Its own placed ones too: else nobody sampled them until the 10 s refresh, and they stood still for the others.
    if (refresh || copy_anew || (entered && !o.made) || (fresh && !(o.made && o.owner == id))) {
      ObjectOwner news = owner_message(oid, o);
      if (copy_anew && config_.entry_state) news.state = entry_state(c, o, now_us);
      send(id, kChannelOwnership, news);
    }
    // (after its owner: the news of an owner starts a copy anew)
    if (copy_anew && !config_.entry_state) replay_sample(id, c, oid, o, now_us);
  }
}

// design-sync-smoothness-0152 P6 (C6): a still object is sampled once a second, so a player who came to it saw it at its
// start until then (avg 0.4 to 0.85 s in the rc3 logs), then it popped to its place. Its owner's newest sample, kept
// anyway (last_state), goes to that player at once, with its own stamp: a newer one on its way still counts as newer.
// design-sync-all-0152 S5: inside the news of its owner. As a sample of its own it went on another channel, and an owner
// news that came after it cleared it.
std::optional<ObjectState> Session::entry_state(Connection& c, const Object& o, std::uint64_t now_us) {
  // Only a sample of this ownership: last_state may also be a spawn's, or the old owner's hand-over (the new owner's
  // first sample is on its way then).
  if (!o.last_state || o.sample_us == 0 || o.sample_epoch != o.epoch ||
      o.last_state->time.server_time_us != o.sample_us) {
    return std::nullopt;
  }
  if (o.last_state->life && o.last_state->life->life <= 0) return std::nullopt;  // dying: its OBJECT_REMOVE is next
  // A list that flips between two sets must not make the server send without end. One left out has its owner's next
  // sample within the second (a still one's too).
  if (c.replay_window_at == 0 || now_us - c.replay_window_at >= kSampleReplayWindowUs) {
    c.replay_window_at = stamp(now_us);
    c.replay_window_sent = 0;
  }
  if (c.replay_window_sent >= kSampleReplaysMax) return std::nullopt;
  ++c.replay_window_sent;
  ++stats_.samples_replayed;
  if (boss_or_part(o)) {
    // Its verbs, orders and shots count from the live stream.
    ObjectState place;
    place.time = o.last_state->time;
    place.position = o.last_state->position;
    place.rotation = o.last_state->rotation;
    place.animation = o.last_state->animation;
    place.life = o.last_state->life;
    place.actor = o.last_state->actor;  // (which kind it is there: another kind's place is not taken)
    return place;
  }
  ObjectState state = *o.last_state;
  // Said once, for who was there: a scream's freeze, a boss's scene ask, its pick and hits.
  state.strike.reset();
  state.ask.reset();
  state.aim.reset();
  return state;
}

bool Session::boss_or_part(const Object& o) const {
  if (o.boss || o.battle_manager) return true;
  const auto root = o.root ? objects_.find(*o.root) : objects_.end();
  return root != objects_.end() && (root->second.boss || root->second.battle_manager);
}

void Session::replay_sample(ConnectionId id, Connection& c, const ObjectId& oid, const Object& o,
                            std::uint64_t now_us) {
  if (boss_or_part(o)) return;
  const auto owner = connections_.find(*o.owner);
  if (owner == connections_.end()) return;
  if (auto state = entry_state(c, o, now_us)) {
    send(id, kChannelObjectSamples, ObjectSample{owner->second.number, oid, o.epoch, std::move(*state)});
  }
}

// design-boss-copies-0152 P5: a boss's bones, from its owner only, to the games in its scene. Nothing of it is kept: a
// player who comes later has every bone within the owner's half second.
void Session::on_object_pose(ConnectionId id, Connection& c, std::uint8_t channel, ObjectPose& pose,
                             std::uint64_t now_us) {
  const auto it = objects_.find(pose.id);
  if (it == objects_.end() || it->second.removed || it->second.owner != id || it->second.epoch != pose.epoch) {
    ++stats_.object_refused;
    return;
  }
  Object& o = it->second;
  const std::uint64_t sent = pose.time.server_time_us;
  if (o.pose_epoch == pose.epoch && late_stamp(sent, o.pose_us)) {
    ++stats_.late_samples;
    return;
  }
  pose.player_number = c.number;
  if (race_held(pose)) return;
  std::vector<std::uint8_t> bytes;
  if (encode(pose, bytes) != Error::none) return;
  std::vector<ConnectionId> to;
  for (const auto& [other, r] : connections_) {
    if (same_game(other, id) || r.parent || r.state != State::joined) continue;
    if (!o.scene.empty() && r.scene != o.scene) continue;
    to.push_back(other);
  }
  if (to.empty()) return;
  if (const double rate = config_.object_pose_relay_bytes_per_second; rate > 0) {
    // Refilled with time, bursts of up to a quarter second (the owner's first sends carry every bone whole).
    const double burst = rate / 4;
    const double since = static_cast<double>(now_us - c.object_pose_relay_us) / 1e6;
    c.object_pose_relay_budget = c.object_pose_relay_us == 0 ? burst
                                                             : std::min(burst, c.object_pose_relay_budget + rate * since);
    c.object_pose_relay_us = now_us;
    const double cost = static_cast<double>(bytes.size() * to.size());
    // (with a full bucket one pose always goes: many receivers of a big one cost more than a quarter second)
    if (c.object_pose_relay_budget < std::min(cost, burst)) {
      ++stats_.object_poses_capped;
      return;
    }
    c.object_pose_relay_budget -= cost;
  }
  o.pose_epoch = pose.epoch;
  if (sent != 0) o.pose_us = sent;
  for (const ConnectionId other : to) actions_.push_back(SendAction{other, channel, bytes});
  ++stats_.relayed;
  ++stats_.object_poses_relayed;
}

void Session::on_object_message(ConnectionId id, Connection& c, std::uint8_t channel,
                                Message& message, std::uint64_t now_us) {
  // The owner's answer to HANDOVER_ASK. Not relayed as it came: the new
  // owner gets it from finish_handover with the new epoch.
  if (const auto* handed = std::get_if<HandoverState>(&message)) {
    auto it = objects_.find(handed->id);
    if (it == objects_.end() || it->second.owner != id || !it->second.ask ||
        it->second.epoch != handed->epoch) {
      ++stats_.object_refused;
      return;
    }
    finish_handover(handed->id, it->second, &handed->state, now_us);
    return;
  }

  ObjectId oid;
  if (const auto* spawn = std::get_if<ObjectSpawn>(&message);
      spawn && spawn->id.kind == ObjectKind::placed) {
    // The owner of a placed object names its actor, for games that do not
    // have it loaded (a Gold Skulltula only one game shook out of a tree).
    // Relayed to the scene, and kept for players who enter later.
    oid = spawn->id;
    auto it = objects_.find(oid);
    if (it != objects_.end() && it->second.scene == c.scene &&
        ((it->second.held && it->second.present.count(id) != 0) || it->second.owner == id) &&
        !placed_announce_allowed(id, c, it->second, *spawn, now_us)) {
      return;  // fix-spawn-grief-0144 (review-0144-bj): counted and logged by placed_announce_allowed
    }
    if (it != objects_.end() && it->second.held && it->second.scene == c.scene &&
        it->second.present.count(id) != 0) {
      // Sent in the owner hold (no owner yet): its game will not send it again. Kept; the sender owns it when the
      // hold ends, and it is taken then (end_owner_hold).
      it->second.held_spawn.emplace(id, *spawn);
      ++stats_.spawn_held;
      return;
    }
    if (it == objects_.end() || it->second.owner != id || it->second.scene != c.scene) {
      ++stats_.object_refused;
      return;
    }
    Object& o = it->second;
    o.actor = spawn->actor;
    o.spawn_flags = spawn->flags;
    // Protocol 18: its keyed values (25-28) are merged into what is kept (a room's, sync plan S4) either way.
    ObjectState next = spawn->state;
    stats_.keyed_dropped += KeepKeyed(o.last_state ? &*o.last_state : nullptr, next);
    if (!o.last_state) {
      o.last_state = std::move(next);
    } else {
      o.last_state->brain = std::move(next.brain);
      o.last_state->plugs = std::move(next.plugs);
      o.last_state->clocks = std::move(next.clocks);
      o.last_state->events = std::move(next.events);
    }
  } else if (spawn) {
    oid = spawn->id;
    const auto alive = objects_.find(oid);
    if (spawn->id.maker != c.number || alive != objects_.end()) {
      ++stats_.object_refused;
      if (spawn->id.maker == c.number && !alive->second.removed && alive->second.owner != id) {
        note_made_clash(c, *spawn, alive->second.scene, now_us);
      }
      return;
    }
    // fix-spawn-grief-0144: only what a player's game makes for the others, at its rate and count.
    const auto kind = protocol::spawn_guard::KindOf(spawn->actor, spawn->state.slot.has_value());
    if (!spawn_allowed(c, *spawn, kind, now_us)) return;
    if (objects_.size() >= config_.max_objects) {
      ++stats_.object_table_full;
      return;
    }
    Object& o = objects_[oid];
    o.scene = c.scene;
    o.serial = next_serial_++;
    o.first_at = stamp(now_us);
    o.owner = id;
    o.made = true;
    o.spawn_kind = kind;
    o.projectile = (spawn->flags & object_spawn::projectile) != 0;
    o.actor = spawn->actor;
    o.spawn_flags = spawn->flags;
    o.last_state = spawn->state;
    stats_.keyed_dropped += KeepKeyed(nullptr, *o.last_state);  // protocol 18: 25-28 kept as full lists
  } else if (const auto* sample = std::get_if<ObjectSample>(&message)) {
    oid = sample->id;
    auto it = objects_.find(oid);
    if (it == objects_.end() || it->second.owner != id || it->second.epoch != sample->epoch) {
      ++stats_.object_refused;
      return;
    }
    Object& o = it->second;
    // design-sync-smoothness-0152 P2: OBJECT_SAMPLE comes order-free. One older than the newest of this epoch came
    // late: everything it says the newer one said later (life, hold, fight), and every game drops it too
    // (coop_objects_sync's newest_sample): not taken, not relayed.
    const std::uint64_t sent = sample->state.time.server_time_us;
    if (o.sample_epoch == sample->epoch && late_stamp(sent, o.sample_us)) {
      ++stats_.late_samples;
      return;
    }
    o.sample_epoch = sample->epoch;
    if (!o.barred.empty()) o.barred.erase(id);  // its game runs it after all (failed_handover)
    if (sent != 0) o.sample_us = sent;
    const bool life_changed = sample->state.life && o.last_state && o.last_state->life &&
                              sample->state.life->life != o.last_state->life->life;
    const bool says_fight =
        sample->state.state && (*sample->state.state & object_state::in_fight) != 0;
    note_hold(o, sample->state, now_us);
    note_attack(o, sample->epoch, sample->state, now_us);
    if (life_changed || says_fight) mark_fight(o, now_us);
    if (o.possessed_by == id && life_changed && sample->state.life->life < o.last_state->life->life) {
      hv_.hit(c.number, now_us);
      // Named only for a Hero's hit: not for fire, a fall, a trap or another enemy.
      if (o.hero_hit_at != 0 && now_us - o.hero_hit_at <= config_.hit_window_us) hv_send(hv_.reveal(c.number));
    }
    // The owner's own hit: its life fell with no DAMAGE from another player
    // just before (issue 150, boss_owner_hit_hold_us).
    if (life_changed && sample->state.life->life < o.last_state->life->life &&
        (o.hit_at == 0 || now_us - o.hit_at > config_.hit_window_us)) {
      o.owner_hit_at = stamp(now_us);
    }
    if (life_changed && sample->state.life->life > o.last_state->life->life) {
      // fix-boss-refill-hits: the owner's life went back up (a boss's refill for its next phase). A hit window open
      // across it keeps its base below the refilled life, and a hand-over in it capped the new owner's life there:
      // the refill lost. The base rises with the life; the hits passed on since stay off it.
      const std::int32_t old_life = o.last_state->life->life;
      const std::int32_t new_life = sample->state.life->life;
      if (o.hit_base) *o.hit_base += new_life - old_life;
      const auto root = o.root ? objects_.find(*o.root) : objects_.end();
      if (o.boss || (root != objects_.end() && root->second.boss)) {
        log("boss: life raise " + (o.actor.empty() ? std::string("an object") : o.actor) +
            " old=" + std::to_string(old_life) + " new=" + std::to_string(new_life) +
            " by=" + std::to_string(c.number));
      }
    }
    // Protocol 18: keyed values (25-28) are kept merged (a delta changes the keys it names, a list the sample
    // lacks stays), so the last state holds all of them; the sample is relayed as it came.
    ObjectState next = sample->state;
    stats_.keyed_dropped += KeepKeyed(o.last_state ? &*o.last_state : nullptr, next);
    // design-child-ids-0142 P1: a made child's maker slot (component 37) comes once, on its spawn: kept for the
    // replay to a later player.
    if (!next.slot && o.last_state) next.slot = o.last_state->slot;
    o.last_state = std::move(next);
  } else {
    auto& remove = std::get<ObjectRemove>(message);
    oid = remove.id;
    auto it = objects_.find(oid);
    if (it == objects_.end()) {
      ++stats_.object_refused;
      return;
    }
    Object& o = it->second;
    const bool owner_now = o.owner == id && o.epoch == remove.epoch;
    const auto root_it = o.root ? objects_.find(*o.root) : objects_.end();
    const bool boss = o.boss || (root_it != objects_.end() && root_it->second.boss);
    const auto within = [&](const std::map<ConnectionId, std::uint64_t>& at, std::uint64_t window) {
      const auto f = at.find(id);
      return f != at.end() && now_us >= f->second && now_us - f->second <= window;
    };
    // A kill that crossed a hand-over: the old owner's enemy died before it
    // heard it was no longer the owner. It dies for everyone.
    // fix-lost-kill-split-0143: from any player who gave it up within
    // late_remove_us, whatever the epoch gap (two changes in one round trip)
    // and with no owner set (the owner left), or its owner now that had not
    // heard of the last change yet, unless removed already. A boss
    // keeps the one-change rule (boss_finishing has its own death rules).
    const bool dead = remove.reason == RemoveReason::dead && !o.removed && !owner_now;
    const bool late =
        dead && (boss ? o.owner && o.previous_owner == id &&
                            static_cast<std::uint16_t>(remove.epoch + 1) == o.epoch &&
                            now_us - o.changed_at <= config_.late_remove_us
                      : o.owner == id || within(o.gave_up, config_.late_remove_us));
    // The hitter's copy died by its hit and the owner's game still showed
    // life after the resends: the death goes to everyone (never a boss, nor
    // an enemy a Villain holds: its game judges its body's hits).
    const bool claim = dead && !late && !boss && !o.possessed_by && o.owner != id &&
                       within(o.hit_by, config_.kill_claim_us);
    if (!owner_now && !late && !claim) {
      ++stats_.object_refused;
      return;
    }
    if (late || claim) {
      if (late) {
        ++stats_.late_removes;
      } else {
        ++stats_.kill_claims;
        log("kill claim: " + (o.actor.empty() ? std::string("an object") : o.actor) + " killed in player " +
            std::to_string(c.number) + "'s game, its owner's still alive after the resends: dead for everyone");
      }
      remove.epoch = o.epoch;  // receivers drop older epochs
    }
    const std::string scene = o.scene;
    if (remove.reason == RemoveReason::dead) hv_send(hv_.removed(oid, now_us));  // an enemy a Villain just left
    if (o.made) {
      forget(it);
    } else {
      if (remove.reason == RemoveReason::dead) {
        // Kept for the games that come later (dead_for), up to a cap a scene.
        auto& kills = dead_[scene];
        if (kills.size() >= kMaxDeadPerScene && !kills.count(oid)) {
          ++stats_.dead_unkept;
        } else {
          Dead& d = kills[oid];
          d.witnesses.clear();
          for (const ConnectionId w : o.present) d.witnesses[w] = true;
          d.witnesses[id] = false;  // its game dropped it from its walk
          d.position = remove.position;
          d.by = c.number;
        }
      }
      // Kept, owned by nobody, until no game has it loaded, so a copy still
      // listed cannot bring it back under a new owner.
      o.removed = true;
      o.owner.reset();
      o.last_state.reset();
      o.ask.reset();
      o.candidate.reset();
    }
    set_sender(message, c.number);
    send_to_scene(scene, id, channel, message);
    ++stats_.relayed;
    ++stats_.object_relayed;
    return;
  }
  set_sender(message, c.number);
  send_to_scene(objects_.at(oid).scene, id, channel, message);
  ++stats_.relayed;
  ++stats_.object_relayed;
}

// To the owner alone, whatever epoch the hitter knew: the hit was real. A
// hitter who is the one near the enemy, with its owner well away, then takes
// it: the enemy fights whoever hits it, and only its owner's game moves it.
// Two players in the same fight are never that far apart, so their hits do
// not move it.
void Session::on_damage(ConnectionId id, Connection& c, Damage& d, std::uint64_t now_us) {
  auto it = objects_.find(d.id);
  if (it == objects_.end()) {
    ++stats_.damage_dropped;
    return;
  }
  Object& o = it->second;
  d.player_number = c.number;
  if (!o.owner) {
    // The owner hold has not chosen its owner yet: the hit was real in the
    // hitter's game, so it waits for the owner (end_owner_hold).
    if (o.held && d.amount > 0 && o.held_hits.size() < kHeldHitsMax) {
      o.held_hits.emplace_back(id, d);
      ++stats_.damage_held;
    } else {
      ++stats_.damage_dropped;
    }
    return;
  }
  if (*o.owner == id) {
    // Sent while the hitter's was a copy (the epoch it knew is older), here
    // after it became the owner: the life the hand-over gave it cannot have
    // this hit in it. Back to its own game, which takes it off that life.
    const auto behind = static_cast<std::uint16_t>(o.epoch - d.epoch);
    if (behind != 0 && behind < 0x8000 && d.amount > 0) {
      send(id, kChannelOwnership, d);
      ++stats_.relayed;
      ++stats_.damage_returned;
      mark_fight(o, now_us);
    } else {
      ++stats_.damage_dropped;
    }
    return;
  }
  if (protocol::names_rally_ball(d.cause) || protocol::area_cond_type(d.cause) >= 0 ||
      protocol::is_hook_cause(d.cause)) {
    // design-boss-rally-0151 P-A: a rally ball sent back on a copy, or over there (rally_over). Only a notice to the fight owner, whose game decides
    // it: no hit, no stun, no hand-over, no fight mark. An area ability's condition on a copy the same
    // (design-cool-abilities-owner-request-0152): its amount 0 is no stun of the sender's.
    // A copy drawn by the sender's hookshot too (fix-boss-core-hookshot-0152): the owner's game takes that hit itself.
    send(*o.owner, kChannelOwnership, d);
    ++stats_.relayed;
    ++stats_.damage_relayed;
    return;
  }
  send(*o.owner, kChannelOwnership, d);
  ++stats_.relayed;
  ++stats_.damage_relayed;
  mark_fight(o, now_us);
  if (d.amount > 0) o.hit_by[id] = stamp(now_us);  // fix-lost-kill-split-0143 (kill_claim_us)
  if (o.ask) o.ask->hits += d.amount;
  if (o.hit_at == 0 || now_us - o.hit_at > config_.hit_window_us) {
    o.hit_base.reset();
    if (o.last_state && o.last_state->life) o.hit_base = o.last_state->life->life;
    o.hit_sum = 0;
  }
  o.hit_sum += d.amount;
  o.hit_at = stamp(now_us);
  if (o.possessed_by && hv_.side(c.number) == HvSide::hero) o.hero_hit_at = stamp(now_us);

  // A boss goes to the player who hurt it (issue 150), the whole group with
  // its root: the hit's effect is in that game, the others follow its pose.
  ObjectId root_id = d.id;
  Object* root = &o;
  if (o.root) {
    if (auto r = objects_.find(*o.root); r != objects_.end()) {
      root_id = r->first;
      root = &r->second;
    }
  }
  if ((o.boss || root->boss) && config_.boss_hitter_cooldown_us != 0) {
    // fix-528 phase 2 (G1): a stun by a copy is not held by the two life-hit holds (boss_hitter_cooldown_us,
    // owner_hit_lately): those were made against LIFE hits bouncing her between two hitters, and since gohma-sync
    // only a stun hands her over, so they ate every stun by the second player within 6-8 s of the owner's sword
    // hit (her eye stun is the only time she can be hurt). In their place the plain enemy's stun rule: at least
    // stun_handover_cooldown_us since her last change of owner (changed_at; a turn sets it). It cannot bounce: a copy
    // takes no stun of its own while its owner's boss is in a stun, the client says a stun at most once per 2 s, and
    // next_turn gives no turn in a stun. Stunner up, loaded and ready, orders_root and her finish: as before.
    if (d.amount == 0 && root->owner && *root->owner != id && !orders_root(*root)) {
      Object::FightLog& f = root->fight_log;
      ++f.stuns_asked;
      f.changed = true;
      // fix-boss-sync-0144: a term that passes (a non-turn ask pending, the cooldown) keeps the stun to be asked
      // again (retry_boss_stun); a stun given, an unfit stunner's (its game busy, not loaded or not begun: no fight
      // of its own to hand over) or her finish ends any older one.
      auto keep = [&](const char* why) {
        if (config_.boss_stun_retry_us != 0) root->stun_retry = Object::StunRetry{id, stamp(now_us), why};
      };
      // fix-dodongo-roll-0144 (issue 437; design-boss-owner-model rules 1 and 4): a boss whose row keeps its stuns with
      // its owner (TurnRule::stun_stays: King Dodongo) is not handed over. The DAMAGE 0 above went to the owner, whose
      // game replays the stun's hit record (ReplayStuns): its own AI takes the stun, every copy follows. A hand-over
      // here came mid-roll or mid-move and gave the stunner's body (where its copy ate the bomb) the old owner's roll.
      // design-boss-owner-model-0144 P3: every boss's stun is its owner's to apply (boss_stun_to_owner), when the
      // DAMAGE 0 carries the stun's hit record: that record is what the owner's game replays (ReplayStuns skips a stun
      // without one). A stun with none (an older game, a weak-point hit that moved no hit id) would be lost there, so
      // it takes the way back below (the stunner gets the boss, where the stun already is).
      // design-boss-sync-plus-0151 E1: a steered boss keeps its one fight owner for a stun with no record too
      // (boss_steered_stun_stays): the stun hand-over is off for it; leave/pause/down/death hand-overs are kept.
      // design-boss-takeover-stuck-0153 P1: so does every other boss once its fight began under one owner
      // (boss_one_owner, one_owner_fight as the last tick left it). Before that the first pick may still move it.
      const TurnRule row = turn_rule(root->actor, config_.boss_turn_us, config_.boss_turn_table);
      if ((config_.boss_stun_to_owner && d.hit_record) || row.stun_stays ||
          (config_.boss_steered_stun_stays && (row.steered || begun_fight(*root)))) {
        if (!d.hit_record) {
          ++stats_.boss_stun_kept_unreplayed;
          ++f.kept_unreplayed;
        }
        ++f.kept_one_owner;
        ++stats_.boss_stun_kept;
        root->stun_retry.reset();
        if (!f.one_owner_said) {
          f.one_owner_said = true;
          const auto owner = connections_.find(*root->owner);
          log("boss stun: " + (root->actor.empty() ? std::string("a boss") : root->actor) + " in " + root->scene +
              ": player " + std::to_string(c.number) + "'s stun stays with its owner player " +
              std::to_string(owner != connections_.end() ? owner->second.number : 0) +
              " (one owner for the fight): " +
              (d.hit_record ? std::string("the owner's game replays it")
                            : std::string("no hit record, nothing to replay (that stun is lost)")));
        }
        return;
      }
      if (busy(c) || !has_loaded(id, *root) || root->unready.contains(id)) {
        ++f.refused_unfit;
        root->stun_retry.reset();
      } else if (keeps_finish(*root, id)) {  // (its row 215 count and line, as ask_handover's)
        root->candidate.reset();
        root->stun_retry.reset();
        ++f.refused_finish;
      } else if (root->ask) {
        if (root->ask->turn && !root->ask->bomb) {
          // fix-528 phase 2 step 2: a turn's ask still waiting for the owner's answer is re-aimed at the stunner.
          // The owner's client answers a HANDOVER_ASK with its state and never reads the ask's target, and
          // finish_handover reads ask->to only when the answer comes: one change of owner, straight to the stunner,
          // inside the turn's own answer wait. (The 1 s term is not asked: the turn's own terms held when it was.)
          root->ask->to = id;
          root->ask->turn = false;
          root->ask->why = "a stun by a copy over a turn";
          ++f.stuns_given;
          ++stats_.boss_to_hitter;
          root->stun_retry.reset();
        } else {
          ++f.refused_pending;  // another stun, an unready owner, a finder: kept as it is
          keep("another hand-over was pending");
        }
      } else if (root->changed_at != 0 && now_us - root->changed_at < config_.stun_handover_cooldown_us) {
        ++f.refused_cooldown;
        keep("its owner had just changed");
      } else if (ask_handover(root_id, *root, id, now_us, "a stun by a copy (issue 150)")) {
        ++f.stuns_given;
        ++stats_.boss_to_hitter;
        root->stun_retry.reset();
      }
      return;  // a boss is not moved by the distance rule below
    }
    // A hit that takes life stays with the owner (gohma-sync): only a stun (above). With boss_hit_handover: both holds.
    if (d.amount != 0 && config_.boss_hit_handover && !config_.boss_one_owner && root->owner && *root->owner != id && !orders_root(*root) &&
        !root->ask && !busy(c) &&
        has_loaded(id, *root) && !root->unready.contains(id) &&
        (root->hitter_changed_at == 0 || now_us - root->hitter_changed_at >= config_.boss_hitter_cooldown_us) &&
        !owner_hit_lately(*root, now_us) && !owner_hit_lately(o, now_us)) {
      if (ask_handover(root_id, *root, id, now_us, "the hitter takes it")) {
        ++stats_.boss_to_hitter;
      }
    }
    return;  // a boss is not moved by the distance rule below
  }

  if (o.ask || o.root || o.projectile || o.fish || busy(c) || !has_loaded(id, o)) return;
  if (puzzle_root(o)) return;  // design-deku-scrubs-231-0144: a stun never moves an order puzzle (its owner's manager)
  // One that holds its owner's Link stays there: a friend's hit frees that player in the game that holds them
  // (coop_friend_frees.h).
  if (o.grabbed.contains(*o.owner)) return;
  const std::uint64_t cooldown_us = d.amount == 0 ? config_.stun_handover_cooldown_us : config_.handover_cooldown_us;
  if (o.changed_at != 0 && now_us - o.changed_at < cooldown_us) return;
  auto owner = connections_.find(*o.owner);
  if (owner == connections_.end()) return;
  auto mine = distance_to(c, o, now_us);
  // Where the hit landed is where the hitter's copy stands. A copy that
  // chased the hitter stands far from the owner's enemy (issue 101), and
  // the hitter is the one near the enemy that fights it.
  const bool at_known = d.position != Vec3{} && std::isfinite(d.position[0]) &&
                        std::isfinite(d.position[1]) && std::isfinite(d.position[2]);
  if (at_known && c.position &&
      !(now_us > c.position_at && now_us - c.position_at > config_.position_stale_us)) {
    const double at = metres(*c.position, d.position);
    if (!mine || at < *mine) mine = at;
  }
  // ai-stuns: a stun on a copy (a nut, boomerang or hookshot: a DAMAGE of 0) is in the stunner's game only, and
  // the owner's enemy goes on attacking. The stunner within handover_near_m takes it, whatever the margin, the
  // hand-back or the sticky-target rule (the stun is a player's own act, sent at most every 2 s; only the
  // 1 s stun_handover_cooldown_us above holds, not the 5 s one), and every game then follows its stunned enemy.
  if (d.amount == 0) {
    if (mine && *mine <= config_.handover_near_m && !barred(o, id, now_us) &&
        ask_handover(d.id, o, id, now_us, "a stun by a copy (ai-stuns)")) {
      ++stats_.stun_to_stunner;
    }
    return;
  }
  const auto theirs = distance_to(owner->second, o, now_us);
  if (mine && theirs && *mine <= config_.handover_near_m &&
      *mine + config_.handover_margin_m <= *theirs && !hands_back_soon(o, id, now_us)) {
    ask_handover(d.id, o, id, now_us, "the hitter is nearer than its owner");
  }
}

// Field grass (docs/world.md "Field grass"): kept per scene and relayed to
// the players in it. A cut the scene already has (the same place and size,
// bit for bit) is not passed on, so a cut can never go round between games.
void Session::on_grass_cut(ConnectionId id, Connection& c, GrassCut& cut,
                           std::uint64_t now_us) {
  // fix-grass-far-refused-0152: a cut the scene already has changes nothing and goes to nobody, so it is not judged
  // (a game before that fix could send the others' cuts back as its own, from any distance).
  const auto same = [&cut](const GrassCut& o) {
    return std::memcmp(o.position.data(), cut.position.data(), sizeof(float) * 3) == 0 &&
           std::memcmp(&o.radius, &cut.radius, sizeof(float)) == 0;
  };
  if (const auto kept = grass_.find(cut.scene);
      kept != grass_.end() && std::any_of(kept->second.begin(), kept->second.end(), same)) {
    ++stats_.grass_repeated;
    withhold(c, MessageType::grass_cut);
    return;
  }
  if (!world_allowed(c, cut.scene, &cut.position, false, "GRASS_CUT", now_us, Message{cut}, kChannelSession)) return;  // fix-spawn-grief-0144
  // A cut never moves the player: only its samples and OBJECT_PRESENT do. A
  // late one from the scene it has left is still a cut there, kept and passed
  // on. One for a scene nobody is in is dropped: that grass has grown back.
  if (!scene_has_player(cut.scene)) {
    ++stats_.world_unkept;
    withhold(c, MessageType::grass_cut);
    return;
  }
  cut.player_number = c.number;
  auto& cuts = grass_[cut.scene];
  if (cuts.size() >= kMaxGrassCuts) cuts.pop_front();
  cuts.push_back(cut);
  cuts.back().time_us = 0;  // (kept for a later player: it applies at once, design-sync-all-0152 SW)
  send_to_scene(cut.scene, id, kChannelSession, cut);
  ++stats_.relayed;
  ++stats_.grass_relayed;
}

// Shared world objects (docs/world.md): breaks and rest places are kept per
// scene in world_ and replayed by set_scene; moves are only passed on. All
// three go to the players in the sender's scene.
void Session::on_world(ConnectionId id, Connection& c, std::uint8_t channel, Message& message,
                       std::uint64_t now_us) {
  set_sender(message, c.number);
  {
    // fix-spawn-grief-0144: a lying game's world changes (pots, crates, signs, blocks) stay near its own Link.
    bool ok = true;
    if (const auto* b = std::get_if<WorldBreak>(&message)) ok = world_allowed(c, b->scene, &b->position, false, "WORLD_BREAK", now_us, message, channel);
    else if (const auto* p = std::get_if<WorldPlace>(&message)) ok = world_allowed(c, p->scene, &p->position, false, "WORLD_PLACE", now_us, message, channel);
    else if (const auto* h = std::get_if<WorldHit>(&message)) ok = world_allowed(c, h->scene, &h->from, false, "WORLD_HIT", now_us, message, channel);
    else if (const auto* k = std::get_if<SignCut>(&message)) ok = world_allowed(c, k->scene, nullptr, false, "SIGN_CUT", now_us, message, channel);
    else if (const auto* v = std::get_if<WorldMove>(&message)) ok = world_allowed(c, v->scene, &v->position, true, "WORLD_MOVE", now_us, message, channel);
    if (!ok) return;
  }
  // As for grass cuts: these never move the player, and one for a scene
  // nobody is in is not kept (the games there have reset it).
  if (auto* b = std::get_if<WorldBreak>(&message)) {
    if (!scene_has_player(b->scene)) {
      ++stats_.world_unkept;
      withhold(c, MessageType::world_break);
      return;
    }
    if (!world_.on_break(*b)) {
      ++stats_.world_repeated;
      // A lock a second player opened too: the others must hear of it, so
      // the one who spent the second key gives it back (docs/dungeon.md).
      if ((b->flags & world_break::kept) == 0) {
        withhold(c, MessageType::world_break);
        return;
      }
    }
    send_to_scene(b->scene, id, channel, message);
  } else if (auto* p = std::get_if<WorldPlace>(&message)) {
    if (!scene_has_player(p->scene)) {
      ++stats_.world_unkept;
      withhold(c, MessageType::world_place);
      return;
    }
    world_.on_place(*p);
    send_to_scene(p->scene, id, channel, message);
  } else if (auto* h = std::get_if<WorldHit>(&message)) {
    if (!scene_has_player(h->scene)) {
      ++stats_.world_unkept;
      withhold(c, MessageType::world_hit);
      return;
    }
    world_.on_hit(*h);
    send_to_scene(h->scene, id, channel, message);
  } else if (auto* k = std::get_if<SignCut>(&message)) {
    if (!scene_has_player(k->scene)) {
      ++stats_.world_unkept;
      withhold(c, MessageType::sign_cut);
      return;
    }
    world_.on_sign_cut(*k);
    send_to_scene(k->scene, id, channel, message);
  } else if (auto* v = std::get_if<WorldMove>(&message)) {
    if (v->scene != c.scene) return;  // late, from the scene it left
    send_to_scene(v->scene, id, channel, message);
  }
  ++stats_.relayed;
  ++stats_.world_relayed;
}

bool Session::scene_has_player(const std::string& scene) const {
  if (scene.empty()) return false;
  for (const auto& [id, c] : connections_) {
    if (c.state == State::joined && c.scene == scene) return true;
  }
  return false;
}

void Session::forget_empty_world(const std::string& scene) {
  if (!scene_kept(scene)) world_.forget(scene);
}

void Session::forget_empty_grass(const std::string& scene) {
  if (!scene_kept(scene)) grass_.erase(scene);
  if (!scene_kept(scene)) drop_sources_.erase(scene);  // design-drop-owner-roll-0142 P1: the drops end with the scene
}

void Session::forget_empty_dead(const std::string& scene) {
  if (!scene_kept(scene)) dead_.erase(scene);  // the games load it anew
}

void Session::forget_empty_enemies(const std::string& scene) {
  if (!scene_kept(scene)) scene_enemies_.erase(scene);  // the next one in gives it the count in force then
}

// A player in it, or its last player dropped a moment ago: an auto-rejoin keeps that game in the room
// (AfterJoin::stay), nothing loaded anew, so its breaks and kills still stand there and must for a later entrant.
bool Session::scene_kept(const std::string& scene) const {
  return scene_has_player(scene) || drop_kept_.count(scene) != 0;
}

void Session::keep_dropped_scene(const std::string& scene, std::uint64_t now_us) {
  // Marked even while others are still there: they may walk out before the rejoin, and the dropped game still shows
  // the room as it was (a walk out alone must not forget it then).
  if (config_.drop_keep_us == 0 || scene.empty()) return;
  if (!drop_kept_.count(scene) && drop_kept_.size() >= kMaxDropKept) {
    auto first = drop_kept_.begin();
    for (auto it = drop_kept_.begin(); it != drop_kept_.end(); ++it) {
      if (it->second < first->second) first = it;
    }
    forget_dropped_scene(std::string(first->first));
  }
  drop_kept_[scene] = now_us + config_.drop_keep_us;
  ++stats_.drop_kept;
  log("kept scene " + scene + " for a rejoin (" + std::to_string(config_.drop_keep_us / 1'000'000) +
      " s): a player in it dropped");
}

// Its window over: forgotten as on a leave, unless a player is in it again (then it goes with the last one out).
void Session::forget_dropped_scene(const std::string& scene) {
  if (drop_kept_.erase(scene) == 0) return;
  if (scene_has_player(scene)) return;
  forget_empty_grass(scene);
  forget_empty_world(scene);
  forget_empty_dead(scene);
  forget_empty_enemies(scene);
  ++stats_.drop_kept_forgotten;
  log("forgot scene " + scene + ": nobody came back in time");
}

// Issue 133: a kill that a game entering later must get. A game that did not
// see the enemy die is told now, once; one whose dying copy is still listed
// is left alone; a witness that lists it again after it left its walk has
// respawned it (its room loaded again), so it is alive again for everyone.
bool Session::dead_for(ConnectionId id, Connection& c, const std::string& scene,
                       const ObjectId& oid) {
  auto ds = dead_.find(scene);
  if (ds == dead_.end()) return false;
  auto d = ds->second.find(oid);
  if (d == ds->second.end()) return false;
  auto w = d->second.witnesses.find(id);
  if (w == d->second.witnesses.end()) {
    d->second.witnesses.emplace(id, true);
    send(id, kChannelOwnership,
         ObjectRemove{d->second.by, oid, 0, RemoveReason::dead, d->second.position});
    ++stats_.dead_told;
    log("told player " + std::to_string(c.number) + " a kill from before it came");
    return true;
  }
  if (w->second) return true;
  ds->second.erase(d);
  ++stats_.dead_respawned;
  // The killed object is still kept (removed, owned by nobody) while a slower game lists its dying copy: this
  // listing would join it and never own it. Forgotten, so this listing makes a fresh one and owns it.
  if (auto it = objects_.find(oid); it != objects_.end() && it->second.removed) {
    ++stats_.dead_reset;
    forget(it);
  }
  return false;
}

// Not relayed. A member follows its root's owner (run_ownership), shares its
// fight and is never moved alone.
void Session::on_object_group(ConnectionId id, Connection& c, const ObjectGroup& g,
                              std::uint64_t now_us) {
  for (const ObjectGroupEntry& e : g.entries) {
    auto m = objects_.find(e.member);
    auto r = objects_.find(e.root);
    // Both known, in the sender's scene, and the member loaded by the sender.
    if (m == objects_.end() || r == objects_.end() || m->second.scene != c.scene ||
        r->second.scene != c.scene ||
        !(m->second.owner == id || m->second.present.count(id) != 0)) {
      ++stats_.group_refused;
      continue;
    }
    Object& member = m->second;
    // A root that follows another: its own root is the group's.
    const ObjectId top = (e.member != e.root && r->second.root) ? *r->second.root : e.root;
    if (e.member != e.root && top == e.member) {  // a loop
      ++stats_.group_refused;
      continue;
    }
    ++stats_.group_links;
    member.boss = (e.flags & object_group::boss) != 0;
    // (set from every entry: a re-link without the bit clears it; a root of its own has no part owner)
    member.own_owner = top != e.member && (e.flags & object_group::own_owner) != 0;
    const std::uint32_t before = group_of(member);
    if (top == e.member) {
      unlink(e.member, member);
    } else if (member.root != top) {
      unlink(e.member, member);
      Object& root = objects_.at(top);
      const std::uint32_t root_before = group_of(root);
      // What followed the member follows its new root.
      for (const ObjectId& child : std::exchange(member.members, {})) {
        auto ci = objects_.find(child);
        if (ci == objects_.end()) continue;
        ci->second.root = top;
        root.members.insert(child);
        announce_owner(child, ci->second);
      }
      member.root = top;
      root.members.insert(e.member);
      root.fight_until = std::max(root.fight_until, member.fight_until);
      if (group_of(root) != root_before) announce_owner(top, root);
      // Row 149: a member first listed a moment ago (a boss part each game
      // makes as its boss moves) takes its root's owner now, with no ask:
      // its root's owner runs it from its first frame (CoopObjects'
      // BossPartRoot), and that game has its own of it. SH5: never an
      // own_owner part (its game is part_owner's pick, and BossPartRoot
      // gives it no root): a fresh tentacle is not moved to the root's
      // owner and back again.
      if (config_.part_fresh_us != 0 && !member.own_owner && member.first_at != 0 && now_us - member.first_at <= config_.part_fresh_us &&
          root.owner && member.owner && *member.owner != *root.owner && !member.ask && !member.removed &&
          !member.projectile && has_loaded(*root.owner, member)) {
        std::uint8_t old_owner = 0;
        if (auto it = connections_.find(*member.owner); it != connections_.end()) old_owner = it->second.number;
        ++stats_.parts_to_root;
        change_owner(e.member, member, root.owner, old_owner, now_us, "a fresh part goes to its root's owner");
      }
    }
    if (group_of(member) != before) announce_owner(e.member, member);
  }
}

void Session::drop_all_objects(ConnectionId id, std::uint8_t number,
                               const std::set<ObjectId>& present, std::uint64_t now_us) {
  for (const ObjectId& oid : present) drop_presence(id, number, oid, now_us);
  std::vector<ObjectId> made;
  for (const auto& [oid, o] : objects_) {
    if (o.made && o.owner == id) made.push_back(oid);
  }
  for (const ObjectId& oid : made) drop_presence(id, number, oid, now_us);
}

void Session::drop_presence(ConnectionId id, std::uint8_t number, const ObjectId& oid,
                            std::uint64_t now_us) {
  auto it = objects_.find(oid);
  if (it == objects_.end()) return;
  Object& o = it->second;
  if (o.possessed_by == id) {  // Heroes vs Villains: the Villain's game let go of the enemy it took
    o.possessed_by.reset();
    hv_send(hv_.gone(number, now_us));
  }
  o.present.erase(id);
  o.chased_by.erase(id);
  o.unready.erase(id);  // its next presence says again whether it is ready
  if (o.finder == id) o.finder.reset();
  o.takes_turns.erase(id);
  // Row 212: was it one that only a game whose logic made it may own?
  const bool kept = o.own_logic.erase(id) != 0 || !o.own_logic.empty();
  if (o.candidate == id) o.candidate.reset();
  if (o.made) {
    const auto gone_for_all = [&] {
      ObjectRemove r{number, oid, o.epoch, RemoveReason::gone, {}};
      if (o.last_state && o.last_state->position) r.position = *o.last_state->position;
      const std::string scene = o.scene;
      forget(it);
      send_to_scene(scene, id, kChannelOwnership, r);
    };
    // fix-trial-props-host-reload-0152: a Trial run's chest or pot is its host's, whoever answers for it now (it is
    // handed to a player nearer to it, or while the host's game loads). Once it left the host's game (their run deleted
    // it, or the arena loaded again and the run makes its own anew) it is gone everywhere: else it stayed with the
    // others as one the run knew nothing of. A host who left is in no connection any more: theirs goes on, as below.
    if (const auto keeper = prop_keeper(o)) {
      if (*keeper == id) {
        gone_for_all();
        return;
      }
      if (o.owner == id && has_loaded(*keeper, o)) {
        change_owner(oid, o, keeper, number, now_us, "a Trial run's prop goes back to the host");
        return;
      }
    }
    if (o.owner != id) return;
    // A made enemy goes on with a player who has its copy. A projectile, or
    // an enemy nobody else has, is gone on every screen.
    std::optional<ConnectionId> next;
    if (!o.projectile) next = next_owner(o, id, now_us);
    // Row 212: an encounter only its logic's game may own goes on with another such game, or nowhere: a copy
    // left with a game whose logic never made the fight would run that game's defeat event at its death.
    if (kept && next && !o.own_logic.contains(*next)) next.reset();
    // Native puppets phase 2: a bomb goes on with a sharing game in its
    // scene, which keeps its fuse (HANDOVER_STATE), so a lit one still goes
    // off once everywhere and an unlit one can still be lifted and stashed.
    if (o.projectile) next = bomb_heir(o, id);
    if (next && o.projectile) ++stats_.bomb_handed_on;
    if (next) {
      change_owner(oid, o, next, number, now_us, "its owner let go of it (unloaded it or left)");
      return;
    }
    gone_for_all();
    return;
  }
  if (o.present.empty()) {
    forget(it);  // nobody has it loaded: forgotten
    return;
  }
  if (o.owner != id) return;
  std::optional<ConnectionId> next = next_owner(o, id, now_us);
  if (kept && next && !o.own_logic.contains(*next)) next.reset();  // row 212: as a made one's, above
  change_owner(oid, o, next, number, now_us, "its owner let go of it (unloaded it or left)");
}

// Report 138: the owner let go of it (its game unloaded it, or it left). A
// player who can play takes it before a loading, paused, dead or downed one,
// which run_ownership would only hand on again a moment later (the 4-player
// log: Lizalfos owner 1, 3, 2 within a fraction of a second, each change
// turning the enemy to another Link). A busy one only when nobody else has it.
std::optional<ConnectionId> Session::next_owner(const Object& o, ConnectionId except,
                                                std::uint64_t now_us) const {
  // Row 212: one only its logic's games may own goes to one of them first.
  if (auto keeper = logic_owner(o, except, now_us)) return keeper;
  if (auto fit = best_other(o, except, true, now_us)) return fit;
  return best_other(o, except, false, now_us);
}

bool Session::adopt_ownerless(const ObjectId& oid, Object& o, std::uint64_t now_us) {
  if (o.owner || o.removed || o.held || o.made || o.projectile || o.present.empty()) return false;
  std::optional<ConnectionId> next = logic_owner(o, std::nullopt, now_us);
  if (!next && !o.logic_made) {
    next = best_other(o, std::nullopt, true, now_us);
    if (!next) next = best_other(o, std::nullopt, false, now_us);
  }
  if (!next) return false;
  ++stats_.ownerless_taken;
  log("no owner: " + (o.actor.empty() ? std::string("an object") : o.actor) + " taken by player " +
      std::to_string(connections_.at(*next).number) +
      (o.own_logic.contains(*next) ? " (its logic made it)" : " (it lists it)"));
  change_owner(oid, o, next, o.last_owner, now_us, "it had no owner and this game lists it");
  return true;
}

std::optional<ConnectionId> Session::logic_owner(const Object& o, std::optional<ConnectionId> except,
                                                 std::uint64_t now_us) const {
  std::optional<ConnectionId> best;
  bool best_fit = false;
  std::uint8_t best_number = 0;
  for (ConnectionId k : o.own_logic) {
    if (k == except || !has_loaded(k, o)) continue;
    const Connection& kc = connections_.at(k);
    const bool fit = !unfit_owner(kc, now_us);
    const bool wins = !best || (fit && !best_fit) || (fit == best_fit && kc.number < best_number);
    if (wins) {
      best = k;
      best_fit = fit;
      best_number = kc.number;
    }
  }
  return best;
}

bool Session::has_loaded(ConnectionId id, const Object& o) const {
  auto it = connections_.find(id);
  return it != connections_.end() && it->second.state == State::joined &&
         it->second.scene == o.scene && o.present.count(id) != 0;
}

bool Session::place_known_in(const Connection& c, const std::string& scene,
                             std::uint64_t now_us) const {
  if (c.scene.empty() || c.scene != scene || !c.position) return false;
  return !(now_us > c.position_at && now_us - c.position_at > config_.position_stale_us);
}

bool Session::place_known_near(const Connection& c, const std::string& scene,
                               std::uint64_t now_us) const {
  if (!same_place(c.scene, scene) || !c.position) return false;
  return !(now_us > c.position_at && now_us - c.position_at > config_.position_stale_us);
}

std::optional<double> Session::distance_to(const Connection& c, const Object& o,
                                           std::uint64_t now_us) const {
  if (!c.position || !o.last_state || !o.last_state->position) return std::nullopt;
  if (now_us > c.position_at && now_us - c.position_at > config_.position_stale_us) {
    return std::nullopt;
  }
  return metres(*c.position, *o.last_state->position);
}

bool Session::orders_root(const Object& o) const {
  return o.boss && !o.root && o.battle_manager;
}

bool Session::puzzle_root(const Object& o) const {
  return !o.boss && !o.root && o.battle_manager;
}

std::optional<ConnectionId> Session::carry_owner(const Object& o, ConnectionId owner) const {
  if (o.boss || o.root || o.fish || o.grabbed.empty() || o.grabbed.contains(owner)) return std::nullopt;
  for (ConnectionId other : o.grabbed) {  // (lowest connection first: one answer while two hold it)
    if (other == owner || !o.present.contains(other) || !has_loaded(other, o)) continue;
    const auto it = connections_.find(other);
    if (it == connections_.end() || busy(it->second)) continue;
    return other;
  }
  return std::nullopt;
}

std::optional<ConnectionId> Session::prop_keeper(const Object& o) const {
  if (!o.made || o.spawn_kind != protocol::spawn_guard::Kind::trial_prop || !host_ || !connections_.contains(*host_)) {
    return std::nullopt;
  }
  return host_;
}

std::optional<ConnectionId> Session::grab_owner(const Object& o, ConnectionId owner, std::uint64_t now_us) const {
  if (!o.boss || o.root || o.grabbed.empty() || o.grabbed.contains(owner) || orders_root(o)) return std::nullopt;
  for (ConnectionId other : o.grabbed) {  // (lowest connection first: one answer while two are held)
    if (other == owner || !o.present.contains(other) || !has_loaded(other, o) || o.unready.contains(other)) continue;
    const auto it = connections_.find(other);
    if (it == connections_.end() || busy(it->second) || unfit_fight_owner(it->second, now_us)) continue;
    return other;
  }
  return std::nullopt;
}

// boss-group-hits: the part waits for more players to hit it, and says so in its owner's samples.
bool Session::group_wait(const Object& o) const {
  return config_.boss_turn_us != 0 && o.last_state && o.last_state->boss_group && o.last_state->boss_group->turns();
}

boss_parts::Pick Session::part_owner(const Object& o, ConnectionId owner, std::uint64_t now_us) const {
  if (!o.root) return {};
  const auto r = objects_.find(*o.root);
  if (r == objects_.end()) return {};
  const Object& root = r->second;
  // This root's own parts per player; a part already asked counts for the player it goes to, so one pass does not
  // send two parts to the same empty-handed player.
  std::map<ConnectionId, std::size_t> held;
  for (const ObjectId& id : root.members) {
    const auto m = objects_.find(id);
    if (m == objects_.end() || !m->second.own_owner || m->second.removed) continue;
    if (m->second.ask) {
      ++held[m->second.ask->to];
    } else if (m->second.owner) {
      ++held[*m->second.owner];
    }
  }
  boss_parts::PartView v;
  v.owner = owner;
  v.root_owner = root.owner;
  v.rule = turn_rule(root.actor, config_.boss_turn_us, config_.boss_turn_table);
  v.reach_m = config_.boss_turn_m;
  v.join = root.parts_join;  // 6a
  v.hold = root.join_hold;
  v.one_owner = config_.boss_one_owner;  // design-boss-owner-model-0144 P1a: first pick and owner unfit only
  v.group_wait = group_wait(o);
  for (ConnectionId id : o.present) {
    const auto it = connections_.find(id);
    if (it == connections_.end()) continue;
    const Connection& c = it->second;
    boss_parts::PartPlayer p;
    p.id = id;
    p.number = c.number;
    p.counted = v.group_wait && c.number >= 1 && (o.last_state->boss_group->done >> (c.number - 1) & 1u) != 0;
    p.fit = !unfit_owner(c, now_us) && !unfit_fight_owner(c, now_us) && has_loaded(id, o) && !root.unready.contains(id);
    p.busy = busy(c);
    p.takes_turns = o.takes_turns.contains(id);
    if (const auto h = held.find(id); h != held.end()) p.held = h->second;
    p.distance = distance_to(c, o, now_us);
    v.players.push_back(p);
  }
  // The rotation's edge: as a boss turn reads it (next_turn), on the part's own samples. Boss turns off
  // (boss_turn_us 0): no rotation either.
  boss_parts::PartState& part = v.part;
  part.attack_edge = config_.boss_turn_us != 0 && o.attack_read && !o.attacking && o.attack_ended_at != 0 &&
                     o.attack_ended_at >= o.changed_at && now_us - o.attack_ended_at <= config_.boss_turn_edge_us;
  part.attack_ends = o.attack_ends;
  const std::uint64_t since = o.changed_at != 0 ? o.changed_at : o.first_at;
  part.held_us = since != 0 && now_us >= since ? now_us - since : std::numeric_limits<std::uint64_t>::max();
  if (o.last_state) {
    if (o.last_state->life && o.last_state->life->life <= 0) part.dying = true;
    if (const auto& a = o.last_state->animation;
        a && (coop::protocol::anim::IsDeath(a->name) || coop::protocol::anim::IsEvent(a->name))) {
      part.dying = true;
    }
  }
  return boss_parts::pick_part_owner(v);
}

void Session::log_part_move(const Object& o, ConnectionId to, const std::string& why) {
  std::string root_name = "a boss";
  if (o.root) {
    if (const auto r = objects_.find(*o.root); r != objects_.end() && !r->second.actor.empty()) root_name = r->second.actor;
  }
  std::string number = "?";
  if (const auto it = connections_.find(to); it != connections_.end()) number = std::to_string(it->second.number);
  log("boss part: " + root_name + " part " + (o.actor.empty() ? std::string("a part") : o.actor) + " -> player " +
      number + " (" + why + ")");
}

bool Session::unfit_fight_owner(const Connection& c, std::uint64_t now_us) const {
  if (c.dead_since != 0 && now_us - c.dead_since >= config_.fight_owner_dead_us) return true;
  return c.paused_since != 0 && now_us - c.paused_since >= config_.fight_owner_paused_us;
}

std::string Session::unfit_why(const Connection& c, std::uint64_t now_us) const {
  if (c.status & status::loading) return "loading";
  if (c.dbno != DbnoState::up) return "downed";
  if (c.dead_since != 0 && now_us >= c.dead_since) {
    return "dead " + std::to_string((now_us - c.dead_since) / 1'000'000) + " s";
  }
  if (c.paused_since != 0 && now_us >= c.paused_since) {
    return "paused " + std::to_string((now_us - c.paused_since) / 1'000'000) + " s";
  }
  return "unfit";
}

bool Session::owner_in_own_cutscene(ConnectionId owner, const Connection& c, const Object& o,
                                    std::uint64_t now_us) const {
  if (!o.boss || config_.fight_owner_cutscene_us == 0 || c.cutscene_since == 0) return false;
  if (now_us - c.cutscene_since < config_.fight_owner_cutscene_us) return false;
  // pr-navi-01112: only a boss whose AI stands in that event. A boss that holds or throws its owner's Link plays
  // that as an event in its owner's game (Morpha's tentacle grab, about 6 s: dungeons-boss.md "The boss's death"),
  // its AI running: a hand-over then takes the boss from the grab it is in. So never mid-attack (the rule below the
  // unfit ones, attack_hold_max_us), never while a piece of it holds its owner's Link (row 232, grabbed_here), and
  // only once its owner's samples show one move unchanged that long (note_hold: animation, action verb, life; reset
  // by a death, an event's animation, 'Sleep' and an unready owner, so the boss's own intro never counts).
  if (mid_attack(o, now_us) || o.grabbed.contains(owner)) return false;
  if (o.hold_since == 0 || now_us - o.hold_since < config_.fight_owner_cutscene_us) return false;
  if (o.last_state) {
    // The boss's own intro, phase change or death: every game plays it, the owner's AI is in it on purpose.
    if (o.last_state->life && o.last_state->life->life <= 0) return false;
    if (const auto& a = o.last_state->animation;
        a && (coop::protocol::anim::IsDeath(a->name) || coop::protocol::anim::IsEvent(a->name))) {
      return false;
    }
  }
  return true;
}

bool Session::keeps_roll(Object& o, const Connection& owner, bool owner_cut, std::uint64_t now_us) {
  if (!o.boss || o.root || config_.boss_roll_hold_max_us == 0 || o.roll_since == 0 ||
      now_us - o.roll_since >= config_.boss_roll_hold_max_us) {
    return false;
  }
  // Only a game that still runs the roll to its wall: not one loading (its boss is gone), not a paused one (its
  // boss stands still), not one held in a cutscene of its own (owner_in_own_cutscene: its boss's samples have
  // stood still, its AI stands in the event), never one that left (drop_presence gives it on: nobody else runs it
  // then). Those hand it over at once; the new owner's roll goes on to the carried target place (row 361, hook).
  if ((owner.status & status::loading) != 0 || owner.paused_since != 0 || owner_cut) return false;
  if (!o.roll_hold_said) {
    o.roll_hold_said = true;
    log("boss roll: " + (o.actor.empty() ? std::string("a boss") : o.actor) + " of player " +
        std::to_string(owner.number) + " rolls on in its owner's game (" + unfit_why(owner, now_us) +
        "): no hand-over until the roll ends (row 361)");
  }
  return true;
}

bool Session::keeps_stun(Object& o, const Connection& owner, bool owner_cut, std::uint64_t now_us) {
  if (!o.boss || o.root || config_.boss_stun_hold_max_us == 0 || o.stun_since == 0 ||
      now_us - o.stun_since >= config_.boss_stun_hold_max_us) {
    return false;
  }
  // As keeps_roll: only a game that still runs the stun's own chance time.
  if ((owner.status & status::loading) != 0 || owner.paused_since != 0 || owner_cut) return false;
  if (!o.stun_hold_said) {
    o.stun_hold_said = true;
    log("boss stun: " + (o.actor.empty() ? std::string("a boss") : o.actor) + " of player " +
        std::to_string(owner.number) + " lies in its stun in its owner's game (" + unfit_why(owner, now_us) +
        "): no hand-over until its own chance time ends (fix-kd-down-stall-0144)");
  }
  return true;
}

bool Session::keeps_busy(Object& o, const Connection& owner, bool owner_cut, std::uint64_t now_us) {
  if (keeps_roll(o, owner, owner_cut, now_us)) {
    ++stats_.boss_kept_mid_roll;
    return true;
  }
  if (keeps_stun(o, owner, owner_cut, now_us)) {
    ++stats_.boss_kept_mid_stun;
    return true;
  }
  // design-boss-owner-model-0144 P1a: any attack of its own, as a roll and a stun. Handed over mid-attack, the new
  // owner's AI chose again from its copy's place; an owner whose game still runs the attack ends it first.
  if (!o.boss || o.root || (owner.status & status::loading) != 0 || owner.paused_since != 0 || owner_cut) return false;
  if (!mid_attack(o, now_us)) return false;
  ++stats_.boss_kept_mid_attack;
  if (o.busy_said_at != o.attack_began_at) {
    o.busy_said_at = o.attack_began_at;
    log("boss one owner: " + (o.actor.empty() ? std::string("a boss") : o.actor) + " of player " +
        std::to_string(owner.number) + " attacks on in its owner's game (" + unfit_why(owner, now_us) +
        "): no hand-over until the attack ends");
  }
  return true;
}

bool Session::one_owner_fight(Object& o, ConnectionId owner, std::uint64_t now_us) {
  if (!config_.boss_one_owner || !o.boss || o.root) return false;
  if (!in_fight(o, now_us)) {
    o.one_owner_fight = 0;
    return false;
  }
  if (o.one_owner_fight == 0 && !pre_battle(o) && !plays_event(o) && !o.unready.contains(owner)) {
    o.one_owner_fight = stamp(now_us);
  }
  return o.one_owner_fight != 0;
}

bool Session::begun_fight(const Object& root) const { return config_.boss_one_owner && root.one_owner_fight != 0; }

bool Session::unfit_owner(const Connection& c, std::uint64_t now_us) const {
  if (c.status & status::loading) return true;
  // Downed (or out): its enemies go to a player still up, whose game's AI
  // then chases that player's Link (an enemy chases only its owner's Link).
  if (c.dbno != DbnoState::up) return true;
  if (c.paused_since != 0 && now_us - c.paused_since >= config_.owner_paused_us) return true;
  return c.dead_since != 0 && now_us - c.dead_since >= config_.owner_dead_us;
}

std::optional<ConnectionId> Session::best_other(const Object& o,
                                                std::optional<ConnectionId> except,
                                                bool fit_only, std::uint64_t now_us) const {
  std::optional<ConnectionId> best;
  std::optional<double> best_distance;
  std::uint8_t best_number = 0;
  bool best_ready = false;
  bool best_barred = false;
  for (ConnectionId other : o.present) {
    if (other == except || !has_loaded(other, o)) continue;
    const Connection& oc = connections_.at(other);
    if (fit_only && busy(oc)) continue;
    const auto d = distance_to(oc, o, now_us);
    // After a failed hand-over, one that failed to run it only when no other is left that would: from about 25 m on a
    // game does not run it either (failed_handover), so a far one is no better.
    const bool bar = !o.barred.empty() && (o.barred.contains(other) || !d || *d > config_.handover_chase_m);
    // A game whose boss has played its intro before one whose has not
    // (unready): taken only when no other is left (boss-copy-b).
    const bool ready = !o.unready.contains(other);
    bool better = !best;
    if (best && bar != best_barred) {
      better = !bar;
    } else if (best && ready != best_ready) {
      better = ready;
    } else if (best) {
      if (d.has_value() != best_distance.has_value()) {
        better = d.has_value();  // a known place before an unknown one
      } else if (d && *d != *best_distance) {
        better = *d < *best_distance;
      } else {
        better = oc.number < best_number;
      }
    }
    if (better) {
      best = other;
      best_distance = d;
      best_number = oc.number;
      best_ready = ready;
      best_barred = bar;
    }
  }
  return best;
}

bool Session::barred(const Object& o, ConnectionId id, std::uint64_t now_us) {
  const auto held = [&](ConnectionId who) {
    const auto it = o.barred.find(who);
    return it != o.barred.end() && now_us < it->second;
  };
  // The owner's game failed too: nobody runs it, so a chase, a hit or the near rule may give it to any game.
  return held(id) && !(o.owner && held(*o.owner));
}

bool Session::failed_handover(Object& o, const Connection& owner, std::uint64_t now_us) const {
  if (config_.handover_failed_us == 0 || o.changed_at == 0 || o.sample_epoch == o.epoch) return false;
  // A dying one is not sampled for long, and a possessed one is its Villain's.
  if (o.possessed_by || (o.last_state && o.last_state->life && o.last_state->life->life <= 0)) return false;
  // A menu, a load or a scene of its own is no failure, nor is a game that stands still (no list): the time starts
  // again after it.
  if (busy(owner) || owner.cutscene_since != 0 || o.listed_at == 0 ||
      now_us - o.listed_at > config_.handover_list_gap_us) {
    o.runs_since = 0;
    return false;
  }
  // Far from its Link (about 25 m) a healthy game stops running the enemy: it still lists it and sends no sample.
  const auto d = distance_to(owner, o, now_us);
  if (!d || *d > config_.handover_chase_m) {
    o.runs_since = 0;
    return false;
  }
  if (o.runs_since == 0) o.runs_since = stamp(now_us);
  return now_us - o.runs_since >= config_.handover_failed_us;
}

bool Session::owner_hit_lately(const Object& o, std::uint64_t now_us) const {
  return o.owner_hit_at != 0 && now_us - o.owner_hit_at < config_.boss_owner_hit_hold_us;
}

bool Session::mid_attack(const Object& o, std::uint64_t now_us) const {
  return config_.attack_hold_max_us != 0 && o.attack_read && o.attacking && o.attack_began_at != 0 &&
         now_us - o.attack_began_at < config_.attack_hold_max_us;
}

void Session::note_attack(Object& o, std::uint16_t epoch, const ObjectState& sample, std::uint64_t now_us) {
  const std::uint8_t bits = sample.state.value_or(0);
  const bool read = (bits & object_state::attack_read) != 0;
  const bool attacking = read && (bits & object_state::attacking) != 0;
  // 6a: read on every sample, whatever its attack bits (an older game never sets it: no join).
  o.parts_join = (bits & object_state::parts_join) != 0;
  if (o.parts_join) o.join_hold = true;
  if (epoch != o.attack_epoch) {
    // A new owner (or its epoch): what the old one said is not this game's attack; no edge across the change.
    o.attack_epoch = epoch;
    o.attacking = attacking;
    o.attack_read = read;
    o.attack_ended_at = 0;
    o.attack_ends = 0;
    o.attack_began_at = attacking ? stamp(now_us) : 0;
    return;
  }
  if (read && o.attack_read && o.attacking && !attacking) {
    o.attack_ended_at = stamp(now_us);
    ++o.attack_ends;
  }
  if (attacking && !(o.attack_read && o.attacking)) o.attack_began_at = stamp(now_us);
  if (!attacking) o.attack_began_at = 0;
  o.attacking = attacking;
  o.attack_read = read;
}

std::optional<ConnectionId> Session::next_turn(Object& o, ConnectionId owner, std::uint64_t now_us, TurnNote* note) {
  if (config_.boss_turn_us == 0 || o.root) return std::nullopt;
  if (!in_fight(o, now_us)) {
    o.fight_began = 0;
    return std::nullopt;
  }
  if (o.fight_began == 0) o.fight_began = stamp(now_us);
  const std::uint64_t turn_began = std::max(o.fight_began, o.changed_at);
  // design-boss-part-targets S2: a boss's row (boss_turns.hpp): attack ends and least time with one owner. Every boss
  // not listed, and a plain enemy, keep today's rule (1 attack end, boss_turn_us).
  const TurnRule rule = o.boss ? turn_rule(o.actor, config_.boss_turn_us, config_.boss_turn_table)
                               : TurnRule{1, config_.boss_turn_us, false};
  if (rule.steered) return std::nullopt;  // design-boss-target-steer-0142: one owner, the boss goes at each player
  if (o.boss && config_.boss_one_owner) return std::nullopt;  // design-boss-owner-model-0144 P1a: every boss
  if (now_us - turn_began < rule.min_us) return std::nullopt;
  // A plain enemy (ai-turns): only a kind its owner's game lists (takes_turns: the hook's big melee kinds), and at
  // most one move per enemy_turn_gap_us (report 138's shuttle).
  if (!o.boss && (!o.takes_turns.contains(owner) || now_us - turn_began < config_.enemy_turn_gap_us)) {
    return std::nullopt;
  }
  // Only right where its own attack ended in its owner's game (boss_turn_edge_us): never in an attack or in a
  // reaction's tail (Phantom Ganon's SmallDamage into 'Run'), never in a phase with no attack, and never for an
  // owner that reads no attacks. An edge older than the turn (the old owner's) does not count.
  const auto edge = [&](const Object& x) {
    return x.attack_read && !x.attacking && x.attack_ended_at != 0 && x.attack_ended_at >= turn_began &&
           now_us - x.attack_ended_at <= config_.boss_turn_edge_us;
  };
  bool part_edge = false;
  std::uint32_t ends = o.attack_ends;
  if (o.boss && rule.part_edges) {
    // S3 (Bongo Bongo): an attack end of a plain part (one that follows the root's owner) is the group's, read against
    // the ROOT's turn start; never while any plain part is mid-attack or was hit lately (the calm test of the part).
    for (const ObjectId& id : o.members) {
      const auto m = objects_.find(id);
      if (m == objects_.end() || m->second.own_owner || m->second.removed) continue;
      const Object& p = m->second;
      if (p.attack_read && p.attacking) return std::nullopt;
      if (p.hit_at != 0 && now_us - p.hit_at < config_.boss_turn_quiet_us) return std::nullopt;
      if (!p.owner || *p.owner != owner) continue;  // not handed on with the root yet: another game's samples
      ends += p.attack_ends;
      if (edge(p)) part_edge = true;
    }
  }
  const bool own_edge = edge(o);
  if (!own_edge && !part_edge) return std::nullopt;
  if (o.attack_read && o.attacking) return std::nullopt;  // (a part's edge in the body's own attack)
  if (ends < rule.attack_ends_per_turn) return std::nullopt;  // S2: the row's count (counted since the owner changed)
  if (note != nullptr) *note = TurnNote{!own_edge, ends, rule.attack_ends_per_turn};
  // A calm moment: nobody hit it lately, and it is not dying or in a cutscene.
  if (owner_hit_lately(o, now_us)) return std::nullopt;
  if (o.hit_at != 0 && now_us - o.hit_at < config_.boss_turn_quiet_us) return std::nullopt;
  if (o.last_state) {
    if (o.last_state->life && o.last_state->life->life <= 0) return std::nullopt;
    if (const auto& a = o.last_state->animation;
        a && (coop::protocol::anim::IsDeath(a->name) || coop::protocol::anim::IsEvent(a->name) ||
              coop::protocol::anim::IsStun(o.actor, a->name))) {  // nor in its stun (its chance time: a phase's own)
      return std::nullopt;
    }
  }
  // A shot of its owner's game in the air does not hold the turn: the edge above comes right after a shooting
  // attack, while its shots fly (Phantom Ganon's bolt and shockwaves: a hold on them meant no turn at all), and a
  // shot stays with the game that made it. His rally ball is each game's own (a split shot, coop_enemy_shots.h).
  // A rally ball is the exception, read in its owner's game (row 211, CoopObjects::AttackWithRally): while it flies
  // there, the boss's samples say it still attacks (his volley and the stun of a rally won are that attack), so no
  // edge comes until the ball is gone.
  // The next player by number after the owner, round: in the boss's area,
  // ready (its intro played), up and playing.
  const auto own = connections_.find(owner);
  if (own == connections_.end()) return std::nullopt;
  const std::uint8_t from = own->second.number;
  if (!o.boss) {
    // Two fit players near it: its owner too must be up and within enemy_turn_m of it, else the chase, near and
    // unfit rules decide as before.
    const auto od = distance_to(own->second, o, now_us);
    if (busy(own->second) || !od || *od > config_.enemy_turn_m) return std::nullopt;
  }
  std::optional<ConnectionId> after;  // the lowest number above the owner's
  std::optional<ConnectionId> first;  // the lowest number of all (round)
  std::size_t owner_load = 0;
  std::optional<ConnectionId> lightest;  // a plain enemy: the near player with the fewest fighting enemies
  std::size_t lightest_load = 0;
  if (!o.boss) owner_load = fighting_enemies(owner, now_us);
  for (ConnectionId other : o.present) {
    if (other == owner || !has_loaded(other, o) || o.unready.contains(other) || barred(o, other, now_us)) continue;
    // An older build (no takes_turns) would keep it for the rest of the fight: it sends no attack end.
    if (!o.takes_turns.contains(other)) continue;
    const Connection& pc = connections_.at(other);
    if (busy(pc)) continue;
    const auto d = distance_to(pc, o, now_us);
    if (!d || *d > (o.boss ? config_.boss_turn_m : config_.enemy_turn_m)) continue;
    const auto lower = [&](const std::optional<ConnectionId>& than) {
      return !than || pc.number < connections_.at(*than).number;
    };
    if (!o.boss) {
      // Balance: the fewest fighting enemies, the next number after the owner's (round) among equals.
      const std::size_t load = fighting_enemies(other, now_us);
      const auto rank = [&](const Connection& c) { return c.number > from ? c.number : c.number + 256; };
      if (!lightest || load < lightest_load ||
          (load == lightest_load && rank(pc) < rank(connections_.at(*lightest)))) {
        lightest = other;
        lightest_load = load;
      }
      continue;
    }
    if (pc.number > from && lower(after)) after = other;
    if (lower(first)) first = other;
  }
  if (!o.boss) {
    // Only to a player with fewer fighting enemies than the owner keeps: two players with one each keep theirs.
    if (lightest && lightest_load + 1 <= owner_load) return lightest;
    return std::nullopt;
  }
  return after ? after : first;
}

std::size_t Session::fighting_enemies(ConnectionId owner, std::uint64_t now_us) const {
  std::size_t n = 0;
  for (const auto& entry : objects_) {
    const Object& e = entry.second;
    if (e.removed || e.boss || e.fish || e.projectile || !e.owner || *e.owner != owner) continue;
    if (in_fight(e, now_us)) ++n;
  }
  return n;
}

bool Session::hands_back_soon(const Object& o, ConnectionId to, std::uint64_t now_us) {
  if (barred(o, to, now_us)) {  // it was given it and never ran it (handover_bar_us)
    ++stats_.handover_back_held;
    return true;
  }
  if (config_.handover_back_us == 0) return false;
  const auto lately = [&](std::uint64_t at) {
    return at != 0 && now_us >= at && now_us - at < config_.handover_back_us;
  };
  // Report 37, for every player who held it (report 138): not back to one
  // who gave it up lately.
  const auto gave = o.gave_up.find(to);
  bool soon = gave != o.gave_up.end() && lately(gave->second);
  // Report 138 (row 71's sticky target): an enemy's AI chases only its
  // owner's Link, so each change turns it to another player. One that changed
  // lately and still stands by its owner stays its owner's; a chase, the near
  // rule or a hit from a third player waits. An owner far from it, or with no
  // known place, is no target: it goes on as before.
  if (!soon && o.owner && lately(o.changed_at)) {
    if (auto oc = connections_.find(*o.owner); oc != connections_.end()) {
      const auto d = distance_to(oc->second, o, now_us);
      soon = d && *d <= config_.handover_chase_m;
    }
  }
  if (soon) ++stats_.handover_back_held;
  return soon;
}

void Session::note_hold(Object& o, const ObjectState& sample, std::uint64_t now_us) {
  // The move is tracked for every boss root (also row 164's owner_in_own_cutscene); only the stall below needs
  // boss_stall_us.
  if (!o.boss || o.root) return;
  // What the sample lacks is as last relayed.
  const ObjectState* last = o.last_state ? &*o.last_state : nullptr;
  const auto& animation = sample.animation ? sample.animation : last ? last->animation : std::nullopt;
  const auto& life = sample.life ? sample.life : last ? last->life : std::nullopt;
  const auto& bsa = sample.bsa ? sample.bsa : last ? last->bsa : std::nullopt;
  // Row 361: the roll, as its owner's samples show it (boss_roll_hold_max_us).
  if (animation && coop::protocol::anim::IsRoll(animation->name)) {
    if (o.roll_since == 0) {
      o.roll_since = stamp(now_us);
      o.roll_hold_said = false;
    }
  } else {
    o.roll_since = 0;
  }
  // fix-kd-down-stall-0144: its stun, the same (boss_stun_hold_max_us).
  if (animation && coop::protocol::anim::IsStun(o.actor, animation->name)) {
    if (o.stun_since == 0) {
      o.stun_since = stamp(now_us);
      o.stun_hold_said = false;
    }
  } else {
    o.stun_since = 0;
  }
  std::string key = animation ? animation->name : std::string{};
  key += '|';
  if (bsa && bsa->action) key += std::to_string(bsa->action->verb);
  key += '|';
  if (life) key += std::to_string(life->life);
  // A death (its death animation, or life 0) and a cutscene's animation are never a held move: freeing the fight
  // lock there could hand a dying boss over mid-death (boss-die-0116; the game's own stall check has the same rule,
  // CoopBossNative::StallJudged).
  const std::uint8_t state = sample.state ? *sample.state : last && last->state ? *last->state : 0;
  const bool waits = (state & object_state::attack_read) != 0 && (state & object_state::attacking) == 0;
  const bool judged = animation && life && life->life > 0 && !coop::protocol::anim::IsDeath(animation->name) &&
                      !coop::protocol::anim::IsEvent(animation->name) &&
                      // Row 189: nor its wait before the fight, as the hook's check (StallJudged's 'Sleep', and
                      // Table::SetNotBegun: its owner's game has not begun the fight).
                      animation->name != "Sleep" && !(o.owner && o.unready.contains(*o.owner)) &&
                      // Nor a wait its AI chose (fix-deadhand-wait-stall-0141): its owner's game reads its move as
                      // neither an attack nor a reaction's tail (object_state::attack_read without attacking), as
                      // StallJudged's `attacking`. Not read: judged.
                      !waits;
  if (key != o.hold_key || !judged) {
    o.hold_key = std::move(key);
    o.hold_since = now_us;
    o.stalled = false;  // a new move (or a hit that took life, or none to judge): its fight counts again
    return;
  }
  if (config_.boss_stall_us == 0 || o.stalled || now_us - o.hold_since < config_.boss_stall_us) return;
  o.stalled = true;
  o.fight_until = 0;
  o.owner_hit_at = 0;
  o.candidate.reset();
  ++stats_.boss_stalled;
}

void Session::mark_fight(Object& o, std::uint64_t now_us) {
  Object* target = &o;
  if (o.root) {
    if (auto r = objects_.find(*o.root); r != objects_.end()) target = &r->second;
  }
  if (target->stalled) return;  // row 149: stuck in one move, its fight lock stays free until the move changes
  const bool boss = o.boss || target->boss;
  const std::uint64_t until =
      now_us + (boss ? config_.boss_fight_lock_us : config_.fight_lock_us);
  target->fight_until = std::max(target->fight_until, until);
  target->fought_at = now_us;
}

bool Session::in_fight(const Object& o, std::uint64_t now_us) const {
  const Object* target = &o;
  if (o.root) {
    if (auto r = objects_.find(*o.root); r != objects_.end()) target = &r->second;
  }
  return target->fight_until > now_us;
}

bool Session::boss_finishing(const Object& o) {
  if (!o.last_state) return false;
  if (o.last_state->life && o.last_state->life->life <= 0) return true;
  const auto& a = o.last_state->animation;
  return a && coop::protocol::anim::IsDeath(a->name);
}

bool Session::pre_battle(const Object& o) {
  if (!o.last_state || !o.last_state->animation) return false;
  if (o.last_state->life && o.last_state->life->life <= 0) return false;
  return coop::protocol::anim::IsPreBattle(o.last_state->animation->name);
}

bool Session::plays_event(const Object& o) {
  if (!o.last_state || !o.last_state->animation) return false;
  if (o.last_state->life && o.last_state->life->life <= 0) return false;
  return coop::protocol::anim::IsEvent(o.last_state->animation->name);
}

// Row 215 (owner's playtest, 0.11.8): Ganon at life 0 went P2 -> P1 -> P4 -> P2 -> P1 in his finish (each hit on a
// copy asked him over to its hitter), and each new owner's verbs drove the others' copies out of their own finish:
// nobody could stab him. Every rule that moves an object asks here (or answers in finish_handover), so this one check
// keeps every boss's finish (Ganon, Ganondorf, Twinrova and her sisters, Bongo Bongo, Volvagia, Morpha, Barinade,
// King Dodongo, Gohma, Phantom Ganon, a mid-boss with the boss flag) in the game that runs it. A part follows its
// boss, never the other way: a part's own death (a Bongo Bongo hand, a Barinade arm) does not hold its boss.
// fix-boss-sync-0144 (issues 150, 437): a boss stun by a copy refused by a term that passes is asked again here once
// it ends, while boss_stun_retry_us lasts. The stun is in the stunner's game only (a seed in Gohma's eye, a bomb King
// Dodongo ate there): until the boss is that game's, the stunner's boss lies stunned while every other game's moves
// on, and a hit there is judged by an owner whose boss is not in its chance time. Dropped when the owner's own boss
// shows a stun too (both games agree: no change of owner cuts it), when it is the stunner's already, in its finish, or
// when the stunner is gone.
bool Session::retry_boss_stun(const ObjectId& oid, Object& o, std::uint64_t now_us) {
  Object::StunRetry& r = *o.stun_retry;
  Object::FightLog& f = o.fight_log;
  auto stunner = connections_.find(r.stunner);
  if (!o.boss || o.root || !o.owner || *o.owner == r.stunner || stunner == connections_.end() ||
      config_.boss_stun_retry_us == 0) {
    o.stun_retry.reset();
    return false;
  }
  // design-boss-takeover-stuck-0153 P1: its fight began since: it stays with its owner, as a stun said now would.
  if (config_.boss_steered_stun_stays && begun_fight(o)) {
    o.stun_retry.reset();
    return false;
  }
  if (o.stun_since != 0) {  // the owner's boss is in a stun too (its replay of the stun, or a stun of its own)
    ++f.again_met;
    f.changed = true;
    o.stun_retry.reset();
    return false;
  }
  if (now_us - r.at >= config_.boss_stun_retry_us) {
    ++f.again_lapsed;
    f.changed = true;
    log("boss stun: " + (o.actor.empty() ? std::string("a boss") : o.actor) + " in " + o.scene + ": player " +
        std::to_string(stunner->second.number) + "'s stun was not handed over within " +
        std::to_string(config_.boss_stun_retry_us / 1000) + " ms (" + r.why + ")");
    o.stun_retry.reset();
    return false;
  }
  if (busy(stunner->second) || !has_loaded(r.stunner, o) || o.unready.contains(r.stunner)) {
    o.stun_retry.reset();  // (unfit since: as a stun refused unfit, not asked)
    return false;
  }
  if (o.changed_at != 0 && now_us - o.changed_at < config_.stun_handover_cooldown_us) {
    r.why = "its owner had just changed";
    return false;
  }
  if (orders_root(o)) {
    o.stun_retry.reset();
    return false;
  }
  const ConnectionId to = r.stunner;
  o.stun_retry.reset();
  if (!ask_handover(oid, o, to, now_us, "a stun by a copy, asked again once its hold ended (fix-boss-sync-0144)")) {
    return false;  // (its finish, a Villain's or a logic owner's hold: not asked again)
  }
  ++f.stuns_given;
  ++f.again_given;
  ++stats_.boss_to_hitter;
  return true;
}

bool Session::keeps_finish(Object& o, ConnectionId to) {
  Object* root = &o;
  if (o.root) {
    if (auto r = objects_.find(*o.root); r != objects_.end()) root = &r->second;
  }
  if (!o.boss && !root->boss) return false;
  if (!boss_finishing(*root)) {
    root->finish_noted = false;  // alive (a refill for its next phase, Ganondorf's or Twinrova's): rules as before
    return false;
  }
  if (root != &o && root->owner == to) return false;  // a part goes to its dying boss's own game
  ++stats_.boss_finish_kept;
  if (!root->finish_noted) {
    root->finish_noted = true;
    std::string owner = "nobody";
    if (root->owner) {
      if (auto oc = connections_.find(*root->owner); oc != connections_.end()) {
        owner = "player " + std::to_string(oc->second.number);
      }
    }
    std::string asked = "player ?";
    if (auto tc = connections_.find(to); tc != connections_.end()) {
      asked = "player " + std::to_string(tc->second.number);
    }
    const auto& life = root->last_state->life;
    log("boss finish: " + (root->actor.empty() ? std::string("a boss") : root->actor) + " in " + root->scene +
        (life ? " at life " + std::to_string(life->life) : std::string(" in its death")) + " stays with " + owner +
        " (not to " + asked + "): no hand-over until it is gone (row 215)");
  }
  return true;
}

void Session::log_boss_fight(Object& o, std::uint64_t now_us, bool end) {
  Object::FightLog& f = o.fight_log;
  if (!f.changed && !(end && f.said_at != 0)) return;
  if (!end && f.said_at != 0 && now_us - f.said_at < kBossFightLineUs) return;
  if (!end && f.said_at == 0) {
    f.said_at = stamp(now_us);  // the fight's first count: its first line 30 s from here
    return;
  }
  const std::uint32_t changes = f.turn + f.stun + f.finder + f.unready + f.other;
  log("boss fight: " + (o.actor.empty() ? std::string("a boss") : o.actor) + " in " + o.scene + ": owner changes " +
      std::to_string(changes) + " (turn " + std::to_string(f.turn) + ", stun " + std::to_string(f.stun) +
      ", finder " + std::to_string(f.finder) + ", unready " + std::to_string(f.unready) + ", other " +
      std::to_string(f.other) + "); stuns asked " + std::to_string(f.stuns_asked) + " given " +
      std::to_string(f.stuns_given) + ", refused: cooldown " + std::to_string(f.refused_cooldown) + ", owner hit " +
      std::to_string(f.refused_owner_hit) + ", ask pending " + std::to_string(f.refused_pending) +
      ", stunner unfit " + std::to_string(f.refused_unfit) + ", finish " + std::to_string(f.refused_finish) +
      "; refused stuns asked again: given " + std::to_string(f.again_given) + ", owner stunned too " +
      std::to_string(f.again_met) + ", lapsed " + std::to_string(f.again_lapsed) + "; kept with the owner " +
      std::to_string(f.kept_one_owner) +
      (f.kept_unreplayed != 0 ? " (no hit record, lost " + std::to_string(f.kept_unreplayed) + ")" : std::string()) +
      (end ? " (its end)" : "") +
      (config_.boss_one_owner ? "; one owner: hand-overs " + std::to_string(changes) + " (unfit " +
                                    std::to_string(f.unfit) + ", gone " + std::to_string(f.gone) + ", stun " +
                                    std::to_string(f.stun) + ", turns " + std::to_string(f.turn) + ")"
                              : std::string()));
  if (end) {
    f = Object::FightLog{};
    f.ended = true;  // no more lines in this finish
  } else {
    f.said_at = stamp(now_us);
    f.changed = false;
  }
}

// bsc-scenes-ledger (session.hpp BossLedger): what this message says of its sender's boss fight.
void Session::ledger_take(const Connection& c, const Message& message, std::uint64_t now_us) {
  if (c.number == 0) return;
  std::uint8_t boss = 0;
  const BossRoom* room = std::get_if<BossRoom>(&message);
  const BossScene* scene = std::get_if<BossScene>(&message);
  if (room != nullptr) {
    if (room->room >= kLedgerRooms) return;  // the eight dungeon bosses: BOSS_SCENE's index too
    boss = room->room;
  } else if (scene != nullptr) {
    boss = scene->boss;
  } else {
    return;
  }
  if (boss_ledger_closed_.count(boss) != 0) return;
  auto it = boss_ledger_.find(boss);
  if (it == boss_ledger_.end()) {
    if (room != nullptr && room->state == BossState::left) return;  // leaving starts no fight
    if (boss_ledger_.size() >= kMaxLedgers) return;
    it = boss_ledger_.emplace(boss, BossLedger{}).first;
  }
  BossLedger& l = it->second;
  const auto [player, fresh] = l.players.try_emplace(c.number);
  BossLedger::Mark& mark = player->second;
  if (room != nullptr) {
    if (!l.room) l.scene = room->scene;  // the dungeon's name, over a BOSS_SCENE's
    l.room = true;
    mark.room = true;
    // In the room or out of it, as of before the death (after it, the warp and the walk out change nothing).
    // First heard of after the death (a player who came in then): not in the fight either, unless its game says it
    // ran the fight's end.
    if (l.close_at == 0) mark.away = room->state == BossState::left;
    // (one whose own fight is already on, as a player back from a lost connection says it, is still judged.)
    else if (fresh) mark.away = room->state == BossState::in_room || room->state == BossState::left;
    if (room->state == BossState::intro_start || room->state == BossState::intro_end) mark.intro = true;
    if (room->state == BossState::defeated) mark.beaten = true;
    return;
  }
  if (l.scene.empty()) l.scene = scene->scene;
  switch (scene->kind) {
    case BossSceneKind::intro_start:
    case BossSceneKind::intro_end:
      mark.intro = true;
      break;
    case BossSceneKind::outro_start:
    case BossSceneKind::outro_end:
      mark.outro = true;
      if (l.close_at == 0) {
        l.death_at = stamp(now_us);
        l.close_at = l.death_at + kLedgerOutroMaxUs;
      }
      if (scene->kind == BossSceneKind::outro_end) l.close_at = std::min(l.close_at, now_us + kLedgerAfterEndUs);
      break;
  }
}

// bsc-scenes-fix-close-0144: with a room, only the players in the fight at its death are judged (Mark::away).
bool Session::ledger_in_fight(const BossLedger& l, const BossLedger::Mark& m) {
  return !l.room || m.outro || (m.room && !m.away);
}

// The "missing" line of one player, if its game left something unsaid. `says`: its last PLAYER_STATUS.
void Session::ledger_missing(std::uint8_t boss, const BossLedger& l, std::uint8_t number, const BossLedger::Mark& m,
                             std::uint8_t says, bool left) {
  std::string missing;
  const auto add = [&missing](const char* what) { missing += (missing.empty() ? "" : ", ") + std::string(what); };
  if (l.room && !m.intro) add("intro");
  if (!m.outro) add("outro");
  if (l.room && !m.beaten) add("beaten");
  if (missing.empty()) return;
  std::string why;  // for a missing outro: how long that player was in a cutscene at all
  if (!m.outro) {
    // in_cutscene is any event that holds that Link (a talk, an item get, the warp): only its length tells a scene.
    const std::string longest = std::to_string(m.scene_us / 1'000'000) + " s";
    why = (says & status::in_cutscene) != 0 ? " (still in a cutscene, " + longest
          : m.scene_us != 0                 ? " (in a cutscene or a talk for " + longest + " after the death, no end said"
                                            : " (no cutscene there since the death";
    if ((says & status::dead) != 0) why += ", dead";
    if ((says & status::loading) != 0) why += ", loading";
    why += ")";
  }
  log("boss end: " + (l.scene.empty() ? std::string("a boss") : l.scene) + " (boss " + std::to_string(boss) +
      "): missing " + missing + " from player " + std::to_string(number) + why + (left ? ", who left now" : ""));
}

// A player who leaves is dropped from every fight (its number may come back as someone else's). In a fight kept open
// only for a scene that still runs, it gets its line first: leaving is what a player does whose ending hangs.
void Session::ledger_left(const Connection& c, std::uint64_t now_us) {
  for (auto& [boss, l] : boss_ledger_) {
    const auto it = l.players.find(c.number);
    if (it == l.players.end()) continue;
    if (l.close_at != 0 && now_us >= l.close_at && ledger_in_fight(l, it->second)) {
      std::size_t players = 0;
      for (const auto& [number, m] : l.players) players += ledger_in_fight(l, m) ? 1 : 0;
      if (players >= 2) ledger_missing(boss, l, c.number, it->second, c.status, true);
    }
    l.players.erase(it);
  }
}

void Session::ledger_close(std::uint64_t now_us) {
  for (auto it = boss_ledger_.begin(); it != boss_ledger_.end();) {
    BossLedger& l = it->second;
    if (l.close_at == 0) {
      ++it;
      continue;
    }
    // What each player's game says of itself now (PLAYER_STATUS), for the wait below and the "missing" line.
    std::map<std::uint8_t, std::uint8_t> says;
    for (const auto& [id, c] : connections_) {
      const auto m = l.players.find(c.number);
      if (m == l.players.end()) continue;
      says[c.number] = c.status;
      if ((c.status & status::in_cutscene) != 0 && c.cutscene_since != 0) {
        const std::uint64_t from = std::max(c.cutscene_since, l.death_at);
        if (now_us > from) m->second.scene_us = std::max(m->second.scene_us, now_us - from);
      }
    }
    const auto in_fight = [&l](const BossLedger::Mark& m) { return ledger_in_fight(l, m); };
    std::size_t players = 0;
    bool still_plays = false;  // a player whose death scene still runs: its game says the end only once it is over
    for (const auto& [number, m] : l.players) {
      if (!in_fight(m)) continue;
      ++players;
      still_plays = still_plays || ((!m.outro || (l.room && !m.beaten)) && (says[number] & status::in_cutscene) != 0);
    }
    // fix-deku-tree-missing-outro-0152: one player skips the death scene (8 s), another watches it (47 s): the 30 s
    // after the first end were over before the second end could come, and the line called it missing.
    // While it runs, the close is always the settle time away, so its end's messages have that long after it.
    if (players >= 2 && still_plays) {
      l.wait_until = std::min(now_us + kLedgerSettleUs, l.death_at + kLedgerSceneMaxUs);
    }
    if (now_us < std::max(l.close_at, l.wait_until)) {
      ++it;
      continue;
    }
    if (players >= 2) {
      std::size_t intro = 0, outro = 0, beaten = 0;
      for (const auto& [number, m] : l.players) {
        if (!in_fight(m)) continue;
        intro += m.intro ? 1 : 0;
        outro += m.outro ? 1 : 0;
        beaten += m.beaten ? 1 : 0;
      }
      const std::size_t away = l.players.size() - players;
      const std::string head =
          "boss end: " + (l.scene.empty() ? std::string("a boss") : l.scene) + " (boss " + std::to_string(it->first) + ")";
      log(head + ": players " + std::to_string(players) + " intro " + std::to_string(intro) + " outro " +
          std::to_string(outro) + " beaten " + std::to_string(beaten) +
          (away != 0 ? " away " + std::to_string(away) : std::string()) + (l.room ? "" : " (no boss room: outro only)"));
      for (const auto& [number, m] : l.players) {
        if (!in_fight(m)) continue;
        ledger_missing(it->first, l, number, m, says[number], false);
      }
    }
    boss_ledger_closed_.insert(it->first);
    it = boss_ledger_.erase(it);
  }
}

void Session::ledger_forget() {
  boss_ledger_.clear();
  boss_ledger_closed_.clear();
}

bool Session::ask_handover(const ObjectId& oid, Object& o, ConnectionId to,
                           std::uint64_t now_us, std::string why) {
  auto target = connections_.find(to);
  if (!o.owner || target == connections_.end()) return false;
  if (o.possessed_by && *o.possessed_by != to) {  // Heroes vs Villains: the Villain keeps it until released
    o.candidate.reset();
    ++stats_.kept_by_possession;
    return false;
  }
  if (keeps_finish(o, to)) {
    o.candidate.reset();
    return false;
  }
  // Row 212 (gerudo-212): Gerudo Fortress's cell guards. Each rule above (an unfit or paused owner, a boss turn,
  // the hitter, the near rule, a chase) handed a guard to a game that only had a copy of it; when it died there,
  // that game's own cell logic ran the defeat event (its Link warped to the cell, a second key, the carpenter freed
  // there). One that a game's logic made goes only to such a game.
  if (!o.own_logic.empty() && !o.own_logic.contains(to)) {
    o.candidate.reset();
    ++stats_.kept_by_logic;
    return false;
  }
  Object::Ask ask;
  ask.to = to;
  ask.at = now_us;
  ask.why = std::move(why);
  o.ask = std::move(ask);
  o.candidate.reset();
  send(*o.owner, kChannelOwnership, HandoverAsk{oid, o.epoch, target->second.number});
  ++stats_.handover_asked;
  return true;
}

void Session::finish_handover(const ObjectId& oid, Object& o, const ObjectState* answer,
                              std::uint64_t now_us) {
  if (!o.ask || !o.owner) return;
  const ConnectionId to = o.ask->to;
  const std::int64_t hits_after_ask = o.ask->hits;
  const bool bomb = o.ask->bomb;
  const bool turn = o.ask->turn;
  const std::string why = o.ask->why + (answer ? "" : " (the owner did not answer)");
  o.ask.reset();
  // The player it was for left, changed scene or unloaded it meanwhile: the
  // owner keeps it. A bomb is a projectile, listed by nobody: its asker only
  // has to be in its scene still.
  if (bomb) {
    auto tc = connections_.find(to);
    if (tc == connections_.end() || tc->second.state != State::joined ||
        tc->second.scene != o.scene) {
      return;
    }
    // No answer: the owner's game keeps it (its Link holds it, or it has no
    // bomb hand-over). The asker drops its lift.
    if (!answer) {
      refuse_bomb(to, oid, &o, BombRefusal::kept);
      return;
    }
  } else if (!has_loaded(to, o)) {
    return;
  }
  if (answer) {
    // What the answer lacks (an owner that no longer has the actor sends
    // only the time) stays as last relayed.
    ObjectState s = *answer;
    if (o.last_state) {
      const ObjectState& old = *o.last_state;
      if (!s.position) s.position = old.position;
      if (!s.velocity) s.velocity = old.velocity;
      if (!s.rotation) s.rotation = old.rotation;
      if (!s.animation) s.animation = old.animation;
      if (!s.life) s.life = old.life;
      if (!s.fuse) s.fuse = old.fuse;  // a bomb's (BOMB_TAKE); enemies have none
      if (!s.slot) s.slot = old.slot;  // design-child-ids-0142 P1: its spawn's maker slot
    }
    stats_.keyed_dropped += KeepKeyed(o.last_state ? &*o.last_state : nullptr, s);  // protocol 18: 25-28
    // The answer's life is the owner's with every DAMAGE it had when it read
    // the ask (its pending replays included). What was passed on after the
    // ask it read later, and as a copy: taken off here, or the new owner
    // would get that life back.
    if (answer->life && s.life && hits_after_ask > 0) {
      s.life->life = static_cast<std::int32_t>(
          std::max<std::int64_t>(0, std::int64_t{s.life->life} - hits_after_ask));
    }
    o.last_state = std::move(s);
  }
  // A hit passed on to the old owner just before: its answer may have been
  // read before the game took the life off (an older game answers with the
  // life as read; no answer at all leaves the last sample). The new owner
  // must not get the life back.
  if (o.last_state && o.last_state->life && o.hit_base && o.hit_at != 0 &&
      now_us - o.hit_at <= config_.hit_window_us) {
    const std::int64_t cap = std::max<std::int64_t>(0, std::int64_t{*o.hit_base} - o.hit_sum);
    if (o.last_state->life->life > cap) o.last_state->life->life = static_cast<std::int32_t>(cap);
  }
  // Row 215: asked while it lived, answered in its finish (the answer's life 0, or the hits passed on after the
  // ask took the last of it): the owner's game keeps it, as a new ask would be refused now.
  if (!bomb && keeps_finish(o, to)) return;
  std::uint8_t old_owner = 0;
  if (auto it = connections_.find(*o.owner); it != connections_.end()) {
    old_owner = it->second.number;
  }
  const std::uint64_t hitter_changed_at = o.hitter_changed_at;
  change_owner(oid, o, to, old_owner, now_us, why);
  if (turn) o.hitter_changed_at = hitter_changed_at;  // a boss turn starts no hitter cooldown
}

void Session::change_owner(const ObjectId& oid, Object& o, std::optional<ConnectionId> next,
                           std::uint8_t old_owner, std::uint64_t now_us, const std::string& why) {
  if (o.boss || o.battle_manager) {  // (a plain pack's root: not logged, it can change often)
    std::string to = "nobody";
    if (next) {
      if (auto it = connections_.find(*next); it != connections_.end()) {
        to = "player " + std::to_string(it->second.number);
      }
    }
    log("hand-over: " + (o.actor.empty() ? std::string("an object") : o.actor) +
        (o.serial != 0 ? " (group " + std::to_string(o.serial) + ")" : std::string()) + " player " +
        std::to_string(old_owner) + " -> " + to + ": " + (why.empty() ? std::string("no reason given") : why));
  }
  if (o.boss && !o.root && o.owner && next && *o.owner != *next) {
    // fix-528 phase 1: the boss fight line's owner changes, by the rule that asked (ask_handover's why).
    Object::FightLog& f = o.fight_log;
    if (why.rfind("a turn", 0) == 0) {
      ++f.turn;
    } else if (why.rfind("a stun by a copy", 0) == 0) {
      ++f.stun;
    } else if (why.find("another player found it") != std::string::npos) {
      ++f.finder;
    } else if (why.find("unready") != std::string::npos) {
      ++f.unready;
    } else {
      ++f.other;
      if (why.rfind("its owner let go of it", 0) == 0) {
        ++f.gone;
      } else if (why.rfind("its owner is unfit", 0) == 0 || why.find("cutscene of its own") != std::string::npos) {
        ++f.unfit;
      }
    }
    if (config_.boss_one_owner && why.rfind("a stun by a copy", 0) == 0) {
      const auto to = connections_.find(*next);
      log("boss one owner: stun exception: " + (o.actor.empty() ? std::string("a boss") : o.actor) + " -> player " +
          (to != connections_.end() ? std::to_string(to->second.number) : std::string("?")) +
          " (a stun by a copy still hands it over until the owner applies stuns)");
    }
    f.changed = true;
  }
  o.previous_owner = o.owner;
  if (o.owner) o.gave_up[*o.owner] = stamp(now_us);
  if (next) o.gave_up.erase(*next);
  o.owner = next;
  o.last_owner = old_owner;
  ++o.epoch;
  o.changed_at = stamp(now_us);
  o.attack_ends = 0;  // design-boss-part-targets S1: counted per owner
  o.parts_join = false;  // 6a: the old owner's joined order; the new owner's samples say their own (join_hold stays)
  o.hitter_changed_at = o.changed_at;  // (finish_handover keeps the old one for a boss turn)
  o.owner_hit_at = 0;  // the new owner has not hit it yet
  o.event_hold_until = 0;  // issue 150: the after-event hold is the game's whose event began the fight, not a new owner's
  o.candidate.reset();
  o.ask.reset();
  o.orphan_since = 0;
  o.runs_since = 0;  // (failed_handover: the new owner's own time)
  o.listed_at = 0;
  if (next) o.chased_by.erase(*next);
  ++stats_.owner_changes;
  // The state first, then the news: the new owner has it before it starts.
  if (next && o.last_state) {
    send(*next, kChannelOwnership, HandoverState{old_owner, oid, o.epoch, *o.last_state});
  }
  announce_owner(oid, o);
}

// Native puppets phase 2 (docs/native-puppets.md "Lift a bomb, and stash it",
// docs/protocol.md "Bomb hand-over"). A game whose Link lifted the copy of
// another player's bomb asks for it. The first asker gets the HANDOVER_ASK to
// the owner; anyone else while it is in flight is refused (busy). A stash is
// the new owner's OBJECT_REMOVE with reason picked up: nothing here.
namespace {
bool is_shared_bomb(const std::string& actor) { return actor == "Item_Bomb"; }
}  // namespace

void Session::refuse_bomb(ConnectionId to, const ObjectId& oid, const Object* o,
                          BombRefusal why) {
  ++stats_.bomb_refused;
  send(to, kChannelOwnership, BombAnswer{oid, o ? o->epoch : std::uint16_t{0}, why});
}

void Session::on_bomb_take(ConnectionId id, Connection& c, const BombTake& m,
                           std::uint64_t now_us) {
  c.bomb_share = true;  // asking is taking part
  auto it = objects_.find(m.id);
  if (it == objects_.end()) {
    refuse_bomb(id, m.id, nullptr, BombRefusal::not_a_bomb);
    return;
  }
  Object& o = it->second;
  // The taker's own place must be known in the bomb's scene (a stray take
  // from a game with no scene or no fresh position never moves a bomb).
  if (!o.made || !o.projectile || o.removed || !o.owner || *o.owner == id ||
      !place_known_in(c, o.scene, now_us) || !is_shared_bomb(o.actor)) {
    refuse_bomb(id, m.id, &o, BombRefusal::not_a_bomb);
    return;
  }
  if (o.epoch != m.epoch) {
    refuse_bomb(id, m.id, &o, BombRefusal::stale);
    return;
  }
  if (o.ask) {
    refuse_bomb(id, m.id, &o, BombRefusal::busy);
    return;
  }
  auto oc = connections_.find(*o.owner);
  if (oc == connections_.end() || !oc->second.bomb_share) {
    refuse_bomb(id, m.id, &o, BombRefusal::kept);
    return;
  }
  ++stats_.bomb_takes;
  ask_handover(m.id, o, id, now_us, "a bomb taken (BOMB_TAKE)");
  if (o.ask) o.ask->bomb = true;
}

std::optional<ConnectionId> Session::bomb_heir(const Object& o, ConnectionId except) const {
  if (!is_shared_bomb(o.actor)) return std::nullopt;
  std::optional<ConnectionId> best;
  std::uint8_t best_number = 0;
  for (const auto& [cid, p] : connections_) {
    if (cid == except || p.state != State::joined || p.scene != o.scene || !p.bomb_share) continue;
    if (!best || p.number < best_number) {
      best = cid;
      best_number = p.number;
    }
  }
  return best;
}

// Fishing (issue 151, docs/objects.md "Fish and lures"). Each game says how
// near its own lure is to every fish it has loaded. A fish's AI only sees the
// lure of the game it runs in, so the fish belongs in the game whose lure is
// nearest: that game runs the approach, the bite, the fight and the catch.
void Session::on_fish_lure(Connection& c, const FishLure& m, std::uint64_t now_us) {
  c.lures.clear();
  for (const FishLureEntry& e : m.fish) {
    c.lures.emplace(e.id, e);
    auto it = objects_.find(e.id);
    if (it != objects_.end() && it->second.scene == c.scene) it->second.fish = true;
  }
  c.lures_at = stamp(now_us);
}

void Session::fish_owner(const ObjectId& oid, Object& o, ConnectionId owner, bool unfit,
                         std::uint64_t now_us) {
  // A game's claim on the fish: its lure in reach, from a fresh list. The
  // owner's hooked fish is kept longer: a late list must not free it.
  auto claim = [&](ConnectionId cid) -> std::optional<FishLureEntry> {
    const Connection& pc = connections_.at(cid);
    auto it = pc.lures.find(oid);
    if (pc.lures_at == 0 || now_us < pc.lures_at || it == pc.lures.end() ||
        it->second.distance_cm == kFishLureNone) {
      return std::nullopt;
    }
    FishLureEntry e = it->second;
    const bool hooked = cid == owner && (e.flags & fish_lure::hooked);
    // Only the owner's game runs the fish, so only its hooked counts.
    if (cid != owner) e.flags &= static_cast<std::uint8_t>(~fish_lure::hooked);
    const std::uint64_t keep = hooked ? config_.fish_hooked_stale_us : config_.fish_lure_stale_us;
    if (now_us - pc.lures_at > keep) return std::nullopt;
    return e;
  };
  // Lower is better: on the lure, then swimming at it, then the distance.
  auto rank = [](const FishLureEntry& e) {
    return (e.flags & fish_lure::hooked) ? 0 : (e.flags & fish_lure::drawn) ? 1 : 2;
  };
  auto mine = claim(owner);
  if (mine && (mine->flags & fish_lure::hooked)) {
    o.candidate.reset();  // kept, even while its game stands still (paused mid-fight)
    return;
  }
  if (unfit) mine.reset();  // a game that stands still has no lure to offer
  const double margin_cm = static_cast<double>(config_.fish_lure_margin_m) * 100.0;
  std::optional<ConnectionId> want;
  std::optional<FishLureEntry> best;
  std::uint8_t best_number = 0;
  for (ConnectionId other : o.present) {
    if (other == owner || !has_loaded(other, o)) continue;
    const Connection& pc = connections_.at(other);
    if (busy(pc)) continue;
    const auto theirs = claim(other);
    if (!theirs) continue;
    if (mine) {
      // Beats the owner: the same rank and clearly nearer, or a better
      // rank (drawn) and not clearly farther. A copy's AI may turn at a
      // far lure while the owner's fish is about to bite a near one.
      const double t = theirs->distance_cm;
      const double m = mine->distance_cm;
      const bool beats = rank(*theirs) == rank(*mine) ? t + margin_cm <= m
                         : rank(*theirs) < rank(*mine) ? t <= m + margin_cm
                                                       : false;
      if (!beats) continue;
    }
    if (!best || rank(*theirs) < rank(*best) ||
        (rank(*theirs) == rank(*best) &&
         (theirs->distance_cm < best->distance_cm ||
          (theirs->distance_cm == best->distance_cm && pc.number < best_number)))) {
      best = theirs;
      best_number = pc.number;
      want = other;
    }
  }
  if (!want) {
    o.candidate.reset();
    // An owner that stands still with no lure near anyone: as any object.
    if (unfit) {
      if (auto next = best_other(o, owner, true, now_us)) {
        ask_handover(oid, o, *next, now_us, "a fish's owner is unfit");
      }
    }
    return;
  }
  if (o.candidate != want) {
    o.candidate = want;
    o.candidate_since = now_us;
  }
  const bool settled =
      o.changed_at == 0 || now_us - o.changed_at >= config_.fish_lure_cooldown_us;
  if (settled && now_us - o.candidate_since >= config_.fish_lure_hold_us) {
    ++stats_.fish_to_lure;
    ask_handover(oid, o, *want, now_us, "a fish to the nearest lure");
  }
}

void Session::run_ownership(std::uint64_t now_us) {
  std::vector<ObjectId> ids;
  ids.reserve(objects_.size());
  for (const auto& entry : objects_) ids.push_back(entry.first);
  for (const ObjectId& oid : ids) {
    auto it = objects_.find(oid);
    if (it == objects_.end()) continue;
    Object& o = it->second;
    if (o.boss && !o.root) {
      // fix-528 phase 1: its fight's line every 30 s while it changes, and once at its finish.
      const bool finishing = boss_finishing(o);
      if (!finishing) o.fight_log.ended = false;  // (alive again: a refill for its next phase)
      if (!o.fight_log.ended && (o.fight_log.changed || (finishing && o.fight_log.said_at != 0))) {
        log_boss_fight(o, now_us, finishing);
      }
    }
    if (!o.owner) {
      adopt_ownerless(oid, o, now_us);  // (a game that lists it now may own it)
      continue;
    }
    if (o.removed) continue;
    const ConnectionId owner = *o.owner;
    auto owner_it = connections_.find(owner);
    if (owner_it == connections_.end()) continue;
    const Connection& oc = owner_it->second;

    if (o.orphan_since != 0) {
      if (now_us - o.orphan_since >= config_.orphan_us) {
        o.orphan_since = 0;
        drop_presence(owner, oc.number, oid, now_us);  // may forget it
      }
      continue;
    }
    if (o.ask) {
      if (now_us - o.ask->at >= config_.handover_answer_us) {
        ++stats_.handover_unanswered;
        finish_handover(oid, o, nullptr, now_us);
      }
      continue;
    }
    if (o.stun_retry.has_value() && retry_boss_stun(oid, o, now_us)) continue;
    if (o.projectile) continue;

    // Row 212: owned by a game whose logic did not make it (handed on before that game said so, or by an older
    // server's rules): back to a game whose logic did, when one can take it.
    if (!o.own_logic.empty() && !o.own_logic.contains(owner)) {
      if (auto keeper = logic_owner(o, owner, now_us)) {
        ++stats_.back_to_logic;
        ask_handover(oid, o, *keeper, now_us, "back to a game whose logic made it (row 212)");
      }
      continue;
    }

    // Row 306 (owner 0.12.0: "cuccos a player holds may still fall through that player on other screens"): the
    // game whose own Link holds it (grabbed_here on a non-boss: the hook's carry claim) takes it at once, fight or
    // not. Its game alone keeps it in that Link's hands; every other game shows its owner's. Its claim was a chase,
    // heard only out of a fight and past the hand-over cooldown: up to 12 s after the owner's own carry (its fight
    // lock), the other screens showed the owner's Cucco falling to the ground under the holder.
    if (auto holder = carry_owner(o, owner)) {
      if (ask_handover(oid, o, *holder, now_us, "its holder's Link carries it (row 306)")) ++stats_.carried_to_holder;
      continue;
    }

    // SH5 (design-boss-sync-adult1): a boss part with a player of its own (Morpha's tentacles). In its dying boss's
    // finish it goes to that boss's game, as the follow rule below sends every part (keeps_finish lets exactly this
    // ask through); a grab or slam in progress stays on its player; else part_owner. It never reaches the rules
    // below (follow, unfit, unready, pre-battle, orders, turns, grab, near, chase): a root's turn, stun or hit moves
    // the root only, never its parts.
    if (o.root && o.own_owner) {
      if (auto r = objects_.find(*o.root); r != objects_.end() && boss_finishing(r->second)) {
        if (r->second.owner && r->second.owner != o.owner && !r->second.ask && has_loaded(*r->second.owner, o)) {
          if (ask_handover(oid, o, *r->second.owner, now_us, "a part goes to its dying boss's game (row 215)")) {
            log_part_move(o, *r->second.owner, "dying boss");
          }
        }
        continue;
      }
      if (mid_attack(o, now_us)) {
        o.candidate.reset();
        continue;
      }
      // 6a: a join's hold ends once the root's bit is gone and no own part of it is mid-attack.
      if (auto r = objects_.find(*o.root); r != objects_.end() && r->second.join_hold && !r->second.parts_join) {
        bool busy_part = false;
        for (const ObjectId& id : r->second.members) {
          const auto m = objects_.find(id);
          if (m != objects_.end() && m->second.own_owner && !m->second.removed && mid_attack(m->second, now_us)) {
            busy_part = true;
          }
        }
        if (!busy_part) r->second.join_hold = false;
      }
      // design-boss-owner-model-0144 P4 (boss_parts_follow_root): the root's owner runs it, as a plain part.
      if (config_.boss_parts_follow_root && !group_wait(o)) {
        if (auto r = objects_.find(*o.root); r != objects_.end() && r->second.owner && has_loaded(*r->second.owner, o)) {
          const ConnectionId root_owner = *r->second.owner;
          if (root_owner != owner && !r->second.ask &&
              ask_handover(oid, o, root_owner, now_us, "a boss part follows its root's owner (one owner)")) {
            ++stats_.boss_part_moves;
            log_part_move(o, root_owner, "follows its root's owner");
          }
          continue;
        }
      }
      if (const auto pick = part_owner(o, owner, now_us); pick.to && *pick.to != owner) {
        std::string why = boss_parts::why_text(pick.why);
        if (pick.why == boss_parts::Why::owner_unfit) {
          const auto oc_it = connections_.find(owner);
          const auto r = objects_.find(*o.root);
          std::string unfit = "gone";
          if (oc_it != connections_.end()) {
            unfit = !has_loaded(owner, o)                                           ? "not loaded"
                    : r != objects_.end() && r->second.unready.contains(owner) ? "unready"
                                                                                 : unfit_why(oc_it->second, now_us);
          }
          why += " (" + unfit + ")";
        }
        if (ask_handover(oid, o, *pick.to, now_us, "a boss part to its own player (SH5)")) {
          ++stats_.boss_part_moves;
          log_part_move(o, *pick.to, why);
        }
      }
      continue;
    }

    // A group member goes where its root is, fight or not.
    if (o.root) {
      auto r = objects_.find(*o.root);
      if (r != objects_.end() && r->second.owner && r->second.owner != o.owner &&
          !r->second.ask && has_loaded(*r->second.owner, o)) {
        ask_handover(oid, o, *r->second.owner, now_us, "a group member follows its root's owner");
      }
      continue;
    }

    // An owner whose game stands still gives it up, fight or not; a boss's sooner (its AI fights its Link alone).
    // A boss also leaves an owner held in a cutscene of its own game (row 164 follow-up), for a game in none.
    const bool owner_cut = owner_in_own_cutscene(owner, oc, o, now_us);
    // design-boss-owner-model-0144 P1a (boss_one_owner): once a boss's fight began, only the unfit rule below (and
    // its owner leaving) moves it; the first-pick rules (unready, pre-battle finder, grab, near) are off.
    const bool fought = one_owner_fight(o, owner, now_us);
    if (unfit_owner(oc, now_us) || ((o.boss || in_fight(o, now_us)) && unfit_fight_owner(oc, now_us)) || owner_cut) {
      if (config_.boss_one_owner && o.boss) {
        if (keeps_busy(o, oc, owner_cut, now_us)) {
          o.candidate.reset();
          continue;
        }
      } else if (keeps_roll(o, oc, owner_cut, now_us)) {
        ++stats_.boss_kept_mid_roll;
        o.candidate.reset();
        continue;
      } else if (keeps_stun(o, oc, owner_cut, now_us)) {
        ++stats_.boss_kept_mid_stun;
        o.candidate.reset();
        continue;
      }
      std::optional<ConnectionId> next = o.fish ? std::nullopt : best_other(o, owner, true, now_us);
      if (owner_cut && next && connections_.at(*next).cutscene_since != 0) next.reset();  // its event: no better
      if (o.fish) {
        fish_owner(oid, o, owner, true, now_us);  // a hooked fish waits for it
      } else if (next) {
        // Row 189: a boss in its fight (its owner's game ready) never goes to a game whose boss has not begun
        // it (unready: every game's boss would go back to its wait before the fight). It waits for its owner,
        // or for a ready game; an owner that leaves still gives it on (next_owner: nobody else has it).
        // fix-ganon-intro-guest-black-0152: nor does any other enemy a game lists unready (Ganon's helpers, in a game with no
        // Ganon yet: it got a downed owner's and ended them for all). An order puzzle keeps its own rule (below).
        if (!puzzle_root(o) && !o.unready.contains(owner) && o.unready.contains(*next)) {
          ++stats_.boss_kept_from_unready;
        } else {
          const bool cut_only = owner_cut && !unfit_owner(oc, now_us) && !unfit_fight_owner(oc, now_us);
          if (cut_only) ++stats_.boss_from_cutscene;
          ask_handover(oid, o, *next, now_us,
                       cut_only ? std::string("its owner is held in a cutscene of its own (row 164 follow-up)")
                                : "its owner is unfit (" + unfit_why(oc, now_us) + ")");
        }
      }
      continue;
    }

    // A fish goes by the lures only (issue 151).
    if (o.fish) {
      fish_owner(oid, o, owner, false, now_us);
      continue;
    }

    // design-deku-scrubs-231-0144: an order puzzle's group (a non-boss root a game flags battle_manager: the Scrub
    // Brothers, whose one manager deals the pop-ups and attacks from its own Link). One game runs it; it moves only
    // from an owner whose Link is not in the fight (unready) to one whose is, or from an unfit owner (above). Never by
    // distance, a chase, a turn or a stun: each would put the brothers under another game's manager mid-try.
    if (puzzle_root(o)) {
      o.candidate.reset();
      if (o.unready.contains(owner)) {
        if (auto next = best_other(o, owner, true, now_us); next && !o.unready.contains(*next)) {
          ask_handover(oid, o, *next, now_us, "an order puzzle: its owner's Link left the fight (unready)");
        }
      }
      continue;
    }
    // A plain enemy whose new owner's game runs but never sampled it: nobody runs it, and every copy stands still.
    // On to another fit game near it, fight or not, each game once (no endless round). With none left its owner keeps
    // it, and the bars no longer hold (barred).
    if (!o.boss && !o.root && o.own_logic.empty() && failed_handover(o, oc, now_us)) {
      o.barred[owner] = now_us + config_.handover_bar_us;
      const auto next = best_other(o, owner, true, now_us);
      const auto near = next ? distance_to(connections_.at(*next), o, now_us) : std::nullopt;
      if (next && !o.barred.contains(*next) && near && *near <= config_.handover_chase_m) {
        if (ask_handover(oid, o, *next, now_us, "its owner never ran it (a failed hand-over)")) {
          ++stats_.handover_failed;
          log("hand-over failed: " + (o.actor.empty() ? std::string("an object") : o.actor) + ": player " +
              std::to_string(oc.number) + " sent no sample of it for " +
              std::to_string(config_.handover_failed_us / 1'000'000) + " s, on to player " +
              std::to_string(connections_.at(*next).number));
          continue;
        }
      }
    }

    // Row 303 (owner 0.12.0: "gohma getting stuck"): a boss still in its pre-battle wait in its owner's game
    // (Gohma on the ceiling, 'Pre_Battle_*') starts its fight only for a Link that game's AI perceives: its owner's.
    // Another player under it looked up at a copy that never dropped, for good (lane1 hs-gohma-downed
    // 20261120-085401: 'ours held Pre_Battle_Ceiling_Wait' 3 x 25 s), and no rule below moved it: that game's claim
    // (targeting, the hook's WaitsOnCeilingForLink) marks a fight, and a chase is heard only out of one. The player
    // whose copy claims it in that wait (held handover_chased_us) gets it, its game's AI finds its own Link and the
    // fight begins there, as for a solo player.
    // design-boss-softlocks-0144 4a: the finder may be unready (chased_by with_unready). A game is unready until it
    // played her intro (Dm_Deku_BossIn), and her find IS that intro: before the first look-up every game is unready,
    // so every finder was refused and she started only for her owner's Link. She waits in her owner's game too, so
    // nothing is lost (boss-copy-b's reason, a fight already running, does not hold before it). Above the unready rule,
    // which would give her to a ready game first; the finder is remembered so that rule does not take her back.
    if (o.boss && !fought && pre_battle(o)) {
      if (auto finder = chased_by(o, owner, now_us, true); finder && !hands_back_soon(o, *finder, now_us)) {
        if (ask_handover(oid, o, *finder, now_us, "its pre-battle wait: another player found it (row 303)")) {
          ++stats_.boss_to_finder;
          o.finder = *finder;
          o.finder_at = now_us;
        }
        continue;
      }
    }

    // A boss whose owner's game has not played its intro (unready: its boss
    // still in the pre-battle phase, Gohma on the ceiling) goes to a game
    // that has. Else that game's copy, which began the fight in its own
    // intro, is put back into the owner's pre-battle phase when the intro
    // ends, and its own AI asks the intro again: the copy stays at the intro
    // spot (boss-copy-b).
    // design-boss-softlocks-0144 4a: not while row 303 gave it to this owner, whose find is playing its intro there
    // (unready until that ends), at most boss_finder_intro_us: else a ready game took it back on the next tick and
    // the finder's fight never began. Nor does any rule below move it then (a nearer ready player, a chase).
    const bool to_finder = o.finder && o.ask && o.ask->to == *o.finder;  // its answer still on the way
    if (o.finder && ((o.finder != owner && !to_finder) || (o.finder == owner && !o.unready.contains(owner)) ||
                     config_.boss_finder_intro_us == 0 ||
                     now_us - o.finder_at >= config_.boss_finder_intro_us)) {
      o.finder.reset();
    }
    if (o.boss && !fought && o.unready.contains(owner)) {
      if (o.finder == owner) {
        ++stats_.boss_kept_for_finder;
        o.candidate.reset();
        continue;
      }
      if (auto next = best_other(o, owner, true, now_us); next && !o.unready.contains(*next)) {
        // fix-gohma-intro-twice-0152: not back to the game this rule took her from while her new owner's game plays her
        // Appear (unready, in its event or still in her wait before it): the old owner's own Appear ends first, so it
        // reads ready, and each hand-over back started the Appear again, by turns, in both games. At most
        // boss_finder_intro_us, as a finder's intro.
        const auto gave = o.gave_up.find(*next);
        if (gave != o.gave_up.end() && gave->second != 0 && now_us - gave->second < config_.boss_finder_intro_us &&
            (plays_event(o) || pre_battle(o))) {
          ++stats_.boss_kept_in_event;
          o.candidate.reset();
          continue;
        }
        if (ask_handover(oid, o, *next, now_us, "its owner's game has not begun the fight (unready: intro or event)")) {
          ++stats_.boss_to_ready;
        }
        continue;
      }
    }

    // Row 222 (twinrova-222-2, option C): a boss group whose root is a battle manager (object_presence::
    // battle_manager: Twinrova's Enemy_KotakeKoumeBattleManager, no BSA of its own) keeps its owner but for the rules
    // above (a paused, dead, loading or gone owner; an unready one), and takes no turns. Its own game's manager chose
    // the sisters' battle state from its own Link the whole fight, and a new owner's manager does not know that
    // state, so a turn, a hand-over by distance, a nearer player or a chase held a sister in an attack whose next
    // step never came. (Above the turn rule: a manager has no BSA today, so no attack end is read, but should a
    // game ever send one, it still does not turn.)
    if (orders_root(o)) {
      o.candidate.reset();
      continue;
    }

    // A boss in a fight takes turns: its AI fights only its owner's Link, so
    // every player gets it for a while (Phantom Ganon's ball, a charge, a
    // breath aimed at each in turn). Every other enemy too, among the players
    // near it, of the kinds the hook lists (takes_turns), under next_turn's caps (a mob would shuttle, report 138).
    if (o.boss || (config_.enemy_turns && !o.fish)) {
      TurnNote note;
      if (auto next = next_turn(o, owner, now_us, &note)) {
        ++(o.boss ? stats_.boss_turns : stats_.enemy_turns);
        // One line per turn (proof runs read it: a turn passes only at "its attack ended").
        const auto from = connections_.find(owner);
        const auto to = connections_.find(*next);
        if (o.boss && from != connections_.end() && to != connections_.end()) {  // (plain enemies: counted only)
          log("boss turns: " + (o.actor.empty() ? std::string("a boss") : o.actor) + " of player " +
              std::to_string(from->second.number) + ": " +
              (note.part_edge ? "a part's attack ended" : "its attack ended") + ": to player " +
              std::to_string(to->second.number) + " (turn " + std::to_string(stats_.boss_turns) + ")" +
              (note.per_turn > 1 ? " (attack " + std::to_string(note.attack_ends) + " of " +
                                       std::to_string(note.per_turn) + ")"
                                 : std::string()));
        }
        ask_handover(oid, o, *next, now_us, note.part_edge ? "a turn: a part's attack ended" : "a turn: its attack ended");
        if (o.ask) o.ask->turn = true;  // no hitter cooldown from a turn (hitter_changed_at)
        continue;
      }
    }

    // Never mid-attack (attack_hold_max_us): a grab or hold stays on the player it holds until it lets go.
    if (mid_attack(o, now_us)) {
      o.candidate.reset();
      continue;
    }

    // Row 232: a summoned piece of this boss (Dead Hand's hand) holds another game's own Link while its owner's game
    // is not held: his AI rises only for a grab in his own game, so that game takes him (once his attack in his
    // owner's game has ended, above). Two held games: he stays, and his turns pass him on.
    if (auto grabbed = fought ? std::nullopt : grab_owner(o, owner, now_us)) {
      if (ask_handover(oid, o, *grabbed, now_us, "its piece holds that game's Link (row 232)")) {
        ++stats_.boss_to_grabbed;
        const auto to = connections_.find(*grabbed);
        log("boss grab: " + (o.actor.empty() ? std::string("a boss") : o.actor) + " of player " +
            std::to_string(oc.number) + ": player " +
            std::to_string(to != connections_.end() ? to->second.number : 0) + " is held by its summoned piece");
      }
      continue;
    }

    // Issue 150 (lane-2 NEXT2-47): a boss in its owner's event (its intro: Gohma's 'C01'..'C03' after the owner's Link
    // found her on the ceiling, Dm_Deku_BossIn) stays there. Her fight starts in that game's event; a near player or
    // a chase took her mid-intro (another game's copy had found its own Link and claimed her), and the new owner's AI
    // chose again from her ceiling wait: every game, the owner's too once its event ended, went back to that wait,
    // and nobody's intro ever dropped her. Only the rules above (an unfit, unready, loading or gone owner; a turn,
    // which an event never ends) move it then.
    if (o.boss && plays_event(o)) {
      ++stats_.boss_kept_in_event;
      o.event_hold_until = now_us + config_.boss_after_event_hold_us;
      o.candidate.reset();
      continue;
    }
    // NEXT2-54: just out of that event (her fight's first moves, no hit yet) she stays too (boss_after_event_hold_us).
    if (o.boss && now_us < o.event_hold_until) {
      ++stats_.boss_kept_after_event;
      o.candidate.reset();
      continue;
    }

    // A boss in a fight: the player clearly nearer it than its owner (issue
    // 150). Its AI chases only its owner's Link, so the near one gets it.
    if (o.boss && config_.boss_near_hold_us != 0 && !fought && in_fight(o, now_us)) {
      std::optional<ConnectionId> want;
      const bool may = (o.changed_at == 0 ||
                        now_us - o.changed_at >= config_.boss_hitter_cooldown_us) &&
                       !owner_hit_lately(o, now_us);
      const auto theirs = may ? distance_to(oc, o, now_us) : std::nullopt;
      if (theirs) {
        double best = 0;
        for (ConnectionId other : o.present) {
          if (other == owner || !has_loaded(other, o)) continue;
          if (o.unready.contains(other)) continue;  // its boss has not begun the fight
          const Connection& pc = connections_.at(other);
          if (busy(pc)) continue;
          const auto mine = distance_to(pc, o, now_us);
          if (!mine || *mine > config_.boss_near_m ||
              *mine + config_.boss_near_margin_m > *theirs) {
            continue;
          }
          if (!want || *mine < best) {
            want = other;
            best = *mine;
          }
        }
      }
      if (!want) {
        o.candidate.reset();
      } else {
        if (o.candidate != want) {
          o.candidate = want;
          o.candidate_since = now_us;
        }
        if (now_us - o.candidate_since >= config_.boss_near_hold_us) {
          if (ask_handover(oid, o, *want, now_us, "a boss to the player near it (issue 150)")) ++stats_.boss_to_near;
        }
      }
      continue;
    }

    const bool settled =
        o.changed_at == 0 || now_us - o.changed_at >= config_.handover_cooldown_us;
    if (!settled || in_fight(o, now_us)) {
      o.candidate.reset();
      continue;
    }

    // Out of a fight: a game whose copy chases its own Link (issue 101). The
    // enemy's AI chases only its own game's Link, so that game is the only
    // one whose enemy goes where it should. A group's root takes its
    // members' chases as its own.
    if (auto chaser = chased_by(o, owner, now_us); chaser && !hands_back_soon(o, *chaser, now_us)) {
      ++stats_.handover_chased;
      ask_handover(oid, o, *chaser, now_us, "a copy chased its own player");
      continue;
    }

    // Out of a fight: the player who is the one near it, held for a while.
    std::optional<ConnectionId> want;
    const auto theirs = distance_to(oc, o, now_us);
    if (theirs) {
      double best = 0;
      for (ConnectionId other : o.present) {
        if (other == owner || !has_loaded(other, o)) continue;
        if (o.unready.contains(other)) continue;  // its boss has not begun the fight (boss-copy-b)
        if (barred(o, other, now_us)) continue;   // it failed to run it: the next nearest one
        const Connection& pc = connections_.at(other);
        if (busy(pc)) continue;
        const auto mine = distance_to(pc, o, now_us);
        if (!mine || *mine > config_.handover_near_m ||
            *mine + config_.handover_margin_m > *theirs) {
          continue;
        }
        if (!(*theirs > config_.handover_owner_far_m || *mine <= config_.handover_chase_m)) {
          continue;
        }
        if (!want || *mine < best) {
          want = other;
          best = *mine;
        }
      }
    }
    if (!want) {
      o.candidate.reset();
      continue;
    }
    if (o.candidate != want) {
      o.candidate = want;
      o.candidate_since = now_us;
    }
    if (now_us - o.candidate_since >= config_.handover_hold_us && !hands_back_soon(o, *want, now_us)) {
      ask_handover(oid, o, *want, now_us, "the near rule (a nearer player, out of a fight)");
    }
  }
}

std::optional<ConnectionId> Session::chased_by(const Object& o, ConnectionId owner,
                                               std::uint64_t now_us, bool with_unready) const {
  std::optional<ConnectionId> best;
  std::uint64_t best_since = 0;
  std::uint8_t best_number = 0;
  auto consider = [&](const Object& from) {
    for (const auto& [other, since] : from.chased_by) {
      if (other == owner || !has_loaded(other, o) || barred(o, other, now_us)) continue;
      // A boss whose intro has not played there (unready): its copy on the
      // ceiling looks at that Link, but as owner it would hold every game's
      // boss in its pre-battle phase (boss-copy-b). Row 303's pre-battle wait asks with_unready: her find there IS
      // the intro, so before it every game is unready (design-boss-softlocks-0144 4a).
      if (!with_unready && o.unready.contains(other)) continue;
      if (now_us < since || now_us - since < config_.handover_chased_us) continue;
      const Connection& pc = connections_.at(other);
      if (busy(pc)) continue;
      // The longest chase first, then the lower player number.
      if (!best || since < best_since || (since == best_since && pc.number < best_number)) {
        best = other;
        best_since = since;
        best_number = pc.number;
      }
    }
  };
  consider(o);
  for (const ObjectId& m : o.members) {
    if (auto it = objects_.find(m); it != objects_.end()) consider(it->second);
  }
  return best;
}

std::uint32_t Session::group_of(const Object& o) const {
  if (o.root) {
    auto r = objects_.find(*o.root);
    return r == objects_.end() ? 0 : r->second.serial;
  }
  return o.members.empty() ? 0 : o.serial;
}

ObjectOwner Session::owner_message(const ObjectId& oid, const Object& o) const {
  std::uint8_t owner = 0;
  if (o.owner) {
    auto it = connections_.find(*o.owner);
    if (it != connections_.end()) owner = it->second.number;
  }
  return ObjectOwner{oid, owner, o.epoch, group_of(o)};
}

// A group's fight is kept on its root alone (mark_fight and in_fight go to the root), so a member cut loose from it
// (its root forgotten, the member a root of its own, or moved to another root) keeps that fight lock as its own.
// Row 222 follow-up (twinrova-01112): Twinrova's manager and sisters leave every game at her merge; Twinrova, on her
// own again with no lock of her own, read "out of a fight" mid-fight and the chase rule (issue 101) moved her.
void Session::unlink(const ObjectId& oid, Object& o) {
  if (!o.root) return;
  auto r = objects_.find(*o.root);
  if (r != objects_.end()) {
    r->second.members.erase(oid);
    o.fight_until = std::max(o.fight_until, r->second.fight_until);
  }
  o.root.reset();
}

void Session::forget(Objects::iterator it) {
  const ObjectId oid = it->first;
  if (const Object::FightLog& f = it->second.fight_log;
      it->second.boss && !it->second.root && !f.ended && (f.changed || f.said_at != 0)) {
    log_boss_fight(it->second, 0, true);  // fix-528 phase 1: its end (now_us is not read for an end line)
  }
  unlink(oid, it->second);
  const std::set<ObjectId> members = std::move(it->second.members);
  const std::uint64_t group_fight_until = it->second.fight_until;
  objects_.erase(it);
  // What followed it is on its own again, still in the group's fight.
  for (const ObjectId& m : members) {
    auto mi = objects_.find(m);
    if (mi == objects_.end()) continue;
    mi->second.fight_until = std::max(mi->second.fight_until, group_fight_until);
    mi->second.root.reset();
    announce_owner(m, mi->second);
  }
}

void Session::announce_owner(const ObjectId& oid, const Object& o) {
  send_to_scene(o.scene, std::nullopt, kChannelOwnership, owner_message(oid, o));
}

void Session::on_voice(ConnectionId id, const Connection& c, VoiceFrame& m,
                       std::uint64_t now_us) {
  if (c.scene.empty()) {
    ++stats_.voice_unplaced;
    return;
  }
  m.player_number = c.number;  // the speaker, as set_sender writes it
  std::vector<std::uint8_t> bytes;
  if (encode(m, bytes) != Error::none) return;
  auto placed = [&](const Connection& p) {
    return p.position.has_value() &&
           !(now_us > p.position_at && now_us - p.position_at > config_.position_stale_us);
  };
  // The end of a talk spurt goes to the whole scene: a listener who walked
  // out of range mid-sentence stops at once instead of filling the gap.
  const bool end = (m.flags & voice::end) != 0;
  const bool ranged = config_.voice_range_m > 0.0f && !end && placed(c);
  for (auto& [other, o] : connections_) {
    if (other == id || o.state != State::joined || !same_place(o.scene, c.scene)) continue;  // either era
    if (end) {
      o.voices_heard.erase(c.number);
      actions_.push_back(SendAction{other, kChannelVoice, bytes});
      continue;
    }
    if (ranged && placed(o) && metres(*c.position, *o.position) > config_.voice_range_m) {
      ++stats_.voice_out_of_range;
      continue;
    }
    if (config_.voice_max_speakers > 0 && !o.voices_heard.contains(c.number)) {
      std::erase_if(o.voices_heard, [&](const auto& v) {
        return now_us > v.second && now_us - v.second > config_.voice_quiet_us;
      });
      if (o.voices_heard.size() >= config_.voice_max_speakers) {
        ++stats_.voice_capped;
        continue;
      }
    }
    o.voices_heard[c.number] = now_us;
    actions_.push_back(SendAction{other, kChannelVoice, bytes});
  }
  ++stats_.voice_relayed;
  ++stats_.relayed;
}

void Session::send_to_place(const std::string& scene, std::optional<ConnectionId> except,
                            std::uint8_t channel, const Message& m) {
  if (race_held(m)) return;
  std::vector<std::uint8_t> bytes;
  if (encode(m, bytes) != Error::none) return;
  for (const auto& [id, c] : connections_) {
    if ((except && same_game(id, *except)) || c.state != State::joined) continue;
    if (!same_place(c.scene, scene)) continue;
    actions_.push_back(SendAction{id, channel, bytes});
  }
}

void Session::send_to_scene(const std::string& scene, std::optional<ConnectionId> except,
                            std::uint8_t channel, const Message& m) {
  if (race_held(m)) return;
  std::vector<std::uint8_t> bytes;
  if (encode(m, bytes) != Error::none) return;
  for (const auto& [id, c] : connections_) {
    if ((except && same_game(id, *except)) || c.state != State::joined) continue;
    if (!scene.empty() && c.scene != scene) continue;
    actions_.push_back(SendAction{id, channel, bytes});
  }
}

std::optional<std::pair<std::uint8_t, std::uint16_t>> Session::object_owner(
    const ObjectId& id) const {
  auto it = objects_.find(id);
  if (it == objects_.end()) return std::nullopt;
  return std::make_pair(owner_message(id, it->second).owner, it->second.epoch);
}

std::optional<std::uint32_t> Session::object_group(const ObjectId& id) const {
  auto it = objects_.find(id);
  if (it == objects_.end()) return std::nullopt;
  return group_of(it->second);
}

bool Session::object_in_fight(const ObjectId& id, std::uint64_t now_us) const {
  auto it = objects_.find(id);
  return it != objects_.end() && in_fight(it->second, now_us);
}

void Session::on_lobby(ConnectionId id, const LobbyAction& a, std::uint64_t now_us) {
  // design-perma-ban-0144 Phase 3: on a server with no hosting game (the official game) an admin id's game has the
  // host's Lobby powers; its bans are kept, as the console's.
  const bool admin = !hosts_rules(id) && is_admin_game(id);
  if (!hosts_rules(id) && !admin) {
    ++stats_.lobby_refused;
    send(id, kChannelSession, LobbyResult{a.action, a.target, LobbyResultCode::not_host});
    return;
  }
  if (admin) ++stats_.lobby_admin_actions;
  if (const auto result = apply_lobby(a, id, now_us, admin ? "an admin" : "the host")) {
    send(id, kChannelSession, LobbyResult{a.action, a.target, *result});
  }
}

std::optional<LobbyResultCode> Session::apply_lobby(const LobbyAction& a, std::optional<ConnectionId> actor,
                                                    std::uint64_t now_us, const char* by) {
  using Code = LobbyResultCode;
  const auto answer = [](Code result) { return std::optional<Code>(result); };
  const std::optional<ConnectionId> target = connection_of(a.target);
  if (!target) {
    return answer(LobbyResultCode::no_player);
  }
  if (actor && same_game(*target, *actor)) {  // the host, or a split-screen seat of its own game
    return answer(LobbyResultCode::is_host);
  }
  Connection& t = connections_.at(*target);
  const std::string key = lobby_id(t);
  const std::string who = "player " + std::to_string(t.number) + " (" + t.nickname + ")";
  if (a.action == LobbyActionKind::kick || a.action == LobbyActionKind::ban) {
    const bool ban = a.action == LobbyActionKind::ban;
    // A kicked player is asked about again (a let-in holds for the hosting, not past a kick); "always" stays.
    allowed_ids_.erase(key);
    // design-perma-ban-0144 Phase 2: a kick or a ban ends "known" (asked about again after a ban); a newcomer banned
    // from a dedicated server's console counts toward closing its newcomers door (before it is forgotten).
    if (!t.parent) {
      if (ban && (!actor || is_admin_game(*actor))) note_newcomer_ban(t, now_us);
      known_->forget(t.id_p);
    }
    // fix-public-kick-ban-0144: what the player cannot change goes with its key: a relayed guest's source tag, and
    // a direct guest's address (never this PC's own, 127.x: an old relay's guests or the host's own game). In a
    // private game a keyed player's address is not kept (a housemate with their own key still gets in, as before);
    // in a public game, and for a player without a key, it is. A seat goes by its game's key and seat alone.
    const bool own_address = t.address && (ipv4_of(*t.address) >> 24) == 127;
    if (ban) {
      // design-perma-ban-0144: kept in the host's list (every id seen of that player: player id, PC, proven Steam
      // account, old key, network) when the console or a game on the server's own PC bans. A seat, a hand-over host's
      // ban (not their list), or nothing to keep it by: this session only, as before.
      std::size_t kept = 0;
      if (!t.parent && ban_kept_by(actor)) {
        kept = bans_->add_ban(ban_candidate(t, t.player_key), t.nickname, today());
        if (kept != 0) log("ban " + std::to_string(kept) + " kept: " + who);
      }
      if (kept == 0) {
        banned_ids_.insert(key);
        if (!t.parent && !t.source.empty()) banned_sources_.insert(t.source);
        if (!t.parent && t.address && !own_address && (config_.public_game || !t.player_key)) {
          banned_addresses_.insert(*t.address);
        }
      }
    } else if (config_.public_game) {
      // A public game's kick holds the player out for kick_hold_us (it was straight back with a new key or name).
      const std::uint64_t until = now_us + config_.kick_hold_us;
      const auto hold = [&](const std::string& k) {
        if (kick_holds_.size() < kMaxKickHolds || kick_holds_.contains(k)) kick_holds_[k] = until;
      };
      hold(key);
      if (!t.parent && !t.source.empty()) hold(t.source);
      if (!t.parent && t.address && !own_address) hold("a:" + std::to_string(*t.address));
    }
    if (t.parent) {
      // A split-screen seat: its game stays; it is told its seat left (the
      // others get PLAYER_LEFT from remove_player).
      send(*t.parent, kChannelSession, PlayerLeft{t.number, LeaveReason::kicked});
    } else {
      // REFUSED first, so the game knows not to join again, then the close;
      // the others get PLAYER_LEFT, kicked. fix-owner-online-kick-rejoin-loop-0152: the game taken out is told who
      // and why too (its REFUSED alone said "the host took you out" for the server's own kicks as well).
      say_to(*target, std::string(ban ? "you were banned by " : "you were kicked by ") + by);
      send(*target, kChannelSession, Refused{ban ? RefuseReason::banned : RefuseReason::kicked});
      actions_.push_back(DisconnectAction{*target});
    }
    const std::string name = t.nickname;
    remove_player(*target, LeaveReason::kicked, now_us,
                  std::string(ban ? "banned by " : "kicked by ") + by);
    // fix-public-automod-0144: every game sees who took whom out, and why (a game before 0.15.0: only "left").
    say_to_all(name + (ban ? " was banned by " : " was kicked by ") + by);
    ++stats_.lobby_done;
    return answer(LobbyResultCode::done);
  }
  std::uint8_t bit = lobby_mute::voice;
  bool on = true;
  switch (a.action) {
    case LobbyActionKind::mute_voice: break;
    case LobbyActionKind::unmute_voice: on = false; break;
    case LobbyActionKind::mute_chat: bit = lobby_mute::chat; break;
    case LobbyActionKind::unmute_chat: bit = lobby_mute::chat; on = false; break;
    default: return std::nullopt;  // kick and ban above; the codec takes nothing else
  }
  const std::uint8_t before = lobby_mutes_of(t);
  const std::uint8_t after = on ? static_cast<std::uint8_t>(before | bit)
                                : static_cast<std::uint8_t>(before & ~bit);
  if (after == before) {
    return answer(LobbyResultCode::unchanged);
  }
  if (after == 0) {
    lobby_mutes_.erase(key);
  } else {
    lobby_mutes_[key] = after;
  }
  send_to_scene({}, std::nullopt, kChannelSession, LobbyMutes{t.number, after});
  ++stats_.lobby_done;
  log(who + (on ? " muted" : " unmuted") + (bit == lobby_mute::voice ? " (voice)" : " (chat)") + " by " + by);
  return answer(LobbyResultCode::done);
}

// fix-public-automod-0144: the server moderates a public or dedicated game by itself (nobody may be there to kick).
ConnectionId Session::game_of(ConnectionId id) const {
  const auto it = connections_.find(id);
  return it != connections_.end() && it->second.parent ? *it->second.parent : id;
}

void Session::say_to(ConnectionId id, const std::string& text) {
  std::string line = text;
  if (line.size() > 190) {  // (kMaxChatChars characters: cut at a whole UTF-8 character)
    std::size_t n = 190;
    while (n > 0 && (static_cast<unsigned char>(line[n]) & 0xC0) == 0x80) --n;
    line.resize(n);
  }
  send(id, kChannelSession, Chat{kPlayerSelf, std::move(line)});
}

void Session::say_to_all(const std::string& text) {
  log("said to all: " + text);
  for (const auto& [id, c] : connections_) {
    if (c.state == State::joined && !c.parent) say_to(id, text);
  }
}

void Session::note_refused(Connection& c, const char* what, std::uint64_t now_us) {
  if (!self_moderated() || config_.auto_kick_refusals == 0 || c.state != State::joined) return;
  if (c.refusals == 0 || now_us - c.refusals_since >= config_.auto_kick_window_us) {
    c.refusals = 0;
    c.refusals_since = now_us;
  }
  if (++c.refusals >= config_.auto_kick_refusals && c.auto_kick_why.empty()) {
    c.auto_kick_why = std::string("too many refused ") + what;
  }
}

void Session::run_auto_kicks(std::uint64_t now_us) {
  // design-perma-ban-0144: a player in whose proven Steam way matched a kept ban (take_probe) goes as banned.
  std::vector<ConnectionId> banned_out;
  for (auto& [id, c] : connections_) {
    if (!c.ban_out) continue;
    c.ban_out = false;
    if (c.state == State::joined && !c.parent && !(!config_.dedicated && host_ && same_game(id, *host_))) {
      banned_out.push_back(id);
    }
  }
  for (const ConnectionId id : banned_out) {
    ++stats_.lobby_banned;
    say_to(id, "you were banned by the host");
    send(id, kChannelSession, Refused{RefuseReason::banned});
    actions_.push_back(DisconnectAction{id});
    const std::string name = connections_.at(id).nickname;
    remove_player(id, LeaveReason::kicked, now_us, "banned: its Steam account is on the host's ban list");
    say_to_all(name + " was banned by the host");
  }
  std::vector<std::pair<ConnectionId, std::string>> due;
  for (auto& [id, c] : connections_) {
    if (c.auto_kick_why.empty()) continue;
    if (c.state == State::joined) due.emplace_back(game_of(id), c.auto_kick_why);
    c.auto_kick_why.clear();
  }
  for (const auto& [game, why] : due) {
    const auto it = connections_.find(game);
    if (it == connections_.end() || it->second.state != State::joined) continue;  // (out already: two seats' kicks)
    if (!config_.dedicated && host_ && same_game(game, *host_)) {
      log("the server would kick the host's own game (" + why + "): it is the host's, so it stays");
      continue;
    }
    ++stats_.auto_kicks;
    const std::string by = "the server (" + why + ")";
    apply_lobby(LobbyAction{LobbyActionKind::kick, it->second.number}, std::nullopt, now_us, by.c_str());
  }
}

void Session::run_votes(std::uint64_t now_us) {
  std::erase_if(vote_starts_, [&](const auto& s) { return now_us - s.second >= kVoteStartEveryUs; });
  for (auto it = votes_.begin(); it != votes_.end();) {
    const auto target = connections_.find(it->first);
    if (target == connections_.end() || target->second.state != State::joined ||
        target->second.number != it->second.number) {
      it = votes_.erase(it);  // (the player left: nothing to say)
      continue;
    }
    if (now_us >= it->second.until) {
      say_to_all("the vote to kick " + target->second.nickname + " ran out");
      it = votes_.erase(it);
      continue;
    }
    ++it;
  }
}

void Session::on_vote_kick(ConnectionId id, Connection& c, const std::string& text, std::uint64_t now_us) {
  const ConnectionId voter = game_of(id);
  const auto refuse_vote = [&](const std::string& why) {
    ++stats_.votes_refused;
    say_to(voter, why);
  };
  if (!self_moderated()) {
    refuse_vote("/votekick is for public games: here the host kicks (ask them)");
    return;
  }
  // The player: its number, or its name (as the list shows it).
  std::string want = text.size() > 9 ? text.substr(9) : std::string();
  while (!want.empty() && (want.front() == ' ' || want.front() == '\t')) want.erase(want.begin());
  while (!want.empty() && (want.back() == ' ' || want.back() == '\t' || want.back() == '\r')) want.pop_back();
  std::optional<ConnectionId> target;
  if (!want.empty() && want.size() <= 3 && want.find_first_not_of("0123456789") == std::string::npos) {
    const int n = std::stoi(want);
    if (n >= 1 && n <= 255) target = connection_of(static_cast<std::uint8_t>(n));
  } else if (!want.empty()) {
    for (const auto& [other, oc] : connections_) {
      if (oc.state == State::joined && name_key(oc.nickname) == name_key(want)) target = other;
    }
  }
  if (!target) {
    refuse_vote(want.empty() ? "type /votekick and the player's name or number"
                             : "/votekick: nobody here is called " + want);
    return;
  }
  const ConnectionId game = game_of(*target);
  if (game == voter) {
    refuse_vote("/votekick: that is your own game");
    return;
  }
  if (!config_.dedicated && host_ && same_game(game, *host_)) {
    refuse_vote("/votekick: the host's game cannot be voted out");
    return;
  }
  const Connection& t = connections_.at(game);
  // Who may vote: every other game in (a game's split-screen seats are one vote), never the target's. Games from one
  // source (relay tag, else address; review-0144-bz) are one vote: a griefer's second game on the same PC is no
  // second vote, and cannot vote an honest player out of a small game alone.
  const auto voice_of = [&](ConnectionId g) {
    const Connection& oc = connections_.at(g);
    if (!oc.source.empty()) return oc.source;
    if (oc.address && (ipv4_of(*oc.address) >> 24) != 127) return "a:" + std::to_string(*oc.address);
    return "g:" + std::to_string(g);
  };
  std::set<ConnectionId> games;
  std::set<std::string> voices;
  // design-bot-flood-0144: fresh games from many addresses cannot vote a player out: only a known player, or one in for
  // vote_min_in_us, has a vote, and the majority is of those.
  const std::string minutes = std::to_string((config_.vote_min_in_us + 59'999'999) / 60'000'000) + " minutes";
  // (review-0144-fp) the host's game, one on the server's PC and an admin's are never fresh bots: they vote at once.
  const auto may_vote = [&](ConnectionId g) {
    return !new_player_game(g) || now_us - connections_.at(g).in_since >= config_.vote_min_in_us;
  };
  if (!may_vote(voter)) {
    refuse_vote("/votekick: you can vote once you have been in this game for " + minutes);
    return;
  }
  for (const auto& [other, oc] : connections_) {
    if (oc.state == State::joined && !oc.parent && other != game && may_vote(other)) {
      games.insert(other);
      voices.insert(voice_of(other));
    }
  }
  if (voices.size() < 2) {
    refuse_vote("/votekick: a vote needs at least 2 other players who have been in the game for " + minutes);
    return;
  }
  const std::size_t needed = std::max<std::size_t>(2, voices.size() / 2 + 1);
  auto vote = votes_.find(game);
  if (vote == votes_.end()) {
    // One start per 2 min per source: coming back under a new connection does not start another.
    const std::string starter = voice_of(voter);
    if (const auto s = vote_starts_.find(starter); s != vote_starts_.end() && now_us - s->second < kVoteStartEveryUs) {
      refuse_vote("/votekick: you started a vote a short while ago: wait " +
                  std::to_string((kVoteStartEveryUs - (now_us - s->second)) / 1'000'000 + 1) + " s");
      return;
    }
    vote_starts_[starter] = now_us;
    ++stats_.votes_started;
    vote = votes_.emplace(game, KickVote{t.number, {}, now_us + kVoteWindowUs}).first;
  } else if (vote->second.voters.contains(voter)) {
    refuse_vote("/votekick: your vote is in already");
    return;
  }
  vote->second.voters.insert(voter);
  std::set<std::string> said_yes;
  for (const ConnectionId g : vote->second.voters) {
    if (games.contains(g)) said_yes.insert(voice_of(g));
  }
  const std::size_t votes = said_yes.size();
  const std::string count = std::to_string(votes) + " of " + std::to_string(needed);
  const std::string name = t.nickname;
  const std::uint8_t number = t.number;
  if (votes >= needed) {
    votes_.erase(vote);
    ++stats_.votes_passed;
    say_to_all(name + " was voted out (" + count + " votes)");
    apply_lobby(LobbyAction{LobbyActionKind::kick, number}, std::nullopt, now_us, "a vote");
    return;
  }
  if (votes == 1) {
    say_to_all(connections_.at(voter).nickname + " started a vote to kick " + name + ": " + count +
               " votes. To agree, type /votekick " + std::to_string(number) + " within 60 s");
  } else {
    say_to_all("vote to kick " + name + ": " + count + " votes");
  }
  (void)c;
}

std::string Session::admin(std::string_view line, std::uint64_t now_us) {
  std::vector<std::string> w;
  for (std::size_t i = 0; i < line.size();) {
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
    std::size_t j = i;
    while (j < line.size() && line[j] != ' ' && line[j] != '\t' && line[j] != '\r') ++j;
    if (j > i) w.emplace_back(line.substr(i, j - i));
    i = j;
  }
  const std::string help =
      "commands: /players, /kick N, /ban N, /bans, /unban N, /mute N voice|chat, /unmute N voice|chat, "
      "/kicknew N (minutes), /newcomers on|off|auto, /admin N, /admins, /unadmin N";
  if (w.empty()) return help;
  const auto number = [&](std::size_t at) -> std::optional<std::uint8_t> {
    if (w.size() <= at || w[at].empty() || w[at].size() > 3 ||
        w[at].find_first_not_of("0123456789") != std::string::npos) {
      return std::nullopt;
    }
    const int n = std::stoi(w[at]);
    if (n < 1 || n > 255) return std::nullopt;
    return static_cast<std::uint8_t>(n);
  };
  const auto said = [](std::optional<LobbyResultCode> r) -> std::string {
    if (!r) return "not done";
    switch (*r) {
      case LobbyResultCode::done: return "done";
      case LobbyResultCode::no_player: return "no player with that number";
      case LobbyResultCode::unchanged: return "it was so already";
      default: return "not done";
    }
  };
  if (w[0] == "/players") {
    std::string out = std::to_string(player_count()) + " player(s)";
    for (const auto& [id, c] : connections_) {
      if (c.state != State::joined) continue;
      std::string key = lobby_id(c);
      if (key.rfind("k:", 0) == 0 && key.size() > 14) key = key.substr(0, 14);   // (a short key id: k: + 12 hex)
      out += "\n  " + std::to_string(c.number) + "  " + c.nickname + "  " + key +
             (host_ && *host_ == id ? "  (hosts the save)" : "");
    }
    return out;
  }
  if ((w[0] == "/kick" || w[0] == "/ban") && number(1)) {
    const auto kind = w[0] == "/ban" ? LobbyActionKind::ban : LobbyActionKind::kick;
    return w[0].substr(1) + " " + w[1] + ": " + said(apply_lobby(LobbyAction{kind, *number(1)}, std::nullopt, now_us,
                                                                 "the server"));
  }
  if ((w[0] == "/mute" || w[0] == "/unmute") && number(1) && w.size() == 3 && (w[2] == "voice" || w[2] == "chat")) {
    const bool on = w[0] == "/mute";
    const auto kind = w[2] == "voice" ? (on ? LobbyActionKind::mute_voice : LobbyActionKind::unmute_voice)
                                      : (on ? LobbyActionKind::mute_chat : LobbyActionKind::unmute_chat);
    return w[0].substr(1) + " " + w[1] + " " + w[2] + ": " +
           said(apply_lobby(LobbyAction{kind, *number(1)}, std::nullopt, now_us, "the server"));
  }
  if (w[0] == "/newcomers" && w.size() <= 2) {
    const std::string door = newcomers_admin(w, now_us);
    if (!slow_mode(now_us)) return door + "; slow mode: off";
    return door + "; slow mode: on for " + std::to_string((slow_until_ - now_us + 59'999'999) / 60'000'000) +
           " more minutes, one new player a minute (/newcomers auto ends it)";
  }
  if (w[0] == "/kicknew") return kick_new(w, std::nullopt, now_us, "the server");
  if ((w[0] == "/admins" && w.size() == 1) || ((w[0] == "/admin" || w[0] == "/unadmin") && w.size() == 2 && number(1))) {
    return admins_admin(w);
  }
  if (w[0] == "/bans" || (w[0] == "/unban" && w.size() == 2 && !w[1].empty() && w[1].size() <= 4 &&
                          w[1].find_first_not_of("0123456789") == std::string::npos)) {
    return ban_admin(w);
  }
  if (w[0] == "/unban" && w.size() == 2) {
    std::string want = w[1];
    if (want.rfind("k:", 0) != 0) want = "k:" + want;
    if (want.size() < 2 + 8 || want.find_first_not_of("0123456789abcdef", 2) != std::string::npos) {
      return "unban: give the key id /players or the bans file shows (8 or more of its hex digits)";
    }
    std::vector<std::string> gone;
    for (const std::string& id : banned_ids_) {
      if (id.rfind(want, 0) == 0) gone.push_back(id);
    }
    if (gone.size() != 1) return gone.empty() ? "unban: no ban with that key id" : "unban: more than one ban starts so";
    banned_ids_.erase(gone[0]);
    log("a ban was lifted by the server (" + gone[0].substr(0, 14) + ")");
    return "unban: done";
  }
  return help;
}

std::uint8_t Session::lobby_mutes_of(const Connection& c) const {
  if (lobby_mutes_.empty()) return 0;
  const auto it = lobby_mutes_.find(lobby_id(c));
  return it == lobby_mutes_.end() ? 0 : it->second;
}

std::string Session::lobby_id(const std::string& nickname, const std::optional<PlayerKey>& key,
                              std::optional<ConnectionId> parent, std::uint8_t seat) const {
  if (parent) {
    const auto it = connections_.find(*parent);
    if (it == connections_.end()) return "n:" + name_key(nickname);
    const Connection& game = it->second;
    return lobby_id(game.nickname, game.player_key, std::nullopt, 0) + "/seat" + std::to_string(seat);
  }
  if (!key) return "n:" + name_key(nickname);
  static constexpr char kHex[] = "0123456789abcdef";
  std::string id = "k:";
  for (const std::uint8_t b : *key) {
    id += kHex[b >> 4];
    id += kHex[b & 15];
  }
  return id;
}

std::string Session::lobby_id(const Connection& c) const {
  return lobby_id(c.nickname, c.player_key, c.parent, c.seat);
}

std::int32_t Session::today() const {
  if (config_.today) return config_.today();
  using namespace std::chrono;
  return static_cast<std::int32_t>(duration_cast<hours>(system_clock::now().time_since_epoch()).count() / 24);
}

BanCandidate Session::ban_candidate(const Connection& c, const std::optional<PlayerKey>& key) const {
  BanCandidate who;
  if (c.parent) return who;   // (a seat has no id of its own: its game's ban, or this seat for this session)
  if (!c.id_p.empty()) {
    who.p = c.id_p;
    who.pcs = c.id_pcs;   // (the server's own PC's parts were never taken in: rule 1)
    if (c.old_key_proof) {
      const IdPublicKey host = ids_->public_key();
      const OldKeyTag proof = *c.old_key_proof;
      const JoinNonce nonce = c.id_nonce;
      const KeyShare client = c.id_client_share, server = c.id_server_share;
      who.old_proof = [=](const std::string& hk_hex) {
        OldKeyTag hk{};
        if (hk_hex.size() != hk.size() * 2) return false;
        for (std::size_t i = 0; i < hk.size(); ++i) {
          const auto v = [](char ch) { return ch <= '9' ? ch - '0' : ch - 'a' + 10; };
          hk[i] = static_cast<std::uint8_t>((v(hk_hex[2 * i]) << 4) | v(hk_hex[2 * i + 1]));
        }
        return old_key_proof(hk, host, nonce, client, server) == proof;
      };
    }
  } else if (key) {
    who.k = id_hex(old_key_hk(ids_->public_key(), *key));   // an old game's raw key, as the list keeps it (hk)
  }
  // A Steam account the host's own helper named (Steam proved it), never one a game claims.
  if (c.address && ipv4_of(*c.address) == 0x7f000001u && c.port) {
    if (const auto it = steam_members_.find(*c.port); it != steam_members_.end() && it->second != 0) {
      who.m = steam_hash(*ids_, it->second);
    }
  }
  // The network: a relayed guest's source tag, or a direct guest's address (never this PC's own, 127.x), hashed.
  if (c.source.rfind("s:", 0) == 0) {
    who.net = ids_->keyed_hex("net", std::span<const std::uint8_t>(
                                         reinterpret_cast<const std::uint8_t*>(c.source.data()), c.source.size()));
  } else if (c.source.empty() && c.address && (ipv4_of(*c.address) >> 24) != 127) {
    const std::uint32_t a = ipv4_of(*c.address);
    const std::uint8_t b[4] = {static_cast<std::uint8_t>(a >> 24), static_cast<std::uint8_t>(a >> 16),
                               static_cast<std::uint8_t>(a >> 8), static_cast<std::uint8_t>(a)};
    who.net = ids_->keyed_hex("net", b);
  }
  return who;
}

bool Session::ban_gate(ConnectionId id, Connection& c, const Hello& hello, const std::optional<PlayerKey>& key,
                       bool approved, std::uint64_t now_us) {
  if (c.parent) return true;   // (a seat: its game passed)
  // design-perma-ban-0144 Phase 2, a dedicated server (nobody to ask): with a ban kept, an old game (it cannot prove
  // who it is) is refused as another version (4.5); and while the newcomers door is closed, only regulars come in.
  if (config_.dedicated) {
    if (config_.host_identity && c.id_p.empty() && bans_->bans() != 0) {
      ++stats_.old_games_refused;
      refuse_version(id, c, RefuseReason::wrong_coop_version, now_us,
                     "an older game cannot prove who it is (this server keeps bans)", hello);
      return false;
    }
    if (!newcomers_open(now_us) && !known_->regular(c.id_p, today())) {
      ++stats_.newcomers_refused;
      refuse(id, c, RefuseReason::not_let_in, now_us, "newcomers wait: the door is closed for now");
      return false;
    }
  }
  if (bans_->entries() == 0) return true;
  // 1. The host's own PC is never matched or written down (its parts never reach the candidate); a game on it is
  // known by its player id alone. An empty server window with a kept list: only a game on the host's PC comes first.
  if (!c.own_pc && !config_.dedicated && player_count() == 0 && bans_->bans() != 0 && !config_.own_pc.empty()) {
    ++stats_.host_not_in;
    refuse(id, c, RefuseReason::not_let_in, now_us, "the host is not in yet (this server keeps a ban list)");
    return false;
  }
  const BanMatch m = bans_->check(ban_candidate(c, key), today(), config_.public_game || config_.dedicated);
  if (m.verdict == BanVerdict::banned) {
    ++stats_.lobby_banned;
    note_turned_away(c, hello.nickname, m);   // (Phase 3: the Banned players page's row, Let in anyway)
    tell_turned_away(hello.nickname, m);
    refuse(id, c, RefuseReason::banned, now_us, "ban " + std::to_string(m.number) + " (" + m.why + ")");
    return false;
  }
  if (m.verdict != BanVerdict::ask || approved) return true;
  ++stats_.bans_asked;
  const std::string banned = m.name + ", banned " + (m.date.size() == 10 ? m.date.substr(5) : m.date);
  const std::string reason = m.why == "same network"   ? "on the same network as " + banned
                             : m.why == "PC seen with" ? "on a PC seen with " + banned
                                                       : "has the same old key as " + banned;
  if (config_.dedicated || !host_) {
    refuse(id, c, RefuseReason::not_let_in, now_us, "nobody to ask about a player " + reason);
    return false;
  }
  log(hello.nickname + " is held for the host: " + reason);
  say_to(*host_, hello.nickname + " asks to join, " + reason + ". Change your join password too if they know it.");
  hold(id, c, hello, key, now_us);
  return false;
}

bool Session::ban_kept_by(std::optional<ConnectionId> actor) const {
  if (!actor) return true;   // the server console (the official game's, a coop_server window's)
  if (is_admin_game(*actor)) return true;   // Phase 3: an admin id on a server with no hosting game
  const auto it = connections_.find(game_of(*actor));
  if (it == connections_.end()) return false;
  if (it->second.own_pc) return true;
  // This PC's id is not known (none readable): the host's own game is its 127.0.0.1 game with no relay or Steam tag.
  // (a Steam guest is 127.0.0.1 with no source tag too: its helper port names it, so it never counts as the host's)
  return config_.own_pc.empty() && it->second.address && ipv4_of(*it->second.address) == 0x7F000001u &&
         it->second.source.empty() && !(it->second.port && steam_members_.contains(*it->second.port));
}

void Session::tell_turned_away(const std::string& nickname, const BanMatch& m) {
  log("ban " + std::to_string(m.number) + " (" + m.why + ")");   // (never an id)
  if (config_.dedicated || !host_) return;
  if (told_turned_away_.size() >= 1024) told_turned_away_.clear();
  if (!told_turned_away_.insert({m.number, today()}).second) return;   // once per ban and day
  say_to(*host_, nickname + " was turned away: " + m.why + " as " + m.name + ", banned " +
                     (m.date.size() == 10 ? m.date.substr(5) : m.date));
}

std::string Session::ban_admin(const std::vector<std::string>& w) {
  if (w[0] == "/bans") {
    const std::vector<std::string> lines = bans_->summary();
    if (lines.empty()) return "bans: none kept";
    std::string out = "bans: " + std::to_string(bans_->bans()) + " kept (/unban N lifts one)";
    for (const std::string& line : lines) out += "\n  " + line;
    return out;
  }
  const std::size_t n = static_cast<std::size_t>(std::stoul(w[1]));
  if (!bans_->remove(n)) return "unban: no ban with that number (/bans shows them)";
  log("ban " + w[1] + " was lifted");
  return "unban: done";
}

// ------------------------------------------------------------------ design-perma-ban-0144 Phase 3: Banned players

namespace {

BanWhy why_code(const std::string& why) {
  if (why == "same player") return BanWhy::same_player;
  if (why == "same PC") return BanWhy::same_pc;
  if (why == "same Steam account") return BanWhy::same_steam;
  if (why == "same key") return BanWhy::same_key;
  if (why == "same network") return BanWhy::same_network;
  if (why == "PC seen with") return BanWhy::pc_seen_with;
  if (why == "same old key") return BanWhy::same_old_key;
  return BanWhy::none;
}

// A name as the page's row carries it: whole UTF-8 of at most kMaxBanRowNameChars letters, no control characters
// (a hand-edited list line may hold anything); else "?" (or "" where none may be: 'other').
std::string row_name(const std::string& name, bool may_be_empty) {
  std::size_t letters = 0;
  bool good = !name.empty() || may_be_empty;
  for (std::size_t i = 0; good && i < name.size();) {
    const auto b = static_cast<unsigned char>(name[i]);
    const std::size_t n = b < 0x80 ? 1 : (b >> 5) == 0x6 ? 2 : (b >> 4) == 0xE ? 3 : (b >> 3) == 0x1E ? 4 : 0;
    good = n != 0 && i + n <= name.size() && b >= 0x20 && b != 0x7F;
    for (std::size_t k = 1; good && k < n; ++k) good = (static_cast<unsigned char>(name[i + k]) & 0xC0) == 0x80;
    i += n == 0 ? 1 : n;
    good = good && ++letters <= kMaxBanRowNameChars;
  }
  return good ? name : (may_be_empty ? std::string() : std::string("?"));
}

}  // namespace

bool Session::is_admin_game(ConnectionId id) const {
  if (!config_.dedicated) return false;   // (a hosted game: the host rules it)
  const auto it = connections_.find(game_of(id));
  return it != connections_.end() && it->second.state == State::joined && !it->second.id_p.empty() &&
         bans_->is_admin(it->second.id_p);
}

std::uint8_t Session::bans_flags(ConnectionId id) const {
  const auto it = connections_.find(id);
  if (it == connections_.end() || it->second.parent || it->second.state != State::joined) return 0;
  if (is_admin_game(id)) return lobby_bans::rules | lobby_bans::admin;
  // The host's game on the server's own PC (4.2: a hand-over host's bans are not kept: the list is not theirs).
  return hosts_rules(id) && ban_kept_by(id) ? lobby_bans::rules : 0;
}

LobbyBans Session::bans_page(const Connection& c, std::uint8_t flags) const {
  LobbyBans out;
  out.flags = flags;
  if (flags == 0) return out;   // (no page: nothing of the list goes out)
  const std::size_t total = std::min<std::size_t>(bans_->entries(), 0xFFFF);
  const std::size_t first = std::min<std::size_t>(c.ban_page_first, total);
  out.total = static_cast<std::uint16_t>(total);
  out.first = static_cast<std::uint16_t>(first);
  for (std::size_t n = first + 1; n <= total && out.rows.size() < kMaxBanPageRows; ++n) {
    const BanEntry* e = bans_->entry(n);
    if (!e) break;
    LobbyBanRow row;
    row.kind = e->ok ? BanRowKind::let_in : BanRowKind::ban;
    row.number = static_cast<std::uint16_t>(n);
    row.day = day_of(e->date).value_or(0);
    row.ids = static_cast<std::uint8_t>(std::min<std::size_t>(e->ids.size() + e->nets.size(), 255));
    row.name = row_name(e->name, false);
    out.rows.push_back(std::move(row));
  }
  for (const TurnedAway& t : turned_away_) {
    if (out.rows.size() >= kMaxBanPageRows + kMaxTurnedAwayRows) break;
    LobbyBanRow row;
    row.kind = BanRowKind::turned_away;
    row.number = t.number;
    row.day = t.day;
    row.why = t.why;
    row.flags = t.p.empty() ? 0 : ban_row::can_let_in;
    row.name = row_name(t.name, false);
    row.other = row_name(t.other, true);
    out.rows.push_back(std::move(row));
  }
  return out;
}

void Session::send_bans(ConnectionId id, Connection& c, std::uint8_t flags) {
  c.bans_sent_list = bans_->version();
  c.bans_sent_turned = turned_version_;
  c.bans_sent_flags = flags;   // (without no_host: push_bans compares what bans_flags gives)
  LobbyBans page = bans_page(c, flags);
  if (config_.dedicated) page.flags |= lobby_bans::no_host;   // (every page: nobody here holds the host's powers)
  send(id, kChannelSession, std::move(page));
  ++stats_.ban_pages_sent;
}

void Session::push_bans() {
  if (!turned_away_.empty()) {   // (only today's: a new day starts with none)
    const std::int32_t day = today();
    if (std::erase_if(turned_away_, [&](const TurnedAway& t) { return t.day != day; }) != 0) ++turned_version_;
  }
  for (auto& [id, c] : connections_) {
    if (c.state != State::joined || c.parent) continue;
    const std::uint8_t flags = bans_flags(id);
    if (flags == 0 && c.bans_sent_flags == 0) continue;   // (a guest: never sent one)
    if (flags == c.bans_sent_flags && c.bans_sent_list == bans_->version() && c.bans_sent_turned == turned_version_) {
      continue;
    }
    send_bans(id, c, flags);   // (flags 0: once, the page goes: no longer the host or an admin)
  }
}

void Session::on_lobby_ban_edit(ConnectionId id, Connection& c, const LobbyBanEdit& e) {
  const std::uint8_t flags = bans_flags(id);
  if (flags == 0) {
    ++stats_.ban_edits_refused;   // (a guest or a hand-over host: no page, and nothing of the list goes out)
    send_bans(id, c, 0);
    return;
  }
  switch (e.op) {
    case LobbyBanOp::show: c.ban_page_first = e.number; break;
    case LobbyBanOp::unban: {
      // By number and name: a list changed meanwhile (the console, another admin) is never edited by a stale number.
      const BanEntry* entry = bans_->entry(e.number);
      if (entry == nullptr || row_name(entry->name, false) != e.name) {
        ++stats_.ban_edits_refused;
        say_to(id, "bans: the list changed meanwhile: look again");
        break;
      }
      const bool ok = entry->ok;
      const std::string name = row_name(entry->name, false);
      bans_->remove(e.number);   // (takes effect at once: the next join is checked against the list as it is now)
      ++stats_.ban_edits;
      log(std::string(ok ? "let-in " : "ban ") + std::to_string(e.number) + (ok ? " was taken back" : " was lifted") +
          " (Lobby tab)");
      say_to(id, ok ? name + " is no longer let in past the list" : name + " can join again: the ban is lifted");
      break;
    }
    case LobbyBanOp::let_in: {
      const auto it = std::find_if(turned_away_.begin(), turned_away_.end(),
                                   [&](const TurnedAway& t) { return t.number == e.number; });
      if (it == turned_away_.end() || row_name(it->name, false) != e.name) {
        ++stats_.ban_edits_refused;
        say_to(id, "bans: the list changed meanwhile: look again");
        break;
      }
      if (it->p.empty()) {   // (an old game: its raw key can be copied, so nothing lets it past a ban)
        ++stats_.ban_edits_refused;
        say_to(id, it->name + " plays an older version that cannot prove who it is: it cannot be let in past a ban");
        break;
      }
      if (bans_->add_ok(it->p, it->name, today()) == 0) {
        ++stats_.ban_edits_refused;
        say_to(id, "bans: the list is full");
        break;
      }
      ++stats_.ban_edits;
      log("a turned-away player was let in anyway (Lobby tab)");   // (never an id)
      say_to(id, it->name + " is let in anyway: they can join now");
      turned_away_.erase(it);
      ++turned_version_;
      break;
    }
    default: ++stats_.ban_edits_refused; break;   // (a newer game's op)
  }
  send_bans(id, c, flags);
}

void Session::note_turned_away(const Connection& c, const std::string& nickname, const BanMatch& m) {
  const std::int32_t day = today();
  // One row a player (its player id; an old game: its name), the newest; at most kMaxTurnedAwayRows.
  std::erase_if(turned_away_, [&](const TurnedAway& t) {
    return t.day != day || (!c.id_p.empty() ? t.p == c.id_p : (t.p.empty() && t.name == nickname));
  });
  if (turned_away_.size() >= kMaxTurnedAwayRows) turned_away_.erase(turned_away_.begin());
  if (++turned_serial_ == 0) turned_serial_ = 1;
  TurnedAway t;
  t.number = turned_serial_;
  t.day = day;
  t.name = nickname;
  t.p = c.id_p;
  t.why = why_code(m.why);
  t.other = m.name;
  turned_away_.push_back(std::move(t));
  ++turned_version_;
}

std::string Session::admins_admin(const std::vector<std::string>& w) {
  if (!config_.dedicated) return "admins: only a server with no hosting game has them (a hosted game: the host rules it)";
  if (w[0] == "/admins") {
    const std::vector<BanAdmin> all = bans_->admins();
    if (all.empty()) return "admins: none (/admin N gives player N the host's Lobby powers on this server)";
    std::string out = "admins: " + std::to_string(all.size()) + " (/unadmin N takes one back)";
    for (std::size_t i = 0; i < all.size(); ++i) out += "\n  " + std::to_string(i + 1) + " admin " + all[i].date + " " + all[i].name;
    return out;
  }
  const auto n = static_cast<std::size_t>(std::stoul(w[1]));
  if (w[0] == "/unadmin") {
    if (!bans_->remove_admin(n)) return "unadmin: no admin with that number (/admins shows them)";
    log("admin " + w[1] + " was taken back");
    return "unadmin: done";
  }
  const std::optional<ConnectionId> target = connection_of(static_cast<std::uint8_t>(n));
  if (!target) return "admin: no player with that number";
  const Connection& t = connections_.at(*target);
  if (t.parent) return "admin: a split-screen seat has no id of its own (give its game's first player)";
  if (t.id_p.empty()) return "admin: that game cannot prove who it is (an older version)";
  if (bans_->is_admin(t.id_p)) return "admin: it was so already";
  if (bans_->add_admin(t.id_p, t.nickname, today()) == 0) return "admin: the list is full";
  log("admin added: player " + w[1] + " (" + t.nickname + ")");   // (never an id)
  say_to(*target, "you are an admin of this server now: the Lobby tab has Kick, Ban and Banned players");
  return "admin: done";
}

// ------------------------------------------------------------------ design-perma-ban-0144 Phase 2: known players

bool Session::asks_new_players() const {
  return config_.ask_new_players && config_.host_identity && !config_.dedicated && bans_->bans() != 0;
}

std::string Session::new_player_reason(const Connection& c) const {
  if (c.id_p.empty()) return "their game cannot prove who they are (an older version)";
  std::string out = "new to you (after a ban, players you have not played " + std::to_string(kKnownMinutes) +
                    " min with wait)";
  // The first days: no older file tells who the host played with, so friends from before are asked once (4.5).
  if (const auto since = known_->since(); since && today() - *since < kKnownSinceNoteDays) {
    const std::string day = day_text(*since);
    out += "; friends from before " + day.substr(5) + " are asked once";
  }
  return out;
}

void Session::count_known_minutes(std::uint64_t now_us) {
  if (known_minute_at_ == 0 || now_us < known_minute_at_) {
    known_minute_at_ = now_us;
    return;
  }
  if (now_us - known_minute_at_ < config_.known_minute_us) return;
  const std::uint64_t minute_began = std::exchange(known_minute_at_, now_us);
  // A minute counts for a player in at both ends of it (a proven id; never a seat or a game on the host's own PC) who
  // did something in it (design-bot-flood-0144: a bot that only stands there never gets known).
  std::set<ConnectionId> seen;
  for (const auto& [id, c] : connections_) {
    if (c.state != State::joined || c.parent || c.id_p.empty() || c.own_pc) continue;
    seen.insert(id);
    if (minute_seen_.contains(id) && game_active_at(id) >= minute_began) known_->add_minute(c.id_p, c.nickname, today());
  }
  minute_seen_ = std::move(seen);
}

void Session::remind_held_new_players(std::uint64_t now_us) {
  // A host busy in a fight may miss the banner: once, at half the wait, the host's chat says it again with the time
  // left; the player waits on (its game shows how long), and is told plainly when no answer came (not_let_in).
  if (!host_) return;
  for (auto& [id, c] : connections_) {
    if (c.state != State::held || !c.asked_as_new || c.reminded || !c.pending_hello ||
        now_us - c.held_at < config_.approve_wait_us / 2) {
      continue;
    }
    c.reminded = true;
    const std::uint64_t left_s = (config_.approve_wait_us - (now_us - c.held_at)) / 1'000'000;
    say_to(*host_, c.pending_hello->nickname + " still waits to join (" +
                       (left_s >= 120 ? std::to_string(left_s / 60) + " minutes" : std::to_string(left_s) + " s") +
                       " left): Let in on Your game, /allow or /deny");
  }
}

bool Session::newcomers_open(std::uint64_t now_us) const {
  switch (newcomers_) {
    case NewcomersDoor::open: return true;
    case NewcomersDoor::closed: return false;
    case NewcomersDoor::auto_close: return now_us >= newcomers_closed_until_;
  }
  return true;
}

void Session::note_newcomer_ban(const Connection& t, std::uint64_t now_us) {
  if (!config_.dedicated || known_->regular(t.id_p, today())) return;
  std::erase_if(newcomer_bans_, [&](std::uint64_t at) { return now_us - at >= config_.newcomers_window_us; });
  newcomer_bans_.push_back(now_us);
  if (newcomer_bans_.size() < config_.newcomers_bans || newcomers_ != NewcomersDoor::auto_close) return;
  newcomer_bans_.clear();
  if (newcomers_closings_day_ != today()) {
    newcomers_closings_day_ = today();
    newcomers_closings_ = 0;
  }
  std::uint64_t close = config_.newcomers_close_us;
  for (std::uint32_t i = 0; i < newcomers_closings_ && close < config_.newcomers_close_max_us; ++i) close *= 2;
  close = std::min(close, config_.newcomers_close_max_us);
  ++newcomers_closings_;
  ++stats_.newcomers_closed;
  newcomers_closed_until_ = std::max(newcomers_closed_until_, now_us + close);
  log("newcomers door closed for " + std::to_string(close / 60'000'000) + " minutes: " +
      std::to_string(config_.newcomers_bans) + " new players banned within " +
      std::to_string(config_.newcomers_window_us / 60'000'000) + " minutes (/newcomers on opens it)");
}

// design-bot-flood-0144: the join guard. A public or dedicated game takes new players at a pace, and only so many games
// from one network source, so a script cannot fill the room in seconds.
std::string Session::seat_source(const Connection& c) const {
  // (the relay's tag may have come after its join)
  const std::string source = c.source.empty() ? source_of(c.address, c.port) : c.source;
  if (source.empty() && c.address && (ipv4_of(*c.address) >> 24) == 127) return {};
  return guess_key(c.address, source);
}

bool Session::known_game(const Connection& c) const {
  // (a second game with the same id is in by its name alone, its player_key taken off: never known)
  return !c.id_p.empty() && c.player_key && known_->known(c.id_p);
}

bool Session::new_player_game(ConnectionId id) const {
  const Connection& c = connections_.at(id);
  const bool host = !config_.dedicated && host_ && same_game(id, *host_);
  return !host && !known_game(c) && !c.own_pc && !is_admin_game(id);
}

std::optional<ConnectionId> Session::idle_new_game(std::uint64_t now_us) const {
  if (!self_moderated() || config_.idle_seat_us == 0) return std::nullopt;
  std::optional<ConnectionId> idle;
  std::uint64_t since = 0;
  for (const auto& [id, c] : connections_) {
    if (c.state != State::joined || c.parent || !new_player_game(id)) continue;
    // (review-0144-fp) never a game with a downed, out or watching (spectating) player: it waits to be revived
    const bool down = std::any_of(connections_.begin(), connections_.end(), [&](const auto& e) {
      return (e.first == id || e.second.parent == id) && e.second.dbno != DbnoState::up;
    });
    if (down) continue;
    const std::uint64_t at = game_active_at(id);
    if (now_us - at < config_.idle_seat_us || (idle && at >= since)) continue;
    idle = id;
    since = at;
  }
  return idle;
}

std::uint64_t Session::game_active_at(ConnectionId game) const {
  std::uint64_t at = 0;
  for (const auto& [id, c] : connections_) {
    if (id == game || c.parent == game) at = std::max(at, c.active_at);
  }
  return at;
}

void Session::note_place(Connection& c, const Vec3& at, std::uint64_t now_us) {
  if (c.active_place && metres(*c.active_place, at) < kActiveMoveM) return;
  if (c.active_place) c.active_at = now_us;   // (the first place after a join or a scene change is no move)
  c.active_place = at;
}

void Session::end_slow_mode(const char* why) {
  slow_until_ = 0;
  paced_sources_.clear();
  log(std::string("slow mode off: new players come in at the usual pace again (") + why + ")");
}

bool Session::join_guard(ConnectionId id, Connection& c, const std::string& nickname,
                         const std::optional<PlayerKey>& key, std::uint64_t now_us) {
  if (!self_moderated() || c.own_pc) return true;
  if (!config_.dedicated && player_count() == 0) return true;   // (the first one in hosts)
  if (!c.id_p.empty() && known_->known(c.id_p) && !key_in_use(key)) return true;
  const std::string source = seat_source(c);
  // The server's own network (LAN), straight to it.
  if (c.source.empty() && c.address && is_same_network(ipv4_of(*c.address))) return true;
  std::erase_if(new_joins_, [&](const NewJoin& j) { return now_us - j.at >= config_.new_join_window_us; });
  // 1. Games from one source: in or held now, or let in within the window (leaving and coming back does not free the
  // pace for one address to use up alone).
  if (!source.empty() && config_.seats_per_source != 0) {
    const auto here = std::count_if(connections_.begin(), connections_.end(), [&](const auto& e) {
      return e.first != id && !e.second.parent && (e.second.state == State::joined || e.second.state == State::held) &&
             seat_source(e.second) == source;
    });
    const auto lately = std::count_if(new_joins_.begin(), new_joins_.end(),
                                      [&](const NewJoin& j) { return j.source == source; });
    if (std::max(here, lately) >= static_cast<std::ptrdiff_t>(config_.seats_per_source)) {
      ++stats_.joins_source_full;
      refuse(id, c, RefuseReason::server_full, now_us,
             nickname + ": " + std::to_string(here) + " games from the same network are in, " +
                 std::to_string(lately) + " came in within a minute (the most is " +
                 std::to_string(config_.seats_per_source) + ")");
      return false;
    }
  }
  // 2. The pace of new players, and 3. slow mode: one a window, and at most half the seats.
  const bool slow = slow_mode(now_us);
  const std::size_t pace = slow ? 1 : config_.new_joins_per_minute;
  std::string why;
  if (config_.new_joins_per_minute != 0 && new_joins_.size() >= pace) {
    why = std::to_string(new_joins_.size()) + " new players came in within a minute";
  } else if (slow) {
    const auto new_seat = [&](const auto& e) {
      if (e.second.state != State::joined) return false;
      return new_player_game(game_of(e.first));
    };
    const auto seats =
        static_cast<std::size_t>(std::count_if(connections_.begin(), connections_.end(), new_seat));
    if (seats >= max_players() / 2) why = "new players hold " + std::to_string(seats) + " seats";
  }
  if (why.empty()) {
    new_joins_.push_back(NewJoin{now_us, source});
    return true;
  }
  ++stats_.joins_paced;
  refuse(id, c, RefuseReason::server_full, now_us, nickname + " is new: " + why + (slow ? " (slow mode)" : ""));
  if (config_.flood_sources == 0) return false;
  // A flood: many different sources turned away at once (guests without a source count as one, all together).
  std::erase_if(paced_sources_, [&](const auto& s) { return now_us - s.second >= config_.new_join_window_us; });
  if (paced_sources_.size() < kMaxPacedSources || paced_sources_.contains(source)) paced_sources_[source] = now_us;
  if (paced_sources_.size() < config_.flood_sources) return false;
  slow_until_ = now_us + config_.slow_mode_us;
  if (!slow) {
    ++stats_.slow_modes;
    log("slow mode on: new players from " + std::to_string(paced_sources_.size()) +
        " networks were turned away within a minute; one new player a minute gets in (/newcomers auto ends it)");
    say_to_all("Many new players are joining at once. New players are let in slowly for a while.");
  }
  return false;
}

std::string Session::kick_new(const std::vector<std::string>& w, std::optional<ConnectionId> actor,
                              std::uint64_t now_us, const char* by) {
  if (!self_moderated()) return "/kicknew is for public games: /kick takes one player out";
  const bool number = w.size() == 2 && !w[1].empty() && w[1].size() <= 2 &&
                      w[1].find_first_not_of("0123456789") == std::string::npos;
  const int n = number ? std::stoi(w[1]) : 0;
  if (n < 1 || n > 60) return "/kicknew N: kicks every new player who came in within the last N minutes (1 to 60)";
  const std::uint64_t within = static_cast<std::uint64_t>(n) * 60'000'000;
  std::vector<ConnectionId> out;
  for (const auto& [id, c] : connections_) {
    if (c.state != State::joined || c.parent || now_us - c.in_since > within) continue;
    if (new_player_game(id)) out.push_back(id);
  }
  std::size_t kicked = 0;
  for (const ConnectionId id : out) {
    const auto it = connections_.find(id);
    if (it == connections_.end()) continue;
    const LobbyAction kick{LobbyActionKind::kick, it->second.number};
    if (apply_lobby(kick, actor, now_us, by) == LobbyResultCode::done) ++kicked;
  }
  stats_.kicked_new += kicked;
  return "kicked " + std::to_string(kicked) + " new player" + (kicked == 1 ? "" : "s");
}

std::string Session::newcomers_admin(const std::vector<std::string>& w, std::uint64_t now_us) {
  if (w.size() == 2) {
    if (w[1] == "on") {
      newcomers_ = NewcomersDoor::open;
    } else if (w[1] == "off") {
      newcomers_ = NewcomersDoor::closed;
    } else if (w[1] == "auto") {
      newcomers_ = NewcomersDoor::auto_close;
      newcomers_closed_until_ = 0;   // (open now; it closes again after the next newcomer bans)
      newcomer_bans_.clear();
      if (slow_mode(now_us)) end_slow_mode("/newcomers auto");
    } else {
      return "newcomers: on, off or auto";
    }
  }
  const std::string regulars = "only players with " + std::to_string(kRegularMinutes) + " minutes here on an earlier day";
  switch (newcomers_) {
    case NewcomersDoor::open: return "newcomers: on (everyone may join)";
    case NewcomersDoor::closed: return "newcomers: off (" + regulars + ")";
    case NewcomersDoor::auto_close: break;
  }
  if (now_us < newcomers_closed_until_) {
    return "newcomers: auto, closed for " + std::to_string((newcomers_closed_until_ - now_us + 59'999'999) / 60'000'000) +
           " more minutes (" + regulars + "; /newcomers auto opens it)";
  }
  return "newcomers: auto (open; closes for an hour after " + std::to_string(config_.newcomers_bans) +
         " new players are banned from the console within an hour)";
}

bool Session::lobby_banned(const std::string& id, const std::string& nickname,
                           std::optional<std::uint32_t> address, const std::string& source) const {
  return banned_ids_.contains(id) || banned_ids_.contains("n:" + name_key(nickname)) ||
         (address && banned_addresses_.contains(*address)) || (!source.empty() && banned_sources_.contains(source));
}

std::optional<ConnectionId> Session::connection_of(std::uint8_t number) const {
  for (const auto& [id, c] : connections_) {
    if (c.state == State::joined && c.number == number) return id;
  }
  return std::nullopt;
}

std::string rate_limited_text(const Stats& stats, std::size_t most) {
  std::vector<std::pair<std::uint64_t, std::pair<std::uint8_t, std::uint16_t>>> all;
  for (const auto& [key, n] : stats.rate_limited_by) all.push_back({n, key});
  std::stable_sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.first > b.first; });

  std::string out;
  for (std::size_t i = 0; i < all.size() && i < most; ++i) {
    if (!out.empty()) out += ", ";
    out += "player " + std::to_string(all[i].second.first) + " " + type_name(all[i].second.second) + " " +
           std::to_string(static_cast<unsigned long long>(all[i].first));
  }
  return out;
}

void Session::count_rate_limited(const Connection& c, const Message& message) {
  ++stats_.rate_limited;
  ++stats_.rate_limited_by[{c.number, static_cast<std::uint16_t>(type_of(message))}];
}

bool Session::within_rate(Connection& c, std::uint8_t channel, std::size_t bytes,
                          std::uint64_t now_us, bool cosmetic, bool object_pose) {
  double seconds = static_cast<double>(now_us - c.budget_time) / 1e6;
  c.budget_time = now_us;
  auto refill = [seconds](double& budget, std::uint32_t per_second) {
    budget = std::min(budget + seconds * per_second, 2.0 * per_second);
  };
  refill(c.reliable_budget, config_.reliable_per_second);
  refill(c.unreliable_budget, config_.unreliable_per_second);
  refill(c.object_budget, config_.object_samples_per_second);
  refill(c.voice_budget, config_.voice_per_second);
  refill(c.cosmetic_budget, config_.cosmetic_per_second);
  refill(c.object_pose_budget, config_.object_poses_per_second);
  refill(c.byte_budget, config_.bytes_per_second);
  double& budget = cosmetic                     ? c.cosmetic_budget
                   : channel <= kChannelOwnership ? c.reliable_budget
                   : channel == kChannelVoice   ? c.voice_budget
                   : object_pose                ? c.object_pose_budget
                   : channel == kChannelObjectSamples ? c.object_budget
                                                      : c.unreliable_budget;
  const double size = static_cast<double>(bytes);
  // The unreliable channels (poses, samples) may not use the last quarter
  // second of bytes: it stays for the reliable ones (flags, items, chat), so
  // a pose flood near the limit never drops a player's progress.
  // fix-scene-relay-order-0143: a Link's sounds, effects and emotes neither.
  const bool reliable = channel <= kChannelOwnership && !cosmetic;
  const double reserve = reliable ? 0.0 : config_.bytes_per_second / 4.0;
  if (budget < 1.0 || (bytes != 0 && c.byte_budget - size < reserve)) return false;
  budget -= 1.0;
  c.byte_budget -= size;
  return true;
}

bool AddressRange::contains(std::uint32_t ipv4) const {
  if (prefix == 0) return true;
  const std::uint32_t mask = prefix >= 32 ? 0xFFFFFFFFu : ~(0xFFFFFFFFu >> prefix);
  return (ipv4 & mask) == (first & mask);
}

std::optional<AddressRange> parse_address_range(std::string_view text) {
  AddressRange r;
  std::uint32_t value = 0;
  std::size_t i = 0;
  for (int part = 0; part < 4; ++part) {
    if (part > 0) {
      if (i >= text.size() || text[i] != '.') return std::nullopt;
      ++i;
    }
    std::uint32_t n = 0;
    std::size_t digits = 0;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9' && digits < 4) {
      n = n * 10 + static_cast<std::uint32_t>(text[i] - '0');
      ++i;
      ++digits;
    }
    if (digits == 0 || digits > 3 || n > 255) return std::nullopt;
    value = (value << 8) | n;
  }
  if (i < text.size()) {
    if (text[i] != '/') return std::nullopt;
    ++i;
    std::uint32_t n = 0;
    std::size_t digits = 0;
    while (i < text.size() && text[i] >= '0' && text[i] <= '9' && digits < 3) {
      n = n * 10 + static_cast<std::uint32_t>(text[i] - '0');
      ++i;
      ++digits;
    }
    if (digits == 0 || i != text.size() || n > 32) return std::nullopt;
    r.prefix = static_cast<std::uint8_t>(n);
  }
  r.first = value;
  return r;
}

std::uint32_t ipv4_of(std::uint32_t enet_host) {
  unsigned char b[4];
  std::memcpy(b, &enet_host, 4);
  return (std::uint32_t{b[0]} << 24) | (std::uint32_t{b[1]} << 16) | (std::uint32_t{b[2]} << 8) |
         std::uint32_t{b[3]};
}

bool is_same_network(std::uint32_t ipv4) { return protocol::is_same_network_ipv4(ipv4); }

bool is_same_network_ipv6(const std::array<std::uint8_t, 16>& address) {
  if ((address[0] & 0xFEu) == 0xFCu) return true;                          // fc00::/7
  if (address[0] == 0xFEu && (address[1] & 0xC0u) == 0x80u) return true;   // fe80::/10
  for (std::size_t i = 0; i < 10; ++i) {
    if (address[i] != 0) return false;
  }
  if (address[10] != 0xFFu || address[11] != 0xFFu) return false;          // ::ffff:a.b.c.d only
  return is_same_network((std::uint32_t{address[12]} << 24) | (std::uint32_t{address[13]} << 16) |
                         (std::uint32_t{address[14]} << 8) | std::uint32_t{address[15]});
}

void Session::refuse(ConnectionId id, Connection& c, RefuseReason reason,
                     std::uint64_t now_us, const std::string& why, std::optional<JoinWorld> world, bool logged) {
  send(id, kChannelSession, Refused{reason, std::move(world)});
  actions_.push_back(DisconnectAction{id});
  c.state = State::closing;
  c.refused_at = now_us;
  if (!logged) return;
  log("refused a connection, reason " + std::to_string(static_cast<int>(reason)) +
      (why.empty() ? std::string() : ": " + why));
}

HvWho Session::hv_who(const std::optional<PlayerKey>& key, const std::optional<RejoinTokenBytes>& token,
                      const std::optional<RejoinTokenBytes>& shown) {
  HvWho who;
  if (key) who.push_back("k" + std::string(key->begin(), key->end()));
  if (token) who.push_back("t" + std::string(token->begin(), token->end()));
  if (shown) who.push_back("t" + std::string(shown->begin(), shown->end()));
  return who;
}

void Session::refuse_version(ConnectionId id, Connection& c, RefuseReason reason, std::uint64_t now_us,
                             const std::string& why, const Hello& hello) {
  const std::string name = hello.nickname.empty() || blank_name(hello.nickname) || hidden_characters(hello.nickname)
                               ? std::string()
                               : hello.nickname;
  const std::string who = name.empty() ? std::string("Someone") : name;
  std::string version, line;
  if (reason == RefuseReason::wrong_protocol_version) {
    version = std::to_string(hello.protocol_version);
    std::string theirs = coop_release(hello.build_id), mine = session_release_;
    if (theirs == mine) theirs.clear(), mine.clear();  // (test builds of one release: the names would not tell them apart)
    const auto named = [](const std::string& release) { return release.empty() ? std::string() : " (" + release + ")"; };
    const bool newer = hello.protocol_version > kProtocolVersion;
    line = who + " could not join: their game is " + (newer ? "newer" : "older") + named(theirs) + " than yours" +
           named(mine) + (newer ? ". Update your game." : ": they need to update.");
  } else if (reason == RefuseReason::wrong_game_build) {
    version = hello.game_build_id;
    line = who + " could not join: their Ocarina of Time is another version than yours. Both games need the same one.";
  }
  refuse(id, c, reason, now_us, why, std::nullopt, tell_version_once(reason, name, version, line, now_us));
}

bool Session::tell_version_once(RefuseReason reason, const std::string& name, const std::string& version,
                                const std::string& line, std::uint64_t now_us) {
  const std::string kind = std::to_string(static_cast<int>(reason)) + "|";
  std::string key = kind + version + "|" + name;
  const bool room = version_told_.contains(key) || version_told_.size() < kMaxVersionTold;
  if (!room) key = kind;  // (no real key: those have a second bar)
  const auto [it, first] = version_told_.try_emplace(key, VersionTold{now_us, 0, false, reason});
  VersionTold& told = it->second;
  if (!first) {
    ++told.again;
    ++stats_.version_refused_again;
  }
  // (nobody hosts yet: told at a later knock)
  if (room && !told.said && !line.empty() && !config_.dedicated && host_) {
    if (version_chats_ == 0 || now_us - version_chats_since_ >= kVersionToldUs) {
      version_chats_since_ = now_us;
      version_chats_ = 0;
    }
    if (version_chats_ < kMaxVersionChats) {
      ++version_chats_;
      told.said = true;
      say_to(*host_, line);
    }
  }
  return first;
}

void Session::count_version_refusals(std::uint64_t now_us, bool all) {
  for (auto it = version_told_.begin(); it != version_told_.end();) {
    VersionTold& told = it->second;
    if (!all && now_us - told.since < kVersionToldUs) {
      ++it;
      continue;
    }
    if (told.again != 0) {
      log("refused the same game " + std::to_string(told.again) + " more times, reason " +
          std::to_string(static_cast<int>(told.reason)) + " (joining again does not change it)");
    }
    told.again = 0;
    told.since = now_us;
    // (a hosted session keeps who was told until it is empty; a dedicated one says it again after the time)
    it = all || config_.dedicated ? version_told_.erase(it) : std::next(it);
  }
}

void Session::disconnected(ConnectionId id, std::uint64_t now_us, const std::string& link, bool drop) {
  auto it = connections_.find(id);
  if (it == connections_.end()) return;
  const std::uint64_t quiet_ms = (now_us - it->second.last_heard) / 1000;
  bool silent = now_us - it->second.last_heard >= config_.silence_timeout_us / 2;
  std::string why = silent ? "timed out: the connection was lost, nothing from it for "
                    : drop ? "dropped, last packet "
                           : "the connection closed, last packet ";
  why += std::to_string(quiet_ms) + " ms" + (silent ? "" : " ago");
  if (!link.empty()) why += "; " + link;
  remove_player(id, silent || drop ? LeaveReason::timed_out : LeaveReason::left, now_us, why);
}

void Session::remove_player(ConnectionId id, LeaveReason reason, std::uint64_t now_us,
                            const std::string& why) {
  // Its extra local players go with it, before it.
  for (ConnectionId local : local_players(id)) remove_player(local, reason, now_us, "their game left");
  auto it = connections_.find(id);
  if (it == connections_.end()) return;
  const ConnectionId game = it->second.parent.value_or(id);
  Connection c = std::move(it->second);
  connections_.erase(it);
  if (c.steam_expected) {   // (Steam ways: the host's helper forgets it; a LOST connection only after its rejoin hold)
    // (PathPair::kMoveOn off: phase 1, no rejoin over the Steam way, so no hold either)
    if (net::PathPair::kMoveOn && reason == LeaveReason::timed_out && steam_host_ != 0 && config_.steam_rejoin_hold_us > 0) {
      steam_holds_[c.steam_claim] = now_us + config_.steam_rejoin_hold_us;
    } else {
      steam_orders_.push_back(SteamOrder{false, c.steam_claim});
    }
  }
  for (std::size_t i = peer_pairs_.size(); i-- > 0;) {   // its Steam guest links end with it
    if (peer_pairs_[i].a == id || peer_pairs_[i].b == id) end_peer_link(i, "one of them left");
  }
  ledger_left(c, now_us);  // bsc-scenes-ledger
  // Left or kicked: no way back with an old password (the host may have changed
  // it to keep that player out). A lost connection keeps it, for its rejoin.
  if (c.state == State::joined && !c.parent && reason != LeaveReason::timed_out) {
    forget_old_password(c.rejoin_token);
    if (c.shown_token) forget_old_password(*c.shown_token);
    forget_dropped_passwords(c, reason == LeaveReason::kicked);
  }
  if (c.state == State::held) {
    // Host approval: it stopped waiting; the host's question is over.
    knock_over(c);
    log(c.pending_hello->nickname + " stopped waiting for the host's answer (knock " + std::to_string(c.knock) + ")");
    return;
  }
  if (c.state != State::joined) return;
  // A lost connection may come back with its token: when it was last heard, for a host's load it may miss meanwhile.
  // Its seat waits for it too (design-player-left-hold-0153); all it had in the world is handed on below at once.
  bool seat_kept = false;
  if (!c.parent && reason == LeaveReason::timed_out) {
    std::erase_if(departed_, [&](const Departed& d) { return same_proof(d.token, c.rejoin_token); });
    if (departed_.size() >= kMaxDeparted) {
      end_seat_hold(departed_.front().number, now_us, "too many dropped players");
      departed_.erase(departed_.begin());
    }
    Departed gone;
    gone.token = c.rejoin_token;
    gone.shown_token = c.shown_token;
    gone.proved_password = c.proved_password;
    gone.last_heard = c.shown_token ? c.missing_since : c.last_heard;
    gone.in_since = c.in_since;
    gone.load_acked = c.load_resent ? 0 : std::max(c.load_acked, c.missing_acked);
    gone.nickname = c.nickname;
    gone.player_key = c.player_key;
    gone.address = c.address;
    gone.source = c.source;
    if (config_.seat_hold_us != 0) {
      seat_kept = true;
      gone.number = c.number;
      gone.until = now_us + config_.seat_hold_us;
    }
    departed_.push_back(std::move(gone));
  }
  const bool was_host = host_ == id;
  // A local player's own game knows it left (it asked, or it left itself).
  send_to_others(game, kChannelSession, PlayerLeft{c.number, reason});
  // Heroes vs Villains: its possession released (the owner lock goes before its objects are handed on).
  // One the host put out keeps no side for later, nor does an extra local player.
  const bool hv_kept = !c.parent && reason != LeaveReason::kicked;
  hv_send(seat_kept ? hv_.away(c.number, now_us)
                    : hv_.leave(c.number, now_us, hv_kept ? hv_who(c.player_key, c.rejoin_token, c.shown_token) : HvWho{}));
  // After PLAYER_LEFT, so the others learn the owner left before the new
  // owner is announced; the leaver is out of connections_ by now.
  drop_all_objects(id, c.number, c.present, now_us);
  // Its strikes in flight are nobody's now: a player who comes back with
  // its number starts its seq again.
  for (auto& [other_id, other] : connections_) {
    auto& pending = other.pvp_pending;
    pending.erase(std::remove_if(pending.begin(), pending.end(),
                                 [&](const Connection::PvpPending& p) { return p.attacker == c.number; }),
                  pending.end());
  }
  // As on a walk out: a rejoined game is a new connection, never this one's witness.
  if (auto ds = dead_.find(c.scene); ds != dead_.end()) {
    for (auto& [oid, d] : ds->second) d.witnesses.erase(id);
  }
  // A drop (timed out, or replaced by its own rejoin): its game stays in the room, so the room's state is kept for it.
  if (reason == LeaveReason::timed_out) keep_dropped_scene(c.scene, now_us);
  forget_empty_grass(c.scene);
  forget_empty_world(c.scene);
  forget_empty_dead(c.scene);
  forget_empty_enemies(c.scene);
  log("player " + std::to_string(c.number) + " left: " + c.nickname +
      (!why.empty() ? " (" + why + ")" : reason == LeaveReason::timed_out ? " (timed out)" : ""));
  if (player_count() == 0) {
    if (!config_.dedicated) count_version_refusals(now_us, /*all=*/true);
    session_game_build_.clear();
    session_release_.clear();
    set_host(std::nullopt);
    ngplus_logged_ = 0;
    pvp_ = config_.pvp;
    pvp_set_by_ = 0;
    party_wait_ = config_.party_wait;
    party_wait_set_by_ = 0;
    enhance_ = config_.enhance;
    enhance_set_by_ = 0;
    enhance_fights_.clear();
    dbno_ = config_.dbno;
    dbno_.set_by = 0;
    difficulty_ = lobby_difficulty();
    difficulty_set_by_ = 0;
    difficulty_told_ = {};
    boss_fights_.clear();
    mod_settings_.reset();
    race_ = false;
    hv_.reset();
    hv_told_.reset();
    hv_pending_ = false;
    hv_stage_told_ = HvStage::off;
    lobby_mutes_.clear();
    banned_ids_.clear();   // (the host's kept list stays: bans_)
    told_turned_away_.clear();
    minute_seen_.clear();
    banned_addresses_.clear();
    banned_sources_.clear();
    votes_.clear();
    allowed_ids_.clear();
    remembered_ids_.clear();
    flags_.clear();
    objects_.clear();
    grass_.clear();
    drop_sources_.clear();
    world_.clear();
    dead_.clear();
    scene_enemies_.clear();
    drop_kept_.clear();
    scene_relays_.clear();
    boss_hearts_.clear();  // as the flags: a new group (a new save) has its own containers
    boss_beaten_.clear();
    ledger_forget();
    departed_.clear();     // (a new group: no load to make up)
    last_host_load_us_ = 0;
    last_host_save_us_ = 0;
    last_boss_alive_.reset();
    game_wait_ = !last_game_.empty();   // (the room is kept for the same playthrough only: judge_game)
  } else if (host_ == id) {
    // The remaining player in the session longest takes over. Everyone is
    // told on the progress channel, so the new host learns it hosts before
    // any FLAG_SET relayed to it.
    std::optional<ConnectionId> next;
    // The player in the session longest (join order; a game's own seats never host).
    for (const auto& [other, oc] : connections_) {
      if (oc.state == State::joined && !oc.parent &&
          (!next || oc.joined_order < connections_.at(*next).joined_order)) {
        next = other;
      }
    }
    set_host(next);
    for (auto& [other, oc] : connections_) oc.save_offers.clear();   // (made to the host who left)
    const std::uint8_t number = connections_.at(*host_).number;
    send_to_others(id, kChannelProgress, Host{number});
    // (it hosts only once it has the room, and names its game after that)
    if (std::exchange(connections_.at(*host_).room_wait, false)) send_room(*host_);
    log("player " + std::to_string(number) + " hosts now");
  }
  // Host approval: the host who was asked left, so nobody answers them.
  if (was_host) refuse_held(now_us, "the host left before answering");
  // Seed gate: the joiners who wait are checked against the new host (none: the first of them hosts), which is asked
  // about them again (the host who let them in left).
  if (was_host) {
    for (auto& [cid, oc] : connections_) {
      if (oc.state == State::world_wait) oc.world_approved = false;
    }
    recheck_world_waits(now_us);
  }
  if (player_count() > 0) {
    if (was_host) log_ngplus();   // (the next host's own level counts from here)
    hv_recheck(now_us);           // (after the next host is set: the players are checked against it, never against none)
    tell_difficulty_change(id);
    tell_boss_difficulty();
  }
}

std::uint64_t Session::silence_limit(const Connection& c) const {
  return (c.status & status::loading) != 0 ? std::max(config_.silence_timeout_us, config_.silence_loading_timeout_us)
                                           : config_.silence_timeout_us;
}

std::uint64_t Session::silence_limit_us(ConnectionId id) const {
  const auto it = connections_.find(id);
  return it == connections_.end() ? config_.silence_timeout_us : silence_limit(it->second);
}

std::uint64_t Session::transport_timeout_ms(ConnectionId id, std::uint64_t base_ms) const {
  const auto it = connections_.find(id);
  if (it == connections_.end() || it->second.state != State::joined || (it->second.status & status::loading) == 0) {
    return base_ms;
  }
  return std::max(base_ms, config_.silence_loading_timeout_us / 1000);
}

// fix-net-stall-drop-0143: the server's own thread stood still (a long load in the hosting game, a busy PC); the
// players' packets of that time waited in the socket and were read this round. The time the server stood still is
// not the players' silence: their silence clocks move on by it (never past now), so a player that was talking before
// is kept, and one that was already silent still leaves at its limit counted without the wait.
void Session::forgive_stood_still(std::uint64_t now_us, std::uint64_t stood_still_us, std::size_t transport_kept) {
  std::size_t kept = 0;
  for (auto& [id, c] : connections_) {
    if (c.state != State::joined || c.parent) continue;
    const std::uint64_t limit = silence_limit(c);
    const bool was_silent = now_us - c.last_heard >= limit;
    c.last_heard = std::min(now_us, c.last_heard + stood_still_us);
    if (was_silent && now_us - c.last_heard < limit) ++kept;
  }
  // Nor is it a dropped player's: no rejoin could get in, so its seat waits that much longer.
  for (Departed& d : departed_) {
    if (d.number != 0) d.until = std::min(d.until + stood_still_us, now_us + config_.seat_hold_us);
  }
  log("the server's round came " + std::to_string(stood_still_us / 1000) +
      " ms late (its thread stood still: a long load or a busy PC); every player's waiting packets were read before "
      "any time-out: " + std::to_string(transport_kept) + " kept by the transport, " + std::to_string(kept) +
      " by the silence rule");
}

void Session::tick(std::uint64_t now_us, std::uint64_t stood_still_us, std::size_t transport_kept) {
  if (stood_still_us >= kStoodStillUs) forgive_stood_still(now_us, stood_still_us, transport_kept);
  review_peer_links();   // Steam guest links: offers made and withdrawn (nothing without a Steam guest)
  // Steam ways: a lost player's rejoin hold ran out. Back in already (over the Steam way: its member on a helper port)?
  // That connection owns the EXPECT. Else the host's helper forgets it now.
  for (auto it = steam_holds_.begin(); it != steam_holds_.end();) {
    if (now_us < it->second) {
      ++it;
      continue;
    }
    bool back = false;
    for (auto& [id, c] : connections_) {
      if (c.state == State::joined && (c.steam_claim == it->first || steam_member_of(c) == it->first)) {
        c.steam_expected = back = true;
        break;
      }
    }
    if (!back) steam_orders_.push_back(SteamOrder{false, it->first});
    it = steam_holds_.erase(it);
  }
  if (game_wait_ && std::any_of(connections_.begin(), connections_.end(), [&](const auto& e) {
        return e.second.room_wait && now_us - e.second.joined_us >= kRoomWaitUs;
      })) {
    judge_game({});   // the host's settings never came
  }
  run_deferred(now_us);  // reliable messages that waited for their sender's rate
  run_held_mod_data(now_us);  // MOD_DATA changes that waited for their sender's budget
  count_known_minutes(now_us);     // design-perma-ban-0144 Phase 2: minutes played with this host
  push_bans();                     // Phase 3: the Banned players page of the host's game (or an admin's), when it changed
  remind_held_new_players(now_us);
  count_version_refusals(now_us);
  hv_send(hv_.tick(now_us));   // Heroes vs Villains: a round's clock
  mods_gate_check(now_us);     // public games: a player whose mods still differ after its grace (cheap: no list, no work)
  if (hv_pending_ && now_us - hv_told_us_ >= kHvPreflightGapUs) hv_recheck(now_us);   // a held preflight (<= 1/s)
  ledger_close(now_us);       // bsc-scenes-ledger: fights whose death's wait is over
  // Scenes kept for a dropped player's rejoin whose window is over.
  for (auto it = drop_kept_.begin(); it != drop_kept_.end();) {
    if (now_us < it->second) {
      ++it;
      continue;
    }
    const std::string scene = it->first;
    ++it;
    forget_dropped_scene(scene);
  }
  // fix-public-automod-0144: the server's own kicks, and the votes that ran out.
  run_auto_kicks(now_us);
  run_votes(now_us);
  if (slow_until_ != 0 && !slow_mode(now_us)) end_slow_mode("no flood of new players any more");
  // A public game's kick holds that ran out.
  std::erase_if(kick_holds_, [&](const auto& h) { return now_us >= h.second; });
  // Wrong-password counts whose window and block are both over.
  for (auto it = wrong_guesses_.begin(); it != wrong_guesses_.end();) {
    const WrongGuesses& g = it->second;
    const bool window_over = now_us - g.first_at >= config_.wrong_password_window_us;
    if (window_over && now_us >= g.blocked_until) {
      it = wrong_guesses_.erase(it);
    } else {
      ++it;
    }
  }
  std::vector<ConnectionId> late_hello;  // not a player: dropped without PLAYER_LEFT
  std::vector<ConnectionId> silent;
  std::vector<ConnectionId> unanswered;  // held, and the host did not answer in time
  std::vector<ConnectionId> unchecked;   // world_wait, and the host's seed check did not come in time
  for (auto& [id, c] : connections_) {
    if ((c.state == State::awaiting_hello || c.state == State::awaiting_proof) &&
        now_us - c.connected_at >= config_.hello_timeout_us) {
      late_hello.push_back(id);
    } else if (c.state == State::held) {
      if (now_us - c.held_at >= config_.approve_wait_us) unanswered.push_back(id);
    } else if (c.state == State::world_wait) {
      if (now_us - c.world_wait_at >= config_.world_wait_us) unchecked.push_back(id);
    } else if (c.state == State::closing &&
               now_us - c.refused_at >= config_.refused_grace_us) {
      late_hello.push_back(id);  // refused, but the transport never closed it
    } else if (c.state == State::joined) {
      if (c.parent) continue;  // (a split-screen seat leaves with its game, never on its own)
      if (now_us - c.last_heard >= silence_limit(c)) {   // (a loading player: silence_loading_timeout_us)
        silent.push_back(id);
      } else if (now_us - c.last_ping >= config_.ping_interval_us) {
        c.last_ping = now_us;
        send(id, kChannelSession, Ping{now_us});
      }
    }
  }
  for (ConnectionId id : late_hello) {
    actions_.push_back(DisconnectAction{id});
    remove_player(id, LeaveReason::timed_out, now_us);
  }
  for (ConnectionId id : unanswered) {
    Connection& c = connections_.at(id);
    knock_over(c);
    ++stats_.joins_unanswered;
    refuse(id, c, RefuseReason::not_let_in, now_us,
           "the host did not answer " + c.pending_hello->nickname + " in " +
               std::to_string(config_.approve_wait_us / 1'000'000) + " s");
  }
  for (ConnectionId id : unchecked) {
    Connection& c = connections_.at(id);
    ++stats_.world_not_ready;
    refuse(id, c, RefuseReason::world_not_ready, now_us,
           "the host's randomizer seed was not checked in " + std::to_string(config_.world_wait_us / 1'000'000) +
               " s, so " + c.pending_hello->nickname + " was not let in (try again)");
  }
  for (ConnectionId id : silent) {
    auto it = connections_.find(id);
    if (it == connections_.end()) continue;  // (gone with an earlier one this tick)
    actions_.push_back(DisconnectAction{id});
    const std::uint64_t quiet_ms = (now_us - it->second.last_heard) / 1000;
    remove_player(id, LeaveReason::timed_out, now_us,
                  "timed out: nothing heard for " + std::to_string(quiet_ms) + " ms");
  }
  end_owner_hold(now_us);
  end_seat_holds(now_us);
  if (now_us - ownership_checked_at_ >= config_.ownership_check_us) {
    ownership_checked_at_ = now_us;
    run_ownership(now_us);
  }
}

void Session::end_owner_hold(std::uint64_t now_us) {
  if (owner_hold_done_ || owner_hold_until_ == 0 || now_us < owner_hold_until_) return;
  owner_hold_done_ = true;
  std::vector<ObjectId> gone;
  std::vector<std::pair<ConnectionId, ObjectSpawn>> spawns;
  for (auto& [oid, o] : objects_) {
    if (!o.held) continue;
    o.held = false;
    // The game that announced it in the hold (held_spawn) when it still lists it, else the lowest player number
    // among the joined games that list it.
    std::optional<ConnectionId> best;
    std::uint8_t best_number = 0;
    if (o.held_spawn) {
      const ConnectionId from = o.held_spawn->first;
      if (auto s = connections_.find(from);
          s != connections_.end() && s->second.state == State::joined && o.present.count(from) != 0) {
        best = from;
      } else {
        o.held_spawn.reset();
      }
    }
    for (const ConnectionId id : o.present) {
      if (o.held_spawn) break;
      auto it = connections_.find(id);
      if (it == connections_.end() || it->second.state != State::joined) continue;
      if (!best || it->second.number < best_number) {
        best = id;
        best_number = it->second.number;
      }
    }
    if (!best) {
      gone.push_back(oid);  // nobody lists it any more: forgotten, the next listing owns it
      continue;
    }
    o.owner = best;
    ++stats_.owners_held;
    announce_owner(oid, o);
    // The hits that waited for it. The owner's own are in its life already.
    for (auto& [from, hit] : std::exchange(o.held_hits, {})) {
      if (from == *best) continue;
      send(*best, kChannelOwnership, hit);
      ++stats_.relayed;
      ++stats_.damage_relayed;
    }
    if (o.held_spawn) spawns.push_back(*std::exchange(o.held_spawn, std::nullopt));
  }
  for (const ObjectId& oid : gone) {
    if (auto it = objects_.find(oid); it != objects_.end()) forget(it);
  }
  // The announces sent in the hold, now from their owner: kept and relayed as any owner's.
  for (auto& [from, spawn] : spawns) {
    auto s = connections_.find(from);
    if (s == connections_.end()) continue;
    Message m = std::move(spawn);
    on_object_message(from, s->second, kChannelOwnership, m, now_us);
  }
}

std::vector<Action> Session::take_actions() {
  // A local player has no transport connection: its game gets everything through its own.
  std::erase_if(actions_, [](const Action& a) {
    if (const auto* s = std::get_if<SendAction>(&a)) return s->to >= kLocalPlayerIds;
    if (const auto* d = std::get_if<DisconnectAction>(&a)) return d->who >= kLocalPlayerIds;
    return std::get<EncryptAction>(a).who >= kLocalPlayerIds;
  });
  return std::exchange(actions_, {});
}

std::string Session::world_tag() const {
  if (!host_) return {};
  const auto it = connections_.find(*host_);
  if (it == connections_.end() || !it->second.mods) return {};
  return coop::protocol::world_tag(*it->second.mods, mod_settings_ ? &mod_settings_->settings : nullptr);
}

std::size_t Session::scaled_players() const {
  std::size_t n = 0;
  for (const auto& [id, c] : connections_) {
    if (c.state == State::joined && hv_.side(c.number) != protocol::HvSide::villain) ++n;
  }
  return std::max<std::size_t>(n, 1);
}

std::size_t Session::player_count() const {
  return static_cast<std::size_t>(std::count_if(
      connections_.begin(), connections_.end(),
      [](const auto& entry) { return entry.second.state == State::joined; }));
}

Session::Sizes Session::sizes() const {
  Sizes out;
  out.connections = connections_.size();
  for (const auto& [id, c] : connections_) {
    out.deferred += c.deferred.size();
    out.deferred_bytes += c.deferred_bytes;
    out.present += c.present.size();
  }
  out.objects = objects_.size();
  out.flags = flags_.size();
  for (const auto& [scene, dead] : dead_) out.dead += dead.size();
  for (const auto& [scene, cuts] : grass_) out.grass += cuts.size();
  out.world_scenes = world_.scenes();
  out.world_entries = world_.entries();
  out.actions = actions_.size();
  return out;
}

std::optional<std::uint8_t> Session::host() const {
  if (!host_) return std::nullopt;
  return connections_.at(*host_).number;
}

std::optional<std::uint8_t> Session::player_number(ConnectionId id) const {
  auto it = connections_.find(id);
  if (it == connections_.end() || it->second.state != State::joined) return std::nullopt;
  return it->second.number;
}

// Split screen (docs/protocol.md, "Local players"). The envelopes' inner
// messages go through on_player_message as the local player's own, with its
// own rate limits; check_received has let only client messages of the right
// channel in, and decoding only the types an envelope carries.
void Session::on_local(ConnectionId id, Connection& c, const Message& message, std::uint64_t now_us) {
  if (c.parent) return;  // (a local player's envelope: cannot be, nothing it carries is one)
  if (const auto* j = std::get_if<LocalJoin>(&message)) {
    local_join(id, c, *j, now_us);
    return;
  }
  if (const auto* leave = std::get_if<LocalLeave>(&message)) {
    if (auto local = local_player(id, leave->seat)) remove_player(*local, LeaveReason::left, now_us, "left split screen");
    return;
  }
  const std::uint8_t seat = std::holds_alternative<LocalSample>(message) ? std::get<LocalSample>(message).seat
                                                                          : std::get<LocalMessage>(message).seat;
  const auto local = local_player(id, seat);
  std::optional<Message> inner = local_inner(message);
  if (!local || !inner) {
    ++stats_.local_no_seat;
    return;
  }
  std::vector<std::uint8_t> bytes;
  encode(*inner, bytes);
  on_player_message(*local, connections_.at(*local), channel_of(*inner), *inner, bytes.size(), now_us);
}

void Session::local_join(ConnectionId id, Connection& c, const LocalJoin& j, std::uint64_t now_us) {
  LocalJoined answer{j.seat, 0, RefuseReason::server_full};
  if (auto known = local_player(id, j.seat)) {
    answer.player_number = connections_.at(*known).number;  // (asked again: the same answer)
    send(id, kChannelSession, answer);
    return;
  }
  if (blank_name(j.nickname) || hidden_characters(j.nickname)) {
    answer.reason = RefuseReason::bad_name;
  } else if (holder_of(j.nickname)) {
    answer.reason = RefuseReason::name_taken;
  } else if (lobby_banned(lobby_id(j.nickname, std::nullopt, id, j.seat), j.nickname, std::nullopt)) {
    ++stats_.lobby_banned;  // the Lobby: this game's seat was banned
    answer.reason = RefuseReason::banned;
  } else if (player_count() >= max_players()) {
    answer.reason = RefuseReason::server_full;
  } else if (config_.max_guest_seats && !hosts_rules(id) &&
             std::count_if(connections_.begin(), connections_.end(),
                           [&](const auto& e) { return e.second.parent == id; }) >= *config_.max_guest_seats) {
    answer.reason = RefuseReason::server_full;   // (SessionConfig::max_guest_seats: this game has its seats)
    log("split-screen player refused: " + j.nickname + " (player " + std::to_string(c.number) +
        "'s game has the most seats a guest's game may add here)");
  } else {
    Connection local;
    local.state = State::joined;
    local.parent = id;
    local.seat = j.seat;
    local.number = free_number();
    end_seat_hold(local.number, now_us, "the game is full and a split-screen player needs it");
    local.nickname = j.nickname;
    local.address = c.address;
    local.connected_at = local.last_heard = local.last_ping = local.active_at = now_us;
    local.reliable_budget = 2.0 * config_.reliable_per_second;
    local.unreliable_budget = 2.0 * config_.unreliable_per_second;
    local.object_budget = 2.0 * config_.object_samples_per_second;
    local.cosmetic_budget = 2.0 * config_.cosmetic_per_second;
    local.object_pose_budget = 2.0 * config_.object_poses_per_second;
    local.byte_budget = 2.0 * config_.bytes_per_second;
    local.budget_time = now_us;
    answer.player_number = local.number;
    const ConnectionId local_id = next_local_id_++;
    connections_[local_id] = std::move(local);
  }
  send(id, kChannelSession, answer);
  if (answer.player_number == 0) {
    ++stats_.local_refused;
    return;
  }
  ++stats_.local_joined;
  // Everyone else meets it as any player; its own game knows it from LOCAL_JOINED.
  send_to_others(id, kChannelSession, PlayerJoined{answer.player_number, j.nickname});
  log("player " + std::to_string(answer.player_number) + " joined: " + j.nickname + " (split screen with player " +
      std::to_string(c.number) + ")");
}

std::optional<ConnectionId> Session::local_player(ConnectionId parent, std::uint8_t seat) const {
  for (const auto& [id, c] : connections_)
    if (c.parent == parent && c.seat == seat) return id;
  return std::nullopt;
}

std::vector<ConnectionId> Session::local_players(ConnectionId parent) const {
  std::vector<ConnectionId> out;
  for (const auto& [id, c] : connections_)
    if (c.parent == parent) out.push_back(id);
  return out;
}

bool Session::same_game(ConnectionId a, ConnectionId b) const {
  const auto game = [this](ConnectionId x) {
    auto it = connections_.find(x);
    return it != connections_.end() && it->second.parent ? *it->second.parent : x;
  };
  return game(a) == game(b);
}

// PLAYER_NAME: a new nickname in a running session, held to HELLO's rules (not blank, nothing hidden, nobody
// else's, not banned). Taken, it goes to everyone; refused, the sender alone hears the name it still has.
void Session::on_player_name(ConnectionId id, Connection& c, const std::string& nickname) {
  if (nickname == c.nickname) {
    send(id, kChannelSession, PlayerName{c.number, c.nickname});
    return;
  }
  const auto holder = holder_of(nickname);
  if (blank_name(nickname) || hidden_characters(nickname) || (holder && *holder != id) ||
      lobby_banned(lobby_id(nickname, c.player_key, c.parent, c.seat), nickname, std::nullopt)) {
    log("player " + std::to_string(c.number) + " (" + c.nickname + ") keeps its name: the new one is not allowed or in use");
    send(id, kChannelSession, PlayerName{c.number, c.nickname});
    return;
  }
  // The Lobby knows a player without a key by name (and its split-screen players by it too): their mutes go along.
  std::vector<std::pair<ConnectionId, std::string>> known;
  for (const auto& [other, oc] : connections_) {
    if (oc.state == State::joined && same_game(other, id)) known.emplace_back(other, lobby_id(oc));
  }
  log("player " + std::to_string(c.number) + " is now " + nickname + " (was " + c.nickname + ")");
  c.nickname = nickname;
  for (const auto& [other, before] : known) {
    const auto mute = lobby_mutes_.find(before);
    const std::string after = lobby_id(connections_.at(other));
    if (mute == lobby_mutes_.end() || after == before) continue;
    const std::uint8_t bits = mute->second;
    lobby_mutes_.erase(mute);
    lobby_mutes_[after] |= bits;
  }
  const PlayerName changed{c.number, c.nickname};
  send_to_others(id, kChannelSession, changed);
  send(id, kChannelSession, changed);
}

std::optional<ConnectionId> Session::holder_of(const std::string& nickname) const {
  for (const auto& [id, c] : connections_) {
    if (c.state == State::joined && same_name(c.nickname, nickname)) return id;
  }
  return std::nullopt;
}

// `preferred` (a rejoiner's old number) when it is free, else the lowest.
std::uint8_t Session::free_number(std::uint8_t preferred) const {
  auto used = [&](std::uint8_t n) {
    return std::any_of(connections_.begin(), connections_.end(), [&](const auto& entry) {
      return entry.second.state == State::joined && entry.second.number == n;
    });
  };
  if (preferred >= 1 && preferred <= max_players() && !used(preferred) && !seat_held(preferred)) return preferred;
  for (const bool held : {false, true}) {
    for (std::uint8_t n = 1; n <= max_players(); ++n) {
      if (!used(n) && seat_held(n) == held) return n;
    }
  }
  return 0;  // unreachable: on_hello refuses a full session first
}

bool Session::seat_held(std::uint8_t number) const {
  return number != 0 &&
         std::any_of(departed_.begin(), departed_.end(), [&](const Departed& d) { return d.number == number; });
}

std::uint8_t Session::take_seat(const Connection& c, const std::string& nickname,
                                const std::optional<PlayerKey>& player_key) {
  auto mine = departed_.end();
  if (c.rejoin_claim) {
    mine = std::find_if(departed_.begin(), departed_.end(), [&](const Departed& d) {
      return d.number != 0 && shows_token_of(*c.rejoin_claim, d.token, d.shown_token);
    });
  }
  if (mine == departed_.end() && player_key && c.address && config_.rejoin_key_stale_us != 0) {
    mine = std::find_if(departed_.begin(), departed_.end(), [&](const Departed& d) {
      return d.number != 0 && same_name(d.nickname, nickname) && d.player_key == player_key && d.address == c.address;
    });
  }
  return mine == departed_.end() ? std::uint8_t{0} : std::exchange(mine->number, std::uint8_t{0});
}

void Session::end_seat_hold(std::uint8_t number, std::uint64_t now_us, const char* why) {
  if (!seat_held(number)) return;
  HvWho who;   // (it may still come back later: a Villain again)
  for (Departed& d : departed_) {
    if (d.number != number) continue;
    d.number = 0;
    who = hv_who(d.player_key, d.token, d.shown_token);
  }
  log("player " + std::to_string(number) + "'s seat is free again: " + why);
  hv_send(hv_.leave(number, now_us, who));
}

void Session::end_seat_holds(std::uint64_t now_us) {
  std::vector<std::uint8_t> over;
  for (const Departed& d : departed_) {
    if (d.number != 0 && now_us >= d.until) over.push_back(d.number);
  }
  for (const std::uint8_t number : over) end_seat_hold(number, now_us, "not back in time");
}

bool Session::race_held(const Message& m) {
  if (!race_ || !race_private(m)) return false;
  ++stats_.race_dropped;
  return true;
}

void Session::send(ConnectionId to, std::uint8_t channel, const Message& m) {
  if (race_held(m)) return;  // what the server kept or makes of the world (a snapshot, an owner) too
  SendAction action{to, channel, {}};
  if (encode(m, action.bytes) != Error::none) return;  // our own message; cannot happen
  actions_.push_back(std::move(action));
}

// build-sync-net-lanes-0144 P1: what only a player in the sender's place shows (a sound or effect on its Link, its
// Navi): never to a player in another place (same_place: either era of it). A scene not known yet: everyone, as before.
bool Session::place_only(const Message& m) {
  return std::holds_alternative<LinkSound>(m) || std::holds_alternative<LinkEffect>(m) ||
         std::holds_alternative<EnemySound>(m) || std::holds_alternative<RogueWave>(m) ||
         std::holds_alternative<NaviSample>(m) ||
         std::holds_alternative<NaviState>(m) ||
         std::holds_alternative<BossRing>(m) ||    // (a boss fight's fire or ice ring)
         std::holds_alternative<MirrorBody>(m);  // (design-boss-darklink-morpha-0144 B2: a Dark Link body)
}

void Session::send_to_place(ConnectionId from, const Connection& sender, std::uint8_t channel, const Message& m) {
  if (race_held(m)) return;
  std::vector<std::uint8_t> bytes;
  if (encode(m, bytes) != Error::none) return;
  const bool navi = std::holds_alternative<NaviSample>(m);
  for (const auto& [id, r] : connections_) {
    if (same_game(id, from) || r.state != State::joined) continue;
    if (!sender.scene.empty() && !r.scene.empty() && !same_place(sender.scene, r.scene)) {
      ++stats_.interest_skipped;
      continue;
    }
    if (navi && peer_linked(from, id)) {   // (its Steam guest link carries it)
      ++stats_.peer_link_skipped;
      continue;
    }
    actions_.push_back(SendAction{id, channel, bytes});
  }
}

void Session::withhold(Connection& c, MessageType type) {
  if (const auto lane = ring_lane_of(type)) ++c.ring_withheld[static_cast<std::size_t>(*lane)];
}

void Session::send_to_others(ConnectionId except, std::uint8_t channel, const Message& m) {
  if (race_held(m)) return;
  std::vector<std::uint8_t> bytes;
  if (encode(m, bytes) != Error::none) return;
  for (const auto& [id, c] : connections_) {
    if (!same_game(id, except) && c.state == State::joined) {
      actions_.push_back(SendAction{id, channel, bytes});
    }
  }
}

// Heroes vs Villains (docs/heroes-villains.md): what hv_ answers goes on channel 0, to one player or to all; an
// ended possession frees its enemy for the owner rules.
HvPreflight Session::hv_check() const {
  std::vector<protocol::HvPlayerFacts> facts;
  std::size_t heroes = 0;
  std::size_t villains = 0;
  for (const auto& [cid, c] : connections_) {
    if (c.state != State::joined) continue;
    // A seat is its game's: the game's pack, mods and release.
    const Connection* game = &c;
    if (c.parent) {
      if (auto it = connections_.find(*c.parent); it != connections_.end()) game = &it->second;
    }
    protocol::HvPlayerFacts f;
    f.number = c.number;
    f.host = host_ && *host_ == cid;
    f.ready = game->hv_ready;
    f.mods = c.mods ? &*c.mods : game->mods ? &*game->mods : nullptr;
    f.release = game->release;
    facts.push_back(std::move(f));
    (hv_.staged_side(c.number) == protocol::HvSide::villain ? villains : heroes) += 1;
  }
  std::sort(facts.begin(), facts.end(), [](const auto& a, const auto& b) { return a.number < b.number; });
  return protocol::hv_preflight(facts, race_, heroes, villains, hv_.kept_place());
}

void Session::hv_recheck(std::uint64_t now_us) {
  if (!hv_.staged()) {
    hv_told_.reset();
    hv_pending_ = false;
    return;
  }
  HvPreflight now = hv_check();
  if (hv_told_ && *hv_told_ == now) {
    hv_pending_ = false;
    return;
  }
  if (hv_told_ && now_us - hv_told_us_ < kHvPreflightGapUs) {
    hv_pending_ = true;
    return;
  }
  hv_told_ = std::move(now);
  hv_told_us_ = now_us;
  hv_pending_ = false;
  for (const auto& [id, c] : connections_) {
    if (c.state == State::joined) send(id, kChannelSession, *hv_told_);
  }
}

// HV_SETUP as the server tells it: the stage, and with a started setup its place's scene and entrance start point
// (Phase 2: each game goes there once per setup number; empty: the whole world).
HvSetup Session::hv_setup_message() const {
  HvSetup m{hv_.stage(), hv_.setup_number(), hv_.setup_flags(), {}, {}};
  if (m.stage == HvStage::started) {
    if (const auto row = protocol::hv_place_row(hv_.place())) {
      m.scene = std::string(protocol::kHvPlaces[*row].scene);
      m.start = std::string(protocol::kHvPlaces[*row].start);
    }
  }
  return m;
}

void Session::hv_tell_stage() {
  const HvStage stage = hv_.stage();
  if (stage == hv_stage_told_) return;
  hv_stage_told_ = stage;
  const HvSetup m = hv_setup_message();
  for (const auto& [id, c] : connections_) {
    if (c.state == State::joined) send(id, kChannelSession, m);
  }
}

// HV_SETUP from a game: the host's Start or Stop; anyone else's is dropped. A Start is checked here, by what the
// server holds (design-hv-setup-menu-0144): refused, the host gets the check again and nothing starts.
void Session::on_hv_setup(ConnectionId id, const HvSetup& m, std::uint64_t now_us) {
  if (!host_ || *host_ != id) {
    ++stats_.hv_dropped;
    return;
  }
  if (m.stage == HvStage::started) {
    if (hv_.stage() != HvStage::staged) {
      ++stats_.hv_dropped;
      return;
    }
    const HvPreflight check = hv_check();
    if (!protocol::hv_start_ok(check, m.flags)) {
      ++stats_.hv_start_refused;
      std::string why;
      if (const std::uint8_t s = check.session & static_cast<std::uint8_t>((m.flags & protocol::kHvSetupTestAlone) != 0
                                                                              ? ~protocol::kHvSessionAlone
                                                                              : 0xff);
          s != 0) {
        why = "session " + std::string(protocol::hv_session_word(static_cast<std::uint8_t>(protocol::hv_first_bit(s))));
      } else {
        for (const auto& p : check.players) {
          if (p.bits == 0) continue;
          why = "player " + std::to_string(p.player) + " " +
                std::string(protocol::hv_check_word(protocol::hv_first_bit(p.bits)));
          break;
        }
      }
      log("hv start refused: " + why);
      hv_told_ = check;
      hv_told_us_ = now_us;
      hv_pending_ = false;
      send(id, kChannelSession, check);
      return;
    }
    hv_send(hv_.start(m.flags, now_us), false);
    log("hv setup: #" + std::to_string(hv_.setup_number()) + " started by player " +
        std::to_string(connections_.at(id).number) + " (" + std::to_string(player_count()) + " players, place " +
        (hv_.place().empty() ? std::string("world") : hv_.place()) +
        ((m.flags & protocol::kHvSetupTestAlone) != 0 ? ", test alone" : "") + ")");
  } else if (m.stage == HvStage::staged) {
    if (hv_.stage() != HvStage::started) {
      ++stats_.hv_dropped;
      return;
    }
    hv_send(hv_.stop(now_us), false);
    log("hv setup: #" + std::to_string(hv_.setup_number()) + " stopped");
  } else {
    ++stats_.hv_dropped;
    return;
  }
  hv_tell_stage();
  hv_tell_count();
  hv_recheck(now_us);
}

void Session::hv_send(const HvResult& r, bool count) {
  for (const ObjectId& oid : r.unlock) {
    if (auto it = objects_.find(oid); it != objects_.end()) it->second.possessed_by.reset();
  }
  for (const HvOut& o : r.out) {
    if (o.to != 0) {
      if (auto to = connection_of(o.to)) send(*to, kChannelSession, o.message);
      continue;
    }
    for (const auto& [id, c] : connections_) {
      if (c.state == State::joined) send(id, kChannelSession, o.message);
    }
  }
  if (count) hv_tell_count();
}

// A side changed: the automatic difficulty counts the Heroes (R7).
void Session::hv_tell_count() {
  const auto villains = static_cast<std::size_t>(std::count_if(connections_.begin(), connections_.end(), [this](const auto& e) {
    return e.second.state == State::joined && hv_.side(e.second.number) == protocol::HvSide::villain;
  }));
  if (villains != hv_villains_) {
    hv_villains_ = villains;
    tell_difficulty_all();
  }
}

bool Session::pvp_between(std::uint8_t attacker, std::uint8_t victim, std::uint64_t now_us) const {
  return hv_.on() ? hv_.hit_allowed(attacker, victim, now_us) : pvp_;
}

// POSSESS_ASK: the take rules (hv_) with what the server knows of the enemy; a take gives the Villain's game the
// owner and locks it there until it is released.
void Session::on_possess_ask(ConnectionId id, Connection& c, const PossessAsk& m, std::uint64_t now_us) {
  HvTarget t;
  auto it = objects_.find(m.id);
  if (it != objects_.end()) {
    const Object& o = it->second;
    t.known = o.present.contains(id);
    t.dead = o.removed;
    t.boss_or_group = o.boss || o.own_owner || group_of(o) != 0;
    const auto d = distance_to(c, o, now_us);  // no fresh place of the Villain or of the enemy: out of reach
    t.in_reach = o.scene == c.scene && d && *d <= kHvReachM;
    t.busy = busy(c) || (c.status & status::in_cutscene) != 0;
    t.outside = !hv_.area().empty() && o.scene != hv_.area();
    // Its own game's BOSS_ROOM says it is in the room; elsewhere in the dungeon the normal rules hold.
    t.boss_room = in_boss_room(c, now_us);
    // Ambush protection: engaged by its last fight (or its last chase of a Hero) within the host's seconds, or by
    // chasing a Hero now.
    const protocol::HvSettings& rules = hv_.rules();
    const bool chasing = rules.engaged == protocol::HvEngaged::chasing;
    const std::uint64_t at = chasing ? o.hero_chase_at : o.fought_at;
    t.engaged = at != 0 && now_us - at < rules.lock_s * 1'000'000ull;
    for (const auto& [other_id, other] : connections_) {
      if (other.number == 0 || other.scene != o.scene || hv_.side(other.number) != protocol::HvSide::hero) continue;
      if (o.chased_by.contains(other_id)) t.engaged = true;  // it noticed them (a Villain's copy does not count)
      if (chasing && o.owner == other_id && o.owner_targets == other_id) t.engaged = true;
      const auto far = distance_to(other, o, now_us);
      if (far && (!t.hero_m || *far < *t.hero_m)) t.hero_m = *far;
      if (far && rules.protect && hv_.shielded(other.number, now_us) && (!t.shielded_m || *far < *t.shielded_m)) {
        t.shielded_m = *far;
      }
    }
    if (!rules.ambush) t.engaged = false;
  }
  const PossessReason why = hv_.check_take(c.number, m.id, m.kind, t, now_us);
  if (why != PossessReason::none) {
    ++stats_.hv_take_refused;
    hv_send(hv_.refused(c.number, m.id, why, now_us));
    return;
  }
  Object& o = it->second;
  if (!o.owner || *o.owner != id) {
    std::uint8_t old = 0;
    if (o.owner) {
      if (auto owner = connections_.find(*o.owner); owner != connections_.end()) old = owner->second.number;
    }
    change_owner(m.id, o, id, old, now_us, "a Villain took it (Heroes vs Villains)");
  }
  o.possessed_by = id;
  ++stats_.hv_takes;
  hv_send(hv_.took(c.number, m.id, o.epoch, now_us));
}

bool Session::in_boss_room(const Connection& c, std::uint64_t now_us) {
  return !c.boss_room_scene.empty() && c.boss_room_scene == c.scene && now_us - c.boss_room_us < kBossRoomFreshUs;
}

// RAISE_ASK (design-hv-open-options-0152 M1): the take rules for the place asked for; allowed, the Malice is paid and the
// Villain's own game makes the enemy.
void Session::on_raise_ask(Connection& c, const RaiseAsk& m, std::uint64_t now_us) {
  if (!hv_.raise_due(c.number, now_us)) {
    ++stats_.hv_raise_dropped;
    return;
  }
  const auto from_place = [&](const Connection& o) -> std::optional<double> {
    if (!o.position || (now_us > o.position_at && now_us - o.position_at > config_.position_stale_us)) return std::nullopt;
    return metres(*o.position, m.at);
  };
  HvTarget t;
  const auto mine = from_place(c);
  t.in_reach = mine && *mine <= kHvRaiseReachM;
  t.busy = busy(c) || (c.status & status::in_cutscene) != 0;
  t.outside = !hv_.area().empty() && c.scene != hv_.area();
  t.boss_room = in_boss_room(c, now_us);
  for (const auto& [other_id, other] : connections_) {
    if (other.number == 0 || other.scene != c.scene || hv_.side(other.number) != protocol::HvSide::hero) continue;
    const auto far = from_place(other);
    if (!far) continue;
    if (!t.hero_m || *far < *t.hero_m) t.hero_m = *far;
    if (hv_.rules().protect && hv_.shielded(other.number, now_us) && (!t.shielded_m || *far < *t.shielded_m)) {
      t.shielded_m = *far;
    }
  }
  const PossessReason why = hv_.check_raise(c.number, m.kind, t, now_us);
  ++(why == PossessReason::none ? stats_.hv_raises : stats_.hv_raise_refused);
  hv_send(hv_.raise_answer(c.number, m.ask, why, now_us));
}

std::uint8_t Session::max_players() const {
  if (config_.max_players == 0) return 1;
  return config_.max_players < kMaxPlayers ? config_.max_players : kMaxPlayers;
}

// Interest (SessionConfig::near_distance): who gets this sample or pose.
void Session::send_streamed(ConnectionId from, const Connection& sender, std::uint8_t channel,
                            const Message& m, std::uint64_t now_us) {
  const bool pose = std::holds_alternative<PlayerPose>(m);
  std::vector<std::uint8_t> bytes;
  if (encode(m, bytes) != Error::none) return;
  std::size_t receivers = 0;
  for (const auto& [id, r] : connections_) {
    if (!same_game(id, from) && !r.parent && r.state == State::joined) ++receivers;
  }
  const double share = receivers == 0 || config_.pose_upload_bytes_per_second == 0
                           ? 0.0
                           : static_cast<double>(config_.pose_upload_bytes_per_second) / receivers;
  const std::size_t n = sender.number <= kMaxPlayers ? sender.number : 0;
  for (auto& [id, r] : connections_) {
    if (same_game(id, from) || r.parent || r.state != State::joined) continue;
    // By place, not scene (row 221): a child and an adult in the two eras of one place draw each other's puppet,
    // which needs every pose and sample, as in one scene. Another place: markers only.
    const bool same = sender.scene.empty() || r.scene.empty() || same_place(sender.scene, r.scene);
    bool near = same;
    if (same && sender.position && r.position) {
      const auto& a = *sender.position;
      const auto& b = *r.position;
      const float dx = a[0] - b[0], dy = a[1] - b[1], dz = a[2] - b[2];
      near = dx * dx + dy * dy + dz * dz <= config_.near_distance * config_.near_distance;
    }
    std::uint32_t every = 1;
    if (pose) {
      if (!same) {
        ++stats_.interest_skipped;
        continue;
      }
      if (!near) every = config_.far_pose_every;
    } else if (!same) {
      every = config_.other_scene_sample_every;
    }
    // (its Steam guest link carries it; a pose not once the sender's link poses went over its cap)
    if (peer_linked(from, id) && !(pose && peer_poses_by_server(from, id))) {
      ++stats_.peer_link_skipped;
      continue;
    }
    std::uint32_t& due = pose ? r.poses_due[n] : r.samples_due[n];
    const bool take = every <= 1 || due % every == 0;
    ++due;
    if (!take) {
      ++stats_.interest_skipped;
      continue;
    }
    if (pose && share > 0) {
      // Refilled with time, bursts of up to a quarter second.
      const double since = r.upload_time == 0 ? 0.0 : static_cast<double>(now_us - r.upload_time) / 1e6;
      r.upload_time = now_us;
      r.upload_budget = std::min(share / 4, r.upload_budget + share * since);
      if (r.upload_budget < static_cast<double>(bytes.size()) && since > 0) {
        ++stats_.upload_capped;
        continue;
      }
      r.upload_budget -= static_cast<double>(bytes.size());
    }
    stats_.stream_bytes += bytes.size();
    actions_.push_back(SendAction{id, channel, bytes});
  }
}

bool Session::trial_run_on() const {
  const auto on = [](const Connection& c) {
    const auto* run = mod_data_value(c.mod_data, "coop", "trial_run");
    return run != nullptr && !run->empty();
  };
  // The official (dedicated) game has no host: its first joiner holds host_ but no host's powers (hosts_rules), so a
  // stranger's trial_run never raises the caps there.
  if (config_.dedicated || !host_) return false;
  const auto host = connections_.find(*host_);
  return host != connections_.end() && on(host->second);
}

// (Navi) New Game+: the level of the player with the host's powers (hosts_rules), as its game says it.
std::uint8_t Session::ngplus_now() const {
  if (!host_ || !hosts_rules(*host_)) return 0;
  const auto host = connections_.find(*host_);
  if (host == connections_.end()) return 0;
  const auto* level = mod_data_value(host->second.mod_data, "coop", "ngplus");
  return level != nullptr && level->size() == 1 ? std::min(level->front(), kMaxNgPlus) : std::uint8_t{0};
}

void Session::log_ngplus() {
  const std::uint8_t level = ngplus_now();
  if (level == ngplus_logged_) return;
  ngplus_logged_ = level;
  const Difficulty now = difficulty();
  log("New Game+ " + std::to_string(level) + ": life " + std::to_string(now.values.hp_pct) + "%, damage " +
      std::to_string(now.values.damage_pct) + "%, bosses life " + std::to_string(now.values.boss_hp_pct) + "%");
}

bool Session::spawn_allowed(Connection& c, const ObjectSpawn& spawn, protocol::spawn_guard::Kind kind,
                            std::uint64_t now_us) {
  namespace guard = protocol::spawn_guard;
  // design-rogue-bosses B0: a Trial boss wave's mini-boss is a made boss only while the host's run is on; in story
  // play (or on the official game) it is refused as any other boss body.
  // design-trial-six-merge-0153: the run's chests and pots too.
  if ((kind == guard::Kind::trial_boss || kind == guard::Kind::trial_prop) && !trial_run_on()) {
    kind = guard::Kind::refused;
  }
  // fix-dmt-rocks-spawn-guard-0152: the trail's rocks only from a player on the trail.
  if (kind == guard::Kind::trail_rock && !guard::IsTrailRockScene(c.scene)) kind = guard::Kind::refused;
  std::size_t live = 0;
  if (kind != guard::Kind::refused) {
    for (const auto& [oid, o] : objects_) {
      if (o.made && !o.removed && oid.kind == ObjectKind::made && oid.maker == c.number && o.spawn_kind == kind) {
        ++live;
      }
    }
  }
  const bool trial = (kind == guard::Kind::enemy || kind == guard::Kind::trial_boss || kind == guard::Kind::trial_prop) &&
                     trial_run_on();
  // fix-placed-announce-burst-0151: Link distance only for what a game makes at its own Link (ReachJudged); a place
  // that is not finite is refused for every kind.
  if (kind != guard::Kind::refused && spawn_far(c, spawn, now_us) &&
      (guard::ReachJudged(kind, spawn.actor, spawn.flags) || !spawn_place_finite(spawn))) {
    ++stats_.spawn_refused_far;
    guard_refused(c, (spawn.actor.size() <= 64 ? spawn.actor : spawn.actor.substr(0, 64) + "...") +
                         ": far from its Link", now_us);
    return false;
  }
  const guard::Verdict v = c.spawn_budget.Take(kind, trial, live, now_us);
  if (v == guard::Verdict::ok) return true;
  if (v == guard::Verdict::actor) ++stats_.spawn_refused_actor;
  if (v == guard::Verdict::many) ++stats_.spawn_refused_many;
  if (v == guard::Verdict::fast) ++stats_.spawn_refused_fast;
  // fix-autokick-honest-world-changes-0151: only an actor no game makes counts toward the auto-kick; too many alive or
  // too fast is volume an honest game reaches (a form copy's wave, a Trial room) and is only refused.
  guard_refused(c,
                (spawn.actor.size() <= 64 ? spawn.actor : spawn.actor.substr(0, 64) + "...") + ": " +
                    std::string(guard::Text(v)) + " (live " + std::to_string(live) + (trial ? ", trial run on" : "") +
                    ")",
                now_us, /*toward_kick=*/v == guard::Verdict::actor);
  return false;
}

bool Session::spawn_place_finite(const ObjectSpawn& spawn) {
  if (!spawn.state.position) return true;
  const Vec3& at = *spawn.state.position;
  return std::isfinite(at[0]) && std::isfinite(at[1]) && std::isfinite(at[2]);
}

bool Session::spawn_far(const Connection& c, const ObjectSpawn& spawn, std::uint64_t now_us) const {
  namespace guard = protocol::spawn_guard;
  if (!spawn.state.position) return false;
  const Vec3& at = *spawn.state.position;
  if (!std::isfinite(at[0]) || !std::isfinite(at[1]) || !std::isfinite(at[2])) return true;
  if (!c.position || now_us - c.position_at > guard::kWorldPlaceFreshUs) return false;
  const float dx = at[0] - (*c.position)[0], dy = at[1] - (*c.position)[1], dz = at[2] - (*c.position)[2];
  return !(dx * dx + dy * dy + dz * dz <= guard::kSpawnReachM * guard::kSpawnReachM);
}

bool Session::placed_announce_allowed(ConnectionId id, Connection& c, const Object& o, const ObjectSpawn& spawn,
                                      std::uint64_t now_us) {
  namespace guard = protocol::spawn_guard;
  const std::string actor = spawn.actor.size() <= 64 ? spawn.actor : spawn.actor.substr(0, 64) + "...";
  // fix-placed-announce-far-0144: not judged by distance to its Link. A placed actor's place is the map's: a large
  // scene's (Hyrule Field, a Death Mountain Trail wall) are made and announced by their owner well over kSpawnReachM
  // from its Link, and refused once, never sent again: unshared for the whole visit. What a lying game cannot fake
  // cheaply judges it instead: listed in its scene's OBJECT_PRESENT and owned (caller), no rename, the live cap + rate.
  if (const auto& at = spawn.state.position;
      at && (!std::isfinite((*at)[0]) || !std::isfinite((*at)[1]) || !std::isfinite((*at)[2]))) {
    ++stats_.placed_announce_refused;
    guard_refused(c, "placed announce " + actor + ": no finite place", now_us);
    return false;
  }
  if (!o.actor.empty()) {
    if (o.actor == spawn.actor) return true;  // its owner's announce again (a hand-over, a room's keyed values)
    ++stats_.placed_announce_refused;
    guard_refused(c, "placed announce " + actor + ": renames " + o.actor, now_us);
    return false;
  }
  std::size_t live = 0;
  for (const auto& [oid, other] : objects_) {
    if (oid.kind == ObjectKind::placed && other.owner == id && !other.actor.empty() && !other.removed &&
        other.scene == c.scene) {
      ++live;
    }
  }
  // fix-placed-announce-burst-0151: sized to the scene (spawn_guard.hpp): the placed objects it lists here.
  std::size_t listed = 0;
  for (const ObjectId& p : c.present) {
    if (p.kind == ObjectKind::placed) ++listed;
  }
  const std::size_t cap = std::max(guard::kPlacedAnnounceLive, listed);
  // fix-placed-announce-residual-0152: the burst is the whole visit's, not the room's: a dungeon's rooms come and go
  // in one scene, and what the rooms before took is still counted. A name taken before in this visit (its room was
  // unloaded and forgotten, then came back) costs nothing.
  const auto burst =
      static_cast<std::uint32_t>(std::max<std::size_t>(guard::kPlacedAnnounceBurst, c.placed_visit.size()));
  const auto visit = c.placed_visit.find(spawn.id);
  const bool again = visit != c.placed_visit.end() && !visit->second.empty() && visit->second == spawn.actor;
  const char* why = live >= cap ? "too many alive"
                    : !again && !c.placed_announce_rate.Take(now_us, burst, guard::kPlacedAnnounceRefillUs)
                        ? "too fast"
                        : nullptr;
  if (why == nullptr) {
    if (visit != c.placed_visit.end()) visit->second = spawn.actor;
    return true;
  }
  ++stats_.placed_announce_refused;
  guard_refused(c, "placed announce " + actor + ": " + why + " (live " + std::to_string(live) + ")", now_us,
                /*toward_kick=*/false);  // fix-autokick-honest-world-changes-0151: volume, not proof
  return false;
}

bool Session::world_allowed(Connection& c, const std::string& scene, const Vec3* at, bool move, const char* what,
                            std::uint64_t now_us, const Message& message, std::uint8_t channel) {
  namespace guard = protocol::spawn_guard;
  const char* why = nullptr;
  std::string where;  // how far, and both places: a report then shows what made it
  bool fast = false;  // over its rate (never toward the kick), not an impossible change
  if (scene != c.scene && scene != c.named_before) {
    // fix-regress-hookshot-0144: the samples (another, unreliable channel) may not have reached the scene this reliable
    // change was made in yet: just after a scene load, or a joiner before its first sample (v0.14.3 took them all).
    // Held until its samples reach it (release_world_held, after that sample's Link place); a lying game's change for a scene it is not in never is.
    if (scene.empty()) {
      why = "another scene";
    } else {
      if (!c.world_held.empty() &&
          (c.world_held_scene != scene || now_us - c.world_held_since > guard::kWorldHeldUs)) {
        drop_world_held(c, "its samples never reached that scene", now_us);
      }
      if (c.world_held.empty()) {
        c.world_held_scene = scene;
        c.world_held_since = now_us;
      }
      if (c.world_held.size() < guard::kWorldHeldMax) {
        c.world_held.emplace_back(channel, message);
        ++stats_.world_held;
      } else {
        ++stats_.world_change_refused;  // (a flood for a scene it is not in: not judged, never relayed)
      }
      return false;
    }
  } else if (at != nullptr && scene == c.scene && c.position && now_us - c.position_at <= guard::kWorldPlaceFreshUs) {
    const float dx = (*at)[0] - (*c.position)[0], dy = (*at)[1] - (*c.position)[1], dz = (*at)[2] - (*c.position)[2];
    const float d2 = dx * dx + dy * dy + dz * dz;
    if (!(d2 <= guard::kWorldReachM * guard::kWorldReachM)) {
      why = "far from its Link";
      char text[160];
      std::snprintf(text, sizeof text, " (%.0f m: at %.1f %.1f %.1f, Link %.1f %.1f %.1f)",
                    static_cast<double>(std::sqrt(d2)), static_cast<double>((*at)[0]), static_cast<double>((*at)[1]),
                    static_cast<double>((*at)[2]), static_cast<double>((*c.position)[0]),
                    static_cast<double>((*c.position)[1]), static_cast<double>((*c.position)[2]));
      where = text;
    }
  }
  if (why == nullptr) {
    const auto* moved = move ? std::get_if<WorldMove>(&message) : nullptr;
    const bool ok = moved != nullptr ? c.world_moves.Take(moved->hash, now_us)
                                     : c.world_rate.Take(now_us, guard::kWorldBurst, guard::kWorldRefillUs);
    if (ok) return true;
    why = "too fast";
    fast = true;
  }
  ++stats_.world_change_refused;
  // fix-autokick-honest-world-changes-0151: over its rate is refused (never relayed) but is no proof of a lying game: a
  // fast honest grass cut, a bulk pot break or a form copy's moves pass it (v0.15.0: an honest guest kicked and held out
  // of a public game for cutting Bottom of the Well's grass). Only an impossible change (far from its Link) counts.
  guard_refused(c, std::string(what) + " in " + scene + ": " + why + where, now_us, /*toward_kick=*/!fast);
  return false;
}

void Session::release_world_held(ConnectionId id, Connection& c, std::uint64_t now_us) {
  if (c.world_held.empty() || c.world_held_scene != c.scene) return;
  if (now_us - c.world_held_since > protocol::spawn_guard::kWorldHeldUs) {
    drop_world_held(c, "its samples reached that scene too late", now_us);
    return;
  }
  auto held = std::exchange(c.world_held, {});
  c.world_held_scene.clear();
  for (auto& [channel, m] : held) {
    if (auto* cut = std::get_if<GrassCut>(&m)) {
      on_grass_cut(id, c, *cut, now_us);
    } else {
      on_world(id, c, channel, m, now_us);
    }
  }
}

void Session::drop_world_held(Connection& c, const char* why, std::uint64_t now_us) {
  const std::size_t n = std::exchange(c.world_held, {}).size();
  stats_.world_change_refused += n;
  guard_refused(c, std::to_string(n) + " world changes held for " + c.world_held_scene + ": " + why, now_us,
                /*toward_kick=*/false);
  c.world_held_scene.clear();
}

void Session::guard_refused(Connection& c, const std::string& what, std::uint64_t now_us, bool toward_kick) {
  ++c.guard_refused;
  ++c.spawn_refused_unlogged;
  constexpr std::uint64_t kLogEveryUs = 60'000'000;
  if (c.spawn_refused_logged_us == 0 || now_us - c.spawn_refused_logged_us >= kLogEveryUs) {
    log("spawn guard: refused player " + std::to_string(c.number) + " (" + c.nickname + ") in " +
        (c.scene.empty() ? std::string("?") : c.scene) + ": " + what + "; " +
        std::to_string(c.spawn_refused_unlogged) + " refused since the last line, " + std::to_string(c.guard_refused) +
        " since it joined");
    c.spawn_refused_logged_us = now_us == 0 ? 1 : now_us;
    c.spawn_refused_unlogged = 0;
  }
  // fix-public-automod-0144: a flood of them gets the game kicked by the server (public and dedicated games).
  if (toward_kick) note_refused(c, "spawns or world changes", now_us);
}

// fix-made-id-restart-clash-0153: its game made an id another player's game still has (an earlier game of that player
// number made it). The numbers start at the WELCOME's time so that this cannot be; if it is, the others do not see the
// new enemy, and the log says so (one line a minute at most).
void Session::note_made_clash(Connection& c, const ObjectSpawn& spawn, const std::string& scene, std::uint64_t now_us) {
  constexpr std::uint64_t kLogEveryUs = 60'000'000;
  if (c.made_clash_logged_us != 0 && now_us - c.made_clash_logged_us < kLogEveryUs) return;
  c.made_clash_logged_us = now_us == 0 ? 1 : now_us;
  log("made spawn refused: player " + std::to_string(c.number) + "'s " +
      (spawn.actor.size() <= 64 ? spawn.actor : spawn.actor.substr(0, 64) + "...") + " " +
      std::to_string(spawn.id.maker) + ":" + std::to_string(spawn.id.value) + " is still alive in " +
      (scene.empty() ? std::string("?") : scene));
}

std::uint64_t Session::guard_refusals(std::uint8_t number) const {
  for (const auto& [id, c] : connections_) {
    if (c.number == number && c.state == State::joined) return c.guard_refused;
  }
  return 0;
}

void Session::log(const std::string& line) const {
  if (config_.log) config_.log(line);
}

// Steam guest links (design-steam-relay-0144 phase 5, design-direct-links-0142 r4). Only the host's Steam helper's
// ports count: a relay-room guest, a direct guest and the host's own game are never Steam guests, so never offered,
// and no message, log line or stat here holds an address or a member id.
void Session::set_steam_member(std::uint16_t port, std::uint64_t member) {
  if (port == 0) {   // the host's Steam helper is gone: none of its ports is a Steam guest's any more
    steam_members_.clear();
    return;
  }
  if (member == 0) {
    steam_members_.erase(port);
  } else {
    steam_members_[port] = member;
  }
}

// A Steam guest's member: the host helper's port names it (Steam itself said who is calling); else the member its
// own STEAM_HERE named (design-direct-connection-0144: any way in; a false one gives a link that never comes up,
// as the pair key seals its frames, so the server keeps relaying).
std::uint64_t Session::steam_member_of(const Connection& c) const {
  if (c.address && ipv4_of(*c.address) == 0x7f000001u && c.port && *c.port != 0) {
    if (const auto it = steam_members_.find(*c.port); it != steam_members_.end()) return it->second;
  }
  return c.steam_claim;   // (0 until its game said STEAM_HERE, or with that game's Steam switch off)
}

// Steam ways (design-direct-connection-0144). No message, log line or stat holds an address or a member id.
// Addendum 0151 (owner 12-20, "steam relay the default"): in every game, public and official ones too. The one switch
// is the game's LICHII_COOP_STEAM (off: it never says STEAM_HERE, nor does its host's helper say ME). The cost, said in
// docs/play-online.md: two linked players' games learn each other's Steam id, strangers' in a public game too. An
// official (dedicated) game has no host helper (steam_host_ 0): no STEAM_PATH, only guest links between two claims; so
// has a hosted or private game whose host has no Steam (fix-steam-host-no-steam-0151). A claim counts for PEER_OFFER in
// every game: the game says STEAM_HERE only once its helper's guest link port exists (coop/net client.cpp
// flush_steam_here), so no Steam id is given where no link can come up.

void Session::set_steam_host(std::uint64_t member) {
  if (member == steam_host_) return;
  steam_host_ = member;
  for (auto& [id, c] : connections_) {
    if (c.state != State::joined || c.steam_claim == 0) continue;
    if (member == 0) {
      c.steam_expected = false;   // (the helper that was told is gone)
      c.path_on_steam = false;
      if (c.path != 0) {
        c.path = 0;
        send(id, kChannelSession, SteamPath{});
      }
    } else if (c.path == 0) {
      offer_steam_path(id, c);
    }
  }
  if (member == 0) steam_holds_.clear();   // (the helper that kept them is gone)
  log(member == 0 ? "Steam ways: the host's Steam link is gone; every Steam way is withdrawn"
                  : "Steam ways: the host's Steam link is ready");
}

void Session::on_steam_here(ConnectionId id, Connection& c, const SteamHere& m) {
  if (c.parent) {
    ++stats_.steam_here_ignored;
    return;
  }
  if (m.member == c.steam_claim) return;
  if (c.steam_claim != 0) {   // (its Steam link went, or it came back as another account: the old one is over)
    if (c.steam_expected) steam_orders_.push_back(SteamOrder{false, c.steam_claim});
    c.steam_expected = false;
    c.path = 0;
    c.path_on_steam = false;
    c.steam_claim = 0;
  }
  if (m.member == 0) {
    log("player " + std::to_string(c.number) + ": Steam closed");
    return;
  }
  // Two games on one Steam account (or the host's own): the second claim is ignored, so no link between them.
  bool taken = m.member == steam_host_;
  for (const auto& [other_id, other] : connections_) {
    if (other_id != id && (other.steam_claim == m.member || steam_member_of(other) == m.member)) taken = true;
  }
  if (taken) {
    ++stats_.steam_here_ignored;
    log("player " + std::to_string(c.number) + ": Steam open, but that Steam account is in this game already");
    return;
  }
  c.steam_claim = m.member;
  // Back after a lost connection (over either way): the host's helper still EXPECTs it; this connection owns that now.
  if (steam_holds_.erase(m.member) != 0) c.steam_expected = true;
  // A guest who came in through the host's Steam link has its Steam way already.
  const bool by_steam = c.address && ipv4_of(*c.address) == 0x7f000001u && c.port && steam_members_.count(*c.port) != 0;
  log("player " + std::to_string(c.number) + ": Steam open" + (by_steam ? " (joined through Steam)" : ""));
  if (!by_steam && steam_host_ != 0) offer_steam_path(id, c);
}

void Session::offer_steam_path(ConnectionId id, Connection& c) {
  if (++next_path_ == 0) ++next_path_;
  c.path = next_path_;
  protocol::os_random(c.path_key);
  c.path_serials = protocol::ProbeWindow{};
  send(id, kChannelSession, SteamPath{steam_host_, c.path, c.path_key});
  if (!c.steam_expected) steam_orders_.push_back(SteamOrder{true, c.steam_claim});
  c.steam_expected = true;
  ++stats_.steam_paths;
  log("player " + std::to_string(c.number) + ": a Steam way offered (path " + std::to_string(c.path) + ")");
}

std::optional<std::array<std::uint8_t, protocol::kPathProbeBytes>> Session::answer_probe(
    std::span<const std::uint8_t> datagram) {
  return take_probe(datagram, 0, 0).reply;   // (from nowhere: a MOVE never matches a way)
}

Session::ProbeTake Session::take_probe(std::span<const std::uint8_t> datagram, std::uint32_t from_host,
                                       std::uint16_t from_port) {
  ProbeTake out;
  const auto path = protocol::probe_path(datagram);
  if (path && *path != 0) {
    for (auto& [id, c] : connections_) {
      if (c.path != *path || c.state != State::joined) continue;
      const auto probe = protocol::read_probe(datagram, c.path_key);
      if (!probe || (probe->kind != protocol::ProbeKind::ask && probe->kind != protocol::ProbeKind::move)) break;
      protocol::PathProbe reply = *probe;
      if (probe->kind == protocol::ProbeKind::move) {
        // Only to one of its own two ways: a signed MOVE from anywhere else (a copy sent on by a stranger) is nothing.
        const bool first = c.address && c.port && *c.address == from_host && *c.port == from_port;
        const auto steam_port = steam_way_port_of(c);
        const bool steam = !first && steam_port && ipv4_of(from_host) == 0x7f000001u && *steam_port == from_port;
        if ((!first && !steam) || !c.path_serials.take(probe->serial)) break;
        ++stats_.path_moves;
        if (c.path_on_steam != steam) {
          c.path_on_steam = steam;
          log("player " + std::to_string(c.number) + (steam ? ": moved to its Steam way" : ": moved back to its first way"));
          // design-perma-ban-0144 (4.4): its Steam account is proven now (the host's helper named that port): checked
          // against the kept list; a match is taken out as banned at the next tick.
          if (steam && !c.own_pc && bans_->bans() != 0) {
            if (const auto it = steam_members_.find(*steam_port); it != steam_members_.end() && it->second != 0) {
              BanCandidate who;
              who.m = steam_hash(*ids_, it->second);
              if (bans_->check(who, today(), true).verdict == BanVerdict::banned) c.ban_out = true;
            }
          }
        }
        reply.kind = protocol::ProbeKind::moved;
        out.moved = id;
      } else {
        if (!c.path_serials.take(probe->serial)) break;
        ++stats_.path_probes;
        reply.kind = protocol::ProbeKind::answer;
      }
      out.reply = protocol::encode_probe(reply, c.path_key);
      return out;
    }
  }
  ++stats_.path_probes_refused;
  return out;
}

std::optional<std::uint16_t> Session::steam_way_port_of(const Connection& c) const {
  if (c.path == 0 || c.steam_claim == 0) return std::nullopt;
  for (const auto& [port, member] : steam_members_) {
    if (member == c.steam_claim) return port;
  }
  return std::nullopt;
}

std::optional<ConnectionId> Session::steam_way_of(std::uint16_t port) const {
  const auto it = steam_members_.find(port);
  if (it == steam_members_.end()) return std::nullopt;
  for (const auto& [id, c] : connections_) {
    if (c.state == State::joined && c.path != 0 && c.steam_claim == it->second) return id;
  }
  return std::nullopt;
}

std::optional<std::uint16_t> Session::steam_way_port(ConnectionId id) const {
  const auto it = connections_.find(id);
  if (it == connections_.end() || it->second.state != State::joined) return std::nullopt;
  return steam_way_port_of(it->second);
}

bool Session::may_peer_link(ConnectionId a, const Connection& ca, ConnectionId b, const Connection& cb) const {
  if (!config_.steam_links || a == b || same_game(a, b)) return false;
  if (ca.state != State::joined || cb.state != State::joined || ca.parent || cb.parent) return false;
  const std::uint64_t ma = steam_member_of(ca), mb = steam_member_of(cb);
  if (ma == 0 || mb == 0 || ma == mb) return false;
  return !ca.scene.empty() && !cb.scene.empty() && same_place(ca.scene, cb.scene);
}

bool Session::peer_linked(ConnectionId from, ConnectionId to) const {
  for (const PeerPair& p : peer_pairs_) {
    if (p.up_a && p.up_b && ((p.a == from && p.b == to) || (p.a == to && p.b == from))) return true;
  }
  return false;
}

bool Session::peer_poses_by_server(ConnectionId from, ConnectionId to) const {
  for (const PeerPair& p : peer_pairs_) {
    if (p.a == from && p.b == to) return p.poses_server_a;
    if (p.b == from && p.a == to) return p.poses_server_b;
  }
  return false;
}

void Session::review_peer_links() {
  for (std::size_t i = peer_pairs_.size(); i-- > 0;) {
    const PeerPair& p = peer_pairs_[i];
    const auto a = connections_.find(p.a), b = connections_.find(p.b);
    if (a == connections_.end() || b == connections_.end() || a->second.number != p.number_a ||
        b->second.number != p.number_b || !may_peer_link(p.a, a->second, p.b, b->second)) {
      if (p.put_down) {   // (ended already: both games got PEER_END; the place changed, a new offer may come)
        peer_pairs_.erase(peer_pairs_.begin() + static_cast<std::ptrdiff_t>(i));
        continue;
      }
      end_peer_link(i, "not both Steam guests in one place any more");
    }
  }
  if (!config_.steam_links) return;
  for (auto a = connections_.begin(); a != connections_.end(); ++a) {
    for (auto b = std::next(a); b != connections_.end(); ++b) {
      if (!may_peer_link(a->first, a->second, b->first, b->second)) continue;
      const bool offered = std::any_of(peer_pairs_.begin(), peer_pairs_.end(), [&](const PeerPair& p) {
        return p.a == a->first && p.b == b->first;
      });
      if (offered) continue;
      PeerPair p;
      p.a = a->first;
      p.b = b->first;
      p.number_a = a->second.number;
      p.number_b = b->second.number;
      if (++next_peer_link_ == 0) ++next_peer_link_;
      p.link = next_peer_link_;
      PeerOffer offer;
      offer.link = p.link;
      protocol::os_random(offer.pair_key);
      offer.near_distance = config_.near_distance;
      offer.far_pose_every = std::max<std::uint8_t>(config_.far_pose_every, 1);
      offer.other = p.number_b;
      offer.member = steam_member_of(b->second);
      send(p.a, kChannelSession, offer);
      offer.other = p.number_a;
      offer.member = steam_member_of(a->second);
      send(p.b, kChannelSession, offer);
      peer_pairs_.push_back(p);
      ++stats_.peer_offers;
      log("players " + std::to_string(p.number_a) + " and " + std::to_string(p.number_b) +
          ": a Steam guest link offered (link " + std::to_string(p.link) + ")");
    }
  }
}

void Session::end_peer_link(std::size_t index, const char* why) {
  const PeerPair p = peer_pairs_[index];
  peer_pairs_.erase(peer_pairs_.begin() + static_cast<std::ptrdiff_t>(index));
  ++stats_.peer_ends;
  if (const auto a = connections_.find(p.a); a != connections_.end() && a->second.state == State::joined) {
    send(p.a, kChannelSession, PeerEnd{p.number_b, p.link});
  }
  if (const auto b = connections_.find(p.b); b != connections_.end() && b->second.state == State::joined) {
    send(p.b, kChannelSession, PeerEnd{p.number_a, p.link});
  }
  log("players " + std::to_string(p.number_a) + " and " + std::to_string(p.number_b) + ": Steam guest link " +
      std::to_string(p.link) + " ended (" + why + "); their streams go through the server");
}

void Session::on_peer_link(ConnectionId id, const Connection& c, const PeerLink& m) {
  for (PeerPair& p : peer_pairs_) {
    if (p.link != m.link) continue;
    const bool is_a = p.a == id && m.other == p.number_b;
    const bool is_b = p.b == id && m.other == p.number_a;
    if (!is_a && !is_b) break;
    if (p.put_down) return;   // (ended: late words from either game change nothing)
    if (m.worse) {
      // A game saw the link later than the server path for 5 s (PeerLinks): end it for both, keep the pair so this
      // place offers it no new link (review_peer_links drops it once the place changes).
      p.put_down = true;
      p.up_a = p.up_b = false;
      ++stats_.peer_ends;
      send(p.a, kChannelSession, PeerEnd{p.number_b, p.link});
      send(p.b, kChannelSession, PeerEnd{p.number_a, p.link});
      log("players " + std::to_string(p.number_a) + " and " + std::to_string(p.number_b) + ": Steam guest link " +
          std::to_string(p.link) + " put down by player " + std::to_string(c.number) +
          " (later than the server path); their streams go through the server");
      return;
    }
    (is_a ? p.poses_server_a : p.poses_server_b) = m.poses_by_server;
    const bool was = p.up_a && p.up_b;
    (is_a ? p.up_a : p.up_b) = m.up;
    const bool now = p.up_a && p.up_b;
    if (was != now) {
      log("players " + std::to_string(p.number_a) + " and " + std::to_string(p.number_b) + ": Steam guest link " +
          std::to_string(p.link) + (now ? " up: their player streams go by the link"
                                         : " down: their player streams go through the server again"));
    }
    return;
  }
  ++stats_.peer_link_dropped;
}

}  // namespace coop::server
