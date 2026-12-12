#include "session.hpp"

#include "coop/protocol/animation_words.hpp"
#include "coop/protocol/mod_world.hpp"
#include "coop/protocol/race.hpp"
#include "coop/protocol/heroes_villains.hpp"
#include "coop/protocol/scene_place.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <set>
#include <utility>

namespace coop::server {

using namespace coop::protocol;

namespace {

char ascii_lower(char ch) {
  return (ch >= 'A' && ch <= 'Z') ? static_cast<char>(ch - 'A' + 'a') : ch;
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

}  // namespace

std::uint64_t Stats::dropped() const {
  std::uint64_t total = before_welcome + repeated_hello + after_refused + rate_limited +
                        join_dropped + flag_refused + object_refused + damage_dropped +
                        group_refused;
  for (std::uint64_t n : by_error) total += n;
  return total;
}

Session::Session(SessionConfig config)
    : config_(std::move(config)), pvp_(config_.pvp), party_wait_(config_.party_wait), dbno_(config_.dbno) {
  dbno_.set_by = 0;
  difficulty_ = lobby_difficulty();
  for (const std::string& id : config_.kept_bans) {
    if (id.rfind("k:", 0) == 0) banned_ids_.insert(id);   // (SessionConfig::kept_bans: keys only)
  }
}

std::vector<std::string> Session::key_bans() const {
  std::vector<std::string> out;
  for (const std::string& id : banned_ids_) {
    if (id.rfind("k:", 0) == 0 && id.find('/') == std::string::npos) out.push_back(id);
  }
  return out;   // (a std::set: sorted)
}

bool Session::connected(ConnectionId id, std::uint64_t now_us,
                        std::optional<std::uint32_t> address) {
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
  if (address) {
    if (auto it = wrong_guesses_.find(*address);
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
  connections_[id] = std::move(c);
  return true;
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
      refuse(id, c, RefuseReason::wrong_protocol_version, now_us, version_note(*version, session_release_));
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
  std::optional<protocol::RejoinTokenBytes> old_token;
  if (!right && c.rejoin_claim) {
    for (const OldPassword& o : old_passwords_) {
      if (same_proof(o.token, *c.rejoin_claim) && proves(o.password)) {
        right = true;
        password = o.password;
        old_token = o.token;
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
  if (!right) {
    ++stats_.bad_password;
    note_wrong_password(c.address, now_us);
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
  actions_.push_back(EncryptAction{id, *keys});
  keys->wipe();
  c.state = State::awaiting_hello;  // admit() moves it on to joined or closing
  // (a same-network join knew no password: none is kept for its rejoin claim, so
  // the key never becomes an "old password" that works from anywhere)
  c.proved_password = same_network ? std::string() : password;
  admit(id, c, hello, now_us, player_key);
  if (old_token) {
    // Back in with the old password: the token it showed is used up, its new
    // one keeps that way back for the next drop.
    ++stats_.rejoin_old_password;
    const auto it = connections_.find(id);
    if (it != connections_.end() && it->second.state == State::joined) {  // (held or refused: the token stays)
      forget_old_password(*old_token);
      old_passwords_.push_back(OldPassword{it->second.rejoin_token, password});
      log("player " + std::to_string(it->second.number) +
          " rejoined with the join password from before the host changed it");
    }
  }
}

void Session::note_wrong_password(std::optional<std::uint32_t> address, std::uint64_t now_us) {
  if (!address || config_.max_wrong_passwords == 0) return;
  // A hard cap besides the sweep in tick: ENet's connect handshake means
  // each entry is a real address that answered, but keep memory bounded.
  if (wrong_guesses_.size() >= kMaxWrongGuessAddresses && !wrong_guesses_.contains(*address)) {
    return;
  }
  WrongGuesses& g = wrong_guesses_[*address];
  if (g.count == 0 || now_us - g.first_at >= config_.wrong_password_window_us) {
    g.count = 0;
    g.first_at = now_us;
  }
  if (++g.count >= config_.max_wrong_passwords) {
    g.blocked_until = now_us + config_.wrong_password_block_us;
    g.count = 0;
    // No address in the log: the log may be sent to others (collect-logs).
    log("too many wrong join passwords from one address: it is turned away for " +
        std::to_string(config_.wrong_password_block_us / 1'000'000) + " s" +
        // Through a relay every guest is this PC (relay_link.hpp): name it,
        // since the block then turns away all new relayed players.
        (*address == 0x7F000001u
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
    refuse(id, c, *reason, now_us,
           *reason == RefuseReason::wrong_protocol_version ? version_note(hello.protocol_version, session_release_)
                                                           : std::string());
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
  if (lobby_banned(lobby_id(hello.nickname, player_key, std::nullopt, 0), hello.nickname, c.address)) {
    ++stats_.lobby_banned;
    refuse(id, c, RefuseReason::banned, now_us, "banned by the host");
    return;
  }
  // Seed gate (docs/seed-gate.md): only the host's randomizer seed, exactly, or none when the host plays none. Before
  // a rejoin takes an old place and before the host is asked: the host is never asked about a game it can't play with.
  if (const JoinCheck check = world_check(hello); check.gate == JoinGate::refuse) {
    ++stats_.world_refused;
    const char* what = check.mismatch == WorldMismatch::missing       ? " lacks the host's randomizer seed "
                       : check.mismatch == WorldMismatch::other_files ? " has the host's randomizer seed built unlike it: "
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
  if (auto holder = holder_of(hello.nickname)) {
    const Connection& old = connections_.at(*holder);
    if (old.parent) {  // an extra local player's name: never taken over by a rejoin
      refuse(id, c, RefuseReason::name_taken, now_us);
      return;
    }
    const bool quiet = config_.rejoin_stale_us != 0 && c.address && old.address == c.address &&
                       now_us - old.last_heard >= config_.rejoin_stale_us;
    const bool token = c.rejoin_claim && same_proof(*c.rejoin_claim, old.rejoin_token);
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
    ++stats_.rejoined;
    if (!token) ++stats_.rejoined_by_key;
    log("player " + std::to_string(old.number) + " rejoins: " + old.nickname);
    actions_.push_back(DisconnectAction{*holder});
    remove_player(*holder, LeaveReason::timed_out, now_us,
                  "replaced: the same name came back from the same address");
  }
  if (player_count() >= max_players()) {
    refuse(id, c, RefuseReason::server_full, now_us);
    return;
  }
  // Host approval (docs/protocol.md "Host approval"): the host is asked
  // first. Never for the first player in (it hosts: there is nobody to ask),
  // a rejoin that took its old place (preferred is set: that player was let
  // in already), or a player key the host let in before in this hosting
  // (allowed_ids_; remembered_ids_ is the same that also survives a kick)
  // while no player in has that key too (a copied kit).
  if (config_.approve_joins && !approved && preferred == 0 && host_) {
    const std::string who = player_key ? lobby_id(hello.nickname, player_key, std::nullopt, 0) : std::string();
    const bool remembered = player_key && remembered_ids_.contains(who);
    if (!player_key || key_in_use(player_key) || (!remembered && !allowed_ids_.contains(who))) {
      hold(id, c, hello, player_key, now_us);
      return;
    }
    if (remembered) {
      ++stats_.joins_remembered;
      log(hello.nickname + " joins without asking the host: the host said to remember this player");
    } else {
      ++stats_.joins_let_in_before;
      log(hello.nickname + " joins without asking the host: the host let this player in before");
    }
  }
  // A game coming back to a restarted server (protocol 10): its old number
  // when free, so the numbers (colours, objects' owners) do not swap with
  // the order the games notice the restart in (stray, 2026-11-12).
  if (preferred == 0 && hello.previous_number) preferred = *hello.previous_number;

  Welcome welcome;
  welcome.player_number = free_number(preferred);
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
  c.number = welcome.player_number;
  c.nickname = hello.nickname;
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
  c.byte_budget = 2.0 * config_.bytes_per_second;
  c.budget_time = now_us;
  if (player_count() == 1) {
    session_game_build_ = hello.game_build_id;
    session_release_ = coop_release(hello.build_id);
  }

  send(id, kChannelSession, welcome);
  c.rejoin_claim.reset();
  c.rejoin_token = random_nonce();
  send(id, kChannelSession, RejoinToken{c.rejoin_token});
  send_to_others(id, kChannelSession, PlayerJoined{c.number, c.nickname});
  // The first player in hosts. The joiner learns who hosts, then gets the
  // whole flag table, both on the progress channel and so before any
  // FLAG_STATE relayed after this.
  if (!host_) host_ = id;
  send(id, kChannelProgress, Host{connections_.at(*host_).number});
  // PvP on: told at join, after HOST. Off is not told: every
  // game starts each connection with PvP off (docs/protocol.md, "PvP").
  if (pvp_) send(id, kChannelSession, PvpMode{pvp_set_by_, pvp_});
  // Wait for the party on: the same (docs/party-wait.md); off is every game's start.
  if (party_wait_) send(id, kChannelSession, PartyWaitMode{party_wait_set_by_, party_wait_});
  // Down but not out: told at join, on or off (a game starts with it off).
  send(id, kChannelSession, dbno_);
  // Heroes vs Villains: a Hero; the sides and the round, with the mode on.
  hv_send(hv_.join(c.number, now_us));
  // The difficulty in force, always: with this player in, and the others
  // are told when one more player moved the automatic scaler.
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
  send_snapshot(id);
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
  send(*host_, kChannelSession,
       JoinKnock{c.knock, knock_wait_s(), known ? join_knock::known : std::uint8_t{0}, hello.nickname});
  // The joiner learns it waits, and for how long (its game waits that long for WELCOME).
  send(id, kChannelSession, JoinKnock{c.knock, knock_wait_s(), 0, hello.nickname});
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
    // Turned away without asking until the session ends, as a ban (by name without a key).
    if (a.remember) banned_ids_.insert(who);
    refuse(joiner, c, RefuseReason::not_let_in, now_us,
           "the host did not let " + hello.nickname + " in" + (a.remember ? " (and keeps them out)" : ""));
    return;
  }
  ++stats_.joins_allowed;
  if (key) {
    allowed_ids_.insert(who);
    if (a.remember) remembered_ids_.insert(who);
  }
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
  if (std::holds_alternative<Pong>(message)) return;  // our PING answered
  if (std::holds_alternative<FlagSnapshot>(message)) bytes = 0;  // see bytes_per_second
  // The host's save: a few hundred KB at once, paced by the host's game (one
  // part a frame, its outbox capped, each guest answered once) and taken from
  // the host only (on_save). Outside the host's byte and message budgets: a
  // part dropped here would leave the guest's transfer unfinished.
  const bool host_save = std::holds_alternative<SavePart>(message) && id == host_;
  // A split-screen seat's envelope is charged to that seat (on_local), not to
  // its game as well: two to four players on one connection keep their rates.
  const bool seat_envelope =
      (std::holds_alternative<LocalSample>(message) &&
       local_player(id, std::get<LocalSample>(message).seat)) ||
      (std::holds_alternative<LocalMessage>(message) && local_player(id, std::get<LocalMessage>(message).seat));
  // Reliable messages wait in order behind any already waiting, and over the rate they wait instead of being dropped
  // (reliable_queue_max). PING is answered at once or not at all (a late PONG would skew the clock), unreliable ones
  // are dropped as before.
  const bool waits = channel <= kChannelOwnership && !std::holds_alternative<Ping>(message) && !host_save &&
                     !seat_envelope;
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
    c.deferred.push_back({channel, std::move(message), bytes, raw_bytes, now_us});
  };
  if (waits && !c.deferred.empty()) {
    defer();
    return;
  }
  if (!host_save && !seat_envelope && !within_rate(c, channel, bytes, now_us)) {
    if (waits) {
      defer();
    } else {
      count_rate_limited(c, message);
    }
    return;
  }
  dispatch_player_message(id, c, channel, message, now_us, now_us);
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
      dispatch_player_message(id, c, next.channel, next.message, now_us, next.received_us);
    }
  }
}

void Session::dispatch_player_message(ConnectionId id, Connection& c, std::uint8_t channel, Message& message,
                                      std::uint64_t now_us, std::uint64_t received_us) {
  if (const auto* ping = std::get_if<Ping>(&message)) {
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
  if (std::holds_alternative<FlagSet>(message)) {
    on_flag_set(id, c, message, received_us);
    return;
  }
  if (std::holds_alternative<FlagState>(message) || std::holds_alternative<FlagReset>(message)) {
    on_flag_state(id, c, message, now_us);
    return;
  }
  if (std::holds_alternative<SaveAsk>(message) || std::holds_alternative<SavePart>(message)) {
    on_save(id, c, message);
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
    return;
  }
  if (const auto* set = std::get_if<SideSet>(&message)) {
    if (host_ && *host_ == id) hv_send(hv_.assign(set->player, set->side, now_us));
    return;
  }
  if (const auto* ask = std::get_if<PossessAsk>(&message)) {
    on_possess_ask(id, c, *ask, now_us);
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
    if (!hv_.round_from(host_ && *host_ == id, static_cast<std::uint8_t>(round->phase), now_us, r, c.scene)) ++stats_.hv_dropped;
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
      return;
    }
    set_sender(message, c.number);
    send_to_others(id, kChannelProgress, message);
    ++stats_.boss_alive_relayed;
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
  if (auto* cut = std::get_if<GrassCut>(&message)) {
    on_grass_cut(id, c, *cut, now_us);
    return;
  }
  if (std::holds_alternative<DungeonEvent>(message) || std::holds_alternative<SwitchState>(message)) {
    // deku-dungeon-2, room-objects: relayed to the others in the sender's scene, never kept.
    set_sender(message, c.number);
    const std::string& scene = std::holds_alternative<DungeonEvent>(message) ? std::get<DungeonEvent>(message).scene
                                                                             : std::get<SwitchState>(message).scene;
    if (scene != c.scene) return;  // late, from the scene it left
    send_to_scene(scene, id, channel, message);
    ++stats_.relayed;
    return;
  }
  if (const auto* name = std::get_if<PlayerName>(&message)) {
    on_player_name(id, c, name->nickname);
    return;
  }
  if (const auto* lobby = std::get_if<LobbyAction>(&message)) {
    on_lobby(id, *lobby, now_us);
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
  if (std::holds_alternative<Whisper>(message)) {
    on_whisper(id, c, message);
    return;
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
    if (scene != c.scene) return;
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
  if (std::holds_alternative<ObjectSpawn>(message) ||
      std::holds_alternative<ObjectSample>(message) ||
      std::holds_alternative<ObjectRemove>(message) ||
      std::holds_alternative<HandoverState>(message)) {
    on_object_message(id, c, channel, message, now_us);
    return;
  }
  // Where the player is and whether its game runs, for the ownership rules.
  // The place of a sample from a scene it has just left is not its place.
  if (const auto* sample = std::get_if<PlayerSample>(&message)) {
    const bool here = !sample->scene || (!stale_scene(c.sample_scene, c, *sample->scene) &&
                                         set_scene(id, c, *sample->scene, now_us));
    if (here && sample->position) {
      c.position = *sample->position;
      c.position_at = now_us;
    }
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
    if (boss_beaten_.size() < 64 && boss_beaten_.emplace(std::pair{death->boss, death->scene}, kept).second) {
      log("boss " + std::to_string(death->boss) + " died in " + death->scene + " (player " + std::to_string(c.number) +
          "'s game took its death): kept for players who join");
    }
  }
  ledger_take(c, message, now_us);  // bsc-scenes-ledger
  if (std::holds_alternative<PlayerSample>(message) || std::holds_alternative<PlayerPose>(message)) {
    send_streamed(id, c, channel, message, now_us);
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

Difficulty Session::difficulty() const {
  Difficulty d;
  d.set_by = difficulty_set_by_;
  d.auto_scale = difficulty_.auto_scale;
  d.preset = difficulty_.preset;
  d.custom = difficulty_.custom;
  d.values = ngplus_difficulty(difficulty_in_force(difficulty_, scaled_players()), ngplus_);
  return d;
}

// (Navi) New Game+: the host's level, told to everyone in the session at once.
void Session::set_join_password(std::string password) {
  // Each player in keeps the password its game knows, for its rejoin claim only.
  for (const auto& [id, c] : connections_) {
    if (c.state != State::joined || c.parent || c.proved_password.empty() || c.proved_password == password) continue;
    forget_old_password(c.rejoin_token);
    old_passwords_.push_back(OldPassword{c.rejoin_token, c.proved_password});
  }
  // (an old password that is the session's again is no old one)
  std::erase_if(old_passwords_, [&](const OldPassword& o) { return o.password == password; });
  while (old_passwords_.size() > kMaxOldPasswords) old_passwords_.erase(old_passwords_.begin());
  config_.join_password = std::move(password);
}

void Session::forget_old_password(const protocol::RejoinTokenBytes& token) {
  std::erase_if(old_passwords_, [&](const OldPassword& o) { return same_proof(o.token, token); });
}

void Session::set_ngplus(std::uint8_t level) {
  if (level > kMaxNgPlus) level = kMaxNgPlus;
  if (level == ngplus_) return;
  ngplus_ = level;
  tell_boss_difficulty();
  const Difficulty now = difficulty();
  log("New Game+ " + std::to_string(level) + ": life " + std::to_string(now.values.hp_pct) + "%, damage " +
      std::to_string(now.values.damage_pct) + "%, bosses life " + std::to_string(now.values.boss_hp_pct) + "%");
  tell_difficulty_all();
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
  std::erase_if(boss_fights_, [&](const auto& fight) {
    return std::none_of(connections_.begin(), connections_.end(),
                        [&](const auto& entry) { return in_boss_room(entry.second, fight.first); });
  });
  for (auto& [id, c] : connections_) {
    if (c.state != State::joined || c.parent) continue;
    BossDifficulty now;
    if (c.boss_room) {
      if (const auto fight = boss_fights_.find(*c.boss_room); fight != boss_fights_.end()) {
        const DifficultyValues v = ngplus_difficulty(difficulty_in_force(difficulty_, fight->second), ngplus_);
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
}

// Mods (docs/protocol.md, "Mods"). A MOD_LIST is kept per player and passed
// on; MOD_SETTINGS only from the host, kept for the joiners.
void Session::on_mods(ConnectionId id, Connection& c, Message& message, std::uint64_t now_us) {
  if (std::holds_alternative<ModSettings>(message) && (!host_ || *host_ != id)) {
    ++stats_.mod_settings_refused;
    return;
  }
  set_sender(message, c.number);
  if (const auto* list = std::get_if<ModList>(&message)) {
    c.mods = *list;
    log("player " + std::to_string(c.number) + " runs " + std::to_string(list->mods.size()) + " shared mods");
  } else {
    mod_settings_ = std::get<ModSettings>(message);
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
    hv_send(hv_.set_settings(hv, now_us));
  }
  // Seed gate: the host's list (or settings) came: the joiners who wait for its seed check are let in or refused now.
  if (host_ && *host_ == id) recheck_world_waits(now_us);
}

// Seed gate (SessionConfig::seed_gate, docs/seed-gate.md). The first player in hosts and is never checked.
JoinCheck Session::world_check(const Hello& hello) const {
  if (!config_.seed_gate || !host_) return {};
  const Connection& host = connections_.at(*host_);
  return join_check(host.mods ? &*host.mods : nullptr, hello.seeds);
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
// player (forgotten when it leaves), relayed when they change, given to joiners; the bytes are never read.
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
  // Owner rule: only a young (child) Link is lifted, whatever the lifter's age. A lifted player whose last
  // sample says adult, or no age yet, is never asked (not_young), and gets no place: its game freed itself.
  if (it->second.age != Age::child && !std::holds_alternative<LiftAnswer>(message)) {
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
  if (m.outcome == PvpOutcome::taken || m.outcome == PvpOutcome::guard_broken) hv_.hurt(m.attacker, c.number, now_us);
  send_to_place(c.scene, id, kChannelOwnership, message);  // the attacker may be in the other era's scene
  ++stats_.pvp_results_relayed;
  ++stats_.relayed;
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
      " tenths, " + std::to_string(dbno_.revive_life) + " quarter hearts) by player " +
      std::to_string(c.number));
}

// To the downed player only, and only while the mode is on: that game
// counts the hold and decides.
void Session::on_dbno_revive(ConnectionId id, Connection& c, Message& message) {
  const std::uint8_t target = std::get<DbnoRevive>(message).target;
  const auto to = dbno_.on ? connection_of(target) : std::nullopt;
  if (!to || *to == id || !set_sender(message, c.number)) {
    ++stats_.dbno_revives_dropped;
    return;
  }
  send(*to, kChannelOwnership, message);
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
  // Report 138 (4): just after the host's save load, a guest's change to a flag the reset set was most likely sent
  // before that guest had the reset: its old value. Refused, so the save's value stands. Judged by when it reached
  // us (received_us), not when it is handled: one that waited over its sender's rate (run_deferred) still came
  // before. Never the host's own game (its seats included): its changes come after its own load, so they are the
  // save's game going on.
  const bool from_host_game = host_ && same_game(id, *host_);
  if (!from_host_game && received_us < reset_fence_until_ && !reset_fence_.empty()) {
    auto& entries = std::get<FlagSet>(message).flags;
    const std::size_t before = entries.size();
    std::erase_if(entries, [&](const FlagEntry& e) {
      if (e.kind == FlagKind::count_delta) return false;
      const auto it = reset_fence_.find(e.key);
      return it != reset_fence_.end() && it->second != e.value;
    });
    if (entries.size() != before) {
      stats_.reset_fenced += before - entries.size();
      log("player " + std::to_string(c.number) + ": " + std::to_string(before - entries.size()) +
          " flag change(s) refused just after the host's save load (sent before its game had the reset; report 138)");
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
  const auto& flags = std::holds_alternative<FlagReset>(message) ? std::get<FlagReset>(message).flags
                                                                  : std::get<FlagState>(message).flags;
  for (const FlagEntry& e : flags) keep_flag(e);
  if (std::holds_alternative<FlagReset>(message)) on_host_reset(flags, now_us);
  set_sender(message, c.number);
  send_to_others(id, kChannelProgress, message);
  ++stats_.flag_relayed;
  ++stats_.relayed;
}

// The host's save (docs/protocol.md, "Save transfer"). SAVE_ASK goes to the
// host only; SAVE_PART comes from the host only and goes to the player it
// names, or to every other player.
void Session::on_save(ConnectionId id, Connection& c, Message& message) {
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
    ++stats_.save_refused;
    return;
  }
  const std::uint8_t to = std::get<SavePart>(message).to_player;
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

void Session::on_host_reset(const std::vector<FlagEntry>& flags, std::uint64_t now_us) {
  ++stats_.host_resets;
  reset_fence_.clear();
  if (config_.reset_fence_us != 0) {
    for (const FlagEntry& e : flags) reset_fence_[e.key] = e.value;
    reset_fence_until_ = now_us + config_.reset_fence_us;
  }
  // Owners of session-wide kept state add their clear here (docs/flags.md, "Saves").
  world_.forget_kept();  // locked doors' kept breaks (docs/dungeon.md, "Locked doors")
  dead_.clear();         // kills-late: the save's enemies are alive again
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
  if (c.scene == scene) return true;
  const std::set<ObjectId> present = std::exchange(c.present, {});
  const std::string left = std::exchange(c.scene, scene);
  hv_.place(c.number, scene);
  c.position.reset();  // the old scene's place means nothing here
  // A load straight into a boss room (a warp, a teleport, a move in from another scene) sends BOSS_ROOM on the
  // reliable channel before the first PLAYER_SAMPLE of the new scene: a room in the scene entered is kept, else
  // that player was not counted for the fight (issue 402).
  if (c.boss_room_of != scene) c.boss_room.reset();
  tell_boss_difficulty();
  c.replay_due = true;
  c.owners_told_at = now_us;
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
  return true;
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
  if (stale_scene(c.present_scene, c, p.scene) || !set_scene(id, c, p.scene, now_us)) return;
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
      if (e.flags & object_presence::own_logic) o.own_logic.insert(id);  // row 212, as below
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
    } else {
      o.own_logic.erase(id);
    }
    if (e.flags & object_presence::battle_manager) o.battle_manager = true;  // row 222 (orders_root)
    if (e.flags & object_presence::grabbed_here) {
      o.grabbed.insert(id);  // row 232 (grab_owner)
    } else {
      o.grabbed.erase(id);
    }
    // Tell a newcomer who owns it and the epoch to send with; its own made
    // enemy it knows.
    if (refresh || (fresh && !(o.made && o.owner == id))) {
      send(id, kChannelOwnership, owner_message(oid, o));
    }
  }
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
    if (spawn->id.maker != c.number || objects_.count(oid)) {
      ++stats_.object_refused;
      return;
    }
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
    // A kill that crossed a hand-over: the old owner's enemy died before it
    // heard it was no longer the owner. It dies for everyone.
    const bool late = !owner_now && o.owner && o.previous_owner == id &&
                      remove.reason == RemoveReason::dead &&
                      static_cast<std::uint16_t>(remove.epoch + 1) == o.epoch &&
                      now_us - o.changed_at <= config_.late_remove_us;
    if (!owner_now && !late) {
      ++stats_.object_refused;
      return;
    }
    if (late) {
      ++stats_.late_removes;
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
  send(*o.owner, kChannelOwnership, d);
  ++stats_.relayed;
  ++stats_.damage_relayed;
  mark_fight(o, now_us);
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
      if (busy(c) || !has_loaded(id, *root) || root->unready.contains(id)) {
        ++f.refused_unfit;
      } else if (keeps_finish(*root, id)) {  // (its row 215 count and line, as ask_handover's)
        root->candidate.reset();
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
        } else {
          ++f.refused_pending;  // another stun, an unready owner, a finder: kept as it is
        }
      } else if (root->changed_at != 0 && now_us - root->changed_at < config_.stun_handover_cooldown_us) {
        ++f.refused_cooldown;
      } else if (ask_handover(root_id, *root, id, now_us, "a stun by a copy (issue 150)")) {
        ++f.stuns_given;
        ++stats_.boss_to_hitter;
      }
      return;  // a boss is not moved by the distance rule below
    }
    // A hit that takes life stays with the owner (gohma-sync): only a stun (above). With boss_hit_handover: both holds.
    if (d.amount != 0 && config_.boss_hit_handover && root->owner && *root->owner != id && !orders_root(*root) &&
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
    if (mine && *mine <= config_.handover_near_m &&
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
                           std::uint64_t /*now_us*/) {
  // A cut never moves the player: only its samples and OBJECT_PRESENT do. A
  // late one from the scene it has left is still a cut there, kept and passed
  // on. One for a scene nobody is in is dropped: that grass has grown back.
  if (!scene_has_player(cut.scene)) {
    ++stats_.world_unkept;
    return;
  }
  cut.player_number = c.number;
  auto& cuts = grass_[cut.scene];
  const auto same = [&cut](const GrassCut& o) {
    return std::memcmp(o.position.data(), cut.position.data(), sizeof(float) * 3) == 0 &&
           std::memcmp(&o.radius, &cut.radius, sizeof(float)) == 0;
  };
  if (std::any_of(cuts.begin(), cuts.end(), same)) {
    ++stats_.grass_repeated;
    return;
  }
  if (cuts.size() >= kMaxGrassCuts) cuts.pop_front();
  cuts.push_back(cut);
  send_to_scene(cut.scene, id, kChannelSession, cut);
  ++stats_.relayed;
  ++stats_.grass_relayed;
}

// Shared world objects (docs/world.md): breaks and rest places are kept per
// scene in world_ and replayed by set_scene; moves are only passed on. All
// three go to the players in the sender's scene.
void Session::on_world(ConnectionId id, Connection& c, std::uint8_t channel, Message& message,
                       std::uint64_t /*now_us*/) {
  set_sender(message, c.number);
  // As for grass cuts: these never move the player, and one for a scene
  // nobody is in is not kept (the games there have reset it).
  if (auto* b = std::get_if<WorldBreak>(&message)) {
    if (!scene_has_player(b->scene)) {
      ++stats_.world_unkept;
      return;
    }
    if (!world_.on_break(*b)) {
      ++stats_.world_repeated;
      // A lock a second player opened too: the others must hear of it, so
      // the one who spent the second key gives it back (docs/dungeon.md).
      if ((b->flags & world_break::kept) == 0) return;
    }
    send_to_scene(b->scene, id, channel, message);
  } else if (auto* p = std::get_if<WorldPlace>(&message)) {
    if (!scene_has_player(p->scene)) {
      ++stats_.world_unkept;
      return;
    }
    world_.on_place(*p);
    send_to_scene(p->scene, id, channel, message);
  } else if (auto* h = std::get_if<WorldHit>(&message)) {
    if (!scene_has_player(h->scene)) {
      ++stats_.world_unkept;
      return;
    }
    world_.on_hit(*h);
    send_to_scene(h->scene, id, channel, message);
  } else if (auto* k = std::get_if<SignCut>(&message)) {
    if (!scene_has_player(k->scene)) {
      ++stats_.world_unkept;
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
  if (!scene_has_player(scene)) world_.forget(scene);
}

void Session::forget_empty_grass(const std::string& scene) {
  if (!scene_has_player(scene)) grass_.erase(scene);
}

void Session::forget_empty_dead(const std::string& scene) {
  if (!scene_has_player(scene)) dead_.erase(scene);  // the games load it anew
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
  o.takes_turns.erase(id);
  // Row 212: was it one that only a game whose logic made it may own?
  const bool kept = o.own_logic.erase(id) != 0 || !o.own_logic.empty();
  if (o.candidate == id) o.candidate.reset();
  if (o.made) {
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
    ObjectRemove r{number, oid, o.epoch, RemoveReason::gone, {}};
    if (o.last_state && o.last_state->position) r.position = *o.last_state->position;
    const std::string scene = o.scene;
    forget(it);
    send_to_scene(scene, id, kChannelOwnership, r);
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
  for (ConnectionId id : o.present) {
    const auto it = connections_.find(id);
    if (it == connections_.end()) continue;
    const Connection& c = it->second;
    boss_parts::PartPlayer p;
    p.id = id;
    p.number = c.number;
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
  for (ConnectionId other : o.present) {
    if (other == except || !has_loaded(other, o)) continue;
    const Connection& oc = connections_.at(other);
    if (fit_only && busy(oc)) continue;
    const auto d = distance_to(oc, o, now_us);
    // A game whose boss has played its intro before one whose has not
    // (unready): taken only when no other is left (boss-copy-b).
    const bool ready = !o.unready.contains(other);
    bool better = !best;
    if (best && ready != best_ready) {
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
    }
  }
  return best;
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
              coop::protocol::anim::IsStun(a->name))) {  // nor in its stun (its chance time: a phase's own)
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
    if (other == owner || !has_loaded(other, o) || o.unready.contains(other)) continue;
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
      (end ? " (its end)" : ""));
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
  BossLedger::Mark& mark = l.players[c.number];
  if (room != nullptr) {
    if (!l.room) l.scene = room->scene;  // the dungeon's name, over a BOSS_SCENE's
    l.room = true;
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
        l.close_at = stamp(now_us) + kLedgerOutroMaxUs;
      }
      if (scene->kind == BossSceneKind::outro_end) l.close_at = std::min(l.close_at, now_us + kLedgerAfterEndUs);
      break;
  }
}

void Session::ledger_close(std::uint64_t now_us) {
  for (auto it = boss_ledger_.begin(); it != boss_ledger_.end();) {
    const BossLedger& l = it->second;
    if (l.close_at == 0 || now_us < l.close_at) {
      ++it;
      continue;
    }
    if (l.players.size() >= 2) {
      std::size_t intro = 0, outro = 0, beaten = 0;
      for (const auto& [number, m] : l.players) {
        intro += m.intro ? 1 : 0;
        outro += m.outro ? 1 : 0;
        beaten += m.beaten ? 1 : 0;
      }
      const std::string head =
          "boss end: " + (l.scene.empty() ? std::string("a boss") : l.scene) + " (boss " + std::to_string(it->first) + ")";
      log(head + ": players " + std::to_string(l.players.size()) + " intro " + std::to_string(intro) + " outro " +
          std::to_string(outro) + " beaten " + std::to_string(beaten) + (l.room ? "" : " (no boss room: outro only)"));
      for (const auto& [number, m] : l.players) {
        std::string missing;
        const auto add = [&missing](const char* what) { missing += (missing.empty() ? "" : ", ") + std::string(what); };
        if (l.room && !m.intro) add("intro");
        if (!m.outro) add("outro");
        if (l.room && !m.beaten) add("beaten");
        if (!missing.empty()) log(head + ": missing " + missing + " from player " + std::to_string(number));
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
    if (o.removed || !o.owner) continue;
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
    if (unfit_owner(oc, now_us) || ((o.boss || in_fight(o, now_us)) && unfit_fight_owner(oc, now_us)) || owner_cut) {
      if (keeps_roll(o, oc, owner_cut, now_us)) {
        ++stats_.boss_kept_mid_roll;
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
        if (o.boss && !o.unready.contains(owner) && o.unready.contains(*next)) {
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

    // A boss whose owner's game has not played its intro (unready: its boss
    // still in the pre-battle phase, Gohma on the ceiling) goes to a game
    // that has. Else that game's copy, which began the fight in its own
    // intro, is put back into the owner's pre-battle phase when the intro
    // ends, and its own AI asks the intro again: the copy stays at the intro
    // spot (boss-copy-b).
    if (o.boss && o.unready.contains(owner)) {
      if (auto next = best_other(o, owner, true, now_us); next && !o.unready.contains(*next)) {
        if (ask_handover(oid, o, *next, now_us, "its owner's game has not begun the fight (unready: intro or event)")) {
          ++stats_.boss_to_ready;
        }
        continue;
      }
    }

    // Row 303 (owner 0.12.0: "gohma getting stuck"): a boss still in its pre-battle wait in its owner's game
    // (Gohma on the ceiling, 'Pre_Battle_*') starts its fight only for a Link that game's AI perceives: its owner's.
    // Another player under it looked up at a copy that never dropped, for good (lane1 hs-gohma-downed
    // 20261120-085401: 'ours held Pre_Battle_Ceiling_Wait' 3 x 25 s), and no rule below moved it: that game's claim
    // (targeting, the hook's WaitsOnCeilingForLink) marks a fight, and a chase is heard only out of one. The player
    // whose copy claims it in that wait (held handover_chased_us, chased_by: never a game whose own intro has not
    // played) gets it, its game's AI finds its own Link and the fight begins there, as for a solo player.
    if (o.boss && pre_battle(o)) {
      if (auto finder = chased_by(o, owner, now_us); finder && !hands_back_soon(o, *finder, now_us)) {
        if (ask_handover(oid, o, *finder, now_us, "its pre-battle wait: another player found it (row 303)")) {
          ++stats_.boss_to_finder;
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
    if (auto grabbed = grab_owner(o, owner, now_us)) {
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
    if (o.boss && config_.boss_near_hold_us != 0 && in_fight(o, now_us)) {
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
                                               std::uint64_t now_us) const {
  std::optional<ConnectionId> best;
  std::uint64_t best_since = 0;
  std::uint8_t best_number = 0;
  auto consider = [&](const Object& from) {
    for (const auto& [other, since] : from.chased_by) {
      if (other == owner || !has_loaded(other, o)) continue;
      // A boss whose intro has not played there (unready): its copy on the
      // ceiling looks at that Link, but as owner it would hold every game's
      // boss in its pre-battle phase (boss-copy-b).
      if (o.unready.contains(other)) continue;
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
  if (!hosts_rules(id)) {
    ++stats_.lobby_refused;
    send(id, kChannelSession, LobbyResult{a.action, a.target, LobbyResultCode::not_host});
    return;
  }
  if (const auto result = apply_lobby(a, id, now_us, "the host")) {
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
    if (ban) {
      banned_ids_.insert(key);
      // Without a key (and so by name): the address too, as a last resort.
      if (!t.player_key && !t.parent && t.address && (ipv4_of(*t.address) >> 24) != 127) {
        banned_addresses_.insert(*t.address);
      }
    }
    if (t.parent) {
      // A split-screen seat: its game stays; it is told its seat left (the
      // others get PLAYER_LEFT from remove_player).
      send(*t.parent, kChannelSession, PlayerLeft{t.number, LeaveReason::kicked});
    } else {
      // REFUSED first, so the game knows not to join again, then the close;
      // the others get PLAYER_LEFT, kicked.
      send(*target, kChannelSession, Refused{ban ? RefuseReason::banned : RefuseReason::kicked});
      actions_.push_back(DisconnectAction{*target});
    }
    remove_player(*target, LeaveReason::kicked, now_us,
                  std::string(ban ? "banned by " : "kicked by ") + by);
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
      "commands: /players, /kick N, /ban N, /unban KEYID, /mute N voice|chat, /unmute N voice|chat";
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
    std::erase(config_.kept_bans, gone[0]);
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

bool Session::lobby_banned(const std::string& id, const std::string& nickname,
                           std::optional<std::uint32_t> address) const {
  return banned_ids_.contains(id) || banned_ids_.contains("n:" + name_key(nickname)) ||
         (address && banned_addresses_.contains(*address));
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
  const auto name = [](std::uint16_t type) -> std::string {
    switch (static_cast<MessageType>(type)) {
      case MessageType::player_sample: return "PLAYER_SAMPLE";
      case MessageType::player_pose: return "PLAYER_POSE";
      case MessageType::player_input: return "PLAYER_INPUT";
      case MessageType::navi_sample: return "NAVI_SAMPLE";
      case MessageType::navi_state: return "NAVI_STATE";
      case MessageType::player_ride: return "PLAYER_RIDE";
      case MessageType::horse_hit: return "HORSE_HIT";
      case MessageType::lift_place: return "LIFT_PLACE";
      case MessageType::form_moves: return "FORM_MOVES";
      case MessageType::local_sample: return "LOCAL_SAMPLE";
      case MessageType::object_sample: return "OBJECT_SAMPLE";
      case MessageType::world_move: return "WORLD_MOVE";
      case MessageType::platform_clock: return "PLATFORM_CLOCK";
      case MessageType::platform_counter: return "PLATFORM_COUNTER";
      case MessageType::voice_frame: return "VOICE_FRAME";
      case MessageType::test_payload: return "TEST_PAYLOAD";
      default: return "type " + std::to_string(type);
    }
  };
  std::string out;
  for (std::size_t i = 0; i < all.size() && i < most; ++i) {
    if (!out.empty()) out += ", ";
    out += "player " + std::to_string(all[i].second.first) + " " + name(all[i].second.second) + " " +
           std::to_string(static_cast<unsigned long long>(all[i].first));
  }
  return out;
}

void Session::count_rate_limited(const Connection& c, const Message& message) {
  ++stats_.rate_limited;
  ++stats_.rate_limited_by[{c.number, static_cast<std::uint16_t>(type_of(message))}];
}

bool Session::within_rate(Connection& c, std::uint8_t channel, std::size_t bytes,
                          std::uint64_t now_us) {
  double seconds = static_cast<double>(now_us - c.budget_time) / 1e6;
  c.budget_time = now_us;
  auto refill = [seconds](double& budget, std::uint32_t per_second) {
    budget = std::min(budget + seconds * per_second, 2.0 * per_second);
  };
  refill(c.reliable_budget, config_.reliable_per_second);
  refill(c.unreliable_budget, config_.unreliable_per_second);
  refill(c.object_budget, config_.object_samples_per_second);
  refill(c.voice_budget, config_.voice_per_second);
  refill(c.byte_budget, config_.bytes_per_second);
  double& budget = channel <= kChannelOwnership ? c.reliable_budget
                   : channel == kChannelVoice   ? c.voice_budget
                   : channel == kChannelObjectSamples ? c.object_budget
                                                      : c.unreliable_budget;
  const double size = static_cast<double>(bytes);
  // The unreliable channels (poses, samples) may not use the last quarter
  // second of bytes: it stays for the reliable ones (flags, items, chat), so
  // a pose flood near the limit never drops a player's progress.
  const bool reliable = channel <= kChannelOwnership;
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
                     std::uint64_t now_us, const std::string& why, std::optional<JoinWorld> world) {
  send(id, kChannelSession, Refused{reason, std::move(world)});
  actions_.push_back(DisconnectAction{id});
  c.state = State::closing;
  c.refused_at = now_us;
  log("refused a connection, reason " + std::to_string(static_cast<int>(reason)) +
      (why.empty() ? std::string() : ": " + why));
}

void Session::disconnected(ConnectionId id, std::uint64_t now_us, const std::string& link) {
  auto it = connections_.find(id);
  if (it == connections_.end()) return;
  const std::uint64_t quiet_ms = (now_us - it->second.last_heard) / 1000;
  bool silent = now_us - it->second.last_heard >= config_.silence_timeout_us / 2;
  std::string why = silent ? "timed out: the connection was lost, nothing from it for "
                           : "the connection closed, last packet ";
  why += std::to_string(quiet_ms) + " ms" + (silent ? "" : " ago");
  if (!link.empty()) why += "; " + link;
  remove_player(id, silent ? LeaveReason::timed_out : LeaveReason::left, now_us, why);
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
  // bsc-scenes-ledger: a player who left gets no "missing" line (its number may come back as someone else's).
  for (auto& [boss, ledger] : boss_ledger_) ledger.players.erase(c.number);
  // Left or kicked: no way back with an old password (the host may have changed
  // it to keep that player out). A lost connection keeps it, for its rejoin.
  if (c.state == State::joined && !c.parent && reason != LeaveReason::timed_out) forget_old_password(c.rejoin_token);
  if (c.state == State::held) {
    // Host approval: it stopped waiting; the host's question is over.
    knock_over(c);
    log(c.pending_hello->nickname + " stopped waiting for the host's answer (knock " + std::to_string(c.knock) + ")");
    return;
  }
  if (c.state != State::joined) return;
  const bool was_host = host_ == id;
  // A local player's own game knows it left (it asked, or it left itself).
  send_to_others(game, kChannelSession, PlayerLeft{c.number, reason});
  // Heroes vs Villains: its possession released (the owner lock goes before its objects are handed on).
  hv_send(hv_.leave(c.number, now_us));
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
  forget_empty_grass(c.scene);
  forget_empty_world(c.scene);
  forget_empty_dead(c.scene);
  log("player " + std::to_string(c.number) + " left: " + c.nickname +
      (!why.empty() ? " (" + why + ")" : reason == LeaveReason::timed_out ? " (timed out)" : ""));
  if (player_count() == 0) {
    session_game_build_.clear();
    session_release_.clear();
    host_.reset();
    pvp_ = config_.pvp;
    pvp_set_by_ = 0;
    party_wait_ = config_.party_wait;
    party_wait_set_by_ = 0;
    dbno_ = config_.dbno;
    dbno_.set_by = 0;
    difficulty_ = lobby_difficulty();
    difficulty_set_by_ = 0;
    difficulty_told_ = {};
    boss_fights_.clear();
    mod_settings_.reset();
    race_ = false;
    hv_.reset();
    lobby_mutes_.clear();
    banned_ids_.clear();
    for (const std::string& id : config_.kept_bans) {   // (the host's kept bans stay: SessionConfig::kept_bans)
      if (id.rfind("k:", 0) == 0) banned_ids_.insert(id);
    }
    banned_addresses_.clear();
    allowed_ids_.clear();
    remembered_ids_.clear();
    flags_.clear();
    objects_.clear();
    grass_.clear();
    world_.clear();
    dead_.clear();
    boss_hearts_.clear();  // as the flags: a new group (a new save) has its own containers
    boss_beaten_.clear();
    ledger_forget();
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
    host_ = next;
    const std::uint8_t number = connections_.at(*host_).number;
    send_to_others(id, kChannelProgress, Host{number});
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
    tell_difficulty_change(id);
    tell_boss_difficulty();
  }
}

void Session::tick(std::uint64_t now_us) {
  run_deferred(now_us);  // reliable messages that waited for their sender's rate
  run_held_mod_data(now_us);  // MOD_DATA changes that waited for their sender's budget
  hv_send(hv_.tick(now_us));   // Heroes vs Villains: a round's clock
  ledger_close(now_us);       // bsc-scenes-ledger: fights whose death's wait is over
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
      if (now_us - c.last_heard >= config_.silence_timeout_us) {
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
  if (now_us - ownership_checked_at_ >= config_.ownership_check_us) {
    ownership_checked_at_ = now_us;
    run_ownership(now_us);
  }
}

void Session::end_owner_hold(std::uint64_t now_us) {
  if (owner_hold_done_ || owner_hold_until_ == 0 || now_us < owner_hold_until_) return;
  owner_hold_done_ = true;
  std::vector<ObjectId> gone;
  for (auto& [oid, o] : objects_) {
    if (!o.held) continue;
    o.held = false;
    // The lowest player number among the joined games that list it.
    std::optional<ConnectionId> best;
    std::uint8_t best_number = 0;
    for (const ConnectionId id : o.present) {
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
  }
  for (const ObjectId& oid : gone) {
    if (auto it = objects_.find(oid); it != objects_.end()) forget(it);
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
  } else {
    Connection local;
    local.state = State::joined;
    local.parent = id;
    local.seat = j.seat;
    local.number = free_number();
    local.nickname = j.nickname;
    local.address = c.address;
    local.connected_at = local.last_heard = local.last_ping = now_us;
    local.reliable_budget = 2.0 * config_.reliable_per_second;
    local.unreliable_budget = 2.0 * config_.unreliable_per_second;
    local.object_budget = 2.0 * config_.object_samples_per_second;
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
  if (preferred >= 1 && preferred <= max_players() && !used(preferred)) return preferred;
  for (std::uint8_t n = 1; n <= max_players(); ++n) {
    if (!used(n)) return n;
  }
  return 0;  // unreachable: on_hello refuses a full session first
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
void Session::hv_send(const HvResult& r) {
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
  // A side changed: the automatic difficulty counts the Heroes (R7).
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
    t.boss_room = !c.boss_room_scene.empty() && c.boss_room_scene == c.scene &&
                  now_us - c.boss_room_us < kBossRoomFreshUs;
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

void Session::log(const std::string& line) const {
  if (config_.log) config_.log(line);
}

}  // namespace coop::server
